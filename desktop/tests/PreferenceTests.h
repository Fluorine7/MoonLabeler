// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Preferences.h"
#include "Project.h"
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>

inline void testPreferences() {
    using namespace moon;
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const auto cache = qgetenv("MOONLABELER_CACHE"), language = qgetenv("MOONLABELER_UI_LANG");
    const auto restore = qScopeGuard([&] {
        if (cache.isNull()) qunsetenv("MOONLABELER_CACHE");
        else qputenv("MOONLABELER_CACHE",cache);
        if (language.isNull()) qunsetenv("MOONLABELER_UI_LANG");
        else qputenv("MOONLABELER_UI_LANG",language);
    });
    qputenv("MOONLABELER_CACHE",folder.path().toLocal8Bit());
    qunsetenv("MOONLABELER_UI_LANG");
    QSettings current(folder.filePath("native.ini"),QSettings::IniFormat);
    QSettings legacy(folder.filePath("preferences.ini"),QSettings::IniFormat);
    legacy.setValue("ui/language","zh-TW");
    legacy.setValue("compute/mode","cpu");
    legacy.sync();
    QCOMPARE(preferences::language(current),QString("zh_TW"));
    QCOMPARE(preferences::computeMode(current),QString("cpu"));
    QVERIFY(current.allKeys().isEmpty());
    current.setValue("locale","en");
    current.setValue("compute/mode","auto");
    QCOMPARE(preferences::language(current),QString("en"));
    QCOMPARE(preferences::computeMode(current),QString("auto"));
    qputenv("MOONLABELER_UI_LANG","zh_Hans.UTF-8");
    QCOMPARE(preferences::language(current),QString("zh_CN"));
    qputenv("MOONLABELER_UI_LANG","invalid");
    QCOMPARE(preferences::language(current),QString("en"));
    QCOMPARE(legacy.value("ui/language").toString(),QString("zh-TW"));
    QCOMPARE(legacy.value("compute/mode").toString(),QString("cpu"));
    current.remove("compute/mode");
    legacy.setValue("compute/mode","metal");
    legacy.sync();
    QCOMPARE(preferences::computeMode(current),QString("auto"));
    QCOMPARE(preferences::normalizedLanguage("zh_HK",true),QString("zh_TW"));
    QCOMPARE(preferences::normalizedLanguage("zh_MY",true),QString("zh_CN"));
    QCOMPARE(preferences::normalizedLanguage("C",true),QString("zh_CN"));
    QCOMPARE(preferences::normalizedLanguage("fr_FR",true),QString("en"));

    const auto photo = folder.filePath("photo.png"), path = folder.filePath("style.moonlabel");
    QImage image(48,32,QImage::Format_RGB32);
    image.fill(Qt::black);
    QVERIFY(image.save(photo));
    auto project = Project::photo(photo);
    for (auto key : {"art_style","font_weight","crater_outline_shape","elevation_palette"})
        project.setStyle(key,"future");
    project.setStyle("extra","preserve");
    project.save(path);
    const auto style = Project::load(path).style();
    QCOMPARE(style["art_style"].toString(),QString("standard"));
    QCOMPARE(style["font_weight"].toString(),QString("bold"));
    QCOMPARE(style["crater_outline_shape"].toString(),QString("ellipse"));
    QCOMPARE(style["elevation_palette"].toString(),QString("terrain"));
    QCOMPARE(style["extra"].toString(),QString("preserve"));
    project.setStyle("art_style","topographic");
    project.setStyle("font_weight","normal");
    project.setStyle("crater_outline_shape","terrain");
    project.setStyle("elevation_palette","wilderness");
    project.save(path);
    QCOMPARE(Project::load(path).style(),project.style());
    project.setStyle("art_style",false);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,project.save(path));
}
