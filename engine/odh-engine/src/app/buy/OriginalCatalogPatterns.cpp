/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
#include "app/buy/OriginalCatalogPatterns.h"

#include "files/TS1DirectoryOrder.h"
#include "content/ContentManager.h"
#include "content/WorldContentFiles.h"
#include "content/WorldFloorProvider.h"
#include "content/WorldWallProvider.h"
#include "files/FAR1/FAR1Archive.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/STR.h"

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <iterator>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace simapp {
namespace {

using FSO::Content::Content;
using FSO::Content::WorldObjectProvider;
using FSO::Files::FAR1::FarEntry;
using FSO::Files::Formats::IFF::IffFile;
using FSO::Files::Formats::IFF::Chunks::STR;
namespace Files = FSO::Content::WorldContentFiles;

using PatternList = std::vector<OriginalCatalogPatternKey>;
using PatternNames = std::unordered_map<std::string, uint16_t>;

// The pattern providers register their archives in a different order than
// object definitions. Within each archive, WallsAndFloors is one directory.
constexpr const char* PatternArchives[] = {
    "expansionpack\\expansionpack.far",
    "expansionpack2\\expansionpack2.far",
    "expansionpack3\\expansionpack3.far",
    "expansionpack4\\expansionpack4.far",
    "deluxe\\deluxe.far",
    "expansionpack5\\expansionpack5.far",
    "expansionpack6\\expansionpack6.far",
    "expansionpack7\\expansionpack7.far",
    "expansionshared\\expansionshared.far",
};

std::string PathKey(std::string path) {
    for (char& c : path) {
        if (c == '/') c = '\\';
        else if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    }
    return path;
}

bool HasExtension(const std::string& name, const char* extension) {
    return name.size() > 4 && name.compare(name.size() - 4, 4, extension) == 0;
}

bool AppendKey(STR& table, int nameIndex, int priceIndex, PatternList& output,
               uint16_t floorId = 0) {
    std::string name;
    std::string amount;
    if (!table.TryGetString(nameIndex, {}, name) || !table.TryGetString(priceIndex, {}, amount))
        return false;
    char* end = nullptr;
    const long long value = std::strtoll(amount.c_str(), &end, 10);
    if (end == amount.c_str() || value < 0 || value > std::numeric_limits<int32_t>::max())
        return false;
    output.push_back({static_cast<int32_t>(value), std::move(name), floorId});
    return true;
}

bool AppendTools(IffFile& build, uint16_t tableId, PatternList& output) {
    auto* table = build.Get<STR>(tableId);
    if (!table || table->Length() < 3 || table->Length() % 3 != 0) return false;
    for (int i = 0; i < table->Length(); i += 3)
        if (!AppendKey(*table, i + 1, i, output)) return false;
    return true;
}

template<class EntryMap>
bool AppendGlobalPatterns(const EntryMap& entries, STR* table, PatternList& output, bool isFloor) {
    if (!table) return false;
    for (uint16_t id = 1; id < 256; ++id) {
        const auto pattern = entries.find(id);
        if (pattern == entries.end() || pattern->second.FileName != "global") continue;
        const int offset = (id - 1) * 3;
        if (!AppendKey(*table, offset + 1, offset, output, isFloor ? id : 0)) return false;
    }
    return !output.empty();
}

struct DynamicPatterns {
    const PatternNames& Names;
    PatternList& Output;
    std::unordered_set<std::string> Seen;
    const char* Extension;
    bool IsFloor;

    bool Append(const std::string& member, IffFile& iff) {
        auto stem = Files::BaseNameNoExt(member);
        const auto id = Names.find(stem);
        if (id == Names.end() || !Seen.insert(std::move(stem)).second) return false;
        // The provider's text cache cleans embedded whitespace. The sorter uses
        // the authored name bytes, so read the STR# directly.
        auto* table = iff.Get<STR>(0);
        const uint16_t floorId = IsFloor ? id->second : 0;
        return table && AppendKey(*table, 0, 1, Output, floorId);
    }

    bool Complete() const { return Seen.size() == Names.size(); }
};

bool ReadPatternArchive(const WorldObjectProvider::Archive& source, DynamicPatterns& floors,
                        DynamicPatterns& wallpapers) {
    FSO::Files::FAR1::FAR1Archive archive(source.Path, false);
    const std::string directory = "wallsandfloors\\";
    std::unordered_map<std::string, const FarEntry*> files;
    std::vector<std::string> names;
    names.reserve(archive.NumFiles());
    for (const auto& entry : archive.GetAllFarEntries()) {
        auto name = PathKey(entry.Filename);
        if (name.compare(0, directory.size(), directory) == 0 &&
            (HasExtension(name, floors.Extension) || HasExtension(name, wallpapers.Extension)) &&
            !files.emplace(name, &entry).second)
            return false;
        names.push_back(std::move(name));
    }
    for (const auto& name : FSO::Files::TS1FarMemberOrder(names)) {
        const auto found = files.find(name);
        if (found == files.end()) continue;
        auto& patterns = HasExtension(name, floors.Extension) ? floors : wallpapers;
        const auto& entry = *found->second;
        if (entry.DataOffset < 0 || entry.DataLength <= 0 ||
            uint64_t(entry.DataOffset) + uint64_t(entry.DataLength) > archive.ManifestOffset())
            return false;
        IffFile iff;
        iff.ReadFromFile(source.Path, entry.DataOffset, static_cast<uint32_t>(entry.DataLength),
                         true, "STR#");
        iff.SetFilename(entry.Filename);
        if (!patterns.Append(name, iff)) return false;
    }
    return true;
}

bool ReadLoosePatterns(const std::string& directory, DynamicPatterns& patterns) {
    if (directory.empty()) return true;
    std::unordered_map<std::string, std::string> files;
    std::vector<std::string> names;
    for (const auto& entry : FSO::Files::ListInstallDirectory(directory)) {
        auto name = PathKey(entry.Name);
        names.push_back(name);
        if (!entry.IsDir && !files.emplace(std::move(name), entry.Name).second) return false;
    }
    std::sort(names.begin(), names.end());
    for (const auto& name : FSO::Files::TS1DirectoryOrder(std::move(names))) {
        if (!HasExtension(name, patterns.Extension)) continue;
        const auto entry = files.find(name);
        if (entry == files.end()) continue;
        auto iff = IffFile::OpenReadOnly(directory + "/" + entry->second);
        if (!patterns.Append(name, *iff)) return false;
    }
    return true;
}

bool ReadDynamicPatterns(const Content& content, PatternList& floors, PatternList& wallpapers) {
    DynamicPatterns floor{content.WorldFloors->DynamicFloorFromID, floors, {}, ".flr", true};
    DynamicPatterns wall{content.WorldWalls->DynamicWallFromID, wallpapers, {}, ".wll", false};
    const auto& provider = *content.WorldObjects;
    std::unordered_map<std::string, const WorldObjectProvider::Archive*> archives;
    for (const auto& archive : provider.Archives)
        archives.emplace(PathKey(provider.RelativeToInstall(archive.Path)), &archive);
    for (const auto* path : PatternArchives) {
        const auto archive = archives.find(path);
        if (archive != archives.end() && !ReadPatternArchive(*archive->second, floor, wall))
            return false;
    }
    if (!ReadLoosePatterns(Files::FindInstall(content.SimsCompleteDir, "GameData/Floors"), floor) ||
        !ReadLoosePatterns(Files::FindInstall(content.SimsCompleteDir, "GameData/Walls"), wall))
        return false;
    // Other source layouts can still use the normal catalog order. Do not rank
    // a partial prefix when an installed pattern has no proven insertion point.
    return floor.Complete() && wall.Complete();
}

}

bool ReadOriginalCatalogPatterns(std::vector<OriginalCatalogPatternKey>& output) {
    auto* content = Content::Get();
    if (!content || !content->WorldFloors || !content->WorldWalls || !content->WorldObjects)
        return false;
    try {
        const auto buildPath = Files::FindInstall(content->SimsCompleteDir, "GameData/Build.iff");
        if (buildPath.empty()) return false;
        auto build = IffFile::OpenReadOnly(buildPath);
        PatternList prefix;
        PatternList wallpaper;
        if (!AppendGlobalPatterns(content->WorldFloors->Entries, build->Get<STR>(130), prefix, true) ||
            !AppendGlobalPatterns(content->WorldWalls->Entries, build->Get<STR>(131), wallpaper, false) ||
            !ReadDynamicPatterns(*content, prefix, wallpaper) ||
            !AppendTools(*build, 128, prefix) || !AppendTools(*build, 129, prefix))
            return false;

        prefix.insert(prefix.end(), std::make_move_iterator(wallpaper.begin()),
                     std::make_move_iterator(wallpaper.end()));
        if (!AppendTools(*build, 132, prefix) || !AppendTools(*build, 133, prefix)) return false;
        output.swap(prefix);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

}
