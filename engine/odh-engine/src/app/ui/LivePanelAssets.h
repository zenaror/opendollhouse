/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "app/ui/OriginalTextEncoding.h"
#include "content/TS1PersonalText.h"
#include "files/formats/iff/chunks/STR.h"
#include <optional>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace FSO::Content { class GameObject; }
namespace FSO::Files::Formats::IFF::Chunks { class BMP; }

namespace simapp::original {

inline std::optional<std::string> SelectedWorkLabel(FSO::Files::Formats::IFF::Chunks::STR* strings,std::size_t index){
    if(!strings)return {};
    std::size_t language=TextLanguage()-1;
    const auto available=[&](std::size_t set){return set<strings->LanguageSets.size()&&index<strings->LanguageSets[set].Strings.size();};
    if(!available(language))language=0;
    if(!available(language))return {};
    const auto& label=strings->LanguageSets[language].Strings[index].Value;
    if(label.empty())return {};
    return PersonalToUTF8(label,uint8_t(language+1),strings->SourceFormat==-1||strings->SourceFormat==-4);
}
inline std::optional<std::string> FameLabel(FSO::Files::Formats::IFF::Chunks::STR* strings,std::size_t index){
    const auto text=FSO::Content::TS1::ResolvePersonalText(strings);
    if(text.Ambiguous||(!text.SourceLanguage&&!text.UTF8)||index>=text.Values.size())return {};
    return PersonalToUTF8(text.Value(index),text.SourceLanguage,text.UTF8);
}
constexpr std::size_t FameDetailTitle(std::size_t rank) { return 13 + 2 * rank; }
constexpr std::size_t FameDetailDescription(std::size_t rank) { return FameDetailTitle(rank) + 1; }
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
