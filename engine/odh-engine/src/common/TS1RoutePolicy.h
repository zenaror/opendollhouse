/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#if defined(__linux__) && !defined(__ANDROID__)
#include <cstdlib>
#include <cstring>
#endif

namespace FSO::Common::TS1RoutePolicy {
inline bool IndexedWeights=false;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
inline bool CompactRouteIndex=false;
inline bool ClipGrowth=false;
inline bool BoundStrips=false;
inline bool BatchFrontier=false;
inline bool ReusePassGrid=false;
inline bool ReuseSearchStorage=false;
inline bool CheckStorage=false;
inline bool ReadRouteFields=false;
inline bool RememberAcrossVisits=false;
inline bool ReuseBorders=false;
inline bool WideGoalIndex=false;
inline bool CheckPassageQueue=false;
#endif
inline bool RememberExhaustedSearches=false;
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

inline bool UseExhaustedSearchMemo() {
#if defined(__linux__) && !defined(__ANDROID__)
    static const bool hostOptIn=[] {
        const char* value=std::getenv("ODH_TS1_ROUTE_EXHAUSTED_MEMO");
        return value && std::strcmp(value,"1")==0;
    }();
    return RememberExhaustedSearches || hostOptIn;
#else
    return RememberExhaustedSearches;
#endif
}
}
