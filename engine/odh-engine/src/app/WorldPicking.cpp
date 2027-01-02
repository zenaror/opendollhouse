/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — see WorldPicking.h
#include "app/WorldPicking.h"
#include "app/Canvas.h"
#include "world/utils/InteractionHighlight.h"
#include <unordered_set>
#include "world/World.h"
#include "world/utils/AvatarRasterOffset.h"
#include "world/model/Blueprint.h"
#include "world/components/ObjectComponent.h"
#include "world/components/AvatarComponent.h"
#include "vitaboy/SimAvatar.h"
#include <cmath>
#include <limits>
#include <vector>
#include <algorithm>

namespace simapp {

using namespace FSO::LotView;

static FSO::Vitaboy::WorldCamera MakeProjectionCamera(World& world, st::Vector2 pixelOffset) {
    // identical to World::DrawAvatarComponents (src/world/World.cpp)
    auto& State = world.State;
    auto& ws = State.WorldSpace;
    FSO::Vitaboy::WorldCamera cam;
    cam.Zoom = (FSO::Vitaboy::WorldZoom)(int)State.Zoom();
    cam.Rotation = State.Rotation();
    cam.CenterTile = State.CenterTile();
    cam.ViewDimensions = st::Vector2(ws.WorldPxWidth, ws.WorldPxHeight);
    cam.PreciseZoom = 1.0f;
    auto so = ws.GetScreenOffset();
    auto c = ws.GetScreenFromTile(State.CenterTile());
    st::Vector2 unrounded(-c.X + ws.WorldPxWidth / 2.0f - ws.CadgeWidth / 2.0f, -c.Y + ws.WorldPxHeight / 2.0f - ws.CadgeBaseLine);
    switch (State.Rotation()) {
        case WorldRotation::TopLeft: unrounded.Y += ws.TilePxHeightHalf; break;
        case WorldRotation::TopRight: unrounded.X -= ws.TilePxWidthHalf; break;
        case WorldRotation::BottomRight: unrounded.Y -= ws.TilePxHeightHalf; break;
        case WorldRotation::BottomLeft: unrounded.X += ws.TilePxWidthHalf; break;
    }
    cam.PixelOffset = so - unrounded + pixelOffset;
    return cam;
}

FSO::Vitaboy::WorldCamera MakeAvatarCamera(World& world) {
    return MakeProjectionCamera(world, AvatarRasterOffset(world.State));
}

st::Vector2 TileToScreen(World& world, const st::Vector3& tile) {
    auto cam = MakeProjectionCamera(world, st::Vector2(1.0f, 0.0f));
    auto p = cam.ProjectTile(tile);
    return st::Vector2(p.X, p.Y);
}

PickResult PickObjectAt(World& world, const Framebuffer* lastFrame, int displayX, int displayY, int displayRadius, int displayScale) {
    PickResult best;
    auto bp = world.GetBlueprint();
    if (bp == nullptr) return best;
    auto& state = world.State;
    auto batch = state._2D;
    const int x = displayX / displayScale;
    const int y = displayY / displayScale;
    const int radius = (displayRadius + displayScale - 1) / displayScale;
    const int n = 2 * radius + 1;
    // Each scene texel covers a block of display pixels. Rank the nearest
    // pixel inside the block so lowering the scene resolution keeps the
    // same tolerance and preserves the pointer's position within the block.
    const auto displayDistance = [displayScale](int texel, int pointer) {
        const int first = texel * displayScale;
        return std::abs(pointer - std::clamp(pointer, first, first + displayScale - 1));
    };
    const float INF = std::numeric_limits<float>::infinity();
    const float EPS = 0.75f; // world units (a tile is 3)

#if defined(__vita__) || defined(ODH_TEST_PORTABLE_EDIT_SCENE)
    // The GPU does not populate Frame.Depth. Sample the opaque architecture
    // covering just the pick square. Objects and avatars use the ordinary
    // hit pass below. No GPU readback or full-screen software replay.
    std::vector<float> occlusion;
    if (PortableEditScene && !lastFrame && state.BuildMode() > 0) {
        auto packet = world.PortableFrame();
        if (packet && packet->ArchitectureSprites) {
            occlusion.assign(size_t(n) * n, INF);
            for (const auto& sprite : *packet->ArchitectureSprites) {
                if (!sprite.HasDepth || sprite.DepthPerRow != 0 ||
                    sprite.ImageIndex >= packet->Images.size()) continue;
                const auto& ref = packet->Images[sprite.ImageIndex];
                if (!ref || !ref->has_pixels()) continue;
                const auto& image = *ref;
                const int left = sprite.X - x + radius, top = sprite.Y - y + radius;
                const int right = std::min(n, left + image.width);
                const int bottom = std::min(n, top + image.height);
                if (left >= n || top >= n || right <= 0 || bottom <= 0) continue;
                for (int j = std::max(0, top); j < bottom; ++j) {
                    for (int i = std::max(0, left); i < right; ++i) {
                        const size_t k = size_t(j - top) * image.width + (i - left);
                        if (!(image.rgba[k] >> 24)) continue;
                        float z = sprite.BackDepth;
                        if (k < image.depth.size()) z += (255 - image.depth[k]) * sprite.Step;
                        auto& nearest = occlusion[size_t(j) * n + i];
                        nearest = std::min(nearest, z);
                    }
                }
            }
        }
    }
#endif
    auto frameDepth = [&](int px, int py) -> float {
#if defined(__vita__) || defined(ODH_TEST_PORTABLE_EDIT_SCENE)
        // Like the software framebuffer, do not occlude outside the viewport.
        if (!occlusion.empty() && px >= 0 && py >= 0 &&
            px < state.WorldSpace.WorldPxWidth && py < state.WorldSpace.WorldPxHeight)
            return occlusion[size_t(py - y + radius) * n + (px - x + radius)];
#endif
        if (lastFrame == nullptr || px < 0 || py < 0 || px >= lastFrame->Width || py >= lastFrame->Height) return INF;
        return lastFrame->Depth[(size_t)py * lastFrame->Width + px];
    };
    int bestDist = 1 << 30;
    float bestDepth = INF;
    auto consider = [&](int16_t id, bool avatar, const float* depth) {
        // depth: n*n world depths (INF = not covered)
        int nearDist = 1 << 30; float nearDepth = INF;
        for (int yy = 0; yy < n; yy++) for (int xx = 0; xx < n; xx++) {
            float d = depth[yy * n + xx];
            if (!(d < INF)) continue;
            int px = x - radius + xx, py = y - radius + yy;
            if (d > frameDepth(px, py) + EPS) continue; // hidden behind something drawn in the frame
            const int dist = std::max(displayDistance(px, displayX), displayDistance(py, displayY));
            if (dist > displayRadius) continue;
            if (dist < nearDist || (dist == nearDist && d < nearDepth)) { nearDist = dist; nearDepth = d; }
        }
        if (nearDist == (1 << 30)) return;
        if (nearDist < bestDist || (nearDist == bestDist && nearDepth < bestDepth)) {
            bestDist = nearDist; bestDepth = nearDepth;
            best.ObjectID = id; best.IsAvatar = avatar; best.Depth = nearDepth; best.Distance = nearDist;
        }
    };

    // ---- objects: OBJID pass through the 2D batch ----
    Framebuffer pick(n, n);
    auto oldTarget = batch->Target;
    auto oldScroll = batch->GetScroll();
    const bool oldIDMode = batch->OBJIDMode;
    auto pxOffset = state.WorldSpace.GetScreenOffset();
    pxOffset = st::Vector2(-pxOffset.X, -pxOffset.Y);
    batch->Target = &pick;
    // Keep the input mask independent of the unfiltered display coverage.
    batch->OBJIDMode |= state.OriginalSpriteOpaqueCoverage;
    batch->SetScroll(st::Vector2(pxOffset.X + (float)(x - radius), pxOffset.Y + (float)(y - radius)));
    for (auto obj : bp->Objects) {
        if (obj == nullptr || obj->Level > state.Level() || !obj->Visible || obj->DGRP == nullptr) continue;
        if (obj->ObjectID <= 0) continue;
        auto tilePosition = obj->DrawPosition();
        if (tilePosition.X < -2043 && tilePosition.Y < -2043) continue; // out of world
        auto oPx = state.WorldSpace.GetScreenFromTile(tilePosition);
#if defined(__vita__) || defined(ODH_TEST_PORTABLE_PICK_BOUNDS)
        if (PortablePickBounds && !lastFrame && state.BuildMode() == 0 && !state.RenderingThumbnail) {
            if (!obj->PreparePick(state, oPx, pxOffset.X + x, pxOffset.Y + y, radius)) continue;
        } else
#endif
            obj->ValidateSprite(state);
        auto b = obj->Bounding();
        // quick reject on the sprite bounds (world pixels)
        float wx = pxOffset.X + x, wy = pxOffset.Y + y;
        if (b.Width > 0 && b.Height > 0) {
            float bx0 = b.X + oPx.X - radius, by0 = b.Y + oPx.Y - radius;
            if (wx < bx0 || wy < by0 || wx > bx0 + b.Width + 2 * radius || wy > by0 + b.Height + 2 * radius) continue;
        }
        pick.Clear(0);
        batch->Begin(state.Camera());
        batch->OffsetPixel(oPx);
        batch->OffsetTile(tilePosition);
        batch->SetObjID(obj->ObjectID);
        obj->Draw(state);
        batch->End();
        consider(obj->ObjectID, false, pick.Depth.data());
    }
    batch->Target = oldTarget;
    batch->OBJIDMode = oldIDMode;
    batch->SetScroll(oldScroll);

    // ---- avatars: Vitaboy rasterizer into the same window ----
    if (!bp->Avatars.empty()) {
        auto cam = MakeAvatarCamera(world);
        cam.PixelOffset = st::Vector2(cam.PixelOffset.X - (float)(x - radius), cam.PixelOffset.Y - (float)(y - radius));
        // NDC depth <-> world depth (affine, as World::DrawAvatarComponents)
        st::Vector3 p0(0, 0, 0), p1(30, 7, 50);
        float d0 = state.Camera()->Depth(p0), d1 = state.Camera()->Depth(p1);
        const auto viewProjectionViewport = cam.ViewProjectionViewport();
        float n0 = FSO::Vitaboy::Transform(p0, viewProjectionViewport).Z;
        float n1 = FSO::Vitaboy::Transform(p1, viewProjectionViewport).Z;
        float a = (n1 - n0) / (d1 - d0), bb = n0 - a * d0;
        std::vector<uint8_t> color((size_t)n * n * 4, 0);
        std::vector<float> z((size_t)n * n, 1.0f), wd((size_t)n * n);
        auto* scratch = world.AvatarRasterScratch();
        for (auto ava : bp->Avatars) {
            if (ava == nullptr || ava->Avatar == nullptr || !ava->Visible) continue;
            auto pos = ava->DrawPosition();
            if (pos.X < -2043 && pos.Y < -2043) continue;
            if (ava->Level > state.Level()) continue;
            std::fill(z.begin(), z.end(), 1.0f);
            FSO::Vitaboy::Framebuffer fb(n, n, color.data());
            FSO::Vitaboy::ZBuffer zb(n, n, z.data());
            FSO::Vitaboy::AvatarDrawOptions opt;
            opt.Cull = FSO::Vitaboy::AvatarCullMode::None; // thin limbs: accept either side
            FSO::Vitaboy::DrawAvatar(fb, zb, viewProjectionViewport, *ava->Avatar, pos, ava->RadianDirection, opt, scratch);
            for (int i = 0; i < n * n; i++) wd[(size_t)i] = (z[(size_t)i] >= 1.0f) ? INF : (z[(size_t)i] - bb) / a;
            consider(ava->ObjectID, true, wd.data());
        }
    }
    return best;
}

void DrawObjectHover(World& world, const Framebuffer& scene, Canvas& destination,
        Framebuffer& mask, const std::vector<int16_t>& ids) {
    auto bp=world.GetBlueprint();
    if(!bp || ids.empty() || scene.Width!=destination.Width || scene.Height!=destination.Height)return;
    auto& state=world.State;auto batch=state._2D;
    const std::unordered_set<int16_t> wanted(ids.begin(),ids.end());
    std::vector<FSO::LotView::Components::ObjectComponent*> parts;
    auto scroll=state.WorldSpace.GetScreenOffset();scroll=st::Vector2(-scroll.X,-scroll.Y);
    int x0=scene.Width,y0=scene.Height,x1=0,y1=0;
    for(auto object:bp->Objects) {
        if(!object || !wanted.count(object->ObjectID) || !object->Visible ||
           object->Level>state.Level() || object->CutawayHidden() || !object->DGRP)continue;
        const auto position=object->DrawPosition();
        if(position.X < -2043 && position.Y < -2043)continue;
        object->ValidateSprite(state);
        const auto pixel=state.WorldSpace.GetScreenFromTile(position);const auto bounds=object->Bounding();
        x0=std::min(x0,int(std::floor(pixel.X+bounds.X-scroll.X)));
        y0=std::min(y0,int(std::floor(pixel.Y+bounds.Y-scroll.Y)));
        x1=std::max(x1,int(std::ceil(pixel.X+bounds.Right()-scroll.X)));
        y1=std::max(y1,int(std::ceil(pixel.Y+bounds.Bottom()-scroll.Y)));
        parts.push_back(object);
    }
    x0=std::max(0,x0);y0=std::max(0,y0);x1=std::min<int32_t>(scene.Width,x1);y1=std::min<int32_t>(scene.Height,y1);
    if(parts.empty() || x0>=x1 || y0>=y1)return;
    mask.Resize(x1-x0,y1-y0);mask.Clear(0);
    struct Restore {
        FSO::LotView::Utils::_2DWorldBatch* batch;Framebuffer* target;st::Vector2 scroll;
        ~Restore(){batch->Target=target;batch->SetScroll(scroll);}
    } restore{batch,batch->Target,batch->GetScroll()};
    batch->Target=&mask;batch->SetScroll(st::Vector2(scroll.X+x0,scroll.Y+y0));
    batch->Begin(state.Camera());
    for(auto object:parts) {
        const auto position=object->DrawPosition();
        batch->OffsetPixel(state.WorldSpace.GetScreenFromTile(position));batch->OffsetTile(position);
        batch->SetObjID(object->ObjectID);object->Draw(state);
    }
    batch->End();
    for(int y=0;y<mask.Height;++y)for(int x=0;x<mask.Width;++x) {
        const auto source=size_t(y)*mask.Width+x,dest=size_t(y+y0)*scene.Width+x+x0;
        destination.Px[dest]=FSO::LotView::Utils::InteractionHighlightPixel(destination.Px[dest],
            scene.Depth[dest],mask.Color[source],mask.Depth[source]);
    }
}

}
