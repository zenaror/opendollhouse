/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace FSO::Content { class GameObject; }
namespace FSO::Files::Formats::IFF::Chunks { class BMP; }

namespace simapp::original {

struct InventoryCatalogText {
    std::string name, description;
    std::uint8_t language = 0;
    bool authored_utf8 = false;
};

InventoryCatalogText ReadInventoryCatalogText(FSO::Content::GameObject*);
const FSO::Files::Formats::IFF::Chunks::BMP* InventoryCatalogBitmap(FSO::Content::GameObject*);

inline constexpr std::string_view InventoryUnknownBitmap = "cpanel/CatalogUnknown.bmp";

// The same activity previews are selected by the PC and compact fame cards.
inline constexpr std::array<std::array<std::uint32_t,2>,11> fame_activity_previews{{
    {0x6a8594ad,0x5a91cee0}, {0x4450e4e0,0}, {0x1d772052,0}, {0xf4126cc4,0},
    {0x4450e4e0,0}, {0xf4126cc4,0}, {0x1d772052,0}, {0x11,0}, {0x12,0},
    {0x13,0}, {0x4b61d53e,0},
}};
inline constexpr std::array fame_set_bitmaps{
    "cpanel/Catalog/SSFashionRunwayThumb.bmp",
    "cpanel/Catalog/SSMovieSetThumb.bmp",
    "cpanel/Catalog/SSMusicVideoThumb.bmp",
};

}
