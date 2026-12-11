/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — see UIBuildMode.h (FreeSims UI/Panels/UIBuildMode.cs)
#include "app/build/UIBuildMode.h"
#include "core/io.h"
#include "app/ui/OriginalTextEncoding.h"
#include "app/front/CompactText.h"
#include "app/front/CompactControlText.h"
#ifndef __3DS__
#include "app/ui/OriginalPCUI.h"
#endif
#include "app/build/UIWallPlacer.h"
#include "app/build/UIWallPainter.h"
#include "app/build/UIFloorPainter.h"
#include "app/build/UITerrainTools.h"
#include "app/front/FrontStrings.h"
#include "app/WorldPicking.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/STR.h"
#include "files/formats/iff/chunks/DGRP.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "files/formats/iff/chunks/SPR2.h"
#include "app/buy/UIBuyMode.h"
#include "app/buy/UIObjectHolder.h"
#include "app/UISounds.h"
#include "app/LotScreen.h"
#include "app/Font.h"
#include "app/Theme.h"
#include "app/ui/UIGraphics.h"
#include "app/ui/GameText.h"
#include "app/ui/UIUCP.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "simantics/utils/VMOriginalRoomCut.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "world/World.h"
#include "world/model/Blueprint.h"
#include <cmath>
#include <algorithm>
#include <cstdio>

namespace simapp {

using FSO::SimAntics::Model::VMPlacementError;
using FSO::LotView::Model::LotTilePos;
using FSO::LotView::Model::Direction;

static std::string DesktopBuildLabel(const std::string& raw){
#ifndef __3DS__
    return original::LegacyToUTF8(raw);
#else
    return raw;
#endif
}

// tool button art and the UIText.iff STR# 139 "BldTips" index of each tool (indexed by Tool)
static const char* ToolArt[12] = { "cpanel/Buttons/toolBtnWall.bmp", "cpanel/Buttons/toolBtnWallpaper.bmp", "cpanel/Buttons/toolBtnFloor.bmp",
    "cpanel/Buttons/toolBtnDoor.bmp", "cpanel/Buttons/toolBtnWindow.bmp", "cpanel/Buttons/toolBtnStairs.bmp",
    "cpanel/Buttons/toolBtnFireplace.bmp", "cpanel/Buttons/toolBtnTree.bmp", "cpanel/Buttons/toolBtnHand.bmp",
    "cpanel/Buttons/toolBtnTerrain.bmp", "cpanel/Buttons/toolBtnWater.bmp", "cpanel/Buttons/toolBtnRoof.bmp" };
static const int ToolTip[12] = { 2, 3, 7, 8, 9, 4, 5, 6, 11, 0, 1, 10 };
static const char* ToolNames[12] = { "Wall & Fence Tool", "Wallpaper Tool", "Floor Tool", "Door Tool", "Window Tool", "Stair Tool",
                                    "Fireplace Tool", "Plant Tool", "Hand Tool", "Terrain Tool", "Water Tool", "Roof Tool" };
// TS1(sims): the order of the build panel (UIText STR# 139: terrain, water, wall, wallpaper, stair, fireplace,
// plant, floor, door, window, roof, hand), two rows of six on the touch screen
static const UIBuildMode::Tool ToolOrder[12] = { UIBuildMode::Tool::Terrain, UIBuildMode::Tool::Pool, UIBuildMode::Tool::Wall,
    UIBuildMode::Tool::Wallpaper, UIBuildMode::Tool::Stairs, UIBuildMode::Tool::Fireplace, UIBuildMode::Tool::Plant,
    UIBuildMode::Tool::Floor, UIBuildMode::Tool::Door, UIBuildMode::Tool::Window, UIBuildMode::Tool::Roof, UIBuildMode::Tool::Hand };

// TS1(sims): GameData/Build.iff strings (STR# 128 "Terrain": price, name, description per tool; 133 "Pool")
static std::string BuildStr(int id, int index, const char* fallback) {
    static std::unique_ptr<FSO::Files::Formats::IFF::IffFile> iff;
    static bool tried = false;
    if (!tried) {
        tried = true;
        auto content = FSO::Content::Content::Get();
        if (content) {
            std::string path = content->SimsCompleteDir + "/GameData/Build.iff";
            if (FILE* f = fopen(path.c_str(), "rb")) {
                fclose(f);
                try { iff.reset(new FSO::Files::Formats::IFF::IffFile(path)); } catch (...) { iff.reset(); }
            }
        }
    }
    if (iff) {
        auto str = iff->Get<FSO::Files::Formats::IFF::Chunks::STR>((uint16_t)id);
        if (str != nullptr && index < str->Length()) { auto r = str->GetString(index); if (!r.empty()) return r; }
    }
    return fallback;
}

UIBuildMode::UIBuildMode(LotScreen* owner)
    : UIModePanel(owner), CurrentTool(Tool::Hand) {}
UIBuildMode::~UIBuildMode() { Control.reset(); }

void UIBuildMode::Activate() {
    L->S->EnableBuildHistory(true, !L->Desktop);
    L->S->World()->State.ShowWallOpenings(CurrentTool == Tool::Door || CurrentTool == Tool::Window);
    auto content = FSO::Content::Content::Get();
    if (!UICatalog::Get().Ready() && content) UICatalog::Get().Init(content->CacheDir.empty() ? content->SimsCompleteDir : content->CacheDir);
    Refresh();
    // Re-entering Build restores the chosen catalog item as a fresh tool.
    RestoreDesktopSelection();
}

void UIBuildMode::Deactivate() {
    L->S->EnableBuildHistory(false);
    _ArmCatalogSelection = false;
    ReleaseControl();
    if (L->Holder->Holding) L->Holder->ClearSelected();
    Selection = -1;
}

void UIBuildMode::ReleaseControl() {
    _WasHeld=false;
    _DesktopPreviewActive=false;
    L->Buy->DesktopQueryVisible=false;
    if (Control) { Control->Release(); Control.reset(); }
    ControlState.Tooltip.clear();
    ControlState.TooltipError = false;
    _ActiveElement = nullptr;
    Erase = Shift = false;
    _PortableErase = _PortableShift = false;
    _CompactHelpPage = _CompactHelpLastPage = _CompactHelpWidth = 0;
    _CompactHelpLines.clear();
    // the architecture preview has to be dropped (paused game: tick the architecture once)
    L->S->Context()->Architecture()->Tick();
}

void UIBuildMode::SetTool(Tool t) {
    ReleaseControl();
    if (L->Holder->Holding) L->Holder->ClearSelected();
    CurrentTool = t;
    L->S->World()->State.ShowWallOpenings(t == Tool::Door || t == Tool::Window);
    Refresh();
    RestoreDesktopSelection();
}

bool UIBuildMode::DesktopTerrainTool() const {
    return CurrentTool == Tool::Terrain;
}

UIBuildMode::DesktopSelection UIBuildMode::CaptureDesktopSelection() const {
    return {CurrentTool, _DesktopCatalogSelections, _DesktopTerrainSelection, _RoofPage};
}

void UIBuildMode::LoadDesktopSelection(const DesktopSelection& selection) {
    CurrentTool = selection.Category;
    _DesktopCatalogSelections = selection.Items;
    _DesktopTerrainSelection = selection.TerrainAction;
    _RoofPage = selection.RoofPage;
}

bool UIBuildMode::DesktopCatalogTool() const {
    return (CurrentTool == Tool::Door || CurrentTool == Tool::Window || CurrentTool == Tool::Stairs ||
         CurrentTool == Tool::Fireplace || CurrentTool == Tool::Plant || CurrentTool == Tool::Wall ||
         CurrentTool == Tool::Wallpaper || CurrentTool == Tool::Floor || CurrentTool == Tool::Pool);
}

void UIBuildMode::RestoreDesktopSelection() {
    _ArmCatalogSelection = false;
    _RevealCatalogSelection = false;
    if (DesktopTerrainTool() && !SubTools.empty()) {
        const auto found = std::find_if(SubTools.begin(), SubTools.end(), [&](const auto& tool) {
            return tool.Id == _DesktopTerrainSelection;
        });
        SelectSub(found == SubTools.end() ? 0 : int(found - SubTools.begin()));
        return;
    }
    if (!DesktopCatalogTool() || Current.empty()) return;
    auto& remembered = _DesktopCatalogSelections[size_t(CurrentTool)];
    const auto found = std::find_if(Current.begin(), Current.end(), [remembered](const auto* entry) {
        return entry->Key() == remembered;
    });
    Selection = found == Current.end() ? 0 : int(found - Current.begin());
    remembered = Current[size_t(Selection)]->Key();
    _ArmCatalogSelection = true;
    _RevealCatalogSelection = true;
}

void UIBuildMode::Refresh() {
    auto& cat = UICatalog::Get();
    auto content = FSO::Content::Content::Get();
    const auto zoning = content && content->Neighborhood ? content->Neighborhood->GetZoning((int16_t)L->S->HouseNumber) : 0;
    const auto vm = L->S->VM();
    cat.Type = CatalogTypeForLot(L->S->HouseNumber, zoning, vm ? vm->GetGlobalValue(32) : 0);
    Current.clear();
    switch (CurrentTool) {
        case Tool::Wall: Current = cat.WallsAndFences(true); break;
        case Tool::Wallpaper: Current = cat.Wallpapers(true); break;
        case Tool::Floor: Current = cat.Floors(true); break;
        case Tool::Door: Current = cat.ByBuildType(1, true); break;
        case Tool::Window: Current = cat.ByBuildType(2, true); break;
        case Tool::Stairs: Current = cat.ByBuildType(3, true); break;
        case Tool::Fireplace: Current = cat.ByBuildType(5, true); break;
        case Tool::Plant: Current = cat.ByBuildType(4, true); break;
        case Tool::Pool: Current = cat.PoolAndWater(); break;
        default: break;
    }
    // TS1(sims): sub-tools of the terrain / water / roof tools
    SubTools.clear();
    SubSelection = -1;
    auto sub = [&](const char* art, const char* popup, const char* cur, int strId, int entry, const char* name, int id) {
        SubTool t; t.Art = art; t.Popup = popup; t.Cursor = cur; t.Id = id;
        t.Price = atoi(BuildStr(strId, entry * 3, "0").c_str());
        t.Name = BuildStr(strId, entry * 3 + 1, name);
        t.Desc = BuildStr(strId, entry * 3 + 2, "");
        SubTools.push_back(t);
    };
    if (CurrentTool == Tool::Terrain) {
        sub("cpanel/Build/TerrainUpIcon.BMP", "cpanel/Build/PopupTerrainUp.BMP", "Shared/cursors/SimsRaise.cur", 128, 0, "Raise Terrain", 0);
        sub("cpanel/Build/TerrainDownIcon.BMP", "cpanel/Build/PopupTerrainDown.bmp", "Shared/cursors/SimsLower.cur", 128, 1, "Lower Terrain", 1);
        sub("cpanel/Build/TerrainLevelIcon.BMP", "cpanel/Build/PopupTerrainLevel.bmp", "Shared/cursors/SimsLevel.cur", 128, 2, "Level Terrain", 2);
        if (UIGraphics::Get().Image("cpanel/HDBuild/TerrainGrassIcon.BMP"))   // Hot Date grass tool
            sub("cpanel/HDBuild/TerrainGrassIcon.BMP", "cpanel/HDBuild/popupGrass.bmp", "Shared/cursors/SimsPlace.cur", 128, 3, "Grass", 3);
        {
            // The PC Terrain category retains the global price/name order.
            // Compare the authored string bytes before converting for display.
            std::stable_sort(SubTools.begin(), SubTools.end(), [](const auto& a, const auto& b) {
                if (a.Price != b.Price) return a.Price < b.Price;
                return a.Name < b.Name;
            });
        }
    } else if (CurrentTool == Tool::Hand && L->Desktop) {
        sub("cpanel/Build/HandIcon.bmp", "cpanel/Build/PopupHand.bmp",
            "Shared/cursors/hand.cur", 132, 0, "Hand Tool", 0);
        SubSelection = 0;
    } else if (CurrentTool == Tool::Roof) {
        static const char* pitchArt[4] = { "cpanel/Build/roofshallow.bmp", "cpanel/Build/roofmedium.bmp", "cpanel/Build/roofsteep.bmp", "cpanel/Build/roofflat.bmp" };
        static const int pitchText[4] = { 1, 3, 5, 12 }; // UIText.iff STR# 147, roofpanelstrs
        static const char* pitchFallback[4] = { "Shallow Roof", "Medium Roof", "Steep Roof", "Flat Roof" };
        for (int i = 0; i < 4; i++) {
            SubTool t;
            t.Art = pitchArt[i];
            t.Popup = "cpanel/Build/popuproofpitch.bmp";
            t.Name = GameText::Get().UI(147, pitchText[i], pitchFallback[i]);
            t.Id = i;
            SubTools.push_back(t);
        }
        // Opening the catalogue preserves the current view. Applying a roof
        // choice below selects Roof view, as in the DVD.
    }
    Page = 0;
    Selection = -1;
    cat.TrimDetails();
}

bool UIBuildMode::ViewDragScrolls() const {
    if (Control || L->Holder->Holding) return false;
    return true; // hand tool / idle: drag scrolls, tap picks up
}

std::string UIBuildMode::CursorArt() const {
    if (Control && _ActiveElement && _ActiveElement->Special == UICatalogElement::SpecialType::PoolTool && !Erase)
        return "Shared/cursors/water.cur";
    if (Control && SubSelection >= 0 && SubSelection < (int)SubTools.size() && !SubTools[(size_t)SubSelection].Cursor.empty() && !Erase)
        return SubTools[(size_t)SubSelection].Cursor;
    if (Control) return Erase ? "Shared/cursors/SimsDelete.cur" : "Shared/cursors/SimsPlace.cur";
    if (L->Holder->Holding) return L->P.Held && L->Holder->Holding->Clicked?
        "Shared/cursors/SimsRotate.cur":"Shared/cursors/SimsPlace.cur";
    return "Shared/cursors/hand.cur";
}

bool UIBuildMode::Select(int index, bool automatic) {
    _ArmCatalogSelection = false;
    if (index < 0 || index >= (int)Current.size()) return false;
    const auto* e = Current[(size_t)index];
    const auto prepareQueryArt = [&]() {
#ifndef __3DS__
        if (L->Desktop && L->Buy->DesktopQueryVisible) {
            const auto diagnostic = OriginalPCUI::Get().PrepareCatalogThumbnail(e->GUID);
            if (L->Log && !diagnostic.empty()) *L->Log += "catalog thumbnail: " + diagnostic + "\n";
        }
#endif
    };
    const bool unaffordable = !L->S->CanAfford(int(e->Price));
    // A brush's price is only known after the gesture: removing material
    // can be free or return money. Placed objects still need funds up front.
    const bool quoteOnly = unaffordable && e->Special == UICatalogElement::SpecialType::None;
    ReleaseControl();
    if (L->Holder->Holding) L->Holder->ClearSelected();
    Selection = index;
    _ActiveElement = e;
    L->Buy->DesktopQueryVisible = !automatic;
    switch (e->Special) {
        case UICatalogElement::SpecialType::WallStyle:
            Control.reset(new UIWallPlacer(L->S, { (int)e->Pattern, (int)e->ResID }));
            break;
        case UICatalogElement::SpecialType::Wallpaper:
            Control.reset(new UIWallPainter(L->S, { (int)e->ResID }));
            break;
        case UICatalogElement::SpecialType::Floor:
        case UICatalogElement::SpecialType::PoolTool:
            Control.reset(new UIFloorPainter(L->S, { (int)e->ResID }));
            break;
        default: {
            if (!quoteOnly) {
                auto* vm = L->S->VM();
                const auto facing = vm->TS1 && CurrentTool == Tool::Fireplace ? Direction::WEST : Direction::NORTH;
                auto group = vm->Context->CreateObjectInstance(e->GUID, LotTilePos::OUT_OF_WORLD, facing, true, true);
                if (group == nullptr || group->Objects.empty()) { Selection = -1; return false; }
                L->Holder->SetSelected(group, (int)e->Price, e->GUID);
                L->Holder->Update(L->CursorX, L->CursorY, false);
            }
            prepareQueryArt();
            break;
        }
    }
    _ActiveElement = e;
    if (DesktopCatalogTool()) _DesktopCatalogSelections[size_t(CurrentTool)] = e->Key();
    if (L->Log) *L->Log += "build: selected " + UICatalog::Get().GetDetails(*e).Name + "\n";
    return !quoteOnly;
}

bool UIBuildMode::SelectSub(int index) {
    _ArmCatalogSelection = false;
    if (index < 0 || index >= (int)SubTools.size()) return false;
    if (CurrentTool == Tool::Roof) {
        static const float pitches[4] = { 0.4f, 0.6f, 1.0f, 0.0f };
        SetRoof(pitches[index], -1);
        return true;
    }
    ReleaseControl();
    if (L->Holder->Holding) L->Holder->ClearSelected();
    SubSelection = index;
    auto& t = SubTools[(size_t)index];
    if (CurrentTool == Tool::Terrain) {
        if (DesktopTerrainTool()) _DesktopTerrainSelection = t.Id;
        const double* desktopClock = &L->Time;
        Control = std::make_unique<UITerrainTool>(L->S, UITerrainTool::Mode(t.Id), desktopClock);
    }
    else if (CurrentTool == Tool::Pool) Control.reset(new UIFloorPainter(L->S, { t.Id }));
    if (L->Log) *L->Log += "build: selected " + t.Name + "\n";
    return true;
}

void UIBuildMode::SetRoof(float pitch, int style) {
    // FreeSO UIRoofer: VMNetSetRoofCmd { Pitch, Style } -> VMArchitecture.SetRoof (TS1: roofs cost nothing)
    auto arch = L->S->Context()->Architecture();
    if (pitch < 0) pitch = arch->RoofPitch;
    uint32_t st = style < 0 ? arch->RoofStyle : (uint32_t)style;
    if (!L->S->SetBuildRoof(pitch, st)) return;
    L->S->ShowRoof();
    if (L->Log) { char b[96]; snprintf(b, sizeof b, "build: roof pitch %.2f style %u\n", pitch, st); *L->Log += b; }
}

bool UIBuildMode::Tap(const std::string& id) {
    if (id == "terrain_help_prev") return PageCompactHelp(-1);
    if (id == "terrain_help_next") return PageCompactHelp(1);
    if (id == "build_undo" || id == "build_redo") {
        const auto& held = L->Holder->Holding;
        if (_WasHeld || (held && held->IsBought())) return false;
        if (!L->S->ChangeBuildHistory(id == "build_redo")) return false;
        if (auto* painter = dynamic_cast<UIWallPainter*>(Control.get())) painter->ClearPreview();
        else if (Control) Control->Release();
        ControlState.Tooltip.clear();
        ControlState.TooltipError = false;
        L->S->Context()->Architecture()->Tick();
        L->S->UpdateCutaway();
        return true;
    }
    if (id.rfind("sub", 0) == 0) { SelectSub(atoi(id.c_str() + 3)); return true; }
    if (id.rfind("roofstyle", 0) == 0) { SetRoof(-1.0f, atoi(id.c_str() + 9)); return true; }
    if (id == "roofprev") { if (_RoofPage > 0) _RoofPage--; return true; }
    if (id == "roofnext") { _RoofPage++; return true; }
    if (id.rfind("tool", 0) == 0) {
        Tool t = (Tool)atoi(id.c_str() + 4);
        if (t == CurrentTool && (DesktopTerrainTool() || DesktopCatalogTool())) {
            if (!L->Holder->Holding && !Control && !_ArmCatalogSelection) RestoreDesktopSelection();
        } else {
            const bool staysOpen = t == Tool::Hand || t == Tool::Roof;
            SetTool(t == CurrentTool && !staysOpen ? Tool::None : t);
        }
        return true;
    }
    if (id == "prev" || id == "next") {
        const int page = Page + (id == "prev" ? -1 : 1);
        if (page >= 0 && page < _Pages) {
            Page = page;
            L->Buy->DesktopQueryVisible = false;
        }
        UICatalog::Get().TrimDetails();
        return true;
    }
    if (id.rfind("bitem", 0) == 0) { Select(atoi(id.c_str() + 5)); return true; }
    if (L->Desktop && L->PortableControls && Control) {
        if (id == "build_modifier_erase") { _PortableErase = !_PortableErase; return true; }
        if (id == "build_modifier_area") { _PortableShift = !_PortableShift; return true; }
    }
    if (id == "draw_erase") { Erase = !Erase; return true; }
    if (id == "draw_shift") { Shift = !Shift; return true; }
    if (id == "draw_done") { ReleaseControl(); Selection = -1; SubSelection = -1; return true; }
    if (id.rfind("hold_", 0) == 0) {
        bool r = L->Buy->Tap(id);
        if (!L->Holder->Holding) Selection = -1;
        return r;
    }
    if (id == "catalog") { CurrentTool = Tool::None; return true; }
    return false;
}

bool UIBuildMode::Buttons(const AppInput& in) {
    auto& H = *L->Holder;
    if (L->Desktop) {
        Erase=in.DesktopCtrl || _PortableErase;
        Shift=in.DesktopShift || _PortableShift;
        if (auto terrain = dynamic_cast<UITerrainTool*>(Control.get())) terrain->ObserveDesktopCtrl(Erase);
        if(H.Holding) { const bool result=L->Buy->Buttons(in); if(!H.Holding)Selection=-1; return result; }
        if(in.MouseRightDown || (in.Down & BTN_B)) {
            if (DesktopTerrainTool() && Control && in.TextCancel && !in.MouseRightDown && !_WasHeld)
                return true; // Escape leaves an idle terrain tool selected on PC.
            if (_ArmCatalogSelection) {
                _ArmCatalogSelection = false;
                Selection = SubSelection = -1;
                return true;
            }
            if(Control) { ReleaseControl(); Selection=-1;SubSelection=-1;return true; }
            if(CurrentTool!=Tool::None) { SetTool(Tool::None); return true; }
        }
        return false;
    }
    if (H.Holding) {
        if (in.Down & BTN_Y) H.Rotate(+1);
        if (in.Down & BTN_X) { H.SellBack(); Selection = -1; }
        if (in.Down & BTN_B) { H.ClearSelected(); Selection = -1; return true; }
        return false;
    }
    if (Control) {
        const int pageStep = int(bool(in.Down & BTN_RIGHT)) - int(bool(in.Down & BTN_LEFT));
        if (pageStep && PageCompactHelp(pageStep)) return true;
        if (in.Down & BTN_Y) Erase = !Erase;
        if (in.Down & BTN_X) {
            const auto* terrain = dynamic_cast<const UITerrainTool*>(Control.get());
            if (!terrain || !terrain->DesktopLevel()) Shift = !Shift;
        }
        if (in.Down & BTN_B) { ReleaseControl(); Selection = -1; SubSelection = -1; return true; }
        return false;
    }
    if (in.Down & BTN_B) { if (CurrentTool != Tool::None) { SetTool(Tool::None); return true; } }
    if ((in.Down & BTN_RIGHT) && Page + 1 < _Pages) Page++;
    if ((in.Down & BTN_LEFT) && Page > 0) Page--;
    return false;
}

bool UIBuildMode::PageCompactHelp(int step) {
    if (L->Desktop || !Control || !_CompactHelpLastPage) return false;
    _CompactHelpPage = std::clamp(_CompactHelpPage + step, 0, _CompactHelpLastPage);
    return true;
}

bool UIBuildMode::CapturesDesktopLevelPointer() const {
    const auto* terrain = dynamic_cast<const UITerrainTool*>(Control.get());
    return terrain && terrain->CapturesDesktopLevelPointer();
}

void UIBuildMode::PointerUpdate() {
    auto& P = L->P;
    auto& H = *L->Holder;
    auto arch = L->S->Context()->Architecture();
    if (_ArmCatalogSelection && P.Active) {
        Select(Selection, true);
    }
    if (H.Holding) {
        // objects (doors, windows, stairs, ...) are held exactly like buy mode objects
        L->Buy->PointerUpdate();
        if (!H.Holding) Selection = -1;
        return;
    }
    if (Control) {
        auto* terrain = dynamic_cast<UITerrainTool*>(Control.get());
        const bool desktopLevel = terrain && terrain->DesktopLevel();
        if (!P.Active && (L->Desktop || _WasHeld)) {
            const bool levelCapture = desktopLevel && terrain->CapturesDesktopLevelPointer();
            // Level keeps the last preview while the pointer crosses the HUD.
            if (levelCapture && P.Held && !P.Up) return;
            if (!levelCapture || !P.Up) {
                if (_DesktopPreviewActive || _WasHeld || (desktopLevel && terrain->MarkerX0 >= 0)) {
                    Control->CancelPointer();
                    arch->Tick();
                    _WasHeld = false;
                    _DesktopPreviewActive = false;
                    ControlState.Tooltip.clear();
                    ControlState.TooltipError = false;
                    if (desktopLevel) terrain->RefreshDesktopLevelFeedback(ControlState);
                }
                return;
            }
        }
        if (L->Desktop && _WasHeld && !P.Down && !P.Held && !P.Up) {
            Control->CancelPointer();
            _WasHeld = false;
        }
        if (P.Down) { _WasHeld=true; L->Buy->DesktopQueryVisible=false; }
        if (P.Up) _WasHeld=false;
        ControlState.MouseX = P.X / L->S->SceneScale(); ControlState.MouseY = P.Y / L->S->SceneScale();
        ControlState.CtrlDown = !L->Desktop && terrain ? Shift : Erase;
        ControlState.ShiftDown = Shift;
        if (!L->Desktop && terrain) terrain->ObserveDesktopCtrl(ControlState.CtrlDown);
        ControlState.PointerHeld = P.Active && !P.Up && (P.Down || P.Held);
        ControlState.TerrainPressDelayMs = P.TerrainPressDelayMs;
        // TS1(sims): the terrain tool keeps raising while the stylus is held: it needs Update every frame
        if (P.Down) {
            Control->MouseDown(ControlState);
            if (desktopLevel && terrain->LastFailReason == int(FSO::SimAntics::Model::VMDesktopLevelError::GroundFloorOnly))
                L->ShowTopTip(GameText::Get().LevelTerrainError(terrain->LastFailReason), P.X + 17, P.Y - 5,
                              RGBA(0, 0, 0), 500);
        }
        Control->Update(ControlState, false);
        _DesktopPreviewActive = L->Desktop && P.Active;
        if (P.Up) {
            Control->MouseUp(ControlState);
            bool placed = false; int cost = 0;
            if (auto w = dynamic_cast<UIWallPlacer*>(Control.get())) { placed = w->LastPlaced; cost = w->LastCost; }
            else if (auto w2 = dynamic_cast<UIWallPainter*>(Control.get())) { placed = w2->LastPlaced; cost = w2->LastCost; }
            else if (auto f = dynamic_cast<UIFloorPainter*>(Control.get())) { placed = f->LastPlaced; cost = f->LastCost; }
            else if (terrain) {
                placed = terrain->LastPlaced && terrain->LastFailReason == 0; cost = terrain->LastCost;
                // TS1(sims): the terrain under walls, floors or objects cannot move
                if (!desktopLevel && terrain->LastFailReason != 0) {
                    if (!terrain->MarkerError) PlayUISound(UISounds::Error);
                    L->ShowTopTip(terrain->LastFailReason == 1 ? GameText::Get().LevelTerrainError(terrain->LastFailReason) :
                        GameText::Get().PlacementError((int)VMPlacementError::LocationOutOfBounds),
                        P.X, P.Y - 30, RGBA(170, 0, 0));
                }
            }
            if (placed) {
                if (cost != 0) L->MoneyPopupAt(-cost, P.X, P.Y - 20); // FIX(sims) QA2
                if (L->Log) { char b[64]; snprintf(b, sizeof b, "build: placed, cost %d\n", cost); *L->Log += b; }
            } else if (!desktopLevel && !ControlState.Tooltip.empty() && ControlState.TooltipError) {
                L->ShowTopTip(GameText::Get().PlacementError((int)VMPlacementError::InsufficientFunds), P.X, P.Y - 30, RGBA(170, 0, 0));
            }
        }
        if (desktopLevel && P.Up && P.Active) terrain->Update(ControlState, false);
        // ADDED(sims): TS1 pauses the game in build mode; the architecture still has to simulate the preview
        arch->Tick();
        if (desktopLevel) terrain->RefreshDesktopLevelFeedback(ControlState);
        if (P.Up) L->S->UpdateCutaway();
        return;
    }
    if (L->Desktop) {
        L->Buy->PointerUpdate();
        return;
    }
    if (P.Click) {
        // hand tool (and the idle cursor): pick objects up to move / sell them (UIObjectHolder)
        if (H.PickUpAt(P.X, P.Y)) {
            H.Update(P.X, P.Y, false);
            if (L->Log) *L->Log += "picked up object\n";
        } else if (H.ShowTooltip) {
            L->ShowTopTip(GameText::Get().PlacementError((int)H.LastError), P.X, P.Y - 30, RGBA(170, 0, 0));
            H.ShowTooltip = false;
        }
    }
}

void UIBuildMode::Draw(Canvas& c, const Rect& a) {
    if (L->Desktop) {
        if (UIBuyMode::DrawDesktopHeldSalePanel(L, c, a, true)) return;
        for (bool redo : {false, true}) {
            const char* id = redo ? "build_redo" : "build_undo";
            const char* art = redo ? "cpanel/buttons/redo.bmp" : "cpanel/buttons/undo.bmp";
            const Rect r(a.X + 11, a.Y + (redo ? 53 : 21), 30, 24);
            const auto& held = L->Holder->Holding;
            const bool enabled = !_WasHeld && (!held || !held->IsBought()) && L->S->CanChangeBuildHistory(redo);
            if (!UIGraphics::Get().DrawButton(c, art, L->ArtState(r, id, false, !enabled), r)) {
                const uint32_t ink = enabled ? theme::TextBright : theme::TextDim;
                const uint32_t background = enabled && L->DesktopButtonHovered(r)
                    ? theme::ButtonHi : theme::ButtonBg;
                c.FillRoundRect(r, 5, background);
                const int x = r.X + r.W / 2, y = r.Y + r.H / 2, side = redo ? 1 : -1;
                c.Line(x + side * 7, y - 2, x - side * 2, y - 2, ink);
                c.Line(x - side * 2, y - 2, x - side * 6, y + 1, ink);
                c.Line(x - side * 6, y + 1, x - side * 6, y + 4, ink);
                c.Line(x + side * 7, y - 2, x + side * 2, y - 7, ink);
                c.Line(x + side * 7, y - 2, x + side * 2, y + 3, ink);
            }
            if (enabled) L->Hit(r, id);
            const auto label = GameText::Get().UI(139, redo ? 13 : 12, redo ? "Redo Last" : "Undo Last");
            L->OfferDesktopHover(DesktopBuildLabel(label), id, "build-history", redo, r);
        }
        // Keep native tool art at its original aspect ratio; the world remains the mouse's only placement view.
        for(int k=0;k<12;++k) {
            const int i=(int)ToolOrder[k];
            const auto* strip=UIGraphics::Get().Image(ToolArt[i]);
            if(!strip || strip->Width<4 || !strip->Height)continue;
            const int w=strip->Width/4,h=strip->Height;
            const Rect r(a.X+47+(k%6)*40+(40-w)/2,a.Y+4+(k/6)*46+(41-h)/2,w,h);
            UIGraphics::Get().DrawButton(c,ToolArt[i],L->ArtState(r,"tool"+std::to_string(i),(int)CurrentTool==i),r);
            L->Hit(r,"tool"+std::to_string(i));
            L->OfferDesktopHover(DesktopBuildLabel(GameText::Get().UI(139,ToolTip[i],ToolNames[i])),"build-tool:"+std::to_string(i),
                "build-tools:"+std::to_string(int(CurrentTool)),uint64_t(CurrentTool),r);
        }
        const Rect grid(a.X+300,a.Y+3,std::max(45,a.W-310),93);
        if(CurrentTool==Tool::Terrain || CurrentTool==Tool::Hand ||
            (CurrentTool==Tool::Pool && !DesktopCatalogTool())) DrawSubTools(c, grid);
        else if(CurrentTool==Tool::Roof)DrawRoofPanel(c,grid);
        else {
            // The PC Build catalogue starts 338 pixels into the panel and
            // leaves four pixels at the right before fitting whole columns.
            constexpr int start = 338;
            constexpr int endMargin = 4;
            const Rect catalog(a.X + start, grid.Y, std::max(45, a.W - start - endMargin), grid.H);
            if (_RevealCatalogSelection) {
                if (Selection >= 0) Page = Selection / UIBuyMode::DesktopPageSize(catalog);
                _RevealCatalogSelection = false;
            }
            _Pages=UIBuyMode::DrawCatalogPage(L,c,catalog,Current,Page,Selection,"bitem",L->S->HasFamilyBudget()?L->S->Budget():-1);
            const auto [previous, next] = UIBuyMode::DrawDesktopPages(L, c, catalog, Page, _Pages);
            const auto context = "build-catalog-pages:" + std::to_string(int(CurrentTool));
            if (Page > 0)
                L->OfferDesktopHover(DesktopBuildLabel(GameText::Get().UI(139, 14, "Previous Page")),
                                     "build-prev", context, Page, previous);
            if (Page + 1 < _Pages)
                L->OfferDesktopHover(DesktopBuildLabel(GameText::Get().UI(139, 15, "Next Page")),
                                     "build-next", context, Page, next);
        }
        if (L->PortableControls && Control) {
            const auto modifier = [&](int offset, bool active, const std::string& label, const char* id) {
                L->DrawArtButton(c, Rect(a.Right() - offset, a.Y - 34, 84, 29), {}, 1,
                    active, false, label, id);
            };
            if (const auto* terrain = dynamic_cast<const UITerrainTool*>(Control.get())) {
                const auto invert = front::InterfaceText("Invert", "Inverter");
                switch (terrain->ToolMode) {
                case UITerrainTool::Mode::Raise:
                case UITerrainTool::Mode::Lower:
                    modifier(92, Shift, invert, "build_modifier_area");
                    break;
                case UITerrainTool::Mode::Grass:
                    modifier(92, Erase, invert, "build_modifier_erase");
                    break;
                case UITerrainTool::Mode::Level:
                    break;
                }
            } else {
                modifier(92, Erase, front::InterfaceText("Remove", "Remover"), "build_modifier_erase");
                if (CurrentTool != Tool::Pool) {
                    const bool wall = CurrentTool == Tool::Wall;
                    modifier(181, Shift, wall ? front::InterfaceText("Room", "Cômodo") :
                        front::InterfaceText("Fill", "Preencher"), "build_modifier_area");
                }
            }
        }
        return;
    }
    L->DrawPanelFrame(c, a);
    auto& gt = GameText::Get();
    auto& H = *L->Holder;
    const auto& labels = front::CompactControls();
    auto history = [&](int x, int y) {
        for (bool redo : {false, true}) {
            const bool enabled = !_WasHeld && (!H.Holding || !H.Holding->IsBought()) && L->S->CanChangeBuildHistory(redo);
            L->DrawArtButton(c, {x + (redo ? 26 : 0), y, 24, 18},
                redo ? "cpanel/buttons/redo.bmp" : "cpanel/buttons/undo.bmp", 4,
                false, !enabled, redo ? ">" : "<", redo ? "build_redo" : "build_undo");
        }
    };
    if (H.Holding) {
        L->DrawTouchView(c, Rect(a.X + 1, a.Y + 1, a.W - 2, 162));
        UIBuyMode::DrawHoldToolbar(L, c, Rect(a.X, a.Y + 166, a.W, a.H - 166), H.Holding->CanPlace == VMPlacementError::Success);
        if (!H.Holding->IsBought()) history(a.Right() - 55, a.Y + 175);
        return;
    }
    if ((Control && CurrentTool != Tool::Roof) || CurrentTool == Tool::Hand) {
        L->DrawTouchView(c, Rect(a.X + 1, a.Y + 1, a.W - 2, 162));
        Rect tb(a.X, a.Y + 166, a.W, a.H - 166);
        c.FillRect(tb, RGBA(6, 10, 60));
        if (CurrentTool == Tool::Hand) {
            history(tb.Right() - 55, tb.Y + 7);
            L->DrawArtButton(c, Rect(tb.X + 4, tb.Y + 4, 40, 34), "cpanel/Buttons/toolBtnHand.bmp", 4, true, false, "Hand", "tool8");
            front::TextUTF8(c, FontId::Bold, tb.X + 50, tb.Y + 6, gt.UIUTF8(139, 11, "Hand Tool"), RGBA(255, 230, 120));
            front::TextUTF8(c, FontId::Small, tb.X + 50, tb.Y + 22, std::string("A  ") + labels.select, theme::Text);
            Rect back(tb.Right() - 80, tb.Y + 44, 74, 26);
            c.FillRoundRect(back, 6, theme::ButtonBg);
            front::TextCenteredUTF8(c, FontId::Bold, back, gt.UIUTF8(210, 0, "Back"), theme::TextBright);
            L->Hit(back, "catalog");
            return;
        }
        // drawing toolbar: Erase (C# Ctrl), Rectangle / Fill (C# Shift), Done
        bool wall = dynamic_cast<UIWallPlacer*>(Control.get()) != nullptr;
        const auto* terrain = dynamic_cast<const UITerrainTool*>(Control.get());
        bool pool = CurrentTool == Tool::Pool;
        const bool hasAreaModifier = !pool && (!terrain || !terrain->DesktopLevel());
        Rect er(tb.X + 4, tb.Y + 4, 64, 28), sr(tb.X + 72, tb.Y + 4, 72, 28), dr(tb.Right() - 70, tb.Y + 4, 64, 28);
        history(tb.Right() - 127, tb.Y + 8);
        const auto remove = front::FrontStrings::Get().GetUTF8(144, 4, "Delete");
        const std::string area = wall ? labels.room : (terrain ? labels.invert : labels.fill);
        c.FillRoundRect(er, 6, Erase ? RGBA(160, 50, 40) : theme::ButtonBg);
        if (!terrain) {
            front::TextCenteredUTF8(c, FontId::Bold, er, front::FitUTF8(FontId::Bold, remove, er.W - 4), theme::TextBright);
            L->Hit(er, "draw_erase");
        } else if (_CompactHelpLastPage) {
            L->DrawArtButton(c, Rect(er.X, er.Y, 30, er.H), {}, 1,
                false, _CompactHelpPage == 0, "<", "terrain_help_prev");
            L->DrawArtButton(c, Rect(er.X + 34, er.Y, 30, er.H), {}, 1,
                false, _CompactHelpPage == _CompactHelpLastPage, ">", "terrain_help_next");
        } else c.FillRoundRect(er, 6, RGBA(6, 10, 60));
        if (hasAreaModifier) {
            c.FillRoundRect(sr, 6, Shift ? RGBA(30, 120, 170) : theme::ButtonBg);
            front::TextCenteredUTF8(c, FontId::Bold, sr, front::FitUTF8(FontId::Bold, area, sr.W - 4), theme::TextBright);
            L->Hit(sr, "draw_shift");
        }
        c.FillRoundRect(dr, 6, RGBA(30, 120, 50));
        front::TextCenteredUTF8(c, FontId::Bold, dr, front::FitUTF8(FontId::Bold, front::FrontStrings::Get().GetUTF8(129, 3, "Done"), dr.W - 4), theme::TextBright);
        L->Hit(dr, "draw_done");
        std::string name = _ActiveElement ? UICatalog::Get().GetDetails(*_ActiveElement).NameUTF8 : std::string("");
        int price = _ActiveElement ? (int)_ActiveElement->Price : 0;
        if (!L->Desktop && !_ActiveElement && SubSelection >= 0 && SubSelection < (int)SubTools.size()) { name = original::UIString(SubTools[(size_t)SubSelection].Name); price = SubTools[(size_t)SubSelection].Price; }
        if (price) name += "  " + original::LegacyToUTF8(UIUCP::Money(price), 1);
        front::TextUTF8(c, FontId::Small, tb.X + 6, tb.Y + 37, front::FitUTF8(FontId::Small, name, tb.W - 12), RGBA(255, 230, 120));
        std::string bindings;
        if (!terrain) bindings = "Y  " + remove;
        if (hasAreaModifier) bindings += "    X  " + area;
        front::TextUTF8(c, FontId::Small, tb.X + 6, tb.Y + 51, bindings, RGBA(120, 130, 200));
        return;
    }
    // ---- tool rows (TS1 order, two rows of six)
    int tw = (a.W - 4) / 6;
    for (int k = 0; k < 12; k++) {
        int i = (int)ToolOrder[k];
        Rect br(a.X + 2 + (k % 6) * tw, a.Y + 2 + (k / 6) * 22, tw - 1, 21);
        bool sel = (int)CurrentTool == i;
        if (sel) c.FillRoundRect(br, 4, RGBA(30, 60, 160));
        if (!UIGraphics::Get().DrawButtonFit(c, ToolArt[i], sel ? ButtonState::Highlight : ButtonState::Normal, br))
            front::TextCenteredUTF8(c, FontId::Small, br, front::FitUTF8(FontId::Small, gt.UIUTF8(139, ToolTip[i], ToolNames[i]), br.W), sel ? RGBA(0, 255, 255) : theme::Text);
        L->Hit(br, "tool" + std::to_string(i));
    }
    int y = a.Y + 47;
    std::string head = CurrentTool == Tool::None ? gt.UIUTF8(138, 12, "Build Mode") : gt.UIUTF8(139, ToolTip[(int)CurrentTool], ToolNames[(int)CurrentTool]);
    front::TextUTF8(c, FontId::Bold, a.X + 6, y, front::FitUTF8(FontId::Bold, head, a.W - 106), RGBA(255, 230, 120));
    history(a.Right() - 94, y - 2);
    y += 16;
    Rect grid(a.X + 14, y, a.W - 28, 46 * 3);
    if (CurrentTool == Tool::None) {
        front::TextCenteredUTF8(c, FontId::Small, Rect(grid.X, grid.Y + 30, grid.W, 14), labels.select, theme::Text);
        _Pages = 1;
    } else if (CurrentTool == Tool::Terrain) {
        DrawSubTools(c, grid);
        _Pages = 1;
    } else if (CurrentTool == Tool::Roof) {
        DrawRoofPanel(c, grid);
        _Pages = 1;
    } else {
        if (_RevealCatalogSelection) {
            if (Selection >= 0) Page = Selection / UIBuyMode::CompactPageSize(grid);
            _RevealCatalogSelection = false;
        }
        _Pages = UIBuyMode::DrawCatalogPage(L, c, grid, Current, Page, Selection, "bitem", L->S->HasFamilyBudget()?L->S->Budget():-1);
        bool prev = Page > 0, next = Page + 1 < _Pages;
        Rect pl(a.X + 1, grid.Y, 12, grid.H), pr(a.Right() - 13, grid.Y, 12, grid.H);
        if (!UIGraphics::Get().DrawButtonFit(c, "cpanel/Buttons/ScrollLeft.BMP", prev ? ButtonState::Normal : ButtonState::Disabled, pl))
            c.FillTriangle(pl.X + 2, pl.Y + pl.H / 2, pl.Right() - 2, pl.Y + pl.H / 2 - 8, pl.Right() - 2, pl.Y + pl.H / 2 + 8, prev ? RGBA(0, 255, 255) : RGBA(50, 60, 100));
        if (!UIGraphics::Get().DrawButtonFit(c, "cpanel/Buttons/ScrollRight.BMP", next ? ButtonState::Normal : ButtonState::Disabled, pr))
            c.FillTriangle(pr.Right() - 2, pr.Y + pr.H / 2, pr.X + 2, pr.Y + pr.H / 2 - 8, pr.X + 2, pr.Y + pr.H / 2 + 8, next ? RGBA(0, 255, 255) : RGBA(50, 60, 100));
        if (prev) L->Hit(pl, "prev");
        if (next) L->Hit(pr, "next");
        char pg[32]; snprintf(pg, sizeof pg, "%d/%d", Page + 1, _Pages);
        DrawText(c, FontId::Small, a.Right() - 8 - TextWidth(FontId::Small, pg), a.Y + 48, pg, theme::TextDim);
    }
    int iy = grid.Bottom() + 2;
    if (a.Bottom() - iy > 14) {
        c.FillRect(a.X + 1, iy, a.W - 2, a.Bottom() - iy - 1, RGBA(4, 8, 50));
    }
}

// TS1(sims): the sub-tool buttons (4-state strips like catalogue items) with their price
void UIBuildMode::DrawSubTools(Canvas& c, const Rect& grid) {
    if(L->Desktop) {
        for(size_t i=0;i<SubTools.size();++i) {
            const auto& tool=SubTools[i];
            const Rect r(grid.X+int(i)*62,grid.Y+12,58,46);
            UIGraphics::Get().DrawButtonFit(c,tool.Art,L->ArtState(r,"sub"+std::to_string(i),(int)i==SubSelection),r);
            L->Hit(r,"sub"+std::to_string(i));
            if (!L->DesktopButtonHovered(r)) continue;
            const auto name = DesktopBuildLabel(tool.Name);
            const auto id = "build-subtool:" + std::to_string(i);
            const auto context = "build-subtools:" + std::to_string(int(CurrentTool));
            if (tool.Desc.empty()) L->OfferDesktopHover(name,id,context,uint64_t(SubSelection+1),r);
            else {
                const auto title = tool.Price > 0 ? name + "   " + original::LegacyToUTF8(UIUCP::Money(tool.Price), 1) : name;
                L->OfferDesktopHelp(title,DesktopBuildLabel(tool.Desc),id,context,uint64_t(SubSelection+1),r,tool.Popup);
            }
        }
        return;
    }
    const int cell = std::max(32, std::min(58, grid.W / std::max(1, int(SubTools.size())) - 6));
    for (size_t i = 0; i < SubTools.size(); i++) {
        auto& t = SubTools[i];
        Rect r(grid.X + (int)i * (cell + 6), grid.Y + 4, cell, 46);
        bool sel = (int)i == SubSelection;
        if (!UIGraphics::Get().DrawButtonFit(c, t.Art, sel ? ButtonState::Pressed : ButtonState::Normal, r))
            c.FillRoundRect(r, 6, sel ? RGBA(30, 120, 170) : theme::ButtonBg);
        if (t.Price > 0) DrawTextCentered(c, FontId::Small, Rect(r.X, r.Bottom() + 1, r.W, 12), UIUCP::Money(t.Price), RGBA(120, 255, 120));
        L->Hit(r, "sub" + std::to_string(i));
    }
    int ty = grid.Y + 66;
    if (SubSelection >= 0 && SubSelection < (int)SubTools.size()) {
        auto& t = SubTools[(size_t)SubSelection];
        front::TextUTF8(c, FontId::Bold, grid.X, ty, front::FitUTF8(FontId::Bold, original::UIString(t.Name), grid.W), RGBA(255, 230, 120));
        const auto lines = front::WrapUTF8(FontId::Small, original::UIString(t.Desc), grid.W);
        int y = ty + 15;
        for (const auto& line : lines) {
            if (y + LineHeight(FontId::Small) > grid.Bottom()) break;
            front::TextUTF8(c, FontId::Small, grid.X, y, line, RGBA(120, 130, 200));
            y += LineHeight(FontId::Small);
        }
    } else {
        front::TextUTF8(c, FontId::Small, grid.X, ty, front::CompactControls().select, theme::Text);
    }
}

const Canvas* UIBuildMode::RoofIcon(int style) {
    auto it = _RoofIcons.find(style);
    if (it != _RoofIcons.end()) return it->second.get();
    std::unique_ptr<Canvas> icon;
    auto content = FSO::Content::Content::Get();
    std::string path = content ? content->WorldRoofs->GetPath(style) : std::string();
    if (FILE* f = path.empty() ? nullptr : fopen(path.c_str(), "rb")) {
        std::vector<uint8_t> bytes;
        const auto n = st::FileSizeAndRewind(f, path);
        if (n > 0 && n < (8 << 20)) { bytes.resize((size_t)n); if (fread(bytes.data(), 1, (size_t)n, f) != (size_t)n) bytes.clear(); }
        fclose(f);
        Canvas tex;
        if (!bytes.empty() && UIGraphics::DecodeBMP(bytes, tex) && tex.Width > 0) {
            icon.reset(new Canvas());
            int side = std::min(tex.Width, tex.Height);
            UIGraphics::Resample(tex, Rect(0, 0, side, side), *icon, 34, 34);
        }
    }
    auto r = icon.get();
    _RoofIcons[style] = std::move(icon);
    return r;
}

// TS1(sims): roof tool — pitch buttons (roofshallow/medium/steep/flat.bmp) and the roof patterns
// (GameData/Roofs/*.bmp drawn into cpanel\Build\roofpatterntemplate.bmp)
void UIBuildMode::DrawRoofPanel(Canvas& c, const Rect& grid) {
    auto arch = L->S->Context()->Architecture();
    const bool desktop = L->Desktop;
    static const float pitches[4] = { 0.4f, 0.6f, 1.0f, 0.0f };
    static const int desktopPitchOrder[4] = { 2, 1, 0, 3 };
    const int pitchWidth = desktop ? std::min(62, grid.W / 4) : 58;
    for (size_t row = 0; row < SubTools.size() && row < 4; row++) {
        const int i = desktop ? desktopPitchOrder[row] : int(row);
        const Rect r = desktop
            ? Rect(grid.X, grid.Y + int(row) * 23, pitchWidth, 22)
            : Rect(grid.X + i * 62, grid.Y, pitchWidth, 22);
        bool sel = std::fabs(arch->RoofPitch - pitches[i]) < 0.05f;
        if (sel) c.FillRoundRect(r, 4, RGBA(30, 60, 160));
        if (!UIGraphics::Get().DrawButtonFit(c, SubTools[i].Art, L->Desktop?L->ArtState(r,"sub"+std::to_string(i),sel):(sel ? ButtonState::Highlight : ButtonState::Normal), r))
            DrawTextCentered(c, FontId::Small, r, SubTools[i].Name, theme::Text);
        L->Hit(r, "sub" + std::to_string(i));
        if(L->Desktop)L->OfferDesktopHover(DesktopBuildLabel(SubTools[i].Name),"roof-pitch:"+std::to_string(i),
            "roof-pitch:"+std::to_string(_RoofPage),uint64_t(arch->RoofStyle),r);
    }
    auto content = FSO::Content::Content::Get();
    int count = content ? content->WorldRoofs->Count() : 0;
    const int columns = desktop ? 4 : 5;
    const int perPage = columns * 2;
    const int patternsX = desktop ? grid.X + pitchWidth + 16 : grid.X;
    const int patternsY = desktop ? grid.Y : grid.Y + 26;
    const int stride = desktop ? std::clamp((grid.Right() - 14 - patternsX) / columns, 12, 48) : 48;
    int pages = std::max(1, (count + perPage - 1) / perPage);
    if (_RoofPage >= pages) _RoofPage = pages - 1;
    for (int k = 0; k < perPage; k++) {
        int idx = _RoofPage * perPage + k;
        if (idx >= count) break;
        const Rect r(patternsX + (k % columns) * stride, patternsY + (k / columns) * 46, stride - 4, 44);
        bool sel = (uint32_t)idx == arch->RoofStyle;
        UIGraphics::Get().DrawButtonFit(c, "cpanel/Build/roofpatterntemplate.bmp", L->Desktop?L->ArtState(r,"roofstyle"+std::to_string(idx),sel):(sel ? ButtonState::Pressed : ButtonState::Normal), r);
        const int inset = std::min(5, r.W / 4);
        if (auto icon = RoofIcon(idx)) c.BlitScaled(icon->Px.data(), icon->Width, icon->Height, Rect(r.X + inset, r.Y + 5, r.W - 2 * inset, r.H - 10), false);
        if (sel) c.StrokeRoundRect(r.X, r.Y, r.W, r.H, 6, RGBA(0, 255, 255));
        L->Hit(r, "roofstyle" + std::to_string(idx));
    }
    if (pages > 1) {
        const Rect pr(grid.Right() - 12, patternsY, 12, 90), pl(patternsX - 13, patternsY, 12, 90);
        if (_RoofPage + 1 < pages) { UIGraphics::Get().DrawButtonFit(c, "cpanel/Buttons/ScrollRight.BMP", L->Desktop?L->ArtState(pr,"roofnext"):ButtonState::Normal, pr); L->Hit(pr, "roofnext"); }
        if (_RoofPage > 0) { UIGraphics::Get().DrawButtonFit(c, "cpanel/Buttons/ScrollLeft.BMP", L->Desktop?L->ArtState(pl,"roofprev"):ButtonState::Normal, pl); L->Hit(pl, "roofprev"); }
    }
}

// Load the installed PC terrain cursor graphics without creating a VM object.
void UIBuildMode::DrawTerrainCursor(Canvas& top, st::Point position, bool vertex, int graphic) {
    using namespace FSO::Files::Formats::IFF::Chunks;
    using namespace FSO::SimAntics::Utils::OriginalRoomCutDetail;

    auto& world = L->S->World()->State;
    auto& space = world.WorldSpace;
    const int zoom = int(world.Zoom()), rotation = int(world.Rotation());
    const auto [found, load] = _TerrainCursorArt.try_emplace((graphic * 4 + rotation) * 3 + zoom);
    auto& art = found->second;
    if (load) {
        try {
            auto* content = FSO::Content::Content::Get();
            auto* cursor = content && content->WorldObjects ? content->WorldObjects->Get(uint32_t{0x2f39b7a6}, true) : nullptr;
            auto* group = cursor && cursor->OBJ && cursor->Resource && cursor->OBJ->BaseGraphicID <= UINT16_MAX - graphic
                ? cursor->Resource->Get<DGRP>(cursor->OBJ->BaseGraphicID + graphic) : nullptr;
            auto* image = group ? group->GetImage(1, zoom, rotation) : nullptr;
            if (!image || image->Sprites.size() != 1 || !group->ChunkParent) return;
            const auto& layer = image->Sprites.front();
            if (layer.SpriteID > UINT16_MAX ||
                !(std::abs(layer.SpriteOffset.X) <= 512 && std::abs(layer.SpriteOffset.Y) <= 512)) return;
            auto* sprite = group->ChunkParent->Get<SPR2>(uint16_t(layer.SpriteID));
            if (!sprite || layer.SpriteFrameIndex >= sprite->Frames.size()) return;
            auto* frame = sprite->Frames[layer.SpriteFrameIndex].get();
            if (!frame) return;
            frame->DecodeIfRequiredBounded(256, 256 * 256, 512 * 1024);
            if (frame->Width <= 0 || frame->Height <= 0 || !frame->HasColor()) return;

            art.Image.Resize(frame->Width, frame->Height);
            art.Offset = {int(layer.SpriteOffset.X), int(layer.SpriteOffset.Y)};
            for (int y = 0; y < frame->Height; ++y) for (int x = 0; x < frame->Width; ++x) {
                const int sourceX = layer.Flip() ? frame->Width - 1 - x : x;
                const auto color = frame->ColorAt(size_t(y) * frame->Width + sourceX);
                art.Image.Px[size_t(y) * frame->Width + x] = RGBA(color.R, color.G, color.B, color.A);
            }
        } catch (const std::exception&) {
            // A missing or unreadable visual must not interrupt construction.
            return;
        }
    }
    if (art.Image.Px.empty()) return;
    const auto camera = Rotate(position, rotation, vertex ? SourceStride : SourceStride - 1);
    const auto packed = Rotate({camera.X * 16, camera.Y * 16}, (4 - rotation) & 3, SourceStride * 16 - 1);
    const float x = packed.X / 16.f, y = packed.Y / 16.f;
    const auto altitude = L->S->World()->GetBlueprint()->InterpAltitude(st::Vector3(x, y, 0));
    // Packed positions use tile corners; the world sprite origin is at tile centers.
    auto point = space.GetScreenFromTile(st::Vector3(x - .5f, y - .5f, altitude)) + space.GetScreenOffset();
    point.X += space.CadgeWidth / 2 + art.Offset.X;
    point.Y += space.CadgeBaseLine + art.Offset.Y - art.Image.Height;
    const int scale = L->S->SceneScale();
    const int left = int(point.X * scale), topY = int(point.Y * scale);
    if (scale == 1) {
        top.Blit(art.Image.Px.data(), art.Image.Width, art.Image.Height, left, topY);
        return;
    }
    for (int y = 0; y < art.Image.Height; ++y) for (int x = 0; x < art.Image.Width; ++x) {
        const auto pixel = art.Image.Px[size_t(y) * art.Image.Width + x];
        if (pixel >> 24) top.FillRect(left + x * scale, topY + y * scale, scale, scale, pixel);
    }
}

void UIBuildMode::DrawTerrainMarkers(Canvas& top) {
    auto t = dynamic_cast<UITerrainTool*>(Control.get());
    if (t == nullptr || t->MarkerX0 < 0) return;
    if (t->DesktopLevel()) {
        if (const auto corners = t->DesktopLevelCorners()) {
            DrawTerrainCursor(top, (*corners)[0], true, 3);
            DrawTerrainCursor(top, (*corners)[1], true, 4);
            const auto& blocker = L->S->Context()->Architecture()->LastDesktopLevelBlocker;
            if (t->MarkerError && blocker && L->S->World()->State.Level() == 1)
                DrawTerrainCursor(top, blocker->Position, blocker->Vertex, 2);
        }
        return;
    }
    auto world = L->S->World();
    auto bp = world->GetBlueprint();
    int lvl = world->State.Level();
    uint32_t col = t->MarkerError ? RGBA(230, 40, 40) : RGBA(255, 255, 255);
    int n = 0;
    for (int y = t->MarkerY0; y <= t->MarkerY1 && n < 400; ++y)
    for (int x = t->MarkerX0; x <= t->MarkerX1 && n < 400; ++x, ++n) {
        bool edge = (x == t->MarkerX0 || x == t->MarkerX1 || y == t->MarkerY0 || y == t->MarkerY1);
        if (!edge) continue;
        float alt = bp ? bp->InterpAltitude(st::Vector3((float)x, (float)y, 0)) : 0.0f;
        auto sp = TileToScreen(*world, st::Vector3((float)x, (float)y, (lvl - 1) * 2.95f + alt));
        int sx = int(sp.X * L->S->SceneScale()), sy = int(sp.Y * L->S->SceneScale());
        top.FillTriangle(sx - 4, sy, sx, sy - 3, sx + 4, sy, RGBA(0, 0, 0, 160));
        top.FillTriangle(sx - 4, sy, sx, sy + 3, sx + 4, sy, RGBA(0, 0, 0, 160));
        top.FillTriangle(sx - 3, sy, sx, sy - 2, sx + 3, sy, col);
        top.FillTriangle(sx - 3, sy, sx, sy + 2, sx + 3, sy, col);
    }
}

void UIBuildMode::DrawTop(Canvas& top) {
    if (L->Holder->Holding) { L->Buy->DrawTop(top); return; }
    if (_ActiveElement && L->Buy->DesktopQueryVisible) {
        const int price = int(_ActiveElement->Price);
        const bool unaffordable = !L->S->CanAfford(price);
        UIBuyMode::DrawQueryPanel(L, top, _ActiveElement, price, false, unaffordable);
    }
    if (Control) {
        // cost tooltip at the cursor (C# UIState.Tooltip)
        if (!ControlState.Tooltip.empty()) {
            int w = TextWidth(FontId::Bold, ControlState.Tooltip) + 10;
            int x = std::max(2, std::min(top.Width - w - 2, L->CursorX + 8)), y = std::max(2, L->CursorY - 26);
            top.FillRoundRect(x, y, w, 17, 4, RGBA(255, 255, 210, 235));
            top.StrokeRoundRect(x, y, w, 17, 4, RGBA(0, 0, 0, 180));
            const auto* terrain = dynamic_cast<const UITerrainTool*>(Control.get());
            const bool redText = ControlState.TooltipError && (!terrain || !terrain->DesktopLevel());
            DrawText(top, FontId::Bold, x + 5, y + 2, ControlState.Tooltip, redText ? RGBA(170, 0, 0) : RGBA(0, 0, 0));
        }
        DrawTerrainMarkers(top);
        if (!L->Desktop && !_ActiveElement && SubSelection >= 0 && SubSelection < (int)SubTools.size()) {
            // TS1(sims): the sub-tool's popup picture + Build.iff description (TS1 catalogue popups)
            auto& t = SubTools[(size_t)SubSelection];
            constexpr auto bodyFont = front::TS1Size::S10;
            const int lineHeight = front::TextH(bodyFont) + 1;
            const int panelHeight = 36 + CompactHelpRows * lineHeight;
            const Rect p(4, L->CursorY > top.Height * 5 / 8 ? 4 : top.Height - panelHeight - 4,
                         top.Width - 8, panelHeight);
            top.FillRoundRect(p, 6, RGBA(8, 12, 70, 225));
            top.StrokeRoundRect(p.X, p.Y, p.W, p.H, 6, RGBA(140, 150, 230));
            UIGraphics::Get().DrawImage(top, t.Popup, Rect(p.X + 4, p.Y + 4, 75, 54));
            const int tx = p.X + 84;
            const int width = p.Right() - tx - 6;
            std::string head = original::UIString(t.Name) + (t.Price > 0 ? "   " + original::LegacyToUTF8(UIUCP::Money(t.Price), 1) : std::string());
            front::TextUTF8(top, FontId::Bold, tx, p.Y + 3, front::FitUTF8(FontId::Bold, head, width), RGBA(255, 230, 120));
            const auto language = original::TextLanguage();
            if (_CompactHelpWidth != width || _CompactHelpLanguage != language) {
                _CompactHelpWidth = width;
                _CompactHelpLanguage = language;
                _CompactHelpLines = front::WrapOverlayUTF8(bodyFont, original::UIString(t.Desc), width);
                _CompactHelpLastPage = _CompactHelpLines.empty() ? 0 :
                    (int(_CompactHelpLines.size()) - 1) / CompactHelpRows;
                _CompactHelpPage = std::clamp(_CompactHelpPage, 0, _CompactHelpLastPage);
            }
            const int first = _CompactHelpPage * CompactHelpRows;
            for (int row = 0; row < CompactHelpRows && first + row < int(_CompactHelpLines.size()); ++row)
                front::TextUTF8(top, bodyFont, tx, p.Y + 18 + row * lineHeight,
                    _CompactHelpLines[size_t(first + row)], theme::TextBright);
            if (_CompactHelpLastPage) {
                const auto indicator = "</>   " + std::to_string(_CompactHelpPage + 1) + " / " +
                    std::to_string(_CompactHelpLastPage + 1);
                front::TextUTF8(top, front::TS1Size::S9, tx, p.Bottom() - 15, indicator, theme::TextYellow);
            }
        }
        return;
    }
    if(!L->Desktop) front::TextUTF8(top, FontId::Bold, 6, 4, GameText::Get().UIUTF8(138, 12, "Build Mode"), RGBA(255, 255, 255));
}

}
