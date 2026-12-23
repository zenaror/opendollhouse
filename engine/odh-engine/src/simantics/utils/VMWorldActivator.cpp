#include "simantics/utils/VMLotDemolitionScope.h"
/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
#include <cstdlib>
#include <cstdio>
#include <cstring>
// VMWorldActivator (utils/VMWorldActivator.cs)
#include "simantics/utils/VMWorldActivator.h"
#include "simantics/utils/VMTS1ObjectNames.h"
#include "simantics/utils/VMTS1ObjectGroups.h"
#include "simantics/utils/VMTS1InteractionCheckpoint.h"
#include "simantics/utils/VMTS1HierarchyPersistence.h"
#include "files/formats/iff/chunks/ODHI.h"
#include "simantics/utils/VMTS1FamilyLoader.h"
#include "simantics/utils/VMTS1BehaviorVersion.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMSuitProvider.h"
#include "simantics/engine/VMTS1Neighbourhood.h"
#include "simantics/engine/VMTS1Travel.h"
#include "simantics/engine/VMTS1PersonDataState.h"
#include "content/TS1NeighbourProvider.h"
#include "content/TS1CharacterFiles.h"
#include "simantics/VM.h"
#include "simantics/primitives/VMTS1Budget.h"
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "simantics/VMClock.h"
#include "simantics/VMPlacementResult.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/model/VMStackObjectVariable.h"
#include "simantics/model/VMPersonDataVariable.h"
#include "simantics/model/VMMotive.h"
#include "world/components/ObjectComponent.h"
#include "world/components/AvatarComponent.h"
#include <cmath>
#include "simantics/engine/VMAmbientSound.h"
#include "content/ContentManager.h"
#include "odh/sha256.hpp"
#include <algorithm>
#include <array>
#include <set>
#include <stdexcept>

using namespace FSO::Files::Formats::IFF::Chunks;
using namespace FSO::LotView::Model;
using namespace FSO::SimAntics;
using namespace FSO::SimAntics::Model;
using FSO::Files::Formats::IFF::IffFile;
using FSO::LotView::Components::TerrainComponent;

static void RestoreClassicPlaceholder(OBJMInstance& instance, OBJD& placeholder) {
    auto& type = *instance.OBJT;
    type.GUID = placeholder.GUID;
    type.OBJDType = placeholder.ObjectType;
    type.Name = "*Placeholder";
    instance.OBJD = &placeholder;
    // The DVD retains the old assigned value, age and attribute extent. It
    // clears the former execution state and installs the inert placeholder main.
    auto& data = instance.ObjectData;
    const auto set = [&](VMStackObjectVariable field, int16_t value) { data.at(size_t(field)) = value; };
    set(VMStackObjectVariable::Flags, int16_t(VMEntityFlags::HasZeroExtent));
    set(VMStackObjectVariable::WallPlacementFlags, int16_t(WallPlacementFlags::DiagonalAllowed));
    set(VMStackObjectVariable::Weight, 0);
    set(VMStackObjectVariable::Hidden, 1);
    set(VMStackObjectVariable::FlagField2, int16_t(VMEntityFlags2::Burns));
    set(VMStackObjectVariable::PlacementFlags, int16_t(VMPlacementFlags::OnFloor | VMPlacementFlags::OnTerrain |
        VMPlacementFlags::OnWater | VMPlacementFlags::OnLockedTile | VMPlacementFlags::OnSlope | VMPlacementFlags::InAir));
    set(VMStackObjectVariable::ObjectVersion, 0);
    set(VMStackObjectVariable::Category, 0);
    set(VMStackObjectVariable::SimIndependent, 1);
    set(VMStackObjectVariable::ExclusivePlacementFlags, 0);
    OBJMStackFrame main;
    main.TreeID = 4096;
    main.NodeID = 3;
    main.CodeOwnerObjType = type.TypeID;
    main.Parameters.resize(4);
    instance.Stack.assign(1, std::move(main));
    instance.UnknownInt = 0;
}

bool VMWorldActivator::IsStockPublicEditorSource(int houseNumber, const std::vector<uint8_t>& bytes) {
    // The original Unleashed template is the only graph verified for this repair.
    static constexpr std::array<uint8_t, 32> stockHash{
        0x8b,0xb3,0x9d,0x8e,0x61,0x3b,0xf6,0xe3,0x90,0x2e,0x4a,0x40,0x5b,0xc2,0x64,0x20,
        0xd5,0xd1,0xf0,0x0b,0x01,0xe3,0xf0,0x30,0x1e,0x47,0x1e,0xc5,0x14,0x97,0xe8,0x00
    };
    return houseNumber == 56 && odh::sha256(bytes.data(), bytes.size()) == stockHash;
}

static bool PrepareStockPublicEditor(OBJM& objects, IffFile& house, VM& vm) {
    using namespace FSO::Content::TS1;
    using namespace FSO::SimAntics::Engine::Utils;
    constexpr int16_t stockHouse = 56;
    constexpr uint32_t stockObjm = 0x40f08f05;
    auto* hood = VMTS1Neighbourhood::Provider();
    if (!vm.TS1 || !objects.Decoded || objects.SourceSignature != stockObjm ||
        house.Filename != "House56.iff" || vm.GetGlobalValue(VMTS1Neighbourhood::GLOBAL_CURRENT_HOUSE) != stockHouse ||
        !hood || !hood->HasPrivateNeighbourhood() || !hood->Neighbors || !hood->GetZoning(stockHouse) ||
        hood->GetFamilyForHouse(stockHouse) || house.HasChunkType<ODHI>() || house.HasChunkType<GTAB>() ||
        house.HasChunkType<ODHN>() || FSO::SimAntics::Utils::VMLotDemolitionScope::Active(&vm)) return false;

    auto* content = FSO::Content::Content::Get();
    struct MissingRecord { int16_t ID; uint32_t GUID; OBJDType Type; int16_t Neighbour = 0; };
    static constexpr MissingRecord missing[] = {
        {12, 0xfe880ff9, OBJDType::SimType},
        {13, 0x5736e422, OBJDType::GiftToken}, {14, 0x14dce3d2, OBJDType::GiftToken},
        {15, 0xa90ee43d, OBJDType::GiftToken}, {16, 0x954de432, OBJDType::GiftToken},
        {59, 0x498fb6da, OBJDType::GiftToken}, {60, 0x492bfed7, OBJDType::GiftToken},
        {61, 0x4ac1ae4a, OBJDType::GiftToken}, {62, 0x4a6ed170, OBJDType::GiftToken},
        {209, 0x3556b034, OBJDType::Person, 112}, {57, 0xd4d7e40e, OBJDType::Person, 113},
        {35, 0xf74aedbc, OBJDType::Person, 114}, {292, 0x9637a61d, OBJDType::Person, 115},
        {82, 0xa08deec7, OBJDType::Person, 116}
    };
    const auto families = hood->ListFamilies();
    auto& definitions = *content->WorldObjects;
    constexpr size_t parent = size_t(VMStackObjectVariable::ParentId);
    constexpr size_t physicalContainer = size_t(VMStackObjectVariable::ContainerId);
    constexpr size_t useCount = size_t(VMStackObjectVariable::UseCount);
    std::map<int32_t, uint32_t> absentActors;
    std::map<int16_t, int> releasedUses;
    for (const auto& entry : missing) {
        const auto found = objects.ObjectData.find(entry.ID);
        if (found == objects.ObjectData.end() || !found->second.Instance || definitions.Entries.count(entry.GUID)) return false;
        const auto& mapped = found->second;
        const auto& inst = *mapped.Instance;
        if (!inst.OBJT || inst.OBJT->GUID != entry.GUID || inst.OBJT->OBJDType != entry.Type ||
            inst.HasMultitileData || inst.ObjectData.size() != OBJMInstance::ObjectDataCount ||
            inst.ObjectData[parent] || inst.ObjectData[physicalContainer] || inst.LinkedSlot.ObjectID ||
            std::any_of(inst.Slots.begin(), inst.Slots.end(), [](const auto& slot) { return slot.ObjectID != 0; }))
            return false;
        if (!entry.Neighbour) {
            if (inst.HasPersonData || inst.X != -16 || inst.Y != -16) return false;
            continue;
        }
        const auto& person = inst.PersonData.PersonData;
        int16_t currentNeighbour = 0;
        if (!inst.HasPersonData || person.size() <= size_t(VMPersonDataVariable::PersonType) ||
            person[size_t(VMPersonDataVariable::PersonType)] != 0 ||
            person[size_t(VMPersonDataVariable::NeighborId)] != entry.Neighbour ||
            inst.Level != 1 || mapped.ArryLevel != 1 || inst.X < 0 || inst.Y < 0 ||
            inst.X / 16 != mapped.ArryX || inst.Y / 16 != mapped.ArryY ||
            hood->GetNeighborIDForGUID(entry.GUID, currentNeighbour) ||
            std::any_of(families.begin(), families.end(), [guid = entry.GUID](const auto* family) {
                return std::find(family->FamilyGUIDs.begin(), family->FamilyGUIDs.end(), guid) != family->FamilyGUIDs.end();
            })) return false;
        absentActors.emplace(entry.ID, entry.GUID);
        for (const auto& use : inst.PersonData.ObjectUses)
            if (use.TargetID) ++releasedUses[use.TargetID];
    }

    for (const auto& [id, mapped] : objects.ObjectData) {
        const auto& inst = *mapped.Instance;
        if (absentActors.count(inst.ObjectData.at(parent)) ||
            absentActors.count(inst.ObjectData.at(physicalContainer)) || absentActors.count(inst.LinkedSlot.ObjectID) ||
            (inst.HasMultitileData && absentActors.count(inst.MultitileData.MultitileParentID)) ||
            std::any_of(inst.Slots.begin(), inst.Slots.end(), [&](const auto& slot) { return absentActors.count(slot.ObjectID); }))
            return false;
    }
    for (const auto& [id, count] : releasedUses) {
        const auto found = objects.ObjectData.find(id);
        if (found == objects.ObjectData.end() || absentActors.count(id) || found->second.Instance->ObjectData.at(useCount) < count)
            return false;
    }
    auto* placeholder = definitions.Get(uint32_t{0x3c08965f}, false);
    if (!placeholder || !placeholder->OBJ || placeholder->OBJ->ObjectType != OBJDType::Normal) return false;

    for (const auto& [id, count] : releasedUses)
        objects.ObjectData.at(id).Instance->ObjectData.at(useCount) -= int16_t(count);
    for (const auto& entry : missing) {
        if (entry.Neighbour) {
            objects.ObjectData.erase(entry.ID);
        } else {
            auto& mapped = objects.ObjectData.at(entry.ID);
            RestoreClassicPlaceholder(*mapped.Instance, *placeholder->OBJ);
            mapped.GUID = placeholder->OBJ->GUID;
        }
    }
    for (auto& [id, mapped] : objects.ObjectData) {
        auto& relationships = mapped.Instance->Relationships;
        relationships.erase(std::remove_if(relationships.begin(), relationships.end(), [&](const auto& relationship) {
            return absentActors.count(relationship.TargetID) != 0;
        }), relationships.end());
    }
    auto& order = objects.RecordOrder;
    order.erase(std::remove_if(order.begin(), order.end(), [&](int32_t id) { return absentActors.count(id) != 0; }), order.end());
    objects.ClassicAbsentPublicActors = std::move(absentActors);
    return true;
}

// A re-export taken before entering the imported property carries its original
// object records, both household rosters, and the *second* neighbourhood's NBRS.
static bool HasReexportedRoster(IffFile& house, const GTAB& aliases, const NBRS& donor,
                                const FAMI& residents) {
    const std::set<uint32_t> current(residents.FamilyGUIDs.begin(),residents.FamilyGUIDs.end());
    if (current.empty() || current.size()>8 || current.count(0) ||
        current.size()!=residents.FamilyGUIDs.size()) return false;
    std::set<uint32_t> earlier;
    std::set<uint16_t> familyIds;
    bool hasDonorRoster=false;
    for (auto* raw : house.SilentListAll()) {
        if (raw->ChunkType!="FAMI") continue;
        if (!raw->ChunkProcessed) {
            const auto& bytes=raw->ChunkData;
            if (bytes.size()<40 || std::memcmp(bytes.data()+8,"IMAF",4)) return false;
            st::Reader input(bytes,st::Endian::Little);
            input.seek(36);
            if (input.ReadUInt32()!=current.size() || bytes.size()<40+4*current.size()) return false;
        }
        auto* family=house.Get<FAMI>(raw->ChunkID);
        if (!family || family->HouseNumber!=residents.HouseNumber ||
            family->FamilyGUIDs.size()!=current.size() || !familyIds.insert(raw->ChunkID).second) return false;
        std::set<uint32_t> mapped;
        bool inDonor=true;
        for (auto guid : family->FamilyGUIDs) {
            if (!guid || current.count(guid) || !earlier.insert(guid).second) return false;
            mapped.insert(aliases.Resolve(guid));
            inDonor = inDonor && donor.DefaultNeighbourByGUID.count(guid);
        }
        if (mapped!=current) return false;
        hasDonorRoster |= inDonor;
    }
    return familyIds.size()>=2 && hasDonorRoster;
}

static void PrepareClassicGuestReplacements(OBJM& objects, IffFile& house, VM& vm,
                                            const std::string& savedPath) {
    using namespace FSO::SimAntics::Engine::Utils;
    auto* hood = VMTS1Neighbourhood::Provider();
    const auto number = vm.GetGlobalValue(VMTS1Neighbourhood::GLOBAL_CURRENT_HOUSE);
    if (savedPath.empty() || !vm.TS1 || !objects.Decoded || !hood ||
        !hood->HasPrivateNeighbourhood() || !hood->Neighbors ||
        !hood->GetFamilyForHouse(number) || !VMTS1Neighbourhood::IsResidentialLot(number) ||
        house.HasChunkType<ODHI>() || house.HasChunkType<ODHN>() ||
        FSO::SimAntics::Utils::VMLotDemolitionScope::Active(&vm)) return;
    const auto houses = hood->UserPath + "/Houses/";
    if (savedPath.compare(0,houses.size(),houses) != 0 || savedPath != hood->GetHousePath(number)) return;

    const auto* imported = house.Get<GTAB>(1);
    const auto* donor = imported ? house.Get<NBRS>(1) : nullptr;
    const auto* residents = hood->GetFamilyForHouse(number);
    if (imported && (!donor || residents->FamilyGUIDs.empty() ||
        !std::all_of(residents->FamilyGUIDs.begin(),residents->FamilyGUIDs.end(),
                     [imported](uint32_t guid){return imported->HasTarget(guid);}))) return;
    const bool reexported=imported && HasReexportedRoster(house,*imported,*donor,*residents);
    const auto families = hood->ListFamilies();
    const auto vacant = [&](int16_t neighbour, uint32_t guid) {
        if (neighbour <= 0) return false;
        if (imported) {
            // The imported ObjM still uses the donor neighbourhood's IDs. Its
            // embedded NBRS identifies this guest even if our slot was reused.
            const auto source = donor->NeighbourByID.find(neighbour);
            const bool inSource=source!=donor->NeighbourByID.end() && source->second &&
                                source->second->GUID==guid;
            if (imported->HasTarget(guid) || imported->Resolve(guid)!=guid ||
                (!inSource && !reexported)) return false;
        } else if (size_t(neighbour) > hood->Neighbors->VacantSavedSlots.size() ||
            !hood->Neighbors->VacantSavedSlots[size_t(neighbour)-1] || hood->GetNeighborByID(neighbour)) return false;
        int16_t current = 0;
        if (hood->GetNeighborIDForGUID(guid,current)) return false;
        return std::none_of(families.begin(), families.end(), [&](const auto* family) {
            return std::find(family->FamilyGUIDs.begin(), family->FamilyGUIDs.end(), guid) != family->FamilyGUIDs.end();
        });
    };
    auto& world = *FSO::Content::Content::Get()->WorldObjects;
    using CharacterFiles = FSO::Content::TS1::TS1CharacterFiles;
    constexpr auto neighbourIndex = size_t(VMPersonDataVariable::NeighborId);
    constexpr auto roleIndex = size_t(VMPersonDataVariable::PersonType);
    constexpr auto container = size_t(VMStackObjectVariable::ContainerId);
    constexpr auto parent = size_t(VMStackObjectVariable::ParentId);
    for (auto& [id, mapped] : objects.ObjectData) {
        auto inst = mapped.Instance.get();
        if (id <= 0 || id > 32767 || !inst || !inst->OBJT || inst->OBJT->OBJDType != OBJDType::Person ||
            !inst->HasPersonData || inst->HasMultitileData || !inst->OBJT->GUID || world.Entries.count(inst->OBJT->GUID))
            continue;
        auto& person = inst->PersonData.PersonData;
        // DVD loads an absent household visitor as the off-lot Template Person.
        // Keep missing residents, ambiguous rosters and unknown held objects on
        // the normal strict path. The empty slot is read from the actual NBRS.
        if (person.size() <= roleIndex || person[roleIndex] != 1 ||
            !vacant(person[neighbourIndex], inst->OBJT->GUID) ||
            inst->ObjectData.size() <= parent || inst->ObjectData[container] || inst->ObjectData[parent] ||
            std::any_of(inst->Slots.begin(), inst->Slots.end(), [](const auto& slot) { return slot.ObjectID != 0; }))
            continue;
        const bool hasIncomingPhysicalSlot = std::any_of(objects.ObjectData.begin(), objects.ObjectData.end(),
            [id](const auto& other) {
                const auto* otherInstance = other.second.Instance.get();
                return otherInstance && std::any_of(otherInstance->Slots.begin(), otherInstance->Slots.end(),
                    [id](const auto& slot) { return slot.ObjectID == id; });
            });
        if (hasIncomingPhysicalSlot) continue;
        uint32_t templateGUID = CharacterFiles::TEMPLATE_PERSON_GUID;
        if (imported) {
            constexpr auto genderIndex=size_t(VMPersonDataVariable::Gender);
            if (person.size() <= genderIndex) continue;
            const auto gender=person[genderIndex];
            if ((gender & 8) || gender==2 || gender==3) templateGUID=CharacterFiles::TEMPLATE_DOG_GUID;
            else if ((gender & 16) || gender==4 || gender==5) templateGUID=CharacterFiles::TEMPLATE_CAT_GUID;
        }
        int16_t templateNeighbour = 0;
        auto* definition = world.Get(templateGUID,false);
        if (!definition || !definition->OBJ || definition->OBJ->ObjectType != OBJDType::Person ||
            !hood->GetNeighborIDForGUID(templateGUID, templateNeighbour) || templateNeighbour <= 0)
            continue;
        auto& replacement = objects.ClassicGuestReplacements.emplace(id, OBJM::ClassicGuestReplacement{
            inst->OBJT->GUID, inst->LinkedSlot.ObjectID, *inst->OBJT}).first->second;
        replacement.TemplateType.GUID = templateGUID;
        inst->OBJT = &replacement.TemplateType;
        inst->OBJD = definition->OBJ;
        mapped.GUID = templateGUID;
        inst->X = inst->Y = -16;
        inst->Level = LotTilePos::OUT_OF_WORLD.Level;
        inst->LinkedSlot.ObjectID = 0;
        person[neighbourIndex] = templateNeighbour;
        if (imported) person[FSO::Content::TS1::TS1NeighborhoodProvider::PERSON_FAMILY_NUMBER] = 0;
    }
    if (objects.ClassicGuestReplacements.empty()) return;
    for (const auto& [id, _] : objects.ClassicGuestReplacements)
        objects.SkipClassicGuests(int16_t(id)); // Validate even an unreferenced old tile chain.
    for (auto& [id, mapped] : objects.ObjectData)
        if (mapped.Instance && !objects.ClassicGuestReplacements.count(id))
            mapped.Instance->LinkedSlot.ObjectID = objects.SkipClassicGuests(mapped.Instance->LinkedSlot.ObjectID);
}

const std::unordered_set<uint32_t> VMWorldActivator::ControllerObjects = { 2933422533u, 3323953410u, 3936853382u, 2800949331u, 2880036682u, 2568581908u };
int16_t VMWorldActivator::MachineLevel = 2; // TS1(sims)
// TS1(sims): see LoadFromIff (Controller - Village, Controller - NPCs, Controller - Unleashed - Pet Show,
// Neighborhood Ped Marker - Spawn).
bool VMWorldActivator::IsLateController(uint32_t guid) {
    return guid == 0x49398BB2u; // FIX(sims): NPC - Vacation - Controller (see LoadFromIff)
}
const std::unordered_set<uint16_t> VMWorldActivator::ValidWallStyles = { 2, 12, 14, 13 };

VMWorldActivator::VMWorldActivator(FSO::SimAntics::VM* vm, FSO::LotView::World* world) {
    VM = vm;
    World = world;
}

static void EnsureTS1Controller(FSO::SimAntics::VM& vm, uint32_t guid) {
    const bool present = std::any_of(vm.Entities.begin(), vm.Entities.end(), [guid](const auto* entity) {
        return !entity->Dead && !entity->GhostImage && entity->Object &&
            (entity->Object->OBJ->GUID == guid || (entity->MasterDefinition && entity->MasterDefinition->GUID == guid));
    });
    if (!present) vm.Context->CreateObjectInstance(guid, LotTilePos::OUT_OF_WORLD, Direction::NORTH, false);
}

void VMWorldActivator::RestoreTS1ResidentialControllers(FSO::SimAntics::VM& vm, IffFile& house) {
    if (!vm.TS1 || FSO::SimAntics::Utils::VMLotDemolitionScope::Active(&vm)) return;
    const auto snapshots = house.List<ODHI>();
    if (snapshots.empty()) return;
    // The completed restore has validated this header and the exact graph.
    // Earlier versions bootstrap missing definitions in LoadFromIff.
    st::Reader header(snapshots.front()->Data);
    if (header.u32() < 7) return;

    // The DVD registers absent globals before the Load callbacks and removes
    // unused instances during ordinary ticks. Do this after the native graph
    // is restored so new instances cannot be mistaken for saved ones. These
    // births occupy slots while the callbacks and selection decorations run.
    const auto& indexed = FSO::Content::Content::Get()->WorldObjects->ControllerObjects;
    if (indexed.empty()) {
        for (const bool late : {false, true}) {
            for (const auto guid : ControllerObjects)
                if (IsLateController(guid) == late) EnsureTS1Controller(vm, guid);
        }
    } else {
        for (const auto guid : indexed) EnsureTS1Controller(vm, guid);
    }
}

void VMWorldActivator::RunTS1LoadCallbacks(FSO::SimAntics::VM* vm, bool resumingDowntownVisit,
                                           bool restoredNativeCheckpoint, IffFile* sourceHouse) {
    if (!vm || !vm->TS1 || FSO::SimAntics::Utils::VMLotDemolitionScope::Active(vm)) return;
    vm->ValidateTS1ObjectManagerOrder();
    if (!vm->TS1ObjectManagerOrderKnown)
        throw std::runtime_error("Original object load requires a known manager order");
    const auto* types = sourceHouse && !restoredNativeCheckpoint ? sourceHouse->Get<OBJT>(0) : nullptr;
    const auto* objects = types && types->Version > 0 ? sourceHouse->Get<OBJM>(1) : nullptr;
    std::unordered_map<const OBJTEntry*, bool> changedTypes;
    const auto codeChanged = [&](const VMEntity& entity, const OBJD& definition) {
        if (!objects || !objects->Decoded || !entity.Object->Resource)
            return false;
        const auto record = objects->ObjectData.find(entity.ObjectID);
        if (record == objects->ObjectData.end() || !record->second.Instance) return false;
        const auto* type = record->second.Instance->OBJT;
        if (!type || type->GUID != definition.GUID || type->OBJDType != definition.ObjectType)
            return false;
        const auto [cached, inserted] = changedTypes.try_emplace(type, false);
        if (inserted) {
            const std::array<uint32_t, 2> saved{
                uint32_t(type->InitTreeVersion) << 16 | type->Unknown1a,
                uint32_t(type->MainTreeVersion) << 16 | type->Unknown2a
            };
            cached->second = saved != FSO::SimAntics::Utils::ClassicEntryVersions(*entity.Object, vm->Context->Globals);
        }
        return cached->second;
    };
    // DVD43fcd4 follows each object's live successor AFTER its callback.
    // A callback-created head is not visited again as part of this pass.
    auto* current = vm->TS1ObjectManagerOrder.empty() ? nullptr : vm->TS1ObjectManagerOrder.front();
    while (current) {
        const auto* definition = current->Object ? current->Object->OBJ : nullptr;
        const auto* actor = dynamic_cast<VMAvatar*>(current);
        if (definition && definition->ObjectType != OBJDType::Person) {
            constexpr uint32_t downtownArrivalMarker = 0xBC17335C;
            constexpr int arrivalPendingAttribute = 3;
            const auto guid = current->Object->OBJ->GUID;
            const auto& attributes = current->AttributeData();
            const bool preservePending = resumingDowntownVisit && guid == downtownArrivalMarker &&
                attributes.size() > arrivalPendingAttribute;
            // The cheap and expensive podium masters and main tiles share Load 4097.
            // That routine clears the staff IDs, which a fresh lot will fill again.
            const bool preserveStaff = resumingDowntownVisit && attributes.size() >= 3 &&
                (guid == 0x4DEEFC68 || guid == 0x2D5F0D6C || guid == 0xB88F84AA || guid == 0x73BFB075);
            const int16_t pending = preservePending ? attributes[arrivalPendingAttribute] : 0;
            const std::array<int16_t, 3> staff = preserveStaff
                ? std::array<int16_t, 3>{attributes[0], attributes[1], attributes[2]}
                : std::array<int16_t, 3>{};
            current->ExecuteEntryPoint(2, vm->Context, true);
            // PedMarkers Load 4109 arms a new arrival. The restored marker
            // already owns the pending bit for the in-progress visit.
            if (preservePending && !current->Dead)
                current->SetAttribute(arrivalPendingAttribute, pending);
            if (preserveStaff && !current->Dead) {
                for (size_t role = 0; role < staff.size(); ++role) {
                    if (staff[role] <= 0 || current->GetAttribute(int(role)) != 0) continue;
                    const auto* person = dynamic_cast<VMAvatar*>(vm->GetObjectById(staff[role]));
                    if (person && !person->Dead) current->SetAttribute(int(role), staff[role]);
                }
            }
        }
        // Single, unplaced global controllers without Cleanup can reset in
        // place. Placed objects and linked groups require a placement reset.
        const bool unplacedController = definition && definition->ObjectType == OBJDType::SimType &&
            definition->Global != 0 && definition->MasterID == 0 && definition->TS1EditorCleanup() == 0 &&
            !current->Container && current->Position() == LotTilePos::OUT_OF_WORLD &&
            current->EntryPoints[3].ActionFunction == 0 &&
            std::none_of(current->Contained.begin(), current->Contained.end(), [](auto* object) { return object; });
        if (definition && !current->Dead && current->Thread &&
            (actor || unplacedController) && codeChanged(*current, *definition)) {
            for (auto* other : vm->Entities)
                if (other != current && other && other->Thread && dynamic_cast<VMAvatar*>(other))
                    other->Thread->TS1ObjectUseTargetRemoved(current);
            if (unplacedController) {
                // Reset(1) keeps the object's identity, age, price and slot count.
                constexpr std::array preserved{
                    VMStackObjectVariable::Room, VMStackObjectVariable::CurrentValue,
                    VMStackObjectVariable::BirthYear, VMStackObjectVariable::BirthMonth,
                    VMStackObjectVariable::BirthDay, VMStackObjectVariable::BirthHour,
                    VMStackObjectVariable::BirthMinutes, VMStackObjectVariable::SlotCount
                };
                auto& data = current->ObjectData;
                const auto previous = data;
                if (current->GetValue(VMStackObjectVariable::Category) != 0)
                    current->SetValue(VMStackObjectVariable::Category, 0);
                std::fill_n(data.begin(), 72, 0);
                for (const auto field : preserved)
                    data[int(field)] = previous[int(field)];
                data[int(VMStackObjectVariable::Direction)] = current->GetValue(VMStackObjectVariable::Direction);
                data[int(VMStackObjectVariable::ObjectId)] = current->ObjectID;
                data[int(VMStackObjectVariable::ObjectVersion)] = static_cast<int16_t>(definition->ObjectVersion);
                if(VMContext::EventEnvironmentObjects)vm->Context->MarkEnvironmentObject(current->ObjectID);
                for (size_t index = 0; index < current->AttributeData().size(); ++index)
                    current->SetAttribute(static_cast<int>(index), 0);
                current->Thread->TempRegisters.fill(0);
                current->Thread->TempXL.fill(0);
            }
            current->Reset(vm->Context);
            if (unplacedController) {
                current->RunTS1InitEntry(vm->Context, true);
                if (!current->Dead) {
                    current->Thread->RunTS1FreshTick();
                    current->TS1PublishSimIndependent();
                    // The class reset clears the manager delay after the
                    // immediate Main pass. A parked Sleep arms on its next visit.
                    current->TS1SetSchedulerDelay(-1);
                }
            }
            if (!current->Dead) current->RunTS1InitEntry(vm->Context, false);
        }
        // The source base post-load tail runs even for a missing Load routine
        // and for Person2, whose authored Load is skipped above.
        current->TS1PublishSimIndependent();
        const auto& order = vm->TS1ObjectManagerOrder;
        const auto found = std::find(order.begin(), order.end(), current);
        if (found == order.end())
            throw std::runtime_error("Object load removed its registration before deferred cleanup");
        const auto next = found + 1;
        current = next == order.end() ? nullptr : *next;
    }
    // Load scripts may queue ordinary removals. The original keeps those
    // objects alive through the paused loaded screen, until the first sweep.
    vm->ValidateTS1ObjectManagerOrder();
    if (restoredNativeCheckpoint) vm->PreserveTS1LegacyWaitsAfterNativeLoad();
    vm->CreateTS1SelectionObjects();
}

namespace {
constexpr uint32_t PhoneAdder = 0x90ce2a28;
constexpr uint32_t NeighborhoodPhone = 0x8613a26a;
}

void VMWorldActivator::PrepareTS1CommunityPhoneForRezone(FSO::SimAntics::VM& vm, bool community) {
    const auto entities = vm.Entities;
    for (auto* entity : entities) {
        if (entity->Dead || entity->GhostImage) continue;
        const auto guid = entity->Object->OBJ->GUID;
        if (community && (guid == PhoneAdder || guid == NeighborhoodPhone)) {
            // Start the utility again from its installed definition when the
            // converted community editor opens.
            entity->MultitileGroup->Delete(vm.Context);
        } else if (!community && guid == NeighborhoodPhone &&
                   entity->Position() != LotTilePos::OUT_OF_WORLD) {
            // The residential conversion keeps the instance off the lot.
            entity->UnplaceTS1(vm.Context);
        }
    }
}

void VMWorldActivator::RestoreTS1CommunityEditorPhone(FSO::SimAntics::VM& vm) {
    const auto& entries = FSO::Content::Content::Get()->WorldObjects->Entries;
    if (!entries.count(PhoneAdder) || !entries.count(NeighborhoodPhone)) return;
    // Demolition snapshots can omit global controllers. Preserve a saved
    // controller's thread and any phone already present on the property.
    if (std::any_of(vm.Entities.begin(), vm.Entities.end(), [](const auto* entity) {
            if (!entity || entity->Dead || entity->GhostImage || !entity->Object) return false;
            const auto* definition = entity->MasterDefinition ? entity->MasterDefinition : entity->Object->OBJ;
            return definition && (definition->GUID == PhoneAdder || definition->GUID == NeighborhoodPhone);
        })) return;

    auto* group = vm.Context->CreateObjectInstance(PhoneAdder, LotTilePos::OUT_OF_WORLD, Direction::NORTH, false);
    auto* controller = group ? group->BaseObject() : nullptr;
    if (!controller || !controller->Thread) return;

    // Let the installed controller's initial three- and five-tick waits
    // elapse before exposing the editor, without stepping the paused lot.
    constexpr int startupVisits = 8;
    for (int i = 0; i < startupVisits && !controller->Dead; ++i) {
        if (controller->TS1AdmitSchedulerTick()) controller->Thread->RunTS1FreshTick();
    }
}

void VMWorldActivator::RunTS1EditorTransientUnplacement(FSO::SimAntics::VM* vm) {
    if (!vm || !vm->TS1) return;
    // DVD 445d17 visits the object-ID table after load. For non-persons,
    // the unplacement action is authored at OBJD+0xc4 (445e01).
    const auto entities = vm->Entities;
    constexpr uint16_t unplace = 2;
    for (auto* entity : entities) {
        if (!entity || entity->Dead || entity->GhostImage || !entity->Object || !entity->Object->OBJ ||
            entity->Object->OBJ->ObjectType == OBJDType::Person ||
            entity->Object->OBJ->TS1EditorCleanup() != unplace)
            continue;
        if (entity->Object->OBJ->MasterID != 0 && entity->MultitileGroup)
            entity = entity->MultitileGroup->BaseObject();
        // Already unplaced objects retain their saved identity and execution
        // state. UnplaceTS1 commits the physical hierarchy and linked pose.
        if (!entity || entity->Dead) continue;
        const auto placement = vm->Context->TS1ResolvePhysicalPlacement(entity, false);
        if (placement.Valid || placement.ParentID) entity->UnplaceTS1(vm->Context);
    }
}

static void InstallBlueprint(FSO::SimAntics::VM* vm, int32_t size, VMWorldActivator::Blueprint*& out) {
    vm->Context->OwnedBlueprint.reset(new VMWorldActivator::Blueprint(size, size));
    out = vm->Context->OwnedBlueprint.get();
    vm->Context->Blueprint = out;
    vm->Context->Architecture(std::unique_ptr<VMArchitecture>(new VMArchitecture(size, size, out, vm->Context)));
}

VMWorldActivator::Blueprint* VMWorldActivator::LoadFromXML(XmlHouseData& model) {
    auto size = 0;
    if (size == 0) size = model.Size;

    InstallBlueprint(VM, model.Size, BlueprintPtr);
    VMArchitecture* arch = VM->Context->Architecture();
    for (auto& floor : model.World.Floors) {
        FloorTile ft; ft.Pattern = (uint16_t)floor.Value;
        arch->SetFloor(floor.X, floor.Y, (int8_t)(floor.Level + 1), ft, true);
    }
    for (auto& pool : model.World.Pools) {
        FloorTile ft; ft.Pattern = UINT16_MAX;
        arch->SetFloor(pool.X, pool.Y, 1, ft, true);
    }
    for (auto& wall : model.World.Walls) {
        WallTile wt;
        wt.Segments = wall.Segments;
        wt.TopLeftPattern = (uint16_t)wall.TopLeftPattern;
        wt.TopRightPattern = (uint16_t)wall.TopRightPattern;
        wt.BottomLeftPattern = (uint16_t)wall.BottomLeftPattern;
        wt.BottomRightPattern = (uint16_t)wall.BottomRightPattern;
        wt.TopLeftStyle = (uint16_t)wall.LeftStyle;
        wt.TopRightStyle = (uint16_t)wall.RightStyle;
        arch->SetWall((int16_t)wall.X, (int16_t)wall.Y, (int8_t)(wall.Level + 1), wt);
    }
    arch->RegenRoomMap();
    VM->Context->RegeneratePortalInfo();
    for (auto& obj2 : model.Objects) {
        CreateObject(obj2);
    }
    if (FSO::SimAntics::VM::UseWorld()) {
        for (auto& obj : model.Sounds) {
            VM->Context->Ambience->SetAmbience(VM->Context->Ambience->GetAmbienceFromGUID(obj.ID), obj.On == 1);
        }
        BlueprintPtr->Terrain = CreateTerrain((int16_t)model.Size);
    }
    XmlHouseDataObject testObject;
    testObject.GUID = "0x70F69082";
    testObject.X = 0;
    testObject.Y = 0;
    testObject.Level = 1;
    testObject.Dir = 0;

    if (FSO::SimAntics::VM::UseWorld() && World != nullptr) World->State.WorldSize = size;

    CreateObject(testObject);
    arch->Tick();
    return BlueprintPtr;
}

template<class T> static T* Req(T* p, const char* what) {
    if (p == nullptr) throw std::runtime_error(std::string("house iff is missing chunk ") + what);
    return p;
}

VMWorldActivator::Blueprint* VMWorldActivator::LoadFromIff(IffFile* iff, bool deferInteractionRestore,
                                                         const std::string& savedPath, bool stockPublicEditor,
                                                         LotOpenProbe probe, int house) {
    const auto markOpen = [=](LotOpenPhase phase, uint32_t detail = 0) noexcept {
        if (probe) probe(phase, house, detail);
    };
    markOpen(LotOpenPhase::Architecture);
    if (VM->TS1 && VM->Entities.empty()) {
        // This load owns a fresh empty graph, so births during installation
        // can be retained independently of the saved record-order suffix.
        VM->TS1ObjectManagerOrder.clear();
        VM->TS1ObjectManagerOrderKnown = true;
    }
    SIMI* simi = Req(iff->Get<SIMI>(1), "SIMI#1");
    Engine::Utils::VMTS1InteractionCheckpoint::ValidateFinanceBinding(*iff);
    const bool legacyFinance = Engine::Utils::VMTS1InteractionCheckpoint::PreflightLegacyBudget(*iff);
    // Until family activation, this candidate may only synchronize the
    // source lot's family; an unrelated active visitor belongs elsewhere.
    if (VM->TS1) {
        VM->TS1Budget.LegacyOwnerRestricted=true;
        VM->TS1Budget.LegacyOwnerID=simi->GlobalData.at(9);
    }
    HOUS* hous = Req(iff->Get<HOUS>(0), "HOUS#0");
    int16_t size = simi->GlobalData[23];
    int16_t type = simi->GlobalData[35];
    (void)type;
    InstallBlueprint(VM, size, BlueprintPtr);
    FlipRoad = (hous->CameraDir & 1) > 0;
    VM->GlobalState = simi->GlobalData;
    if (VM->TS1) {
        // DVD SIMI read overrides saved global 30 before object routines run.
        VM->ApplyTS1FreeWillPreference(VM->FreeWillEnabled);
        // The DVD keeps the saved pair at home and replaces both values from
        // the clock on nonresidential lots before initializing objects.
        // Native continuations restore their own RNG state.
        if (Engine::Utils::VMTS1Neighbourhood::IsResidentialLot(simi->GlobalData.at(10))) {
            VM->Context->RandomSeed = simi->SavedRandomState();
            VM->Context->TS1SimulationRandomSeed = simi->SavedSimulationRandomState();
        } else if (!iff->HasChunkType<ODHI>() && !VM->Context->UsesDebugSeed()) {
            VM->Context->ReseedTS1RandomFromClock();
        }
    }
    if (VM->TS1 && !legacyFinance) {
        Primitives::VMTS1Budget::DaysType days{};
        for (size_t i=0;i<days.size() && i<simi->BudgetDays.size();++i)
            days[i]=simi->BudgetDays[i].Values();
        Primitives::VMTS1Budget::LoadState(VM,simi->LoadedPurse(),days);
    }
    if (VM->GlobalState.size() < 38) VM->GlobalState.resize(38, 0); // FIX(sims): 38 TS1 globals (FreeSO)
    VM->GlobalState[20] = 255;
    // Keep the saved TS1 Paused (17) and Debug flags (25) words. The
    // inherited TSO constants are not original TS1 restore semantics.
    // FIX(sims): TS1 house files store their own house number in global 10 "Current House" (House21.iff: 21);
    // the expansion pack lots' BHAVs read it (zoning: "Is Lot a Community Lot?", lot descriptions, transit). FreeSims
    // forced 1; FreeSO's VMTS1Activator sets the house number it was given.
    if (VM->GlobalState[10] <= 0) VM->SetGlobalValue(10, 1);
    VM->SetGlobalValue(32, 0);
    VM->SetGlobalValue(33, MachineLevel);
    // TS1(sims): FreeSO VMTS1Activator — "Selected Sim ID. Default to 0." / "Active Family ID. Default to 0." The
    // saved values name objects of the session that saved the lot (Downtown Motives controller cast a stale id to a Sim);
    // VMTS1FamilyLoader / VMTS1Travel set them for the family that is actually here.
    VM->SetGlobalValue(3, 0);
    VM->SetGlobalValue(9, 0); // TS1(sims): FreeSO VMTS1Activator "machine level" (traffic/NPC density)
    VM->Context->Clock->Hours = VM->GlobalState[0];
    VM->Context->Clock->DayOfMonth = VM->GlobalState[1];
    VM->Context->Clock->Minutes = VM->GlobalState[5];
    // The DVD keeps the full simulation counter separately from wall-clock
    // globals. Native interaction metadata may replace it later on restore.
    VM->Context->Clock->Ticks = simi->SimulationTicks;
    // SIMI global 6 stores seconds within the minute. Lots opened for editing
    // may be saved before any simulation tick advances this clock.
    const auto seconds = VM->GlobalState[6];
    const auto ticksPerMinute = VM->Context->Clock->TicksPerMinute;
    if (seconds < 0 || seconds >= 60 || ticksPerMinute <= 0)
        throw std::runtime_error("The saved lot clock has an invalid seconds value");
    VM->Context->Clock->SetSeconds(seconds, VM->TS1);
    VM->Context->Clock->Month = VM->GlobalState[7];
    VM->Context->Clock->Year = VM->GlobalState[8];

    ARRY* advFloors = iff->Get<ARRY>(11);
    const auto* floorMap = iff->Get<FLRm>(advFloors ? 1 : 0);
    if (!floorMap) floorMap = iff->Get<FLRm>(advFloors ? 0 : 1);
    std::vector<WALmEntry> wallM;
    if (auto w = iff->Get<WALm>(1)) wallM = w->Entries; else if (auto w0 = iff->Get<WALm>(0)) wallM = w0->Entries;

    const auto floorDict = floorMap ? BuildFloorDict(floorMap->Entries, advFloors && floorMap->ChunkID == 1)
        : std::unordered_map<uint16_t, uint16_t>{};
    auto wallDict = BuildWallDict(wallM);
    VMArchitecture* arch = VM->Context->Architecture();
    std::vector<uint8_t> flags = Req(iff->Get<ARRY>(8), "ARRY#8")->TransposeData();
    // Original architecture+30/story is ARRY8/108, independent of the
    // rendered floor/pool sentinels. Keep absent upper-story data unknown;
    // the source's missing108 initialization has not been established.
    arch->TS1TileFlags.assign(size_t(arch->Stories), {});
    for (int level = 0; level < arch->Stories && level < 2; ++level) {
        auto* source = iff->Get<ARRY>(uint16_t(8 + 100 * level));
        if (!source) continue;
        const auto raw = level == 0 ? flags : source->TransposeData();
        auto& targetFlags = arch->TS1TileFlags[size_t(level)];
        targetFlags.assign(size_t(arch->Width) * arch->Height, 0);
        for (int y = 0; y < arch->Height && y < 64; ++y)
            for (int x = 0; x < arch->Width && x < 64; ++x) {
                const size_t from = size_t(y) * 64 + x;
                if (from < raw.size()) targetFlags[size_t(y) * arch->Width + x] = raw[from];
            }
    }
    const auto logicalWalls = [&](ARRY* source, bool advanced, int level) {
        const auto raw = source->TransposeData();
        const size_t stride = advanced ? 14 : 8;
        auto& left = arch->TS1WallStyleTopLeft[level];
        auto& right = arch->TS1WallStyleTopRight[level];
        left.resize(size_t(size) * size); right.resize(left.size());
        for (int y = 0; y < size && y < 64; ++y) for (int x = 0; x < size && x < 64; ++x) {
            const size_t from = (size_t(y) * 64 + x) * stride, to = size_t(y) * size + x;
            if (from + stride > raw.size()) continue;
            left[to] = uint16_t(raw[from + 2]) | (advanced ? uint16_t(raw[from + 3]) << 8 : 0);
            right[to] = uint16_t(raw[from + (advanced ? 4 : 3)]) |
                (advanced ? uint16_t(raw[from + 5]) << 8 : 0);
        }
        return RemapWalls(advanced ? DecodeAdvWalls(raw) : DecodeWalls(raw), wallDict, floorDict);
    };
    if (advFloors != nullptr) {
        arch->Floors[0] = RemapFloors(DecodeAdvFloors(advFloors->TransposeData()), floorDict);
        arch->Floors[1] = RemapFloors(DecodeAdvFloors(Req(iff->Get<ARRY>(111), "ARRY#111")->TransposeData()), floorDict);
        arch->Walls[0] = logicalWalls(Req(iff->Get<ARRY>(12), "ARRY#12"), true, 0);
        arch->Walls[1] = logicalWalls(Req(iff->Get<ARRY>(112), "ARRY#112"), true, 1);
    } else {
        arch->Floors[0] = RemapFloors(DecodeFloors(Req(iff->Get<ARRY>(1), "ARRY#1")->TransposeData()), floorDict);
        arch->Floors[1] = RemapFloors(DecodeFloors(Req(iff->Get<ARRY>(101), "ARRY#101")->TransposeData()), floorDict);
        arch->Walls[0] = logicalWalls(Req(iff->Get<ARRY>(2), "ARRY#2"), false, 0);
        arch->Walls[1] = logicalWalls(Req(iff->Get<ARRY>(102), "ARRY#102"), false, 1);
    }
    arch->SignalRedraw();
    // Preserve raw floor presence before pool/pond drawing sentinels replace it.
    // Environment coverage tests the PC floor channel, not those sentinels.
    for (int level = 0; level < 2; ++level) {
        auto& present = arch->TS1FloorPresent[level];
        present.resize(size_t(size) * size);
        for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
            const size_t source = size_t(y) * 64 + x;
            if (source < arch->Floors[level].size())
                present[size_t(y) * size + x] = arch->Floors[level][source].Pattern != 0;
        }
    }
    std::vector<uint8_t> pools = Req(iff->Get<ARRY>(9), "ARRY#9")->TransposeData();
    std::vector<uint8_t> water = Req(iff->Get<ARRY>(10), "ARRY#10")->TransposeData();
    arch->TS1WaterTiles.assign(size_t(arch->Width) * arch->Height, int8_t(-1));
    for (int y = 0; y < arch->Height && y < 64; ++y)
        for (int x = 0; x < arch->Width && x < 64; ++x) {
            const size_t from = size_t(y) * 64 + x;
            if (from < water.size()) {
                const auto value = water[from];
                arch->TS1WaterTiles[size_t(y) * arch->Width + x] = value <= 127
                    ? int8_t(value) : int8_t(int(value) - 256);
            }
        }
    arch->TS1PoolTiles.assign(size_t(size) * size, 0);
    arch->TS1PoolRim.assign(size_t(size) * size, 0);
    arch->TS1WaterUnderlay.assign(size_t(size) * size, 0);
    for (int y = 0; y < size && y < 64; ++y) for (int x = 0; x < size && x < 64; ++x) {
        const size_t source = size_t(y) * 64 + x;
        if (source < pools.size()) {
            arch->TS1PoolTiles[size_t(y) * size + x] = pools[source] < 16;
            arch->TS1PoolRim[size_t(y) * size + x] = pools[source] == 16;
            if (source < arch->Floors[0].size())
                arch->TS1WaterUnderlay[size_t(y) * size + x] = arch->Floors[0][source].Pattern;
        }
    }
    for (size_t j = 0; j < pools.size() && j < arch->Floors[0].size(); j++) {
        // ARRY9 values 0..15 are pool adjacency masks; 16 is the dry rim.
        // Retain the dry portal tiles used by ladders and diving boards.
        if (pools[j] < 16) {
            arch->Floors[0][j].Pattern = UINT16_MAX;
        }
        // ARRY10 stores cardinal connections. A lone pond tile has no bits set;
        // only 0xFF means that the tile has no pond.
        if (j < water.size() && water[j] != UINT8_MAX) {
            arch->Floors[0][j].Pattern = 65534;
        }
    }
    arch->Floors[0] = ResizeFloors(arch->Floors[0], size);
    arch->Floors[1] = ResizeFloors(arch->Floors[1], size);
    arch->Walls[0] = ResizeWalls(arch->Walls[0], size);
    arch->Walls[1] = ResizeWalls(arch->Walls[1], size);
    arch->RoofStyle = (uint32_t)FSO::Content::Content::Get()->WorldRoofs->NameToID(FSO::Content::ToLowerInvariant(hous->RoofName) + ".bmp");
    {   // HOOK(world): the TS1 HOUS field C# reads as "GUID" is the roof pitch (float: 0.4 / 0.6 / 1.0, 0 = flat roof)
        float pitch; uint32_t bits = hous->GUID; std::memcpy(&pitch, &bits, sizeof pitch);
        if (std::isfinite(pitch) && pitch >= 0.0f && pitch <= 4.0f) arch->RoofPitch = pitch;
        if (BlueprintPtr != nullptr) BlueprintPtr->RoofComp.SetStylePitch(arch->RoofStyle, arch->RoofPitch);
    }
    if (FSO::SimAntics::VM::UseWorld()) {
        if (World != nullptr) World->State.WorldSize = size;
        BlueprintPtr->Terrain = CreateTerrain(size);
        // HOOK(world): TS1 lot type by house number (FreeSO VMTS1Activator.HouseNumToType) and the lawn state
        // (ARRY 6, "GrassState = 127 - x"), cropped to the lot size like ResizeGrass.
        BlueprintPtr->Terrain->SetTS1HouseNumber(VM->GlobalState[10]);
        if (auto grass = iff->Get<ARRY>(6)) {
            auto raw = grass->TransposeData();
            int32_t gw = std::min<int32_t>(size, 64);
            std::vector<uint8_t> state((size_t)(gw * gw), 64);
            for (int32_t y = 0; y < gw; y++) for (int32_t x = 0; x < gw; x++)
                if ((size_t)(y * 64 + x) < raw.size()) state[(size_t)(y * gw + x)] = (uint8_t)(127 - raw[(size_t)(y * 64 + x)]);
            BlueprintPtr->Terrain->SetGrassState(state, gw);
        }
    }
    {   // TS1(sims): FreeSO VMTS1Activator: buildable area (ARRY 8 flag 32) and altitude (ARRY 0, byte 1 of each
        // tile = its corner vertex, x10), applied to floors/walls/objects/Sims by the renderer (Blueprint::InterpAltitude).
        arch->FineBuildableArea = ResizeFlags(flags, size);
        arch->BuildableFloors = 2; // TS1: two stories (FreeSO leaves 0, which made IsUserOutOfBounds always false)
        {   // lawn state, as the terrain mesh reads it
            if (auto grass = iff->Get<ARRY>(6)) { auto graw = grass->TransposeData();
                for (int32_t y = 0; y < size && y < 64; y++) for (int32_t x = 0; x < size && x < 64; x++)
                    if ((size_t)(y * 64 + x) < graw.size()) arch->Terrain->GrassState[(size_t)(y * size + x)] = (uint8_t)(127 - graw[(size_t)(y * 64 + x)]); }
        }
        if (auto alt = iff->Get<ARRY>(0)) {
            auto raw = alt->TransposeData();
            if (alt->Width == 64 && alt->Height == 64 && alt->Type == ARRYType::RLEAlt)
                arch->Terrain->SetTS1HeightSource(raw);
            else arch->Terrain->SetTS1HeightSource({});
            auto& H = arch->Terrain->Heights;
            for (int32_t y = 0; y < size && y < 64; y++) for (int32_t x = 0; x < size && x < 64; x++) {
                size_t si = (size_t)(y * 64 + x) * 4 + 1;
                if (si < raw.size()) H[(size_t)(y * size + x)] = (int16_t)(raw[si] * 10);
            }
            if (BlueprintPtr && BlueprintPtr->Terrain) {
                if (auto grass = iff->Get<ARRY>(6))
                    BlueprintPtr->Terrain->SetOriginalSource(raw, grass->TransposeData(), 64);
            }
        } else arch->Terrain->SetTS1HeightSource({});
        arch->Terrain->RegenerateCenters();
        arch->SyncTerrain(false);
    }
    arch->RegenWallsAt();
    arch->RegenRoomMap();
    VM->Context->RegeneratePortalInfo();
    markOpen(LotOpenPhase::DecodeObjects);
    OBJM* objm = Req(iff->Get<OBJM>(1), "ObjM#1");
    OBJT* objt = Req(iff->Get<OBJT>(0), "objt#0");

    // TS1(sims): decode the per-object records (FreeSO OBJM.Prepare). On success objm->ObjectData holds one
    // MappedObject per saved object with its full saved state (Instance); otherwise the FreeSims heuristic stays.
    {
        auto contentP = FSO::Content::Content::Get();
        objm->Prepare([&](uint16_t typeID) {
            OBJMResource r;
            for (auto& e : objt->Entries) if (e.TypeID == typeID) { r.OBJT = &e; break; }
            if (r.OBJT != nullptr) {
                auto res = contentP->WorldObjects->Get(r.OBJT->GUID, false);
                if (res != nullptr) r.OBJD = res->OBJ;
            }
            return r;
        });
        if (getenv("WA_DEBUG")) printf("WA: OBJM version %X: %s (%zu records)%s%s\n", objm->Version, objm->Decoded ? "decoded" : "NOT decoded",
            objm->ObjectData.size(), objm->Decoded ? "" : ", ", objm->DecodeError.c_str());
    }

    if (FSO::SimAntics::Utils::VMLotDemolitionScope::Active(VM) && !objm->Decoded)
        throw std::runtime_error("Converter cannot prepare an undecoded house");

    markOpen(LotOpenPhase::ResolveDefinitions, static_cast<uint32_t>(objm->ObjectData.size()));
    // C#: builds an (unused) OBJMResource from objt.Entries[objt.OriginalID - 1].
    if (objt->OriginalID >= 1 && objt->OriginalID - 1 < (int)objt->Entries.size()) {
        auto& entr = objt->Entries[objt->OriginalID - 1];
        (void)FSO::Content::Content::Get()->WorldObjects->Get(entr.GUID, false);
    }

    std::vector<const OBJM::MappedObject*> normalObjects;
    for (size_t k = 0; k < objm->IDToOBJT.size(); k += 2) {
        // FIX(sims): IDToOBJT is a list of (objectID, OBJT TypeID) pairs. FreeSims indexed the
        // OBJT table with the object ID (IDToOBJT[k] - 1) instead of the paired TypeID, so most TS1
        // objects got no GUID (and in C# threw out-of-range). Verified on House02: 388/388 resolve.
        if (k + 1 >= objm->IDToOBJT.size()) break;
        auto it = objm->ObjectData.find(objm->IDToOBJT[k]);
        if (objm->IDToOBJT[k] != 0 && it != objm->ObjectData.end()) {
            uint16_t typeID = objm->IDToOBJT[k + 1];
            const OBJTEntry* entry = nullptr;
            for (auto& e : objt->Entries) if (e.TypeID == typeID) { entry = &e; break; }
            if (entry == nullptr) continue;
            it->second.Name = entry->Name;
            it->second.GUID = entry->GUID;
            if (entry->OBJDType == OBJDType::Normal && entry->GUID != 0 && entry->GUID != UINT32_MAX)
                normalObjects.push_back(&it->second);
        }
    }

    std::vector<uint16_t> objFlrs[2];
    bool hasFlr[2];
    {
        ARRY* a3 = iff->Get<ARRY>(3);
        ARRY* a103 = iff->Get<ARRY>(103);
        std::vector<uint8_t> d3, d103;
        if (a3) d3 = a3->TransposeData();
        if (a103) d103 = a103->TransposeData();
        hasFlr[0] = DecodeObjID(a3 ? &d3 : nullptr, objFlrs[0]);
        hasFlr[1] = DecodeObjID(a103 ? &d103 : nullptr, objFlrs[1]);
    }
    for (int flr = 0; flr < 2; flr++) {
        auto& objs = objFlrs[flr];
        if (!hasFlr[flr]) {
            continue;
        }
        for (size_t i = 0; i < objs.size(); i++) {
            uint16_t obj = objs[i];
            if (obj != 0) {
                int x2 = (int)(i % 64);
                int y = (int)(i / 64);
                auto it = objm->ObjectData.find(obj);
                if (it != objm->ObjectData.end()) {
                    it->second.ArryX = x2;
                    it->second.ArryY = y;
                    it->second.ArryLevel = flr + 1;
                }
            }
        }
    }
    PrepareClassicGuestReplacements(*objm, *iff, *VM, savedPath);
    // A placed object omitted during loading would be lost on the next save.
    // ARRY can establish placement even when the old house has no decoded OBJM position.
    auto definitions = FSO::Content::Content::Get()->WorldObjects.get();
    for (const auto* object : normalObjects) {
        const auto& inst = object->Instance;
        const bool placedInRecord = inst && inst->Level >= 1 && inst->Level <= 2 &&
            inst->X >= 0 && inst->X < size * 16 && inst->Y >= 0 && inst->Y < size * 16;
        const bool placedInGrid = object->ArryLevel > 0 && object->ArryX < size && object->ArryY < size;
        if ((placedInRecord || placedInGrid) && !definitions->Get(object->GUID, false)) {
            char guid[9];
            snprintf(guid, sizeof guid, "%08X", unsigned(object->GUID));
            throw std::runtime_error("Missing lot object \"" + object->Name + "\" (GUID " + guid +
                                     "). Reinstall its game content and reopen the lot.");
        }
    }
    if (getenv("WA_DEBUG") && objm->Decoded) {
        // TS1(sims): compare the saved positions with the ARRY#3/#103 object grid.
        int agree = 0, disagree = 0, out = 0;
        for (auto& kv : objm->ObjectData) {
            auto& mo = kv.second;
            if (!mo.Instance || mo.ArryX == 0) continue;
            if (mo.Instance->X == -16) { out++; continue; }
            if (mo.Instance->X / 16 == mo.ArryX && mo.Instance->Y / 16 == mo.ArryY && mo.Instance->Level == mo.ArryLevel) agree++;
            else { disagree++; if (disagree <= 5) printf("WA: pos mismatch %s: obj (%d,%d,L%d) arry (%d,%d,L%d)\n", mo.Name.c_str(), mo.Instance->X, mo.Instance->Y, mo.Instance->Level, mo.ArryX, mo.ArryY, mo.ArryLevel); }
        }
        printf("WA: saved position vs ARRY grid: %d agree, %d disagree, %d out of world\n", agree, disagree, out);
    }
    // A marker-only legacy candidate must never enter the heuristic path:
    // that path runs Init before the native execution graph can be validated.
    if (iff->HasChunkType<ODHI>() && (!objm->Decoded || getenv("WA_NO_RESTORE")))
        throw std::runtime_error("native checkpoint requires a decoded ObjM graph");
    const bool stockEditor = stockPublicEditor && !getenv("WA_NO_RESTORE") && PrepareStockPublicEditor(*objm, *iff, *VM);
    // TS1(sims): keep the saved object ids free for the saved objects (see VM::ReservedObjectIDs).
    if (objm->Decoded) for (auto& kv : objm->ObjectData) if (kv.first > 0) VM->ReservedObjectIDs.insert((int16_t)kv.first);
    for (const auto& [id, guid] : objm->ClassicAbsentPublicActors) VM->ReservedObjectIDs.insert(int16_t(id));
    auto content = FSO::Content::Content::Get();
    // DVD global-definition candidates have nonzero Global and type 7 or 12,
    // including gift tokens. Content supplies that classification. Keep the
    // old fixed fallback only for callers without a populated TS1 index.
    std::unordered_set<uint32_t> controllers(ControllerObjects);
    if (!content->WorldObjects->ControllerObjects.empty())
        controllers = std::unordered_set<uint32_t>(content->WorldObjects->ControllerObjects.begin(), content->WorldObjects->ControllerObjects.end());
    // FIX(sims): created before the lot objects, as FreeSO (a phone's init links it to the Phone Line controller), except
    // the few whose init needs the lot's own objects (IsLateController), created after them below.
    const bool hasCheckpoint = iff->HasChunkType<ODHI>();
    // v7 captures every live persistent instance. Keep new controller births
    // outside validation of that graph. Residential reopen bootstraps missing
    // definitions after Restore; legacy/classic files still bootstrap here.
    // The complete body and its exact ObjM identity domain are validated by
    // Restore before publishing execution state; a malformed v7 must fail load.
    bool completeNativeSnapshot = false;
    bool restoreHeadLook = !hasCheckpoint;
    if (hasCheckpoint) {
        const auto snapshots = iff->List<ODHI>();
        if (snapshots.size() != 1 || snapshots.front()->ChunkID != 1)
            throw std::runtime_error("Interaction checkpoint: ambiguous ODHI");
        st::Reader header(snapshots.front()->Data);
        const auto snapshotVersion = header.u32();
        if (snapshotVersion >= 7 && snapshotVersion <= Engine::Utils::VMTS1InteractionCheckpoint::CurrentVersion) {
            if (!objm->Decoded || header.u32() != objm->SourceSignature)
                throw std::runtime_error("Interaction checkpoint: ObjM changed since capture");
            completeNativeSnapshot = true;
            restoreHeadLook = snapshotVersion >= Engine::Utils::VMTS1InteractionCheckpoint::HeadLookProjectionVersion;
        }
    }
    markOpen(LotOpenPhase::BuildGraph, static_cast<uint32_t>(normalObjects.size()));
    const auto orderedControllers = content->WorldObjects->ControllerObjects.empty()
        ? std::vector<uint32_t>(ControllerObjects.begin(), ControllerObjects.end())
        : content->WorldObjects->ControllerObjects;
    std::map<uint32_t, std::vector<VMEntity*>> savedControllers;
    std::unordered_set<uint32_t> savedControllerResources;
    auto initControllers = [&](std::optional<bool> late) {
        if (completeNativeSnapshot || FSO::SimAntics::Utils::VMLotDemolitionScope::Active(VM)) return;
        for (uint32_t guid : orderedControllers) {
            if (late && IsLateController(guid) != *late) continue;
            auto saved = savedControllers.find(guid);
            if (saved != savedControllers.end()) {
                continue; // exact saved controllers were prepared with the saved graph
            }
            if (savedControllerResources.count(guid)) continue; // saved under another part of its group
            // The DVD's global bootstrap is not filtered by lot zoning.
            // Authored Init/Main trees decide whether a controller acts here.
            // An earlier Init may already have created this definition.
            EnsureTS1Controller(*VM, guid);
        }
    };
    std::vector<std::pair<VMEntity*, OBJM::MappedObject*>> ents;
    int dbgTotal=0,dbgNoRes=0,dbgMasterSkip=0,dbgCreated=0,dbgPlaceFail=0,dbgNoArry=0; bool dbg = getenv("WA_DEBUG")!=nullptr;
    auto placeGridContainers = [&]() {
        for (auto& ent : ents) {
            OBJM::MappedObject* obj2 = ent.second;
            if (ent.first->Position() == LotTilePos::OUT_OF_WORLD && obj2->ContainerID != 0 && obj2->ArryX != 0 && obj2->ArryY != 0) {
                Direction dir = (Direction)(1 << obj2->Direction);
                auto position = LotTilePos::FromBigTile((int16_t)obj2->ArryX, (int16_t)obj2->ArryY, (int8_t)obj2->ArryLevel);
                ent.first->SetPosition(position, dir, VM->Context);
            }
        }
    };
    if (objm->Decoded) {
        // A decoded record is one persistent part, even when other records have
        // the same GUID. Creating its master here collapses repeated GUID IDs
        // and may instantiate static siblings twice. Allocate all exact parts
        // first, then bind the classic groups before init and placement.
        enum Phase { Early, Ordinary, Late };
        struct SavedPart {
            int16_t id;
            OBJM::MappedObject* mapped;
            FSO::Content::GameObject* definition;
            FSO::Content::GameObject* master;
            uint32_t controller;
            int32_t lead;
        };
        std::vector<SavedPart> savedParts;
        std::map<int32_t, uint32_t> groupController;
        auto* hood = Engine::Utils::VMTS1Neighbourhood::Provider();
        const auto* residents = VM->TS1 && hood && !savedPath.empty()
            ? hood->GetFamilyForHouse(VM->GetGlobalValue(10)) : nullptr;
        std::set<std::string> missingResidentFiles;
        bool missingResidentHead = false;
        for (auto& kv : objm->ObjectData) {
            auto& mapped = kv.second;
            const auto& inst = mapped.Instance;
            if (!inst || !inst->OBJT) continue;
            auto definition = content->WorldObjects->Get(inst->OBJT->GUID, false);
            if (!definition) {
                if (inst->HasMultitileData) throw std::runtime_error("ObjM: missing group part " + std::to_string(kv.first));
                const auto guid = inst->OBJT->GUID;
                if (residents && inst->HasPersonData && inst->OBJT->OBJDType == OBJDType::Person &&
                    std::find(residents->FamilyGUIDs.begin(), residents->FamilyGUIDs.end(), guid) !=
                        residents->FamilyGUIDs.end()) {
                    missingResidentHead |= mapped.ArryLevel > 0 && mapped.ArryX < size && mapped.ArryY < size;
                    int16_t neighborID = 0;
                    const auto* neighbor = hood->GetNeighborIDForGUID(guid, neighborID)
                        ? hood->GetNeighborByID(neighborID) : nullptr;
                    const auto name = neighbor ? FSO::Content::ToLowerInvariant(neighbor->Name) : std::string{};
                    if (name.size() == 9 && name.compare(0, 4, "user") == 0 &&
                        std::all_of(name.begin() + 4, name.end(), [](char c) { return c >= '0' && c <= '9'; })) {
                        missingResidentFiles.insert(FSO::Content::TS1::TS1CharacterFiles::FileNameFor(name));
                    } else {
                        char key[14];
                        std::snprintf(key, sizeof key, "GUID %08X", unsigned(guid));
                        missingResidentFiles.insert(key);
                    }
                }
                continue; // placed missing content was rejected above
            }
            if (kv.first <= 0 || kv.first > 32767) throw std::runtime_error("ObjM: invalid saved object ID");
            const bool outside = inst->X == -16 && inst->Y == -16;
            if (!outside && (inst->X < -32768 || inst->X > 32767 ||
                inst->Y < -32768 || inst->Y > 32767 ||
                inst->Level < 1 || inst->Level > arch->Stories))
                throw std::runtime_error("ObjM: invalid saved position for object " + std::to_string(kv.first));
            auto master = definition;
            if (definition->OBJ->MasterID != 0) {
                master = nullptr;
                for (auto objd : definition->Resource->List<OBJD>())
                    if (objd->MasterID == definition->OBJ->MasterID && objd->SubIndex < 0) {
                        master = content->WorldObjects->Get(objd->GUID, false); break;
                    }
                if (!master) throw std::runtime_error("ObjM: saved part has no master definition");
            }
            uint32_t global = controllers.count(master->OBJ->GUID) ? master->OBJ->GUID :
                              controllers.count(definition->OBJ->GUID) ? definition->OBJ->GUID : 0;
            const int32_t lead = inst->HasMultitileData && inst->MultitileData.MultitileParentID != 0
                ? inst->MultitileData.MultitileParentID : kv.first;
            if (global) {
                savedControllerResources.insert(global);
                if (controllers.count(definition->OBJ->GUID)) savedControllerResources.insert(definition->OBJ->GUID);
                auto inserted = groupController.emplace(lead, global);
                if (IsLateController(global)) inserted.first->second = global;
            }
            savedParts.push_back({int16_t(kv.first), &mapped, definition, master, global, lead});
        }
        // An unresolved resident at the head of a tile would already fail
        // hierarchy validation. Include every missing resident in that error.
        if (missingResidentHead) {
            std::string names;
            for (const auto& filename : missingResidentFiles) {
                if (!names.empty()) names += ", ";
                names += filename;
            }
            throw MissingResidentFiles(names);
        }
        std::vector<SavedPart> byPhase[3];
        for (auto& part : savedParts) {
            // A CC master can flag just one part as a global. Keep its classic
            // lead and all siblings in the same initialization phase.
            auto owner = groupController.find(part.lead);
            part.controller = owner == groupController.end() ? 0 : owner->second;
            Phase phase = !part.controller ? Ordinary : IsLateController(part.controller) ? Late : Early;
            byPhase[phase].push_back(part);
        }
        // Restore an individual instance for every classic part, including
        // global resources created again by an authored interaction. Each phase
        // publishes its groups before its init trees can inspect membership.
        for (Phase phase : {Early, Ordinary, Late}) {
            const size_t first = ents.size();
            OBJM groupInput;
            for (const auto& part : byPhase[phase]) {
                auto definition = part.definition;
                auto master = part.master;
                auto group = VM->OwnGroup(new Entities::VMMultitileGroup());
                VMEntity* entity;
                if (definition->OBJ->ObjectType == OBJDType::Person) {
                    auto avatar = static_cast<VMAvatar*>(VM->OwnEntity(new VMAvatar(definition)));
                    entity = avatar;
                    if (VM::UseWorld() && VM->Context->Blueprint && avatar->WorldUI)
                        VM->Context->Blueprint->AddAvatar(static_cast<FSO::LotView::Components::AvatarComponent*>(avatar->WorldUI.get()));
                } else {
                    auto component = new FSO::LotView::Components::ObjectComponent(definition);
                    entity = VM->OwnEntity(new VMGameObject(definition, component));
                    if (VM::UseWorld() && VM->Context->Blueprint) VM->Context->Blueprint->AddObject(component);
                }
                if (master != definition) { entity->MasterDefinition = master->OBJ; entity->UseTreeTableOf(master, true); }
                entity->MultitileGroup = group;
                group->AddObject(entity);
                VM->PendingIDsByGUID.clear();
                VM->PendingIDsByGUID[definition->OBJ->GUID] = part.id;
                VM->AddEntity(entity);
                VM->PendingIDsByGUID.clear();
                if (entity->ObjectID != part.id) throw std::runtime_error("ObjM: saved object ID was not retained");
                ents.push_back({entity, part.mapped});
                groupInput.ObjectData[part.id].Instance = part.mapped->Instance;
                if (part.controller) savedControllers[part.controller].push_back(entity);
            }
            for (const auto id : objm->RecordOrder) {
                if (groupInput.ObjectData.count(id))
                    groupInput.RecordOrder.push_back(id);
            }
            FSO::SimAntics::Utils::VMTS1ObjectGroups::Restore(VM, groupInput, {});
            for (size_t i = first; i < ents.size(); ++i) {
                auto entity = ents[i].first;
                if (!entity->Dead) entity->PrepareForRestore(VM->Context);
            }
            for (size_t i = first; i < ents.size(); ++i) {
                const auto& pair = ents[i];
                auto entity = pair.first;
                const auto& inst = *pair.second->Instance;
                // Restoring a snapshot is not a purchase: original houses may
                // contain overlapping objects that PositionValid would reject.
                // Assign the exact saved pose, then publish spatial state without
                // running placement entry point 9 (FreeSO VM.Load/TS1Activator).
                auto dir = Direction(1 << (pair.second->Direction & 7));
                if (entity->Dead) continue;
                const bool outside = inst.X == -16 && inst.Y == -16;
                const auto position = outside ? LotTilePos::OUT_OF_WORLD :
                    LotTilePos(int16_t(inst.X), int16_t(inst.Y), int8_t(inst.Level));
                entity->PrePositionChange(VM->Context);
                entity->SetIndivPosition(position, dir, VM->Context, VMPlacementResult());
            }
            // Publish spatial state only after every saved field and group is
            // installed. PositionChange(true) can still execute dynamic entry8.
        }
    } else {
    initControllers(false);
    for (auto& kv : objm->ObjectData) {
        dbgTotal++;
        OBJM::MappedObject* obj3 = &kv.second;
        if (controllers.count(obj3->GUID)) {
            continue;
        }
        auto res = content->WorldObjects->Get(obj3->GUID, false);
        if (res == nullptr) {
            dbgNoRes++; if (dbg && dbgNoRes<=8) printf("WA: unknown GUID %08X (objid %d)\n", obj3->GUID, kv.first);
            continue;
        }
        OBJD* objd = res->OBJ;
        if (res->OBJ->MasterID != 0) {
            std::vector<OBJD*> allObjs;
            for (auto x : res->Resource->List<OBJD>()) if (x->MasterID == res->OBJ->MasterID) allObjs.push_back(x);
            bool hasLead = std::any_of(allObjs.begin(), allObjs.end(), [](OBJD* x) { return x->MyLeadObject != 0; });
            if ((!hasLead || res->OBJ->MyLeadObject == 0) && (hasLead || res->OBJ->SubIndex != 0)) {
                dbgMasterSkip++;
                continue;
            }
            OBJD* master = nullptr;
            for (auto x : allObjs) if (x->SubIndex < 0) { master = x; break; }
            if (master == nullptr) {
                continue;
            }
            objd = master;
            obj3->GUID = master->GUID;
        }
        (void)objd;
        OBJM::MappedObject* src = obj3;
        while (src != nullptr && src->ParentID != 0) {
            auto pit = objm->ObjectData.find(src->ParentID);
            src = (pit == objm->ObjectData.end()) ? nullptr : &pit->second;
            if (src != nullptr && src->ParentID == 0) {
                obj3->ArryX = src->ArryX;
                obj3->ArryY = src->ArryY;
                obj3->ArryLevel = src->ArryLevel;
            }
        }
        LotTilePos pos = LotTilePos::OUT_OF_WORLD;
        Direction dir2 = (Direction)(1 << (obj3->Direction & 7));
        if (obj3->Instance) {
            // TS1(sims): the parts created for this object take their saved ids.
            auto inst = obj3->Instance;
            int32_t leadId = (inst->HasMultitileData && inst->MultitileData.MultitileParentID != 0) ? inst->MultitileData.MultitileParentID : obj3->ObjectID;
            VM->PendingIDsByGUID.clear();
            if (inst->HasMultitileData) {
                for (auto& pkv : objm->ObjectData) {
                    auto& part = pkv.second;
                    if (!part.Instance || !part.Instance->HasMultitileData || part.Instance->OBJT == nullptr) continue;
                    if (pkv.first == leadId || part.Instance->MultitileData.MultitileParentID == leadId)
                        VM->PendingIDsByGUID[part.Instance->OBJT->GUID] = (int16_t)pkv.first;
                }
            } else if (inst->OBJT != nullptr) {
                VM->PendingIDsByGUID[inst->OBJT->GUID] = (int16_t)obj3->ObjectID;
            }
            // positions: the saved object position (ARRY#3/103 agrees for all but a few entries; see STUBS_autonomy.md)
            if (inst->X != -16 || inst->Y != -16) {
                obj3->ArryX = inst->X / 16;
                obj3->ArryY = inst->Y / 16;
                obj3->ArryLevel = inst->Level;
            }
        }
        auto nobj2 = VM->Context->CreateObjectInstance(obj3->GUID, pos, dir2, true);
        VM->PendingIDsByGUID.clear();
        if (nobj2 != nullptr && nobj2->Objects.size() != 0) {
            dbgCreated++;
            if (obj3->ContainerID == 0 && obj3->ArryX != 0 && obj3->ArryY != 0) {
                nobj2->BaseObject()->SetPosition(LotTilePos::FromBigTile((int16_t)obj3->ArryX, (int16_t)obj3->ArryY, (int8_t)obj3->ArryLevel), dir2, VM->Context);
                if (nobj2->BaseObject()->Position() == LotTilePos::OUT_OF_WORLD) { dbgPlaceFail++; if (dbg && dbgPlaceFail<=10) printf("WA: place failed %s at (%d,%d,L%d) dir %d\n", nobj2->BaseObject()->ToString().c_str(), obj3->ArryX, obj3->ArryY, obj3->ArryLevel, obj3->Direction); }
            } else { dbgNoArry++; if (dbg && dbgNoArry<=8) printf("WA: no arry pos %s (container %d, x %d y %d)\n", nobj2->BaseObject()->ToString().c_str(), obj3->ContainerID, obj3->ArryX, obj3->ArryY); }
            ents.push_back(std::make_pair(nobj2->BaseObject(), obj3));
        }
    }
    }
    if (dbg) printf("WA: mapped %d, unknownGUID %d, masterSkip %d, created %d, placeFail %d, noArryPos %d\n", dbgTotal, dbgNoRes, dbgMasterSkip, dbgCreated, dbgPlaceFail, dbgNoArry);
    if (!objm->Decoded) { placeGridContainers(); initControllers(true); }
    // Loading either a decoded snapshot or a legacy fallback is not user
    // placement. Entry11 remains owned by actual placement/purchase consumers.
    if (!stockEditor) VM->ReservedObjectIDs.clear(); // TS1(sims)
    const bool restoreSaved = objm->Decoded && !getenv("WA_NO_RESTORE");
    markOpen(LotOpenPhase::RestoreObjects, restoreSaved);
    if (VM->TS1 && !restoreSaved) VM->EstablishTS1ObjectManagerOrderFromClassic(*objm);
    if (restoreSaved) {
        RestoreSavedState(objm, restoreHeadLook);
        VM->ReservedObjectIDs.clear();
        // Only absent controllers are new instances; their normal init can now
        // inspect the complete saved state, slots and spatial publication.
        // Original 442bdf walks the definition order after the saved instances
        // exist. No later phase is needed for the Vacation NPC controller.
        if (content->WorldObjects->ControllerObjects.empty()) {
            initControllers(false);
            initControllers(true);
        } else {
            initControllers(std::nullopt);
        }
    }
    // Optional private instance names: old houses without ODHN keep their
    // classic behavior. Reject duplicates or mismatches before applying any name.
    auto savedNames = iff->List<ODHN>();
    if (!savedNames.empty()) {
        if (savedNames.size() != 1 || savedNames.front()->ChunkID != 1 || !objm->Decoded)
            throw std::runtime_error("ODHN: invalid name supplement");
        FSO::SimAntics::Utils::VMTS1ObjectNames::Restore(VM, *savedNames.front(), objm->SourceSignature);
    }
    // Classic saves already contain BHAV stacks, queues and object uses.
    // Convert them before the first tick; ODHI retains its exact native route.
    if (objm->Decoded && !hasCheckpoint && !deferInteractionRestore && !getenv("WA_NO_RESTORE"))
        Engine::Utils::VMTS1InteractionCheckpoint::RestoreClassic(*VM, *iff);
    LastRestore.MissingPublicEditorObjects = stockEditor;
    arch->SignalRedraw();
    if (VM->Context->World != nullptr) VM->Context->World->InitBlueprint(BlueprintPtr);
    arch->Tick();
    if (hasCheckpoint && !deferInteractionRestore) {
        Engine::Utils::VMTS1InteractionCheckpoint::Restore(*VM, *iff);
        VM->ApplyTS1FreeWillPreference(VM->FreeWillEnabled);
    }
    if (!deferInteractionRestore && objm->Decoded && !getenv("WA_NO_RESTORE"))
        RunTS1LoadCallbacks(VM, false, hasCheckpoint, iff);
    markOpen(LotOpenPhase::Activated, static_cast<uint32_t>(VM->Entities.size()));
    return BlueprintPtr;
}

// DVD demolition discards these older off-lot instances as well as the
// occupants. The GUIDs identify specific retired definitions in stock saves.
static bool IsRetiredClassicDemolitionObject(const OBJTEntry& type) {
    if (type.OBJDType == OBJDType::SimType) return type.GUID == 0xfe880ff9; // Clown Catchers Plugin
    if (type.OBJDType != OBJDType::GiftToken) return false;
    static constexpr uint32_t retiredTokens[] = {
        0x5736e422, 0x14dce3d2, 0xa90ee43d, 0x954de432, // painting tokens
        0x498fb6da, 0x492bfed7, 0x4ac1ae4a, 0x4a6ed170  // seed tokens
    };
    return std::find(std::begin(retiredTokens), std::end(retiredTokens), type.GUID) != std::end(retiredTokens);
}

// A classic lot may point at household actors whose character definitions
// belong to another import. Prove the records are physically isolated before
// allowing the quiet demolition load to omit them from the persistable lot.
static std::unordered_set<int16_t> MissingClassicDemolitionInstances(VM& vm, const OBJM& objects) {
    const auto* house=objects.ChunkParent;
    if (!FSO::SimAntics::Utils::VMLotDemolitionScope::Active(&vm) || !house || !objects.Decoded ||
        house->HasChunkType<ODHI>() || house->HasChunkType<ODHN>() || house->HasChunkType<GTAB>()) return {};

    constexpr auto container = size_t(VMStackObjectVariable::ContainerId);
    constexpr auto parent = size_t(VMStackObjectVariable::ParentId);
    constexpr auto movement = size_t(VMStackObjectVariable::MovementFlags);
    std::unordered_set<int32_t> incoming;
    for (const auto& [id, mapped] : objects.ObjectData) {
        const auto& instance=mapped.Instance;
        if (!instance || instance->ObjectData.size() <= movement) return {};
        incoming.insert(instance->ObjectData[container]);
        incoming.insert(instance->ObjectData[parent]);
        incoming.insert(instance->LinkedSlot.ObjectID);
        if (instance->HasMultitileData) incoming.insert(instance->MultitileData.MultitileParentID);
        for (const auto& slot : instance->Slots) incoming.insert(slot.ObjectID);
    }

    auto& definitions=*FSO::Content::Content::Get()->WorldObjects;
    const auto* architecture=vm.Context->Architecture();
    std::unordered_set<int16_t> result;
    for (const auto& [id, mapped] : objects.ObjectData) {
        const auto& instance=*mapped.Instance;
        if (id<=0 || id>32767 || vm.GetObjectById(int16_t(id)) || incoming.count(id) ||
            !instance.OBJT || !instance.OBJT->GUID || instance.HasMultitileData || instance.ObjectData[container] ||
            instance.ObjectData[parent] || instance.LinkedSlot.ObjectID ||
            std::any_of(instance.Slots.begin(), instance.Slots.end(), [](const auto& slot){return slot.ObjectID!=0;}) ||
            definitions.Get(instance.OBJT->GUID,false)) continue;
        const bool isolatedAvatar = instance.OBJT->OBJDType==OBJDType::Person && instance.HasPersonData &&
            mapped.ArryLevel && instance.Level==mapped.ArryLevel && instance.X>=0 && instance.Y>=0 &&
            instance.X/16==mapped.ArryX && instance.Y/16==mapped.ArryY;
        // Some off-lot instances have legacy heads in ARRY padding outside
        // the playable map. An in-map head still requires normal ownership.
        const bool noPlayableTile = !mapped.ArryLevel ||
            (architecture && (mapped.ArryX>=architecture->Width || mapped.ArryY>=architecture->Height));
        const bool retiredOffLotObject = !instance.HasPersonData && noPlayableTile &&
            instance.X==-16 && instance.Y==-16 &&
            !(instance.ObjectData[movement] & int(VMMovementFlags::StaysAfterEvict)) &&
            IsRetiredClassicDemolitionObject(*instance.OBJT);
        if (isolatedAvatar || retiredOffLotObject) result.insert(int16_t(id));
    }
    return result;
}

static void RestoreClassicAvatarDress(VMAvatar& avatar, const OBJMPerson& person, bool vacation) {
    auto* content = FSO::Content::Content::Get();
    if (vacation) {
        Engine::Utils::VMTS1Travel::WearCurrentOutfit(&avatar);
    } else if (!person.Body.empty() && !person.BodyTex.empty()) {
        const auto savedBody = person.Body + "," + person.BodyTex;
        const auto& wardrobe = avatar.TS1Appearance.Raw;
        using FSO::Content::ToLowerInvariant;
        if ((wardrobe.size() < 2 || ToLowerInvariant(savedBody) != ToLowerInvariant(wardrobe[1])) &&
            content->AvatarAppearances->Get(person.Body)) {
            const auto outfit = Engine::VMSuitProvider::RegisterTS1Outfit(savedBody, wardrobe);
            if (outfit) avatar.BodyOutfit(outfit);
        }
    }
    for (const auto& accessory : person.Accessories) {
        if (accessory.Name.empty() || !avatar.BoundAppearances.insert(accessory.Name).second) continue;
        if (avatar.UseWorld && avatar.Avatar)
            avatar.Avatar->AddAccessory(content->AvatarAppearances->Get(accessory.Name));
    }
}

// Restore exact persistent object fields and containment before publishing any
// consumer. Classic stacks are converted afterwards; ODHI keeps full state.
void VMWorldActivator::RestoreSavedState(OBJM* objm, bool restoreHeadLook) {
    LastRestore = RestoreStats();
    const auto* importedGUIDs = objm->ChunkParent ? objm->ChunkParent->Get<GTAB>(1) : nullptr;
    auto* hood = FSO::SimAntics::Engine::Utils::VMTS1Neighbourhood::Provider();
    auto ctx = VM->Context;
    const bool hasCheckpoint = objm->ChunkParent && objm->ChunkParent->HasChunkType<ODHI>();
    const bool classicVacation = VM->TS1 && !hasCheckpoint && hood && hood->GameState.ResumeClassicVisit &&
        Engine::Utils::VMTS1Travel::IsVacationLot(VM->GetGlobalValue(10));
    std::unique_ptr<Engine::VMTS1HierarchyState> sourceHierarchy;
    std::unique_ptr<Engine::Utils::VMTS1HierarchyPersistence::PublicationScope> hierarchyPublication;
    std::unordered_set<int16_t> demolishedInstances;
    if(VM->TS1){
        using Persistence = Engine::Utils::VMTS1HierarchyPersistence;
        const auto source = hasCheckpoint ? Persistence::TileHeadSource::NativeCheckpoint : Persistence::TileHeadSource::ClassicLot;
        if (!hasCheckpoint) demolishedInstances=MissingClassicDemolitionInstances(*VM,*objm);
        sourceHierarchy=std::make_unique<Engine::VMTS1HierarchyState>(
            Persistence::Stage(*VM,*objm,true,source,demolishedInstances));
        VM->EstablishTS1ObjectManagerOrderFromClassic(*objm,demolishedInstances);
        VM->TS1BuildBuyLocks.clear();
        for (const auto id : objm->BuildBuyLocks) {
            const auto saved = objm->ObjectData.find(id);
            auto* owner = VM->GetObjectById(id);
            if (saved != objm->ObjectData.end() && !objm->ClassicGuestReplacements.count(id) &&
                owner && !owner->Dead && !owner->GhostImage && owner->Object && owner->Object->OBJ &&
                saved->second.GUID == owner->Object->OBJ->GUID)
                VM->TS1BuildBuyLocks.push_back(id);
        }
        hierarchyPublication=std::make_unique<Engine::Utils::VMTS1HierarchyPersistence::PublicationScope>(*ctx);
    }
    // Identity, pose and room are installed/derived by this loader. All other
    // persistent fields, including flags/placement/slot policy, precede spatial
    // consumers. Both pins restore ObjectData rather than rerun Init to get it.
    static const int derived[] = {
        int(VMStackObjectVariable::Direction), int(VMStackObjectVariable::ContainerId),
        int(VMStackObjectVariable::SlotNumber), int(VMStackObjectVariable::ObjectId),
        int(VMStackObjectVariable::Room) };
    auto isDerived = [&](int i) { return std::find(std::begin(derived),std::end(derived),i)!=std::end(derived); };
    for (auto& kv : objm->ObjectData) {
        auto& mo = kv.second;
        if (!mo.Instance || mo.Instance->OBJT == nullptr) continue;
        auto& inst = *mo.Instance;
        auto ent = VM->GetObjectById((int16_t)kv.first);
        if (ent == nullptr || ent->Dead || ent->Object->OBJ->GUID != inst.OBJT->GUID) { LastRestore.Missing++; continue; }
        auto ava = dynamic_cast<VMAvatar*>(ent);
        auto gobj = dynamic_cast<VMGameObject*>(ent);
        LastRestore.Objects++;
        for (size_t i = 0; i < inst.Attributes.size(); i++) ent->SetAttribute((int32_t)i, inst.Attributes[i]);
        for (int i = 0; i < (int)inst.ObjectData.size() && i < (int)ent->ObjectData.size(); i++) {
            if (isDerived(i)) continue;
            if (i == int(VMStackObjectVariable::Category)) ent->SetValue(VMStackObjectVariable::Category, inst.ObjectData[i]);
            else ent->ObjectData[i] = inst.ObjectData[i];
        }
        if(VMContext::EventEnvironmentObjects)VM->Context->MarkEnvironmentObject(ent->ObjectID);
        if (gobj != nullptr) {
            for (size_t i = 0; i < inst.DynamicSpriteFlags.size() && i < 128; i++) ent->SetDynamicSpriteFlag((uint16_t)i, inst.DynamicSpriteFlags[i] != 0);
            gobj->RefreshGraphic();
        }
        for (auto& rel : inst.Relationships) {
            std::vector<int16_t> values;
            for (auto v : rel.Values) values.push_back((int16_t)v);
            ent->MeToObject[(uint16_t)rel.TargetID] = values;
        }

        if (ava != nullptr && inst.HasPersonData) {
            LastRestore.Persons++;
            auto& person = inst.PersonData;
            // Loading is a data installation, not an action: money setters
            // emit headlines and the display setter does not store its word.
            // Imported families keep their old neighbor numbers in ObjM.
            // Their current neighborhood owns the identity used for relationships and saves.
            constexpr auto neighborWord = FSO::SimAntics::Engine::Utils::VMTS1Neighbourhood::PD_NEIGHBOR_ID;
            int16_t neighbor = 0;
            const auto guid = ava->Object->OBJ->GUID;
            if (importedGUIDs && importedGUIDs->HasTarget(guid) && hood &&
                person.PersonData.size() > neighborWord && hood->GetNeighborIDForGUID(guid, neighbor)) {
                person.PersonData[neighborWord] = neighbor;
                const auto* resident = hood->GetNeighborByID(neighbor);
                constexpr auto familyWord = FSO::Content::TS1::TS1NeighborhoodProvider::PERSON_FAMILY_NUMBER;
                if (resident && person.PersonData.size()>familyWord && resident->PersonData.size()>familyWord)
                    person.PersonData[familyWord] = resident->PersonData[familyWord];
            }
            ava->RestorePersonData(person.PersonData, person.MotiveData, person.MotiveDataOld);
            // The decoded loader already restored this exact pose, including
            // OUT_OF_WORLD. Runtime continuation may supersede it after load.
            if (ava->Position() != LotTilePos::OUT_OF_WORLD) LastRestore.PersonsPlaced++;
        }
    }
    // Finish visual/body metadata from the loaded values, without authored
    // Init or motive/neighbor defaults. No gameplay tick runs in this pass.
    for (const auto& saved : objm->ObjectData) {
        auto entity = VM->GetObjectById(int16_t(saved.first));
        if (!entity || entity->Dead) continue;
        entity->FinishRestore(ctx);
        // FinishRestore sets the wardrobe defaults. The saved display outfit
        // and already-mounted animation accessories belong to the instance.
        const auto* instance = saved.second.Instance.get();
        if (VM->TS1 && instance && instance->HasPersonData && instance->OBJT &&
            instance->OBJT->GUID == entity->Object->OBJ->GUID) {
            if (auto* avatar = dynamic_cast<VMAvatar*>(entity)) {
                if (!hasCheckpoint) RestoreClassicAvatarDress(*avatar, instance->PersonData, classicVacation);
                if (restoreHeadLook && avatar->Avatar) {
                    const auto* values = instance->PersonData.FirstFloats;
                    if (std::all_of(values, values + 6, [](float value) { return std::isfinite(value); })) {
                        auto& look = avatar->Avatar->TS1HeadSeek;
                        look.HeadDirection = std::clamp(values[0], 0.f, 8.f);
                        look.TargetDirection = std::clamp(values[1], 0.f, 8.f);
                        look.Yaw = std::clamp(values[2], -1.5f, 1.5f);
                        look.Target = {values[5], values[4], values[3]};
                    }
                }
            }
        }
    }
    std::set<VMEntity*> detached;
    if(sourceHierarchy){
        // Source0 siblings may share a physical owner/slot. Replaying physical
        // PlaceInSlot one sibling at a time would reject the second occupant.
        auto prepared=*sourceHierarchy;
        ctx->TS1PublishHierarchy(std::move(prepared));
        for(const auto& record:sourceHierarchy->Records)if(record.second.RawContainer)++LastRestore.Contained;
    } else {
    // Validate the saved containment graph before publishing any slot link.
    // Native runtime restoration follows later; this does not execute actions.
    std::set<std::pair<int32_t, int32_t>> occupiedSlots;
    for (const auto& kv : objm->ObjectData) {
        const auto& mo = kv.second;
        if (!mo.Instance || mo.ContainerID == 0) continue;
        auto ent = VM->GetObjectById(int16_t(kv.first));
        if (!ent || ent->Dead) continue;
        auto container = VM->GetObjectById(int16_t(mo.ContainerID));
        if (!container || container->Dead || mo.ContainerSlot < 0 || mo.ContainerSlot >= container->TotalSlots())
            throw std::runtime_error("ObjM: invalid saved container or slot");
        if (!occupiedSlots.emplace(mo.ContainerID, mo.ContainerSlot).second)
            throw std::runtime_error("ObjM: duplicate saved container slot");
        std::set<int32_t> chain{kv.first};
        int32_t next = mo.ContainerID;
        while (next != 0) {
            if (!chain.insert(next).second) throw std::runtime_error("ObjM: cyclic saved containment");
            auto parent = objm->ObjectData.find(next);
            if (parent == objm->ObjectData.end() || !parent->second.Instance)
                throw std::runtime_error("ObjM: missing saved container record");
            next = parent->second.ContainerID;
        }
    }
    // Init may have linked a saved entity to a different slot or populated
    // its slots. Detach those links before publishing the validated snapshot;
    // merely comparing Container would miss a wrong slot in the same object.
    auto detach = [&](VMEntity* entity) {
        if (entity && entity->Container && detached.insert(entity).second)
            entity->PrePositionChange(ctx);
    };
    for (const auto& kv : objm->ObjectData) {
        if (!kv.second.Instance) continue;
        auto entity = VM->GetObjectById(int16_t(kv.first));
        if (!entity || entity->Dead) continue;
        for (int slot = 0; slot < entity->TotalSlots(); ++slot) detach(entity->GetSlot(slot));
        detach(entity);
    }
    // Link the complete graph before publishing any root. PlaceInSlot(false)
    // installs references/pose without PositionChange; entry8 on a parent must
    // already see every saved child, including an avatar occupying furniture.
    std::set<int32_t> bound;
    std::function<void(int32_t)> bind = [&](int32_t id) {
        if (bound.count(id)) return;
        const auto& mapped = objm->ObjectData.at(id);
        auto entity = VM->GetObjectById(int16_t(id));
        if (!mapped.Instance || !entity || entity->Dead) { bound.insert(id); return; }
        if (mapped.ContainerID != 0) {
            bind(mapped.ContainerID);
            auto container = VM->GetObjectById(int16_t(mapped.ContainerID));
            if (!detached.count(entity)) { entity->PrePositionChange(ctx); detached.insert(entity); }
            if (!container->PlaceInSlot(entity, mapped.ContainerSlot, false, ctx))
                throw std::runtime_error("ObjM: saved container slot could not be restored");
            if (entity->Container != container || entity->ContainerSlot != mapped.ContainerSlot)
                throw std::runtime_error("ObjM: restored container slot changed");
            ++LastRestore.Contained;
        }
        bound.insert(id);
    };
    for (const auto& saved : objm->ObjectData) bind(saved.first);
    }
    // Validate any native graph before root PositionChange can execute entry 8.
    // Only old checkpoints require separate legacy purse promotion.
    if (objm->ChunkParent) {
        auto simi=objm->ChunkParent->Get<SIMI>(1);
        if (simi && objm->ChunkParent->HasChunkType<ODHI>()) {
            const bool legacy=Engine::Utils::VMTS1InteractionCheckpoint::PreflightLegacyBudget(*objm->ChunkParent);
            int32_t purse=0;
            Engine::Utils::VMTS1InteractionCheckpoint::Restore(*VM,*objm->ChunkParent,false,true,&purse,true);
            if (VM->TS1 && legacy) {
                Primitives::VMTS1Budget::DaysType days{};
                for (size_t i=0;i<days.size() && i<simi->BudgetDays.size();++i)
                    days[i]=simi->BudgetDays[i].Values();
                Primitives::VMTS1Budget::LoadState(VM,purse,days);
                VM->TS1Budget.LegacyOwnerRestricted=true;
                VM->TS1Budget.LegacyPromoted=true;
            }
        }
    }
    // PositionChange recurses through the complete containment graph. Publish
    // roots only, as VM.Load does in both reference pins, not each child twice.
    for (const auto& saved : objm->ObjectData) {
        auto entity = VM->GetObjectById(int16_t(saved.first));
        if (entity && !entity->Dead && !entity->Container) {
            entity->PositionChange(ctx, true);
        }
    }
    // Init-created entities outside the saved graph were also detached if they
    // occupied a saved slot. Keep their live spatial registration consistent;
    // no saved identity or slot is assigned to such a fresh entity.
    for (auto entity : detached) {
        if (!entity || entity->Dead) continue;
        auto saved = objm->ObjectData.find(entity->ObjectID);
        if (saved == objm->ObjectData.end() || !saved->second.Instance)
            entity->PositionChange(ctx, true);
    }
    // Numeric object bounds are saved model state, separate from registered
    // collision occupancy. Restore after every recursive PositionChange so a
    // parent's later publication cannot overwrite a contained child's cache.
    for (const auto& saved : objm->ObjectData) {
        auto entity = VM->GetObjectById(int16_t(saved.first));
        const auto& instance = saved.second.Instance;
        if (!entity || entity->Dead || entity->GhostImage || !entity->Object || !entity->Object->OBJ ||
            !instance || !instance->OBJT || entity->Object->OBJ->GUID != instance->OBJT->GUID) continue;
        const auto& bounds = instance->Footprint;
        entity->RestoreTS1Footprint(bounds.MinX, bounds.MinY, bounds.MaxX, bounds.MaxY);
    }
    if(sourceHierarchy)ctx->TS1PublishHierarchy(std::move(*sourceHierarchy));
    for (const auto id : demolishedInstances)
        VM->RecordTS1DemolishedIdentity(id,objm->ObjectData.at(id).Instance->OBJT->GUID);
    if (getenv("WA_DEBUG")) printf("WA: restored %d objects (%d persons, %d placed at their saved position, %d interaction objects left fresh), %d contained, %d records without object\n",
        LastRestore.Objects, LastRestore.Persons, LastRestore.PersonsPlaced, LastRestore.Skipped, LastRestore.Contained, LastRestore.Missing);
}

std::vector<bool> VMWorldActivator::ResizeFlags(const std::vector<uint8_t>& flags, int32_t size) {
    if (size >= 64) {
        std::vector<bool> r(flags.size());
        for (size_t i = 0; i < flags.size(); i++) r[i] = (flags[i] & 0x20) == 0;
        return r;
    }
    std::vector<bool> result((size_t)(size * size));
    int iS = 0;
    int iD = 0;
    for (int y = 0; y < 64; y++) {
        if (y >= size) {
            return result;
        }
        for (int x2 = 0; x2 < 64; x2++) {
            if (x2 < size) {
                result[iD++] = (flags[iS] & 0x20) == 0;
            }
            iS++;
        }
    }
    return result;
}

std::vector<FloorTile> VMWorldActivator::ResizeFloors(const std::vector<FloorTile>& floors, int32_t size) {
    if (size >= 64) {
        return floors;
    }
    std::vector<FloorTile> result((size_t)(size * size));
    size_t iS = 0;
    int iD = 0;
    for (int y = 0; y < 64; y++) {
        if (y >= size) {
            return result;
        }
        for (int x = 0; x < 64; x++) {
            if (x < size && iS < floors.size()) {
                result[iD++] = floors[iS];
            }
            iS++;
        }
    }
    return result;
}

std::vector<WallTile> VMWorldActivator::ResizeWalls(const std::vector<WallTile>& walls, int32_t size) {
    if (size >= 64) {
        return walls;
    }
    std::vector<WallTile> result((size_t)(size * size));
    size_t iS = 0;
    int iD = 0;
    for (int y = 0; y < 64; y++) {
        if (y >= size) {
            return result;
        }
        for (int x = 0; x < 64; x++) {
            if (x < size && iS < walls.size()) {
                result[iD++] = walls[iS];
            }
            iS++;
        }
    }
    return result;
}

std::vector<FloorTile> VMWorldActivator::RemapFloors(std::vector<FloorTile> floors, const std::unordered_map<uint16_t, uint16_t>& dict) {
    for (auto& floor : floors) {
        const auto alias = dict.find(floor.Pattern);
        if (alias != dict.end()) floor.Pattern = alias->second;
        else if (FlipRoad && floor.Pattern == 10) floor.Pattern = 11;
        else if (FlipRoad && floor.Pattern == 11) floor.Pattern = 10;
    }
    return floors;
}

std::vector<WallTile> VMWorldActivator::RemapWalls(std::vector<WallTile> walls, const std::unordered_map<uint8_t, uint16_t>& dict, const std::unordered_map<uint16_t, uint16_t>& floorDict) {
    auto tryGet = [](const std::unordered_map<uint8_t, uint16_t>& d, uint16_t key, uint16_t& out) {
        auto it = d.find((uint8_t)key);
        if (it == d.end()) return false;
        out = it->second;
        return true;
    };
    for (size_t i = 0; i < walls.size(); i++) {
        WallTile wall = walls[i];
        uint16_t newID;
        if (wall.BottomLeftPattern != 0 && tryGet(dict, wall.BottomLeftPattern, newID)) {
            walls[i].BottomLeftPattern = newID;
        }
        if (wall.BottomRightPattern != 0 && tryGet(dict, wall.BottomRightPattern, newID)) {
            walls[i].BottomRightPattern = newID;
        }
        if ((wall.Segments & WallSegments::AnyDiag) > 0) {
            if (const auto it = floorDict.find(wall.TopLeftPattern); it != floorDict.end())
                walls[i].TopLeftPattern = it->second;
            if (const auto it = floorDict.find(wall.TopLeftStyle); it != floorDict.end())
                walls[i].TopLeftStyle = it->second;
        } else {
            if (wall.TopLeftPattern != 0 && tryGet(dict, wall.TopLeftPattern, newID)) {
                walls[i].TopLeftPattern = newID;
            }
            if (wall.TopRightPattern != 0 && tryGet(dict, wall.TopRightPattern, newID)) {
                walls[i].TopRightPattern = newID;
            }
        }
    }
    return walls;
}

std::vector<FloorTile> VMWorldActivator::DecodeFloors(const std::vector<uint8_t>& data) {
    std::vector<FloorTile> result(data.size());
    for (size_t i = 0; i < data.size(); i++) result[i].Pattern = data[i];
    return result;
}

std::vector<FloorTile> VMWorldActivator::DecodeAdvFloors(const std::vector<uint8_t>& data) {
    int j = 0;
    std::vector<FloorTile> result(data.size() / 2);
    for (size_t i = 0; i + 1 < data.size(); i += 2) {
        result[j++].Pattern = (uint16_t)(data[i] | (data[i + 1] << 8));
    }
    return result;
}

bool VMWorldActivator::DecodeObjID(const std::vector<uint8_t>* data, std::vector<uint16_t>& result) {
    if (data == nullptr) {
        return false;
    }
    int j = 0;
    result.assign(data->size() / 2, 0);
    for (size_t i = 0; i + 1 < data->size(); i += 2) {
        result[j++] = (uint16_t)((*data)[i] | ((*data)[i + 1] << 8));
    }
    return true;
}

std::vector<WallTile> VMWorldActivator::DecodeWalls(const std::vector<uint8_t>& data) {
    int j = 0;
    std::vector<WallTile> result(data.size() / 8);
    for (size_t i = 0; i + 7 < data.size(); i += 8) {
        WallTile wallTile;
        wallTile.Segments = (WallSegments)data[i];
        wallTile.TopLeftStyle = data[i + 2];
        wallTile.TopRightStyle = data[i + 3];
        wallTile.TopLeftPattern = data[i + 4];
        wallTile.TopRightPattern = data[i + 5];
        wallTile.BottomLeftPattern = data[i + 6];
        wallTile.BottomRightPattern = data[i + 7];
        WallTile tile = wallTile;
        if ((tile.Segments & WallSegments::AnyDiag) == 0) {
            if (!ValidWallStyles.count(tile.TopLeftStyle)) {
                tile.TopLeftStyle = 1;
            }
            if (!ValidWallStyles.count(tile.TopRightStyle)) {
                tile.TopRightStyle = 1;
            }
            if ((tile.Segments & WallSegments::TopLeft) == 0) {
                tile.TopLeftStyle = 0;
            }
            if ((tile.Segments & WallSegments::TopRight) == 0) {
                tile.TopRightStyle = 0;
            }
        }
        result[j++] = tile;
    }
    return result;
}

std::vector<WallTile> VMWorldActivator::DecodeAdvWalls(const std::vector<uint8_t>& data) {
    int j = 0;
    std::vector<WallTile> result(data.size() / 14);
    for (size_t i = 0; i + 13 < data.size(); i += 14) {
        WallTile wallTile;
        wallTile.Segments = (WallSegments)data[i];
        wallTile.TopLeftStyle = (uint16_t)(data[i + 2] | (data[i + 3] << 8));
        wallTile.TopRightStyle = (uint16_t)(data[i + 4] | (data[i + 5] << 8));
        wallTile.TopLeftPattern = (uint16_t)(data[i + 6] | (data[i + 7] << 8));
        wallTile.TopRightPattern = (uint16_t)(data[i + 8] | (data[i + 9] << 8));
        wallTile.BottomLeftPattern = (uint16_t)(data[i + 10] | (data[i + 11] << 8));
        wallTile.BottomRightPattern = (uint16_t)(data[i + 12] | (data[i + 13] << 8));
        WallTile tile = wallTile;
        if ((tile.Segments & WallSegments::AnyDiag) == 0) {
            if (!ValidWallStyles.count(tile.TopLeftStyle)) {
                tile.TopLeftStyle = 1;
            }
            if (!ValidWallStyles.count(tile.TopRightStyle)) {
                tile.TopRightStyle = 1;
            }
            if ((tile.Segments & WallSegments::TopLeft) == 0) {
                tile.TopLeftStyle = 0;
            }
            if ((tile.Segments & WallSegments::TopRight) == 0) {
                tile.TopRightStyle = 0;
            }
        }
        result[j++] = tile;
    }
    return result;
}

static std::string NameBeforeDot(const std::string& name) {
    size_t dot = name.find('.');
    return FSO::Content::ToLowerInvariant((dot == std::string::npos) ? name : name.substr(0, dot));
}

std::unordered_map<uint16_t, uint16_t> VMWorldActivator::BuildFloorDict(const std::vector<WALmEntry>& entries, bool wideIDs) {
    auto& c = FSO::Content::Content::Get()->WorldFloors->DynamicFloorFromID;
    std::unordered_map<uint16_t, uint16_t> result;
    for (auto& entry : entries) {
        auto it = c.find(NameBeforeDot(entry.Name));
        // The DVD indexes by the full saved word for FLRm#1. Global
        // patterns (including roads) never enter the custom-floor table.
        uint16_t id = entry.ID;
        if (wideIDs && !entry.Unknown2.empty()) id |= uint16_t(entry.Unknown2.front()) << 8;
        if (it != c.end() && FSO::Content::WorldFloorProvider::IsSavedFloorAlias(id)) result[id] = it->second;
    }
    return result;
}

std::unordered_map<uint8_t, uint16_t> VMWorldActivator::BuildWallDict(const std::vector<WALmEntry>& entries) {
    auto& c = FSO::Content::Content::Get()->WorldWalls->DynamicWallFromID;
    std::unordered_map<uint8_t, uint16_t> result;
    for (auto& entry : entries) {
        auto it = c.find(NameBeforeDot(entry.Name));
        if (it != c.end()) {
            result[entry.ID] = it->second;
        }
    }
    return result;
}

std::unique_ptr<TerrainComponent> VMWorldActivator::CreateTerrain(int16_t Size) {
    std::unique_ptr<TerrainComponent> terrain(new TerrainComponent(st::Rectangle(1, 1, Size - 2, Size - 2)));
    InitWorldComponent(terrain.get());
    return terrain;
}

VMAvatar* VMWorldActivator::CreateAvatar() {
    auto group = VM->Context->CreateObjectInstance(VMAvatar::TEMPLATE_PERSON, LotTilePos::OUT_OF_WORLD, Direction::NORTH, false);
    return (group == nullptr || group->Objects.empty()) ? nullptr : (VMAvatar*)group->Objects[0];
}

VMAvatar* VMWorldActivator::CreateAvatar(uint32_t guid, XmlCharacter* xml, bool visitor, int16_t id) {
    auto group = VM->Context->CreateObjectInstance(guid, LotTilePos::OUT_OF_WORLD, Direction::NORTH, false);
    if (group == nullptr || group->Objects.empty()) return nullptr;
    VMAvatar* avatar = (VMAvatar*)group->Objects[0];
    avatar->Visitor = visitor;
    VMEntity* mailbox = nullptr;
    for (auto x : VM->Entities) {
        auto g = x->Object->OBJ->GUID;
        if (g == 4010940788u || g == 496355760 || g == 1961361321 || g == 2254071826u) { mailbox = x; break; }
    }
    if (mailbox == nullptr) throw std::runtime_error("Sequence contains no matching element"); // C# First()
    avatar->SetAvatarData(xml);
    LotTilePos pos = mailbox->Position();
    pos.x = (int16_t)(mailbox->Position().x + 1);
    pos.y = (int16_t)(mailbox->Position().y + id);
    avatar->SetPosition(pos, Direction::WEST, VM->Context);
    return avatar;
}

void VMWorldActivator::CreateObject(const XmlHouseDataObject& obj) {
    LotTilePos pos = ((obj.Level == 0) ? LotTilePos::OUT_OF_WORLD : LotTilePos::FromBigTile((int16_t)obj.X, (int16_t)obj.Y, (int8_t)obj.Level));
    auto mojb = VM->Context->CreateObjectInstance(obj.GUIDInt(), pos, obj.Direction(), false);
    if (mojb == nullptr || mojb->Objects.empty()) {
        return;
    }
    VMEntity* nobj = mojb->Objects[0];
    if (obj.Group != 0) {
        for (auto sub : nobj->MultitileGroup->Objects) {
            sub->SetValue(VMStackObjectVariable::GroupID, (int16_t)obj.Group);
        }
    }
    for (size_t i = 0; i < nobj->MultitileGroup->Objects.size(); i++) {
        nobj->MultitileGroup->Objects[i]->ExecuteEntryPoint(11, VM->Context, true);
    }
}

void VMWorldActivator::InitWorldComponent(FSO::LotView::Components::WorldComponent* component) {
    // STUB(3ds): component.Initialize(World.State.Device, World.State)
    component->Initialize(nullptr, nullptr);
}
