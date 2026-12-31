// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Scene.h"
#include <QJsonDocument>
#include <QSaveFile>
#include <QtTest/QtTest>

// Comparing the two builds catches changes that a per-platform golden image
// would miss. Do not include file paths, UI state or platform rasterization.
namespace platform_parity {
inline QJsonObject layout(const moon::Project &project, const moon::Catalog &catalog) {
    moon::Scene scene;
    scene.rebuild(project,catalog);
    QJsonArray names;
    // Use the same thousandth-of-a-photo-pixel units as the SVG writer.
    auto pixel=[](double x) { return qRound64(x*1000); };
    for (const auto &label : std::as_const(scene.labels)) {
        if (!label.visible) continue;
        names.append(QJsonArray{label.id,label.text,label.fontSize,label.curved,
            pixel(label.anchor.x()),pixel(label.anchor.y()),
            pixel(label.position.x()),pixel(label.position.y()),
            pixel(label.bounds.width()),pixel(label.bounds.height()),
            pixel(label.leader.x1()),pixel(label.leader.y1()),
            pixel(label.leader.x2()),pixel(label.leader.y2())});
    }
    return {{"labels",names}};
}

inline QJsonObject fit(moon::Project project, const moon::Catalog &catalog, const moon::Solution &solution) {
    project.calibrate(solution.camera,solution.report);
    auto out=layout(project,catalog);
    const auto report=project.json.value("automatic_recognition").toObject();
    out["geometry"]=project.json.value("geometry");
    out["matrix"]=project.json.value("matrix");
    for (auto key : {"method","mirrored","matches","image_inliers","limb_inliers","rms","rms_px","lens_distortion"})
        if (report.contains(key)) out[key]=report.value(key);
    return out;
}

// Reuse the fresh mirrored recognition and control-point fit from the native
// suite. The CI comparison uses only redistributable, in-tree samples.
inline void write(const moon::Project &demo, const moon::Catalog &catalog,
                  const moon::Solution &manual, const moon::Project &fresh,
                  const moon::Solution &automatic) {
    const auto path=qEnvironmentVariable("MOON_PLATFORM_REPORT");
    if (path.isEmpty()) return;
    QJsonObject result;
    result["manual"]=fit(demo,catalog,manual);
    auto photo=fresh;
    photo.json["style"]=demo.style();
    result["mirrored"]=fit(photo,catalog,automatic);
    for (auto art : {"standard","manuscript","topographic","cyanotype","copperplate",
                     "inkwash","redalert","relief_atlas"}) {
        auto p=demo;
        p.setStyle("art_style",art);
        p.setStyle("max_labels",120);
        p.setStyle("min_diameter",10.);
        p.setStyle("overview_enabled",true);
        auto record=layout(p,catalog);
        QVERIFY2(!record.value("labels").toArray().isEmpty(),art);
        result[art]=record;
    }
    QSaveFile file(path);
    QVERIFY2(file.open(QIODevice::WriteOnly),qPrintable(file.errorString()));
    const auto data=QJsonDocument(result).toJson();
    QCOMPARE(file.write(data),data.size());
    QVERIFY2(file.commit(),qPrintable(file.errorString()));
}
} // namespace platform_parity
