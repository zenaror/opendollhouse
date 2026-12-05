# SheenBidi

The unchanged `Headers/` and `Source/` directories are from
[SheenBidi 2.9.0](https://github.com/Tehreer/SheenBidi/tree/v2.9.0),
commit `83f77108a2873600283f6da4b326a2dca7a3a7a6`.
The upstream release archive has SHA-256
`e90ae142c6fc8b94366f3526f84b349a2c10137f87093db402fe51f6eace6d13`.

OpenDollhouse compiles the upstream unity source through
`common/PortableBidiLibrary.c` for the CMake and devkitARM targets.
SheenBidi implements Unicode bidirectional ordering. The engine owns the
font selection, rasterization, wrapping and editable string state.

See [LICENSE](LICENSE) for the Apache License 2.0 terms.
