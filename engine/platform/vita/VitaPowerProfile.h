/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

namespace odh::vita {

// TheSimsVita raises clocks while a frame is close to its deadline, and
// returns to the normal profile after several seconds with spare time.
class ClockBudget {
public:
    explicit ClockBudget(double now) : _checked(now),_calm(now) {}
    bool Fast() const { return _fast; }
    void Loading(double now) {
        _fast=true;
        _checked=_calm=now;
        _frames=_late=_busy=0;
    }
    void Observe(double now,double work,double swap,bool cap30) {
        ++_frames;
        _late+=cap30 ? work>26 || work+swap>40 : work>13.5;
        _busy+=cap30 ? work>15 : work>8;
        if (now-_checked<1000) return;
        _checked=now;
        if (_late*10>_frames) {
            _fast=true;
            _calm=now;
        } else if (_busy*20>_frames) _calm=now;
        else if (now-_calm>3000) _fast=false;
        _frames=_late=_busy=0;
    }
private:
    bool _fast=true;
    double _checked,_calm;
    unsigned _frames=0,_late=0,_busy=0;
};

class PowerProfile {
public:
    PowerProfile(bool enabled,double now);
    ~PowerProfile();
    PowerProfile(const PowerProfile&)=delete;
    PowerProfile& operator=(const PowerProfile&)=delete;
    void Loading(double now);
    void Observe(double now,double work,double swap,bool cap30);
private:
    struct Clocks { int Arm=0,Bus=0,Gpu=0,Xbar=0; };
    bool _enabled;
    ClockBudget _budget;
    Clocks _initial;
    int _level=-1;
    void Apply();
    void Set(Clocks requested,const char* reason);
};
}
