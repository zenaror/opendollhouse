// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstdint>

#include <string>

namespace simapp::front {

// Use the current game language and the caller's Simoleon glyph.
std::string FormatSimoleons(int64_t amount, char symbol);

}
