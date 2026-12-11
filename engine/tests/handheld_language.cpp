// SPDX-License-Identifier: MPL-2.0
#include "app/HandheldLanguage.h"
#include "odh/game_languages.hpp"
#include "odh/profile_startup.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;

static void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

static std::string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    require(in.good(), "Could not open " + path.string());
    return {std::istreambuf_iterator<char>(in), {}};
}

static void writeFile(const fs::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    require(out.good(), "Could not write " + path.string());
}

int main(int argc, char** argv) {
    fs::path fixture;
    try {
        require(argc == 2, "Supply a temporary directory");
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const fs::path candidate = fs::path(argv[1]) / ("handheld-language-" + std::to_string(stamp));
        require(fs::create_directory(candidate), "Could not create a private test directory");
        fixture = candidate;

        const auto saves = fixture / "saves";
        const auto preference = saves / "language.txt";
        const auto house = saves / "UserData" / "House09.iff";
        const auto commercial = fixture / "game" / "UserData" / "Neighborhood.iff";
        const auto options = saves / "sims_options.txt";
        const auto cache = fixture / "cache" / "cache_version.txt";
        fs::create_directories(house.parent_path());
        fs::create_directories(commercial.parent_path());
        fs::create_directory(cache.parent_path());
        writeFile(house, "existing household");
        writeFile(commercial, "original neighborhood");
        writeFile(options, "MusicVolume=40\n");
        writeFile(cache, "3 1\n");

        const auto root = saves.string();
        require(!simapp::ReadHandheldLanguage(root), "An old profile has no confirmed language");
        require(!fs::exists(preference), "Opening the chooser must not create a preference");
        for (const std::string& invalid : std::initializer_list<std::string>{
                 "", "0\n", "21", "255", "-1", "pt-BR", "14x", "1 4", "14\n2",
                 std::string("14\0x", 4), "14" + std::string(4096, ' ') + "x"}) {
            writeFile(preference, invalid);
            require(!simapp::ReadHandheldLanguage(root), "Malformed language record was accepted");
            require(readFile(preference) == invalid, "Reading changed the unconfirmed preference");
        }

        for (const auto* suffix : {".new", ".tmp", ".bak"}) {
            const auto recoveryRoot = fixture / (std::string("recovery") + suffix);
            fs::create_directory(recoveryRoot);
            const auto backup = recoveryRoot / (std::string("language.txt") + suffix);
            writeFile(backup, "14\r\n");
            require(simapp::ReadHandheldLanguage(recoveryRoot.string()) == 14,
                    "Could not recover a complete interrupted preference");
            writeFile(recoveryRoot / "language.txt", "3");
            require(simapp::ReadHandheldLanguage(recoveryRoot.string()) == 3,
                    "A stale sidecar overrode the confirmed language");
        }

        const auto blocked = fixture / "blocked-recovery";
        fs::create_directories(blocked / "language.txt");
        writeFile(blocked / "language.txt.new", "14\r\n");
        require(!simapp::WriteHandheldLanguage(blocked.string(), 15),
                "Confirmation unexpectedly wrote over a directory");
        require(readFile(blocked / "language.txt.new") == "14\r\n",
                "Failed confirmation destroyed the only recoverable choice");
        fs::remove(blocked / "language.txt");
        require(simapp::WriteHandheldLanguage(blocked.string(), 15) &&
                simapp::ReadHandheldLanguage(blocked.string()) == 15,
                "Could not confirm a new choice after recovering the interrupted one");

        const auto largeInvalid = readFile(preference);
        const auto preserved = saves / "language.txt.damaged";
        require(simapp::WriteHandheldLanguage(root, 14), "Could not replace a malformed preference");
        require(readFile(preserved) == largeInvalid, "Confirmation discarded the raw unreadable preference");

        for (const auto* suffix : {".new", ".tmp", ".bak"}) {
            const auto state = fixture / (std::string("unreadable") + suffix);
            fs::create_directory(state);
            const std::string record = std::string("language.txt") + suffix;
            writeFile(state / record, "unreadable");
            writeFile(state / (record + ".damaged"), "older evidence");
            require(!simapp::ReadHandheldLanguage(state.string()) &&
                    readFile(state / record) == "unreadable",
                    "Opening the picker changed an unreadable recovery record");
            require(simapp::WriteHandheldLanguage(state.string(), 15) &&
                    simapp::ReadHandheldLanguage(state.string()) == 15,
                    "Could not confirm a choice with an unreadable recovery record");
            require(readFile(state / (record + ".damaged")) == "older evidence" &&
                    readFile(state / (record + ".damaged2")) == "unreadable",
                    "Confirmation discarded an unreadable recovery record or its earlier backup");
        }
        const auto mixed = fixture / "mixed-recovery";
        fs::create_directory(mixed);
        writeFile(mixed / "language.txt.new", "unreadable");
        writeFile(mixed / "language.txt.tmp", "14\r\n");
        require(simapp::ReadHandheldLanguage(mixed.string()) == 14 &&
                simapp::WriteHandheldLanguage(mixed.string(), 15) &&
                readFile(mixed / "language.txt.new.damaged") == "unreadable" &&
                simapp::ReadHandheldLanguage(mixed.string()) == 15,
                "Recovering a valid sidecar discarded a different unreadable recovery record");

        const auto torn = fixture / "torn-stage";
        fs::create_directory(torn);
        writeFile(torn / "language.txt.new", "1");
        require(!simapp::ReadHandheldLanguage(torn.string()),
                "A torn stage containing part of 14 was accepted as language 1");
        writeFile(torn / "language.txt.bak", "13");
        require(simapp::ReadHandheldLanguage(torn.string()) == 13,
                "A truncated stage replaced the last complete legacy choice");
        require(simapp::WriteHandheldLanguage(torn.string(), 15) &&
                simapp::ReadHandheldLanguage(torn.string()) == 15 &&
                readFile(torn / "language.txt.new.damaged") == "1",
                "Confirmation after a torn stage lost the original bytes or failed to save");

        const auto rejected = fixture / "rejected-publication";
        fs::create_directories(rejected / "language.txt");
        require(!simapp::WriteHandheldLanguage(rejected.string(), 17),
                "The staged choice unexpectedly published over a directory");
        require(!simapp::ReadHandheldLanguage(rejected.string()) &&
                readFile(rejected / "language.txt.pending.damaged") == "17\n",
                "A failed confirmation became the selected language after reopening");
        fs::remove(rejected / "language.txt");
        require(simapp::WriteHandheldLanguage(rejected.string(), 15) &&
                simapp::ReadHandheldLanguage(rejected.string()) == 15,
                "A rejected confirmation blocked the next valid choice");

        const auto saturated = fixture / "saturated-publication";
        fs::create_directories(saturated / "language.txt");
        const auto checkArchives = [&](bool create) {
            for (const auto* stage : {".new", ".pending"}) {
                for (int slot = 1; slot <= 100; ++slot) {
                    const auto record = std::string("language.txt") + stage + ".damaged" +
                                        (slot == 1 ? "" : std::to_string(slot));
                    if (create) writeFile(saturated / record, record);
                    else require(readFile(saturated / record) == record, "A previous rejected record was overwritten");
                }
            }
        };
        checkArchives(true);
        require(!simapp::WriteHandheldLanguage(saturated.string(), 17) &&
                !simapp::ReadHandheldLanguage(saturated.string()),
                "A rejected choice was accepted on reopening with full quarantine");
        require(readFile(saturated / "language.txt.pending") == "17\n",
                "A rejected stage could not be recovered for diagnosis");
        fs::remove(saturated / "language.txt");
        require(simapp::WriteHandheldLanguage(saturated.string(), 15) &&
                simapp::ReadHandheldLanguage(saturated.string()) == 15,
                "Full quarantine blocked a later successful publication");
        checkArchives(false);

        for (size_t i = 0; i < odh_host::game_languages.size(); ++i) {
            const auto selected = odh_host::parse_game_language(odh_host::game_languages[i].tag);
            require(selected && *selected == i + 1, "Picker code differs from the game's locale");
            require(simapp::WriteHandheldLanguage(root, *selected), "Could not confirm a valid language");
            require(simapp::ReadHandheldLanguage(root) == selected, "Saved language failed to reopen");
        }
        require(simapp::WriteHandheldLanguage(root, 14), "Could not reselect Brazilian Portuguese");
        const auto previous = readFile(preference);
        // A legacy preference may outlive a reset. Keep it as the picker
        // default and leave interrupted saves to the boot recovery path.
        const auto neighborhood = house.parent_path() / "Neighborhood.iff";
        require(simapp::ReadHandheldLanguage(root) == 14 && !odh_host::has_default_neighborhood(saves),
                "A surviving language preference or a house file hid the recreated profile picker");
        for (const auto* suffix : {"", ".new", ".tmp", ".bak"}) {
            auto file = neighborhood;
            file += suffix;
            writeFile(file, "neighborhood fixture");
            require(odh_host::has_default_neighborhood(saves) && readFile(file) == "neighborhood fixture",
                    "A neighborhood or recovery sidecar was ignored or changed at startup");
            fs::remove(file);
        }
        require(readFile(preference) == previous, "Profile check rewrote the previously selected language");
        for (uint8_t code : {0, 21, 255}) {
            require(!simapp::WriteHandheldLanguage(root, code), "Out-of-range selection was accepted");
            require(readFile(preference) == previous, "Invalid selection overwrote a confirmed language");
        }
        const auto secondProfile = fixture / "other-saves";
        fs::create_directory(secondProfile);
        require(!simapp::ReadHandheldLanguage(secondProfile.string()), "Language leaked into another profile");
        require(simapp::ReadHandheldLanguage(root) == 14, "Existing language no longer opens");
        require(readFile(house) == "existing household" && readFile(commercial) == "original neighborhood" &&
                readFile(options) == "MusicVolume=40\n" && readFile(cache) == "3 1\n",
                "Selecting a language changed unrelated player or original data");

        fs::remove_all(fixture);
        std::cout << "Handheld language: legacy profile, malformed records, 20 language codes, reselection and isolated saves passed\n";
        return 0;
    } catch (const std::exception& error) {
        if (!fixture.empty()) { std::error_code ignored; fs::remove_all(fixture, ignored); }
        std::cerr << error.what() << '\n';
        return 1;
    }
}
