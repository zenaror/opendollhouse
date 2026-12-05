#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
set -u
odh_launcher_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)" || exit 1
odh_game_dir="$(cd -- "$odh_launcher_dir/.." && pwd -P)" || exit 1
odh_save_root="${ODH_SAVE_ROOT:-$HOME/Library/Application Support/opendollhouse/saves}"
odh_cache_root="${ODH_CACHE_ROOT:-$HOME/Library/Caches/opendollhouse}"
cd -- "$odh_launcher_dir" || exit 1
printf 'OpenDollhouse — experimental macOS build\n'
ODH_MAC_LAUNCHER=1 "$odh_launcher_dir/bin/opendollhouse" --data-root "$odh_game_dir" \
  --save-root "$odh_save_root" --cache-dir "$odh_cache_root" "$@"
odh_game_status=$?
if [ "$odh_game_status" -ne 0 ]; then
  printf '\nThe game exited with error %s. Include the error above or the game log in your report.\n' "$odh_game_status"
  if [ -t 0 ]; then read -r -p 'Press Enter to close.'; fi
fi
exit "$odh_game_status"
