// SPDX-License-Identifier: GPL-3.0-or-later
// Optional maintainer utility. See README.md beside the generated fonts.
#include "Project.h"
#include <QtCore>
#include <hb-subset.h>

namespace {
using Bytes = QByteArray;
using Tables = QMap<Bytes,Bytes>;
using Cmap = QMap<int,int>;

int word(const Bytes &bytes, int offset) { return qFromBigEndian<quint16>(bytes.constData()+offset); }
void set(Bytes &bytes,int offset,int value) { qToBigEndian<quint16>(value,bytes.data()+offset); }
void words(Bytes &bytes,std::initializer_list<int> values) {
    for (int value : values) {
        const auto offset = bytes.size();
        bytes.resize(offset+2);
        set(bytes,offset,value);
    }
}
void u32(Bytes &bytes,quint32 value) { words(bytes,{int(value >> 16),int(value & 65535)}); }

QSet<char32_t> requiredCharacters() {
    const moon::Catalog catalog;
    QSet<char32_t> chars;
    auto add = [&](const QString &text) {
        for (auto c : text.normalized(QString::NormalizationForm_C).toUcs4()) chars.insert(c);
    };
    for (const auto &f : catalog.features) {
        add(f.name); add(f.name.toUpper()); add(f.name.toLower());
        add(f.chinese); add(moon::traditional(f.chinese));
        add(f.aliases); add(moon::traditional(f.aliases));
    }
    add("取景范围取景範圍 ≤−≥·Δ°—′″×÷◇?ˇ´");
    return chars;
}

QSet<char32_t> uiCharacters() {
    // The search and control-point lists also display names from the catalog.
    auto chars=requiredCharacters();
    for (auto c : QStringLiteral("↑↓→…「」“”。，、：；（）？")) chars.insert(c.unicode());
    moon::setLanguage("zh_TW");
    const QRegularExpression han(QStringLiteral("\\p{Han}+"));
    auto scan=[&](const QString &path) {
        const auto text=QString::fromUtf8(moon::readFile(path));
        auto matches=han.globalMatch(text);
        while (matches.hasNext()) {
            const auto run=matches.next().captured();
            for (auto c : (run+moon::traditional(run)+moon::ui(run)).toUcs4()) chars.insert(c);
        }
    };
    for (auto root : {"desktop/src","swift/Native"}) {
        const QDir directory(root);
        const auto files=directory.entryList({"*.cpp","*.mm","*.h","*.hpp","*.inl"},QDir::Files);
        if (files.isEmpty()) moon::fail("Run --ui-only from the repository root.");
        for (const auto &file : files) scan(directory.filePath(file));
    }
    for (auto name : {"ui_zh_TW.json","ui_en.json"}) scan(moon::resource(name));
    for (auto file : {"ACKNOWLEDGEMENTS.md","desktop/THIRD_PARTY_NOTICES.md","swift/DATA_SOURCES.md"}) scan(file);
    return chars;
}

// A Windows Unicode format 4 character map, shared with platform 0. Use
// delta-only segments, including the mandatory terminal segment.
Bytes characterMap(Cmap glyphs) {
    glyphs.insert(65535,0);
    QList<int> start, end, delta;
    for (auto it=glyphs.cbegin();it!=glyphs.cend();++it) {
        const int first=it.key(), diff=it.value()-first;
        if (end.isEmpty() || first!=end.last()+1 || diff!=delta.last()) {
            start << first;
            delta << diff;
            end << first;
        } else end.last() = first;
    }
    const int count=end.size();
    if (count>8189 || glyphs.lastKey()>65535) moon::fail("The font needs a larger cmap format.");
    int power=1, log=0;
    while (power*2<=count) { power*=2; ++log; }
    Bytes out;
    words(out,{0,2, 0,3,0,20, 3,1,0,20, 4,16+8*count,0,2*count,2*power,log,2*(count-power)});
    for (int n : end) words(out,{n});
    words(out,{0});
    for (int n : start) words(out,{n});
    for (int n : delta) words(out,{n});
    out.append(2*count,'\0');
    return out;
}

Bytes names(const QString &family,bool bold,const QString &license) {
    const QString style=bold ? "Bold" : "Regular";
    const QString ps=QString(family).remove(' ') + "-" + style;
    const auto copyright=license.section('\n',0,0) +
        (family.endsWith("Serif") ? "\n(c) 2017-2024 Adobe (http://www.adobe.com/)." : "");
    QMap<int,QString> ids{{0,copyright}, {1,family}, {2,style}, {3,"1.000;MLBL;"+ps},
                          {4,family+" "+style}, {5,"Version 1.000"}, {6,ps},
                          {10,family=="MoonLabeler UI" ? "MoonLabeler interface subset of Noto Sans SC."
                                                       : "MoonLabeler annotation subset of Noto "+family.section(' ',1)+" SC."},
                          {13,license}, {14,"https://openfontlicense.org/"}, {16,family}, {17,style}};
    Bytes header, strings;
    words(header,{0,int(ids.size()),6+12*int(ids.size())});
    for (auto it=ids.cbegin();it!=ids.cend();++it) {
        words(header,{3,1,0x409,it.key(),2*int(it->size()),int(strings.size())});
        for (QChar c : it.value()) words(strings,{c.unicode()});
    }
    return header+strings;
}

// The SC originals lack eight accented Latin letters in the catalogue.
// Compose them from the base letter and a scaled spacing accent in this
// face. Use the base advance and integer design-unit placement at every size.
void completeLatin(Tables &t,Cmap &map) {
    auto &head=t["head"], &loca=t["loca"], &glyf=t["glyf"], &maxp=t["maxp"];
    auto &metrics=t["hmtx"], &hhea=t["hhea"];
    int count=word(maxp,4);
    const int n=word(hhea,34);
    if (word(head,18)!=1000 || count<n || !n) moon::fail("Unexpected input metrics.");
    const auto original=metrics;
    metrics.truncate(4*n);
    for (int i=n;i<count;++i) words(metrics,{word(original,4*n-4),word(original,4*n+2*(i-n))});
    if (word(head,50)==0) {
        const auto offsets=loca;
        loca.clear();
        for (int i=0;i<=count;++i) u32(loca,2*word(offsets,2*i));
        set(head,50,1);
    }
    auto offset=[&](int index){return qFromBigEndian<quint32>(loca.constData()+index*4);};
    if (offset(count)!=quint32(glyf.size())) moon::fail("Invalid loca offsets.");
    auto bounds=[&](int id) {
        const auto p=glyf.constData()+offset(id)+2;
        auto x=[&](int i){return int(qFromBigEndian<qint16>(p+i*2));};
        return QRectF(x(0),x(1),x(2)-x(0),x(3)-x(1));
    };
    auto combine=[&](int c,int letter,int accent,bool cap) {
        const auto a=map.value(letter),b=map.value(accent);
        if (!a || !b || map.contains(c)) moon::fail("Unexpected input glyphs.");
        const auto base=bounds(a),mark=bounds(b);
        const bool fallback=c==0xfffd, acute=accent==0xb4;
        const double width=fallback ? 223 : acute ? 190 : 303, height=fallback ? 417 : cap ? 158 : 199;
        const int left=qRound(base.center().x()-width/2+(acute ? 44 : 0));
        const int bottom=qRound(fallback ? base.center().y()-height/2 : base.bottom()+(cap ? 47 : 62));
        const double sx=width/mark.width(),sy=height/mark.height();
        const int dx=qRound(left-sx*mark.left()),dy=qRound(bottom-sy*mark.top());
        const auto box=base.united({double(left),double(bottom),width,height});
        words(glyf,{-1,int(box.left()),int(box.top()),int(box.right()),int(box.bottom()),
                    0x223,a,0,0, 0x1043,b,dx,dy,qRound(16384*sx),qRound(16384*sy)});
        u32(loca,glyf.size());
        words(metrics,{word(metrics,4*a),int(box.left())});
        map[c]=count++;
    };
    for (auto c : QStringLiteral("řćŘčšŠČĆ")) {
        const auto parts=c.decomposition();
        combine(c.unicode(),parts.front().unicode(),parts.back().unicode()==0x301 ? 0xb4 : 0x2c7,c.isUpper());
    }
    combine(0xfffd,0x25c7,'?',false);
    set(hhea,34,count);
    set(maxp,4,count);
    for (int i : {10,12}) set(maxp,i,std::max(word(maxp,i),2*word(maxp,i-4)));
    set(maxp,28,std::max(2,word(maxp,28)));
    set(maxp,30,word(maxp,30)+1);
}

void writeFace(const QString &family,bool bold,const QSet<char32_t> &required,
               const QDir &input,const QDir &output) {
    const auto stem="MoonLabeler"+family;
    const auto source=family=="UI" ? QStringLiteral("Sans") : family;
    const auto license=QString::fromUtf8(moon::readFile(output.filePath("MoonLabeler"+source+"-OFL.txt")));
    const auto bytes=moon::readFile(input.filePath(source+".ttf"));
    auto *blob=hb_blob_create(bytes.data(),bytes.size(),HB_MEMORY_MODE_READONLY,nullptr,nullptr);
    auto *face=hb_face_create(blob,0);
    auto *options=hb_subset_input_create_or_fail();
    auto *unicode=hb_subset_input_unicode_set(options);
    for (auto c : required) hb_set_add(unicode,c);
    for (auto range : {std::pair{32,126},{160,0x24f},{0x300,0x36f},{0x391,0x3c9},
                      {0x2000,0x206f},{0x3000,0x303f},{0xff01,0xff5e}})
        hb_set_add_range(unicode,range.first,range.second);
    hb_subset_input_set_flags(options,HB_SUBSET_FLAGS_NO_HINTING|HB_SUBSET_FLAGS_NOTDEF_OUTLINE);
    hb_set_clear(hb_subset_input_set(options,HB_SUBSET_SETS_LAYOUT_FEATURE_TAG));
    if (!hb_subset_input_pin_axis_location(options,face,HB_TAG('w','g','h','t'),bold ? 700 : 400))
        moon::fail("Cannot instantiate the weight axis.");
    auto *subset=hb_subset_or_fail(face,options);
    if (!subset) moon::fail("Subsetting failed.");
    auto *font=hb_font_create(subset);
    Cmap map;
    hb_codepoint_t code=HB_SET_VALUE_INVALID,glyph;
    while (hb_set_next(unicode,&code))
        if (hb_font_get_nominal_glyph(font,code,&glyph)) map[code]=glyph;
    Tables tables;
    for (auto key:{"head","hhea","maxp","OS/2","hmtx","loca","glyf","post"}) {
        auto *table=hb_face_reference_table(subset,hb_tag_from_string(key,4));
        unsigned size;
        auto *data=hb_blob_get_data(table,&size);
        if (!size) moon::fail("Missing table " + QString::fromLatin1(key));
        tables[key]=Bytes(data,size);
        hb_blob_destroy(table);
    }
    hb_font_destroy(font);
    hb_face_destroy(subset);
    hb_subset_input_destroy(options);
    hb_face_destroy(face);
    hb_blob_destroy(blob);
    completeLatin(tables,map);
    for (auto c : required)
        if (!map.contains(c)) moon::fail(QString("Missing glyph U+%1").arg(int(c),4,16,QLatin1Char('0')));
    tables["name"]=names("MoonLabeler "+family,bold,license);
    tables["cmap"]=characterMap(map);
    set(tables["head"],44,bold ? 1 : 0);
    auto &os=tables["OS/2"];
    set(os,4,bold ? 700 : 400);
    set(os,62,(word(os,62)&~0x61) | (bold ? 32 : 64));
    set(os,66,map.lastKey());
    auto *builder=hb_face_builder_create();
    for (auto it=tables.cbegin();it!=tables.cend();++it) {
        auto *table=hb_blob_create(it->data(),it->size(),HB_MEMORY_MODE_READONLY,nullptr,nullptr);
        hb_face_builder_add_table(builder,hb_tag_from_string(it.key(),4),table);
        hb_blob_destroy(table);
    }
    auto *result=hb_face_reference_blob(builder);
    const auto fileName=stem + (bold ? "-Bold.ttf" : "-Regular.ttf");
    QSaveFile out(output.filePath(fileName));
    const auto size=hb_blob_get_length(result);
    if (!size || !out.open(QIODevice::WriteOnly) || out.write(hb_blob_get_data(result,nullptr),size)!=size || !out.commit())
        moon::fail(out.errorString());
    qInfo().noquote()<<fileName<<size<<"bytes,"<<map.size()<<"code points";
    hb_blob_destroy(result);
    hb_face_destroy(builder);
}
} // namespace

int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    try {
        if (argc==4 && app.arguments()[1]=="--ui-only") {
            writeFace("UI",false,uiCharacters(),app.arguments()[2],app.arguments()[3]);
            return 0;
        }
        if (argc!=3) moon::fail("Usage: BuildFonts [--ui-only] input-directory output-directory");
        const auto chars=requiredCharacters();
        qInfo()<<chars.size()<<"required code points";
        for (auto family:{"Sans","Serif"})
            for (bool bold:{false,true}) writeFace(family,bold,chars,app.arguments()[1],app.arguments()[2]);
    } catch (const std::exception &e) {
        qCritical("%s",e.what());
        return 1;
    }
}
