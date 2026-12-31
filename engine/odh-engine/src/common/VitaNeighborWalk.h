// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstddef>
#include <cstdint>

namespace FSO::Common::VitaNeighborWalk {
// A lot may append neighbors during a tick. Never reuse a position across
// a resize, a new registry, or a nested VM tick. Existing IDs are immutable
// during dispatch. No pointers to individual neighbors are retained.
inline bool Enabled = false;
struct Cursor {
    const void* registry = nullptr;
    const void* storage = nullptr;
    std::size_t count = 0, next = 0;
    int16_t last = 0;

    template<class Entries>
    int16_t Find(const Entries& entries, int16_t current) {
        // All entries preceding the last result failed the previous, weaker
        // threshold. This holds even with duplicate IDs and unordered imports.
        std::size_t i = 0;
        if (next && current == last && registry == &entries &&
            storage == entries.data() && count == entries.size() &&
            entries[next - 1]->NeighbourID == last)
            i = next;
        for (; i < entries.size(); ++i) {
            const auto id = entries[i]->NeighbourID;
            if (id <= current) continue;
            registry = &entries;
            storage = entries.data();
            count = entries.size();
            next = i + 1;
            return last = id;
        }
        next = 0;
        return -1;
    }
};
inline thread_local Cursor* Active = nullptr;
struct Tick {
    Cursor local;
    Cursor* previous = Active;
    Tick() { Active = Enabled ? &local : nullptr; }
    ~Tick() { Active = previous; }
    Tick(const Tick&) = delete;
    Tick& operator=(const Tick&) = delete;
};
}
