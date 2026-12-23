/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.SimAntics.VMContext
#pragma once
#include <cstdint>
#include <array>
#include <vector>
#include <memory>
#include <optional>
#include "core/math.h"
#include "content/ContentManager.h"
#include "world/World.h"
#include "world/model/Blueprint.h"
#include "world/model/LotTilePos.h"
#include "world/model/Direction.h"
#include "simantics/VMPlacementResult.h"
#include "simantics/VMClock.h"
#include "simantics/VMArchitecture.h"
#include "simantics/model/VMRoomInfo.h"
#include "simantics/model/VMObjectQueries.h"
#include "simantics/model/VMSetToNextCache.h"
#include "simantics/engine/VMPrimitiveRegistration.h"
#include "common/TS1/TS1SpatialLighting.h"
#include "simantics/engine/VMTS1Hierarchy.h"

namespace FSO { namespace SimAntics {
class VM;
class VMEntity;
namespace Engine { class VMAmbientSound; }
namespace Entities { class VMMultitileGroup; }

class VMContext {
public:
    static bool UseWorld;
    FSO::LotView::Model::Blueprint* Blueprint = nullptr;         // owned by OwnedBlueprint when the activator created it
    std::unique_ptr<FSO::LotView::Model::Blueprint> OwnedBlueprint;
    std::unique_ptr<Model::VMObjectQueries> ObjectQueries;
    std::unique_ptr<FSO::SimAntics::VMClock> Clock;

    FSO::SimAntics::VMArchitecture* Architecture() const { return _Arch.get(); }
    /// Takes ownership; hooks WallsChanged like the C# property setter.
    void Architecture(std::unique_ptr<FSO::SimAntics::VMArchitecture> value);
    bool Ready() const { return (_Arch != nullptr); }

    FSO::LotView::World* World = nullptr;
    /// Indexed by opcode (0-255). Register with AddPrimitive.
    std::array<std::unique_ptr<Engine::VMPrimitiveRegistration>, 256> Primitives;
    std::shared_ptr<Engine::VMAmbientSound> Ambience;
    uint64_t RandomSeed = 0;
    // TS1 owner+ac: object dispatch has its own saved logical LCG state.
    // RandomSeed remains the shared state used outside that dispatch.
    uint64_t TS1SimulationRandomSeed = 0;
    int EnvironmentPeriod = -1;
    float OutdoorEnvironmentScore = 0;
    static uint64_t DebugSeed; // FIX(sims) QA: when non-zero, new VMs get repeatable seeds (host tools only)

    FSO::Content::GameGlobal* Globals = nullptr;
    std::unique_ptr<Model::VMSetToNextCache> SetToNextCache;
    std::vector<Model::VMRoomInfo> RoomInfo;
    std::vector<Model::VMEnvironmentRoom> EnvironmentRooms;
    std::vector<std::vector<uint32_t>> EnvironmentMaps;
    std::vector<std::unordered_map<int32_t, std::vector<std::pair<uint16_t, uint32_t>>>> EnvironmentTileRooms;
    bool EnvironmentObjectsDirty = true;
    uint64_t EnvironmentScoreRefreshes = 0, EnvironmentObjectPasses = 0;
    static bool IncrementalEnvironmentObjects;
    static bool UseIncrementalEnvironmentObjects();
    static bool EventEnvironmentObjects;
    // Native portable renderer: keep the per-room visual occupancy and
    // object lighting inputs synchronized with the existing object events.
    static bool PortableVisualEvents;
    static bool UsePortableVisualEvents();
    struct VisualEventTrace {
        uint64_t Collects=0, Rebuilds=0, CountInputs=0, GraphicsInputs=0, Fallbacks=0;
        uint64_t GridBuilds=0, GridReused=0;
    };
    static VisualEventTrace VisualEventsTrace;
    // Vita-only opt-in for avoiding redundant entity RTTI and family scans.
    static bool PortableCastAdmission;
    static bool UseEventEnvironmentObjects();
    // Invalidate inputs without changing when the game requests room scores.
    void MarkEnvironmentObject(int16_t objectId) noexcept;
    void InvalidateEnvironmentObjectInputs() noexcept;
    struct EnvironmentInputTrace {
        uint64_t Refreshes=0, Scans=0, RefreshTime=0, ScanTime=0;
        uint64_t Slots=0, Changed=0, Resets=0, Fallbacks=0, PeakBytes=0;
    };
    static EnvironmentInputTrace EnvironmentTrace;
    bool VisualLightingDirty = true;
    bool ObjectShadowsDirty = true;
    void PrepareObjectShadows();
    void InvalidateTS1LiveRoutes();
    int VisualLightingPeriod = -1;
    uint64_t VisualLightingRefreshes = 0;
    uint64_t VisualGeometryVersion = 1;
    // Renderer-owned original roof inputs. Relevant architecture/object edits
    // coalesce here; camera, time and unrelated actor ticks do not rebuild it.
    bool RoofAdmissionDirty = true;
    uint64_t RoofAdmissionPublishes = 0;
    uint64_t RoofAdmissionGeometryVersion = 0, RoofAdmissionHeightVersion = 0;
    std::vector<uint8_t> RoofGroundStairs;
    uint64_t VisualScoreVersion = 0;
    // Preview grips hide these sources from the renderer until the placement
    // is committed or cancelled. They remain present in the simulation.
    std::vector<VMEntity*> HeldLightSources;
    std::array<uint8_t, 2048> VisualOverhead{}; // original records survive ID reuse
    std::array<uint8_t, 2048> VisualRoomFlags{}; // last record outside/pool flags, including inactive IDs
    struct VisualActorRoom { int Room = -5; bool Human = false; };
    std::unordered_map<const VMEntity*, VisualActorRoom> VisualActorRooms;
    FSO::Common::TS1::SpatialPublisher SpatialLights;
    FSO::Common::TS1::SpatialRoomSchedule SpatialSchedule;
    std::vector<int16_t> SpatialCanonicalIds;
    std::array<std::vector<int16_t>, 2> SpatialTileHeads;
    // Original source-slot0 tile links are not physical Contained entries.
    std::unordered_map<int16_t, Engine::VMTS1HierarchyNode> TS1HierarchyNodes;
    bool TS1HierarchyPublication = false; // transient validated restore scope
    void TS1EnsureHierarchy(VMEntity* entity);
    VMEntity* TS1SourceSlot(const VMEntity* entity, int sourceIndex) const;
    const Engine::TS1SlotMetadata* TS1SourceSlotMetadata(const VMEntity* entity, int sourceSlot) const;
    size_t TS1SourceVectorExtent(const VMEntity* entity) const;
    VMEntity* TS1SourceParent(const VMEntity* entity) const;
    Engine::VMTS1RawPlacementLink TS1CaptureRawLink(const VMEntity* entity) const;
    Engine::VMTS1PhysicalPlacement TS1PhysicalRequest(const VMEntity* entity,
        VMEntity* parent, int physicalSlot) const;
    static Engine::VMTS1RawPlacementLink TS1NormalizePhysicalRequest(
        const Engine::VMTS1PhysicalPlacement& request);
    void TS1PublishRawLink(VMEntity* entity, const Engine::VMTS1RawPlacementLink& link);
    void TS1DetachRawLink(VMEntity* entity);
    void TS1RemovePlacement(VMEntity* entity);
    void TS1PreflightPhysicalPlacement(VMEntity* entity, const Engine::VMTS1PhysicalPlacement& request);
    // Original object/person virtual54 query for a contained destination.
    // Unlike structural preflight this checks gameplay admission, without
    // detaching, publishing or running placement callbacks.
    VMPlacementResult TS1QueryContainedPlacement(VMEntity* entity,
        const Engine::VMTS1PhysicalPlacement& request) const;
    void TS1CommitPhysicalPlacement(VMEntity* entity,
        const Engine::VMTS1PhysicalPlacement& request);
    Engine::VMTS1PhysicalPlacement TS1ResolvePhysicalPlacement(VMEntity* entity,
        bool normalizeOrphan = true) const;
    Engine::VMTS1HierarchyState TS1CaptureHierarchy() const;
    void TS1ValidateHierarchy(const Engine::VMTS1HierarchyState& state) const;
    void TS1PublishHierarchy(Engine::VMTS1HierarchyState&& state,
        bool preservePhysicalViews = false);
    struct SpatialPlacement { int Room = -5; bool Registered = false; };
    std::unordered_map<const VMEntity*, SpatialPlacement> SpatialPlacements;
    int SpatialPeriod = -1;
    bool SpatialSnapshotDirty = true;
    uint64_t SpatialCollectorPasses = 0, SpatialObjectVisits = 0;

    FSO::SimAntics::VM* VM = nullptr;

    explicit VMContext(FSO::LotView::World* world);
    VMContext(FSO::LotView::World* world, VMContext* oldContext);
    /// Private UI contexts need no mutation of the shared QA seed sequence.
    VMContext(FSO::LotView::World* world, VMContext* oldContext, bool consumeDebugSeed);
    ~VMContext();

    /// Returns a random number between 0 and less than the specified maximum.
    uint64_t NextRandom(uint64_t max);
    bool UsesDebugSeed() const { return _UsesDebugSeed; }
    void ReseedTS1RandomFromClock();

    FSO::LotView::Components::ObjectComponent* MakeObjectComponent(FSO::Content::GameObject* obj);
    bool IsUserOutOfBounds(const FSO::LotView::Model::LotTilePos& pos);
    void UpdateTSOBuildableArea();
    st::Rectangle GetTSOBuildableArea(int32_t lotSInfo);
    void RegeneratePortalInfo();
    void RefreshLighting(uint16_t room, bool commit);
    void RefreshRoomScore(uint16_t room);
    void RebuildEnvironmentGeometry(); // original logical map, independent of routing/graphics
    void RefreshEnvironmentScores();
    void PrepareVisualLighting(); // coalesced render preparation; never advances the VM
    void SetLightSourceHeld(VMEntity* entity, bool held);
    Common::TS1::VisualLighting BuildPictureVisualLighting(int period);
    void PrepareRoofGeometry();
    void InvalidateRoofObject(VMEntity* entity);
    void ObserveSpatialPeriod(); // clock event boundary; never advances the clock
    void FlushSpatialLighting();
    void RefreshSpatialObject(VMEntity* entity); // original F2/refresh1 -> F1
    void RefreshSpatialRoom(VMEntity* entity); // original refresh2
    void RemoveSpatialEntity(VMEntity* entity);
    void RemoveVisualActor(VMEntity* entity);
    void ObserveVisualActor(VMEntity* entity, bool removing = false); // actor tick cadence, not draw cadence
    int32_t GetEnvironmentRoomAt(const FSO::LotView::Model::LotTilePos& pos) const;
    float GetEnvironmentScore(const FSO::LotView::Model::LotTilePos& pos);
    void AddRoomPortal(VMEntity* obj, uint16_t room);
    // Derive exactly the edge AddRoomPortal would publish, without mutations.
    bool FindRoomPortal(VMEntity* obj, uint16_t room, Model::VMRoomPortal& edge);
    void RemoveRoomPortal(VMEntity* obj, uint16_t room);
    void RegisterObjectPos(VMEntity* obj);
    void UnregisterObjectPos(VMEntity* obj);
    bool SlopeVertexCheck(int32_t x, int32_t y); // TS1(sims): FreeSO
    bool CheckSlopeValid(const FSO::LotView::Model::LotTilePos& pos);
    bool CheckWallValid(const FSO::LotView::Model::LotTilePos& pos, const FSO::LotView::Model::WallTile& wall);
    bool CheckFloorValid(const FSO::LotView::Model::LotTilePos& pos, const FSO::LotView::Model::FloorTile& floor);
    VMSolidResult SolidToAvatars(const FSO::LotView::Model::LotTilePos& pos);
    bool IsOutOfBounds(const FSO::LotView::Model::LotTilePos& pos);
    VMPlacementResult GetAvatarPlace(VMEntity* target, const FSO::LotView::Model::LotTilePos& pos, FSO::LotView::Model::Direction dir);
    VMPlacementResult GetAvatarPlace(VMEntity* target, const FSO::LotView::Model::LotTilePos& pos, FSO::LotView::Model::Direction dir,
                                     bool allAvatarsSolid, const VMEntity* ignoredBlocker = nullptr);
    VMPlacementResult GetObjPlace(VMEntity* target, const FSO::LotView::Model::LotTilePos& pos, FSO::LotView::Model::Direction dir);
    VMPlacementResult GetObjPlace(VMEntity* target, const FSO::LotView::Model::LotTilePos& pos,
                                  FSO::LotView::Model::Direction dir, bool allowIntersectionScripts);
    uint16_t GetObjectRoom(VMEntity* obj);
    uint16_t GetRoomAt(const FSO::LotView::Model::LotTilePos& pos);
    int16_t GetRoomScore(uint16_t room);
    Entities::VMMultitileGroup* GhostCopyGroup(Entities::VMMultitileGroup* group);
    Entities::VMMultitileGroup* CreateObjectInstance(uint32_t GUID, const FSO::LotView::Model::LotTilePos& pos, FSO::LotView::Model::Direction direction, bool ghostImage, bool ts1);
    Entities::VMMultitileGroup* CreateObjectInstance(uint32_t GUID, const FSO::LotView::Model::LotTilePos& pos, FSO::LotView::Model::Direction direction, bool ts1);
    Entities::VMMultitileGroup* CreateObjectInstance(uint32_t GUID, const FSO::LotView::Model::LotTilePos& pos, FSO::LotView::Model::Direction direction, int16_t MainStackOBJ, int16_t MainParam, bool ghostImage, bool ts1);
    Entities::VMMultitileGroup* CreateTS1ScriptObjectInstance(uint32_t guid,
        const FSO::LotView::Model::LotTilePos& pos, int16_t facingObjectId);
    void RemoveObjectInstance(VMEntity* target);

    void AddPrimitive(std::unique_ptr<Engine::VMPrimitiveRegistration> primitive);
    void AddPrimitive(Engine::VMPrimitiveRegistration* primitive) { AddPrimitive(std::unique_ptr<Engine::VMPrimitiveRegistration>(primitive)); }

private:
    struct EnvironmentObjectCache;
    std::unique_ptr<EnvironmentObjectCache> EnvironmentCache;
    bool UpdateEnvironmentObjectsIncrementally();
    struct VisualCounts {
        std::array<int, 2048> People{};
        std::array<int, 2048> Lamps{};
    };
    struct VisualCountCache;
    std::unique_ptr<VisualCountCache> PortableVisualCounts;
    // One workspace per game-thread context. The initial render can visit
    // actors before collecting its own snapshot, on a 32 KiB ARM11 stack.
    std::unique_ptr<VisualCounts> VisualCountScratch;
    const VisualCounts& CollectVisualCounts(bool refreshGraphics = false);
    void ScanVisualCounts(VisualCounts& counts, bool refreshGraphics, bool verifyGraphics = false);
    std::vector<size_t> SpatialRoomIndices;
    bool _UsesDebugSeed = false;
    Entities::VMMultitileGroup* CreateObjectInstanceImpl(uint32_t guid,
        const FSO::LotView::Model::LotTilePos& pos, std::optional<FSO::LotView::Model::Direction> direction,
        int16_t mainStackObj, int16_t mainParam, bool ghostImage, bool ts1, int16_t facingObjectId);
    std::unique_ptr<FSO::SimAntics::VMArchitecture> _Arch;
    void WallsChanged(FSO::SimAntics::VMArchitecture* caller);
};

/// Registers the SimAntics primitive table (opcodes 0-67, see README.md) into a context.
/// Defined by primitives/VMPrimitiveTable.cpp; required by the complete engine.
/// There is no empty fallback: missing registration must fail at link time.
void RegisterDefaultPrimitives(VMContext* context);
void RegisterTS1ExpansionPrimitives(VMContext* context); // TS1(sims): primitives/VMTS1Primitives.cpp
}}
