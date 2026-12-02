/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// Translated from FreeSims SimsVille/SimsAntics/primitives/VMAnimateSim.cs
#include "simantics/primitives/VMAnimateSim.h"
#include <cstring>
#include <memory>
#include <stdexcept>
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMMemory.h"
#include "simantics/engine/VMSimanticsException.h"
#include "simantics/engine/scopes/VMVariableScope.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/model/VMAnimationState.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/model/VMStackObjectVariable.h"
#include "simantics/model/VMPersonDataVariable.h"
#include "simantics/model/VMPersonDataVariable.h"
#include "content/ContentManager.h"
#include "vitaboy/Animation.h"
#include "vitaboy/Appearance.h"
#include "core/io.h"

namespace FSO { namespace SimAntics { namespace Primitives {
using namespace FSO::SimAntics::Engine;
using namespace FSO::SimAntics::Engine::Utils;
using namespace FSO::SimAntics::Engine::Scopes;
using namespace FSO::SimAntics::Model;
using FSO::Vitaboy::Animation;
using FSO::Vitaboy::SimHandGesture;

namespace {
// C# `new VMAnimationState(animation, ...)` dereferences the animation; a null one threw a NullReferenceException.
std::shared_ptr<VMAnimationState> NewAnimState(Animation* animation, bool backwards, VMStackFrame* context) {
    if (animation == nullptr) throw VMSimanticsException("Animate Sim: animation not found.", context);
    return std::make_shared<VMAnimationState>(animation, backwards);
}
}

VMPrimitiveExitCode VMAnimateSim::Execute(VMStackFrame* context, VMPrimitiveOperand* args) {
    auto operand = static_cast<VMAnimateSimOperand*>(args);
    auto avatar = dynamic_cast<VMAvatar*>(context->Caller); // C#: (VMAvatar)context.Caller
    if (avatar == nullptr) throw VMSimanticsException("Animate Sim: caller is not an avatar (invalid cast).", context);

    Animation* animation = nullptr;

    const bool originalClock = context->VM()->TS1 && !avatar->TS1ExternalAnimationClock;
    if (originalClock) avatar->AdoptTS1AnimationControllerWhenIdle();
    if (originalClock && avatar->TS1AnimationController.OriginalLifecycle)
        return ExecuteOriginal(context,args);
    // Legacy save/external-controller compatibility path.
    uint16_t id = operand->IDFromParam() ? (uint16_t)context->Args.at(operand->AnimationID) : operand->AnimationID;
    // The isolated CAS controller still supplies its own duration-based clock.
    float ts1Speed = context->VM()->TS1 && !originalClock ? 30 / 25.0f : 1.0f;
    auto speedFor = [&](std::shared_ptr<VMAnimationState>& st, bool foreground = true) {
        st->Speed = ts1Speed;
        if (originalClock) {
            st->TS1ScriptAnimation = true;
            avatar->TS1RawAnimationClock = operand->RawTS1Clock();
            if (foreground) avatar->TS1HurryableAnimation = operand->Hurryable();
            avatar->StartTS1Animation(st, foreground && operand->Hurryable() ? avatar->TS1MotionRate : 1.f);
        } else if (avatar->GetValue(VMStackObjectVariable::WalkStyle) == 1 && operand->Hurryable()) st->Speed *= 2;
    };

    if (id == 0) { //reset
        if (originalClock) {
            // DVD 58950f: each model channel has its own reset. Mode3 zero
            // follows mode0; it is not the custom-carry reset (mode2).
            if (operand->Mode() == 1) avatar->TS1BackgroundAnimationState.reset();
            else if (operand->Mode() == 2) avatar->CarryAnimationState.reset();
            else {
                avatar->TS1LegacyTerminalPose.reset();
                avatar->Animations.clear();
                if (avatar->TS1AnimationController.ClassicPoseEventsPending) {
                    avatar->TS1AnimationController.Events.clear();
                    avatar->TS1AnimationController.ClassicPoseEventsPending = false;
                }
                avatar->SetPersonData(static_cast<VMPersonDataVariable>(19), 0);
            }
            return VMPrimitiveExitCode::GOTO_TRUE;
        }
        if (context->VM()->TS1 && operand->Mode() == 3) { avatar->CarryAnimationState = nullptr; return VMPrimitiveExitCode::GOTO_TRUE; } // FreeSO
        if (avatar->GetPersonData(VMPersonDataVariable::HeadSeekState) == 1) avatar->SetPersonData(VMPersonDataVariable::HeadSeekState, 4); // FreeSO
        avatar->Animations.clear();
        auto posture = avatar->GetPersonData(VMPersonDataVariable::Posture);

        if (posture != 1 && posture != 2) posture = 3; //sit and kneel are 1 and 2, 0 is stand but in walk animations it's 3.
        //todo: swimming??

        animation = FSO::Content::Content::Get()->AvatarAnimations->Get(avatar->WalkAnimations[posture] + ".anim");
        if (animation == nullptr && context->VM()->TS1) return VMPrimitiveExitCode::GOTO_TRUE; // FreeSO
        auto state = NewAnimState(animation, operand->PlayBackwards(), context);
        state->Speed = ts1Speed;
        avatar->StartTS1Animation(state);
        state->Loop = true;
        avatar->Animations.push_back(state);

        if (avatar->GetSlot(0) != nullptr) //if we're carrying something, set carry animation to default carry.
        {
            avatar->CarryAnimationState = NewAnimState(FSO::Content::Content::Get()->AvatarAnimations->Get("a2o-rarm-carry-loop.anim"), false, context);
            avatar->StartTS1Animation(avatar->CarryAnimationState);
            if (avatar->CarryAnimationState->TS1Clock) avatar->CarryAnimationState->Loop = true;
        }
        else avatar->CarryAnimationState = nullptr;
        return VMPrimitiveExitCode::GOTO_TRUE;
    }

    auto source = operand->Source;
    animation = VMMemory::GetAnimation(context, source, id, operand->Mode());
    if (animation == nullptr) {
        // TS1(sims): FreeSO returns true *next tick*. Returning at once let loops around a missing animation
        // (child Toy Box 'Play' -> global 'Exit fun object') spin 500k primitives in one tick and reset the Sim.
        return context->VM()->TS1 ? VMPrimitiveExitCode::GOTO_TRUE_NEXT_TICK : VMPrimitiveExitCode::GOTO_TRUE;
    }

    if (operand->Mode() == 1 && context->VM()->TS1) { // TS1(sims): FreeSO mode 1 — start a looping animation, don't wait
        if (!originalClock) avatar->Animations.clear();
        auto state = NewAnimState(animation, operand->PlayBackwards(), context);
        speedFor(state, false);
        state->Loop = true;
        if (originalClock) avatar->TS1BackgroundAnimationState = state;
        else avatar->Animations.push_back(state);
        if (!originalClock && avatar->Avatar != nullptr) {
            avatar->Avatar->LeftHandGesture = SimHandGesture::Idle;
            avatar->Avatar->RightHandGesture = SimHandGesture::Idle;
        }
        return VMPrimitiveExitCode::GOTO_TRUE;
    }

    if (operand->Mode() == 3 && !originalClock) // legacy controller
        avatar->CarryAnimationState = nullptr;

    if (operand->Mode() == 0 || operand->Mode() == 3) //Play and Wait
    {
        auto& controller = avatar->TS1AnimationController;
        auto* current = avatar->CurrentAnimationState();
        // A classic save can retain the stopped pose from an earlier
        // invocation while an authored wait is on the stack. An inactive
        // script must start a fresh clip even when it names the same asset.
        const bool heldPose = originalClock && current && current->TS1Clock &&
            !current->TS1ScriptAnimation && !current->Loop && current->EndReached && current->Speed == 0.f;
        if (!current || current->Anim != animation || heldPose)
        {
            /** Start it **/
            if (originalClock) {
                if (controller.ClassicPoseEventsPending) {
                    controller.Events.clear();
                    controller.ClassicPoseEventsPending = false;
                }
                if (operand->Mode() == 3) avatar->CarryAnimationState.reset();
            }
            avatar->Animations.clear();
            auto astate = NewAnimState(animation, operand->PlayBackwards(), context);
            speedFor(astate);
            avatar->Animations.push_back(astate);

            if (avatar->Avatar != nullptr) {
                avatar->Avatar->LeftHandGesture = SimHandGesture::Idle;
                avatar->Avatar->RightHandGesture = SimHandGesture::Idle;
            }
            return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
        }
        else
        {
            auto* cAnim = current;
            if (originalClock && controller.ClassicPoseEventsPending && !controller.Events.empty()) {
                const auto event = controller.Events.front();
                controller.Events.erase(controller.Events.begin());
                controller.ClassicPoseEventsPending = !controller.Events.empty();
                if (event < 100) {
                    const int count = operand->ExpectedEventCount < 128
                        ? operand->ExpectedEventCount : int(operand->ExpectedEventCount) - 256;
                    const int expected = operand->PlayBackwards() ? count - cAnim->EventsRun - 1 : cAnim->EventsRun;
                    // DVD 5899e3 waits one step after discarding an already
                    // consumed or out-of-range sequential event.
                    if (expected < 0 || expected >= count || event != expected)
                        return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
                    ++cAnim->EventsRun;
                }
                const auto value = int16_t(uint16_t(event));
                if (operand->StoreFrameInLocal())
                    VMMemory::SetVariable(context, VMVariableScope::Local, operand->LocalEventNumber, value);
                else
                    VMMemory::SetVariable(context, VMVariableScope::Parameters, 0, value);
                return VMPrimitiveExitCode::GOTO_FALSE;
            }

            // Classic-restored clips carry the loader's interrupt default.
            // Keep the operand flag for clips using the older event queue.
            const bool interrupted = originalClock && (cAnim->TS1ScriptInterruptible || (operand->Flags & 8)) &&
                context->Thread->TS1ShouldNotifyIdle();
            if (originalClock && (cAnim->EndReached || interrupted) && cAnim->EventQueue.empty())
            {
                // Both completion paths deliver real events first. Handle one
                // missing event per poll because the script can change state.
                const int expected = operand->ExpectedEventCount < 128 ? operand->ExpectedEventCount :
                    int(operand->ExpectedEventCount) - 256;
                if (cAnim->EventsRun < expected) {
                    const int event = cAnim->EventsRun++;
                    cAnim->EventQueue.push_back(operand->PlayBackwards() ? expected - event - 1 : event);
                }
            }
            else if (!originalClock && cAnim->EndReached)
            {
                while (cAnim->EventsRun < operand->ExpectedEventCount)
                    cAnim->EventQueue.push_back(cAnim->EventsRun++);
            }

            if (cAnim->EventQueue.size() > 0) //favor events over end. do not want to miss any.
            {
                auto code = cAnim->EventQueue[0];
                cAnim->EventQueue.erase(cAnim->EventQueue.begin());
                if (operand->StoreFrameInLocal())
                    VMMemory::SetVariable(context, VMVariableScope::Local, operand->LocalEventNumber, code);
                else
                    VMMemory::SetVariable(context, VMVariableScope::Parameters, 0, code);
                return VMPrimitiveExitCode::GOTO_FALSE;
            }
            else if (cAnim->EndReached || interrupted)
            {
                // The DVD holds the terminal pose through the following
                // authored wait. Keep that display without retaining the
                // legacy adapter's opcode or replaying its events.
                if (originalClock && cAnim->EndReached && !cAnim->Loop && cAnim->Weight > 0.f) {
                    avatar->TS1LegacyTerminalPose = avatar->Animations.front();
                    avatar->TS1LegacyTerminalPosture = avatar->GetPersonData(VMPersonDataVariable::Posture);
                    avatar->TS1LegacyTerminalTick = context->Thread->Context->Clock->Ticks;
                }
                avatar->Animations.clear();
                return VMPrimitiveExitCode::GOTO_TRUE;
            }
            else
            {
                return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
            }
        }
    }
    else if (operand->Mode() == 2) //set custom carry animation
    {
        avatar->CarryAnimationState = NewAnimState(animation, originalClock && operand->PlayBackwards(), context);
        if (originalClock) {
            avatar->TS1RawAnimationClock = operand->RawTS1Clock();
            avatar->StartTS1Animation(avatar->CarryAnimationState);
            avatar->CarryAnimationState->Loop = true;
        }
        return VMPrimitiveExitCode::GOTO_TRUE;
    }
    else return VMPrimitiveExitCode::GOTO_TRUE;
}

void VMAnimateSimOperand::Read(const uint8_t* bytes) {
    st::Reader io(bytes, 8, st::Endian::Little);
    AnimationID = io.u16();
    LocalEventNumber = io.u8();
    _pad = io.u8();
    Source = (VMAnimationScope)io.u8();
    Flags = io.u8();
    ExpectedEventCount = io.u8();
}

void VMAnimateSimOperand::Write(uint8_t* bytes) {
    // C#: BinaryWriter over new MemoryStream(bytes) (little endian, fixed 8 bytes)
    st::Writer io(st::Endian::Little);
    io.WriteUInt16(AnimationID);
    io.WriteByte(LocalEventNumber);
    io.WriteByte((uint8_t)0);
    io.WriteByte((uint8_t)Source);
    io.WriteByte(Flags);
    io.WriteByte(ExpectedEventCount);
    auto& buf = io.ToArray();
    if (buf.size() > 8) throw std::runtime_error("Memory stream is not expandable.");
    std::memcpy(bytes, buf.data(), buf.size());
}

std::string VMAnimateSimOperand::ToString() const {
    // C# Enum.ToString(): the member name, or the number when undefined.
    std::string src;
    switch (Source) {
        case VMAnimationScope::Object: src = "Object"; break;
        case VMAnimationScope::Global: src = "Global"; break;
        case VMAnimationScope::PersonStock: src = "PersonStock"; break;
        case VMAnimationScope::Misc: src = "Misc"; break;
        default: src = std::to_string((int)Source); break;
    }
    return "Animate Sim (id " + std::to_string(AnimationID) + " from " + src + ")";
}

}}}
