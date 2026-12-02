/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
#include "app/buy/OriginalCatalogObjects.h"

#include "files/TS1DirectoryOrder.h"

#include "content/ContentManager.h"
#include "files/FAR1/FAR1Archive.h"
#include "files/FilePool.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/PIFFRegistry.h"
#include "files/formats/iff/chunks/CATS.h"
#include "files/formats/iff/chunks/CTSS.h"
#include "files/formats/iff/chunks/GLOB.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "files/formats/iff/chunks/TTAB.h"

#include <algorithm>
#include <exception>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace simapp {
namespace {

using FSO::Content::Content;
using FSO::Content::GameObjectSource;
using FSO::Content::WorldObjectProvider;
using FSO::Files::FilePool;
using FSO::Files::TS1FarMemberOrder;
using FSO::Files::TS1OrderedInstallDirectory;
using FSO::Files::TS1VirtualPath;
using FSO::Files::Formats::IFF::IffFile;
using FSO::Files::Formats::IFF::PIFFRegistry;
using namespace FSO::Files::Formats::IFF::Chunks;

std::string FileName(const std::string& path) {
    const auto sep = path.find_last_of("/\\");
    return sep == std::string::npos ? path : path.substr(sep + 1);
}

bool HasExtension(const std::string& name, const char* extension) {
    return name.size() >= 4 && name.compare(name.size() - 4, 4, extension) == 0;
}

std::vector<std::string> ArchiveMemberOrder(const std::string& path) {
    FSO::Files::FAR1::FAR1Archive archive(path, false);
    std::vector<std::string> names;
    for (const auto& entry : archive.GetAllFarEntries())
        names.push_back(TS1VirtualPath(entry.Filename));
    return TS1FarMemberOrder(names);
}

struct ArchiveObjectSources {
    size_t Index;
    std::unordered_map<std::string, std::unordered_set<uint32_t>> GuidsByMember;
};

using ArchiveSources = std::unordered_map<std::string, ArchiveObjectSources>;

bool CollectSources(const WorldObjectProvider& provider, const std::string& install, ArchiveSources& sources) {
    std::vector<ArchiveObjectSources*> byIndex;
    byIndex.reserve(provider.Archives.size());
    for (size_t i = 0; i < provider.Archives.size(); ++i) {
        const auto path = TS1VirtualPath(provider.RelativeToInstall(provider.Archives[i].Path));
        auto [it, inserted] = sources.emplace(path, ArchiveObjectSources{i, {}});
        if (!inserted) return false;
        // unordered_map retains element addresses through rehashing.
        byIndex.push_back(&it->second);
    }
    const auto templatePrefix = TS1VirtualPath(install + "/TemplateNPCs/");
    for (const auto& [guid, current] : provider.Entries) {
        const auto shadowed = provider.HasShadowedObject(static_cast<uint32_t>(guid));
        auto selected = &current;
        if (shadowed) {
            auto original = provider.ReplacedArchiveEntries.find(guid);
            if (original == provider.ReplacedArchiveEntries.end()) continue;
            selected = &original->second;
        }
        if (selected->Source != GameObjectSource::Far) {
            if (provider.ReplacedArchiveEntries.count(guid)) return false;
            if (selected->Person || TS1VirtualPath(selected->FileName).find(templatePrefix) == 0) continue;
            // Standalone custom catalogue definitions have no verified DVD order.
            return false;
        }
        if (selected->FarIndex < 0 || static_cast<size_t>(selected->FarIndex) >= byIndex.size()) return false;
        byIndex[selected->FarIndex]->GuidsByMember[TS1VirtualPath(selected->FileName + ".iff")].insert(
            static_cast<uint32_t>(guid));
    }
    return true;
}

class CatalogObjectReader {
public:
    explicit CatalogObjectReader(Content& content) : Game(content) {}

    std::vector<OriginalCatalogObjectKey> Keys;

    bool ReadArchive(const WorldObjectProvider::Archive& archive, const ArchiveObjectSources& sources) {
        std::unordered_map<std::string, const FSO::Files::FAR1::FarEntry*> entries;
        for (const auto& [name, entry] : archive.EntriesByName) {
            if (!entries.emplace(TS1VirtualPath(name), &entry).second) return false;
        }
        size_t visited = 0;
        for (const auto& member : ArchiveMemberOrder(archive.Path)) {
            const auto guids = sources.GuidsByMember.find(member);
            if (guids == sources.GuidsByMember.end()) continue;
            const auto entry = entries.find(member);
            if (entry == entries.end() || entry->second->DataLength <= 0) return false;
            if (!ReadResource(archive.Path, entry->second->DataOffset,
                              static_cast<uint32_t>(entry->second->DataLength), FileName(member), &guids->second))
                return false;
            ++visited;
        }
        return visited == sources.GuidsByMember.size();
    }

    bool ReadResource(const std::string& path, int64_t offset, uint32_t size, const std::string& filename,
                      const std::unordered_set<uint32_t>* expected = nullptr) {
        if (PIFFRegistry::GetPIFFs(filename)) return false;
        IffFile resource;
        resource.ReadCatalogFromFile(path, offset, size);
        std::unordered_set<uint32_t> seen;
        IffFile localTables;
        IffFile localGlobals;
        bool readTables = false;
        bool readGlobals = false;
        for (const auto* definition : resource.List<OBJD>()) {
            const auto guid = definition->GUID;
            if (expected && !expected->count(guid)) continue;
            if (!seen.insert(guid).second) continue;
            if (definition->Disabled || definition->ObjectType == OBJDType::Person ||
                (definition->MasterID && definition->SubIndex != -1)) continue;
            if (!definition->MasterID && !definition->NumGraphics) {
                const auto id = static_cast<int16_t>(definition->TreeTableID);
                if (id <= 0) continue;
                if (!readTables) {
                    localTables.ReadFromFile(path, offset, size, true, "TTAB");
                    readTables = true;
                }
                if (const auto* table = localTables.Get<TTAB>(id)) {
                    if (table->Interactions.empty()) continue;
                } else {
                    if (!readGlobals) {
                        localGlobals.ReadFromFile(path, offset, size, true, "GLOB");
                        readGlobals = true;
                    }
                    const auto globals = localGlobals.List<GLOB>();
                    if (globals.empty() || globals.front()->Name.empty() || !Game.WorldObjectGlobals) continue;
                    const auto* global = Game.WorldObjectGlobals->Get(globals.front()->Name, true);
                    const auto* globalTable = global && global->Resource ? global->Resource->Get<TTAB>(id) : nullptr;
                    if (!globalTable || globalTable->Interactions.empty()) continue;
                }
            }
            if (!Registered.insert(guid).second) return false;
            Keys.push_back({guid, static_cast<int16_t>(definition->Price), ReadName(resource, *definition)});
        }
        return !expected || seen.size() == expected->size();
    }

private:
    static std::string ReadName(IffFile& resource, const OBJD& definition) {
        const auto id = definition.CatalogStringsID;
        std::string name;
        if (const auto* legacy = resource.Get<CATS>(id)) name = legacy->Name;
        else if (const auto* table = resource.Get<CTSS>(id)) name = table->CatalogText[0];
        if (name.empty()) name = "*" + definition.ChunkLabel.substr(0, definition.ChunkLabel.find('\0'));
        return name;
    }

    Content& Game;
    std::unordered_set<uint32_t> Registered;
};

bool ReadTemplateNpcs(const std::string& install, CatalogObjectReader& reader) {
    const auto directory = install + "/TemplateNPCs";
    if (!FSO::Files::InstallDirExists(directory)) return true;
    for (const auto& entry : TS1OrderedInstallDirectory(directory)) {
        if (entry.IsDir || !HasExtension(TS1VirtualPath(entry.Name), ".iff")) continue;
        const auto path = directory + "/" + entry.Name;
        const auto size = FilePool::Size(path);
        if (size <= 0 || size > UINT32_MAX ||
            !reader.ReadResource(path, 0, static_cast<uint32_t>(size), entry.Name)) return false;
    }
    return true;
}

} // namespace

bool ReadOriginalCatalogObjects(std::vector<OriginalCatalogObjectKey>& output) {
    auto* content = Content::Get();
    if (!content || !content->WorldObjects || content->WorldObjects->Archives.empty()) return false;
    const auto& provider = *content->WorldObjects;
    const auto& install = content->SimsCompleteDir;
    try {
        ArchiveSources archives;
        if (!CollectSources(provider, install, archives)) return false;
        CatalogObjectReader reader(*content);
        auto readArchive = [&](const std::string& path) {
            const auto source = archives.find(TS1VirtualPath(path));
            if (source == archives.end()) return true;
            if (!reader.ReadArchive(provider.Archives[source->second.Index], source->second)) return false;
            archives.erase(source);
            return true;
        };

        if (!readArchive("GameData/Objects/Objects.far")) return false;
        const auto downloads = install + "/Downloads";
        for (const auto& folder : TS1OrderedInstallDirectory(downloads)) {
            if (!folder.IsDir) continue;
            const auto relative = std::string("Downloads/") + folder.Name;
            for (const auto& entry : TS1OrderedInstallDirectory(install + "/" + relative))
                if (!entry.IsDir && HasExtension(TS1VirtualPath(entry.Name), ".far") &&
                    !readArchive(relative + "/" + entry.Name)) return false;
        }
        constexpr const char* expansions[] = {
            "ExpansionPack/ExpansionPack.far",
            "ExpansionPack2/ExpansionPack2.far",
            "ExpansionPack3/ExpansionPack3.far",
            "ExpansionPack4/ExpansionPack4.far",
            "Deluxe/Deluxe.far",
            "ExpansionPack5/ExpansionPack5.far",
            "ExpansionPack6/ExpansionPack6.far",
            "ExpansionShared/ExpansionShared.far",
        };
        for (const auto* path : expansions)
            if (!readArchive(path)) return false;
        if (!ReadTemplateNpcs(install, reader) || !readArchive("ExpansionPack7/ExpansionPack7.far") ||
            !archives.empty() || reader.Keys.empty()) return false;

        output = std::move(reader.Keys);
        return true;
    } catch (const std::exception&) {
        // An unavailable global order must leave the existing Buy sort usable.
        return false;
    }
}

} // namespace simapp
