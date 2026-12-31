// SPDX-License-Identifier: GPL-3.0-or-later
#include <opencv2/core.hpp>
#include <opencv2/core/softfloat.hpp>
#include "References.h"
#include "Png.h"
#include "TerrainCompute.h"
#include "StableNumerics.hpp"

#include <QBuffer>
#include <QColorSpace>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPainter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QtConcurrent/QtConcurrentMap>
#include <algorithm>
#include <numeric>

namespace moon {
namespace {
void checkTask(MNTask *task) {
    if (mn_task_cancelled(task)) fail(ui("操作已取消。", "Cancelled."));
}

QDateTime timeOf(const QString &s) {
    const QDateTime time = QDateTime::fromString(s, Qt::ISODate);
    if (!time.isValid() || time.timeSpec() == Qt::LocalTime)
        fail(ui("UTC 时间格式无效。", "Invalid UTC time."));
    return time.toUTC();
}

QString geometryTime(const Project &p) {
    return p.json.value("geometry").toObject().value("utc").toString(p.json.value("utc").toString());
}

double latitude(Vec radial) {
    return mn::stable::asin(std::clamp(radial.z, -1., 1.)) / degree;
}

double longitude(Vec radial) {
    return mn::stable::atan2(radial.y, radial.x) / degree;
}
} // namespace

std::optional<Vec> terrainPoint(const Camera &camera, QPointF pixel, const Elevation &dem) {
    const auto model = camera.unproject(pixel);
    if (!model) return {};
    const double distance = camera.g[12] / radius;
    const Vec observer = camera.axis(0), origin = observer * distance;
    const Vec ray = observer * -1 + camera.axis(3) * (model->x() / distance)
                                  + camera.axis(6) * (-model->y() / distance);
    const double a = ray.dot(ray), b = -origin.dot(ray);
    // Ray distances span the maximum relief on the near side. At the limb a
    // ray can intersect a mountain without ever reaching the reference sphere.
    auto nearSide = [&](double altitude) -> std::optional<double> {
        const double r = 1 + altitude / radius, c = origin.dot(origin) - r*r;
        const double discriminant = b*b - a*c;
        if (discriminant < 0) return {};
        return c / (b + std::sqrt(discriminant));
    };
    const auto first = nearSide(15);
    if (!first) return {};
    const double last = nearSide(-15).value_or(b/a);
    const double kmPerStep = std::sqrt(a)*radius;
    std::optional<Elevation::Limits> limits;
    double anchor = 0;
    auto residual = [&](double t, bool initial = false) {
        const Vec position = origin + ray*t;
        const double length = std::sqrt(position.dot(position));
        // All later tests consume only the sign. Skip a sample only if this
        // ray is provably above the highest terrain in its enclosing cells.
        if (limits) {
            const double distance = std::abs(t-anchor)*kmPerStep;
            if ((distance<=24 && length*radius > limits->localRadius+1e-4) ||
                (distance<=80 && length*radius > limits->pathRadius+1e-4)) return 1.;
        }
        const Vec radial = position * (1 / length);
        const double lat = latitude(radial), lon = longitude(radial);
        if (initial && length*radius>=1650) {
            limits = dem.rayLimits(lat,lon);
            anchor = t;
        }
        return length - 1 - dem.sample(lat,lon) / radius;
    };
    // Find the first crossing rather than assuming that the DEM is convex.
    double left = *first;
    for (int i = 1; i <= 32; ++i) {
        double right = *first + (last - *first) * i / 32;
        const double current = residual(right,i==1);
        if (!std::isfinite(current)) return {};
        if (current > 0) { left = right; continue; }
        for (int j = 0; j < 10; ++j) {
            const double mid = (left + right) * .5, value = residual(mid);
            if (!std::isfinite(value)) return {};
            if (value > 0) left = mid;
            else right = mid;
        }
        return origin + ray*((left + right)*.5);
    }
    return {};
}

namespace {
struct Lighting {
    bool regional = false, relief = false, lambert = false, shadows = true;
    double gamma = 2;
    QPointF sampling{1,1};
};

// A regional simulation converts float radiance to one of 256 gray levels.
// Determine the exact first float in each level once. This keeps the original
// float rounding at both steps, without platform-specific powf in every pixel.
std::array<float,255> gammaThresholds(double gamma) {
    const cv::softdouble exponent(static_cast<float>(1/gamma));
    auto gray = [&](float x) {
        return int(255.f*float(double(cv::pow(cv::softdouble(x),exponent))));
    };
    std::array<float,255> thresholds{};
    const auto inverse = cv::softdouble(1.)/exponent;
    for (int i=1; i<=255; ++i) {
        float level = float(double(cv::pow(cv::softdouble(i/255.),inverse)));
        while (level < 1 && gray(level)<i) level = std::nextafter(level,1.f);
        while (level > 0) {
            const float before = std::nextafter(level,0.f);
            if (gray(before)<i) break;
            level = before;
        }
        thresholds[i-1] = level;
    }
    return thresholds;
}

QImage shade(const Elevation &dem, const Camera &camera, QSize size, const Lighting &options,
             MNTask *task, double *fraction = nullptr) {
    checkTask(task);
    camera.validate();
    if (size.isEmpty() || size.width() > 8192 || size.height() > 8192 ||
        !(options.sampling.x() > 0 && options.sampling.y() > 0))
        fail(ui("模拟图尺寸无效。", "Invalid reference dimensions."));
    QImage result(size, QImage::Format_RGBA8888);
    if (result.isNull()) fail(ui("图像内存分配失败。", "Image allocation failed."));
    result.setColorSpace(QColorSpace::SRgb);
    result.fill(Qt::black);
    // Detach before dispatching rows. Workers only access disjoint raw pixels.
    auto *pixels = result.bits();
    const auto stride = result.bytesPerLine();
    const Vec observer = camera.axis(0), sun = camera.axis(9);
    const double offset = options.regional ? .5 : 0;
    const auto thresholds = options.regional ? gammaThresholds(options.gamma) : std::array<float,255>{};
    const float boost = options.lambert ? 1.f : 1.8f;
    QList<int> rows(size.height());
    std::iota(rows.begin(), rows.end(), 0);
    QtConcurrent::blockingMap(rows, [&](int &row) {
        const int y = row;
        if (mn_task_cancelled(task)) return;
        int valid = 0;
        auto *scan = pixels + y * stride;
        for (int x = 0; x < size.width(); ++x) {
            const QPointF p((x + offset) / options.sampling.x(), (y + offset) / options.sampling.y());
            auto position = options.relief ? terrainPoint(camera, p, dem) : camera.inverse(p);
            if (!position) continue;
            const Vec radial = options.relief ? position->unit() : *position;
            // Full-disk matching and the GPU fallback share one normalization
            // and shadow implementation. Only the regional preview needs a
            // coverage score and user-adjustable lighting.
            if (!options.regional) {
                scan[4*x] = scan[4*x+1] = scan[4*x+2] = terrainAtlasGray(dem, camera, radial);
                continue;
            }
            const double lat = latitude(radial), lon = longitude(radial);
            const double h = dem.sample(lat, lon);
            if (!std::isfinite(h)) continue;
            const Vec normal = dem.normal(lat, lon);
            if (!std::isfinite(normal.dot(normal))) continue;
            ++valid;
            const Vec view = (observer*camera.g[12] + radial*(-radius - h)).unit();
            const double incidence = normal.dot(sun), emission = normal.dot(view);
            if (incidence <= 0 || emission <= 0) continue;
            if (options.shadows && dem.shadow(radial, h, sun, 32)) continue;
            const float light = static_cast<float>(options.lambert ? incidence :
                                                   incidence / std::max(1e-8, incidence + emission));
            const auto gray = std::upper_bound(thresholds.begin(),thresholds.end(),light*boost);
            scan[4*x] = scan[4*x+1] = scan[4*x+2] = static_cast<uchar>(gray-thresholds.begin());
        }
        row = valid;
    });
    checkTask(task);
    if (fraction)
        *fraction = std::accumulate(rows.cbegin(), rows.cend(), 0.) / (size.width()*size.height());
    return result;
}
} // namespace

QImage renderTerrain(const Elevation &dem, const Camera &camera, QSize size, MNTask *task,
                     bool reliefAware, QPointF samplingScale) {
    if (!reliefAware && samplingScale == QPointF(1, 1) && size.width() == size.height()
        && !size.isEmpty() && size.width() <= 8192) {
        checkTask(task);
        camera.validate();
        auto gpu = tryTerrainGpu(dem, camera, size, task);
        checkTask(task);
        if (!gpu.isNull()) return gpu;
    }
    Lighting options;
    options.relief = reliefAware;
    options.sampling = samplingScale;
    return shade(dem, camera, size, options, task);
}

Reference terrainReference(const Project &photo, const Catalog &catalog, MNTask *task) {
    checkTask(task);
    const auto terrain = photo.json.value("terrain").toObject();
    const auto settings = terrain.value("settings").toObject();
    const Feature *center = catalog.find(settings.value("center_id").toString());
    if (!center) fail(ui("请搜索并选择照片中的已知区域。", "Select a known feature to center the simulation."));
    const double width = settings.value("width_km").toDouble(300);
    const int size = settings.value("size").toInt(768);
    const auto model = settings.value("model").toString("Lommel-Seeliger");
    Lighting options;
    options.regional = true;
    options.shadows = settings.value("shadows").toBool(true);
    options.gamma = settings.value("gamma").toDouble(1.6);
    options.lambert = model == "Lambert";
    if (width < 10 || width > 2000 || size < 128 || size > 1536 ||
        options.gamma < .3 || options.gamma > 4 || (!options.lambert && model != "Lommel-Seeliger"))
        fail(ui("模拟参数超出范围。", "Invalid simulation settings."));
    Reference ref;
    ref.source = "LOLA";
    ref.importedDem = photo.importedDem;
    const auto geometry = photo.storedGeometry();
    ref.utc = geometry ? geometryTime(photo) : photo.json.value("utc").toString();
    ref.metadata = {{"observer", photo.json.value("observer").toObject()}, {"terrain", terrain}};
    auto &camera = ref.camera;
    // Geometry can be computed or imported before fitting an image matrix.
    // Keep the stored axes together with their actual UTC in the sidecar.
    camera.g = geometry ? *geometry : ephemeris(photo);
    const Vec radial = surface(center->lat, center->lon);
    const auto projected = camera.model(radial);
    if (!projected || radial.dot(camera.axis(0)) < .2)
        fail(ui("此区域位于背面或过于接近月缘，当前球面参考模拟不适用。",
                "Choose a visible region farther from the lunar limb."));
    const QString path = terrain.value("dem_path").toString();
    if (!path.isEmpty() && !QFileInfo(path).isFile())
        fail(ui("找不到高程文件，请重新选择。", "DEM missing. Select another file.") + "\n" + path);
    const Elevation dem(photo, task);
    if (!std::isfinite(dem.sample(center->lat, center->lon)))
        fail(ui("所选 DEM 不覆盖这个区域，请换区域或导入对应数据。",
                "The DEM does not cover this region."));
    ref.widthKm = width;
    ref.resolutionKm = dem.resolutionKm();
    const double scale = size*radius/width;
    camera.m = {scale, 0, size*.5 - scale*projected->x(), 0, scale, size*.5 - scale*projected->y()};
    ref.image = shade(dem, camera, {size, size}, options, task, &ref.validFraction);
    if (ref.validFraction < .5)
        fail(ui("DEM 有效覆盖不足一半，请缩小视野或换对应区域的数据。",
                "DEM coverage is below 50%. Choose a smaller area or another DEM."));
    return ref;
}

Reference localReference(const Project &photo, const QString &path, MNTask *task) {
    checkTask(task);
    const auto loaded = Project::load(path);
    checkTask(task);
    if (!loaded.camera)
        fail(ui("参考工程未配准。", "The reference project is not registered."));
    if (!loaded.json.value("automatic_recognition").toObject().value("lens_distortion").toObject().isEmpty())
        fail(ui("此参考工程含目镜畸变校正，请对当前照片使用自动识别。",
                "This reference is distortion-corrected. Use automatic recognition on the photo."));
    const auto utc = timeOf(photo.json.value("utc").toString());
    const auto capture = timeOf(loaded.json.value("utc").toString());
    if (std::abs(utc.msecsTo(capture)) > 3600000)
        fail(ui("参考工程与当前拍摄时间相差超过一小时。请核对拍摄时间，不同日期的天平动无法用同一平面变换校正。",
                "The exposures are more than an hour apart. Check the capture time. A single transform cannot correct for changes in lunar libration."));
    Reference ref;
    ref.image = loaded.pixels();
    ref.camera = *loaded.camera;
    ref.utc = geometryTime(loaded);
    ref.source = "local";
    ref.metadata["observer"] = loaded.json.value("observer").toObject();
    for (const auto &key : {"annotation_relief", "terrain_rims", "projection_surface", "terrain"})
        if (loaded.json.contains(key)) ref.metadata[key] = loaded.json.value(key);
    return ref;
}

QByteArray downloadData(const QUrl &url, qint64 limit, MNTask *task) {
    checkTask(task);
    if (!url.isValid() || url.scheme() != "https" || url.host().isEmpty() || limit <= 0)
        fail(ui("下载地址无效。", "Invalid download address."));
    QNetworkAccessManager network;
    QNetworkRequest request(url);
    request.setTransferTimeout(30000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    request.setMaximumRedirectsAllowed(3);

    QEventLoop loop;
    QTimer cancellation, timeout;
    QNetworkReply *reply = network.get(request);
    reply->setReadBufferSize(256 * 1024);
    QByteArray bytes;
    bool tooLarge = false;
    auto consume = [&] {
        if (reply->bytesAvailable() > limit - bytes.size() ||
            reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > limit) {
            tooLarge = true;
            if (reply->isRunning()) reply->abort();
        } else if (reply->bytesAvailable()) {
            bytes.append(reply->readAll());
        }
    };
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, consume);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&cancellation, &QTimer::timeout, &loop, [&] {
        if (mn_task_cancelled(task)) reply->abort();
    });
    QObject::connect(&timeout, &QTimer::timeout, reply, &QNetworkReply::abort);
    cancellation.start(100);
    timeout.setSingleShot(true);
    timeout.start(120000);
    if (!reply->isFinished()) loop.exec();
    checkTask(task);
    consume();
    if (tooLarge)
        fail(ui("下载数据超出大小限制。", "The server response exceeds the size limit."));
    if (reply->error() != QNetworkReply::NoError ||
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200 || bytes.isEmpty())
        fail(ui("无法下载数据。", "Could not download data.") + " " + url.host() + "\n" + reply->errorString());
    bool hasLength = false;
    const auto expected = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong(&hasLength);
    if (hasLength && expected >= 0 && expected != bytes.size() && !reply->hasRawHeader("Content-Encoding"))
        fail(ui("下载的数据不完整，请重试。", "The download is incomplete. Please retry.") + " " + url.host());
    return bytes;
}

namespace {
// Never navigate a link from the directory listing. Only a supported extension
// can be selected by the server. The host, path and numeric frame are local.
const QString nasaBase = QStringLiteral("https://svs.gsfc.nasa.gov/vis/a000000/a005500/a005587/");
const QString nasaFrames = QStringLiteral("frames/3840x2160_16x9_30p/plain/");
constexpr qint64 mib = 1024 * 1024;

QList<QDir> nasaCache(const QString &requested) {
    // An explicit directory is authoritative (including for offline use).
    const auto cache = requested.isEmpty() ? qEnvironmentVariable("MOONLABELER_CACHE") : requested;
    if (!cache.isEmpty()) return {QDir(QDir(cache).filePath("nasa-2026"))};
    const auto primary = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    QList<QDir> roots{QDir(QDir(primary).filePath("nasa-2026"))};
    auto legacy = [&](const QString &folder) {
        QDir dir(QDir(folder).filePath("nasa-2026"));
        if (dir.exists() && !roots.contains(dir)) roots.append(dir);
    };
#ifdef Q_OS_WIN
    const auto local = qEnvironmentVariable("LOCALAPPDATA", QDir::home().filePath("AppData/Local"));
    legacy(QDir(local).filePath("MoonLabeler/cache"));
#elif defined(Q_OS_MACOS)
    legacy(QDir::home().filePath("Library/Caches/MoonLabeler"));
#endif
    if (QFileInfo("desktop/src/References.cpp").isFile()) legacy(QDir::current().filePath(".cache"));
    return roots;
}

template<class Decode>
auto nasaCached(const QList<QDir> &roots, const QString &local, qint64 limit, MNTask *task,
                Decode decode, bool offline) -> std::optional<decltype(decode(QByteArray{}))> {
    checkTask(task);
    for (const auto &folder : roots) {
        const auto cached = folder.filePath(local);
        if (!QFileInfo(cached).isFile()) continue;
        try {
            const auto bytes = readFile(cached, limit);
            checkTask(task);
            return decode(bytes);
        } catch (const std::runtime_error &) {
            if (offline) throw;
            checkTask(task);
            // A truncated cache entry must not hide a valid legacy copy or
            // prevent the next explicit NASA action from repairing the cache.
        }
    }
    return {};
}

template<class Decode>
auto nasaDownload(const QDir &root, const QString &local, const QString &remote, qint64 limit,
                  MNTask *task, Decode decode) {
    QByteArray bytes = downloadData(QUrl(nasaBase + remote), limit, task);
    auto decoded = decode(bytes);
    checkTask(task);
    // Cache only successful parses. A read-only cache must not block a valid match.
    if (root.mkpath(".")) {
        QSaveFile file(root.filePath(local));
        if (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size()) file.commit();
    }
    return decoded;
}

Geometry nasaGeometry(const QByteArray &bytes, int index) {
    const auto records = QJsonDocument::fromJson(bytes).array();
    if (index >= records.size())
        fail(ui("NASA 星历记录不完整。", "Incomplete NASA ephemeris table."));
    const auto record = records.at(index).toObject();
    auto number = [](const QJsonObject &source, const QString &name, double min, double max) {
        auto value = source.value(name);
        if (!value.isDouble() || value.toDouble() < min || value.toDouble() > max)
            fail(ui("NASA 星历记录格式无效。", "Invalid NASA ephemeris entry."));
        return value.toDouble();
    };
    auto direction = [&](const QString &key) {
        const auto obj = record.value(key).toObject();
        return surface(number(obj, "lat", -90, 90), number(obj, "lon", -360, 360));
    };
    const Vec observer = direction("subearth"), sun = direction("subsolar");
    const double angle = number(record, "posangle", -360, 360) * degree;
    const Vec pole = (Vec{0,0,1} + observer*(-observer.z)).unit();
    const Vec north = pole * mn::stable::cos(angle) + pole.cross(observer).unit() * mn::stable::sin(angle);
    const Vec right = north.cross(observer).unit();
    return {observer.x, observer.y, observer.z, right.x, right.y, right.z, north.x, north.y,
            north.z, sun.x, sun.y, sun.z, number(record, "distance", 300000, 450000)};
}

QString frameExtension(const QByteArray &listing) {
    static const QRegularExpression link(
        R"(href\s*=\s*["'](?:[^"'<>]*/)?moon\.\d+\.(tif|png|jpg)["'])",
        QRegularExpression::CaseInsensitiveOption);
    const auto match = link.match(QString::fromUtf8(listing));
    if (!match.hasMatch())
        fail(ui("NASA 参考影像目录格式已改变。请使用本地参考工程。",
                "The NASA frame listing is unsupported. Select a local reference project."));
    return match.captured(1).toLower();
}

QImage decodeFrame(QByteArray bytes, const QString &ext, Camera &camera) {
    QBuffer source(&bytes);
    source.open(QIODevice::ReadOnly);
    QImageReader reader(&source, ext.toLatin1());
    reader.setAutoDetectImageFormat(false);
    const auto size = reader.size();
    if (size.isEmpty() || size.width() > 4096 || size.height() > 4096)
        fail(ui("NASA 影像尺寸无效。", "Invalid NASA frame dimensions."));
    auto image = reader.read().convertToFormat(QImage::Format_RGBA8888);
    if (image.isNull() || image.size() != size)
        fail(ui("NASA 影像无法读取。", "Could not decode the NASA image.") + "\n" + reader.errorString());
    double disk[3]{};
    char error[1024]{};
    if (!mn_reference_disk(image.constBits(), size.width(), size.height(), disk, error))
        fail(ui(QString::fromUtf8(error)));
    const double ratio = radius/camera.g[12];
    const double scale = disk[2] * std::sqrt(1 - ratio*ratio);
    camera.m = {scale, 0, disk[0], 0, scale, disk[1]};
    camera.validate();

    // Keep alpha for estimating the radius, then flatten onto a black sky.
    QImage opaque(size, QImage::Format_RGBA8888);
    if (opaque.isNull()) fail(ui("图像内存分配失败。", "Image allocation failed."));
    opaque.fill(Qt::black);
    opaque.setColorSpace(QColorSpace::SRgb);
    QPainter painter(&opaque);
    painter.drawImage(0, 0, image);
    painter.end();
    return opaque;
}
} // namespace

Reference nasaReference(const Project &photo, MNTask *task, const QString &cacheDir) {
    checkTask(task);
    const auto observer = photo.json.value("observer").toObject();
    if (observer.value("latitude").isDouble() || observer.value("longitude").isDouble())
        fail(ui("NASA 参考使用地心视角。请取消“使用拍摄地点”，或用地形参考点做站心配准。",
                "NASA uses a geocentric view. Disable the observing location or use control points."));
    const auto utc = timeOf(photo.json.value("utc").toString());
    if (utc.date().year() != 2026)
        fail(ui("当前 NASA 自动参考支持 2026 年；其他年份可选择已校准的本地参考工程。",
                "NASA reference frames cover 2026. Use a calibrated local project for other dates."));
    const int index = (utc.date().dayOfYear()-1) * 24 + utc.time().hour();
    const auto roots = nasaCache(cacheDir);
    Reference ref;
    ref.utc = utc.toString("yyyy-MM-dd'T'hh:00:00'Z'");
    ref.source = "NASA SVS 5587";
    ref.metadata["observer"] = QJsonObject{{"latitude", QJsonValue::Null}, {"longitude", QJsonValue::Null}};
    const bool offline = !cacheDir.isEmpty();
    const auto geometry = [index](const auto &bytes) { return nasaGeometry(bytes, index); };
    auto ephemeris = nasaCached(roots, "mooninfo.json", 16*mib, task, geometry, offline);
    if (!ephemeris) {
        if (offline) fail(ui("缓存中没有 NASA 星历。", "NASA ephemeris is absent from the cache."));
        ephemeris = nasaDownload(roots.first(), "mooninfo.json", "mooninfo_2026.json", 16*mib, task, geometry);
    }
    ref.camera.g = *ephemeris;
    ref.camera.validate();
    // Existing hourly frames are self-contained. A missing or stale directory
    // listing should not trigger a network request when the frame is intact.
    const auto stem = QString("moon.%1.").arg(index+1, 4, 10, QLatin1Char('0'));
    for (const QString &ext : {QStringLiteral("tif"), QStringLiteral("png"), QStringLiteral("jpg")}) {
        auto cached = nasaCached(roots, stem + ext, 80*mib, task, [&](const auto &bytes) {
            return decodeFrame(bytes, ext, ref.camera);
        }, offline);
        if (cached) {
            checkTask(task);
            ref.image = std::move(*cached);
            return ref;
        }
    }
    if (offline) fail(ui("缓存中没有该小时的 NASA 影像。", "No cached NASA image for this hour."));
    auto extension = nasaCached(roots, "frames.html", 8*mib, task, frameExtension, false);
    if (!extension) extension = nasaDownload(roots.first(), "frames.html", nasaFrames, 8*mib, task, frameExtension);
    const auto frame = stem + *extension;
    ref.image = nasaDownload(roots.first(), frame, nasaFrames + frame, 80*mib, task,
                             [&](const auto &bytes) { return decodeFrame(bytes, *extension, ref.camera); });
    checkTask(task);
    return ref;
}

namespace {
void validateAnchors(const Project &photo, const Camera &camera, const Catalog *catalog) {
    if (photo.anchors().size() < 3) return;
    std::optional<Catalog> fallback;
    if (!catalog) catalog = &fallback.emplace();
    QList<double> oldErrors, newErrors;
    for (const auto &v : photo.anchors()) {
        const auto a = v.toObject();
        if (!a.value("enabled").toBool(true)) continue;
        const auto *feature = catalog->find(a.value("id").toString());
        if (!feature) continue;
        const auto target = point(a.value("pixel"));
        const auto vector = surface(feature->lat, feature->lon);
        auto error = [&](const Camera &view) {
            auto predicted = view.project(vector);
            return predicted ? mn::stable::hypot(target.x()-predicted->x(),target.y()-predicted->y()) : 1e9;
        };
        newErrors.append(error(camera));
        if (photo.camera) oldErrors.append(error(*photo.camera));
    }
    if (newErrors.size() < 3) return;
    auto median = [](QList<double> &values) -> double {
        if (values.isEmpty()) return 0;
        std::sort(values.begin(), values.end());
        return .5 * (values[(values.size()-1)/2] + values[values.size()/2]);
    };
    const double after = median(newErrors);
    if (after >= 1e9 || after > std::max(6., 2*median(oldErrors)))
        fail(ui("参考图匹配与已有地形点不一致，未采用该结果。请核对区域、时间或数据分辨率。",
                "The match disagrees with your control points. Check the region, UTC and resolution."));
}

void setReferenceMetadata(Project &project, const Reference &ref) {
    auto geometry = project.json.value("geometry").toObject();
    geometry["utc"] = ref.utc;
    project.json["geometry"] = geometry;
    for (const auto &key : {"observer", "projection_surface", "annotation_relief", "terrain_rims"})
        if (ref.metadata.contains(key)) project.json[key] = ref.metadata.value(key);
}
} // namespace

Solution matchReference(const Project &photo, const Reference &reference, MNTask *task, const Catalog *catalog) {
    checkTask(task);
    if (photo.image.isNull()) fail(ui("请先打开照片。", "Open a photo first."));
    if (!reference.canMatch())
        fail(ui("这个视野内不足 64 个地形采样点，细节不足以自动匹配。请导入更高分辨率 DEM，或用地形点校准。",
                "Fewer than 64 terrain samples span this field. Use a higher resolution DEM or control points."));
    auto solution = matchFrame(photo, reference.image, reference.camera, reference.source + " / SIFT", task);
    solution.report["reference_utc"] = reference.utc;
    if (reference.isTerrain()) validateAnchors(photo, solution.camera, catalog);
    checkTask(task);
    return solution;
}

void applyReference(Project &photo, const Reference &reference, const Solution &value, bool resetEdits) {
    const auto anchors = photo.anchors();
    photo.calibrate(value.camera, value.report);
    setReferenceMetadata(photo, reference);
    if (resetEdits) {
        // Positions belong to the old fit. For a synthetic reference the
        // control points were an independent check and are still useful.
        photo.json["labels"] = QJsonObject{};
        photo.json["anchors"] = reference.isTerrain() ? anchors : QJsonArray{};
    }
}

void saveReference(const Reference &reference, const QString &pngPath, const QString &nameLanguage, MNTask *task) {
    checkTask(task);
    const QFileInfo png(pngPath);
    if (png.suffix().compare("png", Qt::CaseInsensitive) != 0 || reference.image.isNull())
        fail(ui("请选择 PNG 文件。", "Choose a PNG file."));
    const auto projectPath = png.absoluteDir().filePath(png.completeBaseName() + ".moonlabel");
    Project out;
    out.imagePath = png.absoluteFilePath();
    out.image = reference.image; // writePng handles conversion to sRGB.
    out.json = {
        {"format", "MoonLabeler"}, {"version", 2}, {"utc", reference.utc},
        {"style", QJsonObject{{"min_diameter", 5}, {"language", nameLanguage}, {"font_percent", 1.8},
                              {"font_step_percent", .3}, {"follow_feature_paths", true}}},
        {"labels", QJsonObject{}}, {"anchors", QJsonArray{}},
        {"terrain", reference.metadata.value("terrain").toObject()}
    };
    out.calibrate(reference.camera, {{"method", reference.source}});
    setReferenceMetadata(out, reference);

    QSaveFile imageFile(out.imagePath);
    if (!imageFile.open(QIODevice::WriteOnly))
        fail(ui("参考图写入失败。", "Could not write the reference PNG.") + "\n" + imageFile.errorString());
    writePng(imageFile, out.image);
    checkTask(task);
    // Stage the PNG first. A rejected project save leaves both files untouched.
    const bool existing = QFileInfo::exists(projectPath);
    const QByteArray previous = existing ? readFile(projectPath) : QByteArray{};
    // Once the sidecar has committed, finish the pair or roll it back together.
    checkTask(task);
    out.save(projectPath);
    if (!imageFile.commit()) {
        bool restored;
        if (existing) {
            QSaveFile backup(projectPath);
            restored = backup.open(QIODevice::WriteOnly) && backup.write(previous) == previous.size() && backup.commit();
        } else {
            restored = QFile::remove(projectPath);
        }
        if (!restored)
            fail(ui("参考图写入失败，未能恢复参考工程。", "PNG write failed and project rollback failed.") + "\n" + projectPath);
        fail(imageFile.errorString());
    }
}
} // namespace moon
