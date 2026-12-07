/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "files/SafeFile.h"
#include "core/io.h"
#include <algorithm>
#include <cstdio>
#include <cerrno>
#include <cstring>
#include <functional>
#include <set>
#include <stdexcept>
#ifndef __3DS__
#include "odh/host_filesystem.hpp"
#endif
namespace FSO { namespace Files {
// A house or family with its associated files inside private UserData.
// Uses SafeFile durability; physical power-loss guarantees depend on that writer/filesystem.
class LotRezoneTransaction {
public:
    struct Change {
        unsigned Slot;
        bool Existed=false;
        std::vector<uint8_t> Before, After;
        unsigned CharacterNumber=0; // Character destinations start at slot 5.
        bool RemoveCharacter=false;
        bool LowercaseCharacter=false;
        int HouseNumber=0; // Affected house in a family deletion, slot 2.
        int VisitFamily=0; // Affected saved visit, slot 13.
        uint32_t VisitGeneration=0;
        std::string ExportFilename; // Scoped family export basename.
    };
    using Fault=std::function<bool(unsigned)>; // optional isolated fault fixture
    static std::string LotDescriptionRelative(int house) {
        if (house < 1 || house > 99) return {};
        if (house >= 90) return "Houses/MTDesc.iff";
        if (house >= 81) return "Houses/STDesc.iff";
        if (house >= 40 && house < 50) return "Houses/VIDesc.iff";
        if (house >= 21 && house < 40) return "Houses/DTDesc.iff";
        return "Houses/NeighborhoodDesc.iff";
    }
    static std::string Relative(unsigned slot,int house){
        if (slot == 4) return LotDescriptionRelative(house);
        if(slot==1)return "Neighborhood.iff";if(slot==3)return "LotZoning.iff";
        char n[40];std::snprintf(n,sizeof n,"Houses/House%02d.iff",house);return slot==2?n:std::string();
    }
    static bool Read(const std::string& path,std::vector<uint8_t>& out,bool& exists,std::string& error){
        out.clear();errno=0;FILE* f=std::fopen(path.c_str(),"rb");
        if(!f){exists=false;if(errno==ENOENT)return true;error="Cannot read converter file: "+path;return false;}
        exists=true;
        const auto n=st::FileSizeAndRewind(f, path);
        if(n<0){std::fclose(f);error="Cannot measure converter file";return false;}
        if(uint64_t(n)>JournalBytes){std::fclose(f);error="Converter file exceeds journal bound";return false;}
        out.resize(static_cast<size_t>(n));bool ok=out.empty()||std::fread(out.data(),1,out.size(),f)==out.size();if(std::fclose(f))ok=false;
        if(!ok)error="Cannot read complete converter file";return ok;
    }
    static bool Capture(const std::string& root,int house,unsigned slot,const std::vector<uint8_t>& after,Change& c,std::string& error){
        const auto relative=Relative(slot,house);
        if(!Safe(root,relative,error))return false;
        Change captured{};
        captured.Slot=slot;
        captured.After=after;
        if(!Read(root+"/"+relative,captured.Before,captured.Existed,error))return false;
        c=std::move(captured);
        return true;
    }
    // Slots 14..21 stage an imported household independently of tutorial exports.
    static constexpr unsigned FirstImportedCharacter = 14;
    static bool CaptureTutorialCharacter(const std::string& root, unsigned slot, unsigned number,
            Change& change, std::string& error) {
        return CaptureCharacter(root, 7, slot, number, change, error);
    }
    static bool CaptureTutorialExport(const std::string& root, unsigned slot,
            const std::string& filename, Change& change, std::string& error) {
        return CaptureExport(root,7,slot,filename,change,error);
    }
    static constexpr unsigned ImportExport = FirstImportedCharacter + 8;
    static bool CaptureHomeExport(const std::string& root, int house, const std::string& filename,
            Change& change, std::string& error) {
        return CaptureExport(root,house,HomeExport,filename,change,error);
    }
    static bool CaptureHomeExportRetirement(const std::string& root, int house, const std::string& filename,
            Change& change, std::string& error) {
        return CaptureRetiredArchive(root,house,HomeExportRetirement,filename,change,error);
    }
    static bool CaptureMagicImportRetirement(const std::string& root, int house, const std::string& filename,
            Change& change, std::string& error) {
        return CaptureRetiredArchive(root,house,ImportExportRetirement,filename,change,error);
    }
    static bool CaptureFamilyExportRemoval(const std::string& root, const std::string& filename,
            Change& change, std::string& error) {
        Change captured{};
        if (!CaptureExport(root,0,FamilyExportRemoval,filename,captured,error)) return false;
        if (!captured.Existed) {
            error="Family export removal needs an existing complete file";
            return false;
        }
        change=std::move(captured);
        return true;
    }
    // Individual checks let a valid archive identify its owner even when a
    // companion cannot be read safely. A write still needs the whole group.
    static bool HomeExportPath(const std::string& root, int house, const std::string& filename,
            std::string& path, std::string& error, const std::string& suffix = {}) {
        Change target{};
        target.Slot=house==0 ? FamilyExportRemoval : HomeExport;
        target.ExportFilename=filename;
        if (!IsExport(target,house) ||
            !(suffix.empty() || suffix==".new" || suffix==".tmp" || suffix==".bak")) {
            error="Invalid family export path";
            return false;
        }
        const auto relative=Destination(target,house);
        if (relative.empty()) {
            error="Invalid family export filename";
            return false;
        }
        if (!SafeDeletionTarget(root,relative+suffix,error,false)) return false;
        path=root+"/"+relative+suffix;
        return true;
    }
    static bool CaptureExport(const std::string& root, int house, unsigned slot,
            const std::string& filename, Change& change, std::string& error) {
        Change captured{};
        captured.Slot=slot;
        captured.ExportFilename=filename;
        if (!IsExport(captured,house)) { error="Invalid family export slot"; return false; }
        const auto relative=Destination(captured,house);
        if (!SafeDeletionTarget(root,relative,error)) return false;
        const auto destination=root+"/"+relative;
        if (SafeFile::HasLeftover(destination)) {
            error="Family export has unfinished save files";
            return false;
        }
        if (!Read(destination,captured.Before,captured.Existed,error)) return false;
        if (captured.Existed && !SafeFile::IffComplete(captured.Before)) {
            error="Existing export is not a complete family file";
            return false;
        }
        change=std::move(captured);
        return true;
    }
    static bool CaptureCharacter(const std::string& root, int house, unsigned slot, unsigned number,
            Change& change, std::string& error) {
        change={};
        change.Slot=slot;
        change.CharacterNumber=number;
        const auto relative=Destination(change,house);
        if (slot<5 || !Safe(root,relative,error) ||
            !Read(root+"/"+relative,change.Before,change.Existed,error)) return false;
        if (change.Existed) {
            error="Character file is already in use";
            return false;
        }
        return true;
    }
    static bool CaptureStudioCharacter(const std::string& root, unsigned number,
            Change& change, std::string& error) {
        if (number > 99999) {
            error = "Invalid Studio character number";
            return false;
        }
        const auto relative = CharacterRelative(number, false);
        if (!SafeDeletionTarget(root, relative, error) || !CheckStudioCharacterAlias(root, number, error))
            return false;
        const auto destination = root + "/" + relative;
        if (SafeFile::Exists(destination) || SafeFile::HasLeftover(destination)) {
            error = "Studio character destination is already in use";
            return false;
        }
        Change captured{};
        captured.Slot = StudioCharacter;
        captured.CharacterNumber = number;
        change = std::move(captured);
        return true;
    }
    static bool CaptureCharacterRemoval(const std::string& root, unsigned slot, unsigned number,
            Change& change, std::string& error, bool lowercase=false) {
        change={};
        change.Slot=slot;
        change.CharacterNumber=number;
        change.RemoveCharacter=true;
        change.LowercaseCharacter=lowercase;
        const auto relative=Destination(change,0);
        if (slot<5 || !SafeDeletionTarget(root,relative,error) ||
            !Read(root+"/"+relative,change.Before,change.Existed,error)) return false;
        if (!change.Existed || !SafeFile::IffComplete(change.Before)) {
            error="Character removal needs an existing complete file";
            return false;
        }
        return true;
    }
    static bool CaptureHouseReplacement(const std::string& root, int house,
            Change& change, std::string& error) {
        change={};
        change.Slot=2;
        change.HouseNumber=house;
        return CaptureExistingSnapshot(root,change,error);
    }
    static bool CaptureVisitReplacement(const std::string& root, int family, uint32_t generation,
            Change& change, std::string& error) {
        change={};
        change.Slot=13;
        change.VisitFamily=family;
        change.VisitGeneration=generation;
        return CaptureExistingSnapshot(root,change,error);
    }
    static bool CaptureNewVisit(const std::string& root, int family, uint32_t generation,
            Change& change, std::string& error) {
        Change candidate{};
        candidate.Slot=13;
        candidate.VisitFamily=family;
        candidate.VisitGeneration=generation;
        const auto relative=Destination(candidate,0);
        if (!SafeDeletionTarget(root,relative,error)) return false;
        const auto path=root+"/"+relative;
        if (SafeFile::Exists(path) || SafeFile::HasLeftover(path)) {
            error="Visit snapshot generation is already in use";
            return false;
        }
        change=std::move(candidate);
        return true;
    }
    static bool Recover(const std::string& root,std::string& error,bool* wasCommitted=nullptr){
        if(wasCommitted)*wasCommitted=false;
        if(!Safe(root,".odh-rezone-journal",error)||!Safe(root,".odh-rezone-commit",error))return false;
        auto path=root+"/.odh-rezone-journal",marker=root+"/.odh-rezone-commit";
        auto valid=[](const auto& b){try{int h;std::vector<Change> c;Decode(b,h,c);return true;}catch(...){return false;}};
        if(SafeFile::HasLeftover(path)&&SafeFile::Recover(path,valid)==SafeFile::Result::Damaged){error="Damaged converter journal retained";return false;}
        std::vector<uint8_t> journal,committed;bool exists=false,marked=false;if(!Read(path,journal,exists,error))return false;
        if(!exists)return Remove(marker,error)&&Remove(marker+".new",error)&&Remove(marker+".bak",error);
        int house=0;std::vector<Change> changes;try{Decode(journal,house,changes);}catch(const std::exception& e){error=e.what();return false;}
        const bool deletion=IsDeletionJournal(journal[4]);
        const bool strictReplacement=journal[4]>=7&&!deletion;
        for(const auto& c:changes) {
            const auto relative=Destination(c,house);
            if (IsRetiredArchive(c)) {
                if (!SafeDeletionTarget(root,relative,error)) return false;
            } else if (!deletion && (IsExport(c,house) || strictReplacement)) {
                if(!SafeDeletionTarget(root,relative,error) ||
                    !RecognizeReplacementRecovery(root+"/"+relative,c,error))return false;
            } else if(!Safe(root,relative,error))return false;
        }
        const auto expected=Marker(journal);
        if(SafeFile::HasLeftover(marker)&&SafeFile::Recover(marker,[&](const auto& b){return b==expected;})==SafeFile::Result::Damaged){error="Damaged converter commit marker retained";return false;}
        if(!Read(marker,committed,marked,error))return false;
        if(marked&&committed!=expected){error="Converter commit marker mismatch";return false;}
        if(deletion) {
            if(wasCommitted)*wasCommitted=marked;
            if(!RecoverDeletion(root,changes,marked,error))return false;
            return ClearJournal(path,marker,error);
        }
        // Inspect every destination first. Recognize interrupted SafeFile rename
        // states; unknown user edits must not be overwritten by a rollback.
        std::vector<const Change*> rollback;
        for(const auto& c:changes){
            auto dest=root+"/"+Destination(c,house);
            std::vector<uint8_t> now;bool present=false;if(!Read(dest,now,present,error))return false;
            if (IsRetiredArchive(c)) {
                std::vector<uint8_t> backup;
                bool saved=false;
                if (!Read(dest+".bak",backup,saved,error)) return false;
                if (SafeFile::Exists(dest+".new") || SafeFile::Exists(dest+".tmp") ||
                    (present && (now!=c.Before || saved)) ||
                    (saved && backup!=c.Before) || (marked ? present : !present&&!saved)) {
                    error="Household export retirement found unrelated changes; journal retained";
                    return false;
                }
                if (!marked && saved) rollback.push_back(&c);
                continue;
            }
            if(present && now!=c.After && (!c.Existed || now!=c.Before)){
                error="Converter recovery found unrelated changed files; journal retained";return false;
            }
            // A newly created save file has no complete old file to keep
            // when power fails during the initial write. A partial prefix is
            // ours because the transaction rejects existing staging files.
            if (!marked && (c.Slot>=5 || (strictReplacement && !c.Existed)) &&
                !present && SafeFile::Exists(dest+".new") &&
                !SafeFile::Exists(dest+".tmp") && !SafeFile::Exists(dest+".bak")) {
                std::vector<uint8_t> partial;
                bool exists=false;
                if (!Read(dest+".new",partial,exists,error)) return false;
                if (exists && partial.size()<c.After.size() &&
                    std::equal(partial.begin(),partial.end(),c.After.begin()) &&
                    !Remove(dest+".new",error)) return false;
            }
            if(SafeFile::HasLeftover(dest)){
                SafeFile::Recover(dest,[&](const auto& b){return b==c.After||(c.Existed&&b==c.Before);});
                if(!Read(dest,now,present,error))return false;
                if(SafeFile::HasLeftover(dest)){error="Unrecognized converter file leftovers retained";return false;}
            }
            bool old=present==c.Existed&&(!present||now==c.Before),next=present&&now==c.After;
            if(marked?!next:(!old&&!next)){error="Converter recovery found unrelated changed files; journal retained";return false;}
            // A failed first write can leave the house unchanged, for example
            // when its directory is read-only. Restore only modified files.
            if (!marked && !old) rollback.push_back(&c);
        }
        if(wasCommitted)*wasCommitted=marked;
        // Restore neighborhood references before removing newly published files.
        if (journal[4] == VisitSaveVersion || journal[4] == StudioPopulationVersion)
            std::reverse(rollback.begin(), rollback.end());
        for (const auto* c : rollback) {
            auto dest=root+"/"+Destination(*c,house);
            if(IsRetiredArchive(*c)){if(!Rename(dest+".bak",dest,error))return false;}
            else if(c->Existed){if(!SafeFile::Write(dest,c->Before,&error))return false;}
            else {SafeFile::ReleaseHandles(dest);if(!Remove(dest,error))return false;}
        }
        if (marked) for (const auto& c : changes)
            if (IsRetiredArchive(c) && !Remove(root+"/"+Destination(c,house)+".bak",error)) return false;
        return ClearJournal(path,marker,error);
    }
    static bool Commit(const std::string& root,int house,const std::vector<Change>& changes,std::string& error,const Fault& fault={}){
        return CommitScoped(root, house, changes, error, fault, false);
    }
    static bool CommitStudioPopulation(const std::string& root, const std::vector<Change>& changes,
            std::string& error, const Fault& fault={}) {
        return CommitScoped(root, 0, changes, error, fault, true);
    }
private:
    static bool CommitScoped(const std::string& root, int house, const std::vector<Change>& changes,
            std::string& error, const Fault& fault, bool studioPopulation) {
        if(!Recover(root,error))return false;std::vector<uint8_t> journal;
        try{journal=Encode(house,changes,studioPopulation);int h;std::vector<Change> c;Decode(journal,h,c);}catch(const std::exception& e){error=e.what();return false;}
        const bool deletion=IsDeletionJournal(journal[4]);
        const bool strictReplacement=journal[4]>=7&&!deletion;
        for(const auto& c:changes){
            const auto relative=Destination(c,house);
            const bool strict=deletion||strictReplacement||IsExport(c,house);
            if(!(strict?SafeDeletionTarget(root,relative,error):Safe(root,relative,error)))return false;
            if (studioPopulation && c.Slot == StudioCharacter && !CheckStudioCharacterAlias(root, c.CharacterNumber, error))
                return false;
            std::vector<uint8_t> now;bool exists=false;
            const auto destination=root+"/"+relative;
            if ((strict || c.Slot>=5) && SafeFile::HasLeftover(destination)) {
                error="Transaction destination has unfinished save files";return false;
            }
            if(!Read(destination,now,exists,error))return false;
            if(exists!=c.Existed||(exists&&now!=c.Before)){error="Lot changed during converter preparation";return false;}
        }
        if(!SafeFile::Write(root+"/.odh-rezone-journal",journal,&error))return false;
        unsigned step=0;
        for(const auto& c:changes) {
            if(fault&&fault(++step))return Failed(root,error);
            const auto relative=Destination(c,house);
            const auto destination=root+"/"+relative;
            const bool replacing=strictReplacement||(IsExport(c,house)&&!RemovesFile(c));
            if((deletion||replacing)&&!SafeDeletionTarget(root,relative,error))return Failed(root,error);
            if (studioPopulation && c.Slot == StudioCharacter && !CheckStudioCharacterAlias(root, c.CharacterNumber, error))
                return Failed(root, error);
            if((deletion&&!RemovesFile(c))||replacing) {
                std::vector<uint8_t> now;
                bool exists=false;
                if(!Read(destination,now,exists,error))return Failed(root,error);
                if(exists!=c.Existed||(exists&&now!=c.Before)||SafeFile::HasLeftover(destination)) {
                    error="Family transaction file changed before replacement";
                    return Failed(root,error);
                }
            }
            if(RemovesFile(c) ? !StageRemoval(destination,c.Before,error) : !SafeFile::Write(destination,c.After,&error))
                return Failed(root,error);
        }
        if((fault&&fault(++step))||!SafeFile::Write(root+"/.odh-rezone-commit",Marker(journal),&error))return Failed(root,error);
        // The durable marker commits. Cleanup failure must not leave the caller
        // using old in-memory ownership after the files have already committed.
        try {
            std::string cleanup;
            Recover(root, cleanup);
        } catch (...) {
            // Leave the committed journal for the next recovery attempt.
        }
        return true;
    }
    static constexpr size_t FileBytes=64*1024*1024;
    static constexpr size_t JournalBytes=128*1024*1024;
    static constexpr size_t MaxExportFilename=240;
    static constexpr unsigned HomeExport=24;
    static constexpr unsigned FamilyExportRemoval=25;
    static constexpr unsigned HomeExportRetirement=26;
    static constexpr unsigned ImportExportRetirement=27;
    static constexpr unsigned StudioCharacter=28;
    static constexpr unsigned MaxHomeExports=64;
    static constexpr unsigned VisitSaveVersion=12;
    static constexpr unsigned StudioPopulationVersion=13;
    static constexpr unsigned MaxStudioCharacters=30;
    static bool IsDeletionJournal(unsigned version) { return version==4||version==5||version==9; }
    static bool IsRetiredArchive(const Change& change) {
        return change.Slot==HomeExportRetirement || change.Slot==ImportExportRetirement;
    }
    static bool RemovesFile(const Change& change) {
        return change.RemoveCharacter || change.Slot==FamilyExportRemoval || IsRetiredArchive(change);
    }
    static bool CaptureRetiredArchive(const std::string& root, int house, unsigned slot,
            const std::string& filename, Change& change, std::string& error) {
        if (!CaptureExport(root,house,slot,filename,change,error)) return false;
        if (change.Existed && SafeFile::IffComplete(change.Before)) return true;
        error="The old household export must exist before retirement";
        return false;
    }
    static bool IsExport(const Change& change,int house) {
        return (house==7 && (change.Slot==7||change.Slot==8)) ||
            (house>=0 && house<=99 && (change.Slot==ImportExport || change.Slot==ImportExport+1)) ||
            (house>=1 && house<=99 && change.Slot==HomeExport) ||
            (house==0 && change.Slot==FamilyExportRemoval) ||
            (house>=90 && house<=92 && IsRetiredArchive(change));
    }
    static std::string FoldFilename(std::string name) {
        for (auto& ch : name) if (ch>='A'&&ch<='Z') ch=char(ch-'A'+'a');
        return name;
    }
    static bool ValidExportFilename(const std::string& name, bool preserveExtensionCase, bool magicAllowed) {
        if (name.size()<5 || name.size()>MaxExportFilename || name.front()=='.' ||
            name.find_first_of("/\\:*?\"<>|")!=std::string::npos ||
            std::any_of(name.begin(),name.end(),[](unsigned char ch){return ch<32||ch==127;}))
            return false;
        const auto extension=name.substr(name.size()-4);
        if (preserveExtensionCase ? (FoldFilename(extension)!=".fam" &&
                                     (!magicAllowed || FoldFilename(extension)!=".mtf"))
                                  : (extension!=".FAM" && (!magicAllowed || extension!=".MTF"))) return false;
        // Device names are still special when supplied with an extension on Windows.
        auto stem=FoldFilename(name.substr(0,name.find('.')));
        while (!stem.empty()&&stem.back()==' ') stem.pop_back();
        if (stem.empty()||stem=="con"||stem=="prn"||stem=="aux"||stem=="nul") return false;
        return !(stem.size()==4 && (stem.compare(0,3,"com")==0||stem.compare(0,3,"lpt")==0) &&
            stem[3]>='0' && stem[3]<='9');
    }
    static bool IsSnapshotReplacement(const Change& change) {
        return change.HouseNumber || change.VisitFamily || change.VisitGeneration;
    }
    static std::string CharacterRelative(unsigned number, bool lowercase) {
        char name[32];
        std::snprintf(name, sizeof name, lowercase ? "Characters/user%05u.iff" : "Characters/User%05u.iff", number);
        return name;
    }
    static bool CheckStudioCharacterAlias(const std::string& root, unsigned number, std::string& error) {
        const auto relative = CharacterRelative(number, true);
        if (!SafeDeletionTarget(root, relative, error)) return false;
        const auto path = root + "/" + relative;
        if (SafeFile::Exists(path) || SafeFile::HasLeftover(path)) {
            error = "Studio character number has an existing save file";
            return false;
        }
        return true;
    }
    static std::string Destination(const Change& change,int house) {
        if (IsExport(change,house)) {
            const bool preserveCase = change.Slot==HomeExport || change.Slot==ImportExport+1 ||
                change.Slot==FamilyExportRemoval || IsRetiredArchive(change);
            const bool magicAllowed = (house>=90 && house<=92 && change.Slot!=HomeExportRetirement) ||
                change.Slot==FamilyExportRemoval; // Also used to inspect existing archives by name.
            if (!ValidExportFilename(change.ExportFilename,preserveCase,magicAllowed) || IsSnapshotReplacement(change) ||
                change.CharacterNumber || change.RemoveCharacter || change.LowercaseCharacter) return {};
            if (change.Slot==ImportExportRetirement &&
                FoldFilename(change.ExportFilename.substr(change.ExportFilename.size()-4))!=".mtf") return {};
            return "Export/"+change.ExportFilename;
        }
        if (!change.ExportFilename.empty()) return {};
        if (IsSnapshotReplacement(change)) {
            if (house || change.CharacterNumber || change.RemoveCharacter || change.LowercaseCharacter) return {};
            if (change.Slot==2 && change.HouseNumber>0 && change.HouseNumber<=99 &&
                !change.VisitFamily && !change.VisitGeneration)
                return Relative(2,change.HouseNumber);
            if (change.Slot==13 && !change.HouseNumber && change.VisitFamily>=0 &&
                change.VisitFamily<=32767 && change.VisitGeneration)
                return "Visits/Family"+std::to_string(change.VisitFamily)+
                    "/Visit"+std::to_string(change.VisitGeneration)+".iff";
            return {};
        }
        if (change.Slot<5) return Relative(change.Slot,house);
        if (change.Slot == StudioCharacter) {
            if (house || change.RemoveCharacter || change.LowercaseCharacter || change.CharacterNumber > 99999)
                return {};
            return CharacterRelative(change.CharacterNumber, false);
        }
        if (!((house==7 && change.Slot<=6) || (house==0 && change.Slot<=12) ||
              (house>=0 && house<=99 && change.Slot>=FirstImportedCharacter && change.Slot<FirstImportedCharacter+8)) ||
            change.CharacterNumber>99999) return {};
        return CharacterRelative(change.CharacterNumber, change.LowercaseCharacter);
    }
    static bool CaptureExistingSnapshot(const std::string& root, Change& change, std::string& error) {
        if (!IsSnapshotReplacement(change)) { error="Invalid affected lot destination"; return false; }
        const auto relative=Destination(change,0);
        if (!SafeDeletionTarget(root,relative,error)) return false;
        const auto destination=root+"/"+relative;
        if (SafeFile::HasLeftover(destination)) {
            error="Lot replacement has unfinished save files";
            return false;
        }
        if (!Read(destination,change.Before,change.Existed,error)) return false;
        if (!change.Existed || !SafeFile::IffComplete(change.Before)) {
            error="Lot replacement needs an existing complete file";
            return false;
        }
        return true;
    }
    static bool ClearJournal(const std::string& path,const std::string& marker,std::string& error) {
        return Remove(path,error)&&Remove(path+".new",error)&&Remove(path+".bak",error)&&
            Remove(marker,error)&&Remove(marker+".new",error)&&Remove(marker+".bak",error);
    }
    static bool Rename(const std::string& from,const std::string& to,std::string& error) {
        SafeFile::ReleaseHandles(from);
        SafeFile::ReleaseHandles(to);
        if(!std::rename(from.c_str(),to.c_str()))return true;
        error="Cannot move family transaction file: "+from+" ("+std::strerror(errno)+")";
        return false;
    }
    static bool StageRemoval(const std::string& destination,const std::vector<uint8_t>& expected,
            std::string& error) {
        if(SafeFile::HasLeftover(destination)) {
            error="An unfinished save blocked family file removal";
            return false;
        }
        std::vector<uint8_t> content;
        bool present=false;
        if(!Read(destination,content,present,error))return false;
        if(!present||content!=expected) {
            error="A family file changed before removal";
            return false;
        }
        return Rename(destination,destination+".bak",error);
    }
    static bool SafeDeletionTarget(const std::string& root,const std::string& relative,std::string& error,
            bool withCompanions=true) {
        if(!Safe(root,relative,error,withCompanions))return false;
#ifndef __3DS__
        const auto expectedType=[&](const std::filesystem::path& path,std::filesystem::file_type expected) {
            std::error_code ec;
            const auto type=std::filesystem::symlink_status(path,ec).type();
            if((ec&&ec!=std::errc::no_such_file_or_directory) ||
                (type!=std::filesystem::file_type::not_found && type!=expected)) {
                error="Invalid family transaction file: "+path.string();
                return false;
            }
            return true;
        };
        const auto base=std::filesystem::path(root);
        for(auto parent=std::filesystem::path(relative).parent_path();!parent.empty();parent=parent.parent_path()) {
            if(!expectedType(base/parent,std::filesystem::file_type::directory))return false;
        }
        for(const auto* suffix:{"",".bak",".new",".tmp"}) {
            if (!withCompanions && *suffix) continue;
            if(!expectedType(base/(relative+suffix),std::filesystem::file_type::regular))return false;
        }
#endif
        return true;
    }
    static bool RecognizeReplacementRecovery(const std::string& path,const Change& change,std::string& error) {
        std::vector<uint8_t> current,backup,staged;
        bool exists=false,hasBackup=false,hasStaged=false;
        if (!Read(path,current,exists,error)||!Read(path+".bak",backup,hasBackup,error)||
            !Read(path+".new",staged,hasStaged,error)) return false;
        const auto known=[&](const auto& bytes){return bytes==change.After||(change.Existed&&bytes==change.Before);};
        const auto prefix=[&](const auto& bytes){
            return staged.size()<=bytes.size() && std::equal(staged.begin(),staged.end(),bytes.begin());
        };
        if (SafeFile::Exists(path+".tmp") || (exists&&!known(current)) || (hasBackup&&!known(backup)) ||
            (hasStaged&&!prefix(change.After)&&(!change.Existed||!prefix(change.Before)))) {
            error="Family file recovery found unrelated changed files; journal retained";
            return false;
        }
        return true;
    }
    static bool RecoverDeletion(const std::string& root,const std::vector<Change>& changes,
            bool committed,std::string& error) {
        // A removed file's preimage moves by rename. Its backup belongs to this
        // journal only if both its bytes and the observed rename state match.
        // Validate all participants before touching even a known backup.
        std::vector<bool> present;
        present.reserve(changes.size());
        const auto unrelated=[&](){
            error="Family removal recovery found unrelated changes; journal retained";
            return false;
        };
        for(const auto& change:changes) {
            const auto relative=Destination(change,0);
            if(!SafeDeletionTarget(root,relative,error))return false;
            const auto path=root+"/"+relative;
            std::vector<uint8_t> bytes,backup,staged;
            bool exists=false,hasBackup=false,hasStaged=false;
            if(!Read(path,bytes,exists,error) || !Read(path+".bak",backup,hasBackup,error) ||
                !Read(path+".new",staged,hasStaged,error))return false;
            if(SafeFile::Exists(path+".tmp"))return unrelated();
            if(RemovesFile(change)) {
                if(hasStaged || (exists&&bytes!=change.Before) || (hasBackup&&backup!=change.Before) ||
                    (exists&&hasBackup) || (!committed&&!exists&&!hasBackup))return unrelated();
            } else {
                if((exists&&bytes!=change.Before&&bytes!=change.After) ||
                    (hasBackup&&backup!=change.Before&&backup!=change.After) ||
                    (!exists&&!hasBackup))return unrelated();
                if(hasStaged) {
                    const auto prefix=[&](const auto& expected){
                        return staged.size()<=expected.size() &&
                            std::equal(staged.begin(),staged.end(),expected.begin());
                    };
                    if(!prefix(change.Before)&&!prefix(change.After))return unrelated();
                }
            }
            present.push_back(exists);
        }
        // Redo in publication order, undo in reverse. Restore old ownership
        // before moving back toward the old lot images, and publish new
        // ownership only after any affected lots are ready.
        for(size_t step=0;step<changes.size();++step) {
            const size_t i=committed?step:changes.size()-1-step;
            const auto& change=changes[i];
            const auto path=root+"/"+Destination(change,0);
            if(RemovesFile(change)) {
                if(committed) {
                    if(present[i]&&!StageRemoval(path,change.Before,error))return false;
                    if(!Remove(path+".bak",error))return false;
                } else if(!present[i]&&!Rename(path+".bak",path,error))return false;
                continue;
            }
            if(SafeFile::HasLeftover(path)) {
                SafeFile::Recover(path,[&](const auto& b){return b==change.Before||b==change.After;});
                if(SafeFile::HasLeftover(path)) {
                    error="Family removal recovery could not clear replacement staging";
                    return false;
                }
            }
            const auto& desired=committed?change.After:change.Before;
            std::vector<uint8_t> document;
            bool exists=false;
            if(!Read(path,document,exists,error))return false;
            if(!exists)return unrelated();
            if(document!=desired&&!SafeFile::Write(path,desired,&error))return false;
        }
        return true;
    }
    static bool Failed(const std::string& root,std::string& error){
        std::string recovery;bool committed=false;bool ok=Recover(root,recovery,&committed);
        if(committed)return true; // marker was durably prepared before a rename error
        if(!ok)error+="; rollback: "+recovery;
        else if(error.empty())error="Converter interrupted; previous state restored";
        return false;
    }
    static bool Safe(const std::string& root,const std::string& relative,std::string& error,bool withCompanions=true){
        if(root.empty()||relative.empty()){error="Invalid converter destination";return false;}
#ifndef __3DS__
        std::error_code ec;auto base=odh::hostfs::canonical(std::filesystem::path(root),ec);if(ec){error="Cannot resolve converter save root";return false;}
        for(const auto* suffix:{"", ".new", ".bak", ".tmp"}){
            if (!withCompanions && *suffix) continue;
            auto target=odh::hostfs::weakly_canonical(base/(relative+suffix),ec);
            if(ec){error="Cannot resolve converter destination";return false;}
            const auto b=base.generic_string(),t=target.generic_string();
            if(t.size()<=b.size()||t.compare(0,b.size(),b)||t[b.size()]!='/'){
                error="Converter destination escapes private saves";return false;
            }
        }
#endif
        return true;
    }
    static bool Remove(const std::string& path,std::string& error){errno=0;if(!std::remove(path.c_str())||errno==ENOENT)return true;error="Cannot remove converter recovery file";return false;}
    static void Put(std::vector<uint8_t>& b,uint64_t v,unsigned n){for(unsigned i=0;i<n;++i)b.push_back(uint8_t(v>>(8*i)));}
    // Corruption checksum, not an authorization signature. Destination authority
    // comes from the private-root check and the fixed slot list below.
    static uint64_t Hash(const std::vector<uint8_t>& b,size_t n){uint64_t h=1469598103934665603ULL;for(size_t i=0;i<n;++i){h^=b[i];h*=1099511628211ULL;}return h;}
    static std::vector<uint8_t> Marker(const std::vector<uint8_t>& b){std::vector<uint8_t> r={'O','D','H','C',1};Put(r,Hash(b,b.size()),8);return r;}
    static std::vector<uint8_t> Encode(int house,const std::vector<Change>& changes,bool studioPopulation) {
        const bool removeExport=std::any_of(changes.begin(),changes.end(),[](const auto& c){return c.Slot==FamilyExportRemoval;});
        const bool retireHomeExport=std::any_of(changes.begin(),changes.end(),[](const auto& c){return c.Slot==HomeExportRetirement;});
        const bool retireImportExport=std::any_of(changes.begin(),changes.end(),[](const auto& c){return c.Slot==ImportExportRetirement;});
        const bool homeExports=std::any_of(changes.begin(),changes.end(),[](const auto& c){return c.Slot==HomeExport;});
        const bool importing=std::any_of(changes.begin(),changes.end(),[](const auto& c){return c.Slot>=FirstImportedCharacter;});
        const bool characters=std::any_of(changes.begin(),changes.end(),[](const auto& c){return c.Slot>4;});
        const bool deletion=std::any_of(changes.begin(),changes.end(),[](const auto& c){return c.RemoveCharacter;});
        const bool replacements=std::any_of(changes.begin(),changes.end(),IsSnapshotReplacement);
        const bool visitSave=house==0 && changes.size()==2 && changes[0].Slot==13 &&
            !changes[0].Existed && changes[1].Slot==1 && changes[1].Existed;
        const bool exports=std::any_of(changes.begin(),changes.end(),[house](const auto& c){
            return c.Slot!=FamilyExportRemoval && IsExport(c,house);
        });
        if(((replacements||removeExport)&&!deletion&&!visitSave)||changes.size()>255)
            throw std::runtime_error("Invalid family deletion scope");
        if (homeExports && changes.size()>MaxHomeExports+2)
            throw std::runtime_error("Too many home save exports");
        const auto version = studioPopulation ? StudioPopulationVersion : visitSave ? VisitSaveVersion : retireImportExport ? 11 :
            retireHomeExport ? 10 : removeExport ? 9 : homeExports ? 8 : importing ? 7 :
            exports ? 6 : replacements ? 5 : deletion ? 4 : house==0 ? 3 : characters ? 2 : 1;
        std::vector<uint8_t> b={'O','D','H','Z',uint8_t(version)};
        Put(b,house,2);
        Put(b,changes.size(),1);
        for (const auto& c:changes) {
            const bool replacement=IsSnapshotReplacement(c);
            const bool exporting=IsExport(c,house);
            if(((replacement||exporting)&&Destination(c,house).empty()) ||
                (!exporting&&!c.ExportFilename.empty()) || (exports&&deletion) || c.Slot>255 ||
                c.RemoveCharacter!=(deletion&&!replacement&&!exporting&&c.Slot>=5) ||
                (c.LowercaseCharacter&&!c.RemoveCharacter) || c.CharacterNumber>99999)
                throw std::runtime_error("Invalid family deletion entry");
            if(c.Before.size()>FileBytes||c.After.size()>FileBytes||
                b.size()+22+c.Before.size()+c.After.size()+c.ExportFilename.size()+8>JournalBytes)
                throw std::runtime_error("Converter journal exceeds its size limit");
            Put(b,c.Slot,1);
            Put(b,c.Existed,1);
            if(exporting) {
                Put(b,c.ExportFilename.size(),1);
                b.insert(b.end(),c.ExportFilename.begin(),c.ExportFilename.end());
            } else if(replacement) {
                Put(b,c.Slot==2?unsigned(c.HouseNumber):unsigned(c.VisitFamily),4);
                if(c.Slot==13) Put(b,c.VisitGeneration,4);
            } else if (b[4]!=1) Put(b,c.CharacterNumber|(c.LowercaseCharacter?0x80000000u:0u),4);
            Put(b,c.Before.size(),4);
            Put(b,c.After.size(),4);
            b.insert(b.end(),c.Before.begin(),c.Before.end());
            b.insert(b.end(),c.After.begin(),c.After.end());
        }
        Put(b,Hash(b,b.size()),8);
        return b;
    }
    static void Decode(const std::vector<uint8_t>& b,int& house,std::vector<Change>& changes){
        if(b.size()<16||b.size()>JournalBytes||std::memcmp(b.data(),"ODHZ",4)||
            (b[4]<1||b[4]>StudioPopulationVersion))throw std::runtime_error("Invalid converter journal header");
        const bool studioPopulation=b[4]==StudioPopulationVersion;
        const bool visitSave=b[4]==VisitSaveVersion;
        const bool removeExport=b[4]==9;
        const bool retireHomeExport=b[4]==10;
        const bool homeExports=b[4]==8||retireHomeExport;
        const bool retireImportExport=b[4]==11;
        const bool importing=b[4]==7||retireImportExport;
        const bool exports=b[4]==6;
        const bool tutorial=b[4]==2||exports;
        const bool deletion=IsDeletionJournal(b[4]);
        const bool replacements=b[4]==5||removeExport;
        const bool family=b[4]==3||deletion;
        size_t p=5;auto get=[&](unsigned n){if(p+n>b.size())throw std::runtime_error("Truncated converter journal");uint64_t v=0;for(unsigned i=0;i<n;++i)v|=uint64_t(b[p++])<<(8*i);return v;};
        house=int(get(2));auto count=get(1);
        if(studioPopulation ? (house!=0||count<1||count>MaxStudioCharacters+1) :
            visitSave ? (house!=0||count!=2) :
            retireImportExport ? (house<90||house>92||count<6||count>13) :
            homeExports ? (house<1||house>99||count<(retireHomeExport?4:3)||count>MaxHomeExports+2) :
            importing ? (house<0||house>99||count<unsigned(house?3:2)||count>unsigned(house?12:10)) : family ? (house!=0||count<2||(!replacements&&count>9)) :
            (house<1||house>32767||(tutorial?(house!=7||(exports?(count<5||count>6):count!=4)):(count<2||count>4))))
            throw std::runtime_error("Invalid converter journal scope");
        unsigned seen=0;changes.clear();
        std::vector<unsigned> characterNumbers;
        std::set<std::string> lotDestinations;
        std::set<std::string> exportDestinations;
        for(unsigned i=0;i<count;++i){Change c;c.Slot=unsigned(get(1));auto exists=get(1);c.Existed=exists==1;
            if (studioPopulation && (c.Slot != (i+1 == count ? 1u : StudioCharacter) || c.Existed != (i+1 == count)))
                throw std::runtime_error("Invalid Studio population publication order");
            if(visitSave && (c.Slot!=(i==0?13u:1u) || c.Existed!=(i==1)))
                throw std::runtime_error("Invalid visit save publication order");
            const bool replacement=(replacements&&(c.Slot==2||c.Slot==13))||(visitSave&&i==0);
            const bool exportRemoval=removeExport&&c.Slot==FamilyExportRemoval;
            const bool exporting=(exports||importing||homeExports||exportRemoval)&&IsExport(c,house);
            const bool retire=retireHomeExport&&i+1==count;
            if(homeExports && c.Slot!=(i<2 ? i+1 : retire ? HomeExportRetirement : HomeExport))
                throw std::runtime_error("Invalid home save publication order");
            if(exporting) {
                const auto nameBytes=get(1);
                if(nameBytes>MaxExportFilename||nameBytes>b.size()-p)throw std::runtime_error("Invalid family export filename size");
                c.ExportFilename.assign(reinterpret_cast<const char*>(b.data()+p),size_t(nameBytes));
                p+=size_t(nameBytes);
                if(Destination(c,house).empty()||!exportDestinations.insert(FoldFilename(c.ExportFilename)).second)
                    throw std::runtime_error("Invalid or duplicate family export destination");
            } else if(replacement) {
                const auto number=get(4);
                if(number>32767)throw std::runtime_error("Invalid family lot destination");
                if(c.Slot==2)c.HouseNumber=int(number);
                else {c.VisitFamily=int(number);c.VisitGeneration=uint32_t(get(4));}
                const auto destination=Destination(c,house);
                if((!c.Existed&&!visitSave)||!characterNumbers.empty()||destination.empty()||
                    !lotDestinations.insert(destination).second)
                    throw std::runtime_error("Invalid family lot replacement entry");
            } else if(importing||tutorial||family||homeExports||visitSave||studioPopulation)c.CharacterNumber=unsigned(get(4));
            c.RemoveCharacter=deletion&&!replacement&&!exporting&&c.Slot>=5;
            if(c.RemoveCharacter&&(c.CharacterNumber&0x80000000u)) {
                c.LowercaseCharacter=true;
                c.CharacterNumber&=0x7fffffffu;
            }
            auto before=get(4),after=get(4);
            const unsigned maxSlot = retireImportExport ? ImportExportRetirement :
                exportRemoval ? FamilyExportRemoval : importing ? ImportExport+1 : family ? 12U : exports ? 8U : tutorial ? 6U : 4U;
            if((!studioPopulation&&!homeExports&&!replacement&&(c.Slot<1||c.Slot>maxSlot||(seen&(1U<<c.Slot))))||
                exists>1||before>FileBytes||after>FileBytes||p+before+after+8>b.size()||(!exists&&before))
                throw std::runtime_error("Invalid converter journal entry");
            if (c.Slot==ImportExportRetirement && (!retireImportExport || !exporting || !c.Existed || after))
                throw std::runtime_error("Invalid retired Magic Town import export");
            if (retire && (!exporting || !c.Existed || after || !std::any_of(changes.begin(),changes.end(),[](const auto& change){
                    const auto& name=change.ExportFilename;
                    return name.size()>4 && FoldFilename(name.substr(name.size()-4))==".mtf";
                }))) throw std::runtime_error("Invalid retired home export");
            if(!replacement&&!exporting&&c.Slot>=5) {
                if(c.Existed!=c.RemoveCharacter||(c.RemoveCharacter&&after)||c.CharacterNumber>99999||
                   std::find(characterNumbers.begin(),characterNumbers.end(),c.CharacterNumber)!=characterNumbers.end())
                    throw std::runtime_error("Invalid character journal entry");
                characterNumbers.push_back(c.CharacterNumber);
            } else if(c.CharacterNumber) throw std::runtime_error("Invalid tutorial journal destination");
            if(importing) {
                const bool character=c.Slot>=FirstImportedCharacter && c.Slot<ImportExport;
                const bool validCharacter=character && c.Slot==FirstImportedCharacter+i;
                const bool validExport=exporting && !IsRetiredArchive(c) &&
                    c.Slot==ImportExport+exportDestinations.size()-1 &&
                    i+1==characterNumbers.size()+exportDestinations.size() && !characterNumbers.empty();
                const bool retirement=retireImportExport && c.Slot==ImportExportRetirement &&
                    i+3==count && exportDestinations.size()==3;
                const bool last=i+1==count && c.Slot==1 && c.Existed;
                const bool houseFile=house && i+2==count && c.Slot==2;
                if(!(validCharacter||validExport||retirement||last||houseFile))
                    throw std::runtime_error("Invalid family import publication order");
                if (retireImportExport && validExport) {
                    const auto extension=FoldFilename(c.ExportFilename.substr(c.ExportFilename.size()-4));
                    if (extension!=(c.Slot==ImportExport ? ".mtf" : ".fam"))
                        throw std::runtime_error("Invalid Magic Town import export format");
                }
            }
            if(family) {
                const bool validExportRemoval=exportRemoval && i+2==count && c.Existed &&
                    !after && !characterNumbers.empty();
                if(i+1==count ? (c.Slot!=1||!c.Existed) :
                    (!replacement&&!validExportRemoval&&c.Slot!=4+characterNumbers.size()))
                    throw std::runtime_error("Invalid family journal publication order");
            }
            if(!replacement)seen|=1U<<c.Slot;
            c.Before.assign(b.begin()+p,b.begin()+p+before);p+=before;c.After.assign(b.begin()+p,b.begin()+p+after);p+=after;
            const char* required = studioPopulation ? (c.Slot == StudioCharacter ? "OBJD" : "NBRS") : nullptr;
            if((c.Existed&&!SafeFile::IffComplete(c.Before, required))||(!RemovesFile(c)&&!SafeFile::IffComplete(c.After, required)))
                throw std::runtime_error("Invalid converter IFF preimage");
            changes.push_back(std::move(c));}
        const bool home = seen == 6;            // Neighborhood and house
        const bool zoning = (seen & 12) == 12; // House and zoning, optional family and description
        const bool editedLot = seen == 22 && !LotDescriptionRelative(house).empty();
        const bool validTutorial=exports?(seen&~384U)==102&&!exportDestinations.empty():seen==102;
        const bool validImport=importing&&!characterNumbers.empty()&&(seen&2)&&(!house||(seen&4));
        const bool validScope=studioPopulation||visitSave||homeExports||(importing?validImport:family|| (tutorial?validTutorial:((home||zoning||editedLot)&&
            (!zoning||(house<=80&&!(house>=21&&house<=49))))));
        if (!validScope || (retireImportExport && !(seen&(1U<<ImportExportRetirement))) ||
            (b[4]==5&&(lotDestinations.empty()||characterNumbers.empty())) ||
            (removeExport&&exportDestinations.size()!=1) ||
            p+8!=b.size() || get(8)!=Hash(b,b.size()-8))
            throw std::runtime_error("Converter journal checksum/layout mismatch");
    }
};
}}
