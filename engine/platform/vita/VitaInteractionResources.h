/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

namespace simapp { class LotSession; }

namespace odh::vita {
// Prepare at most one archived definition shared by multiple social actions
// offered by avatars on this lot. Returns true if a definition was loaded.
bool PrepareInteractionResource(simapp::LotSession& lot);
}
