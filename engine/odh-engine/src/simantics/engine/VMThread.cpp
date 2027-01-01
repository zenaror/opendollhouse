/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.SimAntics.Engine.VMThread — handles instruction execution.
//#define THROW_SIMANTICS
#define IDE_COMPAT

#include "common/TS1RoutePolicy.h"
#include "simantics/engine/VMTS1Neighbourhood.h"
#include "files/formats/iff/chunks/FAMI.h"
#include "content/TS1NeighbourProvider.h"
#include <algorithm>
#include <limits>
#include "simantics/engine/VMThread.h"
#include "common/VitaLotTrace.h"
#if defined(__vita__)
#include "common/VitaVmMetadataTrace.h"
#endif
#include "files/formats/iff/chunks/SLOT.h"
#include "simantics/engine/VMRoutingFrame.h"
#include "simantics/engine/VMActionCallback.h"
#include "simantics/engine/VMSimanticsException.h"
#include "simantics/primitives/VMBreakPoint.h"
#include "simantics/primitives/VMExpression.h"
#include "simantics/primitives/VMRelationship.h"
#if defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
#include "simantics/engine/ChoiceLookup.h"
#include "simantics/primitives/VMGenericTSOCall.h"
#include "simantics/primitives/VMTestObjectType.h"
#include "simantics/engine/VMMemory.h"
#endif
#include "simantics/primitives/VMSetToNext.h"
#include "simantics/model/VMSetToNextCache.h"
#include "simantics/engine/VMPrimitiveRegistration.h"
#include "simantics/engine/VMDialogOperand.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/engine/TS1PersonAccess.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/model/VMDialogInfo.h"
#include "simantics/model/TSOPlatform/VMTSOAvatarState.h"
#include "simantics/model/TSOPlatform/VMTSOObjectState.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include <array>
#include <stdexcept>

namespace FSO { namespace SimAntics { namespace Engine {
using namespace FSO::Files::Formats::IFF::Chunks;
using namespace FSO::SimAntics::Model;
using namespace FSO::SimAntics::Model::TSOPlatform;

int32_t VMThread::MAX_USER_ACTIONS = 20;
const int32_t VMThread::MAX_LOOP_COUNT = 500000;

namespace {
constexpr size_t TS1CallHeaderWords = 8;

enum class TS1ActionCheck { Choice, Queue };

std::unique_ptr<std::vector<VMPieMenuInteraction>> CheckTS1ActionFor(
    VMThread& thread, const std::shared_ptr<VMQueuedAction>& action, TS1ActionCheck check,
    bool autonomous = false, bool joining = false);

size_t TS1FrameWords(const VMStackFrame& frame) {
    if (frame.IsRoutingFrame()) return 0;
    if (!frame.Routine) return TS1CallHeaderWords;
    const size_t words = size_t(frame.Routine->Arguments) + frame.Routine->Locals;
    return TS1CallHeaderWords + ((words + 3) & ~size_t(3));
}

int16_t SignedWord(uint16_t bits) {
    return bits < 0x8000 ? int16_t(bits) : int16_t(int32_t(bits) - 0x10000);
}

struct ActiveCallScope {
    VMThread** Slot;
    VMThread* Previous;
    ActiveCallScope(VMThread** slot, VMThread* current) : Slot(slot), Previous(slot ? *slot : nullptr) {
        if (Slot) *Slot = current;
    }
    ~ActiveCallScope() { if (Slot) *Slot = Previous; }
};
}

size_t VMThread::TS1FrameEnd() const {
    size_t offset = TS1CallBase;
    for (const auto& frame : Stack) offset += TS1FrameWords(*frame);
    return offset;
}

void VMThread::RetainTS1Frame(size_t offset, const VMStackFrame& frame) {
    const auto size = TS1FrameWords(frame);
    if (size == 0) return;
    auto& words = *TS1CallWords;
    if (words.size() < offset + size) words.resize(offset + size);
    auto header = words.begin() + offset;
    std::fill_n(header, TS1CallHeaderWords, 0);
    if (!frame.Routine) {
        header[0] = -1;
        header[4] = 1;
        return;
    }
    const size_t args = frame.Routine->Arguments, locals = frame.Routine->Locals;
    header[0] = SignedWord(frame.Routine->ID);
    header[1] = SignedWord(frame.InstructionPointer);
    header[2] = frame.StackObjectID();
    header[3] = SignedWord(uint16_t((args & 255) << 8 | (locals & 255)));
    header[4] = SignedWord(uint16_t(frame.PrimitiveState));
    header[5] = SignedWord(uint16_t(uint32_t(frame.PrimitiveState) >> 16));
    // The original frame also carries a process-local definition address.
    // Only stable interpreter values belong in this portable storage.
    auto data = header + TS1CallHeaderWords;
    const auto argWords = std::min(args, frame.Args.size());
    const auto localWords = std::min(locals, frame.Locals.size());
    std::copy_n(frame.Args.begin(), argWords, data);
    std::fill(data + argWords, data + args, 0);
    std::copy_n(frame.Locals.begin(), localWords, data + args);
    std::fill(data + args + localWords, data + args + locals, 0);
}

void VMThread::DropFrames(size_t keep) {
    if (keep == 0) PortableRunInstructions = 0;
    if (keep >= Stack.size()) return;
    if (Context && Context->VM && Context->VM->TS1) {
        if (!TS1CallWords) TS1CallWords = std::make_shared<TS1CallStorage>();
#if defined(ODH_VITA_FAST_VM_DISPATCH) && defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
        // The usual check return drops exactly one frame. Retain its
        // terminal PC, arguments and locals at the end of the live prefix.
        if (IsCheck && Context->VM->ActiveChoiceLookup && FSO::Common::TS1TickPolicy::ChoiceStack &&
            keep + 1 == Stack.size()) {
            size_t offset = TS1CallBase;
            for (size_t i = 0; i < keep; ++i) offset += TS1FrameWords(*Stack[i]);
            RetainTS1Frame(offset, *Stack.back());
            Stack.pop_back();
            return;
        }
#endif
        size_t offset = TS1FrameEnd();
        for (size_t i = Stack.size(); i > keep;) {
            const auto& frame = *Stack[--i];
            offset -= TS1FrameWords(frame);
            RetainTS1Frame(offset, frame);
        }
    }
    Stack.resize(keep);
}

bool VMThread::TryResumeTS1Route(VMStackFrame* frame, VMPrimitiveExitCode& result) {
    if (!Context || !Context->VM->TS1 || IsCheck || !TS1RouteDefaultsKnown ||
        !frame || frame->Thread != this || frame->IsRoutingFrame() ||
        Stack.empty() || Stack.back().get() != frame || !frame->Routine ||
        frame->InstructionPointer >= frame->Routine->Instructions.size() || frame->PrimitiveState == 0)
        return false;
    const auto opcode = frame->GetCurrentInstruction().Opcode;
    if (opcode != 27 && opcode != 45) return false;
    // Defaults are below every live native descriptor. An ancestor's native
    // descriptor cannot be consumed as this instruction's classic placeholder.
    for (const auto& child : Stack) if (child->IsRoutingFrame()) return false;
    if (TS1RouteDefaultsCount != 0) {
        --TS1RouteDefaultsCount;
        if (opcode == 45 && frame->PrimitiveState == VMRoutingFrame::TS1LostTargetState &&
            (!frame->StackObject || VMRoutingFrame::IsTS1UnplacedRouteTarget(frame->StackObject->Position()))) {
            result = VMPrimitiveExitCode::GOTO_FALSE;
            return true;
        }
        frame->PrimitiveState = 0;
        result = VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
    } else result = VMPrimitiveExitCode::GOTO_FALSE; // normal branch clears state
    return true;
}

VMPrimitiveExitCode VMThread::EvaluateCheck(VMContext* context, VMEntity* entity, std::shared_ptr<VMStackFrame> initFrame) {
    return EvaluateCheck(context, entity, initFrame, nullptr, nullptr);
}

VMPrimitiveExitCode VMThread::EvaluateCheck(VMContext* context, VMEntity* entity, std::shared_ptr<VMStackFrame> initFrame, std::shared_ptr<VMQueuedAction> action) {
    return EvaluateCheck(context, entity, initFrame, action, nullptr);
}

VMPrimitiveExitCode VMThread::EvaluateCheck(VMContext* context, VMEntity* entity, std::shared_ptr<VMStackFrame> initFrame, std::shared_ptr<VMQueuedAction> action, std::vector<VMPieMenuInteraction>* actionStrings,
        const TTABInteraction* ts1CheckedInteraction) {
    VM::TS1InterpreterScope running(*context->VM);
    // Both pinned references clone temporaries when Scheduler.RunningNow is
    // false. In particular, opening a pie menu must not overwrite live action
    // registers. Keep the existing in-tick writeback for simulation checks.
    const bool persistTemps = context->VM && context->VM->EntityTickRunning();
#if defined(ODH_VITA_FAST_VM_DISPATCH) && (defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)))
    // Only the allocation is reusable. A nested check gets a separate
    // vector while its caller owns the storage. Never retain a live frame.
    const bool reuse = persistTemps && context->VM->TS1 &&
        (ts1CheckedInteraction || FSO::Common::TS1RoutePolicy::CheckStorage) &&
        CanPrepareChoices(*context->VM);
    static thread_local std::vector<std::shared_ptr<VMStackFrame>> spareFrames;
    VMThread temp(context, entity, reuse ? 0 : 5);
    if (reuse) {
        temp.Stack.swap(spareFrames);
        temp.Stack.reserve(5);
    }
#else
    VMThread temp(context, entity, 5);
#endif
    auto* thread = entity->Thread.get();
    auto* enclosing = thread && context->VM->TS1 ? thread->ActiveTS1Call : nullptr;
    auto* registers = enclosing ? enclosing : thread;
    if (registers) {
        temp.TempRegisters = registers->TempRegisters;
        temp.TempXL = registers->TempXL;
    }
    temp.IsCheck = true;
    if (context->VM->TS1 && thread) {
        // A standalone UI query starts with disposable words. Children share
        // their enclosing invocation even when it runs outside a simulation tick.
        auto* parent = enclosing ? enclosing : thread;
        if (enclosing || persistTemps || thread->TS1SynchronousCallRunning()) {
            if (!parent->TS1CallWords) parent->TS1CallWords = std::make_shared<TS1CallStorage>();
            temp.TS1CallWords = parent->TS1CallWords;
        } else temp.TS1CallWords = std::make_shared<TS1CallStorage>();
        const auto checkBase = parent->TS1FrameEnd();
        temp.TS1CallBase = checkBase + TS1CallHeaderWords;
        temp.RetainTS1Frame(checkBase, VMStackFrame{});
    }
    ActiveCallScope checkCursor(context->VM->TS1 && thread ? &thread->ActiveTS1Call : nullptr, &temp);
    temp.ActionStrings = actionStrings; //generate and place action strings in here
    temp.TS1CheckedInteraction = ts1CheckedInteraction;
#if defined(ODH_VITA_FAST_VM_DISPATCH) && defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
    if (reuse && ts1CheckedInteraction && FSO::Common::TS1TickPolicy::ChoiceStack)
        temp.Push(std::move(initFrame));
    else
#endif
        temp.Push(initFrame);
    if (action != nullptr) {
        temp.Queue.push_back(action); //this check runs an action. We may need its interaction number, etc.
        temp.ActiveQueueBlock = 0; // TS1(sims): FreeSO
    }
    while (temp.Stack.size() > 0 && temp.DialogCooldown == 0 && !entity->Dead) //keep going till we're done! idling is for losers!
    {
        temp.Tick();
        temp.ThreadBreak = VMThreadBreakMode::Active; //cannot breakpoint in check trees
    }
    temp.DropFrames();
#if defined(ODH_VITA_FAST_VM_DISPATCH) && (defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)))
    if (reuse && temp.Stack.empty() && temp.Stack.capacity() <= 32 &&
        temp.Stack.capacity() > spareFrames.capacity())
        temp.Stack.swap(spareFrames);
#endif
    // Reference checks share registers only during entity execution.
    if (persistTemps && registers) {
        registers->TempRegisters = temp.TempRegisters;
        registers->TempXL = temp.TempXL;
    }
    if (actionStrings != nullptr && (actionStrings->empty() || context->VM->TS1)) {
        if (actionStrings->empty()) actionStrings->emplace_back();
        // TS1 scores the completed check's ads independently of a script also
        // supplying a localized action name. The chooser reads the first entry.
        if (!temp.MotiveAdChanges.empty()) {
            actionStrings->front().MotiveAdChanges =
                std::make_shared<std::unordered_map<int32_t, int16_t>>(std::move(temp.MotiveAdChanges));
        }
    }
    return (temp.DialogCooldown > 0) ? VMPrimitiveExitCode::RETURN_FALSE : temp.LastStackExitCode;
}

bool VMThread::RunTS1Initializer(std::shared_ptr<VMStackFrame> frame) {
    if (!Context || !Context->VM || !Context->VM->TS1 || IsCheck ||
        !Queue.empty() || !TS1ObjectUses.empty())
        throw std::runtime_error("TS1 initializer requires a fresh object machine");
    struct InitializerScope {
        bool& Flag;bool Previous;
        explicit InitializerScope(bool& flag):Flag(flag),Previous(flag){Flag=true;}
        ~InitializerScope(){Flag=Previous;}
    } scope(TS1InitializerActive);
    return RunTS1SynchronousCall(std::move(frame));
}

bool VMThread::RunTS1Load(std::shared_ptr<VMStackFrame> frame) {
    return RunTS1SynchronousCall(std::move(frame));
}

VMStackFrame* VMThread::TS1OrdinaryTopFrame() const {
    auto boundary = Stack.end();
    if (TS1ImmediateCallRunning()) {
        // Synchronous callbacks park the ordinary frames below the first
        // sentinel. Notifications still address the parked execution.
        boundary = std::find_if(Stack.begin(), Stack.end(), [](const auto& frame) {
            return frame && !frame->Routine && !frame->Caller && !frame->IsRoutingFrame();
        });
    }
    return boundary == Stack.begin() ? nullptr : (boundary - 1)->get();
}

bool VMThread::RunTS1SynchronousCall(std::shared_ptr<VMStackFrame> frame) {
    if (!Context || !Context->VM || !Context->VM->TS1 || IsCheck)
        throw std::runtime_error("TS1 synchronous call requires an original object machine");
    // The DVD's sentinel protects the prepared Main stack, while the same
    // machine owns Init's temporaries. Keep that boundary on every exit.
    struct Restore {
        VMThread& Thread;
        std::vector<std::shared_ptr<VMStackFrame>> Stack;
        int32_t Count;
        bool Continue, Initializing;
        VMPrimitiveExitCode Result;
        VMThreadBreakMode Break;
        std::shared_ptr<VMStackFrame> Boundary;
        explicit Restore(VMThread& thread) : Thread(thread), Stack(thread.Stack),
            Count(thread.TicksThisFrame), Continue(thread.ContinueExecution),
            Initializing(thread.TS1SynchronousActive), Result(thread.LastStackExitCode),
            Break(thread.ThreadBreak), Boundary(thread.TS1SynchronousBoundary) {}
        ~Restore() {
            Thread.DetachTS1StackMotion(Stack.size());
            // Keep unwinding allocation-free if the synchronous runner threw.
            Thread.Stack=std::move(Stack);Thread.TicksThisFrame=Count;
            Thread.ContinueExecution=Continue;Thread.TS1SynchronousActive=Initializing;
            Thread.LastStackExitCode=Result;Thread.ThreadBreak=Break;
            Thread.TS1SynchronousBoundary=std::move(Boundary);
        }
    } restore(*this);
    TS1SynchronousActive=true;TicksThisFrame=0;ThreadBreak=VMThreadBreakMode::Active;
    ContinueExecution=true;LastStackExitCode=VMPrimitiveExitCode::RETURN_FALSE;
    TS1SynchronousBoundary=std::make_shared<VMStackFrame>();
    Stack.push_back(TS1SynchronousBoundary);
    if (!frame || !frame->Routine || !Push(std::move(frame))) return false;
    while (Stack.size()>restore.Stack.size() && !Entity->Dead) {
        if (TicksThisFrame++ > MAX_LOOP_COUNT)
            throw std::runtime_error(TS1InitializerActive ? "TS1 initializer entered an instruction loop" : "TS1 synchronous call entered an instruction loop");
        NextInstruction();
        if (Stack.size()>restore.Stack.size() && !ContinueExecution)
            throw std::runtime_error(TS1InitializerActive ? "TS1 initializer attempted to suspend" : "TS1 synchronous call attempted to suspend");
    }
    return LastStackExitCode==VMPrimitiveExitCode::RETURN_TRUE;
}

void VMThread::RunTS1FreshTick() {
    struct Scope {
        bool& Active;
        bool Previous;
        explicit Scope(bool& active):Active(active),Previous(active){Active=true;}
        ~Scope(){Active=Previous;}
    } scope(TS1FreshTickActive);
    Entity->Tick();
}

bool VMThread::RunInMyStack(BHAV* bhav, FSO::Content::GameObject* CodeOwner, const int16_t passVars[4], VMEntity* stackObj) {
    if (!bhav) return false;
    const auto ts1 = Context->VM->TS1;
    if (ts1 && ActiveTS1Call && ActiveTS1Call != this)
        return ActiveTS1Call->RunInMyStack(bhav, CodeOwner, passVars, stackObj);
    if (!ts1 && Stack.empty()) return false;
    VM::TS1InterpreterScope running(*Context->VM);

    // A named check can run on another object's real thread. Preserve its
    // live registers when the invocation originates outside simulation.
    const bool isolated = ts1 && !IsCheck && !Context->VM->EntityTickRunning()
        && !TS1SynchronousCallRunning();
    auto* owner = Entity ? Entity->Thread.get() : nullptr;
    struct RestoreCall {
        VMThread& Thread;
        bool Isolated;
        std::array<int16_t, 20> Temps;
        std::array<int32_t, 2> LongTemps;
        std::shared_ptr<TS1CallStorage> Words;
        size_t Base;
        std::vector<std::shared_ptr<VMStackFrame>> Stack;
        std::vector<std::shared_ptr<VMQueuedAction>> Queue;
        bool WasCheck, WasContinuing, WasNamedCheck;
        int8_t QueueBlock;
        VMPrimitiveExitCode Result;
        ~RestoreCall() {
            Thread.Stack = std::move(Stack);
            Thread.Queue = std::move(Queue);
            Thread.IsCheck = WasCheck;
            Thread.ContinueExecution = WasContinuing;
            Thread.TS1NamedCheckActive = WasNamedCheck;
            Thread.ActiveQueueBlock = QueueBlock;
            Thread.LastStackExitCode = Result;
            Thread.TS1CallWords = std::move(Words);
            Thread.TS1CallBase = Base;
            if (Isolated) {
                Thread.TempRegisters = Temps;
                Thread.TempXL = LongTemps;
            }
        }
    };
    const auto start = ts1 ? TS1FrameEnd() : 0;
    // A new live bank is retained by the executor; a disposable bank dies
    // with the outermost inspection.
    if (ts1 && !isolated && !TS1CallWords) TS1CallWords = std::make_shared<TS1CallStorage>();
    RestoreCall restore{*this, isolated, TempRegisters, TempXL, TS1CallWords, TS1CallBase,
                        std::move(Stack), std::move(Queue), IsCheck, ContinueExecution,
                        TS1NamedCheckActive, ActiveQueueBlock, LastStackExitCode};
    ActiveCallScope invocation(ts1 && owner ? &owner->ActiveTS1Call : nullptr, this);
    Stack.clear();
    Queue.clear();
    IsCheck = true;
    TS1NamedCheckActive = ts1;
    ActiveQueueBlock = -1;
    VMStackFrame fallback;
    fallback.Caller = fallback.Callee = Entity;
    const auto previous = restore.Stack.empty() ? &fallback : restore.Stack.back().get();
    try {
        if (ts1) {
            if (isolated) TS1CallWords = std::make_shared<TS1CallStorage>();
            RetainTS1Frame(start, VMStackFrame{});
            TS1CallBase = start + TS1CallHeaderWords;
        }
        ExecuteSubRoutine(previous, bhav, CodeOwner, Primitives::VMSubRoutineOperand(passVars));
        if (Stack.empty()) return false;
        Stack.back()->StackObject = stackObj;
        Stack.back()->StackObjectRawID = stackObj ? stackObj->ObjectID : 0;
        int32_t steps = 0;
        while (!ts1 || steps++ < MAX_CHECK_LOOP_COUNT) {
            ContinueExecution = false;
            NextInstruction();
            if (Stack.empty()) return LastStackExitCode == VMPrimitiveExitCode::RETURN_TRUE;
            if (ts1 && (!ContinueExecution || (Entity && Entity->Dead))) break;
        }
    } catch (const std::exception&) {
        // Failed or incomplete checks leave the live execution parked.
    }
    if (ts1) DropFrames();
    return false;
}

VMThread::VMThread(VMContext* context, VMEntity* entity, int32_t stackSize) {
    this->Context = context;
    this->Entity = entity;
    TS1RouteDefaultsKnown = context && context->VM && context->VM->TS1;
    TempRegisters.fill(0);
    TempXL.fill(0);
    this->Stack.reserve((size_t)std::max<int32_t>(0, stackSize));
}

/// Checks to see if it can push an interaction, and pushes it. Returns true on success, false on failure.
// TS1(sims): FreeSO VMThread.AttemptPush. Runs the next queued interaction *after* the active queue block (so
// an interaction can run a nested one, as TS1 does), only if its priority beats the running one (person data
// Priority). Interactions that fail their check are dropped. FreeSims always took Queue[0].
bool VMThread::AttemptPush() {
    auto avatar = dynamic_cast<VMAvatar*>(Entity);
    if (Context->VM->TS1 && avatar != nullptr) {
        if (!TS1ShouldNotifyIdle()) return false;
        return AttemptTS1Push(Stack.empty() ? nullptr : Stack.back().get()) == VMPrimitiveExitCode::CONTINUE;
    }
    int32_t priorityCompare = (avatar == nullptr) ? 0 : avatar->GetPersonData(VMPersonDataVariable::Priority);
    if (priorityCompare <= 2) priorityCompare -= 1; //autonomous interactions fall through to other ones
    QueueDirty = true;
    while ((int)Queue.size() > ActiveQueueBlock + 1) {
        auto item = Queue[ActiveQueueBlock + 1];
        if (item->Priority <= priorityCompare) return false;
        if (item->Cancelled) Entity->SetFlag(VMEntityFlags::InteractionCanceled, item->Cancelled);
        if (IsCheck || ((item->Mode != VMQueueMode::ParentIdle || !Entity->GetFlag(VMEntityFlags::InteractionCanceled)) && CheckAction(item) != nullptr)) {
            Entity->SetFlag(VMEntityFlags::InteractionCanceled, false);
            if (!ExecuteAction(item)) return false;
            ActiveQueueBlock++;
            return true;
        } else {
            Queue.erase(Queue.begin() + (ActiveQueueBlock + 1)); //keep going.
        }
    }
    return false;
}

// DVD 0045d92c. The native queue retains active records before its pending
// records; only the first pending record represents the original ring front.
bool VMThread::TS1ShouldNotifyIdle() const {
    const auto avatar = dynamic_cast<VMAvatar*>(Entity);
    if (!avatar || avatar->GetPersonData(VMPersonDataVariable::NonInterruptable) != 0) return false;
    const auto next = size_t(ActiveQueueBlock + 1);
    if (next < Queue.size() && Queue[next] &&
        (Queue[next]->Priority > avatar->GetPersonData(VMPersonDataVariable::Priority) ||
         (Queue[next]->Flags & TTABFlags::FSOPushHead) != 0)) return true;
    const auto lot = Context->VM->GetGlobalValue(10);
    bool residential = lot == 0;
    if (lot != 0) {
        auto hood = FSO::Content::Content::Get()->Neighborhood.get();
        if (hood) {
            const auto zone = hood->ZoningDictionary.find(lot);
            residential = zone != hood->ZoningDictionary.end() && zone->second == 0;
        }
    }
    return residential && avatar->GetPersonData(VMPersonDataVariable::PersonType) < 2 &&
        (avatar->GetMotiveDataFloat(VMMotive::Hunger) < -99.0f ||
         avatar->GetMotiveDataFloat(VMMotive::Bladder) < -99.0f ||
         (avatar->GetMotiveDataFloat(VMMotive::Energy) < -99.0f &&
          avatar->GetPersonData(VMPersonDataVariable::Gender) <= 1));
}

VMPrimitiveExitCode VMThread::AttemptTS1Push(VMStackFrame* context) {
    const auto next = size_t(ActiveQueueBlock + 1);
    if (next >= Queue.size()) return VMPrimitiveExitCode::GOTO_TRUE;
    const auto action = Queue[next];
    if (context && context->PrimitiveState == 1 && (action->Flags & TTABFlags::FSOPushHead) == 0)
        return VMPrimitiveExitCode::GOTO_TRUE;
    // A failed front record is discarded for this tick, not followed by a
    // synchronous scan of every later item. The original retries opcode17.
    Queue.erase(Queue.begin() + next);
    QueueDirty = true;
    bool available = true;
    if (action->Mode == VMQueueMode::Normal && action->InteractionNumber >= 0 && action->Callee && !action->Callee->Dead) {
        auto authored = action->Callee->GetAction(action->InteractionNumber, Entity, Context);
        available = bool(authored);
        if (authored) {
            action->CheckRoutine = authored->CheckRoutine;
            const auto runtime = action->Flags & (TTABFlags::FSOPushHead | TTABFlags::FSOPushTail |
                TTABFlags::FSODirectControl | TTABFlags::TS1HideQueueIcon | TTABFlags::TS1InheritActionName);
            action->Flags = authored->Flags | static_cast<TTABFlags>(runtime);
            action->Flags2 = authored->Flags2;
        }
    }
    if (!available || !action->Callee || action->Callee->Dead || !action->ActionRoutine ||
        action->ActionRoutine->Instructions.empty() ||
        !CheckTS1ActionFor(*this, action, TS1ActionCheck::Queue) || !ExecuteAction(action)) {
        if (action->Callee && !action->Callee->Dead)
            action->Callee->ExecuteEntryPoint(4, Context, true, Entity);
        return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
    }
    if (Context->VM->TS1 && !IsCheck) if (auto avatar=dynamic_cast<VMAvatar*>(Entity)) {
        AcquireTS1ObjectUse(action->Callee); RememberTS1CurrentInteraction(); avatar->ClearTS1InteractionFootprint();
        TS1FlaggedUseTarget=action->IconOwner();
    }
    TS1RetainedCurrentInteraction = {};
    Queue.insert(Queue.begin() + next, action);
    ++ActiveQueueBlock;
    Entity->SetFlag(VMEntityFlags::InteractionCanceled, false);
    if (context) {
        context->PrimitiveState = 1;
        context->StackObject = action->Callee;
        context->StackObjectRawID = action->Callee->ObjectID;
    }
    return VMPrimitiveExitCode::CONTINUE;
}

// DVD 0045a9c5 / 0045e707: Gosub Found Action resolves the selected entry
// afresh and starts its action function. It does not re-run its test function,
// transfer a dynamic-menu parameter or reorder pending player commands.
VMPrimitiveExitCode VMThread::ExecuteTS1SelectedAction(VMStackFrame* context) {
    const auto targetID = context->StackObjectID();
    if (targetID == 0) throw VMSimanticsException("Gosub Found Action: no selected object", context);
    auto target = Context->VM->GetObjectById(targetID);
    if (target == nullptr || target->Dead || target->TreeTable == nullptr) return VMPrimitiveExitCode::GOTO_FALSE;
    const auto index = Entity->GetValue(VMStackObjectVariable::TreeTableEntry);
    const auto found = target->TreeTable->InteractionByIndex.find(uint32_t(int32_t(index)));
    if (found == target->TreeTable->InteractionByIndex.end())
        throw VMSimanticsException("Gosub Found Action: selected interaction is unavailable", context);
    const auto entry = found->second;
    auto tree = target->GetBHAVWithOwner(entry->ActionFunction, Context);
    if (tree == nullptr || tree->bhav == nullptr) return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
    auto action = std::make_shared<VMQueuedAction>();
    action->Callee = action->StackObject = target;
    action->CodeOwner = tree->owner;
    action->ActionRoutine = Context->VM->Assemble(tree->bhav);
    action->Args.assign(4, 0);
    action->InteractionNumber = index;
    action->Priority = int16_t(VMQueuePriority::Autonomous);
    // This invocation came directly from opcode30, not the special enqueue
    // path. A TTAB immediate flag must not change its child-return policy.
    action->Flags = static_cast<TTABFlags>(entry->Flags & ~TTABFlags::RunImmediately);
    action->Flags2 = entry->Flags2;
    if (target->TreeTableStrings) action->Name = target->TreeTableStrings->GetString(index);
    if (!action->ActionRoutine || action->ActionRoutine->Instructions.empty() || !ExecuteAction(action))
        return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
    if (Context->VM->TS1 && !IsCheck) if (auto avatar=dynamic_cast<VMAvatar*>(Entity)) {
        AcquireTS1ObjectUse(action->Callee); RememberTS1CurrentInteraction(); avatar->ClearTS1InteractionFootprint();
        TS1FlaggedUseTarget=action->Callee;
    }
    TS1RetainedCurrentInteraction = {};
    action->UID = ActionUID++;
    Queue.insert(Queue.begin() + (ActiveQueueBlock + 1), action);
    ++ActiveQueueBlock;
    QueueDirty = true;
    return VMPrimitiveExitCode::CONTINUE;
}

// TS1(sims): FreeSO VMThread.TryRunImmediately.
void VMThread::TryRunImmediately() {
    // TSO and existing saved pending records still enter through the queue.
    while (true) {
        int ind = -1;
        for (size_t i = 0; i < Queue.size(); i++) if ((Queue[i]->Flags & TTABFlags::RunImmediately) > 0) { ind = (int)i; break; }
        if ((ind > ActiveQueueBlock || (!(Stack.size() > 0 && Stack.back()->ActionTree) && ind > -1))) {
            //not already running (if no action we are still not running if we're queue[0], so go for it)
            //swap current item with ind.
            auto temp = Queue[ind];
            Queue.erase(Queue.begin() + ind);
            if (CheckAction(temp) != nullptr) {
                Queue.insert(Queue.begin() + (ActiveQueueBlock + 1), temp);
                // FIX(sims): run the "run immediately" tree at its own priority, as ExecuteAction does. FreeSO left the
                // priority of the interrupted (often autonomous/idle) action in person data 'priority', so 'push
                // interaction' with Inherited priority gave the pushes of a user social (Hot Date Talk, Compliment ...:
                // Person A side on the actor, Person B side on the target) priority 1: the target never left its post-
                // greet 'Wait', the actor timed out waiting for Person B and the relationship never changed.
                // EndCurrentInteraction restores the interrupted action's priority afterwards.
                if (auto av = dynamic_cast<VMAvatar*>(Entity)) av->SetPersonData(Model::VMPersonDataVariable::Priority, temp->Priority);
                auto frame = temp->ToStackFrame(Entity);
                frame->SpecialResult = VMSpecialResult::Interaction;
                Push(frame);
                ActiveQueueBlock++; //both the run immediately interaction and the active interaction must be protected.
                break;
            }
        } else {
            break;
        }
    }
}

void VMThread::ResetInteractionState() {
    auto avatar = dynamic_cast<VMAvatar*>(Entity);
    if (avatar != nullptr && !IsCheck) {
        avatar->SetPersonData(VMPersonDataVariable::NonInterruptable, 0);
        avatar->ClearMotiveChanges();
        avatar->SetPersonData(VMPersonDataVariable::Priority, 0);
    }
}

void VMThread::AcquireTS1ObjectUse(VMEntity* target, uint8_t flag) {
    if (!Context || !Context->VM->TS1 || IsCheck || !dynamic_cast<VMAvatar*>(Entity) || !target) return;
    TS1ObjectUses.push_back({target, int32_t(Stack.size()), flag});
    if (flag) TS1FlaggedUseTarget=target;
    auto& count=target->ObjectData.at(size_t(VMStackObjectVariable::UseCount));
    const uint16_t bits=uint16_t(count)+uint16_t(1);
    count=bits<=0x7fff ? int16_t(bits) : int16_t(int32_t(bits)-65536);
}

void VMThread::RememberTS1CurrentInteraction() {
    auto action=ActiveAction();if (!action || !action->Callee) return;
    using FSO::Files::Formats::IFF::Chunks::OBJMInteractionFlags;
    auto& out=TS1LastInteraction;out={};out.UID=action->UID;out.CallerID=Entity->ObjectID;
    out.TargetID=action->Callee->ObjectID;out.Icon=TS1FlaggedUseTarget ? TS1FlaggedUseTarget->ObjectID : 0;
    out.TTAIndex=action->InteractionNumber;
    for (size_t i=0;i<4 && i<action->Args.size();++i) out.Args[i]=action->Args[i];
    out.Priority=action->Priority;out.ActionTreeID=action->ActionRoutine ? int16_t(action->ActionRoutine->ID) : 0;
    if ((action->Flags & TTABFlags::FSOPushHead)>0) out.Flags|=int32_t(OBJMInteractionFlags::PushHeadContinuation);
    if ((action->Flags & TTABFlags::TS1InheritActionName)>0) out.Flags|=int32_t(OBJMInteractionFlags::CarryNameOver);
    if (action->UserQueued) out.Flags|=int32_t(OBJMInteractionFlags::UserInitiated);
    if (action->Cancelled) out.Flags|=int32_t(OBJMInteractionFlags::UserInterrupted);
}

void VMThread::RetireTS1ObjectUse() {
    if (!Context || !Context->VM->TS1 || IsCheck || TS1ObjectUses.empty()) return;
    if (Stack.size() < size_t(TS1ObjectUses.back().StackDepth)) {
        if (Stack.size()+1==size_t(TS1ObjectUses.back().StackDepth)) {
            for (const auto& use : TS1ObjectUses) if (use.Flag) TS1FlaggedUseTarget=use.Target;
        }
        auto target=TS1ObjectUses.back().Target;
        if (target) {
            auto& count=target->ObjectData.at(size_t(VMStackObjectVariable::UseCount));
            const uint16_t bits=uint16_t(count)-uint16_t(1);
            count=bits<=0x7fff ? int16_t(bits) : int16_t(int32_t(bits)-65536);
        }
        TS1ObjectUses.pop_back();
        if (TS1ObjectUses.empty()) {
            if (TS1RetainedCurrentInteraction.IsValid()) {
                TS1LastInteraction = TS1RetainedCurrentInteraction;
                TS1RetainedCurrentInteraction = {};
            } else {
                RememberTS1CurrentInteraction();
            }
            TS1FlaggedUseTarget=nullptr;
            if (auto avatar = dynamic_cast<VMAvatar*>(Entity)) {
                // DVD 0045e769 installs the empty interaction as the outermost
                // object use retires. Its zero priority makes queued actions eligible again.
                avatar->SetPersonData(VMPersonDataVariable::Priority, 0);
                avatar->ClearTS1InteractionFootprint();
            }
        }
    }
}

void VMThread::DetachTS1FrameMotion(VMStackFrame* frame) {
    if (IsCheck || !Context || !Context->VM || !Context->VM->TS1 ||
        !frame || frame->Thread!=this || !frame->TS1MotionToken) return;
    auto* avatar=dynamic_cast<VMAvatar*>(Entity);
    if (!avatar || avatar->Thread.get()!=this || frame->Caller!=avatar) return;
    // The avatar verifies the token before clearing either the shared model
    // or its owner frame, so an obsolete frame cannot detach a newer request.
    avatar->DetachTS1MotionRequest(frame->TS1MotionToken);
}

void VMThread::DetachTS1StackMotion(size_t first) {
    if (IsCheck) return;
    for (size_t i=Stack.size();i>first;--i) {
        auto* frame = Stack[i-1].get();
        if (frame && frame->IsRoutingFrame()) static_cast<VMRoutingFrame*>(frame)->CancelTS1PassageRequest();
        DetachTS1FrameMotion(frame);
    }
}

void VMThread::DiscardTS1ObjectUses() {
    // Reset/interrupt previously discarded the interpreter stack outright.
    // Release counts without inventing additional person-field Reset behavior.
    for (const auto& use : TS1ObjectUses) if (use.Target) {
        auto& count=use.Target->ObjectData.at(size_t(VMStackObjectVariable::UseCount));
        const uint16_t bits=uint16_t(count)-uint16_t(1);
        count=bits<=0x7fff ? int16_t(bits) : int16_t(int32_t(bits)-65536);
    }
    TS1ObjectUses.clear();
    TS1FlaggedUseTarget=nullptr;
    TS1RetainedCurrentInteraction = {};
}

int32_t VMThread::TS1ClassicUseDepth(int32_t nativeDepth) const {
    if (nativeDepth<=0 || size_t(nativeDepth)>Stack.size()) throw std::runtime_error("invalid object use depth");
    const auto& last=Stack[size_t(nativeDepth-1)];
    if (!last || last->IsRoutingFrame() || !last->Routine) throw std::runtime_error("object use ends on a non-authored frame");
    int32_t depth=0;for(int32_t i=0;i<nativeDepth;++i) if(Stack[size_t(i)] && !Stack[size_t(i)]->IsRoutingFrame() && Stack[size_t(i)]->Routine) ++depth;
    return depth;
}

int32_t VMThread::TS1NativeUseDepth(int32_t classicDepth) const {
    if (classicDepth<=0) throw std::runtime_error("invalid classic object use depth");
    int32_t classic=0,native=0;
    for (const auto& frame : Stack) { ++native;if (frame && !frame->IsRoutingFrame() && frame->Routine) ++classic; if (classic==classicDepth) return native; }
    throw std::runtime_error("invalid classic object use depth");
}

void VMThread::UnwindLegacyTS1MoveAside(VMEntity* destination) {
    constexpr uint32_t destinationGuid = 0x000007c4;
    constexpr uint16_t moveAsideTree = 4107;
    if (!destination->Object || destination->Object->GUID != destinationGuid) return;
    for (size_t i = 1; i < Stack.size(); ++i) {
        const auto& frame = Stack[i];
        const auto& parent = Stack[i - 1];
        if (!frame || frame->Callee != destination || frame->Caller != Entity || !frame->CodeOwner ||
            frame->CodeOwner->GUID != destinationGuid || !frame->Routine ||
            frame->Routine->ID != moveAsideTree || frame->SpecialResult != VMSpecialResult::Normal ||
            !parent || !parent->IsRoutingFrame() || parent->Caller != Entity ||
            static_cast<const VMRoutingFrame*>(parent.get())->State != VMRoutingFrameState::SHOOED)
            continue;
        // Older saves can contain a borrowed Destination tree above a route,
        // with no action boundary or registered use for the Destination.
        // The suspended route can retry from the blocked Sim's current tile.
        if (std::any_of(Stack.begin() + i, Stack.end(), [](const auto& child) {
            return !child || child->SpecialResult == VMSpecialResult::Interaction;
        })) return;
        while (Stack.size() > i) {
            DetachTS1FrameMotion(Stack.back().get());
            DropFrames(Stack.size() - 1);
            while (!TS1ObjectUses.empty() && TS1ObjectUses.back().StackDepth > int32_t(Stack.size()))
                RetireTS1ObjectUse();
        }
        return;
    }
}

void VMThread::TS1ObjectUseTargetRemoved(VMEntity* target) {
    if (!target || !Context || !Context->VM->TS1 || IsCheck) return;
    for (size_t i = 0; i < Stack.size(); ++i) {
        auto* frame = Stack[i].get();
        if (!frame->IsRoutingFrame()) continue;
        auto* route = static_cast<VMRoutingFrame*>(frame);
        if (route->HasTS1PassageWait() && i+1 < Stack.size()) {
            auto* child = Stack[i+1].get();
            if (child->Routine && child->Routine->Chunk &&
                child->Routine->Chunk->ChunkLabel == VMRoutingFrame::TS1PassageAskAnimation &&
                child->StackObject == target) {
                child->StackObject = nullptr;
                child->StackObjectRawID = 0;
            }
        }
        route->ForgetTS1PassageObject(target);
    }
    auto clearLast=[&] {
        if (TS1LastInteraction.TargetID==target->ObjectID) TS1LastInteraction={};
        else if (TS1LastInteraction.Icon==target->ObjectID) TS1LastInteraction.Icon=0;
    };
    const auto pending=std::min(Queue.size(),size_t(ActiveQueueBlock+1));
    const auto first=Queue.begin()+pending;
    const auto kept=std::remove_if(first,Queue.end(),[&](const auto& action){
        return action && (action->Callee==target || action->IconOwner()==target);
    });
    if (kept!=Queue.end()) { Queue.erase(kept,Queue.end());QueueDirty=true; }
    bool matched=TS1FlaggedUseTarget==target;
    for (const auto& use : TS1ObjectUses) if (use.Target==target) matched=true;
    if (!matched) {
        UnwindLegacyTS1MoveAside(target);
        clearLast();
        return;
    }
    // The matched native path removes the active interaction and pending
    // actions that reference the deleted target (as callee or icon), then
    // restarts Main at priority zero. Generic Reset() also runs authored Reset3
    // for pets and clears the queue, so perform the interpreter restart here
    // without Reset3 and preserve the unrelated pending suffix. The native
    // pending domain starts after ActiveQueueBlock; nested active prefixes are
    // discarded with the interaction, not reconstructed. The source match
    // establishes selective deletion, Main restart, and priority, but not all
    // surrounding state; auxiliary cleanup follows the existing Reset path.
    std::vector<std::shared_ptr<VMQueuedAction>> retainedPending;
    const auto pendingStart=std::min(Queue.size(),size_t(ActiveQueueBlock+1));
    retainedPending.reserve(Queue.size()-pendingStart);
    for (auto it=Queue.begin()+pendingStart;it!=Queue.end();++it)
        if (*it && (*it)->Callee!=target && (*it)->IconOwner()!=target)
            retainedPending.push_back(*it);
    while (!TS1ObjectUses.empty()) {
        const auto depth=TS1ObjectUses.back().StackDepth;
        if (depth<=0 || size_t(depth)>Stack.size()) { DiscardTS1ObjectUses(); break; }
        while (Stack.size()>=size_t(depth)) {
            DetachTS1StackMotion(Stack.size()-1);DropFrames(Stack.size() - 1);RetireTS1ObjectUse();
        }
    }
    // Unwinding can copy the just-ended current record into LastInteraction.
    clearLast();
    if (auto avatar=dynamic_cast<VMAvatar*>(Entity)) avatar->ClearTS1InteractionFootprint();
    if (Context->VM->TS1) Entity->TS1SetSchedulerDelay(-1);
    DiscardTS1ObjectUses();
    DetachTS1StackMotion();
    DropFrames();
    TS1RouteDefaultsCount = 0;
    TS1RouteDefaultsKnown = Context->VM->TS1;
    Queue=std::move(retainedPending);
    QueueDirty=true;
    ActiveQueueBlock=-1;
    BlockingState=nullptr;
    EODConnection=nullptr;
    Entity->Reseted=false;
    if (auto avatar=dynamic_cast<VMAvatar*>(Entity)) {
        avatar->SetPersonData(Model::VMPersonDataVariable::Priority,0);
    }
    if (!Entity->GhostImage) Entity->ExecuteEntryPoint(1,Context,false);
}

// TS1(sims): FreeSO VMThread.EndCurrentInteraction.
void VMThread::EndCurrentInteraction() {
    QueueDirty = true;
    if (ActiveQueueBlock < 0 || ActiveQueueBlock >= (int)Queue.size()) { ActiveQueueBlock = -1; return; } // C# would throw
    auto interaction = Queue[ActiveQueueBlock];
    //clear "interaction cancelled" since we are leaving the interaction
    if (interaction->Mode != VMQueueMode::ParentIdle) Entity->SetFlag(VMEntityFlags::InteractionCanceled, false);
    if (interaction->Callback != nullptr) interaction->Callback->Run(Entity);
    if (Queue.size() > 0) {
        // the callback may have changed the queue; remove this interaction wherever it is now.
        auto it = std::find(Queue.begin(), Queue.end(), interaction);
        if (it != Queue.end()) Queue.erase(it);
    }
    auto avatar = dynamic_cast<VMAvatar*>(Entity);
    if (avatar != nullptr && !IsCheck && ActiveQueueBlock == 0) {
        //some things are reset when an interaction ends
        //motive deltas reset between interactions
        ResetInteractionState();
    }
    ContinueExecution = true; //continue where the Allow Push idle left off
    ActiveQueueBlock--;
    //update priority with the priority of the interaction we are going back to (or 0)
    if (avatar != nullptr) avatar->SetPersonData(VMPersonDataVariable::Priority, (ActiveQueueBlock > -1) ? Queue[ActiveQueueBlock]->Priority : (int16_t)0);
    EvaluateQueuePriorities();
}

// TS1(sims): FreeSO VMThread.AbortCurrentInteraction.
void VMThread::AbortCurrentInteraction() {
    //go all the way back to the stack frame that Allow Push'd us.
    int ind = -1;
    for (int i = (int)Stack.size() - 1; i >= 0; i--) if (Stack[i]->SpecialResult == VMSpecialResult::Interaction) { ind = i; break; }
    if (ind != -1) {
        while ((int)Stack.size() > ind) {
            DetachTS1StackMotion(Stack.size()-1);DropFrames(Stack.size() - 1);RetireTS1ObjectUse();
        }
        EndCurrentInteraction();
    }
}

void VMThread::Tick() {
    Tick(MAX_LOOP_COUNT, true);
}

void VMThread::Tick(int32_t instructionBudget, bool resetOnError) {
    VM::TS1InterpreterScope running(*Context->VM);
    instructionBudget = std::max<int32_t>(1, std::min(instructionBudget, MAX_LOOP_COUNT));
    auto& machine = *Context->VM;
    const bool ordinary = machine.TS1 && instructionBudget == MAX_LOOP_COUNT &&
        machine.TS1DispatchingThread == this && !IsCheck && !TS1SynchronousCallRunning();
    const bool paced = ordinary && (machine.PortableFinishingSweep ||
        (machine.PortableBudgetActive && !machine.TS1RestrictedDispatch()));
    // Returning here would run the owner's post-visit effects and move the
    // scheduler to the next slot. An atomic visit must finish its BHAV first.
    const bool atomicOwner = paced && machine.PortableAtomicOwners;
    struct RunGuard {
        uint64_t& Instructions;
        bool Ordinary;
        bool Suspended = false;
        ~RunGuard() { if (Ordinary && !Suspended) Instructions = 0; }
    } portableRun{PortableRunInstructions, ordinary};
#ifdef IDE_COMPAT
    if (ThreadBreak == VMThreadBreakMode::Pause) return;
    else if (ThreadBreak == VMThreadBreakMode::Immediate) {
        Breakpoint(Stack.empty() ? nullptr : Stack.back().get()); return;
    }
    if (RoutineDirty) {
        for (auto& frame : Stack)
            if (frame->Routine->Chunk->RuntimeVer != frame->Routine->RuntimeVer) frame->Routine = Context->VM->Assemble(frame->Routine->Chunk);
        RoutineDirty = false;
    }
#endif

    if (BlockingState != nullptr) BlockingState->WaitTime++;
    if (DialogCooldown > 0) DialogCooldown--;

    try {
        if (!Entity->Dead) {
            if (QueueDirty) {
                EvaluateQueuePriorities();
                TryRunImmediately();
                QueueDirty = false;
            }
            if (Stack.size() == 0) {
                if (IsCheck) return; //running out of execution means check trees have ended.
                Entity->ExecuteEntryPoint(1, Context, false);
                if (Stack.size() == 0) return;
            }
            if ((!Stack.back()->ActionTree) || (Queue.size() > 0 && (Queue[0] != nullptr && Queue[0]->Callee != nullptr && !Queue[0]->Callee->Dead))) //main or our target is not dead
            {
#ifdef IDE_COMPAT
                if (ThreadBreak == VMThreadBreakMode::ReturnTrue) {
                    auto bf = Stack[BreakFrame].get();
                    HandleResult(bf, &bf->GetCurrentInstruction(), VMPrimitiveExitCode::RETURN_TRUE);
                    Breakpoint(Stack.empty() ? nullptr : Stack.back().get());
                    return;
                }
                if (ThreadBreak == VMThreadBreakMode::ReturnFalse) {
                    auto bf = Stack[BreakFrame].get();
                    HandleResult(bf, &bf->GetCurrentInstruction(), VMPrimitiveExitCode::RETURN_TRUE);
                    Breakpoint(Stack.empty() ? nullptr : Stack.back().get());
                    return;
                }
#endif
                ContinueExecution = true;
                while (ContinueExecution) {
                    // TS1(sims): a check tree that never ends (e.g. the Vacation picnic basket's 'Clean up Picnic
                    // Basket TEST' walking the parts of a Polar Bear basket, which has no "B" part, forever) answers
                    // false instead of resetting the Sim that asked (the Vacation maid / desk clerk reset every tick).
                    if (IsCheck && Context->VM->TS1 && TicksThisFrame > MAX_CHECK_LOOP_COUNT) {
                        DropFrames();
                        LastStackExitCode = VMPrimitiveExitCode::RETURN_FALSE;
                        return;
                    }
                    if (atomicOwner && TicksThisFrame == MAX_LOOP_COUNT) {
                        // Keep the portable runaway guard for large neighborhoods.
                        instructionBudget = static_cast<int32_t>(std::min<uint64_t>(
                            machine.PortableInstructionLimit(), std::numeric_limits<int32_t>::max()));
                    }
                    if (paced && !atomicOwner) {
                        constexpr int32_t instructionsPerVisit = 20000;
                        const bool instructionLimit = TicksThisFrame >= instructionsPerVisit;
                        const bool deadline = (TicksThisFrame % 16 == 0) && machine.PortableDeadlineReached();
                        if (instructionLimit || deadline) {
                            PortableRunInstructions += uint64_t(TicksThisFrame);
                            if (PortableRunInstructions >= machine.PortableInstructionLimit())
                                throw std::runtime_error("Portable thread exceeded the neighborhood iteration limit");
                            // The current stack and instruction pointer already describe
                            // the next instruction. Only ordinary scheduler visits yield;
                            // checks and synchronous factory/load calls remain atomic.
                            if (instructionLimit) ++machine.PortablePacing.InstructionSlices;
                            else ++machine.PortablePacing.TimeSlices;
                            portableRun.Suspended = true;
                            return;
                        }
                    }
                    if (TicksThisFrame++ > instructionBudget) throw std::runtime_error("Thread entered infinite loop! ( >" + std::to_string(instructionBudget) + " primitives)");

                    if (Entity->GetBadObjects())
                        Entity->Delete(true, Context);

                    ContinueExecution = false;
#if defined(ODH_VITA_FAST_VM_DISPATCH) && (defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)))
                    if (IsCheck && PortablePersonCheck && !Stack.empty() && Stack.back()) {
                        const auto& frame = *Stack.back();
                        const auto* routine = frame.Routine;
                        // Skip dispatch for instructions with no supported entry.
                        // The fast paths still validate the complete bytecode.
                        if (routine && (frame.InstructionPointer == 0 ||
                            (frame.InstructionPointer == 3 && routine->ID == 365)) &&
                            (routine->ID == 321 || routine->ID == 355 || routine->ID == 365 ||
                             routine->ID == 0x2055 || routine->ID == 0x21a9 ||
                             (PortableChoicePredicates && routine->ID == 0x2190)) &&
                            TryPortablePersonCheck()) continue;
                    }
#else
                    if (IsCheck && PortablePersonCheck && TryPortablePersonCheck()) continue;
#endif
#if defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
                    if (atomicOwner && PortablePersonCheck && TryPortableObjectTypeWalk(instructionBudget))
                        continue;
#endif
#if defined(ODH_VITA_FAST_VM_DISPATCH) && (defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)))
                    // Tick already owns the interpreter scope. Ordinary check
                    // frames use the same instruction dispatch as NextInstruction.
                    if (IsCheck && machine.TS1 && CanPrepareChoices(machine) && !Stack.empty() &&
                        Stack.back() && !Stack.back()->IsRoutingFrame()) {
                        // Validated fast instructions finish synchronously and do not
                        // touch their frame after advancing or popping it. Pin the
                        // frame before general handlers that can replace the stack.
                        auto* currentFrame = Stack.back().get();
                        const bool borrowed = FSO::Common::TS1TickPolicy::ChoiceStack &&
                            machine.ActiveChoiceLookup && PortableDirectChecks;
                        std::shared_ptr<VMStackFrame> pin;
                        if (!borrowed) pin = Stack.back();
                        if (PortableDirectChecks && instructionBudget == MAX_LOOP_COUNT) {
                            const auto id = currentFrame->GetCurrentInstruction().Opcode;
                            if (FSO::Common::TS1TickPolicy::SocialBlock &&
                                (id == 8230 || id == 8591 || id == 8618 || id == 8473 ||
                                 (FSO::Common::TS1TickPolicy::SocialCalls && id >= 8192 &&
                                  currentFrame->Routine->ID >= 8192)) &&
                                TrySocialBlock(*currentFrame, id)) continue;
                            if (id == 2 && FSO::Common::TS1TickPolicy::ChoiceWords &&
                                machine.ActiveChoiceLookup && TryChoiceWords(*currentFrame))
                                continue;
                            if (id == 31 && FSO::Common::TS1TickPolicy::PersonIdWalk &&
                                TryPersonIdWalk(*currentFrame))
                                continue;
                            if (id == 31 && FSO::Common::TS1TickPolicy::PersonFlagWalk &&
                                machine.ActiveChoiceLookup && TryPersonFlagWalk(*currentFrame))
                                continue;
                            if ((id == 355 || id == 365 || id == 424 ||
                                 (id == 321 && FSO::Common::TS1TickPolicy::SocialChecks)) &&
                                TryPortableChoiceCall(*currentFrame, id))
                                continue;
                        }
                        if (borrowed) pin = Stack.back();
                        ExecuteInstruction(pin.get());
                        continue;
                    }
#endif
                    NextInstruction();
                }
            } else //interaction owner is dead, rip
            {
                Entity->Reset(Context);
                Entity->Reseted = true;
            }
        }
    } catch (const Primitives::VMTS1Breakpoint&) {
        if (!resetOnError) throw;
        if (IsCheck) {
            DropFrames();
            LastStackExitCode = VMPrimitiveExitCode::RETURN_FALSE;
            return;
        }

        // The manager handles faults after the running interpreter has unwound.
        // Checks and factory/initializer calls keep their own recovery boundary.
        if (Context->VM->TS1DispatchingThread == this && !TS1SynchronousCallRunning()) {
            Entity->TS1SchedulerState |= VM::TS1BreakpointPending;
            return;
        }

        RecoverTS1Breakpoint(false);
    } catch (std::exception& e) {
        if (!resetOnError) throw; // isolated caller owns recovery; never start a gameplay reset
        if (Stack.size() == 0) return; //???
        auto context = Stack[Stack.size() - 1]; //shared_ptr keeps the frame alive through the resets below
        if (Context->VM->OnSimanticsException) Context->VM->OnSimanticsException(Entity, context->Callee, e.what()); // ADDED(sims)
        bool Delete = ((dynamic_cast<VMGameObject*>(Entity) != nullptr) && (DialogCooldown > 30 * 20 - 10));
        if (DialogCooldown == 0) {
            VMSimanticsException simExcept(e.what(), context.get());
            std::string exceptionStr = "A SimAntics Exception has occurred, and has been suppressed: \r\n\r\n" + simExcept.ToString() + "\r\n\r\nThe object will be reset. Please report this!";
            VMDialogInfo info;
            info.Caller = nullptr;
            info.Icon = context->Callee;
            info.Message = exceptionStr;
            info.Title = "SimAntics Exception!";
            Context->VM->SignalDialog(info);
            DialogCooldown = 30 * 20;
        }

        if (!IsCheck) {
            if (context->Callee != nullptr) context->Callee->Reset(context->VM()->Context);
            if (context->Caller != nullptr) context->Caller->Reset(context->VM()->Context);

            if (Delete) Entity->Delete(true, context->VM()->Context);
        } else {
            DropFrames(); // TS1(sims): FreeSO — an exception in a check tree fails the check, it does not reset anything
        }
    }
}

void VMThread::RecoverTS1Breakpoint(bool scheduled) {
    using FSO::LotView::Model::LotTilePos;
    const auto* group = Entity->MultitileGroup;
    // Init can change group membership while publishing objects.
    const auto parts = group ? group->Objects : std::vector<VMEntity*>{Entity};
    const auto* definition = Entity->Object ? Entity->Object->OBJ : nullptr;
    const bool immediate = scheduled && parts.size() == 1 && definition && definition->MasterID == 0;
    const auto canReinitialize = [immediate](const VMEntity* part) {
        return part && !part->Dead && !part->GhostImage && part->Thread &&
            !part->Thread->TS1SynchronousCallRunning() && dynamic_cast<const VMGameObject*>(part) &&
            part->EntryPoints[3].ActionFunction == 0 &&
            (immediate || (part->Position() == LotTilePos::OUT_OF_WORLD && !part->Container));
    };
    if (parts.empty() || !std::all_of(parts.begin(), parts.end(), canReinitialize)) {
        Entity->Reset(Context);
        return;
    }

    // DVD 4320db preserves a simple object's physical placement while
    // reinitializing it and running the first Main visit out of the world.
    VMTS1PhysicalPlacement placement;
    VMEntity* support = nullptr;
    const auto direction = Entity->Direction();
    if (immediate) {
        placement = Context->TS1ResolvePhysicalPlacement(Entity, true);
        support = Context->VM->GetObjectById(placement.ParentID);
        if (placement.Valid || placement.ParentID) Entity->UnplaceTS1(Context);
        if (Entity->Dead) return;
    }

    // DVD 431c90/4231a8 prepare each part's clean state and Main before Init.
    for (auto* part : parts) {
        for (size_t i = 0; i < part->AttributeData().size(); ++i)
            part->SetAttribute(int32_t(i), 0);
        auto& thread = *part->Thread;
        thread.TempRegisters.fill(0);
        thread.TempXL.fill(0);
        thread.DetachTS1StackMotion();
        thread.DropFrames();
        thread.TS1CallWords.reset();
        thread.TS1CallBase = 0;
        part->Reset(Context);
    }
    for (auto* part : parts) {
        if (part->Dead || part->MultitileGroup != group) continue;
        try {
            part->RunTS1InitEntry(Context, false);
            if (immediate && !part->Dead) part->Thread->RunTS1FreshTick();
        } catch (const Primitives::VMTS1Breakpoint&) {
            // Init aborted. Its prepared Main can still run next visit.
        } catch (const std::exception& error) {
            if (Context->VM->OnSimanticsException)
                Context->VM->OnSimanticsException(part, part, error.what());
        }
        if (part->Dead) continue;
        if (immediate) part->TS1SetSchedulerDelay(-1);
        part->TS1PublishSimIndependent();
        if (placement.Valid && (!placement.ParentID ||
            (support && !support->Dead && Context->VM->GetObjectById(placement.ParentID) == support))) {
            Context->TS1PreflightPhysicalPlacement(part, placement);
            part->PrePositionChange(Context);
            part->SetIndivPosition(placement.Position, direction, Context, {});
            Context->TS1CommitPhysicalPlacement(part, placement);
            part->PositionChange(Context, false);
        }
    }
}

// TS1(sims): FreeSO VMThread.EvaluateQueuePriorities — compares against the running interaction's person data
// Priority, and only for the items after the active queue block.
void VMThread::EvaluateQueuePriorities() {
    if (ActiveQueueBlock == -1 || ActiveQueueBlock >= (int)Queue.size()) return;
    if (Context->VM->TS1 && dynamic_cast<VMAvatar*>(Entity)) {
        // The red X is record flag256, set by cancellation, not by a higher
        // pending priority. Keep the existing routing adapter notified without
        // conflating its flag with the original saved cancellation state.
        for (int i = ActiveQueueBlock + 1; i < int(Queue.size()); ) {
            if (!Queue[i]->Callee || Queue[i]->Callee->Dead) Queue.erase(Queue.begin() + i);
            else ++i;
        }
        Entity->SetFlag(VMEntityFlags::InteractionCanceled, TS1ShouldNotifyIdle());
        return;
    }
    auto active = Queue[ActiveQueueBlock];
    auto avatar = dynamic_cast<VMAvatar*>(Entity);
    int32_t CurrentPriority = (avatar == nullptr) ? active->Priority : (int32_t)avatar->GetPersonData(VMPersonDataVariable::Priority);
    if (CurrentPriority == (int32_t)VMQueuePriority::Autonomous) CurrentPriority -= 1; // allow other auto actions to interrupt us

    // HACK: TS1 pushes a "Cancel Interaction" action onto the tree to interrupt itself, as well as setting current interaction to prio 0.
    // We're simulating that by notifiying idle if priority hits 0. (implied cancel interaction queued)
    // Make sure this interaction is not *meant* to be priority 0, like tso's idle.
    active->Cancelled = active->Priority != 0 && CurrentPriority == 0;
    for (int i = ActiveQueueBlock + 1; i < (int)Queue.size(); i++) {
        if (Queue[i]->Callee == nullptr || Queue[i]->Callee->Dead) {
            Queue.erase(Queue.begin() + i); i--; //remove interactions to dead objects (not within active queue block)
            continue;
        }
        if ((int32_t)Queue[i]->Priority > CurrentPriority) {
            active->Cancelled = true;
            Entity->SetFlag(VMEntityFlags::InteractionCanceled, true);
        }
    }
}

// Global 355 walks the person registry to test membership. The ordinary
// Set To Next operation restarts its search for the cursor on each iteration.
// Only collapse this exact instruction graph, and keep the interpreter's
// logical instruction count and frame contents for the caller.
#if defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
bool VMThread::TryPortableObjectTypeWalk(int32_t instructionBudget) {
    // Only an atomic visit may skip the dispatch between a failed type
    // test and the next search. The last object survives exhaustion.
    if (TicksThisFrame > MAX_CHECK_LOOP_COUNT || Stack.empty() || !Stack.back()) return false;
    // Most instructions are not searches. Borrow the frame until a walk
    // is committed, before HandleResult can pop it from the stack.
    auto& frame = *Stack.back();
    if (!frame.Routine || frame.InstructionPointer >= frame.Routine->Instructions.size()) return false;
    auto& code = frame.Routine->Instructions;
    auto& scan = code[frame.InstructionPointer];
    if (scan.Opcode != 31 || frame.IsRoutingFrame() || frame.PrimitiveState ||
        frame.TS1LegacyReach || frame.SpecialResult != VMSpecialResult::Normal) return false;
    if (scan.Breakpoint || !scan.Operand ||
        scan.TruePointer >= 253 || scan.TruePointer >= code.size() ||
        scan.FalsePointer == 253) return false;

    auto& machine = *Context->VM;
    if (FSO::Common::TS1TickPolicy::PersonIdWalk && TryPersonIdWalk(frame)) return true;
    if (!machine.TS1ObjectManagerOrderKnown || machine.OnTraceInstruction ||
        machine.OnTraceFrameReturn || ThreadBreak != VMThreadBreakMode::Active ||
        Entity->GetBadObjects() || !Context->Primitives[31] || !Context->Primitives[32])
        return false;
#if defined(__vita__)
    if (FSO::Common::VitaLotTrace::Enabled) return false;
#endif
    auto& test = code[scan.TruePointer];
    if (test.Opcode != 32 || test.Breakpoint || !test.Operand ||
        test.FalsePointer != frame.InstructionPointer || test.TruePointer == 253)
        return false;
    const auto& search = *static_cast<const Primitives::VMSetToNextOperand*>(scan.Operand.get());
    const auto& type = *static_cast<const Primitives::VMTestObjectTypeOperand*>(test.Operand.get());
    if (search.SearchType() != Primitives::VMSetToNextSearchType::Object ||
        search.TargetOwner != Scopes::VMVariableScope::StackObjectID ||
        search.TargetData != 0 || type.IdOwner != search.TargetOwner || type.IdData != 0)
        return false;

    const auto& order = machine.TS1ObjectManagerOrder;
    auto next = order.begin();
    const auto id = frame.StackObjectID();
    if (id != 0) {
        auto* cursor = machine.GetObjectById(id);
        if (!cursor) return false;
        next = std::find(next, order.end(), cursor);
        if (next == order.end()) return false;
        ++next;
    }

    VMEntity* last = nullptr;
    bool matched = false;
    int32_t extra = 0;
    for (; next != order.end(); ++next) {
        auto* candidate = *next;
        if (!candidate || !candidate->Object) return false;
        if (candidate->Dead) continue;
        if (machine.GetObjectById(candidate->ObjectID) != candidate) return false;
        if (candidate->Object->GUID == type.GUID ||
            (candidate->MasterDefinition && candidate->MasterDefinition->GUID == type.GUID)) {
            last = candidate;
            matched = true;
            ++extra;
            break;
        }
        last = candidate;
        extra += 2;
        if (extra > instructionBudget - TicksThisFrame) return false;
    }
    // The dispatch loop already charged the first search. Commit only if
    // the full walk fits, leaving the original cursor untouched on fallback.
    if (!last || extra > instructionBudget - TicksThisFrame) return false;
    const auto current = Stack.back();
    TicksThisFrame += extra;
    frame.StackObject = last;
    frame.StackObjectRawID = last->ObjectID;
    HandleResult(current.get(), matched ? &test : &scan,
                 matched ? VMPrimitiveExitCode::GOTO_TRUE : VMPrimitiveExitCode::GOTO_FALSE);
    return true;
}
#endif

namespace {
bool PersonWalkShape(const VMRoutine* routine) {
    using Op = Primitives::VMExpressionOperator;
    using Scope = Scopes::VMVariableScope;
    const auto& code = routine->Instructions;
    if (code.size() != 5) return false;
    const auto matches = [&](size_t pc, Op type, Scope lhs, Scope rhs, int yes, int no) {
        const auto& ins = code[pc];
        if (ins.Opcode != 2 || !ins.Operand || ins.Breakpoint ||
            ins.TruePointer != yes || ins.FalsePointer != no) return false;
        const auto& expr = static_cast<const Primitives::VMExpressionOperand&>(*ins.Operand);
        return expr.Operator == type && expr.LhsOwner == lhs && expr.RhsOwner == rhs &&
               expr.LhsData == 0 && expr.RhsData == 0;
    };
    if (!matches(0, Op::LessThanOrEqualTo, Scope::StackObjectID, Scope::Literal, 255, 1) ||
        !matches(1, Op::Assign, Scope::Local, Scope::StackObjectID, 2, 253) ||
        !matches(2, Op::Assign, Scope::StackObjectID, Scope::Literal, 3, 253) ||
        !matches(4, Op::Equals, Scope::Local, Scope::StackObjectID, 254, 3)) return false;

    const auto& scan = code[3];
    if (scan.Opcode != 31 || !scan.Operand || scan.Breakpoint ||
        scan.TruePointer != 4 || scan.FalsePointer != 255) return false;
    const auto& walk = static_cast<const Primitives::VMSetToNextOperand&>(*scan.Operand);
    return walk.SearchType() == Primitives::VMSetToNextSearchType::Person &&
        walk.TargetOwner == Scope::StackObjectID && walk.TargetData == 0;
}

bool ScanPeople(VMContext& context, int16_t wanted, int32_t limit, int32_t& remaining, bool& found) {
    if (wanted <= 0) return false;

    // Tick already charged the first instruction. Each visited person costs
    // one Set To Next and one comparison. Exhaustion costs one final search.
    remaining = 2;
    found = false;
    for (const auto* person : context.SetToNextCache->TS1Persons) {
        if (person->Dead) continue;
        remaining += 2;
        if (remaining > limit) return false;
        if (person->ObjectID == wanted) {
            found = true;
            break;
        }
    }
    if (!found) ++remaining;
    if (remaining > limit) return false;

    return true;
}

bool PersonWalk(VMContext& context, const VMRoutine* routine, int16_t wanted,
                int32_t limit, int32_t& remaining, bool& found) {
    return PersonWalkShape(routine) && ScanPeople(context, wanted, limit, remaining, found);
}
}
#if defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
namespace {
using ChoiceOp = Primitives::VMExpressionOperator;
using ChoiceScope = Scopes::VMVariableScope;
struct ExpressionPattern {
    const std::vector<VMInstruction>& code;
    bool operator()(size_t pc, ChoiceOp op, ChoiceScope lhs, int l, ChoiceScope rhs, int r,
                    int yes, int no) const {
        const auto& ins = code[pc];
        if (ins.Opcode != 2 || !ins.Operand || ins.Breakpoint || ins.TruePointer != yes || ins.FalsePointer != no)
            return false;
        const auto& arg = *static_cast<const Primitives::VMExpressionOperand*>(ins.Operand.get());
        return arg.Operator == op && arg.LhsOwner == lhs && arg.LhsData == l &&
               arg.RhsOwner == rhs && arg.RhsData == r;
    }
};

bool ResidentialTest(const VMRoutine& routine) {
    using Op = Primitives::VMExpressionOperator;
    using Scope = Scopes::VMVariableScope;
    const auto& code = routine.Instructions;
    if (routine.ID != 321 || code.size() != 6 || routine.Arguments || routine.Locals != 1)
        return false;
    const auto& zone = code[2];
    const ExpressionPattern matches{code};
    return zone.Opcode == 1 && zone.Operand && !zone.Breakpoint && zone.TruePointer == 3 &&
           zone.FalsePointer == 253 &&
           int(static_cast<const Primitives::VMGenericTSOCallOperand&>(*zone.Operand).Call) == 28 &&
           matches(0, Op::Assign, Scope::Local, 0, Scope::Temps, 0, 1, 253) &&
           matches(1, Op::Assign, Scope::Temps, 0, Scope::Global, 10, 2, 253) &&
           matches(3, Op::Equals, Scope::Temps, 0, Scope::Literal, 0, 4, 5) &&
           matches(4, Op::Assign, Scope::Temps, 0, Scope::Local, 0, 254, 253) &&
           matches(5, Op::Assign, Scope::Temps, 0, Scope::Local, 0, 255, 253);
}

bool AgeTest(const VMRoutine* routine) {
    using Op = Primitives::VMExpressionOperator;
    using Scope = Scopes::VMVariableScope;
    const auto& code = routine->Instructions;
    const ExpressionPattern matches{code};
    return routine->ID == 365 && code.size() == 5 && routine->Arguments == 0 && routine->Locals == 0 &&
        matches(0, Op::Equals, Scope::MyPersonData, 58, Scope::Literal, 0, 255, 1) &&
        matches(1, Op::LessThan, Scope::MyPersonData, 58, Scope::Literal, 18, 254, 4) &&
        matches(2, Op::LessThan, Scope::StackObjectPersonData, 58, Scope::Literal, 18, 254, 255) &&
        matches(3, Op::Equals, Scope::StackObjectPersonData, 58, Scope::Literal, 0, 255, 2) &&
        code[4].Opcode == 355 && code[4].Operand && !code[4].Breakpoint &&
        code[4].TruePointer == 3 && code[4].FalsePointer == 255;
}

bool ZoneTest(const VMRoutine* routine) {
    using Op = Primitives::VMExpressionOperator;
    using Scope = Scopes::VMVariableScope;
    const auto& code = routine->Instructions;
    const ExpressionPattern matches{code};
    return code.size() == 2 && !routine->Arguments && !routine->Locals &&
        matches(0, Op::GreaterThanOrEqualTo, Scope::Global, 10, Scope::Literal, 40, 1, 255) &&
        matches(1, Op::LessThanOrEqualTo, Scope::Global, 10, Scope::Literal, 49, 254, 255);
}
}

// Only for the standard atomic TS1 check runner. Validate all paths before
// writing the original call words. Locals can outlive the call that wrote them.
// Social checks often run a sequence of word operations before calling
// another tree. Only frame-local storage can be written here. Never reuse a
// decision or skip script calls, random draws, or changes to advertisements.
bool VMThread::TryChoiceWords(VMStackFrame& frame, uint8_t* branch) {
    if (ThreadBreak != VMThreadBreakMode::Active || TS1SynchronousActive ||
        TS1NamedCheckActive || frame.PrimitiveState || frame.TS1LegacyReach ||
        !Context->Primitives[2]) return false;
#if defined(__vita__)
    if (FSO::Common::VitaLotTrace::Enabled || FSO::Common::VitaVmMetadataTrace::Enabled) return false;
#endif
    auto* handler = Context->Primitives[2]->GetHandler();
    if (!handler || typeid(*handler) != typeid(Primitives::VMExpression)) return false;
    using Scope = Scopes::VMVariableScope;
    using Op = Primitives::VMExpressionOperator;
    auto word = [&](Scope scope, uint16_t field) -> int16_t* {
        if (scope == Scope::Local && field < frame.Locals.size()) return &frame.Locals[field];
        if (scope == Scope::Temps && field < TempRegisters.size()) return &TempRegisters[field];
        if (scope == Scope::Parameters && field < frame.Args.size()) return &frame.Args[field];
        return nullptr;
    };
    auto read = [&](Scope scope, int16_t field, int& value) {
        if (scope == Scope::Literal) value = field;
        else if (scope == Scope::StackObjectID) value = frame.StackObjectID();
        else if (scope == Scope::Global && uint16_t(field) < Context->VM->GlobalState.size())
            value = Context->VM->GetGlobalValue(uint16_t(field));
        else if (scope == Scope::MyObject && field == int16_t(VMStackObjectVariable::ObjectId) &&
                 frame.Caller && (branch || FSO::Common::TS1TickPolicy::ChoiceZones))
            value = frame.Caller->GetValue(VMStackObjectVariable::ObjectId);
        else if (scope == Scope::MyPersonData || scope == Scope::StackObjectPersonData) {
            auto* sim = ScriptPerson(scope == Scope::MyPersonData ? frame.Caller : frame.StackObject);
            if (!sim || uint16_t(field) > 100) return false;
            value = sim->GetPersonData(VMPersonDataVariable(field));
        } else if (branch && (scope == Scope::Tuning || scope == Scope::MyMotives ||
                             scope == Scope::StackObjectMotives ||
                             ((scope == Scope::MyObject || scope == Scope::StackObject) &&
                              (field == 34 || field == int16_t(VMStackObjectVariable::Room))) ||
                             (scope == Scope::StackObjectAttributes && field == 0 && frame.StackObject) ||
                             (scope == Scope::StackObjectSlot && field == 0 && frame.StackObject))) {
            value = Utils::VMMemory::GetVariable(&frame, scope, field);
        } else if (auto* p = word(scope, field)) value = *p;
        else return false;
        return true;
    };
    // Tick already charged the first instruction. On fallback, leave the
    // first unhandled instruction charged and positioned for ExecuteInstruction.
    for (;;) {
        auto& ins = frame.GetCurrentInstruction();
        if (ins.Opcode != 2 || ins.Breakpoint || !ins.Operand) return false;
        const auto& a = static_cast<const Primitives::VMExpressionOperand&>(*ins.Operand);
        if (branch && (ins.TruePointer == 253 || (ins.FalsePointer == 253 && a.Operator != Op::Assign))) return false;
        if (branch && a.LhsOwner == Scope::MyObject && a.LhsData == int16_t(VMStackObjectVariable::Room) &&
            (a.RhsOwner != Scope::Literal || a.RhsData == 1024)) return false;
        int lhs = 0, rhs;
        if (a.Operator != Op::Assign && !read(a.LhsOwner, a.LhsData, lhs)) return false;
        if (!read(a.RhsOwner, a.RhsData, rhs)) return false;
        bool pass;
        switch (a.Operator) {
        case Op::Equals: pass = lhs == rhs; break;
        case Op::NotEqualTo: pass = lhs != rhs; break;
        case Op::LessThan: pass = lhs < rhs; break;
        case Op::GreaterThan: pass = lhs > rhs; break;
        case Op::LessThanOrEqualTo: pass = lhs <= rhs; break;
        case Op::GreaterThanOrEqualTo: pass = lhs >= rhs; break;
        case Op::IsFlagSet:
            if (rhs < 1 || rhs > 16) return false;
            pass = (lhs & (1 << (rhs - 1))) != 0;
            break;
        case Op::Assign:
        case Op::MinusEquals: {
            auto* dst = word(a.LhsOwner, a.LhsData);
            if (!dst) return false;
            *dst = SignedWord(uint16_t(a.Operator == Op::Assign ? rhs : lhs - rhs));
            pass = true;
            break;
        }
        default: return false;
        }
        const auto next = pass ? ins.TruePointer : ins.FalsePointer;
        auto& code = frame.Routine->Instructions;
        if (next >= 253 || next >= code.size() || code[next].Breakpoint ||
            code[next].Opcode != 2 || TicksThisFrame >= MAX_CHECK_LOOP_COUNT) {
            if (branch) *branch = next;
            else HandleResult(&frame, &ins, pass ? VMPrimitiveExitCode::GOTO_TRUE : VMPrimitiveExitCode::GOTO_FALSE);
            return true;
        }
        frame.InstructionPointer = next;
        ++TicksThisFrame;
    }
}

// In an atomic visit or synchronous check, a pure ID comparison can
// consume the registration list once. No decision survives the call.
bool VMThread::TryPersonIdWalk(VMStackFrame& frame) {
    using Scope = Scopes::VMVariableScope;
    auto& machine = *Context->VM;
    if (!Context->SetToNextCache || frame.StackObjectID() != 0 || frame.PrimitiveState ||
        frame.TS1LegacyReach || frame.SpecialResult != VMSpecialResult::Normal ||
        ThreadBreak != VMThreadBreakMode::Active || TS1SynchronousActive || TS1NamedCheckActive ||
        machine.OnTraceInstruction || machine.OnTraceFrameReturn || Entity->GetBadObjects() ||
        TicksThisFrame > MAX_CHECK_LOOP_COUNT || !Context->Primitives[2] || !Context->Primitives[31])
        return false;
#if defined(__vita__)
    if (FSO::Common::VitaLotTrace::Enabled || FSO::Common::VitaVmMetadataTrace::Enabled) return false;
#endif
    auto& scan = frame.GetCurrentInstruction();
    auto& code = frame.Routine->Instructions;
    if (scan.Breakpoint || !scan.Operand || scan.TruePointer >= 253 ||
        scan.TruePointer >= code.size() || scan.FalsePointer == 253) return false;
    auto& test = code[scan.TruePointer];
    if (test.Opcode != 2 || test.Breakpoint || !test.Operand || test.TruePointer == 253 ||
        test.FalsePointer != frame.InstructionPointer || test.FalsePointer >= 253) return false;
    const auto& cursor = static_cast<const Primitives::VMSetToNextOperand&>(*scan.Operand);
    const auto& cmp = static_cast<const Primitives::VMExpressionOperand&>(*test.Operand);
    if (cursor.SearchType() != Primitives::VMSetToNextSearchType::Person ||
        cursor.TargetOwner != Scope::StackObjectID || cursor.TargetData != 0 ||
        cmp.Operator != Primitives::VMExpressionOperator::Equals ||
        cmp.LhsOwner != Scope::StackObjectID || cmp.LhsData != 0) return false;
    const auto index = uint16_t(cmp.RhsData);
    int16_t wanted;
    if (cmp.RhsOwner == Scope::Local && index < frame.Locals.size()) wanted = frame.Locals[index];
    else if (cmp.RhsOwner == Scope::Parameters && index < frame.Args.size()) wanted = frame.Args[index];
    else return false;
    auto* expression = Context->Primitives[2]->GetHandler();
    auto* search = Context->Primitives[31]->GetHandler();
    if (!expression || !search || typeid(*expression) != typeid(Primitives::VMExpression) ||
        typeid(*search) != typeid(Primitives::VMSetToNext)) return false;

    // Tick charged the first search. A hit omits the final failed search.
    // Fall back without writes if the check could cross a budget boundary.
    int extra = 0;
    VMEntity* match = nullptr;
    for (auto* person : Context->SetToNextCache->TS1Persons) {
        if (!person || person->ObjectID <= 0) return false;
        if (person->Dead) continue;
        extra += 2;
        if (extra > MAX_CHECK_LOOP_COUNT - TicksThisFrame) return false;
        if (person->ObjectID == wanted) {
            if (machine.GetObjectById(wanted) != person) return false;
            match = person;
            --extra;
            break;
        }
    }
    TicksThisFrame += extra;
    frame.StackObject = match;
    frame.StackObjectRawID = match ? wanted : 0;
    if (match) frame.InstructionPointer = scan.TruePointer;
    HandleResult(&frame, match ? &test : &scan,
        match ? VMPrimitiveExitCode::GOTO_TRUE : VMPrimitiveExitCode::GOTO_FALSE);
    return true;
}

// TS1 "set to next person" followed by a live flag test that loops
// on a miss. Success and exhaustion resume the original script. Restarting
// the registration search for each rejected Sim would be quadratic.
bool VMThread::TryPersonFlagWalk(VMStackFrame& frame) {
    if (!Context->SetToNextCache || frame.StackObjectID() != 0 ||
        frame.PrimitiveState || frame.TS1LegacyReach || ThreadBreak != VMThreadBreakMode::Active ||
        TS1SynchronousActive || TS1NamedCheckActive) return false;
#if defined(__vita__)
    if (FSO::Common::VitaLotTrace::Enabled || FSO::Common::VitaVmMetadataTrace::Enabled) return false;
#endif
    auto& scan = frame.GetCurrentInstruction();
    const auto& code = frame.Routine->Instructions;
    if (scan.Breakpoint || !scan.Operand || scan.TruePointer >= 253 ||
        scan.TruePointer >= code.size()) return false;
    const auto& test = code[scan.TruePointer];
    if (test.Opcode != 2 || test.Breakpoint || !test.Operand ||
        test.FalsePointer != frame.InstructionPointer || test.FalsePointer >= 253) return false;
    using Scope = Scopes::VMVariableScope;
    const auto& cursor = static_cast<const Primitives::VMSetToNextOperand&>(*scan.Operand);
    const auto& predicate = static_cast<const Primitives::VMExpressionOperand&>(*test.Operand);
    if (cursor.SearchType() != Primitives::VMSetToNextSearchType::Person ||
        cursor.TargetOwner != Scope::StackObjectID || cursor.TargetData != 0 ||
        predicate.Operator != Primitives::VMExpressionOperator::IsFlagSet ||
        predicate.LhsOwner != Scope::StackObjectPersonData || predicate.LhsData != int16_t(VMPersonDataVariable::Gender) ||
        predicate.RhsOwner != Scope::Literal || predicate.RhsData < 1 || predicate.RhsData > 16 ||
        !Context->Primitives[2] || !Context->Primitives[31]) return false;
    auto* expression = Context->Primitives[2]->GetHandler();
    auto* search = Context->Primitives[31]->GetHandler();
    if (!expression || !search || typeid(*expression) != typeid(Primitives::VMExpression) ||
        typeid(*search) != typeid(Primitives::VMSetToNext)) return false;

    const auto mask = 1u << (predicate.RhsData - 1);
    int cost = 0;
    VMEntity* match = nullptr;
    for (auto* person : Context->SetToNextCache->TS1Persons) {
        if (person->Dead) continue;
        auto* avatar = ScriptPerson(person);
        if (!avatar || person->ObjectID <= 0 || Context->VM->GetObjectById(person->ObjectID) != person)
            return false;
        // No writes before admission. Tick has charged the first search.
        cost += 2;
        if (cost > MAX_CHECK_LOOP_COUNT - TicksThisFrame) return false;
        if (avatar->GetPersonData(VMPersonDataVariable::Gender) & mask) {
            match = person;
            --cost; // No final failed search after a match.
            break;
        }
    }
    TicksThisFrame += cost;
    frame.StackObject = match;
    frame.StackObjectRawID = match ? match->ObjectID : 0;
    if (match) frame.InstructionPointer = scan.TruePointer;
    HandleResult(&frame, match ? &frame.GetCurrentInstruction() : &scan,
        match ? VMPrimitiveExitCode::GOTO_TRUE : VMPrimitiveExitCode::GOTO_FALSE);
    return true;
}

// TS1 social checks often share a predicate but not the inputs. Execute the
// predicate on fresh scratch frames. On the first general operation move the
// live continuation to the ordinary stack, never replay a completed branch.
bool VMThread::TrySocialBlock(VMStackFrame& parent, uint16_t id) {
    auto* lookup = Context->VM->ActiveChoiceLookup;
    if (!lookup || !TS1CallWords || !parent.CodeOwner || parent.ActionTree ||
        ThreadBreak != VMThreadBreakMode::Active || TS1SynchronousActive || TS1NamedCheckActive ||
        !TS1CheckedInteraction || Stack.size() != 1 || Entity->GetBadObjects() ||
        !FSO::Common::TS1TickPolicy::ChoiceWords || !FSO::Common::TS1TickPolicy::SocialChecks)
        return false;
#if defined(__vita__)
    if (FSO::Common::VitaLotTrace::Enabled || FSO::Common::VitaVmMetadataTrace::Enabled) return false;
#endif
    auto* source = parent.ScopeResource();
    if (!source || !source->SemiGlobal) return false;
    const bool socialCalls = FSO::Common::TS1TickPolicy::SocialCalls;
    auto& frames = lookup->social;
    size_t offsets[3]{TS1FrameEnd(), 0, 0};
    int depth = 0;
    auto enter = [&](VMStackFrame& caller, uint16_t number) {
        auto& ins = caller.GetCurrentInstruction();
        if (ins.Breakpoint || !ins.Operand || ins.TruePointer == 253 || ins.FalsePointer == 253) return false;
        auto* tree = number == 488 ? lookup->Get(parent.Global()->Resource, number)
                                   : lookup->Get(source->SemiGlobal, number);
        auto* routine = tree ? lookup->Assemble(tree) : nullptr;
        if (!routine || routine->ID != number ||
            routine->Arguments > (socialCalls ? 4 : 0) || routine->Locals > 5 ||
            routine->Instructions.empty() || routine->Instructions[0].Breakpoint) return false;
        auto& child = frames[depth];
        child.Thread = this;
        child.Routine = routine;
        child.InstructionPointer = 0;
        child.Caller = caller.Caller;
        child.Callee = caller.Callee;
        child.StackObject = caller.StackObject;
        child.StackObjectRawID = caller.StackObjectRawID;
        child.CodeOwner = caller.CodeOwner;
        const auto& args = static_cast<Primitives::VMSubRoutineOperand&>(*ins.Operand);
        child.Args.resize(4);
        for (unsigned i = 0; i < 4; ++i) {
            const int16_t value = args.Arguments[i];
            child.Args[i] = value == -1 && args.UseTemp0() ? TempRegisters[i] : value;
        }
        child.Locals.assign(routine->Locals, 0);
        // Push restores residual locals after the declared arguments, even
        // though every call operand supplies four words. Do not clear the tail.
        const auto begin = offsets[depth] + TS1CallHeaderWords + routine->Arguments;
        if (routine->Locals && begin < TS1CallWords->size())
            std::copy_n(TS1CallWords->begin() + begin,
                        std::min(child.Locals.size(), TS1CallWords->size() - begin), child.Locals.begin());
        return true;
    };
    if (!enter(parent, id)) return false;
    for (;;) {
        auto& frame = frames[depth];
        auto& ins = frame.GetCurrentInstruction();
        if (TicksThisFrame >= MAX_CHECK_LOOP_COUNT || ins.Breakpoint || !ins.Operand ||
            ins.TruePointer == 253 || (ins.FalsePointer == 253 && ins.Opcode != 2)) break;
        const auto op = ins.Opcode;
        uint8_t next = 0;
        ++TicksThisFrame;
        if (op == 2) {
            if (!TryChoiceWords(frame, &next)) { --TicksThisFrame; break; }
        } else if (op == 321 || op == 424 || op == 365 || op == 355) {
            if (!TryPortableChoiceCall(frame, op, &next, offsets[depth] + TS1FrameWords(frame))) {
                --TicksThisFrame;
                break;
            }
        } else if (op == 26 && Context->Primitives[26]) {
            // Even a read may create a relationship. Run the handler once,
            // and only with a frame-local destination and ordinary exits.
            auto* handler = Context->Primitives[26]->GetHandler();
            auto* rel = dynamic_cast<Primitives::VMRelationshipOperand*>(ins.Operand.get());
            if (!handler || typeid(*handler) != typeid(Primitives::VMRelationship) ||
                !rel || rel->SetMode() != 0 || rel->Mode > 1 ||
                rel->VarScope != Scopes::VMVariableScope::Local ||
                uint16_t(rel->VarData) >= frame.Locals.size()) {
                --TicksThisFrame;
                break;
            }
            auto result = handler->Execute(&frame, rel);
            next = result == VMPrimitiveExitCode::GOTO_TRUE ? ins.TruePointer : ins.FalsePointer;
        } else if ((socialCalls && op >= 8192 && size_t(depth + 1) < frames.size()) ||
                   (depth == 0 && (op == 8277 || op == 8592 || op == 8617)) ||
                   (depth == 1 && op == 488 && Context->Globals)) {
            offsets[depth+1] = offsets[depth] + TS1FrameWords(frame);
            ++depth;
            if (enter(frame, op)) continue;
            --depth;
            --TicksThisFrame;
            break;
        } else {
            --TicksThisFrame;
            break;
        }
        while (next >= 254) {
            auto& finished = frames[depth];
            finished.InstructionPointer = next;
            RetainTS1Frame(offsets[depth], finished);
            LastStackExitCode = next == 254 ? VMPrimitiveExitCode::RETURN_TRUE : VMPrimitiveExitCode::RETURN_FALSE;
            if (!depth) {
                MoveToInstruction(&parent, next == 254 ? parent.GetCurrentInstruction().TruePointer
                                                       : parent.GetCurrentInstruction().FalsePointer, true);
                return true;
            }
            --depth;
            auto& call = frames[depth].GetCurrentInstruction();
            next = next == 254 ? call.TruePointer : call.FalsePointer;
        }
        frames[depth].InstructionPointer = next;
        if (next >= frames[depth].Routine->Instructions.size()) break;
    }
    for (int i = 0; i <= depth; ++i) {
        auto live = AcquireCallFrame();
        *live = frames[i];
        Stack.push_back(std::move(live));
    }
    ContinueExecution = true;
    return true;
}

bool VMThread::TryPortableChoiceCall(VMStackFrame& parent, uint16_t id, uint8_t* branch, size_t base) {
    auto& machine = *Context->VM;
    auto* lookup = machine.ActiveChoiceLookup;
    if (!lookup || !TS1CallWords || parent.ActionTree || parent.GetCurrentInstruction().Breakpoint ||
        ThreadBreak != VMThreadBreakMode::Active || TS1SynchronousActive || TS1NamedCheckActive ||
        !Context->Primitives[2] || TicksThisFrame > MAX_CHECK_LOOP_COUNT - 12) return false;
#if defined(__vita__)
    if (FSO::Common::VitaLotTrace::Enabled || FSO::Common::VitaVmMetadataTrace::Enabled) return false;
#endif
    auto resolve = [&](uint16_t number) -> VMRoutine* {
        auto* tree = lookup->Get(parent.Global()->Resource, number);
        return tree && tree->ChunkID == number ? lookup->Assemble(tree) : nullptr;
    };
    // Only the immutable instruction pattern may be reused. Re-read
    // people, ages, global values and zoning, and retain call words as usual.
    using Shape = ChoiceLookup::Shape;
    auto matches = [&](Shape shape, VMRoutine* code, auto verify) {
        return FSO::Common::TS1TickPolicy::ChoiceShapes
            ? lookup->Matches(shape, code, verify) : verify();
    };
    auto* routine = resolve(id);
    if (!routine) return false;
    const int16_t target = parent.StackObjectID();
    bool passed = false, found = false;
    int32_t cost = 1;
    VMRoutine* scan = nullptr;
    if (id == 321) {
        if (!matches(Shape::Residence, routine, [&] { return ResidentialTest(*routine); }) || machine.GlobalState.size() <= 10 || !Context->Primitives[1])
            return false;
        auto* zone = Context->Primitives[1]->GetHandler();
        if (!zone || typeid(*zone) != typeid(Primitives::VMGenericTSOCall)) return false;
        // TS1 generic call 28 reads and writes only temp 0. Use the real
        // handler so authored zoning and unlisted lots keep their semantics.
        const auto saved = TempRegisters[0];
        TempRegisters[0] = machine.GetGlobalValue(10);
        const auto result = zone->Execute(&parent, routine->Instructions[2].Operand.get());
        passed = TempRegisters[0] == 0;
        TempRegisters[0] = saved;
        if (result != VMPrimitiveExitCode::GOTO_TRUE) return false;
        cost = 5;
        lookup->retained.Locals.assign(1, saved);
    } else if (id == 424) {
        if (!matches(Shape::Zone, routine, [&] { return ZoneTest(routine); }) || machine.GlobalState.size() <= 10) return false;
        const auto lot = machine.GetGlobalValue(10);
        if (lot >= 40) { ++cost; passed = lot <= 49; }
    } else {
        if (id == 365) {
            if (!matches(Shape::Age, routine, [&] { return AgeTest(routine); })) return false;
            auto* caller = ScriptPerson(parent.Caller);
            if (!caller || caller->GetPersonData(VMPersonDataVariable::PersonsAge) < 18) return false;
            scan = resolve(355);
            cost += 3; // second age comparison, call, first scan instruction
        } else scan = routine;
        if (!scan || scan->Arguments || scan->Locals != 1 || !Context->SetToNextCache ||
            !Context->Primitives[31]) return false;
        int32_t remaining;
        if (!matches(Shape::People, scan, [&] { return PersonWalkShape(scan); }) ||
            !ScanPeople(*Context, target, MAX_CHECK_LOOP_COUNT - TicksThisFrame - cost - 6,
                        remaining, found)) return false;
        cost += remaining;
        passed = found;
        if (id == 365 && found) {
            auto* other = ScriptPerson(parent.StackObject);
            if (!other) return false;
            const auto age = other->GetPersonData(VMPersonDataVariable::PersonsAge);
            cost += age == 0 ? 1 : 2;
            passed = age != 0 && age < 18;
        }
    }
    // Nested calls leave their words above the parent even after both return.
    // These shapes have no arguments, and the walk always writes its one local.
    const auto offset = branch ? base : TS1FrameEnd();
    auto& record = lookup->retained;
    if (scan) {
        record.Routine = scan;
        record.Locals.assign(1, target);
        record.StackObjectRawID = found ? target : 0;
        record.InstructionPointer = found ? 254 : 255;
        RetainTS1Frame(offset + (id == 365 ? TS1CallHeaderWords : 0), record);
    }
    if (routine != scan) {
        record.Routine = routine;
        record.StackObjectRawID = target;
        record.InstructionPointer = passed ? 254 : 255;
        RetainTS1Frame(offset, record);
    }
    // Social tests often branch directly from the residential check to
    // the downtown check. Keep the first return's local above the second
    // header. The parent may read those words on a later call.
    if (!branch && id == 321 && !passed && FSO::Common::TS1TickPolicy::ChoiceZones &&
        !Entity->GetBadObjects() && TicksThisFrame <= MAX_CHECK_LOOP_COUNT - 18) {
        const auto pc = parent.GetCurrentInstruction().FalsePointer;
        auto& code = parent.Routine->Instructions;
        if (pc < 253 && pc < code.size() && code[pc].Opcode == 424 &&
            code[pc].Operand && !code[pc].Breakpoint) {
            auto* next = resolve(424);
            if (next && matches(Shape::Zone, next, [&] { return ZoneTest(next); })) {
                // This is a normal non-terminal MoveToInstruction. Charge
                // the call and only the comparisons reached by this lot.
                MoveToInstruction(&parent, pc, true);
                const auto lot = machine.GetGlobalValue(10);
                cost += 2 + (lot >= 40);
                passed = lot >= 40 && lot <= 49;
                record.Routine = next;
                record.InstructionPointer = passed ? 254 : 255;
                RetainTS1Frame(offset, record);
            }
        }
    }
    record.Routine = nullptr;
    TicksThisFrame += cost;
    LastStackExitCode = passed ? VMPrimitiveExitCode::RETURN_TRUE : VMPrimitiveExitCode::RETURN_FALSE;
    if (branch) {
        *branch = passed ? parent.GetCurrentInstruction().TruePointer : parent.GetCurrentInstruction().FalsePointer;
        return true;
    }
    HandleResult(&parent, &parent.GetCurrentInstruction(),
                 passed ? VMPrimitiveExitCode::GOTO_TRUE : VMPrimitiveExitCode::GOTO_FALSE);
    return true;
}
#endif

bool VMThread::TryPortablePersonCheck() {
    auto& machine = *Context->VM;
    if (!machine.TS1 || !machine.PortableAtomicOwners || !machine.PortableBudgetActive ||
        machine.OnTraceInstruction || machine.OnTraceFrameReturn ||
        ThreadBreak != VMThreadBreakMode::Active || TS1SynchronousActive || TS1NamedCheckActive ||
        Stack.empty() || !Stack.back() || Stack.back()->IsRoutingFrame()) return false;
#if defined(__vita__)
    if (FSO::Common::VitaLotTrace::Enabled) return false;
#endif
    auto& frame = *Stack.back();
    const auto* routine = frame.Routine;
#if defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
    if (routine && (routine->ID == 321 || routine->ID == 365) &&
        frame.SpecialResult == VMSpecialResult::Normal && !frame.PrimitiveState && !frame.TS1LegacyReach &&
        !frame.ActionTree && Context->Primitives[2] && TicksThisFrame <= MAX_CHECK_LOOP_COUNT - 5) {
        auto& code = frame.Routine->Instructions;
        if (frame.InstructionPointer == 0 && frame.Locals.size() == 1 &&
            Context->Primitives[1] && machine.GlobalState.size() > 10 && ResidentialTest(*routine)) {
            const auto& zone = code[2];
            VM::TS1InterpreterScope running(machine);
            frame.Locals[0] = TempRegisters[0];
            TempRegisters[0] = machine.GetGlobalValue(10);
            frame.InstructionPointer = 2;
            TicksThisFrame += 2;
            auto result = Context->Primitives[1]->GetHandler()->Execute(&frame, zone.Operand.get());
            if (result != VMPrimitiveExitCode::GOTO_TRUE) {
                HandleResult(&frame, &code[2], result);
                return true;
            }
            const bool residential = TempRegisters[0] == 0;
            TempRegisters[0] = frame.Locals[0];
            TicksThisFrame += 2;
            Pop(residential ? VMPrimitiveExitCode::RETURN_TRUE : VMPrimitiveExitCode::RETURN_FALSE,
                residential ? 254 : 255);
            return true;
        }
        if ((frame.InstructionPointer == 0 || frame.InstructionPointer == 3) && AgeTest(routine)) {
            const bool first = frame.InstructionPointer == 0;
            auto* person = ScriptPerson(first ? frame.Caller : frame.StackObject);
            if (!person) return false;
            VM::TS1InterpreterScope running(machine);
            const int16_t age = person->GetPersonData(VMPersonDataVariable::PersonsAge);
            if (age != 0) ++TicksThisFrame;
            if (first && age >= 18) {
                frame.InstructionPointer = 4;
                ContinueExecution = true;
                return true;
            }
            const bool child = age != 0 && age < 18;
            Pop(child ? VMPrimitiveExitCode::RETURN_TRUE : VMPrimitiveExitCode::RETURN_FALSE, child ? 254 : 255);
            return true;
        }
    }
    bool predicates = PortableChoicePredicates && machine.ActiveChoiceLookup;
#if defined(__vita__)
    if (FSO::Common::VitaVmMetadataTrace::Enabled) predicates = false;
#endif
    if (routine && ((predicates && routine->ID == 0x2190 && routine->Instructions.size() == 20) ||
        (routine->ID == 0x21a9 && routine->Instructions.size() == 19) ||
        (routine->ID == 0x2055 && routine->Instructions.size() == 35)) && frame.InstructionPointer == 0 &&
        frame.SpecialResult == VMSpecialResult::Normal && frame.PrimitiveState == 0 &&
        !frame.TS1LegacyReach && !frame.ActionTree && Context->Primitives[2] &&
        !Entity->GetBadObjects() &&
        TicksThisFrame <= MAX_CHECK_LOOP_COUNT - int32_t(routine->Instructions.size())) {
        using Op = Primitives::VMExpressionOperator;
        using Scope = Scopes::VMVariableScope;
        const auto& sequence = routine->Instructions;
        // Resolve avatar types once per check, but read live values on every
        // branch. Unsupported instructions and cycles resume in the interpreter.
        auto* caller = predicates ? ScriptPerson(frame.Caller) : nullptr;
        auto* target = predicates ? ScriptPerson(frame.StackObject) : nullptr;
        const auto read = [&](Scope scope, int16_t field) -> int32_t {
            if (scope == Scope::Literal) return field;
            if (caller && scope == Scope::MyPersonData) return caller->GetPersonData(VMPersonDataVariable(field));
            if (target && scope == Scope::StackObjectPersonData) return target->GetPersonData(VMPersonDataVariable(field));
            if (caller && scope == Scope::MyMotives) return caller->GetMotiveData(VMMotive(field));
            if (target && scope == Scope::StackObjectMotives) return target->GetMotiveData(VMMotive(field));
            return Utils::VMMemory::GetVariable(&frame, scope, field);
        };
        const auto allowed = [predicates](Scope scope, int16_t field) {
            switch (scope) {
                case Scope::Literal:
                case Scope::StackObjectID:
                case Scope::MyPersonData:
                case Scope::StackObjectPersonData:
                case Scope::Tuning: return true;
                case Scope::MyMotives:
                case Scope::StackObjectMotives: return predicates;
                case Scope::MyObject:
                case Scope::StackObject: return field != int16_t(VMStackObjectVariable::LockoutCount);
                default: return false;
            }
        };
        uint64_t visited = 0;
        VM::TS1InterpreterScope running(machine);
        for (;;) {
            const auto pc = frame.InstructionPointer;
            if (pc >= sequence.size() || (visited & (uint64_t(1) << pc))) return false;
            const auto& instruction = sequence[pc];
            if (instruction.Opcode != 2 || !instruction.Operand || instruction.Breakpoint ||
                instruction.TruePointer == 253 || instruction.FalsePointer == 253) return false;
            const auto& op = static_cast<const Primitives::VMExpressionOperand&>(*instruction.Operand);
            if (!allowed(op.LhsOwner, op.LhsData) || !allowed(op.RhsOwner, op.RhsData)) return false;
            if (op.Operator != Op::Equals && op.Operator != Op::LessThan && op.Operator != Op::IsFlagSet) return false;
            // TS1 uses Room < 1024 to compare levels. Only a different
            // literal is known to be a regular signed comparison here.
            if (op.Operator == Op::LessThan && op.LhsOwner == Scope::MyObject &&
                op.LhsData == int16_t(VMStackObjectVariable::Room) &&
                (!predicates || op.RhsOwner != Scope::Literal || op.RhsData == 1024)) return false;
            const int32_t lhs = read(op.LhsOwner, op.LhsData);
            const int32_t rhs = read(op.RhsOwner, op.RhsData);
            bool pass = lhs == rhs;
            if (op.Operator == Op::LessThan) pass = lhs < rhs;
            if (op.Operator == Op::IsFlagSet) {
                if (rhs < 1 || rhs > 16) return false;
                pass = (lhs & int32_t(1u << (rhs - 1))) > 0;
            }
            const auto next = pass ? instruction.TruePointer : instruction.FalsePointer;
            if (next == 254 || next == 255) {
                Pop(next == 254 ? VMPrimitiveExitCode::RETURN_TRUE : VMPrimitiveExitCode::RETURN_FALSE, next);
                return true;
            }
            if (next >= sequence.size() || sequence[next].Breakpoint || (visited & (uint64_t(1) << next))) return false;
            visited |= uint64_t(1) << pc;
            frame.InstructionPointer = next;
            ++TicksThisFrame;
        }
    }
#endif
    if (!routine || routine->ID != 355 || frame.InstructionPointer != 0 ||
        routine->Arguments != 0 || routine->Locals != 1 || frame.Locals.size() != 1 ||
        frame.SpecialResult != VMSpecialResult::Normal || !Context->SetToNextCache ||
        !Context->Primitives[2] || !Context->Primitives[31]) return false;

    const auto wanted = frame.StackObjectID();
    int32_t remaining;
    bool found;
    if (!PersonWalk(*Context, routine, wanted, MAX_CHECK_LOOP_COUNT - TicksThisFrame,
                    remaining, found)) return false;
    TicksThisFrame += remaining;
    frame.Locals[0] = wanted;
    frame.StackObjectRawID = found ? wanted : 0;
    frame.StackObject = machine.GetObjectById(frame.StackObjectRawID);
    frame.PrimitiveState = 0;
    frame.TS1LegacyReach = false;
    Pop(found ? VMPrimitiveExitCode::RETURN_TRUE : VMPrimitiveExitCode::RETURN_FALSE,
        found ? 254 : 255);
    return true;
}

void VMThread::NextInstruction() {
    VM::TS1InterpreterScope running(*Context->VM);
    /** Next instruction **/
    if (Stack.empty()) return;
    auto currentFrame = Stack.back(); //hold a reference: the frame may pop itself
    if (currentFrame == nullptr) return;

    if (currentFrame->IsRoutingFrame()) {
        auto rf = (VMRoutingFrame*)currentFrame.get();
        // Distinct authored failure branches can run in the original sweep.
        // Most successful routes and loops with an identical edge still yield.
        VMPrimitiveExitCode r;
        if (rf->HeldResult >= 0) {
            r = static_cast<VMPrimitiveExitCode>(rf->HeldResult);
            rf->HeldResult = -1;
        } else {
            r = rf->Tick();
            if (Context->VM->TS1 && !IsCheck && rf->PushTick == Context->Clock->Ticks
                && (r == VMPrimitiveExitCode::RETURN_TRUE || r == VMPrimitiveExitCode::RETURN_FALSE)) {
                bool takeFailureBranch = false;
                if (r == VMPrimitiveExitCode::RETURN_FALSE && rf->State == VMRoutingFrameState::FAILED
                    && Stack.size() > 1) {
                    const auto& caller = *Stack[Stack.size() - 2];
                    if (caller.Routine && caller.InstructionPointer < caller.Routine->Instructions.size()) {
                        const auto& instruction = caller.Routine->Instructions[caller.InstructionPointer];
                        const bool authoredSlot = instruction.Opcode == 45 &&
                            rf->TS1OriginalGraphRouting && !rf->OwnedSlot;
                        const bool relative = rf->OwnedSlot &&
                            rf->OwnedSlot->RoutingPolicy == SLOTRoutingPolicy::TS1RelativePosition;
                        // A rejected relative route inside a portal traversal
                        // can return to the next authored alternative this visit.
                        const bool portalRelative = instruction.Opcode == 27 && rf->TS1OriginalGraphRouting &&
                            rf->ParentRoute && rf->ParentRoute->State == VMRoutingFrameState::ROOM_PORTAL;
                        // The exact-position route can also reject in this visit
                        // after the initial search cannot clear an occupied tile.
                        const bool personBlockedRelative = relative && instruction.Opcode == 27 &&
                            rf->TS1OriginalGraphRouting &&
                            static_cast<VMAvatar*>(rf->Caller)->GetPersonData(VMPersonDataVariable::RouteResult) ==
                                int16_t(Model::Routing::VMRouteFailCode::DestTileOccupiedPerson);
                        // A fixed-offset relative request with no active route can
                        // return to its authored fallback before the next actor is dispatched.
                        const bool rejectedDirectionalGoal = relative && instruction.Opcode == 27 &&
                            rf->TS1OriginalGraphRouting && !rf->CurRoute &&
                            rf->OwnedSlot->MinProximity == rf->OwnedSlot->MaxProximity &&
                            (static_cast<uint32_t>(rf->OwnedSlot->Rsflags) & 0xffu) != 0;
                        const bool rejectedQuietly = !rf->CallFailureTrees && (authoredSlot ||
                            (relative && (portalRelative || personBlockedRelative ||
                                rejectedDirectionalGoal ||
                                rf->OwnedSlot->MaxProximity > rf->OwnedSlot->MinProximity)));
                        // DVD 45c903 returns false immediately after the
                        // outer relative route's feedback has already returned.
                        const bool rejectedAfterFeedback = relative && instruction.Opcode == 27 &&
                            rf->TS1OriginalGraphRouting && rf->CallFailureTrees &&
                            rf->IsOutermostRoute() && Stack.back().get() == rf;
                        // Initial interruption and completed route feedback
                        // can return even when both authored edges coincide.
                        takeFailureBranch = rf->TS1ImmediateFailure ||
                            (instruction.TruePointer != instruction.FalsePointer &&
                                (rejectedQuietly || rejectedAfterFeedback));
                    }
                }
                if (!takeFailureBranch && !rf->TS1CompletedInCurrentChair) {
                    rf->HeldResult = static_cast<int8_t>(r);
                    r = VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
                }
            }
        }
        if (Context->VM->TS1 && !IsCheck
            && (r == VMPrimitiveExitCode::RETURN_TRUE || r == VMPrimitiveExitCode::RETURN_FALSE)
            && rf->IsOutermostRoute() && TS1RouteDefaultsCount == 0) {
            // DVD 0045b9ec: signal completion when the last route record retires.
            auto avatar = dynamic_cast<VMAvatar*>(rf->Caller);
            if (avatar && avatar->GetPersonData(VMPersonDataVariable::MultipleRoutes) == 0)
                avatar->SetPersonData(VMPersonDataVariable::RoutingComplete, 1);
        }
        HandleResult(rf, nullptr, r);
    }
    else ExecuteInstruction(currentFrame.get());
}

VMRoutingFrame* VMThread::PushNewRoutingFrame(VMStackFrame* frame, bool failureTrees) {
    auto childFrame = std::make_shared<VMRoutingFrame>();
    childFrame->Routine = frame->Routine;
    childFrame->Caller = frame->Caller;
    childFrame->Callee = frame->Callee;
    childFrame->CodeOwner = frame->CodeOwner;
    childFrame->StackObject = frame->StackObject;
    childFrame->StackObjectRawID = frame->StackObjectRawID; // TS1(sims): neighbour id in stack object
    childFrame->Thread = this;
    childFrame->CallFailureTrees = failureTrees;
    childFrame->PushTick = Context->Clock->Ticks; // TS1(sims): see NextInstruction
    childFrame->ActionTree = frame->ActionTree;

    Stack.push_back(childFrame);
    return childFrame.get();
}

#if defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
std::shared_ptr<VMStackFrame> VMThread::AcquireCallFrame() {
    auto& machine = *Context->VM;
    if (machine.TS1 && CanPrepareChoices(machine)) {
        for (auto& slot : machine.PortableCallFrames) {
            if (slot && slot.use_count() != 1) continue;
            if (!slot) {
                slot = std::make_shared<VMStackFrame>();
            } else {
                // Start a new invocation, keeping only the two allocations.
                // Push and the caller initialize all words, including locals
                // restored from the original TS1 call storage.
                auto args = std::move(slot->Args);
                auto locals = std::move(slot->Locals);
                *slot = VMStackFrame{};
                slot->Args = std::move(args);
                slot->Locals = std::move(locals);
            }
            return slot;
        }
    }
    return std::make_shared<VMStackFrame>();
}
#endif

void VMThread::ExecuteSubRoutine(VMStackFrame* frame, BHAV* bhav, FSO::Content::GameObject* codeOwner, const Primitives::VMSubRoutineOperand& args) {
    if (bhav == nullptr) {
        Pop(VMPrimitiveExitCode::ERROR);
        return;
    }

#if defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
    auto* definitions = IsCheck ? Context->VM->ActiveChoiceLookup : nullptr;
    auto routine = definitions ? definitions->Assemble(bhav) : Context->VM->Assemble(bhav);
#else
    auto routine = Context->VM->Assemble(bhav);
#endif
#if defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
    // Sleeping scripts can retain every scratch frame across ticks. Only
    // synchronous checks return their storage before the next candidate.
    auto childFrame = PortableChoiceFrames && !IsCheck
        ? std::make_shared<VMStackFrame>() : AcquireCallFrame();
#else
    auto childFrame = std::make_shared<VMStackFrame>();
#endif
    childFrame->Routine = routine;
    childFrame->Caller = frame->Caller;
    childFrame->Callee = frame->Callee;
    childFrame->CodeOwner = codeOwner;
    childFrame->StackObject = frame->StackObject;
    childFrame->StackObjectRawID = frame->StackObjectRawID; // TS1(sims): neighbour id in stack object
    childFrame->ActionTree = frame->ActionTree;
    childFrame->Args.assign((routine->Arguments > 4) ? routine->Arguments : 4, 0);
    for (size_t i = 0; i < childFrame->Args.size(); i++) {
        int16_t argValue = (i > 3) ? (int16_t)-1 : args.Arguments[i];
        if (argValue == -1 && args.UseTemp0()) { // TS1(sims): FreeSO UseTemp0
            argValue = TempRegisters[i];
        }
        childFrame->Args[i] = argValue;
    }
#if defined(ODH_VITA_FAST_VM_DISPATCH) && defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
    if (definitions && FSO::Common::TS1TickPolicy::ChoiceStack) {
        Push(std::move(childFrame));
        return;
    }
#endif
    Push(childFrame);
}

void VMThread::ExecuteInstruction(VMStackFrame* frame) {
    VMInstruction& instruction = frame->GetCurrentInstruction();
    auto opcode = instruction.Opcode;

    if (opcode >= 256) {
        BHAV* bhav = nullptr;
        FSO::Content::GameObject* CodeOwner;
#if defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
        auto* definitions = IsCheck ? Context->VM->ActiveChoiceLookup : nullptr;
        if (definitions) {
            if (opcode >= 8192) bhav = definitions->Get(frame->ScopeResource()->SemiGlobal, opcode);
            else if (opcode >= 4096) bhav = definitions->Get(frame->ScopeResource(), opcode);
            else bhav = definitions->Get(frame->Global()->Resource, opcode);
        } else
#endif
        if (opcode >= 8192) {
            // Semi-Global sub-routine call
            bhav = (frame->ScopeResource()->SemiGlobal == nullptr) ? nullptr : frame->ScopeResource()->SemiGlobal->Get<BHAV>(opcode);
        } else if (opcode >= 4096) {
            // Private sub-routine call
            bhav = frame->ScopeResource()->Get<BHAV>(opcode);
        } else {
            // Global sub-routine call
            //CodeOwner = frame.Global.Resource;
            bhav = frame->Global()->Resource->Get<BHAV>(opcode);
        }

        CodeOwner = frame->CodeOwner;

        auto operand = static_cast<Primitives::VMSubRoutineOperand*>(instruction.Operand.get());
        if (Context->VM->OnTraceInstruction) Context->VM->OnTraceInstruction(frame, opcode, 255); // ADDED(sims): diagnostics
        {
#if defined(__vita__)
            FSO::Common::VitaLotTrace::VmOperationScope scope(FSO::Common::VitaLotTrace::SubroutineOperation);
#endif
            ExecuteSubRoutine(frame, bhav, CodeOwner, *operand);
        }
#ifdef IDE_COMPAT
        if ((Stack.size() > 0 && Stack.back()->GetCurrentInstruction().Breakpoint) || ThreadBreak == VMThreadBreakMode::StepIn) {
            Breakpoint(frame);
            ContinueExecution = false;
        } else
#endif
        {
            ContinueExecution = true;
        }
        return;
    }

    auto primitive = Context->Primitives[opcode].get();
    if (primitive == nullptr) {
        HandleResult(frame, &instruction, VMPrimitiveExitCode::GOTO_TRUE);
        return;
    }

    VMPrimitiveHandler* handler = primitive->GetHandler();
    const auto result = [&] {
#if defined(__vita__)
        FSO::Common::VitaLotTrace::VmOperationScope scope(opcode);
#endif
        return handler->Execute(frame, instruction.Operand.get());
    }();
    if (Context->VM->OnTraceInstruction) Context->VM->OnTraceInstruction(frame, opcode, (int)result); // ADDED(sims): diagnostics

    HandleResult(frame, &instruction, result);
}

void VMThread::HandleResult(VMStackFrame* frame, VMInstruction* instruction, VMPrimitiveExitCode result) {
    if ((TS1SynchronousActive || TS1NamedCheckActive) && (result==VMPrimitiveExitCode::CONTINUE_NEXT_TICK ||
        result==VMPrimitiveExitCode::GOTO_TRUE_NEXT_TICK ||
        result==VMPrimitiveExitCode::GOTO_FALSE_NEXT_TICK || result==VMPrimitiveExitCode::INTERRUPT)) {
        if (TS1NamedCheckActive) {
            ContinueExecution = false;
            return;
        }
        throw std::runtime_error(TS1InitializerActive ? "TS1 initializer attempted to suspend" : "TS1 synchronous call attempted to suspend");
    }
    switch (result) {
        // Don't advance the instruction pointer, this primitive isnt finished yet
        case VMPrimitiveExitCode::CONTINUE_NEXT_TICK:
            ContinueExecution = false;
            break;
        case VMPrimitiveExitCode::ERROR:
            Pop(result);
            break;
        case VMPrimitiveExitCode::RETURN_TRUE:
        case VMPrimitiveExitCode::RETURN_FALSE:
            /** pop stack and return false **/
            Pop(result);
            break;
        case VMPrimitiveExitCode::GOTO_TRUE:
            MoveToInstruction(frame, (instruction == nullptr) ? (uint8_t)0 : instruction->TruePointer, true); // FIX(sims): routing frames pass no instruction (C# passed their current one; MoveToInstruction ignores it)
            break;
        case VMPrimitiveExitCode::GOTO_FALSE:
            MoveToInstruction(frame, (instruction == nullptr) ? (uint8_t)0 : instruction->FalsePointer, true);
            break;
        case VMPrimitiveExitCode::GOTO_TRUE_NEXT_TICK:
            MoveToInstruction(frame, (instruction == nullptr) ? (uint8_t)0 : instruction->TruePointer, true);
            // Stack returns may choose immediate continuation; this primitive
            // still owns the explicit next-tick boundary (both FreeSO pins).
            ContinueExecution = false;
            break;
        case VMPrimitiveExitCode::GOTO_FALSE_NEXT_TICK:
            MoveToInstruction(frame, (instruction == nullptr) ? (uint8_t)0 : instruction->FalsePointer, true);
            // Stack returns may choose immediate continuation; this primitive
            // still owns the explicit next-tick boundary (both FreeSO pins).
            ContinueExecution = false;
            break;
        case VMPrimitiveExitCode::CONTINUE:
            ContinueExecution = true;
            break;
        case VMPrimitiveExitCode::INTERRUPT:
            if (Context->VM->TS1 && !IsCheck) DiscardTS1ObjectUses();
            DetachTS1StackMotion();
            DropFrames();
            if (Context->VM->TS1 && !IsCheck) {
                TS1RouteDefaultsCount = 0;
                TS1RouteDefaultsKnown = true;
            }
            QueueDirty = true;
            if (Queue.size() > 0) Queue.erase(Queue.begin());
            LastStackExitCode = result;
            break;
    }
}

void VMThread::MoveToInstruction(VMStackFrame* frame, uint8_t instruction, bool continueExecution) {
    if (frame->IsRoutingFrame()) {
        //TODO: Handle returning false into the pathfinder (indicates failure)
        return;
    }

    // DVD 00474e97 clears primitive state on a completed instruction branch,
    // while CONTINUE/next-tick retries retain it.
    if (Context->VM->TS1) { frame->PrimitiveState = 0; frame->TS1LegacyReach = false; }
    // A return can unwind an interaction and request a yield from Pop.
    // Seed the branch policy before dispatch, as in both pinned FreeSO versions.
    ContinueExecution = continueExecution;
    switch (instruction) {
        case 255:
            Pop(VMPrimitiveExitCode::RETURN_FALSE, instruction);
            break;
        case 254:
            Pop(VMPrimitiveExitCode::RETURN_TRUE, instruction); break;
        case 253:
            // TS1(sims): FreeSO — attempt to continue along only path available (FreeSims popped with ERROR).
            if (frame->GetCurrentInstruction().TruePointer != 253) {
                MoveToInstruction(frame, frame->GetCurrentInstruction().TruePointer, continueExecution); return;
            } else if (frame->GetCurrentInstruction().FalsePointer != 253) {
                MoveToInstruction(frame, frame->GetCurrentInstruction().FalsePointer, continueExecution); return;
            }
            Pop(VMPrimitiveExitCode::ERROR); break;
        default:
            frame->InstructionPointer = instruction;
            if (frame->GetCurrentInstruction().Breakpoint ||
                (ThreadBreak != VMThreadBreakMode::Active && (
                    ThreadBreak == VMThreadBreakMode::StepIn ||
                    (ThreadBreak == VMThreadBreakMode::StepOver && (int)Stack.size() - 1 <= BreakFrame) ||
                    (ThreadBreak == VMThreadBreakMode::StepOut && (int)Stack.size() <= BreakFrame)
                ))) {
                Breakpoint(frame);
            }
            break;
    }

    // Preserve any continuation/yield decision made while unwinding the stack.
    ContinueExecution = (ThreadBreak != VMThreadBreakMode::Pause) && ContinueExecution;
}

void VMThread::Breakpoint(VMStackFrame* frame) {
    if (IsCheck) return; //can't breakpoint in check trees.
    ThreadBreak = VMThreadBreakMode::Pause;
    BreakFrame = -1;
    for (size_t i = 0; i < Stack.size(); i++) if (Stack[i].get() == frame) { BreakFrame = (int32_t)i; break; }
    Context->VM->BreakpointHit(Entity);
}

// TS1(sims): FreeSO VMThread.Pop — the frame that ran an interaction (SpecialResult Interaction) ends that
// interaction; the frame that pushed it continues next tick at the same instruction (C#: CONTINUE_NEXT_TICK, or
// CONTINUE for run immediately). FreeSims detected a "context switch" and always removed Queue[0].
void VMThread::Pop(VMPrimitiveExitCode result, uint16_t terminalPC) {
    // Missing/invalid subroutines are interpreter faults in the DVD's
    // immediate runner, not an authored false result from Init.
    if (TS1SynchronousActive && result==VMPrimitiveExitCode::ERROR)
        throw std::runtime_error(TS1InitializerActive ? "TS1 initializer interpreter error" : "TS1 synchronous call interpreter error");
    if (Context->VM->OnTraceFrameReturn) {
        auto frame = Stack.back();
        Context->VM->OnTraceFrameReturn(frame.get(), static_cast<int>(result));
    }
    // DVD route state 17 returns from the actual feedback child before
    // advancing the route instruction in this same owner visit.
    const auto* routine = Stack.back()->Routine;
    if (routine && routine->ID == VMRoutingFrame::ROUTE_FAIL_TREE &&
        Context->VM->TS1 && !IsCheck && Stack.size() >= 3 &&
        (result == VMPrimitiveExitCode::RETURN_TRUE || result == VMPrimitiveExitCode::RETURN_FALSE)) {
        auto* parent = Stack[Stack.size() - 2].get();
        auto* route = parent->IsRoutingFrame() ? static_cast<VMRoutingFrame*>(parent) : nullptr;
        const auto& caller = *Stack[Stack.size() - 3];
        if (route && route->State == VMRoutingFrameState::FAILED && route->CallFailureTrees &&
            route->IsOutermostRoute() && route->TS1OriginalGraphRouting &&
            route->PushTick == Context->Clock->Ticks && caller.Routine &&
            caller.InstructionPointer < caller.Routine->Instructions.size() &&
            Context->Globals && routine->Chunk == Context->Globals->Resource->Get<BHAV>(VMRoutingFrame::ROUTE_FAIL_TREE)) {
            const auto opcode = caller.Routine->Instructions[caller.InstructionPointer].Opcode;
            const bool authoredSlot = opcode == 45 && !route->OwnedSlot;
            const bool relative = opcode == 27 && route->OwnedSlot &&
                route->OwnedSlot->RoutingPolicy == SLOTRoutingPolicy::TS1RelativePosition;
            if (authoredSlot || relative) route->TS1ImmediateFailure = true;
        }
    }
    auto discardResult = Stack.back()->SpecialResult;
    if (Context->VM->TS1 && !IsCheck && Stack.back()->IsRoutingFrame()) {
        const auto frame = std::static_pointer_cast<VMRoutingFrame>(Stack.back());
        const bool routeFinished = result == VMPrimitiveExitCode::RETURN_TRUE ||
            result == VMPrimitiveExitCode::RETURN_FALSE;
        if (frame->Caller && routeFinished) {
            // DVD 0045ba02 clears the temporary no-stop preference on route
            // exit, after the final motion and before the next authored step.
            frame->Caller->SetValue(VMStackObjectVariable::RoutePrefference, 0);
        }
        frame->CancelTS1PassageRequest();
        const auto action = ActiveAction();
        const auto* marker = action ? dynamic_cast<const VMGameObject*>(action->Callee) : nullptr;
        // DVD 0045ba07 completes the matching wait when a route under
        // the blocker’s action ends, including a child route to a door.
        if (routeFinished && marker && !marker->Dead && marker->TS1MoveAsideSlot &&
            action->InteractionNumber == VMRoutingFrame::SHOO_INTERACTION &&
            (frame->TS1OriginalGraphRouting || frame->IsTS1MoveAsideRouteTo(marker))) {
            for (auto* entity : Context->VM->Entities) {
                auto* person = dynamic_cast<VMAvatar*>(entity);
                if (!person || person == Entity || !person->Thread) continue;
                for (auto waiter = person->Thread->Stack.rbegin(); waiter != person->Thread->Stack.rend(); ++waiter) {
                    if (!(*waiter)->IsRoutingFrame()) continue;
                    static_cast<VMRoutingFrame*>(waiter->get())->FinishTS1PassageRequest(
                        Entity, action->Callee, action->UID, result == VMPrimitiveExitCode::RETURN_TRUE);
                    if (frame->TS1OriginalGraphRouting) break;
                }
            }
        }
    }
    DetachTS1FrameMotion(Stack.back().get());
    // An authored return writes its terminal PC into the frame header. The
    // next call can reuse those stack words as locals after the frame exits.
    if (Context->VM->TS1 && terminalPC != UINT16_MAX)
        Stack.back()->InstructionPointer = terminalPC;
    DropFrames(Stack.size() - 1);
    RetireTS1ObjectUse();
    LastStackExitCode = result;

    // The immediate call returns to its sentinel, never branches the prepared
    // Main frame or treats Init as a completed user interaction.
    if (TS1SynchronousActive && !Stack.empty() && Stack.back()==TS1SynchronousBoundary) {
        DetachTS1FrameMotion(Stack.back().get());
        DropFrames(Stack.size() - 1);
        ContinueExecution=false;
        return;
    }

    if (discardResult == VMSpecialResult::Interaction) //interaction switching back to main (it cannot be the other way...)
    {
        auto interaction = ActiveAction();
        EndCurrentInteraction();
        // DVD 00474cae advances a Gosub Found Action parent by the child's
        // result. Idle For Input marks a retrying parent and ignores that result.
        // PrimitiveState is carried by the existing classic frame companion.
        const bool originalParent = Context->VM->TS1 && !Stack.empty() &&
            !Stack.back()->IsRoutingFrame() &&
            (interaction == nullptr || (interaction->Flags & TTABFlags::RunImmediately) == 0);
        if (originalParent) {
            //474f17 ->474cf4 returns0 for the retrying parent.475027
            //loops that parent in the SAME owner visit, without changing PC
            //or primitive state. Its authored Sleep owns any later yield.
            if(Stack.back()->PrimitiveState!=0)result=VMPrimitiveExitCode::CONTINUE;
        } else {
            result = (interaction == nullptr || (interaction->Flags & TTABFlags::RunImmediately) == 0)
                ? VMPrimitiveExitCode::CONTINUE_NEXT_TICK : VMPrimitiveExitCode::CONTINUE;
        }
    } else if (discardResult == VMSpecialResult::Retry) {
        result = VMPrimitiveExitCode::CONTINUE;
    }

    if (Stack.size() > 0) {
        if (result == VMPrimitiveExitCode::RETURN_TRUE)
            result = VMPrimitiveExitCode::GOTO_TRUE;
        else if (result == VMPrimitiveExitCode::RETURN_FALSE)
            result = VMPrimitiveExitCode::GOTO_FALSE;
        auto currentFrame = Stack.back();
        if (currentFrame->IsRoutingFrame()) HandleResult(currentFrame.get(), nullptr, result);
        else HandleResult(currentFrame.get(), &currentFrame->GetCurrentInstruction(), result);
    } else // :(
    {
        ContinueExecution = false;
    }
}

bool VMThread::Push(std::shared_ptr<VMStackFrame> frame) {
    if (frame->Routine->Instructions.size() == 0) return false; //some bhavs are empty... do not execute these.
    /** Initialize the locals **/
    const bool ts1 = Context && Context->VM && Context->VM->TS1;
    auto numLocals = ts1 ? frame->Routine->Locals : std::max(frame->Routine->Locals, frame->Routine->Arguments);
    frame->Locals.assign(numLocals, 0);
    if (ts1 && numLocals && TS1CallWords) {
        const auto offset = TS1FrameEnd() + TS1CallHeaderWords + frame->Routine->Arguments;
        const auto& words = *TS1CallWords;
        if (offset < words.size())
            std::copy_n(words.begin() + offset, std::min(size_t(numLocals), words.size() - offset), frame->Locals.begin());
    }
    frame->Thread = this;

    frame->InstructionPointer = 0;
#if defined(ODH_VITA_FAST_VM_DISPATCH) && defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
    if (IsCheck && ts1 && Context->VM->ActiveChoiceLookup && FSO::Common::TS1TickPolicy::ChoiceStack)
        Stack.push_back(std::move(frame));
    else
#endif
        Stack.push_back(frame);
    return true;
}

bool VMThread::EnqueueTS1MoveAside(VMEntity* destination, int16_t requesterPriority) {
    // DVD45c09a builds row 3 for the blocker with the requester's current
    // priority. Ordinary queue activation runs the authored check and owns
    // the Destination for the lifetime of the interaction.
    auto action = destination->GetAction(3, Entity, Context);
    if (action) {
        action->Priority = requesterPriority;
        if (EnqueueAction(action)) return true;
    }
    if (!Context->VM->QueueTS1Removal(destination))
        destination->Delete(true, Context);
    return false;
}

/// Add an item to the action queue
// TS1(sims): FreeSO VMThread.EnqueueAction (TS1: no leapfrog, queue skip of lower priority items).
bool VMThread::EnqueueAction(std::shared_ptr<VMQueuedAction> invocation) {
    auto& immediate = Context->VM->TS1ImmediateInteraction;
    if (Context->VM->TS1 && !IsCheck && (invocation->Flags & TTABFlags::RunImmediately) > 0) {
        auto* avatar = dynamic_cast<VMAvatar*>(Entity);
        if (!avatar || !CheckTS1ActionFor(*this, invocation, TS1ActionCheck::Queue)) return false;
        if (immediate.Recipient) return false;

        // DVD 45d377 executes the admitted immediate tree on the recipient's
        // stack before the pushing script continues. It leaves the pending
        // queue and the interrupted action's priority in place on return.
        struct ImmediateScope {
            VM::ImmediateInteraction& Context;
            VMAvatar& Avatar;
            int16_t Priority;
            ImmediateScope(VM::ImmediateInteraction& context, VMThread& thread, VMAvatar& avatar, VMQueuedAction& record)
                : Context(context), Avatar(avatar), Priority(avatar.GetPersonData(VMPersonDataVariable::Priority)) {
                Context = {&thread, &record, false};
                Avatar.SetPersonData(VMPersonDataVariable::Priority, record.Priority);
            }
            ~ImmediateScope() {
                Avatar.SetPersonData(VMPersonDataVariable::Priority, Priority);
                Context = {};
            }
        } scope(immediate, *this, *avatar, *invocation);
        VM::TS1InterpreterScope interpreter(*Context->VM);
        RunTS1SynchronousCall(invocation->ToStackFrame(Entity));
        if (!immediate.Replaced) invocation->UID = ActionUID++;
        return true;
    }
    invocation->UID = ActionUID++;
    QueueDirty = true;
    if (!IsCheck && (invocation->Flags & TTABFlags::RunImmediately) > 0) {
        // shove this action in the queue to try run it next tick.
        // interaction can be run normally if we actually hit it using allow push. (unlikely)
        // otherwise next tick will detect the "run immediately" interaction's prescence.
        // and it will be pushed to the stack immediately.
        // TODO: check if any interactions of this kind clobber the temps.
        // this doesnt ""run immediately"", but is good enough.

        invocation->Mode = VMQueueMode::Idle; //hide
        //invocation.Priority = short.MinValue; (FreeSO; FreeSims set it)
        this->Queue.push_back(invocation);
        return true;
    }
    // DVD 0045d377 keeps an eight-record pending ring. These are ordinary
    // original records; legacy generated parent modes keep their adapter below.
    const size_t pending = size_t(ActiveQueueBlock + 1);
    const bool ordinary = invocation->Mode == VMQueueMode::Normal &&
        std::all_of(Queue.begin() + pending, Queue.end(), [](const auto& action) {
            return action && action->Mode == VMQueueMode::Normal;
        });
    if (Context->VM->TS1 && ordinary) {
        const auto count = Queue.size() - pending;
        const bool forced = (invocation->Flags & TTABFlags::FSOPushHead) != 0;
        if ((invocation->Flags & TTABFlags::TS1InheritActionName) != 0 && forced) {
            if (const auto active = ActiveAction()) invocation->Name = active->Name;
        }
        if (forced) {
            // The original's full-ring continuation path retains only six
            // old records alongside the new head (seven total), without the
            // ordinary skipped-entry notifications.
            if (count >= 8) Queue.erase(Queue.begin() + pending + 6, Queue.end());
            Queue.insert(Queue.begin() + pending, invocation);
        } else {
            auto position = Queue.size();
            while (position > pending && Queue[position - 1]->Priority < invocation->Priority) --position;
            std::vector<std::shared_ptr<VMQueuedAction>> prefix(Queue.begin() + pending, Queue.begin() + position);
            std::vector<VMQueuedAction> saved;
            for (const auto& action : prefix) saved.push_back(*action);
            // Notifications run synchronously against the old live ring. A
            // callback may mutate it; reacquire each item by index. Restore the
            // copied prefix only afterwards, as in the original ring rebuild.
            for (size_t i = position; i < Queue.size(); ++i) {
                const auto action = Queue[i];
                if (action->Callee && !action->Callee->Dead)
                    action->Callee->ExecuteEntryPoint(4, Context, true, Entity);
            }
            Queue.resize(std::min(Queue.size(), size_t(ActiveQueueBlock + 1)));
            for (size_t i = 0; i < prefix.size(); ++i) {
                *prefix[i] = saved[i];
                Queue.push_back(prefix[i]);
            }
            // An ordinary push to the same Sim replaces the temporary record
            // used by the immediate call, including its assigned action ID.
            if (immediate.Recipient == this) {
                if ((invocation->Flags & TTABFlags::TS1InheritActionName) != 0)
                    invocation->Name = immediate.Record->Name;
                immediate.Record->Name = invocation->Name;
                immediate.Record->UID = invocation->UID;
                immediate.Replaced = true;
            }
            if (Queue.size() - size_t(ActiveQueueBlock + 1) >= 8) return false;
            Queue.push_back(invocation);
        }
        EvaluateQueuePriorities();
        return true;
    }
    auto leapfrog = Context->VM->TS1 ? (TTABFlags)0 : TTABFlags::Leapfrog;

    if (Queue.size() == 0) //if empty, just queue right at the front
        this->Queue.push_back(invocation);
    else if ((invocation->Flags & TTABFlags::FSOPushHead) > 0)
        //place right after active interaction, ignoring all priorities.
        this->Queue.insert(Queue.begin() + std::min((size_t)(ActiveQueueBlock + 1), Queue.size()), invocation);
    else if ((invocation->Flags & (TTABFlags::FSOPushTail | leapfrog)) > 0 && invocation->Mode != VMQueueMode::ParentExit) {
        //this one's weird. start at the left til there's a lower priority. (eg. parent exit or idle)
        for (int i = ActiveQueueBlock + 1; i < (int)Queue.size(); i++) {
            if (Queue[i]->Priority < invocation->Priority) //we have higher priority than this item
            {
                this->Queue.insert(Queue.begin() + i, invocation); //insert before this. will come before parent exit and pals.
                EvaluateQueuePriorities();
                return true;
            }
        }
        this->Queue.push_back(invocation); //right at the end! (somehow)
    } else //we've got an even harder job! find a place for this interaction based on its priority
    {
        bool hitParentEnd = (invocation->Mode != VMQueueMode::ParentIdle);
        for (int i = (int)Queue.size() - 1; i > ActiveQueueBlock; i--) {
            if (hitParentEnd && (invocation->Priority <= Queue[i]->Priority || Queue[i]->Mode == VMQueueMode::ParentExit)) //skip until we find a parent exit or something with the same or higher priority.
            {
                this->Queue.insert(Queue.begin() + (i + 1), invocation);
                if (Context->VM->TS1 && invocation->Priority <= Queue[i]->Priority) {
                    // queue skip all items with a lower priority (after this interaction)
                    // i've verified this happens in ts1, but I don't know if it does in TSO so i've locked it for now.
                    i += 2;
                    while (i < (int)this->Queue.size()) {
                        // FIX(sims): the player's own queue survives (EP agent: user actions vanished when a second
                        // priority-100 push, e.g. Vacation 'Be Asked About', landed behind the first). Pushed/autonomous
                        // lower-priority items are still skipped as in FreeSO.
                        if (Queue[i]->UserQueued) { i++; continue; }
                        auto before = Queue.size();
                        CancelAction(this->Queue[i]->UID);
                        if (Queue.size() == before) i++; // FIX(sims): C# loops forever when the item cannot be removed (parent exit / must run)
                    }
                }
                EvaluateQueuePriorities();
                return true;
            }
            if (Queue[i]->Mode == VMQueueMode::ParentExit) hitParentEnd = true;
        }
        this->Queue.insert(Queue.begin() + std::min((size_t)(ActiveQueueBlock + 1), Queue.size()), invocation); //this is more important than all other queued items that are not running, so stick this to run next.
    }
    EvaluateQueuePriorities();
    return true;
}

// TS1(sims): FreeSO VMThread.CancelAction (TS1 runs the callee's "queue skipped" entry point, 4).
void VMThread::CancelAction(uint16_t actionUID) {
    std::shared_ptr<VMQueuedAction> interaction;
    int index = -1;
    for (size_t i = 0; i < Queue.size(); i++) if (Queue[i]->UID == actionUID) { interaction = Queue[i]; index = (int)i; break; }
    if (interaction != nullptr) {
        QueueDirty = true;
        if (Context->VM->TS1 && interaction->Mode == VMQueueMode::Normal) {
            if (index > ActiveQueueBlock) {
                std::vector<std::shared_ptr<VMQueuedAction>> kept;
                std::vector<VMQueuedAction> saved;
                for (size_t i = size_t(ActiveQueueBlock + 1); i < Queue.size(); ++i) {
                    const auto item = Queue[i];
                    if (item->UID == actionUID) {
                        if (item->Callee && !item->Callee->Dead)
                            item->Callee->ExecuteEntryPoint(4, Context, true, Entity);
                    } else {
                        kept.push_back(item);
                        saved.push_back(*item);
                    }
                }
                Queue.resize(std::min(Queue.size(), size_t(ActiveQueueBlock + 1)));
                for (size_t i = 0; i < kept.size(); ++i) {
                    *kept[i] = saved[i];
                    Queue.push_back(kept[i]);
                }
            } else {
                interaction->Cancelled = true;
                // DVD 0045d764 leaves the active record priority unchanged.
                // Lower the current priority and request the authored cleanup
                // action when no pending record already wakes Idle For Input.
                if (auto avatar = dynamic_cast<VMAvatar*>(Entity))
                    avatar->SetPersonData(VMPersonDataVariable::Priority, 0);
                Entity->SetFlag(VMEntityFlags::InteractionCanceled, true); // routing adapter
                if (!TS1ShouldNotifyIdle()) {
                    auto cancel = Entity->GetAction(33, Entity, Context);
                    if (cancel) {
                        cancel->Args.assign(4, 0);
                        cancel->Priority = int16_t(VMQueuePriority::UserDriven);
                        cancel->Flags |= TTABFlags::TS1HideQueueIcon;
                        EnqueueAction(cancel);
                    }
                }
            }
            return;
        }
        interaction->Cancelled = true;
        //cancel any idle parents after this interaction

        if (interaction->Mode == VMQueueMode::ParentIdle) {
            for (int i = index + 1; i < (int)Queue.size(); i++) {
                if (Queue[i]->Mode == VMQueueMode::ParentIdle) {
                    if (interaction->Mode == VMQueueMode::ParentIdle) { Queue.erase(Queue.begin() + i); i--; }
                    else {
                        Queue[i]->Cancelled = true;
                        Queue[i]->Priority = 0;
                    }
                } else if (Queue[i]->Mode == VMQueueMode::ParentExit) {
                    Queue[i]->Cancelled = true;
                    Queue[i]->Priority = 0;
                }
                //parent exit needs to "appear" like it is cancelled.
            }
        }

        auto canQueueSkip = (interaction->Flags & TTABFlags::MustRun) == 0 || Context->VM->TS1; // TS1: bit 10 is "allow dogs", not must run
        bool inMain = Stack.size() > 0 && !Stack.back()->ActionTree;

        if (canQueueSkip && (index > ActiveQueueBlock || inMain) && (interaction->Mode == VMQueueMode::Normal || (interaction->Flags & TTABFlags::FSODirectControl) > 0)) {
            auto it = std::find(Queue.begin(), Queue.end(), interaction);
            if (it != Queue.end()) Queue.erase(it);
            if (Context->VM->TS1 && interaction->Callee != nullptr) interaction->Callee->ExecuteEntryPoint(4, Context, true, Entity); //queue skipped
        } else {
            Entity->SetFlag(VMEntityFlags::InteractionCanceled, true);
            auto avatar = dynamic_cast<VMAvatar*>(Entity);
            if (avatar != nullptr) avatar->SetPersonData(VMPersonDataVariable::Priority, 0);
        }
    }
}

// TS1(sims): FreeSO — set the new interaction's priority, push it as an interaction frame.
bool VMThread::ExecuteAction(std::shared_ptr<VMQueuedAction> action) {
    auto avatar = dynamic_cast<VMAvatar*>(Entity);
    if (avatar != nullptr) avatar->SetPersonData(VMPersonDataVariable::Priority, action->Priority);
    auto frame = action->ToStackFrame(Entity);
    frame->SpecialResult = VMSpecialResult::Interaction;
    if (!Push(frame)) return false;
    if (avatar && Context->VM->TS1 && !IsCheck && action->Callee) {
        // DVD 0045e888: installing the active interaction resets both signals.
        avatar->SetPersonData(VMPersonDataVariable::MultipleRoutes, 0);
        avatar->SetPersonData(VMPersonDataVariable::RoutingComplete, 0);
    }
    return true;
}

namespace {
#if defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
bool CheckTS1ActionInto(VMThread& thread, const VMQueuedAction* action, TS1ActionCheck check,
                        bool autonomous, bool joining, std::vector<VMPieMenuInteraction>& result) {
    if (!action) return false;
    result.clear();
    auto* choices = &result;
#else
std::unique_ptr<std::vector<VMPieMenuInteraction>> CheckTS1ActionFor(
    VMThread& thread, const std::shared_ptr<VMQueuedAction>& action, TS1ActionCheck check,
    bool autonomous, bool joining) {
    if (!action) return nullptr;
    std::unique_ptr<std::vector<VMPieMenuInteraction>> result(new std::vector<VMPieMenuInteraction>());
    auto* choices = result.get();
#endif
    if (!action->Callee || action->Callee->Dead || action->Callee->GetFlag(VMEntityFlags::Burning)) return {};

    auto* entity = thread.GetEntity();
    auto* context = thread.Context;
    auto avatar = dynamic_cast<VMAvatar*>(entity);
    if (avatar != nullptr && (action->Flags & TTABFlags::FSOSkipPermissions) == 0) //just let everyone use the CSR interactions
    {
        if ((action->Flags & (TTABFlags::TS1AllowCats | TTABFlags::TS1AllowDogs)) > 0) {
            //interaction can only be performed by cats or dogs
            //if (!avatar.IsPet) return null;
            //check we're the correct type
            if (avatar->IsCat() && (action->Flags & TTABFlags::TS1AllowCats) == 0) return {};
            if (avatar->IsDog() && (action->Flags & TTABFlags::TS1AllowDogs) == 0) return {};
        } else if (avatar->IsPet()) return {}; //not allowed

        // The original pending-action check can execute hidden rows queued
        // by scripts, such as the attendant handing over rental equipment.
        if (check != TS1ActionCheck::Queue && (action->Flags & TTABFlags::Debug) != 0) return {};

        const auto age = avatar->GetPersonData(VMPersonDataVariable::PersonsAge);
        const bool child = age > 0 && age < 18;
        if (child && (action->Flags & TTABFlags::TS1NoChild) != 0) return {};
        if (!child && !avatar->IsPet() && (action->Flags & TTABFlags::TS1NoAdult) != 0)
            return {};

        // DVD 458485: the same admission rule applies to menu and autonomy checks.
        if (avatar->GetPersonData(VMPersonDataVariable::PersonType) != 0 &&
            (action->Flags & TTABFlags::AllowVisitors) == 0) {
            const auto lot = context->VM->GetGlobalValue(Utils::VMTS1Neighbourhood::GLOBAL_CURRENT_HOUSE);
            const auto content = FSO::Content::Content::Get();
            auto* neighbourhood = content ? content->Neighborhood.get() : nullptr;
            constexpr auto communityVisitor = static_cast<TTABFlags>(1 << 5);
            const bool allowedOnPublicLot = neighbourhood && lot > 0 &&
                (action->Flags & communityVisitor) != 0 && neighbourhood->GetZoning(lot) != 0;
            if (!allowedOnPublicLot) {
                const auto category = action->Callee->GetValue(VMStackObjectVariable::Category);
                if (!neighbourhood || (category != 4 && category != 7)) return {};
                const auto nid = avatar->GetPersonData(VMPersonDataVariable::NeighborId);
                const auto* inventory = neighbourhood->GetInventoryByNID(nid);
                if (!inventory) return {};
                const auto key = std::find_if(inventory->begin(), inventory->end(), [](const InventoryItem& item) {
                    return item.Type == 0 && item.GUID == 0x3AC022D6; // Hotel key.
                });
                // The original inventory lookup returns the first record's signed count.
                if (key == inventory->end() || key->Count == 0 || key->Count > 0x7fff) return {};
            }
        }
    }
    if (action->CheckRoutine != nullptr) {
#if defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
        auto frame = thread.AcquireCallFrame();
#else
        auto frame = std::make_shared<VMStackFrame>();
#endif
        frame->Caller = entity;
        frame->Callee = action->Callee;
        frame->CodeOwner = action->CodeOwner;
        frame->StackObject = action->StackObject;
        frame->Routine = action->CheckRoutine;
        frame->Args.assign(4, 0);
        if (autonomous) frame->Args[0] = 1;
        // DVD458485: type1 (joining) is the second check argument.
        if (joining) frame->Args[1] = 1;
        const TTABInteraction* checkedInteraction = nullptr;
        if (const auto* table = action->Callee->TreeTable) {
            const auto row = table->InteractionByIndex.find(uint32_t(action->InteractionNumber));
            if (row != table->InteractionByIndex.end()) checkedInteraction = row->second;
        }
        if (VMThread::EvaluateCheck(context, entity, frame, nullptr, choices, checkedInteraction) != VMPrimitiveExitCode::RETURN_TRUE) return {};
    }
#if defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
    return true;
}

std::unique_ptr<std::vector<VMPieMenuInteraction>> CheckTS1ActionFor(
    VMThread& thread, const std::shared_ptr<VMQueuedAction>& action, TS1ActionCheck check,
    bool autonomous, bool joining) {
    auto result = std::make_unique<std::vector<VMPieMenuInteraction>>();
    if (!CheckTS1ActionInto(thread, action.get(), check, autonomous, joining, *result)) return nullptr;
    return result;
}
}

bool VMThread::CanPrepareChoices(const VM& machine) {
    return PortablePersonCheck && machine.PortableAtomicOwners && machine.PortableBudgetActive &&
        !machine.OnTraceInstruction && !machine.OnTraceFrameReturn;
}

bool VMThread::CheckPreparedChoice(const VMQueuedAction* action, bool joining,
                                   std::vector<VMPieMenuInteraction>& result) {
    return CheckTS1ActionInto(*this, action, TS1ActionCheck::Choice, true, joining, result);
}
#else
    return result;
}
}
#endif

std::unique_ptr<std::vector<VMPieMenuInteraction>> VMThread::CheckTS1Action(std::shared_ptr<VMQueuedAction> action, bool autonomous, bool joining) {
    return CheckTS1ActionFor(*this, action, TS1ActionCheck::Choice, autonomous, joining);
}

std::unique_ptr<std::vector<VMPieMenuInteraction>> VMThread::CheckAction(std::shared_ptr<VMQueuedAction> action, bool autonomous) {
    // 1. check action flags for permissions (if we are avatar)
    // 2. run check tree

    // rules:
    // Dogs/Cats means people CANNOT use these interactions. (DogsFlag|CatsFlag & IsDog|IsCat)

    // When Allow Object Owner is OFF it disallows the object owner, otherwise no effect
    // Visitors, Roommates, Ghosts have this same negative effect.
    // Friends apprars to override Owner, Visitors, Roommates

    // Allow CSRs:positive effect.

    if (action == nullptr) return nullptr;
    if (Context->VM->TS1) return CheckTS1Action(action, autonomous); // TS1(sims): FreeSO
    std::unique_ptr<std::vector<VMPieMenuInteraction>> result(new std::vector<VMPieMenuInteraction>());

    auto avatarEnt = dynamic_cast<VMAvatar*>(Entity);
    if (((action->Flags & TTABFlags::MustRun) == 0) && avatarEnt != nullptr && ((action->Flags2 & TSOFlags::AllowCSRs) == 0)) //just let everyone use the CSR interactions
    {
        auto avatar = avatarEnt;

        if (avatar->GetSlot(0) != nullptr && (action->Flags | TTABFlags::TSOAvailableCarrying) == 0) return nullptr;

        if ((action->Flags & (TTABFlags::TS1AllowCats | TTABFlags::TS1AllowDogs)) > 0) {
            //interaction can only be performed by cats or dogs
            if (!avatar->IsPet()) return nullptr;
            //check we're the correct type
            if (avatar->IsCat() && (action->Flags & TTABFlags::TS1AllowCats) == 0) return nullptr;
            if (avatar->IsDog() && (action->Flags & TTABFlags::TS1AllowDogs) == 0) return nullptr;
        }
        else if (avatar->IsPet()) return nullptr; //not allowed

        if ((action->Flags & TTABFlags::TSOIsRepair) > 0) return nullptr;

        auto avaState = (VMTSOAvatarState*)avatar->TSOState();
        auto calleeObjState = (dynamic_cast<VMGameObject*>(action->Callee) == nullptr) ? nullptr : (VMTSOObjectState*)action->Callee->TSOState();
        TSOFlags tsoState = (TSOFlags)(
            (int64_t)((calleeObjState == nullptr || avatar->PersistID == calleeObjState->OwnerID) ? TSOFlags::AllowObjectOwner : (TSOFlags)0)
            | (int64_t)((avaState->Permissions == VMTSOAvatarPermissions::Visitor) ? TSOFlags::AllowVisitors : (TSOFlags)0)
            | (int64_t)((avaState->Permissions >= VMTSOAvatarPermissions::Roommate) ? TSOFlags::AllowRoommates : (TSOFlags)0)
            | (int64_t)((avaState->Permissions == VMTSOAvatarPermissions::Admin) ? TSOFlags::AllowCSRs : (TSOFlags)0)
            | (int64_t)((avatar->GetPersonData(VMPersonDataVariable::IsGhost) > 0) ? TSOFlags::AllowGhost : (TSOFlags)0)
            | (int64_t)TSOFlags::AllowFriends);
        TSOFlags tsoCompare = action->Flags2;
        //if flags are empty apart from "Non-Empty", force everything but visitor. (a kind of default state)
        if (tsoCompare == (int)TSOFlags::NonEmpty) tsoCompare |= TSOFlags::AllowFriends | TSOFlags::AllowRoommates | TSOFlags::AllowObjectOwner;

        //DEBUG: enable debug interction for all roommates. change to only CSRs for production!
        if ((action->Flags & TTABFlags::Debug) > 0) {
            // if ((tsoState & TSOFlags.AllowRoommates) > 0)
            //   return result; //do not bother running check
            //else
            return nullptr; //disable debug for everyone else.
        }

        if ((action->Flags & TTABFlags::TSOAvailableWhenDead) > 0) tsoCompare |= TSOFlags::AllowGhost;
        if ((action->Flags & TTABFlags::AllowVisitors) > 0) tsoCompare |= TSOFlags::AllowVisitors; //wrong???????

        auto posMask = (TSOFlags::AllowObjectOwner);
        if (((tsoState & posMask) & (tsoCompare & posMask)) == 0) {
            //NEGATIVE EFFECTS:
            auto negMask = (TSOFlags::AllowVisitors | TSOFlags::AllowRoommates | TSOFlags::AllowGhost);

            auto negatedFlags = (TSOFlags)((~tsoCompare) & negMask);
            if ((negatedFlags & tsoState) > 0) return nullptr; //we are disallowed
            //if ((tsoCompare & TSOFlags.AllowCSRs) > 0) return null; // && (tsoState & TSOFlags.AllowCSRs) == 0
        }
    }
    if (((action->Flags & TTABFlags::MustRun) == 0 || ((action->Flags & TTABFlags::TSORunCheckAlways) > 0))
        && action->CheckRoutine != nullptr) {
        auto frame = std::make_shared<VMStackFrame>();
        frame->Caller = Entity;
        frame->Callee = action->Callee;
        frame->CodeOwner = action->CodeOwner;
        frame->StackObject = action->StackObject;
        frame->Routine = action->CheckRoutine;
        frame->Args.assign(4, 0);
        if (autonomous) frame->Args[0] = 1;
        if (EvaluateCheck(Context, Entity, frame, nullptr, result.get()) != VMPrimitiveExitCode::RETURN_TRUE) return nullptr;
    }

    return result;
}

}}}
