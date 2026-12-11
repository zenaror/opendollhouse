/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <cstddef>
#include <string_view>

namespace simapp::front {

// Byte length of the first extended grapheme cluster in logical UTF-8.
size_t UTF8GraphemeLength(std::string_view text);
bool UnicodeDefaultIgnorable(char32_t code);

}
