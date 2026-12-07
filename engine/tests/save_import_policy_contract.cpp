/* SPDX-License-Identifier: MPL-2.0 */
#include "app/front/UserDataSetup.h"
#include "app/LotSession.h"
#include "app/front/LotSave.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "files/SafeFile.h"
#include "files/formats/iff/IffRawFile.h"
#include "files/formats/iff/chunks/NGBH.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <chrono>
#include <map>
using simapp::front::UserDataSetup;
namespace fs = std::filesystem;
static void Require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
static void Put(const fs::path& p, const std::string& value) { fs::create_directories(p.parent_path()); std::ofstream(p, std::ios::binary) << value; }
static std::string Read(const fs::path& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
static std::map<std::string,std::string> Snapshot(const fs::path& root) {
    std::map<std::string,std::string> r;
    if (fs::exists(root)) for (const auto& e : fs::recursive_directory_iterator(root)) if (e.is_regular_file()) r[e.path().lexically_relative(root).string()] = Read(e.path());
    return r;
}
static void Run(UserDataSetup& setup) { while(setup.Busy()) setup.Step(1u << 20); }

static void CheckHouseRecovery(const fs::path& install, const fs::path& saves) {
    using FSO::Files::SafeFile;
    using FSO::Files::Formats::IFF::IffRawFile;
    using FSO::Content::Content;
    using FSO::Content::TS1::TS1NeighborhoodProvider;
    const auto houses = saves/"UserData/Houses";
    fs::create_directories(houses);
    fs::create_directories(install);
    IffRawFile house, other;
    house.Set("SIMI", 1, {1});
    house.Set("HOUS", 0, {2});
    house.Set("ObjM", 1, {3});
    house.Set("objt", 0, {4});
    other.Set("TEST", 1, {5});
    std::string error;
    const auto put = [&](const fs::path& path, const IffRawFile& data) {
        Require(data.Save(path.string(), &error), "failed to prepare an IFF recovery candidate");
    };
    const auto demo = houses/"House07.iff";
    put(demo.string()+".new", other);
    put(demo.string()+".bak", house);
    const auto expected = Read(demo.string()+".bak");
    Require(SafeFile::RecoverDir(houses.string())==1 && Read(demo)==expected,
            "directory recovery replaced a usable house with a different IFF type");

    const auto wrongId = houses/"House08.iff";
    auto wrong = house;
    wrong.Remove("HOUS", 0);
    wrong.Set("HOUS", 1, {2});
    put(wrongId.string()+".new", wrong);
    const auto description = houses/"NeighborhoodDesc.iff";
    put(description.string()+".new", other);
    const auto goodDescription = Read(description.string()+".new");
    Require(SafeFile::RecoverDir(houses.string())==1 && Read(description)==goodDescription,
            "house recovery changed metadata recovery");
    Require(!fs::exists(wrongId) && fs::exists(wrongId.string()+".new"),
            "recovery promoted an unusable house with the wrong chunk number");

    const auto templateHouse = install/"House08.iff";
    put(templateHouse, house);
    auto* content = Content::Get();
    content->SimsCompleteDir = install.string();
    content->Neighborhood = std::make_unique<TS1NeighborhoodProvider>(content, false);
    content->Neighborhood->UserDataRoot = saves.string();
    content->Neighborhood->UserPath = houses.parent_path().string();
    content->Neighborhood->TemplateDirs = {install.string()};
    const auto savedCandidates = Snapshot(houses);
    simapp::LotSession session;
    Require(!session.OpenHouse(8, false, error) && error.find("recover the saved lot")!=std::string::npos,
            "unusable private recovery was hidden by the installed template");
    Require(Snapshot(houses)==savedCandidates, "failed lot opening changed its recovery files");
    put(wrongId.string()+".bak", house);
    Require(session.OpenHouse(8, false, error) && session.LoadedHousePath==wrongId.string() && Read(wrongId)==expected,
            "opening the lot did not recover the correct private file");
    Require(Read(templateHouse)==expected, "recovery modified the installed template");
    std::cout << "PASS house recovery checks the lot's required chunk headers\n";
}

static void CheckRecoverySpelling(const fs::path& root) {
    using FSO::Files::SafeFile;
    using FSO::Files::Formats::IFF::IffRawFile;
    fs::create_directories(root/"hOuSeS");
    IffRawFile wrong, neighborhood, house;
    wrong.Set("TEST", 1, {1});
    neighborhood.Set("NBRS", 1, {2});
    house.Set("SIMI", 1, {3});
    house.Set("HOUS", 0, {4});
    house.Set("ObjM", 1, {5});
    house.Set("objt", 0, {6});
    std::string error;
    const auto put = [&](const fs::path& path, const IffRawFile& data) {
        Require(data.Save(path.string(), &error), "could not prepare the case-alias recovery fixture");
        return Read(path);
    };

    const auto primary = root/"Neighborhood.iff";
    const auto good = put(root/"Neighborhood.iff.bak", neighborhood);
    const auto damaged = put(primary, wrong);
    const auto alias = root/"NEIGHBORHOOD.IFF.tmp";
    put(alias, wrong);
    const bool aliases = fs::exists(root/"Neighborhood.iff.tmp");
    Require(SafeFile::RecoverDir(root.string())==1 && Read(primary)==good &&
            Read(root/"Neighborhood.iff.damaged")==damaged, "case alias lost the neighborhood backup or preimage");
    Require(aliases ? !fs::exists(alias) : Read(alias)==damaged,
            "directory recovery changed a distinct filename");

    const auto mixed = root/"neIGHboRhood.iff";
    const auto isolated = root/"isolated";
    fs::create_directories(isolated);
    const auto invalid = isolated/mixed.filename();
    put(invalid.string()+".tmp", wrong);
    Require(SafeFile::RecoverDir(isolated.string())==0 && !fs::exists(invalid) &&
            Read(invalid.string()+".tmp")==damaged, "mixed-case neighborhood used a generic IFF validator");

    const auto suffixRoot = root/"case-sensitive-suffix";
    fs::create_directories(suffixRoot);
    put(suffixRoot/"Neighborhood.iff.BaK", neighborhood);
    const bool suffixAlias = fs::exists(suffixRoot/"Neighborhood.iff.bak");
    const int restored = SafeFile::RecoverDir(suffixRoot.string());
    if (suffixAlias) {
        Require(restored==1 && Read(suffixRoot/"Neighborhood.iff")==good,
                "a case-insensitive sidecar was ignored during recovery");
    } else {
        Require(restored==0 && !fs::exists(suffixRoot/"Neighborhood.iff") &&
                Read(suffixRoot/"Neighborhood.iff.BaK")==good,
                "a distinct sidecar was renamed on a case-sensitive volume");
    }

    const auto lot = root/"hOuSeS/HouSE07.IFF";
    const auto cleanLot = put(lot.string()+".bak", house);
    put(lot, wrong);
    put(lot.string()+".new", wrong);
    Require(SafeFile::RecoverDir((root/"hOuSeS").string()+"/")==1 && Read(lot)==cleanLot &&
            Read(lot.string()+".damaged")==damaged, "mixed-case Houses directory used a generic IFF validator");
    std::cout << "PASS directory recovery validates case aliases and preserves distinct filenames\n";
}

static void CheckTutorialCompletion(const fs::path& install, const fs::path& saves) {
    using FSO::Content::Content;
    using FSO::Content::TS1::TS1NeighborhoodProvider;
    using namespace FSO::Files::Formats::IFF;
    const auto directory = saves/"UserData";
    const auto housePath = directory/"Houses/House07.iff";
    const auto neighborhoodPath = directory/"Neighborhood.iff";
    const auto obstacle = directory/"Neighborhood.iff.new";
    fs::create_directories(housePath.parent_path());

    const size_t tutorialFlag = 12 + 26 * 2;
    std::vector<uint8_t> simi(12 + 64 * 2), ngbh(12 + 16 * 2);
    simi[4] = 0x41;
    std::copy_n("IMIS", 4, simi.begin() + 8);
    simi[tutorialFlag] = 1;
    simi.back() = 123;
    std::copy_n("HBGN", 4, ngbh.begin() + 8);
    ngbh[16] = 7;
    ngbh.back() = 42;
    IffRawFile house, neighborhood;
    house.Set("SIMI", 1, simi);
    house.Set("TEST", 3, {1, 2, 3});
    neighborhood.Set("NGBH", 1, ngbh);
    neighborhood.Set("TEST", 3, {4, 5, 6});
    std::string error;
    Require(house.Save(housePath.string(), &error), "could not prepare the tutorial house");
    Require(neighborhood.Save(neighborhoodPath.string(), &error), "could not prepare the tutorial neighborhood");

    auto* content = Content::Get();
    content->SimsCompleteDir = install.string();
    content->Neighborhood = std::make_unique<TS1NeighborhoodProvider>(content, false);
    auto& provider = *content->Neighborhood;
    provider.UserDataRoot = saves.string();
    provider.UserPath = directory.string();
    Chunks::NGBH live;
    live.NeighborhoodData[1] = 0;
    live.NeighborhoodData[2] = 7;
    provider.Neighborhood = &live;
    simapp::LotSession session;
    session.HouseNumber = 7;

    Put(obstacle/"keep.txt", "force the second file write to fail");
    const auto before = Snapshot(directory);
    Require(!simapp::front::PersistTutorialCompletion(session, error), "interrupted tutorial save reported success");
    Require(Snapshot(directory)==before, "failed tutorial save left the house and neighborhood out of sync");
    Require(live.NeighborhoodData[1]==0 && live.NeighborhoodData[2]==7, "failed tutorial save changed the live neighborhood");
    fs::remove(obstacle/"keep.txt");
    fs::remove(obstacle);
    error.clear();
    Require(simapp::front::PersistTutorialCompletion(session, error), "tutorial save did not retry successfully");
    Require(live.NeighborhoodData[1]==1 && live.NeighborhoodData[2]==0, "tutorial save did not publish the live neighborhood");
    Require(house.Load(housePath.string(), &error) && neighborhood.Load(neighborhoodPath.string(), &error), "could not reopen the tutorial save");
    simi[tutorialFlag] = 0;
    ngbh[14] = 1;
    ngbh[16] = 0;
    Require(house.Find("SIMI",1) && house.Find("SIMI",1)->Data==simi, "tutorial house flags did not survive reopening");
    Require(neighborhood.Find("NGBH",1) && neighborhood.Find("NGBH",1)->Data==ngbh, "tutorial neighborhood flags did not survive reopening");
    using Bytes = std::vector<uint8_t>;
    Require(house.Find("TEST",3) && house.Find("TEST",3)->Data==Bytes{1,2,3}, "tutorial save changed other house data");
    Require(neighborhood.Find("TEST",3) && neighborhood.Find("TEST",3)->Data==Bytes{4,5,6}, "tutorial save changed other neighborhood data");
    Require(!fs::exists(directory/".odh-rezone-journal"), "tutorial save left a pending transaction");
    const auto writes = FSO::Files::SafeFile::Writes;
    Require(simapp::front::PersistTutorialCompletion(session, error) && FSO::Files::SafeFile::Writes==writes, "tutorial completion was written again");
    provider.Neighborhood = nullptr;
    std::cout << "PASS tutorial completion writes the house and neighborhood together\n";
}
int main() {
    auto root = fs::temp_directory_path() / ("odh-save-import-policy-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup { fs::path Root; ~Cleanup() { std::error_code ec; fs::remove_all(Root,ec); } } cleanup{root};
    try {
        const auto install = root/"install";
        Put(install/"UserData/Neighborhood.iff", "existing family records; deleted template family absent");
        Put(install/"UserData/Houses/House05.iff", "modified house");
        Put(install/"UserData/Houses/NeighborhoodDesc.iff", "saved description");
        Put(install/"UserData/LotLocations.iff", "custom location");
        Put(install/"UserData/PhotoAlbum/nested/album.txt", "family photo continuity");
        Put(install/"UserData/Characters/User00001.iff", "saved sim");
        Put(install/"TemplateUserData/Neighborhood.iff", "new seed");
        Put(install/"TemplateUserData/Houses/House05.iff", "default house");
        Put(install/"TemplateCommunity/House56.iff", "expansion house");
        Put(install/"TemplateNPCs/User00002.iff", "default npc");
        for (const auto& file : {"LotZoning.iff", "LotLocations.iff", "StreetNames.iff"}) {
            Put(install/"TemplateCommunity"/file,"earlier expansion metadata");
            Put(install/"TemplateMagicTown"/file,"latest expansion metadata");
        }
        UserDataSetup imported; imported.Configure(install.string(), (root/"imported").string()); imported.PlanAll(); Run(imported);
        Require(Read(root/"imported/UserData/Neighborhood.iff")==Read(install/"UserData/Neighborhood.iff"), "import changed family records");
        Require(Read(root/"imported/UserData/Houses/House05.iff")=="modified house", "import replaced modified house");
        Require(!fs::exists(root/"imported/UserData/Houses/House56.iff"), "import resurrected removed house");
        Require(!fs::exists(root/"imported/UserData/Characters/User00002.iff"), "import resurrected removed character");
        Require(Read(root/"imported/UserData/Houses/NeighborhoodDesc.iff")=="saved description", "import lost saved description");
        Require(Read(root/"imported/UserData/LotLocations.iff")=="custom location", "import lost metadata");
        Require(Read(root/"imported/UserData/PhotoAlbum/nested/album.txt")=="family photo continuity", "import lost nested save data");
        Require(!imported.TemplateFamiliesPending(0), "import authorized automatic template families");
        std::cout << "PASS imported existing neighbourhood preserves edits and deletions\n";
        for (const auto& marker : {"", "sims save area: copied from the install (UserData + expansion pack templates).\n"}) {
            auto saves = root/(marker[0] ? "legacy" : "unmarked");
            Put(saves/"UserData/Neighborhood.iff", "player deleted families");
            Put(saves/"UserData/Houses/House56.iff", "expansion house"); // even exact template equality proves no permission
            if (marker[0]) Put(saves/"UserData/sims_setup.txt", marker);
            auto before = Snapshot(saves);
            UserDataSetup existing; existing.Configure(install.string(),saves.string()); existing.PlanAll(); Run(existing); existing.PlanNew(0); Run(existing);
            Require(Snapshot(saves)==before, "existing/legacy destination mutated");
            Require(!existing.TemplateFamiliesPending(0), "legacy marker authorized recreating deleted families");
        }
        std::cout << "PASS unmarked and legacy native saves remain exact\n";
        UserDataSetup fresh; fresh.Configure(install.string(),(root/"fresh").string()); fresh.PlanNew(0); Run(fresh);
        Require(Read(root/"fresh/UserData/Neighborhood.iff")=="new seed", "explicit new used existing install save");
        Require(fs::exists(root/"fresh/UserData/Houses/House56.iff"), "new neighbourhood lost expansion lots");
        Require(fs::exists(root/"fresh/UserData/Characters/User00002.iff"), "new neighbourhood lost npc templates");
        for (const auto& file : {"LotZoning.iff", "LotLocations.iff", "StreetNames.iff"})
            Require(Read(root/"fresh/UserData"/file)=="latest expansion metadata", "new metadata precedence regressed");
        Require(fresh.TemplateFamiliesPending(0), "new neighbourhood did not authorize family templates");
        Require(fresh.CompleteTemplateFamilies(0), "could not consume new bootstrap authorization");
        Require(!fresh.TemplateFamiliesPending(0), "completed bootstrap still authorized recreation");
        fs::remove(root/"fresh/UserData/fam_templates.txt");
        Require(!fresh.TemplateFamiliesPending(0), "missing old family marker reauthorized templates");
        std::cout << "PASS explicit new installs defaults and consumes authorization\n";
        // Interrupt after creating the durable intent and one tiny copy step.
        UserDataSetup interrupted; interrupted.Configure(install.string(),(root/"resume").string()); interrupted.PlanNew(1); interrupted.Step(1);
        UserDataSetup resumed; resumed.Configure(install.string(),(root/"resume").string()); resumed.PlanAll(); Run(resumed);
        Require(resumed.TemplateFamiliesPending(1), "explicit new copy did not resume after interruption");
        Require(Read(root/"resume/UserData2/Neighborhood.iff")=="new seed", "resumed new lost seed");
        UserDataSetup metadataPartial; metadataPartial.Configure(install.string(),(root/"metadata-resume").string()); metadataPartial.PlanNew(3);
        for(int i=0;i<30 && Read(root/"metadata-resume/UserData4/LotLocations.iff")!="earlier expansion metadata";++i) metadataPartial.Step(1);
        Require(Read(root/"metadata-resume/UserData4/LotLocations.iff")=="earlier expansion metadata", "could not stop at earlier metadata");
        UserDataSetup metadataResumed; metadataResumed.Configure(install.string(),(root/"metadata-resume").string()); metadataResumed.PlanAll(); Run(metadataResumed);
        for (const auto& file : {"LotZoning.iff", "LotLocations.iff", "StreetNames.iff"})
            Require(Read(root/"metadata-resume/UserData4"/file)=="latest expansion metadata", "resumed metadata precedence regressed");
        std::cout << "PASS explicit interrupted bootstrap resumes with metadata precedence\n";
        // A failed copy cannot publish completion; a later invocation retries it.
        UserDataSetup failed; failed.Configure(install.string(),(root/"failed").string()); failed.PlanNew(2);
        fs::remove(install/"TemplateUserData/Neighborhood.iff"); Run(failed);
        Require(!fs::exists(root/"failed/UserData3/sims_setup.txt"), "failed copy marked complete");
        Require(failed.PreparationPending(2), "failed copy lost incomplete status");
        Require(failed.Available().empty(), "failed partial copy offered for gameplay");
        Put(install/"TemplateUserData/Neighborhood.iff", "new seed");
        UserDataSetup retried; retried.Configure(install.string(),(root/"failed").string()); retried.PlanAll(); Run(retried);
        Require(retried.TemplateFamiliesPending(2), "failed copy not recoverable");
        std::cout << "PASS failed copy stays pending and retry completes\n";
        Put(root/"broken/UserData/Houses/House05.iff", "preserve me");
        UserDataSetup broken; broken.Configure(install.string(), (root/"broken").string());
        Require(broken.Available().empty() && broken.Broken() == std::vector<int>{0}, "unmarked missing save not offered recovery");
        broken.PlanNew(0); Run(broken);
        Require(Read(root/"broken/UserData/Houses/House05.iff")=="preserve me", "new overwrote incomplete existing save");
        std::cout << "PASS unmarked missing save offers recovery and retains houses\n";
        std::string error, log;
        Require(imported.RestoreFromInstall(0,&error,&log), "explicit restore failed");
        Require(fs::exists(root/"imported/UserData.damaged/Neighborhood.iff"), "restore discarded prior save");
        Require(!imported.TemplateFamiliesPending(0), "restored existing install save authorized template families");
        std::cout << "PASS explicit restore preserves displaced data and imported identity\n";
        Put(install/"UserData/PhotoAlbum/locked/record.txt", "preserved after listing retry");
        const auto locked = install/"UserData/PhotoAlbum/locked";
        struct Permissions { fs::path Path; ~Permissions() { std::error_code ec; fs::permissions(Path,fs::perms::owner_all,ec); } } permissions{locked};
        fs::permissions(locked,fs::perms::none);
        UserDataSetup listingFailed; listingFailed.Configure(install.string(),(root/"listing-failed").string()); listingFailed.PlanAll(); Run(listingFailed);
        Require(!fs::exists(root/"listing-failed/UserData/sims_setup.txt"), "failed subtree listing published completion");
        const auto beforeFailedRestore = Snapshot(root/"imported/UserData");
        Require(!imported.RestoreFromInstall(0,&error), "partial restore reported success");
        Require(!error.empty() && imported.PreparationPending(0), "partial restore was not reported as pending");
        Require(imported.Available().empty(), "partial restore appeared available");
        Require(Snapshot(root/"imported/UserData.damaged2")==beforeFailedRestore, "partial restore lost the displaced save");
        fs::permissions(locked,fs::perms::owner_all);
        UserDataSetup listingRetry; listingRetry.Configure(install.string(),(root/"listing-failed").string()); listingRetry.PlanAll(); Run(listingRetry);
        Require(Read(root/"listing-failed/UserData/PhotoAlbum/locked/record.txt")=="preserved after listing retry", "listing retry lost nested data");
        UserDataSetup restoreRetry; restoreRetry.Configure(install.string(),(root/"imported").string()); restoreRetry.PlanAll(); Run(restoreRetry);
        Require(restoreRetry.Available()==std::vector<int>{0}, "completed restore was not available after restart");
        Require(Read(root/"imported/UserData/PhotoAlbum/locked/record.txt")=="preserved after listing retry", "restored save lost nested data");
        std::cout << "PASS failed subtree listing remains recoverable\n";
        const auto crowded = root/"crowded";
        Put(crowded/"UserData/Neighborhood.iff", "current save");
        for (int slot = 1; slot <= 100; ++slot)
            fs::create_directories(crowded/("UserData.damaged" + (slot == 1 ? "" : std::to_string(slot))));
        UserDataSetup exhausted; exhausted.Configure(install.string(), crowded.string());
        Require(!exhausted.RestoreFromInstall(0,&error), "restore reused an occupied backup name");
        Require(Read(crowded/"UserData/Neighborhood.iff")=="current save", "restore changed save without a backup slot");
        Require(fs::is_empty(crowded/"UserData.damaged100"), "restore changed an existing backup directory");
        std::cout << "PASS restore requires a free backup name\n";
#ifndef _WIN32
        const auto fallback = root/"fallback";
        Put(fallback/"UserData/Neighborhood.iff", "current index");
        Put(fallback/"UserData/Neighborhood.iff.damaged", "earlier backup");
        Put(fallback/"UserData/Houses/House05.iff", "keep the house");
        Permissions fallbackPermissions{fallback};
        fs::permissions(fallback, fs::perms::owner_read | fs::perms::owner_exec);
        UserDataSetup indexOnly; indexOnly.Configure(install.string(), fallback.string());
        Require(indexOnly.RestoreFromInstall(0,&error), "index-only restore failed");
        Require(Read(fallback/"UserData/Neighborhood.iff.damaged")=="earlier backup", "index-only restore replaced an older backup");
        Require(Read(fallback/"UserData/Neighborhood.iff.damaged2")=="current index", "index-only restore did not keep the displaced index");
        Require(Read(fallback/"UserData/Houses/House05.iff")=="keep the house", "index-only restore replaced a house");
        std::cout << "PASS index-only restore preserves previous backups\n";
#endif
        // Automatic recovery must retain prior manual rescue material.
        using FSO::Files::SafeFile;
        const auto save = root/"automatic/Neighborhood.iff";
        const auto valid = [](const std::vector<uint8_t>& bytes) {
            return std::string(bytes.begin(), bytes.end()) == "complete save";
        };
        Put(save, "first interrupted save");
        Put(save.string()+".damaged", "older rescue");
        Put(save.string()+".bak", "complete save");
        Require(SafeFile::Recover(save.string(), valid)==SafeFile::Result::Restored, "automatic recovery failed");
        Require(Read(save)=="complete save", "automatic recovery did not install the good backup");
        Require(Read(save.string()+".damaged")=="older rescue", "automatic recovery replaced an earlier rescue");
        Require(Read(save.string()+".damaged2")=="first interrupted save", "automatic recovery discarded the displaced save");
        Put(save, "second interrupted save");
        Put(save.string()+".new", "complete save");
        for (int slot = 3; slot <= 100; ++slot)
            fs::create_directory(save.string()+".damaged"+std::to_string(slot));
        const auto beforeAutomaticFailure = Snapshot(save.parent_path());
        Require(SafeFile::Recover(save.string(), valid)==SafeFile::Result::Damaged, "automatic recovery proceeded without a rescue slot");
        Require(Snapshot(save.parent_path())==beforeAutomaticFailure, "failed automatic recovery changed the saved bytes");
        fs::remove(save.string()+".damaged3");
        Require(SafeFile::Recover(save.string(), valid)==SafeFile::Result::Restored, "automatic recovery did not retry");
        Require(Read(save.string()+".damaged3")=="second interrupted save", "retry did not retain the displaced save");
        const auto obstructed = root/"obstructed/Neighborhood.iff";
        Put(obstructed/"keep.txt", "obstruction");
        Put(obstructed.string()+".new", "complete save");
        const auto beforePromotion = Snapshot(obstructed.parent_path());
        const auto writesBeforePromotion = SafeFile::Writes;
        Require(SafeFile::Recover(obstructed.string(), valid)==SafeFile::Result::Missing, "obstructed recovery reported success");
        Require(Snapshot(obstructed.parent_path())==beforePromotion, "obstructed recovery lost the only good candidate");
        Require(SafeFile::Writes==writesBeforePromotion, "obstructed recovery rewrote the only good candidate");
        std::cout << "PASS automatic recovery preserves all prior rescue copies\n";
        CheckTutorialCompletion(install, root/"tutorial");
        CheckHouseRecovery(root/"lot-recovery-install", root/"lot-recovery-saves");
        CheckRecoverySpelling(root/"recovery-spelling");
        return 0;
    } catch(const std::exception& e) { std::cerr<<e.what()<<"\n"; return 1; }
}
