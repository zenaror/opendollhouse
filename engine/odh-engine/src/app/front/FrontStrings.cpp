/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims front end — see FrontStrings.h
#include "app/front/FrontStrings.h"
#include "app/Font.h"
#include "app/front/TS1Font.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/STR.h"
#include <cstdio>
#include <cstdint>
#include <algorithm>
#include <utility>

namespace simapp { namespace front {

FrontStrings& FrontStrings::Get() {
    static FrontStrings s;
    return s;
}

void FrontStrings::Load(const std::string& gameDataDir) {
    static const int tables[] = { 128, 129, 131, 163, 132, 134, 143, 144, 145, 151, 152, 153, 154, 155, 169, 170, 171, 173, 174, 212, 213, 220, 221, 225, 250, 251, 260, 261 };
    _Strings.clear();
    try {
        FSO::Files::Formats::IFF::IffFile iff(gameDataDir + "/UIText.iff");
        for (int t : tables) {
            auto str = iff.Get<FSO::Files::Formats::IFF::Chunks::STR>((uint16_t)t);
            if (str == nullptr) continue;
            using FSO::Files::Formats::IFF::Chunks::STRLangCode;
            const bool loadingText = t == 154 || t == 155;
            int length = str->Length();
            if (loadingText) length = std::max<int>(length, str->Length(STRLangCode::EnglishUS));
            for (int i = 0; i < std::min(length, 200); ++i) {
                auto text = str->GetString(i);
                if (loadingText && text.empty()) text = str->GetString(i, STRLangCode::EnglishUS);
                _Strings[t * 10000 + i] = std::move(text);
            }
        }
    } catch (std::exception& e) { printf("[front] UIText.iff not loaded: %s\n", e.what()); }
}

std::string FrontStrings::Get(int table, int index, const char* fallback) const {
    auto it = _Strings.find(table * 10000 + index);
    if (it == _Strings.end() || it->second.empty()) return fallback;
    return it->second;
}

std::string InterfaceText(const char* english, const char* portuguese) {
    using namespace FSO::Files::Formats::IFF::Chunks;
    return STR::DefaultLangCode == STRLangCode::Portuguese ? ToLatin1(portuguese) : english;
}

std::string Format(const std::string& fmt, const std::vector<std::string>& args) {
    std::string out;
    size_t a = 0;
    for (size_t i = 0; i < fmt.size(); i++) {
        if (fmt[i] == '%' && i + 1 < fmt.size() && (fmt[i + 1] == 's' || fmt[i + 1] == 'd')) {
            if (a < args.size()) out += args[a++];
            i++;
        } else out += fmt[i];
    }
    return out;
}

std::string Simoleons(int v) {
    const std::int64_t amount=v; // INT32_MIN is a valid signed saved balance.
    std::string digits = std::to_string(amount < 0 ? -amount : amount), out;
    int c = 0;
    for (int i = (int)digits.size() - 1; i >= 0; i--) {
        out.insert(out.begin(), digits[(size_t)i]);
        if (++c % 3 == 0 && i > 0) out.insert(out.begin(), ',');
    }
    // the original font draws its Simoleon sign for '$'; the fallback font has the Latin-1 section sign
    return std::string(v < 0 ? "-" : "") + (TS1FontsLoaded() ? "$" : "\xA7") + out;
}

}}
