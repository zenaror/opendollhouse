/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — the pie menu (FreeSims UI/Panels/UIPieMenu.cs): interactions whose names contain '/'
// become categories ("Ask/About Work"), items are laid out around a centre, picking a category descends,
// the centre goes back up (or closes at the root). Drawn modal on the 320x240 touch screen.
#pragma once
#include <string>
#include <vector>
#include <memory>
#include "app/Canvas.h"
#include "app/LotSession.h"
#include "app/Input.h"
#include "app/cas/CASSimPreview.h"

#ifndef __3DS__
#include "linux_pie_menu.hpp"
#include "app/ui/DesktopPieHeadMotion.h"
#endif

namespace FSO { namespace SimAntics { class VMAvatar; } }
namespace simapp {

class PieMenu {
public:
    enum class Result { None, Closed, Chosen, Navigated };

    void Open(const std::vector<PieChoice>& choices, const std::string& title, const Rect& area, int anchorX = -1, int anchorY = -1, bool titleUTF8 = false);
    void Close();
    bool IsOpen = false;
    bool Desktop = false;
    void SetHead(FSO::SimAntics::VMAvatar* sim);
    Result Input(const AppInput& input, PieChoice& out, double dtMs);
    Result Pointer(const AppInput& input, PieChoice& out, double dtMs = 1000. / 60.);
    Result CompactPointer(const AppInput& input, PieChoice& out);
    void CancelCompactPointer() { PointerCaptured = false; }

    /// Handles a tap at screen (x, y). On Result::Chosen, `out` is the chosen interaction.
    Result Tap(int x, int y, PieChoice& out);
    /// Button navigation: d-pad moves the highlight, A picks, B goes back/closes.
    Result Button(int dx, int dy, bool a, bool b, PieChoice& out);

    void Draw(Canvas& c, const Canvas* icon);

    /// Centre of the visible item whose label contains `text` (case-insensitive), for the host script.
    bool FindItem(const std::string& text, int& x, int& y) const;
    std::vector<std::string> VisibleLabels() const;
    std::string Title;

private:
    struct Node {
        std::string Name;
        bool Category = false;
        PieChoice Choice;
        Node* Parent = nullptr;
        std::vector<std::unique_ptr<Node>> Children;
        Node* Find(const std::string& n) { for (auto c=Children.rbegin();c!=Children.rend();++c) if ((*c)->Name == n) return c->get(); return nullptr; }
    };
    std::unique_ptr<Node> Root;
    Node* Current = nullptr;
    Rect Area;
    int CX = 0, CY = 0;
    std::vector<Rect> ItemRects;
    int Highlight = -1;
    int AnchorX=0,AnchorY=0,HeadX=0,HeadY=0,HeadTargetX=0,HeadTargetY=0;
    int Pressed=-1;
    bool PointerCaptured=false;
    Rect BackRect, PreviousRect, NextRect;
    size_t PageFirst=0,PageSize=0,PageSelection=0;
    std::unique_ptr<cas::CASSimPreview> Head;
    Canvas HeadFrame;
    std::array<int,2> LastHeadOffset{};
    std::array<int,2> CompactHeadOffset{};
    bool HeadFrameCurrent = false;
    bool HeadFrameVisible = false;
    bool DrawResidentHead(Canvas&, int x, int y, std::array<int,2> offset, bool compact);
    void AimCompactHead(const Rect& choice);
#ifndef __3DS__
    odh::BitmapImage PieArt;
    FSO::SimAntics::VMAvatar* OriginalHead=nullptr;
    original::DesktopPieHeadMotion HeadMotion;
    std::array<int,2> HeadRenderTarget{};
    odh::PieMenuLayout OriginalLayout{};
    odh::RasterFrame OriginalFrame{};
    odh_host::PieMenuPointer OriginalPointer;
    std::vector<odh_host::PieMenuCaption> OriginalCaptions;
#endif
    int HitDesktop(int x,int y) const;
    int HitCompact(int x, int y) const;
    void LayoutDesktop();
    void DrawDesktop(Canvas& canvas,const Canvas* residentIcon);
    void Layout();
    Result Activate(int index, PieChoice& out);
    Result Back();
};

}
