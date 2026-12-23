/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaLargeRegion.h"

#include <algorithm>
#include <cassert>
#include <new>

namespace odh::vita {

bool LargeRegion::Init(void* memory, size_t bytes) {
    if (_Base || !memory || bytes < Grain || bytes > UINT32_MAX) return false;
    const auto address = reinterpret_cast<uintptr_t>(memory);
    const size_t padding = (16 - address % 16) % 16;
    bytes -= padding;
    const size_t capacity = bytes - bytes % Grain;
    if (capacity < Grain) return false;
    _Base = static_cast<std::byte*>(memory) + padding;
    _Capacity = static_cast<uint32_t>(capacity);
    Make(0, _Capacity, 0, true);
    Link(0);
    return true;
}

bool LargeRegion::Contains(const void* pointer) const {
    if (!_Base || !pointer) return false;
    const auto address = reinterpret_cast<uintptr_t>(pointer);
    const auto base = reinterpret_cast<uintptr_t>(_Base);
    return address >= base && address - base < _Capacity;
}

LargeRegion::Block* LargeRegion::At(uint32_t offset) const {
    return reinterpret_cast<Block*>(_Base + offset);
}

void LargeRegion::Make(uint32_t offset, uint32_t size, uint32_t previous, bool free) {
    new (_Base + offset) Block{size | (free ? FreeBit : 0), previous, None, None};
}

void LargeRegion::Link(uint32_t offset) {
    auto* block = At(offset);
    block->NextFree = _FreeHead;
    block->PreviousFree = None;
    if (_FreeHead != None) At(_FreeHead)->PreviousFree = offset;
    _FreeHead = offset;
}

void LargeRegion::Unlink(uint32_t offset) {
    const auto* block = At(offset);
    if (block->PreviousFree == None) _FreeHead = block->NextFree;
    else At(block->PreviousFree)->NextFree = block->NextFree;
    if (block->NextFree != None) At(block->NextFree)->PreviousFree = block->PreviousFree;
}

void* LargeRegion::Allocate(size_t bytes) {
    if (!_Base || bytes > _Capacity - sizeof(Block)) return nullptr;
    const auto need = static_cast<uint32_t>((bytes + sizeof(Block) + Grain - 1) / Grain * Grain);
    const bool low = need < Large;
    std::lock_guard<std::mutex> lock(_Mutex);
    uint32_t selected = None;
    for (uint32_t offset = _FreeHead; offset != None; offset = At(offset)->NextFree) {
        if (At(offset)->Size() >= need &&
            (selected == None || (low ? offset < selected : offset > selected))) selected = offset;
    }
    if (selected == None) return nullptr;

    const uint32_t originalSize = At(selected)->Size();
    const uint32_t previous = At(selected)->PreviousSize;
    Unlink(selected);
    uint32_t allocated = selected;
    uint32_t allocatedSize = originalSize;
    if (originalSize - need >= Grain) {
        allocatedSize = need;
        const uint32_t remaining = originalSize - need;
        if (low) {
            const uint32_t rest = selected + need;
            Make(selected, need, previous, false);
            Make(rest, remaining, need, true);
            Link(rest);
            if (rest + remaining < _Capacity) At(rest + remaining)->PreviousSize = remaining;
        } else {
            allocated = selected + remaining;
            Make(selected, remaining, previous, true);
            Make(allocated, need, remaining, false);
            Link(selected);
            if (allocated + need < _Capacity) At(allocated + need)->PreviousSize = need;
        }
    } else {
        Make(selected, originalSize, previous, false);
    }
    _Used += allocatedSize;
    _Peak = std::max(_Peak, _Used);
    return At(allocated) + 1;
}

void LargeRegion::Release(void* pointer) {
    assert(Contains(pointer));
    const auto offset = static_cast<uint32_t>(static_cast<std::byte*>(pointer) - _Base - sizeof(Block));
    std::lock_guard<std::mutex> lock(_Mutex);
    auto* block = At(offset);
    assert(!block->Free() && block->Size() >= Grain && offset + block->Size() <= _Capacity);
    const uint32_t released = block->Size();
    _Used -= released;

    uint32_t first = offset;
    uint32_t combined = released;
    uint32_t previous = block->PreviousSize;
    const uint32_t next = offset + released;
    if (next < _Capacity && At(next)->Free()) {
        combined += At(next)->Size();
        Unlink(next);
    }
    if (previous && At(offset - previous)->Free()) {
        first = offset - previous;
        combined += previous;
        previous = At(first)->PreviousSize;
        Unlink(first);
    }
    Make(first, combined, previous, true);
    if (first + combined < _Capacity) At(first + combined)->PreviousSize = combined;
    Link(first);
}

LargeRegion::Stats LargeRegion::Snapshot() {
    std::lock_guard<std::mutex> lock(_Mutex);
    Stats stats{_Capacity, _Used, _Peak, 0, 0};
    for (uint32_t offset = _FreeHead; offset != None; offset = At(offset)->NextFree) {
        stats.largestFree = std::max(stats.largestFree, size_t(At(offset)->Size()));
        ++stats.freeBlocks;
    }
    return stats;
}

} // namespace odh::vita
