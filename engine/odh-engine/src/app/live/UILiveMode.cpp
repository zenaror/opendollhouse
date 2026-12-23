/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — see UILiveMode.h (FreeSims UI/Panels/UILiveMode.cs, UIInteractionQueue.cs, UIPersonGrid.cs,
// UIPersonPage.cs, UIJobInfo.cs)
#include "app/live/UILiveMode.h"
#include "app/live/VisibleQueue.h"
#include "app/ui/LiveInventorySort.h"
#include "app/ui/LiveHousePanel.h"
#include "app/ui/OriginalTextEncoding.h"
#include "app/ui/LivePanelAssets.h"
#include "app/ui/DialogObjectPicture.h"
#include "app/front/CompactText.h"
#include "app/front/CompactControlText.h"
#include "catalog_object_thumbnail_core.hpp"
#include "original_live_help.hpp"
#include "audio/GameAudio.h"
#include "app/LotScreen.h"
#include "app/Font.h"
#include "app/Theme.h"
#include "app/WorldPicking.h"
#include "app/ui/UIGraphics.h"
#include "app/ui/GameText.h"
#include "content/TS1SimDesc.h"
#include "app/ui/UIUCP.h"
#include "content/ContentManager.h"
#include "content/TS1JobProvider.h"
#include "content/TS1FriendshipThreshold.h"
#include "files/FilePool.h"
#include "app/front/ResGraphics.h"
#include "content/TS1NeighbourProvider.h"
#include "content/TS1PersonalText.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMQueuedAction.h"
#include "simantics/engine/VMTS1Neighbourhood.h"
#include "simantics/model/VMMotive.h"
#include "simantics/model/VMPersonDataVariable.h"
#include "files/formats/iff/chunks/BMP.h"
#include "files/formats/iff/chunks/CARR.h"
#include "files/formats/iff/chunks/CTSS.h"
#include "files/formats/iff/chunks/NBRS.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "files/formats/iff/chunks/STR.h"
#include "world/World.h"
#include <algorithm>
#include <cstdio>
#include <charconv>
#include <map>
#include <memory>
#include <set>

namespace simapp {

using namespace FSO::SimAntics;
using FSO::SimAntics::Model::VMMotive;
using FSO::SimAntics::Model::VMPersonDataVariable;
using front::FitUTF8;
using front::TextUTF8;
using front::TextCenteredUTF8;
using front::WrapUTF8;
using front::TextWidthUTF8;

namespace {
using namespace FSO::Files::Formats::IFF::Chunks;

std::string LabelUTF8(STR& table, int index) {
    const auto* set = table.GetLanguageSet(STRLangCode::Default);
    if (!set) return {};
    const auto language = uint8_t(set - table.LanguageSets.data() + 1);
    return original::PersonalToUTF8(table.GetString(index), language,
                                    table.SourceFormat == -1 || table.SourceFormat == -4);
}

bool CompactFameEligible(VMAvatar& sim) {
    return !sim.IsPet() && sim.GetPersonData(VMPersonDataVariable::JobType)==0 &&
        sim.GetPersonData(VMPersonDataVariable(80))>0;
}

auto CompactFameResource(FSO::Content::Content* content, VMAvatar& sim) {
    return content && CompactFameEligible(sim) ? content->GetFameResource() : nullptr;
}

std::optional<std::string> CompactCareerTitle(FSO::Content::TS1::TS1JobProvider& jobs,VMAvatar& sim,
                                              int16_t job,unsigned level,bool inPanel) {
    auto* base=jobs.JobStrings(job);
    auto* alternate=jobs.JobStrings(int16_t(uint16_t(job)+1000u));
    odh_host::LiveCareerLabelReader alt;
    if (alternate) alt=[&](unsigned index){return original::SelectedWorkLabel(alternate,index);};
    const bool gender=(sim.GetPersonData(VMPersonDataVariable::Gender)&1)!=0;
    return odh_host::live_career_title([&](unsigned index){return original::SelectedWorkLabel(base,index);},
        alt,level,gender,inPanel);
}

Canvas CompactHelpObject(uint32_t guid) {
    if (!guid) return {};
    const auto thumbnail=original::BuildHelpObjectThumbnail(guid,false);
    const auto& image=thumbnail.image;
    if (!image.width || !image.height) return {};
    Canvas canvas(image.width,image.height);
    for (size_t i=0;i<image.pixels.size();++i) {
        const auto& rgba=image.pixels[i];
        canvas.Px[i]=RGBA(rgba[0],rgba[1],rgba[2],rgba[3]);
    }
    return canvas;
}

Canvas CompactFameActivity(uint32_t key) {
    if (key>=0x11 && key<=0x13) {
        if (const auto* image=UIGraphics::Get().Image(original::fame_set_bitmaps[key-0x11])) return *image;
        return {};
    }
    return CompactHelpObject(key);
}

FSO::Content::TS1::TS1PersonalText NeighborText(FSO::Content::Content& content, uint32_t guid) {
    const auto* object = content.WorldObjects ? content.WorldObjects->Get(guid,true) : nullptr;
    if (!object || !object->Resource || !object->OBJ) return {};
    return FSO::Content::TS1::ResolvePersonalText(object->Resource->Get<CTSS>(object->OBJ->CatalogStringsID));
}
}

static constexpr const char* MotiveNames[]{"Hunger","Comfort","Hygiene","Bladder","Energy","Fun","Social","Room"};

static constexpr VMPersonDataVariable PersonalityTraits[] = {
    VMPersonDataVariable::NeatPersonality, VMPersonDataVariable::OutgoingPersonality,
    VMPersonDataVariable::ActivePersonality, VMPersonDataVariable::PlayfulPersonality,
    VMPersonDataVariable::NicePersonality
};

UILiveMode::UILiveMode(LotScreen* owner) : UIModePanel(owner) {
    auto& gt = GameText::Get();
    // Live.iff STR# 130: Hunger 1, Energy 3, Comfort 5, Fun 7, Hygiene 9, Social 11, Bladder 13, Room 15
    static const int idx[8] = { 1, 5, 9, 13, 3, 7, 11, 15 };
    for (int i = 0; i < 8; i++) Motives.MotiveNames[i] = gt.LiveUTF8(130, idx[i], Motives.MotiveNames[i].c_str());
}

void UILiveMode::Activate() {
    Motives.Reset(); _MotiveSim = -1; _HouseSnapshotAt = -1;
    _CompactInventoryIcons.clear();
    _CompactQueueInspection.reset();
    _CompactQueueOwner=0;
    _CareerAlertSince.reset();
}

std::string UILiveMode::CursorArt() const { return _CursorArt; }

// ======================================================================= input

bool UILiveMode::Tap(const std::string& id) {
    auto& s = *L->S;
    if (id.rfind("sim", 0) == 0) {
        int i = atoi(id.c_str() + 3);
        if (i == s.Selected && s.World()) {
            const auto before = s.World()->State.CenterTile();
            const auto level = s.World()->State.Level();
            s.CenterOn(s.SelectedSim());
            if (before != s.World()->State.CenterTile() || level != s.World()->State.Level())
                ++s.PlayerScrollRevision;
        }
        s.Select(i);
        return true;
    }
    if (id.rfind("queue", 0) == 0) {
        int i = atoi(id.c_str() + 5);
        if (i >= 0 && i < (int)_QueueUIDs.size()) {
            const auto uid = _QueueUIDs[(size_t)i];
            auto caller = s.SelectedSim();
            if (!caller || caller->ObjectID != _QueueOwner) return true;
            auto thread = caller ? caller->Thread.get() : nullptr;
            const int callerID = caller ? caller->ObjectID : 0;
            const auto callerGUID = caller && caller->Object && caller->Object->OBJ ? caller->Object->OBJ->GUID : 0u;
            std::shared_ptr<Engine::VMQueuedAction> action;
            if (thread) for (const auto& queued : thread->Queue) if (queued && queued->UID == uid) { action = queued; break; }
            if (!L->Desktop) {
                if (!action || action->Cancelled) return true;
                if (_CompactQueueOwner!=callerID || _CompactQueueInspection!=uid) {
                    _CompactQueueOwner=callerID;
                    _CompactQueueInspection=uid;
                    return true;
                }
                _CompactQueueInspection.reset();
            }
            const bool activeBefore = action && thread && thread->ActiveAction() == action;
            if (L->Log) {
                char trace[256];
                std::snprintf(trace, sizeof trace,
                    "[player-cancel] request caller{oid=%d guid=%08x} uid=%u found=%d active_before=%d tree=%d interaction=%d cancelled_before=%d person_priority_before=%d\n",
                    callerID, unsigned(callerGUID), unsigned(uid), int(bool(action)), int(activeBefore),
                    action && action->ActionRoutine ? int(action->ActionRoutine->ID) : -1,
                    action ? action->InteractionNumber : -1,
                    action ? int(action->Cancelled) : -1,
                    caller ? int(caller->GetPersonData(Model::VMPersonDataVariable::Priority)) : -1);
                *L->Log += trace;
            }
            s.CancelAction(uid); // UIInteractionQueue -> VMNetInteractionCancelCmd, once
            simaudio::GameAudio::Get().PlayUI("ui_queue_delete");
            if (L->Log) {
                // Retain the action while cancellation may remove it. Authenticate
                // the original caller before reading a possibly changed live queue.
                const bool callerLive = caller && s.VM()->GetObjectById(callerID) == caller && !caller->Dead && caller->Object && caller->Object->OBJ && caller->Object->OBJ->GUID == callerGUID;
                const bool sameThread = callerLive && caller->Thread.get() == thread;
                const bool retained = action && sameThread && std::find(thread->Queue.begin(), thread->Queue.end(), action) != thread->Queue.end();
                char trace[256];
                std::snprintf(trace, sizeof trace,
                    "[player-cancel] result caller{oid=%d guid=%08x} uid=%u retained=%d cancelled=%d caller_live=%d person_priority=%d\n",
                    callerID, unsigned(callerGUID), unsigned(uid), int(retained), action ? int(action->Cancelled) : -1,
                    int(callerLive), callerLive ? int(caller->GetPersonData(Model::VMPersonDataVariable::Priority)) : -1);
                *L->Log += "cancel queue item\n";
                *L->Log += trace;
            }
        }
        return true;
    }
    if(id=="tab_interest"){
        auto selected=s.SelectedSim();
        if(!selected||selected->Dead||selected->IsPet())return false;
    }
    if (id.rfind("tab_", 0) == 0) {
#ifndef __3DS__
        if(L->Desktop){_DesktopInventory.ClosePopup();_DesktopFame.ClosePopup();_DesktopCareer.Reset();}
#endif
        Tab t = Tab::Mood;
        if (id == "tab_job") t = Tab::Job;
        else if (id == "tab_pers") t = Tab::Personality;
        else if (id == "tab_rel") t = Tab::Relationships;
        else if (id == "tab_house") t = Tab::House;
        else if (id == "tab_inv") t = Tab::Inventory;
        else if (id == "tab_interest") t = Tab::Interests;
        if (t == Tab::House) _HouseSnapshotAt = -1;
        if (t == CurrentTab) Expanded = !Expanded;
        else CurrentTab = t;
        _RelScroll = 0;
        _InterestScroll = 0;
        _CompactInterestTopic = -1;
        _CompactDetailTitle.clear();
        return true;
    }
    constexpr std::string_view relationshipFilter="rel_filter_";
    if(id.size()==relationshipFilter.size()+1&&id.rfind(relationshipFilter,0)==0
        &&id.back()>='0'&&id.back()<='3'){
        _RelationshipFilter=static_cast<odh_host::LiveRelationshipFilter>(id.back()-'0');
        _RelScroll=0;
        return true;
    }
#ifndef __3DS__
    if(L->Desktop&&id.rfind("pc_career_",0)==0)return original::HandleDesktopCareerInput(s,_DesktopCareer,id);
    if(L->Desktop&&(id=="pc_fame_level"||id=="pc_fame_close")) {
        _DesktopFame.Reconcile(original::CaptureDesktopFame(s));
        _DesktopFame.level_open=id=="pc_fame_level"&&!_DesktopFame.level_open;
        if(!_DesktopFame.level_open)_DesktopFame.popup.Close();
        return true;
    }
    if(L->Desktop&&id.rfind("pc_inv_",0)==0) {
        const auto layout=original::DesktopOriginalInventoryLayout(L->Top->Width,L->Top->Height,original::TextLanguage());
        return original::HandleDesktopInventoryInput(s,_DesktopInventory,id,layout?layout->cells.size():0);
    }
#endif
    if (!L->Desktop && id.rfind("compact_detail_",0)==0) {
        ReconcileCompactWorkDetail(s.SelectedSim());
        if (id=="compact_detail_close") { _CompactDetailTitle.clear(); return true; }
        if (id=="compact_detail_prev") { _CompactDetailScroll=std::max(0,_CompactDetailScroll-1); return true; }
        if (id=="compact_detail_next") { ++_CompactDetailScroll; return true; }
        if (CurrentTab==Tab::Inventory && ReconcileCompactInventory(s.SelectedSim())) return true;
        return OpenCompactDetail(id);
    }
    if (id.rfind("inv_sort", 0) == 0) {
        _InvSort = std::clamp(atoi(id.c_str() + 8),0,2); _InvScroll = 0; return true;
    }
    if (id == "inv_prev") { _InvScroll = std::max(0, _InvScroll - 1); return true; }
    if (id == "inv_next") { _InvScroll++; return true; }
    if (id == "interest_close") { _CompactInterestTopic = -1; return true; }
    if (!L->Desktop && id.rfind("interest_topic_",0)==0) {
        _CompactInterestTopic = atoi(id.c_str()+15);
        Expanded = true;
        return true;
    }
    if (id == "interest_prev") { _InterestScroll = std::max(0, _InterestScroll - 1); return true; }
    if (id == "interest_next") { _InterestScroll++; return true; }
    if (id == "rel_prev") { _RelScroll = std::max(0, _RelScroll - 1); return true; }
    if (id == "rel_next") { _RelScroll++; return true; }
    if (id == "panel") { Expanded = !Expanded; return true; }
    return false;
}

bool UILiveMode::Buttons(const AppInput& in) {
#ifndef __3DS__
    if(L->Desktop&&(in.Down&BTN_B)&&_DesktopCareer.popup.open){_DesktopCareer.Close();return true;}
#endif
    auto& s = *L->S;
    if (!s.Family.empty()) {
        int n = (int)s.Family.size();
        if (in.Down & BTN_RIGHT) s.Select((s.Selected + 1) % n);
        if (in.Down & BTN_LEFT) s.Select((s.Selected + n - 1) % n);
    }
    if (in.Down & BTN_Y) s.CenterOn(s.SelectedSim());
    if ((in.Down & BTN_B) && !_CompactDetailTitle.empty()) { _CompactDetailTitle.clear(); return true; }
    if ((in.Down & BTN_B) && _CompactInterestTopic >= 0) { _CompactInterestTopic = -1; return true; }
    if (!L->Desktop && (in.Down & BTN_B) && _CompactQueueInspection) {
        _CompactQueueInspection.reset();
        return true;
    }
    if ((in.Down & BTN_B) && Expanded) { Expanded = false; return true; }
    return false;
}

void UILiveMode::PointerUpdate() {
    auto& P = L->P;
    if (!L->Desktop && (!P.Active || !L->CompactWorldPointerOwned())) {
        L->ClearCompactObjectHover();
        return;
    }
    if (P.Click) { L->OpenPieAt(P.X, P.Y); return; }
    if (!L->Desktop && !P.FromTouch && L->CursorShown) UpdateLiveCursor();
}

void UILiveMode::UpdateLiveCursor() {
    const auto& p=L->P;
    if(!p.Active || p.FromTouch || L->Pie.IsOpen)return;
    auto* vm=L->S->VM();auto& state=L->S->World()->State;
    const auto& frame=L->S->LastFrame();const auto center=state.CenterTile();
    const std::array<double,8> camera{center.X,center.Y,double(state.Zoom()),double(state.Rotation()),
        double(state.Level()),state.PreciseZoom(),double(frame.Width),double(frame.Height)};
    // Reuse the already rendered surface to notice local scene changes. A few
    // pixel samples and the entity count need no new pick buffer/render pass.
    std::uint64_t scene=vm->Entities.size();
    const int sceneX=p.X/L->S->SceneScale(), sceneY=p.Y/L->S->SceneScale();
    for(int y=sceneY-2;y<=sceneY+2;y+=2)for(int x=sceneX-2;x<=sceneX+2;x+=2)
        if(x>=0 && y>=0 && x<frame.Width && y<frame.Height)
            scene=(scene^frame.Color[size_t(y)*frame.Width+x])*1099511628211ull;
    if(_CursorRefresh.PickDue(L->Time,p.X,p.Y,camera,scene)) {
#if defined(__vita__)
        const auto id=L->S->PickDisplayedHover(p.X,p.Y);
#else
        const auto id=L->S->PickDisplayObject(p.X,p.Y).ObjectID;
#endif
        _CursorPick.Capture(id,vm->GetObjectById(id));
    }
    auto* target=vm->GetObjectById(_CursorPick.ID());
    if(!_CursorPick.Matches(target)) {
        // Removal/ID reuse is not another pick. Do not query the replacement;
        // present neutral until a new pick is admitted by the existing budget.
        _CursorPick.Clear();_CursorRefresh.InvalidatePick();
        _CursorTargetAvailable=false;
        if (!L->Desktop) L->SetCompactObjectHover(false);
        _CursorArt="Shared/cursors/LiveNothing.cur";return;
    }
    if(target && target->MultitileGroup)target=target->MultitileGroup->GetInteractionGroupLeader(target);
    auto* actor=L->S->SelectedSim();
    // VM owns entity allocations for the session: pointer+ObjectID identifies
    // reuse of a numeric ID without retaining/dereferencing an obsolete target.
    const std::array<std::uintptr_t,4> identity{reinterpret_cast<std::uintptr_t>(target),
        std::uintptr_t(target?uint16_t(target->ObjectID):0),reinterpret_cast<std::uintptr_t>(actor),
        std::uintptr_t(actor?uint16_t(actor->ObjectID):0)};
    if (_CursorRefresh.EligibilityDue(L->Time,identity)) {
        _CursorTargetAvailable=target && !target->Dead && actor && !actor->Dead &&
            !target->GetPieMenu(vm,actor,false).empty();
        _CursorArt=!target || target->Dead?"Shared/cursors/LiveNothing.cur":
            !_CursorTargetAvailable?"Shared/cursors/LiveObjectUnavail.cur":
            dynamic_cast<VMAvatar*>(target)?"Shared/cursors/LivePerson.cur":"Shared/cursors/LiveObjectAvail.cur";
    }
    if (!L->Desktop) L->SetCompactObjectHover(_CursorTargetAvailable);
}

// ======================================================================= drawing

void UILiveMode::DrawPips(Canvas& c, int x, int y, int v, int pipW, int pipH, uint32_t on, uint32_t off) {
    const int n=int(odh_host::live_panel_points(v));
    for (int i = 0; i < 10; i++) {
        c.FillRect(x + i * (pipW + 1), y, pipW, pipH, i < n ? on : off);
    }
}

void UILiveMode::DrawPortraits(Canvas& c, const Rect& r) {
    auto& s = *L->S;
    int n = (int)s.Family.size();
    if (n == 0) {
        TextUTF8(c, FontId::Small, r.X + 4, r.Y + 9, GameText::Get().UIUTF8(133, 0, "No one lives here!"), theme::Text);
        return;
    }
    int w = std::min(30, (r.W - 2) / n);
    for (int i = 0; i < n; i++) {
        auto sim = s.Family[(size_t)i];
        Rect pr(r.X + i * w, r.Y, w - 2, r.H);
        bool sel = i == s.Selected;
        const auto* face = L->FaceFor(sim, 0);
        const bool frame = UIGraphics::Get().DrawButton(c, "CPanel/People/PeopleTemplate.bmp",
            sel ? ButtonState::Highlight : ButtonState::Normal, pr);
        if (!frame) {
            c.FillRect(pr, RGBA(0, 0, 40));
            c.StrokeRect(pr.X, pr.Y, pr.W, pr.H, sel ? RGBA(0, 255, 255) : RGBA(70, 80, 160));
        }
        if (face) {
            const float scale = std::min(float(pr.W) / face->Width, float(pr.H) / face->Height) * 41.f/45.f;
            const int fw = std::max(1, int(face->Width * scale)), fh = std::max(1, int(face->Height * scale));
            c.BlitScaled(face->Px.data(), face->Width, face->Height,
                Rect(pr.X + (pr.W-fw)/2, pr.Y + (pr.H-fh)/2, fw, fh), true);
        } else {
            const auto name = original::PersonalLabelUTF8(sim->Name(), sim->PersonalTextLanguage,
                sim->PersonalTextUTF8, sim->PersonalTextAmbiguous);
            TextCenteredUTF8(c, FontId::Small, pr, FitUTF8(FontId::Small, name, pr.W - 2), theme::TextBright);
        }
        char id[16]; snprintf(id, sizeof id, "sim%d", i);
        L->Hit(pr, id);
    }
}

void UILiveMode::DrawSpeed(Canvas& c, const Rect& r) {
    static constexpr const char* art[] = {
        "cpanel/Buttons/pause.bmp", "cpanel/Buttons/Speed1.bmp",
        "cpanel/Buttons/Speed2.bmp", "cpanel/Buttons/Speed3.bmp"
    };
    for (int i = 0; i < 4; ++i) {
        const int left = r.X + r.W * i / 4;
        const int right = r.X + r.W * (i + 1) / 4;
        const Rect hit(left,r.Y,right-left,r.H);
        const Rect button(hit.X+1,hit.Y+2,hit.W-2,hit.H-4);
        const bool selected = L->Speed == i;
        if (!UIGraphics::Get().DrawButtonFit(c,art[i],
                selected ? ButtonState::Highlight : ButtonState::Normal,button)) {
            c.FillRoundRect(button,4,selected ? theme::ButtonOn : theme::ButtonBg);
            const auto ink = selected ? RGBA(30,30,30) : theme::TextBright;
            const int cx=button.X+button.W/2, cy=button.Y+button.H/2;
            if (i == 0) {
                c.FillRect(cx-4,cy-5,3,10,ink);
                c.FillRect(cx+1,cy-5,3,10,ink);
            } else {
                for (int k = 0; k < i; ++k) {
                    const int x=cx-i*5/2+k*5;
                    c.FillTriangle(x,cy-5,x,cy+5,x+5,cy,ink);
                }
            }
        }
        if (selected && i > 0)
            c.StrokeRect(button.X,button.Y,button.W,button.H,RGBA(0,255,255));
        L->Hit(hit,"speed"+std::to_string(i));
    }
}

void UILiveMode::DrawQueue(Canvas& c, const Rect& r, VMAvatar* sim) {
    c.FillRect(r, RGBA(4, 8, 50));
    c.StrokeRect(r.X, r.Y, r.W, r.H, RGBA(70, 80, 160));
    if (sim == nullptr || sim->Thread == nullptr) return;
    _QueueOwner = sim->ObjectID;
    const int columns = 3;
    const int rows = CompactQueueSlots / columns;
    const int cellWidth = (r.W - 4) / columns;
    const int cellHeight = (r.H - 4) / rows;
    const int slot = std::min(cellWidth, cellHeight) - 2;
    VisitVisibleQueue(*sim, CompactQueueSlots, [&](size_t, const auto& a, bool active, bool cancelled) {
        const int index = int(_QueueUIDs.size());
        const Rect cell(r.X + 2 + index % columns * cellWidth, r.Y + 2 + index / columns * cellHeight,
                        cellWidth, cellHeight);
        const Rect icon(cell.X + (cell.W - slot) / 2, cell.Y + (cell.H - slot) / 2, slot, slot);
        L->DrawCompactQueueIcon(c, icon, a->IconOwner(), active, cancelled);
        if (_CompactQueueOwner==sim->ObjectID && _CompactQueueInspection==a->UID)
            c.StrokeRect(cell.X,cell.Y,cell.W,cell.H,RGBA(255,220,110));
        L->Hit(cell, "queue" + std::to_string(index));
        _QueueUIDs.push_back(a->UID);
    });
    if (_QueueUIDs.empty()) DrawTextCentered(c, FontId::Small, r, "-", theme::TextDim);
}

void UILiveMode::DrawTabs(Canvas& c, const Rect& r) {
    // TS1 live mode buttons (cpanel\Buttons\Mood.bmp, Job.bmp, Personality.bmp, Relationship.BMP, House.bmp)
    // TS1(sims): Hot Date's inventory button (cpanel\Buttons\Gift.bmp, Live.iff ModeTips 6 "Inventory")
    static const char* art[] = { "cpanel/Buttons/Mood.bmp", "cpanel/Buttons/Job.bmp", "cpanel/Buttons/Personality.bmp",
                                  "cpanel/Buttons/Relationship.BMP", "cpanel/Buttons/House.bmp", "cpanel/Buttons/Gift.bmp", "cpanel/Buttons/Interest.bmp" };
    static const char* ids[] = { "tab_mood", "tab_job", "tab_pers", "tab_rel", "tab_house", "tab_inv", "tab_interest" };
    static const int tipIdx[] = { 0, 2, 4, 1, 3, 6, 5 }; // Live.iff STR# 134 ModeTips
    static const char* fallback[] = { "Mood", "Job", "Personality", "Relationships", "House", "Inventory", "Interests" };
    const int w = r.W / int(std::size(art));
    auto* selected = L->S->SelectedSim();
    for (int i = 0; i < int(std::size(art)); i++) {
        Rect tr(r.X + i * w, r.Y, w - 2, r.H);
        const bool enabled = i != int(Tab::Interests) || (selected && !selected->IsPet() && !selected->Dead);
        bool sel = enabled && (int)CurrentTab == i;
        c.FillRoundRect(tr, 4, sel ? RGBA(30, 60, 160) : RGBA(14, 22, 90));
        if (sel) c.StrokeRoundRect(tr.X, tr.Y, tr.W, tr.H, 4, RGBA(0, 255, 255));
        int ih = r.H - 2, iw = (i == 0) ? ih * 32 / 39 : ih * 27 / 30;
        Rect ir(tr.X + 3, tr.Y + 1, iw, ih);
        if (!UIGraphics::Get().DrawButton(c, art[i], enabled ? (sel ? ButtonState::Highlight : ButtonState::Normal) : ButtonState::Disabled, ir))
            c.FillCircle(ir.X + iw / 2, ir.Y + ih / 2, ih / 3, sel ? RGBA(0, 255, 255) : theme::Text);
        const auto label = GameText::Get().LiveUTF8(134, tipIdx[i], fallback[i]);
        TextUTF8(c, FontId::Small, ir.Right() + 2, tr.Y + (tr.H - LineHeight(FontId::Small)) / 2,
                 FitUTF8(FontId::Small, label, tr.W - iw - 6), sel ? RGBA(0, 255, 255) : theme::Text);
        if (enabled) L->Hit(Rect(tr.X - 1, r.Y - 3, w, r.H + 6), ids[i]); // FIX(sims) FB1: 24 px tall touch area (the art stays 18)
    }
}

void UILiveMode::DrawMood(Canvas& c, const Rect& r, VMAvatar* sim) {
    static const VMMotive order[8] = { VMMotive::Hunger, VMMotive::Comfort, VMMotive::Hygiene, VMMotive::Bladder,
                                       VMMotive::Energy, VMMotive::Fun, VMMotive::Social, VMMotive::Room };
    for (int i = 0; i < 8; i++) Motives.MotiveValues[i] = (int16_t)std::max(-100, std::min(100, (int)sim->GetMotiveData(order[i])));
    Motives.Draw(c, r);
    const int columnWidth = r.W / 2, rowHeight = r.H / 4;
    for (int i = 0; i < 8; ++i)
        L->Hit(Rect(r.X + (i / 4) * columnWidth, r.Y + (i % 4) * rowHeight,
                    columnWidth, rowHeight), "compact_detail_need_" + std::to_string(i));
}

void UILiveMode::DrawJob(Canvas& c, const Rect& r, VMAvatar* sim) {
    auto& gt = GameText::Get();
    auto* content=FSO::Content::Content::Get();
    auto* jobs=content ? content->Jobs.get() : nullptr;
    auto* fame=CompactFameResource(content,*sim);
    const auto now=uint64_t(std::max(0.,L->Time));
    if (!fame && !sim->IsPet() && sim->GetPersonData(VMPersonDataVariable::PersonsAge)<18) {
        TextUTF8(c, FontId::Bold, r.X+4,r.Y+2,gt.LiveUTF8(139,0,"Report Card"),RGBA(195,205,205));
        const Rect grade(r.X+4,r.Y+2+LineHeight(FontId::Bold),r.W-8,24);
        const auto raw=sim->GetPersonData(VMPersonDataVariable::JobPromotionLevel);
        const bool alert=odh_host::live_career_alert(_CareerAlertSince,raw>=10,now);
        if (raw>=0 && jobs)
            if (const auto text=original::SelectedWorkLabel(jobs->JobStrings(4097),raw))
                TextCenteredUTF8(c,FontId::Bold,grade,*text,alert?RGBA(0,202,57):RGBA(195,205,205));
        L->Hit(grade,"compact_detail_career");
        return;
    }
    // left: career; right: the six skills (TS1 job panel)
    // FIX(sims) QA2: on the touch screen the skill names were cut to "Coo... Me... Cha... Cre...": narrower career column
    // and thinner skill pips there; the performance bar goes on the working-hours row (it was clipped at the bottom edge).
    int splitX = r.X + r.W * (r.H > 80 ? 45 : 37) / 100;
    int jobType = sim->GetPersonData(VMPersonDataVariable::JobType);
    int level = sim->GetPersonData(VMPersonDataVariable::JobPromotionLevel);
    int perf = sim->GetPersonData(VMPersonDataVariable::JobPerformance);
    FSO::Files::Formats::IFF::Chunks::CARR* job = (content && content->Jobs && jobType > 0) ? content->Jobs->GetJob((int16_t)jobType) : nullptr;
    const auto* careerLevel = job && level >= 0 && size_t(level) < job->JobLevels.size()
        ? &job->JobLevels[size_t(level)] : nullptr;
    int lh = LineHeight(FontId::Small);
    int y = r.Y + 2;
    const int titleWidth=splitX-r.X-6;
    const auto label=[&](FontId font,int row,const std::string& text,uint32_t color){
        const int py=y+row*lh;
        if (py+lh<=r.Bottom())
            TextUTF8(c,font,r.X+4,py,FitUTF8(font,text,titleWidth),color);
    };
    if (fame) {
        _CareerAlertSince.reset();
        const int stars=std::clamp<int>(sim->GetPersonData(VMPersonDataVariable(81)),0,10);
        auto* fameLabels=fame->Get<STR>(1);
        if (fameLabels) label(FontId::Bold,0,LabelUTF8(*fameLabels,1+stars),RGBA(255,230,120));
        const int width=std::min(60,titleWidth);
        const int height=std::max(1,width*16/80);
        Rect dst(r.X+4,y+lh+2,width,height);
        if (!UIGraphics::Get().DrawImage(c,"cpanel/Backgrounds/FameSubBarsOff.bmp",dst))
            c.FillRect(dst,RGBA(0,0,60));
        if (stars>0) {
            const Rect on(dst.X,dst.Y,width*stars/10,height);
            if (!UIGraphics::Get().DrawImage(c,"cpanel/FameSubBars.bmp",on,Rect(0,0,8*stars,16)))
                c.FillRect(on,RGBA(0,230,255));
        }
        L->Hit(Rect(r.X,y,splitX-r.X,lh+height+4),"compact_detail_fame");
    } else {
        L->Hit(Rect(r.X,y,splitX-r.X,r.H-2),"compact_detail_career");
        const bool alert=odh_host::live_career_alert(_CareerAlertSince,jobType>0 && perf<0,now);
        if (!careerLevel) {
            const auto title=jobType>0 ? (job ? original::UIString(job->Name) : std::string("Job #")+std::to_string(jobType))
                                      : gt.LiveUTF8(136,7,"Unemployed");
            label(FontId::Bold,0,title,RGBA(255,230,120));
        } else {
            const auto& jl=*careerLevel;
            const auto title=CompactCareerTitle(*jobs,*sim,int16_t(jobType),unsigned(level),true);
            label(FontId::Bold,0,title.value_or(original::LegacyToUTF8(jl.JobName,1)),RGBA(255,230,120));
            const auto salary=gt.LiveUTF8(137,14,"Salary")+" "+original::UIString(UIUCP::Money(jl.Salary));
            label(FontId::Small,1,salary,RGBA(120,255,120));
            if (const auto performance=original::SelectedWorkLabel(jobs->JobStrings(4096),odh_host::live_job_performance_grade(perf)))
                label(FontId::Small,2,*performance,alert?RGBA(0,202,57):RGBA(195,205,205));
        }
    }
    // skills: Cooking, Mechanical, Charisma, Body, Logic, Creativity (Live.iff STR# 136 1..6)
    static const VMPersonDataVariable skills[6] = { VMPersonDataVariable::CookingSkill, VMPersonDataVariable::MechanicalSkill,
        VMPersonDataVariable::CharismaSkill, VMPersonDataVariable::BodySkill, VMPersonDataVariable::LogicSkill, VMPersonDataVariable::CreativitySkill };
    static const char* names[6] = { "Cooking", "Mechanical", "Charisma", "Body", "Logic", "Creativity" };
    int sx = splitX + 2, sw = r.Right() - sx;
    bool big = r.H > 80;
    int cols = big ? 1 : 2, rows = big ? 6 : 3;
    int colW = sw / cols, rowH = std::max(8, r.H / rows);
    int pipW = big ? 8 : 2;
    int labelW = colW - (pipW + 1) * 10 - 4;
    // FIX(sims) QA3: in the two-column layout (touch screen) "Mechanical" was cut to "Mechan...": the columns are now
    // as wide as their longest label, the spare width split between them.
    int colX[2] = { sx, sx + colW }, colLabelW[2] = { labelW, labelW };
    if (cols == 2) {
        int pipsW = (pipW + 1) * 10, lw[2] = { 0, 0 };
        for (int i = 0; i < 6; i++) lw[i / rows] = std::max(lw[i / rows], TextWidthUTF8(FontId::Small, gt.LiveUTF8(136, i + 1, names[i])));
        int spare = sw - (lw[0] + lw[1] + 2 * (pipsW + 2));
        if (spare < 0 && pipW > 1) { pipW = 1; pipsW = (pipW + 1) * 10; spare = sw - (lw[0] + lw[1] + 2 * (pipsW + 2)); }
        if (spare >= 0) {
            colLabelW[0] = lw[0] + spare / 4; colLabelW[1] = lw[1] + spare / 4;
            colX[1] = sx + colLabelW[0] + pipsW + 2 + spare / 2;
        }
    }
    for (int i = 0; i < 6; i++) {
        int col = i / rows, row = i % rows;
        int xx = colX[col], yy = r.Y + row * rowH;
        TextUTF8(c, FontId::Small, xx, yy + (rowH - lh) / 2, FitUTF8(FontId::Small, gt.LiveUTF8(136, i + 1, names[i]), colLabelW[col]), theme::Text);
        const int barX = xx + colLabelW[col] + 2;
        const int barY = yy + (rowH - 6) / 2;
        DrawPips(c, barX, barY, sim->GetPersonData(skills[i]), pipW, 6, RGBA(80, 230, 255), RGBA(30, 40, 90));
        const int actual=sim->GetPersonData(skills[i]);
        if (careerLevel && careerLevel->MinRequired[i+1]>actual) {
            const int first=std::clamp(actual / 100,0,10);
            const int required=std::clamp<int32_t>(careerLevel->MinRequired[i+1] / 100,0,10);
            for (int pip=first;pip<required;++pip) {
                const Rect cell(barX+pip*(pipW+1),barY,pipW,6);
                c.StrokeRect(cell.X,cell.Y,cell.W,cell.H,RGBA(195,205,205));
            }
        }
        const int end = col + 1 < cols ? colX[col + 1] : r.Right();
        L->Hit(Rect(xx, yy, end - xx, std::min(rowH, r.Bottom() - yy)),
               "compact_detail_skill_" + std::to_string(i));
    }
}

void UILiveMode::DrawPersonality(Canvas& c, const Rect& r, VMAvatar* sim) {
    auto& gt = GameText::Get();
    // Neat, Outgoing, Active, Playful, Nice (Live.iff STR# 131 1, 8, 15, 22, 29; person data 7, 6, 3, 5, 2)
    static const char* names[5] = { "Neat", "Outgoing", "Active", "Playful", "Nice" };
    bool big = r.H > 80;
    int lh = LineHeight(FontId::Small);
    const int sign = sim->GetPersonData(VMPersonDataVariable(70)) - 1;
    using namespace FSO::Content::TS1::CAS;
    const auto zodiac = !sim->IsPet() && sign >= 0 && sign < ZodiacCount
        ? gt.UIUTF8(164, sign, ZodiacFallbackName(sign)) : std::string{};
    if (!big) {
        // two columns: 3 + 2 trait rows, then the sign in the free cell
        int colW = r.W / 2, rowH = r.H / 3;
        for (int i = 0; i < 5; i++) {
            int col = i / 3, row = i % 3;
            int x = r.X + 4 + col * colW, y = r.Y + row * rowH;
            TextUTF8(c, FontId::Small, x, y + (rowH - lh) / 2,
                FitUTF8(FontId::Small, gt.LiveUTF8(sim->IsPet() ? 170 : 131, 1 + i * 7, names[i]), 52), theme::Text);
            DrawPips(c, x + 54, y + (rowH - 7) / 2, sim->GetPersonData(PersonalityTraits[i]), 6, 7, RGBA(255, 210, 60), RGBA(40, 40, 90));
            L->Hit(Rect(x, y, colW - 4, rowH), "compact_detail_trait_" + std::to_string(i));
        }
        if (!zodiac.empty())
            TextUTF8(c, FontId::Small, r.X + colW + 4, r.Y + 2 * rowH + (rowH - lh) / 2,
                FitUTF8(FontId::Small, zodiac, colW - 8), theme::Text);
        return;
    }
    const int signHeight = zodiac.empty() ? 0 : lh + 4;
    if (signHeight)
        TextUTF8(c, FontId::Small, r.X + 4, r.Y + 2,
            FitUTF8(FontId::Small, zodiac, r.W - 8), theme::TextBright);
    int rowH = (r.H - signHeight) / 5;
    for (int i = 0; i < 5; i++) {
        int y = r.Y + signHeight + i * rowH;
        int v = sim->GetPersonData(PersonalityTraits[i]);
        TextUTF8(c, FontId::Bold, r.X + 4, y + 1,
            FitUTF8(FontId::Bold, gt.LiveUTF8(sim->IsPet() ? 170 : 131, 1 + i * 7, names[i]), 68), RGBA(255, 230, 120));
        DrawPips(c, r.X + 74, y + 3, v, 8, 9, RGBA(255, 210, 60), RGBA(40, 40, 90));
        // the description for the trait's level (low / medium / high: STR# 131 base + 4..6)
        const auto help=*odh_host::original_personality_help(i,v,sim->IsPet());
        const auto desc=gt.LiveUTF8(help.table,help.description,"");
        auto lines = WrapUTF8(FontId::Small, desc, r.W - 10);
        int yy = y + lh + 3;
        for (auto& l : lines) { if (yy + lh > y + rowH) break; TextUTF8(c, FontId::Small, r.X + 6, yy, l, theme::TextDim); yy += lh; }
        L->Hit(Rect(r.X, y, r.W, rowH), "compact_detail_trait_" + std::to_string(i));
    }
}

void UILiveMode::DrawInterests(Canvas& c, const Rect& r, VMAvatar* sim) {
    if (sim->IsPet() || sim->Dead) return;
    const auto& gt = GameText::Get();
    const auto age=sim->GetPersonData(VMPersonDataVariable(58));
    const bool adult=odh_host::live_adult_interests(age);
    const auto* topics=adult?odh_host::live_adult_topics:odh_host::live_child_topics;
    const int count=adult?int(std::size(odh_host::live_adult_topics)):int(std::size(odh_host::live_child_topics));
    const int line=LineHeight(FontId::Small);
    if (_CompactInterestTopic>=0 && _CompactInterestTopic<int(odh_host::live_interest_indices.size()) &&
        std::find(topics,topics+count,unsigned(_CompactInterestTopic))!=topics+count) {
        const auto title=gt.LiveUTF8(140,_CompactInterestTopic+1,"Interests");
        TextUTF8(c, FontId::Bold, r.X + 5, r.Y + 3, FitUTF8(FontId::Bold, title, r.W - 30), theme::TextBright);
        int y=r.Y+line+6;
        for (const auto& row:WrapUTF8(FontId::Small,gt.LiveUTF8(142,_CompactInterestTopic+1,""),r.W-10)) {
            if(y+line>r.Bottom())break;
            TextUTF8(c, FontId::Small, r.X + 5, y, row, theme::Text);
            y+=line;
        }
        const Rect close(r.Right()-22,r.Y+1,20,line+4);
        DrawTextCentered(c,FontId::Small,close,"X",theme::TextBright);
        L->Hit(close,"interest_close");
        return;
    }
    const int across=3,rowHeight=44,arrows=19;
    const int columns=std::max(1,(r.H-3)/rowHeight)*across;
    const int cellWidth=(r.W-2*arrows)/across;
    _InterestScroll=std::clamp(_InterestScroll,0,(count-1)/columns);
    const int first=_InterestScroll*columns;
    auto& graphics=UIGraphics::Get();
    for (int i=0;i<columns && first+i<count;i++) {
        const auto topic=topics[first+i];
        const int x=r.X+arrows+(i%across)*cellWidth,y=r.Y+(i/across)*rowHeight;
        graphics.DrawImage(c,odh_host::live_interest_icon_keys[topic],Rect(x+4,y+1,cellWidth-8,22));
        const int points=std::clamp<int>(sim->GetPersonData(VMPersonDataVariable(odh_host::live_interest_indices[topic])),0,10);
        const Rect bar(x+4,y+24,cellWidth-8,8);
        graphics.DrawImage(c,"cpanel/backgrounds/interestbarsbackground.bmp",bar);
        if(points)graphics.DrawImage(c,"cpanel/interestbars.bmp",Rect(bar.X,bar.Y,bar.W*points/10,bar.H),Rect(0,0,points*4,16));
        const auto label=gt.LiveUTF8(140,int(topic)+1,"");
        if (y + 43 <= r.Bottom()) TextCenteredUTF8(c, FontId::Small, Rect(x, y + 32, cellWidth, line),
            FitUTF8(FontId::Small, label, cellWidth - 2), theme::Text);
        L->Hit(Rect(x,y,cellWidth,std::min(rowHeight,r.Bottom()-y)),"interest_topic_"+std::to_string(topic));
    }
    const int y=r.Y+(r.H-24)/2;
    const Rect prev(r.X,y,arrows,24),next(r.Right()-arrows,y,arrows,24);
    if(_InterestScroll){graphics.DrawButton(c,"cpanel/buttons/scrollleft.bmp",ButtonState::Normal,prev);L->Hit(prev,"interest_prev");}
    if(first+columns<count){graphics.DrawButton(c,"cpanel/buttons/scrollright.bmp",ButtonState::Normal,next);L->Hit(next,"interest_next");}
}

void UILiveMode::DrawRelationships(Canvas& c, const Rect& area, VMAvatar* sim) {
    using Neighborhood=FSO::SimAntics::Engine::Utils::VMTS1Neighbourhood;
    using Filter=odh_host::LiveRelationshipFilter;
    auto* content = FSO::Content::Content::Get();
    const int16_t me=Neighborhood::NeighborIDOf(sim);
    const auto* mine=me>0?Neighborhood::GetNeighbor(me):nullptr;
    if(!mine||mine->Unknown1!=1||!sim->Object||mine->GUID!=sim->Object->GUID||!content)return;

    // The four source buttons use the same filters and neighbor order as PC.
    auto& art=UIGraphics::Get();
    static const char* filters[]={"cpanel/buttons/relfamilysort.bmp","cpanel/buttons/relfriendsort.bmp",
        "cpanel/buttons/relstarsort.bmp","cpanel/buttons/relallsort.bmp"};
    if(!_CompactRelationshipStars)
        _CompactRelationshipStars=FSO::Files::InstallFileExists(content->SimsCompleteDir+"/ExpansionPack6/ExpansionPack6.far");
    const bool starsAvailable=*_CompactRelationshipStars;
    if(_RelationshipFilter==Filter::stars&&!starsAvailable)_RelationshipFilter=Filter::all;
    for(int i=0;i<int(std::size(filters));i++){
        const auto filter=static_cast<Filter>(i);
        const Rect button(area.X+2,area.Y+1+12*i,18,12);
        const bool enabled=filter!=Filter::stars||starsAvailable;
        const auto state=enabled?(filter==_RelationshipFilter?ButtonState::Highlight:ButtonState::Normal):ButtonState::Disabled;
        art.DrawButton(c,filters[i],state,button);
        if(enabled)L->Hit(button,"rel_filter_"+std::to_string(i));
    }
    const Rect r(area.X+21,area.Y,area.W-21,area.H);
    const auto word=[](const auto& neighbor,size_t index){
        return index<neighbor.PersonData.size()?neighbor.PersonData[index]:int16_t(0);
    };
    const auto threshold=FSO::Content::TS1::FriendshipThreshold(*content);
    std::set<uint32_t> seen;
    std::vector<int16_t> rels;
    for(const auto key:mine->OrderedRelationshipKeys()){
        if(key<=0||key>32767||key==me)continue;
        const auto id=int16_t(key);
        const auto* neighbor=Neighborhood::GetNeighbor(id);
        if(!neighbor||neighbor->Unknown1!=1||neighbor->GUID==mine->GUID)continue;
        const auto& words=mine->Relationships.at(key);
        if(words.empty()||!seen.insert(neighbor->GUID).second)continue;
        if(_RelationshipFilter==Filter::family&&word(*mine,61)!=word(*neighbor,61))continue;
        if(_RelationshipFilter==Filter::friends){
            const auto reverse=neighbor->Relationships.find(me);
            if(words[0]<threshold||reverse==neighbor->Relationships.end()||
                reverse->second.empty()||reverse->second[0]<threshold)continue;
        }
        if(_RelationshipFilter==Filter::stars){
            auto* avatar=Neighborhood::FindAvatarForNeighbor(L->S->VM(),id);
            if(!(avatar&&avatar->Object->GUID==neighbor->GUID
                ?avatar->GetPersonData(VMPersonDataVariable(81)):word(*neighbor,81)))continue;
        }
        rels.push_back(id);
    }
    if(rels.empty()){
        TextCenteredUTF8(c, FontId::Small, r, GameText::Get().LiveUTF8(132, 0, "Relationships"), theme::TextDim);
        return;
    }
    int cellW = 52;
    int perPage = std::max(1, (r.W - 24) / cellW);
    if (r.H > 80) perPage *= std::max(1, r.H / 60);
    int cols = std::max(1, (r.W - 24) / cellW);
    _RelScroll = std::min(_RelScroll, std::max(0, ((int)rels.size() - 1) / perPage));
    int start = _RelScroll * perPage;
    int lh = LineHeight(FontId::Small);
    for (int k = 0; k < perPage && start + k < (int)rels.size(); k++) {
        int16_t other = rels[(size_t)(start + k)];
        const auto* nb = Neighborhood::GetNeighbor(other);
        if (!nb) continue;
        const auto& vals = mine->Relationships.at(other);
        int daily = std::clamp(int(vals[0]), -100, 100);
        int life = vals.size() > 2 ? std::clamp(int(vals[2]), -100, 100) : 0;
        int col = k % cols, row = k / cols;
        Rect cell(r.X + 12 + col * cellW, r.Y + row * 60, cellW - 4, std::min(r.H, 58));
        // face on the relationship colour (character BMP_ 2003 "rel. images": 5 colours, red .. green)
        const int band = int(odh_host::live_relationship_frame(life));
        int fs = std::min(cell.W - 14, cell.H - 20);
        Rect fr(cell.X + (cell.W - fs) / 2, cell.Y, fs, fs);
        bool drawn = false;
        if (nb != nullptr && content) {
            // decoded once per person and colour band
            static std::map<uint64_t, std::unique_ptr<Canvas>> relFaces;
            uint64_t key = ((uint64_t)nb->GUID << 3) | (uint64_t)band;
            auto it = relFaces.find(key);
            if (it == relFaces.end()) {
                std::unique_ptr<Canvas> frame;
                auto obj = content->WorldObjects->Get(nb->GUID, true);
                if (obj && obj->Resource) {
                    auto bmp = obj->Resource->Get<FSO::Files::Formats::IFF::Chunks::BMP>(2003);
                    Canvas all;
                    if (bmp && front::DecodeImage(bmp->GetData(),all,false) && all.Width >= 5 && all.Width%5==0 &&
                        all.Width<=640 && all.Height<=128) {
                        int fw = all.Width / 5;
                        frame.reset(new Canvas(fw, all.Height));
                        for (int yy = 0; yy < all.Height; yy++)
                            for (int xx = 0; xx < fw; xx++) frame->Px[(size_t)yy * fw + xx] = all.Px[(size_t)yy * all.Width + band * fw + xx] | 0xFF000000u;
                    }
                    if (!frame && obj->OBJ) {
                        const uint32_t backgrounds[] = {
                            RGBA(209,0,0), RGBA(136,46,47), RGBA(64,93,95), RGBA(32,147,76), RGBA(0,202,57)
                        };
                        if (auto* body = obj->Resource->Get<STR>(obj->OBJ->BodyStringID)) {
                            auto portrait = cas::CASSimPreview::SavedHUDPortrait(*body);
                            if (portrait.Width) {
                                frame = std::make_unique<Canvas>(40,40);
                                frame->Clear(backgrounds[band]);
                                frame->BlitScaled(portrait.Px.data(), portrait.Width, portrait.Height, Rect(1,0,38,40), true);
                            }
                        }
                    }
                }
                if (relFaces.size() >= 32) relFaces.clear();
                it = relFaces.emplace(key, std::move(frame)).first;
            }
            if (it->second) { c.BlitScaled(it->second->Px.data(), it->second->Width, it->second->Height, fr, false); drawn = true; }
        }
        if (!drawn) {
            static const uint32_t bandCol[5] = { RGBA(200, 30, 30), RGBA(130, 50, 40), RGBA(70, 100, 100), RGBA(40, 140, 60), RGBA(30, 210, 40) };
            c.FillRect(fr, bandCol[band]);
            auto* avatar=Neighborhood::FindAvatarForNeighbor(L->S->VM(),other);
            if (const auto* face=L->FaceFor(avatar,0))
                c.BlitScaled(face->Px.data(),face->Width,face->Height,fr,true);
            else art.DrawButton(c,"cpanel/buttons/unknownface.bmp",ButtonState::Normal,fr);
        }
        const auto reverse = nb->Relationships.find(me);
        const bool friends = daily >= threshold && reverse != nb->Relationships.end() &&
                             !reverse->second.empty() && reverse->second[0] >= threshold;
        const bool love = vals.size() > 1 && vals[1] != 0;
        const bool deepLove = vals.size() > 3 && vals[3] != 0;
        if (friends)
            art.DrawImage(c, "cpanel/buttons/smiley.bmp", Rect(cell.X, fr.Y, 12, 12));
        const Rect heart(cell.Right() - 12, fr.Y, 12, 12);
        if (!(deepLove && art.DrawImage(c, "cpanel/buttons/heartdeep.bmp", heart)) && love)
            art.DrawImage(c, "cpanel/buttons/heart.bmp", heart);
        // daily (top) and lifetime (bottom) bars
        auto bar = [&](int y, int v) {
            Rect b(cell.X, y, cell.W, 3);
            c.FillRect(b, RGBA(0, 0, 30));
            int vv = std::max(-100, std::min(100, v));
            int mid = b.X + b.W / 2;
            if (vv >= 0) c.FillRect(mid, b.Y, vv * b.W / 200, b.H, RGBA(40, 220, 60));
            else c.FillRect(mid + vv * b.W / 200, b.Y, -vv * b.W / 200, b.H, RGBA(230, 50, 40));
        };
        const auto score = [&](int y, int value) {
            bar(y + 7, value);
            TextCenteredUTF8(c, FontId::Small, Rect(cell.X, y, cell.W, 9), std::to_string(value), theme::Text);
        };
        score(fr.Bottom(), daily);
        score(fr.Bottom() + 10, life);
        if (r.H > 80) {
            const auto text = NeighborText(*content, nb->GUID);
            const auto name = original::PersonalLabelUTF8(text.Value(0), text.SourceLanguage, text.UTF8, text.Ambiguous);
            TextCenteredUTF8(c, FontId::Small, Rect(cell.X, fr.Bottom() + 19, cell.W, lh),
                FitUTF8(FontId::Small, name, cell.W), theme::Text);
        }
        L->Hit(cell, "compact_detail_relationship_" + std::to_string(other));
        L->OfferTutorialRelationshipTarget(fr);
    }
    // page arrows
    if (_RelScroll > 0) { c.FillTriangle(r.X + 2, r.Y + r.H / 2, r.X + 9, r.Y + r.H / 2 - 7, r.X + 9, r.Y + r.H / 2 + 7, RGBA(0, 255, 255)); L->Hit(Rect(r.X, r.Y, 11, r.H), "rel_prev"); }
    if (start + perPage < (int)rels.size()) { c.FillTriangle(r.Right() - 2, r.Y + r.H / 2, r.Right() - 9, r.Y + r.H / 2 - 7, r.Right() - 9, r.Y + r.H / 2 + 7, RGBA(0, 255, 255)); L->Hit(Rect(r.Right() - 11, r.Y, 11, r.H), "rel_next"); }
}

const Canvas* UILiveMode::CompactInventoryIcon(uint32_t guid) {
    const auto cached = _CompactInventoryIcons.find(guid);
    if (cached != _CompactInventoryIcons.end())
        return cached->second.Width ? &cached->second : nullptr;
    auto* content = FSO::Content::Content::Get();
    auto* object = content && content->WorldObjects ? content->WorldObjects->Get(guid, true) : nullptr;
    Canvas source, icon;
    const auto* bitmap = original::InventoryCatalogBitmap(object);
    const Canvas* plate = bitmap && UIGraphics::DecodeBMP(bitmap->GetData(), source) ? &source :
        UIGraphics::Get().Image(std::string(original::InventoryUnknownBitmap));
    if (plate && plate->Width >= 2 && plate->Height > 0) {
        const int w = plate->Width / 2, h = plate->Height;
        const auto scale = std::min(24.f / w, 24.f / h);
        UIGraphics::Resample(*plate, Rect(0,0,w,h), icon,
            std::max(1, int(w * scale)), std::max(1, int(h * scale)));
    }
    if (_CompactInventoryIcons.size() >= 64) _CompactInventoryIcons.clear();
    const auto& saved = _CompactInventoryIcons.emplace(guid, std::move(icon)).first->second;
    return saved.Width ? &saved : nullptr;
}

bool UILiveMode::ReconcileCompactInventory(VMAvatar* sim) {
    const auto neighbor=sim && !sim->Dead
        ? std::optional<int16_t>{sim->GetPersonData(VMPersonDataVariable::NeighborId)} : std::nullopt;
    const auto* content=FSO::Content::Content::Get();
    const auto* items=neighbor && content && content->Neighborhood
        ? content->Neighborhood->GetInventoryByNID(*neighbor) : nullptr;
    const auto size=items?items->size():0;
    const auto changed=[&] {
        if (neighbor!=_InventoryNeighbor || size!=_InventorySource.size()) return true;
        for (size_t i=0;i<size;++i) {
            const auto& item=(*items)[i];
            if (!(_InventorySource[i]==original::InventoryCellRecord{i,item.Type,item.GUID,item.Count})) return true;
        }
        return false;
    };
    if (!changed()) return false;
    _InventoryNeighbor=neighbor;
    _InventorySource.clear();
    for (size_t i=0;i<size;++i) {
        const auto& item=(*items)[i];
        _InventorySource.push_back({i,item.Type,item.GUID,item.Count});
    }
    _InvScroll=0;
    if (_CompactDetailKind==CompactDetailKind::Inventory) _CompactDetailTitle.clear();
    return true;
}

// The compact UI consumes the same original wire-type groups and catalog plates as the PC.
void UILiveMode::DrawInventory(Canvas& c, const Rect& r, VMAvatar* sim) {
    ReconcileCompactInventory(sim);
    static const char* sortArt[3] = { "cpanel/Buttons/InventoryGiftSort.bmp", "cpanel/Buttons/InventoryMagicSort.bmp", "cpanel/Buttons/InventoryOtherSort.bmp" };
    for (int i = 0; i < 3; i++) {
        Rect br(r.X + 2, r.Y + 2 + i * 16, 16, 15);
        if (r.H < 50) br = Rect(r.X + 2 + i * 17, r.Y + 2, 16, 15);
        if (!UIGraphics::Get().DrawButton(c, sortArt[i], _InvSort == i ? ButtonState::Pressed : ButtonState::Normal, br))
            c.FillRoundRect(br, 3, _InvSort == i ? RGBA(30, 120, 170) : theme::ButtonBg);
        L->Hit(br, "inv_sort" + std::to_string(i));
    }
    const auto indices=original::InventoryCellSources(static_cast<original::DesktopInventorySort>(_InvSort),_InventorySource);
    int x0 = (r.H < 50) ? r.X + 56 : r.X + 22;
    Rect grid(x0, r.Y + 2, r.Right() - x0 - 14, r.H - 4);
    if (indices.empty()) {
        const auto text=front::CompactSupplementalControls().emptyInventory[_InvSort];
        TextCenteredUTF8(c,FontId::Small,grid,FitUTF8(FontId::Small,text,grid.W),theme::TextDim);
        return;
    }
    int cell = 26, cols = std::max(1, grid.W / (cell + 2)), rows = std::max(1, grid.H / (cell + 2));
    int perPage = cols * rows, pages = ((int)indices.size() + perPage - 1) / perPage;
    if (_InvScroll >= pages) _InvScroll = pages - 1;
    for (int k = 0; k < perPage; k++) {
        size_t i = (size_t)(_InvScroll * perPage + k);
        if (i >= indices.size()) break;
        const auto source=indices[i];
        const auto pageEnd=indices.begin()+std::min<size_t>(indices.size(),size_t((_InvScroll+1)*perPage));
        if (std::find(indices.begin()+i+1,pageEnd,source)!=pageEnd) continue;
        const auto& item=_InventorySource[source];
        Rect cr(grid.X + (k % cols) * (cell + 2), grid.Y + (k / cols) * (cell + 2), cell, cell);
        c.FillRoundRect(cr, 3, RGBA(14, 22, 90));
        L->Hit(cr,"compact_detail_inventory_"+std::to_string(source));
        if (const auto* icon = CompactInventoryIcon(item.guid))
            c.Blit(icon->Px.data(), icon->Width, icon->Height, cr.X + (cell - icon->Width) / 2,
                   cr.Y + (cell - icon->Height) / 2, true);
        const auto rawCount=item.count;
        const auto signedCount=rawCount<=32767?rawCount:rawCount-65536;
        const auto count=std::to_string(signedCount);
        DrawText(c,FontId::Small,cr.Right()-TextWidth(FontId::Small,count)-1,
            cr.Bottom()-LineHeight(FontId::Small),count,RGBA(255,230,120));
    }
    if (pages > 1) {
        Rect pn(r.Right() - 12, r.Y + 2, 11, r.H / 2 - 2), pp(r.Right() - 12, r.Y + r.H / 2, 11, r.H / 2 - 2);
        c.FillTriangle(pn.X + 2, pn.Bottom() - 2, pn.Right() - 2, pn.Bottom() - 2, pn.X + pn.W / 2, pn.Y + 2, _InvScroll > 0 ? RGBA(0, 255, 255) : RGBA(50, 60, 100));
        c.FillTriangle(pp.X + 2, pp.Y + 2, pp.Right() - 2, pp.Y + 2, pp.X + pp.W / 2, pp.Bottom() - 2, _InvScroll + 1 < pages ? RGBA(0, 255, 255) : RGBA(50, 60, 100));
        if (_InvScroll > 0) L->Hit(pn, "inv_prev");
        if (_InvScroll + 1 < pages) L->Hit(pp, "inv_next");
    }
}

bool UILiveMode::IsCompactTutorialDetailEvent(int16_t event) {
    switch (static_cast<CompactDetailKind>(event)) {
    case CompactDetailKind::Need:
    case CompactDetailKind::Relationship:
    case CompactDetailKind::Career:
    case CompactDetailKind::Skill:
    case CompactDetailKind::Trait:
        return true;
    default:
        return false;
    }
}

bool UILiveMode::CompactTutorialDetailVisible(int16_t event) const {
    return _CompactDetailDrawn && !_CompactDetailTitle.empty() && _MotiveSim == L->S->Selected &&
        static_cast<int16_t>(_CompactDetailKind) == event;
}

bool UILiveMode::CareerSelection::operator==(const CareerSelection& other) const {
    return actor==other.actor && neighbor==other.neighbor && job==other.job &&
        level==other.level && gender==other.gender;
}

UILiveMode::CareerSelection UILiveMode::CareerSource(VMAvatar& sim) {
    const auto source=odh_host::live_career_source(sim.IsPet()?18:sim.GetPersonData(VMPersonDataVariable::PersonsAge),
        sim.GetPersonData(VMPersonDataVariable::JobType),sim.GetPersonData(VMPersonDataVariable::JobPromotionLevel));
    return {sim.ObjectID,Engine::Utils::VMTS1Neighbourhood::NeighborIDOf(&sim),source.job,source.level,
        (sim.GetPersonData(VMPersonDataVariable::Gender)&1)!=0};
}

bool UILiveMode::RefreshCompactFame(VMAvatar& sim, bool continuing) {
    using namespace FSO::Files::Formats::IFF::Chunks;
    const auto level=sim.GetPersonData(VMPersonDataVariable(81));
    if (level<0 || level>10) return false;
    auto* content=FSO::Content::Content::Get();
    auto* fame=CompactFameResource(content,sim);
    if (!fame) return false;
    const auto neighbor=sim.GetPersonData(VMPersonDataVariable::NeighborId);
    std::optional<int32_t> friendStars;
    if (content->Neighborhood)
        friendStars=content->Neighborhood->GetFriendFameInHalfStars(neighbor);
    const bool sameRank=continuing && _CompactFame && _CompactFame->rank==level;
    if (sameRank && _CompactFame->friends==friendStars) return true;
    auto* labels=fame->Get<STR>(1);
    auto title=original::FameLabel(labels,original::FameDetailTitle(size_t(level)));
    auto body=original::FameLabel(labels,original::FameDetailDescription(size_t(level)));
    if (!title || title->empty() || !body) return false;
    if (friendStars) {
        const auto half=*friendStars;
        const auto value=half>0 ? std::to_string(half/2)+(half%2?".5":".0") : std::to_string(half)+".0";
        auto friends=original::FameLabel(labels,37).value_or("");
        if (!friends.empty()) {
            const auto minimum=original::FameLabel(fame->Get<STR>(4),size_t(level)).value_or("");
            int target=0;
            const auto parsed=std::from_chars(minimum.data(),minimum.data()+minimum.size(),target);
            if (parsed.ec==std::errc() && parsed.ptr==minimum.data()+minimum.size() && half<2LL*target) {
                auto format=odh_host::format_panel_value(original::FameLabel(labels,12).value_or(""),"%s",value);
                friends+=" "+odh_host::format_panel_value(std::move(format),"%d",minimum);
            } else friends+=" "+value;
            *body+="\n\n"+friends;
        }
    }
    const auto& thresholds=content->GetFameTuning().SkillsNeeded;
    if (size_t(level)<thresholds.size()) {
        const auto& row=thresholds[size_t(level)];
        for (size_t skill=0;skill<std::min<size_t>(6,row.size());++skill) {
            const auto points=row[skill];
            if (points<=0 || points>10) continue;
            const auto name=GameText::Get().LiveUTF8(136,int(skill)+1,"");
            if (!name.empty()) *body+="\n"+name+": "+std::to_string(points);
        }
    }
    if (!sameRank) {
        for (size_t i=0;i<_CompactDetailArt.size();++i)
            _CompactDetailArt[i]=CompactFameActivity(original::fame_activity_previews[size_t(level)][i]);
        _CompactDetailScroll=0;
    }
    _CompactDetailTitle=std::move(*title);
    _CompactDetailBody=std::move(*body);
    _CompactDetailKind=CompactDetailKind::Fame;
    _CompactFame=FameSelection{sim.ObjectID,neighbor,level,friendStars};
    _CompactDetailDrawn=false;
    Expanded=true;
    return true;
}

void UILiveMode::ReconcileCompactWorkDetail(VMAvatar* sim) {
    if (_CompactDetailTitle.empty() || CurrentTab!=Tab::Job) return;
    const bool available=sim && !sim->Dead;
    if (_CompactDetailKind==CompactDetailKind::Career) {
        if (available && _CompactCareer && *_CompactCareer==CareerSource(*sim) &&
            !CompactFameResource(FSO::Content::Content::Get(),*sim))
            return;
        _CareerAlertSince.reset();
    } else if (_CompactDetailKind==CompactDetailKind::Fame) {
        if (available && _CompactFame && CompactFameEligible(*sim) &&
            _CompactFame->actor==sim->ObjectID &&
            _CompactFame->neighbor==sim->GetPersonData(VMPersonDataVariable::NeighborId)) {
            if (RefreshCompactFame(*sim,true))
                return;
        }
    } else return;
    _CompactDetailTitle.clear();
}

bool UILiveMode::OpenCompactDetail(const std::string& id) {
    const auto& gt=GameText::Get();
    auto* sim=L->S->SelectedSim();
    auto* content=FSO::Content::Content::Get();
    if(!sim||sim->Dead||!content)return false;
    if (id=="compact_detail_fame" && CurrentTab==Tab::Job) return RefreshCompactFame(*sim);
    std::string title, body;
    _CompactDetailArt = {};
    auto kind = CompactDetailKind::Other;
    const auto indexFor = [&](std::string_view prefix) -> std::optional<unsigned> {
        if (id.rfind(prefix, 0) != 0) return {};
        unsigned index = 0;
        const char* end = id.data() + id.size();
        const auto parsed = std::from_chars(id.data() + prefix.size(), end, index);
        return parsed.ec == std::errc{} && parsed.ptr == end ? std::optional<unsigned>(index) : std::nullopt;
    };
    using namespace FSO::Files::Formats::IFF::Chunks;
    if (const auto need = indexFor("compact_detail_need_"); CurrentTab == Tab::Mood && need) {
        const auto help = odh_host::original_needs_help(*need, sim->IsPet());
        if (!help) return false;
        title = gt.LiveUTF8(help->table, help->title, Motives.MotiveNames[*need].c_str());
        body = gt.LiveUTF8(help->table, help->description, "");
        for (size_t i=0;i<help->objects.size();++i)
            _CompactDetailArt[i]=CompactHelpObject(help->objects[i]);
        kind = CompactDetailKind::Need;
    } else if (const auto skill = indexFor("compact_detail_skill_"); CurrentTab == Tab::Job && skill && *skill < 6) {
        title = gt.LiveUTF8(137, int(*skill * 2), "");
        body = gt.LiveUTF8(137, int(*skill * 2 + 1), "");
        kind = CompactDetailKind::Skill;
    } else if (const auto trait = indexFor("compact_detail_trait_"); CurrentTab == Tab::Personality && trait) {
        if (*trait >= std::size(PersonalityTraits)) return false;
        const auto help = odh_host::original_personality_help(
            *trait, sim->GetPersonData(PersonalityTraits[*trait]), sim->IsPet());
        if (!help) return false;
        title = gt.LiveUTF8(help->table, help->title, "");
        body = gt.LiveUTF8(help->table, help->description, "");
        kind = CompactDetailKind::Trait;
    } else if (const auto neighbor = indexFor("compact_detail_relationship_");
               CurrentTab == Tab::Relationships && neighbor && *neighbor > 0 && *neighbor <= 32767) {
        using Neighborhood = Engine::Utils::VMTS1Neighbourhood;
        const int16_t ownID = Neighborhood::NeighborIDOf(sim);
        const auto* own = ownID > 0 ? Neighborhood::GetNeighbor(ownID) : nullptr;
        const auto* related = Neighborhood::GetNeighbor(int16_t(*neighbor));
        if (!own || !related || related->Unknown1 != 1 || related->GUID == own->GUID ||
            !sim->Object || own->GUID != sim->Object->GUID) return false;
        const auto relationship = own->Relationships.find(*neighbor);
        if (relationship == own->Relationships.end() || relationship->second.empty()) return false;
        const auto& words = relationship->second;
        const auto message = odh_host::original_relationship_help_title(
            words[0], words.size() > 1 && words[1] != 0, words.size() > 3 && words[3] != 0);
        const auto text = NeighborText(*content, related->GUID);
        const auto name = original::PersonalLabelUTF8(text.Value(0), text.SourceLanguage, text.UTF8, text.Ambiguous);
        title = gt.LiveUTF8(132, message, name.c_str());
        body = gt.LiveUTF8(132, message + 1, "");
        if (!name.empty()) body += "\n\n" + name;
        const int sign = related->PersonData.size() > 70 ? related->PersonData[70] : 0;
        if (sign >= 1 && sign <= 12) {
            const auto zodiac = gt.UIUTF8(164, sign - 1, "");
            if (!zodiac.empty()) body += " (" + zodiac + ")";
        }
        if (!text.Ambiguous && (text.SourceLanguage || text.UTF8)) {
            const auto biography = original::PersonalToUTF8(text.Value(1), text.SourceLanguage, text.UTF8);
            if (!biography.empty()) body += "\n" + biography;
        }
        kind = CompactDetailKind::Relationship;
    } else if(id=="compact_detail_career"&&CurrentTab==Tab::Job){
        if (CompactFameResource(content,*sim)) return false;
        _CompactCareer=CareerSource(*sim);
        kind = CompactDetailKind::Career;
        const auto age=sim->GetPersonData(VMPersonDataVariable::PersonsAge);
        unsigned iconRow=0;
        if (!sim->IsPet() && age<18) {
            title=gt.LiveUTF8(139,1,"School");
            body=gt.LiveUTF8(139,2,"");
            iconRow=11;
        } else {
            const auto job=sim->GetPersonData(VMPersonDataVariable::JobType);
            const auto level=sim->GetPersonData(VMPersonDataVariable::JobPromotionLevel);
            auto* jobs=content->Jobs.get();
            if (job>0 && jobs && level>=0 && level<10) {
                iconRow=unsigned(job);
                title=CompactCareerTitle(*jobs,*sim,job,unsigned(level),false).value_or("");
                if (auto* definition=jobs->GetJob(job); definition && size_t(level)<definition->JobLevels.size()) {
                    const auto& entry=definition->JobLevels[size_t(level)];
                    if (title.empty()) title=original::LegacyToUTF8(entry.JobName,1);
                    body=odh_host::live_career_hours(gt.LiveUTF8(137,23,
                        "Hours: $Start – $End\nCarpool arrives: $CarTime"),
                        entry.StartTime,entry.EndTime,original::TextLanguage()).value_or("");
                }
                if (const auto description=original::SelectedWorkLabel(jobs->JobStrings(job),size_t(4+2*level))) {
                    if (!body.empty()) body+='\n';
                    body+=*description;
                }
            }
            if (title.empty()) {title=gt.LiveUTF8(137,12,"Unemployed");body=gt.LiveUTF8(137,13,"");}
        }
        if (const auto* picture=UIGraphics::Get().CareerPopupIcon(iconRow)) {
            _CompactDetailArt[0]=*picture;
            for (auto& pixel:_CompactDetailArt[0].Px)
                if ((pixel&0xFFFFFF)==0xFF00FF) pixel=0;
        }
    }else{
        const auto index = indexFor("compact_detail_inventory_");
        if(CurrentTab!=Tab::Inventory||!index||!content->Neighborhood)return false;
        const auto* items=content->Neighborhood->GetInventoryByNID(sim->GetPersonData(VMPersonDataVariable::NeighborId));
        if(!items||*index>=items->size())return false;
        const auto& item=(*items)[*index];
        if(!original::DesktopInventoryIncludes(static_cast<original::DesktopInventorySort>(_InvSort),item.Type))return false;
        auto catalog = original::ReadInventoryCatalogText(content->WorldObjects->Get(item.GUID,true));
        title = catalog.name.empty() ? gt.LiveUTF8(141,0,"Inventory") : std::move(catalog.name);
        body = std::move(catalog.description);
        if (const auto* icon = CompactInventoryIcon(item.GUID)) _CompactDetailArt[0] = *icon;
        kind=CompactDetailKind::Inventory;
    }
    if(title.empty())return false;
    _CompactDetailTitle=std::move(title);
    _CompactDetailBody=std::move(body);
    _CompactDetailKind = kind;
    _CompactDetailDrawn = false;
    _CompactDetailScroll=0;
    Expanded=true;
    return true;
}

void UILiveMode::DrawCompactDetail(Canvas& c, const Rect& r) {
    const auto line=LineHeight(FontId::Small);
    int headingHeight=line;
    if (_CompactDetailKind==CompactDetailKind::Fame) {
        const int headingLine=LineHeight(FontId::Bold);
        const auto heading=WrapUTF8(FontId::Bold,_CompactDetailTitle,r.W-30);
        for (size_t row=0;row<heading.size();++row)
            TextUTF8(c,FontId::Bold,r.X+4,r.Y+3+int(row)*headingLine,heading[row],theme::TextBright);
        headingHeight=int(heading.size())*headingLine;
    } else TextUTF8(c,FontId::Bold,r.X+4,r.Y+3,FitUTF8(FontId::Bold,_CompactDetailTitle,r.W-30),theme::TextBright);
    const Rect close(r.Right()-24,r.Y+1,22,line+4);
    DrawTextCentered(c,FontId::Small,close,"X",theme::TextBright);
    L->Hit(close,"compact_detail_close");
    const auto images = std::count_if(_CompactDetailArt.begin(), _CompactDetailArt.end(),
                                      [](const Canvas& image){return image.Width > 0;});
    const int artWidth = images ? 66 : 0;
    const auto rows=WrapUTF8(FontId::Small,_CompactDetailBody,r.W-12-artWidth);
    const int count=std::max(1,(r.H-headingHeight-29)/line);
    const int last=std::max(0,int(rows.size())-count);
    _CompactDetailScroll=std::clamp(_CompactDetailScroll,0,last);
    for(int i=0;i<count&&_CompactDetailScroll+i<int(rows.size());++i)
        TextUTF8(c,FontId::Small,r.X+6,r.Y+headingHeight+7+i*line,rows[size_t(_CompactDetailScroll+i)],theme::Text);
    const int artHeight = std::max(1, (r.H - headingHeight - 26) / int(std::max<size_t>(1, images)));
    int artY = r.Y + headingHeight + 6;
    for (const auto& image : _CompactDetailArt) {
        if (!image.Width || !image.Height) continue;
        const auto scale = std::min(60.f / image.Width, float(artHeight) / image.Height);
        const int w = std::max(1, int(image.Width * scale));
        const int h = std::max(1, int(image.Height * scale));
        c.BlitScaled(image.Px.data(), image.Width, image.Height, Rect(r.Right() - artWidth, artY, w, h), true);
        artY += artHeight;
    }
    auto& art=UIGraphics::Get();
    if(_CompactDetailScroll){
        const Rect prev(r.X+6,r.Bottom()-20,16,18);
        art.DrawButton(c,"cpanel/buttons/scrollleft.bmp",ButtonState::Normal,prev);
        L->Hit(prev,"compact_detail_prev");
    }
    if(_CompactDetailScroll<last){
        const Rect next(r.Right()-22,r.Bottom()-20,16,18);
        art.DrawButton(c,"cpanel/buttons/scrollright.bmp",ButtonState::Normal,next);
        L->Hit(next,"compact_detail_next");
    }
}

void UILiveMode::DrawHouse(Canvas& c, const Rect& r) {
    if (_HouseSnapshotAt < 0 || L->Time - _HouseSnapshotAt >= 250) {
        _HouseSnapshot = original::LiveHouseSnapshot(*L->S);
        _HouseSnapshotAt = L->Time;
    }
    const auto& gt = GameText::Get();
    if (!_HouseSnapshot) {
        TextCenteredUTF8(c, FontId::Small, r, gt.LiveUTF8(133, 0, "House"), theme::TextDim);
        return;
    }
    const auto& house = *_HouseSnapshot;
    const auto units = odh_host::original_house_area_units(original::TextLanguage());
    const char* area = units == odh_host::HouseAreaUnits::square_feet ? "Sq. Ft.: %d" : "Sq. m: %d";
    const int height = LineHeight(FontId::Small) + 1;
    const int rows = (r.H - 4) / height;
    const int half = r.W / 2;
    const auto draw = [&](int column, int row, const std::string& label) {
        TextUTF8(c, FontId::Small, r.X + 4 + column * half, r.Y + 2 + row * height,
                 FitUTF8(FontId::Small, label, half - 8), theme::Text);
    };
    const auto number = [](const auto& value) { return value ? std::to_string(*value) : "-"; };
    const std::array<std::optional<uint32_t>, 3> counts{
        house.area_square_feet ? std::optional<uint32_t>{odh_host::house_display_area(*house.area_square_feet, units)}
                               : std::nullopt,
        house.bedrooms, house.bathrooms};
    const char* formats[]{area, "Bedrooms: %d", "Bathrooms: %d"};
    for (int i = 0; i < std::min(rows, 3); ++i)
        draw(0, i, odh_host::format_panel_value(gt.LiveUTF8(133, 6 + i, formats[i]), "%d", number(counts[size_t(i)])));
    if (rows > 3)
        draw(0, 3, odh_host::format_panel_value(gt.LiveUTF8(133, 9, "Lot: %s"), "%s",
            original::UIString(house.lot_name.value_or("-"))));
    const char* ratings[]{"Size", "Furnishings", "Yard", "Upkeep", "Layout"};
    for (int i = 0; i < std::min(rows, 5); ++i)
        draw(1, i, gt.LiveUTF8(133, 1 + i, ratings[i]) + ": " + number(house.ratings[size_t(i)]));
}

void UILiveMode::UpdateMotiveDisplay() {
    auto& s = *L->S;
    auto sim = s.SelectedSim();
    // motive history follows the selected Sim
    const int16_t actor=sim ? sim->ObjectID : 0;
    if (s.Selected!=_MotiveSim || actor!=_MotiveActor) {
        _MotiveActor=actor;
        Motives.Reset();
        _CareerAlertSince.reset();
        if (!L->Desktop) {
            const auto& labels=GameText::Get();
            for (unsigned i=0;i<8;++i) {
                const auto human=*odh_host::original_needs_help(i,false);
                const auto selected=*odh_host::original_needs_help(i,sim && sim->IsPet());
                const auto fallback=labels.LiveUTF8(human.table,human.title,MotiveNames[i]);
                Motives.MotiveNames[i]=labels.LiveUTF8(selected.table,selected.title,fallback.c_str());
            }
        }
        _MotiveSim = s.Selected;
        _CompactDetailTitle.clear();
        _CompactInterestTopic = -1;
        if (!sim || _CompactQueueOwner!=sim->ObjectID) _CompactQueueInspection.reset();
    }
    if (!L->Desktop) {
        if (CurrentTab==Tab::Interests && (!sim || sim->Dead || sim->IsPet())) {
            CurrentTab=Tab::Mood;
            _CompactInterestTopic=-1;
            _CompactDetailTitle.clear();
        }
        if (CurrentTab==Tab::Inventory) ReconcileCompactInventory(sim);
        ReconcileCompactWorkDetail(sim);
    }
    if (sim != nullptr) {
        static const VMMotive order[8] = { VMMotive::Hunger, VMMotive::Comfort, VMMotive::Hygiene, VMMotive::Bladder,
                                           VMMotive::Energy, VMMotive::Fun, VMMotive::Social, VMMotive::Room };
        for (int i = 0; i < 8; i++) Motives.MotiveValues[i] = (int16_t)std::max(-100, std::min(100, (int)sim->GetMotiveData(order[i])));
        Motives.Update(L->Time);
    }

}

void UILiveMode::Draw(Canvas& c, const Rect& a) {
    auto& s = *L->S;
    auto sim = s.SelectedSim();
    L->DrawPanelFrame(c, a);
    UpdateMotiveDisplay();
    _CompactDetailDrawn = false;
    _QueueUIDs.clear();
    _QueueOwner = 0;

    // row 0: portraits + speed
    DrawPortraits(c, Rect(a.X + 3, a.Y + 1, a.W - 112, 30));
    DrawSpeed(c, Rect(a.Right() - 108, a.Y + 1, 106, 30));

    if (!L->CompactLivePanelOpen()) {
        L->DrawTouchView(c, TouchArea(a));
        DrawQueue(c, Rect(a.X + 228, a.Y + 33, a.W - 229, 134), sim);
        return;
    }

    Rect info;
    if (!Expanded) {
        // the touch view + the queue column
        L->DrawTouchView(c, TouchArea(a));
        DrawQueue(c, Rect(a.X + 228, a.Y + 33, a.W - 229, 134), sim);
        DrawTabs(c, Rect(a.X + 2, a.Y + 169, a.W - 2, 18));
        info = Rect(a.X + 2, a.Y + 189, a.W - 4, a.H - 190);
    } else {
        L->ViewRect = Rect(); // no touch view while the sub-panel is enlarged
        DrawTabs(c, Rect(a.X + 2, a.Y + 33, a.W - 2, 18));
        info = Rect(a.X + 2, a.Y + 54, a.W - 4, a.H - 56);
    }
    c.FillRect(info, RGBA(4, 8, 50, 200));
    if (sim == nullptr) { TextCenteredUTF8(c, FontId::Small, info, GameText::Get().UIUTF8(133, 1, "Select a Sim"), theme::TextDim); return; }
    if (!_CompactDetailTitle.empty()) {
        DrawCompactDetail(c,info);
        _CompactDetailDrawn = true;
        return;
    }
    switch (CurrentTab) {
        case Tab::Mood: DrawMood(c, Rect(info.X, info.Y + 1, info.W, info.H - 2), sim); break;
        case Tab::Job: DrawJob(c, info, sim); break;
        case Tab::Personality: DrawPersonality(c, info, sim); break;
        case Tab::Relationships: DrawRelationships(c, info, sim); break;
        case Tab::House: DrawHouse(c, info); break;
        case Tab::Inventory: DrawInventory(c, info, sim); break;
        case Tab::Interests: DrawInterests(c, info, sim); break;
    }
}

}
