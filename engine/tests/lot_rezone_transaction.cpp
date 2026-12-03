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
static void stageCommitMarker(const fs::path& root) {
 uint64_t hash=1469598103934665603ULL;
 for(auto byte:read(root/".odh-rezone-journal")) {
  hash^=byte;
  hash*=1099511628211ULL;
 }
 Bytes marker={'O','D','H','C',1};
 for(unsigned i=0;i<8;++i)marker.push_back(uint8_t(hash>>(i*8)));
 put(root/".odh-rezone-commit.new",marker);
}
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
 // A trip publishes a new immutable file before its neighbourhood reference.
 // The old generation and other families' saves stay available on rollback.
 const auto visitDir = root/"Visits/Family1";
 fs::create_directories(visitDir);
 const auto priorVisit = visitDir/"Visit1.iff";
 const auto newVisit = visitDir/"Visit2.iff";
 const auto independentVisit = root/"Visits/Family2/Visit8.iff";
 fs::create_directories(independentVisit.parent_path());
 put(priorVisit, iff(60));
 put(independentVisit, iff(61));
 const auto visitChanges = [&] {
  std::vector<Tx::Change> entries(2);
  assert(Tx::CaptureNewVisit(root.string(), 1, 2, entries[0], error));
  entries[0].After = iff(62);
  assert(Tx::Capture(root.string(), 46, 1, iff(42), entries[1], error));
  return entries;
 };
 for (bool interrupted : {false, true}) for (unsigned fail = 1; fail <= 3; ++fail) {
  reset();
  const auto entries = visitChanges();
  try {
   assert(!Tx::Commit(root.string(), 0, entries, error, [&](unsigned step) {
    if (interrupted && step == fail) throw std::runtime_error("interrupted visit save");
    return step == fail;
   }));
   assert(!interrupted);
  } catch (const std::runtime_error&) {
   assert(interrupted && fs::exists(root/".odh-rezone-journal"));
   if (fail == 1) put(newVisit.string()+".new", Bytes{'I', 'F', 'F'});
   assert(Tx::Recover(root.string(), error));
  }
  old();
  assert(read(priorVisit) == iff(60) && read(independentVisit) == iff(61));
  assert(!fs::exists(newVisit) && !SafeFile::HasLeftover(newVisit.string()));
  ++cases;
 }
 reset();
 const auto visitSave = visitChanges();
 fs::create_directory(root/"Neighborhood.iff.new");
 assert(!Tx::Commit(root.string(), 0, visitSave, error));
 old();
 assert(!fs::exists(newVisit));
 fs::remove(root/"Neighborhood.iff.new");
 assert(Tx::Commit(root.string(), 0, visitSave, error));
 assert(read(root/"Neighborhood.iff") == iff(42));
 assert(read(priorVisit) == iff(60) && read(newVisit) == iff(62));
 Tx::Change duplicateGeneration;
 assert(!Tx::CaptureNewVisit(root.string(), 1, 2, duplicateGeneration, error));
 assert(!fs::exists(root/".odh-rezone-journal"));
 ++cases;
 // After a complete marker is staged, a restart must keep both new files.
 reset();
 fs::remove(newVisit);
 const auto pendingVisit = visitChanges();
 try {
  Tx::Commit(root.string(), 0, pendingVisit, error, [](unsigned step) {
   if (step == 3) throw std::runtime_error("interrupted visit commit marker");
   return false;
  });
  assert(false);
 } catch (const std::runtime_error&) {
  stageCommitMarker(root);
 }
 bool visitCommitted=false;
 assert(Tx::Recover(root.string(),error,&visitCommitted) && visitCommitted);
 assert(read(root/"Neighborhood.iff") == iff(42) && read(newVisit) == iff(62));
 assert(read(priorVisit) == iff(60) && read(independentVisit) == iff(61));
 assert(!fs::exists(root/".odh-rezone-journal"));
 ++cases;
 // A new Studio population can need thirty characters and one neighborhood.
 // The neighborhood remains the last publication and the first rollback.
 const auto studioRoot = sandbox / "StudioUserData";
 fs::create_directories(studioRoot / "Characters");
 const auto studioIff = [](const char* type, uint8_t value) {
  FSO::Files::Formats::IFF::IffRawFile file;
  file.Set(type, 1, {value});
  return file.Write();
 };
 const auto studioNeighborhood = studioRoot / "Neighborhood.iff";
 const auto studioBefore = studioIff("NBRS", 1);
 const auto studioAfter = studioIff("NBRS", 2);
 const auto studioCharacter = [](unsigned i) {
  return "Characters/User001" + std::to_string(10 + i) + ".iff";
 };
 const auto studioChanges = [&](unsigned count) {
  std::vector<Tx::Change> entries;
  for (unsigned i = 0; i < count; ++i) {
   Tx::Change change;
   assert(Tx::CaptureStudioCharacter(studioRoot.string(), 110 + i, change, error));
   change.After = studioIff("OBJD", uint8_t(i));
   entries.push_back(std::move(change));
  }
  Tx::Change neighborhood;
  assert(Tx::Capture(studioRoot.string(), 0, 1, studioAfter, neighborhood, error));
  entries.push_back(std::move(neighborhood));
  return entries;
 };
 put(studioNeighborhood, studioBefore);
 auto studioBatch = studioChanges(30);
 for (unsigned step : {31u, 32u}) {
  try {
   Tx::CommitStudioPopulation(studioRoot.string(), studioBatch, error, [&](unsigned n) {
    if (n != step) return false;
    assert(read(studioRoot / studioCharacter(29)) == studioBatch[29].After);
    assert(read(studioNeighborhood) == (step == 31 ? studioBefore : studioAfter));
    throw std::runtime_error("interrupted Studio population");
   });
   assert(false);
  } catch (const std::runtime_error&) {
   assert(Tx::Recover(studioRoot.string(), error));
  }
  assert(read(studioNeighborhood) == studioBefore);
  assert(fs::is_empty(studioRoot / "Characters"));
  assert(!fs::exists(studioRoot / ".odh-rezone-journal"));
  ++cases;
 }
 auto invalidStudioBatch = studioBatch;
 invalidStudioBatch[1].CharacterNumber = invalidStudioBatch[0].CharacterNumber;
 assert(!Tx::CommitStudioPopulation(studioRoot.string(), invalidStudioBatch, error));
 std::swap(invalidStudioBatch.front(), invalidStudioBatch.back());
 assert(!Tx::CommitStudioPopulation(studioRoot.string(), invalidStudioBatch, error));
 assert(read(studioNeighborhood) == studioBefore && fs::is_empty(studioRoot / "Characters"));
 const auto alias = studioRoot / "Characters/user00110.iff";
 put(alias, studioIff("OBJD", 99));
 assert(!Tx::CommitStudioPopulation(studioRoot.string(), studioBatch, error));
 assert(read(alias) == studioIff("OBJD", 99));
 fs::remove(alias);
 assert(Tx::CommitStudioPopulation(studioRoot.string(), studioBatch, error));
 assert(read(studioNeighborhood) == studioAfter);
 for (unsigned i = 0; i < 30; ++i)
  assert(read(studioRoot / studioCharacter(i)) == studioBatch[i].After);
 Tx::Change studioOverwrite;
 assert(!Tx::CaptureStudioCharacter(studioRoot.string(), 110, studioOverwrite, error));
 auto metadataOnly = studioChanges(0);
 metadataOnly.back().After = studioIff("NBRS", 3);
 assert(Tx::CommitStudioPopulation(studioRoot.string(), metadataOnly, error));
 assert(read(studioNeighborhood) == metadataOnly.back().After);
 assert(!fs::exists(studioRoot / ".odh-rezone-journal"));
 ++cases;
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
 stageCommitMarker(root);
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

 // Delete the household's selected archive in the same revision as its
 // characters and roster, preserving surrounding files and exact spelling.
 const auto ownedArchive=root/"Export/Archived household_12.fam";
 const auto foreignArchive=root/"Export/Other household_12.FAM";
 fs::create_directories(ownedArchive.parent_path());
 const auto archiveDeletion = [&](bool snapshots) {
  auto removal=snapshots ? snapshotDeletion() : deleteChanges();
  put(ownedArchive,iff(110));
  put(foreignArchive,iff(111));
  Tx::Change archive;
  assert(Tx::CaptureFamilyExportRemoval(root.string(),ownedArchive.filename().string(),archive,error));
  removal.insert(removal.end()-1,std::move(archive));
  return removal;
 };
 const auto checkArchive = [&](bool removed) {
  if (removed) assert(!fs::exists(ownedArchive));
  else assert(read(ownedArchive)==iff(110));
  assert(!SafeFile::HasLeftover(ownedArchive.string()));
  assert(read(foreignArchive)==iff(111));
 };
 for (bool snapshots : {false,true}) {
  auto removing=archiveDeletion(snapshots);
  for (unsigned step=1; step<=removing.size()+1; ++step) {
   removing=archiveDeletion(snapshots);
   bool reached=false;
   assert(!Tx::Commit(root.string(),0,removing,error,[&](unsigned n) {
    if (n!=step) return false;
    reached=true;
    assert(fs::exists(ownedArchive)==(n<removing.size()));
    return true;
   }));
   assert(reached);
   if (snapshots) oldSnapshots(); else beforeDelete();
   checkArchive(false);++cases;
   removing=archiveDeletion(snapshots);
   interruptDelete(removing,step,9);
   assert(Tx::Recover(root.string(),error,&committed)&&!committed);
   if (snapshots) oldSnapshots(); else beforeDelete();
   checkArchive(false);++cases;
  }
  removing=archiveDeletion(snapshots);
  assert(Tx::Commit(root.string(),0,removing,error));
  if (snapshots) newSnapshots(); else afterDelete();
  checkArchive(true);++cases;
 }
 auto deletingArchive=archiveDeletion(false);
 interruptDelete(deletingArchive,4,9);
 assert(!fs::exists(ownedArchive)&&read(backup(ownedArchive))==iff(110));
 put(stage(ownedArchive),{1,2,3});
 assert(!Tx::Recover(root.string(),error)&&fs::exists(journal));
 assert(!fs::exists(first)&&read(backup(first))==iff(50));
 assert(!fs::exists(ownedArchive)&&read(backup(ownedArchive))==iff(110));
 assert(read(stage(ownedArchive))==Bytes({1,2,3}));
 fs::remove(stage(ownedArchive));
 assert(Tx::Recover(root.string(),error,&committed)&&!committed);
 beforeDelete();checkArchive(false);++cases;
 deletingArchive=archiveDeletion(false);
 interruptDelete(deletingArchive,5,9);
 {
  uint64_t hash=1469598103934665603ULL;
  for (auto byte : read(journal)) { hash^=byte;hash*=1099511628211ULL; }
  Bytes marker={'O','D','H','C',1};
  for (unsigned n=0; n<8; ++n) marker.push_back(uint8_t(hash>>(n*8)));
  put(stage(receipt),marker);
 }
 fs::remove(backup(ownedArchive)); // Interrupted cleanup, after durable commit.
 assert(Tx::Recover(root.string(),error,&committed)&&committed);
 afterDelete();checkArchive(true);++cases;
 deletingArchive=archiveDeletion(false);
 std::swap(deletingArchive[1],deletingArchive[2]);
 assert(!Tx::Commit(root.string(),0,deletingArchive,error));
 beforeDelete();checkArchive(false);++cases;
 deletingArchive=archiveDeletion(false);
 deletingArchive[2].After=iff(112);
 assert(!Tx::Commit(root.string(),0,deletingArchive,error));
 beforeDelete();checkArchive(false);++cases;
 assert(!Tx::CaptureFamilyExportRemoval(root.string(),"../Other household_12.FAM",c,error));
 assert(!Tx::CaptureFamilyExportRemoval(root.string(),"Missing_12.FAM",c,error));
 put(stage(ownedArchive),iff(112));
 assert(!Tx::CaptureFamilyExportRemoval(root.string(),ownedArchive.filename().string(),c,error));
 assert(read(stage(ownedArchive))==iff(112));
 fs::remove(stage(ownedArchive));
 fs::create_symlink(foreignArchive,root/"Export/Linked_12.FAM");
 assert(!Tx::CaptureFamilyExportRemoval(root.string(),"Linked_12.FAM",c,error));
 fs::remove(root/"Export/Linked_12.FAM");
 beforeDelete();checkArchive(false);++cases;

 // A reset replaces the old export and creates the new one in the same
 // update as both fresh characters, the house and the neighbourhood.
 const auto oldExport=root/"Export/Novato_1.FAM";
 const auto newExport=root/"Export/Novato_7.FAM";
 fs::create_directories(oldExport.parent_path());
 const auto tutorialChanges = [&] {
  reset();
  for(const auto& file:fs::directory_iterator(root/"Characters")) fs::remove(file.path());
  for(const auto& file:fs::directory_iterator(root/"Export")) fs::remove(file.path());
  put(otherHouse,iff(70));
  put(oldExport,iff(71));
  std::vector<Tx::Change> result(6);
  assert(Tx::CaptureTutorialCharacter(root.string(),5,12,result[0],error));
  assert(Tx::CaptureTutorialCharacter(root.string(),6,13,result[1],error));
  assert(Tx::CaptureTutorialExport(root.string(),7,"Novato_7.FAM",result[2],error));
  assert(Tx::CaptureTutorialExport(root.string(),8,"Novato_1.FAM",result[3],error));
  for (size_t i=0;i<4;++i) result[i].After=iff(72+i);
  assert(Tx::Capture(root.string(),7,2,iff(76),result[4],error));
  assert(Tx::Capture(root.string(),7,1,iff(77),result[5],error));
  return result;
 };
 const auto beforeTutorial = [&] {
  assert(fs::is_empty(root/"Characters"));
  assert(read(roster)==iff(1)&&read(otherHouse)==iff(70));
  assert(read(oldExport)==iff(71)&&!fs::exists(newExport));
  assert(!fs::exists(journal)&&!fs::exists(receipt));
  assert(!fs::exists(stage(newExport))&&!fs::exists(backup(oldExport)));
 };
 for(bool interrupted:{false,true}) for(unsigned stop=1;stop<=7;++stop) {
  const auto tutorial=tutorialChanges();
  try {
   assert(!Tx::Commit(root.string(),7,tutorial,error,[&](unsigned n) {
    if(interrupted&&n==stop) throw std::runtime_error("interrupted tutorial reset");
    return n==stop;
   }));
   assert(!interrupted);
  } catch(const std::runtime_error&) {
   assert(interrupted&&read(journal).at(4)==6);
   assert(Tx::Recover(root.string(),error));
  }
  beforeTutorial();++cases;
 }
 entries=tutorialChanges();
 try {
  Tx::Commit(root.string(),7,entries,error,[](unsigned n) {
   if(n==3)throw std::runtime_error("interrupted tutorial export");
   return false;
  });
  assert(false);
 } catch(const std::runtime_error&) {}
 put(stage(newExport),{1,2,3});
 assert(!Tx::Recover(root.string(),error)&&fs::exists(journal));
 assert(read(stage(newExport))==Bytes({1,2,3}));
 const auto& exported=entries[2].After;
 put(stage(newExport),Bytes(exported.begin(),exported.begin()+31));
 assert(Tx::Recover(root.string(),error));
 beforeTutorial();++cases;
 for(const auto name:{"../Novato_7.FAM","dir/Novato_7.FAM","dir\\Novato_7.FAM","Novato_7.iff","CON.FAM"}) {
  assert(!Tx::CaptureTutorialExport(root.string(),7,name,c,error));++cases;
 }
 fs::create_symlink(oldExport,newExport);
 assert(!Tx::CaptureTutorialExport(root.string(),7,"Novato_7.FAM",c,error));
 fs::remove(newExport);beforeTutorial();++cases;
 entries=tutorialChanges();
 entries[3].ExportFilename="novato_7.FAM";
 assert(!Tx::Commit(root.string(),7,entries,error));
 beforeTutorial();++cases;
 entries=tutorialChanges();
 assert(Tx::Commit(root.string(),7,entries,error));
 assert(read(newExport)==iff(74)&&read(oldExport)==iff(75));
 assert(read(otherHouse)==iff(76)&&read(roster)==iff(77));
 assert(!fs::exists(journal)&&!fs::exists(receipt));++cases;
 entries=tutorialChanges();
 entries.erase(entries.begin()+3);
 assert(Tx::Commit(root.string(),7,entries,error));
 assert(read(newExport)==iff(74)&&read(oldExport)==iff(71));++cases;

 // A confirmed import writes the new characters and target house before
 // publishing the roster. Every pre-commit failure preserves the old save.
 constexpr int importLot = 9;
 constexpr unsigned firstImportSlot = Tx::FirstImportedCharacter;
 constexpr unsigned firstImportNumber = 120;
 const auto importHouse = root/"Houses/House09.iff";
 const auto importCharacter = [&](unsigned member) {
  return root/"Characters"/("User00"+std::to_string(firstImportNumber+member)+".iff");
 };
 const auto importChanges = [&](unsigned members, bool hasHouse, int destination) {
  reset();
  for (const auto& file : fs::directory_iterator(root/"Characters")) fs::remove(file.path());
  put(first,iff(80));
  if (hasHouse) put(importHouse,iff(81));
  std::vector<Tx::Change> result(members+(destination ? 2 : 1));
  for (unsigned i=0; i<members; ++i) {
   assert(Tx::CaptureCharacter(root.string(),destination,firstImportSlot+i,firstImportNumber+i,result[i],error));
   result[i].After=iff(90+i);
  }
  if (destination) assert(Tx::Capture(root.string(),destination,2,iff(82),result[members],error));
  assert(Tx::Capture(root.string(),destination,1,iff(83),result.back(),error));
  return result;
 };
 const auto checkImport = [&](unsigned members, bool hasHouse, bool published, bool writesHouse=true) {
  assert(read(first)==iff(80));
  assert(read(roster)==iff(published ? 83 : 1));
  if ((published&&writesHouse)||hasHouse) assert(read(importHouse)==iff(published&&writesHouse ? 82 : 81));
  else assert(!fs::exists(importHouse));
  for (unsigned i=0; i<8; ++i) {
   const auto path=importCharacter(i);
   if (published&&i<members) assert(read(path)==iff(90+i));
   else assert(!fs::exists(path));
   assert(!SafeFile::HasLeftover(path.string()));
  }
  for (const auto& path : {roster,importHouse,journal,receipt})
   assert(!SafeFile::HasLeftover(path.string()));
  assert(!fs::exists(journal)&&!fs::exists(receipt));
 };
 for (bool hasHouse : {true,false}) {
  for (bool interrupted : {false,true}) for (unsigned stop=1; stop<=5; ++stop) {
   const auto importing=importChanges(2,hasHouse,importLot);
   bool reached=false;
   try {
    assert(!Tx::Commit(root.string(),importLot,importing,error,[&](unsigned step) {
     if (step!=stop) return false;
     reached=true;
     assert(fs::exists(importCharacter(0))==(step>1));
     assert(fs::exists(importCharacter(1))==(step>2));
     if (step>3||hasHouse) assert(read(importHouse)==iff(step>3 ? 82 : 81));
     else assert(!fs::exists(importHouse));
     assert(read(roster)==iff(step>4 ? 83 : 1));
     if (interrupted) throw std::runtime_error("interrupted family import");
     return true;
    }));
    assert(!interrupted);
   } catch (const std::runtime_error&) {
    assert(interrupted&&read(journal).at(4)==7);
    assert(Tx::Recover(root.string(),error,&committed)&&!committed);
   }
   assert(reached);
   checkImport(2,hasHouse,false);++cases;
  }
  const auto importing=importChanges(2,hasHouse,importLot);
  assert(Tx::Commit(root.string(),importLot,importing,error));
  checkImport(2,hasHouse,true);++cases;
 }
 for (unsigned malformed=0; malformed<3; ++malformed) {
  auto importing=importChanges(2,true,importLot);
  if (malformed==0) std::swap(importing[2],importing[3]);
  if (malformed==1) importing[1].Slot=firstImportSlot+2;
  if (malformed==2) importing[1].CharacterNumber=firstImportNumber;
  assert(!Tx::Commit(root.string(),importLot,importing,error));
  checkImport(2,true,false);++cases;
 }
 const auto maximumImport=importChanges(8,true,importLot);
 assert(!Tx::CaptureCharacter(root.string(),importLot,firstImportSlot+8,firstImportNumber+8,c,error));
 assert(!Tx::CaptureCharacter(root.string(),100,firstImportSlot,firstImportNumber,c,error));
 assert(Tx::Commit(root.string(),importLot,maximumImport,error));
 checkImport(8,true,true);++cases;

 // A family-bin import publishes the character and exports before the
 // roster. A replaced export and an absent one have different preimages.
 const auto binChanges = [&] {
  auto importing=importChanges(1,true,0);
  put(oldExport,iff(84));
  fs::remove(newExport);
  std::vector<Tx::Change> exports(2);
  assert(Tx::CaptureExport(root.string(),0,Tx::ImportExport,newExport.filename().string(),exports[0],error));
  assert(Tx::CaptureExport(root.string(),0,Tx::ImportExport+1,oldExport.filename().string(),exports[1],error));
  exports[0].After=iff(85);
  exports[1].After=iff(86);
  importing.insert(importing.begin()+1,exports.begin(),exports.end());
  return importing;
 };
 const auto checkBin = [&](bool published) {
  checkImport(1,true,published,false);
  assert(read(oldExport)==iff(published ? 86 : 84));
  if (published) assert(read(newExport)==iff(85));
  else assert(!fs::exists(newExport));
  assert(!SafeFile::HasLeftover(oldExport.string())&&!SafeFile::HasLeftover(newExport.string()));
 };
 for (unsigned stop=1; stop<=5; ++stop) {
  const auto importing=binChanges();
  bool reached=false;
  assert(!Tx::Commit(root.string(),0,importing,error,[&](unsigned step) {
   if (step!=stop) return false;
   reached=true;
   assert(fs::exists(importCharacter(0))==(step>1));
   assert(fs::exists(newExport)==(step>2));
   assert(read(oldExport)==iff(step>3 ? 86 : 84));
   assert(read(roster)==iff(step>4 ? 83 : 1));
   return true;
  }));
  assert(reached);
  checkBin(false);++cases;
 }
 const auto binImport=binChanges();
 assert(Tx::Commit(root.string(),0,binImport,error));
 checkBin(true);++cases;

 // Replacing a Magic Town resident retires its automatic MTF in the same
 // transaction that publishes both archives, the characters and the lot.
 constexpr int magicLot=90;
 const auto magicHouse=root/"Houses/House90.iff";
 const auto incomingMagic=root/"Export/Incoming_7.MTF";
 const auto retiringMagic=root/"Export/Resident_1.MtF";
 const auto displacedFamily=root/"Export/Resident_1.FAM";
 const auto manualMagic=root/"Export/Backup Resident_1.MTF";
 const auto magicChanges = [&](unsigned members, bool existingFam) {
  auto importing=importChanges(members,false,magicLot);
  put(magicHouse,iff(110));
  put(retiringMagic,iff(111));
  put(manualMagic,iff(111));
  fs::remove(incomingMagic);
  if (existingFam) put(displacedFamily,iff(112));
  else fs::remove(displacedFamily);
  std::vector<Tx::Change> exports(3);
  assert(Tx::CaptureExport(root.string(),magicLot,Tx::ImportExport,
      incomingMagic.filename().string(),exports[0],error));
  assert(Tx::CaptureExport(root.string(),magicLot,Tx::ImportExport+1,
      displacedFamily.filename().string(),exports[1],error));
  assert(Tx::CaptureMagicImportRetirement(root.string(),magicLot,
      retiringMagic.filename().string(),exports[2],error));
  exports[0].After=iff(113);
  exports[1].After=iff(114);
  assert(Tx::Capture(root.string(),magicLot,2,iff(115),importing[members],error));
  importing.insert(importing.begin()+members,exports.begin(),exports.end());
  return importing;
 };
 const auto checkMagic = [&](unsigned members, bool existingFam, bool published, auto manualTime) {
  assert(read(first)==iff(80));
  assert(read(roster)==iff(published ? 83 : 1));
  assert(read(magicHouse)==iff(published ? 115 : 110));
  for (unsigned i=0; i<members; ++i) {
   const auto path=importCharacter(i);
   if (published) assert(read(path)==iff(90+i));
   else assert(!fs::exists(path));
   assert(!SafeFile::HasLeftover(path.string()));
  }
  if (published) {
   assert(read(incomingMagic)==iff(113));
   assert(read(displacedFamily)==iff(114));
   assert(!fs::exists(retiringMagic));
  } else {
   assert(read(retiringMagic)==iff(111));
   assert(!fs::exists(incomingMagic));
   if (existingFam) assert(read(displacedFamily)==iff(112));
   else assert(!fs::exists(displacedFamily));
  }
  assert(read(manualMagic)==iff(111)&&fs::last_write_time(manualMagic)==manualTime);
  for (const auto& path : {roster,magicHouse,incomingMagic,retiringMagic,displacedFamily,manualMagic,journal,receipt})
   assert(!SafeFile::HasLeftover(path.string()));
  assert(!fs::exists(journal)&&!fs::exists(receipt));
 };
 for (bool existingFam : {false,true}) for (bool interrupted : {false,true}) {
  for (unsigned stop=1; stop<=8; ++stop) {
   const auto importing=magicChanges(2,existingFam);
   const auto manualTime=fs::last_write_time(manualMagic);
   bool reached=false;
   try {
    assert(!Tx::Commit(root.string(),magicLot,importing,error,[&](unsigned step) {
     if (step!=stop) return false;
     reached=true;
     assert(fs::exists(importCharacter(0))==(step>1));
     assert(fs::exists(importCharacter(1))==(step>2));
     assert(fs::exists(incomingMagic)==(step>3));
     if (step>4||existingFam) assert(read(displacedFamily)==iff(step>4 ? 114 : 112));
     else assert(!fs::exists(displacedFamily));
     assert(fs::exists(retiringMagic)==(step<=5));
     assert(fs::exists(backup(retiringMagic))==(step>5));
     assert(read(magicHouse)==iff(step>6 ? 115 : 110));
     assert(read(roster)==iff(step>7 ? 83 : 1));
     if (interrupted) throw std::runtime_error("interrupted Magic Town import");
     return true;
    }));
    assert(!interrupted);
   } catch (const std::runtime_error&) {
    assert(interrupted&&read(journal).at(4)==11);
    assert(Tx::Recover(root.string(),error,&committed)&&!committed);
   }
   assert(reached);
   checkMagic(2,existingFam,false,manualTime);++cases;
  }
 }
 for (const unsigned members : {1u,8u}) {
  const bool existingFam=members==1;
  const auto importing=magicChanges(members,existingFam);
  const auto manualTime=fs::last_write_time(manualMagic);
  assert(Tx::Commit(root.string(),magicLot,importing,error));
  checkMagic(members,existingFam,true,manualTime);++cases;
 }
 for (unsigned malformed=0; malformed<4; ++malformed) {
  auto importing=magicChanges(2,true);
  const auto manualTime=fs::last_write_time(manualMagic);
  if (malformed==0) importing[4].ExportFilename="incoming_7.mtf";
  if (malformed==1) importing[4].ExportFilename=displacedFamily.filename().string();
  if (malformed==2) importing[2].ExportFilename="Incoming_7.FAM";
  if (malformed==3) importing[3].ExportFilename="Resident_1.MTF";
  assert(!Tx::Commit(root.string(),magicLot,importing,error));
  checkMagic(2,true,false,manualTime);++cases;
 }
 assert(!Tx::CaptureMagicImportRetirement(root.string(),magicLot,displacedFamily.filename().string(),c,error));
 assert(!Tx::CaptureMagicImportRetirement(root.string(),56,retiringMagic.filename().string(),c,error));
 cases+=2;

 // A home save includes every selected export in the same publication.
 const auto homeChanges = [&] {
  reset();
  put(oldExport,iff(100));
  fs::remove(newExport);
  std::vector<Tx::Change> saving(4);
  assert(Tx::Capture(root.string(),56,1,iff(101),saving[0],error));
  assert(Tx::Capture(root.string(),56,2,iff(102),saving[1],error));
  assert(Tx::CaptureHomeExport(root.string(),56,oldExport.filename().string(),saving[2],error));
  assert(Tx::CaptureHomeExport(root.string(),56,newExport.filename().string(),saving[3],error));
  saving[2].After=iff(103);
  saving[3].After=iff(104);
  return saving;
 };
 const auto checkHomeSave = [&](bool published) {
  assert(read(roster)==iff(published ? 101 : 1));
  assert(read(housePath)==iff(published ? 102 : 2));
  assert(read(oldExport)==iff(published ? 103 : 100));
  if (published) assert(read(newExport)==iff(104));
  else assert(!fs::exists(newExport));
  for (const auto& path : {roster,housePath,oldExport,newExport,journal,receipt})
   assert(!SafeFile::HasLeftover(path.string()));
  assert(!fs::exists(journal)&&!fs::exists(receipt));
 };
 const auto stopHomeSave = [&](const auto& saving, unsigned stop, bool interrupted) {
  bool reached=false;
  try {
   assert(!Tx::Commit(root.string(),56,saving,error,[&](unsigned step) {
    if (step!=stop) return false;
    reached=true;
    assert(read(roster)==iff(step>1 ? 101 : 1));
    assert(read(housePath)==iff(step>2 ? 102 : 2));
    assert(read(oldExport)==iff(step>3 ? 103 : 100));
    assert(fs::exists(newExport)==(step>4));
    if (interrupted) throw std::runtime_error("interrupted home save");
    return true;
   }));
   assert(!interrupted);
  } catch (const std::runtime_error&) {
   assert(interrupted&&read(journal).at(4)==8);
  }
  assert(reached);
 };
 for (bool interrupted : {false,true}) for (unsigned stop=1; stop<=5; ++stop) {
  const auto saving=homeChanges();
  stopHomeSave(saving,stop,interrupted);
  if (interrupted) assert(Tx::Recover(root.string(),error,&committed)&&!committed);
  checkHomeSave(false);++cases;
 }
 auto saving=homeChanges();
 stopHomeSave(saving,4,true);
 put(stage(newExport),{1,2,3});
 assert(!Tx::Recover(root.string(),error)&&fs::exists(journal));
 assert(read(stage(newExport))==Bytes({1,2,3}));
 assert(read(roster)==iff(101)&&read(housePath)==iff(102)&&read(oldExport)==iff(103));
 const auto& newFamily=saving.back().After;
 put(stage(newExport),Bytes(newFamily.begin(),newFamily.begin()+31));
 assert(Tx::Recover(root.string(),error,&committed)&&!committed);
 checkHomeSave(false);++cases;
 saving=homeChanges();
 stopHomeSave(saving,5,true);
 {
  uint64_t hash=1469598103934665603ULL;
  for (auto byte : read(journal)) { hash^=byte;hash*=1099511628211ULL; }
  Bytes marker={'O','D','H','C',1};
  for (unsigned n=0; n<8; ++n) marker.push_back(uint8_t(hash>>(n*8)));
  put(stage(receipt),marker);
 }
 assert(Tx::Recover(root.string(),error,&committed)&&committed);
 checkHomeSave(true);++cases;
 saving=homeChanges();
 std::swap(saving[1],saving[2]);
 assert(!Tx::Commit(root.string(),56,saving,error));
 checkHomeSave(false);++cases;
 saving=homeChanges();
 saving.back().ExportFilename="novato_1.FAM";
 assert(!Tx::Commit(root.string(),56,saving,error));
 checkHomeSave(false);++cases;
 for (const auto house : {0,100}) {
  assert(!Tx::CaptureHomeExport(root.string(),house,"Family.FAM",c,error));
  ++cases;
 }
 assert(!Tx::CaptureHomeExport(root.string(),56,"../Family.FAM",c,error));++cases;
 saving=homeChanges();
 assert(Tx::CaptureHomeExport(root.string(),56,"Mixed_3.FaM",saving.back(),error));
 saving.back().After=iff(104);
 assert(Tx::Commit(root.string(),56,saving,error));
 assert(read(root/"Export"/"Mixed_3.FaM")==iff(104));++cases;
 saving=homeChanges();
 for (unsigned n=2; n<65; ++n) {
  Tx::Change exportChange;
  assert(Tx::CaptureHomeExport(root.string(),56,"Extra_"+std::to_string(n)+".FAM",exportChange,error));
  exportChange.After=iff(105);
  saving.push_back(std::move(exportChange));
 }
 assert(!Tx::Commit(root.string(),56,saving,error));
 checkHomeSave(false);++cases;
 saving=homeChanges();
 assert(Tx::Commit(root.string(),56,saving,error));
 checkHomeSave(true);++cases;
 std::string exportPath;
 assert(!Tx::HomeExportPath(root.string(),0,".invalid.FAM",exportPath,error,".bak"));++cases;
 std::cout<<cases<<" journal commit/rollback/restart/rename-gap/conflict/symlink cases passed; actual SafeFile/FilePool, empty IffFile registry adapter\n";
}
