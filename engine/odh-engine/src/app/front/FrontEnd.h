/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims front end — the game's screens outside a lot, and the top-level screen flow:
//
//   Intro (EA logo, optional) -> Loading ("Reticulating Splines...") -> Neighbourhood <-> Create-A-Sim
//                                                                            |  ^
//                                                         enter a lot  ->  App loads the lot (live/buy/build panels)
//                                                         Options "Neighbourhood" / "Quit" from the lot
//
// The App (src/app/App.cpp) owns a FrontEnd and hands it both screens while no lot is loaded; it asks it for the
// lot to load (RequestedLot), draws the lot-loading screen through it, and gives control back with
// ReturnFromLot(). The in-lot options panel (START) is front::OptionsPanel.
//
// Dual screen: the top screen always shows the original art at its native pixel scale (a 400x240 window into
// the 800x600 screens), the touch screen holds the whole screen scaled 0.4 (800x600 -> 320x240 exactly) with
// the original buttons, so every original control is where the player expects it and the top screen is the
// close-up "monitor".
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "app/Canvas.h"
#include "app/FramePresentation.h"
#include "app/Input.h"
#include "app/front/IntroScreen.h"
#include "app/front/NhoodModel.h"
#include "app/front/UserDataSetup.h"

namespace odh_host { struct NeighborhoodAtlasFrame; }

namespace simapp { namespace front {

/// Options the player sets (TS1 options panel, STR#145), saved in <SaveRoot>/sims_options.txt.
struct FrontSettings {
    // Graphics Options
    bool AntiAlias = true;
    bool Shadows = true, Lighting = true, InterfaceEffects = true;
    int TerrainDetail = 2, CharacterDetail = 2;  // 0 low, 1 med, 2 high
    // An explicit detail command also reapplies existing materials when its
    // selected value is unchanged. This event is transient, not a save field.
    uint64_t CharacterDetailRevision = 0;
    bool ApplyCharacterDetail(int value) {
        if (value < 0 || value > 2) return false;
        CharacterDetail = value;
        ++CharacterDetailRevision;
        return true;
    }
    // Sound Options (0..100)
    int SoundVolume = 80, MusicVolume = 80, VoxVolume = 80;
    // Play Options
    bool AutoCentering = true, FreeWill = true, EdgeScrolling = true, QuickTips = true, AutoSnapshot = true, LivePIP = true;
    bool BackgroundSimulation = false;
    bool ExportHTML = true;
    int AutonomyLevel = 3; // Legacy profile field. FreeWill controls the simulation.
    // TS1(sims): 3DS
    bool PlayIntro = true;
    bool HandheldGraphics = false;
    bool CompactGraphics = false;
    int LastNeighbourhood = 0;

    void Load(const std::string& path, bool handheldGraphics = false, bool compactGraphics = false);
    bool Save(const std::string& path) const;
};

/// A full-screen sub screen run by the front end (Create-A-Sim, credits...).
class SubScreen {
public:
    virtual ~SubScreen() {}
    /// One frame on both screens. Return false when the screen is finished.
    virtual bool Frame(const AppInput& in, double dtMs, Canvas& top, Canvas& bottom) = 0;
    /// TS1(sims) host scripting: screen position of a button id (CAS: CASScreen::ScriptButtonPos), state text.
    virtual bool ScriptButtonPos(const std::string&, int&, int&) { return false; }
    virtual bool WantsTextInput() const { return false; }
    virtual Rect PortableReadingArea() const { return {}; }
    virtual std::optional<ConsoleTextField> ActiveConsoleTextField() const { return {}; }
    virtual std::string Describe() const { return std::string(); }
    /// TS1(sims) hardware pass: redraw a "loading" state during a blocking step of this screen (App::LoadProgressFrame).
    /// False = the screen has none (nothing is drawn).
    virtual bool DrawProgress(const std::string&, float, Canvas&, Canvas&) { return false; }
};

class NeighbourhoodScreen;
class FrontDialog;

class FrontEnd {
public:
    struct Config {
        std::string DataRoot;   // install tree (GameData, UIGraphics, UserData, Template*)
        std::string SaveRoot;   // writable save area (default <DataRoot>/Saves)
        std::string CacheDir;   // objects.cache, intro video
        bool SkipIntro = false;
        bool Desktop = false;
        bool HostFocusEvents = false;
        bool PortableControls = false;
        std::function<double()> NowMs;
    };
    // hooks the App connects (all optional)
    std::function<void(const std::string&)> Music;        // Music/Modes/<name> ("Nhood", "Load", "dt_nhood"... "" = stop)
    std::function<void(const std::string&)> Sound;        // UI sound events (FreeSims UISounds names, e.g. "ui_nhood_click")
    std::function<void(const FrontSettings&)> SettingsChanged;
    std::function<void()> SettingsSaveFailed;
    /// ADDED(sims): the intro's soundtrack: play the file ("" = stop); returns the output latency (ms) or < 0 = silent.
    std::function<double(const std::string&)> IntroSound;
    /// Blocking content boot (Content::Init); the App passes its own so it keeps owning the engine set-up.
    std::function<bool(std::string& error)> BootContent;

    FrontEnd();
    ~FrontEnd();
    /// Open the original startup artwork before preparing fonts, audio and the neighborhood.
    bool Init(const Config& cfg);
    void DrawInitialFrame(Canvas& top, Canvas& bottom);
    void LoadBootLabels();
    void Frame(const AppInput& in, double dtMs, Canvas& top, Canvas& bottom);

    enum class State { Intro, Loading, Neighbourhood, SubScreen, InLot, Error };
    State CurrentState() const { return _State; }
    const FramePresentation& DrawnFrame() const { return _DrawnFrame; }
#ifndef __3DS__
    const odh_host::NeighborhoodAtlasFrame* AtlasFrame() const;
    void MaterializeAtlasFrame(Canvas&);
    bool MapAtlasAllowed=false;
#endif
    bool QuitRequested = false;
    bool IsDesktop() const { return _Cfg.Desktop; }
    bool HasHostFocusEvents() const { return _Cfg.HostFocusEvents; }
    void SetHostFocusEventsAvailable(bool available) { _Cfg.HostFocusEvents = available; }
    std::string DesktopCursorPath() const;
    std::string Error;

    /// Set when the player enters a lot (house number); the App loads it and calls EnteredLot().
    int RequestedLot = -1;
    std::unique_ptr<LotSession> PurchasedSession;
    void EnteredLot();
    /// Back from a lot: family budget to keep (or -1), whether the player chose to save.
    void ReturnFromLot(int16_t family, int budget, bool save, bool neighbourhoodAlreadySaved = false,
                       std::optional<Area> destination = std::nullopt);
    /// Draws vehicle/handheld loading art; desktop homes retain the completed canvas.
    void DrawLotLoading(int house, Canvas& top, Canvas& bottom);
    /// True when a desktop residential load keeps the previously completed canvas.
    bool ShouldRetainLotLoadingFrame(int house, bool travel) const;
    bool CommunityLotLoading(int house) const;
    /// Expansion-pack travel (src/simantics/engine/VMTS1Travel.h): the lot selection dialogs (types 5/7/8/11/13)
    /// show the destination map (LotMapForDialog id: 2 Downtown, 3 Vacation, 4/1/8 the neighbourhood (Old Town),
    /// 5 Studio Town, 7 Magic Town) in pick mode; done(house) or done(-1) when cancelled.
    void BeginLotPick(int mapId, const std::string& title, std::function<void(int)> done);
    bool PickerHasAmbience() const;
    bool Picking() const;
    void PickFrame(const AppInput& in, double dtMs, Canvas& top, Canvas& bottom);
    /// The trip screen: the expansion pack's loading picture (taxi, boat, bus, limo, Magic Town) for the
    /// destination, or for the lot being left when going home.
    static const char* TravelLoadingVariant(int destHouse, int fromHouse,
        std::optional<bool> studioFameTrack, bool magicByPhone);
    void DrawTravelLoading(int destHouse, int fromHouse, Canvas& top, Canvas& bottom,
        const char* variant = nullptr);
    static Area AreaOfHouse(int house);
    /// FIX(sims) FB1: the lot loader's current step (moves the loading screen's progress / label).
    void LotLoadStep(const std::string& step);
    void BeginLotLoading() { _LotLoadKey.clear(); _LotLoadProgress=0; }
    /// Saves the neighbourhood (Options "Save"). Returns false with Error set on failure.
    bool SaveNeighbourhood();

    NhoodModel& Model() { return _Model; }
    FrontSettings& Settings() { return _Settings; }
    unsigned OptionsTooltipDelayMs() const { return _OptionsTooltipDelayMs; }
    bool SaveSettings();
    bool ApplySettings(const FrontSettings& proposed);
    const std::string& SaveRoot() const { return _Cfg.SaveRoot; }

    /// TS1(sims): the boot loading screen with a progress line (redrawn during the blocking content boot).
    /// fraction: 0..1 of the current step (or < 0 = unknown).
    void DrawBootProgress(const std::string& text, float fraction, Canvas& top, Canvas& bottom);
    /// TS1(sims) hardware pass: the open sub screen's loading state (Create-A-Sim opening); false = no sub screen /
    /// it has none.
    bool DrawSubProgress(const std::string& text, float fraction, Canvas& top, Canvas& bottom) {
        return _State == State::SubScreen && _Sub && _Sub->DrawProgress(text, fraction, top, bottom);
    }
    bool WantsTextInput() const;
    Rect PortableReadingArea() const;
    std::optional<ConsoleTextField> ActiveConsoleTextField() const;
    bool InSubScreen() const { return _State == State::SubScreen && _Sub != nullptr; }
    /// Runs the boot to the neighbourhood screen without the intro/label animations (host scripts, tests).
    void FinishBootNow();
    void ShowSubScreen(std::unique_ptr<SubScreen> s, std::function<void()> onDone = nullptr);

    // ---- scripting (host simulator) ----
    bool ScriptLotPos(int house, int& x, int& y);
    bool ScriptPickButtonPos(const std::string& id, int& x, int& y);
    bool ScriptPickLotPos(int house, int& x, int& y);
    bool ScriptButtonPos(const std::string& id, int& x, int& y);
    std::string Describe() const;
    std::string Log;

private:
    bool ShowLotLoadingIndicator() const;
    void PaintLotLoad(const std::string& key, const char* art, Canvas& top, Canvas& bottom);
    FramePresentation _DrawnFrame;
    Config _Cfg;
    State _State = State::Intro;
    FrontSettings _Settings;
    unsigned _OptionsTooltipDelayMs = 0;
    UserDataSetup _Setup;
    NhoodModel _Model;
    IntroVideo _Video;
    bool _IntroStarted = false;  // ADDED(sims): the intro's first frame (and its sound) has started
    void EndIntro();             // ADDED(sims): stops the intro's sound
    LoadingScreen _Loading;
    float _LotLoadProgress=0; // Dual-screen progress bar.
    std::string _LotLoadKey;
    bool _BootDone = false;
    double _LastBootFrameMs = 0;
    double BootClock() const { return _Cfg.NowMs ? _Cfg.NowMs() : _Time; }
    void AdvanceBootCaption();
    std::unique_ptr<NeighbourhoodScreen> _Nhood;
    std::unique_ptr<SubScreen> _Sub;
    std::function<void()> _SubDone;
    // boot steps
    int _BootStep = 0;
    int _PendingBroken = -1;  // FIX(sims) SAVE: a neighbourhood that failed at boot (offered for restore on the map)
    int _RestoreOffer = -1;   // FIX(sims) SAVE: no neighbourhood loads at all: the error screen offers this restore
    void RestoreOfferedNeighbourhood();
    void DrawPortableError(const AppInput& in, Canvas& canvas);
    bool _ContentReady = false;
    bool BootStep(std::string& label); // returns true while steps remain
    double _Time = 0;
    std::unique_ptr<FrontDialog> _PortableErrorDialog;
    friend class NeighbourhoodScreen;
};

}}
