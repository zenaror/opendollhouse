// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace FSO { namespace Common { namespace TS1 {

// DVD46d7b3,46daf2,4733da..47342a. This is a wall-time dispatch
// budget, not saved simulation time. Both ordinary and restricted scans use it.
class DispatchCadence {
public:
    static int ClampRaw(int raw) { return std::max(0, std::min(1000, raw)); }
    static uint32_t PeriodForRaw(int raw) {
        // The original uses 24-bit x87 arithmetic. Keep each operation rounded
        // to float, rather than fusing it or evaluating the chain in double.
        volatile float scaled = float(ClampRaw(raw)) * 0.001f;
        volatile float product = scaled * 171.0f;
        volatile float remaining = 172.0f - product;
        volatile float rounded = remaining + 0.5f;
        return uint32_t(rounded);
    }
    void SetRawSpeed(int raw) {
        _Raw = ClampRaw(raw);
        _Period = PeriodForRaw(_Raw);
        ResetOwner(); // Changing token period preserves its balance and epoch.
    }
    void ResetOwner() { _OwnerStarted = false; _Backlog = 0; }
    int RawSpeed() const { return _Raw; }
    uint32_t Period() const { return _Period; }

    // The app supplies elapsed milliseconds from its frame clock. Clamp the
    // global clock advance just as473622 does, before sampling either budget.
    void BeginFrame(double elapsedMs) {
        if (!(elapsedMs >= 0)) elapsedMs = 0;
        _Fraction += std::min(2000.0, elapsedMs);
        const auto elapsed = uint32_t(_Fraction);
        _Fraction -= elapsed;
        _Now += elapsed;
        if (_OwnerStarted) _Backlog += _Now - _OwnerLast;
        else { _Backlog = _Period; _OwnerStarted = true; }
        _OwnerLast = _Now;
        if (_TokenStarted) _Balance += _Now - _TokenLast;
        else { _Balance = _Period; _TokenStarted = true; }
        _TokenLast = _Now;
        _Balance = std::min(_Balance, 30u * _Period);
    }
    bool TakePass() {
        // The owner's comparison is signed; the token comparison is unsigned.
        if ((_Backlog & 0x80000000u) || _Backlog < _Period || _Balance < _Period) return false;
        _Backlog -= _Period;
        _Balance -= _Period;
        return true;
    }
    float Fraction() const { return std::min(1.0f, float(_Backlog) / float(_Period)); }
    uint32_t Backlog() const { return _Backlog; }
    uint32_t TokenBalance() const { return _Balance; }
private:
    int _Raw = 760;
    uint32_t _Period = 42, _Now = 0, _OwnerLast = 0, _TokenLast = 0;
    uint32_t _Backlog = 0, _Balance = 0;
    bool _OwnerStarted = false, _TokenStarted = false;
    double _Fraction = 0;
};

// Portable hosts may slow the simulation when rendering cannot keep up.
// Debt is expressed in 42-ms logical tick units, independently of the
// original desktop dispatcher's wall-clock token balance.
class PortableSimulationDebt {
public:
    void Reset() { _Started = false; _Debt = 0; }
    void BeginFrame(double elapsedMs, uint32_t period) {
        const double rate = 42.0 / period;
        _FrameLimit = int(std::ceil(rate * 1000.0 / 30.0 / 42.0)) + 1;
        if (!_Started) { _Debt = 42.0; _Started = true; }
        else if (elapsedMs >= 0) {
            _Debt = std::min(_Debt + elapsedMs * rate, 200.0 * std::max(1.0, rate));
        }
    }
    bool TakePass() {
        if (_Debt < 42.0) return false;
        _Debt -= 42.0;
        return true;
    }
    // A resumed sweep has already paid for its tick. At normal speed let
    // its result reach capture before a new sweep can hide it again.
    // BeginFrame restores the usual limit without discarding elapsed time.
    void ReserveResumeOnly(uint32_t period) {
        if (period == DispatchCadence::PeriodForRaw(760)) _FrameLimit = 1;
    }
    bool HasFrameCapacity(int ownerPasses) const { return ownerPasses < _FrameLimit; }
    float Fraction() const { return float(std::min(1.0, _Debt / 42.0)); }
    double DebtMs() const { return _Debt; }
private:
    bool _Started = false;
    double _Debt = 0;
    int _FrameLimit = 0;
};

}}}
