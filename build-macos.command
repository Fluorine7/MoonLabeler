#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
root="$(cd "$(dirname "$0")" && pwd)"
build="${MOON_BUILD_DIR:-$root/build/native-macos}"
dist="${MOON_DIST_DIR:-$root/dist}"
output="$dist/native-macos"
export CMAKE_BUILD_PARALLEL_LEVEL="${CMAKE_BUILD_PARALLEL_LEVEL:-6}"
export PATH="/opt/homebrew/bin:/usr/local/bin:$PATH"
args=(-DBUILD_TESTING=ON)
if [[ -n "${MOON_QT_IMAGE_PLUGINS:-}" ]]; then
    args+=("-DMOON_QT_IMAGE_PLUGINS=$MOON_QT_IMAGE_PLUGINS")
fi
if [[ -n "${MOON_DEPS_DIR:-}" ]]; then
    args+=("-Ddeps=$MOON_DEPS_DIR")
fi
cmake -S "$root" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
      "${args[@]}" "$@"
cmake --build "$build"
ctest --test-dir "$build" --output-on-failure
# Install into an empty directory. CMake otherwise retains obsolete plugins
# and resources, and a deployment failure can corrupt the last good bundle.
mkdir -p "$output"
stage=$(mktemp -d "$dist/.moonlabeler-mac.XXXXXX")
app="$stage/native-macos/MoonLabeler.app"
final="$output/MoonLabeler.app"
cleanup() {
    if [[ -e "$stage/previous.app" ]]; then
        if [[ -e "$final" ]]; then mv "$final" "$app" || return; fi
        mv "$stage/previous.app" "$final" || return
    fi
    rm -rf "$stage"
}
trap cleanup EXIT
cmake --install "$build" --prefix "$stage/native-macos"
# Qt may supply universal binaries. Keep exactly the architectures used by
# the app for a single-architecture build, leaving the SDK untouched.
archs=$(lipo -archs "$app/Contents/MacOS/MoonLabeler")
read -r -a targets <<< "$archs"
while IFS= read -r -d '' lib; do
    lipo "$lib" -verify_arch "${targets[@]}" || { echo "Missing $archs in $lib" >&2; exit 1; }
    (( ${#targets[@]} == 1 )) || continue
    [[ $(lipo -archs "$lib") != "$archs" ]] || continue
    thin=$(mktemp "$build/thin.XXXXXX")
    lipo "$lib" -thin "$archs" -output "$thin"
    chmod "$(stat -f '%Lp' "$lib")" "$thin"
    mv -f "$thin" "$lib"
done < <(find "$app/Contents/Frameworks" "$app/Contents/PlugIns" -type f \( -perm -0100 -o -name '*.dylib' \) -print0)
# macdeployqt can relocate a Homebrew dylib's users while leaving its own
# LC_ID_DYLIB and LC_RPATH pointing at the build machine.
for lib in "$app/Contents/Frameworks/"*.dylib; do
    [[ -f "$lib" ]] || continue
    changes=()
    case "$(otool -D "$lib" | sed -n '2p')" in
        /opt/homebrew/*|/usr/local/*) changes+=(-id "@rpath/$(basename "$lib")") ;;
    esac
    while IFS= read -r path; do
        case "$path" in
            /opt/homebrew/*|/usr/local/*) changes+=(-delete_rpath "$path") ;;
        esac
    done < <(otool -l "$lib" | awk '/cmd LC_RPATH/{p=1} p && $1=="path"{print $2; p=0}')
    if (( ${#changes[@]} )); then install_name_tool "${changes[@]}" "$lib"; fi
done
codesign --force --deep --sign - "$app"
codesign --verify --deep --strict "$app"
# Reject packages that depend on this machine's development environment.
find "$app/Contents" -type f \( -perm -0111 -o -name '*.dylib' \) \
    -exec otool -L {} + > "$build/deployed-libraries.txt"
awk '/^\t/ && ($1 ~ /[Pp]ython|PySide|shiboken/ || $1 ~ /^\// && $1 !~ /^\/(System\/Library|usr\/lib)\//) { print; bad=1 }
     END { exit bad }' "$build/deployed-libraries.txt"
unset QT_PLUGIN_PATH QT_QPA_PLATFORM_PLUGIN_PATH MOONLABELER_DATA DYLD_FRAMEWORK_PATH DYLD_LIBRARY_PATH
test -x "$app/Contents/MacOS/MoonLabeler"
MOON_DIST_DIR="$stage" QT_QPA_PLATFORM=offscreen "$root/start-mac.command" --check
version=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$app/Contents/Info.plist")
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Invalid macOS bundle version" >&2; exit 1; }
archive="MoonLabeler-$version-macos-arm64.zip"
ditto -c -k --sequesterRsrc --keepParent "$app" "$stage/$archive"
if [[ -e "$final" ]]; then
    [[ -x "$final/Contents/MacOS/MoonLabeler" ]] || { echo "Unexpected bundle at $final" >&2; exit 1; }
    mv "$final" "$stage/previous.app"
fi
mv "$app" "$final"
mv -f "$stage/$archive" "$dist/$archive"
trap - EXIT
rm -rf "$stage"
printf 'Built %s\n' "$dist/$archive"
