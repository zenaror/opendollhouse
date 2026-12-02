// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <string>

namespace simapp::front {

// Use the current game language and the caller's Simoleon glyph.
std::string FormatSimoleons(int amount, char symbol);

}
