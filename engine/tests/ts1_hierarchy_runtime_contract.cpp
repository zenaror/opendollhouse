// SPDX-License-Identifier: MPL-2.0
// Cohesive original hierarchy lifecycle controls, with real VM/cache APIs.
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMAvatar.h"
#include "files/formats/iff/chunks/SLOT.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMStackFrame.h"
#include "simantics/primitives/VMSetToNext.h"
#include "simantics/engine/VMPrimitiveRegistration.h"
#include "simantics/utils/VMTS1HierarchyPersistence.h"
#include "files/formats/iff/chunks/BHAV.h"
#include "world/components/ObjectComponent.h"
#include <functional>
#include <algorithm>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
using namespace FSO::SimAntics;
using namespace FSO::SimAntics::Engine;
using namespace FSO::Files::Formats::IFF;
using namespace FSO::Files::Formats::IFF::Chunks;
using Pos=FSO::LotView::Model::LotTilePos;
static void Need(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
template<class F>static void Reject(F&& f,const char* why){try{f();}catch(const std::exception&){return;}throw std::runtime_error(why);}
struct Probe:VMGameObject{
 std::vector<int>* Commits=nullptr;int PreCalls=0;
 explicit Probe(FSO::Content::GameObject* o):VMGameObject(o,nullptr){}
 void PrePositionChange(VMContext* c)override{++PreCalls;VMGameObject::PrePositionChange(c);}
 void PositionChange(VMContext* c,bool noEntry)override{if(Commits)Commits->push_back(ObjectID);VMGameObject::PositionChange(c,noEntry);}
};
struct Fixture{
 VMContext Context{nullptr};VM Machine{&Context,nullptr};IffFile Iff;
 FSO::Content::GameObjectResource Resource{&Iff,nullptr,nullptr,"hierarchy-runtime",true};
 OBJD Definition;FSO::Content::GameObject Object;Entities::VMMultitileGroup Group;
 std::vector<std::unique_ptr<Probe>> Objects;
 Fixture(){Machine.TS1=true;Definition.GUID=0xf0360001;Object.GUID=Definition.GUID;Object.OBJ=&Definition;Object.Resource=&Resource;
  Context.Architecture(std::make_unique<VMArchitecture>(8,8,nullptr,&Context));Context.Architecture()->Rooms[0].Map.assign(64,0);Context.RoomInfo.resize(1);
  Context.SpatialTileHeads[0].assign(64,0);Context.SpatialTileHeads[1].assign(64,0);}
 Probe* Make(int physical=0){auto owned=std::make_unique<Probe>(&Object);auto* e=owned.get();e->PublishTS1PhysicalSlots(std::vector<VMEntity*>(size_t(physical),nullptr));e->Position(Pos(24,24,1));e->MultitileGroup=&Group;Group.AddObject(e);Machine.AddEntity(e);e->Thread=std::make_unique<VMThread>(&Context,e,16);Objects.push_back(std::move(owned));return e;}
 void Put(Probe* e,VMEntity* owner=nullptr,int slot=-1){Context.TS1CommitPhysicalPlacement(e,Context.TS1PhysicalRequest(e,owner,slot));}
 int16_t Head()const{return Context.SpatialTileHeads[0][9];}
 std::string Snapshot(){const auto state=Context.TS1CaptureHierarchy();std::map<int16_t,const VMTS1HierarchyRecord*> sorted;for(const auto& p:state.Records)sorted[p.first]=&p.second;std::ostringstream out;
  for(const auto& p:sorted){const auto& r=*p.second;auto* e=Machine.GetObjectById(p.first);out<<p.first<<':'<<r.Position.x<<','<<r.Position.y<<','<<int(r.Position.Level)<<';'<<r.RawParent<<','<<r.RawHierarchySlot<<','<<r.RawContainer<<','<<r.RawPhysicalSlot<<','<<r.RawSlotCount<<','<<r.Node.NeedsPlacement<<';';for(auto id:r.Node.Slots)out<<id<<',';out<<'/'<<(e->Container?e->Container->ObjectID:0)<<','<<e->ContainerSlot<<';';for(auto* child:e->Contained)out<<(child?child->ObjectID:0)<<',';}
  for(const auto& layer:state.TileHeads)for(auto id:layer)out<<id<<',';return out.str();}
};
static void TilePromotion(){
 Fixture f;auto* a=f.Make();auto* b=f.Make();auto* c=f.Make();f.Put(a);f.Put(b);f.Put(c);
 Need(f.Head()==c->ObjectID&&f.Context.TS1SourceSlot(c,0)==b&&f.Context.TS1SourceSlot(b,0)==a,"tile insertion did not prepend source0 chain");
 Need(!a->Container&&!b->Container&&!c->Container&&b->ObjectData[26]==c->ObjectID&&b->ObjectData[14]==0,"tile successor became a physical contained object");
 const auto sameDestination=f.Snapshot();f.Put(c);Need(f.Snapshot()==sameDestination,"same destination detached/relinked its source0 successor");
 f.Context.TS1RemovePlacement(b);
 Need(f.Head()==c->ObjectID&&f.Context.TS1SourceSlot(c,0)==a&&!f.Context.TS1SourceSlot(b,0)&&a->ObjectData[26]==c->ObjectID&&a->ObjectData[14]==0,"middle removal did not promote its source0 successor");
 const auto detached=f.Snapshot();f.Context.TS1RemovePlacement(b);Need(f.Snapshot()==detached,"repeated removal changed an already detached source transaction");
 f.Context.TS1RemovePlacement(c);Need(f.Head()==a->ObjectID&&a->ObjectData[26]==0&&a->ObjectData[14]==-1,"head removal lost promoted tile root");
 f.Context.TS1RemovePlacement(a);Need(f.Head()==0,"last tile removal retained a stale head");
}
static void BoundaryTileRemoval(){
 Fixture f;auto* neighbor=f.Make();auto* vehicle=f.Make();
 const Pos road(24,8,1);
 neighbor->Position(road);vehicle->Position(road);
 f.Put(neighbor);f.Put(vehicle);
 auto& head=f.Context.SpatialTileHeads[0][1];
 Need(head==vehicle->ObjectID&&f.Context.TS1SourceSlot(vehicle,0)==neighbor,
      "explicit boundary placement did not retain the road tile chain");
 f.Machine.RemoveEntity(vehicle);
 Need(head==neighbor->ObjectID&&neighbor->ObjectData[26]==0&&f.Context.TS1CaptureHierarchy().Records.size()==1,
      "boundary removal lost the successor or retained the removed vehicle identity");
 f.Machine.RemoveEntity(neighbor);
 Need(head==0&&f.Context.TS1CaptureHierarchy().Records.empty(),
      "last boundary removal left a tile head pointing at a deleted object");
}
static void LegacyTileSuccessor(){
 Fixture f;auto* tree=f.Make();auto* person=f.Make();
 const Pos treePos(23,21,1);
 tree->Position(treePos);
 f.Put(tree);f.Put(person);
 tree->ObjectData[14]=-1;
 const auto before=f.Snapshot();
 auto request=f.Context.TS1PhysicalRequest(person,nullptr,-1);
 request.Position=Pos(40,24,1);
 f.Context.TS1PreflightPhysicalPlacement(person,request);
 Need(f.Snapshot()==before,"legacy preflight changed the saved hierarchy");
 f.Context.TS1CommitPhysicalPlacement(person,request);
 Need(f.Head()==tree->ObjectID&&tree->Position()==treePos&&tree->ObjectData[26]==0&&
      tree->ObjectData[14]==-1&&!f.Context.TS1SourceSlot(person,0),
      "verified legacy successor was not promoted at its own position");

 Fixture bad;auto* other=bad.Make();auto* mover=bad.Make();
 bad.Put(other);bad.Put(mover);
 other->ObjectData[14]=-1;
 other->Position(Pos(40,24,1));
 const auto damaged=bad.Snapshot();
 Reject([&]{bad.Context.TS1RemovePlacement(mover);},"mismatched successor tile was accepted");
 Need(bad.Snapshot()==damaged,"rejected legacy successor changed the hierarchy");
}
static void InvalidRequestRemovesOnly(){
 Fixture f;auto* a=f.Make();auto* b=f.Make();auto* c=f.Make();f.Put(a);f.Put(b);f.Put(c);
 auto request=f.Context.TS1PhysicalRequest(b,nullptr,-1);request.Valid=false;
 f.Context.TS1CommitPhysicalPlacement(b,request);
 Need(f.Head()==c->ObjectID&&f.Context.TS1SourceSlot(c,0)==a&&f.Context.TS1SourceSlot(b,0)==nullptr,
      "invalid committed request republished self and erased its promoted successor");
}
static void DetachVersusLift(){
 Fixture f;auto* a=f.Make();auto* b=f.Make();auto* c=f.Make();f.Put(a);f.Put(b);f.Put(c);
 f.Context.TS1DetachRawLink(b);
 Need(f.Head()==c->ObjectID&&!f.Context.TS1SourceSlot(c,0)&&f.Context.TS1SourceSlot(b,0)==a,
      "raw detach was confused with removal/lift and promoted a successor");
 Need(b->ObjectData[26]==0&&b->ObjectData[14]==-1&&a->ObjectData[26]==b->ObjectID,
      "raw detach rewrote its child's independent parent history");
}
static void PhysicalAndRawIndependence(){
 Fixture f;auto* owner=f.Make(1);auto* a=f.Make();auto* b=f.Make();f.Put(owner);f.Put(a,owner,0);f.Put(b,owner,0);
 Need(f.Context.TS1SourceSlot(owner,1)==b&&f.Context.TS1SourceSlot(b,0)==a&&owner->GetSlot(0)==b,
      "physical0/source1 normalization or occupied-slot splice changed");
 Need(b->ObjectData[26]==owner->ObjectID&&b->ObjectData[14]==1&&a->ObjectData[26]==b->ObjectID&&a->ObjectData[14]==0,
      "spliced raw source coordinates were double-normalized");
 const auto resolved=f.Context.TS1ResolvePhysicalPlacement(a,false);
 Need(resolved.ParentID==owner->ObjectID&&resolved.PhysicalSlot==0&&resolved.Position==a->Position(),"source0 sibling physical resolution changed its original XY or slot coordinate");
 // A scalar write does not mutate source children, even if later room/light
 // cache unregistration/re-registration occurs without a placement transaction.
 a->SetValue(Model::VMStackObjectVariable::ParentId,0);a->SetValue(Model::VMStackObjectVariable::SlotHierNumber,-1);
 const auto before=f.Snapshot();f.Context.UnregisterObjectPos(a);f.Context.RegisterObjectPos(a);
 Need(f.Snapshot()==before&&f.Context.TS1SourceSlot(b,0)==a&&a->GetValue(Model::VMStackObjectVariable::ParentId)==0,
      "cache registration autorelinked literal raw parent writes");
}
static void InvalidDestinationAtomicity(){
 Fixture f;auto* a=f.Make();auto* b=f.Make();auto* owner=f.Make(1);f.Put(a);f.Put(b);f.Put(owner);
 const auto before=f.Snapshot();auto invalid=f.Context.TS1PhysicalRequest(b,owner,1); // source2 is beyond N=1.
 Reject([&]{f.Context.TS1CommitPhysicalPlacement(b,invalid);},"out-of-vector destination was accepted");
 Need(f.Snapshot()==before,"destination preflight detached an existing source object before rejecting");
 auto raw=VMTS1RawPlacementLink{true,b->Position(),owner->ObjectID,32767};
 Reject([&]{f.Context.TS1PublishRawLink(b,raw);},"out-of-vector raw destination was accepted");Need(f.Snapshot()==before,"raw destination failure partially published source/cache state");
 invalid.PhysicalSlot=-2;Reject([&]{f.Context.TS1CommitPhysicalPlacement(b,invalid);},"invalid signed physical request was accepted");Need(f.Snapshot()==before,"invalid signed request changed the graph");
 auto* occupant=f.Make();f.Put(occupant,owner,0);occupant->SetValue(Model::VMStackObjectVariable::SlotHierNumber,32767);
 const auto malformed=f.Snapshot();const auto preCalls=b->PreCalls;
 Reject([&]{owner->PlaceInSlot(b,0,true,&f.Context);},"public physical placement accepted a malformed destination occupant link");
 Need(f.Snapshot()==malformed&&b->PreCalls==preCalls,"PlaceInSlot(cleanOld) invoked caller PrePositionChange before destination preflight rejected");
}
static void FailedGroupMovePreservesChain(){
 Fixture f;auto* a=f.Make();auto* b=f.Make();auto* c=f.Make();f.Put(a);f.Put(b);f.Put(c);
 const auto before=f.Snapshot();const int calls=a->PreCalls+b->PreCalls+c->PreCalls;
 const auto result=f.Group.ChangePosition(Pos(-32,24,1),FSO::LotView::Model::Direction::NORTH,&f.Context);
 Need(result.Status!=Model::VMPlacementError::Success,"failed-group fixture unexpectedly accepted an outside-lot destination");
 Need(f.Snapshot()==before&&f.Head()==c->ObjectID&&f.Context.TS1SourceSlot(c,0)==b&&f.Context.TS1SourceSlot(b,0)==a,
      "failed group move rolled back by reinserting a different source head/order");
 Need(a->PreCalls+b->PreCalls+c->PreCalls==calls,"failed group move detached source links before validating the destination");
}
static void BuildHistoryPlacementPublication() {
    using Direction = FSO::LotView::Model::Direction;
    using Error = Model::VMPlacementError;
    struct PlacementNotification : VMPrimitiveHandler {
        int Calls = 0;
        VMPrimitiveExitCode Execute(VMStackFrame*, VMPrimitiveOperand*) override {
            ++Calls;
            return VMPrimitiveExitCode::GOTO_TRUE;
        }
    };
    Fixture f;
    auto* object = f.Make();
    object->Direction(Direction::NORTH);
    object->SetValue(Model::VMStackObjectVariable::AllowedHeightFlags, 1);
    object->SetValue(Model::VMStackObjectVariable::PlacementFlags, int16_t(VMPlacementFlags::OnTerrain));
    f.Put(object);

    auto* handler = new PlacementNotification();
    auto* registration = new VMPrimitiveRegistration(handler);
    registration->Opcode = 250;
    f.Context.AddPrimitive(registration);
    auto* bhav = new BHAV();
    bhav->ChunkProcessed = true;
    bhav->ChunkID = 4096;
    bhav->Args = 4;
    BHAVInstruction instruction;
    instruction.Opcode = 250;
    instruction.TruePointer = 254;
    instruction.FalsePointer = 255;
    bhav->Instructions.push_back(instruction);
    f.Iff.AddChunk(bhav);
    object->EntryPoints[9].ActionFunction = bhav->ChunkID;

    const auto original = f.Snapshot();
    const auto origin = object->Position();
    const auto originalPreCalls = object->PreCalls;
    int settlements = 0;
    const auto settle = [&] { ++settlements; };
    const auto rejected = f.Group.RestoreBuildPlacement({{Pos(-32, 24, 1), Direction::NORTH, nullptr}},
                                                        &f.Context, settle, true);
    Need(rejected.Status != Error::Success && f.Snapshot() == original &&
         object->PreCalls == originalPreCalls && settlements == 0 && handler->Calls == 0,
         "invalid history placement detached an object or notified its script");

    const Pos destination(56, 24, 1);
    const auto restored = f.Group.RestoreBuildPlacement({{destination, Direction::EAST, nullptr}},
                                                        &f.Context, settle, true);
    Need(restored.Status == Error::Success && object->Position() == destination &&
         object->Direction() == Direction::EAST && settlements == 1 && handler->Calls == 0,
         "history replay did not restore placement quietly");
    Need(f.Head() == 0 && f.Context.SpatialTileHeads[0][11] == object->ObjectID,
         "history replay did not reattach the object to the destination tile");

    const auto notified = f.Group.RestoreBuildPlacement({{origin, Direction::NORTH, nullptr}},
                                                        &f.Context, settle);
    Need(notified.Status == Error::Success && f.Snapshot() == original && settlements == 2 && handler->Calls == 1,
         "sale-style restoration lost its ordinary placement notification");

    // A separate solid object can occupy the old destination before the
    // replay. Neither the obstacle nor the moving root may be displaced.
    f.Definition.FootprintMask = 0xffff;
    auto* blocker = f.Make();
    f.Group.RemoveObject(blocker);
    Entities::VMMultitileGroup blockerGroup;
    blocker->MultitileGroup = &blockerGroup;
    blockerGroup.AddObject(blocker);
    blocker->Position(destination);
    f.Put(blocker);
    blocker->PositionChange(&f.Context, true);
    blocker->EntryPoints[5].ActionFunction = bhav->ChunkID;
    const auto occupied = f.Snapshot();
    const auto blocked = f.Group.RestoreBuildPlacement({{destination, Direction::EAST, nullptr}},
                                                       &f.Context, settle, true);
    Need(blocked.Status == Error::CantIntersectOtherObjects && f.Snapshot() == occupied &&
         settlements == 2 && handler->Calls == 1,
         "history replay ran an authored collision check or changed the rejected placement");
    Need(object->PositionValid(destination, Direction::EAST, &f.Context).Status == Error::Success &&
         handler->Calls == 2 && f.Snapshot() == occupied,
         "ordinary placement no longer honors the authored collision check");
}
static void SandboxIdentityIsolation(){
 Fixture f;auto* a=f.Make();auto* b=f.Make();f.Put(a);f.Put(b);const auto before=f.Snapshot();const auto first=a->ObjectID;
 auto sandbox=f.Machine.Sandbox();Need(f.Context.TS1HierarchyNodes.empty()&&f.Head()==0,"sandbox retained outer source graph/heads");
 auto* local=f.Make();Need(local->ObjectID==first&&f.Machine.GetObjectById(first)==local,"sandbox did not reuse its isolated identity domain");f.Put(local);
 Need(f.Context.TS1SourceSlot(local,0)==nullptr&&f.Head()==local->ObjectID,"sandbox source graph linked an outer same-OID entity");
 f.Machine.SandboxRestore(std::move(sandbox));Need(f.Machine.GetObjectById(first)==a&&f.Snapshot()==before,"sandbox restore lost outer source graph/heads/raw state");
}
static void SourceDFSAndNumericScope(){
 Fixture f;auto* nested=f.Make();auto* held=f.Make(1);auto* sibling=f.Make();auto* root=f.Make(1);auto* neighbor=f.Make();
 auto state=f.Context.TS1CaptureHierarchy();auto set=[&](Probe* e,std::vector<int16_t> slots,int16_t parent,int16_t index){auto& r=state.Records.at(e->ObjectID);r.Node.Slots=std::move(slots);r.RawParent=parent;r.RawHierarchySlot=index;};
 set(root,{neighbor->ObjectID,held->ObjectID},0,-1);set(neighbor,{0},root->ObjectID,0);
 set(held,{sibling->ObjectID,nested->ObjectID},root->ObjectID,1);set(sibling,{0},held->ObjectID,0);set(nested,{0},held->ObjectID,1);
 state.TileHeads[0][9]=root->ObjectID;f.Context.TS1PublishHierarchy(std::move(state));
 std::vector<int> full;std::vector<VMEntity*> pending{root};while(!pending.empty()){auto* e=pending.back();pending.pop_back();full.push_back(e->ObjectID);for(int i=int(f.Context.TS1SourceVectorExtent(e))-1;i>=0;--i)if(auto* child=f.Context.TS1SourceSlot(e,i))pending.push_back(child);}
 Need(full==std::vector<int>({root->ObjectID,neighbor->ObjectID,held->ObjectID,sibling->ObjectID,nested->ObjectID}),"full source preorder omitted slot0 or reordered physical descendants");
 VMStackFrame frame;
 frame.Thread=root->Thread.get();
 frame.Caller=frame.Callee=frame.StackObject=root;
 Primitives::VMSetToNext primitive;
 Primitives::VMSetToNextOperand search;
 search.SearchType(Primitives::VMSetToNextSearchType::ObjectOnSameTile);
 search.TargetOwner=Scopes::VMVariableScope::StackObjectID;
 for(auto* next:{neighbor,held,sibling,nested,root}){
  Need(primitive.Execute(&frame,&search)==VMPrimitiveExitCode::GOTO_TRUE&&frame.StackObject==next,
       "same-tile search must step through the published hierarchy and wrap");
 }
 frame.StackObject=f.Make();
 const auto* absent=frame.StackObject;
 Need(primitive.Execute(&frame,&search)==VMPrimitiveExitCode::GOTO_FALSE&&frame.StackObject==absent,
      "same coordinates with no source hierarchy membership cannot become a cursor");
 Fixture single;
 auto* only=single.Make();
 single.Put(only);
 VMStackFrame one;
 one.Thread=only->Thread.get();
 one.Caller=one.Callee=one.StackObject=only;
 Need(primitive.Execute(&one,&search)==VMPrimitiveExitCode::GOTO_TRUE&&one.StackObject==only,
      "valid single-object tile must wrap to that object");
 std::vector<int> commits;for(auto* e:{root,neighbor,held,sibling,nested})e->Commits=&commits;
 root->PositionChange(&f.Context,true);
 Need(commits==std::vector<int>({root->ObjectID,held->ObjectID,nested->ObjectID}),"numeric position commit incorrectly propagated through own/child source0 siblings");
}
static void PublicUnplaceAndDelete(){
 Fixture f;auto* neighbor=f.Make();auto* owner=f.Make(1);auto* child=f.Make();
 // A physical child's Delete(true) is group-aware. Keep the unrelated tile
 // neighbor and parent in their own genuine groups for this control.
 Entities::VMMultitileGroup neighborGroup,ownerGroup,childGroup;f.Group.Objects.clear();
 neighbor->MultitileGroup=&neighborGroup;neighborGroup.AddObject(neighbor);owner->MultitileGroup=&ownerGroup;ownerGroup.AddObject(owner);child->MultitileGroup=&childGroup;childGroup.AddObject(child);
 f.Put(neighbor);f.Put(owner);f.Put(child,owner,0);
 owner->UnplaceTS1(&f.Context);
 Need(f.Head()==neighbor->ObjectID&&!neighbor->Dead&&neighbor->Position()==Pos(24,24,1),"public unplace lost or moved its source0 neighbor");
 Need(owner->Position()==Pos(-16,-16,1)&&child->Position()==Pos(-16,-16,1)&&f.Context.TS1SourceSlot(owner,1)==child,
      "public unplace did not preserve physical source1 ownership while propagating its OOW numeric pose");
 owner->Position(Pos(24,24,1));child->Position(Pos(24,24,1));f.Put(owner);
 struct Cleanup:VMPrimitiveHandler{std::function<VMPrimitiveExitCode(VMStackFrame*)> Body;VMPrimitiveExitCode Execute(VMStackFrame* frame,VMPrimitiveOperand*)override{return Body(frame);}};
 int parentCallbacks=0,childCallbacks=0;auto* handler=new Cleanup;
 handler->Body=[&](VMStackFrame* frame){Need(f.Machine.GetObjectById(owner->ObjectID)==owner&&!owner->Dead,"cleanup callback observed parent manager identity removed too early");
  Need(f.Machine.GetObjectById(frame->Caller->ObjectID)==frame->Caller&&!frame->Caller->Dead,"cleanup callback lost its own live manager identity");
  if(frame->Caller==owner)++parentCallbacks;if(frame->Caller==child)++childCallbacks;frame->Caller->UnplaceTS1(&f.Context);return VMPrimitiveExitCode::GOTO_TRUE;};
 auto* registration=new VMPrimitiveRegistration(handler);registration->Opcode=250;f.Context.AddPrimitive(registration);
 auto* cleanup=new BHAV;cleanup->ChunkProcessed=true;cleanup->ChunkID=4096;cleanup->Args=4;BHAVInstruction instruction;instruction.Opcode=250;instruction.TruePointer=254;instruction.FalsePointer=255;cleanup->Instructions.push_back(instruction);f.Iff.AddChunk(cleanup);
 owner->EntryPoints[3].ActionFunction=4096;child->EntryPoints[3].ActionFunction=4096;
 const auto ownerID=owner->ObjectID,childID=child->ObjectID;owner->Delete(false,&f.Context);
 Need(parentCallbacks==1&&childCallbacks==1,"generic Delete(false) missed authored parent/physical-child cleanup callbacks");
 Need(owner->Dead&&child->Dead&&!f.Machine.GetObjectById(ownerID)&&!f.Machine.GetObjectById(childID),"generic delete did not remove source1 child and parent identities");
 Need(!neighbor->Dead&&f.Machine.GetObjectById(neighbor->ObjectID)==neighbor&&f.Head()==neighbor->ObjectID&&neighbor->Position()==Pos(24,24,1),"generic delete recursed into the unrelated source0 neighbor");
}
static void OwnWallReservationQuery(){
 Fixture f;auto* object=f.Make();object->Direction(FSO::LotView::Model::Direction::NORTH);f.Put(object);
 object->SetValue(Model::VMStackObjectVariable::AllowedHeightFlags,1);
 object->SetValue(Model::VMStackObjectVariable::PlacementFlags,int16_t(VMPlacementFlags::OnTerrain));
 object->SetValue(Model::VMStackObjectVariable::WallPlacementFlags,int16_t(WallPlacementFlags::WallRequiredInFront));
 object->SetValue(Model::VMStackObjectVariable::ExclusivePlacementFlags,2);
 auto* arch=f.Context.Architecture();auto wall=arch->GetWall(1,1,1);wall.Segments=FSO::LotView::Model::WallSegments(15);wall.TopLeftStyle=wall.TopRightStyle=1;arch->SetWall(1,1,1,wall);
 object->SetWallUse(arch,true);const auto own=arch->GetWall(1,1,1);Need(int(own.OccupiedWalls)!=0,"own-wall reservation fixture was not published");
 auto foreign=own;arch->SetWall(2,1,1,foreign);
 auto* neighbor=f.Make();
 f.Group.RemoveObject(neighbor);
 Entities::VMMultitileGroup foreignGroup;
 neighbor->MultitileGroup=&foreignGroup;
 foreignGroup.AddObject(neighbor);
 neighbor->Direction(FSO::LotView::Model::Direction::EAST);
 neighbor->SetValue(Model::VMStackObjectVariable::WallPlacementFlags,int16_t(WallPlacementFlags::WallRequiredInFront));
 neighbor->SetValue(Model::VMStackObjectVariable::ExclusivePlacementFlags,2);
 f.Put(neighbor);
 neighbor->SetWallUse(arch,true);
 Need(arch->GetWall(1,1,1).OccupiedWalls!=own.OccupiedWalls,"neighbor did not reserve its own wall segment");
 auto walls=[&](){std::ostringstream out;for(const auto& story:arch->Walls)for(const auto& w:story)out<<int(w.Segments)<<','<<int(w.OccupiedWalls)<<','<<w.TopLeftStyle<<','<<w.TopRightStyle<<','<<w.TopLeftPattern<<','<<w.TopRightPattern<<','<<w.BottomLeftPattern<<','<<w.BottomRightPattern<<','<<w.ObjSetTLStyle<<','<<w.ObjSetTRStyle<<','<<w.TopLeftDoor<<','<<w.TopRightDoor<<';';return out.str();};
 const auto graph=f.Snapshot(),architecture=walls();
 Need(object->PositionValid(object->Position(),object->Direction(),&f.Context).Status==Model::VMPlacementError::Success,"same-position query treated its own published wall reservation as foreign");
 Need(object->PositionValid(Pos(40,24,1),object->Direction(),&f.Context).Status!=Model::VMPlacementError::Success,"foreign occupied wall reservation was ignored");
 Probe preview(&f.Object);
 Entities::VMMultitileGroup previewGroup;
 preview.MultitileGroup=&previewGroup;
 previewGroup.AddObject(&preview);
 preview.GhostImage=true;
 preview.GhostOriginal=&f.Group;
 preview.SetValue(Model::VMStackObjectVariable::AllowedHeightFlags,1);
 preview.SetValue(Model::VMStackObjectVariable::PlacementFlags,int16_t(VMPlacementFlags::OnTerrain));
 preview.SetValue(Model::VMStackObjectVariable::WallPlacementFlags,int16_t(WallPlacementFlags::WallRequiredInFront));
 preview.SetValue(Model::VMStackObjectVariable::ExclusivePlacementFlags,2);
 Need(preview.PositionValid(object->Position(),object->Direction(),&f.Context).Status==Model::VMPlacementError::Success,
      "move preview treated its own wall reservation as foreign");
 Need(preview.PositionValid(object->Position(),neighbor->Direction(),&f.Context).Status==Model::VMPlacementError::MustBeAgainstUnusedWall,
      "move preview ignored a different wall reservation on the same tile");
 preview.GhostOriginal=nullptr;
 Need(preview.PositionValid(object->Position(),object->Direction(),&f.Context).Status==Model::VMPlacementError::MustBeAgainstUnusedWall,
      "new object preview ignored an occupied wall");
 Need(f.Snapshot()==graph&&walls()==architecture,"wall placement queries mutated hierarchy or live architecture");
 preview.SetValue(Model::VMStackObjectVariable::ExclusivePlacementFlags,0);
 Need(preview.PositionValid(object->Position(),object->Direction(),&f.Context).Status==Model::VMPlacementError::Success,
      "a wall-required fitting can share an exclusive object's wall");
 // A fitting on the same side neither adds nor clears the exclusive
 // reservation. Use the live neighbor rather than a ghost for publication.
 neighbor->SetWallUse(arch,false);
 neighbor->Direction(object->Direction());
 neighbor->SetValue(Model::VMStackObjectVariable::ExclusivePlacementFlags,0);
 neighbor->SetWallUse(arch,true);
 neighbor->SetWallUse(arch,false);
 Need(arch->GetWall(1,1,1).OccupiedWalls==own.OccupiedWalls,
      "removing a nonexclusive fitting cleared its neighbor's reservation");
 arch->SetWall(1,1,1,wall);
 neighbor->SetWallUse(arch,true);
 Need(arch->GetWall(1,1,1).OccupiedWalls==0,
      "a nonexclusive fitting reserved a required wall");
 preview.SetValue(Model::VMStackObjectVariable::ExclusivePlacementFlags,2);
 Need(preview.PositionValid(object->Position(),object->Direction(),&f.Context).Status==Model::VMPlacementError::Success,
      "an exclusive item can use a wall shared by a nonexclusive fitting");
}
static void RequiredWallReservationBits(){
 using FSO::LotView::Model::WallSegments;
 Fixture f;auto* object=f.Make();
 object->Direction(FSO::LotView::Model::Direction::NORTH);
 f.Put(object);
 auto* view=new FSO::LotView::Components::ObjectComponent(&f.Object);
 object->WorldUI.reset(view);
 object->SetValue(Model::VMStackObjectVariable::AllowedHeightFlags,1);
 object->SetValue(Model::VMStackObjectVariable::PlacementFlags,int16_t(VMPlacementFlags::OnTerrain));
 object->SetValue(Model::VMStackObjectVariable::WallPlacementFlags,int16_t(
     WallPlacementFlags::WallRequiredInFront | WallPlacementFlags::WallNotAllowedOnRight));
 object->SetValue(Model::VMStackObjectVariable::ExclusivePlacementFlags,2);
 auto* arch=f.Context.Architecture();
 auto wall=arch->GetWall(1,1,1);
 wall.Segments=WallSegments::TopRight;
 wall.TopRightStyle=1;
 arch->SetWall(1,1,1,wall);
 object->SetWallUse(arch,true);
 Need(arch->GetWall(1,1,1).OccupiedWalls==int(WallSegments::TopRight),
      "prohibited side became a wall reservation");
 Need(view->AdjacentWall==int(WallSegments::TopRight),
      "visible attachment included a prohibited side");

 // Another fixture can own a different face when checking a rotated move.
 wall.Segments|=WallSegments::BottomRight;
 wall.OccupiedWalls=WallSegments::TopRight|WallSegments::BottomRight;
 arch->SetWall(1,1,1,wall);
 Need(object->PositionValid(object->Position(),FSO::LotView::Model::Direction::EAST,&f.Context).Status==
      Model::VMPlacementError::MustBeAgainstUnusedWall,
      "rotated move ignored a reservation on another face");
 object->SetWallUse(arch,false);
 Need(arch->GetWall(1,1,1).OccupiedWalls==int(WallSegments::BottomRight),
      "unplacement cleared a reservation on another face");
 object->SetValue(Model::VMStackObjectVariable::WallPlacementFlags,
     int16_t(WallPlacementFlags::WallNotAllowedOnRight));
 object->SetWallUse(arch,true);
 Need(view->AdjacentWall==0&&arch->GetWall(1,1,1).OccupiedWalls==int(WallSegments::BottomRight),
      "a restriction-only object kept a stale face attachment");
}
static void PreservedViewExtent(){
 Fixture f;auto* owner=f.Make(2);auto* child=f.Make();f.Put(owner);f.Put(child,owner,0);const auto source=f.Context.TS1CaptureHierarchy();
 owner->PublishTS1PhysicalSlots({child});auto copy=source;f.Context.TS1PublishHierarchy(std::move(copy),true);
 Need(owner->Contained.size()==2&&owner->GetSlot(0)==child&&owner->GetSlot(1)==nullptr,"preserved physical view did not grow to source vector extent");
 owner->PublishTS1PhysicalSlots({child,nullptr,child});const auto rawParent=child->Container;const auto rawSlot=child->ContainerSlot;copy=source;
 Reject([&]{f.Context.TS1PublishHierarchy(std::move(copy),true);},"publication discarded a cached occupant beyond source extent");
 Need(owner->Contained.size()==3&&owner->GetSlot(2)==child&&child->Container==rawParent&&child->ContainerSlot==rawSlot,"rejected physical view normalization changed cached pointers");
}
static void SourceMetadataConsumers(){
 Fixture f;
 auto* source=new SLOT();source->ChunkID=0;source->ChunkProcessed=true;
 SLOTItem low;low.Type=0;low.SourceRowIndex=1;low.RawHeight=2;low.Height=9;low.PhysicalCapacity=100;low.PhysicalFlags=0;
 SLOTItem high=low;high.SourceRowIndex=3;high.RawHeight=4;high.PhysicalCapacity=200;high.PhysicalFlags=16;
 source->Slots[0]={low,high};f.Iff.AddChunk(source);
 auto* table=f.Make();
 Need(table->GetSlotHeight(0)==2&&table->GetSlotHeight(1)==4,"real height consumer reused the first resource row or legacy routing Height");
 Need(table->GetSlotHeight(-1)==-1&&table->GetSlotHeight(2)==-1,"source height consumer admitted an invalid physical coordinate");
 const auto* metadata=f.Context.TS1SourceSlotMetadata(table,2);
 Need(metadata&&metadata->ResourceRow==3&&metadata->Capacity==200&&metadata->Flags==16&&metadata->Offset.Z==4.05f,"resource physical metadata lost global ordinal/capacity/flags/source height normalization");
 table->SetValue(Model::VMStackObjectVariable::SlotCount,99);
 Need(f.Context.TS1SourceVectorExtent(table)==3&&table->GetSlotHeight(1)==4,"literal raw slot-count write changed the constructor metadata domain");
 auto state=f.Context.TS1CaptureHierarchy();state.Records.at(table->ObjectID).Node.Slots.resize(5,0);f.Context.TS1PublishHierarchy(std::move(state),true);
 const auto* added=f.Context.TS1SourceSlotMetadata(table,4);
 Need(added&&added->Height==0&&added->Capacity==50&&added->Flags==0&&added->ResourceRow==-1,"saved suffix did not grow with untouched default metadata");
 VMAvatar person(&f.Object);Entities::VMMultitileGroup personGroup;person.MultitileGroup=&personGroup;personGroup.AddObject(&person);f.Machine.AddEntity(&person);person.Thread=std::make_unique<VMThread>(&f.Context,&person,16);
 Need(person.GetSlotHeight(0)==2&&person.GetSlotHeight(1)==4&&person.GetSlotHeight(2)==6&&person.GetSlotHeight(3)==0,"person metadata was hardcoded to five slots or shifted existing resource slots");
 const auto* source2=f.Context.TS1SourceSlotMetadata(&person,2);const auto* head=f.Context.TS1SourceSlotMetadata(&person,4);
 Need(source2&&!(source2->Flags&2)&&head&&(head->Flags&2)&&head->BoneName=="HEAD","resource rows were ignored when resolving the appended head slot");
 f.Machine.RemoveEntity(&person);
}
static void ClassicGridWithDeletedObject() {
    using Persistence = FSO::SimAntics::Engine::Utils::VMTS1HierarchyPersistence;
    Fixture f;
    auto* object = f.Make();
    f.Put(object);
    auto* grid = new ARRY;
    grid->ChunkID = 3;
    grid->ChunkProcessed = true;
    grid->Width = grid->Height = 8;
    grid->Type = ARRYType::Objects;
    grid->Data.assign(128, 0);
    grid->Data[0] = 42;
    grid->Data[18] = uint8_t(object->ObjectID);
    f.Iff.AddChunk(grid);
    OBJM objects;
    objects.ChunkParent = &f.Iff;
    objects.ObjectData[object->ObjectID];
    const auto classic = Persistence::TileHeadSource::ClassicLot;
    auto import = [&] { return Persistence::Stage(f.Machine, objects, true, classic); };

    Reject([&] { Persistence::Stage(f.Machine, objects); }, "checkpoint admitted a missing tile head");
    const auto state = import();
    Need(state.TileHeads[0][0] == 0 && state.TileHeads[0][9] == object->ObjectID && grid->Data[0] == 42,
         "classic import changed source bytes or lost a live tile head");
    objects.IDToOBJTMap.emplace(42, 1);
    Reject(import, "classic import discarded a tile head present in the identity map");
    objects.IDToOBJTMap.erase(42);
    objects.ObjectData[42];
    Reject(import, "classic import discarded a tile head present in the object records");
    objects.ObjectData.erase(42);
    grid->Data[1] = 0x80;
    Reject(import, "classic import admitted an invalid signed tile head");
}
static void AdjacentRoomAndTileHead() {
    Fixture f;
    const size_t room = size_t(Model::VMStackObjectVariable::Room);
    const auto place = [&](int x, int y, int level, int roomId) {
        auto* object = f.Make();
        object->Position(Pos::FromBigTile(x,y,int8_t(level)));
        object->ObjectData[room] = int16_t(roomId);
        f.Put(object);
        return object;
    };
    auto* anchor = place(3,3,1,10);
    auto* behindHead = place(4,3,1,10);
    auto* east = place(4,3,1,10);
    auto* south = place(3,4,1,10);
    auto* west = place(2,3,1,10);
    auto* north = place(3,2,1,10);
    auto* upstairs = place(4,3,2,10);
    auto* diagonal = place(5,5,1,10);
    Need(f.Context.TS1SourceSlot(east,0)==behindHead,"test requires a linked head and successor");

    VMStackFrame frame;
    frame.Thread = anchor->Thread.get();
    frame.Caller = frame.Callee = anchor;
    frame.Locals = {anchor->ObjectID};
    Primitives::VMSetToNext primitive;
    Primitives::VMSetToNextOperand search;
    search.SearchType(Primitives::VMSetToNextSearchType::ObjectAdjacentToObjectInLocal);
    search.TargetOwner = Scopes::VMVariableScope::StackObjectID;
    const auto step = [&](VMEntity* cursor, VMEntity* expected) {
        frame.StackObject = cursor;
        frame.StackObjectRawID = cursor ? cursor->ObjectID : 0;
        const auto result = primitive.Execute(&frame,&search);
        Need(result==(expected?VMPrimitiveExitCode::GOTO_TRUE:VMPrimitiveExitCode::GOTO_FALSE) &&
             frame.StackObject==(expected?expected:cursor),"adjacent search returned the wrong head or lost the cursor");
    };
    step(nullptr,east);
    step(east,south);
    step(south,west);
    step(west,north);
    step(north,nullptr);
    step(anchor,nullptr);
    step(upstairs,south);
    step(diagonal,south);
    search.TargetOwner = Scopes::VMVariableScope::Temps;
    frame.Thread->TempRegisters[0] = 32767;
    Need(primitive.Execute(&frame,&search)==VMPrimitiveExitCode::GOTO_TRUE &&
         frame.Thread->TempRegisters[0]==east->ObjectID,"missing cursor did not begin at the first direction");
    search.TargetOwner = Scopes::VMVariableScope::StackObjectID;
    east->ObjectData[room] = 11;
    step(nullptr,south);
    south->ObjectData[room] = 11;
    step(nullptr,west);
    auto* edge = place(0,3,1,10);
    auto* edgeNorth = place(0,2,1,10);
    frame.Locals = {edge->ObjectID};
    step(nullptr,edgeNorth);
    frame.Locals = {0};
    Reject([&] { primitive.Execute(&frame,&search); }, "adjacent search accepted a missing anchor");
    frame.Locals = {};
    Reject([&] { primitive.Execute(&frame,&search); }, "adjacent search accepted an invalid local index");
}
int main(){try{for(auto test:{TilePromotion,BoundaryTileRemoval,LegacyTileSuccessor,InvalidRequestRemovesOnly,DetachVersusLift,PhysicalAndRawIndependence,InvalidDestinationAtomicity,FailedGroupMovePreservesChain,BuildHistoryPlacementPublication,SandboxIdentityIsolation,SourceDFSAndNumericScope,PublicUnplaceAndDelete,OwnWallReservationQuery,RequiredWallReservationBits,PreservedViewExtent,SourceMetadataConsumers,ClassicGridWithDeletedObject,AdjacentRoomAndTileHead})test();std::cout<<"TS1 hierarchy runtime contract passed\n";return 0;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
