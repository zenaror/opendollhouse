/* SPDX-License-Identifier: MPL-2.0 */
#include "app/front/CompactText.h"
#include "app/front/ResGraphics.h"
#include "app/front/ThaiLineBreaks.h"
#include "linux_text_codec.hpp"
#include <SheenBidi/SheenBidi.h>
#include <algorithm>
#include <array>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <zlib.h>

namespace simapp::front {
namespace {

struct Scalar {
    char32_t value;
    size_t length;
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
    // Reorder base characters right-to-left while keeping each base and its
    // attached marks together. UAX #9 resolves directional runs and mirrors
    // punctuation, and the bitmap renderer draws the marks over the base.
    size_t end = run.size();
    while (end) {
        size_t begin = end - 1;
        while (begin && (uint8_t(run[begin]) & 0xC0) == 0x80) --begin;
        const auto scalar = ReadScalar(run.substr(begin, end - begin));
        const auto kind = SBCodepointGetGeneralCategory(scalar.value);
        if ((kind == SBGeneralCategoryMN || kind == SBGeneralCategoryME) && begin) {
            const size_t tail = end;
            auto starter = begin;
            while (starter) {
                --starter;
                while (starter && (uint8_t(run[starter]) & 0xC0) == 0x80) --starter;
                const auto base = ReadScalar(run.substr(starter, begin - starter));
                if (!SBGeneralCategoryIsMark(SBCodepointGetGeneralCategory(base.value))) break;
            }
            const auto base = ReadScalar(run.substr(starter, tail - starter));
            const auto mirror = SBCodepointGetMirror(base.value);
            AppendScalar(visual, mirror ? mirror : base.value);
            visual += run.substr(starter + base.length, tail - starter - base.length);
            end = starter;
        } else {
            const auto mirror = SBCodepointGetMirror(scalar.value);
            AppendScalar(visual, mirror ? mirror : scalar.value);
            end = begin;
        }
    }
}

using BidiAlgorithm = std::unique_ptr<std::remove_pointer_t<SBAlgorithmRef>, decltype(&SBAlgorithmRelease)>;
using BidiParagraph = std::unique_ptr<std::remove_pointer_t<SBParagraphRef>, decltype(&SBParagraphRelease)>;
using BidiLine = std::unique_ptr<std::remove_pointer_t<SBLineRef>, decltype(&SBLineRelease)>;

BidiAlgorithm MakeBidiAlgorithm(std::string_view text) {
    SBCodepointSequence input{SBStringEncodingUTF8, const_cast<char*>(text.data()), text.size()};
    return BidiAlgorithm(SBAlgorithmCreate(&input), SBAlgorithmRelease);
}

void AppendVisualLine(std::string& visual, std::string_view text, SBParagraphRef paragraph, size_t start, size_t length) {
    if (!length) return;
    const BidiLine line(paragraph ? SBParagraphCreateLine(paragraph, start, length) : nullptr, SBLineRelease);
    if (!line) {
        visual += text.substr(start, length);
        return;
    }
    const auto* runs = SBLineGetRunsPtr(line.get());
    const auto count = SBLineGetRunCount(line.get());
    for (size_t i = 0; i < count; ++i) {
        const auto part = text.substr(runs[i].offset, runs[i].length);
        if (runs[i].level & 1) AppendRTLRun(visual, part);
        else visual += part;
    }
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
             int sourceWidth, int sourceHeight, int stride, uint32_t color) {
    const int height = std::max(1, lineHeight);
    const int width = std::max(1, sourceWidth * height / sourceHeight);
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
          std::string_view bytes, uint32_t color, UTF8GlyphCounts* counts = nullptr) {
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
int Width(Face face, std::string_view text) {
    int width = 0;
    while (!text.empty()) {
        const auto scalar = ReadScalar(text);
        width += Glyph(nullptr, face, 0, 0, 0, scalar, text.substr(0, scalar.length), 0);
        text.remove_prefix(scalar.length);
    }
    return width;
}

template <typename Face>
int PaintVisual(Canvas& canvas, Face face, int x, int y, std::string_view text, uint32_t color) {
    int previousWidth = 0;
    bool thaiBase = false, thaiTone = false;
    while (!text.empty()) {
        const auto scalar = ReadScalar(text);
        int advance = 0;
        if (thaiBase && scalar.value == 0x0E33) {
            // Sara Am adds a following vowel and a dot above the preceding
            // consonant. With a tone, the dot belongs below it.
            const int dotY = y + (thaiTone ? (LegacyHeight(face) + 7) / 8 : 0);
            // The font input takes UTF-8 bytes in both C++17 and C++20.
            Glyph(&canvas, face, x, dotY, previousWidth, {0x0E4D, 3}, "\xE0\xB9\x8D", color);
            advance = Glyph(&canvas, face, x, y, previousWidth, {0x0E32, 3}, "\xE0\xB8\xB2", color);
        } else {
            advance = Glyph(&canvas, face, x, y, previousWidth, scalar, text.substr(0, scalar.length), color);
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
int Draw(Canvas& canvas, Face face, int x, int y, std::string_view logical, uint32_t color, uint32_t shadow) {
    std::string temporary;
    const auto visual = VisualLine(logical, temporary);
    if (shadow >> 24) PaintVisual(canvas, face, x + 1, y + 1, visual, shadow);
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
    size_t position = 0;
    int width = 0;
    while (position < text.size()) {
        const auto scalar = ReadScalar(text.substr(position));
        width += Glyph(nullptr, face, 0, 0, 0, scalar, text.substr(position, scalar.length), 0);
        if (width > available) break;
        position += scalar.length;
    }
    return std::string(text.substr(0, position)) + std::string(dots);
}

template <typename Face>
void WrapParagraph(std::vector<UTF8Line>& result, Face face, std::string_view text, int maxWidth) {
    const auto algorithm = NeedsBidi(text) ? MakeBidiAlgorithm(text) : BidiAlgorithm(nullptr, SBAlgorithmRelease);
    const BidiParagraph paragraph(algorithm ? SBAlgorithmCreateParagraph(algorithm.get(), 0, text.size(), SBLevelDefaultLTR)
                                             : nullptr, SBParagraphRelease);
    const bool rtl = paragraph && (SBParagraphGetBaseLevel(paragraph.get()) & 1);
    const auto thaiBreaks = ThaiLineBreaks(text);
    for (size_t start = 0; start < text.size();) {
        size_t position = start, lastBreak = std::string_view::npos;
        int width = 0;
        bool thaiBase = false;
        while (position < text.size()) {
            const auto scalar = ReadScalar(text.substr(position));
            if (position > start && ((scalar.value == U' ' || scalar.value == U'\t') ||
                std::binary_search(thaiBreaks.begin(), thaiBreaks.end(), position))) lastBreak = position;
            const int advance = Glyph(nullptr, face, 0, 0, 0, scalar, text.substr(position, scalar.length), 0);
            if (advance && width + advance > maxWidth && position > start && !(thaiBase && scalar.value == 0x0E33)) break;
            width += advance;
            if (advance) thaiBase = scalar.value >= 0x0E01 && scalar.value <= 0x0E2E;
            position += scalar.length;
        }
        if (position < text.size() && lastBreak != std::string_view::npos) position = lastBreak;
        auto& line = result.emplace_back();
        line.RightToLeft = rtl;
        AppendVisualLine(line.Visual, text, paragraph.get(), start, position - start);
        start = position;
        while (start < text.size() && (text[start] == ' ' || text[start] == '\t')) ++start;
    }
    if (text.empty()) result.emplace_back();
}

template <typename Face>
std::vector<UTF8Line> WrapLines(Face face, std::string_view text, int maxWidth) {
    std::vector<UTF8Line> result;
    while (!text.empty()) {
        const auto end = text.find_first_of("\r\n");
        WrapParagraph(result, face, text.substr(0, end), maxWidth);
        if (end == std::string_view::npos) break;
        const bool crlf = end + 1 < text.size() && text[end] == '\r' && text[end + 1] == '\n';
        text.remove_prefix(end + (crlf ? 2 : 1));
    }
    return result;
}

template <typename Face>
int DrawLine(Canvas& canvas, Face face, int x, int y, const UTF8Line& line, uint32_t color, uint32_t shadow) {
    if (shadow >> 24) PaintVisual(canvas, face, x + 1, y + 1, line.Visual, shadow);
    return PaintVisual(canvas, face, x, y, line.Visual, color);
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
    UTF8GlyphCounts counts;
    while (!text.empty()) {
        const auto scalar = ReadScalar(text);
        Glyph(nullptr, TS1Size::S12, 0, 0, 0, scalar, text.substr(0, scalar.length), 0, &counts);
        text.remove_prefix(scalar.length);
    }
    return counts;
}

std::string PortableVisualOrderUTF8(std::string_view text) {
    return NeedsBidi(text) ? ReorderUTF8(text) : std::string(text);
}

int TextWidthUTF8(TS1Size size, std::string_view text) { return Width(size, text); }
int TextWidthUTF8(FontId font, std::string_view text) { return Width(font, text); }
std::string FitUTF8(TS1Size size, std::string_view text, int maxWidth) { return Clip(size, text, maxWidth); }
std::string FitUTF8(FontId font, std::string_view text, int maxWidth) { return Clip(font, text, maxWidth); }
std::vector<UTF8Line> WrapUTF8(TS1Size size, std::string_view text, int maxWidth) { return WrapLines(size, text, maxWidth); }
std::vector<UTF8Line> WrapUTF8(FontId font, std::string_view text, int maxWidth) { return WrapLines(font, text, maxWidth); }
int TextUTF8(Canvas& canvas, TS1Size size, int x, int y, const UTF8Line& line, uint32_t color, uint32_t shadow) {
    return DrawLine(canvas, size, x, y, line, color, shadow);
}
int TextUTF8(Canvas& canvas, FontId font, int x, int y, const UTF8Line& line, uint32_t color, uint32_t shadow) {
    return DrawLine(canvas, font, x, y, line, color, shadow);
}
void TextCenteredUTF8(Canvas& canvas, TS1Size size, const Rect& rect, const UTF8Line& line, uint32_t color, uint32_t shadow) {
    const int x = rect.X + std::max(0, (rect.W - Width(size, line.Visual)) / 2);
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
