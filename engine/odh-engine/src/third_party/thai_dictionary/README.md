# Thai line-breaking dictionaries

The word-break graph preserves Thai lexical boundaries when the portable
bitmap renderer wraps a paragraph. The renderer chooses line widths from its
own glyph metrics. Word boundaries can differ from Pango if the dictionary
versions or segmentation algorithms differ.

`thai-breaks.bin` is a separate data file for the ports. It is read and
validated once at startup and can be replaced without linking the engine.
The corresponding source is the editable `tdict-tlwg-0.1.29.txt` here,
formed by sorting and deduplicating the 16 UTF-8 `tdict-*.txt` inputs used by
[LibThai 0.1.29](https://github.com/tlwg/libthai/tree/v0.1.29/data).
The data is available under [LGPL 2.1 or later](../../../LICENSES/LGPL-2.1-TLWG-ThaiDictionary.txt),
as [confirmed by the maintainer](https://github.com/tlwg/libthai/issues/34).
OpenDollhouse does not link LibThai or libdatrie.

```sh
python3 pack.py --binary tdict-tlwg-0.1.29.txt thai-breaks.bin
```

The checked-in binary is 149,199 bytes. It has an `ODHTHAI1` header,
four little-endian 16-bit values for node count, edge count, root node and
longest word, and the packed offset, target, label and terminal arrays.
The application rejects invalid, truncated or oversized files. The loader
accepts at most 160 KiB, and there are no dictionary reads during layout.

The built-in fallback, `words.inc`, uses the
[ICU 77.1 Thai word list](https://raw.githubusercontent.com/unicode-org/icu/release-77-1/icu4c/source/data/brkitr/dictionaries/thaidict.txt)
from tag `457157a92aa053e632cc7fcfd0e12f8a943b2d11` under the
[Unicode License V3](../../../LICENSES/Unicode-3.0-ThaiWordList.txt).
The input `thaidict.txt` has SHA-256
`3166abde40c0f44ab91c28f5ce96d7d1472cb7882e1c0bda0a72f8f69dba4274`.

```sh
python3 pack.py thaidict.txt words.inc
```

| File | SHA-256 |
| --- | --- |
| `tdict-tlwg-0.1.29.txt` | `131203738d5d44b9aabd30c5465d745e1ecdb8b22f326c202408524d92fdf3c5` |
| `thai-breaks.bin` | `796a63ec9420a1afedc7f9ef86fd597a73ffcc55a2f418824db9f551f669e9a8` |
| `words.inc` | `df23ae720615a842fa0517d8833696f49dd9c3782e96806fbb0b7305e4f76e37` |
