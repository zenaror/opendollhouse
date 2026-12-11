/* SPDX-License-Identifier: MPL-2.0 */
#include "app/front/CompactText.h"
#include "app/front/ComplexText.h"
#include "app/front/EmojiText.h"
#include "app/front/UTF8Grapheme.h"
#include "app/front/ResGraphics.h"
#include "app/front/ThaiLineBreaks.h"
#include "linux_text_codec.hpp"
#include <SheenBidi/SheenBidi.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <vector>
#include <zlib.h>

namespace simapp::front {
namespace {

struct Scalar {
    char32_t value;
    size_t length;
    uint16_t emoji = 0;
};

Scalar ReadScalar(std::string_view text) {
    const auto first = uint8_t(text.front());
    if (first < 0x80) return {first, 1};
    const size_t length = first >= 0xC2 && first <= 0xDF ? 2 :
                          first >= 0xE0 && first <= 0xEF ? 3 :
                          first >= 0xF0 && first <= 0xF4 ? 4 : 0;
    if (!length || text.size() < length) return {U'\uFFFD', 1};
    char32_t code = first & (0x7F >> length);
    for (size_t i = 1; i < length; ++i) {
        const auto byte = uint8_t(text[i]);
        if ((byte & 0xC0) != 0x80) return {U'\uFFFD', 1};
        code = (code << 6) | (byte & 0x3F);
    }
    if ((length == 3 && code < 0x800) || (length == 4 && code < 0x10000) ||
        (code >= 0xD800 && code <= 0xDFFF) || code > 0x10FFFF)
        return {U'\uFFFD', 1};
    return {code, length};
}

Scalar ReadBitmapScalar(std::string_view text) {
    auto scalar = ReadScalar(text);
    if (scalar.length < text.size() && uint8_t(text[scalar.length]) >= 0x80 &&
        (scalar.value == U'#' || scalar.value == U'*' ||
        (scalar.value >= U'0' && scalar.value <= U'9') || scalar.value == 0xA9 || scalar.value == 0xAE ||
        (scalar.value >= 0x2000 && scalar.value <= 0x3299) ||
        (scalar.value >= 0x1F000 && scalar.value <= 0x1FFFF))) {
        // Every atlas key is itself a single extended grapheme. Match only
        // its bytes, leaving appended marks and other text for normal drawing.
        const auto emoji = MatchEmojiSequence(text);
        if (emoji.Sprite) return {scalar.value, emoji.Bytes, emoji.Sprite};
    }
    // Compose modern Hangul for glyph lookup. Length still describes the
    // original UTF-8, so wrapping and clipping keep the whole syllable.
    constexpr char32_t L = 0x1100, V = 0x1161, T = 0x11A7, S = 0xAC00;
    constexpr char32_t vowels = 21, trails = 28, syllables = 19 * vowels * trails;
    if (scalar.value >= L && scalar.value < L + 19 && scalar.length < text.size()) {
        const auto vowel = ReadScalar(text.substr(scalar.length));
        if (vowel.value >= V && vowel.value < V + vowels) {
            scalar.value = S + ((scalar.value - L) * vowels + vowel.value - V) * trails;
            scalar.length += vowel.length;
        }
    }
    if (scalar.value >= S && scalar.value < S + syllables &&
        (scalar.value - S) % trails == 0 && scalar.length < text.size()) {
        const auto trail = ReadScalar(text.substr(scalar.length));
        if (trail.value > T && trail.value < T + trails) {
            scalar.value += trail.value - T;
            scalar.length += trail.length;
        }
    }
    return scalar;
}

constexpr int NoByte = -1;

int FontByte(char32_t code) {
    if ((code >= 0x20 && code <= 0x7E) || (code >= 0xA0 && code <= 0xFF) ||
        code == U'\r' || code == U'\n' || code == U'\t')
        return int(code);
    // The printable Windows-1252 additions occupy these authored byte slots.
    constexpr char32_t cp1252[] = {
        0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
        0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178
    };
    if (code) {
        const auto slot = std::find(std::begin(cp1252), std::end(cp1252), code);
        if (slot != std::end(cp1252)) return int(slot - cp1252) + 0x80;
    }
    return NoByte;
}

bool FormatCharacter(char32_t code) {
    return code == 0x061C || (code >= 0x200B && code <= 0x200F) ||
           (code >= 0x202A && code <= 0x202E) || (code >= 0x2060 && code <= 0x2069) ||
           (code >= 0xFE00 && code <= 0xFE0F) || (code >= 0xE0100 && code <= 0xE01EF);
}

SBScript ComplexScript(char32_t code) {
    if (code < 0x0600) return SBScriptZYYY;
    if (code == 0x0640) return SBScriptARAB;
    const auto script = SBCodepointGetScript(code);
    return HasComplexFont(script) ? script : SBScriptZYYY;
}

bool NeedsShaping(std::string_view text) {
    while (!text.empty()) {
        const auto scalar = ReadScalar(text);
        if (ComplexScript(scalar.value) != SBScriptZYYY) return true;
        text.remove_prefix(scalar.length);
    }
    return false;
}

struct ScriptPart {
    size_t Offset;
    size_t Length;
    SBScript Script;
};

bool ScriptUsesTatweel(SBScript script) {
    // The supported shaping faces whose Unicode Script_Extensions include
    // U+0640. It is a joining glyph even though its Script value is Common.
    return script == SBScriptARAB || script == SBScriptSYRC || script == SBScriptADLM;
}

std::vector<ScriptPart> ScriptParts(std::string_view text) {
    std::vector<ScriptPart> parts;
    for (size_t pos = 0; pos < text.size();) {
        const auto scalar = ReadScalar(text.substr(pos));
        auto script = ComplexScript(scalar.value);
        if (scalar.value == 0x0640) {
            if (!parts.empty() && ScriptUsesTatweel(parts.back().Script)) {
                script = parts.back().Script;
            } else {
                for (size_t next = pos + scalar.length; next < text.size();) {
                    const auto following = ReadScalar(text.substr(next));
                    // Transparent marks and join controls do not furnish a script.
                    if (following.value == 0x0640 || following.value == 0x200C ||
                        following.value == 0x200D || SBCodepointGetScript(following.value) == SBScriptZINH) {
                        next += following.length;
                        continue;
                    }
                    const auto followingScript = ComplexScript(following.value);
                    if (ScriptUsesTatweel(followingScript)) script = followingScript;
                    break;
                }
            }
        }
        if (!parts.empty() && parts.back().Script != SBScriptZYYY &&
            (scalar.value == 0x200C || scalar.value == 0x200D ||
             SBCodepointGetScript(scalar.value) == SBScriptZINH)) script = parts.back().Script;
        if (parts.empty() || parts.back().Script != script)
            parts.push_back({pos, 0, script});
        parts.back().Length += scalar.length;
        pos += scalar.length;
    }
    return parts;
}

bool NeedsBidi(std::string_view text) {
    while (!text.empty()) {
        if (uint8_t(text.front()) < 0x80) {
            text.remove_prefix(1);
            continue;
        }
        const auto scalar = ReadScalar(text);
        const auto direction = SBCodepointGetBidiType(scalar.value);
        if (direction == SBBidiTypeR || direction == SBBidiTypeAL || direction == SBBidiTypeAN
            || FormatCharacter(scalar.value)) return true;
        text.remove_prefix(scalar.length);
    }
    return false;
}

void AppendScalar(std::string& text, char32_t scalar) {
    if (scalar < 0x80) {
        text += char(scalar);
        return;
    }
    const int bytes = scalar < 0x800 ? 2 : scalar < 0x10000 ? 3 : 4;
    constexpr uint8_t lead[] = {0, 0, 0xC0, 0xE0, 0xF0};
    text += char(lead[bytes] | (scalar >> ((bytes - 1) * 6)));
    for (int shift = (bytes - 2) * 6; shift >= 0; shift -= 6)
        text += char(0x80 | ((scalar >> shift) & 0x3F));
}

void AppendRTLRun(std::string& visual, std::string_view run) {
    // Reverse the RTL run by grapheme, keeping emoji joiners and modifiers
    // in their original order. Apply bidi mirroring within each cluster.
    std::vector<std::string_view> clusters;
    while (!run.empty()) {
        const auto bytes = UTF8GraphemeLength(run);
        clusters.push_back(run.substr(0, bytes));
        run.remove_prefix(bytes);
    }
    for (auto it = clusters.rbegin(); it != clusters.rend(); ++it) {
        auto cluster = *it;
        while (!cluster.empty()) {
            const auto scalar = ReadScalar(cluster);
            const auto mirror = SBCodepointGetMirror(scalar.value);
            AppendScalar(visual, mirror ? mirror : scalar.value);
            cluster.remove_prefix(scalar.length);
        }
    }
}

using BidiAlgorithm = std::unique_ptr<std::remove_pointer_t<SBAlgorithmRef>, decltype(&SBAlgorithmRelease)>;
using BidiParagraph = std::unique_ptr<std::remove_pointer_t<SBParagraphRef>, decltype(&SBParagraphRelease)>;
using BidiLine = std::unique_ptr<std::remove_pointer_t<SBLineRef>, decltype(&SBLineRelease)>;

constexpr SBLevel LtrLevel = 0;
constexpr SBLevel RtlLevel = 1;
constexpr std::string_view OverlayLineSeparator = "\xE2\x80\xA8";
constexpr std::string_view OverlayParagraphSeparator = "\xE2\x80\xA9";

BidiAlgorithm MakeBidiAlgorithm(std::string_view text) {
    SBCodepointSequence input{SBStringEncodingUTF8, const_cast<char*>(text.data()), text.size()};
    return BidiAlgorithm(SBAlgorithmCreate(&input), SBAlgorithmRelease);
}

void AppendVisualLine(std::string& visual, std::string_view text, SBParagraphRef paragraph, size_t start,
                      size_t length, std::vector<UTF8DirectionalRun>* directional = nullptr,
                      size_t logicalStart = 0) {
    if (!length) return;
    const BidiLine line(paragraph ? SBParagraphCreateLine(paragraph, start, length) : nullptr, SBLineRelease);
    if (!line) {
        visual += text.substr(start, length);
        if (directional) directional->push_back({start - logicalStart, length, false});
        return;
    }
    const auto* runs = SBLineGetRunsPtr(line.get());
    const auto count = SBLineGetRunCount(line.get());
    for (size_t i = 0; i < count; ++i) {
        const auto part = text.substr(runs[i].offset, runs[i].length);
        const bool rtl = (runs[i].level & 1) != 0;
        if (directional) directional->push_back({runs[i].offset - logicalStart, runs[i].length, rtl});
        if (rtl) AppendRTLRun(visual, part);
        else visual += part;
    }
}

UTF8Line ShapeableLine(std::string_view text, SBLevel baseLevel = SBLevelDefaultLTR) {
    const auto algorithm = baseLevel == RtlLevel || NeedsBidi(text) ?
        MakeBidiAlgorithm(text) : BidiAlgorithm(nullptr, SBAlgorithmRelease);
    UTF8Line line;
    line.Logical.assign(text);
    for (size_t start = 0; start < text.size();) {
        const BidiParagraph paragraph(algorithm ?
            SBAlgorithmCreateParagraph(algorithm.get(), start, text.size() - start, baseLevel) :
            nullptr, SBParagraphRelease);
        const size_t length = paragraph ? SBParagraphGetLength(paragraph.get()) : 0;
        if (!start) line.RightToLeft = paragraph && (SBParagraphGetBaseLevel(paragraph.get()) & 1);
        if (!length) {
            AppendVisualLine(line.Visual, text, nullptr, start, text.size() - start, &line.DirectionalRuns);
            break;
        }
        AppendVisualLine(line.Visual, text, paragraph.get(), start, length, &line.DirectionalRuns);
        start += length;
    }
    return line;
}

std::string ReorderUTF8(std::string_view text) {
    const auto algorithm = MakeBidiAlgorithm(text);
    if (!algorithm) return std::string(text);
    std::string visual;
    visual.reserve(text.size());
    for (size_t start = 0; start < text.size();) {
        const BidiParagraph paragraph(SBAlgorithmCreateParagraph(algorithm.get(), start, text.size() - start, SBLevelDefaultLTR),
                                      SBParagraphRelease);
        const auto length = paragraph ? SBParagraphGetLength(paragraph.get()) : 0;
        if (!length) return std::string(text);
        AppendVisualLine(visual, text, paragraph.get(), start, length);
        start += length;
    }
    return visual;
}

std::string_view VisualLine(std::string_view text, std::string& temporary) {
    if (!NeedsBidi(text)) return text;
    if (text.size() > 4096) {
        temporary = ReorderUTF8(text);
        return temporary;
    }
    struct CachedLine { std::string logical, visual; };
    // UI cards redraw the same text frequently. Keep the few current lines
    // only; large strings never become retained per-frame allocations.
    static std::array<CachedLine, 4> cache;
    static size_t next = 0;
    for (const auto& line : cache) if (line.logical == text) return line.visual;
    auto& entry = cache[next++ % cache.size()];
    entry.visual = ReorderUTF8(text);
    entry.logical.assign(text);
    return entry.visual;
}

struct JapaneseBitmap {
    int offset = -1;
    int width = 0;
};

JapaneseBitmap JapaneseGlyph(char32_t code, std::string_view utf8) {
    // Names and body text redraw every frame. iconv runs only when an
    // uncached character is first presented.
    struct Entry { char32_t code = 0; JapaneseBitmap bitmap; };
    static std::array<Entry, 256> cache{};
    auto& cached = cache[size_t((uint32_t(code) * 2654435761u) >> 24)];
    if (cached.code == code) return cached.bitmap;
    cached = {code, {}};
    std::string bytes;
    try { bytes = odh_host::utf8_to_legacy_text(utf8, 15); }
    catch (const std::invalid_argument&) { return cached.bitmap; }
    catch (const std::runtime_error&) { return cached.bitmap; }
    if (bytes.size() == 1) {
        const int byte = uint8_t(bytes[0]);
        if (byte >= 0xA1 && byte <= 0xDF) cached.bitmap = {byte * 12, 6};
    } else if (bytes.size() == 2) {
        const int lead = uint8_t(bytes[0]), trail = uint8_t(bytes[1]);
        const int row = lead >= 0x81 && lead <= 0x9F ? lead - 0x81 :
                        lead >= 0xE0 && lead <= 0xEF ? lead - 0xE0 + 31 : -1;
        if (row >= 0 && trail >= 0x40 && trail <= 0xFC && trail != 0x7F)
            cached.bitmap = {3072 + (row * 188 + trail - 0x40 - int(trail >= 0x80)) * 24, 12};
    }
    return cached.bitmap;
}

const std::vector<uint8_t>& JapaneseFont() {
    // The game's optional Japanese font has half-width glyphs followed by
    // the CP932 double-byte grid. Row bits are MSB first.
    static std::vector<uint8_t> bitmap;
    static bool read = false;
    if (!read && ResGraphics::Get().IsOpen()) {
        read = true;
        bitmap = ResGraphics::Get().Raw("Fonts/FONT12J.FON");
    }
    return bitmap;
}

struct FallbackPage {
    uint16_t id;
    uint32_t offset;
    uint16_t size;
};

#include "third_party/odh_fallback_font/atlas.inc"

struct FallbackGlyph {
    size_t page = 0;
    size_t slot = 0;
    int type = 0;
};

FallbackGlyph FindFallback(char32_t code) {
    const auto id = code / 128;
    const auto slot = size_t(code % 128);
    auto page = std::lower_bound(std::begin(fallbackPages), std::end(fallbackPages), id,
        [](const FallbackPage& candidate, char32_t key) { return candidate.id < key; });
    if (page == std::end(fallbackPages) || page->id != id) return {};
    const auto index = size_t(page - fallbackPages);
    const auto bits = uint8_t(fallbackWidths[index * 64 + slot / 2]);
    return {index, slot, (bits >> (4 * (slot % 2))) & 15};
}

const uint8_t* FallbackMask(char32_t code, FallbackGlyph glyph) {
    // Only drawing loads masks. The atlas is in read-only application data
    // and both caches are fixed-size on the UI thread. Separate glyph/page
    // caches keep a line of names from constantly inflating distant pages.
    struct CachedGlyph { char32_t code = 0; std::array<uint8_t, 32> mask; };
    static std::array<CachedGlyph, 512> glyphs{};
    static std::array<uint8_t, 4096> page{};
    static size_t activePage = std::size(fallbackPages);
    auto& cached = glyphs[size_t((uint32_t(code) * 2654435761u) >> 23)];
    if (cached.code == code) return cached.mask.data();
    if (activePage != glyph.page) {
        const auto& packed = fallbackPages[glyph.page];
        uLongf bytes = page.size();
        const auto* data = reinterpret_cast<const Bytef*>(fallbackMasks + packed.offset);
        if (uncompress(page.data(), &bytes, data, packed.size) != Z_OK || bytes != page.size()) {
            activePage = std::size(fallbackPages);
            return nullptr;
        }
        activePage = glyph.page;
    }
    std::copy_n(page.data() + glyph.slot * cached.mask.size(), cached.mask.size(), cached.mask.data());
    cached.code = code;
    return cached.mask.data();
}

int LegacyHeight(TS1Size size) { return TextH(size); }
int LegacyHeight(FontId font) { return LineHeight(font); }
int LegacyWidth(TS1Size size, const std::string& text) { return TextW(size, text); }
int LegacyWidth(FontId font, const std::string& text) { return TextWidth(font, text); }
void DrawLegacy(Canvas& canvas, TS1Size size, int x, int y, const std::string& text, uint32_t color) {
    Text(canvas, size, x, y, text, color);
}
void DrawLegacy(Canvas& canvas, FontId font, int x, int y, const std::string& text, uint32_t color) {
    DrawText(canvas, font, x, y, text, color);
}

int DrawMask(Canvas* canvas, int x, int y, int lineHeight, const uint8_t* rows,
             int sourceWidth, int sourceHeight, int stride, uint32_t color, int limit = 0) {
    const int height = std::max(1, lineHeight);
    const int naturalWidth = std::max(1, sourceWidth * height / sourceHeight);
    const int width = limit ? std::min(limit, naturalWidth) : naturalWidth;
    if (canvas && rows) {
        for (int py = 0; py < height; ++py) {
            const auto* row = rows + (py * sourceHeight / height) * stride;
            for (int px = 0; px < width; ++px) {
                const int bit = px * sourceWidth / width;
                if (row[bit / 8] & (0x80 >> (bit % 8))) canvas->Blend(x + px, y + py, color);
            }
        }
    }
    return width + 1;
}

template <typename Face>
int Glyph(Canvas* canvas, Face face, int x, int y, int previousWidth, Scalar scalar,
          std::string_view bytes, uint32_t color, UTF8GlyphCounts* counts = nullptr, bool shadow = false) {
    if (scalar.emoji) {
        if (counts) ++counts->visible;
        const int size = LegacyHeight(face);
        if (canvas && !shadow) PaintEmojiSprite(*canvas, scalar.emoji, x, y, size);
        return size + 1;
    }
    if (FormatCharacter(scalar.value)) return 0;
    if (counts && scalar.value >= 0x20) ++counts->visible;
    const int digit = FontByte(scalar.value);
    if (digit != NoByte) {
        const std::string text(1, char(digit == '\t' ? ' ' : digit));
        if (canvas) DrawLegacy(*canvas, face, x, y, text, color);
        return LegacyWidth(face, text);
    }
    const auto& bitmap = JapaneseFont();
    if (bitmap.size() == 215192) {
        const auto glyph = JapaneseGlyph(scalar.value, bytes);
        const int stride = glyph.width == 12 ? 2 : 1;
        if (glyph.offset >= 0 && size_t(glyph.offset) + 12 * stride <= bitmap.size() - 56) {
            const auto* rows = bitmap.data() + glyph.offset;
            if (std::any_of(rows, rows + 12 * stride, [](uint8_t b) { return b != 0; })) {
                const int height = std::min(12, LegacyHeight(face));
                return DrawMask(canvas, x, y + (LegacyHeight(face) - height) / 2, height,
                                rows, glyph.width, 12, stride, color);
            }
        }
    }
    const auto fallback = FindFallback(scalar.value);
    if (fallback.type) {
        if (counts && scalar.value == U'\uFFFD') ++counts->missing;
        const int height = LegacyHeight(face);
        const uint8_t* rows = canvas ? FallbackMask(scalar.value, fallback) : nullptr;
        if (fallback.type >= 3) {
            const int sourceWidth = (fallback.type - 2) * 8;
            const int scaledWidth = std::max(1, sourceWidth * height / 16);
            const int previous = previousWidth ? previousWidth : scaledWidth;
            DrawMask(canvas, x - previous + (previous - 1 - scaledWidth) / 2, y, height,
                     rows, sourceWidth, 16, 2, color);
            return 0;
        }
        return DrawMask(canvas, x, y, height, rows, fallback.type * 8, 16, 2, color);
    }
    if (counts && scalar.value >= 0x20) ++counts->missing;
    if (canvas) DrawLegacy(*canvas, face, x, y, "?", color);
    return LegacyWidth(face, "?");
}

template <typename Face>
int BitmapWidth(Face face, std::string_view text) {
    int width = 0;
    while (!text.empty()) {
        const auto scalar = ReadBitmapScalar(text);
        width += Glyph(nullptr, face, 0, 0, 0, scalar, text.substr(0, scalar.length), 0);
        text.remove_prefix(scalar.length);
    }
    return width;
}

UTF8GlyphCounts BitmapCounts(std::string_view text) {
    UTF8GlyphCounts counts;
    while (!text.empty()) {
        const auto scalar = ReadBitmapScalar(text);
        Glyph(nullptr, TS1Size::S12, 0, 0, 0, scalar, text.substr(0, scalar.length), 0, &counts);
        text.remove_prefix(scalar.length);
    }
    return counts;
}

template <typename Face>
std::shared_ptr<const ComplexRun> Shape(Face face, std::string_view context, size_t offset,
                                       size_t length, SBScript script, bool rtl) {
    if (script == SBScriptZYYY) return {};
    return ShapeComplexRun(context, offset, length, script, rtl, LegacyHeight(face));
}

template <typename Face>
int LineWidth(Face face, const UTF8Line& line) {
    if (line.DirectionalRuns.empty()) return BitmapWidth(face, line.Visual);
    int width = 0;
    for (const auto& run : line.DirectionalRuns) {
        const auto logical = std::string_view(line.Logical).substr(run.Offset, run.Length);
        for (const auto& part : ScriptParts(logical)) {
            const auto text = logical.substr(part.Offset, part.Length);
            if (auto shaped = Shape(face, line.Logical, run.Offset + part.Offset, part.Length, part.Script, run.RightToLeft))
                width += int(std::lround(shaped->Advance));
            else
                width += BitmapWidth(face, text);
        }
    }
    return width;
}

template <typename Face>
int Width(Face face, std::string_view text) {
    return NeedsShaping(text) ? LineWidth(face, ShapeableLine(text)) : BitmapWidth(face, text);
}

struct ClusterAdvance {
    size_t Offset;
    size_t Length;
    int Width;
};

template <typename Face>
std::vector<ClusterAdvance> ClusterAdvances(Face face, std::string_view text) {
    std::vector<ClusterAdvance> result;
    for (const auto& part : ScriptParts(text)) {
        const auto input = text.substr(part.Offset, part.Length);
        const bool rtl = part.Script != SBScriptZYYY && TextRightToLeftUTF8(input);
        if (auto shaped = Shape(face, text, part.Offset, part.Length, part.Script, rtl); shaped && !shaped->Glyphs.empty()) {
            // HarfBuzz cluster numbers are monotone in the run direction.
            // Accumulate in logical order so wrapping cannot split a joined
            // consonant, mark sequence or ligature.
            const auto& glyphs = shaped->Glyphs;
            size_t start = 0, previous = (rtl ? glyphs.back() : glyphs.front()).Cluster;
            float advance = 0, consumed = 0;
            for (size_t i = 0; i < glyphs.size(); ++i) {
                const auto& glyph = glyphs[rtl ? glyphs.size() - 1 - i : i];
                if (glyph.Cluster != previous) {
                    result.push_back({part.Offset + start, glyph.Cluster - start,
                                      int(std::lround(consumed + advance) - std::lround(consumed))});
                    consumed += advance;
                    advance = 0;
                    start = previous = glyph.Cluster;
                }
                advance += glyph.Advance;
            }
            result.push_back({part.Offset + start, part.Length - start,
                              int(std::lround(consumed + advance) - std::lround(consumed))});
        } else {
            for (size_t pos = 0; pos < input.size();) {
                const auto scalar = ReadBitmapScalar(input.substr(pos));
                const int width = Glyph(nullptr, face, 0, 0, 0, scalar, input.substr(pos, scalar.length), 0);
                result.push_back({part.Offset + pos, scalar.length, width});
                pos += scalar.length;
            }
        }
    }
    // OpenType clusters protect ligatures inside a font run. Also keep
    // extended graphemes that cross script/face boundaries indivisible.
    size_t kept = 0, boundary = 0;
    for (const auto unit : result) {
        while (boundary < unit.Offset)
            boundary += UTF8GraphemeLength(text.substr(boundary));
        if (kept && boundary != unit.Offset) {
            result[kept - 1].Length += unit.Length;
            result[kept - 1].Width += unit.Width;
        } else {
            result[kept++] = unit;
        }
    }
    result.resize(kept);
    return result;
}

const ClusterAdvance* ClusterAt(const std::vector<ClusterAdvance>& clusters, size_t pos) {
    const auto found = std::lower_bound(clusters.begin(), clusters.end(), pos,
        [](const ClusterAdvance& cluster, size_t offset) { return cluster.Offset < offset; });
    return found != clusters.end() && found->Offset == pos ? &*found : nullptr;
}

template <typename Face>
int PaintVisual(Canvas& canvas, Face face, int x, int y, std::string_view text, uint32_t color, bool shadow = false) {
    int previousWidth = 0;
    bool thaiBase = false, thaiTone = false;
    while (!text.empty()) {
        const auto scalar = ReadBitmapScalar(text);
        int advance = 0;
        if (thaiBase && scalar.value == 0x0E33) {
            // Sara Am adds a following vowel and a dot above the preceding
            // consonant. With a tone, the dot belongs below it.
            const int dotY = y + (thaiTone ? (LegacyHeight(face) + 7) / 8 : 0);
            // The font input takes UTF-8 bytes in both C++17 and C++20.
            Glyph(&canvas, face, x, dotY, previousWidth, {0x0E4D, 3}, "\xE0\xB9\x8D", color);
            advance = Glyph(&canvas, face, x, y, previousWidth, {0x0E32, 3}, "\xE0\xB8\xB2", color);
        } else {
            advance = Glyph(&canvas, face, x, y, previousWidth, scalar, text.substr(0, scalar.length), color, nullptr, shadow);
        }
        x += advance;
        if (advance) {
            previousWidth = advance;
            thaiBase = scalar.value >= 0x0E01 && scalar.value <= 0x0E2E;
            thaiTone = false;
        } else if (thaiBase && scalar.value >= 0x0E48 && scalar.value <= 0x0E4B) {
            thaiTone = true;
        }
        text.remove_prefix(scalar.length);
    }
    return x;
}

template <typename Face>
void PaintMissingGlyphs(Canvas& canvas, Face face, const ComplexRun& shaped,
                        int x, int y, uint32_t color) {
    for (const auto& glyph : shaped.Glyphs) {
        if (glyph.Id) continue;
        const auto fallback = FindFallback(glyph.Fallback);
        const int left = x + int(std::lround(glyph.X));
        if (!fallback.type) {
            DrawLegacy(canvas, face, left, y, "?", color);
            continue;
        }
        const int height = LegacyHeight(face);
        const int sourceWidth = (fallback.type >= 3 ? fallback.type - 2 : fallback.type) * 8;
        DrawMask(&canvas, left, y, height, FallbackMask(glyph.Fallback, fallback), sourceWidth, 16, 2,
                 color, std::max(1, int(std::lround(glyph.Advance))));
    }
}

void PaintFallbackMarks(Canvas& canvas, const std::vector<ComplexFallbackMark>& marks,
                        int x, int y, int height, uint32_t color) {
    for (const auto& mark : marks) {
        const auto fallback = FindFallback(mark.Codepoint);
        if (!fallback.type) continue;
        const int sourceWidth = (fallback.type >= 3 ? fallback.type - 2 : fallback.type) * 8;
        const int width = std::max(1, sourceWidth * height / 16);
        const int left = x + int(std::lround(mark.Left + mark.Width / 2)) - width / 2;
        DrawMask(&canvas, left, y, height, FallbackMask(mark.Codepoint, fallback), sourceWidth, 16, 2, color);
    }
}

template <typename Face>
int PaintLine(Canvas& canvas, Face face, int x, int y, const UTF8Line& line, uint32_t color, bool shadow = false) {
    if (line.DirectionalRuns.empty()) return PaintVisual(canvas, face, x, y, line.Visual, color, shadow);
    for (const auto& run : line.DirectionalRuns) {
        const auto logical = std::string_view(line.Logical).substr(run.Offset, run.Length);
        auto parts = ScriptParts(logical);
        if (run.RightToLeft) std::reverse(parts.begin(), parts.end());
        for (const auto& part : parts) {
            const auto text = logical.substr(part.Offset, part.Length);
            if (auto shaped = Shape(face, line.Logical, run.Offset + part.Offset, part.Length, part.Script, run.RightToLeft)) {
                PaintComplexRun(canvas, *shaped, part.Script, x, y, color);
                if (shaped->HasMissingGlyphs) PaintMissingGlyphs(canvas, face, *shaped, x, y, color);
                PaintFallbackMarks(canvas, shaped->FallbackMarks, x, y, LegacyHeight(face), color);
                x += int(std::lround(shaped->Advance));
            } else if (run.RightToLeft) {
                std::string mirrored;
                AppendRTLRun(mirrored, text);
                x = PaintVisual(canvas, face, x, y, mirrored, color, shadow);
            } else {
                x = PaintVisual(canvas, face, x, y, text, color, shadow);
            }
        }
    }
    return x;
}

template <typename Face>
int Draw(Canvas& canvas, Face face, int x, int y, std::string_view logical, uint32_t color, uint32_t shadow) {
    if (NeedsShaping(logical)) {
        const auto line = ShapeableLine(logical);
        if (shadow >> 24) PaintLine(canvas, face, x + 1, y + 1, line, shadow, true);
        return PaintLine(canvas, face, x, y, line, color);
    }
    std::string temporary;
    const auto visual = VisualLine(logical, temporary);
    if (shadow >> 24) PaintVisual(canvas, face, x + 1, y + 1, visual, shadow, true);
    return PaintVisual(canvas, face, x, y, visual, color);
}

template <typename Face>
void Center(Canvas& canvas, Face face, const Rect& rect, std::string_view text, uint32_t color, uint32_t shadow) {
    Draw(canvas, face, rect.X + std::max(0, (rect.W - Width(face, text)) / 2),
         rect.Y + (rect.H - LegacyHeight(face)) / 2, text, color, shadow);
}

template <typename Face>
std::string Clip(Face face, std::string_view text, int maxWidth) {
    if (Width(face, text) <= maxWidth) return std::string(text);
    constexpr std::string_view dots = "...";
    const int available = maxWidth - Width(face, dots);
    if (available < 0) return {};
    if (NeedsShaping(text)) {
        size_t end = 0;
        for (const auto& cluster : ClusterAdvances(face, text)) {
            const size_t next = cluster.Offset + cluster.Length;
            if (Width(face, text.substr(0, next)) > available) break;
            end = next;
        }
        return std::string(text.substr(0, end)) + std::string(dots);
    }
    size_t position = 0;
    int width = 0;
    while (position < text.size()) {
        const auto bytes = UTF8GraphemeLength(text.substr(position));
        width += BitmapWidth(face, text.substr(position, bytes));
        if (width > available) break;
        position += bytes;
    }
    return std::string(text.substr(0, position)) + std::string(dots);
}

// Pango's base-direction scan includes explicit embeddings and overrides
// as strong characters. An isolate opener or terminator is itself neutral,
// so the scan can also find strong characters inside isolated text.
std::optional<bool> OverlayParagraphDirection(std::string_view text) {
    while (!text.empty()) {
        const auto scalar = ReadScalar(text);
        text.remove_prefix(scalar.length);
        switch (SBCodepointGetBidiType(scalar.value)) {
        case SBBidiTypeR:
        case SBBidiTypeAL:
        case SBBidiTypeRLE:
        case SBBidiTypeRLO:
            return true;
        case SBBidiTypeL:
        case SBBidiTypeLRE:
        case SBBidiTypeLRO:
            return false;
        default:
            break;
        }
    }
    return std::nullopt;
}

template <typename Face>
void WrapParagraph(std::vector<UTF8Line>& result, Face face, std::string_view text, int maxWidth,
                   std::optional<bool> overlayRtl = std::nullopt) {
    const bool fallbackRtl = overlayRtl.value_or(false);
    const SBLevel baseLevel = overlayRtl ? (fallbackRtl ? RtlLevel : LtrLevel) : SBLevelDefaultLTR;
    const auto algorithm = fallbackRtl || NeedsBidi(text) ? MakeBidiAlgorithm(text) : BidiAlgorithm(nullptr, SBAlgorithmRelease);
    const BidiParagraph paragraph(algorithm ? SBAlgorithmCreateParagraph(algorithm.get(), 0, text.size(),
                                                  baseLevel)
                                             : nullptr, SBParagraphRelease);
    const bool rtl = paragraph ? (SBParagraphGetBaseLevel(paragraph.get()) & 1) != 0 : fallbackRtl;
    const auto thaiBreaks = ThaiLineBreaks(text);
    const bool shaping = NeedsShaping(text);
    const auto clusters = shaping ? ClusterAdvances(face, text) : std::vector<ClusterAdvance>{};
    // U+2028 breaks the line without starting a new bidi paragraph.
    auto separator = overlayRtl ? text.find(OverlayLineSeparator) : std::string_view::npos;
    for (size_t start = 0; start < text.size();) {
        const size_t limit = std::min(separator, text.size());
        size_t position = start, lastBreak = std::string_view::npos;
        int width = 0;
        bool thaiBase = false;
        while (position < limit) {
            const auto scalar = ReadBitmapScalar(text.substr(position));
            const auto* cluster = shaping ? ClusterAt(clusters, position) : nullptr;
            const auto bytes = cluster ? cluster->Length : UTF8GraphemeLength(text.substr(position));
            const bool whiteSpace = bytes == 1 && (scalar.value == U' ' || scalar.value == U'\t');
            if (position > start && (whiteSpace ||
                std::binary_search(thaiBreaks.begin(), thaiBreaks.end(), position))) lastBreak = position;
            const int advance = cluster ? cluster->Width : BitmapWidth(face, text.substr(position, bytes));
            if (advance && width + advance > maxWidth && position > start && !(thaiBase && scalar.value == 0x0E33)) break;
            width += advance;
            if (advance) thaiBase = scalar.value >= 0x0E01 && scalar.value <= 0x0E2E;
            position += bytes;
        }
        if (position < limit && lastBreak != std::string_view::npos) position = lastBreak;
        if (shaping) {
            // Ending an Arabic line can change its final joining form and
            // advance. Check the measured line again with that context.
            auto cut = std::lower_bound(clusters.begin(), clusters.end(), position,
                [](const ClusterAdvance& cluster, size_t offset) { return cluster.Offset < offset; });
            while (Width(face, text.substr(start, position - start)) > maxWidth && cut != clusters.begin()) {
                const size_t preceding = std::prev(cut)->Offset;
                if (preceding <= start) break;
                position = preceding;
                --cut;
            }
        }
        auto& line = result.emplace_back();
        line.RightToLeft = rtl;
        if (shaping) line.Logical.assign(text.substr(start, position - start));
        AppendVisualLine(line.Visual, text, paragraph.get(), start, position - start,
                         shaping ? &line.DirectionalRuns : nullptr, start);
        start = position;
        if (start == separator) {
            start += OverlayLineSeparator.size();
            separator = text.find(OverlayLineSeparator, start);
            continue;
        }
        while (start < text.size() && (text[start] == ' ' || text[start] == '\t') &&
               UTF8GraphemeLength(text.substr(start)) == 1) ++start;
    }
    if (text.empty()) result.emplace_back().RightToLeft = rtl;
}

template <typename Face>
std::vector<UTF8Line> WrapLines(Face face, std::string_view text, int maxWidth) {
    std::vector<UTF8Line> result;
    while (!text.empty()) {
        const auto end = text.find_first_of("\r\n");
        const auto paragraph = text.substr(0, end);
        WrapParagraph(result, face, paragraph, maxWidth);
        if (end == std::string_view::npos) break;
        const bool crlf = end + 1 < text.size() && text[end] == '\r' && text[end + 1] == '\n';
        text.remove_prefix(end + (crlf ? 2 : 1));
    }
    return result;
}

template <typename Face>
int DrawLine(Canvas& canvas, Face face, int x, int y, const UTF8Line& line, uint32_t color, uint32_t shadow) {
    if (shadow >> 24) PaintLine(canvas, face, x + 1, y + 1, line, shadow, true);
    return PaintLine(canvas, face, x, y, line, color);
}

}

std::optional<std::string> CompactFontBytes(std::string_view text) {
    std::string bytes;
    bytes.reserve(text.size());
    while (!text.empty()) {
        const auto scalar = ReadScalar(text);
        const int byte = FontByte(scalar.value);
        if (byte == NoByte) return std::nullopt;
        bytes += char(byte);
        text.remove_prefix(scalar.length);
    }
    return bytes;
}

UTF8GlyphCounts CountUTF8Glyphs(std::string_view text) {
    if (!NeedsShaping(text)) return BitmapCounts(text);
    UTF8GlyphCounts counts;
    for (const auto& part : ScriptParts(text)) {
        const auto segment = text.substr(part.Offset, part.Length);
        const bool rtl = part.Script != SBScriptZYYY && TextRightToLeftUTF8(segment);
        if (auto shaped = Shape(TS1Size::S12, text, part.Offset, part.Length, part.Script, rtl)) {
            counts.visible += shaped->Glyphs.size() + shaped->FallbackMarks.size();
            if (shaped->HasMissingGlyphs) {
                for (const auto& glyph : shaped->Glyphs)
                    if (!glyph.Id && !FindFallback(glyph.Fallback).type) ++counts.missing;
            }
            for (const auto& mark : shaped->FallbackMarks)
                if (!FindFallback(mark.Codepoint).type) ++counts.missing;
        } else {
            const auto bitmap = BitmapCounts(segment);
            counts.visible += bitmap.visible;
            counts.missing += bitmap.missing;
        }
    }
    return counts;
}

std::string PortableVisualOrderUTF8(std::string_view text) {
    return NeedsBidi(text) ? ReorderUTF8(text) : std::string(text);
}

bool TextRightToLeftUTF8(std::string_view text) {
    if (!NeedsBidi(text)) return false;
    const auto algorithm = MakeBidiAlgorithm(text);
    const BidiParagraph paragraph(algorithm ?
        SBAlgorithmCreateParagraph(algorithm.get(), 0, text.size(), SBLevelDefaultLTR) :
        nullptr, SBParagraphRelease);
    return paragraph && (SBParagraphGetBaseLevel(paragraph.get()) & 1);
}

int TextWidthUTF8(TS1Size size, std::string_view text) { return Width(size, text); }
int TextWidthUTF8(TS1Size size, const UTF8Line& line) { return LineWidth(size, line); }
int TextWidthUTF8(FontId font, std::string_view text) { return Width(font, text); }
std::string FitUTF8(TS1Size size, std::string_view text, int maxWidth) { return Clip(size, text, maxWidth); }
std::string FitUTF8(FontId font, std::string_view text, int maxWidth) { return Clip(font, text, maxWidth); }
std::vector<UTF8Line> WrapUTF8(TS1Size size, std::string_view text, int maxWidth) { return WrapLines(size, text, maxWidth); }
std::vector<UTF8Line> WrapUTF8(FontId font, std::string_view text, int maxWidth) { return WrapLines(font, text, maxWidth); }
std::vector<UTF8Line> WrapOverlayUTF8(TS1Size size, std::string_view text, int maxWidth) {
    std::vector<UTF8Line> result;
    // A neutral paragraph inherits its predecessor, or the first strong
    // direction in the layout if there is no predecessor yet.
    bool rtl = OverlayParagraphDirection(text).value_or(false);
    size_t start = 0;
    for (size_t end = 0; end <= text.size();) {
        size_t separatorBytes = 0;
        if (end < text.size()) {
            const char c = text[end];
            if (c == '\n') separatorBytes = 1;
            else if (c == '\r') separatorBytes = text.substr(end, 2) == "\r\n" ? 2 : 1;
            else if (c == OverlayParagraphSeparator.front() &&
                     text.substr(end, OverlayParagraphSeparator.size()) == OverlayParagraphSeparator)
                separatorBytes = OverlayParagraphSeparator.size();
            if (!separatorBytes) {
                ++end;
                continue;
            }
        }
        const auto paragraph = text.substr(start, end - start);
        rtl = OverlayParagraphDirection(paragraph).value_or(rtl);
        WrapParagraph(result, size, paragraph, maxWidth, rtl);
        if (!separatorBytes) break;
        end += separatorBytes;
        start = end;
    }
    return result;
}

UTF8Line FitOverlayUTF8(TS1Size size, std::string_view text, int maxWidth) {
    std::string singleLine;
    singleLine.reserve(text.size());
    while (!text.empty()) {
        const auto scalar = ReadScalar(text);
        if (scalar.value == '\r' || scalar.value == '\n' || scalar.value == 0x2028 || scalar.value == 0x2029)
            singleLine += ' ';
        else
            singleLine += text.substr(0, scalar.length);
        text.remove_prefix(scalar.length);
    }
    const bool rtl = OverlayParagraphDirection(singleLine).value_or(false);
    return ShapeableLine(Clip(size, singleLine, maxWidth), rtl ? RtlLevel : LtrLevel);
}
int TextUTF8(Canvas& canvas, TS1Size size, int x, int y, const UTF8Line& line, uint32_t color, uint32_t shadow) {
    return DrawLine(canvas, size, x, y, line, color, shadow);
}
int TextUTF8(Canvas& canvas, FontId font, int x, int y, const UTF8Line& line, uint32_t color, uint32_t shadow) {
    return DrawLine(canvas, font, x, y, line, color, shadow);
}
void TextCenteredUTF8(Canvas& canvas, TS1Size size, const Rect& rect, const UTF8Line& line, uint32_t color, uint32_t shadow) {
    const int x = rect.X + std::max(0, (rect.W - LineWidth(size, line)) / 2);
    const int y = rect.Y + (rect.H - LegacyHeight(size)) / 2;
    DrawLine(canvas, size, x, y, line, color, shadow);
}
int TextUTF8(Canvas& canvas, TS1Size size, int x, int y, std::string_view text, uint32_t color, uint32_t shadow) {
    return Draw(canvas, size, x, y, text, color, shadow);
}
int TextUTF8(Canvas& canvas, FontId font, int x, int y, std::string_view text, uint32_t color, uint32_t shadow) {
    return Draw(canvas, font, x, y, text, color, shadow);
}
void TextCenteredUTF8(Canvas& canvas, TS1Size size, const Rect& rect, std::string_view text,
                      uint32_t color, uint32_t shadow) {
    Center(canvas, size, rect, text, color, shadow);
}
void TextCenteredUTF8(Canvas& canvas, FontId font, const Rect& rect, std::string_view text,
                      uint32_t color, uint32_t shadow) {
    Center(canvas, font, rect, text, color, shadow);
}

}
