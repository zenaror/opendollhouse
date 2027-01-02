/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaRawSpriteComposer.h"
#include <chrono>
#include "common/VitaSpritePayloadCache.h"
#include "common/TS1/TS1VisualLighting.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/SPR2.h"
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <fstream>
#include <new>
#include <string_view>
#include <stdexcept>
#include <type_traits>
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

// Keep the first demand windows of installed archives for the lifetime
// of one sealed lot. Later animations cannot evict the arrival view.
// No open handles, decoded pixels, placements or mutable IFFs are retained.
struct RawSpriteComposer::ArchiveWindows {
    static constexpr size_t Window=16u*1024;
    struct Range {
        char Path[256];
        int64_t Offset;
        size_t Length;
        uint8_t Bytes[Window];
    };
    std::array<Range,8> Ranges;
    size_t Count=0;

    static bool Eligible(const Asset& asset) {
        const std::string_view path(asset.Path);
        return asset.Offset>=0 && asset.Length && asset.Length<=Window &&
            path.size()<sizeof(Range::Path) && path.size()>=4 &&
            path.substr(path.size()-4)==".far" && path.find('\0')==path.npos;
    }
    PayloadView Find(const Asset& asset) const {
        for (size_t i=0;i<Count;++i) {
            const auto& r=Ranges[i];
            if (asset.Offset<r.Offset) continue;
            const auto delta=uint64_t(asset.Offset-r.Offset);
            if (delta<=r.Length && asset.Length<=r.Length-delta && asset.Path==r.Path)
                return {r.Bytes+delta,asset.Length};
        }
        return {};
    }
    void Remember(const Asset& asset,const uint8_t* bytes,size_t length) {
        if (Count==Ranges.size()) return;
        auto& r=Ranges[Count++];
        std::memcpy(r.Path,asset.Path.c_str(),asset.Path.size()+1);
        r.Offset=asset.Offset;
        r.Length=length;
        std::memcpy(r.Bytes,bytes,length);
    }
};

size_t RawSpriteComposer::DecodedBudget() const {
    const size_t extra=_warmPayloads && _warmPayloads->Bytes.size()>FSO::Files::VitaSpritePayloadCache::DefaultBytes ?
        _warmPayloads->Bytes.size()-FSO::Files::VitaSpritePayloadCache::DefaultBytes : 0;
    const size_t reserve=KeepArchiveWindows && _reuseZoomPixels && _warmPayloads ? sizeof(ArchiveWindows) : 0;
    return ImageBudget-std::min(ImageBudget,extra+reserve);
}

struct RawSpriteComposer::Reader {
    // Sprite requests across IFFs are scattered. Small windows retain
    // neighbouring frames without reading 64 KiB for every cold asset.
    static constexpr size_t Window=ArchiveWindows::Window;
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
    PayloadView ReadAsset(const Asset& source,ArchiveWindows* archive){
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
            if (archive) archive->Remember(source,slot->Bytes.data(),slot->Length);
            return {slot->Bytes.data(),source.Length};
        }
        LargePayload.resize(source.Length);
        const auto got=slot->Read(source.Offset,LargePayload.data(),LargePayload.size());ReadBytes+=got;
        if(got!=LargePayload.size())throw std::runtime_error("native SPR2 read failed");
        return {LargePayload.data(),LargePayload.size()};
    }
};

RawSpriteComposer::RawSpriteComposer(bool stableImageEpoch,bool ownedObjectGroups,bool reuseZoomPixels)
    :_stableImageEpoch(stableImageEpoch),_ownedObjectGroups(ownedObjectGroups) {
    _reuseZoomPixels=reuseZoomPixels;
    if (_ownedObjectGroups && !_stableImageEpoch)
        throw std::invalid_argument("owned sprite groups require stable image lifetime");
}
RawSpriteComposer::~RawSpriteComposer(){Reset();}

bool RawSpriteComposer::Key::Matches(const Key& rhs,PalettePairs& pairs) const {
    if (Tone!=rhs.Tone || Flags!=rhs.Flags || Slot!=rhs.Slot || PaletteID!=rhs.PaletteID) return false;
    if (Source==rhs.Source) return true;
    if (!Slot || Source->Version!=rhs.Source->Version ||
        Source->DefaultPalette!=rhs.Source->DefaultPalette) return false;
    // Distinct descriptors may use the same encoded bytes but a different
    // palette. Compare all channels before allowing an image across zooms.
    const auto& a=Source->Palettes;
    const auto& b=rhs.Source->Palettes;
    if (a==b) return true;
    if (!a || !b) return false;
    // Many sprites in one IFF share these immutable tables. A hit is
    // valid only after a complete comparison in this composition.
    for (size_t i=0;i<pairs.Count;++i) {
        if (pairs.IDs[i]!=PaletteID) continue;
        const auto& [left,right]=pairs.Equal[i];
        if ((a==left && b==right) || (a==right && b==left)) return true;
    }
    const auto remember=[&]() {
        if (pairs.Count<pairs.Equal.size()) {
            pairs.IDs[pairs.Count]=PaletteID;
            pairs.Equal[pairs.Count++]={a,b};
        }
        return true;
    };
    if (PaletteID>=0) {
        // An immutable SPR2 slot decodes through exactly one PALT. Compare
        // all channels there, including transparent entries. Never promote
        // this result to an equality proof for the entire IFF.
        const auto selected=[this](const auto& p) {return p.ID==PaletteID;};
        const auto x=std::find_if(a->begin(),a->end(),selected);
        const auto y=std::find_if(b->begin(),b->end(),selected);
        if (x==a->end() || y==b->end()) return x==a->end() && y==b->end();
        if (std::memcmp(x->Colors.data(),y->Colors.data(),x->Colors.size()*sizeof(st::Color))) return false;
        return remember();
    }
    if (a->size()!=b->size()) return false;
    static_assert(sizeof(st::Color)==4 && std::has_unique_object_representations_v<st::Color>);
    for (size_t i=0;i<a->size();++i) {
        const auto& x=(*a)[i];
        const auto& y=(*b)[i];
        if (x.ID!=y.ID || std::memcmp(x.Colors.data(),y.Colors.data(),x.Colors.size()*sizeof(st::Color))) return false;
    }
    return remember();
}

size_t RawSpriteComposer::KeyHash::operator()(const Key& k) const {
    return std::hash<const void*>{}(k.Slot?k.Slot:k.Source)^(size_t(unsigned(k.Tone+1))*0x9e3779b1u)^(k.Flags*0x85ebca6bu);
}

void RawSpriteComposer::Reset(bool preserveStorage) {
    ResetGeneration(preserveStorage,false);
}

void RawSpriteComposer::ResetGeneration(bool preserveStorage,bool keepSealed) {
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
    _warmHits=0;
    ClearOwnedGroups();
    _groupFrame=_groupsBuilt=_groupsReused=0;
    _headers.clear();_lastSource.reset();_lastFrame.reset();
    if (keepSealed) {
        // Preserve only immutable pixel data. Placements, depth order and
        // groups always follow the new frame. Keep the same LRU budget.
        for (auto it=_images.begin();it!=_images.end();) {
            if (it->first.Slot) {++it;continue;}
            _bytes-=Bytes(*it->second.Pixels);
            it=_images.erase(it);
        }
    } else {
        _archive.reset();
        _images.clear();_warmPayloads.reset();_bytes=0;_use=0;
    }
    if (!preserveStorage) _frames.Reset();
    _decoded=0;_reused=0;++_generation;_sourceGeneration=0;
}

std::shared_ptr<const RawSpriteComposer::Image> RawSpriteComposer::Resolve(const Sprite& s,int width,int height) {
    const unsigned flags=unsigned(s.Flip)|(unsigned(s.Opaque)<<1)|(unsigned(s.Grayscale)<<2)|
        (unsigned(s.Rejected)<<3)|(unsigned(s.Fractional)<<4);
    const auto* slot=_reuseZoomPixels && _warmPayloads
        ? _warmPayloads->Find(s.Asset->Path,s.Asset->Offset,s.Asset->Length) : nullptr;
    Key key{s.Asset.get(),s.Tone,flags,slot};
    if (CompareFramePalette && slot && slot->PayloadSize>=16) {
        // Same selection as SPR2Frame::ReadDeferred. Nonresident sprites
        // retain descriptor identity and never consult the filesystem here.
        const auto* bytes=_warmPayloads->Bytes.data()+slot->Start+slot->PathSize;
        const uint16_t id=uint16_t(bytes[8]) | (uint16_t(bytes[9])<<8);
        key.PaletteID=(s.Asset->Version==1000 || id==0 || id==0xa3a3)
            ? uint16_t(s.Asset->DefaultPalette) : id;
    }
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
    if (_warmPayloads) if (const auto* entry=_reuseZoomPixels?slot:_warmPayloads->Find(s.Asset->Path,s.Asset->Offset,s.Asset->Length)) {
        payload={_warmPayloads->Bytes.data()+entry->Start+entry->PathSize,entry->PayloadSize};
        ++_warmHits;
    }
    ArchiveWindows* archive=nullptr;
    if (!payload.Data && KeepArchiveWindows && _reuseZoomPixels && _warmPayloads &&
        ArchiveWindows::Eligible(*s.Asset)) {
        if (!_archive) _archive.reset(new (std::nothrow) ArchiveWindows);
        archive=_archive.get();
        if (archive) payload=archive->Find(*s.Asset);
    }
    struct ReleasePayload {
        Reader* Source=nullptr;
        ~ReleasePayload() { if (Source) Source->TrimLargePayload(); }
    } release;
    if (!payload.Data) {
        if (!_reader) _reader=std::make_unique<Reader>();
        release.Source=_reader.get();
        payload=_reader->ReadAsset(*s.Asset,archive);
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
    const size_t budget=DecodedBudget();
    while(_bytes+bytes>budget) {
        auto victim=_images.end();
        for(auto it=_images.begin();it!=_images.end();++it)
            if(it->second.Pixels.use_count()==1 && (victim==_images.end()||it->second.Use<victim->second.Use))victim=it;
        if(victim==_images.end())break;
        _bytes-=Bytes(*victim->second.Pixels);_images.erase(victim);
    }
    if(_bytes+bytes<=budget) {
        _images.emplace(key,Entry{s.Asset,image,++_use});_bytes+=bytes;
    }
    if(!_stableImageEpoch)++_generation;
    return image;
}

std::shared_ptr<const RawSpriteComposer::Frame> RawSpriteComposer::Compose(std::shared_ptr<const Frame> source,WarmImages* warm) {
    if(!source || source->RawObjectSprites.empty()) {
        if (_ownedObjectGroups && _lastSource) Reset(true);
        return source;
    }
    if(source==_lastSource)return _lastFrame;
    // Pin both owners through eviction and release on every exit,
    // including exceptions. The comparison table is local to this worker.
    struct ClearPairs {
        PalettePairs& Pairs;
        ~ClearPairs() { while (Pairs.Count) Pairs.Equal[--Pairs.Count]={}; }
    } clearPairs{_pairs};
    if (source->ImageGeneration!=_sourceGeneration ||
        (_reuseZoomPixels && _warmPayloads!=source->WarmSpritePayloads)) {
        ResetGeneration(true,_reuseZoomPixels && _warmPayloads && _warmPayloads==source->WarmSpritePayloads);
        _sourceGeneration=source->ImageGeneration;
    }
    _warmPayloads=source->WarmSpritePayloads;
    if(source->RawObjectSprites.size()!=source->ObjectSprites.size())throw std::runtime_error("native raw sprite group mismatch");
    if (_ownedObjectGroups) {
        auto hints=source->WarmZoomSprites;
        auto result=ComposeOwned(std::move(source));
        if (!_reuseZoomPixels || !_warmPayloads || !hints) return result;
        // Current view first. Warm only sealed data, never evict a demand
        // image or exceed the ordinary LRU limit to serve a prediction.
        const auto start=std::chrono::steady_clock::now();
        const size_t limit=std::min(DecodedBudget(),_bytes+4u*1024u*1024u);
        for (auto hint:*hints) {
            if (_bytes>=limit || std::chrono::steady_clock::now()-start>std::chrono::milliseconds(900)) break;
            if (!hint.Asset || !hint.Asset->Palettes) continue;
            const auto& a=*hint.Asset;
            const auto* slot=_warmPayloads->Find(a.Path,a.Offset,a.Length);
            if (!slot || slot->PayloadSize<16) continue;
            const auto* data=_warmPayloads->Bytes.data()+slot->Start+slot->PathSize;
            st::Reader header(data,slot->PayloadSize);
            const int w=header.u16(),h=header.u16();
            if (!w || !h || w>2048 || h>2048 || (header.u32()&3)!=3 || size_t(w)*h>(limit-_bytes)/5) continue;
            hint.BaseLine=float(h);
            try {
                auto image=Resolve(hint,w,h);
                // Keep the decoded cache in charge of eviction. The optional
                // loading handoff must never pin speculative images in RAM.
                if (warm && image && warm->size()<512) warm->emplace_back(image);
            }
            catch (const std::exception&) { break; }
        }
        return result;
    }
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
    if (!_reuseZoomPixels) frame->WarmSpritePayloads.reset();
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
    if (!_reuseZoomPixels) frame->WarmSpritePayloads.reset();
    frame->WarmZoomSprites.reset();
    frame->OwnedObjectImageBytes=_ownedImageBytes;
    frame->ImageGeneration=_generation;
    _frames.Prime(*frame);
    _lastSource=std::move(source);
    _lastFrame=frame;
    return frame;
}
}
