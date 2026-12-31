# Annotation and interface fonts

The checked-in TTF files are ready to package. Building or running MoonLabeler requires no font generation or font installation. The resource list in `desktop/cmake/Resources.cmake` places both license files alongside the five fonts.

## Coverage and licensing

MoonLabeler Sans and MoonLabeler UI derive from the Google Fonts Noto Sans SC variable font and share `MoonLabelerSans-OFL.txt`. MoonLabeler Serif derives from Noto Serif SC. The source revision is `d50d12f162efc7bde4ce60f64b03949c56c9f317`. Each derivative is licensed under the SIL Open Font License 1.1. The two original OFL files are preserved. The Serif font also retains Adobe's 2017–2024 copyright from the original binary.

Each of the four annotation faces has 1,358 Unicode mappings and 1,000 units per em. The subsets cover the bundled catalog of 9,097 named features and landing sites, including official names, aliases, Simplified Chinese, Traditional Chinese, upper-case art labels, map symbols and captions. They are designed for annotation, with a horizontal format 4 Unicode cmap, static weights 400 and 700, unhinted TrueType outlines and explicit horizontal advances. The generator combines base letters with spacing accents from the same face for `řćŘčšŠČĆ` and constructs a replacement glyph using a diamond and a question mark. Additional text supplied by users may require a system fallback font.

MoonLabeler UI Regular is a separate fallback for systems without a Chinese interface font. It covers the catalog names used in search results, Chinese text from the desktop and native sources, UI translations, credits and common punctuation. The generator uses the application's Traditional Chinese conversion rules.

## Regenerating after a catalog update

Run these commands from the repository root in a POSIX shell with a C++17 compiler, Qt 6 Core and Gui development files, HarfBuzz Subset, pkg-config and curl. The original build used HarfBuzz 15.1.0 and Qt 6.12.0. The utility is separate from the application build. Use the original HarfBuzz version when reproducing the checked-in files.

```sh
work=$(mktemp -d)
revision=d50d12f162efc7bde4ce60f64b03949c56c9f317
source_url="https://raw.githubusercontent.com/google/fonts/$revision/ofl"
curl -fsSL "$source_url/notosanssc/NotoSansSC%5Bwght%5D.ttf" -o "$work/Sans.ttf"
curl -fsSL "$source_url/notoserifsc/NotoSerifSC%5Bwght%5D.ttf" -o "$work/Serif.ttf"
c++ -std=c++17 -fPIC -Idesktop/src -Iswift/Native/include \
  desktop/fonts/BuildFonts.cpp desktop/src/Catalog.cpp \
  $(pkg-config --cflags --libs Qt6Gui harfbuzz-subset) -o "$work/BuildFonts"
MOONLABELER_DATA="$PWD/swift/Sources/MoonCore/Resources" \
  "$work/BuildFonts" "$work" desktop/fonts
```

## Regenerating only the interface font

After changing interface text, use the same pinned `Sans.ttf` and compiler command above. Skip the Serif download and replace the final invocation with this command from a clean source checkout. It writes only `MoonLabelerUI-Regular.ttf` and leaves all four annotation faces untouched.

```sh
MOONLABELER_DATA="$PWD/swift/Sources/MoonCore/Resources" \
  "$work/BuildFonts" --ui-only "$work" desktop/fonts
```

The output directory must contain the corresponding OFL files. If updating either upstream font, check the license files, copyright records and reserved names at that revision before regenerating. Missing required characters cause the generator to exit with an error. Review the new glyphs and run the native desktop tests before distributing the files.
