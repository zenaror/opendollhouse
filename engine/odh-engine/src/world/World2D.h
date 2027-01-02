/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.LotView.World2D (World/World2D.cs) — handles rendering the 2D world.
//
// Same layering as FreeSims: three static layers (terrain+floors, walls+roof, static objects) are rendered into
// off-screen colour+depth buffers ("scroll buffers", viewport + SCROLL_BUFFER pixels, re-rendered only when
// damaged) and dynamic objects (moved/animated in the last 120 frames) are drawn on top through the z-buffer every
// frame. Overlapping translucent groups are instead composed together in
// authored order and retained until their visual inputs or background change.
// FSO_CPP (3DS performance):
//  * The depth in the layers is absolute world depth, so scrolling shifts the cached pixels and only the strip that
//    scrolled into view is rendered (clipped), instead of re-rendering every layer when the view leaves the buffer
//    (C# re-rendered all layers every SCROLL_BUFFER pixels). The buffer origin moves in steps of SCROLL_BUFFER/4.
//  * The three layers are merged (depth tested, as drawSimpleRestoreDepth) into one Composite buffer whenever one of
//    them changes; a frame starts with a plain row copy of the composite (colour + depth) instead of clearing the
//    target and depth-testing three full-screen layers.
//  * The C# sprite-list caches (StaticWallCache/...) are not kept: a redraw re-runs the component.
#pragma once
#include "common/TS1/TS1RoofLighting.h"
#include "common/TS1/TS1ObjectShadowMask.h"
#include <cstdint>
#include <vector>
#include <unordered_map>
#include <array>
#include <memory>
#include <optional>
#include "core/math.h"
#include "world/Framebuffer.h"
#include "common/TS1/TS1VisualLighting.h"
#include "world/utils/TS1LightMap.h"

namespace FSO { namespace LotView {

class WorldState;
class MosaicDepth;
namespace Model { class Blueprint; }
class WorldComponent;
namespace Components { class ObjectComponent; }

class ScrollBuffer {
public:
    Framebuffer Buffer;    // C# Pixel + Depth textures
    st::Vector2 PxOffset;
    st::Vector3 WorldPosition;
    bool Valid = false;
};

class World2D {
public:
    static const int32_t NUM_2D_BUFFERS = 12;
    /// resolution to add to render size for scroll reasons (C# 512; smaller saves memory on the 3DS)
    int32_t SCROLL_BUFFER = 512;
    /// colour of pixels nothing is drawn on (World.ClearColor)
    uint32_t ClearColor = Framebuffer::Pack(0, 0, 0, 255);

    void Init(FSO::LotView::Model::Blueprint* blueprint) {
        this->Blueprint = blueprint;
        FrameObjects.clear(); PreviousObjects.clear(); HaveObjectView = false;
        ResolveTiles.clear(); ResolveRegions.clear(); ResolveAllObjects = false;
        RenderVisualEnabled = false;
        RenderTerrainPeriod = RenderTerrainDetail = -1;
        TerrainWorldView = {};
        RenderSpatialGeneration = RenderIntensityGeneration = RenderMaskGeneration = 0;
        PreviousSpatialTones.clear();PreviousSpatialIntensities.clear();
        HaveSpatialSources = RenderSpatialEnabled = false;
        SpatialMasks.Reset();
        ShadowMasks.reset();
        ShadowZoom = 0;
        ShadowRevision = 0;
        RenderShadows = false;
        TrackTerrainShadowReceivers = false;
        Invalidate();
    }

#if defined(ODH_VITA_TERRAIN_STRIPS)
    bool WarmLightMasks(const std::string& root) { return SpatialMasks.WarmZooms(root); }
#endif
    /// Prep work before screen is painted
    void PreDraw(WorldState& state);
    /// Paint to screen. Fills the whole target (composite copy) and draws the dynamic objects.
    void Draw(WorldState& state, Framebuffer& target, bool retain = false);
    void Draw(WorldState& state, Framebuffer& target, bool retain, MosaicDepth* capture);
    // Screen pixels painted over the static composite, with exclusive upper bounds.
    void MarkDynamic(int x0, int y0, int x1, int y1);

    st::Vector2 GetScrollIncrement(const st::Vector2& pxOffset, WorldState& state);
    /// Forget every cached layer (next PreDraw renders everything).
    void Invalidate();
    void ReleaseSoftwareLayers();

    /// Statistics for tools.
    int32_t StaticRedraws = 0;   // full layer renders
    int32_t StripRedraws = 0;    // partial (scrolled-in strip) layer renders
    int32_t DirtyRedraws = 0;    // partial object layer renders (an object changed layer / was removed)
    int32_t PrelitReplays = 0;   // mixed-domain clips replayed when their cache changes
    int32_t CompositeReplays = 0; // ambiguous coverage rebuilt against final depth
    int64_t CompositeReplayPixels = 0;
    int32_t TerrainPanRedraws = 0; // floor rectangles affected by the source viewport
    int64_t TerrainPanPixels = 0;
    int64_t StripPixels = 0;     // pixels of those partial renders

private:
    FSO::LotView::Model::Blueprint* Blueprint = nullptr;
    ScrollBuffer StaticObjects;
    ScrollBuffer StaticFloor;
    ScrollBuffer StaticWall;
    Framebuffer Composite;
    uint64_t PortableTextureGeneration = 0;
    // An exact prefix of the original replay, either terrain/floor or the
    // full architecture before objects. Both modes share one bounded cache.
    std::vector<uint32_t> ReplayFloorColor;
    std::vector<float> ReplayFloorDepth;
    std::vector<st::Point> ReplayPrefixRows; // one conservative valid interval per row
    bool ReplayFloorEnabled = false, ReplayArchitectureEnabled = false, ReplayPartialEnabled = false;
    bool LocalResolveTopology = false;
    bool RetainWorldDamage = false;
    bool RetainFloorCommands = false;
    bool ReplayPrefixWithCoverage = false;
    bool ReplayFloorValid = false, ReplayPrefixIncludesWalls = false;
    bool UseReplayFloor() const;
    bool UseReplayArchitecture() const;
    bool UseReplayPartial() const;
    bool CompositeValid = false;
    uint32_t RenderClearColor = 0;
    bool FullCompositeDamage = false; // partial mask-allocation fallback promoted its layer
    bool RetainSpatialDamage=false;
    std::vector<uint8_t> PreviousSpatialTones,PreviousSpatialIntensities;
    bool SpatialRetentionEnabled() const;
    static std::optional<st::Rectangle> ChangedSpatialBounds(const Framebuffer& layer,
        const std::vector<uint8_t>& oldTones,const std::vector<uint8_t>& oldIntensities,
        const FSO::Common::TS1::VisualLighting& current);
    const Framebuffer* RetainedTarget = nullptr;
    st::Point RetainedOffset;
    std::vector<st::Point> RestoreRows; // left/right limits of last frame's dynamic pixels
    st::Vector2 Origin;          // world pixel of buffer pixel (0,0), shared by all layers + composite
    bool HaveOrigin = false;
    int32_t TicksSinceLight = 0;
    uint64_t LastTerrainSelectionRevision = 0;
    bool LastDrawRoofs = false;
    FSO::Common::TS1::RoofLightingInput RenderRoofLighting;
    uint64_t RenderRoofGeneration = 0;
    std::vector<uint32_t> LastRoomColors;
    std::vector<uint32_t> RenderRoomColors;
    uint32_t RenderOutside = 0;
    bool RenderLighting = true;
    const FSO::Common::TS1::VisualLighting* VisualLight = nullptr;
    uint64_t RenderVisualGeneration = 0, RenderVisualGeometry = 0;
    bool RenderVisualEnabled = false;
    int RenderTerrainPeriod = -1, RenderTerrainDetail = -1;
    bool RenderPondAntialiasing = false;
    bool RenderOpaqueObjects = false;
    st::Rectangle TerrainWorldView; // last physical viewport in world pixels, independent of cache origin
    Utils::TS1LightMap SpatialMasks;
    uint64_t RenderSpatialGeneration = 0, RenderIntensityGeneration = 0, RenderMaskGeneration = 0;
    bool HaveSpatialSources = false, RenderSpatialEnabled = false;
    std::unique_ptr<FSO::Common::TS1::ObjectShadowMaskCache> ShadowMasks;
    int ShadowZoom = 0;
    uint64_t ShadowRevision = 0;
    bool RenderShadows = false;
    bool TrackTerrainShadowReceivers = false;
    bool PrepareObjectShadowMasks(int zoom);
    void ApplyObjectShadows(const st::Rectangle& rect, WorldState& state);
    /// world-pixel bounds of every object painted into the static object layer (keys may be deleted components:
    /// never dereferenced, only looked up)
    std::unordered_map<const WorldComponent*, st::Rectangle> StaticBounds;
    static st::Rectangle ObjectScreenBounds(Components::ObjectComponent* obj, WorldState& state,
                                            const st::Vector3* position = nullptr);
    void TakeStaticBounds(WorldComponent* comp, std::vector<st::Rectangle>& dirty, bool& fallback);

    enum Layer { FLOOR = 0, WALL = 1, OBJECTS = 2 };
    ScrollBuffer& LayerBuffer(int layer) { return layer == FLOOR ? StaticFloor : (layer == WALL ? StaticWall : StaticObjects); }
    /// Renders a layer into its buffer; clip == nullptr: whole buffer (cleared first), else only that rect.
    void RenderLayer(int layer, WorldState& state, const st::Rectangle* clip, bool preserveSpatial=false);
    /// Merges layers and resolves ambiguous coverage inside rect (buffer coordinates).
    void BuildComposite(const st::Rectangle& rect, WorldState& state, bool directReplay=false);
    void ResolveComposite(const st::Rectangle& rect, WorldState& state);
    void CaptureMosaicDepth(WorldState& state, Framebuffer& target, MosaicDepth& capture, st::Point offset);
    struct ObjectView {
        Components::ObjectComponent* Object = nullptr;
        const void* Graphic = nullptr;
        const void* Definition = nullptr;
        st::Vector3 Position;
        st::Rectangle Bounds;
        uint64_t Flags = 0, Flags2 = 0;
        int64_t Identity = 0;
        int ObjectID = 0, Room = 0, Level = 0, Direction = 0;
        bool Visible = false, Hidden = false, Rejected = false, Partial = false, Eligible = false;
        bool Resolved = false; // previous group membership, not part of the visual key
        bool Changed = false;
        bool SameInputs(const ObjectView& other) const;
        bool operator==(const ObjectView& other) const;
    };
    std::vector<ObjectView> FrameObjects, PreviousObjects;
    std::array<uint64_t,16> FrameView{}, PreviousView{};
    std::vector<uint8_t> ResolveTiles;
    std::vector<st::Rectangle> ResolveRegions;
    bool HaveObjectView = false, ObjectViewFallback = false, ResolveAllObjects = false;
    bool PreviousPreparedObjectView = false;
    bool CaptureObjects(WorldState& state, bool& memberChanged,bool preparedBoundsValid=false);
#if defined(ODH_VITA_TERRAIN_STRIPS)
    std::vector<st::Rectangle> RepaintPortableTerrainPan(WorldState& state, st::Point shift);
    bool WorldDitherTerrain = false;
#endif
    void CapturePortableFrame(WorldState& state,bool commandsChanged,bool terrainChanged,bool textureChanged
#if defined(ODH_VITA_TERRAIN_STRIPS)
    , st::Point terrainPan, bool reuseTerrain, bool panOnly
#endif
    );
    bool PrepareResolvedGroups(bool& memberChanged, st::Rectangle* coverageDamage = nullptr,
                               std::vector<st::Rectangle>* coverageParts = nullptr);
    static void ShiftBuffer(Framebuffer& fb, int32_t sx, int32_t sy);
    void MergeLayer(const Framebuffer& src, Framebuffer& dst, const st::Rectangle& rect) const;
    const st::Color* AmbientLight = nullptr; // Blueprint.RoomColors at composite time
    st::Color OutsideLight;
    uint32_t LastOutside = 0;
    /// FSO_CPP: the cut the wall layer was last rendered with (Blueprint.Cutaway), to redraw only the walls whose cut
    /// changed (the cursor cutaway changes a few tiles at a time; C# re-rendered the whole layer).
    std::vector<bool> LastCut;
    int32_t LastCutLevel = -1;
    bool LastDynamicCutaway = false;
    bool CutDirtyRect(WorldState& state, st::Rectangle& out);
    st::Vector2 GetBufferOrigin(const st::Vector2& pxOffset) const;
};

}}
