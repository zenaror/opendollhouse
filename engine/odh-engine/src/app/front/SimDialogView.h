/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims front end — the SimAntics dialogs of a lot (the TS1 dialog primitive: the carpool, letters, the
// welcome / help dialogs, object messages) drawn with the original dialog art on both screens.
//
// TS1(sims): FreeSims shows VMDialogInfo in its TSO UIAlert. The Sims 1 dialog is a dark blue box tiled from
// Shared/Dlg/Gendlg.bmp with the caller's picture on the left (the object's catalogue picture, or the Sim's face),
// the title, the message and Yes / No / Cancel on Shared/Sys/WinBtn.BMP buttons (STR#152 defaults).
// Dual screen: the top screen shows the whole dialog large over the dimmed lot (readable messages, the picture),
// the touch screen repeats the title and holds the big buttons. A = first button, B = the last one.
// The lot selection dialogs (types 5/7/8/11/13) are not drawn here: the App opens the destination map instead
// (front/AppFlow.cpp, NeighbourhoodScreen::BeginPick).
#pragma once
#include <array>
#include <vector>
#include "app/Canvas.h"
#include "app/front/CompactText.h"
#include "app/Input.h"
#include "app/front/FrontUI.h"

namespace FSO { namespace SimAntics { class VMEntity; } }
namespace FSO { namespace SimAntics { namespace Model { namespace TSOPlatform { class VMAsyncState; } } } }
namespace simapp {
class LotSession;
class LotScreen;
struct PendingDialog;
namespace front {

class SimDialogView {
public:
    /// Input for the first pending dialog. Returns true when a dialog is shown (the lot UI gets no input then).
    bool Update(LotSession& s, const AppInput& in);
    std::optional<ConsoleTextField> ActiveConsoleTextField(const LotSession& s) const;
    /// Draws the first pending dialog; returns whether its presentation was drawn.
    /// Queue presence alone does not establish this (a pet choice may be stale).
    bool Draw(LotSession& s, LotScreen& lot, Canvas& top, Canvas& bottom);
    static bool IsLotSelection(uint8_t type) { return type == 5 || type == 7 || type == 8 || type == 11 || type == 13; }
    bool ButtonPos(int index, int& x, int& y) const;
    bool PendingHelpOnly() const { return _DesktopWidth ? _DesktopType == 4 && !_DesktopHelpOpen && _DesktopHelpButton.Width > 0 : _CompactDialogId && _CompactHelpButton.Width && !_CompactHelpOpen; }
    bool UsesPagedTextInput() const { return _UsePagedText; }
    Rect ReadingArea() const { return _ReadingArea; }

private:
    int _DesktopWidth = 0, _DesktopButtonY = 0, _DesktopPanelWidth = 0;
    int _DesktopFirstLine = 0, _DesktopMaxFirstLine = 0;
    Rect _ReadingArea{};
    std::string _DesktopMessageIdentity;
    std::vector<uint8_t> _IndexedBytes;
    Canvas _IndexedIcon;
    Canvas _TutorialLogo;
    uint8_t _TutorialLogoLanguage = 0;
    Canvas _RelationshipIcon;
    uint32_t _NeighborPopupGUID = 0;
    Canvas _NeighborPopupIcon;
    uint32_t _DialogObjectPictureGUID = 0;
    Canvas _DialogObjectPicture;
    Canvas _DesktopHelpButton;
    Canvas _SituationHelpButton;
    const FSO::SimAntics::VMEntity* _SituationHelpTarget = nullptr;
    Rect _SituationHelpRect{};
    bool _SituationHelpPressed = false;
    uint64_t _CompactDialogId = 0;
    std::string _CompactMessage;
    int _CompactFirstLine = 0, _CompactLastPage = 0, _CompactPageLines = 0;
    Rect _CompactPrevious{}, _CompactNext{}, _CompactLessonToggle{};
    int _CompactPagePressed = -1;
    bool _CompactLessonOpen = true;
    Canvas _CompactHelpButton;
    Rect _CompactHelpRect{};
    bool _CompactHelpOpen = false, _CompactHelpPressed = false, _CompactHelpArtPending = false;
    int _CompactCaller = -1, _CompactType = -1;
    bool _CompactBlocking = false, _CompactTutorial = false;
    bool UpdateCompactPage(uint64_t dialogId, const AppInput&, bool modal);
    bool _DesktopHelpOpen = false;
    Rect _DesktopTutorialToggle{}, _DesktopTutorialCard{};
    bool _DesktopTutorialTogglePressed = false;
    std::string _DesktopInput;
    bool _ConsoleTextDismissed = false;
    bool _UsePagedText = false;
    PagedTextEdit _PagedInput;
    uint64_t _PagedInputOwner = 0;
    int _DesktopPressed=-1;
    std::vector<std::pair<size_t,Rect>> _DesktopChoiceRects;
    uint8_t _DesktopType=0;
    int _PhoneSelected = -1;
    int _PhoneFirst = 0;
    uint32_t _PhonePortraitGUID = 0;
    Canvas _PhonePortrait;
    std::weak_ptr<FSO::SimAntics::Model::TSOPlatform::VMAsyncState> _PhoneWait;
    bool DrawCompactPhonebook(LotSession& s, Canvas& canvas);
    bool UpdateCompactPhonebook(LotSession& s, const AppInput& in);
    int _PetAvatar = 0, _PetIndex = 0, _PetRendered = -1;
    std::weak_ptr<FSO::SimAntics::Model::TSOPlatform::VMAsyncState> _PetWait;
    Canvas _PetPreview;
    bool DrawPetChoice(LotSession& s, Canvas& top, Canvas& bottom);
    bool UpdatePetChoice(LotSession& s, const AppInput& in);
    bool DrawDesktop(LotSession& s, LotScreen& lot, Canvas& canvas);
    const Canvas* SelectPopupArt(LotSession&, LotScreen&, const PendingDialog&, bool desktop, bool refresh, bool& face);
    std::vector<TextButton> _Btns;
    std::vector<int> _Codes;
    Canvas _Tile;
    bool _TileLoaded = false;
    void Layout(LotSession& s);
    // Cache only the visible thumbnail page and the selected Sim's pose.
    std::vector<std::string> _Outfits;
    std::array<Canvas, 8> _OutfitThumbs;
    Canvas _OutfitPreview;
    int _OutfitSel = -1, _OutfitThumbPage = -1, _OutfitRendered = -1, _OutfitPressed = -1;
    int16_t _OutfitAvatar = -1, _OutfitType = -1;
    bool _CompactClothesOpen = false, _OutfitReady = false;
    void ResetClothes();
    void LoadOutfits(LotSession& s);
    bool UpdateClothes(LotSession& s, const AppInput& in);
    void DrawClothes(LotSession& s, Canvas& top, Canvas& bottom);
    int _SpellPage = 0, _SpellSel = 0;
    int _SpellDetailLine = 0, _SpellDetailLast = 0, _SpellIconRecipe = -1;
    int _SpellDescriptionWidth = 0;
    std::string _CompactBookIdentity;
    std::weak_ptr<FSO::SimAntics::Model::TSOPlatform::VMAsyncState> _CompactBookWait;
    int _CompactBookPressed = -1;
    std::array<Canvas, 3> _SpellIcons;
    std::array<std::vector<UTF8Line>, 3> _SpellIngredientNames;
    std::vector<UTF8Line> _SpellDescription;
    bool UpdateSpellbook(LotSession& s, const AppInput& in);
    void DrawSpellbook(LotSession& s, Canvas& top, Canvas& bottom);
};

}}
