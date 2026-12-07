/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims front end — see FamilyPicker.h. TS1(sims).
#include "app/front/FamilyPicker.h"
#include "app/front/CompactText.h"
#include "app/ui/OriginalTextEncoding.h"
#include "app/front/FrontStrings.h"
#include "app/front/TS1Font.h"
#include <algorithm>
#include <cmath>
#include <tuple>
#ifndef __3DS__
#include "neighborhood_presentation.hpp"
#include "original_ui_art.hpp"
#include "app/ui/OriginalPresentation.h"
#include "app/ui/OriginalInput.h"
#include "content/ContentManager.h"
#endif

namespace simapp { namespace front {

namespace {
const Rect compactPreviousPage(300, 28, 18, 40);
const Rect compactNextPage(300, 160, 18, 40);
}

static int StepFamilySelection(int selected, int size, uint32_t buttons) {
    if (!size) return -1;
    const bool down = (buttons & BTN_DOWN) != 0;
    if (selected < 0) return down ? 0 : size - 1;
    return std::clamp(selected + (down ? 1 : -1), 0, size - 1);
}

#ifndef __3DS__
// Only retain the visible rows. Exported families can reuse a resident's GUID,
// so equality includes the actual portrait for that row, not just its ID.
struct PaintedFamilyRow {
    using Fields=std::tuple<int,std::string,uint8_t,bool,bool,int,int,int,int>;
    Fields fields;
    std::vector<std::pair<uint32_t,Canvas>> portraits;

    static auto values(const FamilyInfo& row){
        return std::tie(row.ChunkID,row.Name,row.SourceLanguage,row.TextUTF8,row.TextAmbiguous,
                        row.Budget,row.NetWorth,row.Friends,row.MagiCoins);
    }
    explicit PaintedFamilyRow(const FamilyInfo& row):fields(values(row)){
        for(const auto& member:row.Members)portraits.emplace_back(member.GUID,member.Face);
    }
    bool matches(const FamilyInfo& row)const{
        if(fields!=values(row) || portraits.size()!=row.Members.size())return false;
        for(std::size_t i=0;i<portraits.size();++i){
            const auto& face=portraits[i].second;
            const auto& member=row.Members[i];
            if(portraits[i].first!=member.GUID || face.Width!=member.Face.Width ||
               face.Height!=member.Face.Height || face.Px!=member.Face.Px)return false;
        }
        return true;
    }
};
struct FamilyPicker::DesktopPresentation {
    odh_host::FamilyPickerPresentation View;
    std::vector<odh::FamilyEntry> Families;
    odh::BitmapImage Portrait{};
    std::vector<PaintedFamilyRow> Rows;
    using Page=std::tuple<int,int,std::size_t,uint8_t,bool,bool,bool,bool>;
    std::optional<Page> PaintedPage;
    std::optional<std::size_t> Hover,Press;
    odh::RasterFrame Surface{};
    std::unique_ptr<odh_host::OriginalUiArt> Art;
};
void FamilyPicker::SyncDesktopPresentation() {
    if(!_Original)_Original=std::make_shared<DesktopPresentation>();
    auto& p=*_Original;auto& v=p.View;
    if(!p.Art){
        auto* content=FSO::Content::Content::Get();if(!content)throw odh::FormatError("family picker has no selected content root");
        p.Art=std::make_unique<odh_host::OriginalUiArt>(content->SimsCompleteDir,std::vector<std::string>{"Nbhd/PickBkg.bmp","Nbhd/FamilyPickItemBkg.bmp","Nbhd/PAFAddFamily.bmp",
            "Nbhd/PAFDeleteFamily.bmp","Nbhd/PAFMoveIn.bmp","Nbhd/NbhdTileBtn.bmp","CPanel/People/PeopleTemplate.bmp",
            "NghUI/Previous.bmp","NghUI/Next.bmp"},std::vector<std::string>{"Nbhd/PickBkgMagic.bmp"});
    }
    p.Families.clear();v.choices.clear();
    for(const auto* family:_List){
        odh::FamilyEntry entry{};entry.chunk_id=family->ChunkID;entry.display_name=original::PersonalLabelUTF8(family->Name,family->SourceLanguage,family->TextUTF8,family->TextAmbiguous);
        entry.family.budget=family->Budget;entry.family.value_in_arch=family->NetWorth;
        entry.family.family_friends=family->Friends;
        for(const auto& member:family->Members){
            entry.family.member_guids.push_back(member.GUID);
        }
        p.Families.push_back(std::move(entry));
    }
    for(const auto& entry:p.Families)v.choices.push_back(&entry);
    v.scoped_portraits=[this,&p](const odh::FamilyEntry& family,uint32_t guid)->const odh::BitmapImage*{
        const auto row=size_t(&family-p.Families.data());
        // The painter consumes this image before asking for the next portrait.
        // Read only visible rows, including exports that reuse a resident GUID.
        for(const auto& member:_List[row]->Members){
            if(member.GUID!=guid || !member.Face.Width)continue;
            const auto& face=member.Face;
            p.Portrait.width=face.Width;p.Portrait.height=face.Height;
            p.Portrait.bit_count=32;p.Portrait.top_down=true;
            p.Portrait.pixels.resize(face.Px.size());
            original::detail::Import(face.Px.data(),p.Portrait.pixels.data(),face.Px.size());
            return &p.Portrait;
        }
        return nullptr;
    };
    v.selected=_Sel>=0&&_Sel<int(_List.size())?std::optional<size_t>{size_t(_Sel)}:std::nullopt;
    v.first=std::max(0,_Scroll);v.creating=!ImportMode;v.rename=false;
    v.magic_town=!ImportMode&&_M&&_M->CurrentArea==Area::MagicTown;
    v.magicoins=[this,&p](const odh::FamilyEntry& entry)->int{
        const auto row=size_t(&entry-p.Families.data());
        return row<_List.size()?_List[row]->MagiCoins:0;
    };
    v.can_move=[this](const odh::FamilyEntry& e){return ImportMode||TargetLot<0||(_M&&_M->CanMoveIn(e.chunk_id,TargetLot)==NhoodModel::MoveResult::Ok);};
    v.can_archive=[this](const odh::FamilyEntry& e){auto* f=_M?_M->Family(e.chunk_id):nullptr;return !ImportMode&&f&&f->House==0&&!_M->FamilyAway(e.chunk_id);};
}
void FamilyPicker::UpdateDesktop(const AppInput& in){
    // Motion updates hover and focus loss cancels capture. Only a command
    // or button edge needs the current family list for selection or dispatch.
    if(!_Original || in.TouchDown || in.TouchUp || in.WheelY ||
            (in.Down & (BTN_A|BTN_B|BTN_UP|BTN_DOWN))){
        _List=Families();
        SyncDesktopPresentation();
    }
    auto& v=_Original->View;
    auto input=original::PointerInput(in,_OriginX,_OriginY);
    v.pointer=input.pointer_position;
    if(in.Down&(BTN_UP|BTN_DOWN)){
        _Sel = StepFamilySelection(_Sel, int(_List.size()), in.Down);
        if (_Sel >= 0) _Scroll = _Sel / int(v.page_size) * int(v.page_size);
    }
    if(in.WheelY)_Scroll=std::clamp(_Scroll-in.WheelY,0,std::max(0,int(_List.size())-int(v.page_size)));
    auto click=v.activation.click(input,[&](int x,int y){return v.target_at(x,y);});
    std::optional<size_t> action;
    if(click)action=v.target_at((*click)[0],(*click)[1]);
    if((in.Down&BTN_B)||(action&&*action==0)){if(OnCancel)OnCancel();return;}
    if(action&&*action>=100){_Sel=int(*action-100);return;}
    if(action&&*action==5){_Scroll=std::max(0,_Scroll-int(v.page_size));_Sel=_Scroll;return;}
    if(action&&*action==6){_Scroll+=int(v.page_size);_Sel=_Scroll;return;}
    if(action&&*action==1){if(OnCreate)OnCreate();return;}
    if(action&&*action==2){if(OnDelete&&SelectedFamily()>=0)OnDelete(SelectedFamily());return;}
    if((action&&*action==3)||(in.Down&BTN_A)){
        if(_Sel<0||_Sel>=int(_List.size())||!v.entry()||!v.can_move(*v.entry()))return;
        if(ImportMode){if(OnImport)OnImport(Imports[size_t(_Sel)].Path);}
        else if(OnMoveIn)OnMoveIn(SelectedFamily());
    }
}
#endif

void FamilyPicker::LoadArt() {
    if (_ArtLoaded && _ArtDesktop==Desktop) return;
    const float S=Desktop?1.0f:0.4f;
    _ArtDesktop=Desktop;
    auto& ui = ResGraphics::Get();
    // The single-screen picker uses the unscaled original art in DesktopPresentation.
    // The reduced background and rows are only consumed on the dual screens.
    _Bkg={};_Item={};
    if(!Desktop)ui.LoadScaled("kPickFamilyBkg", S, _Bkg);
    Canvas item;
    if (!Desktop && ui.Load("kPickFamilyItemBkg", item)) {
        // 3 frames stacked vertically (normal, pressed, selected) -> scale each
        int fh = item.Height / 3, dw = (int)(item.Width * S + 0.5f), dh = (int)(fh * S + 0.5f);
        _Item.Resize(dw, dh * 3);
        for (int f = 0; f < 3; f++) {
            Canvas fr, sc;
            Crop(item, fr, 0, f * fh, item.Width, fh);
            Resample(fr, sc, dw, dh);
            std::copy(sc.Px.begin(), sc.Px.end(), _Item.Px.begin() + (size_t)f * dw * dh);
        }
    }
    _Add.Load(ui, "kPickFamilyAdd", S);         _Add.Id = "add";
    _Delete.Load(ui, "kPickFamilyDelete", S);   _Delete.Id = "delete";
    _MoveIn.Load(ui, "kPickFamilyMoveIn", S);   _MoveIn.Id = "movein";
    _Cancel.Load(ui, Desktop?"Nbhd/NbhdTileBtn.bmp":"kPickFamilyCancel", S, Desktop?4:6); _Cancel.Id = "cancel";
    // the button slots of PickBkg (325..668, 530..590)
    _Add.X = (int)(330 * S);    _Add.Y = (int)(531 * S);
    _Delete.X = (int)(417 * S); _Delete.Y = (int)(531 * S);
    _MoveIn.X = (int)(509 * S); _MoveIn.Y = (int)(531 * S);
    _Cancel.X = (int)(30 * S);  _Cancel.Y = (int)(538 * S);
    if(Desktop) {
        _Add.X=322; _Add.Y=529; _Delete.X=414; _Delete.Y=529;
        _MoveIn.X=506; _MoveIn.Y=529; _Cancel.X=130; _Cancel.Y=529;
        ui.Load("CPanel/People/PeopleTemplate.bmp",_FaceFrame);
        _Previous.Load(ui,"NghUI/Previous.bmp",1.f); _Previous.Id="previous"; _Previous.X=686; _Previous.Y=484;
        _Next.Load(ui,"NghUI/Next.bmp",1.f); _Next.Id="next"; _Next.X=713; _Next.Y=484;
        // The original Cancel well is 140 pixels wide. Keep its corners, tile the middle.
        Canvas fitted(140*4,62);
        for(int frame=0;frame<4;++frame) {
            int fw=_Cancel.Texture.Width/4;
            if(fw<=0 || _Cancel.Texture.Height<=0) break;
            for(int y=0;y<62;++y) for(int x=0;x<140;++x) {
                int sx=x<fw/2?x:std::max(fw/2,fw-(140-x));
                int sy=std::min(y,_Cancel.Texture.Height-1);
                fitted.Px[y*fitted.Width+frame*140+x]=_Cancel.Texture.Px[sy*_Cancel.Texture.Width+frame*fw+std::min(fw-1,sx)];
            }
        }
        _Cancel.Texture=std::move(fitted);
    }
    auto& T = FrontStrings::Get();
    _Add.Tooltip = T.Get(128, 2, "Create New Family");
    _Delete.Tooltip = T.Get(128, 4, "Delete Family");
    _MoveIn.Tooltip = T.Get(128, 3, "Move In Family");
    _Cancel.Tooltip = T.Get(128, 5, "Cancel");
    _ArtLoaded = true;
}

std::vector<const FamilyInfo*> FamilyPicker::Families() const {
    if (!ImportMode) return _M ? _M->Bin() : std::vector<const FamilyInfo*>();
    std::vector<const FamilyInfo*> r;
    for (auto& e : Imports) r.push_back(&e.Info);
    return r;
}

void FamilyPicker::Close() {
    Open=false;
#ifndef __3DS__
    _Original.reset();
    _DesktopCanvas={};
#endif
}

void FamilyPicker::ShowImport(NhoodModel* model, std::vector<ImportEntry> entries) {
    Show(model, -1);
    ImportMode = true;
    Imports = std::move(entries);
    _List = Families();
    _MoveIn.Tooltip = FrontStrings::Get().Get(151, 6, "Import Family");
}

void FamilyPicker::Show(NhoodModel* model, int targetLot) {
    _M = model;
    ImportMode = false;
    Imports.clear();
    if (_ArtLoaded) _MoveIn.Tooltip = FrontStrings::Get().Get(128, 3, "Move In Family");
    TargetLot = targetLot;
    LoadArt();
    _List = model->Bin();
#ifndef __3DS__
    _Original.reset();
#endif
    _Sel = targetLot<0?-1:0; _Scroll = 0;
    _CompactPressedFamily.reset();
    _CompactPressedPage = 0;
    _InfoFamily = -1; _InfoMember = _BioLine = _BioLast = 0; _InfoControls = {};
    Open = true;
}

int16_t FamilyPicker::SelectedFamily() const {
    if (!_M) return -1;
    if (ImportMode) return (int16_t)((_Sel >= 0 && _Sel < (int)Imports.size()) ? _Sel : -1);
    auto list = _M->Bin();
    if (_Sel < 0 || _Sel >= (int)list.size()) return -1;
    return list[(size_t)_Sel]->ChunkID;

}

Rect FamilyPicker::RowRect(int i) const {
    const float S=Desktop?1.0f:0.4f;
    int h = _Item.Width > 0 ? _Item.Height / 3 : 26;
    if(Desktop) return Rect(41,76+(i-_Scroll)*68,690,68);
    return Rect((int)(35 * S), (int)(74 * S) + (i - _Scroll) * (h + (Desktop?5:2)), _Item.Width > 0 ? _Item.Width : 276, h);
}

void FamilyPicker::Update(const AppInput& input) {
#ifndef __3DS__
    if(Desktop){if(Open)UpdateDesktop(input);return;}
#endif
    AppInput in=input;
    in.TouchX-=_OriginX; in.TouchY-=_OriginY;
    if (!Open) return;
    if (in.PointerCancelled) {
        _CompactPressedFamily.reset();
        _CompactPressedPage = 0;
        for (auto* button : {&_Add, &_Delete, &_MoveIn, &_Cancel, &_Previous, &_Next}) button->Update({});
        return;
    }
    _List = Families();
    int n = (int)_List.size();
    if (_Sel >= n) _Sel = n - 1;
    if (_Cancel.Update(in) || (in.Down & BTN_B)) {
        if (OnCancel) OnCancel();
        return;
    }
    const auto canActivate = [&](const FamilyInfo* family) {
        return family && (ImportMode || TargetLot < 0 ||
            _M->CanMoveIn(family->ChunkID, TargetLot) == NhoodModel::MoveResult::Ok);
    };
    if (!Desktop && _Sel >= 0) {
        int memberDelta = int(bool(in.Down & BTN_RIGHT)) - int(bool(in.Down & BTN_LEFT));
        int bioDelta = int(bool(in.Down & BTN_ZR)) - int(bool(in.Down & BTN_ZL));
        if (in.TouchDown) {
            if (_InfoControls[0].Contains(in.TouchX,in.TouchY)) memberDelta = -1;
            if (_InfoControls[1].Contains(in.TouchX,in.TouchY)) memberDelta = 1;
            if (_InfoControls[2].Contains(in.TouchX,in.TouchY)) bioDelta = -1;
            if (_InfoControls[3].Contains(in.TouchX,in.TouchY)) bioDelta = 1;
        }
        if (memberDelta || bioDelta) {
            const int count = int(_List[size_t(_Sel)]->Members.size()) + int(TargetLot >= 0 && _M->Lot(TargetLot));
            if (count && memberDelta) {
                _InfoMember = std::clamp(_InfoMember + memberDelta, 0, count - 1);
                _BioLine = 0;
            } else _BioLine = std::clamp(_BioLine + bioDelta, 0, _BioLast);
            return;
        }
    }
    // The desktop picker checks the row available at the start of the frame.
    // First navigation highlights a row; a subsequent A can activate it.
    const bool confirm = (in.Down & BTN_A) && _Sel >= 0 && canActivate(_List[size_t(_Sel)]);
    _Scroll = std::clamp(_Scroll, 0, std::max(0, n - 1));
    int pageHit = 0, row = -1;
    std::optional<std::string> hit;
    if (in.TouchDown || in.TouchUp) {
        if (_Scroll > 0 && compactPreviousPage.Contains(in.TouchX, in.TouchY)) pageHit = -1;
        if (_Scroll + Rows < n && compactNextPage.Contains(in.TouchX, in.TouchY)) pageHit = 1;
        for (int i = _Scroll; i < std::min(n, _Scroll + Rows); ++i) {
            if (!RowRect(i).Contains(in.TouchX, in.TouchY)) continue;
            row = i;
            hit = ImportMode ? Imports[size_t(i)].Path : std::to_string(_List[size_t(i)]->ChunkID);
            break;
        }
    }

    if (in.Down & (BTN_UP | BTN_DOWN)) {
        _Sel = StepFamilySelection(_Sel, n, in.Down);
        if (_Sel >= 0) _Scroll = (_Sel / Rows) * Rows;
    }
    if (in.WheelY) _Scroll = std::clamp(_Scroll - in.WheelY, 0, std::max(0, n - Rows));
    if (in.TouchDown) {
        _CompactPressedPage = pageHit;
        _CompactPressedFamily = hit;
    }
    if (in.TouchUp) {
        const bool turn = pageHit && pageHit == _CompactPressedPage;
        const bool select = hit && hit == _CompactPressedFamily;
        _CompactPressedPage = 0;
        _CompactPressedFamily.reset();
        if (turn) {
            const int first = std::max(0, _Scroll + Rows * pageHit);
            if (first < n) _Sel = _Scroll = first;
            return;
        }
        if (select) {
            _Sel = row;
            return;
        }
    }
    const auto* selected = _Sel >= 0 && _Sel < n ? _List[size_t(_Sel)] : nullptr;
    _MoveIn.Disabled = !canActivate(selected);
    _Delete.Disabled = !selected || selected->House != 0 || _M->FamilyAway(selected->ChunkID);
    if (ImportMode) {
        if ((_MoveIn.Update(in) || confirm) && OnImport && selected) OnImport(Imports[size_t(_Sel)].Path);
        return;
    }
    if (_Add.Update(in) && OnCreate) { OnCreate(); return; }
    if (_Delete.Update(in) && OnDelete && SelectedFamily() >= 0) { OnDelete(SelectedFamily()); return; }
    if ((_MoveIn.Update(in) || confirm) && OnMoveIn && SelectedFamily() >= 0) OnMoveIn(SelectedFamily());
}

void FamilyPicker::DrawBottom(Canvas& c) {
    if(!Open) return;
    LoadArt();
    if(!Desktop) { _OriginX=_OriginY=0; DrawPanel(c); return; }
    _OriginX=std::max(0,(c.Width-800)/2); _OriginY=std::max(0,(c.Height-600)/2);
    if(c.Width==800 && c.Height==600){DrawPanel(c);return;}
    if(_DesktopCanvas.Width!=800) _DesktopCanvas.Resize(800,600);
    DrawPanel(_DesktopCanvas);
    c.Blit(_DesktopCanvas.Px.data(),800,600,_OriginX,_OriginY,false);
}

void FamilyPicker::DrawPanel(Canvas& c) {
    const float S=Desktop?1.0f:0.4f;
    const float factor=Desktop?2.5f:1.0f;
    auto px=[factor](int n) { return int(n*factor); };
    auto rect=[&](int x,int y,int w,int h) { return Rect(px(x),px(y),px(w),px(h)); };
    const auto small=Desktop?TS1Size::S14:TS1Size::S10;
    const auto normal=Desktop?TS1Size::S16:TS1Size::S11;
    if (!Open) return;
    _List = Families(); // the families may have changed since Update (delete, CAS): never keep stale pointers
    auto& T = FrontStrings::Get();
#ifndef __3DS__
    if(Desktop){
        if(!_Original)_Original=std::make_shared<DesktopPresentation>();
        auto& p=*_Original;auto& v=p.View;
        const auto language=original::TextLanguage();
        const auto* selected=_Sel>=0 && _Sel<int(_List.size())?_List[_Sel]:nullptr;
        const bool canMove=selected && (ImportMode || TargetLot<0 ||
            (_M && _M->CanMoveIn(selected->ChunkID,TargetLot)==NhoodModel::MoveResult::Ok));
        const bool canArchive=selected && !ImportMode && _M && selected->House==0 && !_M->FamilyAway(selected->ChunkID);
        const bool magicTown=!ImportMode && _M && _M->CurrentArea==Area::MagicTown;
        const DesktopPresentation::Page page{_Scroll,_Sel,_List.size(),language,ImportMode,magicTown,canMove,canArchive};
        const auto first=std::min(_List.size(),std::size_t(std::max(0,_Scroll)));
        const auto count=std::min(_List.size()-first,v.page_size);
        const bool changed=p.PaintedPage!=page || p.Rows.size()!=count ||
            !std::equal(p.Rows.begin(),p.Rows.end(),_List.begin()+first,
                [](const PaintedFamilyRow& old,const FamilyInfo* current){return old.matches(*current);});
        if(changed)SyncDesktopPresentation();
        const auto hover=v.pointer?v.target_at((*v.pointer)[0],(*v.pointer)[1]):std::nullopt;
        const auto press=v.activation.pressed();
        if(changed || hover!=p.Hover || press!=p.Press){
            v.draw_color(p.Surface,p.Art.get(),language,
                original::LegacyToUTF8(ImportMode?T.Get(151,6,"Import Family"):T.Get(128,8,"SELECT A FAMILY")),
                original::LegacyToUTF8(ImportMode?T.Get(151,6,"Import Family"):T.Get(128,3,"Move In Family")),
                original::LegacyToUTF8(T.Get(128,4,"Delete Family")),original::LegacyToUTF8(T.Get(128,5,"Cancel")),
                original::LegacyToUTF8(T.Get(128,13,"Create a Family?")),original::LegacyToUTF8(T.Get(128,14,"You can't afford it.")),{});
            p.Hover=hover;p.Press=press;
            if(changed){
                p.Rows.clear();
                for(std::size_t i=0;i<count;++i)p.Rows.emplace_back(*_List[first+i]);
                p.PaintedPage=page;
            }
        }
        // A dialog may have covered part of the last frame. Restore the retained
        // picker behind it without laying out text or redrawing portraits.
        original::Copy(p.Surface,c);return;
    }
#endif
    if (_Bkg.Width > 0) c.Blit(_Bkg.Px.data(), _Bkg.Width, _Bkg.Height, 0, 0, false);
    else c.GradientV(0, 0, c.Width, c.Height, RGBA(10, 30, 120), RGBA(5, 10, 60));
    TextUTF8(c, Desktop?TS1Size::S20:TS1Size::S12, px(12), px(7), ImportMode ? T.GetUTF8(151, 6, "Import Family") : T.GetUTF8(128, 8, "SELECT A FAMILY"), RGBA(255, 255, 255), RGBA(0, 0, 40, 200));
    int n = (int)_List.size();
    if (n == 0 && ImportMode) {
        TextCentered(c, small, rect(8, 90, 288, 14), "No family files (.FAM) found.", RGBA(200, 220, 255));
    } else if (n == 0) {
        auto lines = WrapUTF8(small, T.GetUTF8(128, 14, "You can create a new family by clicking on the Create a Family button at the bottom of the screen"), px(240));
        int y = px(90);
        for (auto& l : lines) { TextCenteredUTF8(c, small, Rect(px(8),y,px(288),px(14)), l, RGBA(200, 220, 255)); y += TextH(small)+4; }
    }
    int fh = _Item.Width > 0 ? _Item.Height / 3 : 26;
    _Scroll = std::clamp(_Scroll, 0, std::max(0, n - 1));
    for (int i = _Scroll; i < std::min(n, _Scroll + Rows); i++) {
        Rect r = RowRect(i);
        bool sel = i == _Sel;
        if (_Item.Width > 0) {
            const uint32_t* src = &_Item.Px[(size_t)(sel ? 2 : 0) * _Item.Width * fh];
            c.Blit(src, _Item.Width, fh, r.X, r.Y, true);
        } else c.FillRoundRect(r, 6, sel ? RGBA(60, 60, 140) : RGBA(0, 0, 60));
        auto f = _List[(size_t)i];
        const auto name = original::PersonalLabelUTF8(f->Name, f->SourceLanguage, f->TextUTF8, f->TextAmbiguous);
        TextUTF8(c, normal, r.X + px(8), r.Y + (r.H - TextH(normal)) / 2, FitUTF8(normal, name, px(150)), sel ? RGBA(255, 255, 255) : RGBA(170, 200, 255), RGBA(0, 0, 30, 180));
        // Net Worth under the Simoleon head (x 598), Friends under the smiley (x 675)
        const bool magicTown = !ImportMode && _M->CurrentArea == Area::MagicTown;
        std::string nw = Simoleons(int64_t(f->Budget) + f->NetWorth);
        Text(c, small, (int)((magicTown ? 604 : 640) * S) - TextW(small, nw), r.Y + (r.H - TextH(small)) / 2, nw, RGBA(255, 255, 255), RGBA(0, 0, 30, 180));
        std::string fr = std::to_string(f->Friends);
        Text(c, small, (int)((magicTown ? 641 : 681) * S) - TextW(small, fr) / 2, r.Y + (r.H - TextH(small)) / 2, fr, RGBA(255, 255, 255), RGBA(0, 0, 30, 180));
        if (magicTown) {
            const auto coins = std::to_string(f->MagiCoins);
            Text(c, small, int(700*S) - TextW(small,coins)/2, r.Y+(r.H-TextH(small))/2,
                 coins, RGBA(255,255,255), RGBA(0,0,30,180));
        }
    }
    if (n > Rows) {
        const auto color = [](bool enabled) { return enabled ? RGBA(150, 200, 255) : RGBA(78, 100, 144); };
        c.FillTriangle(px(303), px(44), px(315), px(44), px(309), px(34), color(_Scroll > 0));
        c.FillTriangle(px(303), px(184), px(315), px(184), px(309), px(194), color(_Scroll + Rows < n));
    }
    _InfoControls = {};
    if (!Desktop && _Sel >= 0 && _Sel < n) {
        const auto count = int(_List[size_t(_Sel)]->Members.size()) + int(TargetLot >= 0 && _M->Lot(TargetLot));
        const std::array<Rect,4> controls{Rect(4,3,25,22), Rect(31,3,25,22),
                                          Rect(c.Width-56,3,25,22), Rect(c.Width-29,3,25,22)};
        const bool enabled[] = {_InfoMember > 0, _InfoMember + 1 < count, _BioLine > 0, _BioLine < _BioLast};
        const char* labels[] = {"<", ">", "^", "v"};
        for (size_t i=0; i<controls.size(); ++i) {
            TextButton button;
            button.R=controls[i]; button.Label=labels[i]; button.Disabled=!enabled[i];
            if (enabled[i]) _InfoControls[i] = button.R;
            button.Draw(c, true);
        }
    }
    if (!ImportMode) { _Add.Draw(c); _Delete.Draw(c); }
    _MoveIn.Draw(c); _Cancel.Draw(c);
}

void FamilyPicker::DrawTop(Canvas& top) {
    if (!Open) return;
    _List = Families();
    _Time += 33;
    auto& T = FrontStrings::Get();
    top.Dim(0, 0, top.Width, top.Height, 110);
    Rect p(10, 8, top.Width - 20, top.Height - 16);
    auto& art = FrontArt::Get();
    if (art.DialogTiler.Width > 0) { NineSlice(top, art.DialogTiler, p, 14); NineSlice(top, art.DialogTiler, Rect(p.X + 3, p.Y + 3, p.W - 6, p.H - 6), 14); }
    else top.FillRoundRect(p, 10, RGBA(0, 10, 80, 230));
    int sel = _Sel;
    if (sel < 0 || sel >= (int)_List.size()) {
        const auto title = T.GetUTF8(128, 13, "Create a Family?");
        TextCenteredUTF8(top, TS1Size::S16, Rect(p.X, p.Y + 20, p.W, 24),
                         FitUTF8(TS1Size::S16, title, p.W - 24), RGBA(255, 216, 96), RGBA(0, 0, 30, 200));
        const auto hint = T.GetUTF8(128, 14, "You can create a new family by clicking on the Create a Family button at the bottom of the screen");
        int y = p.Y + 60;
        for (const auto& line : WrapUTF8(TS1Size::S12, hint, p.W - 60)) {
            TextCenteredUTF8(top, TS1Size::S12, Rect(p.X, y, p.W, 16), line, RGBA(255, 255, 255));
            y += 17;
        }
        return;
    }
    const auto* f = _List[(size_t)sel];
    if (_InfoFamily != sel) { _InfoFamily=sel; _InfoMember=0; _BioLine=_BioLast=0; }
    auto title = Format(T.GetUTF8(134,0,"The %s Family"),
        {original::PersonalLabelUTF8(f->Name, f->SourceLanguage, f->TextUTF8, f->TextAmbiguous)});
    title = title.substr(0, title.find('\n'));
    const auto titleLines = WrapUTF8(TS1Size::S20, title, p.W - 28);
    constexpr int titleLineHeight = 22;
    const int titleCount = std::min(3, int(titleLines.size()));
    const int extraTitle = std::max(0, titleCount - 1) * titleLineHeight;
    for (int line = 0; line < titleCount; ++line)
        TextUTF8(top, TS1Size::S20, p.X + 14, p.Y + 10 + line * titleLineHeight,
            titleLines[size_t(line)], RGBA(255,216,96), RGBA(0,0,30,220));
    auto money = T.GetUTF8(128,10,"Net Worth") + ": " + original::UIString(Simoleons(int64_t(f->Budget) + f->NetWorth)) +
        "     " + T.GetUTF8(128,11,"Family Friends") + ": " + std::to_string(f->Friends);
    if (!ImportMode && _M->CurrentArea == Area::MagicTown) money += "    MagiCoins: " + std::to_string(f->MagiCoins);
    TextUTF8(top, TS1Size::S11, p.X + 16, p.Y + 38 + extraTitle, money, RGBA(170,210,255), RGBA(0,0,30,200));
    // Give each resident a readable card even when the lot needs several
    // lines of information. Member selection and biography scrolling are independent.
    LotInfo* lotForText = TargetLot >= 0 ? _M->Lot(TargetLot) : nullptr;
    const int lotTop = p.Bottom() - (lotForText ? 62 : 0);
    const int count = int(f->Members.size());
    const bool showLot = lotForText && _InfoMember >= count;
    if (!showLot && count) {
        _InfoMember = std::clamp(_InfoMember, 0, count-1);
        const auto& m = f->Members[size_t(_InfoMember)];
        const int x=p.X+18, y=p.Y+64+extraTitle, textX=x+42;
        const auto& face = _M->FamilyFace(m);
        top.StrokeRect(x-1,y-1,34,40,m.Female ? RGBA(240,120,170) : RGBA(90,160,255));
        if (face.Width > 0)
            top.BlitScaled(face.Px.data(), face.Width, face.Height, Rect(x,y,32,38), true);
        const auto name = original::PersonalLabelUTF8(m.FirstName,m.SourceLanguage,m.TextUTF8,m.TextAmbiguous);
        const auto number = std::to_string(_InfoMember+1) + "/" + std::to_string(count);
        const int textW = p.Right()-textX-18;
        const auto nameLines = WrapUTF8(TS1Size::S14, name, textW - 50);
        constexpr int nameLineHeight = 16;
        const int nameCount = std::min(2, int(nameLines.size()));
        for (int line = 0; line < nameCount; ++line)
            TextUTF8(top, TS1Size::S14, textX, y + line * nameLineHeight, nameLines[size_t(line)], col::Text);
        TextUTF8(top,TS1Size::S10,p.Right()-56,y+3,number,col::TextBlue);
        const auto bio = m.TextAmbiguous ? std::string{} : original::PersonalToUTF8(m.Bio,m.SourceLanguage,m.TextUTF8);
        const auto lines = WrapUTF8(TS1Size::S11,bio,textW);
        const int bioY=y+24+std::max(0,nameCount-1)*nameLineHeight, lineHeight=14;
        const int visible=std::max(1,(lotTop-bioY-12)/lineHeight);
        _BioLast=std::max(0,int(lines.size())-visible);
        _BioLine=std::clamp(_BioLine,0,_BioLast);
        for (int i=0; i<visible && _BioLine+i<int(lines.size()); ++i)
            TextUTF8(top,TS1Size::S11,textX,bioY+i*lineHeight,lines[size_t(_BioLine+i)],col::Text);
        if (_BioLast)
            TextUTF8(top,TS1Size::S9,p.Right()-56,lotTop-14,
                std::to_string(_BioLine+1) + "/" + std::to_string(_BioLast+1),col::TextBlue);
    }
    if (lotForText) {
        auto lot = lotForText;
        {
            auto lines = WrapUTF8(TS1Size::S10,original::UIString(_M->Rollover(*lotForText,f)),
                                  p.W-40-(lotForText->Thumb.Width>0?90:0));
            int ly = showLot ? p.Y+65+extraTitle : lotTop+5;
            const int visible = showLot ? std::max(1,(p.Bottom()-ly-10)/12) : 4;
            const auto first = showLot ? std::clamp(_BioLine, 0, std::max(0,int(lines.size())-visible)) : 0;
            if (showLot) {
                _BioLast=std::max(0,int(lines.size())-visible);
                _BioLine=first;
            }
            if (lot->Thumb.Width > 0) {
                Canvas small;
                float sc = std::min(80.0f / lot->Thumb.Width, 46.0f / lot->Thumb.Height);
                Resample(lot->Thumb, small, (int)(lot->Thumb.Width * sc), (int)(lot->Thumb.Height * sc));
                top.Blit(small.Px.data(), small.Width, small.Height, p.Right() - 14 - small.Width, p.Bottom() - 12 - small.Height, true);
            }
            for (int i = first; i < first+visible && i < int(lines.size()); ++i) {
                TextUTF8(top,TS1Size::S10,p.X+16,ly,lines[size_t(i)],i==0?col::TextGold:col::Text,RGBA(0,0,30,200));
                ly += 12;
            }
        }
    }
}

bool FamilyPicker::ButtonPos(const std::string& id, int& x, int& y) const {
    const std::array<std::string_view,4> ids{"member_prev","member_next","bio_prev","bio_next"};
    for (size_t i=0; i<ids.size(); ++i) if (id==ids[i] && _InfoControls[i].W) {
        const auto& r=_InfoControls[i]; x=r.X+r.W/2; y=r.Y+r.H/2; return true;
    }
    for (auto b : { &_Add, &_Delete, &_MoveIn, &_Cancel, &_Previous, &_Next }) {
        if (b->Id != id) continue;
        x = _OriginX + b->X + b->Width() / 2; y = _OriginY + b->Y + b->Height() / 2;
        return true;
    }
    return false;
}

bool FamilyPicker::RowPos(const std::string& name, int& x, int& y) {
    for (int i = 0; i < (int)_List.size(); i++) {
        if (_List[(size_t)i]->Name.find(name) == std::string::npos) continue;
        if (i < _Scroll) _Scroll = i;
        if (i >= _Scroll + Rows) _Scroll = i - Rows + 1;
        Rect r = RowRect(i);
        x = _OriginX + r.X + r.W / 2; y = _OriginY + r.Y + r.H / 2;
        return true;
    }
    return false;
}

}}
