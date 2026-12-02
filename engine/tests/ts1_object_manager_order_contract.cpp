// SPDX-License-Identifier: MPL-2.0
// Real registration/removal/sandbox and compressed-record order controls.
// No retail content, simulation tick, or display is required.
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMThread.h"
#include "simantics/primitives/VMSetToNext.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/utils/VMTS1ObjectGroups.h"
#include "simantics/model/VMStackObjectVariable.h"
#include "files/formats/iff/chunks/OBJMWriter.h"
#include <algorithm>
#include <cstdio>
#include <stdexcept>
using namespace FSO::SimAntics;
using namespace FSO::Files::Formats::IFF;
using namespace FSO::Files::Formats::IFF::Chunks;
namespace {
int checks=0;
void Check(bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);}
template<class F>void Reject(F action,const char* why){bool rejected=false;try{action();}catch(const std::exception&){rejected=true;}Check(rejected,why);}
OBJTEntry Type();
struct Fixture {
    VMContext Context{nullptr};
    VM Machine{&Context,nullptr};
    IffFile Iff;
    FSO::Content::GameObjectResource Resource{&Iff,nullptr,nullptr,"manager-order",true};
    OBJD Definition;
    FSO::Content::GameObject Object;
    Fixture(){Definition.GUID=0xf093a511;Object.OBJ=&Definition;Object.GUID=Definition.GUID;Object.Resource=&Resource;}
    VMEntity* Birth(int16_t id,bool ghost=false){
        auto* entity=Machine.OwnEntity(new VMGameObject(&Object,nullptr));
        entity->GhostImage=ghost;
        Machine.PendingIDsByGUID[Definition.GUID]=id;
        Machine.AddEntity(entity);
        Check(entity->ObjectID==id,"saved fixture ID not assigned");return entity;
    }
    OBJM Classic(std::vector<int32_t> ids){
        OBJM result;result.Decoded=true;result.RecordOrder=ids;
        for(auto id:ids){OBJM::MappedObject object;object.ObjectID=id;object.GUID=Definition.GUID;result.ObjectData.emplace(id,object);}return result;
    }
};
void Lifecycle(){
    Fixture f;
    auto* a=f.Birth(20);Check(!f.Machine.TS1ObjectManagerOrderKnown&&f.Machine.TS1ObjectManagerOrder.empty(),"unknown synthetic VM invented manager provenance");
    auto saved=f.Classic({20});Check(f.Machine.EstablishTS1ObjectManagerOrderFromClassic(saved),"complete classic order was not installed");
    auto* b=f.Birth(4);auto* c=f.Birth(15);auto* ghost=f.Birth(9,true);
    Check(f.Machine.TS1ObjectManagerOrder==std::vector<VMEntity*>{c,b,a},"birth order was sorted by ID instead of prepended");
    Check(std::is_sorted(f.Machine.Entities.begin(),f.Machine.Entities.end(),[](auto* x,auto* y){return x->ObjectID<y->ObjectID;}),"manager order changed dispatch sorting");
    f.Machine.ValidateTS1ObjectManagerOrder();
    saved=f.Classic({20,4});Check(f.Machine.EstablishTS1ObjectManagerOrderFromClassic(saved),"saved suffix not restored");
    Check(f.Machine.TS1ObjectManagerOrder==std::vector<VMEntity*>{c,a,b},"saved suffix/fresh prefix merge changed order");
    Check(std::find(f.Machine.TS1ObjectManagerOrder.begin(),f.Machine.TS1ObjectManagerOrder.end(),ghost)==f.Machine.TS1ObjectManagerOrder.end(),"ghost entered persistent manager order");
    Check(!f.Machine.HasTS1ObjectIdentity(9,f.Definition.GUID),"owned ghost became historical deletion evidence");
    f.Machine.RemoveEntity(ghost);
    Check(!f.Machine.HasTS1ObjectIdentity(9,f.Definition.GUID),"ghost removal created genuine deletion evidence");
    auto immutableType=Type();saved.ObjectData[20].Instance=std::make_shared<OBJMInstance>();
    saved.ObjectData[20].Instance->OBJT=&immutableType;saved.ObjectData[20].GUID=0xf00dbad;
    Check(f.Machine.EstablishTS1ObjectManagerOrderFromClassic(saved),"mutable mapped master GUID replaced immutable saved part identity");
    Check(f.Machine.QueueTS1Removal(b,true),"paused script removal did not queue");
    f.Machine.ValidateTS1ObjectManagerOrder();Check(f.Machine.TS1ObjectManagerOrder.back()==b,"queued live removal disappeared before drain");
    auto sandbox=f.Machine.Sandbox();Check(f.Machine.TS1ObjectManagerOrderKnown&&f.Machine.TS1ObjectManagerOrder.empty(),"sandbox inherited live order");
    auto* isolated=f.Birth(2);Check(f.Machine.TS1ObjectManagerOrder==std::vector<VMEntity*>{isolated},"isolated birth order missing");
    f.Machine.RemoveEntity(isolated);
    Check(f.Machine.HasTS1ObjectIdentity(2,f.Definition.GUID),"genuine sandbox removal lacked isolated tombstone");
    f.Birth(3);
    f.Machine.SandboxRestore(std::move(sandbox));
    Check(f.Machine.TS1ObjectManagerOrder==std::vector<VMEntity*>{c,a,b}&&f.Machine.HasTS1PendingRemovals(),"sandbox restore lost order or pending removal");
    Check(!f.Machine.HasTS1ObjectIdentity(2,f.Definition.GUID),"sandbox tombstone leaked into historical deletion evidence");
    Check(!f.Machine.HasTS1ObjectIdentity(3,f.Definition.GUID),"discarded live sandbox identity leaked into outer history");
    f.Machine.RemoveEntity(c);Check(f.Machine.TS1ObjectManagerOrder==std::vector<VMEntity*>{a,b},"removal did not unlink exact instance");
    Check(f.Machine.HasTS1ObjectIdentity(15,f.Definition.GUID),"removed owned historical identity was forgotten");
    auto* reused=f.Birth(15);Check(reused!=c&&f.Machine.TS1ObjectManagerOrder.front()==reused,"reused ID inherited removed manager position");
    f.Machine.ValidateTS1ObjectManagerOrder();
    const auto original=f.Machine.TS1ObjectManagerOrder;f.Machine.TS1ObjectManagerOrder.push_back(a);
    Reject([&]{f.Machine.ValidateTS1ObjectManagerOrder();},"duplicate order was accepted");f.Machine.TS1ObjectManagerOrder=original;
    auto malformed=f.Classic({20,20});Reject([&]{f.Machine.EstablishTS1ObjectManagerOrderFromClassic(malformed);},"duplicate classic record order accepted");
    Check(f.Machine.TS1ObjectManagerOrder==original,"rejected classic order changed live order");
}
void GeneralSearch() {
    using namespace Engine;
    Fixture f;
    auto* a=f.Birth(20);
    auto saved=f.Classic({20});
    Check(f.Machine.EstablishTS1ObjectManagerOrderFromClassic(saved), "could not bind original order");
    auto* b=f.Birth(4);
    auto* c=f.Birth(15);
    auto* ghost=f.Birth(9,true);
    VMThread thread(&f.Context,a,16);
    VMStackFrame frame;
    frame.Thread=&thread;
    frame.Caller=frame.Callee=a;
    frame.Locals={0};
    Primitives::VMSetToNext primitive;
    Primitives::VMSetToNextOperand operand;
    operand.SearchType(Primitives::VMSetToNextSearchType::Object);
    operand.TargetOwner=Scopes::VMVariableScope::Local;
    const auto advance=[&](int16_t id, bool accepted) {
        Check(primitive.Execute(&frame,&operand)==
            (accepted ? VMPrimitiveExitCode::GOTO_TRUE : VMPrimitiveExitCode::GOTO_FALSE) &&
            frame.Locals[0]==id, "general search changed order or failure cursor");
    };
    for (auto* expected : {c,b,a}) advance(expected->ObjectID,true);
    advance(a->ObjectID,false);
    frame.Locals[0]=ghost->ObjectID;
    advance(ghost->ObjectID,false);
    f.Machine.RemoveEntity(c);
    frame.Locals[0]=15;
    advance(15,false);
    auto* reused=f.Birth(15);
    frame.Locals[0]=0;
    advance(reused->ObjectID,true);
    advance(b->ObjectID,true);
    f.Machine.RemoveEntity(reused);
    auto* newlyReused=f.Birth(15);
    Check(newlyReused!=reused,"must use a newly registered instance");
    frame.Locals[0]=15;
    advance(b->ObjectID,true);
    auto reordered=f.Classic({20,4,15});
    Check(f.Machine.EstablishTS1ObjectManagerOrderFromClassic(reordered),"valid same-size reorder");
    advance(15,true);
    auto sandbox=f.Machine.Sandbox();
    auto* innerA=f.Birth(15);
    auto* innerB=f.Birth(12);
    frame.Locals[0]=innerB->ObjectID;
    advance(innerA->ObjectID,true);
    f.Machine.SandboxRestore(std::move(sandbox));
    frame.Locals[0]=4;
    advance(15,true);
    Fixture unknown;
    auto* first=unknown.Birth(4);
    auto* last=unknown.Birth(20);
    VMThread unknownThread(&unknown.Context,first,16);
    frame.Thread=&unknownThread;frame.Caller=frame.Callee=first;
    frame.Locals[0]=9;
    advance(last->ObjectID,true);
}
void CategorySearch() {
    using namespace Engine;
    using Model::VMStackObjectVariable;
    Fixture f;
    auto* first=f.Birth(20);
    auto* second=f.Birth(4);
    auto* other=f.Birth(15);
    auto* ghost=f.Birth(9,true);
    auto saved=f.Classic({20,15,4});
    Check(f.Machine.EstablishTS1ObjectManagerOrderFromClassic(saved), "could not bind category search order");
    constexpr int16_t tentCategory = 47;
    for (auto* entity : {first,second,ghost}) entity->SetValue(VMStackObjectVariable::Category,tentCategory);
    other->SetValue(VMStackObjectVariable::Category,1);
    VMThread thread(&f.Context,first,16);
    VMStackFrame frame;
    frame.Thread=&thread;
    frame.Caller=frame.Callee=first;
    frame.Args={tentCategory};
    Primitives::VMSetToNext primitive;
    Primitives::VMSetToNextOperand operand;
    const uint8_t rentOperand[]{0x99,0x66,0x59,0x97,0x86,0x0a,0,0};
    operand.Read(rentOperand);
    const auto advance=[&](int16_t expected, Engine::VMPrimitiveExitCode result) {
        Check(primitive.Execute(&frame,&operand)==result && frame.StackObjectID()==expected,
            "category search changed manager order or failure cursor");
    };
    const auto setCursor=[&](int16_t id) {
        frame.StackObject=f.Machine.GetObjectById(id);
        frame.StackObjectRawID=id;
    };
    advance(20,VMPrimitiveExitCode::GOTO_TRUE);
    advance(4,VMPrimitiveExitCode::GOTO_TRUE);
    advance(4,VMPrimitiveExitCode::GOTO_FALSE);
    setCursor(15);
    advance(4,VMPrimitiveExitCode::GOTO_TRUE);
    setCursor(9);
    advance(9,VMPrimitiveExitCode::GOTO_FALSE);
    other->SetValue(VMStackObjectVariable::Category,tentCategory);
    setCursor(20);
    advance(15,VMPrimitiveExitCode::GOTO_TRUE);
}
void GroupSuccessors() {
    using namespace Engine;
    using FSO::LotView::Model::LotTilePos;
    using Entities::VMMultitileGroup;

    Fixture f;
    f.Machine.TS1 = true;
    f.Definition.MasterID = 1;
    auto type = Type();
    auto saved = f.Classic({23, 15, 22, 21, 20});
    for (const auto id : saved.RecordOrder) {
        auto* member = f.Birth(id);
        member->Position(LotTilePos::OUT_OF_WORLD);
        member->MultitileGroup = f.Machine.OwnGroup(new VMMultitileGroup());
        member->MultitileGroup->AddObject(member);
        auto& instance = saved.ObjectData.at(id).Instance;
        instance = std::make_shared<OBJMInstance>();
        instance->OBJT = &type;
        instance->ObjectData.resize(OBJMInstance::ObjectDataCount);
        instance->HasMultitileData = id != 15;
        instance->MultitileData.MultitileParentID = id > 20 ? 20 : 0;
        instance->MultitileData.GroupX = id - 20;
    }
    Check(FSO::SimAntics::Utils::VMTS1ObjectGroups::Restore(&f.Machine, saved, {}) == 2,
          "classic group and singleton were not both restored");

    auto* root = f.Machine.GetObjectById(20);
    auto* group = root->MultitileGroup;
    std::vector<int16_t> order;
    for (size_t i = 0; i < group->Objects.size(); ++i) {
        const auto id = group->Objects[i]->ObjectID;
        order.push_back(id);
        Check(group->Offsets[i].x == (id - 20) * 16 + 8,
              "restored member lost its offset");
    }
    Check(order == std::vector<int16_t>{20, 23, 22, 21},
          "compressed sibling order did not survive group restoration");

    VMThread thread(&f.Context, root, 16);
    VMStackFrame frame;
    frame.Thread = &thread;
    frame.Caller = frame.Callee = root;
    frame.Locals = {20};
    Primitives::VMSetToNext primitive;
    Primitives::VMSetToNextOperand operand;
    operand.SearchType(Primitives::VMSetToNextSearchType::PartOfAMultipartTile);
    operand.TargetOwner = Scopes::VMVariableScope::Local;
    const auto advance = [&](int16_t expected, VMPrimitiveExitCode result) {
        Check(primitive.Execute(&frame, &operand) == result && frame.Locals[0] == expected,
              "multitile search returned a different member or failure cursor");
    };
    for (const auto id : {23, 22, 21, 20})
        advance(id, VMPrimitiveExitCode::GOTO_TRUE);
    for (const auto id : {0, 15, 99}) {
        frame.Locals[0] = id;
        advance(0, VMPrimitiveExitCode::GOTO_FALSE);
    }
    group->MultiTile = false;
    frame.Locals[0] = 23;
    advance(22, VMPrimitiveExitCode::GOTO_TRUE);
    group->RemoveObject(root);
    frame.Locals[0] = 21;
    advance(23, VMPrimitiveExitCode::GOTO_TRUE);
    frame.Locals[0] = 20;
    advance(0, VMPrimitiveExitCode::GOTO_FALSE);
    f.Definition.MasterID = 0;
    frame.Locals[0] = 23;
    advance(0, VMPrimitiveExitCode::GOTO_FALSE);
}
void Unknown(){
    Fixture f;f.Birth(20);f.Birth(4);auto saved=f.Classic({20});
    Check(!f.Machine.EstablishTS1ObjectManagerOrderFromClassic(saved)&&!f.Machine.TS1ObjectManagerOrderKnown&&f.Machine.TS1ObjectManagerOrder.empty(),"unknown extra births gained provenance from ID order");
    saved=f.Classic({4,20});Check(f.Machine.EstablishTS1ObjectManagerOrderFromClassic(saved),"complete disk domain did not establish authoritative order");
    saved=f.Classic({4,20,31});Check(!f.Machine.EstablishTS1ObjectManagerOrderFromClassic(saved)&&f.Machine.TS1ObjectManagerOrder.empty(),"missing historical record claimed a complete original manager");
}
OBJTEntry Type(){
    st::Writer out(st::Endian::Little);out.WriteUInt32(0xf093a511);for(int i=0;i<4;++i)out.WriteUInt16(0);
    out.WriteUInt16(1);out.WriteUInt16(uint16_t(OBJDType::Normal));for(auto c:std::string("fixture"))out.WriteByte(c);out.WriteByte(0);
    auto bytes=out.TakeArray();st::Reader input(bytes);return OBJTEntry(input,2);
}
void RecordOrder(){
    auto type=Type();const auto resource=[&](uint16_t){OBJMResource r;r.OBJT=&type;return r;};
    const auto record=[&](int id){OBJMRecordOut r;r.ObjectID=id;r.TypeID=1;r.HasLinkedSlot=false;r.Instance.OBJT=&type;r.Instance.Level=1;
        r.Instance.ObjectData.resize(OBJMInstance::ObjectDataCount);r.Instance.ObjectData[11]=id;r.Instance.StackFlags=512;return r;};
    const auto decode=[&](OBJM& objects,const std::vector<OBJMRecordOut>& records){auto bytes=WriteOBJMChunk(0,0x33,records,{});st::Reader input(bytes);objects.Read(nullptr,input);return objects.Prepare(resource);};
    OBJM objects;Check(decode(objects,{record(20),record(4),record(15)}),"compressed fixture could not reopen");
    Check(objects.RecordOrder==std::vector<int32_t>{20,4,15}&&objects.ObjectData.begin()->first==4,"compressed record order collapsed into map order");
    Check(!decode(objects,{record(20),record(20)})&&!objects.Decoded&&objects.RecordOrder.empty(),"duplicate compressed records inherited prior order");
    Check(decode(objects,{})&&objects.RecordOrder.empty()&&objects.ObjectData.empty(),"empty snapshot retained stale manager order");
}
}
int main(){try{VM::UseWorld(false);Lifecycle();GeneralSearch();CategorySearch();GroupSuccessors();Unknown();RecordOrder();std::printf("PASS TS1 object manager order: %d checks\n",checks);return 0;}catch(const std::exception& e){std::fprintf(stderr,"FAIL %s\n",e.what());return 1;}}
