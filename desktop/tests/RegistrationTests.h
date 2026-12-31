// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Project.h"
#include "PlatformParity.h"
#include <QDir>
#include <QJsonDocument>
#include <QPainter>
#include <QtTest/QtTest>

inline void testRegistration(const moon::Project &demo, const moon::Catalog &catalog) {
    using namespace moon;
    QVERIFY(demo.camera);
    const auto geometry=ephemeris(demo);
    for (int i=0; i<12; ++i)
        QVERIFY(std::abs(geometry[i]-demo.camera->g[i])<2e-7);
    QVERIFY(std::abs(geometry[12]-demo.camera->g[12])<.002);

    // Topocentric Skyfield comparison from the existing Swift geometry-oracle.json.
    Project local=demo;
    local.json["utc"]="2026-10-26T21:00:00+08:00";
    local.json["observer"]=QJsonObject{{"latitude",31.23},{"longitude",121.47}};
    auto station=ephemeris(local);
    QVERIFY(std::abs(station[0]-.9934547362119391)<2e-7);
    QVERIFY(std::abs(station[12]-362866.3994125474)<.002);

    auto fit=manual(demo,catalog);
    QVERIFY(!fit.report["mirrored"].toBool());
    QVERIFY(fit.report["rms"].toDouble()<2.);
    QVERIFY(std::abs(fit.camera.zoom()-570.)<2.);
    QCOMPARE(fit.report["residuals"].toArray().size(),demo.anchors().size());
    auto mirrored=demo;
    QJsonArray flipped;
    for (const auto &item : demo.anchors()) {
        auto anchor=item.toObject();
        const auto pixel=point(anchor["pixel"]);
        anchor["pixel"]=pair({demo.image.width()-1-pixel.x(),pixel.y()});
        flipped.append(anchor);
    }
    mirrored.json["anchors"]=flipped;
    auto reverse=manual(mirrored,catalog);
    QVERIFY(reverse.report["mirrored"].toBool());
    QVERIFY(std::abs(reverse.camera.m[2]+fit.camera.m[2]-(demo.image.width()-1))<.001);
    mirrored.json["anchors"]=QJsonArray{flipped.at(0),flipped.at(1)};
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,manual(mirrored,catalog));
    QVERIFY(manual(mirrored,catalog,1).report["mirrored"].toBool());
    QVERIFY(!manual(mirrored,catalog,0).report["mirrored"].toBool());

    const QDir fixtures(QString::fromUtf8(MOON_FIXTURES));
    auto cases=QJsonDocument::fromJson(readFile(fixtures.filePath("manual-relief-0121-oracle.json"))).array();
    QVERIFY(!cases.isEmpty());
    for (const auto &item : cases) {
        auto scenario=item.toObject();
        const auto names=scenario["ids"].toArray(), targets=scenario["target"].toArray();
        auto sample=demo;
        sample.image=QImage(1600,1450,QImage::Format_RGBA8888);
        sample.setStyle("crater_outline_shape",scenario["shape"]);
        QJsonArray anchors;
        for (qsizetype i=0; i<names.size(); ++i)
            anchors.append(QJsonObject{{"id",names.at(i)},{"pixel",targets.at(i)}});
        anchors.append(QJsonObject{{"id","missing"},{"enabled",false},{"pixel",QJsonArray{0,0}}});
        sample.json["anchors"]=anchors;
        auto solved=manual(sample,catalog);
        auto matrix=scenario["matrix"].toArray();
        for (int i=0; i<6; ++i)
            QVERIFY(std::abs(solved.camera.m[i]-matrix.at(i/3).toArray().at(i%3).toDouble())<.001);
        QVERIFY(std::abs(solved.report["rms"].toDouble()-scenario["rms"].toDouble())<.001);
        sample.calibrate(solved.camera,solved.report);
        QCOMPARE(sample.json["projection_surface"].toString(),QString("terrain"));
        const auto relief=sample.json["annotation_relief"].toObject();
        QCOMPARE(relief["points"].toObject().size(),scenario["point_ids"].toArray().size());
        QCOMPARE(relief["rims"].toObject().size(),scenario["rim_ids"].toArray().size());
    }

    auto task=makeTask();
    mn_task_cancel(task.get());
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,craters(demo,task.get()));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,recognize(demo,catalog,task.get()));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,atlas(geometry,256,task.get()));

    // Masking the centre or just one point along a rim must reject a
    // candidate even when most of the fitted ellipse still has strong edges.
    Project rings;
    rings.image=QImage(520,360,QImage::Format_RGBA8888);
    rings.image.fill(QColor(72,72,72));
    QPainter painter(&rings.image);
    painter.setPen(QPen(QColor(215,215,215),3));
    for (int x:{130,390}) painter.drawEllipse(QPoint(x,180),35,35);
    painter.end();
    const auto original=rings.image.copy();
    QCOMPARE(craters(rings,makeTask().get()).size(),2);
    for (int x:{130,165}) {
        QJsonObject exclusion{{"kind","paint"},{"points",QJsonArray{QJsonValue(QJsonArray{x,180})}},{"radius",8}};
        rings.json["recognition_mask"]=QJsonObject{{"enabled",true},{"operations",QJsonArray{exclusion}}};
        const auto circles=craters(rings,makeTask().get());
        QCOMPARE(circles.size(),1);
        QVERIFY(std::hypot(circles[0].x-390,circles[0].y-180)<5);
        QCOMPARE(rings.image,original);
    }

    // One cropped column forces nontrivial grayscale row padding. Test mirror detection,
    // mask coordinates and transform composition without reusing a saved registration.
    Project fresh;
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    fresh.image=atlas(geometry,1600).flipped(Qt::Horizontal).copy(0,0,1599,1600);
#else
    fresh.image=atlas(geometry,1600).mirrored(true,false).copy(0,0,1599,1600);
#endif
    fresh.json["utc"]=demo.json["utc"];
    QJsonObject stroke{{"kind","paint"},{"points",QJsonArray{QJsonValue(QJsonArray{500,750})}},{"radius",65}};
    fresh.json["recognition_mask"]=QJsonObject{{"enabled",true},{"operations",QJsonArray{stroke}}};
    auto registered=recognize(fresh,catalog,makeTask().get());
    QVERIFY(registered.report["mirrored"].toBool());
    QVERIFY(registered.report["matches"].toInt()>=24);
    QVERIFY(std::abs(registered.camera.m[0]+752.)<1.);
    QVERIFY(std::abs(registered.camera.m[2]-799.5)<1.);
    QVERIFY(std::abs(registered.camera.m[5]-799.5)<1.);
    QVERIFY(!fresh.camera);
    platform_parity::write(demo,catalog,fit,fresh,registered);

    // Local photographer inputs are intentionally absent from clean checkouts.
    auto folder=fixtures.absoluteFilePath("../../../..");
    const auto closeup=folder+"/2026-08-31-2137_7-Moon_lapl3_ap311(1).tif";
    if (QFileInfo::exists(closeup)) {
        auto large=Project::photo(closeup);
        large.json["crater_detection"]=QJsonObject{{"min_radius",200},{"max_radius",1300},{"sensitivity",100}};
        const auto candidates=craters(large,makeTask().get());
        QVERIFY(std::any_of(candidates.cbegin(),candidates.cend(),[](const MNCandidate &c){
            return c.x>1150 && c.x<1450 && c.y>450 && c.y<680 &&
                   c.major>500 && c.major<750 && c.minor>350 && c.minor<600;
        }));
        for (const auto &c:candidates) QVERIFY(c.x<=2100 || c.y<=600);
    }
    auto position=[&](const Camera &camera, const QString &name) {
        for (const auto &feature : catalog.features)
            if (feature.name==name) return camera.project(surface(feature.lat,feature.lon));
        return std::optional<QPointF>{};
    };
    if (QFileInfo::exists(folder+"/0804.jpg")) {
        auto alpine=Project::photo(folder+"/0804.jpg");
        alpine.json["utc"]="2026-08-04T21:32:00Z";
        auto pose=recognize(alpine,catalog,makeTask().get());
        auto valley=position(pose.camera,"Vallis Alpes");
        QVERIFY(valley && valley->x()>400 && valley->x()<1650 && valley->y()>500 && valley->y()<1650);
        QVERIFY(pose.report["image_inliers"].toInt()>=24);
        QVERIFY(pose.report["rms_px"].toDouble()<6);
    }
    if (QFileInfo::exists(folder+"/1001.jpg")) {
        auto full=Project::photo(folder+"/1001.jpg");
        full.json["utc"]="2026-10-01T15:00:00Z";
        auto pose=recognize(full,catalog,makeTask().get());
        QVERIFY(pose.report["image_inliers"].toInt()>=150);
        QVERIFY(pose.report["rms_px"].toDouble()<5);
        // Independent local relief-template peaks on the 6512 x 8412 photo.
        // The older limb-only pose missed these locations by 23-40 pixels.
        const auto craterNear=[&](const QString &name,QPointF expected) {
            auto p=position(pose.camera,name);
            return p && QLineF(*p,expected).length()<15;
        };
        QVERIFY(craterNear("Autolycus",{4521,1901}));
        QVERIFY(craterNear("Timocharis",{3606,2041}));
        QVERIFY(craterNear("Pytheas",{3065,2373}));
        QVERIFY(craterNear("Manilius",{4930,2933}));
    }
    if (QFileInfo::exists(folder+"/20261222.jpg")) {
        auto partial=Project::photo(folder+"/20261222.jpg");
        partial.json["utc"]="2026-12-22T15:00:00Z";
        auto pose=recognize(partial,catalog,makeTask().get());
        QVERIFY(pose.report["matches"].toInt()>200);
        QVERIFY(pose.report["coverage"].toDouble()>.65);
        QVERIFY(pose.report["rms_px"].toDouble()<6);
        QVERIFY(pose.report["refinement"].toObject()["validation_folds"].toArray().size()>=4);
        auto site=position(pose.camera,"Theophilus");
        QVERIFY(site && QLineF(*site,QPointF(5000,2635)).length()<16);
    }
}

inline void testLimbSeed(const moon::Project &demo, const moon::Catalog &catalog) {
    using namespace moon;
    // Neither sparse nor spatially concentrated correspondences can even propose a view.
    QVERIFY(demo.camera);
    std::array<double,80> clustered{};
    clustered.fill(700.);
    char error[1024]{};
    Camera proposal;
    for (int count : {20,40})
        QCOMPARE(mn_propose_view(demo.camera->g.data(),demo.camera->m.data(),clustered.data(),clustered.data(),
                                 count,1600,1400,proposal.g.data(),proposal.m.data(),error),0);

    auto path=QDir(QString::fromUtf8(MOON_FIXTURES)).absoluteFilePath("../../../../20250503.jpg");
    if (!QFileInfo::exists(path)) return;
    auto p=Project::photo(path);
    p.json["utc"]="2025-05-03T11:36:15Z";
    auto task=makeTask();
    const auto candidates=craters(p,task.get());
    for (const auto &site:{QPointF(409,350),QPointF(1166,463),QPointF(738,698),QPointF(1059,604)})
        QVERIFY(std::any_of(candidates.cbegin(),candidates.cend(),[&](const MNCandidate &c){
            return std::hypot(c.x-site.x(),c.y-site.y())<7;
        }));
    int colombo=0;
    for (const auto &c:candidates) if (c.method==1) {
        for (const auto &site:{QPointF(604,444),QPointF(563,473),QPointF(559,483),QPointF(381,382)})
            QVERIFY(std::hypot(c.x-site.x(),c.y-site.y())>=5);
        if (c.x>680 && c.x<705 && c.y>575 && c.y<595) ++colombo;
    }
    QCOMPARE(colombo,1);
    const auto &photo=p.pixels();
    const auto g=ephemeris(p);
    const auto ref=atlas(g,256,task.get());
    double edge[5]{}, evidence[2]{};
    QVERIFY(mn_limb(photo.constBits(),photo.width(),photo.height(),4,nullptr,task.get(),edge,error));
    QCOMPARE(mn_limb_pose(ref.constBits(),256,photo.constBits(),photo.width(),photo.height(),4,nullptr,g.data(),
                          edge,task.get(),proposal.m.data(),evidence,error),0);
    QCOMPARE(mn_limb_seed(ref.constBits(),256,photo.constBits(),photo.width(),photo.height(),4,nullptr,g.data(),
                          edge,task.get(),proposal.m.data(),evidence,error),2);
    QVERIFY(evidence[0]>=.35 && evidence[0]<.5 && evidence[1]>=.8);

    auto result=recognize(p,catalog,task.get());
    auto details=result.report["refinement"].toObject();
    QVERIFY(details["seed_albedo_correlation"].toDouble()>=.35);
    QVERIFY(details["validation_after_px"].toDouble()>0 && details["validation_after_px"].toDouble()<1.5);
    QVERIFY(details["validation_folds"].toArray().size()>=4);
    QVERIFY(result.report["image_inliers"].toInt()>=80);
    const QHash<QString,QPointF> sites{{"Pitiscus",{409,350}},{"Mutus",{332,295}},
        {"Rosenberger",{366,387}},{"Posidonius",{1166,463}},{"Langrenus",{738,698}},{"Macrobius",{1059,604}}};
    int checked=0;
    for (const auto &feature : catalog.features) {
        if (!sites.contains(feature.name)) continue;
        const auto pixel=result.camera.project(surface(feature.lat,feature.lon));
        QVERIFY2(pixel && QLineF(*pixel,sites[feature.name]).length()<8,qPrintable(feature.name));
        ++checked;
    }
    QCOMPARE(checked,sites.size());
}
