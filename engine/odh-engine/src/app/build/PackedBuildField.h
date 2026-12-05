// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <vector>
#include <zlib.h>

namespace simapp {

// Cold architecture deltas contain only values. VM callbacks and owning
// objects stay resident for the entire lifetime of their undo entry.
struct PackedBuildField {
    size_t Index, Count;
    std::vector<uint8_t> Bytes;

    template<class T>
    static void Pack(size_t index, std::vector<T>& values, std::vector<PackedBuildField>& packed) {
        static_assert(std::is_trivially_copyable_v<T>);
        const size_t size = values.size() * sizeof(T);
        if (size < 512 || size > std::numeric_limits<uLong>::max()) return;
        try {
            // Keep the original when deflate cannot save at least half.
            uLongf capacity = size / 2;
            std::vector<uint8_t> scratch(capacity);
            if (compress2(scratch.data(), &capacity, reinterpret_cast<const Bytef*>(values.data()),
                          size, Z_BEST_SPEED) != Z_OK) return;
            packed.push_back({index, values.size(), {scratch.begin(), scratch.begin() + capacity}});
            std::vector<T>().swap(values);
        } catch (const std::bad_alloc&) {
            // Packing is optional. The original delta is still complete.
        }
    }

    template<class T>
    void Restore(std::vector<T>& values) const {
        static_assert(std::is_trivially_copyable_v<T>);
        std::vector<T> restored(Count);
        uLongf size = Count * sizeof(T);
        if (uncompress(reinterpret_cast<Bytef*>(restored.data()), &size, Bytes.data(), Bytes.size()) != Z_OK ||
            size != Count * sizeof(T)) throw std::runtime_error("Invalid compressed build history");
        values.swap(restored);
    }
};

}
