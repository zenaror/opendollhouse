/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaPosePool.h"

namespace odh::vita {

PosePool::PosePool(bool preparedGeometry):_preparedGeometry(preparedGeometry) {
    SceKernelThreadInfo info{};
    info.size=sizeof info;
    if(sceKernelGetThreadInfo(sceKernelGetThreadId(),&info)>=0) _priority=info.currentPriority+1;
    _done=sceKernelCreateSema("odh-pose-done",0,0,2,nullptr);
    if (_done<0) return;
    for (auto& worker:_workers) {
        worker.Owner=this;
        worker.Wake=sceKernelCreateSema("odh-pose-job",0,0,1,nullptr);
        if (worker.Wake<0) break;
        if (pthread_create(&worker.Thread,nullptr,Entry,&worker)!=0) {
            sceKernelDeleteSema(worker.Wake);
            worker.Wake=-1;
            break;
        }
        ++_count;
    }
}

PosePool::~PosePool() {
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _quit=true;
    }
    for (unsigned i=0;i<_count;++i) sceKernelSignalSema(_workers[i].Wake,1);
    for (unsigned i=0;i<_count;++i) {
        pthread_join(_workers[i].Thread,nullptr);
        sceKernelDeleteSema(_workers[i].Wake);
    }
    if (_done>=0) sceKernelDeleteSema(_done);
}

void* PosePool::Entry(void* ptr) {
    auto& worker=*static_cast<Worker*>(ptr);
    worker.Owner->Run(worker);
    return nullptr;
}

void PosePool::Run(Worker& worker) {
    if (_priority>=0) sceKernelChangeThreadPriority(sceKernelGetThreadId(),_priority);
    for (;;) {
        if (sceKernelWaitSema(worker.Wake,1,nullptr)<0) {
            std::lock_guard<std::mutex> lock(_mutex);
            if (_quit) return;
            continue;
        }
        {
            std::lock_guard<std::mutex> lock(_mutex);
            if (_quit) return;
        }
        Process();
        {
            std::lock_guard<std::mutex> lock(_mutex);
            sceKernelSignalSema(_done,1);
        }
    }
}

void PosePool::Process() {
    try {
        for (;;) {
            const size_t i=_next.fetch_add(1,std::memory_order_relaxed);
            if (i>=_input->size()) break;
            if (_preparedGeometry) BuildAvatarPosePrepared((*_input)[i],(*_output)[i]);
            else BuildAvatarPose((*_input)[i],(*_output)[i]);
        }
    } catch (...) {
        std::lock_guard<std::mutex> lock(_mutex);
        if (!_error) _error=std::current_exception();
        _next.store(_input->size(),std::memory_order_relaxed);
    }
}

void PosePool::Build(const std::vector<FSO::LotView::PortablePoseInput>& input,
                     std::vector<FSO::LotView::PortablePoseOutput>& output) {
    if (input.empty()) return;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _input=&input;
        _output=&output;
        _error=nullptr;
        _next.store(0,std::memory_order_relaxed);
    }
    const unsigned workers=input.size()>1?_count:0;
    for (unsigned i=0;i<workers;++i) sceKernelSignalSema(_workers[i].Wake,1);
    Process();
    if (workers) {
        int wait;
        do {
            SceUInt timeout=100000;
            wait=sceKernelWaitSema(_done,workers,&timeout);
        } while (wait<0);
    }
    std::exception_ptr error;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _input=nullptr;
        _output=nullptr;
        error=_error;
    }
    if (error) std::rethrow_exception(error);
}

}
