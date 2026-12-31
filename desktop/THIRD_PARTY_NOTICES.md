# MoonLabeler desktop

MoonLabeler Desktop is distributed under GPL-3.0-or-later. See LICENSE, ACKNOWLEDGEMENTS.md and DATA_SOURCES.md for the application, prior work and scientific data. The packaged application processes photos locally.

- The application dynamically links Qt 6 Core, GUI, Widgets, Network and Concurrent and uses Qt platform and image format plugins. See LGPL-3.0.txt and LICENSE. Qt sources and bundled third-party notices are available from the [Qt source archives](https://download.qt.io/archive/qt/) for the Qt version shown in About. The macOS arm64 package built with Qt 6.12.0 uses Qt Base and Qt Image Formats from the [6.12.0 sources](https://download.qt.io/archive/qt/6.12/6.12.0/submodules/).
- The native registration engine uses OpenCV and the EdgeDrawing part of opencv_contrib. Revisions and archive digests are pinned in desktop/cmake. The distribution contains the OpenCV, contrib, ximgproc, FLANN, KAZE, MSCR, SoftFloat and zlib notices.
- MoonLabeler builds modified OpenCV SIFT, FLANN, EdgeDrawing and core math translation units. The changes in desktop/cmake/opencv select common floating-point functions for descriptors, fitted ellipses and exp/log across platforms. SIFT filters Gaussian layers in tiles, evaluates their differences on demand and reuses scratch space across octaves. FLANN uses the same random sampling range on both systems and contiguous KD-tree storage. The transient crater index packs its splits and constructs independent subtrees in parallel. The original OpenCV source and its license notices are retained.
- This software is based in part on the work of the Independent JPEG Group. See libjpeg-IJG.txt and libjpeg-turbo.md. TIFF images are also read using libtiff.
- NASA/JPL NAIF CSPICE provides the astronomical ephemeris and lunar frames. See NAIF-rules.html for terms, credits and warranty information. This application is independent of NASA, JPL and Caltech.
- ERFA is a NumFOCUS Foundation library derived with permission from the IAU SOFA library. ERFA and MoonLabeler are separate from the IAU SOFA library. See ERFA.txt.
- CFITSIO is provided by NASA / HEASARC. See CFITSIO.txt. libarchive is supplied by macOS or installed as a dependency on Windows.
- OpenCC character, phrase and Taiwan variant dictionaries are covered by OpenCC.txt. Conversion is implemented in C++.
- Windows builds include package notices under licenses. macOS builds include the libtiff license as TIFF.md.

## Annotation and interface fonts

The bundled fonts are modified subsets distributed under the [SIL Open Font License 1.1](https://openfontlicense.org/open-font-license-official-text/). The full license and notices accompany the fonts and are also stored in the font metadata.

- MoonLabeler Sans and MoonLabeler UI derive from [Noto Sans SC](https://github.com/google/fonts/tree/d50d12f162efc7bde4ce60f64b03949c56c9f317/ofl/notosanssc). Copyright 2014–2021 Adobe, with Reserved Font Name “Source”. See MoonLabelerSans-OFL.txt.
- MoonLabeler Serif derives from [Noto Serif SC](https://github.com/google/fonts/tree/d50d12f162efc7bde4ce60f64b03949c56c9f317/ofl/notoserifsc). The distributed license credits Google Inc., copyright 2012. The source font also credits Adobe, copyright 2017–2024. See MoonLabelerSerif-OFL.txt.

The annotation fonts have new family names, fixed regular and bold weights, and composite glyphs for eight accented Latin letters and the replacement character. Only the four annotation fonts can be embedded in exported SVG files. MoonLabeler UI is a regular-weight fallback for interface text.
