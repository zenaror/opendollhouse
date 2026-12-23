// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

namespace odh {
// An immutable premultiplied raster cell that can be handed directly from
// the common UI to a platform renderer.
struct HudCell {
    std::vector<uint32_t> Pixels;
};
struct HudCellHint {
    bool Known=false;
    std::shared_ptr<const HudCell> Cell;
};
}
