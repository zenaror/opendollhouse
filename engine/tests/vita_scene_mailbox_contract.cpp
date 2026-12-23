// SPDX-License-Identifier: MPL-2.0
// Exercise exact-camera handover with a deliberately held scene worker.
#include "VitaSceneStage.h"
#include "VitaLotProducer.h"
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>

using namespace odh::vita;
using namespace FSO::LotView;
namespace {
void Check(bool value,const char* message) {
    if(!value)throw std::runtime_error(message);
}

struct Gate {
    std::mutex Mutex;
    std::condition_variable Changed;
    unsigned Entered=0,Released=0;
    bool Stop=false;
    void Build(const std::vector<PortablePoseInput>&,std::vector<PortablePoseOutput>&) {
        std::unique_lock<std::mutex> lock(Mutex);
        const auto id=++Entered;
        Changed.notify_all();
        Changed.wait(lock,[&]{return Stop || Released>=id;});
    }
    void WaitEntered(unsigned count) {
        std::unique_lock<std::mutex> lock(Mutex);
        Check(Changed.wait_for(lock,std::chrono::seconds(5),[&]{return Entered>=count;}),"worker did not enter");
    }
    void Release(unsigned count) {
        std::lock_guard<std::mutex> lock(Mutex);
        Released=count;Changed.notify_all();
    }
    void Unblock() {
        std::lock_guard<std::mutex> lock(Mutex);
        Stop=true;Changed.notify_all();
    }
};

std::shared_ptr<PortableSceneFrame> Frame(std::shared_ptr<const PortableSceneImage> terrain,int version) {
    auto raw=std::make_shared<PortableSceneFrame>();
    raw->Width=raw->Height=2;
    raw->Terrain=std::move(terrain);
    raw->ImageGeneration=1;
    auto avatars=std::make_shared<PortableAvatarReadModel>();
    PortableAvatarReadModel::Actor actor{};
    actor.Pose.Object=1;actor.PoseVersion=version;
    avatars->Actors.push_back(actor);
    raw->AvatarReadModel=avatars;
    return raw;
}

void WaitReady(SceneStage& stage,const std::shared_ptr<const PortableSceneFrame>& raw) {
    auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while(!stage.ReadyFor(raw,false)) {
        Check(std::chrono::steady_clock::now()<deadline,"exact packet never became ready");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void CheckDisplayedHover() {
    auto terrain=std::make_shared<PortableSceneImage>();
    terrain->width=terrain->height=8;terrain->rgba.assign(64,0xffffffffu);
    auto frame=std::make_shared<PortableSceneFrame>();
    frame->Width=frame->Height=8;frame->Terrain=terrain;
    Scene scene(frame);
    PortableSceneImage sprite;
    sprite.width=sprite.height=4;sprite.rgba.assign(16,0xffffffffu);sprite.depth.assign(16,255);
    auto& near=scene.List.sprite(sprite,2,2);near.owner=11;near.depth=ts::DepthMode::Sprite;near.dc=5;
    auto& far=scene.List.sprite(sprite,2,2);far.owner=12;far.depth=ts::DepthMode::Plane;far.dc=2;
    Check(PickDisplayedObject(scene,3,3,0,1)==11,"depth order must win over sprite submission order");
    sprite.rgba[5]=0;
    Check(PickDisplayedObject(scene,3,3,0,1)==0,"transparent texel must not pick a sprite");
    Check(PickDisplayedObject(scene,6,6,2,2)==11,"scaled radius must find adjacent opaque texel");
    PortableSceneImage skin;
    skin.width=skin.height=2;skin.rgba.assign(4,0xffffffffu);
    ts::DrawMesh mesh;
    mesh.x0=mesh.y0=2;mesh.x1=mesh.y1=6;
    ts::MeshTri tri{};
    tri.texture=&skin;tri.px[0]=2;tri.py[0]=2;tri.px[1]=6;tri.py[1]=2;tri.px[2]=2;tri.py[2]=6;
    for(int i=0;i<3;++i){tri.dv[i]=6;tri.tint[i]=0xffffffffu;}
    mesh.tris.push_back(tri);scene.List.mesh(mesh,21);
    Check(PickDisplayedObject(scene,3,3,0,1)==21,"presented mesh must be pickable without a new pose");
    auto& wall=scene.List.sprite(sprite,2,2);wall.depth=ts::DepthMode::Plane;wall.dc=7;
    Check(PickDisplayedObject(scene,2,2,0,1)==0,"visible wall must occlude the mesh and sprite");
    skin.rgba.clear();
    Check(!PickDisplayedObject(scene,3,3,0,1).has_value(),"missing image needs regular picking fallback");
}

void CheckContinuousScene() {
    Gate gate;
    SceneStage stage([&](const auto& input,auto& output){gate.Build(input,output);},true,false,false,true);
    struct ReleaseOnExit {Gate& Owner;~ReleaseOnExit(){Owner.Unblock();}} cleanup{gate};
    auto terrain=std::make_shared<PortableSceneImage>();
    terrain->width=terrain->height=2;terrain->rgba.assign(4,0xffffffffu);
    auto publication=[&](uint64_t sequence) {
        auto packet=std::make_shared<VitaLotPublication>();
        packet->Sequence=sequence;
        packet->World=Frame(terrain,int(sequence));
        packet->Pixels=std::make_shared<const std::vector<uint32_t>>(4,uint32_t(sequence));
        return packet;
    };
    const auto one=publication(1),two=publication(2),three=publication(3);
    Check(stage.BeginContinuous({}),"continuous scene worker unavailable");
    Check(stage.SubmitContinuous(one),"first publication rejected");
    gate.WaitEntered(1);
    Check(stage.SubmitContinuous(two) && stage.SubmitContinuous(three),"pending publications rejected");
    for(int i=0;i<100;++i)Check(!stage.TakeContinuous(),"held scene exposed a partial publication");
    gate.Release(1);
    // The worker must start the latest pending frame without a host poll or
    // a request to harvest the first result.
    gate.WaitEntered(2);
    auto first=stage.TakeContinuous();
    Check(first && first->Source==one && first->Plan && !first->Plan->Data->Frame->AvatarReadModel,
        "continuous first world/HUD transaction was not completed");
    stage.SetContinuousDisplayed(first->Plan);
    gate.Release(2);
    std::optional<ContinuousScenePublication> latest;
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while(!(latest=stage.TakeContinuous())) {
        Check(std::chrono::steady_clock::now()<deadline,"continuous latest publication never arrived");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Check(latest->Source==three && latest->Source->Pixels==three->Pixels && latest->Plan &&
        latest->Plan->Data->Frame->Terrain==terrain,"pending replacement dissociated world and HUD");
    Check(latest->Plan->Base==first->Plan->Data->Frame,
        "damage base did not follow the presentation that completed during scene composition");
    const auto stats=stage.EndContinuous();
    Check(stats.Submitted==3 && stats.Started==2 && stats.Completed==2 && stats.Taken==2 &&
        stats.PendingOverwritten==1 && !stats.Failed,"continuous queue counters differ");
    Check(!stage.SubmitContinuous(two),"stopped worker accepted a new publication");
    Check(stage.BeginContinuous(latest->Plan),"continuous worker could not restart");
    Check(stage.SubmitContinuous(publication(4)),"restart publication rejected");
    gate.WaitEntered(3);
    stage.RequestContinuousStop();
    Check(!stage.SubmitContinuous(publication(5)) && !stage.TakeContinuous(),"stop exposed stale pending data");
    gate.Release(3);
    Check(!stage.EndContinuous().Failed,"worker failed to drain on active input");

    Check(stage.BeginContinuous(latest->Plan),"continuous worker could not start a new interval");
    Check(stage.SubmitContinuous(publication(6)),"first completed replacement rejected");
    gate.WaitEntered(4);
    Check(stage.SubmitContinuous(publication(7)),"second completed replacement rejected");
    gate.Release(4);gate.WaitEntered(5);
    Check(stage.SubmitContinuous(publication(8)),"third completed replacement rejected");
    gate.Release(5);gate.WaitEntered(6);
    auto replacement=stage.TakeContinuous();
    Check(replacement && replacement->Source->Sequence==7 && replacement->Source->Pixels->front()==7,
        "latest complete publication did not replace an unconsumed frame");
    stage.RequestContinuousStop();gate.Release(6);
    const auto replacedStats=stage.EndContinuous();
    Check(replacedStats.Completed==2 && replacedStats.CompleteOverwritten==1 && replacedStats.Taken==1,
        "completed replacement counters differ");
}
}

int main() {
    try {
        CheckDisplayedHover();
        CheckContinuousScene();
        Gate gate;
        SceneStage stage([&](const auto& input,auto& output){gate.Build(input,output);},
                         true,false,false,true);
        struct ReleaseOnExit {Gate& Owner;~ReleaseOnExit(){Owner.Unblock();}} cleanup{gate};
        Check(stage.Asynchronous(),"scene worker unavailable");
        auto oldTerrain=std::make_shared<PortableSceneImage>();
        oldTerrain->width=oldTerrain->height=2;oldTerrain->rgba.assign(4,0xffffffffu);
        auto newTerrain=std::make_shared<PortableSceneImage>(*oldTerrain);
        auto first=Frame(oldTerrain,1);
        auto changed=Frame(newTerrain,2);
        stage.Queue(first,{});
        gate.WaitEntered(1);
        Check(!stage.ReadyFor(first,false),"held initial packet reported ready");
        gate.Release(1);WaitReady(stage,first);
        const auto original=stage.Resolve(first,false);
        Check(original.FrameData && original.FrameData->Terrain==oldTerrain,"wrong initial packet");
        stage.Queue(changed,original.Plan);
        gate.WaitEntered(2);
        for(int i=0;i<100;++i) {
            Check(!stage.ReadyFor(changed,false),"held camera packet reported exact readiness");
            Check(!stage.ReadyFor(changed,true),"an incompatible camera must not count as current");
            Check(stage.ReadyFor(first,true),"retained previous camera cannot be presented");
        }
        Check(stage.BlockingWaits().Count==0,"readiness polls waited on the composer");
        gate.Release(2);WaitReady(stage,changed);
        const auto result=stage.Resolve(changed,false);
        Check(result.FrameData && result.FrameData->Terrain==newTerrain && !result.Stale,
              "exact camera did not publish");
        Check(stage.BlockingWaits().Count==0,"exact ready result should not block");
        std::cout<<"PASS: held initial and changed-camera packets, 300 nonblocking readiness polls, exact publications\n";
        return 0;
    } catch(const std::exception& error) {
        std::cerr<<error.what()<<'\n';return 1;
    }
}
