// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "world/WorldState.h"

namespace FSO::LotView::Utils {

// Preserve the verified medium-zoom phase for junctions and special floors.
// Ordinary floor and wall frames use their own original destination anchors.
inline st::Vector2 ArchitecturePixelOrigin(WorldState& world, const st::Vector3& tile) {
    auto origin = world.WorldSpace.GetScreenFromTile(tile);
    if (world.Zoom() == WorldZoom::Medium) origin.X -= 1.f;
    return origin;
}

// The DVD subtracts half a tile from its projected tile center and adds
// the signed X position from the full floor frame before applying any clip.
inline int FloorFrameX(const WorldSpace& space, int frameX) {
    return space.CadgeWidth / 2 - space.TilePxWidthHalf + frameX;
}

} // namespace FSO::LotView::Utils
