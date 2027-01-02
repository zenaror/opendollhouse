/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims — see FilePool.h
#if defined(__3DS__) && !defined(_LARGEFILE_SOURCE)
#define _LARGEFILE_SOURCE 1 // Expose newlib fseeko/ftello in strict C++17 mode.
#endif
#include "files/SafeFile.h" // FIX(sims) SAVE
#include "files/FilePool.h"
#include "odh/installed_directory.hpp"
#include "core/io.h"
#include "files/LoadProgress.h"
#include "files/SafeFile.h"
#include "common/VitaLotTrace.h"
#include "common/VitaSpriteWindowTrace.h"
#include "common/VitaVmMetadataTrace.h"
#include <cerrno>
#include <climits>
#if defined(__vita__)
#include "common/VitaSpritePayloadCache.h"
#include <filesystem>
#include <set>
#include <tuple>
#include <fstream>
#include <sstream>
#include <memory>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#endif
#include <cstring>
#include <stdexcept>
#include <unordered_set>
#include <algorithm>
#include <map>
#include <sys/stat.h>
#if !defined(__3DS__) || defined(ST_HAVE_DIRENT)
#include <dirent.h>
#define ST_POOL_DIRENT 1
#endif

namespace FSO { namespace Files {

int FilePool::MaxOpen = 16; // TS1(sims) hardware pass: was 6 (lot loads re-opened the same 10 archives ~200 times); 83 failed
#ifdef __3DS__
size_t FilePool::BufferSize = 32 * 1024;
#else
size_t FilePool::BufferSize = 32 * 1024;
#endif
IOStats FilePool::Stats;
FsOps Fs;
void (*FsOps::OnOp)() = nullptr;
// TS1(sims): fitted to the first New 3DS log (26 Oct; src/app/README.md "Calibrated SD cost model"): the boot steps'
// times against their file system operations counted on the host. Directory operations dominate: opening a directory,
// or stat'ing one (a failed FSUSER_OpenFile + FSUSER_OpenDirectory), ~36 ms; opening / stat'ing a file ~2 ms; reads
// ~0.3 ms + ~80 ms per MB; CPU ~22x the host's.
double SdCostModel::OpenMs = 2.0, SdCostModel::StatMs = 2.0, SdCostModel::StatDirMs = 36.0, SdCostModel::DirOpenMs = 36.0,
       SdCostModel::DirReadMs = 1.0, SdCostModel::ReadMs = 0.3, SdCostModel::SeekMs = 0.3, SdCostModel::MsPerMB = 80.0,
       SdCostModel::CloseMs = 0.5;
double SdCostModel::CpuFactor = 22.0;
std::function<void(const std::string&)> LoadProgress::StepSink;
std::string LoadProgress::Current;
std::function<void(const std::string&, size_t, size_t)> LoadProgress::ProgressSink;
std::function<void(int, bool, size_t, size_t)> LoadProgress::PopulationSink;
// lets st::ReadAllBytes (src/core/io.h, header only) free the pool's handles when an fopen fails
static struct RegisterRelease { RegisterRelease() { st::ReleaseFileHandles = []() { FilePool::CloseAll(); }; } } g_RegisterRelease;

namespace {
#if defined(__vita__)
using FileOperation=FSO::Common::VitaVmMetadataTrace::FileOperation;
#else
enum class FileOperation { Open, Read, Seek, Size };
#endif

template <typename Operation>
auto TimeFileOperation(FileOperation kind, Operation operation) {
#if defined(__vita__)
    namespace trace = FSO::Common::VitaLotTrace;
    auto* sample=trace::WorldFileOperations;
    auto* definition=FSO::Common::VitaVmMetadataTrace::DefinitionIO;
    if (sample || definition) {
        const auto start = trace::Now();
        auto result = operation();
        const int savedError = errno;
        const auto elapsed = trace::Now() - start;
        if (sample) switch (kind) {
            case FileOperation::Open: sample->OpenTime += elapsed; break;
            case FileOperation::Read: sample->ReadTime += elapsed; break;
            case FileOperation::Seek: sample->SeekTime += elapsed; break;
            case FileOperation::Size: break;
        }
        if (definition)
            FSO::Common::VitaVmMetadataTrace::RecordDefinitionIO(*definition,kind,result,elapsed);
        errno = savedError;
        return result;
    }
#else
    (void)kind;
#endif
    return operation();
}

struct Slot {
    std::string Path;
    FILE* F = nullptr;
#if defined(__vita__)
    SceUID LargeReader = -1; // Vita newlib has 32-bit off_t. Open on demand for high offsets.
#endif
    int64_t Pos = -1;   // stream position as far as we know (-1 = unknown)
    int64_t Size = -1;
    uint64_t LastUse = 0;
};
std::vector<Slot> g_Slots;
std::unordered_set<size_t> g_Seen; // hashes of the paths opened so far (IOStats::Files)
// Trivial storage remains readable after the pool's containers are destroyed.
bool g_ShutDown = false;
FileReadAhead* g_ReadAhead=nullptr;
void NoteFile(const std::string& path) { if (!g_ShutDown && g_Seen.insert(std::hash<std::string>()(path)).second) FilePool::Stats.Files++; }
uint64_t g_Clock = 0;

std::string ErrText(const std::string& path, int e) {
    return path + ": " + (e ? std::strerror(e) : "cannot open");
}

void CloseSlot(size_t i) {
#if defined(__vita__)
    if (g_Slots[i].LargeReader >= 0) sceIoClose(g_Slots[i].LargeReader);
#endif
    if (g_Slots[i].F) std::fclose(g_Slots[i].F);
    g_Slots.erase(g_Slots.begin() + (long)i);
}

// Defined after the containers: release stdio handles before their storage dies.
// Archives owned by other translation units may call Close later during exit.
struct PoolLifetime {
    ~PoolLifetime() {
        g_ShutDown = true;
        while (!g_Slots.empty()) CloseSlot(g_Slots.size() - 1);
    }
} g_PoolLifetime;

Slot* Acquire(const std::string& path, std::string* err) {
    if (g_ShutDown) {
        if (err) *err = path + ": file pool shut down";
        return nullptr;
    }
    for (auto& s : g_Slots) if (s.Path == path) { s.LastUse = ++g_Clock; return &s; }
    while ((int)g_Slots.size() >= (FilePool::MaxOpen < 1 ? 1 : FilePool::MaxOpen)) {
        size_t lru = 0;
        for (size_t i = 1; i < g_Slots.size(); i++) if (g_Slots[i].LastUse < g_Slots[lru].LastUse) lru = i;
        CloseSlot(lru);
    }
    errno = 0;
    FILE* f = OpenBuffered(path.c_str(), "rb");
    if (f == nullptr && st::RetryAfterReleasingFileHandles(errno) && !g_Slots.empty()) {
        // out of handles (other readers hold files open): give back everything the pool holds and retry once
        int e = errno;
        while (!g_Slots.empty()) CloseSlot(g_Slots.size() - 1);
        errno = 0;
        f = OpenBuffered(path.c_str(), "rb");
        if (f == nullptr && errno == 0) errno = e;
    }
    if (f == nullptr) {
        FilePool::Stats.OpenFailures++;
        if (err) *err = ErrText(path, errno);
        return nullptr;
    }
    NoteFile(path);
    Slot s;
    s.Path = path;
    s.F = f;
    s.Pos = 0;
    s.LastUse = ++g_Clock;
    g_Slots.push_back(s);
    return &g_Slots.back();
}
} // namespace

FILE* OpenBuffered(const char* path, const char* mode) {
    FILE* f = TimeFileOperation(FileOperation::Open, [&] { return std::fopen(path, mode); });
    FilePool::Stats.Opens++;
    if (f != nullptr && FilePool::BufferSize > 0) std::setvbuf(f, nullptr, _IOFBF, FilePool::BufferSize);
    return f;
}

#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
bool FilePool::CopyWholeIfReady(const std::string& path,std::vector<uint8_t>& out) {
    return !g_ShutDown && g_ReadAhead && g_ReadAhead->CopyWholeIfReady(path,out);
}
#endif
void FilePool::SetReadAhead(FileReadAhead* reader) { g_ReadAhead=reader; }

int64_t FilePool::ReadAt(const std::string& path, int64_t offset, void* dst, size_t len, std::string* err) {
    if (!g_ShutDown && g_ReadAhead && offset>=0 && len && g_ReadAhead->CopyIfReady(path,offset,dst,len))
        return static_cast<int64_t>(len);
    Slot* s = Acquire(path, err);
    if (s == nullptr) return -1;
    if (offset < 0) {
        if (err) *err = ErrText(path, EINVAL);
        return -1;
    }
#if defined(__vita__)
    if (s->LargeReader >= 0 || offset > LONG_MAX || uint64_t(len) > uint64_t(LONG_MAX - offset)) {
        if (s->LargeReader < 0) {
            s->LargeReader = TimeFileOperation(FileOperation::Open, [&] { return sceIoOpen(path.c_str(), SCE_O_RDONLY, 0); });
            Stats.Opens++;
            if (s->LargeReader < 0) {
                Stats.OpenFailures++;
                if (err) *err = path + ": could not open large file for reading";
                return -1;
            }
            std::fclose(s->F);
            s->F = nullptr;
        }
        size_t done = 0;
        while (done < len) {
            const auto chunk = static_cast<unsigned>(std::min<size_t>(len - done, INT_MAX));
            const int got = TimeFileOperation(FileOperation::Read, [&] {
                return sceIoPread(s->LargeReader, static_cast<uint8_t*>(dst) + done, chunk, offset + done);
            });
            Stats.Reads++;
            if (got < 0) {
                if (err) *err = path + ": sceIoPread failed (" + std::to_string(got) + ")";
                return -1;
            }
            Stats.BytesRead += got;
            done += static_cast<size_t>(got);
            if (static_cast<unsigned>(got) < chunk) break;
        }
        return static_cast<int64_t>(done);
    }
#endif
    if (s->Pos != offset) {
#if defined(_WIN32)
        const int status = _fseeki64(s->F, offset, SEEK_SET);
#elif defined(__vita__)
        const int status = TimeFileOperation(FileOperation::Seek, [&] {
            return std::fseek(s->F, static_cast<long>(offset), SEEK_SET); // range checked above
        });
#else
        const int status = fseeko(s->F, static_cast<off_t>(offset), SEEK_SET);
#endif
        if (status != 0) {
            if (err) *err = ErrText(path, errno);
            s->Pos = -1;
            return 0;
        }
        Stats.Seeks++;
        s->Pos = offset;
    }
    size_t got = len ? TimeFileOperation(FileOperation::Read, [&] { return std::fread(dst, 1, len, s->F); }) : 0;
    Stats.Reads++;
    Stats.BytesRead += got;
    s->Pos = got == len ? offset + (int64_t)got : -1; // EOF / error: re-seek next time
    if (got != len) std::clearerr(s->F);
    return (int64_t)got;
}

bool FilePool::ReadAt(const std::string& path, int64_t offset, size_t len, std::vector<uint8_t>& out, std::string* err) {
    out.resize(len);
    int64_t got = ReadAt(path, offset, out.data(), len, err);
    if (got < 0) { out.clear(); return false; }
    out.resize((size_t)got);
    return true;
}

#if defined(__vita__)
namespace {
// TheSimsVita reads a 64 KiB window of a sprite's IFF rather than repeatedly
// seeking to adjacent frames. In ODH the deferred offsets are already
// absolute. Keep four raw windows, bounded independently of decoded sprites.
struct VitaSpriteReadWindows {
    static constexpr size_t WindowSize=64u*1024;
    struct Slot {
        std::string Path;
        int64_t Offset=0;
        size_t Length=0;
        uint64_t LastUse=0;
        std::array<uint8_t,WindowSize> Bytes;
    };
    std::array<Slot,4> Slots;
    uint64_t Clock=0;
    bool Read(const std::string& path,int64_t offset,size_t len,std::vector<uint8_t>& out){
        namespace trace=FSO::Common::VitaSpriteWindowTrace;
        const size_t readSize=trace::ReadSize;
        if(!len||len>readSize||readSize>WindowSize||offset<0||offset>INT64_MAX-int64_t(readSize))return false;
        for(auto& slot:Slots){
            if(slot.Path!=path||offset<slot.Offset)continue;
            const uint64_t relative=uint64_t(offset-slot.Offset);
            if(relative>slot.Length||len>slot.Length-relative)continue;
            out.assign(slot.Bytes.begin()+relative,slot.Bytes.begin()+relative+len);
            slot.LastUse=++Clock;++trace::Hits;trace::HitBytes+=len;
            return true;
        }
        ++trace::Misses;
        auto& slot=*std::min_element(Slots.begin(),Slots.end(),[](const Slot& a,const Slot& b){return a.LastUse<b.LastUse;});
        slot.Length=0;slot.LastUse=0;
        try{slot.Path=path;}catch(const std::bad_alloc&){++trace::Fallbacks;return false;}
        const auto got=FilePool::ReadAt(path,offset,slot.Bytes.data(),readSize,nullptr);
        if(got>0)trace::ReadBytes+=uint64_t(got);
        if(got<0||uint64_t(got)<len){++trace::Fallbacks;return false;}
        slot.Offset=offset;slot.Length=size_t(got);slot.LastUse=++Clock;
        out.assign(slot.Bytes.begin(),slot.Bytes.begin()+len);
        return true;
    }
};
std::unique_ptr<VitaSpriteReadWindows> vitaSpriteWindows;
std::shared_ptr<VitaSpritePayloadCache> vitaSpriteCache;
bool vitaSpriteSealed=false;
bool vitaSpriteLotMode=false;
std::string vitaSpriteRoot;
std::string vitaSpriteManifest;
std::string vitaSpriteRecording;
struct VitaSpriteRecording {
    size_t First = 0, End = 0;
    int House = 0;
};
VitaSpriteRecording pendingSpriteRecording;

bool ValidRelativeSpritePath(const std::string& name) {
    if (name.empty() || name.front() == '/' || name.find('\0') != std::string::npos ||
        name.find_first_of(":\\\t\r\n") != std::string::npos) return false;
    for (const auto& component : std::filesystem::path(name)) {
        if (component == "." || component == "..") return false;
    }
    return true;
}
}

void EnableVitaSpritePayloadCache(std::string installRoot,bool zoom) {
    if (installRoot.empty()) return;
    if (installRoot.back() != '/') installRoot += '/';
    vitaSpriteRoot = std::move(installRoot);
    pendingSpriteRecording = {};
    vitaSpriteLotMode=false;
    vitaSpriteSealed=false;
    try { vitaSpriteCache=std::make_shared<VitaSpritePayloadCache>(zoom); }
    catch (const std::bad_alloc&) { vitaSpriteCache.reset(); }
    vitaSpriteWindows.reset(FSO::Common::VitaSpriteWindowTrace::Enabled?new (std::nothrow) VitaSpriteReadWindows:nullptr);
    std::printf("[vita-sprite-cache] enabled=%d allocation_bytes=%zu\n",
                int(bool(vitaSpriteCache)), vitaSpriteCache ? sizeof(VitaSpritePayloadCache)+vitaSpriteCache->Bytes.capacity() : size_t(0));
}

void ConfigureVitaSpritePrefetch(std::string manifest, std::string recording) {
    vitaSpriteManifest = std::move(manifest);
    vitaSpriteRecording = std::move(recording);
}

size_t VitaSpritePayloadCount() {
    return vitaSpriteCache ? vitaSpriteCache->Count : 0;
}

void RecordVitaSpritePayloads(size_t first, int house) {
    if (!vitaSpriteCache || vitaSpriteRecording.empty() || pendingSpriteRecording.End ||
        first >= vitaSpriteCache->Count) return;
    // Cache entries are append-only. Retain only indices during gameplay.
    pendingSpriteRecording = {first, vitaSpriteCache->Count, house};
}

void PublishVitaSpritePayloads() {
    if (!vitaSpriteCache || vitaSpriteRecording.empty() || !pendingSpriteRecording.End) return;
    const auto& cache = *vitaSpriteCache;
    const auto pending = pendingSpriteRecording;
    constexpr size_t maxManifestBytes = 96 * 1024;
    std::string text = "ODH_VITA_SPRITE_1 " + std::to_string(pending.House) + '\n';
    bool fits = true;
    for (size_t i = pending.First; i < pending.End; ++i) {
        const auto& entry = cache.Entries[i];
        const char* path = reinterpret_cast<const char*>(cache.Bytes.data() + entry.Start);
        const std::string relative(path + vitaSpriteRoot.size(), entry.PathSize - vitaSpriteRoot.size());
        if (!ValidRelativeSpritePath(relative)) continue;
        const auto row = std::to_string(entry.Offset) + '\t' + std::to_string(entry.PayloadSize) + '\t' + relative + '\n';
        if (row.size() > maxManifestBytes - text.size()) { fits = false; break; }
        text += row;
    }
    // Publish a bounded manifest outside the measured frame; keep the previous file on failure.
    const bool written = fits && SafeFile::WriteText(vitaSpriteRecording, text);
    std::printf("[vita-sprite-record] house=%d observed=%zu written=%d\n", pending.House,
                pending.End - pending.First, int(written));
    if (written) {
        vitaSpriteRecording.clear();
        pendingSpriteRecording = {};
    }
}

bool BeginVitaSpriteLot() {
    if (!vitaSpriteCache) return false;
    PublishVitaSpritePayloads();
    if (pendingSpriteRecording.End) return false; // keep unpublished indices valid
    if (vitaSpriteCache.use_count()>1) {
        const bool zoom=vitaSpriteCache->Bytes.size()==VitaSpritePayloadCache::ZoomBytes;
        try { vitaSpriteCache=std::make_shared<VitaSpritePayloadCache>(zoom); }
        catch (const std::bad_alloc&) {vitaSpriteLotMode=false;return false;}
    }
    vitaSpriteSealed=false;
    vitaSpriteLotMode=true;
    vitaSpriteCache->Reset();
    if (vitaSpriteWindows) {
        for (auto& slot:vitaSpriteWindows->Slots) {
            slot.Length=0;
            slot.LastUse=0;
            slot.Path.clear();
        }
    }
    return true;
}

std::shared_ptr<const VitaSpritePayloadCache> SealVitaSpritePayloadCache(
    void (*prepare)(VitaSpritePayloadCache&)) {
    if (!vitaSpriteLotMode || !vitaSpriteCache) return {};
    vitaSpriteSealed=true;
    if (prepare) prepare(*vitaSpriteCache);
    return vitaSpriteCache;
}

void PrefetchVitaSpritePayloads(const std::vector<SpritePayloadRequest>& requests,double budgetMs) {
    if (!vitaSpriteLotMode || !vitaSpriteCache || vitaSpriteSealed || budgetMs<=0) return;
    namespace trace=FSO::Common::VitaLotTrace;
    const auto start=trace::Now();
    const auto budget=static_cast<uint64_t>(budgetMs*1000);
    auto& cache=*vitaSpriteCache;
    const auto first=cache.Count;
    const auto firstBytes=cache.Used;
    std::vector<SpritePayloadRequest> selected;
    std::set<std::tuple<std::string,int64_t,size_t>> selectedKeys;
    size_t reserved=0;
    for (const auto& r:requests) {
        if(trace::Now()-start>=budget)break;
        if (r.Offset<0 || !r.Length || r.Length>256*1024 || r.Offset>INT64_MAX-int64_t(r.Length) ||
            r.Path.compare(0,vitaSpriteRoot.size(),vitaSpriteRoot)!=0 ||
            !ValidRelativeSpritePath(r.Path.substr(vitaSpriteRoot.size())) ||
            cache.Find(r.Path,r.Offset,r.Length)) continue;
        if (selected.size()>=cache.Entries.size()-cache.Count ||
            r.Path.size()>cache.Bytes.size()-cache.Used-reserved ||
            r.Length>cache.Bytes.size()-cache.Used-reserved-r.Path.size()) continue;
        if (!selectedKeys.emplace(r.Path,r.Offset,r.Length).second) continue;
        selected.push_back(r);reserved+=r.Path.size()+r.Length;
    }
    selectedKeys.clear();
    // Sorting/reading belongs to loading. Permit gaps within a bounded
    // window, like the native reference reader, without retaining unused bytes.
    std::sort(selected.begin(),selected.end(),[](const auto& a,const auto& b) {
        return a.Path==b.Path?a.Offset<b.Offset:a.Path<b.Path;
    });
    std::vector<uint8_t> payload;
    size_t reads=0,readBytes=0;
    for (size_t i=0;i<selected.size() && trace::Now()-start<budget;) {
        const auto& head=selected[i];
        int64_t end=head.Offset+int64_t(head.Length);
        size_t next=i+1;
        while (next<selected.size() && selected[next].Path==head.Path) {
            const auto candidate=std::max(end,selected[next].Offset+int64_t(selected[next].Length));
            if (candidate-head.Offset>std::max<int64_t>(64*1024,head.Length)) break;
            end=candidate;++next;
        }
        const auto length=size_t(end-head.Offset);
        ++reads;
        if (FilePool::ReadAt(head.Path,head.Offset,length,payload) && payload.size()==length) {
            readBytes+=length;
            for (size_t n=i;n<next;++n) {
                const auto& r=selected[n];
                cache.Insert(r.Path,r.Offset,payload.data()+size_t(r.Offset-head.Offset),r.Length);
            }
        } else if (next>i+1) {
            for (size_t n=i;n<next && trace::Now()-start<budget;++n) {
                const auto& r=selected[n];++reads;
                if (FilePool::ReadAt(r.Path,r.Offset,r.Length,payload) && payload.size()==r.Length) {
                    readBytes+=r.Length;cache.Insert(r.Path,r.Offset,payload);
                }
            }
        }
        i=next;
    }
    std::printf("[vita-native-lot-prefetch] requested=%zu selected=%zu loaded=%zu bytes=%zu reads=%zu read_bytes=%zu wall_ms=%.3f\n",
        requests.size(),selected.size(),cache.Count-first,cache.Used-firstBytes,reads,readBytes,(trace::Now()-start)/1000.0);
}

void WarmVitaSpritePayloadCache(int house) {
    PublishVitaSpritePayloads();
    if (!vitaSpriteCache || vitaSpriteSealed || vitaSpriteManifest.empty()) return;
    constexpr auto MaxManifestBytes = 96 * 1024;
    constexpr auto MaxPayloadBytes = 256 * 1024;
    constexpr auto BudgetUs = 2200000;
    std::ifstream in(vitaSpriteManifest, std::ios::binary | std::ios::ate);
    if (!in || in.tellg() < 0 || in.tellg() > MaxManifestBytes) return;
    in.seekg(0);
    std::string header;
    if (!std::getline(in, header) || header != "ODH_VITA_SPRITE_1 " + std::to_string(house)) return;

    const auto start = FSO::Common::VitaLotTrace::Now();
    auto& cache = *vitaSpriteCache;
    const auto first = cache.Count;
    const auto previousBytes = cache.Used;
    struct Request {std::string path;int64_t offset;size_t length;};
    std::vector<Request> requests;
    std::set<std::tuple<std::string,int64_t,size_t>> requestKeys;
    const bool grouped = FSO::Common::VitaLotTrace::GroupedSpriteWarm;
    size_t reserved = 0, reads = 0;
    std::string line;
    std::vector<uint8_t> payload;
    while (FSO::Common::VitaLotTrace::Now() - start < BudgetUs && std::getline(in, line)) {
        int64_t offset;
        size_t len;
        std::string relative;
        std::istringstream row(line);
        if (!(row >> offset) || row.get() != '\t' || !(row >> len) || row.get() != '\t' ||
            !std::getline(row, relative) || !ValidRelativeSpritePath(relative) ||
            offset < 0 || !len || len > MaxPayloadBytes || offset > INT64_MAX-int64_t(len)) continue;
        const auto path = vitaSpriteRoot + relative;
        if (!cache.Fits(path, len) || cache.Find(path, offset, len)) continue;
        if(grouped){
            const auto cost=path.size()+len;
            if(requests.size()>=cache.Entries.size()-cache.Count||cost>cache.Bytes.size()-cache.Used-reserved)continue;
            if(!requestKeys.emplace(path,offset,len).second)continue;
            requests.push_back({path,offset,len});reserved+=cost;
        }else{
            ++reads;
            if(FilePool::ReadAt(path, offset, len, payload) && payload.size() == len)cache.Insert(path, offset, payload);
        }
    }
    if(grouped){
        requestKeys.clear();
        // Follow the Marco reader's measured 64 KiB window, but restrict the
        // prefetch to adjacent/overlapping bytes already in this lot manifest.
        std::sort(requests.begin(),requests.end(),[](const auto& a,const auto& b){
            return a.path==b.path?a.offset<b.offset:a.path<b.path;
        });
        for(size_t i=0;i<requests.size()&&FSO::Common::VitaLotTrace::Now()-start<BudgetUs;){
            const auto& head=requests[i];
            int64_t end=head.offset+int64_t(head.length);
            size_t next=i+1;
            while(next<requests.size()&&requests[next].path==head.path&&requests[next].offset<=end){
                const auto candidateEnd=std::max(end,requests[next].offset+int64_t(requests[next].length));
                if(candidateEnd-head.offset>std::max<int64_t>(64*1024,head.length))break;
                end=candidateEnd;++next;
            }
            const auto length=size_t(end-head.offset);
            ++reads;
            if(FilePool::ReadAt(head.path,head.offset,length,payload)&&payload.size()==length){
                for(size_t n=i;n<next;++n){
                    const auto& r=requests[n];
                    cache.Insert(r.path,r.offset,payload.data()+size_t(r.offset-head.offset),r.length);
                }
            }else if(next>i+1){
                // Preserve usable entries if one combined card read failed.
                for(size_t n=i;n<next&&FSO::Common::VitaLotTrace::Now()-start<BudgetUs;++n){
                    const auto& r=requests[n];++reads;
                    if(FilePool::ReadAt(r.path,r.offset,r.length,payload)&&payload.size()==r.length)
                        cache.Insert(r.path,r.offset,payload);
                }
            }
            i=next;
        }
    }
    std::printf("[vita-sprite-warm] house=%d entries=%zu retained_bytes=%zu wall_ms=%.2f grouped=%d reads=%zu\n", house,
        cache.Count - first, cache.Used - previousBytes, (FSO::Common::VitaLotTrace::Now() - start) / 1000.0, int(grouped),reads);
}

bool ReadVitaSpritePayload(const std::string& path, int64_t offset, size_t len,
                          std::vector<uint8_t>& out, std::string* err, bool sprite2) {
    auto* sample = FSO::Common::VitaLotTrace::WorldFileOperations;
    if (!sample&&!vitaSpriteWindows&&!vitaSpriteLotMode) return FilePool::ReadAt(path, offset, len, out, err);
    if (sample) ++(sprite2 ? sample->Sprite2Reads : sample->SpriteReads);
    auto* cache = vitaSpriteCache.get();
    const bool eligible = (cache||vitaSpriteWindows) && len && offset >= 0 && path.compare(0, vitaSpriteRoot.size(), vitaSpriteRoot) == 0 &&
        ValidRelativeSpritePath(path.substr(vitaSpriteRoot.size()));
    if ((sample||vitaSpriteLotMode)&&cache&&eligible) {
        if (const auto* entry = cache->Find(path, offset, len)) {
            const auto* bytes = cache->Bytes.data() + entry->Start + entry->PathSize;
            out.assign(bytes, bytes + len);
            if (sample) {
                ++sample->SpriteHits;
                sample->SpriteHitBytes += len;
                sample->SpriteCacheBytes = cache->Used;
            }
            return true;
        }
    }
    const bool window=eligible&&vitaSpriteWindows&&vitaSpriteWindows->Read(path,offset,len,out);
    const bool loaded=window||FilePool::ReadAt(path, offset, len, out, err);
    if (!vitaSpriteSealed && (sample||vitaSpriteLotMode)&&cache&&eligible && loaded && out.size() == len) cache->Insert(path, offset, out);
    if (sample&&cache) sample->SpriteCacheBytes = cache->Used;
    return loaded;
}
#endif

int64_t FilePool::Size(const std::string& path, std::string* err) {
    Slot* s = Acquire(path, err);
    if (s == nullptr) return -1;
    if (s->Size < 0) {
#if defined(__vita__)
        SceIoStat info {};
        if (TimeFileOperation(FileOperation::Size,[&] { return sceIoGetstat(path.c_str(), &info); }) >= 0) s->Size = info.st_size;
#elif defined(_WIN32)
        if (_fseeki64(s->F, 0, SEEK_END) == 0) s->Size = _ftelli64(s->F);
#else
        if (fseeko(s->F, 0, SEEK_END) == 0) s->Size = ftello(s->F);
#endif
        if (s->Size < 0 && err) *err = path + ": could not determine file size";
        s->Pos = -1;
        Stats.Seeks++;
    }
    return s->Size;
}

void FilePool::Close(const std::string& path) {
    if (g_ShutDown) return;
    if (g_ReadAhead) g_ReadAhead->ForgetFile(path);
    for (size_t i = 0; i < g_Slots.size(); i++) if (g_Slots[i].Path == path) { CloseSlot(i); return; }
}

void FilePool::CloseAll() {
    if (g_ShutDown) return;
    if (g_ReadAhead) g_ReadAhead->Clear();
    while (!g_Slots.empty()) CloseSlot(g_Slots.size() - 1);
}

int FilePool::OpenCount() { return g_ShutDown ? 0 : (int)g_Slots.size(); }

bool ReadWholeFile(const std::string& path, std::vector<uint8_t>& out, std::string* err) {
    errno = 0;
    FILE* f = TimeFileOperation(FileOperation::Open, [&] { return std::fopen(path.c_str(), "rb"); });
    FilePool::Stats.Opens++;
    if (f == nullptr && st::RetryAfterReleasingFileHandles(errno) && FilePool::OpenCount() > 0) {
        // out of handles: release the pool's and retry once
        FilePool::CloseAll();
        errno = 0;
        f = TimeFileOperation(FileOperation::Open, [&] { return std::fopen(path.c_str(), "rb"); });
        FilePool::Stats.Opens++;
    }
    if (f == nullptr) {
        FilePool::Stats.OpenFailures++;
        if (err) *err = ErrText(path, errno);
        return false;
    }
    NoteFile(path);
    std::setvbuf(f, nullptr, _IONBF, 0); // one big fread: no stdio buffer copy
    const auto len = TimeFileOperation(FileOperation::Size,[&] { return st::FileSizeAndRewind(f, path); });
    if (len < 0 || uint64_t(len) > out.max_size()) {
        if (err) *err = ErrText(path, errno) + " (size unknown)";
        std::fclose(f);
        return false;
    }
    try {
        out.resize((size_t)len);
    } catch (...) {
        std::fclose(f);
        throw std::runtime_error(path + ": out of memory reading " + std::to_string(len) + " bytes");
    }
    size_t rd = len > 0 ? TimeFileOperation(FileOperation::Read, [&] {
        return std::fread(out.data(), 1, (size_t)len, f);
    }) : 0;
    FilePool::Stats.Reads++;
    FilePool::Stats.BytesRead += rd;
    int e = errno;
    std::fclose(f);
    if (rd != (size_t)len) {
        if (err) *err = path + ": short read (" + std::to_string(rd) + " of " + std::to_string(len) + " bytes" + (e ? std::string(", ") + std::strerror(e) : std::string()) + ")";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- directory listings (TS1(sims) hardware pass)

static std::vector<DirEntry> ReadDirectory(const std::string& dir, bool* opened, bool* reusable) {
    if (reusable) *reusable = false;
    std::vector<DirEntry> r;
    if (opened) *opened = false;
#ifdef ST_POOL_DIRENT
    DIR* d = opendir(dir.c_str());
    if (!d) return r;
    if (opened) *opened = true;
    if (reusable) *reusable = true;
    for (;;) {
        if (opened || reusable) errno = 0;
        const auto* e = readdir(d);
        if (!e) {
            if (errno != 0) {
                if (opened) *opened = false;
                if (reusable) *reusable = false;
            }
            break;
        }
        DirEntry de;
        de.Name = e->d_name;
        if (de.Name == "." || de.Name == "..") continue;
        bool known = false;
#if defined(__vita__)
        if (SCE_S_ISDIR(e->d_stat.st_mode)) { de.IsDir = true; known = true; }
        else if (SCE_S_ISREG(e->d_stat.st_mode)) known = true;
#elif defined(DT_DIR) && defined(DT_REG)
        if (e->d_type == DT_DIR) { de.IsDir = true; known = true; }
        else if (e->d_type == DT_REG) known = true;
#endif
        if (!known) {
            // DirEntry cannot distinguish links or unreadable entries from
            // regular files. Let strict consumers enumerate those folders.
            if (reusable) *reusable = false;
            struct stat st;
            de.IsDir = stat((dir + "/" + de.Name).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
        }
        r.push_back(de);
    }
    closedir(d);
    std::sort(r.begin(), r.end(), [](const DirEntry& a, const DirEntry& b) { return a.Name < b.Name; });
#else
    (void)dir;
#endif
    return r;
}

std::vector<DirEntry> ListDirectory(const std::string& dir, bool* opened) {
    return ReadDirectory(dir, opened, nullptr);
}

std::string InstallDirCache::File;
std::string InstallDirCache::Root;
namespace {
struct Listing { std::vector<DirEntry> Entries; bool Exists = false, LiveComplete = false; };
std::map<std::string, Listing> g_DirMemo;      // this run
std::map<std::string, Listing> g_DirPersisted; // dirs.cache
std::unordered_set<std::string> g_DirVerified; // listed live in this run and equal to dirs.cache
bool g_DirLoaded = false, g_DirDirty = false;

std::string Parent(const std::string& p) {
    size_t s = p.find_last_of('/');
    return s == std::string::npos || s == 0 ? std::string() : p.substr(0, s);
}
// dirs.cache: "STDIR1" then per directory "D <path>\t<0|1 exists>" followed by "  <d|f> <name>" lines
void LoadDirCache() {
    if (g_DirLoaded) return;
    g_DirLoaded = true;
    if (InstallDirCache::File.empty()) return;
    std::vector<uint8_t> bytes;
    if (!ReadWholeFile(InstallDirCache::File, bytes)) return;
    std::string text(bytes.begin(), bytes.end());
    size_t pos = text.find('\n');
    if (pos == std::string::npos || text.compare(0, pos, "STDIR1") != 0) return;
    pos++;
    Listing* cur = nullptr;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        if (nl > pos + 2 && text[pos] == 'D' && text[pos + 1] == ' ') {
            size_t tab = text.find('\t', pos);
            if (tab == std::string::npos || tab > nl) { cur = nullptr; }
            else {
                std::string d = text.substr(pos + 2, tab - pos - 2);
                if (!InstallDirCache::Root.empty() && (d.empty() || d[0] != '/') && d.find(':') == std::string::npos)
                    d = d.empty() ? InstallDirCache::Root : InstallDirCache::Root + "/" + d; // relative to the install
                cur = &g_DirPersisted[d];
                cur->Exists = text[tab + 1] == '1';
            }
        } else if (cur && nl > pos + 4 && text[pos] == ' ' && text[pos + 1] == ' ') {
            DirEntry e;
            e.IsDir = text[pos + 2] == 'd';
            e.Name = text.substr(pos + 4, nl - pos - 4);
            cur->Entries.push_back(e);
        }
        pos = nl + 1;
    }
}
} // namespace

std::vector<DirEntry> ListInstallDirectory(const std::string& dirIn, bool live) {
    std::string dir = dirIn;
    while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
    auto m = g_DirMemo.find(dir);
    if (m != g_DirMemo.end()) return m->second.Entries;
    LoadDirCache();
    auto p = g_DirPersisted.find(dir);
    std::string parent = Parent(dir);
    if (!live && p != g_DirPersisted.end() && !parent.empty() && g_DirVerified.count(parent)) {
        g_DirMemo[dir] = p->second; // the parent did not change: trust the remembered listing
        return p->second.Entries;
    }
    Listing l;
    l.Entries = ReadDirectory(dir, &l.Exists, &l.LiveComplete);
    if (p != g_DirPersisted.end() && p->second.Exists == l.Exists && p->second.Entries == l.Entries) g_DirVerified.insert(dir);
    else { g_DirPersisted[dir] = l; g_DirDirty = true; } // new / changed: its children are listed live too
    g_DirMemo[dir] = l;
    return l.Entries;
}

bool VisitLiveInstallDirectory(const std::string& path, const odh::InstallEntryVisitor& visit) {
    const auto it = g_DirMemo.find(path);
    if (it == g_DirMemo.end() || !it->second.LiveComplete) return false;
    for (const auto& entry : it->second.Entries) visit(entry.Name, entry.IsDir);
    return true;
}

static bool InstallLookup(const std::string& path, bool wantDir) {
    std::string parent = Parent(path);
    if (parent.empty()) { struct stat st; return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode) == wantDir; }
    std::string name = path.substr(parent.size() + 1);
    for (auto& e : ListInstallDirectory(parent)) if (e.Name == name) return e.IsDir == wantDir;
    return false;
}
bool InstallFileExists(const std::string& path) { return InstallLookup(path, false); }
bool InstallDirExists(const std::string& path) { return InstallLookup(path, true); }

void InstallDirCache::Save() {
    if (!g_DirDirty || File.empty()) return;
    // a changed listing invalidates what was remembered below it: keep only the listings seen in this run plus the
    // remembered ones whose parent was verified unchanged
    std::map<std::string, Listing> keep;
    for (auto& kv : g_DirPersisted) {
        if (g_DirMemo.count(kv.first)) keep[kv.first] = g_DirMemo[kv.first];
        else if (g_DirVerified.count(Parent(kv.first))) keep[kv.first] = kv.second;
    }
    FILE* f = SafeFile::BeginWrite(File); // FIX(sims) SAVE: the crash-safe writer (was remove + rename)
    if (!f) return;
    std::fprintf(f, "STDIR1\n");
    const std::string& root = InstallDirCache::Root;
    for (auto& kv : keep) {
        std::string d = kv.first;
        if (!root.empty() && d == root) d.clear();
        else if (!root.empty() && d.compare(0, root.size() + 1, root + "/") == 0) d = d.substr(root.size() + 1);
        std::fprintf(f, "D %s\t%d\n", d.c_str(), kv.second.Exists ? 1 : 0);
        for (auto& e : kv.second.Entries) std::fprintf(f, "  %c %s\n", e.IsDir ? 'd' : 'f', e.Name.c_str());
    }
    SafeFile::EndWrite(File, f);
    g_DirDirty = false;
}

void InstallDirCache::Clear() {
    g_DirMemo.clear(); g_DirPersisted.clear(); g_DirVerified.clear();
    g_DirLoaded = false; g_DirDirty = false;
}

}} // namespace FSO::Files
