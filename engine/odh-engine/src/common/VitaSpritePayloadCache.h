/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <array>
#include <bitset>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace FSO::Files {

// Fixed-capacity first-working-set cache. The index does not allocate and is
// cleared atomically with the entry list at the next private lot boundary.
struct VitaSpritePayloadCache {
    static constexpr size_t MaxEntries=1024;
    struct Entry {
        int64_t Offset;
        size_t Start, PathSize, PayloadSize;
    };
    static constexpr size_t DefaultBytes=2u*1024u*1024u;
    static constexpr size_t ZoomBytes=3u*1024u*1024u;
    explicit VitaSpritePayloadCache(bool zoom=false) : Bytes(zoom ? ZoomBytes : DefaultBytes) {}
    std::vector<uint8_t> Bytes;
    std::array<Entry,MaxEntries> Entries;
    std::array<uint16_t,2*MaxEntries> Index{};
    size_t Used=0,Count=0;

    static size_t KeyHash(std::string_view path,int64_t offset,size_t length) {
        size_t h=std::hash<std::string_view>{}(path);
        const auto combine=[&](size_t value) {h^=value+0x9e3779b9u+(h<<6)+(h>>2);};
        combine(std::hash<int64_t>{}(offset));combine(std::hash<size_t>{}(length));
        return h;
    }
    // Filled by the lot owner before publication. Indices address immutable
    // source ranges, never a pointer into a floor provider or a scene.
    static constexpr size_t IndexedZoomBytes=2u*1024u*1024u;
    std::bitset<MaxEntries> MediumFloors;
    size_t FloorBytes=0;
    void Reset() {
        Used=Count=FloorBytes=0;
        MediumFloors.reset();
        Index.fill(0);
    }
    void AdmitFloor(const std::string& path,int64_t offset,size_t length,size_t cost,size_t available) {
        if (!cost || available>IndexedZoomBytes || FloorBytes>available || cost>available-FloorBytes) return;
        const auto* found=Find(path,offset,length);
        if (!found) return;
        const auto slot=size_t(found-Entries.data());
        if (MediumFloors[slot]) return;
        MediumFloors.set(slot);
        FloorBytes+=cost;
    }
    bool KeepFloor(const std::string& path,int64_t offset,size_t length,size_t cost,size_t& remaining) const {
        if (!cost || cost>remaining) return false;
        const auto* found=Find(path,offset,length);
        if (!found || !MediumFloors[size_t(found-Entries.data())]) return false;
        remaining-=cost;
        return true;
    }
    bool Fits(const std::string& path,size_t payloadSize) const {
        const auto available=Bytes.size()-Used;
        return Count<Entries.size() && path.size()<=available && payloadSize<=available-path.size();
    }

    const Entry* Find(const std::string& path,int64_t offset,size_t length) const {
        size_t slot=KeyHash(path,offset,length)%Index.size();
        while(Index[slot]) {
            const auto& entry=Entries[Index[slot]-1];
            if(entry.Offset==offset && entry.PayloadSize==length && entry.PathSize==path.size() &&
               std::memcmp(Bytes.data()+entry.Start,path.data(),path.size())==0)return &entry;
            slot=(slot+1)%Index.size();
        }
        return nullptr;
    }
    void Insert(const std::string& path,int64_t offset,const uint8_t* payload,size_t length) {
        if(!length || !payload || !Fits(path,length) || Find(path,offset,length))return;
        size_t slot=KeyHash(path,offset,length)%Index.size();
        while(Index[slot])slot=(slot+1)%Index.size();
        Entries[Count]={offset,Used,path.size(),length};
        Index[slot]=uint16_t(++Count);
        std::memcpy(Bytes.data()+Used,path.data(),path.size());
        std::memcpy(Bytes.data()+Used+path.size(),payload,length);
        Used+=path.size()+length;
    }
    void Insert(const std::string& path,int64_t offset,const std::vector<uint8_t>& payload) {
        Insert(path,offset,payload.data(),payload.size());
    }
};
}
