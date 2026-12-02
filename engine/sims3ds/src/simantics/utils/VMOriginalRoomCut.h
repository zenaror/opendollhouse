/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <vector>
#include "simantics/VMArchitecture.h"
#include "simantics/VMContext.h"
#include "world/WorldZoom.h"
#include "world/components/TerrainComponent.h"
#include "world/model/WorldRotation.h"

namespace FSO::SimAntics::Utils {

namespace OriginalRoomCutDetail {

constexpr int SourceStride = 64;

inline st::Point Rotate(st::Point tile, int turn) {
    constexpr int last = SourceStride - 1;
    switch (turn) {
        case 1: return {last - tile.Y, tile.X};
        case 2: return {last - tile.X, last - tile.Y};
        case 3: return {tile.Y, last - tile.X};
        default: return tile;
    }
}

} // namespace OriginalRoomCutDetail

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
    constexpr std::array<int, 4> heightCorner{1, 0, 3, 2};
    const auto inInterior = [&](st::Point tile) {
        return tile.X > 0 && tile.Y > 0 && tile.X < arch->Width - 1 && tile.Y < arch->Height - 1;
    };
    const auto project = [&](st::Point tile, st::Point unrotated) {
        const int height = inInterior(unrotated) ?
            heights[(size_t(unrotated.Y) * SourceStride + unrotated.X) * 4 + heightCorner[turn]] : 0;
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
