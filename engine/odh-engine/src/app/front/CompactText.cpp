/* SPDX-License-Identifier: MPL-2.0 */
#include "app/front/CompactText.h"
#include "app/front/ResGraphics.h"
#include "linux_text_codec.hpp"
#include <algorithm>
#include <array>
#include <stdexcept>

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

struct JapaneseBitmap {
    int offset = -1;
    int width = 0;
};

JapaneseBitmap JapaneseGlyph(char32_t code, std::string_view utf8) {
    // Cache recent Unicode-to-CP932 lookups. Names and body text redraw on
    // every frame; iconv runs only when an uncached character enters view.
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
    // The game's optional Japanese UI font is read from the installed FAR.
    // Its first 256 glyphs are half-width, followed by the CP932 double-byte
    // grid. Rows are stored MSB first, with one or two bytes per row.
    static const auto bitmap = ResGraphics::Get().Raw("Fonts/FONT12J.FON");
    return bitmap;
}

int Glyph(Canvas* canvas, TS1Size size, int x, int y, Scalar scalar, std::string_view bytes, uint32_t color) {
    char latin = '?';
    if (scalar.value >= 0x20 && scalar.value <= 0xFF) {
        latin = char(scalar.value);
    } else if (scalar.value >= 0x100) {
        const auto glyph = JapaneseGlyph(scalar.value, bytes);
        const auto& bitmap = JapaneseFont();
        const int stride = glyph.width == 12 ? 2 : 1;
        if (bitmap.size() == 215192 && glyph.offset >= 0 && size_t(glyph.offset) + 12 * stride <= bitmap.size() - 56) {
            const int height = std::min(12, TextH(size));
            const int width = std::max(1, glyph.width * height / 12);
            if (canvas) {
                const int top = y + (TextH(size) - height) / 2;
                for (int py = 0; py < height; ++py) {
                    const size_t row = size_t(glyph.offset) + (py * 12 / height) * stride;
                    for (int px = 0; px < width; ++px) {
                        const int bit = px * glyph.width / width;
                        if (bitmap[row + bit / 8] & (0x80 >> (bit % 8))) canvas->Blend(x + px, top + py, color);
                    }
                }
            }
            return width + 1;
        }
    }
    const std::string text(1, latin);
    if (canvas) Text(*canvas, size, x, y, text, color);
    return TextW(size, text);
}

int Width(TS1Size size, std::string_view text) {
    int width = 0;
    while (!text.empty()) {
        const auto scalar = ReadScalar(text);
        width += Glyph(nullptr, size, 0, 0, scalar, text.substr(0, scalar.length), 0);
        text.remove_prefix(scalar.length);
    }
    return width;
}

}

int TextUTF8(Canvas& canvas, TS1Size size, int x, int y, std::string_view text, uint32_t color, uint32_t shadow) {
    if (shadow >> 24) TextUTF8(canvas, size, x + 1, y + 1, text, shadow);
    while (!text.empty()) {
        const auto scalar = ReadScalar(text);
        x += Glyph(&canvas, size, x, y, scalar, text.substr(0, scalar.length), color);
        text.remove_prefix(scalar.length);
    }
    return x;
}

void TextCenteredUTF8(Canvas& canvas, TS1Size size, const Rect& rect, std::string_view text,
                      uint32_t color, uint32_t shadow) {
    TextUTF8(canvas, size, rect.X + std::max(0, (rect.W - Width(size, text)) / 2),
             rect.Y + (rect.H - TextH(size)) / 2, text, color, shadow);
}

std::string FitUTF8(TS1Size size, std::string_view text, int maxWidth) {
    if (Width(size, text) <= maxWidth) return std::string(text);
    constexpr std::string_view dots = "...";
    const int available = maxWidth - Width(size, dots);
    if (available < 0) return {};
    size_t position = 0;
    int width = 0;
    while (position < text.size()) {
        const auto scalar = ReadScalar(text.substr(position));
        width += Glyph(nullptr, size, 0, 0, scalar, text.substr(position, scalar.length), 0);
        if (width > available) break;
        position += scalar.length;
    }
    return std::string(text.substr(0, position)) + std::string(dots);
}

std::vector<std::string> WrapUTF8(TS1Size size, std::string_view text, int maxWidth) {
    std::vector<std::string> result;
    const auto lineBreak = [](char c) { return c == '\n' || c == '\r'; };
    while (!text.empty()) {
        size_t position = 0, lastSpace = std::string_view::npos;
        int width = 0;
        while (position < text.size() && !lineBreak(text[position])) {
            const auto scalar = ReadScalar(text.substr(position));
            if (scalar.value == U' ') lastSpace = position;
            width += Glyph(nullptr, size, 0, 0, scalar, text.substr(position, scalar.length), 0);
            if (width > maxWidth && position) break;
            position += scalar.length;
        }
        const bool soft = position < text.size() && !lineBreak(text[position]);
        if (soft && lastSpace != std::string_view::npos && lastSpace > 0) position = lastSpace;
        result.emplace_back(text.substr(0, position));
        text.remove_prefix(position);
        if (!text.empty() && lineBreak(text.front())) {
            const bool crlf = text.size() > 1 && text[0] == '\r' && text[1] == '\n';
            text.remove_prefix(crlf ? 2 : 1);
        } else if (soft) {
            while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
        }
    }
    return result;
}

}
