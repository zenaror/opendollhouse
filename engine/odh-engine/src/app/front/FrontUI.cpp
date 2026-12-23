/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims front end — see FrontUI.h. TS1(sims).
#include "app/front/CompactControlText.h"
#include "app/front/FrontUI.h"
#include "app/front/UTF8Grapheme.h"
#include <iterator>
#include "app/front/CompactText.h"
#include "app/cas/CASTextInput.h"
#include "app/front/FrontStrings.h"
#include "app/Font.h"
#include "app/ui/OriginalTextEncoding.h"
#include "simantics/VM.h"
#include <algorithm>
#include <utility>
#ifndef __3DS__
#include "original_win_button.hpp"
#include "neighborhood_presentation.hpp"
#include "app/ui/OriginalDialogArt.h"
#include "app/ui/OriginalTextBackend.h"
#endif

namespace simapp { namespace front {

void NineSlice(Canvas& dst, const Canvas& tile, const Rect& r, int b) {
    if (tile.Width <= 0 || r.W <= 0 || r.H <= 0) return;
    int tw = tile.Width, th = tile.Height;
    b = std::min(b, std::min(tw / 2, th / 2));
    b = std::min(b, std::min(r.W / 2, r.H / 2));
    for (int y = 0; y < r.H; y++) {
        int dy = r.Y + y;
        if (dy < 0 || dy >= dst.Height) continue;
        int sy;
        if (y < b) sy = y;
        else if (y >= r.H - b) sy = th - (r.H - y);
        else sy = b + (int)((int64_t)(y - b) * (th - 2 * b) / std::max(1, r.H - 2 * b));
        const uint32_t* row = &tile.Px[(size_t)sy * tw];
        uint32_t* out = &dst.Px[(size_t)dy * dst.Width];
        for (int x = 0; x < r.W; x++) {
            int dx = r.X + x;
            if (dx < 0 || dx >= dst.Width) continue;
            int sx;
            if (x < b) sx = x;
            else if (x >= r.W - b) sx = tw - (r.W - x);
            else sx = b + (int)((int64_t)(x - b) * (tw - 2 * b) / std::max(1, r.W - 2 * b));
            Canvas::BlendPx(out[dx], row[sx]);
        }
    }
}

FrontArt& FrontArt::Get() {
    static FrontArt a;
    return a;
}

void FrontArt::Load(const ResGraphics& ui) {
    if (Loaded) return;
    ui.Load("Nbhd/NScreenDialogTiler.TGA", DialogTiler, false);
    ui.Load("Nbhd/HotspotPopupTiler.TGA", PopupTiler, false);
    ui.Load("Shared/Sys/CheckBtnNew.BMP", CheckBtn);
    ui.Load("CPanel/Buttons/optradio.bmp", RadioBtn);
    ui.Load("CPanel/Backgrounds/PopupInfoTiles.bmp", OriginalDialogTiles);
    Canvas btn;
    if (ui.Load("Shared/Sys/WinBtn.BMP", btn)) {
        NativeWinBtn=btn;
        // scale each of the 4 frames to 0.6 (65x33 -> 39x20)
        int fw = btn.Width / 4, fh = btn.Height;
        int dw = (int)(fw * 0.6f + 0.5f), dh = (int)(fh * 0.6f + 0.5f);
        WinBtn.Resize(dw * 4, dh);
        for (auto& p : WinBtn.Px) p = 0;
        for (int f = 0; f < 4; f++) {
            Canvas fr, sc;
            Crop(btn, fr, f * fw, 0, fw, fh);
            Resample(fr, sc, dw, dh);
            for (int y = 0; y < dh; y++) std::copy(sc.Px.begin() + (size_t)y * dw, sc.Px.begin() + (size_t)(y + 1) * dw, WinBtn.Px.begin() + (size_t)y * WinBtn.Width + f * dw);
        }
    }
    Loaded = true;
}

// ---------------------------------------------------------------- TextButton

bool TextButton::Update(const AppInput& in) {
    if (Disabled) { _Down = false; return false; }
    bool inside = R.Contains(in.TouchX, in.TouchY);
    if(in.DesktopPointer)_Over=inside;
    if (in.TouchDown && inside) { _Down = true; _Over = true; }
    if (_Down && in.Touching) _Over = inside;
    if (_Down && in.TouchUp) { _Down = false; _Over = false; return inside; }
    if (!in.Touching && !in.TouchUp) _Down = false;
    return false;
}

void TextButton::Draw(Canvas& c, bool utf8) const {
    auto& art = FrontArt::Get();
    const bool desktop=c.Width>=640;
    const auto& buttonArt=desktop?art.NativeWinBtn:art.WinBtn;
    int frame = Disabled ? 3 : (Selected ? 1 : ((_Down && _Over) ? (desktop?1:2) : (desktop && _Over ? 2 : 0)));
    if (buttonArt.Width > 0) {
        // 3-slice (C# UIButton.Draw with Width set: left third, stretched centre, right third)
        int fw = buttonArt.Width / 4, fh = buttonArt.Height, third = fw / 3;
        Canvas frameImg;
        Crop(buttonArt, frameImg, frame * fw, 0, fw, fh);
        int y0 = R.Y + (R.H - fh) / 2;
        for (int y = 0; y < fh; y++) {
            int dy = y0 + y;
            if (dy < 0 || dy >= c.Height) continue;
            for (int x = 0; x < R.W; x++) {
                int sx;
#ifndef __3DS__
                if(desktop && buttonArt.Width==260 && fh==33 && R.W>=65)
                    sx=odh_host::original_win_button_source_x(x,R.W);
                else
#endif
                if (x < third) sx = x;
                else if (x >= R.W - third) sx = fw - (R.W - x);
                else sx = third + (x - third) % std::max(1, fw - 2 * third);
                int dx = R.X + x;
                if (dx < 0 || dx >= c.Width) continue;
                Canvas::BlendPx(c.Px[(size_t)dy * c.Width + dx], frameImg.Px[(size_t)y * fw + std::clamp(sx,0,fw-1)]);
            }
        }
    } else {
        c.FillRoundRect(R, 6, Disabled ? RGBA(40, 50, 80) : RGBA(30, 80, 150));
        c.StrokeRoundRect(R.X, R.Y, R.W, R.H, 6, RGBA(120, 170, 230));
    }
    uint32_t tc = Disabled ? RGBA(120, 130, 160) : (frame == 2 ? RGBA(0, 255, 255) : RGBA(255, 255, 255));
    const auto size=TS1Size::S10;
    if(desktop && (Selected || _Over))tc=RGBA(255,255,0);
#ifndef __3DS__
    if(desktop){
        auto frame=original::Raster(c);odh_host::TextOverlayStyle style;
        style.x=R.X;style.y=R.Y;style.width=R.W;style.height=R.H;
        style.padding=2;style.font_size_px=15;style.centered=true;
        style.foreground={uint8_t(tc),uint8_t(tc>>8),uint8_t(tc>>16),uint8_t(tc>>24)};
        style.background={0,0,0,0};
        (void)odh_host::draw_text_overlay(frame,utf8 ? Label : original::UIString(Label),original::TextLanguage(),style);
        original::Copy(frame,c);return;
    }
#endif
    if (utf8) TextCenteredUTF8(c, size, R, FitUTF8(size, original::UIString(Label), R.W - 10), tc, RGBA(0, 0, 40, 200));
    else TextCentered(c, size, R, Fit(size, Label, R.W - 10), tc, RGBA(0, 0, 40, 200));
}

void DrawOriginalDialogPanel(Canvas& dst, const Rect& r) {
    const auto& tile=FrontArt::Get().OriginalDialogTiles;
    if(tile.Width!=36 || tile.Height!=36 || r.W<24 || r.H<24)return;
    const int xs[]={r.X,r.X+12,r.Right()-12,r.Right()};
    const int ys[]={r.Y,r.Y+12,r.Bottom()-12,r.Bottom()};
    for(int row=0;row<3;++row)for(int col=0;col<3;++col)
        for(int y=ys[row];y<ys[row+1];y+=12)for(int x=xs[col];x<xs[col+1];x+=12)
            for(int py=0;py<std::min(12,ys[row+1]-y);++py)
                for(int px=0;px<std::min(12,xs[col+1]-x);++px)
                    dst.Blend(x+px,y+py,tile.Px[size_t(row*12+py)*36+col*12+px]);
}

// ---------------------------------------------------------------- FrontDialog

void FrontDialog::Show(const std::string& title, const std::string& message,
        const std::vector<std::string>& buttons, std::function<void(int)> onResult, int cancelButton,
        const std::string& illustration) {
    Title = title; Message = message;
    _Confirmation = false;
    _LotDetails.reset();
    _PagedText.Close();
    _DetailsUp = _DetailsDown = {};
    _FirstLine=_MaxFirstLine=0;
    _ScrollUp = _ScrollDown = {};
    Choices.clear();SelectedChoice=0;
    Buttons.clear();
    for (size_t i = 0; i < buttons.size(); i++) { TextButton b; b.Label = buttons[i]; b.Id = std::to_string(i); Buttons.push_back(b); }
    OnResult = onResult;
    _CancelButton = cancelButton;
    _CompactIllustration = {};
    if (!illustration.empty()) {
        ResGraphics::Get().Load(illustration, _CompactIllustration);
    }
#ifndef __3DS__
    _Illustration.reset();
    if (_CompactIllustration.Width) _Illustration.emplace(original::Bitmap(_CompactIllustration));
#endif
    Open = true;
}

void FrontDialog::ShowConfirmation(const std::string& title, const std::string& message,
        const std::vector<std::string>& buttons, std::function<void(int)> onResult) {
    Show(title, message, buttons, std::move(onResult));
    _Confirmation = true;
}

void FrontDialog::ShowChoice(const std::string& title,const std::string& message,
        const std::vector<std::string>& choices,const std::vector<std::string>& buttons,
        std::function<void(int,int)> onResult) {
    Show(title,message,buttons,[this,onResult](int result){if(onResult)onResult(result,SelectedChoice);});
    // DVD sampled residential and community lots both start at Residential.
    for(std::size_t i=0;i<choices.size();++i){TextButton b;b.Label=choices[i];Choices.push_back(b);}
}

void FrontDialog::ShowLotDetails(const std::string& title, const std::string& description,
        const std::string& message, const std::vector<std::string>& buttons,
        std::function<void(int,const std::string&,const std::string&)> onResult) {
    Show({}, message, buttons, [this, onResult = std::move(onResult)](int result) {
        auto details = std::move(*_LotDetails);
        _LotDetails.reset();
        if (onResult) onResult(result, details.Values[0], details.Values[1]);
    });
    _LotDetails.emplace();
    _LotDetails->Values = {title, description};
}

static size_t PreviousTextCharacter(const std::string& text, size_t offset) {
    if (offset == 0) return 0;
    --offset;
    while (offset > 0 && (uint8_t(text[offset]) & 0xc0) == 0x80) --offset;
    return offset;
}

static size_t NextTextCharacter(const std::string& text, size_t offset) {
    if (offset >= text.size()) return text.size();
    ++offset;
    while (offset < text.size() && (uint8_t(text[offset]) & 0xc0) == 0x80) ++offset;
    return offset;
}

void PagedTextEdit::Start(std::string label, const std::string& value, unsigned maxBytes, bool multiline,
                          unsigned pageBytes, unsigned maxCharacters) {
    Close();
    _PageBytes = std::max(4u, pageBytes);
    _Label = std::move(label);
    _MaxBytes = maxBytes;
    _MaxCharacters = maxCharacters;
    _Multiline = multiline;
    AppendPages(value, _Pages);
    if (_Pages.empty()) _Pages.emplace_back();
}

void PagedTextEdit::AppendPages(std::string_view text, std::vector<std::string>& pages) const {
    while (!text.empty()) {
        size_t bytes = 0;
        do {
            const auto cluster = UTF8GraphemeLength(text.substr(bytes));
            if (bytes && cluster > _PageBytes - bytes) break;
            bytes += cluster;
        } while (bytes < text.size() && bytes < _PageBytes);
        pages.emplace_back(text.substr(0, bytes));
        text.remove_prefix(bytes);
    }
}

void PagedTextEdit::Close() {
    _Pages.clear();
    _Buttons = {};
    _ScrollButtons = {};
    _Page = 0;
    _Editing = _TooLong = false;
    _ReadingArea = {};
    _FirstLine = _MaxFirstLine = 0;
}

unsigned PagedTextEdit::RoomForPage() const {
    size_t other = 0;
    for (size_t i = 0; i < _Pages.size(); ++i)
        if (i != _Page) other += _Pages[i].size();
    return other >= _MaxBytes ? 0 : unsigned(_MaxBytes - other);
}

std::size_t PagedTextEdit::CharacterRoomForPage() const {
    std::size_t other = 0;
    for (size_t i = 0; i < _Pages.size(); ++i)
        if (i != _Page) other += cas::UTF8Characters(_Pages[i]);
    return other < _MaxCharacters ? _MaxCharacters-other : 0;
}

bool PagedTextEdit::CanAppendPage() const {
    const auto& page = _Pages[_Page];
    return !page.empty() && page.size() < RoomForPage() &&
        (!_MaxCharacters || cas::UTF8Characters(page) < CharacterRoomForPage());
}

bool PagedTextEdit::CanEditPage() const {
    // Preserve an indivisible cluster that exceeds the conservative native
    // prefill limit. The player can read and submit it without truncation.
    return _Pages[_Page].size() <= _PageBytes && RoomForPage() != 0;
}

unsigned PagedTextEdit::KeyboardLimit() const {
    // Leave editing room when the prefill reaches the page boundary. Three
    // bytes may be unused on a final UTF-8 page. An earlier page may leave
    // more space unused to keep the next grapheme intact.
    const auto nearBoundary = _Pages[_Page].size() + 3 >= _PageBytes;
    return std::min(RoomForPage(),
                    nearBoundary || _Page + 1 < _Pages.size() ? 2 * _PageBytes : _PageBytes);
}

void PagedTextEdit::SetPage(std::string text) {
    text.erase(std::remove_if(text.begin(), text.end(), [this](uint8_t byte) {
        return byte < 32 && (!_Multiline || byte != '\n');
    }), text.end());
    const auto byteRoom = RoomForPage();
    const auto keyboardLimit = KeyboardLimit();
    if (!FSO::SimAntics::VM::IsTS1TextInputValid(text) || cas::UTF8Characters(text) > keyboardLimit) {
        _TooLong = true;
        return;
    }
    if (_MaxCharacters)
        text = cas::LimitEditedText(_Pages[_Page], std::move(text), CharacterRoomForPage());
    text = cas::LimitEditedText(_Pages[_Page], std::move(text), byteRoom, cas::TextUnits::Bytes);
    _TooLong = text.size() > byteRoom;
    if (_TooLong) return;
    // Recompute both seams: a mark added at either edge can join a grapheme
    // that was on another page. Resume at the edited logical byte position.
    std::string field;
    size_t editedOffset = 0;
    for (size_t i = 0; i < _Pages.size(); ++i) {
        if (i == _Page) {
            editedOffset = field.size();
            field += text;
        } else {
            field += _Pages[i];
        }
    }
    _Pages.clear();
    AppendPages(field, _Pages);
    if (_Pages.empty()) _Pages.emplace_back();
    _Page = 0;
    while (_Page + 1 < _Pages.size() && editedOffset >= _Pages[_Page].size())
        editedOffset -= _Pages[_Page++].size();
}

std::optional<ConsoleTextField> PagedTextEdit::ActiveConsoleTextField() const {
    if (!IsOpen() || !_Editing) return {};
    return ConsoleTextField{this, _Pages[_Page], KeyboardLimit(), _Multiline};
}

std::optional<AppInput::ConsoleTextResult> PagedTextEdit::Update(const AppInput& in, bool systemKeyboard) {
    if (!IsOpen()) return {};
    if (in.ConsoleText && _Editing) {
        _Editing = false;
        if (in.ConsoleText->Accepted) SetPage(in.ConsoleText->Value);
        return {};
    }
    if (in.PointerCancelled) {
        AppInput cancel;
        cancel.DesktopPointer = true;
        cancel.TouchX = cancel.TouchY = -1;
        for (auto& button : _Buttons) button.Update(cancel);
        for (auto& button : _ScrollButtons) button.Update(cancel);
        return {};
    }
    if (_Editing) return {};
    const int scroll = in.ReadingScroll + (_ReadingArea.Contains(in.TouchX, in.TouchY) ? in.WheelY : 0);
    const int direction = ((in.Down & BTN_DOWN) != 0) - ((in.Down & BTN_UP) != 0);
    const bool up = _ScrollButtons[0].Update(in);
    const bool down = _ScrollButtons[1].Update(in);
    _FirstLine = std::clamp(_FirstLine - scroll * 3 + direction + 3 * (int(down) - int(up)),
                            0, _MaxFirstLine);
    const size_t previousPage = _Page;
    enum Control { Previous, Next, Edit, Apply, Cancel };
    int target = -1;
    for (size_t i = 0; i < _Buttons.size(); ++i)
        if (_Buttons[i].Update(in)) target = int(i);
    if ((in.Down & BTN_LEFT) || in.DesktopAction == DesktopCommand::SpeedNormal) target = Previous;
    if ((in.Down & BTN_RIGHT) || in.DesktopAction == DesktopCommand::SpeedFast) target = Next;
    if ((in.Down & BTN_A) || in.DesktopAction == DesktopCommand::Live) target = Edit;
    if ((in.Down & BTN_X) || in.DesktopAction == DesktopCommand::Buy) target = Apply;
    if ((in.Down & BTN_B) || in.TextCancel) target = Cancel;
    if (target == Previous && _Page) { --_Page; _TooLong = false; }
    if (target == Next) {
        if (_Page + 1 < _Pages.size()) ++_Page;
        else if (CanAppendPage()) {
            _Pages.emplace_back();
            ++_Page;
        }
        _TooLong = false;
    }
    if (_Page != previousPage) {
        _FirstLine = _MaxFirstLine = 0;
        _ScrollButtons = {};
    }
    if (target == Edit && CanEditPage()) {
        if (!systemKeyboard) _Editing = true;
        else {
            cas::CASTextRequest request;
            request.Hint = _Label;
            request.Initial = _Pages[_Page];
            request.MaxLength = KeyboardLimit();
            request.Multiline = _Multiline;
            request.AllowEmpty = request.UTF8 = true;
            std::string value;
            if (cas::CASSystemKeyboard(request, value)) SetPage(std::move(value));
        }
    }
    if (target == Cancel) {
        Close();
        return AppInput::ConsoleTextResult{};
    }
    if (target == Apply && !_TooLong) {
        AppInput::ConsoleTextResult result{true, {}};
        for (const auto& page : _Pages) result.Value += page;
        if (result.Value.size() <= _MaxBytes && FSO::SimAntics::VM::IsTS1TextInputValid(result.Value)) {
            Close();
            return result;
        }
        _TooLong = true;
    }
    return {};
}

void PagedTextEdit::Draw(Canvas& c, bool desktop) {
    if (!IsOpen()) return;
#ifdef __3DS__
    desktop = false;
#endif
    const int w = std::min(c.Width - 16, desktop ? 544 : 460);
    const int h = std::min(c.Height - 16, desktop ? 304 : 228);
    const Rect panel((c.Width - w) / 2, (c.Height - h) / 2, w, h);
    c.Dim(0, 0, c.Width, c.Height, 90);
    const auto& page = _Pages[_Page];
    const auto& controls = CompactSupplementalControls();
    const auto position = _TooLong || page.size() > _PageBytes ? controls.pageTooLong
        : std::to_string(_Page + 1) + "/" + std::to_string(_Pages.size());
    const int foot = panel.Bottom() - (desktop ? 66 : 42);
#ifndef __3DS__
    if (desktop) {
        _ScrollButtons = {};
        original::InstallTextBackendIfNeeded();
        c.FillRect(panel, RGBA(9, 21, 56));
        c.StrokeRect(panel.X, panel.Y, panel.W, panel.H, RGBA(107, 142, 177));
        DrawOriginalDialogPanel(c, panel);
        _ReadingArea = Rect(panel.X + 17, panel.Y + 44, w - 34, foot - panel.Y - 44);
        c.FillRect(_ReadingArea, RGBA(4, 11, 32));
        c.StrokeRect(_ReadingArea.X, _ReadingArea.Y, _ReadingArea.W, _ReadingArea.H, RGBA(80, 105, 147));

        auto frame = original::Raster(c);
        const int language = original::TextLanguage();
        const auto label = [&](std::string_view text, const Rect& box) {
            if (text.empty()) return;
            odh_host::TextOverlayStyle style;
            style.x = box.X;
            style.y = box.Y;
            style.width = box.W;
            style.height = box.H;
            style.font_size_px = 15;
            style.centered = true;
            style.background = {0, 0, 0, 0};
            (void)odh_host::draw_text_overlay(frame, text, language, style);
        };
        label(_Label, Rect(panel.X + 16, panel.Y + 11, w - 32, 27));
        odh_host::TextOverlayStyle body;
        body.x = _ReadingArea.X;
        body.y = _ReadingArea.Y;
        body.width = _ReadingArea.W;
        body.height = _ReadingArea.H;
        body.font_size_px = 15;
        body.padding = 6;
        body.wrap_lines = true;
        body.first_line = _FirstLine;
        body.background = {0, 0, 0, 0};
        const auto result = page.empty() ? odh_host::TextOverlayResult{}
                                         : odh_host::draw_text_overlay(frame, page, language, body);
        _FirstLine = int(result.first_line);
        _MaxFirstLine = int(result.max_first_line);
        label(position, Rect(panel.X + 16, foot, w - 32, 22));
        original::Copy(frame, c);
    } else
#endif
    {
        c.FillRoundRect(panel, 8, col::Navy);
        c.StrokeRoundRect(panel.X, panel.Y, panel.W, panel.H, 8, col::TextBlue);
        TextCenteredUTF8(c, TS1Size::S12, Rect(panel.X, panel.Y + 5, w, 18),
                         FitUTF8(TS1Size::S12, _Label, w - 12), col::TextGold);
        _ReadingArea = Rect(panel.X + 10, panel.Y + 30, w - 20, foot - panel.Y - 30);
        constexpr int lineHeight = 12;
        constexpr int scrollGutter = 24;
        const int capacity = std::max(0, (_ReadingArea.H - 1) / lineHeight);
        auto lines = WrapUTF8(TS1Size::S10, page, _ReadingArea.W);
        if (capacity > 0 && int(lines.size()) > capacity)
            lines = WrapUTF8(TS1Size::S10, page, _ReadingArea.W - scrollGutter);
        const int visible = std::min(capacity, int(lines.size()));
        _MaxFirstLine = capacity > 0 ? int(lines.size()) - visible : 0;
        _FirstLine = std::clamp(_FirstLine, 0, _MaxFirstLine);
        for (int line = 0; line < visible; ++line)
            TextUTF8(c, TS1Size::S10, _ReadingArea.X, _ReadingArea.Y + line * lineHeight,
                     lines[size_t(_FirstLine + line)], col::Text);
        if (_MaxFirstLine > 0) {
            constexpr int arrowHeight = 20;
            const int x = _ReadingArea.Right() - 22;
            _ScrollButtons[0].R = Rect(x, _ReadingArea.Y, 22, arrowHeight);
            _ScrollButtons[1].R = Rect(x, _ReadingArea.Bottom() - arrowHeight, 22, arrowHeight);
            _ScrollButtons[0].Label = "^";
            _ScrollButtons[1].Label = "v";
            _ScrollButtons[0].Disabled = _FirstLine == 0;
            _ScrollButtons[1].Disabled = _FirstLine == _MaxFirstLine;
            for (const auto& button : _ScrollButtons) button.Draw(c, true);
        } else {
            _ScrollButtons = {};
        }
        TextCenteredUTF8(c, TS1Size::S10, Rect(panel.X, foot - 1, w, 15),
                         FitUTF8(TS1Size::S10, position, w - 12), col::TextBlue);
    }
    auto& labels=FrontStrings::Get();
    const std::array<std::string,5> names{"<",">",controls.edit,
        labels.GetUTF8(152,0,"OK"),labels.GetUTF8(152,1,"Cancel")};
    const int bw = (w - 20) / 5;
    for (size_t i = 0; i < _Buttons.size(); ++i) {
        auto& b = _Buttons[i];
        b.Label = names[i];
        b.R = Rect(panel.X + 10 + int(i) * bw, panel.Bottom() - (desktop ? 43 : 25),
                   bw - 2, desktop ? 33 : 20);
        b.Disabled = (i == 0 && !_Page) || (i == 1 && _Page + 1 == _Pages.size() && !CanAppendPage()) ||
            (i == 2 && !CanEditPage()) || (i == 3 && _TooLong);
        b.Draw(c, true);
    }
}

std::optional<ConsoleTextField> FrontDialog::ActiveConsoleTextField() const {
    if (_PagedText.IsOpen()) return _PagedText.ActiveConsoleTextField();
    if (!_Desktop || !WantsTextInput()) return {};
    const auto& details = *_LotDetails;
    const bool description = details.Focus == 1;
    const auto& value = details.Values[details.Focus];
    return ConsoleTextField{&value, value, description ? 4096u : 512u, description};
}

bool FrontDialog::UpdateLotDetails(const AppInput& in) {
    auto& details = *_LotDetails;
    if (_PagedText.IsOpen()) {
        const auto result = _PagedText.Update(in, !_Desktop);
        if (result) {
            if (result->Accepted) details.Values[details.Focus] = std::move(result->Value);
            details.Focus = -1;
        }
        return true;
    }
    if (in.ConsoleText && details.Focus >= 0) {
        const auto& result = *in.ConsoleText;
        const bool description = details.Focus == 1;
        if (result.Accepted && FSO::SimAntics::VM::IsTS1TextInputValid(result.Value)) {
            auto text = result.Value;
            text.erase(std::remove_if(text.begin(), text.end(), [description](uint8_t byte) {
                return byte < 32 && (!description || byte != '\n');
            }), text.end());
            auto& current = details.Values[details.Focus];
            current = cas::LimitEditedText(current, std::move(text), description ? 4096 : 512, cas::TextUnits::Bytes);
        }
        details.Focus = -1;
        return true;
    }
    if (in.TouchDown &&
        ((_DetailsUp.W && _DetailsUp.Contains(in.TouchX, in.TouchY)) ||
         (_DetailsDown.W && _DetailsDown.Contains(in.TouchX, in.TouchY)))) {
        details.FirstDescriptionLine = std::clamp(details.FirstDescriptionLine +
            (_DetailsDown.Contains(in.TouchX, in.TouchY) ? 3 : -3), 0, details.MaxDescriptionLine);
        return true;
    }
    if (!_Desktop && details.MaxDescriptionLine && (in.Down & (BTN_UP | BTN_DOWN))) {
        details.FirstDescriptionLine = std::clamp(details.FirstDescriptionLine +
            ((in.Down & BTN_DOWN) ? 3 : -3), 0, details.MaxDescriptionLine);
    }
    if (in.TouchDown) {
        details.Focus = -1;
        for (size_t i = 0; i < details.Fields.size(); ++i) {
            if (!details.Fields[i].Contains(in.TouchX, in.TouchY)) continue;
            const bool description = i == 1;
            if (((!_Desktop || PortableKeyboard) && description) ||
                (PortableKeyboard && KeyboardPageBytes < PagedTextEdit::DefaultPageBytes)) {
                std::string label = description ? CompactSupplementalControls().description
                                                : InterfaceText("Lot name", "Nome do lote");
                details.Focus = int(i);
                _PagedText.Start(std::move(label), details.Values[i], description ? 4096u : 512u,
                                 description, KeyboardPageBytes);
                return true;
            }
            if (!_Desktop) {
                cas::CASTextRequest request;
                request.Hint = InterfaceText("Lot name", "Nome do lote");
                request.Initial = details.Values[i];
                request.MaxLength = 512;
                request.AllowEmpty = true;
                request.UTF8 = true;
                std::string value;
                if (cas::CASSystemKeyboard(request, value) && FSO::SimAntics::VM::IsTS1TextInputValid(value))
                    details.Values[i] = cas::LimitEditedText(details.Values[i], std::move(value), 512, cas::TextUnits::Bytes);
                return true;
            }
            details.Focus = int(i);
            details.Cursor = details.Values[i].size();
            details.RevealCursor = true;
            break;
        }
    }
    const int scroll = in.ReadingScroll + (details.Fields[1].Contains(in.TouchX, in.TouchY) ? in.WheelY : 0);
    if (scroll)
        details.FirstDescriptionLine = std::clamp(details.FirstDescriptionLine - scroll * 3, 0, details.MaxDescriptionLine);
    if (details.Focus < 0) return false;

    using Event = AppInput::TextEvent;
    auto events = in.TextEvents;
    if (events.empty()) {
        if (!in.TextUTF8.empty()) events.push_back({Event::Type::Insert, in.TextUTF8});
        if (in.TextBackspace) events.push_back({Event::Type::Backspace, {}});
        if (in.TextDelete) events.push_back({Event::Type::Delete, {}});
        if (in.TextHome) events.push_back({Event::Type::Home, {}});
        if (in.TextEnd) events.push_back({Event::Type::End, {}});
        if (in.TextLeft) events.push_back({Event::Type::Left, {}});
        if (in.TextRight) events.push_back({Event::Type::Right, {}});
        if (in.TextAccept) events.push_back({Event::Type::Accept, {}});
        if (in.TextCancel) events.push_back({Event::Type::Cancel, {}});
    }
    bool acceptUsed = false;
    for (const auto& event : events) {
        if (details.Focus < 0) break;
        const bool description = details.Focus == 1;
        auto& value = details.Values[details.Focus];
        auto& cursor = details.Cursor;
        const size_t maxBytes = description ? 4096 : 512;
        auto insert = [&](std::string text) {
            text.erase(std::remove_if(text.begin(), text.end(), [description](uint8_t byte) {
                return byte < 32 && (!description || byte != '\n');
            }), text.end());
            const size_t room = value.size() < maxBytes ? maxBytes - value.size() : 0;
            if (text.size() > room) text.resize(PreviousTextCharacter(text, room + 1));
            value.insert(cursor, text);
            cursor += text.size();
        };
        details.RevealCursor = true;
        switch (event.Kind) {
        case Event::Type::Insert: insert(event.Text); break;
        case Event::Type::Backspace: {
            const auto previous = PreviousTextCharacter(value, cursor);
            value.erase(previous, cursor - previous);
            cursor = previous;
            break;
        }
        case Event::Type::Delete: value.erase(cursor, NextTextCharacter(value, cursor) - cursor); break;
        case Event::Type::Home: cursor = 0; break;
        case Event::Type::End: cursor = value.size(); break;
        case Event::Type::Left: cursor = PreviousTextCharacter(value, cursor); break;
        case Event::Type::Right: cursor = NextTextCharacter(value, cursor); break;
        case Event::Type::Accept:
            if (description) insert("\n");
            else details.Focus = -1;
            acceptUsed = true;
            break;
        case Event::Type::Cancel: break; // The dialog handles Escape as its last response.
        }
    }
    return acceptUsed;
}

static const int DLG_W = 280;

Rect FrontDialog::ReadingArea() const {
    if (!Open || !_Desktop) return {};
    if (_PagedText.IsOpen()) return _PagedText.ReadingArea();
    if (_LotDetails) {
        return _LotDetails->MaxDescriptionLine > 0 && _LotDetails->Focus < 0 ? _LotDetails->Fields[1] : Rect{};
    }
    return _MaxFirstLine > 0 ? _ReadingArea : Rect{};
}

bool FrontDialog::Update(const AppInput& in) {
    if (!Open) return false;
    if(in.DesktopPointer||in.PointerCancelled)_Pointer=in.PointerCancelled||in.TouchX<0||in.TouchY<0?std::nullopt:std::optional<std::array<int,2>>{{in.TouchX,in.TouchY}};
    if(in.PointerCancelled){
        AppInput cancelled;cancelled.DesktopPointer=true;cancelled.PointerCancelled=true;cancelled.TouchX=cancelled.TouchY=-1;
        for(auto& b:Buttons)b.Update(cancelled);
        for(auto& b:Choices)b.Update(cancelled);
        if (_PagedText.IsOpen()) _PagedText.Update(cancelled, !_Desktop);
        return true;
    }
    const bool editingPages = _PagedText.IsOpen();
    const bool acceptUsed = _LotDetails && UpdateLotDetails(in);
    if (editingPages || _PagedText.IsOpen()) return true;
    for(std::size_t i=0;i<Choices.size();++i)if(Choices[i].Update(in))SelectedChoice=int(i);
    if(!Choices.empty()){
        if(in.Down&BTN_UP)SelectedChoice=std::max(0,SelectedChoice-1);
        if(in.Down&BTN_DOWN)SelectedChoice=std::min(int(Choices.size())-1,SelectedChoice+1);
    }
    if(_Desktop && Choices.empty()) {
        _FirstLine=std::clamp(_FirstLine-(in.WheelY+in.ReadingScroll)*3+((in.Down&BTN_DOWN)?1:0)-((in.Down&BTN_UP)?1:0),0,_MaxFirstLine);
    }
    if (!_Desktop && !_LotDetails && _MaxFirstLine) {
        const bool previous = (in.TouchDown && _ScrollUp.W && _ScrollUp.Contains(in.TouchX, in.TouchY)) ||
                              (Choices.empty() && (in.Down & BTN_UP));
        const bool next = (in.TouchDown && _ScrollDown.W && _ScrollDown.Contains(in.TouchX, in.TouchY)) ||
                          (Choices.empty() && (in.Down & BTN_DOWN));
        if (previous || next) {
            _FirstLine = std::clamp(_FirstLine + int(next) - int(previous), 0, _MaxFirstLine);
            return true;
        }
    }
    int chosen = -1;
    for (size_t i = 0; i < Buttons.size(); i++) if (Buttons[i].Update(in)) chosen = (int)i;
    if (chosen < 0 && !acceptUsed && ((in.Down & BTN_A) || in.DesktopAccept) && !Buttons.empty()) chosen = 0;
    const bool cancelText = _LotDetails && (in.TextCancel || std::any_of(in.TextEvents.begin(), in.TextEvents.end(),
        [](const auto& event) { return event.Kind == AppInput::TextEvent::Type::Cancel; }));
    const bool cancel = (in.Down & BTN_B) || cancelText;
    // In this editable form an implicit cancel must never activate Save/OK.
    const bool cancelOnlyResponse = cancel && _LotDetails && Buttons.size() == 1;
    if (chosen < 0 && cancel && !Buttons.empty() && !cancelOnlyResponse)
        chosen = _CancelButton >= 0 && size_t(_CancelButton) < Buttons.size()
            ? _CancelButton : int(Buttons.size()) - 1;
    if (chosen >= 0 || cancelOnlyResponse) {
        Open = false;
        auto cb = OnResult;
        OnResult = nullptr;
        if (cb) cb(cancelOnlyResponse ? -1 : chosen);
    }
    return true;
}

#ifndef __3DS__
bool FrontDialog::DrawDesktopMessage(Canvas* canvas,odh_host::NeighborhoodAtlasFrame* atlas){
    const int width=canvas?canvas->Width:int(atlas->scene.width);
    const int height=canvas?canvas->Height:int(atlas->scene.height);
    odh::DialogState state;
    state.prompt.title=original::UIString(Title);
    state.prompt.message=original::UIString(Message);
    state.instruction.operands[5]=Buttons.size()==1?0:Buttons.size()==2?1:2;
    if(!Buttons.empty())state.prompt.yes=original::UIString(Buttons[0].Label);
    if(Buttons.size()>1)state.prompt.no=original::UIString(Buttons[1].Label);
    if(Buttons.size()>2)state.prompt.cancel=original::UIString(Buttons[2].Label);
    auto appearance=original::DialogAppearance();
    appearance.confirmation=_Confirmation;
    if (_Confirmation) {
        appearance.body_text=original::ConfirmationTextBackend(
            state.prompt.title+" "+state.prompt.message,original::TextLanguage());
        appearance.response_text=original::TutorialBodyTextBackend(
            state.prompt.yes+" "+state.prompt.no+" "+state.prompt.cancel,original::TextLanguage());
    }
    if (_Illustration) appearance.illustration = &*_Illustration;
    appearance.response_pointer=_Pointer;
    for(size_t i=0;i<Buttons.size();++i)if(Buttons[i].Pressed())appearance.pressed_response=i;
    appearance.ok=state.prompt.yes;
    for(size_t i=0;i<Buttons.size();++i)if(Buttons[i].Pressed())state.selected_button=uint8_t(i);
    const auto layout=odh_host::vm_message_dialog_layout(width,height,state,original::TextLanguage(),appearance);
    if(!layout)return false;
    for(size_t i=0;i<Buttons.size();++i){
        const auto rect=odh_host::vm_dialog_button_rect(*layout,state.instruction.operands[5],i);
        Buttons[i].R=Rect(rect.x,rect.y,rect.width,rect.height);
    }
    odh_host::TextOverlayResult result;
    if(canvas)result=original::PaintDialog(*canvas,state,original::TextLanguage(),_FirstLine,appearance,*layout);
    else {
        const odh::UiBitmapRect box{layout->x,layout->y,layout->width,layout->height};
        auto tile=atlas->scene.raster_region(box);
        for(int row=0;row<box.height && box.y+row<int(atlas->toolbar.height);++row)
            std::copy_n(atlas->toolbar.pixels.data()+std::size_t(box.y+row)*atlas->toolbar.width+box.x,box.width,
                tile.pixels.data()+std::size_t(row)*tile.width);
        result=odh_host::draw_vm_dialog_tile(tile,state,original::TextLanguage(),_FirstLine,appearance,*layout,false);
        atlas->dialog=odh_host::NeighborhoodAtlasFrame::Popup{box,std::move(tile)};
    }
    _MaxFirstLine=int(result.max_first_line);_FirstLine=std::min(_FirstLine,_MaxFirstLine);
    if (_MaxFirstLine > 0)
        _ReadingArea = {layout->x + 12, layout->y + 26, std::max(0, layout->width - 24),
                        std::max(0, layout->height - 78)};
    return true;

}
bool FrontDialog::DrawAtlas(odh_host::NeighborhoodAtlasFrame& atlas){
    _ReadingArea={};
    if(!Open||_LotDetails||!Choices.empty())return false;
    _Desktop=true;
    return DrawDesktopMessage(nullptr,&atlas);
}
#endif

bool FrontDialog::Draw(Canvas& c) {
    _ReadingArea = {};
    if (!Open) return false;
    _Desktop=c.Width>=640;
    if (_LotDetails) {
        DrawLotDetails(c);
        return true;
    }
#ifndef __3DS__
    if(_Desktop && !Choices.empty()) {
        // Original DVD zoning dialog: fixed authored PC pixels, one canvas.
        Rect panel((c.Width-368)/2,(c.Height-252)/2,368,252);
        DrawOriginalDialogPanel(c,panel);
        auto frame=original::Raster(c);
        const auto label=[&](const std::string& text,Rect box,bool centered,bool wrap){
            odh_host::TextOverlayStyle style;style.x=box.X;style.y=box.Y;
            style.width=box.W;style.height=box.H;style.font_size_px=15;
            style.padding=0;style.centered=centered;style.wrap_lines=wrap;
            style.background={0,0,0,0};
            (void)odh_host::draw_text_overlay(frame,original::UIString(text),original::TextLanguage(),style);
        };
        label(Title,Rect(panel.X+19,panel.Y+20,330,24),false,false);
        label(Message,Rect(panel.X+19,panel.Y+51,330,75),true,true);
        original::Copy(frame,c);
        const auto& radio=FrontArt::Get().RadioBtn;
        for(std::size_t i=0;i<Choices.size();++i){
            auto& choice=Choices[i];choice.R=Rect(panel.X+124,panel.Y+135+int(i)*25,200,25);
            const bool selected=SelectedChoice==int(i);
            const unsigned state=(choice.Hovered()?2:0)+(selected?1:0);
            if(radio.Width==120&&radio.Height==20){
                Canvas cell;Crop(radio,cell,int(state)*20,0,20,20);
                c.Blit(cell.Px.data(),20,20,choice.R.X+1,choice.R.Y+1,true);
            }
            auto textFrame=original::Raster(c);
            odh_host::TextOverlayStyle style;style.x=choice.R.X+29;style.y=choice.R.Y+2;
            style.width=170;style.height=22;style.font_size_px=15;style.padding=0;
            style.background={0,0,0,0};
            (void)odh_host::draw_text_overlay(textFrame,original::UIString(choice.Label),original::TextLanguage(),style);
            original::Copy(textFrame,c);
        }
        for(std::size_t i=0;i<Buttons.size();++i){
            Buttons[i].R=Rect(panel.X+55+int(i)*149,panel.Y+203,110,33);Buttons[i].Draw(c);
        }
        return true;
    }
    if(_Desktop)return DrawDesktopMessage(&c,nullptr);
#endif
    c.Dim(0, 0, c.Width, c.Height, 120);
    const bool hasPicture = _CompactIllustration.Width > 0 && _CompactIllustration.Height > 0;
    const int pictureSpace = hasPicture ? 68 : 0;
    const auto lines = WrapUTF8(TS1Size::S10, original::UIString(Message), DLG_W - 24 - pictureSpace);
    const int lh = TextH(TS1Size::S10) + 1;
    const int choiceHeight = 22 * int(Choices.size());
    const int maxLines = std::max(1, (c.Height - 80 - choiceHeight) / lh);
    _MaxFirstLine = std::max(0, int(lines.size()) - maxLines);
    _FirstLine = std::min(_FirstLine, _MaxFirstLine);
    const int endLine = std::min(int(lines.size()), _FirstLine + maxLines);
    const int bodyHeight = std::max(hasPicture ? 60 : 0, (endLine - _FirstLine) * lh);
    const int h = 70 + bodyHeight + choiceHeight;
    Rect p((c.Width - DLG_W) / 2, std::max(2, (c.Height - h) / 2), DLG_W, h);
    auto& art = FrontArt::Get();
    if (art.DialogTiler.Width > 0) {
        NineSlice(c, art.DialogTiler, p, 14);
        NineSlice(c, art.DialogTiler, Rect(p.X + 4, p.Y + 4, p.W - 8, p.H - 8), 14);
    } else c.FillRoundRect(p, 10, RGBA(0, 10, 80, 235));
    c.StrokeRoundRect(p.X + 2, p.Y + 2, p.W - 4, p.H - 4, 10, RGBA(90, 120, 210, 200));
    TextCenteredUTF8(c, TS1Size::S12, Rect(p.X, p.Y + 7, p.W, 18),
                     FitUTF8(TS1Size::S12, original::UIString(Title), p.W - 48), RGBA(255, 216, 96), RGBA(0, 0, 30, 220));
    if (hasPicture) {
        const auto& pic = _CompactIllustration;
        const float scale = std::min(60.f / pic.Width, 60.f / pic.Height);
        const int w = std::max(1, int(pic.Width * scale)), height = std::max(1, int(pic.Height * scale));
        c.BlitScaled(pic.Px.data(), pic.Width, pic.Height, Rect(p.X + 12, p.Y + 30, w, height), true);
    }
    int y = p.Y + 30;
    for (int i = _FirstLine; i < endLine; ++i) {
        TextUTF8(c, TS1Size::S10, p.X + 12 + pictureSpace, y, lines[size_t(i)], RGBA(255, 255, 255), RGBA(0, 0, 30, 160));
        y += lh;
    }
    y = p.Y + 30 + bodyHeight;
    for (size_t i = 0; i < Choices.size(); ++i) {
        auto& choice = Choices[i];
        choice.R = Rect(p.X + 28, y, p.W - 56, 20);
        const bool selected = SelectedChoice == int(i);
        const auto& radio = art.RadioBtn;
        if (radio.Width == 120 && radio.Height == 20) {
            Canvas cell;
            Crop(radio, cell, (selected ? 1 : 0) * 20, 0, 20, 20);
            c.Blit(cell.Px.data(), 20, 20, choice.R.X, y, true);
        } else {
            c.StrokeCircle(choice.R.X + 10, y + 10, 6, RGBA(190, 205, 245));
            if (selected) c.FillCircle(choice.R.X + 10, y + 10, 3, RGBA(255, 216, 96));
        }
        TextUTF8(c, TS1Size::S10, choice.R.X + 24, y + 2,
                 FitUTF8(TS1Size::S10, original::UIString(choice.Label), choice.R.W - 25),
                 RGBA(255, 255, 255), RGBA(0, 0, 30, 160));
        y += 22;
    }
    _ScrollUp = _ScrollDown = {};
    if (_FirstLine > 0) {
        TextButton previous;
        previous.R = _ScrollUp = Rect(p.X + 5, p.Y + 6, 19, 19);
        previous.Label = "<";
        previous.Draw(c);
    }
    if (_FirstLine < _MaxFirstLine) {
        TextButton next;
        next.R = _ScrollDown = Rect(p.Right() - 24, p.Y + 6, 19, 19);
        next.Label = ">";
        next.Draw(c);
    }
    int n = (int)Buttons.size();
    int bw = std::min(100, (p.W - 24) / std::max(1, n) - 6);
    int bx = p.X + (p.W - n * (bw + 6) + 6) / 2;
    for (auto& b : Buttons) {
        b.R = Rect(bx, p.Bottom() - 30, bw, 22);
        b.Draw(c, true);
        bx += bw + 6;
    }
    return true;
}

void FrontDialog::DrawLotDetails(Canvas& c) {
    auto& details = *_LotDetails;
    const int width = std::min(_Desktop ? 432 : 284, c.Width - 12);
    const int height = std::min(_Desktop ? 254 : 191, c.Height - 12);
    const Rect panel((c.Width - width) / 2, (c.Height - height) / 2, width, height);
    c.Dim(0, 0, c.Width, c.Height, 104);
    c.FillRoundRect(panel, 8, RGBA(9, 21, 56));
    c.StrokeRoundRect(panel.X, panel.Y, panel.W, panel.H, 8, RGBA(107, 142, 177));

    const Rect question(panel.X + 16, panel.Y + 12, width - 32, 24);
    const int buttonHeight = _Desktop ? 33 : 22;
    const int buttonY = panel.Bottom() - buttonHeight - 12;
    details.Fields[0] = Rect(question.X, question.Bottom() + 8, question.W, _Desktop ? 32 : 22);
    details.Fields[1] = Rect(question.X, details.Fields[0].Bottom() + 8, question.W,
        buttonY - details.Fields[0].Bottom() - 20);
    for (size_t i = 0; i < details.Fields.size(); ++i) {
        const auto& field = details.Fields[i];
        c.FillRoundRect(field, 4, RGBA(4, 11, 32));
        c.StrokeRoundRect(field.X, field.Y, field.W, field.H, 4,
            details.Focus == int(i) ? RGBA(110, 213, 237) : RGBA(80, 105, 147));
    }
#ifndef __3DS__
    if (_Desktop) {
        auto frame = original::Raster(c);
        const auto language = original::TextLanguage();
        constexpr int fontSize = 15;
        constexpr int inset = 5;
        auto label = [&](const Rect& rect) {
            odh_host::TextOverlayStyle style;
            style.x = rect.X; style.y = rect.Y;
            style.width = rect.W; style.height = rect.H;
            style.font_size_px = fontSize; style.padding = inset;
            style.background = {0, 0, 0, 0};
            return style;
        };
        if (!Message.empty())
            (void)odh_host::draw_text_overlay(frame, original::UIString(Message), language, label(question));
        for (size_t i = 0; i < details.Fields.size(); ++i) {
            auto display = details.Values[i];
            if (details.Focus == int(i)) display.insert(details.Cursor, "|");
            auto style = label(details.Fields[i]);
            if (i == 1) {
                style.wrap_lines = true;
                if (details.Focus == 1 && details.RevealCursor) {
                    const std::string_view prefix(display.data(), details.Cursor + 1);
                    const int wrapWidth = style.width - 2 * style.padding;
                    auto lines = odh_host::text_overlay_line_ranges(prefix, language, fontSize, wrapWidth);
                    const int caretLine = lines.empty() ? int(std::count(prefix.begin(), prefix.end(), '\n')) : int(lines.size() - 1);
                    const int visible = std::max(1, (style.height - 2 * inset) / (fontSize + 4));
                    details.FirstDescriptionLine = std::clamp(details.FirstDescriptionLine,
                        std::max(0, caretLine - visible + 1), caretLine);
                }
                style.first_line = details.FirstDescriptionLine;
            } else if (details.Focus == 0) {
                if (details.RevealCursor) {
                    std::vector<size_t> offsets;
                    for (size_t offset = 0; offset < details.Cursor; offset = NextTextCharacter(display, offset))
                        offsets.push_back(offset);
                    const int maxWidth = style.width - 2 * style.padding;
                    const auto fits = std::partition_point(offsets.begin(), offsets.end(), [&](size_t offset) {
                        const auto prefix = std::string_view(display).substr(offset, details.Cursor + 1 - offset);
                        return odh_host::measure_text_overlay(prefix, language, fontSize).width > maxWidth;
                    });
                    details.FirstTitleByte = fits == offsets.end() ? details.Cursor : *fits;
                }
                display.erase(0, details.FirstTitleByte);
            }
            if (display.empty()) {
                if (i == 1) details.FirstDescriptionLine = details.MaxDescriptionLine = 0;
                continue;
            }
            const auto result = odh_host::draw_text_overlay(frame, display, language, style);
            if (i == 1) {
                details.FirstDescriptionLine = int(result.first_line);
                details.MaxDescriptionLine = int(result.max_first_line);
            }
        }
        details.RevealCursor = false;
        original::Copy(frame, c);
    } else
#endif
    {
        TextCenteredUTF8(c, TS1Size::S10, question, FitUTF8(TS1Size::S10, original::LegacyToUTF8(Message), question.W), col::Text, 0);
        TextUTF8(c, TS1Size::S10, details.Fields[0].X + 5, details.Fields[0].Y + 4,
            FitUTF8(TS1Size::S10, details.Values[0], details.Fields[0].W - 10), col::Text, 0);
        const auto& desc = details.Fields[1];
        const int lineHeight = TextH(TS1Size::S10) + 1;
        constexpr auto font = TS1Size::S10;
        const int descriptionWidth = desc.W - 30;
        const auto rows = WrapOverlayUTF8(font, details.Values[1], descriptionWidth);
        const bool rightAligned = original::TextLanguage() == 12;
        const auto visible = std::max(1, (desc.H - 8) / lineHeight);
        details.MaxDescriptionLine = std::max(0, int(rows.size()) - visible);
        details.FirstDescriptionLine = std::clamp(details.FirstDescriptionLine, 0, details.MaxDescriptionLine);
        for (int i = 0; i < visible && details.FirstDescriptionLine + i < int(rows.size()); ++i) {
            const auto& line = rows[size_t(details.FirstDescriptionLine + i)];
            const int x = desc.X + 5 + (rightAligned != line.RightToLeft ?
                std::max(0, descriptionWidth - TextWidthUTF8(font, line)) : 0);
            TextUTF8(c, font, x, desc.Y + 4 + i * lineHeight, line, col::Text, 0);
        }
        _DetailsUp = _DetailsDown = {};
        if (details.MaxDescriptionLine) {
            _DetailsUp = Rect(desc.Right() - 20, desc.Y + 2, 19, 21);
            _DetailsDown = Rect(desc.Right() - 20, desc.Bottom() - 23, 19, 21);
            TextCenteredUTF8(c, TS1Size::S10, _DetailsUp, "^", col::TextGold);
            TextCenteredUTF8(c, TS1Size::S10, _DetailsDown, "v", col::TextGold);
        }
    }
    const int count = int(Buttons.size());
    constexpr int gap = 7;
    const int buttonWidth = std::min(110, (width - 36 - gap * std::max(0, count - 1)) / std::max(1, count));
    int x = panel.X + (width - count * buttonWidth - gap * std::max(0, count - 1)) / 2;
    for (auto& button : Buttons) {
        button.R = Rect(x, buttonY, buttonWidth, buttonHeight);
        button.Draw(c, !_Desktop);
        x += buttonWidth + gap;
    }
    _PagedText.Draw(c, _Desktop);
}

bool FrontDialog::ButtonPos(int index, int& x, int& y) const {
    if (!Open || index < 0 || index >= (int)Buttons.size()) return false;
    x = Buttons[(size_t)index].R.X + Buttons[(size_t)index].R.W / 2;
    y = Buttons[(size_t)index].R.Y + Buttons[(size_t)index].R.H / 2;
    return true;
}

}}
