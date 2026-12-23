/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims front end — shared widgets drawn with the original art: 9-slice panels (NScreenDialogTiler /
// HotspotPopupTiler), the generic TS1 text button (Shared/Sys/WinBtn.BMP, 3-sliced like FreeSims UIButton with
// Width set), and the modal message box of the neighbourhood screens (EvictModeStrs / MoveInModeStrs dialogs).
#pragma once
#include <functional>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "app/Canvas.h"
#include "app/Input.h"
#include "app/front/ResGraphics.h"
#include "app/front/TS1Font.h"
#ifndef __3DS__
#include "odh/bitmap.hpp"
namespace odh_host { struct NeighborhoodAtlasFrame; }
#endif

namespace simapp { namespace front {

/// TS1 UI colours (text colours of the original neighbourhood/option panels).
namespace col {
    static const uint32_t Text      = 0xFFFFFFFFu;            // white
    static const uint32_t TextBlue  = 0xFFF0E0A0u;            // light blue (R A0 G E0 B F0)
    static const uint32_t TextGold  = 0xFF60D8FFu;            // gold/yellow (FF D8 60)
    static const uint32_t TextDim   = 0xFFC8A890u;            // (90 A8 C8)
    static const uint32_t Shadow    = 0xC0200800u;            // dark navy shadow
    static const uint32_t Navy      = 0xFF500A00u;            // (00 0A 50) panel blue
    static const uint32_t Highlight = 0xFFFFFF00u;            // cyan (00 FF FF)
}

/// Stretches a tile image over r keeping a `border`-pixel frame (corners unscaled).
void NineSlice(Canvas& dst, const Canvas& tile, const Rect& r, int border);
/// Original PC dialog frame: 12px tiles, with corners kept at authored size.
void DrawOriginalDialogPanel(Canvas& dst, const Rect& r);

/// Shared art, loaded once (scaled for the touch screen where noted).
struct FrontArt {
    Canvas DialogTiler;   // Nbhd/NScreenDialogTiler.TGA (42x42)
    Canvas PopupTiler;    // Nbhd/HotspotPopupTiler.TGA (111x111)
    Canvas NativeWinBtn;  // Untouched 260x33 strip for the PC UI.
    Canvas OriginalDialogTiles; // CPanel/Backgrounds/PopupInfoTiles.bmp, 36x36.
    Canvas WinBtn;        // Shared/Sys/WinBtn.BMP 4 frames (65x33 each), scaled 0.6
    Canvas RadioBtn;      // Native six-frame CPanel/Buttons/optradio.bmp, 20x20 per state.
    Canvas CheckBtn;      // Shared/Sys/CheckBtnNew.BMP 6 frames (28x28)
    bool Loaded = false;
    void Load(const ResGraphics& ui);
    static FrontArt& Get();
};

/// A text button on the WinBtn art. Frame 0 normal, 1 pressed, 2 lit, 3 disabled (FreeSims UIButton).
struct TextButton {
    Rect R;
    std::string Label, Id;
    bool Disabled = false, Selected = false;
    bool Update(const AppInput& in); // true on click
    void Draw(Canvas& c, bool utf8 = false) const;
    bool Pressed() const { return _Down && _Over; }
    bool Hovered() const { return _Over; }
private:
    bool _Down = false, _Over = false;
};

// Edits a complete UTF-8 field through bounded native keyboard transactions.
class PagedTextEdit {
public:
    static constexpr unsigned DefaultPageBytes = 512;
    // libnx prefills at most 249 UTF-16 units. A UTF-8 byte cap bounds the units too.
    static constexpr unsigned SwitchPageBytes = 240;
#ifdef __SWITCH__
    static constexpr unsigned NativePageBytes = SwitchPageBytes;
#else
    static constexpr unsigned NativePageBytes = DefaultPageBytes;
#endif
    void Start(std::string label, const std::string& value, unsigned maxBytes, bool multiline,
               unsigned pageBytes = NativePageBytes, unsigned maxCharacters = 0);
    bool IsOpen() const { return !_Pages.empty(); }
    void Close();
    void Draw(Canvas& c, bool desktop);
    Rect ReadingArea() const {
        if (IsOpen() && !_Editing && _MaxFirstLine > 0) return _ReadingArea;
        return {};
    }
    std::optional<ConsoleTextField> ActiveConsoleTextField() const;
    std::optional<AppInput::ConsoleTextResult> Update(const AppInput& in, bool systemKeyboard);
private:
    unsigned _PageBytes = NativePageBytes;
    std::string _Label;
    std::vector<std::string> _Pages;
    std::array<TextButton,5> _Buttons;
    std::array<TextButton,2> _ScrollButtons;
    size_t _Page = 0;
    unsigned _MaxBytes = 0, _MaxCharacters = 0;
    bool _Multiline = false;
    bool _Editing = false;
    bool _TooLong = false;
    Rect _ReadingArea;
    int _FirstLine = 0, _MaxFirstLine = 0;
    unsigned RoomForPage() const;
    unsigned KeyboardLimit() const;
    std::size_t CharacterRoomForPage() const;
    bool CanEditPage() const;
    bool CanAppendPage() const;
    void AppendPages(std::string_view text, std::vector<std::string>& pages) const;
    void SetPage(std::string text);
};

/// Modal message box (title, message, 1-3 buttons) drawn on the touch screen.
class FrontDialog {
public:
    bool Open = false;
    std::string Title, Message;
    std::vector<TextButton> Buttons; // ids "0","1","2"
    std::function<void(int)> OnResult;
    std::vector<TextButton> Choices;
    int SelectedChoice = 0;
    bool PortableKeyboard = false;
    unsigned KeyboardPageBytes = PagedTextEdit::NativePageBytes;

    void Show(const std::string& title, const std::string& message, const std::vector<std::string>& buttons,
        std::function<void(int)> onResult, int cancelButton = -1, const std::string& illustration = {});
    void ShowConfirmation(const std::string& title, const std::string& message,
        const std::vector<std::string>& buttons, std::function<void(int)> onResult);
    void ShowChoice(const std::string& title,const std::string& message,
        const std::vector<std::string>& choices,const std::vector<std::string>& buttons,
        std::function<void(int,int)> onResult);
    // Editable fields and result values use UTF-8.
    void ShowLotDetails(const std::string& title, const std::string& description,
        const std::string& message, const std::vector<std::string>& buttons,
        std::function<void(int,const std::string&,const std::string&)> onResult);
#ifndef __3DS__
    void SetIllustration(odh::BitmapImage image) { _Illustration = std::move(image); }
#endif
    void SetCompactIllustration(Canvas image) { _CompactIllustration = std::move(image); }
    bool WantsTextInput() const { return Open && _LotDetails && _LotDetails->Focus >= 0 && !_PagedText.IsOpen(); }
    Rect ReadingArea() const;
    std::optional<ConsoleTextField> ActiveConsoleTextField() const;
    /// Feeds input; returns true when the dialog consumed it.
    bool Update(const AppInput& in);
    /// Returns whether this dialog reached its drawing path in this call.
    bool Draw(Canvas& c);
#ifndef __3DS__
    bool DrawAtlas(odh_host::NeighborhoodAtlasFrame&);
#endif
    bool ButtonPos(int index, int& x, int& y) const;
private:
#ifndef __3DS__
    bool DrawDesktopMessage(Canvas*,odh_host::NeighborhoodAtlasFrame*);
#endif
    struct LotDetails {
        std::array<std::string,2> Values;
        std::array<Rect,2> Fields;
        int Focus = -1;
        std::size_t Cursor = 0;
        std::size_t FirstTitleByte = 0;
        int FirstDescriptionLine = 0;
        int MaxDescriptionLine = 0;
        bool RevealCursor = false;
    };
    bool UpdateLotDetails(const AppInput& in);
    void DrawLotDetails(Canvas& c);
    std::optional<LotDetails> _LotDetails;
    PagedTextEdit _PagedText;
    Rect _DetailsUp, _DetailsDown;
    std::optional<std::array<int,2>> _Pointer;
    Canvas _CompactIllustration;
    Rect _ScrollUp{}, _ScrollDown{};
    Rect _ReadingArea{};
#ifndef __3DS__
    std::optional<odh::BitmapImage> _Illustration;
#endif
    int _FirstLine = 0, _MaxFirstLine = 0;
    int _CancelButton = -1;
    bool _Desktop = false;
    bool _Confirmation = false;
};

}}
