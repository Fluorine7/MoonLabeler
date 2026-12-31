// SPDX-License-Identifier: GPL-3.0-or-later
// Read design metrics and outlines from the four bundled static TrueType faces.
// CoreText and DirectWrite may hint or substitute fonts differently. Neither
// the selected system font nor its rendered outline participates in layout.
namespace {

class FontTable {
    QByteArrayView bytes;
public:
    FontTable(QByteArrayView data = {}) : bytes(data) {}
    FontTable range(qsizetype offset, qsizetype count) const {
        if (offset<0 || count<0 || offset>bytes.size()-count)
            fail(ui("内置字体数据不完整。","Incomplete bundled font data."));
        return bytes.sliced(offset,count);
    }
    template<class T> T read(qsizetype offset) const {
        return qFromBigEndian<T>(range(offset,sizeof(T)).bytes.data());
    }
    int u16(qsizetype offset) const { return read<quint16>(offset); }
    qsizetype u32(qsizetype offset) const { return read<quint32>(offset); }
    FontTable table(const char (&name)[5]) const {
        const int count=u16(4);
        for (int i=0;i<count;++i) {
            const int at=12+i*16;
            if (range(at,4).bytes==QByteArrayView(name,4)) return range(u32(at+8),u32(at+12));
        }
        fail(ui("内置字体缺少必要的表。","Missing table in bundled font."));
    }
};

struct Glyph {
    int index;
    double advance;
    QRectF box;
};

class LabelFace {
    FontTable cmap, metrics, locations, outlines;
    int em, horizontalCount, segments;
    bool longOffsets;
    QRawFont raw;
    QHash<quint32,Glyph> design;
    QHash<int,QPainterPath> paths;

    // The packaged subsets include a Unicode BMP format 4 cmap. An edited
    // character outside the subset reserves a fixed cell on every platform.
    int index(char32_t ch) const {
        if (ch>=0xffff) return 0;
        int lo=0, hi=segments;
        while (lo<hi) {
            int mid=lo+(hi-lo)/2;
            if (cmap.u16(14+mid*2)<int(ch)) lo=mid+1;
            else hi=mid;
        }
        if (lo==segments) return 0;
        const int base=16+segments*2+lo*2;
        const int first=cmap.u16(base);
        if (int(ch)<first) return 0;
        const int delta=cmap.u16(base+segments*2);
        const int offset=base+segments*4, distance=cmap.u16(offset);
        if (!distance) return (int(ch)+delta)&0xffff;
        const int glyph=cmap.u16(offset+distance+(int(ch)-first)*2);
        return glyph ? (glyph+delta)&0xffff : 0;
    }
    qsizetype location(int id) const {
        return longOffsets ? locations.u32(id*4) : locations.u16(id*2)*2;
    }

    #include "SceneOutlines.inl"

public:
    explicit LabelFace(const QByteArray &data) {
        const FontTable font(data);
        const auto head=font.table("head");
        em=head.u16(18);
        longOffsets=head.u16(50)!=0;
        horizontalCount=font.table("hhea").u16(34);
        metrics=font.table("hmtx");
        locations=font.table("loca");
        outlines=font.table("glyf");
        const auto maps=font.table("cmap");
        const int count=maps.u16(2);
        segments=0;
        for (int i=0;i<count;++i) {
            const int record=4+i*8;
            const int platform=maps.u16(record), encoding=maps.u16(record+2);
            if (platform!=0 && !(platform==3 && encoding==1)) continue;
            const auto offset=maps.u32(record+4);
            if (maps.u16(offset)!=4) continue;
            cmap=maps.range(offset,maps.u16(offset+2));
            segments=cmap.u16(6)/2;
            break;
        }
        if (!segments || !horizontalCount || !em)
            fail(ui("无法读取内置字体的度量。","Cannot read bundled font metrics."));
        raw.loadFromData(data,em,QFont::PreferNoHinting);
        if (!raw.isValid()) fail(ui("无法读取内置字体的轮廓。","Cannot read bundled font outlines."));
    }
    Glyph glyph(char32_t ch,int pixels) {
        // Cache font units, not size-specific doubles. Both the placement
        // and drawing passes use the same original scale multiplication.
        auto it=design.constFind(ch);
        if (it==design.cend()) {
            const int id=index(ch);
            if (!id) {
                if (QChar::combiningClass(ch) || QChar::category(ch)==QChar::Other_Format)
                    return {0,0,{}};
                return {0,double(pixels),{0,-pixels*.9,double(pixels),pixels*1.1}};
            }
            Glyph units{id,double(metrics.u16(4*std::min(id,horizontalCount-1))),{}};
            const auto offset=location(id), end=location(id+1);
            if (end!=offset) {
                const auto glyph=outlines.range(offset,end-offset);
                const auto left=glyph.read<qint16>(2), bottom=glyph.read<qint16>(4);
                const auto right=glyph.read<qint16>(6), top=glyph.read<qint16>(8);
                units.box=QRectF(left,-top,right-left,top-bottom);
            }
            it=design.insert(ch,units);
        }
        const double scale=double(pixels)/em;
        const auto &box=it->box;
        return {it->index,it->advance*scale,
                {box.x()*scale,box.y()*scale,box.width()*scale,box.height()*scale}};
    }
    void append(QPainterPath &path, int index, double x, int pixels) {
        auto it=paths.constFind(index);
        if (it==paths.cend()) {
            if (paths.size()>=2048) paths.clear();
            it=paths.insert(index,outline(index));
        }
        const double scale=double(pixels)/em;
        path.addPath(QTransform(scale,0,0,scale,x,0).map(*it));
    }
};

LabelFace &labelFace(bool serif,bool bold) {
    // Raw fonts belong to the thread that created them. The same immutable
    // font data can back the UI, asynchronous layout and export instances.
    thread_local std::array<std::unique_ptr<LabelFace>,4> faces;
    auto &face=faces[2*int(serif)+int(bold)];
    if (!face) face=std::make_unique<LabelFace>(labelFontData(serif,bold));
    return *face;
}

struct Measurement {
    double advance=0;
    QRectF box;
};

Measurement measureText(const QString &text,int pixels,bool serif,bool bold,
                        QPainterPath *path=nullptr) {
    auto &face=labelFace(serif,bold);
    Measurement result;
    auto append=[&](char32_t ch) {
        const auto glyph=face.glyph(ch,pixels);
        if (!glyph.box.isEmpty()) {
            result.box |= glyph.box.translated(result.advance,0);
            if (path) {
                if (glyph.index) face.append(*path,glyph.index,result.advance,pixels);
                else path->addText(result.advance,0,makeLabelFont(pixels,serif,bold),QString::fromUcs4(&ch,1));
            }
        }
        result.advance+=glyph.advance;
    };
    // Most caption calls contain one Latin or unified Han character that
    // is already NFC. Keep the full normalization for all other clusters.
    if (text.size()==1 && (text[0].unicode()<=0xff ||
        (text[0].unicode()>=0x4e00 && text[0].unicode()<=0x9fff))) {
        append(text[0].unicode());
    } else {
        for (const char32_t ch : text.normalized(QString::NormalizationForm_C).toUcs4()) append(ch);
    }
    return result;
}
} // namespace

qreal labelAdvance(const QString &text,int pixels,bool serif,bool bold) {
    return measureText(text,pixels,serif,bold).advance;
}
QRectF labelInkBounds(const QString &text,int pixels,bool serif,bool bold) {
    return measureText(text,pixels,serif,bold).box;
}
QPainterPath labelPath(const QString &text,int pixels,bool serif,bool bold) {
    QPainterPath result;
    result.setFillRule(Qt::WindingFill);
    measureText(text,pixels,serif,bold,&result);
    return result;
}
