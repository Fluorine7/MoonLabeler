// SPDX-License-Identifier: GPL-3.0-or-later
// Included in Map.cpp's anonymous namespace. Lines stay in photo coordinates for SVG.
enum class Kind { Contour, Grid, Terminator };
struct Line {
    struct Trace { int start, end; double top, bottom; };
    QPainterPath path;
    QList<Trace> traces;
    bool major = false;
    double level = 0;
    QString caption;
    QPointF baseline;
    QPainterPath glyphs;
    QRectF captionBounds;
    bool visible = false;
};

QList<Line> contourLines(const Raster &raster, QSize frame, double interval, bool simplify)
{
    const int w = raster.size.width(), h = raster.size.height();
    const double sx = double(frame.width())/w, sy = double(frame.height())/h;
    const double minLength = simplify ? std::min(frame.width(),frame.height())*.009 : 1e-6;

    // Marching squares. Integer edge IDs let adjacent cells share vertices
    // exactly, even when a contour goes through a height sample.
    struct Edge { QPointF p; int link[2]{-1,-1}; };
    QList<Line> result;
    double lo = INFINITY, hi = -INFINITY;
    for (double z : raster.values) if (std::isfinite(z)) {
        lo = std::min(lo,z); hi = std::max(hi,z);
    }
    if (!(lo < hi) || w < 2 || h < 2) return {};
    if (std::floor(hi/interval)-std::ceil(lo/interval) > 160 ||
        lo/interval < INT_MIN+1 || hi/interval > INT_MAX-1)
        fail(ui("高程范围异常，请检查 DEM 单位。", "Check the DEM height range and units."));
    const auto a = raster.values.constData();
    const int firstLevel = int(std::ceil(lo/interval)), lastLevel = int(std::floor(hi/interval));
    if (lastLevel<firstLevel) return {};
    // Visit cells only at heights they cross. For very steep or noisy data,
    // fall back to a per-level scan rather than holding very large lists.
    std::vector<std::vector<int>> cells(lastLevel-firstLevel+1);
    int hits = 0;
    for (int y=0; y<h-1 && hits<=8000000; ++y) for (int x=0; x<w-1; ++x) {
        const int i = y*w+x;
        if (!std::isfinite(a[i]+a[i+1]+a[i+w]+a[i+w+1])) continue;
        const auto bounds = std::minmax({a[i],a[i+1],a[i+w],a[i+w+1]});
        const int begin = int(std::floor(bounds.first/interval))+1;
        const int end = int(std::floor(bounds.second/interval));
        for (int level=begin; level<=end; ++level) {
            cells[level-firstLevel].push_back(i);
            ++hits;
        }
    }
    const bool scan = hits>8000000;
    if (scan) cells.clear();
    std::vector<int> address(2*w*h,-1), order;
    std::vector<Edge> storage;
    for (int idx=firstLevel; idx<=lastLevel; ++idx) {
        const double level = interval*idx;
        auto cell = [&](int i) {
            double z[] = {a[i],a[i+1],a[i+w+1],a[i+w]};
            if (scan && !std::isfinite(z[0]+z[1]+z[2]+z[3])) return;
            int code = (z[0]>=level) | ((z[1]>=level)<<1) | ((z[2]>=level)<<2) | ((z[3]>=level)<<3);
            if (code == 0 || code == 15) return;
            if (code == 5 || code == 10)
                code = (z[0]-level)*(z[2]-level) >= (z[1]-level)*(z[3]-level) ? 5 : 10;
            // Order of edge indices: top, right, bottom, left.
            static const int cases[16][4] = {
                {},{3,0},{0,1},{3,1},{1,2},{0,1,2,3},{0,2},{3,2},
                {2,3},{0,2},{0,3,1,2},{1,2},{1,3},{0,1},{0,3},{}
            };
            const int key[] = {2*i,2*(i+1)+1,2*(i+w),2*i+1};
            const int start[] = {0,1,3,0}, end[] = {1,2,2,3};
            int count = (code==5 || code==10) ? 4 : 2;
            for (int j=0; j<count; ++j) {
                int side = cases[code][j], id = key[side];
                const int other = key[cases[code][j^1]];
                if (address[id]>=0) { storage[address[id]].link[1] = other; continue; }
                address[id] = int(storage.size());
                double f = (level-z[start[side]])/(z[end[side]]-z[start[side]]);
                double px = side%2 == 0 ? f : double(side==1);
                double py = side%2 == 1 ? f : double(side==2);
                storage.push_back({{(i%w+.5+px)*sx,(i/w+.5+py)*sy},{other,-1}});
                order.push_back(id);
            }
        };
        if (scan) {
            for (int y=0; y<h-1; ++y) for (int x=0; x<w-1; ++x) cell(y*w+x);
        } else {
            for (int i : cells[idx-firstLevel]) cell(i);
        }
        Line line;
        line.major = idx%5 == 0;
        line.level = level;
        line.path.reserve(int(order.size()));
        QPolygonF points;
        // Join open traces from their endpoints before consuming closed loops.
        for (bool open : {true,false}) for (int start : order) {
            Edge &first = storage[address[start]];
            if (first.link[0]<0 || (open && first.link[1]>=0)) continue;
            points.clear();
            points.append(first.p);
            int current = start;
            for (;;) {
                auto &e = storage[address[current]];
                int next = e.link[0];
                if (next<0) break;
                e.link[0] = e.link[1]; e.link[1] = -1;
                auto &f = storage[address[next]];
                if (f.link[0] == current) f.link[0] = f.link[1];
                f.link[1] = -1;
                points.append(f.p);
                current = next;
            }
            int keep = 1;
            QPointF delta = points[1]-points[0];
            for (int j=1; j<points.size()-1; ++j) {
                const QPointF next = points[j+1]-points[j];
                if (std::abs(delta.x()*next.y()-delta.y()*next.x())>1e-8)
                    points[keep++] = points[j];
                delta = next;
            }
            points[keep++] = points.last();
            points.resize(keep);
            double length = 0;
            for (int j=1; j<keep && length<minLength; ++j)
                length += QLineF(points[j-1],points[j]).length();
            if (length >= minLength) {
                const auto bounds = points.boundingRect();
                const int start = line.path.isEmpty() ? 0 : line.path.elementCount();
                line.path.addPolygon(points);
                line.traces.append({start,line.path.elementCount(),bounds.top(),bounds.bottom()});
            }
        }
        for (int id : order) address[id] = -1;
        storage.clear();
        order.clear();
        if (!line.path.isEmpty()) result.append(std::move(line));
    }
    return result;
}

// Keep the grid sampling sequence for caption placement. A painter path may
// discard coincident vertices when a sampled meridian just touches the frame.
struct GridSegment {
    QPolygonF active, longest;
    double current = 0, length = 0;

    void add(QPointF start, QPointF end)
    {
        if (active.isEmpty()) active.append(start);
        const auto v = end-active.last();
        current+=mn::stable::hypot(v.x(),v.y());
        active.append(end);
    }

    void finish()
    {
        // Near-identical symmetric segments keep the first candidate.
        if (current>length+1e-8) {
            active.swap(longest);
            length = current;
        }
        current = 0;
        active.clear();
    }
};

// Remove residual trigonometric noise before exact rectangle tests and SVG
// rounding. Only generated display coordinates are normalised this way.
double mapCoordinate(double v) { return std::nearbyint(v*1e8)/1e8; }

template<class Path>
QPainterPath projected(const Camera &cam, QSize frame, int span, const Path &sample, GridSegment *segment = nullptr)
{
    const auto &m = cam.m;
    const double scale = (mn::stable::hypot(m[0]+m[4],m[1]-m[3])+mn::stable::hypot(m[0]-m[4],m[1]+m[3]))*.5;
    const double step = std::clamp(1./(degree*std::max(1.,scale)),.05,.5);
    const int n = int(std::ceil(span/step));
    QPainterPath path;
    std::optional<QPointF> previous;
    std::optional<QPointF> last;
    for (int i=0; i<=n; ++i) {
        auto next = cam.project(sample(double(i)/n));
        if (previous && next) {
            const auto delta = *next-*previous;
            double lo = 0, hi = 1;
            auto clip = [&](double direction, double distance) {
                if (std::abs(direction)<1e-12) return distance >= 0;
                if (direction < 0) lo = std::max(lo,distance/direction);
                else hi = std::min(hi,distance/direction);
                return lo <= hi;
            };
            if (clip(-delta.x(),previous->x()) && clip(delta.x(),frame.width()-previous->x())
                && clip(-delta.y(),previous->y()) && clip(delta.y(),frame.height()-previous->y())) {
                const QPointF start = *previous+delta*lo, end = *previous+delta*hi;
                const auto gap = last ? start-*last : QPointF{};
                if (!last || QPointF::dotProduct(gap,gap)>1e-10) {
                    if (segment) segment->finish();
                    path.moveTo(start);
                }
                if (segment) segment->add(start,end);
                path.lineTo(end);
                last = end;
            } else last.reset();
        } else last.reset();
        previous = next;
    }
    if (segment) segment->finish();
    return path;
}

int gridFont(QSize size) { return std::max(6,int(std::nearbyint(std::min(size.width(),size.height())*.009))); }

QList<Line> gridLines(const Camera &cam, QSize frame, int spacing, bool annotate = true)
{
    QList<Line> lines;
    if (spacing <= 0) return lines;
    const double pad = std::min(frame.width(),frame.height())*.012;
    const int size = gridFont(frame);
    const double halo = std::max(1.,size*.12)*.5;
    QList<QRectF> occupied;
    for (bool meridian : {true,false}) {
        const int span = meridian ? 180 : 360;
        for (int deg = meridian ? -180 : -90+spacing; deg < (meridian?180:90); deg += spacing) {
            Line line;
            line.major = deg == 0;
            GridSegment segment;
            line.path = projected(cam,frame,span,[=](double f) {
                double a = (f-.5)*span;
                return meridian ? surface(a,deg) : surface(deg,a);
            },&segment);
            if (line.path.isEmpty() || segment.length+1e-8 < pad*8) continue;
            const auto suffix = meridian ? (deg<0 ? "W":"E") : (deg<0 ? "S":"N");
            const QString caption = deg ? QString::number(std::abs(deg))+"°"+suffix : (meridian?"0° lon":"0° lat");
            constexpr double fractions[2][5] = {{.2,.8,.3,.7,0.},{.5,.4,.6,.3,.7}};
            if (annotate) for (double k : fractions[meridian]) {
                if (!k) break;
                const auto v = segment.longest.at(int(k*segment.longest.size()));
                const QPointF p(mapCoordinate(std::clamp(v.x()+pad*.3,pad,std::max(pad,frame.width()-6*pad))),
                                mapCoordinate(std::clamp(v.y()-pad*.3,1.5*pad,frame.height()-pad)));
                const QRectF box(p.x()-size*.2,p.y()-size*1.2,size*(caption.size()*.7+.4),size*1.6);
                if (std::any_of(occupied.cbegin(),occupied.cend(),[&](QRectF r){return r.intersects(box);})) continue;
                line.caption = caption; line.baseline = p;
                // Visibility depends on the bundled font's outline metrics.
                // Qt's native glyph paths can differ slightly with hinting.
                line.captionBounds = labelInkBounds(caption,size,true).translated(p)
                    .adjusted(-halo,-halo,halo,halo);
                line.glyphs = labelPath(caption,size,true).translated(p);
                occupied.append(box);
                break;
            }
            lines.append(std::move(line));
        }
    }
    return lines;
}

QList<Line> terminatorLines(const Camera &cam, const QImage &photo, bool theoretical)
{
    Vec sun = cam.axis(9);
    const QSize frame = photo.size(), sample = bounded(frame,480);
    const int w = sample.width(), h = sample.height();
    cv::Mat smooth;
    QList<double> domain;
    if (!theoretical) {
        if (std::min(w,h)<8) return {};
        const auto luma = photoSample<1>(photo,sample);
        luma.convertTo(smooth,CV_32F);
        cv::GaussianBlur(smooth,smooth,{},1.2);
        QList<uchar> valid(w*h);
        QList<double> data(w*h*3);
        for (int y=0; y<h; ++y) for (int x=0; x<w; ++x) {
            const int i = y*w+x;
            const auto v = cam.inverse({(x+.5)*frame.width()/w,(y+.5)*frame.height()/h});
            if (!v || v->dot(cam.axis(0)) <= .12) continue;
            data[3*i] = v->x; data[3*i+1] = v->y; data[3*i+2] = v->z;
            valid[i] = 255;
            domain.append(smooth.at<float>(y,x));
        }
        double normal[3];
        if (!mn_photo_sun(luma.data,valid.constData(),data.constData(),w,h,normal)) return {};
        sun = {normal[0],normal[1],normal[2]};
    }
    sun = sun.unit();
    const double x=std::abs(sun.x), y=std::abs(sun.y), z=std::abs(sun.z);
    const Vec a = sun.cross(x<=y && x<=z ? Vec{1,0,0} : y<=z ? Vec{0,1,0} : Vec{0,0,1}).unit();
    const Vec b = sun.cross(a);
    Line line;
    line.path = projected(cam,frame,360,[&](double f) {
        double angle=f*360*degree;
        double s,c;
        mn::stable::sincos(angle,s,c);
        return a*c+b*s;
    });
    if (!theoretical) {
        QList<double> levels;
        // An unevenly projected line must be checked per unit of image length.
        QTransform scale;
        scale.scale(double(w)/frame.width(),double(h)/frame.height());
        for (const auto &points : line.path.toSubpathPolygons(scale)) {
            QList<double> distance(points.size());
            for (int i=1; i<points.size(); ++i)
                distance[i] = distance[i-1]+QLineF(points[i-1],points[i]).length();
            const int n = std::max(2,int(distance.last()));
            for (int i=0, j=1; i<n; ++i) {
                const double offset = distance.last()*i/(n-1);
                while (j<distance.size()-1 && distance[j]<offset) ++j;
                const double span = distance[j]-distance[j-1];
                const auto point = QLineF(points[j-1],points[j]).pointAt(span>0 ? (offset-distance[j-1])/span : 0.);
                const int x = std::clamp(int(std::nearbyint(point.x())),0,w-1);
                const int y = std::clamp(int(std::nearbyint(point.y())),0,h-1);
                levels.append(smooth.at<float>(y,x));
            }
        }
        const double low = quantile(domain,.02), high=quantile(domain,.9);
        if (levels.isEmpty() || domain.isEmpty() || quantile(levels,.5) > low+(high-low)*.25) return {};
    }
    return {line};
}

struct Ink { const char *minor, *major, *grid, *edge, *sun; };
Ink theme(const QString &art)
{
    if (art=="manuscript") return {"#efcf82","#efcf82","#f0cc7b","#17242f","#f3a46e"};
    if (art=="topographic") return {"#34250e","#34250e","#edd99b","#e7d39c","#91d8e5"};
    if (art=="cyanotype") return {"#a7d2dd","#e3efdf","#c0e2e7","#102d48","#e5c389"};
    if (art=="copperplate") return {"#8f704e","#7d4e2c","#875c3a","#eedfbd","#9a4d36"};
    if (art=="inkwash") return {"#536663","#b94d37","#ac4c38","#ede7d5","#a84335"};
    if (art=="redalert") return {"#536c36","#d8c681","#c8d5a0","#17251b","#e1a767"};
    if (art=="relief_atlas") return {"#283e3c","#232c3e","#dfdbc0","#d9d7b5","#f3e5b1"};
    return {"#e4bd73","#e4bd73","#a7d9ed","#18232b","#f3a46e"};
}

QList<QPen> linePens(Kind kind, bool major, QSize frame, const QString &art)
{
    const int s = std::min(frame.width(),frame.height());
    const auto ink = theme(art);
    const bool relief = art=="relief_atlas" && kind==Kind::Contour;
    QColor color, edge(ink.edge);
    double width;
    QList<double> dash;
    if (kind==Kind::Grid) {
        width = major ? std::max(1.8,s*.0022) : std::max(1.25,s*.0016);
        color = QColor(ink.grid);
        if (!major) dash = {7,4};
    } else if (kind==Kind::Terminator) {
        width = std::max(2.8,s*.0028); color = QColor(ink.sun); dash = {10,5};
    } else {
        width = major ? std::max(1.8,s*.0018) : std::max(1.1,s*.0011);
        if (relief) width = major ? std::max(.75,s*.00082) : std::max(.38,s*.00042);
        color = QColor(major ? ink.major : ink.minor);
    }
    if (kind!=Kind::Contour && (art=="standard" || art=="manuscript" || art=="topographic"))
        edge = QColor(kind==Kind::Grid ? "#15212a" : "#14212b");
    edge.setAlphaF(.65);
    QPen inner(color,width,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin);
    QPen outer(edge,width*1.8,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin);
    if (!dash.isEmpty()) {
        inner.setDashPattern(dash);
        outer.setDashPattern({dash[0]/1.8,dash[1]/1.8});
    }
    return relief && !major ? QList<QPen>{inner} : QList<QPen>{outer,inner};
}

void paintLines(QPainter &p, const QList<Line> &lines, Kind kind, QSize frame, const QString &art,
                double top = 0, double bottom = INFINITY)
{
    QPainterPath segment;
    for (const auto &line : lines) {
        const auto pens = linePens(kind,line.major,frame,art);
        if (kind!=Kind::Contour) {
            for (const QPen &pen : pens) p.strokePath(line.path,pen);
            continue;
        }
        // Qt rasterizes a compound path across the entire bounding box.
        // Disjoint islands share one SVG height but are cheaper to paint apart.
        const double pad = pens.first().widthF()+1;
        for (const auto &trace : line.traces) {
            if (trace.bottom<top-pad || trace.top>bottom+pad) continue;
            segment.clear();
            segment.moveTo(line.path.elementAt(trace.start));
            for (int i=trace.start+1; i<trace.end; ++i) segment.lineTo(line.path.elementAt(i));
            for (const QPen &pen : pens) p.strokePath(segment,pen);
        }
    }
}

double gridHalo(QSize frame) { return std::max(1.,gridFont(frame)*.12); }

QRect gridInkRect(const Line &line, QSize frame)
{
    const double pad = gridHalo(frame)+1;
    return line.glyphs.boundingRect().adjusted(-pad,-pad,pad,pad).toAlignedRect();
}

void paintGridText(QPainter &p, const QList<Line> &lines, QSize frame, const QString &art,
                   const QImage &coverage, int alpha)
{
    QColor edge("#10151d"), fill(theme(art).grid);
    // Unmasked captions draw the halo and face separately. Masked ones
    // apply opacity to the complete glyph after its photographic mask.
    if (coverage.isNull()) {
        edge.setAlpha(alpha);
        fill.setAlpha(alpha);
    }
    const QPen halo(edge,gridHalo(frame));
    for (const auto &line : lines) {
        if (!line.visible) continue;
        if (coverage.isNull()) {
            p.strokePath(line.glyphs,halo);
            p.fillPath(line.glyphs,fill);
            continue;
        }
        // The hard polygon rejects clipped captions. Its feather may still
        // pass through an accepted one. Mask just the glyph bounds so changing
        // label visibility never invalidates the full grid preview.
        const auto rect = gridInkRect(line,frame);
        QImage text(rect.size(),QImage::Format_ARGB32_Premultiplied);
        if (text.isNull()) throw std::bad_alloc();
        text.fill(Qt::transparent);
        QPainter layer(&text);
        layer.setRenderHints(QPainter::Antialiasing|QPainter::SmoothPixmapTransform);
        layer.translate(-rect.topLeft());
        layer.strokePath(line.glyphs,halo);
        layer.fillPath(line.glyphs,fill);
        layer.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        layer.drawImage(QRect({},frame),coverage);
        layer.end();
        pixels::attenuate(text,alpha);
        p.drawImage(rect.topLeft(),text);
    }
}
