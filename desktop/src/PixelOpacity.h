// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QImage>
#include <algorithm>
#include <cmath>

namespace moon::pixels {

// Match the 8-bit alpha written to SVG. Qt's constant-opacity SIMD kernels
// can quantize the same percentage differently on arm64 and x86-64.
inline int alpha(double value) {
    return int(std::nearbyint(255.*std::clamp(value,0.,1.)));
}

// Two independent 16-bit lanes, rounded division by 255. Inputs are already
// premultiplied, so the same operation applies to RGB and alpha.
inline QRgb multiply(QRgb pixel,int alpha) {
    constexpr unsigned mask=0x00ff00ffu;
    const auto scale=[alpha](unsigned pair) {
        unsigned v=(pair & mask)*unsigned(alpha)+0x00800080u;
        return ((v+((v>>8)&mask))>>8)&mask;
    };
    return scale(pixel) | (scale(pixel>>8)<<8);
}

inline void attenuate(QImage &image,int alpha) {
    if (alpha==255 || image.isNull()) return;
    Q_ASSERT(image.format()==QImage::Format_ARGB32_Premultiplied);
    for (int y=0;y<image.height();++y) {
        auto *row=reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x=0;x<image.width();++x) row[x]=multiply(row[x],alpha);
    }
}

} // namespace moon::pixels
