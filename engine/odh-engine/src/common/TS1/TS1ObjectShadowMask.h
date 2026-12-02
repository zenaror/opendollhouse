// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace FSO { namespace Common { namespace TS1 {

// The original terrain writes one receiver depth per tile. Normalize one
// camera-diagonal tile step to 15 height units, as in the DVD depth samples.
// Larger coordinates are closer to the camera, and zero means no terrain.
inline constexpr uint16_t GroundShadowCoordinate(int cameraDiagonal, int backHeight) {
    return uint16_t(256 + cameraDiagonal * 15 + backHeight);
}

inline int GroundShadowReceiverLimit(uint16_t caster, int maskHeight, int row) {
    constexpr double rawDepthPerHeight = 346.73272 / 15.0;
    const int half = maskHeight / 2;
    // The DVD subtracts the clipped table's first entry from the caster
    // depth (4aebba). Its lawn writer adds 80 to the tile depth (4a4b49).
    const double offset = 80.0 / rawDepthPerHeight + 15.0 * row / half;
    return caster + int(std::floor(offset));
}

// Each nibble has one circular set of four neighbors. Pattern 0x10 keeps
// its authored orientation through all camera turns.
inline constexpr uint8_t RotateObjectShadowPattern(uint8_t pattern, unsigned quarterTurns) {
    if (pattern == 0x10) return pattern;
    const auto turn = quarterTurns % 4;
    const auto rotate = [turn](unsigned nibble) {
        return ((nibble >> turn) | (nibble << (4 - turn))) & 0xf;
    };
    return uint8_t(rotate(pattern & 0xf) | (rotate(pattern >> 4) << 4));
}

// One cache per zoom. Support is the installed floor sprite's binary
// silhouette in row-major order. Get returns null for unsupported patterns
// or absent support. SetSupport invalidates the returned masks.
class ObjectShadowMaskCache {
public:
    static constexpr bool IsProceduralPattern(uint8_t pattern) {
        return Connects(CornerCurves(pattern));
    }

    bool SetSupport(int width, int height, std::vector<uint8_t> supported) {
        if (width <= 0 || width > 127 || height <= 0 || height > 64 ||
                supported.size() != size_t(width) * size_t(height)) return false;
        if (width == width_ && height == height_ && supported == supported_) return true;

        for (auto& mask : masks_) mask.clear();
        width_ = width;
        height_ = height;
        supported_ = std::move(supported);
        const int evenWidth = width + (width % 2);
        constexpr double pi = double(3.14159265358979323846f);
        for (int i = 0; i <= evenWidth; ++i) {
            const float t = float(double(i) / evenWidth);
            const auto curve = [](double radians) {
                return std::pow(std::max(0.0, std::sin(radians)), 0.6);
            };
            samples_[i] = {{0.0, curve(t * pi), 0.0, curve(t * pi * 0.5),
                0.0, curve((1.0f - t) * pi * 0.5), 0.0, 1.0}};
        }
        return true;
    }

    // The game preloads these two patterns from the installed floors.iff.
    // Values are indexed attenuation, with transparent pixels decoded as 255.
    bool SetAuthoredMask(uint8_t pattern, std::vector<uint8_t> attenuation) {
        if ((pattern != 0 && pattern != 0x10) || supported_.empty() ||
                attenuation.size() != supported_.size()) return false;
        masks_[pattern] = std::move(attenuation);
        return true;
    }

    const std::vector<uint8_t>* Get(uint8_t projectedPattern) {
        if (supported_.empty()) return nullptr;
        auto& mask = masks_[projectedPattern];
        if (!mask.empty()) return &mask;

        const auto corners = CornerCurves(projectedPattern);
        if (!Connects(corners)) return nullptr;
        const int evenWidth = width_ + (width_ % 2);
        const int center = evenWidth / 2;
        mask.assign(supported_.size(), 255);
        for (int y = 0; y < height_; ++y) {
            const int vertical = 2 * y - height_;
            for (int x = 0; x < width_; ++x) {
                const size_t pixel = size_t(y) * size_t(width_) + size_t(x);
                if (!supported_[pixel]) continue;
                const int horizontal = x - center;
                const int u = std::clamp(center + vertical + horizontal, 0, evenWidth);
                const int v = std::clamp(center + vertical - horizontal, 0, evenWidth);
                mask[pixel] = Attenuation(corners, u, v, evenWidth);
            }
        }
        return &mask;
    }

private:
    static constexpr std::array<unsigned, 4> CornerCurves(unsigned pattern) {
        const auto bit = [pattern](unsigned index) { return (pattern >> index) & 1; };
        return {{bit(0) + 2 * bit(7) + 4 * bit(4), bit(1) + 2 * bit(5) + 4 * bit(4),
            bit(2) + 2 * bit(6) + 4 * bit(5), bit(3) + 2 * bit(6) + 4 * bit(7)}};
    }

    static constexpr bool Connects(const std::array<unsigned, 4>& corners) {
        for (const auto curve : corners) {
            if (curve == 2 || curve == 4 || curve == 6) return false;
        }
        const auto start = [](unsigned curve) { return curve == 5 || curve == 7; };
        const auto end = [](unsigned curve) { return curve == 3 || curve == 7; };
        return start(corners[0]) == start(corners[1]) && end(corners[1]) == start(corners[2]) &&
            end(corners[2]) == end(corners[3]) && end(corners[0]) == start(corners[3]);
    }

    uint8_t Attenuation(const std::array<unsigned, 4>& corners, int uIndex, int vIndex, int width) const {
        const float u = float(double(uIndex) / width);
        const float v = float(double(vIndex) / width);
        const auto& uSamples = samples_[uIndex];
        const auto& vSamples = samples_[vIndex];
        // Preserve the original intermediate single-precision stores.
        float sum = float(vSamples[corners[1]] * (1.0 - u));
        sum = float(sum + uSamples[corners[0]] * (1.0 - v));
        sum = float(sum + vSamples[corners[3]] * u);
        const double shade = std::clamp(1.0 - (sum + uSamples[corners[2]] * v) * 0.5, 0.0, 1.0);
        return uint8_t(shade * 255.0 + 0.5);
    }

    int width_ = 0;
    int height_ = 0;
    std::vector<uint8_t> supported_;
    std::array<std::array<double, 8>, 129> samples_{};
    std::array<std::vector<uint8_t>, 256> masks_;
};

}}}
