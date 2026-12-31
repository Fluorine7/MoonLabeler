// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "Map.h"
#include <QUrl>

namespace moon {

// Worker-only transport shared by the fixed NASA and USGS data sources.
QByteArray downloadData(const QUrl &url, qint64 limit, MNTask *task);

// A reference uses its own viewing geometry. Its UTC can differ from a photo's
// capture time, e.g. an hourly NASA frame matched to a later exposure.
struct Reference {
    QImage image;
    Camera camera;
    QString utc, source;
    QJsonObject metadata;
    // Two imports of the same path can refer to different terrain samples.
    std::shared_ptr<const Elevation> importedDem;
    double widthKm = 0, resolutionKm = 0, validFraction = 1;
    bool isTerrain() const { return resolutionKm > 0; }
    bool canMatch() const { return !isTerrain() || widthKm >= 64 * resolutionKm; }
};

// The caller schedules generation and matching on a worker. None of these
// operations modify the document until the caller accepts a completed result.
Reference localReference(const Project &photo, const QString &path, MNTask *task);
// An explicit cacheDir requests an offline lookup. The interactive action can
// also fetch missing data or repair damaged entries in its application cache.
Reference nasaReference(const Project &photo, MNTask *task, const QString &cacheDir = {});
Reference terrainReference(const Project &photo, const Catalog &catalog, MNTask *task);
Solution matchFrame(const Project &photo, const QImage &reference, const Camera &camera,
                    const QString &method, MNTask *task);
Solution matchReference(const Project &photo, const Reference &reference, MNTask *task,
                        const Catalog *catalog = nullptr);
void applyReference(Project &photo, const Reference &reference, const Solution &result,
                    bool resetEdits = false);
void saveReference(const Reference &reference, const QString &pngPath,
                   const QString &nameLanguage = QStringLiteral("双语"), MNTask *task = nullptr);

// Return the first surface visible along the ray in units of lunar radii.
std::optional<Vec> terrainPoint(const Camera &camera, QPointF pixel, const Elevation &dem);
QImage renderTerrain(const Elevation &dem, const Camera &camera, QSize size,
                     MNTask *task, bool reliefAware = false, QPointF samplingScale = {1, 1});
} // namespace moon
