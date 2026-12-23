/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "files/FilePool.h"

namespace simapp { class LotSession; }

namespace odh::vita {
// Discover compressed frames of this lot's current camera, including inactive
// layers and alternate graphic states. No pixel/depth planes are decoded.
std::vector<FSO::Files::SpritePayloadRequest> DiscoverLotSpritePayloads(
    simapp::LotSession& lot,size_t byteBudget,double timeBudgetMs);
#if defined(__vita__)
void PrepareLotSpritePayloads(simapp::LotSession& lot);
void PrepareRotationSpritePayloads(simapp::LotSession& lot);
std::shared_ptr<const FSO::Files::VitaSpritePayloadCache> PrepareSharedSpritePayloads(simapp::LotSession& lot);
#endif
}
