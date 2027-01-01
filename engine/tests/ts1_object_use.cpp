// SPDX-License-Identifier: MPL-2.0
// Original person-use lifecycle through real frame returns and functional calls.
// Synthetic BHAVs isolate ownership; actual lot/save acceptance is separate.
#include "simantics/VM.h"
#if defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && defined(ODH_VITA_R2_PREVIEW)
#include <optional>
#include "simantics/engine/ChoiceLookup.h"
#include "simantics/engine/TS1SocialPreview.h"
#include "common/TS1TickPolicy.h"
#include "simantics/engine/TS1PersonAccess.h"
#endif
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMRoutingFrame.h"
#include "simantics/primitives/VMGenericTSOCall.h"
#include "simantics/primitives/VMRunFunctionalTree.h"
#include "simantics/primitives/VMRunTreeByName.h"
#include "simantics/primitives/VMExpression.h"
#include "simantics/primitives/VMSetToNext.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/BHAV.h"
#include "files/formats/iff/chunks/STR.h"
#include <cstdio>
#include <stdexcept>
#include <unordered_set>

using namespace FSO::SimAntics;
using namespace FSO::SimAntics::Engine;
using namespace FSO::SimAntics::Model;
using namespace FSO::Files::Formats::IFF;
using namespace FSO::Files::Formats::IFF::Chunks;
using namespace FSO::LotView::Model;
static int checks=0;
static void need(bool ok,const char* message) { if(!ok)throw std::runtime_error(message);++checks; }
// Drive the actual private dispatch boundary without adding a product test API.
template<class T,typename T::Type Member> struct Access {
    friend typename T::Type field(T) {return Member;}
};
struct ResultDispatch {
    using Type=void (VMThread::*)(VMStackFrame*,VMInstruction*,VMPrimitiveExitCode);
    friend Type field(ResultDispatch);
};
template struct Access<ResultDispatch,&VMThread::HandleResult>;
struct RouteFailure {
    using Type=void (VMRoutingFrame::*)(Model::Routing::VMRouteFailCode,VMEntity*,bool);
    friend Type field(RouteFailure);
};
template struct Access<RouteFailure,&VMRoutingFrame::HardFail>;

struct Fixture {
    VMContext context{nullptr}; VM vm{&context,nullptr};
    IffFile iff;
    FSO::Content::GameObjectResource resource{&iff,nullptr,nullptr,"use-contract",true};
    OBJD personDef,objectDef;
    FSO::Content::GameObject person,object;
    std::unique_ptr<VMAvatar> actor;
    std::unique_ptr<VMGameObject> target;
    Entities::VMMultitileGroup people,objects;
    VMRoutine parent;
    Fixture() {
        vm.GlobalState.resize(64,0);
        context.Architecture(std::make_unique<VMArchitecture>(8,8,nullptr,&context));
        context.Architecture()->Rooms[0].Map.assign(64,0);context.RoomInfo.resize(1);
        personDef.GUID=0x11223344;personDef.ObjectType=OBJDType::Person;
        objectDef.GUID=0x55667788;objectDef.ObjectType=OBJDType::Normal;
        person.OBJ=&personDef;person.GUID=personDef.GUID;person.Resource=&resource;
        object.OBJ=&objectDef;object.GUID=objectDef.GUID;object.Resource=&resource;
        actor=std::make_unique<VMAvatar>(&person);target=std::make_unique<VMGameObject>(&object,nullptr);
        actor->MultitileGroup=&people;people.AddObject(actor.get());
        target->MultitileGroup=&objects;objects.AddObject(target.get());
        vm.AddEntity(actor.get());vm.AddEntity(target.get());
        actor->Thread=std::make_unique<VMThread>(&context,actor.get(),16);
        target->Thread=std::make_unique<VMThread>(&context,target.get(),16);
        actor->Position(LotTilePos(64,64,1));actor->Direction(Direction::NORTH);
        parent.Instructions.resize(1);parent.Instructions[0].TruePointer=0;parent.Instructions[0].FalsePointer=0;
    }
    VMThread& thread(){return *actor->Thread;}
    void masks() {
        actor->SetPersonData(VMPersonDataVariable::RouteFootprintMask,8);
        actor->SetPersonData(VMPersonDataVariable::FootprintExtension,8);
        actor->SetPersonData(VMPersonDataVariable::NonInterruptable,1);
        actor->RefreshTS1Footprint();
    }
    void frame(bool retry=false) {
        auto f=std::make_shared<VMStackFrame>();f->Routine=&parent;
        f->Caller=actor.get();f->Callee=target.get();f->CodeOwner=&object;
        f->SpecialResult=retry?VMSpecialResult::Retry:VMSpecialResult::Normal;
        need(thread().Push(f),"synthetic authored frame push failed");
    }
    int count(){return target->GetValue(VMStackObjectVariable::UseCount);}
};

static void configureResetEntries(Fixture& f) {
    auto main=new BHAV();main->ChunkID=4096;main->ChunkProcessed=true;main->Args=4;
    BHAVInstruction mainInstruction;mainInstruction.Opcode=2;mainInstruction.TruePointer=254;mainInstruction.FalsePointer=255;
    Primitives::VMExpressionOperand mainOperand;mainOperand.Operator=Primitives::VMExpressionOperator::Assign;
    mainOperand.LhsOwner=Scopes::VMVariableScope::MyObjectAttributes;mainOperand.LhsData=1;
    mainOperand.RhsOwner=Scopes::VMVariableScope::Literal;mainOperand.RhsData=88;
    mainOperand.Write(mainInstruction.Operand.data());main->Instructions.push_back(mainInstruction);
    f.iff.AddChunk(main);
    auto reset3=new BHAV();reset3->ChunkID=4097;reset3->ChunkProcessed=true;reset3->Args=4;
    BHAVInstruction writeAttribute;writeAttribute.Opcode=2;writeAttribute.TruePointer=254;writeAttribute.FalsePointer=255;
    Primitives::VMExpressionOperand operand;operand.Operator=Primitives::VMExpressionOperator::Assign;
    operand.LhsOwner=Scopes::VMVariableScope::MyObjectAttributes;operand.LhsData=0;
    operand.RhsOwner=Scopes::VMVariableScope::Literal;operand.RhsData=77;
    operand.Write(writeAttribute.Operand.data());reset3->Instructions.push_back(writeAttribute);f.iff.AddChunk(reset3);
    f.actor->EntryPoints[1].ActionFunction=4096;
    f.actor->EntryPoints[3].ActionFunction=4097;
    f.actor->SetPersonData(VMPersonDataVariable::Gender,2);
}

static void duplicateReturns() {
    Fixture f;f.frame();f.frame(true);f.thread().AcquireTS1ObjectUse(f.target.get());
    f.frame(true);f.thread().AcquireTS1ObjectUse(f.target.get());f.masks();
    need(f.count()==2&&f.thread().TS1ObjectUses.size()==2,"duplicate uses were deduplicated");
    std::unordered_set<VMEntity*> users;f.target->GetUsers(&f.context,&users);
    need(users.size()==1&&users.count(f.actor.get()),"users do not follow actual use ownership");
    f.actor->SetPersonData(VMPersonDataVariable::Priority, 10);
    f.thread().Pop(VMPrimitiveExitCode::RETURN_TRUE);
    need(f.count()==1&&f.thread().TS1ObjectUses.size()==1,"child return did not retire exactly one use");
    need(f.actor->GetPersonData(VMPersonDataVariable::FootprintExtension)==8,"nested return cleared outer use footprint");
    need(f.actor->GetPersonData(VMPersonDataVariable::Priority)==10,
         "nested return changed priority while the outer use remained");
    f.thread().Pop(VMPrimitiveExitCode::RETURN_TRUE);
    need(f.count()==0&&f.thread().TS1ObjectUses.empty(),"last return retained object ownership");
    need(f.actor->GetPersonData(VMPersonDataVariable::RouteFootprintMask)==0&&
         f.actor->GetPersonData(VMPersonDataVariable::FootprintExtension)==0&&
         f.actor->GetPersonData(VMPersonDataVariable::NonInterruptable)==0,"last use failed person cleanup");
    need(f.actor->GetPersonData(VMPersonDataVariable::Priority)==0,
         "last use retained old interaction priority");
    need(f.actor->Footprint&&f.actor->Footprint->y1==61,"last use left extended cached bounds");
    f.masks();
    f.actor->SetPersonData(VMPersonDataVariable::Priority, 10);
    f.thread().RetireTS1ObjectUse();
    need(f.actor->GetPersonData(VMPersonDataVariable::FootprintExtension)==8&&
         f.actor->GetPersonData(VMPersonDataVariable::Priority)==10,
         "already-empty use list spuriously cleared footprint or priority");
}

static void occupiedDiningSurfaceCall() {
    Fixture f;
    auto* action = new BHAV();
    action->ChunkID = 4096;
    action->ChunkProcessed = true;
    action->Args = 3;
    BHAVInstruction accept;
    accept.Opcode = 2;
    accept.TruePointer = 254;
    accept.FalsePointer = 255;
    action->Instructions.push_back(accept);
    f.iff.AddChunk(action);

    auto* check = new BHAV();
    check->ChunkID = 4097;
    check->ChunkProcessed = true;
    auto reject = accept;
    reject.TruePointer = 255;
    check->Instructions.push_back(reject);
    f.iff.AddChunk(check);

    constexpr auto diningSurface = 25;
    f.target->EntryPoints[diningSurface].ActionFunction = 4096;
    f.target->EntryPoints[diningSurface].ConditionFunction = 4097;
    f.frame();
    auto caller = f.thread().Stack.back();
    caller->StackObject = f.target.get();
    f.thread().TempRegisters[0] = 2; // table slot already holding the dish
    f.thread().TempRegisters[1] = 145;
    f.thread().TempRegisters[2] = 9;

    Primitives::VMRunFunctionalTreeOperand operand;
    operand.Function = 7;
    operand.Flags = 1;
    Primitives::VMRunFunctionalTree primitive;
    need(primitive.Execute(caller.get(), &operand) == VMPrimitiveExitCode::CONTINUE,
         "dining surface rejected an authored pickup of an occupied slot");
    need(f.thread().Stack.size() == 2, "dining surface did not enter the authored action");
    const auto& child = f.thread().Stack.back();
    need(child->StackObject == f.target.get() && child->Args == std::vector<int16_t>({2, 145, 9}),
         "dining surface lost the table or live pickup arguments");
    f.thread().Pop(VMPrimitiveExitCode::RETURN_TRUE);
    need(f.count() == 0, "dining surface return left the table in use");
}

static void functionalFlags() {
    for(int mode=0;mode<4;++mode)
      for(uint8_t flag:{uint8_t(0),uint8_t(1),uint8_t(2),uint8_t(255)}) {
        Fixture f;auto bhav=new BHAV();bhav->ChunkID=4096;bhav->ChunkProcessed=true;
        BHAVInstruction instruction;instruction.Opcode=2;instruction.TruePointer=254;instruction.FalsePointer=255;
        if(mode!=3)bhav->Instructions.push_back(instruction);f.iff.AddChunk(bhav);
        f.target->EntryPoints[26].ActionFunction=4096;
        f.frame();auto caller=f.thread().Stack.back();caller->StackObject=f.target.get();
        f.thread().IsCheck=mode==1;f.vm.TS1=mode!=2;caller->ActionTree=true;
        auto active=std::make_shared<VMQueuedAction>();active->Callee=f.target.get();
        active->ActionRoutine=&f.parent;active->IconOwner(f.actor.get());
        f.thread().Queue.push_back(active);f.thread().ActiveQueueBlock=0;
        Primitives::VMRunFunctionalTreeOperand operand;operand.Function=8;operand.Flags=flag;
        Primitives::VMRunFunctionalTree primitive;
        need(primitive.Execute(caller.get(),&operand)==VMPrimitiveExitCode::CONTINUE,"functional sit did not push child");
        if(mode==3) {
            need(f.thread().Stack.size()==1&&f.thread().TS1ObjectUses.empty()&&active->IconOwner()==f.actor.get(),
                 "failed functional push changed current icon or acquired ownership");
            continue;
        }
        if(mode!=0) {
            need(f.thread().Stack.size()==2&&f.thread().TS1ObjectUses.empty()&&
                 f.target->ObjectData[size_t(VMStackObjectVariable::UseCount)]==0,
                 "functional check/TSO consumer changed real TS1 ownership");
            if(mode==1)need(active->IconOwner()==f.actor.get(),"check functional call changed a live action icon");
            f.thread().Pop(VMPrimitiveExitCode::RETURN_TRUE);
            continue;
        }
        need(f.thread().Stack.size()==2&&f.thread().TS1ObjectUses.size()==1&&f.count()==1,"functional child failed use acquisition");
        const auto& use=f.thread().TS1ObjectUses.front();
        need(use.Target==f.target.get()&&use.StackDepth==2&&use.Flag==(flag&1),"functional use lost full depth or source flag bit");
        need(active->IconOwner()==((flag&1)?static_cast<VMEntity*>(f.target.get()):f.actor.get()),
             "functional icon ignored the source flag bit");
        f.thread().Pop(VMPrimitiveExitCode::RETURN_TRUE);
        need(f.count()==0&&f.thread().TS1ObjectUses.empty(),"functional return retained a use");
    }
}

static void retainedContextIcon() {
    Fixture f;f.frame();f.frame(true);f.thread().AcquireTS1ObjectUse(f.target.get(),0);
    f.frame(true);f.thread().AcquireTS1ObjectUse(f.actor.get(),1);
    f.thread().Pop(VMPrimitiveExitCode::RETURN_TRUE);
    need(f.thread().TS1FlaggedUseTarget==f.actor.get(),"pre-erase scan lost the removed flagged tail while an outer use remains");
    f.frame(true);f.thread().AcquireTS1ObjectUse(f.target.get(),0);
    f.thread().Pop(VMPrimitiveExitCode::RETURN_TRUE);
    need(f.thread().TS1FlaggedUseTarget==f.actor.get(),"unflagged child return erased the retained current icon");
    f.thread().Pop(VMPrimitiveExitCode::RETURN_TRUE);
    need(f.thread().TS1FlaggedUseTarget==nullptr,"last use did not install the empty current context");
}

static void genericIconReplacesRemovalReference() {
    for (bool clearIcon : {false, true}) {
        Fixture f;
        f.frame();
        auto frame=f.thread().Stack.back();
        frame->ActionTree=true;
        frame->Callee=f.actor.get();
        frame->StackObject=clearIcon ? nullptr : f.actor.get();
        auto action=std::make_shared<VMQueuedAction>();
        action->Callee=f.actor.get();
        action->IconOwner(f.target.get());
        f.thread().Queue.push_back(action);
        f.thread().ActiveQueueBlock=0;
        f.thread().AcquireTS1ObjectUse(f.actor.get());
        f.thread().TS1FlaggedUseTarget=f.target.get();

        Primitives::VMGenericTSOCallOperand operand;
        operand.Call=VMGenericTSOCallMode::SetActionIconToStackObject;
        Primitives::VMGenericTSOCall primitive;
        need(primitive.Execute(frame.get(),&operand)==VMPrimitiveExitCode::GOTO_TRUE &&
             f.thread().TS1FlaggedUseTarget==frame->StackObject && action->Callee==f.actor.get(),
             "changing the action icon did not update the original current record independently of the target");

        f.vm.RemoveEntity(f.target.get());
        need(f.thread().ActiveAction()==action && f.thread().Stack.back()==frame &&
             f.thread().TS1ObjectUses.size()==1 && f.actor->GetValue(VMStackObjectVariable::UseCount)==1,
             "removing the old icon unwound an unrelated active action");
    }
}

static void isolationAndAbandonment() {
    Fixture f;f.frame();f.masks();f.thread().IsCheck=true;
    f.thread().AcquireTS1ObjectUse(f.target.get(),255);f.thread().RetireTS1ObjectUse();
    need(f.count()==0&&f.thread().TS1ObjectUses.empty(),"check interpreter acquired real ownership");
    f.thread().IsCheck=false;f.vm.TS1=false;f.thread().AcquireTS1ObjectUse(f.target.get());
    need(f.thread().TS1ObjectUses.empty(),"TSO interpreter acquired TS1 ownership");
    f.vm.TS1=true;f.frame();f.thread().AcquireTS1ObjectUse(f.target.get());
    f.thread().AcquireTS1ObjectUse(f.actor.get());
    need(f.count()==1&&f.actor->GetValue(VMStackObjectVariable::UseCount)==1,"self use was discarded");
    f.actor->Reset(&f.context);
    need(f.count()==0&&f.actor->GetValue(VMStackObjectVariable::UseCount)==0&&f.thread().TS1ObjectUses.empty(),"Reset abandoned use counts");
    auto resetActive=std::make_shared<VMQueuedAction>();
    auto resetPending=std::make_shared<VMQueuedAction>();
    f.thread().Queue={resetActive,resetPending};f.thread().ActiveQueueBlock=0;
    configureResetEntries(f);
    f.actor->SetAttribute(0,5);
    f.actor->Reset(&f.context);
    need(f.thread().Queue.empty()&&f.thread().ActiveQueueBlock==-1,
         "general Reset did not clear active and pending actions");
    need(f.actor->GetAttribute(0)==77&&f.thread().Stack.size()==1&&
         f.thread().Stack.back()->Routine&&f.thread().Stack.back()->Routine->ID==4096&&
         f.actor->GetAttribute(1)==0,
         "general pet Reset stopped running authored Reset3 or Main");
    f.frame();f.thread().AcquireTS1ObjectUse(f.target.get());
    (f.thread().*field(ResultDispatch{}))(f.thread().Stack.back().get(),nullptr,VMPrimitiveExitCode::INTERRUPT);
    need(f.count()==0&&f.thread().Stack.empty()&&f.thread().TS1ObjectUses.empty(),"interrupt abandoned use state");
}

static void removedTarget() {
    Fixture f;f.frame();f.frame(true);
    auto active=std::make_shared<VMQueuedAction>();active->Callee=f.target.get();
    active->ActionRoutine=&f.parent;active->IconOwner(f.target.get());
    active->UID=41;active->Flags=TTABFlags::MustRun;active->Args={11,12,13,14};
    auto retainedFirst=std::make_shared<VMQueuedAction>();retainedFirst->UID=42;
    retainedFirst->Callee=f.actor.get();retainedFirst->IconOwner(f.actor.get());
    retainedFirst->Flags=TTABFlags::Joinable;retainedFirst->Args={21,22,23,24};
    auto removedTargetAction=std::make_shared<VMQueuedAction>();removedTargetAction->UID=43;
    removedTargetAction->Callee=f.target.get();removedTargetAction->IconOwner(f.actor.get());
    auto removedIconAction=std::make_shared<VMQueuedAction>();removedIconAction->UID=44;
    removedIconAction->Callee=f.actor.get();removedIconAction->IconOwner(f.target.get());
    auto retainedLast=std::make_shared<VMQueuedAction>();retainedLast->UID=45;
    retainedLast->Callee=f.actor.get();retainedLast->IconOwner(f.actor.get());
    retainedLast->Flags=TTABFlags::Joinable;retainedLast->Args={31,32,33,34};
    f.thread().Queue={active,retainedFirst,removedTargetAction,removedIconAction,retainedLast};
    f.thread().ActiveQueueBlock=0;
    f.actor->SetPersonData(VMPersonDataVariable::Priority,50);
    f.thread().AcquireTS1ObjectUse(f.target.get(),1);f.masks();
    const auto id=f.target->ObjectID;f.vm.RemoveEntity(f.target.get());
    need(f.thread().TS1ObjectUses.empty()&&f.count()==0,"removed target kept ownership");
    need(f.actor->GetPersonData(VMPersonDataVariable::FootprintExtension)==0,"removed target did not clean person footprint");
    need(f.thread().TS1LastInteraction.Icon==0,"removed target was recreated as the last interaction icon during unwind");
    need(f.thread().TS1LastInteraction.TargetID==0&&!f.thread().TS1LastInteraction.IsValid(),
         "removed last target did not clear the entire last interaction");
    need(f.thread().Queue.size()==2&&f.thread().Queue[0]==retainedFirst&&f.thread().Queue[1]==retainedLast,
         "matched-use removal did not preserve unrelated pending actions in order or retained target/icon actions");
    need(f.thread().Queue[0]->UID==42&&f.thread().Queue[0]->Flags==TTABFlags::Joinable&&
         f.thread().Queue[0]->Args==std::vector<int16_t>({21,22,23,24})&&
         f.thread().Queue[1]->UID==45&&f.thread().Queue[1]->Flags==TTABFlags::Joinable&&
         f.thread().Queue[1]->Args==std::vector<int16_t>({31,32,33,34}),
         "matched-use pending actions lost UID, flags, or arguments");
    need(f.thread().ActiveQueueBlock==-1&&f.thread().QueueDirty&&
         f.actor->GetPersonData(VMPersonDataVariable::Priority)==0,
         "matched-use removal did not leave reset Main/queue state and priority zero");
    need(f.thread().Queue[0]->Callee==f.actor.get()&&f.thread().Queue[0]->IconOwner()==f.actor.get()&&
         f.thread().Queue[1]->Callee==f.actor.get()&&f.thread().Queue[1]->IconOwner()==f.actor.get(),
         "matched-use removal altered retained pending action targets");
    VMGameObject replacement(&f.object,nullptr);Entities::VMMultitileGroup group;
    replacement.Thread=std::make_unique<VMThread>(&f.context,&replacement,16);
    replacement.MultitileGroup=&group;group.AddObject(&replacement);f.vm.AddEntity(&replacement);
    need(replacement.ObjectID==id,"fixture did not exercise recycled object ID");
    need(replacement.GetValue(VMStackObjectVariable::UseCount)==0,"recycled ID inherited old ownership");
}

static void removedPetRestartsMainWithoutReset3() {
    Fixture f;configureResetEntries(f);f.actor->SetAttribute(0,5);
    f.actor->Reseted=true;f.actor->TS1SetSchedulerDelay(9);
    f.frame();f.frame(true);
    auto active=std::make_shared<VMQueuedAction>();active->UID=51;active->Callee=f.target.get();
    active->ActionRoutine=&f.parent;active->IconOwner(f.target.get());
    auto pending=std::make_shared<VMQueuedAction>();pending->UID=52;
    pending->Callee=f.actor.get();pending->IconOwner(f.actor.get());
    f.thread().Queue={active,pending};f.thread().ActiveQueueBlock=0;
    f.thread().AcquireTS1ObjectUse(f.target.get(),1);
    f.vm.RemoveEntity(f.target.get());
    need(f.actor->GetAttribute(0)==5&&f.actor->GetAttribute(1)==0,
         "matched pet target removal executed authored Reset3 or advanced Main instead of stacking it");
    need(f.thread().Stack.size()==1&&f.thread().Stack.back()->Routine&&
         f.thread().Stack.back()->Routine->ID==4096,"matched pet target removal did not stack authored Main");
    need(f.thread().Queue.size()==1&&f.thread().Queue.front()==pending&&f.thread().ActiveQueueBlock==-1,
         "matched pet target removal failed to retain native pending record while restarting Main");
    need(!f.actor->Reseted&&f.actor->TS1SchedulerDelay()==-1&&
         f.actor->GetPersonData(VMPersonDataVariable::Priority)==0,
         "matched pet target removal omitted scheduler/reset/priority cleanup");
}

static void removedIconOnly() {
    Fixture f;f.frame();f.frame(true);
    auto active=std::make_shared<VMQueuedAction>();active->UID=77;active->Callee=f.actor.get();
    active->InteractionNumber=2;active->ActionRoutine=&f.parent;active->IconOwner(f.target.get());
    f.thread().Queue.push_back(active);f.thread().ActiveQueueBlock=0;
    f.thread().AcquireTS1ObjectUse(f.target.get(),1);f.vm.RemoveEntity(f.target.get());
    need(f.thread().TS1LastInteraction.Icon==0&&f.thread().TS1LastInteraction.TargetID==f.actor->ObjectID&&
         f.thread().TS1LastInteraction.UID==77,"removing only the last icon erased the surviving interaction context");
}

static void removedPendingIcon() {
    Fixture f;f.frame();f.thread().Stack.back()->Callee=f.actor.get();
    auto stale=std::make_shared<VMQueuedAction>();stale->Callee=f.actor.get();stale->IconOwner(f.target.get());
    auto retained=std::make_shared<VMQueuedAction>();retained->Callee=f.actor.get();retained->IconOwner(f.actor.get());
    f.thread().Queue={stale,retained};f.vm.RemoveEntity(f.target.get());
    need(f.thread().Queue.size()==1&&f.thread().Queue.front()==retained,
         "removed pending icon retained stale action or deleted unrelated action");
    need(f.thread().Stack.size()==1,"pending icon removal reset an unrelated running stack");
}

static void moveAsideDestinationLifetime() {
    for (const bool full : {false, true}) {
        TTAB table;
        Fixture f;
        f.object.GUID = f.objectDef.GUID = 0x000007c4;
        f.target->TreeTable = &table;
        auto row = std::make_unique<TTABInteraction>();
        row->TTAIndex = 3;
        row->ActionFunction = 4107;
        row->Flags = static_cast<TTABFlags>(0x421);
        table.InteractionByIndex.emplace(3, row.get());
        table.Interactions.push_back(std::move(row));
        auto tree = new BHAV();
        tree->ChunkID = 4107;
        tree->ChunkProcessed = true;
        tree->Instructions.resize(1);
        f.iff.AddChunk(tree);
        f.frame();
        f.thread().Stack.back()->Callee = f.actor.get();
        auto route = std::make_shared<VMRoutingFrame>();
        route->Thread = &f.thread();
        route->Caller = route->Callee = f.actor.get();
        f.thread().Stack.push_back(route);
        for (int i = 0; full && i < 8; ++i) {
            auto retained = std::make_shared<VMQueuedAction>();
            retained->Callee = f.actor.get();
            retained->Priority = 50;
            f.thread().Queue.push_back(retained);
        }
        const auto markerID = f.target->ObjectID;
        f.thread().EnqueueTS1MoveAside(f.target.get(), 37);
        need(f.thread().Stack.size() == 2 && f.thread().Stack.back() == route &&
             route->State == VMRoutingFrameState::INITIAL, "move-aside request modified the blocked route stack");
        if (full) {
            need(f.thread().Queue.size() == 8 && f.vm.GetObjectById(markerID) == nullptr,
                 "rejected move-aside kept its Destination or changed the full ordinary queue");
        } else {
            need(f.thread().Queue.size() == 1 && f.thread().ActiveQueueBlock == -1 &&
                 f.vm.GetObjectById(markerID) == f.target.get(), "move-aside did not install an ordinary pending action");
            auto action = f.thread().Queue.front();
            need(action->Callee == f.target.get() && action->Priority == 37 && action->InteractionNumber == 3 &&
                 action->ActionRoutine->ID == 4107 && !action->UserQueued && action->Mode == VMQueueMode::Normal,
                 "move-aside did not preserve the authored action or requester priority");
            f.vm.RemoveEntity(f.target.get());
            need(f.thread().Queue.empty() && f.thread().Stack.size() == 2 &&
                 f.thread().Stack.back() == route, "pending Destination removal interrupted an unrelated route");
        }
    }
}

static void removedLegacyMoveAside() {
    for (const bool substitutedStackObject : {false, true}) {
        Fixture f;
        f.object.GUID = f.objectDef.GUID = 0x000007c4;
        f.frame();
        f.thread().Stack.back()->Callee = f.actor.get();
        auto route = std::make_shared<VMRoutingFrame>();
        route->Thread = &f.thread();
        route->Caller = route->Callee = f.actor.get();
        route->State = VMRoutingFrameState::SHOOED;
        f.thread().Stack.push_back(route);
        VMRoutine moveAside;
        moveAside.ID = 4107;
        moveAside.Instructions.resize(1);
        f.frame();
        auto borrowed = f.thread().Stack.back();
        borrowed->Routine = &moveAside;
        borrowed->StackObject = substitutedStackObject ? static_cast<VMEntity*>(f.actor.get()) : f.target.get();
        auto child = std::make_shared<VMRoutingFrame>();
        child->Thread = &f.thread();
        child->Caller = f.actor.get();
        child->Callee = f.target.get();
        f.thread().Stack.push_back(child);
        const auto token = f.actor->StartTS1MotionRequest(child.get(), Engine::Routing::TS1MotionKind::Route,
            {{64, 64}, {80, 64}, {96, 64}});
        need(token != 0 && f.actor->OwnsTS1MotionRequest(child.get()), "legacy route fixture did not own its motion");
        auto active = std::make_shared<VMQueuedAction>();
        active->Callee = f.actor.get();
        auto pending = std::make_shared<VMQueuedAction>();
        pending->Callee = f.actor.get();
        f.thread().Queue = {active, pending};
        f.thread().ActiveQueueBlock = 0;
        f.actor->SetPersonData(VMPersonDataVariable::Priority, 50);
        f.vm.RemoveEntity(f.target.get());
        need(f.thread().Stack.size() == 2 && f.thread().Stack.back() == route && child->TS1MotionToken == 0 &&
             !f.actor->OwnsTS1MotionRequest(child.get()), "legacy Destination retirement did not unwind its borrowed motion");
        need(f.thread().ActiveQueueBlock == 0 && f.thread().Queue.size() == 2 && f.thread().Queue[0] == active &&
             f.thread().Queue[1] == pending && f.actor->GetPersonData(VMPersonDataVariable::Priority) == 50,
             "legacy Destination retirement discarded unrelated action state");
    }
}

static void failureUsesStackObject() {
    Fixture f;
    auto bhav=new BHAV();bhav->ChunkID=398;bhav->ChunkProcessed=true;bhav->Args=4;
    BHAVInstruction instruction;instruction.Opcode=2;instruction.TruePointer=254;instruction.FalsePointer=255;
    bhav->Instructions.push_back(instruction);f.iff.AddChunk(bhav);
    FSO::Content::GameGlobalResource globals(&f.iff,nullptr);FSO::Content::GameGlobal global;global.Resource=&globals;
    f.context.Globals=&global;f.frame();
    auto route=std::make_shared<VMRoutingFrame>();route->Thread=&f.thread();route->Caller=f.actor.get();
    route->Callee=f.actor.get();route->StackObject=f.target.get();route->CodeOwner=&f.object;
    route->CallFailureTrees=true;f.thread().Stack.push_back(route);
    (route.get()->*field(RouteFailure{}))(Model::Routing::VMRouteFailCode::NoPath,nullptr,true);
    need(f.thread().Stack.size()==3&&f.thread().TS1ObjectUses.size()==1,"failure feedback did not acquire an authored child");
    const auto& use=f.thread().TS1ObjectUses.front();
    need(use.Target==f.target.get()&&use.StackDepth==3&&use.Flag==0,"failure feedback acquired Callee instead of routed StackObject");
    need(f.thread().Stack.back()->Callee==f.target.get()&&f.thread().Stack.back()->StackObject==f.target.get(),
         "failure feedback child did not resolve its routed target");
    need(f.count()==1&&f.actor->GetValue(VMStackObjectVariable::UseCount)==0,"failure feedback changed the wrong object's counter");
}

static void namedChildUsesStackObject() {
    Fixture f;
    auto* names = new STR();
    names->ChunkID = 301;
    names->ChunkProcessed = true;
    STRItem name;
    name.Value = "Named child";
    names->AppendString(name);
    f.iff.AddChunk(names);

    auto* action = new BHAV();
    action->ChunkID = 4096;
    action->ChunkProcessed = true;
    action->Instructions.emplace_back();
    f.iff.AddChunk(action);
    f.resource.TreeByName.try_emplace(name.Value, action);
    f.target->TreeByName = &f.resource.TreeByName;

    f.frame();
    auto* parent = f.thread().Stack.back().get();
    parent->Callee = f.actor.get();
    parent->StackObject = f.target.get();
    Primitives::VMRunTreeByName primitive;
    Primitives::VMRunTreeByNameOperand operand;
    operand.StringTable = names->ChunkID;
    operand.StringID = 1;
    operand.Destination = 2;

    f.masks();
    need(primitive.Execute(parent, &operand) == VMPrimitiveExitCode::CONTINUE &&
         f.thread().Stack.size() == 2 && f.thread().TS1ObjectUses.size() == 1,
         "named child did not retain its target until return");
    const auto& use = f.thread().TS1ObjectUses.front();
    need(use.Target == f.target.get() && use.StackDepth == 2 && use.Flag == 0 && f.count() == 1,
         "named child must retain StackObject without flagging it as the action owner");
    f.thread().Pop(VMPrimitiveExitCode::RETURN_TRUE);
    need(f.thread().Stack.size() == 1 && f.thread().TS1ObjectUses.empty() && f.count() == 0 &&
         f.actor->GetPersonData(VMPersonDataVariable::NonInterruptable) == 0,
         "named child return left ownership or the interrupt guard behind");

    auto* empty = new BHAV();
    empty->ChunkID = 4097;
    empty->ChunkProcessed = true;
    f.iff.AddChunk(empty);
    f.resource.TreeByName.at(name.Value).bhav = empty;
    need(primitive.Execute(parent, &operand) == VMPrimitiveExitCode::GOTO_FALSE &&
         f.thread().Stack.size() == 1 && f.thread().TS1ObjectUses.empty() && f.count() == 0,
         "a named child that could not be pushed retained its target");
}

#if defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && defined(ODH_VITA_R2_PREVIEW)
static void personFlagWalk() {
    using Scope = Scopes::VMVariableScope;
    Fixture f;
    ChoiceLookup choices(f.vm,true);
    f.vm.BeginPortableOwnerPass([]{return false;});
    auto& fast = FSO::Common::TS1TickPolicy::PersonFlagWalk;
    need(!fast, "person flag walk default");
    VMThread::PortablePersonCheck = VMThread::PortableDirectChecks = true;
    need(VMThread::CanPrepareChoices(f.vm), "person check dispatch disabled");
    auto& code = f.parent.Instructions;
    code.resize(2);
    auto scan = std::make_unique<Primitives::VMSetToNextOperand>();
    scan->SearchType(Primitives::VMSetToNextSearchType::Person);
    scan->TargetOwner = Scope::StackObjectID;
    code[0].Opcode = 31;
    code[0].TruePointer = 1;
    code[0].FalsePointer = 255;
    code[0].Operand = std::move(scan);
    auto bit = std::make_unique<Primitives::VMExpressionOperand>();
    bit->Operator = Primitives::VMExpressionOperator::IsFlagSet;
    bit->LhsOwner = Scope::StackObjectPersonData;
    bit->LhsData = int16_t(VMPersonDataVariable::Gender);
    bit->RhsOwner = Scope::Literal;
    bit->RhsData = 3;
    code[1].Opcode = 2;
    code[1].TruePointer = 254;
    code[1].FalsePointer = 0;
    code[1].Operand = std::move(bit);
    VMAvatar guest(&f.person);
    f.vm.AddEntity(&guest);
    f.context.SetToNextCache->TS1Persons = {&guest, f.actor.get()};
    for (bool enabled : {false,true}) {
        fast = enabled;
        for (int scenario=0; scenario<5; ++scenario) {
            f.actor->SetPersonData(VMPersonDataVariable::Gender,scenario==0?0:4);
            guest.SetPersonData(VMPersonDataVariable::Gender,scenario==1?0:4);
            guest.Dead = scenario==2;
            auto frame = std::make_shared<VMStackFrame>();
            frame->Routine = &f.parent;
            frame->Caller = frame->Callee = f.actor.get();
            frame->CodeOwner = &f.person;
            if (scenario==3) frame->StackObject = &guest;
            if (scenario==4) frame->StackObject = f.actor.get();
            auto* expected = (scenario==0) ? &guest : (scenario==4 ? nullptr : f.actor.get());
            const auto result = VMThread::EvaluateCheck(&f.context,f.actor.get(),frame);
            need(result == (expected ? VMPrimitiveExitCode::RETURN_TRUE : VMPrimitiveExitCode::RETURN_FALSE),
                 "person flag search result");
            need(frame->StackObject == expected && frame->StackObjectRawID == (expected ? expected->ObjectID : 0),
                 "person flag search cursor");
        }
    }
    auto& walk = FSO::Common::TS1TickPolicy::PersonIdWalk;
    need(!walk, "person ID walk default");
    auto& cmp = static_cast<Primitives::VMExpressionOperand&>(*code[1].Operand);
    cmp.Operator = Primitives::VMExpressionOperator::Equals;
    cmp.LhsOwner = Scope::StackObjectID;
    cmp.LhsData = 0;
    cmp.RhsOwner = Scope::Parameters;
    cmp.RhsData = 0;
    for (bool enabled : {false,true}) {
        walk = enabled;
        for (int i = 0; i < 5; ++i) {
            guest.Dead = i == 2;
            auto frame = std::make_shared<VMStackFrame>();
            frame->Routine = &f.parent;
            frame->Caller = frame->Callee = f.actor.get();
            frame->CodeOwner = &f.person;
            frame->Args = {i == 1 ? f.actor->ObjectID : guest.ObjectID};
            if (i == 3) frame->StackObject = &guest;
            if (i == 4) frame->Args[0] = 0;
            auto* hit = i == 0 ? &guest : (i == 1 ? f.actor.get() : nullptr);
            const auto result = VMThread::EvaluateCheck(&f.context,f.actor.get(),frame);
            need(result == (hit ? VMPrimitiveExitCode::RETURN_TRUE : VMPrimitiveExitCode::RETURN_FALSE),
                 "person ID search result");
            need(frame->StackObject == hit && frame->StackObjectRawID == (hit ? hit->ObjectID : 0),
                 "person ID search cursor");
        }
    }
    walk = false;
    fast = VMThread::PortablePersonCheck = VMThread::PortableDirectChecks = false;
    f.vm.EndPortableOwnerBudget();
}

static void socialPreviewContract() {
    need(!FSO::Common::TS1TickPolicy::SocialPreview, "social preview default");
    BHAV outer, inner;
    outer.Instructions.resize(1);
    inner.Instructions.resize(1);
    outer.Instructions[0].Opcode = 8201;
    auto& op = inner.Instructions[0];
    op.Opcode = 26;
    op.Operand = {0, 1, 1, 0, 25, 0, 1, 0};
    int reads = 0;
    auto resolve = [&](uint16_t id) -> BHAV* {
        ++reads;
        return id == 8200 ? &outer : id == 8201 ? &inner : nullptr;
    };
    TS1SocialPreview preview;
    need(preview.Allows(&outer, 8200, resolve), "read without creating a relationship");
    need(preview.Allows(&outer, 8200, resolve) && reads == 2, "reuse definition within a choice");
    need(!preview.Allows(&inner, 8200, resolve), "other resource must fall back");
    need(!preview.Allows(&outer, 8202, resolve), "missing routine");
    auto allowed = [&] { return TS1SocialPreview{}.Allows(&outer, 8200, resolve); };
    op.Operand[2] = 0;
    need(!allowed(), "read can create a missing relationship");
    op.Operand[2] = 5;
    need(!allowed(), "relationship write");
    op.Opcode = 2;
    op.Operand = {0, 0, 0, 0, 0, 5, 29, 7};
    need(!allowed(), "advertisement write");
    op.Opcode = 8;
    need(!allowed(), "nested random draw");
    op.Opcode = 8200;
    need(!allowed(), "recursive call");
    op.Opcode = 51;
    op.Operand[0] = 3;
    need(allowed(), "inventory lookup");
    op.Operand[0] = 1;
    need(!allowed(), "inventory removal");
}

static void socialBlock(bool withArgs = false) {
    using Scope = Scopes::VMVariableScope;
    using Op = Primitives::VMExpressionOperator;
    auto& enabled = FSO::Common::TS1TickPolicy::SocialBlock;
    auto& calls = FSO::Common::TS1TickPolicy::SocialCalls;
    need(!enabled && !calls, "social block default");
    Fixture f;
    FSO::Content::GameGlobalResource semi(&f.iff,nullptr);
    f.resource.SemiGlobal = &semi;
    auto* outer = new BHAV();
    outer->ChunkID = withArgs ? 8450 : 8230;
    if (withArgs) f.parent.ID = 8401;
    outer->ChunkProcessed = true;
    auto* inner = new BHAV();
    inner->ChunkID = withArgs ? 8451 : 8277;
    inner->Args = withArgs ? 2 : 0;
    inner->ChunkProcessed = true;
    inner->Locals = 1;
    BHAVInstruction invoke{};
    invoke.Opcode = inner->ChunkID;
    if (withArgs) invoke.Operand[2] = 1;
    invoke.TruePointer = 254;
    invoke.FalsePointer = 255;
    outer->Instructions.push_back(invoke);
    auto expr = [&](Op op, Scope left, int l, Scope right, int r, int yes, int no) {
        BHAVInstruction ins{};
        ins.Opcode = 2;
        ins.TruePointer = yes;
        ins.FalsePointer = no;
        Primitives::VMExpressionOperand a;
        a.Operator = op;
        a.LhsOwner = left;
        a.LhsData = l;
        a.RhsOwner = right;
        a.RhsData = r;
        a.Write(ins.Operand.data());
        inner->Instructions.push_back(ins);
    };
    expr(Op::Assign, Scope::Local, 0, Scope::MyPersonData, int(VMPersonDataVariable::Gender), 1, 255);
    expr(Op::Equals, Scope::Local, 0, Scope::Literal, 0, 255, 2);
    expr(Op::MinusEquals, Scope::Local, 0, withArgs ? Scope::Parameters : Scope::Literal, 1, 3, 255);
    expr(Op::PlusEquals, Scope::MyObjectAttributes, 11, Scope::Local, 0, 254, 255);
    f.iff.AddChunk(outer);
    f.iff.AddChunk(inner);
    auto& call = f.parent.Instructions.front();
    call.Opcode = outer->ChunkID;
    call.Operand = std::make_unique<Primitives::VMSubRoutineOperand>();
    call.TruePointer = 254;
    call.FalsePointer = 255;
    ChoiceLookup lookup(f.vm,true,true);
    f.vm.BeginPortableOwnerPass([]{return false;});
    VMThread::PortableDirectChecks = VMThread::PortablePersonCheck = true;
    FSO::Common::TS1TickPolicy::SocialChecks = FSO::Common::TS1TickPolicy::ChoiceWords = true;
    TTABInteraction row;
    for (bool active : {false,true}) {
        enabled = active;
        calls = withArgs && active;
        for (int gender : {0,4,0,5}) {
            f.actor->SetPersonData(VMPersonDataVariable::Gender,gender);
            f.actor->SetAttribute(11,7);
            auto frame = std::make_shared<VMStackFrame>();
            frame->Routine = &f.parent;
            frame->Caller = frame->Callee = frame->StackObject = f.actor.get();
            frame->CodeOwner = &f.person;
            auto result = VMThread::EvaluateCheck(&f.context,f.actor.get(),frame,nullptr,nullptr,&row);
            need(result == (gender ? VMPrimitiveExitCode::RETURN_TRUE : VMPrimitiveExitCode::RETURN_FALSE),
                 "social block stale answer");
            need(f.actor->GetAttribute(11) == (gender ? 6+gender : 7), "social block repeated/lost local update");
        }
    }
    calls = enabled = FSO::Common::TS1TickPolicy::SocialChecks = FSO::Common::TS1TickPolicy::ChoiceWords = false;
    VMThread::PortableDirectChecks = VMThread::PortablePersonCheck = false;
    f.vm.EndPortableOwnerBudget();
}

static void choiceWords() {
    using Scope = Scopes::VMVariableScope;
    using Op = Primitives::VMExpressionOperator;
    Fixture f;
    ChoiceLookup lookup(f.vm, true);
    f.vm.BeginPortableOwnerPass([]{return false;});
    auto& fast = FSO::Common::TS1TickPolicy::ChoiceWords;
    auto& stack = FSO::Common::TS1TickPolicy::ChoiceStack;
    need(!stack, "choice stack default");
    need(!fast, "choice words default");
    VMThread::PortableDirectChecks = VMThread::PortablePersonCheck = true;
    need(VMThread::CanPrepareChoices(f.vm), "word dispatch disabled");
    f.parent.Locals = 1;
    auto& code = f.parent.Instructions;
    code.resize(7);
    auto expr = [&](int pc, Scope left, int l, Op kind, Scope right, int r, int yes, int no=255) {
        auto op = std::make_unique<Primitives::VMExpressionOperand>();
        op->LhsOwner = left; op->LhsData = l;
        op->Operator = kind;
        op->RhsOwner = right; op->RhsData = r;
        code[pc].Opcode = 2;
        code[pc].TruePointer = yes;
        code[pc].FalsePointer = no;
        code[pc].Operand = std::move(op);
    };
    expr(0,Scope::Local,0,Op::Assign,Scope::Literal,-32768,1);
    expr(1,Scope::Local,0,Op::MinusEquals,Scope::Literal,1,2);
    expr(2,Scope::Local,0,Op::Equals,Scope::Literal,32767,3);
    expr(3,Scope::Temps,1,Op::Assign,Scope::Local,0,4);
    // Side effects on the object must run once in the ordinary interpreter.
    expr(4,Scope::MyObjectAttributes,11,Op::PlusEquals,Scope::Literal,1,5);
    expr(5,Scope::StackObjectPersonData,int(VMPersonDataVariable::Gender),Op::IsFlagSet,Scope::Literal,3,6);
    expr(6,Scope::Temps,1,Op::GreaterThan,Scope::Literal,0,254);
    for (bool borrow : {false,true}) for (bool enabled : {false,true}) {
        stack = borrow;
        fast = enabled;
        for (int gender : {0,4,0}) {
            f.actor->SetPersonData(VMPersonDataVariable::Gender,gender);
            f.actor->SetAttribute(11,7);
            auto frame = std::make_shared<VMStackFrame>();
            frame->Routine = &f.parent;
            frame->Caller = frame->Callee = frame->StackObject = f.actor.get();
            frame->CodeOwner = &f.person;
            const auto result = VMThread::EvaluateCheck(&f.context,f.actor.get(),frame);
            need(result == (gender ? VMPrimitiveExitCode::RETURN_TRUE : VMPrimitiveExitCode::RETURN_FALSE),
                 "live choice branch");
            need(f.actor->GetAttribute(11)==8, "word fallback lost or repeated a write");
            need(frame->Locals[0]==32767, "word subtraction did not wrap");
        }
    }
    stack = false;
    fast = VMThread::PortableDirectChecks = VMThread::PortablePersonCheck = false;
    f.vm.EndPortableOwnerBudget();
}

static void socialPredicates() {
    using Scope = Scopes::VMVariableScope;
    using Op = Primitives::VMExpressionOperator;
    Fixture f;
    ChoiceLookup scope(f.vm,true);
    f.vm.BeginPortableOwnerPass([]{return false;});
    need(!VMThread::PortableChoicePredicates, "predicate path default");
    VMThread::PortablePersonCheck = true;
    auto& code = f.parent.Instructions;
    f.parent.ID = 0x2190;
    code.resize(20);
    auto expression = [&](int pc, Scope src, Op test, int rhs, int yes) {
        auto op = std::make_unique<Primitives::VMExpressionOperand>();
        op->LhsOwner = src;
        op->LhsData = src == Scope::MyObject ? int16_t(VMStackObjectVariable::Room) :
                      src == Scope::MyObjectAttributes ? 11 : int16_t(VMMotive::SleepState);
        op->Operator = test;
        op->RhsOwner = Scope::Literal;
        op->RhsData = rhs;
        code[pc].Opcode = 2;
        code[pc].TruePointer = yes;
        code[pc].FalsePointer = 255;
        code[pc].Operand = std::move(op);
    };
    expression(0,Scope::MyMotives,Op::LessThan,1,1);
    expression(1,Scope::StackObjectMotives,Op::Equals,-1,2);
    // A write must resume in the interpreter at the current instruction.
    expression(2,Scope::MyObjectAttributes,Op::Assign,37,254);
    for (bool fast : {false,true}) {
        VMThread::PortableChoicePredicates = fast;
        for (int value : {-1,0,1,-1}) {
            f.actor->SetMotiveData(VMMotive::SleepState,value);
            f.actor->SetAttribute(11,0);
            auto frame = std::make_shared<VMStackFrame>();
            frame->Routine = &f.parent;
            frame->Caller = frame->Callee = frame->StackObject = f.actor.get();
            frame->CodeOwner = &f.person;
            const auto result = VMThread::EvaluateCheck(&f.context,f.actor.get(),frame);
            need(result == (value == -1 ? VMPrimitiveExitCode::RETURN_TRUE : VMPrimitiveExitCode::RETURN_FALSE),
                 "social check did not use live motives");
            need(f.actor->GetAttribute(11) == (value == -1 ? 37 : 0), "social check lost a write");
        }
    }
    // With a higher caller, ordinary Room < 1023 is true but Room < 1024
    // asks the original handler to compare floors and must be false.
    f.target->Position(LotTilePos(80,64,1));
    f.actor->Position(LotTilePos(64,64,2));
    for (bool fast : {false,true}) {
        VMThread::PortableChoicePredicates = fast;
        for (int bound : {1023,1024}) {
            expression(0,Scope::MyObject,Op::LessThan,bound,254);
            auto frame = std::make_shared<VMStackFrame>();
            frame->Routine = &f.parent;
            frame->Caller = frame->StackObject = f.actor.get();
            frame->Callee = f.target.get();
            frame->CodeOwner = &f.person;
            const auto result = VMThread::EvaluateCheck(&f.context,f.actor.get(),frame);
            need(result == (bound == 1023 ? VMPrimitiveExitCode::RETURN_TRUE : VMPrimitiveExitCode::RETURN_FALSE),
                 "social predicate changed the level comparison");
        }
    }
    VMThread::PortableChoicePredicates = VMThread::PortablePersonCheck = false;
    f.vm.EndPortableOwnerBudget();
}

static void choiceFrameLifetime() {
    need(!VMThread::PortableChoiceFrames, "frame reservation default");
    Fixture f;
    configureResetEntries(f);
    f.vm.BeginPortableOwnerPass([]{return false;});
    VMThread::PortablePersonCheck = VMThread::PortableChoiceFrames = true;
    f.frame();
    auto* tree = f.iff.Get<BHAV>(4096);
    Primitives::VMSubRoutineOperand args{};
    auto& owner = f.thread();
    for (int i=0; i<10; ++i)
        owner.ExecuteSubRoutine(owner.Stack.back().get(),tree,&f.object,args);
    need(owner.Stack.size()==11, "long-lived stack incomplete");
    owner.Stack.back()->Args[0] = 73;
    VMThread check(&f.context,f.actor.get(),5);
    check.IsCheck = true;
    auto enter = [&] {
        check.ExecuteSubRoutine(owner.Stack.back().get(),tree,&f.object,args);
        need(check.Stack.size()==1, "missing check frame");
    };
    enter();
    std::weak_ptr<VMStackFrame> slot = check.Stack.back();
    check.Stack.back()->TS1MotionToken = 72;
    check.DropFrames();
    need(!slot.expired(), "resident scripts exhausted check storage");
    enter();
    need(check.Stack.back()==slot.lock(), "check did not reuse its frame");
    need(!check.Stack.back()->TS1MotionToken, "check inherited motion token");
    auto retained = check.Stack.back();
    check.DropFrames();
    enter();
    need(check.Stack.back()!=retained, "still referenced check frame was recycled");
    need(owner.Stack.back()->Args[0]==73, "check clobbered suspended owner");
    check.DropFrames();
    VMThread::PortablePersonCheck = VMThread::PortableChoiceFrames = false;
    f.vm.EndPortableOwnerBudget();
}

static void addDowntownTest(Fixture& f) {
    auto* tree = new BHAV();
    tree->ChunkID = 424;
    tree->ChunkProcessed = true;
    auto compare = [&](Primitives::VMExpressionOperator op, int value, int yes) {
        BHAVInstruction ins;
        ins.Opcode = 2;
        ins.TruePointer = yes;
        ins.FalsePointer = 255;
        Primitives::VMExpressionOperand operand;
        operand.Operator = op;
        operand.LhsOwner = Scopes::VMVariableScope::Global;
        operand.LhsData = 10;
        operand.RhsOwner = Scopes::VMVariableScope::Literal;
        operand.RhsData = value;
        operand.Write(ins.Operand.data());
        tree->Instructions.push_back(ins);
    };
    compare(Primitives::VMExpressionOperator::GreaterThanOrEqualTo,40,1);
    compare(Primitives::VMExpressionOperator::LessThanOrEqualTo,49,254);
    f.iff.AddChunk(tree);
}

static void residentialChoice() {
    using Scope = Scopes::VMVariableScope;
    using Op = Primitives::VMExpressionOperator;
    Fixture f;
    auto* tree = new BHAV();
    tree->ChunkID = 321;
    tree->ChunkProcessed = true;
    tree->Locals = 1;
    addDowntownTest(f);
    auto expression = [&](Op op, Scope lhs, Scope rhs, int field, int yes, int no) {
        BHAVInstruction ins;
        ins.Opcode = 2;
        ins.TruePointer = yes;
        ins.FalsePointer = no;
        Primitives::VMExpressionOperand operand;
        operand.Operator = op;
        operand.LhsOwner = lhs;
        operand.LhsData = 0;
        operand.RhsOwner = rhs;
        operand.RhsData = field;
        operand.Write(ins.Operand.data());
        tree->Instructions.push_back(ins);
    };
    expression(Op::Assign, Scope::Local, Scope::Temps, 0, 1, 253);
    expression(Op::Assign, Scope::Temps, Scope::Global, 10, 2, 253);
    BHAVInstruction zone;
    zone.Opcode = 1;
    zone.TruePointer = 3;
    zone.FalsePointer = 253;
    Primitives::VMGenericTSOCallOperand operand;
    operand.Call = Model::VMGenericTSOCallMode(28);
    operand.Write(zone.Operand.data());
    tree->Instructions.push_back(zone);
    expression(Op::Equals, Scope::Temps, Scope::Literal, 0, 4, 5);
    expression(Op::Assign, Scope::Temps, Scope::Local, 0, 254, 253);
    expression(Op::Assign, Scope::Temps, Scope::Local, 0, 255, 253);
    f.iff.AddChunk(tree);
    FSO::Content::GameGlobalResource globals(&f.iff,nullptr);
    FSO::Content::GameGlobal global;
    global.Resource = &globals;
    f.context.Globals = &global;
    auto& call = f.parent.Instructions.front();
    call.Opcode = 321;
    call.Operand = std::make_unique<Primitives::VMSubRoutineOperand>();
    call.TruePointer = 254;
    call.FalsePointer = 255;
    ChoiceLookup scope(f.vm,true);
    f.vm.BeginPortableOwnerPass([]{return false;});
    VMThread::PortablePersonCheck = VMThread::PortableDirectChecks = true;
    auto& fast = FSO::Common::TS1TickPolicy::SocialChecks;
    need(!fast, "social checks default");
    for (bool enabled : {false,true}) {
        fast = enabled;
        need(!ScriptPerson(nullptr) && !ScriptPerson(f.target.get()) &&
             ScriptPerson(f.actor.get()) == f.actor.get(), "person type lookup changed");
        for (int lot : {0,90,92,93,94,98,127}) {
            f.vm.SetGlobalValue(10,lot);
            auto frame = std::make_shared<VMStackFrame>();
            frame->Routine = &f.parent;
            frame->Caller = frame->Callee = f.actor.get();
            frame->CodeOwner = &f.person;
            frame->StackObjectRawID = 1567;
            f.thread().TempRegisters[0] = -127;
            const auto result = VMThread::EvaluateCheck(&f.context,f.actor.get(),frame);
            need(result == (lot <= 92 ? VMPrimitiveExitCode::RETURN_TRUE : VMPrimitiveExitCode::RETURN_FALSE),
                 "residential choice changed");
            need(f.thread().TempRegisters[0] == -127, "residential choice changed temp zero");
        }
    }
    // A non-residential branch can immediately call the downtown check,
    // then compare the caller ID against a global using the same frame.
    auto& zones = FSO::Common::TS1TickPolicy::ChoiceZones;
    need(!zones, "choice zoning default");
    FSO::Common::TS1TickPolicy::ChoiceWords = true;
    auto& code = f.parent.Instructions;
    code.resize(3);
    code[0].FalsePointer = 1;
    code[1].Opcode = 424;
    code[1].Operand = std::make_unique<Primitives::VMSubRoutineOperand>();
    code[1].TruePointer = 254;
    code[1].FalsePointer = 2;
    auto compare = std::make_unique<Primitives::VMExpressionOperand>();
    compare->Operator = Op::NotEqualTo;
    compare->LhsOwner = Scope::MyObject;
    compare->LhsData = int(VMStackObjectVariable::ObjectId);
    compare->RhsOwner = Scope::Global;
    compare->RhsData = 3;
    code[2].Opcode = 2;
    code[2].Operand = std::move(compare);
    code[2].TruePointer = 254;
    code[2].FalsePointer = 255;
    for (bool enabled : {false,true}) {
        zones = enabled;
        for (int lot : {0,39,40,49,50,94}) for (int delta : {0,1}) {
            f.vm.SetGlobalValue(10,lot);
            f.vm.SetGlobalValue(3,f.actor->GetValue(VMStackObjectVariable::ObjectId) + delta);
            auto frame = std::make_shared<VMStackFrame>();
            frame->Routine = &f.parent;
            frame->Caller = frame->Callee = f.actor.get();
            frame->CodeOwner = &f.person;
            const auto result = VMThread::EvaluateCheck(&f.context,f.actor.get(),frame);
            const bool expected = lot == 0 || (lot >= 40 && lot <= 49) || delta != 0;
            need(result == (expected ? VMPrimitiveExitCode::RETURN_TRUE : VMPrimitiveExitCode::RETURN_FALSE),
                 "chained lot check or caller identity changed");
        }
    }
    zones = FSO::Common::TS1TickPolicy::ChoiceWords = false;
    fast = VMThread::PortableDirectChecks = VMThread::PortablePersonCheck = false;
    f.vm.EndPortableOwnerBudget();
}

static void choiceLotBoundaries() {
    Fixture f;
    addDowntownTest(f);
    FSO::Content::GameGlobalResource globals(&f.iff,nullptr);
    FSO::Content::GameGlobal global;
    global.Resource = &globals;
    f.context.Globals = &global;
    auto& call = f.parent.Instructions.front();
    call.Opcode = 424;
    call.Operand = std::make_unique<Primitives::VMSubRoutineOperand>();
    call.TruePointer = 254;
    call.FalsePointer = 255;
    ChoiceLookup scope(f.vm,true);
    f.vm.BeginPortableOwnerPass([]{return false;});
    VMThread::PortablePersonCheck = true;
    for (bool direct : {false,true}) {
        VMThread::PortableDirectChecks = direct;
        for (int lot : {39,40,49,50}) {
            f.vm.SetGlobalValue(10,lot);
            auto frame = std::make_shared<VMStackFrame>();
            frame->Routine = &f.parent;
            frame->Caller = frame->Callee = f.actor.get();
            frame->CodeOwner = &f.person;
            const auto result = VMThread::EvaluateCheck(&f.context,f.actor.get(),frame);
            const bool expected = lot >= 40 && lot <= 49;
            need(result == (expected ? VMPrimitiveExitCode::RETURN_TRUE : VMPrimitiveExitCode::RETURN_FALSE),
                 "lot bounds changed in autonomous check");
        }
    }
    VMThread::PortableDirectChecks = VMThread::PortablePersonCheck = false;
    f.vm.EndPortableOwnerBudget();
}

static void retainedDefinitions() {
    VMContext context{nullptr};
    VM vm{&context,nullptr};
    BHAV oldTree, newTree, alternate;
    for(auto* tree:{&oldTree,&newTree,&alternate}) {
        tree->ChunkID=8197;tree->ChunkProcessed=true;
    }
    std::optional<IffFile> file;
    file.emplace();
    FSO::Content::GameGlobalResource source(&*file,nullptr);
    file->AddChunk(&oldTree);
    auto lookup=[&](BHAV* expected) {
        ChoiceLookup scope(vm,true,true);
        auto* result=scope.Get(&source,8197);
        need(result==expected,"changed BHAV or IFF returned stale tree");
        return result ? scope.Assemble(result) : nullptr;
    };
    auto* first=lookup(&oldTree);
    need(first && lookup(&oldTree)==first,"lost routine between choices");
    VM::BHAVChanged(&oldTree);
    auto* second=lookup(&oldTree);
    need(second && second!=first,"changed tree returned stale routine");
    file->RemoveChunk(&oldTree);
    need(!lookup(nullptr),"removed tree found");
    file->AddChunk(&newTree);
    auto* replacement=lookup(&newTree);
    need(replacement && replacement!=second,"replaced tree returned stale routine");
    auto* address=&*file;
    file.reset();
    file.emplace();
    need(address==&*file,"file address reuse fixture");
    source.Iff=&*file;
    file->AddChunk(&alternate);
    auto* reused=lookup(&alternate);
    need(reused && reused!=replacement,"file address reuse returned stale routine");
    file->MoveAndSwap(&alternate,8200);
    need(!lookup(nullptr),"old number survived move");
    file->MoveAndSwap(&alternate,8197);
    need(lookup(&alternate)==reused,"moved tree unavailable");
}

static void choiceLookupScope() {
    VMContext context{nullptr};
    VM vm{&context,nullptr};
    BHAV local, other, collision;
    IffFile a, b;
    FSO::Content::GameGlobalResource first(&a,nullptr), second(&b,nullptr);
    local.ChunkID = other.ChunkID = 8192;
    collision.ChunkID = 8704;
    local.ChunkProcessed = other.ChunkProcessed = collision.ChunkProcessed = true;
    a.AddChunk(&local);
    b.AddChunk(&other);
    need(!VMThread::PortableChoiceLookup && !vm.ActiveChoiceLookup,"choice reuse default");
    {
        ChoiceLookup outer(vm,true);
        need(vm.ActiveChoiceLookup == &outer,"missing choice scope");
        need(!outer.Get(nullptr,8192),"missing resource");
        need(outer.Get(&first,8192) == &local,"first source");
        need(outer.Get(&second,8192) == &other,"wrong source for same number");
        need(!outer.Get(&first,8704),"wrong result for missing tree");
        a.AddChunk(&collision);
        need(outer.Get(&first,8704) == &collision,"cached a missing tree");
        need(outer.Get(&first,8192) == &local,"table collision");
        {
            ChoiceLookup nested(vm,true);
            need(vm.ActiveChoiceLookup == &nested,"nested choice sharing caller");
            ChoiceLookup disabled(vm,false);
            need(!vm.ActiveChoiceLookup,"unexpected outer cache");
        }
        need(vm.ActiveChoiceLookup == &outer,"caller scope not restored");
    }
    need(!vm.ActiveChoiceLookup,"cache survived a decision");
    need(!VMThread::PortableChoiceDefinitions, "compiled definitions default");
    {
        ChoiceLookup cache(vm, true, true);
        auto* code = cache.Assemble(&local);
        need(code && cache.Assemble(&local) == code, "assembled routine reuse");
        need(cache.Assemble(&other) != code, "routine resource collision");
        need(cache.Assemble(&local) == code, "routine lookup after collision");
        using Shape = ChoiceLookup::Shape;
        need(!FSO::Common::TS1TickPolicy::ChoiceShapes, "choice shape default");
        int calls = 0;
        auto verify = [&] { ++calls; return true; };
        auto reject = [] { return false; };
        need(!cache.Matches(Shape::Age, code, reject), "unknown pattern accepted");
        need(cache.Matches(Shape::Age, code, verify), "failed validation cached");
        need(cache.Matches(Shape::Age, code, verify) && calls == 1, "pattern revalidated");
        need(!cache.Matches(Shape::Zone, code, reject), "pattern collision");
        need(!cache.Matches(Shape::Age, cache.Assemble(&other), reject), "resource alias");
        {
            ChoiceLookup nested(vm, true, true);
            need(!nested.Matches(Shape::Age, code, reject), "nested decision reused shape");
        }
        VM::BHAVChanged(&local);
        need(!cache.Matches(Shape::Age, code, reject), "stale shape version");
        need(!cache.Matches(Shape::Age, cache.Assemble(&local), reject), "stale routine");
        need(cache.Assemble(&local) != code, "stale compiled definition");
        TTABInteraction one, two;
        std::unordered_map<uint32_t, TTABInteraction*> left{{1, &one}}, right{{1, &two}};
        need(ChoiceLookup::LookupRow(left, 1, &cache) == &one, "row lookup");
        need(ChoiceLookup::LookupRow(right, 1, &cache) == &two, "row table collision");
        need(!ChoiceLookup::LookupRow(left, 257, &cache), "row miss");
        left[257] = &two;
        need(ChoiceLookup::LookupRow(left, 257, &cache) == &two, "late row");
        need(ChoiceLookup::LookupRow(left, 1, nullptr) == &one, "original row lookup");
    }
}
#endif

int main() {
    try {
        VM::UseWorld(false);
#if defined(ODH_VITA_REUSE_CHOICE_WORKSPACE) && defined(ODH_VITA_R2_PREVIEW)
        choiceLookupScope();
        auto& index = FSO::Common::TS1TickPolicy::ChoiceIndex;
        need(!index, "choice index default");
        retainedDefinitions();
        index = true;
        retainedDefinitions();
        index = false;
        choiceFrameLifetime();
        choiceLotBoundaries();
        residentialChoice();
        personFlagWalk();
        socialPreviewContract();
        socialBlock();
        socialBlock(true);
        choiceWords();
        socialPredicates();
#endif
        duplicateReturns();functionalFlags();occupiedDiningSurfaceCall();retainedContextIcon();genericIconReplacesRemovalReference();isolationAndAbandonment();
        removedTarget();removedPetRestartsMainWithoutReset3();removedIconOnly();removedPendingIcon();
        moveAsideDestinationLifetime();removedLegacyMoveAside();failureUsesStackObject();namedChildUsesStackObject();
        std::printf("TS1 object-use lifecycle: %d checks passed\n",checks);return 0;
    } catch(const std::exception& e) {std::fprintf(stderr,"TS1 object-use: %s\n",e.what());return 1;}
}
