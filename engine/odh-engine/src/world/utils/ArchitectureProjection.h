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
    // Keep the medium cap on its authored row on both sides of world Y=0.
    // Sprite submission otherwise truncates negative fractional rows toward zero.
    if (world.Zoom() == WorldZoom::Medium) origin.Y = std::floor(origin.Y);
    return origin;
}

// The DVD subtracts half a tile from its projected tile center and adds
// the signed X position from the full floor frame before applying any clip.
inline int FloorFrameX(const WorldSpace& space, int frameX) {
    return space.CadgeWidth / 2 - space.TilePxWidthHalf + frameX;
}

} // namespace FSO::LotView::Utils
