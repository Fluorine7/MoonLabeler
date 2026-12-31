// SPDX-License-Identifier: GPL-3.0-or-later
#include "RegistrationMatchTests.h"
#include "SiftWorkspaceTests.h"
#include "Window.h"
#include "LabelFonts.h"
#include "ProjectTests.h"
#include "PixelOpacity.h"
#include "RegistrationTests.h"
#include "ReferenceTests.h"
#include "MapTests.h"
#include "SceneTests.h"
#include "CanvasTests.h"
#include "CaptureTimeTests.h"
#include "MaskHistoryTests.h"
#include "PreferenceTests.h"
#include "InteractionTests.h"
#include "WorkflowParity.h"
#include "AnnotationInteraction.h"
#include "LayerDragTests.h"
#include "CalibrationInteraction.h"
#include "ComputeParity.inl"
#include "RegistrationParity.inl"
#include "ReferenceParity.inl"
#include "SceneParity.inl"
#include "MapParity.inl"
#include "CanvasParity.inl"
#include <QSslSocket>

static void preview(QWidget &window,const QString &name) {
    const auto folder=qEnvironmentVariable("MOON_TEST_PREVIEWS");
    if (folder.isEmpty()) return;
    QApplication::processEvents();
    QVERIFY(window.grab().save(QDir(folder).filePath(name+".png")));
}

class MoonTests : public QObject {
    Q_OBJECT
    moon::Catalog catalog;
    moon::Project demo;
private slots:
    void initTestCase() {
        moon::configureRegistrationThreads();
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("MoonLabelerTests");
        QCoreApplication::setApplicationName("DesktopTests");
        QCoreApplication::setApplicationVersion(moon::desktopVersion);
        QSettings().setValue("locale","zh_CN");
#ifdef Q_OS_MACOS
        QSettings().remove("showToolbar");
#endif
        moon::registerLabelFonts();
        moon::protectSettingsFromWheel();
        demo=moon::Project::load(moon::resource("demo.moonlabel"));
        QVERIFY(demo.camera);
        QCOMPARE(catalog.features.size(),9097);
        QCOMPARE(catalog.byId.size(),catalog.features.size());
        QVERIFY(catalog.find("1296"));
        QCOMPARE(moon::traditional("月球与地球"),QString("月球與地球"));
    }
    void preferences() { testPreferences(); }
    void project() { testProject(demo); }
    void layerOpacity() {
        QCOMPARE(moon::pixels::alpha(.35),89);
        QCOMPARE(moon::pixels::alpha(.65),166);
        // Exercise every 8-bit input and factor, including carries from
        // the neighbouring lane, against the per-channel definition.
        for (int x=0;x<256;++x) for (int a=0;a<256;++a) {
            auto scale=[a](int value){return (value*a+127)/255;};
            const auto before=qRgba(x,255-x,(x*17)%256,255);
            QCOMPARE(moon::pixels::multiply(before,a),qRgba(scale(x),scale(255-x),scale((x*17)%256),a));
        }
    }
    void pngBands() { testPngBands(); }
    void recognitionWorkflow() { testRecognitionWorkflow(demo,catalog); }
    void documentInteraction() { testDocumentInteraction(demo); }
    void annotationInteraction() { testAnnotationInteraction(demo); }
    void layerDrags() { testLayerDrags(demo); }
    void calibrationInteraction() { testCalibrationInteraction(demo); }
    void annotationWorkflow() { testAnnotationWorkflow(); }
    void compute() { testComputeParity(demo); }
    void descriptorMatching() { testRegistrationMatches(); }
    void captureTime() { testCaptureTime(demo); }
    void maskHistory() { testMaskHistory(demo); }
    void siftWorkspace() { testSiftWorkspace(); }
    void registrationParity() { testRegistrationParity(demo,catalog); }
    void referenceParity() { testReferenceParity(demo,catalog); }
    void catalogImport() { testCatalogImport(catalog); }
    void featureDetails() { testFeatureDetails(catalog); }
    void sceneParity() { testSceneParity(demo,catalog); }
    void mapParity() { testMapParity(demo); }
    void canvasParity() {
        auto project=demo;
        moon::Scene scene;
        scene.rebuild(project,catalog);
        testCanvasParity(project,scene);
    }
    void recognition() { testRegistration(demo,catalog); }
    void limbSeed() { testLimbSeed(demo,catalog); }
    void maps() { testMaps(demo); }
    void scene() { testScene(demo,catalog); }
    void canvas() {
        moon::Project copy=demo;
        moon::Scene scene;
        scene.rebuild(copy,catalog);
        testCanvas(copy,scene);
    }
    void actualSizeAtExactFit() {
        moon::Project photo;
        moon::Scene scene;
        moon::Canvas canvas;
        canvas.setAttribute(Qt::WA_DontShowOnScreen);
        canvas.resize(500,400);
        canvas.show();
        QApplication::processEvents();
        photo.image=QImage(canvas.size()-QSize(24,24),QImage::Format_RGB32);
        photo.image.fill(Qt::black);
        canvas.setDocument(&photo,&scene);
        canvas.fit();
        QCOMPARE(canvas.scale(),1.);
        QVERIFY(canvas.view().fitting);
        canvas.actualSize();
        QVERIFY(!canvas.view().fitting);
        canvas.resize(canvas.size()+QSize(80,80));
        QCOMPARE(canvas.scale(),1.);
        canvas.fit();
        QVERIFY(canvas.scale()>1.);
    }
    void update() { testCatalogUpdate(catalog); }
    void reference() { testReference(demo,catalog); }
    void referencePanel() { testReferencePanel(); }
    void toolbar() {
        moon::Window w;
        // A hidden Cocoa window has a synthetic frame and cannot host the
        // system menu. Use the real content geometry in the native smoke test.
        if (QGuiApplication::platformName()!="cocoa") w.setAttribute(Qt::WA_DontShowOnScreen);
        w.show();
        QApplication::processEvents();
        auto *example=w.centralWidget()->findChild<QPushButton *>("openExample");
        auto *actual=w.centralWidget()->findChild<QPushButton *>("actualSize");
        QVERIFY(example && actual && !actual->isEnabled());
        example->click();
        QTRY_VERIFY_WITH_TIMEOUT(w.document().camera.has_value(),10000);
        const auto original=w.document().json;
        const QString longName = QString("2026-12-22_Lunar_mosaic_").repeated(4)+"final.tif";
        for (const QString code : {"zh_CN","zh_TW","en","zh_CN"}) {
            auto *language=w.centralWidget()->findChild<QComboBox *>("language");
            QVERIFY(language);
            const bool switching=language->currentData()!=code;
            const int page=code=="en" ? 2 : 1;
            if (switching) {
                auto *tabs=w.centralWidget()->findChild<QTabWidget *>("panels");
                auto *overlay=w.centralWidget()->findChild<QCheckBox *>("showMask");
                QVERIFY(tabs && overlay);
                tabs->setCurrentIndex(0);
                overlay->setChecked(true);
                tabs->setCurrentIndex(page);
                QVERIFY(!overlay->isChecked());
                overlay->setChecked(true);
                language->setCurrentIndex(language->findData(code));
                language->activated(language->currentIndex());
                QApplication::processEvents();
            }
            auto *top=w.centralWidget()->findChild<QWidget *>("topBar");
            QVERIFY(top);
            language=top->findChild<QComboBox *>("language");
            auto *labels=top->findChild<QCheckBox *>("showLabels");
            auto *mask=top->findChild<QCheckBox *>("showMask");
            auto *header=w.centralWidget()->findChild<QWidget *>("canvasHeader");
            auto *bottom=w.centralWidget()->findChild<QWidget *>("bottomBar");
            auto *canvas=w.centralWidget()->findChild<moon::Canvas *>("canvas");
            QVERIFY(language && labels && mask && header && bottom && canvas);
            if (switching) {
                auto *tabs=w.centralWidget()->findChild<QTabWidget *>("panels");
                QVERIFY(tabs);
                QCOMPARE(tabs->currentIndex(),page);
                QVERIFY(mask->isChecked() && canvas->view().mask);
                mask->setChecked(false);
                tabs->setCurrentIndex(0);
            }
            auto *title=header->findChild<QLabel *>("fileName");
            auto *size=header->findChild<QLabel *>("photoSize");
            auto *details=header->findChild<QLabel *>("canvasDetails");
            auto *scale=bottom->findChild<QLabel *>("zoom");
            QVERIFY(title && size && details && scale);
            QCOMPARE(title->text(),QFileInfo(w.document().imagePath).fileName());
            QVERIFY(size->text().contains("px") && details->text().contains(moon::ui("滚轮缩放","Scroll to zoom")));
            QVERIFY(w.windowTitle().startsWith("MoonLabeler "+qApp->applicationVersion()+" · "));
            QVERIFY(w.windowTitle().contains("© Fluorine Zhu（正七价的氟离子）"));
            QVERIFY(!bottom->findChild<QPushButton *>("zoomIn"));
            if (code=="zh_TW") QVERIFY(w.windowTitle().contains("月面照片標註"));
            QCOMPARE(language->currentData().toString(),code);
            auto box=[top](QWidget *item){return QRect(item->mapTo(top,QPoint()),item->size());};
            for (int width : {925,1280,1440}) {
                w.resize(width,680);
                title->setText(width==925 ? longName : QFileInfo(w.document().imagePath).fileName());
                QApplication::processEvents();
                QTRY_COMPARE(top->height(),top->sizeHint().height());
                preview(*top,"toolbar-"+code+"-"+QString::number(width));
                preview(*header,"header-"+code+"-"+QString::number(width));
                QCOMPARE(w.width(),width);
                QCOMPARE(header->width(),canvas->width());
                QVERIFY(title->geometry().right()<size->x() && size->geometry().right()<details->x());
                QVERIFY(header->rect().contains(details->geometry()));
                QRect previous;
                QList<const char *> tools{"open","openProjectButton","save","export","exportSvgButton",
                                          "actualSize","fitWindow","zoomIn","zoomOut"};
                bool compact=false;
#ifdef Q_OS_MACOS
                if (QGuiApplication::platformName()=="cocoa") {
                    QVERIFY(w.menuBar()->isNativeMenuBar());
                    QVERIFY(w.menuBar()->toNSMenu());
                    QCOMPARE(top->mapTo(&w,QPoint()).y(),0);
                }
                auto *more=top->findChild<QPushButton *>("toolbarOverflow");
                QVERIFY(more && more->menu());
                compact=more->isVisible();
                if (width==925) QVERIFY(compact);
                if (width==1440) QVERIFY(!compact);
                QVERIFY2(top->height()<=36,qPrintable(QString::number(top->height())));
                if (compact) {
                    QVERIFY(!language->isVisible());
                    QCOMPARE(labels->isVisible(),mask->isVisible());
                    if (code!="en") QVERIFY(labels->isVisible());
                    if (labels->isVisible()) tools.append({"showLabels","showMask"});
                    QVERIFY(more->menu()->actions().contains(w.menuBar()->findChild<QAction *>("switchLanguage")));
                    QCOMPARE(more->menu()->actions().size(),8);
                    tools.append("toolbarOverflow");
                }
#endif
                if (!compact) tools.append({"showLabels","showMask","openExample","computeSettings","language","help","credits"});
                for (auto name:tools) {
                    auto *item=top->findChild<QWidget *>(name);
                    QVERIFY2(item && item->isVisible() && item->isEnabled(),name);
                    const auto rect=box(item);
                    QVERIFY2(top->rect().contains(rect),name);
                    QVERIFY2(rect.width()>=item->sizeHint().width(),name);
                    if (!previous.isEmpty()) {
                        const bool wraps=item==labels && previous.bottom()<rect.top();
                        QVERIFY2(wraps || (previous.right()<rect.left() && qAbs(rect.center().y()-previous.center().y())<=2),name);
                        if (width==1440 && code!="en") QVERIFY(!wraps);
                    }
                    previous=rect;
                }
                QVERIFY(top->width()-previous.right()<=24);
                if (compact) continue;
                const auto a=box(labels), b=box(mask), l=box(language);
                QVERIFY(b.left()-a.right()-1>=12);
                QVERIFY(l.left()-b.right()-1>=16);
                QVERIFY(l.width()>=language->sizeHint().width());
                QVERIFY(l.width()>=language->fontMetrics().horizontalAdvance(language->accessibleName())+30);
                for (auto *item : {labels,mask}) {
                    QVERIFY(item->isVisible() && top->rect().contains(box(item)));
                    QVERIFY(item->width()>=item->fontMetrics().horizontalAdvance(item->text())+20);
                    QCOMPARE(top->childAt(box(item).center()),item);
                }
                QVERIFY(top->rect().contains(l));
            }
            auto *fit=top->findChild<QPushButton *>("fitWindow");
            auto *plus=top->findChild<QPushButton *>("zoomIn");
            auto *minus=top->findChild<QPushButton *>("zoomOut");
            QCOMPARE(plus->text(),QString("+"));
            QCOMPARE(minus->text(),QString("−"));
            fit->click();
            const auto fitted=canvas->view();
            QTest::mouseClick(plus,Qt::LeftButton);
            QCOMPARE(canvas->scale(),fitted.zoom*1.2);
            QVERIFY(QLineF(canvas->view().centre,fitted.centre).length()<.01);
            QTest::mouseClick(minus,Qt::LeftButton);
            QCOMPARE(canvas->scale(),fitted.zoom);
            top->findChild<QPushButton *>("actualSize")->click();
            QCOMPARE(canvas->scale(),1.);
            QCOMPARE(scale->text(),QString("100%"));
            fit->click();
            QVERIFY(canvas->view().fitting);
            QCOMPARE(canvas->scale(),fitted.zoom);
            top->setEnabled(false);
            // Grab in the toolbar so translucent checkbox pixels include
            // the actual dark background, independent of the platform palette.
            const auto disabled=top->grab(box(mask)).toImage();
            int brightest=0;
            // Skip the indicator and inspect only the disabled text.
            for (int y=0; y<disabled.height(); ++y)
                for (int x=qRound(21*disabled.devicePixelRatio()); x<disabled.width(); ++x)
                    brightest=std::max(brightest,qGray(disabled.pixel(x,y)));
            preview(*top,"toolbar-disabled-"+code);
            QVERIFY2(brightest>90 && brightest<180,qPrintable(QString("Disabled label peak %1").arg(brightest)));
            top->setEnabled(true);
            language->setFocus();
            canvas_tests::wheel(language,-120);
            QCOMPARE(language->currentData().toString(),code);
            for (auto *item : {labels,mask}) {
                const bool before=item->isChecked();
                QTest::mouseClick(item,Qt::LeftButton);
                QCOMPARE(item->isChecked(),!before);
                QTest::mouseClick(item,Qt::LeftButton);
                QCOMPARE(item->isChecked(),before);
            }
#ifdef Q_OS_MACOS
            auto *toggle=w.menuBar()->findChild<QAction *>("showToolbar");
            auto *labelMenu=w.menuBar()->findChild<QAction *>("showLabelsAction");
            auto *maskMenu=w.menuBar()->findChild<QAction *>("showMaskAction");
            QVERIFY(toggle && labelMenu && maskMenu && toggle->isChecked());
            const auto fullHeight=canvas->height();
            const auto toolHeight=top->height();
            toggle->trigger();
            QTRY_VERIFY(!top->isVisible());
            QTRY_COMPARE(canvas->height(),fullHeight+toolHeight);
            for (auto *item : {labelMenu,maskMenu}) {
                const bool before=item->isChecked();
                item->trigger();
                QCOMPARE(item==labelMenu ? canvas->view().labels : canvas->view().mask,!before);
                item->trigger();
            }
            toggle->trigger();
            QTRY_COMPARE(canvas->height(),fullHeight);
            QVERIFY(top->isVisible());
#endif
            QCOMPARE(w.document().json,original);
        }
    }
    void helpAndCredits() {
        moon::Window w;
        w.show();
        QApplication::processEvents();
        for (const QString code : {"zh_CN","zh_TW","en"}) {
            auto *locale=w.centralWidget()->findChild<QComboBox *>("language");
            QVERIFY(locale);
            locale->setCurrentIndex(locale->findData(code));
            locale->activated(locale->currentIndex());
            QApplication::processEvents();
            auto *top=w.centralWidget()->findChild<QWidget *>("topBar");
            for (const bool about:{false,true}) {
                auto *button=top->findChild<QPushButton *>(about ? "credits" : "help");
                QVERIFY(button && button->isEnabled());
                button->click();
                const QString id=about ? "editorCredits" : "editorHelp";
                auto *dialog=w.findChild<QDialog *>(id);
                QVERIFY(dialog && dialog->isVisible());
                auto *pages=dialog->findChild<QTabWidget *>(id+"Tabs");
                QVERIFY(pages && pages->count()==5);
                button->click();
                QCOMPARE(w.findChildren<QDialog *>(id).size(),1);
                preview(*dialog,id+"-"+code);
                for (int i=0;i<pages->count();++i) {
                    pages->setCurrentIndex(i);
                    QApplication::processEvents();
                    auto *reader=qobject_cast<QTextBrowser *>(pages->currentWidget());
                    QVERIFY(reader && reader->toPlainText().size()>120);
                    QVERIFY(!reader->openExternalLinks());
                    QCOMPARE(reader->horizontalScrollBar()->maximum(),0);
                }
                auto *first=qobject_cast<QTextBrowser *>(pages->widget(0));
                if (about) {
                    for (const auto value:{"© 2026 Fluorine Zhu","正七价的氟离子","GNU GPL","Jim Mosher","10deg","Evan Tsai","sothic","Ram Maruboina"})
                        QVERIFY2(first->toPlainText().contains(value),value);
                    first->anchorClicked(QUrl("ACKNOWLEDGEMENTS.md"));
                    QCOMPARE(pages->currentIndex(),1);
                    auto *ack=qobject_cast<QTextBrowser *>(pages->currentWidget());
                    ack->anchorClicked(QUrl("moonlabeler/data/moon_albedo_2k.provenance.json"));
                    QCOMPARE(pages->currentIndex(),2);
                    QVERIFY(qobject_cast<QTextBrowser *>(pages->widget(2))->toPlainText().contains("Ernie Wright"));
                    first->anchorClicked(QUrl("THIRD_PARTY_NOTICES.md"));
                    QCOMPARE(pages->currentIndex(),3);
                    first->anchorClicked(QUrl("LICENSE"));
                    QCOMPARE(pages->currentIndex(),4);
                    QVERIFY(qobject_cast<QTextBrowser *>(pages->widget(4))->toPlainText().contains("GNU GENERAL PUBLIC LICENSE"));
                } else {
                    QVERIFY(first->toPlainText().contains("UTC"));
                    QVERIFY(qobject_cast<QTextBrowser *>(pages->widget(4))->toPlainText().contains("F1"));
                }
                auto *close=dialog->findChild<QPushButton *>(id+"Close");
                QVERIFY(close);
                close->click();
                QTRY_VERIFY(!w.findChild<QDialog *>(id));
            }
        }
        QSettings().setValue("locale","zh_CN");
    }
    void window() {
        using namespace moon;
        Window w;
        w.resize(1220,795);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        preview(w,"start");
        auto *tabs=w.findChild<QTabWidget *>("panels");
        auto *open=w.findChild<QPushButton *>("welcomeDemo");
        QVERIFY(tabs && open);
        QTest::mouseClick(open,Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(tabs->currentIndex(),1,10000);
        QVERIFY(!w.isWindowModified());
        QVERIFY(!w.view().labels.isEmpty());
        const auto before=w.document().json;
        const auto position=w.view().labels.front().position;
        const auto caption=w.view().labels.front().caption;
        preview(w,"annotations");
        auto *scroll=tabs->currentWidget()->findChild<QScrollArea *>();
        QVERIFY(scroll);
        auto *bar=scroll->verticalScrollBar();
        QVERIFY(bar->maximum()>0);
        QVERIFY(bar->width()>=12);
        bar->setValue(0);
        // The visible thumb is narrow, but a drag near the edge of its track works too.
        const QPoint start(2,12);
        QTest::mousePress(bar,Qt::LeftButton,Qt::NoModifier,start);
        QTest::mouseMove(bar,start+QPoint(0,40));
        QTest::mouseRelease(bar,Qt::LeftButton,Qt::NoModifier,start+QPoint(0,40));
        QVERIFY(bar->value()>0);
        bar->setValue(0);
        auto *level=w.findChild<QSlider *>("map_light_threshold");
        auto *reset=w.findChild<QPushButton *>("automaticLight");
        QVERIFY(level && reset);
        level->setValue(255);
        QCOMPARE(w.document().style()["map_light_threshold"].toInt(),255);
        QCOMPARE(w.view().labels.front().position,position);
        QVERIFY(w.view().labels.front().caption==caption);
        QVERIFY(w.isWindowModified());
        QTest::mouseClick(reset,Qt::LeftButton);
        QCOMPARE(w.document().style()["map_light_threshold"].toString(),QString("auto"));
        QCOMPARE(w.document().json["geometry"],before["geometry"]);
        tabs->setCurrentIndex(0);
        for (auto *b:tabs->currentWidget()->findChildren<QToolButton *>())
            if (b->text()==ui("参考点校准","Control points")) b->click();
        preview(w,"calibrate");
        preview(*tabs,"scrollbar");
        QApplication::processEvents();
        auto *points=tabs->findChild<QListWidget *>("anchors");
        QVERIFY(points && points->isVisible());
        QCOMPARE(points->count(),demo.anchors().size());
        QCOMPARE(points->verticalScrollBar()->maximum(),0);
        auto *first=points->item(0);
        first->setCheckState(Qt::Unchecked);
        QVERIFY(!w.document().camera && w.view().labels.isEmpty());
        QVERIFY(w.document().json["automatic_recognition"].toObject().isEmpty());
        QVERIFY(!w.document().anchors().first().toObject()["enabled"].toBool(true));
        QCOMPARE(points->item(0),first);
        first->setCheckState(Qt::Checked);
        QVERIFY(w.document().anchors().first().toObject()["enabled"].toBool());
        auto *undo=w.menuBar()->findChild<QAction *>("undo");
        auto *redo=w.menuBar()->findChild<QAction *>("redo");
        QVERIFY(undo && redo);
        undo->trigger();
        QCOMPARE(first->checkState(),Qt::Unchecked);
        undo->trigger();
        QCOMPARE(w.document().anchors(),demo.anchors());
        QVERIFY(w.document().camera && !w.view().labels.isEmpty());
        auto *finder=tabs->findChild<QLineEdit *>("featureSearch");
        auto *hits=tabs->findChild<QListWidget *>("featureResults");
        QVERIFY(finder && hits);
        finder->setFocus();
        QTest::keyClicks(finder,"Copernicus");
        QCOMPARE(finder->text(),QString("Copernicus"));
        QVERIFY(hits->count()>0);
        QTest::keyClick(finder,Qt::Key_Return);
        QVERIFY(hits->currentItem());
        QCOMPARE(hits->currentItem()->data(Qt::UserRole).toString(),QString("1296"));
        auto *date=w.findChild<QDateTimeEdit *>("utc");
        QVERIFY(date);
        date->setDateTime(date->dateTime().addDays(1));
        QVERIFY(!w.document().camera);
        QCOMPARE(w.document().anchors(),demo.anchors());
        undo->trigger();
        QVERIFY(w.document().camera);
        redo->trigger();
        QVERIFY(!w.document().camera);
        undo->trigger();
        auto *recompute=w.findChild<QPushButton *>("calculateGeometry");
        QVERIFY(recompute);
        recompute->click();
        QTRY_VERIFY_WITH_TIMEOUT(tabs->isEnabled(),5000);
        QVERIFY(!w.document().camera);
        QVERIFY(w.document().json["geometry"].toObject()["observer"].toArray().size()==3);
        QCOMPARE(w.document().anchors(),demo.anchors());
        undo->trigger();
        QVERIFY(w.document().camera);
        tabs->setCurrentIndex(2);
        preview(w,"reference");
        auto *canvas=w.centralWidget()->findChild<Canvas *>("canvas");
        QVERIFY(canvas);
        canvas->actualSize();
        const auto model=w.document().json;
        const auto positionBefore=canvas->view().centre;
        for (auto code:{"en","zh_TW","zh_CN"}) {
            auto *lang=w.centralWidget()->findChild<QComboBox *>("language");
            QVERIFY(lang);
            lang->setCurrentIndex(lang->findData(code));
            lang->activated(lang->currentIndex());
            QApplication::processEvents();
            const auto *panels=w.centralWidget()->findChild<QTabWidget *>("panels");
            auto *next=w.centralWidget()->findChild<Canvas *>("canvas");
            QVERIFY(panels && next);
            QCOMPARE(panels->currentIndex(),2);
            QCOMPARE(panels->tabText(0),ui("校准","Calibrate"));
            QCOMPARE(w.document().json,model);
            QCOMPARE(next->scale(),1.);
            QVERIFY(QLineF(next->view().centre,positionBefore).length()<=1.);
        }
        QVERIFY(QSslSocket::supportsSsl());
    }
};
QTEST_MAIN(MoonTests)
#include "Tests.moc"
