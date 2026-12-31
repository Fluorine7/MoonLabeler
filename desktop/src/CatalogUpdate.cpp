// SPDX-License-Identifier: GPL-3.0-or-later
#include "CatalogUpdate.h"
#include "References.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QUrl>
#include <QtEndian>

namespace moon {
namespace {
constexpr qint64 maxBytes = 64 * 1024 * 1024;
constexpr int maxRows = 50000;
const QString source = QStringLiteral("https://asc-planetarynames-data.s3.us-west-2.amazonaws.com/MOON_nomenclature_center_pts.zip");

void check(MNTask *task) {
    if (mn_task_cancelled(task)) fail(ui("操作已取消。", "Cancelled."));
}

[[noreturn]] void invalidCatalog() {
    fail(ui("USGS 地名库无效或不完整，保留原有地名。","Invalid or incomplete USGS catalog. Existing names were kept."));
}

QString cachePath(const QString &directory) {
    const auto root = directory.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
                                          : directory;
    return root.isEmpty() ? QString() : QDir(root).filePath("usgs-moon-v1.json");
}

// Shapefile dBASE field descriptors contain single-byte widths. Check every
// boundary before creating views into the archive's uncompressed member.
struct Field {
    int offset = 0, length = 0;
    QString text(const char *row) const {
        auto value = QByteArrayView(row+offset,length);
        const auto nul = value.indexOf('\0');
        if (nul >= 0) value = value.first(nul);
        return QString::fromUtf8(value).trimmed();
    }
};

QJsonValue approvalYear(const QString &date) {
    static const QRegularExpression re(R"(^([0-9]{4})(?:[0-9]{4}|[-/].*)?$)");
    const int year = re.match(date).captured(1).toInt();
    return year ? QJsonValue(year) : QJsonValue::Null;
}

struct Entries {
    QList<Feature> features;
    QJsonObject details;
    QSet<QString> ids;
    QHash<QString,const Feature *> byName;
    QList<const Feature *> landings;
    const Catalog &base;
    Entries(const Catalog &catalog, qsizetype count) : base(catalog) {
        byName.reserve(base.features.size());
        for (const auto &f : base.features) {
            if (f.landing()) landings.append(&f);
            else byName.insert(f.name,&f);
        }
        ids.reserve(count);
        features.reserve(count+landings.size());
    }

    void add(Feature f, const QJsonObject &info) {
        static const QRegularExpression number("^[0-9]+$");
        if (!number.match(f.id).hasMatch() || f.name.isEmpty() || f.kind.isEmpty() ||
            !std::isfinite(f.lat) || std::abs(f.lat)>90 || !std::isfinite(f.lon) ||
            std::abs(f.lon)>360 || !std::isfinite(f.diameter) || f.diameter<0 ||
            ids.contains(f.id)) invalidCatalog();
        ids.insert(f.id);
        f.lon = std::fmod(f.lon+540,360)-180;
        // Keep bundled names/aliases current without storing a second translation table.
        const auto *old = byName.value(f.name);
        if (!old) old = base.find(f.id);
        if (old) {
            f.chinese = old->chinese;
            f.aliases = old->aliases;
        } else if (f.kind=="Satellite Feature" && f.name.size()>2 && f.name.at(f.name.size()-2)==' ' &&
                   f.name.back()>='A' && f.name.back()<='Z') {
            // The parent crater may already have a translation before its
            // newly approved satellite gets a separate catalogue entry.
            const auto *parent = byName.value(f.name.chopped(2));
            if (parent && !parent->chinese.isEmpty()) f.chinese = parent->chinese + f.name.right(2);
        }
        auto detail=base.details.value(f.id).toObject();
        for (auto it=info.constBegin();it!=info.constEnd();++it) detail.insert(it.key(),it.value());
        details.insert(f.id,detail);
        features.append(std::move(f));
    }

    void finish() {
        if (features.isEmpty()) invalidCatalog();
        for (const auto *site : landings) {
            features.append(*site);
            details.insert(site->id,base.details.value(site->id));
        }
    }
};

// Python wrote approved USGS rows to catalog.json before adding origin and
// approval_year. Read that file only on explicit import. Startup only reads
// the native cache, never an old catalog from the user's working directory.
QList<Feature> readCatalogJson(const QString &path, const Catalog &base, MNTask *task,
                               QJsonObject *details, bool allowLegacy) {
    const auto object = QJsonDocument::fromJson(readFile(path,maxBytes)).object();
    const auto rows = object.value("features").toArray();
    if (object.value("source").toString()!=source || rows.isEmpty() || rows.size()>=maxRows)
        invalidCatalog();
    const bool legacy = allowLegacy && !rows.first().toObject().contains("info");
    Entries entries(base, rows.size());
    for (const auto &row : rows) {
        if (entries.features.size()%256==0) check(task);
        const auto obj = row.toObject();
        QJsonObject info;
        if (legacy) {
            if (obj["approved"]!="Adopted by IAU" || obj.contains("info")) invalidCatalog();
            if (obj.contains("origin")) {
                info["origin"] = obj["origin"];
                info["approval_year"] = obj.contains("approval_year") ? obj["approval_year"] : QJsonValue(QJsonValue::Null);
            }
        } else {
            if (!obj["info"].isObject()) invalidCatalog();
            info = obj["info"].toObject();
        }
        const auto year = info.value("approval_year");
        if ((info.contains("origin") && !info.value("origin").isString()) ||
            (!year.isUndefined() && !year.isNull() && (year.toInt()<1 || year.toInt()>9999)))
            invalidCatalog();
        entries.add({obj["id"].toString(),obj["name"].toString(),{},obj["kind"].toString(),{},
                     obj["lat"].toDouble(NAN),obj["lon"].toDouble(NAN),obj["diameter"].toDouble(NAN)},info);
    }
    entries.finish();
    check(task);
    if (details) *details = std::move(entries.details);
    return std::move(entries.features);
}

} // namespace

QList<Feature> parseCatalogDBF(QByteArrayView bytes, const Catalog &base, MNTask *task, QJsonObject *details) {
    check(task);
    if (bytes.size()<33 || bytes.size()>maxBytes) invalidCatalog();
    const auto data = bytes.data();
    const auto count = qFromLittleEndian<quint32>(data+4);
    const auto header = qFromLittleEndian<quint16>(data+8);
    const auto record = qFromLittleEndian<quint16>(data+10);
    if (header<33 || record<2 || count>=maxRows ||
        header + qint64(count)*record > bytes.size() || data[header-1]!=0x0d)
        invalidCatalog();
    QHash<QByteArray,Field> fields;
    int offset = 1; // deletion marker
    for (int n=32; n<header-1; n+=32) {
        if (n+32>header-1) invalidCatalog();
        const auto key = QByteArray(data+n,11).split('\0').first().toLower();
        const int width = static_cast<unsigned char>(data[n+16]);
        if (key.isEmpty() || !width || offset+width>record || fields.contains(key)) invalidCatalog();
        fields.insert(key,Field{offset,width});
        offset += width;
    }
    for (auto key : {"approval","name","center_lat","center_lon","type","link"})
        if (!fields.contains(key)) invalidCatalog();
    Entries entries(base, count);
    for (quint32 i=0; i<count; ++i) {
        if (i%256==0) check(task);
        const char *row = data + header + qsizetype(i)*record;
        if (*row=='*' || fields.value("approval").text(row)!="Adopted by IAU") continue;
        auto get = [&](const char *name) { return fields.value(name).text(row); };
        const auto id = QUrl(get("link")).adjusted(QUrl::StripTrailingSlash).fileName();
        auto coordinate = [&](const char *name) {
            bool ok = false;
            const double value = get(name).toDouble(&ok);
            if (!ok) invalidCatalog();
            return value;
        };
        const double diameter = get("diameter").isEmpty() ? 0 : coordinate("diameter");
        Feature f{id,get("name"),{},get("type"),{},coordinate("center_lat"),coordinate("center_lon"),diameter};
        QJsonObject info;
        if (fields.contains("origin")) info["origin"] = get("origin");
        if (fields.contains("approvaldt")) info["approval_year"] = approvalYear(get("approvaldt"));
        entries.add(std::move(f),info);
    }
    entries.finish();
    check(task);
    if (details) *details = std::move(entries.details);
    return std::move(entries.features);
}

QList<Feature> importCatalogArchive(const QString &path, const Catalog &base, MNTask *task, QJsonObject *details) {
    check(task);
    const QFileInfo file(path);
    if (!file.isFile() || file.size()<=0 || file.size()>maxBytes) invalidCatalog();
    if (file.suffix().compare("json",Qt::CaseInsensitive)==0)
        return readCatalogJson(path,base,task,details,true);
    size_t count = 0;
    char error[1024]{};
    std::unique_ptr<uint8_t,decltype(&mn_free)> bytes(
        mn_zip_member(file.absoluteFilePath().toUtf8().constData(),".dbf",&count,error),mn_free);
    if (!bytes) fail(ui(QString::fromUtf8(error)));
    return parseCatalogDBF(QByteArrayView(reinterpret_cast<const char *>(bytes.get()),qsizetype(count)),base,task,details);
}

QList<Feature> updatedCatalog(const Catalog &base, MNTask *task, QJsonObject *details) {
    QTemporaryFile file;
    {
        const auto archive = downloadData(QUrl(source),maxBytes,task);
        if (!file.open() || file.write(archive)!=archive.size() || !file.flush()) fail(file.errorString());
        file.close();
    }
    return importCatalogArchive(file.fileName(),base,task,details);
}

void saveCachedCatalog(const QList<Feature> &features, const QJsonObject &details, const QString &directory) {
    const QString path = cachePath(directory);
    if (path.isEmpty() || !QDir().mkpath(QFileInfo(path).absolutePath()))
        fail(ui("无法创建地名缓存目录。","Could not create the catalog cache directory."));
    QJsonArray rows;
    for (const auto &f : features) {
        if (f.landing()) continue;
        rows.append(QJsonObject{{"id",f.id},{"name",f.name},{"kind",f.kind},{"lat",f.lat},
                                {"lon",f.lon},{"diameter",f.diameter},{"info",details.value(f.id)}});
    }
    if (rows.isEmpty() || rows.size()>=maxRows) invalidCatalog();
    const auto json = QJsonDocument(QJsonObject{{"source",source},{"features",rows}}).toJson(QJsonDocument::Compact);
    if (json.size()>maxBytes) invalidCatalog();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(json)!=json.size() || !file.commit()) fail(file.errorString());
}

bool loadCachedCatalog(Catalog &catalog, const QString &directory) {
    const QString path = cachePath(directory);
    if (path.isEmpty() || !QFileInfo::exists(path)) return false;
    try {
        QJsonObject details;
        auto features = readCatalogJson(path,catalog,nullptr,&details,false);
        QHash<QString,int> index;
        index.reserve(features.size());
        for (int i=0; i<features.size(); ++i) index.insert(features.at(i).id,i);
        catalog.byId = std::move(index);
        catalog.features = std::move(features);
        catalog.details = std::move(details);
        return true;
    } catch (const std::exception &e) {
        qWarning("Keeping bundled lunar names: %s",e.what());
        return false;
    }
}
} // namespace moon
