// SPDX-License-Identifier: MPL-2.0
// Deterministic PC reference probe. Built against either revision by
// vita_pc_equivalence.py; the game assets and save fixture are supplied locally.
#include "app/App.h"
#include "app/LotScreen.h"
#include "app/LotSession.h"
#include "app/UIStrings.h"
#include "app/front/FrontEnd.h"
#include "common/TS1/TS1PersonBirth.h"
#include "neighborhood_presentation.hpp"
#include "simantics/VM.h"
#include "simantics/VMClock.h"
#include "simantics/VMContext.h"
#include "simantics/engine/VMQueuedAction.h"
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMTS1Travel.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/translator/VMRoutine.h"
#include "simantics/entities/VMAvatar.h"
#ifdef ODH_EQUIVALENCE_CANDIDATE
#include "VitaFrameWorker.h"
#include "app/ui/OriginalTextBackend.h"
#include "simantics/primitives/VMFindBestObjectForFunction.h"
#endif
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace simapp;
using namespace FSO::SimAntics;

void Check(bool ok,const std::string& reason) {
    if(!ok)throw std::runtime_error(reason);
}

class Hash {
public:
    void Bytes(const void* data,size_t count) {
        const auto* bytes=static_cast<const unsigned char*>(data);
        for(size_t i=0;i<count;++i) { Value^=bytes[i];Value*=1099511628211ULL; }
    }
    template<class T> void Add(const T& value) { Bytes(&value,sizeof(value)); }
    template<class T> void Sequence(const T& values) {
        Add(values.size());
        for(const auto& value:values)Add(value);
    }
    uint64_t Value=1469598103934665603ULL;
};

uint64_t StateHash(VM& vm) {
    Hash hash;
    const auto id=[](const VMEntity* entity){return entity?entity->ObjectID:int16_t(0);};
    hash.Add(vm.Context->Clock->Ticks);
    hash.Add(vm.Context->RandomSeed);
    hash.Add(vm.Context->TS1SimulationRandomSeed);
    hash.Sequence(vm.GlobalState);
    hash.Add(vm.TS1ObjectManagerOrderKnown);
    for(auto* entity:vm.TS1ObjectManagerOrder)hash.Add(id(entity));
    for(auto* entity:vm.Entities) {
        hash.Add(id(entity));
        if(!entity)continue;
        hash.Add(entity->PersistID);
        hash.Add(entity->Dead);
        hash.Add(entity->GhostImage);
        const auto position=entity->Position();
        hash.Add(position.x);hash.Add(position.y);hash.Add(position.Level);
        hash.Sequence(entity->ObjectData);
        hash.Sequence(entity->MyList);
        if(auto* avatar=dynamic_cast<VMAvatar*>(entity)) {
            for(int i=0;i<=100;++i) {
                const auto person=static_cast<Model::VMPersonDataVariable>(i);
                if(person!=Model::VMPersonDataVariable::IsHousemate)
                    hash.Add(avatar->GetPersonData(person));
            }
            for(int i=0;i<16;++i) {
                const auto motive=static_cast<Model::VMMotive>(i);
                hash.Add(avatar->GetMotiveDataFloat(motive));
                hash.Add(avatar->GetOldMotiveDataFloat(motive));
            }
        }
        hash.Add(entity->TS1SchedulerState);
        hash.Add(entity->TS1SchedulerDelay());
        if(auto* thread=entity->Thread.get()) {
            hash.Add(thread->ActiveQueueBlock);
            hash.Add(thread->Stack.size());
            for(const auto& frame:thread->Stack) {
                hash.Add(frame?int16_t(1):int16_t(0));
                if(!frame)continue;
                hash.Add(frame->Routine?frame->Routine->ID:uint16_t(0));
                hash.Add(frame->InstructionPointer);
                hash.Add(id(frame->Caller));hash.Add(id(frame->Callee));
                hash.Add(frame->StackObjectID());
                hash.Sequence(frame->Locals);hash.Sequence(frame->Args);
            }
            hash.Add(thread->Queue.size());
            for(const auto& action:thread->Queue) {
                hash.Add(action?action->UID:uint16_t(0));
                if(!action)continue;
                hash.Add(action->ActionRoutine?action->ActionRoutine->ID:uint16_t(0));
                hash.Add(id(action->Callee));
                hash.Sequence(action->Args);
            }
        }
    }
    for(const auto& room:vm.Context->EnvironmentRooms) {
        const auto& environment=room.Environment;
        hash.Add(environment.RoomImpact);hash.Add(environment.GoodObjectCount);
        hash.Add(environment.WindowLight);hash.Add(environment.ArtificialLight);
        hash.Add(room.Score);hash.Add(room.LightFactor);
    }
    hash.Add(vm.Context->OutdoorEnvironmentScore);
    return hash.Value;
}

uint64_t MapHash() {
    using namespace odh_host;
    PreparedNeighborhoodMap map;
    map.marker_scale=2;
    map.markers={{{1,100,100},true,false},{{2,100,100},true,false},
                 {{3,100,100},false,false},{{4,0,200},true,false}};
    odh::BitmapImage pixel{};
    pixel.width=pixel.height=1;pixel.bit_count=24;pixel.pixels={{255,255,255,255}};
    map.houses.push_back({1,{80,80,1,1},{},{80,80,21,21},pixel,{}});
    odh::BitmapImage background{};
    background.width=800;background.height=600;background.bit_count=24;
    background.pixels.resize(800*600);
    prepare_neighborhood_presentation(map,background);
    Hash hash;
    const auto scan=[&] {
        for(int y=-1;y<=600;++y)for(int x=-1;x<=800;++x)
            hash.Add(pick_map_lot(map,x,y).value_or(0));
    };
    scan();
    map.markers[1].file_exists=false;
    scan();
    map.markers[2].file_exists=true;
    scan();
    map.houses.clear();
    prepare_neighborhood_presentation(map,background);
    scan();
    return hash.Value;
}
}

int main(int argc,char** argv) {
    try {
        Check(argc==10,"data save cache house frames output profile pointer_x pointer_y");
        const auto data=std::filesystem::canonical(argv[1]);
        const auto save=std::filesystem::canonical(argv[2]);
        const auto cache=std::filesystem::canonical(argv[3]);
        Check(save!=data && save.string().rfind(data.string()+"/",0)!=0 &&
              cache!=data && cache.string().rfind(data.string()+"/",0)!=0,
              "use private save and cache directories");
        const int house=std::stoi(argv[4]),frames=std::stoi(argv[5]);
        const std::string profile=argv[7];
        const int pointerX=std::stoi(argv[8]),pointerY=std::stoi(argv[9]);
        Check(profile=="default" || profile=="route" || profile=="prefilter" || profile=="worker" ||
              profile=="native-hud-reference" || profile=="native-hud","unknown profile");
#ifdef ODH_EQUIVALENCE_CANDIDATE
        FSO::SimAntics::Primitives::VMFindBestObjectForFunction::PortableFilteredSearch=profile=="prefilter";
#else
        Check(profile=="default","baseline only accepts the default profile");
#endif
        std::ofstream out(argv[6]);Check(bool(out),"cannot open hash ledger");
        std::ofstream timing(std::filesystem::path(argv[6]).parent_path()/"job-wall-us.txt");
        Check(bool(timing),"cannot open wall time ledger");
        out<<std::hex<<"map,"<<MapHash()<<'\n'<<std::dec;
        VMContext::DebugSeed=123456;
        FSO::Common::TS1::NaturalPersonCRTStream().State=0x12345678;
        App app;
        App::Config cfg;
        cfg.Desktop=true;cfg.SkipIntro=true;cfg.LanguageCode=14;
        cfg.DataRoot=data.string();cfg.SaveRoot=save.string();cfg.CacheDir=cache.string();
        Check(app.Init(cfg),"app init failed");
        app.Front()->FinishBootNow();app.Frame(AppInput(),0);
        std::string error;
        if(house!=69) {
            const int homeHouse=house==85?5:house==43?7:69;
            LotSession home;
            Check(home.Load(homeHouse,800,600,64,error,false),error);
            const size_t member=house==85?1:0;
            Check(home.Family.size()>member,"travel household missing a member");
            Check(Engine::Utils::VMTS1Travel::RequestLotSwitch(home.VM(),home.Family[member],house),
                  "travel request failed");
        }
        LotSession lot;
        Check(lot.Load(house,800,600,64,error,house!=69),error);
        Check(lot.CanEnterLive(),"lot cannot enter Life");
        lot.VM()->SetGlobalValue(17,0);lot.VM()->SetGlobalValue(19,0);lot.VM()->SetGlobalValue(16,1);
        UIStrings strings;strings.Load((data/"GameData").string());
#ifdef ODH_EQUIVALENCE_CANDIDATE
        const bool hudProof=profile=="native-hud" || profile=="native-hud-reference";
        if(hudProof) {
            lot.World()->State.PortablePoseBudget=false;
            lot.World()->State.PortablePreparedObjects=true;
            lot.World()->State.PortableSpriteGroups=true;
            lot.World()->State.PortableNativeStaticRoles=true;
            lot.World()->State.PortableNativeCensor=true;
            lot.World()->PublishAvatarReadModel=true;
            lot.World()->EnablePortableScene(true);
        }
        size_t nativeFrames=0;
#endif
        Canvas canvas(800,600);
#ifdef ODH_EQUIVALENCE_CANDIDATE
        canvas.EnableNativeHud(profile=="native-hud");
#endif
        LotScreen screen(&lot,&strings,&canvas,&canvas,true);
        double now=0;screen.NowMs=[&]{return now;};
#ifdef ODH_EQUIVALENCE_CANDIDATE
        VMContext::EnvironmentTrace={};
        const auto environmentPasses=lot.VM()->Context->EnvironmentObjectPasses;
        std::unique_ptr<odh::vita::FrameWorker> owner;
        if(profile=="worker") {
            owner=std::make_unique<odh::vita::FrameWorker>();
            Check(owner->Available(),"host frame worker unavailable");
        }
        auto seed=FSO::Common::TS1::NaturalPersonCRTStream().State;
#endif
        for(int i=0;i<frames;++i) {
            int64_t wallUs=0;
            const auto job=[&] {
#ifdef ODH_EQUIVALENCE_CANDIDATE
                if(owner) {
                    simapp::original::InstallTextBackendIfNeeded();
                    FSO::Common::TS1::NaturalPersonCRTStream().State=seed;
                }
#endif
                const auto began=std::chrono::steady_clock::now();
                now+=42;
                AppInput input;input.DesktopPointer=true;input.TouchX=pointerX;input.TouchY=pointerY;
                screen.ObserveDesktopPointer(input);screen.Input(input,42,now);
                lot.Update(1,true);
                if(!lot.Dialogs.empty())lot.RespondDialog(0,"");
                lot.Draw();screen.Draw();
                wallUs=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-began).count();
#ifdef ODH_EQUIVALENCE_CANDIDATE
                if(owner)seed=FSO::Common::TS1::NaturalPersonCRTStream().State;
#endif
            };
#ifdef ODH_EQUIVALENCE_CANDIDATE
            if(owner){owner->Start(job);owner->Wait();}
            else job();
#else
            job();
#endif
#ifdef ODH_EQUIVALENCE_CANDIDATE
            if(canvas.NativeHud()) {
                ++nativeFrames;
                canvas.MaterializeNativeHud();
            }
#endif
            timing<<wallUs<<'\n';
#ifdef ODH_EQUIVALENCE_CANDIDATE
            if(hudProof&&(house==85||house==69)&&(i==frames/2||i==frames-1)) {
                auto path=std::filesystem::path(argv[6]).parent_path()/("hud-pixels-"+std::to_string(i)+".rgba");
                std::ofstream sample(path,std::ios::binary);
                sample.write(reinterpret_cast<const char*>(canvas.Px.data()),canvas.Px.size()*sizeof(uint32_t));
                Check(bool(sample),"cannot archive native HUD pixel sample");
            }
#endif
            Hash pixels;pixels.Bytes(canvas.Px.data(),canvas.Px.size()*sizeof(uint32_t));
            out<<i<<','<<lot.VM()->Context->Clock->Ticks<<','<<std::hex
               <<StateHash(*lot.VM())<<','<<pixels.Value<<std::dec<<'\n';
        }
#ifdef ODH_EQUIVALENCE_CANDIDATE
        if(profile=="native-hud") {
            Check(nativeFrames>0,"native HUD candidate was not exercised");
            std::printf("[native-hud-contract] materialized_frames=%zu\n",nativeFrames);
        }
        const auto& environment=VMContext::EnvironmentTrace;
        std::printf("[environment-contract] passes=%llu keys=%llu changed=%llu resets=%llu fallbacks=%llu peak_bytes=%llu\n",
            static_cast<unsigned long long>(lot.VM()->Context->EnvironmentObjectPasses-environmentPasses),
            static_cast<unsigned long long>(environment.Slots),static_cast<unsigned long long>(environment.Changed),
            static_cast<unsigned long long>(environment.Resets),static_cast<unsigned long long>(environment.Fallbacks),
            static_cast<unsigned long long>(environment.PeakBytes));
#endif
        Check(bool(out) && bool(timing),"ledger write failed");
        return 0;
    } catch(const std::exception& error) {
        std::cerr<<error.what()<<'\n';return 1;
    }
}
