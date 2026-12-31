#!/bin/zsh
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
root="${0:A:h}"
app="${MOON_DIST_DIR:-$root/dist}/native-macos/MoonLabeler.app/Contents/MacOS/MoonLabeler"
if [[ ! -x "$app" ]]; then
    "$root/build-macos.command"
fi
exec "$app" "$@"
