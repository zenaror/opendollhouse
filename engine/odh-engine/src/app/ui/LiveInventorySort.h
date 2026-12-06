// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <algorithm>
#include <cstdint>
#include <map>
#include <vector>

namespace simapp::original {
// Original PC 6e598c executable,0051e3b5: buttons4112/4113/4114
// select token types{0,4,5}/{7}/{8}. These are not OBJD categories.
enum class DesktopInventorySort { gifts,magic,other };
inline bool DesktopInventoryIncludes(DesktopInventorySort sort,std::int32_t type) noexcept {
    switch(sort){
    case DesktopInventorySort::gifts:return type==0||type==4||type==5;
    case DesktopInventorySort::magic:return type==7;
    case DesktopInventorySort::other:return type==8;
    }
    return false;
}

struct InventoryCellRecord {
    std::size_t source_index;
    std::int32_t type;
    std::uint32_t guid;
    std::uint16_t count;

    bool operator==(const InventoryCellRecord& other) const {
        return source_index == other.source_index && type == other.type && guid == other.guid && count == other.count;
    }
};

// Gifts append types 0, 4 and 5 in order. Repeated GUIDs keep their cell
// occupancy, and the last wire record supplies the shared tile and count.
template<class Records>
std::vector<std::size_t> InventoryCellSources(DesktopInventorySort sort,const Records& items) {
    std::vector<std::size_t> indices;
    const int types[]{sort==DesktopInventorySort::gifts ? 0 : sort==DesktopInventorySort::magic ? 7 : 8,4,5};
    const int groups=sort==DesktopInventorySort::gifts ? 3 : 1;
    std::map<std::uint32_t,std::size_t> finalByGuid;
    for (int group=0;group<groups;++group) for (std::size_t i=0;i<items.size();++i) {
        if (items[i].type!=types[group]) continue;
        indices.push_back(i);
        finalByGuid[items[i].guid]=items[i].source_index;
    }
    // The PC compares GUIDs as signed integers.
    std::stable_sort(indices.begin(),indices.end(),[&](std::size_t a,std::size_t b){
        return (items[a].guid^0x80000000u)<(items[b].guid^0x80000000u);
    });
    for (auto& index : indices) index=finalByGuid.at(items[index].guid);
    return indices;
}
}
