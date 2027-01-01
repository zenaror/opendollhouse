/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaObjectReadAhead.h"
#include "files/formats/iff/chunks/BHAV.h"
#include <unordered_set>
#include <tuple>
#include <optional>
#include <cctype>
#include "vitaboy/content/TS1AvatarProvider.h"
#include "vitaboy/BCF.h"
#include "vitaboy/Outfit.h"
#include "files/formats/iff/PIFFRegistry.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "files/formats/iff/chunks/FAMI.h"
#include "files/formats/iff/chunks/STR.h"
#include "odh/ts1_texture_name.hpp"
#include "app/LotSession.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/engine/VMTS1Travel.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMAvatar.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <exception>
#include <mutex>
#include <string_view>
#include <unordered_map>
#if defined(__vita__)
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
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
constexpr size_t VisitorBudgetBytes=512u*1024;
constexpr size_t MagicJanitorBudgetBytes=256u*1024;
constexpr size_t VisitorTextureBudget=3u*1024*1024;
// IffFile::OpenReadOnly reads this prefix before resolving deferred chunks.
constexpr size_t VisitorPrefixBytes=16u*1024;
struct VisitorFile {
    std::vector<uint8_t> Prefix, Tail;
    size_t TailOffset = 0;
    bool Whole = false;
};
using VisitorFiles = std::unordered_map<std::string,VisitorFile>;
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

size_t VisitorPrefixSize(const std::string& path) {
    // Stat outside FilePool so the warmup cannot evict its open handles.
#if defined(__vita__)
    SceIoStat info{};
    if (sceIoGetstat(path.c_str(),&info)<0 || !SCE_S_ISREG(info.st_mode) || info.st_size<=0)
        return 0;
    return size_t(std::min<uint64_t>(uint64_t(info.st_size),VisitorPrefixBytes));
#else
    std::error_code error;
    const auto size=std::filesystem::file_size(path,error);
    return error ? 0 : size_t(std::min<uintmax_t>(size,VisitorPrefixBytes));
#endif
}

std::vector<std::string> MagicVisitorPaths(const FSO::Content::Content& content) {
    using FSO::Content::GameObjectSource;
    using FSO::Content::TS1::TS1NeighborhoodProvider;
    using FSO::SimAntics::Engine::Utils::VMTS1Travel;
    constexpr int MagicFamily=6000; // Family used by the Magic Town pedestrian markers.
    constexpr auto FamilyField=TS1NeighborhoodProvider::PERSON_FAMILY_NUMBER;
    const auto* neighborhood=content.Neighborhood.get();
    if (!neighborhood || !neighborhood->Neighbors) return {};

    std::vector<uint32_t> people;
    for (const auto& neighbor : neighborhood->Neighbors->Entries) {
        if (neighbor && neighbor->PersonData.size()>FamilyField &&
            neighbor->PersonData[FamilyField]==MagicFamily)
            people.push_back(neighbor->GUID);
    }
    std::sort(people.begin(),people.end());
    std::vector<std::string> files;
    files.reserve(std::min<size_t>(people.size(),VMTS1Travel::MAGIC_TOWNIES));
    for (const auto guid : people) {
        const auto entry=content.WorldObjects->Entries.find(guid);
        if (entry==content.WorldObjects->Entries.end() || !entry->second.Person ||
            entry->second.Source!=GameObjectSource::Standalone) continue;
        if (std::find(files.begin(),files.end(),entry->second.FileName)==files.end())
            files.push_back(entry->second.FileName);
    }
    return files;
}

size_t PrepareMagicVisitorFiles(const std::vector<std::string>& files, VisitorFiles& visitors) {
    using FSO::SimAntics::Engine::Utils::VMTS1Travel;
    visitors.reserve(std::min<size_t>(files.size(),VMTS1Travel::MAGIC_TOWNIES));
    size_t bytes=0;
    for (const auto& path : files) {
        if (visitors.size()>=size_t(VMTS1Travel::MAGIC_TOWNIES)) break;
        const auto prefix=VisitorPrefixSize(path);
        if (!prefix || prefix>VisitorBudgetBytes-bytes) continue;
        std::vector<uint8_t> data;
        if (!ReadRaw({path,0,prefix},data)) continue;
        bytes+=data.size();
        visitors.emplace(path,VisitorFile{std::move(data),{},0});
    }
    return bytes;
}

std::string LowerName(std::string s) {
    for (auto& c : s) c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
size_t VisitorFileSize(const std::string& path) {
#if defined(__vita__)
    SceIoStat info{};
    if (sceIoGetstat(path.c_str(),&info)<0 || !SCE_S_ISREG(info.st_mode) || info.st_size<=0 ||
        uint64_t(info.st_size)>MaxFileBytes) return 0;
    return size_t(info.st_size);
#else
    std::error_code error;
    const auto size=std::filesystem::file_size(path,error);
    return error || size>MaxFileBytes ? 0 : size_t(size);
#endif
}

// Stage only complete loose resources from the installed index. Never satisfy
// a whole-file request from an IFF prefix, and leave decoding to the provider.
struct LooseSkins {
    const FSO::Content::TS1::TS1AvatarContent& Avatars;
    VisitorFiles Files;
    size_t Bytes=0, Attempts=0;
    const std::vector<uint8_t>* Stage(const std::string& key) {
        const auto* path=Avatars.TS1Global.LoosePath(key);
        if (!path) return nullptr;
        const auto existing=Files.find(*path);
        if (existing!=Files.end()) return existing->second.Whole ? &existing->second.Prefix : nullptr;
        if (Attempts>=24) return nullptr;
        ++Attempts;
        const auto size=VisitorFileSize(*path);
        if (!size || size>256u*1024-Bytes) return nullptr;
        VisitorFile file;
        if (!ReadRaw({*path,0,size},file.Prefix) || file.Prefix.size()!=size) return nullptr;
        file.Whole=true;
        const auto result=Files.emplace(*path,std::move(file));
        Bytes+=size;
        return &result.first->second.Prefix;
    }
    void Prepare(const std::string& text) {
        const auto comma=text.find(',');
        if (!comma || comma==std::string::npos) return;
        const auto suit=LowerName(text.substr(0,comma));
        const auto* host=Avatars.BCF.IndexedSuitHost(suit);
        if (!host || host->size()<4 || host->compare(host->size()-4,4,".cmx")!=0) return;
        const auto* bytes=Stage(*host);
        if (!bytes || bytes->size()>16384) return;
        // Scan text references only. No new mesh decoding or suit registration.
        const auto cmx=LowerName(std::string(bytes->begin(),bytes->end()));
        for (size_t pos=0;pos<cmx.size();) {
            const auto end=cmx.find_first_of("\r\n",pos);
            const auto line=cmx.substr(pos,end-pos);
            if (line.compare(0,6,"xskin-")==0 && !Avatars.TS1Global.Has(line+".bmf"))
                Stage(line+".skn");
            if (end==std::string::npos) break;
            pos=end+1;
        }
    }
};

void PrepareMagicVisitorTextures(const std::vector<std::string>& files,
                                 FSO::Content::TS1::TS1AvatarTextureProvider& textures,
                                 VisitorFiles* windows, size_t& retained,
                                 std::vector<std::string>& suits, LooseSkins* loose, bool households = false) {
    using FSO::Files::Formats::IFF::IffFile;
    using namespace FSO::Files::Formats::IFF::Chunks;
    using FSO::SimAntics::Engine::Utils::VMTS1Travel;
    using FSO::Vitaboy::Outfit;
    const size_t budget = households ? 1536u * 1024 : VisitorTextureBudget;
    size_t remaining=budget, people=0, prepared=0;
    try {
        std::unordered_set<std::string> seen;
        std::vector<uint8_t> bytes;
        for (const auto& path : files) {
            if (remaining<4096 || people>=size_t(VMTS1Travel::MAGIC_TOWNIES)) break;
            const auto size=VisitorFileSize(path);
            if (!size || !ReadRaw({path,0,size},bytes)) continue;
            // Texture inspection already fetched the whole IFF. Keep its
            // directory and trailing chunks without a second open or seek.
            if (windows && windows->size()<size_t(VMTS1Travel::MAGIC_TOWNIES)) {
                constexpr size_t tailLimit=4096;
                const size_t prefix=std::min(size,VisitorPrefixBytes);
                const size_t tail=std::min(size-prefix,tailLimit);
                constexpr size_t limit=VisitorBudgetBytes+128u*1024;
                if (prefix+tail<=limit-retained) {
                    VisitorFile file;
                    file.Prefix.assign(bytes.begin(),bytes.begin()+prefix);
                    file.Tail.assign(bytes.end()-tail,bytes.end());
                    file.TailOffset=size-tail;
                    if (windows->emplace(path,std::move(file)).second) retained+=prefix+tail;
                }
            }
            try {
                IffFile iff;
                iff.Read(bytes);
                const auto definitions=iff.List<OBJD>();
                if (definitions.size()!=1 || !definitions.front() ||
                    definitions.front()->ObjectType!=OBJDType::Person) continue;
                auto* body=iff.Get<STR>(definitions.front()->BodyStringID);
                if (!body) continue;
                ++people;
                for (int index : {1,2,17,18}) {
                    auto text=body->GetString(index);
                    if (index==1) text.resize(std::min(text.size(),text.find(';')));
                    if (text.find_first_of(";*?")!=std::string::npos) continue;
                    if (windows && (index==1 || (households && index==2))) {
                        const auto comma=text.find(',');
                        const auto equal=text.find('=');
                        if (comma>0 && comma<equal && equal!=std::string::npos)
                            suits.push_back(LowerName(text.substr(0,comma)));
                    }
                    const auto name=Outfit::ToTex(text);
                    if (loose && index==2) {
                        loose->Prepare(text);
                        if (!name.empty()) loose->Stage(LowerName(odh::ts1_bmp_filename(name)));
                    }
                    if (!name.empty() && seen.insert(LowerName(odh::ts1_bmp_filename(name))).second &&
                        textures.PrepareArchivedTexture(name,remaining))
                        ++prepared;
                }
            } catch (const std::bad_alloc&) {
                throw;
            } catch (const std::exception&) {
                // A visitor definition we cannot inspect will load on demand.
            }
        }
    } catch (const std::bad_alloc&) {
        // Prepared textures are ordinary cache entries and remain valid.
    }
    std::printf("[vita-native-%s-textures] people=%zu prepared=%zu bytes=%zu\n",
                households ? "resident" : "visitor",people,prepared,budget-remaining);
}
#endif

template<class Read>
bool QueueSuitMeshes(const std::string& suit, const FSO::Content::TS1::TS1Provider& catalog,
                     Read&& read, std::vector<FileReadRange>& pending) {
    using FSO::Vitaboy::BCF;
    FileReadRange range;
    const auto host=suit+".cmx.bcf";
    if (catalog.Has(suit+".cmx") || !catalog.IsArchived(host)) return false;
    if (!catalog.ArchiveRange(host,range)) return false;
    const auto* data=read(range);
    if (!data) return false;
    const BCF bcf(*data,false);
    if (bcf.Appearances.size()!=1 || !bcf.Appearances.front() || LowerName(bcf.Appearances.front()->Name)!=suit) return false;
    for (const auto& binding:bcf.Appearances.front()->Bindings) {
        if (!binding.HasRealBinding || !binding.RealBinding.HasMeshName) continue;
        auto mesh=LowerName(binding.RealBinding.MeshName);
        if (mesh.size()>=5 && mesh.compare(mesh.size()-5,5,".mesh")==0) mesh.resize(mesh.size()-5);
        mesh+=".bmf";
        if (catalog.ArchiveRange(mesh,range)) pending.push_back(range);
    }
    return true;
}

#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
// Idle clips are sampled in character-dependent order but are neighbours in
// the shared archive. Read the bounded span once while the lot is loading.
// Resolve both ends from the active catalog, never from recorded offsets.
size_t PrepareIdleWindow(const FSO::Content::TS1::TS1Provider& catalog,
                         std::vector<ReadAheadPart>& parts) {
    constexpr size_t cap = 448u * 1024;
    FileReadRange first, last;
    if (!catalog.ArchiveRange("xskill-a2o-idle-neutral-lcrossed-breathe-1a-bail.cfp", first) ||
        !catalog.ArchiveRange("xskill-a2o-idle-neutral-trans-stand-rstand.cfp", last) ||
        first.Path != last.Path || first.Offset < 0 || last.Offset <= first.Offset ||
        !last.Length || last.Length > cap || uint64_t(last.Offset - first.Offset) > cap - last.Length)
        return 0;
    const size_t span = size_t(last.Offset - first.Offset) + last.Length;
    if (first.Length > span || first.Offset > INT64_MAX - int64_t(span)) return 0;
    first.Length = span;
    ReadAheadPart window{first, {}};
    if (!FSO::Files::FilePool::ReadAt(first.Path, first.Offset, span, window.Bytes) ||
        window.Bytes.size() != span) return 0;
    parts.push_back(std::move(window));
    return span;
}

// Cache raw, exact archived entries only. Animation selection, keyframe
// decoding and overrides remain with TS1Provider when the action runs.
size_t PrepareVisitorMotion(const FSO::Content::TS1::TS1Provider& catalog,
                            std::vector<ReadAheadPart>& parts) {
    constexpr size_t limit=160u*1024;
    std::vector<FileReadRange> ranges;
    size_t bytes=0;
    const auto queue=[&](const std::string& name) {
        FileReadRange range;
        if (!catalog.ArchiveRange(name,range) || range.Offset<0 ||
            !range.Length || range.Length>limit-bytes) return;
        for (const auto& part:parts) if (Same(part.Range,range)) return;
        for (const auto& other:ranges) if (Same(other,range)) return;
        bytes+=range.Length;
        ranges.push_back(std::move(range));
    };
    for (bool kid:{false,true}) {
        const std::string age=kid ? "kid-" : "adult-";
        const std::string skill=kid ? "c2o-" : "a2o-";
        queue(kid ? "kid-walking-loop.cmx.bcf" : "ross-walking-loop.cmx.bcf");
        queue("xskill-"+skill+"walking-loop.cfp");
        queue(skill+"running-start.cmx.bcf");
        queue("xskill-"+skill+"running-loop.cfp");
        for (const auto* turn:{"90-cw","90-ccw","180-cw","180-ccw"}) {
            queue(age+"standing-turn-"+turn+".cmx.bcf");
            queue("xskill-"+skill+"standing-turn-"+turn+".cfp");
        }
    }
    queue("adult-idle-transition-armscrossed-armsdown.cmx.bcf");
    queue("xskill-a2o-idle-transition-armscrossed-armsdown.cfp");
    queue("a2o-idle-neutral-rstart.cmx.bcf");
    queue("xskill-a2o-idle-neutral-trans-stand-rstand.cfp");
    std::sort(ranges.begin(),ranges.end(),[](const auto& a,const auto& b) {
        return std::tie(a.Path,a.Offset)<std::tie(b.Path,b.Offset);
    });
    size_t resident=0;
    for (const auto& range:ranges) {
        ReadAheadPart part{range,{},true};
        if (FSO::Files::FilePool::ReadAt(range.Path,range.Offset,range.Length,part.Bytes) &&
            part.Bytes.size()==range.Length) {
            parts.push_back(std::move(part));
            resident+=range.Length;
        }
    }
    return resident;
}

#endif

// Prefer outfits shared by multiple residents. Read only unmodified archive
// ranges and let the original provider parse them when the Sim actually enters.
size_t PrepareVisitorSuits(std::vector<std::string>& suits,
                           const FSO::Content::TS1::TS1Provider& catalog,
                           std::vector<ReadAheadPart>& parts) {
    constexpr size_t limit=768u*1024;
    size_t used=0;
    std::unordered_map<std::string,size_t> counts;
    for (const auto& suit:suits) ++counts[suit];
    std::sort(suits.begin(),suits.end(),[&](const auto& a,const auto& b) {
        const auto ca=counts.at(a), cb=counts.at(b);
        return ca!=cb ? ca>cb : a<b;
    });
    suits.erase(std::unique(suits.begin(),suits.end()),suits.end());
    const auto read=[&](const FileReadRange& range) -> const std::vector<uint8_t>* {
        for (const auto& part:parts)
            if (Same(part.Range,range)) return &part.Bytes;
        if (!range.Length || range.Length>limit-used) return nullptr;
        ReadAheadPart part{range,{},true};
        if (!ReadRaw(range,part.Bytes)) return nullptr;
        parts.push_back(std::move(part));
        used+=range.Length;
        return &parts.back().Bytes;
    };
    std::vector<FileReadRange> pending;
    for (const auto& suit:suits) {
        try {
            QueueSuitMeshes(suit,catalog,read,pending);
        } catch (const std::bad_alloc&) {
            throw;
        } catch (const std::exception&) {
            // The normal path retains responsibility for unsupported outfits.
        }
    }
    for (const auto& mesh:pending) read(mesh);
    return used;
}

// Only predict exact, fixed outfits. Never install a decoded object in a game cache.
template<class Read, class PrepareTexture>
void PrepareOutfits(const std::vector<uint8_t>& bytes, const FSO::Content::TS1::TS1Provider& catalog,
                    Read&& read, std::vector<FileReadRange>& pending, bool handMeshes, PrepareTexture&& prepareTexture, bool texturesOnly=false) {
    using namespace FSO::Files::Formats::IFF;
    using namespace Chunks;
    using namespace FSO::Vitaboy;
    IffFile iff;
    iff.Read(bytes);
    const auto objects=iff.List<OBJD>();
    if (objects.size()!=1 || !objects.front() || objects.front()->ObjectType!=OBJDType::Person) return;
    auto* strings=iff.Get<STR>(objects.front()->BodyStringID);
    if (!strings) return;
    const auto queueMesh=[&](const std::string& suit) {
        return QueueSuitMeshes(suit,catalog,read,pending);
    };
    for (int idx : {1,2}) {
        const auto text=strings->GetString(idx,STRLangCode::EnglishUS);
        const auto comma=text.find(',');
        const auto equal=text.find('=');
        if (comma==std::string::npos || equal==std::string::npos || comma>=equal ||
            text.find_first_of(";*?")!=std::string::npos) continue;
        const auto suit=LowerName(text.substr(0,comma));
        if (!texturesOnly && !queueMesh(suit)) continue;
        FileReadRange range;
        const auto bodyTexture=Outfit::ToTex(text);
        const auto tex=LowerName(odh::ts1_bmp_filename(bodyTexture));
        if (catalog.ArchiveRange(tex,range) && !prepareTexture(bodyTexture,tex))
            pending.push_back(range);
        if (idx!=1) continue;
        // Outfit::Read uses the two idle gestures for the initial hands.
        // A shared left/right texture is read once by the range cache.
        for (int hand : {17,18}) {
            const auto gesture=strings->GetString(hand,STRLangCode::EnglishUS);
            if (gesture.find(",HAND=")==std::string::npos ||
                gesture.find_first_of(";*?")!=std::string::npos) continue;
            if (handMeshes) queueMesh(LowerName(gesture.substr(0,gesture.find(','))));
            const auto texture=Outfit::ToTex(gesture);
            if (texture.empty()) continue;
            const auto key=LowerName(odh::ts1_bmp_filename(texture));
            if (catalog.ArchiveRange(key,range) && !prepareTexture(texture,key))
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

void TrimDeferred(std::vector<ReadAheadPart>& parts, size_t index, size_t& resident, bool extended, size_t budget) {
    const auto& original = parts[index];
    auto gaps = DeferredGaps(original.Bytes, original.Range.Offset, extended);
    if (gaps.empty()) return;
    size_t retained = original.Bytes.size();
    for (const auto& gap : gaps) retained -= gap.End - gap.Begin;
    // Charge the replacement before releasing the original, including all splits.
    if (retained > budget - resident) return;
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
                     std::vector<ReadAheadPart>& parts,size_t& objects,size_t budget=BudgetBytes,bool handMeshes=false,
                     FSO::Content::TS1::TS1AvatarTextureProvider* textures=nullptr) {
    size_t resident = 0;
    parts.reserve(selected.size());
    for (auto& range : selected) {
        if (range.Length > budget - resident) continue;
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
        if (range.Length > budget - resident) return nullptr;
        ReadAheadPart part{range, {}, true};
        if (!ReadRaw(range, part.Bytes)) return nullptr;
        resident += part.Bytes.size();
        parts.push_back(std::move(part));
        return &parts.back().Bytes;
    };
    if (catalog) {
        std::vector<FileReadRange> pending;
        std::vector<FileReadRange> secondary;
        std::unordered_set<std::string> decoded;
        const auto prepareTexture=[&](const std::string& name,const std::string& key) {
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
            if (!textures || name.empty()) return false;
            if (decoded.count(key)) return true;
            // Charge the decoded allocation against the same pool as raw
            // ranges. Never hold the cache lock while loading from FilePool.
            size_t remaining=budget-resident;
            if (!textures->PrepareArchivedTexture(name,remaining)) return false;
            budget=resident+remaining;
            decoded.insert(key);
            return true;
#else
            (void)textures; (void)name; (void)key;
            return false;
#endif
        };
        for (size_t i = 0; i < objects; ++i) {
            // Copies of the original archive bytes are only needed to
            // discover fixed outfits. The normal loader owns all parsing.
            try {
                auto& queue = i == MaxJobs - 1 ? secondary : pending;
                PrepareOutfits(parts[i].Bytes, *catalog, read, queue, handMeshes, prepareTexture);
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
        for (const auto i : order) TrimDeferred(parts, i, resident, extended,budget);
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
    Impl(bool warmMagicVisitors,bool warmMagicJanitor,bool warmVisitorTextures,
         bool warmMagicArrival,bool warmVisitorRanges,bool warmLoose,bool warmIdleWindow)
        : WarmMagicVisitors(warmMagicVisitors), WarmMagicJanitor(warmMagicJanitor),
          WarmVisitorTextures(warmVisitorTextures), WarmMagicArrival(warmMagicArrival),
          WarmVisitorRanges(warmVisitorRanges), WarmLoose(warmLoose), WarmIdleWindow(warmIdleWindow) {}

    struct Stats {
        size_t Submitted = 0, Objects = 0, RawBytes = 0, Hits = 0, Bytes = 0;
        size_t VisitorFiles = 0, VisitorRawBytes = 0, VisitorHits = 0, VisitorBytes = 0;
        size_t JanitorRawBytes = 0, JanitorHits = 0, JanitorBytes = 0;
    } Usage;

    const bool WarmMagicVisitors;
    const bool WarmMagicJanitor;
    const bool WarmVisitorTextures;
    const bool WarmMagicArrival;
    const bool WarmVisitorRanges, WarmLoose, WarmIdleWindow;
    std::mutex Mutex;
    std::vector<ReadAheadPart> Parts;
    VisitorFiles Visitors;
    std::vector<ReadAheadPart> Fame;
    std::vector<ReadAheadPart> JanitorParts;
    uint64_t Generation = 0;

    // The caller owns the mutex. A new lot, a clear or a file invalidation
    // must prevent an older preparation from publishing its results.
    uint64_t Reset() {
        Parts.clear();
        Visitors.clear();
        Fame.clear();
        JanitorParts.clear();
        if (Usage.Submitted) {
            std::printf("[vita-native-create-read-ahead] submitted=%zu completed=%zu failed=%zu "
                        "waits=0 timeouts=0 hits=%zu bytes=%zu raw_bytes=%zu\n",
                        Usage.Submitted, Usage.Objects, Usage.Submitted - Usage.Objects,
                        Usage.Hits, Usage.Bytes, Usage.RawBytes);
        }
        if (Usage.VisitorFiles)
            std::printf("[vita-native-visitor-prefetch] files=%zu raw_bytes=%zu hits=%zu bytes=%zu\n",
                        Usage.VisitorFiles,Usage.VisitorRawBytes,Usage.VisitorHits,Usage.VisitorBytes);
        if (Usage.JanitorRawBytes)
            std::printf("[%s] raw_bytes=%zu hits=%zu bytes=%zu\n",
                        WarmMagicArrival ? "vita-native-magic-arrival" : "vita-native-janitor-prewarm",
                        Usage.JanitorRawBytes,Usage.JanitorHits,Usage.JanitorBytes);
        Usage = {};
        return ++Generation;
    }
};

ObjectReadAhead::ObjectReadAhead(bool warmMagicVisitors,bool warmMagicJanitor,bool warmVisitorTextures,
                                 bool warmMagicArrival,bool warmVisitorRanges,bool warmLoose,bool warmIdleWindow)
    : P(std::make_unique<Impl>(warmMagicVisitors,warmMagicJanitor,warmVisitorTextures,warmMagicArrival,warmVisitorRanges,warmLoose,warmIdleWindow)) {
    FSO::Files::FilePool::SetReadAhead(this);
}

ObjectReadAhead::~ObjectReadAhead() {
    FSO::Files::FilePool::SetReadAhead(nullptr);
    Clear();
}

void ObjectReadAhead::Bind(simapp::LotSession& lot, bool warmMagicStaff, bool warmMagicShow) {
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
        auto resident=PrepareRanges(selected,catalog,parts,objects);
        VisitorFiles visitors;
        size_t visitorBytes=0;
        std::vector<ReadAheadPart> janitorParts;
        size_t janitorBytes=0;
        using FSO::SimAntics::Engine::Utils::VMTS1Travel;
        const bool magicLot=VMTS1Travel::IsMagicTownVisitLot(lot.HouseNumber);
        if (magicLot && (P->WarmMagicVisitors || P->WarmVisitorTextures)) {
            const auto originalParts=parts.size();
            try {
                const auto visitorPaths=MagicVisitorPaths(*content);
                bool combined=false;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
                combined=P->WarmMagicVisitors && P->WarmVisitorTextures && P->WarmVisitorRanges && catalog;
#endif
                if (P->WarmMagicVisitors && !combined)
                    visitorBytes=PrepareMagicVisitorFiles(visitorPaths,visitors);
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
                std::vector<std::string> suits;
                if (P->WarmVisitorTextures && catalog) {
                    LooseSkins loose{*avatars,{}};
                    PrepareMagicVisitorTextures(visitorPaths,avatars->AvatarTextures,
                                                combined ? &visitors : nullptr,visitorBytes,suits,
                                                combined && P->WarmLoose ? &loose : nullptr);
                    visitors.merge(loose.Files);
                    visitorBytes+=loose.Bytes;
                }
                size_t extra=0;
                if (!suits.empty()) extra+=PrepareVisitorSuits(suits,*catalog,parts);
                if (combined) extra+=PrepareVisitorMotion(*catalog,parts);
                if (combined && P->WarmIdleWindow) {
                    // Failure to stage this optional window must not evict
                    // the already prepared outfits and movement clips.
                    try {
                        extra += PrepareIdleWindow(*catalog, parts);
                    } catch (const std::bad_alloc&) {}
                }
                resident+=extra;
#endif
            } catch (const std::bad_alloc&) {
                // Keep the existing archive cache when the optional visitor bank fails.
                parts.resize(originalParts);
                visitors.clear();
                visitorBytes=0;
            }
        }
        if (magicLot && (P->WarmMagicJanitor || P->WarmMagicArrival)) {
            try {
                // Resolve installed staff definitions without constructing NPCs or
                // running placement/selection scripts. Do not warm modded objects.
                std::vector<FileReadRange> wants;
                const auto& entries=content->WorldObjects->Entries;
                const auto addStaff = [&](std::string_view definition) {
                    const auto entry=std::find_if(entries.begin(),entries.end(),[&](const auto& item) {
                        const auto& ref=item.second;
                        return ref.Person && ref.Source==FSO::Content::GameObjectSource::Far &&
                            ref.FileName.size()==definition.size() && LowerName(ref.FileName)==definition;
                    });
                    if (entry==entries.end() ||
                        FSO::Files::Formats::IFF::PIFFRegistry::GetPIFFs(entry->second.FileName+".iff")) return;
                    auto range=content->WorldObjects->UnloadedObjectFile(entry->first,MagicJanitorBudgetBytes);
                    if (range && std::none_of(parts.begin(),parts.end(),[&](const auto& other) {
                        return Same(other.Range,*range);
                    })) wants.push_back(*range);
                };
                addStaff("npc_janitor_skeleton");
                if (P->WarmMagicArrival) addStaff("npc_gumbovendor");
                size_t ignored=0;
                const auto budget=MagicJanitorBudgetBytes*(P->WarmMagicArrival ? 2 : 1);
                janitorBytes=PrepareRanges(wants,catalog,janitorParts,ignored,budget,false,
                    P->WarmMagicArrival && catalog ? &avatars->AvatarTextures : nullptr);
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
                // These vendors enter together at the Magic Town market. Inspect
                // their fixed outfits one file at a time. Never instantiate a Sim,
                // execute Init or retain another copy of the staff archives.
                if (warmMagicStaff && P->WarmMagicArrival && catalog && lot.HouseNumber==94) {
                    try {
                        wants.clear();
                        addStaff("npc_vampiress");
                        addStaff("npc_apothecary");
                        addStaff("npc_travelingsalesman");
                        size_t remaining=256u*1024;
                        const auto noMesh=[](const FileReadRange&) -> const std::vector<uint8_t>* { return nullptr; };
                        const auto prepare=[&](const std::string& name,const std::string&) {
                            avatars->AvatarTextures.PrepareArchivedTexture(name,remaining);
                            return true; // A miss stays on demand. Never stage a raw fallback here.
                        };
                        std::vector<FileReadRange> unused;
                        for (const auto& range:wants) {
                            std::vector<uint8_t> bytes;
                            if (ReadRaw(range,bytes))
                                PrepareOutfits(bytes,*catalog,noMesh,unused,false,prepare,true);
                        }
                    } catch (const std::exception&) {
                        // This optional pass must not evict the existing arrival windows.
                    }
                }
#endif
                // Only stage the IFF header, object definitions and trailing
                // directory. Leave the large deferred sprite bank on disk.
                if (P->WarmMagicArrival) {
                    constexpr std::string_view name="carmagicwagon";
                    const auto wagon=std::find_if(entries.begin(),entries.end(),[&](const auto& item) {
                        const auto& ref=item.second;
                        return !ref.Person && ref.Source==FSO::Content::GameObjectSource::Far &&
                            ref.FileName.size()==name.size() && LowerName(ref.FileName)==name;
                    });
                    if (wagon!=entries.end() && !FSO::Files::Formats::IFF::PIFFRegistry::GetPIFFs(
                            wagon->second.FileName+".iff")) {
                        auto file=content->WorldObjects->UnloadedObjectFile(wagon->first,64u*1024*1024);
                        constexpr size_t tail=32u*1024;
                        if (file && file->Length>MaxFileBytes+tail && file->Offset>=0 &&
                            file->Offset<=INT64_MAX-int64_t(file->Length)) {
                            auto addWindow=[&](size_t offset,size_t size) {
                                ReadAheadPart part{{file->Path,file->Offset+int64_t(offset),size},{}};
                                if (ReadRaw(part.Range,part.Bytes)) {
                                    janitorParts.push_back(std::move(part));
                                    janitorBytes+=size;
                                }
                            };
                            addWindow(0,MaxFileBytes);
                            addWindow(file->Length-tail,tail);
                        }
                    }
                }
            } catch (const std::bad_alloc&) {
                janitorParts.clear();
                janitorBytes=0;
            }
        }
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        // The haunted-house show can start minutes after arrival. Decoding
        // animation tracks here competes with the keyframe LRU. Keep only
        // the exact archived payloads until their first full read instead.
        if (warmMagicShow && P->WarmMagicArrival && catalog && lot.HouseNumber==94) {
            try {
                size_t textures=192u*1024;
                for (const char* texture : {"magicfafitlgt_ghost", "magicmafitlgt_ghost",
                        "cmagicfalgt_ghost", "cmagicmalgt_ghost", "huao_ghost"})
                    avatars->AvatarTextures.PrepareArchivedTexture(texture,textures);
                size_t remaining=320u*1024;
                for (const char* name : {
                        "a2o-spookshow-summonghosts-low.cmx.bcf",
                        "xskill-a2o-spookshow-summonghosts-ghost1-low.cfp",
                        "xskill-a2o-spookshow-summonghosts-ghost2-low.cfp",
                        "xskill-a2o-spookshow-summonghosts-low.cfp",
                        "magicfafit_ghost.cmx.bcf", "xskin-magicfafit_ghost-pelvis-body.bmf",
                        "cmagicfa_ghost.cmx.bcf", "xskin-cmagicfa_ghost-head-head.bmf",
                        "magicmafit_ghost.cmx.bcf", "xskin-magicmafit_ghost-pelvis-body.bmf",
                        "cmagicma_ghost.cmx.bcf", "xskin-cmagicma_ghost-head-head.bmf",
                        "a2o-ridehauntedhouse2-scared.cmx.bcf", "xskill-a2o-ridehauntedhouse2-scared.cfp"}) {
                    FileReadRange range;
                    if (!catalog->ArchiveRange(name,range) || !range.Length || range.Length>remaining) continue;
                    ReadAheadPart part{range,{},true};
                    if (!ReadRaw(range,part.Bytes) || part.Bytes.size()!=range.Length ||
                        part.Bytes.capacity()>remaining) continue;
                    remaining-=part.Bytes.capacity();
                    janitorParts.push_back(std::move(part));
                    janitorBytes+=range.Length;
                }
            } catch (const std::bad_alloc&) {
                // Keep already staged ranges. Other requests use FilePool.
            }
        }
#endif
        if (!objects && visitors.empty() && janitorParts.empty()) return;

        std::lock_guard<std::mutex> lock(P->Mutex);
        if (P->Generation != generation) return;
        P->Parts.swap(parts);
        P->Usage.Submitted = selected.size();
        P->Usage.Objects = objects;
        P->Usage.RawBytes = resident;
        P->Visitors.swap(visitors);
        P->Usage.VisitorFiles=P->Visitors.size();
        P->Usage.VisitorRawBytes=visitorBytes;
        P->JanitorParts.swap(janitorParts);
        P->Usage.JanitorRawBytes=janitorBytes;
    } catch (const std::bad_alloc&) {
        // An incomplete cache is never published. FilePool handles misses.
    }
}

// Magic Town can admit ordinary neighbours as well as its generated cohort.
// Prepare only installed household resources. Never select a visitor or
// advance either RNG. The household and character tables are already live.
void ObjectReadAhead::PrepareResidentVisitors(simapp::LotSession& lot) {
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    using FSO::SimAntics::Engine::Utils::VMTS1Travel;
    if (!lot.VM() || !VMTS1Travel::IsMagicTownVisitLot(lot.HouseNumber) ||
        !P->WarmMagicVisitors || !P->WarmVisitorTextures || !P->WarmVisitorRanges) return;
    auto* content = FSO::Content::Content::Get();
    auto* avatars = FSO::Content::TS1::TS1AvatarContent::Get();
    if (!content || !content->WorldObjects || !content->Neighborhood ||
        !avatars || !avatars->Initialized()) return;
    const auto& hood = *content->Neighborhood;
    uint64_t generation;
    {
        std::lock_guard<std::mutex> lock(P->Mutex);
        if (P->Visitors.empty()) return;
        generation = P->Generation;
    }
    try {
        constexpr size_t maxFiles = 24;
        std::vector<std::string> paths;
        // House numbers establish deterministic priority if the budget fills.
        for (int house = 1; house <= 99 && paths.size() < maxFiles; ++house) {
            const auto family = hood.FamilyForHouse.find(house);
            if (family == hood.FamilyForHouse.end() || !family->second ||
                family->second == hood.GameState.ActiveFamily || house == hood.GameState.ReturnHouse) continue;
            for (auto guid : family->second->FamilyGUIDs) {
                const auto it = content->WorldObjects->Entries.find(guid);
                if (it == content->WorldObjects->Entries.end() || !it->second.Person ||
                    it->second.Source != FSO::Content::GameObjectSource::Standalone) continue;
                const auto& path = it->second.FileName;
                if (std::find(paths.begin(), paths.end(), path) == paths.end()) paths.push_back(path);
                if (paths.size() == maxFiles) break;
            }
        }
        if (paths.empty()) return;
        VisitorFiles windows;
        size_t retained = 0;
        std::vector<std::string> suits;
        PrepareMagicVisitorTextures(paths, avatars->AvatarTextures, &windows,
                                    retained, suits, nullptr, true);
        std::vector<ReadAheadPart> parts;
        const auto bytes = PrepareVisitorSuits(suits, avatars->TS1Global, parts);
        std::lock_guard<std::mutex> lock(P->Mutex);
        if (P->Generation != generation) return;
        P->Parts.reserve(P->Parts.size() + parts.size());
        P->Visitors.merge(windows);
        for (auto& part : parts) P->Parts.push_back(std::move(part));
        P->Usage.VisitorFiles = P->Visitors.size();
        P->Usage.VisitorRawBytes += retained;
        P->Usage.RawBytes += bytes;
    } catch (const std::bad_alloc&) {
        // Existing visitor bank remains available, misses use the source files.
    }
#else
    (void)lot;
#endif
}

// Home Fame Decay draws two members of the Studio celebrity cohort at runtime.
// Read only the original bytes here. Leave RNG, object creation and decoding
// of the live avatar to the regular VM and content provider.
void ObjectReadAhead::PrepareFameResources(simapp::LotSession& lot, bool decodeTextures) {
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    if (!lot.VM()) return;
    constexpr uint32_t HomeFameDecay=0x20e32c3c;
    constexpr int CelebrityFamily=5000; // VMTS1Travel::StudioCohort
    constexpr size_t MaxCelebrities=12;
    constexpr size_t limit=1536u*1024;
    bool active=false;
    for (auto* e:lot.VM()->Entities) {
        if (e && !e->Dead && !e->GhostImage && e->Object && e->Object->OBJ &&
            e->Object->OBJ->GUID==HomeFameDecay) { active=true; break; }
    }
    if (!active) return;
    uint64_t generation;
    {
        std::lock_guard<std::mutex> lock(P->Mutex);
        if (!P->Fame.empty()) return;
        generation=P->Generation;
    }
    try {
        auto* content=FSO::Content::Content::Get();
        if (!content || !content->WorldObjects || !content->Neighborhood ||
            !content->Neighborhood->Neighbors) return;
        constexpr auto field=FSO::Content::TS1::TS1NeighborhoodProvider::PERSON_FAMILY_NUMBER;
        std::vector<FileReadRange> files;
        for (const auto& n:content->Neighborhood->Neighbors->Entries) {
            if (!n || n->PersonData.size()<=field || n->PersonData[field]!=CelebrityFamily) continue;
            const auto it=content->WorldObjects->Entries.find(n->GUID);
            if (it==content->WorldObjects->Entries.end() || !it->second.Person ||
                it->second.Source!=FSO::Content::GameObjectSource::Standalone) continue;
            const auto& path=it->second.FileName;
            const auto size=VisitorFileSize(path);
            if (!size || size>VisitorPrefixBytes) continue;
            files.push_back({path,0,size});
            if (files.size()>=MaxCelebrities) break;
        }
        if (files.empty()) return;
        auto* avatars=FSO::Content::TS1::TS1AvatarContent::Get();
        const auto* catalog=avatars && avatars->Initialized()?&avatars->TS1Global:nullptr;
        std::vector<ReadAheadPart> parts;
        size_t loaded=0;
        const auto bytes=PrepareRanges(files,catalog,parts,loaded,limit,true,
            decodeTextures && catalog ? &avatars->AvatarTextures : nullptr);
        if (!bytes) return;
        std::sort(parts.begin(),parts.end(),[](const auto& a,const auto& b){
            return std::tie(a.Range.Path,a.Range.Offset)<std::tie(b.Range.Path,b.Range.Offset);
        });
        std::lock_guard<std::mutex> lock(P->Mutex);
        if (generation!=P->Generation || !P->Fame.empty()) return;
        P->Fame.swap(parts);
        P->Usage.Submitted+=files.size();
        P->Usage.Objects+=loaded;
        P->Usage.RawBytes+=bytes;
    } catch (const std::bad_alloc&) {
        // A miss always goes through the ordinary file reader.
    }
#else
    (void)lot; (void)decodeTextures;
#endif
}

// On a lot with a dog, the end of a single action may require the
// shared puddle, a final animation and a new sprite in the same frame.
// Keep only original archive bytes. Nothing is instantiated or posed.
void ObjectReadAhead::PreparePetEffects(simapp::LotSession& lot) {
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    if (!lot.VM()) return;
    auto* content=FSO::Content::Content::Get();
    if (!content || !content->WorldObjects) return;
    bool dog=false,bowl=false;
    for (auto* entity:lot.VM()->Entities) {
        if (!entity || entity->Dead || entity->GhostImage) continue;
        auto* actor=dynamic_cast<FSO::SimAntics::VMAvatar*>(entity);
        if (actor && actor->IsDog()) dog=true;
        const auto* obj=entity->Object;
        if (obj && obj->Resource && obj->Resource->Name.size()==11 &&
            LowerName(obj->Resource->Name)=="petfoodbowl") bowl=true;
    }
    if (!dog) return;
    const auto generation=[&]{std::lock_guard<std::mutex> lock(P->Mutex);return P->Generation;}();
    try {
        // Limit the extra bank independently of the visitor banks. Ask the
        // installed catalogs for ranges. No save-specific offsets or GUIDs.
        size_t limit=384u*1024;
        size_t reserved=0;
        std::vector<FileReadRange> ranges;
        std::optional<FileReadRange> effectFile;
        const auto want=[&](const FileReadRange& range) {
            if (!range.Length || range.Length>MaxFileBytes || range.Length>limit-reserved) return;
            if (std::any_of(ranges.begin(),ranges.end(),[&](const auto& r){return Same(range,r);})) return;
            reserved+=range.Length;
            ranges.push_back(range);
        };
        auto& objects=*content->WorldObjects;
        for (const auto& [guid,ref]:objects.Entries) {
            if (ref.Person || ref.Source!=FSO::Content::GameObjectSource::Far ||
                ref.FileName.size()!=5 || LowerName(ref.FileName)!="flood" ||
                objects.HasShadowedObject(guid) ||
                FSO::Files::Formats::IFF::PIFFRegistry::GetPIFFs(ref.FileName+".iff")) continue;
            effectFile=objects.UnloadedObjectFile(guid,MaxFileBytes);
            if (effectFile) want(*effectFile);
            break;
        }
        auto* avatars=FSO::Content::TS1::TS1AvatarContent::Get();
        if (avatars && avatars->Initialized()) {
            const auto request=[&](const char* name) {
                FileReadRange range;
                if (avatars->TS1Global.ArchiveRange(name,range)) want(range);
            };
            if (bowl) {
                for (const auto* item:{"a2o-petbowl-fill.cmx.bcf","xskill-a2o-petbowl-fill.cfp",
                        "accessory-petfoodbag.cmx.bcf","xskin-petfoodbag-r_hand-petfoodbag.bmf",
                        "petfoodbag.bmp"}) request(item);
            }
            for (const auto* action:{"d2o-female-pee.cmx.bcf","xskill-d2o-female-pee-stop.cfp",
                    "xskill-d2o-pee-at-stop.cfp","xskill-d2o-female-pee-start.cfp",
                    "xskill-d2o-pee-at-start.cfp","xskill-d2o-female-pee-happy.cfp",
                    "xskill-d2o-female-pee-bored.cfp","xskill-d2o-female-pee-sigh.cfp",
                    "xskill-d2o-female-pee-wiggly.cfp"}) request(action);
            // Preserve first claim for effects. Use at most another 160 KiB
            // for the transition into a paired action, including both actors.
            // These are logical catalog names; loose overrides still win.
            limit=reserved+160u*1024;
            for (const auto* motion:{"adult-standing-turn-180-cw.cmx.bcf",
                    "xskill-a2o-standing-turn-180-cw.cfp",
                    "adult-standing-turn-180-ccw.cmx.bcf",
                    "xskill-a2o-standing-turn-180-ccw.cfp",
                    "a2d-fun-wrestle-start.cmx.bcf",
                    "xskill-a2d-fun-wrestle-start.cfp","xskill-d2a-fun-wrestle-start.cfp",
                    "a2o-idle-neutral-lstart.cmx.bcf",
                    "xskill-a2o-idle-neutral-trans-stand-lstand.cfp",
                    "adult-idle-armsdown.cmx.bcf","xskill-a2o-idle-armsdown-breathe.cfp"})
                request(motion);
        }
        std::sort(ranges.begin(),ranges.end(),[](const auto& a,const auto& b){
            return std::tie(a.Path,a.Offset)<std::tie(b.Path,b.Offset);
        });
        std::vector<ReadAheadPart> effects;
        size_t bytes=0;
        for (const auto& range:ranges) {
            // One-shot avatar files can retire on first use. The object
            // archive is read in pieces, including a later sprite lookup.
            ReadAheadPart part{range,{},!effectFile || !Same(range,*effectFile)};
            // Reuse open archives. No cache mutex is held during FilePool I/O.
            if (!FSO::Files::FilePool::ReadAt(range.Path,range.Offset,range.Length,part.Bytes) ||
                part.Bytes.size()!=range.Length) continue;
            bytes+=part.Bytes.size();
            effects.emplace_back(std::move(part));
        }
        if (effects.empty()) return;
        std::lock_guard<std::mutex> lock(P->Mutex);
        if (generation!=P->Generation) return;
        P->Parts.reserve(P->Parts.size()+effects.size());
        for(auto& part:effects) P->Parts.emplace_back(std::move(part));
        P->Usage.Submitted+=ranges.size();
        P->Usage.Objects+=effects.size();
        P->Usage.RawBytes+=bytes;
    } catch (const std::bad_alloc&) {
        // The loader continues to use the original archives on any miss.
    }
#else
    (void)lot;
#endif
}

bool ObjectReadAhead::CopyIfReady(const std::string& path, int64_t offset, void* dst, size_t length) {
    if (!dst || !length || offset < 0) return false;
    std::lock_guard<std::mutex> lock(P->Mutex);
    if (CopyRange(P->Parts,path,offset,dst,length)) {
        ++P->Usage.Hits;
        P->Usage.Bytes += length;
        return true;
    }
    if (!P->Fame.empty()) {
        const auto key=std::tie(path,offset);
        auto pos=std::upper_bound(P->Fame.begin(),P->Fame.end(),key,[](const auto& k,const auto& item){
            return k<std::tie(item.Range.Path,item.Range.Offset);
        });
        if (pos!=P->Fame.begin()) {
            const auto& part=*--pos;
            const auto relative=offset-part.Range.Offset;
            if (part.Range.Path==path && relative>=0 && uint64_t(relative)<=part.Bytes.size() &&
                length<=part.Bytes.size()-size_t(relative) &&
                (!part.WholeFileOnly || (!relative && length==part.Bytes.size()))) {
                std::memcpy(dst,part.Bytes.data()+relative,length);
                ++P->Usage.Hits;
                P->Usage.Bytes+=length;
                return true;
            }
        }
    }
    if (CopyRange(P->JanitorParts,path,offset,dst,length)) {
        ++P->Usage.JanitorHits;
        P->Usage.JanitorBytes+=length;
        return true;
    }
    if (P->Visitors.empty()) return false;
    const auto visitor=P->Visitors.find(path);
    if (visitor==P->Visitors.end()) return false;
    const auto& file=visitor->second;
    const bool tail=!file.Tail.empty() && uint64_t(offset)>=file.TailOffset;
    const auto& bytes=tail ? file.Tail : file.Prefix;
    if (tail) offset-=int64_t(file.TailOffset);
    if (uint64_t(offset)>bytes.size() || length>bytes.size()-size_t(offset)) return false;
    std::memcpy(dst,bytes.data()+size_t(offset),length);
    ++P->Usage.VisitorHits;
    P->Usage.VisitorBytes+=length;
    return true;
}

#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
bool ObjectReadAhead::CopyWholeIfReady(const std::string& path,std::vector<uint8_t>& out) {
    if (!P->WarmLoose) return false;
    std::lock_guard<std::mutex> lock(P->Mutex);
    const auto it=P->Visitors.find(path);
    if (it==P->Visitors.end() || !it->second.Whole) return false;
    out=it->second.Prefix;
    ++P->Usage.VisitorHits;
    P->Usage.VisitorBytes+=out.size();
    return true;
}
#endif

void ObjectReadAhead::ForgetFile(const std::string& path) {
    std::lock_guard<std::mutex> lock(P->Mutex);
    ++P->Generation;
    P->Visitors.erase(path);
    P->Fame.erase(std::remove_if(P->Fame.begin(),P->Fame.end(),[&](const auto& part) {
        return part.Range.Path==path;
    }),P->Fame.end());
    P->Parts.erase(std::remove_if(P->Parts.begin(), P->Parts.end(), [&](const auto& part) {
        return part.Range.Path == path;
    }), P->Parts.end());
    P->JanitorParts.erase(std::remove_if(P->JanitorParts.begin(),P->JanitorParts.end(),[&](const auto& part) {
        return part.Range.Path==path;
    }),P->JanitorParts.end());
}

void ObjectReadAhead::Clear() {
    std::lock_guard<std::mutex> lock(P->Mutex);
    P->Reset();
}
}
