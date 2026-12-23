/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#if defined(__linux__) && !defined(__ANDROID__)
#include <cstdlib>
#include <cstring>
#endif

namespace FSO::Common::TS1RoutePolicy {
inline bool IndexedWeights=false;
inline bool UseIndexedWeights() {
#if defined(__linux__) && !defined(__ANDROID__)
    // Explicit host opt-in for route equivalence tests and private profiles.
    static const bool hostOptIn=[] {
        const char* value=std::getenv("ODH_TS1_ROUTE_GRID");
        return value && std::strcmp(value,"1")==0;
    }();
    return IndexedWeights || hostOptIn;
#else
    return IndexedWeights;
#endif
}
}
