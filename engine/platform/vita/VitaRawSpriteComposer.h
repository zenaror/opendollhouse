/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "world/PortableScene.h"
#include <array>
#include <unordered_map>

namespace odh::vita {

// The Vita scene worker owns the deferred I/O, decoder and converted image
// cache. No mutable IFF, World, or VM pointer crosses this boundary.
class RawSpriteComposer {
public:
    // Set before starting workers. Only sealed SPR2 slots qualify.
    static inline bool CompareFramePalette=false;
    static inline bool KeepArchiveWindows=false;
    using Frame=FSO::LotView::PortableSceneFrame;
    using WarmImages=std::vector<std::weak_ptr<const FSO::LotView::PortableSceneImage>>;
    explicit RawSpriteComposer(bool stableImageEpoch=false,bool ownedObjectGroups=false,bool reuseZoomPixels=false);
    ~RawSpriteComposer();
    std::shared_ptr<const Frame> Compose(std::shared_ptr<const Frame> source,WarmImages* warm=nullptr);
    void Reset(bool preserveStorage=false);
private:
    using Asset=FSO::LotView::PortableRawSpriteAsset;
    using Sprite=FSO::LotView::PortableRawSprite;
    using Image=FSO::LotView::PortableSceneImage;
    using RawGroup=FSO::LotView::PortableRawSpriteGroup;
    using OwnedGroup=FSO::LotView::PortableOwnedSpriteGroup;
    struct Header {
        std::shared_ptr<const Asset> Owner;
        int Width=0,Height=0;
        bool HasDepth=false;
    };
    using Palette = decltype(Asset::Palettes);
    struct PalettePairs {
        std::array<std::pair<Palette,Palette>,64> Equal{};
        std::array<int,64> IDs{};
        size_t Count=0;
    };
    struct Key {
        const Asset* Source=nullptr;
        int Tone=-1;
        unsigned Flags=0;
        // A slot belongs to one sealed lot cache. A null slot uses the
        // original single-generation identity, including all cache misses.
        const void* Slot=nullptr;
        int PaletteID=-1;
        bool Matches(const Key& rhs, PalettePairs& pairs) const;
    };
    struct KeyHash {
        size_t operator()(const Key& key) const;
    };
    struct Entry {
        std::shared_ptr<const Asset> Owner;
        std::shared_ptr<const Image> Pixels;
        uint64_t Use=0;
    };
    struct ArchiveWindows;
    std::unique_ptr<ArchiveWindows> _archive;
    size_t DecodedBudget() const;
    struct Reader;
    std::unique_ptr<Reader> _reader;
    std::shared_ptr<const FSO::Files::VitaSpritePayloadCache> _warmPayloads;
    uint64_t _warmHits=0;
    std::unordered_map<const Asset*,Header> _headers;
    struct SameImage {
        PalettePairs* Pairs;
        bool operator()(const Key& a,const Key& b) const { return a.Matches(b,*Pairs); }
    };
    PalettePairs _pairs;
    std::unordered_map<Key,Entry,KeyHash,SameImage> _images{0,KeyHash{},SameImage{&_pairs}};
    bool _reuseZoomPixels=false;
    void ResetGeneration(bool preserveStorage,bool keepSealed);
    bool _stableImageEpoch=false;
    bool _ownedObjectGroups=false;
    struct OwnedEntry {
        std::shared_ptr<const RawGroup> Source;
        std::shared_ptr<const OwnedGroup> Group;
        uint64_t LastUsed=0;
    };
    std::unordered_map<const RawGroup*,OwnedEntry> _ownedGroups;
    std::unordered_map<const Image*,size_t> _ownedImageRefs;
    size_t _ownedImageBytes=0;
    uint64_t _groupFrame=0,_groupsBuilt=0,_groupsReused=0;
    size_t _bytes=0;
    uint64_t _decoded=0,_reused=0;
    uint64_t _use=0,_generation=1,_sourceGeneration=0;
    FSO::LotView::PortableSceneFramePool _frames;
    std::shared_ptr<const Frame> _lastSource,_lastFrame;
    std::shared_ptr<const Image> Resolve(const Sprite& sprite,int width,int height);
    std::shared_ptr<const Frame> ComposeOwned(std::shared_ptr<const Frame> source);
    void ReleaseOwnedGroup(const OwnedGroup& group);
    void ClearOwnedGroups();
};
}
