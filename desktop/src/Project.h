// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QIODevice>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointF>
#include <QTransform>
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <stdexcept>
#include "MoonNative.h"
#include "StableNumerics.hpp"

namespace moon {
class Elevation;
struct Solution;
constexpr double radius = 1737.4;
constexpr double degree = 0.017453292519943295;
using Geometry = std::array<double, 13>;
using Matrix = std::array<double, 6>;
using Task = std::shared_ptr<MNTask>;
inline Task makeTask() { return Task(mn_task_create(), mn_task_destroy); }
[[noreturn]] inline void fail(const QString &what) { throw std::runtime_error(what.toStdString()); }
QString resource(const QString &name);
QByteArray readFile(const QString &path, qint64 limit = 64 * 1024 * 1024);
QJsonArray pair(QPointF p);
QPointF point(QJsonValue v);
QDateTime captureTime(const QString &path);
QImage readPhoto(const QString &path);
void writeCandidatesCsv(QIODevice &file, const QString &photo, const QList<MNCandidate> &candidates);

struct Vec {
    double x, y, z;
    double dot(Vec b) const { return x*b.x + y*b.y + z*b.z; }
    Vec operator*(double k) const { return {x*k, y*k, z*k}; }
    Vec operator+(Vec v) const { return {x+v.x,y+v.y,z+v.z}; }
    Vec cross(Vec b) const { return {y*b.z-z*b.y, z*b.x-x*b.z, x*b.y-y*b.x}; }
    Vec unit() const { return *this * (1/std::sqrt(dot(*this))); }
};
Vec surface(double lat, double lon);

struct Camera {
    Geometry g{};
    Matrix m{1,0,0,0,1,0};
    QPointF center;
    double scale = 1, k = 0, k2 = 0;
    Vec axis(int index) const { return {g[index], g[index+1], g[index+2]}; }
    double zoom() const { return mn::stable::hypot(m[0],m[3]); }
    QPointF pixel(QPointF p) const;
    std::optional<QPointF> model(Vec v) const;
    std::optional<QPointF> project(Vec v) const;
    std::optional<QPointF> unproject(QPointF p) const;
    std::optional<Vec> inverse(QPointF p) const;
    void validate() const;
};

struct Feature {
    QString id, name, chinese, kind, aliases;
    double lat, lon, diameter;
    bool landing() const { return id.startsWith("landing:"); }
    QString display(const QString &language) const;
};
struct Catalog {
    QList<Feature> features;
    QHash<QString,int> byId;
    QJsonObject paths, details;
    Catalog();
    const Feature *find(const QString &id) const;
};
QString traditional(const QString &s);
QString traditionalName(const QString &s);
QString ui(const QString &s, const QString &english = {});
void setLanguage(const QString &code);

struct MissingPhoto : std::runtime_error {
    QString path;
    explicit MissingPhoto(const QString &path);
};

struct Project {
    QString imagePath, filePath;
    QImage image; // Original display-oriented, opaque sRGB RGBA. Never tint in-place.
    QJsonObject json;
    std::optional<Camera> camera;
    QImage sourceImage; // Populated only if ICC conversion changed the display image.
    std::shared_ptr<const Elevation> importedDem;
    QString importedDemPath;
    const QImage &pixels() const { return sourceImage.isNull() ? image : sourceImage; }

    static Project photo(const QString &path);
    static const QJsonObject &styleDefaults();
    static Project load(const QString &path, const QString &replacement = {});
    void save(const QString &path);
    void calibrate(const Camera &value, QJsonObject diagnostics);
    void acceptRecognition(const Solution &result, const Catalog &catalog);
    void setGeometry(const Geometry &geometry);
    std::optional<Geometry> storedGeometry() const;
    void invalidateRegistration(bool clearEdits);
    QJsonObject style() const { return json.value("style").toObject(); }
    QJsonObject edits() const { return json.value("labels").toObject(); }
    QJsonArray anchors() const { return json.value("anchors").toArray(); }
    void setStyle(const QString &key, QJsonValue value);
    void edit(const QString &id, const QString &key, QJsonValue value);
    QImage mask(int padding = 0) const;
};
struct Solution {
    Camera camera;
    QJsonObject report;
};
Geometry ephemeris(const Project &project);
// mirror: -1 auto (at least 3 points), 0 direct or 1 mirrored (at least 2).
// Configure the vision library once, before starting any recognition jobs.
void configureRegistrationThreads();
Solution manual(const Project &project, const Catalog &catalog, int mirror = -1);
Solution recognize(const Project &project, const Catalog &catalog, MNTask *task,
                   const QList<MNCandidate> &reviewed = {}, QList<MNCandidate> *detected = nullptr);
QImage atlas(const Geometry &geometry, int size, MNTask *task = nullptr);
QList<MNCandidate> craters(const Project &project, MNTask *task, QRectF viewport = {});
} // namespace moon
