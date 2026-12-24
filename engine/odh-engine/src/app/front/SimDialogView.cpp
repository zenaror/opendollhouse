/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims front end — see SimDialogView.h
#include "app/front/SimDialogView.h"
#include "app/ui/OriginalDialogButtons.h"
#include "app/ui/DialogObjectPicture.h"
#include "app/front/FrontAudio.h"
#include "app/front/CompactText.h"
#include "app/front/FrontStrings.h"
#include "app/front/ResGraphics.h"
#include "app/front/TS1Font.h"
#include "app/front/Spellbook.h"
#include "app/Font.h"
#include "app/Theme.h"
#include "app/ui/OriginalTextEncoding.h"
#include "app/ui/OriginalDialogText.h"
#include "app/ui/OriginalPhonebook.h"
#include "app/cas/CASSimPreview.h"
#include "app/cas/CASTextInput.h"
#include "simantics/engine/VMSuitProvider.h"
#include "simantics/engine/VMThread.h"
#include "app/LotScreen.h"
#include "app/LotSession.h"
#include "simantics/VM.h"
#include "simantics/entities/VMAvatar.h"
#include <algorithm>
#include <chrono>
#include <charconv>
#include <cctype>
#include <utility>
#include "content/TS1PersonalText.h"
#include "content/ContentManager.h"
#include "simantics/model/VMPersonDataVariable.h"
#include "files/formats/iff/chunks/CTSS.h"
#include "files/formats/iff/chunks/STR.h"
#ifndef __3DS__
#include "app/ui/OriginalHover.h"
#endif
#include "simantics/engine/VMTS1Outfits.h"
#include "vitaboy/content/TS1AvatarProvider.h"
#include "vitaboy/AvatarRenderer.h"
#include "vitaboy/Outfit.h"
#include "vitaboy/SimAvatar.h"
#include "vitaboy/Texture.h"
#include "files/formats/iff/chunks/BMP.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "app/ui/UIGraphics.h"
#ifndef __3DS__
#include "linux_vm_dialog.hpp"
#include "original_button_state.hpp"
#include "phonebook_candidates.hpp"
#include "app/ui/OriginalPresentation.h"
#include "app/ui/OriginalPCUI.h"
#include "app/ui/OriginalDialogArt.h"
#include "app/ui/DesktopLivePanels.h"
#include "app/ui/OriginalTextBackend.h"
#endif

namespace simapp { namespace front {

static void LoadHelpButton(const FSO::SimAntics::VMEntity* caller, uint16_t resourceId, Canvas& icon) {
    if (!caller || !caller->Object || !caller->Object->Resource) return;
    if (auto bmp = caller->Object->Resource->Get<FSO::Files::Formats::IFF::Chunks::BMP>(resourceId))
        UIGraphics::DecodeBMP(bmp->GetData(), icon);
}

std::optional<ConsoleTextField> SimDialogView::ActiveConsoleTextField(const LotSession& s) const {
    if (_UsePagedText) {
        if (!s.Dialogs.empty() && s.Dialogs.front().PresentationId == _PagedInputOwner)
            return _PagedInput.ActiveConsoleTextField();
        return {};
    }
    if (!_DesktopWidth || _DesktopType != 3 || s.Dialogs.empty()) return {};
    const auto& dialog = s.Dialogs.front();
    if (dialog.Type != uint8_t(FSO::SimAntics::Primitives::VMDialogType::TextEntry)) return {};
    return ConsoleTextField{&dialog, _DesktopInput, FSO::SimAntics::VM::TS1TextInputMaxBytes,
                            false, !_ConsoleTextDismissed};
}

void SimDialogView::Layout(LotSession& s) {
    auto& d = s.Dialogs.front();
    auto& T = FrontStrings::Get();
    const auto text = [&](const std::string& value) { return original::DialogStringUTF8(value, d.TextUTF8); };
    const auto label = [&](int index, const char* fallback) { return T.GetUTF8(152, index, fallback); };
    std::vector<std::string> labels;
    std::vector<int> codes;
    for (const auto& button : original::DialogButtonLabels(d.Type, text(d.Yes), text(d.No), text(d.Cancel),
                                                          label(0, "OK"), label(2, "Yes"), label(3, "No"), label(1, "Cancel"))) {
        labels.push_back(button.Label);
        codes.push_back(button.Code);
    }
    bool changed=labels.size()!=_Btns.size() || codes!=_Codes;
    for(size_t i=0;!changed && i<labels.size();++i)changed=_Btns[i].Label!=labels[i];
    if(changed) {
        _Btns.clear();_Codes=codes;
        for(const auto& label:labels) { TextButton button;button.Label=label;_Btns.push_back(button); }
    }
    const int n=int(_Btns.size());
    const int bw=_DesktopWidth?(n>1?104:92):std::min(96,(300-8*(n-1))/n);
    const int gap=_DesktopWidth?std::max(8,std::min(bw/2,(_DesktopPanelWidth-n*bw)/(n+1))):8;
    int x=((_DesktopWidth?_DesktopWidth:320)-(n*bw+(n-1)*gap))/2;
    for(auto& button:_Btns) { button.R=Rect(x,_DesktopWidth?_DesktopButtonY:172,bw,_DesktopWidth?33:30);x+=bw+gap; }

}

// Type 6 shares the VM outfit order with the desktop selector.
namespace {
constexpr int outfitColumns = 4;
constexpr int outfitsPerPage = 8;
constexpr int outfitPreviewWidth = 144;
constexpr int outfitPreviewHeight = 164;
enum OutfitControl { OutfitOK = outfitsPerPage, OutfitCancel, OutfitPrevious, OutfitNext };

Rect OutfitCell(int slot) {
    return Rect(32 + (slot % outfitColumns) * 66, 30 + (slot / outfitColumns) * 88, 60, 82);
}

const std::array<Rect, 4> outfitControls{
    Rect(56, 210, 96, 24), Rect(168, 210, 96, 24), Rect(4, 100, 20, 40), Rect(296, 100, 20, 40)
};

std::string OutfitTexture(const std::string& body) {
    const auto marker = body.find("BODY=");
    return marker == std::string::npos ? body : body.substr(marker + 5);
}

cas::CASSimDesc OutfitDescription(const std::vector<std::string>& body, const std::string& selection) {
    const auto parse = [](const std::string& value, const std::string& marker) {
        cas::CASOutfit outfit;
        outfit.Mesh = value.substr(0, value.find(','));
        const auto texture = value.find(marker);
        if (texture != std::string::npos) outfit.Texture = value.substr(texture + marker.size());
        return outfit;
    };
    cas::CASSimDesc person;
    person.Age = body[0] == "child" ? cas::CASAge::Child : cas::CASAge::Adult;
    person.Gender = body[12] == "female" ? cas::CASGender::Female : cas::CASGender::Male;
    person.Skin = body[14] == "drk" ? cas::CASSkin::Dark :
                  body[14] == "med" ? cas::CASSkin::Medium : cas::CASSkin::Light;
    person.Body = parse(selection, "BODY=");
    person.Head = parse(body[2], "HEAD-HEAD=");
    return person;
}

Canvas OutfitThumbnail(const std::string& body) {
    auto content = FSO::Content::TS1::TS1AvatarContent::Get();
    const auto texture = content ? content->AvatarTextures.GetShared(OutfitTexture(body)) : nullptr;
    if (!texture || texture->Width <= 0 || texture->Height <= 0) return {};
    Canvas thumbnail(56, 56);
    const int side = std::min(texture->Width, texture->Height);
    for (int y = 0; y < thumbnail.Height; ++y) {
        for (int x = 0; x < thumbnail.Width; ++x) {
            thumbnail.Px[size_t(y) * thumbnail.Width + x] =
                texture->Fetch(x * side / thumbnail.Width, y * side / thumbnail.Height) | 0xFF000000u;
        }
    }
    return thumbnail;
}
} // namespace

void SimDialogView::ResetClothes() {
    _OutfitAvatar = _OutfitType = -1;
    _Outfits.clear();
    _OutfitThumbs = {};
    _OutfitPreview = {};
    _OutfitSel = _OutfitThumbPage = _OutfitRendered = _OutfitPressed = -1;
    _CompactClothesOpen = false;
    _OutfitReady = false;
}

void SimDialogView::LoadOutfits(LotSession& s) {
    const auto& dialog = s.Dialogs.front();
    if (_OutfitAvatar == dialog.AvatarID && _OutfitType == dialog.OutfitType) return;
    ResetClothes();
    _OutfitAvatar = dialog.AvatarID;
    _OutfitType = dialog.OutfitType;
    auto* avatar = dynamic_cast<FSO::SimAntics::VMAvatar*>(s.VM()->GetObjectById(dialog.AvatarID));
    if (!avatar) return;
    using FSO::SimAntics::Engine::Utils::VMTS1Outfits;
    auto choices = VMTS1Outfits::ValidOutfits(avatar, dialog.OutfitType);
    if (!choices.empty()) {
        _OutfitSel = std::clamp(int(VMTS1Outfits::GetSuitIndex(avatar, dialog.OutfitType)),
                               0, int(choices.size()) - 1);
    }
    _Outfits.reserve(choices.size());
    for (auto& choice : choices) _Outfits.push_back(std::move(choice.BodyString));
}

bool SimDialogView::UpdateClothes(LotSession& s, const AppInput& in) {
#ifndef __3DS__
    if (_DesktopWidth) {
        if (_DesktopType != 6 || _Btns.size() != 4) return true;
        const int count = int(_Outfits.size());
        int hit = -1;
        for (size_t i = 0; i < _Btns.size(); ++i)
            if (_Btns[i].R.Contains(in.TouchX, in.TouchY)) hit = int(i);
        if (in.PointerCancelled) _DesktopPressed = -1;
        if (in.TouchDown) _DesktopPressed = hit;
        int choice = -1;
        if (in.TouchUp) { if (hit == _DesktopPressed) choice = hit; _DesktopPressed = -1; }
        if (in.TextCancel || (in.Down & BTN_B)) choice = 1;
        else if (in.TextAccept || (in.Down & BTN_A)) choice = 0;
        else if (in.Down & BTN_LEFT) choice = 2;
        else if (in.Down & BTN_RIGHT) choice = 3;
        if (choice >= 2) {
            if (count) { _OutfitSel = (_OutfitSel + count + (choice == 2 ? -1 : 1)) % count; FrontSound("ui_click"); }
        } else if (choice == 1 || (choice == 0 && _OutfitSel >= 0 && _OutfitSel < count && !_Btns[0].Disabled)) {
            FrontSound("ui_click");
            s.RespondDialog(choice == 0 ? 1 : 0, choice == 0 ? std::to_string(_OutfitSel) : "-1");
            ResetClothes(); _Btns.clear(); _DesktopPressed = -1; _DesktopWidth = 0; _DesktopType = 0;
        }
        return true;
    }
#endif
    if (!_CompactClothesOpen) return true; // The first draw builds the selection and preview.
    const int count = int(_Outfits.size());
    const int page = std::max(0, _OutfitSel) / outfitsPerPage;
    int touch = -1;
    for (int slot = 0; slot < outfitsPerPage && page * outfitsPerPage + slot < count; ++slot) {
        if (OutfitCell(slot).Contains(in.TouchX, in.TouchY)) touch = slot;
    }
    for (size_t control = 0; control < outfitControls.size(); ++control) {
        const int button = OutfitOK + int(control);
        if ((button == OutfitPrevious && page == 0) ||
            (button == OutfitNext && (page + 1) * outfitsPerPage >= count)) continue;
        if (outfitControls[control].Contains(in.TouchX, in.TouchY)) touch = button;
    }
    if (in.PointerCancelled) _OutfitPressed = -1;
    else if (in.TouchDown) _OutfitPressed = touch;
    int action = !in.PointerCancelled && in.TouchUp && _OutfitPressed == touch ? touch : -1;
    if (in.TouchUp) _OutfitPressed = -1;
    if (in.TextCancel || (in.Down & BTN_B)) action = OutfitCancel;
    else if (in.TextAccept || (in.Down & BTN_A)) action = OutfitOK;
    else if (in.Down & (BTN_LEFT | BTN_RIGHT)) action = -1;

    if (action == OutfitCancel || action == OutfitOK) {
        const bool cancel = action == OutfitCancel;
        if (cancel || (_OutfitReady && _OutfitSel >= 0 && _OutfitSel == _OutfitRendered)) {
            FrontSound("ui_click");
            s.RespondDialog(cancel ? 0 : 1, cancel ? "-1" : std::to_string(_OutfitSel));
            ResetClothes();
            _Btns.clear();
        }
        return true;
    }
    if (!count) return true;
    int selection = _OutfitSel;
    if (in.Down & BTN_LEFT) selection = (_OutfitSel + count - 1) % count;
    else if (in.Down & BTN_RIGHT) selection = (_OutfitSel + 1) % count;
    else if (action >= 0 && action < OutfitOK) selection = page * outfitsPerPage + action;
    else if (action == OutfitPrevious) selection -= outfitsPerPage;
    else if (action == OutfitNext) selection += outfitsPerPage;
    else if (in.Down & BTN_UP) selection -= outfitColumns;
    else if (in.Down & BTN_DOWN) selection += outfitColumns;
    selection = std::clamp(selection, 0, count - 1);
    if (selection != _OutfitSel) {
        _OutfitSel = selection;
        if (selection / outfitsPerPage != page && _OutfitPressed < OutfitOK) _OutfitPressed = -1;
        FrontSound("ui_click");
    }
    return true;
}

void SimDialogView::DrawClothes(LotSession& s, Canvas& top, Canvas& bottom) {
    _DesktopWidth = &top == &bottom ? top.Width : 0;
    LoadOutfits(s);
#ifndef __3DS__
    if (&top == &bottom) {
        _DesktopWidth = top.Width; _DesktopType = 6;
        auto& art = FrontArt::Get(); art.Load(ResGraphics::Get());
        const Rect panel((top.Width - 314) / 2, (top.Height - 400) / 2, 314, 400);
        DrawOriginalDialogPanel(top, panel);
        const auto& dialog = s.Dialogs.front();
        auto avatar = dynamic_cast<FSO::SimAntics::VMAvatar*>(s.VM()->GetObjectById(dialog.AvatarID));
        bool ready = false;
        if (avatar && !_Outfits.empty()) {
            _OutfitSel = std::clamp(_OutfitSel, 0, int(_Outfits.size()) - 1);
            const auto choices = FSO::SimAntics::Engine::Utils::VMTS1Outfits::ValidOutfits(avatar, dialog.OutfitType);
            const auto body = FSO::SimAntics::Engine::VMSuitProvider::BodyStringsOf(avatar);
            if (size_t(_OutfitSel) < choices.size() && body.size() > 14) {
                // Isolated CAS renderer: selecting a preview must never dress the
                // world avatar or mutate its character/outfit before confirmation.
                const auto person = OutfitDescription(body, choices[size_t(_OutfitSel)].BodyString);
                static cas::CASSimPreview preview;
                bool head = false, dressed = false; preview.Set(person, &head, &dressed);
                static auto last = std::chrono::steady_clock::now();
                const auto now = std::chrono::steady_clock::now();
                preview.Update(std::clamp(std::chrono::duration<double,std::milli>(now-last).count(),0.0,100.0)); last=now;
                ready = preview.Valid() && head && dressed;
                if (ready) preview.Draw(top, Rect(panel.X + 40, panel.Y + 55, panel.W - 80, 292),
                    panel.X + panel.W / 2.f, panel.Y + 342.f, person.Age == cas::CASAge::Child ? 176.f : 250.f, 0.f, true);
            }
        }
        auto& strings = FrontStrings::Get();
        auto frame = original::Raster(top);
        odh_host::TextOverlayStyle title; title.x = panel.X + 6; title.y = panel.Y + 10;
        title.width = panel.W - 12; title.height = 48; title.font_size_px = 21; title.centered = true; title.padding = 0;
        title.background = {0,0,0,0}; title.foreground = {255,255,255,255};
        odh_host::draw_text_overlay(frame, original::LegacyToUTF8(strings.Get(220, 4, "Please Select Outfit")), original::TextLanguage(), title);
        original::Copy(frame, top);
        _Btns.resize(4);
        _Btns[0].R = Rect(panel.X + 36, panel.Y + 358, 100, 33);
        _Btns[1].R = Rect(panel.X + 171, panel.Y + 358, 100, 33);
        _Btns[0].Label = strings.Get(152, 0, "OK"); _Btns[1].Label = strings.Get(152, 1, "Cancel");
        _Btns[0].Disabled = !ready;
        for (int i = 0; i < 2; ++i) { _Btns[i].Selected = _DesktopPressed == i; _Btns[i].Draw(top); }
        _Btns[2].R = Rect(panel.X + 28, panel.Y + 180, 18, 34);
        _Btns[3].R = Rect(panel.Right() - 46, panel.Y + 180, 18, 34);
        for (int i = 2; i < 4; ++i) UIGraphics::Get().DrawButton(top,
            i == 2 ? "Nbhd/DesignCharSkinsLeftBtn.bmp" : "Nbhd/DesignCharSkinsRightBtn.bmp",
            _DesktopPressed == i ? ButtonState::Pressed : ButtonState::Normal, _Btns[i].R);
        return;
    }
#endif
    _CompactClothesOpen = true;
    const auto& dialog = s.Dialogs.front();
    auto& strings = FrontStrings::Get();
    const int count = int(_Outfits.size());
    const int page = std::max(0, _OutfitSel) / outfitsPerPage;
    if (_OutfitThumbPage != page) {
        _OutfitThumbPage = page;
        for (int slot = 0; slot < outfitsPerPage; ++slot) {
            const int index = page * outfitsPerPage + slot;
            _OutfitThumbs[size_t(slot)] = index < count ? OutfitThumbnail(_Outfits[size_t(index)]) : Canvas();
        }
    }
    if (_OutfitRendered != _OutfitSel) {
        _OutfitRendered = _OutfitSel;
        _OutfitPreview = {};
        _OutfitReady = false;
        auto* avatar = dynamic_cast<FSO::SimAntics::VMAvatar*>(s.VM()->GetObjectById(dialog.AvatarID));
        if (avatar && _OutfitSel >= 0) {
            const auto body = FSO::SimAntics::Engine::VMSuitProvider::BodyStringsOf(avatar);
            if (body.size() > 14) {
                // A static pose fits the compact screen. Keep one image and release the depth buffer
                // and preview avatar after drawing it. The live avatar never changes.
                const auto person = OutfitDescription(body, _Outfits[size_t(_OutfitSel)]);
                auto preview = std::make_unique<cas::CASSimPreview>();
                bool head = false, dressed = false;
                preview->Set(person, &head, &dressed);
                _OutfitReady = preview->Valid() && head && dressed;
                if (_OutfitReady) {
                    _OutfitPreview.Resize(outfitPreviewWidth, outfitPreviewHeight);
                    std::fill(_OutfitPreview.Px.begin(), _OutfitPreview.Px.end(), 0u);
                    const auto pixels = preview->Draw(_OutfitPreview, Rect(0, 0, outfitPreviewWidth, outfitPreviewHeight),
                        outfitPreviewWidth / 2.f, outfitPreviewHeight - 6.f,
                        person.Age == cas::CASAge::Child ? 102.f : 145.f, 0.f, false).Pixels;
                    if (!pixels) _OutfitPreview = {};
                }
            }
        }
    }

    auto& art = FrontArt::Get();
    const auto panel = [&](Canvas& canvas, const Rect& rect) {
        if (art.DialogTiler.Width)
            NineSlice(canvas, art.DialogTiler, rect, 14);
        else
            canvas.FillRoundRect(rect, 10, RGBA(14, 22, 96, 245));
    };
    top.Dim(0, 0, top.Width, top.Height, 150);
    const Rect box(8, 12, top.Width - 16, top.Height - 24);
    panel(top, box);
    const std::string title = dialog.Title.empty() ? strings.GetUTF8(220, 4, "Please Select Outfit")
        : original::DialogStringUTF8(dialog.Title, dialog.TextUTF8);
    TextCenteredUTF8(top, TS1Size::S16, Rect(box.X + 8, box.Y + 8, box.W - 16, 22),
                     FitUTF8(TS1Size::S16, title, box.W - 16), RGBA(255, 216, 96));
    const int previewX = box.X + 14, previewY = box.Y + 38;
    if (_OutfitPreview.Width) {
        top.Blit(_OutfitPreview.Px.data(), _OutfitPreview.Width, _OutfitPreview.Height, previewX, previewY, true);
    } else if (_OutfitSel >= 0) {
        const auto& thumb = _OutfitThumbs[size_t(_OutfitSel % outfitsPerPage)];
        if (thumb.Width)
            top.BlitScaled(thumb.Px.data(), thumb.Width, thumb.Height, Rect(previewX + 16, previewY + 20, 112, 112), false);
    }
    const int textX = previewX + outfitPreviewWidth + 12;
    const int textWidth = box.Right() - textX - 12;
    const auto lines = WrapUTF8(TS1Size::S12, original::DialogStringUTF8(dialog.Message, dialog.TextUTF8), textWidth);
    for (size_t i = 0; i < lines.size() && i < 9; ++i)
        TextUTF8(top, TS1Size::S12, textX, previewY + int(i) * 17, lines[i], RGBA(255, 255, 255));

    bottom.Dim(0, 0, bottom.Width, bottom.Height, 170);
    const Rect strip(4, 4, bottom.Width - 8, bottom.Height - 8);
    panel(bottom, strip);
    TextCenteredUTF8(bottom, TS1Size::S12, Rect(strip.X + 8, strip.Y + 6, strip.W - 16, 16),
                     FitUTF8(TS1Size::S12, title, strip.W - 16), RGBA(255, 216, 96));
    for (int slot = 0; slot < outfitsPerPage && page * outfitsPerPage + slot < count; ++slot) {
        const int index = page * outfitsPerPage + slot;
        const auto rect = OutfitCell(slot);
        const bool selected = index == _OutfitSel;
        bottom.FillRoundRect(rect, 6, selected ? RGBA(40, 90, 190) : RGBA(0, 0, 40));
        if (selected) bottom.StrokeRoundRect(rect.X, rect.Y, rect.W, rect.H, 6, RGBA(0, 255, 255));
        const auto& thumb = _OutfitThumbs[size_t(slot)];
        if (thumb.Width) bottom.Blit(thumb.Px.data(), thumb.Width, thumb.Height, rect.X + 2, rect.Y + 2, false);
        auto name = OutfitTexture(_Outfits[size_t(index)]);
        const auto prefix = name.find('_');
        if (prefix != std::string::npos) name.erase(0, prefix + 1);
        const auto nameLines = WrapUTF8(TS1Size::S9, original::UIString(name), rect.W - 4);
        for (size_t i = 0; i < nameLines.size() && i < 2; ++i) {
            const Rect label(rect.X + 2, rect.Y + 57 + int(i) * 11, rect.W - 4, 11);
            TextCenteredUTF8(bottom, TS1Size::S9, label, nameLines[i], RGBA(220, 230, 255));
        }
    }
    if (page > 0) bottom.FillTriangle(8, 120, 20, 104, 20, 136, RGBA(150, 200, 255));
    if ((page + 1) * outfitsPerPage < count) bottom.FillTriangle(312, 120, 300, 104, 300, 136, RGBA(150, 200, 255));
    _Btns.resize(2);
    _Btns[0].R = outfitControls[0];
    _Btns[1].R = outfitControls[1];
    _Btns[0].Label = strings.GetUTF8(152, 0, "OK");
    _Btns[1].Label = strings.GetUTF8(152, 1, "Cancel");
    _Btns[0].Disabled = !_OutfitReady;
    _Btns[1].Disabled = false;
    for (size_t i = 0; i < _Btns.size(); ++i) {
        _Btns[i].Selected = _OutfitPressed == OutfitOK + int(i);
        _Btns[i].Draw(bottom, true);
    }
}

// ---- FIX(sims): the spellbook (dialog type 12)
static const int kSpellRowY = 33, kSpellRowH = 24, kSpellRows = 6;

namespace {
const Rect spellBack(8, 203, 86, 28), spellClose(108, 203, 104, 28), spellNext(226, 203, 86, 28);
const Rect spellReadUp(218, 180, 44, 20), spellReadDown(268, 180, 44, 20);
enum SpellControl { SpellNone = -1, SpellBack, SpellNext, SpellClose, SpellReadUp, SpellReadDown, SpellFirstRow };
Rect SpellRow(int row) { return Rect(12, kSpellRowY + row * kSpellRowH, 296, kSpellRowH - 2); }

std::shared_ptr<FSO::SimAntics::Model::TSOPlatform::VMAsyncState> SpellbookWait(LotSession& s) {
    const auto* caller = s.VM() ? s.VM()->GetObjectById(s.Dialogs.front().CallerID) : nullptr;
    return caller && caller->Thread ? caller->Thread->BlockingState : nullptr;
}
#ifndef __3DS__
Rect BookPanel(const Canvas& canvas) { return Rect((canvas.Width-600)/2,std::max(0,(canvas.Height-600)/2+10),600,380); }
struct {
    AppInput pointer;
    OriginalHover hover;
} desktopSpellbook;
#endif
}

bool SimDialogView::UpdateSpellbook(LotSession& s, const AppInput& in) {
#ifndef __3DS__
    if (_DesktopWidth) {
        if (_DesktopType != 12 || _Btns.size() != 3) return true;
        const auto& book=ReadSpellbook(s,s.Dialogs.front().AvatarID,true);desktopSpellbook.pointer=in;
        const int pages=std::max(1,(int(book.rows.size())+3)/4);
        const auto page=[&](int value){value=std::clamp(value,0,pages-1);if(value!=_SpellPage){_SpellPage=value;_SpellSel=0;_DesktopFirstLine=0;desktopSpellbook.hover.Clear();}};
        if(in.Down&BTN_LEFT)page(_SpellPage-1);
        if(in.Down&BTN_RIGHT)page(_SpellPage+1);
        if(in.Down&BTN_UP){_SpellSel=std::max(0,_SpellSel-1);_DesktopFirstLine=0;}
        if(in.Down&BTN_DOWN){_SpellSel=std::min(std::max(0,std::min(4,int(book.rows.size())-_SpellPage*4)-1),_SpellSel+1);_DesktopFirstLine=0;}
        _DesktopFirstLine=std::clamp(_DesktopFirstLine-(in.WheelY+in.ReadingScroll)*3,0,_DesktopMaxFirstLine);
        int hit=-1;
        for(size_t i=0;i<_Btns.size();++i)if(_Btns[i].R.Contains(in.TouchX,in.TouchY))hit=int(i);
        for(const auto& row:_DesktopChoiceRects)if(row.second.Contains(in.TouchX,in.TouchY))hit=10+int(row.first%4);
        if(in.PointerCancelled)_DesktopPressed=-1;
        if(in.TouchDown)_DesktopPressed=hit;
        int choice=-1;
        if(in.TouchUp){if(hit==_DesktopPressed)choice=hit;_DesktopPressed=-1;}
        if(in.TextCancel||(in.Down&BTN_B))choice=2;
        if(choice==0)page(_SpellPage-1);
        else if(choice==1)page(_SpellPage+1);
        else if(choice>=10){_SpellSel=choice-10;_DesktopFirstLine=0;desktopSpellbook.hover.Clear();}
        else if(choice==2){
            FrontSound("ui_click");s.RespondDialog(0);_SpellPage=_SpellSel=0;_DesktopFirstLine=_DesktopMaxFirstLine=0;
            _DesktopWidth=0;_DesktopType=0;_DesktopPressed=-1;_DesktopMessageIdentity.clear();_Btns.clear();_DesktopChoiceRects.clear();desktopSpellbook.hover.Clear();
        }
        return true;
    }
#endif
    if (_CompactBookIdentity.empty() || in.PointerCancelled || _CompactBookWait.lock() != SpellbookWait(s)) {
        _CompactBookPressed = SpellNone;
        return true;
    }
    const auto& book = ReadSpellbook(s, s.Dialogs.front().AvatarID, false);
    const int count = int(book.rows.size());
    const int pages = std::max(1, (count + kSpellRows - 1) / kSpellRows);
    const int visible = std::clamp(count - _SpellPage * kSpellRows, 0, kSpellRows);
    const auto hitControl = [&]() -> int {
        const auto hit = [&](Rect bounds) { return bounds.Contains(in.TouchX, in.TouchY); };
        if (hit(spellClose)) return SpellClose;
        // Page controls can change availability while a touch is held.
        // Keep the target and let turnPage clamp when the action is applied.
        if (hit(spellBack)) return SpellBack;
        if (hit(spellNext)) return SpellNext;
        if (_SpellDetailLine > 0 && hit(spellReadUp)) return SpellReadUp;
        if (_SpellDetailLine < _SpellDetailLast && hit(spellReadDown)) return SpellReadDown;
        for (int row = 0; row < visible; ++row)
            if (hit(SpellRow(row))) return SpellFirstRow + row;
        return SpellNone;
    };
    const int hit = (in.TouchDown || in.TouchUp) ? hitControl() : SpellNone;
    if (in.TouchDown) _CompactBookPressed = hit;
    const int touched = in.TouchUp && std::exchange(_CompactBookPressed, SpellNone) == hit ? hit : SpellNone;
    const auto select = [&](int row) {
        const int visible = std::clamp(count - _SpellPage * kSpellRows, 0, kSpellRows);
        _SpellSel = std::clamp(row, 0, std::max(0, visible - 1));
        _SpellDetailLine = 0;
    };
    const auto turnPage = [&](int direction) {
        const int page = std::clamp(_SpellPage + direction, 0, pages - 1);
        if (page != _SpellPage) {
            _SpellPage = page;
            _SpellSel = _SpellDetailLine = 0;
        }
    };
    if (in.Down & (BTN_LEFT | BTN_L)) turnPage(-1);
    if (in.Down & (BTN_RIGHT | BTN_R)) turnPage(1);
    if (in.Down & BTN_UP) select(_SpellSel - 1);
    if (in.Down & BTN_DOWN) select(_SpellSel + 1);
    _SpellDetailLine = std::clamp(_SpellDetailLine + int((in.Down & BTN_Y) || touched == SpellReadDown) -
                                   int((in.Down & BTN_X) || touched == SpellReadUp), 0, _SpellDetailLast);
    // As on PC, a completed tap is independent of controller navigation.
    if (touched == SpellBack) turnPage(-1);
    else if (touched == SpellNext) turnPage(1);
    else if (touched >= SpellFirstRow) select(touched - SpellFirstRow);
    if (in.TextCancel || (in.Down & BTN_B) || touched == SpellClose) {
        FrontSound("ui_click");
        _CompactBookIdentity.clear();
        _CompactBookWait.reset();
        _CompactBookPressed = SpellNone;
        _SpellIcons = {};
        _SpellDescription.clear();
        _SpellIngredientNames = {};
        _SpellPage = _SpellSel = _SpellDetailLine = _SpellDetailLast = 0;
        s.RespondDialog(0);
    }
    return true;
}

void SimDialogView::DrawSpellbook(LotSession& s, Canvas& top, Canvas& bottom) {
#ifndef __3DS__
    if (&top == &bottom) {
        auto& book=ReadSpellbook(s,s.Dialogs.front().AvatarID,true);
        const auto identity="book:"+std::to_string(s.Dialogs.front().CallerID)+":"+book.key;
        if(_DesktopMessageIdentity!=identity){_SpellPage=_SpellSel=0;_DesktopFirstLine=0;_DesktopPressed=-1;_DesktopMessageIdentity=identity;desktopSpellbook.hover.Clear();}
        _DesktopWidth=top.Width;_DesktopType=12;
        const auto panel=BookPanel(top);auto& graphics=UIGraphics::Get();
        graphics.DrawImage(top,"cpanel/Backgrounds/magicbookbkg.bmp",panel);
        const int pages=std::max(1,(int(book.rows.size())+3)/4);
        _SpellPage=std::clamp(_SpellPage,0,pages-1);
        const int visible=std::max(0,std::min(4,int(book.rows.size())-_SpellPage*4));
        _SpellSel=std::clamp(_SpellSel,0,std::max(0,visible-1));_DesktopChoiceRects.clear();
        std::string hoverName;uint64_t hoverTarget=0;Rect hoverRect;
        const auto* rowArt=graphics.Image("Nbhd/SpellPickItemBkg.bmp");
        for(int row=0;row<visible;++row){
            const int index=_SpellPage*4+row;const auto& recipe=book.rows[size_t(index)];
            const Rect bounds(panel.X+48,panel.Y+52+row*68,240,68);
            _DesktopChoiceRects.push_back({size_t(index),bounds});
            if(rowArt&&rowArt->Width==240&&rowArt->Height==204){
                const int state=row==_SpellSel?2:bounds.Contains(desktopSpellbook.pointer.TouchX,desktopSpellbook.pointer.TouchY)?1:0;
                Canvas tile;Crop(*rowArt,tile,0,state*68,240,68);top.Blit(tile.Px.data(),tile.Width,tile.Height,bounds.X,bounds.Y,true);
            }
            for(int ingredient=0;ingredient<3;++ingredient){
                const auto& source=recipe.ingredients[size_t(ingredient)];
                const Rect cell(panel.X+81+ingredient*68,panel.Y+65+row*68,45,45);
                graphics.DrawButton(top,"cpanel/People/PeopleTemplate.bmp",ButtonState::Normal,cell);
                if(source.icon.Width&&source.icon.Height){
                    const float scale=std::min({1.f,41.f/source.icon.Width,41.f/source.icon.Height});
                    const int width=std::max(1,int(source.icon.Width*scale)),height=std::max(1,int(source.icon.Height*scale));
                    top.BlitScaled(source.icon.Px.data(),source.icon.Width,source.icon.Height,Rect(cell.X+(cell.W-width)/2,cell.Y+(cell.H-height)/2,width,height),true);
                }
                if(cell.Contains(desktopSpellbook.pointer.TouchX,desktopSpellbook.pointer.TouchY)){hoverName=source.name;hoverTarget=(uint64_t(recipe.recipe)<<32)|uint64_t(ingredient+1);hoverRect=cell;}
            }
        }
        auto frame=original::Raster(top);
        const auto text=[&](const std::string& value,Rect box,int pixels,bool centered=false){
            odh_host::TextOverlayStyle style;style.x=box.X;style.y=box.Y;style.width=box.W;style.height=box.H;style.font_size_px=pixels;style.padding=0;
            style.foreground={195,205,205,255};style.background={0,0,0,0};style.centered=centered;
            return odh_host::draw_text_overlay(frame,value,original::TextLanguage(),style);
        };
        text(book.caption,Rect(panel.X+50,panel.Y+12,250,22),16);
        if(visible){
            const auto& selected=book.rows[size_t(_SpellPage*4+_SpellSel)];
            text(selected.title,Rect(panel.X+333,panel.Y+12,260,22),16);
            odh_host::TextOverlayStyle body;body.x=panel.X+336;body.y=panel.Y+54;body.width=256;body.height=175;
            body.font_size_px=12;body.padding=0;body.wrap_lines=true;body.background={0,0,0,0};body.foreground={195,205,205,255};body.first_line=size_t(_DesktopFirstLine);
            const auto page=odh_host::draw_text_overlay(frame,selected.description,original::TextLanguage(),body);
            _DesktopFirstLine=int(page.first_line);_DesktopMaxFirstLine=int(page.max_first_line);
            if (_DesktopMaxFirstLine > 0) _ReadingArea = {body.x,body.y,body.width,body.height};
        }else _DesktopFirstLine=_DesktopMaxFirstLine=0;
        text(Format(book.page,{std::to_string(_SpellPage+1),std::to_string(pages)}),Rect(panel.X+208,panel.Y+330,114,33),15,true);
        original::Copy(frame,top);
        if(visible)graphics.DrawImage(top,book.rows[size_t(_SpellPage*4+_SpellSel)].art,Rect(panel.X+435,panel.Y+232,130,90));
        _Btns.resize(3);_Codes.clear();
        _Btns[0].Label=book.back;_Btns[1].Label=book.next;_Btns[2].Label=FrontStrings::Get().Get(152,1,"Cancel");
        _Btns[0].R=Rect(panel.X+52,panel.Y+330,100,33);_Btns[1].R=Rect(panel.X+324,panel.Y+330,104,33);_Btns[2].R=Rect(panel.X+470,panel.Y+330,110,33);
        for(int i=0;i<3;++i){_Btns[i].Disabled=false;_Btns[i].Selected=_DesktopPressed==i;_Btns[i].Draw(top);}
        desktopSpellbook.hover.Draw(top,desktopSpellbook.pointer,hoverName,hoverTarget,uint64_t(reinterpret_cast<uintptr_t>(s.VM())),uint64_t(_SpellPage*4+_SpellSel),hoverRect);
        return;
    }
#endif
    const auto& dialog = s.Dialogs.front();
    const auto& book = ReadSpellbook(s, dialog.AvatarID, false);
    const auto identity = std::to_string(dialog.CallerID) + ":" + book.key;
    const auto wait = SpellbookWait(s);
    if (_CompactBookIdentity != identity || _CompactBookWait.lock() != wait) {
        _CompactBookIdentity = identity;
        _CompactBookWait = wait;
        _CompactBookPressed = SpellNone;
        _SpellPage = _SpellSel = _SpellDetailLine = 0;
        _SpellIconRecipe = -1;
    }
    const int count = int(book.rows.size());
    const int pages = std::max(1, (count + kSpellRows - 1) / kSpellRows);
    _SpellPage = std::clamp(_SpellPage, 0, pages - 1);
    const int visible = std::clamp(count - _SpellPage * kSpellRows, 0, kSpellRows);
    _SpellSel = std::clamp(_SpellSel, 0, std::max(0, visible - 1));
    auto& graphics = UIGraphics::Get();
    top.Dim(0, 0, top.Width, top.Height, 150);
    const Rect panel(6, 6, top.Width - 12, top.Height - 12);
    if (!graphics.DrawImage(top, "cpanel/Backgrounds/magicbookbkg.bmp", panel))
        top.FillRoundRect(panel, 8, RGBA(0, 0, 80));
    top.FillRoundRect(Rect(16, 16, top.Width - 32, top.Height - 32), 8, RGBA(0, 8, 49, 205));
    const auto caption = book.caption.empty() ? std::string("Spellbook") : book.caption;
    TextCenteredUTF8(top, TS1Size::S14, Rect(21, 20, top.Width - 42, 22),
                     FitUTF8(TS1Size::S14, caption, top.Width - 42), theme::TextYellow);

    _SpellDetailLast = 0;
    if (visible) {
        const int index = _SpellPage * kSpellRows + _SpellSel;
        const auto& recipe = book.rows[size_t(index)];
        const int descriptionWidth = top.Width - 174;
        constexpr int ingredientTop = 134;
        constexpr int ingredientWidth = 102;
        const int ingredientRowHeight = std::max(1, (top.Height - 16 - ingredientTop) / int(recipe.ingredients.size()));
        const int ingredientLineHeight = TextH(TS1Size::S9) + 1;
        const int ingredientLinesVisible = std::max(1, ingredientRowHeight / ingredientLineHeight);
        if (_SpellIconRecipe != index) {
            _SpellIconRecipe = index;
            _SpellDescriptionWidth = 0;
            for (size_t slot = 0; slot < recipe.ingredients.size(); ++slot) {
                const auto& ingredient = recipe.ingredients[slot];
                _SpellIcons[slot] = SpellbookIngredientImage(ingredient.guid);
                _SpellIngredientNames[slot] = WrapUTF8(TS1Size::S9, ingredient.name, ingredientWidth);
            }
        }
        if (_SpellDescriptionWidth != descriptionWidth) {
            _SpellDescriptionWidth = descriptionWidth;
            _SpellDescription = WrapUTF8(TS1Size::S10, recipe.description, descriptionWidth);
            for (size_t slot = 0; slot < recipe.ingredients.size(); ++slot) {
                if (int(_SpellIngredientNames[slot].size()) <= ingredientLinesVisible) continue;
                // Keep longer localizations readable through the existing detail scroll.
                auto fullName = WrapUTF8(TS1Size::S10, recipe.ingredients[slot].name, descriptionWidth);
                _SpellDescription.emplace_back();
                for (auto& line : fullName) _SpellDescription.push_back(std::move(line));
            }
        }
        graphics.DrawImage(top, recipe.art, Rect(top.Width - 143, 52, 119, 82));
        TextUTF8(top, TS1Size::S12, 23, 48, FitUTF8(TS1Size::S12, recipe.title, top.Width - 174),
             recipe.known ? RGBA(160, 255, 180) : theme::TextYellow);
        const auto& lines = _SpellDescription;
        const int lineHeight = TextH(TS1Size::S10) + 2;
        const int linesVisible = std::max(1, (top.Height - 92) / lineHeight);
        _SpellDetailLast = std::max(0, int(lines.size()) - linesVisible);
        _SpellDetailLine = std::clamp(_SpellDetailLine, 0, _SpellDetailLast);
        for (int line = _SpellDetailLine; line < int(lines.size()) && line < _SpellDetailLine + linesVisible; ++line)
            TextUTF8(top, TS1Size::S10, 23, 72 + (line - _SpellDetailLine) * lineHeight, lines[size_t(line)], theme::TextBright);
        for (size_t slot = 0; slot < recipe.ingredients.size(); ++slot) {
            const int y = ingredientTop + int(slot) * ingredientRowHeight;
            const auto& icon = _SpellIcons[slot];
            if (icon.Width && icon.Height) {
                const float scale = std::min(18.f / icon.Width, 18.f / icon.Height);
                const int width = std::max(1, int(scale * icon.Width));
                const int height = std::max(1, int(scale * icon.Height));
                top.BlitScaled(icon.Px.data(), icon.Width, icon.Height, Rect(top.Width - 145, y, width, height), true);
            }
            const auto& name = _SpellIngredientNames[slot];
            const int visibleLines = std::min(ingredientLinesVisible, int(name.size()));
            for (int line = 0; line < visibleLines; ++line) {
                TextUTF8(top, TS1Size::S9, top.Width - 124, y + 1 + line * ingredientLineHeight,
                         name[size_t(line)], theme::TextBright);
            }
        }
    }

    bottom.Dim(0, 0, bottom.Width, bottom.Height, 170);
    bottom.FillRoundRect(Rect(4, 4, bottom.Width - 8, bottom.Height - 8), 10, RGBA(14, 22, 96));
    const auto page = book.page.empty() ? "%s / %s" : book.page;
    TextCenteredUTF8(bottom, TS1Size::S12, Rect(12, 10, 296, 18),
                     Format(page, {std::to_string(_SpellPage + 1), std::to_string(pages)}), theme::TextYellow);
    for (int row = 0; row < visible; ++row) {
        const auto& recipe = book.rows[size_t(_SpellPage * kSpellRows + row)];
        const Rect line = SpellRow(row);
        const bool selected = row == _SpellSel;
        bottom.FillRoundRect(line, 4, selected ? RGBA(40, 90, 190) : RGBA(0, 0, 50));
        if (selected) bottom.StrokeRoundRect(line.X, line.Y, line.W, line.H, 4, RGBA(0, 255, 255));
        TextUTF8(bottom, TS1Size::S10, line.X + 6, line.Y + 5,
                 FitUTF8(TS1Size::S10, recipe.title, line.W - 12),
             recipe.known ? RGBA(160, 255, 180) : theme::TextBright);
    }
    const auto button = [&](Rect rect, const std::string& label, bool enabled) {
        TextButton control;
        control.R = rect;
        control.Label = label;
        control.Disabled = !enabled;
        control.Draw(bottom, true);
    };
    if (_SpellDetailLast) {
        button(spellReadUp, "X ^", _SpellDetailLine > 0);
        button(spellReadDown, "Y v", _SpellDetailLine < _SpellDetailLast);
    }
    button(spellBack, book.back.empty() ? "<" : book.back, _SpellPage > 0);
    button(spellNext, book.next.empty() ? ">" : book.next, _SpellPage + 1 < pages);
    button(spellClose, FrontStrings::Get().GetUTF8(152, 1, "Cancel"), true);
}

bool SimDialogView::UpdateCompactPage(uint64_t dialogId, const AppInput& in, bool modal) {
    if (_CompactDialogId != dialogId || in.PointerCancelled) {
        _CompactPagePressed = -1;
        return false;
    }
    enum PageControl { None = -1, LessonToggle, PreviousPage, NextPage };
    const auto target = [&]() -> int {
        const auto hit = [&](const Rect& rect) { return rect.W && rect.Contains(in.TouchX, in.TouchY); };
        if (hit(_CompactLessonToggle)) return LessonToggle;
        if (_CompactLastPage && hit(_CompactPrevious)) return PreviousPage;
        if (_CompactLastPage && hit(_CompactNext)) return NextPage;
        return None;
    };
    const int hit = (in.TouchDown || in.TouchUp) ? target() : None;
    if (in.TouchDown) _CompactPagePressed = hit;
    const bool captured = _CompactPagePressed != None;
    const int clicked = in.TouchUp && std::exchange(_CompactPagePressed, None) == hit ? hit : None;
    if (clicked == LessonToggle) {
        _CompactLessonOpen = !_CompactLessonOpen;
        return true;
    }
    if (!_CompactLastPage) return captured;
    const bool previous = clicked == PreviousPage || (modal && (in.Down & BTN_UP));
    const bool next = clicked == NextPage || (modal && (in.Down & BTN_DOWN));
    if (previous || next) {
        const int page = _CompactFirstLine / _CompactPageLines + int(next) - int(previous);
        _CompactFirstLine = std::clamp(page, 0, _CompactLastPage) * _CompactPageLines;
    }
    return captured;
}

static int StepPhonebookContact(int selected, int count, int delta) {
    if (!count || !delta) return selected;
    if (selected < 0 && delta < 0) selected = 0;
    return (selected + delta % count + count) % count;
}

bool SimDialogView::Update(LotSession& s, const AppInput& in) {
    const auto dialogId = s.FrontDialogPresentationId();
    if (_PagedInput.IsOpen()) {
        if (!dialogId || _PagedInputOwner != dialogId) {
            _PagedInput.Close();
            _PagedInputOwner = 0;
        } else {
            const auto input = _PagedInput.Update(in, !_DesktopWidth);
            if (input) {
                _PagedInputOwner = 0;
                if (input->Accepted && !_Codes.empty()) {
                    FrontSound("ui_click");
                    s.RespondDialog(_Codes.front(), input->Value);
                    _Btns.clear(); _Codes.clear();
                    _CompactDialogId = 0;
                    _DesktopMessageIdentity.clear();
                    _DesktopInput.clear();
                    _DesktopPressed = -1;
                }
            }
            return true;
        }
    }
    if (!_CompactBookIdentity.empty() && (s.Dialogs.empty() || s.Dialogs.front().Type != 12)) {
        _CompactBookIdentity.clear();
        _CompactBookWait.reset();
        _CompactBookPressed = SpellNone;
        _SpellIcons = {};
        _SpellDescription.clear();
        _SpellIngredientNames = {};
    }
    if (_PhonePortraitGUID && (s.Dialogs.empty() || s.Dialogs.front().Type != 10)) {
        _PhonePortraitGUID = 0;
        _PhonePortrait = {};
    }
    if (_CompactClothesOpen && (s.Dialogs.empty() || s.Dialogs.front().Type != 6)) {
        ResetClothes();
        _Btns.clear();
    }
    if (s.Dialogs.empty()) {
        if (in.PointerCancelled || !_SituationHelpTarget || !s.VM() ||
            _SituationHelpTarget != s.VM()->TS1TutorialHelpTarget()) {
            _SituationHelpPressed = false;
            return false;
        }
        const bool hit = _SituationHelpRect.Contains(in.TouchX, in.TouchY);
        if (in.TouchDown) _SituationHelpPressed = hit;
        const bool consumed = _SituationHelpPressed;
        if (in.TouchUp) {
            _SituationHelpPressed = false;
            if (hit && consumed && s.VM()->ShowTS1TutorialSituation()) FrontSound("ui_click");
        }
        return consumed;
    }
    if (IsLotSelection(s.Dialogs.front().Type)) return false;
    if (s.Dialogs.front().Type == 4 && s.Dialogs.front().Tutorial && !s.Dialogs.front().Block) {
        if (!_DesktopWidth) return UpdateCompactPage(dialogId, in, false);
        // A lesson can be folded without replying to its VM prompt.
        const int scroll = in.ReadingScroll ? in.ReadingScroll :
            _DesktopTutorialCard.Contains(in.TouchX, in.TouchY) ? in.WheelY : 0;
        if (scroll && _DesktopMaxFirstLine && _DesktopTutorialCard.W) {
            _DesktopFirstLine=std::clamp(_DesktopFirstLine-scroll*3,0,_DesktopMaxFirstLine);
            return true;
        }
        if (in.PointerCancelled) _DesktopTutorialTogglePressed = false;
        const bool toggle = _DesktopTutorialToggle.W &&
            _DesktopTutorialToggle.Contains(in.TouchX,in.TouchY);
        if (in.TouchDown) _DesktopTutorialTogglePressed = toggle;
        if (in.TouchUp && _DesktopTutorialTogglePressed) {
            _DesktopTutorialTogglePressed = false;
            if (toggle) { _DesktopHelpOpen = !_DesktopHelpOpen; FrontSound("ui_click"); }
            return true;
        }
        if (_DesktopTutorialTogglePressed || (toggle && (in.TouchDown || in.TouchUp || in.Touching)))
            return true;
        return false; // The lesson advances through the lot controls, including Escape.
    }
    if (!_DesktopWidth && s.Dialogs.front().Type == 4 && !s.Dialogs.front().Block &&
        !_CompactHelpOpen && _CompactHelpButton.Width) {
        if (in.PointerCancelled) _CompactHelpPressed = false;
        const bool hit = _CompactHelpRect.Contains(in.TouchX,in.TouchY);
        if (in.TouchDown) _CompactHelpPressed = hit;
        const bool consumed = _CompactHelpPressed;
        if (in.TouchUp) {
            _CompactHelpPressed = false;
            if (hit && consumed) { _CompactHelpOpen = true; FrontSound("ui_click"); }
        }
        return consumed;
    }
    if (_DesktopWidth && s.Dialogs.front().Type == 4 && !s.Dialogs.front().Block && !_DesktopHelpOpen && _DesktopHelpButton.Width) {
        const Rect button(_DesktopWidth - _DesktopHelpButton.Width, 0, _DesktopHelpButton.Width, _DesktopHelpButton.Height);
        if (in.PointerCancelled) _DesktopPressed = -1;
        const bool hit = button.Contains(in.TouchX, in.TouchY);
        if (in.TouchDown) _DesktopPressed = hit ? 0 : -1;
        if (in.TouchUp) {
            const bool open = hit && _DesktopPressed == 0; _DesktopPressed = -1;
            if (open) { _DesktopHelpOpen = true; FrontSound("ui_click"); return true; }
        }
        // Pending nonblocking help must not capture the lot's ordinary controls.
        return hit && (in.TouchDown || in.TouchUp || in.Touching);
    }
    if (s.Dialogs.front().Type == 9) return UpdatePetChoice(s, in);
    if (s.Dialogs.front().Type == 10 && !_DesktopWidth) return UpdateCompactPhonebook(s, in);
    if (s.Dialogs.front().Type == 6) return UpdateClothes(s, in); // TS1(sims)
    if (s.Dialogs.front().Type == 12) return UpdateSpellbook(s, in); // FIX(sims)
    // Scrolling and answering are independent. Only a pointer gesture
    // captured by the page controls is withheld from the response buttons.
    const bool pagePointer = !_DesktopWidth && UpdateCompactPage(dialogId, in, true);
    if(!_DesktopWidth)Layout(s);
    if(_DesktopWidth) {
        if(in.PointerCancelled)_DesktopPressed=-1;
        if(_DesktopType==10){
            const auto& choices=s.Dialogs.front().Choices;
            if(!choices.empty()){
                auto found=std::find_if(choices.begin(),choices.end(),[&](const auto& choice){return std::to_string(choice.Value)==_DesktopInput;});
                const int old=found==choices.end()?-1:int(found-choices.begin());
                const int delta=-in.WheelY-in.ReadingScroll+((in.Down&BTN_DOWN)?1:0)-((in.Down&BTN_UP)?1:0);
                if(delta)_DesktopInput=std::to_string(choices[size_t(StepPhonebookContact(old,int(choices.size()),delta))].Value);
                if(in.TouchDown)for(const auto& row:_DesktopChoiceRects)if(row.second.Contains(in.TouchX,in.TouchY))_DesktopInput=std::to_string(choices[row.first].Value);
            }
        }else _DesktopFirstLine=std::clamp(_DesktopFirstLine-(in.WheelY+in.ReadingScroll)*3+((in.Down&BTN_DOWN)?1:0)-((in.Down&BTN_UP)?1:0),0,_DesktopMaxFirstLine);
    }
    int chosen = -1;
    if(_DesktopWidth) {
        if(_DesktopType==3){
            if (in.ConsoleText) {
                if (!in.ConsoleText->Accepted) { _ConsoleTextDismissed = true; return true; }
                if (!FSO::SimAntics::VM::IsTS1TextInputValid(in.ConsoleText->Value)) return true;
                _DesktopInput = in.ConsoleText->Value;
                chosen = 0;
            }
            for(const auto& edit:in.TextEvents){
                if(edit.Kind==AppInput::TextEvent::Type::Insert && _DesktopInput.size()+edit.Text.size()<=4096)_DesktopInput+=edit.Text;
                else if(edit.Kind==AppInput::TextEvent::Type::Backspace && !_DesktopInput.empty()){
                    auto at=_DesktopInput.size()-1;while(at>0 && (uint8_t(_DesktopInput[at])&0xc0)==0x80)--at;_DesktopInput.erase(at);
                }
            }
        }
        int hit=-1;for(size_t i=0;i<_Btns.size();++i)if(_Btns[i].R.Contains(in.TouchX,in.TouchY))hit=int(i);
        if(in.TouchDown)_DesktopPressed=hit;
        if(in.TouchUp){if(hit>=0 && hit==_DesktopPressed)chosen=hit;_DesktopPressed=-1;}
    } else {
        const bool canceled = pagePointer || in.PointerCancelled || _CompactDialogId != dialogId;
        if (canceled || in.TouchDown) {
            for (auto& button : _Btns) button.Update(AppInput{});
        }
        if (!canceled) {
            for (size_t i = 0; i < _Btns.size(); ++i) {
                if (_Btns[i].Update(in)) chosen = int(i);
            }
        }
    }
    const bool openPagedEditor = _UsePagedText && in.DesktopAction == DesktopCommand::Live &&
        s.Dialogs.front().Type == uint8_t(FSO::SimAntics::Primitives::VMDialogType::TextEntry);
    if (chosen < 0 && ((in.Down & BTN_A) || (_DesktopWidth && in.TextAccept) || openPagedEditor)) chosen = 0;
    if(_DesktopWidth&&_DesktopType==10&&((in.Down&BTN_B)||in.TextCancel)){
        s.RespondDialog(0,"-1");_Btns.clear();_Codes.clear();_DesktopInput.clear();_DesktopMessageIdentity.clear();_DesktopPressed=-1;return true;
    }
    if (chosen < 0 && ((in.Down & BTN_B) || (_DesktopWidth && in.TextCancel))) chosen = (int)_Btns.size() - 1;
    if (_DesktopWidth && _DesktopType == 3 && _ConsoleTextDismissed && chosen == 0) {
        // A canceled applet leaves the underlying VM prompt intact. Its OK
        // button opens the keyboard again instead of submitting an empty edit.
        _ConsoleTextDismissed = false;
        return true;
    }
    if(_DesktopWidth&&_DesktopType==10&&chosen==0){
        const auto& dialog=s.Dialogs.front();
        if(!dialog.ChoicesReady||std::none_of(dialog.Choices.begin(),dialog.Choices.end(),[&](const auto& c){return std::to_string(c.Value)==_DesktopInput;}))return true;
    }
    if (chosen >= 0 && chosen < int(_Codes.size())) {
        std::string response;
        const auto& dialog = s.Dialogs.front();
        if (dialog.Type == uint8_t(FSO::SimAntics::Primitives::VMDialogType::TextEntry)) {
            if (_UsePagedText && chosen == 0 && !(in.Down & BTN_B) && !in.TextCancel) {
                auto title = original::DialogStringUTF8(dialog.Title, dialog.TextUTF8);
                if (title.empty()) title = InterfaceText("Enter text", "Digite o texto");
                _PagedInput.Start(std::move(title), _DesktopInput, FSO::SimAntics::VM::TS1TextInputMaxBytes, false);
                _PagedInputOwner = dialogId;
                return true;
            }
            if (_DesktopWidth) response = _DesktopInput;
            if (!FSO::SimAntics::VM::IsTS1TextInputValid(response)) return true;
        }
        FrontSound("ui_click");
        const int code = _Codes[(size_t)chosen];
        // Identically labelled queued notices must not inherit a held click
        // when this notice was answered with Enter or Escape.
        _Btns.clear(); _Codes.clear();
        #ifndef __3DS__
        if(_DesktopWidth&&_DesktopType==10){
            const auto& dialog=s.Dialogs.front();
            odh_host::PhonebookSelection offered;offered.ready=dialog.ChoicesReady;std::optional<size_t> selected;
            for(size_t i=0;i<dialog.Choices.size();++i){const auto& c=dialog.Choices[i];offered.choices.push_back({c.Label,c.Value});if(std::to_string(c.Value)==_DesktopInput)selected=i;}
            if(const auto response=odh_host::phonebook_button_response(offered,size_t(chosen),selected))s.RespondDialog(response->code,response->text);
        }else
#endif
        s.RespondDialog(code,response);
        _CompactDialogId = 0;
        _DesktopInput.clear();_DesktopMessageIdentity.clear();_DesktopPressed=-1;
    }
    return true;
}

namespace {
constexpr int CompactContacts = 7;
constexpr int CompactContactHeight = 21;
}

bool SimDialogView::DrawCompactPhonebook(LotSession& session, Canvas& canvas) {
    const auto& dialog = session.Dialogs.front();
    if (_DesktopType != 10 || _PhoneWait.lock() != dialog.ChoiceCallerState.lock()) {
        _PhoneWait = dialog.ChoiceCallerState;
        _PhoneSelected = -1;
        _PhoneFirst = 0;
        _DesktopPressed = -1;
        _PhonePortraitGUID = 0;
        _PhonePortrait = {};
    }
    _DesktopWidth = 0;
    _DesktopType = 10;
    const int count = int(dialog.Choices.size());
    auto& strings = FrontStrings::Get();
    const Rect panel(12, 8, canvas.Width - 24, canvas.Height - 16);
    canvas.FillRoundRect(panel, 9, RGBA(8, 14, 78));
    canvas.StrokeRoundRect(panel.X, panel.Y, panel.W, panel.H, 9, RGBA(137, 151, 212));
    TextCenteredUTF8(canvas, FontId::Bold, Rect(panel.X, 16, panel.W, 20),
        InterfaceTextUTF8("Call Neighbour", "Chamar Vizinho"), theme::TextBright);
    _DesktopChoiceRects.clear();
    for (int i = 0; i < CompactContacts && _PhoneFirst + i < count; ++i) {
        const int index = _PhoneFirst + i;
        const Rect row(panel.X + 10, 40 + i * CompactContactHeight, panel.W - 94, 19);
        canvas.FillRoundRect(row, 3, index == _PhoneSelected ? theme::ButtonHi : theme::ButtonBg);
        TextUTF8(canvas, TS1Size::S10, row.X + 6, row.Y + 3,
            FitUTF8(TS1Size::S10, dialog.Choices[size_t(index)].Label, row.W - 12), theme::TextBright);
        _DesktopChoiceRects.emplace_back(size_t(index), row);
    }
    if (_PhoneSelected >= 0 && _PhoneSelected < count) {
        const auto& choice = dialog.Choices[size_t(_PhoneSelected)];
        if (_PhonePortraitGUID != choice.GUID) {
            _PhonePortraitGUID = choice.GUID;
            _PhonePortrait = original::PhonebookPortrait(choice.GUID, false);
        }
        const Rect box(panel.Right() - 78, 68, 68, 73);
        canvas.FillRoundRect(box, 6, RGBA(4, 8, 40));
        canvas.StrokeRoundRect(box.X, box.Y, box.W, box.H, 6, theme::PanelEdge);
        if (_PhonePortrait.Width && _PhonePortrait.Height) {
            const float scale = std::min(58.f / _PhonePortrait.Width, 63.f / _PhonePortrait.Height);
            const int width = std::max(1, int(_PhonePortrait.Width * scale));
            const int height = std::max(1, int(_PhonePortrait.Height * scale));
            canvas.BlitScaled(_PhonePortrait.Px.data(), _PhonePortrait.Width, _PhonePortrait.Height,
                              Rect(box.X + (box.W - width) / 2, box.Y + (box.H - height) / 2, width, height), true);
        }
    }
    if (count == 0)
        TextCenteredUTF8(canvas, FontId::Small, Rect(panel.X, 76, panel.W, 20),
            InterfaceTextUTF8("No contacts", "Sem contatos"), theme::TextDim);
    _Btns.resize(4);
    _Btns[0].R = Rect(panel.X + 40, panel.Bottom() - 31, 90, 24);
    _Btns[1].R = Rect(panel.Right() - 130, panel.Bottom() - 31, 90, 24);
    _Btns[2].R = Rect(panel.X + 8, panel.Bottom() - 31, 24, 24);
    _Btns[3].R = Rect(panel.Right() - 32, panel.Bottom() - 31, 24, 24);
    _Btns[0].Label = InterfaceTextUTF8("Call", "Ligar");
    _Btns[1].Label = strings.GetUTF8(152, 1, "Cancel");
    _Btns[2].Label = "<";
    _Btns[3].Label = ">";
    _Btns[0].Disabled = !dialog.ChoicesReady || _PhoneSelected < 0 || _PhoneSelected >= count;
    _Btns[1].Disabled = false;
    _Btns[2].Disabled = _PhoneFirst == 0;
    _Btns[3].Disabled = _PhoneFirst + CompactContacts >= count;
    for (int i = 0; i < int(_Btns.size()); ++i) {
        _Btns[size_t(i)].Selected = _DesktopPressed == i;
        _Btns[size_t(i)].Draw(canvas, true);
    }
    return true;
}

bool SimDialogView::UpdateCompactPhonebook(LotSession& session, const AppInput& input) {
    const auto& dialog = session.Dialogs.front();
    if (_DesktopType != 10 || _Btns.size() != 4 || _PhoneWait.lock() != dialog.ChoiceCallerState.lock())
        return true;
    const int count = int(dialog.Choices.size());
    const int delta = int(bool(input.Down & BTN_DOWN)) - int(bool(input.Down & BTN_UP));
    if (count && delta) {
        _PhoneSelected = StepPhonebookContact(_PhoneSelected, count, delta);
        _PhoneFirst = std::clamp(_PhoneFirst, std::max(0, _PhoneSelected - CompactContacts + 1), _PhoneSelected);
    }
    int hit = -1;
    for (int i = 0; i < int(_Btns.size()); ++i) {
        const auto& button = _Btns[size_t(i)];
        // The contact can become selected between press and release.
        // Calling still requires a valid selection when the action completes.
        if ((i < 2 || !button.Disabled) && button.R.Contains(input.TouchX, input.TouchY)) hit = i;
    }
    if (input.PointerCancelled) _DesktopPressed = -1;
    if (input.TouchDown) {
        _DesktopPressed = hit;
        for (const auto& row : _DesktopChoiceRects)
            if (row.first < dialog.Choices.size() && row.second.Contains(input.TouchX, input.TouchY))
                _PhoneSelected = int(row.first);
    }
    int action = -1;
    if (input.TouchUp) {
        if (hit >= 0 && hit == _DesktopPressed) action = hit;
        _DesktopPressed = -1;
    }
    if (input.TextCancel || (input.Down & BTN_B)) action = 1;
    else if (action < 0) {
        if (input.TextAccept || (input.Down & BTN_A)) action = 0;
        else if ((input.Down & BTN_LEFT) && !_Btns[2].Disabled) action = 2;
        else if ((input.Down & BTN_RIGHT) && !_Btns[3].Disabled) action = 3;
    }
    if (action >= 2) {
        _PhoneFirst = std::clamp(_PhoneFirst + (action == 2 ? -CompactContacts : CompactContacts),
            0, std::max(0, count - CompactContacts));
        _PhoneSelected = _PhoneFirst;
        FrontSound("ui_click");
    } else if (action == 1 || (action == 0 && dialog.ChoicesReady && _PhoneSelected >= 0 && _PhoneSelected < count)) {
        const auto text = action == 0 ? std::to_string(dialog.Choices[size_t(_PhoneSelected)].Value) : "-1";
        const auto countBefore = session.Dialogs.size();
        session.RespondDialog(action == 0 ? 1 : 0, text);
        if (session.Dialogs.size() != countBefore) {
            FrontSound("ui_click");
            _DesktopType = 0;
            _PhoneWait.reset();
            _PhonePortraitGUID = 0;
            _PhonePortrait = {};
            _Btns.clear();
            _DesktopChoiceRects.clear();
        }
    }
    return true;
}

static Canvas CompactPetBody(FSO::SimAntics::VMAvatar& pet, const std::string& coat) {
    using namespace FSO::Vitaboy;
    if (!pet.Avatar || !pet.Avatar->BaseSkeleton) return {};
    const std::string hands[6]{};
    Outfit outfit;
    outfit.Read(coat, hands);
    SimAvatar preview(pet.Avatar->BaseSkeleton);
    preview.Appearance = pet.Avatar->Appearance.Value();
    preview.Head = pet.Avatar->Head.Value();
    const auto head = preview.Bindings.size();
    preview.Body = &outfit;
    if (preview.Bindings.size() == head) return {};

    constexpr int extent = 128;
    Canvas image(extent, extent);
    image.Clear(0);
    std::vector<float> z(size_t(extent) * extent, 1.0f);
    WorldCamera camera;
    camera.Zoom = FSO::Vitaboy::WorldZoom::Near;
    camera.PreciseZoom = 1.1f;
    camera.ViewDimensions = {extent, extent};
    camera.CenterTile = {10.5f, 10.5f};
    camera.PixelOffset = {0.f, 18.f};
    Framebuffer color(extent, extent, reinterpret_cast<uint8_t*>(image.Px.data()));
    ZBuffer depth(extent, extent, z.data());
    const auto result = DrawAvatar(color, depth, camera, preview, {10.5f, 10.5f, 0.f}, 2.35619449f);
    return result.Pixels > 0 ? std::move(image) : Canvas{};
}

bool SimDialogView::DrawPetChoice(LotSession& session, Canvas& canvas, Canvas& bottom) {
    const bool compact = &canvas != &bottom;
    _DesktopWidth = compact ? 0 : canvas.Width;
    const auto& dialog = session.Dialogs.front();
    if (!session.PetChoiceCurrent(dialog)) return false;
    const auto avatarID = dialog.AvatarID;
    auto pet = dynamic_cast<FSO::SimAntics::VMAvatar*>(session.VM()->GetObjectById(avatarID));
    if (_DesktopType != 9 || _PetAvatar != avatarID || _PetWait.lock() != dialog.ChoiceCallerState.lock()) {
        _DesktopType = 9;
        _PetAvatar = avatarID;
        _PetWait = dialog.ChoiceCallerState;
        const auto coatIndex = FSO::SimAntics::Engine::Utils::VMTS1Outfits::GetSuitIndex(pet, 0);
        _PetIndex = coatIndex >= 0 && size_t(coatIndex) < dialog.Choices.size() ? coatIndex : 0;
        _PetRendered = -1;
        _DesktopPressed = -1;
        _Btns.clear();
        _Btns.resize(4);
    }
    if (_PetRendered != _PetIndex) {
        _PetRendered = _PetIndex;
        _PetPreview = Canvas();
        if (pet && !dialog.Choices.empty()) {
            try {
#ifndef __3DS__
                if (!compact) _PetPreview = OriginalPCUI::Get().PetBody(pet, dialog.Choices[_PetIndex].Label);
                else
#endif
                    _PetPreview = CompactPetBody(*pet, dialog.Choices[_PetIndex].Label);
            } catch (const std::exception& error) {
                printf("Pet preview: %s\n", error.what());
            }
        }
    }

    auto& strings = FrontStrings::Get();
    if (compact) {
        const Rect imagePanel((canvas.Width - 152) / 2, (canvas.Height - 164) / 2, 152, 164);
        canvas.FillRoundRect(imagePanel, 8, RGBA(8, 14, 78));
        if (_PetPreview.Width)
            canvas.Blit(_PetPreview.Px.data(), _PetPreview.Width, _PetPreview.Height,
                imagePanel.X + 12, imagePanel.Y + 18, true);
        const Rect panel(12, 44, bottom.Width - 24, 146);
        bottom.FillRoundRect(panel, 9, RGBA(8, 14, 78));
        bottom.StrokeRoundRect(panel.X, panel.Y, panel.W, panel.H, 9, RGBA(137, 151, 212));
        TextCenteredUTF8(bottom, FontId::Bold, Rect(panel.X, panel.Y + 9, panel.W, 20),
            FitUTF8(FontId::Bold, strings.GetUTF8(221, 4, "Please Select Your Pet"), panel.W - 12), theme::TextBright);
        const auto count = dialog.Choices.size();
        const auto position = count ? std::to_string(_PetIndex + 1) + " / " + std::to_string(count) : "";
        DrawTextCentered(bottom, FontId::Bold, Rect(panel.X, panel.Y + 55, panel.W, 20), position, theme::TextBright);
        _Btns[0].R = Rect(panel.X + 30, panel.Bottom() - 39, 96, 29);
        _Btns[1].R = Rect(panel.Right() - 126, panel.Bottom() - 39, 96, 29);
        _Btns[2].R = Rect(panel.X + 18, panel.Y + 44, 40, 32);
        _Btns[3].R = Rect(panel.Right() - 58, panel.Y + 44, 40, 32);
        _Btns[0].Label = strings.GetUTF8(152, 0, "OK");
        _Btns[1].Label = strings.GetUTF8(152, 1, "Cancel");
        _Btns[2].Label = "<";
        _Btns[3].Label = ">";
        _Btns[0].Disabled = !_PetPreview.Width;
        _Btns[1].Disabled = false;
        _Btns[2].Disabled = _Btns[3].Disabled = count < 2;
        for (int i = 0; i < int(_Btns.size()); ++i) {
            _Btns[size_t(i)].Selected = _DesktopPressed == i;
            _Btns[size_t(i)].Draw(bottom, true);
        }
        return true;
    }
#ifndef __3DS__
    auto& art = FrontArt::Get();
    art.Load(ResGraphics::Get());
    // The commercial arrow strips and WinBtn establish the unscaled size
    // of this centered panel, independently of the desktop resolution.
    const Rect panel((canvas.Width - 304) / 2, (canvas.Height - 304) / 2, 304, 304);
    NineSlice(canvas, art.OriginalDialogTiles, panel, 12);
    auto frame = original::Raster(canvas);
    odh_host::TextOverlayStyle title;
    title.x = panel.X + 8;
    title.y = panel.Y + 10;
    title.width = panel.W - 16;
    title.height = 38;
    title.font_size_px = 21;
    title.centered = true;
    title.background = {0,0,0,0};
    title.foreground = {255,255,255,255};
    odh_host::draw_text_overlay(frame, original::LegacyToUTF8(strings.Get(221, 4, "Please Select Your Pet")),
                                original::TextLanguage(), title);
    original::Copy(frame, canvas);
    if (_PetPreview.Width) {
        canvas.Blit(_PetPreview.Px.data(), _PetPreview.Width, _PetPreview.Height,
                    panel.X + (panel.W - _PetPreview.Width) / 2, panel.Y + 163 - _PetPreview.Height / 2);
    }
    _Btns[0].R = Rect(panel.X + 33, panel.Y + 263, 100, 33);
    _Btns[1].R = Rect(panel.X + 168, panel.Y + 263, 100, 33);
    _Btns[0].Label = strings.Get(152, 0, "OK");
    _Btns[1].Label = strings.Get(152, 1, "Cancel");
    _Btns[0].Disabled = !_PetPreview.Width;
    for (int i = 0; i < 2; ++i) {
        _Btns[i].Selected = (_DesktopPressed == i);
        _Btns[i].Draw(canvas);
    }
    _Btns[2].R = Rect(panel.X + 10, panel.Y + 123, 18, 34);
    _Btns[3].R = Rect(panel.Right() - 28, panel.Y + 123, 18, 34);
    auto& graphics = UIGraphics::Get();
    graphics.DrawButton(canvas, "Nbhd/DesignCharSkinsLeftBtn.bmp",
                        _DesktopPressed == 2 ? ButtonState::Pressed : ButtonState::Normal, _Btns[2].R);
    graphics.DrawButton(canvas, "Nbhd/DesignCharSkinsRightBtn.bmp",
                        _DesktopPressed == 3 ? ButtonState::Pressed : ButtonState::Normal, _Btns[3].R);
    return true;
#else
    return false;
#endif
}

bool SimDialogView::UpdatePetChoice(LotSession& session, const AppInput& input) {
    const auto& dialog = session.Dialogs.front();
    if (dialog.Block && !dialog.ChoiceSourceResolved) return true;
    if (!session.PetChoiceCurrent(dialog)) {
        session.RespondDialog(0, "-1");
        _PetPreview = Canvas();
        _PetWait.reset();
        _Btns.clear();
        _Codes.clear();
        _DesktopType = 0;
        _DesktopPressed = -1;
        return true;
    }
    if (_DesktopType != 9 || _Btns.size() != 4 || _PetWait.lock() != dialog.ChoiceCallerState.lock())
        return true;
    int hit = -1;
    for (size_t i = 0; i < _Btns.size(); ++i)
        if (_Btns[i].R.Contains(input.TouchX, input.TouchY)) hit = int(i);
    if (input.PointerCancelled) _DesktopPressed = -1;
    if (input.TouchDown) _DesktopPressed = hit;
    int choice = -1;
    if (input.TouchUp) {
        if (hit == _DesktopPressed) choice = hit;
        _DesktopPressed = -1;
    }
    if (input.TextCancel || (input.Down & BTN_B)) choice = 1;
    else if (input.TextAccept || (input.Down & BTN_A)) choice = 0;
    else if (input.Down & BTN_LEFT) choice = 2;
    else if (input.Down & BTN_RIGHT) choice = 3;
    if (choice < 0) return true;

    const auto count = int(dialog.Choices.size());
    if (choice >= 2) {
        if (count) {
            _PetIndex = (_PetIndex + count + (choice == 2 ? -1 : 1)) % count;
            FrontSound("ui_click");
        }
        return true;
    }
    if (choice == 0 && (!count || !_PetPreview.Width || _PetRendered != _PetIndex)) return true;
    FrontSound("ui_click");
    session.RespondDialog(choice == 0 ? 1 : 0,
        choice == 0 ? std::to_string(dialog.Choices[size_t(_PetIndex)].Value) : "-1");
    _PetPreview = Canvas();
    _PetWait.reset();
    _Btns.clear();
    _Codes.clear();
    _DesktopPressed = -1;
    _DesktopType = 0;
    _DesktopMessageIdentity.clear();
    return true;
}

namespace {
const Canvas* NamedDialogImage(std::string_view descriptor, uint32_t& objectGuid) {
    const auto space = descriptor.find(' ');
    if (space == std::string_view::npos) return nullptr;
    std::string command(descriptor.substr(0, space));
    std::transform(command.begin(), command.end(), command.begin(),
        [](unsigned char c) { return char(std::tolower(c)); });
    const auto value = descriptor.substr(space+1);
    int32_t id;
    const auto parsed = std::from_chars(value.data(), value.data()+value.size(), id);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data()+value.size()) return nullptr;
    auto& graphics = UIGraphics::Get();
    if (command == "guid") {
        objectGuid=static_cast<uint32_t>(id);
        return nullptr;
    }
    if (id < 0) return nullptr;
    if (command == "job") return graphics.CareerPopupIcon(static_cast<unsigned>(id));
    if (command == "gz" || command == "gzi") {
        const auto path = ResGraphics::Get().PathFor(id, original::TextLanguage());
        const auto* strip = path.empty() ? nullptr : graphics.Image(path);
        if (!strip || command == "gzi") return strip;
        if (strip->Width < 4 || strip->Width % 4 != 0) return nullptr;
        const int width = strip->Width/4;
        return graphics.Scaled(path, Rect(0,0,width,strip->Height), width,strip->Height);
    }
    return nullptr;
}
// Limit allocation before decoding an indexed/RLE bitmap for a 56-pixel
// picture well. A short compressed file can declare a much larger canvas.
bool DecodeCompactPopupBitmap(const std::vector<uint8_t>& bytes, Canvas& image) {
    if (bytes.size() < 26 || bytes[0] != 'B' || bytes[1] != 'M') return false;
    const auto word = [&](size_t offset) {
        return uint32_t(bytes[offset]) | (uint32_t(bytes[offset + 1]) << 8);
    };
    const auto dword = [&](size_t offset) { return word(offset) | (word(offset + 2) << 16); };
    const auto dib = dword(14);
    if (dib != 12 && dib < 40) return false;
    const uint32_t width = dib == 12 ? word(18) : dword(18);
    const uint32_t rawHeight = dib == 12 ? word(20) : dword(22);
    const uint32_t height = rawHeight & 0x80000000u ? 0u - rawHeight : rawHeight;
    if (!width || !height || width > 1024 || height > 1024) return false;
    return DecodeImage(bytes, image, true);
}

Canvas CompactDefinitionPortrait(uint32_t guid, bool relationship) {
    using namespace FSO::Files::Formats::IFF::Chunks;
    const auto* content = FSO::Content::Content::Get();
    auto* definition = content && content->WorldObjects && guid ? content->WorldObjects->Get(guid, true) : nullptr;
    if (!definition || !definition->Resource || !definition->OBJ || definition->OBJ->ObjectType != OBJDType::Person)
        return {};
    auto& resource = *definition->Resource;
    const int frames = relationship ? 5 : 3;
    if (const auto* bmp = resource.Get<BMP>(relationship ? 2003 : 2002)) {
        Canvas strip;
        if (DecodeCompactPopupBitmap(bmp->GetData(), strip) && strip.Width >= frames && strip.Width % frames == 0) {
            Canvas portrait;
            const int width = strip.Width / frames;
            Crop(strip, portrait, relationship ? width * 2 : 0, 0, width, strip.Height);
            return portrait;
        }
    }
    if (relationship) return {};
    if (auto* strings = resource.Get<STR>(definition->OBJ->BodyStringID)) {
        auto portrait = cas::CASSimPreview::SavedHUDPortrait(*strings);
        if (portrait.Width) return portrait;
    }
    Canvas thumbnail;
    if (const auto* bmp = resource.Get<BMP>(2004))
        if (!DecodeCompactPopupBitmap(bmp->GetData(), thumbnail)) return {};
    return thumbnail;
}

}

const Canvas* SimDialogView::SelectPopupArt(LotSession& session, LotScreen& lot, const PendingDialog& dialog,
                                           bool desktop, bool refresh, bool& face) {
    face = false;
    if (dialog.IconMode == 3) {
        if (dialog.TutorialWelcomeLogo) {
            const auto language = original::TextLanguage();
            if (refresh || language != _TutorialLogoLanguage) {
                _TutorialLogo = {};
                _TutorialLogoLanguage = language;
                ResGraphics::Get().LoadTutorialLogo(language, _TutorialLogo);
            }
            if (_TutorialLogo.Width) return &_TutorialLogo;
        }
        if (_IndexedBytes != dialog.IndexedIconBMP) {
            _IndexedBytes = dialog.IndexedIconBMP;
            _IndexedIcon = {};
            if (!_IndexedBytes.empty()) {
                if (desktop) DecodeImage(_IndexedBytes, _IndexedIcon, true);
                else if (!DecodeCompactPopupBitmap(_IndexedBytes, _IndexedIcon)) _IndexedIcon = {};
            }
        }
        return _IndexedIcon.Width && _IndexedIcon.Height ? &_IndexedIcon : nullptr;
    }

    uint32_t objectGuid = 0;
    switch (dialog.IconMode) {
    case 0: {
        auto* entity = dialog.IconID && session.VM() ? session.VM()->GetObjectById(dialog.IconID) : nullptr;
        if (auto* avatar = dynamic_cast<FSO::SimAntics::VMAvatar*>(entity)) {
            face = true;
            return lot.FaceFor(avatar, 0);
        }
        if (entity && !entity->Dead && entity->Object && entity->Object->OBJ)
            objectGuid = (entity->MasterDefinition ? entity->MasterDefinition : entity->Object->OBJ)->GUID;
        break;
    }
    case 2:
        if (!dialog.IconNeighborGUID) return nullptr;
        face = true;
#ifndef __3DS__
        if (desktop) {
            auto* content = FSO::Content::Content::Get();
            return content && content->WorldObjects
                ? OriginalPCUI::Get().DefinitionFace(content->WorldObjects->Get(dialog.IconNeighborGUID, true))
                : nullptr;
        }
#endif
        if (_NeighborPopupGUID != dialog.IconNeighborGUID) {
            _NeighborPopupGUID = dialog.IconNeighborGUID;
            _NeighborPopupIcon = CompactDefinitionPortrait(_NeighborPopupGUID, false);
        }
        return _NeighborPopupIcon.Width ? &_NeighborPopupIcon : nullptr;
    case 4:
        if (dialog.IconDescriptor == "rel") {
            if (refresh) {
#ifndef __3DS__
                if (desktop) _RelationshipIcon = original::DesktopTutorialRelationshipPortrait(session);
                else
#endif
                    _RelationshipIcon = CompactDefinitionPortrait(session.TutorialRelationshipSubject(), true);
            }
            return _RelationshipIcon.Width ? &_RelationshipIcon : nullptr;
        }
        if (const auto* named = NamedDialogImage(dialog.IconDescriptor, objectGuid)) return named;
        break;
    default:
        return nullptr;
    }
    if (!objectGuid) return nullptr;
    if (_DialogObjectPictureGUID != objectGuid) {
        _DialogObjectPictureGUID = objectGuid;
        _DialogObjectPicture = original::BuildDialogObjectPicture(objectGuid, desktop);
    }
    return _DialogObjectPicture.Width ? &_DialogObjectPicture : lot.IconForGUID(objectGuid);
}


bool SimDialogView::DrawDesktop(LotSession& s,LotScreen& lot,Canvas& canvas) {
    const auto& dialog=s.Dialogs.front();
    const auto& title=dialog.Title;const auto& message=dialog.Message;
    const bool foldableLesson = dialog.Type==4 && dialog.Tutorial && !dialog.Block;
    _DesktopTutorialToggle = Rect();
    _DesktopTutorialCard = Rect();
    const auto identity=std::to_string(dialog.Type)+":"+std::to_string(dialog.Block)+":"+std::to_string(dialog.CallerID)+":"+std::to_string(dialog.IconMode)+":"+std::to_string(dialog.IconID)+":"+std::to_string(dialog.IconNeighborGUID)+":"+dialog.IconDescriptor+":"+std::to_string(dialog.TextUTF8)+":"+title+"\n"+message;
    const bool newDialog = identity != _DesktopMessageIdentity;
    if (newDialog) {
        _DesktopFirstLine=0;_DesktopInput.clear();_DesktopPressed=-1;_DesktopMessageIdentity=identity;
        _ConsoleTextDismissed = false;
        _DesktopHelpOpen=false;_DesktopHelpButton=Canvas();_DesktopTutorialTogglePressed=false;
        if (dialog.Type == 4) {
            _DesktopHelpOpen = dialog.Block || dialog.Tutorial;
            if (auto vm = s.VM()) LoadHelpButton(vm->GetObjectById(dialog.CallerID),
                foldableLesson ? 300 : 500, _DesktopHelpButton);
            // Missing/stale icon resources must never make a message inaccessible.
            if (!_DesktopHelpButton.Width) _DesktopHelpOpen=true;
        }
    }
    if (foldableLesson && !_DesktopHelpOpen) {
        _DesktopWidth=canvas.Width;_DesktopType=4;
        _Btns.clear();_Codes.clear();
        const int width=_DesktopHelpButton.Width ? _DesktopHelpButton.Width : 40;
        const int height=_DesktopHelpButton.Height ? _DesktopHelpButton.Height : 40;
        _DesktopTutorialToggle=Rect(canvas.Width-width-1,1,width,height);
        if (_DesktopHelpButton.Width)
            canvas.Blit(_DesktopHelpButton.Px.data(),width,height,_DesktopTutorialToggle.X,_DesktopTutorialToggle.Y,true);
        else {
            TextButton help;help.R=_DesktopTutorialToggle;help.Label="?";help.Draw(canvas);
        }
        return false;
    }
    if (dialog.Type == 4 && !_DesktopHelpOpen && _DesktopHelpButton.Width) {
        _DesktopWidth=canvas.Width;_DesktopType=4;
        _Btns.resize(1);_Codes.clear();
        _Btns[0].R=Rect(canvas.Width-_DesktopHelpButton.Width,0,_DesktopHelpButton.Width,_DesktopHelpButton.Height);
        canvas.Blit(_DesktopHelpButton.Px.data(),_DesktopHelpButton.Width,_DesktopHelpButton.Height,_Btns[0].R.X,0,true);
        return false; // Visible help notification, not an open modal.
    }
    Canvas portrait;
    bool face = false;
    const Canvas* illustration = SelectPopupArt(s, lot, dialog, true, newDialog, face);
    if (face && illustration && illustration->Width && illustration->Height) {
        if (const auto* halo = UIGraphics::Get().Image("cpanel/SimStub.bmp")) {
            portrait = *halo;
            const Rect frame(portrait.Width / 2 - 22, portrait.Height / 2 - 22, 45, 45);
            UIGraphics::Get().DrawButton(portrait, "cpanel/People/PeopleTemplate.bmp", ButtonState::Normal, frame);
            constexpr float extent = 41.f;
            const float scale = std::min({1.f, extent / illustration->Width, extent / illustration->Height});
            const int width = std::max(1, int(illustration->Width * scale));
            const int height = std::max(1, int(illustration->Height * scale));
            portrait.BlitScaled(illustration->Px.data(), illustration->Width, illustration->Height,
                                Rect(frame.X + (45 - width) / 2, frame.Y + (45 - height) / 2, width, height), true);
            illustration = &portrait;
        }
    }
#ifndef __3DS__
    _DesktopWidth=canvas.Width;
    odh::DialogState state;
    std::vector<std::string> labels;std::vector<int> codes;
    auto& strings=FrontStrings::Get();
    const auto text = [&](const std::string& bytes) { return original::DialogStringUTF8(bytes, dialog.TextUTF8); };
    if (!foldableLesson)
        for(const auto& button:original::DialogButtonLabels(dialog.Type,text(dialog.Yes),text(dialog.No),text(dialog.Cancel),original::LegacyToUTF8(strings.Get(152,0,"OK")),original::LegacyToUTF8(strings.Get(152,2,"Yes")),original::LegacyToUTF8(strings.Get(152,3,"No")),original::LegacyToUTF8(strings.Get(152,1,"Cancel")))){labels.push_back(button.Label);codes.push_back(button.Code);}
    _DesktopType=dialog.Type==10?10:dialog.Type==4?4:dialog.Type==3?3:dialog.Type==2?2:dialog.Type==1?1:0;
    state.instruction.operands[5]=_DesktopType;
    state.prompt.title=text(dialog.Title);state.prompt.message=text(dialog.Message);
    if(!labels.empty())state.prompt.yes=labels[0];
    if(labels.size()>1)state.prompt.no=labels[1];
    if(labels.size()>2)state.prompt.cancel=labels[2];
    if(_DesktopType==10){
        // The phone book replaces the operand's incidental message with the
        // original contact selector. Contacts are prepared by current NBRS.
        codes={1,0};
        state.prompt.title = original::LegacyToUTF8(InterfaceText("Call Neighbour", "Chamar Vizinho"));
        state.prompt.message.clear();
        state.prompt.yes = original::LegacyToUTF8(InterfaceText("Call", "Ligar"));
        state.prompt.cancel = original::LegacyToUTF8(strings.Get(152, 1,
            InterfaceText("Cancel", "Cancelar").c_str()));
        for(const auto& choice:dialog.Choices)state.prompt.choices.push_back({choice.Label,choice.Value});
        illustration=nullptr; // No selected contact means no implicit identity/portrait.
        auto selected=std::find_if(dialog.Choices.begin(),dialog.Choices.end(),[&](const auto& choice){return std::to_string(choice.Value)==_DesktopInput;});
        if(selected!=dialog.Choices.end()&&selected->Portrait.Width)illustration=&selected->Portrait;
    }
    state.input=_DesktopInput;
    auto appearance=original::DialogAppearance();
    appearance.tutorial_card=dialog.Tutorial&&_DesktopType==4;
    appearance.response_pointer=lot.DesktopPointerPosition(true);
    if(_DesktopPressed>=0)appearance.pressed_response=std::size_t(_DesktopPressed);
    appearance.center_title=true;appearance.phonebook_cancel_button=_DesktopType==10;appearance.tutorial_corner=_DesktopType==4;
    appearance.tutorial_hint=foldableLesson;
    appearance.portable_scroll_hint=lot.PortableControls;
    if(foldableLesson&&lot.Desktop&&canvas.Height>=240)
        appearance.body_text=original::TutorialBodyTextBackend(state.prompt.message,original::TextLanguage());
    auto image=illustration?original::Bitmap(*illustration):odh::BitmapImage{};
    if(illustration) {
        appearance.illustration=&image;
        if(lot.Desktop&&canvas.Height>=240&&_DesktopType<=2) {
            appearance.picture_popup=true;
            appearance.body_text=original::TutorialBodyTextBackend(state.prompt.message,original::TextLanguage());
            appearance.title_text=original::PictureDialogTitleTextBackend(state.prompt.title,original::TextLanguage());
        }
    }
    const auto layout=odh_host::vm_message_dialog_layout(canvas.Width,canvas.Height,state,original::TextLanguage(),appearance);
    if(!layout)return false;
    auto page=original::PaintDialog(canvas,state,original::TextLanguage(),_DesktopFirstLine,appearance,*layout);
    _DesktopMaxFirstLine=int(page.max_first_line);_DesktopFirstLine=int(page.first_line);
    if (_DesktopMaxFirstLine > 0 && _DesktopType != 10)
        _ReadingArea = {layout->x + 12, layout->y + 26, std::max(0, layout->width - 24),
                        std::max(0, layout->height - 78)};
    if (foldableLesson) {
        _DesktopTutorialCard=Rect(layout->x,layout->y,layout->width,layout->height);
        _DesktopTutorialToggle=Rect(canvas.Width-18,6,12,11);
        const auto pointer=lot.DesktopPointerPosition(true);
        const bool hover=pointer&&_DesktopTutorialToggle.Contains((*pointer)[0],(*pointer)[1]);
        const auto state=static_cast<ButtonState>(odh_host::original_button_frame(
            true,false,hover,_DesktopTutorialTogglePressed));
        if (!UIGraphics::Get().DrawButton(canvas,"Shared/Sys/MinimizeBox.bmp",state,_DesktopTutorialToggle)) {
            TextButton fold;fold.R=_DesktopTutorialToggle;fold.Label="-";fold.Draw(canvas);
        }
    }
    // Derive the input rectangles through the same original hit function used
    // by painting. Engine response codes remain attached to the existing ticket.
    _DesktopChoiceRects.clear();
    if (_DesktopType == 10) {
        for (size_t i = 0; i < state.prompt.choices.size(); ++i)
            if (const auto r = odh_host::vm_dialog_choice_rect(*layout, state, i))
                _DesktopChoiceRects.push_back({i, Rect(r->x, r->y, r->width, r->height)});
        if (_DesktopChoiceRects.size() < state.prompt.choices.size() && !_DesktopChoiceRects.empty()) {
            const auto& first = _DesktopChoiceRects.front().second;
            // Keep the same gesture bounds on a partially filled last page.
            _ReadingArea = {first.X, first.Y, first.W, std::max(first.H, layout->ok_y - first.Y)};
        }
    }
    const auto count=layout->response_count;
    _Btns.resize(count);_Codes.resize(count);
    for(size_t i=0;i<count;++i){
        const auto r=odh_host::vm_dialog_button_rect(*layout,_DesktopType,i);
        _Btns[i].R=Rect(r.x,r.y,r.width,r.height);_Codes[i]=codes[i];
    }
    return true;
#else
    return false;
#endif
}

bool SimDialogView::Draw(LotSession& s, LotScreen& lot, Canvas& top, Canvas& bottom) {
    _ReadingArea = {};
    const auto dialogId = s.FrontDialogPresentationId();
    _UsePagedText = !lot.Desktop;
#if defined(__SWITCH__) || defined(__vita__)
    _UsePagedText = true;
#endif
    if (_PagedInput.IsOpen() && !s.Dialogs.empty() && _PagedInputOwner == dialogId) {
        _PagedInput.Draw(bottom, lot.Desktop);
        _ReadingArea = _PagedInput.ReadingArea();
        return true;
    }
    if (_CompactClothesOpen && (s.Dialogs.empty() || s.Dialogs.front().Type != 6)) {
        ResetClothes();
        _Btns.clear();
    }
    const bool desktop = &top == &bottom;
    const Rect footer(4, bottom.Height - LotScreen::CompactTutorialFooterHeight,
                      LotScreen::GadgetRect.W - 8, LotScreen::CompactTutorialFooterHeight - 3);
    _CompactHelpRect = {};
    _CompactPrevious = _CompactNext = _CompactLessonToggle = {};
    const auto drawControl = [](Canvas& c, const Rect& rect, const char* label) {
        TextButton button;
        button.R = rect;
        button.Label = label;
        button.Draw(c);
    };
    const auto* helpTarget = (desktop || !lot.Pie.IsOpen) && s.Dialogs.empty() && s.VM()
        ? s.VM()->TS1TutorialHelpTarget() : nullptr;
    if (helpTarget != _SituationHelpTarget) {
        _SituationHelpTarget = helpTarget;
        _SituationHelpPressed = false;
        _SituationHelpButton = Canvas();
        // The registered controller supplies its button from BMP300 (DVD 0x4ffde2).
        LoadHelpButton(helpTarget, 300, _SituationHelpButton);
    }
    _SituationHelpRect = Rect();
    if (s.Dialogs.empty()) {
        _CompactDialogId = 0;
        if (!_IndexedBytes.empty()) std::vector<uint8_t>{}.swap(_IndexedBytes);
        _IndexedIcon = {};
        _NeighborPopupGUID = _DialogObjectPictureGUID = 0;
        _NeighborPopupIcon = {};
        _DialogObjectPicture = {};
        _RelationshipIcon = {};
        if (!helpTarget) return false;
        const auto& icon = _SituationHelpButton;
        const int width = icon.Width ? icon.Width : 40;
        const int height = icon.Height ? icon.Height : 40;
        _SituationHelpRect = desktop ? Rect(top.Width - width, 0, width, height) : footer;
        if (icon.Width) {
            if (desktop) top.Blit(icon.Px.data(), width, height, _SituationHelpRect.X, 0, true);
            else {
                const auto box = _SituationHelpRect;
                const float scale = std::min(float(box.W) / width, float(box.H) / height);
                const int w = std::max(1, int(width * scale)), h = std::max(1, int(height * scale));
                bottom.BlitScaled(icon.Px.data(), width, height,
                    Rect(box.X + (box.W - w) / 2, box.Y + (box.H - h) / 2, w, h), true);
            }
        } else {
            drawControl(bottom, _SituationHelpRect, "?");
        }
        return false;
    }
    if (IsLotSelection(s.Dialogs.front().Type)) { _CompactDialogId = 0; return false; }
    if (s.Dialogs.front().Type == 9) {
        return DrawPetChoice(s, top, bottom);
    }
    if(&top==&bottom && s.Dialogs.front().Type!=6 && s.Dialogs.front().Type!=12) {
        return DrawDesktop(s,lot,top);
    }
    _DesktopWidth=0;
    if (s.Dialogs.front().Type == 10) return DrawCompactPhonebook(s, bottom);
    if (s.Dialogs.front().Type == 6) { DrawClothes(s, top, bottom); return true; } // TS1(sims)
    if (s.Dialogs.front().Type == 12) { DrawSpellbook(s, top, bottom); return true; } // FIX(sims)
    if (!_TileLoaded) { ResGraphics::Get().Load("Shared/Dlg/Gendlg.bmp", _Tile, false); _TileLoaded = true; }
    auto& d = s.Dialogs.front();
    const bool compactLesson = &top != &bottom && d.Type == 4 && d.Tutorial && !d.Block;
    if (compactLesson) {
        _Btns.clear();
        _Codes.clear();
    } else Layout(s);
    auto& art = FrontArt::Get();
    auto panel = [&](Canvas& c, const Rect& r) {
        // the neighbourhood dialogs' blue tiler, framed with the system dialog tile's bevel (Shared/Dlg/Gendlg.bmp)
        if (art.DialogTiler.Width > 0) { NineSlice(c, art.DialogTiler, r, 14); NineSlice(c, art.DialogTiler, Rect(r.X + 3, r.Y + 3, r.W - 6, r.H - 6), 14); }
        else if (_Tile.Width > 0) NineSlice(c, _Tile, r, 10);
        else c.FillRoundRect(r, 10, RGBA(14, 22, 96, 245));
    };
    // ---- top: the whole dialog, large

    const auto title = original::DialogStringUTF8(d.Title, d.TextUTF8);
    const auto msg = original::DialogStringUTF8(d.Message, d.TextUTF8);
    const bool newDialog = _CompactDialogId != dialogId || _CompactMessage != msg ||
        _CompactType != d.Type || _CompactCaller != d.CallerID ||
        _CompactBlocking != d.Block || _CompactTutorial != d.Tutorial;
    if (newDialog) {
        for (auto& button : _Btns) button.Update(AppInput{});
        _CompactHelpButton = {};
        _CompactHelpPressed = false;
        if (d.Type == 4 && !d.Block && !d.Tutorial && s.VM())
            LoadHelpButton(s.VM()->GetObjectById(d.CallerID),500,_CompactHelpButton);
        _CompactHelpOpen = !_CompactHelpButton.Width;
        _CompactHelpArtPending = !_CompactHelpOpen;
        _CompactType = d.Type;
        _CompactCaller = d.CallerID;
        _CompactBlocking = d.Block;
        _CompactTutorial = d.Tutorial;
        _CompactDialogId = dialogId;
        _CompactMessage = msg;
        _CompactFirstLine = 0;
        _CompactLessonOpen = true;
        _CompactPagePressed = -1;
    }
    if (!_CompactHelpOpen && _CompactHelpButton.Width) {
        if (lot.Pie.IsOpen) return false;
        const auto& icon = _CompactHelpButton;
        const float scale = std::min(float(footer.W)/icon.Width,float(footer.H)/icon.Height);
        const int w = std::max(1,int(icon.Width*scale)), h = std::max(1,int(icon.Height*scale));
        _CompactHelpRect = Rect(footer.X+(footer.W-w)/2,footer.Y+(footer.H-h)/2,w,h);
        bottom.BlitScaled(icon.Px.data(),icon.Width,icon.Height,_CompactHelpRect,true);
        return false;
    }
    if (!compactLesson) top.Dim(0, 0, top.Width, top.Height, 150);
    bool face = false;
    const auto* pic = SelectPopupArt(s, lot, d, false, newDialog || _CompactHelpArtPending, face);
    _CompactHelpArtPending = false;
    int dialogWidth = desktop ? 500 : top.Width;
    int textX = 18, textW = dialogWidth - 36;
    if (pic) { textX = 82; textW = dialogWidth - 100; }
    const auto messageSize = compactLesson ? TS1Size::S10 : TS1Size::S12;
    const int rowHeight = compactLesson ? 13 : 16;
    constexpr int bottomTextTop = 54, bottomTextLimit = 150, bottomRowHeight = 13;
    const int maxLines = compactLesson ? std::max(1, (top.Height - 56) / rowHeight)
                                       : (bottomTextLimit - bottomTextTop) / bottomRowHeight;
    const int wrapWidth = (desktop || compactLesson) ? textW : std::min(textW, bottom.Width - 40);
    const auto lines = WrapUTF8(messageSize, msg, wrapWidth);
    _CompactPageLines = maxLines;
    _CompactLastPage = std::max(0, (int(lines.size()) - 1) / maxLines);
    _CompactFirstLine = std::min(_CompactFirstLine, _CompactLastPage * maxLines);
    const int endLine = std::min(int(lines.size()), _CompactFirstLine + maxLines);
    if (compactLesson && !lot.Pie.IsOpen) {
        const int arrowWidth = _CompactLessonOpen && _CompactLastPage ? footer.W / 3 : 0;
        _CompactLessonToggle = Rect(footer.X + arrowWidth, footer.Y, footer.W - 2 * arrowWidth, footer.H);
        drawControl(bottom, _CompactLessonToggle, _CompactLessonOpen ? "-" : "?");
        if (arrowWidth && _CompactFirstLine > 0) {
            _CompactPrevious = Rect(footer.X, footer.Y, arrowWidth, footer.H);
            drawControl(bottom, _CompactPrevious, "<");
        }
        if (arrowWidth && endLine < int(lines.size())) {
            _CompactNext = Rect(footer.Right() - arrowWidth, footer.Y, arrowWidth, footer.H);
            drawControl(bottom, _CompactNext, ">");
        }
    }
    if (compactLesson && !_CompactLessonOpen) return false;
    int h = std::max(pic ? 96 : 60, 38 + (endLine - _CompactFirstLine) * rowHeight + 10);
    if (desktop) h += 50;
    Rect p((top.Width-dialogWidth)/2+8, std::max(4, (top.Height - h) / 2), dialogWidth - 16, h);
    panel(top, p);
    top.StrokeRoundRect(p.X + 1, p.Y + 1, p.W - 2, p.H - 2, 8, RGBA(120, 140, 230, 180));
    if (pic) {
        Rect pr(p.X + 12, p.Y + 30, 56, 56);
        top.FillRoundRect(pr, 4, RGBA(0, 0, 30));
        float sc = std::min(52.0f / pic->Width, 52.0f / pic->Height);
        int w = std::max(1, int(pic->Width * sc)), hh = std::max(1, int(pic->Height * sc));
        top.BlitScaled(pic->Px.data(), pic->Width, pic->Height, Rect(pr.X + (pr.W - w) / 2, pr.Y + (pr.H - hh) / 2, w, hh), true);
        top.StrokeRoundRect(pr.X, pr.Y, pr.W, pr.H, 4, RGBA(140, 160, 230));
    }
    TextCenteredUTF8(top, TS1Size::S14, Rect(p.X, p.Y + 6, p.W, 20), FitUTF8(TS1Size::S14, title, p.W - 20),
                     RGBA(255, 216, 96), RGBA(0, 0, 30, 220));
    int y = p.Y + 32;
    for (int i = _CompactFirstLine; i < endLine; ++i) {
        TextUTF8(top, messageSize, p.X + textX - 8, y, lines[size_t(i)], RGBA(255, 255, 255), RGBA(0, 0, 30, 200));
        y += rowHeight;
    }
    if (compactLesson) return true;
    if (desktop) {
        _DesktopWidth = top.Width; _DesktopButtonY = p.Bottom()-40;
        Layout(s);
        for (auto& b : _Btns) b.Draw(top, true);
        return true;
    }
    _DesktopWidth = 0;
    // ---- bottom: title + the buttons
    bottom.Dim(0, 0, bottom.Width, bottom.Height, 170);
    Rect bp(8, 26, bottom.Width - 16, 186);
    panel(bottom, bp);
    bottom.StrokeRoundRect(bp.X + 1, bp.Y + 1, bp.W - 2, bp.H - 2, 8, RGBA(120, 140, 230, 180));
    TextCenteredUTF8(bottom, TS1Size::S12, Rect(bp.X, bp.Y + 8, bp.W, 18),
                     FitUTF8(TS1Size::S12, title.empty() ? "..." : title, bp.W - 16),
                     RGBA(255, 216, 96), RGBA(0, 0, 30, 220));
    int sy = bottomTextTop;
    for (int i = _CompactFirstLine; i < endLine; ++i) {
        TextUTF8(bottom, TS1Size::S10, bp.X + 12, sy, lines[size_t(i)], RGBA(220, 230, 255), RGBA(0, 0, 30, 180));
        sy += bottomRowHeight;
    }
    if (_CompactFirstLine > 0) {
        _CompactPrevious = Rect(bp.X + 10, 150, 34, 20);
        drawControl(bottom, _CompactPrevious, "<");
    }
    if (endLine < int(lines.size())) {
        _CompactNext = Rect(bp.Right() - 44, 150, 34, 20);
        drawControl(bottom, _CompactNext, ">");
    }
    for (auto& b : _Btns) b.Draw(bottom, true);
    return true;
}

bool SimDialogView::ButtonPos(int index, int& x, int& y) const {
    if (index == 0 && _SituationHelpRect.W) {
        x = _SituationHelpRect.X + _SituationHelpRect.W / 2;
        y = _SituationHelpRect.Y + _SituationHelpRect.H / 2;
        return true;
    }
    if (index < 0 || index >= (int)_Btns.size()) return false;
    x = _Btns[(size_t)index].R.X + _Btns[(size_t)index].R.W / 2;
    y = _Btns[(size_t)index].R.Y + _Btns[(size_t)index].R.H / 2;
    return true;
}

}}
