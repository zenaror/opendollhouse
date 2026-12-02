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

struct OriginalCatalogObjectKey {
    uint32_t Guid;
    int32_t Price;
    std::string Name;
};

// Reads transient keys in the original global catalogue's registration order.
// Includes objects hidden from Buy Mode. Leaves output intact on failure.
bool ReadOriginalCatalogObjects(std::vector<OriginalCatalogObjectKey>& output);

} // namespace simapp
