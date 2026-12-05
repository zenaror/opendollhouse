/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — FreeSims UI/Panels/UIBuyMode.cs: the buy mode panel — catalogue sorted by function (Seating,
// Surfaces, Decorative, Electronics, Appliances, Plumbing, Lighting, Miscellaneous) or by room (Living Room, Dining
// Room, Bedroom, Study, Kitchen, Bathroom, Outside, Miscellaneous) with TS1's sub-sort buttons, pages of
// catalogue thumbnails (UICatalog / UICatalogItem), and the object holder for placing, moving and selling.
// ADDED(sims): picking an item switches the panel to a touch view of the lot (drag the stylus to move the
// ghost, tap it again or press the check button to buy, rotate buttons), the query panel (name, price,
// description, motive ratings) goes to the top screen next to the ghost; the hand tool picks objects up from the
// touch view or with the cursor + A.
#pragma once
#include "app/front/CompactText.h"
#include <array>
#include <optional>
#include <string>
#include <vector>
#include "app/ui/UIModePanel.h"
#include "app/buy/UICatalog.h"
#include "world/model/Direction.h"

namespace simapp {

class UIBuyMode : public UIModePanel {
public:
    explicit UIBuyMode(LotScreen* owner);
    void Activate() override;
    void Deactivate() override;
    void Draw(Canvas& c, const Rect& area) override;
    bool Tap(const std::string& id) override;
    void PointerUpdate() override;
    void DrawTop(Canvas& top) override;
    bool Buttons(const AppInput& in) override;
    bool ViewDragScrolls() const override;
    std::string CursorArt() const override;

    bool RoomCategories = false;
    int Category = -1;   // -1 closed, 0..4 public, 0..7 residential
    int Subsort = -1;    // Public/desktop filter index 0..7; compact residential -1 all, 0..4 a sub-sort.
    void ResetDesktopPages() { _DesktopPages = {}; }
    int Page = 0;
    bool HandView = false;

    /// Selects catalogue entry `index` of the current list (C# Catalog_OnSelectionChange): starts holding it.
    bool Select(int index);
    /// Draws a page of catalogue items (C# UICatalog.SetPage + UICatalogItem), hit ids "<prefix><index>".
    /// Returns the number of pages.
    // budget==-1 is presentation without a family purse; selection uses CanAfford.
    static int DrawCatalogPage(LotScreen* L, Canvas& c, const Rect& r, const std::vector<const UICatalogElement*>& items,
                               int page, int selected, const std::string& prefix, int budget);
    static int DesktopPageSize(const Rect& grid);
    static int CompactPageSize(const Rect& grid);
    /// The holding toolbar shared with build mode (rotate, place, sell/cancel) + item info.
    static bool DrawDesktopHeldSalePanel(LotScreen* L, Canvas& c, const Rect& panel, bool build);
    static void DrawHoldToolbar(LotScreen* L, Canvas& c, const Rect& r, bool canPlace);
    /// TS1-style query panel on the top screen (name, price, description, ratings).
    static void DrawQueryPanel(LotScreen* L, Canvas& top, const UICatalogElement* e, int price, bool sell, bool unaffordable = false);
    void BeginCompactQueryFrame() { _CompactQueryDrawn = false; }
    bool ScrollCompactQuery(const AppInput& input);

    std::vector<const UICatalogElement*> Current;
    int Selection = -1;
    bool DesktopQueryVisible = false;
    bool DesktopQueryUnaffordable = false;
    const UICatalogElement* DesktopQueryItem = nullptr;
    Rect DesktopQueryRect;
    static std::array<Rect, 2> DrawDesktopPages(LotScreen* L, Canvas& c, const Rect& grid, int page, int pages);

private:
    Canvas _CompactQueryPicture;
    const UICatalogElement* _CompactQueryItem = nullptr;
    bool _CompactQueryDrawn = false, _CompactQuerySale = false;
    int _CompactQueryPage = 0, _CompactQueryLastPage = 0;
    int _CompactQueryTextWidth = 0, _CompactQueryDescriptionLines = 0;
    uint8_t _CompactQueryLanguage = 0;
    std::vector<front::UTF8Line> _CompactQueryLines;
    Rect _GridRect;
    int _Pages = 1;
    // touch placement: second tap on the ghost's tile buys
    int _LastTileX = -9999, _LastTileY = -9999;
    bool _TapPlaceArmed = false;
    bool _DesktopPressStarted = false;
    uint16_t _PublicFunctions = 0;
    uint8_t _ResidentialSubfilters = 0;
    std::array<std::array<int, 8>, 8> _DesktopPages{};
    struct DesktopPickupPress {
        int X, Y;
        bool Rotating = false;
    };
    std::optional<DesktopPickupPress> _DesktopPickupPress;
    uint32_t _PlacementDirectionGUID = 0;
    FSO::LotView::Model::Direction _PlacementDirection = FSO::LotView::Model::Direction::WEST;
    bool SelectItem(const UICatalogElement* item, int index, bool describe);
    void Refresh(bool keepPreview = false);
};

}
