/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.LotView.Utils.DGRPRenderer (World/utils/DGRPRenderer.cs)
#include "world/utils/DGRPRenderer.h"
#include "world/utils/_2DWorldBatch.h"
#include "world/WorldState.h"
#include "world/PortableScene.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/DGRP.h"
#include "files/formats/iff/chunks/SPR2.h"
#include <climits>
#include <cmath>

namespace FSO { namespace LotView { namespace Utils {

using namespace FSO::Files::Formats::IFF::Chunks;
using FSO::LotView::Model::Direction;

float DGRPRenderer::RadianDirection() const {
    switch (_Direction) {
        case Direction::NORTH: return 0;
        case Direction::EAST: return (float)M_PI / 2;
        case Direction::SOUTH: return (float)M_PI;
        case Direction::WEST: return (float)M_PI * 1.5f;
        default: return 0;
    }
}

#if defined(__vita__) || defined(ODH_TEST_PORTABLE_PICK_BOUNDS)
// Conservative rejection only. Use the same offsets and rotation as
// ValidateSprite. A possible hit still needs the pixel and depth pass.
bool DGRPRenderer::MayCoverPick(WorldState& world, st::Vector2 origin, float x, float y, int radius) const {
    if (!_TextureDirty || !DrawGroup || !DrawGroup->ChunkParent) return true;
    auto* image = DrawGroup->GetImage(uint32_t(_Direction), uint32_t(world.Zoom()), uint32_t(world.Rotation()));
    if (!image) return true;
    const float rad = RadianDirection(), c = std::cos(rad), s = std::sin(rad);
    auto& space = world.WorldSpace;
    // Pad for truncation of projected and scrolled sprite coordinates.
    const float pad = float(radius) + 2.f;
    for (const auto& sprite : image->Sprites) {
        if (sprite.SpriteID >= DynamicSpriteBaseID &&
            sprite.SpriteID < uint32_t(DynamicSpriteBaseID) + NumDynamicSprites) {
            const auto bit = sprite.SpriteID - DynamicSpriteBaseID;
            const auto mask = bit < 64 ? DynamicSpriteFlags : DynamicSpriteFlags2;
            if (!(mask & (uint64_t{1} << (bit & 63)))) continue;
        }
        auto* chunk = DrawGroup->ChunkParent->Get<SPR2>(uint16_t(sprite.SpriteID));
        if (!chunk || chunk->AddedByPatch || sprite.SpriteFrameIndex >= chunk->Frames.size()) return true;
        const auto* frame = chunk->Frames[sprite.SpriteFrameIndex].get();
        if (!frame || !frame->HasEncodedHeader || !frame->EncodedWidth || !frame->EncodedHeight) return true;
        const float dx = sprite.ObjectOffset.X * (1.f / 16.f);
        const float dy = sprite.ObjectOffset.Y * (1.f / 16.f);
        const auto offset = space.GetScreenFromTile(st::Vector3(dx*c - dy*s, dx*s + dy*c,
                                                               sprite.ObjectOffset.Z * (1.f / 5.f)));
        const float left = origin.X + (space.CadgeWidth / 2.f + sprite.SpriteOffset.X + offset.X);
        const float top = origin.Y + (space.CadgeBaseLine - frame->EncodedHeight + sprite.SpriteOffset.Y + offset.Y);
        if (!(x < left - pad || y < top - pad || x > left + frame->EncodedWidth + pad ||
              y > top + frame->EncodedHeight + pad)) return true;
    }
    return false;
}
#endif

void DGRPRenderer::ValidateSprite(WorldState& world) {
    if (DrawGroup == nullptr) return;
    if (_Dirty) {
        if (_TextureDirty) {
            Items.clear();
            auto direction = (uint32_t)_Direction;

            /** Compute the direction **/
            auto image = DrawGroup->GetImage(direction, (uint32_t)world.Zoom(), (uint32_t)world.Rotation());
            if (image != nullptr) {
                for (auto& sprite : image->Sprites) {
                    // Inactive animation layers need no IFF read or decoded colour/depth planes.
                    // Changing either visibility mask invalidates Items in ObjectComponent.
                    if (sprite.SpriteID >= DynamicSpriteBaseID &&
                        sprite.SpriteID < uint32_t(DynamicSpriteBaseID) + NumDynamicSprites) {
                        const auto bit = sprite.SpriteID - DynamicSpriteBaseID;
                        const uint64_t mask = bit < 64 ? DynamicSpriteFlags : DynamicSpriteFlags2;
                        if ((mask & (uint64_t{1} << (bit & 63))) == 0) continue;
                    }
                    // C#: world._2D.GetWorldTexture(sprite) -> DGRPSprite.GetWorldTexture, which looks the SPR2 up in
                    // the DGRP's own iff (an SPR# yields no z-buffer and is skipped below, as in C#).
                    SPR2* spr2 = (DrawGroup->ChunkParent != nullptr) ? DrawGroup->ChunkParent->Get<SPR2>((uint16_t)sprite.SpriteID) : nullptr;
                    if (spr2 == nullptr || sprite.SpriteFrameIndex >= spr2->Frames.size()) continue;
                    auto texture = world._2D->GetWorldTexture(spr2->Frames[sprite.SpriteFrameIndex].get());
                    if (texture.Pixel == nullptr || texture.ZBuffer == nullptr) { continue; }

                    DGRPRendererItem entry; //do not use sprite pool for DGRP, since we can reliably remember our own sprites.
                    auto& item = entry.Sprite;
                    item.Pixel = texture.Pixel;
                    item.Depth = texture.ZBuffer;
                    if (texture.ZBuffer != nullptr) {
                        item.RenderMode = _2DBatchRenderMode::Z_BUFFER;
                        item.WorldPosition = st::Vector3(sprite.ObjectOffset.X, sprite.ObjectOffset.Y, sprite.ObjectOffset.Z);
                    } else {
                        item.RenderMode = _2DBatchRenderMode::NO_DEPTH;
                    }

                    item.SrcRect = st::Rectangle(0, 0, item.Pixel->Width, item.Pixel->Height);
                    item.DestRect = st::Rectangle(0, 0, item.Pixel->Width, item.Pixel->Height);
                    item.FlipHorizontally = sprite.Flip();

                    entry.DGRPSprite = &sprite;
                    Items.push_back(entry);
                }
            }

            _TextureDirty = false;
        }

        int maxX = INT_MIN, maxY = INT_MIN;
        int minX = INT_MAX, minY = INT_MAX;
        float rad = RadianDirection();
        float c = std::cos(rad), s = std::sin(rad);
        for (auto& entry : Items) {
            auto& sprite = entry.Sprite;
            auto dgrpSprite = entry.DGRPSprite;

            auto pxX = (world.WorldSpace.CadgeWidth / 2.0f) + dgrpSprite->SpriteOffset.X;
            auto pxY = (world.WorldSpace.CadgeBaseLine - sprite.Pixel->Height) + dgrpSprite->SpriteOffset.Y;

            st::Vector3 centerRelative(dgrpSprite->ObjectOffset.X * (1.0f / 16.0f), dgrpSprite->ObjectOffset.Y * (1.0f / 16.0f), dgrpSprite->ObjectOffset.Z * (1.0f / 5.0f));
            // Vector3.Transform(centerRelative, Matrix.CreateRotationZ(RadianDirection)) (row vector)
            centerRelative = st::Vector3(centerRelative.X * c - centerRelative.Y * s, centerRelative.X * s + centerRelative.Y * c, centerRelative.Z);

            auto pxOff = world.WorldSpace.GetScreenFromTile(centerRelative);

            sprite.DestRect.X = (int32_t)(pxX + pxOff.X);
            sprite.DestRect.Y = (int32_t)(pxY + pxOff.Y);

            if (sprite.DestRect.X < minX) minX = sprite.DestRect.X;
            if (sprite.DestRect.Y < minY) minY = sprite.DestRect.Y;
            if (sprite.DestRect.X + sprite.Pixel->Width > maxX) maxX = sprite.DestRect.X + sprite.Pixel->Width;
            if (sprite.DestRect.Y + sprite.Pixel->Height > maxY) maxY = sprite.DestRect.Y + sprite.Pixel->Height;

            // NOTE: faithful to C#: tile-space (x, y, z) * 3 is used directly as a world position, i.e. the tile y
            // offset lands in world Y (height) and z in world Z (depth axis) - unlike WorldSpace.GetWorldFromTile.
            sprite.WorldPosition = centerRelative * 3.0f;
            // Luminous sprites bypass room light; horizontal mirroring is independent.
            sprite.Room = ((dgrpSprite->Flags & DGRPSpriteFlags::Luminous) > 0 && Room != 65534 && Room != 65533) ? (uint16_t)65535 : Room;
        }
        if (Items.empty()) Bounding = st::Rectangle();
        else Bounding = st::Rectangle(minX, minY, maxX - minX, maxY - minY);

        _Dirty = false;
    }
}

bool DGRPRenderer::CaptureRaw(WorldState& world,bool authoredObject,std::vector<PortableRawSprite>& output) {
    if (!DrawGroup) return true;
    if (!DrawGroup->ChunkParent || !world.PortableScene) return false;
    const auto* image=DrawGroup->GetImage(uint32_t(_Direction),uint32_t(world.Zoom()),uint32_t(world.Rotation()));
    if (!image) return true;
    const float rad=RadianDirection(),c=std::cos(rad),s=std::sin(rad);
    output.reserve(image->Sprites.size());
    for (const auto& sprite:image->Sprites) {
        if (sprite.SpriteID>=DynamicSpriteBaseID && sprite.SpriteID<uint32_t(DynamicSpriteBaseID)+NumDynamicSprites) {
            const auto bit=sprite.SpriteID-DynamicSpriteBaseID;
            const uint64_t mask=bit<64?DynamicSpriteFlags:DynamicSpriteFlags2;
            if ((mask&(uint64_t{1}<<(bit&63)))==0) continue;
        }
        auto* chunk=DrawGroup->ChunkParent->Get<SPR2>(uint16_t(sprite.SpriteID));
        if (!chunk || sprite.SpriteFrameIndex>=chunk->Frames.size()) continue;
        auto* frame=chunk->Frames[sprite.SpriteFrameIndex].get();
        if (!frame) continue;
        auto asset=world.PortableScene->DescribeRawAsset(*chunk,*frame);
        if (!asset) return false;
        st::Vector3 center(sprite.ObjectOffset.X*(1.f/16.f),sprite.ObjectOffset.Y*(1.f/16.f),sprite.ObjectOffset.Z*(1.f/5.f));
        center=st::Vector3(center.X*c-center.Y*s,center.X*s+center.Y*c,center.Z);
        const auto pxOff=world.WorldSpace.GetScreenFromTile(center);
        PortableRawSprite raw;
        raw.Asset=std::move(asset);
        raw.X=int32_t(world.WorldSpace.CadgeWidth/2.f+sprite.SpriteOffset.X+pxOff.X);
        raw.BaseLine=world.WorldSpace.CadgeBaseLine;raw.SpriteOffsetY=sprite.SpriteOffset.Y;raw.ProjectionY=pxOff.Y;
        raw.Flip=sprite.Flip();raw.Rejected=PlacementRejected;
        raw.Fractional=authoredObject&&world.OriginalSpriteAntialiasing;
        raw.Opaque=authoredObject&&world.OriginalSpriteOpaqueCoverage;
        const auto room=((sprite.Flags&DGRPSpriteFlags::Luminous)>0&&Room!=65534&&Room!=65533)?uint16_t(65535):Room;
        world._2D->PrepareRawSprite(raw,center*3.f,room);
        output.push_back(std::move(raw));
    }
    return true;
}

bool DGRPRenderer::CaptureRawInstance(WorldState& world,bool authoredObject,PortableRawObjectInstance& output) {
    if (!DrawGroup) return true;
    if (!DrawGroup->ChunkParent || !world.PortableScene) return false;
    const auto* image=DrawGroup->GetImage(uint32_t(_Direction),uint32_t(world.Zoom()),uint32_t(world.Rotation()));
    if (!image) return true;
    auto& space=world.WorldSpace;
    const PortableSceneCollector::RawAppearanceKey key{image,uint32_t(_Direction),uint32_t(world.Rotation()),
        DynamicSpriteBaseID,NumDynamicSprites,space.CadgeWidth,space.CadgeBaseLine,
        space.TilePxWidthHalf,space.TilePxHeightHalf,space.OneUnitDistance};
    auto appearance=world.PortableScene->FindRawAppearance(key);
    if (!appearance) {
        auto built=std::make_shared<PortableRawAppearance>();
        built->reserve(image->Sprites.size());
        const float rad=RadianDirection(),c=std::cos(rad),s=std::sin(rad);
        for (const auto& sprite:image->Sprites) {
            auto* chunk=DrawGroup->ChunkParent->Get<SPR2>(uint16_t(sprite.SpriteID));
            if (!chunk || sprite.SpriteFrameIndex>=chunk->Frames.size()) continue;
            auto* frame=chunk->Frames[sprite.SpriteFrameIndex].get();
            if (!frame) continue;
            PortableRawAppearanceSprite item;
            if (sprite.SpriteID>=DynamicSpriteBaseID && sprite.SpriteID<uint32_t(DynamicSpriteBaseID)+NumDynamicSprites)
                item.DynamicBit=int(sprite.SpriteID-DynamicSpriteBaseID);
            item.Sprite.Asset=world.PortableScene->DescribeRawAsset(*chunk,*frame);
            // A missing raw asset is recorded; only an instance with this
            // layer visible must use the normal renderer fallback.
            st::Vector3 center(sprite.ObjectOffset.X*(1.f/16.f),sprite.ObjectOffset.Y*(1.f/16.f),sprite.ObjectOffset.Z*(1.f/5.f));
            center=st::Vector3(center.X*c-center.Y*s,center.X*s+center.Y*c,center.Z);
            const auto pxOff=space.GetScreenFromTile(center);
            item.Sprite.X=int32_t(space.CadgeWidth/2.f+sprite.SpriteOffset.X+pxOff.X);
            item.Sprite.BaseLine=space.CadgeBaseLine;item.Sprite.SpriteOffsetY=sprite.SpriteOffset.Y;
            item.Sprite.ProjectionY=pxOff.Y;item.Sprite.Flip=sprite.Flip();
            item.DepthPosition=center*3.f;
            item.Luminous=(sprite.Flags&DGRPSpriteFlags::Luminous)>0;
            built->push_back(std::move(item));
        }
        appearance=std::move(built);
        world.PortableScene->RememberRawAppearance(key,appearance);
    }
    output.Appearance=std::move(appearance);
    output.Flags=DynamicSpriteFlags;output.Flags2=DynamicSpriteFlags2;
    for (const auto& item:*output.Appearance)
        if (output.Active(item) && !item.Sprite.Asset) return false;
    world._2D->PrepareRawInstance(output,Room,PlacementRejected,
        authoredObject&&world.OriginalSpriteOpaqueCoverage,authoredObject&&world.OriginalSpriteAntialiasing);
    return true;
}

void DGRPRenderer::Draw(WorldState& world, bool authoredObject) {
    ValidateSprite(world);
    for (auto& item : Items) {
        item.Sprite.PlacementRejected = PlacementRejected;
        item.Sprite.OriginalFractionalObject = authoredObject && world.OriginalSpriteAntialiasing;
        item.Sprite.OriginalOpaqueObject = authoredObject && world.OriginalSpriteOpaqueCoverage;
        world._2D->Draw(&item.Sprite);
    }
}

bool DGRPRenderer::HasPartialAlpha() const {
    for (const auto& item : Items)
        if (_2DWorldBatch::HasPartialAlpha(item.Sprite.Pixel)) return true;
    return false;
}

}}}
