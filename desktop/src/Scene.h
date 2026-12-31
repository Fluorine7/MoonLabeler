// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Map.h"
#include <QFutureWatcher>
#include <QLineF>
#include <QPainterPath>

namespace moon {
struct Caption;
std::optional<QPointF> annotationAnchor(const Project &, const Elevation &, const Feature &);
QJsonObject reliefSnapshot(const Catalog &, const Camera &, QSize, const Elevation &,
                           const QString &sourceName, MNTask *);

// All positions are in original-photo pixels. Only manual edits go into a project.
struct Label {
    QString id, text;
    QPointF anchor, position;
    QRectF bounds;
    bool visible = false, hidden = false, placed = false, manual = false, landing = false;
    int fontSize = 0;
    double lightScore = 0;
    bool curved = false, pathLabel = false;
    QLineF leader;
    QPainterPath rim;
    std::shared_ptr<const Caption> caption;
};

class Scene {
public:
    Map map;
    QList<Label> labels;

    void rebuild(const Project &, const Catalog &);
    void saveRims(Project &) const;
    void warmPreviews(MNTask *task = nullptr);
    void reusePreviews(const Scene &previous);
    bool hasPreviews() const { return previewsReady; }
    // Threshold, opacity, and independent coverage toggles keep the layout intact.
    void refresh(const Project &);
    void updateGridCaptions();
    void paint(QPainter &, bool showLabels = true, bool inMotion = false, bool smoothPhoto = false) const;
    QFutureWatcherBase *prepareCaptions(const QTransform &device, const QRectF &visible, QObject *owner,
                                       QList<std::shared_ptr<const QPixmap>> &display) const;
    bool exportPng(const QString &path, MNTask *task = nullptr) const;
    bool exportSvg(const QString &path, MNTask *task = nullptr) const;
    QString hit(QPointF) const;
    void move(const QString &id, QPointF position);

private:
    void updateVisibility(const Project &);
    void draw(QPainter &, bool showLabels, bool exporting, bool inMotion = false, bool smoothPhoto = false) const;
    bool previewsReady = false;
    std::optional<Camera> camera;
    QJsonObject generatedRims, generatedRelief;
    double opacity = 1;
};
} // namespace moon
