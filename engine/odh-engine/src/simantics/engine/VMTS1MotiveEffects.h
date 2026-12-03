/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "files/formats/iff/chunks/NGBH.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace FSO { namespace SimAntics { namespace Engine { namespace Utils {
// OpenDollhouse system entry for an already identified outfit. It survives
// a native save made before the first arrival tick.
inline constexpr uint32_t TS1ClassicVacationOutfitKey = 0x5748444fu; // ODHW
// A partial DVD fame packet has no level entry to identify it. Once bound
// to a verified Studio arrival, retain that identity through an early save.
inline constexpr uint32_t TS1ClassicStudioFameFirstKey = 0x4648444fu; // ODHF
inline constexpr std::array<int, 3> TS1ArrivalFameFields{80, 82, 81};

enum class TS1ArrivalEffectsContext { Other, VacationFamily, VacationReturn, StudioCaller };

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

inline void BindTS1ClassicVacationReturnOutfit(
    std::vector<FSO::Files::Formats::IFF::Chunks::InventoryItem>& inventory, std::size_t familySize) {
    // Return has no destination marker to identify its previous wardrobe.
    // Keep values that can still be the family size from an older native save.
    const auto outfit = std::find_if(inventory.begin(), inventory.end(), [](const auto& item) {
        return item.Type == 2 && item.GUID == 9;
    });
    if (outfit == inventory.end() || outfit->Count == familySize) return;
    if (outfit->Count == 2 || outfit->Count == 17)
        BindTS1ClassicVacationOutfit(inventory, outfit->Count);
}

inline bool HasTS1ArrivalFameLevel(const std::vector<FSO::Files::Formats::IFF::Chunks::InventoryItem>& inventory) {
    return std::any_of(inventory.begin(), inventory.end(), [](const auto& item) {
        return item.Type == 2 && item.GUID == 12;
    });
}

template<class Apply>
void RestoreTS1ClassicStudioFame(std::vector<FSO::Files::Formats::IFF::Chunks::InventoryItem>& inventory,
                                const std::array<int16_t, 3>& savedFame, Apply apply) {
    using FSO::Files::Formats::IFF::Chunks::InventoryItem;
    std::array<InventoryItem*, 3> effects{};
    // A legacy companion ID can look like partial fame even in a mixed
    // profile. A conflicting persistent value cannot authenticate the entry.
    for (auto& item : inventory) {
        if (item.Type != 2) continue;
        if (item.GUID == TS1ClassicStudioFameFirstKey || item.GUID == TS1ClassicStudioFameFirstKey + 1)
            return;
        if (item.GUID < 10 || item.GUID > 12) continue;
        const auto slot = item.GUID - 10;
        if (effects[slot] || int16_t(item.Count) != savedFame[slot]) return;
        effects[slot] = &item;
    }
    // The DVD already displays these values while its arrival action waits
    // at PC 2. Leave the packet available for the authored Call 21 later.
    const bool partial = effects[2] == nullptr;
    for (size_t slot = 0; slot < effects.size(); ++slot) {
        auto* item = effects[slot];
        if (!item) continue;
        if (partial) item->GUID = TS1ClassicStudioFameFirstKey + uint32_t(slot);
        apply(slot, savedFame[slot]);
    }
}

template<class Apply>
void ApplyTS1ArrivalEffects(std::vector<FSO::Files::Formats::IFF::Chunks::InventoryItem>& inventory,
                           Apply apply, TS1ArrivalEffectsContext context = TS1ArrivalEffectsContext::Other) {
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
    const bool vacationWardrobe = context == TS1ArrivalEffectsContext::VacationFamily ||
        context == TS1ArrivalEffectsContext::VacationReturn;
    const bool hasBoundOutfit = vacationWardrobe &&
        std::count_if(inventory.begin(), inventory.end(), isBoundOutfit) == 1;
    const auto isBoundFame = [context](uint32_t slot) {
        return context == TS1ArrivalEffectsContext::StudioCaller &&
            slot >= TS1ClassicStudioFameFirstKey && slot < TS1ClassicStudioFameFirstKey + 2;
    };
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
    if (context == TS1ArrivalEffectsContext::StudioCaller && !hasOriginalFields) {
        for (uint32_t slot : {10u, 11u}) {
            const auto found = effect(TS1ClassicStudioFameFirstKey + slot - 10);
            if (found != inventory.end()) apply(slot, int16_t(found->Count));
        }
    }
    inventory.erase(std::remove_if(inventory.begin(),inventory.end(),[&](const auto& item) {
        return item.Type==2 && (isArrivalEffect(item.GUID) || isBoundFame(item.GUID));
    }),inventory.end());
}
}}}}
