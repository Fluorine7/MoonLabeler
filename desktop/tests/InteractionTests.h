// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "LanguageActions.h"
#include "Window.h"
#include <QtTest/QtTest>
#include <QtWidgets>

inline void testDocumentInteraction(const moon::Project &demo) {
    using namespace moon;
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    Window w;
    w.resize(1080,650);
    w.show();
    QVERIFY(QTest::qWaitForWindowExposed(&w));
    auto *panels=w.findChild<QTabWidget *>("panels");
    auto *canvas=w.findChild<Canvas *>("canvas");
    auto *cancel=w.findChild<QPushButton *>("cancelTask");
    auto *exportButton=w.findChild<QPushButton *>("export");
    auto *svgButton=w.findChild<QPushButton *>("exportSvgButton");
    auto *zoomIn=w.findChild<QPushButton *>("zoomIn");
    auto *labels=w.findChild<QCheckBox *>("showLabels");
    auto *mask=w.findChild<QCheckBox *>("showMask");
    auto action=[&](const char *name){ return w.menuBar()->findChild<QAction *>(name); };
    QVERIFY(panels && canvas && cancel && exportButton && svgButton && zoomIn && labels && mask);
    QVERIFY(action("exportPng") && action("exportSvg") && action("zoomInAction") && action("zoomOutAction"));
    auto *fileMenu=w.menuBar()->findChild<QMenu *>("fileMenu");
    QVERIFY(fileMenu);
    int openCount=0;
    for (auto *item : fileMenu->actions()) {
        QVERIFY(item->objectName()!="openProject");
        if (item->objectName()!="openFile") continue;
        ++openCount;
        QVERIFY(item->isVisible() && item->isEnabled());
        QCOMPARE(item->shortcut(),QKeySequence(QKeySequence::Open));
    }
    QCOMPARE(openCount,1);
    for (const auto *name : {"openProject","switchLanguage"}) {
        auto *shortcut=action(name);
        QVERIFY(shortcut && shortcut->parent()==w.menuBar());
        QVERIFY(!w.menuBar()->actions().contains(shortcut));
        for (auto *menu : w.menuBar()->findChildren<QMenu *>())
            QVERIFY(!menu->actions().contains(shortcut));
    }
    QCOMPARE(action("openProject")->shortcut(),QKeySequence("Ctrl+Shift+O"));
    QCOMPARE(action("switchLanguage")->shortcut(),QKeySequence("Ctrl+Shift+L"));
    QVERIFY(action("zoomInAction")->shortcuts().contains(QKeySequence("Ctrl++")));
    QVERIFY(action("zoomInAction")->shortcuts().contains(QKeySequence("Ctrl+=")));
    QVERIFY(action("zoomOutAction")->shortcuts().contains(QKeySequence("Ctrl+-")));
#ifdef Q_OS_WIN
    QVERIFY(action("redo")->shortcuts().contains(QKeySequence("Ctrl+Shift+Z")));
    QVERIFY(action("redo")->shortcuts().contains(QKeySequence("Ctrl+Y")));
#endif
    QVERIFY(!mask->isChecked() && !canvas->view().mask && labels->isChecked());
    emit canvas->fileDropped(demo.imagePath);
    QVERIFY(!panels->isEnabled());
    QTRY_VERIFY_WITH_TIMEOUT(panels->isEnabled(),15000);
    QVERIFY(!w.document().image.isNull() && !w.document().camera);
    QVERIFY(!exportButton->isEnabled() && !svgButton->isEnabled() && !action("exportPng")->isEnabled() && !action("exportSvg")->isEnabled());
    QCOMPARE(panels->currentIndex(),0);
    const auto before=w.document().json;
    const auto idleSize=canvas->size();
    const auto idleScale=canvas->scale();
    w.openInteractive(demo.filePath);
    QVERIFY(canvas->isEnabled() && canvas->navigationOnly());
    w.centralWidget()->layout()->activate();
    QCOMPARE(canvas->size(),idleSize);
    QCOMPARE(canvas->scale(),idleScale);
    cancel->click();
    QVERIFY(!cancel->isEnabled());
    QTRY_VERIFY_WITH_TIMEOUT(panels->isEnabled(),15000);
    QCOMPARE(w.document().json,before);
    QVERIFY(!canvas->navigationOnly() && !w.isWindowModified());
    canvas->setTool(Canvas::Tool::Paint);
    QVERIFY(mask->isChecked() && canvas->view().mask);
    panels->setCurrentIndex(1);
    QVERIFY(!mask->isChecked() && !canvas->view().mask);
    QVERIFY(!canvas->maskTool());

    // Legacy projects can have a saved geometry with an empty capture-time field.
    auto legacy=demo;
    legacy.json["utc"]="";
    legacy.edit("1296","text","Custom Copernicus");
    auto geometry=legacy.json.value("geometry").toObject();
    geometry["utc"]="2026-09-26T12:00:00.456Z";
    legacy.json["geometry"]=geometry;
    legacy.save(temporary.filePath("测试 项目.moonlabel"));
    w.openInteractive(legacy.filePath);
    QTRY_VERIFY_WITH_TIMEOUT(panels->isEnabled(),15000);
    QVERIFY(w.document().camera && !w.view().labels.isEmpty());
    QCOMPARE(w.document().json.value("utc").toString(),QString("2026-09-26T12:00:00.456Z"));
    QVERIFY(exportButton->isEnabled() && svgButton->isEnabled() && action("exportPng")->isEnabled() && action("exportSvg")->isEnabled());
    QCOMPARE(panels->currentIndex(),1);
    const auto loaded=w.document().json;
    canvas->setFocus();
    const double initial=canvas->scale();
    QTest::keySequence(canvas,QKeySequence("Ctrl+="));
    QCOMPARE(canvas->scale(),initial*1.2);
    QTest::keySequence(canvas,QKeySequence("Ctrl+-"));
    QCOMPARE(canvas->scale(),initial);
    labels->setChecked(false);
    QVERIFY(!canvas->view().labels);

    // View state and navigation must not leak into either export format.
    for (const bool svg:{false,true}) {
        const QString suffix=svg ? ".svg" : ".png";
        const auto output=temporary.filePath("照片 标注"+suffix);
        const auto control=temporary.filePath("original"+suffix);
        w.exportTo(output,svg);
        QVERIFY(!panels->isEnabled() && canvas->navigationOnly() && canvas->isEnabled());
        QVERIFY(!exportButton->isEnabled() && !svgButton->isEnabled() && zoomIn->isEnabled());
        const auto beforeZoom=canvas->scale();
        zoomIn->click();
        QCOMPARE(canvas->scale(),beforeZoom*1.2);
        QTRY_VERIFY_WITH_TIMEOUT(panels->isEnabled(),20000);
        QVERIFY(!canvas->navigationOnly());
        QVERIFY(svg ? w.view().exportSvg(control) : w.view().exportPng(control));
        QVERIFY(readFile(output)==readFile(control));
        const auto token=makeTask();
        mn_task_cancel(token.get());
        QVERIFY(!(svg ? w.view().exportSvg(output,token.get()) : w.view().exportPng(output,token.get())));
        QVERIFY(readFile(output)==readFile(control));
    }
    QCOMPARE(w.document().json,loaded);
    QVERIFY(!w.isWindowModified());
    // An all-space name preserves the previous text.
    const auto id=w.view().labels.front().id;
    QTimer::singleShot(0,&w,[&]{
        if (auto *dialog=w.findChild<QInputDialog *>()) {
            dialog->setTextValue("   ");
            dialog->accept();
        }
    });
    emit canvas->renameRequested(id);
    QCOMPARE(w.document().json,loaded);

    panels->setCurrentIndex(0);
    auto *solve=w.findChild<QPushButton *>("calibrate");
    QVERIFY(solve && solve->isEnabled());
    solve->click();
    QVERIFY(canvas->navigationOnly());
    QTRY_VERIFY_WITH_TIMEOUT(panels->isEnabled(),15000);
    QCOMPARE(panels->currentIndex(),1);
    QVERIFY(w.document().camera && w.document().edits().isEmpty());
    QCOMPARE(w.document().json.value("automatic_recognition").toObject().value("method").toString(),QString("manual"));
    action("undo")->trigger();
    QCOMPARE(w.document().json,loaded);
    QVERIFY(!w.isWindowModified());
    auto *list=w.findChild<QToolButton *>("labelList");
    auto *filter=w.findChild<QLineEdit *>("labelFilter");
    const auto code=language_actions::checked(w);
    QVERIFY(list && filter && !code.isEmpty());
    list->setChecked(true);
    filter->setText("Copernicus");
    QVERIFY(language_actions::select(w,"zh_TW"));
    QCOMPARE(w.document().json,loaded);
    QVERIFY(w.centralWidget()->findChild<QToolButton *>("labelList")->isChecked());
    QCOMPARE(w.centralWidget()->findChild<QLineEdit *>("labelFilter")->text(),QString("Copernicus"));
    QVERIFY(w.open(demo.imagePath));
    QCOMPARE(w.document().style().value("language").toString(),QString("双语（繁体）"));
    QCOMPARE(w.document().json.value("utc").toString(),QString("2026-09-26T12:00:00.456Z"));
    QVERIFY(language_actions::select(w,code));
}
