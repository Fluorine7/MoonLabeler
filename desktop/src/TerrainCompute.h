// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "Project.h"

namespace moon {

// Local preferences are separate from the portable project. CPU mode never
// probes an adapter. An empty device name means calculation stays on the CPU.
QString computeMode();
QString terrainDevice();
void showComputeSettings(QWidget *parent);

// The CPU reference and a GPU strip's uncertain pixels share the same model.
uchar terrainAtlasGray(const Elevation &dem, const Camera &camera, Vec radial);

// Only the coarse full-disk search is eligible. A null image asks the caller
// to render the complete reference on the CPU, including after a driver error.
QImage tryTerrainGpu(const Elevation &dem, const Camera &camera, QSize size, MNTask *task);

} // namespace moon
