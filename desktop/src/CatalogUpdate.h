// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Project.h"

namespace moon {
// The worker does not persist results. Save only after accepting a completed update.
QList<Feature> updatedCatalog(const Catalog &base, MNTask *task, QJsonObject *details = nullptr);
// Explicit local imports accept USGS ZIPs and previously downloaded MoonLabeler JSON catalogs.
QList<Feature> importCatalogArchive(const QString &path, const Catalog &base, MNTask *task,
                                    QJsonObject *details = nullptr);
QList<Feature> parseCatalogDBF(QByteArrayView bytes, const Catalog &base, MNTask *task,
                               QJsonObject *details = nullptr);
void saveCachedCatalog(const QList<Feature> &features, const QJsonObject &details, const QString &directory = {});
bool loadCachedCatalog(Catalog &catalog, const QString &directory = {});
} // namespace moon
