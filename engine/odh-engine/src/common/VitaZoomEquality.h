// SPDX-License-Identifier: MPL-2.0
#pragma once
#if defined(__vita__) && defined(__ARM_NEON)
#include <arm_neon.h>
#include <cstddef>
#include <cstdint>

namespace FSO::Common::VitaZoomEquality {
inline bool Enabled = false;

// Atlas reuse requires exact identity, including transparent RGB and depth.
// Compare complete blocks without reading padding, then check the tail.
inline bool Equal(const uint8_t* a, const uint8_t* b, size_t bytes) {
    while (bytes >= 64) {
        const auto x = veorq_u8(vld1q_u8(a), vld1q_u8(b));
        const auto y = veorq_u8(vld1q_u8(a+16), vld1q_u8(b+16));
        const auto z = veorq_u8(vld1q_u8(a+32), vld1q_u8(b+32));
        const auto w = veorq_u8(vld1q_u8(a+48), vld1q_u8(b+48));
        const auto diff = vreinterpretq_u32_u8(vorrq_u8(vorrq_u8(x,y), vorrq_u8(z,w)));
        const auto halves = vorr_u32(vget_low_u32(diff), vget_high_u32(diff));
        if (vget_lane_u32(halves,0) | vget_lane_u32(halves,1)) return false;
        a += 64;
        b += 64;
        bytes -= 64;
    }
    for (size_t i=0; i<bytes; ++i)
        if (a[i] != b[i]) return false;
    return true;
}
}
#endif
