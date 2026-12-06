/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — see UIUCP.h
#include "app/ui/UIUCP.h"
#include "app/LotScreen.h"
#include "app/front/SimoleonFormat.h"
#include "app/Font.h"
#include "app/Theme.h"
#include "app/ui/UIGraphics.h"
#include "app/ui/GameText.h"
#include "app/ui/OriginalClock.h"
#include "files/formats/iff/chunks/STR.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/VMClock.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/model/VMMotive.h"
#include "app/ui/DesktopFamilyFriends.h"
#include <algorithm>
#include <cstdio>

namespace simapp {

std::string UIUCP::Money(int v) {
    return front::FormatSimoleons(v, '\xA7');
}

std::string UIUCP::ClockText(LotScreen& L) {
    auto clock = L.S->VM()->Context->Clock.get();
    return original::FormatClock(clock->Hours, clock->Minutes,
        static_cast<std::uint8_t>(FSO::Files::Formats::IFF::Chunks::STR::DefaultLangCode));
}

void UIUCP::Draw(LotScreen& L, Canvas& c, const Rect& r) {
    // panel background (cpanel\Backgrounds\PanelBack.bmp is the TS1 control panel strip: its left end)
    if (!UIGraphics::Get().DrawImage(c, "cpanel/Backgrounds/PanelBack.bmp", r, Rect(0, 0, 60, 100)))
        c.GradientV(r.X, r.Y, r.W, r.H, RGBA(30, 40, 120), RGBA(8, 12, 70));
    c.FillRect(r.Right() - 1, r.Y, 1, r.H, RGBA(120, 130, 210));
    auto& gt = GameText::Get();
    typedef LotScreen::Mode M;
    // mode buttons (TS1: big people button, then objects, house frame, options)
    L.DrawArtButton(c, Rect(r.X + 2, r.Y + 2, 44, 44), "cpanel/Buttons/people.bmp", 4, L.CurrentMode == M::Live, !L.S->CanEnterLive(), gt.UI(138, 10, "Live"), "mode_live");
    L.DrawArtButton(c, Rect(r.X + 3, r.Y + 48, 42, 42), "cpanel/Buttons/objects.bmp", 4, L.CurrentMode == M::Buy, !L.S->CanEditLot(), gt.UI(138, 11, "Buy"), "mode_buy");
    L.DrawArtButton(c, Rect(r.X + 5, r.Y + 92, 38, 38), "cpanel/Buttons/arch.bmp", 4, L.CurrentMode == M::Build, !L.S->CanEditLot(), gt.UI(138, 12, "Build"), "mode_build");
    UIGraphics::Get().DrawButtonFit(c, "cpanel/Buttons/camera.bmp", ButtonState::Disabled,
        Rect(r.X + 2, r.Y + 132, (r.W-6)/2, 26));
    L.DrawArtButton(c, Rect(r.X + r.W/2, r.Y + 132, (r.W-4)/2, 26), "cpanel/Buttons/options.bmp", 4,
        L.CurrentMode == M::Options, false, "Opt", "mode_options");

    // funds and time
    int budget = L.S->Budget();
    std::string m = L.S->HasFamilyBudget() ? Money(budget) : std::string();
    FontId mf = TextWidth(FontId::Bold, m) <= r.W - 4 ? FontId::Bold : FontId::Small;
    DrawTextCentered(c, mf, Rect(r.X, r.Y + 161, r.W, 13), Ellipsize(mf, m, r.W - 2), RGBA(120, 255, 120));
    L.Hit(Rect(r.X, r.Y + 160, r.W, 14), "funds");
    DrawTextCentered(c, FontId::Small, Rect(r.X, r.Y + 175, r.W, 13), ClockText(L), RGBA(255, 255, 255));
    L.Hit(Rect(r.X, r.Y + 174, r.W, 14), "clock");

    // TS1 mood meter: green bars rise above the line for a good mood, red ones fall below it for a bad one
    const auto& dialogs = L.S->Dialogs;
    const bool tutorialFooter = !L.Pie.IsOpen && (dialogs.empty()
        ? L.S->VM()->TS1TutorialHelpTarget() != nullptr
        : dialogs.front().Type == 4 && !dialogs.front().Block && (dialogs.front().Tutorial || L.DesktopPendingHelpOnly));
    const auto friends=original::FamilyFriendsSnapshot(*L.S);
    if (friends) {
        const Rect counter(r.X+4,r.Y+188,r.W-8,12);
        UIGraphics::Get().DrawButtonFit(c,"cpanel/Buttons/relfriendsort.bmp",ButtonState::Normal,
            Rect(counter.X,counter.Y,12,12));
        DrawTextCentered(c,FontId::Small,Rect(counter.X+12,counter.Y,counter.W-12,12),
            std::to_string(*friends),RGBA(41,231,90));
    }
    const int friendOffset=friends ? 11 : 0;
    Rect meter(r.X + 10, r.Y + 191 + friendOffset, 27, (tutorialFooter ? 20 : 46)-friendOffset);
    const int half = (meter.H - 2) / 2;
    c.FillRect(meter, RGBA(0, 0, 30));
    c.FillRect(meter.X - 2, meter.Y + half, meter.W + 4, 1, RGBA(140, 150, 230));
    auto sim = L.S->SelectedSim();
    if (sim != nullptr) {
        int mood = std::max(-100, std::min(100, (int)sim->GetMotiveData(FSO::SimAntics::Model::VMMotive::Mood)));
        if (mood > 0) {
            int h = std::max(1, mood * half / 100);
            const int sourceHeight = (h * 25 + half - 1) / half;
            if (!UIGraphics::Get().DrawImage(c, "cpanel/Greenbars.BMP", Rect(meter.X, meter.Y + half - h, 27, h), Rect(0, 25 - sourceHeight, 27, sourceHeight)))
                for (int k = 0; k < h; k += 4) c.FillRect(meter.X + 2, meter.Y + half - k - 3, 23, 3, RGBA(40, 220, 60));
        } else if (mood < 0) {
            int h = std::max(1, -mood * half / 100);
            const int sourceHeight = (h * 25 + half - 1) / half;
            if (!UIGraphics::Get().DrawImage(c, "cpanel/Redbars.bmp", Rect(meter.X, meter.Y + half + 2, 27, h), Rect(0, 0, 27, sourceHeight)))
                for (int k = 0; k < h; k += 4) c.FillRect(meter.X + 2, meter.Y + half + 2 + k, 23, 3, RGBA(230, 40, 40));
        }
    }
}

}
