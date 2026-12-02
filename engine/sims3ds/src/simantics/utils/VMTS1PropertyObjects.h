/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "simantics/VM.h"
#include "simantics/VMArchitecture.h"
#include "simantics/VMContext.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMMultitileGroup.h"

#include <cstdint>
#include <optional>
#include <unordered_set>
#include <utility>

namespace FSO { namespace SimAntics { namespace Utils {

// Original property appraisal partitions resale value into ordinary objects
// and architecture objects. Geometry and the final purchase quote are separate.
inline std::optional<std::pair<int32_t, int32_t>> AppraiseTS1PropertyObjects(VM& vm) {
    using Files::Formats::IFF::Chunks::OBJDType;
    using Model::VMStackObjectVariable;

    auto* architecture = vm.Context ? vm.Context->Architecture() : nullptr;
    if (!vm.TS1 || !architecture || architecture->Width < 1 || architecture->Width > 64 ||
        architecture->Width != architecture->Height) return std::nullopt;

    // Start from the same live instances written to ObjM. A bad identity cannot
    // silently reduce either bucket in a published save.
    std::unordered_set<VMEntity*> live;
    live.reserve(vm.Entities.size());
    for (auto* entity : vm.Entities) {
        if (!entity || entity->Dead || entity->GhostImage || !entity->Object || !entity->Object->OBJ) continue;
        if (entity->ObjectID <= 0 || vm.GetObjectById(entity->ObjectID) != entity ||
            !live.insert(entity).second) return std::nullopt;
    }

    std::unordered_set<VMEntity*> counted;
    counted.reserve(live.size());
    int32_t ordinaryValue = 0;
    int32_t architectureValue = 0;
    for (auto* entity : vm.Entities) {
        if (!live.count(entity) || counted.count(entity)) continue;
        auto* leader = entity;
        auto* definition = entity->Object->OBJ;
        bool needsRepair = false;
        if (definition->IsMultiTile()) {
            auto* group = entity->MultitileGroup;
            if (!group || group->Objects.empty() || group->Objects.size() != group->Offsets.size())
                return std::nullopt;
            for (auto* member : group->Objects) {
                if (!live.count(member) || member->MultitileGroup != group ||
                    !member->Object->OBJ->IsMultiTile() || !counted.insert(member).second)
                    return std::nullopt;
                needsRepair |= member->GetValue(VMStackObjectVariable::RepairState) != 0;
            }
            if (!counted.count(entity)) return std::nullopt;
            leader = group->BaseObject(); // The same leader used for the saved parent ID.
            definition = leader->Object->OBJ;
        } else {
            // A non-multitile definition is a separate saved record, even if
            // native positioning has combined adjacent copies temporarily.
            counted.insert(entity);
            needsRepair = entity->GetValue(VMStackObjectVariable::RepairState) != 0;
        }

        const auto type = definition->ObjectType;
        if (type == OBJDType::SimType) continue;
        const auto* effective = definition;
        if (definition->IsMultiTile() && definition->SubIndex != -1) {
            effective = leader->MasterDefinition;
            if (!effective || effective->MasterID != definition->MasterID || effective->SubIndex != -1)
                return std::nullopt;
        }

        const auto position = leader->Position();
        // The original compares the narrowed tile bytes against interior lot
        // bounds. For these dimensions the unsigned interval is equivalent.
        const auto tileX = uint8_t(position.TileX());
        const auto tileY = uint8_t(position.TileY());
        const auto edge = architecture->Width - 1;
        const bool inside = tileX > 0 && tileY > 0 && tileX < edge && tileY < edge;
        const auto movement = uint16_t(leader->GetValue(VMStackObjectVariable::MovementFlags));
        const bool stays = (movement & uint16_t(VMMovementFlags::StaysAfterEvict)) != 0;
        const auto build = effective->BuildModeType;
        const bool ordinary = inside && !stays && (type == OBJDType::Person || build == 0);
        if (!ordinary && (build == 0 || build == 4)) continue;

        // Positive unique int16_t live IDs bound both sums below INT32_MAX.
        // The original halves a signed value toward zero for a damaged group.
        const int32_t value = leader->GetValue(VMStackObjectVariable::CurrentValue);
        auto& total = ordinary ? ordinaryValue : architectureValue;
        total += needsRepair ? value / 2 : value;
    }
    return std::pair{ordinaryValue, architectureValue};
}

}}}
