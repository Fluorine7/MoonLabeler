// SPDX-License-Identifier: GPL-3.0-or-later
#include <opencv2/imgproc.hpp>
#include "Project.h"
#include "StableNumerics.hpp"
#include "Map.h"
#include "References.h"
#include "Scene.h"
#include <QFileInfo>
#include <QJsonDocument>
#include <QSet>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <exception>
#include <future>
#include <set>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace moon {
void configureRegistrationThreads() {
#ifdef __MINGW32__
    // Leave headroom for the concurrent crater search and terrain renderer.
    // Keep the same ceiling as the fallback in RegistrationFeatures.hpp.
    cv::setNumThreads(std::min(6,cv::getNumThreads()));
#endif
}

namespace {
using Error = std::array<char, 1024>;
using Limb = std::array<double, 5>;
using Samples = std::vector<double>;

void checkpoint(MNTask *task) {
    if (mn_task_cancelled(task)) fail(ui("操作已取消。", "Cancelled."));
}

void require(bool ok, const Error &error) {
    if (!ok) fail(ui(QString::fromUtf8(error.data())));
}

double deltaT(const QDateTime &utc) {
    static const QJsonArray table = QJsonDocument::fromJson(readFile(resource("delta-t.json"))).array();
    if (table.size() < 2) fail(ui("缺少地球自转时间表。", "Missing Earth rotation data."));
    const double jd = utc.toMSecsSinceEpoch()/86400000. + 2440587.5;
    qsizetype lo = 0, hi = table.size() - 1;
    while (hi - lo > 1) {
        const auto mid = (lo + hi) / 2;
        if (table.at(mid).toArray().at(0).toDouble() <= jd) lo = mid;
        else hi = mid;
    }
    const auto a = table.at(lo).toArray(), b = table.at(hi).toArray();
    const double t = std::clamp((jd-a[0].toDouble())/(b[0].toDouble()-a[0].toDouble()), 0., 1.);
    return (1-t)*a[1].toDouble() + t*b[1].toDouble();
}

double distance(QPointF a, QPointF b = {}) {
    return mn::stable::hypot(a.x()-b.x(),a.y()-b.y());
}

// Match NumPy's nearest-even conversion for mask lookups, crop sizes and
// SIFT de-duplication, including exactly half-way samples on both CPUs.
int nearestEven(double x) {
    const auto b=std::floor(x);
    const int n=int(b);
    const auto fraction=x-b;
    return n+(fraction>.5 || (fraction==.5 && (n&1)));
}

void append(Samples &values, QPointF p) {
    values.push_back(p.x());
    values.push_back(p.y());
}

QPointF sample(const double *points, int i) {
    return {points[2*i], points[2*i+1]};
}

Matrix compose(const Matrix &a, const Matrix &b) {
    Matrix result{};
    for (int row : {0, 3})
        for (int col = 0; col < 3; ++col)
            result[row+col] = a[row]*b[col] + a[row+1]*b[col+3] + (col == 2 ? a[row+2] : 0.);
    return result;
}

QPointF map(const Matrix &m, QPointF p) {
    return {m[0]*p.x()+m[1]*p.y()+m[2], m[3]*p.x()+m[4]*p.y()+m[5]};
}

QPointF unmap(const Matrix &m, QPointF p) {
    const double d = m[0]*m[4]-m[1]*m[3], x = p.x()-m[2], y = p.y()-m[5];
    return {(m[4]*x-m[1]*y)/d, (m[0]*y-m[3]*x)/d};
}

Matrix projection(int size) {
    const double center = (size-1)*.5;
    return {size*.47, 0, center, 0, size*.47, center};
}

double poseDifference(const Camera &a, const Camera &b, QSize size) {
    const double w = size.width(), h = size.height();
    double difference = 0;
    for (auto p : {QPointF(w*.5,h*.5), QPointF(w*.75,h*.5), QPointF(w*.5,h*.75)})
        difference += distance(p, b.pixel(unmap(a.m, p)));
    return difference/3;
}

Solution solution(const Camera &camera, QString method, double rms, int count, double coverage,
                  QJsonObject details = {}) {
    camera.validate();
    const auto &m = camera.m;
    QJsonObject report{{"method", method}, {"rms", rms}, {"rms_px", rms}, {"matches", count},
                       {"coverage", coverage}, {"mirrored", m[0]*m[4]-m[1]*m[3] < 0}};
    if (method!="manual") report["image_inliers"]=count;
    if (!details.isEmpty()) report["refinement"] = details;
    return {camera, report};
}

struct Anchor {
    const Feature *feature;
    QPointF model, target;
};

QList<Anchor> anchors(const Project &project, const Catalog &catalog, const Camera &camera,
                      bool confirmedOnly) {
    QList<Anchor> result;
    for (const auto &entry : project.anchors()) {
        auto item = entry.toObject();
        if (!item["enabled"].toBool(true) || (confirmedOnly && item["source"] == "automatic")) continue;
        const auto *feature = catalog.find(item["id"].toString());
        if (!feature) fail(ui("参考点的地名已不在地名库中。", "Unknown feature in reference points."));
        auto model = camera.model(surface(feature->lat, feature->lon));
        if (!model) fail(ui("参考点位于月球背面，请核对日期和地名。", "Reference point on the far side. Check the date and feature."));
        const auto target=point(item["pixel"]);
        if (!std::isfinite(target.x()) || !std::isfinite(target.y()) || target.x()<0 || target.y()<0 ||
            target.x()>=project.image.width() || target.y()>=project.image.height())
            fail(ui("参考点不在照片范围内，请重新取点。","Control point outside the photograph. Pick it again."));
        result.append({feature,*model,target});
    }
    return result;
}

// All user-confirmed points constrain a new solution, including after view or lens refinement.
bool consistent(Solution &result, const QList<Anchor> &known, QSize size) {
    if (known.isEmpty()) return true;
    const double limit = std::max({15., std::min(size.width(),size.height())*.012, 3*result.report["rms"].toDouble()});
    QJsonArray ids,errors;
    for (const auto &anchor : known) {
        auto p = result.camera.project(surface(anchor.feature->lat,anchor.feature->lon));
        if (!p || distance(*p, anchor.target) > limit) return false;
        ids.append(anchor.feature->id);
        errors.append(distance(*p, anchor.target));
    }
    auto detail=result.report["reference_points"].toObject();
    detail["reference_ids"]=ids;
    detail["reference_errors_px"]=errors;
    result.report["reference_points"]=detail;
    return true;
}

// Native functions require tightly packed rows. Grayscale QImage rows can have 1–3 bytes of padding.
struct Frame {
    QImage image;
    QImage maskStorage;
    QByteArray valid;

    explicit Frame(const Project &project) : image(project.pixels()) {
        if (image.isNull() || width()<16 || height()<16)
            fail(ui("照片太小，无法识别。", "Image too small for identification."));
        if (image.format()!=QImage::Format_RGBA8888) image = image.convertToFormat(QImage::Format_RGBA8888);
        if (image.bytesPerLine()!=4*width()) image = image.copy();
        const QImage mask = project.mask();
        if (mask.isNull()) return;
        const auto byteCount=qsizetype(width())*height();
        if (mask.bytesPerLine()==width()) {
            // Keep the owner alive for the read-only, padding-free view.
            maskStorage=mask;
            valid=QByteArray::fromRawData(reinterpret_cast<const char *>(mask.constBits()),byteCount);
        } else {
            valid.resize(byteCount);
            for (int y=0; y<height(); ++y)
                std::memcpy(valid.data()+qsizetype(y)*width(), mask.constScanLine(y), width());
        }
    }
    Frame() = default;
    int width() const { return image.width(); }
    int height() const { return image.height(); }
    int extent() const { return std::max(width(),height()); }
    const uchar *pixels() const { return image.constBits(); }
    const uchar *mask() const { return valid.isEmpty() ? nullptr : reinterpret_cast<const uchar *>(valid.constData()); }
    bool included(int x, int y) const { return valid.isEmpty() || valid[qsizetype(y)*width()+x]; }
    bool fullyMasked() const {
        return !valid.isEmpty() && std::none_of(valid.cbegin(),valid.cend(),[](char x){return x!=0;});
    }

    // A partial arc is allowed to run off the photograph. Every in-frame
    // sample, including the centre, must still respect the user's mask.
    bool accepts(const MNCandidate &c,int bottom=-1) const {
        if (valid.isEmpty()) return true;
        if (bottom<0) bottom=height();
        auto allowed=[&](double x,double y) {
            if (x<0 || y<0 || x>=width() || y>=bottom) return true;
            return included(std::min(nearestEven(x),width()-1),std::min(nearestEven(y),bottom-1));
        };
        if (!allowed(c.x,c.y)) return false;
        const double ct=mn::stable::cos(c.angle*degree), st=mn::stable::sin(c.angle*degree);
        for (int i=0;i<64;++i) {
            const double phase=360*degree*i/64, a=c.major*mn::stable::cos(phase), b=c.minor*mn::stable::sin(phase);
            if (!allowed(c.x+a*ct-b*st,c.y+a*st+b*ct)) return false;
        }
        return true;
    }

    // A read-only view for OpenCV operations that support a row stride.
    // The owning frame must outlive the view.
    cv::Mat rgba(QRect rect) const {
        Q_ASSERT(!rect.isEmpty() && image.rect().contains(rect));
        return {rect.height(),rect.width(),CV_8UC4,
                const_cast<uchar *>(image.constScanLine(rect.y())+4*rect.x()),
                size_t(image.bytesPerLine())};
    }
    QByteArray croppedMask(QRect rect) const {
        if (valid.isEmpty() || rect==image.rect()) return valid;
        QByteArray packed(qsizetype(rect.width())*rect.height(),Qt::Uninitialized);
        for (int y=0; y<rect.height(); ++y)
            std::memcpy(packed.data()+qsizetype(y)*rect.width(),
                        valid.constData()+qsizetype(y+rect.y())*width()+rect.x(),rect.width());
        return packed;
    }
    Frame crop(QRect rect) const {
        if (rect==image.rect()) return *this;
        Frame portion;
        portion.image=image.copy(rect);
        if (portion.image.isNull()) fail(ui("图像内存分配失败。","Image allocation failed."));
        portion.valid=croppedMask(rect);
        return portion;
    }
    Frame reduced(int maximum,QRect rect={}) const {
        if (rect.isNull()) rect=image.rect();
        const int extent=std::max(rect.width(),rect.height());
        if (extent<=maximum) return crop(rect);
        const double factor=double(maximum)/extent;
        const int w=std::max(1,nearestEven(rect.width()*factor)),h=std::max(1,nearestEven(rect.height()*factor));
        Frame small;
        small.image=QImage(w,h,QImage::Format_RGBA8888);
        if (small.image.isNull()) fail(ui("图像内存分配失败。","Image allocation failed."));
        cv::Mat target(h,w,CV_8UC4,small.image.bits(),size_t(small.image.bytesPerLine()));
        cv::resize(rgba(rect),target,target.size(),0,0,cv::INTER_AREA);
        if (!valid.isEmpty()) {
            small.valid.resize(w*h);
            for (int y=0; y<h; ++y) {
                const auto *row=valid.constData()+(rect.y()+qint64(y)*rect.height()/h)*width()+rect.x();
                auto *out=small.valid.data()+y*w;
                for (int x=0; x<w; ++x)
                    out[x]=row[qint64(x)*rect.width()/w];
            }
        }
        return small;
    }
};

using Prepared=std::unique_ptr<MNPrepared,decltype(&mn_prepared_destroy)>;

Prepared prepare(const Frame &photo,MNTask *task,bool terrain=false) {
    Error error{};
    Prepared result(mn_prepare_photo(photo.pixels(),photo.width(),photo.height(),4,photo.mask(),
                                     terrain ? .01 : .02,task,error.data()),mn_prepared_destroy);
    checkpoint(task);
    return result;
}

struct Match : MNMatch {
    Match() : MNMatch{} {}
    Match(const Match &) = delete;
    Match &operator=(const Match &) = delete;
    ~Match() { mn_match_destroy(this); }
    Matrix affine() const {
        Matrix m;
        std::copy_n(matrix,6,m.begin());
        return m;
    }
    bool fit(const QImage &reference, const Prepared &photo, MNTask *task) {
        return fit(reference.constBits(),reference.size(),4,photo,task,false,nullptr);
    }
    bool fitTerrain(const cv::Mat &tile, const Prepared &photo, MNTask *task, Match *runnerUp) {
        CV_Assert(tile.type()==CV_8U);
        const auto packed=tile.isContinuous() ? tile : tile.clone();
        return fit(packed.data,{packed.cols,packed.rows},1,photo,task,true,runnerUp);
    }
private:
    bool fit(const uchar *reference,QSize size,int channels,const Prepared &photo,MNTask *task,
             bool terrain,Match *runnerUp) {
        if (!photo) return false;
        Error error{};
        const bool ok=mn_match_prepared(reference,size.width(),size.height(),channels,
                                        photo.get(),terrain ? .8 : .75,terrain ? .25 : .35,
                                        task,this,runnerUp,error.data());
        checkpoint(task);
        return ok;
    }
};

#include "RegistrationCraters.inl"

QList<MNCandidate> detect(const Frame &photo, const QJsonObject &options, MNTask *task, bool rims,
                          const Frame *full=nullptr,QPoint origin={}) {
    checkpoint(task);
    if (photo.fullyMasked()) return {};
    Error error{};
    int count = 0;
    const int minimum = std::clamp(options["min_radius"].toInt(8),3,4000);
    const int maximum = std::clamp(options["max_radius"].toInt(180),minimum,4000);
    const int limit = rims ? 120 : std::clamp(options["max_candidates"].toInt(80),1,500);
    if (maximum<=minimum)
        fail(ui("最大半径必须大于最小半径。","Maximum radius must exceed minimum radius."));
    int bottom=photo.height();
    auto *raw=mn_crater_proposals(photo.pixels(),photo.width(),photo.height(),4,photo.mask(),
                                  minimum,maximum,std::clamp(options["sensitivity"].toInt(50),0,100),
                                  rims,&bottom,task,&count,error.data());
    const std::unique_ptr<MNCandidate,decltype(&mn_free)> owner(raw,mn_free);
    checkpoint(task);
    if (!raw && error[0]) fail(ui(QString::fromUtf8(error.data())));
    const auto &original=full ? *full : photo;
    const LunarSurface surface(original);
    if (surface.mask.empty()) return {};
    QList<MNCandidate> proposals;
    for (int i=0;raw && i<count;++i) proposals.append(raw[i]);
    proposals.append(largeRims(photo,bottom,rims ? 8 : minimum,rims ? photo.extent() : maximum,task));
    if (!rims) {
        std::stable_sort(proposals.begin(),proposals.end(),[](const auto &a,const auto &b) {
            if (a.score!=b.score) return a.score>b.score;
            if ((a.method==0)!=(b.method==0)) return a.method==0;
            if (a.major!=b.major) return a.major>b.major;
            return a.y!=b.y ? a.y<b.y : a.x<b.x;
        });
    }
    QList<MNCandidate> result;
    for (auto candidate:std::as_const(proposals)) {
        candidate.x+=origin.x();
        candidate.y+=origin.y();
        if (!original.accepts(candidate) || !surface.surrounds(candidate)) continue;
        auto duplicate=[&](const MNCandidate &other) {
            const double d=mn::stable::hypot(candidate.x-other.x,candidate.y-other.y);
            if (rims) return d<.45*std::min(candidate.major,other.major) &&
                             candidate.major/other.major>.5 && candidate.major/other.major<2;
            const double r=(candidate.major+candidate.minor)/2, s=(other.major+other.minor)/2;
            const double tolerance=candidate.method==1 && other.method==1 ? .85 : .45;
            return d<tolerance*std::min(r,s) && r/s>.55 && r/s<1.8;
        };
        if (std::none_of(result.cbegin(),result.cend(),duplicate)) result.append(candidate);
        if (!rims && result.size()>=limit) break;
    }
    if (rims) {
        std::stable_sort(result.begin(),result.end(),[](const auto &a,const auto &b){return a.major>b.major;});
        if (result.size()>limit) result.resize(limit);
    }
    return result;
}
} // namespace

// Bundle only the elevations that can affect labels in this photo. The snapshot
// travels with .moonlabel, so opening it on a second computer keeps the same anchors.
QJsonObject reliefSnapshot(const Catalog &catalog, const Camera &camera, QSize size, const Elevation &dem,
                           const QString &sourceName, MNTask *task) {
    const double scale=camera.zoom(), margin=std::max(4.,45*scale/radius);
    const double minDiameter=std::max({35.,6*dem.resolutionKm(),.055*std::min(size.width(),size.height())*radius/scale});
    QJsonObject points, rims;
    int index=0;
    for (const auto &feature : catalog.features) {
        if ((index++%128)==0) checkpoint(task);
        const auto center=surface(feature.lat,feature.lon);
        const auto p=camera.project(center);
        if (!p || p->x() < -margin || p->y() < -margin ||
            p->x()>=size.width()+margin || p->y()>=size.height()+margin) continue;
        double height=dem.sample(feature.lat,feature.lon);
        if (!std::isfinite(height) || std::abs(height)>15) continue;
        points[feature.id]=QJsonArray{feature.lat,feature.lon,height};
        if (feature.diameter<minDiameter ||
            (feature.kind!="Crater, craters" && feature.kind!="Satellite Feature")) continue;
        const Vec east{-mn::stable::sin(feature.lon*degree),mn::stable::cos(feature.lon*degree),0};
        const Vec north=center.cross(east);
        const double angle=feature.diameter/(2*radius);
        QJsonArray ring;
        for (int j=0; j<=96; ++j) {
            const double t=360*degree*j/96.;
            const Vec tangent=north*mn::stable::cos(t)+east*mn::stable::sin(t);
            const Vec edge=center*mn::stable::cos(angle)+tangent*mn::stable::sin(angle);
            const double lat=mn::stable::asin(std::clamp(edge.z,-1.,1.))/degree, lon=mn::stable::atan2(edge.y,edge.x)/degree;
            const double h=dem.sample(lat,lon);
            if (!std::isfinite(h) || std::abs(h)>15) break;
            ring.append(QJsonArray{lat,lon,h});
        }
        if (ring.size()==97)
            rims[feature.id]=QJsonObject{{"feature",QJsonArray{feature.lat,feature.lon,feature.diameter}},
                                         {"coordinates",ring}};
    }
    return {{"source",sourceName},{"resolution_km",dem.resolutionKm()},{"points",points},{"rims",rims}};
}

Geometry ephemeris(const Project &project) {
    const auto date = QDateTime::fromString(project.json["utc"].toString(),Qt::ISODate);
    if (!date.isValid() || date.timeSpec()==Qt::LocalTime)
        fail(ui("请核对拍摄时间（UTC）。", "Check capture time (UTC)."));
    const auto where = project.json["observer"].toObject();
    const auto lat = where["latitude"], lon = where["longitude"];
    const bool topocentric = lat.isDouble() && lon.isDouble();
    if (lat.isDouble()!=lon.isDouble() || std::abs(lat.toDouble())>90 || std::abs(lon.toDouble())>180)
        fail(ui("拍摄地点无效。", "Invalid observer location."));
    const auto folder = QFileInfo(resource("de421.bsp")).absolutePath().toUtf8();
    const auto utc = date.toUTC().toString(Qt::ISODateWithMs).toLatin1();
    Geometry g{};
    Error error{};
    require(mn_ephemeris(folder.constData(),utc.constData(),lat.toDouble(),lon.toDouble(),
                         topocentric,topocentric ? deltaT(date) : 0.,g.data(),error.data()),error);
    return g;
}

QImage atlas(const Geometry &geometry, int size, MNTask *task) {
    checkpoint(task);
    static const QImage texture = readPhoto(resource("moon_albedo_2k.jpg")).convertToFormat(QImage::Format_RGBA8888);
    double valid = 0;
    Error error{};
    auto *rgba = mn_albedo_atlas(texture.constBits(),texture.width(),texture.height(),geometry.data(),
                                size,task,&valid,error.data());
    require(rgba,error);
    return QImage(rgba,size,size,QImage::Format_RGBA8888,mn_free,rgba);
}

QList<MNCandidate> craters(const Project &project,MNTask *task,QRectF viewport) {
    checkpoint(task);
    const Frame photo(project);
    const auto settings=project.json["crater_detection"].toObject();
    QRect region=photo.image.rect();
    if (!viewport.isNull()) region=viewport.intersected(QRectF(region)).toAlignedRect();
    if (region.width()<32 || region.height()<32)
        fail(ui("检测区域太小，请扩大视野。","Detection region too small. Zoom out and try again."));
    if (region==photo.image.rect()) return detect(photo,settings,task,false);
    return detect(photo.crop(region),settings,task,false,&photo,region.topLeft());
}
Solution manual(const Project &project, const Catalog &catalog, int mirror) {
    Camera camera;
    camera.g = ephemeris(project);
    const auto selected = anchors(project,catalog,camera,false);
    const int n = int(selected.size());
    if (mirror < -1 || mirror > 1) fail(ui("镜像选项无效。", "Invalid mirror option."));
    if (mirror==-1 && n<3) fail(ui("请先确认至少三个分散的参考点。", "Confirm at least three well-spaced reference points."));
    if (n<2) fail(ui("请先确认至少两个参考点。", "Confirm at least two reference points."));
    Samples source, target, residuals(n), checks(n);
    for (const auto &a : selected) {
        append(source,a.model);
        append(target,a.target);
    }
    int suspect = -1;
    double rms = 0;
    Error error{};
    auto fit=[&] {
        require(mn_fit_similarity(source.data(),target.data(),n,mirror,camera.m.data(),&rms,
                                  residuals.data(),checks.data(),&suspect,error.data()),error);
    };
    fit();
    // A spherical fit bounds the snapshot. Fit again using exactly the same elevated
    // centres and projected crater outlines that will be displayed by the editor.
    QJsonObject relief;
    std::optional<Elevation> dem;
    try {
        dem.emplace(project);
    } catch (const std::runtime_error &) {
        // Optional terrain must not invalidate an otherwise usable manual solution.
    }
    if (dem && !project.image.isNull()) {
        const auto path=project.json["terrain"].toObject()["dem_path"].toString();
        relief=reliefSnapshot(catalog,camera,project.image.size(),*dem,
                              path.isEmpty() ? "LDEM_16" : QFileInfo(path).fileName(),nullptr);
        Project provisional=project;
        provisional.camera=camera;
        provisional.json["projection_surface"]="terrain";
        provisional.json["annotation_relief"]=relief;
        provisional.json.remove("terrain_rims");
        source.clear();
        for (const auto &a : selected) {
            auto p=annotationAnchor(provisional,*dem,*a.feature);
            append(source,p ? unmap(camera.m,*p) : a.model);
        }
        fit();
    }
    auto result = solution(camera,"manual",rms,n,0);
    if (!relief.isEmpty()) result.report["annotation_relief"]=relief;
    QJsonArray offsets, validation;
    for (int i=0; i<n; ++i) {
        offsets.append(residuals[i]);
        validation.append(std::isfinite(checks[i]) ? QJsonValue(checks[i]) : QJsonValue::Null);
    }
    result.report["residuals"] = offsets;
    result.report["checks"] = validation;
    result.report["suspect"] = suspect;
    return result;
}

namespace {
constexpr int atlasSize = 1600;
using Candidate = std::optional<Solution>;

QByteArray luminance(const QImage &image) {
    QByteArray gray(qsizetype(image.width())*image.height(), Qt::Uninitialized);
    auto *out = gray.data();
    for (int y=0; y<image.height(); ++y) {
        const auto *pixel = image.constScanLine(y);
        for (int x=0; x<image.width(); ++x, pixel+=4)
            *out++ = char((299*pixel[0]+587*pixel[1]+114*pixel[2]+500)/1000);
    }
    return gray;
}

// A strong sparse match alone cannot distinguish repeated crater patterns.
struct Agreement {
    double light = -1, detail = -1;
    bool accepts(int count, double coverage) const {
        return (light>=.6 && detail>=.25 && count>=24 && coverage>=.06) ||
               (light>=.59 && detail>=.3 && count>=32 && coverage>=.15);
    }
    QJsonObject evidence(int count) const {
        return {{"light_correlation",light},{"detail_correlation",detail},{"score",count*(light+detail)}};
    }
};

Agreement agreement(const QByteArray &gray, QSize size, const Frame &photo, const Matrix &matrix) {
    double scores[2]{};
    Error err{};
    if (!mn_dense_agreement(reinterpret_cast<const uchar *>(gray.constData()),size.width(),size.height(),
                            photo.pixels(),photo.width(),photo.height(),4,matrix.data(),photo.mask(),scores,err.data()))
        return {};
    return {scores[0],scores[1]};
}

std::optional<Limb> limb(const Frame &photo, MNTask *task,QRect region={}) {
    checkpoint(task);
    if (region.isNull()) region=photo.image.rect();
    // mn_limb's first step is RGBA -> gray. Convert the strided source
    // directly to a packed gray ROI instead of copying a full-size RGBA crop.
    cv::Mat gray;
    if (region!=photo.image.rect()) cv::cvtColor(photo.rgba(region),gray,cv::COLOR_RGBA2GRAY);
    const auto mask=photo.croppedMask(region);
    Limb measured;
    Error err{};
    bool ok=mn_limb(gray.empty() ? photo.pixels() : gray.data,region.width(),region.height(),gray.empty() ? 4 : 1,
                    mask.isEmpty() ? nullptr : reinterpret_cast<const uchar *>(mask.constData()),
                    task,measured.data(),err.data());
    checkpoint(task);
    if (!ok) return {};
    return measured;
}

// Test the limb independently only when the illuminated arc is actually in the frame.
std::optional<Limb> observedLimb(const Frame &photo, const Camera &camera, MNTask *task) {
    const double zoom=camera.zoom(), x=camera.m[2], y=camera.m[5];
    if (zoom<50) return {};
    if (x-zoom<0 || y-zoom<0 || x+zoom>=photo.width() || y+zoom>=photo.height()) {
        const auto sun = camera.axis(9);
        const double margin = camera.axis(0).dot(sun)>.98 ? .02 : .15;
        int lit=0, inside=0;
        for (int i=0; i<720; ++i) {
            const QPointF circle(mn::stable::cos(i*.5*degree),mn::stable::sin(i*.5*degree));
            auto v = camera.inverse(camera.pixel(circle*.999));
            if (!v || v->dot(sun)<=margin) continue;
            ++lit;
            const auto p = camera.pixel(circle);
            if (p.x()>3 && p.y()>3 && p.x()<photo.width()-4 && p.y()<photo.height()-4) ++inside;
        }
        if (lit<240 || inside<lit*.95) return {};
    }
    const auto left = std::max(0,int(std::floor(x-1.1*zoom))), top = std::max(0,int(std::floor(y-1.1*zoom)));
    const auto right = std::min(photo.width(),int(std::ceil(x+1.1*zoom)));
    const auto bottom = std::min(photo.height(),int(std::ceil(y+1.1*zoom)));
    if (right<=left || bottom<=top) return {};
    auto result = limb(photo,task,{left,top,right-left,bottom-top});
    if (result) {
        (*result)[0] += left;
        (*result)[1] += top;
    }
    return result;
}

double limbError(const Camera &camera,const Limb &edge) {
    const double ratio=radius/camera.g[12];
    const double disk = camera.zoom()/std::sqrt(1-ratio*ratio);
    const double center = mn::stable::hypot(camera.m[2]-edge[0],camera.m[5]-edge[1]);
    return mn::stable::hypot(center/std::sqrt(2.),disk-edge[2]);
}

bool agreesWithLimb(const Camera &camera, const Limb &edge) {
    return limbError(camera,edge)<=std::max({3.,edge[2]*.008,4*edge[3]});
}
// Compare every candidate with the same photographic foreground. Terrain
// retrieval samples its reduced working image but checks the original mask.
struct Foreground {
    QList<QPointF> points;
    bool valid;

    Foreground(const Frame &photo,const Frame &work) {
        std::array<uchar,60*54> samples;
        valid=mn_atlas_foreground(work.pixels(),work.width(),nearestEven(work.height()*.93),samples.data());
        if (!valid) return;
        const int w=photo.width(), h=nearestEven(photo.height()*.93);
        points.reserve(samples.size());
        for (int i=0; i<60*54; ++i) {
            if (samples[i]<=30) continue;
            const double x=(i%60+.5)*w/60, y=(i/60+.5)*h/54;
            if (photo.included(std::min(w-1,nearestEven(x)),std::min(photo.height()-1,nearestEven(y))))
                points.append(QPointF(x,y));
        }
    }
    bool inside(const Camera &camera) const {
        if (!valid) return false;
        // If all samples are dark the foreground test is inconclusive. The
        // independent sparse, dense and coverage gates still apply.
        int outside=0;
        for (auto p : points) {
            const auto unit=unmap(camera.m,p);
            if (QPointF::dotProduct(unit,unit)>=1.015*1.015 && ++outside*20>points.size()) return false;
        }
        return true;
    }
};

bool containsForeground(const Frame &photo,const Camera &camera) {
    return Foreground(photo,photo).inside(camera);
}

struct Refinement {
    Camera camera;
    double rms=0, coverage=0, before=0, after=0;
    int heldOut=0;
    QJsonObject details;
};

std::optional<Refinement> refine(const Camera &camera, QSize size, const Samples &source,
                                 const double *target, double bound, const double *vertices=nullptr,
                                 bool cameraOnly=false) {
    const int count = int(source.size()/2);
    if (count<40) return {};
    Refinement out;
    double e[7]{}, folds[36]{};
    Error err{};
    if (!mn_refine_view(camera.g.data(),camera.m.data(),source.data(),target,vertices,count,
                        size.width(),size.height(),bound,cameraOnly,out.camera.g.data(),
                        out.camera.m.data(),e,folds,err.data())) return {};
    out.rms=e[0]; out.coverage=e[1]; out.before=e[2]; out.after=e[3];
    QJsonArray validation;
    for (int i=0; i<int(e[6]); ++i) {
        auto *f=folds+4*i;
        out.heldOut += int(f[1]);
        validation.append(QJsonObject{{"cell",f[0]},{"count",f[1]},{"before_px",f[2]},{"after_px",f[3]}});
    }
    out.details = {{"view_offset_deg",QJsonArray{e[4],e[5]}},{"validation_folds",validation},
                   {"working_shape",QJsonArray{size.height(),size.width()}},{"points",count},{"coverage",e[1]},
                   {"validation_before_px",e[2]},{"validation_after_px",e[3]}};
    return out;
}

// Score held-out observations in the photographed disk's bounding box.
// Blank sky around a small Moon provides no independent spatial evidence.
std::optional<Refinement> refineAtlas(const Camera &reference,const Camera &camera,const Match &match,
                                      QSize size,const std::optional<Limb> &edge) {
    const double r=camera.zoom();
    const double left=std::max(0.,camera.m[2]-r), top=std::max(0.,camera.m[5]-r);
    const double w=std::min(double(size.width()),camera.m[2]+r)-left;
    const double h=std::min(double(size.height()),camera.m[5]+r)-top;
    if (w<1 || h<1) return {};
    const double scale=std::min(1.,1200/std::max(w,h));
    const QPointF origin(left,top);
    Camera work=camera;
    work.m=compose({scale,0,-left*scale,0,scale,-top*scale},camera.m);
    std::set<std::array<int,4>> seen;
    std::vector<int> keep;
    auto key=[](double value){return nearestEven(value*8);};
    for (int i=0;i<match.count;++i) {
        const auto p=sample(match.source,i), q=sample(match.target,i);
        if (distance(unmap(reference.m,p))>=.92) continue;
        if (seen.insert({key(p.x()),key(p.y()),key(q.x()),key(q.y())}).second) keep.push_back(i);
    }
    if (keep.size()<40) return {};
    const int count=std::min(1000,int(keep.size()));
    Samples source,target;
    for (int j=0;j<count;++j) {
        const int i=keep[j*(keep.size()-1)/(count-1)];
        append(source,work.pixel(unmap(reference.m,sample(match.source,i))));
        append(target,(sample(match.target,i)-origin)*scale);
    }
    auto fit=refine(work,{nearestEven(w*scale),nearestEven(h*scale)},source,target.data(),edge ? 3. : 1.25);
    if (!fit) return {};
    fit->camera.m=compose({1/scale,0,left,0,1/scale,top},fit->camera.m);
    fit->rms/=scale;
    if (edge) {
        const double before=limbError(camera,*edge),after=limbError(fit->camera,*edge);
        const double tolerance=std::max({2.5,(*edge)[2]*.006,(*edge)[3]*3});
        const auto offset=point(fit->details["view_offset_deg"]);
        if (after>tolerance || (distance(offset)>1.25 && after>before*.85)) return {};
        fit->details["limb_before_px"]=before;
        fit->details["limb_after_px"]=after;
        fit->details["limb_fit_rms_px"]=(*edge)[3];
        fit->details["limb_samples"]=(*edge)[4];
    }
    fit->details["validation_before_px"]=fit->before/scale;
    fit->details["validation_after_px"]=fit->after/scale;
    QJsonArray checks;
    for (const auto &item:fit->details["validation_folds"].toArray()) {
        auto fold=item.toObject();
        for (const auto *key:{"before_px","after_px"}) fold[key]=fold[key].toDouble()/scale;
        checks.append(fold);
    }
    fit->details["validation_folds"]=checks;
    return fit;
}

// Near full Moon, a compact crop may have enough albedo structure to recover a small
// pointing error. The downsampled solve can propose a view but never supplies the final fit.
Candidate partialAtlas(const Frame &photo,const Camera &reference,QImage rendered,
                       const Prepared &original,MNTask *task) {
    const auto small=photo.reduced(512);
    Match seed;
    if (!seed.fit(rendered,prepare(small,task),task) || seed.count<80 || seed.count<.45*seed.matches || seed.coverage<.25) return {};
    rendered={}; // The refined view will use its own atlas.
    Camera estimate=reference;
    estimate.m=compose(seed.affine(),reference.m);
    if (estimate.zoom()<=.65*small.extent()) return {};
    QSet<QPoint> sources, targets;
    Samples source, target;
    auto key=[](QPointF p) { return QPoint(nearestEven(p.x()*8),nearestEven(p.y()*8)); };
    for (int i=0; i<seed.matches; ++i) {
        auto a=sample(seed.source_matches,i), b=sample(seed.target_matches,i);
        auto unit=unmap(reference.m,a), predicted=estimate.pixel(unit);
        if (distance(unit)>=.92 || distance(predicted,b)>=10 || sources.contains(key(a))) continue;
        sources.insert(key(a));
        if (targets.contains(key(b))) continue;
        targets.insert(key(b));
        append(source,predicted);
        append(target,b);
    }
    if (source.size()<160) return {};
    if (source.size()>2000) {
        for (size_t i=0; i<1000; ++i) {
            const size_t j=i*(source.size()/2-1)/999;
            for (size_t offset : {0,1}) {
                source[2*i+offset]=source[2*j+offset];
                target[2*i+offset]=target[2*j+offset];
            }
        }
        source.resize(2000);
        target.resize(2000);
    }
    checkpoint(task);
    const auto fit=refine(estimate,small.image.size(),source,target.data(),3);
    if (!fit || fit->heldOut<80 || fit->after>std::min(1.5,.75*fit->before)) return {};
    auto freshAtlas=atlas(fit->camera.g,atlasSize,task);
    Match fresh;
    if (!fresh.fit(freshAtlas,original,task) || fresh.mirrored!=seed.mirrored || fresh.count<80 ||
        fresh.count<.6*fresh.matches || fresh.coverage<.3) return {};
    auto camera=fit->camera;
    camera.m=compose(fresh.affine(),reference.m);
    auto reduced=camera;
    const double sx=double(small.width())/photo.width(), sy=double(small.height())/photo.height();
    const Matrix down{sx,0,(sx-1)*.5,0,sy,(sy-1)*.5};
    reduced.m=compose(down,camera.m);
    if (poseDifference(fit->camera,reduced,small.image.size())>2 || !containsForeground(photo,camera)) return {};
    const auto edge=observedLimb(photo,camera,task);
    if (edge && !agreesWithLimb(camera,*edge)) return {};
    auto dense=agreement(luminance(freshAtlas),freshAtlas.size(),small,compose(down,fresh.affine()));
    if (dense.light<.6 || dense.detail<.35) return {};
    auto details=fit->details;
    details["light_correlation"]=dense.light;
    details["detail_correlation"]=dense.detail;
    return solution(camera,"LROC / spatially validated partial field / JPL DE421",fresh.rms,fresh.count,fresh.coverage,details);
}

QJsonObject lensEvidence(const double *e,const double *folds) {
    QJsonArray checks;
    for (int i=0;i<9 && folds[4*i+1]>0;++i) {
        const auto *f=folds+4*i;
        checks.append(QJsonObject{{"cell",f[0]},{"count",f[1]},{"median_px",f[2]},{"within_4px",f[3]}});
    }
    return {{"limb_p95_px",e[3]},{"limb_arc_deg",e[4]},{"view_offset_deg",QJsonArray{e[5],e[6]}},
            {"validation_folds",checks}};
}
Candidate refineEdges(const Frame &photo, const Camera &reference, const Match &match,
                      const Camera &accepted, const double *offsets, MNTask *task) {
    const double factor=std::min(1.,1800./photo.extent());
    const QSize size(nearestEven(photo.width()*factor),nearestEven(photo.height()*factor));
    auto gray=luminance(renderTerrain(Elevation(QString{},task),accepted,size,task,false,
                                      {double(size.width())/photo.width(),double(size.height())/photo.height()}));
    Error error{};
    Match edges;
    require(mn_eyepiece_edge_matches(reinterpret_cast<const uchar *>(gray.constData()),size.width(),size.height(),
                                      photo.pixels(),photo.width(),photo.height(),photo.mask(),
                                      std::max(12.,accepted.scale*.03),task,&edges,error.data()),error);
    Samples source(match.source_matches,match.source_matches+2*match.matches);
    Samples target(match.target_matches,match.target_matches+2*match.matches);
    for (int i=0; i<edges.count; ++i) {
        auto v=accepted.inverse(sample(edges.source,i));
        if (!v) continue;
        auto position=reference.project(*v);
        if (!position) continue;
        append(source,*position);
        append(target,sample(edges.target,i));
    }
    double lens[]={accepted.center.x(),accepted.center.y(),accepted.scale,accepted.k};
    double updated[5]{}, e[14]{}, folds[36]{};
    Camera camera;
    int status=mn_refine_eyepiece_edges(reference.g.data(),reference.m.data(),accepted.m.data(),lens,offsets,
                                        source.data(),target.data(),match.matches,int(source.size()/2),
                                        photo.pixels(),photo.width(),photo.height(),photo.mask(),task,
                                        camera.g.data(),camera.m.data(),updated,e,folds,error.data());
    checkpoint(task);
    if (status==2) return {};
    require(status==1,error);
    camera.center={updated[0],updated[1]};
    camera.scale=updated[2];
    camera.k=updated[3];
    camera.k2=updated[4];
    auto details=lensEvidence(e,folds);
    details["edge_refinement"]=QJsonObject{{"status","accepted"},{"terrain_matches",e[7]},
        {"median_before_px",e[8]},{"median_after_px",e[9]},{"limb_training_points",e[10]},
        {"limb_validation_points",e[11]},{"heldout_limb_p95_px",e[12]}};
    return solution(camera,"LROC / terrain-supported eyepiece edge correction",e[0],int(e[1]),e[2],details);
}

Candidate optical(const Frame &photo, const Camera &reference, const Match &match,
                  const std::optional<Limb> &edge, MNTask *task) {
    Camera camera;
    double lens[4]{}, e[7]{},folds[36]{};
    Error error{};
    auto matrix=compose(match.affine(),reference.m);
    if (!mn_eyepiece_checked(reference.g.data(),reference.m.data(),matrix.data(),match.source_matches,match.target_matches,
                     match.matches,match.count,match.coverage,photo.pixels(),photo.width(),photo.height(),4,
                     photo.mask(),edge ? edge->data() : nullptr,task,camera.g.data(),camera.m.data(),lens,e,folds,error.data())) {
        checkpoint(task);
        return {};
    }
    camera.center={lens[0],lens[1]};
    camera.scale=lens[2];
    camera.k=lens[3];
    auto details=lensEvidence(e,folds);
    if (camera.k>=.08 && e[3]>std::max(3.,camera.scale*.004) && reference.axis(0).dot(reference.axis(9))<=.98) {
        try {
            auto better=refineEdges(photo,reference,match,camera,e+5,task);
            if (better) return better;
        } catch (const std::runtime_error &problem) {
            checkpoint(task);
            details["edge_refinement"]=QJsonObject{{"status","not_adopted"},{"reason",QString::fromUtf8(problem.what())}};
        }
    }
    return solution(camera,"LROC / spatially validated eyepiece distortion",e[0],int(e[1]),e[2],details);
}

Candidate textureMatch(const Project &project,const Frame &photo,const Camera &reference,MNTask *task) {
    const auto prepared=prepare(photo,task);
    if (!prepared) return {};
    auto rendered=atlas(reference.g,atlasSize,task);
    Match match;
    if (!match.fit(rendered,prepared,task) || match.count<24 || match.count<.45*match.matches) {
        if (photo.extent()>=1024 && reference.axis(0).dot(reference.axis(9))>=.8)
            return partialAtlas(photo,reference,std::move(rendered),prepared,task);
        return {};
    }
    Camera camera=reference;
    camera.m=compose(match.affine(),reference.m);
    const auto edge=observedLimb(photo,camera,task);
    double coverage=match.coverage;
    if (edge) {
        const double area=double(photo.width())*photo.height(), diameter=2*(*edge)[2];
        coverage *= area/std::min(area,diameter*diameter);
    }
    if (coverage<.04) return {};

    auto refined=refineAtlas(reference,camera,match,photo.image.size(),edge);
    if (refined) camera=refined->camera;
    if ((!edge || agreesWithLimb(camera,*edge)) && containsForeground(photo,camera))
        return solution(camera,"LROC / symmetric SIFT / JPL DE421",refined ? refined->rms : match.rms,
                        match.count,match.coverage,refined ? refined->details : QJsonObject{});
    if (project.json["capture_mode"]=="direct") return {};
    if (auto result=optical(photo,reference,match,edge,task)) return result;
    if (!edge || match.count<64) return {};

    // With eyepiece distortion the first rigid warp can still move the
    // outer features by several pixels. Allow one correction of that warp.
    // Always sample the original atlas and independently validate each fit.
    auto coarse=match.affine();
    for (int pass=0;pass<2;++pass) {
        Match fresh;
        Error error{};
        const bool ok=mn_realign_prepared(rendered.constBits(),rendered.width(),rendered.height(),4,
                                           prepared.get(),coarse.data(),task,&fresh,error.data());
        checkpoint(task);
        if (!ok || fresh.mirrored!=match.mirrored || fresh.count<64) return {};
        auto aligned=reference;
        const auto corrected=fresh.affine();
        aligned.m=compose(corrected,reference.m);
        const auto observed=observedLimb(photo,aligned,task);
        if (!observed) return {};
        if (auto result=optical(photo,reference,fresh,observed,task)) {
            result->report["method"]=result->report["method"].toString()+" / rigid-aligned rematch";
            return result;
        }
        if (corrected==coarse) break;
        coarse=corrected;
    }
    return {};
}

Candidate certifyLimbSeed(const Frame &photo, const Camera &seed, const Limb &edge,
                          const double *evidence, MNTask *task);

Candidate limbPose(const Frame &photo, Camera camera, MNTask *task) {
    auto edge=limb(photo,task);
    if (!edge) return {};
    auto reference=atlas(camera.g,256,task);
    double e[2]{};
    Error error{};
    const int status=mn_limb_seed(reference.constBits(),256,photo.pixels(),photo.width(),photo.height(),4,
                                  photo.mask(),camera.g.data(),edge->data(),task,camera.m.data(),e,error.data());
    if (!status) return {};
    if (status==2) {
        try { return certifyLimbSeed(photo,camera,*edge,e,task); }
        catch (const std::runtime_error &) { checkpoint(task); return {}; }
    }
    auto result=solution(camera,"lunar limb / phase + high-pass LROC / JPL",(*edge)[3],int((*edge)[4]),0.);
    result.report["texture_correlation"]=e[0];
    result.report["phase_correlation"]=e[1];
    result.report["limb_inliers"]=int((*edge)[4]);
    result.report["image_inliers"]=0;
    return result;
}

Candidate triangleMatch(const Frame &photo, Camera camera, const Catalog &catalog,
                        const QList<MNCandidate> &rims, MNTask *task) {
    if (rims.size()<7) return {};
    QList<const Feature *> selected;
    Samples points, radii;
    std::vector<int> named;
    for (const auto &feature : catalog.features) {
        if ((feature.kind!="Crater, craters" && feature.kind!="Satellite Feature") ||
            feature.diameter<3 || feature.diameter>250) continue;
        const auto p=camera.model(surface(feature.lat,feature.lon));
        if (!p || distance(*p)>=.98) continue;
        append(points,*p);
        radii.push_back(feature.diameter/(2*radius));
        named.push_back(feature.kind=="Crater, craters");
        selected.append(&feature);
    }
    if (selected.size()<7) return {};
    Error error{};
    Match match;
    double score=0;
    if (!mn_triangles(points.data(),radii.data(),named.data(),int(selected.size()),rims.constData(),int(rims.size()),
                      photo.width(),photo.height(),photo.pixels(),4,photo.mask(),task,&match,&score,error.data())) return {};
    camera.m=match.affine();
    QJsonArray names,pairs;
    for (int i=0; i<match.count; ++i) {
        const auto *feature=selected[match.feature_indices[i]];
        const auto &rim=rims[match.candidate_indices[i]];
        names.append(feature->name);
        pairs.append(QJsonObject{{"id",feature->id},{"pixel",pair({rim.x,rim.y})},{"source","automatic"},{"enabled",true}});
    }
    auto result=solution(camera,"EDCircles / multiscale named + satellite triangles / JPL projection",
                         match.rms,match.count,match.coverage);
    result.report["score"]=score;
    result.report["matched_names"]=names;
    result.report["candidate_count"]=rims.size();
    result.report["image_inliers"]=0;
    result.report["crater_matches"]=pairs;
    return result;
}

#include "RegistrationTerrain.inl"

Solution identify(const Project &project,const Frame &photo,const Camera &reference,const Catalog &catalog,
                  const QList<Anchor> &known,MNTask *task,const QList<MNCandidate> &reviewed,
                  std::optional<QList<MNCandidate>> &detected) {
    if (!known.isEmpty()) {
        // User-reviewed centres carry scale information even after a manual
        // correction. They never count as independent registration evidence.
        auto candidates=reviewed;
        candidates.removeIf([&](const MNCandidate &c) {
            return !(c.major>0 && c.minor>0) || !std::isfinite(c.x+c.y+c.major+c.minor+c.angle) ||
                   c.x<0 || c.x>=photo.width() || c.y<0 || c.y>=photo.height() || !photo.accepts(c);
        });
        detected=detect(photo,{},task,true);
        candidates.append(*detected);
        auto guided=terrainSearch(photo,reference,Elevation(QString{},task),known,candidates,task);
        if (guided && consistent(*guided,known,photo.image.size())) return *guided;
        // Do not turn a failed or ambiguous guided search into a blind solve.
        fail(ui("参考点附近未找到可靠匹配。请核对日期、地名和取点，或再确认一处地形。",
                "No reliable match near the control points. Check the date, names and centres or add another point."));
    }
    if (auto texture=textureMatch(project,photo,reference,task)) return *texture;
    if (auto disk=limbPose(photo,reference,task)) return *disk;
    detected=detect(photo,{},task,true);

    // The crater search is independent of the terrain tiles. Keep
    // rendering on this thread and always give crater evidence first refusal,
    // even if a terrain candidate or an ambiguity error arrives earlier.
    std::atomic_bool craterFound{false};
    const auto searchCraters=[&] {
        auto match=triangleMatch(photo,reference,catalog,*detected,task);
        if (match) craterFound.store(true,std::memory_order_relaxed);
        return match;
    };
    std::future<Candidate> job;
    if (detected->size()>=7 && std::thread::hardware_concurrency()>=4) {
        try { job=std::async(std::launch::async,searchCraters); }
        catch (const std::system_error &) { /* Thread unavailable. Run in series. */ }
    }
    Candidate triangles,terrain;
    if (!job.valid()) triangles=searchCraters();
    std::exception_ptr terrainError;
    if (!triangles && !craterFound.load(std::memory_order_relaxed)) {
        try {
            terrain=terrainSearch(photo,reference,Elevation(QString{},task),{},{},task,&craterFound);
        } catch (...) { terrainError=std::current_exception(); }
    }
    if (job.valid()) triangles=job.get();
    checkpoint(task);
    if (triangles) {
        try {
            if (auto better=refineTerrain(photo.reduced(1200),photo.image.size(),*triangles,
                                          Elevation(QString{},task),true,true,task)) return *better;
        } catch (const std::runtime_error &) { checkpoint(task); }
        return *triangles;
    }
    if (terrainError) std::rethrow_exception(terrainError);
    if (terrain) return *terrain;
    fail(ui("纹理、月缘、坑群和地形均未通过独立验证。请核对拍摄时间或使用参考点。",
            "Texture, limb, crater groups and terrain failed independent validation. Check UTC or add control points."));
}
} // namespace

Solution matchFrame(const Project &project, const QImage &reference, const Camera &camera,
                    const QString &method, MNTask *task) {
    checkpoint(task);
    camera.validate();
    Frame photo(project);
    auto input=reference.convertToFormat(QImage::Format_RGBA8888);
    if (input.isNull()) fail(ui("参考图像无法读取。", "Cannot read the reference image."));
    if (input.bytesPerLine()!=input.width()*4) input=input.copy();
    Match match;
    if (!match.fit(input,prepare(photo,task),task))
        fail(ui("未找到足够可靠的参考图匹配。","No reliable reference image match."));
    auto fitted=camera;
    const auto matrix=match.affine();
    fitted.m=compose(matrix,camera.m);
    if (camera.k!=0 || camera.k2!=0) {
        fitted.center=map(matrix,camera.center);
        fitted.scale*=mn::stable::hypot(matrix[0],matrix[3]);
    }
    auto result=solution(fitted,method,match.rms,match.count,match.coverage);
    result.report["reference_matches"]=match.matches;
    result.report["reference_mirrored"]=bool(match.mirrored);
    return result;
}

Solution recognize(const Project &project,const Catalog &catalog,MNTask *task,
                   const QList<MNCandidate> &reviewed,QList<MNCandidate> *detected) {
    checkpoint(task);
    Frame photo(project);
    if (photo.fullyMasked()) fail(ui("遮罩覆盖了整张照片。","The mask excludes the entire photo."));
    Camera reference;
    reference.g=ephemeris(project);
    reference.m=projection(atlasSize);
    const auto known=anchors(project,catalog,reference,true);
    std::optional<QList<MNCandidate>> measured;
    auto finish=[&](Solution result) {
        checkpoint(task);
        if (result.report["refinement"].toObject()["relief_aware"].toBool())
            result.report["annotation_relief"]=reliefSnapshot(catalog,result.camera,photo.image.size(),
                                                             Elevation(QString{},task),"LDEM_16",task);
        if (measured) {
            result.report["candidate_count"]=measured->size();
            if (detected) *detected=*measured;
        }
        return result;
    };
    int rect[4]{};
    if (known.isEmpty() && mn_compact_field(photo.pixels(),photo.width(),photo.height(),4,photo.mask(),rect)) {
        const auto region=photo.crop({rect[0],rect[1],rect[2],rect[3]});
        if (auto result=textureMatch(project,region,reference,task)) {
            result->camera.m[2]+=rect[0];
            result->camera.m[5]+=rect[1];
            if (result->camera.k!=0 || result->camera.k2!=0)
                result->camera.center+=QPointF(rect[0],rect[1]);
            result->report["method"]=result->report["method"].toString()+" / compact lunar field";
            return finish(std::move(*result));
        }
    }
    return finish(identify(project,photo,reference,catalog,known,task,reviewed,measured));
}
} // namespace moon
