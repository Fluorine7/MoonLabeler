// SPDX-License-Identifier: GPL-3.0-or-later
// Shape complete strings before positioning graphemes. Preview and both export
// formats use the same baseline coordinates, including fallback typefaces.

struct TypeStyle {
    double scale = 1, spacing = 0, rise = 0;
    bool region = false, capitals = false, italic = false;
};

TypeStyle styleFor(const QString &art, const Feature &f) {
    const auto kind = f.kind.section(',', 0, 0);
    const bool sea = kind=="Mare" || kind=="Oceanus";
    const bool bay = kind=="Lacus" || kind=="Palus" || kind=="Sinus";
    const bool linear = kind=="Mons" || kind=="Rima" || kind=="Dorsum" || kind=="Rupes" ||
                        kind=="Vallis" || kind=="Catena" || kind=="Promontorium";
    const bool sat = kind=="Satellite Feature";
    if (art=="relief_atlas")
        return {sea ? 1.28 : linear ? 1.1 : sat ? .69 : 1., 0, 0, true, false, true};
    if (art=="redalert") {
        if (sea) return {1.4, .055, 0, true, true};
        if (bay) return {1.1, .025, 0, true, true};
        if (linear) return {.85,.015};
        return {sat ? .72 : 1.,.02,0,false,true};
    }
    if (art=="cyanotype" || art=="copperplate" || art=="inkwash") {
        bool blue = art=="cyanotype", copper = art=="copperplate";
        if (sea) return {copper ? 1.6 : 1.45,blue ? .14 : .08,copper ? .045 : 0.,true,blue||copper};
        if (bay) return {1.1,.06,0,true,blue||copper};
        if (linear) return {.85,blue ? .025 : 0.,0,false,false,copper};
        if (sat) return {.7,.02,0,false,blue};
        return {1,blue ? .045 : .015,0,false,blue};
    }
    if (art=="manuscript") {
        if (sea) return {1.85,.18,.09,true,true};
        if (bay) return {1.12,.08,0,true,true};
        if (kind=="Mons" && f.diameter>=80) return {1.3,.12,.055,true,true};
        if (linear) return {.8,0,0,false,false,true};
        if (sat) return {.68,.02,0,false,true};
        return {1,.035,0,false,true};
    }
    if (art=="topographic")
        return {satellite(f) ? .68 : f.landing() ? .8 : f.diameter>=80 ? 1.25 : 1.,0,0,true};
    return {};
}

struct Palette {
    const char *text, *line, *site, *mark, *halo;
    double haloRatio, faceRatio;
};

const QHash<QString,Palette> palettes = {
    {"topographic",  {"#f3dfa0","#d2b765","#8bdddf","#69c1cb","#352e19",.16,0}},
    {"manuscript",   {"#f4e0a8","#d7af59","#f0c27f","#d5a25c","#182029",.16,.012}},
    {"cyanotype",    {"#e3f2ee","#a8d7e0","#f0d9a4","#d8c08c","#102d48",.16,0}},
    {"copperplate",  {"#412a21","#6e4836","#974b35","#974b35","#f3e3bb",.10,.028}},
    {"inkwash",      {"#243c40","#656c68","#a84335","#a84335","#f2ead8",.10,.028}},
    {"redalert",     {"#f4eccb","#d7d39c","#efb963","#d4a251","#17251b",.12,0}},
    {"relief_atlas", {"#182739","#182739","#732e24","#732e24","#f4eedb",.095,.018}}
};

void appearance(Caption &c, const Settings &s, const Feature &f, int pixels) {
    const auto palette = palettes.constFind(s.art);
    if (palette==palettes.cend()) {
        c.face = c.line = QColor(f.landing() ? s.style["landing_color"].toString("#79d9ef")
                                             : s.style["color"].toString("#f5f5f2"));
        c.halo = QColor("#141923");
        c.haloWidth = std::max(2.,pixels*.06);
        return;
    }
    c.art = true;
    c.face = QColor(f.landing() ? palette->site : palette->text);
    c.line = QColor(f.landing() ? palette->mark : palette->line);
    c.halo = QColor(palette->halo);
    c.haloWidth = std::max(s.art=="relief_atlas" ? 1.8 : 2.4, pixels*palette->haloRatio);
    c.faceWidth = palette->faceRatio ? std::max(.35, pixels*palette->faceRatio) : 0;
    if (s.art=="topographic" && satellite(f)) c.face = QColor("#d5c798");
    if (s.art=="inkwash" && (c.region || f.diameter>=80)) c.face = QColor("#a63f32");
}

// Family and weight are shared by the whole layout. Resolve an installed
// face once per pass, so a later pass can still pick up a newly added font.
struct CaptionFont {
    QString requested;
    bool serif;
    QFont face;
    QHash<quint64,QPainterPath> customPaths;
    explicit CaptionFont(const Settings &s) {
        requested=s.artistic() ? QString{} : s.style["font_family"].toString().trimmed();
        serif=s.artistic() ? palettes.value(s.art).faceRatio>0 : requested==labelFamily(true);
        const bool bold=s.artistic() ? s.art=="redalert" : s.style["font_weight"]!="normal";
        if (requested==labelFamily(serif)) requested.clear();
        face=makeLabelFont(s.tiers[0],serif,bold,requested);
    }
};

// Keep the same em advances for art style sizing and for glyphs placed on a
// circular baseline. These are cartographic proportions, not font metrics.
double nominalAdvance(char32_t ch) {
    if (QChar::combiningClass(ch)) return 0.;
    if ((ch>=0x1100 && ch<=0x115f) || ch==0x2329 || ch==0x232a ||
        (ch>=0x2e80 && ch<=0xa4cf && ch!=0x303f) ||
        (ch>=0xa960 && ch<=0xa97c) || (ch>=0xac00 && ch<=0xd7a3) ||
        (ch>=0xf900 && ch<=0xfaff) || (ch>=0xfe10 && ch<=0xfe19) ||
        (ch>=0xfe30 && ch<=0xfe6f) || (ch>=0xff01 && ch<=0xff60) ||
        (ch>=0xffe0 && ch<=0xffe6) || (ch>=0x16fe0 && ch<=0x18dff) ||
        (ch>=0x1b000 && ch<=0x1b2ff) || (ch>=0x1f300 && ch<=0x1faff) ||
        (ch>=0x20000 && ch<=0x3fffd)) return 1.;
    if (QChar::isSpace(ch)) return .32;
    if (ch<128 && QStringLiteral("Iil.,:;!|'").contains(QChar(char16_t(ch)))) return .30;
    if (ch=='M' || ch=='W' || ch=='m' || ch=='w') return .9;
    return .66;
}

double captionSpan(const QString &text, TypeStyle type) {
    // Compensate each addition so a name whose fitted size lands on half a
    // pixel uses the intended even rounding, independent of its length.
    double width=0, residual=0;
    const auto points=text.toUcs4();
    for (const auto ch : points) {
        const double advance=nominalAdvance(ch), next=width+advance;
        residual += width>=advance ? (width-next)+advance : (advance-next)+width;
        width=next;
    }
    return (width+residual) + type.spacing*std::max(0,int(points.size())-1);
}

int sizeFor(const Settings &s, const Candidate &item, const QString &text, TypeStyle type) {
    const Feature &f = *item.feature;
    if (s.art=="topographic") return std::max(10,int(std::nearbyint(s.tiers[0]*type.scale)));
    if (s.artistic()) {
        double extent = s.shortSide*.68;
        if (type.region) {
            double diameter = f.diameter*s.scale/radius*std::sqrt(std::max(.05,item.depth));
            extent = std::min(extent,std::max(s.tiers[0]*5.,diameter*.95));
        }
        double ems = std::max(1.,captionSpan(text,type));
        const auto fitted=rounded(std::min(s.tiers[0]*type.scale,extent/ems),1e9);
        return std::max(8,int(std::nearbyint(fitted)));
    }
    if (f.landing()) return s.tiers[2];
    const auto &camera = s.camera;
    const double q = radius/camera.g[12], z = item.depth;
    const double denom=1-q*z;
    double area = s.scale*s.scale*std::abs(z-q)/(denom*denom*denom);
    if (camera.k!=0 || camera.k2!=0) {
        const auto model = camera.model(surface(f.lat,f.lon));
        if (model) {
            const Matrix &m = camera.m;
            const QPointF p(m[0]*model->x()+m[1]*model->y()+m[2],m[3]*model->x()+m[4]*model->y()+m[5]);
            const double r=length(p-camera.center)/camera.scale, r2=r*r;
            area *= std::abs((1+camera.k*r2+camera.k2*r2*r2)*(1+3*camera.k*r2+5*camera.k2*r2*r2));
        }
    }
    double diameter = rounded(f.diameter*std::sqrt(area)/(radius*s.shortSide),1e10);
    return s.tiers[diameter>=.02 ? 0 : diameter>=.008 ? 1 : 2];
}

struct Row {
    QList<TextRun> runs;
    double width = 0, offset = 0;
};

// Preserve the original editable text (including decomposed accents) and
// assign each grapheme a reproducible advance in the bundled design grid.
Row shape(const QString &text, const Caption &c, TypeStyle type, int size, double offset=0) {
    Row row;
    row.offset=offset;
    const double tracking=type.spacing*size;
    QTextBoundaryFinder boundaries(QTextBoundaryFinder::Grapheme,text);
    int start=0;
    for (int end=int(boundaries.toNextBoundary());end>=0;end=int(boundaries.toNextBoundary())) {
        const QString unit=text.mid(start,end-start);
        const double advance=labelAdvance(unit,size,c.serif,c.font.bold())+(end<text.size() ? tracking : 0);
        row.runs.append({unit,{row.width,0},0,advance,size});
        row.width+=advance;
        start=end;
    }
    if (text.isRightToLeft()) row.runs={{text,{},0,row.width,size}};
    return row;
}

struct Curve {
    QPolygonF points;
    QList<double> stations;
    double total = 0;

    void add(QPointF p) {
        if (!points.isEmpty()) {
            const double distance = length(p-points.back());
            if (distance < 1e-8) return;
            total += distance;
        }
        points << p;
        stations << total;
    }
    int index(double d) const {
        auto it = std::upper_bound(stations.cbegin(),stations.cend(),d);
        return std::clamp(int(it-stations.cbegin()),1,int(points.size())-1);
    }
    QPointF sample(double d) const {
        d = std::clamp(d,0.,total);
        auto i = index(d);
        double t = (d-stations[i-1])/(stations[i]-stations[i-1]);
        return points[i-1]*(1-t) + points[i]*t;
    }
    Curve regular(double step) const {
        Curve result;
        if (total<1e-5) return result;
        const int n = int(std::clamp(std::ceil(total/step),1.,2047.));
        for (int i=0; i<=n; ++i) result.add(sample(total*i/n));
        return result;
    }
    Curve smooth(double sigma) const {
        Curve result;
        int half = int(std::clamp(std::ceil(3*sigma),2.,64.));
        std::vector<double> weights(size_t(half+1));
        for (int j=0; j<=half; ++j) weights[j] = rounded(std::exp(-.5*j*j/(sigma*sigma)),1e12);
        for (int i=0; i<points.size(); ++i) {
            QPointF p;
            double sum=0;
            for (int j=-half; j<=half; ++j) {
                double w = weights[std::abs(j)];
                p += points[std::clamp(i+j,0,int(points.size())-1)]*w;
                sum += w;
            }
            result.add(snap(p/sum));
        }
        return result;
    }
    Curve offset(double amount) const {
        Curve result;
        for (int i=0; i<points.size(); ++i) {
            QPointF d = points[std::min(i+1,int(points.size())-1)]-points[std::max(i-1,0)];
            result.add(points[i]+QPointF(-d.y(),d.x())*(amount/std::max(1e-8,length(d))));
        }
        return result;
    }
};

QList<Curve> projections(const Settings &s, const QJsonArray &paths) {
    QList<Curve> result;
    for (const auto &path : paths) {
        Curve coordinates, segment;
        for (const auto &p : path.toArray()) {
            QPointF coordinate = point(p);
            if (!coordinates.points.isEmpty()) {
                double last = coordinates.points.back().x();
                coordinate.setX(last + std::remainder(coordinate.x()-last,360.));
            }
            coordinates.add(coordinate);
        }
        auto flush = [&] {
            if (segment.total >= 1e-5) {
                if (segment.points.back().x()<segment.points.front().x() ||
                    (std::abs(segment.points.back().x()-segment.points.front().x())<1e-5 &&
                     segment.points.back().y()>segment.points.front().y())) {
                    Curve reversed;
                    for (auto it = segment.points.crbegin(); it!=segment.points.crend(); ++it) reversed.add(*it);
                    segment=std::move(reversed);
                }
                result << segment.regular(2.);
            }
            segment = {};
        };
        for (auto p : coordinates.regular(.1).points) {
            auto xy = s.camera.project(surface(p.y(),p.x()));
            if (xy && s.contains(snap(*xy))) segment.add(snap(*xy));
            else flush();
        }
        flush();
    }
    std::stable_sort(result.begin(),result.end(),[](const Curve &a,const Curve &b){return a.total>b.total;});
    return result;
}

bool follow(const Row &row, const Curve &axis, double center, QList<TextRun> &runs, double &cost) {
    // Each language has a separate arc length after offset, preventing the
    // letters along the inner curve from bunching up on a bend.
    const Curve line = axis.offset(row.offset);
    if (line.points.size()!=axis.points.size() || line.total<row.width) return false;
    const int i = axis.index(center);
    double t = (center-axis.stations[i-1])/(axis.stations[i]-axis.stations[i-1]);
    double origin = line.stations[i-1]*(1-t)+line.stations[i]*t-row.width/2;
    if (origin<0 || origin+row.width>line.total) return false;
    double previous = 0, previousAdvance=0, turns=0;
    bool first = true;
    for (auto run : row.runs) {
        const double d = origin+run.baseline.x()+run.advance/2;
        const double reach = std::max(run.size*.5,run.advance*.45);
        QPointF tangent = line.sample(d+reach)-line.sample(d-reach);
        if (length(tangent)<1e-6) return false;
        tangent /= length(tangent);
        run.angle = rounded(mn::stable::atan2(tangent.y(),tangent.x())/degree,65536);
        if (std::abs(run.angle)>95) return false;
        if (!first) {
            const double turn=std::abs(run.angle-previous);
            if (turn>14 && previousAdvance<=run.size*1.5 && run.advance<=run.size*1.5) return false;
            turns+=turn;
        }
        run.baseline = snap(line.sample(d)-tangent*(run.advance/2));
        previous = run.angle;
        previousAdvance=run.advance;
        first = false;
        runs << run;
    }
    if (row.runs.size()>1) cost+=turns/(row.runs.size()-1);
    return true;
}

QTransform glyphTransform(const TextRun &run,QPointF offset={}) {
    double sine,cosine;
    mn::stable::sincos(run.angle*degree,sine,cosine);
    const auto point=offset+run.baseline;
    return {cosine,sine,-sine,cosine,point.x(),point.y()};
}

QRectF envelope(const TextRun &run) {
    const QRectF rect(0,-run.size,run.advance,run.size*1.25);
    return snap(glyphTransform(run).mapRect(rect));
}

bool landform(Caption &c, const Settings &s, Label &label, TypeStyle type, const QJsonArray &paths, bool bilingual) {
    if (label.text.size()<2 || label.text.size()>512 || paths.isEmpty()) return false;
    const auto curves = projections(s,paths);
    if (curves.isEmpty()) return false;
    QStringList parts{label.text};
    int separator = int(label.text.indexOf(" · "));
    if (bilingual && separator>0) parts = {label.text.left(separator),label.text.mid(separator+3)};
    QList<Row> rows;
    double width = 0;
    int size = label.fontSize;
    for (int attempt=0; attempt<2; ++attempt) {
        rows.clear();
        width = 0;
        for (int i=0; i<parts.size(); ++i) {
            const int pixels = i ? std::max(6,int(std::nearbyint(size*.82))) : size;
            const double offset = parts.size()==1 ? size*.15 : i ? size*.98 : -size*.22;
            rows << shape(parts[i],c,type,pixels,offset);
            width = std::max(width, rows.back().width);
        }
        if (width<=0) return false;
        const int fitted = int(std::floor(curves.front().total*.92/(width/size)));
        if (attempt==1 || fitted>=size) break;
        if (fitted<8 || fitted<.65*label.fontSize) return false;
        size=fitted;
    }
    for (const auto &curve : curves) {
        if (curve.total < width) continue;
        auto source = curve.regular(std::max(1.,size*.12));
        if (source.points.size()<2) continue;
        for (double smoothing : {.4,.65}) {
            auto axis = source.smooth(std::max(1.,size*smoothing*(source.points.size()-1)/source.total));
            if (axis.points.size()!=source.points.size() || width>axis.total*.95) continue;
            double best=infinity;
            for (double fraction : {.5,.4,.6,.3,.7}) {
                const double center = std::clamp(axis.total*fraction, width/2+axis.total*.025, axis.total*.975-width/2);
                double deviation = 0;
                for (int i=0; i<axis.points.size(); ++i)
                    if (std::abs(axis.stations[i]-center)<=width/2)
                        deviation = std::max(deviation,length(axis.points[i]-source.points[i]));
                if (deviation>std::max(2.,size*.85)) continue;
                QList<TextRun> runs;
                double turns=0;
                if (!std::all_of(rows.cbegin(),rows.cend(),[&](const Row &row){return follow(row,axis,center,runs,turns);})) continue;
                auto limits = std::minmax_element(runs.cbegin(),runs.cend(),[](const TextRun &a,const TextRun &b){return a.angle<b.angle;});
                if (limits.second->angle-limits.first->angle>55) continue;
                const double score=rounded(std::abs(fraction-.5)*2+deviation/size*.1+turns/rows.size()*.01,1e6);
                if (score>=best) continue;
                best=score;
                QRectF bounds;
                for (const auto &run : runs) bounds |= envelope(run);
                for (auto &run : runs) run.baseline -= bounds.topLeft();
                label.fontSize = size;
                c.preferred = bounds.topLeft();
                c.curved.runs = std::move(runs);
            }
            if (c.preferred) return true;
        }
    }
    return false;
}

void nominalGlyphs(Lettering &out, const QString &text, const Caption &c, TypeStyle type) {
    const int size=c.font.pixelSize();
    const double width=captionSpan(text,type)*size;
    if (width<=0) return;
    const double rise=width*type.rise;
    double cursor=0;
    auto row=shape(text,c,type,size);
    for (auto &run : row.runs) {
        double advance=0;
        for (char32_t ch : run.text.toUcs4()) advance+=nominalAdvance(ch)*size;
        const double x=cursor+advance/2;
        const double ratio=2*x/width-1;
        const double angle=mn::stable::atan2(4*rise/width*ratio,1.);
        run.baseline=snap(QPointF(x,size-rise*(1-ratio*ratio))-
                          QPointF(mn::stable::cos(angle),mn::stable::sin(angle))*(advance/2));
        run.angle=rounded(angle/degree,65536);
        run.advance=advance;
        cursor+=advance+size*type.spacing;
    }
    out.runs=std::move(row.runs);
}

// An installed custom font is a paint choice, not a change in the available
// space. Fit overhanging strokes into the canonical cell. Never let font
// substitution choose the next character's origin or any collision box.
QPainterPath requestedPath(const Caption &c,const TextRun &run,const Measurement &metrics) {
    QFont font=c.font;
    font.setPixelSize(run.size);
    font.setItalic(false); // The same geometric slant is applied in Qt and SVG.
    QPainterPath glyph;
    glyph.addText(0,0,font,run.text);
    const auto box=glyph.boundingRect();
    if (box.isEmpty() || metrics.box.isEmpty()) return glyph;
    const auto &cell=metrics.box;
    // A narrow letter in a monospaced face can be much wider than its
    // proportional counterpart. Keep its cap height when fitting the width.
    const double sx=std::min(1.,cell.width()/box.width());
    const double sy=std::min(1.,cell.height()/box.height());
    auto offset=[](double start,double end,double lo,double hi,double scale) {
        const auto minimum=start-lo*scale;
        return std::clamp(0.,minimum,std::max(minimum,end-hi*scale));
    };
    const double x=offset(cell.left(),cell.right(),box.left(),box.right(),sx);
    const double y=offset(cell.top(),cell.bottom(),box.top(),box.bottom(),sy);
    return QTransform(sx,0,0,sy,x,y).map(glyph);
}

QTransform inkTransform(const TextRun &run,const Caption &c) {
    auto transform=glyphTransform(run);
    if (c.font.italic()) transform.shear(-.2,0);
    return transform;
}

// Collision placement needs only the design bounds. Keep the more expensive
// outline transforms and system-font fallback for captions that survive it.
QRectF letteringBounds(const Lettering &out,const Caption &c,double padding) {
    QRectF ink;
    for (const auto &run : out.runs) {
        const auto box=labelInkBounds(run.text,run.size,c.serif,c.font.bold());
        if (!box.isEmpty()) ink |= inkTransform(run,c).mapRect(box);
    }
    return snap(ink.adjusted(-padding,-padding,padding,padding));
}

void glyphPaths(Lettering &out,const Caption &c,CaptionFont &font) {
    const bool custom=!c.requested.isEmpty() && c.font.family()==c.requested;
    out.ink.setFillRule(Qt::WindingFill);
    for (const auto &run : std::as_const(out.runs)) {
        QPainterPath glyph;
        const bool system=custom || run.text.isRightToLeft();
        const auto metrics=measureText(run.text,run.size,c.serif,c.font.bold(),system ? nullptr : &glyph);
        if (metrics.box.isEmpty()) continue;
        if (custom && run.text.size()==1) {
            // Cache only single-character, unrotated outlines. Ligatures,
            // combining marks and complex script keep full shaping context.
            const quint64 key=(quint64(run.size)<<16)|run.text.front().unicode();
            const auto it=font.customPaths.constFind(key);
            if (it!=font.customPaths.cend()) glyph=*it;
            else {
                glyph=requestedPath(c,run,metrics);
                if (font.customPaths.size()<1024) font.customPaths.insert(key,glyph);
            }
        } else if (system) glyph=requestedPath(c,run,metrics);
        out.ink.addPath(inkTransform(run,c).map(glyph));
    }
}

std::shared_ptr<Caption> buildCaption(const Settings &s, const Candidate &item,
                                      const QJsonObject &paths, const CaptionFont &font, Label &label) {
    const auto &f = *item.feature;
    auto type = styleFor(s.art,f);
    auto caption = std::make_shared<Caption>();
    auto &c = *caption;
    const bool edited = item.edit["text"].isString();
    label.text = edited ? item.edit["text"].toString() : f.display(s.language);
    if (!edited && type.capitals) label.text = label.text.toUpper();
    label.fontSize = sizeFor(s,item,label.text,type);
    c.region = type.region;
    c.requested=font.requested;
    c.serif=font.serif;
    c.font=font.face;
    c.font.setItalic(type.italic);
    static const QSet<QString> kinds={"Rima","Mons","Dorsum","Vallis","Rupes","Catena"};
    if (s.style["follow_feature_paths"].toBool() && paths.contains(f.id) &&
        kinds.contains(f.kind.section(',',0,0))) {
        const auto lines = paths[f.id].toObject()["paths"].toArray();
        bool bilingual = !edited && !f.chinese.isEmpty() && s.language.startsWith("双语");
        label.pathLabel = landform(c,s,label,type,lines,bilingual);
    }
    const int size = label.fontSize;
    appearance(c,s,f,size);
    c.font.setPixelSize(size);
    if (!label.pathLabel && type.rise>0 && label.text.toUcs4().size()>1)
        nominalGlyphs(c.curved,label.text,c,type);
    c.curved.positioned=true;

    if (!c.curved.runs.isEmpty() && s.art!="relief_atlas") {
        // The flat fallback of an arc reserves the straightened, explicitly
        // positioned letters, not the width of an independently shaped line.
        type.rise=0;
        nominalGlyphs(c.flat,label.text,c,type);
        c.flat.positioned=true;
    } else {
        c.flat.runs=shape(label.text,c,type,size).runs;
        for (auto &run : c.flat.runs) run.baseline={snap(run.baseline.x()),double(size)};
    }
    const double pad=std::max({5.,size*.04,c.haloWidth/2+1});
    c.flat.box=letteringBounds(c.flat,c,pad);
    if (!c.curved.runs.isEmpty()) c.curved.box=letteringBounds(c.curved,c,pad);
    c.reserve = c.flat.box.united(c.curved.box);
    return caption;
}
