/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — the extra game strings the live/buy/build panels use, read from the game's own files:
// GameData/UIText.iff (STR# 133 RegularModeStrs, 134?, 137 PlacementErrs, 138 VCtlTips, 139 BldTips,
// 145 optionstrs, 147 roofpanelstrs, 150 BuyModeCatalogSortTips, 159 ObjectTTs, 160 CatalogRatings, 200-207 Function Sub Sorts,
// 210 Function Sub Sort Extra Strings) and GameData/Live.iff (STR# 130 Motives, 131 Personality,
// 132 Relationships, 133 HouseSubpanelLabels, 134 ModeTips, 136 JobSubpanelLabels, 137 JobSubpanelPopupText).
// TS1(sims): FreeSims reads TSO's .cst string tables (GameFacade.Strings.GetString("137", ...)); these are
// the TS1 equivalents. English fallbacks keep the UI readable without the files.
#pragma once
#include <map>
#include <string>

namespace simapp {

class GameText {
public:
    static GameText& Get();
    void Load(const std::string& gameDataDir);
    /// UIText.iff string (raw, hotkey suffix stripped when strip = true).
    std::string UI(int table, int index, const char* fallback, bool strip = true) const;
    /// Live.iff string.
    std::string Live(int table, int index, const char* fallback) const;
    std::string UIUTF8(int table, int index, const char* fallback, bool strip = true) const;
    std::string LiveUTF8(int table, int index, const char* fallback) const;
    /// TS1 placement error text for a FreeSims VMPlacementError (TSO cst 137 order differs from TS1 STR# 137).
    std::string PlacementError(int vmPlacementError) const;
    std::string LevelTerrainError(int reason) const;
    bool Loaded() const { return !_UI.empty(); }

private:
    struct Entry {
        std::string Legacy, AlternateUTF8;
        const std::string& UTF8() const { return AlternateUTF8.empty() ? Legacy : AlternateUTF8; }
    };
    std::map<int, Entry> _UI, _Live; // table * 10000 + index
    static void LoadTables(const std::string&, const int*, int, std::map<int, Entry>&);
};

}
