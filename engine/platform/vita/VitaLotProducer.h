/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "VitaFrameWorker.h"
#include "VitaSimulationGate.h"
#include "app/App.h"
#include "app/ui/PortableHudDrawList.h"
#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>

namespace odh::vita {
struct Scene;

// Native Vita Life owner. The game owner keeps App/VM ownership through
// consecutive steps. The presenter only receives immutable frame data,
// and can consume the newest completed frame without scheduling the game.
struct VitaLotPublication {
    uint64_t Sequence=0;
    int Width=0,Height=0,SimSpeed=0;
    int64_t Tick=-1;
    simapp::FramePresentation Scene;
    simapp::App::FrameStats Stats;
    std::shared_ptr<const std::vector<uint32_t>> Pixels;
    std::shared_ptr<const simapp::native_hud::DrawList> Hud;
    std::shared_ptr<const FSO::LotView::PortableSceneFrame> World;
    std::optional<std::vector<uint8_t>> Coverage;
    std::optional<std::vector<odh::HudCellHint>> Hints;
    double StartMs=0,DoneMs=0,ExchangeMs=0;
    bool Swapped=false;
};

class VitaLotProducer {
public:
    struct Options {
        double TargetMs=1000.0/30.0;
        double FirstElapsedMs=0,FixedStepMs=0;
        bool ExchangePixels=true;
        bool PickDisplayedHover=false;
        bool SimulateAfterCapture=false;
        bool OwnCameraStick=false;
        bool OverlapCameraCapture=false;
        bool OverlapIdleCapture=false;
        // The host already restricts ownership to passive Life input.
        // The previous draw still gates submission of the successor.
        bool CanCaptureAhead(uint64_t sequence, const simapp::AppInput& input) const {
            if (!OwnCameraStick || !OverlapCameraCapture) return false;
            if (input.CircleX || input.CircleY) return true;
            return OverlapIdleCapture && sequence>1 && input.DesktopPointer &&
                !input.Down && !input.Held && !input.Touching && !input.TouchDown &&
                !input.TouchUp && !input.PointerCancelled && !input.WheelY &&
                input.DesktopAction==simapp::DesktopCommand::None;
        }
        std::function<double()> NowMs;
        std::function<void()> EnterOwner;
        // Optional CPU-only scene stage. It keeps the world and HUD from a
        // single publication together and never reads App or the live VM.
        std::function<bool(std::shared_ptr<const VitaLotPublication>)> PublishScene;
        // On the game thread before a buffer can be exchanged; host invariants
        // and diagnostics may read App here. False stops the session.
        std::function<bool(simapp::App&,uint64_t)> AfterStep;
    };
    VitaLotProducer(FrameWorker& worker,simapp::App& game);
    ~VitaLotProducer();
    VitaLotProducer(const VitaLotProducer&)=delete;
    VitaLotProducer& operator=(const VitaLotProducer&)=delete;

    static bool StableLife(simapp::App& game);
    void Start(const simapp::AppInput& input,Options options);
    void RequestStop();
    VitaSimulationGate& SimulationGate() { return _SimulationGate; }
    bool Ready();
    void Join();
    std::shared_ptr<const VitaLotPublication> TakeLatest();
    void SetPointer(int x,int y);
    void SetCameraStick(float x,float y);
    void SetPresentedScene(std::shared_ptr<const Scene> scene);
    struct Counts {uint64_t Steps=0,Published=0,Overwritten=0,NoBuffer=0,HoverQueries=0,HoverFallbacks=0,SceneRejected=0; bool LastCaptureSuppressed=false;};
    Counts Statistics() const;
private:
    void Run();
    std::shared_ptr<std::vector<uint32_t>> AcquirePixels();

    FrameWorker& _Worker;
    simapp::App& _Game;
    Options _Options;
    simapp::AppInput _Input;
    std::array<std::shared_ptr<std::vector<uint32_t>>,4> _Buffers;
    std::atomic<bool> _Stop{false};
    VitaSimulationGate _SimulationGate;
    bool _Started=false;
    mutable std::mutex _Mailbox;
    std::shared_ptr<const VitaLotPublication> _Latest;
    std::shared_ptr<const Scene> _Presented;
    Counts _Counts;
    uint32_t _IncomingSeed=0,_OutgoingSeed=0;
};

}
