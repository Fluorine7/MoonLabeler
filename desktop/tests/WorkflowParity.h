// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Png.h"
#include "Window.h"
#include <QtWidgets>
#include <QtTest/QtTest>

inline void testPngBands() {
    using namespace moon;
    // Exercise partial rows, more than one batch, noisy data and transparent
    // pixels. The platform PNG decoder checks deflate, Adler and chunk CRCs.
    QRandomGenerator random(1284);
    for (auto size : {QSize(1,1),QSize(23,41),QSize(2049,1567)}) {
        QImage input(size,QImage::Format_RGBA8888);
        for (int y=0;y<size.height();++y) {
            auto *row=reinterpret_cast<quint32 *>(input.scanLine(y));
            random.fillRange(row,size.width());
        }
        for (auto format : {QImage::Format_RGB32,QImage::Format_RGBA8888,QImage::Format_ARGB32}) {
            auto image=input.convertToFormat(format);
            image.setColorSpace(QColorSpace::SRgb);
            auto actual=QImage::fromData(encodePng(image),"PNG");
            QCOMPARE(actual.size(),size);
            QCOMPARE(actual.colorSpace(),QColorSpace(QColorSpace::SRgb));
            QCOMPARE(actual.convertToFormat(format),image);
        }
        auto gray=input.convertToFormat(QImage::Format_Grayscale8);
        const auto bytes=encodePng(gray);
        const auto actual=QImage::fromData(bytes,"PNG");
        QByteArray xml;
        QBuffer buffer(&xml);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QXmlStreamWriter writer(&buffer);
        writer.writeEmptyElement("image");
        writer.writeAttribute("id","photo");
        writePngHref(writer,gray);
        writer.writeEndDocument();
        QVERIFY(!writer.hasError());
        QCOMPARE(xml.trimmed(),"<image id=\"photo\" xlink:href=\"data:image/png;base64,"+bytes.toBase64()+"\"/>");
        gray.setColorSpace(QColorSpace::SRgb);
        QCOMPARE(actual.colorSpace(),gray.colorSpace());
        QCOMPARE(bytes.at(25),char(0)); // Grayscale IHDR, no redundant RGB triplets.
        QCOMPARE(actual.convertToFormat(QImage::Format_Grayscale8),gray);
    }
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,encodePng({}));
}

inline void testRecognitionWorkflow(const moon::Project &demo,const moon::Catalog &catalog) {
    using namespace moon;
    auto p=demo;
    p.json["labels"]=QJsonObject{};
    p.setStyle("min_diameter",40.);
    auto camera=*demo.camera;
    camera.m={4000,0,800,0,4000,725};
    Solution solution{camera,{{"method","test"},{"image_inliers",30},{"matches",30}}};
    p.acceptRecognition(solution,catalog);
    QCOMPARE(p.style()["min_diameter"].toDouble(),15*radius/4000.);
    solution.camera.m[0]=solution.camera.m[4]=8000;
    p.acceptRecognition(solution,catalog);
    QCOMPARE(p.style()["min_diameter"].toDouble(),5.);
    p.setStyle("min_diameter",2.);
    solution.report["image_inliers"]=0;
    solution.report["crater_matches"]=QJsonArray{QJsonObject{{"id","1296"},{"pixel",pair({1,2})},
                                                           {"source","automatic"},{"enabled",true}}};
    p.acceptRecognition(solution,catalog);
    QCOMPARE(p.style()["min_diameter"].toDouble(),2.);
    QVERIFY(p.edits()["1296"].toObject()["force"].toBool());
    p.invalidateRegistration(true);
    QVERIFY(!p.camera && p.json["matrix"].isNull() && p.json["geometry"].isNull());
    QVERIFY(p.json["automatic_recognition"].toObject().isEmpty() && p.edits().isEmpty());
    auto cancelled=makeTask();
    mn_task_cancel(cancelled.get());
    char error[1024]={};
    int rows=0,columns=0;
    double metadata[3]={};
    const auto file=QDir(QString::fromUtf8(MOON_FIXTURES)).filePath("synthetic-dem.npz").toUtf8();
    QVERIFY(!mn_read_npz_task(file.constData(),&rows,&columns,metadata,cancelled.get(),error));
    QVERIFY(*error);
    QBuffer data;
    QVERIFY(data.open(QIODevice::WriteOnly));
    writeCandidatesCsv(data,"月,\"面.jpg",{{35.125,42,23.5,22,32,1,0,.85,0},{14,17,5,4,45,1,0,.75,4}});
    const auto csv=data.data();
    QVERIFY(csv.startsWith("\xef\xbb\xbf" "image,candidate,center_x_px,center_y_px,semimajor_px,semiminor_px,angle_deg,edge_support,method\r\n"));
    QVERIFY(csv.contains("\"月,\"\"面.jpg\",1,35.125,42.000,23.500,22.000,32.000,0.850,ellipse\r\n"));
    QVERIFY(csv.endsWith("45.000,,manual\r\n"));
}

inline void testAnnotationWorkflow() {
    using namespace moon;
    Window window;
    QVERIFY(window.open(resource("demo.moonlabel")));
    auto *apply=window.findChild<QPushButton *>("apply");
    auto *font=window.findChild<QDoubleSpinBox *>("font_percent");
    auto *diameter=window.findChild<QDoubleSpinBox *>("min_diameter");
    auto *pending=window.findChild<QLabel *>("pendingStyle");
    auto *grid=window.findChild<QComboBox *>("grid_spacing");
    auto *art=window.findChild<QComboBox *>("art_style");
    auto *term=window.findChild<QCheckBox *>("terminator_enabled");
    auto *threshold=window.findChild<QSlider *>("map_light_threshold");
    auto *readout=window.findChild<QSpinBox *>("lightReadout");
    auto *list=window.findChild<QListWidget *>("labels");
    QVERIFY(window.findChild<QPushButton *>("mapDEM") && window.findChild<QPushButton *>("importDEM"));
    auto *undo=window.menuBar()->findChild<QAction *>("undo");
    auto *redo=window.menuBar()->findChild<QAction *>("redo");
    QVERIFY(undo && redo);
    QVERIFY(apply && font && diameter && pending && grid && art && term && threshold && readout && list);
    auto set=[](QComboBox *box,const QVariant &value){
        const auto index=box->findData(value);
        QVERIFY(index>=0);
        box->setCurrentIndex(index);
        box->activated(index);
    };
    const auto original=window.document().style();
    const auto before=window.view().labels.front().caption;
    font->setValue(1.83);
    diameter->setValue(35.25);
    QCOMPARE(window.document().style(),original);
    QVERIFY(!pending->isHidden() && before==window.view().labels.front().caption);
    readout->setValue(27);
    QCOMPARE(threshold->value(),27);
    QCOMPARE(window.document().style()["map_light_threshold"].toInt(),27);
    QVERIFY(before==window.view().labels.front().caption);
    undo->trigger();
    QCOMPARE(window.document().style(),original);
    QCOMPARE(diameter->value(),35.25);
    QVERIFY(before==window.view().labels.front().caption);
    redo->trigger();
    QCOMPARE(window.document().style()["map_light_threshold"].toInt(),27);
    QVERIFY(before==window.view().labels.front().caption);
    apply->click();
    QTRY_VERIFY_WITH_TIMEOUT(apply->isEnabled(),15000);
    QVERIFY(pending->isHidden());
    QCOMPARE(window.document().style()["min_diameter"].toDouble(),35.25);
    QCOMPARE(window.document().style()["font_percent"].toDouble(),1.83);
    QCOMPARE(window.document().style()["font_size"].toInt(),27);
    QVERIFY(before!=window.view().labels.front().caption);
    QVERIFY(list->count());
    auto *item=list->item(0);
    const auto id=item->data(Qt::UserRole).toString();
    item->setCheckState(Qt::Unchecked);
    QVERIFY(window.document().edits()[id].toObject()["hidden"].toBool());
    for (int i=0;i<list->count();++i)
        if (list->item(i)->data(Qt::UserRole)==id) {list->item(i)->setCheckState(Qt::Checked); break;}
    QVERIFY(window.document().edits()[id].toObject()["force"].toBool());
    const auto saved=window.document().style();
    QHash<QString,QString> spellings;
    for (const auto &label:window.view().labels) spellings.insert(label.id,label.text);
    set(grid,15);
    term->setChecked(true);
    set(art,"manuscript");
    set(art,"cyanotype");
    QCOMPARE(window.document().style(),saved);
    QCOMPARE(grid->currentData().toInt(),15);
    QVERIFY(term->isChecked());
    threshold->setValue(31);
    QVERIFY(!window.document().style()["map_light_mask"].toBool());
    auto *mapCanvas=window.findChild<Canvas *>("canvas");
    auto *cancel=window.findChild<QPushButton *>("cancelTask");
    auto *exportButton=window.findChild<QPushButton *>("export");
    auto *interval=window.findChild<QComboBox *>("contour_interval");
    QVERIFY(mapCanvas && cancel && exportButton && interval);
    const auto beforeMap=window.document().json;
    apply->click();
    QVERIFY(!apply->isEnabled() && !exportButton->isEnabled());
    QVERIFY(mapCanvas->isEnabled() && mapCanvas->navigationOnly());
    QCOMPARE(window.document().json,beforeMap);
    cancel->click();
    QTRY_VERIFY_WITH_TIMEOUT(apply->isEnabled(),15000);
    QVERIFY(!mapCanvas->navigationOnly() && !pending->isHidden());
    QCOMPARE(window.document().json,beforeMap);
    apply->click();
    QTRY_VERIFY_WITH_TIMEOUT(apply->isEnabled(),15000);
    QVERIFY(exportButton->isEnabled() && !mapCanvas->navigationOnly());
    QCOMPARE(interval->currentData().toString(),QString("auto"));
    QVERIFY(interval->currentText().contains(QString::number(window.view().map.contourInterval())+" km"));
    const auto applied=window.document().style();
    QCOMPARE(applied["art_style"].toString(),QString("cyanotype"));
    QCOMPARE(applied["grid_spacing"].toInt(),15);
    QVERIFY(applied["terminator_enabled"].toBool() && applied["map_light_mask"].toBool());
    QCOMPARE(applied["map_light_threshold"].toInt(),31);
    bool checkedCase=false;
    for (int i=0;i<list->count();++i) {
        const auto &label=window.view().labels.at(i);
        const auto spelling=spellings.value(label.id);
        if (spelling.isEmpty() || spelling==label.text || spelling.toUpper()!=label.text) continue;
        QVERIFY(list->item(i)->text().startsWith(spelling));
        checkedCase=true;
        break;
    }
    QVERIFY(checkedCase);
    const auto caption=window.view().labels.front().caption;
    set(interval,2.);
    apply->click();
    QVERIFY(mapCanvas->isEnabled() && mapCanvas->navigationOnly());
    QTRY_VERIFY_WITH_TIMEOUT(apply->isEnabled(),15000);
    QCOMPARE(window.view().map.contourInterval(),2.);
    QVERIFY(caption==window.view().labels.front().caption);
    undo->trigger();
    QCOMPARE(window.document().style(),applied);
    QVERIFY(caption==window.view().labels.front().caption);
    set(art,"standard");
    QVERIFY(!term->isChecked() && !grid->currentData().toInt());
    apply->click();
    QTRY_VERIFY_WITH_TIMEOUT(apply->isEnabled(),15000);
    QVERIFY(!window.document().style()["elevation_enabled"].toBool());
    QVERIFY(!window.document().style()["map_light_mask"].toBool());

    // click() deliberately keeps focus in the editor, as can happen with
    // native buttons and keyboard shortcuts. Do not press Return first.
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    for (auto *toggle:window.findChildren<QToolButton *>())
        if (toggle->text()==ui("标注内容","Features")) toggle->setChecked(true);
    QVERIFY(diameter->isVisible());
    diameter->setFocus();
    diameter->selectAll();
    QTest::keyClicks(diameter,"51");
    QCOMPARE(diameter->value(),35.25);
    apply->click();
    QTRY_VERIFY_WITH_TIMEOUT(apply->isEnabled(),15000);
    QCOMPARE(window.document().style()["min_diameter"].toDouble(),51.);
    QVERIFY(pending->isHidden());
    window.hide();

    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const auto imagePath=folder.filePath("2026-09-26-1200-rings.png");
    const auto path=folder.filePath("focus.moonlabel");
    QImage rings(520,360,QImage::Format_RGBA8888);
    rings.fill(QColor(72,72,72));
    QPainter painter(&rings);
    painter.setPen(QPen(QColor(215,215,215),3));
    for (int x:{130,390}) painter.drawEllipse(QPoint(x,180),35,35);
    painter.end();
    QVERIFY(rings.save(imagePath));
    Project::photo(imagePath).save(path);
    Window editor;
    QVERIFY(editor.open(path));
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    auto *time=editor.findChild<QToolButton *>("utcTimeToggle");
    auto *save=editor.findChild<QPushButton *>("save");
    auto *review=editor.findChild<QToolButton *>("craterReview");
    auto *limit=editor.findChild<QSpinBox *>("max_candidates");
    auto *viewport=editor.findChild<QCheckBox *>("craterViewport");
    auto *detect=editor.findChild<QPushButton *>("detectCraters");
    auto *candidates=editor.findChild<QListWidget *>("candidates");
    auto *tabs=editor.findChild<QTabWidget *>("panels");
    QVERIFY(time && save && review && limit && viewport && detect && candidates && tabs);
    const auto savedJson=[&] {return QJsonDocument::fromJson(readFile(path)).object();};
    QCOMPARE(tabs->currentIndex(),0);
    QVERIFY(time->isVisible());
    QTest::mouseClick(time,Qt::LeftButton);
    const QStringList fields{"utcYear","utcMonth","utcDay","utcHour","utcMinute","utcSecond"};
    const QStringList input{"2026","09","26","14","00","00"};
    for (int i=0;i<fields.size();++i) {
        auto *part=editor.findChild<QLineEdit *>(fields[i]);
        QVERIFY(part && part->isVisible());
        if (!i) part->setFocus(Qt::TabFocusReason);
        QVERIFY(part->hasFocus());
        QTest::keyClicks(part,input[i]);
    }
    QCOMPARE(editor.document().json["utc"].toString(),QString("2026-09-26T12:00:00Z"));
    save->click();
    QCOMPARE(savedJson()["utc"].toString(),QString("2026-09-26T14:00:00Z"));
    QVERIFY(!editor.isWindowModified());

    review->setChecked(true);
    for (auto *toggle:editor.findChildren<QToolButton *>())
        if (toggle->text()==ui("检测设置","Detection settings")) toggle->setChecked(true);
    QVERIFY(limit->isVisible());
    limit->setFocus();
    limit->selectAll();
    QTest::keyClicks(limit,"3");
    QCOMPARE(limit->value(),80);
    QTest::keySequence(limit,QKeySequence::Save);
    QCOMPARE(savedJson()["crater_detection"].toObject()["max_candidates"].toInt(),3);
    QVERIFY(!editor.isWindowModified());

    // A second change can refresh every widget while the first still has focus.
    limit->selectAll();
    QTest::keyClicks(limit,"2");
    viewport->click();
    QVERIFY(viewport->isChecked());
    QCOMPARE(limit->value(),2);
    QSignalSpy changed(limit,&QSpinBox::valueChanged);
    limit->selectAll();
    QTest::keyClicks(limit,"1");
    QCOMPARE(limit->value(),2);
    detect->click();
    QTRY_VERIFY_WITH_TIMEOUT(tabs->isEnabled(),10000);
    QCOMPARE(changed.count(),1);
    QCOMPARE(editor.document().json["crater_detection"].toObject()["max_candidates"].toInt(),1);
    QCOMPARE(candidates->count(),1);

    auto *canvas=editor.findChild<Canvas *>("canvas");
    auto *enabled=editor.findChild<QCheckBox *>("maskEnabled");
    auto *undoMask=editor.findChild<QPushButton *>("undoMask");
    auto *redoMask=editor.findChild<QPushButton *>("redoMask");
    QVERIFY(canvas && enabled && undoMask && redoMask);
    const auto operations=[&] {
        return editor.document().json.value("recognition_mask").toObject().value("operations").toArray();
    };
    auto draw=[&] {
        canvas->setTool(Canvas::Tool::Paint);
        QTest::mouseClick(canvas,Qt::LeftButton,{},canvas->viewPoint({220,100}).toPoint());
    };
    QVERIFY(!undoMask->isEnabled() && !redoMask->isEnabled());
    draw();
    QCOMPARE(operations().size(),1);
    QVERIFY(undoMask->isEnabled());
    undoMask->click();
    QVERIFY(operations().isEmpty());
    QCOMPARE(canvas->tool(),Canvas::Tool::Paint);
    QVERIFY(!undoMask->isEnabled() && redoMask->isEnabled());
    redoMask->click();
    QCOMPARE(operations().size(),1);
    QCOMPARE(canvas->tool(),Canvas::Tool::Paint);
    enabled->click();
    QVERIFY(!enabled->isChecked());
    QCOMPARE(canvas->tool(),Canvas::Tool::Pan);
    draw();
    QVERIFY(enabled->isChecked());
    QCOMPARE(operations().size(),2);
    undoMask->click();
    QVERIFY(!enabled->isChecked());
    QCOMPARE(operations().size(),1);
    QCOMPARE(canvas->tool(),Canvas::Tool::Pan);
    auto *level=editor.findChild<QSlider *>("map_light_threshold");
    QVERIFY(level);
    level->setValue(level->value()==91 ? 92 : 91);
    // An unrelated slider edit does not erase the mask's own history.
    QVERIFY(undoMask->isEnabled() && redoMask->isEnabled());
}
