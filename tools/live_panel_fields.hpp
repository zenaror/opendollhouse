// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>

namespace odh_host {
// Original EXE0050f668:19topics share four adult/child pairs.
inline constexpr std::array<unsigned,19> live_interest_indices{46,47,48,49,50,51,52,53,46,47,48,49,13,14,16,20,26,54,55};
inline constexpr std::array<const char*,19> live_interest_icon_keys{
    "cpanel\\buttons\\interesttravel.bmp","cpanel\\buttons\\interestviolence.bmp","cpanel\\buttons\\interestpolitics.bmp",
    "cpanel\\buttons\\interestthe60s.bmp","cpanel\\buttons\\interestweather.bmp","cpanel\\buttons\\interestsports.bmp",
    "cpanel\\buttons\\interestmusic.bmp","cpanel\\buttons\\interestoutdoors.bmp","cpanel\\buttons\\interesttoys.bmp",
    "cpanel\\buttons\\interestaliens.bmp","cpanel\\buttons\\interestpets.bmp","cpanel\\buttons\\interestschool.bmp",
    "cpanel\\buttons\\interestexercise.bmp","cpanel\\buttons\\interestfood.bmp","cpanel\\buttons\\interestparties.bmp",
    "cpanel\\buttons\\intereststyle.bmp","cpanel\\buttons\\interestcharisma.bmp","cpanel\\buttons\\interesthealth.bmp",
    "cpanel\\buttons\\interestromance.bmp"};

// EXE0051e1a1: age zero follows the adult topics.
inline constexpr unsigned live_adult_topics[]{0,1,2,3,4,5,6,7,12,13,14,15,16,17,18};
inline constexpr unsigned live_child_topics[]{8,9,10,11,4,5,6,7};
inline bool live_adult_interests(std::int16_t age) noexcept { return age==0||age>=18; }

struct LiveCareerSource {std::int16_t job=0,level=0;unsigned performance_word=63;bool school=false;};
inline LiveCareerSource live_career_source(std::int16_t age,std::int16_t job,std::int16_t level) noexcept {
    // School owns CARR-1/level0 and uses PD57 for the grade.
    return age<18?LiveCareerSource{-1,0,57,true}:LiveCareerSource{job,level,63,false};
}

enum class LiveRelationshipFilter { family, friends, stars, all };
inline std::size_t live_relationship_frame(int longTerm) noexcept {
    return static_cast<std::size_t>(std::min(4,(std::clamp(longTerm,-100,100)+100)/40));
}
struct LiveHouseInfo {
    std::optional<std::uint32_t> area_square_feet, bedrooms, bathrooms;
    std::array<std::optional<std::int16_t>,5> ratings{}; // Size, Furnishings, Yard, Upkeep, Layout.
    std::optional<std::string> lot_name; // Localized classification from Live.iff.
};
enum class HouseAreaUnits { square_feet, square_metres };
HouseAreaUnits original_house_area_units(std::uint8_t authenticated_language);
std::uint32_t house_display_area(std::uint32_t square_feet, HouseAreaUnits);
std::string format_panel_value(std::string format, std::string_view token, const std::string& value);
}
