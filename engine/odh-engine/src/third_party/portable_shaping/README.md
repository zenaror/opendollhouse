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

The portable emoji sprites come from Noto Color Emoji 2.047 under
[SIL OFL 1.1](../../../LICENSES/OFL-1.1-NotoColorEmoji.txt). The input
NotoColorEmoji.ttf has SHA-256
`93cdc4ee9aa40e2afceecc63da0ca05ec7aab4bec991ece51a6b52389f48a477`.
The Unicode [Emoji 16.0 sequence list](https://www.unicode.org/Public/emoji/16.0/emoji-test.txt)
has SHA-256 `24f0c534e86cf142e2496953e8f0e46a3e702392911eddcd29c6cced85139697`.
Build the generator on the host with FreeType, HarfBuzz and zlib:

```sh
c++ -std=c++17 -O2 pack-emoji.cpp $(pkg-config --cflags --libs harfbuzz freetype2 zlib) -o pack-emoji
./pack-emoji NotoColorEmoji.ttf emoji-test.txt EmojiData.inc
```

The generator assigns an RGBA4444 sprite to each multi-codepoint sequence that
shapes into one color glyph. The runtime measures and draws the result once
per grapheme, preserving authored scalar glyphs. Its four-entry decoded cache
uses 3,212 bytes on ARM11. It does not load a font or PNG file during rendering.
