// SPDX-License-Identifier: MPL-2.0
// Synthetic wire/provenance and atomic-publication contracts. Actual lot
// acceptance remains a separate App save/reopen witness on coherent libraries.
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/VMArchitecture.h"
#include "simantics/primitives/VMGenericTS1Call.h"
#include "simantics/utils/VMTS1LotSaver.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/engine/VMThread.h"
#include "simantics/utils/VMTS1InteractionCheckpoint.h"
#include "simantics/utils/VMTS1SchedulerState.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/IffRawFile.h"
#include "files/formats/iff/IffFieldEncode.h"
#include "files/formats/iff/chunks/OBJMWriter.h"
#include "files/formats/iff/chunks/ODHI.h"
#include "files/formats/iff/chunks/ODSE.h"
#include "files/formats/iff/chunks/ODMP.h"
#include "files/formats/iff/chunks/OBJT.h"
#include "files/formats/iff/chunks/ARRY.h"
#include "files/Hash.h"
#include "content/ContentManager.h"
#include <cstdio>
#include <stdexcept>
#include <filesystem>
#include <chrono>
using namespace FSO::SimAntics;
using namespace FSO::SimAntics::Engine;
using namespace FSO::SimAntics::Engine::Utils;
using namespace FSO::Files::Formats::IFF;
using namespace FSO::Files::Formats::IFF::Chunks;
static int checks = 0;
static void need(bool ok, const char* why) { if (!ok) throw std::runtime_error(why); ++checks; }
template<class F> static void rejects(F action, const char* why) {
    bool caught = false; try { action(); } catch (const std::runtime_error&) { caught = true; }
    need(caught, why);
}
static OBJTEntry type(uint32_t guid) {
    st::Writer bytes(st::Endian::Little); bytes.WriteUInt32(guid);
    for (int i=0;i<4;++i) bytes.WriteUInt16(0);
    bytes.WriteUInt16(1); bytes.WriteUInt16(uint16_t(OBJDType::Normal));
    bytes.WriteByte('x'); bytes.WriteByte(0);
    auto raw=bytes.TakeArray(); st::Reader input(raw); return OBJTEntry(input,2);
}
static void wire() {
    auto definition=type(0x12345678);
    OBJMInstance instance; instance.Level=1; instance.OBJT=&definition;
    instance.ObjectData.resize(OBJMInstance::ObjectDataCount); instance.ObjectData[11]=1;
    auto decode=[&](const std::vector<uint8_t>& data) {
        st::Reader bytes(data); IffFieldEncode fields(&bytes); OBJMInstance result;
        result.Read(0x49,fields,[&](int16_t){OBJMResource r;r.OBJT=&definition;return r;});
        return result;
    };
    for (uint32_t word : {0u,0x80000u,0x100a3u,0x9fffeu,0xfedcffffu}) {
        instance.UnknownInt=static_cast<int32_t>(word);
        IffFieldEncodeWriter encoded; WriteOBJMInstance(instance,0x49,encoded,false);
        const auto restored=decode(encoded.Data);
        need(restored.HasSchedulerStateTail && uint32_t(restored.UnknownInt)==word,
             "ordinary tail lost a zero, disabled, countdown or high-bit word");
    }
    instance.UnknownInt=0x12345678;
    IffFieldEncodeWriter encoded; WriteOBJMInstance(instance,0x49,encoded,false);
    need(encoded.Data.size()>4,"wire fixture too short"); encoded.Data.resize(encoded.Data.size()-4);
    rejects([&]{decode(encoded.Data);},"ordinary truncated tail became an invented zero");
    std::vector<uint8_t> shortField{0x80}; st::Reader bytes(shortField); IffFieldEncode fields(&bytes);
    rejects([&]{fields.ReadInt32Strict();},"truncated strict field accepted");
    instance.UnknownInt=0;
    need(TS1SavedSchedulerState(instance,0x49,8)==0x1ffffu,"old native stale tail disabled an actor");
    need(TS1SavedSchedulerState(instance,0x49,9)==0,"v9 bound zero word spuriously enabled an actor");
    instance.UnknownInt=static_cast<int32_t>(0xabcd1234u);
    need(TS1SavedSchedulerState(instance,0x38)==0x11234u,"old source normalization lost the signed low word");
    instance.HasSchedulerStateTail=false;
    need(TS1SavedSchedulerState(instance,0x49)==0x1ffffu,"observed absent-tail fallback disabled a placeholder");
    need(TS1SavedSchedulerState(instance,0x35)==0x1ffffu,"unproven old layout consumed manager bits");
}
static void provenance() {
    VM::UseWorld(false); VMContext context(nullptr); VM vm(&context,nullptr);
    vm.GlobalState.resize(64,0);
    // Native hierarchy restore operates in a real architecture identity
    // domain even when this test isolates only manager-word provenance.
    context.Architecture(std::make_unique<VMArchitecture>(8,8,nullptr,&context));
    context.Architecture()->Rooms[0].Map.assign(64,0);context.RoomInfo.resize(1);
    context.RebuildEnvironmentGeometry();
    IffFile resources; FSO::Content::GameObjectResource resource(&resources,nullptr,nullptr,"scheduler",true);
    OBJD definition; definition.GUID=0x12345678;
    FSO::Content::GameObject object; object.OBJ=&definition; object.Resource=&resource;
    VMGameObject entity(&object,nullptr); Entities::VMMultitileGroup group;
    entity.MultitileGroup=&group; group.AddObject(&entity); vm.AddEntity(&entity);
    entity.Thread=std::make_unique<VMThread>(&context,&entity,16);
    IffRawFile raw; raw.Set("ObjM",1,{1,2,3});
    VMTS1InteractionCheckpoint::Capture(vm,raw,false,false,10);
    auto native=raw.Find("ODHI",1)->Data;
    need(native[0]==10,"unbound execution overlay claimed scheduler provenance");
    rejects([&]{VMTS1InteractionCheckpoint::Capture(vm,raw,false,true);},
            "bound capture accepted missing classic type graph");
    need(raw.Find("ODHI",1)->Data==native,"rejected binding changed the old supplement");
    IffFile house;
    auto objm=new OBJM(); objm->ChunkID=1; objm->ChunkProcessed=true; objm->Decoded=true; objm->Version=0x49;
    objm->SourceSignature=FSO::Files::Hash::CalculateHash(raw.Find("ObjM",1)->Data);
    auto entry=type(definition.GUID); auto instance=std::make_shared<OBJMInstance>();
    instance->OBJT=&entry; instance->UnknownInt=0x80000;
    instance->ObjectData=entity.ObjectData;instance->ObjectData[11]=entity.ObjectID;
    instance->X=entity.Position().x;instance->Y=entity.Position().y;instance->Level=entity.Position().Level;
    instance->SavedSlotRecordCount=int32_t(context.TS1SourceVectorExtent(&entity));
    instance->Slots.resize(size_t(instance->SavedSlotRecordCount-1));
    objm->ObjectData[entity.ObjectID].Instance=instance;objm->RecordOrder.push_back(entity.ObjectID);house.AddChunk(objm);
    need(vm.EstablishTS1ObjectManagerOrderFromClassic(*objm),"bind actual classic manager order before legacy continuation");
    auto chunk=new ODHI(); chunk->ChunkID=1; chunk->ChunkProcessed=true; chunk->Data=native; house.AddChunk(chunk);
    need(native[9]==0,"direct capture claimed scheduler provenance");
    entity.TS1SchedulerState=0;
    VMTS1InteractionCheckpoint::Restore(vm,house);
    need(entity.TS1SchedulerState==0x1ffffu,"v8 restore consumed stale source admission");
    // Reconstruct the legacy no-departure v8/v9 header: v10 adds one flag.
    chunk->Data.erase(chunk->Data.begin()+9); chunk->Data[0]=9;
    VMTS1InteractionCheckpoint::Restore(vm,house);
    need(entity.TS1SchedulerState==0x80000u,"v9 failed to bind disabled manager word");
    auto thread=entity.Thread.get(); entity.TS1SchedulerState=0xabc10005u;
    entry.GUID^=1;
    rejects([&]{VMTS1InteractionCheckpoint::Restore(vm,house);},"corrupt word identity accepted");
    need(entity.Thread.get()==thread && entity.TS1SchedulerState==0xabc10005u,
         "corrupt binding partially published a thread or manager word");
    entry.GUID=definition.GUID; chunk->Data[0]=VMTS1InteractionCheckpoint::CurrentVersion+1;
    rejects([&]{VMTS1InteractionCheckpoint::Restore(vm,house);},"future native version accepted");
    need(entity.Thread.get()==thread && entity.TS1SchedulerState==0xabc10005u,
         "bad version partially published state");
}

// Full native Restore must retain an independently established classic order
// when that field did not yet exist, without inventing a sorted replacement.
static void legacyManagerOrder() {
    VM::UseWorld(false);VMContext context(nullptr);VM vm(&context,nullptr);vm.GlobalState.resize(64,0);
    context.Architecture(std::make_unique<VMArchitecture>(8,8,nullptr,&context));
    context.Architecture()->Rooms[0].Map.assign(64,0);context.RoomInfo.resize(1);context.RebuildEnvironmentGeometry();
    IffFile resources;FSO::Content::GameObjectResource resource(&resources,nullptr,nullptr,"legacy-manager",true);
    OBJD definition;definition.GUID=0x71001913;
    FSO::Content::GameObject object;object.OBJ=&definition;object.GUID=definition.GUID;object.Resource=&resource;
    VMGameObject first(&object,nullptr),second(&object,nullptr),birth(&object,nullptr),replacement(&object,nullptr);
    Entities::VMMultitileGroup firstGroup,secondGroup,birthGroup;
    auto add=[&](VMGameObject& entity,Entities::VMMultitileGroup& group,int16_t id){entity.MultitileGroup=&group;group.AddObject(&entity);vm.PendingIDsByGUID[definition.GUID]=id;vm.AddEntity(&entity);entity.Thread=std::make_unique<VMThread>(&context,&entity,16);};
    add(first,firstGroup,10);add(second,secondGroup,20);
    IffFile house;auto* classic=new OBJM();classic->ChunkID=1;classic->ChunkProcessed=true;classic->Decoded=true;classic->Version=0x49;
    auto definitionType=type(definition.GUID);
    for(auto* entity:{&second,&first}){
        auto instance=std::make_shared<OBJMInstance>();instance->OBJT=&definitionType;instance->ObjectData=entity->ObjectData;
        instance->X=entity->Position().x;instance->Y=entity->Position().y;instance->Level=entity->Position().Level;
        instance->SavedSlotRecordCount=int32_t(context.TS1SourceVectorExtent(entity));instance->Slots.resize(size_t(instance->SavedSlotRecordCount-1));
        classic->ObjectData[entity->ObjectID].Instance=instance;classic->RecordOrder.push_back(entity->ObjectID);
    }
    house.AddChunk(classic);need(vm.EstablishTS1ObjectManagerOrderFromClassic(*classic),"establish genuine classic record-order provenance before capture");auto* native=new ODHI();native->ChunkID=1;native->ChunkProcessed=true;house.AddChunk(native);
    auto capture=[&](uint32_t version){IffRawFile raw;raw.Set("ObjM",1,{1,2,3});VMTS1InteractionCheckpoint::Capture(vm,raw,false,false,version);
        classic->SourceSignature=FSO::Files::Hash::CalculateHash(raw.Find("ObjM",1)->Data);return raw.Find("ODHI",1)->Data;};
    const auto legacy13=capture(13),legacy18=capture(18),current19=capture(19);
    auto restore=[&](const std::vector<uint8_t>& data,bool validateOnly=false){native->Data=data;VMTS1InteractionCheckpoint::Restore(vm,house,false,validateOnly);};
    need(vm.TS1ObjectManagerOrder==std::vector<VMEntity*>({&second,&first}),"fixture uses actual reverse-birth order rather than sorted IDs");
    add(birth,birthGroup,30); // genuine new head after the native/classic snapshot
    auto unchanged=[&](const std::vector<uint8_t>& data,const char* why){auto* thread=first.Thread.get();first.SetAttribute(0,71);
        const auto order=vm.TS1ObjectManagerOrder;const auto known=vm.TS1ObjectManagerOrderKnown;
        const auto heads=context.SpatialTileHeads;const auto nodes=context.TS1CaptureHierarchy();
        rejects([&]{restore(data);},why);
        need(first.Thread.get()==thread&&first.GetAttribute(0)==71&&vm.TS1ObjectManagerOrder==order&&vm.TS1ObjectManagerOrderKnown==known&&context.SpatialTileHeads==heads&&context.TS1SourceVectorExtent(&first)==nodes.Records.at(first.ObjectID).Node.Slots.size(),
             "invalid legacy structural preparation leaves threads manager and hierarchy untouched");};
    vm.TS1ObjectManagerOrderKnown=false;vm.TS1ObjectManagerOrder.clear();unchanged(legacy13,"legacy missing manager provenance rejected before publication");
    vm.TS1ObjectManagerOrderKnown=true;vm.TS1ObjectManagerOrder={&birth,&first,&second};unchanged(legacy13,"legacy wrong classic traversal order rejected");
    vm.TS1ObjectManagerOrder={&second,&birth,&first};unchanged(legacy13,"legacy birth inside saved suffix rejected");
    vm.TS1ObjectManagerOrder={&birth,&second,&first,&first};unchanged(legacy13,"legacy duplicate live manager entry rejected");
    vm.TS1ObjectManagerOrder={&birth,&second};unchanged(legacy13,"legacy missing live manager identity rejected");
    vm.TS1ObjectManagerOrder={&birth,&second,&replacement};unchanged(legacy13,"legacy replaced live manager identity rejected");
    vm.TS1ObjectManagerOrder={&birth,&second,&first};definitionType.GUID^=1;unchanged(legacy13,"legacy changed classic GUID rejected");definitionType.GUID=definition.GUID;
    classic->RecordOrder={10,20};unchanged(legacy13,"legacy changed independently bound disk order rejected");classic->RecordOrder={20,10};
    auto truncated=legacy13;truncated.pop_back();unchanged(truncated,"late truncated legacy input leaves validated manager intact");
    for(const auto& data:{legacy13,legacy18}){
        auto* thread=first.Thread.get();restore(data,true);
        need(first.Thread.get()==thread&&vm.TS1ObjectManagerOrder==std::vector<VMEntity*>({&birth,&second,&first}),"legacy validation-only retains live state and genuine head");
        restore(data);need(vm.TS1ObjectManagerOrderKnown&&vm.TS1ObjectManagerOrder==std::vector<VMEntity*>({&birth,&second,&first}),"legacy full Restore retains validated source order and genuine birth prefix");
    }
    vm.RemoveEntity(&birth);
    vm.TS1ObjectManagerOrder={&first,&second};restore(current19);
    need(vm.TS1ObjectManagerOrderKnown&&vm.TS1ObjectManagerOrder==std::vector<VMEntity*>({&second,&first}),"native19 still restores its explicit serialized order");
    vm.TS1ObjectManagerOrderKnown=false;vm.TS1ObjectManagerOrder.clear();const auto unknown19=capture(19);
    vm.TS1ObjectManagerOrderKnown=true;vm.TS1ObjectManagerOrder={&second,&first};restore(unknown19);
    need(!vm.TS1ObjectManagerOrderKnown&&vm.TS1ObjectManagerOrder.empty(),"native19 explicit unknown order is not upgraded from the constructor");
    vm.TS1ObjectManagerOrderKnown=true;vm.TS1ObjectManagerOrder={&second,&first};
}

// An unchanged pose must not make the classic writer preserve a stale larger
// source rectangle. This drives primitive15, the real lot saver and native
// checkpoint restoration into a separately constructed VM; no game assets used.
static void samePoseFootprint() {
    using namespace FSO::LotView::Model;
    using namespace FSO::SimAntics::Model;
    using namespace FSO::SimAntics::Primitives;
    VM::UseWorld(false);
    VMContext ctx(nullptr); VM vm(&ctx,nullptr); vm.GlobalState.resize(64,0);
    ctx.Architecture(std::make_unique<VMArchitecture>(8,8,nullptr,&ctx));
    ctx.Architecture()->Rooms[0].Map.assign(64,0); ctx.RoomInfo.resize(1);
    ctx.RebuildEnvironmentGeometry();
    IffFile resources; FSO::Content::GameObjectResource resource(&resources,nullptr,nullptr,"same-pose",true);
    OBJD definition; definition.GUID=0x42bbaacc; definition.ObjectType=OBJDType::Person;
    FSO::Content::GameObject object; object.OBJ=&definition; object.GUID=definition.GUID; object.Resource=&resource;
    VMAvatar actor(&object); Entities::VMMultitileGroup group;actor.MultitileGroup=&group;group.AddObject(&actor);
    vm.AddEntity(&actor);actor.Thread=std::make_unique<VMThread>(&ctx,&actor,16);
    VMAvatar removedTail(&object);
    vm.PendingIDsByGUID[definition.GUID]=9;
    vm.AddEntity(&removedTail);
    vm.RemoveEntity(&removedTail);
    const LotTilePos pose(64,64,1);actor.Position(pose);actor.Direction(Direction::NORTH);
    ctx.TS1CommitPhysicalPlacement(&actor,ctx.TS1PhysicalRequest(&actor,nullptr,-1));
    actor.SetPersonData(VMPersonDataVariable::FootprintExtension,8);actor.RefreshTS1Footprint();
    need(actor.Footprint&&actor.Footprint->x1==61&&actor.Footprint->y1==53&&actor.Footprint->x2==67&&actor.Footprint->y2==67,"fixture starts with extended bounds");
    // The imported classic record has the same pose/direction and larger cache.
    st::Writer typeBytes(st::Endian::Little);typeBytes.WriteUInt32(0);typeBytes.WriteUInt32(2);typeBytes.WriteUInt32(0x6f626a74);
    typeBytes.WriteUInt32(definition.GUID);for(int i=0;i<4;++i)typeBytes.WriteUInt16(0);
    typeBytes.WriteUInt16(1);typeBytes.WriteUInt16(uint16_t(OBJDType::Person));typeBytes.WriteByte('x');typeBytes.WriteByte(0);
    auto typeData=typeBytes.ToArray();st::Reader typeInput(typeData);OBJT types;types.Read(nullptr,typeInput);
    OBJMRecordOut record;record.ObjectID=actor.ObjectID;record.TypeID=1;record.Instance.OBJT=&types.Entries[0];
    record.Instance.X=pose.x;record.Instance.Y=pose.y;record.Instance.Level=pose.Level;
    record.Instance.Footprint.MinX=61;record.Instance.Footprint.MinY=53;record.Instance.Footprint.MaxX=67;record.Instance.Footprint.MaxY=67;
    record.Instance.UnknownData=0x57;record.Instance.ObjectData.resize(OBJMInstance::ObjectDataCount);record.Instance.ObjectData[1]=0;record.Instance.ObjectData[11]=actor.ObjectID;
    record.Instance.HasPersonData=true;record.Instance.PersonData.PersonData.resize(256);record.Instance.PersonData.PersonData[73]=8;
    IffRawFile source;source.Set("objt",0,typeData);source.Set("ObjM",1,WriteOBJMChunk(0,0x49,{record},{}));
    const auto dir=std::filesystem::temp_directory_path()/("odh-same-pose-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    need(std::filesystem::create_directory(dir),"create isolated synthetic fixture");
    struct RemoveFixture {std::filesystem::path path;~RemoveFixture(){std::error_code ec;std::filesystem::remove_all(path,ec);}} cleanup{dir};
    const auto sourcePath=dir/"source.iff";std::string error;need(source.Save(sourcePath.string(),&error),"write synthetic classic source");
    VMStackFrame call;call.Caller=&actor;call.Thread=actor.Thread.get();actor.Thread->TempRegisters[0]=0;
    VMGenericTS1Call::Execute(&call,VMGenericTS1CallMode::MyRoutingFootprintEqualsTemp0);
    need(actor.Position()==pose&&actor.Direction()==Direction::NORTH&&actor.GetPersonData(VMPersonDataVariable::FootprintExtension)==0&&
         actor.Footprint&&actor.Footprint->x1==61&&actor.Footprint->y1==61&&actor.Footprint->x2==67&&actor.Footprint->y2==67,
         "primitive15 zero shrinks cache without changing pose");
    VMTS1LotSaver saver(&vm);std::vector<uint8_t> bytes;
    if(!saver.BuildHouse(sourcePath.string(),bytes))throw std::runtime_error("synthetic lot save: "+saver.Error);
    IffRawFile saved;need(saved.Parse(bytes,&error),"decode saved IFF");
    auto rawObjm=saved.Find("ObjM",1);auto rawOdhi=saved.Find("ODHI",1);
    need(rawObjm&&rawOdhi&&rawOdhi->Data[0]==24,
         "bound save without a directional request emitted ObjM and the compatible checkpoint");
    auto rawExtent=saved.Find("ODSE",1);
    need(rawExtent && rawExtent->Data.size()==10, "save emitted the optional trailing-slot extent");
    st::Reader savedTypesInput(saved.Find("objt",0)->Data);OBJT savedTypes;savedTypes.Read(nullptr,savedTypesInput);
    auto objm=new OBJM();objm->ChunkID=1;objm->ChunkProcessed=true;st::Reader objmInput(rawObjm->Data);objm->Read(nullptr,objmInput);
    need(objm->Prepare([&](uint16_t id){OBJMResource result;for(auto& t:savedTypes.Entries)if(t.TypeID==id){result.OBJT=&t;result.OBJD=&definition;}return result;}),"decode actual saved classic object");
    auto savedRecord=objm->ObjectData.find(actor.ObjectID);need(savedRecord!=objm->ObjectData.end()&&savedRecord->second.Instance,"saved avatar record exists");
    const auto& stored=*savedRecord->second.Instance;need(stored.X==pose.x&&stored.Y==pose.y&&stored.Level==pose.Level&&stored.UnknownData==0x57&&
        stored.Footprint.MinX==61&&stored.Footprint.MinY==61&&stored.Footprint.MaxX==67&&stored.Footprint.MaxY==67,
        "classic store publishes shrunk rectangle at unchanged pose and preserves unknown data");
    IffFile house;house.AddChunk(objm);
    auto extent=new ODSE();extent->ChunkID=1;extent->ChunkProcessed=true;
    st::Reader extentInput(rawExtent->Data,st::Endian::Big);extent->Read(&house,extentInput);house.AddChunk(extent);
    // Restore the complete saved architecture root channel rather than asking
    // native continuation to infer source tile roots from physical pointers.
    for(uint16_t id:{uint16_t(3),uint16_t(103)})if(auto* raw=saved.Find("Arry",id)){
        auto* layer=new ARRY();layer->ChunkID=id;layer->ChunkProcessed=true;st::Reader input(raw->Data);layer->Read(&house,input);house.AddChunk(layer);
    }
    auto odhi=new ODHI();odhi->ChunkID=1;odhi->ChunkProcessed=true;odhi->Data=rawOdhi->Data;house.AddChunk(odhi);
    if(auto marker=saved.Find("ODMP",1)){auto odmp=new ODMP();odmp->ChunkID=1;odmp->ChunkProcessed=true;odmp->Data=marker->Data;house.AddChunk(odmp);}
    VMContext reopenedCtx(nullptr);VM reopened(&reopenedCtx,nullptr);reopened.GlobalState.resize(64,0);
    reopenedCtx.Architecture(std::make_unique<VMArchitecture>(8,8,nullptr,&reopenedCtx));reopenedCtx.Architecture()->Rooms[0].Map.assign(64,0);reopenedCtx.RoomInfo.resize(1);
    reopenedCtx.RebuildEnvironmentGeometry();
    VMAvatar loaded(&object);Entities::VMMultitileGroup loadedGroup;loaded.MultitileGroup=&loadedGroup;loadedGroup.AddObject(&loaded);reopened.AddEntity(&loaded);
    loaded.Thread=std::make_unique<VMThread>(&reopenedCtx,&loaded,16);loaded.Position(pose);loaded.Direction(Direction::NORTH);loaded.RestoreTS1Footprint(61,53,67,67);
    const auto signature=extent->ObjmSignature;
    extent->ObjmSignature^=1;
    VMTS1InteractionCheckpoint::Restore(reopened,house);
    auto legacyRegistry=reopened.Sandbox();
    need(legacyRegistry->TS1ObjectTableExtent==loaded.ObjectID,"stale extent cannot expand a rewritten graph");
    reopened.SandboxRestore(std::move(legacyRegistry));
    extent->ObjmSignature=signature;
    extent->Extent=0;
    const auto beforeReject=loaded.Thread.get();
    rejects([&]{VMTS1InteractionCheckpoint::Restore(reopened,house);},"matching invalid extent accepted");
    need(loaded.Thread.get()==beforeReject,"invalid extent partially published the VM");
    extent->Extent=9;
    VMTS1InteractionCheckpoint::Restore(reopened,house);
    auto registry=reopened.Sandbox();
    need(registry->TS1ObjectTableExtent==9,"native save restored the trailing-slot extent");
    reopened.SandboxRestore(std::move(registry));
    need(loaded.Position()==pose&&loaded.Direction()==Direction::NORTH&&loaded.GetPersonData(VMPersonDataVariable::FootprintExtension)==0&&
         loaded.Footprint&&loaded.Footprint->x1==61&&loaded.Footprint->y1==61&&loaded.Footprint->x2==67&&loaded.Footprint->y2==67,
         "bound native restore reinstates exact saved cache without movement");
    need(reopenedCtx.SpatialTileHeads[0][4*8+4]==loaded.ObjectID&&
         reopenedCtx.TS1SourceVectorExtent(&loaded)==ctx.TS1SourceVectorExtent(&actor),
         "synthetic saver/native restore lost the source hierarchy root/vector");
}
int main() { try { wire(); provenance(); legacyManagerOrder(); samePoseFootprint(); std::printf("PASS %d scheduler persistence checks\n",checks); return 0; }
    catch (const std::exception& e) { std::fprintf(stderr,"FAIL %s\n",e.what()); return 1; } }
