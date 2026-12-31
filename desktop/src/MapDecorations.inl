// SPDX-License-Identifier: GPL-3.0-or-later
// The preview, PNG and SVG share all path coordinates and card layout.
QString number(double n) { return QString::number(n,'f',3); }

void svgImage(QXmlStreamWriter &w, const QString &id, const QImage &image, QRectF rect)
{
    if (image.isNull()) return;
    w.writeEmptyElement("image");
    w.writeAttribute("id",id);
    w.writeAttribute("x",number(rect.x())); w.writeAttribute("y",number(rect.y()));
    w.writeAttribute("width",number(rect.width())); w.writeAttribute("height",number(rect.height()));
    w.writeAttribute("preserveAspectRatio","none");
    writePngHref(w,image);
}

struct MapFont {
    int pixels;
    bool serif, bold = false;

    double advance(const QString &text) const { return labelAdvance(text,pixels,serif,bold); }
};

void svgCaption(QXmlStreamWriter &w, QPointF pos, MapFont font,
                const QString &color, const QString &text, bool halo = false, const QString &id = {}, const QString &anchor = {})
{
    if (halo) {
        // SVG 1.1 readers can ignore paint-order. Use one editable text
        // object twice, first its outline, then the unobscured face.
        w.writeStartElement("g");
        w.writeAttribute("stroke","#10151d");
        w.writeAttribute("stroke-width",number(std::max(1.,font.pixels*.12)));
        w.writeAttribute("stroke-linejoin","round");
        w.writeAttribute("fill-opacity","0");
    }
    w.writeStartElement("text");
    if (!id.isEmpty()) w.writeAttribute("id",id);
    if (!anchor.isEmpty()) w.writeAttribute("text-anchor",anchor);
    if (font.bold) w.writeAttribute("font-weight","700");
    w.writeAttribute("x",number(pos.x()));
    w.writeAttribute("y",number(pos.y()));
    w.writeAttribute("font-family",labelFamily(font.serif));
    w.writeAttribute("font-size",QString::number(font.pixels));
    w.writeAttribute("textLength",number(font.advance(text)));
    w.writeAttribute("lengthAdjust","spacingAndGlyphs");
    w.writeAttribute("font-kerning","none");
    w.writeAttribute("fill",color);
    w.writeCharacters(text);
    w.writeEndElement();
    if (halo) {
        w.writeEndElement();
        w.writeEmptyElement("use");
        w.writeAttribute("xlink:href","#"+id);
        w.writeAttribute("stroke","none");
    }
}

QString polyline(const QPainterPath &path)
{
    QString data;
    data.reserve(path.elementCount()*21);
    for (int i=0; i<path.elementCount(); ++i) {
        const auto e = path.elementAt(i);
        data += e.isMoveTo() ? 'M' : 'L';
        data += number(e.x)+','+number(e.y);
    }
    return data;
}

void svgLines(QXmlStreamWriter &w, const QList<Line> &lines, Kind kind, QSize frame, const QString &art)
{
    for (int index=0; index<lines.size(); ++index) {
        const auto &line = lines[index];
        const auto pens = linePens(kind,line.major,frame,art);
        const auto path = polyline(line.path);
        if (kind == Kind::Contour) {
            w.writeStartElement("g");
            w.writeAttribute("data-height-km",QString::number(line.level));
            w.writeAttribute("data-index",line.major?"true":"false");
        }
        for (const QPen &pen : pens) {
            w.writeEmptyElement("path");
            w.writeAttribute("d",path);
            w.writeAttribute("fill","none");
            w.writeAttribute("stroke",pen.color().name());
            w.writeAttribute("stroke-width",number(pen.widthF()));
            w.writeAttribute("stroke-opacity",number(pen.color().alphaF()));
            w.writeAttribute("stroke-linejoin","round");
            w.writeAttribute("stroke-linecap","round");
            const auto dash = pen.dashPattern();
            if (dash.size()==2)
                w.writeAttribute("stroke-dasharray",number(dash[0]*pen.widthF())+" "+number(dash[1]*pen.widthF()));
        }
        if (kind == Kind::Contour) w.writeEndElement();
        if (line.visible)
            svgCaption(w,line.baseline,{gridFont(frame),true},pens.constLast().color().name(),line.caption,true,
                       "grid-text-"+QString::number(index));
    }
}

// Card coordinates, paths and text are shared between Qt and SVG. Only the
// albedo disk and the colour ramp are bitmaps, so the rest remains editable.
struct CardPainter {
    QPainter *qt;
    QXmlStreamWriter *svg;

    void shape(const QPainterPath &path, const QColor &fill, const QColor &ink, double width,
               const QString &name = {}, bool round = false)
    {
        if (qt) {
            if (fill.isValid()) qt->fillPath(path,fill);
            if (ink.isValid()) qt->strokePath(path,QPen(ink,width,Qt::SolidLine,
                                                        round ? Qt::RoundCap : Qt::FlatCap,Qt::RoundJoin));
            return;
        }
        if (!name.isEmpty()) svg->writeAttribute("class",name);
        svg->writeAttribute("fill",fill.isValid()?fill.name():"none");
        if (fill.isValid() && fill.alpha()!=255) svg->writeAttribute("fill-opacity",number(fill.alphaF()));
        if (ink.isValid()) {
            svg->writeAttribute("stroke",ink.name());
            svg->writeAttribute("stroke-width",number(width));
            if (ink.alpha()!=255) svg->writeAttribute("stroke-opacity",number(ink.alphaF()));
            if (round) svg->writeAttribute("stroke-linecap","round");
            svg->writeAttribute("stroke-linejoin","round");
        }
    }

    void panel(QRectF rect, double radius, QColor fill, QColor ink = {}, double width = 0, const QString &name = {})
    {
        QPainterPath path;
        if (qt) path.addRoundedRect(rect,radius,radius);
        else {
            svg->writeEmptyElement("rect");
            svg->writeAttribute("x",number(rect.x())); svg->writeAttribute("y",number(rect.y()));
            svg->writeAttribute("width",number(rect.width())); svg->writeAttribute("height",number(rect.height()));
            svg->writeAttribute("rx",number(radius));
        }
        shape(path,fill,ink,width,name);
    }

    void circle(QPointF center, double r, QColor fill, QColor ink, double width)
    {
        QPainterPath path;
        if (qt) path.addEllipse(center,r,r);
        else {
            svg->writeEmptyElement("circle");
            svg->writeAttribute("cx",number(center.x())); svg->writeAttribute("cy",number(center.y()));
            svg->writeAttribute("r",number(r));
        }
        shape(path,fill,ink,width);
    }

    void stroke(const QPainterPath &path, QColor ink, double width, bool round = false,
                QColor fill = {}, const QString &name = {})
    {
        if (svg) {
            svg->writeEmptyElement("path");
            svg->writeAttribute("d",polyline(path));
        }
        shape(path,fill,ink,width,name,round);
    }

    void line(QPointF a, QPointF b, QColor ink, double width)
    {
        QPainterPath path(a);
        path.lineTo(b);
        stroke(path,ink,width);
    }

    void text(QPointF pos, MapFont font, QColor ink, const QString &caption, const QString &anchor = {})
    {
        if (qt) {
            if (!anchor.isEmpty())
                pos.rx()-=font.advance(caption)*(anchor=="middle"?.5:1.);
            qt->fillPath(labelPath(caption,font.pixels,font.serif,font.bold).translated(pos),ink);
        } else svgCaption(*svg,pos,font,ink.name(),caption,false,{},anchor);
    }

    void image(const QString &id, const QImage &bitmap, QRectF rect)
    {
        if (qt) qt->drawImage(rect,bitmap);
        else svgImage(*svg,id,bitmap,rect);
    }
};

QColor alpha(QColor ink, double amount)
{
    ink.setAlphaF(amount);
    return ink;
}

#include "MapOverview.inl"

struct Card {
    QRectF rect;
    QString art, language;
    QImage image;
    std::shared_ptr<const Globe> globe;
    double interval = 0;

    void move(QPointF p,QSize frame)
    {
        rect.moveTopLeft({std::clamp(p.x(),0.,frame.width()-rect.width()),
                          std::clamp(p.y(),0.,frame.height()-rect.height())});
    }

    struct Theme {
        const char *background, *ink, *border, *sample;
        bool serif;
    };

    Theme legendTheme() const
    {
        static const QHash<QString,Theme> themes = {
            {"topographic",{"#372f1b","#f0ece1","#968454","#c5bb82",false}},
            {"cyanotype",{"#0b2943","#e3f2ee","#5b8ba1","#c0e2e7",false}},
            {"copperplate",{"#ead9b6","#412a21","#9a7857","#7d4e2c",true}},
            {"inkwash",{"#e8e5d3","#303b3c","#81877d","#a84335",true}},
            {"redalert",{"#1e2d23","#f4eccb","#89946a","#d8c681",false}}
        };
        return themes.value(art,{"#10151d","#f0ece1","","#c5bb82",true});
    }

    unsigned usedFonts() const
    {
        if (rect.isEmpty()) return 0;
        if (!globe) return labelFontMask(legendTheme().serif,false);
        const bool serif = overviewTheme(art).serif;
        return labelFontMask(serif,false) | labelFontMask(serif,true);
    }

    void draw(CardPainter target) const
    {
        if (globe) { drawGlobe(target,*globe,image,art,language); return; }
        const auto t = legendTheme();
        const double w = rect.width(), u = rect.height()/6, x = rect.x(), y = rect.y();
        const MapFont font{std::max(1,int(std::nearbyint(u))),t.serif};
        const QColor ink(t.ink);
        target.panel(rect,u*.4,alpha(QColor(t.background),art=="topographic"?225./255:235./255),
                     QColor(t.border),std::max(.5,u*.045));
        target.text({x+u,y+1.5*u},font,ink,interval ? QString("LOLA · km · Δh = %1 km").arg(interval)
                                               : QString("LOLA · km (R = 1737.4 km)"));
        if (!image.isNull()) {
            target.image("elevation-ramp",image,{x+u,y+2.2*u,w-2*u,u});
            target.text({x+u,y+4.8*u},font,ink,"≤ −9");
            target.text({x+w/2,y+4.8*u},font,ink,"0","middle");
            target.text({x+w-u,y+4.8*u},font,ink,"≥ +9","end");
        } else {
            target.line({x+u,y+2.7*u},{x+w-u,y+2.7*u},QColor(t.sample),std::max(1.,u*.12));
            target.text({x+u,y+4.8*u},font,ink,QString("Index: %1 km · R = 1737.4 km").arg(5*interval));
        }
    }

    void paint(QPainter &p) const
    {
        if (rect.isEmpty()) return;
        p.save();
        p.setRenderHints(QPainter::Antialiasing|QPainter::SmoothPixmapTransform|QPainter::TextAntialiasing);
        if (globe) {
            p.translate(rect.topLeft());
            p.scale(rect.width()/320,rect.width()/320);
        }
        draw({&p,nullptr});
        p.restore();
    }

    void svg(QXmlStreamWriter &w, const QString &id) const
    {
        if (rect.isEmpty()) return;
        w.writeStartElement("g");
        w.writeAttribute("id",id);
        if (globe) w.writeAttribute("transform",QString("translate(%1 %2) scale(%3)")
                        .arg(number(rect.x()),number(rect.y())).arg(rect.width()/320,0,'g',12));
        draw({nullptr,&w});
        w.writeEndElement();
    }
};

Card makeLegend(QSize frame, const QString &art, const QString &key,
                bool elevation, bool contour, double interval)
{
    Card card;
    const double unit = std::min(frame.width(),frame.height())/100.;
    card.rect = {2*unit,frame.height()-8*unit,30*unit,6*unit};
    card.art = art;
    if (contour) card.interval = interval;
    if (elevation) {
        card.image = QImage(256,1,QImage::Format_RGB32);
        const auto palette = colors(key);
        for (int i=0; i<256; ++i) card.image.setPixel(i,0,pigment(palette,18.*i/255-9));
    }
    return card;
}

Card makeOverview(QSize frame, const std::shared_ptr<const Globe> &globe, const QString &art)
{
    Card card;
    const int side = std::min(frame.width(),frame.height());
    const double width = side*.25;
    card.rect = {side*.02,side*.02,width,width*366/320};
    card.art = art;
    card.globe = globe;
    card.image = globe->tint(overviewTheme(art));
    return card;
}
