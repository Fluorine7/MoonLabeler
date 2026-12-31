// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "CanvasTests.h"
#include "Window.h"
#include <QtWidgets>

inline void testLayerDrags(const moon::Project &demo) {
    using namespace moon;
    QTemporaryDir folder;
    QVERIFY(folder.isValid() && demo.camera);
    auto sample=demo;
    // Guarantee both bright and dark terrain, and a terminator across the
    // centre of the disk, regardless of the phase of the bundled photograph.
    const auto centre=sample.image.rect().center();
    {
        QPainter paint(&sample.image);
        paint.fillRect(QRect(centre-QPoint(340,140),QSize(240,280)),Qt::black);
        paint.fillRect(QRect(centre+QPoint(100,-140),QSize(240,280)),Qt::white);
    }
    sample.imagePath=folder.filePath("light.png");
    QVERIFY(sample.image.save(sample.imagePath));
    auto &g=sample.camera->g;
    std::copy_n(g.begin()+3,3,g.begin()+9);
    sample.setGeometry(g);
    sample.setStyle("elevation_enabled",true);
    sample.setStyle("contour_enabled",true);
    sample.setStyle("contour_interval",2.);
    sample.setStyle("grid_spacing",15);
    sample.setStyle("terminator_enabled",true);
    sample.setStyle("terminator_source","ephemeris");
    sample.setStyle("map_light_mask",true);
    sample.setStyle("map_light_threshold",100);
    const QStringList keys{"elevation_opacity","contour_opacity","grid_opacity","terminator_opacity"};
    for (const auto &key:keys) sample.setStyle(key,.413); // Undo must preserve the unrounded value.
    sample.save(folder.filePath("layers.moonlabel"));

    Window window;
    QVERIFY(window.open(sample.filePath));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *layers=window.findChild<QToolButton *>("mapLayers");
    auto *coverage=window.findChild<QCheckBox *>("map_light_mask");
    auto *canvas=window.findChild<Canvas *>("canvas");
    auto *undo=window.menuBar()->findChild<QAction *>("undo");
    auto *redo=window.menuBar()->findChild<QAction *>("redo");
    auto *output=window.findChild<QPushButton *>("export");
    auto *tabs=window.findChild<QTabWidget *>("panels");
    QVERIFY(layers && coverage && canvas && undo && redo && output && tabs);
    auto *scroll=tabs->currentWidget()->findChild<QScrollArea *>();
    QVERIFY(scroll && coverage->isChecked());
    layers->setChecked(true);
    QApplication::processEvents();
    const auto labels=window.view().labels;
    QVERIFY(!labels.isEmpty() && labels.first().caption);
    const auto original=window.document();
    const auto unchanged=[&] {
        const auto &p=window.document();
        const auto &current=window.view().labels;
        return p.camera && p.camera->g==original.camera->g && p.camera->m==original.camera->m &&
            p.json["geometry"]==original.json["geometry"] && p.json["matrix"]==original.json["matrix"] &&
            p.edits()==original.edits() && current.size()==labels.size() &&
            std::equal(current.cbegin(),current.cend(),labels.cbegin(),[](const Label &a,const Label &b){
                return a.id==b.id && a.caption==b.caption && a.position==b.position && a.anchor==b.anchor;
            });
    };
    Catalog catalog;
    loadCachedCatalog(catalog);
    for (const auto &key:keys) {
        if (key=="contour_opacity" || key=="grid_opacity") {
            const auto before=window.view().map.base().copy();
            coverage->click();
            QCOMPARE(window.document().style()["map_light_mask"].toBool(),key=="grid_opacity");
            QVERIFY(window.view().map.base()!=before && unchanged());
            if (coverage->isChecked()) canvas->fit();
            else canvas->actualSize();
        }
        auto *slider=window.findChild<QSlider *>(key);
        auto *spin=window.findChild<QSpinBox *>(key+"_value");
        QVERIFY(slider && spin && slider->isVisible() && slider->isEnabled() && spin->isEnabled());
        const auto before=window.document().style();
        const auto savedMap=window.view().map;
        const auto savedImage=savedMap.base().copy();
        const auto viewport=canvas->view();
        slider->setFocus();
        auto *bar=scroll->verticalScrollBar();
        bar->setValue(0);
        canvas_tests::wheel(slider,-120);
        QVERIFY(bar->value()>0);
        QCOMPARE(slider->value(),41);
        QCOMPARE(window.document().style(),before);
        scroll->ensureWidgetVisible(slider);

        // Send actual handle gestures synchronously. No event-loop turn
        // between reversals, or between releasing the mouse and exporting.
        QStyleOptionSlider opt;
        opt.initFrom(slider);
        opt.orientation=slider->orientation();
        opt.state|=QStyle::State_Horizontal;
        opt.minimum=slider->minimum();
        opt.maximum=slider->maximum();
        opt.sliderPosition=opt.sliderValue=slider->value();
        const auto handle=slider->style()->subControlRect(QStyle::CC_Slider,&opt,QStyle::SC_SliderHandle,slider);
        auto mouse=[&](QEvent::Type type,int x) {
            const QPointF pos(x,handle.center().y());
            QMouseEvent event(type,pos,slider->mapToGlobal(pos),
                              type==QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                              type==QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,Qt::NoModifier);
            QApplication::sendEvent(slider,&event);
        };
        QSignalSpy presses(slider,&QSlider::sliderPressed);
        mouse(QEvent::MouseButtonPress,handle.center().x());
        QVERIFY(slider->isSliderDown());
        mouse(QEvent::MouseMove,0);
        QCOMPARE(slider->value(),0);
        const auto zero=window.view().map.base();
        const auto zeroCopy=zero.copy();
        const int end=slider->width()*3/4;
        for (int x:{slider->width()-1,0,slider->width()-1,end}) {
            mouse(QEvent::MouseMove,x);
            const int value=slider->value();
            if (x!=end) QCOMPARE(value,x ? 100 : 0);
            QCOMPARE(spin->value(),value);
            QCOMPARE(window.document().style()[key].toDouble(),value/100.);
            QVERIFY(unchanged());
        }
        const int value=slider->value();
        QVERIFY(value>50 && value<100 && slider->isSliderDown());
        Scene fresh;
        fresh.rebuild(window.document(),catalog);
        QCOMPARE(window.view().map.base(),fresh.map.base());
        QVERIFY(fresh.map.base()!=zeroCopy);
        QCOMPARE(zero,zeroCopy);
        QCOMPARE(savedMap.base(),savedImage);
        const auto png=folder.filePath(key+".png");
        mouse(QEvent::MouseButtonRelease,end);
        window.exportTo(png,false);
        QVERIFY(!slider->isSliderDown() && !output->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(output->isEnabled(),15000);
        const auto expected=folder.filePath("fresh.png");
        QVERIFY(fresh.exportPng(expected));
        QVERIFY(QFileInfo::exists(png));
        QCOMPARE(QImage(png),QImage(expected));
        QCOMPARE(window.view().map.base(),fresh.map.base());
        QVERIFY(unchanged() && undo->isEnabled());
        undo->trigger();
        QCOMPARE(window.document().style(),before);
        QCOMPARE(window.view().map.base(),savedImage);
        QCOMPARE(slider->value(),41);
        QVERIFY(unchanged() && redo->isEnabled());
        redo->trigger();
        QCOMPARE(window.view().map.base(),fresh.map.base());
        QCOMPARE(spin->value(),value);
        QVERIFY(unchanged());

        // Keyboard updates do not have a matching sliderReleased event.
        QTest::keyClick(slider,Qt::Key_Right);
        QCOMPARE(spin->value(),value+1);
        spin->setFocus();
        spin->selectAll();
        QTest::keyClicks(spin,"17");
        QTest::keyClick(spin,Qt::Key_Return);
        QCOMPARE(presses.count(),1);
        QCOMPARE(slider->value(),17);
        QCOMPARE(window.document().style()[key].toDouble(),.17);
        fresh.refresh(window.document());
        QCOMPARE(window.view().map.base(),fresh.map.base());
        QCOMPARE(canvas->view().zoom,viewport.zoom);
        QCOMPARE(canvas->view().centre,viewport.centre);
        QVERIFY(unchanged());
    }
}
