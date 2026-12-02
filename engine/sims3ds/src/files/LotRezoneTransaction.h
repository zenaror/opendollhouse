/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "files/SafeFile.h"
#include <algorithm>
#include <cstdio>
#include <cerrno>
#include <cstring>
#include <functional>
#include <stdexcept>
#ifndef __3DS__
#include "odh/host_filesystem.hpp"
#endif
namespace FSO { namespace Files {
// A house with its neighborhood, zoning or lot details inside private UserData.
// Uses SafeFile durability; physical power-loss guarantees depend on that writer/filesystem.
class LotRezoneTransaction {
public:
    struct Change {
        unsigned Slot;
        bool Existed=false;
        std::vector<uint8_t> Before, After;
        unsigned CharacterNumber=0; // Tutorial reset only, slots 5 and 6.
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
        exists=true;if(std::fseek(f,0,SEEK_END)||std::ftell(f)<0){std::fclose(f);error="Cannot measure converter file";return false;}
        long n=std::ftell(f);std::rewind(f);if(n>128*1024*1024){std::fclose(f);error="Converter file exceeds journal bound";return false;}
        out.resize(n);bool ok=out.empty()||std::fread(out.data(),1,out.size(),f)==out.size();if(std::fclose(f))ok=false;
        if(!ok)error="Cannot read complete converter file";return ok;
    }
    static bool Capture(const std::string& root,int house,unsigned slot,const std::vector<uint8_t>& after,Change& c,std::string& error){
        if(!Safe(root,Relative(slot,house),error))return false;c.Slot=slot;c.CharacterNumber=0;c.After=after;
        return Read(root+"/"+Relative(slot,house),c.Before,c.Existed,error);
    }
    static bool CaptureTutorialCharacter(const std::string& root, unsigned slot, unsigned number,
            Change& change, std::string& error) {
        change.Slot=slot;
        change.CharacterNumber=number;
        const auto relative=Destination(change,7);
        if ((slot!=5 && slot!=6) || !Safe(root,relative,error) ||
            !Read(root+"/"+relative,change.Before,change.Existed,error)) return false;
        if (change.Existed) {
            error="Tutorial character file is already in use";
            return false;
        }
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
        for(const auto& c:changes)if(!Safe(root,Destination(c,house),error))return false;
        const auto expected=Marker(journal);
        if(SafeFile::HasLeftover(marker)&&SafeFile::Recover(marker,[&](const auto& b){return b==expected;})==SafeFile::Result::Damaged){error="Damaged converter commit marker retained";return false;}
        if(!Read(marker,committed,marked,error))return false;
        if(marked&&committed!=expected){error="Converter commit marker mismatch";return false;}
        // Inspect every destination first. Recognize interrupted SafeFile rename
        // states; unknown user edits must not be overwritten by a rollback.
        std::vector<const Change*> rollback;
        for(const auto& c:changes){
            auto dest=root+"/"+Destination(c,house);
            std::vector<uint8_t> now;bool present=false;if(!Read(dest,now,present,error))return false;
            if(present && now!=c.After && (!c.Existed || now!=c.Before)){
                error="Converter recovery found unrelated changed files; journal retained";return false;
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
        for (const auto* c : rollback) {
            auto dest=root+"/"+Destination(*c,house);
            if(c->Existed){if(!SafeFile::Write(dest,c->Before,&error))return false;}
            else {SafeFile::ReleaseHandles(dest);if(!Remove(dest,error))return false;}
        }
        return Remove(path,error)&&Remove(path+".new",error)&&Remove(path+".bak",error)&&Remove(marker,error)&&Remove(marker+".new",error)&&Remove(marker+".bak",error);
    }
    static bool Commit(const std::string& root,int house,const std::vector<Change>& changes,std::string& error,const Fault& fault={}){
        if(!Recover(root,error))return false;std::vector<uint8_t> journal;
        try{journal=Encode(house,changes);int h;std::vector<Change> c;Decode(journal,h,c);}catch(const std::exception& e){error=e.what();return false;}
        for(const auto& c:changes){
            if(!Safe(root,Destination(c,house),error))return false;std::vector<uint8_t> now;bool exists=false;
            if(!Read(root+"/"+Destination(c,house),now,exists,error))return false;
            if(exists!=c.Existed||(exists&&now!=c.Before)){error="Lot changed during converter preparation";return false;}
        }
        if(!SafeFile::Write(root+"/.odh-rezone-journal",journal,&error))return false;
        unsigned step=0;
        for(const auto& c:changes)if((fault&&fault(++step))||!SafeFile::Write(root+"/"+Destination(c,house),c.After,&error))return Failed(root,error);
        if((fault&&fault(++step))||!SafeFile::Write(root+"/.odh-rezone-commit",Marker(journal),&error))return Failed(root,error);
        // The durable marker commits. Cleanup failure must not leave the caller
        // using old in-memory ownership after the files have already committed.
        std::string cleanup;Recover(root,cleanup);return true;
    }
private:
    static std::string Destination(const Change& change,int house) {
        if (change.Slot!=5 && change.Slot!=6) return Relative(change.Slot,house);
        if (house!=7 || change.CharacterNumber>99999) return {};
        char name[32];
        std::snprintf(name,sizeof name,"Characters/User%05u.iff",change.CharacterNumber);
        return name;
    }
    static bool Failed(const std::string& root,std::string& error){
        std::string recovery;bool committed=false;bool ok=Recover(root,recovery,&committed);
        if(committed)return true; // marker was durably prepared before a rename error
        if(!ok)error+="; rollback: "+recovery;
        else if(error.empty())error="Converter interrupted; previous state restored";
        return false;
    }
    static bool Safe(const std::string& root,const std::string& relative,std::string& error){
        if(root.empty()||relative.empty()){error="Invalid converter destination";return false;}
#ifndef __3DS__
        std::error_code ec;auto base=odh::hostfs::canonical(std::filesystem::path(root),ec);if(ec){error="Cannot resolve converter save root";return false;}
        for(const auto* suffix:{"", ".new", ".bak", ".tmp"}){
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
    static std::vector<uint8_t> Encode(int house,const std::vector<Change>& changes) {
        const bool tutorial=std::any_of(changes.begin(),changes.end(),[](const auto& c){return c.Slot>4;});
        std::vector<uint8_t> b={'O','D','H','Z',uint8_t(tutorial?2:1)};
        Put(b,house,2);
        Put(b,changes.size(),1);
        for (const auto& c:changes) {
            Put(b,c.Slot,1);
            Put(b,c.Existed,1);
            if (tutorial) Put(b,c.CharacterNumber,4);
            Put(b,c.Before.size(),4);
            Put(b,c.After.size(),4);
            b.insert(b.end(),c.Before.begin(),c.Before.end());
            b.insert(b.end(),c.After.begin(),c.After.end());
        }
        Put(b,Hash(b,b.size()),8);
        return b;
    }
    static void Decode(const std::vector<uint8_t>& b,int& house,std::vector<Change>& changes){
        if(b.size()<16||b.size()>128*1024*1024||std::memcmp(b.data(),"ODHZ",4)||
            (b[4]!=1&&b[4]!=2))throw std::runtime_error("Invalid converter journal header");
        const bool tutorial=b[4]==2;
        size_t p=5;auto get=[&](unsigned n){if(p+n>b.size())throw std::runtime_error("Truncated converter journal");uint64_t v=0;for(unsigned i=0;i<n;++i)v|=uint64_t(b[p++])<<(8*i);return v;};
        house=int(get(2));auto count=get(1);
        if(house<1||house>32767||(tutorial?(house!=7||count!=4):(count<2||count>3)))
            throw std::runtime_error("Invalid converter journal scope");
        unsigned seen=0;changes.clear();
        unsigned firstCharacter=100000;
        for(unsigned i=0;i<count;++i){Change c;c.Slot=unsigned(get(1));auto exists=get(1);c.Existed=exists==1;
            if(tutorial)c.CharacterNumber=unsigned(get(4));
            auto before=get(4),after=get(4);
            if(c.Slot<1||c.Slot>(tutorial?6U:4U)||(seen&(1U<<c.Slot))||exists>1||before>64*1024*1024||after>64*1024*1024||p+before+after+8>b.size()||(!exists&&before))throw std::runtime_error("Invalid converter journal entry");
            if(c.Slot>=5) {
                if(c.Existed||c.CharacterNumber>99999||c.CharacterNumber==firstCharacter)
                    throw std::runtime_error("Invalid tutorial character journal entry");
                firstCharacter=c.CharacterNumber;
            } else if(c.CharacterNumber) throw std::runtime_error("Invalid tutorial journal destination");
            seen|=1U<<c.Slot;c.Before.assign(b.begin()+p,b.begin()+p+before);p+=before;c.After.assign(b.begin()+p,b.begin()+p+after);p+=after;
            if((c.Existed&&!SafeFile::IffComplete(c.Before))||!SafeFile::IffComplete(c.After))throw std::runtime_error("Invalid converter IFF preimage");changes.push_back(std::move(c));}
        const bool home = seen == 6;            // Neighborhood and house
        const bool zoning = (seen & 12) == 12 && !(seen & 16); // House and zoning, optionally Neighborhood
        const bool editedLot = seen == 22 && !LotDescriptionRelative(house).empty();
        const bool validScope=tutorial?seen==102:((home||zoning||editedLot)&&
            (!zoning||(house<=80&&!(house>=21&&house<=49))));
        if (!validScope ||
            p+8!=b.size() || get(8)!=Hash(b,b.size()-8))
            throw std::runtime_error("Converter journal checksum/layout mismatch");
    }
};
}}
