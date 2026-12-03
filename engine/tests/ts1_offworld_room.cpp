// SPDX-License-Identifier: MPL-2.0
// Real script/register/checkpoint consumers without commercial assets. The
// actual lot saver overlay and map reopen also require the private App witness.
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMMemory.h"
#include "simantics/primitives/VMExpression.h"
#include "simantics/utils/VMTS1InteractionCheckpoint.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/IffRawFile.h"
#include "files/formats/iff/IffFieldEncode.h"
#include "files/formats/iff/chunks/OBJMWriter.h"
#include "files/formats/iff/chunks/ODHI.h"
#include "files/Hash.h"
#include "content/ContentManager.h"
#include <cstdio>
#include <stdexcept>
using namespace FSO::SimAntics;
using namespace FSO::SimAntics::Engine;
using namespace FSO::SimAntics::Engine::Utils;
using namespace FSO::Files::Formats::IFF;
using namespace FSO::Files::Formats::IFF::Chunks;
using Scope=FSO::SimAntics::Engine::Scopes::VMVariableScope;
using V=FSO::SimAntics::Model::VMStackObjectVariable;
using Pos=FSO::LotView::Model::LotTilePos;
static int checks=0;
static void need(bool ok,const char* why){if(!ok)throw std::runtime_error(why);++checks;}
static OBJTEntry type(uint32_t guid){st::Writer bytes(st::Endian::Little);bytes.WriteUInt32(guid);for(int i=0;i<4;++i)bytes.WriteUInt16(0);bytes.WriteUInt16(1);bytes.WriteUInt16(uint16_t(OBJDType::Normal));bytes.WriteByte('x');bytes.WriteByte(0);auto raw=bytes.TakeArray();st::Reader input(raw);return OBJTEntry(input,2);}
int main(){try{
    VM::UseWorld(false);VMContext context(nullptr);VM vm(&context,nullptr);vm.TS1=true;
    vm.GlobalState.resize(64,0);
    context.Architecture(std::make_unique<VMArchitecture>(8,8,nullptr,&context));
    auto* architecture = context.Architecture();
    architecture->RegenRoomMap();
    need(architecture->RoomData[0].Story == 0, "off-world room was assigned a story");
    for (int i = 0; i < architecture->Stories; ++i) {
        const auto id = uint16_t(architecture->Rooms[i].Map.front());
        need(id > 0 && architecture->RoomData[id].Story == i + 1,
             "room regeneration omitted the one-based story");
    }
    architecture->Rooms[0].Map.assign(64,0);context.RoomInfo.resize(1);
    for (auto& heads : context.SpatialTileHeads) heads.assign(64,0);
    context.RoomInfo[0].Room.IsOutside=true;
    IffFile resources;FSO::Content::GameObjectResource resource(&resources,nullptr,nullptr,"offworld-room",true);
    OBJD definition;definition.GUID=0x12345678;definition.NumAttributes=1;
    st::Writer definitionBytes(st::Endian::Little);
    definition.Write(nullptr,definitionBytes);
    auto extendedDefinition=definitionBytes.ToArray();
    extendedDefinition[0]=138;
    extendedDefinition[0xc4]=2;
    st::Reader extendedReader(extendedDefinition);
    OBJD cleanupDefinition;
    cleanupDefinition.Read(nullptr,extendedReader);
    need(cleanupDefinition.TS1EditorCleanup()==2,"extended v138 editor action was ignored");
    st::Writer repackedDefinition(st::Endian::Little);
    cleanupDefinition.Write(nullptr,repackedDefinition);
    const auto repackedBytes=repackedDefinition.ToArray();
    st::Reader repackedReader(repackedBytes);
    cleanupDefinition.Read(nullptr,repackedReader);
    need(cleanupDefinition.TS1EditorCleanup()==2,"rewriting OBJD lost its editor action");
    extendedDefinition.resize(0xc5);
    st::Reader shortReader(extendedDefinition);
    cleanupDefinition.Read(nullptr,shortReader);
    need(cleanupDefinition.TS1EditorCleanup()==0,"partial editor action was accepted");
    FSO::Content::GameObject object;object.OBJ=&definition;object.Resource=&resource;
    VMGameObject entity(&object,nullptr);Entities::VMMultitileGroup group;
    entity.MultitileGroup=&group;group.AddObject(&entity);vm.AddEntity(&entity);
    entity.Thread=std::make_unique<VMThread>(&context,&entity,16);
    VMStackFrame frame;frame.Caller=frame.Callee=frame.StackObject=&entity;frame.Thread=entity.Thread.get();
    Primitives::VMExpression expression;Primitives::VMExpressionOperand operand;
    operand.LhsData=int16_t(V::Room);operand.RhsOwner=Scope::Literal;operand.RhsData=0;
    operand.Operator=Primitives::VMExpressionOperator::LessThan;
    auto compareRoom=[&](Scope scope){operand.LhsOwner=scope;return expression.Execute(&frame,&operand)==VMPrimitiveExitCode::GOTO_TRUE;};
    entity.Position(Pos::OUT_OF_WORLD);context.RegisterObjectPos(&entity);
    need(context.GetObjectRoom(&entity)==0&&context.RoomInfo.size()==1,"internal out-of-world index changed");
    need(VMMemory::GetVariable(&frame,Scope::MyObject,int16_t(V::Room))==-5,"My Room script exposure");
    need(VMMemory::GetVariable(&frame,Scope::StackObject,int16_t(V::Room))==-5,"Stack Room script exposure");
    need(compareRoom(Scope::MyObject)&&compareRoom(Scope::StackObject),"authored Room<0 rejects no off-world entity");
    context.UnregisterObjectPos(&entity);entity.Position(Pos::FromBigTile(2,2,1));context.RegisterObjectPos(&entity);
    need(entity.GetValue(V::Room)==0&&!compareRoom(Scope::StackObject),"valid outdoor room0 became negative");
    // A stock pet check compares the target's Room to zero before checking
    // containment. Rendering and routing still use the positive native index.
    auto& groundMap = context.Architecture()->Rooms[0].Map;
    const size_t tile = 2 + 2 * 8;
    groundMap[tile] = 7;
    context.EnvironmentMaps.resize(1);
    context.EnvironmentMaps[0].assign(64, 0x00010001);
    context.EnvironmentRooms.resize(2);
    context.EnvironmentRooms[1].CanonicalID = 0;
    context.EnvironmentRooms[1].Story = 1;
    entity.SetRoom(7);
    operand.Operator = Primitives::VMExpressionOperator::Equals;
    need(compareRoom(Scope::StackObject) && compareRoom(Scope::MyObject), "authored room zero check rejected the ground exterior");
    need(entity.GetValue(V::Room) == 7, "script normalization changed the native room");
    // The newspaper stores its script room in Temp 0 and queries whether
    // it is outside. The out-of-world slot cannot answer for the ground room.
    context.RoomInfo[0].Room.IsOutside = false;
    context.EnvironmentRooms[1].Outside = true;
    frame.Thread->TempRegisters[0] = VMMemory::GetVariable(&frame, Scope::StackObject, int16_t(V::Room));
    need(VMMemory::GetVariable(&frame, Scope::RoomByTemp0, 1) == 1,
         "ground room zero used the out-of-world record for its outside flag");
    need(VMMemory::GetVariable(&frame, Scope::RoomByTemp0, 2) == 1,
         "authored ground-story condition rejected the exterior room");
    context.RoomInfo.resize(8);
    context.RoomInfo[7].Room.Story = 2;
    context.EnvironmentRooms.emplace_back();
    context.EnvironmentRooms.back().CanonicalID = 1024;
    context.EnvironmentRooms.back().Story = 2;
    auto& selector = frame.Thread->TempRegisters[0];
    selector = 7;
    need(VMMemory::GetVariable(&frame, Scope::RoomByTemp0, 2) == 2, "native upstairs room lost its story");
    selector = 1024;
    need(VMMemory::GetVariable(&frame, Scope::RoomByTemp0, 2) == 2, "classic upstairs room lost its story");
    for (const int16_t invalid : {-5, 1025}) {
        selector = invalid;
        need(VMMemory::GetVariable(&frame, Scope::RoomByTemp0, 2) == 0, "unresolved room was assigned a story");
    }
    vm.TS1 = false;
    selector = 7;
    need(VMMemory::GetVariable(&frame, Scope::RoomByTemp0, 2) == 0, "non-TS1 story reads changed");
    selector = 0;
    need(VMMemory::GetVariable(&frame, Scope::RoomByTemp0, 1) == 0,
         "non-TS1 outside flag used the ground room alias");
    context.RoomInfo.resize(1);
    vm.TS1 = true;
    context.RoomInfo[0].Room.IsOutside = true;
    entity.SetValue(V::Room, 42);
    need(!compareRoom(Scope::StackObject), "script normalization discarded an explicit room value");
    entity.SetRoom(7);
    context.EnvironmentRooms[1].CanonicalID = 1;
    need(!compareRoom(Scope::StackObject), "interior room was reported as ground exterior");
    context.EnvironmentRooms[1].CanonicalID = 1024;
    need(!compareRoom(Scope::StackObject), "nonzero canonical exterior was reported as ground exterior");
    context.EnvironmentRooms[1].CanonicalID = 0;
    vm.TS1 = false;
    need(!compareRoom(Scope::StackObject), "non-TS1 room was normalized");
    vm.TS1 = true;
    operand.Operator = Primitives::VMExpressionOperator::LessThan;
    entity.SetRoom(0);
    groundMap[tile] = 0;
    context.UnregisterObjectPos(&entity);entity.Position(Pos::OUT_OF_WORLD);entity.PositionChange(&context,true);
    need(entity.GetValue(V::Room)==-5&&context.GetObjectRoom(&entity)==0,"position-change out-of-world publication");
    vm.TS1=false;entity.SetRoom(0);
    need(entity.GetValue(V::Room)==0&&!compareRoom(Scope::MyObject),"non-TS1 room policy changed");
    vm.TS1=true;entity.SetRoom(0);entity.SetAttribute(0,77);
    // Recreate an old native overlay whose bank overwrites the positioned room.
    // No main/placement/Init/Reset is executed by this capture or publication.
    entity.ObjectData[int(V::Room)]=0;
    IffRawFile captured;captured.Set("ObjM",1,{1,2,3});
    VMTS1InteractionCheckpoint::Capture(vm,captured,false,false,10);
    IffFile house;auto decoded=new OBJM();decoded->ChunkID=1;decoded->ChunkProcessed=true;
    decoded->Decoded=true;decoded->Version=0x49;decoded->SourceSignature=FSO::Files::Hash::CalculateHash(captured.Find("ObjM",1)->Data);
    auto entry=type(definition.GUID);auto instance=std::make_shared<OBJMInstance>();instance->OBJT=&entry;
    instance->UnknownInt=int32_t(entity.TS1SchedulerState);
    const auto position=entity.Position();
    instance->X=position.x;instance->Y=position.y;instance->Level=position.Level;
    instance->ObjectData.assign(entity.ObjectData.begin(),
        entity.ObjectData.begin()+OBJMInstance::ObjectDataCount);
    auto& mapped=decoded->ObjectData[entity.ObjectID];
    mapped.ObjectID=entity.ObjectID;mapped.GUID=definition.GUID;mapped.Instance=instance;
    decoded->RecordOrder={entity.ObjectID};
    need(vm.EstablishTS1ObjectManagerOrderFromClassic(*decoded),"bind fixture's classic object order");
    house.AddChunk(decoded);
    auto native=new ODHI();native->ChunkID=1;native->ChunkProcessed=true;native->Data=captured.Find("ODHI",1)->Data;house.AddChunk(native);
    // For a plain object, v8 and v9 use the same record as v10. They lack the
    // scheduler-binding flag immediately after the non-departing header.
    native->Data.erase(native->Data.begin()+9);
    const auto id=entity.ObjectID;const auto count=vm.Entities.size();
    for(uint8_t version:{uint8_t(8),uint8_t(9)}){
        native->Data[0]=version;entity.ObjectData[int(V::Room)]=0;
        VMTS1InteractionCheckpoint::Restore(vm,house);
        need(entity.GetValue(V::Room)==-5&&entity.ObjectData[int(V::Room)]==-5,"native old raw room0 replaced the script sentinel");
        need(entity.ObjectID==id&&vm.Entities.size()==count&&entity.GetAttribute(0)==77&&entity.Thread->Stack.empty(),"room migration changed identity/state or started Main");
    }
    instance->Level=1;instance->ObjectData.assign(entity.ObjectData.begin(),
        entity.ObjectData.begin()+OBJMInstance::ObjectDataCount);
    instance->ObjectData[int(V::ObjectId)]=id;
    IffFieldEncodeWriter encoded;WriteOBJMInstance(*instance,0x49,encoded,false);
    st::Reader bytes(encoded.Data);IffFieldEncode fields(&bytes);OBJMInstance roundtrip;
    roundtrip.Read(0x49,fields,[&](int16_t){OBJMResource r;r.OBJT=&entry;return r;});
    need(roundtrip.ObjectData[int(V::Room)]==-5,"ordinary classic wire lost negative room");

    // The classic loader represents the original unplaced coordinates with a
    // different sentinel. Restore the exact native pose only if ObjM agrees.
    entity.UnplaceTS1(&context);
    const Pos unplaced(-16,-16,1);
    need(entity.Position()==unplaced,"unexpected unplaced pose before saving");
    VMTS1InteractionCheckpoint::Capture(vm,captured,false,false,10);
    native->Data=captured.Find("ODHI",1)->Data;
    instance->X=unplaced.x;
    instance->Y=unplaced.y;
    instance->Level=unplaced.Level;
    entity.Position(Pos::OUT_OF_WORLD);
    VMTS1InteractionCheckpoint::Restore(vm,house);
    need(entity.Position()==unplaced&&entity.GetAttribute(0)==77,
         "exact classic unplaced pose did not survive native restore");
    need(!entity.Footprint && context.RoomInfo[0].Entities.empty(),
         "restoring an unplaced object added it to the room or routing");
    entity.Position(Pos::OUT_OF_WORLD);
    instance->X=-15;
    bool rejected=false;
    try {
        VMTS1InteractionCheckpoint::Restore(vm,house);
    } catch(const std::exception& error) {
        rejected=std::string(error.what()).find("object position changed")!=std::string::npos;
    }
    need(rejected&&entity.Position()==Pos::OUT_OF_WORLD,"uncorroborated unplaced pose was accepted");
    std::printf("PASS %d off-world room checks\n",checks);return 0;
}catch(const std::exception& e){std::fprintf(stderr,"FAIL %s\n",e.what());return 1;}}
