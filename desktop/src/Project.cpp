// SPDX-License-Identifier: GPL-3.0-or-later
#include <opencv2/imgproc.hpp>
#include <opencv2/core/softfloat.hpp>
#include <tiffio.h>
#include "Project.h"

#include <QColorSpace>
#include <QDir>
#include <QFile>
#include <QImageReader>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTimeZone>
#include <QTextStream>
#include <QtEndian>
#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>

namespace moon {

QJsonArray pair(QPointF p) { return {p.x(), p.y()}; }

void writeCandidatesCsv(QIODevice &file, const QString &photo, const QList<MNCandidate> &candidates) {
    static const QStringList methods={"ellipse","circle","edge-drawing","coarse-ellipse","manual"};
    QString name=photo;
    if (name.contains('"') || name.contains(',') || name.contains('\n') || name.contains('\r'))
        name='"'+name.replace("\"","\"\"")+'"';
    QTextStream stream(&file);
    stream.setEncoding(QStringConverter::Utf8);
    stream.setGenerateByteOrderMark(true);
    stream.setRealNumberNotation(QTextStream::FixedNotation);
    stream.setRealNumberPrecision(3);
    stream<<"image,candidate,center_x_px,center_y_px,semimajor_px,semiminor_px,angle_deg,edge_support,method\r\n";
    int index=0;
    for (const auto &c : candidates) {
        stream<<name<<','<<++index<<','<<c.x<<','<<c.y<<','<<c.major<<','<<c.minor<<','<<c.angle<<',';
        if (c.method!=2 && c.method!=4 && std::isfinite(c.support)) stream<<c.support;
        stream<<','<<methods.value(c.method)<<'\r'<<'\n';
    }
    stream.flush();
    if (stream.status()!=QTextStream::Ok) fail(file.errorString());
}

QPointF point(QJsonValue v) {
    const auto a = v.toArray();
    return {a.at(0).toDouble(), a.at(1).toDouble()};
}

QDateTime captureTime(const QString &path) {
    // WinJUPOS stores tenths of a UTC minute. Reject malformed fractions in full.
    static const QRegularExpression pattern(
        R"(^(?:[^-]+-)?(\d{4})-(\d{2})-(\d{2})-(\d{2})(\d{2})(?:[._]?(\d))?(?=$|[-( ]|_(?!\d)|\.[A-Za-z]))");
    const auto match = pattern.match(QFileInfo(path).fileName());
    if (!match.hasMatch()) return {};
    auto part = [&](int n) { return match.capturedView(n).toInt(); };
    const QDate date(part(1), part(2), part(3));
    const QTime time(part(4), part(5), part(6)*6);
    if (!date.isValid() || !time.isValid()) return {};
    return {date, time, QTimeZone::UTC};
}

Vec surface(double lat, double lon) {
    double sinLat,cosLat,sinLon,cosLon;
    mn::stable::sincos(lat*degree,sinLat,cosLat);
    mn::stable::sincos(lon*degree,sinLon,cosLon);
    return {cosLat*cosLon,cosLat*sinLon,sinLat};
}

void Camera::validate() const {
    auto finite = [](double x) { return std::isfinite(x); };
    const double det = m[0]*m[4] - m[1]*m[3];
    if (!std::all_of(m.begin(), m.end(), finite) || !finite(det) || std::abs(det) < 1e-10)
        fail(ui("工程配准矩阵无效。", "Invalid registration matrix."));
    if (!std::all_of(g.begin(), g.end(), finite) || g[12] < radius+1)
        fail(ui("工程的月球投影参数无效。", "Invalid Moon geometry."));
    for (int i : {0, 3, 6, 9}) {
        if (std::abs(axis(i).dot(axis(i))-1) >= .01)
            fail(ui("工程的月球方向向量无效。", "Invalid lunar direction vector."));
        if (i == 9) break; // The Sun's direction is independent of the camera basis.
        for (int j = 0; j < i; j += 3)
            if (std::abs(axis(i).dot(axis(j))) >= .01)
                fail(ui("工程的投影轴不正交。", "Non-orthogonal projection axes."));
    }
    if (!finite(center.x()) || !finite(center.y()) || !finite(scale) || scale < 1 ||
        !finite(k) || k < 0 || k > .6 || !finite(k2) || std::abs(k2) > .3)
        fail(ui("工程的镜头畸变参数无效。", "Invalid lens distortion."));
}

std::optional<QPointF> Camera::model(Vec v) const {
    const double q = radius/g[12], depth = v.dot(axis(0));
    if (depth <= q*v.dot(v)) return {};
    return QPointF(v.dot(axis(3)), -v.dot(axis(6))) / (1 - q*depth);
}

QPointF Camera::pixel(QPointF p) const {
    const QPointF ideal(m[0]*p.x()+m[1]*p.y()+m[2], m[3]*p.x()+m[4]*p.y()+m[5]);
    if (k == 0 && k2 == 0) return ideal;
    const auto offset = ideal-center;
    const double r2 = QPointF::dotProduct(offset,offset)/(scale*scale);
    return ideal + offset*(r2*(k + k2*r2));
}

std::optional<QPointF> Camera::project(Vec v) const {
    const auto p = model(v);
    if (!p) return {};
    return pixel(*p);
}

std::optional<QPointF> Camera::unproject(QPointF p) const {
    if (k != 0 || k2 != 0) {
        const auto offset = p-center;
        const double observed = mn::stable::hypot(offset.x(), offset.y())/scale;
        if (!std::isfinite(observed)) return {};
        if (observed > 0) {
            // Invert only the monotonic branch. Beyond its turning point an
            // image location cannot be assigned a unique incident ray.
            double lo = 0, hi = observed;
            auto radial = [&](double r) { return r*(1+r*r*(k+k2*r*r)); };
            if (k2 < 0) {
                const double turning = std::sqrt((3*k + std::sqrt(9*k*k-20*k2))/(-10*k2));
                if (observed > radial(turning)) return {};
                hi = std::min(turning, observed*1.25);
            } else {
                if (k > 0) hi = std::min(hi,std::cbrt(observed/k));
                if (k2 > 0) hi = std::min(hi,std::pow(observed/k2,.2));
            }
            double r = std::min(observed, hi);
            for (int i = 0; i < 32; ++i) {
                const double f = radial(r)-observed;
                if (std::abs(f) < 1e-13*std::max(1., observed)) break;
                if (f > 0) hi = r; else lo = r;
                const double next = r - f/(1 + r*r*(3*k+5*k2*r*r));
                r = next > lo && next < hi ? next : (lo+hi)*.5;
            }
            p = center + offset*(r/observed);
        }
    }
    const double det = m[0]*m[4]-m[1]*m[3];
    const double x = p.x()-m[2], y = p.y()-m[5];
    const QPointF result((m[4]*x-m[1]*y)/det, (m[0]*y-m[3]*x)/det);
    if (!std::isfinite(result.x()) || !std::isfinite(result.y())) return {};
    return result;
}

std::optional<Vec> Camera::inverse(QPointF p) const {
    auto q = unproject(p);
    if (!q) return {};
    // Solve r²(1 - t z)² + z² = 1 for the near intersection. This avoids
    // subtracting two observer-distance-sized numbers close to the limb.
    const double r2 = QPointF::dotProduct(*q,*q), t = radius/g[12];
    const double discriminant = 1 - (1-t*t)*r2;
    if (!(discriminant >= 0)) return {};
    const double z = (t*r2 + std::sqrt(discriminant))/(1+t*t*r2);
    return axis(0)*z + (axis(3)*q->x() + axis(6)*(-q->y()))*(1-t*z);
}


namespace {
constexpr qsizetype maxPixels = 160000000;

void checkSize(qint64 width, qint64 height) {
    if (width <= 0 || width > 100000 || height <= 0 || height > 100000 || width*height > maxPixels)
        fail(ui("照片尺寸无效或过大。", "Invalid or excessive image dimensions."));
}

QImage checked(QImage image) {
    if (image.isNull()) fail(ui("无法分配照片内存。", "Cannot allocate image memory."));
    return image;
}

// Shared 0.2% / 99.8% display stretch on finite samples from all channels.
// For 16-bit integer inputs use a histogram rather than doubling a large image.
template<typename T>
std::pair<double,double> limits(const T *data, size_t n) {
    if constexpr (std::is_same_v<T,uint16_t>) {
        std::vector<size_t> bins(65536);
        for (size_t i = 0; i < n; ++i) ++bins[data[i]];
        auto quantile = [&](double f) {
            const double rank = f*(n-1);
            size_t i = 0, count = bins.front();
            while (count <= size_t(rank)) count += bins[++i];
            size_t j = i;
            if (count < n && count == size_t(rank)+1)
                do { ++j; } while (!bins[j]);
            return double(i) + (j-i)*(rank-std::floor(rank));
        };
        return {quantile(.002), quantile(.998)};
    } else {
        std::vector<T> finite;
        finite.reserve(n);
        for (size_t i = 0; i < n; ++i) if (std::isfinite(data[i])) finite.push_back(data[i]);
        if (finite.empty()) fail(ui("图像没有有效的像素。", "The image has no finite pixels."));
        auto quantile = [&](double f) {
            const double rank = f*(finite.size()-1);
            auto p = finite.begin()+size_t(rank);
            std::nth_element(finite.begin(), p, finite.end());
            if (p+1 == finite.end()) return double(*p);
            const double next = *std::min_element(p+1, finite.end());
            return double(*p)*(1-(rank-std::floor(rank))) + next*(rank-std::floor(rank));
        };
        return {quantile(.002), quantile(.998)};
    }
}

template<typename T>
QImage stretch(const T *data, int w, int h, int channels, bool fits = false) {
    const size_t pixels = size_t(w)*h;
    const auto range = limits(data, pixels*channels);
    const double low = range.first, span = std::max(1e-9, range.second-low);
    const int colors = channels == 1 ? 1 : 3;
    QImage result = checked(QImage(w,h,colors == 1 ? QImage::Format_Grayscale8 : QImage::Format_RGB888));
    for (int y = 0; y < h; ++y) {
        auto *out = result.scanLine(fits ? h-y-1 : y);
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y)*w+x;
            for (int c = 0; c < colors; ++c) {
                const double v = data[fits ? c*pixels+i : i*channels+c];
                *out++ = std::isnan(v) ? 0 : uchar(std::clamp((v-low)/span,0.,1.)*255);
            }
        }
    }
    return result;
}

QImage fitsPhoto(const QString &path) {
    int w = 0, h = 0, planes = 0;
    char error[1024]{};
    std::unique_ptr<double,decltype(&mn_free)> data(
        mn_read_fits(path.toUtf8().constData(), &w, &h, &planes, error), mn_free);
    if (!data) fail(ui(QString::fromUtf8(error), "Cannot decode FITS image."));
    return stretch(data.get(), w, h, planes, true);
}

QImage orient(QImage image, int orientation) {
    switch (orientation) {
    case 2: return image.transformed(QTransform::fromScale(-1,1));
    case 3: return image.transformed(QTransform::fromScale(-1,-1));
    case 4: return image.transformed(QTransform::fromScale(1,-1));
    case 5: return image.transformed(QTransform(0,1,1,0,0,0));
    case 6: return image.transformed(QTransform().rotate(90));
    case 7: return image.transformed(QTransform(0,-1,-1,0,0,0));
    case 8: return image.transformed(QTransform().rotate(-90));
    default: return image;
    }
}

// Qt's PNG handler does not always report eXIf. Read the orientation only
// when the decoder supplied none, skipping IDAT without loading it again.
int pngOrientation(const QString &path) {
    QFile file(path);
    if (!file.open(QFile::ReadOnly) || file.read(8) != QByteArray::fromHex("89504e470d0a1a0a")) return 1;
    while (file.bytesAvailable() >= 12) {
        const auto header = file.read(8);
        if (header.size() != 8) break;
        const qint64 size = qFromBigEndian<quint32>(header.constData());
        if (size > file.bytesAvailable()-4 || header.endsWith("IEND")) break;
        if (!header.endsWith("eXIf")) {
            if (!file.seek(file.pos()+size+4)) break;
            continue;
        }
        const QByteArray data = file.read(std::min<qint64>(size, 1024*1024));
        const bool little = data.startsWith("II");
        if (data.size() < 8 || (!little && !data.startsWith("MM"))) break;
        auto word = [&](qsizetype offset) {
            const char *p = data.constData()+offset;
            return little ? qFromLittleEndian<quint16>(p) : qFromBigEndian<quint16>(p);
        };
        if (word(2) != 42) break;
        const char *p = data.constData()+4;
        const qsizetype offset = little ? qFromLittleEndian<quint32>(p) : qFromBigEndian<quint32>(p);
        if (offset < 8 || offset > data.size()-2) break;
        const int count = word(offset);
        for (int i = 0; i < count; ++i) {
            const qsizetype entry = offset+2+i*12;
            if (entry > data.size()-12) break;
            if (word(entry) == TIFFTAG_ORIENTATION && word(entry+2) == TIFF_SHORT) return word(entry+8);
        }
        break;
    }
    return 1;
}

template<typename T>
QImage tiffPixels(TIFF *tiff, int w, int h, int channels, bool planar) {
    const int planes = planar ? channels : 1;
    const int stride = planar ? 1 : channels;
    const bool tiled = TIFFIsTiled(tiff);
    uint32_t bw = w, bh = 1;
    if (tiled) {
        TIFFGetField(tiff, TIFFTAG_TILEWIDTH, &bw);
        TIFFGetField(tiff, TIFFTAG_TILELENGTH, &bh);
    }
    const auto bytes = tiled ? TIFFTileSize(tiff) : TIFFScanlineSize(tiff);
    if (bw == 0 || bh == 0 || uint64_t(bw)*bh > maxPixels ||
        bytes != tmsize_t(uint64_t(bw)*bh*stride*sizeof(T)))
        fail(ui("TIFF 像素布局无效。", "Invalid TIFF pixel layout."));
    std::vector<T> samples(size_t(w)*h*channels), block(size_t(bytes)/sizeof(T));
    for (int plane = 0; plane < planes; ++plane) {
        for (int y = 0; y < h; y += bh) for (int x = 0; x < w; x += bw) {
            const bool ok = tiled ? TIFFReadTile(tiff, block.data(), x, y, 0, plane) == bytes
                                  : TIFFReadScanline(tiff, block.data(), y, plane) == 1;
            if (!ok) fail(ui("无法读取 TIFF 的原始像素。", "Cannot read the original TIFF samples."));
            const int width = std::min(int(bw), w-x);
            for (int line = 0; line < std::min(int(bh),h-y); ++line) {
                auto *out = samples.data() + (size_t(line+y)*w+x)*channels + plane;
                const auto *in = block.data() + size_t(line)*bw*stride;
                if (planar) {
                    for (int col = 0; col < width; ++col) out[col*channels] = in[col];
                } else {
                    std::copy_n(in, width*channels, out);
                }
            }
        }
    }
    return stretch(samples.data(), w, h, channels);
}

QImage highDepthTiff(const QString &path) {
#ifdef Q_OS_WIN
    auto *handle = TIFFOpenW(path.toStdWString().c_str(), "r");
#else
    auto *handle = TIFFOpen(QFile::encodeName(path).constData(), "r");
#endif
    std::unique_ptr<TIFF,decltype(&TIFFClose)> owned(handle, TIFFClose);
    if (!handle) fail(ui("无法读取 TIFF 文件。", "Cannot open TIFF file."));
    uint32_t width = 0, height = 0;
    TIFFGetField(handle, TIFFTAG_IMAGEWIDTH, &width);
    TIFFGetField(handle, TIFFTAG_IMAGELENGTH, &height);
    checkSize(width, height);
    uint16_t bits = 0, channels = 0, format = 0, layout = 0, orientation = 1, photo = 0;
    TIFFGetFieldDefaulted(handle, TIFFTAG_BITSPERSAMPLE, &bits);
    TIFFGetFieldDefaulted(handle, TIFFTAG_SAMPLESPERPIXEL, &channels);
    TIFFGetFieldDefaulted(handle, TIFFTAG_SAMPLEFORMAT, &format);
    TIFFGetFieldDefaulted(handle, TIFFTAG_PLANARCONFIG, &layout);
    TIFFGetFieldDefaulted(handle, TIFFTAG_ORIENTATION, &orientation);
    TIFFGetField(handle, TIFFTAG_PHOTOMETRIC, &photo);
    // Qt retains the appropriate colour model for ordinary 8-bit, CMYK,
    // palette, and alpha TIFFs. Scientific samples require the original depth.
    if (bits <= 8 || !((channels == 1 && photo == PHOTOMETRIC_MINISBLACK)
            || (channels == 3 && photo == PHOTOMETRIC_RGB))) return {};
    const bool planar = layout == PLANARCONFIG_SEPARATE;
    QImage image;
    if (format == SAMPLEFORMAT_UINT && bits == 16)
        image = tiffPixels<uint16_t>(handle,width,height,channels,planar);
    else if (format == SAMPLEFORMAT_INT && bits == 16)
        image = tiffPixels<int16_t>(handle,width,height,channels,planar);
    else if (format == SAMPLEFORMAT_IEEEFP && bits == 32)
        image = tiffPixels<float>(handle,width,height,channels,planar);
    else if (format == SAMPLEFORMAT_IEEEFP && bits == 64)
        image = tiffPixels<double>(handle,width,height,channels,planar);
    else if (format == SAMPLEFORMAT_UINT && bits == 32)
        image = tiffPixels<uint32_t>(handle,width,height,channels,planar);
    else if (format == SAMPLEFORMAT_INT && bits == 32)
        image = tiffPixels<int32_t>(handle,width,height,channels,planar);
    else fail(ui("不支持此 TIFF 采样类型。", "Unsupported TIFF sample type."));
    uint32_t size = 0;
    void *bytes = nullptr;
    if (TIFFGetField(handle, TIFFTAG_ICCPROFILE, &size, &bytes) && bytes && size <= 16*1024*1024)
        image.setColorSpace(QColorSpace::fromIccProfile(QByteArray(static_cast<const char *>(bytes),size)));
    return orient(std::move(image),orientation);
}

QImage decode(const QString &path) {
    const auto suffix = QFileInfo(path).suffix().toLower();
    if (suffix == "fits" || suffix == "fit" || suffix == "fts") return fitsPhoto(path);
    if (suffix == "tiff" || suffix == "tif") {
        auto image = highDepthTiff(path);
        if (!image.isNull()) return image;
    }
    QImageReader reader(path);
    reader.setQuality(100);
    reader.setAutoTransform(true);
    const auto size = reader.size();
    if (size.isValid()) checkSize(size.width(), size.height());
    const bool pngExif = reader.format() == "png" && !reader.transformation();
    auto image = reader.read();
    if (image.isNull()) fail(reader.errorString());
    checkSize(image.width(), image.height());
    image.setDevicePixelRatio(1);
    if (image.format() == QImage::Format_Grayscale16) {
        std::vector<uint16_t> values(size_t(image.width())*image.height());
        for (int y = 0; y < image.height(); ++y)
            std::memcpy(values.data()+size_t(y)*image.width(), image.constScanLine(y), size_t(image.width())*2);
        auto scaled = stretch(values.data(), image.width(), image.height(), 1);
        scaled.setColorSpace(image.colorSpace());
        image = std::move(scaled);
    }
    return pngExif ? orient(std::move(image),pngOrientation(path)) : image;
}

#include "DisplayP3.inl"

QImage loadImage(const QString &path, QImage *input) {
    auto original = decode(path);
    if (original.hasAlphaChannel()) {
        auto opaque = checked(original.convertToFormat(QImage::Format_RGBA8888_Premultiplied));
        for (int y = 0; y < opaque.height(); ++y) {
            auto *line = opaque.scanLine(y);
            for (int x = 0; x < opaque.width(); ++x) line[4*x+3] = 255;
        }
        original = std::move(opaque);
    }
    const QColorSpace srgb(QColorSpace::SRgb);
    if (original.colorSpace().isValid() && original.colorSpace() != srgb) {
        if (original.depth()<=32 && original.colorSpace()==QColorSpace(QColorSpace::DisplayP3)) {
            static const DisplayP3 transform;
            auto display=checked(std::move(original).convertToFormat(QImage::Format_RGBA8888));
            if (input) *input=display;
            transform.convert(display);
            return display;
        }
        if (input) *input = checked(original.convertToFormat(QImage::Format_RGBA8888));
        auto display = original.convertedToColorSpace(srgb,QImage::Format_RGBA8888);
        if (display.isNull()) fail(ui("无法将照片的 ICC 色彩配置转换为 sRGB。", "Cannot convert this image profile to sRGB."));
        return display;
    }
    auto display = checked(std::move(original).convertToFormat(QImage::Format_RGBA8888));
    display.setColorSpace(srgb);
    return display;
}
} // namespace

QImage readPhoto(const QString &path) { return loadImage(path,nullptr); }


namespace {
const QJsonObject coordinates{
    {"body","Moon"}, {"frame","MOON_ME"}, {"latitude_type","planetocentric"},
    {"longitude_direction","east"}, {"angle_unit","degree"}, {"reference_radius_km",radius},
    {"projection","finite_distance_perspective"}, {"pixel_origin","top_left"},
    {"pixel_axes", QJsonArray{"right","down"}}, {"pixel_center_offset",QJsonArray{.5,.5}}
};

QJsonObject defaults() {
    return {
        {"font_size",24}, {"font_percent",1.8}, {"font_step_percent",.3}, {"font_family",""},
        {"font_weight","bold"}, {"color","#f5f5f2"}, {"label_opacity",1.},
        {"follow_feature_paths",true}, {"show_landing_sites",false}, {"landing_color","#79d9ef"},
        {"language","双语"}, {"min_diameter",40.}, {"kind","全部"}, {"illuminated_only",true},
        {"max_labels",200}, {"optimize_layout",true}, {"crater_outlines",true},
        {"crater_outline_shape","ellipse"}, {"art_style","standard"}, {"grid_spacing",0},
        {"grid_opacity",.45}, {"elevation_enabled",false}, {"elevation_opacity",.35},
        {"elevation_palette","terrain"}, {"contour_enabled",false}, {"contour_interval","auto"},
        {"contour_opacity",.65}, {"terminator_enabled",false}, {"terminator_opacity",1.},
        {"terminator_source","photo"}, {"map_light_mask",false}, {"map_light_threshold","auto"},
        {"legend_position",QJsonValue::Null}, {"overview_enabled",false}, {"overview_position",QJsonValue::Null}
    };
}

// Use absolute DEM paths in memory, including undo snapshots. Only the on-disk
// copy is relative to its project folder. Keep foreign drive and UNC paths
// recognizable for a future return to the originating machine.
bool foreignPath(const QString &path) {
    return path.startsWith("//") ||
           (path.size() >= 3 && path[1] == ':' && path[2] == '/' && QDir::isRelativePath(path));
}

QString absoluteDem(const QJsonObject &terrain, const QDir &base) {
    auto path = terrain.value("dem_path").toString().replace('\\','/');
    if (path.isEmpty() || foreignPath(path)) return path;
    return QDir::cleanPath(base.absoluteFilePath(path));
}

void require(bool valid, const QString &field) {
    if (!valid) fail(ui("工程字段无效。", "Invalid project field.") + " " + field);
}

bool absent(QJsonValue v) { return v.isNull() || v.isUndefined(); }

double number(QJsonValue v, const QString &field, double lo = -std::numeric_limits<double>::max(),
              double hi = std::numeric_limits<double>::max(), bool integer = false) {
    const double n = v.toDouble();
    require(v.isDouble() && n >= lo && n <= hi && (!integer || std::floor(n) == n),field);
    return n;
}

QJsonArray vectorOf(QJsonValue value, const QString &field, int count = 2) {
    const auto a = value.toArray();
    require(a.size() == count,field);
    for (auto n : a) number(n,field);
    return a;
}

void checkMask(const QJsonObject &mask, QSize size) {
    const auto operations = mask["operations"].toArray();
    require(mask["enabled"].isBool() && mask["operations"].isArray() && operations.size() <= 128,"recognition_mask");
    int total = 0;
    for (const auto &v : operations) {
        const auto op = v.toObject();
        const auto kind = op["kind"].toString();
        const auto points = op["points"].toArray();
        require(kind == "polygon" || kind == "paint" || kind == "erase","recognition_mask.kind");
        if (kind != "polygon") number(op["radius"],"recognition_mask.radius",.5,4000);
        total += points.size();
        require(points.size() >= (kind == "polygon" ? 3 : 1) && points.size() <= 2048 && total <= 16384,
                "recognition_mask.points");
        for (const auto &p : points) {
            const auto xy = vectorOf(p,"recognition_mask.points");
            number(xy[0],"recognition_mask.x",0,size.width());
            number(xy[1],"recognition_mask.y",0,size.height());
        }
    }
}

void checkStyle(const QJsonObject &s) {
    for (const auto key : {"legend_position","overview_position"})
        if (!absent(s[key])) vectorOf(s[key],key);
    if (s.contains("font_size")) number(s["font_size"],"font_size",1,INT_MAX,true);
    if (s.contains("max_labels")) number(s["max_labels"],"max_labels",1,1000,true);
    if (s.contains("min_diameter")) number(s["min_diameter"],"min_diameter",0,3000);
    if (!absent(s["font_percent"])) number(s["font_percent"],"font_percent",.000001,100);
    if (s.contains("font_step_percent")) number(s["font_step_percent"],"font_step_percent",0,100);
    for (const auto key : {"illuminated_only","optimize_layout","crater_outlines","show_landing_sites",
              "elevation_enabled","contour_enabled","terminator_enabled","map_light_mask","overview_enabled",
              "follow_feature_paths"})
        if (s.contains(key)) require(s[key].isBool(),key);
    if (s.contains("kind") && !s["kind"].isString()) {
        require(s["kind"].isArray(),"kind");
        for (auto kind : s["kind"].toArray()) require(kind.isString() && kind != "全部","kind");
    }
    for (const auto key : {"crater_outline_shape","font_family","font_weight","art_style","elevation_palette"})
        if (s.contains(key)) require(s[key].isString(),key);
    for (const auto key : {"color","landing_color"})
        if (s.contains(key)) require(QColor(s[key].toString()).isValid(),key);
    for (const auto key : {"label_opacity","grid_opacity","elevation_opacity","contour_opacity","terminator_opacity"})
        if (s.contains(key)) number(s[key],key,0,1);
    if (s.contains("grid_spacing")) require(QJsonArray{0,10,15,30}.contains(s["grid_spacing"]),"grid_spacing");
    if (s.contains("contour_interval")) require(QJsonArray{"auto",.25,.5,1.,2.}.contains(s["contour_interval"]),"contour_interval");
    if (s.contains("terminator_source")) require(s["terminator_source"]=="photo" || s["terminator_source"]=="ephemeris","terminator_source");
    if (s.contains("map_light_threshold") && s["map_light_threshold"] != "auto")
        number(s["map_light_threshold"],"map_light_threshold",0,255,true);
    if (s.contains("language"))
        require(QJsonArray{"双语","双语（繁体）","中文","繁体中文","英文"}.contains(s["language"]),"language");
}

void checkRelief(QJsonValue value, bool bounded) {
    const auto xyz = vectorOf(value,"relief",3);
    if (bounded) {
        number(xyz[0],"relief.latitude",-90,90);
        number(xyz[1],"relief.longitude",-360,360);
        number(xyz[2],"relief.height",-15,15);
    }
}

void checkSettings(const QJsonObject &j) {
    for (auto key : {"terrain","observer","crater_detection","automatic_recognition","terrain_rims","annotation_relief"})
        if (j.contains(key)) require(j[key].isObject(),key);
    const auto site = j["observer"].toObject();
    if (!absent(site["latitude"])) number(site["latitude"],"latitude",-90,90);
    if (!absent(site["longitude"])) number(site["longitude"],"longitude",-180,180);
    const auto terrain = j["terrain"].toObject();
    if (terrain.contains("dem_path")) require(terrain["dem_path"].isString(),"dem_path");
    if (terrain.contains("settings")) require(terrain["settings"].isObject(),"terrain.settings");
    const auto settings = terrain["settings"].toObject();
    if (settings.contains("width_km")) number(settings["width_km"],"width_km",10,2000);
    if (settings.contains("gamma")) number(settings["gamma"],"gamma",.3,4);
    if (!absent(settings["center_id"])) require(settings["center_id"].isString(),"center_id");
    if (settings.contains("model")) require(settings["model"].isString(),"model");
    if (settings.contains("shadows")) require(settings["shadows"].isBool(),"shadows");
    const auto craters = j["crater_detection"].toObject();
    for (auto key : {"min_radius","max_radius"}) if (craters.contains(key)) number(craters[key],key,3,4000,true);
    if (craters.contains("sensitivity")) number(craters["sensitivity"],"sensitivity",0,100,true);
    if (craters.contains("max_candidates")) number(craters["max_candidates"],"max_candidates",1,500,true);
    if (craters.contains("viewport")) require(craters["viewport"].isBool(),"viewport");
    const auto info = j["automatic_recognition"].toObject();
    if (!absent(info["refinement"])) {
        require(info["refinement"].isObject(),"refinement");
        const auto relief = info["refinement"].toObject().value("relief_aware");
        require(relief.isUndefined() || relief.isBool(),"relief_aware");
    }
    if (info.contains("matched_names")) {
        require(info["matched_names"].isArray(),"matched_names");
        for (const auto &name : info["matched_names"].toArray()) require(name.isString(),"matched_names");
    }
    const auto relief = j["annotation_relief"].toObject();
    if (!relief.isEmpty()) {
        require(relief["source"].isString(),"annotation_relief.source");
        number(relief["resolution_km"],"resolution_km",.000001,1000);
        for (auto key : {"points","rims"}) if (relief.contains(key)) require(relief[key].isObject(),key);
        for (auto v : relief["points"].toObject()) checkRelief(v,true);
    }
    for (bool bounded : {false,true}) {
        const auto rims = (bounded ? relief["rims"] : j["terrain_rims"]).toObject();
        for (auto item : rims) {
            auto rim = item.toObject();
            if (bounded) checkRelief(rim["feature"],false);
            const auto path = rim["coordinates"].toArray();
            require(bounded ? path.size() == 97 : path.size() >= 16,"rim.coordinates");
            for (auto v : path) checkRelief(v,bounded);
        }
    }
}

Geometry readGeometry(const QJsonObject &g) {
    require(g["utc"].isString(),"geometry.utc");
    Geometry geometry{};
    int index=0;
    for (auto key : {"observer","right","north","sun"})
        for (auto n : vectorOf(g[key],key,3)) geometry[index++]=n.toDouble();
    geometry[12]=number(g["distance_km"],"geometry.distance_km",radius+1);
    return geometry;
}

std::optional<Camera> validate(const QJsonObject &j) {
    if (j["format"] != "MoonLabeler" || j["version"].toInt() != 2)
        fail(ui("这不是受支持的 MoonLabeler 工程。", "Unsupported MoonLabeler project."));
    for (auto key : {"image_path","utc"}) require(j[key].isString(),key);
    for (auto key : {"labels","style"}) require(j[key].isObject(),key);
    if (!absent(j["image_size"])) {
        const auto size = vectorOf(j["image_size"],"image_size");
        for (auto value : size) number(value,"image_size",1,INT_MAX,true);
    }
    if (j.contains("coordinate_system")) {
        const auto frame = j["coordinate_system"].toObject();
        for (auto i = coordinates.begin(); i != coordinates.end(); ++i)
            require(frame[i.key()] == i.value(),"coordinate_system."+i.key());
    }
    if (j.contains("capture_mode")) require(QJsonArray{"auto","direct","afocal"}.contains(j["capture_mode"]),"capture_mode");
    if (j.contains("projection_surface")) require(QJsonArray{"sphere","terrain"}.contains(j["projection_surface"]),"projection_surface");
    if (!j["utc"].toString().isEmpty()) {
        const auto time = QDateTime::fromString(j["utc"].toString(),Qt::ISODate);
        require(time.isValid() && time.timeSpec() != Qt::LocalTime,"utc");
    }
    require(j["anchors"].isArray(),"anchors");
    for (auto v : j["anchors"].toArray()) {
        const auto a = v.toObject();
        require(a["id"].isString(),"anchors.id");
        vectorOf(a["pixel"],"anchors.pixel");
        if (a.contains("enabled")) require(a["enabled"].isBool(),"anchors.enabled");
    }
    for (auto v : j["labels"].toObject()) {
        require(v.isObject(),"labels");
        const auto a = v.toObject();
        if (a.contains("position")) vectorOf(a["position"],"labels.position");
        if (!absent(a["text"])) require(a["text"].isString(),"labels.text");
        for (auto key : {"hidden","force"}) if (a.contains(key)) require(a[key].isBool(),key);
    }
    checkStyle(j["style"].toObject());
    checkSettings(j);
    if (j.contains("recognition_mask")) {
        const auto size = j["image_size"].toArray();
        checkMask(j["recognition_mask"].toObject(), size.isEmpty() ? QSize(INT_MAX,INT_MAX) : QSize(size[0].toInt(),size[1].toInt()));
    }
    Camera camera;
    const auto lens = j["automatic_recognition"].toObject().value("lens_distortion");
    if (!absent(lens)) {
        const auto d = lens.toObject();
        vectorOf(d["center"],"lens_distortion.center");
        camera.center = point(d["center"]);
        camera.scale = number(d["scale"],"lens_distortion.scale",1);
        camera.k = number(d["k"],"lens_distortion.k",0,.6);
        if (d.contains("k2")) camera.k2 = number(d["k2"],"lens_distortion.k2",-.3,.3);
    }
    if (!j["matrix"].isNull()) {
        const auto matrix = j["matrix"].toArray();
        require(matrix.size()==2,"matrix");
        int index = 0;
        for (auto row : matrix) for (auto n : vectorOf(row,"matrix",3)) camera.m[index++] = n.toDouble();
        const double det = camera.m[0]*camera.m[4]-camera.m[1]*camera.m[3];
        require(std::isfinite(det) && std::abs(det) >= 1e-10,"matrix");
    }
    if (!j["geometry"].isNull()) {
        camera.g=readGeometry(j["geometry"].toObject());
        camera.validate();
        if (!j["matrix"].isNull()) return camera;
    }
    return {};
}
} // namespace


MissingPhoto::MissingPhoto(const QString &name)
    : std::runtime_error((ui("找不到原照片。","Original photograph not found.")+"\n"+name).toStdString()), path(name) {}

const QJsonObject &Project::styleDefaults() {
    static const auto style=defaults();
    return style;
}

Project Project::photo(const QString &path) {
    Project p;
    p.imagePath = QFileInfo(path).absoluteFilePath();
    p.image = loadImage(p.imagePath,&p.sourceImage);
    auto time = captureTime(path);
    if (!time.isValid()) time = QDateTime(QDateTime::currentDateTimeUtc().date(),QTime(15,0),QTimeZone::UTC);
    p.json = {
        {"format","MoonLabeler"}, {"version",2}, {"image_path",p.imagePath},
        {"image_size",QJsonArray{p.image.width(),p.image.height()}}, {"coordinate_system",coordinates},
        {"utc",time.toString(Qt::ISODate)}, {"geometry",QJsonValue::Null}, {"matrix",QJsonValue::Null},
        {"observer",QJsonObject{{"latitude",QJsonValue::Null},{"longitude",QJsonValue::Null}}},
        {"anchors",QJsonArray{}}, {"labels",QJsonObject{}}, {"style",defaults()},
        {"capture_mode","auto"}, {"projection_surface","sphere"},
        {"recognition_mask",QJsonObject{{"enabled",true},{"operations",QJsonArray{}}}},
        {"terrain",QJsonObject{{"dem_path",""},{"settings",QJsonObject{}}}},
        {"automatic_recognition",QJsonObject{}}, {"crater_detection",QJsonObject{}},
        {"terrain_rims",QJsonObject{}}, {"annotation_relief",QJsonObject{}}
    };
    p.setStyle("font_size",std::max(6, qRound(std::min(p.image.width(),p.image.height())*.018)));
    return p;
}

Project Project::load(const QString &path, const QString &replacement) {
    Project p;
    p.filePath = QFileInfo(path).absoluteFilePath();
    p.json = QJsonDocument::fromJson(readFile(path)).object();
    p.camera = validate(p.json);
    auto stored = p.json.value("image_path").toString().replace('\\','/');
    p.imagePath = replacement.isEmpty() ? QDir::cleanPath(QFileInfo(path).absoluteDir().absoluteFilePath(stored))
                                        : QFileInfo(replacement).absoluteFilePath();
    if (replacement.isEmpty() && !QFileInfo(p.imagePath).isFile()) throw MissingPhoto(p.imagePath);
    p.image = loadImage(p.imagePath,&p.sourceImage);
    const auto declared = p.json.value("image_size").toArray();
    if (!declared.isEmpty() && declared != QJsonArray{p.image.width(),p.image.height()})
        fail(ui("照片尺寸与工程记录不符。", "Photo dimensions differ from those saved in the project."));
    if (declared.isEmpty() && p.json.contains("recognition_mask"))
        checkMask(p.json.value("recognition_mask").toObject(),p.image.size());
    auto terrain = p.json.value("terrain").toObject();
    const auto dem = absoluteDem(terrain,QFileInfo(path).absoluteDir());
    if (!dem.isEmpty()) {
        terrain["dem_path"] = dem;
        p.json["terrain"] = terrain;
    }

    // Preserve old uniform pixel sizes and straight labels. In particular,
    // map_lit_only never enables coverage on projects predating map_light_mask.
    auto s = p.style();
    if (absent(s.value("font_percent"))) {
        const double percent = 100.*s.value("font_size").toInt(24)/std::min(p.image.width(),p.image.height());
        if (percent <= 100) s["font_percent"] = percent;
        s["font_step_percent"] = 0.;
    }
    if (!s.contains("font_step_percent")) s["font_step_percent"] = 0.;
    if (!s.contains("follow_feature_paths")) s["follow_feature_paths"] = false;
    if (!s.contains("map_light_mask")) s["map_light_mask"] = false;

    // These four choices are extensible in version 2. The Python reader
    // validates their types, then uses the default for an unknown ID.
    const auto normalize = [&](const QString &key, const QJsonArray &choices) {
        if (s.contains(key) && !choices.contains(s.value(key))) s[key] = styleDefaults().value(key);
    };
    normalize("crater_outline_shape", {"ellipse","terrain"});
    normalize("font_weight", {"bold","normal"});
    normalize("art_style", {"standard","manuscript","topographic","cyanotype","copperplate","inkwash","redalert","relief_atlas"});
    normalize("elevation_palette", {"terrain","antique","wilderness","cyanotype","copperplate","inkwash","redalert","relief_atlas"});
    p.json["style"] = s;
    if (!p.json.contains("projection_surface")) {
        const auto report = p.json.value("automatic_recognition").toObject();
        const auto terrain = report["refinement"].toObject()["relief_aware"].toBool();
        p.json["projection_surface"] = terrain ? "terrain" : "sphere";
    }
    return p;
}

void Project::save(const QString &path) {
    if (image.isNull() || imagePath.isEmpty()) fail(ui("请先打开照片。","Open a photograph first."));
    const QFileInfo target(path);
    // A reference PNG may still be staged in QSaveFile. Two nonexistent
    // paths can both have empty canonical names, so compare their paths first.
    const QFileInfo original(imagePath);
    if (target.absoluteFilePath()==original.absoluteFilePath() ||
        (target.exists() && original.exists() && target==original))
        fail(ui("不能覆盖原照片。","Cannot overwrite the source photograph."));
    const auto directory = target.absoluteDir();
    QJsonObject data = json;
    data["format"] = "MoonLabeler";
    data["version"] = 2;
    data["image_path"] = directory.relativeFilePath(QFileInfo(imagePath).absoluteFilePath());
    data["image_size"] = QJsonArray{image.width(),image.height()};
    if (!data.contains("coordinate_system")) data["coordinate_system"] = coordinates;
    auto terrain = data.value("terrain").toObject();
    const auto dem = absoluteDem(terrain,filePath.isEmpty() ? QDir::current() : QFileInfo(filePath).absoluteDir());
    if (!dem.isEmpty() && !foreignPath(dem)) {
        terrain["dem_path"] = directory.relativeFilePath(dem);
        data["terrain"] = terrain;
    }
    validate(data);
    const auto bytes = QJsonDocument(data).toJson();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        fail(file.errorString());
    filePath = target.absoluteFilePath();
    if (!dem.isEmpty()) {
        terrain["dem_path"] = dem;
        data["terrain"] = terrain;
    }
    json = data;
}

std::optional<Geometry> Project::storedGeometry() const {
    if (camera) return camera->g;
    const auto value=json.value("geometry");
    if (absent(value)) return {};
    return readGeometry(value.toObject());
}

void Project::setGeometry(const Geometry &g) {
    QJsonObject geometry{{"distance_km",g[12]},{"utc",json.value("utc")}};
    int i = 0;
    for (auto name : {"observer","right","north","sun"}) {
        geometry[name] = QJsonArray{g[i],g[i+1],g[i+2]};
        i += 3;
    }
    json["geometry"]=geometry;
}

void Project::calibrate(const Camera &value, QJsonObject diagnostics) {
    value.validate();
    const auto &m = value.m;
    const QJsonArray matrix{QJsonArray{m[0],m[1],m[2]},QJsonArray{m[3],m[4],m[5]}};
    if (value.k != 0 || value.k2 != 0) {
        diagnostics["lens_distortion"] = QJsonObject{
            {"center",pair(value.center)}, {"scale",value.scale}, {"k",value.k}, {"k2",value.k2}};
    } else diagnostics.remove("lens_distortion");
    if (diagnostics.value("method") != "manual" && diagnostics.contains("matches")) {
        QHash<QString,bool> enabled;
        QSet<QString> occupied;
        QJsonArray updated;
        for (auto item : anchors()) {
            const auto a = item.toObject();
            const auto id = a["id"].toString();
            if (a["source"] == "automatic") enabled[id] = a["enabled"].toBool(true);
            else { updated.append(a); occupied.insert(id); }
        }
        for (auto item : diagnostics.value("crater_matches").toArray()) {
            auto a = item.toObject();
            const auto id = a.value("id").toString();
            if (occupied.contains(id)) continue;
            a["enabled"] = enabled.value(id,true);
            updated.append(a);
            occupied.insert(id);
        }
        json["anchors"] = updated;
    }
    const auto relief = diagnostics.take("annotation_relief").toObject();
    const bool terrain = !relief.isEmpty() || diagnostics.value("refinement").toObject()["relief_aware"].toBool();
    json["projection_surface"] = terrain ? "terrain" : "sphere";
    json["terrain_rims"] = QJsonObject{};
    json["annotation_relief"] = relief;
    json["automatic_recognition"] = diagnostics;
    setGeometry(value.g);
    json["matrix"] = matrix;
    camera = value;
}

void Project::acceptRecognition(const Solution &result, const Catalog &catalog) {
    calibrate(result.camera,result.report);
    // A 15-pixel crater is the reference scale on a resolved disc. Crater-only
    // matches need the small formations that identified the field in the first place.
    const bool resolved = result.report.value("image_inliers").toInt()>0 ||
                          result.report.value("limb_inliers").toInt()>0;
    const double minimum = style().value("min_diameter").toDouble(40.);
    setStyle("min_diameter",resolved ? std::max(5.,std::min(minimum,15.*radius/result.camera.zoom()))
                                    : std::min(5.,minimum));
    for (const auto &item : result.report.value("crater_matches").toArray()) {
        const auto id=item.toObject().value("id").toString();
        const auto *feature=catalog.find(id);
        if (feature && feature->kind=="Crater, craters") edit(id,"force",true);
    }
}

void Project::invalidateRegistration(bool clearEdits) {
    camera.reset();
    json["geometry"]=QJsonValue::Null;
    json["matrix"]=QJsonValue::Null;
    for (auto key : {"automatic_recognition","terrain_rims","annotation_relief"})
        json[key]=QJsonObject{};
    json["projection_surface"]="sphere";
    if (clearEdits) json["labels"]=QJsonObject{};
}

void Project::setStyle(const QString &key, QJsonValue value) {
    auto s = style();
    s.insert(key,value);
    json["style"] = s;
}

void Project::edit(const QString &id, const QString &key, QJsonValue value) {
    auto all = edits();
    auto label = all.value(id).toObject();
    label.insert(key,value);
    if (label.isEmpty()) all.remove(id);
    else all[id] = label;
    json["labels"] = all;
}

QImage Project::mask(int padding) const {
    const auto mask = json.value("recognition_mask").toObject();
    const auto operations = mask["operations"].toArray();
    if (image.isNull() || !mask["enabled"].toBool(true) || operations.isEmpty()) return {};
    checkMask(mask,image.size());
    auto result = checked(QImage(image.size(),QImage::Format_Grayscale8));
    result.fill(255);
    cv::Mat allowed(image.height(),image.width(),CV_8U,result.bits(),result.bytesPerLine());
    for (auto item : operations) {
        const auto op = item.toObject();
        const auto kind = op["kind"].toString();
        const double r = op["radius"].toDouble();
        std::vector<cv::Point> vertices;
        std::vector<cv::Point2d> points;
        for (auto p : op["points"].toArray()) {
            const auto v = point(p);
            points.emplace_back(v.x(), v.y());
            vertices.push_back(points.back());
        }
        if (kind == "polygon") {
            cv::fillPoly(allowed, std::vector<std::vector<cv::Point>>{vertices}, cv::Scalar(0));
            continue;
        }
        const auto value = cv::Scalar(kind == "erase" ? 255 : 0);
        const int axis = std::max(1,cvRound(r));
        for (auto v : vertices) cv::ellipse(allowed,v,{axis,axis},0,0,360,value,cv::FILLED);
        for (size_t j = 1; j < points.size(); ++j) {
            const auto a = points[j-1], b = points[j], d = b-a;
            const double length = cv::norm(d);
            if (length <= 0) continue;
            const auto offset = cv::Point2d(-d.y,d.x)*(r/length);
            std::vector<cv::Point> strip{a+offset, b+offset, b-offset, a-offset};
            cv::fillPoly(allowed,std::vector<std::vector<cv::Point>>{strip},value);
        }
    }
    if (padding > 0) cv::erode(allowed,allowed,cv::Mat(),{-1,-1},padding);
    return result;
}
} // namespace moon
