# OpenDollhouse fallback glyph atlas

The atlas contains bitmaps from GNU Unifont 16.0.04 under the SIL Open
Font License 1.1. The license and credits are in
[`OFL-1.1-OpenDollhouseFallback.txt`](../../../LICENSES/OFL-1.1-OpenDollhouseFallback.txt).

The original game faces and Inter still supply the glyphs they have. On
portable bitmap paths the fallback supplies additional Unicode glyphs
without a host font service. Measurement reads width metadata. Drawing
may decompress one 4 KiB page and keeps a fixed cache of 512 masks. The
atlas adds about 1.1 MB to read-only application data and requires no
font file reads while drawing. OpenDollhouse uses SheenBidi for visual
ordering and draws nonspacing masks over their base glyph. This path
offers bitmap text and is not a general OpenType shaper.

To regenerate, download the [GNU Unifont source
archive](https://unifoundry.com/pub/unifont/unifont-16.0.04/unifont-16.0.04.tar.gz)
and the [Unicode 16.0 character
database](https://www.unicode.org/Public/16.0.0/ucd/UnicodeData.txt).
Their SHA-256 digests are:

| File | SHA-256 |
|---|---|
| `unifont-16.0.04.tar.gz` | `2bd4e4679757126f48e1bf2c1be40b09aa92162bfedda4683ce5fbc70a2a5972` |
| `UnicodeData.txt` | `ff58e5823bd095166564a006e47d111130813dcf8bf234ef79fa51a870edb48f` |

```sh
python3 pack.py unifont-16.0.04.tar.gz UnicodeData.txt atlas.inc
```

The packed atlas is checked in so ordinary builds work offline and the
packaged source snapshot includes the exact bytes built for each target.
