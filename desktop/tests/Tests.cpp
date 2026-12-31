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

// Include the surface behind transparent labels in the contrast check.
static void checkLightOnDark(const QImage &text) {
    QVERIFY(!text.isNull());
    int dark=255,light=0;
    for (int y=0;y<text.height();++y) for (int x=0;x<text.width();++x) {
        const int value=qGray(text.pixel(x,y));
        dark=std::min(dark,value);
        light=std::max(light,value);
    }
    QVERIFY2(dark<70 && light>180,qPrintable(QString("Text brightness range %1–%2").arg(dark).arg(light)));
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
        QSettings().remove("showToolbar");
        moon::registerLabelFonts();
        moon::protectSettingsFromWheel();
        demo=moon::Project::load(moon::resource("demo.moonlabel"));
        QVERIFY(demo.camera);
        QCOMPARE(catalog.features.size(),9097);
        QCOMPARE(catalog.byId.size(),catalog.features.size());
        QVERIFY(catalog.find("1296"));
        QCOMPARE(moon::traditional("月球与地球"),QString("月球與地球"));
    }
    void traditionalWording() {
        const auto restore=qScopeGuard([]{ moon::setLanguage("zh_CN"); });
        moon::setLanguage("zh_TW");
        const std::pair<const char *,const char *> wording[]={
            // OpenCC reads 空蒙 as a word and yields 清空濛版.
            {"清空蒙版","清空遮罩"},
            {"使用内置 LOLA","使用內建 LOLA"},
            {"粘贴","貼上"},
            {"剪切","剪下"},
            {"内存不足。","記憶體不足。"},
            {"无法打开链接","無法開啟連結"},
            {"用键盘、加减按钮、滑块或下拉菜单修改参数。","用鍵盤、加減按鈕、滑桿或下拉選單修改參數。"},
            {"可从“帮助”菜单在线更新 USGS 地名库","可從「說明」選單線上更新 USGS 地名庫"},
            {"项目源码","專案原始碼"},
            {"另存为","另存新檔"},
            {"悬停查看误差","滑鼠停留檢視誤差"},
            {"文件已存在，是否替换？","檔案已存在，是否取代？"},
            {"单击选中后按退格键隐藏","點選後按退格鍵隱藏"},
        };
        for (const auto &[source,expected] : wording)
            QCOMPARE(moon::ui(QString::fromUtf8(source)),QString::fromUtf8(expected));
        // Transliterated names keep 里, while ordinary text still converts it.
        moon::Feature f;
        f.name="Sasserides";
        f.chinese="萨瑟里德";
        QCOMPARE(f.display("双语（繁体）"),QString("薩瑟里德 · Sasserides"));
        QCOMPARE(f.display("双语"),QString("萨瑟里德 · Sasserides"));
        for (const auto &feature : catalog.features)
            QVERIFY2(!feature.display("繁体中文").contains(QChar(u'裡')),qPrintable(feature.name));
        QCOMPARE(moon::traditional("照片里"),QString("照片裡"));
    }
    void preferences() { QVERIFY_THROWS_NO_EXCEPTION(testPreferences()); }
    void project() { QVERIFY_THROWS_NO_EXCEPTION(testProject(demo)); }
    void photoReaders() { QVERIFY_THROWS_NO_EXCEPTION(testProjectPhotoReaders()); }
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
    void pngBands() { QVERIFY_THROWS_NO_EXCEPTION(testPngBands()); }
    void recognitionWorkflow() { testRecognitionWorkflow(demo,catalog); }
    void documentInteraction() { testDocumentInteraction(demo); }
    void savePrompt() {
        moon::Window w;
        QVERIFY(w.open(demo.filePath));
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto *level=w.findChild<QSlider *>("map_light_threshold");
        QVERIFY(level);
        level->setValue(255);
        QVERIFY(w.isWindowModified());
        const auto changed=w.document().json;
        QImage message;
        bool saveDefault=false,escaped=false;
        QTimer::singleShot(0,&w,[&] {
            auto *box=w.findChild<QMessageBox *>();
            if (!box) return;
            saveDefault=box->defaultButton() && box->defaultButton()==box->button(QMessageBox::Save);
            preview(*box,"save-prompt");
            // Grab the text through the dialog so the pixels include its actual background.
            for (auto *label:box->findChildren<QLabel *>()) {
                if (label->text()!=box->text()) continue;
                message=box->grab(QRect(label->mapTo(box,QPoint()),label->size())).toImage();
                break;
            }
            // macOS finishes the escape button's click animation asynchronously.
            connect(box,&QMessageBox::buttonClicked,box,[&,box](QAbstractButton *button) {
                escaped=button==box->button(QMessageBox::Cancel);
            });
            QTimer::singleShot(2000,box,&QDialog::reject);
            QTest::keyClick(box,Qt::Key_Escape);
        });
        QVERIFY(!w.close());
        QVERIFY(w.isVisible() && w.isWindowModified());
        QCOMPARE(w.document().json,changed);
        QVERIFY(saveDefault);
        QVERIFY(escaped);
        checkLightOnDark(message);
    }
    void panelAppearance() {
        moon::Window w;
        w.resize(925,650);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto *tabs=w.findChild<QTabWidget *>("panels");
        auto *render=w.findChild<QPushButton *>("primary");
        QVERIFY(tabs && render && render->isEnabled());
        tabs->setEnabled(false);
        const auto disabled=render->grab().toImage();
        QVERIFY(!disabled.isNull());
        QVERIFY(qGray(disabled.pixel(8,disabled.height()/2))<90);
        tabs->setEnabled(true);
        QVERIFY(w.open(demo.filePath));
        tabs->setCurrentIndex(1);
        QApplication::processEvents();
        auto *follow=tabs->findChild<QCheckBox *>("follow_feature_paths");
        QVERIFY(follow && follow->isVisible() && follow->width()>24);
        const QRect caption(follow->mapTo(tabs,QPoint()),follow->size());
        checkLightOnDark(tabs->grab(caption.adjusted(24,0,0,0)).toImage());
    }
    void annotationInteraction() { testAnnotationInteraction(demo); }
    void layerDrags() { testLayerDrags(demo); }
    void calibrationInteraction() { testCalibrationInteraction(demo); }
    void annotationWorkflow() { testAnnotationWorkflow(); }
    void compute() { testComputeParity(demo); }
    void descriptorMatching() { testRegistrationMatches(); }
    void captureTime() { testCaptureTime(demo); }
    void maskHistory() { testMaskHistory(demo); }
    void siftWorkspace() { testSiftWorkspace(); }
    void registrationParity() { QVERIFY_THROWS_NO_EXCEPTION(testRegistrationParity(demo,catalog)); }
    void referenceParity() { QVERIFY_THROWS_NO_EXCEPTION(testReferenceParity(demo,catalog)); }
    void catalogImport() { QVERIFY_THROWS_NO_EXCEPTION(testCatalogImport(catalog)); }
    void featureDetails() { testFeatureDetails(catalog); }
    void sceneParity() { QVERIFY_THROWS_NO_EXCEPTION(testSceneParity(demo,catalog)); }
    void mapParity() { QVERIFY_THROWS_NO_EXCEPTION(testMapParity(demo)); }
    void canvasParity() {
        auto project=demo;
        moon::Scene scene;
        scene.rebuild(project,catalog);
        testCanvasParity(project,scene);
    }
    void recognition() { QVERIFY_THROWS_NO_EXCEPTION(testRegistration(demo,catalog)); }
    void limbSeed() { QVERIFY_THROWS_NO_EXCEPTION(testLimbSeed(demo,catalog)); }
    void maps() { QVERIFY_THROWS_NO_EXCEPTION(testMaps(demo)); }
    void scene() { QVERIFY_THROWS_NO_EXCEPTION(testScene(demo,catalog)); }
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
    void update() { QVERIFY_THROWS_NO_EXCEPTION(testCatalogUpdate(catalog)); }
    void reference() { QVERIFY_THROWS_NO_EXCEPTION(testReference(demo,catalog)); }
    void referencePanel() { testReferencePanel(); }
    void openDialog() {
        // Exercise the same Qt picker on both platforms without driving a system sheet.
        const auto nativeDisabled=QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        const auto restore=qScopeGuard([=]{
            QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs,nativeDisabled);
        });
        moon::Window w;
        w.show();
        QApplication::processEvents();
        QStringList filters;
        QString selected;
        QTimer inspect;
        inspect.setSingleShot(true);
        connect(&inspect,&QTimer::timeout,&w,[&]{
            if (auto *dialog=w.findChild<QFileDialog *>()) {
                filters=dialog->nameFilters();
                selected=dialog->selectedNameFilter();
                dialog->reject();
            }
        });
        auto *welcome=w.findChild<QPushButton *>("welcomeOpen");
        auto *files=w.menuBar()->findChild<QAction *>("openFile");
        auto *projects=w.menuBar()->findChild<QAction *>("openProject");
        QVERIFY(welcome && files && projects);
        inspect.start(0);
        welcome->click();
        QVERIFY(w.document().image.isNull());
        QVERIFY(selected.contains("*.moonlabel") && selected.contains("*.png") && selected.contains("*.fits"));
        const auto originalFilters=filters;
        const auto originalSelection=selected;
        selected.clear();
        inspect.start(0);
        projects->trigger();
        QCOMPARE(filters,originalFilters);
        QVERIFY(selected.contains("*.moonlabel") && !selected.contains("*.png"));
        QVERIFY(w.open(demo.filePath));
        const auto before=w.document().json;
        auto *button=w.findChild<QPushButton *>("open");
        QVERIFY(button && button->isVisible());
        QSignalSpy trigger(files,&QAction::triggered);
        inspect.start(0);
        button->click();
        QCOMPARE(trigger.count(),1);
        QCOMPARE(filters,originalFilters);
        QCOMPARE(selected,originalSelection);
        QCOMPARE(w.document().json,before);
    }
    void toolbar() {
        const QRawFont fallback(moon::resource("MoonLabelerUI-Regular.ttf"),13);
        QVERIFY(fallback.isValid());
        for (QChar c:QStringLiteral("打开工程顯示標註蒙版适合窗口適合視窗記憶體滑桿1:1+−…"))
            QVERIFY2(fallback.supportsCharacter(c),qPrintable(QString(c)));
        moon::Window w;
        // A hidden Cocoa window has a synthetic frame and cannot host the
        // system menu. Use the real content geometry in the native smoke test.
        if (QGuiApplication::platformName()!="cocoa") w.setAttribute(Qt::WA_DontShowOnScreen);
        w.show();
        QApplication::processEvents();
        auto *start=w.centralWidget();
        auto *example=start->findChild<QPushButton *>("welcomeDemo");
        auto *open=start->findChild<QPushButton *>("welcomeOpen");
        auto *tools=start->findChild<QWidget *>("topBar");
        auto *toggle=w.menuBar()->findChild<QAction *>("showToolbar");
        auto *action=w.menuBar()->findChild<QAction *>("openFile");
        QVERIFY(example && open && tools && toggle && action);
        QVERIFY(example->isVisible() && open->isVisible());
        QCOMPARE(open->text(),action->text());
        QCOMPARE(open->accessibleName(),action->toolTip());
        QVERIFY(!tools->isVisible() && !toggle->isEnabled());
        QVERIFY(!w.windowTitle().contains("©"));
#ifdef Q_OS_MACOS
        QVERIFY(!w.windowTitle().contains("MoonLabeler"));
#else
        QCOMPARE(w.windowTitle(),QString("MoonLabeler"));
#endif
        QVERIFY(!start->findChild<QWidget *>("canvasHeader"));
        QVERIFY(!start->findChild<QWidget *>("openProjectButton"));
        QVERIFY(!start->findChild<QWidget *>("terrainCompute"));
        QVERIFY(w.menuBar()->findChild<QAction *>("computeSettings"));
        QVERIFY(!w.menuBar()->findChild<QAction *>("zoomInAction")->isEnabled());
        example->click();
        QTRY_VERIFY_WITH_TIMEOUT(w.document().camera.has_value(),10000);
        const auto original=w.document().json;
        QVERIFY(!example->isVisible() && !open->isVisible());
        QVERIFY(tools->isVisible() && toggle->isEnabled());
        for (const QString code : {"zh_CN","zh_TW","en","zh_CN"}) {
            const bool switching=language_actions::checked(w)!=code;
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
                QVERIFY(language_actions::select(w,code));
                QApplication::processEvents();
            }
            auto *top=w.centralWidget()->findChild<QWidget *>("topBar");
            QVERIFY(top);
            QCOMPARE(language_actions::checked(w),code);
            for (auto name:{"utcCalendar","terrainUtcCalendar"}) {
                auto *calendar=w.centralWidget()->findChild<QCalendarWidget *>(name);
                QVERIFY(calendar);
                QCOMPARE(calendar->locale().name(),QLocale(code).name());
            }
            for (const auto *name : {"openExample","computeSettings","language","help","credits","toolbarOverflow"})
                QVERIFY2(!top->findChild<QWidget *>(name),name);
            auto *labels=top->findChild<QCheckBox *>("showLabels");
            auto *mask=top->findChild<QCheckBox *>("showMask");
            auto *bottom=w.centralWidget()->findChild<QWidget *>("bottomBar");
            auto *canvas=w.centralWidget()->findChild<moon::Canvas *>("canvas");
            QVERIFY(labels && mask && bottom && canvas);
            if (switching) {
                auto *tabs=w.centralWidget()->findChild<QTabWidget *>("panels");
                QVERIFY(tabs);
                QCOMPARE(tabs->currentIndex(),page);
                QVERIFY(mask->isChecked() && canvas->view().mask);
                mask->setChecked(false);
                tabs->setCurrentIndex(0);
            }
            auto *scale=bottom->findChild<QLabel *>("zoom");
            QVERIFY(scale);
            QVERIFY(w.windowTitle().startsWith(QFileInfo(w.document().imagePath).fileName()));
            QVERIFY(w.windowTitle().contains(" × ") && w.windowTitle().contains("px"));
            QVERIFY(!w.windowTitle().contains("©") && !w.windowTitle().contains("MoonLabeler"));
            QVERIFY(canvas->toolTip().contains(moon::ui("滚轮缩放","Scroll to zoom")));
            QVERIFY(!bottom->findChild<QPushButton *>("zoomIn"));
            auto *openButton=top->findChild<QPushButton *>("open");
            QVERIFY(openButton && !openButton->icon().isNull());
            QCOMPARE(openButton->accessibleName(),moon::ui("打开…","Open…"));
            auto box=[top](QWidget *item){return QRect(item->mapTo(top,QPoint()),item->size());};
            for (int width : {925,1280,1440}) {
                w.resize(width,680);
                QApplication::processEvents();
                QTRY_COMPARE(top->height(),top->sizeHint().height());
                preview(*top,"toolbar-"+code+"-"+QString::number(width));
                QCOMPARE(w.width(),width);
                QCOMPARE(canvas->mapTo(&w,QPoint()).y(),top->mapTo(&w,QPoint()).y()+top->height());
#ifdef Q_OS_MACOS
                if (QGuiApplication::platformName()=="cocoa") {
                    QVERIFY(w.menuBar()->isNativeMenuBar());
                    QVERIFY(w.menuBar()->toNSMenu());
                    QCOMPARE(top->mapTo(&w,QPoint()).y(),0);
                }
#endif
                QVERIFY2(top->height()<=36,qPrintable(QString::number(top->height())));
                QRect previous;
                const QList<const char *> tools{"open","save","export","exportSvgButton",
                                                "actualSize","fitWindow","zoomIn","zoomOut","showLabels","showMask"};
                for (auto name:tools) {
                    auto *item=top->findChild<QWidget *>(name);
                    QVERIFY2(item && item->isVisible() && item->isEnabled(),name);
                    const auto rect=box(item);
                    QVERIFY2(top->rect().contains(rect),name);
                    QVERIFY2(rect.width()>=item->sizeHint().width(),name);
                    if (!previous.isEmpty()) {
                        QVERIFY2(previous.right()<rect.left(),name);
                        QVERIFY2(qAbs(rect.center().y()-previous.center().y())<=2,name);
                    }
                    previous=rect;
                }
                QVERIFY(top->width()-previous.right()<=24);
                QVERIFY(box(mask).left()-box(labels).right()-1>=12);
                for (auto *item : {labels,mask}) {
                    QVERIFY(item->isVisible() && top->rect().contains(box(item)));
                    QVERIFY(item->width()>=item->fontMetrics().horizontalAdvance(item->text())+20);
                    for (QChar c:item->text())
                        QVERIFY2(item->fontMetrics().inFont(c),qPrintable(item->text()));
                    QCOMPARE(top->childAt(box(item).center()),item);
                }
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
            for (auto *item : {labels,mask}) {
                const bool before=item->isChecked();
                QTest::mouseClick(item,Qt::LeftButton);
                QCOMPARE(item->isChecked(),!before);
                QTest::mouseClick(item,Qt::LeftButton);
                QCOMPARE(item->isChecked(),before);
            }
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
            QCOMPARE(w.document().json,original);
        }
    }
    void helpAndCredits() {
        moon::Window w;
        w.show();
        QApplication::processEvents();
        for (const QString code : {"zh_CN","zh_TW","en"}) {
            QVERIFY(language_actions::select(w,code));
            QApplication::processEvents();
            QVERIFY(!w.centralWidget()->findChild<QWidget *>("topBar")->isVisible());
            for (const bool about:{false,true}) {
                auto *action=w.menuBar()->findChild<QAction *>(about ? "credits" : "help");
                QVERIFY(action && action->isEnabled());
                action->trigger();
                const QString id=about ? "editorCredits" : "editorHelp";
                auto *dialog=w.findChild<QDialog *>(id);
                QVERIFY(dialog && dialog->isVisible());
                auto *version=dialog->findChild<QLabel *>(id+"Version");
                QVERIFY(version && version->text().contains(qApp->applicationVersion()));
                QVERIFY(!version->text().contains("MoonLabeler"));
                auto *pages=dialog->findChild<QTabWidget *>(id+"Tabs");
                QVERIFY(pages && pages->count()==5);
                action->trigger();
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
            QVERIFY(language_actions::select(w,code));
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
