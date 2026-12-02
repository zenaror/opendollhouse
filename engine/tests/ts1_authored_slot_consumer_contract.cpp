// SPDX-License-Identifier: MPL-2.0
// Source-derived generic authored SLOT consumer contracts. Real VM placement,
// rooms, H4, tile-head lookup and RNG; no renderer, VM tick or game assets.
#include "simantics/engine/VMTS1RelativePosition.h"
#include "simantics/engine/VMSlotParser.h"
#include "simantics/engine/VMRoutingFrame.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/translator/VMRoutine.h"
#include "simantics/primitives/VMExpression.h"
#include "simantics/primitives/VMGotoRelativePosition.h"
#include "simantics/primitives/VMSleep.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/model/VMArchitectureTerrain.h"
#include "common/TS1/TS1Random.h"
#include "content/ContentManager.h"
#include "content/WorldFloorProvider.h"
#include "world/model/Blueprint.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace FSO::SimAntics;
using namespace FSO::SimAntics::Engine;
using namespace FSO::SimAntics::Primitives;
using namespace FSO::SimAntics::Model;
using namespace FSO::Files::Formats::IFF;
using namespace FSO::Files::Formats::IFF::Chunks;
using FSO::LotView::Model::LotTilePos;
using FSO::LotView::Model::Direction;


static int checks=0;
static void check(bool ok,const std::string& label) {
    ++checks;
    if (!ok) throw std::runtime_error(label);
}
// Observe the virtual footprint hook reached through the REAL PositionValid /
// GetAvatarPlace consumer. Keep its real footprint and placement result.
class ObservedAvatar final : public VMAvatar {
public:
    struct Observation { VMEntity::DirectionT DirectionArgument; float Radians; int Extension; std::array<int,4> Bounds; };
    std::vector<Observation> Placement;
    explicit ObservedAvatar(FSO::Content::GameObject* object) : VMAvatar(object) {}
    std::unique_ptr<FSO::SimAntics::Model::Routing::VMObstacle> GetObstacle(const LotTilePos& p,VMEntity::DirectionT d) override {
        auto result=VMAvatar::GetObstacle(p,d);
        Placement.push_back({d,RadianDirection(),GetPersonData(VMPersonDataVariable::FootprintExtension),
            {result->x1,result->y1,result->x2,result->y2}});
        return result;
    }
};

struct Fixture {
    VMContext Context{nullptr};
    VM Machine{&Context,nullptr};
    IffFile Iff;
    FSO::Content::GameObjectResource Resource{&Iff,nullptr,nullptr,"relative-contract",true};
    OBJD Definition;
    FSO::Content::GameObject Object;
    Entities::VMMultitileGroup ActorGroup,TargetGroup,WallObjectGroup;
    std::unique_ptr<ObservedAvatar> Actor;
    std::unique_ptr<VMGameObject> Target,WallObject;
    std::vector<uint8_t> PackedHeights=std::vector<uint8_t>(64u*64u*4u,0);
    static constexpr int Width=8,Center=72;
    explicit Fixture(FSO::LotView::Model::Blueprint* blueprint = nullptr) {
        Machine.TS1=true;
        Context.Architecture(std::make_unique<VMArchitecture>(Width,Width,blueprint,&Context));
        // The FreeSO routing map deliberately has a different ID. The source
        // contract consults the canonical room map for candidate admission/cap.
        Context.Architecture()->Rooms[0].Map.assign(Width*Width,0);
        Context.RoomInfo.resize(1);
        Context.RebuildEnvironmentGeometry();
        Context.EnvironmentMaps.resize(1);
        Context.EnvironmentMaps[0].assign(Width*Width,0x00010001u);
        Context.EnvironmentRooms.resize(3);
        Context.SpatialTileHeads[0].assign(Width*Width,0);
        check(Context.Architecture()->Terrain->SetTS1HeightSource(PackedHeights),"fixture installs packed H4 source");
        Definition.GUID=0x12345678;
        Object.OBJ=&Definition;Object.GUID=Definition.GUID;Object.Resource=&Resource;
        Actor=std::make_unique<ObservedAvatar>(&Object);
        Target=std::make_unique<VMGameObject>(&Object,nullptr);
        WallObject=std::make_unique<VMGameObject>(&Object,nullptr);
        Actor->MultitileGroup=&ActorGroup;ActorGroup.AddObject(Actor.get());
        Target->MultitileGroup=&TargetGroup;TargetGroup.AddObject(Target.get());
        WallObject->MultitileGroup=&WallObjectGroup;WallObjectGroup.AddObject(WallObject.get());
        Machine.AddEntity(Actor.get());Machine.AddEntity(Target.get());Machine.AddEntity(WallObject.get());
        Actor->Thread=std::make_unique<VMThread>(&Context,Actor.get(),16);
        Target->Thread=std::make_unique<VMThread>(&Context,Target.get(),16);
        WallObject->Thread=std::make_unique<VMThread>(&Context,WallObject.get(),16);
        //These are passable geometry markers until a control explicitly makes
        //WallObject a chair. Register source numeric bounds and tile ownership
        //without introducing unrelated blocking objects at the target center.
        Target->SetFlag(VMEntityFlags::AllowPersonIntersection,true);
        WallObject->SetFlag(VMEntityFlags::AllowPersonIntersection,true);
        position(*Actor,24,24);position(*Target,Center,Center);position(*WallObject,Center,Center);
        Actor->SetValue(VMStackObjectVariable::PlacementFlags,int16_t(VMPlacementFlags::OnTerrain));
        Actor->SetPersonData(VMPersonDataVariable::RouteFootprintMask,8);
        Actor->RadianDirection(0.1234567f);
        Context.RandomSeed=3;
    }
    std::vector<VMFindLocationResult> find(SLOTItem& slot) {
        VMSlotParser parser(&slot);
        return parser.FindAvaliableLocations(Target.get(),&Context,Actor.get());
    }
    void position(VMEntity& entity,int x,int y) {
        entity.PrePositionChange(&Context);
        entity.Position(LotTilePos(int16_t(x),int16_t(y),1));
        entity.PositionChange(&Context,true);
    }
    void wall(int x,int y,uint8_t bits) {
        Context.Architecture()->Walls[0][size_t(y)*Width+x].Segments=static_cast<FSO::LotView::Model::WallSegments>(bits);
    }
};

static SLOTItem authored(int flags=1,int minimum=16,int maximum=32) {
    SLOTItem slot;slot.Type=3;slot.Rsflags=SLOTFlags(flags);slot.Standing=1;
    slot.MinProximity=minimum;slot.MaxProximity=maximum;slot.OptimalProximity=minimum;
    slot.Resolution=16;slot.Gradient=.1875f;slot.Facing=SLOTFacing::FaceAnywhere;
    return slot;
}

static void waterSupport() {
    Fixture f;
    auto& arch = *f.Context.Architecture();
    const auto target = f.Target->Position();
    const auto cell = arch.GetOffset(target.TileX(), target.TileY());
    arch.TS1WaterTiles.assign(Fixture::Width * Fixture::Width, -1);
    arch.TS1PoolTiles.assign(arch.TS1WaterTiles.size(), 0);
    arch.TS1FloorPresent[0].assign(arch.TS1WaterTiles.size(), 0);
    arch.TS1WaterTiles[cell] = 15;
    arch.Floors[0][cell].Pattern = 65534;

    auto point = authored(0);
    check(f.find(point).empty(), "ordinary pond water rejects the walking goal");
    // The marker is below another entity in the source chain on this tile.
    f.Target->SetValue(VMStackObjectVariable::Flags, 0x1010);
    check(f.find(point).size() == 1, "authored pond support admits the exact walking goal");
    check(arch.Floors[0][cell].Pattern == 65534, "placement leaves the drawing layer intact");

    arch.TS1WaterTiles[cell] = -1;
    check(f.find(point).empty(), "a drawing sentinel by itself grants no walking support");
    arch.TS1WaterTiles[cell] = 15;
    arch.TS1PoolTiles[cell] = 1;
    check(f.find(point).empty(), "underlying pool restrictions also apply below the pond drawing");
    arch.Floors[0][cell].Pattern = 65535;
    check(f.find(point).empty(), "pond support does not bypass pool restrictions");
}

static void editedPondSupport() {
    FSO::LotView::Model::Blueprint view(Fixture::Width, Fixture::Width);
    Fixture f(&view);
    auto& arch = *f.Context.Architecture();
    arch.TS1WaterTiles.assign(Fixture::Width * Fixture::Width, -1);
    const auto position = f.Target->Position();
    const auto x = position.TileX(), y = position.TileY();
    const auto cell = arch.GetOffset(x, y), east = arch.GetOffset(x + 1, y);
    const auto north = arch.GetOffset(x, y - 1);
    arch.UpdateBuildableArea(st::Rectangle(1, 1, 6, 6), 2);
    auto& floors = FSO::Content::Content::Get()->WorldFloors->Entries;
    const bool insertedPond = floors.try_emplace(65534).second;
    floors.at(65534).Price = 15;
    VMArchitectureCommand stroke;
    stroke.Type = VMArchitectureCommandType::FLOOR_RECT;
    stroke.level = 1;
    stroke.pattern = 65534;
    stroke.x = x + 1;
    stroke.y = y;
    std::vector<VMArchitectureCommand> commands{stroke};
    arch.SimulateCommands(commands, true, true);
    check(arch.VisFloors[0][east].Pattern == 65534 && arch.TS1WaterTiles[east] == -1 &&
          arch.GetFloor(x + 1, y, 1).Pattern == 0, "pond preview does not publish water to routing");
    check(view.TerrainPondShapes != &arch.TS1WaterTiles && view.TerrainPondShapes->at(east) == 0,
          "the renderer sees the preview's isolated pond");
    std::vector<VMArchitectureCommand> empty;
    arch.SimulateCommands(empty, true, true);
    check(view.TerrainPondShapes == &arch.TS1WaterTiles, "discarding the preview restores the saved pond layer");

    check(arch.SetFloor(x, y, 1, {65534}, true) && arch.TS1WaterTiles[cell] == 0,
          "committing an isolated pond publishes its zero mask");
    arch.TS1WaterTiles[cell] = 4;
    arch.SimulateCommands(commands, true, true);
    check(view.TerrainPondShapes->at(cell) == 12 && view.TerrainPondShapes->at(east) == 2 &&
          arch.TS1WaterTiles[cell] == 4 && arch.TS1WaterTiles[east] == -1,
          "the preview connects its new pond without rebuilding other authored edges");
    arch.SimulateCommands(empty, true, true);
    arch.TS1WaterTiles[cell] = 0;
    auto point = authored(0);
    check(f.find(point).empty(), "fresh pond without a support blocks the walking goal");
    f.Target->SetValue(VMStackObjectVariable::Flags, 0x1010);
    check(f.find(point).size() == 1, "walking support works before saving a new pond");

    arch.RunCommands(commands, false, true);
    arch.SetFloor(x, y - 1, 1, {65534}, true);
    check(arch.TS1WaterTiles[cell] == 9 && arch.TS1WaterTiles[east] == 2 && arch.TS1WaterTiles[north] == 4,
          "committed edges update both pond cells with the authored direction bits");
    arch.SetFloor(x, y, 1, {0}, true);
    check(arch.TS1WaterTiles[cell] == -1 && arch.TS1WaterTiles[east] == 0 && arch.TS1WaterTiles[north] == 0,
          "draining clears its raw cell and only the connections to it");

    const bool insertedFloor = floors.try_emplace(42).second;
    floors.at(42).Price = 27;
    stroke.x = 2;
    stroke.y = 3;
    commands = {stroke};
    arch.SetFloor(2, 3, 1, {42}, true);
    check(arch.RunCommands(commands, false, true) == 15 && arch.GetFloor(2, 3, 1).Pattern == 65534,
          "pond over paving costs full water price with no floor refund");
    check(arch.RunCommands(commands, false, true) == 0, "already wet cells cost nothing to paint again");
    commands.front().Type = VMArchitectureCommandType::POND_DELETE;
    check(arch.RunCommands(commands, false, true) == 0 && arch.GetFloor(2, 3, 1).Pattern == 42,
          "pond eraser costs nothing and exposes the exact saved floor");

    auto rim = arch.TS1PoolRim;
    rim.resize(Fixture::Width * Fixture::Width);
    rim[arch.GetOffset(2, 3)] = 1;
    arch.RestoreTS1PoolRim(rim);
    commands = {stroke};
    check(arch.RunCommands(commands, false, true) == 0 && arch.GetFloor(2, 3, 1).Pattern == 42,
          "pond over a dry pool rim is refused without changing the floor");
    rim[arch.GetOffset(2, 3)] = 0;
    arch.RestoreTS1PoolRim(rim);
    using FSO::LotView::Model::WallSegments;
    f.wall(2, 3, uint8_t(WallSegments::HorizontalDiag));
    check(arch.RunCommands(commands, false, true) == 0 && arch.GetFloor(2, 3, 1).Pattern == 42 &&
          arch.GetWall(2, 3, 1).Segments == WallSegments::HorizontalDiag,
          "pond over a diagonal wall is refused without changing either layer");
    if (insertedFloor) floors.erase(42);
    if (insertedPond) floors.erase(65534);
}

static void pointAndMetadata() {
    Fixture f;auto slot=authored(0);slot.Offset=st::Vector3(.75f,1.25f,99.f);
    slot.MinProximity=slot.MaxProximity=slot.OptimalProximity=0;slot.Resolution=0;
    slot.Height=8;slot.SnapTargetSlot=1;
    const auto got=f.find(slot);
    check(got.size()==1 && got[0].Position==LotTilePos(72,73,1) && got[0].Score==100,
        "raw point branch truncates after center, ignores region domain and preserves caller level");
    f.Target->Direction(Direction::EAST);
    const auto east=f.find(slot);
    check(east.size()==1 && east[0].Position==LotTilePos(70,72,1),
        "cardinal2 truncates original localX before exchanging float axes");
    slot.Rsflags=SLOTFlags(0x200);
    const auto absolute=f.find(slot);
    check(absolute.size()==1 && absolute[0].Position==LotTilePos(72,73,1),
        "Absolute also affects source low-mask-zero point branch");
    slot=authored(1,0,32);
    check(f.find(slot).empty(),"authored region min0 is rejected without managed normalization");
    slot=authored(1|0x200,16,16);slot.Facing=SLOTFacing(2);f.Actor->Placement.clear();
    const auto faced=f.find(slot);
    check(faced.size()==1 && faced.front().RadianDirection==float(M_PI),
        "final facing uses actual target heading even when Absolute changes search orientation");
    check(!f.Actor->Placement.empty() && f.Actor->Placement.back().DirectionArgument==Direction::EAST,
        "temporary collision facing independently uses Absolute zero search base");
    slot=authored(0);slot.Facing=SLOTFacing::FaceAwayFromObject;
    const auto away=f.find(slot);
    check(away.size()==1 && away.front().RadianDirection==float(6*(M_PI/4)),
        "same-position point FaceAway adds opposite heading after target fallback");
}

static void admissionRows() {
    Fixture f;auto slot=authored(1,32,80);
    f.wall(2,2,8);
    const auto got=f.find(slot);
    check(got.size()==4,"wall status3 finishes every tangent of current radial row");
    for (size_t i=0;i<got.size();++i)
        check(got[i].Position==LotTilePos(int16_t(56+i*16),40,1),
            "wall status3 skips subsequent radial rows, retains source order");
    f.wall(2,2,0);
    f.Context.EnvironmentMaps[0][2*8+2]=0x00020002u;
    const auto differentRoom=f.find(slot);
    check(differentRoom.size()>got.size(),"room status2 does not terminate radial region");
    slot.Rsflags=SLOTFlags(1|0x800);
    const auto ignore=f.find(slot);
    check(!ignore.empty() && ignore.front().Position==LotTilePos(40,40,1),
        "IgnoreRooms admits distinct canonical room without target-wall filtering");
    f.Context.EnvironmentMaps[0][2*8+2]=0x00010001u;
    slot=authored(1,16,16);f.PackedHeights[(3*64+4)*4]=1;
    f.Context.Architecture()->Terrain->SetTS1HeightSource(f.PackedHeights);
    VMSlotParser altitude(&slot);
    check(altitude.FindAvaliableLocations(f.Target.get(),&f.Context,f.Actor.get()).empty() &&
        altitude.FailCode==FSO::SimAntics::Model::Routing::VMRouteFailCode::AltsDontMatch,"authored candidate enforces packed flat H4 gate and source failure12");
    slot.Rsflags=SLOTFlags(1|0x8000);
    check(f.find(slot).size()==1,"AllowDifferentAlts bypasses original H4 gate");

    Fixture diagonal;
    auto point=authored(0x8000);
    const auto target=diagonal.Target->Position();
    const auto tile=target.TileY()*Fixture::Width+target.TileX();
    diagonal.Context.EnvironmentMaps[0][tile]=0x00010002u;
    diagonal.wall(target.TileX(),target.TileY(),16);
    check(diagonal.Context.GetEnvironmentRoomAt(target)==1,
        "actor-position lookup resolves the split tile to the caller's room");
    diagonal.Actor->Placement.clear();
    check(diagonal.find(point).empty() && diagonal.Actor->Placement.empty(),
        "raw split room rejects an authored candidate before footprint checks");
    diagonal.position(*diagonal.Target,Fixture::Width*16-8,Fixture::Center);
    point.Rsflags=SLOTFlags(0x8800);
    check(diagonal.find(point).empty() && diagonal.Actor->Placement.empty(),
        "authored candidates never test a footprint in the outermost tile");
}

static void chairs() {
    Fixture f;auto slot=authored(1,16,32);slot.Standing=0;slot.Sitting=1;
    auto* chair=f.WallObject.get();chair->Direction(Direction::SOUTH);f.position(*chair,72,40);
    chair->SetValue(VMStackObjectVariable::Flags,0);
    f.Definition.ChairEntryFlags=2;chair->EntryPoints[26].ActionFunction=1;chair->Contained.resize(2);
    f.Context.TS1EnsureHierarchy(chair);
    f.Context.TS1HierarchyNodes[chair->ObjectID].Slots.resize(3);
    f.Context.SpatialTileHeads[0][2*8+4]=chair->ObjectID;
    const auto got=f.find(slot);
    check(got.size()==1 && got[0].Chair==chair && got[0].RouteEntryFlags==SLOTFlags::NORTH_EAST,
        "generic chair consumer finds independent neighbor1 through canonical tile head");
    check(got[0].Position==LotTilePos(56,56,1) && got[0].Score==132,
        "chair neighbor scores its radius but retains original cell destination");
    //Source1 is native physical0; physical1 must not select the occupant.
    chair->Contained[1]=f.Actor.get();
    f.Context.TS1HierarchyNodes[chair->ObjectID].Slots[1]=f.Target->ObjectID;
    VMSlotParser occupied(&slot);const auto blocked=occupied.FindAvaliableLocations(f.Target.get(),&f.Context,f.Actor.get());
    check(blocked.empty() && occupied.Blocker==f.Target.get() && occupied.FailCode==FSO::SimAntics::Model::Routing::VMRouteFailCode::DestChairOccupied,
        "occupied source1 chair slot rejects and records occupant with source failure9 priority");
    f.Context.TS1HierarchyNodes[chair->ObjectID].Slots[1]=f.Actor->ObjectID;
    check(f.find(slot).size()==1,"caller already occupying chair slot remains eligible");
    chair->Contained[1]=nullptr;f.Context.TS1HierarchyNodes[chair->ObjectID].Slots[1]=0;chair->SetValue(VMStackObjectVariable::Flags,16);
    check(f.find(slot).empty(),"tile-head object lookup excludes original flag16 objects");
    chair->SetValue(VMStackObjectVariable::Flags,6);
    check(f.find(slot).size()==1,"tile-head flags4+2 admit the original alternative object class");
    chair->SetValue(VMStackObjectVariable::Flags,0);f.Context.SpatialTileHeads[0][2*8+4]=0;
    check(f.find(slot).empty(),"coincident chair not in canonical tile chain is not invented by broad cache search");
    f.Context.SpatialTileHeads[0][2*8+4]=chair->ObjectID;
    slot.Standing=1;slot.Sitting=2;slot.Rsflags=SLOTFlags(0x55);slot.MaxProximity=48;
    auto all=f.find(slot);check(all.size()>8,"mixed chair ring exceeds canonical small-room cap");
    std::vector<VMFindLocationResult> expected;
    for (auto& entry:all) if (entry.Chair) { expected.push_back(entry);entry.Score=0; }
    const auto chairCount=expected.size();check(chairCount>0,"higher sitting weight probes chairs before fallback standing");
    uint64_t state=3;
    const size_t attempts=8>chairCount?8-chairCount:0;
    for (size_t draw=0;draw<attempts;++draw) {
        const size_t start=FSO::Common::TS1::RandomStep(state)%all.size();
        for (size_t i=start;i<all.size();++i) if (all[i].Score!=0) {
            expected.push_back(all[i]);all[i].Score=0;break;
        }
    }
    f.Context.EnvironmentRooms[1].Environment.HalfTiles=502;f.Context.RandomSeed=3;
    const auto reduced=f.find(slot);
    check(reduced.size()==expected.size() && f.Context.RandomSeed==state,
        "source cap retains all chairs first, draws only remaining slots and keeps forward holes");
    for (size_t i=0;i<reduced.size();++i)
        check(reduced[i].Position==expected[i].Position && reduced[i].Chair==expected[i].Chair && reduced[i].Score==expected[i].Score,
            "mixed chair reduction retains source order and associated entry identity");
}

static void currentChairCompletion() {
    Fixture f;
    f.Machine.TS1ObjectManagerOrderKnown = true;
    auto& chair = *f.WallObject;
    chair.Direction(Direction::SOUTH);
    f.position(chair, 72, 40);
    chair.SetValue(VMStackObjectVariable::Flags, 0);
    f.Definition.ChairEntryFlags = 2;
    chair.EntryPoints[26].ActionFunction = 1;
    chair.PublishTS1PhysicalSlots({nullptr});
    f.Context.TS1EnsureHierarchy(&chair);
    f.Context.TS1HierarchyNodes[chair.ObjectID].Slots.resize(2);
    f.Context.SpatialTileHeads[0][2 * Fixture::Width + 4] = chair.ObjectID;
    check(chair.PlaceInSlot(f.Actor.get(), 0, true, &f.Context), "seat the actor in the authored chair");
    f.Actor->SetPersonData(VMPersonDataVariable::Posture, 1);
    auto slot = authored(1, 16, 32);
    slot.Standing = 0;
    slot.Sitting = 1;
    auto& thread = *f.Actor->Thread;
    VMRoutine routine;
    routine.Instructions.resize(3);
    routine.Instructions[0].Opcode = 45;
    routine.Instructions[0].TruePointer = 1;
    routine.Instructions[0].FalsePointer = 2;
    routine.Instructions[1].Opcode = 0;
    routine.Instructions[1].Operand = std::make_unique<VMSleepOperand>();
    auto frame = std::make_shared<VMStackFrame>();
    frame->Thread = &thread;
    frame->Routine = &routine;
    frame->Caller = f.Actor.get();
    frame->Callee = frame->StackObject = f.Target.get();
    frame->CodeOwner = &f.Object;
    frame->Args = {2};
    thread.Stack.push_back(frame);
    auto* route = thread.PushNewRoutingFrame(frame.get(), false);
    check(route->InitRoutes(&slot, f.Target.get()), "initialize an authored route to the occupied chair");
    const auto position = f.Actor->Position();
    thread.Tick(8, false);
    check(thread.Stack.size() == 1 && frame->InstructionPointer == 1,
        "an actor already in the matching chair takes the true edge in the same visit");
    check(f.Actor->Position() == position && chair.GetSlot(0) == f.Actor.get() &&
        f.Actor->Container == &chair && f.Actor->GetPersonData(VMPersonDataVariable::RoutingComplete) == 1,
        "immediate arrival preserves the seat and publishes route completion");
}

static void groupAndPreferred() {
    Fixture f;auto point=authored(0x10000);
    f.TargetGroup.MultiTile=true;f.TargetGroup.Objects.push_back(f.WallObject.get());
    f.position(*f.WallObject,73,74);
    const auto average=f.find(point);
    check(average.size()==1 && average[0].Position==LotTilePos(72,73,1),
        "source group center integer-divides summed parts before offset projection");
    f.position(*f.WallObject,75,72);point.Facing=SLOTFacing::FaceTowardsObject;
    const auto towardTarget=f.find(point);
    check(towardTarget.size()==1 && towardTarget.front().Position==LotTilePos(73,72,1) &&
        towardTarget.front().RadianDirection==float(6*(M_PI/4)),
        "group-centered point still finishes facing actual target position");
    f.TargetGroup.MultiTile=false;f.TargetGroup.Objects.pop_back();
    auto* chair=f.WallObject.get();chair->Direction(Direction::SOUTH);f.position(*chair,72,40);
    f.Definition.ChairEntryFlags=2;chair->EntryPoints[26].ActionFunction=1;
    f.position(*f.Actor,72,40);
    f.Actor->SetValue(VMStackObjectVariable::ParentId,chair->ObjectID);
    f.Actor->SetValue(VMStackObjectVariable::SlotHierNumber,1);
    auto slot=authored(1,16,32);const auto seated=f.find(slot);
    check(!seated.empty() && seated.front().Position==LotTilePos(56,56,1) && seated.front().Score==154,
        "seated preferred point uses entry-mask exit and adds20 to integer-local comparison");
    f.Actor->SetValue(VMStackObjectVariable::ParentId,0);
    f.Actor->SetValue(VMStackObjectVariable::SlotHierNumber,-1);
    const auto standing=f.find(slot);
    check(!standing.empty() && standing.front().Score==134,
        "same source candidate without chair exit preference retains unbonused score");
}

// Literal source vectors intentionally differ from physical Contained. These
// controls execute the public SLOT consumer, rather than duplicating its walk.
static void sourceHierarchyConsumers() {
    Fixture f;auto slot=authored(0x55,16,32);
    auto* root=f.Target.get();auto* child=f.WallObject.get();
    f.Context.TS1EnsureHierarchy(root);f.Context.TS1EnsureHierarchy(child);
    f.Context.SpatialTileHeads[0][4*8+4]=root->ObjectID;
    f.Context.TS1HierarchyNodes[root->ObjectID].Slots={0,0};
    f.Context.TS1HierarchyNodes[child->ObjectID].Slots={0};
    root->Contained.resize(1);root->Contained[0]=child;
    child->SetValue(VMStackObjectVariable::WallBlockFlags,255);
    check(f.find(slot).size()==12,
        "directional walls ignore a physical-only child absent from the source vector");
    f.Context.TS1HierarchyNodes[root->ObjectID].Slots={child->ObjectID,0};
    check(f.find(slot).empty(),
        "directional wall DFS includes source0 even when physical containment differs");
    f.Context.TS1HierarchyNodes[root->ObjectID].Slots={0,child->ObjectID};
    root->Contained[0]=nullptr;
    check(f.find(slot).empty(),
        "directional wall DFS also includes source1 with no physical cached child");
    child->SetValue(VMStackObjectVariable::WallBlockFlags,0);
    f.Context.TS1HierarchyNodes[root->ObjectID].Slots={0};
    child->Direction(Direction::SOUTH);f.position(*child,72,40);
    child->SetValue(VMStackObjectVariable::Flags,0);
    child->EntryPoints[26].ActionFunction=1;f.Definition.ChairEntryFlags=2;
    f.Context.TS1HierarchyNodes[child->ObjectID].Slots={0,0};
    root->SetValue(VMStackObjectVariable::Flags,16);
    f.Context.SpatialTileHeads[0][2*8+4]=root->ObjectID;
    f.Context.TS1HierarchyNodes[root->ObjectID].Slots={child->ObjectID,0};
    slot=authored(1,16,32);slot.Standing=0;slot.Sitting=1;
    const auto throughSourceZero=f.find(slot);
    check(throughSourceZero.size()==1 && throughSourceZero.front().Chair==child,
        "chair lookup follows independent source0 past an excluded tile root");
    f.Context.TS1HierarchyNodes[root->ObjectID].Slots={0,child->ObjectID};
    check(f.find(slot).empty(),
        "chair lookup does not descend source1 like the directional wall DFS");
    check(f.Context.RandomSeed==3,
        "source hierarchy queries preserve the RNG for directed uncapped probes");
}

static void scoresAndReduction() {
    Fixture f;auto slot=authored(0x55,16,32);
    const auto unseeded=f.find(slot);check(unseeded.size()==12,"authored broad standing ring keeps source12 order");
    const auto seed=f.Context.RandomSeed;
    check(seed==3,"directed uncapped authored generation consumes no random draws");
    slot.Rsflags=SLOTFlags(0x55|0x2000);f.Context.RandomSeed=3;
    auto expectedState=f.Context.RandomSeed;
    for (size_t i=0;i<unseeded.size();++i) FSO::Common::TS1::RandomStep(expectedState);
    const auto random=f.find(slot);
    check(random.size()==unseeded.size() && f.Context.RandomSeed==expectedState,
        "explicit score noise draws once per eligible probe before admission");
    slot.Rsflags=SLOTFlags(0x55);f.Context.EnvironmentRooms[1].Environment.HalfTiles=502;
    f.Context.RandomSeed=3;expectedState=3;
    auto all=unseeded;std::vector<VMFindLocationResult> expected;
    for (size_t n=0;n<8;++n) {
        const auto draw=FSO::Common::TS1::RandomStep(expectedState);
        for (size_t i=draw%all.size();i<all.size();++i) if (all[i].Score!=0) {
            expected.push_back(all[i]);all[i].Score=0;break;
        }
    }
    const auto capped=f.find(slot);
    check(capped.size()==expected.size() && f.Context.RandomSeed==expectedState,
        "actual authored reduction performs source8 bounded forward-only random scans");
    for (size_t i=0;i<capped.size();++i)
        check(capped[i].Position==expected[i].Position && capped[i].Score==expected[i].Score,
            "actual authored reduction preserves zero-score holes and draw order");
}

static void expressionPreservesRouteHeading() {
    Fixture f;
    f.WallObject->Direction(Direction::EAST);
    VMStackFrame frame;
    frame.Caller = f.Target.get();
    frame.Thread = f.Target->Thread.get();
    frame.StackObject = f.WallObject.get();

    VMExpression primitive;
    VMExpressionOperand expression;
    expression.LhsOwner = Scopes::VMVariableScope::MyObject;
    expression.LhsData = int16_t(VMStackObjectVariable::Direction);
    expression.Operator = VMExpressionOperator::Assign;
    expression.RhsOwner = Scopes::VMVariableScope::StackObject;
    expression.RhsData = int16_t(VMStackObjectVariable::Direction);
    check(primitive.Execute(&frame, &expression) == VMPrimitiveExitCode::GOTO_TRUE &&
          f.Target->Direction() == Direction::EAST, "object inherits heading from the expression source");

    // A resource rounds a heading down to a cardinal direction with two
    // expressions. The quotient is a readable heading between those writes.
    expression.RhsOwner = Scopes::VMVariableScope::Literal;
    expression.RhsData = 2;
    expression.Operator = VMExpressionOperator::DivEquals;
    check(primitive.Execute(&frame, &expression) == VMPrimitiveExitCode::GOTO_TRUE &&
          f.Target->GetValue(VMStackObjectVariable::Direction) == 1,
          "script reads the intermediate diagonal heading after division");
    expression.Operator = VMExpressionOperator::MulEquals;
    check(primitive.Execute(&frame, &expression) == VMPrimitiveExitCode::GOTO_TRUE &&
          f.Target->Direction() == Direction::EAST, "multiplication restores the cardinal heading");

    auto slot = authored(0xff, 16, 16);
    const auto goals = f.find(slot);
    check(!goals.empty() && goals.front().Position == LotTilePos(Fixture::Center + 16, Fixture::Center, 1),
          "slot enumeration starts east after the heading expressions");
}

int main() {
    try { waterSupport();editedPondSupport();pointAndMetadata();admissionRows();chairs();currentChairCompletion();groupAndPreferred();sourceHierarchyConsumers();scoresAndReduction();
        expressionPreservesRouteHeading();
        std::cout << "TS1 authored SLOT consumer: " << checks << " checks passed\n";return 0;
    } catch (const std::exception& error) {
        std::cerr << "TS1 authored SLOT consumer failed: " << error.what() << "\n";return 1;
    }
}
