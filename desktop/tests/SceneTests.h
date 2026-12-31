// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Scene.h"
#include <QColorSpace>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <QtTest/QtTest>

inline void testScene(const moon::Project &demo, const moon::Catalog &catalog) {
    using namespace moon;
    QTemporaryDir files;
    QVERIFY(files.isValid());
    const auto png = files.filePath("月面.png");
    const auto svg = files.filePath("月面.svg");
    auto project = demo;
    Scene scene;
    project.setStyle("illuminated_only",false);
    scene.rebuild(project,catalog);
    QList<QRectF> boxes;
    for (const auto &label : std::as_const(scene.labels)) {
        if (!label.visible) continue;
        QVERIFY(label.placed && !label.hidden);
        QVERIFY(label.bounds.isValid());
        QVERIFY(QRectF(project.image.rect()).contains(label.bounds));
        for (const auto &box : boxes) QVERIFY(!box.intersects(label.bounds));
        boxes << label.bounds;
        QCOMPARE(scene.hit(label.bounds.center()),label.id);
    }
    QVERIFY(boxes.size()>5 && boxes.size()<=22);
    const auto first = scene.labels.front().id;
    const QString edited = "手工 <A&B> · A\u0308";
    const QPointF location(210,130);
    project.edit(first,"text",edited);
    project.edit(first,"position",pair(location));
    project.setStyle("max_labels",1);
    project.image.fill(QColor(96,96,96));
    project.sourceImage = {};
    project.setStyle("map_light_threshold",64);
    project.setStyle("illuminated_only",true);
    scene.rebuild(project,catalog);
    QCOMPARE(scene.labels.size(),1);
    const auto original = scene.labels.front();
    QCOMPARE(original.id,first);
    QCOMPARE(original.text,edited);
    QCOMPARE(original.position,location);
    QVERIFY(original.visible && original.manual);
    auto changed = location+QPointF(25,25);
    scene.move(first,changed);
    project.edit(first,"position",pair(changed));
    project.setStyle("label_opacity",.4);
    project.setStyle("map_light_threshold",150);
    scene.refresh(project);
    const auto dim = scene.labels.front();
    QVERIFY(!dim.visible && !dim.hidden && dim.placed);
    QCOMPARE(dim.position,changed);
    QCOMPARE(dim.fontSize,original.fontSize);
    QVERIFY(dim.caption==original.caption);
    QVERIFY(scene.hit(dim.bounds.center()).isEmpty());
    scene.exportPng(png);
    scene.exportSvg(svg);
    const QImage unlabelled(png);
    QVERIFY(unlabelled.convertToFormat(QImage::Format_RGB32)==scene.map.base().convertToFormat(QImage::Format_RGB32));
    QVERIFY(!readFile(svg).contains("data-feature="));

    project.setStyle("illuminated_only",false);
    scene.refresh(project);
    const auto visible = scene.labels.front();
    QVERIFY(visible.visible && visible.caption==original.caption);
    QCOMPARE(visible.position,changed);
    QCOMPARE(visible.anchor,original.anchor);
    QCOMPARE(scene.hit(visible.bounds.center()),first);
    scene.exportPng(png);
    scene.exportSvg(svg);
    const QImage labelled(png);
    QCOMPARE(labelled.size(),project.image.size());
    QCOMPARE(labelled.colorSpace(),QColorSpace(QColorSpace::SRgb));
    QVERIFY(labelled!=unlabelled);
    QXmlStreamReader reader(readFile(svg));
    QString content;
    bool found = false, editable = false, face = false;
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement() && reader.attributes().value("data-feature")==first) {
            found=true;
            QVERIFY(reader.attributes().value("class")==u"caption");
            QCOMPARE(reader.attributes().value("opacity").toDouble(),.4);
        }
        if (reader.isStartElement() && reader.name()==u"use")
            face |= reader.attributes().value("http://www.w3.org/1999/xlink","href")==u"#label-text-0";
        if (reader.isStartElement() && reader.name()==u"text") {
            editable |= reader.attributes().value("id")==u"label-text-0";
            content += reader.readElementText(QXmlStreamReader::IncludeChildElements);
        }
    }
    QVERIFY2(!reader.hasError(),qPrintable(reader.errorString()));
    QVERIFY(found && editable && face && content.contains(edited));
    project.setStyle("label_opacity",0);
    scene.refresh(project);
    scene.exportPng(png);
    QImage markers(png);
    QVERIFY(markers!=unlabelled && markers!=labelled);
    project.edit(first,"hidden",true);
    scene.rebuild(project,catalog);
    QVERIFY(std::any_of(scene.labels.cbegin(),scene.labels.cend(),[&](const Label &l){
        return l.id==first && l.hidden && !l.visible && l.text==edited;
    }));

    // Real source path for Rima Brayley, in a close-up with separate Chinese
    // and English rows. Moving beyond the disk switches to the flat fallback.
    project = demo;
    const Feature *rille = catalog.find("5045");
    QVERIFY(rille);
    Camera camera;
    camera.g = {1,0,0, 0,1,0, 0,0,1, 1,0,0, 384400};
    auto model=camera.model(surface(rille->lat,rille->lon));
    QVERIFY(model);
    camera.m={4000,0,800-4000*model->x(),0,4000,700-4000*model->y()};
    project.camera=camera;
    project.setStyle("kind",rille->kind);
    project.setStyle("min_diameter",0);
    project.setStyle("font_percent",1.7);
    project.setStyle("follow_feature_paths",true);
    project.setStyle("max_labels",1);
    project.setStyle("illuminated_only",false);
    project.edit(rille->id,"force",true);
    scene.rebuild(project,catalog);
    QVERIFY(!scene.labels.isEmpty());
    const auto curved = scene.labels.front();
    QCOMPARE(curved.id,rille->id);
    QVERIFY(curved.curved && curved.pathLabel && curved.visible);
    scene.exportSvg(svg);
    QVERIFY(readFile(svg).contains("rotate("));
    scene.move(rille->id,{-12000,-12000});
    QVERIFY(!scene.labels.front().curved);
    scene.move(rille->id,curved.position);
    QVERIFY(scene.labels.front().curved);

    project=demo;
    project.setStyle("min_diameter",3000);
    project.setStyle("illuminated_only",false);
    project.setStyle("show_landing_sites",true);
    project.setStyle("font_percent",1.8);
    project.setStyle("font_step_percent",.3);
    project.setStyle("optimize_layout",false);
    scene.rebuild(project,catalog);
    QVERIFY(!scene.labels.isEmpty());
    for (const auto &label : std::as_const(scene.labels)) {
        QVERIFY(label.visible && label.landing);
        QCOMPARE(label.fontSize,qRound(std::min(project.image.width(),project.image.height())*.012));
    }
    scene.exportSvg(svg);
    QVERIFY(readFile(svg).contains("landing-marker"));
}
