/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.LotView.World (World/World.cs)
#include "world/World.h"
#include "common/VitaLotTrace.h"
#include "world/utils/MosaicDepth.h"
#include "world/utils/AvatarRasterOffset.h"
#include "vitaboy/AvatarRenderer.h"
#include "vitaboy/SimAvatar.h"
#include "vitaboy/content/TS1AvatarProvider.h"
#include "world/components/AvatarComponent.h"
#include "world/components/TerrainComponent.h"
#include "world/utils/TriangleRaster.h"
#include "common/TS1/TS1Random.h"
#include "common/TS1/TS1AvatarSourceView.h"
#include "common/TS1/TS1VisualLighting.h"
#include "simantics/model/VMArchitectureTerrain.h"
#include <cmath>
#include <limits>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <array>
#include <new>
#include <optional>
#include <type_traits>

namespace FSO { namespace LotView {

using namespace FSO::LotView::Model;

World::World(int32_t width, int32_t height) : State((float)width, (float)height, this) {
    /**
     * Setup world state, this object acts as a facade
     * to world objects as well as providing various
     * state settings for the world and helper functions
     */
    State._2D = &_2DBatch;
    HasInit = HasInitGPU && HasInitBlueprint;
}

World::~World() {}

FSO::Vitaboy::AvatarDrawScratch* World::AvatarRasterScratch() {
    if (!_AvatarScratch) _AvatarScratch.reset(new (std::nothrow) FSO::Vitaboy::AvatarDrawScratch);
    return _AvatarScratch.get();
}

bool World::CenterTo(Components::EntityComponent* component) {
    // Same room exclusions as both pinned World.CenterTo implementations.
    if (!component || component->Room == 0 || component->Room == 65531 || component->Level < 1) return false;
    auto position = component->DrawPosition(); // includes terrain and live container placement
    if (position.X < -2043 && position.Y < -2043) return false;
    if (auto avatar = dynamic_cast<Components::AvatarComponent*>(component)) {
        // Use the same animated bone/world transform as the avatar renderer.
        // A component without a bound pose can still focus its real origin.
        auto skeleton = avatar->Avatar ? avatar->Avatar->Skeleton : nullptr;
        if (auto pelvis = skeleton ? skeleton->GetBone("PELVIS") : nullptr) {
            auto offset = FSO::Vitaboy::Transform(pelvis->AbsolutePosition,
                FSO::Vitaboy::Matrix::CreateRotationY(float(M_PI - avatar->RadianDirection)));
            position = position + st::Vector3(offset.X / 3.f, offset.Z / 3.f, offset.Y / 3.f);
        }
    }
    if (!std::isfinite(position.X) || !std::isfinite(position.Y) || !std::isfinite(position.Z)) return false;
    // Native orthographic equivalent of Project2DCenterTile: intersect the
    // target's screen projection with z=0. This preserves terrain/pose height,
    // every current zoom and rotation, without a fixed handheld offset.
    auto center = State.WorldSpace.GetTileFromScreen(State.WorldSpace.GetScreenFromTile(position));
    if (!std::isfinite(center.X) || !std::isfinite(center.Y)) return false;
    State.CenterTile(center);
    if (State.Level() != component->Level) State.Level(component->Level);
    return true;
}

void World::InitBlueprint(FSO::LotView::Model::Blueprint* blueprint) {
    this->Blueprint = blueprint;
    State.AltitudeBlueprint = blueprint; // TS1(sims)
    _2DWorld.Init(blueprint);
    _PortableSceneFailed=false;
    if (_PortableCollector) _PortableCollector->Invalidate();

    HasInitBlueprint = true;
    HasInit = HasInitGPU && HasInitBlueprint;
    if (blueprint == nullptr) return;
    State.InvalidateWorldSize();
    // C# gets these from the WorldState setters run in World.Initialize; make sure every layer and the room
    // lights are generated for the first frame.
    blueprint->Damage.push_back(BlueprintDamage(BlueprintDamageType::ZOOM));
    blueprint->Damage.push_back(BlueprintDamage(BlueprintDamageType::LIGHTING_CHANGED));
    blueprint->Damage.push_back(BlueprintDamage(BlueprintDamageType::SCROLL));
}

void World::InvalidateZoom() {
    if (Blueprint == nullptr) { return; }

    // C# clears the texture cache after notifying objects; our DGRP renderers hold texture pointers, so
    // clear first and let the invalidated renderers re-fetch them.
    State._2D->ClearTextureCache();
    for (auto item : Blueprint->Objects) {
        item->OnZoomChanged(State);
    }
    Blueprint->Damage.push_back(BlueprintDamage(BlueprintDamageType::ZOOM));
}

void World::InvalidatePreciseZoom() {
    if (Blueprint == nullptr) { return; }
    Blueprint->Damage.push_back(BlueprintDamage(BlueprintDamageType::PRECISE_ZOOM));
}

void World::InvalidateRotation() {
    if (Blueprint == nullptr) { return; }

    // Decoded SPR2 frames belong to the current zoom, not the camera angle.
    // In the native renderer the object commands are rebuilt below, while
    // their immutable images remain valid until a zoom/texture reset.
    if (!RetainPortableRotationTextures || !_PortableCollector || !_LastPortableDraw ||
        !PortableSceneSupported())
        State._2D->ClearTextureCache();
    for (auto item : Blueprint->Objects) {
        item->OnRotationChanged(State);
    }
    Blueprint->Damage.push_back(BlueprintDamage(BlueprintDamageType::ROTATE));
}

void World::InvalidateScroll() {
    if (Blueprint == nullptr) { return; }

    for (auto item : Blueprint->Objects) {
        item->OnScrollChanged(State);
    }
    Blueprint->Damage.push_back(BlueprintDamage(BlueprintDamageType::SCROLL));
}

void World::InvalidateFloor() {
    if (Blueprint == nullptr) { return; }
    Blueprint->Damage.push_back(BlueprintDamage(BlueprintDamageType::LEVEL_CHANGED));
}

void World::Scroll(const st::Vector2& dir) {
    st::Vector2 basis[2];
    GetScrollBasis(basis);
    State.CenterTile(State.CenterTile() + basis[0] * dir.X + basis[1] * dir.Y);
}

void World::GetScrollBasis(st::Vector2 output[2]) {
    switch (State.Rotation()) {
        case WorldRotation::TopLeft:
            output[1] = st::Vector2(2, 2);
            output[0] = st::Vector2(1, -1);
            break;
        case WorldRotation::TopRight:
            output[1] = st::Vector2(2, -2);
            output[0] = st::Vector2(-1, -1);
            break;
        case WorldRotation::BottomRight:
            output[1] = st::Vector2(-2, -2);
            output[0] = st::Vector2(-1, 1);
            break;
        case WorldRotation::BottomLeft:
            output[1] = st::Vector2(-2, 2);
            output[0] = st::Vector2(1, 1);
            break;
    }
    int multiplier = ((1 << (3 - int(ViewZoom()))) * 3) / 2;
    output[0] = output[0] * (float)multiplier;
    output[1] = output[1] * (float)multiplier;
}

void World::Update() {
    // STUB(3ds): ScrollAnchor follows an avatar's pelvis bone (needs the Vitaboy skeleton); smooth zoom is
    // a GPU scale effect (PreciseZoom) and is not ported.
}

void World::PreDraw() {
    //bound the scroll so we can't see gray space.
    float boundfactor = 0.5f;
    switch (ViewZoom()) {
        case WorldZoom::Near: boundfactor = 1.20f; break;
        case WorldZoom::Medium: boundfactor = 1.05f; break;
        default: break;
    }
    boundfactor *= (Blueprint != nullptr) ? Blueprint->Width : 64;
    auto off = 0.5f * ((Blueprint != nullptr) ? Blueprint->Width : 64);
    auto tile = State.CenterTile();
    tile = st::Vector2(std::min(boundfactor + off, std::max(off - boundfactor, tile.X)), std::min(boundfactor + off, std::max(off - boundfactor, tile.Y)));
    // TS1(sims): FreeSims' bounds (up to 1.2 lot widths past the edge at near zoom) suit TSO, where the
    // neighbouring terrain surrounds the lot. A TS1 lot ends at its backdrop (the road and sidewalk are floor tiles inside the
    // lot), so the view centre stays a few tiles inside the lot: the street along the
    // edge stays reachable, the empty space beyond it is never more than about half the screen.
    if (TS1ScrollBounds && Blueprint != nullptr && State.WorldSpace.WorldPxWidth > 0) {
        // the tile under the middle of the screen (CenterTile sits CadgeBaseLine pixels off it)
        st::Vector2 mid(State.WorldSpace.WorldPxWidth / 2.0f, State.WorldSpace.WorldPxHeight / 2.0f);
        auto shown = State.WorldSpace.GetTileAtPosWithScroll(mid) - State.CenterTile() + tile;
        float m = (ViewZoom() == WorldZoom::Far) ? 6.0f : (ViewZoom() == WorldZoom::Medium ? 4.0f : 3.0f);
        float w = (float)Blueprint->Width, h = (float)Blueprint->Height;
        st::Vector2 clamped(std::min(w - m, std::max(m, shown.X)), std::min(h - m, std::max(m, shown.Y)));
        tile = tile + (clamped - shown);
    }
    if (FreeCenter || DesktopCameraConstrained) tile = State.CenterTile();
    if (tile != State.CenterTile()) State.CenterTile(tile);

    if (HasInit == false || Blueprint == nullptr) { return; }
    State._2D->PreciseZoom = State.PreciseZoom();
    _2DWorld.ClearColor = ClearColor;
    const auto& light = Blueprint->VisualLight;
    if (!State.RenderingThumbnail && light.Enabled && light.Period >= 0 && light.Period < 4) {
        // DVD 004AABCD selects the clear color, then packs it at 0049F21B.
        static constexpr uint8_t shades[] = {0x73, 0x40, 0x1a, 0x40};
        const auto shade = shades[light.Period];
        auto color = st::Color(shade, shade, shade);
        if (Blueprint->Terrain && Blueprint->Terrain->DarkType == Components::TerrainType::TS1Cloud)
            color = st::Color(0x14, 0x14, 0x8c);
        _2DWorld.ClearColor = Common::TS1::PresentVisual565(color, 32).PackedValue();
    }
    State.OutsideColor = Blueprint->OutsideColor;
    State.TerrainPeriod = State.RenderingThumbnail ? 0 :
        (Blueprint->VisualLight.Enabled ? Blueprint->VisualLight.Period : -1);
#if defined(__vita__)
    namespace trace = FSO::Common::VitaLotTrace;
    const auto objectUpdateStart = trace::Enabled ? trace::Now() : 0;
#endif
    for (auto ent : Blueprint->Objects) {
        ent->Update(State);
    }
#if defined(__vita__)
    if (trace::Enabled) trace::Current.PreDraw.ObjectUpdates += trace::Now() - objectUpdateStart;
    trace::PhaseTimer world2DTime(trace::Current.PreDraw.World2D);
#endif

    //For all the tiles in the dirty list, re-render them
    _2DWorld.PreDraw(State);
}

void World::EnablePortableScene(bool enabled) {
    if (enabled && !_PortableCollector) {
        _2DWorld.ReleaseSoftwareLayers();
        try { _PortableCollector = std::make_unique<PortableSceneCollector>(); }
        catch (const std::bad_alloc&) { _PortableSceneFailed=true; }
    }
    else if (!enabled && _PortableCollector) {
        _PortableCollector.reset();
        _PortableFrameProduced = false;
        _2DWorld.ReleaseSoftwareLayers();
        _LastPortableDraw = false;
    }
}

void World::SetPortableWarmPayloads(std::shared_ptr<const FSO::Files::VitaSpritePayloadCache> payloads,
        std::shared_ptr<const std::vector<PortableRawSprite>> loadingSprites) {
#if defined(ODH_VITA_TERRAIN_STRIPS)
    if (PortableSceneCollector::PrepareZoomGround && _PortableCollector && Blueprint &&
        _PortableFrameProduced && PresentationScale==1 && payloads)
        _PortableCollector->WarmZoomGround(State, *Blueprint, _2DWorld.ClearColor);
#endif
    if (_PortableCollector) _PortableCollector->SetWarmSpritePayloads(std::move(payloads),std::move(loadingSprites));
}

bool World::PortableSceneSupported() const {
    const char* reason = _PortableSceneFailed ? "allocation" :
        State.RenderingThumbnail ? "thumbnail" :
        State.DrawRoofs ? "roofs" : AvatarDrawHook ? "avatar-hook" : nullptr;
    if (reason) {
#if defined(__vita__)
        if (_PortableCollector && _ReportedPortableFallback!=reason)
            std::printf("[portable-gpu] fallback reason=%s\n", reason);
        _ReportedPortableFallback=_PortableCollector?reason:nullptr;
        _ReportedCensorObject=-1;
#endif
        return false;
    }
    if (!Blueprint || State.PortableNativeCensor) {
#if defined(__vita__)
        _ReportedPortableFallback=nullptr;_ReportedCensorObject=-1;
#endif
        return true;
    }
    const auto censored = std::find_if(Blueprint->Avatars.begin(), Blueprint->Avatars.end(),
        [](auto* avatar){return avatar && avatar->Visible && avatar->CensorFlags;});
    if (censored == Blueprint->Avatars.end()) {
#if defined(__vita__)
        _ReportedPortableFallback=nullptr;_ReportedCensorObject=-1;
#endif
        return true;
    }
#if defined(__vita__)
    if (_PortableCollector && _ReportedCensorObject!=(*censored)->ObjectID)
        std::printf("[portable-gpu] fallback reason=censor avatar=%d flags=%d level=%d\n",
        int((*censored)->ObjectID), int((*censored)->CensorFlags), int((*censored)->Level));
    _ReportedPortableFallback=nullptr;_ReportedCensorObject=_PortableCollector?(*censored)->ObjectID:-1;
#endif
    return false;
}

void World::Draw(Framebuffer& target, bool retain) {
    if (target.Width != (int32_t)State.WorldSpace.WorldPxWidth || target.Height != (int32_t)State.WorldSpace.WorldPxHeight) {
        State.SetDimensions(st::Vector2((float)target.Width, (float)target.Height));
        InvalidateScroll();
        if (Blueprint != nullptr) Blueprint->Damage.push_back(BlueprintDamage(BlueprintDamageType::PRECISE_ZOOM)); // buffer size changed
    }
    FrameCounter++;
    _PortableFrameProduced = false;
    // The first portable candidate retains the level and its moving avatars.
    // Full-roof views, save pictures and censor effects still use the complete
    // software renderer until their GPU passes are available.
    const bool portable = _PortableCollector && PortableSceneSupported();
    if (_LastPortableDraw && !portable) _2DWorld.Invalidate();
    if (portable && !_LastPortableDraw) {
        std::fill(target.Color.begin(),target.Color.end(),0);
        std::fill(target.Depth.begin(),target.Depth.end(),std::numeric_limits<float>::infinity());
    }
    State.PortableScene = portable ? _PortableCollector.get() : nullptr;
    struct ClearPortableState {
        WorldState& State;
        ~ClearPortableState() { State.PortableScene = nullptr; }
    } clearPortable{State};
    _LastPortableDraw = portable;
    const auto drawFrame = [&] {
#if defined(__vita__)
    namespace trace = FSO::Common::VitaLotTrace;
    const auto preDrawStart = trace::Enabled ? trace::Now() : 0;
#endif
    PreDraw();
#if defined(__vita__)
    const auto rasterStart = trace::Enabled ? trace::Now() : 0;
    if (trace::Enabled) trace::Current.WorldPreDraw += rasterStart - preDrawStart;
#endif
    if (HasInit == false) { target.Clear(ClearColor); return; }
    InternalDraw(target, retain && !AvatarDrawHook);
#if defined(__vita__)
    if (trace::Enabled) trace::Current.WorldRaster += trace::Now() - rasterStart;
#endif
    };
    try { drawFrame(); }
    catch (const std::bad_alloc&) {
        if (!portable) throw;
        _PortableCollector.reset();
        State.PortableScene = nullptr;
        _PortableSceneFailed = true;
        _PortableFrameProduced = _LastPortableDraw = false;
        _2DWorld.Invalidate();
        std::fprintf(stderr,"[portable-gpu] world allocation failed, returning to software\n");
        drawFrame();
    }
}

static FSO::Vitaboy::WorldCamera LotAvatarCamera(WorldState& state, const Framebuffer& target) {
    auto& ws = state.WorldSpace;
    FSO::Vitaboy::WorldCamera cam;
    cam.Zoom = (FSO::Vitaboy::WorldZoom)(int)state.Zoom();
    cam.Rotation = state.Rotation();
    cam.CenterTile = state.CenterTile();
    cam.ViewDimensions = st::Vector2((float)target.Width, (float)target.Height);
    cam.PreciseZoom = 1.0f;
    // align with the 2D placement: GetScreenOffset() rounds the scroll; the 3D camera does not.
    // Object sprites hang off GetScreenFromTile(pos) + GetScreenOffset() + (CadgeWidth/2, CadgeBaseLine) - rotAdj,
    // The camera puts the same point at (W/2,H/2) + GetScreenFromTile(pos - center).
    auto so = ws.GetScreenOffset();
    auto c = ws.GetScreenFromTile(state.CenterTile());
    st::Vector2 unrounded(-c.X + ws.WorldPxWidth / 2.0f - ws.CadgeWidth / 2.0f, -c.Y + ws.WorldPxHeight / 2.0f - ws.CadgeBaseLine);
    switch (state.Rotation()) {
        case WorldRotation::TopLeft: unrounded.Y += ws.TilePxHeightHalf; break;
        case WorldRotation::TopRight: unrounded.X -= ws.TilePxWidthHalf; break;
        case WorldRotation::BottomRight: unrounded.Y -= ws.TilePxHeightHalf; break;
        case WorldRotation::BottomLeft: unrounded.X += ws.TilePxWidthHalf; break;
    }
    cam.PixelOffset = so - unrounded + AvatarRasterOffset(state);

    return cam;
}

static st::Rectangle CensorMeshBounds(Components::AvatarComponent& actor, const FSO::Vitaboy::Matrix& projection);

static st::Rectangle LotCensorBounds(WorldState& state, const Framebuffer& target,
    Components::AvatarComponent& actor, const FSO::Vitaboy::WorldCamera& cam,
    const FSO::Vitaboy::Matrix& world, st::Rectangle fallback) {
    const int pad = (1 << int(cam.Zoom)) / 2;
    auto censorCamera = cam;
    censorCamera.PixelOffset = cam.PixelOffset - AvatarRasterOffset(state);
    const auto parts = CensorMeshBounds(actor,world*censorCamera.ViewProjectionViewport());
    if (parts.Width > 0 && parts.Height > 0) {
        // The effect viewport sits three pixels higher at the far zoom.
        fallback = {parts.X, parts.Y - 3*pad, parts.Width, parts.Height};
    } else if (fallback.Width <= 0 || fallback.Height <= 0) return {};
    const int left = std::max<int32_t>(0,fallback.Left()-pad), right = std::min(target.Width,fallback.Right()+pad);
    const int top = std::max<int32_t>(0,fallback.Top()+2*pad), bottom = std::min(target.Height,fallback.Bottom()+4*pad);
    return {left,top,right-left,bottom-top};
}

static st::Rectangle MosaicBounds(const Framebuffer& target, Model::Blueprint& blueprint,
    WorldState& state, const FSO::Vitaboy::WorldCamera& cam) {
    st::Rectangle combined;
    for (auto* actor : blueprint.Avatars) {
        if (!actor || !actor->Avatar || !actor->Avatar->Skeleton || !actor->Visible ||
            !actor->CensorFlags || actor->Level != 1) continue;
        const auto position = actor->DrawPosition();
        if (position.X < -2043 && position.Y < -2043) continue;
        const auto world = FSO::Vitaboy::Matrix::CreateRotationY(float(M_PI - actor->RadianDirection)) *
            FSO::Vitaboy::Matrix::CreateTranslation(FSO::Vitaboy::WorldCamera::GetWorldFromTile(position));
        const auto next = LotCensorBounds(state,target,*actor,cam,world,{});
        if (next.Width <= 0 || next.Height <= 0) continue;
        if (combined.Width <= 0) { combined = next; continue; }
        const int x = std::min(combined.Left(),next.Left()), y = std::min(combined.Top(),next.Top());
        combined = {x,y,std::max(combined.Right(),next.Right())-x,std::max(combined.Bottom(),next.Bottom())-y};
    }
    return combined;
}

void World::InternalDraw(Framebuffer& target, bool retain) {
    State._2D->OutputDepth = true;
    if (State.PortableScene && State.PortableScene->Active()) {
        if (DrawAvatars) DrawAvatarComponents(target,LotAvatarCamera(State,target),nullptr);
        State.PortableScene->Finish();
        _PortableFrameProduced = true;
        State._2D->OutputDepth = false;
        return;
    }
    // World2D fills the whole target from its composite of the static layers (FSO_CPP, see World2D.h)
    if (DrawAvatars && Blueprint && !Blueprint->Avatars.empty()) {
        const auto camera = LotAvatarCamera(State,target);
        std::optional<MosaicDepth> capture;
        if (State.CharacterDetail >= 0 && !State.RenderingThumbnail && State.Level() == 1 &&
            Blueprint->Terrain && Blueprint->Terrain->OriginalGridWidth() == 64) {
            const auto area = MosaicBounds(target,*Blueprint,State,camera);
            if (area.Width > 0 && area.Height > 0) {
                const int zoom = int(camera.Zoom);
                const int rotation = int(State.Rotation());
                constexpr int cornerY[] = {0,64,128,64};
                const auto offset = State.WorldSpace.GetScreenOffset();
                const auto origin = Utils::TileProjectionOrigin(State,{-offset.X,-offset.Y});
                capture.emplace(area,zoom,rotation,int(std::lround(origin.Y)) - cornerY[rotation] * (4 << zoom));
            }
        }
        auto* depth = capture ? &*capture : nullptr;
        _2DWorld.Draw(State,target,retain,depth);
        DrawAvatarComponents(target,camera,depth);
    } else {
        _2DWorld.Draw(State,target,retain);
    }
    if (AvatarDrawHook) AvatarDrawHook(*this, target);
    State._2D->OutputDepth = false;
}

}}

namespace FSO { namespace LotView {

// World3D.DrawAfter2D / _3DWorldBatch: avatars are drawn by the Vitaboy software rasterizer
// (src/vitaboy/AvatarRenderer) with the same colour buffer and depth test as the 2D world.
// The 2D batch stores depth as -viewZ in world units (utils/WorldCamera.h); the avatar renderer uses the
// XNA NDC depth of WorldCamera View*Projection. Both are affine in view z, so the buffer is converted
// at the boundary (2 sample points give the affine map), then avatars test/write NDC depth.
static void BindAvatarSourceView(WorldState& state, int width, int height) {
    using namespace Common::TS1;
    auto& frame = state.AvatarSourceFrame;
    frame.Bound = false;
    const int zoom = int(state.Zoom()), quarter = int(state.Rotation());
    if (zoom < 1 || zoom > 3 || quarter < 0 || quarter > 3) return;
    const auto origin = Utils::TileProjectionOrigin(state);
    constexpr int cornerX[] = {0, 64, 0, -64};
    constexpr int cornerY[] = {0, 64, 128, 64};
    AvatarSourceViewInput input{width, height, zoom,
        int(std::lround(origin.X)) - cornerX[quarter] * (8 << zoom),
        int(std::lround(origin.Y)) - cornerY[quarter] * (4 << zoom), quarter};
    if (!OriginalAvatarView(input, frame.View)) return;
    // Source world swaps the native ground-plane axes before its VIEW.
    for (int row = 0; row < 3; ++row) {
        const int sourceRow = 2 - row;
        for (int col = 0; col < 3; ++col) frame.NativeNormalToView[3 * row + col] = frame.View[4 * sourceRow + col];
    }
    frame.Quarter = quarter;
    frame.Bound = true;
}

static bool BuildActorRig(const Blueprint& blueprint, const WorldState& state,
                          Components::AvatarComponent& actor, const st::Vector3& visual,
                          Common::TS1::AvatarLightingSnapshot& rig) {
    using namespace Common::TS1;
    const auto& input = blueprint.AvatarLight;
    const auto pos = actor.LogicalPosition;
    const int x = pos.TileX(), y = pos.TileY();
    if (!state.AvatarSourceFrame.Bound || actor.MaterialFlags.Any() || actor.IsPet ||
        actor.DisplayFlags != Components::AvatarDisplayFlags::Normal || pos.Level < 1 || pos.Level > 2 ||
        !input.Terrain || x < 1 || y < 1 || x >= blueprint.Width - 1 || y >= blueprint.Height - 1) return false;
    const int fixedX = pos.x, fixedY = pos.y;
    const auto lightSlot = [&](int sampleX, int sampleY) {
        const int tileX = sampleX / 16, tileY = sampleY / 16;
        return blueprint.VisualLight.Sample(tileX, tileY, sampleX & 15, sampleY & 15, pos.Level,
            blueprint.LightingSegments(tileX, tileY, pos.Level)) - VisualLighting::FirstKey;
    };
    const int slot = lightSlot(fixedX, fixedY);
    if (slot < 0 || size_t(slot) >= input.Factors.size()) return false;
    std::array<int, 4> quad;
    auto frame = state.AvatarSourceFrame;
    if (!std::isfinite(visual.X) || !std::isfinite(visual.Y) || visual.X < 0 || visual.Y < 0 ||
        visual.X >= blueprint.Width || visual.Y >= blueprint.Height) return false;
    const int visualX = int(std::lrint(visual.X * 16)), visualY = int(std::lrint(visual.Y * 16));
    if (!input.Terrain->GetTS1HeightQuad(visualX / 16, visualY / 16, quad)) return false;
    // Terrain samples use fixed coordinates. Keep the animated model's horizontal
    // origin continuous for point-light range and use the source story offset.
    frame.ActorPosition = AvatarOriginalGroundPosition(visualY, visualX, quad);
    frame.ActorPosition.X = visual.Y * 3.f;
    frame.ActorPosition.Z = visual.X * 3.f;
    frame.ActorPosition += AvatarOriginalStoryOffset(pos.Level, frame.Quarter);
    auto& transition = actor.LightingTransition;
    transition.Apply(input.Factors[size_t(slot)], state.AvatarLightClockMs);
    const auto intensity = transition.Value(state.AvatarLightClockMs);
    frame.AmbientRGBA = AvatarOriginalAmbientRGBA(intensity, 0.f, 1.f);
    std::array<st::Vector3, 6> lamps;
    size_t lampCount = 0;
    // The original locates nearby lamps from the model origin on this story.
    // Its raw room lookup rejects split tiles even when the scalar lookup succeeds.
    const int lampSlot = lightSlot(int(std::lrint(frame.ActorPosition.Z / .1875f)),
                                  int(std::lrint(frame.ActorPosition.X / .1875f)));
    if (lampSlot >= 0 && (lampSlot & 1) == 0 && size_t(lampSlot / 2) < input.Rooms.size()) {
        const auto& anchors = input.Rooms[size_t(lampSlot / 2)].Lamps;
        for (const auto& a : anchors) {
            if (lampCount == lamps.size()) break;
            if (input.Terrain->GetTS1HeightQuad(a.FixedX / 16, a.FixedY / 16, quad))
                lamps[lampCount++] = AvatarOriginalLampPosition(a.FixedY, a.FixedX, quad);
        }
    }
    return BuildAvatarLightingSnapshot(input.SharedLights, lamps.data(), lampCount, frame, intensity, rig);
}

void World::DrawAvatarComponents(Framebuffer& target) {
    DrawAvatarComponents(target,LotAvatarCamera(State,target),nullptr);
}

namespace {
struct PortableAvatarDigest {
    uint64_t Value=14695981039346656037ull;
    template<class T> void Add(const T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        const auto* bytes=reinterpret_cast<const unsigned char*>(&value);
        for (size_t i=0;i<sizeof(T);++i) { Value^=bytes[i];Value*=1099511628211ull; }
    }
    void Position(const st::Vector3& position) { Add(position.X);Add(position.Y);Add(position.Z); }
};

std::pair<uint64_t,uint64_t> PortableAvatarVersions(FSO::Vitaboy::Avatar& avatar,
        const FSO::Vitaboy::Matrix& projection, const FSO::Vitaboy::AvatarDrawOptions& options,
        const st::Vector3& position,float direction,int level) {
    using FSO::Vitaboy::Matrix;
    static_assert(sizeof(Matrix)==16*sizeof(float));
    PortableAvatarDigest context,pose;
    context.Add(projection);context.Add(options.DepthScale);context.Add(options.DepthOffset);
    context.Add(level);context.Add(options.OriginalMaterials);context.Add(options.CullOffscreen);
    context.Add(options.Tint.R);context.Add(options.Tint.G);context.Add(options.Tint.B);context.Add(options.Tint.A);
    context.Add(reinterpret_cast<uintptr_t>(&avatar));
    context.Add(avatar.Bindings.size());
    for (const auto& binding:avatar.Bindings) {
        context.Add(reinterpret_cast<uintptr_t>(binding.get()));
        if (!binding) continue;
        context.Add(reinterpret_cast<uintptr_t>(binding->Mesh));
        context.Add(reinterpret_cast<uintptr_t>(binding->Texture));
        const auto& material=binding->OriginalMaterial;
        context.Add(material.Mode);context.Add(material.SpecialBlend);
        context.Add(material.Flags.A);context.Add(material.Flags.B);context.Add(material.Flags.C);
        context.Add(material.Ambient);context.Add(material.Diffuse);
        context.Add(material.Specular);context.Add(material.Emissive);
    }
    context.Add(options.OriginalLighting!=nullptr);
    if (const auto* rig=options.OriginalLighting) {
        context.Add(rig->Enabled);context.Add(rig->Ambient);context.Add(rig->Count);
        for (size_t i=0;i<std::min(rig->Count,rig->Lights.size());++i) {
            context.Position(rig->Lights[i].ToLight);context.Add(rig->Lights[i].Diffuse);
        }
    }
    pose.Position(position);pose.Add(direction);
    const auto& bones=avatar.SkelBones();pose.Add(bones.size());
    for (const auto& bone:bones) pose.Add(bone);
    return {context.Value,pose.Value};
}
}

void World::DrawAvatarComponents(Framebuffer& target, const FSO::Vitaboy::WorldCamera& cam,
                                 MosaicDepth* capture) {
    if (Blueprint == nullptr || Blueprint->Avatars.empty()) return;
#if defined(__vita__)
    static const bool debugWorld=std::getenv("WORLD_DEBUG")!=nullptr;
    namespace trace=FSO::Common::VitaLotTrace;
    trace::PhaseTimer avatarTime(trace::Current.AvatarDraw);
#else
    const bool debugWorld=std::getenv("WORLD_DEBUG")!=nullptr;
#endif
    State.AvatarSourceFrame.Bound = false;
    if (State.OriginalAvatarLighting && State.CharacterDetail >= 0 &&
        !State.RenderingThumbnail && Blueprint->AvatarLight.ResourceReady)
        BindAvatarSourceView(State, target.Width, target.Height);
    // ndc = a * depth + b. FSO_CPP: instead of converting the whole depth buffer to NDC and back (2 passes over the
    // frame), the avatar renderer writes depth * (1/a) - b/a, i.e. the world's own depth space.
    st::Vector3 p0(0, 0, 0), p1(30, 7, 50);
    float d0 = State.Camera()->Depth(p0), d1 = State.Camera()->Depth(p1);
    const auto viewProjectionViewport = cam.ViewProjectionViewport();
    float n0 = FSO::Vitaboy::Transform(p0, viewProjectionViewport).Z;
    float n1 = FSO::Vitaboy::Transform(p1, viewProjectionViewport).Z;
    float a = (n1 - n0) / (d1 - d0), b = n0 - a * d0;

    FSO::Vitaboy::Framebuffer fb(target.Width, target.Height, reinterpret_cast<uint8_t*>(target.Color.data()));
    FSO::Vitaboy::ZBuffer zb(target.Width, target.Height, target.Depth.data());
    auto* scratch = AvatarRasterScratch();
    using CensorRegion = std::pair<Components::AvatarComponent*, st::Rectangle>;
    std::vector<CensorRegion> censorRegions;
    const bool originalCensor = State.CharacterDetail >= 0 && !State.RenderingThumbnail;
    const bool cachedPoses=State.PortableScene && State.PortablePoseBudget;
    // The platform may prepare visible meshes independently of the software
    // renderer. Its batch reads only captured values and prepared assets; UI,
    // VM, and content caches stay owned by the calling game thread.
    const bool publishReadModel=State.PortableScene && PublishAvatarReadModel;
    const bool platformPoses=State.PortableScene && PoseBatch && !publishReadModel;
    std::shared_ptr<PortableAvatarReadModel> readModel;
    if (publishReadModel) {
        readModel=std::make_shared<PortableAvatarReadModel>();
        readModel->BoundedPoses=bool(cachedPoses);
        readModel->ExactVersions=State.PortableSnapshotVersions;
        // The Vita renderer has a wider visible area at near zoom and can
        // refresh more non-priority actors, as in the reference native motor.
        readModel->OtherPoseCap=State.Zoom()==WorldZoom::Far?4:6;
    }
    using PoseDecision=PortableSceneCollector::AvatarPose;
    struct PoseSlot {
        int32_t Identity;
        uint64_t Context, Pose;
        st::Vector3 Position;
        bool Priority;
        PoseDecision Decision;
        size_t Input;
    };
    std::vector<PoseSlot> poseSlots;
    std::vector<PortablePoseInput> poseInputs;
    std::array<int32_t,2> nearby{{-1,-1}};
    if (cachedPoses && State.PortablePriorityAvatar>=0) {
        Components::AvatarComponent* selected=nullptr;
        for (auto* avatar:Blueprint->Avatars)
            if (avatar && avatar->ObjectID==State.PortablePriorityAvatar) { selected=avatar;break; }
        if (selected) {
            const auto position=selected->DrawPosition();
            std::array<float,2> nearest{{9.f,9.f}};
            for (auto* avatar:Blueprint->Avatars) {
                if (!avatar || avatar==selected || !avatar->Visible || avatar->Level!=selected->Level) continue;
                const auto other=avatar->DrawPosition();
                const float dx=position.X-other.X,dy=position.Y-other.Y,distance=dx*dx+dy*dy;
                if (distance<nearest[0]) {
                    nearest[1]=nearest[0];nearby[1]=nearby[0];nearest[0]=distance;nearby[0]=avatar->ObjectID;
                } else if (distance<nearest[1]) { nearest[1]=distance;nearby[1]=avatar->ObjectID; }
            }
        }
    }
    for (auto ava : Blueprint->Avatars) {
        if (ava == nullptr || ava->Avatar == nullptr || !ava->Visible) continue;
        if (State.PortableScene) {
            const auto point = cam.ProjectTile(ava->DrawPosition());
            const float margin = cam.TilePxWidth()*3.f;
            if (point.X < -margin || point.X > target.Width + margin ||
                point.Y < -margin || point.Y > target.Height + margin) continue;
        }
        if(State.CharacterDetail>=0) {
            ava->Avatar->ApplyOriginalMaterialFlags(ava->MaterialFlags);
            ava->Avatar->ApplyOriginalCharacterDetail(State.CharacterDetail,false);
        }
        auto pos = ava->DrawPosition();
        if (pos.X < -2043 && pos.Y < -2043) continue; // out of world
        if (ava->Level > State.Level()) continue;
        // The DVD Shadows option changes object masks without darkening the
        // floor at a Sim's anchor, including during a shared animated pose.
        if (DrawAvatarShadows && !State.OriginalAvatarLighting && !State.PortableScene) {
            st::Vector3 receiver(pos.X, pos.Y, (ava->Level - 1) * 2.95f);
            receiver.Z += ava->AltitudeAt(receiver, 0.5f);
            DrawAvatarShadow(target, receiver, 0.3f);
        }
        FSO::Vitaboy::AvatarDrawOptions opt;
        opt.OriginalMaterials=State.CharacterDetail>=0;
#if defined(__vita__)
        opt.CullOffscreen = trace::AvatarBounds;
#endif
        opt.DepthScale = 1.0f / a;
        opt.DepthOffset = -b / a;
        opt.PortableCapture = State.PortableScene;
        opt.PortableOwner = ava->ObjectID;
        if (State._2D->AmbientLight != nullptr) opt.Tint = State._2D->AmbientLight[ava->Room];
        if (opt.Tint.A == 0) opt.Tint = st::Color::White();
        Common::TS1::AvatarLightingSnapshot rig;
        if (State.AvatarSourceFrame.Bound && BuildActorRig(*Blueprint, State, *ava, pos, rig))
            opt.OriginalLighting = &rig;
        const bool nativeCensor=State.PortableScene && State.PortableNativeCensor && ava->CensorFlags;
        if (nativeCensor) {
            const auto world=FSO::Vitaboy::Matrix::CreateRotationY(float(M_PI-ava->RadianDirection)) *
                FSO::Vitaboy::Matrix::CreateTranslation(FSO::Vitaboy::WorldCamera::GetWorldFromTile(pos));
            st::Rectangle bounds;
            if (!(ava->CensorFlags & 128) && ava->Avatar->Skeleton)
                bounds=LotCensorBounds(State,target,*ava,cam,world,{});
            // A missing or full-body volume is covered by the actual retained
            // mesh bounds when building the native scene.
            State.PortableScene->SubmitCensor({ava->ObjectID,bounds.X,bounds.Y,bounds.Width,bounds.Height,
                std::max(2,int(std::lround(cam.TilePxWidth()/24.f)))});
        }
        const bool priority=nativeCensor || ava->ObjectID==State.PortablePriorityAvatar ||
            ava->ObjectID==nearby[0] || ava->ObjectID==nearby[1];
        std::pair<uint64_t,uint64_t> versions{};
        size_t firstTriangle=0;
        if (platformPoses || publishReadModel) {
            auto decision=PoseDecision::Build;
            if ((cachedPoses || publishReadModel) && !(publishReadModel && readModel->ExactVersions)) {
                versions=PortableAvatarVersions(*ava->Avatar,viewProjectionViewport,opt,pos,ava->RadianDirection,ava->Level);
                if (!publishReadModel)
                    decision=State.PortableScene->PlanAvatar(ava->ObjectID,versions.first,versions.second,pos,priority,true);
            }
            if (!publishReadModel)
                poseSlots.push_back({ava->ObjectID,versions.first,versions.second,pos,priority,decision,poseInputs.size()});
            if (decision==PoseDecision::Build) {
                PortablePoseInput snapshot;
                snapshot.Object=ava->ObjectID;
                snapshot.Width=target.Width;
                snapshot.Height=target.Height;
                snapshot.Position=pos;
                snapshot.Direction=ava->RadianDirection;
                snapshot.Projection=viewProjectionViewport;
                snapshot.DepthScale=opt.DepthScale;
                snapshot.DepthOffset=opt.DepthOffset;
                snapshot.Tint=opt.Tint;
                snapshot.OriginalMaterials=opt.OriginalMaterials;
                if (opt.OriginalLighting) snapshot.Lighting=*opt.OriginalLighting;
                snapshot.Bones=ava->Avatar->SkelBones();
                snapshot.Bindings.reserve(ava->Avatar->Bindings.size());
                for (const auto& binding:ava->Avatar->Bindings)
                    if (binding) snapshot.Bindings.push_back({binding->Mesh,binding->Texture,binding->OriginalMaterial,
                        binding->MeshOwner,binding->TextureOwner});
                if (publishReadModel) {
                    PortableAvatarReadModel::Actor actor;
                    actor.Pose=std::move(snapshot);
                    actor.ContextVersion=versions.first;actor.PoseVersion=versions.second;actor.Priority=priority;
                    if (readModel->ExactVersions) {
                        actor.Identity=reinterpret_cast<uintptr_t>(ava->Avatar);
                        actor.Level=ava->Level;actor.CullOffscreen=opt.CullOffscreen;
                        actor.BindingIdentities.reserve(ava->Avatar->Bindings.size());
                        for (const auto& binding:ava->Avatar->Bindings)
                            actor.BindingIdentities.push_back(reinterpret_cast<uintptr_t>(binding.get()));
                    }
                    readModel->Actors.push_back(std::move(actor));
                } else poseInputs.push_back(std::move(snapshot));
            }
            continue;
        }
        if (cachedPoses) {
            versions=PortableAvatarVersions(*ava->Avatar,viewProjectionViewport,opt,pos,ava->RadianDirection,ava->Level);
            size_t triangles=0;
            if (State.PortableScene->ReuseAvatar(ava->ObjectID,versions.first,versions.second,pos,priority,triangles)) {
#if defined(__vita__)
                if(trace::Enabled){++trace::Current.Avatars;trace::Current.AvatarTriangles+=triangles;}
#endif
                continue;
            }
            firstTriangle=State.PortableScene->TriangleCount();
        }
        const auto recordDepth = [](void* context, int32_t x, int32_t y, float value) {
            static_cast<MosaicDepth*>(context)->WriteAvatar(x,y,value);
        };
        auto r = FSO::Vitaboy::DrawAvatar(fb, zb, viewProjectionViewport, *ava->Avatar, pos, ava->RadianDirection,
            opt, scratch, capture ? +recordDepth : nullptr, capture);
        if (cachedPoses)
            State.PortableScene->SaveAvatar(ava->ObjectID,versions.first,versions.second,pos,priority,firstTriangle);
#if defined(__vita__)
        if(trace::Enabled){
            ++trace::Current.Avatars;
            trace::Current.AvatarTriangles+=r.TrianglesDrawn;
            trace::Current.AvatarPixels+=r.Pixels;
        }
#endif
        if (r.Pixels > 0) _2DWorld.MarkDynamic(r.MinX, r.MinY, r.MaxX + 1, r.MaxY + 1);
        if (!State.PortableScene && ava->CensorFlags != 0) {
            if (originalCensor && r.TrianglesDrawn > 0)
                censorRegions.emplace_back(ava, st::Rectangle(r.MinX, r.MinY, r.MaxX-r.MinX, r.MaxY-r.MinY));
            else if (!originalCensor && r.Pixels > 0)
                DrawCensor(target, ava, cam, r.MinX, r.MinY, r.MaxX, r.MaxY, nullptr);
        }
        if (debugWorld) printf("avatar #%d at %.2f,%.2f,%.2f: %d/%d tris, %d px, bounds %d,%d-%d,%d\n", ava->ObjectID, pos.X, pos.Y, pos.Z,
                                          r.TrianglesDrawn, r.Triangles, r.Pixels, r.MinX, r.MinY, r.MaxX, r.MaxY);
    }
    if (publishReadModel) State.PortableScene->SetAvatarReadModel(std::move(readModel));
    if (platformPoses) {
        std::vector<PortablePoseOutput> outputs(poseInputs.size());
        if (!poseInputs.empty()) PoseBatch(poseInputs,outputs);
        // Preserve painter and atlas insertion order, regardless of the
        // order in which native workers finish their actors.
        for (const auto& slot:poseSlots) {
            size_t count=0;
            if (slot.Decision==PoseDecision::Build) {
                const auto first=State.PortableScene->TriangleCount();
                const auto& output=outputs.at(slot.Input);
                for (const auto& triangle:output.Triangles)
                    if (triangle.Image) State.PortableScene->SubmitTriangle(*triangle.Image,triangle.Command);
                if (cachedPoses)
                    State.PortableScene->SaveAvatar(slot.Identity,slot.Context,slot.Pose,slot.Position,slot.Priority,first,true);
                count=State.PortableScene->TriangleCount()-first;
            } else {
                count=State.PortableScene->AppendAvatar(slot.Identity,slot.Decision);
            }
#if defined(__vita__)
            if (trace::Enabled) { ++trace::Current.Avatars; trace::Current.AvatarTriangles+=count; }
#else
            (void)count;
#endif
        }
    }
    // The PC overlay samples the finished world and all Sims at each pixel.
    for (const auto& [actor, bounds] : censorRegions)
        DrawCensor(target, actor, cam, bounds.X, bounds.Y, bounds.Right(), bounds.Bottom(), capture);
}

static st::Rectangle CensorMeshBounds(Components::AvatarComponent& actor,
                                     const FSO::Vitaboy::Matrix& projection) {
    using namespace FSO::Vitaboy;
    auto& avatar = *actor.Avatar;
    auto* content = FSO::Content::TS1::TS1AvatarContent::Get();
    if (!avatar.Skeleton->RootBone || !content->EnsureInit()) return {};
    auto* suit = content->BCF.GetAppearance(avatar.Skeleton->Name == "child" ? "child-censor" : "adult-censor");
    if (!suit || suit->Type != 1) return {};

    // A full-body flag selects all the authored censor volumes.
    const auto mask = (actor.CensorFlags & 128) ? 127 : actor.CensorFlags;
    const auto& bones = avatar.SkelBones();
    float left = std::numeric_limits<float>::infinity(), top = left, right = -left, bottom = -left;
    for (const auto& entry : suit->Bindings) {
        const auto& binding = entry.RealBinding;
        if (!entry.HasRealBinding || !(mask & binding.CensorFlags)) continue;
        const auto mesh = content->AvatarMeshes.GetShared(binding.MeshName);
        if (!mesh) return {};
        mesh->Prepare(avatar.Skeleton->RootBone);
        for (const auto& vertex : mesh->VertexBuffer) {
            const size_t bone = size_t(vertex.Parameters.X);
            if (bone >= bones.size()) continue;
            auto p = Transform(vertex.Position, bones[bone]);
            const size_t blend = size_t(vertex.Parameters.Y);
            const float weight = vertex.Parameters.Z;
            if (weight != 0 && blend < bones.size())
                p = p * (1.0f-weight) + Transform(vertex.BvPosition, bones[blend]) * weight;
            p = Transform(p, projection);
            left = std::min(left, p.X); right = std::max(right, p.X);
            top = std::min(top, p.Y); bottom = std::max(bottom, p.Y);
        }
    }
    if (!(right > left && bottom > top)) return {};
    // The authored censor bounds use integer pixel coordinates and an
    // exclusive upper edge, independently of the avatar raster samples.
    const int x = int(left), y = int(top);
    return {x, y, int(right + 0.999)-x, int(bottom + 0.999)-y};
}

static void DrawDepthMosaic(Framebuffer& target, st::Rectangle rect, int block,
                            float depthAtAnchor, float anchorY, float depthPerRow, uint64_t random,
                            const MosaicDepth* capture, const st::Vector3& anchor) {
    using namespace FSO::Common::TS1;
    // The DVD repeats the first block's row-depth sequence in each block row.
    std::array<float,8> rowDepths;
    for (int row = 0; row < block; ++row)
        rowDepths[row] = depthAtAnchor + (rect.Y + row - anchorY)*depthPerRow;
    std::array<int,8> sourceRows;
    const bool source = capture && capture->Plane(anchor,rect.Top(),block,sourceRows);
    const auto eligible = [&](int x,int y,int row,size_t i) {
        if (source && capture->Contains(x,y)) {
            const int depth = capture->Codes[capture->Index(x,y)];
            if (depth != MosaicDepth::Unknown) return depth > sourceRows[row];
        }
        return target.Depth[i] > rowDepths[row];
    };
    for (int by = rect.Y; by < rect.Bottom(); by += block) {
        const int endY = std::min<int32_t>(by + block, rect.Bottom());
        for (int bx = rect.X; bx < rect.Right(); bx += block) {
            const int endX = std::min<int32_t>(bx + block, rect.Right());
            unsigned red = 0, green = 0, blue = 0, count = 0;
            for (int y = by; y < endY; ++y) for (int x = bx; x < endX; ++x) {
                const size_t i = size_t(y)*target.Width + x;
                if (!eligible(x,y,y-by,i)) continue;
                const uint32_t value = target.Color[i];
                // Sample the original surface precision before taking the mean.
                red += value & 0xf8;
                green += (value >> 8) & 0xfc;
                blue += (value >> 16) & 0xf8;
                ++count;
            }
            if (!count) continue;
            const auto channel = [&](unsigned sum) {
                return std::clamp(int(sum/count) + int(RandomStep(random)&15) - 8, 0, 255);
            };
            const int r = channel(red), g = channel(green), b = channel(blue);
            const auto average = PresentVisual565(st::Color(r,g,b,255), 32);
            const auto pixel = Framebuffer::Pack(average.R,average.G,average.B,average.A);
            for (int y = by; y < endY; ++y) for (int x = bx; x < endX; ++x) {
                const size_t i = size_t(y)*target.Width + x;
                if (eligible(x,y,y-by,i)) target.Color[i] = pixel;
            }
        }
    }
}

// TS1 actions supply a part mask or a full-body flag. The desktop pass uses
// authored bounds and scene depth. The handheld pass keeps its cheaper boxes.
void World::DrawCensor(Framebuffer& target, Components::AvatarComponent* ava, const FSO::Vitaboy::WorldCamera& cam, int minX, int minY, int maxX, int maxY, const MosaicDepth* capture) {
    auto skel = ava->Avatar->Skeleton;
    if (skel == nullptr) return;
    const auto pos = ava->DrawPosition();
    const auto origin = FSO::Vitaboy::WorldCamera::GetWorldFromTile(pos);
    const auto world = FSO::Vitaboy::Matrix::CreateRotationY(float(M_PI-ava->RadianDirection)) *
                       FSO::Vitaboy::Matrix::CreateTranslation(origin);
    if (State.CharacterDetail >= 0 && !State.RenderingThumbnail) {
        const int block = 1 << int(cam.Zoom);
        const auto bounds = LotCensorBounds(State,target,*ava,cam,world,{minX,minY,maxX-minX,maxY-minY});
        if (bounds.Width <= 0 || bounds.Height <= 0) return;
        const auto* pelvis = skel->GetBone("PELVIS");
        const auto anchor = pelvis ? FSO::Vitaboy::Transform(pelvis->AbsolutePosition,world) : origin;
        const auto screen = cam.ProjectWorld(anchor);
        const auto above = anchor + st::Vector3(0,1,0);
        const auto camera = State.Camera();
        const float depth = camera->Depth(anchor);
        const float slope = (camera->Depth(above)-depth)/(cam.ProjectWorld(above).Y-screen.Y);
        _2DWorld.MarkDynamic(bounds.Left(),bounds.Top(),bounds.Right(),bounds.Bottom());
        DrawDepthMosaic(target,bounds,block,depth,screen.Y,slope,
                        uint64_t(State.AvatarLightClockMs) ^ uint64_t(ava->ObjectID),pelvis ? capture : nullptr,anchor);
        return;
    }
    float tpw = State.WorldSpace.TilePxWidth;
    int block = std::max(2, (int)(tpw / 10.0f));             // mosaic cell: ~3 / 6 / 12 px at far / medium / near
    auto mosaic = [&](int x0, int y0, int x1, int y1) {
        x0 = std::max(0, x0); y0 = std::max(0, y0); x1 = std::min<int32_t>(target.Width - 1, x1); y1 = std::min<int32_t>(target.Height - 1, y1);
        _2DWorld.MarkDynamic(x0, y0, x1 + 1, y1 + 1);
        // cells aligned to the box so they move with the Sim
        for (int by = y0; by <= y1; by += block) for (int bx = x0; bx <= x1; bx += block) {
            int ex = std::min(x1, bx + block - 1), ey = std::min(y1, by + block - 1);
            uint32_t r = 0, g = 0, b = 0, n = 0;
            for (int y = by; y <= ey; y++) for (int x = bx; x <= ex; x++) {
                uint32_t c = target.Color[(size_t)y * target.Width + x];
                r += c & 0xFF; g += (c >> 8) & 0xFF; b += (c >> 16) & 0xFF; n++;
            }
            if (n == 0) continue;
            uint32_t avg = (r / n) | ((g / n) << 8) | ((b / n) << 16) | 0xFF000000u;
            for (int y = by; y <= ey; y++) for (int x = bx; x <= ex; x++) target.Color[(size_t)y * target.Width + x] = avg;
        }
    };
    if (ava->CensorFlags & 128) { mosaic(minX, minY, maxX, maxY); return; }
    static const struct { int bit; const char* bone; float half; } parts[] = {
        { 1, "PELVIS", 0.16f }, { 2, "SPINE2", 0.15f }, { 4, "HEAD", 0.13f },
        { 8, "L_HAND", 0.08f }, { 16, "R_HAND", 0.08f }, { 32, "L_FOOT", 0.08f }, { 64, "R_FOOT", 0.08f },
    };
    for (auto& p : parts) {
        if ((ava->CensorFlags & p.bit) == 0) continue;
        auto bone = skel->GetBone(p.bone);
        if (bone == nullptr && p.bit == 2) bone = skel->GetBone("SPINE1");
        if (bone == nullptr) continue;
        auto w = FSO::Vitaboy::Transform(bone->AbsolutePosition, world);
        auto s = cam.ProjectWorld(w);
        int cx = (int)std::lround(s.X), cy = (int)std::lround(s.Y);
        if (cx < 0 || cy < 0 || cx >= target.Width || cy >= target.Height) continue;
        if (State.Camera()->Depth(w) - 1.5f > target.Depth[(size_t)cy * target.Width + cx]) continue; // hidden
        int h = std::max(3, (int)std::lround(p.half * tpw));
        // whole cells, centred
        h = ((2 * h + block - 1) / block) * block / 2;
        mosaic(cx - h, cy - h, cx + h - 1, cy + h - 1);
    }
}

// Lightweight avatar shadow for the simplified presentation. The visible
// floor plane under the avatar is darkened with a soft circular falloff.
void World::DrawAvatarShadow(Framebuffer& target, const st::Vector3& tilePos, float radius) {
    auto& ws = State.WorldSpace;
    auto K = Utils::TileProjectionOrigin(State);
    auto c = ws.GetScreenFromTile(tilePos);
    float cx = c.X + K.X, cy = c.Y + K.Y;
    float ax = radius * ws.TilePxWidthHalf * 1.41421f, ay = radius * ws.TilePxHeightHalf * 1.41421f;
    auto cam = State.Camera();
    float d0 = cam->Depth(WorldSpace::GetWorldFromTile(tilePos));
    // depth gradient of the floor plane per screen pixel (camera depth is linear)
    auto tx = ws.GetTileFromScreen(st::Vector2(1, 0)), ty = ws.GetTileFromScreen(st::Vector2(0, 1));
    float ddx = cam->Depth(WorldSpace::GetWorldFromTile(st::Vector3(tx.X, tx.Y, 0.0f)));
    float ddy = cam->Depth(WorldSpace::GetWorldFromTile(st::Vector3(ty.X, ty.Y, 0.0f)));
    int x0 = std::max(0, (int)std::floor(cx - ax)), x1 = std::min<int32_t>(target.Width - 1, (int)std::ceil(cx + ax));
    int y0 = std::max(0, (int)std::floor(cy - ay)), y1 = std::min<int32_t>(target.Height - 1, (int)std::ceil(cy + ay));
    _2DWorld.MarkDynamic(x0, y0, x1 + 1, y1 + 1);
    const float maxA = 0.45f, eps = 0.6f;
    for (int y = y0; y <= y1; y++) {
        float fy = (y + 0.5f - cy) / ay;
        uint32_t* crow = &target.Color[(size_t)y * target.Width];
        const float* drow = &target.Depth[(size_t)y * target.Width];
        for (int x = x0; x <= x1; x++) {
            float fx = (x + 0.5f - cx) / ax;
            float r2 = fx * fx + fy * fy;
            if (r2 >= 1.0f) continue;
            float plane = d0 + ddx * (x + 0.5f - cx) + ddy * (y + 0.5f - cy);
            if (plane - eps > drow[x]) continue; // something is in front of the floor here
            float f = std::min(1.0f, (1.0f - r2) * 2.5f);
            uint32_t k = 256 - (uint32_t)(maxA * f * 256.0f);
            uint32_t col = crow[x];
            crow[x] = (((col & 0xFF) * k) >> 8) | (((((col >> 8) & 0xFF) * k) >> 8) << 8) | (((((col >> 16) & 0xFF) * k) >> 8) << 16) | (col & 0xFF000000u);
        }
    }
}

}}
