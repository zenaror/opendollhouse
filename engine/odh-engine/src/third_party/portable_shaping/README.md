# OpenType shaping for the game's bitmap text path

The fallback uses HarfBuzz 8.3.0 under the license in
[engine notices](../../../LICENSES/HarfBuzz.txt). The included sources are the dependency
closure of upstream `src/harfbuzz.cc` with `HB_TINY` enabled, checked with GNU
C++, MinGW and devkitARM. The upstream archive
[`harfbuzz-8.3.0.tar.gz`](https://codeload.github.com/harfbuzz/harfbuzz/tar.gz/refs/tags/8.3.0)
has SHA-256 `6a093165442348d99f3307480ea87ed83bdabaf642cdd9548cff6b329e93bfac`.
The font rasterizer is `stb_truetype.h` from stb commit
`6b5799bae8a1fe3792691ef4b72ae26434c3e799`, used under MIT.

The Noto Sans Regular faces and Noto Serif Tibetan come from
[the Noto font project](https://github.com/notofonts/noto-fonts), as packaged in
`fonts-noto-core` 20201225-2. The original font filenames and SHA-256 digests
appear in `fonts.inc`. The fonts are under SIL Open Font License 1.1. To
regenerate the independent compressed font blobs from the matching TrueType files:

```sh
python3 pack.py /usr/share/fonts/truetype/noto fonts.inc
```

The Linux reference uses its existing Pango backend. The game bitmap path
keeps its authored faces and delegates the complex runs listed in
`pack.py` to the embedded fonts. The text, indices, and serialized data retain
logical UTF-8 order. Font loading and shaping use the UI thread; there are no
font file reads during rendering.
