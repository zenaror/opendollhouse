/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.Content — see ContentManager.h
#include "files/SafeFile.h" // FIX(sims) SAVE
#include "content/ContentManager.h"
#include "common/VitaVmMetadataTrace.h"
#include "files/Hash.h"
#include "files/TS1DirectoryOrder.h"
#include "content/TS1GlobalDefinition.h"
#include "content/WorldContentFiles.h"
#include "odh/host_filesystem.hpp"
#include "files/FilePool.h"
#include "files/LoadProgress.h"
#include "core/io.h"
#include "content/TS1NeighbourProvider.h"
#include "files/formats/iff/PIFFRegistry.h"
#include "files/formats/iff/chunks/STR.h"
#include "files/formats/iff/chunks/FCNS.h"
#include <limits>
#include <cmath>
#include "content/TS1JobProvider.h"
#include "vitaboy/content/TS1AvatarProvider.h" // HOOK(vitaboy)
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <stdexcept>
#include <tuple>
#include <sys/stat.h>
#include <filesystem>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
// Directory scanning (Downloads/ folder). Plain arm-none-eabi newlib has no <dirent.h>; devkitARM+libctru does,
// so 3DS builds enable it with -DST_HAVE_DIRENT.
#if !defined(__3DS__) || defined(ST_HAVE_DIRENT)
#include <dirent.h>
#define ST_DIRENT 1
#endif

namespace FSO { namespace Content {

using FSO::Files::FAR1::FAR1Archive;
using FSO::Files::FAR1::FarEntry;
using FSO::Files::Formats::IFF::PIFFRegistry;

std::unique_ptr<Content> Content::Instance;

// ---------------------------------------------------------------- helpers

std::string ToLowerInvariant(const std::string& s) {
    std::string r = s;
    for (auto& c : r) c = (char)std::tolower((unsigned char)c);
    return r;
}

bool FileExists(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && !S_ISDIR(st.st_mode);
}

bool DirectoryExists(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool ReadAllBytes(const std::string& path, std::vector<uint8_t>& out) {
    // TS1(sims): counted, releases pooled handles and retries when fopen fails (src/files/FilePool.h)
    std::string err;
    if (FSO::Files::ReadWholeFile(path, out, &err)) return true;
    st::LastFileError = err;
    return false;
}

static bool EndsWith(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

static std::string StripExtension(const std::string& name) {
    size_t dot = name.rfind('.');
    return (dot == std::string::npos) ? name : name.substr(0, dot);
}

static std::string TrimNulls(const std::string& name) {
    size_t z = name.find('\0');
    return (z == std::string::npos) ? name : name.substr(0, z);
}

// ---------------------------------------------------------------- GameIffResource

void GameIffResource::Recache() {
    TuningCache.clear();
    IffFile* iff = MainIff();
    if (iff == nullptr) return;
    auto bcons = iff->List<Chunks::BCON>();
    for (auto* table : bcons) {
        uint32_t i = ((uint32_t)table->ChunkID << 16);
        for (auto item : table->Constants) {
            TuningCache[i++] = (int16_t)item;
        }
    }
}

// ---------------------------------------------------------------- GameObjectResource

GameObjectResource::GameObjectResource(IffFile* iff, IffFile* sprites, OTFFile* tuning, const std::string& iname, bool ts1)
    : Iff(iff), Sprites(sprites), Tuning(tuning), Name(iname)
{
    if (iff == nullptr) return;
    auto GLOBChunks = iff->List<Chunks::GLOB>();
    if (!GLOBChunks.empty() && GLOBChunks[0]->Name != "") {
        auto sg = Content::Get()->WorldObjectGlobals->Get(GLOBChunks[0]->Name, ts1);
        if (sg != nullptr) SemiGlobal = sg->Resource; //used for tuning constant fetching.
    }

    auto bhavs = List<Chunks::BHAV>();
    for (auto* bhav : bhavs) {
        std::string name = TrimNulls(bhav->ChunkLabel);
        if (TreeByName.find(name) == TreeByName.end()) TreeByName.emplace(name, VMTreeByNameTableEntry(bhav));
    }
    //also add semiglobals
    if (SemiGlobal != nullptr) {
        bhavs = SemiGlobal->List<Chunks::BHAV>();
        for (auto* bhav : bhavs) {
            std::string name = TrimNulls(bhav->ChunkLabel);
            if (TreeByName.find(name) == TreeByName.end()) TreeByName.emplace(name, VMTreeByNameTableEntry(bhav));
        }
    }
}

// ---------------------------------------------------------------- WorldObjectProvider

// As in the PC install scan, inspect regular files only. Following directory
// symlinks here would also allow cycles and paths outside the installation.
static std::vector<std::string> DownloadObjectFiles(const std::string& root) {
    namespace fs = std::filesystem;
    std::vector<std::string> files;
    std::error_code error;
    const auto rootStatus = odh::hostfs::symlink_status(root, error);
    if (error == std::errc::no_such_file_or_directory) return files;
    if (error) throw std::runtime_error("Cannot inspect installed objects in " + root + ": " + error.message());
    if (!fs::is_directory(rootStatus)) return files;
#if defined(__3DS__) || defined(__SWITCH__) || defined(__vita__)
    // Device directory records have file types and no directory links. Make
    // a fresh pass independent of the FAR cache so removals are visible.
    std::vector<std::string> pending{root};
    while (!pending.empty()) {
        const auto current = std::move(pending.back());
        pending.pop_back();
        const auto add = [&](const std::string& name, bool directory) {
            const auto path = current + "/" + name;
            if (directory) pending.push_back(path);
            else if (EndsWith(ToLowerInvariant(name), ".iff")) files.push_back(path);
        };
        bool complete = false;
        const auto listing = FSO::Files::ListDirectory(current, &complete);
        if (!complete) throw std::runtime_error("Cannot scan installed objects in " + current);
        for (const auto& entry : listing) add(entry.Name, entry.IsDir);
    }
#else
    fs::recursive_directory_iterator it(root, error), end;
    while (!error && it != end) {
        const auto status = it->symlink_status(error);
        if (error) break;
        if (fs::is_regular_file(status) && ToLowerInvariant(it->path().extension().string()) == ".iff")
            files.push_back(it->path().string());
        it.increment(error);
    }
    if (error) throw std::runtime_error("Cannot scan installed objects in " + root + ": " + error.message());
#endif
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) {
        const auto lowerA = ToLowerInvariant(a), lowerB = ToLowerInvariant(b);
        return lowerA == lowerB ? a < b : lowerA < lowerB;
    });
    return files;
}

void WorldObjectProvider::Init(bool withSprites) {
#if defined(__vita__)
    PendingPersonWords.clear();
#endif
    RefreshedPatternCaches.clear();
    WithSprites = withSprites;
    Entries.clear();
    Cache.clear();
    ProcessedFiles.clear();
    OwnedIffs.clear();
    OwnedOtfs.clear();
    Archives.clear();

    const std::string& base = ContentManager->SimsCompleteDir;
    std::vector<std::string> FarFiles;

    // TS1(sims) hardware pass: existence checks and the Downloads scan come from directory listings
    // (files/FilePool.h ListInstallDirectory): on the 3DS each stat of a directory costs ~36 ms, and the per-entry
    // stats of this scan were most of the 7.4 s "object archives + index" step of the first hardware boot.
    using FSO::Files::InstallDirExists;
    using FSO::Files::InstallFileExists;
    if (InstallDirExists(base + "/GameData/Objects")) FarFiles.push_back(base + "/GameData/Objects/Objects.far");
    if (InstallDirExists(base + "/ExpansionPack")) FarFiles.push_back(base + "/ExpansionPack/ExpansionPack.far");
    for (int i = 2; i <= 7; i++) {
        std::string ep = base + "/ExpansionPack" + std::to_string(i);
        if (InstallDirExists(ep)) FarFiles.push_back(ep + "/ExpansionPack" + std::to_string(i) + ".far");
    }
    // TS1(sims): ExpansionShared.far is shared by the expansion packs (installed from Hot Date on): plumb bobs,
    // the Hot Date social interaction objects (HDSI_*), pet/magic/fame socials, drinks/food, help systems and the
    // updated work.iff. FreeSims never loaded it (FreeSO's TS1Provider loads every .far of the install).
    if (InstallDirExists(base + "/ExpansionShared")) FarFiles.push_back(base + "/ExpansionShared/ExpansionShared.far");
    if (InstallDirExists(base + "/Deluxe")) FarFiles.push_back(base + "/Deluxe/Deluxe.far");

#ifdef ST_DIRENT
    if (InstallDirExists(base + "/Downloads")) {
        size_t firstDownload = FarFiles.size();
        for (auto& e : FSO::Files::ListInstallDirectory(base + "/Downloads", true)) { // live: new downloads
            std::string sub = base + "/Downloads/" + e.Name;
            if (e.IsDir) {
                for (auto& e2 : FSO::Files::ListInstallDirectory(sub))
                    if (!e2.IsDir && EndsWith(ToLowerInvariant(e2.Name), ".far")) FarFiles.push_back(sub + "/" + e2.Name);
            } else if (EndsWith(ToLowerInvariant(e.Name), ".far")) {
                FarFiles.push_back(sub);
            }
        }
        // TS1(sims): directory order differs between file systems (ext4/APFS/FAT on the SD card): sort, so the
        // archive indexes in objects.cache (and the caches made by tools/simcache) match on every machine
        std::sort(FarFiles.begin() + (long)firstDownload, FarFiles.end(), [](const std::string& a, const std::string& b) {
            return ToLowerInvariant(a) < ToLowerInvariant(b);
        });
    }

#endif

    FSO::Files::Hash archiveLayout;
    archiveLayout.Init();
    std::vector<std::vector<const std::string*>> manifestNames;
    for (auto& path : FarFiles) {
        if (!InstallFileExists(path)) continue;
        Archive arch;
        arch.Path = path;
        try {
            arch.Far.reset(new FAR1Archive(path, false));
            std::vector<const std::string*> members;
            members.reserve(arch.Far->GetAllFarEntries().size());
            for (auto& entry : arch.Far->GetAllFarEntries()) {
                const auto member = arch.EntriesByName.insert_or_assign(ToLowerInvariant(entry.Filename), entry).first;
                members.push_back(&member->second.Filename);
            }
            manifestNames.push_back(std::move(members));
            arch.Far->DropManifest(); // TS1(sims): EntriesByName is the index (saves ~2 MB with every archive)
        } catch (...) {
            continue; //unreadable archive
        }
        const auto relativePath = RelativeToInstall(path);
        archiveLayout.Update(reinterpret_cast<const uint8_t*>(relativePath.c_str()),
                             static_cast<int32_t>(relativePath.size() + 1));
        const uint32_t signature = arch.Far->LayoutSignature();
        const uint8_t signatureBytes[] = {
            static_cast<uint8_t>(signature), static_cast<uint8_t>(signature >> 8),
            static_cast<uint8_t>(signature >> 16), static_cast<uint8_t>(signature >> 24)
        };
        archiveLayout.Update(signatureBytes, sizeof signatureBytes);
        Archives.push_back(std::move(arch));
    }

    ArchiveLayout = archiveLayout.Digest();
    ArchiveIdentity = ArchiveStamp();
    std::string cachePath = ContentManager->CacheDir + "/objects.cache";
    const auto scanWithOrder = [&](ArchiveScanMode mode) {
        std::vector<std::vector<std::string>> manifests(manifestNames.size());
        for (size_t i = 0; i < manifestNames.size(); ++i) {
            auto& names = manifests[i];
            names.reserve(manifestNames[i].size());
            for (const auto* name : manifestNames[i]) names.push_back(FSO::Files::TS1VirtualPath(*name));
        }
        return ScanArchives(mode, manifests);
    };
    if (!LoadCache(cachePath, ArchiveIdentity)) {
        ArchiveDefinitions = scanWithOrder(ArchiveScanMode::Index);
        SaveCache(cachePath, ArchiveIdentity);
    }

    // The disk cache records unpatched winners only. Once OBJD changes, it
    // cannot recover displaced/removed collision candidates. Re-scan in the
    // established archive + entry order, binding before decoding, then apply
    // the existing loose override pass below. Do not persist this overlay.
    if (!PIFFRegistry::GetOBJDRewriteNames().empty()) {
#if defined(__vita__)
        PendingPersonWords.clear();
#endif
        Entries.clear();
        scanWithOrder(ArchiveScanMode::ApplyPatches);
    }
    ArchiveObjectCount = Entries.size();
    ReplacedArchiveEntries.clear();
    for (const auto& path : DownloadObjectFiles(base + "/Downloads")) AddStandaloneIff(path, true);
    // Explicit standalone resources retain precedence over installed content.
    for (auto& entry : LooseIffPaths) AddStandaloneIff(entry, true);
    RebuildIndexes();
}

static std::shared_ptr<const std::vector<uint16_t>> CaptureDefinitionWords(const Chunks::OBJD& object) {
    auto words = std::make_shared<std::vector<uint16_t>>();
    words->reserve(object.RawData.size() + 2);
    words->push_back(uint16_t(object.Version % 0xffffu)); // existing VM conversion
    words->push_back(uint16_t(object.Version >> 16));
    words->insert(words->end(), object.RawData.begin(), object.RawData.end());
    return words;
}

bool WorldObjectProvider::TemplateNeighborDefinitionWords = false;
bool WorldObjectProvider::UseTemplateNeighborDefinitionWords() {
#if defined(__linux__) && !defined(__ANDROID__)
    static const bool hostOptIn = [] {
        const char* value = std::getenv("ODH_TS1_TEMPLATE_NEIGHBOR_DEFINITIONS");
        return value && std::strcmp(value, "1") == 0;
    }();
    return TemplateNeighborDefinitionWords || hostOptIn;
#else
    return TemplateNeighborDefinitionWords;
#endif
}

// TS1(sims): see ContentManager.h
int32_t WorldObjectProvider::AddStandaloneIff(const std::string& path, bool overwrite, bool neighbourhoodScoped,
                                               TemplateDefinitionIndexStats* templateIndex) {
    const auto size = FSO::Files::FilePool::Size(path);
    if (size <= 0 || size > UINT32_MAX) return 0;
    IffFile iffFile;
    const auto basename = path.substr(path.find_last_of("/\\") + 1);
    const bool patched = PIFFRegistry::GetPIFFs(basename) != nullptr;
    try {
        // A partial OBJD scan cannot honor deletes/additions in a PIFF. Read
        // the resource map in full only for explicitly patched resources.
        iffFile.ReadFromFile(path, 0, (uint32_t)size, true, patched ? nullptr : "OBJD");
        if (patched) iffFile.SetFilename(basename);
    } catch (...) { if (patched) throw; return 0; }
    std::vector<Chunks::OBJD*> objs;
    try { objs = iffFile.List<Chunks::OBJD>(); } catch (...) { if (patched) throw; return 0; }
    int32_t n = 0;
    for (auto* obj : objs) {
        const auto previous = Entries.find(obj->GUID);
        if (previous != Entries.end()) {
            if (!overwrite) continue;
            if (neighbourhoodScoped) NeighbourhoodShadowedEntries.emplace(obj->GUID,previous->second);
            if (previous->second.Source == GameObjectSource::Far)
                ReplacedArchiveEntries.emplace(obj->GUID, previous->second);
        }
        GameObjectReference ref;
        ref.ID = obj->GUID;
        ref.FileName = path;
        ref.Source = GameObjectSource::Standalone;
        ref.Name = TrimNulls(obj->ChunkLabel);
        ref.Group = (int16_t)obj->MasterID;
        ref.SubIndex = obj->SubIndex;
        ref.Person = obj->ObjectType == Chunks::OBJDType::Person;
        ref.GlobalSimObject = IsTS1GlobalDefinition(*obj);
        if ((ref.Person || templateIndex) && !patched && !obj->RawData.empty()) {
            // The original scope 38 exposes the version followed by the OBJD
            // words. TemplateNPCs are also neighbor definitions, despite the
            // special authored type codes. Keep their existing classification.
            // The standalone index already has these unpatched resources open.
            constexpr size_t maxTemplateWordBytes = 128 * 1024;
            const size_t wordBytes = (obj->RawData.size() + 2) * sizeof(uint16_t);
            const bool extraTemplate = templateIndex && !ref.Person;
            if (extraTemplate && wordBytes > maxTemplateWordBytes - templateIndex->WordBytes) {
                ++templateIndex->BudgetSkipped;
            } else {
                try {
                    ref.PersonDefinition = CaptureDefinitionWords(*obj);
                    if (extraTemplate) {
                        ++templateIndex->Captured;
                        templateIndex->WordBytes += wordBytes;
                    }
                } catch (const std::bad_alloc&) { /* normal object resolution remains available */ }
            }
        }
        Cache.erase(obj->GUID);
        Entries[obj->GUID] = std::move(ref);
        if (obj->ObjectType == Chunks::OBJDType::Person) PersonGUIDs.insert(obj->GUID);
        n++;
    }
    return n;
}

// TS1(sims): see ContentManager.h
#if defined(ODH_VITA_TERRAIN_STRIPS)
size_t WorldObjectProvider::DropDecodedSprites(bool sourcedSweepFollows) {
#else
size_t WorldObjectProvider::DropDecodedSprites() {
#endif
    size_t bytes = 0;
    for (auto& f : OwnedIffs) {
        if (!f) continue;
#if defined(ODH_VITA_TERRAIN_STRIPS)
        // ReadMappedFile registers every sourced file with LiveSourced.
        // The following IFF sweep visits its SPR2 list directly. Detached
        // and in-memory object files still need the ordinary release here.
        if (sourcedSweepFollows && (!f->SourcePath.empty() || !f->HasChunkType("SPR2"))) continue;
#endif
        for (auto* c : f->SilentListAll()) {
            if (c->ChunkType != "SPR2" || !c->ChunkProcessed) continue;
            for (auto& fr : static_cast<Chunks::SPR2*>(c)->Frames) if (fr) bytes += fr->DropDecoded();
        }
    }
    if (getenv("SIM3DS_SPRDEBUG")) fprintf(stderr, "[sprites] %.1f MB of decoded object frames freed\n", bytes / 1048576.0);
    return bytes;
}

int WorldObjectProvider::ReleaseLoaded(const std::unordered_set<uint32_t>& keepGUIDs) {
    std::unordered_set<GameObjectResource*> keepRes;
    for (auto& kv : Cache) if (keepGUIDs.count((uint32_t)kv.first) && kv.second->Resource) keepRes.insert(kv.second->Resource);
    std::unordered_set<const void*> keepFiles;
    for (auto* r : keepRes) { keepFiles.insert(r->Iff); keepFiles.insert(r->Sprites); keepFiles.insert(r->Tuning); }
    for (auto it = Cache.begin(); it != Cache.end();) {
        if (keepRes.count(it->second->Resource)) ++it; else it = Cache.erase(it);
    }
    int released = 0;
    for (auto it = ProcessedFiles.begin(); it != ProcessedFiles.end();) {
        if (keepRes.count(it->second.get())) ++it; else { it = ProcessedFiles.erase(it); released++; }
    }
    OwnedIffs.erase(std::remove_if(OwnedIffs.begin(), OwnedIffs.end(), [&](const std::unique_ptr<IffFile>& f) { return !keepFiles.count(f.get()); }), OwnedIffs.end());
    OwnedOtfs.erase(std::remove_if(OwnedOtfs.begin(), OwnedOtfs.end(), [&](const std::unique_ptr<OTFFile>& f) { return !keepFiles.count(f.get()); }), OwnedOtfs.end());
    OwnedIffs.shrink_to_fit();
    OwnedOtfs.shrink_to_fit();
    return released;
}

// TS1(sims): FreeSO TS1ObjectProvider.Init — "var globalSims = Entries.Values.Where(x => x.GlobalSimObject);
// ControllerObjects.Clear(); ControllerObjects.AddRange(globalSims);" and PersonGUIDs.
void WorldObjectProvider::RebuildIndexes() {
    ControllerObjects.clear();
    PersonGUIDs.clear();
    for (auto& kv : Entries) {
        if (kv.second.GlobalSimObject) ControllerObjects.push_back((uint32_t)kv.first);
        if (kv.second.Person) PersonGUIDs.insert((uint32_t)kv.first);
    }
    std::sort(ControllerObjects.begin(), ControllerObjects.end(), [&](uint32_t left, uint32_t right) {
        const auto key = [&](uint32_t guid) {
            const auto order = Entries.at(guid).ControllerOrder;
            return std::tuple{order < 0, order, guid};
        };
        return key(left) < key(right);
    });
}

/// Scans every .iff in every archive for OBJD chunks. Slow, so the result is cached on disk.
/// TS1(sims): reads only each file's resource map and its OBJD chunks (IffFile::ReadFromFile "OBJD": ~20 KB
/// instead of the whole file; ~680 MB -> ~25 MB with the Complete Collection), in archive order so the SD card reads
/// forward. ScanProgress (if set) gets (files done, files total) for the loading screen.
static void HashDefinitionNumber(FSO::Files::Hash& hash, uint32_t value) {
    const uint8_t bytes[] = {
        uint8_t(value), uint8_t(value >> 8), uint8_t(value >> 16), uint8_t(value >> 24)
    };
    hash.Update(bytes, sizeof bytes);
}

// Asset lookup retains its own override rules. This sequence governs only the
// creation of global objects whose definitions are already in the index.
static std::vector<size_t> TS1ObjectArchiveRanks(const WorldObjectProvider& provider, const std::string& install) {
    using FSO::Files::TS1OrderedInstallDirectory;
    using FSO::Files::TS1VirtualPath;
    std::vector<size_t> ranks(provider.Archives.size(), provider.Archives.size());
    std::unordered_map<std::string, size_t> byPath;
    for (size_t i = 0; i < provider.Archives.size(); ++i)
        byPath.emplace(TS1VirtualPath(provider.RelativeToInstall(provider.Archives[i].Path)), i);
    size_t rank = 0;
    const auto registerArchive = [&](const std::string& path) {
        const auto found = byPath.find(TS1VirtualPath(path));
        if (found != byPath.end() && ranks[found->second] == ranks.size())
            ranks[found->second] = rank++;
    };
    registerArchive("GameData/Objects/Objects.far");
    if (FSO::Files::InstallDirExists(install + "/Downloads")) {
        for (const auto& entry : TS1OrderedInstallDirectory(install + "/Downloads")) {
            const auto path = "Downloads/" + entry.Name;
            if (entry.IsDir) {
                for (const auto& child : TS1OrderedInstallDirectory(install + "/" + path))
                    if (!child.IsDir) registerArchive(path + "/" + child.Name);
            } else {
                registerArchive(path);
            }
        }
    }
    constexpr const char* expansions[] = {
        "ExpansionPack/ExpansionPack.far", "ExpansionPack2/ExpansionPack2.far",
        "ExpansionPack3/ExpansionPack3.far", "ExpansionPack4/ExpansionPack4.far",
        "Deluxe/Deluxe.far", "ExpansionPack5/ExpansionPack5.far", "ExpansionPack6/ExpansionPack6.far",
        "ExpansionShared/ExpansionShared.far", "ExpansionPack7/ExpansionPack7.far"
    };
    for (const auto* path : expansions) registerArchive(path);
    for (auto& archiveRank : ranks)
        if (archiveRank == ranks.size()) archiveRank = rank++;
    return ranks;
}

static uint32_t TS1ControllerArchiveSignature(const WorldObjectProvider& provider, const std::string& install) {
    FSO::Files::Hash order;
    order.Init();
    for (const auto rank : TS1ObjectArchiveRanks(provider, install))
        HashDefinitionNumber(order, static_cast<uint32_t>(rank));
    return order.Digest();
}

uint32_t WorldObjectProvider::ScanArchives(ArchiveScanMode mode, const std::vector<std::vector<std::string>>& manifests,
                                           [[maybe_unused]] const decltype(Entries)* cachedIndex) {
    const bool verify = mode == ArchiveScanMode::Verify;
    const bool applyPatches = mode == ArchiveScanMode::ApplyPatches;
#if defined(__vita__)
    // The Vita already reads every OBJD to verify the index. Parse only the
    // indexed person files during verification, and only for the existing warm-up.
    const bool collectPeople = !applyPatches && FSO::Common::VitaVmMetadataTrace::WarmArchivedDefinitions;
    constexpr size_t wordBudget = 128 * 1024;
    size_t wordBytes = 0;
    std::unordered_set<const FarEntry*> personFiles;
    if (collectPeople && verify && cachedIndex) {
        try {
            for (const auto& item : *cachedIndex) {
                const auto& ref = item.second;
                if (!ref.Person || ref.FarIndex < 0 || size_t(ref.FarIndex) >= Archives.size()) continue;
                const auto& members = Archives[ref.FarIndex].EntriesByName;
                const auto member = members.find(ToLowerInvariant(ref.FileName + ".iff"));
                if (member != members.end()) personFiles.insert(&member->second);
            }
        } catch (const std::bad_alloc&) {
            personFiles.clear();
        }
    }
#endif
    const auto archiveRanks = verify ? std::vector<size_t>() : TS1ObjectArchiveRanks(*this, ContentManager->SimsCompleteDir);
    std::vector<std::tuple<size_t, size_t, size_t, uint32_t>> orderedControllers;
    FSO::Files::Hash definitions;
    definitions.Init();
    size_t total = 0, done = 0;
    for (auto& arch : Archives) for (auto& kv : arch.EntriesByName) if (EndsWith(kv.first, ".iff")) total++;
    for (size_t fi = 0; fi < Archives.size(); fi++) {
        auto& arch = Archives[fi];
        std::unordered_map<std::string, size_t> memberRanks;
        if (!verify)
            for (const auto& name : FSO::Files::TS1FarMemberOrder(manifests.at(fi)))
                memberRanks.emplace(name, memberRanks.size());
        std::vector<const FarEntry*> files;
        for (auto& kv : arch.EntriesByName) if (EndsWith(kv.first, ".iff")) files.push_back(&kv.second);
        std::sort(files.begin(), files.end(), [](const FarEntry* a, const FarEntry* b) { return a->DataOffset < b->DataOffset; });
        for (auto* fe : files) {
            done++;
            if (!verify && ScanProgress && (done % 16 == 0 || done == total)) ScanProgress(done, total);
            IffFile iff;
            const bool patched = applyPatches && PIFFRegistry::GetPIFFs(fe->Filename) != nullptr;
            if (!applyPatches) {
                HashDefinitionNumber(definitions, uint32_t(fi));
                HashDefinitionNumber(definitions, uint32_t(fe->DataOffset));
            }
            try {
                iff.ReadFromFile(arch.Path, fe->DataOffset, (uint32_t)fe->DataLength, true, patched ? nullptr : "OBJD");
                if (patched) iff.SetFilename(fe->Filename);
            } catch (...) {
                if (patched) throw;
                if (!applyPatches) HashDefinitionNumber(definitions, UINT32_MAX);
                continue;
            }
            if (!applyPatches) {
                // List<OBJD> consumes the raw bytes. Hash the same mapped data
                // before parsing it, including order and chunk boundaries.
                const auto chunks = iff.SilentListAll();
                const auto isDefinition = [](const auto* chunk) { return chunk->ChunkType == "OBJD"; };
                HashDefinitionNumber(definitions, uint32_t(std::count_if(chunks.begin(), chunks.end(), isDefinition)));
                for (const auto* chunk : chunks) {
                    if (!isDefinition(chunk)) continue;
                    HashDefinitionNumber(definitions, chunk->ChunkID);
                    HashDefinitionNumber(definitions, chunk->ChunkFlags);
                    HashDefinitionNumber(definitions, uint32_t(chunk->ChunkLabel.size()));
                    definitions.Update(reinterpret_cast<const uint8_t*>(chunk->ChunkLabel.data()),
                                       int32_t(chunk->ChunkLabel.size()));
                    HashDefinitionNumber(definitions, uint32_t(chunk->ChunkData.size()));
                    if (!chunk->ChunkData.empty())
                        definitions.Update(chunk->ChunkData, int32_t(chunk->ChunkData.size()));
                }
            }
#if defined(__vita__)
            if (verify && !personFiles.count(fe)) continue;
#else
            if (verify) continue;
#endif
            std::vector<Chunks::OBJD*> objs;
            try { objs = iff.List<Chunks::OBJD>(); }
            catch (std::exception& e) {
                if (patched) throw;
                fprintf(stderr, "[content] OBJD parse failed in %s: %s (file skipped)\n", fe->Filename.c_str(), e.what());
                continue;
            }
            for (size_t index = 0; index < objs.size(); ++index) {
                const auto* obj = objs[index];
#if defined(__vita__)
                if (collectPeople && obj->ObjectType == Chunks::OBJDType::Person &&
                    !PendingPersonWords.count(obj->GUID)) {
                    const auto& winners = verify ? *cachedIndex : Entries;
                    const auto winner = winners.find(obj->GUID);
                    const bool selected = verify
                        ? winner != winners.end() && winner->second.Person &&
                          winner->second.FarIndex == int32_t(fi) &&
                          ToLowerInvariant(winner->second.FileName + ".iff") == ToLowerInvariant(fe->Filename)
                        : winner == winners.end();
                    const size_t bytes = (obj->RawData.size() + 2) * sizeof(uint16_t);
                    if (selected && bytes <= wordBudget - wordBytes) {
                        try {
                            PendingPersonWords.emplace(obj->GUID, ArchivedPersonWords{fe, CaptureDefinitionWords(*obj)});
                            wordBytes += bytes;
                        } catch (const std::bad_alloc&) { /* the lot can still read this definition */ }
                    }
                }
                if (verify) continue;
#endif
                if (Entries.find(obj->GUID) != Entries.end()) continue; //first archive wins (base game before expansions)
                GameObjectReference ref;
                ref.ID = obj->GUID;
                ref.FileName = StripExtension(fe->Filename);
                ref.Source = GameObjectSource::Far;
                ref.Name = TrimNulls(obj->ChunkLabel);
                ref.Group = (int16_t)obj->MasterID;
                ref.SubIndex = obj->SubIndex;
                ref.EpObject = (fi != 0);
                ref.FarIndex = (int32_t)fi;
                // DVD Sims.exe 0x442bdf global-definition candidate rule.
                ref.GlobalSimObject = !obj->Disabled && IsTS1GlobalDefinition(*obj);
                ref.Person = obj->ObjectType == Chunks::OBJDType::Person;
                Entries[obj->GUID] = ref;
                if (ref.GlobalSimObject) {
                    const auto member = FSO::Files::TS1VirtualPath(fe->Filename);
                    orderedControllers.emplace_back(archiveRanks[fi], memberRanks.at(member), index, obj->GUID);
                }
            }
        }
    }
    std::sort(orderedControllers.begin(), orderedControllers.end());
    for (size_t rank = 0; rank < orderedControllers.size(); ++rank)
        Entries.at(std::get<3>(orderedControllers[rank])).ControllerOrder = static_cast<int32_t>(rank);
    return definitions.Digest();
}

// TS1(sims): "<install>/ExpansionPack/ExpansionPack.far" -> "ExpansionPack/ExpansionPack.far"
std::string WorldObjectProvider::RelativeToInstall(const std::string& path) const {
    const std::string& base = ContentManager->SimsCompleteDir;
    if (!base.empty() && path.size() > base.size() + 1 && path.compare(0, base.size(), base) == 0 && (path[base.size()] == '/' || path[base.size()] == '\\'))
        return path.substr(base.size() + 1);
    return path;
}

uint64_t WorldObjectProvider::ArchiveStamp() const {
#if defined(__vita__) || defined(__SWITCH__) || defined(__3DS__)
    // The SD filesystem has no reliable inode-change time. Verify only the
    // OBJD ranges before reusing the index, including after an off-device copy
    // that preserves modification dates. There is no reason to stat each FAR.
    return 0;
#else
    // Local filesystem identity is the quick check, not the reusable content
    // key. A copied installation can have different inode and timestamps.
    uint64_t stamp = 14695981039346656037ULL;
    const auto mix = [&stamp](uint64_t value) { stamp = (stamp ^ value) * 1099511628211ULL; };
    // Do not trust an older build's timestamp-only key on these filesystems.
#ifdef _WIN32
    mix(1);
#endif
    for (const auto& archive : Archives) {
#ifdef _WIN32
        const auto path = std::filesystem::u8path(archive.Path);
        HANDLE file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (file == INVALID_HANDLE_VALUE) return 0;
        FILE_BASIC_INFO dates {};
        BY_HANDLE_FILE_INFORMATION info {};
        const bool valid = GetFileInformationByHandle(file, &info) &&
            GetFileInformationByHandleEx(file, FileBasicInfo, &dates, sizeof dates);
        CloseHandle(file);
        if (!valid) return 0;
        mix(info.dwVolumeSerialNumber);
        mix(info.nFileIndexHigh);
        mix(info.nFileIndexLow);
        mix(info.nFileSizeHigh);
        mix(info.nFileSizeLow);
        mix(dates.LastWriteTime.QuadPart);
        mix(dates.ChangeTime.QuadPart);
        // A volume with coarse (or absent) change times cannot prove that
        // OBJD bytes are unchanged when a copy preserves the modification date.
        if (dates.ChangeTime.QuadPart % 10000000 == 0) return 0;
#else
        struct stat info {};
        if (stat(archive.Path.c_str(), &info) != 0) return 0;
        if (info.st_ino == 0 && info.st_mtime == 0 && info.st_ctime == 0) return 0;
        mix(info.st_dev);
        mix(info.st_ino);
        mix(info.st_size);
        mix(info.st_mtime);
        mix(info.st_ctime);
#if defined(__APPLE__)
        mix(info.st_mtimespec.tv_nsec);
        mix(info.st_ctimespec.tv_nsec);
#elif defined(__linux__) && !defined(__SWITCH__) && !defined(__vita__)
        mix(info.st_mtim.tv_nsec);
        mix(info.st_ctim.tv_nsec);
#endif
#endif
    }
    return stamp;
#endif
}

bool WorldObjectProvider::LoadCache(const std::string& path, uint64_t stamp) {
    std::vector<uint8_t> bytes;
    if (!ReadAllBytes(path, bytes) || bytes.empty() || bytes.back() != '\n') return false;
    std::string text(bytes.begin(), bytes.end());
    size_t pos = 0;
    bool headerOk = false;
    unsigned rowCount = 0;
    unsigned definitionDigest = 0;
    unsigned long long cachedStamp = 0;
    std::unordered_set<int32_t> controllerRanks;
    decltype(Entries) cachedEntries;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        std::string line = text.substr(pos, nl - pos);
        pos = nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (!headerOk) {
            unsigned count = 0, layout = 0, controllerOrderSignature = 0;
            if (std::sscanf(line.c_str(), "STOC7 %u %x %u %x %llx %x",
                            &count, &layout, &rowCount, &definitionDigest, &cachedStamp, &controllerOrderSignature) != 6 ||
                count != Archives.size() || layout != ArchiveLayout || rowCount == 0 ||
                controllerOrderSignature != TS1ControllerArchiveSignature(*this, ContentManager->SimsCompleteDir))
                return false;
            for (size_t i = 0; i < count; i++) {
                size_t nl2 = text.find('\n', pos);
                if (nl2 == std::string::npos) return false;
                std::string ap = text.substr(pos, nl2 - pos);
                pos = nl2 + 1;
                if (!ap.empty() && ap.back() == '\r') ap.pop_back();
                if (ap != RelativeToInstall(Archives[i].Path)) return false;
            }
            headerOk = true;
            continue;
        }
        // GUID, FAR index, member name, group, subindex, flags, controller rank, label.
        std::vector<std::string> cols;
        size_t s = 0;
        while (true) {
            size_t t = line.find('\t', s);
            cols.push_back(line.substr(s, (t == std::string::npos) ? std::string::npos : t - s));
            if (t == std::string::npos) break;
            s = t + 1;
        }
        if (cols.size() < 8 || cachedEntries.size() >= rowCount) return false;
        GameObjectReference ref;
        ref.ID = (uint64_t)strtoull(cols[0].c_str(), nullptr, 16);
        ref.FarIndex = atoi(cols[1].c_str());
        ref.FileName = cols[2];
        ref.Group = (int16_t)atoi(cols[3].c_str());
        ref.SubIndex = (int16_t)atoi(cols[4].c_str());
        int flags = atoi(cols[5].c_str());
        ref.GlobalSimObject = (flags & 1) != 0;
        ref.Person = (flags & 2) != 0;
        char* rankEnd = nullptr;
        const auto order = strtol(cols[6].c_str(), &rankEnd, 10);
        if (rankEnd == cols[6].c_str() || *rankEnd || order < -1 ||
            order > std::numeric_limits<int32_t>::max() || (order >= 0 && unsigned(order) >= rowCount) ||
            ref.GlobalSimObject != (order >= 0) ||
            (order >= 0 && !controllerRanks.insert(static_cast<int32_t>(order)).second)) return false;
        ref.ControllerOrder = static_cast<int32_t>(order);
        ref.Name = cols[7];
        for (size_t c = 8; c < cols.size(); c++) ref.Name += "\t" + cols[c];
        ref.Source = GameObjectSource::Far;
        ref.EpObject = ref.FarIndex != 0;
        if (ref.FarIndex < 0 || static_cast<size_t>(ref.FarIndex) >= Archives.size() ||
            !Archives[ref.FarIndex].EntriesByName.count(ToLowerInvariant(ref.FileName) + ".iff") ||
            !cachedEntries.emplace(ref.ID, std::move(ref)).second) return false;
    }
    if (!headerOk || cachedEntries.size() != rowCount) return false;
    const bool needsVerification = stamp == 0 || cachedStamp != stamp;
    if (needsVerification && ScanArchives(ArchiveScanMode::Verify, {}, &cachedEntries) != definitionDigest) {
#if defined(__vita__)
        PendingPersonWords.clear();
#endif
        return false;
    }
    ArchiveDefinitions = definitionDigest;
    Entries = std::move(cachedEntries);
    if (needsVerification && stamp != 0) SaveCache(path, stamp);
    return true;
}

void WorldObjectProvider::SaveCache(const std::string& path, uint64_t stamp) {
    FILE* f = FSO::Files::SafeFile::BeginWrite(path); // FIX(sims) SAVE: a cut objects.cache = missing objects
    if (!f) return;
    fprintf(f, "STOC7 %u %08x %u %08x %016llx %08x\n", (unsigned)Archives.size(),
            (unsigned)ArchiveLayout, (unsigned)Entries.size(), (unsigned)ArchiveDefinitions,
            (unsigned long long)stamp, TS1ControllerArchiveSignature(*this, ContentManager->SimsCompleteDir));
    for (auto& a : Archives) fprintf(f, "%s\n", RelativeToInstall(a.Path).c_str());
    for (auto& kv : Entries) {
        auto& r = kv.second;
        if (r.Source != GameObjectSource::Far) continue;
        int flags = (r.GlobalSimObject ? 1 : 0) | (r.Person ? 2 : 0);
        fprintf(f, "%llX\t%d\t%s\t%d\t%d\t%d\t%d\t%s\n", (unsigned long long)r.ID, (int)r.FarIndex,
                r.FileName.c_str(), (int)r.Group, (int)r.SubIndex, flags, (int)r.ControllerOrder, r.Name.c_str());
    }
    FSO::Files::SafeFile::EndWrite(path, f);
}

IffFile* WorldObjectProvider::LoadIffFromArchives(const std::string& name, int32_t preferredFar) {
    std::string lname = ToLowerInvariant(name);
    auto tryArchive = [&](Archive& arch) -> IffFile* {
        auto it = arch.EntriesByName.find(lname);
        if (it == arch.EntriesByName.end()) return nullptr;
        // TS1(sims): only the chunks the VM needs are read now; sprites/bitmaps load on first use (IffFile::ReadFromFile)
        std::unique_ptr<IffFile> iff(new IffFile());
        iff->ReadFromFile(arch.Path, it->second.DataOffset, (uint32_t)it->second.DataLength, IffFile::DEFER_HEAVY_CHUNKS);
        iff->SetFilename(name);
        IffFile* result = iff.get();
        OwnedIffs.push_back(std::move(iff));
        return result;
    };
    if (preferredFar >= 0 && preferredFar < (int32_t)Archives.size()) {
        IffFile* r = tryArchive(Archives[preferredFar]);
        if (r != nullptr) return r;
    }
    for (auto& arch : Archives) {
        IffFile* r = tryArchive(arch);
        if (r != nullptr) return r;
    }
    return nullptr;
}

OTFFile* WorldObjectProvider::LoadOtfFromArchives(const std::string& name) {
    std::string lname = ToLowerInvariant(name);
    const auto rewrite = PIFFRegistry::GetOTFRewrite(name);
    if (!rewrite.empty()) {
        try {
            auto otf = std::make_unique<OTFFile>(rewrite);
            auto result = otf.get(); OwnedOtfs.push_back(std::move(otf)); return result;
        } catch (const std::exception& e) {
            throw std::runtime_error("OTF replacement failed: " + rewrite + ": " + e.what());
        }
    }
    for (auto& arch : Archives) {
        auto it = arch.EntriesByName.find(lname);
        if (it == arch.EntriesByName.end()) continue;
        try {
            std::vector<uint8_t> bytes = arch.Far->GetEntry(it->second);
            std::unique_ptr<OTFFile> otf(new OTFFile());
            otf->Read(bytes);
            OTFFile* result = otf.get();
            OwnedOtfs.push_back(std::move(otf));
            return result;
        } catch (...) {
            //if any issues occur loading an otf, just silently ignore it.
            return nullptr;
        }
    }
    return nullptr;
}

bool WorldObjectProvider::ReadCatalogObject(uint32_t guid, IffFile& iff, uint16_t& stringsId) {
    if (WithSprites || Cache.count(guid)) return false;
    const auto found = Entries.find(guid);
    if (found == Entries.end()) return false;
    const auto& ref = found->second;
    std::string path;
    int64_t offset = 0, length = 0;
    if (ref.Source == GameObjectSource::Standalone) {
        path = ref.FileName;
        const auto slash = path.find_last_of("/\\");
        if (PIFFRegistry::GetPIFFs(path.substr(slash == std::string::npos ? 0 : slash + 1))) return false;
        length = FSO::Files::FilePool::Size(path);
    } else if (ref.Source == GameObjectSource::Far && ref.FarIndex >= 0 &&
               size_t(ref.FarIndex) < Archives.size()) {
        const auto filename = ref.FileName + ".iff";
        if (PIFFRegistry::GetPIFFs(filename)) return false;
        const auto& archive = Archives[ref.FarIndex];
        const auto entry = archive.EntriesByName.find(ToLowerInvariant(filename));
        if (entry == archive.EntriesByName.end()) return false;
        path = archive.Path;
        offset = entry->second.DataOffset;
        length = entry->second.DataLength;
    } else return false;
    if (length <= 0 || length > UINT32_MAX) return false;
    iff.ReadCatalogFromFile(path, offset, uint32_t(length));
    for (auto* definition : iff.List<Chunks::OBJD>()) {
        if (definition->GUID == guid) {
            stringsId = definition->CatalogStringsID;
            return true;
        }
    }
    return false;
}

bool WorldObjectProvider::ReadIndexedPersonDefinitionWord(uint32_t guid, int16_t field, int16_t& value) const {
    if (field < 0 || Cache.count(guid)) return false;
    const auto found = Entries.find(guid);
    if (found == Entries.end() || !found->second.PersonDefinition) return false;
    const auto& ref = found->second;
    const auto resourceKey = ref.FarIndex < 0 ? ref.FileName : std::to_string(ref.FarIndex) + ":" + ref.FileName;
    if (ProcessedFiles.count(resourceKey)) return false;
    const auto& words = *ref.PersonDefinition;
    value = size_t(field) < words.size() ? int16_t(words[size_t(field)]) : 0;
    return true;
}

size_t WorldObjectProvider::PrepareArchivedPersonDefinitions(const std::vector<uint32_t>& guids) {
    struct Candidate { int32_t archive; const FarEntry* entry; uint32_t guid; };
    std::vector<Candidate> candidates;
    candidates.reserve(guids.size());
    size_t prepared = 0;
    for (const auto guid : guids) {
        const auto found = Entries.find(guid);
        if (found == Entries.end() || Cache.count(guid)) continue;
        const auto& ref = found->second;
        if (!ref.Person || ref.PersonDefinition || ref.Source != GameObjectSource::Far ||
            ref.FarIndex < 0 || size_t(ref.FarIndex) >= Archives.size()) continue;
        if (ProcessedFiles.count(std::to_string(ref.FarIndex) + ":" + ref.FileName)) continue;
        const auto filename = ref.FileName + ".iff";
        if (PIFFRegistry::GetPIFFs(filename)) continue;
        const auto& archive = Archives[ref.FarIndex];
        const auto entry = archive.EntriesByName.find(ToLowerInvariant(filename));
        if (entry == archive.EntriesByName.end() || entry->second.DataLength <= 0 ||
            uint64_t(entry->second.DataLength) > UINT32_MAX) continue;
#if defined(__vita__)
        const auto pending = PendingPersonWords.find(guid);
        if (pending != PendingPersonWords.end() && pending->second.Member == &entry->second) {
            found->second.PersonDefinition = std::move(pending->second.Words);
            PendingPersonWords.erase(pending);
            ++prepared;
            continue;
        }
#endif
        candidates.push_back({ref.FarIndex, &entry->second, guid});
    }
#if defined(__vita__)
    PendingPersonWords.clear();
#endif
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return std::tie(a.archive, a.entry->DataOffset, a.guid) < std::tie(b.archive, b.entry->DataOffset, b.guid);
    });
    for (size_t begin = 0; begin < candidates.size();) {
        const auto& first = candidates[begin];
        size_t end = begin + 1;
        while (end < candidates.size() && candidates[end].archive == first.archive && candidates[end].entry == first.entry) ++end;
        try {
            IffFile iff;
            iff.ReadFromFile(Archives[first.archive].Path, first.entry->DataOffset,
                uint32_t(first.entry->DataLength), true, "OBJD");
            for (const auto* obj : iff.List<Chunks::OBJD>()) {
                if (obj->ObjectType != Chunks::OBJDType::Person) continue;
                for (size_t i = begin; i < end; ++i) {
                    if (candidates[i].guid != obj->GUID) continue;
                    auto& ref = Entries.at(obj->GUID);
                    if (!ref.PersonDefinition) {
                        ref.PersonDefinition = CaptureDefinitionWords(*obj);
                        ++prepared;
                    }
                    break;
                }
            }
        } catch (const std::exception&) { /* normal resolution remains available */ }
        begin = end;
        FSO::Files::LoadProgress::Progress("Loading objects", begin, candidates.size());
    }
    return prepared;
}

std::optional<FSO::Files::FileReadRange> WorldObjectProvider::UnloadedObjectFile(
        uint32_t guid,size_t maxBytes) const {
    if (!maxBytes || Cache.count(guid)) return std::nullopt;
    const auto found=Entries.find(guid);
    if (found==Entries.end()) return std::nullopt;
    const auto& ref=found->second;
    const auto key=ref.FarIndex<0 ? ref.FileName : std::to_string(ref.FarIndex)+":"+ref.FileName;
    if (ProcessedFiles.count(key)) return std::nullopt;
    if (ref.Source!=GameObjectSource::Far) {
        const auto size=FSO::Files::FilePool::Size(ref.FileName);
        if (size>0 && uint64_t(size)<=maxBytes)
            return FSO::Files::FileReadRange{ref.FileName,0,size_t(size)};
        return std::nullopt;
    }
    const auto name=ToLowerInvariant(ref.FileName+".iff");
    const Archive* archive=nullptr;
    const auto match=[&](const Archive& value) {
        const auto entry=value.EntriesByName.find(name);
        if (entry==value.EntriesByName.end()) return false;
        archive=&value;
        return true;
    };
    if (ref.FarIndex>=0 && size_t(ref.FarIndex)<Archives.size()) match(Archives[ref.FarIndex]);
    if (!archive) for (const auto& value:Archives) if (match(value)) break;
    if (!archive) return std::nullopt;
    const auto& entry=archive->EntriesByName.at(name);
    if (entry.DataLength<=0 || uint64_t(entry.DataLength)>maxBytes) return std::nullopt;
    return FSO::Files::FileReadRange{archive->Path,entry.DataOffset,size_t(entry.DataLength)};
}

GameObject* WorldObjectProvider::Get(uint64_t id, bool ts1) {
    auto cached = Cache.find(id);
    if (cached != Cache.end()) return cached->second.get();

    auto refIt = Entries.find(id);
    if (refIt == Entries.end()) {
        //Failed to get Object ID (no resource)
        return nullptr;
    }
    GameObjectReference& reference = refIt->second;
    GameObjectResource* resource = nullptr;

    //if a file is processed but an object in it is not in the cache, it may have changed. check for it again!
    const std::string resourceKey = reference.FarIndex < 0 ? reference.FileName :
        std::to_string(reference.FarIndex) + ":" + reference.FileName;
    auto pf = ProcessedFiles.find(resourceKey);
    if (pf != ProcessedFiles.end()) resource = pf->second.get();

    if (resource == nullptr) {
        /** Better set this up! **/
        IffFile* sprites = nullptr;
        IffFile* iff = nullptr;
        OTFFile* tuning = nullptr;

        if (reference.Source == GameObjectSource::Far) {
            iff = LoadIffFromArchives(reference.FileName + ".iff", reference.FarIndex);
            if (iff == nullptr) return nullptr;
            iff->RuntimeInfo.Path = reference.FileName;
            if (WithSprites) {
                if (reference.EpObject) sprites = LoadIffFromArchives(reference.FileName + ".iff", reference.FarIndex);
                else sprites = LoadIffFromArchives(reference.FileName + ".spf", reference.FarIndex);
            }
            tuning = LoadOtfFromArchives(reference.FileName + ".otf");
        } else {
            std::unique_ptr<IffFile> loose;
            // FIX(sims) memory: read-only with deferred chunks (character files: the strings of all 20 languages
            // and the portraits stayed in memory, ~6 MB for a neighbourhood); see IffFile::DetachSource for rewrites
            try { loose = IffFile::OpenReadOnly(reference.FileName); } catch (...) { return nullptr; }
            iff = loose.get();
            OwnedIffs.push_back(std::move(loose));
            iff->RuntimeInfo.Path = reference.FileName;
            iff->RuntimeInfo.State = FSO::Files::Formats::IFF::IffRuntimeState::Standalone;
        }

        iff->RuntimeInfo.UseCase = FSO::Files::Formats::IFF::IffUseCase::Object;
        if (sprites != nullptr) sprites->RuntimeInfo.UseCase = FSO::Files::Formats::IFF::IffUseCase::ObjectSprites;

        std::unique_ptr<GameObjectResource> res(new GameObjectResource(iff, sprites, tuning, reference.FileName, ts1));
        resource = res.get();
        ProcessedFiles[resourceKey] = std::move(res);
        FSO::Files::LoadProgress::Progress("Loading objects", ProcessedFiles.size(), 0); // TS1(sims)
    }

    for (auto* objd : resource->MainIff()->List<Chunks::OBJD>()) {
        const auto winner = Entries.find(objd->GUID);
        if (winner == Entries.end() || winner->second.FileName != reference.FileName ||
            winner->second.FarIndex != reference.FarIndex) continue;
        if (Cache.find(objd->GUID) != Cache.end()) continue;
        // Lot preloading and restoration can populate the shared cache with
        // a non-TS1 lookup first. Identify TS1 wardrobe data by its source.
        if (objd->ObjectType == Chunks::OBJDType::Person && reference.FarIndex >= 0 &&
            ToLowerInvariant(RelativeToInstall(Archives[reference.FarIndex].Path)) == "expansionpack7/expansionpack7.far") {
            auto body = resource->Get<Chunks::STR>(objd->BodyStringID);
            if (body && !body->AddedByPatch && body->RuntimeInfo == FSO::Files::Formats::IFF::ChunkRuntimeState::Normal &&
                resource->MainIff()->RuntimeInfo.Patches.empty())
                body->UseBaseNpcAppearance = true;
        }
        std::unique_ptr<GameObject> item(new GameObject());
        item->GUID = objd->GUID;
        item->OBJ = objd;
        item->Resource = resource;
        Cache[item->GUID] = std::move(item);
    }
    //0x3BAA9787
    cached = Cache.find(id);
    if (cached == Cache.end()) {
        //Failed to get Object ID from resource
        return nullptr;
    }
    return cached->second.get();
}

void WorldObjectProvider::AddObject(GameObject* obj) {
    AddObject(obj->Resource->MainIff(), obj->OBJ, -1);
}

void WorldObjectProvider::AddObject(IffFile* iff, Chunks::OBJD* obj, int32_t farIndex) {
    GameObjectSource source;
    switch (iff->RuntimeInfo.State) {
        case FSO::Files::Formats::IFF::IffRuntimeState::PIFFClone: source = GameObjectSource::PIFFClone; break;
        case FSO::Files::Formats::IFF::IffRuntimeState::Standalone: source = GameObjectSource::Standalone; break;
        default: source = GameObjectSource::Far; break;
    }
    GameObjectReference ref;
    ref.ID = obj->GUID;
    ref.FileName = iff->RuntimeInfo.Path;
    ref.Source = source;
    ref.Name = obj->ChunkLabel;
    ref.Group = (int16_t)obj->MasterID;
    ref.SubIndex = obj->SubIndex;
    ref.FarIndex = farIndex;
    ref.Person = obj->ObjectType == Chunks::OBJDType::Person;
    ref.GlobalSimObject = IsTS1GlobalDefinition(*obj);
    Entries[obj->GUID] = ref;
    Cache.erase(obj->GUID);
    if (ref.Person) PersonGUIDs.insert(obj->GUID); else PersonGUIDs.erase(obj->GUID);
}

void WorldObjectProvider::RemoveObject(uint32_t GUID) {
    Entries.erase(GUID);
    Cache.erase(GUID);
}

// Called only after the previous lot is closed. File provenance, rather than
// Source enum or GUID ranges, separates current residents from foreign caches.
void WorldObjectProvider::RemoveObjectsFromFiles(const std::vector<std::string>& paths) {
    for (const auto& path : paths) {
        for (auto it=Entries.begin();it!=Entries.end();) {
            if (it->second.FileName==path) {
                Cache.erase(it->first);auto saved=NeighbourhoodShadowedEntries.find(it->first);
                if(saved!=NeighbourhoodShadowedEntries.end()) {it->second=saved->second;NeighbourhoodShadowedEntries.erase(saved);++it;}
                else it=Entries.erase(it);
            }
            else ++it;
        }
        ProcessedFiles.erase(path);
    }
    RebuildIndexes();
}

void WorldObjectProvider::ResetFile(IffFile* iff) {
    std::vector<uint64_t> ToRemove;
    for (auto& objt : Entries) {
        if (objt.second.FileName == iff->RuntimeInfo.Path) ToRemove.push_back(objt.first);
    }
    for (auto guid : ToRemove) Entries.erase(guid);

    //add all OBJDs
    auto list = iff->List<Chunks::OBJD>();
    for (auto* obj : list) AddObject(iff, obj, -1);
}

// ---------------------------------------------------------------- WorldGlobalProvider

void WorldGlobalProvider::Init() {
    Cache.clear();
    OwnedResources.clear();
    OwnedIffs.clear();
    OwnedOtfs.clear();
    CurvesLoaded = false;
    Autonomy = {};
    MotiveDecay = {};
    Environment = {};
    GlobalFar.reset();
    GlobalEntries.clear();
    const std::string& base = ContentManager->SimsCompleteDir;
    std::string farPath = base + "/GameData/Global/Global.far";
    if (DirectoryExists(base + "/GameData/Global") && FileExists(farPath)) {
        try {
            GlobalFar.reset(new FAR1Archive(farPath, false));
            for (auto& entry : GlobalFar->GetAllFarEntries()) {
                GlobalEntries[ToLowerInvariant(entry.Filename)] = entry;
            }
        } catch (...) {
            GlobalFar.reset();
        }
    }
}

// TS1(sims): FreeSO WorldGlobalProvider.InitCurves / CurveFromSTR.
void WorldGlobalProvider::InitCurves() {
    if (CurvesLoaded) return;
    AutonomyTunings autonomy;
    std::array<MotiveDecayTunings, 3> motiveDecay;
    FSO::Common::TS1::EnvironmentTunings environment;
    auto global = Get("global", true);
    // The DVD registers these named properties with constructor defaults, then
    // reads Global FCNS#2. Read once with the curves, from the same resource.
    if (global && global->Resource) {
        if (auto tuning = global->Resource->Get<FSO::Files::Formats::IFF::Chunks::FCNS>(2)) {
            for (const auto& record : tuning->Values.records) {
                if (record.name == "min autonomy score for family") autonomy.FamilyMinimum = record.value;
                else if (record.name == "min autonomy score for visitors") autonomy.VisitorMinimum = record.value;
                else if (record.name == "min autonomy score for sitting") autonomy.SittingMinimum = record.value;
                else if (record.name == "functional distance attenuation") autonomy.FunctionalDistanceAttenuation = record.value;
                else if (record.name == "random selection count") {
                    if (double(record.value) < std::numeric_limits<int>::min() ||
                        double(record.value) > std::numeric_limits<int>::max())
                        throw std::runtime_error("Autonomy random selection count exceeds integer bounds");
                    autonomy.RandomSelectionCount = static_cast<int>(record.value);
                }
            }
        }
    }

    if (global == nullptr || global->Resource == nullptr) return;
    for (int species = 0; species < 3; ++species) {
        const uint16_t id = species == 0 ? 1 : (species == 1 ? 5 : 6);
        auto chunk = global->Resource->Get<FSO::Files::Formats::IFF::Chunks::FCNS>(id);
        if (!chunk) continue;
        auto& t = motiveDecay[species];
        for (const auto& record : chunk->Values.records) {
            const auto& key = record.name; const auto value = record.value;
            auto integer = [&] {
                if (double(value) < std::numeric_limits<int>::min() || double(value) > std::numeric_limits<int>::max())
                    throw std::runtime_error("Motive tuning exceeds integer bounds");
                return int(value);
            };
            if (key == "energy span") t.EnergySpan = value;
            else if (key == "wake hours") t.WakeHours = integer();
            else if (key == "wake hour") t.WakeHour = integer();
            else if (key == "energy drift") t.EnergyDrift = value;
            else if (key == "hunger to bladder multiplier") t.HungerToBladder = value;
            else if (key == "comfort decrement active") t.ComfortActive = value;
            else if (key == "comfort decrement lazy") t.ComfortLazy = value;
            else if (key == "hunger decrement ratio") t.HungerRatio = value;
            else if (key == "social decrement base") t.SocialBase = value;
            else if (key == "social decrement multiplier") t.SocialMultiplier = value;
            else if (key == "ent decrement, awake") t.FunAwake = value;
            else if (key == "ent multiplier, asleep") t.FunAsleepMultiplier = value;
            else if (key == "hyg decrement, awake") t.HygieneAwake = value;
            else if (key == "hyg decrement, asleep") t.HygieneAsleep = value;
            else if (key == "bladder decrement, awake") t.BladderAwake = value;
            else if (key == "bladder decrement, asleep") t.BladderAsleep = value;
        }
    }
    if (motiveDecay[0].WakeHours == 0 || motiveDecay[0].WakeHours == 24)
        throw std::runtime_error("Human motive tuning has zero awake or sleep span");

    if (auto chunk = global->Resource->Get<FSO::Files::Formats::IFF::Chunks::FCNS>(3)) {
        for (const auto& r : chunk->Values.records) {
            const auto& key = r.name; const auto value = r.value;
            if (key == "object light contribution factor") environment.ObjectLightFactor = value;
            else if (key == "area clip to score") environment.AreaClip = value;
            else if (key == "area score for zero tiles") environment.AreaZero = value;
            else if (key == "area score for clip tile") environment.AreaFull = value;
            else if (key == "light score for 0.0") environment.LightZero = value;
            else if (key == "light score for 1.0") environment.LightFull = value;
            else if (key == "room impact effective area min") environment.ImpactAreaMin = value;
            else if (key == "room impact effective area max") environment.ImpactAreaMax = value;
            else if (key == "room impact multiplier") environment.ImpactMultiplier = value;
            else if (key == "outdoor room impact factor") environment.OutdoorImpactFactor = value;
            else if (key == "outdoor good object count factor") environment.OutdoorGoodFactor = value;
            else if (key == "outdoor object divisor") environment.OutdoorDivisor = value;
            else if (key == "outdoor daylight bonus") environment.OutdoorDay = value;
            else if (key == "outdoor dawn/dusk bonus") environment.OutdoorTwilight = value;
            else if (key == "outdoor nighttime bonus") environment.OutdoorNight = value;
            else if (key == "floor score for 0%") environment.FloorZero = value;
            else if (key == "floor score for 100%") environment.FloorFull = value;
            else if (key == "wall score for 0%") environment.WallZero = value;
            else if (key == "wall score for 100%") environment.WallFull = value;
        }
    }
    auto curveFromSTR = [&](uint16_t id, bool cache) {
        std::vector<FSO::Common::TS1::TS1Curve> result;
        auto str = global->Resource->Get<FSO::Files::Formats::IFF::Chunks::STR>(id);
        if (str == nullptr) return result;
        auto length = str->Length();
        for (int32_t i = 0; i < length; i++) {
            result.emplace_back(str->GetString(i));
            if (cache) result.back().BuildCache(-100, 100);
        }
        return result;
    };
    InteractionScore = curveFromSTR(501, true);
    HappyWeight = curveFromSTR(502, true);
    InteractionScoreChild = curveFromSTR(503, true);
    HappyWeightChild = curveFromSTR(504, true);
    HouseScore = curveFromSTR(505, false);
    Autonomy = autonomy;
    MotiveDecay = motiveDecay;
    Environment = environment;
    CurvesLoaded = true;
}

GameGlobal* WorldGlobalProvider::Get(const std::string& filenameIn, bool ts1) {
    std::string filename = ToLowerInvariant(filenameIn);
    auto cached = Cache.find(filename);
    if (cached != Cache.end()) return cached->second.get();

    IffFile* iff = nullptr;

    if (!ts1) {
        std::string filepath = ContentManager->BasePath + "/objectdata/globals/" + filename + ".iff";
        //if we can't load this let it throw an exception...
        //probably sanity check this when we add user objects.
        if (FileExists(filepath)) {
            std::unique_ptr<IffFile> loose(new IffFile(filepath));
            iff = loose.get();
            OwnedIffs.push_back(std::move(loose));
        }
    }

    if (GlobalFar && iff == nullptr) {
        auto it = GlobalEntries.find(filename + ".iff");
        if (it != GlobalEntries.end()) {
            std::unique_ptr<IffFile> Giff(new IffFile());
            Giff->ReadFromFile(GlobalFar->Path(), it->second.DataOffset, (uint32_t)it->second.DataLength, IffFile::DEFER_HEAVY_CHUNKS); // TS1(sims)
            Giff->SetFilename(filename + ".iff");
            iff = Giff.get();
            OwnedIffs.push_back(std::move(Giff));
        }
    }

    OTFFile* otf = nullptr;
    {
        const auto replacement = PIFFRegistry::GetOTFRewrite(filename + ".otf");
        std::string otfPath = replacement.empty() ? ContentManager->BasePath + "/objectdata/globals/" + filename + ".otf" : replacement;
        if (FileExists(otfPath)) {
            try {
                std::unique_ptr<OTFFile> o(new OTFFile(otfPath));
                otf = o.get();
                OwnedOtfs.push_back(std::move(o));
            } catch (...) {
                if (!replacement.empty()) throw;
                // Original optional tuning remains optional.
            }
        } else if (!replacement.empty()) {
            throw std::runtime_error("OTF replacement unavailable: " + replacement);
        } else if (GlobalFar) {
            auto it = GlobalEntries.find(filename + ".otf");
            if (it != GlobalEntries.end()) {
                try {
                    std::vector<uint8_t> bytes = GlobalFar->GetEntry(it->second);
                    std::unique_ptr<OTFFile> o(new OTFFile());
                    o->Read(bytes);
                    otf = o.get();
                    OwnedOtfs.push_back(std::move(o));
                } catch (...) {}
            }
        }
    }

    if (iff == nullptr && otf == nullptr) return nullptr;

    std::unique_ptr<GameGlobalResource> resource(new GameGlobalResource(iff, otf));
    std::unique_ptr<GameGlobal> item(new GameGlobal());
    item->Resource = resource.get();
    OwnedResources.push_back(std::move(resource));
    GameGlobal* result = item.get();
    Cache[filename] = std::move(item);
    return result;
}

// ---------------------------------------------------------------- STUB providers

// HOOK(vitaboy): the avatar providers below delegate to the TS1 Vitaboy content
// (src/vitaboy/content/TS1AvatarProvider: Animation.far BCF/CFP/BMF via Animation.ndx, Skins/*.cmx/.skn/.bmp).
// When no TS1 avatar data is found (e.g. headless tests without GameData) the old placeholders are used.
static FSO::Content::TS1::TS1AvatarContent* VitaboyContent() {
    auto c = Content::Get();
    if (c->SimsCompleteDir.empty()) return nullptr;
    FSO::Content::TS1::TS1AvatarContent::SetBasePath(c->SimsCompleteDir);
    auto vb = FSO::Content::TS1::TS1AvatarContent::Get();
    return vb->EnsureInit() ? vb : nullptr;
}

FSO::Vitaboy::Animation* AvatarAnimationProvider::Get(const std::string& name) {
    if (auto vb = VitaboyContent()) return vb->BCF.GetAnimation(name); // HOOK(vitaboy): real TS1 skills (null when missing, as in C#)
    // STUB(3ds): fallback placeholder when no TS1 animation data is installed.
    std::string key = ToLowerInvariant(name);
    auto it = Cache.find(key);
    if (it != Cache.end()) return it->second.get();
    std::unique_ptr<FSO::Vitaboy::Animation> anim(new FSO::Vitaboy::Animation());
    anim->Name = StripExtension(name);
    FSO::Vitaboy::AnimationMotion motion;
    motion.FrameCount = 30; //placeholder length: one second at the VM tick rate
    anim->Motions.push_back(motion);
    auto* result = anim.get();
    Cache[key] = std::move(anim);
    return result;
}

FSO::Vitaboy::Appearance* AvatarAppearanceProvider::Get(const std::string& name) {
    if (auto vb = VitaboyContent()) return vb->BCF.GetAppearance(name); // HOOK(vitaboy): TS1 suits by name ("x.apr")
    std::string key = ToLowerInvariant(name);
    auto it = Cache.find(key);
    if (it != Cache.end()) return it->second.get();
    std::unique_ptr<FSO::Vitaboy::Appearance> apr(new FSO::Vitaboy::Appearance());
    apr->Name = name;
    auto* result = apr.get();
    Cache[key] = std::move(apr);
    return result;
}
FSO::Vitaboy::Appearance* AvatarAppearanceProvider::Get(uint64_t id) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%llX", (unsigned long long)id);
    return Get(std::string(buf));
}

FSO::Vitaboy::Outfit* AvatarOutfitProvider::Get(uint64_t id, bool) {
    // HOOK(vitaboy): TS1 outfits registered from body strings (TS1AvatarContent::RegisterOutfitFromBodyStrings)
    if (FSO::Content::TS1::TS1AvatarContent::IsTS1OutfitID(id)) {
        VitaboyContent(); // make sure the avatar content knows the install path before the outfit is bound
        if (auto oft = FSO::Content::TS1::TS1AvatarContent::Get()->GetOutfit(id)) return oft;
    }
    auto it = Cache.find(id);
    if (it != Cache.end()) return it->second.get();
    std::unique_ptr<FSO::Vitaboy::Outfit> oft(new FSO::Vitaboy::Outfit());
    oft->ID = id;
    auto* result = oft.get();
    Cache[id] = std::move(oft);
    return result;
}
FSO::Vitaboy::Outfit* AvatarOutfitProvider::Get(const std::string& name) {
    auto it = NameCache.find(name);
    if (it != NameCache.end()) return it->second.get();
    std::unique_ptr<FSO::Vitaboy::Outfit> oft(new FSO::Vitaboy::Outfit());
    oft->Name = name;
    auto* result = oft.get();
    NameCache[name] = std::move(oft);
    return result;
}

FSO::Vitaboy::Skeleton* AvatarSkeletonProvider::Get(const std::string& name) {
    if (auto vb = VitaboyContent()) { // HOOK(vitaboy): "adult.skel" / "child.skel" from Animation.far
        if (auto skel = vb->BCF.GetSkeleton(name)) return skel;
    }
    auto it = Cache.find(name);
    if (it != Cache.end()) return it->second.get();
    std::unique_ptr<FSO::Vitaboy::Skeleton> skel(new FSO::Vitaboy::Skeleton());
    skel->Name = name;
    auto* result = skel.get();
    Cache[name] = std::move(skel);
    return result;
}

// ---------------------------------------------------------------- Content

Content::Content() {
    WorldObjects.reset(new WorldObjectProvider(this));
    WorldObjectGlobals.reset(new WorldGlobalProvider(this));
    WorldWalls.reset(new WorldWallProvider(this));
    WorldFloors.reset(new WorldFloorProvider(this));
    WorldRoofs.reset(new WorldRoofProvider());
    AvatarAnimations.reset(new AvatarAnimationProvider());
    AvatarAppearances.reset(new AvatarAppearanceProvider());
    AvatarOutfits.reset(new AvatarOutfitProvider());
    AvatarSkeletons.reset(new AvatarSkeletonProvider());
    AvatarPurchasables.reset(new AvatarPurchasableProvider());
    GlobalTuning.reset(new GlobalTuningProvider());
    WorldCatalog.reset(new WorldObjectCatalog());
}

Content* Content::Get() {
    if (!Instance) Instance.reset(new Content());
    return Instance.get();
}

IffFile* Content::GetFameResource() {
    if (!FameResourceChecked) {
        FameResourceChecked = true;
        const auto path = WorldContentFiles::Find(SimsCompleteDir, "GameData/fame.iff");
        if (!path.empty()) {
            try {
                FameResource = std::make_unique<IffFile>(path);
            } catch (const std::exception&) {
                // Fame is optional in installations without Superstar.
            }
        }
    }
    return FameResource.get();
}

const TS1FameTuning& Content::GetFameTuning() {
    if (FameTuning) return *FameTuning;
    FameTuning = std::make_unique<TS1FameTuning>();
    auto fame = GetFameResource();
    if (!fame) return *FameTuning;

    auto integers = [&](uint16_t id) {
        std::vector<int32_t> values;
        if (auto strings = fame->Get<Chunks::STR>(id))
            for (int i = 0; i < strings->Length(); ++i)
                values.push_back(std::atoi(strings->GetString(i).c_str()));
        return values;
    };
    FameTuning->FriendPowerNeeded = integers(4);
    FameTuning->ScoreNeeded = integers(5);
    if (auto strings = fame->Get<Chunks::STR>(6)) {
        for (int i = 0; i < strings->Length(); ++i) {
            std::vector<int32_t> skills;
            const auto row = strings->GetString(i);
            size_t first = 0;
            while (first <= row.size()) {
                const auto comma = row.find(',', first);
                skills.push_back(std::atoi(row.c_str() + first));
                if (comma == std::string::npos) break;
                first = comma + 1;
            }
            FameTuning->SkillsNeeded.push_back(std::move(skills));
        }
    }
    return *FameTuning;
}

void Content::Init(const std::string& simsCompleteDir, const std::string& cacheDir, const std::string& resourcePatchDir) {
    using FSO::Files::LoadProgress; // TS1(sims): step log + loading-screen progress
    Content* c = Get();
    c->SimsCompleteDir = simsCompleteDir;
    c->FameResource.reset();
    c->FameResourceChecked = false;
    c->FameTuning.reset();
    c->BasePath = simsCompleteDir;
    c->ResourcePatchDir = resourcePatchDir;
    // Content::Init is a boot boundary, never a live-VM patch operation.
    // Registries precede all resource decoding and cached-definition consumers.
    PIFFRegistry::Init(resourcePatchDir);
    c->CacheDir = cacheDir.empty() ? simsCompleteDir : cacheDir;
    FSO::Content::TS1::TS1AvatarContent::CacheDir = c->CacheDir; // TS1(sims): cmxnames.cache
    FSO::Files::InstallDirCache::File = c->CacheDir + "/dirs.cache"; // TS1(sims) hardware pass: directory listings
    FSO::Files::InstallDirCache::Root = simsCompleteDir;
    LoadProgress::Step("content: Global.far");
    c->WorldObjectGlobals->Init();
    LoadProgress::Step("content: object archives + index");
    c->WorldObjects->ScanProgress = [](size_t done, size_t total) { LoadProgress::Progress("Indexing objects (first run only)", done, total); };
    c->WorldObjects->Init(false);
    c->WorldObjects->ScanProgress = nullptr;
    {   // TS1(sims) hardware pass: the archive list keys <cache>/avatars.cache (the avatar file index, TS1AvatarProvider)
        std::string sig;
        for (auto& a : c->WorldObjects->Archives) sig += c->WorldObjects->RelativeToInstall(a.Path) + "|";
        FSO::Content::TS1::TS1AvatarContent::InstallSignature = sig;
    }
    LoadProgress::Step("content: walls");
    c->WorldWalls->Init();   // walls.iff + Build.iff + Walls/*.wll (VMWorldActivator.BuildWallDict needs DynamicWallFromID)
    LoadProgress::Step("content: floors");
    c->WorldFloors->Init();  // floors.iff + Build.iff + Floors/*.flr
    // TS1(sims): neighbourhood + careers. LoadCharacters registers UserData/Characters/User*.iff with
    // WorldObjects (FreeSims: "todo: manage avatar iffs here").
    LoadProgress::Step("content: characters");
    c->Neighborhood.reset(new TS1::TS1NeighborhoodProvider(c));
    c->Neighborhood->LoadCharacters();
    c->WorldObjects->RebuildIndexes(); // TS1(sims): characters/templates are persons too
    LoadProgress::Step("content: careers");
    c->Jobs.reset(new TS1::TS1JobProvider(c));
    c->Jobs->Init();
    FSO::Files::InstallDirCache::Save();
    LoadProgress::Step("content: ready");
}

}}
