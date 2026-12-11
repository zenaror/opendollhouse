/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
#include "app/front/CompactControlText.h"
#include "app/front/CompactText.h"
#include <algorithm>
// sims app — see UIOptionsPanel.h
#include "app/ui/UIOptionsPanel.h"
#include "app/LotScreen.h"
#include "app/Font.h"
#include "app/Theme.h"
#include "app/ui/UIGraphics.h"
#include "app/ui/GameText.h"
#include "world/World.h"
#include "app/front/GameOptions.h"
#include "app/front/CompactText.h"
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace simapp {
UIOptionsPanel::UIOptionsPanel(LotScreen* owner):UIModePanel(owner) {
#ifndef __3DS__
    _Desktop=std::make_unique<original::DesktopOptionsPanel>();
#endif
}
UIOptionsPanel::~UIOptionsPanel()=default;
void UIOptionsPanel::Activate(){
    if (!L->Desktop) {
        auto& options = front::GameOptions::Get();
        options.Current = front::GameOptions::Page::None;
        options.ClearHelp();
    }
#ifndef __3DS__
    if(L->Desktop)_Desktop->Reset();
#endif
}
void UIOptionsPanel::Deactivate(){
    CancelCompactTouch();
    if (!L->Desktop) front::GameOptions::Get().ClearHelp();
#ifndef __3DS__
    if(L->Desktop)_Desktop->Reset();
#endif
}
bool UIOptionsPanel::Buttons(const AppInput& in){
#ifndef __3DS__
    if (L->Desktop) {
        _Desktop->Input(in, *L);
        return false;
    }
#endif
    const int scroll = int(bool(in.Down & BTN_DOWN)) - int(bool(in.Down & BTN_UP));
    return !L->Desktop && front::GameOptions::Get().ScrollHelp(scroll);
}

void UIOptionsPanel::Draw(Canvas& c, const Rect& a) {
    if (L->Desktop) {
#ifndef __3DS__
        _Desktop->Draw(c,*L);
#endif
        return;
    }
    L->DrawPanelFrame(c, a);
    auto& gt = GameText::Get();
    auto& s = *L->S;
    front::TextUTF8(c, FontId::Bold, a.X + 8, a.Y + 4, gt.UIUTF8(138, 13, "Options"), RGBA(255, 230, 120));
    // TS1(sims): the cheat console (PC: Ctrl+Shift+C; on the console also L+R+SELECT), see app/ui/UICheatConsole.h
    L->DrawArtButton(c, Rect(a.Right() - 58, a.Y + 3, 52, 16), "", 1, false, false, "Cheat", "opt_cheat");

    // ---- view controls (TS1 camera panel)
    int x0 = a.X + 8, y = a.Y + 24;
    front::TextUTF8(c,FontId::Small,x0,y,front::CompactSupplementalControls().view,RGBA(150,170,255));
    y += 14;
    L->DrawArtButton(c, Rect(x0, y, 30, 30), "cpanel/Buttons/rotleft.bmp", 4, false, false, "<", "opt_rotl");
    L->DrawArtButton(c, Rect(x0 + 34, y, 30, 30), "cpanel/Buttons/rotright.bmp", 4, false, false, ">", "opt_rotr");
    L->DrawArtButton(c, Rect(x0 + 74, y, 30, 30), "cpanel/Buttons/zoomin.bmp", 4, false, false, "+", "opt_zin");
    L->DrawArtButton(c, Rect(x0 + 108, y, 30, 30), "cpanel/Buttons/zoomout.bmp", 4, false, false, "-", "opt_zout");
    // walls: up / cutaway / down
    static const char* wallArt[3] = { "cpanel/Buttons/dynacut.bmp", "cpanel/Buttons/nowall.bmp", "cpanel/Buttons/nocut.bmp" };
    static const char* wallIds[3] = { "opt_walls0", "opt_walls1", "opt_walls2" };
    int wx = x0 + 146;
    for (int i = 0; i < 3; i++) {
        int mode = (i == 0) ? 2 : (i == 1 ? 0 : 1); // left to right: up, cutaway, down (TS1 order)
        L->DrawArtButton(c, Rect(wx + i * 29, y + 2, 26, 26), wallArt[mode], 4,
                         !s.RoofView() && s.WallsMode == mode, false, L->Str->Walls(mode), wallIds[mode]);
    }
    const auto roofLabel = gt.UI(138, 2, "Roof");
    L->DrawArtButton(c, Rect(wx + 87, y + 2, 26, 26), "cpanel/Buttons/levroof.bmp", 4,
                     s.RoofView(), false, roofLabel, "roof");
    y += 34;
    static constexpr int wallLabels[] = {8, 9, 7};
    const auto wl = front::FitUTF8(FontId::Small, s.RoofView() ? gt.UIUTF8(138, 2, "Roof") :
        gt.UIUTF8(138, wallLabels[std::clamp(s.WallsMode, 0, 2)], "Walls"), a.Right() - x0 - 166);
    // FIX(sims) QA2: right-aligned under the wall buttons; at wx it ran into "Second Story" ("Second StoryWalls Cutaway")
    front::TextUTF8(c, FontId::Small, std::max(x0 + 160, wx + 113 - front::TextWidthUTF8(FontId::Small, wl)), y, wl, RGBA(200, 210, 255));
    // stories
    int level = s.World()->State.Level();
    L->DrawArtButton(c, Rect(x0, y, 40, 18), "cpanel/Buttons/Lev1.BMP", 4, level == 1, false, gt.UI(138, 0, "First Story"), "opt_lev1");
    L->DrawArtButton(c, Rect(x0 + 44, y, 40, 18), "cpanel/Buttons/Lev2.BMP", 4, level == 2, false, gt.UI(138, 1, "Second Story"), "opt_lev2");
    front::TextUTF8(c, FontId::Small, x0 + 90, y + 3, front::FitUTF8(FontId::Small,
        gt.UIUTF8(138, level - 1, level == 1 ? "First Story" : "Second Story"), 66), RGBA(200, 210, 255));
    y += 28;

    // ---- game: TS1's Options panel (Neighborhood / Save / Quit, Graphics / Sound / Play pages) from the front end
    // (src/app/front/GameOptions.h); its actions (save dialogs, leaving the lot) are run by the App (front/AppFlow.cpp).
    front::GameOptions::Get().Draw(c, Rect(a.X, y - 6, a.W, a.Bottom() - (y - 6)),
        [this](const Rect& r, const std::string& id) { L->Hit(r, id); },
        s.CanSaveFromOptions(), s.World(), s.FreeWillOption());
}

bool UIOptionsPanel::CompactTouch(const AppInput& in) {
    if (!in.TouchDown && !in.Touching && !in.TouchUp) {
        CancelCompactTouch();
        return false;
    }
    if (in.TouchDown) {
        const auto id = L->HitAt(in.TouchX, in.TouchY);
        // The six toolbar buttons follow the same press behavior as the PC
        // toolbar. Page contents and Reset Tutorial capture a gesture.
        const bool toolbar = id == "gopt_nbhd" || id == "gopt_save" || id == "gopt_quit" ||
                             id == "gopt_graphics" || id == "gopt_sound" || id == "gopt_play";
        _CompactPress = !toolbar && id.rfind("gopt_", 0) == 0 ? id : std::string();
    }
    if (_CompactPress.empty()) return false;
    if (_CompactPress.rfind("gopt_sl_", 0) == 0) {
        const std::string_view track(_CompactPress.data(), _CompactPress.rfind('_') + 1);
        const LotScreen::HitBox* closest = nullptr;
        int bestDistance = 0;
        for (const auto& hit : L->Hits) {
            if (hit.R.W <= 0 || hit.Id.compare(0, track.size(), track) != 0) continue;
            const int x = std::clamp(in.TouchX, hit.R.X, hit.R.Right() - 1);
            const int distance = std::abs(in.TouchX - x);
            if (!closest || distance < bestDistance) {
                closest = &hit;
                bestDistance = distance;
            }
        }
        if (closest) Tap(closest->Id);
        else CancelCompactTouch();
    } else if (in.TouchUp && L->HitAt(in.TouchX, in.TouchY) == _CompactPress) {
        Tap(_CompactPress);
    }
    if (in.TouchUp) CancelCompactTouch();
    return true;
}

bool UIOptionsPanel::Tap(const std::string& id) {
#ifndef __3DS__
    if(L->Desktop)return _Desktop->Tap(id,L->Time);
#endif
    auto* session = L->S;
    if (front::GameOptions::Get().Tap(id, session ? session->World() : nullptr,
                                    session ? session->FreeWillOption() : std::nullopt)) return true; // "gopt_*"
    auto& s = *L->S;
    if (id == "opt_rotl") L->RotateCamera(-1);
    else if (id == "opt_rotr") L->RotateCamera(+1);
    else if (id == "opt_zin") L->ZoomCamera(+1);
    else if (id == "opt_zout") L->ZoomCamera(-1);
    else if (id == "opt_walls0") s.SetWallsMode(0);
    else if (id == "opt_walls1") s.SetWallsMode(1);
    else if (id == "opt_walls2") s.SetWallsMode(2);
    else if (id == "walls") s.SetWallsMode(s.WallsMode + 1);
    else if (id == "opt_lev1" || id == "down") s.ChangeLevel(-1);
    else if (id == "opt_lev2" || id == "up") s.ChangeLevel(+1);
    else if (id == "opt_cheat") L->CheatRequested = true; // TS1(sims)
    else if (id == "resume") L->SetMode(LotScreen::Mode::Live);
    else if (id == "leave") L->LeaveRequested = true;
    else if (id == "quit") L->QuitRequested = true;
    else return false;
    return true;
}

void UIOptionsPanel::PointerUpdate() {}

}
