/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#if defined(__vita__)
#include <array>
#include <cstdint>
#include <psp2/kernel/processmgr.h>

namespace FSO::Common::VitaLotTrace {

// The SDL Vita performance counter uses the same microsecond clock.
inline std::uint64_t Now() { return sceKernelGetProcessTimeWide(); }

struct LayerRebuild {
    std::uint64_t Time = 0;
    std::uint64_t Pixels = 0;
    unsigned Calls = 0;
};

struct WorldPreDrawSample {
    std::uint64_t ObjectUpdates = 0;
    std::uint64_t World2D = 0;
    std::uint64_t BeforeLayers = 0;
    std::uint64_t Composite = 0;
    std::uint64_t Merge = 0, Replay = 0, Shadows = 0, ReplayPixels = 0;
    unsigned Replays = 0;
    std::uint64_t DirectReplayPixels = 0;
    unsigned DirectReplays = 0;
    std::uint64_t ReadBytes = 0;
    std::uint64_t Reads = 0;
    std::uint64_t Opens = 0;
    std::uint64_t Seeks = 0;
    std::uint64_t OpenTime = 0, ReadTime = 0, SeekTime = 0;
    std::uint64_t SpriteReads = 0, Sprite2Reads = 0, SpriteHits = 0, SpriteHitBytes = 0;
    std::uint64_t SpriteCacheBytes = 0;
    std::array<LayerRebuild, 3> Full{}, Partial{};
    unsigned ZoomChanges = 0, RotationChanges = 0, ScrollChanges = 0;
    unsigned NativeStaticTransitions = 0;
    std::uint32_t DamageMask = 0, InvalidationMask = 0;
    int Zoom = 0, Width = 0, Height = 0;
};

struct Sample {
    std::uint64_t OwnerTotal = 0;
    std::uint64_t OwnerMax = 0;
    std::uint64_t ArchitectureTotal = 0;
    std::uint64_t EntityMax = 0;
    std::uint64_t EntityOperationTotal = 0, EntityOperationMax = 0, EntityOperationCalls = 0;
    unsigned EntityOperationId = 0;
    std::uint64_t CameraCut = 0;
    std::uint64_t WorldPrepare = 0;
    std::uint64_t WorldDraw = 0;
    std::uint64_t WorldPreDraw = 0;
    std::uint64_t WorldRaster = 0;
    std::uint64_t AvatarDraw = 0, AvatarGeometry = 0, AvatarLighting = 0, AvatarRaster = 0;
    std::uint64_t AvatarTriangles = 0, AvatarPixels = 0;
    unsigned Avatars = 0;
    WorldPreDrawSample PreDraw;
    std::uint32_t EntityGuid = 0;
    std::int16_t EntityId = 0;
    unsigned OwnerPasses = 0;
};

// All producers run on the main thread. The host clears this before App::Frame
// and publishes a copy after the measured work. No I/O in the engine probes.
inline bool Enabled = false;
inline bool SlowEntityProbe = false;
inline bool PreparedMapPicking = false;
inline bool MapHouseRegion = false;
inline bool MapHoverSurface = false;
inline bool MapToolbarSurface = false;
inline bool MapPrimeText = false;
inline bool GroupedSpriteWarm = false;
inline bool VisualLut = false;
inline bool RetainedSpatial = false;
inline bool DirectResolve = false;
inline bool LocalResolveTopology = false;
inline bool RetainWorldDamage = false;
inline bool RetainFloorCommands = false;
inline bool AvatarNeon = false, AvatarNeonCheck = false, AvatarBounds = false;
inline std::uint64_t AvatarBoundsCulled = 0;
inline std::uint64_t AvatarNeonCompared = 0, AvatarNeonMismatches = 0;
inline Sample Current;

// Separate opt-in profiler for public lots. Root scopes exclude time already
// attributed to a primitive (including synchronous nested simulation calls).
struct VmOperation {
    std::uint64_t Total = 0, Max = 0, Calls = 0;
};
inline bool VmOperationsEnabled = false;
inline constexpr unsigned RoutingOperation = 256, SubroutineOperation = 257;
inline std::array<VmOperation, 258> VmOperations{};
inline thread_local bool VmOperationActive = false;
struct VmEntityLedger {
    std::uint64_t Total = 0, Max = 0, Calls = 0;
    unsigned Id = 0;
};
inline thread_local VmEntityLedger* VmCurrentEntity = nullptr;
class VmEntityScope {
public:
    VmEntityScope() {
        if(VmOperationsEnabled){previous_=VmCurrentEntity;VmCurrentEntity=&Ledger;active_=true;}
    }
    ~VmEntityScope() { if(active_) VmCurrentEntity=previous_; }
    VmEntityScope(const VmEntityScope&)=delete;
    VmEntityScope& operator=(const VmEntityScope&)=delete;
    VmEntityLedger Ledger;
private:
    VmEntityLedger* previous_=nullptr;
    bool active_=false;
};

class VmOperationScope {
public:
    explicit VmOperationScope(unsigned operation) : operation_(operation),
        active_(VmOperationsEnabled && !VmOperationActive) {
        if (active_) { VmOperationActive = true; start_ = Now(); }
    }
    ~VmOperationScope() {
        if (!active_) return;
        const auto elapsed = Now() - start_;
        auto& record = VmOperations[operation_];
        record.Total += elapsed;
        if (elapsed > record.Max) record.Max = elapsed;
        ++record.Calls;
        if(VmCurrentEntity){
            VmCurrentEntity->Total+=elapsed;
            ++VmCurrentEntity->Calls;
            if(elapsed>VmCurrentEntity->Max){
                VmCurrentEntity->Max=elapsed;
                VmCurrentEntity->Id=operation_;
            }
        }

        VmOperationActive = false;
    }
    VmOperationScope(const VmOperationScope&) = delete;
    VmOperationScope& operator=(const VmOperationScope&) = delete;
private:
    unsigned operation_;
    bool active_;
    std::uint64_t start_ = 0;
};

// Breakdown of opcode 14. Nested searches are included in the enclosing
// check time, never counted twice. This diagnostic shares the opcode marker.
struct FunctionalSearch {
    std::uint64_t Calls = 0, Total = 0, Max = 0;
    std::uint64_t Candidates = 0, Eligible = 0, CheckCalls = 0, CheckTime = 0;
    std::uint64_t InUseCalls = 0, InUseTime = 0;
    unsigned Flags = 0;
};
inline std::array<FunctionalSearch, 30> FunctionalSearches{};
inline thread_local bool FunctionalSearchActive = false;
class FunctionalSearchScope {
public:
    FunctionalSearchScope(unsigned function, unsigned flags, bool unfiltered) {
        if (VmOperationsEnabled && !FunctionalSearchActive && function < 15) {
            record_ = &FunctionalSearches[function + (unfiltered ? 15 : 0)];
            FunctionalSearchActive = true;
            ++record_->Calls;
            record_->Flags |= flags;
            start_ = Now();
        }
    }
    ~FunctionalSearchScope() {
        if (!record_) return;
        const auto elapsed = Now() - start_;
        record_->Total += elapsed;
        if (elapsed > record_->Max) record_->Max = elapsed;
        FunctionalSearchActive = false;
    }
    void Candidate() { if (record_) ++record_->Candidates; }
    void Eligible() { if (record_) ++record_->Eligible; }
    std::uint64_t BeginCheck() { if (!record_) return 0; ++record_->CheckCalls; return Now(); }
    void EndCheck(std::uint64_t start) { if (record_) record_->CheckTime += Now() - start; }
    std::uint64_t BeginInUse() { if (!record_) return 0; ++record_->InUseCalls; return Now(); }
    void EndInUse(std::uint64_t start) { if (record_) record_->InUseTime += Now() - start; }
    FunctionalSearchScope(const FunctionalSearchScope&) = delete;
    FunctionalSearchScope& operator=(const FunctionalSearchScope&) = delete;
private:
    FunctionalSearch* record_ = nullptr;
    std::uint64_t start_ = 0;
};

struct MapFrame {
    std::uint64_t Pick = 0, Draw = 0, Copy = 0, HitLookup = 0;
    unsigned HitCalls = 0, HouseRedraws = 0, PopupDraws = 0, PopupHits = 0;
    unsigned ToolbarPasses = 0, ToolbarHits = 0;
    std::uint64_t HouseRedraw = 0, HouseRegionPixels = 0, PopupDraw = 0, ToolbarDraw = 0;
    bool Measured = false, HoverChanged = false, Selected = false;
};
inline MapFrame Map;
inline thread_local WorldPreDrawSample* WorldFileOperations = nullptr;

class WorldFileScope {
public:
    WorldFileScope() : active_(Enabled), previous_(active_ ? WorldFileOperations : nullptr) {
        if (active_) WorldFileOperations = &Current.PreDraw;
    }
    ~WorldFileScope() { if (active_) WorldFileOperations = previous_; }
    WorldFileScope(const WorldFileScope&) = delete;
    WorldFileScope& operator=(const WorldFileScope&) = delete;

private:
    bool active_;
    WorldPreDrawSample* previous_;
};

class PhaseTimer {
public:
    explicit PhaseTimer(std::uint64_t& elapsed) : elapsed_(elapsed), active_(Enabled),
        start_(active_ ? Now() : 0) {}
    ~PhaseTimer() { if (active_) elapsed_ += Now() - start_; }
    PhaseTimer(const PhaseTimer&) = delete;
    PhaseTimer& operator=(const PhaseTimer&) = delete;

private:
    std::uint64_t& elapsed_;
    bool active_;
    std::uint64_t start_;
};

struct CanvasWindow {
    std::uint64_t Total = 0;
    std::uint64_t Transfer = 0;
    std::uint64_t Mirror = 0;
    std::uint64_t Bytes = 0;
    unsigned Calls = 0;
    unsigned NoOps = 0;
    unsigned Regions = 0;
};

// Loading callbacks can upload without completing a game frame, so the
// periodic presentation report owns this window rather than App::Frame.
inline CanvasWindow Canvas;

}
#endif
