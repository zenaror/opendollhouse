/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "world/PortableScene.h"

#include <algorithm>
#include <array>

namespace FSO::LotView {

// A terrain publication owns its base and only the pixels that were redrawn.
// A new full snapshot breaks the chain. Neither consumer has to retain a
// World2D framebuffer, and a skipped publication does not lose any pixels.
struct PortableTerrainDelta {
    static constexpr unsigned MaxSteps=32;
    static constexpr size_t MaxPatchPixels=256u*1024u;
    static constexpr size_t MaxRegions=8;

    static std::shared_ptr<const PortableTerrainDelta> Capture(
        const std::shared_ptr<const PortableSceneImage>& base,int width,int height,
        const std::vector<uint32_t>& pixels,st::Point shift,const std::vector<st::Rectangle>& repaired) {
        if (!base || width!=base->width || height!=base->height || width<=0 || height<=0 ||
            width>960 || height>544 || pixels.size()!=size_t(width)*height || !HasColor(*base) ||
            (!shift.X && !shift.Y) || shift.X<=-width || shift.X>=width ||
            shift.Y<=-height || shift.Y>=height || repaired.empty() || repaired.size()>MaxRegions)
            return {};
        const auto* previous=base->TerrainDelta.get();
        if (previous && previous->Steps>=MaxSteps) return {};

        const st::Rectangle view(0,0,width,height);
        const auto overlap=Intersect(view,Move(view,shift));
        size_t count=0,coverage=0;
        for (size_t i=0;i<repaired.size();++i) {
            const auto& rect=repaired[i];
            if (rect.X<0 || rect.Y<0 || rect.Width<=0 || rect.Height<=0 ||
                rect.X>=width || rect.Y>=height || rect.Width>width-rect.X || rect.Height>height-rect.Y)
                return {};
            for (size_t j=0;j<i;++j)
                if (Area(Intersect(rect,repaired[j]))) return {};
            const auto area=Area(rect);
            count+=area;
            coverage+=area-Area(Intersect(rect,overlap));
        }
        const auto history=(previous?previous->HistoryPixels:0)+count;
        if (coverage!=Area(view)-Area(overlap) ||
            history>std::min(MaxPatchPixels,Area(view)/2)) return {};

        auto next=std::make_shared<PortableTerrainDelta>();
        next->Base=base;
        next->Shift=shift;
        next->Steps=previous?previous->Steps+1:1;
        next->HistoryPixels=history;
        next->Regions=repaired.size();
        next->Pixels.reserve(count);
        for (size_t i=0;i<repaired.size();++i) {
            const auto& rect=repaired[i];
            next->Patches[i]={rect,next->Pixels.size()};
            for (int y=rect.Top();y<rect.Bottom();++y) {
                const auto row=pixels.begin()+size_t(y)*width+rect.X;
                next->Pixels.insert(next->Pixels.end(),row,row+rect.Width);
            }
        }
        return next;
    }

    static bool HasColor(const PortableSceneImage& image) {
        return image.depth.empty() && (image.has_pixels() || bool(image.TerrainDelta));
    }

    size_t StoredBytes() const { return sizeof(*this)+Pixels.capacity()*sizeof(uint32_t); }

    // This order is also the order of the captured repair rectangles in the frame.
    const uint32_t* Strip(size_t index) const { return Pixels.data()+Patches[index].Offset; }

    static uint32_t Sample(const PortableSceneImage& image,int x,int y) {
        const auto* node=&image;
        while (const auto* patch=node->TerrainDelta.get()) {
            for (size_t i=0;i<patch->Regions;++i) {
                const auto& r=patch->Patches[i].Rect;
                if (r.Contains(x,y)) return patch->Strip(i)[size_t(y-r.Y)*r.Width+x-r.X];
            }
            x-=patch->Shift.X;
            y-=patch->Shift.Y;
            node=patch->Base.get();
        }
        return node->rgba[size_t(y)*node->width+x];
    }

    // Reconstruct once when the atlas needs a complete image. Project older
    // contributors into the final view and clip at every intermediate view:
    // after a reversal a pixel that left the screen must come from a repair,
    // even if its original anchor position is visible again.
    static const uint32_t* Read(const PortableSceneImage& image,std::vector<uint32_t>& scratch) {
        if (!image.TerrainDelta) return image.rgba.data();
        CopyShifted(image,scratch,{});
        return scratch.data();
    }

    // Copy only the surviving pixels into the new view. The caller supplies
    // the exposed edges. This also works at a bounded history rollover.
    static void CopyShifted(const PortableSceneImage& image,std::vector<uint32_t>& scratch,
                            st::Point offset) {
        CopyRows(image,scratch,offset,0,image.height);
    }

private:
    friend struct PortableTerrainRoll;
    static void CopyRows(const PortableSceneImage& image,std::vector<uint32_t>& scratch,
                         st::Point offset,int first,int end) {
        struct Layer {
            const PortableTerrainDelta* Delta;
            st::Point Offset;
            st::Rectangle Visible;
        };
        std::array<Layer,MaxSteps> layers;
        size_t count=0;
        const int width=image.width,height=image.height;
        const st::Rectangle view(0,0,width,height);
        auto visible=Intersect({0,first,width,end-first},Move(view,offset));
        const auto* node=&image;
        while (const auto* patch=node->TerrainDelta.get()) {
            layers[count++]={patch,offset,visible};
            offset.X+=patch->Shift.X;
            offset.Y+=patch->Shift.Y;
            visible=Intersect(visible,Move(view,offset));
            node=patch->Base.get();
        }
        scratch.resize(size_t(width)*end);
        auto copy=[&](const uint32_t* source,int pitch,st::Rectangle destination,
                      const st::Rectangle& clip) {
            const auto r=Intersect(destination,clip);
            if (!Area(r)) return;
            for (int y=r.Top();y<r.Bottom();++y) {
                const size_t offset=size_t(y-destination.Y)*pitch+size_t(r.X-destination.X);
                std::copy_n(source+offset,r.Width,scratch.data()+size_t(y)*width+r.X);
            }
        };
        copy(node->rgba.data(),width,Move(view,offset),visible);
        while (count) {
            const auto& layer=layers[--count];
            for (size_t i=0;i<layer.Delta->Regions;++i) {
                const auto& region=layer.Delta->Patches[i].Rect;
                copy(layer.Delta->Strip(i),region.Width,Move(region,layer.Offset),layer.Visible);
            }
        }
    }

    struct Patch { st::Rectangle Rect; size_t Offset=0; };
    std::shared_ptr<const PortableSceneImage> Base;
    st::Point Shift{};
    unsigned Steps=0;
    size_t HistoryPixels=0,Regions=0;
    std::array<Patch,MaxRegions> Patches;
    std::vector<uint32_t> Pixels;

    static size_t Area(const st::Rectangle& r) { return size_t(r.Width)*r.Height; }
    static st::Rectangle Move(st::Rectangle r,st::Point p) {
        return {r.X+p.X,r.Y+p.Y,r.Width,r.Height};
    }
    static st::Rectangle Intersect(const st::Rectangle& a,const st::Rectangle& b) {
        const int x=std::max(a.Left(),b.Left()),y=std::max(a.Top(),b.Top());
        return {x,y,std::max(0,std::min(a.Right(),b.Right())-x),
                    std::max(0,std::min(a.Bottom(),b.Bottom())-y)};
    }
};

// Producer-only. Build a new anchor in slices while the published chain
// remains immutable. Mirror only the incoming repairs, never the whole view.
// The renderer still sees the actual preceding publication as TerrainScroll.Base.
struct PortableTerrainRoll {
    using Image=PortableSceneImage;
    using Delta=PortableTerrainDelta;
    static constexpr int Parts=8;

    static void Advance(std::shared_ptr<PortableTerrainRoll>& work,
                        const std::shared_ptr<const Image>& previous,
                        std::shared_ptr<const Delta>& patch) {
        if (work && work->Expected.lock()!=previous->TerrainDelta) work.reset();
        if (!work) {
            if (patch->Steps<=Delta::MaxSteps-Parts-2 &&
                patch->HistoryPixels<size_t(previous->width)*previous->height/4) return;
            auto roll=std::make_shared<PortableTerrainRoll>();
            roll->Source=previous;
            roll->Anchor=std::make_shared<Image>();
            roll->Anchor->width=previous->width;
            roll->Anchor->height=previous->height;
            roll->Anchor->rgba.reserve(size_t(previous->width)*previous->height);
            roll->Tail=roll->Anchor;
            work=std::move(roll);
        }
        auto& r=*work;
        const int h=r.Source->height;
        Delta::CopyRows(*r.Source,r.Anchor->rgba,{},h*r.Part/Parts,h*(r.Part+1)/Parts);
        auto next=std::make_shared<Delta>(*patch);
        next->Base=r.Tail;
        next->Steps=++r.Part;
        next->HistoryPixels=(r.PatchPixels+=next->Pixels.size());
        if (r.Part==Parts) {
            patch=std::move(next);
            work.reset();
            return;
        }
        auto image=std::make_shared<Image>();
        image->width=r.Source->width;
        image->height=h;
        image->TerrainDelta=std::move(next);
        r.Tail=std::move(image);
        r.Expected=patch;
    }

private:
    int Part=0;
    size_t PatchPixels=0;
    std::weak_ptr<const Delta> Expected;
    std::shared_ptr<const Image> Source,Tail;
    std::shared_ptr<Image> Anchor;
};

} // namespace FSO::LotView
