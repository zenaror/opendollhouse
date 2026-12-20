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
    std::uint64_t ReadBytes = 0;
    std::uint64_t Reads = 0;
    std::uint64_t Opens = 0;
    std::uint64_t Seeks = 0;
    std::uint64_t OpenTime = 0, ReadTime = 0, SeekTime = 0;
    std::uint64_t SpriteReads = 0, Sprite2Reads = 0, SpriteHits = 0, SpriteHitBytes = 0;
    std::uint64_t SpriteCacheBytes = 0;
    std::array<LayerRebuild, 3> Full{}, Partial{};
    unsigned ZoomChanges = 0, RotationChanges = 0, ScrollChanges = 0;
    int Zoom = 0, Width = 0, Height = 0;
};

struct Sample {
    std::uint64_t OwnerTotal = 0;
    std::uint64_t OwnerMax = 0;
    std::uint64_t ArchitectureTotal = 0;
    std::uint64_t EntityMax = 0;
    std::uint64_t CameraCut = 0;
    std::uint64_t WorldPrepare = 0;
    std::uint64_t WorldDraw = 0;
    std::uint64_t WorldPreDraw = 0;
    std::uint64_t WorldRaster = 0;
    WorldPreDrawSample PreDraw;
    std::uint32_t EntityGuid = 0;
    std::int16_t EntityId = 0;
    unsigned OwnerPasses = 0;
};

// All producers run on the main thread. The host clears this before App::Frame
// and publishes a copy after the measured work. No I/O in the engine probes.
inline bool Enabled = false;
inline Sample Current;

struct MapFrame {
    std::uint64_t Pick = 0, Draw = 0, Copy = 0;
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
