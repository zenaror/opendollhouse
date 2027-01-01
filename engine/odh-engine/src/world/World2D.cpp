/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.LotView.World2D (World/World2D.cs)
#include "world/utils/ArchitectureProjection.h"
#include "world/World2D.h"
#include "world/utils/MosaicDepth.h"
#include "world/WorldState.h"
#include "world/PortableScene.h"
#if defined(ODH_VITA_TERRAIN_STRIPS)
#include "world/utils/PortableTerrainWork.h"
#endif
#include "common/TS1/TS1TerrainLighting.h"
#include "common/VitaLotTrace.h"
#include "common/VitaReplayFloorTrace.h"
#include "world/model/Blueprint.h"
#include "world/utils/_2DWorldBatch.h"
#include "content/ContentManager.h"
#include "content/WorldFloorProvider.h"
#include "files/formats/iff/chunks/SPR2.h"
#if defined(__vita__)
#include "files/FilePool.h"
#endif
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unordered_set>
#include <limits>
#include <cstring>
#include <algorithm>

namespace FSO { namespace LotView {

#if defined(__vita__)
namespace vitaTrace = FSO::Common::VitaLotTrace;
#endif

using namespace FSO::LotView::Model;
using namespace FSO::LotView::Components;

static WorldObjectRenderInfo* GetRenderInfo(WorldComponent* component) {
    auto obj = dynamic_cast<ObjectComponent*>(component);
    return (obj == nullptr) ? nullptr : &obj->renderInfo;
}

// Old and current source viewports in the same buffer coordinate system. The
// overlap is reusable where neither clip boundary can affect a four-pixel
// strip. Include the vacated area so the overscan also matches a cold render.
static std::vector<st::Rectangle> TerrainPanAreas(const st::Rectangle& old, const st::Rectangle& view,
                                                   int stripHeight, int bufferWidth, int bufferHeight
#if defined(ODH_VITA_TERRAIN_STRIPS)
                                                   , bool worldDither=false
#endif
                                                   ) {
    std::vector<st::Rectangle> areas;
    const int dx = view.X-old.X, dy = view.Y-old.Y;
    if (!dx && !dy) return areas;
    const int left = std::max<int32_t>(0,std::min(old.Left(),view.Left()));
    const int top = std::max<int32_t>(0,std::min(old.Top(),view.Top()));
    const int right = std::min<int32_t>(bufferWidth,std::max(old.Right(),view.Right()));
    const int bottom = std::min<int32_t>(bufferHeight,std::max(old.Bottom(),view.Bottom()));
    const auto add = [&](int x0, int y0, int x1, int y1) {
        if (x1>x0 && y1>y0) areas.emplace_back(x0,y0,x1-x0,y1-y0);
    };
    // A vertical move by an odd number of displayed pixels swaps both dither
    // rows even in the interior. Floor sprites can occlude or blend with this
    // terrain, so redraw their normal layer order across the changed view.
    const int marginX = dx ? 3 : 0;
#if defined(ODH_VITA_TERRAIN_STRIPS)
    const int marginY = dy && !worldDither ? stripHeight+4 : 0;
#else
    const int marginY = dy ? stripHeight+4 : 0;
#endif
    const int x0 = std::max<int32_t>(left,std::max<int32_t>(old.Left(),view.Left())+marginX);
    const int y0 = std::max<int32_t>(top,std::max<int32_t>(old.Top(),view.Top())+marginY);
    const int x1 = std::min<int32_t>(right,std::min<int32_t>(old.Right(),view.Right())-marginX);
    const int y1 = std::min<int32_t>(bottom,std::min<int32_t>(old.Bottom(),view.Bottom())-marginY);
    if (((dy%2)!=0
#if defined(ODH_VITA_TERRAIN_STRIPS)
         && !worldDither
#endif
         ) || x1<=x0 || y1<=y0) {
        add(left,top,right,bottom);
    } else {
        add(left,top,right,y0);
        add(left,y1,right,bottom);
        add(left,y0,x0,y1);
        add(x1,y0,right,y1);
    }
    return areas;
}

bool World2D::ObjectView::SameInputs(const ObjectView& o) const {
    return Object == o.Object && Graphic == o.Graphic && Definition == o.Definition && Position == o.Position &&
        Flags == o.Flags && Flags2 == o.Flags2 &&
        Identity == o.Identity && ObjectID == o.ObjectID && Room == o.Room && Level == o.Level &&
        Direction == o.Direction && Visible == o.Visible && Hidden == o.Hidden &&
        Rejected == o.Rejected;
}

bool World2D::ObjectView::operator==(const ObjectView& o) const {
    return SameInputs(o) && Bounds.X == o.Bounds.X && Bounds.Y == o.Bounds.Y &&
        Bounds.Width == o.Bounds.Width && Bounds.Height == o.Bounds.Height &&
        Partial == o.Partial && Eligible == o.Eligible;
}

bool World2D::CaptureObjects(WorldState& state, bool& memberChanged,bool preparedBoundsValid) {
    const auto bits = [](float value) { uint32_t result; std::memcpy(&result, &value, 4); return uint64_t(result); };
    const auto& bounds = state.ThumbnailGroundBounds;
    FrameView={{uint64_t(state.DrawOOB) | (uint64_t(state.RenderingThumbnail) << 1) |
        (uint64_t(state.SimpleTerrain) << 2) | (uint64_t(state.DrawRoofs) << 3) |
        (uint64_t(state.DynamicCutaway) << 4) | (uint64_t(state.OriginalSpriteAntialiasing) << 5) |
        (uint64_t(state.PortableRawObjects) << 6),
        uint64_t(bounds.X), uint64_t(bounds.Y),
        uint64_t(bounds.Width), uint64_t(bounds.Height), uint64_t(state.Zoom()), uint64_t(state.Rotation()),
        uint64_t(state.Level()), uint64_t(state.BuildMode()), bits(state.PreciseZoom()),
        bits(state.WorldSpace.WorldPxWidth), bits(state.WorldSpace.WorldPxHeight),
        bits(state.WorldSpace.CadgeWidth), bits(state.WorldSpace.CadgeBaseLine),
        bits(state.WorldSpace.TilePxWidthHalf), bits(state.WorldSpace.TilePxHeightHalf)}};
    bool changed = !HaveObjectView || FrameView != PreviousView;
    const bool raw=state.PortableScene && state.PortableRawObjects;
    const bool prepared=state.PortableScene && (state.PortablePreparedObjects || raw);
    const bool canReuse=prepared && preparedBoundsValid && !changed && PreviousPreparedObjectView;
    const bool hadMembers = ResolveAllObjects || std::any_of(PreviousObjects.begin(), PreviousObjects.end(),
        [](const ObjectView& view) { return view.Resolved; });
    if (changed && hadMembers) memberChanged = true;
    ObjectViewFallback = false;
    try {
        // The native consumer needs only the current snapshot. When the
        // view is stable, update each slot after comparing its old contents.
        // The software damage path still needs both complete snapshots.
        const bool patchSlots = canReuse && PreviousObjects.size() == Blueprint->Objects.size() &&
            PortableSceneCollector::PatchObjectSlots;
        if (!patchSlots) {
            FrameObjects.clear();
            FrameObjects.reserve(Blueprint->Objects.size());
        }
        size_t cursor = 0;
        for (auto* obj : Blueprint->Objects) {
            const size_t index = cursor++;
            ObjectView view;
            view.Object = obj; view.ObjectID = obj->ObjectID; view.Identity = obj->ID;
            view.Resolved = obj->renderInfo.Composited;
            const auto position=prepared?obj->PreparedDrawPosition():obj->DrawPosition();
            const auto captureInputs=[&](bool visible) {
                view.Position=position;view.Graphic=obj->DGRP;view.Definition=obj->Obj;
                view.Flags=obj->DynamicSpriteFlags;view.Flags2=obj->DynamicSpriteFlags2;
                view.Room=obj->Room;view.Level=obj->Level;view.Direction=int(obj->Direction);
                view.Visible=visible;view.Hidden=obj->CutawayHidden();view.Rejected=obj->PlacementRejected();
            };
            if(prepared)captureInputs(obj->VisibleForRendering());
            if(canReuse && index<PreviousObjects.size() && view.SameInputs(PreviousObjects[index])) {
                const auto& before=PreviousObjects[index];
                if (patchSlots) {
                    // SameInputs covers everything except derived bounds,
                    // eligibility and alpha, all valid under canReuse.
                    PreviousObjects[index].Resolved = view.Resolved;
                    PreviousObjects[index].Changed = false;
                    continue;
                }
                view.Bounds=before.Bounds;view.Eligible=before.Eligible;view.Partial=before.Partial;
            } else {
                bool eligible = obj->VisibleForRendering() && !obj->CutawayHidden() && obj->Level <= state.Level() &&
                    (state.DrawOOB || !(position.X < -2043 && position.Y < -2043));
                if (state.RenderingThumbnail && bounds.Width > 0)
                    eligible &= position.X >= bounds.Left() && position.X < bounds.Right() &&
                        position.Y >= bounds.Top() && position.Y < bounds.Bottom();
                if (eligible && !raw) {
                    view.Bounds = ObjectScreenBounds(obj, state, &position);
                    eligible = view.Bounds.Width > 0 && view.Bounds.X < Origin.X + Composite.Width &&
                        view.Bounds.Y < Origin.Y + Composite.Height && view.Bounds.Right() > Origin.X &&
                        view.Bounds.Bottom() > Origin.Y;
                }
                view.Eligible = eligible;
                if (eligible) {
                    if(!prepared)captureInputs(obj->Visible);
                    if (!raw) view.Partial=obj->PreparedSpriteHasPartialAlpha();
                } else view.Bounds = {};
            }
            // A nonmatching input already proves a changed view.
            view.Changed = patchSlots || !HaveObjectView || index >= PreviousObjects.size() || !(view == PreviousObjects[index]);
            if (view.Changed) {
                changed = true;
                // Object order matters for overlapping translucent sources.
                if (hadMembers && index < PreviousObjects.size() &&
                    (view.Object != PreviousObjects[index].Object ||
                     view.ObjectID != PreviousObjects[index].ObjectID ||
                     view.Identity != PreviousObjects[index].Identity ||
                     view.Definition != PreviousObjects[index].Definition)) memberChanged = true;
            }
            if (patchSlots) PreviousObjects[index] = view;
            else FrameObjects.push_back(view);
        }
        // CapturePortableFrame consumes FrameObjects and swaps them back.
        if (patchSlots) PreviousObjects.swap(FrameObjects);
        else if (FrameObjects.size() != PreviousObjects.size()) {
            changed = true;
            memberChanged |= hadMembers;
        }
    } catch (const std::bad_alloc&) {
        FrameObjects.clear(); ObjectViewFallback = true; memberChanged = true; return true;
    }
    return changed;
}

// Regions can end on non-tile boundaries after conservative group expansion.
// Their edges partition the two coverage masks into cells with constant
// membership. Include exactly the changed cells in one damage rectangle.
static st::Rectangle ChangedResolveCoverage(const std::vector<st::Rectangle>& before,
                                           const std::vector<st::Rectangle>& after,
                                           std::vector<st::Rectangle>* parts) {
    std::vector<int32_t> xs, ys;
    for (const auto* regions : {&before, &after}) {
        for (const auto& r : *regions) {
            xs.push_back(r.Left()); xs.push_back(r.Right());
            ys.push_back(r.Top()); ys.push_back(r.Bottom());
        }
    }
    const auto unique = [](std::vector<int32_t>& values) {
        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
    };
    unique(xs); unique(ys);
    const auto covers = [](const std::vector<st::Rectangle>& regions, int x, int y) {
        return std::any_of(regions.begin(), regions.end(), [=](const st::Rectangle& r) {
            return x >= r.Left() && x < r.Right() && y >= r.Top() && y < r.Bottom();
        });
    };
    st::Rectangle damage{};
    for (size_t y = 1; y < ys.size(); ++y) {
        for (size_t x = 1; x < xs.size(); ++x) {
            if (covers(before, xs[x - 1], ys[y - 1]) == covers(after, xs[x - 1], ys[y - 1])) continue;
            if (parts) parts->emplace_back(xs[x - 1], ys[y - 1], xs[x] - xs[x - 1], ys[y] - ys[y - 1]);
            if (damage.Width == 0) {
                damage = {xs[x - 1], ys[y - 1], xs[x] - xs[x - 1], ys[y] - ys[y - 1]};
            } else {
                const int left = std::min(damage.Left(), xs[x - 1]);
                const int top = std::min(damage.Top(), ys[y - 1]);
                const int right = std::max(damage.Right(), xs[x]);
                const int bottom = std::max(damage.Bottom(), ys[y]);
                damage = {left, top, right - left, bottom - top};
            }
        }
    }
    return damage;
}

// Preserve separate changes in the retained scene. Joining distant sprites
// needlessly reconstructs every intervening static pixel and replays its
// ordered fragments. Bound the number of complete geometry traversals.
static void PlanRetainedDamage(std::vector<st::Rectangle>& rects) {
    constexpr size_t maxPasses = 8;
    const auto area = [](const st::Rectangle& r) { return int64_t(r.Width) * r.Height; };
    const auto enclosure = [](const st::Rectangle& a, const st::Rectangle& b) {
        const int x = std::min(a.Left(), b.Left()), y = std::min(a.Top(), b.Top());
        return st::Rectangle(x, y, std::max(a.Right(), b.Right()) - x, std::max(a.Bottom(), b.Bottom()) - y);
    };
    // Large invalidations can contain hundreds of fragments. Keep planning
    // work bounded even when a screenful of objects changes together.
    if (rects.size() > 64) {
        for (size_t i = 1; i < rects.size(); ++i) rects[0] = enclosure(rects[0], rects[i]);
        rects.resize(1);
        return;
    }
    while (rects.size() > 1) {
        // Pick the pair with the least additional pixel work. When no cheap
        // merge is left, retain disconnected damage up to the traversal cap.
        int64_t bestCost = std::numeric_limits<int64_t>::max();
        size_t first = 0, second = 0;
        for (size_t i = 0; i < rects.size(); ++i) {
            for (size_t j = i + 1; j < rects.size(); ++j) {
                const auto sum = area(rects[i]) + area(rects[j]);
                const auto joined = area(enclosure(rects[i], rects[j]));
                if (rects.size() <= maxPasses && joined * 4 > sum * 5) continue;
                const auto cost = joined - sum;
                if (cost < bestCost) { bestCost = cost; first = i; second = j; }
            }
        }
        if (first == second) break;
        rects[first] = enclosure(rects[first], rects[second]);
        rects.erase(rects.begin() + second);
    }
}

bool World2D::PrepareResolvedGroups(bool& memberChanged, st::Rectangle* coverageDamage,
                                    std::vector<st::Rectangle>* coverageParts) {
    const int tile = Framebuffer::TRANSPARENCY_TILE;
    const int columns = (Composite.Width + tile - 1) / tile;
    const int rows = (Composite.Height + tile - 1) / tile;
    const bool wasAll = ResolveAllObjects;
    std::vector<st::Rectangle> previousRegions;
    previousRegions.swap(ResolveRegions);
    ResolveAllObjects = false;
    for (auto* obj : Blueprint->Objects) obj->renderInfo.Composited = false;
    try {
        if (ObjectViewFallback) throw std::bad_alloc();
        ResolveTiles.assign(size_t(columns) * rows, 0);
        for (auto* layer : {&StaticFloor.Buffer, &StaticWall.Buffer, &StaticObjects.Buffer}) {
            if (layer->Width != Composite.Width || layer->Height != Composite.Height) continue;
            if (layer->TransparencyAll) throw std::bad_alloc(); // bounded whole-composite fallback
            if (layer->Transparency.empty()) continue;
            for (size_t i = 0; i < ResolveTiles.size(); ++i)
                if (layer->IsTransparentTile(i)) ResolveTiles[i] = 1;
        }
        const auto extent = [&](const ObjectView& view) {
            const auto& b = view.Bounds;
            const int x0 = std::clamp<int32_t>((b.X - int(Origin.X) - 2) / tile, 0, columns);
            const int y0 = std::clamp<int32_t>((b.Y - int(Origin.Y) - 2) / tile, 0, rows);
            const int x1 = std::clamp<int32_t>((b.Right() - int(Origin.X) + 2 + tile - 1) / tile, 0, columns);
            const int y1 = std::clamp<int32_t>((b.Bottom() - int(Origin.Y) + 2 + tile - 1) / tile, 0, rows);
            return st::Rectangle(x0, y0, x1 - x0, y1 - y0);
        };
        const auto mark = [&](const st::Rectangle& r) {
            bool added = false;
            for (int y = r.Top(); y < r.Bottom(); ++y) for (int x = r.Left(); x < r.Right(); ++x) {
                auto& selected = ResolveTiles[size_t(y) * columns + x];
                if (!selected) { selected = 1; added = true; }
            }
            return added;
        };
        // Dynamic translucent sources also seed groups. This preserves their
        // authored order relative to cached opaque and translucent neighbours.
        for (const auto& view : FrameObjects) if (view.Eligible && view.Partial) mark(extent(view));
        bool extended = true;
        while (extended) {
            extended = false;
            for (auto& view : FrameObjects) if (view.Eligible) {
                const auto r = extent(view);
                bool touches = false;
                for (int y = r.Top(); y < r.Bottom() && !touches; ++y)
                    for (int x = r.Left(); x < r.Right(); ++x)
                        if (ResolveTiles[size_t(y) * columns + x]) { touches = true; break; }
                if (touches) {
                    extended |= mark(r);
                    view.Object->renderInfo.Composited = true;
                }
            }
        }
        ResolveRegions.clear();
        for (int y = 0; y < rows; ++y) for (int x = 0; x < columns;) {
            if (!ResolveTiles[size_t(y) * columns + x]) { ++x; continue; }
            const int begin = x;
            while (x < columns && ResolveTiles[size_t(y) * columns + x]) ++x;
            auto previous = std::find_if(ResolveRegions.begin(), ResolveRegions.end(), [&](const st::Rectangle& r) {
                return r.X == begin * tile && r.Width == (x - begin) * tile && r.Bottom() == y * tile;
            });
            if (previous != ResolveRegions.end()) previous->Height += tile;
            else ResolveRegions.emplace_back(begin * tile, y * tile, (x - begin) * tile, tile);
        }
        for (auto& r : ResolveRegions) {
            r.Width = std::min(r.Width, Composite.Width - r.X);
            r.Height = std::min(r.Height, Composite.Height - r.Y);
        }
        // Each crop traverses terrain/wall source geometry. Bound that work:
        // dense fragmented coverage uses one conservative bounding crop, with
        // complete bounds of every additional touched object included too.
        if (ResolveRegions.size() > 8) {
            int x0 = Composite.Width, y0 = Composite.Height, x1 = 0, y1 = 0;
            for (const auto& r : ResolveRegions) {
                x0 = std::min<int32_t>(x0, r.Left()); y0 = std::min<int32_t>(y0, r.Top());
                x1 = std::max<int32_t>(x1, r.Right()); y1 = std::max<int32_t>(y1, r.Bottom());
            }
            bool expanded = true;
            while (expanded) {
                expanded = false;
                for (const auto& view : FrameObjects) if (view.Eligible) {
                    const int bx0 = std::max<int32_t>(0, view.Bounds.X - int(Origin.X) - 2);
                    const int by0 = std::max<int32_t>(0, view.Bounds.Y - int(Origin.Y) - 2);
                    const int bx1 = std::min(Composite.Width, view.Bounds.Right() - int(Origin.X) + 2);
                    const int by1 = std::min(Composite.Height, view.Bounds.Bottom() - int(Origin.Y) + 2);
                    if (bx0 >= x1 || by0 >= y1 || bx1 <= x0 || by1 <= y0) continue;
                    view.Object->renderInfo.Composited = true;
                    const int nx0 = std::min(x0, bx0), ny0 = std::min(y0, by0);
                    const int nx1 = std::max(x1, bx1), ny1 = std::max(y1, by1);
                    expanded |= nx0 != x0 || ny0 != y0 || nx1 != x1 || ny1 != y1;
                    x0 = nx0; y0 = ny0; x1 = nx1; y1 = ny1;
                }
            }
            ResolveRegions.assign(1, st::Rectangle(x0, y0, x1 - x0, y1 - y0));
        }
        for (const auto& view : FrameObjects)
            if (view.Resolved != view.Object->renderInfo.Composited) memberChanged = true;
        const bool regionsChanged = ResolveRegions.size() != previousRegions.size() ||
            !std::equal(ResolveRegions.begin(), ResolveRegions.end(), previousRegions.begin(),
                [](const st::Rectangle& a, const st::Rectangle& b) {
                    return a.X == b.X && a.Y == b.Y && a.Width == b.Width && a.Height == b.Height;
                });
        if ((coverageDamage || coverageParts) && regionsChanged && !wasAll) {
            const auto changed = ChangedResolveCoverage(previousRegions, ResolveRegions, coverageParts);
            if (coverageDamage) *coverageDamage = changed;
        }
        memberChanged |= regionsChanged || wasAll;
    } catch (const std::bad_alloc&) {
        ResolveAllObjects = true;
        ResolveTiles.clear(); ResolveRegions.clear();
        for (auto* obj : Blueprint->Objects) obj->renderInfo.Composited = true;
        memberChanged = true;
    }
    return ResolveAllObjects || !ResolveRegions.empty();
}

bool World2D::SpatialRetentionEnabled() const {
#if defined(__vita__)
    return RetainSpatialDamage||vitaTrace::RetainedSpatial;
#else
    return RetainSpatialDamage;
#endif
}

// A missing dependency snapshot requests the original complete repaint. A
// valid empty rectangle means none of the layer's spatial samples changed.
std::optional<st::Rectangle> World2D::ChangedSpatialBounds(const Framebuffer& layer,
        const std::vector<uint8_t>& oldTones,const std::vector<uint8_t>& oldIntensities,
        const FSO::Common::TS1::VisualLighting& current){
    if(!layer.SpatialDependenciesValid||oldTones.size()!=current.Tones.size()||
       oldIntensities.size()!=current.Intensities.size())return {};
    st::Rectangle result;
    for(const auto& entry:layer.SpatialDependencies){
        const size_t index=entry.Sample-FSO::Common::TS1::VisualLighting::FirstKey;
        if(index>=current.Tones.size()||index>=current.Intensities.size())return {};
        if(oldTones[index]==current.Tones[index]&&oldIntensities[index]==current.Intensities[index])continue;
        const auto& bounds=entry.Bounds;
        if(result.Width<=0||result.Height<=0){result=bounds;continue;}
        const int x0=std::min(result.Left(),bounds.Left()),y0=std::min(result.Top(),bounds.Top());
        const int x1=std::max(result.Right(),bounds.Right()),y1=std::max(result.Bottom(),bounds.Bottom());
        result=st::Rectangle(x0,y0,x1-x0,y1-y0);
    }
    return result;
}

void World2D::ReleaseSoftwareLayers() {
    StaticFloor.Buffer = {};
    StaticWall.Buffer = {};
    StaticObjects.Buffer = {};
    Composite = {};
    std::vector<uint32_t>().swap(ReplayFloorColor);
    std::vector<float>().swap(ReplayFloorDepth);
    std::vector<st::Point>().swap(ReplayPrefixRows);
    FrameObjects.clear();
    PreviousObjects.clear();
    ResolveRegions.clear();
    ResolveTiles.clear();
    HaveObjectView=false;
    ResolveAllObjects=false;
    Invalidate();
}

#if defined(ODH_VITA_TERRAIN_STRIPS)
std::vector<st::Rectangle> World2D::RepaintPortableTerrainPan(WorldState& state, st::Point shift) {
    if (!shift.X && !shift.Y) return {};
    const int w=Composite.Width,h=Composite.Height;
    const st::Rectangle viewport(0,0,w,h);
    const st::Rectangle translated(shift.X,shift.Y,w,h);
    auto strips=TerrainPanAreas(translated,viewport,0,w,h,true);
    int64_t area=0;
    for (const auto& strip:strips) area+=int64_t(strip.Width)*strip.Height;
    if (strips.empty() || area>int64_t(w)*h/4) return {};

    // The published image owns the interior. In patch mode the CPU target
    // is scratch for the exposed strips, including their depth test.
    if (!PortableSceneCollector::UseRetainedCameraPan)
        ShiftBuffer(Composite,shift.X,shift.Y);
    struct ResetClip {
        Framebuffer& Buffer;
        ~ResetClip() { Buffer.ResetClip(); }
    } reset{Composite};
    for (const auto& strip:strips) {
        Composite.SetClip(strip.Left(),strip.Top(),strip.Right(),strip.Bottom());
        Composite.ClearRect(strip.Left(),strip.Top(),strip.Right(),strip.Bottom(),ClearColor);
        Blueprint->Terrain->DrawInto(state,Composite);
        ++TerrainPanRedraws;
        TerrainPanPixels+=int64_t(strip.Width)*strip.Height;
    }
    return strips;
}
#endif

void World2D::CapturePortableFrame(WorldState& state,bool commandsChanged,bool terrainChanged,bool textureChanged
#if defined(ODH_VITA_TERRAIN_STRIPS)
    , st::Point terrainPan, bool reuseTerrain, bool panOnly
#endif
) {
    auto* scene=state.PortableScene;
    auto* _2d=state._2D;
    const int bw=Composite.Width,bh=Composite.Height;
    scene->EnableRawObjects(state.PortableRawObjects,state.PortableRawInstances);
    scene->EnableSpriteGroups(state.PortableSpriteGroups||state.PortableRawObjects);
    scene->Begin(bw,bh);
#if defined(__vita__)
    if (PortableSceneCollector::RecordCamera) {
        const auto center=state.CenterTile();
        scene->SetCamera({center.X,center.Y,int(state.Rotation()),int(state.Zoom())});
    }
#endif
#if defined(ODH_VITA_TERRAIN_STRIPS)
    if (commandsChanged) scene->InvalidateCommands(panOnly && PortableSceneCollector::UseRetainedCameraPan);
#else
    if (commandsChanged) scene->InvalidateCommands();
#endif
    struct RestoreBatch {
        WorldState& State;
        Utils::_2DWorldBatch& Batch;
        st::Color Outside;
        ~RestoreBatch() {
            Batch.Target = nullptr;
            Batch.PortableCapture = nullptr;
            State.OutsideColor = Outside;
        }
    } restore{state,*_2d,state.OutsideColor};
    _2d->Target = &Composite;
    _2d->SetScroll(Origin);
    _2d->PortableCapture = scene;
    _2d->SetObjID(0);
    state.OutsideColor = OutsideLight;
    Composite.DeferredOutsideTint = true;
    Composite.CacheLight = AmbientLight;
    Composite.CacheOutsideLight = OutsideLight;
    if (terrainChanged || !scene->HasTerrain()) {
#if defined(ODH_VITA_TERRAIN_STRIPS)
        struct RestoreDither {
            bool Previous=PortableTerrainWork::InWorldDitherTerrain;
            ~RestoreDither() { PortableTerrainWork::InWorldDitherTerrain=Previous; }
        } restoreDither;
        PortableTerrainWork::InWorldDitherTerrain=reuseTerrain;
        auto strips=RepaintPortableTerrainPan(state,terrainPan);
        if (strips.empty()) {
#endif
            Composite.ClearRect(0,0,bw,bh,ClearColor);
            if (Blueprint->Terrain) Blueprint->Terrain->DrawInto(state,Composite);
#if defined(ODH_VITA_TERRAIN_STRIPS)
        }
        scene->SetTerrain(Composite,terrainPan,std::move(strips));
#else
        scene->SetTerrain(Composite);
#endif
    }
    if (!scene->AppendArchitecture()) {
        if (Blueprint->Floors) {
            _2d->Begin(state.Camera()); Blueprint->FloorComp->Draw(state); _2d->End();
        }
        // Keep the stamps with the floor, before walls, objects and avatars.
        if (RenderShadows) ApplyObjectShadows(st::Rectangle(0,0,bw,bh),state);
        if (Blueprint->Walls && Blueprint->WallsAt) {
            _2d->Begin(state.Camera()); Blueprint->WallComp->Draw(state); _2d->End();
        }
        scene->SaveArchitecture();
    }
    bool membership=false;
    CaptureObjects(state,membership,!commandsChanged && !textureChanged);
    const auto firstObject=scene->SpriteCount();
    // Keep the ODH object's authored ordering and reuse prepared commands
    // only when its original visual inputs and bounds match.
    if (!ObjectViewFallback) {
        for (auto& view : FrameObjects) {
            if (!view.Eligible) continue;
            const auto identity=reinterpret_cast<uintptr_t>(view.Object);
            if (!view.Changed && scene->AppendObject(identity)) continue;
            auto* obj=view.Object;
            const auto first=scene->SpriteCount();
            _2d->Begin(state.Camera());
            const auto position=obj->DrawPosition();
            _2d->OffsetPixel(state.WorldSpace.GetScreenFromTile(position));
            _2d->OffsetTile(position);
            _2d->SetObjID(obj->ObjectID);
            if (state.PortableRawObjects) {
                PortableRawSpriteGroup raw;
                const bool captured=state.PortableRawInstances?obj->CaptureRawInstance(state,raw.Instance):obj->CaptureRaw(state,raw.Sprites);
                if (captured) {
                    _2d->End();
                    scene->SaveRawObject(identity,std::move(raw));
                    continue;
                }
            }
            obj->Draw(state);
            _2d->End();
            scene->SaveObject(identity,first);
        }
        PreviousObjects.swap(FrameObjects);
        PreviousView=FrameView;
        HaveObjectView=true;
        PreviousPreparedObjectView=state.PortablePreparedObjects||state.PortableRawObjects;
    } else {
        _2d->Begin(state.Camera());
        for (auto* obj : Blueprint->Objects) {
            if (!obj || obj->Level>state.Level()) continue;
            auto position=obj->DrawPosition();
            const auto bounds=ObjectScreenBounds(obj,state,&position);
            const int x=bounds.X-int(Origin.X),y=bounds.Y-int(Origin.Y);
            if(x>=bw||y>=bh||x+bounds.Width<=0||y+bounds.Height<=0)continue;
            _2d->OffsetPixel(state.WorldSpace.GetScreenFromTile(position));
            _2d->OffsetTile(position);_2d->SetObjID(obj->ObjectID);obj->Draw(state);
        }
        _2d->End();
        HaveObjectView=false;
    }
    scene->FinishObjectGroup(firstObject);
    CompositeValid = true;
    // The software static layers were not refreshed for this frame.
    StaticFloor.Valid = StaticWall.Valid = StaticObjects.Valid = false;
}

void World2D::PreDraw(WorldState& state) {
    if (Blueprint == nullptr) return;
#if defined(__vita__)
    static const bool debugDamage=std::getenv("WORLD_DAMAGE")!=nullptr;
    auto& trace = vitaTrace::Current.PreDraw;
    const auto start = vitaTrace::Enabled ? vitaTrace::Now() : 0;
    const auto ioBefore = vitaTrace::Enabled ? FSO::Files::FilePool::Stats : FSO::Files::IOStats{};
    const vitaTrace::WorldFileScope files;
#else
    const bool debugDamage=std::getenv("WORLD_DAMAGE")!=nullptr;
#endif
    auto pxOffset = state.WorldSpace.GetScreenOffset();
    pxOffset = st::Vector2(-pxOffset.X, -pxOffset.Y);
    auto& damage = Blueprint->Damage;
    auto _2d = state._2D;

    /**
     * Tasks:
     *  If zoom or rotation has changed, redraw all static layers
     *  If scroll has changed, redraw static layer if the scroll is outwith the buffered region
     *  If architecture has changed, redraw appropriate static layer
     *  If there is a new object in the static layer, redraw the static layer
     *  If an objects in the static layer has changed, redraw the static layer and move the object to the dynamic layer
     *  If wall visibility has changed, redraw wall layer (should think about how this works with breakthrough wall mode
     */

    const bool opaqueObjects = state.OriginalSpriteOpaqueCoverage && !state.RenderingThumbnail;
    auto redrawStaticObjects = opaqueObjects != RenderOpaqueObjects;
    RenderOpaqueObjects = opaqueObjects;
    const auto terrainSelection = Blueprint->Terrain && !state.RenderingThumbnail
        ? Blueprint->Terrain->BuildSelectionRevision() : 0;
    auto redrawFloor = terrainSelection != LastTerrainSelectionRevision;
    LastTerrainSelectionRevision = terrainSelection;
    redrawFloor |= state.OriginalSpriteAntialiasing != RenderPondAntialiasing;
    RenderPondAntialiasing = state.OriginalSpriteAntialiasing;
    auto redrawWall = false;

#if defined(ODH_VITA_TERRAIN_STRIPS)
    bool zoomRequested=false;
    bool resetView=redrawFloor || !CompositeValid || !Blueprint->Terrain ||
        Blueprint->Terrain->TerrainDirty || Blueprint->Terrain->DrawGrid;
#endif
    bool gridChanged = false;
    auto recacheWalls = false;
    auto recacheFloors = false;
    auto recacheTerrain = false;
    auto recacheObjects = false;
    bool relight = false;
    bool cutChanged = false;
    bool floorCommandsChanged = false;
    std::vector<st::Rectangle> objDirty; // FSO_CPP: world-pixel areas of the static object layer to redraw

    if (TicksSinceLight++ > 60 * 4) damage.push_back(BlueprintDamage(BlueprintDamageType::LIGHTING_CHANGED));

    // The native collector compares immutable object inputs and membership
    // itself. Software layer damage alone requires validating old pointers.
    const bool nativeRoles=state.PortableScene && state.PortableNativeStaticRoles;
    std::unordered_set<WorldComponent*> live;
    if (!nativeRoles) live.insert(Blueprint->Objects.begin(),Blueprint->Objects.end());

    WorldObjectRenderInfo* info = nullptr;
    unsigned nativeStaticTransitions=0;
    for (auto& item : damage) {
#if defined(__vita__)
        if (vitaTrace::Enabled) {
            if(unsigned(item.Type)<32)trace.DamageMask|=1u<<unsigned(item.Type);
            trace.ZoomChanges += item.Type == BlueprintDamageType::ZOOM || item.Type == BlueprintDamageType::PRECISE_ZOOM;
            trace.RotationChanges += item.Type == BlueprintDamageType::ROTATE;
            trace.ScrollChanges += item.Type == BlueprintDamageType::SCROLL;
        }
#endif
#if defined(ODH_VITA_TERRAIN_STRIPS)
        if (item.Type==BlueprintDamageType::ZOOM) zoomRequested=true;
        if (item.Type==BlueprintDamageType::FLOOR_CHANGED || item.Type==BlueprintDamageType::WALL_CHANGED ||
            item.Type==BlueprintDamageType::LEVEL_CHANGED || item.Type==BlueprintDamageType::ROTATE ||
            item.Type==BlueprintDamageType::PRECISE_ZOOM || item.Type==BlueprintDamageType::ROOM_CHANGED)
            resetView=true;
#endif
        switch (item.Type) {
            case BlueprintDamageType::EDIT_GRID_CHANGED:
                gridChanged = true;
                floorCommandsChanged = true;
                recacheObjects = recacheWalls = true;
                break;
            case BlueprintDamageType::ROTATE:
            case BlueprintDamageType::ZOOM:
            case BlueprintDamageType::LEVEL_CHANGED:
                floorCommandsChanged = true;
                recacheObjects = true;
                recacheWalls = true;
                recacheFloors = true;
                recacheTerrain = true;
                break;
            case BlueprintDamageType::SCROLL:
                // FSO_CPP: handled below by shifting the layers (see World2D.h)
                break;
            case BlueprintDamageType::PRECISE_ZOOM:
                floorCommandsChanged = true;
                redrawFloor = redrawWall = redrawStaticObjects = true;
                break;
            case BlueprintDamageType::LIGHTING_CHANGED: {
                // TS1's F5 Lighting switch gates the spatial masks below.
                // Keep the ambient palette, including for materials that use the RGB fallback.
                Blueprint->GenerateRoomLights(Blueprint->VisualLight.Enabled || state.ObjectLighting);
                state.OutsideColor = Blueprint->RoomColors[1];
                _2d->AmbientLight = Blueprint->RoomColors.data();
                TicksSinceLight = 0;
                // FSO_CPP: C# re-renders the static layers on every lighting tick (every 4s); on the CPU that is
                // expensive, so only do it when a room colour actually changed.
                bool changed = LastRoomColors.size() != Blueprint->Light.size() + 1;
                if (!changed) {
                    for (size_t i = 0; i < Blueprint->Light.size(); i++)
                        if (LastRoomColors[i] != Blueprint->RoomColors[i].PackedValue()) { changed = true; break; }
                }
                if (state.OutsideColor.PackedValue() != LastOutside) changed = true;
                if (changed) {
                    LastRoomColors.resize(Blueprint->Light.size() + 1);
                    for (size_t i = 0; i < Blueprint->Light.size(); i++) LastRoomColors[i] = Blueprint->RoomColors[i].PackedValue();
                    LastOutside = state.OutsideColor.PackedValue();
                    // FSO_CPP: the static layers hold unlit colour + room ids, only the composite is rebuilt
                    relight = true;
                }
                break;
            }
            case BlueprintDamageType::OBJECT_MOVE:
            case BlueprintDamageType::OBJECT_GRAPHIC_CHANGE: {
                // A moved/changed native item is rebuilt through CaptureObjects;
                // it cannot invalidate unrelated retained architecture or groups.
                if (nativeRoles) break;
                /** Redraw if its in static layer **/
                if (item.Component == nullptr || !live.count(item.Component)) {
                    // removed object: it may still be painted in the static layer
                    // FSO_CPP: only the area it covered is redrawn (C# redrew the whole layer)
                    if (item.Component != nullptr) TakeStaticBounds(item.Component, objDirty, recacheObjects);
                    break;
                }
                info = GetRenderInfo(item.Component);
                if (info != nullptr && info->Layer == WorldObjectRenderLayer::STATIC) {
                    TakeStaticBounds(item.Component, objDirty, recacheObjects);
                    info->Layer = WorldObjectRenderLayer::DYNAMIC;
                }
                if (auto oc = dynamic_cast<ObjectComponent*>(item.Component)) oc->DynamicCounter = 0;
                break;
            }
            case BlueprintDamageType::OBJECT_RETURN_TO_STATIC:
                if (nativeRoles) {++nativeStaticTransitions;break;}
                if (item.Component == nullptr || !live.count(item.Component)) break;
                info = GetRenderInfo(item.Component);
                if (info != nullptr && info->Layer == WorldObjectRenderLayer::DYNAMIC) {
                    info->Layer = WorldObjectRenderLayer::STATIC;
                    if (auto oc = dynamic_cast<ObjectComponent*>(item.Component)) {
                        auto r = ObjectScreenBounds(oc, state);
                        if (r.Width > 0) objDirty.push_back(r); // empty sprite: nothing to paint
                    } else recacheObjects = true;
                }
                break;
            case BlueprintDamageType::WALL_CUT_CHANGED:
                cutChanged = true; // FSO_CPP: resolved after the loop (only the changed walls when possible)
                break;
            case BlueprintDamageType::ROOF_STYLE_CHANGED:
                Blueprint->RoofComp.StyleDirty = true;
                if (state.DrawRoofs) recacheWalls = true; // the roof is part of the wall layer
                break;
            case BlueprintDamageType::ROOM_CHANGED:
                floorCommandsChanged = true;
                Blueprint->RoofComp.ShapeDirty = true;
                if (state.DrawRoofs) recacheWalls = true;
                break;
            case BlueprintDamageType::FLOOR_CHANGED:
            case BlueprintDamageType::WALL_CHANGED:
                floorCommandsChanged = true;
                recacheTerrain = true;
                recacheFloors = true;
                recacheWalls = true;
                Blueprint->RoofComp.ShapeDirty = true;
                break;
        }
        if (debugDamage) printf("damage %d -> floor %d wall %d obj %d\n", (int)item.Type, (int)(recacheFloors || recacheTerrain), (int)recacheWalls, (int)recacheObjects);
        if (recacheFloors || recacheTerrain) redrawFloor = true;
        if (recacheWalls) redrawWall = true;
        if (recacheObjects) redrawStaticObjects = true;
    }
    if (gridChanged && (!state.PortableScene || (Blueprint->Terrain && Blueprint->Terrain->TerrainDirty)))
        redrawFloor = recacheTerrain = true;
    damage.clear();
    st::Rectangle cutRect; // buffer-independent world pixels; Width 0 = nothing
    if (cutChanged && !redrawWall) {
        if (!CutDirtyRect(state, cutRect)) redrawWall = true;
        if (debugDamage) printf("cut change: rect %d,%d %dx%d full %d\n", cutRect.X, cutRect.Y, cutRect.Width, cutRect.Height, (int)redrawWall);
    }
    if (redrawWall || cutChanged) {
        LastCut = Blueprint->Cutaway;
        LastCutLevel = state.Level();
        LastDynamicCutaway = state.DynamicCutaway;
    }
    // FSO_CPP: World3D drew the roof every frame when State.DrawRoofs; here it lives in the cached wall layer.
    if (state.DrawRoofs != LastDrawRoofs) { LastDrawRoofs = state.DrawRoofs; redrawWall = true; }

    // Save pictures bind a detached original DAY snapshot. They do not disable
    // room palettes; the simulation clock and live snapshot remain unchanged.
    _2d->AmbientLight = Blueprint->RoomColors.data();
    VisualLight = Blueprint->VisualLight.Enabled ? &Blueprint->VisualLight : nullptr;
    _2d->VisualLight = VisualLight;

    if (recacheTerrain && Blueprint->Terrain)
        Blueprint->Terrain->RegenTerrain(state, Blueprint);

    int32_t bw = (int32_t)state.WorldSpace.WorldPxWidth + SCROLL_BUFFER, bh = (int32_t)state.WorldSpace.WorldPxHeight + SCROLL_BUFFER;
    AmbientLight = Blueprint->RoomColors.data();
#if defined(__vita__) || defined(ODH_VITA_TERRAIN_STRIPS)
    const auto previousOutside = OutsideLight;
#endif
    // Roofs and legacy terrain use the settled outside sprite color.
    OutsideLight = Blueprint->Light.size() > 1 ? Blueprint->RoomColors[1] : state.OutsideColor;
    if (OutsideLight.A == 0) OutsideLight = st::Color::White();
    const bool visualModeChanged = RenderVisualEnabled != (VisualLight != nullptr);
    const bool visualGeometryChanged = VisualLight && RenderVisualGeometry != VisualLight->GeometryGeneration;
    const bool visualChanged = VisualLight && RenderVisualGeneration != VisualLight->Generation;
    const uint64_t spatialGeneration = VisualLight ? VisualLight->SpatialGeneration : 0;
    const uint64_t intensityGeneration = VisualLight ? VisualLight->IntensityGeneration : 0;
    const bool spatialMapChanged = visualModeChanged || spatialGeneration != RenderSpatialGeneration;
    if (spatialMapChanged) {
        HaveSpatialSources = false;
        if (VisualLight) for (const auto& map : VisualLight->SpatialMaps) {
            if (std::any_of(map.begin(),map.end(),[](const auto& cell) { return cell.Slots[0].Dx != 127; })) {
                HaveSpatialSources = true; break;
            }
        }
    }
    bool spatialEnabled = false;
    const bool surfaceLighting = !state.PortableScene || state.PortableSurfaceLighting;
    if (surfaceLighting && VisualLight && HaveSpatialSources && state.ObjectLighting) {
        const auto* content = FSO::Content::Content::Get();
        spatialEnabled = content && SpatialMasks.Prepare(content->BasePath, int(state.Zoom()));
    }
    _2d->SpatialMasks = spatialEnabled ? &SpatialMasks : nullptr;
    _2d->SpatialEnabled = spatialEnabled;
    _2d->SpatialRotation = int(state.Rotation());
    const bool spatialChanged = spatialMapChanged || visualChanged || intensityGeneration != RenderIntensityGeneration ||
        SpatialMasks.Generation() != RenderMaskGeneration ||
        spatialEnabled != RenderSpatialEnabled;
    const bool retainSpatial=SpatialRetentionEnabled();
    st::Rectangle spatialDamage[2];
#if defined(__vita__)
    if(vitaTrace::Enabled){
        trace.InvalidationMask|=(redrawFloor?1u:0u)|(spatialMapChanged?2u:0u)|(visualChanged?4u:0u)|
            (intensityGeneration!=RenderIntensityGeneration?8u:0u)|(SpatialMasks.Generation()!=RenderMaskGeneration?16u:0u)|
            (spatialEnabled!=RenderSpatialEnabled?32u:0u)|(visualGeometryChanged?64u:0u)|
            (StaticFloor.Buffer.HasSpatialSurface?128u:0u)|(StaticWall.Buffer.HasSpatialSurface?256u:0u);
    }
#endif
    if (spatialChanged) {
        // Potential dependencies include layers cached while no sources were
        // active, the option was off, or the ambient used its base palette.
        const bool samplesOnly=retainSpatial&&VisualLight&&!visualGeometryChanged&&!spatialMapChanged&&
            SpatialMasks.Generation()==RenderMaskGeneration&&spatialEnabled==RenderSpatialEnabled;
        auto invalidate=[&](Framebuffer& layer,bool& redraw,st::Rectangle& bounds){
            if(!layer.HasSpatialSurface||redraw)return;
            if(samplesOnly){
                if(!spatialEnabled){
#if defined(__vita__)
                    if(vitaTrace::Enabled)trace.InvalidationMask|=16384u;
#endif
                    return;
                }
                if(auto dirty=ChangedSpatialBounds(layer,PreviousSpatialTones,PreviousSpatialIntensities,*VisualLight)){
                    bounds=*dirty;
#if defined(__vita__)
                    if(vitaTrace::Enabled)trace.InvalidationMask|=bounds.Width>0?32768u:16384u;
#endif
                    return;
                }
            }
            redraw=true;
        };
        invalidate(StaticFloor.Buffer,redrawFloor,spatialDamage[FLOOR]);
        invalidate(StaticWall.Buffer,redrawWall,spatialDamage[WALL]);
        relight = true;
    }
    if(retainSpatial&&VisualLight&&(spatialChanged||PreviousSpatialTones.empty())){
        try{PreviousSpatialTones=VisualLight->Tones;PreviousSpatialIntensities=VisualLight->Intensities;}
        catch(const std::bad_alloc&){PreviousSpatialTones.clear();PreviousSpatialIntensities.clear();}
    }
    RenderSpatialGeneration = spatialGeneration;
    RenderIntensityGeneration = intensityGeneration;
    RenderSpatialEnabled = spatialEnabled;
    RenderMaskGeneration = SpatialMasks.Generation();
    if (visualModeChanged || visualGeometryChanged) redrawFloor = redrawWall = redrawStaticObjects = true;
    bool paletteChanged = visualModeChanged || visualChanged || RenderLighting != (AmbientLight != nullptr) ||
        RenderOutside != OutsideLight.PackedValue() || RenderRoomColors.size() != Blueprint->Light.size();
    if (!paletteChanged) for (size_t i = 0; i < RenderRoomColors.size(); ++i)
        if (RenderRoomColors[i] != Blueprint->RoomColors[i].PackedValue()) { paletteChanged = true; break; }
#if defined(__vita__)
    if(vitaTrace::Enabled&&paletteChanged)trace.InvalidationMask|=512u;
#endif
    if (paletteChanged) {
        RenderLighting = AmbientLight != nullptr;
        RenderOutside = OutsideLight.PackedValue();
        RenderRoomColors.resize(Blueprint->Light.size());
        for (size_t i = 0; i < RenderRoomColors.size(); ++i) RenderRoomColors[i] = Blueprint->RoomColors[i].PackedValue();
        relight = true;
        // Only layers which contain resolved light mixtures depend on the
        // palette during rasterization. Opaque/single-domain layers stay unlit.
        redrawFloor |= !VisualLight && StaticFloor.Buffer.HasPrelit;
        redrawWall |= !VisualLight && StaticWall.Buffer.HasPrelit;
        redrawStaticObjects |= !VisualLight && StaticObjects.Buffer.HasPrelit;
    }
    RenderVisualEnabled = VisualLight != nullptr;
    RenderVisualGeneration = VisualLight ? VisualLight->Generation : 0;
    RenderVisualGeometry = VisualLight ? VisualLight->GeometryGeneration : 0;
    const bool renderShadows = surfaceLighting && state.OriginalObjectShadows && !state.RenderingThumbnail && VisualLight &&
        !Blueprint->ObjectShadows.empty() && PrepareObjectShadowMasks(int(state.Zoom()));
    const bool surfaceRelight = relight;
    const bool shadowChanged = renderShadows != RenderShadows ||
        (renderShadows && ShadowRevision != Blueprint->ObjectShadowRevision);
    if (shadowChanged && !state.PortableScene) relight = true;
    RenderShadows = renderShadows;
    ShadowRevision = Blueprint->ObjectShadowRevision;
    const int terrainPeriod = Blueprint->Terrain ? state.TerrainPeriod : -1;
    const bool trackReceivers = !state.PortableScene && renderShadows && terrainPeriod >= 0 &&
        Blueprint->Terrain->HasOriginalDetailSource(Blueprint->Width);
    if (trackReceivers && !TrackTerrainShadowReceivers) redrawFloor = true;
    if (!trackReceivers && !StaticFloor.Buffer.TerrainShadowReceivers.empty())
        std::vector<uint16_t>().swap(StaticFloor.Buffer.TerrainShadowReceivers);
    TrackTerrainShadowReceivers = trackReceivers;
    const int terrainDetail = terrainPeriod >= 0 ? (state.SimpleTerrain ? 0 : state.TerrainDetail) : -1;
#if defined(__vita__)
    if(vitaTrace::Enabled&&(terrainPeriod!=RenderTerrainPeriod||terrainDetail!=RenderTerrainDetail))trace.InvalidationMask|=1024u;
#endif
#if defined(ODH_VITA_TERRAIN_STRIPS)
    if (state.PortableScene && PortableSceneCollector::PrepareZoomGround &&
        (resetView || terrainPeriod!=RenderTerrainPeriod || terrainDetail!=RenderTerrainDetail ||
         visualGeometryChanged || visualModeChanged || state.RenderingThumbnail))
        state.PortableScene->DropZoomGround();
#endif
    redrawFloor |= terrainPeriod != RenderTerrainPeriod || terrainDetail != RenderTerrainDetail;
    RenderTerrainPeriod = terrainPeriod;
    RenderTerrainDetail = terrainDetail;
    // Roof light is already resolved by its own material pass. It neither
    // follows the sprite outside palette nor requires rebuilding geometry.
    // Settle one input for both the retained WALL layer and fragment replay.
    const auto roofLight = Blueprint->RoofComp.GetLighting();
    const auto roofGeneration = Blueprint->RoofComp.GetRenderGeneration();
    if (!RenderRoofLighting.SameMaterialAs(roofLight) || RenderRoofGeneration != roofGeneration) {
        if (state.DrawRoofs) redrawWall = true;
        RenderRoofLighting = roofLight;
        RenderRoofGeneration = roofGeneration;
    }
    if (auto* scene = state.PortableScene) {
#if defined(__vita__)
        if (vitaTrace::Enabled) trace.NativeStaticTransitions+=nativeStaticTransitions;
#endif
        // The portable GPU owns the retained picture. Only the terrain
        // backing is prepared on the CPU when its inputs change.
        bw = int(state.WorldSpace.WorldPxWidth);
        bh = int(state.WorldSpace.WorldPxHeight);
        const bool dimensions = Composite.Width != bw || Composite.Height != bh;
        const bool camera = !HaveOrigin || Origin != pxOffset;
        const bool clearChanged = ClearColor != RenderClearColor;
        RenderClearColor=ClearColor;
#if defined(ODH_VITA_TERRAIN_STRIPS)
        const bool reuseTerrain=PortableSceneCollector::UseTerrainStrips &&
            Blueprint->Terrain && terrainPeriod>=0 && !state.RenderingThumbnail &&
            state.BuildMode()==0 && !Blueprint->Terrain->DrawGrid;
        const bool terrainModeChanged=WorldDitherTerrain!=reuseTerrain;
        WorldDitherTerrain=reuseTerrain;
        const auto displacement=Origin-pxOffset;
        st::Point terrainPan{};
        bool sameTerrainLight=previousOutside==OutsideLight;
#if defined(__vita__)
        // The retained original terrain stores unlit pixels. A changed room
        // palette still invalidates sprite commands, not the backdrop strips.
        if (state.PortableReuseTerrainOnRoomLight && Composite.DeferredOutsideTint)
            sameTerrainLight=true;
#endif
        if (reuseTerrain && !terrainModeChanged && !dimensions && !clearChanged && !redrawFloor &&
            !StaticFloor.Valid && camera && HaveOrigin && CompositeValid && scene->HasTerrain() &&
            sameTerrainLight &&
            std::abs(displacement.X)<=PortableTerrainWork::MaxPanStep &&
            std::abs(displacement.Y)<=PortableTerrainWork::MaxPanStep) {
            const int dx=int(displacement.X),dy=int(displacement.Y);
            if (displacement.X==float(dx) && displacement.Y==float(dy))
                terrainPan={dx,dy};
        }
#endif
        if (dimensions) Composite.Resize(bw,bh);
        Origin = pxOffset;
        HaveOrigin = true;
        RetainedTarget = nullptr;
        state.TerrainSourceClip = terrainPeriod >= 0 ? st::Rectangle(0,0,bw,bh) : st::Rectangle();
        const bool textureChanged=PortableTextureGeneration!=_2d->TextureGeneration();
        if (textureChanged) {
            scene->InvalidateImages();
            PortableTextureGeneration = _2d->TextureGeneration();
        }
        const bool commandsChanged=dimensions || camera || clearChanged || redrawFloor || gridChanged || redrawWall || cutChanged ||
            relight || visualGeometryChanged || redrawStaticObjects;
        if (shadowChanged && !commandsChanged) scene->InvalidateArchitecture();
        bool terrainRelight=relight;
#if defined(__vita__)
        // The backdrop is rasterized with deferred tint. Room-light changes
        // still rebuild commands and shadows. Actual terrain inputs have
        // their own invalidations above.
        // The grid is depth-tested black over untinted terrain. Relighting
        // must still refresh commands, but need not evict either backdrop.
#if defined(ODH_VITA_TERRAIN_STRIPS)
        const bool editUnlit = PortableTerrainWork::KeepEntryViews &&
            PortableSceneCollector::UseEditGround && Composite.DeferredOutsideTint &&
            terrainPeriod >= 0 && Blueprint->Terrain && !Blueprint->Terrain->TerrainDirty;
#else
        constexpr bool editUnlit = false;
#endif
        if (state.PortableReuseTerrainOnRoomLight && !state.RenderingThumbnail &&
            (state.BuildMode()==0 || editUnlit))
            terrainRelight=false;
#endif
#if defined(ODH_VITA_TERRAIN_STRIPS)
        if (terrainRelight || textureChanged) terrainPan={};
        const bool panOnly=(terrainPan.X || terrainPan.Y) && !redrawWall && !cutChanged &&
            !relight && !visualGeometryChanged && !redrawStaticObjects;
        bool redrawGround = dimensions || camera || clearChanged || redrawFloor || gridChanged ||
                            terrainRelight || terrainModeChanged;
        if (redrawGround && PortableSceneCollector::UseEditGround) {
            const bool gridOnly = gridChanged && !redrawFloor && !camera && !dimensions &&
                !clearChanged && !textureChanged && !terrainRelight && !state.RenderingThumbnail &&
                CompositeValid && Blueprint->Terrain && !Blueprint->Terrain->TerrainDirty &&
                !Blueprint->Terrain->DrawGrid && terrainPeriod >= 0 &&
                PortableSceneCollector::UseRetainedCameraPan;
            redrawGround = !scene->ReuseEditingGround(gridOnly, state.BuildMode() > 0);
        }
        if (PortableSceneCollector::PrepareZoomGround) {
            if (dimensions || clearChanged || (camera && !zoomRequested)) scene->DropZoomGround();
            else if (redrawGround && zoomRequested && reuseTerrain && !gridChanged &&
                     scene->RestoreZoomGround(state,ClearColor,terrainPan))
                redrawGround=terrainPan.X || terrainPan.Y;
        }
        CapturePortableFrame(state,commandsChanged,
            redrawGround,
            textureChanged,terrainPan,reuseTerrain,panOnly);
#else
        CapturePortableFrame(state,commandsChanged,
            dimensions || camera || clearChanged || redrawFloor || terrainRelight,textureChanged);
#endif
        return;
    }
#if defined(ODH_VITA_TERRAIN_STRIPS)
    WorldDitherTerrain=false;
#endif
    bool sizeChanged = Composite.Width != bw || Composite.Height != bh;
    auto newOrigin = GetBufferOrigin(pxOffset);
    const bool bufferShifted = HaveOrigin && newOrigin != Origin;
    if(bufferShifted){
        // The retained dependencies described the preceding viewport. Use the
        // complete layer when lighting and scrolling occur in the same frame.
        redrawFloor|=spatialDamage[FLOOR].Width>0;
        redrawWall|=spatialDamage[WALL].Width>0;
    }
    bool anyInvalid = !StaticFloor.Valid || !StaticWall.Valid || !StaticObjects.Valid || !CompositeValid || !HaveOrigin;
#if defined(__vita__)
    if(vitaTrace::Enabled)trace.InvalidationMask|=(sizeChanged?2048u:0u)|(anyInvalid?4096u:0u)|(bufferShifted?8192u:0u);
#endif
    if (sizeChanged || anyInvalid) {
        redrawFloor = redrawWall = redrawStaticObjects = true;
        HaveOrigin = false;
    }
    bool redraw[3] = { redrawFloor, redrawWall, redrawStaticObjects };
    bool retainFloorCommands = RetainFloorCommands;
#if defined(__vita__)
    retainFloorCommands |= vitaTrace::RetainFloorCommands;
#endif
    if (Blueprint->FloorComp)
        Blueprint->FloorComp->ConfigurePreparedCommands(retainFloorCommands,
            floorCommandsChanged || anyInvalid || sizeChanged || visualGeometryChanged);
    bool compositeAll = sizeChanged || anyInvalid || redrawFloor || redrawWall || redrawStaticObjects || relight
        || ClearColor != RenderClearColor;
    if (redrawFloor || surfaceRelight || spatialChanged || sizeChanged || anyInvalid || bufferShifted ||
        ClearColor != RenderClearColor || state.RenderingThumbnail ||
        (ReplayPrefixIncludesWalls && (redrawWall || cutChanged || shadowChanged))) ReplayFloorValid = false;
    RenderClearColor = ClearColor;
    if (sizeChanged) Composite.Resize(bw, bh);

    // scrolling: shift the cached pixels, render only what scrolled in
    std::vector<st::Rectangle> strips;
    if (HaveOrigin && newOrigin != Origin) {
        int32_t sx = (int32_t)(Origin.X - newOrigin.X), sy = (int32_t)(Origin.Y - newOrigin.Y);
        if (std::abs(sx) >= bw / 2 || std::abs(sy) >= bh / 2) {
            redraw[0] = redraw[1] = redraw[2] = true;
            compositeAll = true;
        } else {
            for (int l = 0; l < 3; l++) if (!redraw[l]) ShiftBuffer(LayerBuffer(l).Buffer, sx, sy);
            if (!compositeAll) ShiftBuffer(Composite, sx, sy);
            if (sx > 0) strips.push_back(st::Rectangle(0, 0, sx, bh));
            else if (sx < 0) strips.push_back(st::Rectangle(bw + sx, 0, -sx, bh));
            if (sy > 0) strips.push_back(st::Rectangle(0, 0, bw, sy));
            else if (sy < 0) strips.push_back(st::Rectangle(0, bh + sy, bw, -sy));
        }
    }
    // Set the physical source view before either cache rendering or direct
    // fragment replay. Dirty scissors only restrict framebuffer writes.
    const st::Rectangle view(int(pxOffset.X-newOrigin.X), int(pxOffset.Y-newOrigin.Y),
                             int(state.WorldSpace.WorldPxWidth), int(state.WorldSpace.WorldPxHeight));
    auto sourceView=view;
    if (state.RenderingThumbnail && state.TerrainSourceViewport.Width>0) {
        const auto& source=state.TerrainSourceViewport;
        sourceView=st::Rectangle(view.X+source.X,view.Y+source.Y,source.Width,source.Height);
    }
    state.TerrainSourceClip = terrainPeriod >= 0 ? sourceView : st::Rectangle();
    std::vector<st::Rectangle> terrainAreas;
    if (!redraw[FLOOR] && terrainPeriod >= 0 && TerrainWorldView.Width > 0) {
        const int height = Blueprint->Terrain->MaxOriginalStripHeight();
        if (height > 0 || StaticFloor.Buffer.HasOriginalTerrain) {
            const st::Rectangle old(TerrainWorldView.X-int(newOrigin.X), TerrainWorldView.Y-int(newOrigin.Y),
                                    TerrainWorldView.Width, TerrainWorldView.Height);
            terrainAreas = TerrainPanAreas(old,sourceView,height,bw,bh);
        }
    }
    if (terrainPeriod >= 0 && (TerrainWorldView.X != sourceView.X + int(newOrigin.X) ||
        TerrainWorldView.Y != sourceView.Y + int(newOrigin.Y) || TerrainWorldView.Width != sourceView.Width ||
        TerrainWorldView.Height != sourceView.Height)) ReplayFloorValid = false;
    TerrainWorldView = terrainPeriod >= 0 ? st::Rectangle(sourceView.X+int(newOrigin.X), sourceView.Y+int(newOrigin.Y),
                                                         sourceView.Width, sourceView.Height) : st::Rectangle();
    Origin = newOrigin;
    HaveOrigin = true;
    for (int l = 0; l < 3; l++) {
        auto& buf = LayerBuffer(l);
        buf.PxOffset = Origin;
        buf.WorldPosition = st::Vector3(state.CenterTile().X, state.CenterTile().Y, 0);
    }

#if defined(__vita__)
    if (vitaTrace::Enabled) {
        trace.BeforeLayers += vitaTrace::Now() - start;
        trace.Zoom = int(state.Zoom());
        trace.Width = bw;
        trace.Height = bh;
    }
#endif
    for (int l = 0; l < 3; l++) {
        if (redraw[l]) { RenderLayer(l, state, nullptr); StaticRedraws++; }
        else for (auto& r : strips) { RenderLayer(l, state, &r); StripRedraws++; StripPixels += (int64_t)r.Width * r.Height; }
        if(l<2&&!redraw[l]&&spatialDamage[l].Width>0){
            const auto& region=spatialDamage[l];
            const int32_t x0=std::max<int32_t>(0,region.Left()-int(Origin.X)),y0=std::max<int32_t>(0,region.Top()-int(Origin.Y));
            const int32_t x1=std::min<int32_t>(bw,region.Right()-int(Origin.X)),y1=std::min<int32_t>(bh,region.Bottom()-int(Origin.Y));
            if(x0<x1&&y0<y1){
                const st::Rectangle clip(x0,y0,x1-x0,y1-y0);
                RenderLayer(l,state,&clip,true);++DirtyRedraws;StripPixels+=int64_t(clip.Width)*clip.Height;
            }
        }
    }
    for (const auto& area : terrainAreas) {
        RenderLayer(FLOOR,state,&area);
        ++TerrainPanRedraws;
        TerrainPanPixels += int64_t(area.Width)*area.Height;
    }
    std::vector<st::Rectangle> compositeRects;
    if (!compositeAll) compositeRects = strips;
    if (!redraw[WALL] && cutRect.Width > 0) {
        int32_t x0 = std::max<int32_t>(0, cutRect.X - (int32_t)Origin.X), y0 = std::max<int32_t>(0, cutRect.Y - (int32_t)Origin.Y);
        int32_t x1 = std::min<int32_t>(bw, cutRect.X + cutRect.Width - (int32_t)Origin.X), y1 = std::min<int32_t>(bh, cutRect.Y + cutRect.Height - (int32_t)Origin.Y);
        if (x1 > x0 && y1 > y0) {
            st::Rectangle r(x0, y0, x1 - x0, y1 - y0);
            RenderLayer(WALL, state, &r); DirtyRedraws++; StripPixels += (int64_t)r.Width * r.Height;
            if (!compositeAll) compositeRects.push_back(r);
        }
    }
    if (!redraw[OBJECTS] && !objDirty.empty()) {
        int64_t area = 0;
        std::vector<st::Rectangle> rects;
        for (auto& w : objDirty) {
            int32_t x0 = std::max<int32_t>(0, w.X - (int32_t)Origin.X - 2), y0 = std::max<int32_t>(0, w.Y - (int32_t)Origin.Y - 2);
            int32_t x1 = std::min<int32_t>(bw, w.X + w.Width - (int32_t)Origin.X + 2), y1 = std::min<int32_t>(bh, w.Y + w.Height - (int32_t)Origin.Y + 2);
            if (x1 <= x0 || y1 <= y0) continue;
            rects.push_back(st::Rectangle(x0, y0, x1 - x0, y1 - y0));
            area += (int64_t)(x1 - x0) * (y1 - y0);
        }
        if (area * 2 > (int64_t)bw * bh) {
            RenderLayer(OBJECTS, state, nullptr); StaticRedraws++;
            compositeAll = true;
        } else {
            for (auto& r : rects) {
                RenderLayer(OBJECTS, state, &r); DirtyRedraws++; StripPixels += (int64_t)r.Width * r.Height;
                if (!compositeAll) compositeRects.push_back(r);
            }
        }
    }
    bool memberChanged = false;
    const bool hadGroups = ResolveAllObjects || !ResolveRegions.empty();
    const bool objectsChanged = CaptureObjects(state, memberChanged);
    bool localTopology = LocalResolveTopology;
    bool retainDamage = RetainWorldDamage;
#if defined(__vita__)
    localTopology |= vitaTrace::LocalResolveTopology;
    retainDamage |= vitaTrace::RetainWorldDamage;
#endif
    localTopology |= retainDamage;
    const bool stableView = !compositeAll && !bufferShifted && !FullCompositeDamage &&
        HaveObjectView && !ObjectViewFallback && !ResolveAllObjects && FrameView == PreviousView;
    const bool sameOrder = localTopology && stableView && FrameObjects.size() == PreviousObjects.size() &&
        std::equal(FrameObjects.begin(), FrameObjects.end(), PreviousObjects.begin(),
            [](const ObjectView& a, const ObjectView& b) {
                return a.Object == b.Object && a.ObjectID == b.ObjectID && a.Identity == b.Identity;
            });
    constexpr size_t missing = std::numeric_limits<size_t>::max();
    std::vector<size_t> previousIndex;
    std::vector<uint8_t> previousMatched;
    bool aligned = false;
    if (retainDamage && stableView && objectsChanged && !sameOrder) {
        // Align by identity, so inserting or removing an object does not
        // invalidate every subsequent item. A changed relative paint order
        // remains a full rebuild: alpha and equal-depth ties depend on it.
        try {
            std::unordered_map<const ObjectComponent*, size_t> indices;
            indices.reserve(PreviousObjects.size());
            for (size_t i = 0; i < PreviousObjects.size(); ++i) indices.emplace(PreviousObjects[i].Object, i);
            previousIndex.assign(FrameObjects.size(), missing);
            previousMatched.assign(PreviousObjects.size(), 0);
            size_t last = missing;
            for (size_t i = 0; i < FrameObjects.size(); ++i) {
                auto& view = FrameObjects[i];
                const auto found = indices.find(view.Object);
                if (found == indices.end()) { view.Changed = true; continue; }
                const auto oldIndex = found->second;
                const auto& old = PreviousObjects[oldIndex];
                if (view.ObjectID != old.ObjectID || view.Identity != old.Identity) { view.Changed = true; continue; }
                if (previousMatched[oldIndex] || (last != missing && oldIndex <= last)) { localTopology = false; break; }
                last = oldIndex;
                previousIndex[i] = oldIndex;
                previousMatched[oldIndex] = 1;
                view.Changed = !(view == old);
            }
            aligned = localTopology;
        } catch (const std::bad_alloc&) { localTopology = false; }
    } else {
        localTopology = localTopology && sameOrder;
    }
    st::Rectangle coverageDamage{};
    if (compositeAll || !compositeRects.empty() || !terrainAreas.empty() || objectsChanged || bufferShifted || !HaveObjectView)
        PrepareResolvedGroups(memberChanged, localTopology && !retainDamage ? &coverageDamage : nullptr,
                              localTopology && retainDamage ? &compositeRects : nullptr);
    localTopology = localTopology && !ResolveAllObjects;
    // Reconstruct changed member bounds and changes in coverage. Reordered
    // identities, global invalidations and whole-composite fallbacks keep
    // using the complete path.
    if (stableView && !ResolveAllObjects && (!memberChanged || localTopology) &&
        (localTopology || FrameObjects.size() == PreviousObjects.size())) {
        try {
            if (memberChanged && coverageDamage.Width > 0) compositeRects.push_back(coverageDamage);
            const auto appendDamage = [&](const st::Rectangle& bounds) {
                const int32_t left = std::max<int32_t>(0, bounds.Left() - int(Origin.X) - 2);
                const int32_t top = std::max<int32_t>(0, bounds.Top() - int(Origin.Y) - 2);
                const int32_t right = std::min<int32_t>(bw, bounds.Right() - int(Origin.X) + 2);
                const int32_t bottom = std::min<int32_t>(bh, bounds.Bottom() - int(Origin.Y) + 2);
                if (left < right && top < bottom) compositeRects.emplace_back(left, top, right-left, bottom-top);
            };
            if (aligned) for (size_t i = 0; i < PreviousObjects.size(); ++i)
                if (!previousMatched[i] && PreviousObjects[i].Resolved && PreviousObjects[i].Eligible)
                    appendDamage(PreviousObjects[i].Bounds);
            for (size_t i = 0; i < FrameObjects.size(); ++i) {
                const auto& current = FrameObjects[i];
                const bool resolved = current.Object->renderInfo.Composited;
                if (aligned && previousIndex[i] == missing) {
                    if (resolved && current.Eligible) appendDamage(current.Bounds);
                    continue;
                }
                const auto& old = PreviousObjects[aligned ? previousIndex[i] : i];
                if (!localTopology) {
                    if (!current.Changed || !old.Resolved || !resolved) continue;
                } else {
                    if (!(old.Resolved || resolved) || !(current.Changed || old.Resolved != resolved)) continue;
                }
                const auto& previousBounds = old.Eligible ? old.Bounds : current.Bounds;
                const auto& currentBounds = current.Eligible ? current.Bounds : old.Bounds;
                if (retainDamage) {
                    // Damage follows each footprint independently (appearance,
                    // disappearance and teleport use the same ordered replay).
                    appendDamage(previousBounds);
                    if (previousBounds.X != currentBounds.X || previousBounds.Y != currentBounds.Y ||
                        previousBounds.Width != currentBounds.Width || previousBounds.Height != currentBounds.Height)
                        appendDamage(currentBounds);
                    continue;
                }
                const int x0 = std::max<int32_t>(0, std::min(previousBounds.Left(), currentBounds.Left()) - int(Origin.X) - 2);
                const int y0 = std::max<int32_t>(0, std::min(previousBounds.Top(), currentBounds.Top()) - int(Origin.Y) - 2);
                const int x1 = std::min(bw, std::max(previousBounds.Right(), currentBounds.Right()) - int(Origin.X) + 2);
                const int y1 = std::min(bh, std::max(previousBounds.Bottom(), currentBounds.Bottom()) - int(Origin.Y) + 2);
                if (x1 > x0 && y1 > y0) {
                    const auto same = std::find_if(compositeRects.begin(), compositeRects.end(), [&](const st::Rectangle& r) {
                        return r.X == x0 && r.Y == y0 && r.Width == x1 - x0 && r.Height == y1 - y0;
                    });
                    if (same == compositeRects.end()) compositeRects.emplace_back(x0, y0, x1 - x0, y1 - y0);
                }
            }
        } catch (const std::bad_alloc&) { compositeAll = true; }
    }
    // Buffer-relative groups move with the retained composite. A changed origin
    // or membership needs their complete visible bounds painted before dynamic
    // draws can be omitted.
#if defined(__vita__)
    if(vitaTrace::Enabled){
        trace.InvalidationMask|=(memberChanged?65536u:0u)|(objectsChanged?131072u:0u)|
            (FullCompositeDamage?262144u:0u)|(ResolveAllObjects?524288u:0u)|
            (compositeAll?1048576u:0u)|((bufferShifted&&hadGroups)?2097152u:0u)|
            (shadowChanged?4194304u:0u)|((memberChanged&&localTopology)?8388608u:0u);
    }
#endif
    compositeAll |= (memberChanged && !localTopology) || (bufferShifted && hadGroups) || FullCompositeDamage;
    // A moved backing origin or whole rebuild cannot reuse the previously
    // presented target. Local changes below keep its unaffected rows intact.
    if (retainDamage && (compositeAll || bufferShifted)) RetainedTarget = nullptr;
    if (!compositeAll && retainDamage) {
        PlanRetainedDamage(compositeRects);
    } else if (!compositeAll && !ResolveRegions.empty() && compositeRects.size() > 1) {
        int x0 = bw, y0 = bh, x1 = 0, y1 = 0;
        for (const auto& r : compositeRects) {
            x0 = std::min<int32_t>(x0, r.Left()); y0 = std::min<int32_t>(y0, r.Top());
            x1 = std::max<int32_t>(x1, r.Right()); y1 = std::max<int32_t>(y1, r.Bottom());
        }
        // One damage crop avoids traversing source geometry once per changed
        // member. The existing region cap still bounds the number of replays.
        compositeRects[0] = st::Rectangle(x0, y0, x1 - x0, y1 - y0);
        compositeRects.resize(1);
    }
    if (compositeAll) BuildComposite(st::Rectangle(0, 0, bw, bh), state);
    else {
        for (const auto& r : compositeRects) BuildComposite(r, state);
        // Opposite viewport fringes can be far apart. Keep their damage
        // disjoint when recompositing translucent objects over the terrain.
        for (const auto& r : terrainAreas) BuildComposite(r, state);
    }
    FullCompositeDamage = false;
    if (!ObjectViewFallback) {
        for (auto& view : FrameObjects) view.Resolved = view.Object->renderInfo.Composited;
        PreviousObjects.swap(FrameObjects);
        PreviousView = FrameView; HaveObjectView = true;PreviousPreparedObjectView=false;
    } else HaveObjectView = false;
    CompositeValid = true;
    _2d->Target = nullptr;
#if defined(__vita__)
    if (vitaTrace::Enabled) {
        const auto& io = FSO::Files::FilePool::Stats;
        trace.ReadBytes += io.BytesRead - ioBefore.BytesRead;
        trace.Reads += io.Reads - ioBefore.Reads;
        trace.Opens += io.Opens - ioBefore.Opens;
        trace.Seeks += io.Seeks - ioBefore.Seeks;
    }
#endif
}

// World-pixel bounds of the walls whose cut changed since the wall layer was rendered.
// Returns false if a full wall repaint is required.
bool World2D::CutDirtyRect(WorldState& state, st::Rectangle& out) {
    out = st::Rectangle();
    auto& cut = Blueprint->Cutaway;
    const int width = Blueprint->Width, height = Blueprint->Height;
    const int level = state.Level();
    if (LastCut.size() != cut.size() || LastCutLevel != level || LastDynamicCutaway != state.DynamicCutaway ||
        width <= 0 || height <= 0 ||
        cut.size() != size_t(width) * height || level < 1 || Blueprint->Walls == nullptr ||
        Blueprint->WallsAt == nullptr || size_t(level) > Blueprint->Walls->size() ||
        size_t(level) > Blueprint->WallsAt->size()) return false;
    int minTileX = width, minTileY = height, maxTileX = -1, maxTileY = -1;
    for (size_t i = 0; i < cut.size(); i++) {
        if (cut[i] == LastCut[i]) continue;
        const int x = int(i % size_t(width)), y = int(i / size_t(width));
        // Cut lookups and junctions can wrap across columns at the lot border.
        if (x <= 1 || x >= width - 2) return false;
        minTileX = std::min(minTileX, x); maxTileX = std::max(maxTileX, x);
        minTileY = std::min(minTileY, y); maxTileY = std::max(maxTileY, y);
    }
    if (maxTileX < 0) return true;

    const auto changedNear = [&](int x, int y, int radius = 1) {
        if (x < minTileX - radius || x > maxTileX + radius || y < minTileY - radius || y > maxTileY + radius) return false;
        for (int dy = std::max(0, y - radius); dy <= std::min(height - 1, y + radius); dy++)
            for (int dx = std::max(0, x - radius); dx <= std::min(width - 1, x + radius); dx++) {
                const size_t offset = size_t(dy) * width + dx;
                if (cut[offset] != LastCut[offset]) return true;
            }
        return false;
    };

    auto& projection = state.WorldSpace;
    const auto rotation = state.Rotation();
    const bool readsEast = rotation == WorldRotation::BottomRight || rotation == WorldRotation::BottomLeft;
    const bool readsSouth = rotation == WorldRotation::TopRight || rotation == WorldRotation::BottomRight;
    const float story = (level - 1) * 2.95f;
    const float infinity = std::numeric_limits<float>::infinity();
    float minX = infinity, minY = infinity, maxX = -infinity, maxY = -infinity;
    const auto include = [&](float x0, float y0, float x1, float y1) {
        minX = std::min(minX, x0); minY = std::min(minY, y0);
        maxX = std::max(maxX, x1); maxY = std::max(maxY, y1);
    };
    const auto includeJunction = [&](int x, int y) {
        if (x >= width || y >= height) return;
        const float floor = story + Blueprint->GetAltitude(x, y);
        const auto upper = Utils::JunctionPixelOrigin(state, st::Vector3(x - 0.5f, y - 0.5f, floor + 2.95f));
        const auto lower = Utils::JunctionPixelOrigin(state, st::Vector3(x - 0.5f, y - 0.5f, floor + 0.3f));
        // Medium junctions start one row above the shared wall offset.
        const float spriteTop = projection.CadgeBaseLine - projection.TilePxHeightHalf +
            (state.Zoom() == WorldZoom::Medium ? 0 : 1);
        include(upper.X, upper.Y + spriteTop, lower.X + projection.CadgeWidth,
                lower.Y + spriteTop + projection.TilePxHeight + Utils::LoweredWallEndOffset(level, state.Zoom()));
    };
    for (const int offset : (*Blueprint->WallsAt)[size_t(level - 1)]) {
        if (offset < 0 || size_t(offset) >= cut.size()) continue;
        const int x = offset % width, y = offset / width;
        const auto segments = Blueprint->GetWall(x, y, level).Segments;
        const bool diagonal = segments == WallSegments::VerticalDiag || segments == WallSegments::HorizontalDiag;
        // A diagonal transition depends on the next segment in its run.
        // That segment's selection can read a further two tiles away.
        const bool changesCut = changedNear(x, y, diagonal && state.DynamicCutaway ? 3 : 1);
        // WallComponent::RotateCuts can read the east/south tile instead of its own.
        if (changesCut || (readsEast && changedNear(x + 1, y)) || (readsSouth && changedNear(x, y + 1))) {
            const float floor = story + Blueprint->GetAltitude(x, y);
            const auto anchor = projection.GetScreenFromTile(st::Vector3(float(x), float(y), floor));
            // The body's sprite stays inside the cadge vertically. The end
            // cap can extend slightly past the horizontal cadge boundaries.
            const float capMargin = projection.TilePxWidth / 8;
            include(anchor.X - capMargin - 1.f, anchor.Y,
                    anchor.X + projection.CadgeWidth + capMargin, anchor.Y + projection.CadgeHeight);
        }
        if (changesCut) {
            if (segments == WallSegments::VerticalDiag) {
                includeJunction(x, y);
                includeJunction(x + 1, y + 1);
            } else if (segments == WallSegments::HorizontalDiag) {
                includeJunction(x + 1, y);
                includeJunction(x, y + 1);
            } else {
                includeJunction(x, y);
                if (int(segments) & int(WallSegments::TopRight)) includeJunction(x + 1, y);
                if (int(segments) & int(WallSegments::TopLeft)) includeJunction(x, y + 1);
            }
        }
    }
    if (minX == infinity) return true;

    // Use the upcoming cache origin. Strips newly entering this buffer are
    // already painted from current walls by the scroll path.
    const auto scroll = projection.GetScreenOffset();
    const auto origin = GetBufferOrigin(st::Vector2(-scroll.X, -scroll.Y));
    const int bw = int(projection.WorldPxWidth) + SCROLL_BUFFER;
    const int bh = int(projection.WorldPxHeight) + SCROLL_BUFFER;
    const int x0 = std::max(int(origin.X), int(std::floor(minX)));
    const int y0 = std::max(int(origin.Y), int(std::floor(minY)));
    const int x1 = std::min(int(origin.X) + bw, int(std::ceil(maxX)));
    const int y1 = std::min(int(origin.Y) + bh, int(std::ceil(maxY)));
    if (x0 >= x1 || y0 >= y1) return true;
    out = st::Rectangle(x0, y0, x1 - x0, y1 - y0);
    return out.Width < bw || out.Height < bh;
}

st::Rectangle World2D::ObjectScreenBounds(ObjectComponent* obj, WorldState& state, const st::Vector3* position) {
    const auto resolvedPosition = position ? *position : obj->DrawPosition();
    obj->ValidateSprite(state, &resolvedPosition);
    auto b = obj->Bounding();
    if (b.Width <= 0 || b.Height <= 0) return st::Rectangle();
    auto oPx = state.WorldSpace.GetScreenFromTile(resolvedPosition);
    return st::Rectangle(b.X + (int32_t)oPx.X, b.Y + (int32_t)oPx.Y, b.Width, b.Height);
}

void World2D::TakeStaticBounds(WorldComponent* comp, std::vector<st::Rectangle>& dirty, bool& fallback) {
    auto it = StaticBounds.find(comp);
    if (it == StaticBounds.end()) return; // never painted in the static layer
    (void)fallback;
    if (it->second.Width > 0) dirty.push_back(it->second);
    StaticBounds.erase(it);
}

void World2D::Invalidate() {
    StaticFloor.Valid = StaticWall.Valid = StaticObjects.Valid = false;
    ReplayFloorValid = false;
    CompositeValid = false;
    RetainedTarget = nullptr;
    if (Blueprint && Blueprint->FloorComp) Blueprint->FloorComp->ConfigurePreparedCommands(false, true);
    HaveOrigin = false;
}

st::Vector2 World2D::GetScrollIncrement(const st::Vector2& pxOffset, WorldState& state) {
    auto scrollSize = SCROLL_BUFFER / state.PreciseZoom();
    return st::Vector2((float)std::floor(pxOffset.X / scrollSize) * scrollSize, (float)std::floor(pxOffset.Y / scrollSize) * scrollSize);
}

// The view [px, px + view) must stay inside [origin, origin + view + SCROLL_BUFFER): origin moves in steps of
// SCROLL_BUFFER/4 and keeps a margin on both sides.
st::Vector2 World2D::GetBufferOrigin(const st::Vector2& px) const {
    int32_t step = std::max<int32_t>(1, SCROLL_BUFFER / 4);
    int32_t m = (SCROLL_BUFFER - step) / 2;
    auto f = [&](float v) { return (float)((int32_t)std::floor(v / step) * step - m); };
    return st::Vector2(f(px.X), f(px.Y));
}

void World2D::RenderLayer(int layer, WorldState& state, const st::Rectangle* clip, bool preserveSpatial) {
    if (layer == FLOOR || (layer == WALL && ReplayPrefixIncludesWalls)) ReplayFloorValid = false;
#if defined(__vita__)
    auto& trace = vitaTrace::Current.PreDraw;
    auto& rebuild = clip ? trace.Partial[layer] : trace.Full[layer];
    vitaTrace::PhaseTimer layerTime(rebuild.Time);
    if (vitaTrace::Enabled) {
        ++rebuild.Calls;
        rebuild.Pixels += clip ? std::uint64_t(clip->Width) * clip->Height
                               : std::uint64_t(Composite.Width) * Composite.Height;
    }
#endif
    auto _2d = state._2D;
    auto& buf = LayerBuffer(layer);
    auto& fb = buf.Buffer;
    const bool resolving = fb.ResolvePrelit;
    const bool alreadyAll = fb.PrelitAll;
    fb.NewPrelitPixels = 0;
    fb.CacheLight = _2d->AmbientLight;
    fb.CacheOutsideLight = OutsideLight;
    int32_t bw = Composite.Width, bh = Composite.Height;
    if (clip == nullptr) {
        if (layer == OBJECTS) StaticBounds.clear();
        fb.Resize(bw, bh);
        if (fb.Room.size() != fb.Color.size()) fb.EnableRoom(true);
        if (layer == FLOOR && TrackTerrainShadowReceivers &&
            fb.TerrainShadowReceivers.size() != fb.Color.size())
            fb.TerrainShadowReceivers.assign(fb.Color.size(), 0);
        fb.Clear(0);
        fb.ResetClip();
        buf.Valid = true;
    } else {
        fb.ClearRect(clip->X, clip->Y, clip->X + clip->Width, clip->Y + clip->Height, 0);
        fb.SetClip(clip->X, clip->Y, clip->X + clip->Width, clip->Y + clip->Height);
    }
    fb.BeginSpatialDependencies(!clip&&SpatialRetentionEnabled()&&layer!=OBJECTS,preserveSpatial);
    _2d->Target = &fb;
    _2d->SetScroll(Origin);
    switch (layer) {
        case FLOOR:
            /** Draw archetecture to a texture **/
            if (Blueprint->Terrain) {
                // FSO_CPP: the terrain mesh (3D in FreeSims) is rasterized straight into the floor layer
                Blueprint->Terrain->DepthMode = _2d->OutputDepth;
                Blueprint->Terrain->DrawInto(state, fb);
            }
            _2d->Begin(state.Camera());
            if (Blueprint->Floors) Blueprint->FloorComp->Draw(state);
            _2d->End();
            break;
        case WALL:
            _2d->Begin(state.Camera());
            if (Blueprint->Walls && Blueprint->WallsAt) Blueprint->WallComp->Draw(state);
            _2d->End();
            // FSO_CPP: World3D drew the roof every frame when State.DrawRoofs; here it lives in the cached wall layer.
            if (state.DrawRoofs) Blueprint->RoofComp.DrawInto(state, fb);
            break;
        case OBJECTS: {
            /** Draw static objects to a texture **/
            int32_t cx0 = std::max<int32_t>(0, fb.ClipX0), cy0 = std::max<int32_t>(0, fb.ClipY0);
            int32_t cx1 = std::min(fb.Width, fb.ClipX1), cy1 = std::min(fb.Height, fb.ClipY1);
            _2d->Begin(state.Camera());
            for (auto obj : Blueprint->Objects) {
                if (obj->Level > state.Level()) continue;
                if (obj->renderInfo.Layer == WorldObjectRenderLayer::STATIC) {
                    auto tilePosition = obj->DrawPosition();
                    auto oPx = state.WorldSpace.GetScreenFromTile(tilePosition);
                    if (clip != nullptr) {
                        obj->ValidateSprite(state);
                        auto b = obj->Bounding();
                        int32_t x = b.X + (int32_t)oPx.X - (int32_t)Origin.X, y = b.Y + (int32_t)oPx.Y - (int32_t)Origin.Y;
                        if (x >= cx1 || y >= cy1 || x + b.Width <= cx0 || y + b.Height <= cy0) continue;
                    }
                    _2d->OffsetPixel(oPx);
                    _2d->OffsetTile(tilePosition);
                    _2d->SetObjID(obj->ObjectID);
                    obj->Draw(state);
                    StaticBounds[obj] = ObjectScreenBounds(obj, state);
                }
            }
            _2d->End();
            break;
        }
    }
    fb.ResetClip();
    fb.CaptureSpatialDependencies=false;
    _2d->Target = nullptr;
    if (!VisualLight && !resolving && (fb.NewPrelitPixels || fb.PrelitAll)) {
        // Replay from the first fragment: lighting an already mixed RGB value
        // cannot recover its individual ordinary/luminous contributions.
        fb.ResolvePrelit = true;
        // A failed mask allocation changes the meaning of every pixel in this
        // layer. Promote a partial update, including the final composite.
        const bool promote = clip != nullptr && fb.PrelitAll && !alreadyAll;
        if (promote) FullCompositeDamage = true;
        try { RenderLayer(layer, state, promote ? nullptr : clip); }
        catch (...) { fb.ResolvePrelit = false; throw; }
        fb.ResolvePrelit = false;
        ++PrelitReplays;
    }
}

void World2D::ShiftBuffer(Framebuffer& fb, int32_t sx, int32_t sy) {
    // content moves by (sx, sy): new[x + sx, y + sy] = old[x, y]
    int32_t W = fb.Width, H = fb.Height;
    if (W <= 0 || H <= 0) return;
    int32_t n = W - std::abs(sx);
    if (n <= 0 || std::abs(sy) >= H) return;
    int32_t dstX = std::max<int32_t>(0, sx), srcX = std::max<int32_t>(0, -sx);
    auto moveRow = [&](int32_t dy, int32_t syRow) {
        std::memmove(&fb.Color[(size_t)dy * W + dstX], &fb.Color[(size_t)syRow * W + srcX], (size_t)n * sizeof(uint32_t));
        std::memmove(&fb.Depth[(size_t)dy * W + dstX], &fb.Depth[(size_t)syRow * W + srcX], (size_t)n * sizeof(float));
        if (!fb.Room.empty()) std::memmove(&fb.Room[(size_t)dy * W + dstX], &fb.Room[(size_t)syRow * W + srcX], (size_t)n * sizeof(uint16_t));
        if (!fb.TerrainShadowReceivers.empty())
            std::memmove(&fb.TerrainShadowReceivers[(size_t)dy * W + dstX],
                         &fb.TerrainShadowReceivers[(size_t)syRow * W + srcX], (size_t)n * sizeof(uint16_t));
        if (!fb.Prelit.empty() && !fb.PrelitAll) {
            // Traverse like memmove when rows also overlap horizontally.
            for (int j = 0; j < n; ++j) {
                const int i = sx > 0 ? n - 1 - j : j;
                const size_t dst = (size_t)dy * W + dstX + i;
                const bool lit = fb.IsPrelit((size_t)syRow * W + srcX + i);
                if (lit) fb.MarkPrelit(dst); else fb.ClearPrelit(dst);
            }
        }
    };
    if (sy > 0) { for (int32_t y = H - 1; y >= sy; y--) moveRow(y, y - sy); }
    else { for (int32_t y = 0; y < H + sy; y++) moveRow(y, y - sy); }
    fb.ShiftTransparency(sx, sy);
}

// drawSimpleRestoreDepth: copies a cached layer (colour + absolute depth) into dst with the depth test.
void World2D::MergeLayer(const Framebuffer& src, Framebuffer& dst, const st::Rectangle& rect) const {
#if defined(__vita__)
    vitaTrace::PhaseTimer mergeTime(vitaTrace::Current.PreDraw.Merge);
#endif
    const uint16_t* rooms = src.Room.empty() ? nullptr : src.Room.data();
    int32_t x0 = std::max<int32_t>(0, rect.X), y0 = std::max<int32_t>(0, rect.Y);
    int32_t x1 = std::min(std::min(src.Width, dst.Width), rect.X + rect.Width), y1 = std::min(std::min(src.Height, dst.Height), rect.Y + rect.Height);
    for (int32_t y = y0; y < y1; y++) {
        const uint32_t* sc = &src.Color[(size_t)y * src.Width];
        const float* sd = &src.Depth[(size_t)y * src.Width];
        uint32_t* tc = &dst.Color[(size_t)y * dst.Width];
        float* td = &dst.Depth[(size_t)y * dst.Width];
        for (int32_t x = x0; x < x1; x++) {
            uint32_t c = sc[x];
            uint32_t a = c >> 24;
            if (a < 3) continue; // color.a < 0.01: discard
            float d = sd[x];
            if (d > td[x]) continue;
            td[x] = d;
            const uint16_t key = rooms ? rooms[(size_t)y * src.Width + x] : uint16_t(65535);
            if (rooms && VisualLight && VisualLight->IsKey(key)) {
                if (a == 255) c = VisualLight->Transform(st::Color(c & 255, (c >> 8) & 255,
                    (c >> 16) & 255, 255), key).PackedValue();
                // Partial (including aggregated opaque) coverage is replaced
                // by fragment replay in BuildComposite, never post-LUT blended.
            } else if (rooms && AmbientLight != nullptr && !src.IsPrelit((size_t)y * src.Width + x)) {
                // deferred ambient light (psZDepthSprite: colour * tex2D(ambientSampler, room))
                uint16_t room = rooms[(size_t)y * src.Width + x];
                if (room != 65535) {
                    const st::Color& l = (room == Framebuffer::OUTSIDE_LIGHT_ROOM) ? OutsideLight : AmbientLight[room];
                    uint32_t lr = l.R + (l.R >> 7), lg = l.G + (l.G >> 7), lb = l.B + (l.B >> 7), la = l.A + (l.A >> 7);
                    a = (a * la) >> 8;
                    c = (((c & 0xFF) * lr) >> 8) | (((((c >> 8) & 0xFF) * lg) >> 8) << 8) | (((((c >> 16) & 0xFF) * lb) >> 8) << 16) | (a << 24);
                }
            }
            if (a == 255) { tc[x] = c; continue; }
            uint32_t dc = tc[x], ia = 255 - a;
            // Cached RGB already includes its coverage alpha.
            uint32_t r = std::min<uint32_t>(255, (c & 0xFF) + ((dc & 0xFF) * ia) / 255);
            uint32_t g = std::min<uint32_t>(255, ((c >> 8) & 0xFF) + (((dc >> 8) & 0xFF) * ia) / 255);
            uint32_t b = std::min<uint32_t>(255, ((c >> 16) & 0xFF) + (((dc >> 16) & 0xFF) * ia) / 255);
            uint32_t na = std::min<uint32_t>(255, a + ((dc >> 24) * ia) / 255);
            tc[x] = Framebuffer::Pack((uint8_t)r, (uint8_t)g, (uint8_t)b, (uint8_t)na);
        }
    }
}

bool World2D::PrepareObjectShadowMasks(int zoom) {
    if (zoom == ShadowZoom) return bool(ShadowMasks);
    ShadowZoom = zoom;
    ShadowMasks.reset();
    const auto* content = FSO::Content::Content::Get();
    if (!content || !content->WorldFloors || zoom < 1 || zoom > 3) return false;
    const auto frame = [&](int id) {
        auto* sprite = content->WorldFloors->GetGlobalSPR(uint16_t(id));
        auto* result = sprite && !sprite->Frames.empty() ? sprite->Frames.front().get() : nullptr;
        if (result) result->DecodeIfRequired();
        return result;
    };
    const auto* support = frame((zoom - 1) * 256);
    if (!support || support->PalData.size() != size_t(support->Width) * support->Height ||
        support->AlphaData.size() != support->PalData.size()) return false;
    std::vector<uint8_t> silhouette;
    silhouette.reserve(support->PalData.size());
    for (size_t i = 0; i < support->PalData.size(); ++i)
        silhouette.push_back(support->AlphaAt(i) > 0 && support->PalData[i] != 255);
    auto masks = std::make_unique<FSO::Common::TS1::ObjectShadowMaskCache>();
    if (!masks->SetSupport(support->Width, support->Height, std::move(silhouette))) return false;
    for (const int offset : {0, 16}) {
        const auto* source = frame(768 + (zoom - 1) * 32 + offset);
        if (!source || source->Width != support->Width || source->Height != support->Height ||
            source->PalData.size() != support->PalData.size()) return false;
        auto pixels = source->PalData;
        for (int row = 0; row < source->Height; ++row) {
            auto left = pixels.begin() + size_t(row) * source->Width;
            auto right = left + source->Width;
            while (left != right && *left == source->TransparentColorIndex) *left++ = 255;
            while (right != left && *(right - 1) == source->TransparentColorIndex) *--right = 255;
        }
        if (!masks->SetAuthoredMask(uint8_t(offset), std::move(pixels))) return false;
    }
    ShadowMasks = std::move(masks);
    return true;
}

void World2D::ApplyObjectShadows(const st::Rectangle& rect, WorldState& state) {
    if (!RenderShadows || !ShadowMasks || !VisualLight) return;
#if defined(__vita__)
    vitaTrace::PhaseTimer shadowTime(vitaTrace::Current.PreDraw.Shadows);
#endif
    using FSO::Common::TS1::PresentVisual565;
    using FSO::Common::TS1::GroundShadowCoordinate;
    using FSO::Common::TS1::GroundShadowReceiverLimit;
    using FSO::Common::TS1::RotateObjectShadowPattern;
    using FSO::Common::TS1::VisualLighting;
    const auto& tile = state.Zoom() == WorldZoom::Near ? FloorComponent::FLOORDEST_NEAR :
        state.Zoom() == WorldZoom::Medium ? FloorComponent::FLOORDEST_MED : FloorComponent::FLOORDEST_FAR;
    // The shadow mask starts half a tile left of the projected tile center.
    const int shadowOffsetX = Utils::FloorFrameX(state.WorldSpace, 0);
    // DVD receivers use a row table in 16-bit depth space. Convert its
    // ordinary floor offset to the camera's world-depth units. The offset
    // keeps rasterized floor samples on the receiver side of the comparison.
    constexpr float sqrtSix = 2.449489743f;
    constexpr float sourceDepthRange = (255.0f * 3.0f / (2.0f * sqrtSix) + 68.0f) * 0.5f +
        64.0f * 3.0f * sqrtSix * 0.5f;
    constexpr float receiverMargin = 65.0f * (sourceDepthRange / 65535.0f);
    const float rowStep = -WorldSpace::WorldUnitsPerTile * sqrtSix / (2.0f * tile.Height);
    const auto rotation = state.Rotation();
    const bool backX = rotation == WorldRotation::BottomLeft || rotation == WorldRotation::BottomRight;
    const bool backY = rotation == WorldRotation::TopRight || rotation == WorldRotation::BottomRight;
    // Partial replay draws the same terrain and floor geometry as the
    // retained layer, so it can read the same receiver coordinates.
    const auto& terrainReceivers = StaticFloor.Buffer.TerrainShadowReceivers;

    for (const auto& caster : Blueprint->ObjectShadows) {
        if (caster.Story != state.Level() || caster.X < 0 || caster.X + 1 >= Blueprint->Width ||
            caster.Y < 0 || caster.Y + 1 >= Blueprint->Height) continue;
        const int sample = VisualLight->Sample(caster.X, caster.Y, 8, 8, caster.Story,
            Blueprint->LightingSegments(caster.X, caster.Y, caster.Story)) - VisualLighting::FirstKey;
        if (sample < 0 || size_t(sample) >= VisualLight->Intensities.size()) continue;
        const int bias = 255 + caster.Brightness - VisualLight->Intensities[size_t(sample)];
        const float storyHeight = (caster.Story - 1) * 2.95f;
        float screenHeight = storyHeight + Blueprint->GetAltitude(caster.X, caster.Y);
        float depthHeight = screenHeight;
        uint16_t casterGround = 0;
        if (Blueprint->Terrain && Blueprint->TerrainFactor > 0) {
            const auto corners = Blueprint->Terrain->OriginalHeightQuad(caster.X, caster.Y);
            const float heightUnit = 10.0f * Blueprint->TerrainFactor;
            // The DVD projects the tile center on its unrotated terrain diagonal
            // and takes the receiver depth baseline from the camera-back corner.
            const int center = FSO::Common::TS1::TerrainCenterHeight(corners);
            const auto rotated = FSO::Common::TS1::TerrainRotateCorners(corners, int(rotation));
            screenHeight = storyHeight + center * heightUnit;
            depthHeight = storyHeight + rotated[1] * heightUnit;
            if (!terrainReceivers.empty() && caster.Story == 1) {
                const auto cell = FSO::Common::TS1::TerrainCameraTileForWorld(
                    {caster.X, caster.Y}, Blueprint->Width, int(rotation));
                casterGround = GroundShadowCoordinate(cell[0] + cell[1], rotated[1]);
            }
        }
        const auto projected = state.WorldSpace.GetScreenFromTile(st::Vector3(caster.X, caster.Y, screenHeight));
        const int left = int(projected.X + shadowOffsetX) - int(Origin.X);
        const int top = int(projected.Y + tile.Y) - int(Origin.Y);
        const int x0 = std::max<int32_t>(left, rect.X), y0 = std::max<int32_t>(top, rect.Y);
        const int x1 = std::min(left + tile.Width, rect.Right()), y1 = std::min(top + tile.Height, rect.Bottom());
        if (x0 >= x1 || y0 >= y1) continue;
        const auto pattern = RotateObjectShadowPattern(caster.Pattern, unsigned(state.Rotation()));
        const auto* mask = ShadowMasks->Get(pattern);
        if (!mask || mask->size() != size_t(tile.Width) * tile.Height) continue;
        const auto backCorner = WorldSpace::GetWorldFromTile(
            st::Vector3(caster.X + backX, caster.Y + backY, depthHeight));
        const float depthStart = state.Camera()->Depth(backCorner) - receiverMargin;
        if (state.PortableScene) {
            // The portable GPU darkens the floor already on screen. Applying
            // the desktop's ambient bias here would fade the shadow twice.
            const auto front = backCorner + Utils::_2DWorldBatch::FrontDirForRot(rotation);
            PortableSceneSprite shadow;
            shadow.X = left;
            shadow.Y = top;
            shadow.HasDepth = true;
            shadow.BackDepth = depthStart;
            shadow.Step = (state.Camera()->Depth(front) - state.Camera()->Depth(backCorner)) / (255.f * .4f);
            shadow.DepthPerRow = rowStep;
            state.PortableScene->SubmitShadow(shadow, tile.Width, tile.Height, pattern,
                std::clamp(int(caster.Brightness), 0, 255), *mask);
            continue;
        }
        for (int y = y0; y < y1; ++y) {
            const float receiverDepth = depthStart + (y - top + 0.5f) * rowStep;
            const int terrainLimit = casterGround ? GroundShadowReceiverLimit(casterGround, tile.Height, y - top) : 0;
            for (int x = x0; x < x1; ++x) {
                const uint8_t shade = (*mask)[size_t(y - top) * tile.Width + x - left];
                const int light = shade + bias;
                const size_t pos = size_t(y) * Composite.Width + x;
                if (shade == 255 || light >= 248) continue;
                const float surfaceDepth = Composite.Depth[pos];
                if (!std::isfinite(surfaceDepth)) continue;
                const uint16_t terrain = casterGround ? terrainReceivers[pos] : 0;
                if (terrain ? terrain > terrainLimit : surfaceDepth < receiverDepth) continue;
                const uint32_t rgb = Composite.Color[pos];
                Composite.Color[pos] = PresentVisual565(st::Color(rgb & 255, (rgb >> 8) & 255,
                    (rgb >> 16) & 255, rgb >> 24), uint8_t(std::max(0, light) >> 3)).PackedValue();
            }
        }
    }
}

bool World2D::UseReplayFloor() const {
#if defined(__vita__)
    return ReplayFloorEnabled || FSO::Common::VitaReplayFloorTrace::Retain;
#else
    return ReplayFloorEnabled;
#endif
}

bool World2D::UseReplayArchitecture() const {
#if defined(__vita__)
    return ReplayArchitectureEnabled || FSO::Common::VitaReplayFloorTrace::Architecture;
#else
    return ReplayArchitectureEnabled;
#endif
}

bool World2D::UseReplayPartial() const {
#if defined(__vita__)
    return ReplayPartialEnabled || FSO::Common::VitaReplayFloorTrace::Partial;
#else
    return ReplayPartialEnabled;
#endif
}

void World2D::ResolveComposite(const st::Rectangle& rect, WorldState& state) {
#if defined(__vita__)
    auto& trace = vitaTrace::Current.PreDraw;
    vitaTrace::PhaseTimer replayTime(trace.Replay);
    if (vitaTrace::Enabled) {
        ++trace.Replays;
        trace.ReplayPixels += std::uint64_t(rect.Width) * rect.Height;
    }
#endif
    auto* batch = state._2D;
    struct Restore {
        WorldState& State; Framebuffer& Target; Utils::_2DWorldBatch& Batch;
        st::Color Outside; Framebuffer* PreviousTarget; st::Vector2 Scroll;
        bool OutsideTint; const st::Color* Light; st::Color CachedOutside;
        ~Restore() {
            State.OutsideColor = Outside; Target.ResetClip(); Batch.Target = PreviousTarget; Batch.SetScroll(Scroll);
            Target.DeferredOutsideTint = OutsideTint; Target.CacheLight = Light; Target.CacheOutsideLight = CachedOutside;
        }
    } restore{state, Composite, *batch, state.OutsideColor, batch->Target, batch->GetScroll(),
        Composite.DeferredOutsideTint, Composite.CacheLight, Composite.CacheOutsideLight};
    state.OutsideColor = OutsideLight; // direct triangle producers use this input
    Composite.DeferredOutsideTint = true;
    Composite.CacheLight = AmbientLight; Composite.CacheOutsideLight = OutsideLight;
    Composite.SetClip(rect.X, rect.Y, rect.Right(), rect.Bottom());
    batch->Target = &Composite; batch->SetScroll(Origin);
    const bool architecture = UseReplayArchitecture();
    const bool canCachePrefix = (UseReplayFloor() || architecture) && !state.RenderingThumbnail &&
        Composite.Room.empty() && Composite.TerrainShadowReceivers.empty() && Composite.Prelit.empty();
    const bool partial=UseReplayPartial();
    const bool samePrefix=canCachePrefix&&ReplayFloorValid&&ReplayPrefixIncludesWalls==architecture&&
        ReplayPrefixWithCoverage==partial;
    const bool hit=samePrefix&&(!partial||std::all_of(ReplayPrefixRows.begin()+rect.Top(),
        ReplayPrefixRows.begin()+rect.Bottom(),[&](const st::Point& row){
            return row.X<=rect.Left()&&row.Y>=rect.Right();
        }));
    const auto capturePrefix = [&] {
        // The complete ordered prefix is retained, including those crops
        // where the underlying static composite was never resolved in full.
        constexpr size_t maxCacheBytes = 8 * 1024 * 1024;
        const bool full=rect.X==0&&rect.Y==0&&rect.Width==Composite.Width&&rect.Height==Composite.Height;
        const size_t rowBytes=partial?size_t(Composite.Height)*sizeof(st::Point):0;
        if(!canCachePrefix||(!partial&&!full)||rowBytes>maxCacheBytes||
            Composite.Color.size()>(maxCacheBytes-rowBytes)/8) return;
        try {
            if(!partial){
                ReplayFloorColor=Composite.Color;
                ReplayFloorDepth=Composite.Depth;
            } else {
                if(!samePrefix){
                    ReplayFloorColor.resize(Composite.Color.size());
                    ReplayFloorDepth.resize(Composite.Depth.size());
                    ReplayPrefixRows.assign(Composite.Height,st::Point(Composite.Width,0));
                }
                for(int y=rect.Top();y<rect.Bottom();++y){
                    const size_t pos=size_t(y)*Composite.Width+rect.Left();
                    std::copy_n(Composite.Color.data()+pos,rect.Width,ReplayFloorColor.data()+pos);
                    std::copy_n(Composite.Depth.data()+pos,rect.Width,ReplayFloorDepth.data()+pos);
                    auto& row=ReplayPrefixRows[y];
                    if(row.X<row.Y && rect.Left()<=row.Y && rect.Right()>=row.X){
                        row.X=std::min(row.X,rect.Left());row.Y=std::max(row.Y,rect.Right());
                    } else if(row.Y-row.X<=rect.Width) {
                        // Disjoint spans cannot claim the hole between them.
                        row={rect.Left(),rect.Right()};
                    }
                }
            }
            ReplayPrefixIncludesWalls=architecture;
            ReplayPrefixWithCoverage=partial;
            ReplayFloorValid=true;
#if defined(__vita__)
            if (vitaTrace::Enabled) ++FSO::Common::VitaReplayFloorTrace::Captures;
#endif
        } catch (const std::bad_alloc&) {
            std::vector<uint32_t>().swap(ReplayFloorColor);
            std::vector<float>().swap(ReplayFloorDepth);
            std::vector<st::Point>().swap(ReplayPrefixRows);
            ReplayFloorValid=false;
        }
    };
    if (hit) {
        for (int y = rect.Top(); y < rect.Bottom(); ++y) {
            const size_t pos = size_t(y) * Composite.Width + rect.Left();
            std::copy_n(ReplayFloorColor.data() + pos, rect.Width, Composite.Color.data() + pos);
            std::copy_n(ReplayFloorDepth.data() + pos, rect.Width, Composite.Depth.data() + pos);
        }
#if defined(__vita__)
        if (vitaTrace::Enabled) ++FSO::Common::VitaReplayFloorTrace::Hits;
#endif
    } else {
        if(!samePrefix) ReplayFloorValid=false;
        Composite.ClearRect(rect.X, rect.Y, rect.Right(), rect.Bottom(), ClearColor);
        if (Blueprint->Terrain) Blueprint->Terrain->DrawInto(state, Composite);
        if (Blueprint->Floors) {
            batch->Begin(state.Camera()); Blueprint->FloorComp->Draw(state); batch->End();
        }
        if (!architecture) capturePrefix();
    }
    // The architecture variant retains the next complete, ordered prefix.
    // Shadow revision, cutaway, roof, lighting and wall changes invalidate it.
    if (!hit || !architecture) {
        ApplyObjectShadows(rect, state);
        if (Blueprint->Walls && Blueprint->WallsAt) {
            batch->Begin(state.Camera()); Blueprint->WallComp->Draw(state); batch->End();
        }
        if (state.DrawRoofs) Blueprint->RoofComp.DrawInto(state, Composite);
        if (architecture) capturePrefix();
    }
    batch->Begin(state.Camera());
    // The complete overlapping group is painted in the original object order.
    // Both static and dynamic members are included exactly once.
    for (auto* obj : Blueprint->Objects) {
        if (obj->Level > state.Level()) continue;
        const auto b = ObjectScreenBounds(obj, state);
        const int x = b.X - int(Origin.X), y = b.Y - int(Origin.Y);
        if (x >= rect.Right() || y >= rect.Bottom() || x + b.Width <= rect.X || y + b.Height <= rect.Y) continue;
        const auto position = obj->DrawPosition();
        batch->OffsetPixel(state.WorldSpace.GetScreenFromTile(position));
        batch->OffsetTile(position); batch->SetObjID(obj->ObjectID); obj->Draw(state);
    }
    batch->End();
    ++CompositeReplays;
    CompositeReplayPixels += int64_t(rect.Width) * rect.Height;
}

void World2D::BuildComposite(const st::Rectangle& rect, WorldState& state, bool directReplay) {
    bool retainDamage = RetainWorldDamage;
#if defined(__vita__)
    vitaTrace::PhaseTimer compositeTime(vitaTrace::Current.PreDraw.Composite);
    directReplay |= vitaTrace::DirectResolve;
    retainDamage |= vitaTrace::RetainWorldDamage;
#endif
    if (!retainDamage) RetainedTarget = nullptr;
    else if (RetainedTarget) {
        // Damage is expressed in the retained composite's coordinates. The
        // previous caller may have destroyed its target, so use only the
        // saved row intervals and view size until Draw confirms its identity.
        const int width = int(state.WorldSpace.WorldPxWidth);
        const int32_t left = std::max<int32_t>(0, rect.Left()-RetainedOffset.X);
        const int32_t right = std::min<int32_t>(width, rect.Right()-RetainedOffset.X);
        const int32_t top = std::max<int32_t>(0, rect.Top()-RetainedOffset.Y);
        const int32_t bottom = std::min<int32_t>(int(RestoreRows.size()), rect.Bottom()-RetainedOffset.Y);
        if (left < right) for (int y = top; y < bottom; ++y) {
            auto& span = RestoreRows[y];
            span.X = std::min(span.X, left);
            span.Y = std::max(span.Y, right);
        }
    }
    // A full fragment replay clears and reconstructs every color/depth pixel
    // in the damage rectangle. Avoid first building an image it replaces.
    if(directReplay&&(ResolveAllObjects||ResolveRegions.size()==1)){
        const auto& area=ResolveAllObjects?rect:ResolveRegions.front();
        const int x0=std::max(rect.Left(),area.Left()),y0=std::max(rect.Top(),area.Top());
        const int x1=std::min(rect.Right(),area.Right()),y1=std::min(rect.Bottom(),area.Bottom());
        if(x0<x1&&y0<y1){
            // Merge only the complement of the replay, as four disjoint strips.
            // Every pixel inside the replay is reconstructed by ResolveComposite.
            const st::Rectangle strips[]={
                {rect.Left(),rect.Top(),rect.Width,y0-rect.Top()},
                {rect.Left(),y1,rect.Width,rect.Bottom()-y1},
                {rect.Left(),y0,x0-rect.Left(),y1-y0},
                {x1,y0,rect.Right()-x1,y1-y0}};
            for(const auto& strip:strips){
                if(strip.Width<=0||strip.Height<=0)continue;
                Composite.ClearRect(strip.Left(),strip.Top(),strip.Right(),strip.Bottom(),ClearColor);
                MergeLayer(StaticFloor.Buffer,Composite,strip);
                ApplyObjectShadows(strip,state);
                MergeLayer(StaticWall.Buffer,Composite,strip);
                MergeLayer(StaticObjects.Buffer,Composite,strip);
            }
#if defined(__vita__)
            if(vitaTrace::Enabled){
                ++vitaTrace::Current.PreDraw.DirectReplays;
                vitaTrace::Current.PreDraw.DirectReplayPixels+=std::uint64_t(x1-x0)*(y1-y0);
            }
#endif
            ResolveComposite({x0,y0,x1-x0,y1-y0},state);
            return;
        }
    }
    Composite.ClearRect(rect.X, rect.Y, rect.X + rect.Width, rect.Y + rect.Height, ClearColor);
    MergeLayer(StaticFloor.Buffer, Composite, rect);
    ApplyObjectShadows(rect, state);
    MergeLayer(StaticWall.Buffer, Composite, rect);
    MergeLayer(StaticObjects.Buffer, Composite, rect);
    if (ResolveAllObjects) ResolveComposite(rect, state);
    else for (const auto& region : ResolveRegions) {
        if (region.X >= rect.Right() || region.Y >= rect.Bottom() ||
            region.Right() <= rect.X || region.Bottom() <= rect.Y) continue;
        const int x0 = std::max(region.X, rect.X), y0 = std::max(region.Y, rect.Y);
        const int x1 = std::min(region.Right(), rect.Right()), y1 = std::min(region.Bottom(), rect.Bottom());
        // Other pixels of an already resolved group remain valid. Clear the
        // intersection before replaying, so cached alpha is never applied twice.
        ResolveComposite(st::Rectangle(x0, y0, x1 - x0, y1 - y0), state);
    }
}

void World2D::MarkDynamic(int x0, int y0, int x1, int y1) {
    if (!RetainedTarget) return;
    x0 = std::max(0, x0);
    x1 = std::min<int>(RetainedTarget->Width, x1);
    if (x0 >= x1) return;
    y1 = std::min<int>(RetainedTarget->Height, y1);
    for (int y = std::max(0, y0); y < y1; ++y) {
        auto& span = RestoreRows[y];
        span.X = std::min<int32_t>(span.X, x0);
        span.Y = std::max<int32_t>(span.Y, x1);
    }
}

void World2D::CaptureMosaicDepth(WorldState& state, Framebuffer& target, MosaicDepth& capture, st::Point offset) {
    using Layer = MosaicDepth::Layer;
    for (const auto* object : Blueprint->Objects) {
        if (object->Level == 1 && object->ObjectID > 0 && object->AuthoredTS1Object)
            capture.AuthoredObjects.push_back(object->ObjectID);
    }
    std::sort(capture.AuthoredObjects.begin(),capture.AuthoredObjects.end());
    const auto area = capture.Area;
    const auto& objects = StaticObjects.Buffer;
    // The static-object layer was merged last. Its actual coverage and depth
    // determine where an object can own the resulting depth, including ties.
    if (!ResolveAllObjects) {
        for (int y = area.Top(); y < area.Bottom(); ++y) {
            const int cy = y + offset.Y;
            if (cy < 0 || cy >= objects.Height) continue;
            for (int x = area.Left(); x < area.Right(); ++x) {
                const int cx = x + offset.X;
                if (cx < 0 || cx >= objects.Width) continue;
                const size_t pos = size_t(cy) * objects.Width + cx;
                if ((objects.Color[pos] >> 24) >= 3 && objects.Depth[pos] == target.Depth[size_t(y)*target.Width+x])
                    capture.Layers[capture.Index(x,y)] = Layer::CachedObjects;
            }
        }
    }

    auto* batch = state._2D;
    // A wall may own the final depth wherever neither a later object nor a roof
    // won. Replay only the clipped mosaic area in the original wall order.
    const auto& walls = StaticWall.Buffer;
    bool replayWalls = false;
    // The high-wall and lowered-face formulas have separate validated scopes.
    const bool allWallsUp = !state.DynamicCutaway &&
        std::none_of(Blueprint->Cutaway.begin(), Blueprint->Cutaway.end(), [](bool cut) { return cut; });
    const auto wallLayer = allWallsUp ? Layer::CachedWalls : Layer::CachedDownRightWalls;
    if (!state.DrawRoofs && Blueprint->Walls && Blueprint->WallsAt) {
        for (int y = area.Top(); y < area.Bottom(); ++y) {
            const int cy = y + offset.Y;
            if (cy < 0 || cy >= walls.Height) continue;
            for (int x = area.Left(); x < area.Right(); ++x) {
                const int cx = x + offset.X;
                if (cx < 0 || cx >= walls.Width) continue;
                auto& layer = capture.Layers[capture.Index(x,y)];
                const size_t pos = size_t(cy) * walls.Width + cx;
                if (layer == Layer::Other && (walls.Color[pos] >> 24) >= 3 &&
                    walls.Depth[pos] == target.Depth[size_t(y) * target.Width + x]) {
                    layer = wallLayer;
                    replayWalls = true;
                }
            }
        }
    }
    if (replayWalls) {
        batch->Begin(state.Camera());
        Blueprint->WallComp->Draw(state, !allWallsUp);
        batch->End(&capture, uint8_t(wallLayer));
    }

    if (!ResolveAllObjects) {
        for (const auto& rect : ResolveRegions) {
            const int top = std::max(area.Top(), rect.Top() - offset.Y);
            const int bottom = std::min(area.Bottom(), rect.Bottom() - offset.Y);
            const int left = std::max(area.Left(), rect.Left() - offset.X);
            const int right = std::min(area.Right(), rect.Right() - offset.X);
            if (top >= bottom || left >= right) continue;
            for (int y = top; y < bottom; ++y)
                std::fill_n(capture.Layers.begin() + capture.Index(left,y), right-left, Layer::ResolvedObjects);
        }
    } else {
        std::fill(capture.Layers.begin(),capture.Layers.end(),Layer::ResolvedObjects);
    }

    const auto scroll = batch->GetScroll();
    for (auto layer : {Layer::CachedObjects, Layer::ResolvedObjects}) {
        if (std::find(capture.Layers.begin(),capture.Layers.end(),layer) == capture.Layers.end()) continue;
        batch->Begin(state.Camera());
        for (auto* obj : Blueprint->Objects) {
            if (obj->Level > state.Level() ||
                (layer == Layer::CachedObjects && obj->renderInfo.Layer != WorldObjectRenderLayer::STATIC)) continue;
            const auto b = ObjectScreenBounds(obj,state);
            const int x = b.X - int(scroll.X), y = b.Y - int(scroll.Y);
            // Destination coordinates truncate after adding fractional offsets.
            if (b.Width <= 0 || b.Height <= 0 || x > area.Right() || y > area.Bottom() ||
                x + b.Width < area.Left() || y + b.Height < area.Top())
                continue;
            const auto position = obj->DrawPosition();
            batch->OffsetPixel(state.WorldSpace.GetScreenFromTile(position));
            batch->OffsetTile(position);
            batch->SetObjID(obj->ObjectID);
            obj->Draw(state);
        }
        // Both paths paint the object group after its architecture. Reemit the
        // same object order and tag only writers at the final accepted Z.
        batch->End(&capture, uint8_t(layer));
    }
}

void World2D::Draw(WorldState& state, Framebuffer& target, bool retain) {
    Draw(state,target,retain,nullptr);
}

void World2D::Draw(WorldState& state, Framebuffer& target, bool retain, MosaicDepth* capture) {
    if (Blueprint == nullptr || !CompositeValid) { RetainedTarget = nullptr; target.Clear(ClearColor); return; }
    auto _2d = state._2D;
    auto pxOffset = state.WorldSpace.GetScreenOffset();
    pxOffset = st::Vector2(-pxOffset.X, -pxOffset.Y);

    const int ox = (int)(pxOffset.X - Origin.X), oy = (int)(pxOffset.Y - Origin.Y);
    const st::Point offset(ox, oy);
    // The lot owns its frame across draws. With an unchanged view and composite,
    // only pixels touched by last frame's sprites, Sims or effects need restoring.
    const bool partial = retain && RetainedTarget == &target && RetainedOffset == offset;
    RetainedTarget = nullptr;
    for (int y = 0; y < target.Height; ++y) {
        const int left = partial ? RestoreRows[y].X : 0;
        const int right = partial ? RestoreRows[y].Y : target.Width;
        if (left >= right) continue;
        int sy = y + oy;
        uint32_t* tc = target.Color.data() + (size_t)y * target.Width;
        float* td = target.Depth.data() + (size_t)y * target.Width;
        const int x0 = std::clamp(-ox, left, right);
        const int x1 = std::clamp<int32_t>(Composite.Width - ox, left, right);
        if (sy < 0 || sy >= Composite.Height) {
            std::fill(tc + left, tc + right, ClearColor);
            std::fill(td + left, td + right, std::numeric_limits<float>::infinity());
            continue;
        }
        if (left < x0) {
            std::fill(tc + left, tc + x0, ClearColor);
            std::fill(td + left, td + x0, std::numeric_limits<float>::infinity());
        }
        if (x1 < right) {
            std::fill(tc + x1, tc + right, ClearColor);
            std::fill(td + x1, td + right, std::numeric_limits<float>::infinity());
        }
        if (x0 < x1) {
            const size_t src = (size_t)sy * Composite.Width + (x0 + ox);
            std::memcpy(tc + x0, Composite.Color.data() + src, (size_t)(x1 - x0) * sizeof(*tc));
            std::memcpy(td + x0, Composite.Depth.data() + src, (size_t)(x1 - x0) * sizeof(*td));
        }
    }
    if (retain) {
        RestoreRows.assign(target.Height, st::Point(target.Width, 0));
        RetainedOffset = offset;
        RetainedTarget = &target;
    }

    /**
     * Draw dynamic objects. If an object has been static for X frames move it back into the static layer
     */
    _2d->Target = &target;
    _2d->SetScroll(pxOffset);
    if (capture) CaptureMosaicDepth(state,target,*capture,offset);
    _2d->Begin(state.Camera());

    st::Rectangle worldBounds((int32_t)pxOffset.X, (int32_t)pxOffset.Y, (int32_t)state.WorldSpace.WorldPxWidth, (int32_t)state.WorldSpace.WorldPxHeight);

    for (auto obj : Blueprint->Objects) {
        if (obj->Level > state.Level()) continue;
        if (obj->renderInfo.Layer == WorldObjectRenderLayer::DYNAMIC && !obj->renderInfo.Composited) {
            auto tilePosition = obj->DrawPosition();
            auto oPx = state.WorldSpace.GetScreenFromTile(tilePosition);
            obj->ValidateSprite(state);
            auto b = obj->Bounding();
            st::Rectangle offBound(b.X + (int32_t)oPx.X, b.Y + (int32_t)oPx.Y, b.Width, b.Height);
            if (!(offBound.X < worldBounds.Right() && worldBounds.X < offBound.Right() &&
                  offBound.Y < worldBounds.Bottom() && worldBounds.Y < offBound.Bottom())) continue;
            // Sprite placement truncates after adding its fractional tile offset.
            if (retain) MarkDynamic(offBound.Left() - worldBounds.X - 1, offBound.Top() - worldBounds.Y - 1,
                                    offBound.Right() - worldBounds.X + 1, offBound.Bottom() - worldBounds.Y + 1);
            _2d->OffsetPixel(oPx);
            _2d->OffsetTile(tilePosition);
            _2d->SetObjID(obj->ObjectID);
            obj->Draw(state);
        }
    }
    _2d->End(capture);
    _2d->Target = nullptr;
}

}}
