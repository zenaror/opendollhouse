/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#if defined(__vita__)
#include <cstdint>
namespace FSO::Common::VitaSpriteWindowTrace {
inline bool Enabled=false;
inline std::size_t ReadSize=8u*1024;
inline std::uint64_t Hits=0, Misses=0, ReadBytes=0, HitBytes=0, Fallbacks=0;
}
#endif
