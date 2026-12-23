/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#if defined(__vita__)
#include "common/VitaLotTrace.h"
namespace FSO::Common::VitaHudTrace {
inline bool Quantize=false;
inline bool FastCopy=false;
inline bool NativeNeedsLayers=false;
struct Sample {
    unsigned Frames=0,NeedsHits=0,NeedsMisses=0;
    uint64_t Top=0,Scene=0,Copy=0,Queue=0,Desktop=0,Panel=0,Labels=0,Portraits=0,Needs=0,Modal=0;
};
inline Sample Current;
using VitaLotTrace::PhaseTimer;
using VitaLotTrace::Now;
using VitaLotTrace::Enabled;
}
#endif
