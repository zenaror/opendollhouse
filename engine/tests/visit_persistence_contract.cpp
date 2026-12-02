/* SPDX-License-Identifier: MPL-2.0 */
// Synthetic neighbourhood records; no game installation or proprietary fixtures.
#include "content/TS1NeighbourProvider.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourhoodWriter.h"
#include "files/formats/iff/IffRawFile.h"
#include <filesystem>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace FSO::Content::TS1;
using namespace FSO::Files::Formats::IFF;
static void Require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
struct Fixture {
    std::filesystem::path Root;
    TS1NeighborhoodProvider Provider;
    static FSO::Content::Content* Manager(const std::filesystem::path& root) {
        auto content=FSO::Content::Content::Get();content->SimsCompleteDir=root.string();return content;
    }
    Fixture() : Root(std::filesystem::temp_directory_path()/("odh-visit-contract-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))), Provider(Manager(Root/"install")) {
        Require(std::filesystem::create_directory(Root),"temporary fixture directory already exists");
        std::filesystem::create_directory(Root/"install");
        Provider.UserDataRoot = (Root/"saves").string();
        Provider.UserPath = (Root/"saves"/"UserData").string();
        std::filesystem::create_directories(std::filesystem::path(Provider.UserPath)/"Houses");
        std::filesystem::create_directory(std::filesystem::path(Provider.UserPath)/"Characters");
        Provider.MainResource=std::make_unique<IffFile>();
        IffRawFile file;
        for(int i=1;i<=2;i++){
            auto* family=new Chunks::FAMI();family->ChunkID=(uint16_t)i;family->ChunkProcessed=true;family->HouseNumber=i*5;
            family->FamilyGUIDs={(uint32_t)(100+i)};family->RuntimeSubset=family->FamilyGUIDs;
            if (i == 1) {
                family->Version = 9;
                family->Tail.resize(16);
                family->Tail[0] = 43;
                family->Tail[4] = 42;
            }
            Provider.MainResource->AddChunk(family);Provider.FamilyForHouse[(int16_t)family->HouseNumber]=family;
            st::Writer writer;family->Write(nullptr,writer);file.Set("FAMI",(uint16_t)i,writer.ToArray());
            TS1SavedVisit visit;visit.Home=(int16_t)family->HouseNumber;visit.House=i==1?43:21;visit.Caller=100+i;visit.Generation=i;visit.Party=family->FamilyGUIDs;
            Provider.GameState.SavedVisits[(int16_t)i]=visit;
        }
        Require(file.Save(Path()),"could not write initial synthetic IFF");
    }
    ~Fixture(){std::error_code error;std::filesystem::remove_all(Root,error);}
    std::string Path()const{return Provider.UserPath+"/Neighborhood.iff";}
};
int main(){try{
    Fixture f;std::string error;
    Require(TS1NeighbourhoodWriter::Save(&f.Provider,f.Path(),{},&error),"visit writer failed");
    Require(f.Provider.GetFamily(1)->ClassicVisitHouse() == 0, "published visit retained stale classic marker in memory");
    f.Provider.GameState.SavedVisits.clear();TS1NeighbourhoodWriter::LoadFamilySpells(&f.Provider,f.Path());
    Require(f.Provider.GameState.SavedVisits.size()==2,"one family's visit replaced the other");
    const auto& first=f.Provider.GameState.SavedVisits.at(1);const auto& second=f.Provider.GameState.SavedVisits.at(2);
    Require(first.Caller==101&&second.Caller==102&&first.House==43&&second.House==21,"visit identities did not survive");
    Require(first.SnapshotPath("profile",1)!=second.SnapshotPath("profile",2),"families share a writable destination snapshot");
    IffRawFile valid;Require(valid.Load(f.Path()),"cannot reload synthetic IFF");
    const auto* migrated = valid.Find("FAMI", 1);
    Require(migrated && migrated->Data.size() == 60 && migrated->Data[44] == 0 && migrated->Data[48] == 42,
            "published visit failed to retire only the classic visit word");
    for(int mutation=0;mutation<5;mutation++){
        auto file=valid;auto* c=file.Find("ODHV",1);Require(c!=nullptr,"writer omitted visit chunk");
        if(mutation==0)c->Data[0]=2; // unsupported version
        if(mutation==1)c->Data[30]=9; // over-limit party count
        if(mutation==2)c->Data[32]=255; // unknown family member
        if(mutation==3)c->Data[6]=5; // destination equals home
        if(mutation==4)c->Data[26]=0; // missing immutable generation
        Require(file.Save(f.Path()),"cannot write corrupt fixture");
        bool rejected=false;try{TS1NeighbourhoodWriter::LoadFamilySpells(&f.Provider,f.Path());}catch(const std::exception&){rejected=true;}
        Require(rejected,"corrupt visit record was silently discarded");
        Require(f.Provider.GameState.SavedVisits.size()==2,"failed read partially replaced current visit state");
    }
    // The completion must keep already-durable inventory effects even when
    // the live provider has consumed them on entering the home lot.
    valid.Set("NGBH", 0, {2, 7, 47, 49});
    Require(valid.Save(f.Path()),"cannot restore synthetic IFF");
    const auto completeVacation = [&] {
        error.clear();
        return TS1NeighbourhoodWriter::CompleteVacationReturn(f.Provider, 1, 43, error);
    };
    auto changed = valid;
    changed.Find("ODHV", 1)->Data[26]++;
    Require(changed.Save(f.Path()) && !completeVacation(), "stale vacation completion overwrote the new visit");
    IffRawFile after;
    Require(after.Load(f.Path()) && after.Write() == changed.Write() &&
            f.Provider.GameState.SavedVisits.count(1), "conflict modified live or persisted visit state");
    Require(valid.Save(f.Path()), "cannot restore matching visit");
    {
        std::ofstream leftover(f.Path()+".new");
        leftover << "interrupted write";
    }
    Require(!completeVacation() && f.Provider.GameState.SavedVisits.count(1) &&
            after.Load(f.Path()) && after.Write() == valid.Write(),
            "incomplete write replaced the saved trip or removed its live selector");
    std::filesystem::remove(f.Path()+".new");
    Require(std::filesystem::create_directory(f.Path()+".new"), "cannot block the save staging path");
    Require(!completeVacation() && f.Provider.GameState.SavedVisits.count(1) &&
            after.Load(f.Path()) && after.Write() == valid.Write(),
            "write failure lost the saved trip or removed its live selector");
    std::filesystem::remove(f.Path()+".new");
    Require(completeVacation(), "return-home writer failed");
    Require(!f.Provider.GameState.SavedVisits.count(1) && f.Provider.GameState.SavedVisits.count(2),
            "successful completion left an incorrect live visit selector");
    valid.Remove("ODHV", 1);
    Require(after.Load(f.Path()) && after.Write() == valid.Write(),
            "vacation completion modified unrelated neighborhood data");
    f.Provider.GameState.SavedVisits.clear();TS1NeighbourhoodWriter::LoadFamilySpells(&f.Provider,f.Path());
    Require(f.Provider.GameState.SavedVisits.size()==1&&f.Provider.GameState.SavedVisits.count(2),"returning family deleted another visit");
    std::cout<<"visit persistence contract: per-family records and corruption boundaries passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
