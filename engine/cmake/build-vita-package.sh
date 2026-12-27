#!/usr/bin/env bash
# Build dependencies in a project-specific prefix; never modify the SDK.
set -euo pipefail
odh_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
odh_tools=${ODH_TOOLS_ROOT:-"$HOME/Tools"}
export VITASDK=${VITASDK:-"$odh_tools/vitasdk"}
odh_source=${ODH_DEPENDENCY_SOURCES:-"$odh_tools/odh-dependencies/sources"}
odh_sdl=${ODH_SDL_SOURCE:-"$odh_source/SDL2-2.30.0"}
odh_zlib=${ODH_ZLIB_SOURCE:-"$odh_source/zlib-1.3.1"}
odh_bridge=${ODH_VITA_BRIDGE_DIAGNOSTICS:-OFF}
odh_psp2_tooling=${ODH_VITA_PSP2_TOOLING:-OFF}
odh_choice_workspace=${ODH_VITA_REUSE_CHOICE_WORKSPACE:-OFF}
case "$odh_choice_workspace" in
  ON|OFF) ;;
  *) printf 'ODH_VITA_REUSE_CHOICE_WORKSPACE must be ON or OFF\n' >&2; exit 2 ;;
esac
case "$odh_bridge" in
  ON) odh_default_build="$odh_root/build/vita-bridge-app" ;;
  OFF) odh_default_build="$odh_root/build/vita-app" ;;
  *) printf 'ODH_VITA_BRIDGE_DIAGNOSTICS must be ON or OFF\n' >&2; exit 2 ;;
esac
case "$odh_psp2_tooling" in
  ON)
    [[ "$odh_bridge" == OFF ]] || { printf 'Choose either PluginDevVita diagnostics or psp2-tooling\n' >&2; exit 2; }
    odh_default_build="$odh_root/build/vita-psp2-tooling-app"
    ;;
  OFF) ;;
  *) printf 'ODH_VITA_PSP2_TOOLING must be ON or OFF\n' >&2; exit 2 ;;
esac
odh_build=${ODH_VITA_BUILD_ROOT:-"$odh_default_build"}
mkdir -p "$odh_build"
odh_build=$(cd -- "$odh_build" && pwd)
odh_prefix="$odh_build/deps"
for odh_required in "$VITASDK/share/vita.toolchain.cmake" "$odh_sdl/CMakeLists.txt" "$odh_zlib/CMakeLists.txt"; do
  [[ -f "$odh_required" ]] || { printf 'Missing dependency: %s\n' "$odh_required" >&2; exit 2; }
done
odh_ccache=$(command -v ccache || true)
odh_common=(-G Ninja "-DCMAKE_TOOLCHAIN_FILE=$VITASDK/share/vita.toolchain.cmake" -DCMAKE_BUILD_TYPE=Release "-DCMAKE_INSTALL_PREFIX=$odh_prefix"
  "-DCMAKE_C_COMPILER_LAUNCHER=${CMAKE_C_COMPILER_LAUNCHER-$odh_ccache}"
  "-DCMAKE_CXX_COMPILER_LAUNCHER=${CMAKE_CXX_COMPILER_LAUNCHER-$odh_ccache}")
cmake -S "$odh_zlib" -B "$odh_build/zlib" "${odh_common[@]}" -DZLIB_BUILD_EXAMPLES=OFF
cmake --build "$odh_build/zlib" --target install --parallel "${ODH_BUILD_JOBS:-2}"
cmake -S "$odh_sdl" -B "$odh_build/SDL2" "${odh_common[@]}" -DVITA=ON -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST=OFF
cmake --build "$odh_build/SDL2" --target install --parallel "${ODH_BUILD_JOBS:-2}"
ODH_VITA_BUILD_ROOT="$odh_build" "$odh_root/engine/cmake/prepare-vita-iconv.sh"
cmake -S "$odh_root/engine/platform/vita" -B "$odh_build/app" "${odh_common[@]}" "-DCMAKE_PREFIX_PATH=$odh_prefix" "-DSDL2_DIR=$odh_prefix/lib/cmake/SDL2" "-DZLIB_ROOT=$odh_prefix" "-DODH_SDL_SOURCE=$odh_sdl" "-DODH_ZLIB_SOURCE=$odh_zlib" "-DODH_VITA_ICONV_ROOT=$odh_prefix" "-DODH_VITA_BRIDGE_DIAGNOSTICS=$odh_bridge" \
  "-DODH_VITA_PSP2_TOOLING=$odh_psp2_tooling" \
  "-DODH_VITA_REUSE_CHOICE_WORKSPACE=$odh_choice_workspace" \
  "-DODH_VITA_LIVEAREA_DIR=${ODH_VITA_LIVEAREA_DIR:-}" \
  "-DODH_VITA_BUILD_REF=${ODH_VITA_BUILD_REF:-}"
cmake --build "$odh_build/app" --parallel "${ODH_BUILD_JOBS:-2}"
python3 "$odh_root/engine/platform/vita/create-relink-kit.py" "$odh_build" "$VITASDK"
printf 'Experimental package: %s\n' "$odh_build/app/OpenDollhouse.vpk"
