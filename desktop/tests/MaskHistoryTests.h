// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Window.h"
#include <QtTest/QTest>
#include <QtWidgets>

inline void testMaskHistory(const moon::Project &demo) {
    using namespace moon;
    using Tool=Canvas::Tool;
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto legacy=demo;
    legacy.json.remove("recognition_mask");
    legacy.json["anchors"]=QJsonArray{};
    legacy.json["automatic_recognition"]=QJsonObject{{"method","atlas"}};
    legacy.save(dir.filePath("legacy.moonlabel"));
    Window editor;
    QVERIFY(editor.open(legacy.filePath));
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    auto *tabs=editor.findChild<QTabWidget *>("panels");
    auto *panel=editor.findChild<QToolButton *>("maskSection");
    auto *canvas=editor.findChild<Canvas *>("canvas");
    auto *enabled=editor.findChild<QCheckBox *>("maskEnabled");
    auto *clear=editor.findChild<QPushButton *>("clearMask");
    auto *undo=editor.findChild<QPushButton *>("undoMask");
    auto *redo=editor.findChild<QPushButton *>("redoMask");
    auto *globalUndo=editor.menuBar()->findChild<QAction *>("undo");
    auto *globalRedo=editor.menuBar()->findChild<QAction *>("redo");
    auto *utc=editor.findChild<QDateTimeEdit *>("utc");
    QVERIFY(tabs && panel && canvas && enabled && clear && undo && redo && globalUndo && globalRedo && utc);
    tabs->setCurrentIndex(0);
    panel->setChecked(true);
    const auto json=[&]{return editor.document().json;};
    const auto mask=[&]{return json().value("recognition_mask");};
    const auto click=[&](QPointF pixel) {
        QTest::mouseClick(canvas,Qt::LeftButton,{},canvas->viewPoint(pixel).toPoint());
    };
    const auto start=json();
    QVERIFY(!start.contains("recognition_mask"));
    QVERIFY(!undo->isEnabled() && !redo->isEnabled());
    canvas->setTool(Tool::Paint);
    click({220,100});
    QVERIFY(json()["automatic_recognition"].toObject()["mask_changed"].toBool());
    globalUndo->trigger();
    QCOMPARE(json(),start);
    QVERIFY(redo->isEnabled());
    redo->click();
    QVERIFY(globalUndo->isEnabled() && !globalRedo->isEnabled());
    undo->click();
    QCOMPARE(json(),start);
    QVERIFY(!undo->isEnabled() && redo->isEnabled());

    // Returning to the mask used by this registration restores its original
    // warning state, even when unrelated detection settings intervene.
    auto *viewport=editor.findChild<QCheckBox *>("craterViewport");
    QVERIFY(viewport);
    redo->click();
    viewport->click();
    const auto detection=json().value("crater_detection");
    QVERIFY(detection!=start.value("crater_detection"));
    undo->click();
    QVERIFY(!json().contains("recognition_mask"));
    QCOMPARE(json().value("automatic_recognition"),start.value("automatic_recognition"));
    QCOMPARE(json().value("crater_detection"),detection);
    globalUndo->trigger();
    globalUndo->trigger();
    globalUndo->trigger();
    QCOMPARE(json(),start);

    // The old redo branch must not follow a new document.
    QVERIFY(editor.open(demo.imagePath));
    QVERIFY(!undo->isEnabled() && !redo->isEnabled());
    const auto original=mask();
    canvas->setTool(Tool::Paint);
    click({220,100});
    const auto painted=mask();
    QCOMPARE(painted.toObject()["operations"].toArray().size(),1);
    canvas->setTool(Tool::Erase);
    click({240,100});
    const auto erased=mask();
    QCOMPARE(erased.toObject()["operations"].toArray().size(),2);
    undo->click();
    QCOMPARE(mask(),painted);
    QCOMPARE(canvas->tool(),Tool::Erase);

    // Editing the timestamp drops the document redo branch. Both directions
    // of the mask history must survive it and a later control point.
    utc->setDateTime(utc->dateTime().addDays(-1));
    const auto newUtc=json().value("utc");
    QVERIFY(!globalRedo->isEnabled());
    QVERIFY(undo->isEnabled() && redo->isEnabled());
    auto *manual=editor.findChild<QToolButton *>("manualCalibration");
    auto *search=editor.findChild<QLineEdit *>("featureSearch");
    auto *pick=editor.findChild<QPushButton *>("pickPoint");
    QVERIFY(manual && search && pick);
    manual->setChecked(true);
    search->setText("Copernicus");
    QTest::keyClick(search,Qt::Key_Return);
    pick->click();
    QCOMPARE(canvas->tool(),Tool::Pick);
    click({330,180});
    const auto points=editor.document().anchors();
    QCOMPARE(points.size(),1);
    const auto afterPoint=json();
    undo->click();
    QCOMPARE(mask(),original);
    QCOMPARE(json().value("utc"),newUtc);
    QCOMPARE(editor.document().anchors(),points);
    QVERIFY(!undo->isEnabled() && redo->isEnabled());
    globalUndo->trigger();
    QCOMPARE(json(),afterPoint);
    globalRedo->trigger();
    QCOMPARE(mask(),original);
    QCOMPARE(editor.document().anchors(),points);

    // With no strokes left, the canvas shortcut cannot fall through to Undo
    // in the main menu, which would reapply the last selective undo.
    canvas->setTool(Tool::Paint);
    QTest::keySequence(canvas,QKeySequence(QKeySequence::Undo));
    QCOMPARE(mask(),original);
    QCOMPARE(editor.document().anchors(),points);
    QTest::keySequence(canvas,QKeySequence(QKeySequence::Redo));
    QCOMPARE(json(),afterPoint);
    redo->click();
    QCOMPARE(mask(),erased);
    QVERIFY(!redo->isEnabled());
    enabled->click();
    QVERIFY(!enabled->isChecked());
    QCOMPARE(canvas->tool(),Tool::Pan);
    const auto paused=mask();
    clear->click();
    QVERIFY(!enabled->isChecked() && !clear->isEnabled());
    undo->click();
    QCOMPARE(mask(),paused);
    redo->click();
    QVERIFY(!clear->isEnabled());
    undo->click();
    undo->click();
    QCOMPARE(mask(),erased);
    undo->click();
    QCOMPARE(mask(),painted);

    // A fresh brush operation replaces the erased branch, including after a
    // round trip through global Undo and the mask's own Redo.
    canvas->setTool(Tool::Paint);
    click({350,200});
    const auto branch=mask();
    QVERIFY(branch!=erased && branch!=painted);
    QVERIFY(!redo->isEnabled() && !globalRedo->isEnabled());
    globalUndo->trigger();
    QCOMPARE(mask(),painted);
    redo->click();
    QCOMPARE(mask(),branch);
    QCOMPARE(editor.document().anchors(),points);
    QCOMPARE(json().value("utc"),newUtc);
}
