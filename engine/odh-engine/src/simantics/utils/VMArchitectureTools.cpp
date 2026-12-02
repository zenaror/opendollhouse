/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.SimAntics.Utils.VMArchitectureTools
#include "simantics/utils/VMArchitectureTools.h"
#include <map>
#include <cstdlib>
#include <cstdio>
#include <cmath>
#include "simantics/VMArchitecture.h"
#include "simantics/VMContext.h"
#include "simantics/VM.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "simantics/utils/VMOriginalRoomCut.h"
#include "content/ContentManager.h"
#include <algorithm>
namespace FSO { namespace SimAntics { namespace Utils {
using namespace FSO::LotView::Model;
using st::Point;

/*
Look at this way up <----
Starting at % line, going cw. Middle is (0,0), and below it is the tile (0,0)..

       /\
      /  \ +x
     /\  %\
    /  \%  \
    \  /\  /
     \/  \/
      \  / +y
       \/
*/
const Point VMArchitectureTools::WLStartOff[8] = {
    Point(0, 0), Point(0, 0), Point(0, 0), Point(-1, 0), Point(-1, 0), Point(-1, -1), Point(0, -1), Point(0, -1),
};
const WallSegments VMArchitectureTools::WLMainSeg[8] = {
    WallSegments::TopRight, WallSegments::VerticalDiag, WallSegments::TopLeft, WallSegments::HorizontalDiag,
    WallSegments::TopRight, WallSegments::VerticalDiag, WallSegments::TopLeft, WallSegments::HorizontalDiag
};
const Point VMArchitectureTools::WLSubOff[4] = { Point(0, -1), Point(-1, 0), Point(0, -1), Point(-1, 0) };
const WallSegments VMArchitectureTools::WLSubSeg[4] = { WallSegments::BottomLeft, WallSegments::BottomRight, WallSegments::BottomLeft, WallSegments::BottomRight };
const Point VMArchitectureTools::WLStep[8] = {
    Point(1, 0), Point(1, 1), Point(0, 1), Point(-1, 1), Point(-1, 0), Point(-1, -1), Point(0, -1), Point(1, -1),
};
const WallSegments VMArchitectureTools::AnyDiag = WallSegments::HorizontalDiag | WallSegments::VerticalDiag;
const int32_t VMArchitectureTools::CutCheckDir[4][2] = { {-1, -1}, {-1, 1}, {1, 1}, {1, -1} };

int32_t VMArchitectureTools::DrawWall(VMArchitecture* target, Point pos, int32_t length, int32_t direction, uint16_t pattern, uint16_t style, int8_t level, bool force) {
    if (!force && !VerifyDrawWall(target, pos, length, direction, level)) return 0;

    int totalWalls = 0;
    pos += WLStartOff[direction];
    bool diagCheck = (direction % 2 == 1);
    for (int i = 0; i < length; i++) {
        auto wall = target->GetWall((int16_t)pos.X, (int16_t)pos.Y, level);
        if ((wall.Segments & (WLMainSeg[direction] | AnyDiag)) == 0 && (!diagCheck || (wall.Segments == 0))) {
            //no wall here already, apply it.
            wall.Segments |= WLMainSeg[direction];
            if (diagCheck) {
                wall.TopRightStyle = style;
                wall.BottomLeftPattern = pattern;
                wall.BottomRightPattern = pattern;
            } else if (WLMainSeg[direction] == WallSegments::TopRight) {
                wall.TopRightStyle = style;
                wall.TopRightPattern = pattern;
            } else {
                wall.TopLeftStyle = style;
                wall.TopLeftPattern = pattern;
            }

            totalWalls++;
            target->SetWall((int16_t)pos.X, (int16_t)pos.Y, level, wall);

            if (!diagCheck) {
                auto tPos = pos + WLSubOff[direction / 2];
                wall = target->GetWall((int16_t)tPos.X, (int16_t)tPos.Y, level);
                wall.Segments |= WLSubSeg[direction / 2];

                if (WLSubSeg[direction / 2] == WallSegments::BottomRight) wall.BottomRightPattern = pattern;
                else wall.BottomLeftPattern = pattern;

                target->SetWall((int16_t)tPos.X, (int16_t)tPos.Y, level, wall);
            }
        }
        pos += WLStep[direction];
    }
    return totalWalls;
}

int32_t VMArchitectureTools::EraseWall(VMArchitecture* target, Point pos, int32_t length, int32_t direction, int8_t level) {
    if (!VerifyEraseWall(target, pos, length, direction, level)) return 0;

    const auto* vm = target->Context->VM;
    auto* wallStyles = vm->TS1 ? FSO::Content::Content::Get()->WorldWalls.get() : nullptr;
    const auto segment = WLMainSeg[direction];
    int refund = 0;
    pos += WLStartOff[direction];
    bool diagCheck = (direction % 2 == 1);
    for (int i = 0; i < length; i++) {
        auto wall = target->GetWall((int16_t)pos.X, (int16_t)pos.Y, level);
        if ((wall.Segments & segment) > 0) {
            if (wallStyles) {
                const auto style = segment == WallSegments::TopLeft ? wall.TopLeftStyle : wall.TopRightStyle;
                const auto* installed = wallStyles->GetWallStyle(style == 255 ? 1 : style);
                if (installed && installed->Price > 0) refund += int32_t(int64_t(installed->Price) * 4 / 5);
            } else refund += 7;
        }
        wall.Segments &= ~segment;
        target->SetWall((int16_t)pos.X, (int16_t)pos.Y, level, wall);

        if (!diagCheck) {
            auto tPos = pos + WLSubOff[direction / 2];
            wall = target->GetWall((int16_t)tPos.X, (int16_t)tPos.Y, level);
            wall.Segments &= ~WLSubSeg[direction / 2];

            target->SetWall((int16_t)tPos.X, (int16_t)tPos.Y, level, wall);
        }
        pos += WLStep[direction];
    }
    return refund;
}

bool VMArchitectureTools::VerifyEraseWall(VMArchitecture* target, Point pos, int32_t length, int32_t direction, int8_t level) {
    pos += WLStartOff[direction];
    bool diagCheck = (direction % 2 == 1);
    for (int i = 0; i < length; i++) {
        if (pos.X <= 0 || pos.X >= target->Width || pos.Y <= 0 || pos.Y >= target->Height) return false;
        if (target->OutsideClip((int16_t)pos.X, (int16_t)pos.Y, level)) return false; // TS1(sims): FreeSO OutsideClip
        auto wall = target->GetWall((int16_t)pos.X, (int16_t)pos.Y, level);
        wall.Segments &= ~WLMainSeg[direction];
        if (!target->Context->CheckWallValid(LotTilePos::FromBigTile((int16_t)pos.X, (int16_t)pos.Y, level), wall)) return false;

        if (!diagCheck) {
            auto tPos = pos + WLSubOff[direction / 2];
            if (target->OutsideClip((int16_t)tPos.X, (int16_t)tPos.Y, level)) return false; // TS1(sims): FreeSO
            wall = target->GetWall((int16_t)tPos.X, (int16_t)tPos.Y, level);
            wall.Segments &= ~WLSubSeg[direction / 2];

            if (!target->Context->CheckWallValid(LotTilePos::FromBigTile((int16_t)tPos.X, (int16_t)tPos.Y, level), wall)) return false;
        }
        pos += WLStep[direction];
    }
    return true;
}

bool VMArchitectureTools::VerifyDrawWall(VMArchitecture* target, Point pos, int32_t length, int32_t direction, int8_t level) {
    pos += WLStartOff[direction];
    bool diagCheck = (direction % 2 == 1);
    for (int i = 0; i < length; i++) {
        if (pos.X <= 0 || pos.X >= target->Width || pos.Y <= 0 || pos.Y >= target->Height) return false;
        if (target->OutsideClip((int16_t)pos.X, (int16_t)pos.Y, level)) return false; // TS1(sims): FreeSO OutsideClip
        auto wall = target->GetWall((int16_t)pos.X, (int16_t)pos.Y, level);
        if ((wall.Segments & AnyDiag) == 0 && (!diagCheck || (wall.Segments == 0))) {
            wall.Segments &= ~WLMainSeg[direction];
            if (!target->Context->CheckWallValid(LotTilePos::FromBigTile((int16_t)pos.X, (int16_t)pos.Y, level), wall)) return false;
            if (!diagCheck) {
                auto tPos = pos + WLSubOff[direction / 2];
            if (target->OutsideClip((int16_t)tPos.X, (int16_t)tPos.Y, level)) return false; // TS1(sims): FreeSO
                wall = target->GetWall((int16_t)tPos.X, (int16_t)tPos.Y, level);
                if (!(level == 1 || target->Supported[level - 2][pos.Y * target->Width + pos.X] || target->Supported[level - 2][tPos.Y * target->Width + tPos.X])) return false;
                if ((wall.Segments & AnyDiag) == 0) {
                    wall.Segments |= WLSubSeg[direction / 2];
                    if (!target->Context->CheckWallValid(LotTilePos::FromBigTile((int16_t)tPos.X, (int16_t)tPos.Y, level), wall)) return false;
                }
                else return false;
            } else {
                if (!(level == 1 || target->Supported[level - 2][pos.Y * target->Width + pos.X])) return false;
            }
        }
        else return false;
        pos += WLStep[direction];
    }
    return true;
}

int32_t VMArchitectureTools::DrawWallRect(VMArchitecture* target, const st::Rectangle& rect, uint16_t pattern, uint16_t style, int8_t level) {
    if (!(
        VerifyDrawWall(target, Point(rect.X, rect.Y), rect.Width, 0, level) &&
        VerifyDrawWall(target, Point(rect.X, rect.Y), rect.Height, 2, level) &&
        VerifyDrawWall(target, Point(rect.X, rect.Y + rect.Height), rect.Width, 0, level) &&
        VerifyDrawWall(target, Point(rect.X + rect.Width, rect.Y), rect.Height, 2, level)
        )) return 0;
    int totalWalls = 0;
    totalWalls += DrawWall(target, Point(rect.X, rect.Y), rect.Width, 0, pattern, style, level, true);
    totalWalls += DrawWall(target, Point(rect.X, rect.Y), rect.Height, 2, pattern, style, level, true);
    totalWalls += DrawWall(target, Point(rect.X, rect.Y + rect.Height), rect.Width, 0, pattern, style, level, true);
    totalWalls += DrawWall(target, Point(rect.X + rect.Width, rect.Y), rect.Height, 2, pattern, style, level, true);
    return totalWalls;
}

int32_t VMArchitectureTools::GetPatternDirection(VMArchitecture* target, Point pos, uint16_t /*pattern*/, int32_t direction, int32_t altDir, int8_t level) {
    if (pos.X < 0 || pos.X >= target->Width || pos.Y < 0 || pos.Y >= target->Height) return -1;

    auto wall = target->GetWall((int16_t)pos.X, (int16_t)pos.Y, level);
    if ((wall.Segments & WallSegments::HorizontalDiag) > 0) {
        return direction;
    } else if ((wall.Segments & WallSegments::VerticalDiag) > 0) {
        return direction;
    }

    if ((wall.Segments & (WallSegments)(1 << direction)) > 0) { }
    else if ((wall.Segments & (WallSegments)(1 << altDir)) > 0) direction = altDir;
    else {
        return -1;
    }

    return direction;
}

PatternReplaceCount VMArchitectureTools::WallPatternDot(VMArchitecture* target, Point pos, uint16_t pattern, int32_t direction, int32_t altDir, int8_t level) {
    PatternReplaceCount fail; fail.Total = -1;
    if (pos.X < 0 || pos.X >= target->Width || pos.Y < 0 || pos.Y > target->Height) return fail;

    //pattern replace count used a little differently here. cost still stores replaced cost, but total stores replaced direction.
    PatternReplaceCount replaceCost(false);
    uint16_t replaced = 0;
    auto wall = target->GetWall((int16_t)pos.X, (int16_t)pos.Y, level);
    //direction starts lefttop, righttop
    if ((wall.Segments & WallSegments::HorizontalDiag) > 0 && wall.TopRightStyle == 1) {
        if (direction < 2) {
            //bottom (bottom right pattern)
            replaced = wall.BottomRightPattern;
            wall.BottomRightPattern = pattern;
        } else {
            //top (bottom left pattern)
            replaced = wall.BottomLeftPattern;
            wall.BottomLeftPattern = pattern;
        }
        target->SetWall((int16_t)pos.X, (int16_t)pos.Y, level, wall);
        if (replaced == pattern) return fail;
        replaceCost.Add(replaced);
        replaceCost.Total = direction;
        return replaceCost;
    } else if ((wall.Segments & WallSegments::VerticalDiag) > 0 && wall.TopRightStyle == 1) {
        if (direction > 0 && direction < 3) {
            //left
            replaced = wall.BottomLeftPattern;
            wall.BottomLeftPattern = pattern;
        } else {
            //right
            replaced = wall.BottomRightPattern;
            wall.BottomRightPattern = pattern;
        }
        target->SetWall((int16_t)pos.X, (int16_t)pos.Y, level, wall);
        if (replaced == pattern) return fail;
        replaceCost.Add(replaced);
        replaceCost.Total = direction;
        return replaceCost;
    }

    if ((wall.Segments & (WallSegments)(1 << direction)) > 0) { }
    else if ((wall.Segments & (WallSegments)(1 << altDir)) > 0) direction = altDir;
    else {
        return fail;
    }

    if (direction == 0 && wall.TopLeftThick()) { replaced = wall.TopLeftPattern; wall.TopLeftPattern = pattern; }
    else if (direction == 1 && wall.TopRightThick()) { replaced = wall.TopRightPattern; wall.TopRightPattern = pattern; }
    else if (direction == 2 && pos.X < target->Width && target->GetWall((int16_t)(pos.X + 1), (int16_t)pos.Y, level).TopLeftThick()) { replaced = wall.BottomRightPattern; wall.BottomRightPattern = pattern; }
    else if (direction == 3 && pos.Y < target->Height && target->GetWall((int16_t)pos.X, (int16_t)(pos.Y + 1), level).TopRightThick()) { replaced = wall.BottomLeftPattern; wall.BottomLeftPattern = pattern; }
    target->SetWall((int16_t)pos.X, (int16_t)pos.Y, level, wall);

    if (replaced == pattern) return fail;
    replaceCost.Add(replaced);
    replaceCost.Total = direction;
    return replaceCost;
}

PatternReplaceCount VMArchitectureTools::WallPatternFill(VMArchitecture* target, Point pos, uint16_t pattern, int8_t level) {
    if (pos.X < 0 || pos.X >= target->Width || pos.Y < 0 || pos.Y >= target->Height) return PatternReplaceCount();

    pos.X = std::max<int32_t>(std::min<int32_t>(pos.X, target->Width - 1), 0);
    pos.Y = std::max<int32_t>(std::min<int32_t>(pos.Y, target->Height - 1), 0);
    auto& walls = target->Walls[level - 1];

    auto width = target->Width;
    auto height = target->Height;
    PatternReplaceCount wallsCovered(false);

    std::vector<uint8_t> Map((size_t)(target->Width * target->Height), 0);

    //flood fill recursively. Each time choose find and choose the first "0" as the base.
    //The first recursion (outside) cannot fill into diagonals.
    std::stack<Point> spread;
    spread.push(pos);
    while (spread.size() > 0) {
        auto item = spread.top(); spread.pop();

        auto plusX = (item.X + 1) % width;
        auto minX = (item.X + width - 1) % width;
        auto plusY = (item.Y + 1) % height;
        auto minY = (item.Y + height - 1) % height;

        auto mainWalls = walls[item.X + item.Y * width];
        if ((uint8_t)mainWalls.Segments > 15) continue; //don't spread on diagonals for now

        auto PXWalls = walls[plusX + item.Y * width];
        auto PYWalls = walls[item.X + plusY * width];

        if (Map[plusX + item.Y * width] < 3 && ((PXWalls.Segments & WallSegments::TopLeft) == 0 || PXWalls.TopLeftStyle != 1))
            wallsCovered += SpreadOnto(walls, plusX, item.Y, 0, Map, width, height, spread, pattern, false);
        else {
            if (mainWalls.BottomRightPattern != pattern && PXWalls.TopLeftThick()) {
                wallsCovered.Add(mainWalls.BottomRightPattern);
                mainWalls.BottomRightPattern = pattern;
            }
        }

        if (Map[minX + item.Y * width] < 3 && ((mainWalls.Segments & WallSegments::TopLeft) == 0 || mainWalls.TopLeftStyle != 1))
            wallsCovered += SpreadOnto(walls, minX, item.Y, 2, Map, width, height, spread, pattern, false);
        else {
            if (mainWalls.TopLeftPattern != pattern && mainWalls.TopLeftThick()) {
                wallsCovered.Add(mainWalls.TopLeftPattern);
                mainWalls.TopLeftPattern = pattern;
            }
        }

        if (Map[item.X + plusY * width] < 3 && ((PYWalls.Segments & WallSegments::TopRight) == 0 || PYWalls.TopRightStyle != 1))
            wallsCovered += SpreadOnto(walls, item.X, plusY, 1, Map, width, height, spread, pattern, false);
        else {
            if (mainWalls.BottomLeftPattern != pattern && PYWalls.TopRightThick()) {
                wallsCovered.Add(mainWalls.BottomLeftPattern);
                mainWalls.BottomLeftPattern = pattern;
            }
        }

        if (Map[item.X + minY * width] < 3 && ((mainWalls.Segments & WallSegments::TopRight) == 0 || mainWalls.TopRightStyle != 1))
            wallsCovered += SpreadOnto(walls, item.X, minY, 3, Map, width, height, spread, pattern, false);
        else {
            if (mainWalls.TopRightPattern != pattern && mainWalls.TopRightThick()) {
                wallsCovered.Add(mainWalls.TopRightPattern);
                mainWalls.TopRightPattern = pattern;
            }
        }

        walls[item.X + item.Y * width] = mainWalls;
    }
    return wallsCovered;
}

PatternReplaceCount VMArchitectureTools::SpreadOnto(std::vector<WallTile>& walls, int32_t x, int32_t y, int32_t inDir, std::vector<uint8_t>& map, int32_t width, int32_t /*height*/, std::stack<Point>& spread, uint16_t pattern, bool floorMode) {
    PatternReplaceCount filled(false);
    auto wall = walls[x + y * width];
    if ((wall.Segments & WallSegments::HorizontalDiag) > 0 && (wall.TopRightStyle == 1 || floorMode)) {
        if (inDir < 2) {
            //bottom (bottom right pattern)
            if (!floorMode && wall.BottomLeftPattern != pattern) {
                filled.Add(wall.BottomLeftPattern);
                wall.BottomLeftPattern = pattern;
            }
            map[x + y * width] |= 1;
        } else {
            //top (bottom left pattern)
            if (!floorMode && wall.BottomRightPattern != pattern) {
                filled.Add(wall.BottomRightPattern);
                wall.BottomRightPattern = pattern;
            }
            map[x + y * width] |= 2;
        }
        if (!floorMode) walls[x + y * width] = wall;
    } else if ((wall.Segments & WallSegments::VerticalDiag) > 0 && (wall.TopRightStyle == 1 || floorMode)) {
        if (inDir > 0 && inDir < 3) {
            //left
            if (!floorMode && wall.BottomRightPattern != pattern) {
                filled.Add(wall.BottomRightPattern);
                wall.BottomRightPattern = pattern;
            }
            map[x + y * width] |= 1;
        } else {
            //right
            if (!floorMode && wall.BottomLeftPattern != pattern) {
                filled.Add(wall.BottomLeftPattern);
                wall.BottomLeftPattern = pattern;
            }
            map[x + y * width] |= 2;
        }
        if (!floorMode) walls[x + y * width] = wall;
    } else {
        map[x + y * width] = 3;
    }

    spread.push(Point(x, y));
    return filled;
}

PatternReplaceCount VMArchitectureTools::FloorPatternFill(VMArchitecture* target, Point pos, uint16_t pattern, int8_t level) {
    if (pattern > 65533 || target->OutsideClip((int16_t)pos.X, (int16_t)pos.Y, level)) return PatternReplaceCount(true); // TS1(sims): FreeSO
    if (pattern > 65533 || pos.X < 0 || pos.X >= target->Width || pos.Y < 0 || pos.Y >= target->Height) return PatternReplaceCount();
    // The PC floor brush fills from a whole tile. A diagonal may receive a
    // half-tile through a neighboring tile, but cannot start a room fill.
    if (target->Context->VM->TS1 && (target->GetWall(pos.X, pos.Y, level).Segments & AnyDiag) != 0)
        return PatternReplaceCount(true);

    pos.X = std::max<int32_t>(std::min<int32_t>(pos.X, target->Width - 1), 0);
    pos.Y = std::max<int32_t>(std::min<int32_t>(pos.Y, target->Height - 1), 0);
    auto& walls = target->Walls[level - 1];

    auto width = target->Width;
    auto height = target->Height;
    PatternReplaceCount floorsCovered(true);

    std::vector<uint8_t> Map((size_t)(target->Width * target->Height), 0);

    //flood fill recursively. Each time choose find and choose the first "0" as the base.
    //The first recursion (outside) cannot fill into diagonals.
    std::stack<Point> spread;
    spread.push(pos);
    while (spread.size() > 0) {
        auto item = spread.top(); spread.pop();
        if (target->OutsideClip((int16_t)item.X, (int16_t)item.Y, level)) continue; //do not spread into OOB (TS1(sims): FreeSO)

        auto plusX = (item.X + 1) % width;
        auto minX = (item.X + width - 1) % width;
        auto plusY = (item.Y + 1) % height;
        auto minY = (item.Y + height - 1) % height;

        auto mainWalls = walls[item.X + item.Y * width];
        auto floor = target->GetFloor((int16_t)item.X, (int16_t)item.Y, level);
        if ((uint8_t)mainWalls.Segments > 15) {
            //draw floor onto a diagonal;
            auto wall = walls[item.X + item.Y * width];
            uint8_t flags = Map[item.X + item.Y * width];

            if (flags == 3) continue;
            if ((mainWalls.Segments & WallSegments::HorizontalDiag) > 0) flags = (uint8_t)(3 - flags);

            if ((flags & 1) == 1 && wall.TopLeftPattern != pattern) {
                floorsCovered.Add(wall.TopLeftPattern);
                wall.TopLeftPattern = pattern;
                target->MarkCommittedWallChange();
            } else if ((flags & 2) == 2 && wall.TopLeftStyle != pattern) {
                floorsCovered.Add(wall.TopLeftStyle);
                wall.TopLeftStyle = pattern;
                target->MarkCommittedWallChange();
            }

            walls[item.X + item.Y * width] = wall;
            continue; //don't spread on diagonals for now
        } else {
            //normal tile, draw a floor here.
            if (floor.Pattern != pattern) {
                auto old = floor.Pattern;
                floor.Pattern = pattern;
                if (target->SetFloor((int16_t)item.X, (int16_t)item.Y, level, floor, false)) floorsCovered.DAdd(old);
            }
        }

        if (Map[plusX + item.Y * width] < 3 && (mainWalls.Segments & WallSegments::BottomRight) == 0)
            SpreadOnto(walls, plusX, item.Y, 0, Map, width, height, spread, pattern, true);

        if (Map[minX + item.Y * width] < 3 && (mainWalls.Segments & WallSegments::TopLeft) == 0)
            SpreadOnto(walls, minX, item.Y, 2, Map, width, height, spread, pattern, true);

        if (Map[item.X + plusY * width] < 3 && (mainWalls.Segments & WallSegments::BottomLeft) == 0)
            SpreadOnto(walls, item.X, plusY, 1, Map, width, height, spread, pattern, true);

        if (Map[item.X + minY * width] < 3 && (mainWalls.Segments & WallSegments::TopRight) == 0)
            SpreadOnto(walls, item.X, minY, 3, Map, width, height, spread, pattern, true);

        walls[item.X + item.Y * width] = mainWalls;
    }
    return floorsCovered;
}

namespace {

// The DVD's tile iterator visits the source slot chain, including objects
// contained by other objects on the tile.
template<class Allow>
bool AllTS1TileObjects(const VMArchitecture& arch, Point tile, size_t story, Allow allow) {
    auto& context = *arch.Context;
    const auto& heads = context.SpatialTileHeads[story - 1];
    const auto index = size_t(tile.Y) * arch.Width + tile.X;
    if (index >= heads.size() || heads[index] == 0) return true;
    auto* first = context.VM->GetObjectById(heads[index]);
    if (!first) return false;
    std::vector<VMEntity*> pending{first};
    size_t remaining = context.VM->Entities.size();
    while (!pending.empty()) {
        if (remaining-- == 0) return false;
        auto* member = pending.back();
        pending.pop_back();
        if (!allow(member)) return false;
        for (size_t n = context.TS1SourceVectorExtent(member); n > 0; --n) {
            if (auto* child = context.TS1SourceSlot(member, int(n - 1))) pending.push_back(child);
        }
    }
    return true;
}

} // namespace

static bool CanAddWater(VMArchitecture& arch, const st::Rectangle& rect, uint16_t pattern) {
    if (rect.X <= 0 || rect.Y <= 0 || rect.Width < 0 || rect.Height < 0 ||
        rect.Width >= arch.Width - rect.X - 1 || rect.Height >= arch.Height - rect.Y - 1) return false;
    const int endX = rect.X + rect.Width, endY = rect.Y + rect.Height;
    std::array<int, 4> anchor;
    const bool pool = pattern == UINT16_MAX;
    const auto& pondTiles = arch.TS1BuildPondTiles();
    const int height = arch.Terrain->GetTS1HeightQuad(rect.X, rect.Y, anchor)
        ? anchor[0] : arch.GetTerrainHeight(rect.X, rect.Y) / 10;
    constexpr int dx[] = {0, 0, -1, 1}, dy[] = {-1, 1, 0, 0};
    constexpr WallSegments edges[] = {WallSegments::TopRight, WallSegments::BottomLeft,
                                      WallSegments::TopLeft, WallSegments::BottomRight};
    for (int y = rect.Y; y <= endY; ++y) for (int x = rect.X; x <= endX; ++x) {
        if (arch.OutsideClip(x, y, 1)) return false;
        const auto offset = arch.GetOffset(x, y);
        if (pool) {
            if ((offset < pondTiles.size() && pondTiles[offset] != -1) ||
                arch.GetFloor(x, y, 1).Pattern == 65534) return false;
        } else if (arch.TS1PoolLayerValue(x, y) <= 16 ||
                   (offset < arch.TS1PoolTiles.size() && arch.TS1PoolTiles[offset])) return false;
        const auto walls = arch.GetWall(x, y, 1).Segments;
        if ((walls & WallSegments::AnyDiag) != 0) return false;
        std::array<int, 4> quad;
        if (arch.Terrain->GetTS1HeightQuad(x, y, quad)) {
            if (std::any_of(quad.begin(), quad.end(), [&](int corner) { return corner != height; })) return false;
        } else if (arch.GetTerrainSloped(x, y) || arch.GetTerrainHeight(x, y) / 10 != height) return false;
        // The water brush allows hidden objects and catalog windows. Object
        // move/placement flags are evaluated by the separate placement tools.
        if (!AllTS1TileObjects(arch, {x, y}, 1, [](VMEntity* object) {
            if (object->GetValue(Model::VMStackObjectVariable::Hidden)) return true;
            const auto* definition = object->MasterDefinition ? object->MasterDefinition
                : object->Object ? object->Object->OBJ : nullptr;
            return definition && definition->RoomFlags == 0 && definition->BuildModeType == 2;
        })) return false;
        for (int i = 0; i < 4; ++i) {
            if ((walls & edges[i]) == 0) continue;
            const int nx = x + dx[i], ny = y + dy[i];
            const auto neighbor = arch.GetOffset(nx, ny);
            const bool pond = !pool && neighbor < pondTiles.size() && pondTiles[neighbor] != -1;
            if ((nx >= rect.X && nx <= endX && ny >= rect.Y && ny <= endY) || pond ||
                arch.GetFloor(nx, ny, 1).Pattern == pattern) return false;
        }
    }
    return true;
}

PatternReplaceCount VMArchitectureTools::FloorPatternRect(VMArchitecture* target, const st::Rectangle& rect, uint16_t dir, uint16_t pattern, int8_t level) {
    PatternReplaceCount floorsCovered(true);
    const bool ts1Water = pattern >= 65534 && target->Context->VM->TS1;
    if (ts1Water && (level != 1 || !CanAddWater(*target, rect, pattern))) return floorsCovered;
    if (rect.Width == 0 && rect.Height == 0) {
        //dot mode, just fill a tile. can be a diagonal.
        if (rect.X < 0 || rect.X >= target->Width || rect.Y < 0 || rect.Y >= target->Width) return floorsCovered;
        if (target->OutsideClip((int16_t)rect.X, (int16_t)rect.Y, level)) return floorsCovered; // TS1(sims): FreeSO
        auto wall = target->GetWall((int16_t)rect.X, (int16_t)rect.Y, level);
        if ((wall.Segments & AnyDiag) > 0 && pattern < 65534) {
            bool side = ((wall.Segments & WallSegments::HorizontalDiag) > 0) ? (dir < 2) : (dir < 1 || dir > 2);
            if (side) {
                if (wall.TopLeftStyle != pattern) {
                    floorsCovered.Add(wall.TopLeftStyle);
                    wall.TopLeftStyle = pattern;
                }
            } else {
                if (wall.TopLeftPattern != pattern) {
                    floorsCovered.Add(wall.TopLeftPattern);
                    wall.TopLeftPattern = pattern;
                }
            }
            target->SetWall((int16_t)rect.X, (int16_t)rect.Y, level, wall);
        } else if ((wall.Segments & AnyDiag) == 0) {
            auto floor = target->GetFloor((int16_t)rect.X, (int16_t)rect.Y, level);
            if (floor.Pattern != pattern) {
                auto old = floor.Pattern;
                floor.Pattern = pattern;
                if (target->SetFloor((int16_t)rect.X, (int16_t)rect.Y, level, floor, ts1Water))
                    floorsCovered.DAdd(pattern == UINT16_MAX && old < 65534 ? 0 : old);
            } else if (pattern == 0 && level == 1 && target->Context->VM->TS1) {
                target->ClearTS1PoolRim((int16_t)rect.X, (int16_t)rect.Y);
            }
        }
        return floorsCovered;
    }

    auto xEnd = std::min(target->Width, rect.X + rect.Width + 1);
    auto yEnd = std::min(target->Height, rect.Y + rect.Height + 1);
    for (int y = std::max<int32_t>(0, rect.Y); y < yEnd; y++) {
        for (int x = std::max<int32_t>(0, rect.X); x < xEnd; x++) {
            if (target->OutsideClip((int16_t)x, (int16_t)y, level)) continue; // TS1(sims): never on the street
            auto wall = target->GetWall((int16_t)x, (int16_t)y, level);
            if ((wall.Segments & AnyDiag) > 0) //diagonal floors are stored in walls
            {
                // The pool tool cannot replace a diagonal wall's split floor.
                if (pattern != 65534) continue;
                if (wall.TopLeftStyle != pattern) {
                    wall.TopLeftStyle = pattern;
                    floorsCovered.Add(wall.TopLeftStyle);
                }

                if (wall.TopLeftPattern != pattern) {
                    wall.TopLeftPattern = pattern;
                    floorsCovered.Add(wall.TopLeftPattern);
                }
                target->SetWall((int16_t)x, (int16_t)y, level, wall);
            } else {
                auto floor = target->GetFloor((int16_t)x, (int16_t)y, level);
                if (floor.Pattern != pattern) {
                    auto old = floor.Pattern;
                    floor.Pattern = pattern;
                    if (target->SetFloor((int16_t)x, (int16_t)y, level, floor, ts1Water))
                        floorsCovered.DAdd(pattern == UINT16_MAX && old < 65534 ? 0 : old);
                } else if (pattern == 0 && level == 1 && target->Context->VM->TS1) {
                    target->ClearTS1PoolRim((int16_t)x, (int16_t)y);
                }
            }
        }
    }
    return floorsCovered;
}

//==== TERRAIN ==== TS1(sims): FreeSO VMArchitectureTools
static double DistanceToRect(Point pt, const st::Rectangle& rect) {
    int xDist = 0;
    if (pt.X < rect.Left()) xDist = pt.X - rect.Left();
    else if (pt.X > rect.Right()) xDist = rect.Right() - pt.X;
    int yDist = 0;
    if (pt.Y < rect.Top()) yDist = pt.Y - rect.Top();
    else if (pt.Y > rect.Bottom()) yDist = rect.Bottom() - pt.Y;
    return std::sqrt((double)(xDist * xDist + yDist * yDist));
}

int32_t VMArchitectureTools::DotTerrain(VMArchitecture* target, Point pos, int16_t mod) {
    if (pos.X < 0 || pos.Y < 0 || pos.X >= target->Width || pos.Y >= target->Height) return 0;
    int current = target->GetTerrainGrass((int16_t)pos.X, (int16_t)pos.Y);
    auto n = (uint8_t)std::max(0, std::min(255, current + mod));
    target->SetTerrainGrass((int16_t)pos.X, (int16_t)pos.Y, n);
    return (std::abs(current - n) + 63) / 64;
}

namespace {

bool AllowsSlope(VMEntity* object) {
    return (uint16_t(object->GetValue(Model::VMStackObjectVariable::PlacementFlags)) &
            uint16_t(VMPlacementFlags::OnSlope)) != 0;
}

st::Rectangle LevelCameraBounds(const st::Rectangle& vertices, int rotation) {
    using namespace OriginalRoomCutDetail;
    const auto a = Rotate({vertices.Left(), vertices.Top()}, rotation, SourceStride);
    const auto b = Rotate({vertices.Right(), vertices.Bottom()}, rotation, SourceStride);
    return {std::min(a.X, b.X), std::min(a.Y, b.Y), std::abs(a.X - b.X), std::abs(a.Y - b.Y)};
}

std::optional<Point> LevelObstructingTile(const VMArchitecture& arch, Point cameraVertex, int inverse,
                                          bool propagated) {
    using namespace OriginalRoomCutDetail;
    // The vertex lattice has one more point per side than the tile lattice.
    // The PC tests the four adjacent tiles in this camera-relative order.
    const Point adjacent[]{{0, 0}, {-1, 0}, {-1, -1}, {0, -1}};
    const auto& pondTiles = arch.TS1BuildPondTiles();
    for (const auto offset : adjacent) {
        const auto tile = Rotate(cameraVertex + offset, inverse);
        if (tile.X < 0 || tile.Y < 0 || tile.X >= arch.Width || tile.Y >= arch.Height) return tile;
        const auto index = size_t(tile.Y) * arch.Width + tile.X;
        if ((index < pondTiles.size() && pondTiles[index] != -1) ||
            arch.TS1PoolLayerValue(tile.X, tile.Y) <= 16) return tile;
        for (size_t story = 0; story < std::min(size_t(2), arch.Floors.size()); ++story) {
            if (arch.Floors[story][index].Pattern != 0 || int(arch.Walls[story][index].Segments) != 0)
                return tile;
            if (propagated && !AllTS1TileObjects(arch, tile, story + 1, AllowsSlope)) return tile;
        }
    }
    return std::nullopt;
}

bool LevelObjectCost(const VMArchitecture& arch, Point oriented, const st::Rectangle& cameraBounds,
                     const st::Rectangle& bounds, int inverse, int& cost,
                     std::optional<Point>& obstruction, std::optional<Point>& splitPart) {
    using namespace OriginalRoomCutDetail;
    const bool firstX = oriented.X == cameraBounds.Left();
    const bool firstY = oriented.Y == cameraBounds.Top();
    const bool outer = oriented.X == cameraBounds.Right() || oriented.Y == cameraBounds.Bottom();
    const auto borderClear = [&](Point cell) {
        const auto tile = Rotate(cell, inverse);
        if (tile.X <= 0 || tile.Y <= 0 || tile.X >= arch.Width - 1 || tile.Y >= arch.Height - 1) return true;
        if (AllTS1TileObjects(arch, tile, 1, AllowsSlope)) return true;
        obstruction = tile;
        return false;
    };
    if ((firstX && !borderClear(oriented + Point(-1, 0))) ||
        (firstY && !borderClear(oriented + Point(0, -1))) ||
        (firstX && firstY && !borderClear(oriented + Point(-1, -1)))) return false;
    if (outer) return borderClear(oriented);

    const auto tile = Rotate(oriented, inverse);
    const bool clear = AllTS1TileObjects(arch, tile, 1, [&](VMEntity* part) {
        if (part->Object->OBJ->MasterID == 0 || AllowsSlope(part)) return true;
        const auto* group = part->MultitileGroup;
        if (!group) return false;
        for (const auto* member : group->Objects) {
            const auto position = member->Position();
            if (position == LotTilePos::OUT_OF_WORLD) continue;
            if (!bounds.Contains(position.TileX(), position.TileY())) {
                splitPart = Point(position.TileX(), position.TileY());
                return false;
            }
        }
        cost += 5;
        return true;
    });
    if (!clear && !splitPart) obstruction = tile;
    return clear;
}

std::optional<Point> OutsideTerrainTile(VMArchitecture& arch, Point vertex) {
    for (int dy = -1; dy <= 0; ++dy) for (int dx = -1; dx <= 0; ++dx) {
        const auto tile = vertex + Point(dx, dy);
        if (arch.OutsideClip(int16_t(tile.X), int16_t(tile.Y), 1)) return tile;
    }
    return std::nullopt;
}

using TerrainHeights = std::map<std::pair<int, int>, int16_t>;

std::optional<Point> PropagateDesktopLevel(VMArchitecture& arch, const st::Rectangle& selection,
                                           int rotation, TerrainHeights& heights) {
    using namespace OriginalRoomCutDetail;
    enum class Visit : uint8_t { Unseen, Pending, Processed };
    const auto& initial = arch.Terrain->Heights;
    const auto offset = [&](Point point) { return size_t(point.Y) * arch.Width + point.X; };
    const auto heightAt = [&](Point point) {
        const auto found = heights.find({point.X, point.Y});
        return found == heights.end() ? initial[offset(point)] : found->second;
    };
    const int inverse = (4 - rotation) & 3;
    const auto canonical = [&](Point point) { return Rotate(point, inverse, SourceStride); };
    const auto bounds = LevelCameraBounds(selection, rotation);
    const int x0 = bounds.Left(), x1 = bounds.Right();
    const int y0 = bounds.Top(), y1 = bounds.Bottom();

    std::vector<Visit> status(initial.size(), Visit::Unseen);
    std::vector<Point> pending;
    for (int x = x0; x <= x1; ++x) for (int y = y0; y <= y1; ++y) {
        const Point here{x, y};
        auto& visit = status[offset(canonical(here))];
        if (x == x0 || x == x1 || y == y0 || y == y1) {
            pending.push_back(here);
            visit = Visit::Pending;
        } else {
            visit = Visit::Processed;
        }
    }

    // Work in camera order. A queued vertex can still resolve an edge when its
    // turn comes, but an incompatible edge to a processed vertex aborts the edit.
    const Point neighbors[]{{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
    for (size_t next = 0; next < pending.size(); ++next) {
        const auto here = pending[next];
        const auto world = canonical(here);
        status[offset(world)] = Visit::Processed;
        const int current = heightAt(world);
        for (const auto step : neighbors) {
            const auto neighbor = here + step;
            const auto tile = canonical(neighbor);
            if (!arch.TerrainLimit.Contains(tile.X, tile.Y)) continue;
            auto& visit = status[offset(tile)];
            constexpr int maxSlope = 5 * 10;
            const int other = heightAt(tile);
            if (std::abs(current - other) <= maxSlope || visit == Visit::Pending) continue;
            if (visit == Visit::Processed || OutsideTerrainTile(arch, tile) ||
                LevelObstructingTile(arch, neighbor, inverse, true)) return tile;

            heights[{tile.X, tile.Y}] = int16_t(std::clamp(other, current - maxSlope, current + maxSlope));
            pending.push_back(neighbor);
            visit = Visit::Pending;
        }
    }
    return std::nullopt;
}

} // namespace

int32_t VMArchitectureTools::RaiseTerrain(VMArchitecture* target, st::Rectangle pos, int16_t height, Model::VMTerrainSlope slope, bool quoteOnly) {
    //does a sort of flood fill from the start point to ensure the raise is valid
    // TS1(sims): the shipped lots have up to 20 altitude units between neighbouring vertices (FreeSO: 5)
    const bool smoothMode = slope == Model::VMTerrainSlope::PortableSmooth;
    const bool desktopLevel = slope == Model::VMTerrainSlope::DesktopLevel;
    if (desktopLevel) target->LastDesktopLevelBlocker.reset();
    const int rotation = desktopLevel && target->Context->World
        ? int(target->Context->World->State.Rotation()) : 0;
    int cost = 0;
    auto& tl = target->TerrainLimit;
    if (pos.X < tl.X || pos.Y < tl.Y || pos.X + pos.Width >= tl.Right() || pos.Y + pos.Height >= tl.Bottom()) return 0;
    TerrainHeights considered;
    std::stack<Point> stack;
    auto& tr = *target->Terrain;
    using namespace OriginalRoomCutDetail;
    const auto scan = desktopLevel ? LevelCameraBounds(pos, rotation) : pos;
    const int inverse = (4 - rotation) & 3;
    for (int x = 0; x <= scan.Width; ++x) for (int y = 0; y <= scan.Height; ++y) {
        const Point oriented(scan.X + x, scan.Y + y);
        const auto p = Rotate(oriented, inverse, SourceStride);
        if (!desktopLevel) stack.push(p);
        considered[{p.X, p.Y}] = height;
        auto ht0 = tr.Heights[(size_t)(p.Y * tr.Width + p.X)];
        if (ht0 == height) continue;
        const auto outside = OutsideTerrainTile(*target, p);
        const bool canEdit = !outside;
        const bool interior = x > 0 && x < pos.Width && y > 0 && y < pos.Height;
        std::optional<Point> splitPart;
        auto obstruction = desktopLevel ? LevelObstructingTile(*target, oriented, inverse, false) : std::nullopt;
        const bool clear = desktopLevel ?
            (!obstruction && LevelObjectCost(*target, oriented, scan, pos, inverse, cost, obstruction, splitPart)) :
            (interior || target->Context->SlopeVertexCheck(p.X, p.Y));
        if (getenv("ST_DEBUG_TERRAIN"))
            printf("[terrain] vertex %d,%d h %d -> %d editable %d clear %d\n", p.X, p.Y, ht0, height, int(canEdit), int(clear));
        if (!canEdit || !clear) {
            if (desktopLevel) target->LastDesktopLevelBlocker = VMArchitecture::DesktopLevelBlocker{
                splitPart.value_or(obstruction.value_or(outside.value_or(p))), false
            };
            target->LastFailReason = desktopLevel ? int(splitPart ? Model::VMDesktopLevelError::SplitObject :
                Model::VMDesktopLevelError::Obstructed) : (canEdit ? 1 : 2);
            return 0;
        }
    }
    if (desktopLevel) {
        if (auto blocker = PropagateDesktopLevel(*target, pos, rotation, considered)) {
            target->LastDesktopLevelBlocker = VMArchitecture::DesktopLevelBlocker{*blocker, true};
            target->LastFailReason = int(Model::VMDesktopLevelError::Obstructed);
            return 0;
        }
    }
    while (!stack.empty()) {
        auto p = stack.top(); stack.pop();
        auto myHeight = considered[{p.X, p.Y}];
        Point adj[4] = { Point(p.X - 1, p.Y), Point(p.X + 1, p.Y), Point(p.X, p.Y - 1), Point(p.X, p.Y + 1) };
        for (auto& a : adj) {
            if (a.X < 0 || a.Y < 0 || a.X >= tr.Width || a.Y >= tr.Height) { target->LastFailReason = 3; return 0; }
            int16_t ht;
            auto it = considered.find({a.X, a.Y});
            ht = (it != considered.end()) ? it->second : tr.Heights[(size_t)(a.Y * tr.Width + a.X)];
            int diff = myHeight - ht;
            int first = height - ht;
            if (!(a.X >= tl.X && a.Y >= tl.Y && a.X < tl.Right() && a.Y < tl.Bottom())) {
                if (std::abs(diff) > 100 * 10) { target->LastFailReason = 2; return 0; }
                continue;
            }
            if (diff * first <= 0) continue;
            const int constrain = smoothMode
                ? std::clamp(int(std::round(DistanceToRect(a, pos))), 1, 5) * 10 : 20 * 10;
            int16_t oht = ht;
            if (diff > constrain) ht = (int16_t)(myHeight - constrain);
            else if (diff < -constrain) ht = (int16_t)(myHeight + constrain);
            else continue;
            if (ht != oht) {
                const bool editable = !OutsideTerrainTile(*target, a);
                if (!editable || !target->Context->SlopeVertexCheck(a.X, a.Y)) {
                    target->LastFailReason = editable ? 1 : 2;
                    return 0;
                }
            }
            considered[{a.X, a.Y}] = ht;
            stack.push(a);
        }
    }
    const bool classic = target->Context->VM->TS1;
    const int unitsPerSimoleon = classic ? 10 : 20;
    for (auto& change : considered) {
        int changedBy = std::abs(target->GetTerrainHeight((int16_t)change.first.first, (int16_t)change.first.second) - change.second);
        cost += (changedBy + unitsPerSimoleon - 1) / unitsPerSimoleon;
        if (quoteOnly) continue;
        target->SetTerrainHeight((int16_t)change.first.first, (int16_t)change.first.second, change.second);
        if (changedBy == 0) continue;
        if (classic) {
            // A moved vertex exposes dirt on each of its four adjacent tiles.
            for (int dy = -1; dy <= 0; ++dy) for (int dx = -1; dx <= 0; ++dx) {
                const int x = change.first.first + dx, y = change.first.second + dy;
                if (x >= 0 && y >= 0 && x < tr.Width && y < tr.Height)
                    target->SetTerrainGrass(int16_t(x), int16_t(y), 255);
            }
            continue;
        }
        // FreeSO: darken the lawn when moving a vertex.
        int gx = change.first.first - 1, gy = change.first.second - 1;
        if (gx >= 0 && gy >= 0)
            target->SetTerrainGrass((int16_t)gx, (int16_t)gy, (uint8_t)std::min(255, target->GetTerrainGrass((int16_t)gx, (int16_t)gy) + changedBy * 6));
    }
    return cost;
}

std::vector<bool> VMArchitectureTools::GenerateRoomCut(VMArchitecture* target, int8_t floor, FSO::LotView::WorldRotation dir, const std::unordered_set<uint32_t>& cutRooms) {
    std::vector<bool> result((size_t)(target->Width * target->Height), false);
    int offset = 0;
    auto& roommap = target->Rooms[floor - 1].Map;
    auto cutDir = CutCheckDir[(int)dir];
    auto& walls = target->Walls[floor - 1];

    auto width = target->Width;

    for (int y1 = 0; y1 < target->Height; y1++) {
        for (int x1 = 0; x1 < target->Width; x1++) {
            if (walls[offset].Segments == 0
                && (offset + width < (int)walls.size() && walls[offset + width].Segments == 0)
                && (offset + 1 < (int)walls.size() && walls[offset + 1].Segments == 0)
                && (offset - width > 0 && walls[offset - width].Segments == 0)
                && (offset - 1 > 0 && walls[offset - 1].Segments == 0)
                ) {
                offset++;
                continue; //ignore empty tiles as an optimisation
            }
            bool cut = false;

            for (int i = 0; i < 3; i++) {
                auto x = x1 + ((i == 1) ? cutDir[0] : 0);
                auto y = y1 + ((i == 2) ? cutDir[1] : 0);
                for (int j = 0; j < ((i > 0) ? 4 : 5); j++) {
                    if (x < 0 || x >= target->Width || y < 0 || y >= target->Height) break;
                    if (cutRooms.count(roommap[y * target->Width + x] & 65535)) {
                        cut = true;
                        break;
                    }
                    x += cutDir[0];
                    y += cutDir[1];
                }
                if (cut) break;
            }
            result[offset++] = cut;
        }
    }
    return result;
}

bool VMArchitectureTools::ApplyCutRectangle(VMArchitecture* target, int8_t floor, std::vector<bool>& cuts, const st::Rectangle& rect) {
    auto& walls = target->Walls[floor - 1];
    auto width = target->Width;
    bool change = false;
    for (int x = rect.Left(); x < rect.Right(); x++) {
        for (int y = rect.Top(); y < rect.Bottom(); y++) {
            if (x < 0 || x >= target->Width || y < 0 || y >= target->Height) continue;
            auto offset = (y * target->Width + x);
            if (walls[offset].Segments == 0
                && (offset + width < (int)walls.size() && walls[offset + width].Segments == 0)
                && (offset + 1 < (int)walls.size() && walls[offset + 1].Segments == 0)
                && (offset - width > 0 && walls[offset - width].Segments == 0)
                && (offset - 1 > 0 && walls[offset - 1].Segments == 0)
                ) continue;

            if (!cuts[offset]) {
                cuts[offset] = true;
                change = true;
            }
        }
    }
    return change;
}

// ---- PatternReplaceCount

void PatternReplaceCount::Add(uint16_t id) {
    int value = (FloorMode) ? GetFloorPrice(id) : GetPatternPrice(id);
    Cost += value;
    Total++;
    if (!FloorMode) WallpaperRefund += int32_t(int64_t(value) * 4 / 5);
    // Split flooring can be erased, but only whole floor tiles have a
    // sell-back value in TS1. Water keeps its separate valuation.
    if (FloorMode && id >= 65534) WaterCost += value;
}

void PatternReplaceCount::DAdd(uint16_t id) {
    int value = (FloorMode) ? GetFloorPrice(id) : GetPatternPrice(id);
    Cost += value * 2;
    Total += 2;
    if (FloorMode) {
        if (id < 65534) DryFloorRefund += int32_t(int64_t(value) * 4 / 5);
        else WaterCost += value * 2;
    }
}

int32_t PatternReplaceCount::GetPatternPrice(uint16_t id) {
    auto& e = FSO::Content::Content::Get()->WorldWalls->Entries;
    auto it = e.find(id);
    return (it == e.end()) ? 0 : it->second.Price;
}

int32_t PatternReplaceCount::GetFloorPrice(uint16_t id) {
    auto& e = FSO::Content::Content::Get()->WorldFloors->Entries;
    auto it = e.find(id);
    return (it == e.end()) ? 0 : it->second.Price;
}
}}}
