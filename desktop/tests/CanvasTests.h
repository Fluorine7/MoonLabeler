// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Canvas.h"
#include "CatalogUpdate.h"
#include "Scene.h"
#include <QtTest>
#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QSpinBox>
#include <QStyleOptionSpinBox>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtEndian>
#include <algorithm>

namespace canvas_tests {
inline void wheel(QWidget *w, int angle, int pixels = 0, Qt::ScrollPhase phase = Qt::NoScrollPhase,
                  QPointF at = {}, quint64 time = 0) {
    if (at.isNull()) at = QRectF(w->rect()).center();
    QWheelEvent event(at,w->mapToGlobal(at),QPoint(0,pixels),QPoint(0,angle),
                      Qt::NoButton, Qt::NoModifier, phase, false);
    event.setTimestamp(time);
    QApplication::sendEvent(w,&event);
}

inline void mouse(moon::Canvas &canvas, QEvent::Type type, QPointF pos, Qt::KeyboardModifiers keys = {},
                  Qt::MouseButton which = Qt::LeftButton) {
    const auto button = type == QEvent::MouseMove ? Qt::NoButton : which;
    const auto buttons = type == QEvent::MouseButtonRelease ? Qt::NoButton : which;
    QMouseEvent e(type,pos,canvas.mapToGlobal(pos),button,buttons,keys);
    QApplication::sendEvent(&canvas,&e);
}

inline void settings() {
    moon::protectSettingsFromWheel();
    QScrollArea area;
    area.resize(340,240);
    auto body = new QWidget;
    auto stack = new QVBoxLayout(body);
    auto spin = new QSpinBox;
    spin->setValue(20);
    auto date = new QDateTimeEdit(QDateTime::currentDateTimeUtc());
    auto combo = new QComboBox;
    combo->setEditable(true);
    combo->setMaxVisibleItems(4);
    for (int i=0; i<60; ++i) combo->addItem(QString::number(i));
    auto slider = new QSlider(Qt::Horizontal);
    slider->setValue(50);
    auto text = new QLineEdit("21");
    auto check = new QCheckBox("Test");
    auto other = new QPushButton("Other");
    const QList<QWidget *> controls{spin,date,combo,slider,check,text};
    for (auto w : controls) stack->addWidget(w);
    stack->addWidget(other);
    stack->addStretch();
    body->resize(300,900);
    area.setWidget(body);
    area.show();
    QApplication::processEvents();
    auto bar = area.verticalScrollBar();
    QVERIFY(bar->maximum()>0);
    const auto original = date->dateTime();
    for (bool focus : {false, true}) {
        for (auto w : controls) {
            (focus ? w : other)->setFocus();
            auto targets = QList<QWidget *>{w};
            if (auto editor = w->findChild<QLineEdit *>()) targets << editor;
            for (auto target : targets) {
                bar->setValue(0);
                wheel(target,-120);
                QVERIFY(bar->value()>0);
                bar->setValue(0);
                wheel(target,0,-22,Qt::ScrollUpdate);
                QCOMPARE(bar->value(),22);
                QCOMPARE(spin->value(),20);
                QCOMPARE(date->dateTime(),original);
                QCOMPARE(slider->value(),50);
                QCOMPARE(combo->currentIndex(),0);
                QCOMPARE(text->text(),QString("21"));
                QVERIFY(!check->isChecked());
            }
        }
    }
    // Keyboard, deliberate clicks and the popup list remain interactive.
    bar->setValue(0);
    spin->setFocus();
    QTest::keyClick(spin,Qt::Key_Up);
    QCOMPARE(spin->value(),21);
    spin->selectAll();
    QTest::keyClicks(spin,"37");
    QTest::keyClick(spin,Qt::Key_Return);
    QCOMPARE(spin->value(),37);
    QStyleOptionSpinBox option;
    option.initFrom(spin);
    option.stepEnabled = QAbstractSpinBox::StepUpEnabled | QAbstractSpinBox::StepDownEnabled;
    QRect up = spin->style()->subControlRect(QStyle::CC_SpinBox, &option,QStyle::SC_SpinBoxUp,spin);
    QVERIFY(up.isValid());
    QTest::mouseClick(spin, Qt::LeftButton, Qt::NoModifier, up.center());
    QCOMPARE(spin->value(),38);
    combo->showPopup();
    auto view = combo->view();
    view->setFixedHeight(96);
    QApplication::processEvents();
    auto list = view->verticalScrollBar();
    QVERIFY(list->maximum()>0);
    list->setValue(0);
    wheel(view->viewport(),-120);
    QVERIFY(list->value()>0);
    QCOMPARE(combo->currentIndex(),0);
    list->setValue(0);
    auto second = view->visualRect(combo->model()->index(1,0));
    QTest::mouseClick(view->viewport(),Qt::LeftButton,Qt::NoModifier,second.center());
    QCOMPARE(combo->currentIndex(),1);
    combo->hidePopup();
}

inline void navigation(moon::Canvas &c, const moon::Project &p, moon::Scene &s) {
    c.actualSize();
    QCOMPARE(c.scale(),1.);
    wheel(&c,120,2);
    QCOMPARE(c.scale(),1.2);
    wheel(&c,-120);
    QCOMPARE(c.scale(),1.);
    wheel(&c,15);
    QCOMPARE(c.scale(),std::pow(1.2,.125));
    c.actualSize();
    wheel(&c,0,0,Qt::ScrollBegin);
    for (int i=0;i<6;++i) wheel(&c,0,-2,Qt::ScrollUpdate);
    QCOMPARE(c.scale(),1.);
    wheel(&c,0,-60,Qt::ScrollUpdate);
    const double target = std::pow(1.2,-.5);
    QCOMPARE(c.scale(),target);
    wheel(&c,0,-80,Qt::ScrollMomentum);
    QCOMPARE(c.scale(),target);
    wheel(&c,0,-5,Qt::ScrollUpdate,{},200);
    wheel(&c,0,-10,Qt::ScrollUpdate,{},500);
    QCOMPARE(c.scale(),target);

    // Cocoa can report precise input without phases and sometimes with
    // only angle data. Horizontal movement must not consume the dead zone.
    c.actualSize();
    const QPointF at(120,160);
    auto precise=[&](QPoint pixels,QPoint angle,quint64 time) {
        QWheelEvent e(at,c.mapToGlobal(at),pixels,angle,Qt::NoButton,Qt::NoModifier,
                      Qt::NoScrollPhase,false,Qt::MouseEventSynthesizedBySystem);
        e.setTimestamp(time);
        QApplication::sendEvent(&c,&e);
    };
    precise({30,20},{60,40},800);
    precise({6,6},{12,12},805);
    precise({},{0,24},810);
    QCOMPARE(c.scale(),1.);
    precise({},{0,2},815);
    QCOMPARE(c.scale(),std::pow(1.2,1./120));
    precise({0,6},{0,12},1200);
    precise({0,6},{0,12},1500);
    QCOMPARE(c.scale(),std::pow(1.2,1./120));

    c.fit();
    int index = 0;
    while (index<s.labels.size() && (!s.labels[index].visible ||
           s.hit(s.labels[index].bounds.center())!=s.labels[index].id)) ++index;
    QVERIFY(index<s.labels.size());
    const auto label = s.labels.at(index);
    auto start = c.viewPoint(label.bounds.center());
    QSignalSpy moves(&c,&moon::Canvas::labelMoved);
    wheel(&c,120,0,Qt::NoScrollPhase,start);
    QVERIFY(QLineF(start,c.viewPoint(label.bounds.center())).length()<.001);
    const QPointF delta(24,14);
    mouse(c,QEvent::MouseButtonPress,start);
    mouse(c,QEvent::MouseMove,start+delta);
    mouse(c,QEvent::MouseButtonRelease,start+delta);
    QVERIFY(QLineF(start+delta,c.viewPoint(label.bounds.center())).length()<.001);
    QCOMPARE(s.labels.at(index).position,label.position);
    QVERIFY(moves.isEmpty());

    start = c.viewPoint(label.bounds.center());
    QSignalSpy rename(&c,&moon::Canvas::renameRequested);
    mouse(c,QEvent::MouseButtonDblClick,start);
    QCOMPARE(rename.count(),1);
    QCOMPARE(rename.first().first().toString(),label.id);
    QSignalSpy picked(&c,&moon::Canvas::picked);
    c.setTool(moon::Canvas::Tool::Pick);
    mouse(c,QEvent::MouseButtonPress,start,Qt::ControlModifier);
    mouse(c,QEvent::MouseButtonRelease,start,Qt::ControlModifier);
    QCOMPARE(picked.count(),1);
    QCOMPARE(c.tool(),moon::Canvas::Tool::Pan);
    QVERIFY(moves.isEmpty());

    mouse(c,QEvent::MouseButtonPress,start,Qt::ControlModifier);
    mouse(c,QEvent::MouseMove,start+delta,Qt::ControlModifier);
    QTest::keyClick(&c,Qt::Key_Escape);
    mouse(c,QEvent::MouseButtonRelease,start+delta);
    QVERIFY(moves.isEmpty());
    QCOMPARE(s.labels.at(index).position,label.position);
    QCOMPARE(s.labels.at(index).manual,label.manual);

    const auto edits = p.edits();
    mouse(c,QEvent::MouseButtonPress,start,Qt::ControlModifier);
    mouse(c,QEvent::MouseMove,start+delta,Qt::ControlModifier);
    const auto moved = label.position + delta/c.scale();
    QVERIFY(QLineF(moved,s.labels.at(index).position).length()<.001);
    QTest::keyRelease(&c,Qt::Key_Control);
    mouse(c,QEvent::MouseMove,start+delta*2,Qt::ControlModifier);
    mouse(c,QEvent::MouseButtonRelease,start+delta*2);
    QCOMPARE(moves.count(),1);
    QCOMPARE(moves.first().first().toString(),label.id);
    QVERIFY(QLineF(moved,moves.first().last().toPointF()).length()<.001);
    QCOMPARE(p.edits(),edits);
    QSignalSpy hidden(&c,&moon::Canvas::hideRequested);
    QTest::keyClick(&c,Qt::Key_Backspace);
    QCOMPARE(hidden.count(),1);
    QCOMPARE(hidden.first().first().toString(),label.id);
    QTest::keyClick(&c,Qt::Key_Backspace);
    QCOMPARE(hidden.count(),1);
}

inline void captionActions(moon::Project project, moon::Scene scene) {
    using namespace moon;
    const auto found=std::find_if(scene.labels.cbegin(),scene.labels.cend(),[&](const Label &l){
        const auto pixel=l.bounds.center();
        return l.visible && QRectF(project.image.rect()).contains(pixel) &&
               !scene.map.overviewRect().contains(pixel) && scene.hit(pixel)==l.id;
    });
    QVERIFY(found!=scene.labels.cend());
    const auto label=*found;
    const auto pixel=label.bounds.center();
    const QJsonObject brush{{"kind","paint"},{"radius",60},{"points",QJsonArray{QJsonValue(pair(pixel))}}};
    project.json["recognition_mask"]=QJsonObject{{"operations",QJsonArray{brush}}};
    Canvas c;
    c.resize(640,480);
    c.setDocument(&project,&scene);
    c.show();
    QVERIFY(QTest::qWaitForWindowExposed(&c));
    const auto start=c.viewPoint(pixel);
    auto click=[&](Qt::MouseButton button,Qt::KeyboardModifiers keys={}) {
        mouse(c,QEvent::MouseButtonPress,start,keys,button);
        mouse(c,QEvent::MouseButtonRelease,start,keys,button);
    };
    QSignalSpy details(&c,&Canvas::detailsRequested),hide(&c,&Canvas::hideRequested);
    QSignalSpy rename(&c,&Canvas::renameRequested),moves(&c,&Canvas::labelMoved);

    // The mask is only a preview. Selection, double-click and context menus
    // work through it and a modifier click alone does not create an edit.
    const auto unselected=c.grab().toImage();
    click(Qt::LeftButton,Qt::ControlModifier);
    QVERIFY(c.grab().toImage()!=unselected);
    QVERIFY(moves.isEmpty());
    click(Qt::LeftButton);
    QTest::keyClick(&c,Qt::Key_Backspace);
    QVERIFY(hide.isEmpty() && details.isEmpty());
    mouse(c,QEvent::MouseButtonDblClick,start);
    QCOMPARE(rename.count(),1);
    for (auto tool : {Canvas::Tool::Paint,Canvas::Tool::Pick,Canvas::Tool::Pan}) {
        c.setTool(tool);
        if (tool==Canvas::Tool::Pan) c.setShowLabels(false);
        click(Qt::RightButton);
        QVERIFY(!c.findChild<QMenu *>());
    }
    c.setShowLabels(true);
    mouse(c,QEvent::MouseButtonPress,start,{},Qt::RightButton);
    mouse(c,QEvent::MouseMove,start+QPointF(55,20),{},Qt::RightButton);
    mouse(c,QEvent::MouseButtonRelease,start,{},Qt::RightButton);
    QVERIFY(!c.findChild<QMenu *>());
    click(Qt::RightButton);
    auto *menu=c.findChild<QMenu *>();
    QVERIFY(menu && menu->isVisible() && !menu->actions().isEmpty());
    QVERIFY(details.isEmpty());
    menu->actions().first()->trigger();
    menu->hide();
    QCOMPARE(details.count(),1);
    QCOMPARE(details.takeFirst().first().toString(),label.id);

    c.setTool(Canvas::Tool::Info);
    mouse(c,QEvent::MouseButtonPress,start);
    mouse(c,QEvent::MouseMove,start+QPointF(55,20));
    mouse(c,QEvent::MouseMove,start);
    mouse(c,QEvent::MouseButtonRelease,start);
    click(Qt::LeftButton,Qt::ShiftModifier);
    mouse(c,QEvent::MouseButtonPress,start);
    mouse(c,QEvent::MouseButtonRelease,start,{},Qt::MiddleButton);
    mouse(c,QEvent::MouseButtonRelease,start);
    QVERIFY(details.isEmpty());
    click(Qt::LeftButton);
    QCOMPARE(details.count(),1);
    QTest::keyClick(&c,Qt::Key_Escape);
    QCOMPARE(c.tool(),Canvas::Tool::Pan);

    click(Qt::LeftButton,Qt::ControlModifier);
    project.setStyle("label_opacity",0.);
    scene.refresh(project);
    c.refreshLayers();
    QTest::keyClick(&c,Qt::Key_Backspace);
    QVERIFY(hide.isEmpty());
    mouse(c,QEvent::MouseButtonDblClick,start);
    QCOMPARE(rename.count(),1);
    c.setTool(Canvas::Tool::Info);
    QCOMPARE(c.tool(),Canvas::Tool::Pan);
}

inline void drawing(moon::Canvas &c) {
    using Tool = moon::Canvas::Tool;
    c.fit();
    const QPointF start = c.viewPoint({200,270});
    const QPointF end = c.viewPoint({330,300});
    QSignalSpy strokes(&c,&moon::Canvas::maskAdded);
    c.setTool(Tool::Paint);
    c.setBrushDiameter(50);
    mouse(c,QEvent::MouseButtonPress,start);
    mouse(c,QEvent::MouseMove,end,{},Qt::NoButton);
    mouse(c,QEvent::MouseButtonRelease,end);
    QVERIFY(strokes.isEmpty()); // a lost mouse grab cancels a partial stroke
    mouse(c,QEvent::MouseButtonPress,start);
    mouse(c,QEvent::MouseMove,end);
    QVERIFY(strokes.isEmpty());
    QTest::keyClick(&c,Qt::Key_Escape);
    mouse(c,QEvent::MouseButtonRelease,end);
    QVERIFY(strokes.isEmpty());
    QCOMPARE(c.tool(), Tool::Paint);
    QTest::keyPress(&c,Qt::Key_Space);
    mouse(c,QEvent::MouseButtonPress,start);
    mouse(c,QEvent::MouseMove,end);
    mouse(c,QEvent::MouseButtonRelease,end);
    QTest::keyRelease(&c,Qt::Key_Space);
    QVERIFY(strokes.isEmpty());
    c.fit();
    mouse(c,QEvent::MouseButtonPress,start);
    mouse(c,QEvent::MouseMove,end);
    mouse(c,QEvent::MouseButtonRelease,end);
    QCOMPARE(strokes.count(),1);
    const auto paint = strokes.first().first().toJsonObject();
    QCOMPARE(paint["kind"].toString(),QString("paint"));
    QCOMPARE(paint["radius"].toDouble(),25.);
    QCOMPARE(paint["points"].toArray().size(),2);
    QVERIFY(QLineF(moon::point(paint["points"].toArray().first()),QPointF(200,270)).length()<.001);
    c.setTool(Tool::Erase);
    mouse(c,QEvent::MouseButtonPress,start);
    mouse(c,QEvent::MouseButtonRelease,start);
    QCOMPARE(strokes.count(),2);
    const auto erased=strokes.last().first().toJsonObject();
    QCOMPARE(erased["kind"].toString(),QString("erase"));
    const auto single=erased["points"].toArray();
    QCOMPARE(single.size(),1);
    QCOMPARE(single.first().toArray().size(),2);
    QVERIFY(QLineF(moon::point(single.first()),QPointF(200,270)).length()<.001);
    c.setTool(Tool::Polygon);
    for (auto pt : {start,end,c.viewPoint({200,420})}) {
        mouse(c,QEvent::MouseButtonPress,pt);
        mouse(c,QEvent::MouseButtonRelease,pt);
    }
    QTest::keyClick(&c,Qt::Key_Return);
    QCOMPARE(strokes.count(),3);
    QCOMPARE(strokes.last().first().toJsonObject()["kind"].toString(),QString("polygon"));
    QCOMPARE(strokes.last().first().toJsonObject()["points"].toArray().size(),3);
    QSignalSpy cancelled(&c,&moon::Canvas::cancelled);
    QTest::keyClick(&c,Qt::Key_Escape);
    QCOMPARE(cancelled.count(),1);
    QCOMPARE(c.tool(),Tool::Pan);
    QSignalSpy selected(&c,&moon::Canvas::candidateSelected);
    MNCandidate candidate{};
    candidate.x = 200;
    candidate.y = 270;
    candidate.major = candidate.minor = 17;
    c.setCandidates({candidate});
    mouse(c,QEvent::MouseMove,start,{},Qt::NoButton);
    QCOMPARE(c.cursor().shape(),Qt::PointingHandCursor);
    mouse(c,QEvent::MouseMove,end,{},Qt::NoButton);
    QCOMPARE(c.cursor().shape(),Qt::OpenHandCursor);
    mouse(c,QEvent::MouseButtonPress,start);
    mouse(c,QEvent::MouseButtonRelease,start);
    QCOMPARE(selected.count(),1);
    QCOMPARE(selected.first().first().toInt(),0);
}

inline void decorations(moon::Canvas &c, moon::Project &p, moon::Scene &s) {
    // Both map decorations use the same modifier drag as labels, with clamped bounds.
    p.setStyle("overview_enabled",true);
    p.setStyle("elevation_enabled",true);
    p.setStyle("legend_position",moon::pair({600,500}));
    s.refresh(p);
    c.setDocument(&p,&s);
    QSignalSpy changes(&c,&moon::Canvas::decorationMoved);
    for (const auto &key : {QStringLiteral("overview_position"),QStringLiteral("legend_position")}) {
        const auto box = [&]{return key=="overview_position" ? s.map.overviewRect() : s.map.legendRect();};
        const auto original = box();
        QVERIFY(!original.isEmpty());
        const auto position = c.viewPoint(original.center());
        const QPointF delta(32,24);
        mouse(c,QEvent::MouseButtonPress,position);
        mouse(c,QEvent::MouseMove,position+delta);
        mouse(c,QEvent::MouseButtonRelease,position+delta);
        QVERIFY(changes.isEmpty());
        QCOMPARE(box(),original);
        c.fit();
        mouse(c,QEvent::MouseButtonPress,position,Qt::ControlModifier);
        mouse(c,QEvent::MouseMove,position+delta,Qt::ControlModifier);
        const auto preview = box();
        QVERIFY(preview!=original);
        QFocusEvent lost(QEvent::FocusOut);
        QApplication::sendEvent(&c,&lost);
        mouse(c,QEvent::MouseMove,position+2*delta,Qt::ControlModifier);
        mouse(c,QEvent::MouseButtonRelease,position+2*delta);
        QCOMPARE(box(),preview);
        QCOMPARE(changes.count(),1);
        QCOMPARE(changes.takeFirst().first().toString(),key);
        const auto next = c.viewPoint(box().center());
        mouse(c,QEvent::MouseButtonPress,next,Qt::ControlModifier);
        mouse(c,QEvent::MouseMove,{10000,10000},Qt::ControlModifier);
        QCOMPARE(box().bottomRight(),QPointF(p.image.width(),p.image.height()));
        QTest::keyClick(&c,Qt::Key_Escape);
        QCOMPARE(box(),preview);
        QVERIFY(changes.isEmpty());
    }
}
} // namespace canvas_tests

inline void testCanvas(moon::Project &project, moon::Scene &scene) {
    canvas_tests::settings();
    if (QTest::currentTestFailed()) return;
    moon::Scene local = scene;
    moon::Canvas c;
    c.resize(820,655);
    c.show();
    QApplication::processEvents();
    auto open = c.findChild<QPushButton *>("welcomeOpen");
    auto demo = c.findChild<QPushButton *>("welcomeDemo");
    QVERIFY(open && demo && open->isVisible() && demo->isVisible());
    QSignalSpy opened(&c,&moon::Canvas::openRequested);
    QSignalSpy examples(&c,&moon::Canvas::demoRequested);
    QTest::mouseClick(open,Qt::LeftButton);
    QTest::mouseClick(demo,Qt::LeftButton);
    QCOMPARE(opened.count(),1);
    QCOMPARE(examples.count(),1);
    c.setDocument(&project,&local);
    QVERIFY(!open->isVisible() && !demo->isVisible());
    canvas_tests::navigation(c,project,local);
    if (!QTest::currentTestFailed()) canvas_tests::captionActions(project,scene);
    if (!QTest::currentTestFailed()) canvas_tests::drawing(c);
    moon::Project copy = project;
    if (!QTest::currentTestFailed()) canvas_tests::decorations(c,copy,local);
}

inline void testCatalogUpdate(const moon::Catalog &base) {
    using namespace moon;
    // Two shapefile rows exercise the official field names and native date format
    // without a network request or a pre-existing user cache.
    const QList<QPair<QByteArray,QByteArray>> fields{
        {"approval","Adopted by IAU"},{"name","Tycho"},{"center_lat","-43.2958"},
        {"center_lon","348.7847"},{"link","https://planetarynames.wr.usgs.gov/Feature/6163/"},
        {"type","Crater, craters"},{"diameter","85.3"},{"origin","Updated origin"},{"approvaldt","20260123"}};
    const int header = 33 + int(fields.size()) * 32;
    QByteArray dbf(header,'\0'), row(" ");
    for (int i=0; i<fields.size(); ++i) {
        const auto &field = fields.at(i);
        const int pos = 32*(i+1);
        dbf.replace(pos,field.first.size(),field.first);
        dbf[pos+16] = char(field.second.size());
        row += field.second;
    }
    qToLittleEndian<quint32>(2,dbf.data()+4);
    qToLittleEndian<quint16>(header,dbf.data()+8);
    qToLittleEndian<quint16>(row.size(),dbf.data()+10);
    dbf[header-1] = 0x0d;
    dbf += row;
    dbf += row.replace(1,14,"Pending       ");
    auto task = makeTask();
    QJsonObject details;
    const auto names = parseCatalogDBF(dbf,base,task.get(),&details);
    QVERIFY(!names.isEmpty());
    QCOMPARE(names.first().id,QString("6163"));
    QCOMPARE(names.first().chinese,base.find("6163")->chinese);
    QVERIFY(std::abs(names.first().lon + 11.2153)<1e-6);
    QCOMPARE(details["6163"].toObject()["approval_year"].toInt(),2026);
    QCOMPARE(details["6163"].toObject()["origin"].toString(),QString("Updated origin"));
    QVERIFY(details.contains("landing:apollo-11"));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,parseCatalogDBF(dbf.chopped(1),base,task.get()));
    mn_task_cancel(task.get());
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,parseCatalogDBF(dbf,base,task.get()));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,updatedCatalog(base,task.get()));
    QTemporaryDir cache;
    QVERIFY(cache.isValid());
    Catalog restored = base;
    QVERIFY(!loadCachedCatalog(restored,cache.path()));
    saveCachedCatalog(names,details,cache.path());
    QVERIFY(loadCachedCatalog(restored,cache.path()));
    QCOMPARE(restored.features.size(),names.size());
    QCOMPARE(restored.details,details);
    QVERIFY(restored.find("6163") && restored.find("landing:apollo-11"));
    QVERIFY(!restored.find("1296"));
    QFile broken(cache.filePath("usgs-moon-v1.json"));
    QVERIFY(broken.open(QIODevice::WriteOnly));
    broken.write("{");
    broken.close();
    QVERIFY(!loadCachedCatalog(restored,cache.path()));
    QCOMPARE(restored.details,details);
}
