// SPDX-License-Identifier: MPL-2.0
// Literal original-PC manager/Sleep/wake cases, without commercial assets.
#include "common/TS1TickPolicy.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMPrimitiveRegistration.h"
#include "simantics/engine/VMMemory.h"
#include "simantics/engine/VMSimanticsException.h"
#include "simantics/primitives/VMSleep.h"
#include "simantics/primitives/VMBreakPoint.h"
#include "simantics/primitives/VMExpression.h"
#include "simantics/primitives/VMNotifyOutOfIdle.h"
#include "simantics/primitives/VMSetBalloonHeadline.h"
#include "simantics/model/VMRuntimeHeadline.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/BHAV.h"
#include <algorithm>
#include <array>
#include <memory>
#include <vector>
#include <cstdio>
#include <stdexcept>
using namespace FSO::SimAntics;
using namespace FSO::SimAntics::Engine;
using namespace FSO::SimAntics::Primitives;
static int checks=0;
static void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);++checks;}
// Test-only access to the existing half-frame adapter flag; no product API.
template<class Tag,typename Tag::Type Member>struct Access{friend typename Tag::Type field(Tag){return Member;}};
struct AlternateField{using Type=bool VM::*;friend Type field(AlternateField);};
template struct Access<AlternateField,&VM::AlternateTick>;
struct CountedObject : VMGameObject {
    int visits=0;bool DrawRandom=false;uint64_t LastRandom=0;
    std::function<void()> OnVisit;
    explicit CountedObject(FSO::Content::GameObject* def):VMGameObject(def,nullptr){}
    void Tick() override {
        ++visits;
        if(DrawRandom) LastRandom=Thread->Context->NextRandom(97);
        if(OnVisit) OnVisit();
    }
};

struct CountedAvatar:VMAvatar {
    int visits=0;
    explicit CountedAvatar(FSO::Content::GameObject* def):VMAvatar(def){}
    void Tick()override{++visits;VMAvatar::Tick();}
};
struct SleepingObject:VMGameObject {
    int visits=0;
    explicit SleepingObject(FSO::Content::GameObject* def):VMGameObject(def,nullptr){}
    void Tick()override{++visits;VMGameObject::Tick();}
};
struct CountedSound:FSO::HIT::HITSound {
    int updates=0;
    bool Tick()override{return true;}
    void SetVolume(float volume,float pan)override{++updates;HITSound::SetVolume(volume,pan);}
    void Pause()override{}void Resume()override{}void Dispose()override{}
};

// The portable profile changes when an ordinary owner may continue, while
// desktop dispatch, atomic check trees and the game-clock boundary remain
// observable through the same scheduler.
struct PortableLongPrimitive : VMPrimitiveHandler {
    int& Count;
    explicit PortableLongPrimitive(int& count) : Count(count) {}
    VMPrimitiveExitCode Execute(VMStackFrame*, VMPrimitiveOperand*) override {
        return ++Count == 40001 ? VMPrimitiveExitCode::RETURN_TRUE : VMPrimitiveExitCode::CONTINUE;
    }
};
struct PortableActor : VMGameObject {
    explicit PortableActor(FSO::Content::GameObject* def) : VMGameObject(def, nullptr) {}
    void Tick() override {
        if (Thread && !Thread->Stack.empty()) VMEntity::Tick();
    }
};

static void portablePacingContracts(FSO::Content::GameObject& object) {
    for (int arm = 0; arm < 5; ++arm) {
        VMContext context(nullptr);
        VM vm(&context, nullptr);
        vm.TS1 = true;
        vm.GlobalState.resize(64, 0);
        vm.GlobalState[10] = 7;
        context.Architecture(std::make_unique<VMArchitecture>(8, 8, nullptr, &context));
        context.Architecture()->Rooms[0].Map.assign(64, 0);
        context.RoomInfo.resize(1);
        int count = 0, observed = -1;
        auto* primitive = new VMPrimitiveRegistration(new PortableLongPrimitive(count));
        primitive->Opcode = 200;
        context.AddPrimitive(primitive);
        PortableActor actor(&object);
        CountedObject observer(&object);
        actor.ObjectID = 1;
        observer.ObjectID = 2;
        actor.Thread = std::make_unique<VMThread>(&context, &actor, 8);
        observer.Thread = std::make_unique<VMThread>(&context, &observer, 8);
        actor.TS1SchedulerState = observer.TS1SchedulerState = 0x1ffff;
        observer.OnVisit = [&] { observed = count; };
        VMRoutine routine;
        routine.ID = 4096;
        auto& instruction = routine.Instructions.emplace_back();
        instruction.Opcode = 200;
        instruction.TruePointer = 254;
        instruction.FalsePointer = 255;
        auto frame = std::make_shared<VMStackFrame>();
        frame->Thread = actor.Thread.get();
        frame->Caller = frame->Callee = &actor;
        frame->CodeOwner = &object;
        frame->Routine = &routine;
        actor.Thread->Stack.push_back(frame);
        vm.Entities = {&actor, &observer};
        const auto start = context.Clock->Ticks;
        auto pass = [&](double budget) {
            vm.BeginPortableOwnerBudget(budget);
            vm.InternalTick();
            vm.EndPortableOwnerBudget();
        };
        if (arm == 0) {
            vm.InternalTick();
            check(count == 40001 && observed == 40001 && actor.Thread->Stack.empty() &&
                  context.Clock->Ticks == start + 1 && !vm.PortablePacing.InstructionSlices,
                  "desktop ordinary tick retains its original uninterrupted result");
        } else if (arm == 1) {
            pass(10000);
            check(count == 20000 && observed == 20000 && actor.Thread->Stack.back() == frame &&
                  frame->InstructionPointer == 0 && context.Clock->Ticks == start + 1,
                  "portable instruction slice retains the ordinary frame and next IP");
            pass(10000);
            check(count == 40000 && observed == 40000 && context.Clock->Ticks == start + 2,
                  "portable instruction continuation resumes on the next game tick");
            pass(10000);
            check(count == 40001 && observed == 40001 && actor.Thread->Stack.empty() &&
                  vm.PortablePacing.InstructionSlices == 2 && context.Clock->Ticks == start + 3,
                  "portable continuation completes exactly once without dropping instructions");
        } else if (arm == 2) {
            pass(0);
            check(count == 0 && observed == -1 && vm.PortableOwnerSweepPending() &&
                  context.Clock->Ticks == start && vm.PortablePacing.TimeSlices == 1,
                  "expired portable budget suspends inside the owner sweep before the clock advances");
            vm.GlobalState[17] = 1;
            vm.InternalTick();
            check(observed == -1 && vm.PortableOwnerSweepPending() && context.Clock->Ticks == start,
                  "restricted pause does not consume the pending ordinary sweep");
            vm.GlobalState[17] = 0;
            check(vm.FinishPortableOwnerSweep() && observed == 0 && count == 0 &&
                  context.Clock->Ticks == start + 1 && !vm.PortableOwnerSweepPending(),
                  "save boundary completes the remaining owner slots without repeating the first slot");
            pass(10000);
            check(count == 20000 && observed == 20000 && context.Clock->Ticks == start + 2,
                  "an instruction deferred by the expired frame budget runs on the next tick");
        } else {
            // The host expires during a visit longer than the old instruction slice.
            // It must see the entire visit, including the final instruction, once.
            int polls = 0;
            vm.BeginPortableOwnerPass([&] {
                ++polls;
                check(count == 40001 && actor.Thread->Stack.empty(),
                      "a host deadline is checked only after the current owner completes");
                return true;
            });
            vm.InternalTick();
            vm.EndPortableOwnerBudget();
            check(polls == 1 && observed == -1 && observer.visits == 0 &&
                  vm.PortableOwnerSweepPending() && context.Clock->Ticks == start &&
                  !vm.PortablePacing.InstructionSlices && !vm.PortablePacing.TimeSlices,
                  "an expired deadline leaves the next owner pending on the same tick");
            if (arm == 3) {
                vm.BeginPortableOwnerPass([] { return true; });
                vm.InternalTick();
                vm.EndPortableOwnerBudget();
            } else {
                check(vm.FinishPortableOwnerSweep(), "finish a pending sweep before save");
            }
            check(count == 40001 && observed == 40001 && observer.visits == 1 &&
                  context.Clock->Ticks == start + 1 && !vm.PortableOwnerSweepPending(),
                  "resume or save observes the completed owner exactly once");
        }
        vm.Entities.clear();
    }
}

static void portableCountdown(FSO::Content::GameObject& object) {
    auto& fast = FSO::Common::TS1TickPolicy::SilentCountdown;
    const bool previous = fast;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    auto& prefetch = FSO::Common::TS1TickPolicy::PrefetchOwners;
    const bool priorPrefetch = prefetch;
#endif
    for (bool enabled : {false, true}) {
        fast = enabled;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        prefetch = enabled;
#endif
        VMContext context(nullptr);
        VM vm(&context, nullptr);
        vm.TS1 = true;
        vm.GlobalState.resize(64, 0);
        vm.GlobalState[10] = 7;
        context.Architecture(std::make_unique<VMArchitecture>(8, 8, nullptr, &context));
        context.Architecture()->Rooms[0].Map.assign(64, 0);
        context.RoomInfo.resize(1);
        std::vector<std::unique_ptr<CountedObject>> owners;
        for (int id = 1; id <= 34; ++id) {
            auto& obj = owners.emplace_back(std::make_unique<CountedObject>(&object));
            obj->ObjectID = id;
            obj->Thread = std::make_unique<VMThread>(&context, obj.get(), 8);
            obj->TS1SchedulerState = 0x50002;
            vm.Entities.push_back(obj.get());
        }
        auto sound = std::make_shared<CountedSound>();
        sound->AddOwner(3);
        Model::Sound::VMSoundEntry entry;
        entry.Sound = sound;
        owners[2]->SoundThreads.push_back(entry);
        VM::UseWorld(true);
        const auto tick = context.Clock->Ticks;
        for (int last : {3, 16, 32, 34}) {
            vm.BeginPortableOwnerPass([] { return true; });
            vm.InternalTick();
            vm.EndPortableOwnerBudget();
            check(vm.PortableOwnerSweepPending() == (last < 34) &&
                  context.Clock->Ticks == tick + (last == 34), "pass advances clock only at completion");
            check(sound->updates == 1, "sleeping audio owner serviced once across resumes");
            for (const auto& obj : owners)
                check(!obj->visits && obj->TS1SchedulerState == (obj->ObjectID <= last ? 0x10001u : 0x50002u),
                      "resume preserves unvisited breakpoints and decrements each owner once");
        }
        vm.Entities.clear();
        VM::UseWorld(false);
    }
    fast = previous;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    prefetch = priorPrefetch;
#endif
}

static void countdownSoundContracts(VM& vm,VMContext& context,FSO::Content::GameObject& object){
    CountedObject actor(&object);actor.ObjectID=1;actor.Thread=std::make_unique<VMThread>(&context,&actor,16);
    auto sound=std::make_shared<CountedSound>();sound->AddOwner(actor.ObjectID);
    Model::Sound::VMSoundEntry entry;entry.Sound=sound;actor.SoundThreads.push_back(entry);
    auto dead=std::make_shared<CountedSound>();dead->Dead=true;entry.Sound=dead;actor.SoundThreads.push_back(entry);
    VMSetBalloonHeadlineOperand balloon;balloon.Duration=5;
    actor.Headline=std::make_unique<Model::VMRuntimeHeadline>(balloon,&actor,nullptr,0);
    actor.SetValue(Model::VMStackObjectVariable::LockoutCount,4);
    vm.TS1=true;vm.GlobalState[17]=0;vm.GlobalState[19]=0;vm.GlobalState[10]=7;vm.Entities={&actor};
    VM::UseWorld(true); // The fake sound has no device, mixer, renderer or World.
    actor.TS1SchedulerState=0x10002;vm.InternalTick();
    check(sound->updates==1&&actor.SoundThreads.size()==1&&actor.visits==0&&actor.TS1SchedulerDelay()==1,
        "eligible countdown retains existing sound maintenance and dead-entry cleanup without virtual Tick");
    check(actor.Headline->Duration==5&&actor.GetValue(Model::VMStackObjectVariable::LockoutCount)==4,
        "countdown audio maintenance cannot age headlines or authored lockout state");
    for(uint32_t word:{0x80002u,0x20002u}){
        actor.TS1SchedulerState=word;const auto updates=sound->updates;vm.InternalTick();
        check(sound->updates==updates&&actor.visits==0&&actor.TS1SchedulerState==word,
            "disabled countdown never receives sound maintenance");
    }
    vm.GlobalState[17]=1;
    for(uint32_t word:{0x10002u,0x20002u,0x80002u}){
        actor.TS1SchedulerState=word;const auto updates=sound->updates;vm.InternalTick();
        check(sound->updates==updates&&actor.visits==0&&actor.TS1SchedulerState==word,
            "restricted-ineligible countdown never receives audio or scheduling work");
    }
    actor.TS1SchedulerState=0x30002;const auto updates=sound->updates;vm.InternalTick();
    check(sound->updates==updates+1&&actor.visits==0&&actor.TS1SchedulerDelay()==1,
        "restricted enabled-independent countdown retains audio only");
    actor.Dead=true;actor.TS1SchedulerState=0x30002;vm.InternalTick();
    check(sound->updates==updates+1&&actor.TS1SchedulerDelay()==2,"dead owners cannot enter countdown audio maintenance");
    actor.Dead=false;actor.TS1SchedulerState=0x30000;vm.InternalTick();
    check(actor.visits==1&&sound->updates==updates+1,"admitted object uses its virtual Tick without duplicate pre-Tick audio");
    vm.TS1=false;actor.TS1SchedulerState=0x80002;vm.InternalTick();
    check(actor.visits==2&&sound->updates==updates+1&&actor.TS1SchedulerState==0x80002,
        "non-TS1 owner never enters the countdown audio adapter");
    vm.TS1=true;VM::UseWorld(false);vm.Entities.clear();vm.GlobalState[17]=0;
}

static void rearmHeadlineContracts(VM& vm,VMContext& context,FSO::Content::GameObject& object){
    using Model::VMStackObjectVariable;
    using Scopes::VMVariableScope;
    using FSO::SimAntics::Engine::Utils::VMMemory;
    using FSO::Files::Formats::IFF::Chunks::OBJDType;
    vm.TS1=true;vm.GlobalState[17]=0;vm.GlobalState[19]=0;vm.GlobalState[10]=7;
    Model::VMNullHeadlineProvider provider;vm.Headline=&provider;
    const auto originalType=object.OBJ->ObjectType;object.OBJ->ObjectType=OBJDType::Normal;
    SleepingObject actor(&object);actor.ObjectID=1;
    actor.Thread=std::make_unique<VMThread>(&context,&actor,16);
    VMRoutine routine;
    auto& wait=routine.Instructions.emplace_back();wait.Opcode=0;wait.TruePointer=1;wait.FalsePointer=255;
    wait.Operand=std::make_unique<VMSleepOperand>();
    auto& end=routine.Instructions.emplace_back();end.Opcode=2;end.TruePointer=254;end.FalsePointer=255;
    auto expression=std::make_unique<VMExpressionOperand>();expression->Operator=VMExpressionOperator::Assign;
    expression->LhsOwner=VMVariableScope::Temps;expression->LhsData=0;
    expression->RhsOwner=VMVariableScope::Literal;expression->RhsData=42;end.Operand=std::move(expression);
    auto frame=std::make_shared<VMStackFrame>();frame->Caller=&actor;frame->Callee=&actor;
    frame->Routine=&routine;frame->Thread=actor.Thread.get();frame->Args={8,99};
    actor.Thread->Stack={frame};vm.Entities={&actor};
    auto tick=[&]{vm.InternalTick();};
    const auto start=context.Clock->Ticks;
    tick();check(actor.TS1SchedulerDelay()==7&&frame->Args[0]==8&&actor.visits==1,"eligible Sleep must arm counter-1 without changing its frame argument");
    for(int i=0;i<3;++i)tick();
    check(actor.TS1SchedulerDelay()==4&&frame->Args[0]==8&&actor.visits==1,"dormant object skips the complete Tick while its manager delay ages");
    VMSetBalloonHeadline headline;VMSetBalloonHeadlineOperand balloon;balloon.Duration=3;balloon.Index=1;
    check(headline.Execute(frame.get(),&balloon)==VMPrimitiveExitCode::GOTO_TRUE&&
        actor.TS1SchedulerDelay()==-2&&frame->Args[0]==4&&actor.Headline->Duration==3,"OP41 wakes suspended Sleep and retains its residual rather than its original duration");
    tick();check(frame->Args[0]==3&&actor.Headline->Duration==2&&actor.TS1SchedulerDelay()==-2,"finite headline keeps ordinary Sleep and lifetime updates running together");
    tick();check(frame->Args[0]==2&&actor.Headline->Duration==1,"headline duration is unchanged");
    tick();check(frame->Args[0]==1&&!actor.Headline&&actor.TS1SchedulerDelay()==-2,"expiry happens after this visit's Sleep, without an early rearm");
    tick();check(frame->Args[0]==1&&actor.TS1SchedulerDelay()==0,"first visit after expiry rearms even a one-tick residual");
    tick();check(frame->Args[0]==0&&actor.TS1SchedulerDelay()==-1&&actor.Thread->Stack.empty()&&
        actor.Thread->TempRegisters[0]==42&&context.Clock->Ticks==start+9&&actor.visits==6,"headline wake preserves total Sleep completion time and dormant work reduction");

    // The exact OD25 producer/decay/rearm ordering observed on DVD sinks.
    frame->InstructionPointer=0;frame->Args={20,99};actor.Thread->Stack={frame};actor.TS1SchedulerState=0x90005;
    VMStackFrame access;access.Thread=actor.Thread.get();access.Caller=&actor;
    check(VMMemory::SetVariable(&access,VMVariableScope::MyObject,int16_t(VMStackObjectVariable::LockoutCount),1)&&
        frame->Args[0]==5&&actor.TS1SchedulerState==0x9fffe,"script lockout wake copies remaining Sleep before the write");
    tick();check(frame->Args[0]==4&&actor.GetValue(VMStackObjectVariable::LockoutCount)==0&&
        actor.TS1SchedulerState==0x9fffe,"last lockout visit decrements Sleep before OD25 reaches zero");
    tick();check(frame->Args[0]==4&&actor.TS1SchedulerState==0x90003,"next visit rearms the preserved residual after lockout expires");
    const auto visits=actor.visits;for(int i=0;i<3;++i)tick();
    check(actor.visits==visits&&frame->Args[0]==4&&actor.TS1SchedulerDelay()==0,"rearmed lockout residual consumes only manager visits");
    tick();check(frame->Args[0]==0&&actor.TS1SchedulerState==0x9ffff,"lockout wake and rearm retain exact completion boundary and high flags");

    VMSleep sleep;VMSleepOperand operand;
    frame->InstructionPointer=0;actor.Thread->Stack={frame};
    for(int16_t count:{int16_t(-1),int16_t(1),int16_t(10)}) {
        frame->Args={7};actor.TS1SchedulerState=0x9fffe;actor.SetValue(VMStackObjectVariable::LockoutCount,count);
        check(sleep.Execute(frame.get(),&operand)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK&&frame->Args[0]==6&&
            actor.TS1SchedulerState==0x9fffe,"every nonzero signed OD25 prevents rearm");
    }
    actor.SetValue(VMStackObjectVariable::LockoutCount,0);
    for(int duration:{-1,2}) {
        balloon.Duration=int16_t(duration);headline.Execute(frame.get(),&balloon);frame->Args={7};
        check(sleep.Execute(frame.get(),&operand)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK&&frame->Args[0]==6&&
            actor.TS1SchedulerDelay()==-2,"positive and indefinite headlines both prevent rearm");
    }
    actor.Headline->Duration=0;frame->Args={7};
    check(sleep.Execute(frame.get(),&operand)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK&&frame->Args[0]==7&&
        actor.TS1SchedulerDelay()==6,"existing zero-duration headline permits rearm without requiring renderer removal");
    balloon.Duration=0;const auto disabled=0x800a3u;actor.TS1SchedulerState=disabled;
    headline.Execute(frame.get(),&balloon);
    check(!actor.Headline&&actor.TS1SchedulerState==disabled,"clearing a headline does not wake or enable a disabled object");
    balloon.Duration=2;frame->Args={200};headline.Execute(frame.get(),&balloon);
    check(actor.TS1SchedulerState==0x8fffe&&frame->Args[0]==163&&!actor.TS1AdmitSchedulerTick(),"headline activation preserves disabled manager flags while copying Sleep residual");
    actor.Headline.reset();actor.HeadlineRenderer.reset();
    object.OBJ->ObjectType=OBJDType::Person;frame->Args={7};actor.TS1SchedulerState=0x9fffe;
    check(sleep.Execute(frame.get(),&operand)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK&&frame->Args[0]==6&&
        actor.TS1SchedulerState==0x9fffe,"source Person definition always uses per-call Sleep");
    object.OBJ->ObjectType=OBJDType::Normal;
    VMThread temporary(&context,&actor,16);VMStackFrame checkFrame;checkFrame.Thread=&temporary;checkFrame.Caller=&actor;checkFrame.Args={7};
    temporary.IsCheck=true;
    check(sleep.Execute(&checkFrame,&operand)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK&&checkFrame.Args[0]==6&&
        actor.TS1SchedulerState==0x9fffe,"temporary check machine cannot suspend its owner's ordinary stack");
    // OP41 inside a real synchronous call must wake the parked ordinary Sleep,
    // not the callback's temporary argument at the top of the stack.
    VMRoutine callback;auto& show=callback.Instructions.emplace_back();show.Opcode=41;show.TruePointer=254;show.FalsePointer=255;
    auto showOperand=std::make_unique<VMSetBalloonHeadlineOperand>();showOperand->Duration=2;showOperand->Index=1;show.Operand=std::move(showOperand);
    auto callbackFrame=std::make_shared<VMStackFrame>();callbackFrame->Caller=&actor;callbackFrame->Callee=&actor;callbackFrame->Routine=&callback;
    actor.Thread->Stack={frame};frame->Args={200,99};actor.TS1SchedulerState=0x90015;
    check(actor.Thread->RunTS1SynchronousCall(callbackFrame)&&actor.Thread->Stack.back()==frame&&
        frame->Args==std::vector<int16_t>({21,99})&&actor.TS1SchedulerState==0x9fffe&&actor.Headline->Duration==2,
        "headline synchronous activation uses the same first-sentinel wake boundary as script lockout access");
    actor.Headline.reset();actor.HeadlineRenderer.reset();
    VMRoutine immediateSleep;auto& immediate=immediateSleep.Instructions.emplace_back();
    immediate.Opcode=0;immediate.TruePointer=254;immediate.FalsePointer=255;immediate.Operand=std::make_unique<VMSleepOperand>();
    auto immediateFrame=std::make_shared<VMStackFrame>();immediateFrame->Caller=&actor;immediateFrame->Callee=&actor;
    immediateFrame->Routine=&immediateSleep;immediateFrame->Args={7};
    actor.TS1SchedulerState=0x90015;frame->Args={200,99};bool rejected=false;
    try{actor.Thread->RunTS1SynchronousCall(immediateFrame);}catch(const std::runtime_error&){rejected=true;}
    check(rejected&&actor.Thread->Stack==std::vector<std::shared_ptr<VMStackFrame>>({frame})&&
        frame->Args[0]==200&&immediateFrame->Args[0]==6&&actor.TS1SchedulerState==0x90015,
        "temporary synchronous Sleep still rejects suspension without rearming the parked ordinary machine");
    actor.Headline.reset();actor.HeadlineRenderer.reset();vm.TS1=false;frame->Args={7};actor.TS1SchedulerState=0x90015;
    headline.Execute(frame.get(),&balloon);
    check(actor.TS1SchedulerState==0x90015&&frame->Args[0]==7,"non-TS1 OP41 retains its original scheduling policy");
    actor.Headline.reset();actor.HeadlineRenderer.reset();vm.TS1=true;vm.Headline=nullptr;vm.Entities.clear();object.OBJ->ObjectType=originalType;
}
static void restrictedOwnerContracts(VM& vm,VMContext& context,FSO::Content::GameObject& object){
    vm.TS1=true;vm.Entities.clear();
    CountedObject independent(&object);independent.ObjectID=2;independent.Thread=std::make_unique<VMThread>(&context,&independent,16);
    FSO::Vitaboy::Animation animation;animation.Motions.resize(1);animation.Motions[0].FrameCount=30;
    CountedAvatar normal(&object);normal.ObjectID=3;normal.Thread=std::make_unique<VMThread>(&context,&normal,16);
    float motives[16],oldMotives[16];std::fill_n(motives,16,42.25f);std::fill_n(oldMotives,16,40.5f);
    normal.RestorePersonData(std::vector<int16_t>(101,0),motives,oldMotives);normal.TS1ModelMotion.LastModelTick=123;
    std::array<int16_t,101> person{};for(size_t i=0;i<person.size();++i)person[i]=normal.GetPersonData(Model::VMPersonDataVariable(i));
    auto clip=std::make_shared<Model::VMAnimationState>(&animation,false);clip->CurrentFrame=7.25f;clip->TS1Phase=.25f;normal.Animations={clip};
    auto* pending=static_cast<CountedObject*>(vm.OwnEntity(new CountedObject(&object)));
    pending->Thread=std::make_unique<VMThread>(&context,pending,16);
    auto* group=vm.OwnGroup(new Entities::VMMultitileGroup());group->AddObject(pending);pending->MultitileGroup=group;
    vm.AddEntity(pending);check(vm.QueueTS1Removal(pending,true),"pending removal fixture was not registered");
    vm.Entities={pending,&independent,&normal};
    context.Clock->Ticks=232560;context.Clock->TicksPerMinute=30;context.Clock->MinuteFractions=29;
    context.Clock->Hours=23;context.Clock->Minutes=59;context.Clock->DayOfMonth=30;context.Clock->Month=12;context.Clock->Year=1997;context.Clock->FirePercent=100;
    vm.GlobalState[28]=1234;independent.ObjectData[int(Model::VMStackObjectVariable::CurrentValue)]=500;
    context.RandomSeed=3784694001u;context.TS1SimulationRandomSeed=1918150980u;
    independent.DrawRandom=true;independent.TS1SchedulerState=0x3ffff;normal.TS1SchedulerState=0x1ffff;pending->TS1SchedulerState=0x20002;
    vm.GlobalState[17]=1;vm.GlobalState[19]=0;vm.GlobalState[10]=7;
    vm.InternalTick();
    check(independent.visits==1&&independent.LastRandom==13&&context.TS1SimulationRandomSeed==2822175277u&&context.RandomSeed==3784694001u,"restricted owner callback used shared RNG or made an extra draw");
    independent.DrawRandom=false;
    for(int mode:{0,1,2,3}){
        vm.GlobalState[17]=mode==0?1:0;vm.GlobalState[19]=mode;vm.GlobalState[10]=7;
        check(vm.TS1RestrictedDispatch(),"pause or occupied edit mode did not select restricted source dispatch");
        independent.TS1SchedulerState=0x30001;normal.TS1SchedulerState=0x10005;
        const auto visits=independent.visits;vm.InternalTick();
        check(independent.visits==visits&&independent.TS1SchedulerDelay()==0&&normal.TS1SchedulerDelay()==5,"actual restricted pass did not gate before decrementing independent/normal delays");
        vm.InternalTick();check(independent.visits==visits+1,"actual restricted pass did not admit eligible zero delay");
    }
    vm.GlobalState[17]=0;vm.GlobalState[19]=3;vm.GlobalState[10]=0;
    check(!vm.TS1RestrictedDispatch(),"source house0 exception was turned into a generic edit pause");
    vm.GlobalState[17]=-1;check(vm.TS1RestrictedDispatch(),"nonzero signed pause flag was normalized incorrectly");
    vm.GlobalState[17]=1;vm.GlobalState[19]=0;vm.GlobalState[10]=7;independent.TS1SchedulerState=0x3ffff;
    for(bool ready:{false,true})for(bool alternate:{false,true}){
        vm.Ready=ready;vm.*field(AlternateField{})=alternate;const auto visits=independent.visits;vm.DispatchTS1Owner();
        check(independent.visits==visits+1&&vm.Ready==ready&&vm.*field(AlternateField{})==alternate,"restricted owner entry changed fractional scheduling or skipped the source pass");
    }
    check(normal.visits==0,"restricted passes admitted a normal avatar Tick");
    for(int i=0;i<16;++i)check(normal.GetMotiveDataFloat(Model::VMMotive(i))==motives[i]&&normal.GetOldMotiveDataFloat(Model::VMMotive(i))==oldMotives[i],"restricted passes advanced normal current/old motives");
    for(size_t i=0;i<person.size();++i)check(normal.GetPersonData(Model::VMPersonDataVariable(i))==person[i],"restricted passes changed normal person state");
    check(clip->CurrentFrame==7.25f&&clip->TS1Phase==.25f&&normal.TS1ModelMotion.LastModelTick==123,"restricted owner entry advanced a normal model or pose");
    check(context.Clock->Ticks==232560&&context.Clock->MinuteFractions==29&&context.Clock->Hours==23&&context.Clock->Minutes==59&&context.Clock->DayOfMonth==30&&context.Clock->Month==12&&context.Clock->Year==1997&&context.Clock->FirePercent==100&&vm.GlobalState[28]==1234&&independent.GetValue(Model::VMStackObjectVariable::CurrentValue)==500,"restricted passes advanced time, calendar, fire recovery or daily value state");
    check(!pending->Dead&&pending->TS1SchedulerState==0x20002&&vm.GetTS1PendingRemovalIDs()==std::vector<int16_t>{pending->ObjectID},"restricted passes admitted disabled independent state or drained pending removal");
    // Positive control: the same owner entry resumes ordinary time and the
    // queued removal at the first unrestricted source sweep.
    context.Clock->MinuteFractions=19;context.Clock->Hours=7;context.Clock->Minutes=11;context.Clock->DayOfMonth=18;context.Clock->Month=6;context.Clock->Year=1997;
    vm.Entities={pending,&independent};vm.GlobalState[17]=0;vm.GlobalState[19]=0;vm.GlobalState[10]=7;
    check(!vm.TS1RestrictedDispatch(),"normal mode remained restricted");vm.DispatchTS1Owner();
    check(context.Clock->Ticks==232561&&pending->Dead&&!vm.HasTS1PendingRemovals(),"first ordinary source sweep failed to resume time or drain deferred removal");
    vm.Entities.clear();
}

static void liveSlotSweep(FSO::Content::GameObject& object) {
    VMContext context(nullptr);
    VM vm(&context,nullptr);
    vm.GlobalState.resize(64,0);
    context.Architecture(std::make_unique<VMArchitecture>(8,8,nullptr,&context));
    context.Architecture()->Rooms[0].Map.assign(64,0);
    context.RoomInfo.resize(1);
    context.RebuildEnvironmentGeometry();
    CountedObject first(&object), creator(&object), victim(&object), tail(&object);
    CountedObject earlier(&object), sameSlot(&object), later(&object), laterTail(&object), appended(&object);
    CountedObject temporary(&object);
    for (auto* entity : {&first,&creator,&victim,&tail}) vm.AddEntity(entity);
    vm.RemoveEntity(&tail);
    creator.OnVisit = [&] {
        auto sandbox = vm.Sandbox();
        vm.PendingIDsByGUID[object.OBJ->GUID] = 20;
        vm.AddEntity(&temporary);
        vm.SandboxRestore(std::move(sandbox));
        vm.RemoveEntity(&first);
        vm.RemoveEntity(&creator);
        vm.RemoveEntity(&victim);
        for (auto* entity : {&earlier,&sameSlot,&later,&laterTail,&appended}) vm.AddEntity(entity);
    };
    vm.InternalTick();
    check(first.visits==1 && creator.visits==1 && victim.visits==0 && temporary.visits==0,
          "sweep skips the removed future actor and all sandbox actors");
    check(earlier.ObjectID==1 && sameSlot.ObjectID==2 && earlier.visits==0 && sameSlot.visits==0,
          "a replacement in a visited slot waits for the next sweep");
    check(later.ObjectID==3 && laterTail.ObjectID==4 && later.visits==1 && laterTail.visits==1,
          "future replacements are visited up to the retained tail extent");
    check(appended.ObjectID==5 && appended.visits==0,
          "growth beyond the starting extent waits for the next sweep");
    vm.InternalTick();
    check(earlier.visits==1 && sameSlot.visits==1 && later.visits==2 && laterTail.visits==2 && appended.visits==1,
          "the next sweep visits every admitted slot exactly once");
}
static void breakpointRecovery(VM& vm, VMContext& context, FSO::Content::GameObject& object,
                               FSO::Files::Formats::IFF::IffFile& iff) {
    struct Owner : VMGameObject {
        using VMGameObject::VMGameObject;
        int resets = 0;
        void Reset(VMContext* context) override {
            ++resets;
            VMGameObject::Reset(context);
        }
    };
    Owner owner(&object, nullptr), callee(&object, nullptr);
    owner.Thread = std::make_unique<VMThread>(&context, &owner, 16);
    callee.Thread = std::make_unique<VMThread>(&context, &callee, 16);
    VMRoutine routine;
    auto& instruction = routine.Instructions.emplace_back();
    instruction.Opcode = 15;
    instruction.TruePointer = 254;
    instruction.FalsePointer = 255;
    auto operand = std::make_unique<VMBreakPointOperand>();
    auto* condition = operand.get();
    condition->Scope = Scopes::VMVariableScope::Temps;
    instruction.Operand = std::move(operand);

    auto restart = [&] {
        auto frame = std::make_shared<VMStackFrame>();
        frame->Caller = &owner;
        frame->Callee = &callee;
        frame->Routine = &routine;
        frame->Thread = owner.Thread.get();
        owner.Thread->Stack = {frame};
    };
    int dialogs = 0;
    vm.TS1 = true;
    vm.OnDialog = [&](Model::VMDialogInfo&) { ++dialogs; };
    restart();
    owner.Thread->TempRegisters[0] = 0;
    owner.Thread->Tick();
    check(owner.resets == 0 && owner.Thread->Stack.empty(),
          "a zero breakpoint condition takes its true branch");

    for (int16_t value : {int16_t(1), int16_t(-1), int16_t(1)}) {
        restart();
        owner.Thread->TempRegisters[0] = value;
        owner.SetAttribute(0, 99);
        owner.Thread->Tick();
        check(owner.Thread->Stack.empty() && !owner.Dead,
              "the breakpoint discards the script without deleting its owner");
        check(owner.GetAttribute(0) == 0 && owner.Thread->TempRegisters[0] == 0,
              "unplaced owners without Cleanup reset their attributes and temporaries");
    }
    check(owner.resets == 3 && callee.resets == 0 && dialogs == 0,
          "a repeated authored breakpoint resets only its owner without an error dialog");

    using FSO::Files::Formats::IFF::Chunks::BHAV;
    auto* main = new BHAV();
    main->ChunkID = 4096;
    main->ChunkProcessed = true;
    main->Locals = 1;
    main->Instructions.emplace_back().TruePointer = 254;
    iff.AddChunk(main);
    auto* init = new BHAV();
    init->ChunkID = 4097;
    init->ChunkProcessed = true;
    auto& abortInit = init->Instructions.emplace_back();
    abortInit.Opcode = 15;
    abortInit.TruePointer = 254;
    VMBreakPointOperand abortCondition;
    abortCondition.Scope = Scopes::VMVariableScope::Literal;
    abortCondition.Data = 1;
    abortCondition.Write(abortInit.Operand.data());
    iff.AddChunk(init);

    owner.EntryPoints[0].ActionFunction = init->ChunkID;
    owner.EntryPoints[1].ActionFunction = main->ChunkID;
    routine.Locals = 1;
    restart();
    owner.Thread->Stack.back()->Locals = {99};
    owner.Thread->TempRegisters[0] = 1;
    owner.Thread->Tick();
    check(owner.Thread->Stack.size() == 1 &&
              owner.Thread->Stack.back()->Routine->ID == main->ChunkID &&
              owner.Thread->Stack.back()->Locals == std::vector<int16_t>({0}),
          "aborting recovery Init leaves a prepared Main with fresh locals");
    check(owner.resets == 4 && !owner.Dead && dialogs == 0,
          "aborting recovery Init preserves the object without reentering recovery");
    vm.OnDialog = nullptr;
}

static void scheduledBreakpoints(FSO::Content::GameObject& object) {
    VMContext context(nullptr);
    VM vm(&context, nullptr);
    vm.GlobalState.resize(64, 0);
    context.Architecture(std::make_unique<VMArchitecture>(8, 8, nullptr, &context));
    context.Architecture()->Rooms[0].Map.assign(64, 0);
    context.RoomInfo.resize(1);
    context.RebuildEnvironmentGeometry();

    CountedObject earlier(&object), later(&object);
    SleepingObject first(&object), second(&object);
    VMRoutine fault;
    auto& breakpoint = fault.Instructions.emplace_back();
    breakpoint.Opcode = 15;
    auto condition = std::make_unique<VMBreakPointOperand>();
    condition->Scope = Scopes::VMVariableScope::Literal;
    condition->Data = 1;
    breakpoint.Operand = std::move(condition);

    vm.AddEntity(&earlier);
    for (auto* entity : {&first, &second}) {
        vm.AddEntity(entity);
        auto frame = std::make_shared<VMStackFrame>();
        entity->Thread = std::make_unique<VMThread>(&context, entity, 16);
        frame->Routine = &fault;
        frame->Thread = entity->Thread.get();
        frame->Caller = entity;
        frame->Callee = entity;
        entity->Thread->Stack.push_back(frame);
        entity->SetAttribute(0, 99);
    }
    vm.AddEntity(&later);

    const auto start = context.Clock->Ticks;
    vm.InternalTick();
    check(context.Clock->Ticks == start && earlier.visits == 1 && second.visits == 0 && later.visits == 0,
          "the first script fault suspends the current sweep");
    check(first.GetAttribute(0) == 0 && second.GetAttribute(0) == 99 && !vm.CanCaptureTS1RemovalState(),
          "recovery only reinitializes the faulted object and protects the partial sweep from capture");

    vm.InternalTick();
    check(context.Clock->Ticks == start && earlier.visits == 1 && later.visits == 0 && second.GetAttribute(0) == 0,
          "the next fault suspends the same sweep without dispatching earlier slots again");

    vm.InternalTick();
    check(context.Clock->Ticks == start + 1 && earlier.visits == 1 && later.visits == 1 && vm.CanCaptureTS1RemovalState(),
          "the finished sweep advances time once and can be captured again");
}

int main(){try{
    VM::UseWorld(false);
    VMContext context(nullptr);VM vm(&context,nullptr);vm.GlobalState.resize(64,0);
    FSO::Files::Formats::IFF::IffFile iff;
    FSO::Content::GameObjectResource resource(&iff,nullptr,nullptr,"scheduler-fixture",true);
    FSO::Files::Formats::IFF::Chunks::OBJD definition;definition.GUID=0x12345678;
    FSO::Content::GameObject object;object.OBJ=&definition;object.GUID=definition.GUID;object.Resource=&resource;
    breakpointRecovery(vm, context, object, iff);
    scheduledBreakpoints(object);
    portableCountdown(object);
    CountedObject actor(&object);actor.Thread=std::make_unique<VMThread>(&context,&actor,16);
    VMStackFrame frame;frame.Thread=actor.Thread.get();frame.Caller=&actor;frame.Callee=&actor;
    VMSleep sleep;VMSleepOperand operand;
    check(actor.TS1SchedulerState==0x1ffff,"new objects default to enabled, signed delay -1");
    for(uint32_t high:{0x00010000u,0x00090000u,0xabcd0000u})for(int delay:{-32768,-2,-1,0,1,2,163,32767}){
        actor.TS1SchedulerState=high|uint16_t(delay);
        const bool admitted=actor.TS1AdmitSchedulerTick();
        check(admitted==(delay<=0),"only positive enabled delays skip this visit");
        check((actor.TS1SchedulerState&0xffff0000u)==high,"countdown preserves the complete high word");
        check(actor.TS1SchedulerDelay()==(delay>0?delay-1:delay),"countdown changes once before skipping");
    }
    // Restricted source passes (paused or a non-live occupied lot) still
    // visit enabled independent objects, without consuming other delays.
    for(uint32_t high:{0u,0x00010000u,0x00020000u,0x00030000u,0xabcf0000u})
      for(int delay:{-2,-1,0,1,2,163}){
        actor.TS1SchedulerState=high|uint16_t(delay);const auto before=actor.TS1SchedulerState;
        const bool eligible=(high&0x00030000u)==0x00030000u;
        check(actor.TS1AdmitSchedulerTick(true)==(eligible&&delay<=0),"restricted admission ignored an enable/independent gate");
        check(actor.TS1SchedulerState==(eligible&&delay>0?((before&0xffff0000u)|uint16_t(delay-1)):before),"restricted scan changed an ineligible object's countdown or flags");
      }
    for(uint32_t word:{0u,0x00010002u,0x00030004u,0xfedcffffu})for(int16_t literal:{int16_t(0),int16_t(1),int16_t(-1),int16_t(32767)}){
        actor.TS1SchedulerState=word;actor.ObjectData[int(Model::VMStackObjectVariable::SimIndependent)]=literal;
        actor.TS1PublishSimIndependent();
        check(actor.TS1SchedulerState==((word&~0x00020000u)|(literal?0x00020000u:0u)),"lifecycle independent publication lost literal truth or unrelated manager bits");
        check(actor.GetValue(Model::VMStackObjectVariable::SimIndependent)==literal,"manager publication rewrote authored OD60");
    }
    actor.TS1SchedulerState=0x800a3;
    check(!actor.TS1AdmitSchedulerTick()&&actor.TS1SchedulerState==0x800a3,"disabled instances retain their delay and registration");
    actor.TS1SchedulerState=0x100a3;frame.Args={200};
    for(int i=0;i<163;++i)check(!actor.TS1AdmitSchedulerTick()&&frame.Args[0]==200,"saved suspension does not decrement the original argument");
    check(actor.TS1SchedulerDelay()==0&&actor.TS1AdmitSchedulerTick(),"the visit after 163 skipped visits is admitted");
    check(sleep.Execute(&frame,&operand)==VMPrimitiveExitCode::GOTO_TRUE&&frame.Args[0]==0&&actor.TS1SchedulerState==0x1ffff,"saved Sleep completes without waiting another 200 visits");
    actor.ObjectData[int(Model::VMStackObjectVariable::LockoutCount)]=1;
    for(int value:{-32768,-29536,-1001,-1,0,1,2,32767}){
        actor.TS1SchedulerState=0x9fffe;frame.Args={int16_t(value)};frame.PrimitiveState=7;
        actor.Thread->Interrupt=true;
        const auto result=sleep.Execute(&frame,&operand);
        check(result==(value<=0?VMPrimitiveExitCode::GOTO_TRUE:VMPrimitiveExitCode::CONTINUE_NEXT_TICK),"Sleep uses signed arguments and tests completion before decrement");
        check(frame.Args[0]==(value<=0?0:value-1),"Sleep clamps negatives instead of guessing an unsigned duration");
        check(actor.TS1SchedulerState==0x9fffe&&frame.PrimitiveState==7&&actor.Thread->Interrupt,"per-call Sleep leaves manager, interpreter state and unrelated latch intact");
    }
    actor.ObjectData[int(Model::VMStackObjectVariable::LockoutCount)]=0;
    for(int index:{-1,1}){operand.StackVarToDec=index;bool caught=false;try{sleep.Execute(&frame,&operand);}catch(const VMSimanticsException&){caught=true;}check(caught,"invalid Sleep parameter indices are rejected");}
    operand.StackVarToDec=1;frame.Args={23,200};actor.TS1SchedulerState=0x90000;
    check(sleep.Execute(&frame,&operand)==VMPrimitiveExitCode::GOTO_TRUE&&frame.Args==std::vector<int16_t>({23,0})&&actor.TS1SchedulerState==0x9ffff,"exhausted Sleep clears its selected parameter and preserves flags");
    operand.StackVarToDec=0;
    auto targetFrame=std::make_shared<VMStackFrame>();VMRoutine routine;
    routine.Instructions.emplace_back();targetFrame->Routine=&routine;actor.Thread->Stack={targetFrame};
    frame.StackObject=&actor;VMNotifyOutOfIdle notify;
    for(int opcode:{0,17,2,0x8000}){
        routine.Instructions[0].Opcode=uint16_t(opcode);targetFrame->Args={7,99};
        actor.TS1SchedulerState=0x800a3;actor.Thread->Interrupt=false;
        check(notify.Execute(&frame,nullptr)==VMPrimitiveExitCode::GOTO_TRUE,"Notify returns true");
        const bool sleeping=(opcode&0x7fff)==0;const bool idle=opcode==17;
        check(targetFrame->Args==std::vector<int16_t>({int16_t(sleeping||idle?0:7),99}),"Notify targets argument zero only on Sleep or Idle");
        check(actor.TS1SchedulerState==(sleeping?0x80000u:0x800a3u)&&!actor.Thread->Interrupt,"Notify clears Sleep countdown without enabling a disabled actor or using a generic interrupt");
    }
    using Scopes::VMVariableScope;
    using Model::VMStackObjectVariable;
    using FSO::SimAntics::Engine::Utils::VMMemory;
    const auto lockout = int16_t(VMStackObjectVariable::LockoutCount);
    CountedObject requester(&object);
    requester.Thread = std::make_unique<VMThread>(&context, &requester, 16);
    VMStackFrame access;
    access.Thread = requester.Thread.get();
    access.Caller = &requester;
    access.StackObject = &actor;

    for (int opcode : {0, 0x8000, 2}) {
        routine.Instructions[0].Opcode = uint16_t(opcode);
        for (int16_t delay : {int16_t(-1), int16_t(0), int16_t(163)}) {
            targetFrame->Args = {7, 99};
            actor.TS1SchedulerState = 0x80000 | uint16_t(delay);
            actor.SetValue(VMStackObjectVariable::LockoutCount, 10);
            check(actor.GetValue(VMStackObjectVariable::LockoutCount) == 10 &&
                  actor.TS1SchedulerDelay() == delay, "internal lockout accesses must not wake the target");
            check(VMMemory::GetVariable(&access, VMVariableScope::StackObject, lockout) == 10,
                  "script lockout read must return the current count");
            const bool copy = (opcode & 0x7fff) == 0 && delay >= 0;
            check(targetFrame->Args == std::vector<int16_t>({copy ? delay : int16_t(7), 99}),
                  "lockout wake did not preserve the interrupted Sleep duration");
            check(actor.TS1SchedulerState == 0x8fffe && !actor.TS1AdmitSchedulerTick(),
                  "script lockout read must preserve disabled manager flags");
        }
    }
    frame.StackObject = nullptr;
    actor.TS1SchedulerState = 0x900a3;
    routine.Instructions[0].Opcode = 0;
    targetFrame->Args = {200, 99};
    check(VMMemory::SetVariable(&frame, VMVariableScope::MyObject, lockout, 5) &&
          targetFrame->Args[0] == 163 && actor.TS1SchedulerState == 0x9fffe &&
          actor.GetValue(VMStackObjectVariable::LockoutCount) == 5,
          "self lockout write must wake Sleep and retain the written count");
    check(VMMemory::SetVariable(&access, VMVariableScope::StackObject, lockout, 3) &&
          targetFrame->Args[0] == 163 && actor.GetValue(VMStackObjectVariable::LockoutCount) == 3,
          "repeated lockout wake must not replace the live Sleep argument");
    VMRoutine callback;
    auto& instruction = callback.Instructions.emplace_back();
    instruction.Opcode = 2;
    instruction.TruePointer = 254;
    instruction.FalsePointer = 255;
    auto expression = std::make_unique<VMExpressionOperand>();
    expression->Operator = VMExpressionOperator::Assign;
    expression->LhsOwner = VMVariableScope::MyObject;
    expression->LhsData = lockout;
    expression->RhsOwner = VMVariableScope::Literal;
    expression->RhsData = 3;
    instruction.Operand = std::move(expression);
    auto callbackFrame = std::make_shared<VMStackFrame>();
    callbackFrame->Caller = &actor;
    callbackFrame->Callee = &actor;
    callbackFrame->Routine = &callback;
    actor.TS1SchedulerState = 0x90015;
    targetFrame->Args = {200, 99};
    check(actor.Thread->RunTS1SynchronousCall(callbackFrame) &&
          actor.Thread->Stack.back() == targetFrame && targetFrame->Args[0] == 21 &&
          actor.TS1SchedulerState == 0x9fffe,
          "synchronous callback must wake the saved Sleep below its own frame");
    VMRoutine notifyOnLoad;
    auto& notifyInstruction = notifyOnLoad.Instructions.emplace_back();
    notifyInstruction.Opcode = 49;
    notifyInstruction.TruePointer = 254;
    notifyInstruction.FalsePointer = 255;
    auto loadFrame = std::make_shared<VMStackFrame>();
    loadFrame->Caller = &actor;
    loadFrame->Callee = &actor;
    loadFrame->StackObject = &actor;
    loadFrame->Routine = &notifyOnLoad;
    for (const uint16_t waitingOpcode : {0, 17, 2}) {
        routine.Instructions[0].Opcode = waitingOpcode;
        actor.TS1SchedulerState = 0x30060;
        targetFrame->Args = {100, 99};
        check(actor.Thread->RunTS1Load(loadFrame) &&
              actor.Thread->Stack.size() == 1 && actor.Thread->Stack.back() == targetFrame,
              "Notify in Load must preserve the ordinary stack");
        check(targetFrame->Args == std::vector<int16_t>({waitingOpcode == 2 ? int16_t(100) : int16_t(0), 99}) &&
              actor.TS1SchedulerState == (waitingOpcode == 0 ? 0x30000u : 0x30060u),
              "Notify in Load wakes a parked Sleep or Idle and preserves unrelated state");
    }
    actor.Thread->Stack.clear();
    check(actor.Thread->RunTS1Load(loadFrame) && actor.Thread->Stack.empty(),
          "Notify in Load with no ordinary frame returns true");
    actor.TS1SchedulerState = 0x900a3;
    vm.TS1 = false;
    check(VMMemory::GetVariable(&access, VMVariableScope::StackObject, lockout) == 3 &&
          actor.TS1SchedulerState == 0x900a3, "non-TS1 lockout access must leave its scheduling alone");
    vm.TS1 = true;
    actor.TS1SchedulerState=0x800a3;actor.Reset(&context);
    check(actor.TS1SchedulerState==0x8ffff,"deliberate Reset clears the delay without enabling a dormant actor");
    // Exercise the production whole-entity dispatch seam, not just its helper.
    context.Architecture(std::make_unique<VMArchitecture>(8,8,nullptr,&context));
    context.Architecture()->Rooms[0].Map.assign(64,0);context.RoomInfo.resize(1);
    actor.ObjectID=1;actor.TS1SchedulerState=0x80000;vm.Entities={&actor};
    vm.InternalTick();check(actor.visits==0,"ordinary VM dispatch skips the complete disabled entity Tick");
    actor.TS1SchedulerState=0x10001;vm.InternalTick();check(actor.visits==0&&actor.TS1SchedulerDelay()==0,"delay one skips the whole visit even after decrementing to zero");
    vm.InternalTick();check(actor.visits==1,"the next ordinary dispatch invokes the virtual Tick");
    actor.TS1SchedulerState=0x80001;vm.TS1=false;vm.InternalTick();check(actor.visits==2&&actor.TS1SchedulerState==0x80001,"non-TS1 dispatch retains its existing policy");
    vm.Entities.clear();restrictedOwnerContracts(vm,context,object);rearmHeadlineContracts(vm,context,object);
    countdownSoundContracts(vm,context,object);
    liveSlotSweep(object);
    portablePacingContracts(object);
    printf("original scheduler checks=%d failures=0\n",checks);return 0;
}catch(const std::exception& e){fprintf(stderr,"FAIL %s\n",e.what());return 1;}}
