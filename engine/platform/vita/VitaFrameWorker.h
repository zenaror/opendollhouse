/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "app/Canvas.h"
#include "world/PortableScene.h"
#include <condition_variable>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <pthread.h>

namespace odh::vita {
// The game thread owns App/VM/content during a job. The main thread consumes
// only immutable render packets and copies of loading/progress canvases.
class FrameWorker {
public:
    struct Progress {
        int Width=0,Height=0;
        std::vector<uint32_t> Pixels;
        std::shared_ptr<const FSO::LotView::PortableSceneFrame> World;
    };
    explicit FrameWorker(bool kernelSemaphore=false,bool platformScheduling=false,size_t stackBytes=512*1024);
    ~FrameWorker();
    bool Available() const { return _Made; }
    bool UsesKernelSemaphore() const { return _WorkSema>=0 && _DoneSema>=0; }
    bool OnWorkerThread() const { return _Made && pthread_equal(pthread_self(),_Thread); }
    bool Ready();
    void Start(std::function<void()> job);
    void Wait();
    void Publish(const simapp::Canvas& canvas,
                 std::shared_ptr<const FSO::LotView::PortableSceneFrame> world);
    std::shared_ptr<const Progress> TakeProgress();
    void PublishWarm(std::shared_ptr<const FSO::LotView::PortableSceneFrame> world);
    std::shared_ptr<const FSO::LotView::PortableSceneFrame> TakeWarm();
    void RequestRelease();
    bool TakeRelease();
private:
    static void* Entry(void* self);
    void Run();
    void WaitEvent(std::unique_lock<std::mutex>& lock,int sema);
    void SignalEvent(int sema);
    void DrainEvent(int sema);
    pthread_t _Thread{};
    int _WorkSema=-1,_DoneSema=-1;
    bool _PlatformScheduling=false;
    int _MainPriority=-1;
    bool _Made=false,_Busy=false,_Quit=false,_Release=false;
    std::mutex _Mutex;
    std::condition_variable _Wake;
    std::function<void()> _Job;
    std::exception_ptr _Error;
    std::shared_ptr<const Progress> _Progress;
    std::shared_ptr<const FSO::LotView::PortableSceneFrame> _Warm;
};
}
