/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — see App.h
#include "app/App.h"
#if defined(__vita__)
#include "common/VitaAvatarScan.h"
#endif
#include "common/VitaLotTrace.h"
#include "common/TS1RoutePolicy.h"
#if defined(__linux__) && !defined(__ANDROID__)
#include <filesystem>
#endif
#include "common/VitaHudTrace.h"
#include "app/ui/OriginalTextBackend.h"
#include "files/LoadProgress.h"
#if defined(__vita__)
#include "files/FilePool.h"
#endif
#include <new>
#include "audio/GameAudio.h"
#include "hit/HITTVOn.h"
#include "app/Font.h"
#include "app/Theme.h"
#include "app/WorldPicking.h"
#include "app/build/UIBuildMode.h"
#include "app/front/FrontEnd.h"
#include "app/front/FrontUI.h"
#include "app/front/FrontStrings.h"
#include "app/front/GameOptions.h"
#include "app/front/SimDialogView.h"
#include "app/front/SaveOverlay.h" // ADDED(sims) save progress
#include "app/ui/CheatState.h"
#include "simantics/VMArchitecture.h"
#include "simantics/model/VMPersonDataVariable.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "content/TS1NeighbourhoodWriter.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/VMClock.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMQueuedAction.h"
#include "simantics/engine/VMTS1Neighbourhood.h"
#include "simantics/engine/VMTS1Travel.h"
#include "simantics/utils/VMTS1LotSaver.h"
#include "simantics/utils/VMWorldActivator.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/model/VMMotive.h"
#include "files/formats/iff/chunks/BMP.h"
#include "files/formats/iff/chunks/CTSS.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "vitaboy/Texture.h"
#include "world/World.h"
#include "world/components/ObjectComponent.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#ifndef __3DS__
#include "resource.hpp"
#include <ctime>
#endif

namespace simapp {

using namespace FSO::SimAntics;
using FSO::SimAntics::Model::VMMotive;


App::App() : Top(TOP_W, TOP_H), Bottom(BOT_W, BOT_H) {}
App::~App() {
    RemoveLoadHooks();
    _Lot.reset(); // The holder can still restore a selected object's preview.
    _Session.reset();
    auto& options = front::GameOptions::Get();
    if (options.FE == _Front.get()) options.FE = nullptr;
}

bool App::WantsTextInput() const {
    if (Cheats.Open) return true;
    if (_LotDialog && _LotDialog->Open) return _LotDialog->WantsTextInput();
    if (_Mode == Mode::Front && _Front && _Front->WantsTextInput()) return true;
    return _Cfg.Desktop && _Mode == Mode::Live && _Session && !_Session->Dialogs.empty() &&
        (!_SimDialog || !_SimDialog->UsesPagedTextInput()) &&
        _Session->Dialogs.front().Type == uint8_t(FSO::SimAntics::Primitives::VMDialogType::TextEntry);
}

Rect App::PortableReadingArea() const {
    if (!_Cfg.Desktop || !_Cfg.PortableControls || Cheats.Open || _PendingLeave) return {};
    if (_Mode == Mode::Front && _Front) return _Front->PortableReadingArea();
    if (_Mode != Mode::Live || !_Lot || !_Session || (_Front && _Front->Picking())) return {};
    if (_LotDialog && _LotDialog->Open) return _LotDialog->ReadingArea();
    if (_SimDialog && !_Session->Dialogs.empty()) {
        const auto area = _SimDialog->ReadingArea();
        if (area.W > 0 || _Lot->HasModalSimDialog()) return area;
    }
    return _Lot->PortableReadingArea();
}

bool App::AllowsPortableWorldTouch(int x, int y) const {
    return _Cfg.Desktop && _Cfg.PortableControls && _Mode == Mode::Live && _Lot && _Session &&
        !Cheats.Open && !_PendingLeave && !(_Front && _Front->Picking()) && !(_LotDialog && _LotDialog->Open) &&
        _Lot->AllowsPortableWorldTouch(x, y);
}

#ifndef __3DS__
std::optional<QueueTouchTarget> App::PortableQueueTouchTarget(int x, int y) const {
    if (!_Cfg.Desktop || !_Cfg.PortableControls || _Mode != Mode::Live || !_Lot ||
        Cheats.Open || _PendingLeave || (_Front && _Front->Picking()) || (_LotDialog && _LotDialog->Open))
        return {};
    return _Lot->PortableQueueTouchTarget(x, y);
}

std::optional<LiveTouchTarget> App::CapturePortableLiveTouch(int x, int y) {
    if (!AllowsPortableWorldTouch(x, y) || PortableReadingArea().Contains(x, y) ||
        _Lot->CurrentMode != LotScreen::Mode::Live)
        return {};
    return _Lot->CaptureLiveTouch(x, y);
}
#endif

std::optional<ConsoleTextField> App::ActiveConsoleTextField() const {
    if (!_Cfg.Desktop || Cheats.Open) return {};
    if (_LotDialog && _LotDialog->Open) return _LotDialog->ActiveConsoleTextField();
    if (_Mode == Mode::Front && _Front) return _Front->ActiveConsoleTextField();
    if (_Mode == Mode::Live && _Session && _SimDialog)
        return _SimDialog->ActiveConsoleTextField(*_Session);
    return {};
}

static bool FileExists(const std::string& p) {
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

static std::string Lower(const std::string& s) {
    std::string r = s;
    for (auto& c : r) c = (char)std::tolower((unsigned char)c);
    return r;
}

static std::string FirstName(const std::string& n) {
    size_t s = n.find(' ');
    return s == std::string::npos ? n : n.substr(0, s);
}

static std::string Money(int v) {
    char buf[32];
    std::string digits = std::to_string(v < 0 ? -v : v), out;
    int c = 0;
    for (int i = (int)digits.size() - 1; i >= 0; i--) {
        out.insert(out.begin(), digits[(size_t)i]);
        if (++c % 3 == 0 && i > 0) out.insert(out.begin(), ',');
    }
    snprintf(buf, sizeof buf, "%s\xA7%s", v < 0 ? "-" : "", out.c_str()); // '\xA7' = Latin-1 section sign (Simoleons)
    return buf;
}

// Decodes a BMP_ chunk (Windows BMP) into a canvas. Catalog icons use a key colour for transparency.
static bool DecodeBmp(FSO::Files::Formats::IFF::Chunks::BMP* bmp, Canvas& out, bool keyTransparent) {
    if (bmp == nullptr || bmp->GetData().empty()) return false;
    FSO::Vitaboy::Texture tex;
    if (!tex.LoadBMP(bmp->GetData()) || tex.Width <= 0 || tex.Height <= 0) return false;
    out.Resize(tex.Width, tex.Height);
    for (int y = 0; y < tex.Height; y++)
        for (int x = 0; x < tex.Width; x++) out.Px[(size_t)y * tex.Width + x] = tex.Fetch(x, y) | 0xFF000000u;
    // TS1 images use magenta (255,0,255) for "no pixel"; catalog icons also key on their corner colour
    uint32_t key = keyTransparent ? (out.Px[0] & 0x00FFFFFFu) : 0x00FF00FFu;
    for (auto& p : out.Px) {
        uint32_t r = p & 255, g = (p >> 8) & 255, b = (p >> 16) & 255;
        bool magenta = r >= 240 && g <= 8 && b >= 240; // (255,0,255), or (248,0,248) from 16-bit BMPs
        if (magenta || (keyTransparent && (p & 0x00FFFFFFu) == key)) p = 0;
    }
    return true;
}

// ======================================================================= boot

void App::StatusScreen(const std::string& title, const std::string& msg) {
    Top.GradientV(0, 0, Top.Width, Top.Height, theme::PanelTop, theme::ScreenBg);
    int titleY = _Cfg.Desktop ? Top.Height / 3 : 70;
    DrawTextCentered(Top, FontId::Title, Rect(0, titleY, Top.Width, 30), title, theme::TextYellow);
    auto lines = WrapText(FontId::Small, _Cfg.Desktop ? msg : ToLatin1(msg), Top.Width - 40);
    int y = titleY + 42;
    for (auto& l : lines) { DrawTextCentered(Top, FontId::Small, Rect(0, y, Top.Width, 14), l, theme::Text); y += 14; }
    if (!_Cfg.Desktop) {
        Bottom.GradientV(0, 0, BOT_W, BOT_H, theme::PanelBottom, theme::ScreenBg);
        DrawTextCentered(Bottom, FontId::Small, Rect(0, 200, BOT_W, 16), "sims3ds - unofficial engine port (needs your own game data)", theme::TextDim);
    }
    if (Present) Present();
}

bool App::Init(const Config& cfg) {
    original::InstallTextBackendIfNeeded();
    if (cfg.LanguageCode < 1 || cfg.LanguageCode > 20) return false;
    FSO::Files::Formats::IFF::Chunks::STR::DefaultLangCode =
        static_cast<FSO::Files::Formats::IFF::Chunks::STRLangCode>(cfg.LanguageCode);
    _Cfg = cfg;
#if defined(__linux__) && !defined(__ANDROID__)
    std::error_code routeMarkerError;
    FSO::Common::TS1RoutePolicy::IndexedWeights = !cfg.SaveRoot.empty() &&
        std::filesystem::is_regular_file(std::filesystem::path(cfg.SaveRoot) / "vita-route-grid", routeMarkerError);
#endif
    if (_Cfg.Desktop) {
        if (_Cfg.DesktopWidth < 800 || _Cfg.DesktopHeight < 600 ||
            _Cfg.DesktopWidth > 3840 || _Cfg.DesktopHeight > 2160) return false;
        if ((_Cfg.DesktopLotWidth == 0) != (_Cfg.DesktopLotHeight == 0)) return false;
        if (_Cfg.DesktopLotWidth && (_Cfg.DesktopLotWidth < 800 || _Cfg.DesktopLotHeight < 480 ||
            _Cfg.DesktopLotWidth > 3840 || _Cfg.DesktopLotHeight > 2160)) return false;
        Top.Resize(_Cfg.DesktopWidth, _Cfg.DesktopHeight);
    }
    InstallLoadHooks(); // TS1(sims): step log + loading progress (front/AppFlow.cpp)
    // the front end: EA intro, loading screen (the content boots behind it), neighbourhood (front/AppFlow.cpp)
    return FrontBoot();
}

void App::DrawPanelBg(Canvas& c, const Rect& r) {
    c.GradientV(r.X, r.Y, r.W, r.H, theme::PanelTop, theme::PanelBottom);
    c.FillRect(r.X, r.Y, r.W, 1, theme::PanelEdge);
}

void App::DrawButton(Canvas& c, const Rect& r, const std::string& label, bool on) {
    c.FillRoundRect(r, 6, on ? theme::ButtonOn : theme::ButtonBg);
    c.StrokeRoundRect(r.X, r.Y, r.W, r.H, 6, theme::PanelEdge);
    DrawTextCentered(c, FontId::Bold, r, Ellipsize(FontId::Bold, label, r.W - 6), on ? RGBA(30, 30, 30) : theme::TextBright);
}

// ======================================================================= live mode

// back to the neighbourhood without saving (FinishLeave also stops the lot's radios, TVs and loops through
// GameAudio::LeaveLot before its VM goes away)
void App::LeaveLot() { FinishLeave(false, false); }

bool App::CanContinuePortableSimulation() const {
    if (!_Cfg.PortableGpuWorld || !_Cfg.Desktop || !_HostSurfaceAvailable ||
        _Mode != Mode::Live || HostPausesSimulation() ||
        _DesktopQuitPending || QuitRequested || _PendingLeave || _PendingTutorialReset ||
        _TravelPending || _TravelSavePrompt!=TravelSavePrompt::None || _InitialVacationSavePending ||
        _Saving || !_Session || !_Lot || !_Front || _Front->Picking() ||
        !_Session->CanEnterLive() || !_Session->VM() || !_Session->VM()->TS1 ||
        _Session->VM()->TS1RestrictedDispatch() || _Session->VM()->Departure.caller ||
        _Session->TutorialCompletionPending || !_Session->Dialogs.empty() ||
        _Lot->CurrentMode!=LotScreen::Mode::Live || _Lot->EffectiveSpeed()==0 ||
        _Lot->LeaveRequested || _Lot->QuitRequested || _Lot->CheatRequested || _Lot->Pie.IsOpen ||
        Cheats.Open || !CheatState::Get().Sweep || (_LotDialog && _LotDialog->Open) ||
        front::GameOptions::Get().Pending!=front::GameOptions::Action::None)
        return false;
    const auto* content=FSO::Content::Content::Get();
    const auto* hood=content?content->Neighborhood.get():nullptr;
    return hood && hood->GameState.PendingLotSwitch<=0;
}

bool App::CanDeferSimulation(const AppInput& in, bool flowConsumed, double dtMs, bool allowCameraStick) const {
    if (!_Cfg.PortableDeferredSimulation || dtMs <= 0 || flowConsumed ||
        !CanContinuePortableSimulation()) return false;
    if (in.PointerCancelled || in.Held || in.Down || in.Touching || in.TouchDown || in.TouchUp ||
        in.MouseRightHeld || in.MouseRightDown || in.MouseRightUp || in.WheelY || in.ReadingScroll ||
        ((!allowCameraStick || !in.DesktopPointer) && (in.CircleX || in.CircleY)) ||
        in.CStickX || in.CStickY || in.DesktopAccept || in.DesktopEscape ||
        in.DesktopDelete || in.DesktopRotateLeft || in.DesktopRotateRight || in.DesktopCtrl ||
        in.DesktopShift || in.DesktopAction!=DesktopCommand::None ||
        !in.TextEvents.empty() || !in.TextUTF8.empty() || in.ConsoleText)
        return false;
    return true;
}

App::PortableCapture App::CapturePortableSimulationFrame(const AppInput& in, double dtMs,
                                                          bool suppressIncomplete, bool allowCameraStick) {
    struct Restore {
        bool& Enabled;
        const bool Previous;
        ~Restore() { Enabled = Previous; }
    } restore{_Cfg.PortableDeferredSimulation, _Cfg.PortableDeferredSimulation};
    _Cfg.PortableDeferredSimulation = true;
    bool suppressed = false;
    FrameInternal(in, dtMs, suppressIncomplete ? &suppressed : nullptr, allowCameraStick);
    return suppressed ? PortableCapture::Suppressed : PortableCapture::Drawn;
}

void App::RunDeferredSimulation(bool yieldAtDeadline) {
    if (!_DeferredSimulationMs) return;
    const double elapsed=*_DeferredSimulationMs;
    _DeferredSimulationMs.reset();
    if (!_Session || !_Lot || !_Session->VM()) return;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    if (_Cfg.CompletedBatch) _BatchStart = Now();
#endif
    AdvanceLiveSimulation(*_Session, *_Lot, elapsed,
        _Cfg.PortableSimulationBatchMs>0?_Cfg.PortableSimulationBatchMs:_Cfg.VMBudgetMs, !yieldAtDeadline);
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    if (_Cfg.CompletedBatch) _BatchAdvanced = Now();
#endif
    // The ordinary draw refreshes derived room scores after simulation.
    // Complete that preparation now, before handing the VM back to its host.
    // The published scene owns its visual data independently.
    if (_Session) if (auto* context=_Session->Context()) context->PrepareVisualLighting();
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    if (_Cfg.CompletedBatch) _BatchLit = Now();
#endif
    _DeferredSimulationCompleted=true;
}

void App::CompleteDeferredSimulation() {
    if (!_DeferredSimulationCompleted) return;
    _DeferredSimulationCompleted=false;
    if (!_Session || !_Lot || !_Session->VM()) return;
    SaveInitialVacationVisit();
    if (_Session && _Session->VM() && !_Session->VM()->Departure.caller) FlushTutorialCompletion();
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    if (_Cfg.CompletedBatch) _Cfg.CompletedBatch(_BatchStart, _BatchAdvanced - _BatchStart,
        _BatchLit - _BatchAdvanced, Now() - _BatchLit);
#endif
}

void App::AdvanceLiveSimulation(LotSession& s, LotScreen& lot, double dtMs, double budgetMs,
                                bool deferred) {
    auto& cheat = CheatState::Get();
    double t0 = Now();
    int done = 0;
    if (s.VM()->TS1) {
        const auto blockingDialog = [&s] {
            return !s.Dialogs.empty() && s.Dialogs.front().Block;
        };
        const int requestedRaw = lot.OriginalRawSpeed();
        if (_TS1AppliedRawSpeedRevision != lot.OriginalRawSpeedRevision()) {
            _TS1AppliedRawSpeedRevision = lot.OriginalRawSpeedRevision();
            // Original4ce710 compares the signed UI request to the owner
            // BEFORE46d7b3 clamps it. An out-of-range new command therefore
            // resets owner timing even if its effective rate stays the same.
            if (_TS1Cadence.RawSpeed() != requestedRaw) {
                _TS1Cadence.SetRawSpeed(requestedRaw);
                _PortableDebt.Reset();
            }
        }
        const int raw = _TS1Cadence.RawSpeed();
        s.VM()->SetGlobalValue(16, int16_t(raw));
        const bool restricted = s.VM()->TS1RestrictedDispatch();
        const bool modal = (_LotDialog && _LotDialog->Open) || lot.EffectiveSpeed() == 0;
        // Freeze owner passes for the presented Sim dialog, even in editor
        // modes. Focus and sweep remain transient host controls. Modal-only suspension
        // has no proved original global binding; do not run ordinary life
        // behind it. Actual Pause/Build/Buy/Options use the source restricted
        // dispatcher, including independent tutorial/controller objects.
        const bool runSimulation = !HostPausesSimulation() && cheat.Sweep && !blockingDialog() && (!modal || restricted);
        const bool admitOffscreenModels = _Cfg.PortableOffscreenModel && _Cfg.PortableGpuWorld &&
            runSimulation && !modal && !restricted && lot.CurrentMode == LotScreen::Mode::Live &&
            !lot.Pie.IsOpen && s.Dialogs.empty() && !_Saving && !_TravelPending &&
            !_InitialVacationSavePending && !_PendingTutorialReset &&
            s.SceneScale()==1 && s.World()->PortableSceneSupported();
        if (_Cfg.PortableOffscreenModel) s.ConfigurePortableModelPoses(admitOffscreenModels, true);
        const bool boundedDebt = _Cfg.PortableFramePacing && _Cfg.PortableSimulationDebt && !restricted;
        if (!runSimulation || restricted) _PortableDebt.Reset();
        if (runSimulation) {
            if (boundedDebt) {
                _PortableDebt.BeginFrame(dtMs, _TS1Cadence.Period());
#if defined(__vita__)
                if (_Cfg.PublishResumedTick && !deferred && s.VM()->PortableOwnerSweepPending())
                    _PortableDebt.ReserveResumeOnly(_TS1Cadence.Period());
#endif
            } else _TS1Cadence.BeginFrame(dtMs);
            // A portable sweep consumed its cadence token when it began.
            // Resume its remaining owners without charging a second tick.
            const auto takeOwnerPass = [&] {
                if (boundedDebt && !_PortableDebt.HasFrameCapacity(done)) return false;
                if (_Cfg.PortableFramePacing && !restricted && s.VM()->PortableOwnerSweepPending()) return true;
                return boundedDebt ? _PortableDebt.TakePass() : _TS1Cadence.TakePass();
            };
            while (takeOwnerPass()) {
#if defined(__vita__)
                namespace trace = FSO::Common::VitaLotTrace;
                const auto passStart = trace::Enabled ? trace::Now() : 0;
#endif
                // A deferred producer owns a frozen packet. Resume the charged
                // sweep with a fresh deadline before it can accept more input.
                // Do not debit another tick or publish an intermediate state.
                double batchStart = t0;
                do {
                    struct BudgetScope {
                        FSO::SimAntics::VM* Machine = nullptr;
                        ~BudgetScope() { if (Machine) Machine->EndPortableOwnerBudget(); }
                    } budget;
                    if (_Cfg.PortableFramePacing && budgetMs > 0 && !restricted) {
                        budget.Machine = s.VM();
                        if (_Cfg.PortableOwnerDeadlineReached) {
                            const double deadline = batchStart + budgetMs;
                            budget.Machine->BeginPortableOwnerPass([this, deadline] {
                                return _Cfg.PortableOwnerDeadlineReached(deadline);
                            });
                        } else {
                            budget.Machine->BeginPortableOwnerBudget(budgetMs - (Now() - t0));
                        }
                    }
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
                    const auto before = _Cfg.CompletedTick ? s.VM()->Context->Clock->Ticks : -1;
#endif
                    s.Update(1, true);
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
                    if (_Cfg.CompletedTick && s.VM() && s.VM()->Context->Clock->Ticks != before)
                        _Cfg.CompletedTick(s);
#endif
                    if (!deferred || !_Cfg.PortableOwnerDeadlineReached ||
                        !s.VM()->PortableOwnerSweepPending() || !s.CanEnterLive() ||
                        s.VM()->TS1RestrictedDispatch() || _TravelPending ||
                        s.VM()->Departure.caller || blockingDialog()) break;
                    batchStart = Now();
                } while (true);
#if defined(__vita__)
                if (trace::Enabled) {
                    const auto elapsed = trace::Now() - passStart;
                    trace::Current.OwnerTotal += elapsed;
                    trace::Current.OwnerMax = std::max(trace::Current.OwnerMax, elapsed);
                    ++trace::Current.OwnerPasses;
                }
#endif
                ++done;
                if (_TravelPending || s.VM()->Departure.caller || blockingDialog()) break;
                if (budgetMs > 0 && (Now() - t0) >= budgetMs) break;
            }
            // Present the sampled pose with fractional world movement
            // between owner passes.
            if (_Cfg.PortableOffscreenModel)
                s.ConfigurePortableModelPoses(admitOffscreenModels && !_TravelPending &&
                    !s.VM()->Departure.caller && s.Dialogs.empty() && !s.VM()->TS1RestrictedDispatch(), false);
            if (!s.VM()->TS1RestrictedDispatch()) for (auto obj : s.VM()->Entities) {
#if defined(__vita__)
                auto avatar = FSO::Common::VitaAvatarScan::Find(obj);
#else
                auto avatar = dynamic_cast<VMAvatar*>(obj);
#endif
                if (avatar && !avatar->Dead) avatar->FractionalAnim(boundedDebt ? _PortableDebt.Fraction() : _TS1Cadence.Fraction());
            }
        }
    } else {
    // Preserve the non-TS1 legacy half-frame adapter and relative cheat.
    static const double UPS[4] = { 0, 60, 180, 600 };
    int speed = lot.EffectiveSpeed(); // paused in buy/build/options and while a blocking dialog waits (TS1)
    if (_LotDialog && _LotDialog->Open) speed = 0;
    // Window focus is a transient presentation pause. Never overwrite Speed,
    // the player's paused state, or a save merely because another app has focus.
    if (HostPausesSimulation()) speed = 0;
    if (!cheat.Sweep) speed = 0; // TS1(sims): "sweep off" stops the simulation
    // TS1(sims): sim_speed -1000..1000 scales every speed setting, 1/16x .. 16x (the port's mapping; 0 = normal)
    double ups = UPS[speed] * std::pow(2.0, cheat.SimSpeed / 250.0);
    // A paused/edit frame must not spend a fractional tick retained from play.
    // Unpause/travel starts accumulating normally on its next effective frame.
    if (speed == 0) _UpdateAccum = 0;
    _UpdateAccum += ups * dtMs / 1000.0;
    _UpdateAccum = std::min(_UpdateAccum, ups * 0.25 + 2); // never queue more than 1/4 s of catch-up
    int n = (int)_UpdateAccum;
    while (done < n) {
        s.Update(1);
        done++;
        // Publish a new blocking choice or committed departure before running
        // another simulation update from this frame's catch-up budget.
        if (_TravelPending || s.VM()->Departure.caller ||
            std::any_of(s.Dialogs.begin(), s.Dialogs.end(), [](const auto& d) { return d.Block; })) {
            _UpdateAccum = 0;
            break;
        }
        if (budgetMs > 0 && (Now() - t0) > budgetMs) { _UpdateAccum = 0; break; }
    }
    if (done == n) _UpdateAccum = std::max(0.0, _UpdateAccum - n);
    }
    Stats.Updates = done;
    Stats.Vm = Now() - t0;
}

void App::LiveFrame(const AppInput& in, double dtMs, bool* suppressed, bool allowCameraStick,
                    bool setupArrival) {
    auto& s = *_Session;
    const bool newLot = !_Lot;
#ifndef __3DS__
    // Only the first live frame of each entered lot. Sequential wall times
    // reconcile work before VM/world/UI with those existing measured phases.
    const bool firstEntry = _Cfg.Desktop && !_Lot;
    const int entryHouse = s.HouseNumber;
    const double entryStart = firstEntry ? Now() : 0;
    double entryLast = entryStart;
    auto entryClock = firstEntry ? std::clock() : std::clock_t(-1);
    auto entryReads = firstEntry ? resource_io_counters().reads.load() : 0;
    auto entryBytes = firstEntry ? resource_io_counters().bytes.load() : 0;
    const auto entryMark = [&](const char* phase) {
        if (!firstEntry) return;
        const double end = Now();
        const auto cpu = std::clock();
        const double clockMs = entryClock != std::clock_t(-1) && cpu != std::clock_t(-1) && cpu >= entryClock
            ? (double(cpu) - double(entryClock)) * 1000.0 / CLOCKS_PER_SEC : -1;
        const auto reads = resource_io_counters().reads.load();
        const auto bytes = resource_io_counters().bytes.load();
        std::printf("[lot-entry] house=%d phase=%s wall_ms=%.3f cumulative_ms=%.3f c_clock_ms=%.3f direct_reads=%llu direct_bytes=%llu\n",
            entryHouse, phase, end - entryLast, end - entryStart, clockMs,
            static_cast<unsigned long long>(reads - entryReads), static_cast<unsigned long long>(bytes - entryBytes));
        entryLast = end; entryClock = cpu; entryReads = reads; entryBytes = bytes;
    };
#else
    const auto entryMark = [](const char*) {};
#endif
    if (!_Lot) {
        _Lot.reset(new LotScreen(_Session.get(), &_Str, &Top, &UI(), _Cfg.Desktop));
        _Lot->PortableControls = _Cfg.PortableControls;
        _Lot->Build->LoadDesktopSelection(_DesktopBuildSelection);
        _Lot->Log = &Log;
        _Lot->NowMs = [this]() { return Now(); };
        _Lot->ThumbInterval = _Cfg.ThumbInterval;
        s.StartTutorial();
    }
    entryMark("construct");
    auto& lot = *_Lot;
    lot.DesktopHostPaused = _Cfg.Desktop && HostPausesSimulation();
    if (_Cfg.PortableOffscreenModel && (lot.CurrentMode!=LotScreen::Mode::Live ||
        _PendingLeave || _TravelPending || !s.Dialogs.empty() || lot.Pie.IsOpen ||
        in.Down || in.TouchDown || in.TouchUp || in.MouseRightDown || in.MouseRightUp ||
        in.DesktopAccept || in.DesktopEscape || in.DesktopRotateLeft || in.DesktopRotateRight ||
        in.DesktopAction!=DesktopCommand::None || in.WheelY || in.PointerCancelled))
        s.RestorePortableModelPoses();
    lot.ObserveDesktopPointer(in);
    // the options panel's Neighborhood / Save / Quit and their dialogs (front/AppFlow.cpp)
    if (_PendingLeave) { int p = _PendingLeave; _PendingLeave = 0; FinishLeave(p == 1 || p == 3, p >= 3); return; }
    front::GameOptions::Get().FE = _Front.get();
    bool flowConsumed = LotFlow(in);
    if (_PendingTutorialReset.has_value()) {
        const bool save = *_PendingTutorialReset;
        _PendingTutorialReset.reset();
        FinishTutorialReset(save);
        return;
    }
    if (TravelFlow(in, dtMs, flowConsumed)) return;
    if (!flowConsumed && _SimDialog->Update(s, in)) flowConsumed = true; // TS1 dialogs, both screens
    if (_PendingLeave) { int p = _PendingLeave; _PendingLeave = 0; FinishLeave(p == 1 || p == 3, p >= 3); return; }
    // The original closes a plain OK notice by itself after about 36 s on screen (measured on the DVD: Cidade da
    // Magia, Studio Town, the taxi and Vacation tips); questions and tutorial text wait for an answer.
    if (!s.Dialogs.empty()) {
        const auto& front = s.Dialogs.front();
        const bool notice = front.Type == uint8_t(FSO::SimAntics::Primitives::VMDialogType::Message) && front.Block &&
                            !front.Tutorial && !front.HasYes && !front.HasNo && !front.HasCancel;
        const uint64_t id = s.FrontDialogPresentationId();
        if (!notice || id != _NoticeId) { _NoticeId = notice ? id : 0; _NoticeMs = 0; }
        else if ((_NoticeMs += dtMs) >= 36000.0) { _NoticeId = 0; _NoticeMs = 0; s.RespondDialog(0, std::string()); }
    } else { _NoticeId = 0; _NoticeMs = 0; }
    lot.DesktopPendingHelpOnly = !s.Dialogs.empty() &&
        s.Dialogs.front().Type == 4 && !s.Dialogs.front().Block &&
        (s.Dialogs.front().Tutorial || _SimDialog->PendingHelpOnly());
    lot.Speed = s.CanEnterLive() ? Speed : 0;
    lot.ShowStats = _Cfg.ShowStats;
    // TS1(sims): cheats that act on the running lot (app/ui/CheatState.h)
    auto& cheat = CheatState::Get();
    if (auto ctx = s.Context()) if (auto arch = ctx->Architecture()) arch->MapEdit = cheat.MapEdit;
    if (cheat.Autonomy > 0) {
        using FSO::SimAntics::Model::VMPersonDataVariable;
        constexpr auto autonomy = VMPersonDataVariable::AutonomyLevel;
        for (auto* sim : s.Family) {
            if (!sim || sim->Dead || sim->GetPersonData(autonomy) == cheat.Autonomy) continue;
            sim->SetPersonData(autonomy, int16_t(cheat.Autonomy));
            s.MarkLotEdited();
        }
    }
    // ---------------- input (LotScreen: pie menu, dialogs, panels, cursor, touch view)
    AppInput passive;
    passive.PointerCancelled = in.PointerCancelled;
    if(_Cfg.Desktop){
        // A modal consumes actions, not the physical pointer's position/focus.
        passive.DesktopPointer=in.DesktopPointer;
        passive.TouchX=in.TouchX;passive.TouchY=in.TouchY;
    }
    entryMark("flow-and-setup");
    lot.Input(flowConsumed ? passive : in, dtMs, _Time, flowConsumed || Cheats.Open);
    entryMark("input");
    const bool pausing = Speed != 0 && lot.Speed == 0;
    Speed = lot.Speed;
    if (auto machine = s.VM(); machine && machine->TS1) {
        // The DVD's Live panel samples the lot models (4b1de9) before
        // changing the manual pause flag. Preserve that pose and its
        // callbacks without an extra person tick or clock advance.
        if (pausing && !machine->TS1RestrictedDispatch() &&
            lot.CurrentMode == LotScreen::Mode::Live && s.World()) {
            if (_Cfg.PortableOffscreenModel) s.RestorePortableModelPoses();
            const auto floor = s.World()->State.Level();
            const auto* architecture = s.Context()->Architecture();
            for (auto* person : s.Context()->SetToNextCache->TS1Persons) {
                auto* avatar = dynamic_cast<VMAvatar*>(person);
                if (!avatar || avatar->Dead || avatar->GhostImage) continue;
                const auto pos = avatar->Position();
                const bool onVisibleFloor = pos.Level > 0 && pos.Level <= floor &&
                    pos.TileX() > 0 && pos.TileX() < architecture->Width - 1 &&
                    pos.TileY() > 0 && pos.TileY() < architecture->Height - 1;
                const bool onStairsAbove = pos.Level == floor + 1 &&
                    avatar->GetPersonData(Model::VMPersonDataVariable::WalkingUpStairs) != 0;
                if (onVisibleFloor || onStairsAbove) avatar->SampleTS1AnimationPose();
            }
        }
        // Original HUD observation: Live0, Build1, Buy2, Options3. The
        // frontend enum uses Buy1/Build2, so its ordinal is not the VM mode.
        int16_t originalMode = 0;
        switch (lot.CurrentMode) {
        case LotScreen::Mode::Live: originalMode = 0; break;
        case LotScreen::Mode::Build: originalMode = 1; break;
        case LotScreen::Mode::Buy: originalMode = 2; break;
        case LotScreen::Mode::Options: originalMode = 3; break;
        }
        machine->SetGlobalValue(19, originalMode);
        machine->SetGlobalValue(2, int16_t(s.DisplayZoom()));
        // Mode changes do not change the player's Pause preference. Public
        // editors cannot enter Live and have no observed player pause control.
        if (s.CanEnterLive()) {
            const int16_t pause = Speed == 0 ? 1 : 0;
            // DVD46d956 clears the owner's accumulator on unpause, whereas
            // entering pause preserves it. Token credit is unaffected.
            if (machine->GetGlobalValue(17) != 0 && pause == 0) {
                _TS1Cadence.ResetOwner();
                _PortableDebt.Reset();
            }
            machine->SetGlobalValue(17, pause);
        }
    }
    lot.SetDesktopHoverModal((_LotDialog && _LotDialog->Open) || Cheats.Open);
    lot.PollTutorial();
    PickMsLast = lot.PickMsLast;
    // lot.LeaveRequested / QuitRequested are answered by LotFlow next frame (the TS1 "Save?" dialogs)

    // ---------------- simulation
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    bool inlineBatch = false;
    double start = 0, advance = 0, finish = 0;
#endif
    if (CanDeferSimulation(in, flowConsumed, dtMs, allowCameraStick)) {
        _DeferredSimulationMs = dtMs;
    } else {
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        inlineBatch = bool(_Cfg.CompletedBatch);
        if (inlineBatch) start = Now();
        // During a fresh trip the loading picture still owns the screen.
        // Finish the first charged sweep in bounded slices too. Otherwise a
        // deadline in that sweep skips all placement work until after input.
        const bool prepareArrival = setupArrival && newLot && _Cfg.PortableFramePacing &&
            _Cfg.PortableSimulationDebt && _Cfg.PortableOwnerDeadlineReached &&
            CanContinuePortableSimulation();
        const auto initialTick = prepareArrival ? s.VM()->Context->Clock->Ticks : 0;
        AdvanceLiveSimulation(s, lot, dtMs, _Cfg.VMBudgetMs, prepareArrival);
        if (prepareArrival && _TS1Cadence.RawSpeed() == 760) {
            for (int i = 1; i <= 2 && CanContinuePortableSimulation(); ++i) {
                if (s.VM()->PortableOwnerSweepPending() ||
                    s.VM()->Context->Clock->Ticks != initialTick + i) break;
                // Refresh room scores between passes just as Draw would.
                if (auto* context = s.Context()) context->PrepareVisualLighting();
                AdvanceLiveSimulation(s, lot, _TS1Cadence.Period(), _Cfg.VMBudgetMs, true);
            }
        }
        if (inlineBatch) advance = Now();
#else
        AdvanceLiveSimulation(s, lot, dtMs,_Cfg.VMBudgetMs);
#endif
        entryMark("vm");
        SaveInitialVacationVisit();
        // A newly accepted departure owns the next save.
        if (!s.VM()->Departure.caller) FlushTutorialCompletion();
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        if (inlineBatch) finish = Now();
#endif
    }

    // Android can advance the lot behind Home while SDL owns no surface.
    // Its next visible frame renders from the same up-to-date world state.
    if (!_HostSurfaceAvailable) return;

    // ---------------- render
    double t1 = Now();
#if defined(__vita__)
    namespace trace = FSO::Common::VitaLotTrace;
    const auto cameraStart = trace::Enabled ? trace::Now() : 0;
#endif
    lot.ConstrainCamera();
    if (newLot && _Cfg.FinalizePortableLotView) _Cfg.FinalizePortableLotView(s);
    // FreeSims: walls cut around the mouse. ADDED(sims): around the pointer or the stylus, whichever is in use;
    // with the pointer hidden and no touch the last cut stays.
    if (in.PointerCancelled)
        s.UpdateMouseCut(false, -1, -1);
    else if (in.DesktopPointer) {
        // A PC mouse gesture keeps the last sampled room until release.
        const bool reproject = lot.CutReproject && !flowConsumed && !Cheats.Open &&
            !in.MouseRightHeld && !in.MouseRightDown;
        if (reproject || !in.Touching || in.TouchUp)
            s.UpdateMouseCut(lot.CutFollow && !flowConsumed, in.TouchX, in.TouchY, reproject,
                             lot.CutBorderBlocked && !flowConsumed);
    } else if (lot.CutFollow) {
        s.UpdateMouseCut(true, lot.CutX, lot.CutY);
    }
    if (s.World()->State.OriginalAvatarLighting)
        s.World()->State.AvatarLightClockMs = uint32_t(uint64_t(std::max(0.0, _Time)));
#if defined(__vita__)
    if (trace::Enabled) trace::Current.CameraCut += trace::Now() - cameraStart;
#endif
    if (_Cfg.PortableGpuWorld) {
        auto& worldState=s.World()->State;
        worldState.PortablePoseBudget=_Cfg.PortablePoseBudget;
        worldState.PortablePreparedObjects=_Cfg.PortablePreparedObjects;
        worldState.PortableSpriteGroups=_Cfg.PortableSpriteGroups;
        worldState.PortableNativeStaticRoles=_Cfg.PortableNativeStaticRoles;
#if defined(__vita__)
        worldState.PortableReuseTerrainOnRoomLight=_Cfg.PortableReuseTerrainOnRoomLight;
#endif
        worldState.PortableSurfaceLighting=_Cfg.PortableSurfaceLighting;
        worldState.PortableRawObjects=_Cfg.PortableRawObjects;
        worldState.PortableRawInstances=_Cfg.PortableRawInstances;
        worldState.PortableSnapshotVersions=_Cfg.PortableSnapshotVersions;
        worldState.PortableNativeCensor=_Cfg.PortableNativeCensor;
        s.World()->PoseBatch=_Cfg.PortablePoses;
        s.World()->PublishAvatarReadModel=_Cfg.PortableAvatarReadModel;
        const auto* selected=s.SelectedSim();
        worldState.PortablePriorityAvatar=selected?selected->ObjectID:-1;
        const bool gpu=s.SceneScale()==1 && s.World()->PortableSceneSupported() &&
            (lot.CurrentMode==LotScreen::Mode::Live || lot.CurrentMode==LotScreen::Mode::Options
#if defined(__vita__) || defined(ODH_TEST_PORTABLE_EDIT_SCENE)
             || (PortableEditScene && worldState.PortableSpriteGroups &&
                 (lot.CurrentMode==LotScreen::Mode::Buy || lot.CurrentMode==LotScreen::Mode::Build))
#endif
            );
        if (!gpu && _Cfg.PortableOffscreenModel) s.RestorePortableModelPoses();
        if (!gpu && s.World()->HasPortableScene() && _Cfg.ReleasePortableGpu) _Cfg.ReleasePortableGpu();
        s.World()->EnablePortableScene(gpu);
    }
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    // The producer cannot publish this sweep. Keep the input and camera work,
    // but do not build a world or HUD that will be discarded.
    if (suppressed && _DeferredSimulationMs && s.VM()->PortableOwnerSweepPending()) {
        *suppressed = true;
        return;
    }
    double lighting = 0;
    s.Draw(inlineBatch ? &_Cfg.NowMs : nullptr, lighting);
    if (inlineBatch) _Cfg.CompletedBatch(start, advance - start, lighting, finish - advance);
#else
    s.Draw();
#endif
#if defined(__vita__)
    FSO::LotView::PortableSceneCamera drawnCamera;
    if (FSO::LotView::PortableSceneCollector::RecordCamera) {
        auto& state=s.World()->State;
        const auto center=state.CenterTile();
        drawnCamera={center.X,center.Y,int(state.Rotation()),int(state.Zoom())};
    }
#endif
    Stats.World = Now() - t1;
    entryMark("world");
    double t2 = Now();
    if (_Cfg.ShowStats) {
        char sb[128];
        snprintf(sb, sizeof sb, "vm %.1f ms (%d upd)  world %.1f  ui %.1f  pick %.1f", Stats.Vm, Stats.Updates, Stats.World, Stats.Ui, PickMsLast);
        lot.StatsLine = sb;
    }
    // DrawTop paints the complete CPU scene or clears the whole transparent
    // GPU HUD before drawing the panel. The exchanged buffer can be reused.
    _ExchangedDesktopPixels=nullptr;
    lot.Draw();
#if defined(__vita__)
    namespace hud=FSO::Common::VitaHudTrace;
    const auto modalStarted=hud::Enabled?hud::Now():0;
#endif
    if (lot.CheatRequested) { lot.CheatRequested = false; OpenCheats(); } // TS1(sims): Options panel "Cheat"
    const bool simDialogDrawn = _SimDialog->Draw(s, lot, Top, UI());
    if (lot.CurrentMode == LotScreen::Mode::Options) front::GameOptions::Get().DrawHelp(Top, dtMs);
    const bool lotDialogDrawn = _LotDialog && _LotDialog->Open && _LotDialog->Draw(UI());
#if defined(__vita__)
    if(hud::Enabled){++hud::Current.Frames;hud::Current.Modal+=hud::Now()-modalStarted;}
#endif
    Stats.Ui = Now() - t2;
    _DrawnFrame = {};
    _DrawnFrame.scene = FramePresentation::Scene::Lot;
    _DrawnFrame.house = s.HouseNumber;
#if defined(__vita__)
    _DrawnFrame.drawnCamera=drawnCamera;
#endif
    _DrawnFrame.lot_mode = static_cast<int>(lot.CurrentMode);
    _DrawnFrame.modal = simDialogDrawn || lotDialogDrawn;
    _DrawnFrame.pie = lot.Pie.IsOpen;
    if (_TraceFirstLotFrame) {
        _TraceFirstLotFrame = false;
        MarkLotOpen(LotOpenPhase::RenderComplete);
    }
    entryMark("ui");
}

// ======================================================================= frame

void App::OpenCheats() {
    if (Cheats.Open) return;
    Cheats.Show();
    Log += "cheat console\n";
}

// TS1(sims): The Sims opens its cheat box with Ctrl+Shift+C; here: hold L and R together and press SELECT. L and R
// alone rotate the lot / switch neighbourhood, so a shoulder press is held back up to 6 frames (0.1 s): if the other
// shoulder follows, it is the chord and neither acts; otherwise it is delivered (at release at the latest).
AppInput App::FilterChord(const AppInput& in0, bool& openCheats) {
    AppInput in = in0;
    openCheats = false;
    if (!_Cfg.Desktop && in.PointerCancelled) {
        _Chord = false;
        _ShoulderPending = _ShoulderFrames = 0;
        AppInput cancelled;
        cancelled.PointerCancelled = true;
        return cancelled;
    }
    const uint32_t LR = BTN_L | BTN_R;
    bool both = (in.Held & LR) == LR;
    if (both) {
        _Chord = true;
        _ShoulderPending = 0;
        in.Down &= ~LR;
        if (in.Down & BTN_SELECT) { openCheats = true; in.Down &= ~BTN_SELECT; }
        return in;
    }
    if (_Chord) { // until both shoulders are released
        if ((in.Held & LR) == 0) _Chord = false;
        in.Down &= ~LR;
        return in;
    }
    uint32_t newDown = in.Down & LR;
    in.Down &= ~LR;
    if (newDown) { _ShoulderPending |= newDown; _ShoulderFrames = 0; return in; }
    if (_ShoulderPending) {
        bool released = (in.Held & _ShoulderPending) != _ShoulderPending;
        if (released || ++_ShoulderFrames >= 6) { in.Down |= _ShoulderPending; _ShoulderPending = 0; }
    }
    return in;
}

void App::SetHostFocusEventsAvailable(bool available) {
    _Cfg.HostFocusEvents = available;
    if (_Front) _Front->SetHostFocusEventsAvailable(available);
}

bool App::HostPausesSimulation() const {
    return _Cfg.HostFocusEvents && !_HostFocused && _Front && !_Front->Settings().BackgroundSimulation;
}

bool App::ResizeDesktopCanvas(bool lot) {
    if (!_Cfg.Desktop || !_Cfg.DesktopLotWidth) return false;
    const int width = lot ? _Cfg.DesktopLotWidth : _Cfg.DesktopWidth;
    const int height = lot ? _Cfg.DesktopLotHeight : _Cfg.DesktopHeight;
    if (Top.Width == width && Top.Height == height) return false;
    Top.Resize(width,height);
    return true;
}

std::shared_ptr<const FSO::LotView::PortableSceneFrame> App::PortableWorldFrame() const {
#if defined(__vita__)
    if (_Cfg.PortableTravelLoadingVariants && _LoadTravel &&
        _DrawnFrame.scene == FramePresentation::Scene::Loading) return nullptr;
#endif
    return _Mode==Mode::Live && _Session && _Session->World() ?
        _Session->World()->PortableFrame() : nullptr;
}

void App::DisablePortableGpu() {
    _Cfg.PortableGpuWorld=false;
    if (_Cfg.ReleasePortableGpu) _Cfg.ReleasePortableGpu();
    if (_Session && _Session->World()) _Session->World()->EnablePortableScene(false);
}

bool App::ExchangePortableDesktopPixels(const std::shared_ptr<std::vector<uint32_t>>& previous) {
    if (!previous || _ExchangedDesktopPixels || !_Cfg.Desktop || !_Cfg.PortableGpuWorld ||
        !_HostSurfaceAvailable || _Mode!=Mode::Live || !_Session || !_Lot ||
        _Lot->CurrentMode!=LotScreen::Mode::Live || !_Session->World() || !_Session->World()->PortableFrame() ||
        _DesktopQuitPending || _PendingLeave || _PendingTutorialReset || _TravelPending ||
        _TravelSavePrompt!=TravelSavePrompt::None || _InitialVacationSavePending || _Saving ||
        _Lot->LeaveRequested || _Lot->QuitRequested || _Lot->CheatRequested || _Lot->Pie.IsOpen ||
        Cheats.Open || !_Session->Dialogs.empty() || (_LotDialog && _LotDialog->Open) ||
        !_Session->VM() || _Session->VM()->Departure.caller || !_Front || _Front->Picking() ||
        front::GameOptions::Get().Pending!=front::GameOptions::Action::None)
        return false;
    const auto* content=FSO::Content::Content::Get();
    const auto* hood=content?content->Neighborhood.get():nullptr;
    if (!hood || hood->GameState.PendingLotSwitch>0) return false;
    if (Top.Px.size()!=size_t(Top.Width)*Top.Height) return false;
    previous->resize(Top.Px.size());
    Top.Px.swap(*previous);
    _ExchangedDesktopPixels=previous;
    return true;
}

void App::RestoreExchangedDesktopPixels() noexcept {
    if (!_ExchangedDesktopPixels) return;
    if (Top.Px.size()==_ExchangedDesktopPixels->size())
        std::copy(_ExchangedDesktopPixels->begin(),_ExchangedDesktopPixels->end(),Top.Px.begin());
    _ExchangedDesktopPixels=nullptr;
}

void App::EnterLoadedLot(bool freshTrip) {
    _Front->EnteredLot();
    ApplyPlaySettings();
    _UpdateAccum = 0;
    _TS1Cadence = {};
    _PortableDebt.Reset();
    // A speed chosen on another lot must not override this lot's saved pause.
    CheatState::Get().SetTS1RawSimSpeed(760);
    Speed = _Session->CanEnterLive() && _Session->VM()->GetGlobalValue(17) == 0 ? 1 : 0;
    if (_Cfg.PreparePortableLotView) _Cfg.PreparePortableLotView(*_Session);
    if (_Cfg.PreparePortableLotResources) {
        _Cfg.PreparePortableLotResources(*_Session);
    }
#if defined(__vita__)
    else FSO::Files::WarmVitaSpritePayloadCache(_LoadHouse);
#endif
    _Session->World()->State.PortableNativeCensor=_Cfg.PortableNativeCensor;
    const auto warmEntry = [&] {
        if (_Cfg.PreparePortableSceneResources) _Cfg.PreparePortableSceneResources(*_Session);
        auto frame = _Session->World()->PortableFrame();
        if (frame && _Cfg.WarmPortableGpu && !_Cfg.WarmPortableGpu(std::move(frame))) DisablePortableGpu();
    };
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    bool singleEntry = false;
#endif
    if (_Cfg.PortableGpuWorld && _Session->CanEnterLive() && _Session->SceneScale()==1 &&
        _Session->World()->PortableSceneSupported()) {
        _Session->World()->State.PortablePoseBudget=_Cfg.PortablePoseBudget;
        _Session->World()->State.PortablePreparedObjects=_Cfg.PortablePreparedObjects;
        _Session->World()->State.PortableSpriteGroups=_Cfg.PortableSpriteGroups;
        _Session->World()->State.PortableNativeStaticRoles=_Cfg.PortableNativeStaticRoles;
#if defined(__vita__)
        _Session->World()->State.PortableReuseTerrainOnRoomLight=_Cfg.PortableReuseTerrainOnRoomLight;
#endif
        _Session->World()->State.PortableSurfaceLighting=_Cfg.PortableSurfaceLighting;
        _Session->World()->State.PortableRawObjects=_Cfg.PortableRawObjects;
        _Session->World()->State.PortableRawInstances=_Cfg.PortableRawInstances;
        _Session->World()->State.PortableSnapshotVersions=_Cfg.PortableSnapshotVersions;
        _Session->World()->PoseBatch=_Cfg.PortablePoses;
        _Session->World()->PublishAvatarReadModel=_Cfg.PortableAvatarReadModel;
        const auto* selected=_Session->SelectedSim();
        _Session->World()->State.PortablePriorityAvatar=selected?selected->ObjectID:-1;
        _Session->World()->EnablePortableScene(true);
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        // The final warm-up uses the camera after LiveFrame. There is no
        // pointer to pick during a trip's initial, synthetic input frame.
        singleEntry = _Cfg.PortableWarmFinalEntry && _Cfg.PortableControls &&
            _Cfg.Desktop && _HostSurfaceAvailable && !_Lot && _Session->Dialogs.empty() &&
            _TravelFrom > 0 && _TravelFrom != _LoadHouse &&
            Engine::Utils::VMTS1Travel::IsMagicTownVisitLot(_LoadHouse);
        if (!singleEntry)
#endif
            _Session->Draw();
        if (!_Cfg.PortableWarmFinalEntry) warmEntry();
    }
    _Mode = Mode::Live;
    ResizeDesktopCanvas(true);
    FSO::Files::LoadProgress::Step("lot " + std::to_string(_LoadHouse) + ": first frame");
    _TraceFirstLotFrame = _Cfg.LotOpenProbe != nullptr;
    MarkLotOpen(LotOpenPhase::BeforeRender);
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    AppInput entry;
    if (singleEntry) entry.TouchX = entry.TouchY = -1;
    LiveFrame(entry, 0, nullptr, false, singleEntry && freshTrip && _Cfg.PortableArrivalSetup);
#else
    LiveFrame(AppInput(), 0);
#endif
    if (_Cfg.PortableWarmFinalEntry && _Mode == Mode::Live && _Session &&
        _Session->World()->HasPortableScene() && _Session->World()->PortableFrame()) warmEntry();
    FSO::Files::LoadProgress::Step("lot " + std::to_string(_LoadHouse) + ": playing");
}

void App::Frame(const AppInput& inRaw, double dtMs) {
    FrameInternal(inRaw, dtMs, nullptr);
}

void App::FrameInternal(const AppInput& inRaw, double dtMs, bool* suppressed, bool allowCameraStick) {
    RunDeferredSimulation();
    CompleteDeferredSimulation();
    Canvas::EndTransparentFrame();
    Top.InvalidateHudCoverage();
    struct EndOverlay {
        App& Owner;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        bool hold = false;
#endif
        ~EndOverlay() {
            Canvas::EndTransparentFrame();
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
            if (hold) return;
#endif
            Owner.RestoreExchangedDesktopPixels();
        }
    } endOverlay{*this};
    const auto previousDrawnFrame = _DrawnFrame;
    _DrawnFrame = {};
    _Time += dtMs;
    double t0 = Now();
#ifndef __3DS__
    bool enteredLot = false;
#endif
    Mode frameMode = _Mode; // TS1(sims) hardware pass: the slow-frame log line names the screen the frame started on
    Stats = FrameStats();
    // TS1(sims): the cheat console (app/ui/UICheatConsole.h) in the neighbourhood and on a lot
    bool chord = false;
    const bool resized = ResizeDesktopCanvas(_Mode == Mode::Live && (!_Front || !_Front->Picking()));
    AppInput in = FilterChord(inRaw, chord);
    if (resized) {
        // Edges sampled in the preceding geometry must never hit a new screen.
        in = AppInput();
        in.DesktopPointer = true;
        in.PointerCancelled = true;
        in.TouchX = in.TouchY = -1;
        chord = false;
    }
#ifndef __3DS__
    if (in.QueueTouchCancel && PortableReadingArea().Contains(in.TouchX, in.TouchY))
        in.QueueTouchCancel.reset();
    if (in.LiveTouchPick && PortableReadingArea().Contains(in.TouchX, in.TouchY)) {
        in.LiveTouchPick.reset();
        in.TouchDown = in.Touching = false;
    }
#endif
    if (_Cfg.Desktop && in.MouseRightDown && !in.TouchCamera) in.Down |= BTN_B;
    if (_DesktopQuitPending && _Mode != Mode::Loading) {
        _DesktopQuitPending = false;
        if (_Mode == Mode::Error || _Mode == Mode::LotLoadNotice) { QuitRequested = true; return; }
        if (_Lot) {
            _Lot->QuitRequested = true;
            _DesktopLotCloseRequested = true;
        }
        else if (_Mode == Mode::Front && _Front &&
                 (_Front->CurrentState() == front::FrontEnd::State::Intro ||
                  _Front->CurrentState() == front::FrontEnd::State::Loading)) {
            // No live session or unsaved household exists during initial boot.
            QuitRequested = true;
            return;
        } else in.Down |= BTN_START;
    }
    bool cheatScreen = (_Mode == Mode::Front && _Front && _Front->CurrentState() == front::FrontEnd::State::Neighbourhood) || (_Mode == Mode::Live && _Lot);
    if (chord && cheatScreen) { if (Cheats.Open) Cheats.Close(); else OpenCheats(); }
    if (!cheatScreen && Cheats.Open) Cheats.Close();
    if (Cheats.Open) {
        // A key may have been queued before the cheat text owner opened.
        in.DesktopAction = DesktopCommand::None;
        Cheats.S = _Mode == Mode::Live ? _Session.get() : nullptr;
        Cheats.L = _Mode == Mode::Live ? _Lot.get() : nullptr;
        Cheats.FE = _Front.get();
        Cheats.Log = &Log;
        if (Cheats.Update(in)) { in.Down &= ~(uint32_t)(BTN_A | BTN_B); }
    }
#ifndef __3DS__
    if(_Front)_Front->MapAtlasAllowed=_MapAtlasEnabled&&_Mode==Mode::Front&&!Cheats.Open&&
        !(_LotDialog&&_LotDialog->Open);
#endif
    const auto drawLotLoadNotice = [&] {
        _Front->Frame(AppInput{}, dtMs, Top, UI());
        _DrawnFrame = _Front->DrawnFrame();
        _DrawnFrame.modal = _LotDialog->Draw(UI());
    };
    switch (_Mode) {
        case Mode::Boot:
            StatusScreen("sims", "Starting...");
            break;
        case Mode::Error:
            if (_Cfg.Desktop) {
                if (_Front && _Front->CurrentState() == front::FrontEnd::State::Neighbourhood &&
                    _LotDialog && _LotDialog->Open) {
                    _Front->Frame(AppInput{}, dtMs, Top, UI());
                    _LotDialog->Update(in);
                    if (_LotDialog->Open) _LotDialog->Draw(UI());
                } else {
                    StatusScreen("OpenDollhouse", _Error);
                }
                break;
            }
            StatusScreen("sims", _Error + "  (START quits)");
            if (in.Down & BTN_START) QuitRequested = true;
            if ((in.TouchDown || (in.Down & BTN_A)) && _Front) { _Front->ReturnFromLot(-1, -1, false); _Mode = Mode::Front; }
            break;
        case Mode::Front:
            FrontFrame(in, dtMs);
            if (_Mode == Mode::Loading && _Front->ShouldRetainLotLoadingFrame(_LoadHouse, _LoadTravel))
                _DrawnFrame = previousDrawnFrame;
            break;
        case Mode::LotLoadNotice:
            _LotDialog->Update(in);
            if (_LotDialog->Open) {
                drawLotLoadNotice();
            } else {
#ifndef __3DS__
                enteredLot = _Cfg.Desktop;
#endif
                EnterLoadedLot();
            }
            break;
        case Mode::Loading: {
            const bool retainFrame = _Front->ShouldRetainLotLoadingFrame(_LoadHouse, _LoadTravel);
            if (retainFrame) _DrawnFrame = previousDrawnFrame;
            // Retained residential canvas, or the expansion packs' vehicle loading art.
            if (_LoadFrames == 0) {
                _TraceFirstLotFrame = false;
                MarkLotOpen(LotOpenPhase::Requested, _LoadTravel || _LoadReturningHome);
                _Front->BeginLotLoading();
                _LastAudioPump = Now();
            }
            if (_LoadTravel) _Front->DrawTravelLoading(_LoadHouse, _TravelFrom, Top, UI(), _TravelLoadingVariant);
            else _Front->DrawLotLoading(_LoadHouse, Top, UI());
            if (!retainFrame) {
                _DrawnFrame.scene = FramePresentation::Scene::Loading;
                _DrawnFrame.house = _LoadHouse;
            }
            if (_LoadFrames++ == 0) break; // show it before the blocking load
            MarkLotOpen(LotOpenPhase::BeginLoad);
            const bool travel = _LoadTravel || _LoadReturningHome;
            using Engine::Utils::VMTS1Travel;
            const auto* content = FSO::Content::Content::Get();
            const auto* neighbourhood = content ? content->Neighborhood.get() : nullptr;
            const auto* state = neighbourhood ? &neighbourhood->GameState : nullptr;
            // A resumed visit consumes the resume flag inside Load().
            const bool freshTrip = _LoadTravel && state && !state->ResumeVisit;
            const bool firstVacationEntry = _LoadTravel && VMTS1Travel::IsVacationLot(_LoadHouse) &&
                state && !state->ResumeVisit && state->ActiveFamily &&
                state->ActiveFamily->HouseNumber == _TravelFrom;
            auto s = std::move(_Front->PurchasedSession);
            const bool openedPurchase = s && s->HouseNumber == _LoadHouse && !travel;
            if (!openedPurchase) s = std::make_unique<LotSession>();
            s->SetOpenProbe(_Cfg.LotOpenProbe);
            if (openedPurchase) MarkLotOpen(LotOpenPhase::ReuseHouse);
            s->ApplyFreeWillPreference(_Front->Settings().FreeWill);
            s->SetHalfResolutionLot(_Cfg.HalfResolutionLot);
            std::string err;
            double tl = Now();
            const bool firstHomeEntry = !travel && _Front->Model().HasPendingHomePurchase(_LoadHouse);
            // FIX(sims) FB1: _LoadTravel stays set during the blocking load (the progress redraws show the trip's
            // picture, not the home lot's), cleared once the load returns
            bool loaded = false;
            bool outOfMemory = false;
            // TS1(sims): any exception (std::bad_alloc on the 3DS) ends on the error screen + log.txt instead of
            // retrying the load every frame
            const bool separateLotCanvas=_Cfg.Desktop&&_Cfg.DesktopLotWidth;
            const int lotWidth=separateLotCanvas ? _Cfg.DesktopLotWidth : Top.Width;
            const int lotHeight=separateLotCanvas ? _Cfg.DesktopLotHeight : Top.Height;
            try {
                loaded = openedPurchase ? s->ActivateOpenedHouse(lotWidth, lotHeight, _Cfg.ScrollBuffer, err,
                                                                 false, firstHomeEntry)
                                   : s->Load(_LoadHouse, lotWidth, lotHeight, _Cfg.ScrollBuffer, err,
                                             travel, firstHomeEntry);
                if (loaded && firstHomeEntry) loaded = _Front->Model().CompleteHomeEntry(_LoadHouse, err);
            }
            catch (std::bad_alloc&) {
                outOfMemory = true;
                MarkLotOpen(LotOpenPhase::Failed, 1);
                err = "Out of memory while loading house " + std::to_string(_LoadHouse) + " (step: " + _LoadStep + ")";
            }
            catch (std::exception& e) { err = std::string("Lot load failed: ") + e.what() + " (step: " + _LoadStep + ")"; }
            _LoadTravel = false;
            _LoadReturningHome = false;
            if (!loaded) {
                if (!outOfMemory) MarkLotOpen(LotOpenPhase::Failed);
                s.reset(); // Release all VM references before the normal neighbourhood reload.
                FSO::Files::LoadProgress::Step("FATAL: " + err);
                _Error = err;
                Log += "lot load failed: " + err + " [lot " + std::to_string(_LoadHouse) +
                    (travel ? ", travel]\n" : ", map]\n");
                _Mode = Mode::Error;
                if (_Cfg.Desktop && _Front && _LotDialog) {
                    _Front->ReturnFromLot(-1, -1, false);
                    auto& strings = front::FrontStrings::Get();
                    _LotDialog->Show(strings.Get(131, 10, "Error"), _Error,
                        { strings.Get(152, 0, "OK") }, [this](int) { _Mode = Mode::Front; });
                }
                break;
            }
            if (travel && VMTS1Travel::IsVacationLot(_TravelFrom) && !s->Family.empty()) {
                auto content = FSO::Content::Content::Get();
                auto* hood = content ? content->Neighborhood.get() : nullptr;
                auto* family = hood ? hood->GameState.ActiveFamily : nullptr;
                if (family && family->HouseNumber == _LoadHouse) {
                    const auto id = int16_t(family->ChunkID);
                    const auto& visits = hood->GameState.SavedVisits;
                    const auto visit = visits.find(id);
                    const bool resumable = s->LoadedHousePath == VMTS1LotSaver::UserHousePath(int16_t(_LoadHouse)) &&
                        s->Family.size() == family->FamilyGUIDs.size() && visit != visits.end() &&
                        std::all_of(visit->second.Party.begin(), visit->second.Party.end(), [&](uint32_t guid) {
                            return std::any_of(s->Family.begin(), s->Family.end(), [guid](const VMAvatar* sim) {
                                return sim && sim->Object && sim->Object->GUID == guid &&
                                    VMTS1Travel::HasPendingVacationArrival(*sim);
                            });
                        });
                    if (resumable) {
                        std::string error;
                        bool completed = false;
                        try {
                            completed = FSO::Content::TS1::TS1NeighbourhoodWriter::CompleteVacationReturn(
                                *hood, id, int16_t(_TravelFrom), error);
                        } catch (const std::exception& ex) {
                            error = ex.what();
                        }
                        if (!completed) Log += "travel: home opened; kept recoverable vacation return: " + error + "\n";
                        else Log += "travel: completed vacation return in the neighborhood\n";
                    } else {
                        Log += "travel: retained the saved return for an incomplete home arrival\n";
                    }
                }
            }
            char lb[128]; snprintf(lb, sizeof lb, "loaded house %d in %.0f ms, %zu Sims\n", _LoadHouse, Now() - tl, s->Family.size());
            Log += lb;
            _Session = std::move(s);
            MarkLotOpen(LotOpenPhase::SessionReady, static_cast<uint32_t>(_Session->Family.size()));
            _InitialVacationSavePending = firstVacationEntry;
            if (_Session->HasMissingPublicEditorObjects() &&
                _Front->CurrentState() == front::FrontEnd::State::Neighbourhood) {
                auto& strings = front::FrontStrings::Get();
                _LotDialog->Show(strings.Get(153, 17, "Missing Objects!"),
                    strings.Get(153, 16, "Some objects in the house could not be loaded."),
                    { strings.Get(152, 0, "OK") }, [](int) {});
                _Front->RequestedLot = -1;
                _Mode = Mode::LotLoadNotice;
                drawLotLoadNotice();
                break;
            }
#ifndef __3DS__
            enteredLot = _Cfg.Desktop;
#endif
            EnterLoadedLot(freshTrip);
            break;
        }
        case Mode::Live:
            LiveFrame(in, dtMs, suppressed, allowCameraStick);
            break;
    }
    if (_HostSurfaceAvailable && Cheats.Open && (_Mode == Mode::Live || _Mode == Mode::Front)) {
        Cheats.Draw(Top, _Time);
        _DrawnFrame.cheats = true;
    }
#ifndef __3DS__
    const double entryAudioStart = enteredLot ? Now() : 0;
    const auto entryAudioClock = enteredLot ? std::clock() : std::clock_t(-1);
#endif
    AudioFrame(dtMs);
    Stats.Total = Now() - t0;
#ifndef __3DS__
    if (enteredLot) {
        const auto endClock = std::clock();
        const double clockMs = entryAudioClock != std::clock_t(-1) && endClock != std::clock_t(-1) && endClock >= entryAudioClock
            ? (double(endClock) - double(entryAudioClock)) * 1000.0 / CLOCKS_PER_SEC : -1;
        std::printf("[lot-entry] house=%d phase=outer-audio wall_ms=%.3f c_clock_ms=%.3f app_total_ms=%.3f\n",
            _LoadHouse, Now() - entryAudioStart, clockMs, Stats.Total);
    }
#endif
    // TS1(sims) hardware pass: a frame that blocked for over a second (a load without step lines, a stall) is named
    // in log.txt with the screen it happened on
    if (_Cfg.LogSteps && Stats.Total > 1000) {
        static const char* modes[] = { "boot", "front end", "loading", "live", "error", "lot load notice" };
        std::string where = modes[(int)frameMode];
        if (_Mode == Mode::Front && _Front) where += _Front->InSubScreen() ? " (sub screen)" : "";
        if (_Mode == Mode::Live && _Lot) where += " (lot mode " + std::to_string((int)_Lot->CurrentMode) + ")";
        std::printf("[%8.3f s]   slow frame: %.2f s in %s, last step '%s'\n", (Now() - _LoadT0) / 1000.0, Stats.Total / 1000.0, where.c_str(), _LoadStep.c_str());
        std::fflush(stdout);
        _LastLogLine = Now();
    }
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    // An incomplete sweep produced no canvas. Keep the published allocation
    // pinned until DrawTop replaces every pixel or the producer exits. Only
    // opt out of restoration after input, audio and cleanup have succeeded.
    endOverlay.hold = _HoldSkippedCanvas && suppressed && *suppressed &&
        _ExchangedDesktopPixels && CanContinuePortableSimulation();
#endif
}

void App::PumpLoadAudio() {
    // FIX(sims) FB1: called from the loader's step / progress reports only (never from inside a file operation: a HIT
    // tick may open sound archives through the file pool). GameAudio::Update catches up at most 1/4 s per call.
    double now = Now();
    double dt = now - _LastAudioPump;
    if (dt < 30) return;
    _LastAudioPump = now;
    auto& ga = simaudio::GameAudio::Get();
    if (!ga.Ready()) return;
    dt = std::min(dt, 1000.0);
    while (dt > 0) { double d = std::min(dt, 250.0); ga.Update(d); dt -= d; }
}

static const char* LotAmbience(int house) {
    if (house == 28 || house == 29 || (house >= 46 && house <= 48))
        return "setambience_beach";
    if ((house >= 21 && house <= 30) || (house >= 43 && house <= 45))
        return "setambience_park";
    if (house >= 90 && house <= 92) return "setambience_magictown";
    return "setambience_backyard";
}

void App::RefreshLotAmbience() {
    if (!_Session) return;
    simaudio::GameAudio::Get().PlayUI(LotAmbience(_Session->HouseNumber));
    _LastAmbienceUpdate = -1e9;
}

static int ViewOutsidePercent(LotSession& lot) {
    const auto* context = lot.Context();
    auto* world = lot.World();
    if (!context || !world) return 0;
    auto& space = world->State.WorldSpace;
    if (space.TilePxWidth <= 0 || space.TilePxHeightHalf <= 0) return 0;
    const int columns = int(space.WorldPxWidth / space.TilePxWidth);
    const int rows = int(space.WorldPxHeight / space.TilePxHeightHalf);
    const auto origin = space.GetTileAtPosWithScroll({0, 0});
    const auto delta = space.GetTileFromScreen({space.TilePxWidth, 0});
    int total = 0, outside = 0;
    for (int row = 0; row < rows; ++row) {
        const auto start = origin + space.GetTileFromScreen({
            (row % 2) * space.TilePxWidthHalf, row * space.TilePxHeightHalf
        });
        for (int column = 0; column < columns; ++column) {
            using FSO::LotView::Model::LotTilePos;
            const auto tile = start + delta * float(column);
            const auto position = LotTilePos(int16_t(std::floor(tile.X * 16)),
                                            int16_t(std::floor(tile.Y * 16)), world->State.Level());
            const auto room = context->GetEnvironmentRoomAt(position);
            if (room < 0 || size_t(room) >= context->EnvironmentRooms.size()) continue;
            ++total;
            if (context->EnvironmentRooms[room].Outside) ++outside;
        }
    }
    return total ? outside * 100 / total : 0;
}

// Sound (src/audio/README.md): runs the HIT VM, and follows the screen with the music like TS1 (neighbourhood
// tune in the chooser, fading that tune for house entry, no score in live mode, buy/build music), plus the speed clicks and
// the pie menu's pop. Edge-triggered, so screens that call GameAudio themselves are not overridden every frame.
void App::AudioFrame(double dtMs) {
    auto& ga = simaudio::GameAudio::Get();
    const bool hostUnfocused = _Cfg.HostFocusEvents && !_HostFocused;
    const bool pickingDestination = _Front && _Front->Picking();
    const bool manuallyPaused = _Mode == Mode::Live && _Lot && _Lot->CurrentMode == LotScreen::Mode::Live &&
                                Speed == 0 && !pickingDestination;
    // Regional ambience stops dispatching events while the desktop window is unfocused.
    ga.SetAmbienceInhibited(hostUnfocused || manuallyPaused);
    ga.Update(dtMs);
    if (!ga.Ready()) return;
    if (_Mode != _AudioMode) {
        // Mode::Front: the front end plays its own screens' music (front/FrontAudio.cpp)
        if (_Mode == Mode::Loading) {
            // Clicking a home to resume a saved vacation fades the map score
            // without opening the destination picker.
            const bool resumeVacationFromMap = _LoadTravel && _AudioMode == Mode::Front &&
                Engine::Utils::VMTS1Travel::IsVacationLot(_LoadHouse);
            if (resumeVacationFromMap || (!_LoadTravel && _Front && !_Front->CommunityLotLoading(_LoadHouse)))
                ga.SetMusicMode(simaudio::MusicMode::Fade);
            else if (!_LoadTravel && _Front && _Front->Model().CurrentArea == front::Area::StudioTown)
                ga.SetMusicMode(simaudio::MusicMode::Buy);
            else if (_LoadTravel && _AudioMode == Mode::Live &&
                     Engine::Utils::VMTS1Travel::IsMagicTownVisitLot(_LoadHouse) &&
                     ga.CurrentMusicMode() != simaudio::MusicMode::MagicTown)
                ga.SetMusicMode(simaudio::MusicMode::Fade);
            // Other visits keep the score already chosen by the picker or
            // departure flow. The Magic Town visitor's river and score last
            // through balloon loading and transition at the first Live mode.
            // The startup loop belongs to the initial load.
        } else if (_Mode == Mode::Live && (!pickingDestination || !_Front->PickerHasAmbience())) {
            RefreshLotAmbience();
        }
        _AudioMode = _Mode;
        _AudioLotMode = -1;
        _AudioSpeed = -1;
        _AudioPie = false;
    }
    if (_Mode == Mode::Live && _Lot) {
        int lm = (int)_Lot->CurrentMode;
        const bool enteringOptions = !pickingDestination && lm != _AudioLotMode &&
                                     _Lot->CurrentMode == LotScreen::Mode::Options;
        // The destination picker owns the score, including when restored during lot entry.
        if (!pickingDestination && lm != _AudioLotMode) {
            if (_Lot->CurrentMode == LotScreen::Mode::Live) {
                ga.SetMusicMode(simaudio::MusicMode::Live);
                if (_AudioLotMode == int(LotScreen::Mode::Options)) ga.SetAmbiencePlaying(true);
                _LastAmbienceUpdate = -1e9;
            }
            else if (_Lot->CurrentMode == LotScreen::Mode::Buy) ga.SetMusicMode(simaudio::MusicMode::Buy);
            else if (_Lot->CurrentMode == LotScreen::Mode::Build) ga.SetMusicMode(simaudio::MusicMode::Build);
            else if (_Lot->CurrentMode == LotScreen::Mode::Options) ga.SetAmbiencePlaying(false);
            _AudioLotMode = lm;
        }
        if (_Lot->CurrentMode == LotScreen::Mode::Live && _Session && _Session->VM() &&
            !pickingDestination && Now() - _LastAmbienceUpdate >= 250.0) {
            _LastAmbienceUpdate = Now();
            ga.SetAmbiencePosition(ViewOutsidePercent(*_Session), _Session->VM()->Context->Clock->Hours);
        }
        if (_AudioSpeed >= 0 && Speed != _AudioSpeed) ga.SpeedChanged(_AudioSpeed, Speed);
        _AudioSpeed = Speed;
        if (_Lot->Pie.IsOpen && !_AudioPie) ga.PlayUI("ui_piemenu_appear");
        _AudioPie = _Lot->Pie.IsOpen;
        // Lot-owned sounds follow the simulation pause. A blocking dialog stays
        // separate so its cue can continue.
        // (VM::Update pauses on SpeedMultiplier, but the app stops calling it while paused.)
        const bool paused = Speed == 0 || _Lot->CurrentMode != LotScreen::Mode::Live || HostPausesSimulation();
        const bool pauseChanged = paused != _AudioLotPaused;
        if ((pauseChanged || enteringOptions) && _Session && _Session->VM()) {
            // A travel picker can detach a voice while its fade is pending.
            if (pauseChanged) ga.Mixer()->SetObjectFadesPaused(paused);
            for (auto ent : _Session->VM()->Entities) {
                for (auto& snd : ent->SoundThreads) {
                    if (!snd.Sound) continue;
                    if (pauseChanged) {
                        if (paused) snd.Sound->Pause();
                        else snd.Sound->Resume();
                    }
                    if (enteringOptions) {
                        if (auto* station = dynamic_cast<FSO::HIT::HITTVOn*>(snd.Sound.get()))
                            station->DiscardRadioTrack();
                    }
                }
            }
            _AudioLotPaused = paused;
        }
    } else _AudioLotPaused = false;
}

// ======================================================================= scripting helpers

bool App::ScriptHousePos(int houseNumber, int& x, int& y) {
    if (_Front && _Front->Picking()) return _Front->ScriptPickLotPos(houseNumber, x, y); // lot selection map
    if (!_Front || (_Mode != Mode::Front && _Mode != Mode::Boot)) return false;
    return _Front->ScriptLotPos(houseNumber, x, y);
}

bool App::ScriptObjectPos(const std::string& name, int& x, int& y, std::string* found) {
    if (!_Lot) return false;
    return _Lot->ScriptObjectPos(name, x, y, found);
}

bool App::ScriptPieItemPos(const std::string& text, int& x, int& y) { return _Lot && _Lot->Pie.FindItem(text, x, y); }

bool App::ScriptButtonPos(const std::string& id, int& x, int& y) {
    if (_Mode == Mode::Front) return _Front && _Front->ScriptButtonPos(id, x, y);
    if (_Front && _Front->Picking()) return _Front->ScriptPickButtonPos(id, x, y);
    if (id.rfind("simdlg", 0) == 0 && _SimDialog) return _SimDialog->ButtonPos(atoi(id.c_str() + 6), x, y);
    if (_LotDialog && _LotDialog->Open && id.rfind("dlg", 0) == 0) return _LotDialog->ButtonPos(atoi(id.c_str() + 3), x, y);
    return _Lot && _Lot->ScriptButtonPos(id, x, y);
}

std::string App::DescribeQueue() {
    return _Lot ? _Lot->DescribeQueue() : std::string();
}

}
