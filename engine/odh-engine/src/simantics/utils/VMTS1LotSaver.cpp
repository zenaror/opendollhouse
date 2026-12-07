/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// TS1(sims): writes the running lot back into its The Sims 1 house file. See VMTS1LotSaver.h.
// The conversions mirror FreeSO tso.simantics/Utils/VMTS1ActivatorNew.cs (the TS1 house reader) field by field.
#include "simantics/utils/VMTS1LotSaver.h"
#include "odh/property_architecture_value.hpp"
#include "simantics/utils/VMTS1ObjectNames.h"
#include "simantics/utils/VMTS1PropertyObjects.h"
#include "files/Hash.h"
#include "files/formats/iff/chunks/SIMI.h"
#include "simantics/primitives/VMTS1Budget.h"
#include "simantics/utils/VMTS1InteractionCheckpoint.h"
#include "simantics/utils/VMTS1HierarchyPersistence.h"
#include "simantics/utils/VMTS1BudgetPersistence.h"
#include "simantics/utils/VMTS1ActionIcon.h"
#include "simantics/utils/VMTS1BehaviorVersion.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "simantics/VMClock.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/Routing/VMTS1Locomotion.h"
#include "simantics/engine/TS1RouteContinuation.h"
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMQueuedAction.h"
#include "simantics/engine/VMTS1Neighbourhood.h"
#include "simantics/engine/VMTS1Travel.h"
#include "simantics/engine/translator/VMRoutine.h"
#include "simantics/model/VMStackObjectVariable.h"
#include "simantics/model/VMPersonDataVariable.h"
#include "simantics/model/VMMotive.h"
#include "simantics/model/Routing/VMObstacle.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "content/TS1NeighbourhoodWriter.h"
#include "files/formats/iff/IffRawFile.h"
#include "files/formats/iff/IffFieldEncode.h"
#include "files/formats/iff/chunks/OBJMWriter.h"
#include "files/formats/iff/chunks/ARRYWriter.h"
#include "files/formats/iff/chunks/ARRY.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "files/formats/iff/chunks/OBJf.h"
#include "files/formats/iff/chunks/OBJT.h"
#include "files/formats/iff/chunks/BHAV.h"
#include "core/io.h"
#include <memory>
#ifdef __vita__
#include <climits>
#include <psp2/io/fcntl.h>
#endif
#include "files/LoadProgress.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <unordered_map>

using namespace FSO::Files::Formats::IFF;
using namespace FSO::Files::Formats::IFF::Chunks;
using namespace FSO::SimAntics;
using namespace FSO::SimAntics::Model;
using FSO::LotView::Model::LotTilePos;
using FSO::LotView::Model::FloorTile;
using FSO::LotView::Model::WallTile;
using FSO::LotView::Model::WallSegments;

namespace {

// ------------------------------------------------------------------ small helpers

void Put16(std::vector<uint8_t>& o, uint16_t v) { o.push_back((uint8_t)v); o.push_back((uint8_t)(v >> 8)); }
void Put32(std::vector<uint8_t>& o, uint32_t v) { for (int k = 0; k < 4; k++) o.push_back((uint8_t)(v >> (8 * k))); }
uint32_t LE32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
uint16_t LE16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

std::string Pad2(int v) { char b[8]; snprintf(b, sizeof b, "%02d", v); return b; }

// DVD 591e31 writes a null instance as an empty string. An unsupported
// native clip instead leaves the previous classic snapshot available.
std::optional<std::string> ClassicAnimationRecord(const VMAnimationState* clip, bool frozen = false) {
    if (!clip) return std::string{};
    if (!clip->TS1Clock || !clip->Anim || clip->Anim->Name.empty() ||
        clip->Anim->Name.find(';') != std::string::npos ||
        clip->Anim->Name.find('\0') != std::string::npos ||
        !std::isfinite(clip->TS1Phase) || clip->TS1Phase < 0 || clip->TS1Phase > 1 ||
        !std::isfinite(clip->Speed) || !std::isfinite(clip->Weight) || clip->Weight < 0)
        return std::nullopt;
    const double rate = frozen ? 0 : std::abs(double(clip->Speed)) * 1000;
    const double weight = double(clip->Weight) * 1000;
    if (rate > std::numeric_limits<int32_t>::max() || weight > std::numeric_limits<int32_t>::max() ||
        (!frozen && rate < 1 && (clip->Speed != 0 || clip->PlayingBackwards)))
        return std::nullopt;
    const auto signedRate = clip->PlayingBackwards ? -int32_t(rate) : int32_t(rate);
    auto record = clip->Anim->Name + ';' + std::to_string(clip->TS1CompositionPriority) + ';' +
        std::to_string(signedRate) + ';' + std::to_string(int32_t(double(clip->TS1Phase) * 1000)) + ';' +
        std::to_string(int32_t(weight)) + (frozen ? ";0;0;0" :
            (clip->Loop ? ";1;" : ";0;") + std::to_string(clip->TS1RootTranslationMode) + ';' +
            std::to_string(clip->TS1RootRotationMode));
    // The original animation writer formats the record in a 1 KiB buffer.
    if (record.size() >= 1024) return std::nullopt;
    return record;
}

void ProjectClassicAnimations(const VMAvatar& avatar, OBJMPerson& person) {
    if (avatar.TS1ExternalAnimationClock) return;
    const auto& controller = avatar.TS1AnimationController;
    const auto& motion = avatar.TS1ModelMotion;
    const auto modelState = motion.Kind == Engine::Routing::TS1MotionKind::None
        ? controller.ModelState : motion.ModelState;
    // DVD 591c5c suppresses the foreground for locomotion states. The carry
    // and posture channels are saved independently of that test.
    const bool saveForeground = modelState >= 0 && modelState <= 3;
    if (!saveForeground || avatar.Animations.size() <= 1) {
        const auto* foreground = saveForeground ? avatar.CurrentAnimationState() : nullptr;
        const auto* terminal = saveForeground && !foreground ? avatar.TS1ContainedTerminalPoseForSave() : nullptr;
        const auto record = ClassicAnimationRecord(terminal ? terminal : foreground, terminal != nullptr);
        const auto events = controller.OriginalLifecycle ? controller.EventsRun :
            (foreground ? foreground->EventsRun : 0);
        if (record && events >= 0 && events <= 255) {
            person.Animation = *record;
            person.AnimEventCount = events;
            if (terminal) person.Engaged = 0;
            else if (controller.OriginalLifecycle) person.Engaged = controller.ScriptActive;
            else if (!foreground || foreground->TS1ScriptAnimation) person.Engaged = foreground != nullptr;
        }
    }
    if (const auto carry = ClassicAnimationRecord(avatar.CarryAnimationState.get()))
        person.CarryAnimation = *carry;
    if (const auto background = ClassicAnimationRecord(avatar.TS1BackgroundAnimationState.get()))
        person.BaseAnimation = *background;
}

// ------------------------------------------------------------------ objt (raw, lossless)

/// The objt chunk: 12-byte header (pad, version, "tjbo"), entries, then a terminator entry (GUID 0) and whatever
/// follows it. Entries are kept as their original bytes; new ones are appended before the terminator.
struct OBJTRaw {
    struct Entry {
        uint32_t GUID = 0;
        uint16_t Unknown1a = 0, InitTreeVersion = 0, Unknown2a = 0, MainTreeVersion = 0, TypeID = 0, OBJDType = 0;
        std::string Name;
        int32_t Extra = 0; // version > 2
        std::vector<uint8_t> Raw;

        void UpdateBehaviorVersion(const FSO::Content::GameObject& object,
                                   const FSO::Content::GameGlobal* globals) {
            const auto [initVersion, mainVersion] =
                FSO::SimAntics::Utils::ClassicEntryVersions(object, globals);
            Unknown1a = uint16_t(initVersion);
            InitTreeVersion = uint16_t(initVersion >> 16);
            Unknown2a = uint16_t(mainVersion);
            MainTreeVersion = uint16_t(mainVersion >> 16);
            // Preserve all other bytes of an existing row, including padding.
            if (!Raw.empty()) for (unsigned i = 0; i < 4; ++i) {
                Raw[4 + i] = uint8_t(initVersion >> (8 * i));
                Raw[8 + i] = uint8_t(mainVersion >> (8 * i));
            }
        }
    };
    std::vector<uint8_t> Header;
    int32_t Version = 2;
    std::vector<Entry> Entries;
    std::vector<uint8_t> Tail;

    bool Parse(const std::vector<uint8_t>& d) {
        if (d.size() < 12) return false;
        Header.assign(d.begin(), d.begin() + 12);
        Version = (int32_t)LE32(d.data() + 4);
        size_t p = 12;
        while (p + 4 <= d.size()) {
            uint32_t guid = LE32(d.data() + p);
            if (guid == 0) break;
            size_t s = p;
            if (p + 16 > d.size()) return false;
            Entry e;
            e.GUID = guid;
            e.Unknown1a = LE16(d.data() + p + 4); e.InitTreeVersion = LE16(d.data() + p + 6);
            e.Unknown2a = LE16(d.data() + p + 8); e.MainTreeVersion = LE16(d.data() + p + 10);
            e.TypeID = LE16(d.data() + p + 12); e.OBJDType = LE16(d.data() + p + 14);
            p += 16;
            while (p < d.size() && d[p] != 0) e.Name += (char)d[p++];
            p++;
            if (e.Name.size() % 2 == 0) p++; //pad to short width
            if (Version > 2) { if (p + 4 <= d.size()) e.Extra = (int32_t)LE32(d.data() + p); p += 4; }
            if (p > d.size()) return false;
            e.Raw.assign(d.begin() + (long)s, d.begin() + (long)p);
            Entries.push_back(std::move(e));
        }
        Tail.assign(d.begin() + (long)std::min(p, d.size()), d.end());
        return true;
    }
    static std::vector<uint8_t> Encode(const Entry& e, int32_t version) {
        std::vector<uint8_t> o;
        Put32(o, e.GUID);
        Put16(o, e.Unknown1a); Put16(o, e.InitTreeVersion); Put16(o, e.Unknown2a); Put16(o, e.MainTreeVersion);
        Put16(o, e.TypeID); Put16(o, e.OBJDType);
        for (char c : e.Name) o.push_back((uint8_t)c);
        o.push_back(0);
        if (e.Name.size() % 2 == 0) o.push_back(0xA3);
        if (version > 2) Put32(o, (uint32_t)e.Extra);
        return o;
    }
    std::vector<uint8_t> Write() const {
        std::vector<uint8_t> o(Header);
        for (auto& e : Entries) o.insert(o.end(), e.Raw.begin(), e.Raw.end());
        o.insert(o.end(), Tail.begin(), Tail.end());
        return o;
    }
    Entry* ByGUID(uint32_t guid) { for (auto& e : Entries) if (e.GUID == guid) return &e; return nullptr; }
    const Entry* ByType(uint16_t t) const { for (auto& e : Entries) if (e.TypeID == t) return &e; return nullptr; }
};

/// ADDED(sims) save progress: the data of chunk objt #0 of a house file through its resource map (rsmp): the first
/// 2 KB (file header + rsmp, which the game and IffRawFile write right after the header; ~0.5 KB in a house), then the
/// chunk itself -- 2-3 reads instead of the whole file (~400 KB; the ~100 files took ~2.6 s of a save on the 3DS,
/// now ~0.3 s; byte-identical saves, simsave roundtrip). The reader opens and closes a private handle (never the shared FilePool: the saver rewrites one of these files right after). Returns 1 with `out`
/// set, 0 when the file has no usable rsmp / objt entry (the caller reads it whole), -1 when the file cannot be opened.
int ReadObjtChunk(const std::string& path, std::vector<uint8_t>& out) {
    auto be32 = [](const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; };
    auto le32 = [](const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); };
#if defined(__vita__)
    // Keep this handle private because the lot writer may replace this path.
    struct PrivateFile {
        SceUID Id;
        ~PrivateFile() { if (Id >= 0) sceIoClose(Id); }
    } file{sceIoOpen(path.c_str(), SCE_O_RDONLY, 0)};
    if (file.Id < 0) return -1;
    const auto readAt = [&](int64_t off, uint32_t len, std::vector<uint8_t>& buf) {
        buf.resize(len);
        for (size_t pos = 0; pos < len;) {
            const auto count = std::min<size_t>(len - pos, INT_MAX);
            const auto read = sceIoPread(file.Id, buf.data() + pos, count, off + static_cast<int64_t>(pos));
            if (read < 0 || size_t(read) != count) return false;
            pos += count;
        }
        return true;
    };
#else
    const auto close = [](FILE* f) { std::fclose(f); };
    std::unique_ptr<FILE, decltype(close)> file(std::fopen(path.c_str(), "rb"), close);
    if (!file) return -1;
    const auto readAt = [&](int64_t off, uint32_t len, std::vector<uint8_t>& buf) {
        buf.resize(len);
        return len == 0 || (st::SeekFile(file.get(), off, SEEK_SET) && std::fread(buf.data(), 1, len, file.get()) == len);
    };
#endif
    std::vector<uint8_t> head(2048);
#if defined(__vita__)
    const auto firstRead = sceIoRead(file.Id, head.data(), head.size());
    if (firstRead < 0) return 0;
    const size_t n = size_t(firstRead);
#else
    const size_t n = std::fread(head.data(), 1, head.size(), file.get());
#endif
    int result = 0;
    head.resize(n);
    do {
        if (n < 64 + 76 || std::memcmp(head.data(), "IFF FILE 2.", 11) != 0) break;
        uint32_t rsmpOff = be32(&head[60]);
        if (rsmpOff < 64) break;
        std::vector<uint8_t> rsmp;
        if (uint64_t(rsmpOff) + 76 <= head.size()) rsmp.assign(head.begin() + rsmpOff, head.begin() + rsmpOff + 76);
        else if (!readAt(rsmpOff, 76, rsmp)) break;
        if (std::memcmp(rsmp.data(), "rsmp", 4) != 0) break;
        uint32_t rsmpSize = be32(&rsmp[4]);
        if (rsmpSize < 76 + 20 || rsmpSize > (1u << 20)) break;
        std::vector<uint8_t> rd;
        if (uint64_t(rsmpOff) + rsmpSize <= head.size()) rd.assign(head.begin() + rsmpOff + 76, head.begin() + rsmpOff + rsmpSize);
        else if (!readAt(int64_t(rsmpOff) + 76, rsmpSize - 76, rd)) break;
        // reserved(4) version(4) 'pmsr'(4) size(4) typeCount(4) { type(4, reversed) count(4) { offset(4) id(2) flags(2) name\0 } }
        if (std::memcmp(&rd[8], "pmsr", 4) != 0) break;
        uint32_t version = le32(&rd[4]);
        uint32_t types = le32(&rd[16]);
        size_t p = 20;
        uint32_t objtOff = 0;
        bool ok = true;
        for (uint32_t t = 0; t < types && ok && objtOff == 0; t++) {
            if (p + 8 > rd.size()) { ok = false; break; }
            bool isObjt = rd[p + 3] == 'o' && rd[p + 2] == 'b' && rd[p + 1] == 'j' && rd[p] == 't';
            uint32_t count = le32(&rd[p + 4]);
            p += 8;
            for (uint32_t i = 0; i < count; i++) {
                if (p + (version == 0 ? 8 : 10) > rd.size()) { ok = false; break; }
                uint32_t off = le32(&rd[p]);
                uint32_t id = version == 0 ? (uint32_t)(rd[p + 4] | (rd[p + 5] << 8)) : le32(&rd[p + 4]);
                p += version == 0 ? 8 : 10;
                if (version == 0) { // name: zero-terminated, padded to an even length
                    size_t z = p;
                    while (z < rd.size() && rd[z] != 0) z++;
                    if (z >= rd.size()) { ok = false; break; }
                    size_t len = z - p + 1;
                    p += (len + 1) & ~(size_t)1;
                } else { // version 1: Pascal string
                    if (p >= rd.size()) { ok = false; break; }
                    p += 1 + rd[p];
                }
                if (isObjt && id == 0) { objtOff = off; break; }
            }
        }
        if (!ok || objtOff < 64) break;
        std::vector<uint8_t> ch;
        if (!readAt(objtOff, 76, ch) || std::memcmp(ch.data(), "objt", 4) != 0) break;
        uint32_t size = be32(&ch[4]);
        if (size < 76 || ((uint32_t)ch[8] << 8 | ch[9]) != 0) break; // must be objt #0
        if (!readAt(int64_t(objtOff) + 76, size - 76, out)) { out.clear(); break; }
        result = 1;
    } while (false);
    return result;
}

/// objt entries of the other house files of the folder (the game wrote those, so their unknown fields are right),
/// for types the house did not have. Read once per save, on the first new type; only the objt chunk is kept.
struct OtherHouseTypes {
    bool Loaded = false;
    std::map<uint32_t, OBJTRaw::Entry> ByGUID;
    void Load(const std::string& housesDir, const std::function<void(int)>& progress = nullptr) {
        Loaded = true;
        for (int h = 0; h < 100; h++) {
            if (progress) progress(h); // ADDED(sims) save progress: ~100 house files
            std::string path = housesDir + "/House" + Pad2(h) + ".iff";
            std::vector<uint8_t> objtData;
            int got = ReadObjtChunk(path, objtData); // ADDED(sims): only the objt chunk (was: the whole file)
            if (got < 0) continue;                    // no such house
            if (got == 0) {                           // no usable resource map: the whole file, as before
                std::vector<uint8_t> data;
                if (!st::ReadAllBytes(path, data)) continue;
                IffRawFile f;
                if (!f.Parse(data)) continue;
                auto c = f.Find("objt", 0);
                if (!c) continue;
                objtData = c->Data;
            }
            OBJTRaw t;
            if (!t.Parse(objtData)) continue;
            for (auto& e : t.Entries) ByGUID.emplace(e.GUID, e);
        }
    }
};

// ------------------------------------------------------------------ original records

struct Decoded {
    bool OK = false;
    OBJMInstance Inst;
    std::string Unhandled;
    uint16_t TypeID = 0;
    std::vector<uint8_t> Raw;
    int32_t OffsetParity = 0;
};

const OBJD* ContentOBJD(uint32_t guid) {
    auto content = FSO::Content::Content::Get();
    if (content == nullptr) return nullptr;
    auto res = content->WorldObjects->Get(guid, false);
    return res ? res->OBJ : nullptr;
}

int16_t DirIndexOf(VMEntity* e, bool ts1) {
    if (auto ava = dynamic_cast<VMAvatar*>(e)) {
        using namespace FSO::SimAntics::Engine::Routing;
        const auto& motion = ava->TS1ModelMotion;
        if (ts1 && ava->UsesTS1OriginalLocomotion() && ava->TS1MotionPositionKnown &&
            ava->TS1AnimationController.MotionStepKnown && motion.Kind == TS1MotionKind::Route &&
            motion.Status == 1 && (motion.ModelState == static_cast<int>(OBJMRoutingState::Walking) ||
                                   motion.ModelState == 10))
            return static_cast<int16_t>(TS1PublishedGaitDirection(ava->RadianDirection()));
        // FreeSO ConvertAvatar: RadianDirection = ObjectData[Direction] * PI/4
        int d = (int)std::lround(ava->RadianDirection() / (M_PI / 4.0));
        return (int16_t)(((d % 8) + 8) % 8);
    }
    return e->GetValue(VMStackObjectVariable::Direction);
}

VMEntity* RootContainer(VMEntity* e) {
    int guard = 0;
    while (e->Container != nullptr && guard++ < 32) e = e->Container;
    return e;
}

struct TileKey {
    int8_t Level; int16_t X, Y;
    bool operator<(const TileKey& o) const { return std::tie(Level, Y, X) < std::tie(o.Level, o.Y, o.X); }
};

// ------------------------------------------------------------------ architecture (the loader's decode, re-run)

template<class ID>
std::unordered_map<ID, uint16_t> BuildDict(const std::vector<std::pair<std::string, ID>>& entries, bool floors) {
    auto content = FSO::Content::Content::Get();
    std::unordered_map<ID, uint16_t> result;
    for (auto& en : entries) {
        std::string name = en.first;
        size_t dot = name.find('.');
        name = FSO::Content::ToLowerInvariant(dot == std::string::npos ? name : name.substr(0, dot));
        if (floors) {
            auto& c = content->WorldFloors->DynamicFloorFromID;
            auto it = c.find(name);
            if (it != c.end()) result[en.second] = it->second;
        } else {
            auto& c = content->WorldWalls->DynamicWallFromID;
            auto it = c.find(name);
            if (it != c.end()) result[en.second] = it->second;
        }
    }
    return result;
}

/// FLRm/WALm payload: header (pad, version, magic), count, entries (name, pad, int32, id byte, 5 + 2*chunkid bytes).
struct WALmRaw {
    std::vector<uint8_t> Header;
    struct Entry {
        std::string Name;
        uint8_t ID = 0;
        uint16_t FullID = 0;
        uint32_t ResourceCount = 0;
        uint16_t ResourceID = 0;
        std::vector<uint8_t> Raw;
    };
    std::vector<Entry> Entries;
    std::vector<uint8_t> Tail;
    uint16_t ChunkID = 0;
    bool Parse(const std::vector<uint8_t>& d, uint16_t chunkId) {
        ChunkID = chunkId;
        if (d.size() < 16) return false;
        Header.assign(d.begin(), d.begin() + 12);
        uint32_t count = LE32(d.data() + 12);
        size_t p = 16;
        for (uint32_t i = 0; i < count; i++) {
            size_t s = p;
            Entry e;
            while (p < d.size() && d[p] != 0) e.Name += (char)d[p++];
            p++;
            if (e.Name.size() % 2 == 0) p++;
            const auto entryBytes = 10 + size_t(chunkId) * 2;
            if (p > d.size() || d.size() - p < entryBytes) return false;
            e.ResourceCount = LE32(d.data() + p);
            e.FullID = LE16(d.data() + p + 4);
            e.ID = d[p + 4];
            if (chunkId == 1) e.ResourceID = LE16(d.data() + p + 6);
            p += entryBytes;
            e.Raw.assign(d.begin() + (long)s, d.begin() + (long)p);
            Entries.push_back(std::move(e));
        }
        Tail.assign(d.begin() + (long)p, d.end());
        return true;
    }
    void Add(const std::string& name, uint8_t id) {
        Entry e;
        e.Name = name;
        e.ID = id;
        e.FullID = 256 + id;
        e.ResourceCount = 1;
        e.ResourceID = ChunkID == 1 ? 1 : 0;
        auto& o = e.Raw;
        for (char c : name) o.push_back((uint8_t)c);
        o.push_back(0);
        if (name.size() % 2 == 0) o.push_back(0xA3);
        Put32(o, 1);
        o.push_back(id);
        // shipped entries: chunk 0 "01 00 00 00 00", chunk 1 "01 01 00 00 00 00 00"
        o.push_back(1);
        for (int k = 0; k < 4 + ChunkID * 2; k++) o.push_back((ChunkID == 1 && k == 0) ? 1 : 0);
        Entries.push_back(std::move(e));
    }
    std::vector<uint8_t> Write() const {
        std::vector<uint8_t> o(Header);
        Put32(o, (uint32_t)Entries.size());
        for (auto& e : Entries) o.insert(o.end(), e.Raw.begin(), e.Raw.end());
        o.insert(o.end(), Tail.begin(), Tail.end());
        return o;
    }
};

bool DecodeARRY(IffRawFile& f, uint16_t id, ARRY& out) {
    auto c = f.Find("Arry", id);
    if (!c) return false;
    st::Reader r(c->Data, st::Endian::Little);
    out.ChunkID = id;
    out.Read(nullptr, r);
    return true;
}

uint16_t SwapRoadPattern(uint16_t pattern) {
    if (pattern == 10) return 11;
    if (pattern == 11) return 10;
    return pattern;
}

// The staged classic grids preserve independent floor flags and raw wall
// records that the rendering representation normalizes.
std::optional<int32_t> AppraiseArchitecture(IffRawFile& file, unsigned width) {
    const auto* content = FSO::Content::Content::Get();
    if (!content || !content->WorldFloors || !content->WorldWalls || width == 0 || width > 64)
        return std::nullopt;
    auto& floorCatalog = *content->WorldFloors;
    auto& wallCatalog = *content->WorldWalls;
    if (!floorCatalog.Globals() || !wallCatalog.Globals()) return std::nullopt;

    odh::SavedArchitecture snapshot;
    snapshot.width = snapshot.height = width;
    snapshot.advanced = file.Find("Arry", 11) != nullptr;
    const auto grid = [&](uint16_t id, int stride) -> std::vector<uint8_t> {
        ARRY array;
        if (!DecodeARRY(file, id, array) || array.Width != array.Height ||
            array.Width < int(width) || array.Width > 64 || array.ByteSize() != stride ||
            array.Data.size() != size_t(array.Width) * array.Height * stride) return {};
        auto data = array.TransposeData();
        for (unsigned y = 1; y < width; ++y) {
            auto source = data.begin() + y * array.Width * stride;
            std::copy_n(source, width * stride, data.begin() + y * width * stride);
        }
        data.resize(size_t(width) * width * stride);
        return data;
    };
    const int floorStride = snapshot.advanced ? 2 : 1;
    const int wallStride = snapshot.advanced ? 14 : 8;
    for (int story = 0; story < 2; ++story) {
        auto& level = snapshot.levels[size_t(story)];
        const auto floors = grid((snapshot.advanced ? 11 : 1) + story * 100, floorStride);
        const auto walls = grid((snapshot.advanced ? 12 : 2) + story * 100, wallStride);
        auto flags = grid(8 + story * 100, 1);
        if (floors.empty() || walls.empty() || flags.empty()) return std::nullopt;
        level.flags = std::move(flags);
        const size_t cells = size_t(width) * width;
        level.floors.resize(cells);
        level.walls.resize(cells);
        for (size_t n = 0; n < cells; ++n) {
            const auto* floor = floors.data() + n * floorStride;
            const auto* wall = walls.data() + n * wallStride;
            level.floors[n] = snapshot.advanced ? LE16(floor) : *floor;
            const auto field = [&](int index) -> uint16_t {
                return snapshot.advanced ? LE16(wall + 2 + 2 * index) : wall[2 + index];
            };
            level.walls[n] = {wall[0], wall[1], field(0), field(1), field(2), field(3), field(4), field(5)};
        }
    }
    snapshot.pools = grid(9, 1);
    if (snapshot.pools->empty()) return std::nullopt;

    odh::PropertyArchitecturePrices prices;
    for (uint16_t style = 0; style < 256; ++style) prices.structural[style] = 0;
    for (const auto style : FSO::Content::WorldWallProvider::WallStyleIDs) {
        const auto* entry = wallCatalog.GetWallStyle(style);
        if (!entry || entry->Price < 0) return std::nullopt;
        prices.structural[style] = entry->Price;
    }
    prices.structural[255] = prices.structural.at(1);
    if (const auto pool = floorCatalog.Entries.find(65535); pool != floorCatalog.Entries.end())
        prices.pool_tile_price = pool->second.Price;

    // Apply the localized catalog to the IDs used in the raw save. Older
    // byte-wide grids can only refer to the low byte of a declared alias.
    const auto bind = [&](const char* type, bool floor, const auto& catalog, const auto& byName, auto& table) {
        for (const auto& entry : catalog) if (entry.first < 256) table[entry.first] = entry.second.Price;
        const int preferred = floor && !snapshot.advanced ? 0 : 1;
        const auto* map = file.Find(type, preferred);
        if (!map) map = file.Find(type, 1 - preferred);
        if (!map) return true;
        WALmRaw raw;
        if (!raw.Parse(map->Data, map->ID)) return false;
        std::set<uint16_t> ids;
        for (const auto& entry : raw.Entries) {
            const uint16_t id = snapshot.advanced && (!floor || map->ID == 1) ? entry.FullID : entry.ID;
            if (entry.ResourceCount != 1 || (map->ID == 1 && entry.ResourceID != 1) ||
                !ids.insert(id).second) return false;
            if (floor ? !FSO::Content::WorldFloorProvider::IsSavedFloorAlias(id)
                      : (id < 31 || id == 65535 || (id >= 248 && id <= 255))) return false;
            table.erase(id);
            const auto name = FSO::Content::ToLowerInvariant(entry.Name.substr(0, entry.Name.rfind('.')));
            const auto alias = byName.find(name);
            if (alias == byName.end()) continue;
            const auto found = catalog.find(alias->second);
            if (found != catalog.end()) table[id] = found->second.Price;
        }
        return true;
    };
    if (!bind("FLRm", true, floorCatalog.Entries, floorCatalog.DynamicFloorFromID, prices.floors) ||
        !bind("WALm", false, wallCatalog.Entries, wallCatalog.DynamicWallFromID, prices.wallpaper))
        return std::nullopt;
    prices.wallpaper[0] = 0;
    const auto result = odh::inspect_property_architecture_value(snapshot, prices);
    return result.status == odh::PropertyArchitectureValueStatus::resolved
        ? std::optional<int32_t>(result.total) : std::nullopt;
}

} // namespace

// ================================================================== VMTS1LotSaver

std::string VMTS1LotSaver::UserHousePath(int16_t houseNumber) {
    auto content = FSO::Content::Content::Get();
    if (content == nullptr || !content->Neighborhood) return std::string();
    return content->Neighborhood->UserPath + "/Houses/House" + Pad2(houseNumber) + ".iff";
}

void VMTS1LotSaver::ThumbnailSizeOf(const std::string& housePath, int32_t& width, int32_t& height, int32_t* ax, int32_t* ay, int32_t* openYOff) {
    width = 264; height = 144;
    if (ax) *ax = width / 2;
    if (ay) *ay = height * 6 / 10;
    if (openYOff) *openYOff = 0;
    IffRawFile f;
    if (!f.Load(housePath)) return;
    auto c = f.Find("BMP_", 512);
    if (c && c->Data.size() >= 26 && c->Data[0] == 'B' && c->Data[1] == 'M') {
        const int32_t w = (int32_t)LE32(c->Data.data() + 18);
        const int64_t h = (int32_t)LE32(c->Data.data() + 22);
        if (w > 0 && w <= 1024 && h != 0 && std::abs(h) <= 1024) {
            width = w; height = (int32_t)std::abs(h);
        }
    }
    if (ax) *ax = width / 2;
    if (ay) *ay = height * 6 / 10;
    // Invert the complete retained PC map transform, not just its first two
    // THMB fields. Otherwise a freshly saved lot shifts vertically and may be
    // cut off inside its original-sized BMP (e.g. House07 BaseYOff = -18).
    if (auto t = f.Find("THMB", 512)) if (t->Data.size() >= 20) {
        const int64_t x = (int32_t)LE32(t->Data.data()) - (int64_t)(int32_t)LE32(t->Data.data() + 12);
        const int64_t y = (int32_t)LE32(t->Data.data() + 4) + (int64_t)(int32_t)LE32(t->Data.data() + 8);
        const int64_t dy = (int32_t)LE32(t->Data.data() + 16);
        // Keep the same 1024px picture budget for the padded render canvas.
        // Reject malformed anchors together rather than partially applying them.
        if (x >= 0 && x <= 1024 && y >= 0 && y <= 1024 && y + dy >= 0 && y + dy <= 1024) {
            if (ax) *ax = (int32_t)x;
            if (ay) *ay = (int32_t)y;
            if (openYOff) *openYOff = (int32_t)dy;
        }
    }
}

bool VMTS1LotSaver::SaveHouse(const std::string& sourcePath, const std::string& destPath) {
    std::vector<uint8_t> out;
    if (!BuildHouse(sourcePath, out)) return false;
    IffRawFile f;
    std::string err;
    if (!f.Parse(out, &err)) { Error = "internal: " + err; return false; }
    FSO::Files::LoadProgress::Progress("save: house file", 99, 100); // ADDED(sims) save progress: writing the file
    if (!f.Save(destPath, &err)) { Error = err; return false; }
    FSO::Files::LoadProgress::Progress("save: house file", 100, 100); // ADDED(sims)
    Log.push_back("wrote " + destPath + " (" + std::to_string(out.size()) + " bytes)");
    return true;
}

// The DVD aggregates ObjectData[59] across the live manager before writing SIMI.
// Categories count even when an instance has no world position (444cf9).
static int16_t ComputeDestinationFeatures(const std::vector<VMEntity*>& entities) {
    uint16_t features = 0;
    bool registerPresent = false, shopping = false, largeAnimalShop = false, smallAnimalShop = false;
    for (const auto* entity : entities) {
        switch (entity->ObjectData.at(size_t(VMStackObjectVariable::Category))) {
            case 4: case 46: case 47: case 48: case 71: features |= 0x0001; break;
            case 25: case 26: case 50: case 72: features |= 0x0002; break;
            case 73: features |= 0x0004; break;
            case 17: case 21: case 22: case 23: case 24: case 30: case 39: case 40:
            case 58: case 59: case 74: shopping = true; break;
            case 10: registerPresent = true; break;
            case 75: largeAnimalShop = true; break;
            case 76: smallAnimalShop = true; break;
            case 97: features |= 0x0020; break;
            case 43: case 49: case 51: case 77: features |= 0x0040; break;
            case 80: features |= 0x0080; break;
            case 84: features |= 0x0100; break;
            case 85: features |= 0x0200; break;
            case 83: features |= 0x0400; break;
            case 95: features |= 0x0800; break;
            case 93: case 94: features |= 0x1000; break;
        }
    }
    if (registerPresent) {
        if (shopping) features |= 0x0008;
        if (largeAnimalShop) features |= 0x0010;
        if (smallAnimalShop) features |= 0x0020;
    }
    return int16_t(features);
}

bool VMTS1LotSaver::BuildHouse(const std::string& sourcePath, std::vector<uint8_t>& out) {
    return BuildHouse(sourcePath, nullptr, out);
}

bool VMTS1LotSaver::BuildHouse(const std::string& sourcePath, const std::vector<uint8_t>& before,
        std::vector<uint8_t>& out) {
    return BuildHouse(sourcePath, &before, out);
}

bool VMTS1LotSaver::BuildHouse(const std::string& sourcePath, const std::vector<uint8_t>* before,
        std::vector<uint8_t>& out) {
    Error.clear();
    if (VM && !VM->CanCaptureTS1RemovalState()) {
        Error = "Cannot save until the current object-removal dispatch has finished";
        return false;
    }
    if (!VM || !VM->HasTS1SelectionObjects()) return BuildHouseSnapshot(sourcePath, before, out);

    // The original keeps its manager-owned decorations out of both the
    // object graph and its continuation. Restore them even if building the
    // private snapshot fails, before the caller resumes the running lot.
    bool built = false;
    try {
        VM->RemoveTS1SelectionObjects();
        built = BuildHouseSnapshot(sourcePath, before, out);
    } catch (const std::exception& e) {
        Error = e.what();
    }
    try {
        VM->CreateTS1SelectionObjects();
    } catch (const std::exception& e) {
        if (!Error.empty()) Error += ". ";
        Error += std::string("Could not restore the selected Sim's decorations: ") + e.what();
        built = false;
    }
    return built;
}

bool VMTS1LotSaver::BuildHouseSnapshot(const std::string& sourcePath, const std::vector<uint8_t>* before,
        std::vector<uint8_t>& out) {
    LastStats = Stats();
    // ADDED(sims) save progress (files/LoadProgress.h, the app's "Saving..." overlay): one scale for the whole house
    // file: 4 units for loading the source, one per original record decoded and per entity written, 100 for the
    // other houses' type tables (read on the first new type only), 4 for building the file. Reported often enough
    // that no stretch between two reports takes more than ~0.1 s on the 3DS.
    size_t pDone = 0, pTotal = 0;
    auto progress = [&](size_t units) { pDone += units; FSO::Files::LoadProgress::Progress("save: house file", std::min(pDone, pTotal), pTotal); };
    IffRawFile file;
    std::string err;
    const bool loaded = before ? file.Parse(*before, &err) : file.Load(sourcePath, &err);
    if (!loaded) { Error = err; return false; }
    // Normalize only in this private output copy before ObjM is rewritten;
    // a legacy candidate must still match the previously validated trio.
    try { FSO::SimAntics::Utils::SyncTS1Budget(*VM,file); }
    catch (const std::exception& e) { Error=e.what(); return false; }
    auto ctx = VM->Context;
    auto arch = ctx->Architecture();
    if (arch == nullptr) { Error = "no lot loaded"; return false; }

    // ---------------------------------------------------------------- original object table and records
    auto objtChunk = file.Find("objt", 0);
    auto objmChunk = file.Find("ObjM", 1);
    if (!objtChunk || !objmChunk) { Error = "house file has no objt#0/ObjM#1"; return false; }
    OBJTRaw objt;
    if (!objt.Parse(objtChunk->Data)) { Error = "cannot parse objt"; return false; }
    // Match live definitions with the same lot-local mapping as the loader.
    // Leave Raw and Gtab untouched so the original imported type IDs round-trip.
    if (auto mapChunk = file.Find("Gtab", 1)) {
        try {
            GTAB guids;
            st::Reader input(mapChunk->Data, st::Endian::Little);
            guids.Read(nullptr, input);
            for (auto& entry : objt.Entries) entry.GUID = guids.Resolve(entry.GUID);
        } catch (const std::exception& e) {
            Error = e.what(); return false;
        }
    }
    OBJMRawChunk objm;
    if (!objm.Parse(objmChunk->Data, err)) { Error = "cannot parse ObjM: " + err; return false; }

    // OBJTEntry objects for the field decoder (OBJDType decides portal/person records)
    std::map<uint16_t, OBJTEntry*> typeEntries;
    std::vector<std::unique_ptr<OBJTEntry>> ownedEntries;
    auto entryFor = [&](uint16_t typeId) -> OBJTEntry* {
        auto it = typeEntries.find(typeId);
        if (it != typeEntries.end()) return it->second;
        auto raw = objt.ByType(typeId);
        if (!raw) return nullptr;
        std::vector<uint8_t> bytes(raw->Raw);
        bytes.resize(bytes.size() + 8, 0);
        st::Reader r(bytes, st::Endian::Little);
        ownedEntries.emplace_back(new OBJTEntry(r, objt.Version));
        ownedEntries.back()->GUID = raw->GUID;
        typeEntries[typeId] = ownedEntries.back().get();
        return ownedEntries.back().get();
    };

    // Use the same all-or-nothing decoder as the loader to distinguish an
    // exact snapshot from its legacy heuristic fallback. A partial decode has
    // no trustworthy pose provenance, so refuse before generating output.
    // Do not infer this from object kinds, GUIDs or OUT_OF_WORLD positions.
    OBJM sourceSnapshot;
    try {
        st::Reader input(objmChunk->Data.data(), objmChunk->Data.size(), st::Endian::Little);
        sourceSnapshot.Read(nullptr, input);
        sourceSnapshot.Prepare([&](uint16_t type) {
            OBJMResource resource;
            resource.OBJT = entryFor(type);
            if (resource.OBJT) resource.OBJD = const_cast<OBJD*>(ContentOBJD(resource.OBJT->GUID));
            return resource;
        });
    } catch (const std::exception& exception) {
        Error = std::string("Cannot save this legacy house: object records could not be decoded: ") + exception.what();
        return false;
    }
    if (!sourceSnapshot.Decoded) {
        Error = "Cannot save this legacy house: object records could not be decoded: " + sourceSnapshot.DecodeError;
        return false;
    }

    std::map<int16_t, Decoded> orig; // by object id
    std::vector<int16_t> origOrder;
    pTotal = 4 + objm.Records.size() + VM->Entities.size() + 100 + 4; // ADDED(sims) save progress
    progress(4);
    for (size_t i = 0; i < objm.Records.size(); i++) {
        if ((i & 7) == 0) progress(i == 0 ? 0 : 8); // ADDED(sims)
        auto& rec = objm.Records[i];
        Decoded d;
        d.TypeID = objm.Table[i].second;
        d.Raw = rec.Data;
        d.OffsetParity = rec.Offset & 1;
        try {
            st::Reader io(rec.Data.data(), rec.Data.size(), st::Endian::Little);
            IffFieldEncode iop(&io, (rec.Offset & 1) == 1);
            d.Inst.Read(objm.Version, iop, [&](int16_t objID) {
                OBJMResource r;
                uint16_t type = 0;
                for (auto& p : objm.Table) if (p.first == (uint16_t)objID) { type = p.second; break; }
                r.OBJT = entryFor(type);
                if (r.OBJT) r.OBJD = const_cast<OBJD*>(ContentOBJD(r.OBJT->GUID));
                return r;
            });
            std::string bits = iop.BitDebugTil((int64_t)rec.Data.size());
            for (char c : bits) if (c == '0' || c == '1') d.Unhandled += c;
            // trailing zero bits that only pad the record's last byte are not data
            while (!d.Unhandled.empty() && d.Unhandled.size() < 8 && d.Unhandled.find('1') == std::string::npos) d.Unhandled.clear();
            d.OK = true;
        } catch (std::exception& e) {
            Log.push_back(std::string("record ") + std::to_string(objm.Table[i].first) + " not decoded: " + e.what());
        }
        orig[(int16_t)objm.Table[i].first] = std::move(d);
        origOrder.push_back((int16_t)objm.Table[i].first);
    }
    // templates by GUID (any decoded record of that type)
    std::map<uint32_t, const Decoded*> templByGUID;
    for (auto& kv : orig) if (kv.second.OK && kv.second.Inst.OBJT) templByGUID.emplace(kv.second.Inst.OBJT->GUID, &kv.second);
    const Decoded* personTemplate = nullptr;
    for (auto& kv : orig) if (kv.second.OK && kv.second.Inst.HasPersonData) { personTemplate = &kv.second; break; }

    // ---------------------------------------------------------------- entities to save
    std::vector<VMEntity*> ents;
    for (auto e : VM->Entities) {
        if (e == nullptr || e->Dead || e->GhostImage || e->Object == nullptr || e->Object->OBJ == nullptr) continue;
        ents.push_back(e);
    }
    std::unique_ptr<Engine::VMTS1HierarchyState> sourceHierarchy;
    if (VM->TS1) {
        sourceHierarchy=std::make_unique<Engine::VMTS1HierarchyState>(VM->Context->TS1CaptureHierarchy());
        VM->Context->TS1ValidateHierarchy(*sourceHierarchy);
    }
    std::set<int16_t> liveIds;
    for (auto e : ents) liveIds.insert(e->ObjectID);
    pDone = 4 + objm.Records.size(); // ADDED(sims) save progress
    pTotal = pDone + ents.size() + 100 + 4;

    // ---------------------------------------------------------------- object types
    std::string housesDir = sourcePath.substr(0, sourcePath.find_last_of("/\\"));
    OtherHouseTypes others;
    uint16_t nextType = 1;
    for (auto& e : objt.Entries) nextType = std::max<uint16_t>(nextType, (uint16_t)(e.TypeID + 1));
    std::set<uint32_t> checkedBehaviorVersions;
    auto typeOf = [&](FSO::Content::GameObject* object, bool behaviorOwner = false) -> uint16_t {
        const auto* objd = object->OBJ;
        const auto guid = objd->GUID;
        if (auto* e = objt.ByGUID(guid)) {
            // A saved frame identifies the behavior it actually ran. An
            // older type row can otherwise make the DVD reset its caller.
            if (VM->TS1 && object->Resource &&
                (behaviorOwner || objd->ObjectType == OBJDType::Person || (!e->Unknown1a && !e->Unknown2a)) &&
                checkedBehaviorVersions.insert(guid).second)
                e->UpdateBehaviorVersion(*object, VM->Context->Globals);
            return e->TypeID;
        }
        OBJTRaw::Entry en;
        if (!others.Loaded) others.Load(housesDir, [&](int h) { progress(h == 0 ? 0 : 1); }); // ADDED(sims) progress
        auto oit2 = others.ByGUID.find(guid);
        bool found = oit2 != others.ByGUID.end();
        if (found) en = oit2->second;
        if (!found) {
            en = OBJTRaw::Entry();
            en.GUID = guid;
            en.OBJDType = (uint16_t)objd->ObjectType;
            // Single tile objects are named. Multitile parts are unnamed.
            if (!objd->IsMultiTile()) en.Name = objd->ChunkLabel;
            if (!VM->TS1 && object->Resource) {
                if (auto* tree = object->Resource->Get<BHAV>(objd->BHAV_Init)) en.InitTreeVersion = tree->Flags;
                if (auto* tree = object->Resource->Get<BHAV>(objd->BHAV_MainID)) en.MainTreeVersion = tree->Flags;
            }
        }
        if (VM->TS1 && object->Resource &&
            (behaviorOwner || objd->ObjectType == OBJDType::Person || !found || (!en.Unknown1a && !en.Unknown2a))) {
            en.Raw.clear();
            en.UpdateBehaviorVersion(*object, VM->Context->Globals);
            checkedBehaviorVersions.insert(guid);
        }
        en.TypeID = nextType++;
        en.Raw = OBJTRaw::Encode(en, objt.Version);
        objt.Entries.push_back(en);
        LastStats.NewTypes++;
        if (getenv("SAVER_DEBUG")) Log.push_back("new object type " + std::to_string(en.TypeID) + " '" + en.Name + "'" + (found ? " (fields from another house)" : ""));
        return en.TypeID;
    };

    // ---------------------------------------------------------------- tile lists (ARRY#3/#103 + OBJM linked slots)
    // Original chains: head from the object grid, then each record's LinkedSlot.
    std::map<int16_t, std::pair<TileKey, int>> origTile; // object id -> (tile, rank in the tile's list)
    {
        for (int lvl = 0; lvl < 2; lvl++) {
            ARRY a;
            if (!DecodeARRY(file, lvl == 0 ? 3 : 103, a)) continue;
            auto grid = a.TransposeData();
            for (size_t i = 0; i + 1 < grid.size(); i += 2) {
                int16_t head = (int16_t)(grid[i] | (grid[i + 1] << 8));
                if (head == 0) continue;
                size_t idx = i / 2;
                TileKey k{ (int8_t)(lvl + 1), (int16_t)(idx % 64), (int16_t)(idx / 64) };
                int rank = 0, guard = 0;
                int16_t cur = head;
                while (cur != 0 && guard++ < 256) {
                    origTile[cur] = std::make_pair(k, rank++);
                    auto it = orig.find(cur);
                    if (it == orig.end() || !it->second.OK) break;
                    cur = it->second.Inst.LinkedSlot.ObjectID;
                }
            }
        }
    }
    // The decoded loader restores authored poses directly. Persist the live
    // position, including legitimate OUT_OF_WORLD, without resurrecting an old
    // coordinate from the source file. Classic geometry and ODHI must agree.
    std::map<TileKey, std::vector<VMEntity*>> tiles;
    for (auto e : ents) {
        if (e->Container != nullptr) continue;
        auto pos = e->Position();
        if (pos == LotTilePos::OUT_OF_WORLD || pos.x < 0 || pos.y < 0) continue;
        TileKey k{ pos.Level, (int16_t)(pos.x / 16), (int16_t)(pos.y / 16) };
        tiles[k].push_back(e);
    }
    std::unordered_map<int16_t, int16_t> nextOnTile, prevOnTile;
    for (auto& kv : tiles) {
        auto& list = kv.second;
        auto rankOf = [&](VMEntity* e) -> int {
            auto it = origTile.find(e->ObjectID);
            auto oit = orig.find(e->ObjectID);
            bool same = it != origTile.end() && !(it->second.first < kv.first) && !(kv.first < it->second.first) &&
                        oit != orig.end() && oit->second.OK && oit->second.Inst.OBJT && oit->second.Inst.OBJT->GUID == e->Object->OBJ->GUID;
            return same ? it->second.second : -1;
        };
        std::stable_sort(list.begin(), list.end(), [&](VMEntity* a, VMEntity* b) {
            int ra = rankOf(a), rb = rankOf(b);
            if ((ra < 0) != (rb < 0)) return ra < 0; // objects that arrived on the tile since go first (TS1 prepends)
            if (ra < 0) return a->ObjectID > b->ObjectID;
            return ra < rb;
        });
        for (size_t i = 0; i < list.size(); i++) {
            nextOnTile[list[i]->ObjectID] = (i + 1 < list.size()) ? list[i + 1]->ObjectID : 0;
            prevOnTile[list[i]->ObjectID] = (i > 0) ? list[i - 1]->ObjectID : 0;
        }
    }

    // ---------------------------------------------------------------- records
    // The saved parent is a property of the whole live group. Keeping a
    // different historical parent for each record splits groups after Combine.
    std::map<FSO::SimAntics::Entities::VMMultitileGroup*, VMEntity*> groupLeads;
    for (auto entity : ents) {
        auto group = entity->MultitileGroup;
        if (!group || groupLeads.count(group)) continue;
        auto lead = group->BaseObject();
        if (!lead || !liveIds.count(lead->ObjectID) || group->Objects.size() != group->Offsets.size()) {
            Error = "cannot save incomplete object group";
            return false;
        }
        groupLeads[group] = lead;
    }
    std::map<int16_t, OBJMRecordOut> records;
    size_t recordsDone = 0; // ADDED(sims) save progress
    for (auto e : ents) {
        if ((++recordsDone & 7) == 0) progress(8); // ADDED(sims)
        const OBJD* objd = e->Object->OBJ;
        uint32_t guid = objd->GUID;
        uint16_t typeId = typeOf(e->Object);
        auto oit = orig.find(e->ObjectID);
        const Decoded* base = (oit != orig.end() && oit->second.OK && oit->second.Inst.OBJT && oit->second.Inst.OBJT->GUID == guid) ? &oit->second : nullptr;
        const Decoded* templ = base;
        if (!templ) { auto t = templByGUID.find(guid); if (t != templByGUID.end()) templ = t->second; }
        auto ava = dynamic_cast<VMAvatar*>(e);

        OBJMRecordOut rec;
        rec.ObjectID = (uint16_t)e->ObjectID;
        rec.TypeID = typeId;
        OBJMInstance& inst = rec.Instance;
        if (templ) { inst = templ->Inst; rec.UnhandledBits = templ->Unhandled; }
        else {
            inst = OBJMInstance();
            inst.UnknownData = 1;
            inst.StackFlags = 512; //512 usually
            inst.ObjectDataExtra.assign(OBJMInstance::ExtraDataCount, 0);
            inst.Footprint = OBJMFootprint();
        }
        if (base) LastStats.Kept++; else LastStats.Added++;
        inst.OBJD = const_cast<OBJD*>(objd);
        // Complete live manager word, including the signed delay and unknown
        // high bits; ODHI9 binds this tail to its exact execution graph.
        inst.UnknownInt = static_cast<int32_t>(e->TS1SchedulerState);
        // A stock placeholder may omit the tail, but a live instance written
        // in the current format must keep its scheduler state across reopening.
        inst.HasSchedulerStateTail = true;
        inst.OBJT = nullptr; // set after the objt table is final (pointer into ownedEntries below)

        // position (FreeSO: Position = X,Y,Level or OUT_OF_WORLD for -16,-16); contained objects carry the root
        // container's position, as in the shipped houses (a lamp on a table has the table's X/Y).
        VMEntity* root = RootContainer(e);
        LotTilePos pos = sourceHierarchy ? e->Position() : root->Position();
        int16_t dir = DirIndexOf(e, VM->TS1);
        const bool numericObject = VM->TS1;
        if (pos == LotTilePos::OUT_OF_WORLD) {
            inst.X = -16; inst.Y = -16; inst.Level = 1;
            if (!numericObject) {
                inst.Footprint.MinY = -24; inst.Footprint.MinX = -24; inst.Footprint.MaxY = -8; inst.Footprint.MaxX = -8;
            }
        } else {
            bool unmoved = base && base->Inst.X == pos.x && base->Inst.Y == pos.y && base->Inst.Level == pos.Level &&
                           base->Inst.ObjectData.size() > 1 && base->Inst.ObjectData[1] == dir;
            inst.X = pos.x; inst.Y = pos.y; inst.Level = std::max<int32_t>(1, pos.Level);
            if (!numericObject && (!unmoved || (ava && e->Footprint && !e->Container))) {
                if (e->Footprint && e->Container == nullptr) {
                    inst.Footprint.MinX = e->Footprint->x1; inst.Footprint.MinY = e->Footprint->y1;
                    inst.Footprint.MaxX = e->Footprint->x2; inst.Footprint.MaxY = e->Footprint->y2;
                } else if (templ && templ->Inst.X != -16) {
                    // the template's footprint shape around the new position (rotated by quarter turns)
                    int ex0 = templ->Inst.X - templ->Inst.Footprint.MinX, ex1 = templ->Inst.Footprint.MaxX - templ->Inst.X;
                    int ey0 = templ->Inst.Y - templ->Inst.Footprint.MinY, ey1 = templ->Inst.Footprint.MaxY - templ->Inst.Y;
                    int turns = (((dir - (templ->Inst.ObjectData.size() > 1 ? templ->Inst.ObjectData[1] : 0)) / 2) % 4 + 4) % 4;
                    for (int t = 0; t < turns; t++) { int nx0 = ey1, nx1 = ey0, ny0 = ex0, ny1 = ex1; ex0 = nx0; ex1 = nx1; ey0 = ny0; ey1 = ny1; }
                    inst.Footprint.MinX = pos.x - ex0; inst.Footprint.MaxX = pos.x + ex1;
                    inst.Footprint.MinY = pos.y - ey0; inst.Footprint.MaxY = pos.y + ey1;
                } else {
                    inst.Footprint.MinX = pos.x - 8; inst.Footprint.MaxX = pos.x + 8;
                    inst.Footprint.MinY = pos.y - 8; inst.Footprint.MaxY = pos.y + 8;
                }
            }
        }
        if (numericObject) {
            // The DVD serializes each object's numeric rectangle even while
            // contained or off-world. Never translate a template or invent a
            // PD73-derived rectangle merely because no occupancy is registered.
            // Registered occupancy can use a different geometry policy.
            // Only the literal source numeric cache is authoritative here.
            if (e->TS1NumericFootprintKnown) {
                const auto& bounds = e->TS1NumericFootprint;
                inst.Footprint.MinX = bounds[0]; inst.Footprint.MinY = bounds[1];
                inst.Footprint.MaxX = bounds[2]; inst.Footprint.MaxY = bounds[3];
            }
            // Unknown legacy state retains the original/template numeric
            // fields already copied into inst, including uninterpreted bits.
        }

        // attributes / temps / object data (FreeSO: ent.Attributes, thread.TempRegisters (TS1 has 8), ent.ObjectData)
        {
            // TS1 attribute arrays grow on demand (VMEntity::GetAttribute); the record keeps at least the OBJD's count
            // and the saved one (trailing zeros included)
            auto& at = e->AttributeData();
            size_t n = base ? std::max(at.size(), base->Inst.Attributes.size()) : std::max<size_t>(at.size(), objd->NumAttributes);
            inst.Attributes.assign(n, 0);
            for (size_t i = 0; i < at.size(); i++) inst.Attributes[i] = at[i];
        }
        inst.TempRegisters.assign(OBJMInstance::TempCount, 0);
        if (e->Thread) for (int i = 0; i < OBJMInstance::TempCount; i++) inst.TempRegisters[i] = e->Thread->TempRegisters[(size_t)i];
        inst.ObjectData.assign(OBJMInstance::ObjectDataCount, 0);
        for (int i = 0; i < OBJMInstance::ObjectDataCount && i < (int)e->ObjectData.size(); i++) inst.ObjectData[i] = e->ObjectData[(size_t)i];
        inst.ObjectData[(int)VMStackObjectVariable::Direction] = dir;
        inst.ObjectData[(int)VMStackObjectVariable::ObjectId] = e->ObjectID;
        inst.ObjectData[(int)VMStackObjectVariable::ContainerId] = sourceHierarchy ? sourceHierarchy->Records.at(e->ObjectID).RawContainer : (e->Container ? e->Container->ObjectID : 0);
        inst.ObjectData[(int)VMStackObjectVariable::SlotNumber] = sourceHierarchy ? sourceHierarchy->Records.at(e->ObjectID).RawPhysicalSlot : (e->Container ? e->ContainerSlot : (int16_t)-1);
        if (sourceHierarchy) {
            const auto& source=sourceHierarchy->Records.at(e->ObjectID);
            inst.ObjectData[int(VMStackObjectVariable::ParentId)]=source.RawParent;
            inst.ObjectData[int(VMStackObjectVariable::SlotHierNumber)]=source.RawHierarchySlot;
            inst.ObjectData[int(VMStackObjectVariable::SlotCount)]=source.RawSlotCount;
        } else {
        // ParentId: the previous object in the tile's list, or the container (shipped houses)
        inst.ObjectData[(int)VMStackObjectVariable::ParentId] = e->Container ? e->Container->ObjectID
            : (prevOnTile.count(e->ObjectID) ? prevOnTile[e->ObjectID] : (int16_t)0);
        // The original hierarchy iterator resumes from SlotHierNumber, not
        // the logical container SlotNumber. Physical slot0 is the tile link;
        // logical container slots occupy physical indices1..N in classic ObjM.
        // Keep these coordinates separate from native/ODHI slot numbering.
        if (e->Container && (e->ContainerSlot < 0 || e->ContainerSlot >= 0x7fff
                || e->ContainerSlot >= e->Container->TotalSlots()
                || e->Container->GetSlot(e->ContainerSlot) != e)) {
            Error = "cannot save an inconsistent container hierarchy slot";
            return false;
        }
        inst.ObjectData[(int)VMStackObjectVariable::SlotHierNumber] = e->Container
            ? (int16_t)(e->ContainerSlot + 1)
            : (inst.ObjectData[(int)VMStackObjectVariable::ParentId] != 0 ? (int16_t)0 : (int16_t)-1);
        }
        if (inst.ObjectDataExtra.size() != (size_t)OBJMInstance::ExtraDataCount) inst.ObjectDataExtra.assign(OBJMInstance::ExtraDataCount, 0);
        {
            // Object data the engine computes, or that this port initialises differently from TS1 (measured with
            // `simsave diffobjm` on an unmodified load + save): kept from the saved record while the object has not
            // moved; for new objects the VM's value (flags: without the port-only bits unless the type's saved record
            // has them).
            bool sameSpot = base && base->Inst.X == inst.X && base->Inst.Y == inst.Y && base->Inst.Level == inst.Level &&
                            base->Inst.ObjectData.size() > 1 && base->Inst.ObjectData[1] == dir;
            // DVD 4338a5 reads AllowPersonIntersection during placement.
            // Authored scripts update it (for example, Flood's Init tree).
            // Keep the live value in both save representations.
            const uint16_t portFlagBits = 0x1 | 0x100 | 0x400 | 0x2000;
            int16_t vmFlags = inst.ObjectData[(int)VMStackObjectVariable::Flags];
            if (base) {
                int16_t bf = base->Inst.ObjectData[(int)VMStackObjectVariable::Flags];
                inst.ObjectData[(int)VMStackObjectVariable::Flags] = (int16_t)((bf & portFlagBits) | (vmFlags & ~portFlagBits));
                inst.ObjectData[(int)VMStackObjectVariable::FlagField2] = base->Inst.ObjectData[(int)VMStackObjectVariable::FlagField2];
                if(!sourceHierarchy)inst.ObjectData[(int)VMStackObjectVariable::SlotCount] = base->Inst.ObjectData[(int)VMStackObjectVariable::SlotCount];
                if (sameSpot) {
                    inst.ObjectData[(int)VMStackObjectVariable::WallAdjacencyFlags] = base->Inst.ObjectData[(int)VMStackObjectVariable::WallAdjacencyFlags];
                    inst.ObjectData[(int)VMStackObjectVariable::Room] = base->Inst.ObjectData[(int)VMStackObjectVariable::Room];
                }
            } else {
                int16_t tf = (templ && templ->Inst.ObjectData.size() > 8) ? templ->Inst.ObjectData[8] : (int16_t)0;
                inst.ObjectData[(int)VMStackObjectVariable::Flags] = (int16_t)((tf & portFlagBits) | (vmFlags & ~portFlagBits));
                if(!sourceHierarchy)inst.ObjectData[(int)VMStackObjectVariable::SlotCount] = (int16_t)e->TotalSlots();
            }
        }

        // The live TS1 off-world sentinel wins over an unmoved record/template
        // that retained the old native internal room0. In-world room IDs keep
        // their existing preservation/projection policy.
        if (VM->TS1 && e->Position() == LotTilePos::OUT_OF_WORLD)
            inst.ObjectData[(int)VMStackObjectVariable::Room] = -5;

        // ---- stack (inverse of FreeSO ConvertThread): BHAV frames only; routing frames have no TS1 record (the
        // routing primitive below them reruns, FreeSO "SpecialResult.Retry").
        inst.Stack.clear();
        const auto routePlan = e->Thread ? FSO::SimAntics::Engine::BuildTS1RouteSavePlan(*e->Thread, VM->TS1)
                                        : FSO::SimAntics::Engine::TS1RouteSavePlan{};
        std::vector<FSO::SimAntics::Engine::VMStackFrame*> frames;
        if (e->Thread) frames = routePlan.ClassicFrames;
        for (auto f : frames) {
            OBJMStackFrame sf;
            sf.StackObjectID = f->StackObjectID();
            sf.TreeID = (int16_t)f->Routine->ID;
            sf.NodeID = (int16_t)f->InstructionPointer;
            size_t np = f->Routine->Arguments, nl = f->Routine->Locals;
            if (f->Routine->Chunk) { np = f->Routine->Chunk->Args; nl = f->Routine->Chunk->Locals; }
            sf.Parameters.assign(np, 0);
            for (size_t k = 0; k < np && k < f->Args.size(); k++) sf.Parameters[k] = f->Args[k];
            sf.Locals.assign(nl, 0);
            for (size_t k = 0; k < nl && k < f->Locals.size(); k++) sf.Locals[k] = f->Locals[k];
            sf.PrimitiveState = routePlan.ClassicPrimitiveState(f);
            // FreeSO: CodeOwnerGUID = objt.Entries[frame.CodeOwnerObjType - 1].GUID
            auto* owner = (f->CodeOwner && f->CodeOwner->OBJ) ? f->CodeOwner : e->Object;
            sf.CodeOwnerObjType = (int16_t)typeOf(owner, true);
            inst.Stack.push_back(sf);
        }
        LastStats.StackFrames += (int)inst.Stack.size();

        // ---- relationships (FreeSO: MeToObject = Relationships{TargetID, Values}); original order kept
        {
            std::vector<OBJMRelationshipEntry> rels;
            std::set<uint16_t> done;
            if (base) for (auto& r : base->Inst.Relationships) {
                auto it = e->MeToObject.find((uint16_t)r.TargetID);
                if (it == e->MeToObject.end()) continue;
                OBJMRelationshipEntry n = r;
                n.Values.assign(it->second.begin(), it->second.end());
                rels.push_back(n);
                done.insert((uint16_t)r.TargetID);
            }
            std::vector<uint16_t> rest;
            for (auto& kv : e->MeToObject) if (!done.count(kv.first)) rest.push_back(kv.first);
            std::sort(rest.begin(), rest.end());
            for (auto t : rest) {
                OBJMRelationshipEntry n;
                n.IsPresent = 1; n.TargetID = t;
                auto& v = e->MeToObject[t];
                n.Values.assign(v.begin(), v.end());
                rels.push_back(n);
            }
            inst.Relationships = rels;
        }

        if (sourceHierarchy) {
            const auto& slots=sourceHierarchy->Records.at(e->ObjectID).Node.Slots;
            if (slots.empty() || slots.size()>32767) { Error="invalid source hierarchy slot extent"; return false; }
            inst.LinkedSlot.Unknown=0;inst.LinkedSlot.ObjectID=slots[0];
            inst.Slots.assign(slots.size()-1,OBJMSlot());
            for(size_t i=1;i<slots.size();++i){inst.Slots[i-1].Unknown=0;inst.Slots[i-1].ObjectID=slots[i];if(slots[i])++LastStats.Contained;}
            inst.SavedSlotRecordCount=int32_t(slots.size());
        } else {
        // ---- tile list and container slots (FreeSO: ent.Contained = Slots[].ObjectID)
        inst.LinkedSlot.Unknown = 0;
        inst.LinkedSlot.ObjectID = (e->Container == nullptr && nextOnTile.count(e->ObjectID)) ? nextOnTile[e->ObjectID] : 0;
        {
            size_t count = base ? base->Inst.Slots.size() : (size_t)std::max<int32_t>(0, e->TotalSlots());
            // Preserve a legacy physical prefix, but never truncate a live child in
            // the extra TS1 person slots. Their records use the existing OBJM layout.
            for (int slot = 0; slot < e->TotalSlots(); ++slot)
                if (e->GetSlot(slot)) count = std::max(count, (size_t)slot + 1);
            if (count > (base ? base->Inst.Slots.size() : 0))
                inst.ObjectData[(int)VMStackObjectVariable::SlotCount] = (int16_t)count;
            std::vector<OBJMSlot> slots(count);
            for (size_t i = 0; i < count; i++) {
                if (base && i < base->Inst.Slots.size()) slots[i].Unknown = base->Inst.Slots[i].Unknown;
                VMEntity* in = (int)i < e->TotalSlots() ? e->GetSlot((int32_t)i) : nullptr;
                slots[i].ObjectID = in ? in->ObjectID : 0;
                if (in) LastStats.Contained++;
            }
            inst.Slots = slots;
        }

        }

        // ---- dynamic sprite flags (FreeSO: DynamicSpriteFlags bit i <- record flag i != 0)
        {
            size_t count = base ? base->Inst.DynamicSpriteFlags.size() : (size_t)objd->NumDynamicSprites;
            std::vector<int16_t> dsf(count, 0);
            for (size_t i = 0; i < count; i++) {
                bool on = (i < 64) ? ((e->DynamicSpriteFlags >> i) & 1) != 0 : (i < 128 ? ((e->DynamicSpriteFlags2 >> (i - 64)) & 1) != 0 : false);
                int16_t old = (base && i < base->Inst.DynamicSpriteFlags.size()) ? base->Inst.DynamicSpriteFlags[i] : (int16_t)0;
                dsf[i] = on ? (old != 0 ? old : (int16_t)1) : (int16_t)0;
            }
            inst.DynamicSpriteFlags = dsf;
        }

        // ---- multitile (FreeSO: group offsets = FromBigTile(GroupX, GroupY, GroupLevel); lead first)
        inst.HasMultitileData = objd->IsMultiTile();
        if (inst.HasMultitileData) {
            auto group = e->MultitileGroup;
            if (group && !group->Objects.empty()) {
                VMEntity* lead = groupLeads.at(group);
                size_t idx = 0;
                for (size_t i = 0; i < group->Objects.size(); i++) if (group->Objects[i] == e) idx = i;
                LotTilePos off = idx < group->Offsets.size() ? group->Offsets[idx] : LotTilePos();
                auto fdiv = [](int v) { return (int)std::floor(v / 16.0); };
                inst.MultitileData.GroupX = fdiv(off.x);
                inst.MultitileData.GroupY = fdiv(off.y);
                inst.MultitileData.GroupLevel = off.Level;
                inst.MultitileData.MultitileParentID = (lead == e) ? 0 : lead->ObjectID;
                LotTilePos lp = RootContainer(lead)->Position();
                if (pos != LotTilePos::OUT_OF_WORLD && lp != LotTilePos::OUT_OF_WORLD) {
                    inst.MultitileData.OffsetX = fdiv(pos.x) - fdiv(lp.x);
                    inst.MultitileData.OffsetY = fdiv(pos.y) - fdiv(lp.y);
                    inst.MultitileData.OffsetLevel = pos.Level - lp.Level;
                } else if (!templ) {
                    inst.MultitileData.OffsetX = inst.MultitileData.GroupX;
                    inst.MultitileData.OffsetY = inst.MultitileData.GroupY;
                    inst.MultitileData.OffsetLevel = 0;
                }
            }
        }

        // ---- portal data (8 floats in every shipped portal record: 10001)
        {
            auto te = objt.ByType(typeId);
            bool portal = te ? te->OBJDType == (uint16_t)OBJDType::Portal : objd->ObjectType == OBJDType::Portal;
            // shipped records: doors carry 8 floats (10001), windows none; a type without a saved record of its own
            // gets the door form when its OBJD has a portal tree
            if (portal) { if (!templ) inst.PortalData.assign(objd->BHAV_Portal != 0 ? 8 : 0, 10001.0f); }
            else inst.PortalData.clear();
        }

        // ---- persons (inverse of FreeSO ConvertAvatar / ConvertThread's queue part)
        inst.HasPersonData = (ava != nullptr);
        if (ava) {
            LastStats.Persons++;
            OBJMPerson& p = inst.PersonData;
            if (!(templ && templ->Inst.HasPersonData)) {
                p = personTemplate ? personTemplate->Inst.PersonData : OBJMPerson();
                auto& ap = ava->TS1Appearance;
                p.Body = ap.Body.Mesh; p.BodyTex = ap.Body.Binding.empty() ? ap.Body.Texture : ap.Body.Binding + "=" + ap.Body.Texture;
                p.Head = ap.Head.Mesh; p.HeadTex = ap.Head.Binding.empty() ? ap.Head.Texture : ap.Head.Binding + "=" + ap.Head.Texture;
                p.LeftHand = ap.Hands[0].Mesh; p.LeftHandTex = ap.Hands[0].Binding + (ap.Hands[0].Texture.empty() ? "" : "=" + ap.Hands[0].Texture);
                p.RightHand = ap.Hands[1].Mesh; p.RightHandTex = ap.Hands[1].Binding + (ap.Hands[1].Texture.empty() ? "" : "=" + ap.Hands[1].Texture);
                p.Unk1.clear(); p.Unk2.clear();
                p.Accessories.clear();
                bool child = ap.AgeType == "child";
                p.Animation.clear(); p.CarryAnimation.clear();
                p.BaseAnimation = child ? "c2o-standing-loop;-10;1000;0;1000;1;1;1" : "a2o-standing-loop;-10;1000;0;1000;1;1;1";
                p.AnimEventCount = 0; p.Engaged = 0; p.RoutingState = OBJMRoutingState::None; p.RoutingFrameCount = 0;
                p.LastInteraction = OBJMInteraction();
            }
            if (VM->TS1) {
                ProjectClassicAnimations(*ava, p);
                if (ava->Avatar) {
                    const auto& look = ava->Avatar->TS1HeadSeek;
                    p.FirstFloats[0] = look.HeadDirection;
                    p.FirstFloats[1] = look.TargetDirection;
                    p.FirstFloats[2] = look.Yaw;
                    p.FirstFloats[3] = look.Target.Z;
                    p.FirstFloats[4] = look.Target.Y;
                    p.FirstFloats[5] = look.Target.X;
                }
            }
            p.RoutingFrameCount = int32_t(routePlan.ClassicRecordCount);
            if (routePlan.ClassicTargetLossPending ||
                (VM->TS1 && ava->TS1RouteMotionTail &&
                 ava->TS1ModelMotion.ModelState == static_cast<int>(OBJMRoutingState::Walking))) {
                // The classic record keeps the walking state without the clip.
                // Reload stands at the last published position while the saved
                // script either consumes its lost-target record or continues idle.
                p.RoutingState = OBJMRoutingState::Walking;
            } else if (routePlan.LeafProjected) {
                p.RoutingState = OBJMRoutingState::Stopped;
            }
            for (int i = 0; i < 16; i++) {
                p.MotiveData[i] = ava->GetMotiveDataFloat(VMMotive(i));
                p.MotiveDataOld[i] = ava->GetOldMotiveDataFloat(VMMotive(i));
            }
            size_t pdCount = objm.Version > 0x45 ? 0x100 : 0x50;
            if (p.PersonData.size() < pdCount) p.PersonData.resize(pdCount, 0);
            for (size_t i = 0; i < pdCount && i <= 100; i++) p.PersonData[i] = ava->GetPersonData((VMPersonDataVariable)i);

            // queue: FreeSO ActiveQueueBlock = active ? 0 : -1; Queue[0] = ActiveInteraction, then InteractionQueue
            auto conv = [&](const std::shared_ptr<FSO::SimAntics::Engine::VMQueuedAction>& a) {
                OBJMInteraction r;
                r.UID = a->UID;
                r.CallerID = e->ObjectID;
                r.TargetID = a->Callee ? a->Callee->ObjectID : 0;
                auto icon = FSO::SimAntics::Engine::PersistedActionIcon(*VM, *a);
                r.Icon = icon ? icon->ObjectID : 0;
                r.TTAIndex = a->InteractionNumber;
                for (int k = 0; k < 4; k++) r.Args[k] = (k < (int)a->Args.size()) ? a->Args[(size_t)k] : 0;
                r.Priority = a->Priority;
                r.ActionTreeID = a->ActionRoutine ? (int16_t)a->ActionRoutine->ID : 0;
                r.Attenuation = 0;
                int32_t fl = 0;
                if ((a->Flags & TTABFlags::FSOPushHead) > 0) fl |= (int32_t)OBJMInteractionFlags::PushHeadContinuation;
                if ((a->Flags & TTABFlags::TS1InheritActionName) > 0) fl |= (int32_t)OBJMInteractionFlags::CarryNameOver;
                if (!a->HasHiddenIcon() && a->Priority >= (int16_t)FSO::SimAntics::Engine::VMQueuePriority::UserDriven) fl |= (int32_t)OBJMInteractionFlags::UserInitiated;
                if (a->Cancelled) fl |= (int32_t)OBJMInteractionFlags::UserInterrupted; // FreeSO: NotifyIdle <- UserInterrupted
                r.Flags = fl;
                return r;
            };
            p.ActiveInteraction = OBJMInteraction();
            p.InteractionQueue.clear();
            if (e->Thread) {
                p.LastInteraction=e->Thread->TS1LastInteraction;
                auto& q = e->Thread->Queue;
                int active = e->Thread->ActiveQueueBlock;
                for (int i = 0; i < (int)q.size(); i++) {
                    if (!q[(size_t)i] || q[(size_t)i]->Mode != FSO::SimAntics::Engine::VMQueueMode::Normal) continue; // idle / parent entries are engine made
                    if (i <= active && i == active) p.ActiveInteraction = conv(q[(size_t)i]);
                    else if (i > active) p.InteractionQueue.push_back(conv(q[(size_t)i]));
                }
                if (!p.ActiveInteraction.IsValid())
                    p.ActiveInteraction = e->Thread->TS1RetainedCurrentInteraction;
                if (p.ActiveInteraction.IsValid())
                    p.ActiveInteraction.Icon=e->Thread->TS1FlaggedUseTarget ? e->Thread->TS1FlaggedUseTarget->ObjectID : 0;
            }
            // Preserve the ordered original use records, including duplicates.
            p.ObjectUses.clear();
            int32_t previousUseDepth=0;
            if (e->Thread) for (const auto& use : e->Thread->TS1ObjectUses) {
                if ((use.Target && use.Target->Dead) || use.StackDepth<=0 || size_t(use.StackDepth)>e->Thread->Stack.size())
                    throw std::runtime_error("TS1 save: invalid live object use");
                const int32_t classicDepth=routePlan.ClassicDepth(use.StackDepth);
                if (classicDepth<=previousUseDepth) throw std::runtime_error("TS1 save: object use depths are not increasing");
                previousUseDepth=classicDepth;
                OBJMObjectUse u;u.TargetID=use.Target ? use.Target->ObjectID : 0;u.StackLength=classicDepth;u.Unknown2=use.Flag;
                p.ObjectUses.push_back(u);
            }
            // Classic float records retain registration order and duplicates.
            p.MotiveDeltas.clear();
            for (const auto& mc : ava->GetTS1MotiveChanges()) {
                OBJMMotiveDelta d; d.Motive = int(mc.Motive); d.TickDelta = mc.TickDelta; d.StopAt = mc.StopAt;
                p.MotiveDeltas.push_back(d);
            }
        }
        if (base && (base->Inst.OBJT->OBJDType == OBJDType::Internal || base->Inst.OBJT->Name == "*Social Interactions" || base->Inst.OBJT->Name == "*comeandsee")) {
            // VMWorldActivator::RestoreSavedState leaves these interaction-only objects in their fresh init state (their
            // saved state names interaction steps that no longer run there), so the VM does not own their saved state:
            // the saved record is written back, with the tile list / position this save computed.
            OBJMInstance keep = base->Inst;
            // The manager still owns live scheduling even for these historical records.
            keep.UnknownInt = inst.UnknownInt;
            keep.HasSchedulerStateTail = inst.HasSchedulerStateTail;
            keep.X = inst.X; keep.Y = inst.Y; keep.Level = inst.Level; keep.Footprint = inst.Footprint;
            keep.LinkedSlot = inst.LinkedSlot;
            if(sourceHierarchy){keep.Slots=inst.Slots;keep.SavedSlotRecordCount=inst.SavedSlotRecordCount;keep.ObjectData[67]=inst.ObjectData[67];}
            for (int k : { (int)VMStackObjectVariable::ParentId, (int)VMStackObjectVariable::ContainerId, (int)VMStackObjectVariable::SlotNumber, (int)VMStackObjectVariable::SlotHierNumber, (int)VMStackObjectVariable::Direction })
                keep.ObjectData[k] = inst.ObjectData[k];
            keep.OBJD = inst.OBJD;
            inst = keep;
            rec.UnhandledBits = base->Unhandled;
        }
        LastStats.Objects++;
        records[e->ObjectID] = std::move(rec);
    }
    for (auto& kv : orig) if (!liveIds.count(kv.first)) {
        const auto& historical = kv.second;
        const auto guid = historical.OK && historical.Inst.OBJT ? historical.Inst.OBJT->GUID : 0;
        if (guid && VM->HasTS1ObjectIdentity(kv.first, guid)) {
            ++LastStats.Removed;
        } else {
            // Never turn unavailable/uninstantiated historical data into a
            // deletion. Preserve raw bytes where parity permits; the writer
            // can re-encode the complete decoded record at the other parity.
            // Native complete-graph validation may explicitly refuse this
            // save rather than silently discard an unrepresented instance.
            if (!historical.OK) { Error = "cannot preserve undecoded historical object"; return false; }
            OBJMRecordOut rec;
            rec.ObjectID = uint16_t(kv.first); rec.TypeID = historical.TypeID;
            rec.UseRaw = true; rec.Raw = historical.Raw; rec.RawOffsetParity = historical.OffsetParity;
            rec.Instance = historical.Inst; rec.UnhandledBits = historical.Unhandled;
            records.emplace(kv.first, std::move(rec));
        }
    }
    pDone = pTotal - 4; progress(0); // ADDED(sims) save progress: the other houses were not needed / are done

    // final objt (OBJTEntry views for the writer: portal / person record layout)
    {
        std::vector<uint8_t> objtData = objt.Write();
        objtChunk = file.Set("objt", 0, objtData);
        for (auto& kv : records) {
            auto& inst = kv.second.Instance;
            inst.OBJT = entryFor(kv.second.TypeID);
            if (inst.OBJT == nullptr) { Error = "internal: no objt entry for type " + std::to_string(kv.second.TypeID); return false; }
            // the record layout the reader expects for this type (person record iff OBJT type is Person)
            if (inst.HasPersonData != (inst.OBJT->OBJDType == OBJDType::Person)) {
                Error = "object " + std::to_string(kv.first) + ": person record / objt type mismatch";
                return false;
            }
        }
    }

    // The source serializer follows manager order. Unknown legacy/synthetic
    // machines retain the previous compatibility ordering without claiming
    // that descending IDs establish original birth order.
    std::vector<OBJMRecordOut> outRecs;
    if (VM->TS1 && VM->TS1ObjectManagerOrderKnown) {
        try { VM->ValidateTS1ObjectManagerOrder(); }
        catch (const std::exception& e) { Error = e.what(); return false; }
        std::set<int16_t> emitted;
        for (auto* entity : VM->TS1ObjectManagerOrder) {
            const auto found = records.find(entity->ObjectID);
            if (found == records.end()) { Error = "ordered manager instance has no save record"; return false; }
            outRecs.push_back(found->second);
            emitted.insert(entity->ObjectID);
        }
        // Missing historical instances retain their relative disk order.
        for (const auto id : origOrder) if (!emitted.count(id)) {
            const auto found = records.find(id);
            if (found != records.end()) { outRecs.push_back(found->second); emitted.insert(id); }
        }
        if (emitted.size() != records.size()) { Error = "incomplete ordered save graph"; return false; }
    } else {
        std::vector<int16_t> fresh;
        for (auto& kv : records) {
            auto it = orig.find(kv.first);
            bool kept = it != orig.end() && it->second.OK && it->second.Inst.OBJT &&
                kv.second.Instance.OBJT && it->second.Inst.OBJT->GUID == kv.second.Instance.OBJT->GUID;
            if (!kept) fresh.push_back(kv.first);
        }
        std::sort(fresh.begin(), fresh.end(), [](int16_t a, int16_t b) { return a > b; });
        for (auto id : fresh) outRecs.push_back(records[id]);
        for (auto id : origOrder) {
            auto it = records.find(id);
            if (it == records.end()) continue;
            if (std::find(fresh.begin(), fresh.end(), id) != fresh.end()) continue;
            outRecs.push_back(it->second);
        }
    }
    std::vector<int16_t> savedLocks;
    for (const auto id : VM->TS1BuildBuyLocks)
        if (liveIds.count(id)) savedLocks.push_back(id);
    try {
        file.Set("ObjM", 1, WriteOBJMChunk(objm.Pad, objm.Version, outRecs, objm.Tail,
                                          VM->TS1 ? &savedLocks : nullptr));
    } catch (const std::exception& e) {
        Error = e.what();
        return false;
    }
    // Instance names survive independently of active interactions/runtime data.
    try {
        auto names = FSO::SimAntics::Utils::VMTS1ObjectNames::Capture(
            ents, FSO::Files::Hash::CalculateHash(file.Find("ObjM", 1)->Data));
        st::Writer writer(st::Endian::Little);
        names.Write(nullptr, writer);
        file.Set("ODHN", 1, writer.ToArray());
    } catch (const std::exception& e) {
        Error = e.what();
        return false;
    }



    // ---------------------------------------------------------------- object grids ARRY#3 / #103
    for (int lvl = 0; lvl < 2; lvl++) {
        uint16_t id = lvl == 0 ? 3 : 103;
        ARRY a;
        int32_t w = 64, h = 64;
        if (DecodeARRY(file, id, a)) { w = a.Width; h = a.Height; }
        std::vector<uint8_t> grid((size_t)w * h * 2, 0); // loader order (y * w + x)
        if (sourceHierarchy) {
            const auto* arch=VM->Context->Architecture();
            const auto& heads=sourceHierarchy->TileHeads[size_t(lvl)];
            for(int y=0;y<h&&y<arch->Height;++y)for(int x=0;x<w&&x<arch->Width;++x){
                const uint16_t head=uint16_t(heads[size_t(y)*arch->Width+x]);
                const size_t index=(size_t(y)*w+x)*2;grid[index]=uint8_t(head);grid[index+1]=uint8_t(head>>8);
            }
        } else for (auto& kv : tiles) {
            if (kv.first.Level != lvl + 1 || kv.second.empty()) continue;
            if (kv.first.X >= w || kv.first.Y >= h) continue;
            size_t idx = (size_t)kv.first.Y * w + kv.first.X;
            uint16_t head = (uint16_t)kv.second[0]->ObjectID;
            grid[idx * 2] = (uint8_t)head; grid[idx * 2 + 1] = (uint8_t)(head >> 8);
        }
        auto fileOrder = TransposeARRY(grid, w, 2);
        if (!(a.Data == fileOrder)) file.Set("Arry", id, WriteARRYChunk(w, h, 2, fileOrder), lvl == 0 ? "objects" : "objects2");
    }

    // ---------------------------------------------------------------- floors and walls (changed tiles only)
    {
        auto simiC = file.Find("SIMI", 1);
        int16_t size = 64;
        if (simiC && simiC->Data.size() >= 12 + 2 * 24) size = (int16_t)LE16(simiC->Data.data() + 12 + 2 * 23);
        const auto* hous = file.Find("HOUS", 0);
        const bool savedRoadFlip = hous && hous->Data.size() >= 30 && (LE16(hous->Data.data() + 28) & 1) != 0;
        WALmRaw flrm, walm;
        const bool adv = file.Find("Arry", 11) != nullptr;
        uint16_t flrmId = adv ? 1 : 0;
        if (!file.Find("FLRm", flrmId)) flrmId = 1 - flrmId;
        const uint16_t walmId = file.Find("WALm", 1) ? 1 : 0;
        const bool wideFloorIDs = adv && flrmId == 1;
        bool hasFlrm = file.Find("FLRm", flrmId) && flrm.Parse(file.Find("FLRm", flrmId)->Data, flrmId);
        bool hasWalm = file.Find("WALm", walmId) && walm.Parse(file.Find("WALm", walmId)->Data, walmId);
        std::vector<std::pair<std::string, uint16_t>> fl;
        std::vector<std::pair<std::string, uint8_t>> wl;
        for (const auto& e : flrm.Entries) {
            const uint16_t id = wideFloorIDs ? e.FullID : e.ID;
            if (FSO::Content::WorldFloorProvider::IsSavedFloorAlias(id)) fl.emplace_back(e.Name, id);
        }
        for (auto& e : walm.Entries) wl.push_back(std::make_pair(e.Name, e.ID));
        auto floorDict = BuildDict(fl, true);
        auto wallDict = BuildDict(wl, false);
        ARRY flagsA;
        std::vector<uint8_t> flags;
        if (DecodeARRY(file, 8, flagsA)) flags = flagsA.TransposeData();
        ARRY poolA, waterA;
        std::vector<uint8_t> pools, water;
        if (DecodeARRY(file, 9, poolA)) pools = poolA.TransposeData();
        if (DecodeARRY(file, 10, waterA)) water = waterA.TransposeData();
        auto content = FSO::Content::Content::Get();

        // local id for a content floor/wall id: the existing map entry, or a new FLRm/WALm entry
        auto usedBytes = [&](const std::vector<uint8_t>& raw, int stride, int offset, int count) {
            std::set<int> s;
            for (size_t i = 0; i + (size_t)stride <= raw.size(); i += (size_t)stride) for (int k = 0; k < count; k++) s.insert(raw[i + (size_t)offset + (size_t)k]);
            return s;
        };
        bool flrmChanged = false, walmChanged = false;
        auto localId = [&](uint16_t contentId, bool floor, const std::set<int>& used) -> int {
            if (contentId < 256 && !(floor ? floorDict.count(contentId) : wallDict.count(uint8_t(contentId))))
                return contentId;
            auto& map = floor ? flrm : walm;
            const auto& byName = floor ? content->WorldFloors->DynamicFloorFromID
                                       : content->WorldWalls->DynamicWallFromID;
            std::set<uint8_t> reserved;
            std::set<uint16_t> seen, ambiguous;
            const bool wideIDs = floor ? wideFloorIDs : adv;
            for (const auto& entry : map.Entries) {
                reserved.insert(entry.ID);
                const uint16_t id = floor && wideIDs ? entry.FullID : entry.ID;
                if (!seen.insert(id).second) ambiguous.insert(id);
            }
            for (const auto& entry : map.Entries) {
                const uint16_t id = wideIDs ? entry.FullID : entry.ID;
                if (ambiguous.count(floor ? id : entry.ID) ||
                    (floor && !FSO::Content::WorldFloorProvider::IsSavedFloorAlias(id))) continue;
                const auto name = FSO::Content::ToLowerInvariant(entry.Name.substr(0, entry.Name.rfind('.')));
                const auto alias = byName.find(name);
                if (alias != byName.end() && alias->second == contentId)
                    return id;
            }
            std::string name;
            // the file name the loader maps back (VMWorldActivator::BuildFloorDict/BuildWallDict: name before the dot)
            if (floor) { for (auto& kv : content->WorldFloors->DynamicFloorFromID) if (kv.second == contentId) { name = kv.first; break; } }
            else { for (auto& kv : content->WorldWalls->DynamicWallFromID) if (kv.second == contentId) { name = kv.first; break; } }
            if (name.empty() || !(floor ? hasFlrm : hasWalm)) return -1;
            if (name.find('.') == std::string::npos) name += floor ? ".flr" : ".wll";
            const int lastAlias = floor ? 254 : 247;
            for (int id = lastAlias; id > 30; id--) {
                if (used.count(id) || reserved.count(uint8_t(id))) continue;
                const uint16_t savedID = wideIDs ? 256 + id : id;
                if (floor) {
                    flrm.Add(name, uint8_t(id));
                    flrmChanged = true;
                    floorDict[savedID] = contentId;
                } else {
                    walm.Add(name, uint8_t(id));
                    walmChanged = true;
                    wallDict[uint8_t(id)] = contentId;
                }
                return savedID;
            }
            return -1;
        };

        for (int lvl = 0; lvl < 2 && lvl < (int)arch->Floors.size(); lvl++) {
            uint16_t fid = adv ? (lvl ? 111 : 11) : (lvl ? 101 : 1);
            uint16_t wid = adv ? (lvl ? 112 : 12) : (lvl ? 102 : 2);
            ARRY fa, wa;
            if (!DecodeARRY(file, fid, fa) || !DecodeARRY(file, wid, wa)) continue;
            int fstride = adv ? 2 : 1, wstride = adv ? 14 : 8;
            auto fraw = fa.TransposeData(); // loader order, 64 x 64
            auto wraw = wa.TransposeData();
            int W = fa.Width;
            // the loader's decode of the saved tiles (VMWorldActivator::LoadFromIff)
            std::vector<FloorTile> f0(fraw.size() / fstride);
            for (size_t i = 0; i < f0.size(); i++) {
                const size_t offset = i * fstride;
                const uint16_t sourcePattern = adv ? LE16(fraw.data() + offset) : fraw[offset];
                const auto alias = floorDict.find(sourcePattern);
                f0[i].Pattern = alias != floorDict.end() ? alias->second
                    : (savedRoadFlip ? SwapRoadPattern(sourcePattern) : sourcePattern);
            }
            std::vector<WallTile> w0(wraw.size() / wstride);
            for (size_t i = 0; i < w0.size(); i++) {
                const uint8_t* d = &wraw[i * wstride];
                WallTile t;
                t.Segments = (WallSegments)d[0];
                if (adv) {
                    t.TopLeftStyle = LE16(d + 2); t.TopRightStyle = LE16(d + 4); t.TopLeftPattern = LE16(d + 6);
                    t.TopRightPattern = LE16(d + 8); t.BottomLeftPattern = LE16(d + 10); t.BottomRightPattern = LE16(d + 12);
                } else {
                    t.TopLeftStyle = d[2]; t.TopRightStyle = d[3]; t.TopLeftPattern = d[4]; t.TopRightPattern = d[5];
                    t.BottomLeftPattern = d[6]; t.BottomRightPattern = d[7];
                }
                if ((t.Segments & WallSegments::AnyDiag) == 0) {
                    static const std::set<uint16_t> valid = { 2, 12, 14, 13 };
                    if (!valid.count(t.TopLeftStyle)) t.TopLeftStyle = 1;
                    if (!valid.count(t.TopRightStyle)) t.TopRightStyle = 1;
                    if ((t.Segments & WallSegments::TopLeft) == 0) t.TopLeftStyle = 0;
                    if ((t.Segments & WallSegments::TopRight) == 0) t.TopRightStyle = 0;
                }
                auto remap = [](const std::unordered_map<uint8_t, uint16_t>& dct, uint16_t& v) { if (v == 0) return; auto it = dct.find((uint8_t)v); if (it != dct.end()) v = it->second; };
                remap(wallDict, t.BottomLeftPattern); remap(wallDict, t.BottomRightPattern);
                if ((t.Segments & WallSegments::AnyDiag) > 0) {
                    if (const auto alias = floorDict.find(t.TopLeftPattern); alias != floorDict.end())
                        t.TopLeftPattern = alias->second;
                    if (const auto alias = floorDict.find(t.TopLeftStyle); alias != floorDict.end())
                        t.TopLeftStyle = alias->second;
                }
                else { remap(wallDict, t.TopLeftPattern); remap(wallDict, t.TopRightPattern); }
                w0[i] = t;
            }
            auto usedF = usedBytes(fraw, fstride, 0, 1);
            auto usedW = usedBytes(wraw, wstride, 4, 4);
            bool fChanged = false, wChanged = false;
            bool poolsDirty = false, waterDirty = false; // TS1(sims)
            auto& curF = arch->Floors[(size_t)lvl];
            auto& curW = arch->Walls[(size_t)lvl];
            const auto& logicalLeft = arch->TS1WallStyleTopLeft[(size_t)lvl];
            const auto& logicalRight = arch->TS1WallStyleTopRight[(size_t)lvl];
            const bool hasPondLayer = lvl == 0 && arch->TS1WaterTiles.size() == curF.size();
            for (int y = 0; y < size && y < W; y++) for (int x = 0; x < size && x < W; x++) {
                size_t ai = (size_t)y * arch->Width + x, fi = (size_t)y * W + x;
                if (ai >= curF.size() || fi >= f0.size()) continue;
                // floors
                const uint16_t now = curF[ai].Pattern, savedFloor = f0[fi].Pattern;
                uint16_t was = savedFloor;
                if (lvl == 0 && fi < pools.size() && pools[fi] < 16) was = UINT16_MAX;
                if (lvl == 0 && fi < water.size() && water[fi] != UINT8_MAX) was = 65534;
                if (lvl == 0 && ai < arch->TS1PoolRim.size() && fi < pools.size() &&
                    (arch->TS1PoolRim[ai] != 0) != (pools[fi] == 16))
                    poolsDirty = true;
                if (now != was) {
                    if (lvl == 0 && (now >= 65534 || was >= 65534)) {
                        // pool / water tiles (ARRY 9/10): 0xFF = none
                        if (now == 65535 || was == 65535) poolsDirty = true;
                        if (now == 65534 || was == 65534) waterDirty = true;
                    }
                }
                if (hasPondLayer && fi < water.size()) {
                    // Preserve the original connection bits on unedited pond cells.
                    const auto livePond = uint8_t(arch->TS1WaterTiles[ai]);
                    if (water[fi] != livePond) {
                        water[fi] = livePond;
                        waterDirty = true;
                    }
                }
                const auto underlying = now >= 65534 && lvl == 0 && ai < arch->TS1WaterUnderlay.size()
                    ? arch->TS1WaterUnderlay[ai] : now;
                if (underlying < 65534 && underlying != savedFloor) {
                    int lid = localId(underlying, true, usedF);
                    if (lid >= 0) {
                        uint16_t b = (uint16_t)lid;
                        if (savedRoadFlip) b = SwapRoadPattern(b);
                        if (adv) { fraw[fi * 2] = (uint8_t)b; fraw[fi * 2 + 1] = (uint8_t)(b >> 8); }
                        else fraw[fi] = (uint8_t)b;
                        fChanged = true;
                        LastStats.FloorTiles++;
                    }
                }
                // walls
                if (fi >= w0.size() || ai >= curW.size()) continue;
                const WallTile& a = curW[ai];
                const WallTile& b = w0[fi];
                if ((int)a.Segments == 0 && (int)b.Segments == 0) continue; // paint left on removed walls: the engine drops it, the file keeps it
                uint8_t* d = &wraw[fi * wstride];
                const bool diag = (a.Segments & WallSegments::AnyDiag) > 0;
                // Straight wall faces store the logical style (including openings).
                // The display wall normalizes those styles to a solid wall base.
                const bool useLogicalLeft = !diag && (a.Segments & WallSegments::TopLeft) > 0 && logicalLeft.size() == curW.size();
                const bool useLogicalRight = !diag && (a.Segments & WallSegments::TopRight) > 0 && logicalRight.size() == curW.size();
                const uint16_t leftStyle = useLogicalLeft ? logicalLeft[ai] : a.TopLeftStyle;
                const uint16_t rightStyle = useLogicalRight ? logicalRight[ai] : a.TopRightStyle;
                const uint16_t savedLeftStyle = useLogicalLeft ? (adv ? LE16(d + 2) : d[2]) : b.TopLeftStyle;
                const uint16_t savedRightStyle = useLogicalRight ? (adv ? LE16(d + 4) : d[3]) : b.TopRightStyle;
                if (a.Segments == b.Segments && a.TopLeftPattern == b.TopLeftPattern && a.TopRightPattern == b.TopRightPattern &&
                    a.BottomLeftPattern == b.BottomLeftPattern && a.BottomRightPattern == b.BottomRightPattern &&
                    leftStyle == savedLeftStyle && rightStyle == savedRightStyle) continue;
                if (getenv("SAVER_DEBUG")) printf("saver: wall L%d (%d,%d) seg %d/%d tl %d/%d tr %d/%d bl %d/%d br %d/%d tls %d/%d trs %d/%d\n", lvl + 1, x, y,
                    (int)a.Segments, (int)b.Segments, a.TopLeftPattern, b.TopLeftPattern, a.TopRightPattern, b.TopRightPattern, a.BottomLeftPattern, b.BottomLeftPattern,
                    a.BottomRightPattern, b.BottomRightPattern, a.TopLeftStyle, b.TopLeftStyle, a.TopRightStyle, b.TopRightStyle);
                auto wl = [&](uint16_t v) -> uint16_t { int l = (v == 0) ? 0 : localId(v, false, usedW); return (uint16_t)std::max(0, l); };
                auto flid = [&](uint16_t v) -> uint16_t { int l = (v == 0) ? 0 : localId(v, true, usedF); return (uint16_t)std::max(0, l); };
                uint16_t vals[6] = { diag ? flid(leftStyle) : leftStyle, rightStyle,
                                     diag ? flid(a.TopLeftPattern) : wl(a.TopLeftPattern), wl(a.TopRightPattern),
                                     wl(a.BottomLeftPattern), wl(a.BottomRightPattern) };
                d[0] = (uint8_t)a.Segments;
                for (int k = 0; k < 6; k++) {
                    if (adv) { d[2 + k * 2] = (uint8_t)vals[k]; d[3 + k * 2] = (uint8_t)(vals[k] >> 8); }
                    else d[2 + k] = (uint8_t)vals[k];
                }
                wChanged = true;
                LastStats.WallTiles++;
            }
            if (fChanged) file.Set("Arry", fid, WriteARRYChunk(fa.Width, fa.Height, fstride, TransposeARRY(fraw, fa.Width, fstride)));
            if (wChanged) file.Set("Arry", wid, WriteARRYChunk(wa.Width, wa.Height, wstride, TransposeARRY(wraw, wa.Width, wstride)));
            if (lvl == 0 && (poolsDirty || waterDirty)) {
                // ARRY9/10 water cells have four cardinal-neighbor bits.
                // ARRY9 also uses 16 for an admitted dry rim and 255 for none.
                auto regen = [&](std::vector<uint8_t>& grid, uint16_t pat) {
                    for (int y = 0; y < size && y < W; y++) for (int x = 0; x < size && x < W; x++) {
                        size_t fi = (size_t)y * W + x;
                        if (fi >= grid.size()) continue;
                        auto is = [&](int xx, int yy) { return xx >= 0 && yy >= 0 && xx < size && yy < size && curF[(size_t)yy * arch->Width + xx].Pattern == pat; };
                        if (pat == UINT16_MAX) grid[fi] = arch->TS1PoolLayerValue(x, y);
                        else if (!is(x, y)) grid[fi] = 0xFF;
                        else grid[fi] = (uint8_t)((is(x, y - 1) ? 1 : 0) | (is(x - 1, y) ? 2 : 0) | (is(x, y + 1) ? 4 : 0) | (is(x + 1, y) ? 8 : 0));
                    }
                };
                if (poolsDirty) regen(pools, 65535);
                if (waterDirty && !hasPondLayer) regen(water, 65534);
                if (!pools.empty() && !(poolA.TransposeData() == pools)) file.Set("Arry", 9, WriteARRYChunk(poolA.Width, poolA.Height, 1, TransposeARRY(pools, poolA.Width, 1)));
                if (!water.empty() && !(waterA.TransposeData() == water)) file.Set("Arry", 10, WriteARRYChunk(waterA.Width, waterA.Height, 1, TransposeARRY(water, waterA.Width, 1)));
            }
        }
        if (flrmChanged) {
            // Only the active floor grid was edited. Copying its full-word
            // IDs into the inactive byte-grid map could rebind an old floor.
            file.Set("FLRm", flrmId, flrm.Write());
        }
        if (walmChanged) {
            auto data = walm.Write();
            file.Set("WALm", walmId, data);
            if (walmId == 1 && file.Find("WALm", 0)) { WALmRaw w0; if (w0.Parse(file.Find("WALm", 0)->Data, 0)) { for (auto& e : walm.Entries) { bool has = false; for (auto& o : w0.Entries) if (o.ID == e.ID) has = true; if (!has) w0.Add(e.Name, e.ID); } file.Set("WALm", 0, w0.Write()); } }
        }
    }

    // ---------------------------------------------------------------- terrain (TS1(sims)): ARRY 0 altitude, 6 lawn, 8 flags
    if (arch->Terrain) {
        auto& T = *arch->Terrain;
        int AW = arch->Width;
        ARRY altA;
        if (DecodeARRY(file, 0, altA) && (int)altA.Type == 4) {
            auto raw = altA.TransposeData(); // loader order: tile (x, y) at (y * W + x) * 4, byte 1 = vertex (x, y)
            int W = altA.Width;
            auto savedB1 = [&](int vx, int vy) -> int { if (vx >= W || vy >= W) return -1; return raw[(size_t)(vy * W + vx) * 4 + 1]; };
            // vertices beyond the lot size are not in the engine (the loader crops to SIMI size): keep their saved value
            auto V = [&](int x, int y) -> int {
                if (x >= AW || y >= (int)arch->Height) { int sv = savedB1(x, y); return sv >= 0 ? sv : T.Heights[(size_t)(std::min<int>(y, (int)arch->Height - 1) * AW + std::min<int>(x, AW - 1))] / 10; }
                return T.Heights[(size_t)(y * AW + x)] / 10;
            };
            bool changed = false;
            ARRY flagsA; std::vector<uint8_t> flags; bool flagsChanged = false;
            if (DecodeARRY(file, 8, flagsA)) flags = flagsA.TransposeData();
            for (int y = 0; y < arch->Height && y < W; y++) for (int x = 0; x < AW && x < W; x++) {
                uint8_t* d = &raw[(size_t)(y * W + x) * 4];
                int saved = d[1];
                // the loader read byte 1 only; tiles whose vertex did not change keep all their bytes
                bool tileChanged = saved != V(x, y) || d[2] != (uint8_t)V(x + 1, y) || d[0] != (uint8_t)V(x, y + 1) || d[3] != (uint8_t)V(x + 1, y + 1);
                if (!tileChanged) continue;
                // only rewrite when some corner of this tile actually moved in the engine (the shipped files have
                // a few tiles whose corner bytes disagree with their neighbours: keep them)
                int c[4] = { V(x, y), V(x + 1, y), V(x, y + 1), V(x + 1, y + 1) };
                int s0 = d[1], s1 = d[2], s2 = d[0], s3 = d[3];
                bool engineMoved = false;
                {
                    // the engine heights of the four corners came from byte 1 of four tiles; compare with those saved values
                    auto savedV = [&](int vx, int vy) -> int { if (vx >= W || vy >= W) return -1; return raw[(size_t)(vy * W + vx) * 4 + 1]; };
                    engineMoved = savedV(x, y) != c[0] || (savedV(x + 1, y) >= 0 && savedV(x + 1, y) != c[1]) ||
                                  (savedV(x, y + 1) >= 0 && savedV(x, y + 1) != c[2]) || (savedV(x + 1, y + 1) >= 0 && savedV(x + 1, y + 1) != c[3]);
                }
                (void)s0; (void)s1; (void)s2; (void)s3;
                if (!engineMoved) continue;
                d[1] = (uint8_t)c[0]; d[2] = (uint8_t)c[1]; d[0] = (uint8_t)c[2]; d[3] = (uint8_t)c[3];
                changed = true;
                size_t fi = (size_t)(y * W + x);
                if (fi < flags.size()) {
                    bool sloped = c[0] != c[1] || c[0] != c[2] || c[0] != c[3];
                    uint8_t nf = (uint8_t)(sloped ? (flags[fi] & ~1) : (flags[fi] | 1)); // flag 1 = level (FreeSO "not sloped")
                    if (nf != flags[fi]) { flags[fi] = nf; flagsChanged = true; }
                }
            }
            // byte 1 holds the vertex: rewrite pass 2 over the ones changed above already happened per tile; tiles whose
            // byte 1 vertex moved are covered by engineMoved
            if (changed) { file.Set("Arry", 0, WriteARRYChunk(altA.Width, altA.Height, 4, TransposeARRY(raw, altA.Width, 4))); }
            if (flagsChanged) file.Set("Arry", 8, WriteARRYChunk(flagsA.Width, flagsA.Height, 1, TransposeARRY(flags, flagsA.Width, 1)));
        }
        ARRY grassA;
        if (DecodeARRY(file, 6, grassA) && (int)grassA.Type == 1 && !T.GrassState.empty()) {
            auto raw = grassA.TransposeData();
            int W = grassA.Width; bool changed = false;
            for (int y = 0; y < arch->Height && y < W; y++) for (int x = 0; x < AW && x < W; x++) {
                uint8_t v = (uint8_t)(127 - T.GrassState[(size_t)(y * AW + x)]); // loader: GrassState = 127 - x
                if (raw[(size_t)(y * W + x)] != v) { raw[(size_t)(y * W + x)] = v; changed = true; }
            }
            if (changed) file.Set("Arry", 6, WriteARRYChunk(grassA.Width, grassA.Height, 1, TransposeARRY(raw, grassA.Width, 1)));
        }
    }

    // ---------------------------------------------------------------- HOUS camera and roof
    if (auto hous = file.Find("HOUS", 0)) {
        auto& d = hous->Data;
        if (d.size() >= 30 && CameraQuadrant >= 0 && CameraQuadrant <= 3) {
            if ((d[28] & 1) != (CameraQuadrant & 1)) {
                // The DVD writes roads relative to the saved angle in both
                // the byte and word floor grids, including the inactive grid.
                for (const uint16_t id : {1, 101, 11, 111}) {
                    const auto* chunk = file.Find("Arry", id);
                    if (!chunk) continue;
                    const auto& raw = chunk->Data;
                    const int stride = (id % 100 == 1) ? 1 : 2;
                    ARRY floors;
                    if (raw.size() < 20 || LE32(raw.data() + 4) > 64 || LE32(raw.data() + 8) > 64 ||
                        LE32(raw.data() + 12) != uint32_t(stride) ||
                        !DecodeARRY(file, id, floors) || floors.Width <= 0 || floors.Height <= 0) {
                        Error = "Cannot preserve road orientation in saved floor grid " + std::to_string(id);
                        return false;
                    }
                    bool changed = false;
                    for (size_t i = 0; i < floors.Data.size(); i += stride) {
                        const auto pattern = stride == 2 ? LE16(floors.Data.data() + i) : floors.Data[i];
                        const auto swapped = SwapRoadPattern(pattern);
                        if (swapped == pattern) continue;
                        floors.Data[i] = uint8_t(swapped);
                        changed = true;
                    }
                    if (changed) {
                        const auto tag = int32_t(LE32(raw.data() + 16));
                        file.Set("Arry", id, WriteARRYChunk(floors.Width, floors.Height, stride, floors.Data, tag));
                    }
                }
            }
            d[28] = uint8_t(CameraQuadrant);
            d[29] = 0;
        }
        if (d.size() >= 30 && EditorCamera) {
            const auto [zoom, x, y] = *EditorCamera;
            std::vector<uint8_t> view;
            Put32(view, uint32_t(zoom));
            Put32(view, uint32_t(x));
            Put32(view, uint32_t(y));
            std::copy(view.begin(), view.end(), d.begin() + 16);
        }
        if (d.size() >= 39) {
            auto roofs = FSO::Content::Content::Get()->WorldRoofs.get();
            std::string saved((const char*)d.data() + 38, strnlen((const char*)d.data() + 38, d.size() - 38));
            float pitch; uint32_t bits = LE32(d.data() + 34); std::memcpy(&pitch, &bits, sizeof pitch);
            bool styleSame = roofs != nullptr && (uint32_t)roofs->NameToID(FSO::Content::ToLowerInvariant(saved) + ".bmp") == arch->RoofStyle;
            // RoofUserSet records an accepted edit. The final pitch can be
            // close to the file's pitch after several edits.
            const bool pitchSame = pitch == arch->RoofPitch;
            if (arch->RoofUserSet && (!styleSame || !pitchSame)) {
                std::vector<uint8_t> nd(d.begin(), d.begin() + 34);
                uint32_t pb; std::memcpy(&pb, &arch->RoofPitch, sizeof pb);
                for (int k = 0; k < 4; k++) nd.push_back((uint8_t)(pb >> (8 * k)));
                std::string name = saved;
                if (!styleSame && roofs != nullptr) {
                    name = roofs->IDToName((int32_t)arch->RoofStyle);
                    if (name.size() > 4 && name.substr(name.size() - 4) == ".bmp") name.resize(name.size() - 4);
                }
                size_t tailAt = 38 + saved.size() + 1; // bytes after the name (padding) are kept
                nd.insert(nd.end(), name.begin(), name.end());
                nd.push_back(0);
                if (tailAt < d.size()) nd.insert(nd.end(), d.begin() + (long)tailAt, d.end());
                if (nd.size() & 1) nd.push_back(0);
                d = nd;
            }
        }
    }

    std::optional<int16_t> savedDestinationFeatures;
    // ---------------------------------------------------------------- SIMI globals (patched in place)
    if (auto simi = file.Find("SIMI", 1)) {
        auto& d = simi->Data;
        if (d.size() >= 12) {
            uint32_t version = LE32(d.data() + 4);
            if (version < 0x12) throw std::runtime_error("SIMI: unsupported pre-0x12 layout");
            const auto items = SIMI::SerializedGlobalCount(version);
            const auto tickAt = 12 + items * 2;
            const auto randomAt = SIMI::RandomStateOffset(version);
            if (tickAt + 6 > d.size() || randomAt + 4 > d.size())
                throw std::runtime_error("SIMI: truncated simulation counter or random state");
            constexpr int destinationFeaturesSlot = 37;
            if (RecomputeDestinationFeatures && VM->TS1 &&
                items > destinationFeaturesSlot && VM->GlobalState.size() > destinationFeaturesSlot) {
                savedDestinationFeatures = ComputeDestinationFeatures(ents);
            }
            // The editor commits the active edition after admitting its new
            // expansion controllers. Internal snapshots retain the source edition.
            // TS1 global 17 is the player's Pause preference, not the TSO
            // runtime-code version, and must be written with the current globals.
            static const std::set<int> keepSaved = { 25, 32, 33 };
            for (int i = 0; i < items && i < (int)VM->GlobalState.size(); i++) {
                if (keepSaved.count(i) || (i == 20 && !WriteCurrentEdition)) continue;
                size_t at = 12 + (size_t)i * 2;
                if (at + 2 > d.size()) break;
                const auto v = i == destinationFeaturesSlot && savedDestinationFeatures
                    ? *savedDestinationFeatures : VM->GlobalState[size_t(i)];
                d[at] = (uint8_t)v; d[at + 1] = (uint8_t)((uint16_t)v >> 8);
            }
            // Keep the signed scheduler cursor and unrelated metadata intact.
            // The DVD also serializes the current shared RNG into legacy GUID2.
            const auto ticks = static_cast<uint32_t>(VM->Context->Clock->Ticks);
            for (size_t k = 0; k < 4; ++k) d[tickAt + k] = uint8_t(ticks >> (8 * k));
            const auto randomState = static_cast<uint32_t>(VM->Context->RandomSeed);
            for (size_t k = 0; k < 4; ++k) d[randomAt + k] = uint8_t(randomState >> (8 * k));
            const auto simulationAt = SIMI::SimulationRandomStateOffset(version);
            const auto simulationState = static_cast<uint32_t>(VM->Context->TS1SimulationRandomSeed);
            for (size_t k = 0; k < 4; ++k) d[simulationAt + k] = uint8_t(simulationState >> (8 * k));
            // Value fields follow the DWORD counter, a short cursor and four ints.
            size_t lv = 12 + (size_t)items * 2 + 2 + 4 * 5;
            auto objectsValue = SetObjectsValue;
            auto architectureValue = SetArchitectureValue;
            if (ReappraiseProperty && lv + 12 <= d.size()) {
                const auto geometry = AppraiseArchitecture(file, arch->Width);
                const auto objects = FSO::SimAntics::Utils::AppraiseTS1PropertyObjects(*VM);
                const auto architecture = geometry && objects ? int64_t(*geometry) + objects->second : -1;
                if (architecture >= 0 && architecture <= INT32_MAX && objects->first >= 0) {
                    if (objectsValue < 0) objectsValue = objects->first;
                    if (architectureValue < 0) architectureValue = int32_t(architecture);
                    Log.push_back("property appraisal: objects " + std::to_string(objectsValue) +
                        ", architecture " + std::to_string(architectureValue));
                } else {
                    Log.push_back("property appraisal unavailable; retaining saved values with this session's edits");
                }
            }
            if (lv + 12 <= d.size() && (ArchitectureDelta != 0 || ObjectsDelta != 0 ||
                                          architectureValue >= 0 || objectsValue >= 0)) {
                auto put = [&](size_t at, int32_t v) { for (int k = 0; k < 4; k++) d[at + (size_t)k] = (uint8_t)((uint32_t)v >> (8 * k)); };
                int32_t objects = (int32_t)LE32(d.data() + lv + 4), archv = (int32_t)LE32(d.data() + lv + 8);
                objects = objectsValue >= 0 ? objectsValue : std::max<int32_t>(0, objects + ObjectsDelta);
                archv = architectureValue >= 0 ? architectureValue : std::max<int32_t>(0, archv + ArchitectureDelta);
                put(lv + 4, objects); put(lv + 8, archv);
            }
        }
    }

    // ---------------------------------------------------------------- thumbnail
    for (auto& kv : Pictures) {
        const Picture& pic = kv.second;
        if (pic.W <= 0 || pic.H <= 0 || pic.RGB.size() < (size_t)pic.W * pic.H * 3) continue;
        auto writeBmp = [&](int id, int32_t w, int32_t h, const std::vector<uint8_t>& rgb, const char* label) {
            std::vector<uint8_t> bmp;
            uint32_t rowSize = ((uint32_t)w * 3 + 3) & ~3u;
            // header as the game writes it: sizes left 0, 24 bpp, uncompressed
            bmp.push_back('B'); bmp.push_back('M');
            Put32(bmp, 0); Put32(bmp, 0); Put32(bmp, 54);
            Put32(bmp, 40); Put32(bmp, (uint32_t)w); Put32(bmp, (uint32_t)h);
            Put16(bmp, 1); Put16(bmp, 24);
            for (int k = 0; k < 6; k++) Put32(bmp, 0);
            for (int y = h - 1; y >= 0; y--) {
                const uint8_t* row = &rgb[(size_t)y * w * 3];
                for (int x = 0; x < w; x++) { bmp.push_back(row[x * 3 + 2]); bmp.push_back(row[x * 3 + 1]); bmp.push_back(row[x * 3]); }
                for (uint32_t k = (uint32_t)w * 3; k < rowSize; k++) bmp.push_back(0);
            }
            if (auto c = file.Find("BMP_", (int16_t)id)) c->Data = bmp;
            else file.Set("BMP_", (int16_t)id, bmp, label, 0);
        };
        writeBmp(kv.first, pic.W, pic.H, pic.RGB, kv.first == 512 ? "Thumbnail" : "Thumbnail");
        // The old headless SetThumbnail API supplies one finished RGB image.
        // Preserve its existing-half compatibility only for that explicit API;
        // App SetPicture pairs always carry independent source render outputs.
        if (LegacyThumbnailHalf && kv.first==512 && !Pictures.count(1024)) if (auto half = file.Find("BMP_", (int16_t)(kv.first + 512))) {
            int32_t hw = std::max<int32_t>(1, pic.W / 2), hh = std::max<int32_t>(1, pic.H / 2);
            std::vector<uint8_t> small((size_t)hw * hh * 3);
            for (int y = 0; y < hh; y++) for (int x = 0; x < hw; x++) {
                int acc[3] = { 0, 0, 0 }, n = 0;
                for (int k = 0; k < 4; k++) {
                    int sx = (int)std::min<int32_t>(pic.W - 1, x * 2 + (k & 1)), sy = (int)std::min<int32_t>(pic.H - 1, y * 2 + (k >> 1));
                    const uint8_t* q = &pic.RGB[((size_t)sy * pic.W + sx) * 3];
                    if (q[0] == 248 && q[1] == 0 && q[2] == 248) continue;
                    acc[0] += q[0]; acc[1] += q[1]; acc[2] += q[2]; n++;
                }
                uint8_t* d = &small[((size_t)y * hw + x) * 3];
                if (n < 2) { d[0] = 248; d[1] = 0; d[2] = 248; }
                else { d[0] = (uint8_t)(acc[0] / n); d[1] = (uint8_t)(acc[1] / n); d[2] = (uint8_t)(acc[2] / n); if (d[0] == 248 && d[1] == 0 && d[2] == 248) d[1] = 1; }
            }
            (void)half;
            writeBmp(kv.first + 512, hw, hh, small, "Thumbnail");
        }
    }
    for(const auto& entry:PictureMetadata) {
        std::vector<uint8_t> data;data.reserve(20);
        for(auto word:entry.second)Put32(data,uint32_t(word));
        if(auto chunk=file.Find("THMB",int16_t(entry.first)))chunk->Data=std::move(data);
        else file.Set("THMB",int16_t(entry.first),data,"Thumbnail",0);
    }

    progress(2); // ADDED(sims) save progress
    try {
        using Checkpoint = FSO::SimAntics::Engine::Utils::VMTS1InteractionCheckpoint;
        Checkpoint::Capture(*VM, file, Departing, true, Checkpoint::SaveVersion(*VM), savedDestinationFeatures);
    }
    catch (const std::exception& e) { Error = e.what(); return false; }
    out = file.Write();
    char buf[256];
    snprintf(buf, sizeof buf, "house: %d objects (%d persons; %d kept, %d new, %d removed, %d new types), %d stack frames, %d contained, %d floor / %d wall tiles changed",
             LastStats.Objects, LastStats.Persons, LastStats.Kept, LastStats.Added, LastStats.Removed, LastStats.NewTypes,
             LastStats.StackFrames, LastStats.Contained, LastStats.FloorTiles, LastStats.WallTiles);
    Log.push_back(buf);
    return true;
}

// ================================================================== neighbourhood

bool VMTS1LotSaver::UpdateNeighbourhood() {
    auto content = FSO::Content::Content::Get();
    auto prov = content ? content->Neighborhood.get() : nullptr;
    if (prov == nullptr || prov->Neighbors == nullptr) { Error = "no neighbourhood"; return false; }
    // TS1 Generic Sims Call 25 "save this Sim's persistent data" for every person with a neighbour record (on-lot
    // relationships between neighbours already live in their NBRS records, see VMRelationship)
    int saved = 0;
    for (auto e : VM->Entities) {
        auto ava = dynamic_cast<VMAvatar*>(e);
        if (!ava || ava->Dead) continue;
        if (ava->GetPersonData(VMPersonDataVariable::NeighborId) <= 0) continue;
        if (FSO::SimAntics::Engine::Utils::VMTS1Neighbourhood::SavePersistentData(ava)) saved++;
    }
    // the lot family's money (globals 13/14 = budget mod/div 10000) into its FAMI
    using FSO::SimAntics::Engine::Utils::VMTS1Neighbourhood;
    int16_t famNum = VM->GetGlobalValue(VMTS1Neighbourhood::GLOBAL_CURRENT_FAMILY);
    int32_t budget = Primitives::VMTS1Budget::GetRawBudget(VM);
    auto fami = famNum > 0 ? prov->GetFamily(famNum) : nullptr;
    if (fami != nullptr && fami->Budget != budget) {
        Log.push_back("family " + std::to_string(famNum) + " budget " + std::to_string(fami->Budget) + " -> " + std::to_string(budget));
        fami->Budget = budget;
    }
    // FIX(sims): the family's Makin' Magic spells (Magic Controller attributes) into the neighbourhood, which writes them
    // (TS1NeighbourhoodWriter, chunk FSPL) - they were kept in memory only and lost on a neighbourhood reload.
    FSO::SimAntics::Engine::Utils::VMTS1Travel::SaveFamilySpells(VM);
    LastStats.Neighbours = saved;
    Log.push_back("neighbourhood: persistent data of " + std::to_string(saved) + " Sims updated in memory");
    return true;
}

bool VMTS1LotSaver::SaveNeighbours(const std::string& neighborhoodPath) {
    Error.clear();
    if (!UpdateNeighbourhood()) return false;
    auto prov = FSO::Content::Content::Get()->Neighborhood.get();
    std::string err;
    if (!FSO::Content::TS1::TS1NeighbourhoodWriter::Save(prov, neighborhoodPath, std::vector<int16_t>(), &err, &Log)) { Error = err; return false; }
    return true;
}
