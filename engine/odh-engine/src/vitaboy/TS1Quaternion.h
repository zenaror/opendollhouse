// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "vitaboy/VitaboyMath.h"
#include <cfloat>

namespace FSO { namespace Vitaboy {

// TS1's quaternion blend (DVD 005939a0). The weight belongs to the FIRST
// quaternion. Keep the caller's destination for weights outside both endpoint
// windows; the original does not clamp them. Copies also make input/output
// aliasing safe. Binary32 intermediate stores reproduce the source's PC24
// arithmetic without relying on the host's floating-point control word.
inline float TS1QuaternionRound(float value) {
    volatile float rounded = value;
    return rounded;
}

template<bool Native = false>
inline void TS1BlendQuaternion(const Quaternion& first, const Quaternion& second,
    float firstWeight, Quaternion& destination) {
    const auto roundKey = [](float x) {
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 12 && FLT_EVAL_METHOD == 0 && !defined(__FAST_MATH__)
        // A binary32 register already rounds to the required precision.
        // Keep the multiply and the following add separate even with FMA.
        if constexpr (Native) return __builtin_assoc_barrier(x);
#endif
        return TS1QuaternionRound(x);
    };
    constexpr float endpoint = 0.01f;
    constexpr float normalizationTolerance = 0.00001f;
    const Quaternion a = first, b = second;
    if (firstWeight < 0.99f && firstWeight > endpoint) {
        float otherWeight = roundKey(1.0f - firstWeight);
        // The source accumulates its sign test in X, W, Z, Y order.
        float dot = roundKey(
            roundKey(a.X * b.X) + roundKey(a.W * b.W));
        dot = roundKey(dot + roundKey(a.Z * b.Z));
        dot = roundKey(dot + roundKey(b.Y * a.Y));
        if (dot < 0.0f) otherWeight = -otherWeight;
        auto blend = [firstWeight, otherWeight, roundKey](float x, float y) {
            return roundKey(roundKey(otherWeight * y)
                + roundKey(firstWeight * x));
        };
        Quaternion result(blend(a.X, b.X), blend(a.Y, b.Y),
            blend(a.Z, b.Z), blend(a.W, b.W));
        float lengthSquared = roundKey(
            roundKey(result.X * result.X) + roundKey(result.Y * result.Y));
        lengthSquared = roundKey(lengthSquared + roundKey(result.Z * result.Z));
        lengthSquared = roundKey(lengthSquared + roundKey(result.W * result.W));
        if (std::fabs(roundKey(lengthSquared - 1.0f)) > normalizationTolerance) {
            if (std::fabs(lengthSquared) > normalizationTolerance) {
                const float inverse = roundKey(1.0f / roundKey(std::sqrt(lengthSquared)));
                result.X = roundKey(inverse * result.X);
                result.Y = roundKey(inverse * result.Y);
                result.Z = roundKey(inverse * result.Z);
                result.W = roundKey(inverse * result.W);
            } else result = Quaternion::Identity();
        }
        destination = result;
    } else if (std::fabs(roundKey(firstWeight - 1.0f)) <= endpoint) {
        destination = a;
    } else if (std::fabs(firstWeight) <= endpoint) {
        destination = b;
    }
}

}}
