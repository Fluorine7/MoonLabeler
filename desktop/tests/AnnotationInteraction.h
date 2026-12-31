// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "CanvasTests.h"
#include "Window.h"
#include <QtWidgets>

inline void testAnnotationInteraction(const moon::Project &demo) {
    using namespace moon;
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    auto sample=demo;
    const auto missing=QStringLiteral("MoonLabeler missing test family 57072");
    const auto types=QJsonArray{"Unlisted test feature","Crater, craters"};
    sample.setStyle("font_family",missing);
    sample.setStyle("font_percent",1.504);
    sample.setStyle("font_step_percent",.296);
    sample.setStyle("label_opacity",.953);
    sample.setStyle("kind",types);
    sample.edit("1296","text","Custom name");
    sample.edit("1296","position",pair({310,250}));
    sample.save(folder.filePath("panel.moonlabel"));

    Window window;
    QVERIFY(window.open(sample.filePath));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const auto style=[&]{return window.document().style();};
    auto spin=[&](const QString &id){return window.findChild<QSpinBox *>(id);};
    auto check=[&](const QString &id){return window.findChild<QCheckBox *>(id);};
    auto combo=[&](const QString &id){return window.findChild<QComboBox *>(id);};
    auto button=[&](const QString &id){return window.findChild<QPushButton *>(id);};
    auto activate=[](QComboBox *box,const QVariant &value) {
        const auto row=box->findData(value);
        QVERIFY(row>=0);
        box->setCurrentIndex(row);
        emit box->activated(row);
    };
    auto *pending=window.findChild<QLabel *>("pendingStyle");
    auto *size=window.findChild<QDoubleSpinBox *>("font_percent");
    auto *family=combo("font_family");
    auto *all=check("allKinds"),*craters=check("kind-Crater, craters"),*unknown=check("kind-Unlisted test feature");
    QVERIFY(pending && size && family && all && craters && unknown);
    QCOMPARE(family->currentData().toString(),missing);
    QVERIFY(family->currentText()!=missing);
    QVERIFY(!all->isChecked() && craters->isChecked() && unknown->isChecked());
    all->click();
    QVERIFY(!craters->isEnabled() && craters->isChecked() && unknown->isChecked());
    all->click();
    QVERIFY(craters->isEnabled() && craters->isChecked() && unknown->isChecked());
    size->setValue(1.8);
    QVERIFY(!pending->isHidden());
    size->setValue(1.5);
    QVERIFY(pending->isHidden());
    QCOMPARE(style()["font_percent"].toDouble(),1.504);
    QCOMPARE(style()["kind"].toArray(),types);

    auto *percent=spin("label_opacity_value");
    auto *opacity=window.findChild<QSlider *>("label_opacity");
    auto *tabs=window.findChild<QTabWidget *>("panels");
    QVERIFY(tabs && percent && opacity);
    auto *area=tabs->currentWidget()->findChild<QScrollArea *>();
    QVERIFY(area && area->verticalScrollBar()->maximum()>0);
    auto *inner=percent->findChild<QLineEdit *>();
    QVERIFY(inner);
    percent->setFocus();
    area->verticalScrollBar()->setValue(0);
    canvas_tests::wheel(inner,0,-20,Qt::ScrollUpdate);
    QVERIFY(area->verticalScrollBar()->value()>0);
    QCOMPARE(percent->value(),95);
    percent->selectAll();
    QTest::keyClicks(percent,"73");
    QCOMPARE(style()["label_opacity"].toDouble(),.953);
    QTest::keyClick(percent,Qt::Key_Return);
    QCOMPARE(opacity->value(),73);
    QCOMPARE(style()["label_opacity"].toDouble(),.73);
    opacity->setValue(0);
    QCOMPARE(percent->value(),0);
    opacity->setValue(100);
    QVERIFY(pending->isHidden());

    auto *filter=window.findChild<QLineEdit *>("labelFilter");
    auto *list=window.findChild<QListWidget *>("labels");
    auto *automatic=button("automaticLight");
    auto *level=spin("lightReadout");
    auto *overview=check("overview_enabled");
    QVERIFY(automatic && automatic->isChecked() && filter && level && overview && list);
    QVERIFY(!window.view().labels.isEmpty());
    const auto label=window.view().labels.first();
    filter->setText(label.text);
    QVERIFY(list->count()>0);
    list->setCurrentRow(0);
    auto *first=list->item(0);
    const auto id=first->data(Qt::UserRole);
    const auto automaticLevel=level->value();
    for (int threshold:{0,255,0}) {
        level->setValue(threshold);
        QVERIFY(!automatic->isChecked());
        QCOMPARE(list->currentItem(),first);
        QCOMPARE(first->data(Qt::UserRole),id);
        const auto &current=window.view().labels.first();
        QVERIFY(current.caption==label.caption);
        QCOMPARE(current.position,label.position);
        QCOMPARE(first->text().contains(ui("未受光","Unlit")),current.placed && !current.hidden && !current.visible);
    }
    automatic->click();
    QCOMPARE(level->value(),automaticLevel);
    QVERIFY(automatic->isChecked());
    filter->clear();
    overview->click();
    QVERIFY(!window.view().map.overviewRect().isEmpty());
    const auto card=[](const Map &map,bool preview) {
        QImage result(410,470,QImage::Format_RGB32);
        result.fill(0xff335577);
        QPainter painter(&result);
        painter.setRenderHints(QPainter::Antialiasing|QPainter::SmoothPixmapTransform);
        painter.translate(3.75,5.125);
        const auto rect=map.overviewRect();
        if (!rect.isEmpty()) {
            painter.scale(400./rect.width(),400./rect.width());
            painter.translate(-rect.topLeft());
        }
        map.paintOverview(painter,preview);
        painter.end();
        return result;
    };
    auto *canvas=window.findChild<Canvas *>("canvas");
    QVERIFY(canvas);
    // A toolbar wrap on first show can leave the canvas rendering its resize
    // preview. Wait for the exact scene, not a second copy of that preview.
    auto still=canvas->grab();
    {
        QPainter p(&still);
        p.fillRect(canvas->rect(),QColor("#11151b"));
        p.translate(canvas->viewPoint({}));
        p.scale(canvas->scale(),canvas->scale());
        window.view().paint(p);
    }
    const auto originalFrame=still.toImage();
    QTRY_COMPARE(canvas->grab().toImage(),originalFrame);
    const auto currentStyle=style();
    opacity->setSliderDown(true);
    opacity->setValue(52);
    QCOMPARE(style().value("label_opacity").toDouble(),.52);
    opacity->setValue(100);
    const auto dragging=canvas->grab().toImage();
    opacity->setSliderDown(false);
    QCOMPARE(style(),currentStyle);
    QVERIFY(dragging!=originalFrame);
    QCOMPARE(canvas->grab().toImage(),originalFrame);
    const auto settled=card(window.view().map,false);
    const auto moving=card(window.view().map,true);
    auto translated=window.document();
    translated.setStyle("language","英文");
    auto other=window.view().map;
    other.refresh(translated);
    QVERIFY(card(other,true)!=moving);
    QCOMPARE(card(window.view().map,false),settled);
    overview->click();
    QVERIFY(window.view().map.overviewRect().isEmpty());
    const auto blank=card(window.view().map,true);
    QCOMPARE(blank,card(window.view().map,false));
    QVERIFY(blank!=moving && blank!=settled);

    auto *color=button("color"),*apply=button("apply");
    auto *cancel=button("cancelTask");
    QVERIFY(color && apply && cancel);
    bool localized=false;
    const QColor expectedColor(color->text());
    QColor initialColor;
    QTimer::singleShot(0,&window,[&]{
        if (auto *dialog=window.findChild<QColorDialog *>("annotationColorDialog")) {
            localized=dialog->testOption(QColorDialog::DontUseNativeDialog);
            initialColor=dialog->currentColor();
            dialog->setCurrentColor(QColor("#bc23ac"));
            dialog->accept();
        } else if (auto *dialog=qobject_cast<QDialog *>(QApplication::activeModalWidget())) dialog->reject();
    });
    color->click();
    QVERIFY(localized);
    QVERIFY(expectedColor.isValid());
    QCOMPARE(initialColor,expectedColor);
    QCOMPARE(color->text(),QString("#bc23ac"));
    const auto before=style();
    apply->click();
    QVERIFY(canvas->navigationOnly() && !apply->isEnabled());
    cancel->click();
    QTRY_VERIFY_WITH_TIMEOUT(apply->isEnabled(),15000);
    QCOMPARE(style(),before);
    QVERIFY(!pending->isHidden());
    apply->click();
    QTRY_VERIFY_WITH_TIMEOUT(apply->isEnabled(),15000);
    QCOMPARE(style()["color"].toString(),QString("#bc23ac"));
    QCOMPARE(style()["font_family"].toString(),missing);
    QCOMPARE(style()["font_percent"].toDouble(),1.504);
    QCOMPARE(style()["font_step_percent"].toDouble(),.296);
    QCOMPARE(style()["kind"].toArray(),types);
    QVERIFY(pending->isHidden() && !canvas->navigationOnly());

    auto *art=combo("art_style"),*palette=combo("elevation_palette"),*grid=combo("grid_spacing");
    auto *elevation=spin("elevation_opacity_value"),*contours=spin("contour_opacity_value");
    auto *gridOpacity=spin("grid_opacity_value"),*terminator=spin("terminator_opacity_value");
    auto *term=check("terminator_enabled"),*coverage=check("map_light_mask");
    QVERIFY(art && palette && grid && elevation && contours && gridOpacity && terminator && term && coverage);
    QVERIFY(!elevation->isEnabled() && !contours->isEnabled() && !gridOpacity->isEnabled() && !terminator->isEnabled());
    QVERIFY(button("mapBuiltinDEM") && button("updateCatalog") && button("defaultFont"));
    const auto applied=style();
    activate(grid,15);
    term->setChecked(true);
    QVERIFY(gridOpacity->isEnabled() && terminator->isEnabled());
    struct Preset { const char *id,*palette; int elevation,contours; };
    for (const auto &preset:QList<Preset>{{"manuscript","antique",72,48},{"topographic","wilderness",100,75},
            {"cyanotype","cyanotype",90,55},{"copperplate","copperplate",90,50},{"inkwash","inkwash",78,62},
            {"redalert","redalert",100,32},{"relief_atlas","relief_atlas",96,72}}) {
        activate(art,preset.id);
        QCOMPARE(palette->currentData().toString(),QString(preset.palette));
        QCOMPARE(elevation->value(),preset.elevation);
        QCOMPARE(contours->value(),preset.contours);
        QVERIFY(elevation->isEnabled() && contours->isEnabled() && coverage->isChecked());
        QVERIFY(!family->isEnabled() && !button("defaultFont")->isEnabled() && !color->isEnabled());
        QCOMPARE(grid->currentData().toInt(),15);
        QVERIFY(term->isChecked());
    }
    elevation->setValue(42);
    gridOpacity->setValue(33);
    terminator->setValue(19);
    QCOMPARE(style(),applied);
    activate(art,"standard");
    QVERIFY(!coverage->isChecked() && !term->isChecked() && !grid->currentData().toInt());
    QVERIFY(!elevation->isEnabled() && !gridOpacity->isEnabled() && !terminator->isEnabled());
    QVERIFY(family->isEnabled() && color->isEnabled());

    auto *reflow=button("reflowLabels"),*reset=button("resetLabels");
    QVERIFY(reflow && reset);
    const auto previous=window.document().edits();
    reflow->click();
    QVERIFY(canvas->navigationOnly() && !reflow->isEnabled());
    cancel->click();
    QTRY_VERIFY_WITH_TIMEOUT(reflow->isEnabled(),15000);
    QCOMPARE(window.document().edits(),previous);
    reflow->click();
    QTRY_VERIFY_WITH_TIMEOUT(reflow->isEnabled(),15000);
    const auto edit=window.document().edits().value("1296").toObject();
    QCOMPARE(edit.value("text").toString(),QString("Custom name"));
    QVERIFY(!edit.contains("position"));
    reset->click();
    QTRY_VERIFY_WITH_TIMEOUT(reset->isEnabled(),15000);
    QVERIFY(window.document().edits().isEmpty());
    QVERIFY(!pending->isHidden() && !canvas->navigationOnly());
    auto *undo=window.menuBar()->findChild<QAction *>("undo");
    QVERIFY(undo && undo->isEnabled());
    undo->trigger();
    QCOMPARE(window.document().edits().value("1296").toObject(),edit);
    QCOMPARE(style(),applied);
}
