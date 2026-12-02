/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
#pragma once
#include "simantics/VMArchitecture.h"
#include "simantics/VMContext.h"
#include <algorithm>
#include <optional>
#include <tuple>

namespace FSO::SimAntics::Utils {

struct BuildWallState {
    FSO::LotView::Model::WallTile Tile;
    uint16_t LogicalLeft = 0;
    uint16_t LogicalRight = 0;
};

inline auto WallBuildTopology(const BuildWallState& state) {
    const auto& wall = state.Tile;
    return std::tie(wall.Segments, wall.TopLeftStyle, wall.TopRightStyle, wall.ObjSetTLStyle,
                    wall.ObjSetTRStyle, wall.TopLeftDoor, wall.TopRightDoor, wall.OccupiedWalls,
                    state.LogicalLeft, state.LogicalRight);
}

inline auto WallBuildPatterns(const BuildWallState& state) {
    const auto& wall = state.Tile;
    return std::tie(wall.TopLeftPattern, wall.TopRightPattern, wall.BottomLeftPattern, wall.BottomRightPattern);
}

inline bool SameBuildWall(const BuildWallState& a, const BuildWallState& b) {
    return WallBuildTopology(a) == WallBuildTopology(b) && WallBuildPatterns(a) == WallBuildPatterns(b);
}

struct BuildWallSnapshot {
    size_t Story = 0;
    std::vector<BuildWallState> Cells;
    std::vector<int32_t> Order;
    bool HasLogicalLeft = false;
    bool HasLogicalRight = false;
};

inline BuildWallSnapshot CaptureBuildWallStory(const VMArchitecture& arch, size_t story) {
    BuildWallSnapshot result;
    result.Story = story;
    if (story >= arch.Walls.size()) return result;
    const auto& walls = arch.Walls[story];
    const auto& left = arch.TS1WallStyleTopLeft[story];
    const auto& right = arch.TS1WallStyleTopRight[story];
    result.HasLogicalLeft = !walls.empty() && walls.size() == left.size();
    result.HasLogicalRight = !walls.empty() && walls.size() == right.size();
    result.Order = arch.WallsAt[story];
    result.Cells.reserve(walls.size());
    for (size_t offset = 0; offset < walls.size(); ++offset) {
        const auto& wall = walls[offset];
        result.Cells.push_back({wall, result.HasLogicalLeft ? left[offset] : wall.TopLeftStyle,
                                result.HasLogicalRight ? right[offset] : wall.TopRightStyle});
    }
    return result;
}

struct BuildWallEdit {
    struct Cell {
        size_t Offset;
        BuildWallState Before;
        BuildWallState After;
    };
    size_t Story;
    std::vector<Cell> Cells;
    std::vector<int32_t> BeforeOrder;
    std::vector<int32_t> AfterOrder;
    bool BeforeLogicalLeft;
    bool BeforeLogicalRight;
    bool AfterLogicalLeft;
    bool AfterLogicalRight;
    bool TopologyChanges = false;
};

inline std::optional<BuildWallEdit> DiffBuildWallStory(const BuildWallSnapshot& before,
                                                      const BuildWallSnapshot& after,
                                                      bool floorPaintOnly, bool wallLineOnly) {
    using FSO::LotView::Model::WallSegments;
    if (before.Story != after.Story || before.Cells.size() != after.Cells.size()) return {};
    BuildWallEdit edit{before.Story, {}, {}, {}, before.HasLogicalLeft,
                       before.HasLogicalRight, after.HasLogicalLeft, after.HasLogicalRight};
    const auto attached = [](const auto& wall) {
        return wall.ObjSetTLStyle || wall.ObjSetTRStyle || wall.TopLeftDoor ||
               wall.TopRightDoor || wall.OccupiedWalls != 0;
    };
    const auto isDiagonal = [](WallSegments segments) {
        return segments == WallSegments::HorizontalDiag || segments == WallSegments::VerticalDiag;
    };
    for (size_t i = 0; i < before.Cells.size(); ++i) {
        const auto& a = before.Cells[i];
        const auto& b = after.Cells[i];
        if (SameBuildWall(a, b)) continue;
        bool topology = WallBuildTopology(a) != WallBuildTopology(b);
        if (((a.Tile.Segments | b.Tile.Segments) & WallSegments::AnyDiag) != 0) {
            const auto segments = a.Tile.Segments;
            const auto nextSegments = b.Tile.Segments;
            if (floorPaintOnly) {
                if (segments != nextSegments || !isDiagonal(segments) ||
                    a.Tile.TopLeftStyle >= 65534 || b.Tile.TopLeftStyle >= 65534 ||
                    a.Tile.TopLeftPattern >= 65534 || b.Tile.TopLeftPattern >= 65534 ||
                    a.Tile.TopRightPattern != b.Tile.TopRightPattern ||
                    a.Tile.BottomLeftPattern != b.Tile.BottomLeftPattern ||
                    a.Tile.BottomRightPattern != b.Tile.BottomRightPattern) return {};
                // On a diagonal, TopLeftStyle and TopLeftPattern are the two
                // floors. SetWall can also mirror the first into LogicalLeft.
                auto comparison = b;
                comparison.Tile.TopLeftStyle = a.Tile.TopLeftStyle;
                comparison.LogicalLeft = a.LogicalLeft;
                if (WallBuildTopology(a) != WallBuildTopology(comparison)) return {};
                topology = false;
            } else if (!wallLineOnly ||
                       !((segments == 0 && isDiagonal(nextSegments)) ||
                         (isDiagonal(segments) && nextSegments == 0))) {
                return {};
            }
        }
        // Geometry through an object-bearing tile can require object/support
        // history. Ordinary wallpaper on the same wall remains supported.
        if (topology && (attached(a.Tile) || attached(b.Tile))) return {};
        edit.TopologyChanges |= topology;
        edit.Cells.push_back({i, a, b});
    }
    if (!edit.Cells.empty() && before.Order != after.Order) {
        edit.BeforeOrder = before.Order;
        edit.AfterOrder = after.Order;
    }
    return edit;
}

// A transaction should preflight every story and the purse before restoring
// any part; it supplies the VMArchitecture committed revision guard as well.
inline bool MatchBuildWallStory(const VMArchitecture& arch, const BuildWallEdit& edit, bool redo) {
    if (edit.Story >= arch.Walls.size()) return false;
    const auto& walls = arch.Walls[edit.Story];
    const auto& left = arch.TS1WallStyleTopLeft[edit.Story];
    const auto& right = arch.TS1WallStyleTopRight[edit.Story];
    const bool hasLeft = !walls.empty() && left.size() == walls.size();
    const bool hasRight = !walls.empty() && right.size() == walls.size();
    if (hasLeft != (redo ? edit.BeforeLogicalLeft : edit.AfterLogicalLeft) ||
        hasRight != (redo ? edit.BeforeLogicalRight : edit.AfterLogicalRight)) return false;
    // A successful no-op SetWall can move a tile to the end of WallsAt.
    // The caller's committed revision and changed cells gate content instead.
    return std::all_of(edit.Cells.begin(), edit.Cells.end(), [&](const BuildWallEdit::Cell& cell) {
        if (cell.Offset >= walls.size()) return false;
        const auto& wall = walls[cell.Offset];
        const BuildWallState live{wall, hasLeft ? left[cell.Offset] : wall.TopLeftStyle,
                                      hasRight ? right[cell.Offset] : wall.TopRightStyle};
        return SameBuildWall(live, redo ? cell.Before : cell.After);
    });
}

inline void ApplyBuildWallStory(VMArchitecture& arch, const BuildWallEdit& edit, bool redo) {
    if (edit.Cells.empty()) return;
    auto& walls = arch.Walls[edit.Story];
    auto& left = arch.TS1WallStyleTopLeft[edit.Story];
    auto& right = arch.TS1WallStyleTopRight[edit.Story];
    const auto prepare = [&](auto& values, bool enabled, bool leftSide) {
        if (!enabled) values.clear();
        else if (values.size() != walls.size()) {
            values.resize(walls.size());
            for (size_t i = 0; i < walls.size(); ++i)
                values[i] = leftSide ? walls[i].TopLeftStyle : walls[i].TopRightStyle;
        }
    };
    prepare(left, redo ? edit.AfterLogicalLeft : edit.BeforeLogicalLeft, true);
    prepare(right, redo ? edit.AfterLogicalRight : edit.BeforeLogicalRight, false);
    for (const auto& cell : edit.Cells) {
        const auto& next = redo ? cell.After : cell.Before;
        walls[cell.Offset] = next.Tile;
        if (!left.empty()) left[cell.Offset] = next.LogicalLeft;
        if (!right.empty()) right[cell.Offset] = next.LogicalRight;
    }
    if (!edit.BeforeOrder.empty() || !edit.AfterOrder.empty())
        arch.WallsAt[edit.Story] = redo ? edit.AfterOrder : edit.BeforeOrder;
    arch.MarkCommittedWallChange();
    arch.SignalRedraw();
}

inline void FinalizeBuildWallEdits(VMArchitecture& arch, bool topologyChanged) {
    if (topologyChanged) {
        arch.RegenRoomMap();
        if (arch.WallsChanged) arch.WallsChanged(&arch);
    } else if (arch.Context) {
        // Wall coverage contributes to Environment, even though painting
        // leaves routing rooms and portal edges intact.
        arch.Context->RebuildEnvironmentGeometry();
        arch.Context->FlushSpatialLighting();
    }
}
}
