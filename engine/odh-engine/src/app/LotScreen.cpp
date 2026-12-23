/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — see LotScreen.h
#include "app/LotScreen.h"
#include "common/VitaHudTrace.h"
#if defined(__vita__) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif
#include "app/LotScenePresentation.h"
#include "app/live/VisibleQueue.h"
#include "app/front/CompactControlText.h"
#ifndef __3DS__
#include "original_button_state.hpp"
#endif
#include "app/ui/OriginalHotkeys.h"
#ifndef __3DS__
#include "app/ui/OriginalPCUI.h"
#include "app/ui/DesktopLivePanels.h"
#include "app/ui/DesktopExpansionPanels.h"
#include "app/ui/OriginalHover.h"
#include "catalog_info_text.hpp"
#include "original_live_help.hpp"
#include "original_control_panel.hpp"
#endif
#include "app/ui/OriginalSelectedCrystal.h"
#include "app/ui/OriginalTextEncoding.h"
#include "app/front/CompactText.h"
#include <cstdlib>
#include <cstring>
#include "files/formats/iff/chunks/STR.h"
#include "app/cas/CASFamilyWriter.h"
#include "app/cas/CASSimPreview.h"
#include "app/front/FrontEnd.h"
#include "app/front/GameOptions.h"
#include "app/front/ResGraphics.h"
#include "files/formats/iff/chunks/CTSS.h"
#include "audio/GameAudio.h"
#include "app/UISounds.h"
#include "app/Font.h"
#include "app/Theme.h"
#include "app/WorldPicking.h"
#include "app/ui/UIGraphics.h"
#include "app/ui/GameText.h"
#include "app/ui/OriginalMoneyHeadline.h"
#include "app/ui/UIModePanel.h"
#include "app/ui/UIUCP.h"
#include "app/ui/UIOptionsPanel.h"
#include "app/ui/CheatState.h"
#include "simantics/engine/VMRoutingFrame.h"
#include "simantics/VMArchitecture.h"
#include "simantics/model/VMArchitectureTerrain.h"
#include "app/live/UILiveMode.h"
#include "app/live/UIHeadlineRenderer.h"
#include "app/buy/UIBuyMode.h"
#include "app/buy/UIObjectHolder.h"
#include "app/build/UIBuildMode.h"
#include "app/build/UITerrainTools.h"
#include "content/ContentManager.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMQueuedAction.h"
#include "simantics/model/VMPersonDataVariable.h"
#include "simantics/engine/VMTS1Neighbourhood.h"
#include "files/formats/iff/chunks/BMP.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "world/World.h"
#include "world/components/AvatarComponent.h"
#include "world/model/Blueprint.h"
#include <algorithm>
#ifndef __3DS__
#include "lot_camera.hpp"
#include "original_cursor_policy.hpp"
#endif
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>

namespace simapp {

using namespace FSO::SimAntics;

#ifndef __3DS__
struct LotScreen::DesktopHoverState {
    struct ManualHelp {
        std::string title,description,identity,context,illustration;
        uint64_t selection=0;
        std::array<std::uint32_t,2> objects{};
        bool selected_portrait=false;

        bool Matches(const LotScreen& lot) const {
            using Tab = UILiveMode::Tab;
            std::optional<Tab> tab;
            if (context=="needs") tab=Tab::Mood;
            else if (context=="personality") tab=Tab::Personality;
            else if (context=="relationships") tab=Tab::Relationships;
            else if (context=="career-skills") tab=Tab::Job;
            if (!tab) return lot.CurrentMode==LotScreen::Mode::Options;
            auto* sim=lot.S->SelectedSim();
            return lot.CurrentMode==LotScreen::Mode::Live && lot.Live->CurrentTab==*tab &&
                sim && !sim->Dead && uint64_t(sim->ObjectID)==selection;
        }
    };
    std::optional<ManualHelp> manual_help;
    std::string automatic_help_identity,automatic_help_context;
    std::string pressed_automatic_help_identity,pressed_automatic_help_context;
    std::string dismissed_help_identity,dismissed_help_context;
    OriginalHover hover;
    Canvas previous_mode_pane;
    double mode_fade_start = -1;
    bool mode_pane_drawn = false;
    FSO::LotView::Framebuffer object_mask;
    AppInput pointer;
    std::string pressed_control;
    int16_t sale_press_target = 0;
    std::optional<std::array<int,2>> press_origin;
    std::string name,identity,context;
    std::string help_title,help_description,help_illustration,help_root;
    std::array<std::uint32_t,2> help_objects{};
    bool help_portrait=false;
    std::map<std::uint32_t,odh_host::CatalogObjectThumbnailResult> help_pictures;
    std::unique_ptr<odh_host::CatalogInfoView> help_view;
    odh_host::CatalogInfoScrollState help_scroll;
    uint64_t selection=0;
    uint32_t foreground=RGBA(0,0,0);
    Rect bounds;
    bool external_modal=false;
    bool world_hover_active=false;
    std::string live_help_drawn;
    std::string_view tutorial_click_help;
};
static uint64_t HoverKey(const std::string& value){
    uint64_t hash=14695981039346656037ULL;
    for(unsigned char c:value){hash^=c;hash*=1099511628211ULL;}
    return hash;
}
#endif
void LotScreen::ObserveDesktopPointer(const AppInput& in){
#ifndef __3DS__
    if(!Desktop||(!in.DesktopPointer&&!in.PointerCancelled))return;
    if(!DesktopHover)DesktopHover.reset(new DesktopHoverState());
    auto& h=*DesktopHover;
    if(in.TouchDown){
        // Preserve what was actually visible before this press hides hover.
        // The ordered release may be delivered by a later App::Frame.
        h.pressed_automatic_help_identity=h.automatic_help_identity;
        h.pressed_automatic_help_context=h.automatic_help_context;
    }
    auto& p=h.pointer;
    p.DesktopPointer=true;p.TouchX=in.TouchX;p.TouchY=in.TouchY;
    p.Touching=in.Touching;p.TouchDown=in.TouchDown;p.TouchUp=in.TouchUp;
    p.MouseRightDown=in.MouseRightDown;p.MouseRightHeld=in.MouseRightHeld;
    p.WheelY=in.WheelY;p.PointerCancelled=in.PointerCancelled;
    if(in.PointerCancelled){p.TouchX=p.TouchY=-1;h.sale_press_target=0;h.pressed_control.clear();h.press_origin.reset();h.pressed_automatic_help_identity.clear();h.pressed_automatic_help_context.clear();return;}
    const bool modal=HasModalSimDialog()||Pie.IsOpen||h.external_modal;
    if(modal||in.MouseRightDown){h.sale_press_target=0;h.pressed_automatic_help_identity.clear();h.pressed_automatic_help_context.clear();}
    if(modal||in.MouseRightDown||in.TouchUp||!in.Touching){h.pressed_control.clear();h.press_origin.reset();}
    if(in.TouchDown&&!modal){
        h.pressed_control=HitAt(in.TouchX,in.TouchY);
        h.sale_press_target = h.pressed_control == "hold_sell" && Holder->Holding
            ? Holder->Holding->MoveTarget : 0;
        h.press_origin=h.pressed_control.empty()?std::nullopt:std::optional<std::array<int,2>>{{in.TouchX,in.TouchY}};
    }
#else
    (void)in;
#endif
}
std::optional<std::array<int,2>> LotScreen::DesktopPointerPosition(bool modalOwner)const{
#ifndef __3DS__
    if(!Desktop||!DesktopHover)return {};
    const auto& h=*DesktopHover;const auto& p=h.pointer;
    if(p.PointerCancelled||!p.DesktopPointer||p.TouchX<0||p.TouchY<0)return {};
    if(!modalOwner&&(h.external_modal||HasModalSimDialog()||Pie.IsOpen))return {};
    return std::array<int,2>{{p.TouchX,p.TouchY}};
#else
    (void)modalOwner;return {};
#endif
}
std::optional<std::array<int,2>> LotScreen::DesktopPressOrigin()const{
#ifndef __3DS__
    if(DesktopPointerPosition()&&DesktopHover)return DesktopHover->press_origin;
#endif
    return {};
}
std::string LotScreen::DesktopPressedControl()const{
#ifndef __3DS__
    if(DesktopPointerPosition()&&DesktopHover)return DesktopHover->pressed_control;
#endif
    return {};
}
bool LotScreen::DesktopButtonHovered(const Rect& r)const{
    const auto point=DesktopPointerPosition();return point&&r.Contains((*point)[0],(*point)[1]);
}
ButtonState LotScreen::ArtState(const Rect& r,const std::string& id,bool selected,bool disabled)const{
#ifndef __3DS__
    if(Desktop)return static_cast<ButtonState>(odh_host::original_button_frame(!disabled,selected,DesktopButtonHovered(r),
        !id.empty()&&DesktopPressedControl()==id));
#else
    (void)r;(void)id;
#endif
    return disabled?ButtonState::Disabled:selected?ButtonState::Highlight:ButtonState::Normal;
}

void LotScreen::SetDesktopHoverModal(bool modal){
#ifndef __3DS__
    if(!DesktopHover)DesktopHover.reset(new DesktopHoverState());
    DesktopHover->external_modal=modal;
    if(modal){DesktopHover->hover.Clear();DesktopHover->sale_press_target=0;DesktopHover->pressed_control.clear();DesktopHover->press_origin.reset();Camera.Cancel();CameraCursor.clear();}
#else
    (void)modal;
#endif
}
bool LotScreen::CompactWorldPointerOwned() const {
    return !Desktop && !_CompactFrontCaptured && CurrentMode == Mode::Live &&
        !HasModalSimDialog() && !Pie.IsOpen && Live->_CompactDetailTitle.empty() &&
        Live->_CompactInterestTopic < 0 && !Holder->Holding;
}

void LotScreen::SetCompactObjectHover(bool hit) {
    _CompactHoveredObject = hit;
    if (hit) _CompactHoverScroll = S->PlayerScrollRevision;
}

void LotScreen::ClearCompactObjectHover() {
    _CompactHoveredObject = false;
    Live->_CursorRefresh.InvalidatePick();
}

void LotScreen::OfferDesktopHover(const std::string& name,const std::string& identity,
        const std::string& context,uint64_t selection,const Rect& bounds,uint32_t foreground){
#ifndef __3DS__
    if(!Desktop || !DesktopHover || !bounds.Contains(DesktopHover->pointer.TouchX,DesktopHover->pointer.TouchY))return;
    auto& h=*DesktopHover;h.help_title.clear();h.help_description.clear();h.help_illustration.clear();h.help_objects={};h.help_portrait=false;h.name=name;h.identity=identity;h.context=context;h.selection=selection;h.bounds=bounds;h.foreground=foreground;
#else
    (void)name;(void)identity;(void)context;(void)selection;(void)bounds;(void)foreground;
#endif
}

void LotScreen::OfferDesktopHelp(const std::string& title,const std::string& description,
        const std::string& identity,const std::string& context,uint64_t selection,const Rect& bounds,
        const std::string& illustration,const std::array<std::uint32_t,2>& objects,bool selectedPortrait){
#ifndef __3DS__
    if(title.empty() || description.empty() || !Desktop || !DesktopHover ||
       !bounds.Contains(DesktopHover->pointer.TouchX,DesktopHover->pointer.TouchY))return;
    OfferDesktopHover(title+"\n"+description,identity,context,selection,bounds);
    auto& h=*DesktopHover;h.help_title=title;h.help_description=description;h.help_illustration=illustration;h.help_objects=objects;h.help_portrait=selectedPortrait;
#else
    (void)title;(void)description;(void)identity;(void)context;(void)selection;(void)bounds;(void)illustration;(void)objects;(void)selectedPortrait;
#endif
}

void LotScreen::ClearDesktopSettingsHelp(){
#ifndef __3DS__
    if(DesktopHover){DesktopHover->manual_help.reset();DesktopHover->automatic_help_identity.clear();DesktopHover->automatic_help_context.clear();DesktopHover->pressed_automatic_help_identity.clear();DesktopHover->pressed_automatic_help_context.clear();DesktopHover->dismissed_help_identity.clear();DesktopHover->dismissed_help_context.clear();DesktopHover->hover.Clear();}
#endif
}
void LotScreen::ToggleDesktopHelp(const std::string& title,const std::string& description,
        const std::string& identity,const std::string& context,const std::string& illustration,
        uint64_t selection,const std::array<std::uint32_t,2>& objects,bool selectedPortrait){
#ifndef __3DS__
    if(!Desktop||title.empty()||description.empty())return;
    if(!DesktopHover)DesktopHover.reset(new DesktopHoverState());
    auto& h=*DesktopHover;
    const bool clickedSettingsHelp=context.rfind("settings:",0)==0&&
        ((h.automatic_help_identity==identity&&h.automatic_help_context==context)||
         (h.pressed_automatic_help_identity==identity&&h.pressed_automatic_help_context==context));
    if((h.manual_help&&h.manual_help->identity==identity&&h.manual_help->context==context&&
        h.manual_help->selection==selection)||clickedSettingsHelp){
        h.manual_help.reset();h.dismissed_help_identity=identity;h.dismissed_help_context=context;
    }else{
        h.manual_help=DesktopHoverState::ManualHelp{title,description,identity,context,illustration,selection,objects,selectedPortrait};
        h.dismissed_help_identity.clear();h.dismissed_help_context.clear();
    }
    h.automatic_help_identity.clear();h.automatic_help_context.clear();
    h.pressed_automatic_help_identity.clear();h.pressed_automatic_help_context.clear();
    h.hover.Clear();
#else
    (void)title;(void)description;(void)identity;(void)context;(void)illustration;(void)selection;(void)objects;(void)selectedPortrait;
#endif
}

static const int16_t SELECT_SIM_PARAM = -32768; // pie entry "Select <name>" (not a TTAB interaction)

const Rect LotScreen::GadgetRect(0, 0, 48, 240);
const Rect LotScreen::PanelRect(48, 0, 272, 240);

static std::string Lower(const std::string& s) {
    std::string r = s;
    for (auto& c : r) c = (char)std::tolower((unsigned char)c);
    return r;
}

static std::string FirstName(const std::string& n) {
    size_t s = n.find(' ');
    return s == std::string::npos ? n : n.substr(0, s);
}

static constexpr char TutorialRelationshipSlot[] = "tutorial_relationship_slot";
static constexpr std::pair<int16_t, const char*> TutorialControls[] = {
    {2008, "mode_buy"}, {2009, "mode_options"}, {2010, "mode_live"},
    {2011, "rotate_right"}, {2012, "rotate_left"}, {2013, "zoom_in"},
    {4500, "tab_mood"}, {4501, "tab_pers"}, {4503, "tab_job"}, {4504, "tab_rel"}
};

LotScreen::LotScreen(LotSession* session, UIStrings* str, Canvas* top, Canvas* bottom, bool desktop)
    : Desktop(desktop), S(session), Str(str), Top(top), Bottom(bottom) {
    auto content = FSO::Content::Content::Get();
    std::string root = content ? content->SimsCompleteDir : std::string(".");
    UIGraphics::Get().Init(root);
    GameText::Get().Load(root + "/GameData");
    UIHeadlineRenderer::LoadSprites(root + "/GameData");
    UIHeadlineRenderer::IconProvider = [this](VMEntity* e) { return IconFor(e); };
    Holder.reset(new UIObjectHolder(S));
    Holder->OnFunds = [this](int delta, VMEntity* at) { MoneyPopup(delta, at); };
    Live.reset(new UILiveMode(this));
    Buy.reset(new UIBuyMode(this));
    Build.reset(new UIBuildMode(this));
    Options.reset(new UIOptionsPanel(this));
    if (auto* vm = S->VM()) {
        vm->HasTS1TutorialBuyCursor = [this] {
            if (CurrentMode != Mode::Buy || !Holder->Holding || Holder->Holding->CursorTiles.empty() ||
                !P.Active) return false;
            if (!Desktop) return true;
            const auto pointer = DesktopPointerPosition();
            return pointer && (*pointer)[0] == P.X && (*pointer)[1] == P.Y;
        };
        vm->OnTS1TutorialRegistration = [this](bool registered) {
            TutorialObservedEvent = TutorialLastControl = TutorialLastPortrait = 0;
            TutorialHighlight.clear();
            TutorialHighlightSince=-1;
            TutorialLivePanelOpen = !registered;
        };
        vm->OnTS1TutorialEffect = [this](FSO::SimAntics::TS1TutorialEffect target, int16_t value, bool enabled) {
            using Effect = FSO::SimAntics::TS1TutorialEffect;
            std::string control;
            if (target == Effect::Control) {
                for (const auto& [id, key] : TutorialControls) if (id == value) { control = key; break; }
            } else if (target == Effect::RelationshipPanel) {
                // The DVD finds the first relationship child in reverse
                // insertion order. The last slot may be hidden on a short page.
                control = TutorialRelationshipSlot;
            } else if (target == Effect::ObjectControl) {
                for (size_t i = 0; i < S->Family.size(); ++i)
                    if (S->Family[i] && !S->Family[i]->Dead &&
                        FSO::SimAntics::Engine::Utils::VMTS1Neighbourhood::NeighborIDOf(S->Family[i]) == value) {
                        control = "sim" + std::to_string(i);
                        break;
                    }
            }
            if (!control.empty()) {
                TutorialHighlight = enabled ? std::move(control) : std::string();
                if(!enabled)TutorialHighlightSince=-1;
            }
        };
    }
    _LastBudget = S->Budget();
    CurrentMode = DefaultMode();
    if (S->World()) S->World()->State.BuildMode(CurrentMode==Mode::Build?2:CurrentMode==Mode::Buy?1:0);
    if (CurrentMode == Mode::Live) Live->Activate();
    else {
        Speed = 0;
        Buy->Activate();
        // Old Town opens on its primary Buy categories, including lots converted from homes.
        DesktopBuyCollapsed = Desktop && S->IsPublicEditor() &&
                              UICatalog::Get().Type != CatalogType::Community;
    }
}

LotScreen::~LotScreen() {
    if (auto* vm = S->VM()) {
        vm->HasTS1TutorialBuyCursor = {};
        vm->OnTS1TutorialRegistration = {};
        vm->OnTS1TutorialEffect = {};
    }
    Pie.Close();
    if (Holder) Holder->ClearSelected();
    UIHeadlineRenderer::IconProvider = nullptr;
}

void LotScreen::PollTutorial() {
    auto* vm = S->VM();
    if (!vm || !vm->HasTS1Tutorial()) {
        TutorialObservedEvent = 0;
#ifndef __3DS__
        if (DesktopHover) DesktopHover->tutorial_click_help={};
#endif
        return;
    }
    vm->PollTS1Tutorial([&](int16_t event, int16_t data) {
        // The DVD control-panel mode uses 0 for open and 1 for collapsed.
        if (event == 1) return int16_t(!TutorialLivePanelOpen) == data;
        if (!Desktop && Live->IsCompactTutorialDetailEvent(event))
            return CurrentMode == Mode::Live && TutorialLivePanelOpen &&
                !Pie.IsOpen && !HasModalSimDialog() && Live->CompactTutorialDetailVisible(event);
#ifndef __3DS__
        const char* helpContext = nullptr;
        switch (event) {
            case 2: helpContext = "needs"; break;
            case 9: helpContext = "relationships"; break;
            case 13: helpContext = "career-skills"; break;
            case 15: helpContext = "personality"; break;
        }
        if (DesktopHover) DesktopHover->tutorial_click_help=helpContext?helpContext:"";
        if (helpContext || event == 11) {
            if (!DesktopHover || CurrentMode != Mode::Live || !DesktopPointerPosition() ||
                DesktopHover->pointer.Touching || DesktopHover->pointer.TouchUp ||
                DesktopHover->pointer.MouseRightDown || DesktopHover->pointer.WheelY ||
                Pie.IsOpen || HasModalSimDialog() || Buy->DesktopQueryVisible || Camera.Anchor())
                return false;
            if (event == 11) {
                const auto& career=Live->_DesktopCareer;
                auto* sim=S->SelectedSim();
                return sim && !sim->Dead && Live->CurrentTab==UILiveMode::Tab::Job &&
                    career.popup.open && career.popup.visible && career.visible_sim==sim->ObjectID;
            }
            const auto& help=DesktopHover->manual_help;
            return help && help->context==helpContext && help->Matches(*this) &&
                DesktopHover->live_help_drawn==help->identity &&
                (event!=13 || !Live->_DesktopCareer.popup.open);
        }
#endif
        if (event == 4) return TutorialLastControl && TutorialLastControl == data;
        if (event == 5) return TutorialLastPortrait && TutorialLastPortrait == data;
        if (event == 8)
            return data == 4500 && CurrentMode == Mode::Live &&
                (Desktop || TutorialLivePanelOpen) && Live->CurrentTab == UILiveMode::Tab::Mood;
        uint32_t value = 0;
        switch (event) {
            case 6: value = uint32_t(S->World()->State.Rotation()); break;
            case 7: value = S->PlayerScrollRevision; break;
            default: TutorialObservedEvent = 0; return false;
        }
        if (TutorialObservedEvent != event) {
            TutorialObservedEvent = event;
            TutorialObservedValue = value;
            return false;
        }
        if (value == TutorialObservedValue) return false;
        TutorialObservedEvent = 0;
        return true;
    });
}

static UIModePanel* PanelOf(LotScreen* l) {
    switch (l->CurrentMode) {
        case LotScreen::Mode::Buy: return (UIModePanel*)l->Buy.get();
        case LotScreen::Mode::Build: return (UIModePanel*)l->Build.get();
        case LotScreen::Mode::Options: return (UIModePanel*)l->Options.get();
        default: return (UIModePanel*)l->Live.get();
    }
}

namespace {
bool BlendPreviousModePane(Canvas& canvas,const Canvas& previous,const Rect& pane,double elapsed) {
    constexpr double durationMs=333;
    if(elapsed>=durationMs||previous.Width!=pane.W||previous.Height!=pane.H||
        pane.X<0||pane.Y<0||pane.Right()>canvas.Width||pane.Bottom()>canvas.Height)return false;
    canvas.MarkHudCoverage(pane);
    const auto opacity=uint32_t(255*(1-std::max(elapsed,0.0)/durationMs))<<24;
    for(int y=0;y<pane.H;++y){
        auto* dest=canvas.Px.data()+size_t(pane.Y+y)*canvas.Width+pane.X;
        const auto* source=previous.Px.data()+size_t(y)*pane.W;
        for(int x=0;x<pane.W;++x)Canvas::BlendPx(dest[x],(source[x]&0x00ffffffu)|opacity);
    }
    return true;
}
}

#ifndef __3DS__
Rect LotScreen::DesktopModePane() const {
    // Leave the shared controls and upper trim in their current frame.
    return Rect(220, Top->Height - 95, Top->Width - 220, 95);
}

bool LotScreen::DesktopModeFadeActive() const {
    return DesktopHover && DesktopHover->mode_fade_start>=0;
}

void LotScreen::DrawDesktopModeFade(Canvas& c) {
    if (!DesktopHover) return;
    auto& desktop = *DesktopHover;
    desktop.mode_pane_drawn = true;
    if(desktop.mode_fade_start>=0&&!BlendPreviousModePane(c,desktop.previous_mode_pane,DesktopModePane(),
        Time-desktop.mode_fade_start))desktop.mode_fade_start=-1;
}
#endif

void LotScreen::SetMode(Mode m) {
    if (m == Mode::Live && !S->CanEnterLive()) return;
    if ((m == Mode::Buy || m == Mode::Build) && !S->CanEditLot()) return;
#ifndef __3DS__
    if (m != CurrentMode && Desktop && DesktopHover) {
        auto& desktop = *DesktopHover;
        desktop.mode_fade_start = -1;
        const auto frontend = front::GameOptions::Get().FE;
        if (DesktopDetailsVisible() && frontend && frontend->Settings().InterfaceEffects && desktop.mode_pane_drawn &&
            !desktop.external_modal && !HasModalSimDialog() && !Pie.IsOpen && !Camera.Anchor()) {
            desktop.hover.RestoreUnderlay(*Top);
            Top->MaterializeNativeHud();
            original::CaptureRegion(*Top, desktop.previous_mode_pane, DesktopModePane());
            desktop.mode_fade_start = Time;
        }
    }
#endif
    DesktopBuyCollapsed = false;
    if (m == Mode::Live) TutorialLivePanelOpen = true;
    if (m == CurrentMode) return;
    if(!Desktop){
        _CompactSaleTarget.reset();
        _CompactLiveTouch.reset();
        ClearCompactObjectHover();
        auto* frontend=front::GameOptions::Get().FE;
        if(_CompactPaneDrawn&&frontend&&frontend->Settings().InterfaceEffects&&
            !HasModalSimDialog()&&!Pie.IsOpen&&PanelRect.Right()<=Bottom->Width&&PanelRect.Bottom()<=Bottom->Height){
            if(_CompactPreviousPane.Width!=PanelRect.W||_CompactPreviousPane.Height!=PanelRect.H)
                _CompactPreviousPane.Resize(PanelRect.W,PanelRect.H);
            for(int row=0;row<PanelRect.H;++row)
                std::copy_n(Bottom->Px.data()+size_t(PanelRect.Y+row)*Bottom->Width+PanelRect.X,
                    PanelRect.W,_CompactPreviousPane.Px.data()+size_t(row)*PanelRect.W);
            _CompactModeFadeStart=Time;
        } else {
            _CompactPreviousPane={};
            _CompactModeFadeStart=-1;
        }
    }
    PanelOf(this)->Deactivate();
#ifndef __3DS__
    if(DesktopHover){DesktopHover->sale_press_target=0;DesktopHover->pressed_control.clear();DesktopHover->press_origin.reset();}
    Camera.Cancel();CameraCursor.clear();
#endif
    Pie.Close(); PieTarget = nullptr;
    TopTip.clear(); // FIX(sims) QA2: a buy-mode placement error ("Must place on a table or surface") stayed over live/options mode
    bool wasBuildBuy = CurrentMode == Mode::Buy || CurrentMode == Mode::Build;
    CurrentMode = m;
    if (m == Mode::Live && S->VM() && S->VM()->TS1) S->Context()->InvalidateTS1LiveRoutes();
    if (Desktop && m == Mode::Options) CutReproject = true;
    if (!S->CanEnterLive())
        _EditorPauseLabelUntil = Time + EditorPauseLabelDurationMs;
    if (S && S->World()) S->World()->State.BuildMode(m==Mode::Build?2:m==Mode::Buy?1:0);
    bool isBuildBuy = m == Mode::Buy || m == Mode::Build;
    // TS1(sims): leaving buy/build ends the "changed my mind" full refund window
    if (wasBuildBuy && !isBuildBuy) Holder->BoughtThisSession.clear();
    PanelOf(this)->Activate();
    if (Log) *Log += std::string("mode ") + (m == Mode::Live ? "live" : m == Mode::Buy ? "buy" : m == Mode::Build ? "build" : "options") + "\n";
}

void LotScreen::SelectSpeedPreset(int speed) {
    speed = std::max(0, std::min(3, speed));
    if (speed == 0) {
        if (CurrentMode == Mode::Live) {
            if (Speed != 0) { LastSpeed = Speed; Speed = 0; }
            else Speed = std::max(1, LastSpeed);
        }
        return;
    }
    LastSpeed = speed;
    // The editor changes the remembered speed without clearing manual pause.
    if (CurrentMode == Mode::Live || Speed != 0) Speed = speed;
    if (S && S->VM() && S->VM()->TS1) {
        // DVD selectors1/2/3:4425e2/46d380/46d386. Publish even when
        // reselecting the highlighted preset after a sim_speed command.
        static constexpr int raw[] = {760,760,924,994};
        CheatState::Get().SetTS1RawSimSpeed(raw[speed]);
    }
}

int LotScreen::OriginalRawSpeed() const {
    return CheatState::Get().TS1RawSimSpeed;
}

uint64_t LotScreen::OriginalRawSpeedRevision() const {
    return CheatState::Get().TS1RawSimSpeedRevision;
}

int LotScreen::EffectiveSpeed() const {
    if (!S->CanEnterLive()) return 0;
    if (!S->Dialogs.empty() && S->Dialogs.front().Block) return 0;
    if (CurrentMode != Mode::Live) return 0;            // TS1: time stands still in buy/build/options
    return Speed;
}

bool LotScreen::ShowsPauseLabel() const {
    return S->CanEnterLive()
        ? Speed == 0 || DesktopHostPaused || CurrentMode != Mode::Live
        : CurrentMode == Mode::Options || Time < _EditorPauseLabelUntil;
}

std::string LotScreen::HitAt(int x, int y) const {
    #ifndef __3DS__
    if(Desktop){auto id=OriginalPCUI::Get().ControlAt(x,y);if(!id.empty())return id;}
    #endif
    for (size_t i = Hits.size(); i-- > 0;) if (Hits[i].R.Contains(x, y)) {
        #ifndef __3DS__
        if(Desktop&&OriginalPCUI::IsControl(Hits[i].Id))continue;
        #endif
        return Hits[i].Id; // topmost = last drawn
    }
    return "";
}

// ======================================================================= shared widgets

void LotScreen::DrawPanelFrame(Canvas& c, const Rect& r) {
    c.GradientV(r.X, r.Y, r.W, r.H, RGBA(16, 24, 92), RGBA(6, 10, 60));
    c.FillRect(r.X, r.Y, r.W, 1, RGBA(120, 130, 210));
    c.FillRect(r.X, r.Bottom() - 1, r.W, 1, RGBA(0, 0, 30));
}

void LotScreen::DrawArtButton(Canvas& c, const Rect& r, const std::string& art, int frames, bool selected, bool disabled,
                              const std::string& fallbackLabel, const std::string& hitId) {
    ButtonState st = ArtState(r,hitId,selected,disabled);
    bool drawn = !art.empty() && UIGraphics::Get().DrawButton(c, art, st, r, frames);
    if (!drawn) {
        c.FillRoundRect(r, 5, disabled ? RGBA(40, 50, 80) : (selected ? theme::ButtonHi : theme::ButtonBg));
        c.StrokeRoundRect(r.X, r.Y, r.W, r.H, 5, selected ? RGBA(0, 255, 255) : theme::PanelEdge);
        if (!fallbackLabel.empty())
            DrawTextCentered(c, FontId::Small, r, Ellipsize(FontId::Small, fallbackLabel, r.W - 2), disabled ? theme::TextDim : (selected ? RGBA(0, 255, 255) : theme::TextBright));
    }
    if (!hitId.empty() && !disabled) Hit(r, hitId);
}

void LotScreen::UpdateTouchThumbnail(const uint32_t* pixels, int width, int height, const Rect& area) {
    const float scale = std::min(float(area.W) / Top->Width, float(area.H) / Top->Height);
    const int w = int(Top->Width * scale), h = int(Top->Height * scale);
    if (w <= 0 || h <= 0 || width <= 0 || height <= 0) return;
    if (ViewRect.W != w || ViewRect.H != h || ViewThumb.Width != w || ViewThumb.Height != h) {
        ViewThumb.Resize(w, h);
        ViewFrameNo = 0;
    }
    ViewRect = {area.X + (area.W - w) / 2, area.Y + (area.H - h) / 2, w, h};
    ViewScale = scale;
    if (ViewFrameNo++ % uint32_t(std::max(1, ThumbInterval)) == 0)
        ViewThumb.BlitScaled(pixels, width, height, {0, 0, w, h}, false, &ViewThumbSamples);
}

void LotScreen::DrawTouchView(Canvas& c, const Rect& area) {
    if (Desktop) { ViewRect = Rect(0,0,Top->Width,Top->Height-100); ViewScale = 1; return; }
    if (CurrentMode != Mode::Live) {
        const auto& f = S->LastFrame();
        UpdateTouchThumbnail(f.Color.data(), f.Width, f.Height, area);
    }
    const auto& r = ViewRect;
    if (ViewThumb.Width <= 0 || ViewThumb.Height <= 0) return;
    c.Blit(ViewThumb.Px.data(), ViewThumb.Width, ViewThumb.Height, r.X, r.Y, false);
    c.StrokeRect(r.X - 1, r.Y - 1, r.W + 2, r.H + 2, RGBA(90, 100, 190));
    if (CursorShown) {
        int px, py; TopToView(CursorX, CursorY, px, py);
        c.Line(px - 3, py, px + 3, py, RGBA(255, 255, 255, 200));
        c.Line(px, py - 3, px, py + 3, RGBA(255, 255, 255, 200));
    }
    Hit(r, "view");
}

bool LotScreen::ViewToTop(int bx, int by, int& tx, int& ty) const {
    if (ViewScale <= 0) return false;
    if (!Desktop && ViewRect.W > 0 && ViewRect.H > 0) {
        tx = Canvas::CenteredScaleSample(bx - ViewRect.X, Top->Width, ViewRect.W);
        ty = Canvas::CenteredScaleSample(by - ViewRect.Y, Top->Height, ViewRect.H);
        return true;
    }
    tx = (int)std::lround((bx - ViewRect.X) / ViewScale);
    ty = (int)std::lround((by - ViewRect.Y) / ViewScale);
    tx = std::max(0, std::min(Top->Width - 1, tx));
    ty = std::max(0, std::min(Top->Height - 1, ty));
    return true;
}

void LotScreen::TopToView(int tx, int ty, int& bx, int& by) const {
    if (!Desktop && ViewRect.W > 0 && ViewRect.H > 0) {
        bx = ViewRect.X + Canvas::CenteredScaleSample(tx, ViewRect.W, Top->Width);
        by = ViewRect.Y + Canvas::CenteredScaleSample(ty, ViewRect.H, Top->Height);
        return;
    }
    bx = ViewRect.X + (int)std::lround(tx * ViewScale);
    by = ViewRect.Y + (int)std::lround(ty * ViewScale);
}

void LotScreen::ShowTopTip(const std::string& s, int x, int y, uint32_t color, double ms) {
    TopTip = s; TopTipX = x; TopTipY = y; TopTipColor = color; TopTipUntil = Time + ms;
}

// ======================================================================= icons

static bool DecodeBmpChunk(FSO::Files::Formats::IFF::Chunks::BMP* bmp, Canvas& out, bool keyCorner, bool originalPC = false) {
    if (bmp == nullptr || !UIGraphics::DecodeBMP(bmp->GetData(), out) || out.Px.empty()) return false;
    if (keyCorner && originalPC) {
        // OriginalQueueView/catalogue convention: two side-by-side object
        // images, except for the full-width 127/128px catalogue pictures.
        // Only magenta is transparent. A corner colour can belong to the object.
        const int crop = out.Width * 10 > out.Height * 11 && out.Width != 127 && out.Width != 128 ? out.Width / 2 : out.Width;
        if (crop != out.Width) {
            Canvas normal(crop,out.Height);
            for(int y=0;y<out.Height;++y)
                std::copy_n(out.Px.data()+size_t(y)*out.Width,crop,normal.Px.data()+size_t(y)*crop);
            out=std::move(normal);
        }
    }
    if (keyCorner && !originalPC) {
    if (keyCorner && (out.Px[0] >> 24)) {
        uint32_t key = out.Px[0] & 0x00FFFFFFu;
        for (auto& p : out.Px) if ((p & 0x00FFFFFFu) == key) p = 0;
    }
    if (keyCorner) {
        // FIX(sims) FB1: catalogue BMP_ = button frames side by side (FreeSO UICatalogItem): keep the normal frame
        int frames = (out.Height > 0 && out.Width / out.Height > 2) ? 4 : (out.Height > 48 || out.Width == out.Height) ? 1 : 2;
        if (frames > 1) {
            int fw = out.Width / frames;
            Canvas f(fw, out.Height);
            for (int y = 0; y < out.Height; y++) for (int x = 0; x < fw; x++) f.Px[(size_t)y * fw + x] = out.Px[(size_t)y * out.Width + x];
            out = std::move(f);
        }
    }
    }
    return true;
}

const Canvas* LotScreen::IconFor(VMEntity* e, bool queueTile) {
    if (auto av = dynamic_cast<VMAvatar*>(e)) {
        // Original queue icons use BMP2004, not the separate 35x41 HUD face.
        if((Desktop || queueTile) && av->Object && av->Object->Resource) {
            // Keep the cropped queue variant independent of the full definition thumbnail.
            const uint64_t key = uint64_t(av->Object->GUID) | (uint64_t(queueTile) << 32);
            auto found=_Icons.find(key);
            if(found!=_Icons.end())return found->second.get();
            auto bmp=av->Object->Resource->Get<FSO::Files::Formats::IFF::Chunks::BMP>(2004);
            std::unique_ptr<Canvas> thumb(new Canvas());
            if(bmp && front::DecodeImage(bmp->GetData(),*thumb,true)) {
                if (queueTile && thumb->Width * 10 > thumb->Height * 11 &&
                    thumb->Width != 127 && thumb->Width != 128) {
                    Canvas cell;
                    front::Crop(*thumb, cell, 0, 0, thumb->Width / 2, thumb->Height);
                    *thumb = std::move(cell);
                }
                auto result=thumb.get();_Icons[key]=std::move(thumb);return result;
            }
        }
        return FaceFor(av,0);
    }
    auto go = dynamic_cast<VMGameObject*>(e);
    if (go == nullptr || go->Object == nullptr || go->Object->OBJ == nullptr || go->Object->Resource == nullptr) return nullptr;
    // multitile parts: the master's catalogue icon
    const uint64_t key = uint64_t(go->Object->GUID) | (uint64_t(queueTile) << 32);
    auto it = _Icons.find(key);
    if (it != _Icons.end()) return it->second.get();
    std::unique_ptr<Canvas> c(new Canvas());
    auto definition = go->MasterDefinition ? go->MasterDefinition : go->Object->OBJ;
    auto bmp = go->Object->Resource->Get<FSO::Files::Formats::IFF::Chunks::BMP>(definition->CatalogStringsID);
    if (!DecodeBmpChunk(bmp, *c, !queueTile, Desktop)) c.reset();
    auto res = c.get();
    _Icons[key] = std::move(c);
    return res;
}

const Canvas* LotScreen::IconForGUID(uint32_t guid) {
    uint64_t key = guid;
    auto it = _Icons.find(key);
    if (it != _Icons.end()) return it->second.get();
    std::unique_ptr<Canvas> c;
    auto content = FSO::Content::Content::Get();
    auto obj = content ? content->WorldObjects->Get(guid, true) : nullptr;
    if (obj != nullptr && obj->OBJ != nullptr && obj->Resource != nullptr) {
        c.reset(new Canvas());
        if (!DecodeBmpChunk(obj->Resource->Get<FSO::Files::Formats::IFF::Chunks::BMP>(obj->OBJ->CatalogStringsID), *c, true, Desktop)) c.reset();
    }
    auto res = c.get();
    _Icons[key] = std::move(c);
    return res;
}

std::string LotScreen::NameForGUID(uint32_t guid) {
    auto content = FSO::Content::Content::Get();
    auto obj = content ? content->WorldObjects->Get(guid, true) : nullptr;
    if (obj == nullptr || obj->OBJ == nullptr) return std::string();
    if (obj->Resource != nullptr) {
        if (auto ctss = obj->Resource->Get<FSO::Files::Formats::IFF::Chunks::CTSS>(obj->OBJ->CatalogStringsID)) {
            auto n = ctss->GetString(0);
            if (!n.empty()) return ToLatin1(n);
        }
    }
    return ToLatin1(obj->OBJ->ChunkLabel);
}

const Canvas* LotScreen::FaceFor(VMAvatar* a, int frame) {
    #ifndef __3DS__
    if(Desktop)return OriginalPCUI::Get().Face(a,frame);
    #endif
    if (a == nullptr || a->Object == nullptr || a->Object->Resource == nullptr) return nullptr;
    // Preserve the authored face strip. Selection highlights its surrounding UI frame.
    frame=std::clamp(frame,0,2);
    uint64_t key = (uint64_t(a->Object->GUID) << 2) | uint64_t(frame & 3);
    auto it = _Faces.find(key);
    if (it != _Faces.end()) return it->second.get();
    std::unique_ptr<Canvas> out;
    Canvas all;
    std::string source;
    auto faces=a->Object->Resource->Get<FSO::Files::Formats::IFF::Chunks::BMP>(2002);
    // Use the UI decoder, including the RLE formats supported by original character portraits.
    if (faces && front::DecodeImage(faces->GetData(),all,true) && all.Width>=3 && all.Width%3==0) {
        source="authored-faces";
        int fw = all.Width / 3;
        out.reset(new Canvas(fw, all.Height));
        for (int y = 0; y < all.Height; y++)
            for (int x = 0; x < fw; x++) out->Px[(size_t)y * fw + x] = all.Px[(size_t)y * all.Width + frame * fw + x];
    } else if (a->Avatar) {
        auto face = cas::CASSimPreview::ResidentHUDPortrait(*a->Avatar, a->IsPet());
        if (face.Width) {
            out = std::make_unique<Canvas>(std::move(face));
            source = "resident-head";
        }
    }
    if (!out) {
        auto thumbnail=a->Object->Resource->Get<FSO::Files::Formats::IFF::Chunks::BMP>(2004);
        if (thumbnail && front::DecodeImage(thumbnail->GetData(),all,true)) {
            out = std::make_unique<Canvas>(std::move(all));
            source = "authored-thumbnail";
        }
    }
    if(Desktop && Log && out) *Log+="portrait guid="+std::to_string(a->Object->GUID)+" source="+source+
        " size="+std::to_string(out->Width)+"x"+std::to_string(out->Height)+" frame="+std::to_string(frame)+"\n";
    auto res = out.get();
    _Faces[key] = std::move(out);
    return res;
}

// ======================================================================= money

void LotScreen::MoneyPopup(int amount, VMEntity* at) {
    if (amount == 0) return;
    if (CurrentMode == Mode::Build && S->VM()->TS1 && (P.Active || !Desktop) && amount < 0 && at) {
        const auto* definition = at->MasterDefinition ? at->MasterDefinition : at->Object->OBJ;
        if (definition && definition->BuildModeType == 3) {
            // The stair purchase notice uses the net charge after the floor credit.
            const auto price = UIUCP::Money(-amount);
            const int halfWidth = (TextWidth(FontId::Bold, price) + 10) / 2;
            ShowTopTip(price, (P.Active ? P.X : CursorX) + 17 + halfWidth, (P.Active ? P.Y : CursorY) - 5, RGBA(0, 0, 0), 500);
            _LastBudget = S->Budget();
            return;
        }
    }
    if (at == nullptr) at = S->SelectedSim();
    Popup p;
    p.Amount = amount; p.Start = Time; p.X = -1; p.Y = -1;
    if (at != nullptr && at->WorldUI != nullptr) {
        auto pos = at->WorldUI->DrawPosition();
        p.X = pos.X; p.Y = pos.Y;
        if (dynamic_cast<VMGameObject*>(at)) { p.X += 0.5f; p.Y += 0.5f; }
    }
    if (_Popups.size() < 6) _Popups.push_back(p);
    _LastBudget = S->Budget();
}

// FIX(sims) QA2: wall/floor/terrain costs used the selected Sim's position: off screen they piled up, cut off at the
// screen edge ("-$486" x4 at the right border). They now rise from where the stylus let go.
void LotScreen::MoneyPopupAt(int amount, int topX, int topY) {
    if (amount == 0) return;
    Popup p;
    p.Amount = amount; p.Start = Time; p.X = -1000; p.Y = -1000; p.SX = topX; p.SY = topY;
    if (_Popups.size() < 6) _Popups.push_back(p);
    _LastBudget = S->Budget();
}

void LotScreen::TrackBudget() {
    int b = S->Budget();
    if (_LastBudget < 0) { _LastBudget = b; return; }
    if (b != _LastBudget) {
        // The price over a Sim and the household ledger are separate. A fridge
        // can show a positive price while debiting that amount from the family.
        const int delta = b - _LastBudget;
        _LastBudget = b;
        if (Log) { char buf[64]; snprintf(buf, sizeof buf, "funds %+d -> %d\n", delta, b); *Log += buf; }
    }
}

// ======================================================================= input

void LotScreen::OpenPieAt(int tx, int ty, const LiveTouchTarget* capture) {
    std::vector<PieChoice> pie;
    bool isGoto = false;
    int16_t picked = 0;
    double t0 = NowMs ? NowMs() : 0;
    auto target = S->PieTargetAt(tx, ty, pie, isGoto, picked, capture);
    PickMsLast = NowMs ? NowMs() - t0 : 0;
    if (target == nullptr) { if (Log) *Log += "tap: nothing\n"; return; }
    std::string title = isGoto ? std::string("") :
        (Desktop ? ToLatin1(target->ToString()) : original::UIString(target->ToString()));
    bool titleUTF8 = !Desktop;
    if (!isGoto) if (auto* avatar = dynamic_cast<VMAvatar*>(target)) {
        title = original::PersonalLabelUTF8(avatar->Name(), avatar->PersonalTextLanguage, avatar->PersonalTextUTF8, avatar->PersonalTextAmbiguous);
        titleUTF8 = true;
    }
    // FIX(sims) REL: object names that end in a line break (D.I.Y. Bookshelf) showed "??" after the pie title
    while (!title.empty() && (unsigned char)title.back() <= 32) title.pop_back();
    // a family member: offer selecting it first (TS1 selects Sims from their portraits; here also from the lot)
    int fam = S->IndexOfFamily(target);
    if (!Desktop && fam >= 0 && fam != S->Selected) {
        PieChoice sel;
        sel.Name = std::string(front::CompactControls().select) + " " + FirstName(title);
        sel.NameUTF8 = true;
        sel.ID = 255; sel.Param0 = SELECT_SIM_PARAM;
        pie.insert(pie.begin(), sel);
    }
    if (Log) {
        char buf[256];
        snprintf(buf, sizeof buf, "tap view -> top (%d,%d): picked #%d -> %s'%s' (%zu interactions, pick %.2f ms)\n",
                 tx, ty, picked, isGoto ? "goto " : "", title.c_str(), pie.size(), PickMsLast);
        *Log += buf;
    }
    if (pie.empty()) {
        if (!isGoto && picked > 0)
            ShowTopTip(GameText::Get().UI(159, 0, "There are no actions available"), tx, ty - 14, RGBA(0, 0, 0));
        return;
    }
    PieTarget = target;
    PieGoto = isGoto;
    PieMarkX = (float)tx; PieMarkY = (float)ty;
    Pie.Desktop=Desktop;
    Pie.Open(pie, title, Rect(0, 0, Bottom->Width, Desktop?std::max(120,Bottom->Height-100):Bottom->Height),tx,ty,titleUTF8);
    Pie.SetHead(S->SelectedSim());
}

// FIX(sims) SND: FreeSims UISounds through the HIT VM (UI events keep playing while the lot's sounds are paused)
void PlayUISound(const char* evt) {
    auto& ga = simaudio::GameAudio::Get();
    if (ga.Ready()) ga.PlayUI(evt);
}

// FIX(sims) SND: FreeSims UIButton plays UISounds.Click after every button click (mode, catalogue category, sub-sort,
// page arrows, build tools, options, Sim portraits, tabs...). Not buttons there, so not here: catalogue items
// (UICatalogItem: silent, Error when unaffordable), the interaction queue (QueueDelete), the money / clock readouts;
// the hold toolbar has its own sounds (place / rotate / money back, UIObjectHolder) and the speed buttons play
// TS1's ui_speed_* transitions (App::AudioFrame).
static bool TapClicks(const std::string& id) {
    auto starts = [&](const char* p) { return id.rfind(p, 0) == 0; };
    if (id == "funds" || id == "clock" || id == "panel" || id == "view") return false;
    if (starts("speed") || starts("item") || starts("bitem") || starts("queue")) return false;
    if (id == "hold_place" || id == "hold_sell" || id == "hold_rotl" || id == "hold_rotr") return false;
    return true;
}

void LotScreen::HandleTap(const std::string& id) {
    if ((id == "mode_buy" || id == "mode_build") && !S->CanEditLot()) return;
#ifndef __3DS__
    if (id=="pc_live_help_surface") return;
    if (Desktop && CurrentMode == Mode::Live && original::HandleDesktopLiveHelp(*this, Live->_DesktopCareer, id)) return;
    if (Desktop && id.rfind("pc_need_",0)==0) {
        original::ToggleDesktopNeedsHelp(*this,unsigned(std::atoi(id.c_str()+8)));
        return;
    }
#endif
    if (auto* vm = S->VM(); vm && vm->HasTS1Tutorial()) {
        TutorialLastControl = TutorialLastPortrait = 0;
        for (const auto& [key, control] : TutorialControls) if (id == control) { TutorialLastControl = key; break; }
        if (CurrentMode == Mode::Live && id.rfind("sim", 0) == 0) {
            const int index = std::atoi(id.c_str() + 3);
            if (index >= 0 && size_t(index) < S->Family.size() && S->Family[index] && !S->Family[index]->Dead)
                TutorialLastPortrait = FSO::SimAntics::Engine::Utils::VMTS1Neighbourhood::NeighborIDOf(S->Family[index]);
        }
    }
    if (TapClicks(id)) PlayUISound(UISounds::Click); // FIX(sims) SND
    if (id.rfind("mode_", 0) == 0) {
        if (id == "mode_live") {
            if (CurrentMode == Mode::Live && S->CanEnterLive()) {
                TutorialLivePanelOpen = !TutorialLivePanelOpen;
                if (!Desktop && !TutorialLivePanelOpen) {
                    Live->_CompactDetailTitle.clear();
                    Live->_CompactInterestTopic = -1;
                }
            } else SetMode(Mode::Live);
        }
        else if (id == "mode_buy") {
            if (CurrentMode == Mode::Buy && (!Desktop || !DesktopBuyCollapsed))
                Buy->Tap("active_buy_pointer");
            else SetMode(Mode::Buy);
        }
        else if (id == "mode_build") SetMode(Mode::Build);
        else if (id == "mode_options") SetMode(Mode::Options);
        return;
    }
    if (id.rfind("speed", 0) == 0) {
        if (!S->CanEnterLive()) return;
        int sp = id[5] - '0';
        SelectSpeedPreset(sp);
        return;
    }
    if (id == "funds" || id == "clock") return;
    if (id == "rotate_left") { RotateCamera(-1); return; }
    if (id == "rotate_right") { RotateCamera(1); return; }
    if (id == "zoom_in") { ZoomCamera(1); return; }
    if (id == "zoom_out") { ZoomCamera(-1); return; }
    if (id == "level_up") { S->ChangeLevel(1, CurrentMode == Mode::Build); return; }
    if (id == "level_down") { S->ChangeLevel(-1, CurrentMode == Mode::Build); return; }
    if (id == "roof") { S->ShowRoof(); return; }
    if (id == "walls_up") { S->SetWallsMode(2); return; }
    if (id == "walls_down") { S->SetWallsMode(1); return; }
    if (id == "walls_cut") { S->SetWallsMode(0); return; }
    if (Desktop && CurrentMode == Mode::Options && id == "pcopt_3") CutReproject = true;
    PanelOf(this)->Tap(id);
}

st::Point LotScreen::CameraViewport() const {
    return st::Point(Top->Width, Top->Height - (Desktop && DesktopDetailsVisible() ? 100 : 0));
}

void LotScreen::ConstrainCamera() {
    S->ConstrainDesktopCamera(CameraViewport());
}

void LotScreen::RotateCamera(int dir) {
    if (!Desktop) ClearCompactObjectHover();
    S->Rotate(dir, CameraViewport());
}

void LotScreen::ZoomCamera(int dir) {
    if (!Desktop) ClearCompactObjectHover();
    S->Zoom(dir, CameraViewport());
}

void LotScreen::HandleButtons(const AppInput& in) {
    auto panel = PanelOf(this);
    const bool catalogScroll = !Desktop &&
        (CurrentMode == Mode::Buy || CurrentMode == Mode::Build) && Buy->ScrollCompactQuery(in);
    bool consumed = catalogScroll || panel->Buttons(in);
    const bool cancelTutorial = !Desktop || (in.TextCancel && !in.MouseRightDown);
    if (!consumed && cancelTutorial && (in.Down & BTN_B) && S->VM() && S->VM()->HasTS1Tutorial()) {
        try {
            if (!S->CancelTutorial() && Log) *Log += "tutorial: cancel routine did not finish\n";
        } catch (const std::exception& error) {
            if (Log) *Log += std::string("tutorial: cancel routine failed: ") + error.what() + "\n";
        }
        return;
    }
    if (Desktop) {
        using C = DesktopCommand;
        switch (in.DesktopAction) {
        case C::Pause:
            SelectSpeedPreset(0);
            break;
        case C::Live: HandleTap("mode_live"); break;
        case C::Buy:
            if (!S->CanEditLot()) break;
            Buy->ResetDesktopPages();
            if (CurrentMode == Mode::Buy && !DesktopBuyCollapsed)
                Buy->Tap(Buy->RoomCategories ? "sort_function" : "sort_room");
            else SetMode(Mode::Buy);
            break;
        case C::Build: SetMode(Mode::Build); break;
        case C::SpeedNormal: case C::SpeedFast: case C::SpeedUltra:
            if (S->CanEnterLive()) {
                SelectSpeedPreset(in.DesktopAction == C::SpeedNormal ? 1 : in.DesktopAction == C::SpeedFast ? 2 : 3);
            }
            break;
        case C::ZoomIn: ZoomCamera(1); break;
        case C::ZoomOut: ZoomCamera(-1); break;
        case C::WallsUp: case C::WallsDown: {
            // In dedicated Roof view, the DVD leaves both Home and End
            // unchanged. Explicit wall-view buttons remain available.
            if (S->RoofView()) break;
            // In the DVD's dedicated Roof view both wall hotkeys are no-ops.
            if (S->RoofView()) break;
            const auto next = original::StepOriginalWalls(S->WallsMode,
                in.DesktopAction == C::WallsUp ? 1 : -1);
            // Wall hotkeys stop at either limit. Explicit view-button clicks
            // are handled separately above.
            if (next != S->WallsMode) S->SetWallsMode(next);
            break;
        }
        case C::NextSim:
            if (CurrentMode == Mode::Live && !S->Family.empty()) {
                S->Select((S->Selected + 1) % int(S->Family.size()));
                S->CenterOn(S->SelectedSim());
            }
            break;
        case C::CenterSim:
            if (CurrentMode == Mode::Live) S->CenterOn(S->SelectedSim());
            break;
        case C::CatalogPrevious: case C::CatalogNext:
            if (CurrentMode == Mode::Buy || CurrentMode == Mode::Build)
                PanelOf(this)->Tap(in.DesktopAction == C::CatalogPrevious ? "prev" : "next");
            break;
        case C::Options: // Handled below without repeating the mapped BTN_START.
        case C::None: break;
        }
    }
    if ((Desktop && in.DesktopAction == DesktopCommand::Options) || (in.Down & BTN_START)) SetMode(Mode::Options);
    if (!(Desktop && Holder->Holding)) {
        if (in.Down & BTN_L) RotateCamera(-1);
        if (in.Down & BTN_R) RotateCamera(+1);
    }
    const bool compactOptionConsumed = !Desktop && panel == Options.get() && consumed;
    if (!compactOptionConsumed && (in.Down & BTN_UP)) ZoomCamera(+1);
    if (!compactOptionConsumed && (in.Down & BTN_DOWN)) ZoomCamera(-1);
    if (!Desktop && (in.Down & (BTN_ZL | BTN_ZR | BTN_SELECT))) ClearCompactObjectHover();
    if (in.Down & BTN_ZL) S->ChangeLevel(-1, CurrentMode == Mode::Build);
    if (in.Down & BTN_ZR) S->ChangeLevel(+1, CurrentMode == Mode::Build);
    const bool catalogPlacement = !Desktop && CurrentMode == Mode::Buy &&
        Holder->Holding && !Holder->Holding->IsBought();
    if ((in.Down & BTN_SELECT) && !catalogPlacement) S->SetWallsMode(S->WallsMode + 1);
    if ((in.Down & BTN_X) && CurrentMode == Mode::Live) SelectSpeedPreset(0);
    if ((in.Down & BTN_B) && !consumed && CurrentMode == Mode::Options &&
        !(Desktop && in.DesktopEscape)) SetMode(DefaultMode());
}

Rect LotScreen::PortableReadingArea() const {
#ifndef __3DS__
    if (!Desktop || !PortableControls || Pie.IsOpen || HasModalSimDialog()) return {};
    if (CurrentMode == Mode::Live) {
        const auto area = [](const original::DesktopExpansionPopupViewport& popup) -> Rect {
            if (!popup.open || !popup.visible || popup.layout.max_scroll <= 0) return {};
            const auto& body = popup.layout.body;
            return {body.x, body.y, body.width, body.height};
        };
        if (Live->CurrentTab == UILiveMode::Tab::Inventory)
            return area(Live->_DesktopInventory.popup);
        if (Live->CurrentTab == UILiveMode::Tab::Job) {
            const auto fame = area(Live->_DesktopFame.popup);
            return fame.W > 0 ? fame : area(Live->_DesktopCareer.popup);
        }
    }
    if ((CurrentMode == Mode::Buy || CurrentMode == Mode::Build) && Buy->DesktopQueryVisible &&
        !(CurrentMode == Mode::Build && Build->Control))
        return OriginalPCUI::Get().CatalogReadingArea();
#endif
    return {};
}

bool LotScreen::HasContinuousTerrainTool() const {
    if (CurrentMode != Mode::Build) return false;
    const auto* terrain = dynamic_cast<const UITerrainTool*>(Build->Control.get());
    return terrain && terrain->RepeatsWhileHeld();
}

bool LotScreen::AllowsPortableWorldTouch(int x, int y) const {
#ifndef __3DS__
    if (!Desktop || !PortableControls || Pie.IsOpen || HasModalSimDialog() ||
        (DesktopHover && DesktopHover->external_modal) ||
        (Buy->DesktopQueryVisible && Buy->DesktopQueryRect.Contains(x, y)) ||
        Live->_DesktopInventory.popup.open || Live->_DesktopCareer.popup.open || Live->_DesktopFame.popup.open)
        return false;
    if (!DesktopWorldPointer(x, y) || !HitAt(x, y).empty()) return false;
    return !DesktopVisibleQueueAt(x, y);
#else
    (void)x; (void)y;
    return false;
#endif
}

LiveTouchTarget LotScreen::CaptureLiveTouch(int x, int y) {
    LiveTouchTarget target;
#ifndef __3DS__
    if (Desktop) {
        if (!_LiveTouchLifetime) _LiveTouchLifetime = std::make_shared<const std::uint8_t>(0);
        target.Lot = _LiveTouchLifetime;
    }
#endif
    const auto hit = S->PickDisplayObject(x,y);
    auto& world = S->World()->State;
    const auto tile = world.WorldSpace.GetTileAtPosWithScroll(S->ScenePoint(x,y));
    auto* object = S->VM()->GetObjectById(hit.ObjectID);
    target.Actor = S->SelectedSim();
    target.Entity = object;
    target.MenuEntity = object && object->MultitileGroup
        ? object->MultitileGroup->GetInteractionGroupLeader(object) : object;
    target.ObjectID = hit.ObjectID;
    target.TileX = int16_t(std::floor(tile.X));
    target.TileY = int16_t(std::floor(tile.Y));
    target.Level = int8_t(world.Level());
    return target;
}

#ifndef __3DS__
std::optional<QueueTouchTarget> LotScreen::PortableQueueTouchTarget(int x, int y) const {
    if (!Desktop || !PortableControls || CurrentMode != Mode::Live || Pie.IsOpen ||
        HasModalSimDialog() || (DesktopHover && DesktopHover->external_modal))
        return {};
    const auto hit = HitAt(x, y);
    if (hit.rfind("queue", 0) != 0) return {};
    const auto index = size_t(std::atoi(hit.c_str() + 5));
    const auto* sim = S->SelectedSim();
    if (index >= Live->_QueueUIDs.size() || !sim || !sim->Thread ||
        sim->ObjectID != Live->_QueueOwner) return QueueTouchTarget{};
    const auto uid = Live->_QueueUIDs[index];
    for (const auto& action : sim->Thread->Queue)
        if (action && !action->Cancelled && action->UID == uid)
            return QueueTouchTarget{sim->ObjectID, uid, action};
    return QueueTouchTarget{}; // A stale or already cancelled tile still owns the touch.
}

bool LotScreen::DesktopVisibleQueueAt(int x, int y) const {
    if (CurrentMode != Mode::Live) return false;
    const auto queue=OriginalPCUI::Get().QueueTiles(S->SelectedSim(),Top->Width,Top->Height);
    return odh_host::queue_tile_at(queue,x,y) != nullptr;
}

bool LotScreen::DesktopWorldPointer(int x, int y) const {
    const bool detailsVisible=DesktopDetailsVisible();
    const int lotBottom=detailsVisible ? Top->Height - 100 : Top->Height;
    if (x<0 || x>=Top->Width || y<0 || y>=lotBottom) return false;
    if (detailsVisible && CurrentMode==Mode::Live && Live->CurrentTab==UILiveMode::Tab::Mood) {
        const auto needs=original::DesktopNeedsPanelBounds(Top->Width,Top->Height,*S);
        if (needs && needs->contains(x,y)) return false;
    }
    if (x>=220 || y<Top->Height-183) return true;
    const auto covered=[&](const char* path,int ox,int oy) {
        const auto* image=UIGraphics::Get().Image(path);
        const int px=x-ox,py=y-oy;
        return image && px>=0 && py>=0 && px<image->Width && py<image->Height &&
               (image->Px[size_t(py)*image->Width+px]>>24)!=0;
    };
    return !covered("cpanel/Backgrounds/UniversalBack.tga",0,Top->Height-183) &&
        ((CurrentMode!=Mode::Live && CurrentMode!=Mode::Options) ||
         !covered("cpanel/Backgrounds/LivePatch.bmp",7,Top->Height-153));
}

void LotScreen::ApplyDesktopCameraMotion(const original::DesktopCameraMotion& motion) {
    if (!motion.horizontal && !motion.vertical) return;
    st::Vector2 basis[2];
    S->World()->GetScrollBasis(basis);
    auto delta=(basis[0]*motion.horizontal+basis[1]*motion.vertical)*.70710678118f;
    if (motion.diagonal_edge) delta.Y*=.5f;
    const auto before=S->World()->State.CenterTile();
    S->World()->State.CenterTile(before + delta);
    ConstrainCamera();
    if (S->World()->State.CenterTile() != before) ++S->PlayerScrollRevision;
}
#endif

void LotScreen::Input(const AppInput& in, double dtMs, double timeMs, [[maybe_unused]] bool frontInputCaptured) {
    _CompactFrontCaptured = frontInputCaptured;
    if (!Desktop) {
        const bool frontOwnsPointer = frontInputCaptured || HasModalSimDialog();
        if (frontOwnsPointer || in.PointerCancelled) Pie.CancelCompactPointer();
        if (frontOwnsPointer || in.PointerCancelled || Pie.IsOpen) Options->CancelCompactTouch();
        if (frontOwnsPointer || Pie.IsOpen) {
            _CompactSaleTarget.reset();
            _CompactLiveTouch.reset();
            ClearCompactObjectHover();
            if (frontInputCaptured && CurrentMode == Mode::Live) {
                P = {};
                _ViewTouch = _ViewDragging = _ABtnHeld = false;
            }
        }
    }
    CutReproject = false;
    CutBorderBlocked = false;
    if (!S->CanEnterLive()) {
        Speed = 0;
        if (CurrentMode == Mode::Live) SetMode(Mode::Build);
    }
#ifndef __3DS__
    if(Desktop){
        if(!DesktopHover)DesktopHover.reset(new DesktopHoverState());
        DesktopHover->world_hover_active=false;
        ObserveDesktopPointer(in);
    }
#endif
    // All early modal/overlay returns must also release camera capture.
#ifndef __3DS__
    if(Desktop){
        CameraCursor.clear();
        if(in.PointerCancelled || HasModalSimDialog() || Pie.IsOpen ||
           (DesktopHover && DesktopHover->external_modal) || Buy->DesktopQueryVisible)Camera.Cancel();
        if(in.PointerCancelled){
            P=Pointer{};
            // Preserve the existing consumers' nonactivating capture reset.
            // Never forward stale keys/button edges or synthesize Escape/Up.
            AppInput cancel;cancel.DesktopPointer=true;cancel.PointerCancelled=true;
            cancel.TouchX=cancel.TouchY=-1;
            auto panel=PanelOf(this);
            panel->Buttons(cancel); // Options forwards PointerCancelled to its slider capture.
            Holder->CancelPointerGesture();
            panel->PointerUpdate(); // Inactive P cancels Buy/Build preview gestures.
            return;
        }
    }
#endif
    if (!Desktop && in.PointerCancelled) {
        ClearCompactObjectHover();
        _CompactSaleTarget.reset();
        _CompactLiveTouch.reset();
        P = {};
        _ViewTouch = _ViewDragging = _ABtnHeld = false;
        CutFollow = false;
        Holder->CancelPointerGesture();
        if (CurrentMode == Mode::Build) Build->PointerUpdate();
        return;
    }
    // ADDED(sims): held objects are moved to room 65534 (UIObjectHolder.SetSelected); FreeSims' lighting
    // texture lit that entry, our RoomColors leaves it transparent black - light it like the outside.
    if (S->Blueprint != nullptr && S->Blueprint->RoomColors.size() > 65534) S->Blueprint->RoomColors[65534] = st::Color::White();
    Time = timeMs;
    if (!S->CanEnterLive() && _EditorPauseLabelUntil < 0)
        _EditorPauseLabelUntil = Time + EditorPauseLabelDurationMs;
    if (PointerMovedAt < 0) PointerMovedAt = Time; // ADDED(sims): the idle time starts with the lot
    auto& s = *S;
    P.Down = P.Up = P.Click = false;
    P.TerrainPressDelayMs = 0;
    // ADDED(sims): pointer visibility -- the stylus hides the top-screen pointer; it only counts down its idle time
    // in live mode with nothing modal open. The cut follows the active input (set below); default: keep the last cut.
    if (in.TouchDown || in.Touching) HidePointer();
    if (CurrentMode != Mode::Live || Pie.IsOpen || HasModalSimDialog()) PointerMovedAt = Time;
    CutFollow = false;

    // App routes a pending SimAntics dialog to SimDialogView before lot input.
    if (HasModalSimDialog()) {
        _ViewTouch = false;
        return;
    }
#ifndef __3DS__
    if (in.LiveTouchPick) {
        P = {};
        const auto lot = in.LiveTouchPick->Lot.lock();
        if (in.TouchDown && lot && lot == _LiveTouchLifetime && !frontInputCaptured &&
            CurrentMode == Mode::Live && AllowsPortableWorldTouch(in.TouchX,in.TouchY))
            OpenPieAt(in.TouchX,in.TouchY,&*in.LiveTouchPick);
        return;
    }
#endif
    // ---------------- modal: pie menu
    if (Pie.IsOpen) {
        PieChoice choice;
        const auto r = Pie.Input(in, choice, dtMs);
        if (r == PieMenu::Result::Chosen) {
            simaudio::GameAudio::Get().PlayUI("ui_piemenu_select");
            auto vm = s.VM();
            bool alive = PieTarget != nullptr && (PieTarget == s.GotoObject || vm->GetObjectById(PieTarget->ObjectID) == PieTarget);
            if (choice.ID == 255 && choice.Param0 == SELECT_SIM_PARAM) {
                int fam = alive ? s.IndexOfFamily(PieTarget) : -1;
                if (fam >= 0) s.Select(fam);
                if (Log) *Log += "selected " + (alive ? PieTarget->ToString() : std::string("?")) + "\n";
            } else if (alive) {
                auto caller = s.SelectedSim();
                const auto firstNewUID = !Desktop && caller && caller->Thread ? caller->Thread->NextActionUID() : uint16_t(0);
#ifndef __3DS__
                std::vector<std::shared_ptr<Engine::VMQueuedAction>> before;
                if (Desktop && Log && caller && caller->Thread) before = caller->Thread->Queue;
#endif
                bool ok = s.PushInteraction(PieTarget, PieGoto, choice);
                simaudio::GameAudio::Get().PlayUI(ok ? "ui_queued" : "ui_error"); // FreeSims UIPieMenu: QueueAdd
                if (Log) {
                    *Log += std::string(ok ? "queued '" : "could not queue '") + choice.Name + "' on " + (PieGoto ? std::string("tile") : PieTarget->ToString()) + "\n";
#ifndef __3DS__
                    if (Desktop) {
                        auto identity = [](const VMEntity* e) {
                            char text[64];
                            std::snprintf(text, sizeof text, "oid=%d guid=%08x", e ? int(e->ObjectID) : 0,
                                e && e->Object && e->Object->OBJ ? unsigned(e->Object->OBJ->GUID) : 0u);
                            return std::string(text);
                        };
                        *Log += "[player-action] caller{" + identity(caller) + "} target{" + identity(PieTarget) +
                            "} choice=" + std::to_string(unsigned(choice.ID)) + " param0=" + std::to_string(choice.Param0) +
                            " goto=" + std::to_string(PieGoto) + " result=" + (ok ? "queued" : "rejected") + "\n";
                        if (caller && caller->Thread) for (const auto& q : caller->Thread->Queue) {
                            if (std::find(before.begin(), before.end(), q) != before.end()) continue;
                            *Log += "[player-action] added uid=" + std::to_string(q->UID) + " callee{" + identity(q->Callee) +
                                "} tree=" + std::to_string(q->ActionRoutine ? q->ActionRoutine->ID : 0) +
                                " interaction=" + std::to_string(q->InteractionNumber) + "\n";
                        }
                    } else
#endif
                    {
                        const auto guid = [](const VMEntity* e) {
                            return e && e->Object && e->Object->OBJ ? unsigned(e->Object->OBJ->GUID) : 0u;
                        };
                        char line[196];
                        std::snprintf(line, sizeof line,
                            "[player-action] caller{oid=%d guid=%08x} target{oid=%d guid=%08x} choice=%u param0=%d goto=%d result=%s\n",
                            caller ? int(caller->ObjectID) : 0, guid(caller), int(PieTarget->ObjectID), guid(PieTarget),
                            unsigned(choice.ID), int(choice.Param0), int(PieGoto), ok ? "queued" : "rejected");
                        *Log += line;
                        if (caller && caller->Thread) {
                            // UIDs form a wrapping interval. The console can identify
                            // newly queued actions without copying entries on this path.
                            const auto span = uint16_t(caller->Thread->NextActionUID() - firstNewUID);
                            unsigned added = 0;
                            for (const auto& q : caller->Thread->Queue) {
                                if (!q || uint16_t(q->UID - firstNewUID) >= span) continue;
                                if (++added > 16) {
                                    *Log += "[player-action] more than 16 new queue entries\n";
                                    break;
                                }
                                const auto* callee = q->Callee;
                                std::snprintf(line, sizeof line,
                                    "[player-action] added uid=%u callee{oid=%d guid=%08x} tree=%d interaction=%d\n",
                                    unsigned(q->UID), callee ? int(callee->ObjectID) : 0, guid(callee),
                                    q->ActionRoutine ? int(q->ActionRoutine->ID) : 0, int(q->InteractionNumber));
                                *Log += line;
                            }
                        }
                    }
                }
            }
            PieTarget = nullptr;
        } else if (r == PieMenu::Result::Closed) PieTarget = nullptr;
        if (in.Down & BTN_START) { Pie.Close(); PieTarget = nullptr; }
        _ViewTouch = false;
        _ABtnHeld = (in.Held & BTN_A) != 0;
        return;
    }

#ifndef __3DS__
    if (Desktop && in.TouchCamera) {
        // Camera capture must not pass through the right button's edit,
        // selection or cancel actions.
        P.Down=P.Held=P.Up=P.Click=false;
        CutFollow=false;
        const bool canvas=AllowsPortableWorldTouch(in.TouchX,in.TouchY);
        if (canvas && in.MouseRightDown) {
            Buy->DesktopQueryVisible=false;
            OriginalPCUI::Get().ClearCatalogInfo();
        }
        const auto motion=Camera.Update(in,canvas,!canvas,false,{},dtMs);
        ApplyDesktopCameraMotion(motion);
        // Reproject only the held preview, as the PC does after camera motion.
        // A newly valid facing can determine the result of a later placement.
        if (canvas && Holder->Holding &&
            (CurrentMode == Mode::Buy || CurrentMode == Mode::Build))
            Holder->Update(in.TouchX,in.TouchY,false);
        if (motion.right_drag) {
            odh_host::OriginalCursorPolicyInput cursor;
            cursor.domain=odh_host::OriginalCursorDomain::world_canvas;
            cursor.right_drag=true;
            cursor.right_drag_direction=motion.cursor;
            CameraCursor=std::string("Shared/cursors/")+odh_host::original_cursor_filename(
                odh_host::select_original_cursor(cursor).asset);
        }
        return;
    }
#endif
    if (Desktop) {
        P.Shift = in.DesktopShift;
        if (in.MouseRightDown) { Pie.Close(); PieTarget = nullptr; }
#ifndef __3DS__
        const bool popupOwnsRightPress = in.MouseRightDown && CurrentMode == Mode::Live && Live->_DesktopCareer.popup.open;
#endif
        HandleButtons(in);
#ifndef __3DS__
        if (in.ReadingScroll) {
            const auto area = PortableReadingArea();
            if (area.W <= 0 || area.H <= 0) return; // A stale gesture is never a world command.
            const int x = area.X + area.W / 2, y = area.Y + area.H / 2;
            const auto scroll = [&](original::DesktopExpansionPopupViewport& popup) {
                return original::ScrollDesktopExpansionPopup(popup, in.ReadingScroll, x, y);
            };
            if (CurrentMode == Mode::Live && Live->CurrentTab == UILiveMode::Tab::Inventory)
                scroll(Live->_DesktopInventory.popup);
            else if (CurrentMode == Mode::Live && Live->CurrentTab == UILiveMode::Tab::Job) {
                if (!scroll(Live->_DesktopFame.popup)) scroll(Live->_DesktopCareer.popup);
            } else OriginalPCUI::Get().ScrollCatalogInfo(in.ReadingScroll, x, y);
            return;
        }
        if(CurrentMode==Mode::Live) {
            if(Live->CurrentTab==UILiveMode::Tab::Inventory&&
               original::ScrollDesktopExpansionPopup(Live->_DesktopInventory.popup,in.WheelY,in.TouchX,in.TouchY))return;
            if(Live->CurrentTab==UILiveMode::Tab::Job){
                const auto current=original::DesktopLiveSnapshot(*S,odh_host::LivePanelTab::career);
                const auto before=Live->_DesktopCareer.selection.selected();
                Live->_DesktopCareer.selection.reconcile(current.career?current.career->identity:std::string{});
                if(before&&!Live->_DesktopCareer.selection.selected())Live->_DesktopCareer.popup.Close();
                if(original::ScrollDesktopExpansionPopup(Live->_DesktopCareer.popup,in.WheelY,in.TouchX,in.TouchY))return;
                if(original::ScrollDesktopExpansionPopup(Live->_DesktopFame.popup,in.WheelY,in.TouchX,in.TouchY))return;
            }
        }
        // Recovered BuyModeView::pointer_motion: retain the description while
        // browsing its catalog or reading/scrolling the popup, then dismiss it
        // as the pointer returns to the lot. Motion never places the item.
        if(Buy->DesktopQueryVisible && in.TouchX>=0 && in.TouchY>=0) {
            const auto catalog=odh_host::original_control_panel_layout(Top->Width,Top->Height).base;
            // A construction tool takes over as soon as the pointer returns to the lot.
            const bool usingBuildTool = CurrentMode == Mode::Build && Build->Control;
            const bool readingPopup = !usingBuildTool && Buy->DesktopQueryRect.Contains(in.TouchX,in.TouchY);
            if(!catalog.contains(in.TouchX,in.TouchY) && !readingPopup)
                Buy->DesktopQueryVisible=false;
        }
        if(!Buy->DesktopQueryVisible)OriginalPCUI::Get().ClearCatalogInfo();
        else if(OriginalPCUI::Get().ScrollCatalogInfo(in.WheelY,in.TouchX,in.TouchY))return;
#endif
        const bool pointerMoved = CursorX != in.TouchX || CursorY != in.TouchY;
        CursorX = in.TouchX; CursorY = in.TouchY;
        CursorShown = false; // the platform supplies the system pointer
        std::string hit = HitAt(in.TouchX, in.TouchY);
#ifndef __3DS__
        if (in.QueueTouchCancel) {
            const auto target = PortableQueueTouchTarget(in.TouchX, in.TouchY);
            if (target && !target->Action.expired() && *target == *in.QueueTouchCancel) HandleTap(hit);
        } else
#endif
        if (hit != "hold_sell" && in.TouchDown && !hit.empty()) HandleTap(hit);
#ifndef __3DS__
        if (in.TouchUp && DesktopHover) {
            // The earlier frontend observation clears the generic pressed art
            // on mouse-up. A sale needs the actual item captured on mouse-down.
            const auto pressed = DesktopHover->sale_press_target;
            DesktopHover->sale_press_target = 0;
            if (hit == "hold_sell" && pressed && Holder->Holding &&
                Holder->Holding->MoveTarget == pressed)
                HandleTap(hit);
        }
#endif
        const bool detailsVisible = DesktopDetailsVisible();
        const int lotBottom = detailsVisible ? Top->Height - 100 : Top->Height;
#ifndef __3DS__
        P.Active = !in.TouchAwaitingLivePick && hit.empty() && DesktopWorldPointer(in.TouchX,in.TouchY);
        const auto needsPanel=detailsVisible&&CurrentMode==Mode::Live&&Live->CurrentTab==UILiveMode::Tab::Mood?
            original::DesktopNeedsPanelBounds(Top->Width,Top->Height,s):std::nullopt;
#else
        P.Active = hit.empty() && in.TouchX>=0 && in.TouchX<Top->Width && in.TouchY>=0 && in.TouchY<lotBottom;
#endif
        if (Buy->DesktopQueryVisible && in.TouchDown && P.Active &&
            Buy->DesktopQueryRect.Contains(in.TouchX,in.TouchY)) {
            Buy->DesktopQueryVisible=false;
            P.Active=false; // Dismissing a description cannot also place an object beneath it.
        }
        P.FromTouch = false; P.X = CursorX; P.Y = CursorY;
        const bool secondary=in.MouseRightHeld || in.MouseRightDown;
        const bool levelCapture = CurrentMode == Mode::Build && Build->CapturesDesktopLevelPointer();
        P.Down = P.Active && in.TouchDown && !secondary;
        if (P.Down) P.TerrainPressDelayMs = in.TerrainPressDelayMs;
        P.Held = (P.Active || levelCapture) && in.Touching && !secondary;
        P.Up = (P.Active || levelCapture) && in.TouchUp && !secondary;
        P.Click = P.Down;
        CutFollow = P.Active && !secondary; CutX = CursorX; CutY = CursorY;
        bool cameraModal=false;
#ifndef __3DS__
        const bool modal=(DesktopHover && DesktopHover->external_modal) || Buy->DesktopQueryVisible ||
            Live->_DesktopInventory.popup.open || Live->_DesktopCareer.popup.open || Live->_DesktopFame.popup.open;
        cameraModal=modal;
        // The editor may move the local reveal under the panel, but only
        // the scene hit area can select a new room or edit the lot.
        if ((CurrentMode == Mode::Buy || CurrentMode == Mode::Build) &&
            pointerMoved && !P.Active && !modal && !secondary &&
            !in.TouchDown && !in.Touching && !Holder->Holding)
            CutReproject = true;
        const bool cameraCanvas=P.Active && !DesktopVisibleQueueAt(CursorX,CursorY);
        auto fe=front::GameOptions::Get().FE;
        const bool edgeScrolling=fe && fe->Settings().EdgeScrolling;
        // With edge scrolling enabled, the original viewer keeps its last
        // room and local cut while the pointer is in the 32-pixel border.
        constexpr int cutBorder=32;
        CutBorderBlocked = CutFollow && edgeScrolling &&
            (CursorX < cutBorder || CursorX >= Top->Width - cutBorder ||
             CursorY < cutBorder || CursorY >= lotBottom - cutBorder);
        if (CutBorderBlocked) CutFollow = false;
        // Reuse the previous camera consumer's original HUD geometry for the
        // playable lower edge, plus this screen's actual hit/silhouette gate.
        const auto hud=odh_host::original_control_panel_layout(Top->Width,Top->Height);
        int playableHeight=CursorX<hud.left_patch.x+hud.left_patch.width?hud.left_patch.y:lotBottom;
        if(needsPanel&&CursorX>=needsPanel->x&&CursorX<needsPanel->x+needsPanel->width)
            playableHeight=std::min(playableHeight,needsPanel->y);
        const auto edge=odh_host::lot_camera_edge(CursorX,CursorY,Top->Width,playableHeight);
        const auto motion=Camera.Update(in,cameraCanvas,modal || popupOwnsRightPress,edgeScrolling,edge,dtMs);
        if (motion.right_click && CurrentMode == Mode::Live && !Holder->Holding) {
            const auto hit = s.PickDisplayObject(CursorX, CursorY);
            auto* sim = hit.IsAvatar ? s.VM()->GetObjectById(hit.ObjectID) : nullptr;
            if (sim && !sim->Dead) {
                const auto index = s.IndexOfFamily(sim);
                if (index >= 0) s.Select(index);
            }
        }
        ApplyDesktopCameraMotion(motion);
        odh_host::OriginalCursorPolicyInput cursor;
        cursor.domain=cameraCanvas?odh_host::OriginalCursorDomain::world_canvas:odh_host::OriginalCursorDomain::ui;
        cursor.right_drag=motion.right_drag;
        if(motion.right_drag)cursor.right_drag_direction=motion.cursor;
        else {cursor.edge_scrolling_enabled=motion.cursor[0]||motion.cursor[1];cursor.edge=motion.cursor;}
        if(!modal)CameraCursor=std::string("Shared/cursors/")+odh_host::original_cursor_filename(odh_host::select_original_cursor(cursor).asset);
#endif
        const float panX = in.CircleX + in.CStickX, panY = in.CircleY + in.CStickY;
        if (!in.PointerCancelled && !cameraModal && (panX || panY)) s.ScrollScreen(panX * dtMs * .26f, -panY * dtMs * .26f);
        PanelOf(this)->PointerUpdate();
#ifndef __3DS__
        // The DVD registers a placement cursor for both catalog previews
        // and objects picked up from the lot. Cancelling keeps the save prompt armed.
        if ((CurrentMode == Mode::Buy || CurrentMode == Mode::Build) &&
            s.IsPublicEditor() && !frontInputCaptured && !modal && cameraCanvas && Holder->Holding)
            s.MarkPublicObjectPreviewShown();
        // The camera owns its captured drag; each mode supplies its real tool
        // cursor after input has updated selection/rotation for this frame.
        if(!modal && cameraCanvas && !motion.right_drag &&
           (Holder->Holding || (CurrentMode==Mode::Build && Build->Control) ||
            (!motion.cursor[0] && !motion.cursor[1])))
        {
            if(CurrentMode==Mode::Live && !Holder->Holding && !Pie.IsOpen) {
                Live->UpdateLiveCursor();
                DesktopHover->world_hover_active=!panX && !panY;
            }
            CameraCursor=Pie.IsOpen?"Shared/cursors/Arrow.cur":PanelOf(this)->CursorArt();
        }
#endif
        return;
    }
    P.Shift = CurrentMode == Mode::Buy && (in.Held & BTN_SELECT);
    const bool livePanelOwnsCancel = CurrentMode == Mode::Live && (in.Down & BTN_B) &&
        !CompactWorldPointerOwned();
    HandleButtons(in);
    if (LeaveRequested || QuitRequested) return;
    if (livePanelOwnsCancel && CompactWorldPointerOwned()) {
        P = {};
        _ABtnHeld = false;
        return;
    }
    auto panel = PanelOf(this);

    // ---------------- cursor (circle pad) + scrolling (C-stick, edge scroll)
    float cx = in.CircleX, cy = in.CircleY;
    if (std::fabs(cx) < 0.15f) cx = 0;
    if (std::fabs(cy) < 0.15f) cy = 0;
    float sx = 0, sy = 0;
    if (cx != 0 || cy != 0) {
        ShowPointer(); // ADDED(sims)
        float px = 220.0f * (float)dtMs / 1000.0f;
        const float nx = CursorX + cx * px, ny = CursorY - cy * px;
        // TS1 edge scrolling: pushing the cursor against the screen edge scrolls the lot
        const int EDGE = 6;
        auto* frontend = front::GameOptions::Get().FE;
        const float x = std::clamp(nx, float(EDGE), float(Top->Width - 1 - EDGE));
        const float y = std::clamp(ny, float(EDGE), float(Top->Height - 1 - EDGE));
        if (!frontend || frontend->Settings().EdgeScrolling) {
            sx = nx - x;
            sy = ny - y;
        }
        CursorX = (int)std::lround(x); CursorY = (int)std::lround(y);
    }
    float kx = in.CStickX, ky = in.CStickY;
    if (std::fabs(kx) < 0.15f) kx = 0;
    if (std::fabs(ky) < 0.15f) ky = 0;
    if (kx != 0 || ky != 0) ShowPointer(); // ADDED(sims): the pad is in use again
    if (in.Down & BTN_A) ShowPointer();    // ADDED(sims): A clicks at the pointer: show where
    if (kx != 0 || ky != 0) { float px = 260.0f * (float)dtMs / 1000.0f; sx += kx * px; sy -= ky * px; }
    if (sx != 0 || sy != 0) {
        s.ScrollScreen(sx * 1.6f, sy * 1.6f);
        ++s.PlayerScrollRevision;
    }

    // ---------------- touch
    if (CurrentMode == Mode::Options && (frontInputCaptured || Options->CompactTouch(in))) {
        P = {};
        return;
    }
    if (in.TouchDown) {
        std::string id = HitAt(in.TouchX, in.TouchY);
        _CompactSaleTarget.reset();
        _CompactLiveTouch.reset();
        if (id == "view") {
            if (CurrentMode == Mode::Live && !CompactWorldPointerOwned()) return;
            _ViewTouch = true; _ViewDragging = false;
            _TouchStartX = _TouchLastX = in.TouchX; _TouchStartY = _TouchLastY = in.TouchY;
            if (CurrentMode == Mode::Live) {
                int x, y;
                ViewToTop(in.TouchX,in.TouchY,x,y);
                _CompactLiveTouch = CaptureLiveTouch(x,y);
            }
        } else if (id == "hold_sell") {
            if (Holder->Holding) _CompactSaleTarget.emplace(Holder->Holding->MoveTarget, Holder->Holding->GUID);
        } else if (!id.empty()) {
            if (Log) *Log += "tap " + id + "\n";
            HandleTap(id);
            panel = PanelOf(this);
        }
    }
    if (in.TouchUp && _CompactSaleTarget) {
        const auto pressed = *_CompactSaleTarget;
        _CompactSaleTarget.reset();
        if (Holder->Holding && std::make_pair(Holder->Holding->MoveTarget, Holder->Holding->GUID) == pressed &&
            HitAt(in.TouchX, in.TouchY) == "hold_sell") {
            if (Log) *Log += "tap hold_sell\n";
            HandleTap("hold_sell");
            panel = PanelOf(this);
        }
    }
    bool dragScrolls = panel->ViewDragScrolls();
    if (_ViewTouch) {
        int tx, ty;
        int bx = std::max(ViewRect.X, std::min(ViewRect.Right() - 1, in.TouchX)), by = std::max(ViewRect.Y, std::min(ViewRect.Bottom() - 1, in.TouchY));
        ViewToTop(bx, by, tx, ty);
        if (in.Touching || in.TouchUp) { CutFollow = true; CutX = tx; CutY = ty; } // ADDED(sims): cut under the stylus
        if (dragScrolls) {
            if (in.Touching) {
                int dx = in.TouchX - _TouchLastX, dy = in.TouchY - _TouchLastY;
                if (std::abs(in.TouchX - _TouchStartX) + std::abs(in.TouchY - _TouchStartY) > 6) _ViewDragging = true;
                if (_ViewDragging && (dx || dy)) {
                    s.ScrollScreen(-dx / ViewScale, -dy / ViewScale);
                    ++s.PlayerScrollRevision;
                }
                _TouchLastX = in.TouchX; _TouchLastY = in.TouchY;
            }
            if (in.TouchUp) {
                _ViewTouch = false;
                if (_CompactLiveTouch) {
                    P = {};
                    const int travel = std::abs(in.TouchX-_TouchStartX) + std::abs(in.TouchY-_TouchStartY);
                    if (!_ViewDragging && travel <= 6 && CurrentMode == Mode::Live &&
                        CompactWorldPointerOwned() && HitAt(in.TouchX,in.TouchY) == "view") {
                        CursorX=tx; CursorY=ty; CursorShown=false;
                        OpenPieAt(tx,ty,&*_CompactLiveTouch);
                    }
                    _CompactLiveTouch.reset();
                } else if (!_ViewDragging && CurrentMode != Mode::Live) {
                    CursorX = tx; CursorY = ty; CursorShown = false;
                    P.Active = true; P.FromTouch = true; P.X = tx; P.Y = ty; P.Click = true; P.Down = P.Up = true; P.Held = false;
                }
            }
        } else if (CurrentMode == Mode::Build && Build->Control &&
                   HitAt(in.TouchX, in.TouchY) != "view" && !Build->CapturesDesktopLevelPointer()) {
            // Crossing into the toolbar cancels a tool stroke, as on the PC.
            _ViewTouch = false;
            CutFollow = false;
            P = {};
        } else {
            P.Active = true; P.FromTouch = true; P.X = tx; P.Y = ty;
            P.Down = in.TouchDown; P.Held = in.Touching; P.Up = in.TouchUp; P.Click = in.TouchUp;
            CursorX = tx; CursorY = ty; CursorShown = false;
            if (in.TouchUp) _ViewTouch = false;
        }
    } else if (!P.Click) {
        // the cursor: A is the mouse button
        if (CurrentMode == Mode::Live && !CompactWorldPointerOwned()) {
            P = {};
            _ABtnHeld = false;
            panel->PointerUpdate();
            return;
        }
        bool aHeld = (in.Held & BTN_A) != 0 || (in.Down & BTN_A) != 0;
        P.Active = true; P.FromTouch = false; P.X = CursorX; P.Y = CursorY;
        P.Down = (in.Down & BTN_A) != 0;
        P.Held = aHeld;
        P.Up = _ABtnHeld && !aHeld;
        P.Click = P.Down;
        _ABtnHeld = aHeld;
    }
    // ADDED(sims): live mode: the pointer fades out after POINTER_HIDE_MS without pad movement
    if (CursorShown && CurrentMode == Mode::Live && Time - PointerMovedAt >= POINTER_HIDE_MS + POINTER_FADE_MS) HidePointer();
    if (CursorShown) { CutFollow = true; CutX = CursorX; CutY = CursorY; }
    if ((CurrentMode == Mode::Buy || CurrentMode == Mode::Build) && s.IsPublicEditor() &&
        P.Active && Holder->Holding) s.MarkPublicObjectPreviewShown();
    panel->PointerUpdate();
}

std::string LotScreen::DesktopCameraCursorPath() const {
#ifndef __3DS__
    return Desktop?CameraCursor:std::string{};
#else
    return {};
#endif
}

// ADDED(sims)
void LotScreen::ShowPointer() {
    CursorShown = true;
    PointerMovedAt = Time;
}

// ADDED(sims)
int LotScreen::PointerAlpha() const {
    if (!CursorShown) return 0;
    if (CurrentMode != Mode::Live) return 255;
    double idle = Time - PointerMovedAt - POINTER_HIDE_MS;
    if (idle <= 0) return 255;
    return std::max(0, std::min(255, (int)(255.0 * (1.0 - idle / POINTER_FADE_MS))));
}

// ======================================================================= drawing

void LotScreen::Draw() {
#ifndef __3DS__
    if(Desktop){
        if(!DesktopHover)DesktopHover.reset(new DesktopHoverState());
        DesktopHover->hover.DiscardUnderlay();
        DesktopHover->name.clear();DesktopHover->identity.clear();DesktopHover->context.clear();
        DesktopHover->help_title.clear();DesktopHover->help_description.clear();DesktopHover->help_illustration.clear();DesktopHover->help_objects={};DesktopHover->help_portrait=false;
    }
#endif
    TrackBudget();
    DrawTop();
#ifndef __3DS__
    if (DesktopHover && DesktopHover->world_hover_active) {
        const auto point = DesktopPointerPosition();
        if (point && Live->_CursorRefresh.PickedAt((*point)[0], (*point)[1])) {
            auto* target = S->VM()->GetObjectById(Live->_CursorPick.ID());
            if (Live->_CursorPick.Matches(target)) {
                const auto* avatar = dynamic_cast<VMAvatar*>(target);
                if (avatar && !avatar->Dead) {
                    const auto name = original::PersonalLabelUTF8(avatar->Name(), avatar->PersonalTextLanguage,
                        avatar->PersonalTextUTF8, avatar->PersonalTextAmbiguous);
                    OfferDesktopHover(name, "world-sim", "world",
                        reinterpret_cast<std::uintptr_t>(avatar), Rect(0, 0, Top->Width, Top->Height));
                }
            }
        }
    }
#endif
    TutorialRelationshipTarget={};
    if (Desktop) DrawDesktop(); else DrawBottom();

    Rect guide{};
    if (TutorialHighlight==TutorialRelationshipSlot) {
        guide=TutorialRelationshipTarget;
        if(!guide.W)TutorialHighlight.clear();
    } else if (!TutorialHighlight.empty()) {
        const auto target=std::find_if(Hits.begin(),Hits.end(),[&](const HitBox& hit){
            return hit.Id==TutorialHighlight;
        });
        if(target!=Hits.end())guide=target->R;
    }
    if(!guide.W)TutorialHighlightSince=-1;
    else {
        const Canvas* arrow=nullptr;
        if(Desktop){
            auto& graphics=UIGraphics::Get();
            constexpr auto path="CPanel/TutHigh.bmp";
            const auto* strip=graphics.Image(path);
            if(strip && strip->Width%3==0 && strip->Width>=3){
                if(TutorialHighlightSince<0)TutorialHighlightSince=Time;
                constexpr int frames[]{0,1,2,1};
                const auto phase=std::size_t((Time-TutorialHighlightSince)*6/1000)%std::size(frames);
                arrow=graphics.Frame(path,3,frames[phase],strip->Width/3,strip->Height);
            }
        }
        if(arrow)Bottom->Blit(arrow->Px.data(),arrow->Width,arrow->Height,
            guide.X+(guide.W-arrow->Width)/2,guide.Y-arrow->Height-3,true);
        else {
            Bottom->StrokeRect(guide.X-2,guide.Y-2,guide.W+4,guide.H+4,RGBA(255,213,57));
            Bottom->StrokeRect(guide.X-1,guide.Y-1,guide.W+2,guide.H+2,RGBA(255,213,57));
        }
    }
#ifndef __3DS__
    if(Desktop && !CameraCursor.empty())if(const auto anchor=Camera.Anchor()){
        // Both Simitone pins draw exploreanchor at the retained press origin.
        // The original TS1 FAR selects this artwork as cpanel/ExploreAnchor.bmp.
        if(const auto* art=UIGraphics::Get().Image("cpanel/ExploreAnchor.bmp"))
            Top->Blit(art->Px.data(),art->Width,art->Height,(*anchor)[0]-art->Width/2,(*anchor)[1]-art->Height/2,true);
    }
#endif
#ifndef __3DS__
    if(Desktop && DesktopHover){
        auto& h=*DesktopHover;
        h.live_help_drawn.clear();
        const bool modal=h.external_modal || Pie.IsOpen || HasModalSimDialog() || Buy->DesktopQueryVisible || Camera.Anchor().has_value();
        const std::string context=std::to_string(int(CurrentMode))+":"+h.context;
        // Original F5 button help is a separate250ms automatic illustrated
        // popup. Quick Tips does not disable clicks or unrelated tooltips.
        const bool settingsHelp=!h.help_title.empty()&&h.context.rfind("settings:",0)==0;
        const auto fe=front::GameOptions::Get().FE;
        const bool optionsTooltip=fe && h.context=="options" &&
            h.identity.rfind("options-action:",0)==0;
        const auto modePane = DesktopModePane();
        const bool keepUnderlay = fe && fe->Settings().InterfaceEffects;
        const bool dismissed=settingsHelp&&h.dismissed_help_identity==h.identity&&h.dismissed_help_context==h.context;
        const bool helpEnabled=(!settingsHelp||((fe&&fe->Settings().QuickTips)&&!dismissed)) &&
            h.tutorial_click_help!=h.context;
        h.hover.SetDelayMs(settingsHelp?251:optionsTooltip?fe->OptionsTooltipDelayMs():500);
        if (h.manual_help && (!h.manual_help->Matches(*this) ||
            (h.manual_help->context=="career-skills" && Live->_DesktopCareer.popup.open)))
            h.manual_help.reset();
        bool automaticHelp=false;
        const bool manualLive=h.manual_help && CurrentMode==Mode::Live;
        if(manualLive)h.hover.Clear();
        else if(h.help_title.empty()&&!h.manual_help)
            h.hover.Draw(*Bottom,h.pointer,h.name,HoverKey(h.identity),HoverKey(context),h.selection,h.bounds,
                modal,true,true,h.foreground,optionsTooltip?150:0,keepUnderlay?&modePane:nullptr);
        else if(!h.help_title.empty())automaticHelp=bool(h.hover.Resolve(h.pointer,h.name,HoverKey(h.identity),HoverKey(context),h.selection,h.bounds,modal,true,helpEnabled));
        else h.hover.Clear();
        h.automatic_help_identity=automaticHelp?h.identity:std::string{};
        h.automatic_help_context=automaticHelp?h.context:std::string{};
        if(automaticHelp&&settingsHelp){h.dismissed_help_identity.clear();h.dismissed_help_context.clear();}
        if(automaticHelp&&h.manual_help&&h.manual_help->identity!=h.identity)h.manual_help.reset();
        const bool manualHelp=!modal&&h.manual_help.has_value();
        if(manualHelp&&!automaticHelp){
            const auto& help=*h.manual_help;h.help_title=help.title;h.help_description=help.description;
            h.help_illustration=help.illustration;h.context=help.context;
            h.help_objects=help.objects;h.help_portrait=help.selected_portrait;h.selection=help.selection;
        }
        if(automaticHelp||manualHelp){
            auto content=FSO::Content::Content::Get();
            if(content){
                if(!h.help_view || h.help_root!=content->SimsCompleteDir){
                    h.help_pictures.clear();h.help_root=content->SimsCompleteDir;h.help_view.reset(new odh_host::CatalogInfoView(h.help_root));
                }
                odh_host::CatalogInfoContent info;info.name=h.help_title;info.description=h.help_description;
                odh::BitmapImage illustration;
                if(!h.help_illustration.empty())if(const auto* image=UIGraphics::Get().Image(h.help_illustration)){
                    illustration=original::Bitmap(*image);info.icon=&illustration;info.icon_rgba=true;
                }
                if(h.help_pictures.size()>30)h.help_pictures.clear(); // Before taking either picture reference.
                for(unsigned slot=0;slot<2;++slot)if(const auto guid=h.help_objects[slot]){
                    auto found=h.help_pictures.find(guid);
                    if(found==h.help_pictures.end()){
                        // Only the24 authored need illustrations are admitted; cap also
                        // protects future requests and cache failed decodes once.
                        found=h.help_pictures.emplace(guid,OriginalPCUI::BuildHelpThumbnail(guid)).first;
                    }
                    if(found->second.status==odh_host::CatalogObjectThumbnailStatus::ready){
                        if(slot)info.right_icon=&found->second.image;
                        else info.icon=&found->second.image;
                    }
                }
                if(h.help_portrait)if(auto* sim=S->SelectedSim();sim&&uint64_t(sim->ObjectID)==h.selection)
                    if(const auto* face=OriginalPCUI::Get().Face(sim,0)){
                        illustration=original::Bitmap(*face);info.icon=&illustration;
                    }
                info.live_help=odh_host::original_live_panel_help(h.context,h.help_portrait,h.help_objects);
                info.icon_rgba=info.icon_rgba||info.live_help;
                info.text_only_live=!info.icon&&!info.right_icon;
                const auto language=original::TextLanguage();info.live_language=language;const auto layout=odh_host::original_control_panel_layout(Bottom->Width,Bottom->Height);
                const auto measure=odh_host::catalog_info_text_measure(language,true,layout.scale);
                auto frame=original::Raster(*Bottom);
                h.help_view->draw(frame,info,odh_host::catalog_info_text_painter(language,true,layout.scale),measure,
                    &h.help_scroll,odh_host::catalog_info_scroll_painter(language,true,layout.scale),
                    odh_host::catalog_info_heading_painter(language,true,layout.scale));
                original::Copy(frame,*Bottom);
                if (info.live_help && manualLive && manualHelp) {
                    h.live_help_drawn=h.manual_help->identity;
                    const auto panel=h.help_scroll.prepare(Bottom->Width,Bottom->Height,info,measure).panel;
                    const int worldHeight=std::min(panel.height,layout.base.y-panel.y);
                    if (worldHeight>0) Hit(Rect(panel.x,panel.y,panel.width,worldHeight),"pc_live_help_surface");
                }
            }
        }
        if(h.pointer.TouchUp||h.pointer.PointerCancelled){h.pressed_automatic_help_identity.clear();h.pressed_automatic_help_context.clear();}
        h.pointer.TouchDown=h.pointer.TouchUp=h.pointer.MouseRightDown=false;h.pointer.WheelY=0;
    }
#endif
}

void LotScreen::DrawCompactQueueIcon(Canvas& canvas, const Rect& rect, VMEntity* owner, bool active, bool cancelled) {
    constexpr int size = 45;
    auto& art = UIGraphics::Get();
    auto& tile = _CompactQueueTile;
    if (tile.Width != size) tile.Resize(size, size);
    std::fill(tile.Px.begin(), tile.Px.end(), 0);
    auto* avatar = dynamic_cast<VMAvatar*>(owner);
    const Canvas* icon = avatar ? FaceFor(avatar, 0) : IconFor(owner, true);
    const bool avatarThumbnail = avatar && !icon;
    if (avatarThumbnail) icon = IconFor(avatar, true);
    const auto* plate = art.Image(avatar ? "CPanel/People/PeopleTemplate.bmp" : "CPanel/Catalog/ThumbTemplate.bmp");
    if (icon && plate && plate->Width >= size && plate->Height == size) {
        for (int y = 0; y < size; ++y)
            std::copy_n(plate->Px.data() + y * plate->Width, size, tile.Px.data() + y * size);
    }
    if (icon && !avatar) {
        // Match the PC queue's native-scale left cell and clip in the 45px tile.
        const int crop = icon->Width > size ? icon->Width / 2 : icon->Width;
        for (int y = 0; y < icon->Height; ++y)
            tile.Blit(icon->Px.data() + size_t(y) * icon->Width, crop, 1,
                      (size - crop) / 2, (size - icon->Height) / 2 + y, true);
    } else if (icon) {
        const int limit = avatarThumbnail ? 37 : 41;
        const float scale = std::min({1.f, float(limit)/icon->Width, float(limit)/icon->Height});
        const int w = std::max(1, int(icon->Width * scale)), h = std::max(1, int(icon->Height * scale));
        tile.BlitScaled(icon->Px.data(), icon->Width, icon->Height, Rect((size-w)/2, (size-h)/2, w, h), true);
    }
    const auto* frame = art.Image("CPanel/Buttons/IconFrame.bmp");
    if (frame && frame->Width == 2*size && frame->Height == size) {
        const int xOffset = active ? size : 0;
        for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
            const auto pixel = frame->Px[y * frame->Width + xOffset + x];
            if (!icon || (pixel & 0xffffffu) != (RGBA(0, 0, 255) & 0xffffffu))
                tile.Px[y*size+x] = pixel;
        }
    }
    if (cancelled)
        art.DrawImage(tile, "Other/QueueCancel.bmp", Rect(0, 0, size, size));
    canvas.BlitScaled(tile.Px.data(), size, size, rect, true);
}

void LotScreen::DrawQueueTop(VMAvatar* sim) {
#ifndef __3DS__
    if (Desktop) { OriginalPCUI::Get().DrawQueue(*Top,sim); return; }
#endif
    if (!sim || !sim->Thread) return;
    int x=4;
    std::string name,firstName;
    bool inspected=false;
    VisitVisibleQueue(*sim,UILiveMode::CompactQueueSlots,[&](size_t,const auto& action,bool active,bool cancelled){
        const int size=active?34:26;
        const Rect cell(x,4,size,size);
        DrawCompactQueueIcon(*Top,cell,action->IconOwner(),active,cancelled);
        if (x==4) firstName=original::UIString(action->Name);
        if (!cancelled && Live->_CompactQueueOwner==sim->ObjectID && Live->_CompactQueueInspection==action->UID) {
            inspected=true;
            name=original::UIString(action->Name);
            Top->StrokeRect(cell.X,cell.Y,cell.W,cell.H,RGBA(255,220,110));
        }
        x+=size+3;
    });
    if (!inspected) {
        Live->_CompactQueueInspection.reset();
        name=std::move(firstName);
    }
    if (!name.empty())
        front::TextUTF8(*Top,FontId::Bold,4,41,front::FitUTF8(FontId::Bold,name,Top->Width-8),
            RGBA(255,255,255),RGBA(0,0,0,200));

}

void LotScreen::DrawHeadlines(Canvas& scene) {
    auto world = S->World();
    int zoom = (int)world->State.Zoom();
    int level = world->State.Level();
    for (auto e : S->VM()->Entities) {
        if (e == nullptr || e->Headline == nullptr || e->HeadlineRenderer == nullptr) continue;
        if (e->Position().Level > level || e->Position().TileX() < 0) continue;
        auto r = dynamic_cast<UIHeadlineRenderer*>(e->HeadlineRenderer.get());
        if (r == nullptr) continue;
        auto av = dynamic_cast<VMAvatar*>(e);
        // C# AvatarComponent: head bone + 0.66 tiles; ObjectComponent: position + 0.66
        float lift = av ? ((av->GetPersonData(FSO::SimAntics::Model::VMPersonDataVariable::PersonsAge) < 18) ? 1.5f : 2.05f) : 0.66f;
        if (av && av->IsPet()) lift = 1.3f;
        float x, y;
        if (!S->EntityScreenPos(e, x, y, lift)) continue;
        int w, h;
        r->Size(zoom, w, h);
        if (x < -w || y < -h || x > scene.Width + w || y > scene.Height + h) continue;
        // Sims: the balloon sits above the head and the plumbob; keep it on screen (TS1 balloons never leave the view)
        float zs = zoom == 3 ? 2.0f : (zoom == 2 ? 1.0f : 0.5f);
        int by = av ? (int)y - h / 2 - (int)(14 * zs) : (int)y;
        by = std::max(h / 2 + 2, by);
        r->Draw(scene, (int)x, by, zoom);
    }
}

void LotScreen::DrawMoneyHeadlines() {
    const auto* world = S->World();
    const int zoom = static_cast<int>(world->ViewZoom());
    const int offset = (175 >> (3 - zoom)) + (zoom == 1 ? 4 : 0);
    const int scale = S->SceneScale();
    for (auto* entity : S->VM()->Context->SetToNextCache->Avatars) {
        const auto* avatar = static_cast<const FSO::LotView::Components::AvatarComponent*>(entity->WorldUI.get());
        if (!avatar || !avatar->Visible || !avatar->Avatar || entity->Dead || avatar->Level > world->State.Level()) continue;
        const int amount = static_cast<const VMAvatar*>(entity)->ActiveMoneyHeadline();
        if (amount == 0) continue;
        float x, y;
        if (!S->EntityScreenPos(entity, x, y, 0)) continue;
        const auto headline = original::FormatMoneyHeadline(amount, true, 255);
        const int width = TextWidth(FontId::Title, headline.text);
        DrawTextShadow(*Top, FontId::Title, static_cast<int>(x * scale) - width / 2,
            static_cast<int>(y * scale) - offset - LineHeight(FontId::Title) / 2,
            headline.text, headline.color, RGBA(0, 0, 0));
    }
}

void LotScreen::DrawPopups() {
    auto world = S->World();
    for (size_t i = 0; i < _Popups.size();) {
        auto& p = _Popups[i];
        double t = (Time - p.Start) / 2500.0;
        if (t >= 1.0) { _Popups.erase(_Popups.begin() + (long)i); continue; }
        float x = Top->Width / 2.0f, y = Top->Height / 2.0f;
        if (p.X > -100) {
            auto sp = TileToScreen(*world, st::Vector3(p.X, p.Y, (world->State.Level() - 1) * 2.95f / 3.0f + 1.6f));
            x = sp.X * S->SceneScale(); y = sp.Y * S->SceneScale();
        } else if (p.SX >= 0) { x = (float)p.SX; y = (float)p.SY; }
        y -= (float)(t * 36.0);
        const int alpha = t < 0.7 ? 255 : int(255 * (1.0 - t) / 0.3);
        const auto headline = original::FormatMoneyHeadline(p.Amount, false, alpha);
        const int w = TextWidth(FontId::Title, headline.text);
        int tx = std::max(2, std::min(Top->Width - w - 2, (int)x - w / 2)); // FIX(sims) QA2: never cut off at the screen edge
        DrawTextShadow(*Top, FontId::Title, tx, (int)y, headline.text, headline.color, RGBA(0, 0, 0, alpha * 3 / 4));
        i++;
    }
}

void LotScreen::DrawCursor() {
    int alpha = PointerAlpha(); // ADDED(sims): hidden after a touch / faded out after the idle time
    if (alpha <= 0) return;
    int hx = 0, hy = 0;
    auto cur = UIGraphics::Get().Cursor(PanelOf(this)->CursorArt(), hx, hy);
    if (cur == nullptr) cur = UIGraphics::Get().Cursor("Shared/cursors/hand.cur", hx, hy);
    if (cur != nullptr && alpha < 255) {
        for (int y = 0; y < cur->Height; y++)
            for (int x = 0; x < cur->Width; x++) Top->BlendA(CursorX - hx + x, CursorY - hy + y, cur->Px[(size_t)y * cur->Width + x], alpha);
    } else if (cur != nullptr) Top->Blit(cur->Px.data(), cur->Width, cur->Height, CursorX - hx, CursorY - hy, true);
    else {
        Top->FillTriangle(CursorX, CursorY, CursorX + 10, CursorY + 6, CursorX + 4, CursorY + 11, RGBA(255, 255, 255));
        Top->Line(CursorX, CursorY, CursorX + 10, CursorY + 6, RGBA(0, 0, 0));
        Top->Line(CursorX, CursorY, CursorX + 4, CursorY + 11, RGBA(0, 0, 0));
    }
}

void LotScreen::DrawLotScene(Canvas& scene) {
    auto& s = *S;
    auto& f = s.LastFrame();
    const bool portableWorld = bool(s.World()->PortableFrame());
#if defined(__vita__)
    namespace hud=FSO::Common::VitaHudTrace;
    hud::PhaseTimer sceneTimer(hud::Current.Scene);
    const auto copyStarted=hud::Enabled?hud::Now():0;
#endif
    if (portableWorld) scene.BeginTransparentFrame();
    else {
#if defined(__vita__) && defined(__ARM_NEON)
    if(hud::FastCopy){
        const auto count=f.Color.size();
        const auto* source=f.Color.data();auto* destination=scene.Px.data();
        size_t i=0;
        for(;i+16<=count;i+=16){
            const auto a=vld1q_u32(source+i),b=vld1q_u32(source+i+4);
            const auto c=vld1q_u32(source+i+8),d=vld1q_u32(source+i+12);
            vst1q_u32(destination+i,a);vst1q_u32(destination+i+4,b);
            vst1q_u32(destination+i+8,c);vst1q_u32(destination+i+12,d);
        }
        std::copy(source+i,source+count,destination+i);
    } else
#endif
    std::copy(f.Color.begin(), f.Color.end(), scene.Px.begin());
    }
#if defined(__vita__)
    if(hud::Enabled)hud::Current.Copy+=hud::Now()-copyStarted;
#endif
    auto sim = s.SelectedSim();
#ifndef __3DS__
    // The live cursor already owns the bounded pick and current interaction
    // eligibility. Highlight that same generation, never pick/query the VM again.
    if(!portableWorld && Desktop && CurrentMode==Mode::Live && P.Active && !P.FromTouch && DesktopHover &&
       !DesktopHover->external_modal && !HasModalSimDialog() && !Pie.IsOpen &&
       CameraCursor=="Shared/cursors/LiveObjectAvail.cur") {
        auto* vm=s.VM();auto* target=vm->GetObjectById(Live->_CursorPick.ID());
        if(target && !target->Dead && Live->_CursorPick.Matches(target)) {
            std::vector<int16_t> ids;
            if(target->MultitileGroup)for(auto part:target->MultitileGroup->Objects) {
                if(part && !part->Dead)ids.push_back(part->ObjectID);
            } else ids.push_back(target->ObjectID);
            DrawObjectHover(*s.World(),f,scene,DesktopHover->object_mask,ids);
        }
    }
#endif
    bool live = CurrentMode == Mode::Live || CurrentMode == Mode::Options;
    if (live) {
        DrawHeadlines(scene);
        // plumbob over the selected Sim (TS1)
        DrawOriginalSelectedCrystal(scene, *s.World(), f, sim, Time);
        if (!Desktop && CurrentMode == Mode::Live && (!CompactLivePanelOpen() || !Live->Expanded))
            UpdateTouchThumbnail(scene.Px.data(), scene.Width, scene.Height, UILiveMode::TouchArea(PanelRect));
        if (!Desktop && Pie.IsOpen && PieMarkX >= 0) {
            int r = 6 + (int)(2 * std::sin((float)Time / 120.0f));
            scene.StrokeCircle((int)PieMarkX, (int)PieMarkY, r, RGBA(255, 255, 255, 230));
            scene.StrokeCircle((int)PieMarkX, (int)PieMarkY, r + 1, RGBA(0, 0, 0, 150));
        }
    }
}

void LotScreen::DrawTop() {
#if defined(__vita__)
    namespace hud=FSO::Common::VitaHudTrace;
    hud::PhaseTimer topTimer(hud::Current.Top);
#endif
    auto& s = *S;
    const auto& frame = s.LastFrame();
    if (frame.Width * s.SceneScale() != Top->Width || frame.Height * s.SceneScale() != Top->Height ||
        frame.Color.size() != size_t(frame.Width) * frame.Height || Top->Px.size() != size_t(Top->Width) * Top->Height) return;
    if (s.SceneScale() == 2 && CurrentMode != Mode::Live && CurrentMode != Mode::Options) {
        ExpandLotScene2x(frame.Color.data(),Top->Px.data(),frame.Width,frame.Height);
    } else if (s.SceneScale() == 2) {
        // Borrow the output pixels for the small scene and its depth-tested
        // overlays. Expand backwards in the same allocation before drawing UI.
        Canvas scene;
        scene.Width = frame.Width;
        scene.Height = frame.Height;
        scene.Px.swap(Top->Px);
        struct RestorePixels {
            Canvas& output;
            Canvas& scene;
            ~RestorePixels() { output.Px.swap(scene.Px); }
        } restore{*Top, scene};
        DrawLotScene(scene);
        ExpandLotScene2x(scene.Px.data(),scene.Px.data(),scene.Width,scene.Height);
    } else {
        DrawLotScene(*Top);
    }
    // The compact cursor uses a small marker at the visible pick, so it
    // needs no second sprite pass or expandable silhouette buffer.
    const int hoverAlpha = _CompactHoveredObject ? PointerAlpha() : 0;
    if (hoverAlpha > 0 && _CompactHoveredObject && _CompactHoverScroll == s.PlayerScrollRevision &&
        CompactWorldPointerOwned() && P.Active && !P.FromTouch) {
        const auto bright = RGBA(255, 218, 94, hoverAlpha);
        const auto dark = RGBA(18, 22, 38, hoverAlpha);
        Top->StrokeRect(CursorX - 8, CursorY - 8, 17, 17, dark);
        Top->StrokeRect(CursorX - 7, CursorY - 7, 15, 15, bright);
    }
    if (CurrentMode == Mode::Live) {
#if defined(__vita__)
        hud::PhaseTimer queueTimer(hud::Current.Queue);
#endif
        DrawQueueTop(s.SelectedSim());
    }
    DrawMoneyHeadlines();
    DrawPopups();
    Buy->BeginCompactQueryFrame();
    PanelOf(this)->DrawTop(*Top);
    if (!TopTip.empty() && Time < TopTipUntil) {
        int w = TextWidth(FontId::Bold, TopTip) + 10;
        int x = std::max(2, std::min(Top->Width - w - 2, TopTipX - w / 2)), y = std::max(2, std::min(Top->Height - 20, TopTipY));
        Top->FillRoundRect(x, y, w, 17, 4, RGBA(255, 255, 210, 235));
        Top->StrokeRoundRect(x, y, w, 17, 4, RGBA(0, 0, 0, 200));
        DrawText(*Top, FontId::Bold, x + 5, y + 2, TopTip, TopTipColor ? TopTipColor : RGBA(0, 0, 0));
    }
    // level indicator when not on the ground floor (TS1 shows the story in the view controls)
    if (s.World()->State.Level() > 1) {
        const int story = s.World()->State.Level() - 1;
        if (Desktop) {
            char lv[32]; snprintf(lv, sizeof lv, "%s", GameText::Get().UI(138, story, "Second Story").c_str());
            DrawTextShadow(*Top, FontId::Small, Top->Width - 4 - TextWidth(FontId::Small, lv), Top->Height - 16, lv, RGBA(255, 255, 255), RGBA(0, 0, 0, 180));
        } else {
            constexpr auto font = FontId::Small;
            const auto label = front::FitUTF8(font, GameText::Get().UIUTF8(138, story, "Second Story"), Top->Width - 8);
            front::TextUTF8(*Top, font, Top->Width - 4 - front::TextWidthUTF8(font, label),
                            Top->Height - 16, label, RGBA(255, 255, 255), RGBA(0, 0, 0, 180));
        }
    }
    DrawCheatOverlays();
    DrawCursor();
    if (!Desktop && ShowsPauseLabel()) {
        constexpr auto font = front::TS1Size::S12;
        const auto text = front::FitUTF8(font,GameText::Get().UIUTF8(148,0,"Paused"),112);
        const int width = front::TextWidthUTF8(font,text) + 8;
        const Rect caption(Top->Width-width-4,4,width,21);
        Top->FillRoundRect(caption,4,RGBA(16,16,30,215));
        front::TextCenteredUTF8(*Top,font,caption,text,RGBA(255,76,68));
    }
    if (ShowStats && !StatsLine.empty()) {
        Top->FillRect(0, Top->Height - 14, Top->Width, 14, RGBA(0, 0, 0, 150));
        DrawText(*Top, FontId::Small, 4, Top->Height - 14, StatsLine, RGBA(200, 255, 200));
    }
}

// TS1(sims): the debug views the original's cheats switch on (app/ui/UICheatConsole):
//   tile_info       the tile under the cursor: position, story, room, floor pattern, wall segments, terrain, grass
//   route_balloons  a balloon on every waypoint of the routes the Sims are walking (draw_routes: the path as a line)
void LotScreen::DrawCheatOverlays() {
    auto& C = CheatState::Get();
    auto world = S->World();
    auto vm = S->VM();
    if (world == nullptr || vm == nullptr) return;
    if (C.RouteBalloons || C.DrawRoutes) {
        int level = world->State.Level();
        for (auto e : vm->Entities) {
            auto av = dynamic_cast<VMAvatar*>(e);
            if (av == nullptr || av->Thread == nullptr || av->Position().Level > level) continue;
            for (auto& frame : av->Thread->Stack) {
                auto rf = dynamic_cast<FSO::SimAntics::Engine::VMRoutingFrame*>(frame.get());
                if (rf == nullptr) continue;
                std::vector<st::Vector2> pts;
                float z = (av->Position().Level - 1) * 2.95f;
                if (rf->WalkTo) for (auto& p : *rf->WalkTo) pts.push_back(TileToScreen(*world, st::Vector3(p.X / 16.0f, p.Y / 16.0f, z)));
                for (auto& point : pts) point = point * float(S->SceneScale());
                if (C.DrawRoutes) {
                    float sx, sy;
                    if (S->EntityScreenPos(av, sx, sy, 0.0f) && !pts.empty()) Top->Line(int(sx * S->SceneScale()), int(sy * S->SceneScale()), (int)pts[0].X, (int)pts[0].Y, RGBA(255, 255, 0, 220));
                    for (size_t i = 1; i < pts.size(); i++) Top->Line((int)pts[i - 1].X, (int)pts[i - 1].Y, (int)pts[i].X, (int)pts[i].Y, RGBA(255, 255, 0, 220));
                }
                if (C.RouteBalloons) for (auto& p : pts) {
                    int x = (int)p.X, y = (int)p.Y - 10;
                    Top->FillCircle(x, y, 4, RGBA(255, 255, 255, 230));
                    Top->StrokeCircle(x, y, 4, RGBA(0, 0, 0, 200));
                    Top->Line(x, y + 4, x, y + 10, RGBA(255, 255, 255, 200));
                }
                break; // the innermost route only
            }
        }
    }
    if (C.TileInfo) {
        auto arch = vm->Context->Architecture();
        auto tile = world->State.WorldSpace.GetTileAtPosWithScroll(S->ScenePoint(CursorX, CursorY));
        int tx = (int)std::floor(tile.X), ty = (int)std::floor(tile.Y), lv = world->State.Level();
        char b[160];
        if (arch && tx >= 0 && ty >= 0 && tx < arch->Width && ty < arch->Height) {
            auto f = arch->GetFloor((int16_t)tx, (int16_t)ty, (int8_t)lv);
            auto w = arch->GetWall((int16_t)tx, (int16_t)ty, (int8_t)lv);
            int room = 0;
            if (lv - 1 < (int)arch->Rooms.size() && (size_t)(ty * arch->Width + tx) < arch->Rooms[(size_t)(lv - 1)].Map.size())
                room = (int)(arch->Rooms[(size_t)(lv - 1)].Map[(size_t)(ty * arch->Width + tx)] & 0xFFFF);
            int alt = arch->Terrain ? arch->GetTerrainHeight((int16_t)tx, (int16_t)ty) : 0;
            int grass = arch->Terrain ? arch->GetTerrainGrass((int16_t)tx, (int16_t)ty) : 0;
            snprintf(b, sizeof b, "tile %d,%d  story %d  room %d  floor %d  wall %02X  alt %d  grass %d%s", tx, ty, lv, room, (int)f.Pattern,
                     (int)w.Segments, alt, grass, vm->Context->IsUserOutOfBounds(FSO::LotView::Model::LotTilePos::FromBigTile((int16_t)tx, (int16_t)ty, (int8_t)lv)) ? "  (locked)" : "");
        } else snprintf(b, sizeof b, "tile %d,%d  (off the lot)", tx, ty);
        int w = TextWidth(FontId::Small, b) + 8;
        Top->FillRect(Top->Width - w - 2, Top->Height - 32, w, 14, RGBA(0, 0, 0, 170));
        DrawText(*Top, FontId::Small, Top->Width - w + 2, Top->Height - 32, b, RGBA(255, 255, 160));
    }
}

void LotScreen::DrawBottom() {
    Bottom->Clear(RGBA(4, 6, 40));
    Hits.clear();
    UIUCP::Draw(*this, *Bottom, GadgetRect);
    PanelOf(this)->Draw(*Bottom, PanelRect);
    _CompactPaneDrawn=true;
    if(_CompactModeFadeStart>=0&&(!BlendPreviousModePane(*Bottom,_CompactPreviousPane,PanelRect,Time-_CompactModeFadeStart))){
        _CompactPreviousPane={};
        _CompactModeFadeStart=-1;
    }
    // TS1: the active Sim's head in the middle of the pie (C# UIPieMenu draws the avatar head)
    if (Pie.IsOpen) Pie.Draw(*Bottom, S->SelectedSim() ? FaceFor(S->SelectedSim(), 0) : nullptr);
}

// ======================================================================= scripting

bool LotScreen::ScriptButtonPos(const std::string& id, int& x, int& y) const {
    for (auto& h : Hits) if (h.Id == id) { x = h.R.X + h.R.W / 2; y = h.R.Y + h.R.H / 2; return true; }
    return false;
}

bool LotScreen::ScriptObjectPos(const std::string& name, int& x, int& y, std::string* found) {
    auto& s = *S;
    auto world = s.World();
    std::string want = Lower(name);
    if (ViewRect.W <= 0) return false;
    for (auto e : s.VM()->Entities) {
        if (e == nullptr || e->WorldUI == nullptr || e == s.GotoObject) continue;
        if (Lower(e->ToString()).find(want) == std::string::npos) continue;
        float cx, cy;
        float lift = dynamic_cast<VMAvatar*>(e) ? 1.2f : 0.4f;
        if (!s.EntityScreenPos(e, cx, cy, lift)) continue;
        if (e->Position().Level != world->State.Level()) continue;
        cx *= s.SceneScale(); cy *= s.SceneScale();
        if (cx < 30 || cy < 30 || cx > Top->Width - 30 || cy > Top->Height - 30) {
            s.CenterOn(e);
            s.Draw();
            if (!s.EntityScreenPos(e, cx, cy, lift)) continue;
            cx *= s.SceneScale(); cy *= s.SceneScale();
        }
        int16_t want_id = e->ObjectID;
        int16_t leader = (e->MultitileGroup != nullptr) ? e->MultitileGroup->GetInteractionGroupLeader(e)->ObjectID : want_id;
        for (int rad = 0; rad <= 40; rad += 3) {
            for (int dy = -rad; dy <= rad; dy += 3) for (int dx = -rad; dx <= rad; dx += 3) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                int tx = (int)cx + dx, ty = (int)cy + dy;
                if (tx < 0 || ty < 0 || tx >= Top->Width || ty >= Top->Height) continue;
                int bx, by; TopToView(tx, ty, bx, by);
                int rtx, rty; ViewToTop(bx, by, rtx, rty);
                auto hit = s.PickDisplayObject(rtx, rty);
                if (hit.ObjectID == 0) continue;
                auto he = s.VM()->GetObjectById(hit.ObjectID);
                int16_t hl = (he && he->MultitileGroup) ? he->MultitileGroup->GetInteractionGroupLeader(he)->ObjectID : hit.ObjectID;
                if (hit.ObjectID == want_id || hl == leader) {
                    x = bx; y = by;
                    if (found) *found = e->ToString();
                    return true;
                }
            }
        }
    }
    return false;
}

std::string LotScreen::DescribeQueue() {
    std::string r;
    auto sim = S->SelectedSim();
    if (sim == nullptr || sim->Thread == nullptr) return r;
    r = sim->ToString() + ":";
    for (auto& a : sim->Thread->Queue)
        r += " [" + a->Name + (a->Callee ? " @ " + a->Callee->ToString() : std::string("")) + (a->Cancelled ? " (cancelled)" : "") + "]";
    auto p = sim->Position();
    char b[64]; snprintf(b, sizeof b, " pos (%d,%d)", p.TileX(), p.TileY());
    return r + b;
}

}
