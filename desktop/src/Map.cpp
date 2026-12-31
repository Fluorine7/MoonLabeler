// SPDX-License-Identifier: GPL-3.0-or-later
#include <opencv2/imgproc.hpp>
#include <opencv2/core/softfloat.hpp>
#include "Map.h"
#include "LabelFonts.h"
#include "SceneMetrics.h"
#include "StableNumerics.hpp"
#include "References.h"
#include "Png.h"
#include "PixelOpacity.h"
#include <QColorSpace>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QThread>
#include <QtConcurrent/QtConcurrentMap>
#include <QtEndian>
#include <algorithm>
#include <climits>
#include <mutex>
#include <numeric>
#include <utility>
#include <vector>

namespace moon {

#include "MapElevation.inl"

namespace {
#include "MapRaster.inl"
#include "MapLines.inl"
#include "MapDecorations.inl"

bool terrainProjection(const Project &p)
{
    if (p.json.contains("projection_surface")) return p.json["projection_surface"] == "terrain";
    return p.json["automatic_recognition"].toObject()["refinement"].toObject()["relief_aware"].toBool();
}

// Keep the annotation and map geometry on the same layout grid. Neither
// preparation nor cache comparison changes the stored registration.
std::optional<Camera> displayCamera(const Project &p)
{
    if (!p.camera) return {};
    return layoutCamera(*p.camera);
}

bool sameCamera(const std::optional<Camera> &a, const std::optional<Camera> &b)
{
    if (!a || !b) return bool(a)==bool(b);
    return a->g == b->g && a->m == b->m && a->scale == b->scale &&
           a->center == b->center && a->k == b->k && a->k2 == b->k2;
}

double opacity(const QJsonObject &style, const QString &key, double fallback)
{
    return std::clamp(style.value(key).toDouble(fallback),0.,1.);
}

QString geometryTime(const Project &p)
{
    return p.json["geometry"].toObject()["utc"].toString(p.json["utc"].toString());
}
} // namespace

struct Map::Data : QSharedData {
    QSize frame;
    std::optional<Camera> camera;
    std::optional<Elevation> dem;
    qint64 imageKey = 0, sourceKey = 0;
    bool terrain = false;
    QString demPath, utc;
    std::shared_ptr<const Elevation> imported;
    QList<QRectF> labels;
    QPainterPath boundary;
    struct Patches {
        QList<QPair<QPoint,QImage>> images;
        Patches() = default;
        explicit Patches(const QImage &image) { images.emplaceBack(QPoint(),image); }

        void capture(const QImage &source, QRect area)
        {
            area &= source.rect();
            if (area.isEmpty()) return;
            auto patch = source.copy(area);
            if (patch.isNull()) throw std::bad_alloc();
            images.emplaceBack(area.topLeft(),std::move(patch));
        }
        void paint(QPainter &p) const
        {
            for (const auto &patch : images) p.drawImage(patch.first,patch.second);
        }
    };
    Patches gridPreview, backgrounds;
    QImage contourPreview;
    QString contourArt, colorPalette, colorArt;
    double contourStep = 0, colorStep = 0;
    bool simplified = false;
    QJsonObject style;
    Lightness light;
    int threshold = 1;
    Raster raster;
    double interval = .5;
    QList<Line> contours, grid, terminator;
    QImage display, colorsLayer, unmasked, coverage, result;
    Card legend, overview;
    QImage overviewPreview;
    std::shared_ptr<const Globe> globe;
    bool missingTerminator = false, missingElevation = false;

    QSize previewSize() const
    {
        const double scale = std::min(1.,std::sqrt(16.e6/(double(frame.width())*frame.height())));
        return {std::max(1,int(std::nearbyint(frame.width()*scale))),
                std::max(1,int(std::nearbyint(frame.height()*scale)))};
    }

    static QImage transparent(QSize size)
    {
        QImage layer(size,QImage::Format_ARGB32_Premultiplied);
        if (layer.isNull()) throw std::bad_alloc();
        layer.fill(Qt::transparent);
        return layer;
    }

    // Each row range wraps independent pixels of the same allocation.
    template<class Draw>
    static void paintStrips(QImage &layer, bool parallel, const Draw &paint)
    {
        auto *pixels = layer.bits();
        if (!pixels) throw std::bad_alloc();
        const int width = layer.width(), height = layer.height();
        const auto format = layer.format();
        const auto stride = layer.bytesPerLine();
        processRows(height,parallel,[&](int top, int end) {
            QImage rows(pixels+stride*top,width,end-top,stride,format);
            QPainter p(&rows);
            paint(p,top,end);
        });
    }

    QImage strokes(const QList<Line> &paths, Kind kind, QSize size, QRect area) const
    {
        if (paths.isEmpty()) return {};
        auto layer = transparent(area.size());
        const auto art = style.value("art_style").toString("standard");
        const double sx = double(size.width())/frame.width(), sy = double(size.height())/frame.height();
        paintStrips(layer,kind==Kind::Contour,[&](QPainter &p, int top, int end) {
            p.setRenderHint(QPainter::Antialiasing);
            p.translate(-area.left(),-area.top()-top);
            p.scale(sx,sy);
            paintLines(p,paths,kind,frame,art,(area.top()+top-1)/sy,(area.top()+end+1)/sy);
        });
        return layer;
    }

    // Most grid pixels are transparent. Cache only occupied tiles, cut
    // from the finished layer so clipping and dash phases stay unchanged.
    static Patches gridTiles(QImage layer)
    {
        if (layer.isNull()) return {};
        constexpr int w=128,h=64;
        const auto count = qint64(layer.width())*layer.height();
        if (count<1'000'000) return Patches(layer);
        cv::Mat pixels(layer.height(),layer.width(),CV_32S,layer.bits(),layer.bytesPerLine());
        QList<QRect> occupied;
        for (int y=0; y<layer.height(); y+=h) for (int x=0; x<layer.width(); x+=w) {
            const QRect tile = QRect(x,y,w,h)&layer.rect();
            if (!cv::hasNonZero(pixels(cv::Rect(x,y,tile.width(),tile.height())))) continue;
            occupied.append(tile);
            if (occupied.size()*w*h>count*2/3) return Patches(layer);
        }
        Patches tiles;
        for (const auto &tile : std::as_const(occupied)) tiles.capture(layer,tile);
        return tiles;
    }

    // Qt's constant-opacity image blits quantize alpha differently on ARM
    // and x86. Keep interpolation at full strength, then scale premultiplied
    // channels in the destination, including the feathered lunar limb.
    static void attenuateOverlay(QImage &image, int alpha)
    {
        if (alpha==255) return;
        if (!largeImage(image)) return pixels::attenuate(image,alpha);
        auto *base = image.bits();
        const auto stride = image.bytesPerLine();
        const int width = image.width();
        processRows(image.height(),true,[&](int top, int end) {
            for (int y=top; y<end; ++y) {
                auto *dst = reinterpret_cast<QRgb *>(base+y*stride);
                for (int x=0; x<width; ++x) dst[x] = pixels::multiply(dst[x],alpha);
            }
        });
    }

    // Source-over without detaching an opacity-independent contour or grid
    // cache. Each occupied grid tile goes straight to its final position.
    static void blendBand(QImage &part, int y, const QImage &source, QPoint at, int alpha)
    {
        const int first = std::max(y,at.y()), last = std::min(y+part.height(),at.y()+source.height());
        if (first>=last) return;
        Q_ASSERT(at.x()>=0 && at.x()+source.width()<=part.width());
        const int width = source.width();
        for (int row=first; row<last; ++row) {
            auto *dst = reinterpret_cast<QRgb *>(part.scanLine(row-y))+at.x();
            const auto *src = reinterpret_cast<const QRgb *>(source.constScanLine(row-at.y()));
            for (int x=0; x<width; ++x) {
                if (!src[x]) continue;
                const QRgb ink = pixels::multiply(src[x],alpha);
                dst[x] = ink + pixels::multiply(dst[x],255-qAlpha(ink));
            }
        }
    }

    static void blendStrokes(QImage &overlay, const QImage &source, QPoint at, int alpha)
    {
        Q_ASSERT(overlay.rect().contains(QRect(at,source.size())));
        if (!largeImage(source)) return blendBand(overlay,0,source,at,alpha);
        bands(overlay,[&](QImage &part,int y) { blendBand(part,y,source,at,alpha); });
    }

    QImage renderOverlay(QSize size, QRect area, bool preview) const
    {
        const bool elevation = style.value("elevation_enabled").toBool() && !colorsLayer.isNull();
        const bool contour = style.value("contour_enabled").toBool() && !contours.isEmpty();
        if (!camera || (!elevation && !contour && grid.isEmpty())) return {};
        auto overlay = transparent(area.size());
        if (elevation) {
            const int alpha = pixels::alpha(opacity(style,"elevation_opacity",.35));
            if (alpha) {
                QPainter p(&overlay);
                p.setRenderHint(QPainter::SmoothPixmapTransform);
                p.drawImage(QRect(-area.topLeft(),size),colorsLayer);
                p.end();
                attenuateOverlay(overlay,alpha);
            }
        }
        // The stroke and its edge form one layer. Reuse opaque geometry when
        // adjusting the opacity or the independent photographic mask.
        if (contour) {
            const int alpha = pixels::alpha(opacity(style,"contour_opacity",.65));
            if (alpha) blendStrokes(overlay,preview ? contourPreview : strokes(contours,Kind::Contour,size,area),{},alpha);
        }
        if (!grid.isEmpty()) {
            const int alpha = pixels::alpha(opacity(style,"grid_opacity",.45));
            if (alpha && preview) {
                for (const auto &patch : gridPreview.images)
                    blendStrokes(overlay,patch.second,patch.first,alpha);
            } else if (alpha) blendStrokes(overlay,strokes(grid,Kind::Grid,size,area),{},alpha);
        }
        return overlay;
    }

    bool emptyMask() const
    {
        return !coverage.isNull() && boundary.isEmpty();
    }

    void mask(QImage &layer, QSize size, QPoint origin = {}) const
    {
        // With no values below threshold the photograph is fully covered.
        // Skip both the preview's implicit copy and the full-size alpha pass.
        if (coverage.isNull() || layer.isNull() || !light.levels[threshold]) return;
        paintStrips(layer,layer.size()==size && largeImage(layer),[&](QPainter &p, int top, int) {
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            p.drawImage(QRect(-origin-QPoint(0,top),size),coverage);
        });
    }

    void compose()
    {
        backgrounds.images.clear();
        if (unmasked.isNull()) { result = display; return; }
        result = display.convertToFormat(QImage::Format_RGB32);
        if (result.isNull()) throw std::bad_alloc();
        result.setColorSpace(QColorSpace::SRgb);
        if (emptyMask()) return;
        QImage overlay = unmasked;
        mask(overlay,overlay.size());
        paintStrips(result,largeImage(result),[&](QPainter &p, int top, int) {
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.drawImage(QRect(0,-top,frame.width(),frame.height()),overlay);
        });
    }

    // Paint into disjoint views of an existing allocation. Limit the active
    // working set even for extremely wide mosaics. Detach once, before workers
    // start, never by calling a non-const method on the shared image in a job.
    template<class Work>
    static void bands(QImage &image, const Work &work)
    {
        auto *bits = image.bits();
        if (!bits) throw std::bad_alloc();
        const int w = image.width(), h = image.height();
        const auto stride = image.bytesPerLine();
        const auto format = image.format();
        const int step = std::clamp(384*1024/w,1,96);
        std::vector<int> parts((h+step-1)/step);
        std::iota(parts.begin(),parts.end(),0);
        QtConcurrent::blockingMap(parts,[&](int i) {
            const int y = i*step;
            QImage part(bits+y*stride,w,std::min(h-y,step),stride,format);
            work(part,y);
        });
    }

    void repaintOverlay()
    {
        const QSize size = unmasked.size();
        const int elevation = style.value("elevation_enabled").toBool() && !colorsLayer.isNull()
            ? pixels::alpha(opacity(style,"elevation_opacity",.35)) : 0;
        const int contour = style.value("contour_enabled").toBool() && !contours.isEmpty()
            ? pixels::alpha(opacity(style,"contour_opacity",.65)) : 0;
        const int lines = grid.isEmpty() ? 0 : pixels::alpha(opacity(style,"grid_opacity",.45));
        const auto &tiles = std::as_const(gridPreview.images);
        bands(unmasked,[&](QImage &part, int y) {
            if (elevation) {
                QPainter p(&part);
                p.setRenderHint(QPainter::SmoothPixmapTransform);
                p.setCompositionMode(QPainter::CompositionMode_Source);
                p.drawImage(QRect(QPoint(0,-y),size),colorsLayer);
                p.end();
                if (elevation<255) {
                    const int width = part.width();
                    for (int row=0; row<part.height(); ++row) {
                        auto *dst = reinterpret_cast<QRgb *>(part.scanLine(row));
                        for (int x=0; x<width; ++x) dst[x] = pixels::multiply(dst[x],elevation);
                    }
                }
            } else part.fill(Qt::transparent);
            if (contour) blendBand(part,y,contourPreview,{},contour);
            if (lines)
                for (const auto &tile : tiles) blendBand(part,y,tile.second,tile.first,lines);
        });
    }

    // The cached display is either the opaque sRGB photo or the uncoloured
    // artistic base. Restore and composite each band while it is still hot.
    void repaintPhoto()
    {
        const QSize size = unmasked.size();
        const int w = frame.width();
        const bool empty = emptyMask();
        const bool masked = !coverage.isNull() && light.levels[threshold];
        const bool mono = display.format()==QImage::Format_Grayscale8;
        backgrounds.images.clear();
        bands(result,[&](QImage &part, int top) {
            for (int y=0; y<part.height(); ++y) {
                const auto *src = display.constScanLine(top+y);
                auto *dst = reinterpret_cast<QRgb *>(part.scanLine(y));
                if (mono) {
                    for (int x=0; x<w; ++x) dst[x] = 0xff000000u | (src[x]*0x010101u);
                } else {
                    for (int x=0; x<w; ++x, src+=4) dst[x] = qRgb(src[0],src[1],src[2]);
                }
            }
            if (empty) return;
            QPainter p(&part);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            if (!masked) {
                p.drawImage(QRect(QPoint(0,-top),frame),unmasked);
                return;
            }
            // Mask the *combined* overlay before resampling. Include neighbours
            // for the bilinear filter and preserve the global sampling origin.
            const double sy = double(size.height())/frame.height();
            const int first = std::max(0,int(top*sy)-2);
            const int last = std::min(size.height(),int((top+part.height())*sy)+3);
            auto strip = unmasked.copy(0,first,size.width(),last-first);
            if (strip.isNull()) throw std::bad_alloc();
            mask(strip,size,{0,first});
            p.translate(0,-top);
            p.scale(double(frame.width())/size.width(),double(frame.height())/size.height());
            p.drawImage(QPointF(0,first),strip);
        });
    }

    bool reusable(const QJsonObject &next) const
    {
        if (!largeImage(result) || !result.isDetached() || result.format()!=QImage::Format_RGB32
            || (display.format()!=QImage::Format_Grayscale8 && display.format()!=QImage::Format_RGBA8888))
            return false;

        // Only these edits preserve the source pixels, stroke geometry and
        // buffer dimensions. Keep the old snapshot for all structural edits.
        auto probe = style;
        probe.insert("terminator_opacity",next.value("terminator_opacity"));
        if (unmasked.isNull()) return !terminator.isEmpty() && probe==next;
        if (!unmasked.isDetached()) return false;
        for (auto key : {"elevation_opacity","contour_opacity","grid_opacity",
                         "map_light_mask","map_light_threshold"})
            probe.insert(key,next.value(key));
        return probe==next;
    }

    bool updateCaptions()
    {
        bool changed = false;
        for (int i=0; i<grid.size(); ++i) {
            const auto &line = grid.at(i);
            const auto &rect = line.captionBounds;
            if (rect.isEmpty()) continue;
            const bool visible = !legend.rect.intersects(rect) && !overview.rect.intersects(rect)
                && (coverage.isNull() || boundary.contains(rect))
                && std::none_of(labels.cbegin(),labels.cend(),[&](QRectF r) {return r.intersects(rect);});
            if (visible!=line.visible) {
                grid[i].visible = visible;
                changed = true;
            }
        }
        return changed;
    }

    void paintDetails(QPainter &p) const
    {
        p.save();
        p.setRenderHints(QPainter::Antialiasing|QPainter::SmoothPixmapTransform);
        const auto art = style.value("art_style").toString("standard");
        if (!grid.isEmpty()) {
            const int alpha = pixels::alpha(opacity(style,"grid_opacity",.45));
            if (alpha) paintGridText(p,grid,frame,art,coverage,alpha);
        }
        if (!terminator.isEmpty()) {
            p.setOpacity(opacity(style,"terminator_opacity",1));
            paintLines(p,terminator,Kind::Terminator,frame,art);
        }
        p.setOpacity(1);
        legend.paint(p);
        p.restore();
    }

    template<class Visit>
    void terminatorAreas(const Visit &visit) const
    {
        for (const auto &line : std::as_const(terminator)) {
            const auto pens = linePens(Kind::Terminator,line.major,frame,style.value("art_style").toString("standard"));
            const int pad = int(std::ceil(pens.first().widthF()*.5))+2;
            // A diagonal terminator can span most of the photo. Store short
            // overlapping sections, including the segment between sections.
            for (int i=0; i+1<line.path.elementCount(); i+=32) {
                QRect area;
                const int end = std::min(i+32,line.path.elementCount()-1);
                for (int j=i; j<=end; ++j)
                    area |= QRect(QPointF(line.path.elementAt(j)).toPoint(),QSize(1,1));
                visit(area.adjusted(-pad,-pad,pad,pad) & result.rect());
            }
        }
    }

    // Only these details change on label collision or a card drag. Keeping the
    // pixels below them avoids a second full-resolution copy of the photograph.
    // Capture every patch before painting anything so overlaps restore exactly.
    void saveBackgrounds()
    {
        if (!legend.rect.isEmpty()) {
            // Include the panel stroke and allow for the one-pixel minimum
            // legend font on thumbnails smaller than 100 pixels.
            const int pad = legend.rect.height()<6 ? 32 : int(std::ceil(legend.rect.height()*.01))+2;
            backgrounds.capture(result,legend.rect.toAlignedRect().adjusted(-pad,-pad,pad,pad));
        }
        for (const auto &line : std::as_const(grid))
            if (line.visible) backgrounds.capture(result,gridInkRect(line,frame));
        terminatorAreas([&](QRect area) { backgrounds.capture(result,area); });
    }

    void decorate(bool reuse = false)
    {
        const bool details = !legend.rect.isEmpty() || !grid.isEmpty() || !terminator.isEmpty();
        if (unmasked.isNull()) {
            if (reuse) {
                // A lone terminator has no cached map underneath. Its previous
                // stroke can be restored directly from the opaque photograph.
                QPainter restore(&result);
                terminatorAreas([&](QRect area) {
                    if (!area.isEmpty()) restore.drawImage(area,display,area);
                });
            } else {
                result = details ? display.convertToFormat(QImage::Format_RGB32) : display;
                if (result.isNull()) throw std::bad_alloc();
            }
        } else {
            if (!backgrounds.images.isEmpty()) {
                QPainter restore(&result);
                backgrounds.paint(restore);
                backgrounds.images.clear();
            }
            if (details) saveBackgrounds();
        }
        if (!details) return;
        QPainter p(&result);
        paintDetails(p);
    }

    void validateExport() const
    {
        if (missingTerminator)
            fail(ui("照片内未找到可靠的晨昏交界，请选择工程时间的理论线，或关闭晨昏线再导出。",
                    "No reliable photo terminator. Choose the ephemeris line or turn off the terminator before exporting."));
        if (missingElevation)
            fail(ui("高程数据没有覆盖当前照片中的月面，请更换 DEM 或关闭高程和等高线。",
                    "The DEM does not cover this view. Choose another DEM or turn off elevation and contours."));
    }

    void update(const Project &project, bool initial, bool reuse = false)
    {
        const auto before = style;
        style = project.style();
        auto changed = [&](std::initializer_list<const char *> keys) {
            return initial || std::any_of(keys.begin(),keys.end(),[&](const char *key){
                return before.value(key) != style.value(key);
            });
        };
        const QString art = style.value("art_style").toString("standard");
        const QString palette = style.value("elevation_palette").toString("terrain");
        const bool artChanged = changed({"art_style"});
        if (initial || ((before["art_style"].toString("standard")=="standard") != (art=="standard")))
            display = art=="standard" ? project.image : desaturate(project.image);

        const int newLevel = std::clamp(style.value("map_light_threshold").toInt(light.automatic),0,255);
        const bool masked = camera && style.value("map_light_mask").toBool();
        const bool maskChanged = masked != !coverage.isNull()
            || (masked && light.levels[newLevel]!=light.levels[threshold]);
        // Feature scores may fall between two equivalent photo levels. Always
        // update the label cutoff and the exported SVG threshold as well.
        threshold = newLevel;
        if (maskChanged) {
            boundary = {};
            coverage = masked ? light.coverage(threshold,boundary) : QImage{};
        }

        const bool elevation = camera && style.value("elevation_enabled").toBool();
        const bool contour = camera && style.value("contour_enabled").toBool();
        const bool rasterNeeded = elevation || contour;
        if (rasterNeeded && raster.values.isEmpty())
            raster.sample(*dem,*camera,frame,terrain);

        missingElevation = rasterNeeded && raster.missing;
        interval = style.value("contour_interval").toDouble(raster.automatic);
        if (interval!=.25 && interval!=.5 && interval!=1 && interval!=2)
            interval = raster.automatic;
        const auto size = previewSize();
        const QRect area({},size);
        if (contour && !missingElevation) {
            const bool simplify = art=="topographic" || art=="redalert";
            const bool geometryChanged = contourStep!=interval || simplified!=simplify;
            if (geometryChanged) {
                simplified = simplify;
                contourStep = interval;
                contours = contourLines(raster,frame,interval,simplified);
            }
            if (geometryChanged || contourArt!=art) {
                contourArt = art;
                contourPreview = strokes(contours,Kind::Contour,size,area);
            }
        }
        bool colorsChanged = false;
        if (elevation && !missingElevation) {
            const double step = art=="topographic" || art=="redalert" ? interval : 0;
            if (colorStep!=step || colorPalette!=palette || colorArt!=art) {
                colorsLayer = raster.paint(art,palette,interval,project.pixels());
                colorsChanged = true;
                colorStep = step;
                colorPalette = palette;
                colorArt = art;
            }
        }
        const bool gridChanged = camera && changed({"grid_spacing"});
        if (gridChanged) grid = gridLines(*camera,frame,style.value("grid_spacing").toInt());
        if (gridChanged || artChanged) gridPreview = gridTiles(strokes(grid,Kind::Grid,size,area));
        const bool termChanged = camera && (changed({"terminator_enabled"}) ||
            (style.value("terminator_enabled").toBool() && changed({"terminator_source"})));
        if (termChanged) {
            terminator.clear();
            missingTerminator = false;
            if (style.value("terminator_enabled").toBool()) {
                const bool theoretical = style.value("terminator_source")=="ephemeris";
                terminator = terminatorLines(*camera,project.pixels(),theoretical);
                missingTerminator = !theoretical && terminator.isEmpty();
            }
        }

        const bool overlayChanged = artChanged || colorsChanged || gridChanged
            || changed({"elevation_enabled","contour_enabled"})
            || (!grid.isEmpty() && changed({"grid_opacity"}))
            || (elevation && changed({"elevation_opacity"}))
            || (contour && changed({"contour_opacity","contour_interval"}));
        if (overlayChanged) {
            if (reuse) repaintOverlay();
            else unmasked = renderOverlay(size,area,true);
        }
        const bool painted = overlayChanged || (!unmasked.isNull() && maskChanged);
        if (painted) {
            if (reuse) repaintPhoto();
            else compose();
        }
        const auto oldLegend = legend.rect, oldOverview = overview.rect;
        const bool legendChanged = artChanged || changed({"elevation_enabled","contour_enabled"})
            || (elevation && changed({"elevation_palette"})) || (contour && changed({"contour_interval"}));
        const bool cardsChanged = legendChanged || changed({"overview_enabled","overview_position","legend_position","language"});
        if (cardsChanged) {
            const int shortSide = std::min(frame.width(),frame.height());
            const double unit = shortSide/100., pad = shortSide*.02;
            if (!rasterNeeded || missingElevation || art=="relief_atlas") legend = {};
            else {
                if (legendChanged)
                    legend = makeLegend(frame,art,palette,elevation,contour,interval);
                legend.move(style.value("legend_position").isArray() ? point(style.value("legend_position"))
                            : QPointF(2*unit,frame.height()-8*unit),frame);
            }
            if (!camera || !style.value("overview_enabled").toBool()) {
                overview = {};
                overviewPreview = {};
            }
            else {
                if (!globe) globe = std::make_shared<const Globe>(frame,*camera);
                if (changed({"art_style","overview_enabled"})) overview = makeOverview(frame,globe,art);
                overview.language = style.value("language").toString("双语");
                // Stroke the dense globe grid just once per appearance. A
                // fixed 2x card remains bounded even at the highest zoom.
                if (changed({"art_style","overview_enabled","language"})) {
                    overviewPreview = QImage(640,732,QImage::Format_ARGB32_Premultiplied);
                    if (!overviewPreview.isNull()) {
                        overviewPreview.fill(Qt::transparent);
                        QPainter painter(&overviewPreview);
                        painter.setRenderHints(QPainter::Antialiasing|QPainter::SmoothPixmapTransform|QPainter::TextAntialiasing);
                        painter.scale(2,2);
                        overview.draw({&painter,nullptr});
                    }
                }
                overview.move(style.value("overview_position").isArray() ? point(style.value("overview_position"))
                              : QPointF(pad,pad),frame);
            }
        }
        // The overview is painted above the labels. It only affects this
        // cached image if its placement changes a grid caption's visibility.
        const bool cardsMoved = oldLegend!=legend.rect || oldOverview!=overview.rect;
        const bool captionsChanged = (maskChanged || gridChanged || cardsMoved) && updateCaptions();
        if (painted || oldLegend!=legend.rect || (legendChanged && !legend.rect.isEmpty()) || captionsChanged
            || termChanged || (!terminator.isEmpty() && changed({"terminator_opacity"}))) decorate(reuse);
    }
};

Map::Map() : d(new Data) {}
Map::~Map() = default;
Map::Map(const Map &) = default;
Map::Map(Map &&) noexcept = default;
Map &Map::operator=(const Map &) = default;
Map &Map::operator=(Map &&) noexcept = default;

void Map::rebuild(const Project &p)
{
    QSharedDataPointer<Data> next(new Data);
    if (!p.image.isNull()) {
        next->frame = p.image.size();
        next->camera = displayCamera(p);
        next->imageKey = p.image.cacheKey();
        next->sourceKey = p.pixels().cacheKey();
        next->terrain = terrainProjection(p);
        next->demPath = storedDem(p);
        next->imported = p.importedDem;
        next->utc = geometryTime(p);
        if (p.camera) next->dem.emplace(p);
        next->light.build(p,next->camera);
        next->update(p,true);
    }
    d.swap(next);
}

void Map::refresh(const Project &p)
{
    const auto *old = d.constData();
    if (!old || old->imageKey != p.image.cacheKey() || old->sourceKey != p.pixels().cacheKey()
        || !sameCamera(old->camera,displayCamera(p)) || old->terrain != terrainProjection(p)
        || old->light.lens != Lightness::lensModel(p)
        || old->demPath != storedDem(p) || old->imported != p.importedDem)
        return rebuild(p);
    const auto utc = geometryTime(p);
    if (!p.image.isNull() && (old->style != p.style() || old->utc!=utc)) {
        // Reuse only exclusively owned buffers. An export job or a retained
        // scene / QImage snapshot must continue to see its original pixels.
        if (old->ref.loadRelaxed()==1 && old->utc==utc && old->reusable(p.style()))
            return d->update(p,false,true);
        // Publish a complete frame only. Qt containers and the DEM backing store
        // remain shared until an affected layer actually changes.
        auto next = d;
        next->utc = utc;
        if (old->style!=p.style()) next->update(p,false);
        d.swap(next);
    }
}

const Elevation &Map::elevation() const
{
    if (d->dem) return *d->dem;
    static const Elevation basic;
    return basic;
}
const QImage &Map::base() const { return d->result; }
int Map::automaticLevel() const { return d->light.automatic; }
bool Map::lit(double score) const { return score>=d->threshold; }
bool Map::lit(QPointF anchor) const { return lit(d->light.at(anchor)); }
double Map::contourInterval() const { return d->interval; }
bool Map::elevationMissing() const { return d->missingElevation; }
bool Map::terminatorUnreliable() const { return d->missingTerminator; }
QRectF Map::legendRect() const { return d->legend.rect; }
QRectF Map::overviewRect() const { return d->overview.rect; }

void Map::avoidLabels(const QList<QRectF> &rectangles)
{
    if (d.constData()->labels==rectangles) return;
    d->labels = rectangles;
    if (d->updateCaptions()) d->decorate();
}

void Map::moveDecoration(const QString &key, QPointF position)
{
    if (key!="legend_position" && key!="overview_position") return;
    auto &card = key=="legend_position" ? d->legend : d->overview;
    if (card.rect.isEmpty()) return;
    const auto old = card.rect;
    card.move(position,d->frame);
    if (old==card.rect) return;
    d->style[key] = pair(card.rect.topLeft());
    if (d->updateCaptions() || key=="legend_position") d->decorate();
}

void Map::paintExport(QPainter &p) const
{
    d->validateExport();
    if (d->unmasked.isNull() || d->unmasked.size()==d->frame || d->emptyMask()) {
        p.drawImage(0,0,d->result);
        return;
    }
    // The screen cache is bounded. Rasterize lines in photo coordinates at
    // export, using strips so the extra working set stays bounded on mosaics.
    p.drawImage(0,0,d->display);
    const int width = d->frame.width(), height = d->frame.height();
    const int rows = std::max(1,16000000/width);
    for (int y=0; y<height; y+=rows) {
        const QRect area(0,y,width,std::min(rows,height-y));
        auto layer = d->renderOverlay(d->frame,area,false);
        d->mask(layer,d->frame,area.topLeft());
        p.drawImage(area.topLeft(),layer);
    }
    d->paintDetails(p);
}

void Map::paintOverview(QPainter &p, bool preview) const
{
    // Keep the original layer-by-layer alpha rounding for a settled view and
    // for PNG. SVG has its own vector path. A move reuses the same preview.
    if (preview && !d->overviewPreview.isNull()) p.drawImage(d->overview.rect,d->overviewPreview);
    else d->overview.paint(p);
}

unsigned Map::usedFonts() const
{
    unsigned fonts = d->legend.usedFonts() | d->overview.usedFonts();
    if (std::any_of(d->grid.cbegin(),d->grid.cend(),[](const Line &line){return line.visible;}))
        fonts |= labelFontMask(true,false);
    return fonts;
}

void Map::svg(QXmlStreamWriter &w, bool includeOverview) const
{
    d->validateExport();
    const auto &style = d->style;
    const QString art = style.value("art_style").toString("standard");
    const QRectF rect(QPointF{},d->frame);
    svgImage(w,"photograph",d->display,rect);
    if (!d->camera) return;
    if (!d->coverage.isNull()) {
        w.writeStartElement("defs"); w.writeStartElement("mask");
        w.writeAttribute("id","photo-lit-coverage");
        w.writeAttribute("maskUnits","userSpaceOnUse");
        w.writeAttribute("x","0"); w.writeAttribute("y","0");
        w.writeAttribute("width",QString::number(d->frame.width()));
        w.writeAttribute("height",QString::number(d->frame.height()));
        svgImage(w,"photo-lit-mask",d->coverage,rect);
        w.writeEndElement(); w.writeEndElement();
        w.writeStartElement("g");
        w.writeAttribute("id","photo-lit-map-layers");
        w.writeAttribute("mask","url(#photo-lit-coverage)");
        w.writeAttribute("data-threshold",QString::number(d->threshold));
    }
    if (style.value("elevation_enabled").toBool()) {
        // Keep the exported RGBA overlay independently reusable. The cached
        // opaque colours remain unchanged when the opacity slider moves.
        const int a = int(std::nearbyint(255*opacity(style,"elevation_opacity",.35)));
        QImage layer = d->colorsLayer;
        if (a!=255 && !layer.isNull()) {
            layer = layer.convertToFormat(QImage::Format_ARGB32);
            if (layer.isNull()) throw std::bad_alloc();
            auto *pixels = reinterpret_cast<QRgb *>(layer.bits());
            for (int i=0; i<layer.width()*layer.height(); ++i)
                if (qAlpha(pixels[i])) pixels[i] = (pixels[i]&0xffffffu)|(QRgb(a)<<24);
        }
        svgImage(w,"elevation-overlay",layer,rect);
    }
    auto begin = [&](const QString &id, const QString &key,double fallback) {
        w.writeStartElement("g"); w.writeAttribute("id",id);
        w.writeAttribute("opacity",number(opacity(style,key,fallback)));
    };
    if (style.value("contour_enabled").toBool()) {
        begin("elevation-contours","contour_opacity",.65);
        svgLines(w,d->contours,Kind::Contour,d->frame,art);
        w.writeEndElement();
    }
    if (!d->grid.isEmpty()) {
        begin("selenographic-grid","grid_opacity",.45);
        svgLines(w,d->grid,Kind::Grid,d->frame,art);
        w.writeEndElement();
    }
    if (!d->coverage.isNull()) w.writeEndElement();
    if (style.value("terminator_enabled").toBool()) {
        begin("lunar-terminator","terminator_opacity",1);
        w.writeAttribute("data-source",style.value("terminator_source").toString("photo"));
        w.writeAttribute("data-model","reference-sphere");
        if (style.value("terminator_source")=="ephemeris") w.writeAttribute("data-utc",d->utc);
        w.writeTextElement("title",style.value("terminator_source")=="ephemeris"
                            ? "Calculated lunar terminator · "+d->utc+" · reference sphere"
                            : "Photo-estimated lunar terminator · approximate reference-sphere boundary");
        svgLines(w,d->terminator,Kind::Terminator,d->frame,art);
        w.writeEndElement();
    }
    d->legend.svg(w,"elevation-legend");
    if (includeOverview) svgOverview(w);
}

void Map::svgOverview(QXmlStreamWriter &w) const
{
    d->overview.svg(w,"photo-overview");
}

} // namespace moon
