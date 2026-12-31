// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "Project.h"
#include <QSharedDataPointer>
#include <QXmlStreamWriter>

namespace moon {

// Coordinates in degrees, distances in km. Off-grid samples return NaN.
class Elevation {
    struct Data;
    std::shared_ptr<const Data> data;
public:
    explicit Elevation(const QString &path = {}, MNTask *task = nullptr);
    explicit Elevation(const Project &project, MNTask *task = nullptr);
    // Read-only view. Keep a copy of this Elevation alive while using its grid.
    struct Grid {
        const uchar *bytes;
        const float *km;
        int rows, columns;
        double north, west, ppd, scale;
        bool bigEndian, global;
        const double *shortRays; // 12 distances in km shared by CPU and GPU shadows.
    };
    Grid grid() const;
    // Conservative terrain radii (km) within 24 and 80 km of a ray point
    // whose distance from the lunar centre is at least 1650 km.
    struct Limits { double localRadius, pathRadius; };
    std::optional<Limits> rayLimits(double lat, double lon) const;
    double resolutionKm() const;
    double pixelsPerDegree() const;
    double sample(double lat, double lon) const;
    Vec normal(double lat, double lon) const;
    bool shadow(Vec radial, double height, Vec sun, int steps = 12) const;
};

double heightKm(double lat, double lon);

class Map {
    struct Data;
    QSharedDataPointer<Data> d;
public:
    Map();
    ~Map();
    Map(const Map &);
    Map(Map &&) noexcept;
    Map &operator=(const Map &);
    Map &operator=(Map &&) noexcept;

    // Rebuild after replacing a photo, calibration or DEM. Refresh for style edits.
    void rebuild(const Project &project);
    void refresh(const Project &project);
    const Elevation &elevation() const;
    const QImage &base() const;
    int automaticLevel() const;
    bool lit(double score) const;
    bool lit(QPointF anchor) const;
    bool terminatorUnreliable() const;
    bool elevationMissing() const;
    double contourInterval() const;
    QRectF legendRect() const;
    QRectF overviewRect() const;
    void moveDecoration(const QString &key, QPointF position);
    void avoidLabels(const QList<QRectF> &rectangles);
    void paintExport(QPainter &painter) const;
    void paintOverview(QPainter &painter, bool preview = false) const;
    unsigned usedFonts() const;
    void svg(QXmlStreamWriter &writer, bool includeOverview = true) const;
    void svgOverview(QXmlStreamWriter &writer) const;
};

} // namespace moon
