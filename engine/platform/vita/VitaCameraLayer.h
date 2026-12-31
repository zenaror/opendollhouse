// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "VitaScenePlan.h"
#include "retained_renderer/VitaTerrainUploadPlan.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace odh::vita {

// Keep a minimum for each row of the upper triangle. The only changed
// boxes are the survivor and the slot filled by the former last element.
// Recheck rows that lost their winner. For every other row only those
// two columns can improve the minimum. Ties follow original painter order.
inline void MergeFragmentedRegions(std::vector<DrawBounds>& regions) {
    // Called only for 25 to 64 regions.
    struct Minimum { size_t column; float cost; };
    std::array<Minimum,64> best;
    auto join=[](const DrawBounds& a,const DrawBounds& b) -> DrawBounds {
        return {std::min(a.x0,b.x0),std::min(a.y0,b.y0),
                std::max(a.x1,b.x1),std::max(a.y1,b.y1)};
    };
    auto check=[&](size_t i,size_t j) {
        const auto &a=regions[i],&b=regions[j];
        const float cost=Area(join(a,b))-Area(a)-Area(b);
        auto& row=best[i];
        if (cost<row.cost || (cost==row.cost && j<row.column)) row={j,cost};
    };
    auto scan=[&](size_t i) {
        best[i]={regions.size(),std::numeric_limits<float>::max()};
        for (size_t j=i+1;j<regions.size();++j) check(i,j);
    };
    for (size_t i=0;i+1<regions.size();++i) scan(i);
    while (regions.size()>6) {
        size_t first=0;
        for (size_t i=1;i+1<regions.size();++i)
            if (best[i].cost<best[first].cost) first=i;
        const size_t second=best[first].column;
        regions[first]=join(regions[first],regions[second]);
        regions[second]=regions.back();
        regions.pop_back();
        if (regions.size()==6) break;
        for (size_t i=0;i+1<regions.size();++i) {
            const auto j=best[i].column;
            if (i==first || i==second || j==first || j==second || j>=regions.size()) {
                scan(i);
            } else {
                if (i<first) check(i,first);
                if (i<second && second<regions.size()) check(i,second);
            }
        }
    }
}

inline void MergeCameraRegions(std::vector<DrawBounds>& regions) {
    if (regions.size()>64) return;
    if (regions.size()>24) {
        MergeFragmentedRegions(regions);
        return;
    }
    while (regions.size()>6) {
        float best=std::numeric_limits<float>::max();
        size_t first=0,second=1;
        DrawBounds merged{};
        for (size_t i=0;i<regions.size();++i) for (size_t j=i+1;j<regions.size();++j) {
            const auto &a=regions[i],&b=regions[j];
            DrawBounds box{std::min(a.x0,b.x0),std::min(a.y0,b.y0),
                           std::max(a.x1,b.x1),std::max(a.y1,b.y1)};
            const auto excess=Area(box)-Area(a)-Area(b);
            if (excess<best) {best=excess;first=i;second=j;merged=box;}
        }
        regions[first]=merged;
        regions[second]=regions.back();
        regions.pop_back();
    }
}

// A scroll transfers color. Depth is reconstructed from the full command list
// in every repaired region. Pixels outside these regions are only ever blitted;
// a censor, which also reads depth, is handled by the ordinary path.
inline bool PlanCameraLayer(const Scene& old,PreparedScene& plan) {
    const auto& next=*plan.Data;
    const auto& a=*old.Frame;
    const auto& b=*next.Frame;
    const auto& pan=b.TerrainScroll;
    const int w=b.Width,h=b.Height,dx=pan.Shift.X,dy=pan.Shift.Y;
    if (a.Width!=w || a.Height!=h || a.ImageGeneration!=b.ImageGeneration ||
        a.Terrain==b.Terrain || pan.Base.lock()!=a.Terrain ||
        !old.Censors.empty() || !next.Censors.empty() ||
        !TerrainUploadPlan::Build(w,h,pan.Shift,pan.Repaired).Count) return false;

    // Track damage on a small grid. Strip intersections and overlapping
    // objects are redrawn once; adjacent equal-width spans share a scissor.
    constexpr int cell=16, stride=(960+cell-1)/cell;
    std::array<uint8_t,stride*((544+cell-1)/cell)> mask{};
    auto mark=[&](float x0,float y0,float x1,float y1) {
        int l=int(std::clamp(std::floor(x0),0.f,float(w)));
        int t=int(std::clamp(std::floor(y0),0.f,float(h)));
        int r=int(std::clamp(std::ceil(x1),0.f,float(w)));
        int btm=int(std::clamp(std::ceil(y1),0.f,float(h)));
        if (l>=r || t>=btm) return;
        for (int y=t/cell;y<=(btm-1)/cell;++y)
            std::fill_n(mask.begin()+y*stride+l/cell,(r-1)/cell-l/cell+1,1);
    };
    if (dx>0) mark(0,0,dx,h); else if (dx<0) mark(w+dx,0,w,h);
    if (dy>0) mark(0,0,w,dy); else if (dy<0) mark(0,h+dy,w,h);
    for (auto& r:pan.Repaired) mark(r.X,r.Y,r.Right(),r.Bottom());

    const auto &previous=old.List.cmds,&current=next.List.cmds;
    auto same=[&](size_t i,size_t j) {
        const auto &p=previous[i],&q=current[j];
        return p.kind==ts::DrawKind::Sprite && q.kind==p.kind &&
            p.x+dx==q.x && p.y+dy==q.y && p.image==q.image &&
            p.color==q.color && p.depth==q.depth && p.dc==q.dc &&
            !p.da && !q.da && !p.db && !q.db && p.ground_shadow==q.ground_shadow &&
            p.src_x==q.src_x && p.src_y==q.src_y && p.src_w==q.src_w && p.src_h==q.src_h &&
            p.flip_h==q.flip_h && p.flip_v==q.flip_v && p.composite_only==q.composite_only;
    };
    auto damage=[&](const ts::DrawCmd& c,int x,int y) {
        const auto r=ts::bounds_of(c);
        mark(r.x0+x-1,r.y0+y-1,r.x1+x+1,r.y1+y+1);
    };
    // Reuse only a common ordered subsequence. Lookahead recovers the
    // alignment across objects entering/leaving the viewport; missing a
    // match can only enlarge the region redrawn.
    size_t i=1,j=1;
    while (i<previous.size() && j<current.size()) {
        if (same(i,j)) { ++i; ++j; continue; }
        bool aligned=false;
        for (size_t k=1;k<=8 && !aligned;++k) {
            if (i+k<previous.size() && same(i+k,j)) {
                for (size_t n=0;n<k;++n) damage(previous[i++],dx,dy);
                aligned=true;
            } else if (j+k<current.size() && same(i,j+k)) {
                for (size_t n=0;n<k;++n) damage(current[j++],0,0);
                aligned=true;
            }
        }
        if (!aligned) { damage(previous[i++],dx,dy); damage(current[j++],0,0); }
    }
    while (i<previous.size()) damage(previous[i++],dx,dy);
    while (j<current.size()) damage(current[j++],0,0);

    const int cols=(w+cell-1)/cell,rows=(h+cell-1)/cell;
    // Separate the full edge bands first. Without this step a narrow new
    // strip would stretch every neighbouring object's scissor across the lot.
    int l=0,t=0,r=cols,bottom=rows;
    auto fullRow=[&](int y) {
        return std::all_of(mask.begin()+y*stride,mask.begin()+y*stride+cols,
                           [](uint8_t b){return b!=0;});
    };
    while (t<bottom && fullRow(t)) ++t;
    while (t<bottom && fullRow(bottom-1)) --bottom;
    if (t==bottom) return false;
    auto fullColumn=[&](int x) {
        for (int y=t;y<bottom;++y) if (!mask[y*stride+x]) return false;
        return true;
    };
    while (l<r && fullColumn(l)) ++l;
    while (l<r && fullColumn(r-1)) --r;
    auto bounds=[&](int x0,int y0,int x1,int y1) -> DrawBounds {
        return {float(std::min(w,x0*cell)),float(std::min(h,y0*cell)),
                float(std::min(w,x1*cell)),float(std::min(h,y1*cell))};
    };
    std::vector<DrawBounds> edges;
    if (t) edges.push_back(bounds(0,0,cols,t));
    if (bottom<rows) edges.push_back(bounds(0,bottom,cols,rows));
    if (l) edges.push_back(bounds(0,t,l,bottom));
    if (r<cols) edges.push_back(bounds(r,t,cols,bottom));

    // Match the interior rectangles to the actual clusters (e.g. two Sims
    // several rooms apart). Keep adjacent equal spans together first.
    std::vector<DrawBounds> regions;
    std::array<int,stride> above,here;
    above.fill(-1);
    for (int y=t;y<bottom;++y) {
        here.fill(-1);
        for (int x=l;x<r;) {
            if (!mask[y*stride+x]) { ++x; continue; }
            const int left=x++;
            while (x<r && mask[y*stride+x]) ++x;
            const auto box=bounds(left,y,x,y+1);
            int idx=above[left];
            if (idx>=0 && regions[idx].x1==box.x1) regions[idx].y1=box.y1;
            else {idx=int(regions.size());regions.push_back(box);}
            here[left]=idx;
        }
        above=here;
    }
    // Keep planning time bounded on fragmented scenes. Merge the nearest
    // rectangles in area cost, then draw the edge strips exactly once.
    if (regions.size()>64) return false;
    MergeCameraRegions(regions);
    regions.insert(regions.end(),edges.begin(),edges.end());
    float pixels=0;for(auto region:regions) pixels+=Area(region);
    if (regions.empty() || pixels>=0.6f*w*h) return false;
    plan.Dirty=std::move(regions);
    // The worker tests each bound once. The main thread receives draw indices
    // in the scene's original painter order, ready for the bounded passes.
    plan.RegionCommands.resize(plan.Dirty.size());
    for (size_t n=0;n<current.size();++n) {
        const auto box=ts::bounds_of(current[n]);
        for (size_t k=0;k<plan.Dirty.size();++k) {
            const auto clip=plan.Dirty[k];
            if (box.x0<clip.x1 && box.x1>clip.x0 && box.y0<clip.y1 && box.y1>clip.y0)
                plan.RegionCommands[k].push_back(n);
        }
    }
    plan.PanX=dx;
    plan.PanY=dy;
    return true;
}

} // namespace odh::vita
