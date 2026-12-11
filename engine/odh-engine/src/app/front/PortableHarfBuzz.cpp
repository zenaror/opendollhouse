/* SPDX-License-Identifier: MPL-2.0 */
// The UI thread is the only caller. Keep OpenType shaping and Unicode data
// in the standalone build, without external font services or file APIs.
#define HB_TINY
#if defined(__ELF__)
// Linux Pango has its own shared HarfBuzz. Keep this copy private.
#define HB_EXTERN __attribute__((visibility("hidden"))) extern
#endif
#include "third_party/portable_shaping/harfbuzz/harfbuzz.cc"
