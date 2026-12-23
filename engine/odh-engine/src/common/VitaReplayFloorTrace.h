/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <cstdint>
#if defined(__vita__)
namespace FSO::Common::VitaReplayFloorTrace {
inline bool Retain = false, Architecture = false, Partial = false;
inline unsigned Hits = 0, Captures = 0;
}
#endif

namespace FSO::Common::FloorCommandTrace {
struct Sample {
    unsigned Captures = 0, Hits = 0, Invalidations = 0, Rejected = 0;
    std::uint64_t CapturedCommands = 0, ReusedCommands = 0, PeakBytes = 0;
};
inline bool Enabled = false;
inline Sample Current;
}
