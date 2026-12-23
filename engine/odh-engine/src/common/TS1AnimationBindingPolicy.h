/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <cstdint>

namespace FSO::Common::TS1AnimationBindingPolicy {
// Opt-in portable pose sampling reuses the VM's existing animation event
// bindings. Set these before starting the game; only its exclusive owner
// updates the counters. Host verification checks each binding independently.
inline bool Enabled = false;
inline bool Verify = false;
struct Stats {
    uint64_t BoundPoses = 0, BoundMotions = 0, FallbackPoses = 0;
};
inline Stats Counters;
}
