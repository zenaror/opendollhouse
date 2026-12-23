/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "VitaAvatarPoser.h"
#include <array>
#include <atomic>
#include <exception>
#include <mutex>
#include <pthread.h>
#include <psp2/kernel/threadmgr.h>

namespace odh::vita {

// Two native workers and the scene owner prepare visible actors together.
// Each output belongs to one actor. The scene owner publishes them in order.
class PosePool {
public:
    explicit PosePool(bool preparedGeometry=false);
    ~PosePool();
    PosePool(const PosePool&)=delete;
    PosePool& operator=(const PosePool&)=delete;
    void Build(const std::vector<FSO::LotView::PortablePoseInput>& input,
               std::vector<FSO::LotView::PortablePoseOutput>& output);
    unsigned WorkerCount() const { return _count; }
private:
    struct Worker {
        PosePool* Owner=nullptr;
        pthread_t Thread{};
        SceUID Wake=-1;
    };
    static void* Entry(void* worker);
    void Run(Worker& worker);
    void Process();
    std::array<Worker,2> _workers{};
    SceUID _done=-1;
    unsigned _count=0;
    int _priority=-1;
    std::mutex _mutex;
    std::atomic<size_t> _next{0};
    const std::vector<FSO::LotView::PortablePoseInput>* _input=nullptr;
    std::vector<FSO::LotView::PortablePoseOutput>* _output=nullptr;
    std::exception_ptr _error;
    const bool _preparedGeometry;
    bool _quit=false;
};
}
