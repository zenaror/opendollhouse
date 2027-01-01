/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "common/VitaAvatarScan.h"
#include "app/App.h"
#include "simantics/VM.h"
#include "simantics/VMArchitecture.h"
#include "simantics/VMClock.h"
#include "simantics/VMContext.h"
#include "simantics/entities/VMAvatar.h"
#include <cstdio>
#include <new>
#include <memory>
#include "VitaPopulationRuns.h"
#include <string>
#include <vector>

namespace odh::vita {

// A single game owner fills the buffer. The host writes only after joining it.
class BatchLedger {
    struct Row {
        int64_t tick;
        uint64_t start;
        uint32_t vm, lighting, finish;
        int people,onLot;
    };
    std::vector<Row> rows;
    std::unique_ptr<PopulationRuns> roster;
    uint32_t batches = 0;
    bool recordingPhases = false;
    bool recordingPopulation = false;
    bool overflow = false;
    void Append(Row row) {
        if (rows.size() == rows.capacity()) overflow = true;
        else rows.push_back(row);
    }
public:
    bool Start(simapp::App::Config& config, bool identities=false) {
        try {
            if (identities) roster=std::make_unique<PopulationRuns>();
            rows.reserve(16384);
        } catch (const std::bad_alloc&) {
            return false;
        }
        config.CompletedTick = [this](simapp::LotSession& lot) {
            if (recordingPopulation) Population(lot);
        };
        config.CompletedBatch = [this](double start, double vm, double lighting, double finish) {
            if (!recordingPhases) return;
            ++batches;
            Append({-1, uint64_t(start * 1000), uint32_t(vm * 1000),
                    uint32_t(lighting * 1000), uint32_t(finish * 1000), -1,-1});
        };
        return true;
    }
    void BeginPhases() { recordingPhases = true; }
    void Begin(simapp::LotSession& lot) {
        BeginPhases();
        recordingPopulation = true;
        Population(lot);
    }
private:
    void Population(simapp::LotSession& lot) {
        auto* vm = lot.VM();
        const auto* bounds=vm->Context->Architecture();
        using FSO::SimAntics::Model::VMPersonDataVariable;
        int count = 0;
        int onLot = 0;
        PopulationRuns::List live;
        for (auto* entity : vm->Entities) {
            auto* avatar=FSO::Common::VitaAvatarScan::Find(entity);
            if (!avatar || avatar->Dead || avatar->GhostImage) continue;
            ++count;
            const auto pos=avatar->Position();
            if (bounds && pos.x>=0 && pos.y>=0 &&
                pos.TileX()<bounds->Width && pos.TileY()<bounds->Height &&
                !(avatar->GetPersonData(VMPersonDataVariable::IsGhost)&1) &&
                !(avatar->GetPersonData(static_cast<VMPersonDataVariable>(84))&1))
            {
                if (roster && (!avatar->Object || !avatar->Object->OBJ ||
                    !live.add(avatar->Object->OBJ->GUID))) overflow=true;
                ++onLot;
            }
        }
        if (roster && !roster->record(unsigned(rows.size()),live)) overflow=true;
        Append({vm->Context->Clock->Ticks, 0, 0, 0, 0, count,onLot});
    }
public:
    bool Finish(const std::string& path, double endMs, double inputMs) const {
        FILE* file = std::fopen(path.c_str(), "wb");
        if (!file) return false;
        std::fprintf(file, "batch,tick,people,start_us,vm_us,lighting_us,finish_us,on_lot%s\n",roster ? ",active_guids" : "");
        unsigned batch = 1, current = 0, index = 0;
        for (const auto& row : rows) {
            std::fprintf(file, "%u,%lld,%d,%llu,%u,%u,%u,%d", batch,
                static_cast<long long>(row.tick), row.people, static_cast<unsigned long long>(row.start),
                row.vm, row.lighting, row.finish,row.onLot);
            if (roster) {
                std::fputc(',',file);
                if (row.tick>=0) roster->write(file,index,current);
            }
            std::fputc('\n',file);
            ++index;
            if (row.tick < 0) ++batch;
        }
        std::fprintf(file, "# batches=%u overflow=%d load_end_ms=%.3f input_ready_ms=%.3f\n",
                     batches, int(overflow), endMs, inputMs);
        const bool ok = !std::ferror(file);
        return std::fclose(file) == 0 && ok && !overflow && batches && endMs && inputMs >= endMs;
    }
};
}
