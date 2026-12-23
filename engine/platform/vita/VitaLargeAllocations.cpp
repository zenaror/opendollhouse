/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaLargeAllocations.h"
#include "VitaLargeRegion.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <malloc.h>
#include <psp2/kernel/sysmem.h>

namespace {
constexpr size_t ArenaBytes = 40u * 1024u * 1024u;
constexpr size_t Threshold = 16u * 1024u;
constexpr size_t RegionReserveBytes = 4u * 1024u * 1024u;
constexpr size_t HeapReserveBytes = 2u * 1024u * 1024u;

struct AllocationState {
    odh::vita::LargeRegion Arena;
    std::atomic<void*> RegionReserve{nullptr};
    std::atomic<void*> HeapReserve{nullptr};
    std::atomic<uint64_t> Spills{0};
    std::atomic<uint64_t> SpillBytes{0};
    std::atomic<uint32_t> ReserveReleases{0};
    std::atomic<uint32_t> Failures{0};
    std::atomic<size_t> LastRequest{0};
};

// No destruction of the arena/mutex while static C++ objects can still
// release their storage. The Vita releases the memory block at process exit.
alignas(AllocationState) std::byte StateStorage[sizeof(AllocationState)];
std::atomic<AllocationState*> Active{nullptr};

void* Allocate(size_t bytes, void* (*fallback)(size_t)) {
    auto* state = Active.load(std::memory_order_acquire);
    if (!state) return fallback(bytes);
    if (bytes >= Threshold) {
        if (void* result = state->Arena.Allocate(bytes)) return result;
        state->LastRequest.store(bytes, std::memory_order_relaxed);
        if (void* reserve = state->RegionReserve.exchange(nullptr)) {
            state->Arena.Release(reserve);
            ++state->ReserveReleases;
            if (void* result = state->Arena.Allocate(bytes)) return result;
        }
        ++state->Spills;
        state->SpillBytes.fetch_add(bytes, std::memory_order_relaxed);
    }
    try {
        return fallback(bytes);
    } catch (const std::bad_alloc&) {
        state->LastRequest.store(bytes, std::memory_order_relaxed);
        if (void* reserve = state->HeapReserve.exchange(nullptr)) {
            std::free(reserve);
            ++state->ReserveReleases;
            try { return fallback(bytes); }
            catch (const std::bad_alloc&) { ++state->Failures; throw; }
        }
        ++state->Failures;
        throw;
    }
}

bool Release(void* pointer) {
    auto* state = Active.load(std::memory_order_acquire);
    if (!state || !state->Arena.Contains(pointer)) return false;
    state->Arena.Release(pointer);
    return true;
}
} // namespace

namespace odh::vita {

bool EnableLargeAllocations() {
    if (Active.load(std::memory_order_acquire)) return true;
    const SceUID memory = sceKernelAllocMemBlock("odh_large_cpu", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,
        ArenaBytes, nullptr);
    if (memory < 0) {
        std::printf("[vita-native-large-region] initialized=0 alloc_error=0x%08x\n", unsigned(memory));
        return false;
    }
    void* base = nullptr;
    const int result = sceKernelGetMemBlockBase(memory, &base);
    if (result < 0 || !base) {
        sceKernelFreeMemBlock(memory);
        std::printf("[vita-native-large-region] initialized=0 base_error=0x%08x\n", unsigned(result));
        return false;
    }
    auto* state = new (StateStorage) AllocationState;
    if (!state->Arena.Init(base, ArenaBytes)) {
        state->~AllocationState();
        sceKernelFreeMemBlock(memory);
        return false;
    }
    state->RegionReserve.store(state->Arena.Allocate(RegionReserveBytes));
    state->HeapReserve.store(std::malloc(HeapReserveBytes));
    Active.store(state, std::memory_order_release);
    std::printf("[vita-native-large-region] initialized=1 bytes=%lu threshold=%lu\n",
        static_cast<unsigned long>(ArenaBytes), static_cast<unsigned long>(Threshold));
    return true;
}

bool LargeAllocationsEnabled() { return Active.load(std::memory_order_acquire) != nullptr; }

void ReportLargeAllocations(double nowMs) {
    auto* state = Active.load(std::memory_order_acquire);
    if (!state) return;
    auto stats = state->Arena.Snapshot();
    // Replenishing the emergency pieces is attempted only by the presenter;
    // the allocation paths may concurrently relinquish them again.
    if (!state->RegionReserve.load() && stats.largestFree >= 2 * RegionReserveBytes) {
        state->RegionReserve.store(state->Arena.Allocate(RegionReserveBytes));
        stats = state->Arena.Snapshot();
    }
    if (!state->HeapReserve.load()) {
        const auto heap = mallinfo();
        constexpr size_t sdkHeap = 128u * 1024u * 1024u;
        const size_t arena = static_cast<size_t>(heap.arena);
        const size_t uncommitted = arena < sdkHeap ? sdkHeap - arena : 0;
        if (uncommitted + static_cast<size_t>(heap.keepcost) >= 3 * HeapReserveBytes)
            state->HeapReserve.store(std::malloc(HeapReserveBytes));
    }
    std::printf("[vita-native-large-region] at_ms=%.3f capacity=%lu used=%lu peak=%lu largest_free=%lu "
        "free_blocks=%lu spills=%llu spill_bytes=%llu released_reserves=%u failures=%u last_request=%lu "
        "region_reserve=%d heap_reserve=%d\n", nowMs,
        static_cast<unsigned long>(stats.capacity), static_cast<unsigned long>(stats.used),
        static_cast<unsigned long>(stats.peak), static_cast<unsigned long>(stats.largestFree),
        static_cast<unsigned long>(stats.freeBlocks), static_cast<unsigned long long>(state->Spills.load()),
        static_cast<unsigned long long>(state->SpillBytes.load()), unsigned(state->ReserveReleases.load()),
        unsigned(state->Failures.load()), static_cast<unsigned long>(state->LastRequest.load()),
        state->RegionReserve.load() != nullptr, state->HeapReserve.load() != nullptr);
}

} // namespace odh::vita

// The existing newlib/libstdc++ implementations remain the fallback and the
// exact path used when the Vita marker is absent. Wrap both scalar and array
// forms and the corresponding sized/nothrow deletes. Over-aligned allocation
// remains with libstdc++, since this arena guarantees 16-byte alignment.
extern "C" {
void* __real__Znwj(size_t);
void* __real__Znaj(size_t);
void* __real__ZnwjRKSt9nothrow_t(size_t, const std::nothrow_t&) noexcept;
void* __real__ZnajRKSt9nothrow_t(size_t, const std::nothrow_t&) noexcept;
void __real__ZdlPv(void*) noexcept;
void __real__ZdaPv(void*) noexcept;
void __real__ZdlPvj(void*, size_t) noexcept;
void __real__ZdaPvj(void*, size_t) noexcept;
void __real__ZdlPvRKSt9nothrow_t(void*, const std::nothrow_t&) noexcept;
void __real__ZdaPvRKSt9nothrow_t(void*, const std::nothrow_t&) noexcept;

void* __wrap__Znwj(size_t bytes) { return Allocate(bytes, __real__Znwj); }
void* __wrap__Znaj(size_t bytes) {
    if (!odh::vita::LargeAllocationsEnabled()) return __real__Znaj(bytes);
    return Allocate(bytes, __real__Znwj);
}
void* __wrap__ZnwjRKSt9nothrow_t(size_t bytes, const std::nothrow_t& tag) noexcept {
    if (!odh::vita::LargeAllocationsEnabled()) return __real__ZnwjRKSt9nothrow_t(bytes, tag);
    try { return Allocate(bytes, __real__Znwj); }
    catch (...) { return nullptr; }
}
void* __wrap__ZnajRKSt9nothrow_t(size_t bytes, const std::nothrow_t& tag) noexcept {
    if (!odh::vita::LargeAllocationsEnabled()) return __real__ZnajRKSt9nothrow_t(bytes, tag);
    try { return Allocate(bytes, __real__Znwj); }
    catch (...) { return nullptr; }
}
void __wrap__ZdlPv(void* pointer) noexcept { if (!Release(pointer)) __real__ZdlPv(pointer); }
void __wrap__ZdaPv(void* pointer) noexcept { if (!Release(pointer)) __real__ZdaPv(pointer); }
void __wrap__ZdlPvj(void* pointer, size_t bytes) noexcept { if (!Release(pointer)) __real__ZdlPvj(pointer, bytes); }
void __wrap__ZdaPvj(void* pointer, size_t bytes) noexcept { if (!Release(pointer)) __real__ZdaPvj(pointer, bytes); }
void __wrap__ZdlPvRKSt9nothrow_t(void* pointer, const std::nothrow_t& tag) noexcept {
    if (!Release(pointer)) __real__ZdlPvRKSt9nothrow_t(pointer, tag);
}
void __wrap__ZdaPvRKSt9nothrow_t(void* pointer, const std::nothrow_t& tag) noexcept {
    if (!Release(pointer)) __real__ZdaPvRKSt9nothrow_t(pointer, tag);
}
} // extern "C"
