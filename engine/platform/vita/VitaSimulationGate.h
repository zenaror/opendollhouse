/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace odh::vita {

// The worker parks after publishing and finishing its batch. The presenter
// may release that exact publication at draw acknowledgement or, for a
// prepared plan, before drawing it. A later acknowledgement of that same
// draw must never release the following batch.
class VitaSimulationGate {
public:
    void Start() {
        std::lock_guard<std::mutex> lock(_mutex);
        _stopped=false;
        _presented=_finished=_released=0;
    }

    void Presented(uint64_t sequence) {
        std::lock_guard<std::mutex> lock(_mutex);
        if (!_stopped && sequence>_presented && sequence>_released)
            _presented=sequence;
    }

    bool FinishBatchAndWait(uint64_t sequence) {
        std::unique_lock<std::mutex> lock(_mutex);
        if (_stopped || sequence<=_released) return false;
        _finished=sequence;
        _wake.notify_all();
        // Timed waits also recover from a missed notification on Vita.
        while (_released<sequence && !_stopped)
            _wake.wait_for(lock,std::chrono::milliseconds(2));
        return !_stopped;
    }

    bool ReadyForInput() {
        std::unique_lock<std::mutex> lock(_mutex);
        if (_presented<=_released || _stopped) return false;
        return _wake.wait_for(lock,std::chrono::milliseconds(2),
            [&] { return CanRelease(_presented) || _stopped; }) && !_stopped;
    }

    // The presenter can use the interval before swap without waiting for a
    // late batch. The ordinary poll handles completion on the next pass.
    bool ReadyBeforeSwap() {
        std::lock_guard<std::mutex> lock(_mutex);
        return CanRelease(_presented);
    }

    void Advance() {
        std::lock_guard<std::mutex> lock(_mutex);
        if (CanRelease(_presented)) Release(_presented);
    }

    // Only poll for actionable input when this plan could release the
    // worker. The poll may stop the owner, so run it outside the lock and
    // validate the ticket again afterward.
    template<class Poll>
    bool AdvancePrepared(uint64_t sequence,Poll&& allow) {
        {
            std::lock_guard<std::mutex> lock(_mutex);
            if (!CanRelease(sequence)) return false;
        }
        if (!allow()) return false;
        std::lock_guard<std::mutex> lock(_mutex);
        if (!CanRelease(sequence)) return false;
        Release(sequence);
        return true;
    }

    void Stop() {
        std::lock_guard<std::mutex> lock(_mutex);
        _stopped=true;
        _wake.notify_all();
    }

private:
    bool CanRelease(uint64_t sequence) const {
        return !_stopped && sequence>_released && sequence==_finished;
    }

    void Release(uint64_t sequence) {
        _finished=0;
        _released=sequence;
        _wake.notify_all();
    }

    std::mutex _mutex;
    std::condition_variable _wake;
    bool _stopped=false;
    uint64_t _presented=0,_finished=0,_released=0;
};

}
