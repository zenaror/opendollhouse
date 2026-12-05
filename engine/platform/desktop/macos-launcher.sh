#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
set -u
odh_launcher_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)" || exit 1
odh_game_dir="$(cd -- "$odh_launcher_dir/.." && pwd -P)" || exit 1
odh_save_root="${ODH_SAVE_ROOT:-$HOME/Library/Application Support/opendollhouse/saves}"
odh_cache_root="${ODH_CACHE_ROOT:-$HOME/Library/Caches/opendollhouse}"
# Resolve the cache used by the child before opening the launcher's own log.
# The engine creates the save directory after validating the final arguments.
odh_log_root="$odh_cache_root"
odh_arguments=("$@")
for ((i=0; i<${#odh_arguments[@]}; ++i)); do
  case "${odh_arguments[i]}" in
    --cache-dir) ((++i)); odh_log_root="${odh_arguments[i]:-}";;
    --data-root|--save-root|--language|--resource-patches|--import-reference-patches|--width|--height|--frames|--screenshot) ((++i));;
    --help) exec "$odh_launcher_dir/bin/opendollhouse" --help;;
  esac
done
cd -- "$odh_launcher_dir" || exit 1
mkdir -p -- "$odh_log_root" || exit 1
printf 'OpenDollhouse — experimental macOS build\nGame data: %s\nLog: %s/launcher.log\n' "$odh_game_dir" "$odh_log_root"
"$odh_launcher_dir/bin/opendollhouse" --data-root "$odh_game_dir" \
  --save-root "$odh_save_root" --cache-dir "$odh_cache_root" "$@" \
  2>&1 | tee -a "$odh_log_root/launcher.log"
odh_game_status=${PIPESTATUS[0]}
if [ "$odh_game_status" -ne 0 ]; then
  printf '\nThe game exited with error %s. Include this log in your report: %s/launcher.log\n' \
    "$odh_game_status" "$odh_log_root"
  if [ -t 0 ]; then read -r -p 'Press Enter to close.'; fi
fi
exit "$odh_game_status"
