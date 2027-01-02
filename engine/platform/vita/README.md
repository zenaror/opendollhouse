# OpenDollhouse PS Vita

VitaMain launches the native Vita host (VitaHost.cpp). The Vita host owns the
platform loop, controller input, presentation and scheduling. It uses the
shared game simulation, content, and interface assets.
The player supplies the game installation separately. Building a VPK does not
establish device execution, memory use or performance.

## Building on Linux

You need VitaSDK, CMake, Ninja, Python 3 with Pillow 10.1 or newer, and the official sources for SDL2 2.30.0,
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
The staged background shows the current abbreviated Git commit (and a `-dirty`
suffix when tracked files differ). Source archives without Git metadata can
set `ODH_VITA_BUILD_REF` explicitly. The packaged application name is
OpenDollhouse in both ordinary and diagnostic builds.
To replace it for a local build, set `ODH_VITA_LIVEAREA_DIR` to a directory with
the same layout and indexed 8-bit PNGs. Use a separate `ODH_VITA_BUILD_ROOT`
for the customized package.

### Experimental retained GPU renderer

The regular package still builds with the SDL Vita GXM backend. An additional
local configuration can use VitaGL for the retained lot renderer. Configure
`engine/platform/vita` with the same VitaSDK toolchain, zlib and iconv prefix as
the regular build, and set `ODH_VITA_VITAGL_PREFIX` to a separate prefix containing
VitaGL and SDL2 built with the VitaGL backend and `SDL_HAVE_YUV=0`.

The tested dependency set is SDL2 2.32.8 with the VitaGL backend, VitaGL
`2bdbe895ddc6a7e410a9ea55a8f53d8173c61ad8`, vitaShaRK 1.7, math-neon
`0faab814782c071ff4015527f1ca955ab1ccc470`, SceShaccCgExt 1.0.1 and the VitaSDK
pthread library. The device requires the shader compiler module (libshacccg).
The standalone regular packaging script and relink kit cover the regular SDL
build; an experimental VitaGL package also needs its matching dependency sources
and relink inputs before distribution.

The private `vita-native-buffered-recovery` marker requests a 64 KiB newlib
buffer per staged stream during synchronous frame recovery. Checkpoint and
history streams close in sequence. The window ends before control returns to
gameplay. Saves, startup and final export use the ordinary buffer. Publication
still requires the original flush, sync, close, size check and rotation. The
marker is off by default and requires both private roots.

With `vita-native-load-catalog`, the private `vita-native-load-edit-panel`
marker loads the initial Buy and Build buttons in the existing lot loading
phase on editable lots. It uses the standard UI cache. No object previews,
fonts, placement operations or changes to the selected tool are involved.

The private `vita-native-zoom-release` marker lets continuous Life clear
a held D-pad up/down latch at the front of the SDL queue. A preceding
raw release from that controller stays queued. Presses, mixed input
before the release and focus changes still go through the host.
The independent private marker `vita-native-live-release` applies the same
rule to Cross (SDL A) when Life has resumed. Neither marker consumes the
press, a modifier release, or a release on another controller.
Run the SDL queue contract in `engine/tests/vita_zoom_release.cpp`.

With `vita-native-zoom-payloads`, the private `vita-native-archive-windows`
marker keeps up to eight 16 KiB demand reads from immutable .far archives
within the same sealed lot. It spends part of the existing decoded cache
budget and never issues speculative reads. Scene changes still rebuild
placement, lighting and depth. A different lot or reset releases the bytes.

The private `vita-native-frame-palette` marker requires
`vita-native-zoom-payloads`. For a sealed SPR2 frame, the Vita scene worker
checks only the palette selected by its header and default palette rules.
It compares every channel, including transparent colors. Equality applies
only to that palette ID during the current composition. Unsealed frames
retain descriptor identity. Run `odh-vita-scene-mailbox-contract` for the
cross-zoom palette, fallback, and slot lifetime checks.

The private `vita-native-coverage-blocks` marker requires
`vita-native-zoom-payloads`. On dense indexed rows it tests eight coverage
bytes together for uniform transparent or opaque groups. RGB still comes
from each palette index. Mixed groups and row tails use the scalar alpha
threshold. Depth sampling is unchanged. Run `odh-spatial-light-render`
to compare this path with generic and scalar indexed rendering.

The private `vita-native-pick-bounds` marker lets Live mode reject distant
objects before decoding their sprite textures during a camera change.
It uses the encoded dimensions of active layers only when available.
Possible hits still use the normal sprite, alpha and depth test. The
marker is off by default and does not affect editing or thumbnails.
For the host contract, build the comparison tree with
`-DCMAKE_CXX_FLAGS=-DODH_TEST_PORTABLE_PICK_BOUNDS` and run
`tests/vita_desktop_frames.py` against a normal desktop build. This also
checks the selected object, avatar flag, distance and depth over a grid
after each view change.

The private `vita-native-zoom-block-compare` marker requires zoom reuse.
On Vita it compares complete 64-byte blocks with NEON and checks every
remaining byte. Color (including transparent RGB) and depth must still
match exactly before the atlas owner can be reused. Off by default.

The private `vita-native-zoom-floor-frames` marker requires zoom payloads.
During loading, it indexes previously decoded medium floor tiles and shadow
masks by the exact file range in the lot bank. It reserves only the spare
part of the 2 MiB indexed-frame allowance after SPR# preparation. A miss,
a changed allocation exceeding the reservation, or a lot change falls back
to ordinary decoding. This is independent of retaining the terrain layer.
The marker is off by default and excluded from the gameplay profile.

The private `vita-native-compact-atlas` experiment requires retained zoom
images and the tested VitaGL allocation semantics. VitaGL's
`gpu_alloc_texture` clears a new linear RGBA texture when level zero has
null data. The renderer relies on that clear and fills the linear L8 depth
page with 204. Leave this marker off with other VitaGL revisions until both
the clear and the mapped layout are verified. The default path explicitly
initializes both pages in strips.

For private A/B runs, place empty marker files in the diagnostic save directory
before launch. `vita-world-gpu` enables the native-resolution retained world;
`portable-frame-worker-off` runs the same renderer without the worker.
`vita-gpu-worker-plan`, `vita-gpu-direct-hud` and `vita-gpu-pose-budget` enable
the experimental worker draw plan, direct HUD textures and bounded pose cache,
respectively. Remove the relevant marker and restart when comparing it off.
`portable-frame-overlap` enables an experimental overlap of the next simulation
job with presentation of an immutable completed Life frame. With
`vita-studio85-trace`, `vita-pipeline-trace` records the worker and presentation
timeline, repeat costs and observed thread scheduling in Studio85.
`portable-frame-sema` selects the experimental kernel semaphore wakeup for the
Vita worker. If initialization fails, it uses the regular condition variable.
`portable-frame-scheduling` additionally pins the host, game worker and audio
callback to separate Vita user cores and lowers the game worker's priority by
one step. It also enables the kernel semaphore wakeup.
`portable-frame-buffer-swap` enables the experimental HUD buffer exchange for
stable Life frames with overlap. Input actions and transitions retain the
immutable copied snapshot path.
The experimental marker `portable-frame-vblank` uses the Vita display counter
for stable two-refresh gameplay presentation and adaptive 60/30 menu pacing.
Loading is outside that deadline. `vita-native-ready-pacer` waits for either
the next display deadline or a completed game job before submitting a repeat,
so a completed state can be prepared immediately.
`vita-native-owner-ready-latch` applies this policy to the continuous Life owner:
it polls for an available composed scene during the spare refresh interval and
reserves time for HUD upload and drawing before presentation. It is off by
default and requires the ready pacer.
`vita-native-displayed-hover` lets the continuous Life owner use the immutable
last-presented scene's sprites and meshes for passive hover. Actual clicks
retain the game owner's regular picking path. This marker is off by default.
`vita-environment-events` replaces the incremental environment cache's full
entity scan with updates for notified changes, when `vita-environment-delta`
is also enabled. It is off by default and retains the existing room-score
refresh boundaries and full-scan fallback.
`vita-native-visual-events` uses the same object notifications for a separate
renderer occupancy and lighting cache. It preserves intermediate room visits,
refreshes changed object lighting inputs, and rebuilds the visual tile grid
only when its room bytes or geometry change. It requires
`vita-environment-events`, is off by default, and falls back to the original
scan if the object table cannot be indexed. The host equivalence harness checks
the candidate against independent full scans with `--profile visual-events-checked`.
`vita-native-continuous-scene` uses the existing asynchronous scene worker as
a continuous consumer of immutable Life publications (world and matching HUD).
The presenter consumes the latest completed scene without scheduling or
waiting on its CPU composition. Input and transitions stop and drain both
workers before returning App ownership to the host. It is off by default and
requires the continuous Life owner and asynchronous native scene worker.
`vita-native-sim-thread` requires that path, portable frame pacing and
simulation debt. It captures a scene before advancing the VM. The next
capture requires both a completed batch and a consumed publication. The marker
can be set in the save root or included in a packaged Vita feature profile.
`vita-native-sim-before-swap` allows that next capture after a successful
draw, before vblank and swap. Pending input still returns control to the
host. Both options are off by default.
`vita-native-plan-ready-release` additionally allows the next capture when the
presenter has the complete, immutable plan for the current frame and has
finished the corresponding simulation batch. The actual draw still controls
the displayed scene and the base for damage. Pending input takes precedence.
It requires `vita-native-sim-before-swap` and is off by default. Both markers
can be set in the save root of a build without a packaged profile, or listed
in a packaged profile and turned off with their respective `.disabled` files.
With `ODH_VITA_PSP2_TOOLING`, `vita-native-benchmark-fixture` sets the private
Studio85 benchmark seed and reference camera and logs read-back clocks. It is
intended for paired diagnostics and is off by default.

For a paired run on the regular VPK, use separate save and cache directories
inside `ux0:/data/PluginDevVita` and place `vita-native-cadence-ledger` in the
private save directory. Presentation rows stay in RAM until the application
exits normally. For a paired lot, add `vita-native-benchmark-fixture` and a
`vita-native-benchmark-scenario.txt` file with the house, tile X, tile Y,
rotation, zoom and seed. Optional trailing fields specify lead ticks and wall
mode. For delayed seeding, count from the initial lot view after applying
the fixture clock. Ticks completed during loading count toward the lead,
even if camera finalization runs later. Check the seed tick in both the
session log and the first census row before comparing runs.

This also records the simulation batches, census and loading timestamps. The batch CSV keeps the historical `people` field for live
avatars and adds `on_lot` for the non-ghost avatars inside the lot.
`vita-native-load-natural-camera` observes the existing camera for a separate
loading run. Reject incomplete CSVs and runs with dropped or overflowing
samples. These files are not needed in a player's save directory.

The experimental marker `vita-native-pose-pool` uses a Vita-specific geometry
builder and two native worker threads in addition to the scene owner. It
consumes captured visible-actor poses and keeps the ordinary pose-cache
policy controlled by `vita-gpu-pose-budget`.
The optional `vita-native-offscreen-model` marker defers visual animation
sampling for offscreen actors in Live mode, refreshing periodically and when
the current camera or gameplay needs their pose. Animation clocks and events
continue to run. The marker is off by default.
`vita-native-deferred-poses` moves pose preparation and caching into the Vita
scene stage. The game worker publishes frozen avatar inputs and the Vita
presenter prepares them while the next game job runs. In this profile the
scene plan is built after the native geometry, rather than on the game worker.
Additional private candidates are selected independently:

- `vita-native-static-roles` avoids materializing software-only static-layer bounds in the native GPU world.
- `vita-native-world-sprite-groups` uses retained immutable object sprite packets.
- `vita-native-deferred-sprites` publishes raw SPR2 descriptors for decoding in the native scene stage.
- `vita-native-image-lifetime` keeps an atlas epoch stable while immutable images enter and leave the scene.
- `vita-native-owned-object-groups` requires deferred sprites and image lifetime. It retains decoded image owners with each object group and avoids remapping retained commands through a packet-wide image index. This candidate is off by default.
- `vita-native-object-slots` is off by default. A private profile can update prepared object records in place when the camera and sprite inputs allow bounds reuse and the object count matches. It checks the identity and visual inputs at every position. Reordered or changed objects still rebuild their records. Software rendering keeps separate previous and current views for damage calculations.
- `vita-native-instance-templates` requires owned object groups. It publishes a shared immutable DGRP appearance and instance placement, lighting and layer flags, allowing the scene stage to resolve sprite commands without accessing the game owner.
- `vita-native-snapshot-versions` compares captured avatar context and bone matrices in the scene stage instead of hashing the source avatar on the game owner.
- `vita-native-shared-sprite-payloads` requires instance templates. It seals the bounded loading prefetch store and passes a read-only owner to the scene stage. The ordinary reader remains available on a miss.
- `vita-native-frame-storage` preallocates bounded publication slots in the first scene preparation, recycles storage only when all consumers release it, stamps the retained groups with the publication generation, and reuses temporary native pose buffers and scene ordering. It is off by default.
- `vita-native-final-entry-warm` selects the first completed Life scene for sprite-payload and GPU warming before presenting it. On a trip to Magic Town with a fresh portable GPU scene, an active surface and no pending dialogs, the first Life frame handles the initial draw without a synthetic pointer at the top-left corner. Other entries retain the preliminary draw. This option is off by default.
- `vita-native-arrival-setup` is private and off by default. It requires continuous Life and final entry warming. On a fresh Magic Town trip the travel picture stays visible while the VM finishes its first tick. If the time slice expires, the next slice resumes the same sweep without consuming another tick. At normal speed the VM can advance up to two more periods before drawing. It checks for a pending sweep, pause, interaction, dialog or departure before each extra period. Resumed visits keep the ordinary entry path. To verify the feature, force a yield during the first tick, compare VM hashes at matching tick numbers and check that a dialog stops the advance. Measure loading, input readiness and gaps in the first ten seconds separately. Exclude hidden ticks from presented frames.
- `vita-native-load-final-camera` is a private PSP2 Tooling fixture option. It sets the requested view during initial lot preparation and checks it again before the first Life draw. The post-entry seed marker retains its existing boundary.
- `vita-native-load-natural-camera` leaves the game camera in its natural entry position when the private fixture is enabled. It logs the first deliberate touch and the corresponding visible pause for a separate loading-control probe.
- `vita-native-avatar-mesh-cache` reuses the prepared GPU geometry of unchanged poses.
- `vita-native-lot-sprite-prefetch` prepares bounded raw sprite requests on lot loading.
- `vita-native-create-read-ahead` is a local opt-in for builds that accept local markers. During lot loading it prepares archive ranges for object definitions and fixed outfits, including idle hand textures. It can follow one already decoded local routine to find a person created after a failed type search. The cache keeps partial archive blocks around deferred bitmaps and can skip whole blocks of deferred strings and sounds when the fourth slot is in use. Raw data is limited to 512 KiB. The regular loader decodes the data and handles requests that cross a skipped range.
- `vita-native-functional-prefilter` applies the native area/score filters before functional-search checks.
- `vita-vm-person-check` enables the guarded person lookup during a simulation visit.
  To include the experimental autonomy workspace, configure Vita with
  `-DODH_VITA_REUSE_CHOICE_WORKSPACE=ON` or set the same variable to `ON`
  when running `engine/cmake/build-vita-package.sh`. This build option defaults
  to `OFF`. With the marker active, a search reuses temporary storage within
  that search and the interpreter can combine supported checks and object
  scans. It reads live values and keeps the original candidate order and
  instruction counts. Unsupported instructions use the ordinary interpreter.
- `vita-route-session-memo` (private, off by default) requires
  `vita-route-exhausted-memo`. Retain up to six exhausted route queries on
  the same worker across ticks and visits. Start, budget, options, ordered
  goals and every obstacle must match. No disk state or VM pointers.
  This cannot accelerate the first occurrence of a query.
- `vita-native-magic-staff-textures` (private, off by default) requires
  `vita-native-visitor-textures` and `vita-native-magic-arrival`. During
  loading of lot 94 it prepares fixed paletted textures for three vendors.
  The additional texture allowance is 256 KiB per bind. Staff definitions
  are inspected individually and discarded. Missing or unsupported outfits
  still load on demand. No simulation ticks run during this preparation.
- `vita-native-resident-visitors` (private, off by default) supplements the
  combined Magic Town visitor bank with up to 24 occupied-household character
  files, excluding the travelling family. It reserves at most 20 KiB per
  character for IFF windows, 768 KiB for archived suits and meshes and
  1536 KiB for textures, excluding allocator and container overhead.
  This does not create, move or choose any Sim.
- `vita-native-idle-window` (private, off by default) requires combined Magic
  visitor prefetch, textures and ranges. During lot loading, stage up to
  448 KiB of contiguous idle clips in the existing lot cache. Missing,
  overridden or scattered endpoints fall back to the ordinary provider.
- `vita-vm-silent-countdown` (private, off by default) takes the direct
  scheduler path for silent, sleeping owners between deadline checks.
- `vita-vm-owner-prefetch` (private, off by default) hints the next scheduler
  records during an unrestricted budgeted sweep. Each slot is still read
  from the live entity list after dispatch.
- `vita-vm-event-bindings` (private, off by default) indexes resolved motions
  with time properties when binding an animation. Clips above 64 motions use
  the full scan. Playback order, priority checks and cursors stay live.
- `vita-vm-social-checks` (private, off by default) fast-paths exact person
  types in script reads and the standard residential test during autonomous
  choices. Requires direct checks for the latter. No decision is cached.
- `vita-vm-pose-math` (private, off by default) uses binary32 register
  rounding barriers in bound quaternion blends on supported GCC builds
  and folds local translation into bone transforms. No poses are skipped.
- `vita-vm-rotation-window` (private, off by default) shares the fractional
  rotation weight across bound bones and skips unused second keys.
- `vita-route-search-storage` (private, off by default) requires
  `vita-route-batch-frontier`. Keep up to 128 KiB of empty vector capacity
  per simulation thread. New searches still rebuild all geometry and costs.
- `vita-route-check-storage` (private, off by default) requires
  `vita-route-search-storage`. Raise the per-thread frontier storage limit
  to 256 KiB, reserve obstacle and weight vectors, and reuse empty stack
  capacity for synchronous checks. Intersection checks still resolve and run
  each script with the current object, arguments and retained call words.
- `vita-route-object-fields` (private, off by default) requires
  `vita-route-check-storage`. Read stored routing fields directly and skip room
  lookups for objects that cannot block movement. Intersection scripts still
  run in manager order. Read the current penalty again after each check.
- `vita-route-pass-grid` (private, off by default) requires
  `vita-route-batch-frontier`. Within one query, the size-limited second pass
  may reuse the immutable weights and spatial index of a successful unrestricted
  pass. Nodes, frontier and regions restart on each pass. Nothing is shared
  across Sims, movement, or changes to obstacles.
- `vita-vm-choice-lookup` is off by default. With the autonomy workspace and
  `vita-vm-person-check`, each choice may reuse BHAV definitions from the same
  resource for that search. Each test still runs in order with live arguments.
  Nested choices restore their caller's table. If the table cannot be allocated,
  the interpreter looks up each definition normally. Use a private measurement
  profile for comparison. The regular gameplay profile omits this marker.
- `vita-avatar-scan` is off by default. A private measurement profile can enable it for fractional animation and the population ledger. It rejects exact game objects before casting, keeps the original entity order and filters, and requires no roster cache. Compare the complete per-tick roster and VM hashes with the same input. Ledger savings alone do not establish a gameplay improvement.
- `vita-vm-choice-definitions` is off by default and requires `vita-vm-choice-lookup`.
  Within one autonomy decision, reuse assembled routines keyed by BHAV and
  runtime version, and interaction rows keyed by table and index. Allocation
  failure keeps the original lookups. All checks run in their original order.
- `vita-vm-direct-checks` requires `vita-vm-choice-lookup` and fast VM dispatch.
  During an autonomous choice, validated global routines 355, 365 and 424 can
  run directly using the current roster, ages and lot. Unknown scripts, tracing
  and checks near the instruction limit use the interpreter. The regular
  gameplay profile leaves this experiment off.
- `vita-vm-choice-frames` requires `vita-vm-choice-lookup`. Reserve the existing
  eight reusable frames for synchronous checks. Ordinary scripts may sleep
  while holding frames across ticks and would exhaust this pool. Off by default.
- `vita-vm-choice-predicates` extends `vita-vm-choice-lookup` to social
  checks 8277, 8592 and 8617. Avatar types are resolved once per check.
  Person data and motives are read live. Room comparisons that can test
  the floor level stay in the interpreter. Off by default.
- `vita-native-adaptive-clocks` uses the Vita's normal and fast clock profiles with load and deadline hysteresis.
- `vita-trace-lot` contains a lot number when the detailed trace is enabled; its default is 85.
- `vita-lot-slow-entity` is for a separate diagnostic run. It reports Vita VM entity dispatches taking at least 400 ms with the tick, entry BHAV and instruction pointer, plus the process-wide direct I/O delta. It does not trace every instruction.

These markers have no effect in the desktop build. On Vita the cooperative VM
pacing and bounded simulation debt are enabled by default and can be compared
independently with `portable-frame-pacing-off` and `portable-frame-debt-off`.

## Packaged Vita feature profile

A regular VitaGL build can bundle a preset with the CMake setting
`-DODH_VITA_FEATURE_PROFILE=/absolute/path/to/profile.txt`. Put one supported
product marker per line, with optional comment lines starting with `#`.
The preset is compiled into the executable. The VPK includes a copy of the
manifest for inspection. A preset build ignores opt-in markers in the save
root. To isolate a bundled feature on the same executable, put an empty file
named `<marker>.disabled` in the save root. A regular VPK built without the
setting uses the existing save-root markers. The packaged preset cannot enable
diagnostics, private benchmark fixtures or adaptive clocks.

The optional `engine/platform/vita/gameplay-profile.txt` preset combines
the scene producer with camera input ownership, incremental terrain transfers,
HUD block comparison, warm zoom views and loading-time resource preparation.
Pass its absolute path to the setting above. Use a separate build directory
or clear the CMake cache entry to return to the default configuration.

The preset does not seed the game, select visitors or modify autonomy. Terrain
reuse depends on the camera and world layers remaining compatible. A change
of lot, zoom, palette or grid can require a fresh view. Verify a private
save across Life, Buy, Build and zoom changes when updating the preset.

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

## psp2-tooling (USB profiling)

For the psp2-tooling development environment, configure with
`-DODH_VITA_PSP2_TOOLING=ON` (or set `ODH_VITA_PSP2_TOOLING=ON` when using the
packaging script). Leave `ODH_VITA_BRIDGE_DIAGNOSTICS=OFF`. This configuration
keeps Release optimization, adds DWARF symbols and uses a non-ASLR SELF for
symbolization. It leaves stdout/stderr connected to the native TTY instead of
redirecting them to the PluginDevVita session log. Lot and save milestones and
the normal game's log messages are available on the live console.

```sh
ODH_VITA_PSP2_TOOLING=ON bash engine/cmake/build-vita-package.sh
```

Retain the unstripped `opendollhouse` ELF from the same build as
`eboot.bin` and the VPK. Supply this ELF for DTrace, system CPU profiles and
core-dump symbolization. Razor provides GPU metrics externally. The default
build output for this option is `build/vita-psp2-tooling-app`.

Use explicit `--save-root` and `--cache-dir` launch arguments for isolated
diagnostic profiles. The USB client's `launch ODH000001 [ARG...]` supports
passing these arguments. Use the same private profile, game content, clock settings
and gameplay markers when comparing performance. The existing optional cadence
ledger still identifies newly published game states, repeated presentations and
simulation ticks, which are distinct from hardware CPU/GPU metrics.

For a private seeded fixture with the cadence ledger enabled, the batch CSV
includes sorted on-lot GUIDs from the seed onward. The recorder retains
duplicate IDs and expands roster changes after play. The authored clock
marker is independent. Compare each engine's inclusive gameplay window with
the seed tick and last tick recorded for that run (exclude teardown).

```sh
python3 tests/vita_compare_population.py \
  --odh "$ODH_CSV" "$ODH_SEED_TICK" "$ODH_LAST_TICK" \
  --marco "$MARCO_CSV" "$MARCO_SEED_TICK" "$MARCO_LAST_TICK"
```

For Casa 69 add `--residential` and place each arm's `seed-admission.json`
beside its CSV. Both receipts must confirm seed 123456 on the first measured
presentation after 720 warm-up ticks. Marco records from the ready tick, so
the comparator checks every warm-up row before excluding it from the result.
ODH begins the ledger at the measurement seed.

For private Casa 69 motion captures with the extended TTYP start message,
add `--odh-motion-receipt` to `--residential`. Keep `active.json`, `tty.log`
and `vita-native-residential-motion.csv` beside the ODH batch CSV. The
comparator checks the runtime seed values, the seed tick and the configured
lead against the first presentation from the same PID. This replaces the
ODH JSON receipt only. Keep the Marco receipt. Missing or conflicting fields
invalidate this check even if the scenario requested the right seed.

Use the same visitor and ghost filters in the reference capture. Exit 0
confirms identical GUID lists throughout both windows. Exit 1 reports
differences or unequal coverage. Exit 2 rejects a missing identity column,
overflow, malformed rows or incomplete windows. Check camera, clocks, save
and control timing independently.

See [psp2-tooling's retail documentation](https://github.com/Grarak/psp2-tooling/blob/main/RETAIL.md)
for the USB setup, profiler and compatible firmware.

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
