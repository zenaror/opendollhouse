/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// TS1(sims): registers The Sims 1 primitives that FreeSims lacks (FreeSO has them), on top of
// RegisterDefaultPrimitives. Called from the VMContext constructor.
//   25 Alter Budget        -> VMTS1Budget (TSO transfer funds for non-TS1 VMs)
//   51 Manage Inventory    -> VMTS1InventoryOperations (Hot Date and later; FreeSims left 51 unregistered = "true")
//   9 Burn, 21 Show String, 33 Find 5 Worst Motives -> VMTS1MiscPrimitives
//   19 Make New Character -> VMTS1MakeNewCharacter (babies, clones, pets; FreeSO)
//   10 Tutorial, 34 UI Effect -> tutorial controller and UI targets
#include "simantics/VMContext.h"
#include "simantics/VM.h"
#include "simantics/engine/VMMemory.h"
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMTS1Neighbourhood.h"
#include "simantics/engine/VMPrimitiveRegistration.h"
#include "simantics/engine/VMPrimitiveOperand.h"
#include "simantics/primitives/VMTS1InventoryOperations.h"
#include "simantics/primitives/VMTS1Budget.h"
#include "simantics/primitives/VMTS1MakeNewCharacter.h"
#include "simantics/primitives/VMTS1MiscPrimitives.h"
#include <algorithm>
#include <array>
#include <stdexcept>

namespace FSO { namespace SimAntics {
namespace Primitives {
class VMTS1TutorialOperand : public Engine::VMPrimitiveOperand {
public:
    std::array<uint8_t, OPERAND_SIZE> Bytes{};
    void Read(const uint8_t* bytes) override { std::copy_n(bytes, Bytes.size(), Bytes.begin()); }
    void Write(uint8_t* bytes) override { std::copy(Bytes.begin(), Bytes.end(), bytes); }
};

class VMTS1Tutorial : public Engine::VMPrimitiveHandler {
public:
    Engine::VMPrimitiveExitCode Execute(Engine::VMStackFrame* frame, Engine::VMPrimitiveOperand* operand) override {
        using Code = Engine::VMPrimitiveExitCode;
        auto& vm = *frame->VM();
        if (!vm.TS1) return Code::GOTO_TRUE;
        switch (static_cast<VMTS1TutorialOperand*>(operand)->Bytes[0]) {
            case 0: return vm.RegisterTS1Tutorial(frame->Caller) ? Code::GOTO_TRUE : Code::GOTO_FALSE;
            case 1: return vm.UnregisterTS1Tutorial(frame->Caller) ? Code::GOTO_TRUE : Code::GOTO_FALSE;
            default: throw std::runtime_error("Invalid original Tutorial primitive mode");
        }
    }
};

class VMTS1TutorialUIEffect : public Engine::VMPrimitiveHandler {
public:
    Engine::VMPrimitiveExitCode Execute(Engine::VMStackFrame* frame, Engine::VMPrimitiveOperand* operand) override {
        auto& vm = *frame->VM();
        const auto& bytes = static_cast<VMTS1TutorialOperand*>(operand)->Bytes;
        const auto operation = bytes[0];
        if (vm.TS1 && operation <= 2) {
            const auto scope = static_cast<Engine::Scopes::VMVariableScope>(bytes[1]);
            const auto data = int16_t(uint16_t(bytes[2]) | uint16_t(bytes[3]) << 8);
            const auto resolve = [&] { return Engine::Utils::VMMemory::GetVariable(frame, scope, data); };
            const bool enabled = (bytes[4] & 1) != 0;
            const auto publish = [&](TS1TutorialEffect target, int16_t value) {
                if (vm.OnTS1TutorialEffect) vm.OnTS1TutorialEffect(target, value, enabled);
            };
            if (operation == 0) publish(TS1TutorialEffect::Control, resolve());
            const auto id = resolve();
            // All three source paths resolve the dynamic target through the
            // neighborhood table, whose ID is distinct from the lot instance.
            if (id > 0 && Engine::Utils::VMTS1Neighbourhood::GetNeighbor(id))
                publish(operation == 2 ? TS1TutorialEffect::RelationshipPanel
                                       : TS1TutorialEffect::ObjectControl, id);
        }
        return Engine::VMPrimitiveExitCode::GOTO_TRUE;
    }
};
}

void RegisterTS1ExpansionPrimitives(VMContext* ctx) {
    {
        auto reg = new Engine::VMPrimitiveRegistration(new Primitives::VMTS1Budget());
        reg->Opcode = 25;
        reg->Name = "transfer_funds";
        reg->OperandModel = Engine::VMPrimitiveRegistration::Model<Primitives::VMTransferFundsOperand>();
        ctx->AddPrimitive(std::unique_ptr<Engine::VMPrimitiveRegistration>(reg));
    }
    {
        auto reg = new Engine::VMPrimitiveRegistration(new Primitives::VMTS1InventoryOperations());
        reg->Opcode = 51;
        reg->Name = "manage_inventory";
        reg->OperandModel = Engine::VMPrimitiveRegistration::Model<Primitives::VMTS1InventoryOperationsOperand>();
        ctx->AddPrimitive(std::unique_ptr<Engine::VMPrimitiveRegistration>(reg));
    }
    {
        auto reg = new Engine::VMPrimitiveRegistration(new Primitives::VMTS1MakeNewCharacter());
        reg->Opcode = 19;
        reg->Name = "make_new_character";
        reg->OperandModel = Engine::VMPrimitiveRegistration::Model<Primitives::VMTS1MakeNewCharacterOperand>();
        ctx->AddPrimitive(std::unique_ptr<Engine::VMPrimitiveRegistration>(reg));
    }
    {
        auto reg = new Engine::VMPrimitiveRegistration(new Primitives::VMBurn());
        reg->Opcode = 9; reg->Name = "burn";
        reg->OperandModel = Engine::VMPrimitiveRegistration::Model<Primitives::VMBurnOperand>();
        ctx->AddPrimitive(std::unique_ptr<Engine::VMPrimitiveRegistration>(reg));
    }
    {
        auto reg = new Engine::VMPrimitiveRegistration(new Primitives::VMShowString());
        reg->Opcode = 21; reg->Name = "show_string";
        reg->OperandModel = Engine::VMPrimitiveRegistration::Model<Primitives::VMShowStringOperand>();
        ctx->AddPrimitive(std::unique_ptr<Engine::VMPrimitiveRegistration>(reg));
    }
    {
        auto reg = new Engine::VMPrimitiveRegistration(new Primitives::VMFind5WorstMotives());
        reg->Opcode = 33; reg->Name = "find_5_worst_motives";
        reg->OperandModel = Engine::VMPrimitiveRegistration::Model<Primitives::VMFind5WorstMotivesOperand>();
        ctx->AddPrimitive(std::unique_ptr<Engine::VMPrimitiveRegistration>(reg));
    }
    for (uint16_t op : { (uint16_t)10, (uint16_t)34 }) {
        if (ctx->Primitives[op] != nullptr) continue;
        Engine::VMPrimitiveHandler* handler = op == 10
            ? static_cast<Engine::VMPrimitiveHandler*>(new Primitives::VMTS1Tutorial())
            : new Primitives::VMTS1TutorialUIEffect();
        auto reg = new Engine::VMPrimitiveRegistration(handler);
        reg->Opcode = op;
        reg->Name = (op == 10) ? "tutorial" : "ui_effect";
        reg->OperandModel = Engine::VMPrimitiveRegistration::Model<Primitives::VMTS1TutorialOperand>();
        ctx->AddPrimitive(std::unique_ptr<Engine::VMPrimitiveRegistration>(reg));
    }
}

}}
