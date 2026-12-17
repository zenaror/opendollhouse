# Experimental PS Vita adapter

This adapter builds the same C++ engine and SDL application for a single screen.
The player supplies the game installation separately. Building a VPK does not
establish device execution, memory use or performance.

## Building on Linux

You need VitaSDK, CMake, Ninja and the official sources for SDL2 2.30.0,
zlib 1.3.1 and GNU libiconv 1.18. The script looks for the SDK in
`~/Tools/vitasdk` and sources in `~/Tools/odh-dependencies/sources`. Set `VITASDK`,
`ODH_SDL_SOURCE` and `ODH_ZLIB_SOURCE` to use other locations.

```sh
engine/cmake/build-vita-package.sh
```

The script builds dependencies in the isolated `build/vita-app/deps` directory;
it does not install files into the SDK. The expected output is
`build/vita-app/app/OpenDollhouse.vpk`. License notices accompany the VPK. The
script also produces `build/vita-app/OpenDollhouse-Vita-relink.tar.gz`; distribute
that kit alongside the VPK because the text-conversion library is statically
linked under the LGPL. This is not a public release and still needs package,
emulator and device validation.

The VPK includes the bundled LiveArea artwork from `livearea-art/` by default.
To replace it for a local build, set `ODH_VITA_LIVEAREA_DIR` to a directory with
the same layout and indexed 8-bit PNGs. Use a separate `ODH_VITA_BUILD_ROOT`
for the customized package.

## PluginDevVita logs

The regular VPK checks the local bridge once at startup. When the bridge is
active and its log directory is available, the game publishes its reports under
`ux0:/data/PluginDevVita/OpenDollhouse`. Otherwise it uses
`ux0:/data/OpenDollhouse/cache`. A session uses one destination for checkpoints,
recovery and the final report. Restart the game after enabling or disabling the
bridge. The regular VPK uses the usual saves in both cases.

### Diagnostic VPK

For an isolated diagnostic profile, set `ODH_VITA_BRIDGE_DIAGNOSTICS=ON` for the same
build script. The default output directory is then `build/vita-bridge-app`.
The VPK is named **OpenDollhouse Diagnostics** on the device. It uses the same
title ID, `ODH000001`, so keep the regular VPK available to restore afterward.
The diagnostic build uses the existing game data and separate
`bridge-saves` and `bridge-cache` directories under `ux0:/data/OpenDollhouse`.
Use a copy of the same test save and the same camera and actions for comparisons.

The build reuses the frame counters and the existing 64 KiB of fixed log buffers.
It records frame time, slower frames and loading milestones without opening a
second writer during gameplay. To collect the published report through
`vita_read_log`, use the relative path
`OpenDollhouse/opendollhouse-session.log`. For an interrupted session use
`OpenDollhouse/opendollhouse-recovery.txt`. If the game has already restarted,
also check `OpenDollhouse/opendollhouse-previous-recovery.txt`. Fetch logs
after the measured interval to keep bridge reads out of the frame measurements.

## Data and controls

The adapter looks for the copied installation at `ux0:/data/OpenDollhouse/game`,
with `GameData`, `UserData` and expansions at the same level. Saves and cache use
the sibling `saves` and `cache` directories, outside the original game data.

To select the optional pack, put your four reference PIFF files in
`ux0:/data/OpenDollhouse/reference-patches-import` and hold Select while
starting OpenDollhouse. The game verifies the files and saves a verified copy in the
profile. Once selected, the copy works without the import directory. Put loose
object IFF files in `game/Downloads` or its subfolders.

Presentation reuses the 800×600 PC canvas while preserving its aspect ratio on
the display. SDL supplies front touch and controller input. The left half of the
rear touchpad acts as L2 (right-click or drag); the right half acts as R2 (hold
a cursor click). Physical L/R rotate. Sticks move the camera and cursor. See the
[complete mapping](../../../docs/controls.md). Computer input tests do not
establish device behavior; touch, half orientation, controls, suspension,
resume and performance need physical retesting. Do not treat compilation as
parity with Linux.

### Lot resolution

The Vita uses the same scene resolution and sprite detail as the PC by default.
Antialiasing, shadows, lighting, interface effects and terrain and character detail
are separate graphics preferences. Match them in Options when comparing images
with the PC.

To lower memory use and rendering cost, quit OpenDollhouse and create an empty
file named `reduced-lot-resolution` in `ux0:/data/OpenDollhouse/saves`. Restart
the game. This uses smaller sprites at medium and near zoom, which can change
which object is selected near a sprite edge. Remove the file and restart to
restore native resolution. The app reads the marker once before opening any lot
and logs the active preset. Frame time and peak memory still need measurement on
physical hardware.

## Text conversion and relinking

Some VitaSDK installations have the `iconv.h` header without the library that
implements conversion. The preparer builds **only the library** GNU libiconv
1.18, using pinned source and hash, in `build/vita-app/deps`. It does not change
the SDK or shared codec, and does not include the command-line utility:

```sh
engine/cmake/prepare-vita-iconv.sh
```

The official [libiconv 1.18 source](https://ftp.gnu.org/pub/gnu/libiconv/libiconv-1.18.tar.gz)
and its recipe are placed in `deps/share/source`; notices are in
`deps/share/licenses`. The package uses GNU `libiconv_*` symbols, and CMake
receives that header and `libiconv.a` explicitly rather than accepting only the
SDK's incomplete header.

When building the VPK, the script creates a build-specific kit with application
objects, required static files, library sources and the actual link/executable
creation commands. The entire SDK is not copied. This lets you replace the
library and regenerate the package using your VitaSDK:

```sh
# After extracting the kit and replacing deps/lib/libiconv.a:
VITASDK="/path/to/vitasdk" python3 relink.py
```

The output is `app/OpenDollhouse-modified.vpk`. It preserves all files from the
kit's base VPK except the relinked executable. `RELINK.json` records the
compiler version and the hashes of the base VPK and its members. To rebuild the
library, see the kit's `README.txt`. Preserve the kit and sources when sharing the VPK;
providing only the executable does not preserve this option.

When updating only the LiveArea of an existing build, regenerate the kit from
that build with `create-relink-kit.py BUILD_ROOT VITASDK --base-vpk UPDATED.vpk`.
The replacement must include all five LiveArea files. The generator checks
that the executable, title metadata and all other files match the built VPK.

`tests/iconv` builds the real codec and links a small executable with the Vita
toolchain and `--no-undefined`. That link test does not run conversions on the
device or approve the interface or complete package.
