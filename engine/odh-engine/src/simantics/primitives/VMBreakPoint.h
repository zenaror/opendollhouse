// FSO.SimAntics.Primitives.VMBreakPoint / VMBreakPointOperand (primitives/VMBreakPoint.cs)
/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
#pragma once
#include <cstdint>
#include <exception>
#include "simantics/engine/VMPrimitiveHandler.h"
#include "simantics/engine/scopes/VMVariableScope.h"

namespace FSO { namespace SimAntics { namespace Primitives {

// An authored TS1 breakpoint aborts the current script for normal owner recovery.
class VMTS1Breakpoint final : public std::exception {
public:
    const char* what() const noexcept override { return "TS1 authored breakpoint"; }
};

class VMBreakPoint : public Engine::VMPrimitiveHandler {
public:
    Engine::VMPrimitiveExitCode Execute(Engine::VMStackFrame* context, Engine::VMPrimitiveOperand* args) override;
};

class VMBreakPointOperand : public Engine::VMPrimitiveOperand {
public:
    int16_t Data = 0;
    Engine::Scopes::VMVariableScope Scope = (Engine::Scopes::VMVariableScope)0;

    // VMPrimitiveOperand Members
    void Read(const uint8_t* bytes) override;
    void Write(uint8_t* bytes) override;
};

}}}
