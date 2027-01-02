/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "core/math.h"
#if defined(ODH_VITA_TERRAIN_STRIPS)
#include "world/PortableZoomImages.h"
#endif
#include <array>
#include <cstdint>
#include <string>
#include <map>
#include <memory>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace FSO::Vitaboy { class Texture; }
namespace FSO::Files { struct VitaSpritePayloadCache; }
namespace FSO::Files::Formats::IFF { class IffFile; namespace Chunks { class SPR2; class SPR2Frame; } }
namespace FSO::Common::TS1 { struct VisualLighting; }
namespace FSO::LotView {
class Framebuffer;
namespace Utils { class _2DSprite; class WorldCamera; class _2DWorldBatch; struct Texture2D; }

#if defined(ODH_VITA_TERRAIN_STRIPS)
struct PortableTerrainDelta;
#endif

// Render-only packet built from the ODH world and avatar components. Neither
// the platform nor a rendering worker needs access to Blueprint or the VM.
struct PortableSceneImage {
    int width = 0, height = 0;
    std::vector<uint32_t> rgba;
    std::vector<uint8_t> depth;
    bool from_palette = false;
    mutable float mean_z = -1.f;
#if defined(ODH_VITA_TERRAIN_STRIPS)
    std::shared_ptr<const PortableTerrainDelta> TerrainDelta;
#endif
    bool has_pixels() const { return width > 0 && height > 0 && rgba.size() == size_t(width) * height; }
};

struct PortableSceneSprite {
    uint32_t ImageIndex = 0;
    int32_t X = 0, Y = 0, Object = 0;
    float BackDepth = 0, Step = 0;
    uint32_t Tint = 0xffffffffu;
    bool HasDepth = false;
    uint8_t OrderMode = 0;
    float DepthPerRow = 0;
};

using PortableSpriteGroup = std::vector<PortableSceneSprite>;

// The native scene stage can keep converted object sprites as independent
// immutable groups. Each sprite owns its image directly, so changing the
// preceding objects never requires reindexing this group's commands.
struct PortableOwnedSprite {
    PortableSceneSprite Sprite;
    std::shared_ptr<const PortableSceneImage> Image;
};
using PortableOwnedSpriteGroup = std::vector<PortableOwnedSprite>;

// Immutable source and placement for a deferred SPR2 frame. Render workers
// own raw reads, decoding and color/depth conversion, without a live IFF.
struct PortableSpritePalette {
    uint16_t ID=0;
    std::array<st::Color,256> Colors{};
};
struct PortableRawSpriteAsset {
    std::string Path;
    int64_t Offset=0;
    uint32_t Length=0,Version=0,DefaultPalette=0;
    int32_t KnownWidth=0,KnownHeight=0;
    uint32_t KnownFlags=0;
    bool HasHeader=false;
    std::shared_ptr<const std::vector<PortableSpritePalette>> Palettes;
};
struct PortableRawSprite {
    std::shared_ptr<const PortableRawSpriteAsset> Asset;
    int32_t X=0,Object=0,ScrollY=0;
    float BaseLine=0,SpriteOffsetY=0,ProjectionY=0,PixelOffsetY=0;
    float BackDepth=0,Step=0;
    int Tone=-1;
    uint32_t Tint=0xffffffffu;
    bool Flip=false,Opaque=false,Grayscale=false,Rejected=false,Fractional=false;
    int Y(int height) const {
        const auto relative=int32_t(BaseLine-height+SpriteOffsetY+ProjectionY);
        return int32_t(relative+PixelOffsetY)-ScrollY;
    }
    bool Visible(int width,int height,int viewportWidth,int viewportHeight) const {
        const auto y=Y(height);
        return width>0 && height>0 && X<viewportWidth && y<viewportHeight &&
            int64_t(X)+width>0 && int64_t(y)+height>0;
    }
};
// A shared appearance holds graphics-relative geometry and asset identities.
// The game owner publishes the instance's placement and lighting; the native
// scene worker resolves its active layers and final depth from those values.
struct PortableRawAppearanceSprite {
    PortableRawSprite Sprite;
    st::Vector3 DepthPosition;
    int DynamicBit=-1;
    bool Luminous=false;
};
using PortableRawAppearance=std::vector<PortableRawAppearanceSprite>;
struct PortableRawSpriteStyle {
    int Tone=-1;
    uint32_t Tint=0xffffffffu;
    bool Rejected=false,Opaque=false,Grayscale=false,Fractional=false;
    void Apply(PortableRawSprite& sprite) const {
        sprite.Tone=Tone;sprite.Tint=Tint;sprite.Rejected=Rejected;
        sprite.Opaque=Opaque;sprite.Grayscale=Grayscale;sprite.Fractional=Fractional;
    }
};
struct PortableRawObjectInstance {
    std::shared_ptr<const PortableRawAppearance> Appearance;
    uint64_t Flags=0,Flags2=0;
    st::Vector2 Pixels,Scroll;
    st::Vector3 World,Back,Front,Basis;
    int32_t Object=0;
    std::array<PortableRawSpriteStyle,2> Styles;
    bool Active(const PortableRawAppearanceSprite& item) const {
        if (item.DynamicBit<0) return true;
        const auto mask=item.DynamicBit<64?Flags:Flags2;
        return (mask&(uint64_t(1)<<(item.DynamicBit&63)))!=0;
    }
    PortableRawSprite Place(const PortableRawAppearanceSprite& item,bool depth=true) const {
        auto sprite=item.Sprite;
        Styles[item.Luminous?1:0].Apply(sprite);
        sprite.X=int32_t(sprite.X+Pixels.X)-int(Scroll.X);
        sprite.PixelOffsetY=Pixels.Y;sprite.ScrollY=int(Scroll.Y);sprite.Object=Object;
        if (depth) {
            const auto back=item.DepthPosition+World+Back;
            const auto front=back+Front;
            const auto project=[&](const st::Vector3& p){return -(p.X*Basis.X+p.Y*Basis.Y+p.Z*Basis.Z);};
            sprite.BackDepth=project(back);
            sprite.Step=(project(front)-sprite.BackDepth)/(255.f*.4f);
        }
        return sprite;
    }
};
struct PortableRawSpriteGroup {
    std::vector<PortableRawSprite> Sprites;
    PortableRawObjectInstance Instance;
    // Existing raw captures and tests keep the expanded representation.
    void push_back(const PortableRawSprite& sprite) { Sprites.push_back(sprite); }
    size_t size() const { return Instance.Appearance?Instance.Appearance->size():Sprites.size(); }
    template<class Visitor> void Visit(Visitor&& visitor,bool depth=true) const {
        if (Instance.Appearance) {
            for (const auto& item:*Instance.Appearance)
                if (Instance.Active(item) && item.Sprite.Asset) visitor(Instance.Place(item,depth));
        } else for (const auto& sprite:Sprites) visitor(sprite);
    }
};

struct PortableSceneTriangle {
    uint32_t ImageIndex = 0;
    int32_t Object = 0;
    float X[3]{}, Y[3]{}, Z[3]{}, U[3]{}, V[3]{};
    uint32_t Tint[3]{};
};

// Native platforms may publish immutable per-person meshes instead of
// flattening the same cached pose into every produced scene.
struct PortableAvatarMesh {
    int32_t Object=0;
    std::vector<std::shared_ptr<const PortableSceneImage>> Images;
    std::vector<PortableSceneTriangle> Triangles; // indices are local to Images
};
struct PortableAvatarReadModel;
struct PortableCensorRegion {
    int32_t Object=0;
    int X=0,Y=0,Width=0,Height=0,Block=2;
};
struct PortableSceneCamera {
    float X=0, Y=0;
    int Rotation=-1, Zoom=-1;
};
#if defined(ODH_VITA_TERRAIN_STRIPS)
struct PortableTerrainScroll {
    std::weak_ptr<const PortableSceneImage> Base;
    st::Point Shift{};
    std::vector<st::Rectangle> Repaired;
};
#endif
struct PortableSceneFrame {
#if defined(ODH_VITA_TERRAIN_STRIPS)
    PortableTerrainScroll TerrainScroll;
#endif
    int Width = 0, Height = 0;
#if defined(__vita__)
    PortableSceneCamera Camera;
#endif
    uint64_t ImageGeneration = 0;
    uint64_t TerrainGeneration = 0;
    std::shared_ptr<const PortableSceneImage> Terrain;
    std::vector<std::shared_ptr<const PortableSceneImage>> Images;
    std::vector<PortableSceneSprite> Sprites;
    std::shared_ptr<const PortableSpriteGroup> ArchitectureSprites;
    std::vector<std::shared_ptr<const PortableSpriteGroup>> ObjectSprites;
    std::vector<std::shared_ptr<const PortableRawSpriteGroup>> RawObjectSprites;
    std::shared_ptr<const FSO::Files::VitaSpritePayloadCache> WarmSpritePayloads;
    // Optional immutable hints only on the loading packet. Never drawn.
    std::shared_ptr<const std::vector<PortableRawSprite>> WarmZoomSprites;
    // Aligned with ObjectSprites when present; an entry uses either the
    // ordinary image table or a locally owned group, never both.
    std::vector<std::shared_ptr<const PortableOwnedSpriteGroup>> OwnedObjectSprites;
    size_t OwnedObjectImageBytes=0;
    std::vector<PortableSceneTriangle> Triangles;
    std::vector<PortableCensorRegion> Censors;
    std::vector<std::shared_ptr<const PortableAvatarMesh>> AvatarMeshes;
    std::shared_ptr<const PortableAvatarReadModel> AvatarReadModel;
    uint32_t AvatarPosesBuilt=0, AvatarPosesReused=0, AvatarPosesDeferred=0;
};

// A producer can retain the storage of retired immutable publications.
// Each publication gets its own shared_ptr lifetime: a weak reference to an
// old packet must never start referring to a newer one at the same address.
class PortableSceneFramePool {
public:
    static inline bool Enabled=false;
    std::shared_ptr<PortableSceneFrame> Acquire(const PortableSceneFrame* source=nullptr);
    void Prime(const PortableSceneFrame& sample);
    void Reset() { _State.reset(); }
private:
    struct State;
    std::shared_ptr<State> _State;
};

class WorldState;
namespace Model { class Blueprint; }
class PortableSceneCollector {
public:
    // Opt-in host policy, set at startup before any native scene producer.
    static inline bool PrecomputeTexelAxes=false;
    static inline bool ShadeIndexedSurfaces=false;
    static inline bool PatchObjectSlots=false;
#if defined(ODH_VITA_TERRAIN_STRIPS)
    static inline bool ReuseMediumImages=false;
#endif
    void EnableSpriteGroups(bool enabled);
    void EnableRawObjects(bool enabled,bool instances=false);
    void SetWarmSpritePayloads(std::shared_ptr<const FSO::Files::VitaSpritePayloadCache> payloads,
        std::shared_ptr<const std::vector<PortableRawSprite>> loadingSprites = {}) {
        _WarmSpritePayloads=std::move(payloads);
        // The final loading frame is also the first interactive publication.
        // Replace the immutable snapshot once, before either consumer sees it.
        // Updating only future Begin() calls would undo the warm-up on entry.
        if (_Latest && _WarmSpritePayloads && loadingSprites) {
            try {
                auto entry=std::make_shared<PortableSceneFrame>(*_Latest);
                entry->WarmSpritePayloads=_WarmSpritePayloads;
                entry->WarmZoomSprites=std::move(loadingSprites);
                _Latest=std::move(entry);
            } catch (const std::bad_alloc&) {
                // Keep the original playable scene. Future frames still have the bank.
            }
        }
    }
    void Begin(int width, int height);
#if defined(__vita__)
    // The private cadence ledger reads the camera from the presented packet.
    static inline bool RecordCamera=false;
    void SetCamera(PortableSceneCamera camera) { _Building->Camera=camera; }
#endif
#if defined(ODH_VITA_TERRAIN_STRIPS)
    static inline bool UseTerrainStrips = false;
    static inline bool UseEditGround = false;
    static inline bool PrepareZoomGround = false;
    void WarmZoomGround(WorldState&, Model::Blueprint&, uint32_t clear);
    void DropZoomGround() { _ZoomGround = {}; }
    bool RestoreZoomGround(WorldState&, uint32_t clear, st::Point& shift);
    bool ReuseEditingGround(bool gridOnly, bool editing);
    static inline bool UseRollingTerrain = false;
    static inline bool UseRetainedCameraPan = false;
#endif
    void SetTerrain(const Framebuffer& buffer
#if defined(ODH_VITA_TERRAIN_STRIPS)
        , st::Point shift={},std::vector<st::Rectangle> repaired={}
#endif
    );
    void SubmitShadow(PortableSceneSprite sprite, int width, int height,
                      uint8_t pattern, int brightness, const std::vector<uint8_t>& mask);
    void Submit(const Utils::_2DSprite& sprite, const Utils::WorldCamera& camera,
                st::Vector2 scroll, Utils::_2DWorldBatch& batch);
    void SubmitTriangle(const Vitaboy::Texture& texture, PortableSceneTriangle triangle);
    void SetAvatarReadModel(std::shared_ptr<const PortableAvatarReadModel> snapshot);
    void SubmitCensor(const PortableCensorRegion& region) { if (_Building) _Building->Censors.push_back(region); }
    size_t TriangleCount() const { return _Building ? _Building->Triangles.size() : 0; }
    enum class AvatarPose { Build, Reuse, Defer };
    AvatarPose PlanAvatar(int32_t identity, uint64_t context, uint64_t pose,
                          st::Vector3 position, bool priority, bool countBuild);
    size_t AppendAvatar(int32_t identity, AvatarPose decision);
    bool ReuseAvatar(int32_t identity, uint64_t context, uint64_t pose, st::Vector3 position,
                     bool priority, size_t& triangles);
    void SaveAvatar(int32_t identity, uint64_t context, uint64_t pose, st::Vector3 position,
                    bool priority, size_t first, bool counted = false);
    bool AppendArchitecture();
    void InvalidateArchitecture() { _Architecture.reset(); }
    void SaveArchitecture();
    size_t SpriteCount() const { return _Building ? _Building->Sprites.size() : 0; }
    bool AppendObject(uintptr_t identity);
    void SaveObject(uintptr_t identity, size_t first);
    void SaveRawObject(uintptr_t identity,PortableRawSpriteGroup group);
    using RawAppearanceKey=std::tuple<const void*,uint32_t,uint32_t,uint16_t,uint16_t,float,float,float,float,float>;
    std::shared_ptr<const PortableRawAppearance> FindRawAppearance(const RawAppearanceKey& key) const;
    void RememberRawAppearance(const RawAppearanceKey& key,std::shared_ptr<const PortableRawAppearance> value);
    std::shared_ptr<const PortableRawSpriteAsset> DescribeRawAsset(
        FSO::Files::Formats::IFF::Chunks::SPR2& sprite,const FSO::Files::Formats::IFF::Chunks::SPR2Frame& frame);
    void FinishObjectGroup(size_t first);
#if defined(ODH_VITA_TERRAIN_STRIPS)
    void InvalidateCommands(bool keepRawAppearances=false);
#else
    void InvalidateCommands();
#endif
    void Finish();
    void InvalidateImages();
    void Invalidate();
    bool Active() const { return _Active; }
    bool HasTerrain() const { return bool(_Terrain); }
    std::shared_ptr<const PortableSceneFrame> Latest() const { return _Latest; }

private:
    using SpriteKey = std::tuple<const Utils::Texture2D*,const Utils::Texture2D*,
        const Utils::Texture2D*,int,int,int,int,int,int,bool,bool,bool,int,bool,bool,bool,
        std::array<int,10>>;
    std::map<SpriteKey,uint32_t> _SpriteImages;
    std::map<std::tuple<int,uint8_t,int>,uint32_t> _ShadowImages;
    std::map<const Vitaboy::Texture*,uint32_t> _AvatarImages;
    std::vector<std::shared_ptr<const PortableSceneImage>> _Images;
    std::shared_ptr<const PortableSceneImage> _Terrain;
#if defined(ODH_VITA_TERRAIN_STRIPS)
    // One full, immutable image from this lot. Never retain a pan history.
    std::shared_ptr<const PortableSceneImage> _LiveGround;
    std::unique_ptr<PortableZoomImages<PortableSceneImage>> _MediumImages;
    bool _GroundHasGrid = false;
    struct GroundView {
        st::Vector2 center{};
        std::shared_ptr<const PortableSceneImage> image;
    };
    struct EntryGround {
        GroundView medium, near;
        int rotation=0, period=-1, detail=0;
        uint32_t clear=0;
        GroundView far{};
    } _ZoomGround;
    PortableTerrainScroll _TerrainScroll;
    std::shared_ptr<struct PortableTerrainRoll> _TerrainRoll;
#endif
    std::shared_ptr<const FSO::Files::VitaSpritePayloadCache> _WarmSpritePayloads;
    std::shared_ptr<const PortableSpriteGroup> _Architecture;
    struct Object {
        std::shared_ptr<const PortableSpriteGroup> Group;
        uint64_t LastUsed=0;
    };
    std::unordered_map<uintptr_t,Object> _Objects;
    struct RawObject {
        std::shared_ptr<const PortableRawSpriteGroup> Group;
        bool PotentiallyVisible=false;
        uint64_t LastUsed=0;
    };
    std::unordered_map<uintptr_t,RawObject> _RawObjects;
    std::map<RawAppearanceKey,std::shared_ptr<const PortableRawAppearance>> _RawAppearances;
    std::unordered_map<const FSO::Files::Formats::IFF::Chunks::SPR2Frame*,std::shared_ptr<const PortableRawSpriteAsset>> _RawAssets;
    std::unordered_map<const FSO::Files::Formats::IFF::IffFile*,std::shared_ptr<const std::vector<PortableSpritePalette>>> _RawPalettes;
    std::unordered_set<uintptr_t> _UsedObjects;
    struct AvatarMesh {
        uint64_t Context=0, Pose=0, LastFrame=0;
        uint64_t LastUsed=0;
        st::Vector3 Position;
        std::vector<PortableSceneTriangle> Triangles;
    };
    std::unordered_map<int32_t,AvatarMesh> _AvatarMeshes;
    std::unordered_set<int32_t> _UsedAvatars;
    uint64_t _SceneFrame=0;
    unsigned _OtherPoses=0;
    bool _SpriteGroups=false, _RawObjectsEnabled=false, _RawInstancesEnabled=false;
    PortableSceneFramePool _Frames;
    std::shared_ptr<PortableSceneFrame> _Building;
    std::shared_ptr<const PortableSceneFrame> _Latest;
    uint64_t _ImageGeneration = 1, _TerrainGeneration = 0;
    size_t _ImageBytes = 0;
    bool _Active = false, _ResetNextFrame = false;
    uint32_t AddImage(std::shared_ptr<const PortableSceneImage> image);
};
}
