/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaLotProducer.h"
#include "VitaScenePlan.h"
#include "app/LotSession.h"
#include "app/LotScreen.h"
#include "app/ui/OriginalTextBackend.h"
#include "common/TS1/TS1PersonBirth.h"
#include "simantics/VM.h"
#include "simantics/VMClock.h"
#include "simantics/VMContext.h"
#include <algorithm>
#include <chrono>
#include <stdexcept>
#if defined(__vita__)
#include <psp2/kernel/threadmgr.h>
#else
#include <thread>
#endif

namespace odh::vita {
namespace {
double DefaultClock() {
    return std::chrono::duration<double,std::milli>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
void WaitShort() {
#if defined(__vita__)
    sceKernelDelayThread(1000);
#else
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
#endif
}
}

VitaLotProducer::VitaLotProducer(FrameWorker& worker,simapp::App& game)
    :_Worker(worker),_Game(game) {
    for(auto& buffer:_Buffers) buffer=std::make_shared<std::vector<uint32_t>>();
}

VitaLotProducer::~VitaLotProducer() {
    if(_Started) {
        RequestStop();
        try { Join(); } catch(...) {}
    }
}

bool VitaLotProducer::StableLife(simapp::App& game) {
    const auto& scene=game.DrawnFrame();
    return !game.QuitRequested && game.CurrentMode()==simapp::App::Mode::Live &&
        scene.scene==simapp::FramePresentation::Scene::Lot && scene.lot_mode==0 &&
        !scene.modal && !scene.pie && !scene.cheats &&
        game.Session() && game.Session()->VM() && game.Lot() &&
        game.Lot()->EffectiveSpeed()>0 && !game.Session()->VM()->Departure.caller &&
        game.PortableWorldFrame()!=nullptr;
}

void VitaLotProducer::Start(const simapp::AppInput& input,Options options) {
    if(_Started || !_Worker.Available() || !StableLife(_Game))
        throw std::logic_error("native lot producer requires stable Life and exclusive App ownership");
    if (options.SimulateAfterCapture && !options.PublishScene)
        throw std::logic_error("deferred simulation requires the continuous scene stage");
    _Options=std::move(options);
    if (_Options.SimulateAfterCapture) _SimulationGate.Start();
    if(!_Options.NowMs) _Options.NowMs=DefaultClock;
    _Input=input;
    _IncomingSeed=FSO::Common::TS1::NaturalPersonCRTStream().State;
    _OutgoingSeed=_IncomingSeed;
    {
        std::lock_guard<std::mutex> lock(_Mailbox);
        _Latest.reset();
        _Counts={};
    }
    _Stop=false;
    _Worker.Start([this]{Run();});
    _Started=true;
}

void VitaLotProducer::RequestStop() {
    _Stop.store(true,std::memory_order_release);
    if (_Options.SimulateAfterCapture) _SimulationGate.Stop();
}
bool VitaLotProducer::Ready() { return _Worker.Ready(); }

void VitaLotProducer::Join() {
    if(!_Started) return;
    try {
        _Worker.Wait();
    } catch(...) {
        _Started=false;
        FSO::Common::TS1::NaturalPersonCRTStream().State=_OutgoingSeed;
        throw;
    }
    _Started=false;
    FSO::Common::TS1::NaturalPersonCRTStream().State=_OutgoingSeed;
}

std::shared_ptr<const VitaLotPublication> VitaLotProducer::TakeLatest() {
    std::lock_guard<std::mutex> lock(_Mailbox);
    return std::move(_Latest);
}

void VitaLotProducer::SetPointer(int x,int y) {
    std::lock_guard<std::mutex> lock(_Mailbox);
    _Input.TouchX=x;_Input.TouchY=y;
}

void VitaLotProducer::SetCameraStick(float x,float y) {
    std::lock_guard<std::mutex> lock(_Mailbox);
    _Input.CircleX=x;
    _Input.CircleY=y;
}

void VitaLotProducer::SetPresentedScene(std::shared_ptr<const Scene> scene) {
    std::lock_guard<std::mutex> lock(_Mailbox);
    _Presented=std::move(scene);
}

VitaLotProducer::Counts VitaLotProducer::Statistics() const {
    std::lock_guard<std::mutex> lock(_Mailbox);
    return _Counts;
}

std::shared_ptr<std::vector<uint32_t>> VitaLotProducer::AcquirePixels() {
    // The pool is owned by the game thread. A packet or the App's
    // outstanding swap keeps another reference, so that allocation cannot
    // be written while either consumer still owns it.
    for(const auto& buffer:_Buffers)
        if(buffer.use_count()==1) return buffer;
    return {};
}

void VitaLotProducer::Run() {
    auto& crt=FSO::Common::TS1::NaturalPersonCRTStream();
    crt.State=_IncomingSeed;
    struct Finish {
        simapp::App& Game;
        uint32_t& Seed;
        ~Finish() {
#if defined(__vita__)
            if(Game.Session())Game.Session()->SetPortableHoverPicker({});
#endif
            Game.FinishPortableDesktopExchange();
            Seed=FSO::Common::TS1::NaturalPersonCRTStream().State;
        }
    } finish{_Game,_OutgoingSeed};
    simapp::original::InstallTextBackendIfNeeded();
    if(_Options.EnterOwner) _Options.EnterOwner();
#if defined(__vita__)
    if(_Options.PickDisplayedHover && _Game.Session()) {
        _Game.Session()->SetPortableHoverPicker([this](int x,int y,int radius,int scale) {
            std::shared_ptr<const Scene> displayed;
            {
                std::lock_guard<std::mutex> lock(_Mailbox);
                displayed=_Presented;
                ++_Counts.HoverQueries;
            }
            auto result=displayed?PickDisplayedObject(*displayed,x,y,radius,scale):std::optional<int16_t>{};
            if(!result) {
                std::lock_guard<std::mutex> lock(_Mailbox);
                ++_Counts.HoverFallbacks;
            }
            return result;
        });
    }
#endif

    uint64_t sequence=0,awaitDraw=0;
    double last=_Options.NowMs()-_Options.FirstElapsedMs;
    while(!_Stop.load(std::memory_order_acquire)) {
        const double begun=_Options.NowMs();
        simapp::AppInput input;
        {
            std::lock_guard<std::mutex> lock(_Mailbox);
            input=_Input;
        }
        const double elapsed=_Options.FixedStepMs>0?_Options.FixedStepMs:
            std::clamp(begun-last,0.0,250.0);
        last=begun;
        bool suppressed = false;
        if (_Options.SimulateAfterCapture)
            suppressed = _Game.CapturePortableSimulationFrame(input, elapsed, true, _Options.OwnCameraStick) ==
                simapp::App::PortableCapture::Suppressed;
        else
            _Game.Frame(input,elapsed);
        ++sequence;
        const bool keepGoing=!_Options.AfterStep || _Options.AfterStep(_Game,sequence);
        {
            std::lock_guard<std::mutex> lock(_Mailbox);
            ++_Counts.Steps;
            _Counts.LastCaptureSuppressed = suppressed;
        }
        // Finish the captured step on cancellation, but never submit it to
        // the scene worker after a stop or a failed predecessor.
        if (awaitDraw) {
            if (!_SimulationGate.WaitForDraw(awaitDraw)) {
                _Game.RunDeferredSimulation(true);
                _Game.CompleteDeferredSimulation();
                break;
            }
            awaitDraw=0;
        }
        // A UI modal, transition, save or exit is handed back to the normal
        // app path after the owner stops. No renderer may read the live VM.
        if (suppressed) {
            _Game.RunDeferredSimulation(true);
            _Game.CompleteDeferredSimulation();
            if (!keepGoing || !_Game.CanContinuePortableSimulation()) break;
            continue;
        }
        if (!StableLife(_Game)) break;

        bool published = false;

        if(auto pixels=AcquirePixels()) {
            auto publication=std::make_shared<VitaLotPublication>();
            const auto& canvas=_Game.DesktopCanvas();
            publication->Sequence=sequence;
            publication->StartMs=begun;
            publication->Width=canvas.Width;publication->Height=canvas.Height;
            publication->Scene=_Game.DrawnFrame();
            publication->Stats=_Game.Stats;
            publication->SimSpeed=_Game.Lot()->EffectiveSpeed();
            publication->Tick=_Game.Session()->VM()->Context->Clock->Ticks;
            publication->World=_Game.PortableWorldFrame();
            publication->Hud=canvas.NativeHud();
            if(const auto* coverage=canvas.HudCoverage()) publication->Coverage=*coverage;
            if(const auto* hints=canvas.HudHints()) publication->Hints=*hints;
            const double transfer=_Options.NowMs();
            publication->Swapped=_Options.ExchangePixels && _Game.ExchangePortableDesktopPixels(pixels);
            if(!publication->Swapped) *pixels=canvas.Px;
            publication->ExchangeMs=_Options.NowMs()-transfer;
            publication->Pixels=std::move(pixels);
            publication->DoneMs=_Options.NowMs();
            if(_Options.PublishScene) {
                const bool accepted=_Options.PublishScene(std::move(publication));
                std::lock_guard<std::mutex> lock(_Mailbox);
                published = accepted;
                if(accepted)++_Counts.Published;
                else ++_Counts.SceneRejected;
            } else {
                std::lock_guard<std::mutex> lock(_Mailbox);
                if(_Latest) ++_Counts.Overwritten;
                _Latest=std::move(publication);
                ++_Counts.Published;
            }
        } else {
            std::lock_guard<std::mutex> lock(_Mailbox);
            ++_Counts.NoBuffer;
        }

        if (_Options.SimulateAfterCapture) {
            // The stage owns the frozen packet. Only this thread may touch
            // the live session, including completion of an interrupted sweep.
            _Game.RunDeferredSimulation(true);
            _Game.CompleteDeferredSimulation();
            if (!published || !keepGoing || !StableLife(_Game) ||
                !_Game.CanContinuePortableSimulation()) break;
            const bool overlap=_Options.OverlapCameraCapture && _Options.OwnCameraStick &&
                (input.CircleX || input.CircleY) && !_Stop.load(std::memory_order_acquire);
            if (!_SimulationGate.FinishBatchAndWait(sequence,overlap)) break;
            if (overlap) awaitDraw=sequence;
            continue;
        }
        if(!keepGoing) break;
        while(!_Stop.load(std::memory_order_acquire) &&
              _Options.NowMs()<begun+_Options.TargetMs) WaitShort();
    }
}

}
