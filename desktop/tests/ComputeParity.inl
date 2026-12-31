// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "References.h"
#include "TerrainCompute.h"
#include <QApplication>
#include <QColorSpace>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QTimer>
#include <QWheelEvent>
#include <QtConcurrent/QtConcurrentRun>
#include <QtTest/QtTest>

inline void testComputeParity(const moon::Project &demo) {
    using namespace moon;
    const char *key = "MOONLABELER_COMPUTE";
    const QByteArray previous = qgetenv(key);
    QSettings settings;
    const auto preference = settings.value("compute/mode");
    const auto restore = qScopeGuard([&] {
        if (previous.isNull()) qunsetenv(key);
        else qputenv(key, previous);
        if (preference.isValid()) settings.setValue("compute/mode", preference);
        else settings.remove("compute/mode");
        settings.sync();
    });

    // Legacy choices remain readable. Saving is local to this installation,
    // and both an environment override and cancelling leave it untouched.
    qunsetenv(key);
    settings.setValue("compute/mode", "metal");
    QCOMPARE(computeMode(), QString("auto"));
    auto edit = [](QDialogButtonBox::StandardButton action, bool locked) {
        QWidget parent;
        bool checked = false;
        QTimer::singleShot(0, &parent, [&] {
            auto *dialog = parent.findChild<QDialog *>();
            if (!dialog) return;
            auto *mode = dialog->findChild<QComboBox *>("computeMode");
            auto *buttons = dialog->findChild<QDialogButtonBox *>();
            if (!mode || !buttons || !buttons->button(action)) { dialog->reject(); return; }
            if (!locked) {
                mode->setFocus();
                const QPoint p = mode->rect().center();
                QWheelEvent wheel(p, mode->mapToGlobal(p), {}, {0,-120}, Qt::NoButton,
                                  Qt::NoModifier, Qt::NoScrollPhase, false);
                QApplication::sendEvent(mode, &wheel);
                if (mode->currentData() != "auto") { dialog->reject(); return; }
                mode->setCurrentIndex(mode->findData("cpu"));
            }
            checked = mode->isEnabled() != locked && mode->currentData() == "cpu";
            buttons->button(action)->click();
        });
        showComputeSettings(&parent);
        return checked;
    };
    QVERIFY(edit(QDialogButtonBox::Cancel, false));
    QCOMPARE(settings.value("compute/mode").toString(), QString("metal"));
    qputenv(key,"CPU");
    QVERIFY(edit(QDialogButtonBox::Close, true));
    QCOMPARE(settings.value("compute/mode").toString(), QString("metal"));
    qputenv(key,"invalid");
    QVERIFY(edit(QDialogButtonBox::Save, false));
    QCOMPARE(settings.value("compute/mode").toString(), QString("cpu"));
    QCOMPARE(computeMode(), QString("cpu"));
    QVERIFY(terrainDevice().isEmpty());

    // The last strip is intentionally partial. Use a raking Sun angle to
    // exercise shadow transitions on the real global LOLA grid.
    const Elevation dem;
    Camera camera = demo.camera.value();
    camera.g = {1,0,0, 0,1,0, 0,0,1, .3,std::sqrt(.91),0, 384400};
    camera.k = camera.k2 = 0;
    constexpr int side = 537;
    constexpr QSize size(side, side);
    constexpr double center = (side-1)*.5;
    camera.m = {side*.47, 0, center, 0, side*.47, center};
    QVERIFY(tryTerrainGpu(dem, camera, size, nullptr).isNull());
    const auto cpu = renderTerrain(dem, camera, size, nullptr);
    QCOMPARE(cpu.size(), size);
    QVERIFY(cpu.pixelColor(int(center),int(center)).red() > 0);
    qputenv(key, "metal");
    QCOMPARE(computeMode(), QString("auto"));
    qputenv(key, "auto");
    Camera local = camera;
    local.m[2] += 1;
    QVERIFY(tryTerrainGpu(dem, local, size, nullptr).isNull());
    const auto task = makeTask();
    mn_task_cancel(task.get());
    QVERIFY(tryTerrainGpu(dem, camera, size, task.get()).isNull());
    const auto name = terrainDevice();
    if (name.isEmpty()) {
        QVERIFY2(qEnvironmentVariableIntValue("MOONLABELER_TEST_GPU") != 1,
                 "Hardware GPU required but no terrain device available");
        QCOMPARE(renderTerrain(dem, camera, size, nullptr), cpu);
        return;
    }
    const auto gpu = QtConcurrent::run([&] {
        return tryTerrainGpu(dem, camera, size, nullptr);
    }).result();
    QCOMPARE(gpu.size(), cpu.size());
    QCOMPARE(gpu.format(), cpu.format());
    QCOMPARE(gpu.colorSpace(), cpu.colorSpace());
    qInfo() << name;
    QCOMPARE(gpu,cpu);

    // Two grazing-light pixels near the south pole used to differ by
    // one or two levels on Metal. Use the actual search resolution so
    // both positions are covered without needing the original photos.
    constexpr QSize full(4000,4000);
    Camera view;
    view.m={1880,0,1999.5,0,1880,1999.5};
    for (const auto utc : {"2026-08-04T21:32:00Z","2025-09-14T15:05:59Z"}) {
        Project exposure;
        exposure.json["utc"]=utc;
        view.g=ephemeris(exposure);
        qputenv(key,"cpu");
        const auto expected=renderTerrain(dem,view,full,nullptr);
        qputenv(key,"auto");
        const auto actual=tryTerrainGpu(dem,view,full,nullptr);
        QVERIFY(!actual.isNull());
        QCOMPARE(actual,expected);
    }
}
