/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <SheenBidi/SBScript.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace simapp { class Canvas; }

namespace simapp::front {

struct ComplexGlyph {
    uint32_t Id;
    char32_t Fallback = 0;
    size_t Cluster;
    float X;
    float Y;
    float Advance;
};

struct ComplexFallbackMark {
    char32_t Codepoint;
    float Left;
    float Width;
};

struct ComplexRun {
    std::vector<ComplexGlyph> Glyphs;
    std::vector<ComplexFallbackMark> FallbackMarks;
    float Advance = 0;
    int Baseline = 0;
    int RasterSize = 0;
    bool HasMissingGlyphs = false;
};

bool HasComplexFont(SBScript script);
std::shared_ptr<const ComplexRun> ShapeComplexRun(std::string_view text, SBScript script,
                                                  bool rightToLeft, int height);
std::shared_ptr<const ComplexRun> ShapeComplexRun(std::string_view context, size_t offset, size_t length,
                                                  SBScript script, bool rightToLeft, int height);
void PaintComplexRun(Canvas& canvas, const ComplexRun& run, SBScript script,
                     int x, int y, uint32_t color);

}
