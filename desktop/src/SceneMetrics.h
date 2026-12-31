// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QPainterPath>
#include <QString>

namespace moon {
// Only the display projection is rounded. Calibration and saved coordinates
// stay in the original full-precision camera.
struct Camera;
Camera layoutCamera(Camera camera);

// Photo pixels, baseline at (0,0), y increases downwards. Measurements and
// drawing share exactly the same unhinted advances, including spaces.
qreal labelAdvance(const QString &text, int pixels, bool serif=false, bool bold=false);
QRectF labelInkBounds(const QString &text, int pixels, bool serif=false, bool bold=false);
QPainterPath labelPath(const QString &text, int pixels, bool serif=false, bool bold=false);
} // namespace moon
