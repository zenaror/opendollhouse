/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>

namespace odh::vita {

// A fixed CPU arena, adapted from The Sims Vita's BigBlocks design
// (71035027, engine/apps/viewer/big_blocks.{h,cpp}). Small and large
// requests grow from opposite ends; adjacent free blocks coalesce.
// The caller owns the backing memory for the entire arena lifetime.
class LargeRegion {
public:
    struct Stats {
        size_t capacity = 0;
        size_t used = 0;
        size_t peak = 0;
        size_t largestFree = 0;
        size_t freeBlocks = 0;
    };

    bool Init(void* memory, size_t bytes);
    bool Contains(const void* pointer) const;
    void* Allocate(size_t bytes);
    void Release(void* pointer);
    Stats Snapshot();

private:
    static constexpr uint32_t Grain = 1024;
    static constexpr uint32_t Large = 1024 * 1024;
    static constexpr uint32_t None = UINT32_MAX;
    static constexpr uint32_t FreeBit = 1;
    struct alignas(16) Block {
        uint32_t TaggedSize;
        uint32_t PreviousSize;
        uint32_t NextFree;
        uint32_t PreviousFree;

        uint32_t Size() const { return TaggedSize & ~FreeBit; }
        bool Free() const { return (TaggedSize & FreeBit) != 0; }
    };
    static_assert(sizeof(Block) == 16);

    Block* At(uint32_t offset) const;
    void Make(uint32_t offset, uint32_t size, uint32_t previous, bool free);
    void Link(uint32_t offset);
    void Unlink(uint32_t offset);

    std::byte* _Base = nullptr;
    uint32_t _Capacity = 0;
    uint32_t _FreeHead = None;
    size_t _Used = 0;
    size_t _Peak = 0;
    std::mutex _Mutex;
};

} // namespace odh::vita
