/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "app/App.h"
#include "simantics/VM.h"
#include "simantics/VMClock.h"
#include "simantics/VMContext.h"
#include "simantics/entities/VMAvatar.h"
#include <cstdio>
#include <string>
#include <vector>

namespace odh::vita {

// A single game owner fills the buffer. The host writes only after joining it.
class BatchLedger {
    struct Row {
        int64_t tick;
        uint64_t start;
        uint32_t vm, lighting, finish;
        int people;
    };
    std::vector<Row> rows;
    uint32_t batches = 0;
    bool overflow = false;
    void Append(Row row) {
        if (rows.size() == rows.capacity()) overflow = true;
        else rows.push_back(row);
    }
public:
    void Start(simapp::App::Config& config) {
        rows.reserve(16384);
        config.CompletedTick = [this](simapp::LotSession& lot) { Population(lot); };
        config.CompletedBatch = [this](double start, double advanced, double lit, double end) {
            ++batches;
            Append({-1, uint64_t(start * 1000), uint32_t((advanced - start) * 1000),
                    uint32_t((lit - advanced) * 1000), uint32_t((end - lit) * 1000), -1});
        };
    }
    void Population(simapp::LotSession& lot) {
        auto* vm = lot.VM();
        int count = 0;
        for (auto* entity : vm->Entities)
            if (entity && !entity->Dead && !entity->GhostImage &&
                dynamic_cast<FSO::SimAntics::VMAvatar*>(entity)) ++count;
        Append({vm->Context->Clock->Ticks, 0, 0, 0, 0, count});
    }
    bool Finish(const std::string& path, double endMs, double inputMs) const {
        FILE* file = std::fopen(path.c_str(), "wb");
        if (!file) return false;
        std::fprintf(file, "batch,tick,people,start_us,vm_us,lighting_us,finish_us\n");
        unsigned batch = 1;
        for (const auto& row : rows) {
            std::fprintf(file, "%u,%lld,%d,%llu,%u,%u,%u\n", batch,
                static_cast<long long>(row.tick), row.people, static_cast<unsigned long long>(row.start),
                row.vm, row.lighting, row.finish);
            if (row.tick < 0) ++batch;
        }
        std::fprintf(file, "# batches=%u overflow=%d load_end_ms=%.3f input_ready_ms=%.3f\n",
                     batches, int(overflow), endMs, inputMs);
        const bool ok = !std::ferror(file);
        return std::fclose(file) == 0 && ok && !overflow && batches && endMs && inputMs >= endMs;
    }
};
}
