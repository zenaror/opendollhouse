/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.LotView.Utils._2DWorldBatch — software translation, see _2DWorldBatch.h
#include "world/utils/_2DWorldBatch.h"
#include "world/utils/TS1SpriteBlend.h"
#include "world/utils/MosaicDepth.h"
#include "world/WorldState.h"
#include "world/PortableScene.h"
#include "files/formats/iff/chunks/SPR.h"
#include "files/formats/iff/chunks/SPR2.h"
#include <climits>
#include <type_traits>
#include <cmath>
#include <algorithm>

namespace FSO { namespace LotView { namespace Utils {

using FSO::Files::Formats::IFF::Chunks::SPRFrame;
using FSO::Files::Formats::IFF::Chunks::SPR2Frame;

static int JunctionColumnDepth(uint8_t index, int column, int halfWidth, double step, int bias) {
    int tableIndex;
    switch (index) {
        case 230: tableIndex = halfWidth + column; break;
        case 204: tableIndex = halfWidth - 1 + column; break;
        case 179:
        case 153: tableIndex = 2 * halfWidth + column; bias = 0; break;
        case 128:
        case 77: return bias / 2;
        case 102:
        case 51: return bias;
        default: return MosaicDepth::Unknown;
    }
    // The class plane selects a position in the mirrored column profile.
    const int period = 2 * halfWidth;
    const int phase = tableIndex % period;
    const int offset = std::min(phase, period - phase);
    const bool edge = (halfWidth == 64 && phase >= period - 2) ||
        (halfWidth == 32 && phase == period - 1);
    return bias + int(offset * step) + edge;
}

_2DWorldBatch::_2DWorldBatch() {}

void _2DWorldBatch::PreparedSprites::Clear() {
    TextureRevision = 0;
    for (auto& list : Commands) std::vector<_2DSprite>().swap(list);
}

bool _2DWorldBatch::CapturePrepared(PreparedSprites& prepared) const {
    constexpr size_t maxBytes = 512 * 1024;
    size_t count = 0;
    for (const auto& list : Sprites) count += list.size();
    prepared.Clear();
    if (!Target || !WorldCamera_ || count > maxBytes / sizeof(_2DSprite)) return false;
    try {
        for (size_t mode = 0; mode < prepared.Commands.size(); ++mode) {
            auto& commands = prepared.Commands[mode];
            commands.reserve(Sprites[mode].size());
            for (const auto* sprite : Sprites[mode]) commands.push_back(*sprite);
        }
    } catch (const std::bad_alloc&) {
        prepared.Clear();
        return false;
    }
    prepared.TextureRevision = TextureRevision;
    prepared.PixelOffset = PxOffset;
    prepared.TileOffset = TileOffset;
    prepared.WorldOffset = WorldOffset;
    prepared.ObjectID = ObjectID;
    prepared.DrawOrder = DrawOrder;
    prepared.LightX = LightX; prepared.LightY = LightY;
    prepared.LightSubX = LightSubX; prepared.LightSubY = LightSubY;
    prepared.LightStory = LightStory; prepared.LightSegments = LightSegments;
    prepared.HaveLightPosition = HaveLightPosition; prepared.LightObject = LightObject;
    return true;
}

bool _2DWorldBatch::ReplayPrepared(const PreparedSprites& prepared) {
    if (!Target || !WorldCamera_ || !Empty() || prepared.TextureRevision != TextureRevision) return false;
    const int32_t left = std::max<int32_t>(0, Target->ClipX0), right = std::min<int32_t>(Target->Width, Target->ClipX1);
    const int32_t top = std::max<int32_t>(0, Target->ClipY0), bottom = std::min<int32_t>(Target->Height, Target->ClipY1);
    for (size_t mode = 0; mode < prepared.Commands.size(); ++mode) {
        for (const auto& command : prepared.Commands[mode]) {
            const auto& r = command.AbsoluteDestRect;
            const int x = r.X - int(Scroll.X), y = r.Y - int(Scroll.Y);
            if (x >= right || y >= bottom || x + r.Width <= left || y + r.Height <= top) continue;
            auto* sprite = NewSprite(command.RenderMode);
            *sprite = command;
            Sprites[mode].push_back(sprite);
        }
    }
    PxOffset = prepared.PixelOffset;
    TileOffset = prepared.TileOffset;
    WorldOffset = prepared.WorldOffset;
    ObjectID = prepared.ObjectID;
    DrawOrder = prepared.DrawOrder;
    LightX = prepared.LightX; LightY = prepared.LightY;
    LightSubX = prepared.LightSubX; LightSubY = prepared.LightSubY;
    LightStory = prepared.LightStory; LightSegments = prepared.LightSegments;
    HaveLightPosition = prepared.HaveLightPosition; LightObject = prepared.LightObject;
    return true;
}

void _2DWorldBatch::OffsetTile(const st::Vector3& tileOffset) {
    this->TileOffset = tileOffset;
    this->WorldOffset = WorldSpace::GetWorldFromTile(tileOffset);
}

_2DSprite* _2DWorldBatch::NewSprite(_2DBatchRenderMode mode) {
    if (SpriteIndex >= SpritePool.size()) {
        SpritePool.emplace_back(new _2DSprite());
        auto spr = SpritePool.back().get();
        spr->RenderMode = mode;
        SpriteIndex++;
        return spr;
    } else {
        auto spr = SpritePool[SpriteIndex++].get();
        spr->Repurpose();
        spr->RenderMode = mode;
        return spr;
    }
}

int _2DWorldBatch::VisualSampleFor(const _2DSprite& sprite,bool useJunctionAmbient) const {
    if (VisualLight && useJunctionAmbient) {
        // Junction sprites use the exterior room's direct ambient palette.
        return Common::TS1::VisualLighting::JunctionKey;
    }
    if (VisualLight && HaveLightPosition && sprite.Room != 65533 && sprite.Room != 65534 &&
        !sprite.PlacementRejected && sprite.RenderMode != _2DBatchRenderMode::NO_DEPTH) {
        if (sprite.Room == 65535) {
            if (LightObject) return Common::TS1::VisualLighting::BaseKey;
        } else return VisualLight->Sample(LightX, LightY, LightSubX, LightSubY,
            LightStory, LightSegments, sprite.LogicalHalf);
    }
    return -1;
}

void _2DWorldBatch::PrepareRawStyle(PortableRawSprite& raw,uint16_t room) const {
    using Visual=Common::TS1::VisualLighting;
    _2DSprite sprite;
    sprite.RenderMode=_2DBatchRenderMode::Z_BUFFER;
    sprite.Room=room;sprite.PlacementRejected=raw.Rejected;
    const auto sample=VisualSampleFor(sprite,false);
    const bool visual=VisualLight && sample>=0 && VisualLight->IsKey(uint16_t(sample));
    raw.Grayscale=room==65533;
    raw.Opaque=raw.Opaque && !raw.Rejected && !raw.Grayscale;
    raw.Fractional=raw.Fractional && visual && !raw.Rejected && !raw.Grayscale;
    if (visual) raw.Tone=sample==Visual::BaseKey?32:sample==Visual::JunctionKey?
        VisualLight->JunctionAmbientTone:VisualLight->Tones[sample-Visual::FirstKey];
    const auto tint=AmbientLight&&!visual&&!raw.Grayscale?AmbientLight[room]:st::Color::White();
    raw.Tint=uint32_t(tint.R)|(uint32_t(tint.G)<<8)|(uint32_t(tint.B)<<16)|(uint32_t(tint.A)<<24);
}

void _2DWorldBatch::PrepareRawSprite(PortableRawSprite& raw,st::Vector3 position,uint16_t room) {
    PrepareRawStyle(raw,room);
    raw.X=int32_t(raw.X+PxOffset.X)-int(Scroll.X);
    raw.PixelOffsetY=PxOffset.Y;raw.ScrollY=int(Scroll.Y);raw.Object=ObjectID;
    const auto back=position+WorldOffset+BackOffForRot(WorldCamera_->Rotation);
    const auto front=back+FrontDirForRot(WorldCamera_->Rotation);
    raw.BackDepth=WorldCamera_->Depth(back);
    raw.Step=(WorldCamera_->Depth(front)-raw.BackDepth)/(255.f*.4f);
}

void _2DWorldBatch::PrepareRawInstance(PortableRawObjectInstance& instance,uint16_t room,bool rejected,bool opaque,bool fractional) const {
    instance.Pixels=PxOffset;instance.Scroll=Scroll;instance.Object=ObjectID;
    instance.World=WorldOffset;instance.Back=BackOffForRot(WorldCamera_->Rotation);
    instance.Front=FrontDirForRot(WorldCamera_->Rotation);
    WorldCamera_->GetDepthBasis(instance.Basis.X,instance.Basis.Y,instance.Basis.Z);
    for (unsigned i=0;i<2;++i) {
        PortableRawSprite style;
        style.Rejected=rejected;style.Opaque=opaque;style.Fractional=fractional;
        const auto spriteRoom=i && room!=65534 && room!=65533 ? uint16_t(65535) : room;
        PrepareRawStyle(style,spriteRoom);
        instance.Styles[i]={style.Tone,style.Tint,style.Rejected,style.Opaque,style.Grayscale,style.Fractional};
    }
}

void _2DWorldBatch::Draw(_2DSprite* sprite, bool useJunctionAmbient) {
    sprite->VisualSample=VisualSampleFor(*sprite,useJunctionAmbient);
    auto x = sprite->DestRect.X;
    auto y = sprite->DestRect.Y;
    auto width = sprite->DestRect.Width;
    auto height = sprite->DestRect.Height;

    sprite->AbsoluteDestRect = st::Rectangle((int32_t)(x + PxOffset.X), (int32_t)(y + PxOffset.Y), width, height);
    if (sprite->SpatialSurface && HaveLightPosition) {
        sprite->SpatialX = LightX; sprite->SpatialY = LightY; sprite->SpatialStory = LightStory;
        sprite->SpatialFrameScreen = st::Point(int32_t(sprite->SpatialFrame.X + PxOffset.X),
            int32_t(sprite->SpatialFrame.Y + PxOffset.Y));
        sprite->SpatialReferenceScreenY = int32_t(sprite->SpatialReferenceTop + PxOffset.Y);
    }
    sprite->AbsoluteWorldPosition = sprite->WorldPosition + WorldOffset;
    sprite->AbsoluteTilePosition = sprite->TilePosition + TileOffset;
    sprite->ObjectID = ObjectID;
    sprite->DrawOrder = DrawOrder;

    // C# (FSOEnvironment.SoftwareDepth == false): one sprite group, lists per render mode.
    Sprites[(int)sprite->RenderMode].push_back(sprite);
    DrawOrder++;
}

void _2DWorldBatch::Begin(WorldCamera* worldCamera) {
    HaveLightPosition = false;
    this->WorldCamera_ = worldCamera;
    for (auto& l : Sprites) l.clear();
    SpriteIndex = 0;
    this->DrawOrder = 0;
}

st::Vector3 _2DWorldBatch::FrontDirForRot(WorldRotation rot) {
    switch (rot) {
        case WorldRotation::TopLeft: return st::Vector3(3, 0, 3);
        case WorldRotation::TopRight: return st::Vector3(3, 0, -3);
        case WorldRotation::BottomRight: return st::Vector3(-3, 0, -3);
        case WorldRotation::BottomLeft: return st::Vector3(-3, 0, 3);
    }
    return st::Vector3(3, 0, 3);
}

st::Vector3 _2DWorldBatch::BackOffForRot(WorldRotation rot) {
    switch (rot) {
        case WorldRotation::TopLeft: return st::Vector3(0, 0, 0);
        case WorldRotation::TopRight: return st::Vector3(0, 0, 3);
        case WorldRotation::BottomRight: return st::Vector3(3, 0, 3);
        case WorldRotation::BottomLeft: return st::Vector3(3, 0, 0);
    }
    return st::Vector3(0, 0, 0);
}

void _2DWorldBatch::End() { End(nullptr); }

void _2DWorldBatch::End(MosaicDepth* capture, uint8_t replayLayer) {
    SpritesDrawn = 0;
    if (WorldCamera_ == nullptr || Target == nullptr) { for (auto& l : Sprites) l.clear(); return; }
    // C# draw order inside one sprite group: NO_DEPTH, Z_BUFFER, WALL, RESTORE_DEPTH (scroll buffers are
    // composited by World2D directly, see World2D.cpp).
    static const int order[3] = { (int)_2DBatchRenderMode::NO_DEPTH, (int)_2DBatchRenderMode::Z_BUFFER, (int)_2DBatchRenderMode::WALL };
    for (int m : order) {
        if (PortableCapture) {
            for (auto* sprite : Sprites[m])
                PortableCapture->Submit(*sprite,*WorldCamera_,Scroll,*this);
        } else if (capture) {
            for (auto* sprite : Sprites[m]) RenderSprite<true>(sprite,capture,replayLayer);
        } else {
            for (auto* sprite : Sprites[m]) RenderSprite<false>(sprite,nullptr,0);
        }
        SpritesDrawn += (int32_t)Sprites[m].size();
    }
    for (auto& l : Sprites) l.clear();
}

st::Rectangle _2DWorldBatch::GetSpriteListBounds() {
    int smallX = INT_MAX, smallY = INT_MAX, bigX = INT_MIN, bigY = INT_MIN;
    for (auto& l : Sprites) for (auto sprite : l) {
        auto rect = sprite->AbsoluteDestRect;
        if (rect.X < smallX) smallX = rect.X;
        if (rect.Y < smallY) smallY = rect.Y;
        if (rect.X + rect.Width > bigX) bigX = rect.X + rect.Width;
        if (rect.Y + rect.Height > bigY) bigY = rect.Y + rect.Height;
    }
    return st::Rectangle(smallX, smallY, bigX - smallX, bigY - smallY);
}

// Point sampling of a texture with the sprite's (normalised) texture coordinates, like the CLAMP/POINT
// samplers of 2DWorldBatch.fx: destination pixel i of n samples at t = start + (i + 0.5) / n * span (span is
// negative when flipped), the pixel texture at floor(t) and any other texture at floor(t / texSize * otherSize).
static void BuildLookup(std::vector<int32_t>& outPx, std::vector<int32_t>& outOther1, std::vector<int32_t>& outOther2,
                        int32_t n, int32_t srcStart, int32_t srcLen, bool flip, int32_t texSize, int32_t size1, int32_t size2) {
    outPx.resize((size_t)n);
    outOther1.resize((size_t)n);
    outOther2.resize((size_t)n);
    if (texSize <= 0) texSize = 1;
    if (n == srcLen && size1 == texSize && size2 == texSize) {
        // FSO_CPP: unscaled sprite with same-size z-buffer/mask (the usual case): the sampling is the identity
        for (int32_t i = 0; i < n; i++) {
            int32_t p = flip ? (srcStart + srcLen - 1 - i) : (srcStart + i);
            p = std::min<int32_t>(texSize - 1, std::max<int32_t>(0, p));
            outPx[(size_t)i] = outOther1[(size_t)i] = outOther2[(size_t)i] = p;
        }
        return;
    }
    float start = flip ? (float)(srcStart + srcLen) : (float)srcStart;
    float span = flip ? -(float)srcLen : (float)srcLen;
    for (int32_t i = 0; i < n; i++) {
        float t = start + ((i + 0.5f) / (float)n) * span;
        int32_t p = (int32_t)std::floor(t);
        outPx[(size_t)i] = std::min<int32_t>(texSize - 1, std::max<int32_t>(0, p));
        float uv = t / (float)texSize;
        int32_t o1 = (int32_t)std::floor(uv * size1);
        int32_t o2 = (int32_t)std::floor(uv * size2);
        outOther1[(size_t)i] = std::min<int32_t>(std::max<int32_t>(size1 - 1, 0), std::max<int32_t>(0, o1));
        outOther2[(size_t)i] = std::min<int32_t>(std::max<int32_t>(size2 - 1, 0), std::max<int32_t>(0, o2));
    }
}

// Pixel tests in the rasterizer discard zero-alpha texels. For a frame drawn
// repeatedly, remember the first and last nontransparent texels on each row.
// Never consult these bounds when a wall mask supplies the actual alpha.
void _2DWorldBatch::PrepareCoverage(Texture2D& tex) {
    constexpr size_t budget = 256 * 1024;
    if (tex.Width < 16 || tex.Width > UINT16_MAX || tex.Height <= 0 ||
        size_t(tex.Height) > (budget - coverageBytes) / sizeof(Texture2D::Coverage)) return;
    auto rows = std::make_unique<Texture2D::Coverage[]>(tex.Height);
    size_t skipped = 0;
    for (int y = 0; y < tex.Height; ++y) {
        const size_t offset = size_t(y) * tex.Width;
        auto transparent = [&](int x) { return tex.Data ? tex.Data[offset+x].A == 0 : tex.Alpha[offset+x] == 0; };
        int left = 0, right = tex.Width;
        while (left < right && transparent(left)) ++left;
        while (right > left && transparent(right-1)) --right;
        rows[y] = {uint16_t(left), uint16_t(right)};
        skipped += tex.Width - (right-left);
    }
    // Retain only entries whose empty margins save a substantial part of the loop.
    if (skipped < size_t(tex.Width) * tex.Height / 4) return;
    coveredRows.push_back(std::move(rows));
    tex.coveredRows = coveredRows.back().get();
    coverageBytes += size_t(tex.Height) * sizeof(Texture2D::Coverage);
}

uint8_t SurfaceLight::Tone(int column, int row, uint64_t& samples, uint64_t& invalid) const {
    unsigned sum = Intensity;
    for (int i = 0; i < Count; ++i) {
        const auto& mask = Masks[i];
        uint8_t value;
        if (!mask.View.Read(mask.X + column, mask.Y + row, value)) {
            ++invalid;
            return Intensity >> 3;
        }
        sum += value;
        ++samples;
    }
    return uint8_t(std::min(sum,255u) >> 3);
}

SurfaceLight _2DWorldBatch::PrepareSurfaceLight(const _2DSprite& sprite) const {
    SurfaceLight light;
    if (!SpatialEnabled || !SpatialMasks || !SpatialMasks->Ready() || !VisualLight ||
        !sprite.SpatialSurface || !sprite.SpatialFrameExact ||
        sprite.VisualSample < Common::TS1::VisualLighting::FirstKey) return light;
    const size_t sample = size_t(sprite.VisualSample - Common::TS1::VisualLighting::FirstKey);
    if (sample >= VisualLight->Tones.size() || sample >= VisualLight->Intensities.size() ||
        VisualLight->Tones[sample] == 32) return light;
    const auto* cell = VisualLight->SpatialAt(sprite.SpatialX, sprite.SpatialY, sprite.SpatialStory);
    if (!cell) return light;

    const int zoom = SpatialMasks->SelectedZoom();
    const int u = sprite.AbsoluteDestRect.X - sprite.SpatialFrameScreen.X;
    const int v = sprite.AbsoluteDestRect.Y - (sprite.SpatialSurface == 1 ?
        sprite.SpatialFrameScreen.Y : sprite.SpatialReferenceScreenY + (1 << zoom));
    for (const auto offset : cell->Slots) {
        if (offset.Dx == 127) continue;
        int dx = offset.Dx, dy = offset.Dy;
        TS1LightMap::RotatePair(dx, dy, SpatialRotation);
        TS1LightMask view;
        int ox = 0, oy = 0;
        if (sprite.SpatialSurface == 1) {
            if (dx < -3 || dx > 3 || dy < -3 || dy > 3) continue;
            view = SpatialMasks->FloorMask();
            const int step = 32 << (zoom - 1);
            ox = (6 + dx - dy) * (step / 2);
            oy = (6 + dx + dy) * (step / 4);
        } else {
            view = SpatialMasks->WallMask(sprite.SpatialSurface - 1, dx, dy);
        }
        if (!view.Data) continue;
        light.Key[6 + 2 * light.Count] = dx;
        light.Key[7 + 2 * light.Count] = dy;
        light.Masks[light.Count++] = {view,ox + u,oy + v};
    }
    if (light.Count) {
        light.Intensity = VisualLight->Intensities[sample];
        light.Key[0] = light.Intensity;
        light.Key[1] = zoom;
        light.Key[2] = sprite.SpatialSurface;
        light.Key[3] = light.Count;
        light.Key[4] = u;
        light.Key[5] = v;
    }
    return light;
}

template<bool Capture>
void _2DWorldBatch::RenderSprite(_2DSprite* sprite, MosaicDepth* capture, uint8_t replayLayer) {
    Texture2D* px = sprite->Pixel;
    if (px == nullptr || !px->HasColor() || px->Width <= 0 || px->Height <= 0) return;
    auto& dst = sprite->AbsoluteDestRect;
    if (dst.Width <= 0 || dst.Height <= 0 || sprite->SrcRect.Width <= 0 || sprite->SrcRect.Height <= 0) return;

    if constexpr (!Capture) {
        capture = nullptr;
        replayLayer = 0;
    }
    Framebuffer& fb = *Target;
    // the view matrix maps world pixel (x,y) to target pixel (x - scroll.x, y - scroll.y)
    int32_t sx0 = dst.X - (int32_t)Scroll.X;
    int32_t sy0 = dst.Y - (int32_t)Scroll.Y;
    int32_t cx0 = std::max<int32_t>(std::max<int32_t>(0, fb.ClipX0), sx0), cy0 = std::max<int32_t>(std::max<int32_t>(0, fb.ClipY0), sy0);
    int32_t cx1 = std::min<int32_t>(std::min<int32_t>(fb.Width, fb.ClipX1), sx0 + dst.Width), cy1 = std::min<int32_t>(std::min<int32_t>(fb.Height, fb.ClipY1), sy0 + dst.Height);
    if (replayLayer != 0) {
        cx0 = std::max(cx0, capture->Area.Left()); cx1 = std::min(cx1, capture->Area.Right());
        cy0 = std::max(cy0, capture->Area.Top()); cy1 = std::min(cy1, capture->Area.Bottom());
    }
    if (cx0 >= cx1 || cy0 >= cy1) return;

    auto mode = sprite->RenderMode;
    bool useDepth = (mode == _2DBatchRenderMode::Z_BUFFER || mode == _2DBatchRenderMode::WALL);
    if (replayLayer != 0 && !useDepth) return;
    Texture2D* zt = useDepth ? sprite->Depth : nullptr;
    Texture2D* mt = (mode == _2DBatchRenderMode::WALL) ? sprite->Mask : nullptr;
    if (zt != nullptr && zt->Alpha8 == nullptr) zt = nullptr;
    if (mt != nullptr && !mt->HasColor()) mt = nullptr;
    const bool opaqueObject = sprite->OriginalOpaqueObject && !OBJIDMode && !sprite->PlacementRejected &&
        sprite->Room != 65533 && mode == _2DBatchRenderMode::Z_BUFFER && zt && px->Palette;

    const auto& src = sprite->SrcRect;
    const bool clipRows = !mt && !(opaqueObject && px->ZeroAlphaRunBits) &&
        src.Width == dst.Width && src.X >= 0 && src.X <= px->Width - src.Width;
    if (!replayLayer && clipRows && px->drawsUntilCoverage && --px->drawsUntilCoverage == 0) PrepareCoverage(*px);
    const auto* covered = clipRows ? px->coveredRows : nullptr;

    // Native-sized sprites share one coordinate across the colour, depth and mask
    // planes. Walk their rows directly instead of rebuilding six sampling tables.
    const bool direct = src.Width == dst.Width && src.Height == dst.Height &&
        src.X >= 0 && src.X <= px->Width - src.Width &&
        src.Y >= 0 && src.Y <= px->Height - src.Height &&
        (!zt || (zt->Width == px->Width && zt->Height == px->Height)) &&
        (!mt || (mt->Width == px->Width && mt->Height == px->Height));
    if (!direct) {
        BuildLookup(ColPx, ColZ, ColM, dst.Width, src.X, src.Width, sprite->FlipHorizontally,
                    px->Width, zt ? zt->Width : px->Width, mt ? mt->Width : px->Width);
        BuildLookup(RowPx, RowZ, RowM, dst.Height, src.Y, src.Height, sprite->FlipVertically,
                    px->Height, zt ? zt->Height : px->Height, mt ? mt->Height : px->Height);
    }

    // vsZSprite: depth of the sprite's back corner and of the step towards the camera.
    float backDepth = 0, frontStep = 0;
    if (useDepth) {
        auto rot = WorldCamera_->Rotation;
        st::Vector3 backPosition = sprite->AbsoluteWorldPosition + BackOffForRot(rot);
        st::Vector3 frontPosition = backPosition + FrontDirForRot(rot);
        backDepth = WorldCamera_->Depth(backPosition);
        float frontDepth = WorldCamera_->Depth(frontPosition) - backDepth;
        // difference = (1 - z/255) / 0.4 ; depth = back + difference * front  ==  back + (255 - z) * frontStep
        frontStep = frontDepth / (255.0f * 0.4f);
    }

    // ambient light (psZDepthSprite / psZDepthWall multiply by tex2D(ambientSampler, roomVec))
    uint32_t lr = 256, lg = 256, lb = 256, la = 256;
    const bool grayscale = useDepth && sprite->Room == 65533;
    if (useDepth && AmbientLight != nullptr && !grayscale) {
        auto& amb = AmbientLight[sprite->Room];
        lr = amb.R + (amb.R >> 7); lg = amb.G + (amb.G >> 7); lb = amb.B + (amb.B >> 7); la = amb.A + (amb.A >> 7);
    }
    // FSO_CPP: deferred room light (see Framebuffer::Room): write unlit colour + room id
    uint16_t* roomBuf = !fb.Room.empty() ? fb.Room.data() : nullptr;
    auto* terrainReceivers = fb.TerrainShadowReceivers.empty() ? nullptr : fb.TerrainShadowReceivers.data();
    const bool visual = VisualLight && sprite->VisualSample >= 0;
    const bool originalFractional = visual && !roomBuf && !grayscale && !OBJIDMode &&
        replayLayer != uint8_t(MosaicDepth::Layer::CachedObjects) &&
        sprite->OriginalFractionalObject && !sprite->PlacementRejected &&
        mode == _2DBatchRenderMode::Z_BUFFER && zt && px->Palette;
    const bool blendOriginalCoverage = originalFractional ||
        (!roomBuf && !OBJIDMode && !replayLayer && sprite->OriginalFractionalPond);
    const auto local = sprite->WorldPosition;
    const bool lowWallReplay = replayLayer == uint8_t(MosaicDepth::Layer::CachedDownRightWalls);
    // Wall junctions use Z_BUFFER, but the wall batch's inherited object ID
    // does not make them authored object sprites.
    const bool spriteDepth = !lowWallReplay && capture && zt && mode == _2DBatchRenderMode::Z_BUFFER &&
        local.X == 0 && local.Y == 0 && local.Z == 0 && !sprite->PlacementRejected &&
        capture->IsAuthoredObject(sprite->ObjectID);
    const int sourceBase = spriteDepth ? capture->SpriteBase(sprite->AbsoluteWorldPosition) : MosaicDepth::Unknown;
    int wallAnchor = 0, wallBase = 0;
    int wallWidth = 0, wallOrigin = 0;
    double wallStep = 0;
    const bool raisedWallReplay = replayLayer == uint8_t(MosaicDepth::Layer::CachedWalls);
    const bool leftReturn = lowWallReplay && sprite->MosaicFace == MosaicWallFace::LoweredLeftReturn;
    const int firstWallColumn = leftReturn ? 0 : 1;
    const bool leftWall = leftReturn ||
        (raisedWallReplay && sprite->MosaicFace == MosaicWallFace::RaisedLeft);
    const bool rightWall = (raisedWallReplay && sprite->MosaicFace == MosaicWallFace::RaisedRight) ||
        (lowWallReplay && sprite->MosaicFace == MosaicWallFace::LoweredRight);
    if ((leftWall || rightWall) &&
        !sprite->FlipHorizontally && !sprite->FlipVertically &&
        sprite->SpatialFrame.Width == (8 << capture->Zoom) &&
        capture->Base(sprite->AbsoluteWorldPosition + st::Vector3(1.5f,0,1.5f), wallAnchor, wallBase)) {
        wallWidth = sprite->SpatialFrame.Width;
        wallOrigin = sprite->SpatialFrameScreen.X - int(Scroll.X);
        wallStep = MosaicDepth::SqrtSix * MosaicDepth::Scale / wallWidth;
    }
    const auto* junctionClasses = lowWallReplay && sprite->MosaicFace == MosaicWallFace::LoweredJunction
        ? sprite->Mask : nullptr;
    int junctionAnchor = 0, junctionBase = 0, junctionTop = 0, junctionHalfWidth = 0;
    double junctionStep = 0;
    if (junctionClasses && junctionClasses->Index && junctionClasses->Alpha &&
        !sprite->FlipHorizontally && !sprite->FlipVertically) {
        static const st::Vector3 forward[] = {{3,0,0},{0,0,-3},{-3,0,0},{0,0,3}};
        constexpr int topOffsets[] = {6,12,23};
        const auto plane = sprite->AbsoluteWorldPosition + forward[capture->Rotation] -
            st::Vector3(0,.9f,0);
        const int width = 8 << capture->Zoom;
        if (junctionClasses->Width == 2 * width && dst.Width == junctionClasses->Width &&
            dst.Height == junctionClasses->Height && capture->Base(plane, junctionAnchor, junctionBase)) {
            junctionHalfWidth = width;
            junctionTop = junctionAnchor - width - topOffsets[capture->Zoom - 1];
            junctionStep = MosaicDepth::SqrtSix * MosaicDepth::Scale / width;
        }
    }
    const int junctionBias = MosaicDepth::OldRound(junctionHalfWidth * junctionStep);
    if (!replayLayer && visual && sprite->SpatialSurface) {
        fb.HasSpatialSurface = true;
        if(fb.CaptureSpatialDependencies&&sprite->SpatialFrameExact&&SpatialEnabled&&
           sprite->VisualSample>=Common::TS1::VisualLighting::FirstKey&&
           size_t(sprite->VisualSample-Common::TS1::VisualLighting::FirstKey)<VisualLight->Tones.size()){
            const auto* cell=VisualLight->SpatialAt(sprite->SpatialX,sprite->SpatialY,sprite->SpatialStory);
            if(cell&&std::any_of(std::begin(cell->Slots),std::end(cell->Slots),[](const auto& offset){return offset.Dx!=127;}))
                fb.NoteSpatialDependency(uint16_t(sprite->VisualSample),dst);
        }
    }
    const auto surfaceLight = PrepareSurfaceLight(*sprite);
    const bool spatial = surfaceLight.Count != 0;
    const uint16_t roomId = spatial ? uint16_t(65535) : visual ? uint16_t(sprite->VisualSample) :
        ((!useDepth || grayscale) ? (uint16_t)65535 : sprite->Room);
    if (roomBuf && !replayLayer) fb.CacheLight = AmbientLight;
    if (roomBuf) { lr = lg = lb = la = 256; }

    // FIX(sims) memory: RGBA texels (Data) or palettised ones (Index/Alpha/Palette: SPR#/SPR2 frames, see SPR.h /
    // SPR2.h): the same colour and alpha per texel; the palette is only looked up for pixels that are drawn. The
    // loop is instantiated once per texel format (no per-pixel format test).
    const st::Color* pdata = px->Data;
    const uint8_t* pidx = px->Index;
    const uint8_t* palpha = px->Alpha;
    const st::Color* ppal = px->Palette;
    const int32_t pw = px->Width;
    const bool naturalColor = !visual && !grayscale && !sprite->PlacementRejected &&
        lr == 256 && lg == 256 && lb == 256 && la == 256;
    const int xStart = sprite->FlipHorizontally ? src.X + src.Width - 1 : src.X;
    const int xStep = sprite->FlipHorizontally ? -1 : 1;
    auto rows = [&](auto palTag, auto directTag) {
        constexpr bool DIRECT = decltype(directTag)::value;
        constexpr bool PAL = decltype(palTag)::value;
    for (int32_t y = cy0; y < cy1; y++) {
        int32_t iy = y - sy0;
        const int wallRow = wallWidth ? wallBase + MosaicDepth::OldRound((y - wallAnchor) * wallStep / 2) : 0;
        const int junctionRow = junctionHalfWidth
            ? junctionBase + MosaicDepth::OldRound((y - junctionAnchor) * junctionStep / 2) : 0;
        const int py = DIRECT ? (sprite->FlipVertically ? src.Y + src.Height - 1 - iy : src.Y + iy)
                              : RowPx[(size_t)iy];
        size_t poff = (size_t)py * pw;
        const st::Color* prow = PAL ? nullptr : pdata + poff;
        const uint8_t* irow = PAL ? pidx + poff : nullptr;
        const uint8_t* arow = PAL ? palpha + poff : nullptr;
        const uint8_t* zrow = zt ? zt->Alpha8 + (DIRECT ? poff : (size_t)RowZ[(size_t)iy] * zt->Width) : nullptr;
        size_t moff = mt ? (DIRECT ? poff : (size_t)RowM[(size_t)iy] * mt->Width) : 0;
        const st::Color* mrow = (mt && mt->Data) ? mt->Data + moff : nullptr;
        const uint8_t* marow = (mt && !mt->Data) ? mt->Alpha + moff : nullptr;
        uint32_t* crow = &fb.Color[(size_t)y * fb.Width];
        float* drow = &fb.Depth[(size_t)y * fb.Width];
        uint16_t* rrow = roomBuf ? roomBuf + (size_t)y * fb.Width : nullptr;
        int left = cx0, right = cx1;
        if (covered) {
            const auto span = covered[py];
            if (span.left == span.right) continue;
            // Map the source span back into the destination, including flipped subrectangles.
            if (sprite->FlipHorizontally) {
                left = std::max<int32_t>(left, sx0 + src.X + src.Width - span.right);
                right = std::min<int32_t>(right, sx0 + src.X + src.Width - span.left);
            } else {
                left = std::max<int32_t>(left, sx0 + span.left - src.X);
                right = std::min<int32_t>(right, sx0 + span.right - src.X);
            }
        }
        for (int32_t x = left; x < right; x++) {
            int32_t ix = x - sx0;
            int32_t ci = DIRECT ? xStart + ix * xStep : ColPx[(size_t)ix];
            uint32_t a = PAL ? arow[ci] : prow[ci].A;
            if (mrow) a = mrow[DIRECT ? ci : ColM[(size_t)ix]].A; //walls: alpha comes from the style mask
            else if (marow) a = marow[DIRECT ? ci : ColM[(size_t)ix]];
            if (opaqueObject && a < 255) {
                // The unfiltered DVD writer ignores coverage inside an SPR2
                // color/depth run. Transparent skips still leave depth intact.
                const size_t sample = poff + ci;
                if (a || (px->ZeroAlphaRunBits &&
                    (px->ZeroAlphaRunBits[sample / 8] & (1u << (sample % 8))))) a = 255;
            }
            float d = 0;
            if (useDepth) {
                // Direct TS1 AA replay discards authored coverage 0..7 before
                // touching depth. The SPR2 decoder expands coverage to 8 bits.
                if (a <= 2 || (originalFractional && (a >> 3) < 8)) continue;
                uint32_t z = zrow ? zrow[DIRECT ? ci : ColZ[(size_t)ix]] : 0;
                d = backDepth + (float)(255 - (int32_t)z) * frontStep;
                if (replayLayer != 0) {
                    const auto pos = capture->Index(x,y);
                    if (d == drow[x] && uint8_t(capture->Layers[pos]) == replayLayer) {
                        int code = MosaicDepth::SpriteCode(sourceBase,z);
                        if (wallWidth) {
                            const int column = x - wallOrigin;
                            // The left return draws its first source column with a zero term.
                            if (column >= firstWallColumn && column < wallWidth) {
                                const int depthColumn = rightWall ? wallWidth - column : column;
                                const int wallCode = wallRow + int(depthColumn * wallStep);
                                if (wallCode >= 0 && wallCode <= UINT16_MAX) code = wallCode;
                            }
                        }
                        if (junctionHalfWidth && y >= junctionTop && y - junctionTop < junctionClasses->Height) {
                            const size_t sample = size_t(y - junctionTop) * junctionClasses->Width + ix;
                            if (junctionClasses->Alpha[sample]) {
                                const int column = JunctionColumnDepth(junctionClasses->Index[sample], ix,
                                    junctionHalfWidth, junctionStep, junctionBias);
                                const int depth = junctionRow + column;
                                if (column != MosaicDepth::Unknown && depth >= 0 && depth <= UINT16_MAX)
                                    code = depth;
                            }
                        }
                        capture->Codes[pos] = code;
                    }
                    continue;
                }
                if (d > drow[x]) continue; // LessEqual depth test
                drow[x] = d;
                if (capture && capture->Contains(x,y))
                    capture->Codes[capture->Index(x,y)] = MosaicDepth::SpriteCode(sourceBase,z);
            } else {
                if (a == 0) continue;
            }
            const size_t pixel = (size_t)y * fb.Width + x;
            if (terrainReceivers) terrainReceivers[pixel] = 0;
            if (rrow) {
                // Discover domains before overwriting the previous room, and
                // only for fragments which passed coverage and depth tests.
                if (!fb.ResolvePrelit && !visual) {
                    if (a == 255) fb.ClearPrelit(pixel);
                    else if ((crow[x] >> 24) != 0 && rrow[x] != roomId)
                        fb.MarkPrelit(pixel);
                }
                if (a < 255) fb.MarkTransparency(pixel);
                rrow[x] = roomId;
            }
            const bool prelit = roomBuf && fb.ResolvePrelit && fb.IsPrelit(pixel);
            const st::Color& c = PAL ? ppal[irow[ci]] : prow[ci];
            if (naturalColor && !prelit && a == 255) {
                crow[x] = c.PackedValue() | 0xff000000u;
                continue;
            }
            uint32_t r = c.R, g = c.G, b = c.B;
            // Cached opaque source RGB remains unlit. Every partial coverage
            // block is resolved from original fragments by World2D before use.
            if (spatial) {
                const auto tone = surfaceLight.Tone(x + int32_t(Scroll.X) - sprite->AbsoluteDestRect.X,
                    y + int32_t(Scroll.Y) - sprite->AbsoluteDestRect.Y, SpatialSamples, SpatialInvalidCoordinates);
                const auto lit = Common::TS1::PresentVisual565(c, tone);
                r = lit.R; g = lit.G; b = lit.B;
            } else if (visual && !roomBuf) {
                const auto lit = VisualLight->Transform(c, roomId);
                r = lit.R; g = lit.G; b = lit.B;
            }
            if (grayscale || sprite->PlacementRejected) {
                const uint32_t l = (r * 77 + g * 151 + b * 28) >> 8;
                r = g = b = l;
                if (sprite->PlacementRejected) {
                    // DVD observation: rejected object becomes rose/red, while
                    // its yellow tile marker and sprite coverage stay intact.
                    // This reproduces that feedback, not an asserted original LUT.
                    r = (3 * l + 255) / 4;
                    g = b = 3 * l / 4;
                }
            }
            if (visual) {
                // Ambient is applied once above, or deferred for the cache.
            } else if (prelit) {
                const auto light = fb.CachedLight(roomId);
                r = (r * (light.R + (light.R >> 7))) >> 8;
                g = (g * (light.G + (light.G >> 7))) >> 8;
                b = (b * (light.B + (light.B >> 7))) >> 8;
            } else if (useDepth) { r = (r * lr) >> 8; g = (g * lg) >> 8; b = (b * lb) >> 8; a = (a * la) >> 8; }
            if (a >= 255) {
                crow[x] = Framebuffer::Pack((uint8_t)r, (uint8_t)g, (uint8_t)b, 255);
            } else {
                uint32_t dc = crow[x];
                if (blendOriginalCoverage && (dc >> 24) == 255) {
                    const auto source = Framebuffer::Pack(uint8_t(r), uint8_t(g), uint8_t(b), 255);
                    crow[x] = BlendTS1Sprite(source, dc, uint8_t(a));
                    continue;
                }
                uint32_t ia = 255 - a;
                uint32_t nr = (r * a + (dc & 0xFF) * ia) / 255;
                uint32_t ng = (g * a + ((dc >> 8) & 0xFF) * ia) / 255;
                uint32_t nb = (b * a + ((dc >> 16) & 0xFF) * ia) / 255;
                uint32_t na = a + (((dc >> 24) & 0xFF) * ia) / 255;
                crow[x] = Framebuffer::Pack((uint8_t)nr, (uint8_t)ng, (uint8_t)nb, (uint8_t)std::min<uint32_t>(255, na));
            }
        }
    }
    };
    auto draw = [&](auto palTag) {
        if (direct) rows(palTag, std::true_type());
        else rows(palTag, std::false_type());
    };
    if (pdata) draw(std::false_type());
    else draw(std::true_type());
}

bool _2DWorldBatch::HasPartialAlpha(Texture2D* texture) {
    if (!texture || !texture->HasColor()) return false;
    if (texture->partialAlpha >= 0) return texture->partialAlpha != 0;
    texture->partialAlpha = 0;
    for (size_t i = 0; i < size_t(texture->Width) * texture->Height; ++i) {
        const auto a = texture->Data ? texture->Data[i].A : texture->Alpha[i];
        if (a > 2 && a < 255) { texture->partialAlpha = 1; break; }
    }
    return texture->partialAlpha != 0;
}

Texture2D* _2DWorldBatch::GetTexture(SPRFrame* item) {
    if (item == nullptr) return nullptr;
    auto it = _TextureCache.find(item);
    if (it != _TextureCache.end()) return &it->second;
    item->DecodeIfRequired(); // decodes on first use
    Texture2D tex;
    tex.Width = item->Width;
    tex.Height = item->Height;
    if (item->HasColor()) { // FIX(sims) memory: palettised frame (see SPR.h)
        tex.Index = item->Index.data();
        tex.Alpha = item->Alpha.data();
        tex.Palette = item->PalColors;
    }
    tex.drawsUntilCoverage = 2;
    auto& res = _TextureCache[item];
    res = tex;
    return &res;
}

Texture2D* _2DWorldBatch::GetTexture(SPR2Frame* item) {
    if (item == nullptr) return nullptr;
    auto it = _TextureCache.find(item);
    if (it != _TextureCache.end()) return &it->second;
    item->DecodeIfRequired();
    Texture2D tex;
    tex.Width = item->Width;
    tex.Height = item->Height;
    tex.Data = item->PixelData.empty() ? nullptr : item->PixelData.data();
    if (tex.Data == nullptr && item->HasColor()) { // FIX(sims) memory: palettised frame (see SPR2.h)
        tex.Index = item->PalData.data();
        tex.Alpha = item->AlphaData.data();
        tex.Palette = item->PalColors;
        tex.ZeroAlphaRunBits = item->ZeroAlphaRunBits.empty() ? nullptr : item->ZeroAlphaRunBits.data();
    }
    tex.drawsUntilCoverage = 2;
    auto& res = _TextureCache[item];
    res = tex;
    return &res;
}

WorldTexture _2DWorldBatch::GetWorldTexture(SPR2Frame* item) {
    WorldTexture result;
    result.Pixel = GetTexture(item);
    if (item == nullptr) return result;
    auto it = _ZTextureCache.find(item);
    if (it == _ZTextureCache.end()) {
        Texture2D tex;
        if (!item->ZBufferData.empty() && item->Width > 0 && item->Height > 0) {
            tex.Width = item->Width;
            tex.Height = item->Height;
            tex.Alpha8 = item->ZBufferData.data();
        }
        it = _ZTextureCache.emplace(item, tex).first;
    }
    result.ZBuffer = (it->second.Alpha8 != nullptr) ? &it->second : nullptr;
    return result;
}

void _2DWorldBatch::ClearTextureCache() {
    // C# drops the GPU textures; ours are views onto the decoded frames, so just forget them.
    _TextureCache.clear();
    _ZTextureCache.clear();
    coveredRows.clear();
    coverageBytes = 0;
    ++TextureRevision;
}

}}}
