// SPDX-License-Identifier: MPL-2.0
// Exercise exact-camera handover with a deliberately held scene worker.
#include "VitaSceneStage.h"
#include "VitaLotProducer.h"
#include "VitaDisplayClock.h"
#include "VitaCadenceLedger.h"
#include <future>
#include "VitaImageLifetime.h"
#include "common/VitaSpritePayloadCache.h"
#include "world/utils/_2DWorldBatch.h"
#include "core/io.h"
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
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
    auto& shadow=scene.List.sprite(sprite,2,2);
    shadow.depth=ts::DepthMode::Plane;
    shadow.ground_shadow=true;
    shadow.db=0.125f;
    shadow.dc=6;
    Check(PickDisplayedObject(scene,3,3,0,1)==11,"a shadow cannot intercept the object beneath it");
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

void CheckFrameStorage() {
    PortableSceneFramePool pool;
    auto first=pool.Acquire();
    first->Width=17;
    first->Images.push_back(std::make_shared<PortableSceneImage>());
    first->ObjectSprites.push_back(std::make_shared<PortableSpriteGroup>());
    pool.Prime(*first);
    std::weak_ptr<PortableSceneFrame> retired=first;
    auto copy=pool.Acquire(first.get());
    Check(copy!=first && copy->Width==17 && copy->Images==first->Images,"copy changed the immutable packet");
    first.reset();
    Check(retired.expired(),"the retired publication still has a live identity");
    auto second=pool.Acquire();
    Check(second->Width==0 && second->Images.empty() && second->ObjectSprites.empty(),"reused packet retained data");
    Check(copy->Width==17 && !copy->Images.empty(),"reusing a packet changed a held copy");
    pool.Reset();
    Check(copy->Width==17 && second->Width==0,"reset changed published packets");
    // The last consumer can retire a packet from another thread after the
    // producer has switched lots and detached the old storage pool.
    std::thread consumer([held=std::move(copy)]() mutable {held.reset();});
    consumer.join();

    PortableSceneCollector collector;
    collector.EnableSpriteGroups(true);
    collector.Begin(8,8);collector.SaveObject(1,0);collector.Finish();
    auto published=collector.Latest();
    collector.Begin(8,8);Check(collector.AppendObject(1),"retained group lost between frames");collector.Finish();
    collector.Begin(8,8);collector.Finish();
    collector.Begin(8,8);Check(!collector.AppendObject(1),"unseen group survived the next publication");collector.Finish();
    Check(published->ObjectSprites.size()==1,"later frame mutated previously published groups");
}

// Two real compressed SPR2 payloads are decoded by the two stage policies.
// Mixed indexed fallback groups and reordered raw groups must keep the same
// final draw commands, image bytes, depth and picking identity.
void CheckOwnedObjectGroups() {
    const auto path=std::filesystem::temp_directory_path()/
        ("odh-owned-sprite-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".bin");
    struct RemoveFile {
        std::filesystem::path Path;
        ~RemoveFile() {std::error_code error;std::filesystem::remove(Path,error);}
    } cleanup{path};
    const auto payload=[](uint8_t color) {
        st::Writer writer(st::Endian::Little);
        writer.WriteUInt16(2);writer.WriteUInt16(2);writer.WriteUInt32(3);
        writer.WriteUInt16(1);writer.WriteUInt16(0);writer.WriteUInt16(0);writer.WriteUInt16(0);
        for (int row=0;row<2;++row) {
            writer.WriteUInt16(8);writer.WriteUInt16(0x2002);
            writer.WriteByte(10);writer.WriteByte(color);
            writer.WriteByte(20);writer.WriteByte(color+1);
        }
        writer.WriteUInt16(0xA000);
        return writer.ToArray();
    };
    const auto pixelsA=payload(1),pixelsB=payload(3);
    {
        std::ofstream out(path,std::ios::binary);
        out.write(reinterpret_cast<const char*>(pixelsA.data()),pixelsA.size());
        out.write(reinterpret_cast<const char*>(pixelsB.data()),pixelsB.size());
        Check(bool(out),"write SPR2 fixture");
    }
    auto palettes=std::make_shared<std::vector<PortableSpritePalette>>(1);
    palettes->front().ID=1;
    for (unsigned i=0;i<5;++i) palettes->front().Colors[i]=st::Color(i*50,10,100,255);
    auto asset=[&](int64_t offset,size_t length) {
        auto result=std::make_shared<PortableRawSpriteAsset>();
        result->Path=path.string();result->Offset=offset;result->Length=uint32_t(length);
        result->Version=1001;result->DefaultPalette=1;result->Palettes=palettes;
        result->HasHeader=true;result->KnownWidth=result->KnownHeight=2;result->KnownFlags=3;
        return result;
    };
    const auto a=asset(0,pixelsA.size()),b=asset(pixelsA.size(),pixelsB.size());
    auto raw=[&](const auto& image,int x,int id) {
        auto group=std::make_shared<PortableRawSpriteGroup>();
        PortableRawSprite item;item.Asset=image;item.Object=id;item.X=x;
        item.BaseLine=3;item.BackDepth=-4;item.Step=-1;group->push_back(item);
        return group;
    };
    const auto one=raw(a,1,11),two=raw(a,4,12),three=raw(b,2,13);
    auto terrain=std::make_shared<PortableSceneImage>();terrain->width=terrain->height=8;terrain->rgba.assign(64,0xffffffffu);
    auto fallbackImage=std::make_shared<PortableSceneImage>();
    fallbackImage->width=fallbackImage->height=2;fallbackImage->rgba.assign(4,0xff00ff00u);
    auto fallback=std::make_shared<PortableSpriteGroup>();
    fallback->push_back({0,0,0,31,-2,-1,0xffffffffu,true,1});
    auto source=[&](std::vector<std::shared_ptr<const PortableRawSpriteGroup>> groups,int width=8) {
        auto frame=std::make_shared<PortableSceneFrame>();frame->Terrain=terrain;
        frame->Width=width;frame->Height=8;frame->ImageGeneration=1;frame->Images={fallbackImage};
        frame->RawObjectSprites=std::move(groups);
        for (const auto& group:frame->RawObjectSprites) frame->ObjectSprites.push_back(group?nullptr:fallback);
        return frame;
    };
    const auto checkScenes=[](const Scene& indexed,const Scene& owned) {
        Check(indexed.Keys==owned.Keys && indexed.List.cmds.size()==owned.List.cmds.size(),"owned group order differs");
        for (size_t i=0;i<indexed.List.cmds.size();++i) {
            const auto& x=indexed.List.cmds[i];const auto& y=owned.List.cmds[i];
            Check(x.kind==y.kind && x.owner==y.owner && x.x==y.x && x.y==y.y && x.depth==y.depth &&
                x.dc==y.dc && x.color==y.color && x.src_w==y.src_w && x.src_h==y.src_h &&
                x.image->rgba==y.image->rgba && x.image->depth==y.image->depth,"owned sprite command differs");
        }
        for (int y=0;y<8;++y) for (int x=0;x<8;++x)
            Check(PickDisplayedObject(indexed,x,y,0,1)==PickDisplayedObject(owned,x,y,0,1),"owned sprite pick differs");
    };
    RawSpriteComposer indexed(true),owned(true,true);
    auto first=source({one,nullptr,two});
    auto firstIndexed=indexed.Compose(first),firstOwned=owned.Compose(first);
    Check(firstOwned->Images.size()==1 && firstOwned->OwnedObjectImageBytes==20,"shared owned image counted twice");
    Scene indexedScene(firstIndexed,true),ownedScene(firstOwned,true);
    Check(indexedScene.List.cmds.size()==4,"fixture did not decode both raw sprites");
    checkScenes(indexedScene,ownedScene);
    auto moved=source({three,two,nullptr});
    auto nextIndexed=indexed.Compose(moved),nextOwned=owned.Compose(moved);
    Check(nextOwned->OwnedObjectSprites[1]==firstOwned->OwnedObjectSprites[2],"reordered retained group was remapped");
    Check(nextOwned->OwnedObjectImageBytes==40 && nextOwned->Images.size()==1,"owned image budget missed active groups");
    Scene indexedNext(nextIndexed,true,&indexedScene),ownedNext(nextOwned,true,&ownedScene);
    checkScenes(indexedNext,ownedNext);
    Check(ownedNext.GroupsReused>=2,"reordered owned and fallback groups should retain prepared commands");
    const auto indexedDamage=GroupedDamage(indexedScene,indexedNext,8,8);
    const auto ownedDamage=GroupedDamage(ownedScene,ownedNext,8,8);
    Check(indexedDamage.size()==ownedDamage.size(),"owned group damage count differs");
    for (size_t i=0;i<indexedDamage.size();++i) {
        const auto& x=indexedDamage[i];const auto& y=ownedDamage[i];
        Check(x.x0==y.x0 && x.y0==y.y0 && x.x1==y.x1 && x.y1==y.y1,"owned group damage differs");
    }
    auto clipped=source({two},3);
    auto clippedOwned=owned.Compose(clipped);
    Check(clippedOwned->OwnedObjectSprites[0]->empty() && clippedOwned->OwnedObjectImageBytes==0,"viewport reuses a stale visible group");
    checkScenes(Scene(indexed.Compose(clipped)),Scene(clippedOwned));
    // The same two graphics become one shared appearance, while placement,
    // lighting and the active dynamic layer are captured independently.
    using namespace FSO::LotView::Utils;
    auto appearance=std::make_shared<PortableRawAppearance>();
    PortableRawAppearanceSprite normal,dynamic;
    normal.Sprite.Asset=a;normal.Sprite.X=1;normal.Sprite.BaseLine=3;
    normal.DepthPosition=st::Vector3(1.25f,0.f,-.25f);
    dynamic=normal;dynamic.Sprite.Asset=b;dynamic.Sprite.X=3;
    dynamic.DynamicBit=65;dynamic.Luminous=true;
    appearance->push_back(normal);appearance->push_back(dynamic);
    _2DWorldBatch batch;
    std::vector<st::Color> colors(65536,st::Color::White());
    colors[7]=st::Color(100,180,210,255);batch.AmbientLight=colors.data();
    auto rawInstances=[&](WorldRotation rotation,bool dynamicOn) {
        WorldCamera camera;camera.Rotation=rotation;
        batch.Begin(&camera);batch.SetScroll({-1.25f,0.5f});
        batch.OffsetPixel({0.75f,2.25f});batch.OffsetTile({1.25f,2.f,.125f});batch.SetObjID(55);
        auto expanded=std::make_shared<PortableRawSpriteGroup>();
        auto instance=std::make_shared<PortableRawSpriteGroup>();
        instance->Instance.Appearance=appearance;instance->Instance.Flags2=dynamicOn?2:0;
        batch.PrepareRawInstance(instance->Instance,7,false,true,false);
        for (const auto& item:*appearance) {
            if (item.DynamicBit>=0 && !dynamicOn) continue;
            auto sprite=item.Sprite;sprite.Opaque=true;
            batch.PrepareRawSprite(sprite,item.DepthPosition,item.Luminous?65535:7);
            expanded->push_back(sprite);
        }
        batch.End();
        auto prepared=source({instance});auto original=source({expanded});
        return std::make_pair(original,prepared);
    };
    for (auto rotation:{WorldRotation::TopLeft,WorldRotation::TopRight,WorldRotation::BottomLeft,WorldRotation::BottomRight}) {
        for (bool dynamicOn:{false,true}) {
            auto frames=rawInstances(rotation,dynamicOn);
            RawSpriteComposer oldPath(true,true),newPath(true,true);
            checkScenes(Scene(oldPath.Compose(frames.first)),Scene(newPath.Compose(frames.second)));
        }
    }
    auto shared=std::make_shared<FSO::Files::VitaSpritePayloadCache>();
    shared->Insert(path.string(),0,pixelsA);
    shared->Insert(path.string(),pixelsA.size(),pixelsB);
    auto prepared=rawInstances(WorldRotation::TopLeft,true);
    RawSpriteComposer fromDisk(true,true);auto diskFrame=fromDisk.Compose(prepared.first);
    prepared.second->WarmSpritePayloads=shared;
    Check(std::filesystem::remove(path),"remove fixture before immutable payload read");
    RawSpriteComposer fromWarm(true,true);
    checkScenes(Scene(diskFrame),Scene(fromWarm.Compose(prepared.second)));
    ImageLifetime lifetime;
    {
        PortableSceneFrame imageFrame;
        auto group=std::make_shared<PortableOwnedSpriteGroup>();
        group->push_back({{},std::make_shared<PortableSceneImage>()});
        imageFrame.OwnedObjectSprites={group};
        Check(lifetime.Observe(imageFrame).Added==1,"local image not registered");
        Check(lifetime.Observe(imageFrame).Added==0,"unchanged local group registered twice");
    }
    Check(lifetime.Observe(PortableSceneFrame{}).Retired.size()==1,"local image lifetime pinned after group retirement");
}

void CheckExactSnapshotVersions() {
    PoseComposer composer([](const auto&,auto&){});
    auto frame=[](int boneVersion,int lightVersion,uintptr_t identity) {
        auto scene=std::make_shared<PortableSceneFrame>();
        scene->Width=scene->Height=8;
        auto snapshot=std::make_shared<PortableAvatarReadModel>();
        snapshot->BoundedPoses=true;snapshot->ExactVersions=true;
        auto& actor=snapshot->Actors.emplace_back();
        actor.Pose.Object=1;actor.Pose.Projection=FSO::Vitaboy::Matrix::Identity();
        actor.Pose.Bones.push_back(FSO::Vitaboy::Matrix::CreateTranslation(st::Vector3(float(boneVersion),0,0)));
        actor.Pose.Lighting.emplace();actor.Pose.Lighting->Ambient[0]=float(lightVersion);
        actor.Identity=identity;
        actor.BindingIdentities={5};
        scene->AvatarReadModel=std::move(snapshot);
        return scene;
    };
    Check(composer.Compose(frame(0,0,1))->AvatarPosesBuilt==1,"initial exact pose missing");
    Check(composer.Compose(frame(0,0,1))->AvatarPosesReused==1,"identical snapshot rebuilt pose");
    Check(composer.Compose(frame(1,0,1))->AvatarPosesBuilt==1,"bone change reused stale pose");
    Check(composer.Compose(frame(1,1,1))->AvatarPosesBuilt==1,"lighting change reused stale pose");
    Check(composer.Compose(frame(1,1,2))->AvatarPosesBuilt==1,"replacement actor reused stale pose");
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

static void CheckSimulationHandshake() {
    VitaSimulationGate gate;
    gate.Start();
    std::future<bool> first,second,stopped;
    struct StopOnExit { VitaSimulationGate& Gate; ~StopOnExit(){ Gate.Stop(); } } onExit{gate};
    Check(!gate.ReadyBeforeSwap(), "early input admitted before the first publication");
    Check(!gate.ReadyForInput(), "input admitted before the first publication");
    gate.Presented(1);
    Check(!gate.ReadyBeforeSwap(), "early input admitted while the simulation is busy");
    Check(!gate.ReadyForInput(), "input admitted while the simulation is busy");
    first=std::async(std::launch::async,[&]{return gate.FinishBatchAndWait(1);});
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    while (!gate.ReadyForInput())
        Check(std::chrono::steady_clock::now()<deadline,"simulation completion was lost");
    Check(gate.ReadyBeforeSwap(), "completed batch unavailable before swap");
    gate.Advance();
    Check(first.get(), "a completed batch did not resume");
    Check(!gate.ReadyBeforeSwap(), "early acknowledgement reused");

    // Sequences can jump when a partial VM sweep suppresses a publication.
    second=std::async(std::launch::async,[&]{return gate.FinishBatchAndWait(5);});
    auto neutral=[] { return true; };
    bool early=false;
    while (!(early=gate.AdvancePrepared(5,neutral)))
        Check(std::chrono::steady_clock::now()<deadline,"prepared publication could not advance");
    Check(early && second.get(),"early release did not unblock the exact batch");
    stopped=std::async(std::launch::async,[&]{return gate.FinishBatchAndWait(6);});
    gate.Presented(5);
    Check(!gate.ReadyBeforeSwap() && !gate.ReadyForInput(),"late draw released its successor");
    Check(!gate.AdvancePrepared(5,neutral),"the same prepared ticket released twice");
    Check(!gate.AdvancePrepared(7,neutral),"a future prepared ticket released the wrong batch");

    // A command polled before lookahead keeps the existing FIFO handoff.
    std::deque<int> input{11,17};
    bool pollRan=false;
    const auto inputPending=[&] { pollRan=true;return input.empty(); };
    while (!pollRan) {
        Check(!gate.AdvancePrepared(6,inputPending),"pending input allowed lookahead");
        Check(std::chrono::steady_clock::now()<deadline,"action poll did not run");
    }
    Check(input==std::deque<int>{11,17},"lookahead consumed or reordered queued input");
    Check(!gate.AdvancePrepared(6,[&]{gate.Stop();return true;}),
        "stop during the unlocked poll granted a stale permit");
    Check(!stopped.get(), "shutdown left the worker waiting at a prepared ticket");

    gate.Start();
    Check(!gate.ReadyBeforeSwap() && !gate.ReadyForInput(),"start reused a ticket from the previous lot");
}

static void CheckPreparedDamageBase() {
    auto terrain=std::make_shared<PortableSceneImage>();
    terrain->width=terrain->height=4;terrain->rgba.assign(16,0xffffffffu);
    auto make=[&] {
        auto frame=std::make_shared<PortableSceneFrame>();
        frame->Width=frame->Height=4;frame->Terrain=terrain;
        return frame;
    };
    auto displayed=make(),drawing=make(),next=make();
    const auto a=BuildNativeScenePlan(displayed,{},true);
    const auto b=BuildNativeScenePlan(drawing,a,true);
    const auto early=BuildNativeScenePlan(next,a,true);
    Check(a && b && early && early->HasDamageFor(displayed.get()),
        "early scene did not retain its true damage base");
    Check(!early->HasDamageFor(drawing.get()) && !early->HasDamageFor(nullptr),
        "the presenter accepted damage computed for a different displayed frame");
    const auto refreshed=BuildNativeScenePlan(next,a,true,[&]{return b;});
    Check(refreshed && refreshed->HasDamageFor(drawing.get()) && !refreshed->HasDamageFor(displayed.get()),
        "refreshed scene did not use the confirmed displayed frame");
}

static void CheckBufferedCadence() {
    namespace fs=std::filesystem;
    const auto directory=fs::temp_directory_path()/
        ("odh-cadence-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(directory);
    struct RemoveOnExit {
        fs::path Directory;
        ~RemoveOnExit() { std::error_code error; fs::remove_all(Directory,error); }
    } cleanup{directory};
    const auto bufferedPath=directory/"buffered.csv", streamedPath=directory/"streamed.csv";
    CadenceLedger buffered,streamed;
    Check(buffered.Start(bufferedPath.string(),true) && streamed.Start(streamedPath.string()),
          "cadence ledgers could not start");
    const auto header=fs::file_size(bufferedPath);
    auto frame=simapp::FramePresentation{};
    frame.scene=simapp::FramePresentation::Scene::Lot;
    frame.house=94;
    for (unsigned i=1;i<=1500;++i) {
        frame.modal=(i%2)==0;
        const auto source=frame.modal ? CadenceLedger::Source::Repeat : CadenceLedger::Source::Ordinary;
        for (auto* ledger : {&buffered,&streamed})
            ledger->Record(frame,33333*i,4+i/2,source,true,frame.modal,false,2,2,1,7+i/2);
    }
    Check(fs::file_size(streamedPath)>header && fs::file_size(bufferedPath)==header,
          "buffered rows hit storage during the frame loop");
    Check(buffered.Finish() && streamed.Finish(),"cadence ledger failed at shutdown");
    const auto text=[](const fs::path& path) {
        std::ifstream file(path,std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file),std::istreambuf_iterator<char>());
    };
    Check(text(bufferedPath)==text(streamedPath),"deferred output changed the cadence CSV");

    const auto overflowPath=directory/"overflow.csv";
    CadenceLedger limit;
    Check(limit.Start(overflowPath.string(),true),"limited cadence ledger could not start");
    for (unsigned i=0;i<16385;++i)
        limit.Record(frame,33333*i,7,CadenceLedger::Source::Ordinary,true,false,false,2,2,1,3);
    Check(!limit.Finish(),"an overflowing trace was treated as complete");
    Check(text(overflowPath).find("# end id=16385 dropped=1 write_failures=0")!=std::string::npos,
          "cadence footer omitted the discarded row");
}
static void CheckPacingBackoff() {
    DisplayClock clock;
    clock.Reset(DisplayClock::Policy::Adaptive);
    uint16_t count = 65530;
    clock.Submit(count, 9, false);
    for (unsigned windows : {1u, 2u, 4u, 8u, 16u, 16u}) {
        for (int i = 0; i < 180; ++i) clock.Submit(count += 2, 19, false);
        Check(clock.Target() == 2, "late windows did not hold 30 Hz");
        for (unsigned i = 1; i < windows * 120; ++i) clock.Submit(count += 2, 9, false);
        Check(clock.Target() == 2, "the adaptive backoff ended too early");
        clock.Submit(count += 2, 9, false);
        Check(clock.Target() == 1, "a full recovery interval did not return to 60 Hz");
    }
}

int main() {
    try {
        CheckSimulationHandshake();
        CheckPreparedDamageBase();
        CheckBufferedCadence();
        CheckPacingBackoff();
        CheckDisplayedHover();
        CheckOwnedObjectGroups();
        CheckExactSnapshotVersions();
        CheckContinuousScene();
        PortableSceneFramePool::Enabled=true;
        CheckFrameStorage();
        CheckOwnedObjectGroups();
        CheckExactSnapshotVersions();
        CheckContinuousScene();
        PortableSceneFramePool::Enabled=false;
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
