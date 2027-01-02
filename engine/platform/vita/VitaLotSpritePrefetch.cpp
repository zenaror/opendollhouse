/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaLotSpritePrefetch.h"
#include "app/LotSession.h"
#include "content/ContentManager.h"
#include "common/VitaSpritePayloadCache.h"
#include "files/LoadProgress.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/DGRP.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "files/formats/iff/chunks/SPR.h"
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
static std::vector<SpritePayloadRequest> DiscoverCameraSpritePayloads(
        simapp::LotSession& lot,size_t byteBudget,double timeBudgetMs,bool zoomPayloads=false) {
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
    // Inspect the two other levels without touching the live camera.
    // Gather candidates before admission so large close-ups cannot starve
    // a whole zoom level. Requests carry metadata, never decoded pixels.
    const unsigned choices=zoomPayloads ? 2 : 3;
    const unsigned rotations[]={1,3,2};
    for (unsigned index=0;index<choices;++index) {
        const auto candidate=zoomPayloads ? rotation : (rotation+rotations[index])%4;
        const auto level=zoomPayloads ? (zoom+index)%3+1 : zoom;
        for (auto* entity:lot.VM()->Entities) {
            if (expired() || requests.size()>=1024) return requests;
            auto* object=dynamic_cast<VMGameObject*>(entity);
            if (!object || object->Dead || object->GhostImage) continue;
            const auto* view=dynamic_cast<FSO::LotView::Components::ObjectComponent*>(object->WorldUI.get());
            if (!view || !view->VisibleForRendering() || !view->DGRP || !view->DGRP->ChunkParent) continue;
            const auto* image=view->DGRP->GetImage(static_cast<uint32_t>(view->Direction),level,candidate);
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

// Use only graphics already resident in the initial scene. Never change
// camera, advance a tick, or seek to a sprite to build a speculative image.
std::shared_ptr<const std::vector<FSO::LotView::PortableRawSprite>>
DiscoverZoomSprites(simapp::LotSession& lot,const FSO::Files::VitaSpritePayloadCache& bank) {
    using namespace FSO::LotView;
    using namespace FSO::Files::Formats::IFF::Chunks;
    if (!lot.World() || !lot.VM()) return {};
    auto scene=lot.World()->PortableFrame();
    if (!scene) return {};
    auto hints=std::make_shared<std::vector<PortableRawSprite>>();
    std::unordered_map<int,const PortableRawSpriteGroup*> objects;
    for (const auto& group:scene->RawObjectSprites)
        if (group && group->Instance.Appearance) objects.emplace(group->Instance.Object,group.get());
    const auto start=Clock::now();
    const auto zoom=unsigned(lot.World()->State.Zoom());
    const auto rotation=unsigned(lot.World()->State.Rotation());
    using Iff=FSO::Files::Formats::IFF::IffFile;
    std::unordered_map<Iff*,std::unordered_map<uint16_t,const SPR2*>> resident;
    // Predict the footprint only for loading. Actual draws still test
    // visibility against the live camera and the decoded dimensions.
    if (zoom<1 || zoom>3) return {};
    for (unsigned level:{3u,2u,1u}) if (level!=zoom) {
        for (auto* entity:lot.VM()->Entities) {
            if (hints->size()>=384 || Clock::now()-start>std::chrono::milliseconds(150)) return hints;
            if (!entity || entity->Dead || entity->GhostImage) continue;
            auto it=objects.find(entity->ObjectID);
            if (it==objects.end()) continue;
            const auto* view=dynamic_cast<Components::ObjectComponent*>(entity->WorldUI.get());
            if (!view || !view->DGRP || !view->DGRP->ChunkParent) continue;
            auto* iff=view->DGRP->ChunkParent;
            const auto* image=view->DGRP->GetImage(unsigned(view->Direction),level,rotation);
            if (!image) continue;
            const auto& instance=it->second->Instance;
            const auto& appearance=*instance.Appearance;
            if (image->Sprites.size()!=appearance.size()) continue;
            auto [chunks,added]=resident.try_emplace(iff);
            if (added) for (auto* raw:iff->SilentListAll()) {
                if (raw->ChunkProcessed && raw->GetTypeKey()==SPR2::TYPE)
                    chunks->second.emplace(raw->ChunkID,static_cast<SPR2*>(raw));
            }
            for (size_t i=0;i<appearance.size() && hints->size()<384;++i) {
                const auto& entry=appearance[i];
                if (!instance.Active(entry) || !entry.Sprite.Asset ||
                    entry.Sprite.Asset->Path!=iff->SourcePath) continue;
                const auto& sprite=image->Sprites[i];
                const auto found=chunks->second.find(uint16_t(sprite.SpriteID));
                if (found==chunks->second.end()) continue;
                const auto* chunk=found->second;
                if (!chunk || chunk->AddedByPatch || sprite.SpriteFrameIndex>=chunk->Frames.size()) continue;
                const auto* frame=chunk->Frames[sprite.SpriteFrameIndex].get();
                if (!frame || frame->SrcSize<16) continue;
                const auto* slot=bank.Find(iff->SourcePath,frame->SrcOffset,frame->SrcSize);
                if (!slot) continue;
                const auto current=instance.Place(entry,false);
                const float scale=float(1u<<level)/float(1u<<zoom);
                const float x=(current.X-scene->Width*0.5f)*scale+scene->Width*0.5f;
                const float bottom=(current.Y(0)-scene->Height*0.5f)*scale+scene->Height*0.5f;
                const auto* bytes=bank.Bytes.data()+slot->Start+slot->PathSize;
                const int width=bytes[0]+256*bytes[1],height=bytes[2]+256*bytes[3];
                constexpr float pad=24.f;
                const bool likely=x+width>=-pad && x<scene->Width+pad &&
                    bottom>=-pad && bottom-height<scene->Height+pad;
                if (!likely) continue;
                auto asset=std::make_shared<PortableRawSpriteAsset>();
                asset->Path=iff->SourcePath;asset->Offset=frame->SrcOffset;asset->Length=frame->SrcSize;
                asset->DefaultPalette=chunk->DefaultPaletteID;asset->Version=frame->EncodedVersion();
                asset->Palettes=entry.Sprite.Asset->Palettes;
                PortableRawSprite hint;
                hint.Asset=std::move(asset);hint.Flip=sprite.Flip();
                instance.Styles[(sprite.Flags&DGRPSpriteFlags::Luminous)>0?1:0].Apply(hint);
                hints->push_back(std::move(hint));
            }
        }
    }
    return hints;
}

std::vector<SpritePayloadRequest> DiscoverSharedSpritePayloads(simapp::LotSession& lot,bool zoomPayloads) {
    if (!lot.World() || !lot.VM()) return {};
    using Cache=FSO::Files::VitaSpritePayloadCache;
    const size_t byteBudget=zoomPayloads ? Cache::ZoomBytes : Cache::DefaultBytes;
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

    const auto appendCamera=[&](bool zoomOnly) {
        if (used>=byteBudget || requests.size()>=1024) return;
        auto extra=DiscoverCameraSpritePayloads(lot,zoomOnly ? SIZE_MAX : byteBudget-used,500,zoomOnly);
        if (zoomOnly) std::stable_sort(extra.begin(),extra.end(),[](const auto& a,const auto& b) {
            return a.Length<b.Length;
        });
        for (auto& request:extra) {
            if (requests.size()>=1024) break;
            if (request.Path.size()>byteBudget-used || request.Length>byteBudget-used-request.Path.size() ||
                !seen.emplace(request.Path,request.Offset,request.Length).second) continue;
            used+=request.Path.size()+request.Length;
            requests.push_back(std::move(request));
        }
    };
    // Preserve every existing rotation hit when the experiment is on.
    appendCamera(false);
    if (zoomPayloads) {
        // Follow only already used sides/tiles. Include the current level
        // because a round trip drops its decoded sprites too.
        const auto collect=[&](auto* far,auto* medium,auto* near,bool allFrames=false) {
            const auto* current=lot.World()->State.Zoom()==FSO::LotView::WorldZoom::Far ? far :
                lot.World()->State.Zoom()==FSO::LotView::WorldZoom::Medium ? medium : near;
            if (!current) return;
            for (size_t i=0;i<current->Frames.size() && requests.size()<1024;++i) {
                if (!current->Frames[i] || (!allFrames && !current->Frames[i]->HasColor())) continue;
                for (const auto* chunk:{medium,near,far}) {
                    if (!chunk || !chunk->ChunkParent || i>=chunk->Frames.size()) continue;
                    const auto* frame=chunk->Frames[i].get();
                    const auto& path=chunk->ChunkParent->SourcePath;
                    if (!frame || frame->SrcOffset<0 || !frame->SrcSize || frame->SrcSize>256*1024 ||
                        requests.size()>=1024 || path.empty() || path.size()>byteBudget-used ||
                        frame->SrcSize>byteBudget-used-path.size() ||
                        !seen.emplace(path,frame->SrcOffset,frame->SrcSize).second) continue;
                    requests.push_back({path,frame->SrcOffset,frame->SrcSize});
                    used+=path.size()+frame->SrcSize;
                }
            }
        };
        const auto* content=FSO::Content::Content::Get();
        if (content && content->WorldWalls) {
            auto& walls=*content->WorldWalls;
            for (const auto& item:walls.Styles()) {
                const auto& style=item.second;
                collect(style.WallsUpFar,style.WallsUpMedium,style.WallsUpNear);
                collect(style.WallsDownFar,style.WallsDownMedium,style.WallsDownNear);
            }
            const auto& j=walls.Junctions;
            collect(j.Far,j.Medium,j.Near);
            for (uint16_t i=0;i<256;++i)
                if (auto* w=walls.Get(i,true)) collect(w->Far,w->Medium,w->Near);
        }
        if (content && content->WorldFloors) {
            auto& floors=*content->WorldFloors;
            for (uint16_t i=1;i<256;++i) {
                const auto it=floors.Entries.find(i);
                if (it==floors.Entries.end() || it->second.FileName!="global") continue;
                if (auto* f=floors.Get(i,true)) collect(f->Far,f->Medium,f->Near);
            }
        }
        // Pond art stores all zooms as frames of a single SPR2. Shadow
        // support and penumbra masks are outside the floor catalog.
        if (content && content->WorldFloors && content->WorldFloors->Globals()) {
            auto& floors=*content->WorldFloors;
            for (auto* chunk:floors.Globals()->SilentListAll()) {
                if (!chunk->ChunkProcessed || chunk->GetTypeKey()!=SPR2::TYPE ||
                    chunk->ChunkID<0x800 || chunk->ChunkID>=0x810) continue;
                const auto* tile=static_cast<const SPR2*>(chunk);
                for (const auto& frame:tile->Frames) if (frame && frame->HasColor()) {
                    collect(tile,tile,tile,true);
                    break;
                }
            }
            for (int z=0;z<3;++z) for (int id:{z*256,768+z*32,784+z*32}) {
                auto* mask=floors.GetGlobalSPR(uint16_t(id));
                if (mask) collect(mask,mask,mask,true);
            }
        }
        // Expansion patterns may have IDs outside the global range. Avoid
        // provider Get() here: enumeration must not open a new archive.
        const auto expansion=[&](const auto& provider) {
            const auto& patterns=provider.LoadedPatterns();
            std::vector<uint16_t> ids;
            for (const auto& entry:patterns) ids.push_back(entry.first);
            std::sort(ids.begin(),ids.end());
            for (auto id:ids) {
                const auto& pattern=patterns.at(id);
                collect(pattern.Far,pattern.Medium,pattern.Near);
            }
        };
        if (content && content->WorldFloors) expansion(*content->WorldFloors);
        if (content && content->WorldWalls) expansion(*content->WorldWalls);
        appendCamera(true);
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
        auto requests=DiscoverCameraSpritePayloads(lot,byteBudget,500);
        const auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-started).count();
        std::printf("[vita-native-rotation-prefetch] house=%d requests=%zu discovery_ms=%.3f\n",
            lot.HouseNumber,requests.size(),elapsed);
        FSO::Files::PrefetchVitaSpritePayloads(requests,budgetMs-elapsed);
    } catch (const std::exception& error) {
        std::fprintf(stderr,"[vita-native-rotation-prefetch] ordinary sprite reads retained: %s\n",error.what());
    }
}
#if defined(ODH_VITA_TERRAIN_STRIPS)
static void PrepareZoomFloors(FSO::Files::VitaSpritePayloadCache& bank) {
    const auto used=FSO::Files::Formats::IFF::IffFile::WarmIndexedFrames(bank);
    auto* content=FSO::Content::Content::Get();
    if (!content || !content->WorldFloors || used>=bank.IndexedZoomBytes) return;
    // FloorComponent and World2D::PrepareObjectShadowMasks use frame zero.
    // Discovery has already visited all three mask sets. Do not open any
    // more archives or decode new imagery to populate this index.
    const auto admit=[&](const FSO::Files::Formats::IFF::Chunks::SPR2* tile) {
        if (!tile || tile->AddedByPatch || !tile->ChunkParent || tile->Frames.empty()) return;
        const auto& frame=tile->Frames.front();
        if (frame && frame->SrcOffset>=0 && frame->HasColor())
            bank.AdmitFloor(tile->ChunkParent->SourcePath,frame->SrcOffset,frame->SrcSize,
                            frame->DecodedBytes(),bank.IndexedZoomBytes-used);
    };
    auto& floors=*content->WorldFloors;
    if (floors.Globals())
        for (int id:{256,768+32,784+32}) admit(floors.GetGlobalSPR(uint16_t(id)));
    for (const auto& item:floors.LoadedPatterns()) admit(item.second.Medium);
}
#endif

std::shared_ptr<const FSO::Files::VitaSpritePayloadCache> PrepareSharedSpritePayloads(
    simapp::LotSession& lot,bool zoomPayloads,bool keepFloors) {
    if (!FSO::Files::BeginVitaSpriteLot()) return {};
    const auto started=Clock::now();
    FSO::Files::LoadProgress::Step("lot "+std::to_string(lot.HouseNumber)+": scene resources");
    constexpr double budgetMs=3000;
    try {
        const auto requests=DiscoverSharedSpritePayloads(lot,zoomPayloads);
        const auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-started).count();
        FSO::Files::PrefetchVitaSpritePayloads(requests,budgetMs-elapsed);
        std::printf("[vita-native-shared-prefetch] house=%d zoom=%d total=%zu discovery_ms=%.3f\n",
            lot.HouseNumber,int(zoomPayloads),requests.size(),elapsed);
    } catch (const std::exception& error) {
        keepFloors=false;
        std::fprintf(stderr,"[vita-native-shared-prefetch] ordinary sprite reads retained: %s\n",error.what());
    }
#if defined(ODH_VITA_TERRAIN_STRIPS)
    if (zoomPayloads && keepFloors && lot.World() && lot.VM())
        return FSO::Files::SealVitaSpritePayloadCache(PrepareZoomFloors);
#endif
    auto sealed=FSO::Files::SealVitaSpritePayloadCache();
#if defined(ODH_VITA_TERRAIN_STRIPS)
    if (zoomPayloads && sealed)
        FSO::Files::Formats::IFF::IffFile::WarmIndexedFrames(*sealed);
#endif
    return sealed;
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
