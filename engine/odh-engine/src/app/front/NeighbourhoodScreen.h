/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims front end — the neighbourhood screen (and Downtown / Vacation Island / Studio Town / Magic Town).
//
// TS1(sims) — FreeSims has no TS1 neighbourhood view (SimsVille/UI/Model/Neighborhood.cs is a TSO-style
// city renderer with its own content). This is the original screen rebuilt from its art and data:
//   * the map (Community/NScreen_unleashed.bmp or Nbhd/NScreen.BMP, the EP area maps) with its animation
//     layers (waves: NScreen_unleashed_waves001-006, dscreen00-04, visland_waves, Magicland waves),
//   * the lots: the house pictures saved in each HouseNN.iff (BMP_ 1024, or 512 at half size), placed at the
//     LotLocations.iff coordinates (top-left of the picture on the 800x600 map),
//   * the banner (NghUI/banner_neighborhood.bmp) with the NghUI buttons and their STR#151 tooltips,
//   * the lot popup (Nbhd/HotSpotPopupBkg.bmp + its alpha) with the STR#134 rollover texts,
//   * move in / evict / bulldoze modes and their STR#131/#132 dialogs, the family bin (FamilyPicker).
//
// Dual screen: touch screen = the whole 800x600 screen at 0.4 (map, banner and buttons where the original has
// them; the top screen's view is outlined on it); top screen = the map at its native 1:1 scale around the
// selected lot, with the popup and tooltips (a close-up "monitor" of the neighbourhood).
#pragma once
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "app/Canvas.h"
#include "app/FramePresentation.h"
#include "app/Input.h"
#include "app/front/FamilyPicker.h"
#include "app/front/FrontUI.h"
#include "app/front/NhoodModel.h"
#include "app/front/ResGraphics.h"

namespace odh_host { struct NeighborhoodAtlasFrame; }


namespace simapp { namespace front {

class FrontEnd;

class NeighbourhoodScreen {
public:
    explicit NeighbourhoodScreen(FrontEnd* fe);
    ~NeighbourhoodScreen();
    /// Loads an area (art + lots). Neighbourhood switching goes through FrontEnd/NhoodModel first.
    void Enter(Area a);
    Area CurrentArea() const { return _Area; }
    const FramePresentation& DrawnFrame() const { return _DrawnFrame; }
#ifndef __3DS__
    const odh_host::NeighborhoodAtlasFrame* AtlasFrame() const { return _AtlasFrame.get(); }
    void MaterializeAtlasFrame(Canvas&);
#endif
    void Frame(const AppInput& in, double dtMs, Canvas& top, Canvas& bottom);
    void FrameBody(const AppInput& in, double dtMs, Canvas& top, Canvas& bottom);
    void PopulateArea();
    void PopulateBeforeDowntown();
    bool _PopulatePending = false;
    /// Rebuilds the lot layer after the families changed.
    void RefreshLots();
    void OpenImport(); // TS1(sims): Import Family (.FAM)
    void SelectHouse(int house);
    /// TS1 lot selection dialogs (types 5/7/8/11/13, "Where would you like to go?"): the area's map in pick mode;
    /// a community lot tapped twice (or A) calls done(house), Return / B calls done(-1).
    void BeginPick(Area a, const std::string& title, std::function<void(int)> done);
    bool Picking() const { return (bool)_PickDone; }
    bool PickerHasAmbience() const { return Picking() && (_Area == Area::Downtown || _Area == Area::Vacation); }
    /// The touch screen without overlays (the lot loading screen dims it).
    void RedrawBottom(Canvas& bottom) { DrawBottom(bottom); }
    /// TS1(sims): frees the map art (~8 MB) while a lot is played; Enter() rebuilds it.
    void ReleaseArt() {
        SetToolMode(Mode::Normal);
        _Base = Canvas(); _MapTop = Canvas(); _MapBottom = Canvas(); _OpenPic = Canvas(); _OpenHouse = -1;
        std::vector<Canvas>().swap(_Over); std::vector<Spans>().swap(_AnimTop); std::vector<Spans>().swap(_AnimBottom);
        _HasMap = false;
#ifndef __3DS__
        _AtlasFrame.reset();
        _Original.reset();
        _DesktopMapCanvas = Canvas();
#endif
    }
    int SelectedHouse() const;
    std::string DesktopCursorPath() const;
    /// FIX(sims) SAVE: neighbourhood `index` has no usable Neighborhood.iff: explain it and offer to copy that one
    /// neighbourhood again from the install (UserDataSetup::RestoreFromInstall); never an empty neighbourhood.
    void OfferRestore(int index);

    // ---- scripting ----
    bool LotPos(int house, int& x, int& y) const;
    bool ButtonPos(const std::string& id, int& x, int& y);
    std::string Describe() const;

    FrontDialog Dialog;
    FamilyPicker Picker;

private:
    FramePresentation _DrawnFrame;
    void RecordDrawnFrame(bool modalDrawn);
    FrontEnd* _FE;
#ifndef __3DS__
    struct DesktopPresentation;
    std::shared_ptr<DesktopPresentation> _Original;
    std::shared_ptr<odh_host::NeighborhoodAtlasFrame> _AtlasFrame;
    std::uint64_t _AtlasGeneration=0;
    bool _AtlasWarmPending=true;
    Canvas _DesktopMapCanvas;
    int _DesktopMapX = 0, _DesktopMapY = 0;
    void PrepareDesktopPresentation();
    void FrameDesktop(const AppInput&,Canvas&,double dtMs=0);
#endif
    Area _Area = Area::Neighbourhood;
    struct Spans {
        int W = 0;
        std::vector<uint32_t> Start;
        std::vector<uint16_t> Len;
        std::vector<uint32_t> Px;
        void Build(const Canvas& c, int ox, int oy, int w, int h); // runs of non-transparent pixels of c placed at (ox,oy)
        void Draw(Canvas& dst, int camX, int camY) const;          // dst window starts at (camX, camY) in map space
    };
    Canvas _Base;                    // 800x600 map with the under layers
    std::vector<Canvas> _Over;       // layers above the lots
    Canvas _MapTop, _MapBottom;      // + lots (1:1 and 0.4)
    Canvas _OpenPic;                 // FIX(sims) FB1: the selected house without its roof (BMP_ 512)
    int _OpenHouse = -1;
    std::vector<Spans> _AnimTop, _AnimBottom;
    int _AnimMs = 250;
    Canvas _Banner, _Popup, _CurrentBtn, _PopupPortraitFrame;
    std::vector<UIButton> _Buttons;
    bool _HasMap = false;
    bool _CompactImportAvailable = false;

    int _Sel = -1;                   // index into Model().Lots
    int _CompactPressedHouse = -1;
    float _CamX = 200, _CamY = 180;  // top-left of the top screen's window into the map
    bool _ManualCam = false;
    enum class Mode { Normal, MoveIn, Evict, Rezone } _Mode = Mode::Normal;
    void SetToolMode(Mode mode);
    int16_t _MovingFamily = -1;
    std::string _Tip;
    double _TipTime = 0, _Time = 0;
    int _PopupHouse = -1, _PopupPage = 0, _PopupPages = 1;
    double _PressT = 0;

    void BuildArt();
    void BuildButtons();
    void RefreshCompactImportAvailability();
    void UpdateCompactButtonStates();
    void Composite();
    int LotAtBottom(int x, int y) const;
    void Activate(int lotIndex);
    void AdvanceImportQueue();
    void ConfirmQueuedEditorLotImport(const std::string& path);
    void ConfirmQueuedFamilyImport(const std::string& path);
    struct ImportEntry { std::string Path; bool Family; };
    std::deque<ImportEntry> _ImportQueue;
    bool _MagicFamilyPlaced = false;
    int _ImportPreviewHouse = -1;
    void TryMoveIn(int16_t family, int house);
    void TryEvict(int house);
    void TryRezone(int house);
    void EnterLot(int house);
    void OpenPicker(int targetHouse);
    void OnButton(const std::string& id, bool quitShortcut = false);
    void SwitchNeighbourhood(int dir);
    void GoToNeighbourhood(int n); // FIX(sims) SAVE: Switch + the broken-file offer
    void DrawTop(Canvas& top);
    bool DrawBottom(Canvas& bottom);
    std::string LotRollover(const LotInfo& lot,bool desktop,bool picking);
    void DrawPopup(Canvas& top, const LotInfo& lot, int sx, int sy);
    void Tip(const std::string& t) { _Tip = t; _TipTime = 2500; }
    void Sound(const char* name);
    bool _SuppressTap = false;
    std::function<void(int)> _PickDone;
    std::string _PickTitle;
    int _CompactDestinationFilter = -1;
    int _CompactFilterCursor = 0;
    int _CompactFilterPressed = -1;
    bool _CompactFiltersOpen = false;
    bool CompactDestinationInput(const AppInput& in);
    void DrawCompactDestinationFilters(Canvas& canvas);
    void FinishPick(int house);
};

/// Scrolling credits (STR#163 'credits'), from the logo button.
class CreditsScreen;

}}
