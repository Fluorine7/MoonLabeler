// SPDX-License-Identifier: GPL-3.0-or-later
#include "Project.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <algorithm>

namespace moon {
QString resource(const QString &name) {
    QString root = qEnvironmentVariable("MOONLABELER_DATA");
    if (root.isEmpty()) {
#ifdef Q_OS_MACOS
        root = QCoreApplication::applicationDirPath() + "/../Resources";
#else
        root = QCoreApplication::applicationDirPath() + "/data";
#endif
    }
    return QDir::cleanPath(QDir(root).absoluteFilePath(name));
}

QByteArray readFile(const QString &path, qint64 limit) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) fail(path + "\n" + file.errorString());
    if (file.size() > limit) fail("文件过大\n" + path);
    const auto result = file.readAll();
    if (file.error() != QFileDevice::NoError) fail(path + "\n" + file.errorString());
    return result;
}

namespace {
QJsonDocument data(const QString &name) {
    auto result = QJsonDocument::fromJson(readFile(resource(name + ".json")));
    if (result.isNull()) fail("无法读取内置数据 " + name);
    return result;
}

// Longest phrase first, then single-character conversion and Taiwan variants.
struct Converter {
    QHash<QString, QString> dictionary, variants;
    int maximum = 1;
    Converter() {
        for (auto name : {"STCharacters.txt","STPhrases.txt","TWVariants.txt"}) {
            auto &table = name == QStringLiteral("TWVariants.txt") ? variants : dictionary;
            const auto lines = readFile(resource(name)).split('\n');
            for (const auto &line : lines) {
                if (line.startsWith('#')) continue;
                auto split = line.indexOf('\t');
                if (split < 1) continue;
                auto key = QString::fromUtf8(line.first(split));
                table.insert(key, QString::fromUtf8(line.sliced(split+1).trimmed()).section(' ',0,0));
                maximum = std::max(maximum, int(key.size()));
            }
        }
        variants.insert("溼","濕");
        variants.insert("巖","岩");
    }
};
QString locale = "zh_CN";
}

QString traditional(const QString &s) {
    static const Converter converter;
    QString converted;
    for (int i=0; i<s.size();) {
        int length = std::min(converter.maximum, int(s.size())-i);
        for (; length; --length) {
            auto it = converter.dictionary.constFind(s.mid(i,length));
            if (it != converter.dictionary.cend()) {
                converted += *it;
                i += length;
                break;
            }
        }
        if (!length) converted += s.at(i++);
    }
    QString result;
    for (QChar c : converted) result += converter.variants.value(c,QString(c));
    return result;
}

// Catalog names use 里 to transliterate, never for "inside" (裡).
QString traditionalName(const QString &s) {
    return traditional(s).replace(QChar(u'裡'),QChar(u'里'));
}

void setLanguage(const QString &code) { locale = code; }

QString ui(const QString &s, const QString &english) {
    if (locale == "en") {
        if (!english.isEmpty()) return english;
        static const auto translations = data("ui_en").object()["strings"].toObject();
        const auto translated = translations[s].toString();
        return translated.isEmpty() ? s : translated;
    }
    if (locale != "zh_TW") return s;
    static const auto tw = data("ui_zh_TW").object();
    static const auto phrases = tw["phrases"].toObject();
    static const auto keys = [] {
        auto keys = phrases.keys();
        std::sort(keys.begin(),keys.end(),[](const auto &a,const auto &b){ return a.size()>b.size(); });
        return keys;
    }();
    auto exact = tw["strings"].toObject()[s].toString();
    if (!exact.isEmpty()) return exact;
    auto text = traditional(s);
    for (const auto &k : keys) text.replace(k,phrases[k].toString());
    return text;
}

QString Feature::display(const QString &language) const {
    if (language == "英文" || chinese.isEmpty()) return name;
    const auto zh = language.contains("繁体") ? traditionalName(chinese) : chinese;
    return language.startsWith("双语") ? zh + " · " + name : zh;
}

Catalog::Catalog() {
    paths = data("feature_paths").object()["features"].toObject();
    details = data("feature_details").object()["features"].toObject();
    const auto names = data("catalog").array();
    const auto sites = data("landing_sites").object()["sites"].toArray();
    if (names.isEmpty()) fail("内置地名库为空");
    features.reserve(names.size()+sites.size());
    byId.reserve(names.size()+sites.size());
    auto append = [this](const QJsonArray &source, bool landing) {
        for (auto item : source) {
            const auto obj = item.toObject();
            Feature f{obj["id"].toString(), obj["name"].toString(), obj[landing ? "name_zh" : "chinese"].toString(),
                      landing ? QStringLiteral("Landing Site") : obj["kind"].toString(), {},
                      obj[landing ? "lat" : "latitude"].toDouble(), obj[landing ? "lon" : "longitude"].toDouble(),
                      obj["diameter"].toDouble()};
            const auto aliases = obj["aliases"].toArray();
            for (const auto &alias : aliases) f.aliases += " " + alias.toString();
            if (f.id.isEmpty() || byId.contains(f.id) || f.name.isEmpty()) fail("地名库条目无效");
            if (landing) details[f.id] = obj;
            byId.insert(f.id,features.size());
            features.append(std::move(f));
        }
    };
    append(names,false);
    append(sites,true);
}

const Feature *Catalog::find(const QString &id) const {
    auto it = byId.constFind(id);
    return it == byId.cend() ? nullptr : &features[*it];
}
} // namespace moon
