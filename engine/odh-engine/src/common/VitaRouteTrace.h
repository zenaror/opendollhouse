/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#if defined(__vita__)
#include "common/VitaLotTrace.h"

namespace FSO::Common::VitaRouteTrace {
inline bool Enabled=false;
struct Sample {
    unsigned Queries=0, GraphRuns=0;
    uint64_t Weights=0, Regions=0, Nodes=0, Growth=0, SearchSteps=0, RefineSteps=0;
    uint64_t Scene=0, Obstacles=0, Build=0, Begin=0, Search=0, Refine=0;
};
inline Sample Current;
class Timer {
public:
    explicit Timer(uint64_t& elapsed):elapsed_(elapsed),start_(Enabled?VitaLotTrace::Now():0){}
    ~Timer(){if(Enabled)elapsed_+=VitaLotTrace::Now()-start_;}
    Timer(const Timer&)=delete;
    Timer& operator=(const Timer&)=delete;
private:
    uint64_t& elapsed_,start_;
};
}
#endif
