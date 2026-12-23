/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <cstdint>

namespace odh::vita {

// The presentation schedule belongs to the Vita's display counter. The
// simulation clock is independent of this policy.
class DisplayClock {
public:
    enum class Policy { Fixed30, Adaptive };
    void Reset(Policy policy);
    static unsigned RefreshesSince(uint16_t now, uint16_t previous) {
        return uint16_t(now - previous);
    }
    unsigned Target() const { return _refreshes; }
    unsigned Remaining(uint16_t now) const;
    unsigned Submit(uint16_t now, double workMs, bool editor);

private:
    Policy _policy = Policy::Fixed30;
    uint16_t _previous = 0;
    bool _started = false;
    unsigned _refreshes = 2;
    unsigned _window = 0, _late = 0, _badWindows = 0;
    unsigned _fit = 0, _goodWindows = 0;
    unsigned _retry[2] = {1, 1};
    int _returnedMode = -1;
    unsigned _secondsSinceReturn = 0;
};

}
