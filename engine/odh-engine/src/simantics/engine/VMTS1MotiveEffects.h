/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "files/formats/iff/chunks/NGBH.h"
#include <algorithm>
#include <cstdint>
#include <vector>

namespace FSO { namespace SimAntics { namespace Engine { namespace Utils {
// OpenDollhouse system entry for an already identified outfit. It survives
// a native save made before the first arrival tick.
inline constexpr uint32_t TS1ClassicVacationOutfitKey = 0x5748444fu; // ODHW

inline void BindTS1ClassicVacationOutfit(std::vector<FSO::Files::Formats::IFF::Chunks::InventoryItem>& inventory,
                                       uint16_t expectedOutfit) {
    const auto isOriginalOutfit = [](const auto& item) { return item.Type == 2 && item.GUID == 9; };
    if (std::count_if(inventory.begin(), inventory.end(), isOriginalOutfit) != 1) return;
    if (std::any_of(inventory.begin(), inventory.end(), [](const auto& item) {
        return item.Type == 2 && item.GUID == TS1ClassicVacationOutfitKey;
    })) return;
    const auto outfit = std::find_if(inventory.begin(), inventory.end(), isOriginalOutfit);
    if (outfit->Count == expectedOutfit) outfit->GUID = TS1ClassicVacationOutfitKey;
}

inline bool HasTS1ArrivalFameLevel(const std::vector<FSO::Files::Formats::IFF::Chunks::InventoryItem>& inventory) {
    return std::any_of(inventory.begin(), inventory.end(), [](const auto& item) {
        return item.Type == 2 && item.GUID == 12;
    });
}

template<class Apply>
void ApplyTS1ArrivalEffects(std::vector<FSO::Files::Formats::IFF::Chunks::InventoryItem>& inventory,
                           Apply apply, bool fromVacationFamilyArrival = false) {
    const auto effect = [&](uint32_t slot) {
        return std::find_if(inventory.begin(), inventory.end(), [slot](const auto& item) {
            return item.Type == 2 && item.GUID == slot;
        });
    };
    // The DVD skips zero fields. Key 12 identifies records that can also
    // carry the original outfit and fame fields. Older native packets use
    // 9 for family size and 10/11 for companions.
    const bool hasOriginalFields = HasTS1ArrivalFameLevel(inventory);
    const auto isBoundOutfit = [](const auto& item) {
        return item.Type == 2 && item.GUID == TS1ClassicVacationOutfitKey;
    };
    const bool hasBoundOutfit = fromVacationFamilyArrival &&
        std::count_if(inventory.begin(), inventory.end(), isBoundOutfit) == 1;
    const auto isArrivalEffect = [hasOriginalFields, hasBoundOutfit](uint32_t slot) {
        return slot < 7 || (hasOriginalFields && slot >= 9 && slot <= 12 && !(hasBoundOutfit && slot == 9)) ||
            (hasBoundOutfit && slot == TS1ClassicVacationOutfitKey);
    };
    for (uint32_t slot = 0; slot <= 12; ++slot) {
        if (slot == 9 && hasBoundOutfit) {
            apply(TS1ClassicVacationOutfitKey, int16_t(effect(TS1ClassicVacationOutfitKey)->Count));
            continue;
        }
        if (!isArrivalEffect(slot)) continue;
        const auto found = effect(slot);
        if(found!=inventory.end()) apply(slot,int16_t(found->Count));
    }
    inventory.erase(std::remove_if(inventory.begin(),inventory.end(),[&](const auto& item) {
        return item.Type==2 && isArrivalEffect(item.GUID);
    }),inventory.end());
}
}}}}
