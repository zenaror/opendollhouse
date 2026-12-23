/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaObjectReadAhead.h"
#include "VitaFrameWorker.h"
#include "app/LotSession.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/VMClock.h"
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMTS1Neighbourhood.h"
#include "simantics/entities/VMEntity.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <unordered_map>
#if defined(__vita__)
#include <psp2/io/fcntl.h>
#include <psp2/kernel/threadmgr.h>
#endif

namespace odh::vita {
using FSO::Files::FileReadRange;
using FSO::SimAntics::PortableCreateDecision;
using FSO::SimAntics::Engine::VMStackFrame;
using Clock=std::chrono::steady_clock;
namespace {
constexpr size_t MaxFileBytes=256u*1024;
constexpr size_t BudgetBytes=512u*1024;
constexpr size_t MaxJobs=4;
constexpr uint64_t TimeoutTicks=24;
constexpr auto Timeout=std::chrono::seconds(1);
bool Same(const FileReadRange& a,const FileReadRange& b) {
    return a.Path==b.Path && a.Offset==b.Offset && a.Length==b.Length;
}
bool ReadRaw(const FileReadRange& range,std::vector<uint8_t>& bytes) {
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
}

struct ObjectReadAhead::Impl {
    enum class State { Queued,Reading,Ready,Failed };
    enum class Result { Pending,Ready,Unavailable };
    struct Job {
        FileReadRange Range;
        Clock::time_point Started;
        uint64_t Tick=0,Used=0;
        State Status=State::Queued;
        std::vector<uint8_t> Bytes;
    };
    struct Claim {
        const VMStackFrame* Frame=nullptr;
        int16_t Caller=0;
        uint64_t Tick=0;
        Clock::time_point Started;
    };
    struct Counts {
        uint64_t Submitted=0,Finished=0,Failed=0,Waits=0,Timeouts=0,Hits=0,Bytes=0,RawBytes=0,Rejected=0;
        double ReadMs=0;
    } Stats;
    std::mutex Mutex;
    std::vector<std::shared_ptr<Job>> Jobs;
    std::unordered_map<int16_t,Claim> Claims; // game owner only
    uint64_t UseClock=0;
#if defined(__vita__)
    int MainPriority=sceKernelGetThreadCurrentPriority();
#endif
    FrameWorker Worker{true,false,128*1024};

    void ReadJobs() {
#if defined(__vita__)
        // This service must yield to the interactive/presentation threads.
        if (MainPriority>=0) sceKernelChangeThreadPriority(sceKernelGetThreadId(),MainPriority+1);
#endif
        for (;;) {
            std::shared_ptr<Job> job;
            {
                std::lock_guard<std::mutex> lock(Mutex);
                const auto it=std::find_if(Jobs.begin(),Jobs.end(),[](const auto& item) {
                    return item->Status==State::Queued;
                });
                if (it==Jobs.end()) return;
                job=*it;job->Status=State::Reading;
            }
            const auto started=Clock::now();
            std::vector<uint8_t> bytes;
            bool ok=false;
            try { ok=ReadRaw(job->Range,bytes); }
            catch (const std::bad_alloc&) {}
            const double ms=std::chrono::duration<double,std::milli>(Clock::now()-started).count();
            std::lock_guard<std::mutex> lock(Mutex);
            if (std::find(Jobs.begin(),Jobs.end(),job)==Jobs.end()) continue;
            Stats.ReadMs+=ms;
            if (ok) {
                job->Bytes=std::move(bytes);job->Status=State::Ready;
                ++Stats.Finished;Stats.RawBytes+=job->Bytes.size();
            } else {job->Status=State::Failed;++Stats.Failed;}
        }
    }

    Result Request(const FileReadRange& range,uint64_t tick) {
        Result result=Result::Unavailable;
        {
            std::lock_guard<std::mutex> lock(Mutex);
            auto found=std::find_if(Jobs.begin(),Jobs.end(),[&](const auto& item){return Same(item->Range,range);});
            if (found!=Jobs.end()) {
                auto& job=**found;
                job.Used=++UseClock;
                if (job.Status==State::Ready) return Result::Ready;
                if (job.Status==State::Failed) return Result::Unavailable;
                if (tick-job.Tick>=TimeoutTicks || Clock::now()-job.Started>=Timeout) {
                    ++Stats.Timeouts;return Result::Unavailable;
                }
                result=Result::Pending;
            } else {
                size_t reserved=0;
                for (const auto& item:Jobs) reserved+=item->Range.Length;
                while (Jobs.size()>=MaxJobs || reserved+range.Length>BudgetBytes) {
                    auto victim=Jobs.end();
                    for (auto it=Jobs.begin();it!=Jobs.end();++it)
                        if (((*it)->Status==State::Ready || (*it)->Status==State::Failed) &&
                            (victim==Jobs.end() || (*it)->Used<(*victim)->Used)) victim=it;
                    if (victim==Jobs.end()) return Result::Unavailable;
                    reserved-=(*victim)->Range.Length;
                    Jobs.erase(victim);
                }
                auto job=std::make_shared<Job>();
                job->Range=range;job->Started=Clock::now();job->Tick=tick;job->Used=++UseClock;
                Jobs.push_back(std::move(job));++Stats.Submitted;
                result=Result::Pending;
            }
            ++Stats.Waits;
        }
        // A request racing the worker's empty-queue return will be kicked
        // on the next poll; no caller blocks on the I/O owner.
        if (Worker.Ready()) Worker.Start([this]{ReadJobs();});
        return result;
    }

    PortableCreateDecision BeforeCreate(VMStackFrame& frame,uint32_t guid,int16_t neighbor) {
        auto* vm=frame.VM();
        if (!vm || !vm->Context || !vm->Context->Clock || !frame.Caller)
            return PortableCreateDecision::Proceed;
        // OP42 can name a person by its GUID without the use-neighbor flag.
        // Its birth routine resolves the same neighborhood identity by GUID.
        if (!neighbor) if (auto* provider=FSO::SimAntics::Engine::Utils::VMTS1Neighbourhood::Provider())
            provider->GetNeighborIDForGUID(guid,neighbor);
        const auto tick=static_cast<uint64_t>(vm->Context->Clock->Ticks);
        const int16_t caller=frame.Caller->ObjectID;
        const auto now=Clock::now();
        auto claim=Claims.find(neighbor);
        if (claim!=Claims.end() && claim->second.Frame!=&frame &&
            (tick-claim->second.Tick>=TimeoutTicks || now-claim->second.Started>=Timeout)) {
            Claims.erase(claim);claim=Claims.end();
        }
        if (neighbor && claim!=Claims.end() && claim->second.Frame!=&frame) {
            ++Stats.Rejected;
            return PortableCreateDecision::Reject;
        }
        // A delayed neighbor request can race the normal visitor selection
        // on another tick. As in Marco's reader, reject an identity already
        // present before initiating or resuming an asynchronous creation.
        if (neighbor && FSO::SimAntics::Engine::Utils::VMTS1Neighbourhood::FindAvatarForNeighbor(vm,neighbor)) {
            if (claim!=Claims.end() && claim->second.Frame==&frame) Claims.erase(claim);
            ++Stats.Rejected;
            return PortableCreateDecision::Reject;
        }
        Result result=Result::Unavailable;
        if (auto* content=FSO::Content::Content::Get();content && content->WorldObjects) {
            if (auto range=content->WorldObjects->UnloadedObjectFile(guid,MaxFileBytes))
                result=Request(*range,tick);
        }
        if (result==Result::Pending) {
            if (neighbor && claim==Claims.end()) Claims.emplace(neighbor,Claim{&frame,caller,tick,now});
            return PortableCreateDecision::Pending;
        }
        if (neighbor && claim!=Claims.end() && claim->second.Frame==&frame) Claims.erase(claim);
        return PortableCreateDecision::Proceed;
    }
};

ObjectReadAhead::ObjectReadAhead():P(std::make_shared<Impl>()) {
    if (Available()) FSO::Files::FilePool::SetReadAhead(this);
}
ObjectReadAhead::~ObjectReadAhead() {
    FSO::Files::FilePool::SetReadAhead(nullptr);
    Clear();
}
bool ObjectReadAhead::Available() const {return P->Worker.Available();}

void ObjectReadAhead::Bind(simapp::LotSession& lot) {
    Clear();
    if (!Available() || !lot.VM()) return;
    const std::weak_ptr<Impl> weak=P;
    lot.VM()->PortableCreateReadAhead=[weak](VMStackFrame& frame,uint32_t guid,int16_t neighbor){
        try {
            if (const auto owner=weak.lock()) return owner->BeforeCreate(frame,guid,neighbor);
        } catch (const std::bad_alloc&) {}
        return PortableCreateDecision::Proceed;
    };
}

bool ObjectReadAhead::CopyIfReady(const std::string& path,int64_t offset,void* dst,size_t length) {
    if (offset<0) return false;
    std::lock_guard<std::mutex> lock(P->Mutex);
    for (const auto& job:P->Jobs) {
        if (job->Status!=Impl::State::Ready || job->Range.Path!=path || offset<job->Range.Offset) continue;
        const auto relative=uint64_t(offset-job->Range.Offset);
        if (relative>job->Bytes.size() || length>job->Bytes.size()-relative) continue;
        std::memcpy(dst,job->Bytes.data()+relative,length);
        job->Used=++P->UseClock;
        ++P->Stats.Hits;P->Stats.Bytes+=length;
        return true;
    }
    return false;
}

void ObjectReadAhead::ForgetFile(const std::string& path) {
    std::lock_guard<std::mutex> lock(P->Mutex);
    P->Jobs.erase(std::remove_if(P->Jobs.begin(),P->Jobs.end(),
        [&](const auto& job){return job->Range.Path==path;}),P->Jobs.end());
}

void ObjectReadAhead::Clear() {
    {
        std::lock_guard<std::mutex> lock(P->Mutex);
        P->Jobs.clear();
    }
    if (Available()) {
        try { P->Worker.Wait(); }
        catch (...) { /* outstanding reads are discarded; normal reads still work */ }
    }
    P->Claims.clear();
    const auto& s=P->Stats;
    if (s.Submitted) std::printf(
        "[vita-native-create-read-ahead] submitted=%llu completed=%llu failed=%llu waits=%llu timeouts=%llu hits=%llu bytes=%llu raw_bytes=%llu duplicates=%llu read_ms=%.3f\n",
        static_cast<unsigned long long>(s.Submitted),static_cast<unsigned long long>(s.Finished),
        static_cast<unsigned long long>(s.Failed),static_cast<unsigned long long>(s.Waits),
        static_cast<unsigned long long>(s.Timeouts),static_cast<unsigned long long>(s.Hits),
        static_cast<unsigned long long>(s.Bytes),static_cast<unsigned long long>(s.RawBytes),
        static_cast<unsigned long long>(s.Rejected),s.ReadMs);
    P->Stats={};
}
}
