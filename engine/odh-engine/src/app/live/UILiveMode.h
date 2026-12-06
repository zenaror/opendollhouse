/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — FreeSims UI/Panels/UILiveMode.cs: the live mode panel — family portraits (UIPersonGrid),
// speed controls, the interaction queue (UIInteractionQueue: tap an icon to cancel, the red cross is
// Other\QueueCancel.bmp) and the sub-panels TS1 has behind its live mode buttons (Live.iff STR# 134 "ModeTips"):
// Mood (UIMotiveDisplay), Job (career, salary, hours, performance + the six skills), Personality (five traits,
// ten points each), Relationships (faces with daily / lifetime bars), House (size, rooms, value).
// ADDED(sims): the lot is on the top screen, so the panel keeps a scaled touch view of it for picking with
// the stylus; tapping the open sub-panel's button again enlarges the sub-panel over the touch view.
#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <vector>
#include "app/ui/UIModePanel.h"
#include "app/live/UIMotiveDisplay.h"
#include "live_panel_fields.hpp"
#include "app/ui/LiveInventorySort.h"
#include "app/ui/DesktopCursorRefresh.h"
#ifndef __3DS__
#include "app/ui/DesktopExpansionPanels.h"
#include "app/ui/DesktopLivePanels.h"
#endif

namespace FSO { namespace SimAntics { class VMAvatar; } }

namespace simapp {

class UILiveMode : public UIModePanel {
public:
    enum class Tab { Mood = 0, Job = 1, Personality = 2, Relationships = 3, House = 4, Inventory = 5, Interests = 6 }; // TS1(sims): Inventory (Hot Date+)
    explicit UILiveMode(LotScreen* owner);
    void Activate() override;
    void Draw(Canvas& c, const Rect& area) override;
    bool Tap(const std::string& id) override;
    void PointerUpdate() override;
    bool Buttons(const AppInput& in) override;
    std::string CursorArt() const override;

    Tab CurrentTab = Tab::Mood;
    static Rect TouchArea(const Rect& panel) { return {panel.X + 1, panel.Y + 33, 225, 134}; }
    bool Expanded = false;
    UIMotiveDisplay Motives;

private:
    friend class LotScreen;
    static constexpr int CompactQueueSlots = 9; // One active action and eight waiting.
    std::vector<uint16_t> _QueueUIDs;
    int _QueueOwner = 0;
    std::optional<uint16_t> _CompactQueueInspection;
    int _CompactQueueOwner = 0;
    int _RelScroll = 0;
    int _InterestScroll = 0;
    int _CompactInterestTopic = -1;
    std::optional<bool> _CompactRelationshipStars;
    std::optional<odh_host::LiveHouseInfo> _HouseSnapshot;
    double _HouseSnapshotAt = -1;
    std::optional<uint64_t> _CareerAlertSince;
    enum class CompactDetailKind : int16_t {
        Other, Inventory = 1, Need = 2, Relationship = 9, Career = 11, Skill = 13, Trait = 15, Fame
    };
    std::string _CompactDetailTitle, _CompactDetailBody;
    std::array<Canvas, 2> _CompactDetailArt;
    int _CompactDetailScroll = 0;
    CompactDetailKind _CompactDetailKind = CompactDetailKind::Other;
    bool _CompactDetailDrawn = false;
    static bool IsCompactTutorialDetailEvent(int16_t event);
    bool CompactTutorialDetailVisible(int16_t event) const;
    bool OpenCompactDetail(const std::string& id);
    struct CareerSelection {
        int16_t actor, neighbor, job, level;
        bool gender;
        bool operator==(const CareerSelection& other) const;
    };
    struct FameSelection {
        int16_t actor, neighbor, rank;
        std::optional<int32_t> friends;
    };
    std::optional<CareerSelection> _CompactCareer;
    std::optional<FameSelection> _CompactFame;
    static CareerSelection CareerSource(FSO::SimAntics::VMAvatar& sim);
    bool RefreshCompactFame(FSO::SimAntics::VMAvatar& sim, bool continuing = false);
    void ReconcileCompactWorkDetail(FSO::SimAntics::VMAvatar* sim);
    void DrawCompactDetail(Canvas& c, const Rect& r);
    odh_host::LiveRelationshipFilter _RelationshipFilter=odh_host::LiveRelationshipFilter::all;
    int _MotiveSim = -1;
    int16_t _MotiveActor = 0;
    void UpdateMotiveDisplay();
    std::string _CursorArt = "Shared/cursors/LiveNothing.cur";
    void UpdateLiveCursor(); // Only called when Live owns the displayed cursor.
    original::DesktopCursorRefresh _CursorRefresh;
    original::DesktopCursorPickIdentity _CursorPick;
    bool _CursorTargetAvailable = false;
    void DrawPortraits(Canvas& c, const Rect& r);
    void DrawSpeed(Canvas& c, const Rect& r);
    void DrawQueue(Canvas& c, const Rect& r, FSO::SimAntics::VMAvatar* sim);
    void DrawTabs(Canvas& c, const Rect& r);
    void DrawMood(Canvas& c, const Rect& r, FSO::SimAntics::VMAvatar* sim);
    void DrawJob(Canvas& c, const Rect& r, FSO::SimAntics::VMAvatar* sim);
    void DrawPersonality(Canvas& c, const Rect& r, FSO::SimAntics::VMAvatar* sim);
    void DrawRelationships(Canvas& c, const Rect& r, FSO::SimAntics::VMAvatar* sim);
    void DrawInterests(Canvas& c, const Rect& r, FSO::SimAntics::VMAvatar* sim);
    void DrawHouse(Canvas& c, const Rect& r);
    void DrawInventory(Canvas& c, const Rect& r, FSO::SimAntics::VMAvatar* sim);
    bool ReconcileCompactInventory(FSO::SimAntics::VMAvatar* sim);
    int _InvSort = 0, _InvScroll = 0;
    std::optional<int16_t> _InventoryNeighbor;
    std::vector<original::InventoryCellRecord> _InventorySource;
    std::map<uint32_t, Canvas> _CompactInventoryIcons;
    const Canvas* CompactInventoryIcon(uint32_t guid);
#ifndef __3DS__
    original::DesktopInventorySelection _DesktopInventory;
    original::DesktopFameSelection _DesktopFame;
    original::DesktopCareerState _DesktopCareer;
#endif
    void DrawPips(Canvas& c, int x, int y, int value1000, int pipW, int pipH, uint32_t on, uint32_t off);
};

}
