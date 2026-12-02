/* SPDX-License-Identifier: MPL-2.0 */
#include "files/LotRezoneTransaction.h"
#include "files/formats/iff/IffRawFile.h"
#include "files/formats/iff/IffFile.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <filesystem>
#include <iostream>
using namespace FSO::Files;
using Tx=LotRezoneTransaction;
namespace fs=std::filesystem;
// No IffFile is constructed in this fixture: its open-reader registry is empty.
#ifdef ODH_ISOLATED_JOURNAL_TEST
int FSO::Files::Formats::IFF::IffFile::DetachSource(const std::string&){return 0;}
#endif
using Bytes=std::vector<uint8_t>;
Bytes iff(unsigned x){FSO::Files::Formats::IFF::IffRawFile f;f.Set("TEST",1,{uint8_t(x)});return f.Write();}
Bytes read(const fs::path& p){Bytes b;bool exists=false;std::string e;assert(Tx::Read(p.string(),b,exists,e));assert(exists);return b;}
void put(const fs::path& p,const Bytes& b){std::string e;assert(SafeFile::Write(p.string(),b,&e));}
int main(){
 // Never accept a profile path. Atomically create a fresh, exclusively owned
 // temporary sandbox, and clean only that sandbox on every exit path.
 fs::path sandbox;bool created=false;
 const auto nonce=std::chrono::high_resolution_clock::now().time_since_epoch().count();
 for(unsigned i=0;i<32&&!created;++i){
  sandbox=fs::temp_directory_path()/("odh-rezone-fixture-"+std::to_string(nonce)+"-"+std::to_string(i));
  std::error_code ec;created=fs::create_directory(sandbox,ec);
  if(ec&&ec!=std::errc::file_exists)throw std::runtime_error("Cannot create exclusive converter fixture");
 }
 if(!created)throw std::runtime_error("Cannot reserve converter fixture");
 struct Cleanup {fs::path owned;~Cleanup(){std::error_code ec;fs::remove_all(owned,ec);}} cleanup{sandbox};
 fs::path root=sandbox/"UserData";fs::create_directories(root/"Houses");std::string error;
 auto reset=[&]{for(const auto& it:fs::directory_iterator(root))if(it.is_regular_file())fs::remove(it.path());for(const auto& it:fs::directory_iterator(root/"Houses"))fs::remove(it.path());put(root/"Neighborhood.iff",iff(1));put(root/"Houses/House56.iff",iff(2));};
 auto changes=[&]{std::vector<Tx::Change> v;for(unsigned slot=1;slot<=3;++slot){Tx::Change c;assert(Tx::Capture(root.string(),56,slot,iff(10+slot),c,error));v.push_back(c);}return v;};
 auto old=[&]{assert(read(root/"Neighborhood.iff")==iff(1));assert(read(root/"Houses/House56.iff")==iff(2));assert(!fs::exists(root/"LotZoning.iff"));assert(!fs::exists(root/".odh-rezone-journal"));};
 unsigned cases=0;
 for(unsigned fail=1;fail<=4;++fail){reset();auto v=changes();assert(!Tx::Commit(root.string(),56,v,error,[&](unsigned step){return step==fail;}));old();++cases;}
 for(unsigned crash=1;crash<=4;++crash){reset();auto v=changes();try{Tx::Commit(root.string(),56,v,error,[&](unsigned step)->bool{if(step==crash)throw std::runtime_error("crash");return false;});assert(false);}catch(const std::runtime_error&){}assert(fs::exists(root/".odh-rezone-journal"));assert(Tx::Recover(root.string(),error));old();++cases;}
 reset();auto v=changes();assert(Tx::Commit(root.string(),56,v,error));for(auto& c:v)assert(read(root/Tx::Relative(c.Slot,56))==c.After);assert(!fs::exists(root/".odh-rezone-journal"));++cases;
 // Changing zoning and the active description is one operation, whether
 // the property still has a family to evict or is already vacant.
 auto zoningWithDescription = [&](bool occupied) {
  reset();
  put(root/"Houses/NeighborhoodDesc.iff", iff(4));
  auto entries = changes();
  if (!occupied) entries.erase(entries.begin());
  Tx::Change details;
  assert(Tx::Capture(root.string(),56,4,iff(14),details,error));
  entries.insert(entries.begin(), std::move(details));
  return entries;
 };
 for (bool occupied : {false,true}) {
  const unsigned attempts = occupied ? 5 : 4;
  for (unsigned step=1; step<=attempts; ++step) {
   const auto entries = zoningWithDescription(occupied);
   assert(!Tx::Commit(root.string(),56,entries,error,[&](unsigned n){return n==step;}));
   old();
   assert(read(root/"Houses/NeighborhoodDesc.iff")==iff(4));
   ++cases;
  }
  const auto entries = zoningWithDescription(occupied);
  assert(Tx::Commit(root.string(),56,entries,error));
  assert(read(root/"Houses/NeighborhoodDesc.iff")==iff(14));
  assert(read(root/"Neighborhood.iff")==iff(occupied ? 11 : 1));
  ++cases;
 }
 // Eviction publishes the family and old property together, without zoning.
 for(unsigned step=1;step<=3;++step){
  reset();v=changes();v.pop_back();
  assert(!Tx::Commit(root.string(),56,v,error,[&](unsigned n){return n==step;}));
  old();++cases;
 }
 reset();v=changes();v.pop_back();
 try {
  Tx::Commit(root.string(),56,v,error,[](unsigned n)->bool{
   if(n==2)throw std::runtime_error("interrupted eviction");
   return false;
  });
  assert(false);
 } catch(const std::runtime_error&) {}
 assert(Tx::Recover(root.string(),error));old();++cases;
 reset();v=changes();v.pop_back();
 assert(Tx::Commit(root.string(),56,v,error));
 assert(read(root/"Neighborhood.iff")==iff(11));
 assert(read(root/"Houses/House56.iff")==iff(12));
 assert(!fs::exists(root/"LotZoning.iff")&&!fs::exists(root/".odh-rezone-journal"));++cases;
 // A direct editor publishes its house and locale-specific description together.
 for (int house : {68, 85}) {
  const auto editedHouse = root / ("Houses/House" + std::to_string(house) + ".iff");
  const auto description = root / (house == 68 ? "Houses/NeighborhoodDesc.iff" : "Houses/STDesc.iff");
  auto editingChanges = [&]{
   reset();
   put(editedHouse, iff(20));
   put(description, iff(30));
   std::vector<Tx::Change> result;
   for (auto slot : {1u, 2u, 4u}) {
    Tx::Change change;
    assert(Tx::Capture(root.string(), house, slot, iff(40 + slot), change, error));
    result.push_back(std::move(change));
   }
   return result;
  };
  for (auto step : {3u, 4u}) {
   auto edits = editingChanges();
   assert(!Tx::Commit(root.string(), house, edits, error, [&](unsigned n){return n == step;}));
   assert(read(root / "Neighborhood.iff") == iff(1));
   assert(read(editedHouse) == iff(20));
   assert(read(description) == iff(30));
   assert(!fs::exists(root / ".odh-rezone-journal"));
   ++cases;
  }
  auto edits = editingChanges();
  assert(Tx::Commit(root.string(), house, edits, error));
  assert(read(editedHouse) == iff(42));
  assert(read(description) == iff(44));
  assert(!fs::exists(root / "LotZoning.iff"));
  ++cases;
 }
 // A failed house write must not rewrite the unchanged house during rollback.
 reset();v=changes();v.pop_back();
 const auto housePath=root/"Houses/House56.iff";
 fs::last_write_time(housePath,fs::file_time_type::clock::now()-std::chrono::hours(1));
 const auto beforeFault=fs::last_write_time(housePath);
 assert(!Tx::Commit(root.string(),56,v,error,[](unsigned n){return n==2;}));
 assert(fs::last_write_time(housePath)==beforeFault);
 old();++cases;
 // A journal may never change ownership and zoning without the old property.
 reset();v=changes();v.erase(v.begin()+1);
 assert(!Tx::Commit(root.string(),56,v,error));old();++cases;
 // Actorless vacant lots do not touch Neighborhood.iff; a template-only
 // house is published as a private override and can also roll back to absence.
 reset();v=changes();v.erase(v.begin());assert(Tx::Commit(root.string(),56,v,error));
 assert(read(root/"Neighborhood.iff")==iff(1));assert(read(root/"Houses/House56.iff")==iff(12));++cases;
 reset();fs::remove(root/"Houses/House56.iff");v=changes();v.erase(v.begin());
 assert(!Tx::Commit(root.string(),56,v,error,[](unsigned n){return n==2;}));
 assert(!fs::exists(root/"Houses/House56.iff")&&!fs::exists(root/"LotZoning.iff"));assert(read(root/"Neighborhood.iff")==iff(1));++cases;
 // Capture a real pending journal, then exercise the writer's rename gaps.
 for(unsigned state=0;state<5;++state){reset();v=changes();try{Tx::Commit(root.string(),56,v,error,[](unsigned step)->bool{if(step==2)throw std::runtime_error("crash");return false;});}catch(...){}
  auto dest=root/"Neighborhood.iff";auto journal=root/".odh-rezone-journal";
  if(state==0){fs::rename(dest,dest.string()+".bak");put(dest.string()+".new",iff(11));}
  if(state==1){fs::rename(dest,dest.string()+".bak");put(dest.string()+".new",Bytes{1,2,3});}
  if(state==2)fs::rename(journal,journal.string()+".new");
  if(state==3)fs::rename(journal,journal.string()+".bak");
  if(state==4){put(journal.string()+".new",Bytes{1,2,3});}
  assert(Tx::Recover(root.string(),error));old();++cases;
 }
 // Commit marker under .new: files were published, marker flush completed,
 // rename was interrupted. Recovery must retain the new transaction.
 reset();v=changes();try{Tx::Commit(root.string(),56,v,error,[](unsigned n)->bool{if(n==4)throw std::runtime_error("crash");return false;});}catch(...){}
 {auto b=read(root/".odh-rezone-journal");uint64_t hash=1469598103934665603ULL;for(auto x:b){hash^=x;hash*=1099511628211ULL;}Bytes marker={'O','D','H','C',1};for(unsigned n=0;n<8;++n)marker.push_back(uint8_t(hash>>(n*8)));put(root/".odh-rezone-commit.new",marker);}
 bool committed=false;assert(Tx::Recover(root.string(),error,&committed)&&committed);for(auto& c:v)assert(read(root/Tx::Relative(c.Slot,56))==c.After);++cases;
 // Manual edit after an interrupted transaction blocks rollback, retaining it.
 reset();v=changes();try{Tx::Commit(root.string(),56,v,error,[](unsigned n)->bool{if(n==2)throw std::runtime_error("crash");return false;});}catch(...){}
 put(root/"Neighborhood.iff",iff(99));assert(!Tx::Recover(root.string(),error));assert(read(root/"Neighborhood.iff")==iff(99));assert(fs::exists(root/".odh-rezone-journal"));++cases;
 reset();v=changes();put(root/".odh-rezone-journal",{0,1,2});assert(!Tx::Recover(root.string(),error));assert(fs::exists(root/".odh-rezone-journal"));++cases;
 reset();fs::path outside=root.parent_path()/"journal-outside.iff";put(outside,iff(77));fs::create_symlink(outside,root/"LotZoning.iff.new");Tx::Change c;assert(!Tx::Capture(root.string(),56,3,iff(3),c,error));assert(read(outside)==iff(77));++cases;
 fs::remove(root/"LotZoning.iff.new");fs::remove(outside);
 // A two-person CAS save publishes both files before the new roster. Failure
 // or interruption at any step restores the pre-CAS save and both absent files.
 fs::create_directories(root/"Characters");
 const auto familyChanges = [&] {
  std::vector<Tx::Change> entries(3);
  assert(Tx::CaptureCharacter(root.string(), 0, 5, 12, entries[0], error));
  assert(Tx::CaptureCharacter(root.string(), 0, 6, 13, entries[1], error));
  entries[0].After = iff(20);
  entries[1].After = iff(21);
  assert(Tx::Capture(root.string(), 0, 1, iff(22), entries[2], error));
  return entries;
 };
 for (bool interrupted : {false,true}) for (unsigned fail = 1; fail <= 4; ++fail) {
  reset();
  const auto family = familyChanges();
  try {
   assert(!Tx::Commit(root.string(), 0, family, error, [&](unsigned step) {
    if (interrupted && step == fail) throw std::runtime_error("interrupted CAS save");
    return step == fail;
   }));
   assert(!interrupted);
  } catch (const std::runtime_error&) {
   assert(interrupted && fs::exists(root/".odh-rezone-journal"));
   assert(Tx::Recover(root.string(), error));
  }
  assert(fs::is_empty(root/"Characters"));
  old();
  ++cases;
 }
 reset();
 const auto brokenFamily = familyChanges();
 try {
  Tx::Commit(root.string(), 0, brokenFamily, error, [](unsigned step) {
   if (step==2) throw std::runtime_error("interrupted write");
   return false;
  });
  assert(false);
 } catch (const std::runtime_error&) {}
 const auto incomplete=root/"Characters/User00013.iff.new";
 const auto& complete=brokenFamily[1].After;
 put(incomplete,Bytes(complete.begin(),complete.begin()+31));
 assert(Tx::Recover(root.string(),error));
 assert(fs::is_empty(root/"Characters"));
 old();
 ++cases;
 put(incomplete,{1,2,3});
 assert(!Tx::Commit(root.string(),0,brokenFamily,error));
 assert(read(incomplete)==Bytes({1,2,3}));
 old();
 fs::remove(incomplete);
 ++cases;
 const auto family = familyChanges();
 assert(Tx::Commit(root.string(), 0, family, error));
 assert(read(root/"Neighborhood.iff")==iff(22));
 assert(read(root/"Characters/User00012.iff")==iff(20));
 assert(read(root/"Characters/User00013.iff")==iff(21));
 assert(!fs::exists(root/".odh-rezone-journal"));
 ++cases;
 // Deletion uses a distinct v4 journal with existing character preimages.
 // The lowercase file also verifies that its spelling survives recovery.
 const auto first = root/"Characters/User00012.iff";
 const auto second = root/"Characters/user00013.iff";
 const auto roster = root/"Neighborhood.iff";
 const auto journal = root/".odh-rezone-journal";
 const auto receipt = root/".odh-rezone-commit";
 const auto backup = [](const fs::path& p){ return fs::path(p.string()+".bak"); };
 const auto stage = [](const fs::path& p){ return fs::path(p.string()+".new"); };
 const auto deleteChanges = [&] {
  reset();
  for (const auto& file:fs::directory_iterator(root/"Characters")) fs::remove(file.path());
  put(first,iff(50));put(second,iff(51));
  std::vector<Tx::Change> entries(3);
  assert(Tx::CaptureCharacterRemoval(root.string(),5,12,entries[0],error));
  assert(Tx::CaptureCharacterRemoval(root.string(),6,13,entries[1],error,true));
  assert(Tx::Capture(root.string(),0,1,iff(52),entries[2],error));
  return entries;
 };
 const auto beforeDelete = [&] {
  assert(read(first)==iff(50)&&read(second)==iff(51)&&read(roster)==iff(1));
  assert(!fs::exists(backup(first))&&!fs::exists(backup(second)));
  assert(!fs::exists(journal)&&!fs::exists(receipt));
 };
 const auto afterDelete = [&] {
  assert(!fs::exists(first)&&!fs::exists(second)&&read(roster)==iff(52));
  assert(fs::is_empty(root/"Characters"));
  assert(!fs::exists(journal)&&!fs::exists(receipt));
 };
 const auto interruptDelete = [&](const auto& entries,unsigned stop,unsigned version=4) {
  bool interrupted=false;
  try {
   Tx::Commit(root.string(),0,entries,error,[&](unsigned step) {
    if (step==stop) throw std::runtime_error("interrupted removal");
    return false;
   });
  } catch (const std::runtime_error&) { interrupted=true; }
  assert(interrupted&&fs::exists(journal));
  assert(read(journal).at(4)==version);
 };
 for (unsigned step=1;step<=4;++step) {
  auto entries=deleteChanges();
  assert(!Tx::Commit(root.string(),0,entries,error,[&](unsigned n){return n==step;}));
  beforeDelete();++cases;
  entries=deleteChanges();interruptDelete(entries,step);
  bool committed=true;
  assert(Tx::Recover(root.string(),error,&committed)&&!committed);
  beforeDelete();++cases;
 }
 for (bool partial : {false,true}) {
  const auto entries=deleteChanges();interruptDelete(entries,3);
  fs::rename(roster,backup(roster));
  const auto& bytes=entries.back().After;
  put(stage(roster),partial?Bytes(bytes.begin(),bytes.begin()+31):bytes);
  assert(Tx::Recover(root.string(),error));
  assert(!fs::exists(stage(roster))&&!fs::exists(backup(roster)));
  beforeDelete();++cases;
 }
 auto entries=deleteChanges();interruptDelete(entries,4);
 {
  uint64_t hash=1469598103934665603ULL;
  for(auto byte:read(journal)){hash^=byte;hash*=1099511628211ULL;}
  Bytes marker={'O','D','H','C',1};
  for(unsigned n=0;n<8;++n)marker.push_back(uint8_t(hash>>(n*8)));
  put(stage(receipt),marker);
 }
 fs::remove(backup(first)); // committed cleanup can itself be interrupted
 assert(Tx::Recover(root.string(),error,&committed)&&committed);
 afterDelete();++cases;
 // A second family file or neighbourhood staging conflict must not alter
 // the already staged first character until the conflict is resolved.
 for(const auto& conflict:{stage(second),stage(roster),backup(second)}) {
  entries=deleteChanges();interruptDelete(entries,2);
  put(conflict,{101,102,103});
  assert(!Tx::Recover(root.string(),error));
  assert(read(conflict)==Bytes({101,102,103}));
  assert(!fs::exists(first)&&read(backup(first))==iff(50)&&fs::exists(journal));
  fs::remove(conflict);
  assert(Tx::Recover(root.string(),error));
  beforeDelete();++cases;
 }
 entries=deleteChanges();
 put(stage(roster),iff(53));
 assert(!Tx::Commit(root.string(),0,entries,error));
 assert(read(stage(roster))==iff(53));
 fs::remove(stage(roster));beforeDelete();++cases;
 entries=deleteChanges();
 put(stage(second),iff(54));
 assert(!Tx::Commit(root.string(),0,entries,error));
 assert(read(stage(second))==iff(54));
 fs::remove(stage(second));beforeDelete();++cases;
 entries=deleteChanges();
 fs::create_directory(stage(second));
 assert(!Tx::Commit(root.string(),0,entries,error));
 assert(fs::is_directory(stage(second)));
 fs::remove(stage(second));beforeDelete();++cases;
 entries=deleteChanges();
 entries[1].After=iff(51);
 assert(!Tx::Commit(root.string(),0,entries,error));beforeDelete();++cases;
 entries=deleteChanges();
 entries[1].RemoveCharacter=false;
 assert(!Tx::Commit(root.string(),0,entries,error));beforeDelete();++cases;
 entries=deleteChanges();
 entries[1].CharacterNumber=12;
 assert(!Tx::Commit(root.string(),0,entries,error));beforeDelete();++cases;
 entries=deleteChanges();
 std::swap(entries[0],entries[2]);
 assert(!Tx::Commit(root.string(),0,entries,error));beforeDelete();++cases;
 entries=deleteChanges();
 assert(!Tx::CaptureCharacterRemoval(root.string(),5,13,c,error));beforeDelete();++cases;
 fs::create_symlink(first,root/"Characters/User00014.iff");
 assert(!Tx::CaptureCharacterRemoval(root.string(),5,14,c,error));
 assert(read(first)==iff(50));
 fs::remove(root/"Characters/User00014.iff");beforeDelete();++cases;
 entries=deleteChanges();
 assert(Tx::Commit(root.string(),0,entries,error));afterDelete();++cases;

 // Deleting a family with saved visits stages every affected snapshot and
 // removes the characters in the same transaction as the roster.
 const auto otherHouse=root/"Houses/House07.iff";
 const auto visit=root/"Visits/Family24/Visit3.iff";
 fs::create_directories(visit.parent_path());
 const auto snapshotDeletion = [&] {
  auto removal=deleteChanges();
  put(otherHouse,iff(61));
  put(visit,iff(62));
  std::vector<Tx::Change> snapshots(3);
  assert(Tx::CaptureHouseReplacement(root.string(),56,snapshots[0],error));
  assert(Tx::CaptureHouseReplacement(root.string(),7,snapshots[1],error));
  assert(Tx::CaptureVisitReplacement(root.string(),24,3,snapshots[2],error));
  snapshots[0].After=iff(63);
  snapshots[1].After=iff(64);
  snapshots[2].After=iff(65);
  for(auto& entry:removal)snapshots.push_back(std::move(entry));
  return snapshots;
 };
 const auto oldSnapshots = [&] {
  assert(read(housePath)==iff(2)&&read(otherHouse)==iff(61)&&read(visit)==iff(62));
  for(const auto& path:{housePath,otherHouse,visit})
   assert(!fs::exists(backup(path))&&!fs::exists(stage(path)));
  beforeDelete();
 };
 const auto newSnapshots = [&] {
  assert(read(housePath)==iff(63)&&read(otherHouse)==iff(64)&&read(visit)==iff(65));
  for(const auto& path:{housePath,otherHouse,visit})
   assert(!fs::exists(backup(path))&&!fs::exists(stage(path)));
  afterDelete();
 };
 for(unsigned step=1;step<=7;++step) {
  entries=snapshotDeletion();
  assert(!Tx::Commit(root.string(),0,entries,error,[&](unsigned n){return n==step;}));
  oldSnapshots();++cases;
  entries=snapshotDeletion();
  interruptDelete(entries,step,5);
  assert(Tx::Recover(root.string(),error,&committed)&&!committed);
  oldSnapshots();++cases;
 }
 entries=snapshotDeletion();
 interruptDelete(entries,3,5);
 fs::rename(visit,backup(visit));
 const auto& stagedBytes=entries[2].After;
 put(stage(visit),Bytes(stagedBytes.begin(),stagedBytes.begin()+31));
 assert(Tx::Recover(root.string(),error));
 oldSnapshots();++cases;
 entries=snapshotDeletion();
 interruptDelete(entries,6,5);
 put(otherHouse,iff(70));
 assert(!Tx::Recover(root.string(),error));
 assert(read(otherHouse)==iff(70)&&read(housePath)==iff(63));
 assert(!fs::exists(first)&&read(backup(first))==iff(50)&&fs::exists(journal));
 put(otherHouse,iff(64));
 assert(Tx::Recover(root.string(),error));
 oldSnapshots();++cases;
 entries=snapshotDeletion();
 put(visit,iff(70));
 assert(!Tx::Commit(root.string(),0,entries,error));
 assert(read(visit)==iff(70)&&read(first)==iff(50)&&!fs::exists(journal));++cases;
 entries=snapshotDeletion();
 const auto duplicate=entries[1];
 entries.insert(entries.begin(),duplicate);
 assert(!Tx::Commit(root.string(),0,entries,error));
 oldSnapshots();++cases;
 entries=snapshotDeletion();
 std::swap(entries[2],entries[3]);
 assert(!Tx::Commit(root.string(),0,entries,error));
 oldSnapshots();++cases;
 fs::rename(visit.parent_path(),root/"Visits/Other");
 fs::create_directory_symlink(root/"Visits/Other",visit.parent_path());
 assert(!Tx::CaptureVisitReplacement(root.string(),24,3,c,error));
 assert(read(root/"Visits/Other/Visit3.iff")==iff(62));
 fs::remove(visit.parent_path());
 fs::rename(root/"Visits/Other",visit.parent_path());
 oldSnapshots();++cases;
 entries=snapshotDeletion();
 assert(!Tx::Commit(root.string(),0,entries,error,[&](unsigned step) {
  if(step==3)put(visit,iff(70));
  return false;
 }));
 assert(read(visit)==iff(70)&&read(housePath)==iff(63)&&fs::exists(journal));
 put(visit,iff(62));
 assert(Tx::Recover(root.string(),error));
 oldSnapshots();++cases;
 entries=snapshotDeletion();
 interruptDelete(entries,7,5);
 {
  uint64_t hash=1469598103934665603ULL;
  for(auto byte:read(journal)){hash^=byte;hash*=1099511628211ULL;}
  Bytes marker={'O','D','H','C',1};
  for(unsigned n=0;n<8;++n)marker.push_back(uint8_t(hash>>(n*8)));
  put(stage(receipt),marker);
 }
 fs::remove(backup(first));
 assert(Tx::Recover(root.string(),error,&committed)&&committed);
 newSnapshots();++cases;
 entries=snapshotDeletion();
 assert(Tx::Commit(root.string(),0,entries,error));
 newSnapshots();++cases;
 std::cout<<cases<<" journal commit/rollback/restart/rename-gap/conflict/symlink cases passed; actual SafeFile/FilePool, empty IffFile registry adapter\n";
}
