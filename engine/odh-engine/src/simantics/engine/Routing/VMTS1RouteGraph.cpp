// SPDX-License-Identifier: MPL-2.0
#include "simantics/engine/Routing/VMTS1RouteGraph.h"
#include "common/TS1/TS1AutonomyFloat.h"
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
#include "common/TS1RoutePolicy.h"
#endif
#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <type_traits>
namespace FSO { namespace SimAntics { namespace Engine { namespace Routing {
namespace {
using Common::TS1::AutonomyFloat::Round;
float Distance(st::Point a,st::Point b){
 const float x=Round(float(a.X-b.X)),y=Round(float(a.Y-b.Y));
 return Round(std::sqrt(Round(Round(x*x)+Round(y*y))));
}
st::Point Center(const TS1RouteRect& r){return {(r.X1+r.X2)/2,(r.Y1+r.Y2)/2};}
bool Inside(const TS1RouteRect& a,const TS1RouteRect& b){return a.X1>=b.X1&&a.X2<=b.X2&&a.Y1>=b.Y1&&a.Y2<=b.Y2;}
int32_t Word(uint32_t v){return v<=0x7fffffff?int32_t(v):int32_t(int64_t(v)-INT64_C(0x100000000));}
#if defined(ODH_VITA_FAST_VM_DISPATCH) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
constexpr int WeightCellSize=32;
#else
constexpr int WeightCellSize=64;
#endif
constexpr size_t GridThreshold=48;
int WeightCell(int coord){
 const int div=coord/WeightCellSize;
 return div-(coord<0&&coord%WeightCellSize!=0);
}
uint64_t WeightCellKey(int x,int y){return (uint64_t(uint32_t(x))<<32)|uint32_t(y);}
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
#if defined(ODH_VITA_FAST_VM_DISPATCH)
constexpr uint32_t GridAxis = 32;
#else
constexpr uint32_t GridAxis = 16;
#endif
size_t GridBucket(int x,int y) {
 return (uint32_t(y) & (GridAxis-1)) * GridAxis + (uint32_t(x) & (GridAxis-1));
}
#endif
}
bool VMTS1RouteGraph::Overlaps(const TS1RouteRect& a,const TS1RouteRect& b){return a.X1<b.X2&&b.X1<a.X2&&a.Y1<b.Y2&&b.Y1<a.Y2;}
TS1RouteRect VMTS1RouteGraph::Portal(const TS1RouteRect& a,const TS1RouteRect& b){
 TS1RouteRect r{std::max(a.X1,b.X1)-1,std::max(a.Y1,b.Y1)-1,std::min(a.X2,b.X2)+1,std::min(a.Y2,b.Y2)+1,0};
 return r.X1<r.X2&&r.Y1<r.Y2?r:TS1RouteRect{};
}
int VMTS1RouteGraph::FilterLinear(const TS1RouteRect& r)const{
 int found=-1;
 for(size_t i=0;i<State.Weights.size();++i)if(Overlaps(r,State.Weights[i])){
  found=int(i);if(State.Weights[i].Weight==std::numeric_limits<int32_t>::max())break;
 }
 return found;
}
// Each bit names one source rectangle. Wrapping the cell number can
// introduce false positives, which are checked with Overlaps below.
static uint64_t CellMask(const std::array<uint64_t, 32>& axis, int low, int high) {
 const int first = WeightCell(low), last = WeightCell(high - 1);
 if (last - first >= 31) return UINT64_MAX;
 uint64_t mask = 0;
 for (int i = first; i <= last; ++i) mask |= axis[uint32_t(i) & 31];
 return mask;
}
uint64_t VMTS1RouteGraph::SmallCandidates(const TS1RouteRect& r) const {
 return CellMask(SmallWeights.X, r.X1, r.X2) & CellMask(SmallWeights.Y, r.Y1, r.Y2);
}
void VMTS1RouteGraph::PrepareWeightGrid(){
 WeightGrid={};
 SmallWeights = {};
 if (!IndexRequested || State.Weights.empty()) return;
 if (State.Weights.size() < GridThreshold) {
#if defined(__GNUC__) || defined(__clang__)
  for (size_t i = 0; i < State.Weights.size(); ++i) {
   const auto& r = State.Weights[i];
   const uint64_t bit = uint64_t(1) << i;
   if (r.Weight == INT32_MAX) SmallWeights.Solid |= bit;
   const auto cover = [bit](auto& axis, int low, int high) {
    const int first = WeightCell(low), last = WeightCell(high - 1);
    for (int cell = first; cell <= std::min(last, first + 31); ++cell)
     axis[uint32_t(cell) & 31] |= bit;
   };
   cover(SmallWeights.X, r.X1, r.X2);
   cover(SmallWeights.Y, r.Y1, r.Y2);
  }
  SmallWeights.Source = State.Weights.data();
  SmallWeights.Count = State.Weights.size();
#endif
  return;
 }
 constexpr size_t maxCells=8192,maxReferences=262144,maxCellsPerRect=64;
 size_t references=0;
 try{
  WeightGrid.Marks.resize(State.Weights.size());
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
  WeightGrid.Offsets.resize(GridAxis * GridAxis + 1);
  const auto cells = [](const TS1RouteRect& r, auto visit) {
   const int x0 = WeightCell(r.X1), x1 = WeightCell(r.X2 - 1);
   const int y0 = WeightCell(r.Y1), y1 = WeightCell(r.Y2 - 1);
   const auto count = int64_t(x1 - x0 + 1) * (y1 - y0 + 1);
   if (count > maxCellsPerRect) return false;
   for (int y = y0; y <= y1; ++y)
    for (int x = x0; x <= x1; ++x) visit(GridBucket(x, y));
   return true;
  };
  for (uint32_t i = 0; i < State.Weights.size(); ++i) {
   if (!cells(State.Weights[i], [&](size_t bucket) {
    ++WeightGrid.Offsets[bucket + 1];
    ++references;
   })) WeightGrid.Global.push_back(i);
   if (references > maxReferences) { WeightGrid = {}; return; }
  }
  for (size_t i = 1; i < WeightGrid.Offsets.size(); ++i)
   WeightGrid.Offsets[i] += WeightGrid.Offsets[i - 1];
  WeightGrid.Indices.resize(references);
  // Fill backwards and turn the end offsets into start offsets.
  // Begin limits weights to 65536, so the largest index fits in uint16_t.
  for (size_t i = State.Weights.size(); i-- > 0;)
   cells(State.Weights[i], [&](size_t bucket) {
    WeightGrid.Indices[--WeightGrid.Offsets[bucket + 1]] = uint16_t(i);
   });
  for (size_t i = 0; i < GridAxis * GridAxis; ++i)
   WeightGrid.Offsets[i] = WeightGrid.Offsets[i + 1];
  WeightGrid.Offsets.back() = uint32_t(references);
#else
  WeightGrid.Cells.reserve(std::min(maxCells,State.Weights.size()*2));
  for(uint32_t i=0;i<State.Weights.size();++i){
   const auto& r=State.Weights[i];
   const int x0=WeightCell(r.X1),x1=WeightCell(r.X2-1),y0=WeightCell(r.Y1),y1=WeightCell(r.Y2-1);
   const auto count=int64_t(x1-x0+1)*(y1-y0+1);
   if(count>maxCellsPerRect){WeightGrid.Global.push_back(i);continue;}
   if(size_t(count)>maxReferences-references){WeightGrid={};return;}
   references+=size_t(count);
   for(int y=y0;y<=y1;++y)for(int x=x0;x<=x1;++x){
    WeightGrid.Cells[WeightCellKey(x,y)].push_back(i);
    if(WeightGrid.Cells.size()>maxCells){WeightGrid={};return;}
   }
  }
#endif
  WeightGrid.Source=State.Weights.data();WeightGrid.Count=State.Weights.size();
 }catch(const std::bad_alloc&){WeightGrid={};}
}
int VMTS1RouteGraph::Filter(const TS1RouteRect& r)const{
#if defined(__GNUC__) || defined(__clang__)
 if (IndexRequested && SmallWeights.Count && SmallWeights.Source == State.Weights.data() &&
     SmallWeights.Count == State.Weights.size() && r.X1 < r.X2 && r.Y1 < r.Y2) {
  const uint64_t possible = SmallCandidates(r) & ((uint64_t(1) << SmallWeights.Count) - 1);
  // Source order: first overlapping solid, otherwise last overlapping weight.
  for (uint64_t solid = possible & SmallWeights.Solid; solid; solid &= solid - 1) {
   const int i = __builtin_ctzll(solid);
   if (Overlaps(r, State.Weights[i])) return i;
  }
  for (uint64_t weighted = possible & ~SmallWeights.Solid; weighted;) {
   const int i = 63 - __builtin_clzll(weighted);
   if (Overlaps(r, State.Weights[i])) return i;
   weighted ^= uint64_t(1) << i;
  }
  return -1;
 }
#endif
 if(!IndexRequested||WeightGrid.Source!=State.Weights.data()||WeightGrid.Count!=State.Weights.size()||
    r.X1>=r.X2||r.Y1>=r.Y2)return FilterLinear(r);
 const int x0=WeightCell(r.X1),x1=WeightCell(r.X2-1),y0=WeightCell(r.Y1),y1=WeightCell(r.Y2-1);
 constexpr int maxQueryCells=128;
#if defined(ODH_VITA_FAST_VM_DISPATCH) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
 // A single bucket is in source order. Use the generic scan when
 // global obstacles could interleave with its entries.
 if(Search.ClipGrowth && FSO::Common::TS1RoutePolicy::BatchFrontier &&
    x0==x1 && y0==y1 && WeightGrid.Global.empty()) {
  int last=-1;
  const auto bucket=GridBucket(x0,y0);
  for(auto j=WeightGrid.Offsets[bucket];j<WeightGrid.Offsets[bucket+1];++j) {
   const auto i=WeightGrid.Indices[j];
   if(!Overlaps(r,State.Weights[i]))continue;
   if(State.Weights[i].Weight==INT32_MAX)return int(i);
   last=int(i);
  }
  return last;
 }
#endif
 if(int64_t(x1-x0+1)*(y1-y0+1)>maxQueryCells)return FilterLinear(r);
 // The original scan stops at the first solid obstacle, otherwise returning
 // the last overlapping weighted rectangle. Minimum/maximum source indices
 // preserve precisely that ordering while the grid only excludes empty areas.
 if(++WeightGrid.Stamp==0){std::fill(WeightGrid.Marks.begin(),WeightGrid.Marks.end(),0);++WeightGrid.Stamp;}
 int firstSolid=INT32_MAX,last=-1;
 const auto visit=[&](uint32_t i){
  if(int(i)>=firstSolid||WeightGrid.Marks[i]==WeightGrid.Stamp)return;
  WeightGrid.Marks[i]=WeightGrid.Stamp;
  if(!Overlaps(r,State.Weights[i]))return;
  if(State.Weights[i].Weight==INT32_MAX)firstSolid=int(i);
  else last=std::max(last,int(i));
 };
 for(auto i:WeightGrid.Global)visit(i);
 for(int y=y0;y<=y1;++y)for(int x=x0;x<=x1;++x){
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
  const size_t bucket = GridBucket(x,y);
  const auto end = WeightGrid.Offsets[bucket+1];
  for (auto j = WeightGrid.Offsets[bucket]; j < end; ++j) {
   const auto i = WeightGrid.Indices[j];
   if (i >= firstSolid) break;
   visit(i);
  }
#else
  const auto found=WeightGrid.Cells.find(WeightCellKey(x,y));
  if(found!=WeightGrid.Cells.end())for(auto i:found->second)visit(i);
#endif
 }
 return firstSolid==INT32_MAX?last:firstSolid;
}
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
void VMTS1RouteGraph::SearchGrid::Frontier::Place(size_t index,Item item) {
 const auto earlier=[](const Item& a,const Item& b) {
  return a.Cost<b.Cost || (a.Cost==b.Cost && a.Order<b.Order);
 };
 const auto put=[&](size_t slot,Item value) {
  Heap[slot]=value;
  Positions[value.Node]=uint16_t(slot+1);
 };
 while(index && earlier(item,Heap[(index-1)/2])) {
  const size_t parent=(index-1)/2;
  put(index,Heap[parent]);
  index=parent;
 }
 while(index*2+1<Heap.size()) {
  size_t child=index*2+1;
  if(child+1<Heap.size() && earlier(Heap[child+1],Heap[child]))++child;
  if(!earlier(Heap[child],item))break;
  put(index,Heap[child]);
  index=child;
 }
 put(index,item);
}
void VMTS1RouteGraph::SearchGrid::Frontier::Update(int node,float cost) {
 // No ordering for nonfinite costs. Leave the original scan in charge
 // if the query exceeds the auxiliary memory or sequence limits.
 if(node<0 || node>=4096 || !std::isfinite(cost) || Serial==UINT32_MAX) {
  Enabled=false;
  return;
 }
 try {
  if(size_t(node)>=Positions.size())Positions.resize(size_t(node)+1);
  const auto pos=Positions[node];
  if(pos) {
   // Decreasing a cost does not move this node in the original list.
   Place(pos-1,{cost,Heap[pos-1].Order,node});
  } else {
   // A reopened node goes to the end, even when it was seen earlier.
   Heap.emplace_back();
   Place(Heap.size()-1,{cost,++Serial,node});
  }
 } catch(const std::bad_alloc&) { Enabled=false; }
}
void VMTS1RouteGraph::SearchGrid::Frontier::Remove(int node) {
 if(size_t(node)>=Positions.size() || !Positions[node]){Enabled=false;return;}
 const size_t slot=Positions[node]-1;
 Positions[node]=0;
 const auto last=Heap.back();
 Heap.pop_back();
 if(slot<Heap.size())Place(slot,last);
}
#endif
bool VMTS1RouteGraph::SearchIndexValid() const {
 return IndexRequested && Search.Active && Search.RegionCount==State.Regions.size() &&
     Search.NodeCount==State.Nodes.size() && Search.Membership.size()==State.Nodes.size() &&
     Search.RegionSource==State.Regions.data() && Search.NodeSource==State.Nodes.data();
}
void VMTS1RouteGraph::IndexRegion(const TS1RouteRect& r) {
 if(!Search.Active)return;
 constexpr size_t maxReferences=262144,maxCellsPerRect=64;
#if !defined(__vita__) && !defined(ODH_VITA_R2_PREVIEW)
 constexpr size_t maxCells=8192;
#endif
 const int x0=WeightCell(r.X1),x1=WeightCell(r.X2-1),y0=WeightCell(r.Y1),y1=WeightCell(r.Y2-1);
 const int64_t count=int64_t(x1-x0+1)*(y1-y0+1);
 const uint32_t index=uint32_t(State.Regions.size()-1);
 try {
  if(count>maxCellsPerRect)Search.GlobalRegions.push_back(index);
  else {
   if(size_t(count)>maxReferences-Search.RegionReferences){Search={};return;}
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
   if(Search.Compact) {
    // Cap links at 512 KiB, including the sentinel. The linear search
    // always has the full State if this index is dropped.
    if(Search.RegionReferences+size_t(count)>=65536){Search={};return;}
    if(Search.Chains.empty()) {
     Search.Chains.resize(GridAxis*GridAxis);
     Search.Links.reserve(1024);
     Search.Links.push_back({});
    }
    for(int y=y0;y<=y1;++y)for(int x=x0;x<=x1;++x) {
     auto& cell=Search.Chains[GridBucket(x,y)];
     const auto next=uint32_t(Search.Links.size());
     Search.Links.push_back({index,0});
     if(cell.Last)Search.Links[cell.Last].Next=next;
     else cell.First=next;
     cell.Last=next;
    }
   } else {
    if(Search.Regions.empty())Search.Regions.resize(GridAxis*GridAxis);
    for(int y=y0;y<=y1;++y)for(int x=x0;x<=x1;++x)
     Search.Regions[GridBucket(x,y)].push_back(index);
   }
#else
   for(int y=y0;y<=y1;++y)for(int x=x0;x<=x1;++x) {
    Search.Regions[WeightCellKey(x,y)].push_back(index);
    if(Search.Regions.size()>maxCells){Search={};return;}
   }
#endif
   Search.RegionReferences+=size_t(count);
  }
  Search.RegionSource=State.Regions.data();
  Search.RegionCount=State.Regions.size();
 } catch(const std::bad_alloc&) {Search={};}
}
void VMTS1RouteGraph::IndexNode(int candidate,int region) {
 if(!Search.Active)return;
 if(State.Nodes.size()>16384){Search={};return;}
 try {
  // Duplicate (candidate, region) nodes exist in the source; keep the first,
  // exactly as the old Perimeter scan does.
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
  const auto slot=Search.DenseSlot(candidate,region,State.Goals.size());
  if(slot!=SIZE_MAX) {
   // The 16384-node guard above keeps one-based IDs within uint16_t.
   if(slot>=Search.ByRegion.size())Search.ByRegion.resize(slot+1);
   if(!Search.ByRegion[slot])Search.ByRegion[slot]=uint16_t(State.Nodes.size());
  } else
#endif
  {
   Search.Nodes.emplace(WeightCellKey(candidate,region),int32_t(State.Nodes.size()-1));
  }
  Search.Membership.push_back(0);
  Search.NodeSource=State.Nodes.data();
  Search.NodeCount=State.Nodes.size();
 } catch(const std::bad_alloc&) {Search={};}
}
int VMTS1RouteGraph::FindNode(int candidate,int region) const {
 if(SearchIndexValid()) {
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
  const auto slot=Search.DenseSlot(candidate,region,State.Goals.size());
  if(slot!=SIZE_MAX)return slot<Search.ByRegion.size()?int(Search.ByRegion[slot])-1:-1;
#endif
  const auto found=Search.Nodes.find(WeightCellKey(candidate,region));
  return found==Search.Nodes.end()?-1:found->second;
 }
 for(size_t i=0;i<State.Nodes.size();++i)
  if(State.Nodes[i].Candidate==candidate&&State.Nodes[i].Region==region)return int(i);
 return -1;
}
int VMTS1RouteGraph::Region(const TS1RouteRect& r)const{
 if(SearchIndexValid()&&r.X1<r.X2&&r.Y1<r.Y2) {
  const int x0=WeightCell(r.X1),x1=WeightCell(r.X2-1),y0=WeightCell(r.Y1),y1=WeightCell(r.Y2-1);
  if(int64_t(x1-x0+1)*(y1-y0+1)<=128) {
   uint32_t first=uint32_t(State.Regions.size());
   auto visit=[&](const std::vector<uint32_t>& indices) {
    for(uint32_t i:indices) {
     if(i>=first)break;
     if(Overlaps(r,State.Regions[i])){first=i;break;}
    }
   };
   visit(Search.GlobalRegions);
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
   if(!Search.Chains.empty()) {
    for(int y=y0;y<=y1;++y)for(int x=x0;x<=x1;++x)
     for(auto k=Search.Chains[GridBucket(x,y)].First;k;k=Search.Links[k].Next) {
      const auto i=Search.Links[k].Region;
      if(i>=first)break;
      if(Overlaps(r,State.Regions[i])){first=i;break;}
     }
   } else if(!Search.Regions.empty())
    for(int y=y0;y<=y1;++y)for(int x=x0;x<=x1;++x)
     visit(Search.Regions[GridBucket(x,y)]);
#else
   for(int y=y0;y<=y1;++y)for(int x=x0;x<=x1;++x) {
    const auto found=Search.Regions.find(WeightCellKey(x,y));
    if(found!=Search.Regions.end())visit(found->second);
   }
#endif
   return first==State.Regions.size()?-1:int(first);
  }
 }
 for(size_t i=0;i<State.Regions.size();++i)if(Overlaps(r,State.Regions[i]))return int(i);
 return -1;
}
#if defined(ODH_VITA_FAST_VM_DISPATCH) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
bool VMTS1RouteGraph::Grow(TS1RouteRect& r, int initial){
 if(FSO::Common::TS1RoutePolicy::BoundStrips && Search.ClipGrowth && FSO::Common::TS1RoutePolicy::BatchFrontier)
  return GrowRegion<true>(r,initial);
 return GrowRegion<false>(r,initial);
}
template<bool BoundStrips>
bool VMTS1RouteGraph::GrowRegion(TS1RouteRect& r, int initial){
#else
bool VMTS1RouteGraph::Grow(TS1RouteRect& r, int initial){
#endif
 const auto& o=State.Options;const auto seed=r;
 const auto tooLarge=[&]{return o.LimitSize&&(r.X2-r.X1>o.MaxSize||r.Y2-r.Y1>o.MaxSize);};
#if defined(ODH_VITA_FAST_VM_DISPATCH) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
 const bool remember=Search.ClipGrowth && FSO::Common::TS1RoutePolicy::BatchFrontier;
 // Begin and Perimeter only grow unoccupied seeds. The initial seed
 // is special but is inserted into an empty region list.
 if(tooLarge()||(initial>=0&&State.Weights[initial].Weight==INT32_MAX)||(!remember&&Region(r)>=0))return false;
#else
 if(tooLarge()||(initial>=0&&State.Weights[initial].Weight==INT32_MAX)||Region(r)>=0)return false;
#endif
#if defined(ODH_VITA_FAST_VM_DISPATCH) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
 const bool clip=Search.ClipGrowth && SearchIndexValid() &&
     WeightGrid.Source==State.Weights.data() && WeightGrid.Count==State.Weights.size() &&
     !WeightGrid.Offsets.empty() && (!o.LimitSize || o.MaxSize<=128);
#endif
 const int step=o.LimitSize?std::max<int32_t>(1,o.MaxSize/4):32;
 int steps[4]={-step,-step,step,step};int zeros=0;
#if defined(ODH_VITA_FAST_VM_DISPATCH) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
 // A face hit by an earlier strip still bounds this side: its
 // perpendicular span can only widen until the final aspect correction.
 int clearance[4]={INT32_MAX,INT32_MAX,INT32_MAX,INT32_MAX};
 // Compute clearance from a blocking face. Shrinking cannot introduce
 // a new intersection in cells already checked, so visit each cell once.
 const auto clipStrip=[&](int side,int32_t* const* edges) {
    auto& size=steps[side];
    const int axis=side&1;
    const int edge=*edges[side];
    // Preserve the original retry count even for the last failed step.
    const auto shorten=[&](int limit) {
     if constexpr(BoundStrips) {
      // Repeated division toward zero leaves floor(log2(abs(size)))
      // nonzero retries. The first attempt has already been counted.
      if(limit<=0 && size) {
       State.GrowthAttempts+=std::numeric_limits<unsigned>::digits-1-__builtin_clz(unsigned(std::abs(size)));
       size=0;
       return;
      }
     }
     while(size && std::abs(size)>limit) {
      size/=2;
      if(size)++State.GrowthAttempts;
     }
    };
    if constexpr(BoundStrips) {
     // All three bounds constrain the same monotonically halved step.
     int bound=clearance[side];
     if(o.LimitSize)bound=std::min(bound,o.MaxSize-(*edges[axis+2]-*edges[axis]));
     if(initial>=0) {
      const auto& w=State.Weights[initial];
      const int face[]={w.X1,w.Y1,w.X2,w.Y2};
      bound=Inside(r,w)?std::min(bound,std::abs(face[side]-edge)):0;
     }
     shorten(bound);
    } else {
     if(remember)shorten(clearance[side]);
     if(o.LimitSize)shorten(o.MaxSize-(*edges[axis+2]-*edges[axis]));
     if(initial>=0) {
      const auto& w=State.Weights[initial];
      if(!Inside(r,w))shorten(0);
      else {
       const int bound[]={w.X1,w.Y1,w.X2,w.Y2};
       shorten(std::abs(bound[side]-edge));
      }
     }
    }
    if(!size)return;
    auto strip=r;
    int32_t* limits[]={&strip.X1,&strip.Y1,&strip.X2,&strip.Y2};
    *limits[side^2]=edge;
    *limits[side]=edge+size;
    const auto cell=[](int coord) {
     if constexpr(BoundStrips) {
      static_assert(WeightCellSize==32 && (-1 >> 5)==-1);
      return coord >> 5; // floor division, including negative cells
     }
     return WeightCell(coord);
    };
    const int x0=cell(strip.X1),x1=cell(strip.X2-1);
    const int y0=cell(strip.Y1),y1=cell(strip.Y2-1);
    const auto test=[&](const TS1RouteRect& obstacle) {
     if constexpr(BoundStrips) {
      const bool x=(strip.X1<obstacle.X2) & (obstacle.X1<strip.X2);
      const bool y=(strip.Y1<obstacle.Y2) & (obstacle.Y1<strip.Y2);
      if(!(x & y))return;
     } else if(!Overlaps(strip,obstacle))return;
     int space;
     switch(side) {
      case 0: space=edge-obstacle.X2;break;
      case 1: space=edge-obstacle.Y2;break;
      case 2: space=obstacle.X1-edge;break;
      default:space=obstacle.Y1-edge;break;
     }
     if(remember)clearance[side]=space;
     shorten(space);
     *limits[side]=edge+size;
    };
    const auto weight=[&](uint32_t i) {
     if(int(i)>initial || State.Weights[i].Weight==INT32_MAX)test(State.Weights[i]);
    };
    for(auto i:WeightGrid.Global) { if(!size)break;weight(i); }
    for(auto i:Search.GlobalRegions) { if(!size)break;test(State.Regions[i]); }
    for(int y=y0;y<=y1 && size;++y)for(int x=x0;x<=x1 && size;++x) {
     const auto bucket=GridBucket(x,y);
     for(auto n=WeightGrid.Offsets[bucket];n<WeightGrid.Offsets[bucket+1] && size;++n)
      weight(WeightGrid.Indices[n]);
     if(!Search.Chains.empty())
      for(auto k=Search.Chains[bucket].First;k && size;k=Search.Links[k].Next)
       test(State.Regions[Search.Links[k].Region]);
    }
 };
#endif
 for(int attempt=0;attempt<200&&zeros<4;++attempt){
  const int side=attempt&3;bool accepted=false;
  // 469d75 retries THIS side after halving. Only acceptance or zero advances
  // the side and consumes the source's 200-visit budget.
  while(steps[side]){
   ++State.GrowthAttempts;const int delta=steps[side];zeros=0;
   int32_t* edges[]={&r.X1,&r.Y1,&r.X2,&r.Y2};
#if defined(ODH_VITA_FAST_VM_DISPATCH) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
   if(clip && r.X2-r.X1<=1024 && r.Y2-r.Y1<=1024) {
    clipStrip(side,edges);
    if(remember)clearance[side]-=std::abs(steps[side]);
    *edges[side]+=steps[side];
    accepted=steps[side]!=0;
    break;
   }
#endif
   *edges[side]+=delta;
   bool blocked = tooLarge() || (initial >= 0 && !Inside(r, State.Weights[initial]));
   if (!blocked && IndexRequested) {
    // The accepted rectangle already has the initial weight and no region
    // overlap. Growth only adds one strip. Any solid in it blocks growth,
    // but a lower-priority weight cannot replace the existing last match.
    auto strip = r;
    switch (side) {
     case 0: strip.X2 = r.X1 - delta; break;
     case 1: strip.Y2 = r.Y1 - delta; break;
     case 2: strip.X1 = r.X2 - delta; break;
     case 3: strip.Y1 = r.Y2 - delta; break;
    }
#if defined(ODH_VITA_FAST_VM_DISPATCH) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
    // On an accepted seed, growth only needs a yes/no answer. A solid or
    // a weight later than the seed blocks the strip, regardless of order.
    // Do not write query stamps, resolve a winning index or revisit
    // an intersection after the first blocker.
    if (SearchIndexValid() && WeightGrid.Source == State.Weights.data() &&
        WeightGrid.Count == State.Weights.size() && !WeightGrid.Offsets.empty() &&
        strip.X1 < strip.X2 && strip.Y1 < strip.Y2 &&
        int64_t(WeightCell(strip.X2-1)-WeightCell(strip.X1)+1) *
            (WeightCell(strip.Y2-1)-WeightCell(strip.Y1)+1) <= 128) {
     const int x0=WeightCell(strip.X1),x1=WeightCell(strip.X2-1);
     const int y0=WeightCell(strip.Y1),y1=WeightCell(strip.Y2-1);
     const auto weightBlocks = [&](uint32_t i) {
      const auto& weight = State.Weights[i];
      return (int(i)>initial || weight.Weight==INT32_MAX) && Overlaps(strip,weight);
     };
     const auto regionBlocks = [&](uint32_t i) { return Overlaps(strip,State.Regions[i]); };
     blocked=std::any_of(WeightGrid.Global.begin(),WeightGrid.Global.end(),weightBlocks) ||
             std::any_of(Search.GlobalRegions.begin(),Search.GlobalRegions.end(),regionBlocks);
     for(int y=y0;y<=y1&&!blocked;++y)for(int x=x0;x<=x1&&!blocked;++x) {
      const auto bucket=GridBucket(x,y);
      const auto first=WeightGrid.Indices.begin()+WeightGrid.Offsets[bucket];
      const auto last=WeightGrid.Indices.begin()+WeightGrid.Offsets[bucket+1];
      blocked=std::any_of(first,last,weightBlocks);
      if (!blocked && !Search.Chains.empty()) {
       for(auto k=Search.Chains[bucket].First;k;k=Search.Links[k].Next)
        if(regionBlocks(Search.Links[k].Region)){blocked=true;break;}
      } else if (!blocked && !Search.Regions.empty()) {
       const auto& regions=Search.Regions[bucket];
       blocked=std::any_of(regions.begin(),regions.end(),regionBlocks);
      }
     }
    } else {
#endif
     const int filter = Filter(strip);
     blocked = filter > initial || (filter >= 0 && State.Weights[filter].Weight == INT32_MAX) ||
               Region(strip) >= 0;
#if defined(ODH_VITA_FAST_VM_DISPATCH) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
    }
#endif
   } else if (!blocked) {
    const int filter = Filter(r);
    blocked = filter != initial || Region(r) >= 0;
   }
   if(blocked){
    *edges[side]-=delta;steps[side]/=2;
   }else{accepted=true;break;}
  }
  if(!accepted)++zeros;
 }

 if(o.LimitAspect){
  const int w=r.X2-r.X1,h=r.Y2-r.Y1;
  if(h<w&&Round(float(o.MaxAspect))<Round(float(w)/float(h))){
   const int width=o.MaxAspect*h;const int x=(seed.X1+seed.X2)/2-width/2;
   r.X1=std::clamp<int32_t>(x,r.X1,r.X2-width);r.X2=r.X1+width;
  }else if(w<=h&&Round(float(o.MaxAspect))<Round(float(h)/float(w))){
   const int height=o.MaxAspect*w;const int y=(seed.Y1+seed.Y2)/2-height/2;
   r.Y1=std::clamp<int32_t>(y,r.Y1,r.Y2-height);r.Y2=r.Y1+height;
  }
 }
 return r.X1<r.X2&&r.Y1<r.Y2;
}
int VMTS1RouteGraph::AddRegion(const TS1RouteRect& r){
 if(State.Regions.size()>=State.Options.MaxRegions){State.Stage=TS1RouteGraphStage::ResourceLimit;return -1;}
 if(Search.Active&&!SearchIndexValid())Search={};
 State.Regions.push_back(r);IndexRegion(r);return int(State.Regions.size()-1);
}
int VMTS1RouteGraph::AddNode(int candidate,int region,int weight){
 if(State.Nodes.size()>=State.Options.MaxNodes){State.Stage=TS1RouteGraphStage::ResourceLimit;return -1;}
 TS1RouteGraphNode node;node.Candidate=candidate;node.Region=region;node.Weight=weight;
 if(Search.Active&&!SearchIndexValid())Search={};
 State.Nodes.push_back(node);IndexNode(candidate,region);return int(State.Nodes.size()-1);
}
bool VMTS1RouteGraph::AppendEdge(int node){
 if(State.Edges.size()>=State.Options.MaxEdges){State.Stage=TS1RouteGraphStage::ResourceLimit;return false;}
 State.Edges.push_back(node);return true;
}
bool VMTS1RouteGraph::Begin(st::Point start,const std::vector<TS1RouteGraphGoal>& goals,
 const std::vector<TS1RouteRect>& a,const std::vector<TS1RouteRect>& b,const TS1RouteGraphOptions& options){
 State={};WeightGrid={};Search={};State.Options=options;State.Start=start;State.Goals=goals;
 // Defensive coordinate domain leaves headroom for source growth/midpoints.
 const auto coord=[](int x){return x>=-0x10000000&&x<=0x10000000;};
 const auto rect=[&](const TS1RouteRect& r){return coord(r.X1)&&coord(r.X2)&&coord(r.Y1)&&coord(r.Y2)&&r.X1<r.X2&&r.Y1<r.Y2;};
 if(!coord(start.X)||!coord(start.Y)||goals.size()>65535||a.size()>65536||b.size()>65536-a.size()||
    options.MaxRegions>INT32_MAX||options.MaxNodes>INT32_MAX||options.MaxEdges>INT32_MAX||
    (options.LimitSize&&(options.MaxSize<1||options.MaxSize>0x10000000))||(options.LimitAspect&&options.MaxAspect<1)||
    !std::all_of(a.begin(),a.end(),rect)||!std::all_of(b.begin(),b.end(),rect)||
    !std::all_of(goals.begin(),goals.end(),[&](const auto& g){return rect(g.Rect);})){State.Stage=TS1RouteGraphStage::Failed;return false;}
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
 if(FSO::Common::TS1RoutePolicy::CheckStorage)State.Weights.reserve(a.size()+b.size());
#endif
 State.Weights=a;State.Weights.insert(State.Weights.end(),b.begin(),b.end());
 return SeedSearch(true);
}
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
bool VMTS1RouteGraph::BeginLimitedPass(){
 if(State.Options.LimitSize || State.Options.MaxSize!=128 ||
    (State.Stage!=TS1RouteGraphStage::Done && State.Stage!=TS1RouteGraphStage::Refining))
  return false;
 // Only the size limit changes. Moving vectors with the same allocator
 // preserves the storage referenced by WeightGrid and SmallWeights.
 TS1RouteGraphState next;
 next.Start=State.Start;
 next.Options=State.Options;
 next.Options.LimitSize=true;
 next.Goals=std::move(State.Goals);
 next.Weights=std::move(State.Weights);
 ReleaseSearchStorage();
 State=std::move(next);
 Search={};
 return SeedSearch(false);
}
#endif
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
void VMTS1RouteGraph::ExchangeSearchStorage(bool release) noexcept {
 // Only move empty vectors. A nested search can borrow whatever remains
 // and returns its own storage without ever sharing a live frontier.
 static thread_local VMTS1RouteGraph spare;
 const bool extended = FSO::Common::TS1RoutePolicy::CheckStorage;
 size_t remaining = (extended ? 256 : 128) * 1024;
 const auto exchange = [&](auto& live, auto& saved) {
  if (!release) {
   if (live.empty() && saved.capacity()) live.swap(saved);
   return;
  }
  live.clear();
  if (live.capacity() > saved.capacity() && live.capacity() <= remaining / sizeof(live[0]))
   live.swap(saved);
  if (saved.capacity() > remaining / sizeof(saved[0]))
   saved = std::decay_t<decltype(saved)>{};
  remaining -= saved.capacity() * sizeof(saved[0]);
 };
 exchange(Search.Chains,spare.Search.Chains);
 exchange(Search.Links,spare.Search.Links);
 exchange(Search.Membership,spare.Search.Membership);
 exchange(State.Regions,spare.State.Regions);
 exchange(State.Edges,spare.State.Edges);
 exchange(State.Open,spare.State.Open);
 exchange(State.Closed,spare.State.Closed);
 exchange(Search.ByRegion,spare.Search.ByRegion);
 exchange(Search.Borders,spare.Search.Borders);
 exchange(Search.Queue.Positions,spare.Search.Queue.Positions);
 exchange(Search.Queue.Heap,spare.Search.Queue.Heap);
 exchange(State.Nodes,spare.State.Nodes);
 if (extended) {
  exchange(State.Starts,spare.State.Starts);
  exchange(State.Ends,spare.State.Ends);
  exchange(State.PathNodes,spare.State.PathNodes);
 }
}
void VMTS1RouteGraph::ReleaseSearchStorage() noexcept {
 if (Search.Compact && FSO::Common::TS1RoutePolicy::ReuseSearchStorage)
  ExchangeSearchStorage(true);
}
#endif
bool VMTS1RouteGraph::SeedSearch(bool buildGrid){
 // Small rooms use bounded masks instead of allocating both spatial grids.
 Search.Active=IndexRequested && State.Weights.size()>=GridThreshold;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
 // Latch the policy once. Every lookup must use the layout built by Begin.
 Search.Compact=Search.Active && FSO::Common::TS1RoutePolicy::CompactRouteIndex;
 Search.WideGoals=Search.Compact && FSO::Common::TS1RoutePolicy::WideGoalIndex;
 Search.ClipGrowth=Search.Compact && FSO::Common::TS1RoutePolicy::ClipGrowth;
 Search.Queue.Enabled=Search.ClipGrowth;
 if (Search.Compact && FSO::Common::TS1RoutePolicy::ReuseSearchStorage) {
  ExchangeSearchStorage(false);
  // Empty vectors with capacity can have a non-null data pointer.
  Search.RegionSource=State.Regions.data();
  Search.NodeSource=State.Nodes.data();
 }
#endif
 if(buildGrid)PrepareWeightGrid();
 const auto start=State.Start;
 const auto& goals=State.Goals;
 TS1RouteRect initial{start.X,start.Y,start.X+1,start.Y+1,0};Grow(initial, Filter(initial));
 if(AddRegion(initial)<0||AddNode(-1,0,0)<0||AddNode(-1,-1,0)<0)return false;
 for(size_t i=0;i<goals.size();++i){
  State.Starts.push_back(-1);State.Ends.push_back(-1);
  auto r=goals[i].Rect;const int filter=Filter(r);
  if(filter>=0&&State.Weights[filter].Weight==INT32_MAX)continue;
  int region=Region(r);
  if(region<0){if(!Grow(r, filter))continue;r.Weight=filter<0?0:State.Weights[filter].Weight;region=AddRegion(r);if(region<0)return false;}
  const int end=AddNode(int(i),region,State.Regions[region].Weight);if(end<0)return false;
  State.Ends.back()=end;const int begin=AddNode(int(i),0,goals[i].Rect.Weight);if(begin<0)return false;State.Starts.back()=begin;
 }
 State.Nodes[0].Entry=start;State.Nodes[0].G=State.Nodes[0].H=State.Nodes[0].F=0;State.Open.push_back(0);if(SearchIndexValid())Search.Membership[0]=1;
 State.Stage=TS1RouteGraphStage::Searching;return true;
}
bool VMTS1RouteGraph::Perimeter(int node){
 const int candidate=State.Nodes[node].Candidate;const auto region=State.Regions[State.Nodes[node].Region];
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
 // The first traversal covers all four sides with solids or permanent
 // regions. Later goals see the same ordered border, but need their own
 // nodes. Exclude terminal and same-region edges added by Neighbors().
 const int source=State.Nodes[node].Region;
 const bool share=Search.Compact && SearchIndexValid() && State.Goals.size()>1 &&
                  source>=0 && source<4096 && FSO::Common::TS1RoutePolicy::ReuseBorders;
 if(share && size_t(source)<Search.Borders.size()) {
  const auto saved=Search.Borders[source];
  if(saved.Base>=0) {
   for(int i=0;i<saved.Count;++i) {
    const int id=State.Nodes[State.Edges[saved.Base+i]].Region;
    int neighbor=FindNode(candidate,id);
    if(neighbor<0) neighbor=AddNode(candidate,id,State.Regions[id].Weight);
    if(neighbor<0 || !AppendEdge(neighbor))return false;
    ++State.Nodes[node].NeighborCount;
   }
   return true;
  }
 }
#endif
 TS1RouteRect seed{region.X1,region.Y1-1,region.X1+1,region.Y1,0};
 for(int side=0;side<4;){
#if defined(ODH_VITA_FAST_VM_DISPATCH) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
  // An integer perimeter seed occupies a single unit. If a non-start
  // region contains it, the seed and every extension already passed
  // the solid test. Region zero still needs the blocked-start check.
  const bool known=Search.ClipGrowth && FSO::Common::TS1RoutePolicy::BatchFrontier && SearchIndexValid();
  const int cached=known ? Region(seed) : -1;
  const int filter=cached>0 ? -1 : Filter(seed);
#else
  const int filter=Filter(seed);
#endif
  TS1RouteRect hit;
  if(filter>=0&&State.Weights[filter].Weight==INT32_MAX)hit=State.Weights[filter];
  else{
#if defined(ODH_VITA_FAST_VM_DISPATCH) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
   int regionID=known ? cached : Region(seed);
#else
   int regionID=Region(seed);
#endif
   if(regionID<0){hit=seed;if(!Grow(hit, filter)){State.Stage=TS1RouteGraphStage::InvalidGrowth;return false;}
    hit.Weight=filter<0?State.Options.DefaultWeight:State.Weights[filter].Weight;
    regionID=AddRegion(hit);if(regionID<0)return false;
   }
   int neighbor=FindNode(candidate,regionID);
   if(neighbor<0){neighbor=AddNode(candidate,regionID,State.Regions[regionID].Weight);if(neighbor<0)return false;}
   if(!AppendEdge(neighbor))return false;++State.Nodes[node].NeighborCount;hit=State.Regions[regionID];
  }
  int dx=0,dy=0;
  if(side==0){if(region.X2<seed.X2||region.X2<=hit.X2){dx=region.X2-seed.X1;dy=1;++side;}else dx=hit.X2-seed.X1;}
  else if(side==1){if(seed.Y2<=region.Y2&&hit.Y2<region.Y2)dy=hit.Y2-seed.Y1;else{dx=-1;dy=region.Y2-seed.Y1;++side;}}
  else if(side==2){if(region.X1<=seed.X1&&region.X1<hit.X1)dx=hit.X1-seed.X1-1;else{dx=region.X1-seed.X1-1;dy=-1;++side;}}
  else{if(region.Y1<=seed.Y1&&region.Y1<hit.Y1)dy=hit.Y1-seed.Y1-1;else{dx=1;dy=region.Y1-seed.Y1-1;++side;}}
  if(!dx&&!dy){State.Stage=TS1RouteGraphStage::Failed;return false;}
  seed.X1+=dx;seed.X2+=dx;seed.Y1+=dy;seed.Y2+=dy;
 }
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
 if(share && SearchIndexValid()) {
  try {
   if(Search.Borders.size()<=size_t(source))Search.Borders.resize(size_t(source)+1);
   Search.Borders[source]={State.Nodes[node].NeighborBase,State.Nodes[node].NeighborCount};
  } catch(const std::bad_alloc&) { /* Optional acceleration, retain the computed edges. */ }
 }
#endif
 return true;
}
bool VMTS1RouteGraph::Neighbors(int node){
 if(State.Nodes[node].NeighborCount>=0)return true;
 State.Nodes[node].NeighborCount=0;State.Nodes[node].NeighborBase=int(State.Edges.size());
 auto add=[&](int value){if(!AppendEdge(value))return false;++State.Nodes[node].NeighborCount;return true;};
 if(node==0){for(int start:State.Starts)if(start>=0&&!add(start))return false;return true;}
 if(node==1)return true;
 if(!Perimeter(node))return false;
 if(std::find(State.Ends.begin(),State.Ends.end(),node)!=State.Ends.end()&&!add(1))return false;
 if(std::find(State.Starts.begin(),State.Starts.end(),node)!=State.Starts.end())
  for(int end:State.Ends)if(end>=0&&State.Nodes[end].Region==State.Nodes[node].Region&&State.Nodes[end].Candidate==State.Nodes[node].Candidate&&!add(end))return false;
 return true;
}
float VMTS1RouteGraph::EdgeCost(int from,int to,st::Point& entry)const{
 const auto& a=State.Nodes[from];const auto& b=State.Nodes[to];entry=a.Entry;
 if(from==0)return float(State.Goals[b.Candidate].Rect.Weight);
 if(to==1)return 0;
 if(a.Region!=b.Region)entry=Center(Portal(State.Regions[a.Region],State.Regions[b.Region]));
 const int32_t sum=Word(uint32_t(a.Weight)+uint32_t(b.Weight)+2u);
 const int32_t weight=sum>=0?sum/2:int32_t((int64_t(sum)-1)/2);
 return Round(float(weight)*Round(Distance(a.Entry,entry)+1.f));
}
float VMTS1RouteGraph::Heuristic(int node)const{
 const auto& n=State.Nodes[node];return node<2?0:Distance(n.Entry,Center(State.Goals[n.Candidate].Rect));
}
bool VMTS1RouteGraph::CompletePath(){
 std::vector<int> reverse;int n=State.Current;
 for(size_t limit=0;n>=0&&limit<=State.Nodes.size();++limit){
  if(size_t(n)>=State.Nodes.size())return false;reverse.push_back(n);
  if(State.SelectedCandidate<0&&State.Nodes[n].Candidate>=0)State.SelectedCandidate=State.Nodes[n].Candidate;
  n=State.Nodes[n].Parent;
 }
 if(n>=0||State.SelectedCandidate<0)return false;
 int last=-1;
 for(auto i=reverse.rbegin();i!=reverse.rend();++i){const int region=State.Nodes[*i].Region;
  if(region>=0&&region!=last){State.PathNodes.push_back(*i);last=region;}}
 for(int node:State.PathNodes)State.Points.push_back(State.Nodes[node].Entry);
 if(State.Options.AppendGoalCenter&&!State.Points.empty())State.Points.push_back(Center(State.Goals[State.SelectedCandidate].Rect));
 return !State.Points.empty();
}
bool VMTS1RouteGraph::RefineSweep(){
 if(State.PathNodes.size()<2)return true;
 for(;;){
  const int64_t pass=int64_t(State.RefinePass)+1;const int step=std::max<int64_t>(1,100/(pass*pass));
  size_t improvements=0;
  for(size_t i=1;i<State.PathNodes.size();++i){
   const auto bounds=Portal(State.Regions[State.Nodes[State.PathNodes[i-1]].Region],State.Regions[State.Nodes[State.PathNodes[i]].Region]);
   const auto previous=State.Points[i-1],current=State.Points[i],next=i+1<State.Points.size()?State.Points[i+1]:current;
   auto best=current;float cost=Round(Distance(previous,current)+Distance(current,next));
   auto probe=[&](st::Point point){const float candidate=Round(Distance(previous,point)+Distance(point,next));if(candidate<cost){cost=candidate;best=point;++improvements;}};
   if(bounds.X2-bounds.X1>2){if(current.X<bounds.X2-step)probe({current.X+step,current.Y});if(bounds.X1+step<current.X)probe({current.X-step,current.Y});}
   if(bounds.Y2-bounds.Y1>2){if(current.Y<bounds.Y2-step)probe({current.X,current.Y+step});if(bounds.Y1+step<current.Y)probe({current.X,current.Y-step});}
   State.Points[i]=best;
  }
  if(improvements)return false;
  ++State.RefinePass;if(step<=1)return true;
 }
}
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
namespace {
void PackOpen(std::vector<int32_t>& open,size_t& removed) {
 if(!removed)return;
 open.erase(std::remove(open.begin(),open.end(),-1),open.end());
 removed=0;
}
}

void VMTS1RouteGraph::SearchThrough(int64_t budget) {
 size_t removed=0;
 struct Restore {
  std::vector<int32_t>& Open;
  size_t& Removed;
  ~Restore(){PackOpen(Open,Removed);}
 } restore{State.Open,removed};
 while(State.Stage==TS1RouteGraphStage::Searching &&
       int64_t(State.SearchSteps+State.RefineSteps)<=budget)
  Advance(&removed);
}

TS1RouteGraphStage VMTS1RouteGraph::Step(){return Advance(nullptr);}
TS1RouteGraphStage VMTS1RouteGraph::Advance(size_t* removed){
#else
TS1RouteGraphStage VMTS1RouteGraph::Step(){
#endif
 if(State.Stage==TS1RouteGraphStage::Refining){++State.RefineSteps;if(RefineSweep())State.Stage=TS1RouteGraphStage::Done;return State.Stage;}
 if(State.Stage!=TS1RouteGraphStage::Searching)return State.Stage;
 ++State.SearchSteps;const int current=State.Current;
 if(current==1){if(!CompletePath())State.Stage=TS1RouteGraphStage::Failed;else State.Stage=State.Options.Refine?TS1RouteGraphStage::Refining:TS1RouteGraphStage::Done;return State.Stage;}
 if(!Neighbors(current))return State.Stage;
 const int base=State.Nodes[current].NeighborBase,count=State.Nodes[current].NeighborCount;
 for(int k=0;k<count;++k){const int neighbor=State.Edges[base+k];st::Point entry;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
  // No portal geometry can improve an already cheaper path when
  // the wrapped edge weight is nonnegative. Preserve negative costs.
  if(removed && current>=2 && SearchIndexValid() && Search.Membership[neighbor]) {
   const auto& src=State.Nodes[current];
   const auto& dst=State.Nodes[neighbor];
   if(dst.G<=src.G && (neighbor==1 || Word(uint32_t(src.Weight)+uint32_t(dst.Weight)+2u)>=0))
    continue;
  }
#endif
  const float g=Round(State.Nodes[current].G+EdgeCost(current,neighbor,entry));
  if(SearchIndexValid()) {
   auto& membership=Search.Membership[neighbor];
   if(membership==2) {
    if(State.Nodes[neighbor].G<=g)continue;
    State.Closed.erase(std::find(State.Closed.begin(),State.Closed.end(),neighbor));
    membership=0;
   }
   if(membership==1) {if(!(g<State.Nodes[neighbor].G))continue;}
   else {State.Open.push_back(neighbor);membership=1;}
  } else {
   const auto closed=std::find(State.Closed.begin(),State.Closed.end(),neighbor),open=std::find(State.Open.begin(),State.Open.end(),neighbor);
   if(closed!=State.Closed.end()){if(State.Nodes[neighbor].G<=g)continue;State.Closed.erase(closed);}
   if(open!=State.Open.end()){if(!(g<State.Nodes[neighbor].G))continue;}else State.Open.push_back(neighbor);
  }
  auto& node=State.Nodes[neighbor];node.G=g;node.Entry=entry;node.H=Heuristic(neighbor);node.F=Round(node.G+node.H);node.Parent=current;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
  if(Search.Queue.Enabled && !Search.Queue.Heap.empty())Search.Queue.Update(neighbor,node.F);
#endif
 }
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
 // A stable heap gives each insertion a one-based serial. During an
 // uninterrupted search it is also the slot in the uncompressed open list.
 // Mark the slot in O(1) and pack once before exposing State to the caller.
 if(removed) {
  auto& q=Search.Queue;
  if(q.Enabled && SearchIndexValid() && !q.Heap.empty() &&
     q.Serial==State.Open.size() && q.Heap.size()+*removed==State.Open.size() &&
     size_t(current)<q.Positions.size() && q.Positions[current]) {
   const auto slot=q.Heap[q.Positions[current]-1].Order-1;
   if(slot<State.Open.size() && State.Open[slot]==current) {
    State.Closed.push_back(current);
    State.Open[slot]=-1;
    ++*removed;
    Search.Membership[current]=2;
    q.Remove(current);
    if(q.Heap.empty())State.Stage=TS1RouteGraphStage::Failed;
    else State.Current=q.Heap.front().Node;
    return State.Stage;
   }
  }
  // The optional index or heap may have run out of memory during Neighbors.
  // Restore the original order before falling back to linear selection.
  PackOpen(State.Open,*removed);
 }
#endif
 State.Open.erase(std::remove(State.Open.begin(),State.Open.end(),current),State.Open.end());State.Closed.push_back(current);if(SearchIndexValid())Search.Membership[current]=2;
 if(State.Open.empty()){State.Stage=TS1RouteGraphStage::Failed;return State.Stage;}
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
 // Small frontiers stay linear. Seed from canonical insertion order on
 // the first wide step, after removing the current node.
 auto& queue=Search.Queue;
 if(queue.Enabled && SearchIndexValid()) {
  if(!queue.Heap.empty())queue.Remove(current);
  else if(State.Open.size()>=160) {
   for(int id:State.Open) {
    queue.Update(id,State.Nodes[id].F);
    if(!queue.Enabled)break;
   }
  }
  if(queue.Enabled && queue.Heap.size()==State.Open.size()) {
   State.Current=queue.Heap.front().Node;
   return State.Stage;
  }
 }
#endif
 size_t best=0;for(size_t i=1;i<State.Open.size();++i)if(State.Nodes[State.Open[i]].F<State.Nodes[State.Open[best]].F)best=i;
 State.Current=State.Open[best];return State.Stage;
}
uint32_t VMTS1RouteGraph::SelectedOriginalIndex()const{
 return State.SelectedCandidate>=0&&size_t(State.SelectedCandidate)<State.Goals.size()?State.Goals[State.SelectedCandidate].OriginalIndex:UINT32_MAX;
}
}}}}
