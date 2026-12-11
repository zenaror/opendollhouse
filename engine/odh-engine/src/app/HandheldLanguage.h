/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "files/SafeFile.h"
#include "odh/game_languages.hpp"
#include <cstdio>
#include <string>

namespace simapp {

inline constexpr const char* HandheldLanguageSuffixes[] = {"", ".new", ".tmp", ".bak"};

inline std::optional<std::uint8_t> ParseHandheldLanguage(std::string_view value) {
    if (!value.empty() && value.back() == '\n') {
        value.remove_suffix(1);
        if (!value.empty() && value.back() == '\r') value.remove_suffix(1);
    }
    if (value.empty() || value.size() > 2 || value.front() < '1' || value.front() > '9')
        return {};
    return odh_host::parse_game_language(value);
}

inline std::optional<std::uint8_t> ReadHandheldLanguageFile(const std::string& primary, std::string_view suffix) {
    const auto path = primary + std::string(suffix);
    auto* file = std::fopen(path.c_str(), "rb");
    if (!file) return {};
    char data[5];
    const auto size = std::fread(data, 1, sizeof(data), file);
    const bool complete = !std::ferror(file) && size < sizeof(data);
    std::fclose(file);
    if (!complete) return {};
    // The current writer terminates .new with a newline. A bare prefix of
    // that record could be another valid language code after a torn write.
    if (suffix == ".new" && (size == 0 || data[size - 1] != '\n')) return {};
    return ParseHandheldLanguage(std::string_view(data, size));
}

// A handheld profile may already have neighborhoods and options from builds
// that never offered a language choice. Only a saved choice answers the prompt.
inline std::optional<std::uint8_t> ReadHandheldLanguage(const std::string& saveRoot) {
    const auto primary = saveRoot + "/language.txt";
    for (const char* suffix : HandheldLanguageSuffixes) {
        const auto code = ReadHandheldLanguageFile(primary, suffix);
        if (code) return code;
    }
    return {};
}

inline bool HasHandheldLanguageRecord(const std::string& saveRoot) {
    using FSO::Files::SafeFile;
    const auto path = saveRoot + "/language.txt";
    return SafeFile::Exists(path) || SafeFile::HasLeftover(path);
}

inline bool PreserveHandheldLanguageRecord(const std::string& record) {
    const auto preserved = FSO::Files::SafeFile::UnusedDamageBackup(record);
    if (preserved.empty() || std::rename(record.c_str(), preserved.c_str()) != 0) return false;
    std::printf("[language] preserved record at %s\n", preserved.c_str());
    return true;
}

inline bool WriteHandheldLanguage(const std::string& saveRoot, std::uint8_t code) {
    if (!odh_host::valid_game_language(code)) return false;
    using FSO::Files::SafeFile;
    const auto path = saveRoot + "/language.txt";
    for (const char* suffix : HandheldLanguageSuffixes) {
        const auto record = path + suffix;
        if (!SafeFile::Exists(record) || ReadHandheldLanguageFile(path, suffix)) continue;
        if (!PreserveHandheldLanguageRecord(record)) return false;
    }
    const auto state = SafeFile::Recover(path, [](const auto& data) {
        return !data.empty() && ParseHandheldLanguage(
            std::string_view(reinterpret_cast<const char*>(data.data()), data.size())).has_value();
    }, nullptr, 4);
    // If recovery failed, writing could remove the sole valid .new record.
    if (state == SafeFile::Result::Damaged ||
        (state == SafeFile::Result::Missing && ReadHandheldLanguage(saveRoot))) return false;
    if (SafeFile::WriteText(path, std::to_string(code) + "\n")) return true;
    // A failed confirmation reported to the picker is not an interrupted
    // transaction. Keep its staged bytes away from the startup recovery paths.
    const auto stage = path + ".new";
    if (SafeFile::Exists(stage) && !PreserveHandheldLanguageRecord(stage))
        std::printf("[language] could not move the rejected choice from %s\n", stage.c_str());
    return false;
}
}
