# Report slow performance on portable devices

Test builds collect diagnostics in memory while playing. The game exports
`opendollhouse-session.log` after audio and game files have closed. The report
keeps the beginning, recent text, and the first and latest recorded events for
lot entry, player saves and handled failures. The header records gaps if the
session generated more text than the buffer can hold. Measurements are
grouped about every five seconds.

| Device | Log location |
| --- | --- |
| PlayStation Vita | `ux0:/data/OpenDollhouse/cache/opendollhouse-session.log` |
| Nintendo Switch | `sdmc:/switch/OpenDollhouse/cache/opendollhouse-session.log` |
| New Nintendo 3DS | `sdmc:/3ds/OpenDollhouse/cache/opendollhouse-session.log` |
| Android debug APK | The app's private `cache/engine/opendollhouse-session.log`; see the command below. |

New 3DS performance logging does not require a `debug` file. That optional file
only enables detailed loading traces. Keep normal logs when reporting a stall.

With USB debugging already authorized, collect the Android debug APK's engine
log on your computer:

```sh
adb exec-out run-as org.opendollhouse cat cache/engine/opendollhouse-session.log > opendollhouse-android.log
```

This differs from Android's `logcat`, which also helps with Java/SDL startup
failures. `run-as` works with the debug APK; clearing app cache removes this log.

## Collect the log

1. Install the current build, keeping the `game` and `saves` folders.
2. Open the game. If it reaches the neighborhood, wait about 30 seconds.
3. If possible, enter a house and observe it for another 30 seconds.
4. On Vita, move the right stick and touch the front screen during the wait.
   Mention which of those inputs responded and which stalled.
5. Quit normally and copy `opendollhouse-session.log`. The preceding completed
   report is retained as `opendollhouse-previous-session.log`.

### Read a session's full history

The cache's `opendollhouse-log-history` directory contains one subdirectory per
session with published text. Each numbered TXT segment has its byte range and
checksum. The latest two summary reports keep their usual paths. Logs already
present on first startup are kept as `legacy-latest.txt` and, when available,
`legacy-previous.txt`.

Copy a `session-…` directory to your computer and reconstruct it from the
checkout. The command validates the segments and prints the recovered text in
order. It shows gaps where bytes were overwritten in RAM before a write window
became available.

```sh
python3 tools/reconstruct_session_history.py /path/to/session-directory > session-history.log
```

Segments are published between completed frames when there is enough new text
and storage is available. Normal exit publishes the remaining text. On
interruption, the last published segment determines the recovery boundary. Text
still in RAM can be lost and power loss can affect persistence. A full storage
volume leaves published segments accessible. Later attempts retry the same
range while it is still in memory. History uses cache space as you play, so
keep its folder when collecting diagnostics across sessions.

## Collect a report after a crash

Look in the same cache directory for `opendollhouse-recovery.txt`. It marks the
current session as incomplete. The game starts it before loading content and
can update it before the first lot load, after successful player saves and at
periodic frame boundaries. The audio callback can play its buffered samples
while a checkpoint owns storage. A decoder refill already in progress defers
the checkpoint. After relaunch, look for
`opendollhouse-previous-recovery.txt`. The report contains the last saved
checkpoint. A hard crash or power loss can still lose events recorded after it.

An existing `opendollhouse-session.log` may belong to the last normal exit.
Include your device, package, last screen, and any error code or crash report.
For the Android debug APK, substitute the recovery filename in the same
`adb exec-out` command.

### Device crash reports and performance traces

The session and recovery files are the first things to send. Copy them after
leaving the game or after a crash. Include the build, device, approximate time
and last action. Use system reports when available on your existing setup.

| Device | Evidence to collect after a crash |
| --- | --- |
| PlayStation Vita | Photograph the error code and copy any `.psp2dmp` created by the system. The [Vita core dump analyser](https://github.com/bgK/vita-core-dump) can pair a dump with the matching build's ELF. |
| New Nintendo 3DS | Photograph the ARM11 exception screen if Luma3DS displays one. Keep its dump if offered. Use the [Luma3DS exception dump parser](https://github.com/LumaTeam/luma3ds_exception_dump_parser) with symbols from the same build. |
| Nintendo Switch | Photograph the error and retain any matching files from `atmosphere/crash_reports/` or `atmosphere/fatal_reports/` if the installed firmware provides them. Record handheld or docked mode and how homebrew started. [Crash reports](https://github.com/Atmosphere-NX/Atmosphere/blob/3e8915011e1de89f595462d929c1cc3294470896/stratosphere/creport/source/creport_crash_report.cpp#L306-L333) · [Fatal reports](https://github.com/Atmosphere-NX/Atmosphere/blob/master/docs/components/modules/fatal.md) |
| Android and Retroid | Collect the recovery file and the crash entry promptly. With ADB already authorized, `adb logcat -b crash -d` reads the crash buffer. Report entries from OpenDollhouse around the time of the crash. The maintainer can decode native frames with [ndk-stack](https://developer.android.com/ndk/guides/ndk-stack) and matching symbols. [Logcat](https://developer.android.com/tools/logcat) |

For slow gameplay, start with the built-in timing summaries. Use the same save,
scene and settings for any comparison. Enable verbose loading diagnostics on
New 3DS or [System Tracing](https://developer.android.com/topic/performance/tracing/on-device)
on Android in a separate reproduction. Collect the resulting file after the run.

For display problems, also report whether the image was stretched, shifted or
cropped. A photo can help show whether the whole lower panel is visible.

New Vita and Switch builds also record `[cold-ui]` lines when preparing interface
artwork or portraits. These include elapsed time and file-read counts, helping
separate a slow first menu opening from slow drawing afterward. On Vita and
Switch, keep the existing `cache` folder when updating. To report a slow action
menu, open it twice in the same house, then try it once after restarting the
game. These steps show which work the engine repeats. In the portrait-loading
entry, `live_dirs_reused` counts folders the game could reuse from memory
instead of reading them again from the card.

On Vita and Switch, `[portable-perf] lot scene` records the size used to draw
the lot. Switch uses 800×600 at all three zoom levels. Vita uses 400×300 at
the two closer zoom levels and 800×600 at the widest. Both draw menus and text
at 800×600. Mention the zoom level if a slowdown changes with zoom.

`[lot-entry]` lines separate the first house frame into preparation, input,
simulation, drawing and audio. They appear once per house entry, helping locate
a loading delay without adding information to the game screen.

If a resource file cannot open, the log includes its path and the system error
when available. Resource handle counters cover this reader service, not every
file opened by the whole application. Keep the complete log when reporting it.

The log helps identify which stage took time and how much memory the program
used. The header counts bytes discarded if the in-memory log fills. Send the whole
file with your steps, or mention if it is empty or missing.

See the [installation guide](installation.md) and [controls](controls.md).
