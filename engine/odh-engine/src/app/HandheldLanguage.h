/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "files/SafeFile.h"
#include "odh/game_languages.hpp"
#include <cstdio>
#include <string>

namespace simapp {

inline std::optional<std::uint8_t> ParseHandheldLanguage(std::string_view value) {
    if (!value.empty() && value.back() == '\n') {
        value.remove_suffix(1);
        if (!value.empty() && value.back() == '\r') value.remove_suffix(1);
    }
    if (value.empty() || value.size() > 2 || value.front() < '1' || value.front() > '9')
        return {};
    return odh_host::parse_game_language(value);
}

// A handheld profile may already have neighborhoods and options from builds
// that never offered a language choice. Only a saved choice answers the prompt.
inline std::optional<std::uint8_t> ReadHandheldLanguage(const std::string& saveRoot) {
    const auto primary = saveRoot + "/language.txt";
    for (const char* suffix : {"", ".new", ".tmp", ".bak"}) {
        auto* f = std::fopen((primary + suffix).c_str(), "rb");
        if (!f) continue;
        char data[5];
        const auto size = std::fread(data, 1, sizeof(data), f);
        const bool complete = !std::ferror(f) && size < sizeof(data);
        std::fclose(f);
        if (!complete) continue;
        const auto code = ParseHandheldLanguage(std::string_view(data, size));
        if (code) return code;
    }
    return {};
}

inline bool HasHandheldLanguageRecord(const std::string& saveRoot) {
    using FSO::Files::SafeFile;
    const auto path = saveRoot + "/language.txt";
    return SafeFile::Exists(path) || SafeFile::HasLeftover(path);
}

inline bool WriteHandheldLanguage(const std::string& saveRoot, std::uint8_t code) {
    if (!odh_host::valid_game_language(code)) return false;
    using FSO::Files::SafeFile;
    const auto path = saveRoot + "/language.txt";
    const auto state = SafeFile::Recover(path, [](const auto& data) {
        return !data.empty() && ParseHandheldLanguage(
            std::string_view(reinterpret_cast<const char*>(data.data()), data.size())).has_value();
    }, nullptr, 4);
    if (state == SafeFile::Result::Missing || state == SafeFile::Result::Damaged) {
        // If recovery failed, writing could remove the sole valid .new record.
        if (ReadHandheldLanguage(saveRoot)) return false;
        if (SafeFile::Exists(path)) {
            const auto preserved = SafeFile::UnusedDamageBackup(path);
            if (preserved.empty() || std::rename(path.c_str(), preserved.c_str()) != 0) return false;
            std::printf("[language] preserved unreadable record at %s\n", preserved.c_str());
        }
    }
    return SafeFile::WriteText(path, std::to_string(code) + "\n");
}
}
