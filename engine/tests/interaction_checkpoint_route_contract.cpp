// SPDX-License-Identifier: MPL-2.0
// Synthetic codec contract; gameplay persistence requires a separate real-lot run.
// Include the implementation so this focused fixture exercises the actual writer
// and reader without exposing diagnostic hooks in the engine's public ABI.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
// Test-only access to route fields, VM identity mapping and the single-instruction
// consumer. Public VMThread::Tick also runs queue scheduling and subsequent BHAV
// instructions, so it cannot isolate this return edge. No production API changes.
#define private public
#include "simantics/VM.h"
#include "simantics/engine/VMRoutingFrame.h"
#include "simantics/engine/VMThread.h"
#undef private
#include "../odh-engine/src/simantics/utils/VMTS1InteractionCheckpoint.cpp"
#include "simantics/engine/VMMemory.h"
#include "simantics/primitives/VMExpression.h"
#include "simantics/primitives/VMGotoRelativePosition.h"
#include "simantics/primitives/VMDialogPrivateStrings.h"
#include "simantics/model/VMDialogInfo.h"
#include "simantics/utils/VMTS1FamilyLoader.h"
using namespace FSO::SimAntics;
using namespace FSO::SimAntics::Engine;
using namespace FSO::SimAntics::Engine::Utils;
using namespace FSO::Files::Formats::IFF;
using namespace FSO::Files::Formats::IFF::Chunks;
static int cases=0;
static void check(bool ok,const char* name){if(!ok)throw std::runtime_error(name);++cases;printf("PASS %s\n",name);}
template<class F> static void rejects(F f,const char* name){bool rejected=false;try{f();}catch(const std::runtime_error&){rejected=true;}check(rejected,name);}

static OBJTEntry classicType(uint32_t guid,uint16_t type);

static void passageAnimationLookupContract() {
    VMContext context(nullptr);
    VM machine(&context, nullptr);
    machine.TS1 = true;
    IffFile iff;
    FSO::Content::GameObjectResource resource(&iff, nullptr, nullptr, "passage", true);
    OBJD definition;
    FSO::Content::GameObject object;
    object.OBJ = &definition;
    object.Resource = &resource;
    VMGameObject requester(&object, nullptr), blocker(&object, nullptr);
    VMThread thread(&context, &requester, 4);
    VMRoutingFrame route;
    route.Caller = &requester;
    route.Thread = &thread;

    BHAV unrelatedAsk, unrelatedWait;
    unrelatedAsk.ChunkID = 8302;
    unrelatedWait.ChunkID = 8276;
    resource.TreeByName.try_emplace("Interaction - Trick - Play Dead TEST", &unrelatedAsk);
    resource.TreeByName.try_emplace("Interaction - Pet", &unrelatedWait);
    requester.GenerateTreeByName(&context);
    check(!route.PushTS1PassageAction(VMRoutingFrame::TS1PassageAskAnimation, &blocker) &&
          !route.PushTS1PassageAction("route waiting animation", &requester) && thread.Stack.empty(),
          "missing named route animations do not dispatch unrelated scripts with the same IDs");

    BHAV ask, wait;
    ask.ChunkID = 8501;
    wait.ChunkID = 8502;
    ask.Instructions.resize(1);
    wait.Instructions.resize(1);
    resource.TreeByName.try_emplace(VMRoutingFrame::TS1PassageAskAnimation, &ask);
    resource.TreeByName.try_emplace("route waiting animation", &wait);
    check(route.PushTS1PassageAction(VMRoutingFrame::TS1PassageAskAnimation, &blocker) &&
          thread.Stack.back()->Routine->Chunk == &ask && thread.Stack.back()->StackObject == &blocker &&
          thread.Stack.back()->CodeOwner == &object,
          "the route asks through the requester's named animation with the blocker as target");
    check(route.PushTS1PassageAction("route waiting animation", &requester) &&
          thread.Stack.back()->Routine->Chunk == &wait && thread.Stack.back()->StackObject == &requester,
          "the route waits through the requester's named animation even when its ID differs");
}

static void moveAsideContinuationContract() {
 using FSO::SimAntics::Engine::Scopes::VMSlotScope;
 VMContext ctx(nullptr);VM vm(&ctx,nullptr);vm.TS1=true;
 IffFile iff;FSO::Content::GameObjectResource resource(&iff,nullptr,nullptr,"move-aside",true);
 OBJD definition;definition.GUID=0x7c4;
 FSO::Content::GameObject object;object.OBJ=&definition;object.GUID=definition.GUID;object.Resource=&resource;
 VMGameObject destination(&object,nullptr),other(&object,nullptr);
 vm.AddEntity(&destination);vm.AddEntity(&other);
 destination.Thread=std::make_unique<VMThread>(&ctx,&destination,16);
 SLOT authored;authored.Slots[3].resize(1);destination.Slots=other.Slots=&authored;
 const auto setSlot=[&](bool wider){destination.TS1MoveAsideSlot=std::make_unique<SLOTItem>(TS1MoveAsideSlot(5,wider));};
 const int heading=TS1MoveAsideHeading({{381,492},{376,498},{376,515},{392,520}},
                                      {381,498},{378,495,384,501});
 check(heading==5,"the captured passage through the blocker yields southwest");
 check(VMTS1InteractionCheckpoint::SaveVersion(vm)==24,"ordinary lot saves retain the compatible version");
 setSlot(false);
 const auto* slot=destination.TS1MoveAsideSlot.get();
 check(slot->Resolution==8 && slot->OptimalProximity==16 && uint32_t(slot->Rsflags)==0x2188,
       "the initial move-aside descriptor has the two lateral sectors and eight-unit resolution");
 VMStackFrame frame;frame.Thread=destination.Thread.get();frame.StackObject=&destination;
 check(VMMemory::GetSlot(&frame,VMSlotScope::Literal,0)==slot,"literal 0 resolves the destination instance slot");
 frame.StackObject=&other;
 check(VMMemory::GetSlot(&frame,VMSlotScope::Literal,0)==&authored.Slots[3][0],"other instances keep the shared authored slot");
 setSlot(true);
 check(destination.TS1MoveAsideSlot->OptimalProximity==80 && uint32_t(destination.TS1MoveAsideSlot->Rsflags)==0x21a8,
       "the alternative adds the forward sector and changes the preferred distance");
 check(VMTS1InteractionCheckpoint::SaveVersion(vm)==25,"a temporary destination selects the new continuation version");
 const auto write=[&](uint32_t version){
  st::Writer out(st::Endian::Little);Archive archive(out);InteractionCheckpointCodec codec(vm,archive,version);
  Record record;record.entity=&destination;codec.record(record);return out.ToArray();
 };
 rejects([&]{write(24);},"explicit v24 capture rejects dropping a pending destination slot");
 const auto bytes=write(25);
 destination.TS1MoveAsideSlot.reset();
 const auto read=[&](const std::vector<uint8_t>& data,uint32_t version=25){
  st::Reader in(data);Archive archive(in);InteractionCheckpointCodec codec(vm,archive,version);
  Record staged;codec.record(staged);return staged;
 };
 auto staged=read(bytes);
 check(staged.moveAsideSlot && uint32_t(staged.moveAsideSlot->Rsflags)==0x21a8 &&
       staged.moveAsideSlot->Resolution==8 && !destination.TS1MoveAsideSlot,
       "the pending instance descriptor survives codec restore without changing shared state");
 auto malformed=bytes;malformed.back()=17;
 rejects([&]{read(malformed);},"out-of-range move-aside descriptor is rejected during preflight");
 destination.TS1MoveAsideSlot=std::make_unique<SLOTItem>(TS1SnapMoveAsideSlot());
 check(VMTS1InteractionCheckpoint::SaveVersion(vm)==27,
       "a blocked Snap saves the cardinal descriptor with compatible version selection");
 rejects([&]{write(26);},"an older save version cannot omit the cardinal descriptor");
 const auto cardinal=write(27);
 destination.TS1MoveAsideSlot.reset();
 auto restoredSnap=read(cardinal,27);
 check(restoredSnap.moveAsideSlot && uint32_t(restoredSnap.moveAsideSlot->Rsflags)==0x2155 &&
       restoredSnap.moveAsideSlot->Resolution==16 && restoredSnap.moveAsideSlot->MinProximity==16 &&
       restoredSnap.moveAsideSlot->MaxProximity==80 && restoredSnap.moveAsideSlot->OptimalProximity==16,
       "the cardinal descriptor retains the original four directions, spacing and distances");
 destination.TS1MoveAsideSlot=std::move(staged.moveAsideSlot);

 VMRoutine routine;routine.Instructions.resize(1);routine.Instructions[0].Opcode=45;
 auto owner=std::make_shared<VMStackFrame>();auto route=std::make_shared<VMRoutingFrame>();
 owner->Routine=route->Routine=&routine;
 owner->Thread=route->Thread=destination.Thread.get();owner->StackObject=route->StackObject=&destination;
 owner->Caller=route->Caller=&other;owner->Callee=route->Callee=&destination;
 route->Target=&destination;route->OwnedSlot=std::make_unique<SLOTItem>(*destination.TS1MoveAsideSlot.get());
 route->Slot=route->OwnedSlot.get();
 destination.Thread->Stack={owner,route};
 check(BuildTS1RouteSavePlan(*destination.Thread,true).LeafProjected,
       "the original-compatible record still projects an ordinary route leaf");
 const auto native=BuildTS1RouteSavePlan(*destination.Thread,true,true,true);
 check(!native.LeafProjected && native.NativeFrames.back()==route && !route->TS1MotionToken,
       "the native record preserves the actionable destination route before motion starts");
 destination.TS1MoveAsideSlot.reset();
 route->TS1MoveAsideWaiting=true;route->State=VMRoutingFrameState::WALKING;route->WaitTime=59;
 route->Slot=nullptr;route->OwnedSlot.reset();route->Target=&other;
 route->CurRoute=std::make_shared<VMFindLocationResult>();
 route->WalkTo=std::make_shared<std::list<st::Point>>();
 check(VMTS1InteractionCheckpoint::SaveVersion(vm)==25 &&
       !BuildTS1RouteSavePlan(*destination.Thread,true,true,true).LeafProjected,
       "the requester keeps its waiting route even if the temporary marker has expired");
 rejects([&]{write(24);},"explicit v24 capture rejects projecting away the requester's wait");
 st::Writer routeBytes(st::Endian::Little);Archive routeOut(routeBytes);
 InteractionCheckpointCodec encoder(vm,routeOut,25);encoder.route(*route,nullptr);
 const auto waiting=routeBytes.ToArray();st::Reader routeInput(waiting);Archive routeIn(routeInput);
 InteractionCheckpointCodec decoder(vm,routeIn,25);VMRoutingFrame restored;decoder.route(restored,nullptr);
 check(restored.TS1MoveAsideWaiting && restored.WaitTime==59 && restored.Target==&other && !routeInput.has_more(),
       "the requester's target and remaining wait survive the new save format");
 route->TS1MoveAsideWaiting=false;
 check(VMTS1InteractionCheckpoint::SaveVersion(vm)==24,"the compatibility version returns when the request is done");
 VMAvatar blocker(&object);vm.AddEntity(&blocker);setSlot(false);
 blocker.Thread=std::make_unique<VMThread>(&ctx,&blocker,0);
 auto request=std::make_shared<VMQueuedAction>();
 request->Callee=&destination;request->InteractionNumber=3;request->UID=73;request->Mode=VMQueueMode::Normal;
 blocker.Thread->Queue.push_back(request);
 const FSO::LotView::Model::LotTilePos origin(40,40,1);
 route->WaitTime=0;
 route->PassageWait=VMRoutingFrame::TS1PassageWait{&blocker,&destination,0,73,origin};
 check(VMTS1InteractionCheckpoint::SaveVersion(vm)==26 &&
       !BuildTS1RouteSavePlan(*destination.Thread,true,true,true).LeafProjected,
       "a linked passage request retains the waiting frame and selects version26");
 rejects([&]{write(25);},"explicit v25 cannot discard the requester's linked route");
 st::Writer linkedBytes(st::Endian::Little);Archive linkedOut(linkedBytes);
 InteractionCheckpointCodec linkedWriter(vm,linkedOut,26);linkedWriter.route(*route,nullptr);
 const auto linked=linkedBytes.ToArray();st::Reader linkedInput(linked);Archive linkedIn(linkedInput);
 InteractionCheckpointCodec linkedReader(vm,linkedIn,26);VMRoutingFrame linkedRoute;linkedReader.route(linkedRoute,nullptr);
 check(linkedRoute.PassageWait && linkedRoute.PassageWait->Blocker==&blocker &&
       linkedRoute.PassageWait->Destination==&destination && linkedRoute.PassageWait->ActionUID==73 &&
       linkedRoute.PassageWait->Position==origin && !linkedInput.has_more(),
       "a waiting request binds the saved blocker, destination and action identity");
 route->State=VMRoutingFrameState::INITIAL;
 route->WalkTo.reset();
 st::Writer initialBytes(st::Endian::Little);Archive initialOut(initialBytes);
 InteractionCheckpointCodec initialWriter(vm,initialOut,26);initialWriter.route(*route,nullptr);
 const auto initial=initialBytes.ToArray();st::Reader initialInput(initial);Archive initialIn(initialInput);
 VMRoutingFrame initialRoute;InteractionCheckpointCodec initialReader(vm,initialIn,26);
 initialReader.route(initialRoute,nullptr);
 check(initialRoute.State==VMRoutingFrameState::INITIAL && !initialRoute.WalkTo &&
       initialRoute.PassageWait && initialRoute.PassageWait->Blocker==&blocker &&
       initialRoute.PassageWait->ActionUID==73 && !initialRoute.IsTS1PassageReplanning() && !initialInput.has_more(),
       "an initial request for passage survives without a path or any committed steps");
 route->PassageWait->Replanning=true;
 route->WaitTime=3;
 check(VMTS1InteractionCheckpoint::SaveVersion(vm)==29,
       "a retained passage association during replanning selects version29");
 rejects([&]{write(28);},"explicit v28 cannot restore the association as if its requester were still waiting");
 st::Writer replanBytes(st::Endian::Little);Archive replanOut(replanBytes);
 InteractionCheckpointCodec replanWriter(vm,replanOut,29);replanWriter.route(*route,nullptr);
 const auto savedReplan=replanBytes.ToArray();st::Reader replanInput(savedReplan);Archive replanIn(replanInput);
 InteractionCheckpointCodec replanReader(vm,replanIn,29);VMRoutingFrame replanRoute;replanReader.route(replanRoute,nullptr);
 check(replanRoute.IsTS1PassageReplanning() && replanRoute.PassageWait->ActionUID==73 &&
       replanRoute.PassageWait->Blocker==&blocker && replanRoute.WaitTime==3 && !replanInput.has_more(),
       "the recipient and requester wait remain separate after restoring a replan");
 replanRoute.FinishTS1PassageRequest(&blocker,&destination,73,true);
 check(!replanRoute.HasTS1PassageWait() && replanRoute.WaitTime==3,
       "completion after reload does not replace the current requester state");
 route->PassageWait->Replanning=false;
 route->WaitTime=0;
 std::map<int16_t, Record> stagedRecords;
 for (auto* entity : std::array<VMEntity*,2>{&blocker,&destination})
     stagedRecords[entity->ObjectID].preparedThread=std::make_unique<VMThread>(&ctx,entity,0);
 auto& stagedBlocker=stagedRecords.at(blocker.ObjectID);
 auto& stagedDestination=stagedRecords.at(destination.ObjectID);
 stagedDestination.preparedThread->Stack.push_back(route);
 stagedDestination.moveAsideSlot=std::make_unique<SLOTItem>(*destination.TS1MoveAsideSlot);
 rejects([&]{linkedReader.validatePassageRequests(stagedRecords);},
         "a live blocker queue cannot replace the missing saved request");
 blocker.Thread->Queue.clear();
 constexpr auto detachedVersion=VMTS1InteractionCheckpoint::DetachedPassageWaitVersion;
 check(VMTS1InteractionCheckpoint::SaveVersion(vm)==detachedVersion,
       "the new version is needed when the requester's timer outlives its ticket");
 st::Writer detachedBytes(st::Endian::Little);Archive detachedOut(detachedBytes);
 InteractionCheckpointCodec detachedWriter(vm,detachedOut,detachedVersion);detachedWriter.route(*route,nullptr);
 const auto detached=detachedBytes.ToArray();st::Reader detachedInput(detached);Archive detachedIn(detachedInput);
 InteractionCheckpointCodec detachedReader(vm,detachedIn,detachedVersion);VMRoutingFrame detachedRoute;
 detachedReader.route(detachedRoute,nullptr);
 detachedReader.validatePassageRequests(stagedRecords);
 check(detachedRoute.PassageWait && detachedRoute.PassageWait->ActionUID==73 &&
       detachedRoute.PassageWait->Blocker==&blocker && !detachedInput.has_more(),
       "reloading the requester must retain its timer and original ticket identity after pruning");
 stagedBlocker.preparedThread->Queue.push_back(request);
 linkedReader.validatePassageRequests(stagedRecords);
 stagedDestination.moveAsideSlot.reset();
 rejects([&]{linkedReader.validatePassageRequests(stagedRecords);},
         "restoring a linked passage requires the saved destination slot");
 linkedRoute.FinishTS1PassageRequest(&blocker,&destination,74,true);
 check(linkedRoute.PassageWait->Destination==&destination,"an unrelated action result cannot wake the requester");
 linkedRoute.FinishTS1PassageRequest(&blocker,&destination,73,true);
 check(linkedRoute.PassageWait && !linkedRoute.PassageWait->Destination && !linkedRoute.PassageWait->Blocker,
       "the matching result leaves an exact pending replan until the requester runs");
 destination.Thread->Stack.clear();
 vm.Entities.clear();vm.ObjectsById.clear();
}

// Exercise the production record reader, not a stand-alone vector padder.
static void legacyPhysicalSlotPrefixContract() {
 VMContext context(nullptr);VM vm(&context,nullptr);vm.TS1=true;
 IffFile iff;FSO::Content::GameObjectResource resource(&iff,nullptr,nullptr,"legacy-slot-prefix",true);
 OBJD definition;definition.GUID=0x16802113;
 FSO::Content::GameObject object;object.OBJ=&definition;object.GUID=definition.GUID;object.Resource=&resource;
 VMGameObject parent(&object,nullptr),child(&object,nullptr),neighbor(&object,nullptr);
 parent.ObjectID=7;child.ObjectID=8;neighbor.ObjectID=9;
 for(auto* e:{&parent,&child,&neighbor}){vm.ObjectsById[e->ObjectID]=e;e->Thread=std::make_unique<VMThread>(&context,e,16);}
 auto type=classicType(definition.GUID,7);
 OBJM classic;auto& mapped=classic.ObjectData[7];mapped.GUID=definition.GUID;mapped.Instance=std::make_shared<OBJMInstance>();
 auto& instance=*mapped.Instance;instance.OBJT=&type;
 // Source0 is a separate tile-list neighbor, never a physical occupant.
 instance.LinkedSlot.ObjectID=neighbor.ObjectID;
 auto bind=[&](size_t count){instance.SavedSlotRecordCount=int32_t(count+1);instance.Slots.assign(count,OBJMSlot());};
 auto write=[&](size_t count,uint32_t version,bool occupied=false){parent.Contained.assign(count,nullptr);if(occupied)parent.Contained[0]=&child;
  st::Writer out(st::Endian::Little);Archive archive(out);InteractionCheckpointCodec codec(vm,archive,version);Record r;r.entity=&parent;codec.record(r);return out.ToArray();};
 auto read=[&](const std::vector<uint8_t>& bytes,uint32_t version,bool bound=true){st::Reader in(bytes);Archive archive(in);InteractionCheckpointCodec codec(vm,archive,version);if(bound)codec.BoundClassic=&classic;Record r;codec.record(r);check(!in.has_more(),"legacy slot reader consumes the complete production record");return r;};
 auto* originalThread=parent.Thread.get();parent.SetAttribute(0,27);
 for(uint32_t version:{13u,21u}){
  const auto bytes=write(0,version);parent.Contained.assign(1,nullptr);bind(1);
  auto restored=read(bytes,version);
  check(restored.slots==std::vector<VMEntity*>({nullptr})&&instance.LinkedSlot.ObjectID==neighbor.ObjectID,
        "legacy empty native prefix retains empty classic physical suffix independently of source0");
  check(parent.Thread.get()==originalThread&&parent.GetAttribute(0)==27&&parent.TotalSlots()==1&&!parent.GetSlot(0),
        "legacy slot migration remains staged before publication");
 }
 const auto occupied=write(1,13,true);parent.Contained.assign(2,nullptr);parent.Contained[0]=&child;bind(2);instance.Slots[0].ObjectID=child.ObjectID;
 auto restored=read(occupied,13);check(restored.slots==std::vector<VMEntity*>({&child,nullptr}),"legacy occupied prefix preserves exact child identity and extends only null cells");
 instance.Slots[0].ObjectID=neighbor.ObjectID;rejects([&]{read(occupied,13);},"legacy prefix disagreement rejects independently bound classic children");instance.Slots[0].ObjectID=child.ObjectID;
 instance.Slots[1].ObjectID=neighbor.ObjectID;rejects([&]{read(occupied,13);},"legacy migration cannot omit an occupied classic suffix");instance.Slots[1].ObjectID=0;
 parent.Contained[1]=&neighbor;rejects([&]{read(occupied,13);},"legacy migration cannot replace an occupied live suffix");parent.Contained[1]=nullptr;
 rejects([&]{read(occupied,13,false);},"legacy slot migration requires the hash-bound classic input");
 ++type.GUID;rejects([&]{read(occupied,13);},"legacy slot migration rejects a different bound classic identity");--type.GUID;
 instance.SavedSlotRecordCount=2;rejects([&]{read(occupied,13);},"legacy slot migration rejects a different bound classic extent");instance.SavedSlotRecordCount=3;
 SLOT changedResource;changedResource.Slots[0].resize(2);parent.Slots=&changedResource;
 rejects([&]{read(occupied,13);},"legacy slot migration rejects newly declared constructor slots");parent.Slots=nullptr;
 auto truncated=occupied;truncated.pop_back();rejects([&]{read(truncated,13);},"late truncated record rejects after staged slot migration");
 check(parent.Thread.get()==originalThread&&parent.GetAttribute(0)==27&&parent.Contained==std::vector<VMEntity*>({&child,nullptr})&&instance.LinkedSlot.ObjectID==neighbor.ObjectID,
       "all failed legacy preparations preserve live thread attributes physical children and source0");
 for(uint32_t version:{22u,23u}){const auto bytes=write(0,version);parent.Contained.assign(1,nullptr);bind(1);
  rejects([&]{read(bytes,version);},"current checkpoint versions retain strict physical slot extent");}
 const auto empty=write(0,13);parent.Contained.assign(1025,nullptr);bind(1025);
 rejects([&]{read(empty,13);},"classic domain cannot enlarge native slot count beyond1024");
 const auto longer=write(2,13);parent.Contained.assign(1,nullptr);bind(1);
 rejects([&]{read(longer,13);},"legacy slot migration never truncates a longer native vector");
 const auto exact=write(1,23);parent.Contained.assign(1,nullptr);
 check(read(exact,23,false).slots.size()==1,"equal current extents retain the existing unadapted record path");
 for(auto* e:{&parent,&child,&neighbor})vm.ObjectsById.erase(e->ObjectID);
}

static void reachContinuationPolicyContract() {
 VMContext context(nullptr);VM vm(&context,nullptr);vm.TS1=true;
 IffFile iff;FSO::Content::GameObjectResource resource(&iff,nullptr,nullptr,"reach-continuation",true);
 auto tree=new BHAV();tree->ChunkID=4096;tree->ChunkProcessed=true;
 BHAVInstruction reach;reach.Opcode=47;reach.TruePointer=1;reach.FalsePointer=1;tree->Instructions.push_back(reach);
 BHAVInstruction effect;effect.Opcode=2;effect.TruePointer=254;effect.FalsePointer=255;
 Primitives::VMExpressionOperand expression;expression.LhsOwner=Scopes::VMVariableScope::MyObjectAttributes;
 expression.RhsOwner=Scopes::VMVariableScope::Literal;expression.RhsData=1;expression.Operator=Primitives::VMExpressionOperator::PlusEquals;expression.Write(effect.Operand.data());
 tree->Instructions.push_back(effect);iff.AddChunk(tree);
 auto callback=new BHAV();callback->ChunkID=4097;callback->ChunkProcessed=true;callback->Instructions.push_back(effect);iff.AddChunk(callback);
 OBJD definition;definition.GUID=0xee47cafe;
 FSO::Content::GameObject object;object.OBJ=&definition;object.GUID=definition.GUID;object.Resource=&resource;
 VMAvatar actor(&object);actor.ObjectID=77;vm.ObjectsById[77]=&actor;
 auto content=FSO::Content::Content::Get();content->WorldObjects->Cache[definition.GUID]=std::make_unique<FSO::Content::GameObject>(object);
 actor.Thread=std::make_unique<VMThread>(&context,&actor,16);auto& thread=*actor.Thread;
 auto frame=std::make_shared<VMStackFrame>();frame->Thread=&thread;frame->Routine=vm.Assemble(tree);frame->CodeOwner=&object;
 frame->Caller=frame->Callee=&actor;frame->Args.assign(4,0);thread.Stack.push_back(frame);
 auto write=[&](uint32_t version){st::Writer out(st::Endian::Little);Archive archive(out);InteractionCheckpointCodec codec(vm,archive,version);codec.thread(thread);return out.ToArray();};
 auto read=[&](const std::vector<uint8_t>& bytes,uint32_t version){auto restored=std::make_unique<VMThread>(&context,&actor,16);st::Reader in(bytes);Archive archive(in);InteractionCheckpointCodec codec(vm,archive,version);codec.thread(*restored);check(!in.has_more(),"Reach policy thread consumes its versioned wire");return restored;};
 frame->TS1LegacyReach=true;frame->PrimitiveState=0;
 auto legacy=read(write(23),23);check(legacy->Stack.front()->TS1LegacyReach&&legacy->Stack.front()->PrimitiveState==0,"old current-PC Reach is legacy without a clip or phase guess");
 frame->PrimitiveState=2;auto committed=read(write(23),23);
 check(committed->Stack.front()->TS1LegacyReach&&committed->Stack.front()->PrimitiveState==2,"old completed-transfer frame preserves its literal phase with legacy policy");
 frame->TS1LegacyReach=false;actor.TS1AnimationController.OriginalLifecycle=false;
 check(read(write(23),23)->Stack.front()->TS1LegacyReach,"old legacy-lifecycle Reach still receives a structural continuation marker");
 actor.TS1AnimationController.OriginalLifecycle=true;actor.TS1ExternalAnimationClock=true;
 check(read(write(23),23)->Stack.front()->TS1LegacyReach,"old external-clock Reach still receives a structural continuation marker");
 actor.TS1ExternalAnimationClock=false;frame->TS1LegacyReach=true;
 auto old24=read(write(24),24);check(old24->Stack.front()->TS1LegacyReach,"Native24 retains a migrated legacy Reach operation");
 AvatarRecord sourceController;sourceController.animationController.Events={7,0,9};
 sourceController.animationController.ModelState=0;sourceController.animationController.CarrySuppressed=1;
 st::Writer controllerBytes(st::Endian::Little);Archive controllerOut(controllerBytes);InteractionCheckpointCodec controllerWriter(vm,controllerOut,24);controllerWriter.animationController(sourceController);
 const auto controllerWire=controllerBytes.ToArray();st::Reader controllerInput(controllerWire);Archive controllerIn(controllerInput);InteractionCheckpointCodec controllerReader(vm,controllerIn,24);AvatarRecord restoredController;controllerReader.animationController(restoredController);
 check(!controllerInput.has_more()&&restoredController.animationController.Events==std::vector<int32_t>({7,0,9})&&restoredController.animationController.CarrySuppressed==1&&restoredController.animationController.ModelState==0&&restoredController.animationController.ScriptActive==0,
       "Reach source FIFO and carry suppression persist without inventing script admission");
 frame->TS1LegacyReach=false;
 for(int phase=0;phase<=3;++phase){frame->PrimitiveState=phase;
  auto restored=read(write(24),24);check(!restored->Stack.front()->TS1LegacyReach&&restored->Stack.front()->PrimitiveState==phase,"Native24 preserves each source Reach retry/commit/failure phase");
  rejects([&]{write(23);},"old writer rejects source Reach even before its first transfer");}
 frame->PrimitiveState=4;rejects([&]{write(24);},"new source Reach phase outside0..3 rejected on capture");
 // Compare otherwise-identical current records to locate the policy byte;
 // corruption controls do not mirror a hand-coded wire offset.
 frame->PrimitiveState=1;const auto source=write(24);frame->TS1LegacyReach=true;const auto older=write(24);
 size_t marker=source.size(),differences=0;for(size_t i=0;i<source.size();++i)if(source[i]!=older[i]){marker=i;++differences;}
 check(source.size()==older.size()&&differences==1,"Reach policy is one independent Native24 field");
 auto malformed=source;malformed[marker]=2;rejects([&]{read(malformed,24);},"malformed Reach boolean rejected during staged decode");
 frame->TS1LegacyReach=false;frame->InstructionPointer=1;auto wrongInstruction=write(24);wrongInstruction[marker]=1;
 rejects([&]{read(wrongInstruction,24);},"legacy Reach marker cannot attach to another primitive");
 frame->InstructionPointer=0;frame->PrimitiveState=4;actor.TS1AnimationController.OriginalLifecycle=false;const auto oldPolicy=write(24);
 actor.TS1AnimationController.OriginalLifecycle=true;
 std::map<int16_t,Record> staged;auto& record=staged[77];record.entity=&actor;record.preparedThread=read(oldPolicy,24);record.avatar=std::make_unique<AvatarRecord>();
 st::Writer unused;Archive archive(unused);InteractionCheckpointCodec validator(vm,archive,24);
 record.avatar->animationController.OriginalLifecycle=false;validator.validateReachContinuations(staged);
 check(record.preparedThread->Stack.front()->PrimitiveState==4,"read validation uses the staged legacy controller rather than live constructor policy");
 record.avatar->animationController.OriginalLifecycle=true;rejects([&]{validator.validateReachContinuations(staged);},"staged source controller rejects invalid Reach phase before publication");
 check(actor.Thread.get()==&thread&&thread.Stack.front()==frame&&frame->PrimitiveState==4,"failed policy preparation leaves live execution untouched");
 auto truncated=source;truncated.pop_back();rejects([&]{read(truncated,24);},"late truncated Reach thread rejects without publishing live state");
 frame->PrimitiveState=2;frame->TS1LegacyReach=true;
 auto child=std::make_shared<VMStackFrame>();child->Thread=&thread;child->Routine=vm.Assemble(callback);child->CodeOwner=&object;child->Caller=child->Callee=&actor;child->Args.assign(4,0);
 const auto attribute=actor.GetAttribute(0);check(thread.RunTS1SynchronousCall(child)&&actor.GetAttribute(0)==attribute+1&&thread.Stack.size()==1&&thread.Stack.front()==frame&&frame->TS1LegacyReach&&frame->PrimitiveState==2,
       "synchronous authored callback retains the suspended Reach policy and phase");
 thread.MoveToInstruction(frame.get(),0,true);
 check(!frame->TS1LegacyReach&&frame->PrimitiveState==0&&frame->InstructionPointer==0,"completed same-PC authored branch clears one-operation Reach policy");
 content->WorldObjects->Cache.erase(definition.GUID);vm.ObjectsById.erase(77);
}

static void sourceAnimationPersistenceContract() {
 VMContext context(nullptr);VM vm(&context,nullptr);
 FSO::Vitaboy::Animation asset;asset.Name="source-clock-fixture";asset.Duration=1000;asset.Distance=3;
 asset.Motions.resize(1);asset.Motions[0].FrameCount=30;
 Model::VMAnimationState live(&asset,false);
 live.StartTS1Clock(12300,1.4f);live.AdvanceTS1Clock(12400);live.TS1EventCursor=2;
 auto write=[&](Model::VMAnimationState& state,uint32_t version){st::Writer bytes(st::Endian::Little);Archive archive(bytes);InteractionCheckpointCodec codec(vm,archive,version);codec.animationTiming(state,3);return bytes.ToArray();};
 auto read=[&](const std::vector<uint8_t>& bytes,Model::VMAnimationState& state,uint32_t version){st::Reader input(bytes);Archive archive(input);InteractionCheckpointCodec codec(vm,archive,version);codec.animationTiming(state,3);check(!input.has_more(),"animation timing consumes its complete versioned record");};
 auto bytes=write(live,15);Model::VMAnimationState restored(&asset,false);restored.Speed=live.Speed;read(bytes,restored,15);
 check(restored.TS1Clock&&restored.TS1Phase==live.TS1Phase&&restored.TS1Timestamp==12400&&restored.TS1EventCursor==2,"source clock retains phase, timestamp and consumed-event cursor");
 live.AdvanceTS1Clock(12450);restored.AdvanceTS1Clock(12450);
 check(live.TS1Phase==restored.TS1Phase&&live.CurrentFrame==restored.CurrentFrame,"restored source animation takes the same next clock step");
 const auto legacySignature=AnimationSignature(asset,live,14),sourceSignature=AnimationSignature(asset,live,15);asset.Distance=4;
 check(AnimationSignature(asset,live,14)==legacySignature&&AnimationSignature(asset,live,15)!=sourceSignature,"changed locomotion distance invalidates only the new asset binding");
 rejects([&]{write(live,14);},"old writer cannot silently discard source-clock continuation");
 Model::VMAnimationState legacy(&asset,false);legacy.Speed=1.2f;legacy.CurrentFrame=17;
 read(write(legacy,14),legacy,14);
 check(!legacy.TS1Clock&&legacy.CurrentFrame==17&&legacy.Speed==1.2f,"legacy timing migration preserves saved frame and speed policy");
 restored.TS1Phase=-1.01f;read(write(restored,15),live,15);
 check(live.TS1Phase==-1.01f,"signed clock-switch phase is retained without a guessed clamp");
 restored.TS1Phase=std::numeric_limits<float>::infinity();rejects([&]{write(restored,15);},"nonfinite source phase rejected before capture");restored.TS1Phase=0.5f;
 restored.TS1EventCursor=4;rejects([&]{write(restored,15);},"out-of-resource event cursor rejected");
 restored.TS1EventCursor=-1;rejects([&]{write(restored,15);},"forward cursor cannot index before first property");
 restored.PlayingBackwards=true;restored.TS1EventCursor=3;rejects([&]{write(restored,15);},"reverse cursor cannot index beyond last property");
 AvatarRecord model;model.rawAnimationClock=true;model.hurryableAnimation=true;model.motionPositionKnown=true;
 model.motionX=361.25f;model.motionY=485.75f;model.motionLevel=1;model.motionRate=1.35f;model.motionRateTick=232561;
 model.motionPublishedX=361;model.motionPublishedY=486;
 st::Writer modelBytes(st::Endian::Little);Archive modelOutput(modelBytes);InteractionCheckpointCodec encoder(vm,modelOutput,15);encoder.avatarTiming(model);
 auto modelPayload=modelBytes.ToArray();st::Reader modelInput(modelPayload);Archive modelArchive(modelInput);InteractionCheckpointCodec decoder(vm,modelArchive,15);AvatarRecord modelRestored;decoder.avatarTiming(modelRestored);
 check(modelRestored.rawAnimationClock&&modelRestored.hurryableAnimation&&modelRestored.motionPositionKnown&&modelRestored.motionX==361.25f&&modelRestored.motionY==485.75f&&modelRestored.motionRate==1.35f&&modelRestored.motionRateTick==232561,"model clock policy and fractional movement survive the checkpoint");
 st::Writer currentBytes(st::Endian::Little);Archive currentOutput(currentBytes);InteractionCheckpointCodec currentEncoder(vm,currentOutput,16);currentEncoder.avatarTiming(model);
 auto currentPayload=currentBytes.ToArray();st::Reader currentInput(currentPayload);Archive currentArchive(currentInput);InteractionCheckpointCodec currentDecoder(vm,currentArchive,16);AvatarRecord currentRestored;currentDecoder.avatarTiming(currentRestored);
 check(currentRestored.motionX==361.25f&&currentRestored.motionY==485.75f&&currentRestored.motionPublishedX==361&&currentRestored.motionPublishedY==486,"model fractions and separately constrained published coordinates survive version16");
 rejects([&]{st::Writer data(st::Endian::Little);Archive archive(data);InteractionCheckpointCodec old(vm,archive,14);old.avatarTiming(model);},"legacy model projection cannot silently drop source movement state");
}

static void sourceRouteCodecContract() {
 VMContext context(nullptr);VM vm(&context,nullptr);vm.TS1=true;
 IffFile iff;FSO::Content::GameObjectResource resource(&iff,nullptr,nullptr,"route-count-codec",true);
 auto tree=new BHAV();tree->ChunkID=4096;tree->ChunkProcessed=true;
 for(int i=0;i<3;++i){BHAVInstruction op;op.Opcode=27;op.TruePointer=1;op.FalsePointer=2;tree->Instructions.push_back(op);}iff.AddChunk(tree);
 OBJD definition;definition.GUID=0xeecc1020;
 FSO::Content::GameObject object;object.OBJ=&definition;object.GUID=definition.GUID;object.Resource=&resource;
 VMGameObject actor(&object,nullptr);actor.ObjectID=77;vm.ObjectsById[77]=&actor;
 auto content=FSO::Content::Content::Get();content->WorldObjects->Cache[definition.GUID]=std::make_unique<FSO::Content::GameObject>(object);
 VMThread thread(&context,&actor,16);auto parent=std::make_shared<VMStackFrame>();parent->Thread=&thread;parent->Routine=vm.Assemble(tree);parent->CodeOwner=&object;
 parent->Caller=parent->Callee=&actor;parent->Args.assign(4,0);thread.Stack.push_back(parent);
 auto route=thread.PushNewRoutingFrame(parent.get(),false);route->State=VMRoutingFrameState::WALKING;
 auto write=[&](uint32_t version){st::Writer bytes(st::Endian::Little);Archive archive(bytes);InteractionCheckpointCodec codec(vm,archive,version);codec.thread(thread);return bytes.ToArray();};
 auto read=[&](const std::vector<uint8_t>& bytes,VMThread& restored,uint32_t version){st::Reader input(bytes);Archive archive(input);InteractionCheckpointCodec codec(vm,archive,version);codec.thread(restored);check(!input.has_more(),"route thread consumes complete checkpoint record");};
 auto bytes=write(16);VMThread restored(&context,&actor,16);read(bytes,restored,16);
 check(thread.Stack.size()==2&&parent->PrimitiveState==0&&thread.TS1RouteDefaultsCount==0,"route projection leaves live descriptor and parent state unchanged");
 check(restored.Stack.size()==1&&!restored.Stack.front()->IsRoutingFrame()&&restored.Stack.front()->PrimitiveState==1&&restored.TS1RouteDefaultsKnown&&restored.TS1RouteDefaultsCount==1,"new checkpoint reloads the original count-only leaf continuation");
 restored.NextInstruction();
 check(restored.Stack.size()==1&&restored.Stack.front()->InstructionPointer==0&&restored.Stack.front()->PrimitiveState==0&&restored.TS1RouteDefaultsCount==0&&!restored.ContinueExecution,"real interpreter pops one restored default and yields at unchanged PC");
 // A pre-v16 graph is a compatibility continuation, independent of any stale
 // count in its classic companion. Keep its saved timing policies unchanged.
 route->TS1SourceModelRouting=false;route->State=VMRoutingFrameState::INITIAL;
 thread.TS1RouteDefaultsCount=1;rejects([&]{write(15);},"legacy checkpoint cannot silently discard default route records");thread.TS1RouteDefaultsCount=0;
 auto oldBytes=write(15);VMThread old(&context,&actor,16);read(oldBytes,old,15);
 check(old.Stack.size()==2&&old.Stack.back()->IsRoutingFrame()&&!old.TS1RouteDefaultsKnown&&old.TS1RouteDefaultsCount==0,"old native graph preserves its descriptor without inferring classic defaults");
 route->HeldResult=int8_t(VMPrimitiveExitCode::RETURN_FALSE);route->State=VMRoutingFrameState::FAILED;
 auto failedBytes=write(16);VMThread failed(&context,&actor,16);read(failedBytes,failed,16);
 check(failed.Stack.size()==2&&failed.Stack.back()->IsRoutingFrame()&&failed.TS1RouteDefaultsCount==0,"failed native route remains a real return rather than a classic placeholder");
 content->WorldObjects->Cache.erase(definition.GUID);
}

static OBJTEntry classicType(uint32_t guid,uint16_t type) {
 st::Writer bytes(st::Endian::Little);bytes.WriteUInt32(guid);
 for(int i=0;i<4;++i)bytes.WriteUInt16(0);
 bytes.WriteUInt16(type);bytes.WriteUInt16(uint16_t(OBJDType::Normal));bytes.WriteByte('x');bytes.WriteByte(0);
 auto raw=bytes.TakeArray();st::Reader input(raw);return OBJTEntry(input,2);
}

static void seatedRouteReopenContract() {
    VMContext context(nullptr);
    VM vm(&context, nullptr);
    vm.TS1 = true;
    IffFile iff;
    FSO::Content::GameObjectResource resource(&iff, nullptr, nullptr, "chair route", true);
    OBJD definition;
    definition.GUID = 0x71c7;
    FSO::Content::GameObject object;
    object.OBJ = &definition;
    object.Resource = &resource;
    VMAvatar actor(&object);
    VMGameObject chair(&object, nullptr);
    chair.ObjectID = 2;
    chair.EntryPoints[26].ActionFunction = 4100;
    VMRoutine approach, sit;
    approach.ID = 4121;
    approach.Instructions.resize(1);
    approach.Instructions[0].Opcode = 45;
    sit.ID = 4100;
    sit.Instructions.resize(1);
    sit.Instructions[0].Opcode = 44;
    FSO::Vitaboy::Animation sitAnimation;
    OBJT types;
    types.Entries.push_back(classicType(definition.GUID, 1));
    st::Writer bytes(st::Endian::Little);
    Archive archive(bytes);
    InteractionCheckpointCodec codec(vm, archive, 28);

    for (const int savedState : {TS1RouteChairCallbackState, 0, 3}) {
        Record record;
        record.entity = &actor;
        record.avatar = std::make_unique<AvatarRecord>();
        auto& controller = record.avatar->animationController;
        controller.ScriptActive = controller.MotionForegroundTransfer = 1;
        controller.ModelState = 0;
        auto clip = std::make_shared<Model::VMAnimationState>(&sitAnimation, false);
        clip->TS1Clock = clip->TS1ScriptAnimation = true;
        record.avatar->animations = {clip};
        record.position = VMEntity::LotTilePos(32, 48, 1);
        record.preparedThread = std::make_unique<VMThread>(&context, &actor, 16);
        auto& thread = *record.preparedThread;
        thread.TS1RouteDefaultsKnown = true;
        auto owner = std::make_shared<VMStackFrame>();
        auto route = std::make_shared<VMRoutingFrame>();
        auto callback = std::make_shared<VMStackFrame>();
        for (auto* frame : {owner.get(), static_cast<VMStackFrame*>(route.get()), callback.get()}) {
            frame->Caller = &actor;
            frame->Callee = frame->StackObject = &chair;
            frame->Thread = &thread;
            frame->CodeOwner = &object;
        }
        owner->Routine = route->Routine = &approach;
        callback->Routine = &sit;
        route->TS1OriginalGraphRouting = route->TS1SharedModelRouting = true;
        route->AttemptedChair = true;
        route->CurRoute = std::make_shared<VMFindLocationResult>();
        route->CurRoute->Chair = &chair;
        thread.Stack = {owner, route, callback};
        thread.TS1ObjectUses.push_back({&chair, 3, 0});
        const auto plan = BuildTS1RouteSavePlan(thread, true, true, true);
        check(plan.ClassicPrimitiveState(owner.get()) == TS1RouteChairCallbackState &&
              plan.ClassicRecordCount == 1 && plan.NativeFrames.size() == 3,
              "classic chair state is written without changing the native stack");

        OBJMInstance original;
        original.HasPersonData = true;
        original.X = record.position.x;
        original.Y = record.position.y;
        original.Level = record.position.Level;
        original.PersonData.RoutingFrameCount = 1;
        original.PersonData.ObjectUses.push_back({chair.ObjectID, 2, 0});
        original.Stack.resize(2);
        for (size_t i = 0; i < original.Stack.size(); ++i) {
            original.Stack[i].CodeOwnerObjType = 1;
            original.Stack[i].TreeID = i == 0 ? approach.ID : sit.ID;
            original.Stack[i].StackObjectID = chair.ObjectID;
        }
        original.Stack[0].PrimitiveState = savedState;
        codec.prepareResidentialChairRestart(record, original, types);
        if (savedState == 3) {
            check(thread.Stack.size() == 3 && owner->PrimitiveState == 0 &&
                  controller.MotionForegroundTransfer == 1 && clip->TS1CompositionPriority == 1,
                  "a different saved route state cannot restart the chair callback");
            continue;
        }
        check(thread.Stack == std::vector<std::shared_ptr<VMStackFrame>>({owner, callback}) &&
              owner->PrimitiveState == TS1RouteChairCallbackState &&
              callback->SpecialResult == VMSpecialResult::Retry &&
              thread.TS1RouteDefaultsCount == 1 && thread.TS1ObjectUses.front().StackDepth == 2,
              "reopen keeps the chair callback and rebases its use above the restored route");
        check(controller.MotionForegroundTransfer == 0 && clip->TS1CompositionPriority == 6 &&
              clip->TS1RootTranslationMode == 0 && clip->TS1RootRotationMode == 0,
              "the legacy transfer belongs to the suspended chair animation");
        auto result = VMPrimitiveExitCode::ERROR;
        check(!thread.TryResumeTS1Route(owner.get(), result), "route waits for the original chair callback");
        thread.Pop(VMPrimitiveExitCode::RETURN_TRUE);
        check(thread.TryResumeTS1Route(owner.get(), result) &&
              result == VMPrimitiveExitCode::CONTINUE_NEXT_TICK && owner->PrimitiveState == 0 &&
              thread.TS1RouteDefaultsCount == 0 && thread.TS1ObjectUses.empty(),
              "the finished callback retires its use and the restored route yields once");
    }
}

static void passageCallbackReopenContract() {
    VMContext context(nullptr);
    VM vm(&context, nullptr);
    vm.TS1 = true;
    IffFile iff;
    FSO::Content::GameObjectResource resource(&iff, nullptr, nullptr, "passage route", true);
    OBJD definition;
    definition.GUID = 0x71c7;
    FSO::Content::GameObject object;
    object.OBJ = &definition;
    object.Resource = &resource;
    VMAvatar actor(&object), blocker(&object);
    actor.ObjectID = 2;
    VMGameObject target(&object, nullptr), marker(&object, nullptr);
    target.ObjectID = 3;
    VMRoutine approach, wait;
    approach.ID = 4116;
    approach.Instructions.resize(1);
    approach.Instructions[0].Opcode = 45;
    BHAV waitTree;
    waitTree.ChunkLabel = VMRoutingFrame::TS1PassageWaitAnimation;
    wait.Chunk = &waitTree;
    wait.ID = 8276;
    wait.Instructions.resize(1);
    wait.Instructions[0].Opcode = 44;
    OBJT types;
    types.Entries.push_back(classicType(definition.GUID, 1));
    st::Writer bytes(st::Endian::Little);
    Archive archive(bytes);
    InteractionCheckpointCodec codec(vm, archive, VMTS1InteractionCheckpoint::CurrentVersion);

    for (const int savedState : {TS1RoutePassageCallbackState, 0, 3}) {
        Record record;
        record.entity = &actor;
        record.avatar = std::make_unique<AvatarRecord>();
        record.position = VMEntity::LotTilePos(32, 48, 1);
        record.preparedThread = std::make_unique<VMThread>(&context, &actor, 16);
        auto& thread = *record.preparedThread;
        thread.TS1RouteDefaultsKnown = true;
        auto owner = std::make_shared<VMStackFrame>();
        auto route = std::make_shared<VMRoutingFrame>();
        auto callback = std::make_shared<VMStackFrame>();
        for (auto* frame : {owner.get(), static_cast<VMStackFrame*>(route.get()), callback.get()}) {
            frame->Caller = &actor;
            frame->Thread = &thread;
            frame->CodeOwner = &object;
        }
        owner->Callee = route->Callee = owner->StackObject = route->StackObject = &target;
        owner->Routine = route->Routine = &approach;
        route->TS1OriginalGraphRouting = route->TS1SharedModelRouting = true;
        route->PassageWait = VMRoutingFrame::TS1PassageWait{&blocker, &marker, 17, 9, record.position};
        callback->Callee = callback->StackObject = &actor;
        callback->Routine = &wait;
        thread.Stack = {owner, route, callback};
        thread.TS1ObjectUses.push_back({&actor, 3, 0});
        const auto plan = BuildTS1RouteSavePlan(thread, true, true, true);
        check(plan.ClassicPrimitiveState(owner.get()) == TS1RoutePassageCallbackState &&
              plan.ClassicRecordCount == 1 && plan.NativeFrames == thread.Stack &&
              plan.PrimitiveState(owner.get()) == 0,
              "the classic passage record must retain the callback state without changing the native route");

        OBJMInstance classic;
        classic.HasPersonData = true;
        classic.X = record.position.x;
        classic.Y = record.position.y;
        classic.Level = record.position.Level;
        classic.PersonData.RoutingFrameCount = 1;
        classic.PersonData.ObjectUses.push_back({actor.ObjectID, 2, 0});
        classic.Stack.resize(2);
        classic.Stack[0].CodeOwnerObjType = classic.Stack[1].CodeOwnerObjType = 1;
        classic.Stack[0].TreeID = approach.ID;
        classic.Stack[0].StackObjectID = target.ObjectID;
        classic.Stack[0].PrimitiveState = savedState;
        classic.Stack[1].TreeID = wait.ID;
        classic.Stack[1].StackObjectID = actor.ObjectID;
        codec.prepareResidentialPassageRestart(record, classic, types);
        if (savedState == 3) {
            check(thread.Stack.size() == 3 && owner->PrimitiveState == 0 &&
                  callback->SpecialResult == VMSpecialResult::Normal,
                  "a different classic route state must retain the original native wait");
            continue;
        }
        check(thread.Stack == std::vector<std::shared_ptr<VMStackFrame>>({owner, callback}) &&
              owner->PrimitiveState == TS1RoutePassageCallbackState &&
              callback->SpecialResult == VMSpecialResult::Retry &&
              thread.TS1RouteDefaultsCount == 1 && thread.TS1ObjectUses.front().StackDepth == 2,
              "a residential reload must retain the wait animation above the empty route record");
        thread.Pop(VMPrimitiveExitCode::RETURN_TRUE);
        auto result = VMPrimitiveExitCode::ERROR;
        check(thread.TryResumeTS1Route(owner.get(), result) &&
              result == VMPrimitiveExitCode::CONTINUE_NEXT_TICK && owner->PrimitiveState == 0 &&
              thread.TS1RouteDefaultsCount == 0 && thread.TS1ObjectUses.empty(),
              "the callback must finish before the authored route retries");
    }
}

static void portalPreviewContract() {
 using namespace FSO::LotView::Model;
 VMContext ctx(nullptr);VM vm(&ctx,nullptr);ctx.Architecture(std::make_unique<VMArchitecture>(8,8,nullptr,&ctx));
 ctx.Architecture()->Rooms[0].Map.assign(64,0);ctx.Architecture()->Rooms[0].Map[9]=1;ctx.Architecture()->Rooms[0].Map[10]=2;ctx.RoomInfo.resize(3);ctx.RebuildEnvironmentGeometry();
 IffFile iff;FSO::Content::GameObjectResource resource(&iff,nullptr,nullptr,"portal-preview",true);
 OBJD def;def.GUID=0xaabbccdd;FSO::Content::GameObject object;object.OBJ=&def;object.GUID=def.GUID;object.Resource=&resource;
 VMGameObject a(&object,nullptr),b(&object,nullptr);Entities::VMMultitileGroup group;a.MultitileGroup=b.MultitileGroup=&group;group.AddObject(&a);group.AddObject(&b);
 vm.AddEntity(&a);vm.AddEntity(&b);a.Position(LotTilePos(24,24,1));b.Position(LotTilePos(40,24,1));
 a.EntryPoints[15].ActionFunction=b.EntryPoints[15].ActionFunction=1;
 a.Thread=std::make_unique<VMThread>(&ctx,&a,4);auto pending=std::make_shared<VMQueuedAction>();pending->Callee=&b;a.Thread->Queue.push_back(pending);
 ctx.AddRoomPortal(&a,1);Model::VMRoomPortal edge(a.ObjectID,2);
 st::Writer output(st::Endian::Little);Archive out(output);InteractionCheckpointCodec encoder(vm,out,12);encoder.portal(edge);
 VMRoutingFrame route;route.Rooms.push_back(edge);st::Writer routeOutput(st::Endian::Little);Archive routeOut(routeOutput);InteractionCheckpointCodec routeEncoder(vm,routeOut,12);routeEncoder.roomRoute(route);auto routeBytes=routeOutput.ToArray();
 auto bytes=output.ToArray();ctx.RoomInfo[1].Portals.clear();
 auto decode=[&](const std::vector<uint8_t>& payload,bool preview){st::Reader input(payload);Archive in(input);InteractionCheckpointCodec codec(vm,in,12);codec.PreviewUnpublishedPortals=preview;Model::VMRoomPortal result;codec.portal(result);return result;};
 const auto beforeA=a.Position(),beforeB=b.Position();
 check(decode(bytes,true)==edge && ctx.RoomInfo[1].Portals.empty() && a.Position()==beforeA && b.Position()==beforeB,"portal preflight derives unpublished directed edge without publishing or moving objects");
 st::Reader routeInput(routeBytes);Archive routeIn(routeInput);InteractionCheckpointCodec routeDecoder(vm,routeIn,12);routeDecoder.PreviewUnpublishedPortals=true;VMRoutingFrame routeRestored;routeDecoder.roomRoute(routeRestored);
 check(routeRestored.Rooms.size()==1 && routeRestored.Rooms.front()==edge && a.Thread->Queue.size()==1 && a.Thread->Queue.front()==pending && ctx.RoomInfo[1].Portals.empty(),"pending route edge validates before publication without consuming the queued action");
 rejects([&]{decode(bytes,false);},"direct graph validation still rejects an unpublished edge");
 auto badRoom=bytes;badRoom[8]=0;badRoom[9]=0;rejects([&]{decode(badRoom,true);},"portal preview rejects changed source room");
 auto badOID=bytes;badOID[0]=127;badOID[1]=0;rejects([&]{decode(badOID,true);},"portal preview rejects unresolved portal identity");
 auto badTarget=bytes;badTarget[6]=0;badTarget[7]=0;rejects([&]{decode(badTarget,true);},"portal preview rejects a changed directed destination");
 a.GhostImage=true;rejects([&]{decode(bytes,true);},"portal preview rejects a ghost source");a.GhostImage=false;
 a.EntryPoints[15].ActionFunction=0;rejects([&]{decode(bytes,true);},"portal preview rejects missing source portal entry");a.EntryPoints[15].ActionFunction=1;
 a.MultitileGroup=nullptr;rejects([&]{decode(bytes,true);},"portal preview rejects missing source group");a.MultitileGroup=&group;
 a.Position(LotTilePos(24,24,0));auto lowLevel=bytes;lowLevel[8]=0;lowLevel[9]=0;
 rejects([&]{decode(lowLevel,true);},"portal preview rejects an unregistrable source level even with matching room");a.Position(beforeA);
 b.EntryPoints[15].ActionFunction=0;rejects([&]{decode(bytes,true);},"portal preview rejects missing sibling portal entry");b.EntryPoints[15].ActionFunction=1;
 VMGameObject c(&object,nullptr);c.MultitileGroup=&group;c.Position(LotTilePos(56,24,1));c.EntryPoints[15].ActionFunction=1;
 group.Objects.insert(group.Objects.begin()+1,&c);
 rejects([&]{decode(bytes,true);},"portal preview honors first eligible sibling order");group.Objects.erase(group.Objects.begin()+1);
 check(a.Thread->Queue.size()==1 && a.Thread->Queue.front()==pending && ctx.RoomInfo[1].Portals.empty() && a.Position()==beforeA,"rejected previews leave the pending action and portal graph unchanged");
 ctx.RegisterObjectPos(&a);check(decode(bytes,false)==edge,"published graph validates after real portal registration");
 ctx.RoomInfo[1].Portals.clear();rejects([&]{decode(bytes,false);},"final validation requires the published edge");
}

static void classicContract() {
 VM::UseWorld(false);VMContext context(nullptr);VM vm(&context,nullptr);
 // Family reconciliation below executes real source unplace/delete, including
 // room/occupancy removal after literal source OOW publication.
 context.Architecture(std::make_unique<VMArchitecture>(8,8,nullptr,&context));
 context.Architecture()->Rooms[0].Map.assign(64,0);context.RoomInfo.resize(1);context.RebuildEnvironmentGeometry();
 IffFile iff;FSO::Content::GameObjectResource resource(&iff,nullptr,nullptr,"classic fixture",true);
 auto bhav=new BHAV();bhav->ChunkProcessed=true;bhav->ChunkID=4096;bhav->Args=1;bhav->Locals=2;
 // Instruction0 is a previously completed side effect; the saved PC is1.
 for(int index=0;index<3;++index){
  BHAVInstruction op;op.Opcode=2;op.TruePointer=index==2?254:uint8_t(index+1);op.FalsePointer=255;
  FSO::SimAntics::Primitives::VMExpressionOperand args;
  args.LhsOwner=FSO::SimAntics::Engine::Scopes::VMVariableScope::MyObjectAttributes;args.LhsData=index==0?0:1;
  args.RhsOwner=FSO::SimAntics::Engine::Scopes::VMVariableScope::Literal;args.RhsData=1;
  args.Operator=FSO::SimAntics::Primitives::VMExpressionOperator::PlusEquals;args.Write(op.Operand.data());
  bhav->Instructions.push_back(op);
 }
 iff.AddChunk(bhav);
 auto idle=new BHAV();idle->ChunkProcessed=true;idle->ChunkID=4097;idle->Args=0;
 BHAVInstruction allow;allow.Opcode=17;idle->Instructions.push_back(allow);iff.AddChunk(idle);
 auto movement=new BHAV();movement->ChunkProcessed=true;movement->ChunkID=4098;movement->Locals=2;
 BHAVInstruction route;route.Opcode=27;movement->Instructions.push_back(route);iff.AddChunk(movement);
 OBJD definition;definition.GUID=0x12345678;definition.NumAttributes=2;
 FSO::Content::GameObject object;object.OBJ=&definition;object.GUID=definition.GUID;object.Resource=&resource;
 VMGameObject furniture(&object,nullptr);VMAvatar actor(&object);
 Entities::VMMultitileGroup furnitureGroup,actorGroup;
 furniture.MultitileGroup=&furnitureGroup;actor.MultitileGroup=&actorGroup;
 furnitureGroup.AddObject(&furniture);actorGroup.AddObject(&actor);
 vm.PendingIDsByGUID[definition.GUID]=10;vm.AddEntity(&furniture);
 vm.PendingIDsByGUID[definition.GUID]=20;vm.AddEntity(&actor);
 furniture.Thread=std::make_unique<VMThread>(&context,&furniture,16);actor.Thread=std::make_unique<VMThread>(&context,&actor,16);
 furniture.SetAttribute(0,9);actor.SetAttribute(0,7);
 actor.SetPersonData(Model::VMPersonDataVariable::Posture,1);
 actor.SetPersonData(Model::VMPersonDataVariable::Priority,2);
 // TS1 use count is derived from group membership and restored users, not
 // the raw object-data word. The fixture must have real group members.
 OBJT types;types.Entries.push_back(classicType(definition.GUID,23));
 OBJM snapshot;snapshot.Decoded=true;
 auto frame=[](int tree,int node){OBJMStackFrame f;f.TreeID=tree;f.NodeID=node;f.StackObjectID=32000;f.CodeOwnerObjType=23;f.Parameters={44};f.Locals={77,88};return f;};
 for(int id:{10,20}){
  auto& mapped=snapshot.ObjectData[id];mapped.GUID=definition.GUID;mapped.Instance=std::make_shared<OBJMInstance>();
  auto& inst=*mapped.Instance;inst.OBJT=&types.Entries[0];inst.TempRegisters.assign(8,0);inst.TempRegisters[3]=66;
  inst.Stack.push_back(frame(4096,1));
 }
 auto& personInst=*snapshot.ObjectData[20].Instance;personInst.HasPersonData=true;
 personInst.Stack.insert(personInst.Stack.begin(),frame(4097,0));personInst.Stack[0].Locals.clear();personInst.Stack[0].PrimitiveState=1;
 auto& person=personInst.PersonData;
 person.ActiveInteraction.TTAIndex=0;person.ActiveInteraction.UID=65535;person.ActiveInteraction.TargetID=10;person.ActiveInteraction.ActionTreeID=4096;
 person.ActiveInteraction.Flags=int(OBJMInteractionFlags::UserInitiated);person.ActiveInteraction.Priority=2;
 person.InteractionQueue.push_back(person.ActiveInteraction);person.InteractionQueue.back().UID=0;
 person.InteractionQueue.back().Priority=50;
 OBJMObjectUse use;use.TargetID=10;use.StackLength=2;person.ObjectUses.push_back(use);
 furniture.ObjectData.at(size_t(Model::VMStackObjectVariable::UseCount))=1; // already loaded from classic ObjM
 OBJMMotiveDelta delta;delta.Motive=int(Model::VMMotive::Fun);delta.TickDelta=1/1800.f;delta.StopAt=80;person.MotiveDeltas.push_back(delta);
 auto restore=[&]{st::Writer output;Archive archive(output);InteractionCheckpointCodec codec(vm,archive,7);codec.classic(snapshot,types);};
 auto oldFurniture=furniture.Thread.get(),oldActor=actor.Thread.get();
 auto priorClock=context.Clock->Ticks;auto priorRng=context.RandomSeed;
 restore();
 check(furniture.Thread.get()!=oldFurniture&&actor.Thread.get()!=oldActor,"classic candidate replaces threads only after preparation");
 check(furniture.Thread->Stack[0]->InstructionPointer==1&&furniture.Thread->Stack[0]->Locals==std::vector<int16_t>({77,88})&&furniture.Thread->Stack[0]->Args==std::vector<int16_t>({44,0,0,0})&&furniture.Thread->TempRegisters[3]==66,"classic PC locals arguments and temps survive by TypeID rather than table index");
 check(furniture.Thread->Stack[0]->StackObject==nullptr&&furniture.Thread->Stack[0]->StackObjectID()==32000,"classic scalar stack object survives without inventing a lot instance");
 check(actor.Thread->ActiveQueueBlock==0&&actor.Thread->Queue.size()==2&&actor.Thread->Queue[0]->UID==65535&&actor.Thread->Queue[1]->UID==0&&actor.Thread->ActionUID==1,"classic active and pending queues retain IDs with safe wraparound allocation");
 check(actor.GetFlag(VMEntityFlags::InteractionCanceled)&&!actor.Thread->QueueDirty&&
       !actor.Thread->Queue[0]->Cancelled,"classic reload notifies the running route without restarting the action or executing the waiting one");
 check(actor.Thread->Stack[1]->SpecialResult==VMSpecialResult::Interaction&&actor.Thread->Stack[1]->ActionTree&&actor.Thread->Stack[1]->Callee==&furniture&&actor.Thread->Queue[0]->UserQueued,"classic object use rebuilds actual interaction boundary and callee");
 check(actor.Thread->Stack[0]->PrimitiveState==1,"classic original frame primitive state survives independently of ActionTree");
 printf("classic restored posture=%d users=%d motive_rate=%d\n",actor.GetPersonData(Model::VMPersonDataVariable::Posture),furniture.GetValue(Model::VMStackObjectVariable::UseCount),actor.GetMotiveChange(int(Model::VMMotive::Fun)).PerHourChange);
 check(actor.GetPersonData(Model::VMPersonDataVariable::Posture)==1,"classic posture survives without reset cleanup");
 check(furniture.GetValue(Model::VMStackObjectVariable::UseCount)==1,"classic object use is retained by restored action");
 check(actor.GetMotiveChange(int(Model::VMMotive::Fun)).PerHourChange==1,"classic motive delta survives without reset cleanup");
 check(context.Clock->Ticks==priorClock&&context.RandomSeed==priorRng&&furniture.GetAttribute(0)==9&&actor.GetAttribute(0)==7,"classic conversion runs no simulation or repeated side effect");
 // Both PCs resolve, but an expression cannot own a child frame.
 auto& furnitureInst=*snapshot.ObjectData[10].Instance;
 furnitureInst.Stack.push_back(frame(4096,2));
 restore();
 check(furniture.Thread->Stack.empty()&&actor.Thread->Stack.size()==2&&actor.Thread->ActiveQueueBlock==0,
       "incompatible classic parent-child resets only its instance and preserves valid active avatar");
 check(actor.GetPersonData(Model::VMPersonDataVariable::Posture)==1&&furniture.GetAttribute(0)==9,
       "selective compatibility reset preserves valid posture and durable effects");
 furnitureInst.Stack.pop_back();
 for(uint16_t opcode:{uint16_t(17),uint16_t(20),uint16_t(22),uint16_t(27),uint16_t(28),uint16_t(30),uint16_t(45),uint16_t(4096)}){
  furnitureInst.Stack={frame(4098,0),frame(4096,1)};
  vm.Assemble(movement)->Instructions[0].Opcode=opcode;restore();
  check(furniture.Thread->Stack.size()==2,"exact Alex tree-running primitive/subroutine parent retains continuation");
 }
 vm.Assemble(movement)->Instructions[0].Opcode=27;
 furnitureInst.Stack={frame(4096,1)};
 vm.Assemble(idle)->Instructions[0].Opcode=2;restore();
 check(actor.Thread->Stack.empty()&&actor.Thread->Queue.empty()&&actor.GetMotiveChange(int(Model::VMMotive::Fun)).PerHourChange==1,
       "incompatible avatar reset still imports saved motive changes before exact reference reset");
 vm.Assemble(idle)->Instructions[0].Opcode=17;restore();
 furnitureInst.Stack[0].NodeID=300;restore();
 check(furniture.Thread->Stack.empty()&&actor.Thread->Stack.size()==2,"out-of-range historic PC resets only incompatible instance");
 furnitureInst.Stack[0].NodeID=1;furnitureInst.Stack[0].TreeID=4999;restore();
 check(furniture.Thread->Stack.empty()&&actor.Thread->Stack.size()==2,"missing historic routine resets only incompatible instance");
 furnitureInst.Stack[0].TreeID=4096;restore();
 furniture.Thread->NextInstruction();
 check(furniture.GetAttribute(0)==9&&furniture.GetAttribute(1)==1&&furniture.Thread->Stack[0]->InstructionPointer==2,"real thread consumer continues at saved PC without replaying prior effect");
 oldFurniture=furniture.Thread.get();oldActor=actor.Thread.get();personInst.Stack.back().CodeOwnerObjType=99;
 rejects(restore,"classic malformed owner rejects before thread publication");
 check(furniture.Thread.get()==oldFurniture&&actor.Thread.get()==oldActor&&furniture.GetAttribute(1)==1,"classic failed preparation leaves earlier thread and effects intact");
 personInst.Stack.back().CodeOwnerObjType=23;
 person.ObjectUses[0].StackLength=99;rejects(restore,"classic invalid object use is explicit and never reset silently");person.ObjectUses[0].StackLength=2;
 personInst.Stack[0].TreeID=4098; // portal subroutine under a route primitive
 personInst.Stack[0].NodeID=0;
 personInst.Stack[0].Locals={0,0};person.ActiveInteraction.TTAIndex=-1;person.InteractionQueue.clear();
 restore();
 check(actor.Thread->Stack[1]->SpecialResult==VMSpecialResult::Retry&&!actor.Thread->Stack[1]->ActionTree&&actor.Thread->Stack[1]->Callee==&furniture,"classic portal returns retry current movement primitive without replaying enclosing action");
 actor.Thread->Pop(VMPrimitiveExitCode::RETURN_TRUE);
 check(actor.Thread->Stack.size()==1&&actor.Thread->Stack[0]->InstructionPointer==0&&actor.Thread->TempRegisters[3]==66,"real Retry consumer returns to saved movement primitive and preserves registers");
 snapshot.ObjectData[10].Instance->Stack.clear();personInst.Stack.clear();person.ObjectUses.clear();restore();
 check(furniture.Thread->Stack.empty()&&actor.Thread->Stack.empty()&&actor.Thread->ActiveQueueBlock==-1,"genuinely empty classic stacks remain valid without authored Reset or fabricated actions");
 FSO::Vitaboy::Animation anim;anim.Name="fixture";anim.Duration=1000;anim.Motions.resize(1);anim.Motions[0].FrameCount=30;
 FSO::Vitaboy::TimePropertyList properties;
 for(int time:{0,250,750}){FSO::Vitaboy::TimePropertyListItem item;item.ID=time;properties.Items.push_back(item);}anim.Motions[0].TimeProperties.push_back(properties);
 auto state=ClassicAnimation(&anim,"fixture;1;1000;500;1000;0;1;1",2,10000);
 check(state->TS1ScriptInterruptible==-1,"a classic clip starts with the original loader's interrupt permission");
 check(state->TS1Clock&&state->TS1Timestamp==10000&&state->TS1Phase==.5f&&state->CurrentFrame==15&&
       state->EventsRun==2&&state->EventQueue.empty()&&state->TimePropertyLists.size()==3&&state->TS1EventCursor==2,
       "classic animation resumes phase and consumed-event count without replaying elapsed properties");
 state->AdvanceTS1Clock(10000);
 check(state->CurrentFrame==15,"restored animation does not advance at its load timestamp");
 state->AdvanceTS1Clock(10450);
 check(!state->EndReached&&std::abs(state->TS1Phase-.95f)<.0001f,"classic animation advances by duration after reopening");
 state->AdvanceTS1Clock(10550);
 check(state->EndReached&&state->TS1Phase==1.f,"classic animation completes at its duration boundary");
 FSO::Vitaboy::TimePropertyListItem quantized;quantized.ID=500;
 FSO::Vitaboy::PropertyListItem xevt;xevt.KeyPairs.push_back({"xevt","0"});quantized.Properties.Items.push_back(xevt);
 anim.Motions[0].TimeProperties[0].Items={quantized};
 auto consumed=ClassicAnimation(&anim,"fixture;1;1000;499;1000;0;1;1",1,10000);
 check(consumed->TimePropertyLists.size()==1&&consumed->TS1EventCursor==1&&consumed->EventsRun==1,
       "classic consumed xevt beyond rounded phase boundary cannot replay its side effect");
 anim.Motions[0].TimeProperties[0]=properties;
 auto backwards=ClassicAnimation(&anim,"fixture;1;-1000;500;1000;0;1;1",1,10000);
 check(backwards->PlayingBackwards&&backwards->TimePropertyLists.size()==3&&backwards->TS1EventCursor==1,
       "classic backwards animation resumes at the next uncrossed property");
 auto stopped=ClassicAnimation(&anim,"fixture;1;0;499;1000;0;1;1",0,10000);
 check(stopped->EndReached&&stopped->Speed==0.f,"zero-rate classic foreground completes its script wait");
 auto posture=ClassicAnimation(&anim,"fixture;-10;1000;907;1000;1;1;1",0,10000);
 check(posture->Loop&&posture->TS1CompositionPriority==-10&&std::abs(posture->TS1Phase-.907f)<.0001f,
       "classic posture retains its own progress, priority and loop");
 check(posture->AdvanceTS1Clock(10100)&&std::abs(posture->TS1Phase-.007f)<.0001f,
       "restored posture loops from saved progress instead of starting again");
 rejects([&]{ClassicAnimation(&anim,"fixture;1;1000;bad;1000;0;1;1",0,10000);},"malformed classic animation numeric state is rejected");
 // Exercise the family activation consumer too: a resident's saved OOW pose
 // is authored state, while only newly created arrivals need placement.
 auto content=FSO::Content::Content::Get();auto previous=std::move(content->Neighborhood);
 content->Neighborhood=std::make_unique<FSO::Content::TS1::TS1NeighborhoodProvider>(content);
 auto& provider=*content->Neighborhood;provider.MainResource=std::make_unique<IffFile>();
 auto neighbors=new NBRS();neighbors->ChunkProcessed=true;provider.MainResource->AddChunk(neighbors);provider.Neighbors=neighbors;
 auto family=new FAMI();family->ChunkProcessed=true;family->ChunkID=1;family->HouseNumber=9;
 family->FamilyGUIDs={definition.GUID};family->Budget=1234;provider.MainResource->AddChunk(family);
 vm.GlobalState.assign(38,0);actor.Position(FSO::LotView::Model::LotTilePos::OUT_OF_WORLD);
 auto retained=actor.Thread.get();VMTS1FamilyLoader loader(&vm);auto household=loader.LoadFamily(9,family,true);
 check(household.size()==1&&household[0]==&actor&&actor.Position()==FSO::LotView::Model::LotTilePos::OUT_OF_WORLD&&actor.Thread.get()==retained,"real family activation preserves existing resident OOW position and thread");
 check(family->Budget==1234&&vm.GetGlobalValue(VMTS1Neighbourhood::GLOBAL_BUDGET_MOD)==1234,"family activation keeps one budget without replaying action charges");
 // A decoded off-world visitor is also a saved participant. Family selection
 // must leave its identity and dormant continuation available to ODHI restore.
 OBJD visitorDefinition;visitorDefinition.GUID=0x12345679;
 FSO::Content::GameObject visitorObject;visitorObject.OBJ=&visitorDefinition;
 visitorObject.GUID=visitorDefinition.GUID;visitorObject.Resource=&resource;
 VMAvatar visitor(&visitorObject);Entities::VMMultitileGroup visitorGroup;
 visitor.MultitileGroup=&visitorGroup;visitorGroup.AddObject(&visitor);
 visitor.ObjectID=30;visitor.Position(FSO::LotView::Model::LotTilePos::OUT_OF_WORLD);
 visitor.SetPersonData(Model::VMPersonDataVariable::PersonType,2);
 visitor.SetPersonData((Model::VMPersonDataVariable)VMTS1Neighbourhood::PD_NEIGHBOR_ID,17);
 visitor.TS1SchedulerState=0x80000;
 visitor.Thread=std::make_unique<VMThread>(&context,&visitor,16);
 auto dormant=std::make_shared<VMStackFrame>();dormant->Caller=&visitor;dormant->Callee=&visitor;
 dormant->CodeOwner=&visitorObject;dormant->Routine=vm.Assemble(bhav);dormant->InstructionPointer=0;
 dormant->Args={19};dormant->Locals={23,29};visitor.Thread->Stack.push_back(dormant);
 vm.PendingIDsByGUID[visitorDefinition.GUID]=30;vm.AddEntity(&visitor);
 auto visitorThread=visitor.Thread.get();const auto activationTick=context.Clock->Ticks;const auto activationSeed=context.RandomSeed;
 loader.LoadFamily(9,family,true);
 check(vm.GetObjectById(30)==&visitor&&!visitor.Dead&&visitor.Position()==FSO::LotView::Model::LotTilePos::OUT_OF_WORLD&&
       visitor.Thread.get()==visitorThread&&visitor.Thread->Stack.size()==1&&visitor.Thread->Stack.front()==dormant&&
       dormant->InstructionPointer==0&&dormant->Args==std::vector<int16_t>{19}&&dormant->Locals==std::vector<int16_t>({23,29})&&
       visitor.TS1SchedulerState==0x80000&&context.Clock->Ticks==activationTick&&context.RandomSeed==activationSeed,
       "decoded non-family offworld visitor keeps identity, dormant frame and manager state through family activation");
 // Keep the resident placed while exercising only undecoded visitor cleanup;
 // publish its occupancy through the normal registered placement consumer.
 actor.Position(FSO::LotView::Model::LotTilePos(16,16,1));actor.PositionChange(&context,true);
 loader.LoadFamily(9,family,false);
 check(visitor.Dead&&vm.GetObjectById(30)==nullptr&&visitorGroup.Objects.empty(),
       "undecoded offworld visitor still follows legacy cleanup fallback");
 content->Neighborhood=std::move(previous);
 vm.Entities.clear();vm.ObjectsById.clear();
}

static void dialogContract() {
 VM::UseWorld(false);VMContext context(nullptr);VM vm(&context,nullptr);
 // The real codec reader resolves owners through the content provider. Keep
 // the synthetic definition in an isolated provider, never an ambient cache.
 auto content=FSO::Content::Content::Get();
 struct RestoreProvider {
  FSO::Content::Content* content;
  std::unique_ptr<FSO::Content::WorldObjectProvider> original;
  ~RestoreProvider(){content->WorldObjects=std::move(original);}
 } provider{content,std::move(content->WorldObjects)};
 content->WorldObjects=std::make_unique<FSO::Content::WorldObjectProvider>(content);
 IffFile iff;FSO::Content::GameObjectResource resource(&iff,nullptr,nullptr,"dialog fixture",true);
 auto dialog=new BHAV();dialog->ChunkProcessed=true;dialog->ChunkID=4096;
 BHAVInstruction prompt;prompt.Opcode=36;prompt.TruePointer=1;prompt.FalsePointer=2;
 Primitives::VMDialogOperand operand;operand.Type=Primitives::VMDialogType::YesNo;operand.Write(prompt.Operand.data());
 dialog->Instructions.push_back(prompt);
 for(int i=0;i<2;++i){BHAVInstruction side;side.Opcode=2;side.TruePointer=254;side.FalsePointer=255;
  Primitives::VMExpressionOperand a;a.LhsOwner=Scopes::VMVariableScope::MyObjectAttributes;a.LhsData=i;
  a.RhsOwner=Scopes::VMVariableScope::Literal;a.RhsData=1;a.Operator=Primitives::VMExpressionOperator::PlusEquals;a.Write(side.Operand.data());dialog->Instructions.push_back(side);}
 iff.AddChunk(dialog);
 OBJD definition;definition.GUID=0x12345678;definition.NumAttributes=2;
 FSO::Content::GameObject object;object.OBJ=&definition;object.GUID=definition.GUID;object.Resource=&resource;
 content->WorldObjects->Cache[definition.GUID]=std::make_unique<FSO::Content::GameObject>(object);
 VMGameObject actor(&object,nullptr);actor.ObjectID=10;
 Entities::VMMultitileGroup group;group.AddObject(&actor);actor.MultitileGroup=&group;
 vm.Entities={&actor};vm.ObjectsById[10]=&actor;
 auto original=std::make_unique<VMThread>(&context,&actor,16);
 auto frame=std::make_shared<VMStackFrame>();frame->Thread=original.get();frame->Caller=frame->Callee=frame->StackObject=&actor;
 frame->CodeOwner=&object;frame->Routine=vm.Assemble(dialog);frame->Args.resize(4);original->Stack.push_back(frame);
 actor.Thread=std::move(original);
 auto write=[&](VMThread& thread,uint32_t version){st::Writer bytes(st::Endian::Little);Archive archive(bytes);InteractionCheckpointCodec codec(vm,archive,version);codec.thread(thread);return bytes.ToArray();};
 auto read=[&](const std::vector<uint8_t>& bytes,uint32_t version){auto candidate=std::make_unique<VMThread>(&context,&actor,16);st::Reader in(bytes);Archive archive(in);InteractionCheckpointCodec codec(vm,archive,version);codec.thread(*candidate);check(!in.has_more(),"thread payload consumed exactly");return candidate;};
 VMThread depthFixture(&context,&actor,4);auto first=std::make_shared<VMStackFrame>();first->Routine=frame->Routine;
 auto internal=std::make_shared<VMRoutingFrame>();auto last=std::make_shared<VMStackFrame>();last->Routine=frame->Routine;
 depthFixture.Stack={first,internal,last};
 check(depthFixture.TS1ClassicUseDepth(3)==2&&depthFixture.TS1NativeUseDepth(2)==3,"authored-route-authored use depth maps 3 to 2 and back");
 rejects([&]{depthFixture.TS1ClassicUseDepth(2);},"a use cannot end on an internal routing frame");
 actor.Thread->TS1ObjectUses.push_back({&actor,1,1});actor.Thread->TS1FlaggedUseTarget=&actor;
 actor.Thread->TS1LastInteraction.TargetID=10;actor.Thread->TS1LastInteraction.Icon=10;actor.Thread->TS1LastInteraction.TTAIndex=4;
 auto useBytes=write(*actor.Thread,12);auto useRestored=read(useBytes,12);
 check(useRestored->TS1ObjectUses.size()==1 && useRestored->TS1ObjectUses[0].Target==&actor && useRestored->TS1ObjectUses[0].StackDepth==1 &&
       useRestored->TS1ObjectUses[0].Flag==1 && useRestored->TS1FlaggedUseTarget==&actor && useRestored->TS1LastInteraction.Icon==10,
       "v12 persists object uses and current/last icon without reacquisition");
 actor.Thread->TS1ObjectUses.clear();actor.Thread->TS1FlaggedUseTarget=nullptr;actor.Thread->TS1LastInteraction={};
 const auto legacy=write(*actor.Thread,7);auto old=read(legacy,7);
 check(!old->BlockingState&&old->Stack.back()->InstructionPointer==0&&write(*old,7)==legacy,"version7 thread byte layout remains readable and exact");
 auto pending=std::make_shared<Primitives::VMDialogResult>();pending->Type=operand.Type;pending->WaitTime=123;pending->Version=42;pending->Timeout=456;pending->ResponseText="accepted text";pending->HasDisplayed=true;
 actor.Thread->BlockingState=pending;
 auto bytes=write(*actor.Thread,8);
 check(pending->HasDisplayed&&!pending->Responded&&pending->WaitTime==123,"capture never mutates dialog presentation response or wait");
 auto restored=read(bytes,8);auto state=std::dynamic_pointer_cast<Primitives::VMDialogResult>(restored->BlockingState);
 check(state&&!state->Responded&&state->WaitTime==123&&state->Version==42&&state->Timeout==456&&state->ResponseText=="accepted text"&&!state->HasDisplayed,
       "version8 restores complete unanswered dialog state with fresh presentation");
 actor.Thread=std::move(restored);int shown=0;vm.OnDialog=[&](Model::VMDialogInfo& info){++shown;check(info.Block&&info.Operand.Type==operand.Type,"restored UI uses actual blocking dialog producer");};
 auto clock=context.Clock->Ticks;auto rng=context.RandomSeed;VMTS1InteractionCheckpoint::PresentDialogs(vm);VMTS1InteractionCheckpoint::PresentDialogs(vm);
 check(shown==1&&state->HasDisplayed&&actor.Thread->Stack.back()->InstructionPointer==0&&context.Clock->Ticks==clock&&context.RandomSeed==rng,
       "unanswered UI appears once before first tick without PC clock or RNG advance");
 check(write(*actor.Thread,8)==bytes,"fresh presentation does not change persisted dialog bytes");
 // Accepted response survives save/load, is never re-prompted and executes one
 // authored branch only after the ordinary VM instruction consumer resumes.
 for(uint8_t code:{uint8_t(0),uint8_t(1)}){
  state->Responded=true;state->ResponseCode=code;
  auto answered=write(*actor.Thread,8);auto next=read(answered,8);auto response=std::dynamic_pointer_cast<Primitives::VMDialogResult>(next->BlockingState);
  actor.Thread=std::move(next);auto before=shown;VMTS1InteractionCheckpoint::PresentDialogs(vm);
  check(shown==before&&response->Responded&&response->ResponseCode==code,"accepted response fresh restore never re-prompts or consumes during load");
  actor.Thread->NextInstruction();
  check(!actor.Thread->BlockingState&&actor.Thread->Stack.back()->InstructionPointer==(code==0?1:2),"real dialog consumer consumes accepted response and takes correct authored branch");
  auto effects=actor.GetAttribute(code);actor.Thread->NextInstruction();
  check(actor.GetAttribute(code)==effects+1,"continued dialog branch side effect runs exactly once");
  actor.Thread=read(bytes,8);state=std::dynamic_pointer_cast<Primitives::VMDialogResult>(actor.Thread->BlockingState);
 }
 // Failures prepare only a detached candidate: live actor/state remain intact.
 auto retained=actor.Thread.get();auto prior=actor.Thread->BlockingState;
 auto truncated=bytes;truncated.pop_back();rejects([&]{read(truncated,8);},"truncated dialog payload rejects before publication");
 check(actor.Thread.get()==retained&&actor.Thread->BlockingState==prior,"malformed read leaves live thread and response untouched");
 state->Type=Primitives::VMDialogType::TextEntry;rejects([&]{write(*actor.Thread,8);},"mismatched dialog type rejected");state->Type=operand.Type;
 auto& instruction=actor.Thread->Stack.back()->Routine->Instructions[0];
 instruction.Opcode=39;rejects([&]{write(*actor.Thread,8);},"dialog semiglobal missing source rejected before publication");instruction.Opcode=36;
 state->ResponseText=std::string(1,'\0');rejects([&]{write(*actor.Thread,8);},"malformed response text rejected");state->ResponseText="";
 state->WaitTime=-1;rejects([&]{write(*actor.Thread,8);},"negative dialog wait rejected");state->WaitTime=0;
 auto eod=std::make_shared<VMEODPluginThreadState>();actor.Thread->BlockingState=eod;
 rejects([&]{write(*actor.Thread,8);},"unsupported TSO async state remains rejected");
 actor.Thread->BlockingState.reset();actor.Thread->EODConnection=eod;
 rejects([&]{write(*actor.Thread,8);},"unsupported EOD connection remains rejected");
 // The iconless standard cancellation action uses an existing saved flag,
 // not an idle scheduling mode or a new ODHI field. Both accepted layouts
 // must preserve the explicit null icon rather than invent a target portrait.
 actor.Thread->EODConnection.reset();
 auto hidden=std::make_shared<VMQueuedAction>();
 hidden->Callee=hidden->StackObject=&actor;hidden->CodeOwner=&object;
 hidden->ActionRoutine=vm.Assemble(dialog);hidden->Args.assign(4,0);
 hidden->InteractionNumber=33;hidden->Priority=50;hidden->UID=123;
 hidden->Flags=TTABFlags::TS1HideQueueIcon;hidden->Mode=VMQueueMode::Normal;
 actor.Thread->Queue={hidden};actor.Thread->ActiveQueueBlock=-1;
 for(uint32_t version:{uint32_t(7),uint32_t(8)}){
  const auto encoded=write(*actor.Thread,version);auto loaded=read(encoded,version);
  const auto action=loaded->Queue.at(0);
  check(action->HasHiddenIcon()&&!action->IconOwner()&&!PersistedActionIcon(vm,*action)&&
        action->Mode==VMQueueMode::Normal&&action->InteractionNumber==33&&action->Priority==50,
        "iconless cleanup preserves ordinary scheduling and null icon through existing saved layout");
  check(write(*loaded,version)==encoded,"iconless queue state writes back without layout drift");
 }
 hidden->Flags=TTABFlags(0);
 check(hidden->IconOwner()==&actor,"ordinary missing custom icon retains target fallback");
 actor.Thread->Queue.clear();
 OBJT stateTypes;stateTypes.Entries.push_back(classicType(definition.GUID,23));
 OBJM companion;companion.Decoded=true;auto& source=companion.ObjectData[10];source.Instance=std::make_shared<OBJMInstance>();source.Instance->OBJT=&stateTypes.Entries[0];
 OBJMStackFrame sourceFrame;sourceFrame.TreeID=4096;sourceFrame.NodeID=0;sourceFrame.StackObjectID=10;sourceFrame.CodeOwnerObjType=23;
 source.Instance->Stack={sourceFrame};
 const auto unchangedBody=write(*actor.Thread,8);
 for(int state:{0,1}){
  actor.Thread->Stack[0]->PrimitiveState=state;
  check(write(*actor.Thread,8)==unchangedBody,"primitive state does not change ODHI8 byte layout");
  std::map<int16_t,Record> candidates;auto& candidate=candidates[10];candidate.entity=&actor;candidate.preparedThread=read(unchangedBody,8);
  source.Instance->Stack[0].PrimitiveState=state;
  st::Writer unused;Archive archive(unused);InteractionCheckpointCodec codec(vm,archive,8);
  codec.preparePrimitiveStates(candidates,companion,&stateTypes);
  check(candidate.preparedThread->Stack[0]->PrimitiveState==state,"matched classic companion restores exact zero/one primitive state");
 }
 source.Instance->Stack[0].TreeID=4999;
 std::map<int16_t,Record> mismatched;auto& oldProjection=mismatched[10];oldProjection.entity=&actor;oldProjection.preparedThread=read(unchangedBody,8);
 st::Writer ignored;Archive ignoredArchive(ignored);InteractionCheckpointCodec overlay(vm,ignoredArchive,8);
 overlay.preparePrimitiveStates(mismatched,companion,&stateTypes);
 check(oldProjection.preparedThread->Stack[0]->PrimitiveState==0&&oldProjection.preparedThread->Stack[0]->Routine->ID==4096,
       "mismatched legacy classic projection never overlays a valid native execution graph");
 vm.Entities.clear();vm.ObjectsById.clear();
}

// Production routing, collision, child-yield and v10 route codec consumers.
static void footprintConsumerContract() {
 using namespace FSO::SimAntics::Model;
 using namespace FSO::LotView::Model;
 VM::UseWorld(false); VMContext ctx(nullptr); VM vm(&ctx,nullptr);
 ctx.Architecture(std::make_unique<VMArchitecture>(8,8,nullptr,&ctx));
 ctx.Architecture()->Rooms[0].Map.assign(64,0); ctx.RoomInfo.resize(1);ctx.RebuildEnvironmentGeometry();
 IffFile iff; FSO::Content::GameObjectResource resource(&iff,nullptr,nullptr,"footprint-consumers",true);
 auto child=new BHAV(); child->ChunkProcessed=true;child->ChunkID=4096;
 BHAVInstruction instruction; instruction.Opcode=17; child->Instructions.push_back(instruction);iff.AddChunk(child);
 OBJD def;def.GUID=0x43123456;FSO::Content::GameObject object;object.OBJ=&def;object.GUID=def.GUID;object.Resource=&resource;
 VMAvatar actor(&object),departed(&object); VMGameObject blocker(&object,nullptr),chair(&object,nullptr);
 Entities::VMMultitileGroup ag,dg,bg,cg;
 actor.MultitileGroup=&ag;departed.MultitileGroup=&dg;blocker.MultitileGroup=&bg;chair.MultitileGroup=&cg;
 ag.AddObject(&actor);dg.AddObject(&departed);bg.AddObject(&blocker);cg.AddObject(&chair);
 for(auto entity:{static_cast<VMEntity*>(&actor),static_cast<VMEntity*>(&departed),static_cast<VMEntity*>(&blocker),static_cast<VMEntity*>(&chair)}) {
  vm.AddEntity(entity);entity->Thread=std::make_unique<VMThread>(&ctx,entity,16);
 }
 auto place=[&](VMEntity& entity,const LotTilePos& where){
  entity.PrePositionChange(&ctx);entity.Position(where);entity.PositionChange(&ctx,true);
 };
 actor.SetValue(VMStackObjectVariable::PlacementFlags,int16_t(VMPlacementFlags::OnTerrain));
 const LotTilePos pos(64,64,1);actor.Direction(Direction::NORTH);place(actor,pos);
 actor.SetPersonData(VMPersonDataVariable::FootprintExtension,0);actor.RefreshTS1Footprint();
 // Import literal authored numeric geometry after real tile registration;
 // the source placement consumer reads this cache, independently of occupancy.
 place(blocker,LotTilePos(64,56,1));blocker.RestoreTS1Footprint(61,54,67,58);
 check(actor.PositionValid(pos,Direction::NORTH,&ctx).Status==VMPlacementError::Success,"ordinary pose is clear before requested extension");
 auto routeFor=[&](int posture) {
  actor.SetPersonData(VMPersonDataVariable::Posture,posture);
  actor.SetPersonData(VMPersonDataVariable::RouteFootprintMask,8);
  actor.SetPersonData(VMPersonDataVariable::FootprintExtension,0);
  actor.RefreshTS1Footprint();
  auto route=std::make_shared<VMRoutingFrame>();route->Caller=&actor;route->Callee=&actor;route->Thread=actor.Thread.get();
  // Isolate the pre18 completion/footprint consumer; no model-update stage
  // runs in this direct Tick fixture.
  route->TS1SharedModelRouting=false;
  actor.Thread->Stack={route};route->Init();route->State=VMRoutingFrameState::TURN_ONLY;
  route->CurRoute=std::make_shared<VMFindLocationResult>();route->CurRoute->FaceAnywhere=true;
  return route;
 };
 auto standing=routeFor(0);auto original=actor.Footprint.get();
 check(standing->Tick()==VMPrimitiveExitCode::CONTINUE && standing->State==VMRoutingFrameState::FAILED &&
       actor.GetPersonData(VMPersonDataVariable::RouteResult)==1 && actor.GetPersonData(VMPersonDataVariable::FootprintExtension)==0 && actor.Footprint.get()==original,
       "blocked extension fails standing route without committing cached bounds");
 auto sitting=routeFor(1);original=actor.Footprint.get();
 check(sitting->Tick()==VMPrimitiveExitCode::RETURN_TRUE && actor.GetPersonData(VMPersonDataVariable::FootprintExtension)==0 && actor.Footprint.get()==original,
       "blocked extension retains nonstanding success and cached bounds");
 auto existing=routeFor(0);
 existing->TS1PendingFootprint=0;actor.SetPersonData(VMPersonDataVariable::RouteFootprintMask,0);
 actor.SetPersonData(VMPersonDataVariable::FootprintExtension,8);actor.RefreshTS1Footprint();original=actor.Footprint.get();
 check(existing->Tick()==VMPrimitiveExitCode::CONTINUE && existing->State==VMRoutingFrameState::FAILED &&
       actor.GetPersonData(VMPersonDataVariable::FootprintExtension)==8 && actor.Footprint.get()==original,
       "zero request validates existing extension and retains it on rejection");
 place(blocker,LotTilePos::OUT_OF_WORLD);auto accepted=routeFor(0);
 check(accepted->Tick()==VMPrimitiveExitCode::RETURN_TRUE && actor.GetPersonData(VMPersonDataVariable::FootprintExtension)==8 && actor.Footprint && actor.Footprint->y1==53,
       "accepted extension publishes final bounds through turn-only route");
 // The chair entry point yields a real child after route Init captured PD72.
 actor.SetPersonData(VMPersonDataVariable::FootprintExtension,0);
 auto yielding=routeFor(0);yielding->State=VMRoutingFrameState::INITIAL;
 yielding->Choices=std::make_unique<std::vector<VMFindLocationResult>>();yielding->CurRoute->Chair=&chair;
 chair.EntryPoints[26].ActionFunction=4096;place(chair,pos);chair.RestoreTS1Footprint(61,61,67,67);
 chair.SetValue(VMStackObjectVariable::Flags,int16_t(VMEntityFlags::AllowPersonIntersection));
 check(yielding->Tick()==VMPrimitiveExitCode::CONTINUE && actor.Thread->Stack.size()==2 &&
       actor.GetPersonData(VMPersonDataVariable::RouteFootprintMask)==0 && yielding->TS1PendingFootprint==8,
       "chair child yield clears live request while route owns its original mask");
 st::Writer output(st::Endian::Little);Archive out(output);InteractionCheckpointCodec writer(vm,out,10);writer.route(*yielding,nullptr);
 const auto bytes=output.ToArray();st::Reader input(bytes);Archive in(input);InteractionCheckpointCodec reader(vm,in,10);
 auto resumed=std::make_shared<VMRoutingFrame>();reader.route(*resumed,nullptr);
 check(!input.has_more() && resumed->TS1PendingFootprintKnown && resumed->TS1PendingFootprint==8 &&
       actor.GetPersonData(VMPersonDataVariable::RouteFootprintMask)==0,
       "v10 route restore retains pending request while child has cleared live PD72");
 resumed->Caller=&actor;resumed->Callee=&actor;resumed->Thread=actor.Thread.get();actor.Thread->Stack={resumed};
 actor.Thread->LastStackExitCode=VMPrimitiveExitCode::RETURN_TRUE;actor.Container=&chair;
 actor.SetPersonData(VMPersonDataVariable::Posture,1);actor.Footprint.reset();
 check(resumed->Tick()==VMPrimitiveExitCode::RETURN_TRUE && actor.GetPersonData(VMPersonDataVariable::RouteFootprintMask)==8 &&
       actor.GetPersonData(VMPersonDataVariable::FootprintExtension)==8 && !actor.Footprint,
       "resumed contained chair continuation validates permitted chair and restores request");
 // A solid chair proves that contained continuation did not bypass validation.
 chair.SetValue(VMStackObjectVariable::Flags,0);
 resumed->State=VMRoutingFrameState::INITIAL;resumed->AttemptedChair=true;
 actor.SetPersonData(VMPersonDataVariable::FootprintExtension,0);
 check(resumed->Tick()==VMPrimitiveExitCode::RETURN_TRUE && actor.GetPersonData(VMPersonDataVariable::FootprintExtension)==0 && !actor.Footprint,
       "contained chair rejection follows nonstanding policy and clears attempted extension");
 actor.Container=nullptr;place(chair,LotTilePos::OUT_OF_WORLD);
 // Removal must erase the live cache before a reused identity can be observed.
 auto cache=routeFor(0);cache->AvatarsToConsider.insert(&departed);actor.Thread->Stack={cache};
 vm.RemoveEntity(&departed);
 check(departed.Dead && !cache->AvatarsToConsider.count(&departed),"VM deletion clears live routing blocker cache");
 actor.Thread->Stack.clear();vm.Entities.clear();vm.ObjectsById.clear();
}

int main(){try{
 VMContext context(nullptr);VM vm(&context,nullptr);
 IffFile iff;FSO::Content::GameObjectResource resource(&iff,nullptr,nullptr,"route-fixture",true);
 OBJD definition;definition.GUID=0x12345678;definition.ChunkLabel="route fixture";
 FSO::Content::GameObject object;object.OBJ=&definition;object.GUID=definition.GUID;object.Resource=&resource;
 VMGameObject dead(&object,nullptr),live(&object,nullptr),replacement(&object,nullptr);
 dead.ObjectID=7;dead.Dead=true;live.ObjectID=8;replacement.ObjectID=7;
 vm.ObjectsById[8]=&live;
 auto write=[&](VMRoutingFrame& r,VMRoutingFrame* parent=nullptr){st::Writer bytes(st::Endian::Little);Archive archive(bytes);InteractionCheckpointCodec codec(vm,archive,6);codec.route(r,parent);return bytes.ToArray();};
 auto read=[&](const std::vector<uint8_t>& bytes,VMRoutingFrame& r,VMRoutingFrame* parent=nullptr){st::Reader input(bytes);Archive archive(input);InteractionCheckpointCodec codec(vm,archive,6);codec.route(r,parent);};
 auto writeRouteVersion=[&](VMRoutingFrame& r,uint32_t version){st::Writer bytes(st::Endian::Little);Archive archive(bytes);InteractionCheckpointCodec codec(vm,archive,version);codec.route(r,nullptr);return bytes.ToArray();};
 auto readRouteVersion=[&](const std::vector<uint8_t>& bytes,VMRoutingFrame& r,uint32_t version){st::Reader input(bytes);Archive archive(input);InteractionCheckpointCodec codec(vm,archive,version);codec.route(r,nullptr);return !input.has_more();};
 VMRoutingFrame route;route.Target=&dead;route.State=VMRoutingFrameState::WALKING;route.PushTick=22;route.WaitTime=91;route.CallFailureTrees=true;route.Velocity=3;
 route.WalkTo=std::make_shared<std::list<st::Point>>();route.WalkTo->push_back({12,13});route.CurRoute=std::make_shared<VMFindLocationResult>();route.CurRoute->Chair=&dead;
 route.Rooms.push_back({99,5});route.CurrentPortal={99,5};route.IgnoredRooms.insert({99,5});
 const auto bytes=write(route);VMRoutingFrame restored;read(bytes,restored);
 check(restored.State==VMRoutingFrameState::FAILED&&restored.HeldResult==int(VMPrimitiveExitCode::RETURN_FALSE)&&restored.PushTick==22,"dead target becomes an existing-format failed return");
 check(!restored.Target&&!restored.Slot&&!restored.CurRoute&&!restored.WalkTo&&!restored.Choices&&restored.Rooms.empty()&&!restored.CurrentPortal.ObjectID&&restored.IgnoredRooms.empty()&&restored.AvatarsToConsider.empty()&&restored.WaitTime==0&&!restored.CallFailureTrees,"abandoned route carries no target/path/portal/goal refs or feedback");
 check(route.Target==&dead&&route.State==VMRoutingFrameState::WALKING&&route.WaitTime==91&&route.CurRoute->Chair==&dead&&route.Rooms.size()==1&&route.HeldResult==-1,"capture does not mutate live route or its lifecycle");
 vm.ObjectsById[7]=&replacement;check(write(route)==bytes,"dead target with reused ID never binds replacement");
 check(write(restored)==bytes,"canonical failed route is byte-stable on recapture");
 VMRoutingFrame parent;route.ParentRoute=&parent;auto nested=write(route,&parent);VMRoutingFrame restoredNested;read(nested,restoredNested,&parent);check(restoredNested.ParentRoute==&parent&&restoredNested.HeldResult==int(VMPrimitiveExitCode::RETURN_FALSE),"nested route preserves enclosing parent chain");route.ParentRoute=nullptr;
 VMRoutingFrame pendingRoute;pendingRoute.TS1PendingFootprint=0x1234;pendingRoute.TS1PendingFootprintKnown=true;
 st::Writer pendingOut(st::Endian::Little);Archive pendingWriter(pendingOut);InteractionCheckpointCodec pendingEncoder(vm,pendingWriter,10);pendingEncoder.route(pendingRoute,nullptr);
 auto pendingBytes=pendingOut.ToArray();st::Reader pendingIn(pendingBytes);Archive pendingReader(pendingIn);InteractionCheckpointCodec pendingDecoder(vm,pendingReader,10);VMRoutingFrame pendingRestored;pendingDecoder.route(pendingRestored,nullptr);
 check(pendingRestored.TS1PendingFootprintKnown && pendingRestored.TS1PendingFootprint==0x1234 && !pendingIn.has_more(),"v10 retains pending route request independent of live person data");
 VMRoutingFrame legacy;read(write(pendingRoute),legacy);check(!legacy.TS1PendingFootprintKnown && legacy.TS1PendingFootprint==0,"legacy route does not infer a pending mask");
 auto configureRelativeSlot=[](VMRoutingFrame& frame,SLOTRoutingPolicy policy){
  frame.OwnedSlot=std::make_unique<SLOTItem>();auto& slot=*frame.OwnedSlot;
  slot.Type=3;slot.Offset=st::Vector3();slot.Standing=1;slot.Sitting=0;slot.Ground=0;
  slot.Rsflags=SLOTFlags::NORTH;slot.SnapTargetSlot=-1;slot.MinProximity=16;
  slot.MaxProximity=16;slot.OptimalProximity=16;slot.Gradient=3.0f/16.0f;
  slot.Facing=SLOTFacing::FaceTowardsObject;slot.Resolution=16;slot.Height=0;
  slot.RoutingPolicy=policy;frame.Slot=&slot;
 };
 VMRoutingFrame generatedRoute;generatedRoute.Target=&live;
 configureRelativeSlot(generatedRoute,SLOTRoutingPolicy::TS1RelativePosition);
 const auto sourceRouteBytes=writeRouteVersion(generatedRoute,15);VMRoutingFrame sourceRouteRestored;
 check(readRouteVersion(sourceRouteBytes,sourceRouteRestored,15)&&sourceRouteRestored.TS1SourceLocomotion,
       "ODHI15 retains the route-owned source locomotion policy");
 const auto generatedRouteBytes=writeRouteVersion(generatedRoute,13);
 VMRoutingFrame generatedRouteRestored;
 check(readRouteVersion(generatedRouteBytes,generatedRouteRestored,13)&&generatedRouteRestored.Slot&&
       generatedRouteRestored.Slot->RoutingPolicy==SLOTRoutingPolicy::TS1RelativePosition&&
       generatedRouteRestored.Slot->Rsflags==SLOTFlags::NORTH&&
       generatedRouteRestored.Slot->Gradient==3.0f/16.0f&&!generatedRouteRestored.TS1SourceLocomotion,
       "ODHI13 route codec roundtrips generated relative-position slot provenance");
 {
  const bool previousTS1=vm.TS1;
  vm.TS1=true;
  VMRoutingFrame turning;
  turning.Target=&live;
  turning.State=VMRoutingFrameState::BEGIN_TURN;
  turning.TS1OriginalGraphRouting=true;
  turning.TS1SharedModelRouting=true;
  configureRelativeSlot(turning,SLOTRoutingPolicy::Authored);
  const auto clean=writeRouteVersion(turning,32);
  turning.InvalidateTS1LiveRoute();
  VMRoutingFrame refreshed;
  const auto version=VMTS1InteractionCheckpoint::LiveRouteRefreshVersion;
  check(readRouteVersion(writeRouteVersion(turning,version),refreshed,version) &&
        refreshed.TS1LiveReplanPending() && refreshed.State==turning.State && refreshed.Target==&live,
        "current continuation retains a pending live route refresh during a turn");
  rejects([&]{writeRouteVersion(turning,32);},
          "an older continuation cannot silently discard a pending live route refresh");
  check(readRouteVersion(clean,refreshed,32) && !refreshed.TS1LiveReplanPending(),
        "an older continuation restores the route with no pending live refresh");
  vm.TS1=previousTS1;
 }
 // The policy byte follows the serialized SLOTItem; an empty route then ends
 // with hasWalk, hasChoices, hasGoal and the 32-bit blocker count.
 check(generatedRouteBytes.size()>=8,"ODHI13 route contains the expected policy suffix");
 auto malformedPolicy=generatedRouteBytes;const auto policyOffset=malformedPolicy.size()-8;
 check(malformedPolicy[policyOffset]==uint8_t(SLOTRoutingPolicy::TS1RelativePosition),
       "ODHI13 emits the generated routing policy byte");
 malformedPolicy[policyOffset]=0xff;
 rejects([&]{VMRoutingFrame invalid;readRouteVersion(malformedPolicy,invalid,13);},
         "ODHI13 reader rejects an unknown generated-slot policy");
 VMRoutingFrame legacyRelativeShape;legacyRelativeShape.Target=&live;
 configureRelativeSlot(legacyRelativeShape,SLOTRoutingPolicy::Authored);
 const auto legacyRelativeBytes=writeRouteVersion(legacyRelativeShape,12);
 VMRoutingFrame legacyRelativeRestored;
 check(readRouteVersion(legacyRelativeBytes,legacyRelativeRestored,12)&&legacyRelativeRestored.Slot&&
       legacyRelativeRestored.Slot->RoutingPolicy==SLOTRoutingPolicy::Authored&&
       legacyRelativeRestored.Slot->Rsflags==SLOTFlags::NORTH,
       "ODHI12 legacy route defaults generated-shaped SLOTItem to Authored without inference");
 configureRelativeSlot(legacyRelativeShape,SLOTRoutingPolicy::TS1RelativePosition);
 rejects([&]{writeRouteVersion(legacyRelativeShape,12);},
         "ODHI12 writer rejects generated route-slot provenance");
 VMRoutingFrame normal;normal.Target=&live;normal.State=VMRoutingFrameState::INITIAL;auto liveBytes=write(normal);VMRoutingFrame liveRestored;read(liveBytes,liveRestored);check(liveRestored.Target==&live&&write(liveRestored)==liveBytes,"live route retains exact identity and bytes");
 normal.Target=&dead;dead.Dead=false;rejects([&]{write(normal);},"nondead replaced target remains rejected");dead.Dead=true;
 normal.Target=&live;live.GhostImage=true;rejects([&]{write(normal);},"ghost route target remains rejected");live.GhostImage=false;
 dead.GhostImage=true;normal.Target=&dead;rejects([&]{write(normal);},"dead ghost target is not normalized");dead.GhostImage=false;
 route.Velocity=9;rejects([&]{write(route);},"dead route cannot mask invalid routing scalar");route.Velocity=3;
 route.ParentRoute=&parent;rejects([&]{write(route);},"dead route cannot mask invalid parent chain");route.ParentRoute=nullptr;
 auto essential=[&](VMEntity* e,const char* use){st::Writer output(st::Endian::Little);Archive archive(output);InteractionCheckpointCodec codec(vm,archive,6);codec.reference(e,use);};
 for(auto use:{"frame caller","frame callee","action target","callback target","route chair","route blocker"})rejects([&]{essential(&dead,use);},(std::string("essential reference rejects deleted: ")+use).c_str());
 // A route's collision cache may outlive a departing NPC. Expired cache
 // entries are distinct from the essential targets validated above.
 Entities::VMMultitileGroup avatarGroup;avatarGroup.Name="blocker fixture";
 VMAvatar departed(&object),standing(&object),other(&object);
 departed.MultitileGroup=standing.MultitileGroup=other.MultitileGroup=&avatarGroup;
 departed.ObjectID=31;departed.Dead=true;standing.ObjectID=32;other.ObjectID=31;
 vm.ObjectsById[32]=&standing;vm.ObjectsById[31]=&other;
 VMRoutingFrame cached;cached.Target=&live;cached.State=VMRoutingFrameState::INITIAL;
 cached.AvatarsToConsider.insert(&departed);cached.AvatarsToConsider.insert(&standing);
 auto cachedBytes=write(cached);VMRoutingFrame cachedRestored;read(cachedBytes,cachedRestored);
 check(cachedRestored.Target==&live&&cachedRestored.State==cached.State&&cachedRestored.AvatarsToConsider.size()==1&&cachedRestored.AvatarsToConsider.count(&standing),"departed blocker omitted while live route and blocker survive");
 check(cached.AvatarsToConsider.size()==2&&cached.AvatarsToConsider.count(&departed),"capture leaves running collision cache untouched");
 check(!cachedRestored.AvatarsToConsider.count(&other)&&write(cachedRestored)==cachedBytes,"departed blocker never rebinds reused object ID and recapture is stable");
 departed.GhostImage=true;rejects([&]{write(cached);},"dead ghost blocker remains rejected");departed.GhostImage=false;
 departed.Dead=false;rejects([&]{write(cached);},"nondead replaced blocker remains rejected");departed.Dead=true;
 auto departedId=departed.ObjectID;departed.ObjectID=0;rejects([&]{write(cached);},"invalid deleted blocker identity remains rejected");departed.ObjectID=departedId;
 cached.AvatarsToConsider.insert(nullptr);rejects([&]{write(cached);},"null blocker rejected before sorting collision cache");cached.AvatarsToConsider.erase(nullptr);
 vm.ObjectsById.erase(31);vm.ObjectsById.erase(32);
 vm.ObjectsById.erase(8);rejects([&]{VMRoutingFrame r;read(liveBytes,r);},"reader rejects missing route identity");vm.ObjectsById[8]=&live;
 auto originalGuid=definition.GUID;definition.GUID++;rejects([&]{VMRoutingFrame r;read(liveBytes,r);},"reader rejects changed route GUID");definition.GUID=originalGuid;
 live.Dead=true;rejects([&]{VMRoutingFrame r;read(liveBytes,r);},"reader rejects dead route identity");live.Dead=false;
 live.GhostImage=true;rejects([&]{VMRoutingFrame r;read(liveBytes,r);},"reader rejects ghost route identity");live.GhostImage=false;
 // VMThread's held-result consumer returns the route false edge without calling
 // Tick, touching an avatar, changing stats, or executing route-failure feedback.
 VMThread thread(&context,&live,16);auto frame=std::make_shared<VMRoutingFrame>();read(bytes,*frame);frame->Thread=&thread;thread.Stack.push_back(frame);thread.NextInstruction();
 check(thread.Stack.empty()&&thread.LastStackExitCode==VMPrimitiveExitCode::RETURN_FALSE,"real VMThread consumer unwinds canonical failed route");
 VMRoutine mainRoutine;mainRoutine.Instructions.resize(3);mainRoutine.Instructions[0].TruePointer=1;mainRoutine.Instructions[0].FalsePointer=2;
 auto mainFrame=std::make_shared<VMStackFrame>();mainFrame->Thread=&thread;mainFrame->Routine=&mainRoutine;mainFrame->Caller=mainFrame->Callee=&live;mainFrame->Args={42};mainFrame->Locals={123};
 auto pending=std::make_shared<VMQueuedAction>();pending->Callee=&live;pending->UID=44;thread.Queue.push_back(pending);thread.TempRegisters[2]=73;thread.Stack.push_back(mainFrame);read(bytes,*frame);thread.Stack.push_back(frame);thread.NextInstruction();
 check(thread.Stack.size()==1&&thread.Stack[0]==mainFrame&&mainFrame->InstructionPointer==2&&mainFrame->Args==std::vector<int16_t>{42}&&mainFrame->Locals==std::vector<int16_t>{123},"real VMThread preserves Main and takes authored false edge");
 check(thread.Queue.size()==1&&thread.Queue[0]==pending&&thread.TempRegisters[2]==73&&thread.ActiveQueueBlock==-1,"failed route leaves pending work and thread registers intact");

 // A person sees completion of the last route even when it returns failure.
 using PersonData = Model::VMPersonDataVariable;
 VMThread avatarThread(&context,&standing,16);
 auto consumeHeldRoute = [&](VMPrimitiveExitCode result) {
  auto routeFrame = std::make_shared<VMRoutingFrame>();
  read(bytes,*routeFrame);
  routeFrame->Thread = &avatarThread;
  routeFrame->Caller = &standing;
  routeFrame->HeldResult = static_cast<int8_t>(result);
  avatarThread.Stack.push_back(routeFrame);
  avatarThread.NextInstruction();
  check(avatarThread.Stack.empty() && avatarThread.LastStackExitCode == result,
        "publishing route completion preserves the authored return code");
 };
 standing.SetPersonData(PersonData::RoutingComplete,0);
 standing.SetPersonData(PersonData::MultipleRoutes,1);
 consumeHeldRoute(VMPrimitiveExitCode::RETURN_TRUE);
 check(standing.GetPersonData(PersonData::RoutingComplete)==0,"multiple-route mode suppresses the completion signal");
 standing.SetPersonData(PersonData::MultipleRoutes,0);
 avatarThread.TS1RouteDefaultsCount = 1;
 consumeHeldRoute(VMPrimitiveExitCode::RETURN_TRUE);
 check(standing.GetPersonData(PersonData::RoutingComplete)==0,"a remaining saved route suppresses the completion signal");
 avatarThread.TS1RouteDefaultsCount = 0;
 consumeHeldRoute(VMPrimitiveExitCode::RETURN_FALSE);
 check(standing.GetPersonData(PersonData::RoutingComplete)==1,"last failed route publishes the completion signal");
 // A fresh rejected nearby route takes its authored branch immediately.
 // An occupied exact position can also take its fallback immediately.
 // Other exact-position rejections and common-successor loops still yield.
 using RouteFailure = Model::Routing::VMRouteFailCode;
 const auto rejectRelativeRoute = [&](Primitives::VMGotoRelativeLocation location,
                                      uint8_t trueBranch, bool expectsYield,
                                      RouteFailure failure = RouteFailure::NoValidGoals) {
  Primitives::VMGotoRelativePositionOperand operand;
  operand.Location = location;
  operand.Direction = Primitives::VMGotoRelativeDirection::Facing;
  operand.NoFailureTrees(true);
  auto routeFrame = std::make_shared<VMRoutingFrame>();
  routeFrame->Caller = &standing;
  routeFrame->Thread = &avatarThread;
  routeFrame->OwnedSlot = std::make_unique<SLOTItem>(Primitives::VMGotoRelativePosition::CreateSlot(operand));
  routeFrame->Slot = routeFrame->OwnedSlot.get();
  routeFrame->State = VMRoutingFrameState::FAILED;
  routeFrame->PushTick = context.Clock->Ticks;
  auto caller = std::make_shared<VMStackFrame>();
  caller->Caller = caller->Callee = &standing;
  caller->Thread = &avatarThread;
  mainRoutine.Instructions[0].Opcode = 27;
  mainRoutine.Instructions[0].TruePointer = trueBranch;
  caller->Routine = &mainRoutine;
  standing.SetPersonData(PersonData::RouteResult, static_cast<int16_t>(failure));
  avatarThread.Stack = {caller, routeFrame};
  avatarThread.NextInstruction();
  if (expectsYield) {
   check(avatarThread.Stack.size() == 2 && caller->InstructionPointer == 0 &&
         routeFrame->HeldResult == int(VMPrimitiveExitCode::RETURN_FALSE),
         "legacy retry route retains the initial yield");
   avatarThread.NextInstruction();
  }
  check(avatarThread.Stack.size() == 1 && caller->InstructionPointer == 2 &&
        avatarThread.LastStackExitCode == VMPrimitiveExitCode::RETURN_FALSE,
        "relative-position rejection takes the authored false branch");
 };

 rejectRelativeRoute(Primitives::VMGotoRelativeLocation::AnywhereNear, 1, false);
 rejectRelativeRoute(Primitives::VMGotoRelativeLocation::AnywhereNear, 2, true);
 rejectRelativeRoute(Primitives::VMGotoRelativeLocation::Behind, 1, false, RouteFailure::Success);
 rejectRelativeRoute(Primitives::VMGotoRelativeLocation::Behind, 2, true, RouteFailure::Success);
 rejectRelativeRoute(Primitives::VMGotoRelativeLocation::OnTopOf, 1, true);
 rejectRelativeRoute(Primitives::VMGotoRelativeLocation::OnTopOf, 1, false, RouteFailure::DestTileOccupiedPerson);
 rejectRelativeRoute(Primitives::VMGotoRelativeLocation::OnTopOf, 2, true, RouteFailure::DestTileOccupiedPerson);
 portalPreviewContract();
 seatedRouteReopenContract();
 passageCallbackReopenContract();
 passageAnimationLookupContract();
 moveAsideContinuationContract();
 legacyPhysicalSlotPrefixContract();
 reachContinuationPolicyContract();
 sourceAnimationPersistenceContract();
 sourceRouteCodecContract();
 classicContract();
 dialogContract();
 footprintConsumerContract();
 printf("route checkpoint contract: %d cases passed\n",cases);return 0;
}catch(const std::exception& e){fprintf(stderr,"FAIL %s\n",e.what());return 1;}}
