/* SPDX-License-Identifier: MPL-2.0 */
#include "world/PortableScene.h"
#include "world/Framebuffer.h"
#if defined(ODH_VITA_TERRAIN_STRIPS)
#include "world/PortableTerrainDelta.h"
#include "world/utils/PortableCameraWork.h"
#include "world/WorldState.h"
#include "simantics/utils/VMOriginalRoomCut.h"
#include "world/utils/PortableTerrainWork.h"
#endif
#include "world/utils/_2DWorldBatch.h"
#include "vitaboy/Texture.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/SPR2.h"
#include "common/TS1/TS1VisualLighting.h"
#if defined(__vita__)
#include "common/VitaMemoryTrace.h"
#include <malloc.h>
#endif
#include <algorithm>
#include "world/utils/PortableRasterRows.h"
#include <cmath>
#include <cstring>
#include <type_traits>
#include <new>
#if !defined(__3DS__)
#include <mutex>
#endif

namespace FSO::LotView {
namespace {
using namespace Utils;

void ExpandCoverageBlocks(uint32_t* out,const uint8_t* in,const uint8_t* coverage,
                      int width,const uint32_t* shaded) {
    int x=0;
    for (;x<=width-8;x+=8) {
        // Source rectangles can start unaligned. Only coverage is shared:
        // even fully transparent pixels retain their individual palette RGB.
        uint64_t block;
        std::memcpy(&block,coverage+x,sizeof block);
        if (block==0 || block==UINT64_MAX) {
            const uint32_t alpha=uint32_t(block)&0xff000000u;
            for(int i=0;i<8;++i) out[x+i]=shaded[in[x+i]]|alpha;
        } else {
            for(int i=0;i<8;++i) {
                const uint32_t a=coverage[x+i];
                out[x+i]=shaded[in[x+i]] | (a>2 ? a<<24 : 0u);
            }
        }
    }
    for(;x<width;++x) {
        const uint32_t a=coverage[x];
        out[x]=shaded[in[x]] | (a>2 ? a<<24 : 0u);
    }
}

uint32_t Pack(st::Color color) {
    return uint32_t(color.R) | (uint32_t(color.G) << 8) |
        (uint32_t(color.B) << 16) | (uint32_t(color.A) << 24);
}

st::Color Read(const Texture2D& texture, int x, int y) {
    const auto index = size_t(y) * texture.Width + x;
    if (texture.Data) return texture.Data[index];
    auto color = texture.Palette[texture.Index[index]];
    if (texture.Alpha) color.A = texture.Alpha[index];
    return color;
}

int Texel(double coordinate, int sourceSize, int textureSize) {
    return std::clamp(int(std::floor(coordinate * textureSize / sourceSize)), 0, textureSize - 1);
}
}

#if !defined(__3DS__)
struct PortableSceneFramePool::State {
    static constexpr size_t Capacity=3;
    static constexpr size_t ByteLimit=256*1024;
    std::mutex Mutex;
    std::array<std::unique_ptr<PortableSceneFrame>,Capacity> Free;
    bool Primed=false;

    static size_t StorageBytes(const PortableSceneFrame& frame) {
        const auto bytes=[](const auto& values) {
            using Value=typename std::decay_t<decltype(values)>::value_type;
            return values.capacity()*sizeof(Value);
        };
        return bytes(frame.Images)+bytes(frame.Sprites)+bytes(frame.ObjectSprites)+
            bytes(frame.RawObjectSprites)+bytes(frame.OwnedObjectSprites)+bytes(frame.Triangles)+
            bytes(frame.Censors)+bytes(frame.AvatarMeshes);
    }

    void Release(PortableSceneFrame* packet) noexcept {
        std::unique_ptr<PortableSceneFrame> frame(packet);
        if (StorageBytes(*frame)>ByteLimit) return;
        // Release all assets as soon as the last consumer finishes. Retain
        // only vector capacity; a retired frame cannot pin a lot's images.
        frame->Terrain.reset();frame->ArchitectureSprites.reset();
#if defined(ODH_VITA_TERRAIN_STRIPS)
        frame->TerrainScroll.Base.reset();
        frame->TerrainScroll.Shift={};
        frame->TerrainScroll.Repaired.clear();
#endif
        frame->WarmZoomSprites.reset();frame->WarmSpritePayloads.reset();frame->AvatarReadModel.reset();
        frame->Images.clear();frame->Sprites.clear();frame->ObjectSprites.clear();
        frame->RawObjectSprites.clear();frame->OwnedObjectSprites.clear();
        frame->Triangles.clear();frame->Censors.clear();frame->AvatarMeshes.clear();
        frame->Width=frame->Height=0;
#if defined(__vita__)
        frame->Camera={};
#endif
        frame->ImageGeneration=frame->TerrainGeneration=0;
        frame->OwnedObjectImageBytes=0;
        frame->AvatarPosesBuilt=frame->AvatarPosesReused=frame->AvatarPosesDeferred=0;
        std::lock_guard<std::mutex> lock(Mutex);
        for (auto& slot:Free) if (!slot) {slot=std::move(frame);return;}
    }
};

std::shared_ptr<PortableSceneFrame> PortableSceneFramePool::Acquire(const PortableSceneFrame* source) {
    if (!Enabled) return source?std::make_shared<PortableSceneFrame>(*source):std::make_shared<PortableSceneFrame>();
    if (!_State) _State=std::make_shared<State>();
    std::unique_ptr<PortableSceneFrame> frame;
    {
        std::lock_guard<std::mutex> lock(_State->Mutex);
        for (auto& slot:_State->Free) if (slot) {frame=std::move(slot);break;}
    }
    if (!frame) frame=std::make_unique<PortableSceneFrame>();
    if (source) *frame=*source;
    return std::shared_ptr<PortableSceneFrame>(frame.release(),[state=_State](PortableSceneFrame* packet) {
        state->Release(packet);
    });
}

void PortableSceneFramePool::Prime(const PortableSceneFrame& sample) {
    if (!Enabled || !_State || _State->Primed || State::StorageBytes(sample)>State::ByteLimit) return;
    std::lock_guard<std::mutex> lock(_State->Mutex);
    if (_State->Primed) return;
    _State->Primed=true;
    // The first native packet is captured during the existing loading. Avoid
    // initial growth on the next few publications while they overlap.
    try {
        for (auto& slot:_State->Free) if (!slot) {
            auto frame=std::make_unique<PortableSceneFrame>();
            frame->Images.reserve(sample.Images.size());
            frame->Sprites.reserve(sample.Sprites.size());
            frame->ObjectSprites.reserve(sample.ObjectSprites.size());
            frame->RawObjectSprites.reserve(sample.RawObjectSprites.size());
            frame->OwnedObjectSprites.reserve(sample.OwnedObjectSprites.size());
            frame->Triangles.reserve(sample.Triangles.size());
            frame->Censors.reserve(sample.Censors.size());
            frame->AvatarMeshes.reserve(sample.AvatarMeshes.size());
            slot=std::move(frame);
        }
    } catch (const std::bad_alloc&) {
        // Reuse remains optional if a lot cannot afford all reserved slots.
    }
}
#else
// The Vita scene pipeline is not used by the 3DS renderer.
std::shared_ptr<PortableSceneFrame> PortableSceneFramePool::Acquire(const PortableSceneFrame* source) {
    return source?std::make_shared<PortableSceneFrame>(*source):std::make_shared<PortableSceneFrame>();
}
void PortableSceneFramePool::Prime(const PortableSceneFrame&) {}
#endif

void PortableSceneCollector::EnableSpriteGroups(bool enabled) {
    if (_SpriteGroups==enabled) return;
    InvalidateCommands();
    _SpriteGroups=enabled;
}

void PortableSceneCollector::EnableRawObjects(bool enabled,bool instances) {
    if (_RawObjectsEnabled==enabled && _RawInstancesEnabled==instances) return;
    InvalidateCommands();
    _RawObjectsEnabled=enabled;
    _RawInstancesEnabled=instances;
}

void PortableSceneCollector::Begin(int width, int height) {
    if (_ResetNextFrame) InvalidateImages();
    _Building = _Frames.Acquire();
    _Building->Width = width;
    _Building->Height = height;
    _Building->WarmSpritePayloads=_WarmSpritePayloads;
    _UsedObjects.clear();
    _UsedAvatars.clear();
    ++_SceneFrame;
    _OtherPoses=0;
    _Active = true;
}

#if defined(ODH_VITA_TERRAIN_STRIPS)
// Prepare entry views in scratch buffers. No live zoom, actor or camera
// invalidation is allowed here. Images belong to this collector.
void PortableSceneCollector::WarmZoomGround(WorldState& state, Model::Blueprint& lot, uint32_t clear) {
    DropZoomGround();
    if (!UseTerrainStrips || !UseRetainedCameraPan || state.RenderingThumbnail ||
        state.BuildMode() || state.Zoom()!=WorldZoom::Medium || state.PreciseZoom()!=1 ||
        state.TerrainPeriod<0 || !lot.Terrain || lot.Terrain->TerrainDirty || lot.Terrain->DrawGrid ||
        !lot.Terrain->CanDrawOriginalTerrain(lot.Width) || !_Terrain || !_Terrain->has_pixels() ||
        _Terrain->TerrainDelta || _Terrain->rgba.capacity()>960u*544u) return;
    const int w=_Terrain->width,h=_Terrain->height;
    if (h<=100 || w!=state.WorldSpace.WorldPxWidth || h!=state.WorldSpace.WorldPxHeight) return;
#if defined(__vita__)
    const auto heap=mallinfo();
    constexpr size_t limit=128u*1024u*1024u;
    const size_t growth=size_t(heap.arena)<limit ? limit-size_t(heap.arena) : 0;
    if (growth+size_t(heap.keepcost)<16u*1024u*1024u) return;
#endif
    try {
        // The details panel occupies 100 pixels. A collapsed panel or a
        // camera clamped at a lot edge can miss, and then draws normally.
        const st::Point center(w/2,(h-100)/2);
        st::Point anchor(-1,-1);
        namespace cut=FSO::SimAntics::Utils;
        cut::PickOriginalWallTile(state,lot,center,1,&anchor);
        if (anchor.X<0 || anchor.Y<0 || anchor.X>=lot.Width*16 || anchor.Y>=lot.Height*16) return;
        WorldState view(float(w),float(h),nullptr);
        view.WorldSize=state.WorldSize;
        view.InvalidateWorldSize();
        view.Rotation(state.Rotation());
        // Paint each view into scratch storage. Edit uses the original
        // screen-space dither and grid depth, Life uses world-space dither.
        auto render=[&](WorldZoom zoom, bool grid) {
            view.Zoom(zoom);
            view.SilentBuildMode(grid ? 1 : 0);
            view.CenterTile(state.CenterTile());
            view.TerrainDetail=state.TerrainDetail;
            view.SimpleTerrain=state.SimpleTerrain;
            view.TerrainPeriod=state.TerrainPeriod;
            view.TerrainSourceClip=st::Rectangle(0,0,w,h);
            if (!grid) {
                auto desired=center-cut::ProjectOriginalCameraAnchor(view,lot,anchor,1);
                desired.X=(desired.X+1)&~3;
                const auto delta=cut::OriginalRoomCutDetail::CameraOrigin(view,1)-desired;
                view.CenterTile(view.CenterTile()+view.WorldSpace.GetTileFromScreen(st::Vector2(float(delta.X),float(delta.Y))));
            }
            auto batch=std::make_unique<Utils::_2DWorldBatch>();
            view._2D=batch.get();
            auto offset=view.WorldSpace.GetScreenOffset();
            batch->SetScroll(st::Vector2(-offset.X,-offset.Y));
            // DrawInto mutates blade pools, strip bounds and counters.
            auto terrain=std::make_unique<Components::TerrainComponent>(*lot.Terrain);
            Framebuffer dst(w,h);
            dst.Clear(clear);
            dst.DeferredOutsideTint=true;
            struct Restore {
                bool old=PortableTerrainWork::InWorldDitherTerrain;
                ~Restore(){ PortableTerrainWork::InWorldDitherTerrain=old; }
            } restore;
            PortableTerrainWork::InWorldDitherTerrain=!grid;
            terrain->DrawInto(view,dst);
            auto image=std::make_shared<PortableSceneImage>();
            image->width=w; image->height=h; image->rgba=std::move(dst.Color);
#if defined(__vita__)
            image=Common::VitaMemoryTrace::TrackImage(std::move(image),Common::VitaMemoryTrace::ImageKind::Terrain,0);
#endif
            view._2D=nullptr;
            return image;
        };
        auto image=render(WorldZoom::Near,false);
        _ZoomGround={{state.CenterTile(),_Terrain},{view.CenterTile(),std::move(image)},
            int(view.Rotation()),view.TerrainPeriod,view.SimpleTerrain?0:view.TerrainDetail,clear};
        if (PortableTerrainWork::PrepareEditPair && UseEditGround && !_GroundHasGrid) {
            _LiveGround.reset();
            try { _LiveGround = render(WorldZoom::Medium,true); }
            catch (const std::bad_alloc&) { _LiveGround.reset(); }
        }
        if (PortableTerrainWork::KeepEntryViews) {
#if defined(__vita__)
            // A second scratch pass needs color and depth in addition to the
            // retained pair. Prefer the normal on-demand path on tight lots.
            const auto now=mallinfo();
            const size_t available=(size_t(now.arena)<limit ? limit-size_t(now.arena) : 0)
                + size_t(now.keepcost);
            if (available < 20u*1024u*1024u) return;
#endif
            try {
                auto farImage=render(WorldZoom::Far,false);
                _ZoomGround.far={view.CenterTile(),std::move(farImage)};
            } catch(const std::bad_alloc&) { _ZoomGround.far={}; }
        }
    } catch(const std::bad_alloc&) { DropZoomGround(); }
}

bool PortableSceneCollector::RestoreZoomGround(WorldState& state,uint32_t clear,st::Point& shift) {
    if (!_ZoomGround.medium.image || state.BuildMode() || state.RenderingThumbnail ||
        state.PreciseZoom()!=1 || int(state.Rotation())!=_ZoomGround.rotation ||
        state.TerrainPeriod!=_ZoomGround.period || clear!=_ZoomGround.clear ||
        (state.SimpleTerrain?0:state.TerrainDetail)!=_ZoomGround.detail) return false;
    const auto& target=state.Zoom()==WorldZoom::Near ? _ZoomGround.near :
        state.Zoom()==WorldZoom::Far ? _ZoomGround.far : _ZoomGround.medium;
    if (!target.image ||
        target.image->width!=state.WorldSpace.WorldPxWidth ||
        target.image->height!=state.WorldSpace.WorldPxHeight) return false;
    // Tile picking rounds to the camera grid. A round trip can move a
    // few pixels. Keep the new anchor and repair the exposed strips.
    auto& space=state.WorldSpace;
    const auto delta=space.GetScreenFromTile(target.center)-space.GetScreenFromTile(state.CenterTile());
    if (!(std::abs(delta.X)<=16 && std::abs(delta.Y)<=16) ||
        int(delta.X)!=delta.X || int(delta.Y)!=delta.Y) return false;
    shift={int(delta.X),int(delta.Y)};
    _Terrain=target.image;
    _TerrainRoll.reset();
    _TerrainScroll={};
    ++_TerrainGeneration;
    return true;
}

bool PortableSceneCollector::ReuseEditingGround(bool gridOnly, bool editing) {
    const bool hadGrid = _GroundHasGrid;
    _GroundHasGrid = editing;
    if (!gridOnly || !_Terrain || !_Terrain->has_pixels() || _Terrain->TerrainDelta) {
        _LiveGround.reset();
        return false;
    }
    // Buy and Build share the same dots. Floors above ground and object
    // commands still follow ordinary mode invalidation.
    if (editing == hadGrid) return true;
    // With paired views _LiveGround holds the opposite projection: the
    // grid during Life and the plain image during Buy/Build. gridOnly
    // excludes changes to projection, selection and terrain.
    // The two full immutable images can outlive the producer publication.
    if (PortableTerrainWork::PrepareEditPair && _LiveGround) {
        _Terrain.swap(_LiveGround);
        _TerrainScroll = {};
        _TerrainRoll.reset();
        ++_TerrainGeneration;
        return true;
    }
    if (editing) {
        _LiveGround.reset();
        constexpr size_t maxPixels = 960u * 544u;
        if (_Terrain->rgba.capacity() > maxPixels) return false;
#if defined(__vita__)
        // As in VitaLargeAllocations, use only growth room and the top chunk.
        // Leave room for the next full image and in-flight scene buffers.
        const auto heap = mallinfo();
        constexpr size_t sdkHeap = 128u * 1024u * 1024u;
        const size_t arena = static_cast<size_t>(heap.arena);
        const size_t growth = arena < sdkHeap ? sdkHeap - arena : 0;
        if (growth + size_t(heap.keepcost) < 4u * maxPixels * sizeof(uint32_t)) return false;
#endif
        _LiveGround = _Terrain;
        return false;
    }
    if (!_LiveGround) return false;
    _Terrain = std::move(_LiveGround);
    _TerrainScroll = {};
    _TerrainRoll.reset();
    ++_TerrainGeneration;
    return true;
}
#endif

void PortableSceneCollector::SetTerrain(const Framebuffer& buffer
#if defined(ODH_VITA_TERRAIN_STRIPS)
        , st::Point shift,std::vector<st::Rectangle> repaired
#endif
) {
    if (!_Active) return;
    auto image = std::make_shared<PortableSceneImage>();
    image->width = buffer.Width;
    image->height = buffer.Height;
#if defined(ODH_VITA_TERRAIN_STRIPS)
    if (UseTerrainStrips) {
        try {
            image->TerrainDelta=PortableTerrainDelta::Capture(_Terrain,buffer.Width,buffer.Height,
                buffer.Color,shift,repaired);
        } catch (const std::bad_alloc&) {
            // Fall back to a complete publication when the strip cannot be stored.
        }
    }
    if (UseRollingTerrain && image->TerrainDelta) {
        try {
            PortableTerrainRoll::Advance(_TerrainRoll,_Terrain,image->TerrainDelta);
        } catch (const std::bad_alloc&) {
            // The original patch remains valid even if the next anchor cannot fit.
            _TerrainRoll.reset();
        }
    } else {
        _TerrainRoll.reset();
    }
    if (!image->TerrainDelta && UseRetainedCameraPan && _Terrain && !repaired.empty()) {
        // The interior of buffer.Color was never moved. At the history cap
        // rebuild it from the owned image, then apply this frame's strips.
        PortableTerrainDelta::CopyShifted(*_Terrain,image->rgba,shift);
        for (const auto& strip:repaired) {
            for (int y=strip.Top();y<strip.Bottom();++y) {
                const size_t row=size_t(y)*buffer.Width+strip.X;
                std::copy_n(buffer.Color.data()+row,strip.Width,image->rgba.data()+row);
            }
        }
    } else if (!image->TerrainDelta)
#endif
        image->rgba = buffer.Color;
#if defined(__vita__)
#if defined(ODH_VITA_TERRAIN_STRIPS)
    const size_t patchBytes=image->TerrainDelta?image->TerrainDelta->StoredBytes():0;
    image = Common::VitaMemoryTrace::TrackImage(std::move(image), Common::VitaMemoryTrace::ImageKind::Terrain,patchBytes);
#else
    image = Common::VitaMemoryTrace::TrackImage(std::move(image), Common::VitaMemoryTrace::ImageKind::Terrain);
#endif
#endif
#if defined(ODH_VITA_TERRAIN_STRIPS)
    if (_Terrain && !repaired.empty()) {
        _TerrainScroll.Base=_Terrain;
        _TerrainScroll.Shift=shift;
        _TerrainScroll.Repaired=std::move(repaired);
    } else {
        _TerrainScroll={};
    }
#endif
    _Terrain = std::move(image);
    ++_TerrainGeneration;
}

uint32_t PortableSceneCollector::AddImage(std::shared_ptr<const PortableSceneImage> image) {
    auto index = uint32_t(_Images.size());
    _ImageBytes += image->rgba.size() * sizeof(uint32_t) + image->depth.size();
    _Images.push_back(std::move(image));
    // Immutable packets keep their images alive until the consumer finishes.
    // Discard an old CPU texture cache on the next frame if animations, zoom
    // or lighting variants exceeded the portable allocation budget.
    constexpr size_t maximumImageBytes = 12u * 1024u * 1024u;
    if (_ImageBytes > maximumImageBytes) _ResetNextFrame = true;
    return index;
}

void PortableSceneCollector::SubmitShadow(PortableSceneSprite sprite, int width, int height,
        uint8_t pattern, int brightness, const std::vector<uint8_t>& mask) {
    if (!_Active || mask.size() != size_t(width) * height) return;
    const auto key = std::make_tuple(width, pattern, brightness);
    const auto found = _ShadowImages.find(key);
    if (found != _ShadowImages.end()) {
        sprite.ImageIndex = found->second;
    } else {
        auto image = std::make_shared<PortableSceneImage>();
        image->width = width;
        image->height = height;
        image->rgba.reserve(mask.size());
        for (uint8_t shade : mask) {
            const int keep = std::clamp(int(shade) + brightness, 0, 255);
            image->rgba.push_back(uint32_t(255 - keep) << 24);
        }
#if defined(__vita__)
        image = Common::VitaMemoryTrace::TrackImage(std::move(image), Common::VitaMemoryTrace::ImageKind::World);
#endif
        sprite.ImageIndex = AddImage(std::move(image));
        _ShadowImages.emplace(key, sprite.ImageIndex);
    }
    _Building->Sprites.push_back(sprite);
}

void PortableSceneCollector::Submit(const Utils::_2DSprite& sprite,
        const Utils::WorldCamera& camera, st::Vector2 scroll, Utils::_2DWorldBatch& batch) {
    if (!_Active) return;
    const auto* ambient = batch.AmbientLight;
    const auto* light = batch.VisualLight;
    using Visual = Common::TS1::VisualLighting;
    auto* color = sprite.Pixel;
    const auto& src = sprite.SrcRect;
    const auto& dst = sprite.AbsoluteDestRect;
    if (!color || !color->HasColor() || color->Width <= 0 || color->Height <= 0 ||
        dst.Width <= 0 || dst.Height <= 0 || src.Width <= 0 || src.Height <= 0) return;
    const int x = dst.X - int(scroll.X), y = dst.Y - int(scroll.Y);
    if (x >= _Building->Width || y >= _Building->Height ||
        x + dst.Width <= 0 || y + dst.Height <= 0) return;

    const bool hasDepth = sprite.RenderMode == _2DBatchRenderMode::Z_BUFFER ||
        sprite.RenderMode == _2DBatchRenderMode::WALL;
    auto* depth = hasDepth && sprite.Depth && sprite.Depth->Alpha8 &&
        sprite.Depth->Width > 0 && sprite.Depth->Height > 0 ? sprite.Depth : nullptr;
    auto* mask = sprite.RenderMode == _2DBatchRenderMode::WALL && sprite.Mask &&
        sprite.Mask->HasColor() && sprite.Mask->Width > 0 && sprite.Mask->Height > 0 ? sprite.Mask : nullptr;
    const bool grayscale = hasDepth && sprite.Room == 65533;
    const bool opaque = sprite.OriginalOpaqueObject && !sprite.PlacementRejected &&
        !grayscale && depth && color->Palette;
    const bool visual = light && sprite.VisualSample >= 0 &&
        light->IsKey(uint16_t(sprite.VisualSample));
    int tone = -1;
    if (visual) {
        const auto key = sprite.VisualSample;
        tone = key == Visual::BaseKey ? 32 : key == Visual::JunctionKey ?
            light->JunctionAmbientTone : light->Tones[key - Visual::FirstKey];
    }
    const bool fractional = visual && !grayscale && sprite.OriginalFractionalObject &&
        !sprite.PlacementRejected && depth && color->Palette;
    const auto spatial = batch.PrepareSurfaceLight(sprite);
    const SpriteKey key{color, depth, mask, src.X, src.Y, src.Width, src.Height,
        dst.Width, dst.Height, sprite.FlipHorizontally, sprite.FlipVertically,
        opaque, tone, grayscale, sprite.PlacementRejected, fractional, spatial.Key};
    auto existing = _SpriteImages.find(key);
    uint32_t imageIndex;
    if (existing != _SpriteImages.end()) imageIndex = existing->second;
    else {
        auto image = std::make_shared<PortableSceneImage>();
        image->width = dst.Width;
        image->height = dst.Height;
        image->from_palette = color->Palette != nullptr;
        const size_t pixels = size_t(dst.Width) * dst.Height;
        image->rgba.reserve(pixels);
        if (depth) image->depth.reserve(pixels);
        const auto emitPixels = [&](auto precomputed, const std::array<int,3>* columns, const std::array<int,3>* rows) {
            for (int row = 0; row < dst.Height; ++row) for (int column = 0; column < dst.Width; ++column) {
                double u=0,v=0;
                int px,py;
                if constexpr (decltype(precomputed)::value) {
                    px=columns[column][0];py=rows[row][0];
                } else {
                    u = src.X + (sprite.FlipHorizontally ? 1.0 - (column + .5) / dst.Width :
                        (column + .5) / dst.Width) * src.Width;
                    v = src.Y + (sprite.FlipVertically ? 1.0 - (row + .5) / dst.Height :
                        (row + .5) / dst.Height) * src.Height;
                    px = Texel(u, color->Width, color->Width);
                    py = Texel(v, color->Height, color->Height);
                }
                auto c = Read(*color, px, py);
                if (mask) {
                    int mx,my;
                    if constexpr (decltype(precomputed)::value) {
                        mx=columns[column][1];my=rows[row][1];
                    } else {
                        mx = Texel(u, color->Width, mask->Width);
                        my = Texel(v, color->Height, mask->Height);
                    }
                    c.A = Read(*mask, mx, my).A;
                }
                if (opaque) {
                    const auto sample = size_t(py) * color->Width + px;
                    if (c.A || (color->ZeroAlphaRunBits &&
                        (color->ZeroAlphaRunBits[sample / 8] & (1u << (sample % 8))))) c.A = 255;
                }
                if (hasDepth && (c.A <= 2 || (fractional && (c.A >> 3) < 8))) c.A = 0;
                if (spatial.Count) {
                    const auto value = spatial.Tone(column, row, batch.SpatialSamples, batch.SpatialInvalidCoordinates);
                    const auto lit = Common::TS1::PresentVisual565(c, value);
                    c.R = lit.R; c.G = lit.G; c.B = lit.B;
                } else if (visual) {
                    const auto lit = light->Transform(c, uint16_t(sprite.VisualSample));
                    c.R = lit.R; c.G = lit.G; c.B = lit.B;
                }
                if (grayscale || sprite.PlacementRejected) {
                    const unsigned gray = (c.R * 77u + c.G * 151u + c.B * 28u) >> 8;
                    if (sprite.PlacementRejected) {
                        c.R = uint8_t((3 * gray + 255) / 4);
                        c.G = c.B = uint8_t(3 * gray / 4);
                    } else c.R = c.G = c.B = uint8_t(gray);
                }
                image->rgba.push_back(Pack(c));
                if (depth) {
                    int zx,zy;
                    if constexpr (decltype(precomputed)::value) {
                        zx=columns[column][2];zy=rows[row][2];
                    } else {
                        zx = Texel(u, color->Width, depth->Width);
                        zy = Texel(v, color->Height, depth->Height);
                    }
                    image->depth.push_back(depth->Alpha8[size_t(zy) * depth->Width + zx]);
                }
            }
        };
        if (PrecomputeTexelAxes) {
            // Each sample coordinate depends on only one destination axis.
            // Preserve the legacy double rounding and clamps exactly.
            const auto axis = [](int position,int destination,int start,int size,bool flip,
                                 int colorSize,int maskSize,int depthSize) {
                const double coordinate = start + (flip ? 1.0 - (position + .5) / destination :
                    (position + .5) / destination) * size;
                return std::array<int,3>{Texel(coordinate,colorSize,colorSize),
                    maskSize ? Texel(coordinate,colorSize,maskSize) : 0,
                    depthSize ? Texel(coordinate,colorSize,depthSize) : 0};
            };
            // Reusable coordinate scratch; no resources or image identity stored.
            static thread_local std::vector<std::array<int,3>> columns,rows;
            bool ready = false;
            try {
                columns.resize(dst.Width);
                rows.resize(dst.Height);
                ready = true;
            } catch (const std::bad_alloc&) {
                // The optional coordinate tables need not force a software fallback.
            }
            if (ready) {
                for (int column=0;column<dst.Width;++column)
                    columns[column]=axis(column,dst.Width,src.X,src.Width,sprite.FlipHorizontally,
                        color->Width,mask ? mask->Width : 0,depth ? depth->Width : 0);
                for (int row=0;row<dst.Height;++row)
                    rows[row]=axis(row,dst.Height,src.Y,src.Height,sprite.FlipVertically,
                        color->Height,mask ? mask->Height : 0,depth ? depth->Height : 0);
                // A surface with one visual tone can share the exact RGB conversion
                // across all uses of a palette index. Alpha and depth still use
                // their own texel coordinates, including on transparent pixels.
                if (ShadeIndexedSurfaces && !color->Data && color->Alpha && depth &&
                    visual && !spatial.Count && !opaque && !fractional && !grayscale &&
                    !sprite.PlacementRejected && (!mask || (!mask->Data && mask->Alpha))) {
                    std::array<uint32_t,256> shaded{};
                    // Prove all three source lanes are contiguous once. Rows
                    // may still be flipped, clamped, scaled or repeated.
                    const int channel=mask ? 1 : 0;
                    const auto origin=columns[0];
                    bool linear=Utils::PortableRasterRows;
                    for (int x=1;linear && x<dst.Width;++x)
                        linear=columns[x][0]==origin[0]+x &&
                            columns[x][channel]==origin[channel]+x && columns[x][2]==origin[2]+x;
                    // SPR and SPR2 pad their palette to 256 entries before
                    // exposing it. Large contiguous planes use the same light
                    // sample throughout. Resolve RGB outside of the pixel loop.
                    const bool dense=linear && pixels>=4096;
                    if (dense) {
                        for (size_t i=0;i<shaded.size();++i)
                            shaded[i]=Pack(light->Transform(color->Palette[i],
                                uint16_t(sprite.VisualSample))) & 0xffffffu;
                    }
                    if (linear) {
                        image->rgba.resize(pixels);
                        image->depth.resize(pixels);
                    }
                    for (int row=0;row<dst.Height;++row) {
                        const size_t base=size_t(rows[row][0])*color->Width;
                        const auto* indices=color->Index+base;
                        const auto* alpha=mask ? mask->Alpha+size_t(rows[row][1])*mask->Width :
                            color->Alpha+base;
                        const auto* z=depth->Alpha8+size_t(rows[row][2])*depth->Width;
                        if (linear) {
                            const size_t offset=size_t(row)*dst.Width;
                            std::copy_n(z+origin[2],dst.Width,image->depth.data()+offset);
                            auto* out=image->rgba.data()+offset;
                            if (dense) {
                                const auto* in=indices+origin[0];
                                const auto* coverage=alpha+origin[channel];
                                if (Utils::PortableCoverageBlocks) {
                                    ExpandCoverageBlocks(out,in,coverage,dst.Width,shaded.data());
                                    continue;
                                }
                                for (int x=0;x<dst.Width;++x) {
                                    const uint32_t a=coverage[x];
                                    out[x]=shaded[in[x]] | (a>2 ? a<<24 : 0u);
                                }
                                continue;
                            }
                            for (int x=0;x<dst.Width;++x) {
                                auto& rgb=shaded[indices[origin[0]+x]];
                                if (!rgb) rgb=(Pack(light->Transform(color->Palette[indices[origin[0]+x]],
                                    uint16_t(sprite.VisualSample))) & 0xffffffu) | 0x1000000u;
                                const auto a=alpha[origin[channel]+x];
                                out[x]=(rgb&0xffffffu) | (a>2 ? uint32_t(a)<<24 : 0u);
                            }
                            continue;
                        }
                        for (int column=0;column<dst.Width;++column) {
                            const auto& sample=columns[column];
                            const uint8_t index=indices[sample[0]];
                            auto& rgb=shaded[index];
                            // Bit 24 marks a populated slot even for black. Read
                            // only indices actually present in this image.
                            if (!rgb) rgb=(Pack(light->Transform(color->Palette[index],
                                uint16_t(sprite.VisualSample))) & 0xffffffu) | 0x1000000u;
                            const auto a=alpha[sample[channel]];
                            image->rgba.push_back((rgb & 0xffffffu) | (a>2 ? uint32_t(a)<<24 : 0u));
                            image->depth.push_back(z[sample[2]]);
                        }
                    }
                } else emitPixels(std::true_type{},columns.data(),rows.data());
            } else emitPixels(std::false_type{},nullptr,nullptr);
        } else emitPixels(std::false_type{},nullptr,nullptr);
#if defined(__vita__)
        image = Common::VitaMemoryTrace::TrackImage(std::move(image), Common::VitaMemoryTrace::ImageKind::World);
#endif
        std::shared_ptr<const PortableSceneImage> ready = std::move(image);
#if defined(ODH_VITA_TERRAIN_STRIPS)
        if (ReuseMediumImages && camera.Zoom == WorldZoom::Medium) {
            if (!_MediumImages) _MediumImages.reset(new (std::nothrow) PortableZoomImages<PortableSceneImage>);
            if (_MediumImages) ready = _MediumImages->Match(_Images.size(), std::move(ready));
        }
#endif
        imageIndex = AddImage(std::move(ready));
        _SpriteImages.emplace(key, imageIndex);
    }
    const auto tint = ambient && hasDepth && !visual && !grayscale ?
        ambient[sprite.Room] : st::Color::White();
    const auto back = sprite.AbsoluteWorldPosition + _2DWorldBatch::BackOffForRot(camera.Rotation);
    const auto front = back + _2DWorldBatch::FrontDirForRot(camera.Rotation);
    float backDepth = camera.Depth(back);
    const float step = (camera.Depth(front) - backDepth) / (255.f * .4f);
    if (hasDepth && !depth) backDepth += 255.f * step;
    const uint8_t order=sprite.RenderMode==_2DBatchRenderMode::NO_DEPTH?0:
        sprite.RenderMode==_2DBatchRenderMode::Z_BUFFER?1:2;
    _Building->Sprites.push_back({imageIndex,x,y,sprite.ObjectID,backDepth,step,Pack(tint),hasDepth,order});
}

void PortableSceneCollector::SetAvatarReadModel(std::shared_ptr<const PortableAvatarReadModel> snapshot) {
    if (_Building) _Building->AvatarReadModel=std::move(snapshot);
}

void PortableSceneCollector::SubmitTriangle(const Vitaboy::Texture& texture,
        PortableSceneTriangle triangle) {
    if (!_Active || texture.Width <= 0 || texture.Height <= 0) return;
    auto found = _AvatarImages.find(&texture);
    if (found != _AvatarImages.end()) triangle.ImageIndex = found->second;
    else {
        auto image = std::make_shared<PortableSceneImage>();
        image->width = texture.Width;
        image->height = texture.Height;
        image->from_palette = texture.Paletted;
        image->rgba.reserve(size_t(texture.Width) * texture.Height);
        for (int y = 0; y < texture.Height; ++y)
            for (int x = 0; x < texture.Width; ++x) image->rgba.push_back(texture.Fetch(x,y));
#if defined(__vita__)
        image = Common::VitaMemoryTrace::TrackImage(std::move(image), Common::VitaMemoryTrace::ImageKind::Avatar);
#endif
        triangle.ImageIndex = AddImage(std::move(image));
        _AvatarImages.emplace(&texture, triangle.ImageIndex);
    }
    for (int i = 0; i < 3; ++i) {
        triangle.U[i] *= texture.Width;
        triangle.V[i] *= texture.Height;
    }
    _Building->Triangles.push_back(triangle);
}

PortableSceneCollector::AvatarPose PortableSceneCollector::PlanAvatar(int32_t identity,
        uint64_t context, uint64_t pose, st::Vector3 position, bool priority, bool countBuild) {
    auto found=_AvatarMeshes.find(identity);
    if (found!=_AvatarMeshes.end() && _Building && found->second.Context==context) {
        const auto& cached=found->second;
        const float dx=position.X-cached.Position.X,dy=position.Y-cached.Position.Y;
        if (cached.Pose==pose) return AvatarPose::Reuse;
        // Selected and nearby Sims stay current. Camera, material and light
        // changes invalidate the context, as do movement and pose age.
        const bool deferred=!priority && !cached.Triangles.empty() && _OtherPoses>=3 &&
            _SceneFrame-cached.LastFrame<3 && dx*dx+dy*dy<=1.f &&
            std::abs(position.Z-cached.Position.Z)<0.5f;
        if (deferred) return AvatarPose::Defer;
    }
    if (countBuild && !priority) ++_OtherPoses;
    return AvatarPose::Build;
}

size_t PortableSceneCollector::AppendAvatar(int32_t identity, AvatarPose decision) {
    auto& cached=_AvatarMeshes.at(identity);
    _Building->Triangles.insert(_Building->Triangles.end(),cached.Triangles.begin(),cached.Triangles.end());
    if (PortableSceneFramePool::Enabled) cached.LastUsed=_SceneFrame;
    else _UsedAvatars.insert(identity);
    if (decision==AvatarPose::Defer) ++_Building->AvatarPosesDeferred;
    else ++_Building->AvatarPosesReused;
    return cached.Triangles.size();
}

bool PortableSceneCollector::ReuseAvatar(int32_t identity, uint64_t context, uint64_t pose,
        st::Vector3 position, bool priority, size_t& triangles) {
    const auto decision=PlanAvatar(identity,context,pose,position,priority,false);
    if (decision==AvatarPose::Build) return false;
    triangles=AppendAvatar(identity,decision);
    return true;
}

void PortableSceneCollector::SaveAvatar(int32_t identity, uint64_t context, uint64_t pose,
        st::Vector3 position, bool priority, size_t first, bool counted) {
    auto& cached=_AvatarMeshes[identity];
    cached.Context=context;cached.Pose=pose;cached.LastFrame=_SceneFrame;cached.Position=position;
    cached.Triangles.assign(_Building->Triangles.begin()+first,_Building->Triangles.end());
    if (PortableSceneFramePool::Enabled) cached.LastUsed=_SceneFrame;
    else _UsedAvatars.insert(identity);
    ++_Building->AvatarPosesBuilt;
    if (!priority && !counted) ++_OtherPoses;
}

void PortableSceneCollector::Finish() {
    if (!_Active) return;
    _Building->ImageGeneration = _ImageGeneration;
    _Building->TerrainGeneration = _TerrainGeneration;
    _Building->Terrain = _Terrain;
#if defined(ODH_VITA_TERRAIN_STRIPS)
    _Building->TerrainScroll = _TerrainScroll;
#endif
    _Building->Images = _Images;
    _Frames.Prime(*_Building);
    _Latest = std::move(_Building);
    for(auto it=_Objects.begin();it!=_Objects.end();) {
        if(PortableSceneFramePool::Enabled?it->second.LastUsed!=_SceneFrame:!_UsedObjects.count(it->first))it=_Objects.erase(it);
        else ++it;
    }
    for(auto it=_RawObjects.begin();it!=_RawObjects.end();) {
        if(PortableSceneFramePool::Enabled?it->second.LastUsed!=_SceneFrame:!_UsedObjects.count(it->first))it=_RawObjects.erase(it);
        else ++it;
    }
    for(auto it=_AvatarMeshes.begin();it!=_AvatarMeshes.end();) {
        if(PortableSceneFramePool::Enabled?it->second.LastUsed!=_SceneFrame:!_UsedAvatars.count(it->first))it=_AvatarMeshes.erase(it);
        else ++it;
    }
    _Active = false;
}

bool PortableSceneCollector::AppendArchitecture() {
    if (!_Architecture || !_Building) return false;
    if (_SpriteGroups) _Building->ArchitectureSprites=_Architecture;
    else _Building->Sprites.insert(_Building->Sprites.end(),_Architecture->begin(),_Architecture->end());
    return true;
}

void PortableSceneCollector::SaveArchitecture() {
    if (_SpriteGroups) {
        _Architecture=std::make_shared<PortableSpriteGroup>(std::move(_Building->Sprites));
        _Building->Sprites.clear();
        _Building->ArchitectureSprites=_Architecture;
    } else _Architecture=std::make_shared<PortableSpriteGroup>(_Building->Sprites);
}

bool PortableSceneCollector::AppendObject(uintptr_t identity) {
    if (_RawObjectsEnabled) {
        const auto raw=_RawObjects.find(identity);
        if (raw!=_RawObjects.end()) {
#if defined(ODH_VITA_TERRAIN_STRIPS)
            if (PortableCameraWork::StreamMovingGroups && !raw->second.LastUsed) return false;
#endif
            if (raw->second.PotentiallyVisible) {
                _Building->ObjectSprites.push_back(nullptr);
                _Building->RawObjectSprites.push_back(raw->second.Group);
            }
            if (PortableSceneFramePool::Enabled) raw->second.LastUsed=_SceneFrame;
            else _UsedObjects.insert(identity);
            return true;
        }
    }
    auto found=_Objects.find(identity);
    if (found==_Objects.end() || !_Building) return false;
    const auto& group=found->second.Group;
    if (_SpriteGroups) {
        _Building->ObjectSprites.push_back(group);
        if (_RawObjectsEnabled) _Building->RawObjectSprites.push_back(nullptr);
    }
    else _Building->Sprites.insert(_Building->Sprites.end(),group->begin(),group->end());
    if (PortableSceneFramePool::Enabled) found->second.LastUsed=_SceneFrame;
    else _UsedObjects.insert(identity);
    return true;
}

void PortableSceneCollector::SaveObject(uintptr_t identity,size_t first) {
    const auto begin=_Building->Sprites.begin()+first;
    auto group=std::make_shared<PortableSpriteGroup>(begin,_Building->Sprites.end());
    if (_SpriteGroups) {
        // The consumer draws each batch mode globally, preserving the authored
        // order of the objects. An unchanged object never sorts its sprites again.
        std::stable_sort(group->begin(),group->end(),
            [](const auto& a,const auto& b){return a.OrderMode<b.OrderMode;});
        _Building->ObjectSprites.push_back(group);
        if (_RawObjectsEnabled) _Building->RawObjectSprites.push_back(nullptr);
        _Building->Sprites.erase(begin,_Building->Sprites.end());
    }
    _RawObjects.erase(identity);
    _Objects[identity]={std::move(group),_SceneFrame};
    if (!PortableSceneFramePool::Enabled) _UsedObjects.insert(identity);
}

void PortableSceneCollector::SaveRawObject(uintptr_t identity,PortableRawSpriteGroup group) {
#if !defined(ODH_VITA_TERRAIN_STRIPS)
    auto packet=std::make_shared<PortableRawSpriteGroup>(std::move(group));
#endif
    // Raw screen coordinates are fixed for this captured group. A camera,
    // dimension or visual-command change invalidates the group cache. Omit
    // completely invisible groups from the consumer's packet without
    // discarding their immutable source descriptors. Unknown headers stay.
    bool visible=false;
#if defined(ODH_VITA_TERRAIN_STRIPS)
    group.Visit([&](const PortableRawSprite& sprite) {
#else
    packet->Visit([&](const PortableRawSprite& sprite) {
#endif
        if (visible) return;
        const auto& asset=sprite.Asset;
        visible=!asset || !asset->HasHeader || ((asset->KnownFlags&3)==3 &&
            sprite.Visible(asset->KnownWidth,asset->KnownHeight,_Building->Width,_Building->Height));
    },false);
    _Objects.erase(identity);
#if defined(ODH_VITA_TERRAIN_STRIPS)
    // A known hidden instance needs only its visibility decision. New
    // commands force a fresh placement before it can be appended again.
    std::shared_ptr<PortableRawSpriteGroup> packet;
    if (visible || !PortableCameraWork::StreamMovingGroups)
        packet=std::make_shared<PortableRawSpriteGroup>(std::move(group));
#endif
    _RawObjects[identity]={packet,visible,_SceneFrame};
    if (visible) {
        _Building->ObjectSprites.push_back(nullptr);
        _Building->RawObjectSprites.push_back(std::move(packet));
    }
    if (!PortableSceneFramePool::Enabled) _UsedObjects.insert(identity);
}

std::shared_ptr<const PortableRawAppearance> PortableSceneCollector::FindRawAppearance(const RawAppearanceKey& key) const {
    const auto found=_RawAppearances.find(key);
    return found==_RawAppearances.end()?nullptr:found->second;
}

void PortableSceneCollector::RememberRawAppearance(const RawAppearanceKey& key,std::shared_ptr<const PortableRawAppearance> value) {
    if (_RawAppearances.size()>=512) _RawAppearances.clear();
    _RawAppearances.emplace(key,std::move(value));
}

std::shared_ptr<const PortableRawSpriteAsset> PortableSceneCollector::DescribeRawAsset(
        FSO::Files::Formats::IFF::Chunks::SPR2& sprite,const FSO::Files::Formats::IFF::Chunks::SPR2Frame& frame) {
    auto found=_RawAssets.find(&frame);
    if (found!=_RawAssets.end()) return found->second;
    auto* iff=sprite.ChunkParent;
    if (_RawAssets.size()>=2048) return {};
    if (!iff || iff->SourcePath.empty() || sprite.AddedByPatch || !frame.PixelData.empty() ||
        frame.SrcOffset<0 || frame.SrcSize<16 || frame.SrcSize>256*1024)
        return {};
    auto palettes=_RawPalettes.find(iff);
    if (palettes==_RawPalettes.end()) {
        auto captured=std::make_shared<std::vector<PortableSpritePalette>>();
        for (auto* palette:iff->List<FSO::Files::Formats::IFF::Chunks::PALT>()) {
            PortableSpritePalette entry;
            entry.ID=palette->ChunkID;
            std::copy_n(palette->Colors.begin(),std::min<size_t>(256,palette->Colors.size()),entry.Colors.begin());
            captured->push_back(std::move(entry));
        }
        palettes=_RawPalettes.emplace(iff,std::move(captured)).first;
    }
    auto asset=std::make_shared<PortableRawSpriteAsset>();
    asset->Path=iff->SourcePath;asset->Offset=frame.SrcOffset;asset->Length=frame.SrcSize;
    asset->Version=frame.EncodedVersion();asset->DefaultPalette=sprite.DefaultPaletteID;
    asset->KnownWidth=frame.HasEncodedHeader?frame.EncodedWidth:frame.Width;
    asset->KnownHeight=frame.HasEncodedHeader?frame.EncodedHeight:frame.Height;
    asset->KnownFlags=frame.EncodedFlags;asset->HasHeader=frame.HasEncodedHeader;
    asset->Palettes=palettes->second;
    _RawAssets.emplace(&frame,asset);
    return asset;
}

void PortableSceneCollector::FinishObjectGroup(size_t first) {
    // The CPU batch draws modes in three global passes, preserving submission
    // order within a pass. The fallback captures all objects as a single group.
    auto begin=_Building->Sprites.begin()+first;
    std::stable_sort(begin,_Building->Sprites.end(),
        [](const auto& a,const auto& b){return a.OrderMode<b.OrderMode;});
    if (_SpriteGroups && begin!=_Building->Sprites.end()) {
        _Building->ObjectSprites.push_back(std::make_shared<PortableSpriteGroup>(begin,_Building->Sprites.end()));
        if (_RawObjectsEnabled) _Building->RawObjectSprites.push_back(nullptr);
        _Building->Sprites.erase(begin,_Building->Sprites.end());
    }
}

#if defined(ODH_VITA_TERRAIN_STRIPS)
void PortableSceneCollector::InvalidateCommands(bool keepRawAppearances) {
#else
void PortableSceneCollector::InvalidateCommands() {
#endif
    _Architecture.reset();
    _Objects.clear();
#if defined(ODH_VITA_TERRAIN_STRIPS)
    if (keepRawAppearances && PortableCameraWork::StreamMovingGroups &&
        PortableSceneFramePool::Enabled) {
        // Retain the table nodes only. Invalidate placement, release our
        // reference to the packet and let Finish prune departed objects.
        for (auto& entry:_RawObjects) entry.second={};
    } else
#endif
    _RawObjects.clear();
    // A pure translation changes the visible instances and their placement.
    // The appearance stores only sprite-local geometry and the source assets.
#if defined(ODH_VITA_TERRAIN_STRIPS)
    if (!keepRawAppearances) _RawAppearances.clear();
#else
    _RawAppearances.clear();
#endif
    _UsedObjects.clear();
}

void PortableSceneCollector::InvalidateImages() {
    if (_Active) {
        _ResetNextFrame = true;
        return;
    }
    _SpriteImages.clear();
    _ShadowImages.clear();
    _RawAssets.clear();_RawPalettes.clear();
    _AvatarImages.clear();
    _Images.clear();
    InvalidateCommands();
    _AvatarMeshes.clear();
    _UsedAvatars.clear();
    ++_ImageGeneration;
    _ImageBytes = 0;
    _ResetNextFrame = false;
}

void PortableSceneCollector::Invalidate() {
    _Active = false;
    _Building.reset();
    _Latest.reset();
    _Frames.Reset();
    _Terrain.reset();
#if defined(ODH_VITA_TERRAIN_STRIPS)
    _LiveGround.reset();
    _GroundHasGrid = false;
    _MediumImages.reset();
    DropZoomGround();
    _TerrainRoll.reset();
    _TerrainScroll={};
#endif
    InvalidateImages();
    ++_TerrainGeneration;
}
}
