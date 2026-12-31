// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "LanguageActions.h"
#include "Window.h"
#include "CanvasTests.h"
#include <QJsonDocument>
#include <QtTest/QtTest>
#include <QtWidgets>

inline void testCatalogImport(const moon::Catalog &catalog) {
    using namespace moon;
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto path = temp.filePath("catalog.json");
    const auto token = makeTask();
    const QString source = "https://asc-planetarynames-data.s3.us-west-2.amazonaws.com/MOON_nomenclature_center_pts.zip";
    QJsonObject row{{"id","6163"},{"name","Tycho"},{"name_zh","旧译名"},{"kind","Crater, craters"},
                    {"lat",-43.2958},{"lon",-11.2153},{"diameter",85.3},{"approved","Adopted by IAU"}};
    auto writeRows = [&](const QJsonArray &rows) {
        const auto data = QJsonDocument(QJsonObject{{"source",source},{"features",rows}}).toJson();
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(data)==data.size();
    };
    // An old Python cache must be explicitly selected. Keep current Chinese
    // names, aliases, landing sites and facts missing from the older format.
    QVERIFY(writeRows({row}));
    auto restored = catalog;
    QVERIFY(!loadCachedCatalog(restored,temp.path()));
    QJsonObject details;
    const auto old = importCatalogArchive(path,catalog,token.get(),&details);
    QVERIFY(!old.isEmpty());
    QCOMPARE(old.first().chinese,catalog.find("6163")->chinese);
    QCOMPARE(old.first().aliases,catalog.find("6163")->aliases);
    QCOMPARE(details.value("6163"),catalog.details.value("6163"));
    QVERIFY(details.contains("landing:apollo-11"));

    row["origin"] = "Updated origin";
    row["approval_year"] = 2026;
    auto satellite = row;
    satellite["id"] = "999999";
    satellite["name"] = "Tycho I";
    satellite["kind"] = "Satellite Feature";
    QVERIFY(writeRows({row,satellite}));
    const auto original = readFile(path);
    const auto imported = importCatalogArchive(path,catalog,token.get(),&details);
    QCOMPARE(details.value("6163").toObject().value("approval_year").toInt(),2026);
    QCOMPARE(details.value("6163").toObject().value("origin").toString(),QString("Updated origin"));
    QVERIFY(imported.size()>=2);
    QCOMPARE(imported.at(1).chinese,old.first().chinese+" I");
    saveCachedCatalog(imported,details,temp.path());
    QCOMPARE(readFile(path),original);
    QVERIFY(loadCachedCatalog(restored,temp.path()));
    QCOMPARE(restored.details,details);
    QVERIFY(restored.find("999999"));
    QCOMPARE(restored.find("999999")->chinese,imported.at(1).chinese);
    const auto accepted = details;
    QVERIFY(writeRows({row,row}));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,importCatalogArchive(path,catalog,token.get(),&details));
    row["approved"] = "Pending";
    QVERIFY(writeRows({row}));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,importCatalogArchive(path,catalog,token.get(),&details));
    mn_task_cancel(token.get());
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,importCatalogArchive(path,catalog,token.get(),&details));
    QCOMPARE(details,accepted);
}

inline void testReferenceParity(const moon::Project &demo, const moon::Catalog &catalog) {
    using namespace moon;
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto token = makeTask();
    Window window;
    auto *tabs = window.findChild<QTabWidget *>("panels");
    QVERIFY(tabs && tabs->isEnabled() && tabs->isTabEnabled(2));
    QVERIFY(!tabs->isTabEnabled(0) && !tabs->isTabEnabled(1));
    tabs->setCurrentIndex(2);
    auto *panel = tabs->currentWidget();
    auto *modes = qobject_cast<QTabWidget *>(panel);
    QVERIFY(modes && modes->count()==2 && !modes->isTabEnabled(0) && modes->currentIndex()==1);
    auto *region = panel->findChild<QComboBox *>("terrainCenter");
    auto *presets = panel->findChild<QToolButton *>("terrainSizePresets");
    QVERIFY(region && region->lineEdit() && presets && presets->menu());
    auto *render = panel->findChild<QPushButton *>("primary");
    auto *match = panel->findChild<QPushButton *>("matchReference");
    auto *nasa = panel->findChild<QPushButton *>("nasaReference");
    auto *local = panel->findChild<QPushButton *>("localReference");
    auto *utc = panel->findChild<QDateTimeEdit *>("terrainUtc");
    auto *site = panel->findChild<QCheckBox *>("terrainObserver");
    auto *lat = panel->findChild<QDoubleSpinBox *>("terrainLatitude");
    auto *lon = panel->findChild<QDoubleSpinBox *>("terrainLongitude");
    auto *width = panel->findChild<QDoubleSpinBox *>("terrainWidth");
    auto *size = panel->findChild<QSpinBox *>("terrainSize");
    auto *gamma = panel->findChild<QDoubleSpinBox *>("terrainGamma");
    auto *shadows = panel->findChild<QCheckBox *>("terrainShadows");
    auto *preview = panel->findChild<QLabel *>("referenceImage");
    QVERIFY(render && match && nasa && local && utc && site && lat && lon && width && size && gamma && shadows && preview);
    QVERIFY(window.document().image.isNull() && !nasa->isEnabled() && !local->isEnabled());
    utc->setDateTime(QDateTime::fromString(demo.json["utc"].toString(), Qt::ISODate).toUTC());
    site->setChecked(true);
    lat->setValue(31.23456);
    lon->setValue(121.34567);
    site->setChecked(false);
    QVERIFY(window.document().json["observer"].toObject()["latitude"].isNull());
    site->setChecked(true);
    QCOMPARE(lat->value(),31.23456);
    QCOMPARE(lon->value(),121.34567);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    // Do not press Return or choose a completion. Changing unrelated settings
    // must keep the query, and rendering must use its first result.
    region->lineEdit()->setFocus();
    region->lineEdit()->selectAll();
    QTest::keyClicks(region->lineEdit(),"Copernicus");
    auto *suggestions=region->completer()->popup();
    const auto palette=suggestions->palette();
    QVERIFY(qGray(palette.base().color().rgb())<70);
    QVERIFY(qGray(palette.text().color().rgb())>180);
    QVERIFY(qGray(palette.highlightedText().color().rgb())-qGray(palette.highlight().color().rgb())>100);
    suggestions->hide();
    width->setValue(301.25);
    QVERIFY(region->currentText().contains("Copernicus"));
    QCOMPARE(region->itemData(0).toString(),QString("1296"));
    QCOMPARE(presets->menu()->actions().size(),4);
    presets->menu()->actions().at(2)->trigger();
    QCOMPARE(size->value(),1024);
    size->setValue(128);
    gamma->setValue(1.85);
    shadows->setChecked(false);
    QCOMPARE(window.document().json["observer"].toObject()["latitude"].toDouble(),31.23456);
    QCOMPARE(window.document().json["observer"].toObject()["longitude"].toDouble(),121.34567);
    QCOMPARE(window.document().json["terrain"].toObject()["settings"].toObject()["width_km"].toDouble(),301.25);
    QVERIFY(!window.isWindowModified());
    render->click();
    QTRY_VERIFY_WITH_TIMEOUT(tabs->isEnabled(), 20000);
    QCOMPARE(window.document().json["terrain"].toObject()["settings"].toObject()["center_id"].toString(),QString("1296"));
    QVERIFY(window.document().storedGeometry());
    QVERIFY(!preview->pixmap().isNull());
    QVERIFY(!match->isEnabled());
    auto *enlarge = panel->findChild<QPushButton *>("openReferencePreview");
    QVERIFY(enlarge && enlarge->isEnabled());
    QPointer<QDialog> viewer = preview->findChild<QDialog *>("referenceViewer");
    QVERIFY(viewer && viewer->isVisible() && !viewer->isModal());
    enlarge->click();
    QCOMPARE(preview->findChildren<QDialog *>("referenceViewer").size(),1);
    auto *view = viewer->findChild<Canvas *>("referenceCanvas");
    auto *save = viewer->findChild<QPushButton *>("previewSave");
    auto *previewMatch = viewer->findChild<QPushButton *>("previewMatch");
    QVERIFY(view && save && previewMatch && save->isEnabled() && !previewMatch->isEnabled());
    view->actualSize();
    canvas_tests::wheel(view,120);
    QVERIFY(view->scale() > 1);
    const auto p = QPointF(64,64), start = view->viewPoint(p), delta = QPointF(18,22);
    canvas_tests::mouse(*view,QEvent::MouseButtonPress,start);
    canvas_tests::mouse(*view,QEvent::MouseMove,start+delta);
    canvas_tests::mouse(*view,QEvent::MouseButtonRelease,start+delta);
    QVERIFY(QLineF(view->viewPoint(p),start+delta).length() < .01);
    gamma->setValue(1.95);
    QVERIFY(!viewer || !viewer->isVisible());
    QVERIFY(preview->pixmap().isNull());
    QVERIFY(!enlarge->isEnabled() && !match->isEnabled());
    QVERIFY(!window.isWindowModified());
    window.hide();

    // Render using a custom DEM without a photograph, then open both files
    // as a registered project. All observer and lighting settings round-trip.
    auto input = window.document();
    lat->setValue(32);
    QVERIFY(!window.document().storedGeometry());
    QVERIFY(!window.isWindowModified());
    const auto fixture = QDir(QString::fromUtf8(MOON_FIXTURES)).filePath("synthetic-dem.npz");
    auto terrain = input.json["terrain"].toObject();
    auto settings = terrain["settings"].toObject();
    settings["model"] = "Lambert";
    terrain["settings"] = settings;
    terrain["dem_path"] = fixture;
    input.json["terrain"] = terrain;
    const auto rendered = terrainReference(input,catalog,token.get());
    QVERIFY(rendered.isTerrain() && rendered.validFraction > .99);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,matchReference(input,rendered,token.get(),&catalog));
    saveReference(rendered,temp.filePath("地形.png"),"双语（繁体）");
    const auto png = readFile(temp.filePath("地形.png"));
    const auto sidecar = readFile(temp.filePath("地形.moonlabel"));
    const auto cancelled = makeTask();
    mn_task_cancel(cancelled.get());
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,
        saveReference(rendered,temp.filePath("地形.png"),"双语",cancelled.get()));
    auto invalid = rendered;
    invalid.metadata["terrain"] = QJsonObject{{"settings",QJsonObject{{"gamma",0.}}}};
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,saveReference(invalid,temp.filePath("地形.png")));
    QCOMPARE(readFile(temp.filePath("地形.png")),png);
    QCOMPARE(readFile(temp.filePath("地形.moonlabel")),sidecar);
    QVERIFY(window.open(temp.filePath("地形.moonlabel")));
    QVERIFY(window.document().camera);
    QCOMPARE(window.document().camera->m, rendered.camera.m);
    QCOMPARE(window.document().image.size(),QSize(128,128));
    QCOMPARE(window.document().json["observer"],input.json["observer"]);
    QCOMPARE(window.document().style()["language"].toString(),QString("双语（繁体）"));
    QCOMPARE(window.document().json["terrain"].toObject()["settings"].toObject(),settings);
    QVERIFY(nasa->isEnabled() && local->isEnabled());
    tabs->setCurrentIndex(2);
    QVERIFY(modes->isTabEnabled(0) && modes->currentIndex()==0);
    auto *captureHint = modes->findChild<QLabel *>("referenceCapture");
    QVERIFY(captureHint && captureHint->text().contains("31.23456") && captureHint->text().contains("UTC"));
    modes->setCurrentIndex(1);
    auto *source = panel->findChild<QLabel *>("terrainSource");
    auto *builtin = panel->findChild<QPushButton *>("builtinDEM");
    auto *cancel = window.findChild<QPushButton *>("cancelTask");
    QVERIFY(source && builtin && cancel && builtin->isEnabled());
    QVERIFY(source->text().contains(QString::number(rendered.resolutionKm,'f',3)));
    const auto before = window.document().json;
    builtin->click();
    QVERIFY(!tabs->isEnabled());
    cancel->click();
    QTRY_VERIFY_WITH_TIMEOUT(tabs->isEnabled(),10000);
    QCOMPARE(window.document().json,before);
    QVERIFY(!window.document().importedDem);
    builtin->click();
    QTRY_VERIFY_WITH_TIMEOUT(tabs->isEnabled(),10000);
    QVERIFY(window.document().importedDem);
    QVERIFY(window.document().json["terrain"].toObject()["dem_path"].toString().isEmpty());
    auto *undo = window.menuBar()->findChild<QAction *>("undo");
    QVERIFY(undo && undo->isEnabled());
    undo->trigger();
    QCOMPARE(window.document().json,before);
    QVERIFY(!window.document().importedDem);

    // A DEM match retains control points. Real frames replace the old fit,
    // including labels and points. Capture time remains that of the photo.
    auto target = demo;
    target.edit("1296","text","custom");
    applyReference(target,rendered,{rendered.camera,{}},true);
    QCOMPARE(target.anchors(),demo.anchors());
    QVERIFY(target.edits().isEmpty());
    const auto real = localReference(demo,resource("demo.moonlabel"),token.get());
    applyReference(target,real,{real.camera,{}},true);
    QVERIFY(target.anchors().isEmpty());
    QCOMPARE(target.json["utc"],demo.json["utc"]);
    const auto time = QDateTime::fromString(demo.json["utc"].toString(),Qt::ISODate);
    target.json["utc"] = time.addSecs(3600).toString(Qt::ISODate);
    QCOMPARE(localReference(target,resource("demo.moonlabel"),token.get()).utc,real.utc);
    target.json["utc"] = time.addSecs(-3601).toString(Qt::ISODate);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,localReference(target,resource("demo.moonlabel"),token.get()));

    // A lens record marks an afocal project even when its fitted radial
    // coefficients are zero. These cannot be used as local references.
    auto distorted = demo;
    auto diagnostics = distorted.json["automatic_recognition"].toObject();
    diagnostics["lens_distortion"] = QJsonObject{{"center",QJsonArray{80,80}},{"scale",50.},{"k",0.}};
    distorted.json["automatic_recognition"] = diagnostics;
    const auto afocalPath = temp.filePath("afocal.moonlabel");
    distorted.save(afocalPath);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,localReference(demo,afocalPath,token.get()));

    // A legacy cache location selected by the user should work offline.
    {
        const QByteArray old = qgetenv("MOONLABELER_CACHE");
        const auto restore = qScopeGuard([&] {
            if (old.isNull()) qunsetenv("MOONLABELER_CACHE");
            else qputenv("MOONLABELER_CACHE",old);
        });
        QDir cache(temp.filePath("nasa-2026"));
        QVERIFY(cache.mkpath("."));
        auto write = [&](const QString &name, const QByteArray &bytes) {
            QFile f(cache.filePath(name));
            return f.open(QIODevice::WriteOnly) && f.write(bytes)==bytes.size();
        };
        QVERIFY(write("mooninfo.json", R"([{"subearth":{"lat":1,"lon":0},"subsolar":{"lat":1,"lon":20},"posangle":0,"distance":391000}])"));
        QImage disk(256,256,QImage::Format_RGBA8888);
        disk.fill(Qt::transparent);
        QPainter paint(&disk);
        paint.setBrush(Qt::white);
        paint.setPen(Qt::NoPen);
        paint.drawEllipse(QPoint(128,128),90,90);
        paint.end();
        QVERIFY(disk.save(cache.filePath("moon.0001.png")));
        QVERIFY(qputenv("MOONLABELER_CACHE",temp.path().toLocal8Bit()));
        QCOMPARE(qEnvironmentVariable("MOONLABELER_CACHE"),temp.path());
        auto photo = demo;
        photo.json["utc"] = "2026-01-01T00:59:59Z";
        const auto frame = nasaReference(photo,token.get());
        QCOMPARE(frame.camera.g[12],391000.);
        QCOMPARE(frame.utc,QString("2026-01-01T00:00:00Z"));
        QVERIFY(!cache.exists("frames.html"));
        QVERIFY(write("frames.html","truncated"));
        QVERIFY(write("moon.0001.tif","truncated"));
        QCOMPARE(nasaReference(photo,token.get()).image,frame.image);
        QVERIFY(write("mooninfo.json","[]"));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,nasaReference(photo,token.get(),temp.path()));
    }

    // The unsupported year is rejected before any network operation. A
    // failed NASA attempt must reveal the manual review controls.
    QVERIFY(window.open(resource("demo.moonlabel")));
    auto *capture = window.findChild<QDateTimeEdit *>("utc");
    QVERIFY(capture);
    capture->setDate(QDate(2025,6,2));
    tabs->setCurrentIndex(2);
    nasa->click();
    QTRY_VERIFY_WITH_TIMEOUT(tabs->isEnabled(),10000);
    QCOMPARE(tabs->currentIndex(),0);
    auto *notice = window.findChild<QLabel *>("status");
    QVERIFY(notice && notice->text().contains("NASA"));
}

inline void testFeatureDetails(const moon::Catalog &catalog) {
    using namespace moon;
    const auto old = QSettings().value("locale","zh_CN").toString();
    const auto restore = qScopeGuard([&] { QSettings().setValue("locale",old); setLanguage(old); });
    QSettings().setValue("locale","zh_CN");
    Window window;
    QVERIFY(window.open(resource("demo.moonlabel")));
    window.show();
    const auto before = window.document().json;
    auto canvas = [&] { return window.centralWidget()->findChild<Canvas *>("canvas"); };
    auto open = [&](const QString &id) -> QDialog * {
        canvas()->detailsRequested(id);
        for (auto *dialog : window.findChildren<QDialog *>("featureDetails"))
            if (dialog->isVisible()) return dialog;
        return nullptr;
    };
    auto fields = [](QDialog *dialog) {
        QStringList values;
        for (const auto *label : dialog->findChildren<QLabel *>()) values << label->text();
        return values;
    };
    QCOMPARE(language_actions::checked(window),QString("zh_CN"));
    QVERIFY(canvas());
    canvas()->setTool(Canvas::Tool::Info);
    QCOMPARE(canvas()->tool(),Canvas::Tool::Info);
    QPointer<QDialog> first = open("10033");
    QVERIFY(first && !first->isModal());
    QCOMPARE(canvas()->tool(),Canvas::Tool::Pan);
    auto values = fields(first);
    for (const auto *text : {"霍梅尔 C","Hommel C","霍梅尔 · Hommel","附属地形","2006",
                             "51.41 km","54.91° S   29.82° E","命名由来"})
        QVERIFY2(values.contains(text),text);
    QVERIFY(values.contains(catalog.details["10033"].toObject()["origin"].toString()));
    auto *source = first->findChild<QPushButton *>("featureDetailsSource");
    QVERIFY(source && !source->autoDefault());
    QCOMPARE(source->toolTip(),QString("https://planetarynames.wr.usgs.gov/Feature/10033"));
    auto *list = window.centralWidget()->findChild<QListWidget *>("labels");
    QVERIFY(list && list->count() > 1);
    list->setCurrentRow(1);
    QVERIFY(first->isVisible());
    QPointer<QDialog> second = open("1296");
    QVERIFY(second && second != first && (!first || !first->isVisible()));
    QVERIFY(fields(second).contains("哥白尼"));

    QVERIFY(language_actions::select(window,"zh_TW"));
    QApplication::processEvents();
    QVERIFY(!second || !second->isVisible());
    auto *traditionalView = open("10033");
    QVERIFY(traditionalView);
    QVERIFY(fields(traditionalView).contains(traditional("霍梅尔 C")));
    QVERIFY(language_actions::select(window,"en"));
    QApplication::processEvents();
    auto *satellite = open("10033");
    QVERIFY(satellite);
    values = fields(satellite);
    for (const auto *text : {"Hommel C","Parent crater","Hommel","Satellite feature","Name origin"})
        QVERIFY2(values.contains(text),text);
    QCOMPARE(featureTypeLabel("New type, types"),QString("New type, types"));
    QSet<QString> checked;
    for (const auto &f : catalog.features) {
        if (!f.landing() && checked.contains(f.kind)) continue;
        checked.insert(f.kind);
        auto *dialog = open(f.id);
        QVERIFY(dialog);
        const auto facts = fields(dialog);
        QVERIFY(facts.contains(f.name));
        auto *button = dialog->findChild<QPushButton *>("featureDetailsSource");
        QVERIFY(button && !button->autoDefault());
        const auto record = catalog.details.value(f.id).toObject();
        if (f.landing()) {
            QVERIFY(facts.contains("Landing site") && facts.contains("Landing date (UTC)"));
            QVERIFY(facts.contains(record["landing_date_utc"].toString()));
            QVERIFY(!facts.contains("Catalogue diameter") && !facts.contains("IAU approval year"));
            QCOMPARE(button->toolTip(),QString("https://nssdc.gsfc.nasa.gov/planetary/lunar/lunar_artifact_impacts.html"));
        } else {
            auto *origin = dialog->findChild<QLabel *>("featureDetailsOrigin");
            QVERIFY(origin && origin->textFormat() == Qt::PlainText);
            QCOMPARE(origin->text(),record["origin"].toString());
            QVERIFY(facts.contains(QString::number(record["approval_year"].toInt())));
            QCOMPARE(button->toolTip(),"https://planetarynames.wr.usgs.gov/Feature/" + f.id);
        }
    }
    QCOMPARE(checked.size(),19);
    QCOMPARE(window.document().json,before);
    QVERIFY(!window.isWindowModified());
}
