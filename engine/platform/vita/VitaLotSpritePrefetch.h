/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "files/FilePool.h"

namespace FSO::Files {struct VitaSpritePayloadCache;} namespace FSO::LotView {struct PortableRawSprite;}
namespace simapp { class LotSession; }

namespace odh::vita {
std::shared_ptr<const std::vector<FSO::LotView::PortableRawSprite>>
DiscoverZoomSprites(simapp::LotSession& lot,const FSO::Files::VitaSpritePayloadCache& bank);
// Discover compressed frames of this lot's current camera, including inactive
// layers and alternate graphic states. No pixel/depth planes are decoded.
std::vector<FSO::Files::SpritePayloadRequest> DiscoverLotSpritePayloads(
    simapp::LotSession& lot,size_t byteBudget,double timeBudgetMs);
// Keep the current view and its rotations first, then optional adjacent zooms.
std::vector<FSO::Files::SpritePayloadRequest> DiscoverSharedSpritePayloads(
    simapp::LotSession& lot,bool zoomPayloads);
#if defined(__vita__)
void PrepareLotSpritePayloads(simapp::LotSession& lot);
void PrepareRotationSpritePayloads(simapp::LotSession& lot);
std::shared_ptr<const FSO::Files::VitaSpritePayloadCache> PrepareSharedSpritePayloads(
    simapp::LotSession& lot,bool zoomPayloads,bool keepFloors=false);
#endif
}
