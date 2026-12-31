/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "VitaStudioFrameLog.h"
#include "app/FramePresentation.h"
#include "world/PortableScene.h"
#include <cstdint>
#include <cstdio>
#include <new>
#include <vector>

namespace odh::vita {
// Low-cost presentation ledger for representative runs and long soaks.
// Timing is captured after SDL returns, with world publication independent
// of the number of submissions or VM ticks.
class CadenceLedger {
public:
    enum class Source : unsigned { Ordinary, Cursor, Repeat, Callback };
    bool Start(const std::string& path, bool bufferUntilExit=false, bool cameraColumns=false) {
        if (bufferUntilExit) {
            try {
                Pending.reserve(MaxSamples);
            } catch (const std::bad_alloc&) {
                return false;
            }
        }
        DeferredOutput=bufferUntilExit;
        CameraColumns=cameraColumns;
        FILE* file=std::fopen(path.c_str(),"wb");
        if(!file)return false;
        const bool written=std::fputs(
            "id,time_us,scene,house,area,mode,modal,pie,cheats,family_picker,destination_picker,source,vm_tick,world_packet,world_reused,stale_world,refreshes,target,sim_speed,publication",
            file)>=0 && std::fputs(cameraColumns ? ",camera_x,camera_y,camera_rotation,camera_zoom\n" : "\n",file)>=0;
        const bool closed=std::fclose(file)==0;
        Enabled=written && closed && Log.Start(path);
        return Enabled;
    }
    bool Active() const {return Enabled;}
    void Record(const simapp::FramePresentation& scene,uint64_t timeUs,int64_t tick,
                Source source,bool packet,bool reused,bool stale,unsigned refreshes,unsigned target,int simSpeed=-1,
                uint64_t publication=0, FSO::LotView::PortableSceneCamera camera={}) {
        if(!Enabled)return;
        ++Id;
        const Sample sample{scene,timeUs,tick,publication,refreshes,target,simSpeed,source,packet,reused,stale,camera};
        if (!DeferredOutput) {
            Write(sample,Id);
        } else if (Pending.size()<MaxSamples) {
            Pending.push_back(sample);
        } else {
            Log.DropRow();
        }
    }
    bool Finish() {
        if(!Enabled)return true;
        for (size_t i=0;i<Pending.size();++i) Write(Pending[i],i+1);
        Pending.clear();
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
    static constexpr size_t MaxSamples=16384;
    struct Sample {
        simapp::FramePresentation Scene;
        uint64_t TimeUs;
        int64_t Tick;
        uint64_t Publication;
        unsigned Refreshes,Target;
        int Speed;
        Source Kind;
        bool Packet,Reused,Stale;
        FSO::LotView::PortableSceneCamera Camera;
    };
    void Write(const Sample& sample,uint64_t id) {
        const auto& scene=sample.Scene;
        char row[256];
        const auto count=std::snprintf(row,sizeof row,"%llu,%llu,%d,%d,%d,%d,%d,%d,%d,%d,%d,%u,%lld,%d,%d,%d,%u,%u,%d,%llu",
            static_cast<unsigned long long>(id),static_cast<unsigned long long>(sample.TimeUs),
            int(scene.scene),scene.house,scene.area,scene.lot_mode,int(scene.modal),int(scene.pie),int(scene.cheats),int(scene.family_picker),int(scene.destination_picker),
            unsigned(sample.Kind),static_cast<long long>(sample.Tick),int(sample.Packet),int(sample.Reused),int(sample.Stale),
            sample.Refreshes,sample.Target,sample.Speed,static_cast<unsigned long long>(sample.Publication));
        if(count<=0 || size_t(count)>=sizeof row) {
            Log.DropRow();
            return;
        }
        const auto& camera=sample.Camera;
        const size_t remaining=sizeof row-size_t(count);
        const auto* suffix=CameraColumns ? ",,,,\n" : "\n";
        const auto suffixSize=CameraColumns && camera.Zoom>0
            ? std::snprintf(row+count,remaining,",%.6f,%.6f,%d,%d\n",
                            camera.X,camera.Y,camera.Rotation,camera.Zoom)
            : std::snprintf(row+count,remaining,"%s",suffix);
        if(suffixSize>0 && size_t(suffixSize)<remaining)
            Log.Append(row,size_t(count)+size_t(suffixSize));
        else
            Log.DropRow();
        if(Log.Due())Log.Flush();
    }
    VitaStudioFrameLog Log;
    std::vector<Sample> Pending;
    uint64_t Id=0;
    bool Enabled=false,DeferredOutput=false,CameraColumns=false;
};
}
