# Choose a package

Choose the file for your system under **Assets** on the [latest release](https://github.com/zenaror/opendollhouse/releases/latest).
These builds are experimental. Read the package instructions before updating.

## Find the package

The folder column is for people working from a source checkout. Local builds
are stored under `build/releases/debug/`.

| System | Folder | File to install or extract |
| --- | --- | --- |
| Linux x86_64 | `linux` | `OpenDollhouse-Linux-debug.tar.gz` |
| Windows x86_64 | `windows` | `OpenDollhouse-windows-x86_64.tar.gz` |
| macOS Intel | `macos-intel` | `OpenDollhouse-macos-x86_64-launcher.tar.gz` |
| macOS Apple Silicon | `macos-arm64` | `OpenDollhouse-macos-arm64-launcher.tar.gz` |
| Android ARM64 | `android` | `OpenDollhouse-arm64-debug.apk` |
| New Nintendo 3DS | `new3ds` | `OpenDollhouse-new3ds.zip` |
| PlayStation Vita | `psvita` | `OpenDollhouse.vpk` |
| Nintendo Switch | `switch` | `OpenDollhouse-Switch-debug.tar.gz` |

The Switch archive contains **one installable file**:
`switch/OpenDollhouse/opendollhouse.nro`. The corresponding-source archives
contain materials for building and redistributing the ports.

Each platform has been tested to a different extent. Check the
[current status](status.md#other-platforms) before choosing a device to
play on. Old 3DS support is desired, but no game package is available yet.

## Install or update

Follow the [installation guide](installation.md). The packages do not include
The Sims data: you must supply your own complete installation.

Close the game before updating, keep the package files together and preserve
your saves. Do not use the build delivery folder as a save folder.
Also keep the licenses and corresponding source code supplied with the build.

Keep a backup before updating or testing a development build. Use packages
from the same release when moving a save between devices.
