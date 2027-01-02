// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <cerrno>
#include <cstdio>

namespace FSO::Files {

// The owner opens and closes the staged streams synchronously. Newlib owns
// each allocation through fclose, even if an error unwinds the caller.
class VitaStageBuffer {
    static inline thread_local bool active = false;
    const bool previous;
public:
    VitaStageBuffer() noexcept : previous(active) { active = true; }
    ~VitaStageBuffer() { active = previous; }
    VitaStageBuffer(const VitaStageBuffer&) = delete;
    VitaStageBuffer& operator=(const VitaStageBuffer&) = delete;

    static void Configure(std::FILE* file) noexcept {
        if (!active) return;
        const int saved = errno;
        // A failed request leaves newlib's smaller or unbuffered stream usable.
        (void)std::setvbuf(file, nullptr, _IOFBF, 64 * 1024);
        errno = saved;
    }
};

} // namespace FSO::Files
