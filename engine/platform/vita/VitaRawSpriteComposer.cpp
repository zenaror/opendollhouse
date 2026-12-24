/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaRawSpriteComposer.h"
#include "common/VitaSpritePayloadCache.h"
#include "common/TS1/TS1VisualLighting.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/SPR2.h"
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#if defined(__vita__)
#include "common/VitaMemoryTrace.h"
#include <psp2/io/fcntl.h>
#endif

namespace odh::vita {
namespace {
using namespace FSO::LotView;
using namespace FSO::Files::Formats::IFF;
using namespace FSO::Files::Formats::IFF::Chunks;
constexpr size_t ImageBudget=8u*1024u*1024u;


struct PayloadView {
    const uint8_t* Data=nullptr;
    size_t Size=0;
};

std::shared_ptr<const PortableSceneImage> Decode(const PortableRawSprite& sprite,PayloadView payload) {
    IffFile file;
    std::vector<std::unique_ptr<PALT>> palettes;
    for (const auto& entry:*sprite.Asset->Palettes) {
        auto palette=std::make_unique<PALT>();
        palette->ChunkID=entry.ID;palette->ChunkProcessed=true;
        palette->Colors.assign(entry.Colors.begin(),entry.Colors.end());
        file.AddChunk(palette.get());palettes.push_back(std::move(palette));
    }
    SPR2 parent;parent.ChunkParent=&file;parent.DefaultPaletteID=sprite.Asset->DefaultPalette;
    SPR2Frame decoded(&parent);st::Reader reader(payload.Data,payload.Size);
    decoded.ReadDeferred(sprite.Asset->Version,reader);
    const auto count=size_t(decoded.Width)*decoded.Height;
    if (!decoded.HasColor() || decoded.ZBufferData.size()!=count) return {};
    auto image=std::make_shared<PortableSceneImage>();
    image->width=decoded.Width;image->height=decoded.Height;image->from_palette=decoded.PalColors!=nullptr;
    image->rgba.resize(count);image->depth.resize(count);
    for (int y=0;y<image->height;++y) for (int x=0;x<image->width;++x) {
        const auto src=size_t(y)*image->width+(sprite.Flip?image->width-1-x:x);
        const auto dst=size_t(y)*image->width+x;
        auto c=decoded.ColorAt(src);
        if (sprite.Opaque && image->from_palette && (c.A || (!decoded.ZeroAlphaRunBits.empty() &&
            (decoded.ZeroAlphaRunBits[src/8]&(1u<<(src%8)))))) c.A=255;
        if (c.A<=2 || (sprite.Fractional && image->from_palette && (c.A>>3)<8)) c.A=0;
        if (sprite.Tone>=0) c=FSO::Common::TS1::PresentVisual565(c,uint8_t(sprite.Tone));
        if (sprite.Grayscale || sprite.Rejected) {
            const unsigned gray=(c.R*77u+c.G*151u+c.B*28u)>>8;
            if(sprite.Rejected){c.R=uint8_t((3*gray+255)/4);c.G=c.B=uint8_t(3*gray/4);}
            else c.R=c.G=c.B=uint8_t(gray);
        }
        image->rgba[dst]=uint32_t(c.R)|(uint32_t(c.G)<<8)|(uint32_t(c.B)<<16)|(uint32_t(c.A)<<24);
        image->depth[dst]=decoded.ZBufferData[src];
    }
#if defined(__vita__)
    return FSO::Common::VitaMemoryTrace::TrackImage(std::move(image), FSO::Common::VitaMemoryTrace::ImageKind::RawSprite);
#else
    return image;
#endif
}
size_t Bytes(const PortableSceneImage& image) {return image.rgba.size()*4+image.depth.size();}
}

struct RawSpriteComposer::Reader {
    // Sprite requests across IFFs are scattered. Small windows retain
    // neighbouring frames without reading 64 KiB for every cold asset.
    static constexpr size_t Window=16u*1024;
    struct Slot {
        std::string Path;
        int64_t Offset=0;
        size_t Length=0;
        uint64_t Used=0;
        std::array<uint8_t,Window> Bytes;
#if defined(__vita__)
        int Handle=-1;
        ~Slot(){Close();}
        void Close(){if(Handle>=0)sceIoClose(Handle);Handle=-1;}
        void Open(const std::string& path){Handle=sceIoOpen(path.c_str(),SCE_O_RDONLY,0);if(Handle<0)throw std::runtime_error("native SPR2 open failed");}
        size_t Read(int64_t off,uint8_t* data,size_t length){
            size_t done=0;
            while(done<length){const auto n=sceIoPread(Handle,data+done,length-done,off+done);if(n<=0)break;done+=size_t(n);}
            return done;
        }
#else
        std::ifstream Handle;
        void Close(){Handle.close();Handle.clear();}
        void Open(const std::string& path){Handle.open(path,std::ios::binary);if(!Handle)throw std::runtime_error("native SPR2 open failed");}
        size_t Read(int64_t off,uint8_t* data,size_t length){
            Handle.clear();if(!Handle.seekg(off))return 0;
            Handle.read(reinterpret_cast<char*>(data),length);return size_t(Handle.gcount());
        }
#endif
    };
    std::array<Slot,4> Slots;
    std::vector<uint8_t> LargePayload;
    uint64_t Use=0,Reads=0,ReadBytes=0,Hits=0;
    void TrimLargePayload() {
        // Keep common larger frames reusable without pinning unusually
        // large compressed data alongside its decoded GPU image.
        if (LargePayload.capacity()>256u*1024) std::vector<uint8_t>().swap(LargePayload);
    }
    // The decoder consumes this view before the next reader operation.
    // A window hit no longer allocates or copies the compressed sprite.
    PayloadView ReadAsset(const Asset& source){
        auto slot=std::find_if(Slots.begin(),Slots.end(),[&](const Slot& x){return x.Path==source.Path;});
        if(slot==Slots.end()){
            slot=std::min_element(Slots.begin(),Slots.end(),[](const Slot& a,const Slot& b){return a.Used<b.Used;});
            slot->Close();slot->Path.clear();slot->Length=0;slot->Open(source.Path);slot->Path=source.Path;
        }
        slot->Used=++Use;
        if(source.Offset>=slot->Offset){
            const auto relative=uint64_t(source.Offset-slot->Offset);
            if(relative<=slot->Length && source.Length<=slot->Length-relative){
                ++Hits;return {slot->Bytes.data()+relative,source.Length};
            }
        }
        ++Reads;
        if(source.Length<=Window){
            slot->Offset=source.Offset;slot->Length=slot->Read(source.Offset,slot->Bytes.data(),Window);ReadBytes+=slot->Length;
            if(slot->Length<source.Length)throw std::runtime_error("native SPR2 read failed");
            return {slot->Bytes.data(),source.Length};
        }
        LargePayload.resize(source.Length);
        const auto got=slot->Read(source.Offset,LargePayload.data(),LargePayload.size());ReadBytes+=got;
        if(got!=LargePayload.size())throw std::runtime_error("native SPR2 read failed");
        return {LargePayload.data(),LargePayload.size()};
    }
};

RawSpriteComposer::RawSpriteComposer(bool stableImageEpoch,bool ownedObjectGroups)
    :_stableImageEpoch(stableImageEpoch),_ownedObjectGroups(ownedObjectGroups) {
    if (_ownedObjectGroups && !_stableImageEpoch)
        throw std::invalid_argument("owned sprite groups require stable image lifetime");
}
RawSpriteComposer::~RawSpriteComposer(){Reset();}

size_t RawSpriteComposer::KeyHash::operator()(const Key& k) const {
    return std::hash<const Asset*>{}(k.Source)^(size_t(unsigned(k.Tone+1))*0x9e3779b1u)^(k.Flags*0x85ebca6bu);
}

void RawSpriteComposer::Reset(bool preserveStorage) {
    if(_reader) {
        std::printf("[vita-native-sprite-stage] decoded=%llu reused=%llu reads=%llu raw_bytes=%llu window_hits=%llu resident_bytes=%zu\n",
            static_cast<unsigned long long>(_decoded),static_cast<unsigned long long>(_reused),
            static_cast<unsigned long long>(_reader->Reads),static_cast<unsigned long long>(_reader->ReadBytes),
            static_cast<unsigned long long>(_reader->Hits),_bytes);
        _reader.reset();
    }
    if (_groupsBuilt || _groupsReused)
        std::printf("[vita-native-owned-sprite-groups] built=%llu reused=%llu visible_image_bytes=%lu\n",
            static_cast<unsigned long long>(_groupsBuilt),static_cast<unsigned long long>(_groupsReused),
            static_cast<unsigned long>(_ownedImageBytes));
    if (_warmHits) std::printf("[vita-native-shared-payloads] hits=%llu\n",static_cast<unsigned long long>(_warmHits));
    _warmHits=0;_warmPayloads.reset();
    ClearOwnedGroups();
    _groupFrame=_groupsBuilt=_groupsReused=0;
    _headers.clear();_images.clear();_lastSource.reset();_lastFrame.reset();
    if (!preserveStorage) _frames.Reset();
    _bytes=0;_use=0;_decoded=0;_reused=0;++_generation;_sourceGeneration=0;
}

std::shared_ptr<const RawSpriteComposer::Image> RawSpriteComposer::Resolve(const Sprite& s,int width,int height) {
    const unsigned flags=unsigned(s.Flip)|(unsigned(s.Opaque)<<1)|(unsigned(s.Grayscale)<<2)|
        (unsigned(s.Rejected)<<3)|(unsigned(s.Fractional)<<4);
    const Key key{s.Asset.get(),s.Tone,flags};
    auto cached=_images.find(key);
    if(cached!=_images.end()) {
        cached->second.Use=++_use;++_reused;
        const auto& image=cached->second.Pixels;
        return s.Visible(image->width,image->height,width,height)?image:nullptr;
    }
    auto header=_headers.find(s.Asset.get());
    if(header!=_headers.end() && (!header->second.HasDepth || !s.Visible(header->second.Width,header->second.Height,width,height)))return {};
    if(header==_headers.end() && s.Asset->HasHeader &&
       ((s.Asset->KnownFlags&3)!=3 || !s.Visible(s.Asset->KnownWidth,s.Asset->KnownHeight,width,height)))return {};
    if(header==_headers.end() && !s.Asset->HasHeader && s.Asset->KnownWidth>0 && s.Asset->KnownHeight>0 &&
       !s.Visible(s.Asset->KnownWidth,s.Asset->KnownHeight,width,height))return {};
    PayloadView payload;
    if (_warmPayloads) if (const auto* entry=_warmPayloads->Find(s.Asset->Path,s.Asset->Offset,s.Asset->Length)) {
        payload={_warmPayloads->Bytes.data()+entry->Start+entry->PathSize,entry->PayloadSize};
        ++_warmHits;
    }
    struct ReleasePayload {
        Reader* Source=nullptr;
        ~ReleasePayload() { if (Source) Source->TrimLargePayload(); }
    } release;
    if (!payload.Data) {
        if (!_reader) _reader=std::make_unique<Reader>();
        release.Source=_reader.get();
        payload=_reader->ReadAsset(*s.Asset);
    }
    st::Reader reader(payload.Data,payload.Size);
    const int w=reader.u16(),h=reader.u16();const auto encodedFlags=reader.u32();
    if (w>2048 || h>2048 || size_t(w)*h>1024*1024)throw std::runtime_error("native SPR2 dimensions exceed budget");
    const bool depth=(encodedFlags&3)==3;
    if(header==_headers.end())_headers.emplace(s.Asset.get(),Header{s.Asset,w,h,depth});
    if(!depth || !s.Visible(w,h,width,height))return {};
    auto image=Decode(s,payload);
    if(!image)return {};
    ++_decoded;
    const auto bytes=Bytes(*image);
    while(_bytes+bytes>ImageBudget) {
        auto victim=_images.end();
        for(auto it=_images.begin();it!=_images.end();++it)
            if(it->second.Pixels.use_count()==1 && (victim==_images.end()||it->second.Use<victim->second.Use))victim=it;
        if(victim==_images.end())break;
        _bytes-=Bytes(*victim->second.Pixels);_images.erase(victim);
    }
    if(_bytes+bytes<=ImageBudget) {
        _images.emplace(key,Entry{s.Asset,image,++_use});_bytes+=bytes;
    }
    if(!_stableImageEpoch)++_generation;
    return image;
}

std::shared_ptr<const RawSpriteComposer::Frame> RawSpriteComposer::Compose(std::shared_ptr<const Frame> source) {
    if(!source || source->RawObjectSprites.empty()) {
        if (_ownedObjectGroups && _lastSource) Reset(true);
        return source;
    }
    if(source==_lastSource)return _lastFrame;
    if(source->ImageGeneration!=_sourceGeneration) {Reset(true);_sourceGeneration=source->ImageGeneration;}
    _warmPayloads=source->WarmSpritePayloads;
    if(source->RawObjectSprites.size()!=source->ObjectSprites.size())throw std::runtime_error("native raw sprite group mismatch");
    if (_ownedObjectGroups) return ComposeOwned(std::move(source));
    auto frame=_frames.Acquire(source.get());
    std::unordered_map<const Image*,uint32_t> indices;
    auto addImage=[&](const std::shared_ptr<const Image>& image) {
        auto [it,fresh]=indices.emplace(image.get(),uint32_t(frame->Images.size()));
        if(fresh)frame->Images.push_back(image);
        return it->second;
    };
    std::unordered_map<const PortableRawSpriteGroup*,std::shared_ptr<const PortableSpriteGroup>> previousGroups;
    if(_lastSource && _lastFrame && _lastSource->Width==source->Width &&
       _lastSource->Height==source->Height) {
        previousGroups.reserve(_lastSource->RawObjectSprites.size());
        for(size_t i=0;i<_lastSource->RawObjectSprites.size();++i)
            if(_lastSource->RawObjectSprites[i] && _lastFrame->ObjectSprites[i])
                previousGroups.emplace(_lastSource->RawObjectSprites[i].get(),_lastFrame->ObjectSprites[i]);
    }
    for(size_t i=0;i<source->RawObjectSprites.size();++i) {
        const auto& raw=source->RawObjectSprites[i];
        if(!raw)continue;
        const auto previous=previousGroups.find(raw.get());
        if(previous!=previousGroups.end()) {
            // The base retained this immutable group. Its geometry and image
            // owners are unchanged; only indices into this packet may differ.
            std::shared_ptr<PortableSpriteGroup> remapped;
            const auto& old=*previous->second;
            for(size_t j=0;j<old.size();++j) {
                const auto index=addImage(_lastFrame->Images.at(old[j].ImageIndex));
                if(index!=old[j].ImageIndex) {
                    if(!remapped)remapped=std::make_shared<PortableSpriteGroup>(old);
                    (*remapped)[j].ImageIndex=index;
                }
            }
            frame->ObjectSprites[i]=remapped?std::move(remapped):previous->second;
            continue;
        }
        auto group=std::make_shared<PortableSpriteGroup>();
        group->reserve(raw->size());
        raw->Visit([&](const PortableRawSprite& sprite) {
            const auto image=Resolve(sprite,source->Width,source->Height);
            if(!image)return;
            const auto index=addImage(image);
            group->push_back({index,sprite.X,sprite.Y(image->height),sprite.Object,sprite.BackDepth,
                sprite.Step,sprite.Tint,true,1});
        });
        frame->ObjectSprites[i]=std::move(group);
    }
    frame->RawObjectSprites.clear();
    frame->WarmSpritePayloads.reset();
    frame->ImageGeneration=_generation;
    _frames.Prime(*frame);
    _lastSource=std::move(source);_lastFrame=frame;
    return frame;
}

void RawSpriteComposer::ReleaseOwnedGroup(const OwnedGroup& group) {
    for (const auto& item:group) {
        auto found=_ownedImageRefs.find(item.Image.get());
        if (--found->second==0) {
            _ownedImageBytes-=Bytes(*item.Image);
            _ownedImageRefs.erase(found);
        }
    }
}

void RawSpriteComposer::ClearOwnedGroups() {
    _ownedGroups.clear();
    _ownedImageRefs.clear();
    _ownedImageBytes=0;
}

std::shared_ptr<const RawSpriteComposer::Frame> RawSpriteComposer::ComposeOwned(std::shared_ptr<const Frame> source) {
    // Visibility depends on the viewport as well as the immutable placement.
    if (_lastSource && (_lastSource->Width!=source->Width || _lastSource->Height!=source->Height))
        ClearOwnedGroups();
    const auto serial=++_groupFrame;
    auto frame=_frames.Acquire(source.get());
    frame->OwnedObjectSprites.resize(source->RawObjectSprites.size());
    // Identify retained groups before resolving any new images. Stale
    // entries release CPU resources before the image cache chooses victims.
    for (const auto& raw:source->RawObjectSprites) if (raw) {
        const auto old=_ownedGroups.find(raw.get());
        if (old!=_ownedGroups.end()) old->second.LastUsed=serial;
    }
    for (auto old=_ownedGroups.begin();old!=_ownedGroups.end();) {
        if (old->second.LastUsed==serial) {++old;continue;}
        ReleaseOwnedGroup(*old->second.Group);
        old=_ownedGroups.erase(old);
    }
    _lastFrame.reset();
    try {
        for (size_t i=0;i<source->RawObjectSprites.size();++i) {
            const auto& raw=source->RawObjectSprites[i];
            if (!raw) continue;
            const auto old=_ownedGroups.find(raw.get());
            if (old!=_ownedGroups.end()) {
                frame->OwnedObjectSprites[i]=old->second.Group;
                ++_groupsReused;
                continue;
            }
            auto group=std::make_shared<OwnedGroup>();
            group->reserve(raw->size());
            raw->Visit([&](const PortableRawSprite& sprite) {
                const auto image=Resolve(sprite,source->Width,source->Height);
                if (!image) return;
                PortableSceneSprite placement{0,sprite.X,sprite.Y(image->height),sprite.Object,
                    sprite.BackDepth,sprite.Step,sprite.Tint,true,1};
                group->push_back({placement,image});
            });
            for (const auto& item:*group) {
                auto [ref,fresh]=_ownedImageRefs.try_emplace(item.Image.get(),0);
                if (fresh) _ownedImageBytes+=Bytes(*item.Image);
                ++ref->second;
            }
            _ownedGroups.emplace(raw.get(),OwnedEntry{raw,group,serial});
            frame->OwnedObjectSprites[i]=std::move(group);
            ++_groupsBuilt;
        }
    } catch (...) {
        ClearOwnedGroups();
        _lastSource.reset();
        throw;
    }
    frame->RawObjectSprites.clear();
    frame->WarmSpritePayloads.reset();
    frame->OwnedObjectImageBytes=_ownedImageBytes;
    frame->ImageGeneration=_generation;
    _frames.Prime(*frame);
    _lastSource=std::move(source);
    _lastFrame=frame;
    return frame;
}
}
