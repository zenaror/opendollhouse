/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaLotSpritePrefetch.h"
#include "app/LotSession.h"
#include "content/ContentManager.h"
#include "files/LoadProgress.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/DGRP.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "files/formats/iff/chunks/SPR2.h"
#include "simantics/VM.h"
#include "simantics/entities/VMGameObject.h"
#include "world/World.h"
#include "world/components/ObjectComponent.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <unordered_set>
#include <unordered_map>
#include <set>
#include <tuple>

namespace odh::vita {
using FSO::Files::SpritePayloadRequest;
using namespace FSO::Files::Formats::IFF::Chunks;
using FSO::SimAntics::VMGameObject;
using Clock=std::chrono::steady_clock;

std::vector<SpritePayloadRequest> DiscoverLotSpritePayloads(
        simapp::LotSession& lot,size_t byteBudget,double timeBudgetMs) {
    std::vector<SpritePayloadRequest> requests;
    if (!lot.VM() || !lot.World() || !byteBudget || timeBudgetMs<=0) return requests;
    const auto started=Clock::now();
    const auto expired=[&] {
        return std::chrono::duration<double,std::milli>(Clock::now()-started).count()>=timeBudgetMs;
    };
    const auto zoom=static_cast<uint32_t>(lot.World()->State.Zoom());
    const auto rotation=static_cast<uint32_t>(lot.World()->State.Rotation());
    struct Group {
        FSO::Content::GameObjectResource* Resource;
        uint16_t Base,Count;
        uint32_t Direction;
        DGRP* Current;
    };
    std::vector<Group> groups;
    for (auto* entity:lot.VM()->Entities) {
        auto* object=dynamic_cast<VMGameObject*>(entity);
        if (!object || object->Dead || object->GhostImage ||
            !object->Object || !object->Object->OBJ || !object->Object->Resource) continue;
        const auto* view=dynamic_cast<FSO::LotView::Components::ObjectComponent*>(object->WorldUI.get());
        if (!view) continue;
        const auto* definition=object->Object->OBJ;
        if (definition->NumGraphics<=1 && !definition->NumDynamicSprites) continue;
        const auto direction=static_cast<uint32_t>(view->Direction);
        Group group{object->Object->Resource,definition->BaseGraphicID,
            definition->NumGraphics,direction,view->DGRP};
        if (std::none_of(groups.begin(),groups.end(),[&](const Group& other) {
            return group.Resource==other.Resource && group.Base==other.Base &&
                group.Count==other.Count && group.Direction==other.Direction &&
                group.Current==other.Current;
        })) groups.push_back(group);
    }
    std::unordered_set<const SPR2Frame*> seen;
    size_t used=0;
    const auto collect=[&](DGRP* group,uint32_t direction) {
        if (!group || !group->ChunkParent || expired()) return;
        const auto* image=group->GetImage(direction,zoom,rotation);
        if (!image) return;
        for (const auto& sprite:image->Sprites) {
            if (expired() || requests.size()>=1024) return;
            auto* chunk=group->ChunkParent->Get<SPR2>(static_cast<uint16_t>(sprite.SpriteID));
            if (!chunk || !chunk->ChunkParent || sprite.SpriteFrameIndex>=chunk->Frames.size()) continue;
            const auto* frame=chunk->Frames[sprite.SpriteFrameIndex].get();
            if (!frame || frame->HasColor() || frame->SrcOffset<0 || !frame->SrcSize ||
                frame->SrcSize>256*1024 || !seen.insert(frame).second) continue;
            const auto& path=chunk->ChunkParent->SourcePath;
            if (path.empty() || path.size()>byteBudget-used ||
                frame->SrcSize>byteBudget-used-path.size()) continue;
            requests.push_back({path,frame->SrcOffset,frame->SrcSize});
            used+=path.size()+frame->SrcSize;
        }
    };
    // Current-view inactive layers first. Interleave alternative graphics
    // across definitions so a single animated object cannot use the budget.
    for (const auto& group:groups) {
        if (expired() || used>=byteBudget || requests.size()>=1024) break;
        collect(group.Current,group.Direction);
    }
    uint16_t maxGraphics=0;
    for (const auto& group:groups) maxGraphics=std::max(maxGraphics,group.Count);
    for (unsigned index=0;index<maxGraphics && !expired() && used<byteBudget && requests.size()<1024;++index) {
        for (const auto& group:groups) {
            if (expired() || used>=byteBudget || requests.size()>=1024) break;
            if (index>=group.Count || unsigned(group.Base)+index>UINT16_MAX) continue;
            auto* drawGroup=group.Resource->Get<DGRP>(static_cast<uint16_t>(group.Base+index));
            if (drawGroup!=group.Current) collect(drawGroup,group.Direction);
        }
    }
    std::printf("[vita-native-lot-prefetch] house=%d groups=%zu zoom=%u rotation=%u requests=%zu bytes=%zu discovery_ms=%.3f\n",
        lot.HouseNumber,groups.size(),zoom,rotation,requests.size(),used,
        std::chrono::duration<double,std::milli>(Clock::now()-started).count());
    return requests;
}
// Only inspect metadata already materialized by the initial scene. Calling
// IffFile::Get here would introduce additional deferred I/O during loading.
static std::vector<SpritePayloadRequest> DiscoverRotationSpritePayloads(
        simapp::LotSession& lot,size_t byteBudget,double timeBudgetMs) {
    std::vector<SpritePayloadRequest> requests;
    if (!lot.VM() || !lot.World() || !byteBudget || timeBudgetMs<=0) return requests;
    const auto started=Clock::now();
    const auto expired=[&] {
        return std::chrono::duration<double,std::milli>(Clock::now()-started).count()>=timeBudgetMs;
    };
    const auto zoom=static_cast<uint32_t>(lot.World()->State.Zoom());
    const auto rotation=static_cast<uint32_t>(lot.World()->State.Rotation());
    using IffFile=FSO::Files::Formats::IFF::IffFile;
    std::unordered_map<IffFile*,std::unordered_map<uint16_t,SPR2*>> resident;
    std::set<std::tuple<std::string,int64_t,size_t>> seen;
    size_t used=0;
    for (unsigned delta:{1u,3u,2u}) {
        const auto candidate=(rotation+delta)%4;
        for (auto* entity:lot.VM()->Entities) {
            if (expired() || requests.size()>=1024) return requests;
            auto* object=dynamic_cast<VMGameObject*>(entity);
            if (!object || object->Dead || object->GhostImage) continue;
            const auto* view=dynamic_cast<FSO::LotView::Components::ObjectComponent*>(object->WorldUI.get());
            if (!view || !view->VisibleForRendering() || !view->DGRP || !view->DGRP->ChunkParent) continue;
            const auto* image=view->DGRP->GetImage(static_cast<uint32_t>(view->Direction),zoom,candidate);
            if (!image) continue;
            auto* iff=view->DGRP->ChunkParent;
            auto [entry,inserted]=resident.try_emplace(iff);
            if (inserted) {
                for (auto* raw:iff->SilentListAll()) {
                    if (raw->ChunkProcessed && raw->GetTypeKey()==SPR2::TYPE)
                        entry->second.emplace(raw->ChunkID,static_cast<SPR2*>(raw));
                }
            }
            for (const auto& sprite:image->Sprites) {
                if (expired() || requests.size()>=1024) return requests;
                const auto found=entry->second.find(static_cast<uint16_t>(sprite.SpriteID));
                if (found==entry->second.end()) continue;
                const auto* chunk=found->second;
                if (!chunk->ChunkParent || sprite.SpriteFrameIndex>=chunk->Frames.size()) continue;
                const auto* frame=chunk->Frames[sprite.SpriteFrameIndex].get();
                if (!frame || frame->HasColor() || frame->SrcOffset<0 || !frame->SrcSize ||
                    frame->SrcSize>256*1024) continue;
                const auto& path=chunk->ChunkParent->SourcePath;
                if (path.empty() || path.size()>byteBudget-used ||
                    frame->SrcSize>byteBudget-used-path.size() ||
                    !seen.emplace(path,frame->SrcOffset,frame->SrcSize).second) continue;
                requests.push_back({path,frame->SrcOffset,frame->SrcSize});
                used+=path.size()+frame->SrcSize;
            }
        }
    }
    return requests;
}

#if defined(__vita__)
void PrepareRotationSpritePayloads(simapp::LotSession& lot) {
    if (!FSO::Files::BeginVitaSpriteLot()) return;
    const auto started=Clock::now();
    FSO::Files::LoadProgress::Step("lot "+std::to_string(lot.HouseNumber)+": camera resources");
    try {
        constexpr size_t byteBudget=2*1024*1024;
        constexpr double budgetMs=3000;
        auto requests=DiscoverRotationSpritePayloads(lot,byteBudget,500);
        const auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-started).count();
        std::printf("[vita-native-rotation-prefetch] house=%d requests=%zu discovery_ms=%.3f\n",
            lot.HouseNumber,requests.size(),elapsed);
        FSO::Files::PrefetchVitaSpritePayloads(requests,budgetMs-elapsed);
    } catch (const std::exception& error) {
        std::fprintf(stderr,"[vita-native-rotation-prefetch] ordinary sprite reads retained: %s\n",error.what());
    }
}
std::shared_ptr<const FSO::Files::VitaSpritePayloadCache> PrepareSharedSpritePayloads(simapp::LotSession& lot) {
    if (!FSO::Files::BeginVitaSpriteLot()) return {};
    const auto started=Clock::now();
    FSO::Files::LoadProgress::Step("lot "+std::to_string(lot.HouseNumber)+": scene resources");
    constexpr size_t byteBudget=2*1024*1024;
    constexpr double budgetMs=3000;
    try {
        std::vector<SpritePayloadRequest> requests;
        std::set<std::tuple<std::string,int64_t,size_t>> seen;
        size_t used=0;
        // The first scene has already captured its raw descriptors inside
        // loading. Give its visible assets priority over other rotations.
        const auto frame=lot.World()->PortableFrame();
        if (frame) for (const auto& group:frame->RawObjectSprites) if (group) {
            group->Visit([&](const FSO::LotView::PortableRawSprite& sprite) {
                const auto& asset=sprite.Asset;
                if (!asset || asset->Path.empty() || requests.size()>=1024 ||
                    asset->Path.size()>byteBudget-used || asset->Length>byteBudget-used-asset->Path.size()) return;
                if (asset->HasHeader && ((asset->KnownFlags&3)!=3 ||
                    !sprite.Visible(asset->KnownWidth,asset->KnownHeight,frame->Width,frame->Height))) return;
                if (!seen.emplace(asset->Path,asset->Offset,asset->Length).second) return;
                requests.push_back({asset->Path,asset->Offset,asset->Length});
                used+=asset->Path.size()+asset->Length;
            },false);
        }
        const auto visibleCount=requests.size();
        if (used<byteBudget && requests.size()<1024) {
            auto rotations=DiscoverRotationSpritePayloads(lot,byteBudget-used,500);
            for (auto& request:rotations)
                if (requests.size()<1024 && seen.emplace(request.Path,request.Offset,request.Length).second)
                    requests.push_back(std::move(request));
        }
        const auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-started).count();
        FSO::Files::PrefetchVitaSpritePayloads(requests,budgetMs-elapsed);
        std::printf("[vita-native-shared-prefetch] house=%d visible=%zu total=%zu discovery_ms=%.3f\n",
            lot.HouseNumber,visibleCount,requests.size(),elapsed);
    } catch (const std::exception& error) {
        std::fprintf(stderr,"[vita-native-shared-prefetch] ordinary sprite reads retained: %s\n",error.what());
    }
    return FSO::Files::SealVitaSpritePayloadCache();
}

void PrepareLotSpritePayloads(simapp::LotSession& lot) {
    if (!FSO::Files::BeginVitaSpriteLot()) return;
    const auto started=Clock::now();
    FSO::Files::LoadProgress::Step("lot "+std::to_string(lot.HouseNumber)+": sprite prefetch");
    try {
        // Keep some of the existing two-MiB budget available for new demand.
        constexpr size_t discoveryBytes=1536*1024;
        constexpr double totalBudgetMs=3000;
        auto requests=DiscoverLotSpritePayloads(lot,discoveryBytes,1000);
        const auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-started).count();
        FSO::Files::PrefetchVitaSpritePayloads(requests,totalBudgetMs-elapsed);
    } catch (const std::bad_alloc&) {
        std::fprintf(stderr,"[vita-native-lot-prefetch] memory budget unavailable; ordinary sprite reads retained\n");
    } catch (const std::exception& error) {
        std::fprintf(stderr,"[vita-native-lot-prefetch] deferred graphics unavailable: %s\n",error.what());
    }
}
#endif
}
