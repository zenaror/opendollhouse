/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "world/WorldState.h"

namespace FSO::LotView {

inline st::Vector2 AvatarRasterOffset(const WorldState& state) {
    // Align Direct3D's integer pixel centers with this rasterizer's
    // half-pixel sample positions for PC lot avatars.
    if (state.CharacterDetail >= 0 && !state.RenderingThumbnail)
        return st::Vector2(0.5f, 0.5f);
    return st::Vector2(1.0f, 0.0f);
}

}
