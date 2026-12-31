// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Project.h"
#include <QFont>
#include <QFontDatabase>
#include <QXmlStreamWriter>

namespace moon {

inline QString labelFamily(bool serif = false) {
    return serif ? QStringLiteral("MoonLabeler Serif") : QStringLiteral("MoonLabeler Sans");
}

inline QString labelFontPath(bool serif = false, bool bold = false) {
    const auto stem = serif ? QStringLiteral("MoonLabelerSerif") : QStringLiteral("MoonLabelerSans");
    return resource(stem + (bold ? "-Bold.ttf" : "-Regular.ttf"));
}

inline const QByteArray &labelFontData(bool serif = false, bool bold = false) {
    static const auto data = [] {
        std::array<QByteArray,4> files;
        for (int i=0; i<4; ++i) {
            const auto path = labelFontPath(i&2,i&1);
            try { files[i] = readFile(path,8*1024*1024); }
            catch (const std::exception &error) {
                fail(ui("无法读取内置标注字体。","Could not read the bundled annotation font.")
                     + "\n" + QString::fromUtf8(error.what()));
            }
        }
        return files;
    }();
    return data[2*int(serif)+int(bold)];
}

// Register once on the GUI thread, before constructing any windows or
// scheduling batch exports. The fonts remain private to this process.
inline void registerLabelFonts() {
    static const bool ready = [] {
        for (int i=0; i<4; ++i) {
            const int id = QFontDatabase::addApplicationFontFromData(labelFontData(i&2,i&1));
            if (id < 0 || !QFontDatabase::applicationFontFamilies(id).contains(labelFamily(i&2)))
                fail(ui("内置标注字体无效。","Invalid bundled annotation font.") + "\n" + labelFontPath(i&2,i&1));
        }
        return true;
    }();
    Q_UNUSED(ready)
}

inline QFont makeLabelFont(int pixels, bool serif = false, bool bold = false, const QString &requested = {}) {
    const auto fallback = labelFamily(serif);
    QStringList families{fallback};
    if (!requested.isEmpty() && requested != fallback && QFontDatabase::hasFamily(requested))
        families.prepend(requested);
    QFont font(families);
    font.setPixelSize(pixels);
    font.setBold(bold);
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

inline constexpr unsigned labelFontMask(bool serif, bool bold) {
    return 1u << (2*int(serif)+int(bold));
}

inline unsigned labelFontMask(const QFont &font) {
    for (const bool serif : {false,true})
        if (font.family() == labelFamily(serif)) return labelFontMask(serif,font.bold());
    return 0;
}

// Only the bundled OFL fonts are redistributable here. The complete notices
// and license text are present in their name tables, including in the SVG.
inline void writeLabelFonts(QXmlStreamWriter &writer, unsigned mask) {
    if (!(mask & 15u)) return;
    writer.writeStartElement("style");
    writer.writeAttribute("type","text/css");
    for (int i=0; i<4; ++i) {
        if (!(mask & (1u << i))) continue;
        const auto css = QStringLiteral("@font-face{font-family:'%1';font-weight:%2;"
                                        "src:url(data:font/ttf;base64,%3) format('truetype')}\n")
                         .arg(labelFamily(i&2)).arg(i&1 ? 700 : 400)
                         .arg(QString::fromLatin1(labelFontData(i&2,i&1).toBase64()));
        writer.writeCharacters(css);
    }
    writer.writeEndElement();
}
} // namespace moon
