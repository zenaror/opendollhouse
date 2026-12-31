/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "world/PortableScene.h"
#include "render/draw_list.h"
#include <array>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace odh::vita {
using FSO::LotView::PortableSceneFrame;
using ts::DrawBounds;
using ts::DrawList;
struct Scene {
    struct Item {
        uint64_t Key=0;
        size_t First=0,Count=0;
        DrawBounds Bounds{};
    };
    std::shared_ptr<const PortableSceneFrame> Frame;
    DrawList List;
    std::vector<uint64_t> Keys;
    std::deque<ts::DrawMesh> Meshes;
    using AvatarMesh=FSO::LotView::PortableAvatarMesh;
    struct RetainedMesh {
        std::shared_ptr<const AvatarMesh> Source;
        std::shared_ptr<const ts::DrawMesh> Geometry;
    };
    std::vector<RetainedMesh> RetainedMeshes;
    struct Censor {
        DrawBounds Bounds;
        float NearDepth=0;
        int Block=2;
    };
    std::vector<Censor> Censors;
    using SpriteGroup=FSO::LotView::PortableSpriteGroup;
    struct PreparedSprite {
        ts::DrawCmd Command;
        int32_t Object=0;
        float DepthScale=0;
    };
    struct PreparedGroup {
        std::array<std::vector<PreparedSprite>,3> Passes;
    };
    struct RetainedGroup {
        // Both legacy indexed and locally owned groups publish immutable
        // command sources; the strong owner protects their identity.
        std::shared_ptr<const void> Source;
        std::shared_ptr<const PreparedGroup> Commands;
    };
    std::vector<RetainedGroup> RetainedGroups;
    unsigned GroupsBuilt=0,GroupsReused=0;
    float MeshDepthScale=0;
    unsigned MeshesReused=0,MeshesBuilt=0;
    std::vector<size_t> Sorted,ItemOf;
    std::vector<Item> Items;

    explicit Scene(std::shared_ptr<const PortableSceneFrame> frame,bool grouped=false,const Scene* previous=nullptr);
};

struct PreparedScene {
    std::shared_ptr<const Scene> Data;
    std::shared_ptr<const PortableSceneFrame> Base;
    std::vector<DrawBounds> Dirty;
    int PanX=0,PanY=0;
    std::vector<std::vector<size_t>> RegionCommands;
    double BuildMs=0, DamageMs=0;

    bool HasDamageFor(const PortableSceneFrame* displayed) const {
        return displayed && Base.get() == displayed;
    }
};
using ScenePlan=std::shared_ptr<const PreparedScene>;
DrawBounds Whole(int width,int height);
float Area(DrawBounds rectangle);
std::vector<DrawBounds> Damage(const Scene& previous,const Scene& next,int width,int height);
std::vector<DrawBounds> GroupedDamage(const Scene& previous,const Scene& next,int width,int height);
ScenePlan BuildNativeScenePlan(std::shared_ptr<const PortableSceneFrame> frame,const ScenePlan& previous,bool grouped=false,
    const std::function<ScenePlan()>& displayedBase={},bool retainCameraLayer=false);
// Sample the immutable, displayed packet using the presenter's depth and alpha
// rules. nullopt asks the owner to use its regular CPU picking path.
std::optional<int16_t> PickDisplayedObject(const Scene& scene,int x,int y,int radius,int scale);
}
