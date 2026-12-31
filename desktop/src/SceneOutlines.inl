// SPDX-License-Identifier: GPL-3.0-or-later
// Private LabelFace methods. Keep coordinates in design units until append().
QPainterPath outline(int id) const {
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    try {
        if (traceGlyph(path,id)) return path;
    } catch (const std::runtime_error &) { /* FontTable rejected a truncated record. */ }
    return raw.pathForGlyph(id);
}

bool traceGlyph(QPainterPath &path,int id,const QTransform *part=nullptr) const {
    if (id<0 || id>65535) return false;
    const auto start=location(id), length=location(id+1)-start;
    if (!length) return true;
    const auto g=outlines.range(start,length);
    const int contours=g.read<qint16>(0);
    if (!contours) return true;
    qsizetype pos=10;
    if (contours==-1) {
        // The bundled accents use signed word offsets and optional independent
        // F2Dot14 scales. Apply the unscaled translation after scaling.
        if (part) return false;
        for (int i=0;i<8;++i) {
            const int flags=g.u16(pos), child=g.u16(pos+2);
            if ((flags&3)!=3 || (flags&~0x1263)) return false;
            const int x=g.read<qint16>(pos+4), y=g.read<qint16>(pos+6);
            pos+=8;
            double sx=1,sy=1;
            if (flags&0x40) {
                if (!(flags&0x1000)) return false;
                sx=g.read<qint16>(pos)/16384.;
                sy=g.read<qint16>(pos+2)/16384.;
                pos+=4;
            }
            const QTransform transform(sx,0,0,sy,x,-y);
            if (!traceGlyph(path,child,&transform)) return false;
            if (!(flags&0x20)) return true;
        }
        return false;
    }

    // The largest bundled simple glyph has 410 points in 33 contours.
    constexpr int limit=512;
    if (contours<0 || contours>limit) return false;
    pos+=2*contours;
    const int count=g.u16(pos-2)+1;
    if (count<contours || count>limit) return false;
    pos+=2+g.u16(pos); // Skip hint instructions.
    const auto byte=[&]{return g.read<quint8>(pos++);};
    std::array<quint8,limit> flags;
    std::array<QPointF,limit> points;
    for (int i=0;i<count;) {
        const auto f=byte();
        const int run=(f&8) ? 1+byte() : 1;
        if ((f&0x80) || run>count-i) return false;
        std::fill_n(flags.begin()+i,run,f);
        i+=run;
    }
    for (int axis=0;axis<2;++axis) {
        int value=0;
        for (int i=0;i<count;++i) {
            const bool positiveOrSame=flags[i]&(0x10<<axis);
            if (flags[i]&(2<<axis)) value+=(positiveOrSame ? 1 : -1)*byte();
            else if (!positiveOrSame) { value+=g.read<qint16>(pos); pos+=2; }
            if (value<-32768 || value>32767) return false;
            if (!axis) points[i].setX(value);
            else {
                points[i].setY(-value);
                if (part) points[i]=part->map(points[i]);
            }
        }
    }
    int first=0;
    for (int c=0;c<contours;++c) {
        int i=first, last=g.u16(10+2*c);
        if (last<i || last>=count) return false;
        first=last+1;
        // An on-curve point is implicit between adjacent off-curve points,
        // including the pair that straddles the end of a contour.
        QPointF origin;
        if (flags[i]&1) origin=points[i++];
        else if (flags[last]&1) origin=points[last--];
        else origin=(points[i]+points[last])*.5;
        path.moveTo(origin);
        while (i<=last) {
            if (flags[i]&1) path.lineTo(points[i++]);
            else {
                const auto control=points[i++];
                if (i>last) path.quadTo(control,origin);
                else if (flags[i]&1) path.quadTo(control,points[i++]);
                else path.quadTo(control,(control+points[i])*.5);
            }
        }
        path.closeSubpath();
    }
    return true;
}
