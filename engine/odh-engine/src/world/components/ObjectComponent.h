/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.LotView.Components.ObjectComponent (World/components/ObjectComponent.cs)
//
// The C# properties DGRP / DynamicSpriteFlags(2) / Direction / Visible / Room push blueprint damage and
// invalidate the DGRPRenderer from their setters. The translated VM assigns the plain fields below instead,
// so Update() compares them with what the renderer last used and raises the same damage
// (OBJECT_GRAPHIC_CHANGE -> object moves to the dynamic layer) when something changed.
#pragma once
#include <cstdint>
#include <vector>
#include "core/math.h"
#include "world/components/EntityComponent.h"
#include "world/model/WallTile.h"
#include "world/utils/DGRPRenderer.h"
#include "simantics/_files_contract.h"

namespace FSO { namespace Content { class GameObject; } }
namespace FSO { namespace LotView { namespace Model { class Blueprint; } } }

namespace FSO { namespace LotView {

enum class WorldObjectRenderLayer { STATIC, DYNAMIC };

class WorldObjectRenderInfo {
public:
    WorldObjectRenderLayer Layer = WorldObjectRenderLayer::STATIC;
    bool Composited = false; // complete visible bounds belong to a resolved cached group
};

namespace Components {

class ObjectComponent : public EntityComponent {
public:
    explicit ObjectComponent(FSO::Content::GameObject* obj);

    FSO::Content::GameObject* Obj;

    /// The DGRP currently shown (written by VMGameObject::RefreshGraphic).
    FSO::Files::Formats::IFF::Chunks::DGRP* DGRP = nullptr;
    WorldObjectRenderInfo renderInfo;
    FSO::LotView::Model::Blueprint* blueprint = nullptr;
    int32_t DynamicCounter = 0; //how long this sprite has been dynamic without changing sprite
    std::vector<FSO::Files::Formats::IFF::Chunks::SLOTItem*> ContainerSlots;

    bool HideForCutaway = false;
    bool WallOpening = false;
    bool ForceDynamic = false; // C# property also ORs Headline != null, see GetForceDynamic()
    FSO::LotView::Model::WallSegments AdjacentWall = (FSO::LotView::Model::WallSegments)0;

    uint64_t DynamicSpriteFlags = 0;
    uint64_t DynamicSpriteFlags2 = 0;

    bool GetForceDynamic() const { return ForceDynamic || Headline != nullptr; }

    st::Rectangle Bounding() const { return dgrp.Bounding; }

    bool CutawayHidden() const { return _CutawayHidden; }
    void CutawayHidden(bool value);

    float PreferredDrawOrder() override { return 2000.0f + (this->Position.X + this->Position.Y); }

    std::optional<st::Vector3> GetLookTarget() override;

    st::Vector3 GetSLOTPosition(int32_t slot) override;

    void OnRotationChanged(WorldState& world) override;
    void OnZoomChanged(WorldState& world) override;
    void OnScrollChanged(WorldState& world) override;

    // Buy-mode ghost feedback only; never saved or applied to the real object.
    void SetPlacementRejected(bool rejected);
    void SetPlacementPreviewHidden(bool hidden);
    // A separate lot overlay can draw an object that remains visible to the VM.
    bool DrawnByLotOverlay = false;
    bool VisibleForRendering() const { return Visible && !_PlacementPreviewHidden && !DrawnByLotOverlay; }
    bool PlacementRejected() const { return dgrp.PlacementRejected; }
    bool AuthoredTS1Object = false;
    // Reads the sprite validated for the current view by ValidateSprite.
    bool PreparedSpriteHasPartialAlpha() const { return dgrp.HasPartialAlpha(); }

#if defined(__vita__) || defined(ODH_TEST_PORTABLE_PICK_BOUNDS)
    bool PreparePick(WorldState& world, st::Vector2 origin, float x, float y, int radius) {
        // Keep animation, position and damage invalidation even on a miss.
        SyncRenderer();
        if (!dgrp.MayCoverPick(world, origin, x, y, radius)) return false;
        dgrp.ValidateSprite(world);
        return true;
    }
#endif
    void ValidateSprite(WorldState& world, const st::Vector3* position = nullptr);
    // World::PreDraw calls Update before the portable snapshot is captured.
    // That update has already resolved container/slot placement for this view.
    st::Vector3 PreparedDrawPosition() { return HasLast ? LastPosition : DrawPosition(); }
    st::Vector2 GetScreenPos(WorldState& world);

    void Update(WorldState& world) override;
    void Draw(WorldState& world) override;
    bool CaptureRaw(WorldState& world,std::vector<PortableRawSprite>& output);
    bool CaptureRawInstance(WorldState& world,PortableRawObjectInstance& output);

    static const st::Vector2 PosCenterOffsets[3];

private:
    Utils::DGRPRenderer dgrp;
    bool _CutawayHidden = false;
    bool _PlacementPreviewHidden = false;

    // what the DGRPRenderer was last built from (stands in for the C# property setters)
    FSO::Files::Formats::IFF::Chunks::DGRP* LastDGRP = nullptr;
    uint64_t LastFlags = 0, LastFlags2 = 0;
    FSO::LotView::Model::Direction LastDirection = FSO::LotView::Model::Direction::NORTH;
    bool LastVisible = true;
    uint16_t LastRoom = 0;
    st::Vector3 LastPosition;
    bool HasLast = false;

    void SyncRenderer(const st::Vector3* position = nullptr);
    void SignalGraphicChange();
    float RadianDirection() const;
};

}}}
