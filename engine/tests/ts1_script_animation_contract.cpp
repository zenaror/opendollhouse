// SPDX-License-Identifier: MPL-2.0
// Actual opcode44 with synthetic assets: model-owned admission, FIFO and terminal state.
#include "simantics/primitives/VMAnimateSim.h"
#include "simantics/primitives/VMChangeSuitOrAccessory.h"
#include "simantics/engine/VMRoutingFrame.h"
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMThread.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/model/VMPersonDataVariable.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/STR.h"
#include "content/ContentManager.h"
#include <cstdio>
#include <stdexcept>
using namespace FSO::SimAntics;
using namespace FSO::SimAntics::Engine;
using namespace FSO::SimAntics::Model;
using namespace FSO::SimAntics::Primitives;
namespace IFF=FSO::Files::Formats::IFF;
namespace VB=FSO::Vitaboy;
namespace {
int checks=0;
void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);++checks;}
struct Fixture {
    IFF::IffFile Iff;
    FSO::Content::GameObjectResource Resource{&Iff,nullptr,nullptr,"script-animation",true};
    IFF::Chunks::OBJD Definition;
    FSO::Content::GameObject Object;
    VMContext Context{nullptr};
    VM Machine{&Context,nullptr};
    std::unique_ptr<VMAvatar> Actor;
    VMStackFrame Frame;
    VMAnimateSim Primitive;
    VB::Animation* A=nullptr;
    VB::Animation* B=nullptr;
    std::shared_ptr<VMAnimationState> Foreground,Background,Carry;
    Fixture() {
        Machine.TS1=true;Machine.GlobalState.resize(38,0);Context.Clock->Ticks=600;
        Definition.AnimationTableID=129;Object.OBJ=&Definition;Object.Resource=&Resource;
        auto table=new IFF::Chunks::STR();table->ChunkID=129;table->ChunkProcessed=true;
        table->LanguageSets.resize(20);table->LanguageSets[0].Strings.resize(3);
        table->LanguageSets[0].Strings[1].Value="fixture-script-a";
        table->LanguageSets[0].Strings[2].Value="fixture-script-b";Iff.AddChunk(table);
        Actor=std::make_unique<VMAvatar>(&Object);Actor->ObjectID=1;
        Actor->Thread=std::make_unique<VMThread>(&Context,Actor.get(),16);
        Actor->SetPersonData(VMPersonDataVariable::PersonsAge,30);
        Frame.Thread=Actor->Thread.get();Frame.Caller=Frame.Callee=Frame.StackObject=Actor.get();
        Frame.CodeOwner=&Object;Frame.Args.resize(4,55);Frame.Locals.resize(4,66);
        A=FSO::Content::Content::Get()->AvatarAnimations->Get("fixture-script-a.anim");
        B=FSO::Content::Content::Get()->AvatarAnimations->Get("fixture-script-b.anim");
        check(A&&B&&A!=B,"two distinct synthetic script animation resources resolve");
        A->Duration=B->Duration=1000;
        Foreground=std::make_shared<VMAnimationState>(A,false);Foreground->TS1ScriptAnimation=true;
        Background=std::make_shared<VMAnimationState>(B,false);Background->TS1ScriptAnimation=true;
        Carry=std::make_shared<VMAnimationState>(B,false);Carry->TS1ScriptAnimation=true;
        Actor->StartTS1Animation(Foreground);Actor->StartTS1Animation(Background);Actor->StartTS1Animation(Carry);
        Actor->Animations={Foreground};Actor->TS1BackgroundAnimationState=Background;
        Actor->TS1BackgroundPosture=0;Actor->CarryAnimationState=Carry;
        Actor->TS1AnimationController.ScriptActive=1;Actor->TS1AnimationController.ModelState=0;
    }
    VMPrimitiveExitCode Execute(unsigned mode=0,unsigned id=1,unsigned count=0,unsigned flags=0) {
        VMAnimateSimOperand operand;operand.AnimationID=id;operand.ExpectedEventCount=count;
        operand.Source=FSO::SimAntics::Engine::Scopes::VMAnimationScope::Object;
        operand.Flags=(mode&1)|((mode&2)<<3)|flags;operand.LocalEventNumber=1;
        return Primitive.Execute(&Frame,&operand);
    }
};
void RemoveClassicAccessory() {
    Fixture f;
    auto table = new IFF::Chunks::STR();
    table->ChunkID = 304;
    table->ChunkProcessed = true;
    table->LanguageSets.resize(20);
    table->LanguageSets[0].Strings.resize(1);
    table->LanguageSets[0].Strings[0].Value = "FixtureBoardB";
    f.Iff.AddChunk(table);

    f.Actor->BoundAppearances = {"fixtureboardb", "FIXTUREBOARDB.APR", "fixtureboardc"};
    VMChangeSuitOrAccessoryOperand operand;
    operand.SuitScope = Scopes::VMSuitScope::Object;
    operand.SuitData = 0;
    operand.Flags = VMChangeSuitOrAccessoryFlags::Remove;
    VMChangeSuitOrAccessory primitive;
    check(primitive.Execute(&f.Frame, &operand) == VMPrimitiveExitCode::GOTO_TRUE &&
          f.Actor->BoundAppearances == std::unordered_set<std::string>{"fixtureboardc"},
          "removal clears classic and suffixed spellings of the authored accessory");
}

void Admission() {
    Fixture f;auto& state=f.Actor->TS1AnimationController;
    state.ScriptActive=0;state.EventsRun=9;state.Events={123,456};f.Foreground->EndReached=true;
    state.MotionCode=20;
    check(f.Execute()==VMPrimitiveExitCode::CONTINUE_NEXT_TICK,"new foreground admission waits on newly started clip");
    auto started=f.Actor->CurrentAnimationState();
    check(started&&started!=f.Foreground.get()&&started->Anim==f.A&&!started->EndReached,
        "inactive script starts anew even when foreground resource pointer already matches");
    check(state.ScriptActive==1&&state.EventsRun==0&&state.Events.empty()&&state.ModelState==0,
        "new script admission resets expected counter and shared FIFO exactly once");
    check(state.MotionCode==-1,"a new script clip cannot keep the previous gait selector");
    check(f.Actor->TS1BackgroundAnimationState==f.Background&&f.Actor->CarryAnimationState==f.Carry,
        "ordinary foreground admission preserves background and carry");
    state.Events={0};
    check(f.Execute(0,2,1)==VMPrimitiveExitCode::GOTO_FALSE,
        "active script polls FIFO when the current operand names another resource");
    check(f.Actor->CurrentAnimationState()==started&&state.EventsRun==1&&f.Frame.Args[0]==0,
        "active script does not restart due to asset mismatch");
    f.Frame.CodeOwner=nullptr;
    check(f.Execute(0,65535)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK,
        "active foreground poll does not dereference an asset owner or resolve an invalid clip ID");
    check(f.Actor->CurrentAnimationState()==started,"asset-free active poll retains foreground identity");
}
void ForegroundTransfer() {
    Fixture f;
    auto& model = f.Actor->TS1AnimationController;
    model.MotionForegroundTransfer = 1;
    check(f.Execute(1) == VMPrimitiveExitCode::GOTO_TRUE &&
          f.Execute(2) == VMPrimitiveExitCode::GOTO_TRUE &&
          model.MotionForegroundTransfer == 1,
          "background and carry starts preserve the pending foreground transfer");
    check(f.Execute() == VMPrimitiveExitCode::CONTINUE_NEXT_TICK &&
          f.Actor->CurrentAnimationState() == f.Foreground.get() &&
          model.MotionForegroundTransfer == 1,
          "polling the active foreground leaves the transfer pending");

    model.ScriptActive = 0;
    check(f.Execute() == VMPrimitiveExitCode::CONTINUE_NEXT_TICK,
          "new foreground begins after the motion");
    const auto* clip = f.Actor->CurrentAnimationState();
    check(clip && clip != f.Foreground.get() && clip->TS1CompositionPriority == 6 &&
          clip->TS1RootTranslationMode == 0 && clip->TS1RootRotationMode == 0 &&
          model.MotionForegroundTransfer == 0,
          "new foreground applies the transfer once");
    check(f.Actor->CarryAnimationState && f.Actor->CarryAnimationState->TS1CompositionPriority == 10,
          "the transfer preserves the independent carry channel");

    model.ScriptActive = 0;
    check(f.Execute(0, 2) == VMPrimitiveExitCode::CONTINUE_NEXT_TICK,
          "another foreground begins without a new motion");
    clip = f.Actor->CurrentAnimationState();
    check(clip && clip->Anim == f.B && clip->TS1CompositionPriority == 1 &&
          !clip->HasTS1RootCompositionModes(), "the next foreground uses ordinary composition");
}

void SharedEvents() {
    Fixture f;auto& state=f.Actor->TS1AnimationController;
    state.Events={1,0,65536,100,-1,-65536};
    check(f.Execute(0,1,1)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK,
        "out-of-order sequential xevt is consumed and waits");
    check(state.EventsRun==0&&state.Events.front()==0&&f.Frame.Args[0]==55,
        "invalid extra event does not increment expected count or write the script variable");
    check(f.Execute(0,1,1)==VMPrimitiveExitCode::GOTO_FALSE&&f.Frame.Args[0]==0&&state.EventsRun==1,
        "matching sequential xevt advances expected count and writes parameter0");
    check(f.Execute(0,1,1,32)==VMPrimitiveExitCode::GOTO_FALSE&&f.Frame.Locals[1]==0,
        "wide positive xevt is classified as special before final int16 local narrowing");
    check(state.EventsRun==1&&state.Events.front()==100,
        "special event does not change sequential count and FIFO order is retained");
    check(f.Execute(0,1,1)==VMPrimitiveExitCode::GOTO_FALSE&&f.Frame.Args[0]==100&&state.EventsRun==1,
        "event100 is forwarded without consuming a sequential expected index");
    check(f.Execute(0,1,1)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK&&state.EventsRun==1,
        "negative xevt is not a special event");
    check(f.Execute(0,1,1)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK&&state.Events.empty()&&f.Frame.Args[0]==100,
        "wide negative xevt is not prematurely narrowed into a matching index");
    state.Events={INT32_MAX};
    check(f.Execute(0,1,1)==VMPrimitiveExitCode::GOTO_FALSE&&f.Frame.Args[0]==-1&&state.EventsRun==1,
        "special signed32 maximum narrows only at the script variable store");
    // Deliberately model-owned events: no per-foreground queue has been populated.
    check(f.Foreground->EventQueue.empty()&&f.Background->EventQueue.empty()&&f.Carry->EventQueue.empty(),
        "script FIFO processing is independent of legacy per-clip queues");
}
void ReverseAndSignedCounts() {
    Fixture f;auto& state=f.Actor->TS1AnimationController;
    state.Events={2,1,0};f.Foreground->PlayingBackwards=true;
    for(int expected:{2,1,0})
        check(f.Execute(0,1,3,2)==VMPrimitiveExitCode::GOTO_FALSE&&f.Frame.Args[0]==expected,
            "backwards script accepts expected xevts in reverse order");
    check(state.EventsRun==3&&state.Events.empty(),"reverse accepted count increments independently of event index");
    for(unsigned raw:{128u,255u}) {
        state.ScriptActive=1;state.ModelState=0;state.EventsRun=0;state.Events={0};
        f.Foreground->EndReached=true;
        check(f.Execute(0,1,raw)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK&&state.Events.empty()&&state.EventsRun==0,
            "expected-event count is signed int8 so raw128/255 reject sequential event0");
        check(f.Execute(0,1,raw)==VMPrimitiveExitCode::GOTO_TRUE&&state.EventsRun==0,
            "negative signed expected count produces no fabricated missing events");
    }
}
void TerminalAndReset() {
    Fixture f;auto& state=f.Actor->TS1AnimationController;
    f.Actor->Animations.clear();state.EventsRun=0;
    check(f.Execute(0,2,2)==VMPrimitiveExitCode::GOTO_FALSE&&f.Frame.Args[0]==0,
        "active script with null foreground synthesizes first missing event without restarting a clip");
    check(f.Execute(0,2,2)==VMPrimitiveExitCode::GOTO_FALSE&&f.Frame.Args[0]==1&&state.EventsRun==2,
        "null foreground emits one synthetic event per poll");
    check(f.Execute(0,2,2)==VMPrimitiveExitCode::GOTO_TRUE&&state.ScriptActive==0&&f.Actor->Animations.empty(),
        "null foreground completes after expected events are exhausted");
    for(unsigned mode:{0u,1u,2u,3u}) {
        state.ScriptActive=1;state.ModelState=0;state.EventsRun=7;state.Events={0,123456};
        state.MotionCode=20;
        f.Actor->Animations={f.Foreground};f.Actor->TS1BackgroundAnimationState=f.Background;
        f.Actor->CarryAnimationState=f.Carry;
        check(f.Execute(mode,0)==VMPrimitiveExitCode::GOTO_TRUE,
            "zero-ID reset is immediate in every channel mode");
        check(state.ScriptActive==1&&state.EventsRun==7&&state.Events==std::vector<int32_t>({0,123456}),
            "zero-ID reset preserves model admission, expected-event counter and shared FIFO");
        check(state.MotionCode==((mode==0 || mode==3) ? -1 : 20),
            "only a foreground reset clears the gait selector");
    }
    state.ScriptActive=1;state.ModelState=0;state.EventsRun=0;state.Events.clear();state.CarrySuppressed=1;
    f.Actor->Animations={f.Foreground};f.Foreground->EndReached=true;
    f.Actor->SetPersonData(VMPersonDataVariable::UnusedAndDoNotUse,77);
    check(f.Execute()==VMPrimitiveExitCode::GOTO_TRUE,"ended foreground finishes normal script");
    check(f.Actor->CurrentAnimationState()==f.Foreground.get()&&f.Foreground->EndReached,
        "normal completion retains terminal foreground pose rather than clearing the channel");
    check(state.ScriptActive==0&&state.CarrySuppressed==0&&state.ModelState==3
        &&f.Actor->GetPersonData(VMPersonDataVariable::UnusedAndDoNotUse)==0,
        "normal completion resets admission, suppression, posture state and person19");
}
void CustomCarryAndGate() {
    Fixture f;auto& state=f.Actor->TS1AnimationController;
    state.ScriptActive=0;state.CarryKind=6;state.CarryCachedIndex=0;
    check(f.Execute(3)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK,"mode3 admits new waiting foreground");
    check(!f.Actor->CarryAnimationState&&state.CarryKind==6&&state.CarryCachedIndex==-1&&state.CarrySuppressed==1,
        "mode3 clears carry and sets suppression/cache without erasing custom carry kind6");
    f.Actor->CarryAnimationState=f.Carry;
    check(f.Execute(3)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK&&f.Actor->CarryAnimationState==f.Carry,
        "mode3 active poll does not repeat initialization or clear a later carry producer");
    f.Frame.Args.clear();state.Events={100};
    for(int badState:{-1,4,9}) {
        state.ModelState=badState;
        check(f.Execute(0,65535,0,4)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK,
            "model-state gate runs before invalid parameter animation ID lookup");
        check(state.Events==std::vector<int32_t>{100},"rejected model state does not poll or mutate shared events");
    }
}
void FallbackAndPromotion() {
    Fixture f;auto& state=f.Actor->TS1AnimationController;state.ScriptActive=0;
    f.Actor->WalkAnimations[0x25]="fixture-script-b";
    check(f.Execute(0,99,0,2)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK,
        "missing requested clip starts source fallback");
    check(f.Actor->CurrentAnimationState()->Anim==f.B&&!f.Actor->CurrentAnimationState()->PlayingBackwards,
        "fallback explicitly plays forward despite reverse operand");
    state=VMTS1AnimationControllerState{};state.OriginalLifecycle=false;
    f.Actor->Animations.clear();f.Actor->CarryAnimationState.reset();
    f.Background->TS1ScriptAnimation=false;f.Background->TS1Phase=.4f;
    f.Actor->TS1BackgroundAnimationState=f.Background;
    f.Execute(1,0);
    check(!state.OriginalLifecycle&&!f.Actor->TS1BackgroundAnimationState,
        "legacy background is reset by authored command without promotion or event replay");
    check(f.Execute()==VMPrimitiveExitCode::CONTINUE_NEXT_TICK&&state.OriginalLifecycle&&state.ScriptActive==1,
        "complete channel quiescence permits new source admission without guessed event history");
}
void MissingOptionalClip() {
    Fixture f;
    check(f.Execute(1,99,0,128)==VMPrimitiveExitCode::GOTO_TRUE &&
          f.Actor->TS1RawAnimationClock && f.Actor->TS1BackgroundAnimationState==f.Background,
          "missing background clip returns immediately, updates the clock and keeps the current background");
    check(f.Execute(2,99)==VMPrimitiveExitCode::GOTO_TRUE &&
          !f.Actor->TS1RawAnimationClock && f.Actor->CarryAnimationState==f.Carry,
          "missing custom carry clip returns immediately and keeps the current carry pose");
    f.Actor->CarryAnimationState.reset();
    check(f.Execute(2,99)==VMPrimitiveExitCode::GOTO_TRUE && !f.Actor->CarryAnimationState,
          "missing custom carry clip returns immediately on an empty channel");
}
void ParameterAnimationBank() {
    Fixture f;
    IFF::IffFile stackIff;
    FSO::Content::GameObjectResource stackResource{&stackIff,nullptr,nullptr,"animation-target",true};
    IFF::Chunks::OBJD stackDefinition;
    stackDefinition.AnimationTableID=200;
    FSO::Content::GameObject stackObject;
    stackObject.OBJ=&stackDefinition;
    stackObject.Resource=&stackResource;
    for (const auto id : {129, 200}) {
        auto* table=new IFF::Chunks::STR();
        table->ChunkID=id;
        table->ChunkProcessed=true;
        table->LanguageSets.resize(20);
        table->LanguageSets[0].Strings.resize(3);
        table->LanguageSets[0].Strings[1].Value=id==129 ? "fixture-script-b" : "fixture-script-a";
        stackIff.AddChunk(table);
    }
    VMGameObject target(&stackObject,nullptr);
    f.Frame.StackObject=&target;
    f.Frame.Args[0]=1;
    f.Actor->TS1AnimationController.ScriptActive=0;
    check(f.Execute(0,0,0,4)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK &&
          f.Actor->CurrentAnimationState() && f.Actor->CurrentAnimationState()->Anim==f.B,
          "parameterized foreground uses the target's fixed object bank");
    check(f.Execute(1,0,0,4)==VMPrimitiveExitCode::GOTO_TRUE &&
          f.Actor->TS1BackgroundAnimationState && f.Actor->TS1BackgroundAnimationState->Anim==f.B,
          "parameterized background uses the target's fixed object bank");
    check(f.Execute(1,1)==VMPrimitiveExitCode::GOTO_TRUE &&
          f.Actor->TS1BackgroundAnimationState->Anim==f.A,
          "literal background retains the script owner's object bank");
    const auto background=f.Actor->TS1BackgroundAnimationState;
    f.Frame.StackObject=nullptr;
    check(f.Execute(1,0,0,4)==VMPrimitiveExitCode::GOTO_TRUE &&
          f.Actor->TS1BackgroundAnimationState==background,
          "missing parameterized target cannot replace the clip using the script owner's bank");
    f.Frame.Args[0]=0;
    check(f.Execute(1,0,0,4)==VMPrimitiveExitCode::GOTO_TRUE &&
          !f.Actor->TS1BackgroundAnimationState,
          "parameterized zero ID resets the channel without a target");
}
void PairedForegroundAnimationBank() {
    Fixture f;
    for (const auto id : {130, 131, 132}) {
        auto* table = new IFF::Chunks::STR();
        table->ChunkID = id;
        table->ChunkProcessed = true;
        table->LanguageSets.resize(20);
        table->LanguageSets[0].Strings.resize(3);
        table->LanguageSets[0].Strings[1].Value = id == 130 ? "fixture-script-a" : "fixture-script-b";
        f.Iff.AddChunk(table);
    }
    VMGameObject target(&f.Object, nullptr);
    VMAvatar partner(&f.Object);
    auto action = std::make_shared<VMQueuedAction>();
    action->Callee = &target;
    f.Actor->Thread->Queue.push_back(action);
    f.Actor->Thread->ActiveQueueBlock = 0;
    f.Actor->Thread->TS1FlaggedUseTarget = &partner;
    f.Actor->Thread->TS1ObjectUses.push_back({&target, 1, 0});

    for (const bool child : {false, true}) {
        f.Actor->SetPersonData(VMPersonDataVariable::PersonsAge, child ? 9 : 27);
        partner.SetPersonData(VMPersonDataVariable::PersonsAge, child ? 27 : 9);
        f.Actor->TS1AnimationController.OriginalLifecycle = true;
        f.Actor->TS1AnimationController.ScriptActive = 0;
        check(f.Execute() == VMPrimitiveExitCode::CONTINUE_NEXT_TICK &&
              f.Actor->CurrentAnimationState()->Anim == f.B,
              "a mixed-age foreground selects the caller-to-partner animation bank");

        const auto restoredClip = f.Actor->Animations.front();
        f.Actor->TS1AnimationController.OriginalLifecycle = false;
        check(f.Execute() == VMPrimitiveExitCode::CONTINUE_NEXT_TICK &&
              f.Actor->Animations.front() == restoredClip,
              "a classic mixed-age animation continues the loaded clip");
    }

    f.Actor->SetPersonData(VMPersonDataVariable::PersonsAge, 27);
    partner.SetPersonData(VMPersonDataVariable::PersonsAge, 9);
    check(f.Execute(1) == VMPrimitiveExitCode::GOTO_TRUE &&
          f.Actor->TS1BackgroundAnimationState->Anim == f.A,
          "a paired interaction leaves the background animation bank unchanged");
    VMGameObject unrelatedInstance(&f.Object, nullptr);
    f.Actor->Thread->TS1ObjectUses.back().Target = &unrelatedInstance;
    f.Actor->TS1AnimationController.OriginalLifecycle = true;
    f.Actor->TS1AnimationController.ScriptActive = 0;
    check(f.Execute() == VMPrimitiveExitCode::CONTINUE_NEXT_TICK &&
          f.Actor->CurrentAnimationState()->Anim == f.A,
          "another instance of the same object does not change the foreground bank");
}
void AnimationBankLanguage() {
    using IFF::Chunks::STR;
    using IFF::Chunks::STRLangCode;
    Fixture f;
    auto* table = f.Resource.Get<STR>(129);
    const auto language = STRLangCode::Portuguese;
    table->InitLanguageSet(language);
    table->SetString(1,"fixture-script-b",language);
    struct RestoreLanguage {
        STRLangCode Previous;
        ~RestoreLanguage() { STR::DefaultLangCode = Previous; }
    } restore{STR::DefaultLangCode};
    STR::DefaultLangCode = language;
    check(f.Execute(1)==VMPrimitiveExitCode::GOTO_TRUE &&
          f.Actor->TS1BackgroundAnimationState->Anim==f.A,
          "TS1 uses the base animation key in a translated game");
    check(table->GetString(1)=="fixture-script-b",
          "ordinary string lookups still use the selected language");
}
void InterruptibleAndPosture() {
    Fixture f;auto& state=f.Actor->TS1AnimationController;
    VB::TimePropertyListItem property;VB::PropertyListItem values;
    values.KeyPairs={{"interruptable","7"},{"interruptible","-2"}};
    property.Properties.Items={values};
    f.Actor->HandleTimePropsEvent(property,false,f.Background.get());
    check(f.Background->TS1ScriptInterruptible==-2&&f.Foreground->TS1ScriptInterruptible==0,
        "both spellings update emitting animation's raw signed field without changing unrelated foreground");
    f.Actor->HandleTimePropsEvent(property,false,f.Foreground.get());
    f.Actor->SetPersonData(VMPersonDataVariable::NonInterruptable,1);
    check(f.Execute()==VMPrimitiveExitCode::CONTINUE_NEXT_TICK,"interruptible clip still waits when original person predicate refuses");
    f.Actor->SetPersonData(VMPersonDataVariable::NonInterruptable,0);
    f.Machine.SetGlobalValue(10,0);f.Actor->SetMotiveDataFloat(VMMotive::Hunger,-100);
    check(f.Execute()==VMPrimitiveExitCode::GOTO_TRUE&&state.ScriptActive==0,
        "callback-enabled interruptible clip finishes through proven original person predicate");
    for(int modelState:{1,2})for(int decoration:{0,1}) {
        state.ModelState=modelState;f.Actor->Animations={f.Foreground};
        f.Actor->SetPersonData(VMPersonDataVariable::DecorationFlags,decoration);
        f.Actor->UpdateTS1ModelMotion();
        check((f.Actor->CurrentAnimationState()==nullptr)==(modelState==2||decoration==0),
            "source posture states clear foreground with exact DecorationFlags condition");
        check(state.ModelState==modelState,"posture foreground cleanup preserves original model state");
    }
}
void SharedOwnedModel() {
    Fixture f;auto& state=f.Actor->TS1AnimationController;state.ScriptActive=0;state.ModelState=3;
    VMRoutine routine;routine.ID=4096;routine.Instructions.resize(1);routine.Instructions[0].Opcode=22;
    auto parent=std::make_shared<VMStackFrame>(f.Frame);parent->Routine=&routine;parent->PrimitiveState=1;
    f.Actor->Thread->Stack={parent};
    const auto token=f.Actor->StartTS1MotionRequest(parent.get(),FSO::SimAntics::Engine::Routing::TS1MotionKind::Body,{{1,1},{2,1},{3,1}});
    check(token!=0,"source child script fixture owns a real body motion request");
    f.Actor->TS1ModelMotion.PathCursor=0;const auto path=f.Actor->TS1ModelMotion.Path;
    check(f.Execute()==VMPrimitiveExitCode::CONTINUE_NEXT_TICK&&state.ModelState==0&&f.Actor->TS1ModelMotion.ModelState==0,
        "script admission writes the one effective model state while parent retains ownership");
    f.Actor->UpdateTS1ModelMotion();
    check(f.Actor->TS1ModelMotion.Token==token&&f.Actor->TS1ModelMotion.Status==1&&
        f.Actor->TS1ModelMotion.PathCursor==0&&f.Actor->TS1ModelMotion.Path.size()==path.size(),
        "script state pauses kinematics without failing or consuming pending request");
    f.Actor->CurrentAnimationState()->EndReached=true;
    check(f.Execute()==VMPrimitiveExitCode::GOTO_TRUE&&state.ModelState==3&&f.Actor->TS1ModelMotion.ModelState==3,
        "script completion restores posture state in both native representations of source model190");
}

void StandUsesScriptMotionRate() {
    for (const auto [hurryable, run] : {std::pair{true, true}, {true, false}, {false, true}}) {
        Fixture f;
        auto& actor = *f.Actor;
        actor.TS1AnimationController.ModelState = 3;
        actor.TS1AnimationController.ScriptActive = 0;
        actor.SetValue(VMStackObjectVariable::WalkStyle, run);
        actor.TS1MotionRate = 1.4f;

        auto route = std::make_shared<VMRoutingFrame>();
        route->State = VMRoutingFrameState::STAND_FUNC;
        route->Caller = route->Callee = &actor;
        route->Thread = actor.Thread.get();

        VMRoutine stand;
        stand.Instructions.resize(1);
        auto operand = std::make_unique<VMAnimateSimOperand>();
        operand->AnimationID = 1;
        operand->Source = Scopes::VMAnimationScope::Object;
        operand->Flags = hurryable ? 64 : 0;
        stand.Instructions[0].Opcode = 44;
        stand.Instructions[0].Operand = std::move(operand);
        auto child = std::make_shared<VMStackFrame>(f.Frame);
        child->Routine = &stand;
        actor.Thread->Stack = {route, child};

        for (const float runningRate : {1.6f, 1.8f}) {
            actor.Tick();
            const auto* clip = actor.CurrentAnimationState();
            const auto rate = run ? runningRate : 1.4f;
            check(actor.TS1AnimationController.ModelState == 0 &&
                  actor.Thread->Stack.size() == 2 && clip && clip != f.Foreground.get(),
                  "stand routes must wait behind the newly admitted foreground script");
            check(std::abs(actor.TS1MotionRate - rate) < 0.00001f &&
                  std::abs(clip->Speed - (hurryable ? rate : 1.f)) < 0.00001f,
                  "the script state owns the model rate while standing up from the chair");
            ++f.Context.Clock->Ticks;
        }
    }
}
void LegacyStillInFlight() {
    Fixture f;auto& state=f.Actor->TS1AnimationController;
    state.OriginalLifecycle=false;state.Events={77777};
    check(f.Execute()==VMPrimitiveExitCode::CONTINUE_NEXT_TICK,
        "historic continuation with authored channels in flight still uses its legacy poll");
    check(!state.OriginalLifecycle&&state.Events==std::vector<int32_t>{77777}
        &&f.Actor->CurrentAnimationState()==f.Foreground.get(),
        "in-flight historic adapter is not promoted and does not consume the new model FIFO");
    auto pending=std::make_shared<VMQueuedAction>();
    pending->Priority=50;
    f.Actor->Thread->Queue={pending};
    f.Actor->SetPersonData(VMPersonDataVariable::Priority,50);
    check(f.Execute(0,1,1,8)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK,
        "an equal-priority action cannot wake an interruptible legacy clip");
    f.Actor->SetPersonData(VMPersonDataVariable::Priority,0);
    check(f.Execute(0,1,1)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK,
        "an uninterruptible legacy clip finishes normally despite the pending action");
    f.Foreground->EventQueue={100};
    check(f.Execute(0,1,1,8)==VMPrimitiveExitCode::GOTO_FALSE&&f.Frame.Args[0]==100&&
        f.Foreground->EventsRun==0&&f.Foreground->EventQueue.empty(),
        "legacy interrupt drains real events before synthesizing fallback events");
    f.Actor->Thread->Queue.clear();
    check(f.Execute(0,1,1,8)==VMPrimitiveExitCode::CONTINUE_NEXT_TICK&&f.Foreground->EventsRun==0,
        "a cleared notification leaves the interrupted event budget and clip intact");
    f.Actor->Thread->Queue={pending};
    check(f.Execute(0,1,1,8)==VMPrimitiveExitCode::GOTO_FALSE&&f.Frame.Args[0]==0,
        "interruptible legacy clip completes its expected event before yielding to input");
    check(f.Execute(0,1,1,8)==VMPrimitiveExitCode::GOTO_TRUE&&f.Actor->Animations.empty(),
        "interruptible legacy clip releases the foreground after events");
    check(!state.OriginalLifecycle&&state.Events==std::vector<int32_t>{77777}&&
        f.Actor->Thread->Queue.front()==pending,
        "legacy interrupt preserves the model event bank and pending action");
}
void LegacyTerminalEvents() {
    // The model bank restored from a DVD pose has an explicit origin even
    // while the loaded clip remains in the legacy adapter.
    {
        Fixture classic;
        auto& state = classic.Actor->TS1AnimationController;
        state.OriginalLifecycle = false;
        state.ClassicPoseEventsPending = true;
        state.Events = {1, 101, 0};
        check(classic.Execute(0, 1, 1) == VMPrimitiveExitCode::CONTINUE_NEXT_TICK &&
              state.Events == std::vector<int32_t>({101, 0}) && classic.Frame.Args[0] == 55,
              "out-of-order pose event must wait before the next callback");
        check(classic.Execute(0, 1, 1) == VMPrimitiveExitCode::GOTO_FALSE && classic.Frame.Args[0] == 101 &&
              classic.Foreground->EventsRun == 0 && state.ClassicPoseEventsPending,
              "pose auxiliary event must not consume a sequential index");
        check(classic.Execute(0, 1, 1) == VMPrimitiveExitCode::GOTO_FALSE && classic.Frame.Args[0] == 0 &&
              classic.Foreground->EventsRun == 1 && !state.ClassicPoseEventsPending && state.Events.empty(),
              "the last restored pose event must clear the pending state");
    }
    Fixture f;
    f.Actor->TS1AnimationController.OriginalLifecycle = false;
    f.Foreground->EndReached = true;
    f.Foreground->PlayingBackwards = true;
    f.Foreground->EventsRun = 1;
    f.Foreground->EventQueue = {100};
    check(f.Execute(0, 1, 3, 2) == VMPrimitiveExitCode::GOTO_FALSE && f.Frame.Args[0] == 100 &&
        f.Foreground->EventsRun == 1,
        "legacy natural completion drains a pending event without advancing synthetic events");
    for (int expected : {1, 0}) {
        check(f.Execute(0, 1, 3, 2) == VMPrimitiveExitCode::GOTO_FALSE && f.Frame.Args[0] == expected,
            "legacy natural completion emits remaining events in reverse order");
    }
    check(f.Execute(0, 1, 3, 2) == VMPrimitiveExitCode::GOTO_TRUE,
        "legacy reverse animation completes when its event budget is exhausted");
    for (unsigned raw : {128u, 255u}) {
        f.Foreground->EventsRun = 0;
        f.Foreground->EventQueue.clear();
        f.Actor->Animations = {f.Foreground};
        check(f.Execute(0, 1, raw) == VMPrimitiveExitCode::GOTO_TRUE && f.Foreground->EventsRun == 0,
            "legacy natural completion does not fabricate events for negative counts");
    }
}
void LegacyFrozenPoseStartsNewInvocation() {
    Fixture fixture;
    auto& actor = *fixture.Actor;
    actor.TS1AnimationController.OriginalLifecycle = false;
    actor.TS1AnimationController.ScriptActive = 0;
    auto& held = *fixture.Foreground;
    held.TS1ScriptAnimation = false;
    held.Speed = 0.f;
    held.TS1Phase = 1.f;
    held.EndReached = true;

    check(fixture.Execute() == VMPrimitiveExitCode::CONTINUE_NEXT_TICK,
          "a saved inactive pose cannot complete a new call to the same animation");
    const auto* started = actor.CurrentAnimationState();
    check(started && started != &held && started->Anim == fixture.A &&
          started->TS1ScriptAnimation && !started->EndReached && started->TS1Phase == 0.f,
          "the script owns a fresh first frame when it replaces the held pose");
}
void StandingRouteWithPassiveSeatedLoop() {
    Fixture f;
    auto& actor = *f.Actor;
    actor.TS1AnimationController.OriginalLifecycle = false;
    actor.TS1AnimationController.OriginalLocomotion = false;
    actor.TS1AnimationController.ScriptActive = 0;
    actor.Animations.clear();
    actor.CarryAnimationState.reset();
    actor.TS1BackgroundPosture = 1;
    actor.WalkAnimations[1] = f.B->Name;
    f.Background->Loop = true;
    f.Background->TS1CompositionPriority = -10;
    actor.SetPersonData(VMPersonDataVariable::Posture, 0);

    actor.AdoptTS1AnimationControllerWhenIdle(true);
    check(!actor.UsesTS1OriginalLocomotion(), "authored seated background still blocks adoption");
    f.Background->TS1ScriptAnimation = false;
    actor.AdoptTS1AnimationControllerWhenIdle();
    check(!actor.UsesTS1OriginalLocomotion(), "passive channels still require route admission");
    actor.AdoptTS1AnimationControllerWhenIdle(true);
    check(actor.UsesTS1OriginalLocomotion() && actor.TS1BackgroundAnimationState == f.Background,
          "standing route can adopt before sampling the new passive background");
}
}
int main(){try{
    const bool previous=VM::UseWorld();struct Restore{bool Value;~Restore(){VM::UseWorld(Value);}}restore{previous};
    VM::UseWorld(false);RemoveClassicAccessory();Admission();ForegroundTransfer();SharedEvents();ReverseAndSignedCounts();TerminalAndReset();CustomCarryAndGate();FallbackAndPromotion();MissingOptionalClip();ParameterAnimationBank();PairedForegroundAnimationBank();AnimationBankLanguage();InterruptibleAndPosture();SharedOwnedModel();LegacyStillInFlight();LegacyTerminalEvents();
    LegacyFrozenPoseStartsNewInvocation();
    StandingRouteWithPassiveSeatedLoop();StandUsesScriptMotionRate();
    std::printf("PASS %d TS1 script animation controls\n",checks);return 0;
}catch(const std::exception& e){std::fprintf(stderr,"FAIL %s\n",e.what());return 1;}}
