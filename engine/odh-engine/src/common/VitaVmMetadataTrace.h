/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#if defined(__vita__)
#include <array>
#include <cstdint>
#include <cstddef>
#include <cerrno>
#include <type_traits>
#include <optional>
#include <psp2/kernel/processmgr.h>
namespace FSO::Common::VitaVmMetadataTrace {
inline bool Enabled=false,IndexedDefinitions=false,AvatarRoster=false,WarmArchivedDefinitions=false;
struct RosterRead {
    std::uint64_t IndexedCalls=0, LegacyCalls=0, IndexedCandidates=0, LegacyCandidates=0;
};
inline RosterRead Roster;
struct DefinitionRead {
    std::uint64_t Calls=0,Hits=0,Misses=0,Total=0,HitTime=0,MissTime=0,Max=0;
};
inline DefinitionRead Definitions;

// Independent per-frame ledger. Unlike the window counters, these values
// survive a periodic report (or a loading presentation) in the middle of Frame.
inline bool StudioEnabled=false, FrameActive=false, DefinitionSitesEnabled=false;
struct NeighborLookupRead {
    std::uint64_t Calls=0,Invalid=0,RosterCalls=0,FullCalls=0;
    std::uint64_t RosterCandidates=0,FullCandidates=0,Visited=0,Hits=0,Total=0;
};
struct DefinitionIORead {
    std::uint64_t Opens=0,Reads=0,Seeks=0,Sizes=0,Bytes=0;
    std::uint64_t OpenTime=0,ReadTime=0,SeekTime=0,SizeTime=0;
};
struct StudioFrameRead {
    NeighborLookupRead Neighbor;
    DefinitionRead Definitions;
    DefinitionIORead IO;
};
inline StudioFrameRead StudioFrame;
struct DefinitionSite {
    std::uint32_t Guid=0;
    std::int16_t Field=0;
    int Source=-1, FarIndex=-1;
    bool Person=false, Indexed=false, Shadowed=false;
    std::uint64_t Total=0;
    DefinitionIORead IO;
};
// Keep the bounded diagnostic separate from StudioFrame: the common frame
// ledger need not copy or clear a table when the diagnostic is disabled.
inline std::array<DefinitionSite,64> DefinitionSites{};
inline std::size_t DefinitionSiteCount=0, DefinitionSiteOverflow=0;
inline void ResetDefinitionSites() {
    DefinitionSiteCount=0;
    DefinitionSiteOverflow=0;
}
inline thread_local DefinitionIORead* DefinitionIO=nullptr;
enum class FileOperation { Open, Read, Seek, Size };
template<typename Result>
void RecordDefinitionIO(DefinitionIORead& sample,FileOperation kind,Result result,std::uint64_t elapsed) {
    switch(kind) {
        case FileOperation::Open: ++sample.Opens; sample.OpenTime+=elapsed; break;
        case FileOperation::Read:
            ++sample.Reads; sample.ReadTime+=elapsed;
            if constexpr (std::is_integral_v<Result>)
                if(result>0)sample.Bytes+=static_cast<std::uint64_t>(result);
            break;
        case FileOperation::Seek: ++sample.Seeks; sample.SeekTime+=elapsed; break;
        case FileOperation::Size: ++sample.Sizes; sample.SizeTime+=elapsed; break;
    }
}
template<typename Operation>
auto TimeDefinitionIO(FileOperation kind,Operation operation) {
    if(auto* sample=DefinitionIO) {
        const auto start=sceKernelGetProcessTimeWide();
        auto result=operation();
        const int savedError=errno;
        RecordDefinitionIO(*sample,kind,result,sceKernelGetProcessTimeWide()-start);
        errno=savedError;
        return result;
    }
    return operation();
}


class NeighborLookupScope {
public:
    NeighborLookupScope():active_(FrameActive),start_(active_?sceKernelGetProcessTimeWide():0){}
    void Candidates(bool roster,std::size_t count) {
        if(!active_)return;
        if(roster){++StudioFrame.Neighbor.RosterCalls;StudioFrame.Neighbor.RosterCandidates+=count;}
        else {++StudioFrame.Neighbor.FullCalls;StudioFrame.Neighbor.FullCandidates+=count;}
    }
    void Invalid(){if(active_)++StudioFrame.Neighbor.Invalid;}
    void Visit(){if(active_)++StudioFrame.Neighbor.Visited;}
    void Hit(){if(active_)++StudioFrame.Neighbor.Hits;}
    ~NeighborLookupScope(){
        if(active_){++StudioFrame.Neighbor.Calls;StudioFrame.Neighbor.Total+=sceKernelGetProcessTimeWide()-start_;}
    }
private:
    bool active_;
    std::uint64_t start_;
};

class DefinitionScope {
public:
    DefinitionScope():window_(Enabled),frame_(FrameActive),
        start_(window_||frame_?sceKernelGetProcessTimeWide():0),previous_(DefinitionIO){
        if(frame_)DefinitionIO=&StudioFrame.IO;
    }
    void Hit(){hit_=true;}
    void TrackSite(std::uint32_t guid, std::int16_t field, int source, int farIndex,
                   bool person, bool indexed, bool shadowed) {
        tracked_.emplace(TrackedSite{
            {guid,field,source,farIndex,person,indexed,shadowed,0,{}},StudioFrame.IO});
    }
    ~DefinitionScope(){
        if(frame_)DefinitionIO=previous_;
        if(!window_&&!frame_)return;
        const auto elapsed=sceKernelGetProcessTimeWide()-start_;
        auto record=[&](DefinitionRead& sample){
            ++sample.Calls;sample.Total+=elapsed;
            if(elapsed>sample.Max)sample.Max=elapsed;
            if(hit_){++sample.Hits;sample.HitTime+=elapsed;}
            else {++sample.Misses;sample.MissTime+=elapsed;}
        };
        if(window_)record(Definitions);
        if(frame_)record(StudioFrame.Definitions);
        if(tracked_) {
            auto& site=tracked_->Site;
            const auto& before=tracked_->Before;
            const auto& after=StudioFrame.IO;
            site.IO={after.Opens-before.Opens,after.Reads-before.Reads,
                     after.Seeks-before.Seeks,after.Sizes-before.Sizes,
                     after.Bytes-before.Bytes,after.OpenTime-before.OpenTime,
                     after.ReadTime-before.ReadTime,after.SeekTime-before.SeekTime,
                     after.SizeTime-before.SizeTime};
            if(site.IO.Opens||site.IO.Reads||site.IO.Seeks||site.IO.Sizes) {
                site.Total=elapsed;
                if(DefinitionSiteCount<DefinitionSites.size())
                    DefinitionSites[DefinitionSiteCount++]=site;
                else ++DefinitionSiteOverflow;
            }
        }
    }
private:
    struct TrackedSite { DefinitionSite Site; DefinitionIORead Before; };
    bool window_,frame_,hit_=false;
    std::uint64_t start_;
    DefinitionIORead* previous_;
    std::optional<TrackedSite> tracked_;
};
struct ExpressionSite {
    std::uint64_t Calls=0,Total=0,Max=0;
    unsigned CodeOwner=0,Routine=0,Instruction=0,Operator=0,LhsOwner=0,RhsOwner=0;
    int LhsData=0,RhsData=0;
    bool Matches(unsigned owner,unsigned routine,unsigned instruction,unsigned op,unsigned lhs,int ld,unsigned rhs,int rd) const {
        return CodeOwner==owner&&Routine==routine&&Instruction==instruction&&Operator==op&&LhsOwner==lhs&&LhsData==ld&&RhsOwner==rhs&&RhsData==rd;
    }
};
inline std::array<ExpressionSite,64> SlowExpressions{};
inline std::uint64_t ExpressionOverflowCalls=0,ExpressionOverflowTime=0;
inline thread_local bool ExpressionActive=false;
class ExpressionScope {
public:
    ExpressionScope(unsigned owner,unsigned routine,unsigned ip,unsigned op,unsigned lhs,int ld,unsigned rhs,int rd)
        :active_(Enabled&&!ExpressionActive),site_{0,0,0,owner,routine,ip,op,lhs,rhs,ld,rd}{
        if(active_){ ExpressionActive=true;start_=sceKernelGetProcessTimeWide(); }
    }
    ~ExpressionScope(){
        if(!active_)return;
        const auto elapsed=sceKernelGetProcessTimeWide()-start_;
        ExpressionActive=false;
        if(elapsed<500)return;
        for(auto& slot:SlowExpressions){
            if(!slot.Calls){slot=site_;}
            else if(!slot.Matches(site_.CodeOwner,site_.Routine,site_.Instruction,site_.Operator,site_.LhsOwner,site_.LhsData,site_.RhsOwner,site_.RhsData))continue;
            ++slot.Calls;slot.Total+=elapsed;if(elapsed>slot.Max)slot.Max=elapsed;return;
        }
        ++ExpressionOverflowCalls;ExpressionOverflowTime+=elapsed;
    }
private:
    bool active_;
    ExpressionSite site_;
    std::uint64_t start_=0;
};
}
#endif
