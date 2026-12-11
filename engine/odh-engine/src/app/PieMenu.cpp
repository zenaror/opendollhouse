/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
#include "app/PieMenu.h"
#include "app/Font.h"
#include "app/front/CompactText.h"
#include "app/ui/OriginalDialogText.h"
#include "app/Theme.h"
#include "app/front/ResGraphics.h"
#include "app/front/TS1Font.h"
#include "simantics/entities/VMAvatar.h"
#ifndef __3DS__
#include "linux_pie_menu.hpp"
#include "app/ui/OriginalPresentation.h"
#include "app/ui/OriginalPiePresentation.h"
#include "app/ui/OriginalTextEncoding.h"
#include "app/ui/OriginalPCUI.h"
#endif
#include <cmath>
#include <algorithm>
#include <cctype>

namespace simapp {

static const int CENTER_R = 17;
static constexpr int CompactChoiceSlop = 2;
enum PieHit { PieOutside = -1, PieCenter = -2, PiePrevious = -3, PieNext = -4, PieInvalid = -5 };

void PieMenu::Close() {
    IsOpen = false;
    PointerCaptured = false;
    Root.reset();
    Current = nullptr;
    Head.reset();
    HeadFrameCurrent = false;
#ifndef __3DS__
    OriginalHead = nullptr;
#endif
}

void PieMenu::Open(const std::vector<PieChoice>& pie, const std::string& title, const Rect& area, int anchorX, int anchorY, bool titleUTF8) {
    Root.reset(new Node());
    Root->Category = true;
    // UIPieMenu constructor: split names on '/', build the category tree (C# Dictionary keeps insertion order)
    for (auto& item : pie) {
        std::vector<std::string> depth;
        const auto name = original::DialogStringUTF8(item.Name, item.NameUTF8);
        size_t p = 0;
        while (true) {
            size_t e = name.find('/', p);
            if (e == std::string::npos) { depth.push_back(name.substr(p)); break; }
            depth.push_back(name.substr(p, e - p));
            p = e + 1;
        }
        Node* category = Root.get();
        for (size_t j = 0; j + 1 < depth.size(); j++) {
            Node* next = category->Find(depth[j]);
            if (next == nullptr) {
                std::unique_ptr<Node> n(new Node());
                n->Category = true; n->Name = depth[j]; n->Parent = category;
                next = n.get();
                category->Children.push_back(std::move(n));
            }
            next->Category=true;
            category = next;
        }
        {
            std::unique_ptr<Node> n(new Node());
            n->Name = depth.back(); n->Choice = item; n->Parent = category;
            category->Children.push_back(std::move(n));
        }
    }
    Current = Root.get();
    Title = original::DialogStringUTF8(title, titleUTF8);
    Area = area;
    IsOpen = true;
    Highlight = -1;
    CompactHeadOffset = {};
    PageSelection=0; Pressed=-1; PointerCaptured=false;
#ifndef __3DS__
    OriginalPointer.reset();OriginalCaptions.clear();
#endif
    AnchorX=anchorX>=0?anchorX:area.X+area.W/2;
    AnchorY=anchorY>=0?anchorY:area.Y+area.H/2;
#ifndef __3DS__
    if (Desktop) {
        Canvas disc;
        front::ResGraphics::Get().Load("CPanel/PieFace1.bmp", disc);
        PieArt = original::Bitmap(disc);
    }
#endif
    Layout();
#ifndef __3DS__
    HeadMotion.Reset();HeadRenderTarget={HeadX,HeadY};
#endif
}

void PieMenu::Layout() {
    if(Desktop) { LayoutDesktop(); return; }
    ItemRects.clear();
    PreviousRect = NextRect = {};
    CX = Area.X + Area.W / 2;
    CY = Area.Y + Area.H / 2 + 6;
    int n = (int)Current->Children.size();
    PageFirst = PageSize = 0;
    if (n == 0) return;
    const int h = 19;
    if (n <= 10) {
        // radial: items on an ellipse around the centre, first item at the top (TS1 / UIPieMenu.RenderMenu)
        float rx = (n <= 4) ? 70.0f : (n <= 6 ? 92.0f : 100.0f), ry = (n <= 4) ? 50.0f : 74.0f;
        if (n <= 2) ry = 40.0f;
        for (int i = 0; i < n; i++) {
            float ang = -1.5707963f + 6.2831853f * i / n;
            int px = CX + (int)std::lround(std::cos(ang) * rx);
            int py = CY + (int)std::lround(std::sin(ang) * ry);
            auto& node = Current->Children[(size_t)i];
            std::string label = node->Name + (node->Category ? " >" : "");
            int w = std::min(150, front::TextWidthUTF8(front::TS1Size::S10, label) + 14);
            int x = px - w / 2;
            // items on the left/right side hang away from the centre
            float c = std::cos(ang);
            if (c > 0.2f) x = px - 12;
            else if (c < -0.2f) x = px - w + 12;
            x = std::max(Area.X + 2, std::min(Area.Right() - w - 2, x));
            int y = std::max(Area.Y + 18, std::min(Area.Bottom() - h - 2, py - h / 2));
            const Rect rect(x, y, w, h);
            // Keep the visual labels and their touch margins disjoint.
            const int gap = 2 * CompactChoiceSlop;
            if (std::any_of(ItemRects.begin(), ItemRects.end(), [&](const Rect& other) {
                return rect.X < other.Right() + gap && other.X < rect.Right() + gap &&
                       rect.Y < other.Bottom() + gap && other.Y < rect.Bottom() + gap;
            })) break;
            ItemRects.push_back(rect);
        }
        if (ItemRects.size() == size_t(n)) {
            PageSize = n;
            return;
        }
        ItemRects.clear();
    }
    // Keep the central portrait and leave full-height targets on every page.
    constexpr int rows = 4, step = 30;
    PageSize = std::min(n, 2 * rows);
    PageFirst = PageSelection / PageSize * PageSize;
    const int width = (Area.W - 78) / 2;
    for (size_t i = 0; i < std::min(PageSize, size_t(n) - PageFirst); ++i) {
        const int x = i < rows ? Area.X + 4 : Area.Right() - width - 4;
        ItemRects.emplace_back(x, CY - (rows * step) / 2 + int(i % rows) * step, width, 24);
    }
    if (PageFirst) PreviousRect = Rect(CX - 72, Area.Bottom() - 32, 38, 24);
    if (PageFirst + PageSize < size_t(n)) NextRect = Rect(CX + 34, Area.Bottom() - 32, 38, 24);
}

PieMenu::Result PieMenu::Back() {
    if (Current != nullptr && Current->Parent != nullptr) {
        Current = Current->Parent;
        Highlight = -1; PageSelection=0; Pressed=PieInvalid;
        Layout();
        return Result::Navigated;
    }
    Close();
    return Result::Closed;
}

PieMenu::Result PieMenu::Activate(int index, PieChoice& out) {
    if (index < 0 || index >= (int)Current->Children.size()) return Result::None;
    Node* node = Current->Children[(size_t)index].get();
    if (node->Category) {
        Current = node;
        Highlight = -1; PageSelection=0; Pressed=PieInvalid;
        Layout();
        return Result::Navigated;
    }
    out = node->Choice;
    Close();
    return Result::Chosen;
}

int PieMenu::HitCompact(int x, int y) const {
    if (PreviousRect.W && PreviousRect.Contains(x, y)) return PiePrevious;
    if (NextRect.W && NextRect.Contains(x, y)) return PieNext;
    for (size_t i = 0; i < ItemRects.size(); ++i) {
        const auto& r = ItemRects[i];
        if (Rect(r.X - CompactChoiceSlop, r.Y - CompactChoiceSlop,
                 r.W + 2 * CompactChoiceSlop, r.H + 2 * CompactChoiceSlop).Contains(x, y)) return int(i);
    }
    const int dx = x - CX, dy = y - CY;
    return dx * dx + dy * dy <= (CENTER_R + 4) * (CENTER_R + 4) ? PieCenter : PieOutside;
}

PieMenu::Result PieMenu::Input(const AppInput& input, PieChoice& out, double dtMs) {
    // Keep the current touch target available even if release clears capture.
    const bool compactTouch = !Desktop && !input.PointerCancelled &&
        (PointerCaptured || input.TouchDown) && (input.Touching || input.TouchDown || input.TouchUp);
    const auto pointerResult = Desktop ? Pointer(input, out, dtMs) : CompactPointer(input, out);
    if (pointerResult != Result::None) return pointerResult;

    const bool confirm = (input.Down & BTN_A) != 0;
    const bool back = (input.Down & BTN_B) != 0;
    if (compactTouch && confirm && !back) {
        if (HitCompact(input.TouchX, input.TouchY) < 0) return Result::None;
        return Tap(input.TouchX, input.TouchY, out);
    }
    const int dx = int(bool(input.Down & BTN_RIGHT)) - int(bool(input.Down & BTN_LEFT));
    const int dy = int(bool(input.Down & BTN_DOWN)) - int(bool(input.Down & BTN_UP));
    return Button(dx, dy, confirm, back, out);
}

PieMenu::Result PieMenu::CompactPointer(const AppInput& input, PieChoice& out) {
    if (!IsOpen || Desktop) return Result::None;
    if (input.PointerCancelled) {
        PointerCaptured = false;
        return Result::None;
    }
    if (input.TouchDown) {
        PointerCaptured = true;
        Pressed = HitCompact(input.TouchX, input.TouchY);
    }
    if (!input.TouchUp || !PointerCaptured) return Result::None;
    PointerCaptured = false;
    const int released = HitCompact(input.TouchX, input.TouchY);
    if (released == Pressed) return Tap(input.TouchX, input.TouchY, out);
    return Result::None;
}

PieMenu::Result PieMenu::Tap(int x, int y, PieChoice& out) {
    if (!IsOpen) return Result::None;
    if(Desktop) {
        int hit=HitDesktop(x,y);
        if(hit>=0) return Activate(hit,out);
        if(hit==-2) return Back();
        if(hit==-3 || hit==-4) {
            PageSelection=hit==-3?PageFirst-PageSize:PageFirst+PageSize;
            Highlight=-1; Pressed=-1; Layout(); return Result::Navigated;
        }
        Close(); return Result::Closed;
    }
    const int hit = HitCompact(x, y);
    if (hit == PiePrevious || hit == PieNext) {
        PageSelection = hit == PiePrevious ? PageFirst - PageSize : PageFirst + PageSize;
        Highlight = -1;
        Pressed = PieInvalid;
        Layout();
        return Result::Navigated;
    }
    if (hit >= 0) {
        if (Current == Root.get()) AimCompactHead(ItemRects[size_t(hit)]);
        return Activate(int(PageFirst) + hit, out);
    }
    if (hit == PieCenter) return Back();
    // tap anywhere else closes (UILotControl: a click while the pie is open removes it)
    Close();
    return Result::Closed;
}

PieMenu::Result PieMenu::Button(int dx, int dy, bool a, bool b, PieChoice& out) {
    if (!IsOpen) return Result::None;
    const int n = Desktop ? int(ItemRects.size()) : int(Current->Children.size());
    if (b) return Back();
    if (a) return (Highlight >= 0) ? Activate(Highlight, out) : Result::None;
    if ((dx != 0 || dy != 0) && n > 0) {
        if (Highlight < 0) Highlight = 0;
        else Highlight = (Highlight + (dx + dy > 0 ? 1 : n - 1)) % n;
        if(Desktop) {
            PageSelection=size_t(Highlight); Layout();
            if(Current==Root.get() && Highlight<int(ItemRects.size())) {
                auto r=ItemRects[Highlight]; HeadTargetX=r.X+r.W/2; HeadTargetY=r.Y+r.H/2;
            }
        } else {
            const auto oldPage = PageFirst;
            PageSelection = size_t(Highlight);
            Layout();
            // Row coordinates are reused on the next page. Keep the contact
            // for an explicit confirm, but do not accept its old release.
            if (PageFirst != oldPage) Pressed = PieInvalid;
            if (Current == Root.get()) AimCompactHead(ItemRects[PageSelection - PageFirst]);
        }
    }
    return Result::None;
}

void PieMenu::Draw(Canvas& c, const Canvas* icon) {
    if (!IsOpen) return;
    if(Desktop) { DrawDesktop(c,icon); return; }
    c.Dim(Area.X, Area.Y, Area.W, Area.H, 110);
    using namespace front;
    // title
    if (!Title.empty()) {
        std::string t = FitUTF8(TS1Size::S11, Title, Area.W - 14);
        int w = TextWidthUTF8(TS1Size::S11, t);
        c.FillRoundRect(Area.X + (Area.W - w) / 2 - 6, Area.Y + 1, w + 12, 16, 6, theme::PanelDark);
        TextCenteredUTF8(c, TS1Size::S11, Rect(Area.X, Area.Y + 1, Area.W, 16), t, theme::TextBright);
    }
    // spokes + centre (the C# pie draws the Sim's head in the middle)
    if (CX > 0) {
        for (auto& r : ItemRects) c.Line(CX, CY, r.X + r.W / 2, r.Y + r.H / 2, RGBA(150, 190, 220, 110));
        c.FillCircle(CX, CY, CENTER_R, theme::PieCentre);
        c.StrokeCircle(CX, CY, CENTER_R, theme::PieEdge);
        if (!DrawResidentHead(c, CX, CY, CompactHeadOffset, true)) {
            if (icon != nullptr && icon->Width > 0) {
                Rect ir(CX - 13, CY - 13, 26, 26);
                c.BlitScaled(icon->Px.data(), icon->Width, icon->Height, ir, true);
            } else if (Current != nullptr && Current->Parent != nullptr) {
                DrawTextCentered(c, FontId::Bold, Rect(CX - CENTER_R, CY - CENTER_R, CENTER_R * 2, CENTER_R * 2), "<", theme::TextBright);
            } else {
                c.FillTriangle(CX - 6, CY, CX + 6, CY, CX, CY - 11, theme::Plumbob);
                c.FillTriangle(CX - 6, CY, CX + 6, CY, CX, CY + 11, theme::PlumbobDark);
            }
        }
    }
    for (size_t i = 0; i < ItemRects.size(); i++) {
        auto& r = ItemRects[i];
        const size_t index = PageFirst + i;
        auto& node = Current->Children[index];
        bool hl = int(index) == Highlight;
        c.FillRoundRect(r, 7, hl ? theme::PieItemHi : theme::PieItem);
        c.StrokeRoundRect(r.X, r.Y, r.W, r.H, 7, theme::PieEdge);
        std::string label = node->Name + (node->Category ? " >" : "");
        label = FitUTF8(TS1Size::S10, label, r.W - 8);
        TextCenteredUTF8(c, TS1Size::S10, r, label, hl ? theme::PieTextHi : theme::PieText);
    }
    if (PreviousRect.W || NextRect.W) {
        const auto arrow = [&](Rect r, const char* label) {
            if (!r.W) return;
            c.FillRoundRect(r, 6, theme::PieItem);
            c.StrokeRoundRect(r.X, r.Y, r.W, r.H, 6, theme::PieEdge);
            TextCenteredUTF8(c, TS1Size::S10, r, label, theme::PieText);
        };
        arrow(PreviousRect, "<");
        arrow(NextRect, ">");
        const auto position = std::to_string(PageFirst / PageSize + 1) + "/" +
                              std::to_string((Current->Children.size() + PageSize - 1) / PageSize);
        TextCenteredUTF8(c, TS1Size::S10, Rect(CX - 30, Area.Bottom() - 32, 60, 24), position, theme::PieText);
    }
}

static std::string Lower(const std::string& s) {
    std::string r = s;
    for (auto& ch : r) ch = (char)std::tolower((unsigned char)ch);
    return r;
}

bool PieMenu::FindItem(const std::string& text, int& x, int& y) const {
    if (!IsOpen || Current == nullptr) return false;
    std::string t = Lower(text);
    const auto first = Desktop ? size_t(0) : PageFirst;
    for (size_t i = 0; i < ItemRects.size(); i++) {
        if (ItemRects[i].W>0 && Lower(Current->Children[first + i]->Name).find(t) != std::string::npos) {
            x = ItemRects[i].X + ItemRects[i].W / 2; y = ItemRects[i].Y + ItemRects[i].H / 2;
            return true;
        }
    }
    return false;
}

std::vector<std::string> PieMenu::VisibleLabels() const {
    std::vector<std::string> r;
    if (!IsOpen || Current == nullptr) return r;
    const auto first = Desktop ? size_t(0) : PageFirst;
    const auto last = Desktop ? Current->Children.size() : first + ItemRects.size();
    for (size_t i = first; i < last; ++i) {
        const auto& n = Current->Children[i];
        r.push_back(n->Name + (n->Category ? "/..." : ""));
    }
    return r;
}


void PieMenu::SetHead(FSO::SimAntics::VMAvatar* sim) {
    Head.reset();
    HeadFrameCurrent = false;
#if !defined(__3DS__) && !defined(__vita__) && !defined(__SWITCH__) && !defined(__ANDROID__)
    if (Desktop) { OriginalHead = sim; return; }
#endif
    if (!sim || !sim->Avatar) return;
    Head = std::make_unique<cas::CASSimPreview>();
    Head->SetResidentHead(*sim->Avatar, sim->IsPet());
}

void PieMenu::AimCompactHead(const Rect& choice) {
    CompactHeadOffset = {2 * (CX - choice.X - choice.W/2), 2 * (CY - choice.Y - choice.H/2)};
}

bool PieMenu::DrawResidentHead(Canvas& target, int x, int y, std::array<int,2> offset, bool compact) {
    if (!Head || !Head->Valid()) return false;
    const int size = compact ? 44 : 200;
    if (!HeadFrameCurrent || LastHeadOffset != offset || HeadFrame.Width != size) {
        if (HeadFrame.Width != size) HeadFrame.Resize(size, size);
        std::fill(HeadFrame.Px.begin(), HeadFrame.Px.end(), 0);
        HeadFrameVisible = Head->DrawPieHead(HeadFrame, size/2, size/2,
            std::atan(offset[0] / 100.f), std::atan(offset[1] / 100.f), compact ? 0.62f : 1.f);
        LastHeadOffset = offset;
        HeadFrameCurrent = true;
    }
    if (HeadFrameVisible)
        target.Blit(HeadFrame.Px.data(), size, size, x - size/2, y - size/2, true);
    return HeadFrameVisible;
}

#ifdef __3DS__
void PieMenu::LayoutDesktop() { Desktop=false; Layout(); }
void PieMenu::DrawDesktop(Canvas& c,const Canvas* icon) { Desktop=false; Draw(c,icon); }
int PieMenu::HitDesktop(int,int) const { return -1; }
PieMenu::Result PieMenu::Pointer(const AppInput&,PieChoice&,double) { return Result::None; }
#else
void PieMenu::LayoutDesktop() {
    ItemRects.clear(); BackRect=PreviousRect=NextRect=Rect();
    if(!Current || Current->Children.empty()) return;
    using namespace front;
    std::vector<Node*> levels;
    for(Node* node=Current;node;node=node->Parent) levels.push_back(node);
    std::reverse(levels.begin(),levels.end());
    std::vector<std::vector<odh_host::PieMenuCaption>> captions;
    std::vector<size_t> path;
    for(size_t depth=0;depth<levels.size();++depth) {
        captions.emplace_back();
        for(const auto& child:levels[depth]->Children)captions.back().push_back({child->Name,original::TextLanguage()});
        if(depth+1<levels.size())for(size_t i=0;i<levels[depth]->Children.size();++i)
            if(levels[depth]->Children[i].get()==levels[depth+1]){path.push_back(i);break;}
    }
    PageSelection=std::min(PageSelection,Current->Children.size()-1);
    auto branch=odh_host::layout_linux_pie_menu_branch(Area.W,Area.H,
        {AnchorX-Area.X,AnchorY-Area.Y},captions,path,PageSelection);
    if(!branch)return;
    OriginalCaptions=captions.back();
    OriginalLayout=branch->layout;
    auto translate=[&](odh::PieMenuRect& r){if(r.width>0){r.x+=Area.X;r.y+=Area.Y;}};
    for(auto& r:OriginalLayout.items)translate(r);
    if(OriginalLayout.back_button)translate(*OriginalLayout.back_button);
    if(OriginalLayout.previous_page)translate(*OriginalLayout.previous_page);
    if(OriginalLayout.next_page)translate(*OriginalLayout.next_page);
    OriginalLayout.center[0]+=Area.X;OriginalLayout.center[1]+=Area.Y;
    HeadX=branch->head_center[0]+Area.X;HeadY=branch->head_center[1]+Area.Y;
    const auto target=branch->head_target.value_or(branch->head_center);
    HeadTargetX=target[0]+Area.X;HeadTargetY=target[1]+Area.Y;
    auto* layout=&branch->layout;
    auto rect=[&](const odh::PieMenuRect& r) { return Rect(r.x+Area.X,r.y+Area.Y,r.width,r.height); };
    for(const auto& r:layout->items) ItemRects.push_back(rect(r));
    if(layout->back_button) BackRect=rect(*layout->back_button);
    if(layout->previous_page) PreviousRect=rect(*layout->previous_page);
    if(layout->next_page) NextRect=rect(*layout->next_page);
    CX=layout->center[0]+Area.X; CY=layout->center[1]+Area.Y;
    PageFirst=layout->page_first; PageSize=layout->page_size;
}

int PieMenu::HitDesktop(int x,int y) const {
    for(size_t i=0;i<ItemRects.size();++i) if(ItemRects[i].W>0 && ItemRects[i].Contains(x,y)) return int(i);
    if(BackRect.W && BackRect.Contains(x,y)) return -2;
    if(PreviousRect.W && PreviousRect.Contains(x,y)) return -3;
    if(NextRect.W && NextRect.Contains(x,y)) return -4;
    return -1;
}
PieMenu::Result PieMenu::Pointer(const AppInput& input,PieChoice& out,double dtMs) {
    if(!Desktop || !IsOpen) return Result::None;
    if(input.MouseRightDown) { Close(); return Result::Closed; }
    // The click which opened this menu belongs to the lot underneath it.
    // Only a new press received by the open menu can dismiss it on release.
    if(input.TouchDown)PointerCaptured=true;
    const bool releasedCapture=input.TouchUp&&PointerCaptured;
    if(input.TouchUp)PointerCaptured=false;
    std::vector<odh_host::WindowPointerEvent> events;
    if(input.TouchDown)events.push_back({odh_host::WindowPointerKind::press,input.TouchX,input.TouchY});
    events.push_back({odh_host::WindowPointerKind::motion,input.TouchX,input.TouchY});
    if(input.TouchUp)events.push_back({odh_host::WindowPointerKind::release,input.TouchX,input.TouchY});
    size_t selected=PageSelection;
    auto result=OriginalPointer.process(OriginalLayout,events,input.PointerCancelled,selected);
    Highlight=OriginalPointer.hover_target()?int(selected):-1;
    if(input.PointerCancelled){PointerCaptured=false;return Result::None;}
    if(Current==Root.get()) {
        auto target=OriginalPointer.hover_target();
        HeadTargetX=target?(*target)[0]:HeadX;HeadTargetY=target?(*target)[1]:HeadY;
    }
    HeadRenderTarget=HeadMotion.Update({HeadX,HeadY},{HeadTargetX,HeadTargetY},dtMs);
    if(result.activated)return Tap((*result.activated)[0],(*result.activated)[1],out);
    if(releasedCapture && !result.consumed && HitDesktop(input.TouchX,input.TouchY)==-1){Close();return Result::Closed;}
    return Result::None;
}

void PieMenu::DrawDesktop(Canvas& c,[[maybe_unused]] const Canvas* residentIcon) {
    if(OriginalCaptions.empty())return;
    std::optional<odh_host::PieMenuCaption> parent;
    if(Current && Current->Parent)parent=odh_host::PieMenuCaption{Current->Name,original::TextLanguage()};
    const size_t selected=Highlight>=0?size_t(Highlight):std::min(PageSelection,OriginalCaptions.size()-1);
    original::DrawDesktopPie(c,OriginalFrame,OriginalLayout,{HeadX,HeadY},OriginalCaptions,selected,parent,
        PieArt.width==201 && PieArt.height==201?&PieArt:nullptr,OriginalPointer.pressed(),Highlight>=0,
        [&](Canvas& target){
#if defined(__vita__) || defined(__SWITCH__) || defined(__ANDROID__)
            if (DrawResidentHead(target, HeadX, HeadY, {HeadX-HeadRenderTarget[0], HeadY-HeadRenderTarget[1]}, false))
                return;
            if(residentIcon && residentIcon->Width>0 && residentIcon->Height>0)
                target.Blit(residentIcon->Px.data(),residentIcon->Width,residentIcon->Height,
                            HeadX-residentIcon->Width/2,HeadY-residentIcon->Height/2,true);
#else
            if (OriginalHead)
                OriginalPCUI::Get().DrawPieHead(target, OriginalHead, {HeadX, HeadY}, HeadRenderTarget);
#endif
    });
}

#endif

}
