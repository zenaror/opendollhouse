/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace simapp {

struct OriginalCatalogPatternKey {
    int32_t Price;
    std::string Name;
    uint16_t FloorId = 0; // Native provider identity for floor entries.
};

// Reconstruct the non-object prefix of the original global catalog. On failure
// the caller can keep its usual item order; output is left untouched.
bool ReadOriginalCatalogPatterns(std::vector<OriginalCatalogPatternKey>& output);

}
