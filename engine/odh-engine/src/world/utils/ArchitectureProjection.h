// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "world/WorldState.h"
#include <cmath>

namespace FSO::LotView::Utils {

// Preserve the verified medium-zoom phase for junctions and special floors.
// Ordinary floor and wall frames use their own original destination anchors.
inline st::Vector2 ArchitecturePixelOrigin(WorldState& world, const st::Vector3& tile) {
    auto origin = world.WorldSpace.GetScreenFromTile(tile);
    if (world.Zoom() == WorldZoom::Medium) origin.X -= 1.f;
    return origin;
}

inline st::Vector2 JunctionPixelOrigin(WorldState& world, const st::Vector3& tile) {
    auto origin = ArchitecturePixelOrigin(world, tile);
    // Snap before scrolling so negative rows place correctly. Close-up
    // junctions start one pixel left and one row above the shared origin.
    if (world.Zoom() == WorldZoom::Near) {
        origin.X -= 1.f;
        origin.Y = std::floor(origin.Y) - 1.f;
    } else {
        origin.Y = std::floor(origin.Y);
    }
    return origin;
}

inline int LoweredWallEndOffset(int level, WorldZoom zoom) {
    return level == 1 && zoom == WorldZoom::Near ? 1 : 0;
}

// The DVD subtracts half a tile from its projected tile center and adds
// the signed X position from the full floor frame before applying any clip.
inline int FloorFrameX(const WorldSpace& space, int frameX) {
    return space.CadgeWidth / 2 - space.TilePxWidthHalf + frameX;
}

} // namespace FSO::LotView::Utils
