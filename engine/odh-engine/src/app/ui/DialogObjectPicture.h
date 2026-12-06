/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "app/Canvas.h"
#include <cstdint>

namespace odh_host { struct CatalogObjectThumbnailResult; }

namespace simapp::original {
// A transparent 120×120 picture on success. Compact layouts bound the scratch
// surface to the projected layers while keeping the same output coordinates.
Canvas BuildDialogObjectPicture(std::uint32_t guid,bool desktop);
odh_host::CatalogObjectThumbnailResult BuildCatalogObjectThumbnail(std::uint32_t guid,bool compact = false);
odh_host::CatalogObjectThumbnailResult BuildHelpObjectThumbnail(std::uint32_t guid, bool desktop = true);
odh_host::CatalogObjectThumbnailResult BuildCatalogSelectionPicture(std::uint32_t guid, bool compact = false);
}
