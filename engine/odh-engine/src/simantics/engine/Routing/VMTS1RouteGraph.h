// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "core/math.h"
#include <array>
#include <cstdint>
#include <vector>
#include <unordered_map>
namespace FSO { namespace SimAntics { namespace Engine { namespace Routing {
struct TS1RouteRect {
    int32_t X1=0,Y1=0,X2=0,Y2=0,Weight=0;
};
struct TS1RouteGraphGoal { TS1RouteRect Rect; uint32_t OriginalIndex=0; };
struct TS1RouteGraphOptions {
    bool LimitSize=false,LimitAspect=false,Refine=true,AppendGoalCenter=true;
    int32_t MaxSize=128,MaxAspect=4,DefaultWeight=0;
    // Defensive native resource limits: reaching one fails explicitly.
    uint32_t MaxRegions=65536,MaxNodes=262144,MaxEdges=1048576;
};
enum class TS1RouteGraphStage : uint8_t { Empty,Searching,Refining,Done,Failed,InvalidGrowth,ResourceLimit };
struct TS1RouteGraphNode {
    int32_t Candidate=-1,Region=-1,NeighborCount=-1,NeighborBase=-1,Weight=0;
    st::Point Entry;
    int32_t Parent=-1;
    float F=0,G=0,H=0;
};
// Value-owned scratch for one synchronous original query. The VM consumer
// exhausts the source's work budget in the same call; it never inserts ticks
// between expansions or persists a search against a changing scene.
struct TS1RouteGraphState {
    TS1RouteGraphOptions Options;
    std::vector<TS1RouteGraphGoal> Goals;
    std::vector<TS1RouteRect> Weights,Regions;
    std::vector<TS1RouteGraphNode> Nodes;
    std::vector<int32_t> Starts,Ends,Edges,Open,Closed,PathNodes;
    std::vector<st::Point> Points;
    st::Point Start;
    TS1RouteGraphStage Stage=TS1RouteGraphStage::Empty;
    int32_t Current=0,SelectedCandidate=-1,RefinePass=0;
    uint64_t SearchSteps=0,RefineSteps=0,GrowthAttempts=0;
};
class VMTS1RouteGraph {
public:
    TS1RouteGraphState State;
    // Optional exact acceleration for a newly constructed, immutable query.
    // Reconstructed public State without its matching index uses the old scan.
    void EnableIndexedWeights(bool enabled) { IndexRequested=enabled; }
    bool Begin(st::Point start,const std::vector<TS1RouteGraphGoal>& goals,
               const std::vector<TS1RouteRect>& weightsA,
               const std::vector<TS1RouteRect>& weightsB={},
               const TS1RouteGraphOptions& options={});
    // Original query83023: one expansion OR one refinement sweep per call.
    TS1RouteGraphStage Step();
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    // Same inclusive search budget as a sequence of Step calls.
    void SearchThrough(int64_t budget);
    // Discard the completed query. Only empty storage survives this call.
    void ReleaseSearchStorage() noexcept;
    // Only for the immediate second pass of the same immutable query.
    // The caller must not edit State or replace the index between passes.
    bool BeginLimitedPass();
#endif
    uint32_t SelectedOriginalIndex() const;
    static bool Overlaps(const TS1RouteRect&,const TS1RouteRect&);
    static TS1RouteRect Portal(const TS1RouteRect&,const TS1RouteRect&);
private:
    struct WeightCellHash {
        size_t operator()(uint64_t key) const noexcept {
            // Mix both coordinates on 32-bit Vita as well as 64-bit hosts.
            return size_t(uint32_t(key)*0x9e3779b1u ^ uint32_t(key>>32)*0x85ebca6bu);
        }
    };
    // Compact broad phase for rooms below the spatial grid threshold.
    struct SmallWeightIndex {
        std::array<uint64_t, 32> X{}, Y{};
        uint64_t Solid = 0;
        const TS1RouteRect* Source = nullptr;
        size_t Count = 0;
    } SmallWeights;
    uint64_t SmallCandidates(const TS1RouteRect&) const;
    struct RouteWeightGrid {
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        // Immutable cell ranges in source order. One allocation for the
        // references instead of a map node and a vector per occupied cell.
        std::vector<uint32_t> Offsets;
        std::vector<uint16_t> Indices;
#else
        std::unordered_map<uint64_t,std::vector<uint32_t>,WeightCellHash> Cells;
#endif
        std::vector<uint32_t> Global;
        mutable std::vector<uint32_t> Marks;
        mutable uint32_t Stamp=0;
        const TS1RouteRect* Source=nullptr;
        size_t Count=0;
    } WeightGrid;
    // Dynamic rectangles and nodes belong to this one fresh graph query.
    // The recorded State remains the canonical ordered representation.
    struct SearchGrid {
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        // The query owns its buckets. Wrap coordinates outside one lot;
        // an exact intersection test rejects aliases.
        std::vector<std::vector<uint32_t>> Regions;
        // Store links by index so a vector reallocation cannot invalidate a
        // chain. Zero is the sentinel. Appending preserves source order.
        struct Chain { uint32_t First=0, Last=0; };
        struct Link { uint32_t Region, Next; };
        std::vector<Chain> Chains;
        std::vector<Link> Links;
        std::vector<uint16_t> ByRegion;
        // Indices, not pointers: adding a node or edge may reallocate its vector.
        struct Border { int32_t Base=-1, Count=0; };
        std::vector<Border> Borders;
        bool ClipGrowth=false;
        // State.Open remains authoritative. This optional heap selects its
        // first minimum without scanning every region of every goal.
        struct Frontier {
            struct Item { float Cost; uint32_t Order; int32_t Node; };
            std::vector<Item> Heap;
            std::vector<uint16_t> Positions; // one-based, zero if closed
            uint32_t Serial=0;
            bool Enabled=false;
            void Update(int node,float cost);
            void Remove(int node);
            void Place(size_t index,Item item);
        } Queue;
        bool Compact=false;
        bool WideGoals=false;
        size_t DenseSlot(int candidate, int region, size_t goals) const {
            if (!Compact || candidate<0 || size_t(candidate)>=goals ||
                region<0 || region>=4096) return SIZE_MAX;
            // Keep the original ceiling of 4096 * 16 one-based node IDs.
            // A wider row can use the same storage for the common low regions.
            // Remaining slots keep their original (candidate, region) map keys.
            if (goals>16 && (!WideGoals || goals>64)) return SIZE_MAX;
            const size_t slot=size_t(region)*goals+size_t(candidate);
            return slot<65536 ? slot : SIZE_MAX;
        }
#else
        std::unordered_map<uint64_t,std::vector<uint32_t>,WeightCellHash> Regions;
#endif
        std::vector<uint32_t> GlobalRegions;
        std::unordered_map<uint64_t,int32_t,WeightCellHash> Nodes;
        std::vector<uint8_t> Membership; // 0: neither, 1: open, 2: closed
        const TS1RouteRect* RegionSource=nullptr;
        const TS1RouteGraphNode* NodeSource=nullptr;
        size_t RegionCount=0, NodeCount=0, RegionReferences=0;
        bool Active=false;
    } Search;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    void ExchangeSearchStorage(bool release) noexcept;
    TS1RouteGraphStage Advance(size_t* removed);
#endif
    bool IndexRequested=false;
    bool SeedSearch(bool buildGrid);
    bool SearchIndexValid() const;
    void IndexRegion(const TS1RouteRect&);
    void IndexNode(int candidate,int region);
    int FindNode(int candidate,int region) const;
    void PrepareWeightGrid();
    int FilterLinear(const TS1RouteRect&) const;
    int Filter(const TS1RouteRect&) const;
    int Region(const TS1RouteRect&) const;
    bool Grow(TS1RouteRect&, int initial);
#if defined(ODH_VITA_FAST_VM_DISPATCH) && (defined(__vita__) || defined(ODH_VITA_R2_PREVIEW))
    template<bool BoundStrips> bool GrowRegion(TS1RouteRect&, int initial);
#endif
    int AddRegion(const TS1RouteRect&);
    int AddNode(int candidate,int region,int weight);
    bool AppendEdge(int node);
    bool Neighbors(int node);
    bool Perimeter(int node);
    float EdgeCost(int from,int to,st::Point& entry) const;
    float Heuristic(int node) const;
    bool CompletePath();
    bool RefineSweep();
};
}}}}
