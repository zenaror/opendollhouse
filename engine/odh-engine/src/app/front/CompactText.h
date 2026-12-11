/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "app/front/TS1Font.h"
#include "app/Font.h"
#include <optional>
#include <string_view>

namespace simapp::front {

struct UTF8GlyphCounts { size_t visible = 0, missing = 0; };

// The original FFN and built-in bitmap faces use Windows-1252 slots.
// Only return bytes when the whole string can use those faces.
std::optional<std::string> CompactFontBytes(std::string_view text);
UTF8GlyphCounts CountUTF8Glyphs(std::string_view text);
// Visual order of one painted line, retaining combining marks with the base.
// Input and persistent strings remain in logical order.
std::string PortableVisualOrderUTF8(std::string_view text);
bool TextRightToLeftUTF8(std::string_view text);
int TextWidthUTF8(TS1Size size, std::string_view text);
int TextWidthUTF8(FontId font, std::string_view text);
std::string FitUTF8(TS1Size size, std::string_view text, int maxWidth);
std::string FitUTF8(FontId font, std::string_view text, int maxWidth);
// Wrapped lines are already in visual order. The source text stays logical
// so editing and serialization never depend on the presentation.
struct UTF8DirectionalRun {
    size_t Offset, Length;
    bool RightToLeft;
};
struct UTF8Line {
    std::string Visual;
    bool RightToLeft = false;
    // Contextual shaping needs the logical order within each directional run.
    // Runs, when present, are ordered from left to right on the canvas.
    std::vector<UTF8DirectionalRun> DirectionalRuns;
    std::string Logical;
};
int TextWidthUTF8(TS1Size size, const UTF8Line& line);
std::vector<UTF8Line> WrapUTF8(TS1Size size, std::string_view text, int maxWidth);
std::vector<UTF8Line> WrapUTF8(FontId font, std::string_view text, int maxWidth);
std::vector<UTF8Line> WrapOverlayUTF8(TS1Size size, std::string_view text, int maxWidth);
UTF8Line FitOverlayUTF8(TS1Size size, std::string_view text, int maxWidth);
int TextUTF8(Canvas& canvas, TS1Size size, int x, int y, const UTF8Line& line, uint32_t color, uint32_t shadow = 0);
int TextUTF8(Canvas& canvas, FontId font, int x, int y, const UTF8Line& line, uint32_t color, uint32_t shadow = 0);
void TextCenteredUTF8(Canvas& canvas, TS1Size size, const Rect& rect, const UTF8Line& line,
                      uint32_t color, uint32_t shadow = 0);
int TextUTF8(Canvas& canvas, TS1Size size, int x, int y, std::string_view text, uint32_t color, uint32_t shadow = 0);
int TextUTF8(Canvas& canvas, FontId font, int x, int y, std::string_view text,
             uint32_t color, uint32_t shadow = 0);
void TextCenteredUTF8(Canvas& canvas, TS1Size size, const Rect& rect, std::string_view text,
                      uint32_t color, uint32_t shadow = 0);
void TextCenteredUTF8(Canvas& canvas, FontId font, const Rect& rect, std::string_view text,
                      uint32_t color, uint32_t shadow = 0);

}
