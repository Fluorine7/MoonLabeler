// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QSettings>

namespace moon::preferences {

// Compatibility is read-only. An explicit choice in the native app takes
// precedence without touching preferences used by a Python installation.
inline QString legacyValue(const QString &key) {
    auto cache = qEnvironmentVariable("MOONLABELER_CACHE");
    if (cache.isEmpty()) {
        if (QFileInfo("desktop/src/Preferences.h").isFile() && QFileInfo(".cache/preferences.ini").isFile())
            cache = ".cache";
#ifdef Q_OS_WIN
        else {
            auto local = qEnvironmentVariable("LOCALAPPDATA");
            if (local.isEmpty()) local = QDir::home().filePath("AppData/Local");
            cache = QDir(local).filePath("MoonLabeler/cache");
        }
#elif defined(Q_OS_MACOS)
        else cache = QDir::home().filePath("Library/Caches/MoonLabeler");
#endif
    }
    if (cache.isEmpty()) return {};
    const auto path = QDir(cache).filePath("preferences.ini");
    if (!QFileInfo(path).isFile()) return {};
    return QSettings(path,QSettings::IniFormat).value(key).toString();
}

inline QString normalizedLanguage(QString code, bool system = false) {
    code = code.trimmed().toLower().section('.',0,0).section('@',0,0).replace('_','-');
    if (code=="zh-tw" || code=="zh-hant" || code=="zh-hk" || code=="zh-mo" ||
        code=="traditional" || code=="繁体中文" || code=="繁體中文") return "zh_TW";
    if (code=="zh-cn" || code=="zh-hans" || code=="zh-sg" || code=="zh" ||
        code=="simplified" || code=="简体中文" || code=="簡體中文") return "zh_CN";
    if (code=="en" || code.startsWith("en-") || code.startsWith("english")) return "en";
    if (!system) return {};
    if (code.isEmpty() || code=="c" || code=="posix" || code.startsWith("zh") ||
        code.startsWith("chinese")) return "zh_CN";
    return "en";
}

inline QString language(const QSettings &settings = QSettings()) {
    auto result = normalizedLanguage(qEnvironmentVariable("MOONLABELER_UI_LANG"));
    if (result.isEmpty()) result = normalizedLanguage(settings.value("locale").toString());
    if (result.isEmpty()) result = normalizedLanguage(legacyValue("ui/language"));
    return result.isEmpty() ? normalizedLanguage(QLocale::system().name(),true) : result;
}

// TerrainCompute checks MOONLABELER_COMPUTE before consulting this setting.
inline QString computeMode(const QSettings &settings = QSettings()) {
    const auto mode = settings.value("compute/mode");
    const auto value = mode.isValid() ? mode.toString().toLower() : legacyValue("compute/mode");
    return value=="cpu" ? "cpu" : "auto"; // Includes the former "metal" option.
}

} // namespace moon::preferences
