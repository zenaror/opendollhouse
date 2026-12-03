/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "odh/named_float_constants.hpp"
#include <cmath>
#include <limits>
#include <stdexcept>

namespace FSO::Content {
class Content;

namespace TS1 {
// Sims.exe 0x45928c loads Global FCNS#2. Without the named entry it uses 25.
inline int FriendshipThreshold(const odh::NamedFloatConstants* tuning)
{
    if (tuning) for (const auto& record : tuning->records) {
        if (record.name != "friendship threshold") continue;
        const auto value = double(record.value);
        if (!std::isfinite(value) || value < std::numeric_limits<int>::min() ||
            value > std::numeric_limits<int>::max())
            throw std::runtime_error("Friendship threshold exceeds integer bounds");
        return static_cast<int>(value); // DVD 0x63604c truncates toward zero.
    }
    return 25;
}

int FriendshipThreshold(Content& content);
}
}
