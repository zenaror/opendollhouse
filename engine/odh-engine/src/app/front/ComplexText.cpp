/* SPDX-License-Identifier: MPL-2.0 */
#include "app/front/ComplexText.h"
#include "app/front/UTF8Grapheme.h"
#include <SheenBidi/SBCodepointSequence.h>
#include "app/Canvas.h"
#if defined(__ELF__)
#define HB_EXTERN __attribute__((visibility("hidden"))) extern
#endif
#include "third_party/portable_shaping/harfbuzz/hb.h"
#include "third_party/portable_shaping/harfbuzz/hb-ot.h"
#undef HB_EXTERN

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "third_party/portable_shaping/stb_truetype.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <zlib.h>

namespace simapp::front {
namespace {

struct FontData {
    SBScript Script;
    const uint8_t* Packed;
    size_t PackedSize;
    size_t Size;
};

#include "third_party/portable_shaping/fonts.inc"

const FontData* FindFont(SBScript script) {
    const auto it = std::find_if(std::begin(fonts), std::end(fonts),
        [script](const FontData& font) { return font.Script == script; });
    return it == std::end(fonts) ? nullptr : it;
}

using HbFont = std::unique_ptr<hb_font_t, decltype(&hb_font_destroy)>;
using HbBuffer = std::unique_ptr<hb_buffer_t, decltype(&hb_buffer_destroy)>;

struct Face {
    const FontData* Data = nullptr;
    std::unique_ptr<uint8_t[]> Bytes;
    HbFont Font{nullptr, hb_font_destroy};
    stbtt_fontinfo Outline{};

    bool Load(const FontData& data) {
        std::unique_ptr<uint8_t[]> bytes(new (std::nothrow) uint8_t[data.Size]);
        if (!bytes) return false;
        uLongf size = data.Size;
        if (uncompress(bytes.get(), &size, data.Packed, data.PackedSize) != Z_OK ||
            size != data.Size || !stbtt_InitFont(&Outline, bytes.get(), 0)) return false;
        auto* blob = hb_blob_create_or_fail(reinterpret_cast<const char*>(bytes.get()), size,
                                           HB_MEMORY_MODE_READONLY, nullptr, nullptr);
        if (!blob) return false;
        auto* face = hb_face_create(blob, 0);
        Font.reset(hb_font_create(face));
        hb_face_destroy(face);
        hb_blob_destroy(blob);
        hb_ot_font_set_funcs(Font.get());
        Bytes = std::move(bytes);
        Data = &data;
        return true;
    }
};

const Face* GetFace(SBScript script) {
    // Independent font payloads are in read-only program data. Keep only two
    // unpacked fonts so a switch of script never needs to read from the card.
    static std::array<Face, 2> faces;
    static size_t next = 0;
    const auto* data = FindFont(script);
    if (!data) return nullptr;
    for (const auto& face : faces) if (face.Data == data) return &face;
    auto& face = faces[next++ % faces.size()];
    face.Font.reset();
    face.Bytes.reset();
    face.Data = nullptr;
    return face.Load(*data) ? &face : nullptr;
}

constexpr int MaskSide = 48;
struct Mask {
    const FontData* Font = nullptr;
    uint32_t Glyph = 0;
    int Size = 0;
    int Left = 0, Top = 0, Width = 0, Rows = 0;
    std::array<uint8_t, MaskSide * MaskSide> Pixels;
};

float OutlineScale(const Face& face, int size) {
    return stbtt_ScaleForMappingEmToPixels(&face.Outline, float(size) / 64);
}

const Mask* GlyphMask(const FontData& font, const Face*& outline, uint32_t id, int size) {
    static std::array<Mask, 48> masks{};
    const auto fontSlot = size_t(&font - fonts);
    auto& mask = masks[(id * 29u + unsigned(size) * 17u + fontSlot * 11u) % masks.size()];
    if (mask.Font == &font && mask.Glyph == id && mask.Size == size) return &mask;
    if (!outline) outline = GetFace(font.Script);
    if (!outline) return nullptr;
    const float scale = OutlineScale(*outline, size);
    mask.Font = &font;
    mask.Glyph = id;
    mask.Size = size;
    int right, bottom;
    stbtt_GetGlyphBitmapBox(&outline->Outline, id, scale, scale, &mask.Left, &mask.Top, &right, &bottom);
    mask.Width = std::max(0, right - mask.Left);
    mask.Rows = std::max(0, bottom - mask.Top);
    if (mask.Width && mask.Rows && mask.Width <= MaskSide && mask.Rows <= MaskSide) {
        mask.Pixels.fill(0);
        stbtt_MakeGlyphBitmap(&outline->Outline, mask.Pixels.data(), mask.Width, mask.Rows,
                             MaskSide, scale, scale, id);
    }
    return &mask;
}

void BlendMask(Canvas& canvas, int x, int y, uint32_t color, int width, int rows, const uint8_t* pixels) {
    for (int row = 0; row < rows; ++row)
        for (int col = 0; col < width; ++col)
            canvas.BlendA(x + col, y + row, color, pixels[row * MaskSide + col]);
}

void PaintOversize(Canvas& canvas, const Face& face, const Mask& mask, int x, int y, uint32_t color) {
    // A long Arabic presentation-form ligature can be wider than a cache
    // cell. Rasterize only its visible tiles with the same TrueType origin.
    stbtt_vertex* vertices = nullptr;
    const int count = stbtt_GetGlyphShape(&face.Outline, mask.Glyph, &vertices);
    if (count <= 0) return;
    const float scale = OutlineScale(face, mask.Size);
    static std::array<uint8_t, MaskSide * MaskSide> tile;
    for (int row = std::max(0, -y); row < std::min(mask.Rows, canvas.Height - y); row += MaskSide) {
        for (int col = std::max(0, -x); col < std::min(mask.Width, canvas.Width - x); col += MaskSide) {
            const int width = std::min({MaskSide, mask.Width - col, canvas.Width - x - col});
            const int rows = std::min({MaskSide, mask.Rows - row, canvas.Height - y - row});
            tile.fill(0);
            stbtt__bitmap bitmap{width, rows, MaskSide, tile.data()};
            stbtt_Rasterize(&bitmap, 0.35f, vertices, count, scale, scale, 0, 0,
                            mask.Left + col, mask.Top + row, 1, face.Outline.userdata);
            BlendMask(canvas, x + col, y + row, color, width, rows, tile.data());
        }
    }
    stbtt_FreeShape(&face.Outline, vertices);
}

struct UnshapedMark {
    char32_t Codepoint;
    size_t Offset;
    size_t BaseOffset;
};

struct SourceRange {
    size_t Begin, End;
};

std::vector<SourceRange> MissingClusters(const hb_glyph_info_t* glyphs, unsigned count,
                                         bool rtl, size_t start, size_t bytes) {
    std::vector<SourceRange> missing;
    size_t offset = 0;
    bool absent = false;
    for (unsigned i = 0; i < count; ++i) {
        const auto& glyph = glyphs[rtl ? count - 1 - i : i];
        const size_t cluster = glyph.cluster - start;
        if (cluster != offset) {
            if (absent) missing.push_back({offset, cluster});
            offset = cluster;
            absent = false;
        }
        absent |= glyph.codepoint == 0;
    }
    if (absent) missing.push_back({offset, bytes});
    return missing;
}

std::vector<UnshapedMark> MissingMarks(hb_font_t* font, std::string_view text,
                                       const std::vector<SourceRange>& missing) {
    std::vector<UnshapedMark> marks;
    const SBCodepointSequence sequence{SBStringEncodingUTF8, text.data(), text.size()};
    auto unknown = missing.begin();
    size_t anchor = std::string_view::npos;
    for (SBUInteger at = 0; at < sequence.stringLength;) {
        const auto offset = at;
        const auto code = SBCodepointSequenceGetCodepointAt(&sequence, &at);
        if (at <= offset) return {};
        if (UnicodeDefaultIgnorable(code)) continue;
        const auto category = SBCodepointGetGeneralCategory(code);
        hb_codepoint_t id = 0;
        if (category == SBGeneralCategoryMN || category == SBGeneralCategoryME) {
            while (unknown != missing.end() && unknown->End <= offset) ++unknown;
            if (unknown != missing.end() && unknown->Begin <= offset &&
                !hb_font_get_nominal_glyph(font, code, &id)) {
                marks.push_back({static_cast<char32_t>(code), offset,
                                 anchor == std::string_view::npos ? offset : anchor});
            }
        } else if (!SBGeneralCategoryIsMark(category) && hb_font_get_nominal_glyph(font, code, &id)) {
            anchor = offset;
        }
    }
    return marks;
}

void RefillWithoutMissingMarks(hb_buffer_t* buffer, std::string_view context, size_t start, size_t length,
                               const std::vector<UnshapedMark>& marks) {
    const SBCodepointSequence sequence{SBStringEncodingUTF8, context.data() + start, length};
    hb_buffer_clear_contents(buffer);
    hb_buffer_add_utf8(buffer, context.data(), int(context.size()), start, 0);
    auto missing = marks.begin();
    for (SBUInteger at = 0; at < sequence.stringLength;) {
        const auto offset = at;
        const auto code = SBCodepointSequenceGetCodepointAt(&sequence, &at);
        if (at <= offset) break;
        if (missing != marks.end() && missing->Offset == offset) ++missing;
        else hb_buffer_add(buffer, code, start + offset);
    }
    hb_buffer_add_utf8(buffer, context.data(), int(context.size()), start + length, 0);
}

template <typename Iterator>
ComplexFallbackMark AnchorMark(Iterator begin, Iterator end, UnshapedMark mark) {
    auto previous = std::upper_bound(begin, end, mark.BaseOffset,
        [](size_t offset, const ComplexGlyph& glyph) { return offset < glyph.Cluster; });
    if (begin == end) return {mark.Codepoint, 0, 0};
    if (previous == begin) {
        // A standalone mark before the first native cluster is aligned with
        // that cluster instead of replacing the whole run.
        return {mark.Codepoint, begin->X, begin->Advance};
    }
    const auto cluster = std::prev(previous)->Cluster;
    float left = std::numeric_limits<float>::max();
    float right = std::numeric_limits<float>::lowest();
    while (previous != begin && std::prev(previous)->Cluster == cluster) {
        const auto& glyph = *--previous;
        if (glyph.Advance <= 0) continue;
        left = std::min(left, glyph.X);
        right = std::max(right, glyph.X + glyph.Advance);
    }
    return right > left ? ComplexFallbackMark{mark.Codepoint, left, right - left}
                        : ComplexFallbackMark{mark.Codepoint, 0, 0};
}

}

bool HasComplexFont(SBScript script) {
    return FindFont(script) != nullptr;
}

std::shared_ptr<const ComplexRun> ShapeComplexRun(std::string_view text, SBScript script,
                                                  bool rightToLeft, int height) {
    return ShapeComplexRun(text, 0, text.size(), script, rightToLeft, height);
}

std::shared_ptr<const ComplexRun> ShapeComplexRun(std::string_view context, size_t offset, size_t length,
                                                  SBScript script, bool rightToLeft, int height) {
    if (!length || offset > context.size() || length > context.size() - offset ||
        context.size() > size_t(std::numeric_limits<int>::max())) return {};
    // HarfBuzz 8.3 reads at most five codepoints on each side of an item.
    // Cache the relevant context without retaining the rest of a long line.
    SBUInteger from = offset, to = offset + length;
    const SBCodepointSequence nearby{SBStringEncodingUTF8, context.data(), context.size()};
    for (int i = 0; i < 5 && from > 0; ++i) SBCodepointSequenceGetCodepointBefore(&nearby, &from);
    for (int i = 0; i < 5 && to < nearby.stringLength; ++i) SBCodepointSequenceGetCodepointAt(&nearby, &to);
    context = context.substr(from, to - from);
    offset -= from;
    const auto text = context.substr(offset, length);
    struct CachedRun {
        std::string Text;
        size_t Offset = 0, Length = 0;
        SBScript Script = SBScriptZYYY;
        bool RightToLeft = false;
        int Height = 0;
        std::shared_ptr<const ComplexRun> Run;
    };
    static std::array<CachedRun, 8> cache;
    static size_t next = 0;
    const bool cacheable = length <= 256;
    if (cacheable) {
        for (const auto& item : cache) {
            if (item.Script == script && item.Height == height && item.RightToLeft == rightToLeft &&
                item.Offset == offset && item.Length == length && item.Text == context) return item.Run;
        }
    }
    const auto* face = GetFace(script);
    if (!face) return {};
    const HbBuffer buffer(hb_buffer_create(), hb_buffer_destroy);
    hb_buffer_add_utf8(buffer.get(), context.data(), int(context.size()), offset, int(length));
    hb_buffer_set_direction(buffer.get(), rightToLeft ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
    // The browser/SDK keyboard sends UTF-8 in logical order. Guess the
    // Unicode script from the run, retaining joiners and combining marks.
    hb_buffer_guess_segment_properties(buffer.get());
    hb_segment_properties_t properties;
    hb_buffer_get_segment_properties(buffer.get(), &properties);
    hb_shape(face->Font.get(), buffer.get(), nullptr, 0);
    if (!hb_buffer_allocation_successful(buffer.get())) return {};
    unsigned count = 0;
    const auto* info = hb_buffer_get_glyph_infos(buffer.get(), &count);
    // Leave only the missing marks to the bitmap painter. Reuse the
    // shaping buffer and keep the original byte offsets and join controls.
    std::vector<UnshapedMark> marks;
    if (count && std::any_of(info, info + count, [](const hb_glyph_info_t& glyph) { return glyph.codepoint == 0; })) {
        const auto missing = MissingClusters(info, count, rightToLeft, offset, length);
        marks = MissingMarks(face->Font.get(), text, missing);
    }
    if (!marks.empty()) {
        RefillWithoutMissingMarks(buffer.get(), context, offset, length, marks);
        hb_buffer_set_segment_properties(buffer.get(), &properties);
        hb_shape(face->Font.get(), buffer.get(), nullptr, 0);
        if (!hb_buffer_allocation_successful(buffer.get())) return {};
        info = hb_buffer_get_glyph_infos(buffer.get(), &count);
    }
    if (count && std::any_of(info, info + count, [](const hb_glyph_info_t& glyph) { return glyph.codepoint == 0; })) {
        // Give the remaining missing spacing glyphs a source position of
        // their own. Other glyphs keep their contextual shaping and advances.
        RefillWithoutMissingMarks(buffer.get(), context, offset, length, marks);
        hb_buffer_set_cluster_level(buffer.get(), HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
        hb_buffer_set_segment_properties(buffer.get(), &properties);
        hb_shape(face->Font.get(), buffer.get(), nullptr, 0);
        if (!hb_buffer_allocation_successful(buffer.get())) return {};
        info = hb_buffer_get_glyph_infos(buffer.get(), &count);
    }
    const auto* positions = hb_buffer_get_glyph_positions(buffer.get(), nullptr);
    int top = 0, bottom = 0;
    for (unsigned i = 0; i < count; ++i) {
        int glyphBottom, glyphTop;
        if (info[i].codepoint && stbtt_GetGlyphBox(&face->Outline, info[i].codepoint, nullptr,
                                                  &glyphBottom, nullptr, &glyphTop)) {
            // The SDKs can typedef HarfBuzz's 32-bit position as int or long.
            const auto offset = int(positions[i].y_offset);
            bottom = std::min(bottom, glyphBottom + offset);
            top = std::max(top, glyphTop + offset);
        }
    }
    // Use the UI's nominal size and only reduce it for a run whose ink
    // including combining marks is taller than the available line.
    const int nominal = height * 64;
    const float ink = float(top - bottom) * OutlineScale(*face, nominal);
    const int size = std::max(1, ink > height ? int(nominal * height / ink) : nominal);
    const float scale = OutlineScale(*face, size);
    auto shaped = std::make_shared<ComplexRun>();
    shaped->Glyphs.reserve(count);
    shaped->Baseline = int(std::lround((height + float(top + bottom) * scale) / 2));
    shaped->RasterSize = size;
    const SBCodepointSequence sequence{SBStringEncodingUTF8, text.data(), text.size()};
    for (unsigned i = 0; i < count; ++i) {
        const auto& position = positions[i];
        const float advance = position.x_advance * scale;
        const auto cluster = info[i].cluster - offset;
        SBUInteger cursor = cluster;
        const bool missingGlyph = info[i].codepoint == 0;
        const char32_t fallback = missingGlyph
            ? static_cast<char32_t>(SBCodepointSequenceGetCodepointAt(&sequence, &cursor)) : 0;
        shaped->HasMissingGlyphs |= missingGlyph;
        shaped->Glyphs.push_back({info[i].codepoint, fallback, cluster,
                                  shaped->Advance + position.x_offset * scale,
                                  position.y_offset * scale, advance});
        shaped->Advance += advance;
    }
    shaped->FallbackMarks.reserve(marks.size());
    for (const auto& mark : marks)
        shaped->FallbackMarks.push_back(rightToLeft
            ? AnchorMark(shaped->Glyphs.rbegin(), shaped->Glyphs.rend(), mark)
            : AnchorMark(shaped->Glyphs.begin(), shaped->Glyphs.end(), mark));
    if (cacheable && count + marks.size() <= 128)
        cache[next++ % cache.size()] = {std::string(context), offset, length, script, rightToLeft, height, shaped};
    return shaped;
}

void PaintComplexRun(Canvas& canvas, const ComplexRun& run, SBScript script,
                     int x, int y, uint32_t color) {
    const auto* font = FindFont(script);
    if (!font) return;
    const Face* outline = nullptr;
    const int baseline = y + run.Baseline;
    for (const auto& glyph : run.Glyphs) {
        if (!glyph.Id) continue;
        const auto* mask = GlyphMask(*font, outline, glyph.Id, run.RasterSize);
        if (!mask) return;
        const int left = x + int(std::lround(glyph.X)) + mask->Left;
        const int top = baseline - int(std::lround(glyph.Y)) + mask->Top;
        if (mask->Width > MaskSide || mask->Rows > MaskSide) {
            if (!outline) outline = GetFace(script);
            if (!outline) return;
            PaintOversize(canvas, *outline, *mask, left, top, color);
        } else {
            BlendMask(canvas, left, top, color, mask->Width, mask->Rows, mask->Pixels.data());
        }
    }
}

}
