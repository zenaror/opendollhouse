// SPDX-License-Identifier: MPL-2.0
// Direct Capture must synchronize the only financial authority, classic SIMI.
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/engine/VMThread.h"
#include "simantics/primitives/VMTS1Budget.h"
#include "simantics/utils/VMTS1InteractionCheckpoint.h"
#include "simantics/utils/VMTS1BudgetPersistence.h"
#include "files/formats/iff/IffRawFile.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/SIMI.h"
#include "files/formats/iff/chunks/OBJM.h"
#include "files/formats/iff/chunks/OBJMWriter.h"
#include "files/formats/iff/chunks/ODHI.h"
#include "files/formats/iff/chunks/ODMP.h"
#include "ts1_offworld_checkpoint_fixture.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include <cstdio>
#include <stdexcept>
using namespace FSO::SimAntics;
using namespace FSO::SimAntics::Engine;
using namespace FSO::SimAntics::Engine::Utils;
using namespace FSO::SimAntics::Primitives;
using namespace FSO::Files::Formats::IFF;
using namespace FSO::Files::Formats::IFF::Chunks;
static int checks=0;static void need(bool ok,const char* why){if(!ok)throw std::runtime_error(why);++checks;}
template<class F>static void rejected(F f,const char* why){bool caught=false;try{f();}catch(const std::exception&){caught=true;}need(caught,why);}
static OBJTEntry type(uint32_t guid){st::Writer w(st::Endian::Little);w.WriteUInt32(guid);for(int i=0;i<4;++i)w.WriteUInt16(0);w.WriteUInt16(1);w.WriteUInt16(uint16_t(OBJDType::Normal));w.WriteByte('x');w.WriteByte(0);auto b=w.TakeArray();st::Reader r(b);return OBJTEntry(r,2);}
static void fixtureArchitecture(VMContext& context) {
 context.Architecture(std::make_unique<VMArchitecture>(8,8,nullptr,&context));
 context.RebuildEnvironmentGeometry();
}
static void legacyCandidate() {
 VMContext ctx(nullptr);VM vm(&ctx,nullptr);vm.GlobalState.resize(64,0);
 fixtureArchitecture(ctx);
 IffFile resources;FSO::Content::GameObjectResource resource(&resources,nullptr,nullptr,"legacy-finance",true);
 OBJD def;def.GUID=0x87654321;FSO::Content::GameObject object;object.OBJ=&def;object.GUID=def.GUID;object.Resource=&resource;
 VMGameObject entity(&object,nullptr);Entities::VMMultitileGroup group;entity.MultitileGroup=&group;group.AddObject(&entity);vm.AddEntity(&entity);entity.Thread=std::make_unique<VMThread>(&ctx,&entity,16);
 auto typ=type(def.GUID);
 IffRawFile raw;odh::test::WriteOffworldCheckpointGraph(ctx,def,raw);
 SIMI original;original.Version=0x49;original.Unknown3=17;original.Unknown4=9;original.GlobalData.resize(38);original.GlobalTail.resize(26);original.BudgetDays.resize(6);
 st::Writer w(st::Endian::Little);original.Write(nullptr,w);auto legacy=w.ToArray();legacy.resize(174);legacy.resize(198,0);raw.Set("SIMI",1,legacy);
 vm.SetGlobalValue(13,590);VMTS1InteractionCheckpoint::Capture(vm,raw,false,false,10);need(raw.Find("ODHI",1)->Data[0]==10,"legacy fixture checkpoint version");
 SIMI strict;st::Reader strictReader(legacy);rejected([&]{strict.Read(nullptr,strictReader);},"standalone marker-only data accepted as authentic");
 auto originalOnly=raw;originalOnly.Remove("ODHI",1);originalOnly.Remove("ODMP",1);IffFile noNative;noNative.Read(originalOnly.Write());rejected([&]{noNative.Get<SIMI>(1);},"original without ODHI accepted marker-only candidate");
 IffFile candidate;candidate.Read(raw.Write());auto simi=candidate.Get<SIMI>(1);need(simi&&simi->LegacyBudgetCandidate,"explicit legacy envelope selected only as candidate");
 auto objm=candidate.Get<OBJM>(1);need(objm->Prepare([&](uint16_t id){OBJMResource result;if(id==1){result.OBJT=&typ;result.OBJD=&def;}return result;}),"decode legacy object graph");
 need(vm.EstablishTS1ObjectManagerOrderFromClassic(*objm),"establish source manager order before legacy restore");
 auto broken=raw;broken.Remove("ODMP",1);broken.Find("ODHI",1)->Data.pop_back();
 IffFile brokenHouse;brokenHouse.Read(broken.Write());need(brokenHouse.Get<SIMI>(1)->LegacyBudgetCandidate,"truncated graph remains provisional after envelope preflight");
 auto brokenObjm=brokenHouse.Get<OBJM>(1);if(!brokenObjm->Prepare([&](uint16_t id){OBJMResource result;if(id==1){result.OBJT=&typ;result.OBJD=&def;}return result;})) throw std::runtime_error("decode rejected graph fixture: "+brokenObjm->DecodeError);
 auto content=FSO::Content::Content::Get();auto priorProvider=std::move(content->Neighborhood);
 content->Neighborhood=std::make_unique<FSO::Content::TS1::TS1NeighborhoodProvider>(content);
 auto& provider=*content->Neighborhood;FAMI family;family.Budget=912;provider.GameState.ActiveFamily=&family;
 VMTS1Budget::LoadState(&vm,731,{});auto beforeRejected=vm.TS1Budget;auto threadBeforeRejected=entity.Thread.get();
 rejected([&]{VMTS1InteractionCheckpoint::Restore(vm,brokenHouse,false,true);},"truncated candidate graph accepted");
 need(vm.TS1Budget.Purse==beforeRejected.Purse && vm.TS1Budget.Days==beforeRejected.Days && !vm.TS1Budget.LegacyCandidateValidated && entity.Thread.get()==threadBeforeRejected && provider.GameState.ActiveFamily==&family && family.Budget==912,"rejected graph did not publish budget, family, provider or execution state");
 provider.GameState.ActiveFamily=nullptr;content->Neighborhood=std::move(priorProvider);
 auto originalThread=entity.Thread.get();int32_t promoted=0;
 VMTS1InteractionCheckpoint::Restore(vm,candidate,false,true,&promoted);
 need(promoted==590,"legacy graph promotes captured mirrors rather than stale SIMI purse or delta");
 VMTS1Budget::LoadState(&vm,promoted,{});
 need(vm.TS1Budget.LegacyCandidateValidated&&entity.Thread.get()==originalThread,"full validation admits candidate without publishing thread");
 vm.TS1Budget.LegacyPromoted=true;need(VMTS1Budget::Commit(&vm,3,10),"simulated pre-restore EP8 transaction");
 VMTS1InteractionCheckpoint::Restore(vm,candidate);
 need(vm.TS1Budget.Purse==580 && !vm.TS1Budget.LegacyPromoted,"same restore preserves pre-publication transaction and consumes promotion");
 auto rawB=raw;vm.TS1Budget.Initialized=false;vm.SetGlobalValue(13,100);
 VMTS1InteractionCheckpoint::Capture(vm,rawB,false,false,10);VMTS1Budget::LoadState(&vm,580,vm.TS1Budget.Days);
 IffFile candidateB;candidateB.Read(rawB.Write());auto objmB=candidateB.Get<OBJM>(1);
 need(objmB->Prepare([&](uint16_t id){OBJMResource result;if(id==1){result.OBJT=&typ;result.OBJD=&def;}return result;}),"decode second legacy snapshot");
 VMTS1InteractionCheckpoint::Restore(vm,candidateB,false,true);
 VMTS1InteractionCheckpoint::Restore(vm,candidateB);
 need(vm.TS1Budget.Purse==100,"later legacy snapshot uses its own saved purse");
 const auto stale=raw.Write();
 rejected([&]{VMTS1InteractionCheckpoint::Capture(vm,raw,false);},"older legacy snapshot accepted after validating a different save");
 need(raw.Write()==stale,"stale legacy snapshot rejection changed save bytes");
 VMTS1InteractionCheckpoint::Capture(vm,rawB,false);
 st::Reader upgraded(rawB.Find("SIMI",1)->Data);SIMI canonical;canonical.Read(nullptr,upgraded);
 need(rawB.Find("ODHI",1)->Data[0]==VMTS1InteractionCheckpoint::CurrentVersion&&canonical.LoadedPurse()==100&&canonical.BudgetDays.size()==6&&!canonical.LegacyBudgetCandidate,"accepted legacy candidate rewrites authentic SIMI and bound checkpoint");
 auto malformed=legacy;malformed.back()=1;IffRawFile invalid=raw;invalid.Set("SIMI",1,malformed);IffFile invalidHouse;invalidHouse.Read(invalid.Write());rejected([&]{invalidHouse.Get<SIMI>(1);},"nonzero marker-only tail accepted");
}
static void earlyUpgrade() {
 VMContext ctx(nullptr);VM vm(&ctx,nullptr);vm.GlobalState.resize(64);vm.TS1=true;
 for (uint32_t version : {0x12u,0x26u,0x33u}) {
  SIMI input;input.Version=version;input.GlobalData.resize(38);input.Unknown3=100;input.Unknown4=-7;input.UnknownTail={0xde,0xad};input.BudgetDays.resize(6);
  st::Writer wire(st::Endian::Little);input.Write(nullptr,wire);auto sourceBytes=wire.ToArray();st::Reader read(sourceBytes);SIMI decoded;decoded.Read(nullptr,read);
  need(decoded.LoadedPurse()==93,"source delta becomes logical balance");
  VMTS1Budget::LoadState(&vm,decoded.LoadedPurse(),{});need(VMTS1Budget::Commit(&vm,3,10),"upgrade fixture transaction");
  IffRawFile raw;raw.Set("SIMI",1,sourceBytes);FSO::SimAntics::Utils::SyncTS1Budget(vm,raw);
  st::Reader check(raw.Find("SIMI",1)->Data);SIMI saved;saved.Read(nullptr,check);
  need(saved.Version==0x34 && saved.Unknown3==83 && saved.Unknown4==0 && saved.LoadedPurse()==83 && saved.BudgetDays[0].Values()[3]==10 && saved.UnknownTail==input.UnknownTail,"old SIMI upgrades to retaining ledger without replaying delta");
  if(version<0x25) need(saved.LotValue==4500 && saved.ObjectsValue==0 && saved.ArchitectureValue==0,"early metadata defaults survive upgrade");
 }
}
static void sharedRandomState() {
 VMContext ctx(nullptr);VM vm(&ctx,nullptr);vm.GlobalState.resize(64,0);
 VMTS1Budget::LoadState(&vm,100,{});
 need(SIMI::RandomStateOffset(0x49)==154,"DVD v73 shared RNG offset");
 need(SIMI::RandomStateOffset(0x12)==90,"early32global shared RNG offset");
 for(uint32_t version:{0x12u,0x26u,0x34u,0x41u,0x49u})
  for(uint32_t seed:{0u,0x2bb505f3u,0xe195d8f1u,0x80000000u,0xffffffffu}) {
   SIMI input;input.Version=version;input.GlobalData.resize(38,0);input.GlobalData[13]=100;
   input.Unknown3=100;input.GUID1=0x12345678;input.GUID2=7;input.BudgetDays.resize(6);
   st::Writer writer(st::Endian::Little);input.Write(nullptr,writer);
   IffRawFile raw;raw.Set("SIMI",1,writer.ToArray());ctx.RandomSeed=seed;ctx.TS1SimulationRandomSeed=seed^0xa5a5a5a5u;
   FSO::SimAntics::Utils::SyncTS1Budget(vm,raw);
   const auto& bytes=raw.Find("SIMI",1)->Data;st::Reader reader(bytes);SIMI saved;saved.Read(nullptr,reader);
   need(saved.SavedRandomState()==seed,"shared seed zero/sign bits retained, not entropy or GUID1");
   need(saved.SavedSimulationRandomState()==uint32_t(ctx.TS1SimulationRandomSeed),"distinct owner RNG retained independently of shared state");
   const auto at=SIMI::RandomStateOffset(saved.Version);
   uint32_t wire=uint32_t(bytes[at])|(uint32_t(bytes[at+1])<<8)|(uint32_t(bytes[at+2])<<16)|(uint32_t(bytes[at+3])<<24);
   need(wire==seed,"actual staged SIMI contains current shared state at source offset");
   need(ctx.RandomSeed==seed && ctx.TS1SimulationRandomSeed==(seed^0xa5a5a5a5u),"residential save does not advance either random state");
  }
 vm.ApplyTS1FreeWillPreference(false);need(!vm.FreeWillEnabled&&vm.GetGlobalValue(30)==0,"source preference setter clears both states");
 vm.SetGlobalValue(30,42);need(!vm.FreeWillEnabled&&vm.GetGlobalValue(30)==42,"script word independent of preference byte");
 vm.ApplyTS1FreeWillPreference(true);need(vm.FreeWillEnabled&&vm.GetGlobalValue(30)==1,"source preference setter sets both states");
}
int main(){try{
 sharedRandomState();
 VM::UseWorld(false);VMContext ctx(nullptr);VM vm(&ctx,nullptr);vm.GlobalState.resize(64,0);
 fixtureArchitecture(ctx);
 IffFile resources;FSO::Content::GameObjectResource resource(&resources,nullptr,nullptr,"finance-capture",true);
 OBJD def;def.GUID=0x12345678;FSO::Content::GameObject object;object.OBJ=&def;object.GUID=def.GUID;object.Resource=&resource;
 VMGameObject e(&object,nullptr);Entities::VMMultitileGroup group;e.MultitileGroup=&group;group.AddObject(&e);vm.AddEntity(&e);e.Thread=std::make_unique<VMThread>(&ctx,&e,16);
 IffRawFile raw;odh::test::WriteOffworldCheckpointGraph(ctx,def,raw);
 ctx.RandomSeed=3784694001u;ctx.TS1SimulationRandomSeed=1918150980u;
 // Historic fixtures with no initialized owner and no SIMI still capture.
 VMTS1InteractionCheckpoint::Capture(vm,raw,false);need(raw.Find("ODHI",1)&&raw.Find("ODHI",1)->Data[0]==VMTS1InteractionCheckpoint::CurrentVersion,"uninitialized direct overlay uses current version without finance");
 // Nonfinancial direct snapshots still synchronize both authentic SIMI slots.
 SIMI unbudgeted;unbudgeted.Version=0x49;unbudgeted.GlobalData.resize(38);unbudgeted.GlobalTail.resize(26);unbudgeted.BudgetDays.resize(6);
 st::Writer unbudgetedBytes(st::Endian::Little);unbudgeted.Write(nullptr,unbudgetedBytes);raw.Set("SIMI",1,unbudgetedBytes.ToArray());
 VMTS1InteractionCheckpoint::Capture(vm,raw,false);
 st::Reader unbudgetedRead(raw.Find("SIMI",1)->Data);SIMI unbudgetedSaved;unbudgetedSaved.Read(nullptr,unbudgetedRead);
 need(unbudgetedSaved.SavedRandomState()==3784694001u&&unbudgetedSaved.SavedSimulationRandomState()==1918150980u,"unbudgeted direct capture keeps both source RNG words");
 raw.Remove("SIMI",1);
 VMTS1Budget::DaysType days{};days[0][3]=55;days[1][4]=-123;days[5][7]=777;VMTS1Budget::LoadState(&vm,0x12345678,days);
 auto untouched=raw.Write();rejected([&]{VMTS1InteractionCheckpoint::Capture(vm,raw,false);},"initialized capture without SIMI accepted");need(raw.Write()==untouched,"missing SIMI failure mutated IFF");
 SIMI original;original.Version=0x49;original.GlobalData.resize(38,0);original.GlobalTail.resize(26,0);original.Unknown3=17;original.SchedulerCursor=-8;original.GUID1=0x1234;original.UnknownTail={0xde,0xad,0xbe,0xef};original.BudgetDays.resize(6);
 st::Writer source(st::Endian::Little);original.Write(nullptr,source);raw.Set("SIMI",1,source.ToArray());
 auto invalid=raw;invalid.Set("FSOV",1,{1});untouched=invalid.Write();rejected([&]{VMTS1InteractionCheckpoint::Capture(vm,invalid,false);},"conflicting graph accepted");need(invalid.Write()==untouched,"later failure published partial synchronized SIMI");
 auto bad=raw;bad.Find("SIMI",1)->Data.resize(5);untouched=bad.Write();rejected([&]{VMTS1InteractionCheckpoint::Capture(vm,bad,false);},"truncated SIMI accepted");need(bad.Write()==untouched,"bad SIMI changed capture input");
 VMTS1InteractionCheckpoint::Capture(vm,raw,false);auto native=raw.Find("ODHI",1);need(native&&native->Data[0]==VMTS1InteractionCheckpoint::CurrentVersion,"financially bound direct capture uses current version");
 auto rawSimi=raw.Find("SIMI",1);st::Reader sr(rawSimi->Data);SIMI saved;saved.Read(nullptr,sr);
 need(saved.Unknown3==0x12345678&&saved.BudgetDays[0].Values()==days[0]&&saved.BudgetDays[1].Values()==days[1]&&saved.BudgetDays[5].Values()==days[5]&&saved.SchedulerCursor==-8&&saved.SavedSimulationRandomState()==1918150980u&&saved.SavedRandomState()==3784694001u&&saved.UnknownTail==original.UnknownTail,"direct capture synchronized purse and six records without altering metadata");
 auto makeHouse=[&](const std::vector<uint8_t>& simiBytes) {
  auto fixture=raw;
  fixture.Set("SIMI",1,simiBytes);
  auto house=std::make_unique<IffFile>();
  house->Read(fixture.Write());
  auto* types=house->Get<OBJT>(0);
  auto* objects=house->Get<OBJM>(1);
  need(types && objects && objects->Prepare([&](uint16_t id) {
   OBJMResource result;
   if(id==1){result.OBJT=&types->Entries.front();result.OBJD=&def;}
   return result;
  }),"decode classic fixture for restore");
  return house;
 };
 auto house=makeHouse(rawSimi->Data);VMTS1Budget::LoadState(&vm,9,{});
 auto preflightThread=e.Thread.get();auto preflightBudget=vm.TS1Budget;int32_t unused=0;
 ctx.RandomSeed=111;ctx.TS1SimulationRandomSeed=222;
 VMTS1InteractionCheckpoint::Restore(vm,*house,false,true,&unused);
 need(e.Thread.get()==preflightThread&&vm.TS1Budget.Purse==preflightBudget.Purse&&vm.TS1Budget.Days==preflightBudget.Days&&ctx.RandomSeed==111&&ctx.TS1SimulationRandomSeed==222,"full graph validation leaves execution, finance and both RNG states unpublished");
 auto malformedGraph=makeHouse(rawSimi->Data);malformedGraph->Get<ODMP>(1)->Data.back()^=1;
 rejected([&]{VMTS1InteractionCheckpoint::Restore(vm,*malformedGraph,false,true,&unused);},"v11 malformed graph supplement accepted");
 need(e.Thread.get()==preflightThread&&vm.TS1Budget.Purse==preflightBudget.Purse&&vm.TS1Budget.Days==preflightBudget.Days&&ctx.RandomSeed==111&&ctx.TS1SimulationRandomSeed==222,"graph rejection leaves execution, finance and both RNG states untouched");
 auto malformedOwner=makeHouse(rawSimi->Data);
 // Non-departing, finance-bound header: owner u64 follows three one-byte
 // flags, eight binding bytes, forty clock bytes and the shared u64.
 malformedOwner->Get<ODHI>(1)->Data.at(67)^=1;
 rejected([&]{VMTS1InteractionCheckpoint::Restore(vm,*malformedOwner);},"mismatched native/classic owner state accepted");
 need(ctx.RandomSeed==111&&ctx.TS1SimulationRandomSeed==222&&e.Thread.get()==preflightThread,"bad owner header published state");
 VMTS1InteractionCheckpoint::Restore(vm,*house);
 need(VMTS1Budget::GetRawBudget(&vm)==0x12345678&&vm.TS1Budget.Days==days,"direct capture native restore uses synchronized SIMI finance");
 need(ctx.RandomSeed==3784694001u&&ctx.TS1SimulationRandomSeed==1918150980u,"restore preserves distinct shared/owner states");
 auto tampered=rawSimi->Data;tampered.back()^=1;auto badHouse=makeHouse(tampered);auto before=vm.TS1Budget;auto oldThread=e.Thread.get();
 rejected([&]{VMTS1InteractionCheckpoint::Restore(vm,*badHouse);},"stale SIMI binding accepted");need(vm.TS1Budget.Purse==before.Purse&&vm.TS1Budget.Days==before.Days&&e.Thread.get()==oldThread,"bad SIMI binding published partial state");
 // Older explicit output schemas retain their one full-width native seed.
 // They cannot represent the independently evolving corrected owner channel.
 for (uint32_t version : {11u,12u,13u}) {
  const uint64_t historical=UINT64_C(0x12345678fedcba98);
  auto legacy=raw;ctx.RandomSeed=historical;ctx.TS1SimulationRandomSeed=17;
  VMTS1InteractionCheckpoint::Capture(vm,legacy,false,false,version);
  auto oldHouse=makeHouse(legacy.Find("SIMI",1)->Data);
  oldHouse->Get<ODHI>(1)->Data=legacy.Find("ODHI",1)->Data;
  oldHouse->Get<ODMP>(1)->Data=legacy.Find("ODMP",1)->Data;
  need(vm.EstablishTS1ObjectManagerOrderFromClassic(*oldHouse->Get<OBJM>(1)),"establish source manager order for historical restore");
  ctx.RandomSeed=31;ctx.TS1SimulationRandomSeed=47;
  VMTS1InteractionCheckpoint::Restore(vm,*oldHouse);
  need(ctx.RandomSeed==historical&&ctx.TS1SimulationRandomSeed==historical,"legacy high64 stream migrates into both channels without a draw");
  auto modern=legacy;VMTS1InteractionCheckpoint::Capture(vm,modern,false);
  auto migratedHouse=makeHouse(modern.Find("SIMI",1)->Data);
  migratedHouse->Get<ODHI>(1)->Data=modern.Find("ODHI",1)->Data;
  migratedHouse->Get<ODMP>(1)->Data=modern.Find("ODMP",1)->Data;
  ctx.RandomSeed=0;ctx.TS1SimulationRandomSeed=1;
  VMTS1InteractionCheckpoint::Restore(vm,*migratedHouse);
  need(ctx.RandomSeed==historical&&ctx.TS1SimulationRandomSeed==historical,"immediate current-version recapture retains undrawn legacy high bits");
 }
 legacyCandidate();
 earlyUpgrade();
 std::printf("PASS %d TS1 budget persistence checks\n",checks);return 0;
}catch(const std::exception& e){std::fprintf(stderr,"FAIL %s\n",e.what());return 1;}}
