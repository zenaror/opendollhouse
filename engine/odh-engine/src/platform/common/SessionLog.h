/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include "files/SafeFile.h"

namespace odh::console {

// All producers, including stdio flushes, end here while the game runs.
// The bounded ring keeps the end of a long session and reports lost bytes.
class SessionLog {
public:
    void Append(const char* bytes, size_t count) {
        if (Locked.test_and_set(std::memory_order_acquire)) {
            Skipped.fetch_add(count, std::memory_order_relaxed);
            return;
        }
        if (!Frozen) {
            if (count > Data.size()) {
                Overwritten += count - Data.size();
                bytes += count - Data.size();
                count = Data.size();
            }
            const size_t first = std::min(count, Data.size() - Next);
            std::memcpy(Data.data() + Next, bytes, first);
            std::memcpy(Data.data(), bytes + first, count - first);
            Overwritten += Used + count - std::min(Data.size(), Used + count);
            Used = std::min(Data.size(), Used + count);
            Next = (Next + count) % Data.size();
        }
        Locked.clear(std::memory_order_release);
    }

    // Call after the application and every game I/O producer have stopped.
    bool Export(const std::string& path, std::string* error) {
        while (Locked.test_and_set(std::memory_order_acquire)) {}
        Frozen = true;
        Locked.clear(std::memory_order_release);
        FILE* file = FSO::Files::SafeFile::BeginWrite(path, error);
        if (!file) return false;
        const size_t begin = (Next + Data.size() - Used) % Data.size();
        const size_t first = std::min(Used, Data.size() - begin);
        const auto dropped = Overwritten + Skipped.load(std::memory_order_relaxed);
        const bool ok = std::fprintf(file, "[session-log] deferred=1 retained_bytes=%lu discarded_bytes=%llu\n",
            static_cast<unsigned long>(Used), static_cast<unsigned long long>(dropped)) > 0 &&
            std::fwrite(Data.data() + begin, 1, first, file) == first &&
            std::fwrite(Data.data(), 1, Used - first, file) == Used - first;
        return FSO::Files::SafeFile::EndWrite(path, file, error, ok);
    }

private:
#ifdef __3DS__
    std::array<char, 32 * 1024> Data{};
#else
    std::array<char, 64 * 1024> Data{};
#endif
    std::atomic_flag Locked = ATOMIC_FLAG_INIT;
    std::atomic<size_t> Skipped{0};
    unsigned long long Overwritten = 0;
    size_t Next = 0, Used = 0;
    bool Frozen = false;
};

}
