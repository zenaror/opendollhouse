/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — the playable game shell shared by the 3DS build (src/platform/3ds/main.cpp) and the host
// simulator (src/tools/sim3ds_host.cpp). Platform code only feeds AppInput + elapsed time and shows the two
// canvases: Top (400x240, the lot) and Bottom (320x240, the touch UI).
//
// Screens: the front end (src/app/front: EA intro, loading screen, neighbourhood, Create-A-Sim; see
// front/FrontEnd.h) -> loading the lot -> the lot (LotScreen: live / buy / build / options) -> back to the
// neighbourhood (front/AppFlow.cpp: the options panel's Neighborhood / Save / Quit and their dialogs).
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "app/Canvas.h"
#include "app/FramePresentation.h"
#include "app/Input.h"
#include "app/LotSession.h"
#include "files/FilePool.h"
#include "app/PieMenu.h"
#include "app/UIStrings.h"
#include "app/LotScreen.h"
#include "app/build/UIBuildMode.h"
#include "app/ui/UICheatConsole.h"
#include "common/TS1/TS1DispatchCadence.h"
#include "world/PortablePose.h"

namespace simapp { namespace front { class FrontEnd; class FrontDialog; class SimDialogView; class SaveOverlay; } }

namespace FSO { namespace SimAntics { class VMEntity; } }
namespace FSO { namespace LotView { struct PortableSceneFrame; } }
namespace simaudio { enum class MusicMode : int; }
namespace odh_host { struct NeighborhoodAtlasFrame; }

namespace simapp {

class App {
public:
    static const int TOP_W = 400, TOP_H = 240, BOT_W = 320, BOT_H = 240;

    struct Config {
        bool Desktop = false;
        bool PortableControls = false; // Single-screen touch or controller hosts.
        bool HostFocusEvents = false; // Host reports focus whenever its process can run.
        bool HalfResolutionLot = false; // authored smaller sprites for a single-screen handheld
        uint8_t LanguageCode = 1;      // TS1 STR language; fixed before loading localized resources
        int DesktopWidth = 800, DesktopHeight = 600;
        int DesktopLotWidth = 0, DesktopLotHeight = 0; // optional independent gameplay canvas
        std::string DataRoot;          // the install tree: <DataRoot>/GameData, <DataRoot>/UserData
        std::string CacheDir;          // writable (objects.cache)
        std::string ResourcePatchRoot; // optional application/user TS1 PIFF directory; never a reference checkout dependency
        int ScrollBuffer = 64;         // World2D static layer margin (px); 3 layers x (400+sb)x(240+sb)x8 bytes
        double VMBudgetMs = 0;         // max ms of VM work per frame (0 = unlimited, deterministic host runs)
        bool PortableFramePacing = false;
        // The host may request a yield only after a complete TS1 owner visit.
        std::function<bool(double)> PortableOwnerDeadlineReached;
#if defined(__vita__)
        bool PublishResumedTick = false;
#endif
        bool PortableSimulationDebt = false; // limit catch-up work and slow simulation during overload.
        bool PortableGpuWorld = false;
        bool PortablePoseBudget = false;
        bool PortableOffscreenModel = false; // sample offscreen visual models on demand and periodically
        FSO::LotView::PortablePoseBatch PortablePoses;
        bool PortableAvatarReadModel = false;
        bool PortablePreparedObjects = false;
        bool PortableSpriteGroups = false;
        bool PortableNativeStaticRoles = false;
#if defined(__vita__)
        bool PortableReuseTerrainOnRoomLight = false;
#endif
        bool PortableSurfaceLighting = false;
        bool PortableRawObjects = false;
        bool PortableRawInstances = false;
        bool PortableSnapshotVersions = false;
        bool PortableNativeCensor = false;
        bool PortableTravelLoadingVariants = false;
        bool PortableDeferredSimulation = false; // Host owns scheduling of a stable Life snapshot.
        double PortableSimulationBatchMs = 0; // Explicit batch budget for the separate simulation owner.
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        // The private ledger observes the game owner only, never the presenter.
        std::function<void(LotSession&)> CompletedTick;
        // Start time, followed by the three exclusive phase durations in ms.
        std::function<void(double, double, double, double)> CompletedBatch;
#endif
        std::function<bool(std::shared_ptr<const FSO::LotView::PortableSceneFrame>)> WarmPortableGpu;
        std::function<void()> ReleasePortableGpu;
        std::function<void(LotSession&)> PreparePortableLotView;
        std::function<void(LotSession&)> FinalizePortableLotView;
        bool PortableWarmFinalEntry = false;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        bool PortableArrivalSetup = false;
#endif
        std::function<void(LotSession&)> PreparePortableLotResources;
        std::function<void(LotSession&)> PreparePortableSceneResources;
        std::function<double()> NowMs; // monotonic clock (for the budget and stats)
        bool ShowStats = false;        // frame timings on the top screen
        int ThumbInterval = 1;         // refresh the touch-screen copy of the lot every N frames (3DS: 2)
        std::string SaveRoot;          // writable save area (default <DataRoot>/Saves: UserData, UserData2... copies)
        bool SkipIntro = false;        // no EA intro (host scripts)
        // Start platform audio only after the first game artwork is visible.
        std::function<void(bool loading, int musicVolume)> InitAudio;
        // TS1(sims): loading diagnostics (front/AppFlow.cpp InstallLoadHooks)
        bool LogSteps = false;                 // print a timestamped line per loading step (3DS: log.txt, flushed)
        std::function<std::string()> MemInfo;  // platform memory summary for those lines ("heap 12.3 MB free ...")
        std::function<double()> CpuMs;         // host: process CPU time (the 3DS estimate of each step); empty on the 3DS
        LotSession::OpenProbe LotOpenProbe = nullptr; // fixed-size platform diagnostics; called on the game thread
        void (*SaveProbe)(int house, bool saved, std::string_view error) noexcept = nullptr;
    };

    enum class Mode { Boot, Front, Loading, Live, Error, LotLoadNotice };

    App();
    ~App();
    /// Starts the front end (fast); the content boots behind its loading screen.
    bool Init(const Config& cfg);
    /// One frame: input -> simulation -> both canvases.
    void Frame(const AppInput& in, double dtMs);
    // The host may advance the simulation after publishing a frozen Life frame.
    // It must have exclusive App ownership until the advance has completed.
    // Capture a passive Life frame before its owner advances the VM.
    enum class PortableCapture { Drawn, Suppressed };
    PortableCapture CapturePortableSimulationFrame(const AppInput& in, double dtMs,
                                                    bool suppressIncomplete = false,
                                                    bool allowCameraStick = false);
    bool CanContinuePortableSimulation() const;
    bool HasDeferredSimulation() const { return _DeferredSimulationMs.has_value(); }
    void RunDeferredSimulation(bool yieldAtDeadline = false);
    void CompleteDeferredSimulation();
    void SetHostFocused(bool focused) { _HostFocused = focused; }
    void SetHostFocusEventsAvailable(bool available);
    void SetHostSurfaceAvailable(bool available) { _HostSurfaceAvailable = available; }
    bool HostPausesSimulation() const;

    Canvas Top, Bottom;
    const Canvas& DesktopCanvas() const { return Top; }
    // Transfer a stable portable Life canvas to the presenter. Both the
    // host and App retain the exchanged allocation until Frame completes.
    bool ExchangePortableDesktopPixels(const std::shared_ptr<std::vector<uint32_t>>& previous);
    // Release an outstanding frame exchange before returning ownership to the host.
    void FinishPortableDesktopExchange() noexcept { RestoreExchangedDesktopPixels(); }
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    // Only for producers which call FinishPortableDesktopExchange on every exit.
    void HoldSkippedCanvas(bool enable) { _HoldSkippedCanvas = enable; }
#endif
#ifndef __3DS__
    void EnableMapAtlas(bool enabled) { _MapAtlasEnabled=enabled; }
    void EnablePortableHudCoverage(bool enabled) { Top.EnableHudCoverage(enabled); }
    void EnablePortableHudPackets(bool enabled) { Top.EnableHudPackets(enabled); }
    void EnablePortableNativeHud(bool enabled) { Top.EnableNativeHud(enabled); }
    const odh_host::NeighborhoodAtlasFrame* MapAtlasFrame() const;
    void MaterializeMapAtlas();
#endif
    /// Platforms open a software keyboard only while a visible text field needs it.
    bool WantsTextInput() const;
    Rect PortableReadingArea() const;
    bool AllowsPortableWorldTouch(int x, int y) const;
#ifndef __3DS__
    std::optional<QueueTouchTarget> PortableQueueTouchTarget(int x, int y) const;
    std::optional<LiveTouchTarget> CapturePortableLiveTouch(int x, int y);
#endif
    std::optional<ConsoleTextField> ActiveConsoleTextField() const;
    bool IsDesktop() const { return _Cfg.Desktop; }
    // On desktop the UI and world share one drawing surface; Bottom is never presented.
    Canvas& UI() { return _Cfg.Desktop ? Top : Bottom; }
    bool QuitRequested = false;
    void RequestDesktopQuit() { _DesktopQuitPending = true; }
    /// Set by the platform: show Top/Bottom now (used to display progress during blocking loads).
    std::function<void()> Present;

    Mode CurrentMode() const { return _Mode; }
    const FramePresentation& DrawnFrame() const { return _DrawnFrame; }
    LotSession* Session() { return _Session.get(); }
    std::shared_ptr<const FSO::LotView::PortableSceneFrame> PortableWorldFrame() const;
    void DisablePortableGpu();
    int Speed = 1; // 0 paused, 1 normal, 2 high, 3 ultra (TS1)

    struct FrameStats { double Vm = 0, World = 0, Ui = 0, Pick = 0, Total = 0; int Updates = 0; };
    FrameStats Stats;       // last frame
    double PickMsLast = 0;  // last pick

    // ---- helpers for scripted input (host simulator) ----
    /// Touch position of a lot on the neighbourhood map (finishes the boot, travels to the lot's area).
    bool ScriptHousePos(int houseNumber, int& x, int& y);
    front::FrontEnd* Front() { return _Front.get(); }
    /// Optional: Free Will / autonomy level changed (Options) or a lot was loaded (the engine's global 30 is set already).
    std::function<void(bool freeWill, int autonomyLevel)> OnPlaySettings;
    /// Bottom-screen touch point that hits the named object (or Sim) in the touch view, verified by picking.
    bool ScriptObjectPos(const std::string& name, int& x, int& y, std::string* found = nullptr);
    bool ScriptPieItemPos(const std::string& text, int& x, int& y);
    bool ScriptButtonPos(const std::string& id, int& x, int& y); // "speed0".."speed3", "sim0".., "menu", "queue0"..
    std::vector<std::string> PieLabels() const { return _Lot ? _Lot->Pie.VisibleLabels() : std::vector<std::string>(); }
    bool PieOpen() const { return _Lot && _Lot->Pie.IsOpen; }
    LotScreen* Lot() { return _Lot.get(); } // live / buy / build / options UI (src/app/LotScreen.h)
    std::string DescribeQueue();
    std::string Log; // recent notable events (host prints it)
    /// TS1(sims): version stamp of the files in the cache folder (<cache>/cache_version.txt, tools/simcache).
    static int CacheVersion();
    void ShowStats(bool on) { _Cfg.ShowStats = on; }
    /// TS1(sims): the cheat console (hold L+R, press SELECT; Options panel "Cheat"). See app/ui/UICheatConsole.h.
    UICheatConsole Cheats;
    void OpenCheats();

private:
    Config _Cfg;
    bool _DesktopQuitPending = false;
    bool _DesktopLotCloseRequested = false;
    Mode _Mode = Mode::Boot;
    FramePresentation _DrawnFrame;
    std::shared_ptr<const std::vector<uint32_t>> _ExchangedDesktopPixels;
    void RestoreExchangedDesktopPixels() noexcept;
#ifndef __3DS__
    bool _MapAtlasEnabled=false;
#endif
    UIStrings _Str;
    std::string _Error;
    double _Time = 0;

    // front end (src/app/front) + the lot's save / leave flow (front/AppFlow.cpp)
    std::unique_ptr<front::FrontEnd> _Front;
    std::unique_ptr<front::FrontDialog> _LotDialog;
    bool _LotQuitDialog = false;
    int _LoadHouse = -1, _LoadFrames = 0;
    bool _TraceFirstLotFrame = false;
    void MarkLotOpen(FSO::SimAntics::LotOpenPhase phase, uint32_t detail = 0) const noexcept {
        if (_Cfg.LotOpenProbe) _Cfg.LotOpenProbe(phase, _LoadHouse, detail);
    }
    int _PendingLeave = 0; // 1 save+leave, 2 leave, 3 save+quit, 4 quit (set by the dialogs)
    std::optional<std::pair<std::string, std::string>> _PendingLotDetails;
    std::optional<bool> _PendingTutorialReset; // Confirmed reset, with optional save of the open lot.
    bool FrontBoot();
    void FrontFrame(const AppInput& in, double dtMs);
    void EnterLoadedLot(bool freshTrip = false);
    bool LotFlow(const AppInput& in);
    void FinishLeave(bool save, bool quit);
    bool SaveOpenLot(bool leaving);
    void FinishTutorialReset(bool save);
    void ConfirmLotQuit();
    void FlushTutorialCompletion(bool leaving = false);
    void UnloadLot();
    // expansion-pack travel (VMTS1Travel) + the TS1 dialog view (front/AppFlow.cpp, front/SimDialogView.h)
    std::unique_ptr<front::SimDialogView> _SimDialog;
    bool _LoadTravel = false;
    bool _LoadReturningHome = false;
    bool _InitialVacationSavePending = false;
    int _TravelFrom = 0;
    const char* _TravelLoadingVariant = nullptr; // Static resource alias for the accepted departure.
    bool _TravelPending = false;
    enum class TravelSavePrompt { None, Retry, Quit };
    TravelSavePrompt _TravelSavePrompt = TravelSavePrompt::None;
    std::optional<simaudio::MusicMode> _RetryPickerScore;
    int16_t _TravelRequest = 0; // VM::OnRequestLotSwitch (-1 = home: GameState.PendingLotSwitch cannot tell -1 from 'none')
    bool TravelFlow(const AppInput& in, double dtMs, bool inputBlocked);
    void SaveInitialVacationVisit();
    void ApplyPlaySettings();
    void CheckCacheVersion();
    // TS1(sims): loading step log + progress redraws during blocking loads (files/LoadProgress.h)
    void InstallLoadHooks();
    void RemoveLoadHooks();
    void LoadProgressFrame(const std::string& text, float fraction);
    struct PopulationDialogState { bool Active = false; int Kind = 0; bool Renewal = false; size_t Done = 0, Total = 0; } _Population;
    /// FIX(sims) FB1: ticks the sound VM during a blocking lot load (the load loop starts and keeps playing).
    void PumpLoadAudio();
    void RefreshLotAmbience();
    double _LastAudioPump = 0;
    double _LastAmbienceUpdate = -1e9;
    std::string _LoadStep;
    double _LoadT0 = 0, _LastProgressDraw = -1e9, _LastProgressLog = -1e9;
    uint64_t _StepIoStart = 0;
    // TS1(sims) hardware log: what the current step has cost so far (files/FilePool.h FsOps), heartbeat lines
    double _StepT0 = 0, _StepCpu0 = 0, _LastLogLine = -1e9;
    FSO::Files::FsOps _StepFs0;
    FSO::Files::IOStats _StepIo0;
    // ADDED(sims) save progress: the "Saving..." overlay (front/SaveOverlay.h) over the lot while it is saved, driven
    // by the save steps' reports (files/LoadProgress.h "save: ..."); see front/AppFlow.cpp
    bool _Saving = false;
    float _SaveFraction = 0;
    std::string _SaveStepLabel;
    std::unique_ptr<front::SaveOverlay> _SaveView;
    double _SaveLastDraw = 0, _SaveGapMax = 0, _SaveBegin = 0;
    int _SaveDraws = 0;
    std::string _SaveGapWhere;
    void BeginSaveOverlay();
    void EndSaveOverlay();
    void SaveOverlayReport(const std::string& what, size_t done, size_t total, bool step);
    void SaveOverlayDraw();
    /// The clock of the save overlay's redraws: Now() on the console; on the host (CpuMs set) the 3DS estimate
    /// (CPU time x SdCostModel::CpuFactor + the modelled SD time), so the host redraws where the console would.
    double SaveClock() const;
public:
    /// Log line "[t s]   <tag> <step>: <elapsed> | fs ... | mem" for the current step (heartbeat / step end).
    void LogStepCost(const char* tag, const std::string& extra = std::string());
    /// Called after every file system operation (FsOps::OnOp): a heartbeat line every ~2 s inside a long step.
    void Heartbeat();
    /// Starts a named step (files/LoadProgress.h) from app code.
    static void BeginStep(const std::string& what);
private:

    // live: the lot UI (live / buy / build / options modes) is LotScreen (src/app/LotScreen.h)
    std::unique_ptr<LotSession> _Session;
    std::unique_ptr<LotScreen> _Lot;
    UIBuildMode::DesktopSelection _DesktopBuildSelection;
    // sound (App::AudioFrame, src/audio/README.md)
    void AudioFrame(double dtMs);
    Mode _AudioMode = Mode::Boot;
    int _AudioLotMode = -1, _AudioSpeed = -1;
    bool _AudioPie = false;
    bool _AudioLotPaused = false;
    bool _HostFocused = true;
    bool _HostSurfaceAvailable = true;
    double _UpdateAccum = 0;
    FSO::Common::TS1::DispatchCadence _TS1Cadence;
    FSO::Common::TS1::PortableSimulationDebt _PortableDebt;
    uint64_t _TS1AppliedRawSpeedRevision = 0;
    uint64_t _NoticeId = 0; // front OK notice being timed, see App::Frame
    double _NoticeMs = 0;
    bool ResizeDesktopCanvas(bool lot);
    void FrameInternal(const AppInput& in, double dtMs, bool* suppressed, bool allowCameraStick = false);
    void LiveFrame(const AppInput& in, double dtMs, bool* suppressed = nullptr,
                   bool allowCameraStick = false, bool setupArrival = false);
    void AdvanceLiveSimulation(LotSession& session, LotScreen& lot, double dtMs, double budgetMs,
                               bool deferred = false);
    bool CanDeferSimulation(const AppInput& in, bool flowConsumed, double dtMs, bool allowCameraStick) const;
    std::optional<double> _DeferredSimulationMs;
    bool _DeferredSimulationCompleted = false;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    double _BatchStart = 0, _BatchAdvanced = 0, _BatchLit = 0;
#endif
    // TS1(sims): L+R chord: a shoulder press waits a few frames to see whether the other shoulder joins it
    uint32_t _ShoulderPending = 0;
    int _ShoulderFrames = 0;
    bool _Chord = false;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    bool _HoldSkippedCanvas = false;
#endif
    AppInput FilterChord(const AppInput& in, bool& openCheats);
    void LeaveLot();

    void StatusScreen(const std::string& title, const std::string& msg);
    void DrawPanelBg(Canvas& c, const Rect& r);
    void DrawButton(Canvas& c, const Rect& r, const std::string& label, bool on);
    double Now() const { return _Cfg.NowMs ? _Cfg.NowMs() : _Time; }
};

}
