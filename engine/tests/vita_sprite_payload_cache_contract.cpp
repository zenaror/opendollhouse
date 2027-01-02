// SPDX-License-Identifier: MPL-2.0
#include "common/VitaSpritePayloadCache.h"
#include <iostream>
#include <memory>
#include <stdexcept>

using FSO::Files::VitaSpritePayloadCache;
static void Check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
int main() {
    try {
        auto cache=std::make_unique<VitaSpritePayloadCache>();
        Check(cache->Bytes.size()==2u*1024*1024,"default payload budget");
        auto zoom=std::make_unique<VitaSpritePayloadCache>(true);
        Check(zoom->Bytes.size()==3u*1024*1024,"zoom payload budget");
        const std::vector<uint8_t> large(256*1024-1,73);
        for (int i=0;i<13;++i) zoom->Insert("x",int64_t(i)*large.size(),large);
        Check(zoom->Count==12 && zoom->Used==zoom->Bytes.size(),"zoom budget enforced");
        zoom->Reset();
        Check(!zoom->Find("x",0,large.size()) && zoom->Bytes.size()==3u*1024*1024,"lot reset");
        for(size_t n=0;n<cache->MaxEntries;++n) {
            const auto name="archive"+std::to_string(n%17);
            const std::vector<uint8_t> payload(13+n%5,uint8_t(n));
            cache->Insert(name,int64_t(n*311),payload);
        }
        Check(cache->Count==cache->MaxEntries,"index failed to fill the bounded cache");
        for(size_t n=0;n<cache->MaxEntries;++n) {
            const auto name="archive"+std::to_string(n%17);
            const auto* entry=cache->Find(name,int64_t(n*311),13+n%5);
            Check(entry,"cache lookup lost an entry");
            for(size_t i=0;i<entry->PayloadSize;++i)
                Check(cache->Bytes[entry->Start+entry->PathSize+i]==uint8_t(n),"lookup returned another payload");
            Check(!cache->Find(name,int64_t(n*311),14+n%5),"payload length is not in the key");
        }
        cache->Reset();
        Check(!cache->Find("archive0",0,13) && cache->Count==0 && cache->Used==0,
              "reset left a stale entry");
        const std::vector<uint8_t> first{1,2,3},duplicate{4,5,6};
        cache->Insert("archive",7,first);cache->Insert("archive",7,duplicate);
        const auto* result=cache->Find("archive",7,3);
        Check(result && cache->Count==1 && cache->Bytes[result->Start+result->PathSize]==1,
              "the first retained payload must remain authoritative");
        cache->Insert("archive",17,duplicate);
        cache->AdmitFloor("archive",7,3,12,11);
        cache->AdmitFloor("other",7,3,12,12);
        Check(cache->FloorBytes==0,"unbacked or oversized floor admitted");
        cache->AdmitFloor("archive",7,3,12,12);
        cache->AdmitFloor("archive",7,3,12,24);
        cache->AdmitFloor("archive",17,3,12,23);
        Check(cache->FloorBytes==12,"duplicate or over-budget reservation");
        auto left=cache->FloorBytes;
        Check(!cache->KeepFloor("archive",17,3,12,left) &&
              !cache->KeepFloor("archive",7,2,12,left) &&
              !cache->KeepFloor("archive",7,3,13,left) && left==12,
              "different range or larger allocation was retained");
        Check(cache->KeepFloor("archive",7,3,12,left) && left==0 &&
              !cache->KeepFloor("archive",7,3,12,left),"floor accounting");
        cache->Reset();
        cache->Insert("archive",7,first);
        left=12;
        Check(!cache->FloorBytes && !cache->KeepFloor("archive",7,3,12,left),
              "floor admission leaked across lots");
        std::cout<<"PASS: 1024 indexed entries, all exact bytes, duplicate and reset contracts\n";
        return 0;
    } catch(const std::exception& error) {
        std::cerr<<error.what()<<'\n';return 1;
    }
}
