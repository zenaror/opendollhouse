/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace odh::vita {

// The producer and presenter share only completion signals. SceneStage is
// the sole publication path. A finished batch and an accepted draw are
// both required before sampling input or capturing another snapshot.
class VitaSimulationGate {
public:
    void Start() {
        std::lock_guard<std::mutex> lock(_mutex);
        _stopped = _presented = _finished = false;
    }

    void Presented() {
        std::lock_guard<std::mutex> lock(_mutex);
        _presented = true;
    }

    bool FinishBatchAndWait() {
        std::unique_lock<std::mutex> lock(_mutex);
        _finished = true;
        _wake.notify_all();
        // Timed waits also recover from a missed notification on Vita.
        while (_finished && !_stopped)
            _wake.wait_for(lock, std::chrono::milliseconds(2));
        return !_stopped;
    }

    bool ReadyForInput() {
        std::unique_lock<std::mutex> lock(_mutex);
        if (!_presented || _stopped) return false;
        return _wake.wait_for(lock, std::chrono::milliseconds(2),
                              [&] { return _finished || _stopped; }) && !_stopped;
    }

    // The presenter can use the interval before swap without waiting for
    // a late batch. The ordinary poll handles completion on the next pass.
    bool ReadyBeforeSwap() {
        std::lock_guard<std::mutex> lock(_mutex);
        return _presented && _finished && !_stopped;
    }

    void Advance() {
        std::lock_guard<std::mutex> lock(_mutex);
        if (!_presented || !_finished || _stopped) return;
        _presented = _finished = false;
        _wake.notify_all();
    }

    void Stop() {
        std::lock_guard<std::mutex> lock(_mutex);
        _stopped = true;
        _wake.notify_all();
    }

private:
    std::mutex _mutex;
    std::condition_variable _wake;
    bool _stopped = false;
    bool _presented = false;
    bool _finished = false;
};

}
