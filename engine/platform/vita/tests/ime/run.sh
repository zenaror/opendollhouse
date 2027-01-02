#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
engine=$(cd "$here/../../../.." && pwd)
work=$(mktemp -d)
trap 'rm "$work/keyboard" 2>/dev/null || true; rmdir "$work"' EXIT
read -r -a flags <<< "${SDL2_CFLAGS:-$(pkg-config --cflags sdl2)}"
"${CXX:-c++}" -std=c++17 -I"$here" -I"$engine/platform/desktop" \
  -I"$engine/odh-engine/src" -I"$engine/../include" "${flags[@]}" \
  "$here/keyboard.cpp" -o "$work/keyboard"
"$work/keyboard"
