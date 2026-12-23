/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaLargeRegion.h"

#include <array>
#include <cstdint>
#include <functional>
#include <iostream>
#include <random>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
void Check(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

void TestConcurrent(odh::vita::LargeRegion& region, unsigned seed) {
    struct Allocation { uint8_t* address; size_t bytes; uint8_t value; };
    std::mt19937 random(seed);
    std::vector<Allocation> live;
    const auto release = [&](size_t index) {
        const auto block = live[index];
        for (size_t offset = 0; offset < block.bytes; offset += 4096)
            Check(block.address[offset] == block.value, "overlapping arena allocations");
        Check(block.address[block.bytes - 1] == block.value, "damaged arena allocation end");
        region.Release(block.address);
        live[index] = live.back();
        live.pop_back();
    };
    for (unsigned step = 0; step < 2000; ++step) {
        if (!live.empty() && (live.size() == 24 || random() % 3 == 0)) {
            release(random() % live.size());
            continue;
        }
        const size_t bytes = 16 * 1024 + random() % (2 * 1024 * 1024);
        auto* address = static_cast<uint8_t*>(region.Allocate(bytes));
        if (!address) {
            if (!live.empty()) release(random() % live.size());
            continue;
        }
        Check(reinterpret_cast<uintptr_t>(address) % 16 == 0, "incorrect arena alignment");
        const auto value = static_cast<uint8_t>(seed + step);
        for (size_t offset = 0; offset < bytes; offset += 4096) address[offset] = value;
        address[bytes - 1] = value;
        live.push_back({address, bytes, value});
    }
    while (!live.empty()) release(live.size() - 1);
}
}

int main() {
    try {
        constexpr size_t MiB = 1024 * 1024;
        std::vector<std::byte> memory(40 * MiB + 16);
        odh::vita::LargeRegion region;
        Check(region.Init(memory.data() + 1, 40 * MiB), "arena initialization failed");
        const auto initial = region.Snapshot();
        Check(initial.capacity == initial.largestFree && initial.freeBlocks == 1, "invalid empty arena");
        Check(!region.Init(memory.data(), 40 * MiB), "arena can be initialized twice");
        Check(!region.Allocate(SIZE_MAX), "oversized request accepted");
        auto* low1 = region.Allocate(32 * 1024);
        auto* high1 = region.Allocate(2 * MiB);
        auto* low2 = region.Allocate(32 * 1024);
        auto* high2 = region.Allocate(2 * MiB);
        Check(low1 && low2 && high1 && high2, "initial arena allocations failed");
        Check(reinterpret_cast<uintptr_t>(low1) < reinterpret_cast<uintptr_t>(low2) &&
            reinterpret_cast<uintptr_t>(low2) < reinterpret_cast<uintptr_t>(high2) &&
            reinterpret_cast<uintptr_t>(high2) < reinterpret_cast<uintptr_t>(high1), "arena ends overlap");
        region.Release(low2); region.Release(high1); region.Release(low1); region.Release(high2);
        Check(region.Snapshot().largestFree == initial.capacity, "free neighbors did not coalesce");

        std::array<std::thread,4> workers;
        for (unsigned index = 0; index < workers.size(); ++index)
            workers[index] = std::thread(TestConcurrent, std::ref(region), 19 + 37 * index);
        for (auto& worker : workers) worker.join();
        const auto final = region.Snapshot();
        Check(final.used == 0 && final.freeBlocks == 1 && final.largestFree == initial.capacity,
            "arena leaked or fragmented after all owners released");
        auto* complete = region.Allocate(initial.capacity - 16);
        Check(complete != nullptr && region.Snapshot().used == initial.capacity, "full arena allocation failed");
        Check(!region.Allocate(1), "arena allocated over capacity");
        region.Release(complete);
        Check(region.Snapshot().largestFree == initial.capacity, "full arena did not recover");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
