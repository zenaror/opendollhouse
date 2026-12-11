/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims — system keyboard for CAS names (see CASTextInput.h).
#include "app/cas/CASTextInput.h"
#include "app/Font.h"
#include <vector>
#ifdef __3DS__
#include "app/front/FrontStrings.h"
#include <3ds.h>
#endif

namespace simapp { namespace cas {

std::size_t UTF8Characters(std::string_view text) {
    std::size_t count = 0;
    for (std::size_t offset = 0; offset < text.size(); offset = NextUTF8(text, offset)) ++count;
    return count;
}

std::string LimitEditedText(std::string_view original, std::string edited, std::size_t limit,
                            TextUnits units) {
    const bool byBytes = units == TextUnits::Bytes;
    const auto fit = [byBytes](std::string_view text, std::size_t room) {
        if (!byBytes) return PrefixBytes(text, room);
        if (text.size() <= room) return text.size();
        while (room && (static_cast<unsigned char>(text[room]) & 0xc0) == 0x80) --room;
        return room;
    };
    if (edited == original || fit(edited, limit) == edited.size()) return edited;

    std::size_t prefix = 0;
    std::size_t unchanged = 0;
    const std::string_view update = edited;
    while (prefix < original.size() && prefix < update.size()) {
        const auto end = NextUTF8(original, prefix);
        if (original.substr(prefix, end-prefix) != update.substr(prefix, NextUTF8(update, prefix)-prefix)) break;
        prefix = end;
        ++unchanged;
    }

    auto previous = [](std::string_view text, std::size_t end) {
        --end;
        while (end && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) --end;
        return end;
    };
    std::size_t oldEnd = original.size();
    std::size_t end = update.size();
    while (oldEnd > prefix && end > prefix) {
        const auto oldStart = previous(original, oldEnd);
        const auto start = previous(update, end);
        if (original.substr(oldStart, oldEnd-oldStart) != update.substr(start, end-start)) break;
        oldEnd = oldStart;
        end = start;
        ++unchanged;
    }
    const auto consumed = byBytes ? prefix + update.size()-end : unchanged;
    const auto room = consumed < limit ? limit-consumed : 0;
    const auto keep = fit(update.substr(prefix, end-prefix), room);
    edited.erase(prefix+keep, end-prefix-keep);
    return edited;
}

#ifdef __3DS__
// Latin-1 (the game's text) -> UTF-8 (swkbd)
static std::string ToUTF8(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c < 0x80) o += (char)c;
        else { o += (char)(0xC0 | (c >> 6)); o += (char)(0x80 | (c & 0x3F)); }
    }
    return o;
}

bool CASSystemKeyboard(const CASTextRequest& req, std::string& result) {
    SwkbdState kb;
    int maxLen = req.MaxLength > 0 ? req.MaxLength : 32;
    swkbdInit(&kb, SWKBD_TYPE_NORMAL, 2, maxLen);
    const auto hint = req.UTF8 ? req.Hint : ToUTF8(req.Hint);
    const auto initial = req.UTF8 ? req.Initial : ToUTF8(req.Initial);
    swkbdSetHintText(&kb, hint.c_str());
    if (!initial.empty()) swkbdSetInitialText(&kb, initial.c_str());
    swkbdSetValidation(&kb, req.AllowEmpty ? SWKBD_ANYTHING : SWKBD_NOTEMPTY_NOTBLANK, 0, 0);
    if (req.Multiline) swkbdSetFeatures(&kb, SWKBD_MULTILINE);
    const auto& strings = front::FrontStrings::Get();
    const auto cancel = strings.GetUTF8(152, 1, "Cancel");
    const auto accept = strings.GetUTF8(152, 0, "OK");
    swkbdSetButton(&kb, SWKBD_BUTTON_LEFT, cancel.c_str(), false);
    swkbdSetButton(&kb, SWKBD_BUTTON_RIGHT, accept.c_str(), true);
    std::vector<char> buf((size_t)maxLen * 4 + 4, 0);
    SwkbdButton button = swkbdInputText(&kb, buf.data(), buf.size());
    if (button != SWKBD_BUTTON_CONFIRM && button != SWKBD_BUTTON_RIGHT) return false;
    result = req.UTF8 ? std::string(buf.data()) : ToLatin1(std::string(buf.data()));
    return true;
}
void CASQueueScriptedText(const std::string&) {}
#else
// TS1(sims): host test hook (sim3ds_host "text"): scripted answers, oldest first
static std::vector<std::string>& ScriptedTexts() { static std::vector<std::string> v; return v; }
void CASQueueScriptedText(const std::string& text) { ScriptedTexts().push_back(text); }
bool CASSystemKeyboard(const CASTextRequest&, std::string& result) {
    auto& v = ScriptedTexts();
    if (v.empty()) return false;
    result = v.front();
    v.erase(v.begin());
    return true;
}
#endif

}}
