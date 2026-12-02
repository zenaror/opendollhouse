/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.SimAntics.Primitives.VMSnap (primitives/VMSnap.cs)
#include "simantics/primitives/VMSnap.h"
#include <algorithm>
#include <cmath>
#include <vector>
#include "core/io.h"
#include "common/utils/DirectionUtils.h"
#include "simantics/engine/TS1SlotGeometry.h"
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMMemory.h"
#include "simantics/engine/VMSlotParser.h"
#include "simantics/engine/VMSimanticsException.h"
#include "simantics/engine/scopes/VMSlotScope.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMQueuedAction.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"

namespace FSO { namespace SimAntics { namespace Primitives {
using namespace FSO::SimAntics::Engine;
using FSO::SimAntics::Engine::Utils::VMMemory;
using FSO::SimAntics::Engine::Scopes::VMSlotScope;
using FSO::Files::Formats::IFF::Chunks::SLOTItem;
using FSO::Files::Formats::IFF::Chunks::SLOTFlags;
using FSO::LotView::Model::LotTilePos;
using FSO::Common::Utils::DirectionUtils;
using DirectionT = FSO::LotView::Model::Direction;

static bool IsMoveAsideAction(const std::shared_ptr<VMQueuedAction>& action) {
    return action && action->Callee && action->Callee->Object
        && action->Callee->Object->GUID == 0x000007C4 && action->InteractionNumber == 3;
}

static bool RequestMoveAside(VMStackFrame& frame, VMAvatar& blocker) {
    if (!blocker.Thread || &blocker == frame.Caller) return false;
    const bool ts1 = frame.VM()->TS1;
    const auto& queue = blocker.Thread->Queue;
    const size_t active = ts1 && blocker.Thread->ActiveQueueBlock > 0
        ? std::min(queue.size(), size_t(blocker.Thread->ActiveQueueBlock)) : 0;
    if (std::any_of(queue.begin() + active, queue.end(), IsMoveAsideAction)) return false;

    auto* context = frame.VM()->Context;
    auto* group = context->CreateObjectInstance(0x000007C4, blocker.Position(), DirectionT::NORTH, ts1);
    if (!group || group->Objects.empty()) return false;
    auto* destination = group->Objects.front();
    if (!ts1) {
        destination->PushUserInteraction(3, &blocker, context);
        return false;
    }

    auto* marker = dynamic_cast<VMGameObject*>(destination);
    if (!marker) {
        if (!context->VM->QueueTS1Removal(destination)) destination->Delete(true, context);
        return false;
    }
    marker->TS1MoveAsideSlot = std::make_unique<SLOTItem>(TS1SnapMoveAsideSlot());
    const auto request = frame.Thread->ActiveAction();
    return blocker.Thread->EnqueueTS1MoveAside(marker, request ? request->Priority : 0);
}

VMPrimitiveExitCode VMSnap::Execute(VMStackFrame* context, VMPrimitiveOperand* args)
{
    auto operand = static_cast<VMSnapOperand*>(args);
    auto avatar = context->Caller; //todo, can sometimes be an object?? see roaches object tile movement, snaps to its own routing slot
    auto obj = context->StackObject;
    auto* placementContext = context->VM()->Context;
    const bool ts1 = context->VM()->TS1;
    const auto canPlaceInSlot = [&](int32_t index) {
        if (!ts1 || avatar->GhostImage || obj->GhostImage) return true;
        if (index < 0 || index >= obj->TotalSlots()) return false;
        // DVD 455240 validates a contained Snap before 4552e8 commits
        // it. The hierarchy commit can chain an existing occupant.
        const auto request = placementContext->TS1PhysicalRequest(avatar, obj, index);
        const auto status = placementContext->TS1QueryContainedPlacement(avatar, request).Status;
        avatar->SetValue(Model::VMStackObjectVariable::PrimitiveResult,
            status == Model::VMPlacementError::LocationOutOfBounds ? 2 : 0);
        if (status != Model::VMPlacementError::Success)
            avatar->SetValue(Model::VMStackObjectVariable::PrimitiveResultID, 0);
        return status == Model::VMPlacementError::Success;
    };

    SLOTItem* slot = nullptr;
    SLOTItem inFrontSlot; // storage for the C# `new SLOTItem { ... }` below

    switch (operand->Mode)
    {
        case VMSnapSlotScope::StackVariable:
            slot = VMMemory::GetSlot(context, VMSlotScope::StackVariable, operand->Index);
            break;
        case VMSnapSlotScope::BeContained:
            if (context->StackObject == nullptr) throw VMSimanticsException("Object reference not set to an instance of an object.", context);
            return canPlaceInSlot(0) && obj->PlaceInSlot(avatar, 0, true, placementContext)
                ? VMPrimitiveExitCode::GOTO_TRUE : VMPrimitiveExitCode::GOTO_FALSE;
        case VMSnapSlotScope::InFront:
            inFrontSlot.Type = 3;
            inFrontSlot.Standing = 1;
            inFrontSlot.MinProximity = 16;
            inFrontSlot.Rsflags = SLOTFlags::NORTH;
            slot = &inFrontSlot;
            break;
        case VMSnapSlotScope::Literal:
            slot = VMMemory::GetSlot(context, VMSlotScope::Literal, operand->Index);
            break;
        case VMSnapSlotScope::Global:
            slot = VMMemory::GetSlot(context, VMSlotScope::Global, operand->Index);
            break;
    }

    if (operand->Mode != VMSnapSlotScope::BeContained)
    {
        // TS1(sims): FreeSO — no such slot: false (FreeSims threw; e.g. Hot Date 'Flies' snap past the slot table).
        if (slot == nullptr) return VMPrimitiveExitCode::GOTO_FALSE;
        if (slot->SnapTargetSlot >= 0 && !canPlaceInSlot(slot->SnapTargetSlot))
            return VMPrimitiveExitCode::GOTO_FALSE;
        VMSlotParser parser(slot);
        auto locations = parser.FindSnapLocations(obj, context->VM()->Context, avatar);
        if (slot->SnapTargetSlot > -1)
        {
            if (!obj->PlaceInSlot(avatar, slot->SnapTargetSlot, true, placementContext)) return VMPrimitiveExitCode::GOTO_FALSE;
            if (locations.size() > 0) avatar->RadianDirection(((slot->Rsflags & SLOTFlags::SnapToDirection) > 0) ? locations[0].RadianDirection : avatar->RadianDirection());
        }
        else
        {
            if (locations.size() > 0)
            {
                const bool translateSelf = context->VM()->TS1 && obj == avatar
                    && (slot->Rsflags & SLOTFlags::SnapToDirection) == 0
                    && avatar->MultitileGroup != nullptr && avatar->MultitileGroup->MultiTile
                    && avatar->MultitileGroup->CanTranslate();
                const auto& destination = locations[0].Position;
                const auto* architecture = placementContext->Architecture();
                // DVD 455118–455140 checks the Snap target's center tile
                // before ordinary placement, unless the slot ignores rooms.
                const bool outsideInterior = ts1 && architecture && (slot->Rsflags & SLOTFlags::IgnoreRooms) == 0
                    && (destination.TileX() < 1 || destination.TileX() >= architecture->Width - 1
                        || destination.TileY() < 1 || destination.TileY() >= architecture->Height - 1);
                const auto placement = outsideInterior ? VMPlacementResult(Model::VMPlacementError::LocationOutOfBounds)
                    : SetPosition(avatar, destination,
                    ((slot->Rsflags & SLOTFlags::SnapToDirection) > 0) ? locations[0].RadianDirection : avatar->RadianDirection(),
                    placementContext, translateSelf);
                if (ts1) avatar->SetValue(Model::VMStackObjectVariable::PrimitiveResult, 0);
                if (placement.Status != Model::VMPlacementError::Success)
                {
                    avatar->SetValue(Model::VMStackObjectVariable::PrimitiveResultID,
                        placement.Object ? placement.Object->ObjectID : 0);
                    if (placement.Status == Model::VMPlacementError::LocationOutOfBounds) {
                        avatar->SetValue(Model::VMStackObjectVariable::PrimitiveResult, 2);
                    } else if ((operand->Flags & 2) != 0 &&
                               (!ts1 || placement.Status == Model::VMPlacementError::CantIntersectOtherObjects)) {
                        auto* blocker = dynamic_cast<VMAvatar*>(placement.Object);
                        if (blocker && (!ts1 || dynamic_cast<VMAvatar*>(avatar)) && RequestMoveAside(*context, *blocker))
                            avatar->SetValue(Model::VMStackObjectVariable::PrimitiveResult, 1);
                    }
                    return VMPrimitiveExitCode::GOTO_FALSE;
                }
            }
            else
            {
                // FIX(sims) H1: FreeSO - "no valid goals" answers primitive result 2. CarGlobals 'drive away' ends when its
                // snap forward reports 2 (the car left the lot); without it parked cars honked at the lot edge for hours
                // (forever when they started at 22:00-23:59: 'hour > start hour + 1' never comes) and jammed the curb.
                if (parser.FailCode == Model::Routing::VMRouteFailCode::NoValidGoals)
                    avatar->SetValue(Model::VMStackObjectVariable::PrimitiveResult, 2);
                else if (ts1) avatar->SetValue(Model::VMStackObjectVariable::PrimitiveResult, 0);
                avatar->SetValue(Model::VMStackObjectVariable::PrimitiveResultID, (parser.Blocker == nullptr) ? (int16_t)0 : parser.Blocker->ObjectID);
                return VMPrimitiveExitCode::GOTO_FALSE;
            }
        }
    }
    return VMPrimitiveExitCode::GOTO_TRUE;
}

VMPlacementResult VMSnap::SetPosition(VMEntity* entity, const LotTilePos& pos, float radDir, VMContext* context, bool translate)
{
    auto posChange = translate ? entity->MultitileGroup->Translate(pos - entity->Position(), context)
        : entity->SetPosition(pos, (DirectionT)(1 << ((int32_t)std::nearbyint(DirectionUtils::PosMod(radDir, (double)((float)M_PI * 2)) / (M_PI / 4)) % 8)), context);
    if (posChange.Status == Model::VMPlacementError::Success && dynamic_cast<VMAvatar*>(entity))
        entity->RadianDirection(radDir);
    return posChange;
}

void VMSnapOperand::Read(const uint8_t* bytes)
{
    st::Reader io(bytes, 8, st::Endian::Little);
    Index = io.u16();
    Mode = (VMSnapSlotScope)io.u16();
    Flags = io.u8();
}

void VMSnapOperand::Write(uint8_t* bytes)
{
    st::Writer io(st::Endian::Little);
    io.WriteUInt16(Index);
    io.WriteUInt16((uint16_t)Mode);
    io.WriteByte(Flags);
    auto& buf = io.ToArray();
    std::copy(buf.begin(), buf.begin() + std::min<size_t>(buf.size(), OPERAND_SIZE), bytes);
}

}}}
