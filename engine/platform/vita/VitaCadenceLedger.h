/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "VitaStudioFrameLog.h"
#include "app/FramePresentation.h"
#include <cstdint>
#include <cstdio>

namespace odh::vita {
// Low-cost presentation ledger for representative runs and long soaks.
// Timing is captured after SDL returns, with world publication independent
// of the number of submissions or VM ticks.
class CadenceLedger {
public:
    enum class Source : unsigned { Ordinary, Cursor, Repeat, Callback };
    bool Start(const std::string& path) {
        FILE* file=std::fopen(path.c_str(),"wb");
        if(!file)return false;
        const char header[]="id,time_us,scene,house,area,mode,modal,pie,cheats,family_picker,destination_picker,source,vm_tick,world_packet,world_reused,stale_world,refreshes,target,sim_speed,publication\n";
        const bool written=std::fwrite(header,1,sizeof(header)-1,file)==sizeof(header)-1;
        const bool closed=std::fclose(file)==0;
        Enabled=written && closed && Log.Start(path);
        return Enabled;
    }
    bool Active() const {return Enabled;}
    void Record(const simapp::FramePresentation& scene,uint64_t timeUs,int64_t tick,
                Source source,bool packet,bool reused,bool stale,unsigned refreshes,unsigned target,int simSpeed=-1,
                uint64_t publication=0) {
        if(!Enabled)return;
        char row[192];
        const auto count=std::snprintf(row,sizeof row,"%llu,%llu,%d,%d,%d,%d,%d,%d,%d,%d,%d,%u,%lld,%d,%d,%d,%u,%u,%d,%llu\n",
            static_cast<unsigned long long>(++Id),static_cast<unsigned long long>(timeUs),
            int(scene.scene),scene.house,scene.area,scene.lot_mode,int(scene.modal),int(scene.pie),int(scene.cheats),int(scene.family_picker),int(scene.destination_picker),
            unsigned(source),static_cast<long long>(tick),int(packet),int(reused),int(stale),refreshes,target,simSpeed,
            static_cast<unsigned long long>(publication));
        if(count>0 && size_t(count)<sizeof row)Log.Append(row,size_t(count));
        else Log.DropRow();
        if(Log.Due())Log.Flush();
    }
    bool Finish() {
        if(!Enabled)return true;
        const bool first=Log.Flush();
        char row[128];
        const auto count=std::snprintf(row,sizeof row,"# end id=%llu dropped=%u write_failures=%u\n",
            static_cast<unsigned long long>(Id),Log.Dropped(),Log.FailedWrites());
        if(count>0 && size_t(count)<sizeof row)Log.Append(row,size_t(count));
        else Log.DropRow();
        Enabled=false;
        const bool final=Log.Flush();
        return first && final && Log.Dropped()==0 && Log.FailedWrites()==0;
    }
private:
    VitaStudioFrameLog Log;
    uint64_t Id=0;
    bool Enabled=false;
};
}
