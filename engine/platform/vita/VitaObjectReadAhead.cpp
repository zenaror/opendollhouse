/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaObjectReadAhead.h"
#include "files/formats/iff/chunks/BHAV.h"
#include <unordered_set>
#include <tuple>
#include <cctype>
#include "vitaboy/content/TS1AvatarProvider.h"
#include "vitaboy/BCF.h"
#include "vitaboy/Outfit.h"
#include "files/formats/iff/PIFFRegistry.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "files/formats/iff/chunks/STR.h"
#include "odh/ts1_texture_name.hpp"
#include "app/LotSession.h"
#include "content/ContentManager.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/entities/VMEntity.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <exception>
#include <mutex>
#include <unordered_map>
#if defined(__vita__)
#include <psp2/io/fcntl.h>
#endif

namespace odh::vita {
using FSO::Files::FileReadRange;

struct ReadAheadPart {
    FileReadRange Range;
    std::vector<uint8_t> Bytes;
    bool WholeFileOnly = false;
};

namespace {
constexpr size_t MaxFileBytes=256u*1024;
constexpr size_t BudgetBytes=512u*1024;
constexpr size_t MaxJobs=4;
bool Same(const FileReadRange& a,const FileReadRange& b) {
    return a.Path==b.Path && a.Offset==b.Offset && a.Length==b.Length;
}
bool ReadRaw(const FileReadRange& range,std::vector<uint8_t>& bytes) {
    if (range.Offset < 0 || !range.Length || range.Length > MaxFileBytes ||
        range.Offset > INT64_MAX - int64_t(range.Length)) return false;
    bytes.resize(range.Length);
#if defined(__vita__)
    const auto file=sceIoOpen(range.Path.c_str(),SCE_O_RDONLY,0);
    if (file<0) return false;
    size_t done=0;
    while (done<bytes.size()) {
        const auto got=sceIoPread(file,bytes.data()+done,bytes.size()-done,range.Offset+done);
        if (got<=0) break;
        done+=static_cast<size_t>(got);
    }
    sceIoClose(file);
    return done==bytes.size();
#else
    std::ifstream file(range.Path,std::ios::binary);
    if (!file || !file.seekg(range.Offset)) return false;
    file.read(reinterpret_cast<char*>(bytes.data()),bytes.size());
    return size_t(file.gcount())==bytes.size();
#endif
}

std::string LowerName(std::string s) {
    for (auto& c : s) c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Only predict exact, fixed outfits. Never install a decoded object in a game cache.
template<class Read>
void PrepareOutfits(const std::vector<uint8_t>& bytes, const FSO::Content::TS1::TS1Provider& catalog,
                    Read&& read, std::vector<FileReadRange>& pending) {
    using namespace FSO::Files::Formats::IFF;
    using namespace Chunks;
    using namespace FSO::Vitaboy;
    IffFile iff;
    iff.Read(bytes);
    const auto objects=iff.List<OBJD>();
    if (objects.size()!=1 || !objects.front() || objects.front()->ObjectType!=OBJDType::Person) return;
    auto* strings=iff.Get<STR>(objects.front()->BodyStringID);
    if (!strings) return;
    for (int idx : {1,2}) {
        const auto text=strings->GetString(idx,STRLangCode::EnglishUS);
        const auto comma=text.find(',');
        const auto equal=text.find('=');
        if (comma==std::string::npos || equal==std::string::npos || comma>=equal ||
            text.find_first_of(";*?")!=std::string::npos) continue;
        const auto suit=LowerName(text.substr(0,comma));
        const auto host=suit+".cmx.bcf";
        if (catalog.Has(suit+".cmx") || !catalog.IsArchived(host)) continue;
        FileReadRange range;
        if (!catalog.ArchiveRange(host,range)) continue;
        const auto* data=read(range);
        if (!data) continue;
        const BCF bcf(*data,false);
        if (bcf.Appearances.size()!=1 || !bcf.Appearances.front() || LowerName(bcf.Appearances.front()->Name)!=suit) continue;
        for (const auto& binding:bcf.Appearances.front()->Bindings) {
            if (!binding.HasRealBinding || !binding.RealBinding.HasMeshName) continue;
            auto mesh=LowerName(binding.RealBinding.MeshName);
            if (mesh.size()>=5 && mesh.compare(mesh.size()-5,5,".mesh")==0) mesh.resize(mesh.size()-5);
            mesh+=".bmf";
            if (catalog.ArchiveRange(mesh,range)) pending.push_back(range);
        }
        const auto tex=LowerName(odh::ts1_bmp_filename(Outfit::ToTex(text)));
        if (catalog.ArchiveRange(tex,range)) pending.push_back(range);
        if (idx!=1) continue;
        // Outfit::Read uses the two idle gestures for the initial hands.
        // A shared left/right texture is read once by the range cache.
        for (int hand : {17,18}) {
            const auto gesture=strings->GetString(hand,STRLangCode::EnglishUS);
            if (gesture.find(",HAND=")==std::string::npos ||
                gesture.find_first_of(";*?")!=std::string::npos) continue;
            const auto texture=Outfit::ToTex(gesture);
            if (texture.empty()) continue;
            if (catalog.ArchiveRange(LowerName(odh::ts1_bmp_filename(texture)),range))
                pending.push_back(range);
        }
    }
}

// Keep the mapped IFF prefix and the edges of deferred runs. A request
// crossing a gap falls back to FilePool. No decoded chunks are cached here.
struct Gap {
    size_t Begin = 0;
    size_t End = 0;
};

std::vector<Gap> DeferredGaps(const std::vector<uint8_t>& bytes, int64_t archiveOffset, bool extended) {
    constexpr size_t prefix = 16 * 1024;
    if (bytes.size() < 140 || !FSO::Files::Formats::IFF::IffFile::DEFER_HEAVY_CHUNKS) return {};
    const auto word = [&](size_t pos) {
        return (uint32_t(bytes[pos]) << 24) | (uint32_t(bytes[pos + 1]) << 16) |
            (uint32_t(bytes[pos + 2]) << 8) | uint32_t(bytes[pos + 3]);
    };
    if (word(60) != 64 || std::memcmp(bytes.data() + 64, "rsmp", 4) != 0) return {};
    std::vector<Gap> gaps;
    for (size_t pos = 64; pos < bytes.size();) {
        if (bytes.size() - pos < 76) return {};
        const auto* type = bytes.data() + pos;
        const bool bitmap = std::memcmp(type, "BMP_", 4) == 0;
        const bool strings = extended && std::memcmp(type, "STR#", 4) == 0;
        const bool sounds = extended && std::memcmp(type, "FWAV", 4) == 0;
        const size_t start = pos;
        do {
            if (bytes.size() - pos < 76) return {};
            const size_t length = word(pos + 4);
            if (length < 76 || length > bytes.size() - pos) return {};
            pos += length;
        } while (pos < bytes.size() && bytes.size() - pos >= 76 &&
                 std::memcmp(type, bytes.data() + pos, 4) == 0);
        if (!bitmap && !strings && !sounds) continue;
        constexpr size_t block = 4096;
        if (strings && pos - start < 32 * 1024) continue;
        const size_t first = std::max(prefix, start);
        if (first >= pos) continue;
        // Keep the partial blocks next to live data. FilePool can still
        // fetch a deferred chunk on demand, even across several pieces.
        const size_t alignment = size_t(archiveOffset % block);
        const size_t begin = first + (block - (alignment + first) % block) % block;
        const size_t end = pos - (alignment + pos) % block;
        if (end > begin && end - begin >= block) gaps.push_back({begin, end});
    }
    return gaps;
}

void TrimDeferred(std::vector<ReadAheadPart>& parts, size_t index, size_t& resident, bool extended) {
    const auto& original = parts[index];
    auto gaps = DeferredGaps(original.Bytes, original.Range.Offset, extended);
    if (gaps.empty()) return;
    size_t retained = original.Bytes.size();
    for (const auto& gap : gaps) retained -= gap.End - gap.Begin;
    // Charge the replacement before releasing the original, including all splits.
    if (retained > BudgetBytes - resident) return;
    std::vector<ReadAheadPart> pieces;
    pieces.reserve(gaps.size() + 1);
    size_t start = 0;
    for (const auto& gap : gaps) {
        pieces.push_back({{original.Range.Path, original.Range.Offset + int64_t(start), gap.Begin - start},
                          {original.Bytes.begin() + start, original.Bytes.begin() + gap.Begin}});
        start = gap.End;
    }
    pieces.push_back({{original.Range.Path, original.Range.Offset + int64_t(start), original.Bytes.size() - start},
                      {original.Bytes.begin() + start, original.Bytes.end()}});
    resident -= original.Bytes.size() - retained;
    parts[index] = std::move(pieces.front());
    for (size_t i = 1; i < pieces.size(); ++i) parts.push_back(std::move(pieces[i]));
}

size_t PrepareRanges(std::vector<FileReadRange>& selected,
                     const FSO::Content::TS1::TS1Provider* catalog,
                     std::vector<ReadAheadPart>& parts,size_t& objects) {
    size_t resident = 0;
    parts.reserve(selected.size());
    for (auto& range : selected) {
        if (range.Length > BudgetBytes - resident) continue;
        ReadAheadPart part{std::move(range), {}};
        if (!ReadRaw(part.Range, part.Bytes)) continue;
        resident += part.Bytes.size();
        parts.push_back(std::move(part));
    }
    objects = parts.size();
    if (!objects) return 0;
    const auto read = [&](const FileReadRange& range) -> const std::vector<uint8_t>* {
        for (const auto& part : parts) {
            if (Same(part.Range, range)) return &part.Bytes;
        }
        if (range.Length > BudgetBytes - resident) return nullptr;
        ReadAheadPart part{range, {}, true};
        if (!ReadRaw(range, part.Bytes)) return nullptr;
        resident += part.Bytes.size();
        parts.push_back(std::move(part));
        return &parts.back().Bytes;
    };
    if (catalog) {
        std::vector<FileReadRange> pending;
        std::vector<FileReadRange> secondary;
        for (size_t i = 0; i < objects; ++i) {
            // Copies of the original archive bytes are only needed to
            // discover fixed outfits. The normal loader owns all parsing.
            try {
                auto& queue = i == MaxJobs - 1 ? secondary : pending;
                PrepareOutfits(parts[i].Bytes, *catalog, read, queue);
            } catch (const std::bad_alloc&) {
                throw;
            } catch (const std::exception&) {
                // A malformed optional outfit must not stop the load.
            }
        }
        // With a fourth definition, trim deferred strings and sounds too.
        const bool extended = objects == MaxJobs;
        std::vector<size_t> order;
        for (size_t i = 0; i < objects; ++i) order.push_back(i);
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            return parts[a].Range.Length < parts[b].Range.Length;
        });
        for (const auto i : order) TrimDeferred(parts, i, resident, extended);
        std::stable_sort(pending.begin(), pending.end(), [](const auto& a, const auto& b) {
            return a.Length < b.Length;
        });
        for (const auto& range : pending) read(range);
        for (const auto& range : secondary) read(range);
    }

    return resident;
}

bool CopyRange(std::vector<ReadAheadPart>& parts,const std::string& path,int64_t offset,void* dst,size_t length) {
    for (auto it = parts.begin(); it != parts.end(); ++it) {
        if (it->Range.Path != path || offset < it->Range.Offset) continue;
        const auto relative = uint64_t(offset - it->Range.Offset);
        if (relative > it->Bytes.size() || length > it->Bytes.size() - relative) continue;
        if (it->WholeFileOnly && (relative || length != it->Bytes.size())) continue;
        std::memcpy(dst, it->Bytes.data() + relative, length);
        if (it->WholeFileOnly) parts.erase(it);
        return true;
    }
    return false;
}

}

struct ObjectReadAhead::Impl {
    struct Stats {
        size_t Submitted = 0, Objects = 0, RawBytes = 0, Hits = 0, Bytes = 0;
    } Usage;

    std::mutex Mutex;
    std::vector<ReadAheadPart> Parts;
    uint64_t Generation = 0;

    // The caller owns the mutex. A new lot, a clear or a file invalidation
    // must prevent an older preparation from publishing its results.
    uint64_t Reset() {
        Parts.clear();
        if (Usage.Submitted) {
            std::printf("[vita-native-create-read-ahead] submitted=%zu completed=%zu failed=%zu "
                        "waits=0 timeouts=0 hits=%zu bytes=%zu raw_bytes=%zu\n",
                        Usage.Submitted, Usage.Objects, Usage.Submitted - Usage.Objects,
                        Usage.Hits, Usage.Bytes, Usage.RawBytes);
        }
        Usage = {};
        return ++Generation;
    }
};

ObjectReadAhead::ObjectReadAhead() : P(std::make_unique<Impl>()) {
    FSO::Files::FilePool::SetReadAhead(this);
}

ObjectReadAhead::~ObjectReadAhead() {
    FSO::Files::FilePool::SetReadAhead(nullptr);
    Clear();
}

void ObjectReadAhead::Bind(simapp::LotSession& lot) {
    const auto generation = [&] {
        std::lock_guard<std::mutex> lock(P->Mutex);
        return P->Reset();
    }();
    if (!lot.VM() || !lot.VM()->Context) return;
    try {
        // Discover direct OP42 dependencies from already decoded
        // scripts. Do not ask the VM to load an IFF or execute a tree.
        auto* content=FSO::Content::Content::Get();
        if (!content || !content->WorldObjects) return;
        using FSO::Files::Formats::IFF::Chunks::BHAV;
        std::vector<FileReadRange> selected;
        std::vector<uint32_t> social;
        std::vector<uint32_t> localPeople;
        std::unordered_set<const BHAV*> localScans;
        std::unordered_set<const BHAV*> scanned;
        auto* globals=lot.VM()->Context->Globals;
        auto* globalIff=globals && globals->Resource ? globals->Resource->MainIff() : nullptr;
        std::unordered_map<uint16_t,const BHAV*> globalTrees;
        if (globalIff) {
            for (auto* chunk:globalIff->SilentListAll()) {
                if (chunk->ChunkProcessed && chunk->ChunkType=="BHAV")
                    globalTrees.emplace(chunk->ChunkID,static_cast<const BHAV*>(chunk));
            }
        }
        std::unordered_set<uint16_t> visited;
        std::unordered_set<uint32_t> seen;
        size_t reserved=0;
        const auto guidOf=[](const auto& create) {
            return uint32_t(create.Operand[0]) | (uint32_t(create.Operand[1]) << 8) |
                (uint32_t(create.Operand[2]) << 16) | (uint32_t(create.Operand[3]) << 24);
        };
        for (auto* entity : lot.VM()->Entities) {
            if (!entity || entity->Dead || entity->GhostImage || !entity->Object ||
                !entity->Object->Resource || entity->EntryPoints.size() < 2) continue;
            const auto main = entity->EntryPoints[1].ActionFunction;
            auto* iff = entity->Object->Resource->MainIff();
            if (!iff || main < 4096 || main >= 8192) continue;
            const BHAV* action = nullptr;
            for (auto* chunk : iff->SilentListAll()) {
                if (chunk->ChunkType == "BHAV" && chunk->ChunkID == main && chunk->ChunkProcessed) {
                    action = static_cast<const BHAV*>(chunk);
                    break;
                }
            }
            if (!action || !scanned.insert(action).second) continue;
            const auto& code = action->Instructions;
            // A direct global call can look up an object by type and create it
            // on a miss. Only follow already decoded trees and a matching GUID.
            for (const auto& call:code) {
                if (call.Opcode<256 || call.Opcode>=4096 || !visited.insert(call.Opcode).second) continue;
                const auto found=globalTrees.find(call.Opcode);
                if (found==globalTrees.end()) continue;
                const auto& global=found->second->Instructions;
                for (const auto& search:global) {
                    if (search.Opcode!=31 || (search.Operand[4]&0x7f)!=4 ||
                        search.FalsePointer>=global.size()) continue;
                    const auto& create=global[search.FalsePointer];
                    if (create.Opcode==42 && !(create.Operand[5]&4) && guidOf(search)==guidOf(create))
                        social.push_back(guidOf(create));
                }
            }
            // Follow one local subroutine only. A failed search by type can
            // lead straight to Create or through one assignment first.
            for (const auto& call : code) {
                if (call.Opcode < 4096 || call.Opcode >= 8192) continue;
                const BHAV* child = nullptr;
                for (const auto* chunk : iff->SilentListAll()) {
                    if (chunk->ChunkType == "BHAV" && chunk->ChunkID == call.Opcode && chunk->ChunkProcessed) {
                        child = static_cast<const BHAV*>(chunk);
                        break;
                    }
                }
                if (!child || !localScans.insert(child).second) continue;
                const auto& instructions = child->Instructions;
                for (const auto& search : instructions) {
                    if (search.Opcode != 31 || (search.Operand[4] & 0x7f) != 4 ||
                        search.FalsePointer >= instructions.size()) continue;
                    auto pc = search.FalsePointer;
                    const auto& next = instructions[pc];
                    if (next.Opcode == 2 && next.Operand[5] == 5) pc = next.TruePointer;
                    if (pc >= instructions.size()) continue;
                    const auto& create = instructions[pc];
                    if (create.Opcode == 42 && !(create.Operand[5] & 4) &&
                        guidOf(search) == guidOf(create)) localPeople.push_back(guidOf(create));
                }
            }
            for (const auto& test : code) {
                if (test.Opcode != 32 || test.FalsePointer >= code.size()) continue;
                const auto& next = code[test.FalsePointer];
                if (next.Opcode != 31 || (next.Operand[4] & 0x7f) != 1 ||
                    next.TruePointer != size_t(&test - code.data()) || next.FalsePointer >= code.size()) continue;
                const auto& create = code[next.FalsePointer];
                if (create.Opcode != 42 || (create.Operand[5] & 4) ||
                    !std::equal(test.Operand.begin(), test.Operand.begin() + 4, create.Operand.begin())) continue;
                const auto guid = guidOf(create);
                if (!seen.insert(guid).second) continue;
                const auto entry = content->WorldObjects->Entries.find(guid);
                if (entry == content->WorldObjects->Entries.end() || !entry->second.Person ||
                    entry->second.Source != FSO::Content::GameObjectSource::Far) continue;
                if (FSO::Files::Formats::IFF::PIFFRegistry::GetPIFFs(entry->second.FileName+".iff")) continue;
                auto range = content->WorldObjects->UnloadedObjectFile(guid, MaxFileBytes);
                if (!range || range->Length > BudgetBytes - reserved || selected.size() >= MaxJobs) continue;
                if (std::any_of(selected.begin(), selected.end(), [&](const auto& other) { return Same(other, *range); })) continue;
                reserved += range->Length;
                selected.push_back(*range);
            }
        }
        const auto addObjects = [&](const std::vector<uint32_t>& candidates, bool people) {
            for (const auto guid : candidates) {
                if (!seen.insert(guid).second || selected.size()>=MaxJobs) continue;
                const auto entry=content->WorldObjects->Entries.find(guid);
                if (entry==content->WorldObjects->Entries.end() || entry->second.Person != people ||
                    entry->second.Source!=FSO::Content::GameObjectSource::Far ||
                    FSO::Files::Formats::IFF::PIFFRegistry::GetPIFFs(entry->second.FileName+".iff")) continue;
                auto range=content->WorldObjects->UnloadedObjectFile(guid,MaxFileBytes);
                if (!range || range->Length>BudgetBytes-reserved) continue;
                if (std::any_of(selected.begin(),selected.end(),[&](const auto& other){return Same(*range,other);})) continue;
                reserved+=range->Length;
                selected.push_back(*range);
            }
        };
        addObjects(social, false);
        const size_t primaryCount = selected.size();
        addObjects(localPeople, true);
        std::sort(selected.begin(),selected.begin()+primaryCount,[](const auto& a,const auto& b) {
            return std::tie(a.Path,a.Offset)<std::tie(b.Path,b.Offset);
        });
        std::vector<ReadAheadPart> parts;
        auto* avatars=FSO::Content::TS1::TS1AvatarContent::Get();
        const auto* catalog=avatars && avatars->Initialized() ? &avatars->TS1Global : nullptr;
        size_t objects=0;
        const auto resident=PrepareRanges(selected,catalog,parts,objects);
        if (!objects) return;

        std::lock_guard<std::mutex> lock(P->Mutex);
        if (P->Generation != generation) return;
        P->Parts.swap(parts);
        P->Usage.Submitted = selected.size();
        P->Usage.Objects = objects;
        P->Usage.RawBytes = resident;
    } catch (const std::bad_alloc&) {
        // An incomplete cache is never published. FilePool handles misses.
    }
}

bool ObjectReadAhead::CopyIfReady(const std::string& path, int64_t offset, void* dst, size_t length) {
    if (!dst || !length || offset < 0) return false;
    std::lock_guard<std::mutex> lock(P->Mutex);
    if (!CopyRange(P->Parts,path,offset,dst,length)) return false;
    ++P->Usage.Hits;
    P->Usage.Bytes += length;
    return true;
}

void ObjectReadAhead::ForgetFile(const std::string& path) {
    std::lock_guard<std::mutex> lock(P->Mutex);
    ++P->Generation;
    P->Parts.erase(std::remove_if(P->Parts.begin(), P->Parts.end(), [&](const auto& part) {
        return part.Range.Path == path;
    }), P->Parts.end());
}

void ObjectReadAhead::Clear() {
    std::lock_guard<std::mutex> lock(P->Mutex);
    P->Reset();
}
}
