// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <array>
#include <cstdint>

namespace FSO::LotView::Utils {

inline uint32_t BlendTS1Sprite(uint32_t source, uint32_t destination, uint8_t alpha) {
    // The fractional-pixel path uses five bits for each color channel and
    // averages the results for all possible values of their discarded bits.
    static const auto table = [] {
        std::array<uint8_t, 32 * 32 * 32> result{};
        constexpr int unit = 8 * 510;
        for (int a = 0; a < 32; ++a) {
            for (int s = 0; s < 32; ++s) {
                for (int d = 0; d < 32; ++d) {
                    const int mean = (16 * d + 7) * 255 + 8 * (s - d) * (16 * a + 7);
                    int blended = mean / unit;
                    // Rounding can cross a 5-bit boundary only when the
                    // unrounded average is within one 8-bit unit of it.
                    if (mean % unit >= unit - 510) {
                        int sum = 0;
                        for (int lowD = 0; lowD < 8; ++lowD) {
                            const int dst = d * 8 + lowD;
                            for (int lowS = 0; lowS < 8; ++lowS) {
                                const int src = s * 8 + lowS;
                                for (int lowA = 0; lowA < 8; ++lowA) {
                                    const int opacity = a * 8 + lowA;
                                    sum += (dst * 255 + (src - dst) * opacity + 127) / 255;
                                }
                            }
                        }
                        blended = ((sum + 256) / 512) >> 3;
                    }
                    result[(a * 32 + s) * 32 + d] = uint8_t(blended);
                }
            }
        }
        return result;
    }();
    const auto channel = [&](unsigned shift) -> unsigned {
        const unsigned s = (source >> (shift + 3)) & 31;
        const unsigned d = (destination >> (shift + 3)) & 31;
        return table[((alpha >> 3) * 32 + s) * 32 + d];
    };
    const unsigned r = channel(0), g = channel(8) << 1, b = channel(16);
    return 0xff000000u | ((b << 3 | b >> 2) << 16) |
        ((g << 2 | g >> 4) << 8) | (r << 3 | r >> 2);
}

} // namespace FSO::LotView::Utils
