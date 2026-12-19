/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// TS1(sims): see TS1FamilyImport.h.
#include "content/TS1FamilyImport.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "content/TS1NeighbourhoodWriter.h"
#include "content/WorldContentFiles.h"
#include "files/LotRezoneTransaction.h"
#include "files/formats/iff/IffRawFile.h"
#include "files/formats/iff/chunks/NBRS.h"
#include "files/formats/iff/chunks/NGBH.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "files/formats/iff/chunks/OBJM.h"
#include "files/formats/iff/chunks/HOUS.h"
#include "files/formats/iff/chunks/SIMI.h"
#include "files/formats/iff/chunks/STR.h"
#include "core/io.h"
#include "linux_text_codec.hpp"
#ifndef __3DS__
#include "odh/host_filesystem.hpp"
#endif
#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

namespace FSO { namespace Content { namespace TS1 {

using FSO::Files::Formats::IFF::Chunks::GTAB;
using FSO::Files::Formats::IFF::Chunks::InventoryItem;
using FSO::Files::Formats::IFF::Chunks::NBRS;
using FSO::Files::Formats::IFF::Chunks::NGBH;
using FSO::Files::Formats::IFF::Chunks::Neighbour;
using FSO::Files::Formats::IFF::Chunks::OBJD;
using FSO::Files::Formats::IFF::Chunks::OBJDType;
using FSO::Files::Formats::IFF::Chunks::STR;
using FSO::Files::Formats::IFF::Chunks::STRLangCode;

static std::string Lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }
static int32_t LE32(const std::vector<uint8_t>& d, size_t at) { return at + 4 <= d.size() ? (int32_t)(d[at] | (d[at + 1] << 8) | (d[at + 2] << 16) | ((uint32_t)d[at + 3] << 24)) : 0; }
static void SetLE32(std::vector<uint8_t>& d, size_t at, int32_t v) { if (at + 4 <= d.size()) { d[at] = (uint8_t)v; d[at + 1] = (uint8_t)(v >> 8); d[at + 2] = (uint8_t)(v >> 16); d[at + 3] = (uint8_t)(v >> 24); } }
static bool Exists(const std::string& p) { struct stat info; return stat(p.c_str(), &info) == 0 && S_ISREG(info.st_mode); }
static std::string Pad2(int32_t n) { char b[16]; snprintf(b, sizeof b, "%02d", n); return b; }

static bool ParseNBRS(const std::vector<uint8_t>& data, NBRS& out) {
    st::Reader r(data, st::Endian::Little);
    try { out.Read(nullptr, r); } catch (...) { return false; }
    return true;
}

// A consumed installer receipt authorizes only the exact installed FAM. It
// does not authorize restoring deleted/moved families or replacing edited lots.
static bool TrustedInstallerFamily(const TS1FamFile& fam, const std::string& root) {
    if (root.empty()) return false;
    auto slash = fam.Path.find_last_of("/\\");
    auto name = fam.Path.substr(slash == std::string::npos ? 0 : slash + 1);
    if (Lower(name).size() >= 8 && Lower(name).substr(name.size() - 8) == ".applied") name.resize(name.size() - 8);
    if (Lower(name).size() < 4 || Lower(name).substr(name.size() - 4) != ".fam") return false;
    std::vector<uint8_t> actual, installed;
    return RawIff::ReadFile(fam.Path, actual) &&
        RawIff::ReadFile(root + "/TemplateFamilyUnleashed/" + name, installed) && actual == installed;
}

static bool PublishInstallerHouse(const std::string& userDir, const TS1FamFile& fam,
        int32_t house, const std::string& root, bool allowMissing, TS1FamilyImport::Result& result) {
    if (house <= 0 || fam.HouseChunks.empty()) return true;
    const auto name = "House" + Pad2(house) + ".iff";
    const auto path = userDir + "/Houses/" + name;
    struct stat info;
#if defined(__linux__) || defined(__APPLE__)
    const auto inspect = [](const std::string& p, struct stat& st) { return lstat(p.c_str(), &st); };
#else
    const auto inspect = [](const std::string& p, struct stat& st) { return stat(p.c_str(), &st); };
#endif
    if (inspect(path, info) != 0) {
        if (errno != ENOENT) { result.Error = "cannot inspect " + path; return false; }
        if (!allowMissing) return true; // absence after a consumed receipt is the player's state
        if (!RawIff::WriteFileAtomic(path, RawIff::Build(fam.HouseChunks))) {
            result.Error = "cannot write " + path; return false;
        }
        result.Files.push_back(path); return true;
    }
    if (!S_ISREG(info.st_mode)) { result.Error = "family house is not a local file: " + path; return false; }
    if (house != fam.HouseNumber || !TrustedInstallerFamily(fam, root)) return true;
    std::vector<uint8_t> current;
    if (!RawIff::ReadFile(path, current)) { result.Error = "cannot read " + path; return false; }
    const auto desired = RawIff::Build(fam.HouseChunks);
    if (current == desired) return true;
    bool untouched = false;
    for (const auto& source : {root + "/TemplateCommunity/" + name, root + "/TemplateUserData/Houses/" + name}) {
        std::vector<uint8_t> bytes;
        if (RawIff::ReadFile(source, bytes) && bytes == current) untouched = true;
    }
    if (!untouched) return true;
    // Keep a permanent, independently readable preimage. SafeFile's rotating
    // .bak belongs to its atomic write and is removed after successful commit.
    const auto backup = path + ".pre-family-template";
    if (inspect(backup, info) == 0) {
        std::vector<uint8_t> bytes;
        if (!S_ISREG(info.st_mode) || !RawIff::ReadFile(backup, bytes) || bytes != current) {
            result.Error = "conflicting family house preimage: " + backup; return false;
        }
    } else {
        if (errno != ENOENT || !RawIff::WriteFileAtomic(backup, current)) {
            result.Error = "cannot preserve " + backup; return false;
        }
    }
    std::vector<uint8_t> preserved, reread;
    if (!RawIff::ReadFile(backup, preserved) || preserved != current ||
        !RawIff::ReadFile(path, reread) || reread != current) {
        result.Error = "family house changed before installer repair: " + path; return false;
    }
    if (!RawIff::WriteFileAtomic(path, desired)) { result.Error = "cannot write " + path; return false; }
    result.Files.push_back(backup); result.Files.push_back(path); return true;
}

// A receipt is evidence of work already committed, never a queue to replay.
// Verify the exact current household before repairing only its untouched lot.
static TS1FamilyImport::Result RepairAppliedHouse(const std::string& userDir,
        const TS1FamFile& fam, const std::string& root) {
    TS1FamilyImport::Result result; result.Ok = result.Skipped = true;
    if (fam.HouseNumber <= 0 || !TrustedInstallerFamily(fam, root)) return result;
    std::vector<uint8_t> bytes; std::vector<RawIffChunk> chunks;
    if (!RawIff::ReadFile(userDir + "/Neighborhood.iff", bytes) || !RawIff::Parse(bytes, chunks)) {
        result.Ok = false; result.Error = "cannot read neighbourhood for family house repair"; return result;
    }
    NBRS nbrs; bool haveNbrs = false;
    for (const auto& chunk : chunks) if (chunk.Type == "NBRS" && !haveNbrs) haveNbrs = ParseNBRS(chunk.Data, nbrs);
    if (!haveNbrs) { result.Ok = false; result.Error = "bad NBRS for family house repair"; return result; }
    std::set<uint32_t> expected;
    for (const auto& member : fam.Members) {
        if (!nbrs.DefaultNeighbourByGUID.count(member.GUID)) return result;
        expected.insert(member.GUID);
    }
    bool exact = false;
    for (const auto& chunk : chunks) {
        if (chunk.Type != "FAMI" || LE32(chunk.Data, 12) != fam.HouseNumber ||
            LE32(chunk.Data, 36) != int32_t(expected.size()) || chunk.Data.size() < 40 + 4 * expected.size()) continue;
        std::set<uint32_t> actual;
        for (size_t i = 0; i < expected.size(); ++i) actual.insert(uint32_t(LE32(chunk.Data, 40 + 4 * i)));
        if (actual == expected) { exact = true; result.FamilyID = int16_t(chunk.ID); break; }
    }
    if (!exact) return result;
    // A roster alone is insufficient: all imported person definitions must
    // still exist. Never recreate or reset a character from a consumed receipt.
    for (auto guid : expected) {
        const auto matches = std::count_if(nbrs.Entries.begin(), nbrs.Entries.end(), [guid](const std::unique_ptr<Neighbour>& n) {
            return n->Unknown1 == 1 && n->GUID == guid;
        });
        if (matches != 1) return result;
        const auto* neighbour = nbrs.NeighbourByID.at(nbrs.DefaultNeighbourByGUID.at(guid));
        if (neighbour->Name.empty() || neighbour->Name.find_first_of("/\\") != std::string::npos) return result;
        const auto file = WorldContentFiles::Find(userDir + "/Characters", neighbour->Name + ".iff");
        std::vector<uint8_t> data; std::vector<RawIffChunk> character;
        if (file.empty() || !RawIff::ReadFile(file, data) || !RawIff::Parse(data, character)) return result;
        size_t definitions = 0;
        for (const auto& chunk : character) if (chunk.Type == "OBJD" && chunk.Data.size() >= 32 &&
            uint32_t(LE32(chunk.Data, 28)) == guid) ++definitions;
        if (definitions != 1) return result;
    }
    result.HouseNumber = fam.HouseNumber;
    result.Ok = PublishInstallerHouse(userDir, fam, fam.HouseNumber, root, false, result);
    result.Skipped = result.Files.empty(); return result;
}

// A rebound family export embeds the original house records first. The
// later FAMI belongs to the exported Sims when Gtab maps the embedded
// roster to it. Single-family exports and installer files keep their
// existing interpretation.
static const RawIffChunk* SelectFamilyRecord(std::vector<RawIffChunk>& chunks) {
    std::vector<const RawIffChunk*> records;
    for (const auto& chunk : chunks)
        if (chunk.Type == "FAMI") records.push_back(&chunk);
    if (records.empty()) return nullptr;
    const auto* embedded = records.front();
    const auto* mapping = RawIff::Find(chunks, "Gtab", 1);
    if (records.size() == 1 || !mapping) return embedded;

    GTAB aliases;
    st::Reader input(mapping->Data, st::Endian::Little);
    try { aliases.Read(nullptr, input); } catch (...) { return nullptr; }

    const auto roster = [](const RawIffChunk& record) {
        std::set<uint32_t> guids;
        const auto count = LE32(record.Data, 36);
        if (record.Data.size() < 40 || count <= 0 ||
            size_t(count) > (record.Data.size() - 40) / 4) return guids;
        for (int32_t i = 0; i < count; ++i)
            guids.insert(uint32_t(LE32(record.Data, 40 + 4 * size_t(i))));
        if (guids.size() != size_t(count) || guids.count(0)) guids.clear();
        return guids;
    };
    const int32_t house = LE32(embedded->Data, 12);
    const auto original = roster(*embedded);
    if (house <= 0 || original.empty()) return nullptr;
    std::set<uint32_t> rebound;
    for (const auto guid : original) {
        const auto replacement = aliases.Resolve(guid);
        if (original.count(replacement) || !rebound.insert(replacement).second) return nullptr;
    }

    const RawIffChunk* selected = nullptr;
    for (const auto* record : records) {
        if (record == embedded || LE32(record->Data, 12) != house || roster(*record) != rebound) continue;
        if (selected) return nullptr;
        selected = record;
    }
    return selected;
}

// The DVD pairs each FINV row position with EXPi's member IDs. The short
// inside the row is a source-neighborhood ID, not a destination identity.
static bool ReadFamilyInventory(std::vector<RawIffChunk>& chunks, TS1FamFile& family) {
    const auto* inventory = RawIff::Find(chunks, "FINV", 2);
    if (!inventory) return true;
    const auto& data = inventory->Data;
    if (data.size() < 16 || LE32(data, 4) < 0x40 ||
        std::memcmp(data.data() + 8, "VNIF", 4) != 0) return false;
    const int32_t count = LE32(data, 12);
    if (count < 0 || count > 8 || size_t(count) > family.Members.size()) return false;
    if (!count) return data.size() == 16;
    const auto* expansion = RawIff::Find(chunks, "EXPi", 0);
    if (!expansion || expansion->Data.size() < 14 + 2 * size_t(count)) return false;
    const auto& ids = expansion->Data;
    if (uint16_t(ids[12] | (ids[13] << 8)) != uint16_t(family.FamilyID)) return false;

    st::Reader reader(data, st::Endian::Little);
    reader.Skip(16);
    try {
        for (int32_t i = 0; i < count; ++i) {
            if (reader.ReadUInt32() != 1) return false;
            reader.ReadInt16();
            const int32_t itemCount = reader.ReadInt32();
            if (itemCount < 0 || size_t(itemCount) > size_t(reader.Length() - reader.Position()) / 10)
                return false;
            const size_t idOffset = 14 + 2 * size_t(i);
            const auto source = int16_t(ids[idOffset] | (ids[idOffset + 1] << 8));
            auto member = std::find_if(family.Members.begin(), family.Members.end(),
                [source](const auto& candidate) { return candidate.OldNeighbourID == source; });
            if (member == family.Members.end() || member->Inventory) return false;
            auto& items = member->Inventory.emplace();
            items.reserve(size_t(itemCount));
            for (int32_t item = 0; item < itemCount; ++item)
                items.emplace_back(reader);
        }
    } catch (...) {
        return false;
    }
    return reader.Position() == reader.Length();
}

static bool ParseFamily(const std::string& path, std::vector<RawIffChunk>& chunks,
        TS1FamFile& fam, std::string* err) {
    fam = TS1FamFile();
    fam.Path = path;
    const auto* fami = SelectFamilyRecord(chunks);
    if (!fami || fami->Data.size() < 40) {
        if (err) *err = "cannot identify the exported family in " + path;
        return false;
    }
    fam.FamilyID = (int16_t)fami->ID;
    fam.FAMIData = fami->Data;
    fam.HouseNumber = LE32(fami->Data, 12);
    fam.Budget = LE32(fami->Data, 20);
    int32_t n = LE32(fami->Data, 36);
    for (int32_t i = 0; i < n && 40 + 4 * (size_t)i + 4 <= fami->Data.size(); i++) fam.GUIDs.push_back((uint32_t)LE32(fami->Data, 40 + 4 * (size_t)i));
    NBRS nbrs;
    bool haveNbrs = false;
    const auto firstFamily = std::find_if(chunks.begin(), chunks.end(), [](const RawIffChunk& c) {
        return c.Type == "FAMI";
    });
    const bool rebound = &*firstFamily != fami;
    bool haveFamilyName = false;
    for (auto& c : chunks) {
        if ((!rebound || &c > fami) && c.ID == fami->ID) {
            if (c.Type == "FAMs" && !haveFamilyName) {
                const auto strings = RawIff::ReadSTRValues(c.Data);
                if (!strings.empty()) fam.Name = strings[0];
                haveFamilyName = true;
                fam.FamilyChunks.push_back(c);
            } else if (c.Type == "FAMh") fam.FamilyChunks.push_back(c);
        }
        if (c.Type == "NBRS" && !haveNbrs) haveNbrs = ParseNBRS(c.Data, nbrs);
    }
    if (!haveFamilyName) {
        if (const auto* name = RawIff::Find(chunks, "CTSS", 1000)) {
            const auto strings = RawIff::ReadSTRValues(name->Data);
            if (!strings.empty()) {
                fam.Name = strings[0];
                auto storedName = *name;
                storedName.Type = "FAMs";
                storedName.ID = fami->ID;
                fam.FamilyChunks.push_back(std::move(storedName));
            }
        }
    }
    if (!haveNbrs) { if (err) *err = "no NBRS in " + path; return false; }
    for (auto& e : nbrs.Entries) if (e->Unknown1 == 1) fam.OldNeighbourGUIDs.push_back({ e->NeighbourID, e->GUID });
    for (auto guid : fam.GUIDs) {
        auto it = nbrs.DefaultNeighbourByGUID.find(guid);
        if (it == nbrs.DefaultNeighbourByGUID.end()) continue;
        auto ne = nbrs.NeighbourByID[it->second];
        TS1FamFile::Member m;
        m.GUID = guid;
        m.OldNeighbourID = ne->NeighbourID;
        m.UserName = Lower(ne->Name);
        m.PersonMode = ne->PersonMode;
        m.PersonData = ne->PersonData;
        for (auto& kv : ne->Relationships) m.Relationships.push_back(kv);
        std::sort(m.Relationships.begin(), m.Relationships.end(), [](const std::pair<int32_t, std::vector<int16_t>>& a, const std::pair<int32_t, std::vector<int16_t>>& b) { return a.first < b.first; });
        uint16_t id = (uint16_t)ne->NeighbourID;
        for (auto& c : chunks) {
            if (c.Type == "uChr" && c.ID == id) m.BodyStrings = RawIff::ReadSTRValues(c.Data);
            if (c.Type == "BMP_" && c.ID == id) m.Thumbnail = c;
            if (c.Type == "CTSS" && c.ID == (uint16_t)(2000 + id)) m.CTSS = c;
        }
        // the plain CTSS #id: name, bio with the "Filename:" line
        const auto plain = std::find_if(chunks.begin(), chunks.end(), [id](const auto& c) {
            return c.Type == "CTSS" && c.ID == id;
        });
        if (plain != chunks.end()) {
            const auto* c = &*plain;
            auto v = RawIff::ReadSTRValues(c->Data);
            if (v.size() > 0) m.FirstName = v[0];
            if (v.size() > 1) { m.Bio = v[1]; auto f = m.Bio.find("\r\n\nFilename:"); if (f != std::string::npos) m.Bio = m.Bio.substr(0, f + 2); }
            if (m.CTSS.Type.empty()) { m.CTSS = *c; }
        }
        if (m.BodyStrings.empty()) continue;
        fam.Members.push_back(std::move(m));
    }
    if (fam.HouseNumber > 0) {
        static const std::set<std::string> family = { "FAMI", "FAMs", "FAMh", "EXPi", "NBRS", "FINV", "uChr", "XXXX", "rsmp" };
        for (auto& c : chunks) {
            if (c.Type == "XXXX" || c.Type == "rsmp") continue;
            if (family.count(c.Type) || (c.Type == "CTSS" && c.ID != 0) ||
                (c.Type == "BMP_" && c.ID < 512))
                fam.EmbeddedFamilyChunks.push_back(c);
            else fam.HouseChunks.push_back(c);
        }
    }
    if (fam.Members.empty() || (rebound && fam.Members.size() != fam.GUIDs.size())) {
        if (err) *err = "incomplete or ambiguous export in " + path;
        return false;
    }
    if (const auto* expansion = RawIff::Find(chunks, "EXPi", 0)) fam.ExpansionInfo = *expansion;
    if (!ReadFamilyInventory(chunks, fam)) {
        if (err) *err = "invalid family inventory in " + path;
        return false;
    }
    return true;
}

bool TS1FamilyImport::Read(const std::string& path, TS1FamFile& fam, std::string* err) {
    std::vector<uint8_t> bytes;
    if (!RawIff::ReadFile(path, bytes)) {
        if (err) *err = "cannot read " + path;
        return false;
    }
    return ReadBytes(path, bytes, fam, err);
}

bool TS1FamilyImport::ReadBytes(const std::string& path, const std::vector<uint8_t>& bytes,
        TS1FamFile& fam, std::string* err) {
    std::vector<RawIffChunk> chunks;
    if (!RawIff::Parse(bytes, chunks, /*requireComplete=*/true)) {
        if (err) *err = "cannot read " + path;
        return false;
    }
    return ParseFamily(path, chunks, fam, err);
}

static bool StoreImportedInventory(std::vector<RawIffChunk>& neighbourhood,
        const TS1FamFile& family, const std::map<int32_t, int16_t>& destinationIds) {
    std::map<int16_t, const std::vector<InventoryItem>*> pending;
    for (const auto& member : family.Members)
        if (member.Inventory) pending.emplace(destinationIds.at(member.OldNeighbourID), &*member.Inventory);
    if (pending.empty()) return true;

    auto* chunk = RawIff::Find(neighbourhood, "NGBH", 1);
    constexpr size_t headerSize = 44;
    // Some older neighborhoods have no NGBH. Importing items creates it.
    std::vector<uint8_t> emptyHeader;
    if (!chunk) {
        emptyHeader.resize(headerSize);
        SetLE32(emptyHeader, 4, 0x3e);
        std::memcpy(emptyHeader.data() + 8, "HBGN", 4);
    }
    const auto& original = chunk ? chunk->Data : emptyHeader;
    if (original.size() < headerSize ||
        std::memcmp(original.data() + 8, "HBGN", 4) != 0) return false;
    const int32_t version = LE32(original, 4);
    std::vector<uint8_t> rebuilt(original.begin(), original.begin() + headerSize);
    rebuilt.resize(headerSize + 4);
    if (version < 0x40) SetLE32(rebuilt, 4, 0x40);
    int32_t owners = 0;
    const auto appendOwner = [&](int16_t id, const std::vector<InventoryItem>& items) {
        st::Writer row(st::Endian::Little);
        row.WriteUInt32(1);
        row.WriteInt16(id);
        row.WriteInt32(int32_t(items.size()));
        for (auto item : items) item.SerializeInto(row);
        const auto bytes = row.ToArray();
        rebuilt.insert(rebuilt.end(), bytes.begin(), bytes.end());
        ++owners;
    };

    size_t cursor = headerSize;
    std::set<int16_t> replaced;
    if (version >= 0x40 || original.size() > headerSize) {
        if (original.size() - cursor < 4) return false;
        const int32_t savedOwners = LE32(original, cursor);
        cursor += 4;
        if (savedOwners < 0 || size_t(savedOwners) > (original.size() - cursor) / 10) return false;
        for (int32_t row = 0; row < savedOwners; ++row) {
            if (original.size() - cursor < 10) return false;
            const size_t begin = cursor;
            const auto id = int16_t(original[cursor + 4] | (original[cursor + 5] << 8));
            const auto itemCount = LE32(original, cursor + 6);
            cursor += 10;
            if (itemCount < 0 || size_t(itemCount) > (original.size() - cursor) / 10) return false;
            cursor += 10 * size_t(itemCount);
            const auto imported = pending.find(id);
            if (imported != pending.end()) {
                // This ID was free in NBRS. Replace its old inventory row.
                appendOwner(id, *imported->second);
                pending.erase(imported);
                replaced.insert(id);
            } else if (!replaced.count(id)) {
                rebuilt.insert(rebuilt.end(), original.begin() + begin, original.begin() + cursor);
                ++owners;
            }
        }
    }
    for (const auto& entry : pending) appendOwner(entry.first, *entry.second);
    SetLE32(rebuilt, headerSize, owners);
    rebuilt.insert(rebuilt.end(), original.begin() + cursor, original.end());
    if (chunk) chunk->Data = std::move(rebuilt);
    else neighbourhood.push_back({"NGBH", 1, 0x10, "", std::move(rebuilt)});
    return true;
}

TS1FamilyImport::Result TS1FamilyImport::Import(const std::string& userDir, const TS1FamFile& fam, const Options& opts) {
    Result res;
    auto content = Content::Get();
    auto prov = content ? content->Neighborhood.get() : nullptr;
    std::string nbhPath = userDir + "/Neighborhood.iff";
    std::vector<uint8_t> nbhBytes;
    std::vector<RawIffChunk> nbh;
    if (!RawIff::ReadFile(nbhPath, nbhBytes) || !RawIff::Parse(nbhBytes, nbh, /*requireComplete=*/true)) { res.Error = "cannot read " + nbhPath; return res; }
    RawIffChunk* nbrsChunk = nullptr;
    NBRS nbrs;
    std::set<int> famIDs;
    std::set<int32_t> occupied;
    int32_t maxFamilyNumber = 0;
    for (auto& c : nbh) {
        if (c.Type == "NBRS" && nbrsChunk == nullptr) { nbrsChunk = &c; if (!ParseNBRS(c.Data, nbrs)) { res.Error = "bad NBRS"; return res; } }
        if (c.Type == "FAMI") {
            famIDs.insert(c.ID);
            maxFamilyNumber = std::max(maxFamilyNumber, LE32(c.Data, 16));
            if (LE32(c.Data, 12) > 0 && LE32(c.Data, 36) > 0) occupied.insert(LE32(c.Data, 12));
        }
    }
    if (nbrsChunk == nullptr) { res.Error = "Neighborhood.iff has no NBRS"; return res; }
    auto writeMissingHouse = [&](int32_t house) {
        if (house <= 0 || !opts.WriteHouse || fam.HouseChunks.empty()) return true;
        return PublishInstallerHouse(userDir, fam, house,
            opts.BootstrapRecovery ? opts.TemplateRoot : std::string(), true, res);
    };
    bool anyPresent = false, allPresent = true;
    for (const auto& m : fam.Members) {
        const bool present = nbrs.DefaultNeighbourByGUID.count(m.GUID) != 0;
        anyPresent = anyPresent || present; allPresent = allPresent && present;
    }
    if (anyPresent) {
        if (opts.BootstrapRecovery) {
            // A pending new bootstrap may have committed this family before a
            // previous version failed to write its house. Verify the complete
            // family identity before repairing that missing file.
            bool matched = false;
            for (const auto& c : nbh) {
                if (c.Type != "FAMI" || LE32(c.Data, 36) != (int32_t)fam.Members.size()) continue;
                std::set<uint32_t> guids;
                for (size_t i = 0; i < fam.Members.size(); ++i) guids.insert((uint32_t)LE32(c.Data, 40 + 4 * i));
                bool same = allPresent;
                for (const auto& m : fam.Members) same = same && guids.count(m.GUID) != 0;
                if (!same) continue;
                const int32_t house = LE32(c.Data, 12);
                if (house > 0 && house != fam.HouseNumber) { res.Error = "bootstrap family moved to a different house"; return res; }
                if (!writeMissingHouse(house)) return res;
                res.FamilyID = (int16_t)c.ID; res.HouseNumber = house; matched = true; break;
            }
            if (!matched) { res.Error = "incomplete or conflicting template family identity"; return res; }
        }
        res.Skipped = true; res.Ok = true; res.Error = "already in the neighbourhood"; return res;
    }

    // ---- family id / house
    int16_t famID = fam.FamilyID;
    if (famID <= 0 || famIDs.count(famID)) { famID = 1; while (famIDs.count(famID)) famID++; }
    res.FamilyID = famID;
    int32_t house = 0;
    if (opts.MoveIntoHouse && fam.HouseNumber > 0 && !occupied.count(fam.HouseNumber)) house = fam.HouseNumber;
    res.HouseNumber = house;

    // ---- neighbour ids: lowest free per member
    std::set<int16_t> used;
    for (auto& kv : nbrs.NeighbourByID) used.insert(kv.first);
    std::map<int32_t, int16_t> idMap; // old neighbour id -> new
    for (auto& m : fam.Members) { int16_t id = 1; while (used.count(id)) id++; used.insert(id); idMap[m.OldNeighbourID] = id; }
    for (auto& og : fam.OldNeighbourGUIDs) // others: the same Sim (by GUID) in this neighbourhood
        if (!idMap.count(og.first)) { auto it = nbrs.DefaultNeighbourByGUID.find(og.second); if (it != nbrs.DefaultNeighbourByGUID.end()) idMap[og.first] = it->second; }

    const auto nbrsIndex = size_t(nbrsChunk - nbh.data());
    if (!StoreImportedInventory(nbh, fam, idMap)) {
        res.Error = "cannot merge family inventory into Neighborhood.iff";
        return res;
    }

    // ---- character files
    std::set<std::string> names;
    for (auto& e : nbrs.Entries) if (e->Unknown1 == 1) names.insert(Lower(e->Name));
    std::set<uint32_t> guidsUsed;
    for (auto& e : nbrs.Entries) if (e->Unknown1 == 1) guidsUsed.insert(e->GUID);
    for (auto& m : fam.Members) {
        TS1CharacterFiles::NewCharacter nc;
        nc.GUID = m.GUID;
        if (!opts.BootstrapRecovery && (guidsUsed.count(nc.GUID) || (content && content->WorldObjects && content->WorldObjects->Entries.count(nc.GUID))))
            nc.GUID = TS1CharacterFiles::NewGUID(nullptr, guidsUsed);
        guidsUsed.insert(nc.GUID);
        auto kind = m.BodyStrings[0];
        nc.TemplateGUID = (kind == "dog") ? TS1CharacterFiles::TEMPLATE_DOG_GUID : (kind == "kat" || kind == "cat") ? TS1CharacterFiles::TEMPLATE_CAT_GUID
                                                                               : TS1CharacterFiles::TEMPLATE_PERSON_GUID;
        nc.FirstName = m.FirstName;
        nc.Bio = m.Bio;
        nc.BodyStrings = m.BodyStrings;
        if (!m.CTSS.Type.empty()) { RawIffChunk c = m.CTSS; c.ID = 2000; c.Label = ""; nc.Extra.push_back(c); }
        if (!m.Thumbnail.Type.empty()) { RawIffChunk b = m.Thumbnail; b.ID = 2004; b.Label = "thumbnail"; nc.Extra.push_back(b); }
        int preferred = -1;
        if (m.UserName.size() == 9 && m.UserName.compare(0, 4, "user") == 0) preferred = atoi(m.UserName.c_str() + 4);
        std::string userName, path, err;
        if (opts.BootstrapRecovery) {
            // A failed pre-commit attempt can leave characters, including in
            // the current process's object index. Reuse only the exact output
            // this template would generate; never remap GUIDs embedded in its house.
            for (const auto& candidate : WorldContentFiles::FilesWithExt(userDir + "/Characters", ".iff", false)) {
                std::vector<uint8_t> bytes;
                std::vector<RawIffChunk> chunks;
                if (!RawIff::ReadFile(candidate, bytes) || !RawIff::Parse(bytes, chunks)) continue;
                bool matchingGUID = false;
                for (const auto& chunk : chunks)
                    if (chunk.Type == "OBJD" && (uint32_t)LE32(chunk.Data, 28) == m.GUID) matchingGUID = true;
                if (!matchingGUID) continue;
                auto slash = candidate.find_last_of("/\\");
                std::string name = Lower(candidate.substr(slash == std::string::npos ? 0 : slash + 1));
                name = name.substr(0, name.size() - 4);
                std::vector<uint8_t> templateBytes;
                std::vector<RawIffChunk> templateChunks;
                if (!TS1CharacterFiles::LoadObjectIff(nc.TemplateGUID, templateBytes) || !RawIff::Parse(templateBytes, templateChunks) ||
                    RawIff::Build(TS1CharacterFiles::Clone(templateChunks, nc, name)) != bytes || names.count(name)) {
                    res.Error = "conflicting bootstrap character identity"; return res;
                }
                if (!path.empty()) { res.Error = "duplicate bootstrap character GUID"; return res; }
                path = candidate; userName = name;
            }
            if (path.empty() && content && content->WorldObjects && content->WorldObjects->Entries.count(nc.GUID)) {
                res.Error = "template GUID conflicts with an existing object"; return res;
            }
        }
        if (path.empty()) {
            userName = TS1CharacterFiles::NextUserName(userDir + "/Characters", names, preferred);
            path = TS1CharacterFiles::WriteCharacter(userDir, nc, userName, &err);
        }
        names.insert(userName);
        if (path.empty()) { res.Error = err; return res; }
        res.Files.push_back(path);
        res.GUIDs.push_back(nc.GUID);
        // the neighbour record
        auto n = new Neighbour();
        n->Unknown1 = 1;
        n->Version = 4;
        n->Name = userName;
        n->PersonMode = m.PersonMode;
        n->PersonData = m.PersonData;
        n->PersonData.resize(88, 0);
        n->PersonData[61] = famID; // 'family number'
        n->NeighbourID = idMap[m.OldNeighbourID];
        n->GUID = nc.GUID;
        n->UnknownNegOne = -1;
        for (auto& r : m.Relationships) { auto it = idMap.find(r.first); if (it != idMap.end()) n->Relationships[it->second] = r.second; }
        nbrs.Entries.emplace_back(n);
        nbrs.NeighbourByID[n->NeighbourID] = n;
        nbrs.DefaultNeighbourByGUID[n->GUID] = n->NeighbourID;
        res.NeighbourIDs.push_back(n->NeighbourID);
    }
    { st::Writer w(st::Endian::Little); nbrs.Write(nullptr, w); nbh[nbrsIndex].Data = w.ToArray(); }

    // ---- FAMI (the .FAM's own record, patched), FAMs, FAMh
    RawIffChunk fc; fc.Type = "FAMI"; fc.ID = (uint16_t)famID; fc.Data = fam.FAMIData;
    SetLE32(fc.Data, 12, house);
    SetLE32(fc.Data, 16, maxFamilyNumber + 1);
    for (size_t i = 0; i < res.GUIDs.size(); i++) SetLE32(fc.Data, 40 + 4 * i, (int32_t)res.GUIDs[i]);
    std::vector<RawIffChunk> add = { fc };
    for (auto c : fam.FamilyChunks) { c.ID = (uint16_t)famID; add.push_back(c); }
    for (auto& c : add) {
        size_t at = nbh.size();
        for (size_t i = 0; i < nbh.size(); i++) if (nbh[i].Type == c.Type) at = i + 1;
        if (at == nbh.size()) for (size_t i = 0; i < nbh.size(); i++) if (nbh[i].Type == "rsmp") { at = i; break; }
        nbh.insert(nbh.begin() + (ptrdiff_t)at, c);
    }
    // Publish family membership only after the required house is durable.
    // On retry, an existing house remains untouched.
    if (!writeMissingHouse(house)) return res;
    if (!RawIff::WriteFileAtomic(nbhPath, RawIff::Build(nbh))) { res.Error = "cannot write " + nbhPath; return res; }

    res.Ok = true;
    return res;
}

// Loose character files can use any private basename the neighbourhood loads.
// Match the actual person definition before using its catalog or body strings.
static bool ReadHomeExportCharacter(const std::string& userDir, const Neighbour& neighbour,
        uint32_t guid, std::vector<RawIffChunk>& chunks, OBJD& person) {
    const auto& name = neighbour.Name;
    if (name.empty() || name=="." || name==".." ||
        name.find_first_of("/\\:*?\"<>|")!=std::string::npos ||
        std::any_of(name.begin(),name.end(),[](unsigned char ch){return ch<32||ch==127;}))
        return false;
    const auto directory = userDir+"/Characters";
    const auto path = WorldContentFiles::Find(directory,name+".iff");
    if (path.empty()) return false;
#ifndef __3DS__
    namespace fs = std::filesystem;
    std::error_code ec;
    if (odh::hostfs::symlink_status(directory,ec).type()!=fs::file_type::directory || ec ||
        odh::hostfs::symlink_status(path,ec).type()!=fs::file_type::regular || ec) return false;
#endif
    std::vector<uint8_t> bytes;
    if (!RawIff::ReadFile(path,bytes) || !RawIff::Parse(bytes,chunks,true)) return false;
    const RawIffChunk* definition = nullptr;
    for (const auto& chunk : chunks) {
        if (chunk.Type!="OBJD" || uint32_t(LE32(chunk.Data,28))!=guid) continue;
        if (definition) return false;
        definition=&chunk;
    }
    if (!definition) return false;
    st::Reader input(definition->Data,st::Endian::Little);
    person.Read(nullptr,input);
    return person.ObjectType==OBJDType::Person;
}

static constexpr size_t ExportStemLimit = 220;
static void FitExportStem(std::string& name, size_t limit) {
    if (name.size()<=limit) return;
    while (limit && (static_cast<unsigned char>(name[limit]) & 0xc0)==0x80) --limit;
    name.resize(limit);
}

static std::string LocalizedExportStem(const STR& strings) {
    const auto text = ResolvePersonalText(&strings);
    return text.UTF8 ? text.Value(0) : odh_host::legacy_text_to_utf8(text.Value(0),text.SourceLanguage);
}

static std::string ExportFilename(std::string basename, uint16_t familyId, bool localized) {
    if (basename.empty()) basename="Family";
    FitExportStem(basename,ExportStemLimit);
    for (char& c : basename) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte<32 || byte==127 || (!localized && byte>=128) || c=='.' || std::strchr("/\\:*?\"<>|",c))
            c='_';
    }
    return basename+"_"+std::to_string(familyId)+".FAM";
}

static RawIffChunk StandardExportExpansionInfo() {
    RawIffChunk pack{"EXPi",0,0x10,"",std::vector<uint8_t>(31)};
    SetLE32(pack.Data,4,0x3f);
    std::memcpy(pack.Data.data()+8,"iPXE",4);
    return pack;
}

// The house (when present) precedes the exported roster. Its Gtab remains
// attached to the embedded original family and resolves its object GUIDs.
static bool BuildFamilyExport(const std::string& userDir, uint16_t familyId,
        std::vector<RawIffChunk>& saved, std::vector<RawIffChunk>& property,
        const RawIffChunk& packInfo, const NBRS& neighbours, const NGBH& inventory,
        std::map<uint32_t, std::vector<RawIffChunk>>& stagedCharacters, bool includeHouse,
        std::string& filename, std::vector<uint8_t>& bytes, std::string& error, bool homeSave = false) {
    const auto fail = [&](const char* why) {
        error = why;
        return false;
    };
    const auto* family = RawIff::Find(saved, "FAMI", familyId);
    const auto* roster = RawIff::Find(saved, "NBRS", 1);
    const int count = family ? LE32(family->Data, 36) : 0;
    if (!family || !roster || packInfo.Type != "EXPi" || count < 1 || count > 8 ||
        family->Data.size() < 40 + size_t(count) * 4 || packInfo.Data.size() != 31)
        return fail("Invalid family export data");

    const auto language = STR::DefaultLangCode == STRLangCode::Default
        ? STRLangCode::EnglishUS : STR::DefaultLangCode;
    std::string name;
    const auto* familyName = RawIff::Find(saved, "FAMs", familyId);
    std::string localizedFilename;
    if (familyName) {
        STR strings;
        st::Reader source(familyName->Data, st::Endian::Little);
        try {
            strings.Read(nullptr, source);
            name = strings.GetString(0, language);
            if (homeSave) localizedFilename=LocalizedExportStem(strings);
        }
        catch (...) { return fail("Cannot read the exported family name"); }
    }
    if (name.empty()) name = "Family";

    filename=ExportFilename(homeSave ? localizedFilename : name.substr(0,80),familyId,homeSave);
    const auto house = LE32(family->Data,12);
    if (includeHouse && house>=90 && house<=92)
        filename.replace(filename.size()-4,4,".MTF");

    std::vector<RawIffChunk> chunks;
    if (includeHouse)
        for (const auto& chunk : property) if (chunk.Type != "EXPi" && chunk.Type != "NBRS" && chunk.Type != "FINV" &&
            !(chunk.Type == "CTSS" && chunk.ID == 1000))
            chunks.push_back(chunk);
    auto familyRecord = *family;
    SetLE32(familyRecord.Data, 4, 9);
    familyRecord.Data.resize(56 + size_t(count) * 4, 0);
    chunks.push_back(std::move(familyRecord));
    if (homeSave && familyName) chunks.push_back(*familyName);
    else chunks.push_back({"FAMs", familyId, 0x10, "", RawIff::MakeSTRFormat3({name}, uint8_t(language))});
    if (homeSave) {
        if (const auto* history = RawIff::Find(saved, "FAMh", familyId)) chunks.push_back(*history);
    }
    const auto memberUsesNameSlot = [&] {
        for (int i = 0; i < count; ++i) {
            const auto guid = uint32_t(LE32(family->Data, 40 + 4 * size_t(i)));
            const auto member = neighbours.DefaultNeighbourByGUID.find(guid);
            if (member != neighbours.DefaultNeighbourByGUID.end() && member->second == 1000)
                return true;
        }
        return false;
    };
    if (!memberUsesNameSlot()) {
        if (homeSave && familyName) {
            auto catalogName = *familyName;
            catalogName.Type = "CTSS";
            catalogName.ID = 1000;
            chunks.push_back(std::move(catalogName));
        } else chunks.push_back({"CTSS", 1000, 0x10, "", RawIff::MakeSTRFormat3({name})});
    }

    auto exportedPackInfo = packInfo;
    exportedPackInfo.Data[12] = uint8_t(familyId);
    exportedPackInfo.Data[13] = uint8_t(familyId >> 8);
    std::fill(exportedPackInfo.Data.begin() + 14, exportedPackInfo.Data.end() - 1, 0);
    exportedPackInfo.Data.back() = uint8_t(language);
    st::Writer inventoryBytes(st::Endian::Little);
    inventoryBytes.WriteInt32(0);
    inventoryBytes.WriteInt32(0x49);
    inventoryBytes.WriteCString("VNIF", 4);
    inventoryBytes.WriteInt32(count);
    for (int i = 0; i < count; ++i) {
        const auto guid = uint32_t(LE32(family->Data, 40 + 4 * size_t(i)));
        const auto owner = neighbours.DefaultNeighbourByGUID.find(guid);
        if (owner == neighbours.DefaultNeighbourByGUID.end() || owner->second <= 0)
            return fail("Cannot find the members of the exported family");
        const int16_t id = owner->second;
        const auto* neighbour = neighbours.NeighbourByID.at(id);
        auto staged = stagedCharacters.find(guid);
        std::vector<RawIffChunk> current;
        OBJD person;
        const bool useLivePerson = homeSave && staged==stagedCharacters.end();
        if (useLivePerson) {
            if (!ReadHomeExportCharacter(userDir,*neighbour,guid,current,person))
                return fail("Cannot read a private resident for the family export");
        } else if (staged == stagedCharacters.end()) {
            const auto userName = Lower(neighbour->Name);
            if (userName.size() != 9 || userName.compare(0, 4, "user") ||
                userName.find_first_not_of("0123456789", 4) != std::string::npos)
                return fail("Invalid exported character filename");
            const auto file = TS1CharacterFiles::FileNameFor(userName);
            const auto local = WorldContentFiles::Find(userDir + "/Characters", file);
            std::vector<uint8_t> source;
            if (local.empty() || !RawIff::ReadFile(local, source) || !RawIff::Parse(source, current, true))
                return fail("Cannot read an exported character");
        }
        auto& character = staged == stagedCharacters.end() ? current : staged->second;
        const auto* body = RawIff::Find(character, "STR#", useLivePerson ? person.BodyStringID : 200);
        const auto* text = RawIff::Find(character, "CTSS", useLivePerson ? person.CatalogStringsID : 2000);
        if (!body || (!text && !useLivePerson)) return fail("Cannot export the character's appearance or name");
        auto exportedBody = *body;
        exportedBody.Type = "uChr";
        exportedBody.ID = uint16_t(id);
        chunks.push_back(std::move(exportedBody));
        auto exportedText = text ? *text :
            RawIffChunk{"CTSS",0,0x10,"",RawIff::MakeSTRFormat3({neighbour->Name})};
        exportedText.ID = uint16_t(id);
        chunks.push_back(exportedText);
        exportedText.ID = uint16_t(2000 + id);
        chunks.push_back(std::move(exportedText));
        if (const auto* thumbnail = RawIff::Find(character, "BMP_", 2004)) {
            auto image = *thumbnail;
            image.ID = uint16_t(id);
            chunks.push_back(std::move(image));
        }
        exportedPackInfo.Data[14 + 2 * i] = uint8_t(id);
        exportedPackInfo.Data[15 + 2 * i] = uint8_t(id >> 8);
        const auto items = inventory.InventoryByID.find(id);
        inventoryBytes.WriteInt32(1);
        inventoryBytes.WriteInt16(id);
        inventoryBytes.WriteInt32(items == inventory.InventoryByID.end() ? 0 : int32_t(items->second.size()));
        if (items != inventory.InventoryByID.end())
            for (auto item : items->second) item.SerializeInto(inventoryBytes);
    }
    chunks.push_back(std::move(exportedPackInfo));
    chunks.push_back(*roster);
    chunks.push_back({"FINV", 2, 0x10, "", inventoryBytes.ToArray()});
    bytes = RawIff::Build(chunks);
    return true;
}

// Family exports travel to other neighbourhoods. Include the classic house
// resources and its lot pictures, leaving native continuation state in the save.
static bool PrepareExportProperty(const std::vector<RawIffChunk>& house, int houseNumber,
        std::vector<RawIffChunk>& property, std::string& error) {
    using FSO::Files::Formats::IFF::Chunks::OBJTEntry;
    static const std::set<std::string> resources = {
        "Arry", "SIMI", "HOUS", "ObjM", "objt", "THMB", "FLRm", "WALm", "STR#"
    };
    const RawIffChunk* map = nullptr;
    const RawIffChunk* simulation = nullptr;
    for (const auto& chunk : house) {
        if (chunk.Type == "Gtab" && chunk.ID == 1) {
            if (map) { error = "Ambiguous saved house GUID mapping"; return false; }
            map = &chunk;
        }
        if (chunk.Type == "SIMI" && chunk.ID == 1) simulation = &chunk;
        const bool lotPicture = chunk.Type == "BMP_" &&
            (chunk.ID == 512 || chunk.ID == 513 || chunk.ID == 1024 || chunk.ID == 1025);
        if (resources.count(chunk.Type) || lotPicture) property.push_back(chunk);
    }
    if (!simulation || simulation->Data.size()<34 ||
        int16_t(simulation->Data[32] | (simulation->Data[33]<<8)) != houseNumber) {
        error = "Exported house does not match the resident family";
        return false;
    }
    if (!map) return true;
    auto* types = RawIff::Find(property, "objt", 0);
    if (!types) { error = "The mapped house has no object types"; return false; }
    GTAB aliases;
    st::Reader mapInput(map->Data, st::Endian::Little);
    aliases.Read(nullptr,mapInput);
    // Preserve the type indices, names, padding, and behavior versions. The
    // classic object stream refers to these same types after the map is removed.
    st::Reader input(types->Data,st::Endian::Little);
    input.Skip(4);
    const auto version = input.ReadInt32();
    if (input.ReadCString(4)!="tjbo") { error = "Invalid saved house object table"; return false; }
    while (input.pos()<input.size()) {
        const size_t position=input.pos();
        OBJTEntry entry(input,version);
        if (!entry.GUID) break;
        SetLE32(types->Data,position,int32_t(aliases.Resolve(entry.GUID)));
    }
    return true;
}

static bool MatchesSavedFamily(std::vector<RawIffChunk>& chunks, const RawIffChunk& family) {
    const auto* previous = SelectFamilyRecord(chunks);
    if (!previous || previous->ID != family.ID || previous->Data.size() < 40) return false;
    const auto count = LE32(family.Data,36);
    const auto oldCount = LE32(previous->Data,36);
    if (count < 1 || count > 8 || oldCount < 1 || oldCount > 8 ||
        previous->Data.size()<40+4*size_t(oldCount) || family.Data.size()<40+4*size_t(count)) return false;
    std::set<uint32_t> old, current;
    for (int i=0;i<oldCount;++i) old.insert(uint32_t(LE32(previous->Data,40+4*i)));
    for (int i=0;i<count;++i) current.insert(uint32_t(LE32(family.Data,40+4*i)));
    if (old.size()!=size_t(oldCount) || current.size()!=size_t(count) ||
        old.count(0) || current.count(0)) return false;
    const auto number = LE32(family.Data,16);
    const auto previousNumber = LE32(previous->Data,16);
    if (old==current) return number<=0 || previousNumber<=0 || number==previousNumber;
    // Households can gain or lose members. The second family number plus a
    // continuing resident distinguishes this from two recycled numeric IDs.
    return number > 0 && number==previousNumber &&
        std::any_of(current.begin(),current.end(),[&](uint32_t guid){return old.count(guid)!=0;});
}

using FamilyTransaction = Files::LotRezoneTransaction;
using FamilyExportCopies = std::array<std::optional<std::vector<uint8_t>>, 4>;
static constexpr std::array<const char*, 4> ExportSuffixes = {"", ".new", ".tmp", ".bak"};

static std::set<std::string> ListFamilyExports(const std::string& userDir) {
    std::set<std::string> names;
    for (auto name : WorldContentFiles::List(userDir+"/Export")) {
        if (name.size()>4) {
            const auto suffix = Lower(name.substr(name.size()-4));
            if (std::find(ExportSuffixes.begin()+1, ExportSuffixes.end(), suffix)!=ExportSuffixes.end())
                name.resize(name.size()-4);
        }
        if (name.size()>4) {
            const auto extension=Lower(name.substr(name.size()-4));
            if (extension==".fam" || extension==".mtf") names.insert(std::move(name));
        }
    }
    return names;
}

static std::string ExportAlias(const std::string& filename, size_t suffixLength, const std::string& label) {
    const auto suffixStart=filename.size()-suffixLength;
    auto stem=filename.substr(0,suffixStart);
    FitExportStem(stem,ExportStemLimit-label.size());
    return stem+label+filename.substr(suffixStart);
}

static bool ChooseExportName(const std::set<std::string>& occupiedNames, size_t suffixLength,
        std::string& filename,std::string& error) {
    if (!occupiedNames.count(Lower(filename))) return true;
    // Retain historical archives and keep the numeric suffix searchable.
    for (size_t copy=2; copy<=occupiedNames.size()+2; ++copy) {
        auto alias=ExportAlias(filename,suffixLength," ("+std::to_string(copy)+")");
        if (!occupiedNames.count(Lower(alias))) {
            filename=std::move(alias);
            return true;
        }
    }
    error="Cannot find a free household export name";
    return false;
}

static bool IsAutomaticExportName(const std::string& folded, const std::string& original, size_t suffixLength) {
    if (folded==Lower(original)) return true;
    const auto prefix=folded.substr(0,folded.size()-suffixLength);
    const auto bracket=prefix.rfind(" (");
    if (bracket==std::string::npos || prefix.back()!=')' || bracket+3>=prefix.size()) return false;
    const auto number=prefix.substr(bracket+2,prefix.size()-bracket-3);
    if (number.front()=='0' || number.find_first_not_of("0123456789")!=std::string::npos ||
        number=="1" || number.size()>20) return false;
    return folded==Lower(ExportAlias(original,suffixLength,prefix.substr(bracket)));
}

static bool InspectHomeExport(const std::string& userDir, int house, const std::string& name,
        FamilyExportCopies& copies) {
    bool allReadable = true;
    for (size_t i=0; i<copies.size(); ++i) {
        std::string path, problem;
        std::vector<uint8_t> data;
        bool exists = false;
        if (!FamilyTransaction::HomeExportPath(userDir,house,name,path,problem,ExportSuffixes[i]) ||
            !FamilyTransaction::Read(path,data,exists,problem)) {
            allReadable = false;
            continue;
        }
        if (exists) copies[i]=std::move(data);
    }
    return allReadable;
}

static bool SelectHomeExport(const std::string& userDir, int house, const RawIffChunk& family,
        TS1FamilyImport::PreparedExport& prepared, std::string& error, bool automaticOnly = false) {
    const auto familySuffix = "_"+std::to_string(family.ID)+Lower(prepared.Filename.substr(prepared.Filename.size()-4));
    const auto conventionalName = prepared.Filename;
    const bool removing = house==0;
    FamilyExportCopies selected;
    size_t winner = selected.size();
    std::set<std::string> occupiedNames;
    const auto inspect = [&](const std::string& name, bool listed) {
        const auto folded=Lower(name);
        FamilyExportCopies copies;
        const bool readable = InspectHomeExport(userDir,house,name,copies);
        if (!listed && !readable) {
            error="Cannot check the destination household export";
            return false;
        }
        if (listed || std::any_of(copies.begin(),copies.end(),[](const auto& copy){return copy.has_value();}))
            occupiedNames.insert(folded);
        std::array<bool, ExportSuffixes.size()> owned{};
        std::array<bool, ExportSuffixes.size()> complete{};
        for (size_t i=0; i<copies.size(); ++i) {
            if (!copies[i]) continue;
            complete[i]=Files::SafeFile::IffComplete(*copies[i]);
            std::vector<RawIffChunk> chunks;
            owned[i]=complete[i] && RawIff::Parse(*copies[i],chunks,true) && MatchesSavedFamily(chunks,family);
        }
        const auto firstOwned=std::find(owned.begin(),owned.end(),true);
        if (firstOwned==owned.end()) return true;
        if (!readable || (complete[0] && !owned[0])) {
            error="The household export has conflicting or unreadable files";
            return false;
        }
        for (size_t i=1; i<copies.size(); ++i) {
            if (!copies[i] || owned[i]) continue;
            // A failed write can leave the start of a known export behind.
            // Retain unexplained bytes and any complete foreign export.
            bool knownPrefix = false;
            if (!complete[i]) {
                for (size_t j=0; j<copies.size(); ++j) {
                    if (owned[j] && copies[i]->size()<=copies[j]->size() &&
                        std::equal(copies[i]->begin(),copies[i]->end(),copies[j]->begin())) {
                        knownPrefix=true;
                        break;
                    }
                }
            }
            if (!knownPrefix) {
                error="The household export has conflicting or unreadable files";
                return false;
            }
        }
        if (winner!=selected.size()) {
            error="Ambiguous existing household export";
            return false;
        }
        winner=size_t(firstOwned-owned.begin());
        selected=std::move(copies);
        prepared.Filename=name;
        return true;
    };
    for (const auto& name : ListFamilyExports(userDir)) {
        const auto folded=Lower(name);
        if (folded.size()<=familySuffix.size() ||
            folded.compare(folded.size()-familySuffix.size(),familySuffix.size(),familySuffix)!=0) continue;
        if ((removing || automaticOnly) &&
            !IsAutomaticExportName(folded,conventionalName,familySuffix.size())) continue;
        if (!inspect(name,true)) return false;
    }
    // A directory listing can omit a filename that can still be opened
    // directly. Authenticate such an export before it can be reused, and
    // check numbered aliases the same way before treating one as new.
    while (winner==selected.size()) {
        auto destination=conventionalName;
        if (removing) {
            if (occupiedNames.count(Lower(destination))) return true;
        } else if (!ChooseExportName(occupiedNames,familySuffix.size(),destination,error)) {
            return false;
        }
        if (!inspect(destination,false)) return false;
        if (winner!=selected.size()) break;
        if (removing || !occupiedNames.count(Lower(destination))) {
            prepared.Filename=std::move(destination);
            return true;
        }
    }
    if (std::any_of(selected.begin()+1,selected.end(),[](const auto& copy){return copy.has_value();})) {
        FamilyExportCopies current;
        std::string path;
        if (!InspectHomeExport(userDir,house,prepared.Filename,current) || current!=selected ||
            !FamilyTransaction::HomeExportPath(userDir,house,prepared.Filename,path,error)) {
            error="The household export changed while checking its recovery files";
            return false;
        }
        // Restore the previous logical export before preparing the new save.
        // SafeFile prefers the canonical file, then .new, .tmp and .bak.
        const auto recovered=Files::SafeFile::Recover(path,[&](const auto& bytes){return bytes==*selected[winner];});
        if (recovered!=Files::SafeFile::Result::Ok && recovered!=Files::SafeFile::Result::Restored) {
            error="Cannot restore the previous household export";
            return false;
        }
    }
    FamilyTransaction::Change captured{};
    const auto capturedFile=removing ?
        FamilyTransaction::CaptureFamilyExportRemoval(userDir,prepared.Filename,captured,error) :
        FamilyTransaction::CaptureHomeExport(userDir,house,prepared.Filename,captured,error);
    if (!capturedFile) return false;
    if (!captured.Existed || captured.Before!=*selected[winner]) {
        error="The household export changed while preparing this save";
        return false;
    }
    prepared.Before=std::move(captured.Before);
    return true;
}

void TS1FamilyImport::ReserveArchivedMemberGuids(const std::string& userDir, std::set<uint32_t>& guids) {
    for (const auto& name : ListFamilyExports(userDir)) {
        for (const auto* suffix : ExportSuffixes) {
            std::string path, error;
            std::vector<uint8_t> bytes;
            bool exists=false;
            if (!FamilyTransaction::HomeExportPath(userDir,0,name,path,error,suffix) ||
                !FamilyTransaction::Read(path,bytes,exists,error) || !exists ||
                !Files::SafeFile::IffComplete(bytes)) continue;
            std::vector<RawIffChunk> archive;
            if (!RawIff::Parse(bytes,archive,true)) continue;
            const auto* family=SelectFamilyRecord(archive);
            if (!family || family->Data.size()<40) continue;
            const auto count=LE32(family->Data,36);
            if (count<1 || count>8 || family->Data.size()<40+4*size_t(count)) continue;
            for (int i=0; i<count; ++i) guids.insert(uint32_t(LE32(family->Data,40+4*size_t(i))));
        }
    }
}

bool TS1FamilyImport::PrepareNewFamilyExport(const std::string& userDir, uint16_t familyId,
        std::vector<RawIffChunk>& neighborhood, std::map<uint32_t,std::vector<RawIffChunk>>& characters,
        PreparedExport& out, std::string& error) try {
    const auto* family=RawIff::Find(neighborhood,"FAMI",familyId);
    const auto* roster=RawIff::Find(neighborhood,"NBRS",1);
    NBRS neighbours;
    if (!family || family->Data.size()<40 || LE32(family->Data,12)!=0 ||
        !roster || !ParseNBRS(roster->Data,neighbours)) {
        error="Cannot prepare the new family's export";
        return false;
    }
    PreparedExport prepared;
    std::vector<RawIffChunk> noHouse;
    if (!BuildFamilyExport(userDir,familyId,neighborhood,noHouse,StandardExportExpansionInfo(),
            neighbours,NGBH{},characters,false,prepared.Filename,prepared.Bytes,error,true)) return false;
    std::set<std::string> occupiedNames;
    for (const auto& name : ListFamilyExports(userDir)) occupiedNames.insert(Lower(name));
    if (!ChooseExportName(occupiedNames,std::to_string(familyId).size()+5,prepared.Filename,error))
        return false;
    out=std::move(prepared);
    return true;
} catch (const std::exception& e) {
    error=std::string("Cannot prepare the new family's export: ")+e.what();
    return false;
}

bool TS1FamilyImport::PrepareFamilyExportRemoval(const std::string& userDir, int16_t familyId,
        const std::vector<uint8_t>& neighbourhood, PreparedExport& out, std::string& error) try {
    std::vector<RawIffChunk> saved;
    if (familyId<=0 || !RawIff::Parse(neighbourhood,saved,true)) {
        error="Cannot read the household selected for deletion";
        return false;
    }
    const auto* family=RawIff::Find(saved,"FAMI",uint16_t(familyId));
    if (!family || family->Data.size()<40 || LE32(family->Data,12)!=0) {
        error="Only a household in the family bin can be deleted";
        return false;
    }
    std::string name;
    if (const auto* record=RawIff::Find(saved,"FAMs",uint16_t(familyId))) {
        STR strings;
        st::Reader reader(record->Data,st::Endian::Little);
        strings.Read(nullptr,reader);
        name=LocalizedExportStem(strings);
    }
    PreparedExport prepared;
    prepared.Filename=ExportFilename(std::move(name),uint16_t(familyId),true);
    if (!SelectHomeExport(userDir,0,*family,prepared,error)) return false;
    out=std::move(prepared);
    return true;
} catch (const std::exception& e) {
    error=std::string("Cannot verify the family's export for deletion: ")+e.what();
    return false;
}

bool TS1FamilyImport::PrepareHomeExport(const std::string& userDir, int16_t familyId,
        const std::vector<RawIffChunk>& house, const std::vector<uint8_t>& neighbourhood,
        PreparedExport& out, std::string& error) try {
    PreparedExport prepared;
    std::vector<RawIffChunk> saved;
    if (familyId<=0 || !RawIff::Parse(neighbourhood,saved,true)) {
        error = "Invalid neighbourhood for household export";
        return false;
    }
    const auto* family = RawIff::Find(saved,"FAMI",uint16_t(familyId));
    const int houseNumber=family?LE32(family->Data,12):0;
    auto* roster = RawIff::Find(saved,"NBRS",1);
    NBRS neighbours;
    if (houseNumber<1 || houseNumber>99 || !roster || !ParseNBRS(roster->Data,neighbours)) {
        error = "Cannot read household export identities";
        return false;
    }
    std::vector<RawIffChunk> property;
    if (!PrepareExportProperty(house,houseNumber,property,error)) return false;
    NGBH inventory;
    if (const auto* data = RawIff::Find(saved,"NGBH",1)) {
        st::Reader input(data->Data,st::Endian::Little);
        inventory.Read(nullptr,input);
    }
    // Complete Collection's EXPi record. The writer installs the current
    // family ID, member IDs and language below.
    std::map<uint32_t,std::vector<RawIffChunk>> noStagedCharacters;
    if (!BuildFamilyExport(userDir,uint16_t(familyId),saved,property,StandardExportExpansionInfo(),neighbours,inventory,
                           noStagedCharacters,true,prepared.Filename,prepared.Bytes,error,true)) return false;

    const auto conventionalName = prepared.Filename;
    if (!SelectHomeExport(userDir,houseNumber,*family,prepared,error)) return false;
    if (houseNumber>=90 && houseNumber<=92) {
        PreparedExport previous;
        previous.Filename=conventionalName.substr(0,conventionalName.size()-4)+".FAM";
        if (!SelectHomeExport(userDir,houseNumber,*family,previous,error,true)) return false;
        if (previous.Before) {
            prepared.RetiredFilename=std::move(previous.Filename);
            prepared.RetiredBefore=std::move(previous.Before);
        }
    }
    out=std::move(prepared);
    return true;
} catch (const std::exception& e) {
    error=std::string("Cannot prepare household export: ")+e.what();
    return false;
}

// World activation transposes 64x64 Arry grids. Check their encoded extent before
// trusting dimensions or allocating the expanded layers of a replacement house.
static bool ValidHouseGrid(const RawIffChunk& grid) {
    const auto& bytes = grid.Data;
    if (bytes.size() < 20 || LE32(bytes,4) != 64 || LE32(bytes,8) != 64) return false;
    const auto stride = LE32(bytes,12);
    if (stride != 1 && stride != 2 && stride != 4 && stride != 8 && stride != 14) return false;
    size_t remaining = 64 * 64 * size_t(stride);
    size_t offset = 20;
    while (offset < bytes.size()) {
        if (bytes.size() - offset < 2) return false;
        const unsigned run = bytes[offset] | (unsigned(bytes[offset+1]) << 8);
        offset += 2;
        const unsigned length = run & 0x7fff;
        const unsigned stored = (run & 0x8000) ? 2u : (length+1u) & ~1u;
        if (stored > bytes.size()-offset || length > remaining) return false;
        remaining -= length;
        offset += stored;
    }
    return remaining == 0;
}

static bool ValidateHouse(const std::vector<RawIffChunk>& property, int destination, std::string& error) {
    using namespace FSO::Files::Formats::IFF::Chunks;
    try {
        std::map<std::pair<std::string,uint16_t>, const RawIffChunk*> resources;
        for (const auto& chunk : property) {
            if (chunk.Type!="SIMI" && chunk.Type!="HOUS" && chunk.Type!="objt" &&
                chunk.Type!="ObjM" && chunk.Type!="Arry") continue;
            if (!resources.emplace(std::make_pair(chunk.Type,chunk.ID), &chunk).second)
                throw std::runtime_error("duplicate house resource");
            if (chunk.Type=="Arry" && !ValidHouseGrid(chunk))
                throw std::runtime_error("invalid lot grid");
        }
        const auto data = [&](const char* type, uint16_t id) -> const std::vector<uint8_t>& {
            const auto found = resources.find({type,id});
            if (found==resources.end()) throw std::runtime_error(std::string("missing ")+type);
            return found->second->Data;
        };
        const auto parse = [&](auto& decoded, uint16_t id, const char* magic) {
            const auto& bytes = data(decoded.TYPE,id);
            if (bytes.size()<12 || std::memcmp(bytes.data()+8,magic,4))
                throw std::runtime_error(std::string("invalid ")+decoded.TYPE);
            st::Reader reader(bytes,st::Endian::Little);
            decoded.Read(nullptr,reader);
        };
        SIMI simulation;
        parse(simulation,1,"IMIS");
        if (simulation.GlobalData.at(10)!=destination || simulation.GlobalData.at(23)<3 ||
            simulation.GlobalData.at(23)>64) throw std::runtime_error("invalid saved lot number or size");
        const auto seconds = simulation.GlobalData.at(6);
        if (seconds < 0 || seconds >= 60) throw std::runtime_error("invalid saved lot seconds");
        HOUS camera;
        parse(camera,0,"SUOH");
        // Both storeys must have floors and walls in the format selected by the loader.
        const bool advanced=resources.count({"Arry",11})!=0;
        const auto grid = [&](uint16_t id, int width) {
            if (LE32(data("Arry",id),12)!=width) throw std::runtime_error("incorrect lot layer type");
        };
        for (int level : {0,100}) {
            grid(uint16_t(level+(advanced?11:1)), advanced?2:1);
            grid(uint16_t(level+(advanced?12:2)), advanced?14:8);
        }
        for (auto id : {8,9,10}) grid(uint16_t(id),1);

        OBJT types;
        parse(types,0,"tjbo");
        std::map<uint16_t,OBJTEntry*> byId;
        for (auto& entry : types.Entries)
            if (entry.GUID && (!entry.TypeID || !byId.emplace(entry.TypeID,&entry).second))
                throw std::runtime_error("ambiguous saved object type");
        OBJM objects;
        parse(objects,1,"MjbO");
        auto* content=Content::Get();
        if (types.Version<=0 || byId.empty() || !objects.DecodeError.empty() ||
            !objects.Prepare([&](uint16_t id) {
                OBJMResource result;
                const auto type=byId.find(id);
                if (type!=byId.end()) {
                    result.OBJT=type->second;
                    if (content && content->WorldObjects) {
                        auto definition=content->WorldObjects->Get(result.OBJT->GUID,false);
                        if (definition) result.OBJD=definition->OBJ;
                    }
                }
                return result;
            })) throw std::runtime_error("invalid saved object records: "+objects.DecodeError);
    } catch (const std::exception& e) {
        error=std::string("Cannot import the saved house: ")+e.what();
        return false;
    }
    return true;
}

// A confirmed import and a tutorial reset both publish new character identities,
// their saved object aliases, and the previous resident's refund together.
static bool PublishFamily(const std::string& userDir, const TS1FamFile& family,
        int destination, int expectedResident, bool tutorial, std::vector<RawIffChunk> property,
        TS1FamilyImport::Result& result, std::string& error, bool discardTutorialChanges = false,
        uint32_t restoredTutorialResident = 0) {
    using Transaction = FSO::Files::LotRezoneTransaction;
    const auto reject = [&](const char* message) { error = message; return false; };
    auto* content = Content::Get();
    auto* provider = content ? content->Neighborhood.get() : nullptr;
    if (!provider || provider->UserPath != userDir || !provider->HasPrivateNeighbourhood() ||
        provider->PreparingPersonTemplate || provider->GameState.VisitingHouse != 0)
        return reject("Family import needs the current private neighbourhood");
    if (destination < 0 || destination > 99 || (destination &&
        (destination != family.HouseNumber || provider->GetZoning(int16_t(destination)) != 0)))
        return reject("The destination is not the exported residential lot");
    const auto count = family.Members.size();
    if (count < 1 || count > 8 || family.GUIDs.size() != count ||
        family.FAMIData.size() < 40 + 4 * count || LE32(family.FAMIData, 36) != int(count))
        return reject("Invalid exported family roster");
    std::set<uint32_t> usedGuids(family.GUIDs.begin(), family.GUIDs.end());
    if (usedGuids.size() != count || usedGuids.count(0)) return reject("Invalid family GUIDs");
    std::map<uint32_t,uint32_t> aliases;
    if (destination) {
        if (!tutorial) property.insert(property.end(), family.EmbeddedFamilyChunks.begin(),
                                      family.EmbeddedFamilyChunks.end());
        if (!ValidateHouse(property, destination, error)) return false;
        for (const auto& chunk : property) {
            if (chunk.Type != "Gtab") continue;
            if (tutorial || chunk.ID != 1 ||
                std::count_if(property.begin(),property.end(),[](const auto& c){ return c.Type=="Gtab"; })!=1)
                return reject("Ambiguous house character aliases");
            GTAB checked;
            st::Reader input(chunk.Data,st::Endian::Little);
            try { checked.Read(nullptr,input); } catch (...) { return reject("Invalid house character aliases"); }
            for (size_t pos=16;pos<chunk.Data.size();pos+=8) {
                const auto from=uint32_t(LE32(chunk.Data,pos)), to=uint32_t(LE32(chunk.Data,pos+4));
                aliases.emplace(from,checked.Resolve(from));
                usedGuids.insert(from);
                usedGuids.insert(to);
            }
        }
    }
    if (!Transaction::Recover(userDir, error)) return false;
    Transaction::Change neighbourhood, house;
    if (!Transaction::Capture(userDir, destination, 1, {}, neighbourhood, error) ||
        (destination && !Transaction::Capture(userDir, destination, 2, {}, house, error))) return false;
    std::vector<RawIffChunk> saved;
    if (!neighbourhood.Existed || !RawIff::Parse(neighbourhood.Before, saved, true))
        return reject("Cannot read the current neighbourhood");
    NGBH exportedInventory;
    if (tutorial) {
        auto* info = RawIff::Find(saved, "NGBH", 1);
        if (!info || info->Data.size() < 12 + 16 * 2 || LE32(info->Data, 8) != 0x4e474248)
            return reject("Cannot read the tutorial guide state");
        // The reset transaction publishes the tutorial lot and clears the
        // next 16-bit word, which hides the guide after a regular save.
        constexpr size_t activeLotAndGuide = 12 + 2 * (NGBH::TutorialGuideDismissed - 1);
        SetLE32(info->Data, activeLotAndGuide, destination);
    }
    auto* roster = RawIff::Find(saved, "NBRS", 1);
    NBRS neighbours;
    if (!roster || !ParseNBRS(roster->Data, neighbours))
        return reject("Cannot read the current neighbour records");
    std::set<uint16_t> familyIds;
    int32_t latestFamilyNumber = 0;
    RawIffChunk* occupant = nullptr;
    for (auto& chunk : saved) {
        if (chunk.Type != "FAMI") continue;
        if (chunk.Data.size() < 40 || uint32_t(LE32(chunk.Data, 36)) > (chunk.Data.size() - 40) / 4 ||
            !familyIds.insert(chunk.ID).second)
            return reject("Invalid saved family record");
        latestFamilyNumber = std::max(latestFamilyNumber, LE32(chunk.Data, 16));
        if (!destination || LE32(chunk.Data, 12) != destination) continue;
        if (occupant || !LE32(chunk.Data, 36))
            return reject("Invalid ownership of the destination house");
        occupant = &chunk;
    }
    const auto* liveOccupant = destination ? provider->GetFamilyForHouse(int16_t(destination)) : nullptr;
    const auto priorFamily = occupant ? int16_t(occupant->ID) : int16_t(-1);
    if ((!tutorial && priorFamily != expectedResident) || (liveOccupant == nullptr) != (occupant == nullptr) ||
        (liveOccupant && (liveOccupant->ChunkID != occupant->ID ||
            provider->FamilyAway(int16_t(occupant->ID)))))
        return reject("The house ownership changed or its family is away");
    if (occupant) {
        const auto savedCount = size_t(LE32(occupant->Data, 36));
        const auto& liveMembers = liveOccupant->FamilyGUIDs;
        // A canceled tutorial can have a durable one-person roster from an
        // earlier Save. Carry only the resident just restored by its script
        // into the evicted family, without saving other live changes.
        const bool restoreMember = tutorial && restoredTutorialResident &&
            savedCount == 1 && liveMembers.size() == 2 &&
            liveMembers[0] != restoredTutorialResident && liveMembers[1] == restoredTutorialResident &&
            neighbours.DefaultNeighbourByGUID.count(restoredTutorialResident);
        const bool financesChanged = liveOccupant->Budget != LE32(occupant->Data, 20) ||
            liveOccupant->NetWorth != LE32(occupant->Data, 24);
        // Reset with "No" refunds the last saved cash and property value.
        if ((financesChanged && !(tutorial && discardTutorialChanges)) ||
            (liveMembers.size() != savedCount && !restoreMember))
            return reject("The resident household changed before import");
        for (size_t i = 0; i < savedCount; ++i)
            if (liveMembers[i] != uint32_t(LE32(occupant->Data, 40 + i * 4)))
                return reject("The resident household members changed before import");
        if (restoreMember) {
            const auto id = neighbours.DefaultNeighbourByGUID.at(restoredTutorialResident);
            const auto found = neighbours.NeighbourByID.find(id);
            constexpr size_t familyField = TS1NeighborhoodProvider::PERSON_FAMILY_NUMBER;
            if (id <= 0 || found == neighbours.NeighbourByID.end() || !found->second ||
                found->second->GUID != restoredTutorialResident || found->second->PersonData.size() <= familyField)
                return reject("Cannot match the restored tutorial resident to their saved character");
            auto& assignment = found->second->PersonData[familyField];
            if (assignment != 0 && assignment != priorFamily)
                return reject("The restored tutorial resident belongs to another family");
            for (auto& other : saved) {
                if (other.Type != "FAMI" || &other == occupant) continue;
                auto count = size_t(LE32(other.Data, 36));
                for (size_t i = 0; i < count;) {
                    const size_t member = 40 + i * 4;
                    if (uint32_t(LE32(other.Data, member)) != restoredTutorialResident) {
                        ++i;
                        continue;
                    }
                    // Family zero is the tutorial's temporary holding roster.
                    if (other.ID != 0 || LE32(other.Data, 12) != 0 || LE32(other.Data, 16) != -1)
                        return reject("The restored tutorial resident belongs to another family");
                    other.Data.erase(other.Data.begin() + member, other.Data.begin() + member + 4);
                    SetLE32(other.Data, 36, int32_t(--count));
                }
            }
            assignment = priorFamily;
            occupant->Data.insert(occupant->Data.begin() + 44, 4, 0);
            SetLE32(occupant->Data, 44, int32_t(restoredTutorialResident));
            SetLE32(occupant->Data, 36, 2);
        }
        const auto propertyValue = LE32(occupant->Data, 24);
        const int64_t refund = int64_t(LE32(occupant->Data, 20)) + propertyValue;
        if (propertyValue < 0 || refund < std::numeric_limits<int32_t>::min() ||
            refund > std::numeric_limits<int32_t>::max())
            return reject("Cannot refund the previous house");
        SetLE32(occupant->Data, 12, 0);
        SetLE32(occupant->Data, 20, int32_t(refund));
        SetLE32(occupant->Data, 24, 0);
    }
    if (latestFamilyNumber == std::numeric_limits<int32_t>::max())
        return reject("No family number is available");
    unsigned familyId = 1;
    // The exported house also carries the tutorial template's original FAMI.
    familyIds.insert(uint16_t(family.FamilyID));
    const bool writeExport = tutorial || family.ExpansionInfo.Data.size()==31;
    if (writeExport && !tutorial) {
        // An export can outlive the resident that created it. Reserve its ID
        // before allocating the incoming family, including recoverable files.
        for (const auto& name : ListFamilyExports(userDir)) {
            const auto separator = name.rfind('_');
            if (separator==std::string::npos || separator+5>=name.size()) continue;
            const auto id = name.substr(separator+1, name.size()-separator-5);
            if (id.size()>5 || id.find_first_not_of("0123456789")!=std::string::npos) continue;
            const auto value = std::stoi(id);
            if (value>0 && value<=32767) familyIds.insert(uint16_t(value));
        }
    }
    while (familyId <= 32767 && familyIds.count(uint16_t(familyId))) ++familyId;
    if (familyId > 32767) return reject("No family identity is available");

    std::map<int32_t, int16_t> neighbourMap;
    std::set<std::string> usedNames;
    size_t nextNeighbour = neighbours.Entries.size() + 1;
    for (const auto& existing : neighbours.Entries) {
        if (!existing || existing->Unknown1 != 1) continue;
        if (existing->NeighbourID > 0)
            nextNeighbour = std::max(nextNeighbour, size_t(existing->NeighbourID) + 1);
        usedGuids.insert(existing->GUID);
        usedNames.insert(Lower(existing->Name));
    }
    for (const auto& member : family.Members) {
        if (nextNeighbour > 32767 || !neighbourMap.emplace(member.OldNeighbourID, int16_t(nextNeighbour++)).second)
            return reject("No neighbour identity is available");
    }
    for (const auto& entry : family.OldNeighbourGUIDs) {
        const auto existing = neighbours.DefaultNeighbourByGUID.find(entry.second);
        if (existing != neighbours.DefaultNeighbourByGUID.end())
            neighbourMap.emplace(entry.first, existing->second);
    }

    std::vector<Transaction::Change> changes;
    std::map<uint32_t, std::vector<RawIffChunk>> stagedCharacters;
    std::map<uint32_t,uint32_t> fresh;
    RawIffChunk familyRecord{"FAMI",uint16_t(familyId),0x10,"",family.FAMIData};
    SetLE32(familyRecord.Data, 12, destination);
    SetLE32(familyRecord.Data, 16, latestFamilyNumber + 1);
    std::map<uint32_t,std::vector<RawIffChunk>> templates;
    for (size_t i = 0; i < family.Members.size(); ++i) {
        const auto& member = family.Members[i];
        if (member.BodyStrings.empty() || member.GUID != family.GUIDs[i] ||
            member.OldNeighbourID <= 0 || (tutorial && member.Pet()))
            return reject("Invalid exported family member");
        TS1CharacterFiles::NewCharacter character;
        if (member.Pet()) character.TemplateGUID = member.BodyStrings.front()=="dog" ?
            TS1CharacterFiles::TEMPLATE_DOG_GUID : TS1CharacterFiles::TEMPLATE_CAT_GUID;
        auto [tpl, newTemplate] = templates.try_emplace(character.TemplateGUID);
        if (newTemplate) {
            std::vector<uint8_t> bytes;
            if (!TS1CharacterFiles::LoadObjectIff(character.TemplateGUID,bytes) ||
                !RawIff::Parse(bytes,tpl->second)) return reject("Cannot read a character template");
        }
        character.GUID = TS1CharacterFiles::NewGUID(nullptr, usedGuids);
        if (!character.GUID) return reject("No character GUID is available");
        usedGuids.insert(character.GUID);
        character.FirstName = member.FirstName;
        character.Bio = member.Bio;
        character.BodyStrings = member.BodyStrings;
        if (!member.CTSS.Type.empty()) {
            auto attributes = member.CTSS;
            attributes.ID = 2000;
            attributes.Label.clear();
            character.Extra.push_back(std::move(attributes));
        }
        // The archive stores a thumbnail. Reuse the installed resident's other
        // portraits when the template describes the same appearance.
        std::vector<uint8_t> residentBytes;
        std::vector<RawIffChunk> resident;
        if (TS1CharacterFiles::LoadObjectIff(member.GUID, residentBytes) &&
            RawIff::Parse(residentBytes, resident)) {
            const auto* body = RawIff::Find(resident, "STR#", 200);
            if (body && RawIff::ReadSTRValues(body->Data) == member.BodyStrings) {
                for (auto& image : resident) {
                    if (image.Type == "BMP_" && image.ID >= 2002 && image.ID <= 2006 &&
                        (image.ID != 2004 || member.Thumbnail.Type.empty()))
                        character.Extra.push_back(std::move(image));
                }
            }
        }
        if (!member.Thumbnail.Type.empty()) {
            auto thumbnail = member.Thumbnail;
            thumbnail.ID = 2004;
            thumbnail.Label = "thumbnail";
            character.Extra.push_back(std::move(thumbnail));
        }
        int fileNumber = -1;
        const auto userName = TS1CharacterFiles::NextUserName(userDir + "/Characters", usedNames, -1, &fileNumber);
        if (fileNumber < 0 || userName.empty()) return reject("No character filename is available");
        usedNames.insert(userName);
        Transaction::Change characterFile;
        const auto firstSlot = tutorial ? 5u : Transaction::FirstImportedCharacter;
        if (!Transaction::CaptureCharacter(userDir, destination, firstSlot + unsigned(i),
                unsigned(fileNumber), characterFile, error))
            return false;
        auto [staged, inserted] = stagedCharacters.emplace(character.GUID,
            TS1CharacterFiles::Clone(tpl->second, character, userName));
        if (!inserted) return reject("Duplicate imported character");
        characterFile.After = RawIff::Build(staged->second);
        changes.push_back(std::move(characterFile));

        auto neighbour = std::make_unique<Neighbour>();
        neighbour->Name = userName;
        neighbour->GUID = character.GUID;
        neighbour->NeighbourID = neighbourMap.at(member.OldNeighbourID);
        neighbour->PersonMode = member.PersonMode;
        neighbour->PersonData = member.PersonData;
        neighbour->PersonData.resize(std::max<size_t>(88, neighbour->PersonData.size()), 0);
        neighbour->PersonData[TS1NeighborhoodProvider::PERSON_FAMILY_NUMBER] = int16_t(familyId);
        for (const auto& relation : member.Relationships) {
            const auto target = neighbourMap.find(relation.first);
            if (target != neighbourMap.end()) neighbour->Relationships.emplace(target->second, relation.second);
        }
        neighbours.NeighbourByID[neighbour->NeighbourID] = neighbour.get();
        neighbours.DefaultNeighbourByGUID[neighbour->GUID] = neighbour->NeighbourID;
        neighbours.Entries.push_back(std::move(neighbour));
        SetLE32(familyRecord.Data, 40 + i * 4, int32_t(character.GUID));
        fresh.emplace(member.GUID,character.GUID);
        result.GUIDs.push_back(character.GUID);
        result.NeighbourIDs.push_back(neighbourMap.at(member.OldNeighbourID));
        result.Files.push_back(userDir+"/Characters/"+TS1CharacterFiles::FileNameFor(userName));
    }
    st::Writer rosterOutput(st::Endian::Little);
    neighbours.Write(nullptr, rosterOutput);
    roster->Data = rosterOutput.ToArray();
    saved.push_back(std::move(familyRecord));
    for (auto chunk : family.FamilyChunks) {
        chunk.ID = uint16_t(familyId);
        saved.push_back(std::move(chunk));
    }
    if (!StoreImportedInventory(saved, family, neighbourMap))
        return reject("Cannot merge the imported household inventories");
    if (destination) {
        // The OBJT table can still contain the GUIDs of an earlier generation.
        // Compose the old lookup with this import in one step for the lot loader.
        for (auto& alias : aliases) {
            auto replacement = fresh.find(alias.second);
            if (replacement != fresh.end()) alias.second = replacement->second;
        }
        for (const auto& member : fresh) aliases.emplace(member);
        if (aliases.size() > 65535) return reject("Too many house character aliases");
        RawIffChunk mapping{"Gtab",1,0x10,"",std::vector<uint8_t>(16 + 8*aliases.size())};
        SetLE32(mapping.Data,8,0x47746162);
        SetLE32(mapping.Data,12,int32_t(aliases.size()));
        size_t pos=16;
        for (const auto& alias : aliases) {
            SetLE32(mapping.Data,pos,int32_t(alias.first));
            SetLE32(mapping.Data,pos+4,int32_t(alias.second));
            pos+=8;
        }
        auto* existing = RawIff::Find(property,"Gtab",1);
        if (existing) *existing=std::move(mapping);
        else property.push_back(std::move(mapping));
        house.After = RawIff::Build(property);
    }
    neighbourhood.After = RawIff::Build(saved);
    if (priorFamily >= 0 && (provider->GameState.SavedVisits.count(priorFamily) ||
        RawIff::Find(saved, "ODHV", uint16_t(priorFamily)))) {
        Files::Formats::IFF::IffRawFile withReturn;
        if (!withReturn.Parse(neighbourhood.After, &error) ||
            !TS1NeighbourhoodWriter::RetireSavedHomeReturn(*provider, priorFamily, withReturn, &error)) return false;
        neighbourhood.After = withReturn.Write();
    }
    // Older archives may predate the expansion roster needed for a new export.
    if (writeExport) {
        if (const auto* info = RawIff::Find(saved, "NGBH", 1)) {
            st::Reader inventoryInput(info->Data, st::Endian::Little);
            try { exportedInventory.Read(nullptr, inventoryInput); }
            catch (...) { return reject("Cannot read household inventories for export"); }
        }
        const auto exportDir = userDir + "/Export";
#ifdef _WIN32
        const int created = ::_mkdir(exportDir.c_str());
#else
        const int created = ::mkdir(exportDir.c_str(), 0777);
#endif
        if (created != 0 && errno != EEXIST) return reject("Cannot create the household export directory");
        const bool magicResidence = destination>=90 && destination<=92;
        const auto addExport = [&](unsigned slot, uint16_t id, bool includeHouse, bool displaced) {
            Transaction::Change change;
            TS1FamilyImport::PreparedExport file;
            const bool existingResident = !tutorial && displaced;
            if (!BuildFamilyExport(userDir, id, saved, property, family.ExpansionInfo, neighbours, exportedInventory,
                                           stagedCharacters, includeHouse, file.Filename, file.Bytes, error,
                                           existingResident))
                return false;
            const auto conventionalName = file.Filename;
            const auto* record = RawIff::Find(saved, "FAMI", id);
            if (existingResident && (!record || !SelectHomeExport(userDir, destination, *record, file, error,
                    magicResidence)))
                return false;
            if (!Transaction::CaptureExport(userDir, destination, slot, file.Filename, change, error))
                return false;
            if (!tutorial && !displaced && change.Existed)
                return reject("An existing export occupies the new family's filename");
            if (existingResident && (change.Existed != file.Before.has_value() ||
                (file.Before && change.Before != *file.Before)))
                return reject("The displaced family's export changed during import");
            change.After = std::move(file.Bytes);
            changes.push_back(std::move(change));
            if (existingResident && magicResidence) {
                // Only retire the displaced family's own automatic archive.
                // Its new bin export and the incoming house publish together.
                TS1FamilyImport::PreparedExport previous;
                previous.Filename=conventionalName.substr(0,conventionalName.size()-4)+".MTF";
                if (!SelectHomeExport(userDir, destination, *record, previous, error, true)) return false;
                if (previous.Before) {
                    Transaction::Change retirement;
                    if (!Transaction::CaptureMagicImportRetirement(userDir, destination, previous.Filename,
                            retirement, error)) return false;
                    if (retirement.Before != *previous.Before)
                        return reject("The displaced family's old export changed during import");
                    changes.push_back(std::move(retirement));
                }
            }
            return true;
        };
        const unsigned exportSlot=tutorial?7:Transaction::ImportExport;
        if (!addExport(exportSlot, uint16_t(familyId), destination!=0, false) ||
            (priorFamily >= 0 && !addExport(exportSlot+1, uint16_t(priorFamily), false, true))) return false;
    }
    if (destination) changes.push_back(std::move(house));
    changes.push_back(std::move(neighbourhood));
    if (!Transaction::Commit(userDir, destination, changes, error)) return false;
    result.FamilyID = int16_t(familyId);
    result.HouseNumber = destination;
    if (priorFamily >= 0) provider->GameState.SavedVisits.erase(priorFamily);
    return true;
}

bool TS1FamilyImport::ResetTutorial(const std::string& userDir, const std::string& tutorialPath,
        std::string& error, bool discardChanges, uint32_t restoredResident) {
    std::vector<uint8_t> source;
    std::vector<RawIffChunk> property;
    TS1FamFile family;
    if (tutorialPath.empty() || tutorialPath != WorldContentFiles::Find(userDir, "Tutorial.FAM") ||
        !RawIff::ReadFile(tutorialPath, source) || !RawIff::Parse(source, property, true) ||
        !ParseFamily(tutorialPath, property, family, &error) || family.HouseNumber != 7 ||
        family.Members.size() != 2) {
        error = "Cannot read the tutorial template";
        return false;
    }
    Result result;
    return PublishFamily(userDir, family, 7, -1, true, std::move(property), result, error, discardChanges, restoredResident);
}

TS1FamilyImport::Result TS1FamilyImport::ImportToHouse(const std::string& userDir,
        const TS1FamFile& family, int destinationHouse, int expectedResidentFamily) {
    Result result;
    result.Ok = PublishFamily(userDir, family, destinationHouse, expectedResidentFamily, false,
        destinationHouse ? family.HouseChunks : std::vector<RawIffChunk>(), result, result.Error);
    return result;
}

std::vector<TS1FamilyImport::Result> TS1FamilyImport::ApplyPendingPatches(const std::string& userDir, const std::string& installRoot) {
    std::vector<Result> out;
    const auto dir = userDir + "/Patch";
    struct stat info;
    // The caller admits only a private save. Its queue must remain inside it;
    // never rename a file through a symlink back into commercial installation.
#if defined(__linux__) || defined(__APPLE__)
    const auto inspect = [](const std::string& path, struct stat& st) { return lstat(path.c_str(), &st); };
#else
    const auto inspect = [](const std::string& path, struct stat& st) { return stat(path.c_str(), &st); };
#endif
    if (inspect(dir, info) != 0) {
        if (errno != ENOENT) { Result r; r.Error = "cannot inspect family patch queue " + dir; out.push_back(r); }
        return out;
    }
    if (!S_ISDIR(info.st_mode)) { Result r; r.Error = "family patch queue is not a local directory: " + dir; out.push_back(r); return out; }
    std::vector<std::string> files;
#ifdef ST_WCF_DIRENT
    DIR* queue = opendir(dir.c_str());
    if (!queue) { Result r; r.Error = "cannot open family patch queue " + dir; out.push_back(r); return out; }
    bool listed = true;
    for (;;) {
        errno = 0; const auto* entry = readdir(queue);
        if (!entry) { listed = errno == 0; break; }
        const std::string name = entry->d_name;
        if (name != "." && name != "..") files.push_back(name);
    }
    if (closedir(queue) != 0) listed = false;
    if (!listed) { Result r; r.Error = "cannot list complete family patch queue " + dir; out.push_back(r); return out; }
#else
    Result unavailable; unavailable.Error = "this platform cannot enumerate the pending family patch queue";
    out.push_back(unavailable); return out;
#endif
    std::sort(files.begin(), files.end());
    for (const auto& filename : files) {
        const auto lower = Lower(filename);
        const bool applied = lower.size() >= 12 && lower.substr(lower.size() - 12) == ".fam.applied";
        if (!applied && (lower.size() < 4 || lower.substr(lower.size() - 4) != ".fam")) continue;
        if (applied && installRoot.empty()) continue;
        Result result;
        const auto path = dir + "/" + filename;
        const auto receipt = path + ".applied";
        if (filename.find_first_of("/\\") != std::string::npos ||
            inspect(path, info) != 0 || !S_ISREG(info.st_mode)) {
            result.Error = "family patch is not a local file: " + path; out.push_back(result); break;
        }
        if (!applied && (inspect(receipt, info) == 0 || errno != ENOENT)) {
            result.Error = "family patch receipt already exists or cannot be inspected: " + receipt;
            out.push_back(result); break;
        }
        TS1FamFile family; family.Path = path;
        if (applied && !TrustedInstallerFamily(family, installRoot)) continue;
        if (!Read(path, family, &result.Error)) {
            if (result.Error.empty()) result.Error = "invalid family patch " + path;
            out.push_back(result); break;
        }
        if (applied) {
            result = RepairAppliedHouse(userDir, family, installRoot);
            if (!result.Ok || !result.Skipped) out.push_back(result);
            if (!result.Ok) break;
            continue;
        }
        Options options; options.TemplateRoot = installRoot;
        // The queue is explicit installer authority. Preserve the house's
        // member GUIDs and permit an interrupted commit to finish its house.
        options.BootstrapRecovery = true;
        result = Import(userDir, family, options);
        if (result.Ok && rename(path.c_str(), receipt.c_str()) != 0) {
            result.Ok = false; result.Error = "family patch committed but queue receipt failed: " + path;
        }
        out.push_back(result);
        if (!result.Ok) break;
    }
    return out;
}

std::vector<TS1FamilyImport::Result> TS1FamilyImport::InstallTemplates(const std::string& userDir, const std::string& installRoot, bool bootstrapRecovery,
                                                                        const std::function<void(size_t, size_t)>& progress) {
    std::vector<Result> out;
    auto dir = installRoot + "/TemplateFamilyUnleashed";
    auto files = WorldContentFiles::List(dir);
    if (files.empty()) // builds without dirent: the six families the Unleashed installer ships
        for (auto n : { "Burb_11.FAM", "Charming_13.FAM", "Goth Sr_12.FAM", "Hick_10.FAM", "Kat_6.FAM", "Strays_4000.FAM" })
            if (Exists(dir + "/" + n)) files.push_back(n);
    std::sort(files.begin(), files.end());
    size_t total = 0, done = 0;
    for (auto& f : files) if (Lower(f).size() >= 4 && Lower(f).substr(Lower(f).size() - 4) == ".fam") total++;
    if (progress) progress(0, total);
    for (auto& f : files) {
        if (Lower(f).size() < 4 || Lower(f).substr(Lower(f).size() - 4) != ".fam") continue;
        TS1FamFile fam;
        Result r;
        if (!Read(dir + "/" + f, fam, &r.Error)) { out.push_back(r); if (progress) progress(++done, total); continue; }
        Options options; options.BootstrapRecovery = bootstrapRecovery; options.TemplateRoot = installRoot;
        out.push_back(Import(userDir, fam, options));
        if (progress) progress(++done, total);
    }
    return out;
}

}}}
