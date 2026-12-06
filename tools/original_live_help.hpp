// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <algorithm>
#include <array>
#include <functional>
#include <string>
#include <cstdint>
#include <optional>
#include <string_view>
namespace odh_host {
// Live-panel layout belongs to the offered help kind, even when its authored
// illustration bank is empty (Social). Resource requests retain prior support.
inline bool original_live_panel_help(std::string_view context,bool portrait,
        const std::array<std::uint32_t,2>& objects){
    return context=="needs"||context=="personality"||context=="career-skills"||context=="relationships"||portrait||objects[0]||objects[1];
}
struct OriginalNeedsHelpSelection {
    std::uint16_t table;
    unsigned title,description;
    std::array<std::uint32_t,2> objects;
};
// The shared HUD orders needs by column. Live130/180 and the original
// object-pair table alternate columns: Hunger,Energy,Comfort,Fun,... .
inline std::optional<OriginalNeedsHelpSelection> original_needs_help(unsigned need,bool pet){
    constexpr unsigned order[8]={0,2,4,6,1,3,5,7};
    constexpr std::array<std::array<std::uint32_t,2>,8> human{{
        {0xb94755df,0xff9f18e0},{0x82e04c5b,0xbf137195},
        {0xd97681db,0x7cb11019},{0x5cdc712f,0x481a74ec},
        {0x85e00942,0x85e02a40},{0,0},{0x84e0774c,0},{0x7f907075,0xbc3ba088}}};
    constexpr std::array<std::array<std::uint32_t,2>,8> animal{{
        {0x8eec19f7,0xffc0ea58},{0xbc537c52,0x96cb67ae},
        {0xe23f9020,0x2b4502a2},{0x914e5a74,0xb26ab256},
        {0x2ecdb068,0},{0,0},{0x39ccf441,0xbedd7b26},{0x7f907075,0xbc3ba088}}};
    if(need>=8)return {};
    const auto slot=order[need];
    return OriginalNeedsHelpSelection{std::uint16_t(pet?180:130),1+2*slot,2+2*slot,(pet?animal:human)[slot]};
}
struct OriginalPersonalityHelpSelection {
    std::uint16_t table;
    unsigned name,title,description,bucket;
};
// Original cWinPersonality divides raw hundredths before choosing the
// descriptions. Preserve the boundaries (three and eight), including truncation.
inline std::optional<OriginalPersonalityHelpSelection> original_personality_help(
        unsigned trait,std::int16_t raw,bool pet){
    if(trait>=5)return {};
    const int points=int(raw)/100;
    const unsigned bucket=points<3?0:points<8?1:2;
    const unsigned base=1+7*trait;
    return OriginalPersonalityHelpSelection{std::uint16_t(pet?170:131),base,base+1+bucket,base+4+bucket,bucket};
}
// Live STR132 pair selector. The five ordinary pairs are not in ascending
// daily-score order. At the highest scores the source tests the two flags
// in relationship words 1 and 3, in that order.
inline unsigned original_relationship_help_title(std::int16_t daily,bool word1,bool word3) {
    if (daily<=-59) return 1;
    if (daily<=-19) return 7;
    if (daily<=20) return 3;
    if (daily<=60) return 9;
    if (word1) return 13;
    if (word3) return 11;
    return 5;
}

using LiveCareerLabelReader=std::function<std::optional<std::string>(unsigned)>;

inline std::optional<std::string> live_career_title(const LiveCareerLabelReader& base,const LiveCareerLabelReader& alternate,
        unsigned level,bool gender,bool panel){
    if(level>=10)return {};
    // Original observed panel uses the base bank; profession consultation
    // uses the admitted alternate bank, falling back to base when absent.
    const auto& reader=!panel&&alternate?alternate:base;
    if(!reader)return {};
    if(gender)if(auto text=reader(23+level);text&&!text->empty())return text;
    return reader(3+2*level);
}
inline std::optional<std::string> live_career_hours(std::string format,int start,int end,std::uint8_t language){
    if(format.empty()||start<0||start>=24||end<0||end>=24)return {};
    const auto time=[&](int hour){
        const bool twelve=language==1||language==2||language==19;const bool afternoon=hour>=12;
        if(twelve){if(!hour)hour=12;else if(hour>12)hour-=12;}
        auto value=(hour<10?std::string{" "}:std::string{})+std::to_string(hour)+":00";
        if(twelve)value+=afternoon?" pm":" am";
        return value;
    };
    for(const auto& pair:std::array<std::pair<std::string,std::string>,3>{{{"$Start",time(start)},{"$End",time(end)},{"$CarTime",time((start+23)%24)}}}){
        std::size_t at=0;while((at=format.find(pair.first,at))!=std::string::npos){format.replace(at,pair.first.size(),pair.second);at+=pair.second.size();}
    }
    return format;
}
inline unsigned live_job_performance_grade(std::int16_t raw) noexcept {
    return raw<-60?0u:raw<-30?1u:raw<30?2u:raw<60?3u:4u;
}
inline unsigned live_panel_points(std::int32_t raw) noexcept {
    return static_cast<unsigned>(std::clamp<std::int32_t>(raw,0,1000)/100);
}
inline bool live_career_alert(std::optional<std::uint64_t>& since,bool negative,std::uint64_t now) noexcept {
    if (!negative) {since.reset();return false;}
    if (!since || now<*since) since=now;
    return ((now-*since)/333)%2!=0;
}
}
