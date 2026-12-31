// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Project.h"
#include "StableNumerics.hpp"
#include <QDir>
#include <QJsonDocument>
#include <QPainter>
#include <QRandomGenerator>
#include <QtTest/QtTest>
#include <memory>
#include <cstring>

inline void testRegistrationNumerics(const moon::Project &demo,const moon::Catalog &catalog) {
    using namespace moon;
    for (int i=-512; i<=512; ++i) {
        const double x=i/512.;
        const double t=x*720*degree;
        double s,c;
        mn::stable::sincos(t,s,c);
        QVERIFY(std::abs(s-std::sin(t))<5e-16);
        QVERIFY(std::abs(c-std::cos(t))<5e-16);
        QVERIFY(std::abs(mn::stable::atan2(s,c)-std::atan2(s,c))<1e-15);
        QVERIFY(std::abs(mn::stable::atan(t)-std::atan(t))<5e-16);
        QVERIFY(std::abs(mn::stable::asin(x)-std::asin(x))<5e-16);
    }
    // A measured conic from 0807.jpg. One ULP here changed the exported
    // crater center after rotation back into photograph coordinates.
    const double slope=.30319265056738737/(1.-.76922281571419227);
    QVERIFY(mn::stable::atan(slope)/2 == .46009647188831199);
    const auto [s1,s2,axis]=mn::stable::ellipse(8.,6.,.5,.25,1.,0.);
    QVERIFY(s1==24. && s2==16. && axis==90.);
    const auto circle=mn::stable::ellipse(4.,4.,.5,.5,0.,1.);
    QVERIFY(circle.major==8. && circle.minor==8. && circle.angle==0.);
    Project atSite=demo;
    atSite.json["utc"]="2026-10-26T21:00:00.123+08:00";
    atSite.json["observer"]=QJsonObject{{"latitude",31.23},{"longitude",121.47}};
    const auto g=ephemeris(atSite);
    atSite.json["utc"]="2026-10-26T13:00:00.123Z";
    const auto same=ephemeris(atSite);
    QVERIFY(std::memcmp(g.data(),same.data(),sizeof(double)*g.size())==0);
    for (int i=0;i<12;++i) QVERIFY(g[i]==mn::stable::direction(g[i]));
    QVERIFY(g[12]==mn::stable::distanceKm(g[12]));

    // The same controls in a different order must fit exactly the same
    // camera. Diagnostics retain the user's original order in each case.
    Project reversed=demo;
    QJsonArray anchors;
    for (const auto &a:demo.anchors()) anchors.prepend(a);
    reversed.json["anchors"]=anchors;
    const auto forward=manual(demo,catalog), backward=manual(reversed,catalog);
    QVERIFY(std::memcmp(forward.camera.m.data(),backward.camera.m.data(),6*sizeof(double))==0);
    QVERIFY(forward.report["rms"].toDouble()==backward.report["rms"].toDouble());
    for (const auto *key:{"residuals","checks"}) {
        const auto a=forward.report[key].toArray(), b=backward.report[key].toArray();
        QCOMPARE(a.size(),b.size());
        for (qsizetype i=0;i<a.size();++i) QCOMPARE(a.at(i),b.at(b.size()-1-i));
    }

    // Known mirrored transform with one misidentified point. Leaving out
    // that control restores a zero-residual model, including its translation.
    double source[]={0,-.5, 1,-1, 2,0, -2,2, -1,1, 0,-1.5};
    double target[12];
    for (int i=0;i<6;++i) {
        const auto x=source[2*i],y=source[2*i+1];
        target[2*i]=8192.-7.25*x+3.5*y;
        target[2*i+1]=4096.+3.5*x+7.25*y;
    }
    Matrix matrix{};
    double rms=0,residuals[6],checks[6];
    int suspect=-1;
    char error[1024]{};
    auto fit=[&] {
        return mn_fit_similarity(source,target,6,-1,matrix.data(),&rms,residuals,checks,&suspect,error);
    };
    QVERIFY2(fit(),error);
    const Matrix expected{-7.25,3.5,8192.,3.5,7.25,4096.};
    QVERIFY(matrix==expected);
    QVERIFY(rms==0.);
    target[10]+=20.;
    QVERIFY2(fit(),error);
    QCOMPARE(suspect,5);
    QVERIFY(std::abs(checks[5]-20.)<1e-10);
}

inline void testRegistrationParity(const moon::Project &demo,const moon::Catalog &catalog) {
    using namespace moon;
    testRegistrationNumerics(demo,catalog);
    auto task=makeTask();
    auto rectangle=[](int x,int y,int w,int h) {
        const QJsonArray vertices{QJsonArray{x,y},QJsonArray{x+w,y},QJsonArray{x+w,y+h},QJsonArray{x,y+h}};
        const QJsonObject op{{"kind","polygon"},{"points",vertices}};
        return QJsonObject{{"enabled",true},{"operations",QJsonArray{op}}};
    };

    // Two moon-like disks. The larger, brighter contaminant is fully masked.
    // Ranking contours before applying the exclusion would discard the Moon.
    Project field;
    field.image=QImage(761,440,QImage::Format_RGBA8888);
    field.image.fill(Qt::black);
    QPainter painter(&field.image);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    painter.drawEllipse(QPoint(190,220),182,182);
    painter.setBrush(QColor(135,135,135));
    painter.drawEllipse(QPoint(575,220),160,160);
    painter.end();
    field.json["recognition_mask"]=rectangle(0,0,380,440);
    const auto mask=field.mask();
    QByteArray packed;
    for (int y=0;y<mask.height();++y)
        packed.append(reinterpret_cast<const char *>(mask.constScanLine(y)),mask.width());
    double edge[5]{};
    char error[1024]{};
    QVERIFY2(mn_limb(field.image.constBits(),761,440,4,reinterpret_cast<const uchar *>(packed.constData()),
                     task.get(),edge,error),error);
    QVERIFY(std::hypot(edge[0]-575,edge[1]-220)<2 && std::abs(edge[2]-160)<2);

    // A partial arc with deterministic edge outliers. Changing the RANSAC
    // random stream changes which points enter the final least-squares fit.
    constexpr int size=480;
    QImage arc(size,size,QImage::Format_RGBA8888);
    arc.fill(Qt::black);
    for (int y=0;y<size;++y) {
        auto *row=arc.scanLine(y);
        for (int x=0;x<size;++x) {
            const int a=x-236,b=y-238,r=217+((x*17+y*7)%503<45 ? 2 : 0);
            if (a*a+b*b<=r*r && a+80>b/4) row[4*x]=row[4*x+1]=row[4*x+2]=175;
        }
    }
    QVERIFY2(mn_limb(arc.constBits(),size,size,4,nullptr,task.get(),edge,error),error);
    QCOMPARE(int(edge[4]),805);
    QVERIFY(std::hypot(edge[0]-236.14069,edge[1]-237.96131)<.001);
    QVERIFY(std::abs(edge[2]-216.63988)<.001);

    // Search the viewport but keep original image coordinates and determine
    // the lunar footprint from the complete photograph, excluding a sky inset.
    Project rings;
    rings.image=QImage(900,480,QImage::Format_RGBA8888);
    rings.image.fill(Qt::black);
    painter.begin(&rings.image);
    painter.fillRect(5,5,685,470,QColor(72,72,72));
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(215,215,215),3));
    for (int x:{120,500,800}) painter.drawEllipse(QPoint(x,225),35,35);
    painter.end();
    const auto original=rings.image.copy();
    auto local=craters(rings,task.get(),QRectF(350.5,100.5,280,260));
    QCOMPARE(local.size(),1);
    QVERIFY(std::hypot(local.first().x-500,local.first().y-225)<5);
    QVERIFY(craters(rings,task.get(),QRectF(700,100,200,250)).isEmpty());
    rings.json["recognition_mask"]=rectangle(475,180,70,90);
    QVERIFY(craters(rings,task.get(),QRectF(350,100,280,260)).isEmpty());
    QCOMPARE(rings.image,original);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,craters(rings,task.get(),QRectF(30,20,18,50)));

    // Ignore a row of small glyphs around a padded Moon, but never a second
    // substantial object or an interior overlay of the same size.
    QImage padded(1600,1000,QImage::Format_RGBA8888);
    padded.fill(Qt::black);
    painter.begin(&padded);
    painter.setBrush(Qt::white);
    painter.setPen(Qt::NoPen);
    painter.drawEllipse(QPoint(870,475),145,145);
    painter.end();
    int region[4]{},captioned[4]{};
    QVERIFY(mn_compact_field(padded.constBits(),1600,1000,4,nullptr,region));
    for (const int y:{40,310}) {
        auto marked=padded.copy();
        painter.begin(&marked);
        for (int x=30;x<=480;x+=35) painter.fillRect(x,y,20,30,Qt::white);
        painter.end();
        QCOMPARE(mn_compact_field(marked.constBits(),1600,1000,4,nullptr,captioned),y==40 ? 1 : 0);
        if (y==40) for (int i=0;i<4;++i) QCOMPARE(captioned[i],region[i]);
    }
    painter.begin(&padded);
    painter.fillRect(80,50,120,50,Qt::white);
    painter.end();
    QVERIFY(!mn_compact_field(padded.constBits(),1600,1000,4,nullptr,captioned));

    // A symmetric image supports both handednesses. A single central point
    // cannot break the tie. Retrieve both for independent dense validation.
    QImage texture(440,400,QImage::Format_RGBA8888);
    QByteArray grayTile(440*400,Qt::Uninitialized);
    QRandomGenerator rng(314);
    for (int y=0;y<texture.height();++y) {
        auto *pixels=reinterpret_cast<quint32 *>(texture.scanLine(y));
        for (int x=0;x<220;++x) {
            const auto g=rng.bounded(256);
            pixels[x]=pixels[439-x]=qRgba(g,g,g,255);
            grayTile[440*y+x]=grayTile[440*y+439-x]=char(g);
        }
    }
    std::unique_ptr<MNPrepared,decltype(&mn_prepared_destroy)> prepared(
        mn_prepare_photo(texture.constBits(),440,400,4,nullptr,.01,task.get(),error),mn_prepared_destroy);
    QVERIFY2(prepared,error);
    struct Match : MNMatch { Match():MNMatch{}{} ~Match(){mn_match_destroy(this);} } best,other;
    QCOMPARE(mn_match_prepared(texture.constBits(),440,400,4,prepared.get(),.8,.25,task.get(),
                              &best,&other,error),2);
    QVERIFY(best.count>=24 && other.count>=24);
    QVERIFY(best.mirrored!=other.mirrored);
    QVERIFY(best.coverage>=.1 && other.coverage>=.1);
    // Single-channel terrain tiles must preserve both poses and the exact
    // correspondence order used by RANSAC, including rejected descriptors.
    Match packedBest,packedOther;
    QCOMPARE(mn_match_prepared(reinterpret_cast<const uchar *>(grayTile.constData()),440,400,1,
                              prepared.get(),.8,.25,task.get(),&packedBest,&packedOther,error),2);
    auto sameMatches=[](const MNMatch &a,const MNMatch &b) {
        QCOMPARE(a.mirrored,b.mirrored);
        QCOMPARE(a.count,b.count);
        QCOMPARE(a.matches,b.matches);
        QVERIFY(a.rms==b.rms && a.coverage==b.coverage);
        QVERIFY(std::memcmp(a.matrix,b.matrix,sizeof(a.matrix))==0);
        QVERIFY(std::memcmp(a.source,b.source,2*a.count*sizeof(double))==0);
        QVERIFY(std::memcmp(a.target,b.target,2*a.count*sizeof(double))==0);
        QVERIFY(std::memcmp(a.source_matches,b.source_matches,2*a.matches*sizeof(double))==0);
        QVERIFY(std::memcmp(a.target_matches,b.target_matches,2*a.matches*sizeof(double))==0);
    };
    sameMatches(best,packedBest);
    sameMatches(other,packedOther);
    auto invalid=demo;
    auto anchor=demo.anchors().first().toObject();
    anchor["pixel"]=QJsonArray{-1,100};
    anchor["source"]="manual";
    anchor["enabled"]=true;
    invalid.json["anchors"]=QJsonArray{anchor};
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,recognize(invalid,catalog,task.get()));

    const QDir fixtures(QString::fromUtf8(MOON_FIXTURES));
    const QDir photos(fixtures.absoluteFilePath("../../../.."));
    const auto phones=QJsonDocument::fromJson(readFile(fixtures.filePath("eyepiece-python-oracle.json")))
                          .object()["cases"].toArray();
    const auto edgeFit=QJsonDocument::fromJson(readFile(fixtures.filePath("eyepiece-edge-python.json"))).object();
    QVERIFY(phones.size()>=3);
    QVERIFY(!edgeFit.isEmpty());
    for (const auto &entry:phones) {
        const auto fixture=entry.toObject();
        const auto path=photos.filePath(fixture["photo"].toString());
        if (!QFileInfo::exists(path)) continue;
        auto phone=Project::photo(path);
        phone.json["utc"]=fixture["utc"];
        const auto solution=recognize(phone,catalog,task.get());
        const auto details=solution.report["refinement"].toObject();
        const auto folds=details["validation_folds"].toArray();
        QVERIFY(solution.camera.k>0);
        QVERIFY(solution.report["image_inliers"].toInt()>=140);
        QVERIFY(solution.report["rms_px"].toDouble()<2.);
        QCOMPARE(solution.report["method"].toString().contains("rigid-aligned rematch"),
                 fixture["method"].toString().contains("rigid-aligned rematch"));
        QVERIFY(details["limb_p95_px"].toDouble()<fixture["limbP95"].toDouble()+1.);
        QVERIFY(details["limb_arc_deg"].toDouble()>=120);
        QVERIFY(folds.size()>=4);
        for (const auto &fold:folds) QVERIFY(fold.toObject()["within_4px"].toDouble()>=.8);
        // The desktop ships with LOLA. Use Python's terrain-corrected
        // landmarks when available, including the polar crater Moretus.
        if (fixture["utc"].toString()==edgeFit["geometry"].toObject()["utc"].toString()) {
            const auto correction=details["edge_refinement"].toObject();
            QCOMPARE(correction["status"].toString(),QStringLiteral("accepted"));
            QVERIFY(correction["limb_validation_points"].toInt()>=100);
            const auto features=edgeFit["features"].toArray();
            QVERIFY(features.size()>=5);
            for (const auto &feature:features) {
                const auto f=feature.toObject();
                const auto p=solution.camera.project(surface(f["lat"].toDouble(),f["lon"].toDouble()));
                QVERIFY(p);
                const auto delta=*p-point(f["photo"]);
                QVERIFY2(mn::stable::hypot(delta.x(),delta.y())<2.5,qPrintable(f["name"].toString()));
            }
            continue;
        }
        // The method name alone does not bound errors away from the matches.
        QList<double> offsets;
        for (const auto &sample:fixture["probes"].toArray()) {
            const auto probe=sample.toArray();
            QCOMPARE(probe.size(),4);
            const auto p=solution.camera.project(surface(probe[0].toDouble(),probe[1].toDouble()));
            QVERIFY(p);
            offsets.append(mn::stable::hypot(p->x()-probe[2].toDouble(),p->y()-probe[3].toDouble()));
        }
        QVERIFY(!offsets.isEmpty());
        std::sort(offsets.begin(),offsets.end());
        QVERIFY2(offsets[(offsets.size()-1)*95/100]<3.,qPrintable(path));
    }
    const auto dwarf=photos.filePath("DWARF_RAW_TELE_Moon_EXP_0.005_GAIN_0_2025-01-12-00-38-40-435_lapl2_ap65_pi.tif");
    if (QFileInfo::exists(dwarf)) {
        auto photo=Project::photo(dwarf);
        photo.json["utc"]="2025-01-11T16:38:40.435Z";
        const auto solution=recognize(photo,catalog,task.get());
        QVERIFY(solution.report["method"].toString().contains("compact lunar field"));
        QVERIFY(solution.report["image_inliers"].toInt()>300);
        QVERIFY(solution.report["rms_px"].toDouble()<1.5);
        QVERIFY(std::hypot(solution.camera.m[2]-1813,solution.camera.m[5]-1090)<4);
        QVERIFY(std::abs(solution.camera.zoom()-348)<4);
    }

    const auto path=photos.filePath("0804-2.jpg");
    if (!QFileInfo::exists(path)) return;
    auto photo=Project::photo(path);
    photo.json["utc"]="2026-08-04T21:30:00Z";
    const auto it=std::find_if(catalog.features.cbegin(),catalog.features.cend(),
                               [](const auto &f){return f.name=="Hadley C";});
    QVERIFY(it!=catalog.features.cend());
    const QJsonObject known{{"id",it->id},{"pixel",QJsonArray{918.,881.}},{"enabled",true},{"source","manual"}};
    photo.json["anchors"]=QJsonArray{known};
    const QList<MNCandidate> reviewed{{918.,881.,29.,29.,0.,0.,0.,0.,4}};
    QList<MNCandidate> measured;
    const auto result=recognize(photo,catalog,task.get(),reviewed,&measured);
    const auto points=result.report["reference_points"].toObject();
    QCOMPARE(points["reference_ids"].toArray(),QJsonArray{it->id});
    QVERIFY(points["reference_errors_px"].toArray().first().toDouble()<24);
    QVERIFY(points["search_width_km"].toInt()>0);
    QCOMPARE(result.report["candidate_count"].toInt(),int(measured.size()));
    QCOMPARE(photo.anchors(),QJsonArray{known});
    QVERIFY(!photo.camera);
}
