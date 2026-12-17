# OpenDollhouse

<a href="https://www.buymeacoffee.com/zenaro147" target="_blank"><img src="https://cdn.buymeacoffee.com/buttons/v2/default-yellow.png" alt="Buy Me A Coffee" style="height: 60px !important;width: 217px !important;" ></a>

An independent **C/C++** engine for playing The Sims 1 with files from your own
installation. The project aims to preserve the look and experience of the
original PC game, including its seven expansion packs.

OpenDollhouse is experimental. See the
[current status and limitations](docs/status.md) for what has been tested on
each platform.

## Start playing

You need the files from a complete **The Sims Complete Collection** installation.
They are not included with OpenDollhouse. Use an installed or extracted game
folder: an ISO alone is not enough. The engine does not require the original
executable or an inserted CD. Full Legacy Collection compatibility has not yet
been confirmed.

1. Download the package for your system from the [latest release](https://github.com/zenaror/opendollhouse/releases/latest).
2. On Linux and Windows, extract the entire `odl-launcher` folder into the game
   installation, next to `GameData` and `UIGraphics`. On macOS, keep the
   `odh-launcher` folder name used by the package.
3. Open the package launcher without arguments. For Android and consoles,
   follow the platform instructions below.

**[Installation instructions for each platform →](docs/installation.md)**

Download packages are available for Linux, Windows, macOS (Intel and Apple
Silicon), Android, New Nintendo 3DS, PlayStation Vita and Nintendo Switch.
See [which package to use](docs/testing-builds.md).

## Playing and getting help

- [Installation, language and saved games](docs/installation.md).
- [Keyboard shortcuts](docs/keyboard-controls.md).
- [Console and Android controls](docs/controls.md).
- [Troubleshooting and reporting a problem](docs/troubleshooting.md).
- [Recent changes](CHANGELOG.md).

OpenDollhouse saves are separate from the original game files. Back up your
saved games before updating a test build.

## Contributing

The shared C++ engine is in `engine/odh-engine/`. Platform adapters are in
`engine/platform/`. To build the project or contribute with an AI agent,
see the [contributor guides](docs/ai_agents/README.md).
Playing a prepared package does not require a compiler or .NET.

## How AI is used

AI assistants, including OpenAI Codex, help develop OpenDollhouse. We use
them to investigate how the original game behaves, write and review code,
run tests, and draft documentation. The project maintainers set the goals
and decide what to ship.

## Credits and license

The engine incorporates code from Sims3DS and draws on Simitone, FreeSims and FreeSO as references.
We preserve their authors' credits and licenses. Authorized original
contributions use [MPL-2.0](LICENSE); other components retain their own terms.
See [credits](docs/references.md) and [license notices](NOTICE.md).
The Sims and its expansions belong to Maxis/Electronic Arts; their data is not
distributed here.
