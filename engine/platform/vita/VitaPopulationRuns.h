// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>

namespace odh::vita {
// Private capture: store only transitions. Expand per tick after gameplay.
struct PopulationRuns {
    struct List {
        std::array<uint32_t,32> ids{};
        unsigned count=0;
        bool add(uint32_t id) {
            if (!id || count==ids.size()) return false;
            ids[count++]=id;
            return true;
        }
    };
    struct Run { unsigned first; List list; };
    std::array<Run,256> runs;
    unsigned used=0;
    bool record(unsigned row,List& next) {
        std::sort(next.ids.begin(),next.ids.begin()+next.count);
        if (used) {
            const auto& last=runs[used-1].list;
            if (last.count==next.count && std::equal(next.ids.begin(),next.ids.begin()+next.count,last.ids.begin())) return true;
        }
        if (used==runs.size()) return false;
        runs[used++]={row,next};
        return true;
    }
    void write(std::FILE* f,unsigned row,unsigned& current) const {
        if (!used || row<runs[0].first) return;
        while (current+1<used && runs[current+1].first<=row) ++current;
        const auto& list=runs[current].list;
        for(unsigned i=0;i<list.count;++i)
            std::fprintf(f,"%s%08x",i ? " " : "",unsigned(list.ids[i]));
    }
};
}
