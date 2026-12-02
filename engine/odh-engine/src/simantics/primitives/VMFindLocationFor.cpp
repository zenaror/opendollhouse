/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// Translated from FreeSims SimsVille/SimsAntics/primitives/VMFindLocationFor.cs
#include "simantics/primitives/VMFindLocationFor.h"
#include <cmath>
#include <cstring>
#include <algorithm>
#include "core/io.h"
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMSimanticsException.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/utils/VMTS1ObjectGroups.h"
#include "simantics/model/VMPlacementError.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "world/World.h"
#include <optional>

namespace FSO { namespace SimAntics { namespace Primitives {

using namespace FSO::SimAntics::Engine;
using FSO::LotView::Model::LotTilePos;
using DirectionT = FSO::LotView::Model::Direction;
using FSO::SimAntics::Model::VMPlacementError;

// TS1(sims): FreeSO's table. FreeSims' started at (16,0), two notches off, so 'along object vector' (mode 3)
// stepped *across* the object's facing: a car pool created next to the school bus parked in the lane beside it, on the
// bus door's routing slot, and children could not board (route result 8, blocker 'Car - Junky').
const std::array<LotTilePos, 8> VMFindLocationFor::DirectionVectors = {{
    LotTilePos(0, 16, 0),
    LotTilePos(-16, 16, 0),
    LotTilePos(-16, 0, 0),
    LotTilePos(-16, -16, 0),
    LotTilePos(0, -16, 0),
    LotTilePos(16, -16, 0),
    LotTilePos(16, 0, 0),
    LotTilePos(16, 16, 0),
}};

// C# dereferencing null throws NullReferenceException, which the thread catches; mirror that instead of crashing.
static VMEntity* NotNull(VMEntity* e, VMStackFrame* context)
{
    if (e == nullptr) throw VMSimanticsException("Object reference not set to an instance of an object.", context);
    return e;
}

static bool FindLocationForPass(VMEntity* obj, LotTilePos origin, VMContext* context,
                                bool sameRoomOnly, bool restoreFailedPlacement,
                                bool editableOnly = false, bool allowIntersection = true);

static bool TS1PlacementTileOccupied(const VMContext& context, const LotTilePos& pos)
{
    const auto level = size_t(pos.Level - 1);
    const auto& heads = context.SpatialTileHeads;
    if (level >= heads.size()) return false;
    const auto index = size_t(pos.TileY()) * context.Architecture()->Width + pos.TileX();
    return index < heads[level].size() && heads[level][index] != 0;
}

static bool FindTS1LocationAlongAxis(VMEntity* obj, VMEntity* reference, VMContext* context,
                                    int heading, const VMFindLocationForOperand& operand)
{
    auto& arch = *context->Architecture();
    const auto anchor = reference->Position();
    if (arch.Width < 3 || arch.Height < 3 || anchor.Level < 1 || anchor.Level > arch.Stories)
        return false;

    const int x = std::clamp<int32_t>(anchor.TileX(), 1, arch.Width - 2);
    const int y = std::clamp<int32_t>(anchor.TileY(), 1, arch.Height - 2);
    const auto room = context->GetRoomAt(LotTilePos::FromBigTile(x, y, anchor.Level));
    const auto facing = obj->Direction();
    auto tryTile = [&](int tileX, int tileY) {
        if (tileX < 1 || tileX >= arch.Width - 1 || tileY < 1 || tileY >= arch.Height - 1) return false;
        const auto pos = LotTilePos::FromBigTile(tileX, tileY, anchor.Level);
        const auto index = size_t(tileX + tileY * arch.Width);
        if (!operand.AllowIntersection() && TS1PlacementTileOccupied(*context, pos)) return false;
        if (context->GetRoomAt(pos) != room) return false;
        if ((arch.GetWall(tileX, tileY, anchor.Level).Segments &
             FSO::LotView::Model::WallSegments::AnyDiag) > 0) return false;
        if (pos.Level == 1 && index < arch.TS1PoolTiles.size() && arch.TS1PoolTiles[index]) return false;
        if (operand.UserEditableTilesOnly() && context->IsUserOutOfBounds(pos)) return false;
        return obj->SetPosition(pos, facing, context).Status == VMPlacementError::Success;
    };

    // DVD 00434c8e: test the center, then alternate positive and negative
    // tile offsets on the selected axis. The placed object keeps its facing.
    if (tryTile(x, y)) return true;
    if (heading & 1) return false; // a diagonal heading does not advance
    const bool alongX = (heading & 2) != 0;
    const int limit = alongX ? std::max<int32_t>(x - 1, arch.Width - 2 - x)
                             : std::max<int32_t>(y - 1, arch.Height - 2 - y);
    for (int distance = 1; distance <= limit; ++distance) {
        const int dx = alongX ? distance : 0;
        const int dy = alongX ? 0 : distance;
        if (tryTile(x + dx, y + dy) || tryTile(x - dx, y - dy)) return true;
    }
    return false;
}

static std::optional<LotTilePos> TS1RandomLocationCenter(VMContext& context, LotTilePos origin) {
    const auto& arch = *context.Architecture();
    if (origin.Level < 1 || origin.Level > arch.Stories) return std::nullopt;
    const auto rotation = context.World ? int(context.World->State.Rotation()) : 0;
    // The classic camera rotates a smaller lot inside a fixed 64-tile square.
    constexpr int worldSide = 64;
    constexpr int extent = worldSide * 16 - 1;
    const bool unplaced = origin == LotTilePos::OUT_OF_WORLD;
    int x = unplaced ? -16 : origin.x;
    int y = unplaced ? -16 : origin.y;
    if (x == 1 && y == 1) {
        // The sentinel selects a point across the original square grid.
        x = int(context.NextRandom(arch.Width));
        y = int(context.NextRandom(arch.Height));
    } else {
        const int width = rotation & 1 ? arch.Height : arch.Width;
        const int height = rotation & 1 ? arch.Width : arch.Height;
        const int left = (rotation == 1 || rotation == 2) ? worldSide - width : 0;
        const int top = rotation >= 2 ? worldSide - height : 0;
        const int minX = (left + 1) * 16, maxX = (left + width - 1) * 16;
        const int minY = (top + 1) * 16, maxY = (top + height - 1) * 16;
        // DVD 434a3c/434a41 accumulate the offsets until the center is in bounds.
        // 434a64 reenters the draw without reloading the original position.
        constexpr int coordinateMask = (256 * 16) - 1;
        bool admitted = false;
        for (int attempt = 0; attempt < 65536; ++attempt) {
            x = (x + (int(context.NextRandom(10)) - 5) * 16 + 8) & coordinateMask;
            y = (y + (int(context.NextRandom(10)) - 5) * 16 + 8) & coordinateMask;
            if (x >= minX && x < maxX && y >= minY && y < maxY) {
                admitted = true;
                break;
            }
        }
        if (!admitted) return std::nullopt;
    }

    // 00434a85 uses the display quarter even though the resulting search
    // walks the ordinary lot axes.
    for (int turn = 0; turn < rotation; ++turn) {
        const int previousX = x;
        x = y;
        y = extent - previousX;
    }
    return LotTilePos(int16_t(x), int16_t(y), origin.Level);
}

VMPrimitiveExitCode VMFindLocationFor::Execute(VMStackFrame* context, VMPrimitiveOperand* args)
{
    auto operand = static_cast<VMFindLocationForOperand*>(args);
    auto refObj = (operand->UseLocalAsRef()) ? context->VM()->GetObjectById((int16_t)context->Locals.at(operand->Local)) : context->Caller;

    // FIX(sims) QA4: the object to place was deleted under the running tree (global 'do the drop' keeps the held
    // object's id in a local across a walk; FoodHD 'drop food' after another Sim took the meal): no location (false),
    // as for any object that cannot be placed, instead of resetting the Sim (QA3 Hick lot, QA4 Downtown janitor).
    if (context->StackObject == nullptr && context->VM()->TS1) return VMPrimitiveExitCode::GOTO_FALSE;
    auto obj = NotNull(context->StackObject, context);

    switch (operand->Mode)
    {
        case 0: {
            auto reference = NotNull(refObj, context);
            auto placementContext = context->VM()->Context;
            if (context->VM()->TS1 && placementContext->Architecture() != nullptr) {
                // The original default search tries the reference room first,
                // then repeats without the room restriction if that fails.
                const bool editableOnly = operand->UserEditableTilesOnly();
                const bool allowIntersection = operand->AllowIntersection();
                const bool placed = FindLocationForPass(obj, reference->Position(), placementContext, true, true,
                                                        editableOnly, allowIntersection)
                    || FindLocationForPass(obj, reference->Position(), placementContext, false, true,
                                           editableOnly, allowIntersection);
                return placed ? VMPrimitiveExitCode::GOTO_TRUE : VMPrimitiveExitCode::GOTO_FALSE;
            }
            return FindLocationFor(obj, reference, placementContext)
                ? VMPrimitiveExitCode::GOTO_TRUE : VMPrimitiveExitCode::GOTO_FALSE;
        }
        case 1: {
            auto* vm = context->VM();
            if (vm->TS1 && FSO::SimAntics::Utils::DetachTS1DynamicMultitile(*obj, vm->Context)) {
                // The dynamic object's unplace call invokes Pickup after
                // separation, with only the selected instance remaining.
                obj->ExecuteEntryPoint(10, vm->Context, true);
                obj->UnplaceTS1(vm->Context);
            } else {
                obj->SetPosition(LotTilePos::OUT_OF_WORLD, DirectionT::NORTH, vm->Context);
            }
            return VMPrimitiveExitCode::GOTO_TRUE;
        }
        case 2: {
            //"smoke cloud" - halfway between callee and caller (is "caller" actually reference object?)
            auto smokePos = context->Callee->Position();
            smokePos = smokePos + context->Caller->Position();
            smokePos = smokePos / 2;
            smokePos = smokePos - LotTilePos(8, 8, 0); //smoke is 2x2... offset to center it.
            return (obj->SetPosition(smokePos, DirectionT::NORTH, context->VM()->Context).Status == VMPlacementError::Success) ?
                VMPrimitiveExitCode::GOTO_TRUE : VMPrimitiveExitCode::GOTO_FALSE;
        }
        case 3:
        case 4: {
            //along object vector
            // C#: (int)Math.Round(Math.Log((double)refObj.Direction, 2)) — Math.Round is round-half-even, like nearbyint.
            auto reference = NotNull(refObj, context);
            auto intDir = (int32_t)std::nearbyint(std::log((double)(int32_t)reference->Direction()) / std::log(2.0));
            if (operand->Mode == 4) intDir = (intDir + 2) % 8; //lateral to object vector
            auto placementContext = context->VM()->Context;
            if (context->VM()->TS1 && placementContext->Architecture() != nullptr)
                return FindTS1LocationAlongAxis(obj, reference, placementContext, intDir, *operand)
                    ? VMPrimitiveExitCode::GOTO_TRUE : VMPrimitiveExitCode::GOTO_FALSE;
            if (FindLocationVector(obj, reference, placementContext, intDir)) return VMPrimitiveExitCode::GOTO_TRUE;
            else return VMPrimitiveExitCode::GOTO_FALSE;
        }
        case 5: {
            auto ctx = context->VM()->Context;
            auto arch = ctx->Architecture();
            if (!arch || arch->Width < 3 || arch->Height < 3) return VMPrimitiveExitCode::GOTO_FALSE;
            if (context->VM()->TS1) {
                const auto origin = operand->UseLocalAsRef()
                    ? NotNull(refObj, context)->Position() : LotTilePos(16, 16, 1);
                for (const bool sameRoom : {true, false}) {
                    const auto center = TS1RandomLocationCenter(*ctx, origin);
                    if (!center) return VMPrimitiveExitCode::GOTO_FALSE;
                    if (FindLocationForPass(obj, *center, ctx, sameRoom, true,
                                            operand->UserEditableTilesOnly(), operand->AllowIntersection()))
                        return VMPrimitiveExitCode::GOTO_TRUE;
                }
                return VMPrimitiveExitCode::GOTO_FALSE;
            }
            // Keep the existing non-TS1 search on random tiles.
            const auto ref = NotNull(refObj, context);
            for (int i = 0; i < 100; i++) {
                auto loc = LotTilePos::FromBigTile((int16_t)(ctx->NextRandom((uint64_t)arch->Width - 2) + 1),
                    (int16_t)(ctx->NextRandom((uint64_t)arch->Height - 2) + 1), ref->Position().Level);
                if (obj->SetPosition(loc, DirectionT::NORTH, ctx).Status == VMPlacementError::Success) return VMPrimitiveExitCode::GOTO_TRUE;
            }
            return VMPrimitiveExitCode::GOTO_FALSE;
        }
    }

    return VMPrimitiveExitCode::GOTO_FALSE;
}

bool VMFindLocationFor::FindLocationVector(VMEntity* obj, VMEntity* refObj, VMContext* context, int32_t dir)
{
    LotTilePos step = DirectionVectors.at(dir); // C# array index throws when out of range
    for (int32_t i = 0; i < 32; i++)
    {
        if (obj->SetPosition(LotTilePos(refObj->Position()) + step * (i / 2),
            (DirectionT)(1 << (dir)), context).Status == VMPlacementError::Success)
            return true;
        if (i % 2 != 0)
        {
            if (obj->SetPosition(LotTilePos(refObj->Position()) - step * (i / 2),
                (DirectionT)(1 << (dir)), context).Status == VMPlacementError::Success)
                return true;
        }
    }
    return false;
}

static bool FindLocationForPass(VMEntity* obj, LotTilePos origin, VMContext* context,
                                bool sameRoomOnly, bool restoreFailedPlacement, bool editableOnly, bool allowIntersection)
{
    const auto* arch = context->Architecture();
    if (restoreFailedPlacement) {
        if (arch->Width < 3 || arch->Height < 3) return false;
        const auto x = std::clamp<int32_t>(origin.TileX(), 1, arch->Width - 2);
        const auto y = std::clamp<int32_t>(origin.TileY(), 1, arch->Height - 2);
        origin = LotTilePos::FromBigTile(int16_t(x), int16_t(y), origin.Level);
    }
    // Legacy callers never query rooms, including before architecture is loaded.
    const uint16_t referenceRoom = sameRoomOnly ? context->GetRoomAt(origin) : 0;
    auto evaluate = [&](const LotTilePos& position, DirectionT direction) {
        // Both room passes keep the occupancy and editable-tile restrictions.
        if (!allowIntersection && TS1PlacementTileOccupied(*context, position)) return false;
        if (editableOnly && (context->IsOutOfBounds(position) || context->IsUserOutOfBounds(position))) return false;
        if (sameRoomOnly && context->GetRoomAt(position) != referenceRoom) return false;
        // Failed search candidates must not run placement callbacks. Reuse the
        // existing group rollback; an admitted candidate still notifies normally.
        const auto result = restoreFailedPlacement
            ? obj->MultitileGroup->ChangePositionForUser(position, direction, context, [] {})
            : obj->SetPosition(position, direction, context);
        return result.Status == VMPlacementError::Success;
    };
    if (restoreFailedPlacement) {
        const auto direction = obj->Direction();
        int x = 0, y = 0;
        // DVD 00434c56: centered tiles and fixed facing. The first step
        // changes the X coordinate, beginning on the west side.
        for (int step = 0, outside = 0; step < 4096 && outside < arch->Width * 8; ++step) {
            const int tileX = origin.TileX() + x, tileY = origin.TileY() + y;
            const bool interior = tileX > 0 && tileY > 0 && tileX < arch->Width - 1 && tileY < arch->Height - 1;
            outside = interior ? 0 : outside + 1;
            if (interior && evaluate(LotTilePos::FromBigTile(int16_t(tileX), int16_t(tileY), origin.Level), direction))
                return true;
            if (y <= -x && y <= x) --x;
            else if (y >= -x && y > x) ++x;
            else if (y > -x) --y;
            else ++y;
        }
        return false;
    }

    for (int32_t i = 0; i < 10; i++)
    {
        if (i == 0)
        {
            for (int32_t j = 0; j < 4; j++)
            {
                if (evaluate(origin, (DirectionT)(1 << (j * 2))))
                    return true;
            }
        }
        else
        {
            const auto bPos = origin;
            for (int32_t x = -i; x <= i; x++)
            {
                for (int32_t j = 0; j < 8; j++)
                {
                    if (evaluate(LotTilePos::FromBigTile((int16_t)(bPos.TileX() + x), (int16_t)(bPos.TileY() + ((j % 2) * 2 - 1) * i), bPos.Level),
                        (DirectionT)(1 << ((j / 2) * 2))))
                        return true;
                }
            }

            for (int32_t y = 1 - i; y < i; y++)
            {
                for (int32_t j = 0; j < 8; j++)
                {
                    if (evaluate(LotTilePos::FromBigTile((int16_t)(bPos.TileX() + ((j % 2) * 2 - 1) * i), (int16_t)(bPos.TileY() + y), bPos.Level),
                        (DirectionT)(1 << ((j / 2) * 2))))
                        return true;
                }
            }
        }
    }
    return false;
}

bool VMFindLocationFor::FindLocationFor(VMEntity* obj, VMEntity* refObj, VMContext* context)
{
    return FindLocationForPass(obj, refObj->Position(), context, false, false);
}

// region VMPrimitiveOperand Members
void VMFindLocationForOperand::Read(const uint8_t* bytes)
{
    st::Reader io(bytes, VMPrimitiveOperand::OPERAND_SIZE, st::Endian::Little);
    Mode = io.ReadByte();
    Local = io.ReadByte();
    Flags = io.ReadByte();
}

void VMFindLocationForOperand::Write(uint8_t* bytes)
{
    st::Writer io(st::Endian::Little);
    io.WriteByte(Mode);
    io.WriteByte(Local);
    io.WriteByte(Flags);
    std::memcpy(bytes, io.ToArray().data(), std::min(io.ToArray().size(), VMPrimitiveOperand::OPERAND_SIZE));
}
// endregion

}}}
