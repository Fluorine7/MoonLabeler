// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "References.h"
#include "Window.h"
#include <QtTest/QtTest>
#include <QtWidgets>

inline void testReference(const moon::Project &demo, const moon::Catalog &catalog) {
    using namespace moon;
    auto task = makeTask();
    const auto local = localReference(demo, resource("demo.moonlabel"), task.get());
    const auto fitted = matchReference(demo, local, task.get(), &catalog);
    QVERIFY(fitted.report["matches"].toInt() >= 12);
    QVERIFY(std::abs(fitted.camera.m[0] - demo.camera->m[0]) < .1);
    QVERIFY(std::abs(fitted.camera.m[5] - demo.camera->m[5]) < .1);
    auto target = demo;
    target.json["utc"] = "2026-09-26T12:45:00Z";
    target.edit("1296", "text", "A & B");
    applyReference(target, local, fitted);
    QCOMPARE(target.json["geometry"].toObject()["utc"].toString(), local.utc);
    QCOMPARE(target.json["utc"].toString(), QString("2026-09-26T12:45:00Z"));
    QCOMPARE(target.edits()["1296"].toObject()["text"].toString(), QString("A & B"));
    target.json["utc"] = "2026-09-26T13:00:01Z";
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, localReference(target, resource("demo.moonlabel"), task.get()));

    auto region = demo;
    region.json["terrain"] = QJsonObject{{"dem_path", ""}, {"settings", QJsonObject{
        {"center_id", "1296"}, {"width_km", 80}, {"size", 128}, {"shadows", false}}}};
    const auto simulation = terrainReference(region, catalog, task.get());
    QCOMPARE(simulation.image.size(), QSize(128,128));
    QVERIFY(simulation.validFraction > .99);
    QVERIFY(std::abs(simulation.resolutionKm - 1.8952) < .001);
    QVERIFY(qGray(simulation.image.pixel(64,64)) > 0);
    // Precomputed viewing axes are also valid before an image matrix is fitted.
    auto unfitted = region;
    unfitted.camera.reset();
    unfitted.json["matrix"] = QJsonValue::Null;
    unfitted.json["utc"] = "2026-09-26T12:45:00Z";
    const auto prior = terrainReference(unfitted,catalog,task.get());
    QCOMPARE(prior.utc,simulation.utc);
    QCOMPARE(prior.camera.g,simulation.camera.g);
    QCOMPARE(prior.image,simulation.image);
    const auto *crater = catalog.find("1296");
    QVERIFY(crater);
    const auto pixel = simulation.camera.project(surface(crater->lat, crater->lon));
    QVERIFY(pixel && QLineF(*pixel, {64.,64.}).length() < 1e-6);
    const Elevation dem;
    const auto point3d = terrainPoint(simulation.camera, *pixel, dem);
    QVERIFY(point3d);
    const auto projected = simulation.camera.project(*point3d);
    QVERIFY(projected && QLineF(*projected, *pixel).length() < 1e-6);
    const auto radial = point3d->unit();
    const auto sample = dem.sample(std::asin(radial.z)/degree, std::atan2(radial.y, radial.x)/degree);
    QVERIFY(std::abs((std::sqrt(point3d->dot(*point3d))-1)*radius - sample) < .002);
    // The apparent resolution after upsampling must not permit an undersampled fit.
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, matchReference(demo, simulation, task.get(), &catalog));
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    saveReference(simulation, temp.filePath("山脉.参考.png"));
    const auto roundTrip = Project::load(temp.filePath("山脉.参考.moonlabel"));
    QCOMPARE(roundTrip.image.size(), simulation.image.size());
    QVERIFY(roundTrip.camera && roundTrip.camera->m == simulation.camera.m);
    QCOMPARE(roundTrip.json["terrain"].toObject(), region.json["terrain"].toObject());

    // Fully offline NASA frame fixture. An offset timestamp selects the first
    // UTC hour, independent of the time zone on the test machine.
    QDir root(temp.filePath("nasa-2026"));
    QVERIFY(root.mkpath("."));
    auto write = [&](const QString &name, const QByteArray &bytes) {
        QFile file(root.filePath(name));
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    };
    QVERIFY(write("mooninfo.json", R"([{"subearth":{"lat":2,"lon":-1},"subsolar":{"lat":0.5,"lon":40},"posangle":20,"distance":390000}])"));
    QVERIFY(write("frames.html", R"(<a href="moon.0002.png">Frame</a>)"));
    QImage frame(384,256,QImage::Format_RGBA8888);
    frame.fill(Qt::transparent);
    {
        QPainter painter(&frame);
        painter.setBrush(Qt::white);
        painter.setPen(Qt::NoPen);
        painter.drawEllipse(QPoint(192,128), 100, 100);
    }
    QVERIFY(frame.save(root.filePath("moon.0001.png")));
    auto firstHour = demo;
    firstHour.json["utc"] = "2026-01-01T08:42:00+08:00";
    const auto nasa = nasaReference(firstHour, task.get(), temp.path());
    QCOMPARE(nasa.utc, QString("2026-01-01T00:00:00Z"));
    QCOMPARE(nasa.camera.g[12], 390000.);
    QVERIFY(std::abs(nasa.camera.m[0]-100.) < 1.5);
    QVERIFY(std::abs(nasa.camera.m[2]-192.) < 1);
    QVERIFY(std::abs(nasa.camera.m[5]-128.) < 1);
    frame.fill(Qt::white);
    QVERIFY(frame.save(root.filePath("moon.0001.png")));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, nasaReference(firstHour, task.get(), temp.path()));
    firstHour.json["observer"] = QJsonObject{{"latitude", 1.0}, {"longitude", 0.0}};
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, nasaReference(firstHour, task.get(), temp.path()));
    mn_task_cancel(task.get());
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, terrainReference(region, catalog, task.get()));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, nasaReference(demo, task.get(), temp.path()));
}

inline void testReferencePanel() {
    using namespace moon;
    Window window;
    QVERIFY(window.open(resource("demo.moonlabel")));
    auto *tabs = window.findChild<QTabWidget *>("panels");
    QVERIFY(tabs);
    tabs->setCurrentIndex(2);
    auto *render = tabs->currentWidget()->findChild<QPushButton *>("primary");
    auto *preview = window.findChild<QLabel *>("referenceImage");
    auto *width = window.findChild<QDoubleSpinBox *>("terrainWidth");
    auto *size = window.findChild<QSpinBox *>("terrainSize");
    auto *match = window.findChild<QPushButton *>("matchReference");
    QVERIFY(render && preview && width && size && match);
    const auto original = window.document().camera->m;
    size->setValue(128);
    width->setValue(80);
    render->click();
    QTRY_VERIFY_WITH_TIMEOUT(tabs->isEnabled(), 20000);
    QVERIFY(!preview->pixmap().isNull());
    QVERIFY(!match->isEnabled());
    width->setValue(300);
    QVERIFY(preview->pixmap().isNull());
    render->click();
    QTRY_VERIFY_WITH_TIMEOUT(tabs->isEnabled(), 20000);
    QVERIFY(match->isEnabled());
    QVERIFY(window.document().camera && window.document().camera->m == original);
}
