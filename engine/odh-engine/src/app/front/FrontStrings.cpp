/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims front end — see FrontStrings.h
#include "app/front/FrontStrings.h"
#include "app/ui/OriginalTextEncoding.h"
#include "app/front/SimoleonFormat.h"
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

FrontStrings::OptionsText FrontStrings::DecodeOptionsText(
        const FSO::Files::Formats::IFF::Chunks::STR& strings,uint8_t language) {
    OptionsText text{};
    for(size_t i=0;i<text.size();++i) {
        size_t set=language?size_t(language-1):0;
        const auto available=[&](size_t n){return n<strings.LanguageSets.size() && i<strings.LanguageSets[n].Strings.size();};
        if(!available(set))set=0;
        if(available(set))text[i]=original::PersonalToUTF8(strings.LanguageSets[set].Strings[i].Value,
            uint8_t(set+1),strings.SourceFormat==-1 || strings.SourceFormat==-4);
    }
    return text;
}

const FrontStrings::OptionsText* FrontStrings::CachedOptionsText(
        const std::string& gameDataDir,uint8_t language) const {
    return _OptionsText && _OptionsLanguage==language && _OptionsSource==gameDataDir?&*_OptionsText:nullptr;
}

void FrontStrings::Load(const std::string& gameDataDir) {
    static const int tables[] = { 128, 129, 131, 163, 132, 133, 134, 143, 144, 145, 151, 152, 153, 154, 155, 169, 170, 171, 172, 173, 174, 211, 212, 213, 220, 221, 225, 230, 250, 251, 260, 261, 270, 271, 272 };
    _Strings.clear();
    _OptionsText.reset();_OptionsSource.clear();
    try {
        FSO::Files::Formats::IFF::IffFile iff(gameDataDir + "/UIText.iff");
        for (int t : tables) {
            auto str = iff.Get<FSO::Files::Formats::IFF::Chunks::STR>((uint16_t)t);
            if (str == nullptr) continue;
            if(t==145) {
                // The front end already owns this table during boot loading.
                // Keep the exact per-row language fallback for the options panel
                // so opening it in a heavy lot does not reopen the whole IFF.
                _OptionsLanguage=original::TextLanguage();
                _OptionsText=DecodeOptionsText(*str,_OptionsLanguage);
                _OptionsSource=gameDataDir;
            }
            using FSO::Files::Formats::IFF::Chunks::STRLangCode;
            const bool loadingText = t == 154 || t == 155;
            int length = str->Length();
            if (loadingText) length = std::max<int>(length, str->Length(STRLangCode::EnglishUS));
            for (int i = 0; i < std::min(length, 200); ++i) {
                auto text = str->GetString(i);
                const auto* languageSet = str->GetLanguageSet(STRLangCode::Default);
                if (loadingText && text.empty()) {
                    text = str->GetString(i, STRLangCode::EnglishUS);
                    languageSet = str->GetLanguageSet(STRLangCode::EnglishUS);
                }
                const auto language = std::uint8_t(languageSet ? languageSet - str->LanguageSets.data() + 1 : 1);
                _Strings[t * 10000 + i] = {std::move(text), language,
                    str->SourceFormat == -1 || str->SourceFormat == -4, {}};
            }
        }
    } catch (std::exception& e) { printf("[front] UIText.iff not loaded: %s\n", e.what()); }
}

std::string FrontStrings::Get(int table, int index, const char* fallback) const {
    auto it = _Strings.find(table * 10000 + index);
    if (it == _Strings.end() || it->second.Raw.empty()) return fallback;
    return it->second.Raw;
}

std::string FrontStrings::GetUTF8(int table, int index, const char* fallback) const {
    const auto it = _Strings.find(table * 10000 + index);
    if (it == _Strings.end() || it->second.Raw.empty()) return fallback;
    const auto& entry = it->second;
    if (entry.UTF8 || std::all_of(entry.Raw.begin(), entry.Raw.end(), [](unsigned char ch) { return ch < 0x80; }))
        return entry.Raw;
    if (entry.Decoded.empty()) entry.Decoded = original::LegacyToUTF8(entry.Raw, entry.Language);
    return entry.Decoded;
}

std::string InterfaceText(const char* english, const char* portuguese) {
    using namespace FSO::Files::Formats::IFF::Chunks;
    return STR::DefaultLangCode == STRLangCode::Portuguese ? ToLatin1(portuguese) : english;
}

std::string InterfaceTextUTF8(const char* english, const char* portuguese) {
    using namespace FSO::Files::Formats::IFF::Chunks;
    return STR::DefaultLangCode == STRLangCode::Portuguese ? portuguese : english;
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

std::string FormatSimoleons(int64_t v, char symbol) {
    using namespace FSO::Files::Formats::IFF::Chunks;
    const char grouping = STR::DefaultLangCode == STRLangCode::Portuguese ? '.' : ',';
    const uint64_t magnitude = v < 0 ? uint64_t(-(v + 1)) + 1 : uint64_t(v);
    const auto digits = std::to_string(magnitude);
    std::string out = v < 0 ? "-" : "";
    out += symbol;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i && (digits.size() - i) % 3 == 0) out += grouping;
        out += digits[i];
    }
    return out;
}

std::string Simoleons(int64_t v) {
    // the original font draws its Simoleon sign for '$'; the fallback font has the Latin-1 section sign
    return FormatSimoleons(v, TS1FontsLoaded() ? '$' : '\xA7');
}

}}
