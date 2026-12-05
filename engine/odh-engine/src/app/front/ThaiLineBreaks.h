/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace simapp::front {
inline constexpr std::size_t ThaiLineBreakDictionaryMaxBytes = 160 * 1024;
// Optional installation at process startup. A missing or invalid file
// leaves the built-in dictionary available. Wrapping never accesses a file.
bool LoadThaiLineBreakDictionary(std::string_view path);
bool SetThaiLineBreakDictionary(std::vector<std::uint8_t> bytes);

// Preferred break positions inside Thai text, sorted by UTF-8 byte offset.
std::vector<std::size_t> ThaiLineBreaks(std::string_view paragraph);
}
