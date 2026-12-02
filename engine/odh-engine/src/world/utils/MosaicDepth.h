// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "core/math.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace FSO::LotView {

class MosaicDepth {
public:
    enum class Layer : uint8_t { Other, CachedWalls, CachedObjects, ResolvedObjects, CachedDownRightWalls };
    static constexpr int Unknown = -1;

    static constexpr double SqrtSix = 2.449489742783178;
    static constexpr float TerrainUnit = float(1 / (2 * SqrtSix));
    static constexpr float HeightRange = float(double(TerrainUnit) * 3 * 255 + 68);
    static constexpr float GroundWidth = float(1.4142135623730951 * 3 * 64);
    static constexpr double Range = float(0.5 * HeightRange + 0.5 * 1.7320508075688772 * GroundWidth);
    static constexpr double Scale = 65535 / Range;

    MosaicDepth(st::Rectangle area, int zoom, int rotation, int scrollY)
        : Area(area), Zoom(zoom), Rotation(rotation), ScrollY(scrollY),
          Codes(size_t(area.Width) * area.Height, Unknown), Layers(Codes.size(), Layer::Other) {}

    st::Rectangle Area;
    int Zoom, Rotation, ScrollY;
    std::vector<int> Codes;
    std::vector<Layer> Layers;
    std::vector<int16_t> AuthoredObjects;

    bool IsAuthoredObject(int16_t id) const {
        return std::binary_search(AuthoredObjects.begin(),AuthoredObjects.end(),id);
    }

    size_t Index(int x, int y) const { return size_t(y - Area.Y) * Area.Width + (x - Area.X); }
    bool Contains(int x, int y) const {
        return x >= Area.Left() && x < Area.Right() && y >= Area.Top() && y < Area.Bottom();
    }

    static int OldRound(double value) { return int(value + .5); }
    static int HeightZ(int height) {
        constexpr float slope = float(Scale);
        constexpr float zero = float((Range - 12.5) * slope);
        const float raised = float(height * 3 * double(TerrainUnit));
        const float raisedDepth = float(double(zero) - slope * .5 * raised);
        return OldRound(double(raisedDepth) - zero);
    }

    bool Base(const st::Vector3& point, int& anchorRow, int& base) const {
        if (!std::isfinite(point.X) || !std::isfinite(point.Y) || !std::isfinite(point.Z) ||
            point.X < 0 || point.X >= 192 || point.Z < 0 || point.Z >= 192 ||
            point.Y < 0 || point.Y >= 3 * 255 * TerrainUnit) return false;
        const int x = OldRound(point.X * (16.0 / 3));
        const int y = OldRound(point.Z * (16.0 / 3));
        constexpr int side = 64 * 16;
        const int diagonals[] = {x + y, side + x - y, 2 * side - x - y, side - x + y};
        const int index = (diagonals[Rotation] * (1 << (Zoom - 1))) / 2;
        // The half-row rounding for odd far diagonals is unverified.
        if (Zoom == 1 && (diagonals[Rotation] & 1)) return false;
        const int ground = int((Range - 12.5 - index * double(float(3 * SqrtSix / (16 << Zoom)))) * Scale);
        const float elevation = float(point.Y / (3 / (2 * SqrtSix)));
        const int h = int(std::floor(elevation));
        if (h + 1 > 255) return false;
        const int height = HeightZ(h) + OldRound((elevation - h) * (HeightZ(h + 1) - HeightZ(h)));
        anchorRow = ScrollY + index - OldRound(elevation * (2 << Zoom));
        base = ground + height;
        return true;
    }

    bool Plane(st::Vector3 pelvis, int firstRow, int block, std::array<int, 8>& rows) const {
        constexpr float step = float(SqrtSix / 4);
        pelvis.X += Rotation < 2 ? step : -step;
        pelvis.Y += .5f;
        pelvis.Z += (Rotation == 0 || Rotation == 3) ? step : -step;
        int row, base;
        if (!Base(pelvis, row, base)) return false;
        for (int offset = 0; offset < block; ++offset)
            rows[offset] = base + OldRound((firstRow + offset - row) * SqrtSix * Scale / (16 << Zoom));
        return true;
    }

    int SpriteBase(const st::Vector3& origin) const {
        int row, base;
        return Base(origin + st::Vector3(1.5f, 0, 1.5f), row, base) ? base : Unknown;
    }

    static int SpriteCode(int base, unsigned texel) {
        if (base == Unknown || texel >= 255) return Unknown;
        constexpr float offset = float(12 / Range);
        constexpr double units = 65535.0 / 4;
        constexpr double slope = (3 * SqrtSix / Range + offset) * units;
        constexpr float step = float(slope / 127);
        const int code = base + OldRound(texel * double(step) - (offset * units + slope));
        return code >= 0 && code <= 65535 ? code : Unknown;
    }

    void WriteAvatar(int x, int y, float depth) {
        if (!Contains(x, y)) return;
        constexpr int diagonals[] = {0,1,2,1};
        const double translate = Range - 12.5 - diagonals[Rotation] * 192 * SqrtSix / 4;
        Codes[Index(x, y)] = std::clamp(OldRound((depth + translate) * Scale), 0, 65535);
    }
};

} // namespace FSO::LotView
