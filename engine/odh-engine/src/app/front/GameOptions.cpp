/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims front end — see GameOptions.h
#include "app/front/GameOptions.h"
#include "app/front/FrontAudio.h"
#include "app/front/CompactText.h"
#include "app/ui/GameText.h"
#include "world/World.h"
#include "world/components/AvatarComponent.h"
#include "world/components/TerrainComponent.h"
#include "app/front/FrontUI.h"
#include "app/front/ResGraphics.h"
#include "app/front/TS1Font.h"
#include <algorithm>
#include <charconv>
#include <string_view>
#include <utility>

namespace simapp { namespace front {

static UIButton g_Nbhd, g_Save, g_Exit, g_Graphics, g_Sound, g_Play;
static Canvas g_Check, g_Radio, g_RadioSel, g_Knob, g_TutorialReset;

std::string OptionHelpArt(int caption) {
    static constexpr std::pair<int, const char*> images[] = {
        {14, "AntiAlias"}, {17, "Shadows"}, {20, "Lighting"}, {23, "TransUI"},
        {28, "TerrainDetail"}, {31, "CharDetail"}, {44, "SFX"}, {47, "Music"}, {50, "Vox"},
        {56, "AutoCenter"}, {59, "FreeWill"}, {62, "EdgeScroll"}, {65, "SimInBack"},
        {72, "QuickTips"}, {75, "AutoSnap"}, {78, "LivePIP"},
    };
    if (caption == 81) return "CPanel/PopupExportHTML.bmp";
    for (const auto& [index, name] : images) {
        if (caption == index) return "CPanel/PopupOpt" + std::string(name) + ".bmp";
    }
    return {};
}

LotDetailCapabilities CaptureLotDetailCapabilities(const FrontSettings& settings, const FSO::LotView::World* world) {
    if (!world) return {};
    const auto* blueprint = world->GetBlueprint();
    const bool character = world->State.OriginalRoofLighting || (blueprint &&
        std::any_of(blueprint->Avatars.begin(), blueprint->Avatars.end(),
            [](const auto* component) { return component && component->Avatar; }));
    const bool terrain = blueprint && blueprint->TerrainFactor > 0 && blueprint->Width <= 64 &&
        blueprint->Terrain && (settings.HandheldGraphics ? blueprint->Terrain->CanDrawOriginalTerrain(blueprint->Width) :
            blueprint->Terrain->HasOriginalDetailSource(blueprint->Width, true));
    return {terrain, character};
}

GameOptions& GameOptions::Get() {
    static GameOptions o;
    return o;
}

void GameOptions::LoadArt() {
    if (_ArtLoaded) return;
    auto& ui = ResGraphics::Get();
    const float s = FE && FE->IsDesktop() ? 1.0f : 0.7f;
    g_Nbhd.Load(ui, "kOptionNbhd", s);
    g_Save.Load(ui, "kOptionSave", s);
    g_Exit.Load(ui, "kOptionExit", s);
    g_Graphics.Load(ui, "kOptionGraphics", s);
    g_Sound.Load(ui, "kOptionSound", s);
    g_Play.Load(ui, "kOptionPlay", s);
    ui.LoadScaled("Shared/Sys/CheckBtnNew.BMP", 0.5f, g_Check);      // 6 frames: off, off lit, on, on lit, disabled...
    ui.LoadScaled("kNewOptionRadio", 0.6f, g_Radio);                  // 4 frames
    ui.LoadScaled("kNewOptionRadioSelected", 0.6f, g_RadioSel);
    ui.LoadScaled("kOptSliderOn", 0.8f, g_Knob);
    ui.LoadScaled("CPanel/Buttons/OptTutReset.bmp", 1.0f, g_TutorialReset);
    _ArtLoaded = true;
}

static void DrawFrame(Canvas& c, const Canvas& strip, int frames, int frame, int x, int y) {
    if (strip.Width == 0) return;
    int fw = strip.Width / frames;
    for (int yy = 0; yy < strip.Height; yy++) for (int xx = 0; xx < fw; xx++) {
        uint32_t p = strip.Px[(size_t)yy * strip.Width + frame * fw + xx];
        if (p >> 24) c.Blend(x + xx, y + yy, p);
    }
}

bool GameOptions::Changed(const FrontSettings& proposed) {
    if (!FE || !FE->ApplySettings(proposed)) return false;
    FrontVolumes(proposed.SoundVolume, proposed.MusicVolume, proposed.VoxVolume);
    return true;
}

void GameOptions::Draw(Canvas& c, const Rect& area, const std::function<void(const Rect&, const std::string&)>& hit,
                       bool showSave, const FSO::LotView::World* world, std::optional<bool> liveFreeWill) {
    LoadArt();
    const bool desktop = FE && FE->IsDesktop();
    Rect r = area;
    const auto& T = GameText::Get();
    FrontSettings dummy;
    FrontSettings& st = FE ? FE->Settings() : dummy;
    const auto details = CaptureLotDetailCapabilities(st, world);
    const bool audio = FrontAudioAvailable();
    const auto enabledColor = RGBA(255, 255, 255);
    const auto disabledColor = RGBA(120, 130, 170);
    // ---- the six big buttons: Neighborhood, Save, Quit | Graphics, Sound, Play
    struct B { UIButton* Btn; const char* Id; std::string Label; bool Sel; };
    B row[6] = {
        { &g_Nbhd, "gopt_nbhd", T.UIUTF8(145, 1, "Neighborhood"), false },
        { &g_Save, "gopt_save", T.UIUTF8(145, 3, "Save"), false },
        { &g_Exit, "gopt_quit", T.UIUTF8(145, 5, "Quit"), false },
        { &g_Graphics, "gopt_graphics", T.UIUTF8(145, 7, "Graphics Options"), Current == Page::Graphics },
        { &g_Sound, "gopt_sound", T.UIUTF8(145, 9, "Sound Options"), Current == Page::Sound },
        { &g_Play, "gopt_play", T.UIUTF8(145, 11, "Play Options"), Current == Page::Play },
    };
    int x = r.X + 4, y = r.Y + 2;
    for (int i = 0; i < 6; i++) {
        auto& b = row[i];
        if (desktop) {
            // Native TS1 rectangles, shared with OriginalOptionsLayout.
            static const int xs[6]={307,250,379,250,307,379};
            static const int ys[6]={507,506,506,556,556,556};
            x=xs[i]; y=c.Height-600+ys[i];
        } else if (i == 3) x += 10;
        b.Btn->X = x; b.Btn->Y = y;
        b.Btn->Selected = b.Sel;
        if (b.Btn == &g_Save && !showSave) {
            x += (b.Btn->Texture.Width > 0 ? b.Btn->Width() : 36) + 4;
            continue;
        }
        if (b.Btn->Texture.Width > 0) b.Btn->Draw(c);
        else { c.FillRoundRect(x, y, 36, 28, 6, b.Sel ? RGBA(90, 140, 220) : RGBA(40, 70, 140)); TextCenteredUTF8(c, TS1Size::S9, Rect(x, y, 36, 28), FitUTF8(TS1Size::S9, b.Label, 34), enabledColor); }
        int w = b.Btn->Texture.Width > 0 ? b.Btn->Width() : 36, h = b.Btn->Texture.Width > 0 ? b.Btn->Height() : 28;
        hit(Rect(x, y, w, h), b.Id);
        x += w + 4;
    }
    // ---- the page
    if (Current == Page::None) return;
    if (desktop) r=Rect(448,c.Height-100,std::max(352,c.Width-448),100);
    int py = r.Y + (desktop ? 2 : 34);
    std::string title = Current == Page::Graphics ? T.UIUTF8(145, 7, "Graphics Options") : Current == Page::Sound ? T.UIUTF8(145, 9, "Sound Options") : T.UIUTF8(145, 11, "Play Options");
    TextUTF8(c, TS1Size::S11, r.X + 6, py, FitUTF8(TS1Size::S11, title, r.W - 12), RGBA(255, 216, 96), RGBA(0, 0, 30, 200));
    py += desktop ? 14 : 16;
    const int col2 = r.X + r.W / 2 + 2;
    auto captionHit = [&](const Rect& area, int index) {
        if (!desktop && area.W > 0) hit(area, "gopt_help_" + std::to_string(index));
    };
    auto check = [&](int cx, int cy, int caption, const char* label, bool on, const std::string& id, bool disabled) {
        if (g_Check.Width > 0) DrawFrame(c, g_Check, 6, disabled ? (on ? 5 : 4) : (on ? 2 : 0), cx, cy);
        else { c.StrokeRect(cx + 1, cy + 1, 12, 12, RGBA(200, 220, 255)); if (on) c.FillRect(cx + 4, cy + 4, 6, 6, RGBA(0, 255, 255)); }
        int labelWidth = r.W / 2 - 23;
        if (!desktop && cx < col2) labelWidth = std::min(labelWidth, col2 - cx - 21);
        const auto fitted = FitUTF8(TS1Size::S10, T.UIUTF8(145, caption, label), std::max(0, labelWidth));
        TextUTF8(c, TS1Size::S10, cx + 17, cy + 1, fitted, disabled ? disabledColor : enabledColor, RGBA(0, 0, 30, 160));
        const int textWidth = TextWidthUTF8(TS1Size::S10, fitted);
        if (!disabled) hit(Rect(cx - 2, cy - 2, desktop ? 21 + textWidth : 19, 18), id);
        captionHit(Rect(cx + 17, cy - 2, textWidth, 18), caption);
    };
    const std::vector<std::string> detailSteps = {T.UIUTF8(145, 39, "Low"), T.UIUTF8(145, 40, "Med"), T.UIUTF8(145, 41, "High")};
    auto radios = [&](int cy, int caption, const char* label, int value, const std::string& idBase, bool enabled) {
        const int cx = r.X + 6;
        const int left = std::min(104, r.W / 3);
        const auto color = enabled ? enabledColor : disabledColor;
        const auto fitted = FitUTF8(TS1Size::S10, T.UIUTF8(145, caption, label), left - 4);
        TextUTF8(c, TS1Size::S10, cx, cy + 1, fitted, color, RGBA(0, 0, 30, 160));
        captionHit(Rect(cx, cy - 2, TextWidthUTF8(TS1Size::S10, fitted), 16), caption);
        const int choiceWidth = (r.W - left - 12) / int(detailSteps.size());
        for (int i = 0; i < int(detailSteps.size()); i++) {
            const int rx = cx + left + i * choiceWidth;
            const Canvas& art = i == value ? g_RadioSel : g_Radio;
            if (enabled && art.Width > 0) DrawFrame(c, art, 4, 0, rx, cy);
            else {
                c.StrokeCircle(rx + 6, cy + 6, 5, color);
                if (i == value) c.FillCircle(rx + 6, cy + 6, 3, color);
            }
            TextUTF8(c, TS1Size::S9, rx + 14, cy + 2, FitUTF8(TS1Size::S9, detailSteps[i], choiceWidth - 15), color);
            if (enabled) hit(Rect(rx, cy - 2, choiceWidth, 16), idBase + std::to_string(i));
        }
    };
    if (Current == Page::Graphics) {
        check(r.X + 6, py, 14, "Anti-alias", st.AntiAlias, "gopt_aa", !world);
        check(col2, py, 17, "Shadows", st.Shadows, "gopt_shadows", !world);
        check(r.X + 6, py + 18, 20, "Lighting", st.Lighting, "gopt_lighting", !world);
        check(col2, py + 18, 23, "Interface Effects", st.InterfaceEffects, "gopt_effects", false);
        radios(py + 42, 28, "Terrain Detail", st.TerrainDetail, "gopt_terrain", details.Terrain);
        radios(py + 60, 31, "Character Detail", st.CharacterDetail, "gopt_chardetail", details.Character);
    } else if (Current == Page::Sound) {
        struct S { const char* Id; std::string Label; int Value, HelpIndex; };
        S sl[3] = {
            { "fx", T.UIUTF8(145, desktop ? 45 : 44, "Sound Effects"), st.SoundVolume, 44 },
            { "music", T.UIUTF8(145, 47, "Music"), st.MusicVolume, 47 },
            { "vox", T.UIUTF8(145, 50, "Vox"), st.VoxVolume, 50 },
        };
        for (int i = 0; i < 3; i++) {
            int sy = py + i * 24;
            const auto fitted = FitUTF8(TS1Size::S10, sl[i].Label, 92);
            TextUTF8(c, TS1Size::S10, r.X + 6, sy + 2, fitted,
                     audio ? enabledColor : disabledColor, RGBA(0, 0, 30, 160));
            captionHit(Rect(r.X + 6, sy - 2, TextWidthUTF8(TS1Size::S10, fitted), 20), sl[i].HelpIndex);
            Rect track(r.X + 104, sy + 6, r.W - 120, 4);
            c.FillRoundRect(track, 2, RGBA(10, 20, 60));
            if (audio) c.GradientV(track.X, track.Y, track.W * sl[i].Value / 100, track.H, RGBA(120, 230, 255), RGBA(40, 120, 210));
            int kx = track.X + track.W * sl[i].Value / 100;
            if (audio && g_Knob.Width > 0) c.Blit(g_Knob.Px.data(), g_Knob.Width, g_Knob.Height, kx - g_Knob.Width / 2, track.Y + 2 - g_Knob.Height / 2, true);
            else c.FillRoundRect(kx - 8, track.Y - 4, 16, 12, 5, audio ? RGBA(200, 210, 220) : disabledColor);
            // ten touch steps along the track (the lot UI reports taps, not drags)
            if (audio) for (int k = 0; k <= 10; k++) {
                int left = track.X + track.W * k / 10 - track.W / 20;
                int right = left + track.W / 10 + 1;
                if (!desktop) {
                    left = k == 0 ? track.X : track.X + track.W * (2 * k - 1) / 20;
                    right = track.X + track.W * (2 * k + 1) / 20;
                }
                hit(Rect(left, sy - 2, right - left, 20),
                    std::string("gopt_sl_") + sl[i].Id + "_" + std::to_string(k));
            }
        }
    } else {
        check(r.X + 6, py, 56, "Auto-Centering", st.AutoCentering, "gopt_autocenter", !world);
        if (liveFreeWill) check(col2, py, 59, "Free Will", *liveFreeWill, "gopt_freewill", false);
        check(r.X + 6, py + 18, 62, "Edge Scrolling", st.EdgeScrolling, "gopt_edgescroll", false);
        check(col2, py + 18, 72, "Quick Tips", st.QuickTips, "gopt_quicktips", !world);
        // Keep these legacy profile values visible as disabled controls.
        check(r.X + 6, py + 36, 75, "Auto Snapshot", st.AutoSnapshot, "gopt_snapshot", true);
        check(col2, py + 36, 78, "Live PIP", st.LivePIP, "gopt_pip", true);
        check(r.X + 6, py + 54, 65, "Background Simulation",
            st.BackgroundSimulation, "gopt_background", !FE || !FE->HasHostFocusEvents());
        check(col2, py + 54, 81, "Export HTML", st.ExportHTML, "gopt_html", false);
        const bool reset = FE && FE->Model().CanResetTutorial();
        const auto label = FitUTF8(TS1Size::S10, T.UIUTF8(153, 7, "Reset Tutorial"), r.W - 42);
        const Rect box(r.X + 6, py + (desktop ? 67 : 72),
                       std::min(r.W - 12, TextWidthUTF8(TS1Size::S10, label) + 30), 22);
        DrawFrame(c, g_TutorialReset, 4, reset ? 0 : 3, box.X, box.Y);
        TextUTF8(c, TS1Size::S10, box.X + 26, box.Y + 8, label,
            reset ? RGBA(255, 255, 255) : RGBA(120, 130, 170));
        if (reset) hit(box, "gopt_tutorial_reset");
    }
}

bool GameOptions::Tap(const std::string& id, const FSO::LotView::World* world, std::optional<bool> liveFreeWill) {
    if (id.rfind("gopt_", 0) != 0) return false;
    constexpr std::string_view helpPrefix = "gopt_help_";
    if (id.compare(0, helpPrefix.size(), helpPrefix) == 0) {
        int caption = 0;
        const auto* end = id.data() + id.size();
        const auto parsed = std::from_chars(id.data() + helpPrefix.size(), end, caption);
        if (parsed.ec != std::errc{} || parsed.ptr != end) return false;
        const auto art = OptionHelpArt(caption);
        if (art.empty()) return false;
        const auto& text = GameText::Get();
        const auto title = text.UIUTF8(145, caption + 1, "", false);
        const auto body = text.UIUTF8(145, caption + 2, "", false);
        if (title.empty() || body.empty()) return false;
        const auto message = title + "\n" + body;
        const bool close = HelpTime < 0 && Help == message;
        ClearHelp();
        if (!close) {
            Help = message;
            HelpTime = -1;
            Canvas illustration;
            if (ResGraphics::Get().Load(art, illustration)) {
                const int largest = std::max(illustration.Width, illustration.Height);
                if (largest > 48) {
                    Resample(illustration, _HelpIllustration, std::max(1, illustration.Width * 48 / largest),
                             std::max(1, illustration.Height * 48 / largest));
                } else {
                    _HelpIllustration = std::move(illustration);
                }
            }
        }
        FrontSound("ui_click");
        return true;
    }
    if (id == "gopt_snapshot" || id == "gopt_pip") return false;
    if (id == "gopt_freewill" && !liveFreeWill) return false;
    if (!world && (id == "gopt_aa" || id == "gopt_shadows" || id == "gopt_lighting" ||
                   id == "gopt_autocenter" || id == "gopt_quicktips")) return false;
    if (id.rfind("gopt_sl_", 0) == 0 && !FrontAudioAvailable()) return false;
    if (id == "gopt_background" && (!FE || !FE->HasHostFocusEvents())) return false;
    if (id == "gopt_tutorial_reset" && (!FE || !FE->Model().CanResetTutorial())) return false;
    const auto& T = GameText::Get();
    FrontSettings st = FE ? FE->Settings() : FrontSettings{};
    if (id.rfind("gopt_terrain", 0) == 0 && !CaptureLotDetailCapabilities(st, world).Terrain) return false;
    if (id.rfind("gopt_chardetail", 0) == 0 && !CaptureLotDetailCapabilities(st, world).Character) return false;
    auto help = [&](int titleIdx) {
        if (HelpTime < 0) return;
        if (!st.QuickTips) { ClearHelp(); return; }
        Help = T.UIUTF8(145, titleIdx + 1, "", false) + "\n" + T.UIUTF8(145, titleIdx + 2, "", false);
        HelpTime = 6000;
    };
    const auto togglePage = [&](Page requested) {
        Current = Current == requested ? Page::None : requested;
        ClearHelp();
    };
    if (id.rfind("gopt_sl_", 0) == 0) {
        const auto split = id.rfind('_');
        if (split <= 8) return false;
        const std::string_view channel(id.data() + 8, split - 8);
        const auto* end = id.data() + id.size();
        int step = 0;
        const auto parsed = std::from_chars(id.data() + split + 1, end, step);
        if (parsed.ec != std::errc{} || parsed.ptr != end || step < 0 || step > 10) return false;
        if (channel != "fx" && channel != "music" && channel != "vox") return false;
        int& volume = channel == "fx" ? st.SoundVolume : channel == "music" ? st.MusicVolume : st.VoxVolume;
        if (volume != step * 10) {
            volume = step * 10;
            if (Changed(st)) help(channel == "fx" ? 44 : channel == "music" ? 47 : 50);
        }
        return true;
    }
    FrontSound("ui_click");
    if (id == "gopt_nbhd") Pending = Action::Neighbourhood;
    else if (id == "gopt_save") Pending = Action::Save;
    else if (id == "gopt_quit") Pending = Action::Quit;
    else if (id == "gopt_tutorial_reset") Pending = Action::ResetTutorial;
    else if (id == "gopt_graphics") togglePage(Page::Graphics);
    else if (id == "gopt_sound") togglePage(Page::Sound);
    else if (id == "gopt_play") togglePage(Page::Play);
    else if (id == "gopt_aa") { st.AntiAlias = !st.AntiAlias; if (Changed(st)) help(14); }
    else if (id == "gopt_shadows") { st.Shadows = !st.Shadows; if (Changed(st)) help(17); }
    else if (id == "gopt_lighting") { st.Lighting = !st.Lighting; if (Changed(st)) help(20); }
    else if (id == "gopt_effects") { st.InterfaceEffects = !st.InterfaceEffects; if (Changed(st)) help(23); }
    else if (id.rfind("gopt_terrain", 0) == 0) { st.TerrainDetail = atoi(id.c_str() + 12); if (Changed(st)) help(28); }
    else if (id.rfind("gopt_chardetail", 0) == 0) {
        if (st.ApplyCharacterDetail(atoi(id.c_str() + 15)) && Changed(st)) help(31);
    }
    else if (id == "gopt_autocenter") { st.AutoCentering = !st.AutoCentering; if (Changed(st)) help(56); }
    else if (id == "gopt_freewill") {
        st.FreeWill = !*liveFreeWill;
        if (Changed(st)) help(59);
    }
    else if (id == "gopt_edgescroll") { st.EdgeScrolling = !st.EdgeScrolling; if (Changed(st)) help(62); }
    else if (id == "gopt_background") { st.BackgroundSimulation = !st.BackgroundSimulation; if (Changed(st)) help(65); }
    else if (id == "gopt_html") { st.ExportHTML = !st.ExportHTML; if (Changed(st)) help(81); }
    else if (id == "gopt_quicktips") { st.QuickTips = !st.QuickTips; if (Changed(st)) help(72); }
    return true;
}

void GameOptions::ClearHelp() {
    Help.clear();
    HelpTime = 0;
    _HelpIllustration = {};
    _HelpFirstLine = 0;
}

bool GameOptions::ScrollHelp(int direction) {
    if (HelpTime >= 0 || Help.empty() || direction == 0) return false;
    if (direction > 0) ++_HelpFirstLine;
    else if (_HelpFirstLine) --_HelpFirstLine;
    return true;
}

void GameOptions::DrawHelp(Canvas& top, double dtMs) {
    if (HelpTime == 0 || Help.empty()) return;
    if (HelpTime > 0) HelpTime = std::max(0.0, HelpTime - dtMs);
    size_t nl = Help.find('\n');
    std::string title = Help.substr(0, nl), body = nl == std::string::npos ? "" : Help.substr(nl + 1);
    const int artWidth = _HelpIllustration.Width > 0 ? _HelpIllustration.Width + 8 : 0;
    const bool manual = HelpTime < 0;
    const auto lines = WrapUTF8(TS1Size::S10, body, top.Width - (manual ? 72 : 60) - artWidth);
    const size_t capacity = size_t(std::max(0, (top.Height - 42) / 13));
    const size_t visible = std::min(lines.size(), capacity);
    _HelpFirstLine = manual ? std::min(_HelpFirstLine, lines.size() - visible) : 0;
    int h = 26 + std::max(int(visible) * 13, _HelpIllustration.Height);
    Rect p(20, top.Height - h - 8, top.Width - 40, h);
    auto& art = FrontArt::Get();
    if (art.PopupTiler.Width > 0) NineSlice(top, art.PopupTiler, p, 24); else top.FillRoundRect(p, 10, RGBA(0, 0, 80, 220));
    TextUTF8(top, TS1Size::S11, p.X + 10, p.Y + 6, FitUTF8(TS1Size::S11, title, p.W - 20), RGBA(255, 216, 96), RGBA(0, 0, 30, 200));
    BlitImage(top, _HelpIllustration, p.X + 10, p.Y + 22);
    int y = p.Y + 22;
    for (size_t i = _HelpFirstLine; i < _HelpFirstLine + visible; ++i) {
        TextUTF8(top, TS1Size::S10, p.X + 10 + artWidth, y, lines[i], RGBA(255, 255, 255), RGBA(0, 0, 30, 180));
        y += 13;
    }
    const auto arrow = [&](int centerY, int direction) {
        const int x = p.Right() - 13;
        const auto color = RGBA(255, 216, 96);
        top.Line(x - 3, centerY - direction * 2, x, centerY + direction, color);
        top.Line(x, centerY + direction, x + 3, centerY - direction * 2, color);
    };
    if (_HelpFirstLine) arrow(p.Y + 27, -1);
    if (manual && _HelpFirstLine + visible < lines.size()) arrow(p.Bottom() - 12, 1);
}

}}
