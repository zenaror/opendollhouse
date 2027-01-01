// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include "files/formats/iff/chunks/SPR2.h"

namespace FSO::Files::Formats::IFF::Chunks {

// Set once before loading content. The desktop decoder has no dependency on this switch.
inline bool VitaSpriteRuns = false;

inline void DecodeSpriteRun(SPR2Frame& frame, st::Reader& io, int command, int count,
                            int x, int y, int& remaining) {
    if (y < 0 || y >= frame.Height || x < 0 || x > frame.Width || count > frame.Width - x)
        throw std::runtime_error("SPR2 run outside row");
    if (!count) return;
    const size_t start = size_t(y) * frame.Width + x;
    auto* index = frame.PalData.data() + start;
    auto* alpha = frame.AlphaData.data() + start;
    auto* depth = frame.ZBufferData.data() + start;
    const auto* palette = frame.PalColors;

    if (command == 3) {
        std::fill_n(index, count, uint8_t(frame.TransparentColorIndex));
        std::fill_n(depth, count, uint8_t(255));
        return; // Alpha starts at zero.
    }
    const int bytes = command == 6 ? count : count * (command == 1 ? 2 : 3);
    const int padded = bytes + (bytes & 1);
    const auto* data = io.raw(padded);
    remaining -= padded;
    if (command == 6) {
        std::copy_n(data, count, index);
        for (int i = 0; i < count; ++i) alpha[i] = palette[data[i]].A;
    } else if (command == 1) {
        for (int i = 0; i < count; ++i) {
            depth[i] = data[i*2];
            index[i] = data[i*2+1];
            alpha[i] = palette[data[i*2+1]].A;
        }
    } else {
        for (int i = 0; i < count; ++i) {
            depth[i] = data[i*3];
            index[i] = data[i*3+1];
            alpha[i] = uint8_t(data[i*3+2] * 8.2258064516129032258064516129032);
            if (alpha[i] == 0) {
                auto& bits = frame.ZeroAlphaRunBits;
                if (bits.empty()) bits.resize((frame.PalData.size() + 7) / 8);
                const auto pos = start + i;
                bits[pos / 8] |= uint8_t(1u << (pos % 8));
            }
        }
    }
}

} // namespace FSO::Files::Formats::IFF::Chunks
