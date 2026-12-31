// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Map.h"
#include <QPainter>
#include <QtTest/QtTest>

inline void testMaps(const moon::Project &demo)
{
    using namespace moon;
    // Compare the optimized horizon bounds with all 12 unpruned samples.
    // Exercise the eastern seam, the 60-degree cutoff and rays grazing rough terrain.
    {
        const Elevation dem;
        const auto g = dem.grid();
        for (double lat : {-78., -60., -59.999, -34., 0., 35., 59.999, 60., 78.}) {
            for (double lon : {-179.999, -92., -.001, 0., .001, 88., 179.999}) {
                const auto radial = surface(lat,lon), east = surface(0.,lon+90.);
                const double height = dem.sample(lat,lon);
                const Vec start = radial*(radius+height);
                for (double altitude : {-.002, .003, .02, .05, .14, .45}) {
                    const Vec sun = (east + radial*altitude).unit();
                    bool blocked = false;
                    for (int i=0; i<12; ++i) {
                        const Vec ray = start+sun*g.shortRays[i];
                        const double length = std::sqrt(ray.dot(ray));
                        const double sample = dem.sample(mn::stable::asin(ray.z/length)/degree,
                                                         mn::stable::atan2(ray.y,ray.x)/degree);
                        if (length < radius+sample-1e-4) { blocked = true; break; }
                    }
                    QCOMPARE(dem.shadow(radial,height,sun,12),blocked);
                }
            }
        }
    }

    const auto fixture = QDir(QString::fromUtf8(MOON_FIXTURES)).filePath("synthetic-dem.npz");
    const Elevation npz(fixture);
    const double sample = .5*std::sin(89.5*degree)+.2*std::cos(-179.5*3*degree)*std::cos(89.5*degree);
    QVERIFY(std::abs(npz.sample(89.5,-179.5)-sample)<1e-6);
    QCOMPARE(npz.sample(10,-180),npz.sample(10,180));
    QCOMPARE(heightKm(0,-1),heightKm(0,359));
    QVERIFY(std::isnan(heightKm(91,0)));

    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QFile label(temp.filePath("test.lbl")), image(temp.filePath("test.img"));
    QVERIFY(label.open(QIODevice::WriteOnly));
    label.write(R"(
INSTRUMENT_ID = LOLA
TARGET_NAME = MOON
MAP_PROJECTION_TYPE = "SIMPLE CYLINDRICAL"
POSITIVE_LONGITUDE_DIRECTION = "EAST"
MAP_PROJECTION_ROTATION = 0
COORDINATE_SYSTEM_NAME = "MEAN EARTH/POLAR AXIS OF DE421"
UNIT = METER
OFFSET = 1737400.
SAMPLE_BITS = 16
SAMPLE_TYPE = LSB_INTEGER
^IMAGE = "TEST.IMG"
LINES = 2
LINE_SAMPLES = 4
MAP_RESOLUTION = 2 <pix/deg>
MAXIMUM_LATITUDE = 1
MINIMUM_LATITUDE = 0
WESTERNMOST_LONGITUDE = 359
EASTERNMOST_LONGITUDE = 1
SCALING_FACTOR = 0.5
)");
    label.close();
    QVERIFY(image.open(QIODevice::WriteOnly));
    image.write(QByteArray::fromHex("00006400c8002c019001f4015802bc02"));
    image.close();
    {
        Elevation local(image.fileName());
        QCOMPARE(local.sample(.75,-.25),.05);
        QCOMPARE(local.sample(.5,-.5),.125);
        QVERIFY(std::isnan(local.sample(2,0)));
        QVERIFY(std::isnan(local.sample(.5,-2)));
    }
    QVERIFY(image.resize(3));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,Elevation(label.fileName()));

    Project p = demo;
    QVERIFY(p.camera);
    p.camera->m = {112,0,160,0,112,140};
    p.image = QImage(320,280,QImage::Format_RGBA8888);
    p.image.fill(Qt::black);
    p.sourceImage = {};
    {
        QPainter painter(&p.image);
        painter.fillRect(QRect(0,0,160,280),QColor("#dbc99b"));
        painter.fillRect(QRect(100,130,20,20),Qt::black);
    }
    const auto sourceKey = p.image.cacheKey();
    const auto geometry = p.camera->g;
    p.json["terrain"] = QJsonObject{{"dem_path",temp.filePath("missing.lbl")}};
    p.json["style"] = QJsonObject{{"map_lit_only",true},{"elevation_enabled",true},
                                  {"elevation_opacity",1.},{"map_light_threshold",100}};
    Map map;
    map.rebuild(p);
    QCOMPARE(map.elevation().pixelsPerDegree(),16.);
    QVERIFY(map.automaticLevel()>0);
    QVERIFY(map.lit(QPointF(80,90)));
    QVERIFY(!map.lit(QPointF(230,140)));
    const auto full = map.base();
    QVERIFY(full.pixelColor(230,140)!=QColor(Qt::black)); // Deprecated field ignored.
    QCOMPARE(full.pixelColor(305,12),QColor(Qt::black)); // Space remains clear.
    p.setStyle("map_light_mask",true);
    map.refresh(p);
    QCOMPARE(map.base().pixelColor(230,140),QColor(Qt::black));
    QCOMPARE(map.base().pixelColor(110,140),full.pixelColor(110,140)); // Filled dark floor.
    QVERIFY(map.base().pixelColor(160,140)!=QColor(Qt::black));
    QVERIFY(map.base().pixelColor(160,140)!=full.pixelColor(160,140)); // Feathered edge.
    Project night = p;
    for (int i=9; i<12; ++i) night.camera->g[i] *= -1;
    night.json["utc"] = "2020-01-01T00:00:00Z";
    Map independent;
    independent.rebuild(night);
    QCOMPARE(independent.automaticLevel(),map.automaticLevel());
    QCOMPARE(independent.base(),map.base());
    p.setStyle("map_light_threshold",255);
    map.refresh(p);
    QCOMPARE(map.base().pixelColor(80,90),p.image.pixelColor(80,90));
    p.setStyle("map_light_threshold","auto");
    map.refresh(p);
    QVERIFY(map.lit(map.automaticLevel()));
    QVERIFY(!map.lit(map.automaticLevel()-1));
    const auto cacheKey = map.base().cacheKey();
    p.setStyle("label_opacity",.3);
    map.refresh(p);
    QCOMPARE(map.base().cacheKey(),cacheKey);

    p.setStyle("grid_spacing",30);
    p.setStyle("contour_enabled",true);
    p.setStyle("terminator_enabled",true);
    p.setStyle("terminator_source","ephemeris");
    p.setStyle("overview_enabled",true);
    map.refresh(p);
    QVERIFY(!map.overviewRect().isEmpty());
    QVERIFY(!map.legendRect().isEmpty());
    Map moved = map;
    moved.moveDecoration("legend_position",{20,30});
    QCOMPARE(moved.legendRect().topLeft(),QPointF(20,30));
    QVERIFY(map.legendRect()!=moved.legendRect());
    QByteArray svg;
    QXmlStreamWriter writer(&svg);
    writer.writeStartElement("svg");
    writer.writeNamespace("http://www.w3.org/1999/xlink","xlink");
    map.svg(writer);
    writer.writeEndElement();
    QVERIFY(!writer.hasError());
    QXmlStreamReader reader(svg);
    while (!reader.atEnd()) reader.readNext();
    QVERIFY2(!reader.hasError(),qPrintable(reader.errorString()));
    for (auto tag : {"photo-lit-coverage","elevation-overlay","data-height-km","selenographic-grid",
                     "lunar-terminator","elevation-legend","photo-overview"})
        QVERIFY2(svg.contains(tag),tag);
    p.json["style"] = QJsonObject{{"art_style","inkwash"}};
    map.refresh(p);
    QVERIFY(map.base().isGrayscale());
    p.setStyle("elevation_enabled",true);
    p.setStyle("elevation_opacity",1.);
    const QMap<QString,QString> presets{
        {"manuscript","antique"},{"topographic","wilderness"},{"cyanotype","cyanotype"},
        {"copperplate","copperplate"},{"inkwash","inkwash"},{"redalert","redalert"},
        {"relief_atlas","relief_atlas"}
    };
    QSet<QRgb> colors;
    for (auto it = presets.cbegin(); it != presets.cend(); ++it) {
        p.setStyle("art_style",it.key());
        p.setStyle("elevation_palette",it.value());
        map.refresh(p);
        colors.insert(map.base().pixel(80,90));
        QCOMPARE(map.legendRect().isEmpty(),it.key()=="relief_atlas");
    }
    QCOMPARE(colors.size(),presets.size());
    p.setStyle("elevation_enabled",false);
    p.setStyle("art_style","standard");
    map.refresh(p);
    QCOMPARE(map.base(),p.image);
    QCOMPARE(p.image.cacheKey(),sourceKey);
    QVERIFY(p.camera->g==geometry);
}
