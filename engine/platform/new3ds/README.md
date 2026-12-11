# Experimental New Nintendo 3DS adapter

This target uses the same C++ engine with the dual-screen libctru adapter.
Building requires New Nintendo 3DS support, devkitARM, libctru, the devkitPro
3DS tools and the 3DS libiconv portlib. The script looks for the SDK in `~/Tools/devkitpro`. Set `DEVKITPRO`
and `DEVKITARM` if needed.

```sh
engine/cmake/build-new3ds-package.sh
```

The output is `build/new3ds-app/OpenDollhouse-new3ds.zip`, containing `.3dsx`,
`.smdh` and licenses. Extract the `3ds` directory to the SD card root. The script
builds an isolated copy of the current sources and refuses to accept sources
changed during compilation; run it again in that case to rebuild only what
is needed.

Copy your installation data to `3ds/OpenDollhouse/game`, preserving `GameData`,
`UserData`, expansion directories, audio and custom content. The package does
not include these files. Saves are in `3ds/OpenDollhouse/saves` and cache in
`3ds/OpenDollhouse/cache`. Do not delete saves when clearing cache. The game collects performance summaries in memory about every five seconds
and exports the latest session to `cache/opendollhouse-session.log` on normal
exit. An optional empty `3ds/OpenDollhouse/debug` file enables detailed
loading traces; it is not required for normal performance logs.

On a New 3DS, the session log also includes `[3ds-lot-open]` entries with the
recent phases of each lot opening. `before-render`, `render-complete` and
`first-submitted` distinguish entry to the renderer from submission of both
screens. Check the screens to confirm the first image actually appeared. Quit
normally to export the log. A process killed before normal exit can lose the
in-memory measurements.

Choose the game language on first launch. Use the D-pad or touch a language,
then press A or tap OK. Hold L while starting the app to change this choice.
Press B or tap Back to exit the app and keep any previous choice. The preference
is stored in `3ds/OpenDollhouse/saves/language.txt`.

To import the optional verified reference patches, place your four PIFF
files in `3ds/OpenDollhouse/reference-patches-import`. Hold **Select**
during startup to open the patches menu, then choose **X** to import.
**A** starts with the profile's saved selection. **Y** asks
for a folder on the SD card and loads its PIFFs for that launch only.
Use a full `sdmc:/...` path or a path relative to `3ds/OpenDollhouse`.
Launchers that pass arguments can also use `--resource-patches DIR` or
`--import-reference-patches DIR`. When an explicit request fails, the
menu lets you retry or choose the saved selection.
Place loose object IFF files in `game/Downloads` or its subfolders.
Keep the supplied `thai-breaks.bin` beside `opendollhouse.3dsx` for Thai word wrapping.

Open the `.3dsx` through the Homebrew Launcher. The memory limit depends on the
process used by the launcher; the engine retains the Sims3DS adapter's limits
and diagnostics. Building the package does not establish sufficient memory,
speed, audio, suspension or device playability. A CIA version requires its own
tools and packaging; this script does not generate CIA files.
