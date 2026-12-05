/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <vector>
#include "simantics/VMArchitecture.h"
#include "simantics/VMContext.h"
#include "world/WorldState.h"
#include "world/WorldZoom.h"
#include "world/components/TerrainComponent.h"
#include "world/model/WorldRotation.h"
#include "world/utils/TriangleRaster.h"

namespace FSO::SimAntics::Utils {

namespace OriginalRoomCutDetail {

constexpr int SourceStride = 64;
constexpr std::array<int, 4> HeightCorner{1, 0, 3, 2};

inline st::Point Rotate(st::Point tile, int turn, int last = SourceStride - 1) {
    switch (turn) {
        case 1: return {last - tile.Y, tile.X};
        case 2: return {last - tile.X, last - tile.Y};
        case 3: return {tile.Y, last - tile.X};
        default: return tile;
    }
}

inline st::Point CameraGridOffset(const LotView::WorldState& world) {
    constexpr std::array<std::array<int, 2>, 4> offsets{{{0, 0}, {64, 64}, {0, 128}, {-64, 64}}};
    const auto offset = offsets[int(world.Rotation())];
    const int zoom = int(world.Zoom());
    return {offset[0] * (8 << zoom), offset[1] * (4 << zoom)};
}

inline st::Vector2 CameraGroundOrigin(LotView::WorldState& world) {
    const auto scroll = world.WorldSpace.GetScreenOffset();
    return LotView::Utils::TileProjectionOrigin(world, {-scroll.X, -scroll.Y});
}

inline st::Point CameraOrigin(LotView::WorldState& world, int scale) {
    const auto ground = CameraGroundOrigin(world);
    const auto offset = CameraGridOffset(world);
    return {(int(ground.X) - offset.X) * scale, (int(ground.Y) - offset.Y) * scale};
}

inline std::array<int, 4> CameraTerrainHeights(const LotView::Model::Blueprint& blueprint,
        st::Point canonical, int turn) {
    if (canonical.X <= 0 || canonical.Y <= 0 ||
        canonical.X >= blueprint.Width - 1 || canonical.Y >= blueprint.Height - 1) {
        const int border = -int(std::lround(double(blueprint.BaseAlt) / 10));
        return {border, border, border, border};
    }
    const auto heights = blueprint.Terrain->OriginalHeightQuad(canonical.X, canonical.Y, &blueprint);
    return {heights[(0 - turn) & 3], heights[(1 - turn) & 3],
            heights[(2 - turn) & 3], heights[(3 - turn) & 3]};
}

} // namespace OriginalRoomCutDetail

// Wall focus uses integer terrain vertices, including on the edges between
// diamonds. Object and building-tool picking use their own projections.
inline std::optional<st::Point> PickOriginalWallTile(LotView::WorldState& world,
        const LotView::Model::Blueprint& blueprint, st::Point point, int scale,
        st::Point* cameraAnchor = nullptr) {
    using namespace OriginalRoomCutDetail;
    const int turn = int(world.Rotation()), zoom = int(world.Zoom());
    if (!blueprint.Terrain || turn < 0 || turn > 3 || zoom < 1 || zoom > 3 || scale < 1 || scale > 2 ||
        blueprint.Width <= 2 || blueprint.Height <= 2 ||
        blueprint.Width > SourceStride || blueprint.Height > SourceStride) return std::nullopt;

    const int halfWidth = (8 << zoom) * scale, halfHeight = (4 << zoom) * scale;
    const int heightScale = (2 << zoom) * scale, storyPitch = (29 << zoom) * scale;
    const auto cursor = point - CameraOrigin(world, scale);
    if (std::abs(cursor.X) > 32767 || std::abs(cursor.Y) > 32767) return std::nullopt;
    const int inverseTurn = (4 - turn) & 3;
    const int storyOffset = (world.Level() - 1) * storyPitch;
    const int borderHeight = -int(std::lround(double(blueprint.BaseAlt) / 10));
    const auto project = [&](st::Point tile) {
        const auto raw = Rotate(tile, inverseTurn);
        const bool interior = raw.X > 0 && raw.Y > 0 && raw.X < blueprint.Width - 1 && raw.Y < blueprint.Height - 1;
        const int height = interior ? blueprint.Terrain->OriginalHeightQuad(raw.X, raw.Y, &blueprint)[HeightCorner[turn]] : borderHeight;
        return st::Point{(tile.X - tile.Y) * halfWidth,
                         (tile.X + tile.Y) * halfHeight - storyOffset - height * heightScale};
    };
    const auto floorDiv = [](int value, int divisor) {
        return value / divisor - (value % divisor < 0);
    };
    st::Point selected{floorDiv(cursor.Y + cursor.X / 2, halfWidth),
                       floorDiv(cursor.Y - cursor.X / 2, halfWidth)};
    st::Point probe = selected;
    auto nextY = (selected.X - selected.Y) * halfWidth >= cursor.X;
    const auto advance = [&] {
        if (nextY) ++probe.Y;
        else ++probe.X;
        nextY = !nextY;
    };
    while (probe.X < 0 || probe.Y < 0) advance();
    const auto first = Rotate({0, 0}, turn);
    const auto last = Rotate({blueprint.Width - 1, blueprint.Height - 1}, turn);
    const st::Point upper{std::max(first.X, last.X), std::max(first.Y, last.Y)};
    while (probe.X <= upper.X && probe.Y <= upper.Y) {
        advance();
        if (probe.X <= upper.X && probe.Y <= upper.Y && project(probe).Y < cursor.Y)
            selected = probe;
    }
    const auto slope = [](st::Point a, st::Point b) {
        return (int64_t(b.Y - a.Y) * 65536) / (b.X - a.X);
    };
    const auto finish = [&](st::Point vertex) {
        const auto canonical = Rotate(selected, inverseTurn);
        if (cameraAnchor) {
            // Solve the side of the terrain diamond containing the cursor.
            // The quarter turn uses coordinates packed in sixteenths of a tile.
            const auto heights = CameraTerrainHeights(blueprint, canonical, turn);
            const int lateral = cursor.X - vertex.X;
            const bool right = lateral >= 0;
            const double diagonal = double(std::abs(lateral)) / halfWidth;
            const int sideRise = halfHeight - (heights[right ? 2 : 0] - heights[1]) * heightScale;
            const int farRise = 2 * halfHeight - (heights[3] - heights[1]) * heightScale;
            if (farRise == 0) return canonical;
            const double nearFraction = (cursor.Y - vertex.Y - diagonal * sideRise) / farRise;
            const int nearOffset = int(nearFraction * 16) & 15;
            const int farOffset = int((nearFraction + diagonal) * 16) & 15;
            *cameraAnchor = Rotate({selected.X * 16 + (right ? farOffset : nearOffset),
                                    selected.Y * 16 + (right ? nearOffset : farOffset)},
                                    inverseTurn, SourceStride * 16 - 1);
        }
        return canonical;
    };
    for (int step = 0; step < 2 * SourceStride; ++step) {
        const auto vertex = project(selected);
        if (cursor.X == vertex.X) return finish(vertex);
        const auto cursorSlope = slope(vertex, cursor);
        if (cursor.X < vertex.X) {
            if (cursorSlope <= slope(vertex, project({selected.X, selected.Y + 1})))
                return finish(vertex);
            --selected.X;
        } else {
            if (slope(vertex, project({selected.X + 1, selected.Y})) <= cursorSlope)
                return finish(vertex);
            --selected.Y;
        }
    }
    return std::nullopt;
}

// Project a fixed-point terrain anchor relative to the camera grid origin.
inline st::Point ProjectOriginalCameraAnchor(const LotView::WorldState& world,
        const LotView::Model::Blueprint& blueprint, st::Point anchor, int scale) {
    using namespace OriginalRoomCutDetail;
    const int turn = int(world.Rotation()), zoom = int(world.Zoom());
    const auto packed = Rotate(anchor, turn, SourceStride * 16 - 1);
    const st::Point tile(packed.X / 16, packed.Y / 16);
    const auto heights = CameraTerrainHeights(blueprint, Rotate(tile, (4 - turn) & 3), turn);
    const int x = packed.X & 15, y = packed.Y & 15;
    const int heightScale = (2 << zoom) * scale;
    const int diagonal = (heights[1] - heights[3] + 4) * heightScale;
    int down = diagonal * x / 16;
    if (x != y) {
        const int farOffset = std::max(x, y), nearOffset = std::min(x, y);
        const int step = (heights[1] - heights[x > y ? 2 : 0] + 2) * heightScale * farOffset / 16;
        down = step + (diagonal * farOffset / 16 - step) * nearOffset / farOffset;
    }
    const int halfWidth = (8 << zoom) * scale;
    const int halfHeight = (4 << zoom) * scale;
    const int storyOffset = (world.Level() - 1) * (29 << zoom) * scale;
    return {(tile.X - tile.Y) * halfWidth + (x - y) * halfWidth / 16,
            (tile.X + tile.Y) * halfHeight - heights[1] * heightScale - storyOffset + down};
}

// A room's reveal mask is defined by projected wall overlap. Work in the
// original rotated tile grid, then store the result in world-facing tile order.
inline std::optional<std::vector<bool>> GenerateOriginalRoomCut(const VMContext& context,
        int8_t level, LotView::WorldRotation rotation, LotView::WorldZoom zoom, uint32_t roomIndex) {
    using namespace OriginalRoomCutDetail;
    using FSO::LotView::Model::WallSegments;
    const auto* arch = context.Architecture();
    const auto* blueprint = context.Blueprint;
    const int turn = int(rotation), zoomIndex = int(zoom);
    if (!arch || !blueprint || !blueprint->Terrain || level < 1 || size_t(level) > context.EnvironmentMaps.size() ||
        roomIndex >= context.EnvironmentRooms.size() || turn < 0 || turn > 3 || zoomIndex < 1 || zoomIndex > 3 ||
        arch->Width <= 2 || arch->Height <= 2 || arch->Width > SourceStride || arch->Height > SourceStride ||
        arch->TerrainPreviewShown) return std::nullopt;

    const auto& room = context.EnvironmentRooms[roomIndex];
    const size_t story = size_t(level - 1);
    const size_t cells = size_t(arch->Width) * arch->Height;
    const auto& roomMap = context.EnvironmentMaps[story];
    if (room.Story != level || story >= arch->Walls.size() || roomMap.size() != cells ||
        arch->Walls[story].size() != cells) return std::nullopt;

    std::vector<bool> result(cells, false);
    if (room.Outside) return result;
    std::vector<uint8_t> heights;
    try {
        heights = blueprint->Terrain->CopyOriginalHeightQuads(SourceStride, blueprint);
    } catch (const std::runtime_error&) {
        return std::nullopt;
    }
    const int halfWidth = 8 << zoomIndex;
    const int halfHeight = halfWidth / 2;
    const int wallHeight = 29 << zoomIndex;
    const int inverseTurn = (4 - turn) & 3;
    const auto inInterior = [&](st::Point tile) {
        return tile.X > 0 && tile.Y > 0 && tile.X < arch->Width - 1 && tile.Y < arch->Height - 1;
    };
    const auto project = [&](st::Point tile, st::Point unrotated) {
        const int height = inInterior(unrotated) ?
            heights[(size_t(unrotated.Y) * SourceStride + unrotated.X) * 4 + HeightCorner[turn]] : 0;
        return st::Point{(tile.X - tile.Y) * halfWidth,
                         (tile.X + tile.Y) * halfHeight - (height << (zoomIndex + 1))};
    };
    const auto offsetOf = [&](st::Point tile) { return size_t(tile.Y) * arch->Width + tile.X; };

    const std::array<st::Point, 3> front{{{0, 1}, {1, 0}, {1, 1}}};
    std::vector<bool> emitted(cells, false);
    for (const auto offset : room.SpatialTileOrder) {
        if (offset < 0 || size_t(offset) >= cells) return std::nullopt;
        if (emitted[size_t(offset)]) continue;
        emitted[size_t(offset)] = true;
        result[size_t(offset)] = true;
        const st::Point tile{int(offset % arch->Width), int(offset / arch->Width)};
        auto from = Rotate(tile, turn);
        const auto origin = project(from, tile);
        int left = origin.X - halfWidth + 1, right = origin.X + halfWidth - 2;
        const int top = origin.Y + 1, bottom = origin.Y + halfWidth - 2;

        // The front-facing diagonal reduces a split room's visible half to
        // the side of the tile that the room actually occupies.
        const auto diagonal = (turn & 1) ? WallSegments::HorizontalDiag : WallSegments::VerticalDiag;
        if (arch->Walls[story][size_t(offset)].Segments == diagonal) {
            const auto pair = roomMap[size_t(offset)];
            const auto first = uint16_t(pair), second = uint16_t(pair >> 16);
            if (first != second) {
                int side = 0;
                if (first == roomIndex) side = (turn & 1) ? 4 : 1;
                else if (second == roomIndex) side = (turn & 1) ? 2 : 3;
                if (side) {
                    const int viewSide = ((side - turn - 1) & 3) + 1;
                    if (viewSide == 1) right -= halfWidth;
                    if (viewSide == 3) left += halfWidth;
                }
            }
        }

        for (int depth = 0; depth < SourceStride; ++depth, ++from.X, ++from.Y) {
            bool anyInterior = false;
            for (const auto step : front) {
                const st::Point probe{from.X + step.X, from.Y + step.Y};
                const auto candidate = Rotate(probe, inverseTurn);
                if (!inInterior(candidate)) continue;
                anyInterior = true;
                const auto candidateOffset = offsetOf(candidate);
                if (result[candidateOffset]) continue;
                const auto screen = project(probe, candidate);
                if (bottom > screen.Y - wallHeight && screen.Y + halfWidth > top &&
                    right > screen.X - halfWidth - 1 && screen.X + halfWidth - 1 > left)
                    result[candidateOffset] = true;
            }
            if (!anyInterior) break;
        }
    }
    return result;
}

} // namespace FSO::SimAntics::Utils
