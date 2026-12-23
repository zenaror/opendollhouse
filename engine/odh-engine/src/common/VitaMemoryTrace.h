/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#if defined(__vita__)
#include <cstddef>
#include <cstdint>
namespace FSO::Common::VitaMemoryTrace {
inline bool TrimAudio = false;
inline std::uint64_t AudioBytes = 0, AudioTrims = 0, AudioRetries = 0, AudioRetrySuccess = 0;
}
#endif
