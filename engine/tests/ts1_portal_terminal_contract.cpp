// SPDX-License-Identifier: MPL-2.0
// Source no-stop terminal branch through real Avatar/Route consumers.
// Synthetic resources/placement responses do not establish DVD scene parity.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#define private public
#include "simantics/engine/VMRoutingFrame.h"
#undef private
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/primitives/VMLookTowards.h"
#include "simantics/engine/VMThread.h"
#include "simantics/model/Routing/VMRouteFailCode.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "content/ContentManager.h"
#include <iostream>
using namespace FSO::SimAntics;
using namespace FSO::SimAntics::Engine;
using namespace FSO::SimAntics::Model;
using namespace FSO::SimAntics::Engine::Routing;
namespace IFF=FSO::Files::Formats::IFF;
using Pos=FSO::LotView::Model::LotTilePos;
namespace {
int checks=0;
void Check(bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);}
bool Near(float a,float b){return std::abs(a-b)<.00002f;}
struct Probe:VMAvatar{
 using VMAvatar::VMAvatar;
 bool Reject=false;int Publications=0;Pos Proposed;
 VMEntity* Blocker=nullptr;
 VMPlacementResult SetPosition(const Pos& p,DirectionT,VMContext*)override{
  ++Publications;Proposed=p;
  if(Reject)return VMPlacementResult(VMPlacementError::CantIntersectOtherObjects,Blocker);
  Position(p);return VMPlacementResult(VMPlacementError::Success);
 }
};
struct Fixture{
 VMContext Context{nullptr};VM Machine{&Context,nullptr};IFF::IffFile Iff;
 FSO::Content::GameObjectResource Resource{&Iff,nullptr,nullptr,"terminal-contract",true};
 IFF::Chunks::OBJD Def;FSO::Content::GameObject Object;
 std::unique_ptr<Probe> Actor;std::unique_ptr<VMGameObject> BodyTarget;
 VMRoutine BodyRoutine;std::shared_ptr<VMStackFrame> BodyFrame;
 std::shared_ptr<VMRoutingFrame> Route;
 std::shared_ptr<VMAnimationState> Foreground;FSO::Vitaboy::Animation* Walk=nullptr;
 Fixture(){
  Machine.TS1=true;Def.GUID=0xf0620001;Object.GUID=Def.GUID;Object.OBJ=&Def;Object.Resource=&Resource;
  Context.Architecture(std::make_unique<VMArchitecture>(8,8,nullptr,&Context));
  Context.Architecture()->Rooms[0].Map.assign(64,0);Context.RoomInfo.resize(1);
  for(auto& heads:Context.SpatialTileHeads)heads.assign(64,0);
  Actor=std::make_unique<Probe>(&Object);Actor->Thread=std::make_unique<VMThread>(&Context,Actor.get(),16);
  Actor->Position(Pos(24,24,1));Actor->RadianDirection(1.1f);Machine.AddEntity(Actor.get());
  Context.TS1CommitPhysicalPlacement(Actor.get(),Context.TS1PhysicalRequest(Actor.get(),nullptr,-1));
  Actor->SetPersonData(VMPersonDataVariable::Posture,0);Actor->SetPersonData(VMPersonDataVariable::Gender,0);
  // A real person template supplies floor/terrain placement permissions.
  // This isolated resource must establish them before the real ready poll.
  Actor->SetValue(VMStackObjectVariable::PlacementFlags,
   int(VMPlacementFlags::OnTerrain)|int(VMPlacementFlags::OnFloor));
  for(int i=0;i<32;++i){
   const auto name="fixture-terminal-"+std::to_string(i);Actor->WalkAnimations[i]=Actor->SwimAnimations[i]=name;
   auto* a=FSO::Content::Content::Get()->AvatarAnimations->Get(name+".anim");
   Check(a!=nullptr,"fixture numeric animation resource unavailable");
   a->Duration=1000;a->Distance=3;a->Motions.resize(1);a->Motions[0].FrameCount=30;
  }
  Walk=FSO::Content::Content::Get()->AvatarAnimations->Get(Actor->WalkAnimations[20]+".anim");
  Foreground=std::make_shared<VMAnimationState>(Walk,false);Actor->StartTS1Animation(Foreground,1.4f);
  Foreground->Loop=true;Foreground->TS1Phase=.25f;Actor->Animations={Foreground};
  auto& c=Actor->TS1AnimationController;c.MotionCode=20;c.Moving=c.StepLatched=1;
  Actor->SetValue(VMStackObjectVariable::RoutePrefference,1);
  Route=std::make_shared<VMRoutingFrame>();Route->Thread=Actor->Thread.get();Route->Caller=Route->Callee=Actor.get();Route->CodeOwner=&Object;
  Route->State=VMRoutingFrameState::WALKING;Route->WalkTo=std::make_shared<std::list<st::Point>>();
  Route->CurRoute=std::make_shared<VMFindLocationResult>();Route->CurRoute->Position=Pos(26,24,1);
  Route->CurRoute->FaceAnywhere=false;Route->CurRoute->RadianDirection=-1.f;
  Route->CurrentWaypoint=Route->CurRoute->Position;Route->PreviousPosition=Pos(16,24,1);
  Actor->Thread->Stack.push_back(Route);
  Check(Actor->StartTS1MotionRequest(Route.get(),TS1MotionKind::Route,{{16,24},{26,24},{26,8}})!=0,"fixture real route request rejected");
  Actor->TS1MotionRate=1.4f;Actor->SetTS1MotionModelState(9);
  c.MotionStepKnown=true;c.MotionStepX=.3f;c.MotionStepY=.4f;
 }
 ~Fixture(){
  if(BodyTarget&&Machine.GetObjectById(BodyTarget->ObjectID)==BodyTarget.get())Machine.RemoveEntity(BodyTarget.get());
  if(Machine.GetObjectById(Actor->ObjectID)==Actor.get())Machine.RemoveEntity(Actor.get());
 }
 VMPrimitiveExitCode Body(){
  using namespace FSO::SimAntics::Primitives;
  if(!BodyFrame){
   Actor->DetachTS1MotionRequest(Actor->TS1ModelMotion.Token);Actor->Thread->Stack.clear();
   BodyTarget=std::make_unique<VMGameObject>(&Object,nullptr);BodyTarget->Position(Pos(26,24,1));
   Machine.AddEntity(BodyTarget.get());BodyTarget->SetValue(VMStackObjectVariable::Flags,16);
   Context.TS1CommitPhysicalPlacement(BodyTarget.get(),Context.TS1PhysicalRequest(BodyTarget.get(),nullptr,-1));
   BodyRoutine.ID=4096;BodyRoutine.Instructions.resize(1);BodyRoutine.Instructions[0].Opcode=22;
   BodyFrame=std::make_shared<VMStackFrame>();BodyFrame->Thread=Actor->Thread.get();
   BodyFrame->Caller=BodyFrame->Callee=Actor.get();BodyFrame->StackObject=BodyTarget.get();
   BodyFrame->CodeOwner=&Object;BodyFrame->Routine=&BodyRoutine;Actor->Thread->Stack.push_back(BodyFrame);
  }
  VMLookTowards primitive;VMLookTowardsOperand operand;operand.Mode=static_cast<VMLookTowardsMode>(2);
  return primitive.Execute(BodyFrame.get(),&operand);
 }
 void Step(){Actor->UpdateTS1ModelMotion();++Context.Clock->Ticks;}
};
void Admission(){
 for(int alternate:{0,1})for(int direct:{0,1})for(int latched:{0,1}){
  Fixture f;auto& a=*f.Actor;auto& c=a.TS1AnimationController;auto& m=a.TS1ModelMotion;
  a.SetValue(VMStackObjectVariable::RoutePrefference,alternate);
  a.SetPersonData(static_cast<VMPersonDataVariable>(64),direct);c.StepLatched=latched;
  const auto physical=a.Position();const auto heading=a.RadianDirection();
  const int result=a.PrepareTS1NoStopTerminal(26,24,-1);
  Check(result==(!alternate?0:direct?(latched?3:2):1),"OD9/PD64/step-latch source branch selection differs");
  Check(a.Position()==physical&&Near(a.TS1MotionX,24)&&Near(a.TS1MotionY,24),"terminal preparation must not snap current or physical pose to goal");
  if(!alternate){
   Check(m.Status==1&&m.ModelState==9&&a.CurrentAnimationState()==f.Foreground.get(),"OD9zero must leave admission and foreground to ordinary terminal consumer");
   continue;
  }
  if(!direct){
   Check(a.CurrentAnimationState()==f.Foreground.get()&&c.MotionCode==20&&f.Foreground->TS1Phase==.25f&&Near(a.RadianDirection(),heading),"no-stop preparation must preserve foreground/code/phase/heading");
   Check(m.StopDeadline==0&&c.StopLatched==1,"no-stop branch must not create common deadline");
  }else if(latched){
   Check(c.ModelState==7&&a.CurrentAnimationState()->PlayingBackwards&&a.CurrentAnimationState()->TS1Phase==1,
    "swim/direct latched branch must use reverse source19 state7");
   Check(m.Outcome==1,"portal reverse transition must retain its source continuation outcome1");
  }
 }
 Fixture ordinary;ordinary.Actor->SetValue(VMStackObjectVariable::RoutePrefference,0);
 Check(ordinary.Actor->PrepareTS1NoStopTerminal(26,24,-1)==0,"ordinary route must not enter no-stop branch");
 Fixture unknown;unknown.Actor->TS1AnimationController.MotionStepKnown=false;
 Check(unknown.Actor->PrepareTS1NoStopTerminal(26,24,-1)==0&&!unknown.Actor->TS1AnimationController.MotionStepKnown,
  "old continuation must not invent analytical motion history");
 Check(unknown.Actor->StartTS1MotionRequest(unknown.Route.get(),TS1MotionKind::Route,{{24,24},{26,24},{26,8}})!=0
  &&!unknown.Actor->TS1AnimationController.MotionStepKnown,"new request must not invent missing old analytical history");
 for (bool original : {true, false}) {
  Fixture fresh;
  auto& controller=fresh.Actor->TS1AnimationController;
  controller.OriginalLifecycle=original;
  controller.OriginalLocomotion=original;
  controller.MotionStepKnown=false;
  fresh.Route->CurRoute->Position=Pos(72,24,1);fresh.Route->CurrentWaypoint=Pos(72,24,1);
  fresh.Step();
  Check(fresh.Actor->Publications==1&&controller.MotionStepKnown,
   "an actual movement through the doorway must initialize previously unknown analytical history");
 }
 Fixture legacySwim;
 legacySwim.Actor->TS1AnimationController.OriginalLifecycle=false;
 legacySwim.Actor->TS1AnimationController.OriginalLocomotion=false;
 legacySwim.Actor->SetPersonData(VMPersonDataVariable::IsSwimming,1);
 Check(legacySwim.Actor->PrepareTS1NoStopTerminal(26,24,-1)==0,
  "legacy dry movement history cannot admit the original reverse swimming transition");
 Fixture noForeground;noForeground.Actor->ClearTS1MotionAnimation();
 Check(noForeground.Actor->PrepareTS1NoStopTerminal(26,24,-1)==2&&noForeground.Actor->TS1ModelMotion.Status==2,
  "foreground-less portal must become ready at current pose without fake extra step");
}
void ThresholdAdmission(){
 for(int style:{0,1})for(bool inside:{false,true}){
  Fixture f;auto& a=*f.Actor;auto& m=a.TS1ModelMotion;
  a.SetValue(VMStackObjectVariable::WalkStyle,style);
  const float threshold=style?4.5f:3.f;
  // Use the model fraction to exercise exact source boundary with an integer goal.
  const int goal=style?29:27;
  a.TS1MotionX=float(goal)-threshold+(inside?.0001f:0.f);
  f.Route->CurRoute->Position=Pos(goal,24,1);f.Route->CurrentWaypoint=Pos(goal,24,1);
  f.Step();
  Check(inside?m.Status==2:m.Status==1,
   "source portal admission must stay moving at1.5*style threshold equality, finishing only inside it");
  Check(inside?a.TS1AnimationController.StopLatched==1:a.TS1AnimationController.StopLatched==0,
   "unadmitted portal distance must not manufacture terminal stop history");
 }
}
void RealConsumer(bool original){
 Fixture f;auto& a=*f.Actor;auto& c=a.TS1AnimationController;auto& m=a.TS1ModelMotion;
 c.OriginalLifecycle=original;
 c.OriginalLocomotion=original;
 const auto token=m.Token;const auto phase=f.Foreground->TS1Phase;const auto heading=a.RadianDirection();
 f.Step();
 Check(a.Publications==1&&a.Proposed.y==24,"real route no-stop must use normal placement and segment constraint");
 Check(Near(a.TS1MotionX,24.56448f)&&Near(a.TS1MotionY,24.75264f),"proposal must follow retained analytical direction with resource magnitude, not final anchor");
 Check(c.MotionStepKnown&&Near(c.MotionStepX,.56448f)&&Near(c.MotionStepY,.75264f),"accepted ordinary proposal must refresh analytical delta independent of rounded physical movement");
 Check(m.Status==2&&m.ModelState==3&&m.Outcome==1&&m.Token==token&&m.StopDeadline==0,"same-model-update terminal must publish ready without retiring owner or creating stop deadline");
 Check(a.CurrentAnimationState()==f.Foreground.get()&&c.MotionCode==20&&f.Foreground->TS1Phase==phase&&Near(a.RadianDirection(),heading),
  "real portal terminal must preserve foreground phase and current heading instead of final facing");
 const int before=a.Publications;const auto constrained=a.Position();
 Check(a.PollTS1MotionRequest(token)==1&&a.Publications==before+1&&a.Position()==constrained,"ready request must validate/publish through actual script poll");
 Check(a.StopTS1MotionRequest(token),"ready portal request must stop through normal poll lifecycle");a.DetachTS1MotionRequest(token);
 Check(c.MotionCode==20&&c.StopLatched==1&&c.MotionStepKnown&&Near(c.MotionStepX,.56448f),"stop/detach must retain independent model/channel direction history");
 Check(a.StartTS1MotionRequest(f.Route.get(),TS1MotionKind::Route,{{24,24},{28,24},{28,8}})!=0&&c.MotionStepKnown&&Near(c.MotionStepY,.75264f),
  "next request must inherit known source direction rather than rounded pointer/Velocity reconstruction");
}
void FinalSegmentKeepsItsGait(){
 Fixture f;auto& a=*f.Actor;auto& route=*f.Route;
 a.TS1AnimationController.OriginalLifecycle=true;
 a.TS1AnimationController.OriginalLocomotion=true;
 a.SetValue(VMStackObjectVariable::WalkStyle,1);
 a.SetTS1MotionModelState(3);
 f.Foreground->TS1ScriptInterruptible=0;
 Check(route.TS1MotionModelState()==3&&route.TS1GaitModelState()==9,
  "a protected foreground should preserve stationary entry before admitting the walking gait");
 route.StartWalkAnimation();
 Check(a.TS1ModelMotion.ModelState==9&&a.CurrentAnimationState()->Anim==f.Walk,
  "direct movement should use the walking asset despite the stored running preference");
 a.CurrentAnimationState()->TS1ScriptInterruptible=-1;
 Check(route.TS1GaitModelState()==9,"the final segment must retain the selected walking gait");
 route.WalkTo->push_back({40,24});
 Check(route.TS1GaitModelState()==10,"an intermediate segment permits the running preference");
}
void ClassicTerminalGait() {
 Fixture f;
 auto& route = *f.Route;
 auto& avatar = *f.Actor;
 avatar.TS1AnimationController.OriginalLifecycle = false;
 avatar.TS1AnimationController.OriginalLocomotion = false;
 avatar.SetValue(VMStackObjectVariable::WalkStyle, 1);
 route.State = VMRoutingFrameState::TURN_ONLY;
 Check(route.TS1MotionModelState() == 10,
  "a classic restored terminal anchor reports its run gait until the turn starts");
 route.State = VMRoutingFrameState::END_TURN;
 Check(route.TS1MotionModelState() == 4, "the active turn reports the turning model");
}
void ClassicRelativeRouteHeading() {
 Fixture f;
 auto& route = *f.Route;
 auto& avatar = *f.Actor;
 auto& controller = avatar.TS1AnimationController;
 controller.OriginalLifecycle = controller.OriginalLocomotion = false;
 controller.MotionStepKnown = false;
 const float octant = float(M_PI / 4);
 avatar.RadianDirection(5.0748f * octant);
 FSO::Files::Formats::IFF::Chunks::SLOTItem slot;
 slot.RoutingPolicy = FSO::Files::Formats::IFF::Chunks::SLOTRoutingPolicy::TS1RelativePosition;
 slot.Facing = FSO::Files::Formats::IFF::Chunks::SLOTFacing::FaceAnywhere;
 route.Slot = &slot;
 route.State = VMRoutingFrameState::TURN_ONLY;
 route.CurRoute->Position = avatar.Position();
 route.CurrentWaypoint = avatar.Position();
 Check(route.StartTS1RouteMotion(avatar), "a relative route claims the model at the current tile");
 Check(Near(avatar.RadianDirection(), 5 * octant) &&
  Near(avatar.TS1ModelMotion.TargetHeading, 5 * octant) && !controller.MotionStepKnown,
  "model begins from the committed direction without fabricating a movement step");
}
void FullPathReadyPoll(){
 Fixture f;auto& a=*f.Actor;auto& m=a.TS1ModelMotion;
 m.Path={{24,24},{40,24},{40,40},{40,56}};m.PathCursor=1;m.Status=2;
 a.TS1MotionX=30.3f;a.TS1MotionY=24.1f;
 Check(a.PollTS1MotionRequest(m.Token)==1&&a.Proposed==Pos(30,24,1),
  "ready poll must round model pose then constrain over all physical segments, excluding orientation tangent");
 Check(Near(a.TS1MotionX,30.3f)&&Near(a.TS1MotionY,24.1f),
  "script physical publication must not overwrite independent fractional model pose");

 VMGameObject obstacle(&f.Object,nullptr);
 a.Reject=true;a.Blocker=&obstacle;a.TS1MotionX=35.2f;
 const auto accepted=a.Position();
 VMPlacementResult rejected(VMPlacementError::Success);
 Check(a.PollTS1MotionRequest(m.Token,&rejected)==0&&
  rejected.Status==VMPlacementError::CantIntersectOtherObjects&&rejected.Object==&obstacle,
  "ready poll must report the actual endpoint placement refusal to its owning route");
 Check(a.Position()==accepted&&m.Status==2&&a.OwnsTS1MotionRequest(f.Route.get()),
  "the reporting seam must leave the rejected placement unpublished and preserve the owning request");
}
void BeginPublishedHeading(){
 for(bool known:{false,true})for(int diagonal:{0,1}){
  Fixture f;auto& a=*f.Actor;auto& c=a.TS1AnimationController;
  const float incoming=diagonal?2.f:1.1f;
  const float published=diagonal?float(3*M_PI/4):float(M_PI/4);
  a.RadianDirection(incoming);a.TS1MotionX=37.5f;a.TS1MotionY=44.25f;
  c.Moving=c.StopLatched=1;c.MotionStepKnown=known;c.MotionStepX=.125f;c.MotionStepY=-.25f;
  f.Foreground->TS1Phase=.37f;
  const auto token=a.TS1ModelMotion.Token;
  Check(a.StartTS1MotionRequest(f.Route.get(),TS1MotionKind::Route,{{24,24},{40,24},{40,40},{40,56}})!=0
   &&a.TS1ModelMotion.Token!=token,"new full-path request must obtain its own owner token");
  Check(Near(a.RadianDirection(),known?published:incoming)
   &&Near(a.TS1ModelMotion.TargetHeading,known?published:incoming),
   "source Begin must rebase fractional heading from published eight-way physical direction, preserving unknown older adapter");
  Check(Near(a.TS1MotionX,24)&&Near(a.TS1MotionY,24)&&a.Position()==Pos(24,24,1),
   "Begin must copy committed physical position rather than retain prior fractional model pose");
  Check(c.Moving==1&&c.StopLatched==1&&c.MotionStepKnown==known
   &&c.MotionStepX==.125f&&c.MotionStepY==-.25f&&c.MotionCode==20
   &&a.CurrentAnimationState()==f.Foreground.get()&&f.Foreground->TS1Phase==.37f,
   "Begin must preserve independent moving/stop/analytical/channel history while rebasing pose");
  const auto& path=a.TS1ModelMotion.Path;
  Check(path.size()==4&&path[0].X==24&&path[1].X==40&&path[2].Y==40&&path[3].Y==56,
   "full-path Begin must preserve physical segment sequence and separate orientation point");
 }
}
void SharedBodyConsumer(){
 Fixture f;auto& a=*f.Actor;auto& c=a.TS1AnimationController;
 Check(f.Body()==VMPrimitiveExitCode::CONTINUE_NEXT_TICK&&a.TS1ModelMotion.Kind==TS1MotionKind::Body,
  "real look-towards producer must preserve OD9 and establish a body motion owner");
 const float heading=a.RadianDirection();const auto phase=f.Foreground->TS1Phase;
 f.Step();
 Check(a.TS1ModelMotion.Status==2&&a.TS1ModelMotion.Outcome==1&&Near(a.TS1MotionX,24.56448f)&&Near(a.TS1MotionY,24.75264f),
  "shared body FSM must execute no-stop analytical proposal, not snap its duplicate self anchor");
 Check(a.CurrentAnimationState()==f.Foreground.get()&&f.Foreground->TS1Phase==phase&&c.MotionCode==20&&Near(a.RadianDirection(),heading),
  "body alternate route must retain current heading/channel rather than final object-facing turn");
 Check(f.Body()==VMPrimitiveExitCode::GOTO_TRUE&&a.Position()==Pos(24,24,1)&&a.TS1ModelMotion.Kind==TS1MotionKind::None,
  "real primitive continuation must poll/publish constrained duplicate physical self segment and retire owner");
 Fixture unknown;unknown.Actor->TS1AnimationController.MotionStepKnown=false;unknown.Body();unknown.Step();
 Check(!unknown.Actor->TS1AnimationController.MotionStepKnown&&unknown.Actor->CurrentAnimationState()!=unknown.Foreground.get(),
  "older body continuation must retain explicit legacy fallback until analytical history exists");
 Fixture normal;normal.Actor->SetValue(VMStackObjectVariable::RoutePrefference,0);
 normal.Foreground->TS1ScriptInterruptible=1;normal.Body();normal.Step();
 Check(normal.Actor->TS1ModelMotion.StopDeadline!=0&&normal.Actor->TS1ModelMotion.Status!=2,
  "ordinary body-facing path must retain its existing queued final stop window");
 Fixture blocked;blocked.Body();blocked.Actor->Reject=true;blocked.Step();
 Check(blocked.Actor->TS1ModelMotion.Status==3&&blocked.Actor->TS1ModelMotion.Outcome==3
  &&blocked.Actor->TS1ModelMotion.PendingCollisionStatus==-1&&blocked.Actor->Position()==Pos(24,24,1)
  &&Near(blocked.Actor->TS1MotionX,24)&&Near(blocked.Actor->TS1MotionY,24),
  "body rejected proposal must fail its model request without route-only collision staging or pose mutation");
 Check(blocked.Body()==VMPrimitiveExitCode::GOTO_TRUE&&blocked.Actor->TS1ModelMotion.Kind==TS1MotionKind::None,
  "original look-towards maps failed model poll0 to true and retires ownership through Stop");
 for(int latched:{0,1}){
  Fixture swim;swim.Actor->SetPersonData(static_cast<VMPersonDataVariable>(64),1);
  swim.Actor->TS1AnimationController.StepLatched=latched;swim.Body();swim.Step();
  Check(latched?swim.Actor->TS1ModelMotion.ModelState==7:swim.Actor->TS1ModelMotion.Status==2,
   "body direct/swim branch must distinguish absent step from source reverse transition");
 }
}
void CollisionAndOrdinaryWindow(){
 Fixture f;auto& a=*f.Actor;auto& m=a.TS1ModelMotion;const auto pose=a.Position();a.Reject=true;
 f.Step();
 Check(m.PendingCollisionStatus==static_cast<int16_t>(VMPlacementError::CantIntersectOtherObjects)&&m.Status!=2,
  "rejected no-stop proposal must stage physical collision, not report ready or execute child script");
 Check(a.Position()==pose&&Near(a.TS1MotionX,24)&&Near(a.TS1MotionY,24)&&a.Thread->Stack.size()==1,
  "failed proposal must preserve committed/model pose and owning script stack");
 Check(a.TS1AnimationController.MotionStepKnown&&Near(a.TS1AnimationController.MotionStepX,.56448f)&&Near(a.TS1AnimationController.MotionStepY,.75264f),
  "source analytical proposal is recorded before placement query even when the resulting move is rejected");
 const auto pending=m.PendingCollisionStatus;
 const auto status=m.Status;
 const auto publications=a.Publications;
 a.Reject=false;
 f.Step();
 Check(m.PendingCollisionStatus==pending&&m.Status==status&&a.Publications==publications
  &&a.Position()==pose&&Near(a.TS1MotionX,24)&&Near(a.TS1MotionY,24),
  "route model must hold its position and outcome until the owning frame handles the pending collision");
 f.Route->Tick();
 Check(a.TS1ModelMotion.PendingCollisionStatus==-1&&!a.OwnsTS1MotionRequest(f.Route.get()),
  "the owning frame must consume the collision and retire the held request");
 Fixture normal;auto& b=*normal.Actor;b.SetValue(VMStackObjectVariable::RoutePrefference,0);
 normal.Foreground->TS1ScriptInterruptible=1;
 b.TS1ModelMotion.StopDistance1=b.TS1ModelMotion.StopDistance2=4;
 normal.Step();
 Check(b.TS1ModelMotion.StopDeadline!=0&&b.TS1ModelMotion.Status!=2,
  "ordinary OD9zero route must retain the common queued stop-window contract");
}

void StandReplansFromCurrentPosition() {
 for (const auto origin : {Pos(16,24,1), Pos(15,24,1), Pos(24,24,2)}) {
  Fixture f;
  auto& route=*f.Route;
  const auto path=route.WalkTo;
  const auto goal=route.CurRoute;
  route.State=VMRoutingFrameState::STAND_FUNC;
  route.PreviousPosition=origin;
  f.Actor->Thread->LastStackExitCode=VMPrimitiveExitCode::RETURN_TRUE;
  Check(route.TickCore()==VMPrimitiveExitCode::CONTINUE && route.State==VMRoutingFrameState::INITIAL,
   "completed standing must return to the route planner");
  Check(route.WalkTo==(origin==Pos(16,24,1) ? path : nullptr),
   "standing must drop the precomputed path only beyond eight subtiles or across floors");
  Check(route.RoomRouteInvalid==(origin.Level!=f.Actor->Position().Level) && route.CurRoute==goal,
   "a floor change requires room planning while a fixed destination retains its goal");
 }
}

void PassageWaitPreservesIncomingInteraction() {
    enum class PassageCase { Waiting, Pruned, PrunedExpired, MissingAsk, MissingAnimation,
                             NotifiedBlockedByClip, NotifiedCanExit, Expired, ActiveExpired };
    for (const auto scenario : {PassageCase::Waiting, PassageCase::Pruned, PassageCase::PrunedExpired,
                                PassageCase::MissingAsk, PassageCase::MissingAnimation, PassageCase::NotifiedBlockedByClip,
                                PassageCase::NotifiedCanExit, PassageCase::Expired, PassageCase::ActiveExpired}) {
        Fixture f;
        f.Machine.GlobalState.assign(38, 0);
        auto& actor = *f.Actor;
        auto& thread = *actor.Thread;
        auto& route = *f.Route;
        actor.SetTS1MotionModelState(9);
        f.Foreground->TS1ScriptInterruptible = scenario == PassageCase::NotifiedCanExit;
        Check(actor.CurrentAnimationState() == f.Foreground.get(), "passage fixture owns the foreground clip");
        actor.SetPersonData(VMPersonDataVariable::Priority, 0);

        Probe blocker(&f.Object);
        blocker.Thread = std::make_unique<VMThread>(&f.Context, &blocker, 16);
        VMGameObject destination(&f.Object, nullptr);

        auto wait = new IFF::Chunks::BHAV();
        wait->ChunkID = 8276;
        wait->ChunkProcessed = true;
        wait->Instructions.resize(1);
        wait->Instructions.front().TruePointer = 254;
        f.Iff.AddChunk(wait);
        wait->ChunkLabel = scenario == PassageCase::MissingAnimation ?
            "Interaction - Pet" : "route waiting animation";
        f.Resource.TreeByName.try_emplace(wait->ChunkLabel, wait);
        actor.GenerateTreeByName(&f.Context);

        auto moveAside = std::make_shared<VMQueuedAction>();
        moveAside->UID = 5;
        moveAside->Callee = &destination;
        moveAside->Mode = VMQueueMode::Normal;
        moveAside->InteractionNumber = route.SHOO_INTERACTION;
        blocker.Thread->Queue.push_back(moveAside);
        if (scenario == PassageCase::MissingAsk) {
            Check(route.BeginTS1PassageWait(blocker, destination) && route.IsTS1PassageReplanning(),
                  "an accepted request without an ask animation must replan immediately");
            Check(thread.Stack.size() == 1 && route.State == VMRoutingFrameState::INITIAL &&
                  route.RoomRouteInvalid && !route.CurRoute,
                  "the requester must discard its stale route without starting a child animation");
            Probe other(&f.Object);
            other.Thread = std::make_unique<VMThread>(&f.Context, &other, 16);
            Check(blocker.Thread->Queue.size() == 1 && blocker.Thread->Queue.front() == moveAside &&
                  !moveAside->Cancelled && !route.CanShooAvatar(&other),
                  "the accepted request must survive and prevent a second request");
            route.CancelTS1PassageRequest();
            Check(blocker.Thread->Queue.empty(), "route cancellation must withdraw the retained request");
            continue;
        }
        if (scenario == PassageCase::ActiveExpired) {
            moveAside->Priority = 50;
            blocker.Thread->ActiveQueueBlock = 0;
            blocker.SetPersonData(VMPersonDataVariable::Priority, 49);
        }

        const bool pruned = scenario == PassageCase::Pruned || scenario == PassageCase::PrunedExpired;
        auto replacement = std::make_shared<VMQueuedAction>();
        replacement->UID = 6;
        replacement->Priority = 100;
        if (pruned) blocker.Thread->Queue.front() = replacement;

        auto response = std::make_shared<VMQueuedAction>();
        response->Priority = 2;
        if (scenario != PassageCase::Waiting && scenario != PassageCase::MissingAnimation && !pruned)
            thread.Queue.push_back(response);
        route.PassageWait = VMRoutingFrame::TS1PassageWait{&blocker, &destination,
            f.Context.Clock->Ticks, moveAside->UID, actor.Position()};
        const int remainingRetries = 2;
        route.Retries = remainingRetries;
        if (scenario == PassageCase::Expired || scenario == PassageCase::ActiveExpired || scenario == PassageCase::PrunedExpired)
            f.Context.Clock->Ticks += 100;

        VMPrimitiveExitCode result;
        try {
            result = route.Tick();
        } catch (...) {
            route.PassageWait.reset();
            throw;
        }
        const bool hasWait = route.HasTS1PassageWait();
        const bool replanning = route.IsTS1PassageReplanning();
        if (replanning) {
            Check(result == VMPrimitiveExitCode::CONTINUE && hasWait &&
                  blocker.Thread->Queue.size() == 1 && blocker.Thread->Queue.front() == moveAside && !moveAside->Cancelled &&
                  route.State == VMRoutingFrameState::INITIAL && route.RoomRouteInvalid &&
                  !route.CurRoute && route.Retries == remainingRetries,
                  "leaving the wait must replan with the outstanding recipient and remaining retries");
            Probe anotherBlocker(&f.Object);
            anotherBlocker.Thread = std::make_unique<VMThread>(&f.Context, &anotherBlocker, 16);
            Check(!route.CanShooAvatar(&anotherBlocker), "a live request must prevent duplicate requests");
            if (scenario == PassageCase::ActiveExpired) {
                Check(blocker.GetPersonData(VMPersonDataVariable::Priority) == 49,
                      "requester replan cannot reset an active recipient's priority");
                route.State = VMRoutingFrameState::WALKING;
                route.FinishTS1PassageRequest(&blocker, &destination, moveAside->UID, true);
                Check(!route.HasTS1PassageWait() && route.State == VMRoutingFrameState::WALKING,
                      "recipient completion must leave the requester's current plan in motion");
            } else if (scenario == PassageCase::Expired) {
                route.CancelTS1PassageRequest();
                Check(blocker.Thread->Queue.empty(), "terminal route exit can withdraw the remaining request");
            } else {
                blocker.Thread->CancelAction(moveAside->UID);
                Check(route.CanShooAvatar(&anotherBlocker),
                      "a recipient removed from the queue must not block a new request");
            }
        }
        // The blocker and destination belong to this case, not to Fixture.
        route.PassageWait.reset();
        if (pruned) {
            Check(blocker.Thread->Queue.size() == 1 && blocker.Thread->Queue.front() == replacement,
                  "the requester must preserve the replacement action");
            if (scenario == PassageCase::Pruned) {
                Check(result == VMPrimitiveExitCode::CONTINUE && hasWait && thread.Stack.size() == 2 &&
                      thread.Stack.back()->Routine->ID == 8276,
                      "the requester must keep waiting after its ticket is pruned");
            } else {
                Check(result == VMPrimitiveExitCode::CONTINUE && !hasWait && thread.Stack.size() == 1 &&
                      route.State == VMRoutingFrameState::INITIAL && route.RoomRouteInvalid,
                      "the expired requester must replan and release the pruned ticket");
            }
            continue;
        }
        if (scenario == PassageCase::Waiting) {
            Check(result == VMPrimitiveExitCode::CONTINUE && hasWait &&
                  blocker.Thread->Queue.size() == 1 && thread.Stack.size() == 2 &&
                  thread.Stack.back()->Routine->ID == 8276,
                  "unnotified passage should still push the authored wait");
            continue;
        }
        if (scenario == PassageCase::MissingAnimation || scenario == PassageCase::Expired ||
            scenario == PassageCase::ActiveExpired) {
            Check(replanning && thread.Stack.size() == 1,
                  "missing or expired waiting animation must return to planning");
            continue;
        }
        Check(thread.Queue.size() == 1 && thread.Queue.front() == response,
              "passage wait lost the incoming interaction");
        if (scenario == PassageCase::NotifiedCanExit) {
            Check(result == VMPrimitiveExitCode::CONTINUE && route.State == VMRoutingFrameState::FAILED &&
                  !hasWait && blocker.Thread->Queue.empty() && thread.Stack.size() == 1,
                  "interruptible passage wait must release the old request without pushing another wait");
        } else {
            Check(result == VMPrimitiveExitCode::CONTINUE_NEXT_TICK && hasWait &&
                  blocker.Thread->Queue.size() == 1 && thread.Stack.size() == 1,
                  "an uninterruptible foreground must wait without spinning or losing either request");
        }
    }
}

void PortalChildNotifiesPassageWaiter() {
    for (const bool success : {true, false}) {
        for (const bool matchingTicket : {true, false}) {
            Fixture f;
            Probe blocker(&f.Object);
            f.Machine.AddEntity(&blocker);
            blocker.Thread = std::make_unique<VMThread>(&f.Context, &blocker, 16);
            VMGameObject marker(&f.Object, nullptr);
            marker.TS1MoveAsideSlot = std::make_unique<IFF::Chunks::SLOTItem>();
            VMGameObject door(&f.Object, nullptr);

            auto action = std::make_shared<VMQueuedAction>();
            action->Callee = &marker;
            action->InteractionNumber = VMRoutingFrame::SHOO_INTERACTION;
            action->UID = 47;
            blocker.Thread->Queue = {action};
            blocker.Thread->ActiveQueueBlock = 0;

            VMRoutine portal;
            portal.Instructions.resize(2);
            portal.Instructions[0].TruePointer = portal.Instructions[0].FalsePointer = 1;
            auto caller = std::make_shared<VMStackFrame>();
            caller->Routine = &portal;
            caller->Thread = blocker.Thread.get();
            caller->Caller = caller->Callee = &blocker;
            auto child = std::make_shared<VMRoutingFrame>();
            child->Thread = blocker.Thread.get();
            child->Caller = child->Callee = &blocker;
            child->Target = &door;
            blocker.Thread->Stack = {caller, child};

            f.Route->Retries = 4;
            f.Route->PassageWait = VMRoutingFrame::TS1PassageWait{
                &blocker, &marker, f.Context.Clock->Ticks, uint16_t(matchingTicket ? 47 : 48),
                f.Actor->Position()};
            blocker.Thread->Pop(success ? VMPrimitiveExitCode::RETURN_TRUE : VMPrimitiveExitCode::RETURN_FALSE);
            const bool notified = f.Route->PassageWait && !f.Route->PassageWait->Blocker;
            const auto retries = f.Route->Retries;
            const bool actionContinues = blocker.Thread->ActiveAction() == action &&
                blocker.Thread->Stack.size() == 1 && caller->InstructionPointer == 1;
            f.Route->PassageWait.reset();
            f.Machine.RemoveEntity(&blocker);

            Check(notified == matchingTicket, "a finished portal child only releases the matching passage ticket");
            Check(retries == (matchingTicket && success ? VMRoutingFrame::MAX_RETRIES : 4),
                  "only successful route completion restores the requester's retries");
            Check(actionContinues, "notifying the waiter does not end the move-aside action");
        }
    }
}

void BeginTurnUsesIncomingModelRate() {
    Fixture f;
    auto& actor = *f.Actor;
    auto& route = *f.Route;
    actor.TS1AnimationController.OriginalLifecycle = true;
    actor.TS1AnimationController.OriginalLocomotion = true;
    actor.TS1AnimationController.MotionStepKnown = false;
    actor.SetTS1MotionModelState(3);
    actor.SetValue(VMStackObjectVariable::WalkStyle, 1);
    actor.RadianDirection(0.f);
    route.TargetDirection = float(M_PI);
    route.TS1SourceLocomotion = true;
    route.TS1SourceModelRouting = true;
    route.TS1SharedModelRouting = true;

    route.BeginWalk();
    Check(route.State == VMRoutingFrameState::BEGIN_TURN &&
          actor.TS1ModelMotion.ModelState == 4, "the first route segment must enter a standing turn");
    f.Step();
    Check(Near(actor.TS1MotionRate, 1.4f) && Near(actor.CurrentAnimationState()->Speed, 1.4f),
          "entering the turn uses the standing rate for that update");
    f.Step();
    Check(Near(actor.TS1MotionRate, 1.6f) && Near(actor.CurrentAnimationState()->Speed, 1.6f),
          "the existing turn accelerates on the next update");
}

void FinishedPortalMotionCanFaceItsDestination() {
    for (bool noStop : {false, true}) {
        Fixture f;
        auto& actor = *f.Actor;
        auto& route = *f.Route;
        VMRoutingFrame parent;
        parent.State = VMRoutingFrameState::ROOM_PORTAL;
        parent.PortalTurns = 1;
        route.ParentRoute = &parent;
        route.TS1SourceLocomotion = true;
        route.TS1SourceModelRouting = true;
        route.TS1OriginalGraphRouting = true;
        route.TS1SharedModelRouting = true;
        route.CurRoute->RadianDirection = float(M_PI / 4.0);
        actor.RadianDirection(0.f);
        actor.TS1AnimationController.OriginalLifecycle = true;
        actor.TS1AnimationController.OriginalLocomotion = true;
        actor.SetValue(VMStackObjectVariable::RoutePrefference, noStop);
        actor.TS1ModelMotion.Status = -1;
        actor.TS1ModelMotion.ModelUpdating = true;
        const auto start = actor.Position();

        Check(route.EndWalk() == noStop, "only the stop branch waits for the final facing turn");
        Check(actor.Position() == start && parent.PortalTurns == 1,
              "final facing must preserve published position and the parent portal count");
        if (!noStop) {
            const auto* clip = actor.CurrentAnimationState();
            Check(route.State == VMRoutingFrameState::END_TURN && clip &&
                  clip != f.Foreground.get() && Near(clip->TS1Phase, 0.f),
                  "the model must start a standing turn after the stop window");
        }
    }
}

void RejectedChairEndsSelectedRoute() {
    using FSO::SimAntics::Model::Routing::VMRouteFailCode;
    for (const auto childError : {VMRouteFailCode::Success, VMRouteFailCode::DestChairOccupied}) {
        Fixture f;
        auto& actor = *f.Actor;
        auto& route = *f.Route;
        VMGameObject chair(&f.Object, nullptr);
        route.State = VMRoutingFrameState::INITIAL;
        route.TS1OriginalGraphRouting = true;
        route.AttemptedChair = true;
        route.CallFailureTrees = false;
        route.CurRoute->Chair = &chair;
        route.Choices = std::make_unique<std::vector<VMFindLocationResult>>(1);
        actor.Thread->LastStackExitCode = VMPrimitiveExitCode::RETURN_FALSE;
        actor.SetPersonData(VMPersonDataVariable::RouteResult, static_cast<int16_t>(childError));

        Check(route.TickCore() == VMPrimitiveExitCode::CONTINUE &&
              route.State == VMRoutingFrameState::FAILED && route.Choices->size() == 1,
              "a rejected selected chair ends routing without selecting another goal");
        const auto expected = childError == VMRouteFailCode::Success ? VMRouteFailCode::CantSit : childError;
        Check(actor.GetPersonData(VMPersonDataVariable::RouteResult) == static_cast<int16_t>(expected),
              "chair rejection preserves the child's route error or reports CantSit");
    }
}

void CancellationWaitsForProtectedRouteTurn() {
    Fixture f;
    f.Machine.GlobalState.assign(38, 0);
    auto& actor = *f.Actor;
    auto& thread = *actor.Thread;
    auto& route = *f.Route;
    auto pending = std::make_shared<VMQueuedAction>();
    pending->Priority = int16_t(VMQueuePriority::UserDriven);
    pending->Callee = &actor;
    thread.Queue.push_back(pending);
    actor.SetPersonData(VMPersonDataVariable::Priority, 0);
    actor.SetFlag(VMEntityFlags::InteractionCanceled, true);
    f.Foreground->TS1ScriptInterruptible = 0;
    actor.SetTS1MotionModelState(4);
    route.State = VMRoutingFrameState::BEGIN_TURN;

    Check(route.Tick() == VMPrimitiveExitCode::CONTINUE_NEXT_TICK &&
          actor.OwnsTS1MotionRequest(&route) && !actor.TS1ModelMotion.StopRequested &&
          route.State == VMRoutingFrameState::BEGIN_TURN && thread.Queue.front() == pending,
          "the queued cancellation must wait through an authored route turn");

    actor.SetFlag(VMEntityFlags::InteractionCanceled, false);
    route.State = VMRoutingFrameState::WALKING;
    actor.SetTS1MotionModelState(9);
    f.Foreground->TS1ScriptInterruptible = 2;
    Check(route.Tick() == VMPrimitiveExitCode::CONTINUE_NEXT_TICK &&
          actor.OwnsTS1MotionRequest(&route) && actor.TS1ModelMotion.StopRequested,
          "an eligible pending action requests a stop even without a cancellation flag");
    Check(actor.TryTS1StopMotion(), "the walking model must acknowledge its requested stop");
    Check(route.Tick() == VMPrimitiveExitCode::CONTINUE &&
          !actor.OwnsTS1MotionRequest(&route) && route.State == VMRoutingFrameState::FAILED &&
          thread.Queue.front() == pending,
          "the route must retire only after the walking model acknowledges the stop");

    Fixture invalidated;
    invalidated.Machine.GlobalState.assign(38, 0);
    auto& walker = *invalidated.Actor;
    auto& invalidRoute = *invalidated.Route;
    auto next = std::make_shared<VMQueuedAction>();
    next->Priority = int16_t(VMQueuePriority::UserDriven);
    next->Callee = &walker;
    walker.Thread->Queue.push_back(next);
    walker.SetPersonData(VMPersonDataVariable::Priority, 0);
    walker.SetFlag(VMEntityFlags::InteractionCanceled, true);
    invalidated.Foreground->TS1ScriptInterruptible = 2;
    invalidRoute.RoomRouteInvalid = true;
    Check(invalidRoute.Tick() == VMPrimitiveExitCode::CONTINUE &&
          !walker.OwnsTS1MotionRequest(&invalidRoute) && !walker.TS1ModelMotion.StopRequested,
          "an invalidated room path must not wait for movement that can no longer advance");
}

}
int main(){try{VM::UseWorld(false);Admission();ThresholdAdmission();RealConsumer(true);RealConsumer(false);FinalSegmentKeepsItsGait();ClassicTerminalGait();ClassicRelativeRouteHeading();FullPathReadyPoll();BeginPublishedHeading();SharedBodyConsumer();CollisionAndOrdinaryWindow();StandReplansFromCurrentPosition();PassageWaitPreservesIncomingInteraction();PortalChildNotifiesPassageWaiter();BeginTurnUsesIncomingModelRate();FinishedPortalMotionCanFaceItsDestination();RejectedChairEndsSelectedRoute();CancellationWaitsForProtectedRouteTurn();std::cout<<"PASS portal terminal controls: "<<checks<<" checks\n";return 0;}catch(const std::exception&e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}}
