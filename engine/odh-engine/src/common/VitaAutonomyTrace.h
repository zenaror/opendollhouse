/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#if defined(__vita__)
#include <atomic>
#include <cstdint>
#include <psp2/kernel/processmgr.h>

namespace FSO::Common::VitaAutonomyTrace {

inline bool Enabled = false;
struct Sample {
    std::uint32_t Calls = 0, TotalUs = 0, Candidates = 0, Checks = 0, CheckUs = 0;
};
inline std::atomic<std::uint32_t> Calls{0}, TotalUs{0}, Candidates{0}, Checks{0}, CheckUs{0};
inline thread_local bool Active = false;

inline Sample Snapshot() {
    return {Calls.load(std::memory_order_relaxed), TotalUs.load(std::memory_order_relaxed),
        Candidates.load(std::memory_order_relaxed), Checks.load(std::memory_order_relaxed),
        CheckUs.load(std::memory_order_relaxed)};
}

// Only the owning invocation accumulates nested check-tree work. Counters
// are published once when it returns, and the host snapshots them after a state.
class Scope {
public:
    Scope() : _Active(Enabled && !Active) {
        if (_Active) { Active = true; _Start = sceKernelGetProcessTimeWide(); }
    }
    ~Scope() {
        if (!_Active) return;
        Calls.fetch_add(1, std::memory_order_relaxed);
        TotalUs.fetch_add(std::uint32_t(sceKernelGetProcessTimeWide() - _Start), std::memory_order_relaxed);
        Candidates.fetch_add(_Candidates, std::memory_order_relaxed);
        Checks.fetch_add(_Checks, std::memory_order_relaxed);
        CheckUs.fetch_add(_CheckUs, std::memory_order_relaxed);
        Active = false;
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    void Candidate() { if (_Active) ++_Candidates; }
    std::uint64_t BeginCheck() const { return _Active ? sceKernelGetProcessTimeWide() : 0; }
    void EndCheck(std::uint64_t start) {
        if (!_Active) return;
        ++_Checks;
        _CheckUs += std::uint32_t(sceKernelGetProcessTimeWide() - start);
    }
private:
    bool _Active;
    std::uint64_t _Start = 0;
    std::uint32_t _Candidates = 0, _Checks = 0, _CheckUs = 0;
};

}
#endif
