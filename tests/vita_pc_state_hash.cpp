// SPDX-License-Identifier: MPL-2.0
// Deterministic PC reference probe. Built against either revision by
// vita_pc_equivalence.py; the game assets and save fixture are supplied locally.
#ifdef ODH_EQUIVALENCE_CANDIDATE
#include <world/World.h>
#include <world/PortableScene.h>
#include <world/components/ObjectComponent.h>
#endif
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
#include "common/TS1AnimationBindingPolicy.h"
#include "common/TS1ModelPosePolicy.h"
#endif
#ifdef ODH_EQUIVALENCE_CANDIDATE
#include "VitaFrameWorker.h"
#include "VitaHudFrame.h"
#include "app/ui/PortableHudDrawList.h"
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

#ifdef ODH_EQUIVALENCE_CANDIDATE
uint64_t NativeSceneHash(const FSO::LotView::PortableSceneFrame& frame) {
    Hash hash;
    const auto imageHash=[](const FSO::LotView::PortableSceneImage& image){
        Hash value; value.Add(image.width);value.Add(image.height);value.Add(image.from_palette);
        value.Bytes(image.rgba.data(),image.rgba.size()*sizeof(uint32_t));
        value.Bytes(image.depth.data(),image.depth.size());return value.Value;
    };
    std::vector<uint64_t> values(frame.Images.size());
    std::vector<bool> known(frame.Images.size());
    auto useImage=[&](uint32_t index){
        Check(index<frame.Images.size()&&frame.Images[index]!=nullptr,"scene image index");
        if(!known[index]) {values[index]=imageHash(*frame.Images[index]);known[index]=true;}
        hash.Add(values[index]);
    };
    const auto sprite=[&](const auto& item){
        useImage(item.ImageIndex);hash.Add(item.X);hash.Add(item.Y);hash.Add(item.Object);
        hash.Add(item.BackDepth);hash.Add(item.Step);hash.Add(item.Tint);hash.Add(item.HasDepth);hash.Add(item.OrderMode);
    };
    hash.Add(frame.Width);hash.Add(frame.Height);
    if(frame.Terrain)hash.Add(imageHash(*frame.Terrain));
    hash.Add(frame.Sprites.size());for(const auto& item:frame.Sprites)sprite(item);
    if(frame.ArchitectureSprites){hash.Add(frame.ArchitectureSprites->size());for(const auto& item:*frame.ArchitectureSprites)sprite(item);}
    hash.Add(frame.ObjectSprites.size());for(const auto& group:frame.ObjectSprites){hash.Add(group->size());for(const auto& item:*group)sprite(item);}
    Check(frame.RawObjectSprites.empty(),"raw sprites excluded from this native camera proof");
    hash.Add(frame.Triangles.size());for(const auto& item:frame.Triangles){
        useImage(item.ImageIndex);hash.Add(item.Object);hash.Add(item.X);hash.Add(item.Y);hash.Add(item.Z);hash.Add(item.U);hash.Add(item.V);hash.Add(item.Tint);
    }
    Check(frame.AvatarMeshes.empty(),"unexamined avatar mesh in this proof");
    hash.Add(frame.Censors.size());for(const auto& item:frame.Censors){hash.Add(item.Object);hash.Add(item.X);hash.Add(item.Y);hash.Add(item.Width);hash.Add(item.Height);hash.Add(item.Block);}
    return hash.Value;
}
#endif

#ifdef ODH_EQUIVALENCE_CANDIDATE
// Exercise the desktop damage path using a real member of a translucent
// composite. The full rebuild is the oracle for each identical world state.
void CheckObjectDamage(LotSession& lot) {
    auto& world = *lot.World();
    FSO::LotView::Framebuffer partial(800, 600), full(800, 600);
    world.Draw(partial);
    auto& objects = world.GetBlueprint()->Objects;
    const auto initial = partial.Color;
    FSO::LotView::Components::ObjectComponent* chosen = nullptr;
    for (auto* object : objects) {
        if (!object->renderInfo.Composited || !object->VisibleForRendering() ||
            object->Container || !object->DGRP || object->CutawayHidden() ||
            object->Level > world.State.Level() || object->Bounding().Width <= 0) continue;
        const auto pos = object->GetScreenPos(world.State);
        if (pos.X < 0 || pos.X >= 800 || pos.Y < 0 || pos.Y >= 600) continue;
        object->Visible = false;
        world.Get2DWorld().Invalidate();
        full.Clear(0);
        world.Draw(full);
        object->Visible = true;
        if (initial != full.Color) {
            chosen = object;
            break;
        }
    }
    Check(chosen != nullptr, "no visually contributing resolved object for the damage test");
    world.Get2DWorld().Invalidate();
    partial.Clear(0);
    world.Draw(partial);
    Check(initial == partial.Color, "the damage test changed the baseline");
    auto& object = *chosen;
    const auto origin = object.Position;
    const auto direction = object.Direction;
    const auto compare = [&](const char* stage) {
        partial.Clear(0);
        world.Draw(partial);
        world.Get2DWorld().Invalidate();
        full.Clear(0);
        world.Draw(full);
        Check(partial.Color == full.Color, std::string("object damage pixels differ: ") + stage);
        Check(partial.Depth == full.Depth, std::string("object damage depth differs: ") + stage);
        Hash hash;
        hash.Bytes(partial.Color.data(), partial.Color.size() * sizeof(uint32_t));
        std::cout << "[object-damage] " << stage << " " << std::hex << hash.Value << std::dec << '\n';
    };
    object.Position.X += 0.5f;
    compare("move");
    object.Position = origin;
    compare("return");
    object.Visible = false;
    compare("hide");
    Check(partial.Color != initial, "the hidden object must change visible pixels");
    object.Visible = true;
    compare("show");
    object.Position.X += 512.f;
    compare("outside");
    object.Position = origin;
    compare("reenter");
    object.Direction = direction == FSO::LotView::Model::Direction::NORTH
        ? FSO::LotView::Model::Direction::SOUTH : FSO::LotView::Model::Direction::NORTH;
    compare("direction");
    object.Direction = direction;
    compare("restore");
    Check(partial.Color == initial, "restoring the object changed the image");
}
#endif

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
        Check(profile.rfind("camera-",0)==0 || profile=="default" || profile=="route" || profile=="prefilter" || profile=="worker" ||
              profile=="rtti-admission" || profile=="object-damage" ||
              profile=="person-check" || profile=="person-check-reference" ||
              profile=="native-hud-reference" || profile=="native-hud" ||
              profile=="native-hud-coverage" || profile=="native-hud-coverage-reference" ||
              profile=="bound-animation" || profile=="bound-animation-checked" ||
              profile=="model-pose-reference" || profile=="model-pose" || profile=="model-pose-checked" ||
              profile=="offscreen-model" || profile=="offscreen-model-reference" ||
              profile=="offscreen-model-camera" || profile=="offscreen-model-camera-reference","unknown profile");
#ifdef ODH_EQUIVALENCE_CANDIDATE
        FSO::SimAntics::Primitives::VMFindBestObjectForFunction::PortableFilteredSearch=profile=="prefilter";
        VMContext::PortableCastAdmission=profile=="rtti-admission";
        const bool personCheckProof = profile=="person-check" || profile=="person-check-reference";
        Engine::VMThread::PortablePersonCheck = profile=="person-check";
        FSO::Common::TS1AnimationBindingPolicy::Enabled=profile=="bound-animation" || profile=="bound-animation-checked";
        FSO::Common::TS1AnimationBindingPolicy::Verify=profile=="bound-animation-checked";
        FSO::Common::TS1ModelPosePolicy::Enabled=profile=="model-pose" || profile=="model-pose-checked";
        FSO::Common::TS1ModelPosePolicy::Verify=profile=="model-pose-checked";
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
#ifdef ODH_EQUIVALENCE_CANDIDATE
        const bool cameraProof=profile.rfind("camera-",0)==0;
        FSO::LotView::PortableSceneCollector::PrecomputeTexelAxes=profile=="camera-fast"||profile=="camera-batch";
        FSO::LotView::World::RetainPortableRotationTextures=profile=="camera-retain"||profile=="camera-batch";
        const bool offscreenProof = profile.rfind("offscreen-model", 0)==0;
        const bool offscreenEnabled = profile=="offscreen-model" || profile=="offscreen-model-camera";
        const bool cameraPath = profile=="offscreen-model-camera" || profile=="offscreen-model-camera-reference";
        const bool coverageProof=profile=="native-hud-coverage" || profile=="native-hud-coverage-reference";
        const int canvasWidth=offscreenProof||coverageProof||cameraProof?960:800, canvasHeight=offscreenProof||coverageProof||cameraProof?540:600;
#else
        constexpr int canvasWidth=800, canvasHeight=600;
#endif
        Check(lot.Load(house,canvasWidth,canvasHeight,64,error,house!=69),error);
        Check(lot.CanEnterLive(),"lot cannot enter Life");
        lot.VM()->SetGlobalValue(17,0);lot.VM()->SetGlobalValue(19,0);lot.VM()->SetGlobalValue(16,1);
        UIStrings strings;strings.Load((data/"GameData").string());
#ifdef ODH_EQUIVALENCE_CANDIDATE
        if (profile == "object-damage") CheckObjectDamage(lot);
        const bool hudProof=cameraProof || coverageProof || profile=="native-hud" || profile=="native-hud-reference";
        const bool modelPoseProof=offscreenProof || profile=="model-pose-reference" || profile=="model-pose" || profile=="model-pose-checked";
        if(hudProof) {
            lot.World()->State.PortablePoseBudget=false;
            lot.World()->State.PortablePreparedObjects=true;
            lot.World()->State.PortableSpriteGroups=true;
            lot.World()->State.PortableNativeStaticRoles=true;
            lot.World()->State.PortableNativeCensor=true;
            lot.World()->PublishAvatarReadModel=true;
            lot.World()->EnablePortableScene(true);
        }
        std::ofstream sceneOut, drawOut;
        if (cameraProof) {
            sceneOut.open(std::filesystem::path(argv[6]).parent_path()/"scene-hashes.csv");
            drawOut.open(std::filesystem::path(argv[6]).parent_path()/"world-draw-us.csv");
            Check(bool(sceneOut) && bool(drawOut), "camera proof ledgers");
        }
        size_t nativeFrames=0;
        size_t coveredNativeFrames=0,scannedCells=0;
        odh::vita::HudFrameCache coverageFrames;
        native_hud::NarrowResidualCoverage=profile=="native-hud-coverage";
#endif
        Canvas canvas(canvasWidth,canvasHeight);
#ifdef ODH_EQUIVALENCE_CANDIDATE
        canvas.EnableNativeHud(coverageProof || profile=="native-hud");
        canvas.EnableHudCoverage(coverageProof);
#endif
        LotScreen screen(&lot,&strings,&canvas,&canvas,true);
        double now=0;screen.NowMs=[&]{return now;};
#ifdef ODH_EQUIVALENCE_CANDIDATE
        VMContext::EnvironmentTrace={};
        VMContext::VisualEventsTrace={};
        const auto environmentPasses=lot.VM()->Context->EnvironmentObjectPasses;
        std::unique_ptr<odh::vita::FrameWorker> owner;
        if(profile=="worker") {
            owner=std::make_unique<odh::vita::FrameWorker>();
            Check(owner->Available(),"host frame worker unavailable");
        }
        auto seed=FSO::Common::TS1::NaturalPersonCRTStream().State;
        if (offscreenProof && house==85) {
            while (int(lot.World()->State.Rotation())!=1) lot.Rotate(1);
            for (int pass=0;pass<3 && lot.DisplayZoom()!=2;++pass) lot.Zoom(lot.DisplayZoom()<2?1:-1);
            lot.World()->State.CenterTile(st::Vector2(41.269f,22.732f));
        }
        const auto referenceCenter=lot.World()->State.CenterTile();
#endif
        for(int i=0;i<frames;++i) {
            int64_t wallUs=0,drawUs=0;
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
#ifdef ODH_EQUIVALENCE_CANDIDATE
                if(coverageProof && house==69 && frames>=90) {
                    if(i==frames-90)screen.SetMode(LotScreen::Mode::Buy);
                    if(i==frames-60)screen.SetMode(LotScreen::Mode::Build);
                    if(i==frames-30)screen.SetMode(LotScreen::Mode::Live);
                }
#endif
#ifdef ODH_EQUIVALENCE_CANDIDATE
                if(cameraProof) {
                    if(i==1) {
                        for(int turn=0;turn<4&&int(lot.World()->State.Rotation())!=1;++turn)lot.Rotate(1);
                        lot.World()->State.CenterTile(house==85?st::Vector2(41.269f,22.732f):st::Vector2(32.f,32.f));
                    }
                    if(i==4||i==20)lot.Rotate(1);
                    if(i==8)lot.Rotate(-1);
                    if(i==12)lot.Zoom(1);
                    if(i==16)lot.Zoom(-1);
                }
                if (cameraPath && i==frames/3) {
                    lot.Rotate(1);
                    lot.World()->State.CenterTile(house==85?st::Vector2(24.f,38.f):referenceCenter+st::Vector2(3.f,-2.f));
                }
                if (cameraPath && i==2*frames/3) {
                    lot.Rotate(-1);
                    lot.World()->State.CenterTile(referenceCenter);
                }
                if (offscreenProof) lot.ConfigurePortableModelPoses(offscreenEnabled,true);
                if (personCheckProof) lot.VM()->BeginPortableOwnerPass([] { return false; });
#endif
                lot.Update(1,true);
#ifdef ODH_EQUIVALENCE_CANDIDATE
                if (personCheckProof) lot.VM()->EndPortableOwnerBudget();
                if (offscreenProof) lot.ConfigurePortableModelPoses(offscreenEnabled,false);
                // App's original owner performs this visual pass after VM ticks.
                // Compare the same fractions with and without the portable policy.
                if(modelPoseProof) for(auto* entity:lot.VM()->Entities)
                    if(auto* avatar=dynamic_cast<VMAvatar*>(entity);avatar && !avatar->Dead)
                        avatar->FractionalAnim(float(i%4)*0.25f);
#endif
                if(!lot.Dialogs.empty())lot.RespondDialog(0,"");
                const auto drawBegan=std::chrono::steady_clock::now();
                lot.Draw();
                drawUs=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-drawBegan).count();
                screen.Draw();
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
            if(cameraProof) {
                const auto frame=lot.World()->PortableFrame();
                Check(bool(frame),"native world was not produced");
                sceneOut<<i<<','<<std::hex<<NativeSceneHash(*frame)<<std::dec<<'\n';
                size_t imageBytes=0;
                for(const auto& image:frame->Images)imageBytes+=image->rgba.size()*4+image->depth.size();
                drawOut<<i<<','<<int(lot.World()->State.Rotation())<<','<<lot.DisplayZoom()<<','<<frame->Images.size()<<','<<drawUs<<','<<imageBytes<<'\n';
            }
            if(coverageProof) {
                auto packet=coverageFrames.Capture(canvas.Px,canvas.Width,canvas.Height,canvas.HudCoverage());
                std::vector<uint32_t> raster;
                packet->Rasterize(raster);
                Check(raster==canvas.Px,"HUD coverage lost residual pixels");
                if(canvas.NativeHud() && canvas.HudCoverage()) {
                    ++coveredNativeFrames;
                    scannedCells+=coverageFrames.ScannedLast;
                }
            }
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
        if(coverageProof) {
            Check(coveredNativeFrames>0,"native HUD coverage was not exercised");
            std::printf("[native-hud-coverage-contract] native_frames=%zu scanned_cells=%zu\n",
                coveredNativeFrames,scannedCells);
        }
        if(coverageProof || profile=="native-hud") {
            Check(nativeFrames>0,"native HUD candidate was not exercised");
            std::printf("[native-hud-contract] materialized_frames=%zu\n",nativeFrames);
        }
        const auto& modelPoses=FSO::Common::TS1ModelPosePolicy::Counters;
        if(FSO::Common::TS1ModelPosePolicy::Enabled && house==85)
            Check(modelPoses.Reused>0,"model pose reuse was not exercised");
        if(FSO::Common::TS1ModelPosePolicy::Verify)
            Check(modelPoses.Verified==modelPoses.Reused,"model pose verification was incomplete");
        std::printf("[model-pose-contract] reused=%llu evaluated=%llu verified=%llu\n",
            static_cast<unsigned long long>(modelPoses.Reused),
            static_cast<unsigned long long>(modelPoses.Evaluated),
            static_cast<unsigned long long>(modelPoses.Verified));
        if (offscreenProof) {
            if (offscreenEnabled && house==85 && frames>=60)
                Check(modelPoses.OffscreenChannels>0 && modelPoses.OffscreenPalettes>0,"offscreen model candidate was not exercised");
            if (!offscreenEnabled)
                Check(!modelPoses.OffscreenChannels && !modelPoses.OffscreenPalettes,"reference deferred visual models");
            std::printf("[offscreen-model-contract] channels=%llu palettes=%llu on_demand=%llu\n",
                static_cast<unsigned long long>(modelPoses.OffscreenChannels),
                static_cast<unsigned long long>(modelPoses.OffscreenPalettes),
                static_cast<unsigned long long>(modelPoses.OffscreenOnDemand));
        }
        const auto& bindings=FSO::Common::TS1AnimationBindingPolicy::Counters;
        if(FSO::Common::TS1AnimationBindingPolicy::Enabled)Check(bindings.BoundPoses>0,"bound animation was not exercised");
        std::printf("[bound-animation-contract] poses=%llu motions=%llu fallbacks=%llu\n",
            static_cast<unsigned long long>(bindings.BoundPoses),
            static_cast<unsigned long long>(bindings.BoundMotions),
            static_cast<unsigned long long>(bindings.FallbackPoses));
        const auto& environment=VMContext::EnvironmentTrace;
        std::printf("[environment-contract] passes=%llu keys=%llu changed=%llu resets=%llu fallbacks=%llu peak_bytes=%llu\n",
            static_cast<unsigned long long>(lot.VM()->Context->EnvironmentObjectPasses-environmentPasses),
            static_cast<unsigned long long>(environment.Slots),static_cast<unsigned long long>(environment.Changed),
            static_cast<unsigned long long>(environment.Resets),static_cast<unsigned long long>(environment.Fallbacks),
            static_cast<unsigned long long>(environment.PeakBytes));
        if (VMContext::UsePortableVisualEvents()) {
            const auto& visual = VMContext::VisualEventsTrace;
            Check(visual.Collects > 0 && visual.Fallbacks == 0, "visual events were not exercised on the indexed game roster");
            std::printf("[visual-events-contract] collects=%llu rebuilds=%llu count_inputs=%llu graphics_inputs=%llu fallbacks=%llu grid_builds=%llu grid_reused=%llu\n",
                static_cast<unsigned long long>(visual.Collects), static_cast<unsigned long long>(visual.Rebuilds),
                static_cast<unsigned long long>(visual.CountInputs), static_cast<unsigned long long>(visual.GraphicsInputs),
                static_cast<unsigned long long>(visual.Fallbacks), static_cast<unsigned long long>(visual.GridBuilds),
                static_cast<unsigned long long>(visual.GridReused));
        }
#endif
        Check(bool(out) && bool(timing),"ledger write failed");
        return 0;
    } catch(const std::exception& error) {
        std::cerr<<error.what()<<'\n';return 1;
    }
}
