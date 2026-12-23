/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaDisplayClock.h"
#include <algorithm>

namespace odh::vita {

void DisplayClock::Reset(Policy policy) {
    *this = DisplayClock{};
    _policy = policy;
    _refreshes = policy == Policy::Fixed30 ? 2 : 1;
}

unsigned DisplayClock::Remaining(uint16_t now) const {
    if (!_started) return 0;
    const auto elapsed = RefreshesSince(now, _previous);
    return elapsed < _refreshes ? _refreshes - elapsed : 0;
}

unsigned DisplayClock::Submit(uint16_t now, double workMs, bool editor) {
    const auto elapsed = _started ? RefreshesSince(now, _previous) : 0;
    const bool count = _started;
    _previous = now;
    _started = true;
    if (_policy == Policy::Fixed30 || !count) return elapsed;

    const int mode = editor ? 1 : 0;
    if (_refreshes == 1) {
        if (elapsed > 1) ++_late;
        if (++_window == 60) {
            if (_returnedMode >= 0) ++_secondsSinceReturn;
            _badWindows = _late > 6 ? _badWindows + 1 : 0;
            _window = _late = 0;
            if (_badWindows >= 3) {
                if (_returnedMode == mode) {
                    // Repeated falls after a return lengthen the recovery
                    // window. After a sustained return start at one again.
                    _retry[mode] = _secondsSinceReturn <= 30
                        ? std::min(16u, 2 * _retry[mode]) : 1;
                }
                _refreshes = 2;
                _fit = _goodWindows = 0;
            }
        }
    } else {
        if (workMs < 11) ++_fit;
        if (++_window == 120) {
            _goodWindows = _fit >= 114 ? _goodWindows + 1 : 0;
            _window = _fit = 0;
            if (_goodWindows >= _retry[mode]) {
                _refreshes = 1;
                _returnedMode = mode;
                _secondsSinceReturn = 0;
                _badWindows = _late = 0;
            }
        }
    }
    return elapsed;
}

}
