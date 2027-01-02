/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "VitaFrameWorker.h"
#include "VitaPoseComposer.h"
#include "VitaRawSpriteComposer.h"
#include "VitaScenePlan.h"

namespace odh::vita {
struct VitaLotPublication;

struct ContinuousScenePublication {
    std::shared_ptr<const VitaLotPublication> Source;
    ScenePlan Plan;
    double QueueMs=0,WorkerMs=0;
};
struct ContinuousSceneStats {
    uint64_t Submitted=0,Started=0,Completed=0,Taken=0,PendingOverwritten=0,CompleteOverwritten=0;
    double QueueMs=0,WorkerMs=0,JoinMs=0;
    bool Failed=false;
};

// CPU-only scene composition. The game owner publishes a frozen read model;
// the main thread retains ownership of the GL context and the last scene.
class SceneStage {
public:
    using Frame=PortableSceneFrame;
    struct Result {
        std::shared_ptr<const Frame> FrameData;
        ScenePlan Plan;
        double WorkerMs=0, WaitMs=0;
        bool Stale=false;
        RawSpriteComposer::WarmImages Warm;
    };
    SceneStage(FSO::LotView::PortablePoseBatch build,bool asynchronous,bool groupedDamage=false,bool retainMeshes=false,bool mailbox=false,bool stableImageEpoch=false,bool ownedObjectGroups=false,bool reuseZoomPixels=false);
    ~SceneStage();
    // Configured before any scene is queued.
    bool CollectWarmImages=false;
    bool Asynchronous() const { return bool(Worker); }
    struct WaitTotals {uint64_t Count=0;double Milliseconds=0;};
    WaitTotals BlockingWaits() const { return Waits; }
    void Queue(std::shared_ptr<const Frame> raw,ScenePlan previous);
    // Poll the mailbox before a presentation. Exact requests that are still
    // composing can keep showing the previous complete world.
    bool ReadyFor(std::shared_ptr<const Frame> raw,bool allowStale);
    Result Resolve(std::shared_ptr<const Frame> raw,bool allowStale=false);
    void Reset();
    // A continuous CPU-only consumer for the Life producer. Only Submit is
    // called by the game owner; the remaining public calls belong to the host.
    bool BeginContinuous(ScenePlan previous, bool notifyPresenter=false,bool retainCameraLayer=false);
    bool SubmitContinuous(std::shared_ptr<const VitaLotPublication> publication);
    std::optional<ContinuousScenePublication> TakeContinuous(unsigned waitUs=0);
    void SetContinuousDisplayed(ScenePlan previous);
    bool ContinuousFailed() const;
    void RequestContinuousStop();
    ContinuousSceneStats EndContinuous();
private:
    struct ContinuousState;
    std::unique_ptr<ContinuousState> Continuous;
    PoseComposer Composer;
    RawSpriteComposer Sprites;
    std::unique_ptr<FrameWorker> Worker;
    std::shared_ptr<const Frame> Queued,LastRaw,LastFrame;
    Result Completed;
    std::shared_ptr<const Frame> PublishedRaw,Wanted;
    Result Published;
    ScenePlan WantedPrevious;
    bool GroupedDamage=false,Mailbox=false;
    int MainPriority=-1;
    WaitTotals Waits;
    void WaitForWorker();
    void DiscardQueued();
    void Start(std::shared_ptr<const Frame> raw,ScenePlan previous);
    void Harvest();
    void StartWanted();
    static bool Compatible(const Frame* wanted,const Frame* available);
    Result ResolveMailbox(std::shared_ptr<const Frame> raw,bool allowStale);
    void RunContinuous();
};
}
