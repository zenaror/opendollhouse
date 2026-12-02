// FSO.SimAntics.Primitives.VMSpecialEffect (primitives/VMSpecialEffect.cs)
/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
#include "simantics/primitives/VMSpecialEffect.h"
#include <cstring>
#include <algorithm>
#include "core/io.h"
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMTS1Travel.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/engine/VMPrimitiveRegistration.h"
#include "simantics/engine/VMTS1Neighbourhood.h"
#include "simantics/entities/VMAvatar.h"

namespace FSO { namespace SimAntics { namespace Primitives {
using namespace FSO::SimAntics::Engine;

void VMSpecialEffect::SetLivePIPPreference(VMContext& context, bool enabled) {
    auto& registration = context.Primitives[Opcode];
    if (auto* effect = registration ? dynamic_cast<VMSpecialEffect*>(registration->GetHandler()) : nullptr)
        effect->LivePIPEnabled = enabled;
}

VMPrimitiveExitCode VMSpecialEffect::Execute(VMStackFrame* context, VMPrimitiveOperand* args) {
    const auto& operand = *static_cast<VMSpecialEffectOperand*>(args);
    auto* vm = context->VM();
    const bool cameraFocus = (uint8_t(operand.Flags) & (1u << 3)) != 0;
    if (!vm->TS1) return VMPrimitiveExitCode::GOTO_TRUE;

    // DVD 0x44aae6 advances the saved instruction state on owner visits.
    if (context->PrimitiveState == 0) {
        vm->SetGlobalValue(11, 1);
        context->PrimitiveState = 1;
        return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
    }
    if (context->PrimitiveState != 1) return VMPrimitiveExitCode::GOTO_TRUE;

    context->PrimitiveState = 2;
    auto* target = vm->GetObjectById(context->StackObjectID());
    if (!target) return VMPrimitiveExitCode::ERROR;
    if (cameraFocus) {
        Engine::Utils::VMTS1Travel::FocusCamera(vm, target, true);
        return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
    }

    if (!LivePIPEnabled) return VMPrimitiveExitCode::GOTO_TRUE;
    using Engine::Utils::VMTS1Neighbourhood;
    if (!VMTS1Neighbourhood::IsResidentialLot(vm->GetGlobalValue(VMTS1Neighbourhood::GLOBAL_CURRENT_HOUSE))) {
        auto* caller = dynamic_cast<VMAvatar*>(context->Caller);
        const auto family = vm->GetGlobalValue(VMTS1Neighbourhood::GLOBAL_CURRENT_FAMILY);
        using Data = Model::VMPersonDataVariable;
        if (!caller || (caller->GetPersonData(Data(VMTS1Neighbourhood::PD_FAMILY_NUMBER)) != family &&
                        (family != 0 || caller->GetPersonData(Data(77)) == 0)))
            return VMPrimitiveExitCode::GOTO_TRUE;
    }
    // The DVD still yields when the presenter declines or is absent.
    return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
}

void VMSpecialEffectOperand::Read(const uint8_t* bytes) {
    st::Reader io(bytes, OPERAND_SIZE, st::Endian::Little);
    Timeout = io.u16();
    Size = (int8_t)io.u8();
    Zoom = (int8_t)io.u8();
    Flags = (int8_t)io.u8();
    StrIndex = (int8_t)io.u8();
}

void VMSpecialEffectOperand::Write(uint8_t* bytes) {
    st::Writer io(st::Endian::Little);
    io.WriteUInt16(Timeout);
    io.WriteByte((uint8_t)Size);
    io.WriteByte((uint8_t)Zoom);
    io.WriteByte((uint8_t)Flags);
    io.WriteByte((uint8_t)StrIndex);
    auto& a = io.ToArray();
    std::memcpy(bytes, a.data(), std::min(a.size(), OPERAND_SIZE));
}

}}}
