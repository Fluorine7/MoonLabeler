// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QByteArray>
#include <QImage>
#include <QIODevice>
#include <QXmlStreamWriter>

namespace moon {
// The same lossless sRGB encoder is used for files and SVG raster layers.
void writePng(QIODevice &out, const QImage &image);
QByteArray encodePng(const QImage &image);
// Append an image data URI to the currently open SVG image element.
void writePngHref(QXmlStreamWriter &writer, const QImage &image);
}
