/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <atomic>
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/threadmgr.h>

namespace odh::vita::scheduling {

inline int PinCurrent(int mask) noexcept {
    return sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(),mask);
}

inline void ConfigureFrameWorker(int mainPriority) noexcept {
    if (mainPriority>=0)
        sceKernelChangeThreadPriority(sceKernelGetThreadId(),mainPriority+1);
    PinCurrent(SCE_KERNEL_CPU_MASK_USER_1);
}

// Only application-owned background work is pinned here. The graphics and
// display driver's threads retain the scheduling policy of their libraries.
inline std::atomic<int> AudioAffinityResult{-1},AudioAffinity{0},AudioCpu{-1},AudioPriority{-1};

inline void ObserveAudioThread() noexcept {
    SceKernelThreadInfo info{};
    info.size=sizeof info;
    if(sceKernelGetThreadInfo(sceKernelGetThreadId(),&info)>=0) {
        AudioAffinity.store(info.currentCpuAffinityMask,std::memory_order_relaxed);
        AudioCpu.store(info.currentCpuId,std::memory_order_relaxed);
        AudioPriority.store(info.currentPriority,std::memory_order_relaxed);
    }
}

inline void ConfigureAudioThread() noexcept {
    AudioAffinityResult.store(PinCurrent(SCE_KERNEL_CPU_MASK_USER_2),std::memory_order_relaxed);
    ObserveAudioThread();
}

}
