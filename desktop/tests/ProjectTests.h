// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Project.h"
#include <QColorSpace>
#include <QtTest/QtTest>

// Frozen examples created by the original application. No Python runtime or
// regeneration of the samples is required for the native test executable.
inline void testProjectPhotoReaders() {
    using namespace moon;
    const QDir fixtures(QString::fromUtf8(MOON_FIXTURES));
    const auto oracle = [&](const QString &name) {
        return QJsonDocument::fromJson(readFile(fixtures.filePath(name+".json")));
    };
    const auto difference = [](const QImage &photo, const QJsonArray &rgb) {
        if (qint64(photo.width())*photo.height()*3 != rgb.size()) return 256;
        int largest = 0;
        for (int i = 0; i < rgb.size(); ++i) {
            const int actual = photo.constBits()[4*(i/3)+i%3];
            largest = std::max(largest,std::abs(actual-rgb.at(i).toInt()));
        }
        return largest;
    };
    for (auto name : {"image-fits-oracle","image-tiff-oracle"}) {
        const auto cases = oracle(name).object()["cases"].toArray();
        QVERIFY(!cases.isEmpty());
        for (auto v : cases) {
            const auto item = v.toObject();
            const auto path = fixtures.filePath(item["file"].toString());
            if (item.contains("error")) {
                QVERIFY_THROWS_EXCEPTION(std::runtime_error, readPhoto(path));
                continue;
            }
            QImage photo;
            try { photo=readPhoto(path); }
            catch (const std::exception &e) { QFAIL(qPrintable(path+"\n"+QString::fromUtf8(e.what()))); }
            QCOMPARE(photo.format(),QImage::Format_RGBA8888);
            QCOMPARE(photo.size(),QSize(item["width"].toInt(),item["height"].toInt()));
            QVERIFY2(difference(photo,item["rgb"].toArray()) <= 1, qPrintable(path));
        }
    }
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const auto fits=fixtures.filePath("image-fits-leading-rgb.fits");
    const auto local=folder.filePath("月面 [红绿蓝].fits");
    QVERIFY(QFile::copy(fits,local));
    QImage decoded;
    QVERIFY_THROWS_NO_EXCEPTION(decoded=readPhoto(local));
    QCOMPARE(decoded,readPhoto(fits));
    QCOMPARE(difference(readPhoto(fixtures.filePath("decoder-oracle.jpg")),oracle("decoder-oracle").array()),0);
    // Actual near-halfway colors from two phone photos. Keep the camera
    // samples for recognition and round only the sRGB display image.
    QImage wide(4,1,QImage::Format_RGB32);
    wide.setColorSpace(QColorSpace::DisplayP3);
    wide.setPixelColor(0,0,QColor(122,115,122));
    wide.setPixelColor(1,0,QColor(153,170,162));
    wide.setPixelColor(2,0,QColor(255,0,0));
    wide.setPixelColor(3,0,QColor(128,128,128));
    const auto p3=folder.filePath("广色域.png");
    QVERIFY(wide.save(p3));
    const auto projected=Project::photo(p3);
    for (int x=0;x<wide.width();++x)
        QCOMPARE(projected.pixels().pixelColor(x,0),wide.pixelColor(x,0));
    QCOMPARE(projected.image.colorSpace(),QColorSpace(QColorSpace::SRgb));
    QCOMPARE(projected.image.pixelColor(0,0),QColor(124,115,123));
    QCOMPARE(projected.image.pixelColor(1,0),QColor(149,171,162));
    QCOMPARE(projected.image.pixelColor(2,0),QColor(255,0,0));
    QCOMPARE(projected.image.pixelColor(3,0),QColor(128,128,128));
    const auto colors = oracle("color-oracle").array();
    QVERIFY(!colors.isEmpty());
    for (auto value : colors) {
        const auto item = value.toObject();
        const auto path = fixtures.filePath(item["file"].toString());
        Project photo;
        try { photo=Project::photo(path); }
        catch (const std::exception &e) { QFAIL(qPrintable(path+"\n"+QString::fromUtf8(e.what()))); }
        QCOMPARE(photo.image.size(),QSize(item["width"].toInt(),item["height"].toInt()));
        QCOMPARE(photo.image.colorSpace(),QColorSpace(QColorSpace::SRgb));
        QVERIFY2(difference(photo.pixels(),item["rawPixels"].toArray()) <= item["rawTolerance"].toInt(), qPrintable(path));
        QVERIFY2(difference(photo.image,item["displayPixels"].toArray()) <= 3,qPrintable(path));
    }
}

inline void testProject(const moon::Project &demo) {
    using namespace moon;
    QVERIFY(demo.camera);
    QCOMPARE(captureTime("Zhu-2026-08-31-2137.7-Moon.png").toString(Qt::ISODate),QString("2026-08-31T21:37:42Z"));
    for (auto bad : {"2025-02-29-2137_7.tif","2026-08-31-2160_7.jpg","2026-08-31-2137_77.tif",
                     "2026-08-31-2137_7x.tif","/photos/2026-08-31-2137_7/untimed.png"})
        QVERIFY(!captureTime(bad).isValid());
    QVERIFY(!demo.style()["follow_feature_paths"].toBool(true));
    QVERIFY(!demo.style()["map_light_mask"].toBool(true));
    QCOMPARE(demo.style()["font_step_percent"].toDouble(-1),0.);
    auto camera = *demo.camera;
    camera.center = {768,712};
    camera.scale = 750;
    camera.k = .15;
    camera.m = {-680,180,800,130,580,700};
    for (double coefficient : {-.03,0.,.08}) {
        camera.k2 = coefficient;
        for (const auto v : {surface(0,0),surface(35.,-23.),surface(-30.,52.)}) {
            const auto projected = camera.project(v);
            QVERIFY(projected);
            const auto back = camera.inverse(*projected);
            QVERIFY(back);
            QVERIFY(std::abs(back->dot(v)-1) < 1e-10);
        }
        QVERIFY(!camera.inverse({-2000,-2000}));
        QVERIFY(!camera.project(camera.axis(0)*(-1)));
    }
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photoPath = dir.filePath("2026-08-31-2137_7-月面.png");
    QImage test(73,60,QImage::Format_RGBA8888);
    test.fill(QColor(200,100,50,128));
    QVERIFY(test.save(photoPath));
    auto p = Project::photo(photoPath);
    QCOMPARE(p.image.pixelColor(12,5),QColor(100,50,25));
    QVERIFY(p.style()["follow_feature_paths"].toBool());
    QCOMPARE(p.json.value("utc").toString(),QString("2026-08-31T21:37:42Z"));
    p.edit("old-id","position",pair({-5,8}));
    p.edit("old-id","future-option","保留");
    p.edit("old-id","text","阿波罗 11");
    p.json["extra"] = QJsonArray{1,2,3};
    const auto dem = dir.filePath("参考/区域.LBL");
    p.json["terrain"] = QJsonObject{{"dem_path",dem},{"settings",QJsonObject{}}};
    p.setStyle("new-field",42);
    p.calibrate(camera,{{"method","manual"}});
    const QJsonObject polygon{{"kind","polygon"},{"points",QJsonArray{pair({8,8}),pair({40,8}),pair({8,40})}}};
    const QJsonObject paint{{"kind","paint"},{"points",QJsonArray{pair({20,40}),pair({60,40})}},{"radius",5}};
    // A single QJsonArray in braces can invoke the copy constructor on MSVC.
    // Wrap the coordinate in a value so the stroke remains [[x,y]].
    const QJsonObject erase{{"kind","erase"},{"points",QJsonArray{QJsonValue(pair({40,40}))}},{"radius",2}};
    p.json["recognition_mask"] = QJsonObject{{"enabled",true},{"operations",QJsonArray{polygon,paint,erase}}};
    const auto m = p.mask();
    QCOMPARE(m.format(),QImage::Format_Grayscale8);
    QCOMPARE(m.constScanLine(12)[15],0);
    QCOMPARE(m.constScanLine(40)[25],0);
    QCOMPARE(m.constScanLine(40)[40],255);
    QCOMPARE(p.mask(3).constScanLine(40)[40],0);
    auto invalid=p;
    auto flat=erase;
    flat["points"]=pair({40,40});
    invalid.json["recognition_mask"]=QJsonObject{{"enabled",true},{"operations",QJsonArray{flat}}};
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,invalid.mask());
    const auto path = dir.filePath("工程.moonlabel");
    p.save(path);
    auto restored = Project::load(path);
    QCOMPARE(restored.json.value("image_path").toString(),QFileInfo(photoPath).fileName());
    QCOMPARE(restored.json.value("extra"),p.json.value("extra"));
    QCOMPARE(restored.edits(),p.edits());
    QCOMPARE(restored.style(),p.style());
    QCOMPARE(restored.mask(),m);
    QCOMPARE(restored.camera->k2,camera.k2);
    QCOMPARE(restored.json.value("terrain").toObject().value("dem_path").toString(),dem);
    QVERIFY(dir.isValid() && QDir(dir.path()).mkdir("nested"));
    const auto nested = dir.filePath("nested/copy.moonlabel");
    restored.save(nested);
    const auto copy = QJsonDocument::fromJson(readFile(nested)).object();
    QCOMPARE(copy["terrain"].toObject()["dem_path"].toString(),QString("../参考/区域.LBL"));
    QCOMPARE(restored.json.value("terrain").toObject().value("dem_path").toString(),dem);
    auto modify = [&](QJsonObject edited) {
        QFile file(nested);
        QVERIFY(file.open(QFile::WriteOnly));
        const auto content = QJsonDocument(edited).toJson();
        QCOMPARE(file.write(content),content.size());
    };
    auto windows = copy;
    windows["image_path"] = copy["image_path"].toString().replace('/','\\');
    windows["terrain"] = QJsonObject{{"dem_path","..\\参考\\区域.LBL"}};
    windows["style"] = QJsonObject{{"font_size",12},{"map_lit_only",true}};
    modify(windows);
    const auto legacy = Project::load(nested);
    QCOMPARE(legacy.imagePath,p.imagePath);
    QCOMPARE(legacy.json.value("terrain").toObject().value("dem_path").toString(),dem);
    QVERIFY(!legacy.style()["map_light_mask"].toBool(true));
    QCOMPARE(legacy.style()["font_percent"].toDouble(),20.);
    for (const auto &change : QList<QPair<QString,QJsonValue>>{
             {"version",3}, {"coordinate_system",QJsonObject{{"frame","WGS84"}}},
             {"anchors",QJsonArray{QJsonObject{{"id","old-id"},{"pixel",QJsonArray{1,false}}}}},
             {"matrix",QJsonArray{QJsonArray{0,0,0},QJsonArray{0,0,0}}},
             {"style",QJsonObject{{"map_light_threshold",257}}},
             {"recognition_mask",QJsonObject{{"enabled",true},{"operations",QJsonArray{QJsonObject{}}}}}}) {
        auto invalid = copy;
        invalid[change.first] = change.second;
        modify(invalid);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Project::load(nested));
    }
    const auto bytes = readFile(path);
    p.setStyle("label_opacity",-1);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,p.save(path));
    QCOMPARE(readFile(path),bytes);
    const auto moved = dir.filePath("重选.png");
    QVERIFY(QFile::rename(photoPath,moved));
    QVERIFY_THROWS_EXCEPTION(MissingPhoto,Project::load(path));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,Project::load(path,demo.imagePath));
    QCOMPARE(Project::load(path,moved).imagePath,moved);
}
