// SPDX-License-Identifier: MPL-2.0
// Synthetic calls through real FindLocationFor and VMAvatar::Tick. No assets,
// world clock, authored NPC deletion or gameplay outcome is manufactured.
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMStackFrame.h"
#include "simantics/primitives/VMFindLocationFor.h"
#include "files/formats/iff/IffFile.h"
#include "vitaboy/SimAvatar.h"
#include "world/World.h"
#include <cstdio>
#include <stdexcept>
using namespace FSO::SimAntics;
using namespace FSO::SimAntics::Engine;
using namespace FSO::SimAntics::Model;
using namespace FSO::LotView::Model;
using namespace FSO::Files::Formats::IFF;
static void check(bool ok,const char* why) { if(!ok) throw std::runtime_error(why); std::printf("PASS %s\n",why); }
int main(){try{
 VM::UseWorld(false); VMContext ctx(nullptr); VM vm(&ctx,nullptr); vm.TS1=true; vm.GlobalState.assign(38,0);
 ctx.Architecture(std::make_unique<VMArchitecture>(8,8,nullptr,&ctx));
 ctx.Architecture()->Rooms[0].Map.assign(64,0); ctx.RoomInfo.resize(1);
 ctx.RebuildEnvironmentGeometry();
 IffFile iff; FSO::Content::GameObjectResource resource(&iff,nullptr,nullptr,"offlot-fixture",true);
 Chunks::OBJD definition; definition.StackSize=8;
 FSO::Content::GameObject object; object.OBJ=&definition; object.Resource=&resource;
 VMAvatar actor(&object);
 Entities::VMMultitileGroup actorGroup; actorGroup.AddObject(&actor); actor.MultitileGroup=&actorGroup;
 actor.Thread=std::make_unique<VMThread>(&ctx,&actor,8); actor.Thread->IsCheck=true;
 actor.SetValue(VMStackObjectVariable::PlacementFlags,int16_t(VMPlacementFlags::OnTerrain));
 // A valid recovery target makes the old unconditional mailbox branch fail this test.
 Chunks::OBJD mailboxDef; mailboxDef.GUID=0xEF121974;
 FSO::Content::GameObject mailboxObject; mailboxObject.OBJ=&mailboxDef; mailboxObject.Resource=&resource;
 VMGameObject mailbox(&mailboxObject,nullptr); mailbox.Position(LotTilePos(56,56,1));
 Entities::VMMultitileGroup mailboxGroup; mailboxGroup.AddObject(&mailbox); mailbox.MultitileGroup=&mailboxGroup;
 vm.AddEntity(&mailbox); vm.AddEntity(&actor);
 VMStackFrame frame; frame.Caller=&actor; frame.Callee=&actor; frame.StackObject=&actor; frame.Thread=actor.Thread.get();
 Primitives::VMFindLocationFor primitive; Primitives::VMFindLocationForOperand out; out.Mode=1;
 for (int household:{0,1}) {
  actor.PersistID=household;
  actor.Visitor=household==0;
  actor.Position(LotTilePos(40,40,1));
  check(primitive.Execute(&frame,&out)==VMPrimitiveExitCode::GOTO_TRUE,"authored mode1 accepts off-lot transition");
  actor.Tick(); actor.Tick();
  check(actor.Position()==LotTilePos::OUT_OF_WORLD&&!actor.Dead,"TS1 off-lot service/visitor or resident remains outside and alive");
 }
 frame.StackObject=&actor;
 // The existing placement producer remains responsible for legitimate arrival.
 check(Primitives::VMFindLocationFor::FindLocationFor(&actor,&mailbox,&ctx),"explicit arrival producer still places avatar");
 auto arrived=actor.Position(); actor.Tick();
 check(actor.Position()==arrived,"TS1 tick preserves legitimate in-world arrival");
 // A script asking for an editable spot cannot use its sidewalk reference.
 auto& area=ctx.Architecture()->FineBuildableArea;
 area.assign(64,false);
 area[2*8+2]=true;
 area[2*8+3]=true;
 ctx.Architecture()->BuildableFloors=2;
 frame.Caller=&mailbox;
 Primitives::VMFindLocationForOperand around;
 around.Mode=0;
 around.UserEditableTilesOnly(true);
 check(primitive.Execute(&frame,&around)==VMPrimitiveExitCode::GOTO_TRUE && actor.Position()==LotTilePos(56,40,1),
       "editable-only search skips the reference tile and checks the northern yard tile before northwest");
 area[3*8+2]=true;
 check(primitive.Execute(&frame,&around)==VMPrimitiveExitCode::GOTO_TRUE && actor.Position()==LotTilePos(40,56,1),
       "default placement checks the western tile first when west and north are both available");
 area[3*8+2]=false;
 area[2*8+2]=false;
 area[2*8+3]=false;
 check(primitive.Execute(&frame,&around)==VMPrimitiveExitCode::GOTO_FALSE && actor.Position()==LotTilePos(40,56,1),
       "room fallback preserves the editability restriction and leaves the object where it was");
 mailbox.Position(LotTilePos(8,8,1));
 area[6*8+6]=true;
 check(primitive.Execute(&frame,&around)==VMPrimitiveExitCode::GOTO_TRUE && actor.Position()==LotTilePos(104,104,1),
       "placement from an edge reference reaches an editable tile after skipping earlier outside candidates");
 mailbox.Position(LotTilePos(56,56,1));
 area[6*8+6]=false;
 around.UserEditableTilesOnly(false);
 check(primitive.Execute(&frame,&around)==VMPrimitiveExitCode::GOTO_TRUE,
       "an unrestricted placement keeps the authored fallback available");
 // Leave both sides of the portal open while the center remains unavailable.
 around.Mode=3;
 around.UserEditableTilesOnly(true);
 mailbox.Position(LotTilePos(57,55,1));
 mailbox.Direction(Direction::SOUTH);
 actor.Direction(Direction::EAST);
 area[2*8+3]=area[4*8+3]=true;
 check(primitive.Execute(&frame,&around)==VMPrimitiveExitCode::GOTO_TRUE &&
       actor.Position()==LotTilePos(56,72,1) && actor.Direction()==Direction::EAST,
       "axial placement uses the positive centered tile first and keeps the placed facing");
 ctx.Architecture()->Rooms[0].Map[4*8+3]=1;
 check(primitive.Execute(&frame,&around)==VMPrimitiveExitCode::GOTO_TRUE && actor.Position()==LotTilePos(56,40,1),
       "axial placement stays in the reference room");
 ctx.Architecture()->Rooms[0].Map[4*8+3]=0;
 around.Mode=4;
 area[3*8+2]=area[3*8+4]=true;
 check(primitive.Execute(&frame,&around)==VMPrimitiveExitCode::GOTO_TRUE &&
       actor.Position()==LotTilePos(72,56,1) && actor.Direction()==Direction::EAST,
       "lateral placement uses the perpendicular axis and preserves facing");

 FSO::LotView::World world;
 ctx.World = &world;
 ctx.Architecture(std::make_unique<VMArchitecture>(48,48,nullptr,&ctx));
 ctx.Architecture()->Rooms[0].Map.assign(48*48,0);
 ctx.RebuildEnvironmentGeometry();
 mailbox.Position(LotTilePos(440,744,1));
 frame.Locals = {mailbox.ObjectID};
 Primitives::VMFindLocationForOperand wander;
 wander.Mode = 5;
 wander.UseLocalAsRef(true);
 wander.AllowIntersection(true);
 // The known DVD seed draws offsets -40 and -8 from the authored reference.
 ctx.RandomSeed = 1111785379;
 check(primitive.Execute(&frame,&wander)==VMPrimitiveExitCode::GOTO_TRUE &&
       actor.Position()==LotTilePos(408,744,1) && actor.Direction()==Direction::EAST &&
       ctx.RandomSeed==2179104345, "random placement centers the DVD draws and preserves facing");
 ctx.RandomSeed = 1111785379;
 world.State.Rotation(FSO::LotView::WorldRotation::TopRight);
 check(primitive.Execute(&frame,&wander)==VMPrimitiveExitCode::GOTO_TRUE &&
       actor.Position()==LotTilePos(744,616,1) && ctx.RandomSeed==2179104345,
       "random placement uses the rotated lot bounds and then local tile coordinates");
 ctx.World = nullptr;

 frame.Caller=&actor;
 primitive.Execute(&frame,&out); vm.TS1=false; actor.Tick();
 check(actor.Position()!=LotTilePos::OUT_OF_WORLD,"nonTS1 mailbox recovery retains its existing behavior");
 vm.Entities.clear(); std::puts("off-lot presence contract passed"); return 0;
}catch(const std::exception& e){std::fprintf(stderr,"off-lot presence contract: %s\n",e.what());return 1;}}
