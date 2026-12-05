/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims front end — see SimDialogView.h
#include "app/front/SimDialogView.h"
#include "app/ui/OriginalDialogButtons.h"
#include "app/front/FrontAudio.h"
#include "app/front/FrontStrings.h"
#include "app/front/ResGraphics.h"
#include "app/front/TS1Font.h"
#include "app/Font.h"
#include "app/Theme.h"
#include "app/cas/CASSimPreview.h"
#include "app/cas/CASTextInput.h"
#include "simantics/engine/VMSuitProvider.h"
#include "app/LotScreen.h"
#include "app/LotSession.h"
#include "simantics/VM.h"
#include "simantics/entities/VMAvatar.h"
#include <algorithm>
#include <chrono>
#include <charconv>
#include <cctype>
#include "content/TS1PersonalText.h"
#include "content/ContentManager.h"
#include "simantics/model/VMPersonDataVariable.h"
#include "files/formats/iff/chunks/CTSS.h"
#include "files/formats/iff/chunks/STR.h"
#ifndef __3DS__
#include "app/ui/OriginalHover.h"
#endif
#include "simantics/engine/VMTS1Outfits.h"
#include "simantics/engine/VMTS1Travel.h"
#include "vitaboy/content/TS1AvatarProvider.h"
#include "vitaboy/AvatarRenderer.h"
#include "vitaboy/Outfit.h"
#include "vitaboy/SimAvatar.h"
#include "vitaboy/Texture.h"
#include "files/formats/iff/chunks/BMP.h"
#include "app/ui/UIGraphics.h"
#ifndef __3DS__
#include "linux_vm_dialog.hpp"
#include "original_button_state.hpp"
#include "phonebook_candidates.hpp"
#include "app/ui/OriginalPresentation.h"
#include "app/ui/OriginalPCUI.h"
#include "app/ui/OriginalDialogArt.h"
#include "app/ui/DesktopLivePanels.h"
#include "app/ui/OriginalTextEncoding.h"
#include "app/ui/OriginalDialogText.h"
#include "app/ui/OriginalTextBackend.h"
#endif

namespace simapp { namespace front {

static void LoadHelpButton(const FSO::SimAntics::VMEntity* caller, uint16_t resourceId, Canvas& icon) {
    if (!caller || !caller->Object || !caller->Object->Resource) return;
    if (auto bmp = caller->Object->Resource->Get<FSO::Files::Formats::IFF::Chunks::BMP>(resourceId))
        UIGraphics::DecodeBMP(bmp->GetData(), icon);
}

std::optional<ConsoleTextField> SimDialogView::ActiveConsoleTextField(const LotSession& s) const {
    if (!_DesktopWidth || _DesktopType != 3 || s.Dialogs.empty()) return {};
    const auto& dialog = s.Dialogs.front();
    if (dialog.Type != uint8_t(FSO::SimAntics::Primitives::VMDialogType::TextEntry)) return {};
    return ConsoleTextField{&dialog, _DesktopInput, FSO::SimAntics::VM::TS1TextInputMaxBytes,
                            false, !_ConsoleTextDismissed};
}

void SimDialogView::Layout(LotSession& s) {
    auto& d = s.Dialogs.front();
    auto& T = FrontStrings::Get();
    std::vector<std::string> labels;std::vector<int> codes;
    for(const auto& button:original::DialogButtonLabels(d.Type,d.Yes,d.No,d.Cancel,T.Get(152,0,"OK"),T.Get(152,2,"Yes"),T.Get(152,3,"No"),T.Get(152,1,"Cancel"))){labels.push_back(ToLatin1(button.Label));codes.push_back(button.Code);}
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
    const auto texture = content ? content->AvatarTextures.Get(OutfitTexture(body)) : nullptr;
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
    const int action = !in.PointerCancelled && in.TouchUp && _OutfitPressed == touch ? touch : -1;
    if (in.TouchUp) _OutfitPressed = -1;

    const bool cancel = (in.Down & BTN_B) || action == OutfitCancel;
    const bool accept = ((in.Down & BTN_A) || action == OutfitOK) &&
                        _OutfitSel >= 0 && _OutfitSel == _OutfitRendered &&
                        (_OutfitPreview.Width || _OutfitThumbs[size_t(_OutfitSel % outfitsPerPage)].Width);
    if (cancel || accept) {
        FrontSound("ui_click");
        s.RespondDialog(cancel ? 0 : 1, cancel ? "-1" : std::to_string(_OutfitSel));
        ResetClothes();
        _Btns.clear();
        return true;
    }
    if (!count) return true;
    int selection = _OutfitSel;
    if (action >= 0 && action < OutfitOK) selection = page * outfitsPerPage + action;
    else if (action == OutfitPrevious) selection -= outfitsPerPage;
    else if (action == OutfitNext) selection += outfitsPerPage;
    else if (in.Down & BTN_LEFT) selection = (_OutfitSel + count - 1) % count;
    else if (in.Down & BTN_RIGHT) selection = (_OutfitSel + 1) % count;
    else if (in.Down & BTN_UP) selection -= outfitColumns;
    else if (in.Down & BTN_DOWN) selection += outfitColumns;
    selection = std::clamp(selection, 0, count - 1);
    if (selection != _OutfitSel) {
        _OutfitSel = selection;
        _OutfitPressed = -1;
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
                if (preview->Valid() && head && dressed) {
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
    const std::string title = ToLatin1(dialog.Title.empty()
        ? strings.Get(220, 4, "Please Select Outfit") : dialog.Title);
    TextCentered(top, TS1Size::S16, Rect(box.X + 8, box.Y + 8, box.W - 16, 22),
                 Fit(TS1Size::S16, title, box.W - 16), RGBA(255, 216, 96));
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
    const auto lines = Wrap(TS1Size::S12, ToLatin1(dialog.Message), textWidth);
    for (size_t i = 0; i < lines.size() && i < 9; ++i)
        Text(top, TS1Size::S12, textX, previewY + int(i) * 17, lines[i], RGBA(255, 255, 255));

    bottom.Dim(0, 0, bottom.Width, bottom.Height, 170);
    const Rect strip(4, 4, bottom.Width - 8, bottom.Height - 8);
    panel(bottom, strip);
    TextCentered(bottom, TS1Size::S12, Rect(strip.X + 8, strip.Y + 6, strip.W - 16, 16),
                 Fit(TS1Size::S12, title, strip.W - 16), RGBA(255, 216, 96));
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
        const auto nameLines = Wrap(TS1Size::S9, name, rect.W - 4);
        for (size_t i = 0; i < nameLines.size() && i < 2; ++i) {
            const Rect label(rect.X + 2, rect.Y + 57 + int(i) * 11, rect.W - 4, 11);
            TextCentered(bottom, TS1Size::S9, label, Fit(TS1Size::S9, nameLines[i], label.W), RGBA(220, 230, 255));
        }
    }
    if (page > 0) bottom.FillTriangle(8, 120, 20, 104, 20, 136, RGBA(150, 200, 255));
    if ((page + 1) * outfitsPerPage < count) bottom.FillTriangle(312, 120, 300, 104, 300, 136, RGBA(150, 200, 255));
    _Btns.resize(2);
    _Btns[0].R = outfitControls[0];
    _Btns[1].R = outfitControls[1];
    _Btns[0].Label = strings.Get(152, 0, "OK");
    _Btns[1].Label = strings.Get(152, 1, "Cancel");
    _Btns[0].Disabled = _OutfitSel < 0 || (!_OutfitPreview.Width && !_OutfitThumbs[size_t(_OutfitSel % outfitsPerPage)].Width);
    _Btns[1].Disabled = false;
    for (size_t i = 0; i < _Btns.size(); ++i) {
        _Btns[i].Selected = _OutfitPressed == OutfitOK + int(i);
        _Btns[i].Draw(bottom);
    }
}

// ---- FIX(sims): the spellbook (dialog type 12)
static const int kSpellRowY = 50, kSpellRowH = 22;

#ifndef __3DS__
namespace {
struct BookIngredient { Canvas icon; std::string name; uint32_t guid=0; };
struct BookRecipe { int recipe=0; std::array<BookIngredient,3> ingredients; std::string title,description,art; };
struct DesktopBook {
    std::string key,caption,back,next,page;
    std::vector<BookRecipe> rows;
    AppInput pointer;
    OriginalHover hover;
};
Rect BookPanel(const Canvas& canvas) { return Rect((canvas.Width-600)/2,std::max(0,(canvas.Height-600)/2+10),600,380); }
int BookNumber(const std::string& value,int base=10) {
    unsigned number=0;const auto parsed=std::from_chars(value.data(),value.data()+value.size(),number,base);
    return parsed.ec==std::errc{}&&parsed.ptr==value.data()+value.size()&&number<=0x7fffffffU?int(number):-1;
}
std::string BookText(FSO::Files::Formats::IFF::Chunks::STR* table,int index) {
    if(!table||index<0)return {};
    size_t language=original::TextLanguage()-1;
    if(language>=table->LanguageSets.size()||table->LanguageSets[language].Strings.empty())language=0;
    if(language>=table->LanguageSets.size()||size_t(index)>=table->LanguageSets[language].Strings.size())return {};
    return original::PersonalToUTF8(table->LanguageSets[language].Strings[size_t(index)].Value,uint8_t(language+1),table->SourceFormat==-1||table->SourceFormat==-4);
}
DesktopBook& BookData(LotSession& session,int avatarID) {
    using namespace FSO::Files::Formats::IFF::Chunks;
    using FSO::SimAntics::Engine::Utils::VMTS1Travel;
    static DesktopBook data;
    auto content=FSO::Content::Content::Get();
    auto vm=session.VM();
    auto avatar=vm?dynamic_cast<FSO::SimAntics::VMAvatar*>(vm->GetObjectById(avatarID)):nullptr;
    const bool child=avatar&&avatar->GetPersonData(FSO::SimAntics::Model::VMPersonDataVariable::PersonsAge)<18;
    FSO::SimAntics::VMEntity* controller=nullptr;
    if(vm)for(auto entity:vm->Entities)if(entity&&!entity->Dead&&entity->Object&&entity->Object->OBJ&&entity->Object->OBJ->GUID==VMTS1Travel::MAGIC_CONTROLLER_GUID){controller=entity;break;}
    std::array<uint16_t,6> bits{};
    if(controller){const auto& attributes=controller->AttributeData();for(size_t i=0;i<bits.size()&&i<attributes.size();++i)bits[i]=uint16_t(attributes[i]);}
    std::string key=(content?content->SimsCompleteDir:"")+":"+std::to_string(original::TextLanguage())+":"+std::to_string(reinterpret_cast<uintptr_t>(content?content->WorldObjects.get():nullptr))+":"+std::to_string(child)+":"+std::to_string(avatarID)+":"+session.FamilyName;
    for(auto value:bits)key+=":"+std::to_string(value);
    if(data.key==key)return data;
    data.key=key;data.rows.clear();data.caption.clear();data.back.clear();data.next.clear();data.page.clear();data.hover.Clear();
    if(!content||!avatar||avatar->IsPet()||!controller)return data;
    try {
        FSO::Files::Formats::IFF::IffFile text(content->SimsCompleteDir+"/GameData/magic.iff");
        auto label=[&](int table,int index){return BookText(text.Get<STR>(uint16_t(table)),index);};
        data.caption=Format(label(1,0),{original::PersonalLabelUTF8(session.FamilyName,session.FamilyNameSourceLanguage,session.FamilyNameUTF8,session.FamilyNameAmbiguous)});
        data.back=label(1,2);data.next=label(1,3);data.page=label(1,4);
        auto definition=content->WorldObjects->Get(VMTS1Travel::MAGIC_CONTROLLER_GUID,true);
        if(!definition||!definition->Resource)return data;
        auto recipes=definition->Resource->Get<STR>(child?4:3);
        auto order=definition->Resource->Get<STR>(child?16:15);
        auto lookup=definition->Resource->Get<STR>(7);
        if(!recipes||!order||!lookup||order->LanguageSets.empty())return data;
        // Original UI order is the canonical numeric set, independent of UI
        // language. Recipe formulas retain the selected resource set, like GSC38.
        for(size_t position=1;position<order->LanguageSets[0].Strings.size()&&position<=128;++position) {
            const int id=BookNumber(order->GetString(int(position),STRLangCode::EnglishUS));
            if(id<1||id>31)continue;
            const auto recipe=recipes->GetString(id);std::array<int,3> ingredients{};size_t start=0;bool valid=true;
            for(int n=0;n<3;++n){const auto end=recipe.find(',',start);const auto piece=recipe.substr(start,end==std::string::npos?std::string::npos:end-start);ingredients[n]=BookNumber(piece);if(ingredients[n]<1||ingredients[n]>31||(n<2&&end==std::string::npos)||(n==2&&end!=std::string::npos)){valid=false;break;}start=end+1;}
            if(!valid)continue; // Explicit TBD50/51 rows are not recipes.
            BookRecipe row;row.recipe=id;
            // MagicMasterSpells Has Made Spell/Recipe4101: adult boundary15,
            // child bank2, one-based flag operands. Never write progress here.
            const bool known=VMTS1Travel::SpellbookRecipeKnown(controller->AttributeData(),child,id);
            const bool spell=!child&&id>=13;
            row.title=label(child?13:12,known?id:(spell?24:0));
            row.description=label(child?9:8,known?id:(spell?24:0));
            row.art=child?"cpanel/Backgrounds/SPELLBOOK_CharmMakerKid.bmp":spell?"cpanel/Backgrounds/SPELLBOOK_WandCharger.bmp":"cpanel/Backgrounds/SPELLBOOK_CharmMakerAdult.bmp";
            for(int n=0;n<3;++n) {
                const auto raw=lookup->GetString(ingredients[n],STRLangCode::EnglishUS);uint32_t guid=0;
                const auto parsed=std::from_chars(raw.data(),raw.data()+raw.size(),guid,16);
                if(parsed.ec!=std::errc{}||parsed.ptr!=raw.data()+raw.size())continue;
                auto object=content->WorldObjects->Get(guid,true);if(!object||!object->OBJ||!object->Resource)continue;
                auto& ingredient=row.ingredients[n];ingredient.guid=guid;
                if(auto strings=object->Resource->Get<CTSS>(object->OBJ->CatalogStringsID)) {
                    const auto personal=FSO::Content::TS1::ResolvePersonalText(strings);
                    if(!personal.Ambiguous&&(personal.SourceLanguage||personal.UTF8))ingredient.name=original::PersonalToUTF8(personal.Value(0),personal.SourceLanguage,personal.UTF8);
                }
                if(auto bitmap=object->Resource->Get<BMP>(object->OBJ->CatalogStringsID)) {
                    Canvas strip;
                    if(UIGraphics::DecodeBMP(bitmap->GetData(),strip)&&strip.Width>=2&&strip.Height>0)Crop(strip,ingredient.icon,0,0,strip.Width/2,strip.Height);
                }
            }
            data.rows.push_back(std::move(row));
        }
    } catch(const std::exception& error) { std::fprintf(stderr,"[ui] original spellbook resources: %s\n",error.what()); }
    return data;
}
}
#endif

bool SimDialogView::UpdateSpellbook(LotSession& s, const AppInput& in) {
#ifndef __3DS__
    if (_DesktopWidth) {
        if (_DesktopType != 12 || _Btns.size() != 3) return true;
        auto& book=BookData(s,s.Dialogs.front().AvatarID);book.pointer=in;
        const int pages=std::max(1,(int(book.rows.size())+3)/4);
        const auto page=[&](int value){value=std::clamp(value,0,pages-1);if(value!=_SpellPage){_SpellPage=value;_SpellSel=0;_DesktopFirstLine=0;book.hover.Clear();}};
        if(in.Down&BTN_LEFT)page(_SpellPage-1);
        if(in.Down&BTN_RIGHT)page(_SpellPage+1);
        if(in.Down&BTN_UP){_SpellSel=std::max(0,_SpellSel-1);_DesktopFirstLine=0;}
        if(in.Down&BTN_DOWN){_SpellSel=std::min(std::max(0,std::min(4,int(book.rows.size())-_SpellPage*4)-1),_SpellSel+1);_DesktopFirstLine=0;}
        _DesktopFirstLine=std::clamp(_DesktopFirstLine-in.WheelY*3,0,_DesktopMaxFirstLine);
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
        else if(choice>=10){_SpellSel=choice-10;_DesktopFirstLine=0;book.hover.Clear();}
        else if(choice==2){
            FrontSound("ui_click");s.RespondDialog(0);_SpellPage=_SpellSel=0;_DesktopFirstLine=_DesktopMaxFirstLine=0;
            _DesktopWidth=0;_DesktopType=0;_DesktopPressed=-1;_DesktopMessageIdentity.clear();_Btns.clear();_DesktopChoiceRects.clear();book.hover.Clear();
        }
        return true;
    }
#endif
    int n = (int)FSO::SimAntics::Engine::Utils::VMTS1Travel::Spellbook(s.VM()).size();
    int pages = std::max(1, (n + 5) / 6);
    auto setPage = [&](int p) { p = std::max(0, std::min(pages - 1, p)); if (p != _SpellPage) { _SpellPage = p; _SpellSel = 0; } };
    if ((in.Down & (BTN_RIGHT | BTN_R)) || (in.TouchDown && Rect(276, 200, 40, 32).Contains(in.TouchX, in.TouchY))) setPage(_SpellPage + 1);
    if ((in.Down & (BTN_LEFT | BTN_L)) || (in.TouchDown && Rect(4, 200, 40, 32).Contains(in.TouchX, in.TouchY))) setPage(_SpellPage - 1);
    int onPage = std::max(1, std::min(6, n - _SpellPage * 6));
    if (in.Down & BTN_DOWN) _SpellSel = std::min(onPage - 1, _SpellSel + 1);
    if (in.Down & BTN_UP) _SpellSel = std::max(0, _SpellSel - 1);
    if (in.TouchDown) for (int k = 0; k < onPage; k++)
        if (Rect(12, kSpellRowY + k * kSpellRowH, 146, kSpellRowH - 2).Contains(in.TouchX, in.TouchY)) _SpellSel = k;
    if ((in.Down & (BTN_A | BTN_B)) || (in.TouchDown && Rect(120, 202, 80, 28).Contains(in.TouchX, in.TouchY))) {
        FrontSound("ui_click");
        _SpellPage = 0; _SpellSel = 0;
        s.RespondDialog(0);
    }
    return true;
}

// FIX(sims) QA2: "Gold Thread, Gold Thread, Llama Spit" -> "Gold Thread x2, Llama Spit" (the top list was cut off)
static std::vector<std::string> GroupIngredients(const std::vector<std::string>& in) {
    std::vector<std::string> names; std::vector<int> counts;
    for (auto& i : in) {
        auto it = std::find(names.begin(), names.end(), i);
        if (it == names.end()) { names.push_back(i); counts.push_back(1); } else counts[(size_t)(it - names.begin())]++;
    }
    for (size_t k = 0; k < names.size(); k++) if (counts[k] > 1) names[k] += " x" + std::to_string(counts[k]);
    return names;
}

void SimDialogView::DrawSpellbook(LotSession& s, Canvas& top, Canvas& bottom) {
#ifndef __3DS__
    if (&top == &bottom) {
        auto& book=BookData(s,s.Dialogs.front().AvatarID);
        const auto identity="book:"+std::to_string(s.Dialogs.front().CallerID)+":"+book.key;
        if(_DesktopMessageIdentity!=identity){_SpellPage=_SpellSel=0;_DesktopFirstLine=0;_DesktopPressed=-1;_DesktopMessageIdentity=identity;book.hover.Clear();}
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
                const int state=row==_SpellSel?2:bounds.Contains(book.pointer.TouchX,book.pointer.TouchY)?1:0;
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
                if(cell.Contains(book.pointer.TouchX,book.pointer.TouchY)){hoverName=source.name;hoverTarget=(uint64_t(recipe.recipe)<<32)|uint64_t(ingredient+1);hoverRect=cell;}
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
        }else _DesktopFirstLine=_DesktopMaxFirstLine=0;
        text(Format(book.page,{std::to_string(_SpellPage+1),std::to_string(pages)}),Rect(panel.X+208,panel.Y+330,114,33),15,true);
        original::Copy(frame,top);
        if(visible)graphics.DrawImage(top,book.rows[size_t(_SpellPage*4+_SpellSel)].art,Rect(panel.X+435,panel.Y+232,130,90));
        _Btns.resize(3);_Codes.clear();
        _Btns[0].Label=book.back;_Btns[1].Label=book.next;_Btns[2].Label=FrontStrings::Get().Get(152,1,"Cancel");
        _Btns[0].R=Rect(panel.X+52,panel.Y+330,100,33);_Btns[1].R=Rect(panel.X+324,panel.Y+330,104,33);_Btns[2].R=Rect(panel.X+470,panel.Y+330,110,33);
        for(int i=0;i<3;++i){_Btns[i].Disabled=false;_Btns[i].Selected=_DesktopPressed==i;_Btns[i].Draw(top);}
        book.hover.Draw(top,book.pointer,hoverName,hoverTarget,uint64_t(reinterpret_cast<uintptr_t>(s.VM())),uint64_t(_SpellPage*4+_SpellSel),hoverRect);
        return;
    }
#endif
    auto book = FSO::SimAntics::Engine::Utils::VMTS1Travel::Spellbook(s.VM());
    auto& T = FrontStrings::Get();
    int n = (int)book.size(), pages = std::max(1, (n + 5) / 6);
    _SpellPage = std::max(0, std::min(_SpellPage, pages - 1));
    int onPage = std::max(0, std::min(6, n - _SpellPage * 6));
    _SpellSel = std::max(0, std::min(_SpellSel, std::max(0, onPage - 1)));
    int made = 0;
    for (auto& e : book) if (e.Made) made++;
    // the title is the book's, not the dialog operand's (that can be a stale string of the caller)
    std::string title = "Spellbook";
    auto artFor = [&](int idx) { // STR#3 order: charms (EverAfter Crafter) first, then the wand spells from "Mood Up"
        bool wand = false;
        for (int i = 0; i <= idx && i < n; i++) if (book[(size_t)i].Name == "Mood Up") wand = true;
        return std::string(wand ? "cpanel/Backgrounds/SPELLBOOK_WandCharger.bmp" : "cpanel/Backgrounds/SPELLBOOK_CharmMakerAdult.bmp");
    };
    char buf[64];
    // top: the book (cpanel\Backgrounds\magicbookbkg.bmp): the page's recipes, the made ones ticked
    top.Dim(0, 0, top.Width, top.Height, 150);
    Rect p(6, 6, top.Width - 12, top.Height - 12);
    if (!UIGraphics::Get().DrawImage(top, "cpanel/Backgrounds/magicbookbkg.bmp", p)) top.FillRoundRect(p, 8, RGBA(0, 0, 80));
    TextCentered(top, TS1Size::S14, Rect(p.X, p.Y + 4, p.W, 18), title, RGBA(255, 216, 96), RGBA(0, 0, 30, 220));
    UIGraphics::Get().DrawImage(top, artFor(_SpellPage * 6 + _SpellSel), Rect(p.X + 8, p.Y + 30, 104, 72));
    snprintf(buf, sizeof buf, "%d / %d made", made, n);
    TextCentered(top, TS1Size::S10, Rect(p.X + 8, p.Y + 106, 104, 14), buf, RGBA(200, 220, 255));
    int y = p.Y + 28;
    for (int k = 0; k < onPage; k++) {
        auto& e = book[(size_t)(_SpellPage * 6 + k)];
        int x = p.X + 120, w = p.Right() - x - 8;
        if (k == _SpellSel) top.FillRoundRect(Rect(x - 4, y - 2, w + 6, 32), 4, RGBA(40, 70, 170, 200));
        Text(top, TS1Size::S12, x, y, Fit(TS1Size::S12, (e.Made ? "* " : "  ") + e.Name, w), e.Made ? RGBA(120, 255, 140) : RGBA(255, 255, 255), RGBA(0, 0, 30, 200));
        std::string ing;
        auto grouped = GroupIngredients(e.Ingredients);
        for (size_t i = 0; i < grouped.size(); i++) ing += (i ? ", " : "") + grouped[i];
        // FIX(sims) QA3: a long ingredient list ("..., Pegasu...") drops to the smaller font before it is cut
        // FIX(sims) QA3: a long ingredient list drops to the smaller font before it is cut (two lines do not fit the
        // 33-pixel row); the touch screen shows the selected recipe in full.
        TS1Size ingSize = TextW(TS1Size::S10, ing) <= w - 10 ? TS1Size::S10 : TS1Size::S9;
        Text(top, ingSize, x + 10, y + 15, Fit(ingSize, ing, w - 4), RGBA(190, 210, 255), RGBA(0, 0, 30, 180));
        y += 33;
    }
    // touch screen: the page's names (tap to select) and the selected recipe in full
    bottom.Dim(0, 0, bottom.Width, bottom.Height, 170);
    Rect bp(4, 4, bottom.Width - 8, 232);
    bottom.FillRoundRect(bp, 10, RGBA(14, 22, 96, 255));
    snprintf(buf, sizeof buf, "%s  %d / %d", title.c_str(), _SpellPage + 1, pages);
    TextCentered(bottom, TS1Size::S12, Rect(bp.X, bp.Y + 6, bp.W, 18), buf, RGBA(255, 216, 96), RGBA(0, 0, 30, 220));
    for (int k = 0; k < onPage; k++) {
        auto& e = book[(size_t)(_SpellPage * 6 + k)];
        Rect r(12, kSpellRowY + k * kSpellRowH, 146, kSpellRowH - 2);
        bottom.FillRoundRect(r, 4, k == _SpellSel ? RGBA(40, 90, 190) : RGBA(0, 0, 50));
        if (k == _SpellSel) bottom.StrokeRoundRect(r.X, r.Y, r.W, r.H, 4, RGBA(0, 255, 255));
        Text(bottom, TS1Size::S10, r.X + 4, r.Y + 4, Fit(TS1Size::S10, (e.Made ? "* " : "") + e.Name, r.W - 8), e.Made ? RGBA(120, 255, 140) : RGBA(230, 235, 255));
    }
    if (onPage > 0) {
        auto& e = book[(size_t)(_SpellPage * 6 + _SpellSel)];
        Rect dr(164, 28, 148, 168);
        bottom.FillRoundRect(dr, 6, RGBA(0, 0, 40));
        // FIX(sims) QA2: a long name ("Send Doppelganger To Work", 3 lines) pushed the ingredients over "Not made yet":
        // the picture shrinks to leave room for the text, and equal ingredients are counted ("Gold Thread x2").
        auto nameLines = Wrap(TS1Size::S12, e.Name, dr.W - 8);
        auto ings = GroupIngredients(e.Ingredients);
        int textH = (int)nameLines.size() * 15 + (int)ings.size() * 12;
        int artH = std::max(30, std::min(90, dr.H - 4 - 16 - textH - 2));
        int artW = 130 * artH / 90;
        UIGraphics::Get().DrawImage(bottom, artFor(_SpellPage * 6 + _SpellSel), Rect(dr.X + (dr.W - artW) / 2, dr.Y + 4, artW, artH));
        int dy = dr.Y + 6 + artH;
        for (auto& l : nameLines) { TextCentered(bottom, TS1Size::S12, Rect(dr.X, dy, dr.W, 15), l, RGBA(255, 216, 96)); dy += 15; }
        for (auto& ing : ings) { if (dy + 12 > dr.Bottom() - 14) break; TextCentered(bottom, TS1Size::S10, Rect(dr.X, dy, dr.W, 12), Fit(TS1Size::S10, ing, dr.W - 8), RGBA(200, 220, 255)); dy += 12; }
        TextCentered(bottom, TS1Size::S10, Rect(dr.X, dr.Bottom() - 14, dr.W, 12), e.Made ? "Made by the family" : "Not made yet", e.Made ? RGBA(120, 255, 140) : RGBA(255, 180, 120));
    }
    if (_SpellPage > 0) bottom.FillTriangle(10, 216, 30, 204, 30, 228, RGBA(150, 200, 255));
    if (_SpellPage + 1 < pages) bottom.FillTriangle(310, 216, 290, 204, 290, 228, RGBA(150, 200, 255));
    TextButton ok; ok.Label = T.Get(152, 0, "OK"); ok.R = Rect(120, 202, 80, 28);
    ok.Draw(bottom);
}

bool SimDialogView::UpdateCompactPage(const PendingDialog& dialog, const AppInput& in, bool modal) {
    if (_CompactDialog != &dialog || in.PointerCancelled) return false;
    const auto pressed = [&](const Rect& rect) {
        return in.TouchDown && rect.W && rect.Contains(in.TouchX, in.TouchY);
    };
    if (pressed(_CompactLessonToggle)) {
        _CompactLessonOpen = !_CompactLessonOpen;
        return true;
    }
    if (!_CompactLastPage) return false;
    const bool previous = pressed(_CompactPrevious) || (modal && (in.Down & BTN_UP));
    const bool next = pressed(_CompactNext) || (modal && (in.Down & BTN_DOWN));
    if (!previous && !next) return false;
    const int page = _CompactFirstLine / _CompactPageLines + int(next) - int(previous);
    _CompactFirstLine = std::clamp(page, 0, _CompactLastPage) * _CompactPageLines;
    return true;
}

bool SimDialogView::Update(LotSession& s, const AppInput& in) {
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
        if (!_DesktopWidth) return UpdateCompactPage(s.Dialogs.front(), in, false);
        // A lesson can be folded without replying to its VM prompt.
        if (in.WheelY && _DesktopMaxFirstLine && _DesktopTutorialCard.W &&
            _DesktopTutorialCard.Contains(in.TouchX,in.TouchY)) {
            _DesktopFirstLine=std::clamp(_DesktopFirstLine-in.WheelY*3,0,_DesktopMaxFirstLine);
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
    if (!_DesktopWidth && UpdateCompactPage(s.Dialogs.front(), in, true)) return true;
    if(!_DesktopWidth)Layout(s);
    if(_DesktopWidth) {
        if(in.PointerCancelled)_DesktopPressed=-1;
        if(_DesktopType==10){
            const auto& choices=s.Dialogs.front().Choices;
            if(!choices.empty()){
                auto found=std::find_if(choices.begin(),choices.end(),[&](const auto& choice){return std::to_string(choice.Value)==_DesktopInput;});
                const int old=found==choices.end()?-1:int(found-choices.begin());
                const int delta=-in.WheelY+((in.Down&BTN_DOWN)?1:0)-((in.Down&BTN_UP)?1:0);
                const int count=int(choices.size());if(delta)_DesktopInput=std::to_string(choices[size_t(((old<0&&delta<0?0:old)+delta%count+count)%count)].Value);
                if(in.TouchDown)for(const auto& row:_DesktopChoiceRects)if(row.second.Contains(in.TouchX,in.TouchY))_DesktopInput=std::to_string(choices[row.first].Value);
            }
        }else _DesktopFirstLine=std::clamp(_DesktopFirstLine-in.WheelY*3+((in.Down&BTN_DOWN)?1:0)-((in.Down&BTN_UP)?1:0),0,_DesktopMaxFirstLine);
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
    } else for (size_t i = 0; i < _Btns.size(); i++) if (_Btns[i].Update(in)) chosen = (int)i;
    // the buttons are rebuilt every frame: a tap is a touch-down inside a button
    if (!_DesktopWidth && chosen < 0 && in.TouchDown) for (size_t i = 0; i < _Btns.size(); i++) if (_Btns[i].R.Contains(in.TouchX, in.TouchY)) chosen = (int)i;
    if (chosen < 0 && ((in.Down & BTN_A) || (_DesktopWidth && in.TextAccept))) chosen = 0;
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
            if (_DesktopWidth) response = _DesktopInput;
            else if (!(in.Down & BTN_B)) {
                cas::CASTextRequest request;
                request.Hint = FSO::SimAntics::VM::IsTS1TextInputValid(dialog.Title)
                    ? dialog.Title : InterfaceText("Enter text", "Digite o texto");
                request.MaxLength = FSO::SimAntics::VM::TS1TextInputMaxBytes;
                request.AllowEmpty = request.UTF8 = true;
                if (!cas::CASSystemKeyboard(request, response)) return true;
            }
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
        _CompactDialog = nullptr;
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
    }
    _DesktopWidth = 0;
    _DesktopType = 10;
    const int count = int(dialog.Choices.size());
    auto& strings = FrontStrings::Get();
    const Rect panel(12, 8, canvas.Width - 24, canvas.Height - 16);
    canvas.FillRoundRect(panel, 9, RGBA(8, 14, 78));
    canvas.StrokeRoundRect(panel.X, panel.Y, panel.W, panel.H, 9, RGBA(137, 151, 212));
    DrawTextCentered(canvas, FontId::Bold, Rect(panel.X, 16, panel.W, 20),
        InterfaceText("Call Neighbour", "Chamar Vizinho"), theme::TextBright);
    _DesktopChoiceRects.clear();
    for (int i = 0; i < CompactContacts && _PhoneFirst + i < count; ++i) {
        const int index = _PhoneFirst + i;
        const Rect row(panel.X + 10, 40 + i * CompactContactHeight, panel.W - 20, 19);
        canvas.FillRoundRect(row, 3, index == _PhoneSelected ? theme::ButtonHi : theme::ButtonBg);
        DrawText(canvas, FontId::Small, row.X + 6, row.Y + 4,
            Ellipsize(FontId::Small, ToLatin1(dialog.Choices[size_t(index)].Label), row.W - 12), theme::TextBright);
        _DesktopChoiceRects.emplace_back(size_t(index), row);
    }
    if (count == 0)
        DrawTextCentered(canvas, FontId::Small, Rect(panel.X, 76, panel.W, 20),
            InterfaceText("No contacts", "Sem contatos"), theme::TextDim);
    _Btns.resize(4);
    _Btns[0].R = Rect(panel.X + 40, panel.Bottom() - 31, 90, 24);
    _Btns[1].R = Rect(panel.Right() - 130, panel.Bottom() - 31, 90, 24);
    _Btns[2].R = Rect(panel.X + 8, panel.Bottom() - 31, 24, 24);
    _Btns[3].R = Rect(panel.Right() - 32, panel.Bottom() - 31, 24, 24);
    _Btns[0].Label = InterfaceText("Call", "Ligar");
    _Btns[1].Label = ToLatin1(strings.Get(152, 1, "Cancel"));
    _Btns[2].Label = "<";
    _Btns[3].Label = ">";
    _Btns[0].Disabled = !dialog.ChoicesReady || _PhoneSelected < 0 || _PhoneSelected >= count;
    _Btns[1].Disabled = false;
    _Btns[2].Disabled = _PhoneFirst == 0;
    _Btns[3].Disabled = _PhoneFirst + CompactContacts >= count;
    for (int i = 0; i < int(_Btns.size()); ++i) {
        _Btns[size_t(i)].Selected = _DesktopPressed == i;
        _Btns[size_t(i)].Draw(canvas);
    }
    return true;
}

bool SimDialogView::UpdateCompactPhonebook(LotSession& session, const AppInput& input) {
    const auto& dialog = session.Dialogs.front();
    if (_DesktopType != 10 || _Btns.size() != 4 || _PhoneWait.lock() != dialog.ChoiceCallerState.lock())
        return true;
    const int count = int(dialog.Choices.size());
    int hit = -1;
    for (int i = 0; i < int(_Btns.size()); ++i)
        if (!_Btns[size_t(i)].Disabled && _Btns[size_t(i)].R.Contains(input.TouchX, input.TouchY)) hit = i;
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
    if (input.Down & BTN_B) action = 1;
    else if (input.Down & BTN_A) action = 0;
    else if ((input.Down & BTN_LEFT) && !_Btns[2].Disabled) action = 2;
    else if ((input.Down & BTN_RIGHT) && !_Btns[3].Disabled) action = 3;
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
            _Btns.clear();
            _DesktopChoiceRects.clear();
        }
    } else if (count && (input.Down & (BTN_UP | BTN_DOWN))) {
        const int delta = (input.Down & BTN_UP) ? -1 : 1;
        _PhoneSelected = std::clamp(_PhoneSelected + delta, 0, count - 1);
        _PhoneFirst = std::clamp(_PhoneFirst, std::max(0, _PhoneSelected - CompactContacts + 1), _PhoneSelected);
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
        DrawTextCentered(bottom, FontId::Bold, Rect(panel.X, panel.Y + 9, panel.W, 20),
            ToLatin1(strings.Get(221, 4, "Please Select Your Pet")), theme::TextBright);
        const auto count = dialog.Choices.size();
        const auto position = count ? std::to_string(_PetIndex + 1) + " / " + std::to_string(count) : "";
        DrawTextCentered(bottom, FontId::Bold, Rect(panel.X, panel.Y + 55, panel.W, 20), position, theme::TextBright);
        _Btns[0].R = Rect(panel.X + 30, panel.Bottom() - 39, 96, 29);
        _Btns[1].R = Rect(panel.Right() - 126, panel.Bottom() - 39, 96, 29);
        _Btns[2].R = Rect(panel.X + 18, panel.Y + 44, 40, 32);
        _Btns[3].R = Rect(panel.Right() - 58, panel.Y + 44, 40, 32);
        _Btns[0].Label = ToLatin1(strings.Get(152, 0, "OK"));
        _Btns[1].Label = ToLatin1(strings.Get(152, 1, "Cancel"));
        _Btns[2].Label = "<";
        _Btns[3].Label = ">";
        _Btns[0].Disabled = !_PetPreview.Width;
        _Btns[1].Disabled = false;
        _Btns[2].Disabled = _Btns[3].Disabled = count < 2;
        for (int i = 0; i < int(_Btns.size()); ++i) {
            _Btns[size_t(i)].Selected = _DesktopPressed == i;
            _Btns[size_t(i)].Draw(bottom);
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

#ifndef __3DS__
static const Canvas* NamedDialogImage(std::string_view descriptor, uint32_t& objectGuid) {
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
#endif

bool SimDialogView::DrawDesktop(LotSession& s,LotScreen& lot,Canvas& canvas) {
    const auto& dialog=s.Dialogs.front();
    const auto& title=dialog.Title;const auto& message=dialog.Message;
    const bool foldableLesson = dialog.Type==4 && dialog.Tutorial && !dialog.Block;
    _DesktopTutorialToggle = Rect();
    _DesktopTutorialCard = Rect();
    const auto identity=std::to_string(dialog.Type)+":"+std::to_string(dialog.Block)+":"+std::to_string(dialog.CallerID)+":"+std::to_string(dialog.IconID)+":"+std::to_string(dialog.IconNeighborGUID)+":"+dialog.IconDescriptor+":"+std::to_string(dialog.TextUTF8)+":"+title+"\n"+message;
    if(identity!=_DesktopMessageIdentity) {
        _DesktopFirstLine=0;_DesktopInput.clear();_DesktopPressed=-1;_DesktopMessageIdentity=identity;
        _ConsoleTextDismissed = false;
        _DesktopHelpOpen=false;_DesktopHelpButton=Canvas();_DesktopTutorialTogglePressed=false;
#ifndef __3DS__
        _RelationshipIcon={};
        if(dialog.IconMode==4&&dialog.IconDescriptor=="rel")
            _RelationshipIcon=original::DesktopTutorialRelationshipPortrait(s);
#endif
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
    const Canvas* illustration=nullptr;
    if(dialog.IconMode==3) {
        if(_IndexedBytes!=dialog.IndexedIconBMP) {
            _IndexedBytes=dialog.IndexedIconBMP;_IndexedIcon=Canvas();
            if(!_IndexedBytes.empty())DecodeImage(_IndexedBytes,_IndexedIcon,true);
        }
        if(_IndexedIcon.Width && _IndexedIcon.Height)illustration=&_IndexedIcon;
    } else {
        const Canvas* named = nullptr;
        uint32_t objectGuid=0;
#ifndef __3DS__
        if (dialog.IconMode == 4) {
            if(dialog.IconDescriptor=="rel")named=_RelationshipIcon.Width?&_RelationshipIcon:nullptr;
            else named=NamedDialogImage(dialog.IconDescriptor,objectGuid);
        }
#endif
        auto* entity = dialog.IconMode == 0 && dialog.IconID ? s.VM()->GetObjectById(dialog.IconID) : nullptr;
        auto* avatar = dynamic_cast<FSO::SimAntics::VMAvatar*>(entity);
        const Canvas* icon = avatar ? lot.FaceFor(avatar,0) : nullptr;
#ifndef __3DS__
        if(entity&&!avatar&&!entity->Dead&&entity->Object&&entity->Object->OBJ)
            objectGuid=(entity->MasterDefinition?entity->MasterDefinition:entity->Object->OBJ)->GUID;
        if(objectGuid){
            if(_DesktopObjectPictureGUID!=objectGuid){
                _DesktopObjectPicture=OriginalPCUI::BuildDialogObjectPicture(objectGuid);
                _DesktopObjectPictureGUID=objectGuid;
            }
            named=_DesktopObjectPicture.Width?&_DesktopObjectPicture:lot.IconForGUID(objectGuid);
        }
        if (dialog.IconMode == 2 && dialog.IconNeighborGUID) {
            // The NBRS definition can outlive or precede any simulated instance.
            const auto content = FSO::Content::Content::Get();
            if (content && content->WorldObjects) {
                const auto definition = content->WorldObjects->Get(dialog.IconNeighborGUID,true);
                icon = OriginalPCUI::Get().DefinitionFace(definition);
            }
        }
#endif
        if(icon && icon->Width && icon->Height) {
            if(const auto* halo=UIGraphics::Get().Image("cpanel/SimStub.bmp")) {
                portrait=*halo;
                const Rect frame(portrait.Width/2-22,portrait.Height/2-22,45,45);
                UIGraphics::Get().DrawButton(portrait,"cpanel/People/PeopleTemplate.bmp",ButtonState::Normal,frame);
                constexpr float extent=41.f;
                const float scale=std::min({1.f,extent/icon->Width,extent/icon->Height});
                const int w=std::max(1,int(icon->Width*scale)),h=std::max(1,int(icon->Height*scale));
                portrait.BlitScaled(icon->Px.data(),icon->Width,icon->Height,Rect(frame.X+(45-w)/2,frame.Y+(45-h)/2,w,h),true);
                illustration=&portrait;
            } else illustration=icon;
        } else illustration=named;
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
    if(_DesktopType==10)for(size_t i=0;i<state.prompt.choices.size();++i)if(const auto r=odh_host::vm_dialog_choice_rect(*layout,state,i))_DesktopChoiceRects.push_back({i,Rect(r->x,r->y,r->width,r->height)});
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
    if (_CompactClothesOpen && (s.Dialogs.empty() || s.Dialogs.front().Type != 6)) {
        ResetClothes();
        _Btns.clear();
    }
    const bool desktop = &top == &bottom;
    const Rect footer(4, bottom.Height - LotScreen::CompactTutorialFooterHeight,
                      LotScreen::GadgetRect.W - 8, LotScreen::CompactTutorialFooterHeight - 3);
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
        _CompactDialog = nullptr;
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
    if (IsLotSelection(s.Dialogs.front().Type)) { _CompactDialog = nullptr; return false; }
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
    if (!compactLesson) top.Dim(0, 0, top.Width, top.Height, 150);
    std::string title = ToLatin1(d.Title), msg = ToLatin1(d.Message);
    const Canvas* pic = nullptr;
    if (auto vm = s.VM()) {
        auto e = vm->GetObjectById(d.IconID ? d.IconID : d.CallerID);
        if (auto av = dynamic_cast<FSO::SimAntics::VMAvatar*>(e)) pic = lot.FaceFor(av, 0);
        else if (e) pic = lot.IconFor(e);
    }
    int dialogWidth = desktop ? 500 : top.Width;
    int textX = 18, textW = dialogWidth - 36;
    if (pic) { textX = 82; textW = dialogWidth - 100; }
    const auto messageSize = compactLesson ? TS1Size::S10 : TS1Size::S12;
    const int rowHeight = compactLesson ? 13 : 16;
    const int maxLines = compactLesson ? std::max(1, (top.Height - 56) / rowHeight) : 8;
    const int wrapWidth = (desktop || compactLesson) ? textW : std::min(textW, bottom.Width - 40);
    const auto lines = Wrap(messageSize, msg, wrapWidth);
    if (_CompactDialog != &d || _CompactMessage != msg) {
        _CompactDialog = &d;
        _CompactMessage = msg;
        _CompactFirstLine = 0;
        _CompactLessonOpen = true;
    }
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
        int w = (int)(pic->Width * sc), hh = (int)(pic->Height * sc);
        top.BlitScaled(pic->Px.data(), pic->Width, pic->Height, Rect(pr.X + (pr.W - w) / 2, pr.Y + (pr.H - hh) / 2, w, hh), true);
        top.StrokeRoundRect(pr.X, pr.Y, pr.W, pr.H, 4, RGBA(140, 160, 230));
    }
    TextCentered(top, TS1Size::S14, Rect(p.X, p.Y + 6, p.W, 20), Fit(TS1Size::S14, title, p.W - 20), RGBA(255, 216, 96), RGBA(0, 0, 30, 220));
    int y = p.Y + 32;
    for (int i = _CompactFirstLine; i < endLine; ++i) {
        Text(top, messageSize, p.X + textX - 8, y, lines[size_t(i)], RGBA(255, 255, 255), RGBA(0, 0, 30, 200));
        y += rowHeight;
    }
    if (compactLesson) return true;
    if (desktop) {
        _DesktopWidth = top.Width; _DesktopButtonY = p.Bottom()-40;
        Layout(s);
        for (auto& b : _Btns) b.Draw(top);
        return true;
    }
    _DesktopWidth = 0;
    // ---- bottom: title + the buttons
    bottom.Dim(0, 0, bottom.Width, bottom.Height, 170);
    Rect bp(8, 26, bottom.Width - 16, 186);
    panel(bottom, bp);
    bottom.StrokeRoundRect(bp.X + 1, bp.Y + 1, bp.W - 2, bp.H - 2, 8, RGBA(120, 140, 230, 180));
    TextCentered(bottom, TS1Size::S12, Rect(bp.X, bp.Y + 8, bp.W, 18), Fit(TS1Size::S12, title.empty() ? std::string("...") : title, bp.W - 16), RGBA(255, 216, 96), RGBA(0, 0, 30, 220));
    int sy = bp.Y + 28;
    for (int i = _CompactFirstLine; i < endLine; ++i) {
        Text(bottom, TS1Size::S10, bp.X + 12, sy, lines[size_t(i)], RGBA(220, 230, 255), RGBA(0, 0, 30, 180));
        sy += 13;
    }
    if (_CompactFirstLine > 0) {
        _CompactPrevious = Rect(bp.X + 10, 150, 34, 20);
        drawControl(bottom, _CompactPrevious, "<");
    }
    if (endLine < int(lines.size())) {
        _CompactNext = Rect(bp.Right() - 44, 150, 34, 20);
        drawControl(bottom, _CompactNext, ">");
    }
    for (auto& b : _Btns) b.Draw(bottom);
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
