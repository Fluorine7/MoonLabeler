// SPDX-License-Identifier: GPL-3.0-or-later
// Included by MapDecorations.inl. Geometry and albedo are independent of style.
struct OverviewTheme {
    const char *border, *grid, *ink, *muted, *accent;
    std::array<QRgb,3> moon;
    bool serif;
};

OverviewTheme overviewTheme(const QString &art)
{
    static const QHash<QString,OverviewTheme> themes = {
        {"manuscript",{"#9e814c","#d4bd83","#f4e0a8","#b7a57e","#f2bd61",{0x0c1722,0x607580,0xebd3a1},true}},
        {"topographic",{"#85805a","#e1d29d","#f3dfa0","#b4b38d","#8bd9d0",{0x101710,0x7a8053,0xddc38e},false}},
        {"cyanotype",{"#4b8daf","#bee5ed","#e3f2ee","#91bdcc","#eed29c",{0x071629,0x346b95,0xd7eeea},false}},
        {"copperplate",{"#bc8969","#d9c7a3","#f2dfbf","#bea98c","#f1ac78",{0x101f20,0x53817c,0xe8c59c},true}},
        {"inkwash",{"#81918b","#c3d0c9","#eee6d5","#a6b3aa","#e5866c",{0x142225,0x7e9292,0xeee5ce},true}},
        {"redalert",{"#87935d","#d4d8a2","#f4eccb","#abb58a","#f2bd68",{0x0c1a12,0x65804c,0xdbc18c},false}}
    };
    return themes.value(art,{"#3b4750","#bac6d3","#d7dfdd","#80928f","#efb85f",{},false});
}

struct Globe {
    static constexpr int size = 384;
    static constexpr double scale = 300./size, center = (size-1)*.5, rim = .47*size;
    QImage disk;
    QPainterPath grid;
    QList<QPainterPath> footprint;
    std::optional<QPointF> north, south;
    QPointF bearing;
    QString latitude = "—", longitude = "—";

    Globe(QSize frame, const Camera &camera)
    {
        Camera view;
        view.g = camera.g;
        view.m = {rim,0,center,0,rim,center};
        static const QImage texture = desaturate(readPhoto(resource("moon_albedo_2k.jpg")));
        const cv::Mat albedo(texture.height(),texture.width(),CV_8U,
                             const_cast<uchar *>(texture.constBits()),texture.bytesPerLine());
        cv::Mat1b inFrame(size,size,uchar(0));
        cv::Mat2f uv(size,size,cv::Vec2f(0,0));
        cv::Mat1d light(size,size,0.);
        const QRectF photo({},frame);
        for (int y=0; y<size; ++y) for (int x=0; x<size; ++x) {
            const auto v = view.inverse({double(x),double(y)});
            if (!v) continue;
            const double lon = mn::stable::atan2(v->y,v->x)/degree;
            const double lat = mn::stable::asin(std::clamp(v->z,-1.,1.))/degree;
            uv(y,x) = cv::Vec2f(float((lon+180.)/360*albedo.cols-.5),float((90.-lat)/180*albedo.rows-.5));
            const double incidence = std::max(0.,v->dot(camera.axis(9)));
            const double emission = std::max(0.,v->dot(camera.axis(0)));
            light(y,x) = .045+.955*std::sqrt(std::min(1.,2*incidence/(incidence+emission+1e-8)));
            const auto p = camera.project(*v);
            if (p && photo.contains(*p)) inFrame(y,x) = 255;
        }
        cv::Mat1b sampled;
        cv::remap(albedo,sampled,uv,cv::Mat(),cv::INTER_LINEAR,cv::BORDER_WRAP);
        disk = QImage(size,size,QImage::Format_ARGB32_Premultiplied);
        if (disk.isNull()) throw std::bad_alloc();
        auto *pixel = reinterpret_cast<QRgb *>(disk.bits());
        for (int y=0; y<size; ++y) for (int x=0; x<size; ++x) {
            const int value = int(sampled(y,x)*light(y,x));
            *pixel++ = light(y,x)>0 ? qRgb(value,value,value) : 0;
        }

        std::vector<std::vector<cv::Point>> contours;
        cv::findContours(inFrame,contours,cv::RETR_EXTERNAL,cv::CHAIN_APPROX_SIMPLE);
        for (const auto &contour : contours) {
            if (cv::contourArea(contour)<=1.) continue;
            std::vector<cv::Point> points;
            cv::approxPolyDP(contour,points,1.,true);
            QPolygonF polygon;
            for (const auto &p : points) polygon.append({10+p.x*scale,10+p.y*scale});
            QPainterPath path;
            path.addPolygon(polygon);
            path.closeSubpath();
            footprint.append(path);
        }

        for (bool meridian : {true,false}) {
            const int span = meridian ? 180 : 360;
            for (int deg=meridian?-180:-60; deg<(meridian?180:90); deg+=30) {
                bool joined = false;
                for (int i=0; i<=2*span; ++i) {
                    const double angle = (i-span)*.5;
                    const auto v = meridian ? surface(angle,deg) : surface(deg,angle);
                    const auto point = view.project(v);
                    if (!point) { joined = false; continue; }
                    auto p = QPointF(10,10)+*point*scale;
                    if (joined) grid.lineTo(p);
                    else grid.moveTo(p);
                    joined = true;
                }
            }
        }
        north = view.project({0,0,1});
        south = view.project({0,0,-1});
        bearing = {camera.axis(3).z,-camera.axis(6).z};
        const double length = mn::stable::hypot(bearing.x(),bearing.y());
        bearing = length>1e-12 ? bearing/length : QPointF(0,-1);
        if (footprint.isEmpty()) return;
        Vec total{0,0,0};
        for (int y=0; y<32; ++y) for (int x=0; x<32; ++x) {
            const auto v = camera.inverse({.5+x*(frame.width()-1.)/31,.5+y*(frame.height()-1.)/31});
            if (v) total = total+*v;
        }
        if (total.dot(total)<1e-12) return;
        const Vec mid = total.unit();
        const double a = std::nearbyint(mapCoordinate(100*mn::stable::asin(std::clamp(mid.z,-1.,1.))/degree))/100;
        // A perfectly symmetric polar field has no preferred meridian. Tiny
        // signs left by summation must not switch between E and W.
        const double longitudeDeg = std::abs(mid.y)<1e-12 ? (mid.x < -1e-12 ? 180. : 0.)
                                                          : mn::stable::atan2(mid.y,mid.x)/degree;
        const double b = std::nearbyint(mapCoordinate(100*longitudeDeg))/100;
        latitude = QString::number(std::abs(a),'f',2)+(a>=0?"° N":"° S");
        longitude = QString::number(std::abs(b),'f',2)+(b>=0?"° E":"° W");
    }

    QImage tint(const OverviewTheme &t) const
    {
        if (!t.moon[0]) return disk;
        std::array<QRgb,256> ramp;
        for (int i=0; i<256; ++i) ramp[i] = i<=110 ? mix(t.moon[0],t.moon[1],i/110.)
                                                    : mix(t.moon[1],t.moon[2],(i-110)/145.);
        QImage layer = disk.copy();
        if (layer.isNull()) throw std::bad_alloc();
        auto *pixels = reinterpret_cast<QRgb *>(layer.bits());
        for (int i=0; i<size*size; ++i) if (pixels[i]) pixels[i] = ramp[qRed(pixels[i])];
        return layer;
    }
};

void drawGlobe(CardPainter &p, const Globe &model, const QImage &bitmap,
               const QString &art, const QString &language)
{
    const auto t = overviewTheme(art);
    // The locator is part of the exported artwork. Its language follows the
    // saved labels even when the editor on the other computer uses another UI.
    const bool english = language=="英文", tc = language.contains("繁体");
    const bool original = art=="standard";
    const QColor panel("#080808"), border(t.border), ink(t.ink), muted(t.muted), accent(t.accent);
    p.panel({1,1,318,364},12,alpha(panel,.88),border,1.2,"overview-card");
    if (t.serif) p.panel({6,6,308,354},8,{},alpha(border,.45),.65);
    else if (art=="cyanotype") {
        QPainterPath corners;
        corners.moveTo(18,30); corners.lineTo(18,18); corners.lineTo(30,18);
        corners.moveTo(290,18); corners.lineTo(302,18); corners.lineTo(302,30);
        p.stroke(corners,QColor(t.grid),1.2);
    }
    constexpr double s = Globe::scale, center = 10+Globe::center*s;
    p.image("overview-albedo",bitmap,{10,10,300,300});
    p.stroke(model.grid,alpha(panel,.65),4*s);
    p.stroke(model.grid,alpha(QColor(t.grid),.8),2.1*s);
    p.circle({center,center},Globe::rim*s,{},original ? QColor("#757e73") : muted,1.1*s);
    for (const auto &path : model.footprint) {
        p.stroke(path,original ? QColor("#493b26") : panel,4.5*s,false,
                 original ? QColor{} : alpha(accent,.1),"photo-footprint");
        p.stroke(path,accent,2.5*s);
    }
    for (int sign : {1,-1}) {
        const auto &pole = sign>0 ? model.north : model.south;
        if (p.svg) {
            p.svg->writeStartElement("g");
            p.svg->writeAttribute("id",sign>0 ? "overview-north-pole":"overview-south-pole");
            p.svg->writeAttribute("data-placement",pole?"surface":"direction");
            QString title = english ? (sign>0 ? "North pole" : "South pole")
                                    : tc ? (sign>0 ? "北極" : "南極") : (sign>0 ? "北极" : "南极");
            if (!pole) title += english ? " · Far side, arrow shows direction"
                                       : tc ? " · 背面，箭頭表示方向" : " · 背面，箭头表示方向";
            p.svg->writeTextElement("title",title);
        }
        const auto direction = sign*model.bearing;
        const auto position = pole ? QPointF(10,10)+*pole*s : QPointF(160,160)+138*direction;
        if (pole) p.circle(position,3,ink,panel,1.2);
        else {
            const QPointF offset(-direction.y()*4,direction.x()*4);
            QPainterPath arrow(position-3*direction-offset);
            arrow.lineTo(position+3*direction);
            arrow.lineTo(position-3*direction+offset);
            p.stroke(arrow,panel,4,true);
            p.stroke(arrow,ink,1.7,true);
        }
        const double x = mapCoordinate(std::clamp(position.x()+17,24.,296.));
        const double y = mapCoordinate(std::clamp(position.y(),22.,298.));
        p.panel({x-10,y-10,20,20},4,alpha(panel,.94),border,.65);
        p.text({x,y+5},{15,t.serif,true},ink,sign>0?"N":"S","middle");
        if (p.svg) p.svg->writeEndElement();
    }
    p.line({14,312},{306,312},border,.7);
    if (art=="inkwash") p.panel({22,322,9,9},0,accent);
    else p.line({20,326},{34,326},accent,1.7);
    p.text({42,330},{11,t.serif},ink,english ? "Field of view" : tc ? "取景範圍" : "取景范围");
    p.text({20,351},{8,t.serif},muted,"LAT");
    p.text({47,352},{12,t.serif},ink,model.latitude);
    p.text({172,351},{8,t.serif},muted,"LON");
    p.text({203,352},{12,t.serif},ink,model.longitude);
}
