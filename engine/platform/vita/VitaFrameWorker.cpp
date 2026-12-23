/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaFrameWorker.h"
#include <chrono>
#include <stdexcept>
#if defined(__vita__)
#include <psp2/kernel/threadmgr.h>
#include "VitaThreadScheduling.h"
#endif

namespace odh::vita {
FrameWorker::FrameWorker(bool kernelSemaphore,bool platformScheduling,size_t stackBytes) {
#if defined(__vita__)
    _PlatformScheduling=platformScheduling;
    if(_PlatformScheduling)_MainPriority=sceKernelGetThreadCurrentPriority();
    if (kernelSemaphore) {
        _WorkSema=sceKernelCreateSema("odh_frame_work",0,0,1,nullptr);
        _DoneSema=sceKernelCreateSema("odh_frame_done",0,0,1,nullptr);
        if (!UsesKernelSemaphore()) {
            if (_WorkSema>=0) sceKernelDeleteSema(_WorkSema);
            if (_DoneSema>=0) sceKernelDeleteSema(_DoneSema);
            _WorkSema=_DoneSema=-1;
        }
    }
#else
    (void)kernelSemaphore;
    (void)platformScheduling;
#endif
    // A native pthread has the state needed by libstdc++ mutexes, unlike a
    // thread created through some Vita SDL backends.
    pthread_attr_t attr;
    if (pthread_attr_init(&attr)!=0) return;
    if (pthread_attr_setstacksize(&attr,stackBytes)!=0) {
        pthread_attr_destroy(&attr);
        return;
    }
    _Made=pthread_create(&_Thread,&attr,&Entry,this)==0;
    pthread_attr_destroy(&attr);
}

FrameWorker::~FrameWorker() {
    if (_Made) {
        {
            std::lock_guard<std::mutex> lock(_Mutex);
            _Quit=true;
            SignalEvent(_WorkSema);
        }
        pthread_join(_Thread,nullptr);
    }
#if defined(__vita__)
    if (_WorkSema>=0) sceKernelDeleteSema(_WorkSema);
    if (_DoneSema>=0) sceKernelDeleteSema(_DoneSema);
#endif
}

void* FrameWorker::Entry(void* self) { static_cast<FrameWorker*>(self)->Run();return nullptr; }

void FrameWorker::WaitEvent(std::unique_lock<std::mutex>& lock,int sema) {
#if defined(__vita__)
    if (sema>=0) {
        lock.unlock();
        // A timed recheck also covers an interrupted kernel wait at suspend.
        SceUInt timeout=100000;
        sceKernelWaitSema(sema,1,&timeout);
        lock.lock();
        return;
    }
#else
    (void)sema;
#endif
    _Wake.wait_for(lock,std::chrono::milliseconds(10));
}

void FrameWorker::SignalEvent(int sema) {
#if defined(__vita__)
    if (sema>=0) {sceKernelSignalSema(sema,1);return;}
#else
    (void)sema;
#endif
    _Wake.notify_all();
}

void FrameWorker::DrainEvent(int sema) {
#if defined(__vita__)
    if (sema>=0) sceKernelPollSema(sema,1);
#else
    (void)sema;
#endif
}

void FrameWorker::Run() {
#if defined(__vita__)
    if(_PlatformScheduling)scheduling::ConfigureFrameWorker(_MainPriority);
#endif
    std::unique_lock<std::mutex> lock(_Mutex);
    for (;;) {
        // Vita pthread wakeups can be lost. Recheck the condition periodically.
        while (!_Quit && !_Job) WaitEvent(lock,_WorkSema);
        if (_Quit && !_Job) return;
        DrainEvent(_WorkSema);
        auto job=std::move(_Job);
        lock.unlock();
        std::exception_ptr error;
        try { job(); } catch(...) { error=std::current_exception(); }
        lock.lock();
        _Error=std::move(error);
        _Busy=false;
        SignalEvent(_DoneSema);
    }
}

void FrameWorker::Start(std::function<void()> job) {
    std::lock_guard<std::mutex> lock(_Mutex);
    if (!_Made || _Busy) throw std::logic_error("portable frame worker is unavailable");
    _Progress.reset();_Warm.reset();_Release=false;_Error=nullptr;
    _Job=std::move(job);_Busy=true;
    SignalEvent(_WorkSema);
}

bool FrameWorker::Ready() {
    std::lock_guard<std::mutex> lock(_Mutex);
    return !_Busy;
}

void FrameWorker::Wait() {
    std::unique_lock<std::mutex> lock(_Mutex);
    while (_Busy) WaitEvent(lock,_DoneSema);
    DrainEvent(_DoneSema);
    auto error=std::move(_Error);
    lock.unlock();
    if (error) std::rethrow_exception(error);
}

void FrameWorker::Publish(const simapp::Canvas& canvas,
        std::shared_ptr<const FSO::LotView::PortableSceneFrame> world) {
    auto progress=std::make_shared<Progress>();
    progress->Width=canvas.Width;progress->Height=canvas.Height;
    progress->Pixels=canvas.Px;progress->World=std::move(world);
    std::lock_guard<std::mutex> lock(_Mutex);
    _Progress=std::move(progress);
}

std::shared_ptr<const FrameWorker::Progress> FrameWorker::TakeProgress() {
    std::lock_guard<std::mutex> lock(_Mutex);
    return std::move(_Progress);
}

void FrameWorker::PublishWarm(std::shared_ptr<const FSO::LotView::PortableSceneFrame> world) {
    std::lock_guard<std::mutex> lock(_Mutex);
    _Warm=std::move(world);
}

std::shared_ptr<const FSO::LotView::PortableSceneFrame> FrameWorker::TakeWarm() {
    std::lock_guard<std::mutex> lock(_Mutex);
    return std::move(_Warm);
}

void FrameWorker::RequestRelease() {
    std::lock_guard<std::mutex> lock(_Mutex);
    _Release=true;
}

bool FrameWorker::TakeRelease() {
    std::lock_guard<std::mutex> lock(_Mutex);
    const bool release=_Release;_Release=false;return release;
}
}
