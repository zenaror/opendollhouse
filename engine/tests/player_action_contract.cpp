// SPDX-License-Identifier: MPL-2.0
// Data-free contract through the real LotSession -> VMEntity -> VMThread path.
// Fixture construction follows interaction_checkpoint_route_contract; private
// access supplies the session's existing context without adding a product API.
#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <stdexcept>
#include <cstdio>
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMTS1Neighbourhood.h"
#include "simantics/model/VMSetToNextCache.h"
#include "simantics/model/VMStackObjectVariable.h"
#include "simantics/primitives/VMExpression.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMQueuedAction.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/BHAV.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "files/formats/iff/chunks/TTAB.h"
#include "world/World.h"
#include "app/live/UIHeadlineRenderer.h"
#define private public
#include "app/LotSession.h"
#undef private
#include "app/LotScreen.h"
#include "app/UIStrings.h"
#include "app/buy/UIObjectHolder.h"
using namespace FSO::SimAntics;
using namespace FSO::SimAntics::Engine;
using namespace FSO::Files::Formats::IFF;
using namespace FSO::Files::Formats::IFF::Chunks;
static void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);std::printf("PASS %s\n",message);}
// Original DVD expression scope4/word62 and the exact target of its object-use
// push/pop were traced statically. This data-free fixture tests that contract,
// not the unobserved physical completion of making half of a commercial bed.
static void instanceUseContract(){
 using namespace FSO::SimAntics::Model;
 using namespace FSO::SimAntics::Entities;
 using namespace FSO::SimAntics::Primitives;
 VMContext context(nullptr);VM vm(&context,nullptr);vm.TS1=true;
 IffFile iff;FSO::Content::GameObjectResource resource(&iff,nullptr,nullptr,"instance-use-fixture",true);
 std::array<OBJD,4> defs;std::array<FSO::Content::GameObject,4> objects;
 for(int i=0;i<4;++i){defs[i].GUID=0x12340000+i;defs[i].InteractionGroupID=i==0?-1:i==1?1:i==2?-2:2;
  objects[i].OBJ=&defs[i];objects[i].GUID=defs[i].GUID;objects[i].Resource=&resource;}
 VMGameObject left(&objects[0],nullptr),leftPart(&objects[1],nullptr),right(&objects[2],nullptr),rightPart(&objects[3],nullptr);
 VMMultitileGroup group;group.Objects={&left,&leftPart,&right,&rightPart};
 for(auto e:group.Objects){e->MultitileGroup=&group;e->Thread=std::make_unique<VMThread>(&context,e,8);}
 VMAvatar sleeper(&objects[0]),awake(&objects[0]);sleeper.ObjectID=10;awake.ObjectID=11;
 sleeper.Thread=std::make_unique<VMThread>(&context,&sleeper,8);awake.Thread=std::make_unique<VMThread>(&context,&awake,8);
 // Live manager identities and real source-use ownership are distinct from
 // queue metadata. TS1 word62 has been source-owned since33d51eb1.
 for(auto* e:group.Objects)vm.AddEntity(e);
 vm.AddEntity(&sleeper);vm.AddEntity(&awake);
 using Neighborhood=FSO::SimAntics::Engine::Utils::VMTS1Neighbourhood;
 require(context.SetToNextCache->Avatars.size()==2,"complete live roster excludes non-avatar objects");
 require(&vm.AvatarQueryCandidates()==&vm.Entities,"desktop uses the original entity sequence");
 const auto sleeperNeighbor=sleeper.GetPersonData(VMPersonDataVariable::NeighborId);
 const auto awakeNeighbor=awake.GetPersonData(VMPersonDataVariable::NeighborId);
 const auto sleeperType=sleeper.GetPersonData(VMPersonDataVariable::PersonType);
 sleeper.SetPersonData(VMPersonDataVariable::NeighborId,47);
 awake.SetPersonData(VMPersonDataVariable::NeighborId,47);
 require(Neighborhood::FindAvatarForNeighbor(&vm,47)==&sleeper,"duplicate neighbor ID preserves object-ID order");
 sleeper.Dead=true;
 require(Neighborhood::FindAvatarForNeighbor(&vm,47)==&awake,"roster lookup skips dead avatars");
 sleeper.Dead=false;
 sleeper.SetPersonData(VMPersonDataVariable::NeighborId,48);
 sleeper.SetPersonData(VMPersonDataVariable::PersonType,11);
 VMStackFrame neighborRead;neighborRead.Thread=sleeper.Thread.get();neighborRead.Caller=&sleeper;
 require(Neighborhood::FindAvatarForNeighbor(&vm,47)==&awake &&
  Neighborhood::GetNeighborPersonData(&neighborRead,48,32)==11,"roster reads current live neighbor data after ID changes");
 VMAvatar uncached(&objects[0]);uncached.SetPersonData(VMPersonDataVariable::NeighborId,49);
 uncached.GhostImage=true;uncached.Thread=std::make_unique<VMThread>(&context,&uncached,8);
 auto ghostFrame=std::make_shared<VMStackFrame>();ghostFrame->Callee=&left;
 uncached.Thread->Stack.push_back(ghostFrame);
 vm.Entities.push_back(&uncached);
 require(&vm.AvatarQueryCandidates()==&vm.Entities && Neighborhood::FindAvatarForNeighbor(&vm,49)==&uncached,
  "desktop neighbor lookup preserves an uncached living ghost");
 require(left.IsInUse(&context,false),"desktop object use sees an uncached ghost's stack");
 uncached.Dead=true;
 require(Neighborhood::FindAvatarForNeighbor(&vm,49)==nullptr && left.IsInUse(&context,false),
  "desktop preserves distinct dead-avatar rules for neighbor and use queries");
 vm.Entities.pop_back();
 uncached.Thread->Stack.clear();uncached.Thread.reset();
 require(&vm.AvatarQueryCandidates()==&vm.Entities,"desktop keeps its entity sequence with a complete roster");
 sleeper.SetPersonData(VMPersonDataVariable::NeighborId,sleeperNeighbor);
 awake.SetPersonData(VMPersonDataVariable::NeighborId,awakeNeighbor);
 sleeper.SetPersonData(VMPersonDataVariable::PersonType,sleeperType);
 auto use=std::make_shared<VMQueuedAction>();use->Callee=&right;sleeper.Thread->Queue={use};sleeper.Thread->ActiveQueueBlock=0;
 require(group.GetInteractionGroupLeader(&leftPart)==&left&&group.GetInteractionGroupLeader(&rightPart)==&right,
  "two interaction groups retain distinct exact leaders");
 require(left.UseCount()==0&&right.UseCount()==0,"active queue metadata alone does not acquire source use counters");
 VMRoutine lifetime;lifetime.ID=4096;lifetime.Instructions.resize(1);
 auto acquire=[&](VMAvatar& actor,VMEntity& target){
  auto frame=std::make_shared<VMStackFrame>();frame->Thread=actor.Thread.get();frame->Caller=&actor;frame->Callee=&target;
  frame->CodeOwner=target.Object;frame->Routine=&lifetime;actor.Thread->Stack.push_back(frame);
  actor.Thread->AcquireTS1ObjectUse(&target);return frame;
 };
 auto rightUse=acquire(sleeper,right);
 require(left.GetValue(VMStackObjectVariable::UseCount)==0&&right.GetValue(VMStackObjectVariable::UseCount)==1,
  "TS1 empty leader stays unused while opposite leader has an acquired source user");
 auto check=new BHAV();check->ChunkID=4097;check->ChunkProcessed=true;
 BHAVInstruction test;test.Opcode=2;test.TruePointer=254;test.FalsePointer=255;
 VMExpressionOperand operand;operand.Operator=VMExpressionOperator::Equals;operand.LhsOwner=Scopes::VMVariableScope::StackObject;
 operand.LhsData=int16_t(VMStackObjectVariable::UseCount);operand.RhsOwner=Scopes::VMVariableScope::Literal;operand.RhsData=0;
 operand.Write(test.Operand.data());check->Instructions.push_back(test);iff.AddChunk(check);
 auto available=[&](VMEntity* target){auto action=std::make_shared<VMQueuedAction>();action->Callee=action->StackObject=target;
  action->CodeOwner=target->Object;action->CheckRoutine=vm.Assemble(check);return bool(awake.Thread->CheckTS1Action(action,false));};
 require(available(&left)&&!available(&right),"real TS1 action check admits free leader and rejects acquired opposite leader");
 require(left.IsInUse(&context,true)&&right.IsInUse(&context,false)&&!left.IsInUse(&context,false),
  "group-wide reservation separately sees the opposite part's live callee");
 sleeper.Thread->ActiveQueueBlock=-1;
 require(left.UseCount()==0&&right.UseCount()==1,"inactive queue index does not retire a live source-use frame");
 sleeper.Thread->ActiveQueueBlock=1;sleeper.Thread->Queue.push_back(use);
 require(right.UseCount()==1,"duplicate queue entries do not acquire duplicate source-use records");
 auto own=std::make_shared<VMQueuedAction>();own->Callee=&left;awake.Thread->Queue={own};awake.Thread->ActiveQueueBlock=0;
 require(left.UseCount()==0&&right.UseCount()==1,"pending other actor action alone does not acquire its exact target");
 auto leftUse=acquire(awake,left);
 require(left.UseCount()==1&&right.UseCount()==1&&!available(&left),"own acquired source user blocks only the same leader");
 own->Callee=&right;
 require(left.UseCount()==1&&right.UseCount()==1,"editing queued Callee does not transfer independent source-use ownership");
 vm.TS1=false;
 require(left.UseCount()==2&&right.UseCount()==2,"TSO group aggregation still follows both active queue users");
 require(left.GetValue(VMStackObjectVariable::UseCount)==1,"TSO word62 remains the stored counter rather than computed group count");
 vm.TS1=true;left.MultitileGroup=nullptr;
 require(left.UseCount()==1,"single-instance source counter does not depend on a multitile group");left.MultitileGroup=&group;
 awake.Thread->Pop(VMPrimitiveExitCode::RETURN_TRUE);
 require(left.UseCount()==0&&right.UseCount()==1&&awake.Thread->TS1ObjectUses.empty(),
  "actual frame pop retires exact left use despite a changed queued Callee");
 sleeper.Thread->DiscardTS1ObjectUses();sleeper.Thread->Stack.clear();
 require(left.UseCount()==0&&right.UseCount()==0&&sleeper.Thread->TS1ObjectUses.empty(),
  "discard releases source counters while unchanged queue metadata remains");
 auto a=acquire(sleeper,right);auto b=acquire(awake,right);
 require(left.UseCount()==0&&right.UseCount()==2,"two real acquired users of one exact instance are both retained");
 sleeper.Thread->DiscardTS1ObjectUses();awake.Thread->DiscardTS1ObjectUses();
 require(right.UseCount()==0,"discarding both source owners balances the exact instance counter");
 sleeper.Thread->Stack.clear();awake.Thread->Stack.clear();
 for(auto* e:{static_cast<VMEntity*>(&sleeper),static_cast<VMEntity*>(&awake),static_cast<VMEntity*>(&left),static_cast<VMEntity*>(&leftPart),static_cast<VMEntity*>(&right),static_cast<VMEntity*>(&rightPart)})vm.RemoveEntity(e);
 require(vm.AvatarQueryCandidates().empty()&&context.SetToNextCache->RegisteredObjectCount()==0,"roster registration balances entity removal");
 sleeper.Thread.reset();awake.Thread.reset();context.SetToNextCache->Avatars.clear();vm.Entities.clear();
}

static void inputAndTraceContract(simapp::LotSession& session, VMAvatar& actor, VMGameObject& target, simapp::PieChoice choice) {
    using simapp::AppInput;
    using simapp::LotScreen;
    using Mode = LotScreen::Mode;
    session._AllowsLive = true;
    session.Selected = 0;
    // Supply the standard TS1 globals without bootstrapping the asset registry.
    session.VM()->GlobalState.assign(38, 0);
    auto* context = session.Context();
    context->Architecture(std::make_unique<VMArchitecture>(8, 8, nullptr, context));
    session.VM()->AddEntity(&actor);
    session.VM()->AddEntity(&target);
    choice.Name = "A fixture action";
    std::array<std::string, 2> commandTrace;
    std::array<std::string, 2> queueTrace;
    for (const bool desktop : {true, false}) {
        simapp::Canvas top(desktop ? 800 : 400, desktop ? 600 : 240), bottom(320, 240);
        simapp::UIStrings strings;
        LotScreen screen(&session, &strings, &top, &bottom, desktop);
        std::string log;
        screen.Log = &log;
        screen.Pie.Desktop = desktop;
        actor.Thread->Queue.clear();

        const auto firstNext = actor.Thread->NextActionUID();
        const auto choose = [&](simapp::PieChoice item) {
            screen.PieTarget = &target;
            screen.Pie.Open({item}, "Fixture target", simapp::Rect(0, 0, 320, 240));
            AppInput in;
            require(screen.Pie.FindItem(item.Name, in.TouchX, in.TouchY), "the action has a live pointer target");
            in.DesktopPointer = desktop;
            in.TouchDown = in.Touching = true;
            const auto before = actor.Thread->Queue.size();
            screen.Input(in, 16, 100);
            require(screen.Pie.IsOpen && actor.Thread->Queue.size() == before,
                    "pressing a menu action must leave the queue untouched until release");
            in.TouchDown = in.Touching = false;
            in.TouchUp = true;
            screen.Input(in, 16, 116);
        };
        choose(choice);
        require(!screen.Pie.IsOpen && actor.Thread->Queue.size() == 1, "choosing a real action closes the pie and enqueues once");
        const auto added = actor.Thread->Queue.front();
        require(added->UID == firstNext && added->Callee == &target, "the queued action has the exact target and generated UID");
        const auto command = log.find("[player-action] caller{");
        const auto queue = log.find("[player-action] added uid=");
        require(command != std::string::npos && queue != std::string::npos, "each layout records the command and the new queue entry");
        commandTrace[desktop] = log.substr(command, log.find('\n', command) - command);
        queueTrace[desktop] = log.substr(queue, log.find('\n', queue) - queue);
        require(commandTrace[desktop].find("choice=7 param0=19 goto=0 result=queued") != std::string::npos &&
                queueTrace[desktop].find("tree=4096 interaction=7") != std::string::npos,
                "the line preserves the choice arguments and the real BHAV");

        auto missing = choice;
        missing.ID = 8;
        log.clear();
        choose(missing);
        require(actor.Thread->Queue.size() == 1 && actor.Thread->Queue.front() == added &&
                log.find("result=rejected") != std::string::npos && log.find("[player-action] added") == std::string::npos,
                "a rejected command records failure without inventing an added entry");

        // Prepare a paused editor with an actual refund entry. The build
        // catalog reads game art on activation, which is outside this fixture.
        screen.CurrentMode = Mode::Build;
        screen.Speed = 0;
        screen.Holder->BoughtThisSession.insert(target.ObjectID);
        screen.SelectSpeedPreset(2);
        require(screen.CurrentMode == Mode::Build && screen.LastSpeed == 2 && screen.Speed == 0 &&
                screen.EffectiveSpeed() == 0 && screen.Holder->BoughtThisSession.count(target.ObjectID),
                "speed selection in a paused editor retains both the editor and the full-refund window");
        screen.SetMode(Mode::Live);
        require(!screen.Holder->BoughtThisSession.count(target.ObjectID),
                "actually leaving the editor closes the full-refund window");
        screen.SelectSpeedPreset(0);
        require(screen.Speed == 2, "the live pause button resumes the speed chosen in the editor");
        screen.SelectSpeedPreset(0);
        require(screen.Speed == 0 && screen.LastSpeed == 2, "the live pause button pauses without discarding the selected speed");
    }
    require(commandTrace[0] == commandTrace[1], "the console records the same command identities as the desktop");
    const auto withoutUID = [](const std::string& line) { return line.substr(line.find(" callee{")); };
    require(withoutUID(queueTrace[0]) == withoutUID(queueTrace[1]),
            "the compact queue trace records the same callee GUID, routine and interaction as the desktop");
    std::printf("PC %s\nPC %s\ncompact %s\ncompact %s\n", commandTrace[1].c_str(), queueTrace[1].c_str(),
        commandTrace[0].c_str(), queueTrace[0].c_str());
    session.VM()->RemoveEntity(&target);
    session.VM()->RemoveEntity(&actor);
    actor.Thread->Queue.clear();
}

int main(){try{
 VMEntity::UseWorld=false;instanceUseContract();
 IffFile iff;FSO::Content::GameObjectResource resource(&iff,nullptr,nullptr,"player-action-fixture",true);
 OBJD definition;definition.GUID=0x12345678;definition.ChunkLabel="fixture";
 FSO::Content::GameObject object;object.OBJ=&definition;object.GUID=definition.GUID;object.Resource=&resource;
 VMAvatar actor(&object);actor.ObjectID=1;VMGameObject target(&object,nullptr);target.ObjectID=2;
 simapp::LotSession session;session._Ctx=std::make_unique<VMContext>(nullptr);session._VM=std::make_unique<VM>(session._Ctx.get(),nullptr);session._VM->TS1=true;
 actor.Thread=std::make_unique<VMThread>(session._Ctx.get(),&actor,8);session.Family={&actor};session.Selected=0;
 auto existing=std::make_shared<VMQueuedAction>();existing->UID=41;existing->Priority=100;existing->Callee=&target;actor.Thread->Queue.push_back(existing);
 simapp::PieChoice choice;choice.ID=7;choice.Param0=19;choice.Name="Buy.../Honey $20";
 auto rejected=[&](const char* why){const auto before=actor.Thread->Queue;require(!session.PushInteraction(&target,false,choice)&&actor.Thread->Queue==before&&existing->UID==41&&!existing->UserQueued,why);};
 rejected("no interaction table reports false and preserves queue/UID");
 TTAB table;target.TreeTable=&table;rejected("missing interaction reports false and preserves queue/UID");
 auto interaction=std::make_shared<TTABInteraction>();interaction->ActionFunction=4096;table.InteractionByIndex[7]=interaction.get();
 rejected("missing action BHAV reports false and preserves queue/UID");
 BHAV routine;routine.ChunkID=4096;routine.ChunkProcessed=true;routine.Instructions.emplace_back();routine.Instructions[0].TruePointer=254;routine.Instructions[0].FalsePointer=255;iff.AddChunk(&routine);
 interaction->TestFunction=4097;rejected("missing nonzero check BHAV reports false and preserves queue/UID");interaction->TestFunction=0;
 require(session.PushInteraction(&target,false,choice),"available action reports true through actual enqueue");
 require(actor.Thread->Queue.size()==2&&actor.Thread->Queue[0]==existing&&!existing->UserQueued,"existing queued work retains identity and provenance");
 auto added=actor.Thread->Queue[1];require(added->UID==0&&added->UserQueued&&added->Callee==&target&&added->ActionRoutine&&added->ActionRoutine->ID==4096&&added->InteractionNumber==7&&added->Args==std::vector<int16_t>({19,0,0,0}),"new player action carries actual UID/callee/routine/arguments");
 require(added->Name==choice.Name,"queue keeps the selected scripted name, submenu and price");
 require(!session.PushInteraction(nullptr,false,choice),"null target rejected");session.Selected=-1;require(!session.PushInteraction(&target,true,choice),"missing selected actor rejects goto before allocation");
 inputAndTraceContract(session,actor,target,choice);
 session.Family.clear();actor.Thread.reset();std::puts("player action contract complete; no game assets, simulation updates or saves");return 0;
}catch(const std::exception& e){std::fprintf(stderr,"FAIL %s\n",e.what());return 1;}}
