/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "core/math.h"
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
namespace FSO::Files::Formats::IFF { class IffFile; namespace Chunks { class SPR2; class SPR2Frame; } }
namespace FSO::Common::TS1 { struct VisualLighting; }
namespace FSO::LotView {
class Framebuffer;
namespace Utils { class _2DSprite; class WorldCamera; struct Texture2D; }

// Render-only packet built from the ODH world and avatar components. Neither
// the platform nor a rendering worker needs access to Blueprint or the VM.
struct PortableSceneImage {
    int width = 0, height = 0;
    std::vector<uint32_t> rgba;
    std::vector<uint8_t> depth;
    bool from_palette = false;
    mutable float mean_z = -1.f;
    bool has_pixels() const { return width > 0 && height > 0 && rgba.size() == size_t(width) * height; }
};

struct PortableSceneSprite {
    uint32_t ImageIndex = 0;
    int32_t X = 0, Y = 0, Object = 0;
    float BackDepth = 0, Step = 0;
    uint32_t Tint = 0xffffffffu;
    bool HasDepth = false;
    uint8_t OrderMode = 0;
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
using PortableRawSpriteGroup=std::vector<PortableRawSprite>;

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
struct PortableSceneFrame {
    int Width = 0, Height = 0;
    uint64_t ImageGeneration = 0;
    uint64_t TerrainGeneration = 0;
    std::shared_ptr<const PortableSceneImage> Terrain;
    std::vector<std::shared_ptr<const PortableSceneImage>> Images;
    std::vector<PortableSceneSprite> Sprites;
    std::shared_ptr<const PortableSpriteGroup> ArchitectureSprites;
    std::vector<std::shared_ptr<const PortableSpriteGroup>> ObjectSprites;
    std::vector<std::shared_ptr<const PortableRawSpriteGroup>> RawObjectSprites;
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

class PortableSceneCollector {
public:
    // Opt-in host policy, set at startup before any native scene producer.
    static inline bool PrecomputeTexelAxes=false;
    void EnableSpriteGroups(bool enabled);
    void EnableRawObjects(bool enabled);
    void Begin(int width, int height);
    void SetTerrain(const Framebuffer& buffer);
    void Submit(const Utils::_2DSprite& sprite, const Utils::WorldCamera& camera,
                st::Vector2 scroll, const st::Color* ambient,
                const Common::TS1::VisualLighting* visual);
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
    void SaveArchitecture();
    size_t SpriteCount() const { return _Building ? _Building->Sprites.size() : 0; }
    bool AppendObject(uintptr_t identity);
    void SaveObject(uintptr_t identity, size_t first);
    void SaveRawObject(uintptr_t identity,PortableRawSpriteGroup group);
    std::shared_ptr<const PortableRawSpriteAsset> DescribeRawAsset(
        FSO::Files::Formats::IFF::Chunks::SPR2& sprite,const FSO::Files::Formats::IFF::Chunks::SPR2Frame& frame);
    void FinishObjectGroup(size_t first);
    void InvalidateCommands();
    void Finish();
    void InvalidateImages();
    void Invalidate();
    bool Active() const { return _Active; }
    bool HasTerrain() const { return bool(_Terrain); }
    std::shared_ptr<const PortableSceneFrame> Latest() const { return _Latest; }

private:
    using SpriteKey = std::tuple<const Utils::Texture2D*,const Utils::Texture2D*,
        const Utils::Texture2D*,int,int,int,int,int,int,bool,bool,bool,int,bool,bool,bool>;
    std::map<SpriteKey,uint32_t> _SpriteImages;
    std::map<const Vitaboy::Texture*,uint32_t> _AvatarImages;
    std::vector<std::shared_ptr<const PortableSceneImage>> _Images;
    std::shared_ptr<const PortableSceneImage> _Terrain;
    std::shared_ptr<const PortableSpriteGroup> _Architecture;
    std::unordered_map<uintptr_t,std::shared_ptr<const PortableSpriteGroup>> _Objects;
    struct RawObject {
        std::shared_ptr<const PortableRawSpriteGroup> Group;
        bool PotentiallyVisible=false;
    };
    std::unordered_map<uintptr_t,RawObject> _RawObjects;
    std::unordered_map<const FSO::Files::Formats::IFF::Chunks::SPR2Frame*,std::shared_ptr<const PortableRawSpriteAsset>> _RawAssets;
    std::unordered_map<const FSO::Files::Formats::IFF::IffFile*,std::shared_ptr<const std::vector<PortableSpritePalette>>> _RawPalettes;
    std::unordered_set<uintptr_t> _UsedObjects;
    struct AvatarMesh {
        uint64_t Context=0, Pose=0, LastFrame=0;
        st::Vector3 Position;
        std::vector<PortableSceneTriangle> Triangles;
    };
    std::unordered_map<int32_t,AvatarMesh> _AvatarMeshes;
    std::unordered_set<int32_t> _UsedAvatars;
    uint64_t _SceneFrame=0;
    unsigned _OtherPoses=0;
    bool _SpriteGroups=false, _RawObjectsEnabled=false;
    std::shared_ptr<PortableSceneFrame> _Building;
    std::shared_ptr<const PortableSceneFrame> _Latest;
    uint64_t _ImageGeneration = 1, _TerrainGeneration = 0;
    size_t _ImageBytes = 0;
    bool _Active = false, _ResetNextFrame = false;
    uint32_t AddImage(std::shared_ptr<const PortableSceneImage> image);
};
}
