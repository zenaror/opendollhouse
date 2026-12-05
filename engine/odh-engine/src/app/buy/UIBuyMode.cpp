/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — see UIBuyMode.h (FreeSims UI/Panels/UIBuyMode.cs, UI/Controls/Catalog/UICatalogItem.cs)
#include "app/buy/UIBuyMode.h"
#include "app/front/CompactText.h"
#include "app/front/ResGraphics.h"
#include "app/ui/DialogObjectPicture.h"
#include "catalog_object_thumbnail.hpp"
#include "app/front/CompactControlText.h"
#include "app/front/FrontStrings.h"
#include "app/ui/OriginalTextEncoding.h"
#ifndef __3DS__
#include "app/ui/OriginalPCUI.h"
#include "app/ui/OriginalPresentation.h"
#include "app/front/FrontEnd.h"
#include "app/front/GameOptions.h"
#endif
#include "app/buy/UIObjectHolder.h"
#include "app/build/UIBuildMode.h"
#include "app/UISounds.h"
#include "app/LotScreen.h"
#include "app/Font.h"
#include "app/front/TS1Font.h"
#include "app/Theme.h"
#include "app/ui/UIGraphics.h"
#include "app/ui/GameText.h"
#include "app/ui/UIUCP.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "world/World.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace simapp {

using FSO::SimAntics::Model::VMPlacementError;
using FSO::LotView::Model::LotTilePos;
using FSO::LotView::Model::Direction;

static const char* FunctionArt[8] = { "BuyFSeating.BMP", "BuyFSurfaces.bmp", "BuyFDecorative.bmp", "BuyFElectronics.bmp",
                                      "BuyFAppliances.bmp", "BuyFPlumbing.bmp", "BuyFLighting.bmp", "BuyFMisc.bmp" };
static const char* RoomArt[8] = { "BuyRLiving.BMP", "BuyRDining.bmp", "BuyRBedroom.bmp", "BuyRStudy.bmp",
                                  "BuyRKitchen.bmp", "BuyRBathroom.bmp", "BuyROutside.bmp", "BuyRMisc.bmp" };
static const char* SubsortFolder[8] = { "Seating", "Surfaces", "Decorative", "Electronics", "Appliances", "Plumbing", "Lighting", "Miscellaneous" };
static const char* SubsortFile[4] = { "BuySubSortOne.BMP", "BuySubSortTwo.bmp", "BuySubSortThree.BMP", "BuySubSortFour.BMP" };
static const char* FunctionNames[8] = { "Seating", "Surfaces", "Decorative", "Electronics", "Appliances", "Plumbing", "Lighting", "Miscellaneous" };
static const char* RoomNames[8] = { "Living Room", "Dining Room", "Bedroom", "Study", "Kitchen", "Bathroom", "Outside", "Miscellaneous" };

static bool MatchesResidentialSubfilter(const UICatalogElement& item, bool byRoom, int filter) {
    if (byRoom) return (item.FunctionFlags & UICatalog::FunctionBits[filter]) != 0;
    constexpr uint16_t masks[] = {0x01, 0x02, 0x04, 0x08, 0x20, 0x40, 0x90, 0xff};
    const auto mask = masks[filter];
    return (item.Subsort & mask) != 0 || (mask == 0xff && item.Subsort == 0);
}

static std::string ResidentialFilterArt(bool byRoom, int category, int filter) {
    constexpr const char* extra[] = {"Miscellaneous/BuySubSortPets.bmp", "Miscellaneous/BuySubSortMagic.bmp",
        "BuySubSortOther.bmp", "BuySubSortAll.bmp"};
    constexpr const char* prefix = "SubSortIcons/";
    if (byRoom)
        return std::string(prefix) + "RoomSubsort/BuySubSortRoom" + (filter == 7 ? "Misc" : FunctionNames[filter]) + ".bmp";
    if (filter < 4)
        return std::string(prefix) + SubsortFolder[category] + "/" + SubsortFile[filter];
    return std::string(prefix) + extra[filter - 4];
}

static std::string ResidentialFilterLabel(bool byRoom, int category, int filter) {
    constexpr const char* extra[] = {"Pets", "Magic", "Other", "All"};
    const auto& text = GameText::Get();
    if (byRoom) return text.UI(150, 8 + filter, FunctionNames[filter]);
    if (filter < 4) return text.UI(200 + category, filter, FunctionNames[category]);
    return text.UI(210, filter < 6 ? filter - 1 : filter - 5, extra[filter - 4]);
}

struct PublicCatalogArt {
    const char* Category[5];
    const char* Back[5];
    int Tooltips[5];
    const char* FunctionFamily;

    std::string FunctionPrefix() const {
        return std::string("SubSortIcons/") + FunctionFamily + "Subsort/BuySubSort" + FunctionFamily;
    }
};

static const PublicCatalogArt* GetPublicCatalogArt(CatalogType type) {
    static const PublicCatalogArt downtown = {
        {"BuyDDining.BMP", "BuyDShops.bmp", "BuyDOutdoor.bmp", "BuyDStreet.bmp", "BuyDMisc.bmp"},
        {"BackDDining.bmp", "BackDShops.bmp", "BackDOutdoor.bmp", "BackDStreet.bmp", "BackDMisc.bmp"},
        {16, 17, 18, 19, 23}, "Downtown"};
    static const PublicCatalogArt community = {
        {"BuyCOne.BMP", "BuyCTwo.bmp", "BuyCThree.bmp", "BuyCFour.bmp", "BuyCMisc.bmp"},
        {"BackCOne.bmp", "BackCTwo.bmp", "BackCThree.bmp", "BackCFour.bmp", "BackCMisc.bmp"},
        {32, 33, 34, 35, 39}, "Community"};
    static const PublicCatalogArt vacation = {
        {"BuyVOne.BMP", "BuyVTwo.bmp", "BuyVThree.bmp", "BuyVFour.bmp", "BuyVMisc.bmp"},
        {"BackVOne.bmp", "BackVTwo.bmp", "BackVThree.bmp", "BackVFour.bmp", "BackVMisc.bmp"},
        {24, 25, 26, 27, 31}, "Vacation"};
    static const PublicCatalogArt studio = {
        {"BuyDDining.BMP", "BuyDShops.bmp", "BuySTStudio.bmp", "BuySTSpa.bmp", "BuyDMisc.bmp"},
        {"BackDDining.bmp", "BackDShops.bmp", "BackSStudio.bmp", "BackSSpa.bmp", "BackDMisc.bmp"},
        {40, 41, 42, 43, 47}, "Downtown"};
    static const PublicCatalogArt magic = {
        {"BuyDDining.BMP", "BuyDShops.bmp", "BuyMTmagic.bmp", "BuyMOutdoor.bmp", "BuyDMisc.bmp"},
        {"BackDDining.bmp", "BackDShops.bmp", "BackMMagic.bmp", "BackDOutdoor.bmp", "BackDMisc.bmp"},
        {16, 17, 44, 18, 23}, "Downtown"};
    switch (type) {
    case CatalogType::Downtown: return &downtown;
    case CatalogType::Community: return &community;
    case CatalogType::Vacation: return &vacation;
    case CatalogType::StudioTown: return &studio;
    case CatalogType::MagicTown: return &magic;
    default: return nullptr;
    }
}

UIBuyMode::UIBuyMode(LotScreen* owner) : UIModePanel(owner) {
    L->Holder->OnPutDown = [this](const UIObjectSelection& placed) {
        if (placed.IsBought()) return;
        const bool catalogPlacement = L->CurrentMode == LotScreen::Mode::Buy &&
            (L->S->IsPublicEditor() || L->S->HasFamilyBudget());
        if (catalogPlacement && _PlacementDirectionGUID == placed.GUID)
            _PlacementDirection = placed.Dir;
        if (L->CurrentMode == LotScreen::Mode::Build) {
            auto& build = *L->Build;
            const bool repeatFireplace = build.CurrentTool == UIBuildMode::Tool::Fireplace;
            if (build.CurrentTool != UIBuildMode::Tool::Door && build.CurrentTool != UIBuildMode::Tool::Window &&
                !repeatFireplace) return;
            const int index = build.Selection;
            if (index < 0 || size_t(index) >= build.Current.size()) return;
            const auto& selected = *build.Current[size_t(index)];
            if (selected.GUID == placed.GUID && L->S->CanAfford(int(selected.Price)))
                build.Select(index, true);
            return;
        }
        if (!catalogPlacement) return;
        if (!L->P.Shift && !placed.CatalogAutoRepeat) return;
        int index = Selection;
        const UICatalogElement* item = nullptr;
        auto& catalog = UICatalog::Get();
        if (index >= 0 && size_t(index) < Current.size() && Current[size_t(index)]->GUID == placed.GUID) {
            item = Current[size_t(index)];
        } else if ((catalog.Type == CatalogType::Residential ||
                   (catalog.Type == CatalogType::Downtown && Category < 0))) {
            // The item can stay in hand after leaving its list.
            item = catalog.ByGUID(placed.GUID);
            index = -1;
        }
        // Affordability here is for the next copy, after payment settled.
        if (item && L->S->CanAfford(int(item->Price)) && SelectItem(item, index, false))
            L->Holder->Holding->CatalogAutoRepeat = placed.CatalogAutoRepeat;
    };
}

void UIBuyMode::Activate() {
    auto content = FSO::Content::Content::Get();
    if (!UICatalog::Get().Ready() && content) UICatalog::Get().Init(content->CacheDir.empty() ? content->SimsCompleteDir : content->CacheDir);
    HandView = false;
    DesktopQueryVisible = false;
    // The original PC starts each fresh Buy entry by function. Repeating F2
    // or clicking its active mode button toggles within that visit instead.
    RoomCategories = false;
    Category = -1;
    Subsort = -1;
    Refresh();
}

void UIBuyMode::Deactivate() {
    DesktopQueryVisible=false;
    _DesktopPressStarted=false;
    _DesktopPickupPress.reset();
    // C# Destroy: delete the object that hasn't been placed yet
    if (L->Holder->Holding) L->Holder->ClearSelected();
    Selection = -1;
    HandView = false;
}

void UIBuyMode::Refresh(bool keepPreview) {
    _DesktopPickupPress.reset();
    DesktopQueryUnaffordable=false;DesktopQueryItem=nullptr;
    if (L->Holder->Holding && (!keepPreview || L->Holder->Holding->IsBought()))
        L->Holder->ClearSelected();
    DesktopQueryVisible=false;
    auto& cat = UICatalog::Get();
    // Refresh authored destination metadata whenever the active lot changes.
    {
        auto content = FSO::Content::Content::Get();
        const auto zoning = content && content->Neighborhood ? content->Neighborhood->GetZoning((int16_t)L->S->HouseNumber) : 0;
        const auto vm = L->S->VM();
        cat.Type = CatalogTypeForLot(L->S->HouseNumber, zoning, vm ? vm->GetGlobalValue(32) : 0);
    }
    Current.clear();
    _PublicFunctions = 0;
    _ResidentialSubfilters = 0;
    const bool publicCatalog = cat.Type != CatalogType::Residential;
    if (publicCatalog) {
        RoomCategories = false;
        if (Category > 4) Category = -1;
        if (Category < 0) Subsort = -1;
    }
    if (Category >= 0) {
        if (!publicCatalog) Current = cat.ByResidentialCategory(Category, RoomCategories, _ResidentialSubfilters);
        else Current = cat.ByPublicCategory(Category);
    }
    if (!publicCatalog && Category >= 0) {
        if (Subsort < 0 && (_ResidentialSubfilters & 1u)) Subsort = 0;
        if (Subsort < 0) Current.clear();
        else Current.erase(std::remove_if(Current.begin(), Current.end(), [&](const auto* item) {
            return !MatchesResidentialSubfilter(*item, RoomCategories, Subsort);
        }), Current.end());
    } else if (publicCatalog && Category >= 0) {
        for (const auto* item : Current) _PublicFunctions |= item->FunctionFlags;
        if (Subsort < 0 || Subsort >= 8 || !(_PublicFunctions & UICatalog::FunctionBits[Subsort])) {
            // The initial function is Seating. If unavailable (for example
            // Old Town Street), wait for the player to pick an enabled tab.
            Subsort = (_PublicFunctions & UICatalog::FunctionBits[0]) ? 0 : -1;
        }
        if (Subsort >= 0) {
            const auto mask = UICatalog::FunctionBits[Subsort];
            Current.erase(std::remove_if(Current.begin(), Current.end(),
                [mask](const UICatalogElement* item) { return !(item->FunctionFlags & mask); }), Current.end());
        } else {
            Current.clear();
        }
    }
    cat.OrderDesktopTies(Current);
    Page = Category >= 0 && Subsort >= 0 && Subsort < 8
        ? _DesktopPages[Category][Subsort] : 0;
    if (!L->Desktop) _Pages = 1;
    Selection = -1;
    if (keepPreview && L->Holder->Holding) {
        const auto guid = L->Holder->Holding->GUID;
        const auto selected = std::find_if(Current.begin(), Current.end(),
            [guid](const auto* item) { return item->GUID == guid; });
        if (selected != Current.end()) Selection = int(selected - Current.begin());
    }
    cat.TrimDetails();
}

bool UIBuyMode::ViewDragScrolls() const { return L->Holder->Holding == nullptr; }

std::string UIBuyMode::CursorArt() const {
    if (L->Holder->Holding) return L->P.Held && L->Holder->Holding->Clicked?
        "Shared/cursors/SimsRotate.cur":"Shared/cursors/SimsPlace.cur";
    return "Shared/cursors/hand.cur";
}

int UIBuyMode::DesktopPageSize(const Rect& grid) {
    return 2 * std::max(1, grid.W / 45);
}

int UIBuyMode::CompactPageSize(const Rect& grid) {
    return std::max(1, grid.W / 40) * std::max(1, grid.H / 46);
}

int UIBuyMode::DrawCatalogPage(LotScreen* L, Canvas& c, const Rect& r, const std::vector<const UICatalogElement*>& items,
                               int page, int selected, const std::string& prefix, int budget) {
    // A negative presentation-only budget means there is no family purse.
    // It never becomes a VM balance; purchase permission uses CanAfford.
    auto& cat = UICatalog::Get();
#ifndef __3DS__
    if (L->Desktop) {
        const int per = DesktopPageSize(r);
        const int cols = per / 2;
        const int pages = std::max(1, ((int)items.size() + per - 1) / per);

        for (int i = 0; i < per && page * per + i < (int)items.size(); ++i) {
            const int index = page * per + i;
            const auto& e = *items[index];
            Rect cell(r.X + (i % cols) * 45, r.Y + (i / cols) * 48, 45, 45);
            const auto id = prefix + std::to_string(index);
            const auto* poolToolArt = e.PoolToolArt();
            const bool selectedItem = index == selected, afford = poolToolArt || budget < 0 || int(e.Price) <= budget;
            const auto state = L->ArtState(cell, id, selectedItem, !afford);
            auto& graphics = UIGraphics::Get();
            // These tools supply the whole button, including its original frame.
            if (!poolToolArt || !graphics.DrawButton(c, poolToolArt, state, cell)) {
                graphics.DrawButton(c, "cpanel/Catalog/ThumbTemplate.BMP", state, cell);
                const auto& d = cat.GetDetails(e);
                const Canvas* artwork = (selectedItem||(afford&&L->DesktopButtonHovered(cell))) && d.IconActive.Width ? &d.IconActive : &d.Icon;
                if (!artwork->Width || !artwork->Height) artwork = graphics.Image("cpanel/CatalogUnknown.bmp");
                if (artwork && artwork->Width && artwork->Height) {
                    const auto& icon = *artwork;
                    const float scale = std::min({1.f, 41.f/icon.Width, 41.f/icon.Height});
                    const int w = std::max(1, int(icon.Width*scale)), h = std::max(1, int(icon.Height*scale));
                    c.BlitScaled(icon.Px.data(), icon.Width, icon.Height, Rect(cell.X+(45-w)/2,cell.Y+(45-h)/2,w,h),true);
                }
            }
            L->Hit(cell,id);
            const std::string context=prefix+":"+std::to_string(page)+":"+
                std::to_string(L->Buy->Category)+":"+std::to_string(L->Buy->Subsort)+":"+
                std::to_string(L->Buy->RoomCategories)+":"+std::to_string(int(L->Build->CurrentTool));
            const std::string identity=std::to_string(e.GUID)+":"+std::to_string(int(e.Special))+":"+
                std::to_string(e.ResID)+":"+e.File;
            L->OfferDesktopHover(original::LegacyToUTF8(UIUCP::Money(int(e.Price)),1),identity,context,
                uint64_t(selected+1),cell,afford?RGBA(0,0,0):RGBA(255,0,0));
        }

        return pages;
    }
#endif
    const int cols = std::max(1, r.W / 40);
    const int per = CompactPageSize(r);
    int pages = std::max(1, ((int)items.size() + per - 1) / per);
    int x0 = r.X + (r.W - cols * 40) / 2;
    for (int i = 0; i < per; i++) {
        int idx = page * per + i;
        if (idx >= (int)items.size()) break;
        auto e = items[(size_t)idx];
        Rect cell(x0 + (i % cols) * 40, r.Y + (i / cols) * 46, 38, 44);
        bool sel = idx == selected;
        bool afford = budget<0 || (int)e->Price <= budget;
        // UICatalogItem: the TS1 thumbnail frame (cpanel\Catalog\ThumbTemplate.BMP, 4 states)
        Rect thumb(cell.X + 1, cell.Y, 36, 36);
        if (!UIGraphics::Get().DrawButton(c, "cpanel/Catalog/ThumbTemplate.BMP", sel ? ButtonState::Highlight : (afford ? ButtonState::Normal : ButtonState::Disabled), thumb)) {
            c.FillRect(thumb, RGBA(10, 14, 60));
            c.StrokeRect(thumb.X, thumb.Y, thumb.W, thumb.H, sel ? RGBA(0, 255, 255) : RGBA(80, 90, 170));
        }
        auto& d = cat.GetDetails(*e);
        if (d.Icon.Width > 0) {
            const Canvas& ic = (sel && d.IconActive.Width > 0) ? d.IconActive : d.Icon; // FIX(sims) FB1: one frame
            float sc = std::min(34.0f / ic.Width, 34.0f / ic.Height);
            if (sc > 1.0f && e->Special == UICatalogElement::SpecialType::None) sc = 1.0f;
            int w = std::max(1, (int)(ic.Width * sc)), h = std::max(1, (int)(ic.Height * sc));
            c.BlitScaled(ic.Px.data(), ic.Width, ic.Height, Rect(thumb.X + (36 - w) / 2, thumb.Y + (36 - h) / 2, w, h), true);
        } else {
            front::TextCenteredUTF8(c, FontId::Small, thumb, front::FitUTF8(FontId::Small, d.NameUTF8, 34), theme::TextDim);
        }
        if (!afford) c.Dim(thumb.X, thumb.Y, thumb.W, thumb.H, 140);
        if (sel) c.StrokeRect(thumb.X - 1, thumb.Y - 1, thumb.W + 2, thumb.H + 2, RGBA(0, 255, 255));
        char price[24]; snprintf(price, sizeof price, "\xA7%u", e->Price);
        DrawTextCentered(c, FontId::Small, Rect(cell.X - 1, cell.Y + 36, cell.W + 2, 10), price, afford ? RGBA(120, 255, 120) : RGBA(255, 90, 80));
        L->Hit(cell, prefix + std::to_string(idx));
    }
    if (items.empty()) DrawTextCentered(c, FontId::Small, r, "", theme::TextDim);
    return pages;
}


std::array<Rect, 2> UIBuyMode::DrawDesktopPages(LotScreen* L, Canvas& c, const Rect& grid, int page, int pages) {
    const int columns = DesktopPageSize(grid) / 2;
    const int rightX = grid.X + columns * 45;
    const Rect left(grid.X - 14, grid.Y + 22, 9, 49);
    const Rect right(rightX, grid.Y + 22, std::clamp(c.Width - rightX, 0, 9), 49);
    UIGraphics::Get().DrawButtonFit(c,"cpanel/Buttons/ScrollLeft.BMP",L->ArtState(left,"prev",false,page<=0),left);
    UIGraphics::Get().DrawButtonFit(c,"cpanel/Buttons/ScrollRight.BMP",L->ArtState(right,"next",false,page+1>=pages),right);
    if(page>0)L->Hit(left,"prev");
    if(page+1<pages)L->Hit(right,"next");
    return {left, right};
}

void UIBuyMode::DrawHoldToolbar(LotScreen* L, Canvas& c, const Rect& r, bool canPlace) {
    const auto& labels = front::CompactControls();
    auto& H = *L->Holder;
    c.FillRect(r, RGBA(6, 10, 60));
    int x = r.X + 4, y = r.Y + 3;
    L->DrawArtButton(c, Rect(x, y, 30, 30), "cpanel/Buttons/rotleft.bmp", 4, false, false, "<", "hold_rotl");
    L->DrawArtButton(c, Rect(x + 32, y, 30, 30), "cpanel/Buttons/rotright.bmp", 4, false, false, ">", "hold_rotr");
    // place (TS1 has no button: the click places; here a big check mark too)
    Rect pr(x + 68, y, 60, 30);
    c.FillRoundRect(pr, 6, canPlace ? RGBA(30, 140, 50) : RGBA(50, 60, 80));
    c.StrokeRoundRect(pr.X, pr.Y, pr.W, pr.H, 6, canPlace ? RGBA(150, 255, 150) : RGBA(100, 110, 140));
    bool bought = H.Holding && H.Holding->IsBought();
    front::TextCenteredUTF8(c, FontId::Bold, pr, front::FitUTF8(FontId::Bold, labels.place, pr.W-4), canPlace ? RGBA(255, 255, 255) : theme::TextDim);
    L->Hit(pr, "hold_place");
    // sell back / cancel (C# SellBack: Delete key; the TS1 hand tool's sell button)
    Rect sr(x + 132, y, 60, 30);
    c.FillRoundRect(sr, 6, bought ? RGBA(150, 40, 30) : RGBA(70, 50, 90));
    c.StrokeRoundRect(sr.X, sr.Y, sr.W, sr.H, 6, RGBA(255, 160, 140));
    front::TextCenteredUTF8(c, FontId::Bold, sr, front::FitUTF8(FontId::Bold, bought ? std::string(labels.sell) : front::FrontStrings::Get().GetUTF8(152,1,"Cancel"), sr.W-4), RGBA(255, 255, 255));
    L->Hit(sr, "hold_sell");
    Rect cr(x + 196, y, r.Right() - x - 200, 30);
    if (bought) {
        c.FillRoundRect(cr, 6, RGBA(40, 50, 110));
        front::TextCenteredUTF8(c, FontId::Small, cr, front::FrontStrings::Get().GetUTF8(152, 1, "Cancel"), theme::TextBright);
        L->Hit(cr, "hold_cancel");
    }
    // status line: name / price / error
    std::string status;
    uint32_t col = theme::TextBright;
    if (H.Holding) {
        if (H.Holding->CanPlace != VMPlacementError::Success) {
            status = original::UIString(GameText::Get().PlacementError((int)H.Holding->CanPlace));
            col = RGBA(255, 110, 90);
        } else if (bought) {
            auto obj = L->S->VM()->GetObjectById(H.Holding->MoveTarget);
            status = std::string(labels.sell) + "  " + original::LegacyToUTF8(UIUCP::Money(H.SaleValue(obj)), 1);
        } else {
            status = "A  " + std::string(labels.place) + "  " + original::LegacyToUTF8(UIUCP::Money(H.Holding->Price), 1);
        }
    }
    front::TextUTF8(c, FontId::Small, r.X + 6, r.Y + 37, front::FitUTF8(FontId::Small, status, r.W - 12), col);
    const auto cancel = front::FrontStrings::Get().GetUTF8(152, 1, "Cancel");
    const std::string shortcuts = "Y  < >     B  " + cancel + "     X  " + labels.sell;
    front::TextUTF8(c, FontId::Small, r.X + 6, r.Y + 51,
                    front::FitUTF8(FontId::Small, shortcuts, r.W - 12), RGBA(120, 130, 200));
}

static std::vector<std::string> CatalogEffects(const UICatalogElement& item) {
    std::vector<std::string> effects;
    static const char* formats[7]={"Hunger: %d","Comfort: %d","Hygiene: %d","Bladder: %d","Energy: %d","Fun: %d","Room: %d"};
    for(int i=0;i<7;++i)if(item.Ratings[i]) {
        auto line=GameText::Get().UI(160,i,formats[i],false);
        bool replaced=false;
        for(const std::string marker:{"%d","%i","%s","{0}"}) {
            const auto at=line.find(marker);
            if(at!=std::string::npos){line.replace(at,marker.size(),std::to_string(item.Ratings[i]));replaced=true;break;}
        }
        if(!replaced)line+=' '+std::to_string(item.Ratings[i]);
        effects.push_back(std::move(line));
    }
    static const char* skills[7]={"Cooking","Mechanical","Logic","Body","Creativity","Charisma","Study"};
    for(int i=0;i<7;++i)if(item.SkillFlags&(1<<i))effects.push_back(GameText::Get().UI(160,7+i,skills[i],false));
    return effects;
}

bool UIBuyMode::ScrollCompactQuery(const AppInput& input) {
    if (!_CompactQueryDrawn) {
        _CompactQueryItem = nullptr;
        _CompactQueryPicture = {};
        _CompactQueryLines.clear();
        return false;
    }
    if (!_CompactQueryLastPage || !(input.Down & (BTN_LEFT | BTN_RIGHT))) return false;
    _CompactQueryPage = std::clamp(_CompactQueryPage + int(bool(input.Down & BTN_RIGHT)) -
                                   int(bool(input.Down & BTN_LEFT)), 0, _CompactQueryLastPage);
    return true;
}

void UIBuyMode::DrawQueryPanel(LotScreen* L, Canvas& top, const UICatalogElement* e, int price, bool sell, bool unaffordable) {
    // TS1 query panel (cpanel\Backgrounds\PopupInfo.BMP is its frame): icon, name, price, description, ratings
    if (e == nullptr) return;
    auto& d = UICatalog::Get().GetDetails(*e);
#ifndef __3DS__
    if (L->Desktop) {
        odh_host::CatalogInfoContent content;
        if (e->Special == UICatalogElement::SpecialType::PoolTool) {
            content.brush_picture = e->ResID == 65535 ? odh_host::CatalogBrushPicture::Pool
                                                       : odh_host::CatalogBrushPicture::Water;
        }
        content.unaffordable=unaffordable;
        content.name=d.NameUTF8;content.description=d.DescriptionUTF8;
        content.price=original::LegacyToUTF8(UIUCP::Money(price),1);
        for (const auto& effect : CatalogEffects(*e)) {
            if (!content.effects.empty()) content.effects += '\n';
            content.effects += original::LegacyToUTF8(effect, 1);
        }
        // The current loader already splits the catalog strip. Preserve this
        // exact RGBA cell instead of applying a second strip heuristic.
        auto icon=original::Bitmap(d.Icon);
        if(icon.width&&icon.height){content.icon=&icon;content.icon_rgba=true;}
        if(const auto* thumbnail=OriginalPCUI::Get().CatalogThumbnail(e->GUID)){content.icon=thumbnail;content.icon_rgba=true;}
        const auto identity=std::to_string(e->GUID)+":"+std::to_string(int(e->Special))+":"+
            std::to_string(e->ResID)+":"+e->File+":"+std::to_string(price)+":"+std::to_string(sell);
        using Appearance=OriginalPCUI::CatalogInfoAppearance;
        auto* frontend=front::GameOptions::Get().FE;
        const auto appearance=frontend && !frontend->Settings().InterfaceEffects ? Appearance::Slide : Appearance::Fade;
        const auto r=OriginalPCUI::Get().DrawCatalogInfo(top,content,identity,L->Time,appearance);
        L->Buy->DesktopQueryRect=Rect(r.x,r.y,r.width,r.height);
        return;
    }
#endif
    auto& buy = *L->Buy;
    buy._CompactQueryDrawn = true;
    if (buy._CompactQueryItem != e || buy._CompactQuerySale != sell) {
        buy._CompactQueryPicture = {};
        if (e->Special == UICatalogElement::SpecialType::PoolTool) {
            front::ResGraphics::Get().Load(e->ResID == 65535 ? "CPanel/Build/PopupPool.BMP" :
                                           "CPanel/HDBuild/PopupWaterTool.bmp", buy._CompactQueryPicture);
        } else if (e->GUID) {
            auto prepared = original::BuildCatalogSelectionPicture(e->GUID, true);
            if (prepared.status == odh_host::CatalogObjectThumbnailStatus::ready) {
                auto& picture = buy._CompactQueryPicture;
                picture.Resize(prepared.image.width,prepared.image.height);
                for (size_t i = 0; i < picture.Px.size(); ++i) {
                    const auto& pixel = prepared.image.pixels[i];
                    picture.Px[i] = RGBA(pixel[0],pixel[1],pixel[2],pixel[3]);
                }
            }
        }
        buy._CompactQueryItem = e;
        buy._CompactQuerySale = sell;
        buy._CompactQueryPage = 0;
        buy._CompactQueryTextWidth = 0;
    }
    constexpr auto bodySize = front::TS1Size::S10;
    constexpr int linesPerPage = 4;
    const int lineHeight = front::TextH(bodySize) + 1;
    const int panelHeight = 39 + linesPerPage * lineHeight;
    const Rect p(4, L->CursorY > top.Height * 5 / 8 ? 4 : top.Height - panelHeight - 4,
                 top.Width - 8, panelHeight);
    top.FillRoundRect(p, 6, RGBA(8, 12, 70, 235));
    top.StrokeRoundRect(p.X, p.Y, p.W, p.H, 6,
        unaffordable ? RGBA(230, 75, 65) : RGBA(140, 150, 230));
    int tx = p.X + 6;
    const auto& icon = buy._CompactQueryPicture.Width ? buy._CompactQueryPicture : d.Icon;
    if (icon.Width > 0 && icon.Height > 0) {
        top.FillRect(p.X + 5, p.Y + 5, 40, 40, RGBA(0, 0, 30));
        const float scale = std::min({36.f / icon.Width, 36.f / icon.Height,
            e->Special == UICatalogElement::SpecialType::None ? 1.f : 36.f});
        const int width = std::max(1, int(icon.Width * scale));
        const int height = std::max(1, int(icon.Height * scale));
        top.BlitScaled(icon.Px.data(), icon.Width, icon.Height,
                       Rect(p.X + 5 + (40 - width) / 2, p.Y + 5 + (40 - height) / 2, width, height), true);
        tx = p.X + 50;
    }
    const int width = p.Right() - tx - 6;
    const auto heading = d.NameUTF8 + "   " + (sell ? "Sells for " : "") + original::LegacyToUTF8(UIUCP::Money(price), 1);
    front::TextUTF8(top, front::TS1Size::S12, tx, p.Y + 3,
                    front::FitUTF8(front::TS1Size::S12, heading, width), theme::TextYellow);
    auto& lines = buy._CompactQueryLines;
    const auto language = original::TextLanguage();
    if (buy._CompactQueryTextWidth != width || buy._CompactQueryLanguage != language) {
        buy._CompactQueryTextWidth = width;
        buy._CompactQueryLanguage = language;
        lines = front::WrapUTF8(bodySize, d.DescriptionUTF8, width);
        buy._CompactQueryDescriptionLines = int(lines.size());
        for (const auto& effect : CatalogEffects(*e)) {
            auto wrapped = front::WrapUTF8(bodySize, original::LegacyToUTF8(effect), width);
            for (auto& line : wrapped) lines.push_back(std::move(line));
        }
    }
    buy._CompactQueryLastPage = lines.empty() ? 0 : (int(lines.size()) - 1) / linesPerPage;
    buy._CompactQueryPage = std::clamp(buy._CompactQueryPage, 0, buy._CompactQueryLastPage);
    const int first = buy._CompactQueryPage * linesPerPage;
    for (int row = 0; row < linesPerPage && first + row < int(lines.size()); ++row) {
        const auto color = first + row < buy._CompactQueryDescriptionLines ? theme::TextBright : RGBA(160, 255, 170);
        front::TextUTF8(top, bodySize, tx, p.Y + 21 + row * lineHeight, lines[size_t(first + row)], color);
    }
    if (buy._CompactQueryLastPage) {
        const auto indicator = "</>   " + std::to_string(buy._CompactQueryPage + 1) + " / " +
                               std::to_string(buy._CompactQueryLastPage + 1);
        front::TextUTF8(top, front::TS1Size::S9, tx, p.Bottom() - 15, indicator, theme::TextYellow);
    }
}

bool UIBuyMode::DrawDesktopHeldSalePanel(LotScreen* L, Canvas& canvas, const Rect& panel, bool build) {
    const auto& held = L->Holder->Holding;
    if (!held || !held->IsBought() || held->IsSim) return false;

    auto* placed = L->S->VM()->GetObjectById(held->MoveTarget);
    const bool canSell = held->CanDelete && placed && !placed->Dead;
    const int refund = canSell ? L->Holder->SaleValue(placed) : 0;
    auto& catalog = UICatalog::Get();
    const auto* item = catalog.ByGUID(held->GUID);
    const auto* details = item ? &catalog.GetDetails(*item) : nullptr;
    const int action = !canSell ? 2 : refund > 0 ? 1 : 0;
    const char* fallback[] = {"Click here to discard %.", "Click here to sell % for $.", "% can't be sold."};
    const auto pattern = GameText::Get().UI(136, (build ? 3 : 0) + action, fallback[action], false);
    const std::string name = details && !details->Name.empty() ? details->Name : "Object";
    const auto price = UIUCP::Money(refund);
    std::string message;
    for (char ch : pattern) {
        if (ch == '%') message += name;
        else if (ch == '$') message += price;
        else message += ch;
    }
    if (canSell) L->Hit(panel, "hold_sell");

    const Rect imageArea(panel.X + 20, panel.Y + 8, 128, panel.H - 16);
#ifndef __3DS__
    if (const auto* icon = OriginalPCUI::Get().CatalogThumbnail(held->GUID)) {
        const double scale = std::min({1.0, double(imageArea.W) / icon->width, double(imageArea.H) / icon->height});
        const int width = std::max(1, int(icon->width * scale)), height = std::max(1, int(icon->height * scale));
        const Rect target(imageArea.X + (imageArea.W - width) / 2, imageArea.Y + (imageArea.H - height) / 2,
                          width, height);
        static odh::RasterFrame scratch;
        original::Raster(canvas, scratch, target);
        odh::blit_rgba_bitmap(scratch, *icon, {target.X, target.Y, target.W, target.H});
        original::Copy(scratch, canvas, target);
    } else
#endif
    if (details && details->Icon.Width > 0 && details->Icon.Height > 0) {
        const auto& icon = details->Icon;
        const double scale = std::min({1.0, double(imageArea.W) / icon.Width, double(imageArea.H) / icon.Height});
        const int width = std::max(1, int(icon.Width * scale)), height = std::max(1, int(icon.Height * scale));
        canvas.BlitScaled(icon.Px.data(), icon.Width, icon.Height,
            Rect(imageArea.X + (imageArea.W - width) / 2, imageArea.Y + (imageArea.H - height) / 2,
                 width, height), true);
    }
    const int x = panel.X + 178;
    int y = panel.Y + 14;
    constexpr auto size = front::TS1Size::S10;
    for (const auto& line : front::Wrap(size, message, panel.Right() - x - 12)) {
        if (y + front::TextH(size) > panel.Bottom()) break;
        front::Text(canvas, size, x, y, line, theme::TextBright);
        y += front::TextH(size);
    }
    return true;
}

void UIBuyMode::Draw(Canvas& c, const Rect& a) {
    const auto* publicArt = GetPublicCatalogArt(UICatalog::Get().Type);
    if (L->Desktop) {
        if (DrawDesktopHeldSalePanel(L, c, a, false)) return;
        // PC catalog observations in tools/buy_mode_view.cpp: original frames, two rows, no price labels.
        auto drawCategory = [&](const Rect& rect, const std::string& art, const std::string& id,
                                std::string label, bool selected = false, bool disabled = false,
                                bool textFallback = false) {
            const auto state = L->ArtState(rect, id, selected, disabled);
            if (!UIGraphics::Get().DrawButtonFit(c, "cpanel/Catalog/" + art, state, rect) && textFallback) {
                const auto background = !disabled && state != ButtonState::Normal
                    ? theme::ButtonHi : theme::ButtonBg;
                c.FillRoundRect(rect, 4, background);
                DrawTextCentered(c, FontId::Small, rect, Ellipsize(FontId::Small, label, rect.W - 5),
                    disabled ? theme::TextDim : theme::TextBright);
            }
            L->Hit(rect, id); // An empty filter can still dismiss a held object.
#ifndef __3DS__
            label=original::LegacyToUTF8(label);
#endif
            L->OfferDesktopHover(label, "buy-category:" + id,
                "buy-categories:" + std::to_string(RoomCategories) + ":" + std::to_string(Category),
                uint64_t(Subsort + 1), rect);
        };
        if (publicArt && Category >= 0) {
            drawCategory(Rect(a.X + 1, a.Y + 36, 32, 26), std::string("BackButtons/") + publicArt->Back[Category],
                "catalog_back", GameText::Get().UI(210, 0, "Back"));
            const std::string functionPrefix = publicArt->FunctionPrefix();
            for (int i = 0; i < 8; ++i) {
                const Rect rect(a.X + 36 + (i % 4) * 31, a.Y + 4 + (i / 4) * 43, 30, 38);
                const char* iconName = i == 7 ? "Misc" : FunctionNames[i];
                drawCategory(rect, functionPrefix + iconName + ".bmp", "sub" + std::to_string(i),
                    GameText::Get().UI(150, 8 + i, FunctionNames[i]), Subsort == i,
                    !(_PublicFunctions & UICatalog::FunctionBits[i]));
            }
        } else if (publicArt) {
            for (int i = 0; i < 5; ++i) {
                const Rect rect(a.X + 10 + std::min(i, 3) * 31, a.Y + (i == 4 ? 47 : 4), 30, 38);
                drawCategory(rect, publicArt->Category[i], "cat" + std::to_string(i),
                    GameText::Get().UI(150, publicArt->Tooltips[i], ""));
            }
        } else if (Category >= 0) {
            auto& text = GameText::Get();
            constexpr const char* roomBack[] = {"BackRLiving.bmp", "BackRDining.bmp", "BackRBedroom.bmp", "BackRStudy.bmp",
                "BackRKitchen.bmp", "BackRBathroom.bmp", "BackROutside.bmp", "BackRMisc.bmp"};
            constexpr const char* functionBack[] = {"BackFSeating.bmp", "BackFSurfaces.bmp", "BackFDecorative.bmp", "BackFElectronics.bmp",
                "BackFAppliances.bmp", "BackFPlumbing.bmp", "BackFLighting.bmp", "BackFMisc.bmp"};
            drawCategory(Rect(a.X + 1, a.Y + 36, 33, 26),
                std::string("BackButtons/") + (RoomCategories ? roomBack : functionBack)[Category],
                "catalog_back", text.UI(210, 0, "Back"), false, false, true);
            for (int i = 0; i < 8; ++i) {
                const bool enabled = (_ResidentialSubfilters & (1u << i)) != 0;
                if (!RoomCategories && (i == 4 || i == 5) && Category != 7) continue;
                const Rect rect(a.X + 38 + (i % 4) * 36, a.Y + 7 + (i / 4) * 42, 34, 36);
                drawCategory(rect, ResidentialFilterArt(RoomCategories, Category, i), "sub" + std::to_string(i),
                    ResidentialFilterLabel(RoomCategories, Category, i), Subsort == i, !enabled, true);
            }
        } else {
            for (int i = 0; i < 8; ++i) {
                const Rect rect(a.X + 10 + (i % 4) * 31, a.Y + 4 + (i / 4) * 43, 30, 38);
                drawCategory(rect, RoomCategories ? RoomArt[i] : FunctionArt[i], "cat" + std::to_string(i),
                    GameText::Get().UI(150, RoomCategories ? i : 8 + i,
                        RoomCategories ? RoomNames[i] : FunctionNames[i]), Category == i);
            }
        }
        // Leave room for the category controls and both page arrows.
        // At 800 pixels this gives the PC Buy catalog two rows of eight items.
        constexpr int categoryWidth = 196;
        constexpr int rightMargin = 20;
        _GridRect = Rect(a.X + categoryWidth, a.Y + 3, std::max(45, a.W - categoryWidth - rightMargin), 93);
        const int cells = DesktopPageSize(_GridRect);
        Page = std::min(Page, Current.empty() ? 0 : int(Current.size() - 1) / cells);
        _Pages=DrawCatalogPage(L,c,_GridRect,Current,Page,Selection,"item",L->S->HasFamilyBudget()?L->S->Budget():-1);
        DrawDesktopPages(L,c,_GridRect,Page,_Pages);
        return;
    }
    L->DrawPanelFrame(c, a);
    auto& H = *L->Holder;
    auto& gt = GameText::Get();
    if (H.Holding || HandView) {
        L->DrawTouchView(c, Rect(a.X + 1, a.Y + 1, a.W - 2, 162));
        if (H.Holding) DrawHoldToolbar(L, c, Rect(a.X, a.Y + 166, a.W, a.H - 166), H.Holding->CanPlace == VMPlacementError::Success);
        else {
            c.FillRect(a.X, a.Y + 166, a.W, a.H - 166, RGBA(6, 10, 60));
            L->DrawArtButton(c, Rect(a.X + 4, a.Y + 170, 40, 34), "cpanel/Buttons/toolBtnHand.bmp", 4, true, false, "Hand", "hand");
            front::TextUTF8(c, FontId::Bold, a.X + 50, a.Y + 172, gt.UIUTF8(139, 11, "Hand Tool"), RGBA(255, 230, 120));
            front::TextUTF8(c, FontId::Small, a.X + 50, a.Y + 188, std::string("A  ") + front::CompactControls().select, theme::Text);
            Rect back(a.Right() - 80, a.Y + 208, 74, 26);
            c.FillRoundRect(back, 6, theme::ButtonBg);
            front::TextCenteredUTF8(c, FontId::Bold, back, gt.UIUTF8(138,11,"Buy Mode"), theme::TextBright);
            L->Hit(back, "catalog");
        }
        return;
    }
    const auto& labels = front::CompactControls();
    const int yFilters = a.Y + 35;
    if (publicArt) {
        // Public lots keep their own categories even on the compact touch panel.
        const int categoryWidth = (a.W - 4) / 5;
        for (int i = 0; i < 5; ++i) {
            const Rect button(a.X + 2 + i * categoryWidth, a.Y + 2, categoryWidth - 1, 31);
            L->DrawArtButton(c, button, std::string("cpanel/Catalog/") + publicArt->Category[i], 4,
                Category == i, false, gt.UI(150, publicArt->Tooltips[i], "Category"), "cat" + std::to_string(i));
        }
        if (Category >= 0) {
            const int width = (a.W - 50) / 8;
            const auto prefix = "cpanel/Catalog/" + publicArt->FunctionPrefix();
            for (int i = 0; i < 8; ++i) {
                const Rect button(a.X + 2 + i * width, yFilters, width - 2, 18);
                L->DrawArtButton(c, button, prefix + (i == 7 ? "Misc" : FunctionNames[i]) + ".bmp", 4,
                    Subsort == i, !(_PublicFunctions & UICatalog::FunctionBits[i]),
                    gt.UI(150, 8 + i, FunctionNames[i]), "sub" + std::to_string(i));
            }
        }
    } else {
        // ---- residential category row: sort toggle + 8 categories
        Rect tog1(a.X + 3, a.Y + 2, 28, 15), tog2(a.X + 3, a.Y + 18, 28, 15);
        c.FillRoundRect(tog1, 3, !RoomCategories ? RGBA(30, 60, 160) : RGBA(14, 22, 90));
        c.FillRoundRect(tog2, 3, RoomCategories ? RGBA(30, 60, 160) : RGBA(14, 22, 90));
        front::TextCenteredUTF8(c, FontId::Small, tog1, front::FitUTF8(FontId::Small, labels.function, 26), !RoomCategories ? RGBA(0, 255, 255) : theme::Text);
        front::TextCenteredUTF8(c, FontId::Small, tog2, front::FitUTF8(FontId::Small, labels.room, 26), RoomCategories ? RGBA(0, 255, 255) : theme::Text);
        L->Hit(tog1, "sort_function"); L->Hit(tog2, "sort_room");
        int cw = (a.W - 36) / 8;
        for (int i = 0; i < 8; i++) {
            Rect br(a.X + 34 + i * cw, a.Y + 2, cw - 1, 31);
            std::string art = std::string("cpanel/Catalog/") + (RoomCategories ? RoomArt[i] : FunctionArt[i]);
            bool sel = Category == i;
            if (sel) c.FillRoundRect(br, 4, RGBA(30, 60, 160));
            if (!UIGraphics::Get().DrawButtonFit(c, art, sel ? ButtonState::Highlight : ButtonState::Normal, br))
                front::TextCenteredUTF8(c, FontId::Small, br, front::FitUTF8(FontId::Small, gt.UIUTF8(150, RoomCategories ? i : 8 + i, RoomCategories ? RoomNames[i] : FunctionNames[i]), br.W), sel ? RGBA(0, 255, 255) : theme::Text);
            L->Hit(br, "cat" + std::to_string(i));
        }
        if (Category >= 0) {
            const int width = (a.W - 50) / 8;
            for (int i = 0; i < 8; ++i) {
                if (!RoomCategories && (i == 4 || i == 5) && Category != 7) continue;
                const Rect button(a.X + 2 + i * width, yFilters, width - 2, 18);
                L->DrawArtButton(c, button, "cpanel/Catalog/" + ResidentialFilterArt(RoomCategories, Category, i),
                    4, Subsort == i, !(_ResidentialSubfilters & (1u << i)),
                    ResidentialFilterLabel(RoomCategories, Category, i), "sub" + std::to_string(i));
            }
        }
    }
    L->DrawArtButton(c, Rect(a.Right() - 44, yFilters - 1, 42, 20), "cpanel/Buttons/toolBtnHand.bmp", 4, false, false, "Hand", "hand");
    // ---- catalogue page (prev/next arrows: cpanel\Buttons\ScrollLeftBuy.BMP / ScrollRight.BMP)
    Rect grid(a.X + 14, yFilters + 21, a.W - 28, 46 * 3);
    _GridRect = grid;
    if (Category < 0) {
        front::TextCenteredUTF8(c, FontId::Bold, Rect(grid.X, grid.Y + 40, grid.W, 16), labels.select, theme::Text);
        if(L->S->HasFamilyBudget())
            DrawTextCentered(c, FontId::Small, Rect(grid.X, grid.Y + 60, grid.W, 14), UIUCP::Money(L->S->Budget()), RGBA(120, 255, 120));
    } else {
        const int cells = CompactPageSize(grid);
        Page = std::min(Page, Current.empty() ? 0 : int(Current.size() - 1) / cells);
        _Pages = DrawCatalogPage(L, c, grid, Current, Page, Selection, "item", L->S->HasFamilyBudget()?L->S->Budget():-1);
        bool prev = Page > 0, next = Page + 1 < _Pages;
        Rect pl(a.X + 1, grid.Y, 12, grid.H), pr(a.Right() - 13, grid.Y, 12, grid.H);
        if (!UIGraphics::Get().DrawButtonFit(c, "cpanel/Buttons/ScrollLeftBuy.BMP", prev ? ButtonState::Normal : ButtonState::Disabled, pl))
            c.FillTriangle(pl.X + 2, pl.Y + pl.H / 2, pl.Right() - 2, pl.Y + pl.H / 2 - 8, pl.Right() - 2, pl.Y + pl.H / 2 + 8, prev ? RGBA(0, 255, 255) : RGBA(50, 60, 100));
        if (!UIGraphics::Get().DrawButtonFit(c, "cpanel/Buttons/ScrollRight.BMP", next ? ButtonState::Normal : ButtonState::Disabled, pr))
            c.FillTriangle(pr.Right() - 2, pr.Y + pr.H / 2, pr.X + 2, pr.Y + pr.H / 2 - 8, pr.X + 2, pr.Y + pr.H / 2 + 8, next ? RGBA(0, 255, 255) : RGBA(50, 60, 100));
        if (prev) L->Hit(pl, "prev");
        if (next) L->Hit(pr, "next");
    }
    // ---- info line
    int iy = grid.Bottom() + 2;
    c.FillRect(a.X + 1, iy, a.W - 2, a.Bottom() - iy - 1, RGBA(4, 8, 50));
    std::string head;
    if (publicArt) {
        head = Category < 0 ? gt.UIUTF8(138,11,"Buy Mode") : gt.UIUTF8(150, publicArt->Tooltips[Category], "Buy catalog");
        if (Category >= 0 && Subsort >= 0)
            head += " / " + gt.UIUTF8(150, 8 + Subsort, FunctionNames[Subsort]);
    } else {
        head = Category < 0 ? std::string(RoomCategories ? labels.room : labels.function)
            : (RoomCategories ? gt.UIUTF8(150, Category, RoomNames[Category]) : gt.UIUTF8(150, 8 + Category, FunctionNames[Category]));
    }
    char pg[32]; snprintf(pg, sizeof pg, "%d/%d", Page + 1, _Pages);
    front::TextUTF8(c, FontId::Bold, a.X + 6, iy + 2,
        front::FitUTF8(FontId::Bold, head, a.W - 18 - (Category >= 0 ? TextWidth(FontId::Small, pg) : 0)),
        RGBA(255, 230, 120));
    if (Category >= 0) DrawText(c, FontId::Small, a.Right() - 8 - TextWidth(FontId::Small, pg), iy + 3, pg, theme::TextDim);
    if (Category >= 0) front::TextUTF8(c, FontId::Small, a.X + 6, iy + 17, std::to_string(Current.size()), theme::Text);
}

bool UIBuyMode::Select(int index) {
    if (index < 0 || index >= (int)Current.size()) return false;
    return SelectItem(Current[size_t(index)], index, true);
}

bool UIBuyMode::SelectItem(const UICatalogElement* item, int index, bool describe) {
    _DesktopPickupPress.reset();
    if (!L->S->CanAfford((int)item->Price)) {
        PlayUISound(UISounds::Error); // FIX(sims) SND: C# Catalog_OnSelectionChange
        // A rejected purchase still opens the item information. No preview
        // object enters the lot or the holder until the family can pay.
        if (L->Holder->Holding) L->Holder->ClearSelected();
        Selection = index;
        DesktopQueryItem = item;
        DesktopQueryVisible = DesktopQueryUnaffordable = true;
#ifndef __3DS__
        if (L->Desktop) {
            const auto diagnostic=OriginalPCUI::Get().PrepareCatalogThumbnail(item->GUID);
            if(L->Log&&!diagnostic.empty())*L->Log+="catalog thumbnail: "+diagnostic+"\n";
        }
#endif
        _DesktopPressStarted = _TapPlaceArmed = false;
        return false;
    }
    auto vm = L->S->VM();
    // The classic catalog starts ordinary furniture facing west. Selecting
    // the same item remembers its last successful placement, even after Escape.
    const bool classicFacing = vm->TS1 && item->BuildModeType == 0;
    const auto facing = !classicFacing ? Direction::NORTH :
        (_PlacementDirectionGUID == item->GUID ? _PlacementDirection : Direction::WEST);
    auto group = vm->Context->CreateObjectInstance(item->GUID, LotTilePos::OUT_OF_WORLD, facing, true, true);
    if (group == nullptr || group->Objects.empty()) { if (L->Log) *L->Log += "buy: could not create object\n"; return false; }
    _PlacementDirectionGUID = classicFacing ? item->GUID : 0;
    _PlacementDirection = facing;
    L->Holder->SetSelected(group, (int)item->Price, item->GUID);
    if (L->Holder->Holding && vm->TS1 && vm->GetGlobalValue(26) == 0) {
        const auto* object = group->BaseObject();
        const auto* definition = object->MasterDefinition ? object->MasterDefinition : object->Object->OBJ;
        L->Holder->Holding->CatalogAutoRepeat = definition->TS1CatalogAutoRepeat();
    }
    Selection = index;
    DesktopQueryVisible = describe;
    DesktopQueryUnaffordable=false;DesktopQueryItem=item;
#ifndef __3DS__
    if(L->Desktop && DesktopQueryVisible){const auto diagnostic=OriginalPCUI::Get().PrepareCatalogThumbnail(item->GUID);if(L->Log&&!diagnostic.empty())*L->Log+="catalog thumbnail: "+diagnostic+"\n";}
#endif
    _TapPlaceArmed = false; _LastTileX = _LastTileY = -9999;
    // start where the cursor is (centre of the view if it was never moved)
    L->Holder->Update(L->CursorX, L->CursorY, false);
    if (L->Log) *L->Log += "holding " + UICatalog::Get().GetDetails(*item).Name + "\n";
    return true;
}

bool UIBuyMode::Tap(const std::string& id) {
    auto& H = *L->Holder;
    const auto catalogType = UICatalog::Get().Type;
    const bool publicCatalog = catalogType != CatalogType::Residential;
    const bool keepResidentialPreview = !publicCatalog;
    const bool downtown = catalogType == CatalogType::Downtown;
    const bool repeatedPointerClick = id == "active_buy_pointer";
    if (repeatedPointerClick) ResetDesktopPages();
    if (publicCatalog && repeatedPointerClick) {
        if (downtown && Category >= 0) {
            Category = -1;
            Subsort = -1;
            Refresh(true);
        }
        return true;
    }
    if (publicCatalog && (id == "catalog_back" || id == "sort_function" || id == "sort_room")) {
        // F2 and Back return to the destination's categories without
        // switching to residential room sort.
        if (Category >= 0) { Category = -1; Subsort = -1; Refresh(); }
        else if (downtown && id != "catalog_back" && H.Holding) H.ClearSelected();
        return true;
    }
    if (repeatedPointerClick || id == "sort_function" || id == "sort_room") {
        const bool room = repeatedPointerClick ? !RoomCategories : id == "sort_room";
        if (room != RoomCategories) {
            RoomCategories = room;
            Category = -1;
            Subsort = -1;
            Refresh(keepResidentialPreview && repeatedPointerClick);
        }
        return true;
    }
    if (id == "catalog_back") {
        if (Category >= 0) {
            Category = -1;
            Subsort = -1;
            Refresh(keepResidentialPreview && !RoomCategories);
        }
        return true;
    }
    if (id == "catalog") { HandView = false; return true; }
    if (id.rfind("cat", 0) == 0) {
        const int category = atoi(id.c_str() + 3);
        if (category < 0 || category >= (publicCatalog ? 5 : 8)) return false;
        Category = category;
        Subsort = -1;
        Refresh(keepResidentialPreview && RoomCategories);
        return true;
    }
    if (id.rfind("sub", 0) == 0) {
        const int function = atoi(id.c_str() + 3);
        if (Category < 0 || function < 0 || function >= 8 || Subsort == function) return true;
        const bool enabled = publicCatalog
            ? (_PublicFunctions & UICatalog::FunctionBits[function]) != 0
            : (_ResidentialSubfilters & (1u << function)) != 0;
        if (enabled) {
            if (Subsort >= 0) _DesktopPages[Category][Subsort] = Page;
            Subsort = function;
            Refresh();
        } else if (L->Desktop) {
            if (H.Holding) H.ClearSelected();
            Selection = -1;
            DesktopQueryVisible = false;
        }
        return true;
    }
    if (id == "prev" || id == "next") {
        const int target = Page + (id == "prev" ? -1 : 1);
        if (target >= 0 && target < _Pages) {
            // The original commits the outgoing page before advancing the arrow.
            if (Category >= 0 && Subsort >= 0)
                _DesktopPages[Category][Subsort] = Page;
            Page = target;
            DesktopQueryVisible = false;
        }
        UICatalog::Get().TrimDetails();
        return true;
    }
    if (id.rfind("item", 0) == 0) { Select(atoi(id.c_str() + 4)); return true; }
    if (id == "hand") {
        HandView = !HandView;
        return true;
    }
    if (id == "hold_rotl") { H.Rotate(-1); return true; }
    if (id == "hold_rotr") { H.Rotate(+1); return true; }
    if (id == "hold_place") {
        if (!H.PutDown()) {
            if (!H.Holding)
                L->ShowTopTip(GameText::Get().PlacementError((int)H.LastError), L->CursorX, L->CursorY - 30, RGBA(170, 0, 0));
        }
        else {
            if (!H.Holding) Selection = -1;
            if (L->Log) *L->Log += "placed\n";
        }
        return true;
    }
    if (id == "hold_sell") { H.SellBack(); Selection = -1; return true; }
    if (id == "hold_cancel") { H.ClearSelected(); Selection = -1; return true; }
    return false;
}

bool UIBuyMode::Buttons(const AppInput& in) {
    auto& H = *L->Holder;
    if (L->Desktop) {
        if (in.MouseRightDown || (in.Down & BTN_B)) {
            _DesktopPickupPress.reset();
            _DesktopPressStarted = false;
            DesktopQueryVisible=false;
            // A new catalog preview stays in hand during the Buy camera drag.
            // Escape still cancels it, as does changing catalog category.
            if(H.Holding && (!in.MouseRightDown || L->CurrentMode!=LotScreen::Mode::Buy || H.Holding->IsBought())) {
                H.ClearSelected(); Selection=-1; return true;
            }
        }
        if(H.Holding) {
            if(in.DesktopRotateLeft)H.Rotate(-1);
            if(in.DesktopRotateRight)H.Rotate(1);
            if(in.DesktopDelete) { H.SellBack();Selection=-1;DesktopQueryVisible=false; }
        }
        return false;
    }
    if (H.Holding) {
        if (in.Down & BTN_Y) H.Rotate(+1);
        if (in.Down & BTN_X) { H.SellBack(); Selection = -1; }
        if (in.Down & BTN_B) { H.ClearSelected(); Selection = -1; return true; } // C#: Escape
        return false;
    }
    if (in.Down & BTN_B) {
        if (DesktopQueryVisible && DesktopQueryUnaffordable) {
            DesktopQueryVisible = false;
            Selection = -1;
            return true;
        }
        if (HandView) return Tap("catalog");
        if (Category >= 0) return Tap("catalog_back");
    }
    if (!HandView) {
        if ((in.Down & BTN_RIGHT) && Page + 1 < _Pages) Tap("next");
        if ((in.Down & BTN_LEFT) && Page > 0) Tap("prev");
    }
    return false;
}

void UIBuyMode::PointerUpdate() {
    auto& P = L->P;
    auto& H = *L->Holder;
    if (L->Desktop && (L->CurrentMode == LotScreen::Mode::Buy ||
        (L->CurrentMode == LotScreen::Mode::Build &&
         (L->Build->CurrentTool == UIBuildMode::Tool::Door || L->Build->CurrentTool == UIBuildMode::Tool::Window))))
        H.SetCatalogPreviewOverPanel(!P.Active);
    if (!P.Active) {
        if (L->Desktop) {
            _DesktopPressStarted = false;
            if (_DesktopPickupPress) H.ClearSelected();
            _DesktopPickupPress.reset();
            H.CancelPointerGesture();
        }
        return;
    }
    if (P.Down) DesktopQueryVisible=false;
    if (H.Holding) {
        if (P.FromTouch) {
            // ADDED(sims): the stylus is the hover; a second tap on the ghost's tile is the click
            auto tile = L->S->World()->State.WorldSpace.GetTileAtPosWithScroll(L->S->ScenePoint(P.X, P.Y));
            int tx = (int)std::floor(tile.X + H.Holding->TilePosOffset.X), ty = (int)std::floor(tile.Y + H.Holding->TilePosOffset.Y);
            if (P.Down) _TapPlaceArmed = (tx == _LastTileX && ty == _LastTileY);
            if (P.Held || P.Down) {
                if (tx != _LastTileX || ty != _LastTileY) { if (!P.Down) _TapPlaceArmed = false; }
                H.Update(P.X, P.Y, false);
            }
            if (P.Up) {
                if (_TapPlaceArmed && tx == _LastTileX && ty == _LastTileY) Tap("hold_place");
                _LastTileX = tx; _LastTileY = ty;
                _TapPlaceArmed = false;
            }
        } else {
            const auto release = [&] {
                H.MouseUp(P.X, P.Y);
                if (!H.Holding) Selection = -1;
            };
            if (_DesktopPickupPress) {
                auto& press = *_DesktopPickupPress;
                // The first press picks up the item. A drag from that press
                // turns it in place, while a short click leaves it in hand.
                if (!P.Down && (P.Held || P.Up)) {
                    if (!press.Rotating && UIObjectHolder::IsRotationDrag(P.X - press.X, P.Y - press.Y)) {
                        press.Rotating = true;
                        DesktopQueryVisible = false;
                    }
                    if (press.Rotating) {
                        const bool previewUntilRelease = L->CurrentMode == LotScreen::Mode::Build;
                        H.RotatePlacedDuringDrag(P.X - press.X, P.Y - press.Y, previewUntilRelease);
                        if (H.ShowTooltip)
                            L->ShowTopTip(GameText::Get().PlacementError((int)H.LastError), P.X, P.Y - 30, RGBA(170,0,0));
                        if (P.Up || !H.Holding) {
                            _DesktopPickupPress.reset();
                            if (P.Up) H.CommitPlacedDragRotation(previewUntilRelease);
                            Selection = -1;
                        }
                        return;
                    }
                    if (!P.Up) return;
                }
                if (press.Rotating) H.ClearSelected();
                _DesktopPickupPress.reset();
                H.CancelPointerGesture();
                if (!H.Holding) return;
            }
            // cursor + A = the mouse (C# MouseDown / Update / MouseUp: hold A and move to rotate)
            if (P.Down) { H.MouseDown(P.X, P.Y); _DesktopPressStarted=true; }
            H.Update(P.X, P.Y, P.Held && (!L->Desktop || _DesktopPressStarted));
            if (P.Up && (!L->Desktop || _DesktopPressStarted)) {
                _DesktopPressStarted=false;
                release();
            }
        }
        return;
    }
    _DesktopPickupPress.reset();
    if (P.Click) {
        // hand tool: pick up what is under the pointer (move / sell)
        if (H.PickUpAt(P.X, P.Y)) {
            auto tile = L->S->World()->State.WorldSpace.GetTileAtPosWithScroll(L->S->ScenePoint(P.X, P.Y));
            _LastTileX = (int)std::floor(tile.X + H.Holding->TilePosOffset.X); _LastTileY = (int)std::floor(tile.Y + H.Holding->TilePosOffset.Y);
            H.Update(P.X, P.Y, false);
            if (L->Desktop && !H.Holding->IsSim)
                _DesktopPickupPress = DesktopPickupPress{P.X, P.Y};
            DesktopQueryVisible=false;
            DesktopQueryUnaffordable=false;DesktopQueryItem=nullptr;
#ifndef __3DS__
            if(L->Desktop){const auto diagnostic=OriginalPCUI::Get().PrepareCatalogThumbnail(H.Holding->GUID);if(L->Log&&!diagnostic.empty())*L->Log+="catalog thumbnail: "+diagnostic+"\n";}
#endif
            if (L->Log) *L->Log += "picked up object\n";
        } else if (H.ShowTooltip) {
            L->ShowTopTip(GameText::Get().PlacementError((int)H.LastError), P.X, P.Y - 30, RGBA(170, 0, 0));
            H.ShowTooltip = false;
        }
    }
}

void UIBuyMode::DrawTop(Canvas& top) {
    auto& H = *L->Holder;
    if (DesktopQueryVisible && DesktopQueryUnaffordable && DesktopQueryItem && !H.Holding)
        DrawQueryPanel(L,top,DesktopQueryItem,int(DesktopQueryItem->Price),false,!L->S->CanAfford(int(DesktopQueryItem->Price)));
    if (H.Holding) {
        auto e = UICatalog::Get().ByGUID(H.Holding->GUID);
        bool sell = H.Holding->IsBought();
        int price = sell ? H.SaleValue(L->S->VM()->GetObjectById(H.Holding->MoveTarget)) : H.Holding->Price;
        if (DesktopQueryVisible) DrawQueryPanel(L, top, e, price, sell);
        const bool upperStoryPlant = !sell && L->CurrentMode == LotScreen::Mode::Build &&
                                     L->Build->CurrentTool == UIBuildMode::Tool::Plant &&
                                     L->S->World()->State.Level() > 1;
        // The plant tool explains a rejected upper-story position during the press.
        auto error = H.Holding->CanPlace;
        if (upperStoryPlant && error != VMPlacementError::Success)
            error = VMPlacementError::MustBeOnFirstLevel;
        const bool unsupported = error == VMPlacementError::HeightNotAllowed;
        const bool pressing = (L->P.FromTouch || _DesktopPressStarted) && (L->P.Down || L->P.Held) && !L->P.Up;
        const bool collision = error == VMPlacementError::CantIntersectOtherObjects;
        const bool pressOnly = unsupported || upperStoryPlant;
        // The desktop DVD shows these placement explanations only while pressed.
        // A furniture collision keeps the red preview and footprint without scene text.
        if (error != VMPlacementError::Success &&
            L->P.Active && !collision && (!pressOnly || pressing)) {
            std::string err = GameText::Get().PlacementError((int)error);
            int w = TextWidth(FontId::Bold, err) + 10;
            const bool besidePointer = unsupported;
            const int offsetX = upperStoryPlant ? 17 : (besidePointer ? 12 : -w / 2);
            const int offsetY = upperStoryPlant ? -5 : (besidePointer ? 12 : -40);
            int x = std::max(2, std::min(top.Width - w - 2, L->CursorX + offsetX));
            int y = std::max(2, std::min(top.Height - 17, L->CursorY + offsetY));
            top.FillRoundRect(x, y, w, 17, 4, RGBA(255, 255, 210, 235));
            if (upperStoryPlant) top.StrokeRoundRect(x, y, w, 17, 4, RGBA(0, 0, 0, 200));
            DrawText(top, FontId::Bold, x + 5, y + 2, err, upperStoryPlant ? RGBA(0, 0, 0) : RGBA(170, 0, 0));
        }
    } else if (!L->Desktop) {
        front::TextUTF8(top, FontId::Bold, 6, 4, GameText::Get().UIUTF8(138, 11, "Buy Mode"), RGBA(255, 255, 255));
    }
}

}
