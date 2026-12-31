// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "CanvasTests.h"
#include "Window.h"
#include <QAction>
#include <QFutureWatcher>
#include <QListWidget>
#include <QMenuBar>
#include <QPaintEvent>
#include <QPaintEngine>
#include <QPainter>
#include <QPixmapCache>
#include <QTabWidget>
#include <QToolButton>

namespace canvas_tests {
inline void selectionTools(moon::Project &project,moon::Scene &scene) {
    using namespace moon;
    using Tool=Canvas::Tool;
    Canvas canvas;
    canvas.resize(600,440);
    canvas.show();
    canvas.setDocument(&project,&scene);
    QCOMPARE(canvas.visiblePhotoRect(),QRectF(project.image.rect()));
    canvas.actualSize();
    canvas.centerOn({400,400});
    QCOMPARE(canvas.visiblePhotoRect(),QRectF(100,180,600,440));
    QSignalSpy regions(&canvas,&Canvas::regionPicked);
    canvas.setTool(Tool::Region);
    mouse(canvas,QEvent::MouseButtonPress,{425,260});
    mouse(canvas,QEvent::MouseMove,{110,45});
    mouse(canvas,QEvent::MouseButtonRelease,{110,45});
    QCOMPARE(regions.count(),1);
    QCOMPARE(regions.first().at(0).toRectF(),QRectF(210,225,315,215));
    QCOMPARE(canvas.tool(),Tool::Pan);
    canvas.setTool(Tool::Region);
    mouse(canvas,QEvent::MouseButtonPress,{300,200});
    QTest::keyClick(&canvas,Qt::Key_Escape);
    mouse(canvas,QEvent::MouseButtonRelease,{420,200});
    QCOMPARE(regions.count(),1);
    QCOMPARE(canvas.tool(),Tool::Pan);

    canvas.centerOn({0,0});
    QCOMPARE(canvas.visiblePhotoRect(),QRectF(0,0,300,220));
    canvas.setTool(Tool::Region);
    mouse(canvas,QEvent::MouseButtonPress,{520,390});
    mouse(canvas,QEvent::MouseButtonRelease,{50,35});
    QCOMPARE(regions.last().at(0).toRectF(),QRectF(0,0,220,170));

    MNCandidate a{},b{};
    a.x=60; a.y=40; a.major=22; a.minor=12;
    b.x=165; b.y=110; b.major=45; b.minor=22; b.angle=90;
    canvas.setCandidates({a,b});
    QSignalSpy chosen(&canvas,&Canvas::candidateSelected);
    auto click=[&](QPointF photo){
        const auto pos=canvas.viewPoint(photo);
        mouse(canvas,QEvent::MouseButtonPress,pos);
        mouse(canvas,QEvent::MouseButtonRelease,pos);
    };
    click({165,155});
    QVERIFY(chosen.isEmpty());
    canvas.setCandidateOutlines(true);
    click({165,155});
    QCOMPARE(chosen.count(),1);
    QCOMPARE(chosen.first().at(0).toInt(),1);
    QSignalSpy moved(&canvas,&Canvas::candidateRepicked);
    canvas.setTool(Tool::Repick);
    click({-1,100});
    QVERIFY(moved.isEmpty());
    QCOMPARE(canvas.tool(),Tool::Repick);
    click({147,132});
    QCOMPARE(moved.count(),1);
    QCOMPARE(moved.first().at(0).toInt(),1);
    QCOMPARE(moved.first().at(1).toPointF(),QPointF(147,132));
    QCOMPARE(canvas.tool(),Tool::Pan);
    b.method=4;
    canvas.setCandidates({a,b});
    click({165,155});
    QCOMPARE(chosen.count(),1); // A manual center must not retain its old rim.
    canvas.setShowCandidates(false);
    click({60,40});
    QCOMPARE(chosen.count(),1);
    canvas.setShowCandidates(true);
    canvas.setTool(Tool::Repick);
    canvas.selectCandidate(1);
    QCOMPARE(canvas.tool(),Tool::Pan);

    canvas.fit();
    QSignalSpy picked(&canvas,&Canvas::picked);
    canvas.setTool(Tool::Pick);
    click({double(project.image.width()),100});
    QVERIFY(picked.isEmpty());
    click({250,150});
    QCOMPARE(picked.count(),1);
    canvas.setTool(Tool::Paint);
    canvas.setShowMask(false);
    QCOMPARE(canvas.tool(),Tool::Pan);
    canvas.setTool(Tool::Info);
    canvas.setShowLabels(false);
    QCOMPARE(canvas.tool(),Tool::Pan);
    canvas.setTool(Tool::Info);
    QCOMPARE(canvas.tool(),Tool::Pan);

    // Both endpoints are photo coordinates, even if the view changes
    // between pressing and releasing the mouse.
    canvas.actualSize();
    canvas.centerOn({400,400});
    const QPointF start{220,140}, end{420,310};
    canvas.setTool(Tool::Region);
    mouse(canvas,QEvent::MouseButtonPress,start);
    wheel(&canvas,120,0,Qt::NoScrollPhase,end);
    QCOMPARE(canvas.scale(),1.2);
    mouse(canvas,QEvent::MouseButtonRelease,end);
    QCOMPARE(regions.last().first().toRectF(),QRectF(320,320,200,170));

    QSignalSpy strokes(&canvas,&Canvas::maskAdded);
    canvas.setShowMask(true);
    canvas.setTool(Tool::Paint);
    const auto first=canvas.photoPoint(start);
    mouse(canvas,QEvent::MouseButtonPress,start);
    wheel(&canvas,-120,0,Qt::NoScrollPhase,end);
    QCOMPARE(canvas.scale(),1.);
    mouse(canvas,QEvent::MouseButtonRelease,end);
    QCOMPARE(strokes.count(),1);
    const auto paint=strokes.first().first().toJsonObject();
    const auto points=paint["points"].toArray();
    QCOMPARE(point(points.first()),first);
    QCOMPARE(point(points.last()),QPointF(520,490));

    // An incremental erase, full replay and undo must agree pixel for pixel.
    auto copy=project;
    copy.json["recognition_mask"]=QJsonObject{{"operations",QJsonArray{paint}}};
    canvas.setDocument(&copy,&scene);
    canvas.setShowAnchors(false);
    canvas.actualSize();
    canvas.centerOn({400,400});
    const auto painted=canvas.grab().toImage();
    const QJsonObject erase{{"kind","erase"},{"radius",15},{"points",QJsonArray{points.last()}}};
    copy.json["recognition_mask"]=QJsonObject{{"operations",QJsonArray{paint,erase}}};
    canvas.refresh(false);
    const auto erased=canvas.grab().toImage();
    QVERIFY(erased!=painted);
    canvas.setShowMask(false);
    canvas.setShowMask(true);
    QCOMPARE(canvas.grab().toImage(),erased);
    copy.json["recognition_mask"]=QJsonObject{{"operations",QJsonArray{paint}}};
    canvas.refresh(false);
    QCOMPARE(canvas.grab().toImage(),painted);

    // Replace a stroke without changing the count, then pan to its new bounds.
    auto replacement=paint;
    replacement["radius"]=6;
    replacement["points"]=QJsonArray{pair({40,40}),pair({55,65})};
    copy.json["recognition_mask"]=QJsonObject{{"operations",QJsonArray{replacement}}};
    canvas.refresh(false);
    const auto outside=canvas.grab().toImage();
    canvas.setShowMask(false);
    QCOMPARE(canvas.grab().toImage(),outside);
    canvas.setShowMask(true);
    canvas.centerOn({48,51});
    const auto inside=canvas.grab().toImage();
    canvas.setShowMask(false);
    QVERIFY(canvas.grab().toImage()!=inside);
    canvas.setShowMask(true);
    QCOMPARE(canvas.grab().toImage(),inside);

    // Extending a freehand stroke must invalidate the old and new cursor,
    // without repainting the beginning of the stroke or losing its samples.
    canvas.setDocument(&project,&scene);
    canvas.actualSize();
    canvas.setTool(Tool::Paint);
    canvas.setBrushDiameter(12);
    mouse(canvas,QEvent::MouseButtonPress,{80,200});
    for (int i=1; i<=120; ++i) mouse(canvas,QEvent::MouseMove,{80.+3*i,200.+2*(i%2)});
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));
    QApplication::processEvents();
    struct Damage : QObject {
        QRect rect;
        bool eventFilter(QObject *,QEvent *event) override {
            if (event->type()==QEvent::Paint) rect=static_cast<QPaintEvent *>(event)->rect();
            return false;
        }
    } damage;
    canvas.installEventFilter(&damage);
    mouse(canvas,QEvent::MouseMove,{444,202});
    QTRY_VERIFY(!damage.rect.isEmpty());
    QVERIFY(damage.rect.contains(434,200) && damage.rect.contains(450,202));
    QVERIFY(!damage.rect.contains(80,200));
    mouse(canvas,QEvent::MouseButtonRelease,{444,202});
    QCOMPARE(strokes.last().first().toJsonObject()["points"].toArray().size(),122);
}

inline void continuousNavigation(const moon::Scene &source) {
    using namespace moon;
    Project project;
    project.image=QImage(800,800,QImage::Format_RGBA8888);
    project.image.fill(QColor(28,28,28));
    {
        QPainter p(&project.image);
        for (int x=0; x<800; x+=4) p.fillRect(x,0,2,800,QColor(120,120,120));
    }
    const auto caption=std::find_if(source.labels.cbegin(),source.labels.cend(),[](const Label &l) {
        return l.visible && l.bounds.width()<180;
    });
    QVERIFY(caption!=source.labels.cend());
    auto at=[&](QPointF position) {
        Label l=*caption;
        l.position+=position-l.bounds.center();
        l.bounds.moveCenter(position);
        l.anchor=position;
        l.landing=true;
        l.rim={};
        l.leader={};
        return l;
    };
    Scene scene;
    scene.map.rebuild(project);
    scene.labels={at({400,400}),at({100,400})};
    // Both ends of this horizontal leader fall outside the zoomed view.
    scene.labels.last().leader=QLineF(100,440,700,440);
    Canvas canvas;
    canvas.resize(320,240);
    canvas.setDocument(&project,&scene);
    canvas.show();
    QVERIFY(QTest::qWaitForWindowExposed(&canvas));

    // Count submitted caption bitmaps: clipping only the final pixels would
    // still rasterize both labels, even when one is completely off screen.
    struct Capture : QPaintEngine {
        Capture() : QPaintEngine(AllFeatures) {}
        int captions=0;
        Type type() const override { return User; }
        bool begin(QPaintDevice *) override { captions=0; return true; }
        bool end() override { return true; }
        void updateState(const QPaintEngineState &) override {}
        void drawPath(const QPainterPath &) override {}
        void drawPolygon(const QPoint *,int,PolygonDrawMode) override {}
        void drawPolygon(const QPointF *,int,PolygonDrawMode) override {}
        void drawImage(const QRectF &,const QImage &,const QRectF &,Qt::ImageConversionFlags) override {}
        void drawPixmap(const QRectF &,const QPixmap &,const QRectF &) override { ++captions; }
    };
    struct Probe : QImage {
        Probe() : QImage(320,240,QImage::Format_RGB32) {}
        mutable Capture capture;
        QPaintEngine *paintEngine() const override { return &capture; }
    } probe;
    auto submitted=[&] {
        canvas.render(&probe);
        return probe.capture.captions;
    };
    QCOMPARE(submitted(),2);
    canvas.actualSize();
    QTRY_COMPARE(submitted(),1);
    const auto centre=canvas.view().centre;
    QTest::keyClick(&canvas,Qt::Key_Right);
    QTest::keyClick(&canvas,Qt::Key_Down);
    QVERIFY(canvas.view().centre.x()>centre.x() && canvas.view().centre.y()>centre.y());
    QTest::keyClick(&canvas,Qt::Key_Left);
    QTest::keyClick(&canvas,Qt::Key_Up);
    QTest::keyClick(&canvas,Qt::Key_PageDown);
    QCOMPARE(canvas.view().centre,centre+QPointF(0,canvas.height()));
    QTest::keyClick(&canvas,Qt::Key_PageUp);
    QCOMPARE(canvas.view().centre,centre);
    QPixmapCache::clear();

    // Inputs can arrive before the first queued repaint. Each pixel delta
    // must use its own cursor, even when the cursor moves during the burst.
    wheel(&canvas,0,0,Qt::ScrollBegin);
    for (int i=1; i<=24; ++i) {
        const QPointF cursor(125+i*2.5,100+i*1.25);
        const auto pixel=canvas.photoPoint(cursor);
        wheel(&canvas,0,9,Qt::ScrollUpdate,cursor,i);
        QVERIFY(QLineF(canvas.viewPoint(pixel),cursor).length()<1e-7);
    }
    wheel(&canvas,0,0,Qt::ScrollEnd);
    QVERIFY(std::abs(canvas.scale()-std::pow(1.2,(24*9-12)/120.))<1e-10);
    const QPointF start(160,120);
    const auto pixel=canvas.photoPoint(start);
    mouse(canvas,QEvent::MouseButtonPress,start);
    for (int i=1; i<=12; ++i)
        mouse(canvas,QEvent::MouseMove,start+QPointF(2*i,i));
    const auto end=start+QPointF(24,12);
    mouse(canvas,QEvent::MouseButtonRelease,end);
    QVERIFY(QLineF(canvas.viewPoint(pixel),end).length()<1e-7);

    // Compare against the original full-photo clip and final transform.
    // This also checks that the offscreen caption's crossing leader survives.
    auto reference=canvas.grab();
    const auto moving=reference.toImage();
    {
        QPainter p(&reference);
        p.translate(canvas.viewPoint({}));
        p.scale(canvas.scale(),canvas.scale());
        p.setClipRect(project.image.rect());
        scene.paint(p);
    }
    const auto still=reference.toImage();
    QVERIFY(moving!=still);
    QTRY_COMPARE(canvas.grab().toImage(),still);
    scene.labels.last().leader={};
    QVERIFY(canvas.grab().toImage()!=still);

    // With no text job to trigger another paint, the first settled frame
    // must already contain a native-resolution mask on high-DPI displays.
    canvas.setShowLabels(false);
    const QJsonObject spot{{"kind","paint"},{"radius",19.5},{"points",QJsonArray{QJsonValue(pair({400,400}))}}};
    project.json["recognition_mask"]=QJsonObject{{"operations",QJsonArray{spot}}};
    canvas.refresh(false);
    wheel(&canvas,15);
    const auto rough=canvas.grab().toImage();
    QTRY_VERIFY(canvas.grab().toImage()!=rough);
    const auto settled=canvas.grab().toImage();
    canvas.setShowMask(false);
    canvas.setShowMask(true);
    QCOMPARE(canvas.grab().toImage(),settled);

    // A partially visible caption can be kept at the current screen position.
    // A wider viewport must recover the part that was outside the cache.
    canvas.setDocument(nullptr,nullptr);
    scene.labels.removeLast();
    QPixmapCache::clear();
    const auto render=[&](int width) {
        QImage result(width,800,QImage::Format_RGB32);
        QPainter p(&result);
        p.setClipRect(result.rect());
        scene.paint(p);
        p.end();
        return result;
    };
    const auto full=render(800);
    QPixmapCache::clear();
    QList<std::shared_ptr<const QPixmap>> display;
    QObject owner;
    const QRectF half(0,0,400,800);
    QVERIFY(scene.prepareCaptions({},half,&owner,display));
    QTRY_COMPARE(display.size(),1);
    QVERIFY(display.first()->width()<scene.labels.first().bounds.width());
    QCOMPARE(render(400),full.copy(half.toRect()));
    display.clear();
    QVERIFY(!scene.prepareCaptions({},half,&owner,display));
    QCOMPARE(display.size(),1);
    QPixmapCache::clear();
    QCOMPARE(render(400),full.copy(half.toRect()));
    QCOMPARE(render(800),full);

    // A highly magnified name uses a capped glyph raster. Keep just its
    // visible source pixels without changing the subpixel sampling position.
    const auto bounds=scene.labels.front().bounds;
    for (double area : {410000.,1900000.}) for (double x : {.12,.5,.86}) {
        const double zoom=std::sqrt(area/(bounds.width()*bounds.height()));
        display.clear();
        QPixmapCache::clear();
        QTransform device;
        device.translate(189.43,84.39);
        device.scale(zoom,zoom);
        device.translate(-bounds.x()-bounds.width()*x,-bounds.center().y());
        const QRect viewport(0,0,380,170);
        auto magnified=[&] {
            QImage result(viewport.size(),QImage::Format_RGB32);
            result.fill(Qt::black);
            QPainter p(&result);
            p.setRenderHints(QPainter::Antialiasing|QPainter::SmoothPixmapTransform);
            p.setClipRect(viewport);
            p.setTransform(device);
            scene.paint(p);
            p.end();
            return result;
        };
        const auto uncropped=magnified();
        QPixmapCache::clear();
        const auto clip=device.inverted().mapRect(QRectF(viewport));
        QVERIFY(scene.prepareCaptions(device,clip,&owner,display));
        QTRY_COMPARE(display.size(),1);
        QVERIFY(display.front()->width()*display.front()->height()<500000);
        QCOMPARE(magnified(),uncropped);

        // Grabbing the widget changes the device origin, not its visible
        // text. Whole-pixel translations can reuse this exact crop.
        display.clear();
        device=QTransform(zoom,0,0,zoom,device.dx()+42,device.dy()-18);
        QVERIFY(!scene.prepareCaptions(device,clip,&owner,display));
        QCOMPARE(display.size(),1);
    }

    // Simulate a newly published layout. Only the text needs to sharpen:
    // the photo is already smooth and no label can disappear for a frame.
    display.clear();
    QPixmapCache::clear();
    scene.labels.first().anchor={-100,-100};
    scene.warmPreviews();
    QVERIFY(scene.hasPreviews());
    Canvas first;
    first.resize(320,240);
    first.setShowMask(false);
    first.setDocument(&project,&scene);
    auto frame=first.grab();
    const auto initial=frame.toImage();
    auto *job=first.findChild<QFutureWatcherBase *>();
    QVERIFY(job);
    first.refreshLayers();
    QVERIFY(!job->isCanceled());
    auto referenceFrame=[&](bool labels) {
        QPainter p(&frame);
        p.fillRect(first.rect(),QColor("#11151b"));
        p.translate(first.viewPoint({}));
        p.scale(first.scale(),first.scale());
        p.setClipRect(project.image.rect());
        scene.paint(p,labels);
        p.end();
        return frame.toImage();
    };
    const auto bare=referenceFrame(false);
    QVERIFY(initial!=bare);
    const QRect top(0,0,bare.width(),bare.height()/4);
    QCOMPARE(initial.copy(top),bare.copy(top));
    QTRY_VERIFY(!first.findChild<QFutureWatcherBase *>());
    QCOMPARE(first.grab().toImage(),referenceFrame(true));
    QPixmapCache::clear();
    first.refresh();
    first.grab();
    QVERIFY(first.findChild<QFutureWatcherBase *>());
}

inline void enterName(QComboBox *box,const char *name) {
    box->setFocus();
    auto *edit=box->lineEdit();
    edit->selectAll();
    QTest::keyClicks(edit,name);
    QTest::keyClick(edit,Qt::Key_Return);
}

inline void candidateWorkflow() {
    using namespace moon;
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QImage rings(520,360,QImage::Format_RGBA8888);
    rings.fill(QColor(72,72,72));
    QPainter painter(&rings);
    painter.setPen(QPen(QColor(215,215,215),3));
    for (int x:{130,390}) painter.drawEllipse(QPoint(x,180),35,35);
    painter.end();
    const auto path=temp.filePath("rings.png");
    QVERIFY(rings.save(path));
    Window w;
    QVERIFY(w.open(path));
    w.resize(1100,720);
    w.show();
    QVERIFY(QTest::qWaitForWindowExposed(&w));
    auto *tabs=w.findChild<QTabWidget *>("panels");
    auto *canvas=w.findChild<Canvas *>("canvas");
    auto *review=w.findChild<QToolButton *>("craterReview");
    auto *find=w.findChild<QPushButton *>("detectCraters");
    auto *list=w.findChild<QListWidget *>("candidates");
    auto *names=w.findChild<QComboBox *>("candidateSearch");
    auto *repick=w.findChild<QPushButton *>("repickCandidate");
    auto *remove=w.findChild<QPushButton *>("removeCandidate");
    auto *confirm=w.findChild<QPushButton *>("confirmCandidate");
    auto *footer=w.findChild<QWidget *>("candidateConfirmation");
    auto *viewport=w.findChild<QCheckBox *>("craterViewport");
    QVERIFY(tabs && canvas && review && find && list && names && repick && remove && confirm && footer && viewport);
    review->click();
    QVERIFY(!confirm->isEnabled());
    find->click();
    QTRY_VERIFY_WITH_TIMEOUT(tabs->isEnabled(),10000);
    QCOMPARE(list->count(),2);
    QVERIFY(footer->isVisible() && footer->height()<=150);
    QCOMPARE(list->currentRow(),0);
    enterName(names,"Hadley");
    QCOMPARE(names->currentData().toString(),QString("9628"));
    QVERIFY(confirm->isEnabled());
    list->setCurrentRow(1);
    QVERIFY(!confirm->isEnabled());
    QVERIFY(names->currentText().isEmpty());
    enterName(names,"Hadley C");
    repick->click();
    QCOMPARE(canvas->tool(),Canvas::Tool::Repick);
    QTest::keyClick(canvas,Qt::Key_Escape);
    QVERIFY(confirm->isEnabled());
    repick->click();
    const auto pos=canvas->viewPoint({349,165});
    mouse(*canvas,QEvent::MouseButtonPress,pos);
    mouse(*canvas,QEvent::MouseButtonRelease,pos);
    QCOMPARE(list->currentRow(),1);
    QCOMPARE(list->currentItem()->data(Qt::UserRole).toInt(),4);
    QVERIFY(confirm->isEnabled());
    confirm->click();
    QCOMPARE(w.document().anchors().size(),1);
    const auto pointData=w.document().anchors().first().toObject();
    QCOMPARE(pointData["id"].toString(),QString("9628"));
    QVERIFY(QLineF(point(pointData["pixel"]),QPointF(349,165)).length()<.001);
    QCOMPARE(list->count(),2);
    tabs->setCurrentIndex(1);
    tabs->setCurrentIndex(0);
    QCOMPARE(list->currentRow(),1);
    remove->click();
    QCOMPARE(list->count(),1);
    QVERIFY(!confirm->isEnabled());
    QCOMPARE(w.document().anchors().first().toObject(),pointData);

    // The cropped detector still returns original image coordinates.
    viewport->click();
    QVERIFY(w.document().json["crater_detection"].toObject()["viewport"].toBool());
    canvas->zoomBy(3);
    canvas->centerOn({390,180});
    find->click();
    QTRY_VERIFY_WITH_TIMEOUT(tabs->isEnabled(),10000);
    QCOMPARE(list->count(),1);
    QVERIFY(QLineF(list->item(0)->data(Qt::UserRole+1).toPointF(),QPointF(390,180)).length()<5);
    QCOMPARE(w.document().anchors().size(),1);
    QVERIFY(remove->isEnabled());
    list->setFocus();
    QTest::keyClick(list,Qt::Key_Delete);
    QCOMPARE(list->count(),0);
    QVERIFY(!footer->isVisible());
}

inline void pointWorkflow(const moon::Project &demo) {
    using namespace moon;
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    Project sample=demo;
    Catalog catalog;
    QJsonArray data;
    data.append(QJsonObject{{"id","6163"},{"pixel",pair({10,10})},{"enabled",false}});
    for (const auto *id:{"1296","2990","380","2475","4757","350"}) {
        const auto *f=catalog.find(id);
        QVERIFY(f);
        auto pixel=sample.camera->project(surface(f->lat,f->lon));
        QVERIFY(pixel);
        if (f->id=="380") *pixel+=QPointF(35,-50);
        data.append(QJsonObject{{"id",id},{"pixel",pair(*pixel)}});
    }
    sample.json["anchors"]=data;
    sample.save(temp.filePath("review.moonlabel"));
    Window w;
    QVERIFY(w.open(sample.filePath));
    w.show();
    QVERIFY(QTest::qWaitForWindowExposed(&w));
    auto *tabs=w.findChild<QTabWidget *>("panels");
    auto *manual=w.findChild<QToolButton *>("manualCalibration");
    auto *canvas=w.findChild<Canvas *>("canvas");
    auto *points=w.findChild<QListWidget *>("anchors");
    auto *repick=w.findChild<QPushButton *>("repickPoint");
    auto *clear=w.findChild<QPushButton *>("clearPoints");
    auto *search=w.findChild<QLineEdit *>("featureSearch");
    auto *hits=w.findChild<QListWidget *>("featureResults");
    auto *pick=w.findChild<QPushButton *>("pickPoint");
    auto *solve=w.findChild<QPushButton *>("calibrate");
    auto *undo=w.menuBar()->findChild<QAction *>("undo");
    QVERIFY(tabs && manual && canvas && points && repick && clear && search && hits && pick && solve && undo);
    tabs->setCurrentIndex(0);
    manual->click();
    QCOMPARE(points->count(),7);
    auto *suspect=points->item(3);
    QCOMPARE(suspect->data(Qt::UserRole).toString(),QString("380"));
    QCOMPARE(suspect->foreground().color(),QColor("#ffb36b"));
    QVERIFY(suspect->toolTip().contains("px"));
    QVERIFY(!points->item(0)->toolTip().contains("px"));
    points->setCurrentRow(3);
    repick->click();
    QCOMPARE(canvas->tool(),Canvas::Tool::Pick);
    QVERIFY(!solve->isEnabled());
    const auto location=point(data.at(3).toObject()["pixel"]);
    QVERIFY(QLineF(canvas->view().centre,location).length()<.01);
    search->setFocus();
    search->selectAll();
    QTest::keyClicks(search,"Vaisala");
    QTest::keyClick(search,Qt::Key_Return);
    QCOMPARE(canvas->tool(),Canvas::Tool::Pan);
    QVERIFY(hits->currentItem());
    QCOMPARE(hits->currentItem()->data(Qt::UserRole).toString(),QString("6463"));
    QVERIFY(pick->isEnabled());
    QTest::keyClick(search,Qt::Key_Return);
    QCOMPARE(canvas->tool(),Canvas::Tool::Pick);
    const auto pos=canvas->viewPoint(location);
    mouse(*canvas,QEvent::MouseButtonPress,pos);
    mouse(*canvas,QEvent::MouseButtonRelease,pos);
    QVERIFY(!w.document().camera);
    QCOMPARE(points->count(),8);
    QVERIFY(!pick->isEnabled());
    QVERIFY(search->hasFocus());
    QVERIFY(search->text().isEmpty());
    // Pick the same crater from the list. A correction updates one point.
    QTest::keyClicks(search,"Vaisala");
    QTest::keyClick(search,Qt::Key_Down);
    QCOMPARE(hits->currentRow(),0);
    const auto row=hits->visualItemRect(hits->item(0)).center();
    QTest::mouseClick(hits->viewport(),Qt::LeftButton,{},row);
    QTest::mouseDClick(hits->viewport(),Qt::LeftButton,{},row);
    QCOMPARE(canvas->tool(),Canvas::Tool::Pick);
    const auto next=pos+QPointF(2,1);
    mouse(*canvas,QEvent::MouseButtonPress,next);
    mouse(*canvas,QEvent::MouseButtonRelease,next);
    QCOMPARE(points->count(),8);
    const auto corrected=w.document().anchors().last().toObject();
    QCOMPARE(corrected["id"].toString(),QString("6463"));
    QCOMPARE(point(corrected["pixel"]),canvas->photoPoint(next));
    undo->trigger();
    QCOMPARE(points->count(),8);
    undo->trigger();
    QVERIFY(w.document().camera);
    QCOMPARE(points->count(),7);
    clear->click();
    QVERIFY(!solve->isEnabled());
    QCOMPARE(points->count(),0);
    QVERIFY(!w.document().camera);
    undo->trigger();
    QCOMPARE(w.document().anchors(),data);
    QVERIFY(w.document().camera);
}
} // namespace canvas_tests

inline void testCanvasParity(moon::Project &project,moon::Scene &scene) {
    canvas_tests::selectionTools(project,scene);
    if (!QTest::currentTestFailed()) canvas_tests::continuousNavigation(scene);
    if (!QTest::currentTestFailed()) canvas_tests::candidateWorkflow();
    if (!QTest::currentTestFailed()) canvas_tests::pointWorkflow(project);
}
