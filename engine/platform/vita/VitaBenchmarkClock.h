/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. See https://mozilla.org/MPL/2.0/. */
#pragma once

#include "simantics/VMClock.h"
#include <vector>

namespace odh::vita {

inline bool SetBenchmarkAuthoredClock(FSO::SimAntics::VMClock& clock,
                                     const std::vector<int16_t>& globals) {
    if (globals.size()<7 || globals[0]<0 || globals[0]>=24 ||
        globals[5]<0 || globals[5]>=60 || globals[6]<0 || globals[6]>=60 ||
        clock.TicksPerMinute!=30)
        return false;

    clock.Hours=globals[0];
    clock.Minutes=globals[5];
    // Use the reference viewer's 30-tick, two-second clock granularity.
    clock.SetSeconds(globals[6],false);
    return true;
}

} // namespace odh::vita
