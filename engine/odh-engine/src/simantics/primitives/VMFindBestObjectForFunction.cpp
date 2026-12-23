// FSO.SimAntics.Engine.Primitives.VMFindBestObjectForFunction (primitives/VMFindBestObjectForFunction.cs)
/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
#include "simantics/primitives/VMFindBestObjectForFunction.h"
#include <cstring>
#include <cmath>
#include <climits>
#include <memory>
#include <algorithm>
#include "common/TS1/TS1AutonomyFloat.h"
#include "common/VitaLotTrace.h"
#include "content/ContentManager.h"
#include "core/io.h"
#include "world/model/LotTilePos.h"
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMThread.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/model/VMBHAVOwnerPair.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"

namespace FSO { namespace SimAntics { namespace Primitives {
using namespace FSO::SimAntics::Engine;
using FSO::SimAntics::Model::VMStackObjectVariable;
using FSO::LotView::Model::LotTilePos;

std::unordered_set<uint32_t> VMFindBestObjectForFunction::SurfaceFunctions = {
    14, 18, 20, 25
};

const std::array<uint32_t, 15> VMFindBestObjectForFunction::FunctionToEntryPoint = {
    18, //prepare food
    19, //cook food
    20, //flat surface
    21, //dispose
    22, //eat
    23, //pick up from slot
    24, //wash dish
    25, //eating surface
    26, //sit
    27, //stand
    14, //serving surface
    28, //clean
    16, //gardening
    17, //wash hands
    29 //repair
};

const std::array<VMStackObjectVariable, 15> VMFindBestObjectForFunction::ScoreVar = {
    VMStackObjectVariable::PrepValue,
    VMStackObjectVariable::CookValue,
    VMStackObjectVariable::SurfaceValue,
    VMStackObjectVariable::DisposeValue,
    VMStackObjectVariable::Invalid,
    VMStackObjectVariable::Invalid,
    VMStackObjectVariable::WashDishValue,
    VMStackObjectVariable::EatingSurfaceValue,
    VMStackObjectVariable::Invalid, //sit, may score using comfort value?
    VMStackObjectVariable::Invalid,
    VMStackObjectVariable::ServingSurfaceValue,
    VMStackObjectVariable::Invalid,
    VMStackObjectVariable::GardeningValue,
    VMStackObjectVariable::WashHandsValue,
    VMStackObjectVariable::Invalid
};

namespace {

using FSO::Common::TS1::AutonomyFloat::Round;
#if defined(__vita__)
using FSO::Common::VitaLotTrace::FunctionalSearchScope;
#else
struct FunctionalSearchScope {
    FunctionalSearchScope(unsigned, unsigned, bool) {}
    void Candidate() {}
    void Eligible() {}
    uint64_t BeginCheck() { return 0; }
    void EndCheck(uint64_t) {}
    uint64_t BeginInUse() { return 0; }
    void EndInUse(uint64_t) {}
};
#endif


float FunctionalDistance(const VMEntity& caller, const VMEntity& candidate) {
    using FSO::Files::Formats::IFF::Chunks::OBJDType;
    if (candidate.Object->OBJ->ObjectType == OBJDType::SimType) return 0.f;
    const auto position = [](const VMEntity& entity) {
        const auto pos = entity.Position();
        // The DVD uses (-16, -16) rather than the engine's int16 sentinel.
        return pos == LotTilePos::OUT_OF_WORLD ? LotTilePos(-16, -16, pos.Level) : pos;
    };
    const auto from = position(caller);
    const auto to = position(candidate);
    const int64_t x = int32_t(to.x) - from.x;
    const int64_t y = int32_t(to.y) - from.y;
    const float z = float((int(to.Level) - from.Level) * 20);
    const float flat = Round(Round(float(x*x + y*y)) / 256.f);
    return Round(std::sqrt(Round(flat + Round(z*z))));
}

VMPrimitiveExitCode FindUnfilteredTS1Function(VMStackFrame& context, size_t entryIndex,
                                            VMStackObjectVariable scoreVariable, FunctionalSearchScope& trace) {
    auto* vm = context.VM();
    auto* caller = context.Caller;
    auto* globals = FSO::Content::Content::Get()->WorldObjectGlobals.get();
    globals->InitCurves();
    const auto attenuation = globals->Autonomy.FunctionalDistanceAttenuation;
    // DVD 44f2ff follows the manager's linked order and retains the first
    // candidate at an equal score. Older profiles can lack that order.
    const auto candidates = vm->TS1ObjectManagerOrderKnown ? vm->TS1ObjectManagerOrder : vm->Entities;
    VMEntity* best = nullptr;
    float bestScore = 0.f;
    for (auto* candidate : candidates) {
        trace.Candidate();
        if (!candidate || candidate->Dead || candidate->GhostImage || !candidate->Object ||
            !candidate->Object->OBJ || candidate->EntryPoints.size() <= entryIndex) continue;
        if (candidate->GetValue(VMStackObjectVariable::LockoutCount) > 0 ||
            candidate->GetFlag(VMEntityFlags::Burning)) continue;
        const auto entry = candidate->EntryPoints[entryIndex];
        if (entry.ActionFunction == 0) continue;
        trace.Eligible();

        const auto initialScore = candidate->GetValue(scoreVariable);
        // An object check can reject the candidate or change its score. The
        // caller retains the last value written during the scan.
        caller->SetValue(VMStackObjectVariable::FunctionScore, initialScore);
        if (initialScore == 0) continue;
        if (entry.ConditionFunction != 0) {
            const auto behavior = candidate->GetBHAVWithOwner(entry.ConditionFunction, vm->Context);
            if (!behavior) continue;
            auto check = std::make_shared<VMStackFrame>();
            check->Caller = caller;
            check->Callee = candidate;
            check->StackObject = candidate;
            check->StackObjectRawID = candidate->ObjectID;
            check->CodeOwner = behavior->owner;
            check->Routine = vm->Assemble(behavior->bhav);
            auto& thread = *context.Thread;
            const auto argumentCount = size_t(check->Routine->Arguments);
            if (argumentCount > thread.TempRegisters.size()) continue;
            check->Args.assign(std::max<size_t>(4, argumentCount), 0);
            std::copy_n(thread.TempRegisters.begin(), argumentCount, check->Args.begin());
            const auto checkStart = trace.BeginCheck();
            const bool accepted = thread.IsCheck
                ? VMThread::EvaluateCheck(vm->Context, caller, check) == VMPrimitiveExitCode::RETURN_TRUE
                : thread.RunTS1SynchronousCall(std::move(check));
            trace.EndCheck(checkStart);
            if (!accepted) continue;
        }
        const auto score = caller->GetValue(VMStackObjectVariable::FunctionScore);
        if (score == 0 || candidate->Dead) continue;
        auto distance = FunctionalDistance(*caller, *candidate);
        // Cleaning discounts distances over one tile in the DVD.
        if (scoreVariable == VMStackObjectVariable::DirtyLevel && distance > 1.f)
            distance = Round(distance * 0.5f);
        const auto penalty = Round(attenuation * distance);
        const auto weighted = std::max(1.f, Round(float(score) - penalty));
        if (weighted > bestScore) {
            bestScore = weighted;
            best = candidate;
        }
    }
    if (!best || best->Dead) return VMPrimitiveExitCode::GOTO_FALSE;
    context.StackObject = best;
    context.StackObjectRawID = best->ObjectID;
    return VMPrimitiveExitCode::GOTO_TRUE;
}

} // namespace

VMPrimitiveExitCode VMFindBestObjectForFunction::Execute(VMStackFrame* context, VMPrimitiveOperand* args) {
    auto operand = static_cast<VMFindBestObjectForFunctionOperand*>(args);
    // DVD 44f2ff uses the same unfiltered search for cooking, flat surfaces,
    // disposal, washing, dining, cleaning, gardening and repair. A zero score
    // excludes the object before its authored check is consulted.
    const auto function = operand->Function;
    const bool unfiltered = context->VM()->TS1 && (operand->Flags & 0x0f) == 0 &&
        (function == 11 || function == 14 || function == 1 || function == 2 ||
         function == 3 || function == 6 || function == 7 || function == 12);
    FunctionalSearchScope trace(function, operand->Flags, unfiltered);
    if (unfiltered) {
        if (function == 11)
            return FindUnfilteredTS1Function(*context, FunctionToEntryPoint[function],
                                            VMStackObjectVariable::DirtyLevel, trace);
        if (function == 14)
            return FindUnfilteredTS1Function(*context, FunctionToEntryPoint[function],
                                            VMStackObjectVariable::RepairState, trace);
        return FindUnfilteredTS1Function(*context, FunctionToEntryPoint[function], ScoreVar[function], trace);
    }

    auto& entities = context->VM()->Entities;

    int32_t bestScore = INT_MIN;
    VMEntity* bestObj = nullptr;

    // C# array indexing throws IndexOutOfRangeException; .at() throws std::out_of_range.
    auto entry = VMFindBestObjectForFunction::FunctionToEntryPoint.at(operand->Function);
    const auto flags=operand->Flags;
    // TheSimsVita rejects the wrong side of a room and zero functional
    // scores before evaluating a check BHAV. This is especially important
    // for the Vacation janitor's outside-clean search. Flag 8 names a
    // separate room reference; retain the established path for it.
    const bool portableFiltered=context->VM()->TS1 && PortableFilteredSearch &&
        (flags&7) && !(flags&8);
    const auto scoreVariable=function==11?VMStackObjectVariable::DirtyLevel:
        function==14?VMStackObjectVariable::RepairState:ScoreVar[function];
    const auto myRoom=portableFiltered && !(flags&3) && (flags&4)?
        context->VM()->Context->GetRoomAt(context->Caller->Position()):0;
    for (size_t i = 0; i < entities.size(); i++) {
        trace.Candidate();
        auto ent = entities[i];
        if (portableFiltered) {
            const auto position=ent->Position();
            if (ent->Dead || ent->GhostImage || position==LotTilePos::OUT_OF_WORLD) continue;
            auto& vmContext=*context->VM()->Context;
            const auto room=vmContext.GetRoomAt(position);
            const bool outside=room==0 || (room<vmContext.RoomInfo.size() && vmContext.RoomInfo[room].Room.IsOutside);
            if ((flags&3) && ((flags&1)?!outside:outside)) continue;
            if (!(flags&3) && (flags&4) && room!=myRoom) continue;
            if (scoreVariable!=VMStackObjectVariable::Invalid && ent->GetValue(scoreVariable)==0) continue;
        }
        if (ent->ObjectData[(int)VMStackObjectVariable::LockoutCount] > 0) continue; //this object is not important!!!
        if (ent->EntryPoints.at(entry).ActionFunction != 0) {
            trace.Eligible();
            // FIX(sims): Unleashed's Sycamore/Willow tree parts list their *init* tree ('init Bottom') as both the
            // condition and the action of 'wash hands' (OBJf entry 17). Evaluated as a check with me = the Sim, it ran
            // the tree's init on the Sim (placement flags lost 'on floor', movement/flags changed): after washing hands
            // nearby, Ginia Kat could not snap off the toilet ('number1' snap -> NotAllowedOnFloor) and starved upstairs.
            // A function whose condition is the object's own init tree is not a real function: skip it.
            if (ent->EntryPoints[entry].ConditionFunction != 0 && !ent->EntryPoints.empty()
                && ent->EntryPoints[entry].ConditionFunction == ent->EntryPoints[0].ActionFunction) continue;
            bool Execute;
            if (ent->EntryPoints[entry].ConditionFunction != 0) {

                auto Behavior = ent->GetBHAVWithOwner(ent->EntryPoints[entry].ConditionFunction, context->VM()->Context);
                if (Behavior != nullptr) {
                    auto frame = std::make_shared<VMStackFrame>();
                    frame->Caller = context->Caller;
                    frame->Callee = ent;
                    frame->CodeOwner = Behavior->owner;
                    frame->StackObject = ent;
                    frame->Routine = context->VM()->Assemble(Behavior->bhav);
                    frame->Args = std::vector<int16_t>(4, 0);
                    const auto checkStart = trace.BeginCheck();
                    auto test = VMThread::EvaluateCheck(context->VM()->Context, context->Caller, frame);

                    trace.EndCheck(checkStart);
                    Execute = (test == VMPrimitiveExitCode::RETURN_TRUE);
                } else Execute = true;

            } else if (SurfaceFunctions.count(entry) > 0) {
                //ts1: surface functions that have no check tree rely on the engine to check there is nothing in slot 0.
                Execute = ent->GetSlot(0) == nullptr;
            } else {

                Execute = true;
            }

            if (Execute) {
                const auto inUseStart = trace.BeginInUse();
                const bool inUse = ent->IsInUse(context->VM()->Context, true);
                trace.EndInUse(inUseStart);
                if (inUse) continue;

                //calculate the score for this object.
                int32_t score = 0;
                if (ScoreVar[operand->Function] != VMStackObjectVariable::Invalid) {
                    score = ent->GetValue(ScoreVar[operand->Function]);
                    if (ScoreVar[operand->Function] == VMStackObjectVariable::DirtyLevel && score < 800) continue; //only clean "dirty" things.
                }

                LotTilePos posDiff = ent->Position() - context->Caller->Position();
                score -= (int32_t)std::sqrt((double)(posDiff.x * posDiff.x + posDiff.y * posDiff.y + (posDiff.Level * posDiff.Level * 900 * 256))) / 3;

                if (score > bestScore) {
                    bestScore = score;
                    bestObj = ent;
                }
            }
        }
    }

    if (bestObj != nullptr) {
        context->StackObject = bestObj;
        return VMPrimitiveExitCode::GOTO_TRUE;
    } else return VMPrimitiveExitCode::GOTO_FALSE; //couldn't find an object! :'(
}

void VMFindBestObjectForFunctionOperand::Read(const uint8_t* bytes) {
    st::Reader io(bytes, OPERAND_SIZE, st::Endian::Little);
    Function = io.u16();
    Flags = bytes[6];
}

void VMFindBestObjectForFunctionOperand::Write(uint8_t* bytes) {
    st::Writer io(st::Endian::Little);
    io.WriteUInt16(Function);
    auto& a = io.ToArray();
    std::memcpy(bytes, a.data(), std::min(a.size(), OPERAND_SIZE));
    bytes[6] = Flags;
}

}}}
