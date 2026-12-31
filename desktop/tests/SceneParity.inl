// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Scene.h"
#include "SceneMetrics.h"
#include "LabelFonts.h"
#include <QPainter>
#include <QPaintEngine>
#include <QPixmapCache>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <QtTest/QtTest>

inline void testSceneParity(const moon::Project &demo,const moon::Catalog &catalog) {
    using namespace moon;
    auto p=demo;
    p.image=QImage(640,480,QImage::Format_RGBA8888);
    p.image.fill(Qt::black);
    p.sourceImage={};
    p.json["labels"]=QJsonObject{};
    p.json["projection_surface"]="sphere";
    p.setStyle("kind","全部");
    p.setStyle("min_diameter",0);
    p.setStyle("max_labels",2);
    p.setStyle("language","英文");
    p.setStyle("illuminated_only",true);
    p.setStyle("map_light_threshold",109);
    p.setStyle("optimize_layout",true);
    p.setStyle("font_percent",4.);
    p.setStyle("font_step_percent",0.);
    p.setStyle("crater_outlines",true);
    p.setStyle("crater_outline_shape","ellipse");
    p.setStyle("art_style","standard");
    Camera camera;
    camera.g={1,0,0, 0,1,0, 0,0,1, 1,0,0, 384400};
    camera.m={1000,0,320,0,1000,240};
    p.camera=camera;
    auto sample=catalog;
    sample.features={{"A","Alpha",{},"Crater, craters",{},0,0,200}};
    // Just over 20% of the three rim rings are lit. Pooling with samples
    // from the dark floor or using the reduced map mask loses this crater.
    QPainter painter(&p.image);
    painter.setPen(QPen(QColor(255,50,30),4));
    painter.drawArc(QRectF(262,182,116,116),0,255*16);
    painter.end();
    Scene scene;
    scene.rebuild(p,sample);
    QCOMPARE(scene.labels.size(),1);
    const auto a=scene.labels.front();
    QCOMPARE(a.lightScore,109.);
    QVERIFY(a.visible && !a.rim.isEmpty());
    p.setStyle("map_light_threshold",110);
    scene.refresh(p);
    QVERIFY(!scene.labels.front().visible);
    QCOMPARE(scene.labels.front().position,a.position);
    QVERIFY(scene.labels.front().caption==a.caption);
    p.setStyle("illuminated_only",false);
    scene.refresh(p);
    QVERIFY(scene.labels.front().visible);

    // An editable feature group must carry its own rim, leader and caption.
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto file=temp.filePath("placement.svg");
    scene.exportSvg(file);
    QXmlStreamReader xml(readFile(file));
    bool rim=false,line=false,text=false;
    int depth=0;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement()) {
            if (depth || xml.attributes().value("id")==u"feature-A") ++depth;
            if (!depth) continue;
            const auto cls=xml.attributes().value("class").toString();
            rim |= cls=="crater-outline";
            line |= cls=="leader";
            text |= cls=="caption";
        } else if (xml.isEndElement() && depth) --depth;
    }
    QVERIFY(!xml.hasError() && rim && line && text);

    // Record the real pixmap identity at the paint-engine boundary. Equal
    // output pixels alone would also pass after a costly rerasterization.
    struct Capture : QPaintEngine {
        Capture() : QPaintEngine(AllFeatures) {}
        qint64 key=0;
        QSize size;
        Type type() const override { return User; }
        bool begin(QPaintDevice *) override { return true; }
        bool end() override { return true; }
        void updateState(const QPaintEngineState &) override {}
        void drawPath(const QPainterPath &) override {}
        // The default integer and floating-point polygon fallbacks call
        // each other when the engine implements neither overload.
        void drawPolygon(const QPoint *,int,PolygonDrawMode) override {}
        void drawPolygon(const QPointF *,int,PolygonDrawMode) override {}
        void drawImage(const QRectF &,const QImage &,const QRectF &,Qt::ImageConversionFlags) override {}
        void drawPixmap(const QRectF &,const QPixmap &pixmap,const QRectF &) override {
            key=pixmap.cacheKey();
            size=pixmap.size();
        }
    };
    struct Probe : QImage {
        Probe() : QImage(256,256,QImage::Format_ARGB32_Premultiplied) {}
        mutable Capture capture;
        QPaintEngine *paintEngine() const override { return &capture; }
    } probe;
    auto preview=[&](double zoom) {
        probe.capture.key=0;
        QPainter painter(&probe);
        painter.translate(128,128);
        painter.scale(zoom,zoom);
        painter.translate(-a.bounds.center());
        scene.paint(painter);
        return probe.capture.key;
    };
    const int budget=QPixmapCache::cacheLimit();
    const auto capped=preview(64);
    QVERIFY(capped!=0);
    const auto size=probe.capture.size;
    QVERIFY((size.width()-1)*(size.height()-1)<=1000000);
    QCOMPARE(preview(64),capped);
    QCOMPARE(preview(96),capped);
    const auto normal=preview(1);
    QVERIFY(normal!=0 && normal!=capped);
    QVERIFY(probe.capture.size.width()<size.width());
    QCOMPARE(QPixmapCache::cacheLimit(),budget);

    // A type change can reuse the observed brightness. A new camera scale
    // or revised catalogue diameter changes the sampled ring despite an
    // identical feature ID, center and photo. Neither can reuse that value.
    auto reflow=p;
    reflow.setStyle("font_percent",3.);
    reflow.setStyle("illuminated_only",true);
    reflow.setStyle("map_light_threshold",109);
    scene.rebuild(reflow,sample);
    QCOMPARE(scene.labels.front().lightScore,109.);
    QVERIFY(scene.labels.front().visible);
    const auto warm=scene.labels.front();
    QVERIFY(!warm.leader.isNull());
    const auto radiusAtLeader=QLineF(warm.anchor,warm.leader.p1()).length();
    QVERIFY(radiusAtLeader>56 && radiusAtLeader<60);
    reflow.camera->m[0]=reflow.camera->m[4]=100;
    scene.rebuild(reflow,sample);
    QCOMPARE(scene.labels.front().anchor,warm.anchor);
    QCOMPARE(scene.labels.front().lightScore,0.);
    QVERIFY(!scene.labels.front().visible);
    reflow.camera=p.camera;
    scene.rebuild(reflow,sample);
    QCOMPARE(scene.labels.front().position,warm.position);
    QCOMPARE(scene.labels.front().leader,warm.leader);
    QCOMPARE(scene.labels.front().lightScore,warm.lightScore);
    auto revised=sample;
    revised.features.front().diameter=20;
    scene.rebuild(reflow,revised);
    QCOMPARE(scene.labels.front().anchor,warm.anchor);
    QCOMPARE(scene.labels.front().lightScore,0.);
    scene.rebuild(reflow,sample);
    QCOMPARE(scene.labels.front().lightScore,warm.lightScore);
    // ICC-corrected display pixels can stay unchanged while the original
    // source used for ranking and illumination is replaced or repainted.
    reflow.sourceImage=reflow.image.copy();
    reflow.sourceImage.fill(QColor(41,41,41));
    scene.rebuild(reflow,sample);
    QCOMPARE(scene.labels.front().lightScore,41.);
    reflow.sourceImage.fill(QColor(182,182,182));
    scene.rebuild(reflow,sample);
    QCOMPARE(scene.labels.front().lightScore,182.);
    QVERIFY(scene.labels.front().visible);

    // The same two craters exchange rank when the high-contrast edge moves
    // to the other side of an otherwise identical image.
    reflow.sourceImage={};
    reflow.setStyle("max_labels",1);
    reflow.setStyle("optimize_layout",false);
    reflow.setStyle("illuminated_only",false);
    revised.features={{"L","West",{},"Crater, craters",{},0,-8,100},
                      {"R","East",{},"Crater, craters",{},0, 8,100}};
    for (bool right : {false,true}) {
        reflow.image.fill(Qt::black);
        QPainter stripe(&reflow.image);
        stripe.fillRect(right ? 460 : 0,0,180,480,Qt::white);
        stripe.end();
        scene.rebuild(reflow,revised);
        QCOMPARE(scene.labels.size(),1);
        QCOMPARE(scene.labels.front().id,right ? QString("R") : QString("L"));
    }

    // A pin covers the next candidate's center. The reserve fills the free
    // slot, until the user explicitly prioritizes the omitted candidate.
    p.image.fill(Qt::white);
    sample.features.append({"B","Beta",{},"Crater, craters",{},0,0,100});
    sample.features.append({"C","Gamma",{},"Crater, craters",{},0,7,40});
    p.edit("A","position",pair({318,230}));
    scene.rebuild(p,sample);
    QCOMPARE(scene.labels.size(),3);
    QCOMPARE(scene.labels.at(0).id,QString("A"));
    QVERIFY(scene.labels.at(0).manual && scene.labels.at(0).visible);
    QCOMPARE(scene.labels.at(0).position,QPointF(318,230));
    QCOMPARE(scene.labels.at(1).id,QString("B"));
    QVERIFY(!scene.labels.at(1).placed && !scene.labels.at(1).hidden);
    QVERIFY(!scene.labels.at(1).caption && scene.labels.at(1).rim.isEmpty());
    QCOMPARE(scene.labels.at(2).id,QString("C"));
    QVERIFY(scene.labels.at(2).visible);
    p.edit("B","force",true);
    scene.rebuild(p,sample);
    QCOMPARE(scene.labels.size(),2);
    QVERIFY(scene.labels.at(0).visible && scene.labels.at(1).visible);
    QCOMPARE(scene.labels.at(1).id,QString("B"));
    p.edit("B","hidden",true);
    scene.rebuild(p,sample);
    QCOMPARE(scene.labels.size(),3);
    QVERIFY(scene.labels.at(1).hidden && scene.labels.at(2).visible);
    p.setStyle("optimize_layout",false);
    scene.rebuild(p,sample);
    const auto &last=scene.labels.back();
    QVERIFY(qAbs(last.bounds.left()-(last.anchor.x()+40*1000./(2*radius)+8))<1e-6);
    QVERIFY(qAbs(last.bounds.center().y()-last.anchor.y())<1e-6);

    // Newly traced crests and a legacy terrain fit's reference heights travel
    // with the project. The calibrated camera and user edits stay untouched.
    const auto *copernicus=catalog.find("1296");
    QVERIFY(copernicus);
    sample.features={*copernicus};
    const auto model=camera.model(surface(copernicus->lat,copernicus->lon));
    QVERIFY(model);
    camera.m[2]=320-1000*model->x();
    camera.m[5]=240-1000*model->y();
    p.camera=camera;
    p.setStyle("crater_outline_shape","terrain");
    const auto edits=p.edits();
    for (const auto surfaceName : {"sphere","terrain"}) {
        p.json["projection_surface"]=surfaceName;
        p.json["annotation_relief"]=QJsonObject{};
        p.json["terrain_rims"]=QJsonObject{};
        scene.rebuild(p,sample);
        scene.saveRims(p);
        const auto rims=p.json["terrain_rims"].toObject();
        const auto path=rims[copernicus->id].toObject()["coordinates"].toArray();
        QCOMPARE(path.size(),129);
        QCOMPARE(path.first(),path.last());
        if (p.json["projection_surface"]=="sphere") {
            for (auto v : path) QCOMPARE(v.toArray()[2].toDouble(),0.);
        } else {
            const auto snapshot=p.json["annotation_relief"].toObject();
            QVERIFY(snapshot["points"].toObject().contains(copernicus->id));
            QVERIFY(snapshot["rims"].toObject().contains(copernicus->id));
        }
        QVERIFY(p.camera->m==camera.m && p.camera->g==camera.g);
        QCOMPARE(p.edits(),edits);
        const auto first=scene.labels.front();
        scene.rebuild(p,sample);
        scene.saveRims(p);
        QCOMPARE(p.json["terrain_rims"].toObject(),rims);
        const auto restored=scene.labels.front();
        QCOMPARE(restored.id,first.id);
        QCOMPARE(restored.position,first.position);
        QCOMPARE(restored.anchor,first.anchor);
        QCOMPARE(restored.leader,first.leader);
        QCOMPARE(restored.bounds,first.bounds);
        QCOMPARE(restored.lightScore,first.lightScore);
    }

    // The regional caption spans exactly 14 em including tracking. A 385 px
    // extent therefore fits 27.5 px, rounded to the even size of 28 px.
    p.image=QImage(1100,1100,QImage::Format_RGBA8888);
    p.image.fill(Qt::white);
    p.json["projection_surface"]="sphere";
    p.setStyle("language","双语");
    p.setStyle("font_percent",7.);
    p.setStyle("art_style","inkwash");
    camera.m={1000,0,550,0,1000,550};
    p.camera=camera;
    sample.features={{"D","Lacus Felicitatis","福湖","Lacus, lacūs",{},0,0,98}};
    scene.rebuild(p,sample);
    QCOMPARE(scene.labels.size(),1);
    QCOMPARE(scene.labels.front().fontSize,28);

    // Measure from the bundled font tables, never hinted system metrics.
    for (bool serif : {false,true}) for (bool bold : {false,true}) {
        QCOMPARE(labelAdvance("月",37,serif,bold),37.);
        QCOMPARE(labelAdvance("A\u0308",37,serif,bold),labelAdvance("Ä",37,serif,bold));
        const auto box=labelInkBounds("月 · Tycho",37,serif,bold);
        const auto path=labelPath("月 · Tycho",37,serif,bold);
        QVERIFY(!path.isEmpty() && box.isValid());
        QVERIFY(box.adjusted(-1,-1,1,1).contains(path.boundingRect()));
        // The bundled Czech and Croatian names use both translated and
        // rescaled accent components. The mark must sit over the base
        // letter and preserve the decomposed spelling's exact contour.
        for (const auto &letter : {QString("Ć"),QString("č"),QString("ř"),QString("Š")}) {
            const auto parts=letter.normalized(QString::NormalizationForm_D);
            const auto composite=labelPath(letter,100,serif,bold);
            const auto plain=labelPath(parts.left(1),100,serif,bold);
            QVERIFY(!plain.isEmpty());
            QVERIFY(composite.boundingRect().top()<plain.boundingRect().top());
            QCOMPARE(labelPath(parts,100,serif,bold),composite);
        }
        QCOMPARE(labelInkBounds(" 月",37,serif,bold),
                 labelInkBounds("月",37,serif,bold).translated(labelAdvance(" ",37,serif,bold),0));
    }

    // Keep symmetric leader choices, mixed-language baselines and manual
    // positions unchanged across last-bit projection differences. The SVG
    // also carries only its used bundled fonts and editable Unicode text.
    p.image=QImage(640,480,QImage::Format_RGBA8888);
    p.image.fill(Qt::white);
    p.json["labels"]=QJsonObject{};
    p.json["terrain_rims"]=QJsonObject{};
    p.setStyle("max_labels",12);
    p.setStyle("min_diameter",0);
    p.setStyle("font_percent",3.5);
    p.setStyle("font_family","");
    p.setStyle("crater_outline_shape","ellipse");
    p.setStyle("optimize_layout",true);
    camera.m={1000,0,320,0,1000,240};
    p.camera=camera;
    sample.features.clear();
    for (int i=0;i<24;++i)
        sample.features.append({QString::number(i),QString("Rim %1").arg(i),"环形山",
                                "Crater, craters",{},(i/6-1.5)*5,(i%6-2.5)*4,62.});
    sample.features.append({"D","Mare Imbrium","雨海","Mare, maria",{},0,0,950});
    const QPointF pinned(41.123456789,70.987654321);
    p.edit("0","position",pair(pinned));
    p.edit("0","text","A\u0308 · 手工");
    p.edit("D","force",true);
    auto compareLabels=[](const QList<Label> &left,const QList<Label> &right) {
        QCOMPARE(left.size(),right.size());
        for (int i=0;i<left.size();++i) {
            const auto &a=left[i], &b=right[i];
            QCOMPARE(a.id,b.id);
            QCOMPARE(a.placed,b.placed);
            QCOMPARE(a.visible,b.visible);
            QCOMPARE(a.fontSize,b.fontSize);
            QCOMPARE(a.anchor,b.anchor);
            QCOMPARE(a.position,b.position);
            QCOMPARE(a.bounds,b.bounds);
            QCOMPARE(a.leader,b.leader);
            QCOMPARE(a.curved,b.curved);
        }
    };
    for (const auto theme : {"standard","manuscript","redalert"}) {
        p.setStyle("art_style",theme);
        p.setStyle("language",theme==QStringLiteral("manuscript") ? "双语（繁体）" : "双语");
        scene.rebuild(p,sample);
        const auto labels=scene.labels;
        QVERIFY(labels.size()>5);
        QVERIFY(std::any_of(labels.cbegin(),labels.cend(),[&](const Label &l){
            return l.manual && l.visible && l.id=="0" && l.position==pinned;
        }));
        scene.exportSvg(file);
        const auto original=readFile(file);
        QVERIFY(original.contains("@font-face") && original.contains("data:font/ttf;base64,"));
        const auto first=original.indexOf("<g id=\"annotations\">");
        QVERIFY(first>=0);
        auto changed=p;
        changed.camera->g[1]+=2e-11;
        changed.camera->g[3]-=2e-11;
        changed.camera->m[2]+=1e-8;
        changed.camera->m[4]-=1e-8;
        scene.rebuild(changed,sample);
        compareLabels(labels,scene.labels);
        scene.exportSvg(file);
        const auto second=readFile(file);
        const auto start=second.indexOf("<g id=\"annotations\">");
        QVERIFY(start>=0);
        QCOMPARE(second.sliced(start),original.sliced(first));
        if (theme!=QStringLiteral("standard")) continue;
        const auto installed=QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
        for (const auto &name : {installed,QStringLiteral("Unavailable Test Font 4203")}) {
            changed.setStyle("font_family",name);
            scene.rebuild(changed,sample);
            compareLabels(labels,scene.labels);
            scene.exportSvg(file);
            const auto svg=readFile(file);
            QVERIFY(svg.contains("MoonLabeler Sans"));
            QVERIFY(svg.contains(name.toUtf8()));
        }
    }
}
