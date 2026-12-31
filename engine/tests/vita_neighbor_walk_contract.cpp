// SPDX-License-Identifier: MPL-2.0
// Host contract for the Vita per-tick neighbor cursor. No game data required.
#include "common/VitaNeighborWalk.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
using namespace FSO::Common::VitaNeighborWalk;
struct Row {
    int16_t NeighbourID;
    const Row* operator->() const { return this; }
};
using Registry = std::vector<Row>;
void require(bool condition) { if (!condition) std::abort(); }
int16_t scan(const Registry& entries,int16_t current) {
    for (const auto& e:entries) if (e.NeighbourID>current) return e.NeighbourID;
    return -1;
}
int16_t compare(const Registry& entries,int16_t current) {
    const auto id=Active->Find(entries,current);
    require(id==scan(entries,current));
    return id;
}
}

int main() {
    using namespace FSO::Common::VitaNeighborWalk;
    { Tick disabled; require(!Active); }
    Enabled=true;
    {
        Tick tick;
        Registry rows{{1},{3},{3},{9},{4},{12},{32767}};
        Registry other{{2},{7}};
        auto* outer=Active;
        require(compare(rows,0)==1);
        {
            Tick nested;
            require(Active && Active!=outer);
            require(compare(other,0)==2);
        }
        require(Active==outer);
        require(compare(rows,1)==3);
        require(compare(rows,3)==9);
        require(compare(rows,9)==12);
        require(compare(rows,12)==32767);
        require(compare(rows,32767)==-1);
        require(compare(rows,0)==1);
        require(compare(other,1)==2);
        other.push_back({16});
        require(compare(other,2)==7);
        other.clear();
        require(compare(other,7)==-1);
        // Exhaust the signed query domain, including malformed order and duplicates.
        for (int current=-32768;current<=32767;++current) {
            auto next=compare(rows,static_cast<int16_t>(current));
            if (next!=-1) compare(rows,next);
        }
        Registry many;
        for (int id=1;id<=413;++id) many.push_back({int16_t(id)});
        for (int repeat=0;repeat<3;++repeat)
            for (int id=0;id<=413;++id) compare(many,int16_t(id));
    }
    require(!Active);
    std::puts("Vita neighbor cursor matched full scan");
}
