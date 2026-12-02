// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <cstddef>

namespace FSO::LotView::Model { struct LotTilePos; }

namespace FSO::SimAntics {
class VMContext;

// Query the original object hierarchy over a ground-level water tile.
bool TS1TileHasWalkableWaterSupport(const VMContext& context, std::size_t cell);

bool IsPoolForLocomotion(VMContext& context, const FSO::LotView::Model::LotTilePos& position);
}
