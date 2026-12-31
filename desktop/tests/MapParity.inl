// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Map.h"
#include "LabelFonts.h"
#include <QApplication>
#include <QColorSpace>
#include <QPainter>
#include <QScopeGuard>
#include <QSettings>
#include <QXmlStreamReader>
#include <QtTest/QtTest>

inline void testMapParity(const moon::Project &demo)
{
    using namespace moon;
    Project p = demo;
    p.json["style"] = QJsonObject{};
    p.json["projection_surface"] = "sphere";
    p.json["identification"] = QJsonObject{};
    p.camera.reset();
    p.image = QImage(773,531,QImage::Format_RGBA8888);
    p.image.fill(Qt::white);
    p.sourceImage = QImage(p.image.size(),QImage::Format_RGBA8888);
    for (int y=0; y<p.image.height(); ++y) {
        auto *pixel = p.sourceImage.scanLine(y);
        for (int x=0; x<p.image.width(); ++x) {
            *pixel++ = uchar(x+2*y);
            *pixel++ = uchar(3*x+y);
            *pixel++ = uchar(7*x+5*y);
            *pixel++ = 255;
        }
    }
    Map map;
    map.rebuild(p);
    QCOMPARE(map.usedFonts(),0u);
    // Reference values from the legacy luminance, BOX downsampling and
    // Gaussian lightness pipeline at 512 × 352, before colour conversion.
    QCOMPARE(map.automaticLevel(),30);
    for (const auto &sample : QList<QPair<QPoint,int>>{
            {{230,160},71},{{120,270},127},{{66,71},97},{{131,65},161},{{662,485},141}}) {
        p.setStyle("map_light_threshold",sample.second);
        map.refresh(p);
        QVERIFY(map.lit(sample.first));
        p.setStyle("map_light_threshold",sample.second+1);
        map.refresh(p);
        QVERIFY(!map.lit(sample.first));
    }

    Camera camera;
    camera.g = {1,0,0, 0,1,0, 0,0,1, 0,1,0, 384400};
    camera.m = {210,0,320,0,210,240};
    p.camera = camera;
    p.sourceImage = {};
    p.image = QImage(640,480,QImage::Format_RGBA8888);
    p.image.fill(Qt::white);
    const auto fixture = QDir(QString::fromUtf8(MOON_FIXTURES)).filePath("synthetic-dem.npz");
    const auto cancelled = makeTask();
    mn_task_cancel(cancelled.get());
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,Elevation(fixture,cancelled.get()));
    p.json["terrain"] = QJsonObject{{"dem_path",fixture}};
    p.importedDemPath = fixture;
    p.importedDem = std::make_shared<const Elevation>(fixture);
    p.json["style"] = QJsonObject{{"elevation_enabled",true},{"contour_enabled",true},
        {"contour_interval",.25},{"grid_spacing",30},{"overview_enabled",true},
        {"art_style","cyanotype"},{"elevation_palette","cyanotype"},{"map_light_mask",true}};
    map.rebuild(p);
    QCOMPARE(map.contourInterval(),.25);
    QVERIFY(!map.elevationMissing());
    QCOMPARE(map.elevation().grid().km,p.importedDem->grid().km);
    QVERIFY(map.elevation().grid().global);
    const double *rays = map.elevation().grid().shortRays;
    QVERIFY(rays && std::is_sorted(rays,rays+12));
    QCOMPARE(rays[0],std::max(.01,.75*map.elevation().resolutionKm()));
    QCOMPARE(rays[11],80.);

    auto svg = [&]() {
        QByteArray buffer;
        QXmlStreamWriter w(&buffer);
        w.writeStartElement("svg");
        w.writeNamespace("http://www.w3.org/1999/xlink","xlink");
        map.svg(w,false);
        w.writeEmptyElement("g"); w.writeAttribute("id","labels");
        map.svgOverview(w);
        w.writeEndElement();
        return buffer;
    };
    const auto layers = svg();
    const unsigned sans = labelFontMask(false,false), serif = labelFontMask(true,false);
    const unsigned sansBold = labelFontMask(false,true), serifBold = labelFontMask(true,true);
    QCOMPARE(map.usedFonts(),sans | sansBold | serif);
    QCOMPARE(map.automaticLevel(),1);
    QCOMPARE(map.legendRect(),QRectF(9.6,441.6,144.,28.8));
    QCOMPARE(map.overviewRect(),QRectF(9.6,9.6,120.,137.25));
    // Text records, excluding photo encoding and platform raster antialiasing.
    auto textRecords = [](const QByteArray &document) {
        QMap<QString,QStringList> records;
        QXmlStreamReader xml(document);
        while (!xml.atEnd()) {
            xml.readNext();
            if (!xml.isStartElement() || xml.name()!=u"text") continue;
            const auto attrs = xml.attributes();
            const auto id = attrs.value("id").toString();
            QStringList fields;
            for (const auto key : {"font-family","font-size","x","y","font-weight","text-anchor","textLength"})
                fields.append(attrs.value(key).toString());
            const auto text = xml.readElementText();
            fields.append(text);
            records.insert(id.isEmpty()?text:id,fields);
        }
        return records;
    };
    const auto records = textRecords(layers);
    const auto central = records.value("grid-text-2");
    // Baselines from grid_lines() on this camera. The screen font and its
    // hinted outline must not influence sampling or the SVG coordinates.
    QCOMPARE(central.mid(0,4),QStringList({labelFamily(true),"6","321.728","238.272"}));
    QCOMPARE(central.last(),QString("0° lon"));
    QCOMPARE(records.value("grid-text-0").mid(2,2),QStringList({"139.451","238.272"}));
    QCOMPARE(records.value("grid-text-8").mid(2,2),QStringList({"174.766","133.028"}));
    QCOMPARE(records.value("取景范围").mid(0,4),QStringList({labelFamily(false),"11","42.000","330.000"}));
    QCOMPARE(records.value("N").value(4),QString("700"));
    for (const auto &record : records) QVERIFY(record.value(6).toDouble()>0);
    {
        auto archive = p;
        archive.camera->g[0] += 2e-10;
        archive.camera->g[12] -= 4e-5;
        archive.camera->m[2] += 1e-6;
        const auto original = *archive.camera;
        const auto cache = map.base().cacheKey();
        map.refresh(archive);
        QCOMPARE(map.base().cacheKey(),cache);
        map.rebuild(archive);
        QCOMPARE(textRecords(svg()),records);
        QVERIFY(archive.camera->g==original.g);
        QVERIFY(archive.camera->m==original.m);
    }
    {
        const auto language = QSettings().value("locale","zh_CN").toString();
        const auto font = QApplication::font();
        const auto restore = qScopeGuard([&] { setLanguage(language); QApplication::setFont(font); });
        setLanguage("en");
        QApplication::setFont(makeLabelFont(37,true,true));
        auto alternate = p;
        alternate.image.setDotsPerMeterX(7559);
        alternate.image.setDotsPerMeterY(7559);
        map.rebuild(alternate);
        QCOMPARE(textRecords(svg()),records);
        alternate.setStyle("language","英文");
        map.refresh(alternate);
        QVERIFY(textRecords(svg()).contains("Field of view"));
        alternate.setStyle("language","双语（繁体）");
        alternate.setStyle("art_style","manuscript");
        map.refresh(alternate);
        QCOMPARE(map.usedFonts(),serif | serifBold);
        QCOMPARE(textRecords(svg()).value("取景範圍").value(0),labelFamily(true));
    }
    map.rebuild(p);
    map.moveDecoration("legend_position",{315,215});
    QVERIFY(!textRecords(svg()).contains("grid-text-2"));
    map.refresh(p);
    map.moveDecoration("overview_position",{290,150});
    QVERIFY(!textRecords(svg()).contains("grid-text-2"));
    map.refresh(p);
    QCOMPARE(textRecords(svg()),records);
    // A recorded lens model enables the conservative floor even if its
    // fitted coefficients are exactly zero and projection stays unchanged.
    p.json["identification"] = QJsonObject{{"lens_distortion",QJsonObject{{"k",0.}}}};
    map.refresh(p);
    QCOMPARE(map.automaticLevel(),64);
    p.json["identification"] = QJsonObject{};
    map.refresh(p);
    QCOMPARE(map.automaticLevel(),1);
    QXmlStreamReader reader(layers);
    QImage overlay;
    while (!reader.atEnd()) {
        reader.readNext();
        if (!reader.isStartElement() || reader.attributes().value("id")!="elevation-overlay") continue;
        const auto href = reader.attributes().value("xlink:href").toString();
        overlay = QImage::fromData(QByteArray::fromBase64(href.section(',',1).toLatin1()),"PNG");
    }
    QVERIFY2(!reader.hasError(),qPrintable(reader.errorString()));
    QCOMPARE(overlay.size(),p.image.size());
    QCOMPARE(qAlpha(overlay.pixel(320,240)),89);
    QCOMPARE(qAlpha(overlay.pixel(0,0)),0);
    for (const auto token : {"photograph","data-height-km","grid-text-","elevation-ramp","overview-albedo",
                             "overview-card","photo-footprint","overview-north-pole","overview-south-pole",
                             "data-placement=\"direction\"","LAT","LON"})
        QVERIFY2(layers.contains(token),token);
    QVERIFY(layers.indexOf("id=\"labels\"")<layers.indexOf("id=\"photo-overview\""));
    QVERIFY(!layers.contains("photo-overview-background"));
    QVERIFY(!layers.contains("elevation-legend-background"));
    {
        // Over black, each RGB component at fractional opacity is exactly
        // the corresponding full-strength premultiplied component scaled
        // once. Include antialiased edges but exclude captions and legend.
        auto sample = p;
        sample.image.fill(Qt::black);
        struct Layer { QString name; double opacity; int alpha; };
        for (const auto &layer : QList<Layer>{{"elevation",.35,89},{"contour",.65,166},{"grid",.45,115}}) {
            sample.json["style"] = QJsonObject{{"elevation_enabled",layer.name=="elevation"},
                {"contour_enabled",layer.name=="contour"},{"contour_interval",.25},
                {"grid_spacing",layer.name=="grid" ? 30 : 0}};
            const auto key = layer.name+"_opacity";
            sample.setStyle(key,1.);
            Map isolated;
            isolated.rebuild(sample);
            isolated.avoidLabels({QRectF(sample.image.rect())});
            const auto full = isolated.base();
            sample.setStyle(key,layer.opacity);
            isolated.refresh(sample);
            const auto scaled = [a=layer.alpha](int c) { return (c*a+127)/255; };
            int ink = 0;
            for (int y=0; y<430; ++y) for (int x=0; x<full.width(); ++x) {
                const QRgb color = full.pixel(x,y);
                if (color!=qRgb(0,0,0)) ++ink;
                const QRgb expected = qRgb(scaled(qRed(color)),scaled(qGreen(color)),scaled(qBlue(color)));
                const QRgb actual = isolated.base().pixel(x,y);
                if (actual!=expected) QCOMPARE(actual,expected);
            }
            QVERIFY2(ink>100,qPrintable(layer.name));
            sample.setStyle(key,1.);
            isolated.refresh(sample);
            QCOMPARE(isolated.base(),full);
        }
    }
    {
        // Every pixel in this fixture is white. These cutoffs share a mask,
        // but can still separate features with different illumination scores.
        auto alternate = p;
        const auto key = map.base().cacheKey();
        alternate.setStyle("map_light_threshold",172);
        map.refresh(alternate);
        QCOMPARE(map.base().cacheKey(),key);
        QVERIFY(!map.lit(171.9));
        QVERIFY(map.lit(172.));
        QVERIFY(svg().contains("data-threshold=\"172\""));
        alternate.setStyle("language","英文");
        alternate.setStyle("terminator_opacity",.6);
        map.refresh(alternate);
        QCOMPARE(map.base().cacheKey(),key);
        QVERIFY(textRecords(svg()).contains("Field of view"));
        map.refresh(p);
        QCOMPARE(map.base().cacheKey(),key);
        QVERIFY(map.lit(171.9));
    }
    {
        // Repaint overlapping decorations incrementally, then compare every
        // pixel with a clean render. A copy of the old scene stays unchanged.
        const auto original = map.base();
        auto moving = map;
        auto alternate = p;
        alternate.setStyle("terminator_enabled",true);
        alternate.setStyle("terminator_source","ephemeris");
        moving.refresh(alternate);
        for (const auto &position : {QPointF(310.5,217.75),QPointF(312.25,223.5),QPointF(0,0)}) {
            moving.moveDecoration("legend_position",position);
            alternate.setStyle("legend_position",pair(position));
            Map clean;
            clean.rebuild(alternate);
            QCOMPARE(moving.base(),clean.base());
            moving.avoidLabels({QRectF(p.image.rect())});
            moving.avoidLabels({});
            QCOMPARE(moving.base(),clean.base());
        }
        moving.refresh(p);
        QCOMPARE(moving.base(),original);
        QCOMPARE(map.base(),original);
    }
    {
        // Odd dimensions exercise partial grid tiles and multiple row ranges.
        // The two solid axes should cross every tile boundary without a gap.
        auto large = p;
        large.camera->m = {468.,0.,1026.,0.,468.,505.};
        large.image = QImage(2053,1011,QImage::Format_RGBA8888);
        large.image.fill(QColor("#181818"));
        {
            QPainter painter(&large.image);
            painter.fillRect(0,0,1300,1011,QColor("#dadada"));
        }
        large.json["style"] = QJsonObject{{"grid_spacing",30},{"grid_opacity",.75},
            {"art_style","manuscript"},{"map_light_mask",true},{"map_light_threshold",110}};
        Map grid;
        grid.rebuild(large);
        const auto masked = grid.base();
        for (int y=128; y<=896; y+=64)
            QVERIFY(masked.pixel(1026,y)!=large.image.pixel(1026,y));
        QCOMPARE(masked.pixel(1408,505),large.image.pixel(1408,505));
        large.setStyle("map_light_mask",false);
        grid.refresh(large);
        const auto full = grid.base();
        for (int x=640; x<=1408; x+=128)
            QVERIFY(full.pixel(x,505)!=large.image.pixel(x,505));
        large.setStyle("grid_opacity",.25);
        grid.refresh(large);
        QVERIFY(grid.base().pixel(1408,505)!=full.pixel(1408,505));
        large.setStyle("grid_opacity",.75);
        large.setStyle("map_light_mask",true);
        grid.refresh(large);
        QCOMPARE(grid.base(),masked);

        // With no readers the opacity sliders must keep the same large RGB
        // allocation. Compare against a fresh render including softened edges,
        // colour channel order, a changing threshold and a lone terminator.
        large.image.fill(QColor("#1a3861"));
        {
            QPainter painter(&large.image);
            painter.fillRect(0,0,1300,1011,QColor("#edb99a"));
        }
        for (bool termOnly : {false,true}) {
            large.json["style"] = QJsonObject{{"grid_spacing",termOnly ? 0 : 30},
                {"grid_opacity",.75},{"map_light_mask",true},{"map_light_threshold",110},
                {"terminator_enabled",true},{"terminator_source","ephemeris"},{"terminator_opacity",.74}};
            grid.rebuild(large);
            const auto *storage = grid.base().constBits();
            const auto original = grid.base().copy();
            for (double level : {0.,1.,.413}) {
                large.setStyle(termOnly ? "terminator_opacity" : "grid_opacity",level);
                if (!termOnly) large.setStyle("map_light_threshold",int(150*level));
                grid.refresh(large);
                QVERIFY(grid.base().constBits()==storage);
                Map fresh;
                fresh.rebuild(large);
                QCOMPARE(grid.base(),fresh.base());
                QVERIFY(grid.base()!=original);
            }
        }
    }
    map.avoidLabels({QRectF(p.image.rect())});
    QVERIFY(!svg().contains("grid-text-"));
    QCOMPARE(map.usedFonts(),sans | sansBold);
    map.avoidLabels({});
    QVERIFY(svg().contains("grid-text-"));
    map.avoidLabels({QRectF(321.7,235.,6.,2.)});
    QVERIFY(!textRecords(svg()).contains("grid-text-2"));
    map.avoidLabels({});

    QImage output(p.image.size(),QImage::Format_RGB32);
    output.setColorSpace(QColorSpace::SRgb);
    {
        QPainter painter(&output);
        map.paintExport(painter);
    }
    QCOMPARE(output,map.base());
    {
        QPainter painter(&output);
        map.paintOverview(painter);
    }
    QVERIFY(output!=map.base());
    p.setStyle("map_light_threshold",255);
    p.image.fill(QColor("#383838"));
    map.refresh(p);
    QVERIFY(!svg().contains("grid-text-"));
    p.setStyle("terminator_enabled",true);
    p.setStyle("terminator_source","photo");
    map.refresh(p);
    QVERIFY(map.terminatorUnreliable());
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,svg());
    {
        QPainter painter(&output);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,map.paintExport(painter));
    }
    p.setStyle("terminator_source","ephemeris");
    map.refresh(p);
    QVERIFY(!map.terminatorUnreliable());
    QVERIFY(svg().contains("Calculated lunar terminator"));
    const auto baseKey = map.base().cacheKey();
    auto geometry = p.json["geometry"].toObject();
    geometry["utc"] = "2024-10-26T00:00:00Z";
    p.json["geometry"] = geometry;
    map.refresh(p);
    QCOMPARE(map.base().cacheKey(),baseKey);
    QVERIFY(svg().contains("data-utc=\"2024-10-26T00:00:00Z\""));
    p.camera->m[2] = 2000;
    map.refresh(p);
    QVERIFY(map.elevationMissing());
    QVERIFY(map.legendRect().isEmpty());
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,svg());
    p.setStyle("contour_enabled",false);
    p.setStyle("elevation_enabled",false);
    map.refresh(p);
    QVERIFY(!map.elevationMissing());
    QVERIFY(!svg().contains("elevation-overlay"));

    // A photo-based boundary must follow the photograph even when the
    // saved solar geometry disagrees. Isolated crater shadows are not night.
    p.camera = camera;
    p.json["style"] = QJsonObject{{"terminator_enabled",true},{"terminator_source","photo"}};
    const Vec sun = Vec{.25,-.95,.17}.unit();
    for (int y=0; y<p.image.height(); ++y) {
        auto *row = p.image.scanLine(y);
        for (int x=0; x<p.image.width(); ++x) {
            const auto v = camera.inverse({x+.5,y+.5});
            const int value = v ? int(12+190*std::clamp(4*v->dot(sun),0.,1.)) : 0;
            row[4*x] = row[4*x+1] = row[4*x+2] = uchar(value);
        }
    }
    {
        QPainter painter(&p.image);
        painter.fillRect(180,210,20,20,Qt::black);
    }
    map.refresh(p);
    QVERIFY(!map.terminatorUnreliable());
    const auto estimated = svg();
    QVERIFY(estimated.contains("Photo-estimated"));
    QVERIFY(!estimated.contains("data-utc="));
    p.camera->g[10] = -1;
    map.refresh(p);
    QCOMPARE(svg(),estimated);
}
