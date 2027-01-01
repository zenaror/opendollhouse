// SPDX-License-Identifier: MPL-2.0
#pragma once

#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
#include <atomic>
#include <cstdint>

namespace FSO::Common::TS1DefinitionEpoch {
// The simulation owner is still the only reader of live scripts. Invalidate
// its borrowed pointers before removing definitions, including when an IFF
// is destroyed and the next file could be allocated at the same address.
inline std::atomic<uint32_t> revision{1};
inline void Invalidate() noexcept {
    revision.fetch_add(1, std::memory_order_release);
}
}
#endif
