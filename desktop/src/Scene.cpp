// SPDX-License-Identifier: GPL-3.0-or-later
// Include the inline vector operations in the same rounding policy as the
// layout engine. Symmetric leader choices can differ by one rounding step.
#if defined(__clang__)
#pragma clang fp contract(off)
#endif

#include "Scene.h"
#include "SceneMetrics.h"
#include "LabelFonts.h"
#include "Png.h"
#include "PixelOpacity.h"
#include "StableNumerics.hpp"
#include <QColorSpace>
#include <QFileInfo>
#include <QPainter>
#include <QPaintEngine>
#include <QPixmapCache>
#include <QRawFont>
#include <QSaveFile>
#include <QSet>
#include <QThreadPool>
#include <QtConcurrent/QtConcurrentMap>
#include <QTextBoundaryFinder>
#include <QXmlStreamWriter>
#include <QtEndian>
#include <algorithm>
#include <limits>
#include <utility>
#include <vector>

namespace moon {

#include "SceneMetrics.inl"

struct TextRun {
    QString text;
    QPointF baseline;
    double angle, advance;
    int size;
};

struct Lettering {
    QList<TextRun> runs;
    QPainterPath ink;
    QRectF box;
    bool positioned = false;
    // QPixmapCache is used on the UI thread only. Exports use the original paths.
    mutable QPixmapCache::Key key;
    mutable std::weak_ptr<const QPixmap> displayed;
    mutable double density = 0;
    mutable QRectF screenBounds;
    mutable QRect sampledPixels;
    mutable QRect sourceRect; // Full glyph bitmap in coordinates of a cropped pixmap.
};

struct Caption {
    QFont font;
    QString requested;
    QColor face, halo, line;
    double haloWidth = 0, faceWidth = 0;
    Lettering flat, curved;
    // Small UI-only fallback when the full-resolution pixmap was evicted.
    mutable QImage preview;
    mutable bool previewCurved = false;
    QRectF reserve;
    std::optional<QPointF> preferred;
    bool art = false, region = false, serif = false;
};

namespace {

constexpr double infinity = std::numeric_limits<double>::infinity();
// Keep the project and manual positions at full precision. Reduce round-off
// only in the private camera copy and at automatic layout boundaries.
double rounded(double value,double units) {
    return std::nearbyint(value*units)/units;
}
double snap(double value) { return rounded(value,1024); }
QPointF snap(QPointF p) { return {snap(p.x()),snap(p.y())}; }
QRectF snap(QRectF r) { return {snap(r.topLeft()),snap(r.bottomRight())}; }
} // namespace

Camera layoutCamera(Camera camera) {
    // Archive ephemerides from different libraries can straddle a ninth
    // decimal even for the same instant. Eight decimals in direction and
    // a metre in distance are below the layout grid at photo resolution.
    for (int i=0;i<12;++i) camera.g[i]=rounded(camera.g[i],1e8);
    camera.g[12]=rounded(camera.g[12],1e3);
    auto m=camera.m;
    for (auto &v : m) v=rounded(v,1e5);
    if (std::abs(m[0]*m[4]-m[1]*m[3])>=1e-10) camera.m=m;
    camera.k=rounded(camera.k,1e10);
    camera.k2=rounded(camera.k2,1e10);
    camera.center={rounded(camera.center.x(),1e5),rounded(camera.center.y(),1e5)};
    camera.scale=rounded(camera.scale,1e5);
    return camera;
}

namespace {
// Compensate the squared length before rounding. Otherwise geometrically
// equivalent placements can swap order and displace several later captions.
double length(QPointF p) {
    double x=p.x(), y=p.y();
    if (std::abs(x)<std::abs(y)) std::swap(x,y);
    const double xx=x*x, yy=y*y, sum=xx+yy, n=std::sqrt(sum);
    if (n==0 || !std::isfinite(n)) return std::hypot(x,y);
    const double tail=((xx-sum)+yy)+std::fma(x,x,-xx)+std::fma(y,y,-yy);
    const double residual=std::fma(-n,n,sum)+tail;
    return n + residual/(n+n);
}
bool crater(const Feature &f) { return f.kind == "Crater, craters" || f.kind == "Satellite Feature"; }
bool satellite(const Feature &f) {
    return f.kind == "Satellite Feature" ||
           (f.name.size() > 2 && f.name.at(f.name.size()-2) == ' ' && f.name.back().isUpper());
}
const QSet<QString> commonNames = {
    "Tycho", "Copernicus", "Plato", "Clavius", "Aristarchus", "Kepler", "Gassendi",
    "Mare Imbrium", "Mare Serenitatis", "Mare Tranquillitatis", "Sinus Iridum",
    "Montes Apenninus", "Vallis Alpes", "Ptolemaeus", "Eratosthenes", "Archimedes",
    "Alphonsus", "Arzachel", "Theophilus", "Cyrillus", "Catharina", "Posidonius",
    "Langrenus", "Petavius", "Schickard", "Mare Crisium", "Mare Fecunditatis",
    "Mare Nectaris", "Mare Nubium", "Mare Humorum", "Oceanus Procellarum",
    "Autolycus", "Timocharis", "Pytheas", "Manilius"
};

struct Settings {
    const Camera camera;
    const Elevation &dem;
    const QImage &photo;
    QJsonObject style, edits, relief, rims;
    QRectF frame;
    QString art, language, demName;
    double shortSide, scale;
    int tiers[3];
    bool terrain, trace;

    Settings(const Project &p, const Elevation &elevation, const Camera &projection)
        : camera(projection), dem(elevation), photo(p.pixels()), style(p.style()), edits(p.edits()),
          relief(p.json["annotation_relief"].toObject()), rims(p.json["terrain_rims"].toObject()),
          frame(p.image.rect()), art(style["art_style"].toString("standard")),
          language(style["language"].toString("双语")),
          shortSide(std::min(frame.width(), frame.height())) {
        // The square root of the area scale also handles reflected images.
        const auto &m = camera.m;
        scale=std::sqrt(std::abs(m[0]*m[4]-m[1]*m[3]));
        for (int i = 0; i < 3; ++i) {
            double pct = style["font_percent"].toDouble() - i*style["font_step_percent"].toDouble();
            double size = style["font_percent"].isDouble() ? shortSide*std::max(.05, pct)/100
                                                          : style["font_size"].toInt(24);
            tiers[i] = int(std::clamp(std::nearbyint(rounded(size,1e9)), 6., 4096.));
        }
        auto refinement = p.json["automatic_recognition"].toObject()["refinement"].toObject();
        terrain = p.json.contains("projection_surface") ? p.json["projection_surface"] == "terrain"
                                                        : refinement["relief_aware"].toBool();
        trace = style["crater_outline_shape"] == "terrain";
        if (trace || (terrain && relief.isEmpty())) {
            const QFileInfo source(p.json["terrain"].toObject()["dem_path"].toString());
            demName=source.isFile() ? source.fileName() : QStringLiteral("LDEM_16");
        }
    }
    bool artistic() const { return art != "standard"; }
    bool contains(QPointF p) const {
        return p.x() >= 0 && p.x() < frame.width() && p.y() >= 0 && p.y() < frame.height();
    }

    // Keep the finite-distance projection and the two-term affine product
    // separate from translation, as in the original batched photo projection.
    std::optional<QPointF> project(Vec v) const {
        if (camera.k || camera.k2) return camera.project(v);
        const double depth=v.dot(camera.axis(0)), q=radius/camera.g[12];
        if (depth<=q*v.dot(v)) return {};
        const double denom=1-q*depth;
        const double x=v.dot(camera.axis(3))/denom, y=-v.dot(camera.axis(6))/denom;
        const auto &m=camera.m;
        return QPointF(std::fma(m[1],y,m[0]*x)+m[2],std::fma(m[4],y,m[3]*x)+m[5]);
    }
};

struct Candidate {
    const Feature *feature;
    QJsonObject edit;
    QPointF anchor;
    qint64 score;
    double depth;
};

#include "SceneFeatures.inl"
#include "SceneText.inl"
#include "ScenePlacement.inl"
#include "SceneOutput.inl"

} // namespace

std::optional<QPointF> annotationAnchor(const Project &project, const Elevation &dem, const Feature &f) {
    if (!project.camera) return {};
    const Settings settings(project,dem,*project.camera);
    auto p = settings.project(surface(f.lat,f.lon)*(1+featureAltitude(settings,f)/radius));
    if (!p) return {};
    return rimCenter(settings,f,*p);
}

void Scene::rebuild(const Project &project, const Catalog &catalog) {
    // Reuse terrain projections when only the typesetting has changed.
    // Map::refresh invalidates its geometry-dependent caches on a new image,
    // camera, projection surface or elevation source.
    previewsReady=false;
    map.refresh(project);
    camera = project.camera;
    labels.clear();
    generatedRims={};
    generatedRelief={};
    if (!camera || project.image.isNull()) return;
    Settings settings(project,map.elevation(),layoutCamera(*camera));
    if (settings.terrain && settings.relief.isEmpty()) {
        // A legacy terrain fit may predate the annotation-height snapshot.
        generatedRelief=reliefSnapshot(catalog,*camera,project.image.size(),settings.dem,settings.demName,nullptr);
        settings.relief=generatedRelief;
    }
    Photometry values(settings);
    QSet<QString> attempted;
    // New terrain crests change the center, prominence and leader length.
    // Keep the photo statistics and settle the affected layout now, so
    // reopening a saved project cannot move or replace one of its captions.
    // Every additional pass has recorded at least one previously unseen rim.
    for (;;) {
        labels.clear();
        const auto previous=generatedRims.size();
        const auto candidates=ranked(settings,values,catalog.features);
        arrange(settings,candidates,catalog.paths,map,labels,generatedRims,attempted,values);
        if (generatedRims.size()==previous) break;
    }
    updateVisibility(project);
}

void Scene::saveRims(Project &project) const {
    if (!camera || !project.camera || camera->g!=project.camera->g || camera->m!=project.camera->m) return;
    if (!generatedRelief.isEmpty() && project.json.value("annotation_relief").toObject().isEmpty())
        project.json["annotation_relief"]=generatedRelief;
    if (generatedRims.isEmpty()) return;
    auto saved=project.json.value("terrain_rims").toObject();
    for (auto it=generatedRims.begin(); it!=generatedRims.end(); ++it)
        if (!saved.contains(it.key())) saved.insert(it.key(),it.value());
    project.json["terrain_rims"]=saved;
}

void Scene::refresh(const Project &project) {
    map.refresh(project);
    updateVisibility(project);
}

void Scene::updateVisibility(const Project &project) {
    const auto style = project.style();
    const bool illuminated = style["illuminated_only"].toBool(true);
    opacity = std::clamp(style["label_opacity"].toDouble(1), 0., 1.);
    const auto edits = project.edits();
    for (auto &label : labels) {
        label.hidden = edits[label.id].toObject()["hidden"].toBool();
        label.visible = label.placed && !label.hidden && (!illuminated || map.lit(label.lightScore));
    }
    updateGridCaptions();
}

void Scene::updateGridCaptions() {
    QList<QRectF> rectangles;
    for (const auto &label : std::as_const(labels))
        if (label.visible) rectangles.append(label.bounds);
    map.avoidLabels(rectangles);
}

QString Scene::hit(QPointF p) const {
    for (auto it = labels.crbegin(); it != labels.crend(); ++it)
        if (it->visible && it->bounds.contains(p)) return it->id;
    return {};
}

void Scene::move(const QString &id, QPointF position) {
    if (!camera) return;
    for (auto &label : labels) {
        if (id == label.id && label.placed) {
            label.manual = true;
            positionLabel(label, position, layoutCamera(*camera));
            updateGridCaptions();
            return;
        }
    }
}

void Scene::paint(QPainter &painter, bool showLabels, bool inMotion, bool smoothPhoto) const {
    draw(painter, showLabels, false, inMotion, smoothPhoto);
}

static QThreadPool *captionPool() {
    struct Pool : QThreadPool {
        Pool() { setMaxThreadCount(std::clamp(maxThreadCount(),1,4)); }
    };
    static Pool pool;
    return &pool;
}

// A just-built, private document can prepare the first view without touching
// GUI resources. The same 1 MP budget also covers subsequent zoom gestures.
void Scene::warmPreviews(MNTask *task) {
    if (previewsReady || opacity<=0 || labels.isEmpty()) return;
    const auto count=std::count_if(labels.cbegin(),labels.cend(),[](const Label &l){ return bool(l.caption); });
    if (!count) return;
    const int pixels=std::clamp(int(1048576/count),1,16384);
    QList<const Label *> jobs;
    QSet<const Caption *> seen;
    for (const auto &label:std::as_const(labels)) {
        if (!label.visible || !label.caption || shapeOf(label).ink.isEmpty() || seen.contains(label.caption.get())) continue;
        seen.insert(label.caption.get());
        jobs.append(&label);
    }
    if (jobs.isEmpty()) return;
    QtConcurrent::blockingMap(captionPool(),jobs,[task,pixels](const Label *label) {
        if (task && mn_task_cancelled(task)) return;
        const auto size=shapeOf(*label).box.size();
        if (size.isEmpty()) return;
        const double scale=std::min(1.,std::sqrt(double(pixels)/(size.width()*size.height())));
        const int width=std::clamp(qRound(size.width()*scale),1,pixels);
        const int height=std::clamp(qRound(size.height()*scale),1,pixels/width);
        const auto bitmap=rasterText(*label,QSize(width,height));
        if (!bitmap.isNull()) retainPreview(*label,bitmap,pixels);
    });
    previewsReady=!task || !mn_task_cancelled(task);
}

// Hiding or moving one name and undoing the edit should not rasterize the
// rest of the view again on the GUI thread. Only reuse its preview if the
// lettering and paint match. Placement and final rendering stay independent.
void Scene::reusePreviews(const Scene &previous) {
    if (labels.isEmpty() || previous.labels.isEmpty()) return;
    QHash<QString,const Label *> old;
    for (const auto &label:previous.labels)
        if (label.caption && !label.caption->preview.isNull()) old.insert(label.id,&label);
    for (const auto &label:std::as_const(labels)) {
        const auto *source=old.value(label.id);
        if (!source || !label.caption || source->text!=label.text ||
            source->curved!=label.curved || source->caption->previewCurved!=label.curved) continue;
        const auto &a=*source->caption;
        const auto &b=*label.caption;
        if (a.face!=b.face || a.halo!=b.halo || a.haloWidth!=b.haloWidth || a.faceWidth!=b.faceWidth ||
            shapeOf(*source).box!=shapeOf(label).box || shapeOf(*source).ink!=shapeOf(label).ink) continue;
        b.preview=a.preview;
        b.previewCurved=label.curved;
        if (label.visible) previewsReady=true;
    }
}

// A dense field can take longer to sharpen than the interval between two
// gestures. Only rasterize immutable text paths on workers. QPixmapCache,
// scene changes and the publication of completed images stay on the UI thread.
QFutureWatcherBase *Scene::prepareCaptions(const QTransform &device, const QRectF &visible, QObject *owner,
                                           QList<std::shared_ptr<const QPixmap>> &display) const {
    if (opacity<=0 || device.type()>QTransform::TxScale || device.m11()<=0 || device.m22()<=0)
        return nullptr;
    struct Job {
        Label label;
        QSize size;
        QRectF screen;
        QRect pixels, crop;
        double density;
    };
    QList<Job> jobs;
    const auto viewport=device.mapRect(visible).toAlignedRect().adjusted(-1,-1,1,1);
    // Never stage more than the budget for a single view. An oversized
    // caption is still eligible for the regular synchronous drawing path.
    qint64 remaining=3*1024*1024;
    for (const auto &label:labels) {
        if (!label.visible || !visible.intersects(label.bounds)) continue;
        const auto &shape=shapeOf(label);
        if (shape.ink.isEmpty()) continue;
        const QRectF screen=device.mapRect(label.bounds);
        const QRect clipped=screen.toAlignedRect().intersected(viewport);
        if (clipped.isEmpty()) continue;
        const double limit=std::sqrt(1000000./(shape.box.width()*shape.box.height()));
        const double scale=device.m11();
        QPixmap cached;
        QPoint offset;
        if ((coversView(shape,screen,clipped,offset) || (shape.screenBounds.isEmpty() &&
             std::min(scale*1.5,limit)<=shape.density && shape.density<=scale*6)) &&
            QPixmapCache::find(shape.key,&cached)) {
            // New jobs can evict a hit before the next paint. Share its pixels
            // with the current frame, including when there is no work to queue.
            auto pixmap=std::make_shared<QPixmap>(std::move(cached));
            shape.displayed=pixmap;
            display.append(std::move(pixmap));
            continue;
        }
        const double density=captionDensity(scale,limit);
        const QSize size(qCeil(shape.box.width()*density),qCeil(shape.box.height()*density));
        if (size.isEmpty() || size.width()>32767 || size.height()>32767) continue;
        const bool sample=screen.width()*screen.height()*2<size.width()*size.height();
        // At high zoom only a sliver of a long caption may be visible. The
        // one-megapixel cap can prevent downsampling, but the offscreen part
        // still needn't displace other visible labels from the worker budget.
        QRect crop;
        if (!sample && !clipped.contains(screen.toAlignedRect())) {
            const double sx = size.width()/screen.width(), sy = size.height()/screen.height();
            const QRectF visibleSource((clipped.x()-screen.x())*sx,(clipped.y()-screen.y())*sy,
                                       clipped.width()*sx,clipped.height()*sy);
            // Leave filter taps on both sides. Crop only after rasterizing the
            // original paths, so clipping cannot alter antialiasing or strokes.
            crop = visibleSource.toAlignedRect().adjusted(-2,-2,2,2) & QRect({},size);
            if (crop.size()==size) crop = {};
        }
        const QSize stored = sample ? clipped.size() : crop.isEmpty() ? size : crop.size();
        const auto pixels=qint64(stored.width())*stored.height();
        if (remaining<pixels) continue;
        remaining-=pixels;
        const bool bound = sample || !crop.isEmpty();
        jobs.append({label,size,bound ? screen : QRectF{},bound ? clipped : QRect{},crop,density});
    }
    if (jobs.isEmpty()) return nullptr;

    auto *watch=new QFutureWatcher<QImage>(owner);
    QObject::connect(watch,&QFutureWatcherBase::finished,owner,[watch,jobs,&display] {
        watch->deleteLater();
        if (watch->isCanceled()) return;
        for (int i=0;i<jobs.size();++i) {
            const auto &job=jobs[i];
            const auto image=watch->resultAt(i);
            if (image.isNull()) continue;
            const auto &shape=shapeOf(job.label);
            // Share these pixmaps with the current view until the next gesture.
            // Qt's global LRU can evict the first caption before the last is ready.
            const QRect source = job.crop.isEmpty() ? QRect{} : QRect(-job.crop.topLeft(),job.size);
            auto pixmap=std::make_shared<QPixmap>(cacheText(shape,image,job.density,job.screen,job.pixels,source));
            shape.displayed=pixmap;
            display.append(std::move(pixmap));
        }
    });
    watch->setFuture(QtConcurrent::mapped(captionPool(),jobs,[](const Job &job) {
        auto image=rasterText(job.label,job.size);
        if (!job.crop.isEmpty()) return image.copy(job.crop);
        return job.screen.isEmpty() ? image : sampleText(image,job.screen,job.pixels);
    }));
    return watch;
}

void Scene::draw(QPainter &painter, bool showLabels, bool exporting, bool inMotion, bool smoothPhoto) const {
    if (exporting) map.paintExport(painter);
    painter.save();
    const auto hints = QPainter::Antialiasing | QPainter::SmoothPixmapTransform;
    painter.setRenderHints(hints, !inMotion || smoothPhoto);
    painter.setClipRect(map.base().rect(), Qt::IntersectClip);
    if (!exporting) painter.drawImage(QPointF(),map.base());
    if (inMotion) painter.setRenderHints(hints);
    const QRectF exposed = painter.clipBoundingRect();
    if (showLabels) {
        int captions = 0;
        const bool cropped = !exporting && !exposed.contains(QRectF(map.base().rect()));
        for (const auto &label : labels) {
            if (label.caption) ++captions;
            if (label.visible && (!cropped || markerIntersects(label,exposed)))
                paintMarker(painter, label);
        }
        // Share at most one megapixel between all placed captions, including
        // those temporarily hidden by the light threshold or outside the view.
        const int previewPixels = std::min(16384,1048576/std::max(1,captions));
        const double parentOpacity=painter.opacity();
        if (!exporting) painter.setOpacity(parentOpacity * opacity);
        for (const auto &label : labels)
            if (label.visible && opacity > 0 && exposed.intersects(label.bounds))
                paintText(painter, label, exporting, inMotion, previewPixels, exposed, opacity);
        painter.setOpacity(parentOpacity);
    }
    if (exporting || exposed.intersects(map.overviewRect())) map.paintOverview(painter,!exporting && inMotion);
    painter.restore();
}

bool Scene::exportPng(const QString &path, MNTask *task) const {
    if (task && mn_task_cancelled(task)) return false;
    QImage image(map.base().size(), QImage::Format_RGB32);
    if (image.isNull()) fail(ui("图像为空或内存不足。", "No image or insufficient memory."));
    image.setColorSpace(QColorSpace::SRgb);
    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    draw(painter, true, true);
    painter.end();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) fail(file.errorString());
    if (task && mn_task_cancelled(task)) return false;
    writePng(file,image);
    if (task && mn_task_cancelled(task)) return false;
    if (!file.commit()) fail(file.errorString());
    return true;
}

bool Scene::exportSvg(const QString &path, MNTask *task) const {
    if (task && mn_task_cancelled(task)) return false;
    if (map.base().isNull()) fail(ui("请先打开照片。", "Open a photo first."));
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) fail(file.errorString());
    QXmlStreamWriter writer(&file);
    writer.writeStartDocument();
    writer.writeStartElement("svg");
    writer.writeDefaultNamespace("http://www.w3.org/2000/svg");
    writer.writeNamespace("http://www.w3.org/1999/xlink", "xlink");
    const QString width = QString::number(map.base().width()), height = QString::number(map.base().height());
    writer.writeAttribute("width", width);
    writer.writeAttribute("height", height);
    writer.writeAttribute("viewBox", "0 0 " + width + ' ' + height);
    unsigned fonts=map.usedFonts();
    for (const auto &label : labels)
        if (label.visible) fonts |= labelFontMask(label.caption->serif,label.caption->font.bold());
    writeLabelFonts(writer,fonts);
    if (task && mn_task_cancelled(task)) return false;
    map.svg(writer,false);
    writer.writeStartElement("g");
    writer.writeAttribute("id","annotations");
    int index = 0;
    for (const auto &label : labels) {
        if (!label.visible) continue;
        writer.writeStartElement("g");
        writer.writeAttribute("id","feature-"+label.id);
        writeMarker(writer,label);
        writeText(writer,label,index++,opacity);
        writer.writeEndElement();
    }
    writer.writeEndElement();
    map.svgOverview(writer);
    writer.writeEndElement();
    writer.writeEndDocument();
    if (writer.hasError()) fail(ui("无法写入 SVG。", "Cannot write SVG."));
    if (task && mn_task_cancelled(task)) return false;
    if (!file.commit()) fail(file.errorString());
    return true;
}
} // namespace moon
