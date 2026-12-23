/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <cstdint>

namespace FSO::Common::TS1ModelPosePolicy {
// Reuse only an already evaluated, identical model pose. Position is still
// interpolated each visual pass and event/model updates retain their cadence.
inline bool Enabled = false;
inline bool Verify = false;
struct Stats {
    uint64_t Reused = 0, Evaluated = 0, Verified = 0;
    uint64_t OffscreenChannels = 0, OffscreenPalettes = 0, OffscreenOnDemand = 0;
};
inline Stats Counters;
}
