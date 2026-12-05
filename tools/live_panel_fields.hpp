// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>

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

enum class LiveRelationshipFilter { family, friends, stars, all };
inline std::size_t live_relationship_frame(int longTerm) noexcept {
    return static_cast<std::size_t>(std::min(4,(std::clamp(longTerm,-100,100)+100)/40));
}
}
