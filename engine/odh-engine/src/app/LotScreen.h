/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — everything on screen while a lot is loaded: FreeSims UILotControl (the lot, its cursor, the pie
// menu, dialogs) + UIUCP (the control panel: mode buttons, clock, speed, funds) + the mode panels UILiveMode,
// UIBuyMode, UIBuildMode and the options panel.
//
// ADDED(sims) — the dual screen:
//   top (400x240)    the lot, with TS1's overlays: action queue (top left), plumbob, thought/speech balloons
//                    (UIHeadlineRenderer), money pop-ups, the hand cursor, buy/build tooltips (cost, placement error)
//   bottom (320x240) the control panel: the gadget column on the left (mode buttons, speed, clock, funds, mood)
//                    and the active mode's panel on the right. Where the stylus has to touch the lot (live mode
//                    picking, placing objects, drawing walls) the panel shows a scaled "touch view" of the top screen.
// Buttons: circle pad = hand cursor on the top screen (edge scroll), A = click at the cursor (hold + move = drag),
// C-stick = scroll, L/R rotate, d-pad up/down zoom, ZL/ZR floors, SELECT walls, X pause, Y centre / rotate the held
// object, START = options, B = cancel.
#pragma once
#include <cstdint>
#include <array>
#include <optional>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "app/Canvas.h"
#include "app/Input.h"
#include "app/LotSession.h"
#include "app/PieMenu.h"
#include "app/UIStrings.h"
#ifndef __3DS__
#include "app/ui/DesktopCamera.h"
#endif

namespace FSO { namespace SimAntics { class VMEntity; class VMAvatar; } }

namespace simapp {

enum class ButtonState;
class UILiveMode;
class UIBuyMode;
class UIBuildMode;
class UIOptionsPanel;
class UIObjectHolder;

class LotScreen {
public:
    static const int TOP_W = 400, TOP_H = 240, BOT_W = 320, BOT_H = 240;
    enum class Mode { Live = 0, Buy = 1, Build = 2, Options = 3 };

    LotScreen(LotSession* session, UIStrings* str, Canvas* top, Canvas* bottom, bool desktop = false);
    ~LotScreen();

    /// Input for one frame (before the app runs the simulation at EffectiveSpeed()).
    void Input(const AppInput& in, double dtMs, double timeMs, bool frontInputCaptured = false);
    void PollTutorial();
    /// Both screens (after the simulation and World::Draw).
    void Draw();

    bool Desktop = false;
    bool PortableControls = false;
    bool DesktopHostPaused = false;
    // PC help and the compact tutorial lesson can leave the lot controls live.
    bool DesktopPendingHelpOnly = false;
    bool HasModalSimDialog() const {
        if (S->Dialogs.empty()) return false;
        if (DesktopPendingHelpOnly) return false;
        if (Desktop) return true;
        const auto& dialog = S->Dialogs.front();
        return dialog.Type != 4 || !dialog.Tutorial || dialog.Block;
    }
    bool CompactLivePanelOpen() const { return TutorialLivePanelOpen; }
    Rect PortableReadingArea() const;
    bool AllowsPortableWorldTouch(int x, int y) const;
#ifndef __3DS__
    std::optional<QueueTouchTarget> PortableQueueTouchTarget(int x, int y) const;
    bool DesktopVisibleQueueAt(int x, int y) const;
#endif
    LiveTouchTarget CaptureLiveTouch(int x, int y);
    bool HasContinuousTerrainTool() const;
    void DrawDesktop();
    std::string DesktopCameraCursorPath() const;
#ifndef __3DS__
    void ApplyDesktopCameraMotion(const original::DesktopCameraMotion& motion);
    bool DesktopWorldPointer(int x, int y) const;
    original::DesktopCamera Camera;
    std::string CameraCursor;
#endif
    // PC hover presentation receives real catalog identity and geometry. Offers
    // are collected during draw and resolved once, including an empty frame.
    void OfferDesktopHover(const std::string& name,const std::string& identity,
        const std::string& context,uint64_t selection,const Rect& bounds,uint32_t foreground=RGBA(0,0,0));
    // Authored nonmodal description, sharing the same hover ownership/lifetime.
    void OfferDesktopHelp(const std::string& title,const std::string& description,
        const std::string& identity,const std::string& context,uint64_t selection,const Rect& bounds,
        const std::string& illustration={},const std::array<std::uint32_t,2>& objects={},bool selectedPortrait=false);
    void SetDesktopHoverModal(bool modal);
    bool CompactWorldPointerOwned() const;
    void SetCompactObjectHover(bool hit);
    void ClearCompactObjectHover();
    void ToggleDesktopHelp(const std::string& title,const std::string& description,
        const std::string& identity,const std::string& context,const std::string& illustration,
        uint64_t selection=0,const std::array<std::uint32_t,2>& objects={},bool selectedPortrait=false);
    void ClearDesktopSettingsHelp();
    // Presentation-only observation precedes modal dispatch. Neutral game input
    // cannot replace the physical pointer or activate a captured control.
    void ObserveDesktopPointer(const AppInput&);
    std::optional<std::array<int,2>> DesktopPointerPosition(bool modalOwner=false) const;
    std::optional<std::array<int,2>> DesktopPressOrigin() const;
    std::string DesktopPressedControl() const;
    bool DesktopButtonHovered(const Rect&) const;
    ButtonState ArtState(const Rect&,const std::string& id,bool selected=false,bool disabled=false) const;

#ifndef __3DS__
    struct DesktopHoverState;
    std::unique_ptr<DesktopHoverState> DesktopHover;
    Rect DesktopModePane() const;
    void DrawDesktopModeFade(Canvas& canvas);
    bool DesktopModeFadeActive() const;
#endif
    LotSession* S;
    UIStrings* Str;
    Canvas* Top;
    Canvas* Bottom;
    std::string* Log = nullptr;
    double Time = 0;          // ms (animations)
    int Speed = 1;            // 0..3 (TS1)
    int LastSpeed = 1;
    /// HUD selections and sim_speed share the original raw rate. Pause retains it.
    void SelectSpeedPreset(int speed);
    int OriginalRawSpeed() const;
    uint64_t OriginalRawSpeedRevision() const;
    bool LeaveRequested = false, QuitRequested = false;
    bool CheatRequested = false; // TS1(sims): the Options panel's "Cheat" button (the App opens the cheat console)
    /// TS1(sims): the funds changed without a "+§" balloon (cheats): the next TrackBudget sees no difference.
    void QuietBudget() { _LastBudget = S->Budget(); }
    Mode CurrentMode = Mode::Live;
    Mode DefaultMode() const { return S->CanEnterLive() ? Mode::Live : Mode::Buy; }
    bool DesktopBuyCollapsed = false;
    void SetMode(Mode m);
    /// TS1: time stands still in buy, build and options mode, and while a blocking dialog waits.
    int EffectiveSpeed() const;
    bool ShowsPauseLabel() const;

    // ---- shared widgets for the mode panels
    struct HitBox { Rect R; std::string Id; };
    std::vector<HitBox> Hits;           // filled while drawing the bottom screen, read by the next frame's taps
    void Hit(const Rect& r, const std::string& id) { Hits.push_back({ r, id }); }
    void OfferTutorialRelationshipTarget(const Rect& face) { TutorialRelationshipTarget=face; }
    std::string HitAt(int x, int y) const;
    /// Original-art button (UIGraphics strip) with a Theme fallback (label or icon drawer).
    void DrawArtButton(Canvas& c, const Rect& r, const std::string& art, int frames, bool selected, bool disabled,
                       const std::string& fallbackLabel, const std::string& hitId);
    void DrawPanelFrame(Canvas& c, const Rect& r);

    // the touch view: the top screen scaled into a rect of the bottom screen
    Rect ViewRect;
    float ViewScale = 0.6f;
    Canvas ViewThumb;
    Canvas::ScaleSamples ViewThumbSamples;
    uint32_t ViewFrameNo = 0;
    int ThumbInterval = 1;
    void DrawTouchView(Canvas& c, const Rect& r);
    void UpdateTouchThumbnail(const uint32_t* pixels, int width, int height, const Rect& area);
    bool ViewToTop(int bx, int by, int& tx, int& ty) const;
    void TopToView(int tx, int ty, int& bx, int& by) const;

    // pointer = top-screen "mouse" fed by the stylus in the touch view or by the cursor + A
    int CursorX = TOP_W / 2, CursorY = TOP_H / 2;
    bool CursorShown = true;
    // ADDED(sims): the pointer is only on screen while it is useful (console style): any touch on the bottom screen
    // hides it, the circle pad / C-stick / A show it again; in live mode it fades out after POINTER_HIDE_MS without
    // pad movement. CursorX/Y keep following the stylus while hidden (buy/build placement feedback, A clicks there).
    static constexpr double POINTER_HIDE_MS = 3000, POINTER_FADE_MS = 350;
    double PointerMovedAt = -1;         // Time of the last pad movement (live-mode auto hide)
    void ShowPointer();
    void HidePointer() { CursorShown = false; }
    int PointerAlpha() const;           // 0..255 (fading out at the end of the idle time in live mode)
    // ADDED(sims): where the walls are cut around the "mouse" (LotSession::UpdateMouseCut): the pointer while it is
    // shown, the stylus position while it touches the lot in the touch view; CutFollow false = keep the last cut.
    bool CutFollow = true; int CutX = TOP_W / 2, CutY = TOP_H / 2;
    bool CutReproject = false;
    bool CutBorderBlocked = false;
    struct Pointer { bool Active = false, Down = false, Held = false, Up = false, Click = false, FromTouch = false, Shift = false; int X = 0, Y = 0; uint32_t TerrainPressDelayMs = 0; };
    Pointer P;

    // money pop-ups ("+§50" floating up, TS1)
    void MoneyPopup(int amount, FSO::SimAntics::VMEntity* at);
    void MoneyPopupAt(int amount, int topX, int topY); // FIX(sims) QA2: build costs float where they were spent
    // tooltip on the top screen (cost of a wall, placement error)
    std::string TopTip; uint32_t TopTipColor = 0; int TopTipX = 0, TopTipY = 0; double TopTipUntil = 0;
    void ShowTopTip(const std::string& s, int x, int y, uint32_t color, double ms = 1500);

    // icons (catalog BMP of objects, FreeSims VMGameObject.GetIcon; Sims: the face from their character file)
    const Canvas* IconFor(FSO::SimAntics::VMEntity* e, bool queueTile = false);
    void DrawCompactQueueIcon(Canvas&, const Rect&, FSO::SimAntics::VMEntity*, bool active, bool cancelled);
    /// TS1(sims): catalogue icon / name of an object by GUID (inventory tokens are not on the lot)
    const Canvas* IconForGUID(uint32_t guid);
    std::string NameForGUID(uint32_t guid);
    const Canvas* FaceFor(FSO::SimAntics::VMAvatar* a, int frame = 0); // 0 normal, 1 hover, 2 selected (faces BMP)

    // ---- pie menu / live interactions
    PieMenu Pie;
    FSO::SimAntics::VMEntity* PieTarget = nullptr;
    bool PieGoto = false;
    float PieMarkX = -1, PieMarkY = -1;
    void OpenPieAt(int tx, int ty, const LiveTouchTarget* capture = nullptr);
    double PickMsLast = 0;
    std::function<double()> NowMs;

    std::unique_ptr<UIObjectHolder> Holder;
    std::unique_ptr<UILiveMode> Live;
    std::unique_ptr<UIBuyMode> Buy;
    std::unique_ptr<UIBuildMode> Build;
    std::unique_ptr<UIOptionsPanel> Options;

    // ---- scripting (host simulator)
    bool ScriptButtonPos(const std::string& id, int& x, int& y) const;
    bool ScriptObjectPos(const std::string& name, int& x, int& y, std::string* found);
    std::string DescribeQueue();
    void ConstrainCamera();
    void RotateCamera(int dir);
    void ZoomCamera(int dir);
    bool ShowStats = false;
    std::string StatsLine;

    static const Rect GadgetRect;   // left column of the control panel
    static const Rect PanelRect;    // right part (mode panel)
    static constexpr int CompactTutorialFooterHeight = 27;

private:
#ifndef __3DS__
    std::shared_ptr<const std::uint8_t> _LiveTouchLifetime;
#endif
    bool _CompactFrontCaptured = false;
    bool _CompactHoveredObject = false;
    uint32_t _CompactHoverScroll = 0;
    Canvas _CompactPreviousPane;
    double _CompactModeFadeStart = -1;
    bool _CompactPaneDrawn = false;
    // Vacant and public PC editors briefly show Paused when entering a mode.
    static constexpr double EditorPauseLabelDurationMs = 3000.0;
    double _EditorPauseLabelUntil = -1;
    int16_t TutorialObservedEvent = 0;
    uint32_t TutorialObservedValue = 0;
    int16_t TutorialLastControl = 0;
    int16_t TutorialLastPortrait = 0;
    bool TutorialLivePanelOpen = true;
    bool DesktopDetailsVisible() const {
        return !DesktopBuyCollapsed && (CurrentMode != Mode::Live || TutorialLivePanelOpen);
    }
    st::Point CameraViewport() const;
    std::string TutorialHighlight;
    Rect TutorialRelationshipTarget{};
    double TutorialHighlightSince=-1;
    struct Popup { int Amount; float X, Y; double Start; int SX = -1, SY = -1; };
    std::vector<Popup> _Popups;
    int _LastBudget = -1;
    bool _BudgetExplained = false;
    std::map<uint64_t, std::unique_ptr<Canvas>> _Icons;
    std::map<uint64_t, std::unique_ptr<Canvas>> _Faces;
    bool _ViewTouch = false, _ViewDragging = false, _TouchInView = false;
    std::optional<std::pair<int16_t, uint32_t>> _CompactSaleTarget;
    std::optional<LiveTouchTarget> _CompactLiveTouch;
    int _TouchStartX = 0, _TouchStartY = 0, _TouchLastX = 0, _TouchLastY = 0;
    bool _ABtnHeld = false;

    void HandleInput(const AppInput& in, double dtMs);
    void HandleButtons(const AppInput& in);
    void HandleTap(const std::string& id);
    void DrawTop();
    void DrawBottom();
    void DrawGadget(Canvas& c);
    Canvas _CompactQueueTile;
    void DrawQueueTop(FSO::SimAntics::VMAvatar* sim);
    void DrawLotScene(Canvas& scene);
    void DrawHeadlines(Canvas& scene);
    void DrawPopups();
    void DrawMoneyHeadlines();
    void DrawCursor();
    void TrackBudget();
    void DrawCheatOverlays(); // TS1(sims): tile_info, route_balloons, draw_routes
};

}
