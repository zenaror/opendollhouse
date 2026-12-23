/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaPowerProfile.h"
#include <psp2/power.h>
#include <cstdio>

namespace odh::vita {
PowerProfile::PowerProfile(bool enabled,double now) : _enabled(enabled),_budget(now) {
    if (!_enabled) return;
    _initial={scePowerGetArmClockFrequency(),scePowerGetBusClockFrequency(),
        scePowerGetGpuClockFrequency(),scePowerGetGpuXbarClockFrequency()};
    Apply();
}

PowerProfile::~PowerProfile() {
    if (_enabled) Set(_initial,"restore");
}

void PowerProfile::Set(Clocks c,const char* reason) {
    const int arm=c.Arm>0?scePowerSetArmClockFrequency(c.Arm):0;
    const int bus=c.Bus>0?scePowerSetBusClockFrequency(c.Bus):0;
    const int gpu=c.Gpu>0?scePowerSetGpuClockFrequency(c.Gpu):0;
    const int xbar=c.Xbar>0?scePowerSetGpuXbarClockFrequency(c.Xbar):0;
    std::printf("[vita-native-clocks] profile=%s arm=%d bus=%d gpu=%d xbar=%d rc=%d,%d,%d,%d\n",reason,
        scePowerGetArmClockFrequency(),scePowerGetBusClockFrequency(),
        scePowerGetGpuClockFrequency(),scePowerGetGpuXbarClockFrequency(),arm,bus,gpu,xbar);
}

void PowerProfile::Apply() {
    if (!_enabled) return;
    const int level=_budget.Fast()?1:0;
    if (_level==level) return;
    _level=level;
    if (level) Set({444,222,222,166},"fast");
    else Set({333,166,111,111},"normal");
}

void PowerProfile::Loading(double now) {
    if (!_enabled) return;
    _budget.Loading(now);
    Apply();
}

void PowerProfile::Observe(double now,double work,double swap,bool cap30) {
    if (!_enabled) return;
    _budget.Observe(now,work,swap,cap30);
    Apply();
}
}
