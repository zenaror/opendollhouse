/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaSceneStage.h"
#include "VitaLotProducer.h"
#include "core/fast_clock.h"
#include <condition_variable>
#include <cstdio>
#include <stdexcept>
#include <utility>
#if defined(__vita__)
#include <psp2/kernel/threadmgr.h>
#endif

namespace odh::vita {
namespace {
double Since(ts::FastClock::time_point start) {
    return std::chrono::duration<double,std::milli>(ts::FastClock::now()-start).count();
}
}

struct SceneStage::ContinuousState {
    std::mutex Mutex;
    std::condition_variable Wake;
    std::shared_ptr<const VitaLotPublication> Pending;
    ts::FastClock::time_point PendingAt;
    std::optional<ContinuousScenePublication> Latest;
    ScenePlan Displayed;
    ContinuousSceneStats Stats;
    std::exception_ptr Failure;
    bool Started=false,Stop=false;
#if defined(__vita__)
    SceUID Semaphore=sceKernelCreateSema("odh_scene_mailbox",0,0,1,nullptr);
    SceUID PlanSemaphore=-1;
    ~ContinuousState() {
        if (Semaphore>=0) sceKernelDeleteSema(Semaphore);
        if (PlanSemaphore>=0) sceKernelDeleteSema(PlanSemaphore);
    }
#else
    std::condition_variable PlanReady;
#endif
    bool NotifyPresenter=false, PresenterWaiting=false, RetainCameraLayer=false;

    void ConfigurePresenter(bool enable) {
#if defined(__vita__)
        if (enable && PlanSemaphore<0)
            PlanSemaphore=sceKernelCreateSema("odh_plan_complete",0,0,1,nullptr);
        enable=enable && PlanSemaphore>=0;
#endif
        NotifyPresenter=enable;
    }

    // Protected by Mutex. Pending raw scenes wake the composer; only a
    // completed plan (or shutdown) can wake the waiting presenter.
    void SignalPresenter() {
        if (!PresenterWaiting) return;
#if defined(__vita__)
        sceKernelSignalSema(PlanSemaphore,1);
#else
        PlanReady.notify_one();
#endif
    }

    bool WaitForPlan(std::unique_lock<std::mutex>& lock,unsigned waitUs) {
        if (!NotifyPresenter || !waitUs || Stop || !Started) return false;
        const auto deadline=ts::FastClock::now()+std::chrono::microseconds(waitUs);
        PresenterWaiting=true;
#if defined(__vita__)
        while (!Latest && !Stop) {
            const auto left=std::chrono::duration_cast<std::chrono::microseconds>(
                deadline-ts::FastClock::now()).count();
            if (left<=0) break;
            SceUInt timeout=static_cast<SceUInt>(left);
            lock.unlock();
            const int result=sceKernelWaitSema(PlanSemaphore,1,&timeout);
            lock.lock();
            if (result<0) break;
        }
#else
        PlanReady.wait_until(lock,deadline,[&]{return Latest || Stop;});
#endif
        PresenterWaiting=false;
        return !Stop && Latest && ts::FastClock::now()<=deadline;
    }

    bool Available() const {
#if defined(__vita__)
        return Semaphore>=0;
#else
        return true;
#endif
    }
    void Signal() {
#if defined(__vita__)
        sceKernelSignalSema(Semaphore,1);
#else
        Wake.notify_one();
#endif
    }
    void Wait(std::unique_lock<std::mutex>& lock) {
#if defined(__vita__)
        lock.unlock();
        SceUInt timeout=100000;
        sceKernelWaitSema(Semaphore,1,&timeout);
        lock.lock();
#else
        Wake.wait(lock);
#endif
    }
};

SceneStage::SceneStage(FSO::LotView::PortablePoseBatch build,bool asynchronous,bool groupedDamage,bool retainMeshes,bool mailbox,bool stableImageEpoch,bool ownedObjectGroups,bool reuseZoomPixels)
    : Composer(std::move(build),retainMeshes,stableImageEpoch),Sprites(stableImageEpoch,ownedObjectGroups,reuseZoomPixels),GroupedDamage(groupedDamage),Mailbox(mailbox) {
    if(!asynchronous)return;
#if defined(__vita__)
    MainPriority=sceKernelGetThreadCurrentPriority();
#endif
    auto worker=std::make_unique<FrameWorker>(true,false);
    if(worker->Available())Worker=std::move(worker);
}

SceneStage::~SceneStage() {
    // Join before destroying the composer, inputs, or completed packet.
    EndContinuous();
    Worker.reset();
}

bool SceneStage::BeginContinuous(ScenePlan previous,bool notifyPresenter,bool retainCameraLayer) {
    if(!Worker || !Worker->Ready())return false;
    try {
        DiscardQueued();
        if(!Continuous)Continuous=std::make_unique<ContinuousState>();
        auto& state=*Continuous;
        if(!state.Available())return false;
        LastRaw.reset();LastFrame.reset();PublishedRaw.reset();Published={};Wanted.reset();WantedPrevious.reset();
        {
            std::lock_guard<std::mutex> lock(state.Mutex);
            if(state.Started)return false;
            state.ConfigurePresenter(notifyPresenter);
            state.RetainCameraLayer=retainCameraLayer;
            state.Pending.reset();state.Latest.reset();state.Displayed=std::move(previous);
            state.Stats={};state.Failure=nullptr;state.Stop=false;state.Started=true;
        }
        Worker->Start([this]{RunContinuous();});
        return true;
    } catch(...) {
        if(Continuous) {
            std::lock_guard<std::mutex> lock(Continuous->Mutex);
            Continuous->Started=false;Continuous->Stop=true;Continuous->Displayed.reset();
        }
        return false;
    }
}

bool SceneStage::SubmitContinuous(std::shared_ptr<const VitaLotPublication> publication) {
    if(!Continuous || !publication || !publication->World)return false;
    auto& state=*Continuous;
    std::shared_ptr<const VitaLotPublication> replaced;
    {
        std::lock_guard<std::mutex> lock(state.Mutex);
        if(!state.Started || state.Stop)return false;
        ++state.Stats.Submitted;
        if(state.Pending)++state.Stats.PendingOverwritten;
        replaced=std::move(state.Pending);
        state.Pending=std::move(publication);
        state.PendingAt=ts::FastClock::now();
        state.Signal();
    }
    return true;
}

void SceneStage::RunContinuous() {
#if defined(__vita__)
    if(MainPriority>=0)sceKernelChangeThreadPriority(sceKernelGetThreadId(),MainPriority+1);
#endif
    auto& state=*Continuous;
    std::unique_lock<std::mutex> lock(state.Mutex);
    while(true) {
        while(!state.Stop && !state.Pending)state.Wait(lock);
        if(state.Stop)return;
        auto raw=std::move(state.Pending);
        auto previous=state.Displayed;
        const double queueMs=Since(state.PendingAt);
        ++state.Stats.Started;
        lock.unlock();
        ContinuousScenePublication result;
        try {
            const auto began=ts::FastClock::now();
            auto frame=Composer.Compose(Sprites.Compose(raw->World));
            result.Source=std::move(raw);
            result.Plan=BuildNativeScenePlan(std::move(frame),previous,GroupedDamage,[&] {
                std::lock_guard<std::mutex> guard(state.Mutex);
                return state.Displayed;
            },state.RetainCameraLayer);
            if(!result.Plan)throw std::runtime_error("continuous scene plan unavailable");
            result.QueueMs=queueMs;result.WorkerMs=Since(began);
        } catch(...) {
            lock.lock();
            state.Failure=std::current_exception();
            state.Stats.Failed=true;state.Stop=true;
            state.Pending.reset();state.Latest.reset();
            state.SignalPresenter();
            return;
        }
        previous.reset();
        lock.lock();
        if(state.Stop)return;
        ++state.Stats.Completed;
        state.Stats.QueueMs+=queueMs;state.Stats.WorkerMs+=result.WorkerMs;
        if(state.Latest)++state.Stats.CompleteOverwritten;
        auto replaced=std::move(state.Latest);
        state.Latest=std::move(result);
        state.SignalPresenter();
        // Render packet destruction can release many images/meshes. Do not
        // serialize that work with the game or presentation mailbox calls.
        lock.unlock();
        replaced.reset();
        lock.lock();
    }
}

std::optional<ContinuousScenePublication> SceneStage::TakeContinuous(unsigned waitUs) {
    if(!Continuous)return {};
    auto& state=*Continuous;
    std::unique_lock<std::mutex> lock(state.Mutex);
    if(!state.Latest && !state.WaitForPlan(lock,waitUs))return {};
    ++state.Stats.Taken;
    auto result=std::move(state.Latest);state.Latest.reset();
    return result;
}

void SceneStage::SetContinuousDisplayed(ScenePlan previous) {
    if(!Continuous)return;
    ScenePlan replaced;
    {
        std::lock_guard<std::mutex> lock(Continuous->Mutex);
        if(Continuous->Started && !Continuous->Stop) {
            replaced=std::move(Continuous->Displayed);
            Continuous->Displayed=std::move(previous);
        }
    }
}

bool SceneStage::ContinuousFailed() const {
    if(!Continuous)return false;
    std::lock_guard<std::mutex> lock(Continuous->Mutex);
    return Continuous->Stats.Failed;
}

void SceneStage::RequestContinuousStop() {
    if(!Continuous)return;
    std::lock_guard<std::mutex> lock(Continuous->Mutex);
    if(!Continuous->Started)return;
    Continuous->Stop=true;
    Continuous->Pending.reset();Continuous->Latest.reset();
    Continuous->Signal();
    Continuous->SignalPresenter();
}

ContinuousSceneStats SceneStage::EndContinuous() {
    if(!Continuous)return {};
    auto& state=*Continuous;
    {
        std::lock_guard<std::mutex> lock(state.Mutex);
        if(!state.Started)return state.Stats;
    }
    const auto began=ts::FastClock::now();
    RequestContinuousStop();
    bool failed=false;
    try {Worker->Wait();} catch(...) {failed=true;}
    std::lock_guard<std::mutex> lock(state.Mutex);
    state.Stats.JoinMs=Since(began);state.Stats.Failed|=failed;
    state.Displayed.reset();state.Started=false;
    if(state.Failure) {
        try {std::rethrow_exception(state.Failure);}
        catch(const std::exception& error) {std::fprintf(stderr,"[vita-native-continuous-scene] %s\n",error.what());}
        catch(...) {std::fprintf(stderr,"[vita-native-continuous-scene] unknown composition failure\n");}
        state.Failure=nullptr;
    }
    if(state.Stats.Failed) {Composer.Reset();Sprites.Reset();}
    return state.Stats;
}

void SceneStage::WaitForWorker() {
    const bool busy=!Worker->Ready();
    const auto start=ts::FastClock::now();
    Worker->Wait();
    if(busy) {++Waits.Count;Waits.Milliseconds+=Since(start);}
}

void SceneStage::DiscardQueued() {
    if(!Queued)return;
    try { WaitForWorker(); }
    catch(...) { Queued.reset();Completed={};Composer.Reset();Sprites.Reset();throw; }
    Queued.reset();Completed={};
}

void SceneStage::Queue(std::shared_ptr<const Frame> raw,ScenePlan previous) {
    if(!Worker || !raw || !raw->AvatarReadModel || raw==LastRaw || raw==Queued)return;
    if(Mailbox) {
        if(Worker->Ready() && Queued) Harvest();
        if(raw==PublishedRaw || raw==Wanted)return;
        // The presenter may deliberately drop requests that arrived while the
        // scene worker was busy. Only the latest desired snapshot is retained.
        Wanted=std::move(raw);WantedPrevious=std::move(previous);
        StartWanted();
        return;
    }
    DiscardQueued();
    Start(std::move(raw),std::move(previous));
}

void SceneStage::Start(std::shared_ptr<const Frame> raw,ScenePlan previous) {
    Queued=raw;
    try {
        Worker->Start([this,raw=std::move(raw),previous=std::move(previous)] {
#if defined(__vita__)
            if(MainPriority>=0)
                sceKernelChangeThreadPriority(sceKernelGetThreadId(),MainPriority+1);
#endif
            const auto began=ts::FastClock::now();
            RawSpriteComposer::WarmImages warm;
            auto complete=Composer.Compose(Sprites.Compose(raw,CollectWarmImages?&warm:nullptr));
            auto plan=BuildNativeScenePlan(complete,previous,GroupedDamage);
            Completed={std::move(complete),std::move(plan),Since(began),0,false,std::move(warm)};
        });
    } catch(...) {Queued.reset();throw;}
}

void SceneStage::Harvest() {
    if(!Queued)return;
    const auto began=ts::FastClock::now();
    try { WaitForWorker(); }
    catch(...) {Queued.reset();Completed={};Published={};PublishedRaw.reset();Wanted.reset();WantedPrevious.reset();Composer.Reset();Sprites.Reset();throw;}
    PublishedRaw=std::move(Queued);
    Published=std::move(Completed);Completed={};
    Published.WaitMs=Since(began);
}

void SceneStage::StartWanted() {
    if(Queued || !Wanted)return;
    Start(std::move(Wanted),std::move(WantedPrevious));
}

bool SceneStage::Compatible(const Frame* wanted,const Frame* available) {
    return wanted && available && available->Width==wanted->Width && available->Height==wanted->Height &&
        available->ImageGeneration==wanted->ImageGeneration && available->Terrain==wanted->Terrain;
}

bool SceneStage::ReadyFor(std::shared_ptr<const Frame> raw,bool allowStale) {
    if(!Mailbox || !Worker || !raw || !raw->AvatarReadModel)return true;
    if(Queued && Worker->Ready())Harvest();
    if((raw==LastRaw && LastFrame) || raw==PublishedRaw)return true;
    if(raw!=Queued && raw!=Wanted) {
        Wanted=raw;WantedPrevious=Published.Plan;
    }
    StartWanted();
    return allowStale && ((Published.FrameData && Compatible(raw.get(),PublishedRaw.get())) ||
        (LastFrame && Compatible(raw.get(),LastRaw.get())));
}

SceneStage::Result SceneStage::ResolveMailbox(std::shared_ptr<const Frame> raw,bool allowStale) {
    const auto compatible=[&](const std::shared_ptr<const Frame>& other) {
        return Compatible(raw.get(),other.get());
    };
    if(Queued && Worker->Ready())Harvest();
    if(raw==LastRaw && LastFrame) {
        StartWanted();
        return {LastFrame,{},0,0,false};
    }
    if(raw!=PublishedRaw && raw!=Queued && raw!=Wanted) {
        Wanted=raw;WantedPrevious=Published.Plan;
    }
    if(raw==PublishedRaw || (allowStale && compatible(PublishedRaw))) {
        auto result=std::move(Published);Published={};
        LastRaw=std::move(PublishedRaw);LastFrame=result.FrameData;
        result.Stale=raw!=LastRaw;
        StartWanted();
        return result;
    }
    StartWanted();
    if(allowStale && compatible(LastRaw) && LastFrame)return {LastFrame,{},0,0,true};
    // A new lot, camera change or active input requires the exact packet.
    // Join outstanding work once and then compute the requested snapshot.
    if(Queued)Harvest();
    if(raw!=PublishedRaw) {
        Wanted.reset();WantedPrevious.reset();
        Start(raw,Published.Plan);Harvest();
    }
    auto result=std::move(Published);Published={};
    LastRaw=std::move(PublishedRaw);LastFrame=result.FrameData;
    StartWanted();
    return result;
}

SceneStage::Result SceneStage::Resolve(std::shared_ptr<const Frame> raw,bool allowStale) {
    if(Continuous) {
        std::lock_guard<std::mutex> lock(Continuous->Mutex);
        if(Continuous->Started)throw std::logic_error("scene composition is owned by the continuous worker");
    }
    if(Mailbox && Worker && raw) return ResolveMailbox(std::move(raw),allowStale);
    // Old-state presentation can proceed while another scene is composing.
    // It must never call the composer's mutable caches concurrently.
    if(raw==LastRaw && LastFrame)return {LastFrame,{},0,0};
    Result result;
    if(Queued && raw==Queued) {
        const auto began=ts::FastClock::now();
        try { WaitForWorker(); }
        catch(...) {Queued.reset();Completed={};Composer.Reset();Sprites.Reset();throw;}
        Queued.reset();result=std::move(Completed);Completed={};
        result.WaitMs=Since(began);
    } else {
        DiscardQueued();
        result.FrameData=Composer.Compose(Sprites.Compose(raw,CollectWarmImages?&result.Warm:nullptr));
    }
    LastRaw=std::move(raw);LastFrame=result.FrameData;
    return result;
}

void SceneStage::Reset() {
    EndContinuous();
    try { DiscardQueued(); } catch(...) { /* The next scene starts from an empty cache. */ }
    LastRaw.reset();LastFrame.reset();PublishedRaw.reset();Published={};Wanted.reset();WantedPrevious.reset();Composer.Reset();Sprites.Reset();
}
}
