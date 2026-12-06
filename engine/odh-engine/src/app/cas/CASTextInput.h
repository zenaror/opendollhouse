/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims — text entry for Create-A-Family (last name), Create-A-Sim (first name, biography).
// On the 3DS this is the system software keyboard (libctru swkbd applet, blocking while it is shown);
// on the host CASScreen::TextInput is set by the driver (cas_host answers with scripted text).
#pragma once
#include <string>
#include <string_view>

namespace simapp { namespace cas {

inline constexpr unsigned NameCharacters = 20;
inline constexpr unsigned BiographyCharacters = 200;

// The applets count UTF-16 code units. Leave room for a surrogate pair
// per scalar and apply the player-facing character limit to the result.
constexpr unsigned KeyboardUnits(unsigned characters) { return 2 * characters; }

inline std::size_t NextUTF8(std::string_view text, std::size_t offset) {
    if (offset >= text.size()) return text.size();
    ++offset;
    while (offset < text.size() && (static_cast<unsigned char>(text[offset]) & 0xc0) == 0x80) ++offset;
    return offset;
}

inline std::size_t PrefixBytes(std::string_view text, std::size_t characters) {
    std::size_t offset = 0;
    for (std::size_t i = 0; i < characters && offset < text.size(); ++i)
        offset = NextUTF8(text, offset);
    return offset;
}

std::size_t UTF8Characters(std::string_view text);

// A native keyboard delivers the whole field. Keep its unchanged head and
// tail and limit the changed portion, as for an insertion over desktop input.
// Page editors can keep their existing error for an oversized complete replacement.
enum class TextUnits { Characters, Bytes };
std::string LimitEditedText(std::string_view original, std::string edited, std::size_t limit,
                            TextUnits units = TextUnits::Characters, bool requireUnchangedText = false);

struct CASTextRequest {
    std::string Hint;      // "Enter First Name:"
    std::string Initial;   // current text (Latin-1)
    int MaxLength = 32;    // UTF-16 code units
    bool Multiline = false;
    bool AllowEmpty = false;
    bool UTF8 = false;
};

/// The console keyboard. Returns true and the text (Latin-1) when the player confirmed. Always false on the host.
bool CASSystemKeyboard(const CASTextRequest& req, std::string& result);

/// TS1(sims) host test hook: texts queued here answer CASSystemKeyboard on the host (sim3ds_host "text" command).
void CASQueueScriptedText(const std::string& text);

}}
