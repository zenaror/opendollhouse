/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.LotView.Components.FloorComponent (World/components/FloorComponent.cs)
#include "world/utils/ArchitectureProjection.h"
#include "world/components/FloorComponent.h"
#include "world/model/Blueprint.h"
#include "world/WorldState.h"
#include "world/utils/_2DWorldBatch.h"
#include "world/utils/TextureGenerator.h"
#include "content/ContentManager.h"
#include "files/formats/iff/chunks/SPR2.h"
#include "common/VitaReplayFloorTrace.h"
#include <algorithm>
#include <array>

namespace FSO { namespace LotView { namespace Components {

using namespace FSO::LotView::Model;
using namespace FSO::LotView::Utils;
using FSO::Files::Formats::IFF::Chunks::SPR2;
using FSO::Common::Utils::TextureGenerator;
namespace floorTrace = FSO::Common::FloorCommandTrace;

struct FloorComponent::PreparedFloor {
    struct Key {
        const Model::Blueprint* Blueprint = nullptr;
        const _2DWorldBatch* Batch = nullptr;
        const Common::TS1::VisualLighting* Light = nullptr;
        std::array<int,15> View{};
        std::array<float,9> Projection{};
        uint64_t HeightGeneration = 0;
        uint64_t LightGeometry = 0;
        size_t LightToneCount = 0;

        bool operator==(const Key& other) const {
            return Blueprint == other.Blueprint && Batch == other.Batch && Light == other.Light &&
                View == other.View && Projection == other.Projection && HeightGeneration == other.HeightGeneration &&
                LightGeometry == other.LightGeometry && LightToneCount == other.LightToneCount;
        }
    } Inputs;
    _2DWorldBatch::PreparedSprites Commands;
};

FloorComponent::FloorComponent() = default;
FloorComponent::~FloorComponent() = default;

void FloorComponent::ConfigurePreparedCommands(bool enabled, bool invalidate) {
    RetainPreparedCommands = enabled;
    if (!enabled || invalidate) {
        if (Prepared && floorTrace::Enabled) ++floorTrace::Current.Invalidations;
        Prepared.reset();
    }
}

const st::Rectangle FloorComponent::FLOORDEST_NEAR(5, 316, 127, 64);
const st::Rectangle FloorComponent::FLOORDEST_MED(3, 158, 63, 32);
const st::Rectangle FloorComponent::FLOORDEST_FAR(2, 79, 31, 16);

const st::Point FloorComponent::PoolDirections[8] = {
    st::Point(0, -1),
    st::Point(1, -1),
    st::Point(1, 0),
    st::Point(1, 1),
    st::Point(0, 1),
    st::Point(-1, 1),
    st::Point(-1, 0),
    st::Point(-1, -1),
};

static inline bool Has(PoolSegments a, PoolSegments b) { return ((int)a & (int)b) > 0; }
static inline st::Point RectCenter(const st::Rectangle& r) { return st::Point(r.X + r.Width / 2, r.Y + r.Height / 2); }

static constexpr int PondSpriteLift(WorldZoom zoom) {
    return zoom == WorldZoom::Near ? 4 : 1;
}

static Texture2D* PondDepthTexture(WorldZoom zoom) {
    struct DepthPlanes {
        std::array<std::vector<uint8_t>, 3> Rows;
        std::array<Texture2D, 3> Textures{};

        DepthPlanes() {
            const auto& floorDepth = TextureGenerator::GetWallZBuffer();
            for (int i = 0; i < 3; ++i) {
                const auto& source = floorDepth[14 - i]; // Far, Medium, Near
                if(source.Width<=0 || source.Height<=0 || !source.Alpha8)continue;
                const int lift = PondSpriteLift(WorldZoom(i + 1));
                auto& rows = Rows[i];
                rows.resize(size_t(source.Height));
                // The raised sprite still covers the original ground plane.
                // Depth is constant across a row, so a one-column texture suffices.
                for (int y = 0; y < source.Height; ++y)
                    rows[y] = source.Alpha8[size_t(std::max(0, y - lift)) * source.Width];
                Textures[i].Width = 1;
                Textures[i].Height = source.Height;
                Textures[i].Alpha8 = rows.data();
            }
        }
    };
    static DepthPlanes planes;
    return &planes.Textures[int(zoom) - 1];
}

void FloorComponent::Draw(WorldState& world) {
    if (ArchZBuffers == nullptr) ArchZBuffers = &TextureGenerator::GetWallZBuffer();
    auto& Z = *ArchZBuffers;

    auto floorContent = FSO::Content::Content::Get()->WorldFloors.get();
    if (blueprint == nullptr || blueprint->Floors == nullptr) return;

    st::Rectangle db;
    if (!HasDrawBound) db = st::Rectangle(0, 0, blueprint->Width, blueprint->Height);
    else db = DrawBound;

    auto* batch = world._2D;
    const bool prepare = RetainPreparedCommands && !world.RenderingThumbnail && batch && batch->Target && batch->Empty();
    // An uncached draw (such as a save picture) may replace a pond texture
    // with a different coverage view even without changing the zoom.
    if (!prepare && Prepared) {
        if (floorTrace::Enabled) ++floorTrace::Current.Invalidations;
        Prepared.reset();
    }
    PreparedFloor::Key key;
    if (prepare) {
        const auto& ws = world.WorldSpace;
        key.Blueprint = blueprint; key.Batch = batch; key.Light = batch->VisualLight;
        key.View = {{db.X, db.Y, db.Width, db.Height, int(world.Zoom()), int(world.Rotation()),
            world.Level(), world.BuildMode(), int(world.OriginalSpriteAntialiasing), int(world.DrawOOB),
            batch->CurrentObjectID(), int(batch->OutputDepth), blueprint->BaseAlt, blueprint->Width, blueprint->Height}};
        key.Projection = {{ws.TilePxWidth, ws.TilePxHeight, ws.TilePxWidthHalf, ws.TilePxHeightHalf,
            ws.CadgeWidth, ws.CadgeHeight, ws.CadgeBaseLine, ws.OneUnitDistance, blueprint->TerrainFactor}};
        key.HeightGeneration = blueprint->Terrain ? blueprint->Terrain->OriginalHeightGeneration() : 0;
        // VisualSample identifies the authored room. Rasterization still
        // reads the current tone and spatial intensity. Palette and intensity
        // changes don't alter the prepared sprite's room key or footprint.
        if (key.Light) {
            key.LightGeometry = key.Light->GeometryGeneration;
            key.LightToneCount = key.Light->Tones.size();
        }
        if (Prepared && Prepared->Inputs == key && batch->ReplayPrepared(Prepared->Commands)) {
            if (floorTrace::Enabled) {
                ++floorTrace::Current.Hits;
                std::uint64_t bytes = 0;
                for (const auto& list : Prepared->Commands.Commands) {
                    floorTrace::Current.ReusedCommands += list.size(); bytes += list.capacity() * sizeof(_2DSprite);
                }
                floorTrace::Current.PeakBytes = std::max(floorTrace::Current.PeakBytes, bytes);
            }
            return;
        }
        if (Prepared && floorTrace::Enabled) ++floorTrace::Current.Invalidations;
        Prepared.reset(); // discard texture views before authoring new commands
    }

    for (int8_t level = 1; level <= world.Level(); level++) {
        if ((size_t)(level - 1) >= blueprint->Floors->size()) break;
        auto rMap = blueprint->RoomMap[(size_t)(level - 1)];
        for (int16_t y = (int16_t)db.Top(); y < db.Bottom(); y++) { //ill decide on a reasonable system for components when it's finished ok pls :(
            for (int16_t x = (int16_t)db.Left(); x < db.Right(); x++) {
                // Omit roads/ground outside the lot before sprites are composed.
                // Elevated floors and objects may project beyond that footprint.
                if (level == 1 && !world.ThumbnailGroundTile(x, y)) continue;
                const auto comp = blueprint->GetFloor(x, y, level);
                const auto cell = size_t(y) * blueprint->Width + x;
                const auto* rim = blueprint->TerrainPoolRim;
                const bool poolRim = level == 1 && comp.Pattern == 0 && rim && cell < rim->size() && (*rim)[cell];
                if (comp.Pattern != 0 || poolRim) {
                    uint16_t room = (uint16_t)((rMap == nullptr) ? 0 : (*rMap)[(size_t)(x + y * blueprint->Width)]);
                    float groundHeight = blueprint->GetAltitude(x, y);
                    if (comp.Pattern != 0 && comp.Pattern <= 65533 && blueprint->Terrain) {
                        const auto height = blueprint->Terrain->OriginalFloorHeightAt(x, y, int(world.Rotation()), *blueprint);
                        if (height) groundHeight = (*height * 10) * blueprint->TerrainFactor;
                    }
                    st::Vector3 tilePosition(x, y, (level - 1) * 2.95f + groundHeight);
                    const bool pond = comp.Pattern == 65534;
                    const auto pixelOrigin = pond
                        ? Utils::ArchitecturePixelOrigin(world, tilePosition)
                        : world.WorldSpace.GetScreenFromTile(tilePosition);
                    world._2D->OffsetPixel(pixelOrigin);
                    world._2D->OffsetTile(tilePosition);
                    world._2D->LightingPosition(x + .5f, y + .5f, level, blueprint->LightingSegments(x, y, level));

                    if (comp.Pattern > 65533 || poolRim) {
                        const auto* shapes = blueprint->TerrainPondShapes;
                        const int stored = pond && level == 1 && shapes && cell < shapes->size()
                            ? (*shapes)[cell] : -1;
                        const int rotation = int(world.Rotation());
                        PoolSegments adj{};
                        int spriteNum = 0;
                        if (stored >= 0 && stored < 16) {
                            // The four authored pond connections rotate with the camera.
                            spriteNum = ((stored >> rotation) | (stored << (4 - rotation))) & 15;
                        } else if (!poolRim) {
                            int neighbors = 0;
                            for (int i = 0; i < 8; ++i) {
                                const auto tile = st::Point(x, y) + PoolDirections[i];
                                const bool pondBorder = pond &&
                                    (tile.X <= 0 || tile.X >= blueprint->Width - 1 ||
                                     tile.Y <= 0 || tile.Y >= blueprint->Height - 1);
                                const bool onLot = tile.X >= 0 && tile.X < blueprint->Width &&
                                                   tile.Y >= 0 && tile.Y < blueprint->Height;
                                if (pondBorder || (onLot && blueprint->GetFloor(tile.X, tile.Y, level).Pattern == comp.Pattern))
                                    neighbors |= 1 << i;
                            }
                            adj = RotatePoolSegs(PoolSegments(neighbors), rotation);
                            if (Has(adj, PoolSegments::TopRight)) spriteNum |= 1;
                            if (Has(adj, PoolSegments::TopLeft)) spriteNum |= 2;
                            if (Has(adj, PoolSegments::BottomLeft)) spriteNum |= 4;
                            if (Has(adj, PoolSegments::BottomRight)) spriteNum |= 8;
                        }

                        auto _Sprite = world._2D->NewSprite(_2DBatchRenderMode::Z_BUFFER);

                        SPR2* sprite = nullptr;
                        int baseSPR;
                        int frameNum = 0;
                        // ARRY9 value 16 uses global floor 12 on the same unflipped
                        // ground path as the pool itself.
                        switch (world.Zoom()) {
                            case WorldZoom::Far:
                                baseSPR = poolRim ? 0x00c : (comp.Pattern == 65535 ? 0x400 : 0x800);
                                frameNum = comp.Pattern == 65534 ? 2 : 0;
                                sprite = floorContent->GetGlobalSPR((uint16_t)(baseSPR + spriteNum));
                                _Sprite->DestRect = FLOORDEST_FAR;
                                _Sprite->Depth = &Z[14];
                                break;
                            case WorldZoom::Medium:
                                baseSPR = poolRim ? 0x10c : (comp.Pattern == 65535 ? 0x410 : 0x800);
                                frameNum = comp.Pattern == 65534 ? 1 : 0;
                                sprite = floorContent->GetGlobalSPR((uint16_t)(baseSPR + spriteNum));
                                _Sprite->DestRect = FLOORDEST_MED;
                                _Sprite->Depth = &Z[13];
                                break;
                            case WorldZoom::Near:
                                baseSPR = poolRim ? 0x20c : (comp.Pattern == 65535 ? 0x420 : 0x800);
                                sprite = floorContent->GetGlobalSPR((uint16_t)(baseSPR + spriteNum));
                                _Sprite->DestRect = FLOORDEST_NEAR;
                                _Sprite->Depth = &Z[12];
                                break;
                        }
                        if (sprite == nullptr || (size_t)frameNum >= sprite->Frames.size()) continue;

                        auto* frame = sprite->Frames[(size_t)frameNum].get();
                        const bool smooth = pond && world.OriginalSpriteAntialiasing;
                        _Sprite->Pixel = pond ? GetWaterTexture(frame, smooth) : world._2D->GetTexture(frame);
                        if (_Sprite->Pixel == nullptr) continue;
                        if (pond) {
                            _Sprite->OriginalFractionalPond = smooth &&
                                frame->ZBufferData.size() == size_t(frame->Width) * frame->Height;
                            // The original pond starts just left of the row's
                            // half-width and uses a zoom-specific vertical bias.
                            _Sprite->DestRect.X -= world.Zoom() == WorldZoom::Medium ? 1 : 2;
                            _Sprite->DestRect.Y -= PondSpriteLift(world.Zoom());
                            _Sprite->Depth = PondDepthTexture(world.Zoom());
                        } else {
                            _Sprite->DestRect.X = Utils::FloorFrameX(world.WorldSpace, frame->Position.X);
                        }
                        _Sprite->SrcRect = st::Rectangle(0, 0, _Sprite->Pixel->Width, _Sprite->Pixel->Height);
                        _Sprite->Room = room;
                        world._2D->Draw(_Sprite);

                        //draw any corners on top
                        if (comp.Pattern == 65535) {
                            PoolSegments CornerChecks[4] = {
                                (PoolSegments)((int)PoolSegments::TopLeft | (int)PoolSegments::TopRight),
                                (PoolSegments)((int)PoolSegments::TopLeft | (int)PoolSegments::BottomLeft),
                                (PoolSegments)((int)PoolSegments::BottomLeft | (int)PoolSegments::BottomRight),
                                (PoolSegments)((int)PoolSegments::TopRight | (int)PoolSegments::BottomRight)
                            };
                            int zoomI = (int)world.Zoom();
                            auto base = _Sprite->DestRect;
                            auto ctr = RectCenter(base);
                            auto corner = [&](int sprOff, int zbuf, int which) {
                                auto cs = floorContent->GetGlobalSPR((uint16_t)(0x430 + sprOff + (zoomI - 1) * 4));
                                if (cs == nullptr || cs->Frames.empty()) return;
                                auto tcS = world._2D->NewSprite(_2DBatchRenderMode::Z_BUFFER);
                                //base sprite position on base tile
                                tcS->Pixel = world._2D->GetTexture(cs->Frames[0].get());
                                if (tcS->Pixel == nullptr) return;
                                int w = tcS->Pixel->Width, h = tcS->Pixel->Height;
                                switch (which) {
                                    case 0: tcS->DestRect = st::Rectangle(ctr.X - w / 2, base.Y, w, h); break; //top corner
                                    case 1: tcS->DestRect = st::Rectangle(base.X, ctr.Y + 1 - h / 2, w, h); break; //left corner
                                    case 2: tcS->DestRect = st::Rectangle(ctr.X - w / 2, base.Bottom() - h, w, h); break; //bottom corner
                                    case 3: tcS->DestRect = st::Rectangle(base.Right() - w, ctr.Y + 1 - h / 2, w, h); break; //right corner
                                }
                                tcS->SrcRect = st::Rectangle(0, 0, w, h);
                                tcS->Depth = &Z[(size_t)(zbuf + (3 - zoomI))];
                                tcS->Room = room;
                                world._2D->Draw(tcS);
                            };

                            if (((int)adj & (int)CornerChecks[0]) == (int)CornerChecks[0] && !Has(adj, PoolSegments::Top)) corner(0, 21, 0);
                            if (((int)adj & (int)CornerChecks[1]) == (int)CornerChecks[1] && !Has(adj, PoolSegments::Left)) corner(1, 24, 1);
                            if (((int)adj & (int)CornerChecks[2]) == (int)CornerChecks[2] && !Has(adj, PoolSegments::Bottom)) corner(2, 27, 2);
                            if (((int)adj & (int)CornerChecks[3]) == (int)CornerChecks[3] && !Has(adj, PoolSegments::Right)) corner(3, 24, 3);
                        }
                    } else {
                        auto visualPattern = comp.Pattern;
#if defined(__vita__)
                        // The architecture stores road IDs in world axes. The original
                        // road sprites are oriented relative to the camera.
                        if ((int(world.Rotation()) & 1) != 0) {
                            if (visualPattern == 10) visualPattern = 11;
                            else if (visualPattern == 11) visualPattern = 10;
                        }
#endif
                        auto floor = GetFloorSprite(floorContent->Get(visualPattern, false), 0, world);
                        floor->Room = room;
                        if (floor->Pixel != nullptr) world._2D->Draw(floor);
                    }
                } else if (world.BuildMode() > 1 && level > 1 && blueprint->Supported != nullptr
                           && (*blueprint->Supported)[(size_t)(level - 2)][(size_t)(y * blueprint->Height + x)]) {
                    st::Vector3 tilePosition(x, y, (level - 1) * 2.95f + blueprint->GetAltitude(x, y)); // TS1(sims): FreeSO altitude
                    world._2D->OffsetPixel(Utils::ArchitecturePixelOrigin(world, tilePosition));
                    world._2D->OffsetTile(tilePosition);

                    auto floor = GetAirSprite(world);
                    floor->Room = 65535;
                    if (floor->Pixel != nullptr) world._2D->Draw(floor);
                }
            }
        }
    }
    if (prepare) {
        // The normal floor path already authored the whole ordered batch.
        // Record it once so subsequent damage crops can submit only sprites
        // whose exact destination rectangles touch the target.
        try {
            auto next = std::make_unique<PreparedFloor>();
            next->Inputs = key;
            if (batch->CapturePrepared(next->Commands)) {
                if (floorTrace::Enabled) {
                    ++floorTrace::Current.Captures;
                    std::uint64_t commands = 0, bytes = 0;
                    for (const auto& list : next->Commands.Commands) {
                        commands += list.size(); bytes += list.capacity() * sizeof(_2DSprite);
                    }
                    floorTrace::Current.CapturedCommands += commands;
                    floorTrace::Current.PeakBytes = std::max(floorTrace::Current.PeakBytes, bytes);
                }
                Prepared = std::move(next);
            } else if (floorTrace::Enabled) ++floorTrace::Current.Rejected;
        } catch (const std::bad_alloc&) {
            if (floorTrace::Enabled) ++floorTrace::Current.Rejected;
            Prepared.reset();
        }
    }
}

Texture2D* FloorComponent::GetWaterTexture(void* framePtr, bool smooth) {
    auto frame = (FSO::Files::Formats::IFF::Chunks::SPR2Frame*)framePtr;
    if (frame == nullptr) return nullptr;
    auto& cached = WaterTextures[frame];
    if (cached && cached->Smooth == smooth) return &cached->Tex;
    frame->DecodeIfRequired();
    auto texture = std::make_unique<PondTexture>();
    texture->Data = frame->ExpandColors();
    texture->Smooth = smooth;
    if (frame->ZBufferData.size() == texture->Data.size()) {
        // Pond SPR2 uses the z byte for five-bit coverage. Skipped
        // runs have zero alpha even though the decoder fills their z byte.
        for (size_t i = 0; i < texture->Data.size(); ++i) {
            auto& alpha = texture->Data[i].A;
            const auto coverage = frame->ZBufferData[i] >> 3;
            if (!alpha || coverage == 0) alpha = 0;
            else alpha = smooth && coverage < 31 ? uint8_t(coverage << 3) : 255;
        }
    } else {
        // Retain palette-key transparency for frames without a coverage plane.
        for (size_t i = 0; i < texture->Data.size() && i < frame->PalData.size(); ++i)
            if (frame->PalData[i] == frame->TransparentColorIndex) texture->Data[i].A = 0;
    }
    texture->Tex.Width = frame->Width;
    texture->Tex.Height = frame->Height;
    texture->Tex.Data = texture->Data.empty() ? nullptr : texture->Data.data();
    cached = std::move(texture);
    return &cached->Tex;
}

_2DSprite* FloorComponent::GetAirSprite(WorldState& world) {
    auto _Sprite = world._2D->NewSprite(_2DBatchRenderMode::Z_BUFFER);
    auto& airTiles = TextureGenerator::GetAirTiles();
    auto& Z = *ArchZBuffers;
    Texture2D* sprite = nullptr;
    switch (world.Zoom()) {
        case WorldZoom::Far:
            sprite = &airTiles[2];
            _Sprite->DestRect = FLOORDEST_FAR;
            _Sprite->Depth = &Z[14];
            break;
        case WorldZoom::Medium:
            sprite = &airTiles[1];
            _Sprite->DestRect = FLOORDEST_MED;
            _Sprite->Depth = &Z[13];
            break;
        case WorldZoom::Near:
            sprite = &airTiles[0];
            _Sprite->DestRect = FLOORDEST_NEAR;
            _Sprite->Depth = &Z[12];
            break;
    }
    _Sprite->Pixel = sprite;
    _Sprite->SrcRect = st::Rectangle(0, 0, _Sprite->Pixel->Width, _Sprite->Pixel->Height);
    return _Sprite;
}

PoolSegments FloorComponent::RotatePoolSegs(PoolSegments ps, int rotate) {
    int poolSides = (int)ps;
    int rotPart = ((poolSides << (rotate * 2) % 8) & 255) | ((poolSides & 255) >> (8 - rotate * 2) % 8);
    return (PoolSegments)rotPart;
}

_2DSprite* FloorComponent::GetFloorSprite(FSO::Content::Floor* pattern, int rotation, WorldState& world) {
    auto _Sprite = world._2D->NewSprite(_2DBatchRenderMode::Z_BUFFER);
    if (pattern == nullptr) return _Sprite;
    auto& Z = *ArchZBuffers;
    SPR2* sprite = nullptr;
    // The ordinary TS1 floor blit reads the authored sprite in screen order
    // at each camera angle, with depth advancing in the same row direction.
    switch (world.Zoom()) {
        case WorldZoom::Far:
            sprite = pattern->Far;
            _Sprite->DestRect = FLOORDEST_FAR;
            _Sprite->Depth = &Z[14];
            break;
        case WorldZoom::Medium:
            sprite = pattern->Medium;
            _Sprite->DestRect = FLOORDEST_MED;
            _Sprite->Depth = &Z[13];
            break;
        case WorldZoom::Near:
            sprite = pattern->Near;
            _Sprite->DestRect = FLOORDEST_NEAR;
            _Sprite->Depth = &Z[12];
            break;
    }
    if (sprite != nullptr && (size_t)rotation < sprite->Frames.size()) {
        auto* frame = sprite->Frames[(size_t)rotation].get();
        _Sprite->Pixel = world._2D->GetTexture(frame);
        _Sprite->DestRect.X = Utils::FloorFrameX(world.WorldSpace, frame->Position.X);
        _Sprite->SrcRect = st::Rectangle(0, 0, _Sprite->Pixel->Width, _Sprite->Pixel->Height);
        _Sprite->SpatialSurface = 1;
        _Sprite->SpatialFrame = _Sprite->DestRect;
        _Sprite->SpatialFrameExact = frame->Position.Y == 0 &&
            _Sprite->DestRect.Width == _Sprite->Pixel->Width && _Sprite->DestRect.Height == _Sprite->Pixel->Height;
    }
    return _Sprite;
}

}}}
