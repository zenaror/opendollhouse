/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.LotView.Utils._2DWorldBatch (World/utils/_2DWorldBatch.cs + Content/Effects/2DWorldBatch.fx)
//
// "Similar to SpriteBatch but has additional features that target world object rendering in this game
// such as zbuffers." The C# batch collects sprites between Begin/End and draws them on the GPU with the
// techniques of 2DWorldBatch.fx. This is a CPU rasterizer with the same semantics:
//   * NO_DEPTH  -> drawSimple:              colour only, no depth test/write.
//   * Z_BUFFER  -> drawZSprite(DepthChannel): per-pixel depth = backDepth + ((1 - z/255) / 0.4) * frontDepth,
//                  where backDepth = Depth(worldPos + offToBack) and frontDepth = Depth(+dirToFront) - backDepth
//                  (vsZSprite), z = the sprite's z-buffer texel; LessEqual test, depth write, alpha blend,
//                  colour multiplied by the room's ambient light.
//   * WALL      -> drawZWall(DepthChannel): as Z_BUFFER but alpha comes from the style mask texture.
// The main FreeSims draw always runs with OutputDepth = true (World.InternalDraw / WithBuffer), so the
// *DepthChannel pixel shaders are the ones translated here (they always apply ambient light).
// Sprites are drawn in submission order per mode (NO_DEPTH, Z_BUFFER, WALL) instead of grouped by texture
// (a GPU batching detail; it only matters for exactly equal depths).
#pragma once
#include <cstdint>
#include <cmath>
#include <array>
#include <vector>
#include <memory>
#include <unordered_map>
#include "core/math.h"
#include "world/Framebuffer.h"
#include "world/utils/_2DSprite.h"
#include "world/utils/TS1LightMap.h"
#include "world/utils/WorldCamera.h"
#include "common/TS1/TS1VisualLighting.h"

namespace FSO { namespace Files { namespace Formats { namespace IFF { namespace Chunks { class SPRFrame; class SPR2Frame; } } } } }

namespace FSO::LotView { class MosaicDepth; class PortableSceneCollector; struct PortableRawSprite; struct PortableRawObjectInstance; }

namespace FSO { namespace LotView { namespace Utils {

// Coordinates are relative to the destination sprite, independent of the camera.
struct SurfaceLight {
    struct Mask {
        TS1LightMask View;
        int X = 0, Y = 0;
    };
    std::array<Mask,2> Masks{};
    int Count = 0;
    uint8_t Intensity = 0;
    // Keep cached images distinct when two tiles use the same art but different lamps.
    std::array<int,10> Key{};

    uint8_t Tone(int column, int row, uint64_t& samples, uint64_t& invalid) const;
};

class _2DWorldBatch {
public:
    _2DWorldBatch();

    // Commands after normal sprite preparation, in their original render
    // groups. The owner invalidates them when scene inputs change. Texture
    // cache revision also protects their non-owning texture views.
    struct PreparedSprites {
        std::array<std::vector<_2DSprite>,4> Commands;
        uint64_t TextureRevision = 0;
        st::Vector2 PixelOffset;
        st::Vector3 TileOffset, WorldOffset;
        int16_t ObjectID = 0;
        int32_t DrawOrder = 0;
        int LightX = 0, LightY = 0, LightSubX = 0, LightSubY = 0, LightStory = 0;
        uint8_t LightSegments = 0;
        bool HaveLightPosition = false, LightObject = false;
        void Clear();
    };
    bool Empty() const { return SpriteIndex == 0; }
    int16_t CurrentObjectID() const { return ObjectID; }
    bool CapturePrepared(PreparedSprites& prepared) const;
    bool ReplayPrepared(const PreparedSprites& prepared);

    bool OutputDepth = true;
    bool OBJIDMode = false;
    /// Ambient light per room (C#: a 256x256 texture filled from Blueprint.RoomColors). 65536 entries.
    const st::Color* AmbientLight = nullptr;
    const FSO::Common::TS1::VisualLighting* VisualLight = nullptr;
    const TS1LightMap* SpatialMasks = nullptr;
    bool SpatialEnabled = false;
    int SpatialRotation = 0;
    uint64_t SpatialSamples = 0, SpatialInvalidCoordinates = 0;
    SurfaceLight PrepareSurfaceLight(const _2DSprite& sprite) const;
    void LightingPosition(float x, float y, int story, uint8_t segments, bool object = false) {
        LightX = int(std::floor(x)); LightY = int(std::floor(y)); LightStory = story;
        LightSubX = int((x - LightX) * 16); LightSubY = int((y - LightY) * 16);
        LightSegments = segments; LightObject = object; HaveLightPosition = true;
    }
    float PreciseZoom = 1.0f;

    /// The render target (back buffer or one of the static layer buffers).
    Framebuffer* Target = nullptr;
    PortableSceneCollector* PortableCapture = nullptr;
    uint64_t TextureGeneration() const { return TextureRevision; }

    void SetScroll(const st::Vector2& scroll) { Scroll = scroll; }
    st::Vector2 GetScroll() const { return Scroll; }
    void OffsetPixel(const st::Vector2& pxOffset) { PxOffset = pxOffset; }
    void OffsetTile(const st::Vector3& tileOffset);
    void SetObjID(int16_t obj) { ObjectID = obj; }

    _2DSprite* NewSprite(_2DBatchRenderMode mode);
    void Draw(_2DSprite* sprite, bool useJunctionAmbient = false);
    void PrepareRawSprite(PortableRawSprite& raw,st::Vector3 position,uint16_t room);
    void PrepareRawStyle(PortableRawSprite& raw,uint16_t room) const;
    void PrepareRawInstance(PortableRawObjectInstance& instance,uint16_t room,bool rejected,bool opaque,bool fractional) const;

    /// Reset for a draw loop
    void Begin(WorldCamera* worldCamera);
    void Pause() { End(); }
    void Resume() { Begin(WorldCamera_); }
    /// Processes the accumulated draw commands and paints Target.
    void End();
    void End(MosaicDepth* capture, uint8_t replayLayer = 0);

    st::Rectangle GetSpriteListBounds();

    /// Gets a texture from this 2DWorldBatch's texture cache (decodes the frame on first use).
    Texture2D* GetTexture(FSO::Files::Formats::IFF::Chunks::SPRFrame* item);
    Texture2D* GetTexture(FSO::Files::Formats::IFF::Chunks::SPR2Frame* item);
    WorldTexture GetWorldTexture(FSO::Files::Formats::IFF::Chunks::SPR2Frame* item);
    void ClearTextureCache();
    static bool HasPartialAlpha(Texture2D* texture);

    /// Statistics of the last End() (for tools).
    int32_t SpritesDrawn = 0;

    static st::Vector3 FrontDirForRot(WorldRotation rot);
    static st::Vector3 BackOffForRot(WorldRotation rot);

private:
    int VisualSampleFor(const _2DSprite& sprite,bool useJunctionAmbient) const;
    std::vector<_2DSprite*> Sprites[4];
    std::vector<std::unique_ptr<_2DSprite>> SpritePool;
    size_t SpriteIndex = 0;
    int32_t DrawOrder = 0;
    WorldCamera* WorldCamera_ = nullptr;

    st::Vector2 PxOffset;
    st::Vector3 WorldOffset;
    st::Vector3 TileOffset;
    int16_t ObjectID = 0;
    st::Vector2 Scroll;
    int LightX = 0, LightY = 0, LightSubX = 8, LightSubY = 8, LightStory = 1;
    uint8_t LightSegments = 0;
    bool HaveLightPosition = false, LightObject = false;

    std::unordered_map<const void*, Texture2D> _TextureCache;
    std::unordered_map<const void*, Texture2D> _ZTextureCache;

    std::vector<std::unique_ptr<Texture2D::Coverage[]>> coveredRows;
    size_t coverageBytes = 0;
    uint64_t TextureRevision = 1;
    void PrepareCoverage(Texture2D& tex);

    // scratch for the rasterizer (texel lookup per destination column/row)
    std::vector<int32_t> ColPx, ColZ, ColM, RowPx, RowZ, RowM;

    template<bool Capture>
    void RenderSprite(_2DSprite* sprite, MosaicDepth* capture, uint8_t replayLayer);
};

}}}
