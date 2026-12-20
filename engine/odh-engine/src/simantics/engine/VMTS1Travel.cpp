/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// TS1(sims): see VMTS1Travel.h. RequestLotSwitch / VerifyFamily / ActivateFamily / the sim data helpers are
// translated from FreeSO (VMGenericTS1Call ChangeToLotInTemp0, VMTS1LotState); Arrive is new.
#include "files/LoadProgress.h"
#include "simantics/engine/VMTS1Travel.h"
#include "simantics/primitives/VMTS1Budget.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMTS1Neighbourhood.h"
#include "simantics/engine/VMTS1MotiveEffects.h"
#include "simantics/engine/VMTS1PersonDataState.h"
#include "simantics/engine/VMTS1Outfits.h"
#include "simantics/engine/VMSuitProvider.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/model/VMPersonDataVariable.h"
#include "simantics/model/VMMotive.h"
#include "simantics/model/VMBHAVOwnerPair.h"
#include "simantics/primitives/VMFindLocationFor.h"
#include "simantics/utils/VMTS1FamilyLoader.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "content/TS1CharacterFiles.h"
#include "content/TS1FamilyImport.h"
#include "content/TS1NeighbourhoodWriter.h"
#include "content/TS1SimDesc.h"
#include "content/TS1SkinCatalog.h"
#include "content/WorldContentFiles.h"
#include "files/LotRezoneTransaction.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/IffRawFile.h"
#include "files/formats/iff/chunks/NBRS.h"
#include "files/formats/iff/chunks/BHAV.h"
#include "files/formats/iff/chunks/TTAB.h"
#include "files/formats/iff/chunks/FAMI.h"
#include "files/formats/iff/chunks/STR.h"
#include "files/formats/iff/chunks/NGBH.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "vitaboy/content/TS1AvatarProvider.h"
#include <algorithm>
#include <map>
#include <functional>
#include <optional>
#include <random>
#include <set>
#include <cctype>
#include <cstdlib>
#include <cstdio>

namespace FSO { namespace SimAntics { namespace Engine { namespace Utils {

using FSO::Files::Formats::IFF::Chunks::FAMI;
using FSO::Files::Formats::IFF::Chunks::InventoryItem;
using FSO::LotView::Model::LotTilePos;
using FSO::LotView::Model::Direction;
using Model::VMPersonDataVariable;
using Model::VMMotive;

static const VMMotive SimDataMotives[7] = { VMMotive::Bladder, VMMotive::Comfort, VMMotive::Energy, VMMotive::Fun,
                                            VMMotive::Hunger, VMMotive::Hygiene, VMMotive::Social };

static constexpr bool UsesTransferredVisitTime(int house) {
    return VMTS1Travel::IsDowntownLot(house) || VMTS1Travel::IsStudioTownLot(house) ||
        VMTS1Travel::IsMagicTownVisitLot(house);
}

std::vector<InventoryItem>& VMTS1Travel::InitInventory(int16_t neighbour)
{
    return VMTS1Neighbourhood::Provider()->InitInventoryForNID(neighbour);
}

int16_t VMTS1Travel::GetSimData(int16_t neighbour, uint32_t slot, bool* found)
{
    if (found) *found = false;
    auto prov = VMTS1Neighbourhood::Provider();
    auto inv = (prov == nullptr) ? nullptr : prov->GetInventoryByNID(neighbour);
    if (inv == nullptr) return 0;
    for (auto& x : *inv) if (x.Type == (int32_t)SIMDATA_TYPE && x.GUID == slot) { if (found) *found = true; return (int16_t)x.Count; }
    return 0;
}

void VMTS1Travel::SaveSimData(int16_t neighbour, uint32_t slot, int16_t data)
{
    if (VMTS1Neighbourhood::Provider() == nullptr) return;
    auto& inv = InitInventory(neighbour);
    for (auto& x : inv) if (x.Type == (int32_t)SIMDATA_TYPE && x.GUID == slot) { x.Count = (uint16_t)data; return; }
    InventoryItem n; n.Type = (int32_t)SIMDATA_TYPE; n.GUID = slot; n.Count = (uint16_t)data;
    inv.push_back(n);
}

void VMTS1Travel::RemoveSimData(int16_t neighbour, uint32_t slot)
{
    auto prov = VMTS1Neighbourhood::Provider();
    auto inv = (prov == nullptr) ? nullptr : prov->GetInventoryByNID(neighbour);
    if (inv == nullptr) return;
    inv->erase(std::remove_if(inv->begin(), inv->end(), [&](const InventoryItem& x) { return x.Type == (int32_t)SIMDATA_TYPE && x.GUID == slot; }), inv->end());
}

namespace {
int CompanionType(VMTS1Travel::CompanionTrip trip)
{
    return trip == VMTS1Travel::CompanionTrip::Outward ? 1 : 3;
}

uint32_t LegacyCompanionSlot(VMTS1Travel::CompanionTrip trip)
{
    return trip == VMTS1Travel::CompanionTrip::Outward ? 10 : 11;
}

bool IsCompanion(FSO::Content::TS1::TS1NeighborhoodProvider& provider, const InventoryItem& item,
                 VMTS1Travel::CompanionTrip trip)
{
    int16_t neighbour = 0;
    return item.Type == CompanionType(trip) && item.Count > 0 &&
           provider.GetNeighborIDForGUID(item.GUID, neighbour);
}

bool HasNativeCompanionContext(FSO::Content::TS1::TS1NeighborhoodProvider& provider, int16_t traveller)
{
    const auto& state = provider.GameState;
    if (state.ResumeClassicVisit || !state.ActiveFamily) return false;
    const auto* person = provider.GetNeighborByID(traveller);
    if (!person) return false;
    const auto saved = state.SavedVisits.find(int16_t(state.ActiveFamily->ChunkID));
    return saved != state.SavedVisits.end() && saved->second.Caller == person->GUID &&
           state.DowntownSimGUID == person->GUID && state.VisitingHouse == saved->second.House &&
           state.ActiveFamily->ClassicVisitHouse() == 0;
}

auto FindLegacyCompanion(FSO::Content::TS1::TS1NeighborhoodProvider& provider, int16_t traveller,
                         std::vector<InventoryItem>& inventory, VMTS1Travel::CompanionTrip trip)
{
    // Older OpenDollhouse builds stored a neighbour ID in type 2, sharing
    // slots with DVD fame. Slot 12 was never a native companion marker.
    if (HasTS1ArrivalFameLevel(inventory) || !HasNativeCompanionContext(provider, traveller))
        return inventory.end();
    const auto slot = LegacyCompanionSlot(trip);
    return std::find_if(inventory.begin(), inventory.end(),
        [slot](const auto& item) { return item.Type == 2 && item.GUID == slot; });
}

void PromoteLegacyHomeCompanion(FSO::Content::TS1::TS1NeighborhoodProvider& provider, int16_t traveller)
{
    constexpr auto trip = VMTS1Travel::CompanionTrip::Home;
    auto* inventory = provider.GetInventoryByNID(traveller);
    if (!inventory || std::any_of(inventory->begin(), inventory->end(),
        [&](const auto& item) { return IsCompanion(provider, item, trip); })) return;

    const auto legacy = FindLegacyCompanion(provider, traveller, *inventory, trip);
    if (legacy == inventory->end()) return;
    const auto companion = int16_t(legacy->Count);
    const auto* neighbour = companion != traveller ? provider.GetNeighborByID(companion) : nullptr;
    if (!neighbour || !neighbour->GUID) return;

    legacy->Type = CompanionType(trip);
    legacy->GUID = neighbour->GUID;
    legacy->Count = 1;
}

uint32_t CompanionGUID(FSO::Content::TS1::TS1NeighborhoodProvider& provider, int16_t traveller,
                       VMTS1Travel::CompanionTrip trip, bool consume)
{
    auto* inventory = provider.GetInventoryByNID(traveller);
    if (!inventory) return 0;
    const auto marker = std::find_if(inventory->begin(), inventory->end(),
        [&](const auto& item) { return IsCompanion(provider, item, trip); });
    if (marker != inventory->end()) {
        const auto guid = marker->GUID;
        if (consume && --marker->Count == 0) inventory->erase(marker);
        return guid;
    }
    const auto legacy = FindLegacyCompanion(provider, traveller, *inventory, trip);
    if (legacy == inventory->end()) return 0;
    const auto* neighbour = provider.GetNeighborByID(int16_t(legacy->Count));
    const auto guid = neighbour ? neighbour->GUID : 0;
    if (consume) VMTS1Travel::RemoveSimData(traveller, LegacyCompanionSlot(trip));
    return guid;
}

VMAvatar* FindLivePerson(VM* vm, uint32_t guid)
{
    for (auto* entity : vm->Entities) {
        auto* avatar = dynamic_cast<VMAvatar*>(entity);
        if (avatar && !avatar->Dead && !avatar->GhostImage && avatar->Object->OBJ->GUID == guid)
            return avatar;
    }
    return nullptr;
}
} // namespace

bool VMTS1Travel::SetCompanion(int16_t traveller, int16_t companion, CompanionTrip trip)
{
    auto* provider = VMTS1Neighbourhood::Provider();
    const auto* target = provider && companion != traveller ? provider->GetNeighborByID(companion) : nullptr;
    if (!target || !target->GUID) return false;
    auto& inventory = provider->InitInventoryForNID(traveller);
    if (!HasTS1ArrivalFameLevel(inventory) && HasNativeCompanionContext(*provider, traveller))
        RemoveSimData(traveller, LegacyCompanionSlot(trip));
    inventory.erase(std::remove_if(inventory.begin(), inventory.end(), [&](const auto& item) {
        return IsCompanion(*provider, item, trip);
    }), inventory.end());
    InventoryItem marker;
    marker.Type = CompanionType(trip);
    marker.GUID = target->GUID;
    marker.Count = 1;
    inventory.push_back(marker);
    return true;
}

VMAvatar* VMTS1Travel::SpawnCompanion(VM* vm, int16_t traveller, CompanionTrip trip)
{
    auto* provider = VMTS1Neighbourhood::Provider();
    const auto guid = provider ? CompanionGUID(*provider, traveller, trip, true) : 0;
    if (!guid) return nullptr;
    if (auto* avatar = FindLivePerson(vm, guid)) return avatar;
    return CreatePerson(vm, guid);
}

void VMTS1Travel::BindClassicVacationOutfits(VM& vm, const std::vector<uint32_t>& travellers)
{
    auto* provider = VMTS1Neighbourhood::Provider();
    if (!provider) return;
    const auto house = vm.GetGlobalValue(VMTS1Neighbourhood::GLOBAL_CURRENT_HOUSE);
    if (!IsVacationLot(house)) return;
    // VacationPhonePlugin 4128 dresses the family before departure.
    const uint16_t expectedOutfit = house < 43 ? 17 : (house >= 46 && house < 49 ? 2 : 0);
    if (!expectedOutfit) return;
    const bool pending = std::any_of(vm.Entities.begin(), vm.Entities.end(), [](const auto* entity) {
        if (entity->Dead || entity->Object->OBJ->GUID != 0x7465CB76u || !entity->Thread) return false;
        // This is the restored family marker at entry to its arrival
        // program, before any household member is processed by Call 21.
        return std::any_of(entity->Thread->Stack.begin(), entity->Thread->Stack.end(), [&](const auto& frame) {
            return frame && frame->Caller == entity && frame->CodeOwner &&
                frame->CodeOwner->GUID == 0x7465CB76u && frame->Routine &&
                frame->Routine->ID == 4128 && frame->InstructionPointer == 0;
        });
    });
    if (!pending) return;
    for (const auto guid : travellers) {
        auto* avatar = FindLivePerson(&vm, guid);
        if (!avatar) continue;
        const auto nid = avatar->GetPersonData(VMPersonDataVariable::NeighborId);
        const auto* neighbour = provider->GetNeighborByID(nid);
        if (!neighbour || neighbour->GUID != guid) continue;
        if (auto* items = provider->GetInventoryByNID(nid))
            BindTS1ClassicVacationOutfit(*items, expectedOutfit);
    }
}

bool VMTS1Travel::RestoreArrivalEffects(VMAvatar& traveller, TS1ArrivalEffectsContext arrival)
{
    auto* provider = VMTS1Neighbourhood::Provider();
    const auto nid = traveller.GetPersonData(VMPersonDataVariable::NeighborId);
    auto* items = provider ? provider->GetInventoryByNID(nid) : nullptr;
    if (!items) return false;

    if (arrival == TS1ArrivalEffectsContext::VacationReturn) {
        if (const auto* family = provider->GameState.ActiveFamily)
            BindTS1ClassicVacationReturnOutfit(*items, family->FamilyGUIDs.size());
    }

    bool hasMotives = false;
    ApplyTS1ArrivalEffects(*items, [&](uint32_t slot, int16_t value) {
        if (slot < 7) {
            traveller.SetMotiveData(SimDataMotives[slot], value);
            hasMotives = true;
        } else if (slot == 9 || slot == TS1ClassicVacationOutfitKey) {
            traveller.SetPersonData(VMPersonDataVariable::CurrentOutfit, value);
            // The original appearance reacts to the saved suit. The classic
            // family marker has no separate body-change instruction.
            if (slot == TS1ClassicVacationOutfitKey && arrival == TS1ArrivalEffectsContext::VacationFamily)
                WearCurrentOutfit(&traveller);
        } else {
            traveller.SetPersonData(VMPersonDataVariable(TS1ArrivalFameFields[slot - 10]), value);
        }
    }, arrival);
    return hasMotives;
}

void VMTS1Travel::Signal(VM* vm, int32_t evt, int32_t value)
{
    if (vm->OnTS1Event) vm->OnTS1Event(evt, value);
}

void VMTS1Travel::FocusCamera(VM* vm, VMEntity* target, bool automatic)
{
    // Both pinned FreeSO consumers are TS1 + UseWorld. The host owns the
    // renderer and resolves the object synchronously through its existing event.
    if (vm && vm->TS1 && VM::UseWorld() && target && !target->Dead)
        Signal(vm, automatic ? EventAutomaticCameraFocus : EventCameraFocus, target->ObjectID);
}

void VMTS1Travel::ActivateFamily(VM* vm, FAMI* family)
{
    if (family == nullptr) return;
    vm->SetGlobalValue(VMTS1Neighbourhood::GLOBAL_CURRENT_FAMILY, (int16_t)family->ChunkID);
    // TS1(sims): the family's money (globals 13/14, read by Transfer Funds and the UI) comes with it to a
    // visited lot (a Downtown/Vacation/community lot has no resident family, so they were 0: "§0 on arrival").
    auto prov = VMTS1Neighbourhood::Provider();
    if (prov != nullptr) prov->GameState.ActiveFamily = family;
    vm->TS1Budget.LegacyOwnerRestricted = false;
    Primitives::VMTS1Budget::SetBudget(vm, family->Budget);
    ApplyFamilySpells(vm); // FIX(sims)
}

void VMTS1Travel::SelectSim(VM* vm, VMAvatar* avatar)
{
    if (avatar == nullptr) return;
    vm->SetGlobalValue(VMTS1Neighbourhood::GLOBAL_SELECTED_PERSON, avatar->ObjectID);
    Signal(vm, EventSelectedSimChanged, avatar->ObjectID);
}

void VMTS1Travel::KeepSelectedSim(VM* vm)
{
    int16_t sel = vm->GetGlobalValue(VMTS1Neighbourhood::GLOBAL_SELECTED_PERSON);
    if (sel == 0) return;
    auto cur = dynamic_cast<VMAvatar*>(vm->GetObjectById(sel));
    if (cur != nullptr && !cur->Dead) return;
    int16_t family = vm->GetGlobalValue(VMTS1Neighbourhood::GLOBAL_CURRENT_FAMILY);
    if (family > 0) for (auto ent : vm->Entities) {
        auto av = dynamic_cast<VMAvatar*>(ent);
        if (av == nullptr || av->Dead || av->GetPersonData((Model::VMPersonDataVariable)VMTS1Neighbourhood::PD_FAMILY_NUMBER) != family) continue;
        SelectSim(vm, av);
        return;
    }
    vm->SetGlobalValue(VMTS1Neighbourhood::GLOBAL_SELECTED_PERSON, 0);
}

VMAvatar* VMTS1Travel::CreatePerson(VM* vm, uint32_t guid)
{
    if (guid == 0) return nullptr;
    auto group = vm->Context->CreateObjectInstance(guid, LotTilePos::OUT_OF_WORLD, Direction::NORTH, true);
    if (group == nullptr || group->Objects.empty()) return nullptr;
    auto avatar = dynamic_cast<VMAvatar*>(group->Objects[0]);
    if (avatar != nullptr) WearCurrentOutfit(avatar); // FIX(sims)
    return avatar;
}

// FIX(sims): person data 8 "current outfit" (a person suit id) is what the Sim arrives wearing. The Vacation phone
// plugin's 'Go On Vacation - Dress Appropriately' sets it for the whole family before the trip (17 winter for the snow
// lots 40-42, 2 swimwear for the beaches 46-48, 0 everyday); the travellers are created on the vacation lot from their
// neighbour records and always came in their everyday clothes. A Sim without its own winter wear (body string 33,
// characters made before Vacation) takes the first winter outfit of its kind from the clothing collections.
void VMTS1Travel::WearCurrentOutfit(VMAvatar* avatar)
{
    auto suitId = avatar->GetPersonData((VMPersonDataVariable)8);
    if (suitId <= 0 || !VMTS1Outfits::PetType(avatar).empty()) return;
    auto suit = VMSuitProvider::GetPersonSuitTS1(avatar, (uint16_t)suitId);
    if (suit.IsNull() && suitId == 17) {
        auto winter = VMTS1Outfits::ValidOutfits(avatar, 4);
        if (!winter.empty()) {
            auto oft = VMSuitProvider::RegisterTS1Outfit(winter[0].BodyString, VMSuitProvider::BodyStringsOf(avatar));
            if (oft != 0) suit = VMSuitResult::Outfit(oft);
        }
    }
    if (suit.Type == VMSuitResult::Kind::OutfitID && suit.OutfitID != 0) avatar->BodyOutfit(suit.OutfitID);
}

static VMEntity* FindMailbox(VM* vm)
{
    for (auto e : vm->Entities) {
        auto g = e->Object->OBJ->GUID;
        if (g == 0xEF121974u || g == 0x1D95C9B0u) return e; // FreeSO VerifyFamily
    }
    VMTS1FamilyLoader loader(vm);
    return loader.FindArrivalPoint();
}

std::vector<VMAvatar*> VMTS1Travel::VerifyFamily(VM* vm)
{
    std::vector<VMAvatar*> created;
    auto family = VMTS1Neighbourhood::CurrentFamily(vm);
    if (family == nullptr) {
        vm->SetGlobalValue(32, 1);
        return created;
    }
    vm->SetGlobalValue(32, 0);
    vm->SetGlobalValue(VMTS1Neighbourhood::GLOBAL_CURRENT_FAMILY, (int16_t)family->ChunkID);
    ApplyFamilySpells(vm); // FIX(sims)
    std::vector<uint32_t> missingMembers(family->RuntimeSubset.begin(), family->RuntimeSubset.end());
    for (auto e : vm->Entities) {
        if (dynamic_cast<VMAvatar*>(e) == nullptr || e->Dead) continue;
        missingMembers.erase(std::remove(missingMembers.begin(), missingMembers.end(), e->Object->OBJ->GUID), missingMembers.end());
    }
    for (auto member : missingMembers) {
        auto sim = CreatePerson(vm, member);
        if (sim == nullptr) continue;
        sim->SetPersonData((VMPersonDataVariable)VMTS1Neighbourhood::PD_FAMILY_NUMBER, (int16_t)family->ChunkID);
        auto mailbox = FindMailbox(vm);
        if (mailbox != nullptr) Primitives::VMFindLocationFor::FindLocationFor(sim, mailbox, vm->Context);
        created.push_back(sim);
    }
    return created;
}

void VMTS1Travel::LoadFamilySpells(VM* vm, VMEntity* controller)
{
    auto prov = VMTS1Neighbourhood::Provider();
    if (prov == nullptr || controller == nullptr) return;
    auto fam = vm->GetGlobalValue(VMTS1Neighbourhood::GLOBAL_CURRENT_FAMILY);
    auto it = prov->GameState.FamilySpells.find(fam);
    if (it == prov->GameState.FamilySpells.end()) return;
    for (size_t i = 0; i < it->second.size() && i < 6; i++) controller->SetAttribute((int32_t)i, it->second[i]);
}

// FIX(sims): the Magic Controller is a global object created (and its 'init'/'load' trees run, Generic Sims Call 43)
// before the lot's family is activated, so global 9 "current family" was still 0 and nothing was restored (the
// controller is not restored from the house file either: VMWorldActivator recreates global objects). Called once the
// family is known (VMTS1FamilyLoader, ActivateFamily, Arrive).
void VMTS1Travel::ApplyFamilySpells(VM* vm)
{
    for (auto e : vm->Entities)
        if (!e->Dead && e->Object != nullptr && e->Object->OBJ->GUID == MAGIC_CONTROLLER_GUID) LoadFamilySpells(vm, e);
}

bool VMTS1Travel::SpellbookRecipeKnown(const std::vector<int16_t>& attributes, bool child, int recipe) {
    if (recipe < 1 || recipe > (child ? 16 : 31)) return false;
    // Original MagicMasterSpells Has Made4101/Made4102 uses a fifteen-bit
    // first adult bank, subtracts15 for the second, and one-based flag operands.
    const size_t bank = child ? 2 : (recipe > 15 ? 1 : 0);
    const unsigned bit = unsigned(child ? recipe - 1 : (recipe > 15 ? recipe - 16 : recipe - 1));
    return bank < attributes.size() && (uint16_t(attributes[bank]) & (uint16_t(1u) << bit)) != 0;
}

void VMTS1Travel::SaveFamilySpells(VM* vm)
{
    auto prov = VMTS1Neighbourhood::Provider();
    if (prov == nullptr) return;
    auto fam = vm->GetGlobalValue(VMTS1Neighbourhood::GLOBAL_CURRENT_FAMILY);
    if (fam <= 0) return;
    for (auto e : vm->Entities) {
        if (e->Dead || e->Object == nullptr || e->Object->OBJ->GUID != MAGIC_CONTROLLER_GUID) continue;
        std::vector<int16_t> bits;
        bool any = false;
        for (int i = 0; i < 6; i++) { bits.push_back(e->GetAttribute(i)); any = any || bits.back() != 0; }
        if (any || prov->GameState.FamilySpells.count(fam)) prov->GameState.FamilySpells[fam] = bits;
        return;
    }
}

bool VMTS1Travel::RequestLotSwitch(VM* vm, VMAvatar* caller, int16_t lotId, VMStackFrame* origin)
{
    auto prov = VMTS1Neighbourhood::Provider();
    if (!vm || !prov || vm->Departure.caller) return false;
    auto family = VMTS1Neighbourhood::CurrentFamily(vm);
    const int16_t here = vm->GetGlobalValue(VMTS1Neighbourhood::GLOBAL_CURRENT_HOUSE);
    const int16_t destination = lotId == -1 && family && family->HouseNumber > 0
        ? family->HouseNumber : ResolveLot(lotId);
    auto& crossData = prov->GameState;
    if (destination <= 0) return false;
    if (destination == here) {
        if (!vm->TS1 || lotId != here || !family || family->HouseNumber == here ||
            crossData.ActiveFamily != family || crossData.VisitingHouse != here ||
            !origin || !origin->Thread || !caller ||
            origin->Thread != caller->Thread.get() || origin->Thread->IsCheck)
            return false;
        const auto action = origin->Thread->ActiveAction();
        if (!origin->ActionTree || origin->Caller != caller || !action || !action->Callee ||
            action->Callee->Dead || !action->Callee->Object || !origin->CodeOwner || !origin->Routine ||
            origin->CodeOwner->GUID != action->Callee->Object->GUID ||
            !IsMagicPortalRevisit(here, vm->GetGlobalValue(34), action->Callee->Object->GUID, origin->Routine->ID))
            return false;
    }
    SaveFamilySpells(vm); // TS1(sims): Makin' Magic spellbook travels with the family
    //-1 is this family's home lot
    crossData.ActiveFamily = family;
    crossData.DowntownSimGUID = (caller != nullptr) ? caller->Object->OBJ->GUID : 0;
    // The phone and portal trees pass the destination in Temp 0 and the
    // party mode in Temp 3. A returned 0 is an explicit caller-only trip.
    // Direct frontend requests have no SimAntics argument bank.
    crossData.LotTransitInfo = origin ? origin->Thread->TempRegisters[3]
                                      : TransitInfoForDestination(lotId, vm->GetGlobalValue(34));
    if (family != nullptr && family->HouseNumber == here) crossData.ReturnHouse = here;
    std::vector<VMAvatar*> people;
    if (caller != nullptr) people.push_back(caller);
    if (IsWholeFamilyTransit(crossData.LotTransitInfo) && family != nullptr) {
        for (auto e : vm->Entities) {
            auto person = dynamic_cast<VMAvatar*>(e);
            if (person == nullptr || person == caller || person->Dead) continue;
            if (person->GetPersonData((VMPersonDataVariable)VMTS1Neighbourhood::PD_FAMILY_NUMBER) == (int16_t)family->ChunkID)
                people.push_back(person);
        }
    }
    if (origin && caller && family && origin->Thread == caller->Thread.get() && !origin->Thread->IsCheck) {
        auto action = origin->Thread->ActiveAction();
        if (action && action->Callee && origin->CodeOwner && origin->Routine) {
            auto& dispatch = vm->Departure;
            dispatch.source = here;
            dispatch.destination = lotId;
            dispatch.family = family->ChunkID;
            dispatch.caller = caller->ObjectID;
            dispatch.callerGUID = caller->Object->OBJ->GUID;
            dispatch.target = action->Callee->ObjectID;
            dispatch.targetGUID = action->Callee->Object->OBJ->GUID;
            dispatch.ownerGUID = origin->CodeOwner->GUID;
            dispatch.actionUID = action->UID;
            dispatch.tree = origin->Routine->ID;
            dispatch.requestPC = origin->InstructionPointer;
            dispatch.nextPC = origin->GetCurrentInstruction().TruePointer;
            for (auto person : people) dispatch.party.push_back(person->Object->OBJ->GUID);
        }
    }
    if (caller && crossData.LotTransitInfo == 0) {
        const auto nid = caller->GetPersonData(VMPersonDataVariable::NeighborId);
        const auto trip = lotId == -1 ? CompanionTrip::Home : CompanionTrip::Outward;
        const auto guid = CompanionGUID(*prov, nid, trip, false);
        if (auto* companion = guid ? FindLivePerson(vm, guid) : nullptr; companion && companion != caller) {
            const auto companionNID = companion->GetPersonData(VMPersonDataVariable::NeighborId);
            RemoveSimData(companionNID, TS1ClassicStudioFameFirstKey);
            RemoveSimData(companionNID, TS1ClassicStudioFameFirstKey + 1);
            for (uint32_t m = 0; m < 7; ++m)
                SaveSimData(companionNID, m, companion->GetMotiveData(SimDataMotives[m]));
            VMTS1Neighbourhood::SavePersistentData(companion);
        }
    }
    // The DVD's whole-family return writes the clock to the first FAMI
    // member. The recorded phone-arrival action consumes it even when
    // another member made the call from the vacation lot.
    const bool returningVacationFamily = origin && family && IsVacationLot(here) &&
        destination == family->HouseNumber && IsWholeFamilyTransit(crossData.LotTransitInfo);
    auto* clockOwner = people.empty() ? nullptr : people.front();
    if (returningVacationFamily && !family->FamilyGUIDs.empty()) {
        const auto first = family->FamilyGUIDs.front();
        const auto member = std::find_if(people.begin(), people.end(),
            [first](const auto* person) { return person->Object->GUID == first; });
        if (member != people.end()) clockOwner = *member;
    }
    for (auto person : people) {
        auto nid = person->GetPersonData(VMPersonDataVariable::NeighborId);
        RemoveSimData(nid, TS1ClassicVacationOutfitKey);
        RemoveSimData(nid, TS1ClassicStudioFameFirstKey);
        RemoveSimData(nid, TS1ClassicStudioFameFirstKey + 1);
        for (int m = 0; m < 7; m++) SaveSimData(nid, (uint32_t)m, person->GetMotiveData(SimDataMotives[m]));
        if (crossData.LotTransitInfo > 1 && family != nullptr) SaveSimData(nid, SLOT_FAMILY_SIZE, (int16_t)family->FamilyGUIDs.size());
        if (returningVacationFamily) {
            RemoveSimData(nid, SLOT_HOURS);
            RemoveSimData(nid, SLOT_MINUTES);
        }
        if (person == clockOwner) {
            const auto& clock = *vm->Context->Clock;
            int hour = clock.Hours;
            int minute = clock.Minutes;
            if (origin && UsesTransferredVisitTime(destination)) {
                // DVD 45a8f1: Call 17 adds the authored offsets without changing the date.
                const auto& temp = origin->Thread->TempRegisters;
                minute += temp[2];
                if (minute >= 60) {
                    ++hour;
                    minute %= 60;
                }
                hour += temp[1];
                if (hour >= 24) hour %= 24;
            }
            SaveSimData(nid, SLOT_HOURS, int16_t(hour));
            SaveSimData(nid, SLOT_MINUTES, int16_t(minute));
        }
        // the motive/neighbour state the travellers take with them (FreeSO saves the family on lot exit)
        VMTS1Neighbourhood::SavePersistentData(person);
    }
    //the original game sends avatar motive data along in their inventory under type 2
    //this is called "inventory sim data effects"
    // FIX(sims): the date travels too (each lot file keeps its own clock; only the hours were carried over)
    crossData.TravelDay = vm->Context->Clock->DayOfMonth;
    crossData.TravelMonth = vm->Context->Clock->Month;
    crossData.TravelYear = vm->Context->Clock->Year;
    crossData.PendingLotSwitch = lotId;
    if (vm->OnRequestLotSwitch) vm->OnRequestLotSwitch(lotId);
    return true;
}

int16_t VMTS1Travel::ResolveLot(int16_t lotId)
{
    auto prov = VMTS1Neighbourhood::Provider();
    if (lotId > 0) return lotId;
    if (lotId != -1 || !prov) return 0;
    auto fam = prov->GameState.ActiveFamily;
    if (fam != nullptr && fam->HouseNumber > 0) return (int16_t)fam->HouseNumber;
    return prov->GameState.ReturnHouse;
}

int16_t VMTS1Travel::LotMapForDialog(uint8_t dialogType)
{
    // FreeSO VMDialogPrivateStrings.TypeToNeighID
    switch (dialogType) {
        case 8: return 4;  // TS1Neighborhood (Unleashed Old Town)
        case 5: return 2;  // TS1Downtown
        case 7: return 3;  // TS1Vacation
        case 11: return 5; // TS1StudioTown
        case 13: return 7; // TS1Magictown
        default: return 0;
    }
}

// FIX(sims): push the first interaction (on any object) whose action tree has this BHAV label onto sim.
bool VMTS1Travel::PushTreeByLabel(VM* vm, VMAvatar* sim, const std::string& label, std::vector<std::string>* log)
{
    for (auto e : vm->Entities) {
        if (e->Dead || e->TreeTable == nullptr) continue;
        for (auto& ia : e->TreeTable->Interactions) {
            auto tree = e->GetBHAVWithOwner(ia->ActionFunction, vm->Context);
            if (tree == nullptr || tree->bhav == nullptr || tree->bhav->ChunkLabel.find(label) == std::string::npos) continue;
            e->PushUserInteraction((int32_t)ia->TTAIndex, sim, vm->Context);
            if (log) log->push_back("  pushed '" + label + "' (" + e->ToString() + ") on " + sim->Name());
            return true;
        }
    }
    return false;
}

bool VMTS1Travel::HasPendingVacationArrival(const VMAvatar& traveller) {
    if (traveller.Dead || !traveller.Thread) return false;
    const auto action = traveller.Thread->ActiveAction();
    if (!action || !action->ActionRoutine || !action->CodeOwner || action->Cancelled) return false;
    const auto owner = action->CodeOwner->GUID;
    const auto routine = action->ActionRoutine->ID;
    // The saved phone and wagon actions resume here after Call 17. Each
    // applies its own traveller's saved motives with Call 21 on arrival.
    const bool caller = owner == 0xABA9DF4Au && routine == 4100;
    const bool passenger = owner == 0xA7C2E4B1u && routine == 4106;
    if (!caller && !passenger) return false;
    const auto& stack = traveller.Thread->Stack;
    return std::any_of(stack.begin(), stack.end(), [&](const auto& frame) {
        return frame && frame->Caller == &traveller && frame->Routine == action->ActionRoutine &&
            frame->CodeOwner == action->CodeOwner && frame->InstructionPointer == (caller ? 2 : 5);
    });
}

static bool HasPendingDowntownCompanionArrival(const VMAvatar& traveller)
{
    if (traveller.Dead || !traveller.Thread) return false;
    const auto action = traveller.Thread->ActiveAction();
    if (!action || action->Cancelled || !action->CodeOwner || !action->ActionRoutine ||
        action->CodeOwner->GUID != 0xA6F31853u || action->ActionRoutine->ID != 4100)
        return false;
    // PC 3 is the saved success edge of Call 17. This phone action
    // restores the caller, runs Call 20 at PC 14, then applies the guest's effects.
    return std::any_of(traveller.Thread->Stack.begin(), traveller.Thread->Stack.end(), [&](const auto& frame) {
        return frame && frame->Caller == &traveller && frame->Routine == action->ActionRoutine &&
            frame->CodeOwner == action->CodeOwner && frame->InstructionPointer == 3;
    });
}

static bool IsStudioArrivalRoutine(const VMStackFrame& frame, const VMAvatar& traveller)
{
    // PhonePluginStudioLots: Generic 17 returns to PC 2, then the home
    // sequence loads the caller's travel effects with Generic 21 at PC 14.
    return frame.Caller == &traveller && frame.CodeOwner && frame.CodeOwner->GUID == 0xC61F8102u &&
        frame.Routine && frame.Routine->ID == 4100;
}

bool VMTS1Travel::IsStudioFameArrival(const VMStackFrame& frame, const VMAvatar& traveller)
{
    return IsStudioArrivalRoutine(frame, traveller) && frame.InstructionPointer == 14;
}

void VMTS1Travel::RestoreClassicStudioArrivalFame(const std::vector<VMAvatar*>& residents)
{
    auto* provider = VMTS1Neighbourhood::Provider();
    const auto* family = provider ? provider->GameState.ActiveFamily : nullptr;
    if (!family || family->ClassicVisitHouse() || provider->GameState.SavedVisits.count(family->ChunkID)) return;

    for (auto* resident : residents) {
        if (!resident || resident->Dead || !resident->Thread) continue;
        const auto action = resident->Thread->ActiveAction();
        if (!action || action->Cancelled || !action->ActionRoutine || !action->CodeOwner) continue;
        const auto& stack = resident->Thread->Stack;
        const bool returningFromStudio = std::any_of(stack.begin(), stack.end(), [&](const auto& frame) {
            return frame && IsStudioArrivalRoutine(*frame, *resident) &&
                frame->Routine == action->ActionRoutine && frame->CodeOwner == action->CodeOwner &&
                (frame->InstructionPointer == 2 || frame->InstructionPointer == 13 ||
                 frame->InstructionPointer == 14);
        });
        if (!returningFromStudio) continue;
        const auto nid = resident->GetPersonData(VMPersonDataVariable::NeighborId);
        const auto* saved = provider->GetNeighborByID(nid);
        if (!saved || saved->GUID != resident->Object->OBJ->GUID || saved->PersonData.size() <= 82) continue;
        if (auto* inventory = provider->GetInventoryByNID(nid)) {
            const auto& data = saved->PersonData;
            RestoreTS1ClassicStudioFame(*inventory,
                {data[TS1ArrivalFameFields[0]], data[TS1ArrivalFameFields[1]], data[TS1ArrivalFameFields[2]]},
                [resident](size_t slot, int16_t value) {
                    resident->SetPersonData(VMPersonDataVariable(TS1ArrivalFameFields[slot]), value);
                });
        }
    }
}

static bool RefreshReturningPerson(VM* vm, VMAvatar* avatar, const std::vector<uint32_t>& party) {
    return RefreshReturningTS1Person(avatar->Object->OBJ->GUID, party,
        [avatar](int field) { return avatar->GetPersonData(VMPersonDataVariable(field)); },
        [avatar](int field, int16_t value) { avatar->SetPersonData(VMPersonDataVariable(field), value); },
        [avatar, vm] { return VMTS1Neighbourhood::InheritNeighbor(avatar, vm) != 0; });
}

void VMTS1Travel::RestoreVacationReturnProgress(VM* vm, const std::vector<VMAvatar*>& residents) {
    auto* provider = VMTS1Neighbourhood::Provider();
    auto* family = provider ? provider->GameState.ActiveFamily : nullptr;
    if (!family) return;
    for (auto* avatar : residents) {
        if (!avatar || !HasPendingVacationArrival(*avatar)) continue;
        const auto id = avatar->GetPersonData(VMPersonDataVariable::NeighborId);
        const auto* items = provider->GetInventoryByNID(id);
        // A preserved arrival stack also exists after an ordinary explicit
        // save. Only return effects still present in the neighborhood identify
        // a traveller whose home person record predates the trip.
        if (items && std::any_of(items->begin(), items->end(), [](const auto& item) {
            return item.Type == SIMDATA_TYPE && item.GUID < 7;
        })) RefreshReturningPerson(vm, avatar, family->FamilyGUIDs);
    }
}

std::vector<VMAvatar*> VMTS1Travel::Arrive(VM* vm, int16_t house, std::vector<std::string>* log,
                                         const std::function<void()>& restoreVacationArrival)
{
    std::vector<VMAvatar*> result;
    char buf[256];
    auto prov = VMTS1Neighbourhood::Provider();
    if (prov == nullptr) return result;
    auto& gs = prov->GameState;
    gs.PendingLotSwitch = -1;
    vm->SetGlobalValue(VMTS1Neighbourhood::GLOBAL_CURRENT_HOUSE, house);
    auto family = gs.ActiveFamily;
    bool travelling = gs.DowntownSimGUID != 0 && family != nullptr;
    bool home = family != nullptr && family->HouseNumber == house;

    if(gs.ResumeVisit && travelling && !home && gs.VisitingHouse==house) {
        if(family->RuntimeSubset.empty()) throw std::runtime_error("Empty saved visit party");
        for(auto guid:family->RuntimeSubset) {
            VMAvatar* saved=nullptr;
            for(auto entity:vm->Entities) {
                auto a=dynamic_cast<VMAvatar*>(entity);
                if(a && !a->Dead && a->Object->OBJ->GUID==guid) {
                    if(saved) throw std::runtime_error("Duplicate traveller in saved visit");
                    saved=a;
                }
            }
            if(!saved) throw std::runtime_error("Missing traveller in saved visit");
            if(std::find(result.begin(),result.end(),saved)!=result.end())
                throw std::runtime_error("Repeated traveller in saved visit party");
            result.push_back(saved);
        }
        if (vm->Departure.caller) {
            // The dispatch capsule owns these exact positions, containers,
            // globals and threads. The frontend will finish the accepted trip;
            // arrival placement would alter the snapshot before it is saved.
            gs.ResumeVisit = false;
            return result;
        }
        // LoadFromIff has restarted saved interaction threads (the current C2
        // loader contract). A dispatch snapshot may have its traveller already
        // inside the departed transport, outside the world. Reuse that avatar
        // and the normal arrival placement service; do not spawn another person
        // or replay progress/effects. Validate the entire cohort before placing.
        VMTS1FamilyLoader loader(vm);
        VMEntity* arrival=nullptr;
        for(auto saved:result) {
            if(saved->Position()!=LotTilePos::OUT_OF_WORLD) continue;
            if(!arrival) arrival=loader.FindArrivalPoint();
            if(!loader.PlaceNear(saved,arrival) || saved->Position()==LotTilePos::OUT_OF_WORLD)
                throw std::runtime_error("Cannot place resumed traveller on the saved visit lot");
            if(log) log->push_back("  "+saved->Name()+": restarted saved visit at a valid arrival position");
        }
        ActivateFamily(vm,family);
        gs.ResumeVisit=false;
        vm->SetGlobalValue(32,0);
        if(!result.empty()) SelectSim(vm,result.front());
        if(log) log->push_back("resumed saved visit: "+std::to_string(result.size())+" travellers reused");
        return result;
    }

    if (!travelling || home) {
        // home lot (or a plain lot load): the family lives here
        const auto travellers = travelling ? family->RuntimeSubset : std::vector<uint32_t>{};
        const bool vacation = travelling && IsVacationLot(gs.VisitingHouse);
        VMTS1FamilyLoader loader(vm);
        result = loader.LoadFamily(house, home ? family : nullptr, vacation && bool(restoreVacationArrival));
        if (vacation && restoreVacationArrival) restoreVacationArrival();
        if (log) for (auto& l : loader.Log) log->push_back(l);
        if (travelling) {
            // Apply the returning travellers' state to the saved home lot.
            VMAvatar* returning = nullptr;
            for (auto a : result) if (a->Object->OBJ->GUID == gs.DowntownSimGUID) returning = a;
            const bool scriptedReturn = vacation && returning && HasPendingVacationArrival(*returning);
            for (auto a : result) {
                // The house snapshot predates this trip. NBRS contains the
                // skills/fame earned away; only actual travellers inherit it.
                // Keep local transient fields and the canonical import's pet,
                // resident/visitor and schedule handling.
                const bool refreshed = RefreshReturningPerson(vm, a, travellers);
                if (refreshed && log) log->push_back("  " + a->Name() + ": traveller persistent data restored");
                auto nid = a->GetPersonData(VMPersonDataVariable::NeighborId);
                if (vacation && HasPendingVacationArrival(*a)) continue;
                // A legacy home without the arrival script still needs a
                // placement fallback for returning travellers.
                if (vacation && restoreVacationArrival && a->Position() == LotTilePos::OUT_OF_WORLD &&
                    std::find(travellers.begin(), travellers.end(), a->Object->OBJ->GUID) != travellers.end())
                    loader.PlaceNear(a, loader.FindArrivalPoint());
                bool any = false;
                for (int m = 0; m < 7; m++) {
                    bool found = false;
                    auto v = GetSimData(nid, (uint32_t)m, &found);
                    if (found) { a->SetMotiveData(SimDataMotives[m], v); any = true; }
                    RemoveSimData(nid, (uint32_t)m);
                }
                // Incoming scalar SimData wins over the home lot snapshot.
                // Start its next decay window without inventing a food gain.
                if (any) a->SnapshotMotiveData();
                // The DVD's occupied-home loader keeps the residential
                // SIMI clock. Only an unoccupied destination can apply
                // the hours and minutes brought in by the travellers.
                RemoveSimData(nid, SLOT_HOURS); RemoveSimData(nid, SLOT_MINUTES);
                // FIX(sims): the vacation hotel key (token 0x3AC022D6) is handed back by every traveller. The phone
                // plugin's 'Spawn Vacation Purchases' ('Clear Hotel Keys') only runs for the Sim who made the trip,
                // so the rest of the family kept their keys after coming home.
                if (auto inv = prov->GetInventoryByNID(nid)) {
                    if (!HasTS1ArrivalFameLevel(*inv)) RemoveSimData(nid, SLOT_FAMILY_SIZE);
                    inv->erase(std::remove_if(inv->begin(), inv->end(), [](const FSO::Files::Formats::IFF::Chunks::InventoryItem& x) { return x.GUID == 0x3AC022D6; }), inv->end());
                }
                if (any && log) { snprintf(buf, sizeof buf, "  %s: travel motives restored", a->Name().c_str()); log->push_back(buf); }
            }
            const bool scriptedCompanionReturn = returning && IsDowntownLot(gs.VisitingHouse) &&
                HasPendingDowntownCompanionArrival(*returning);
            // The authored arrival spawns the guest after the travel context
            // is cleared. Preserve the bound legacy identity until that call.
            if (scriptedCompanionReturn)
                PromoteLegacyHomeCompanion(*prov, returning->GetPersonData(VMPersonDataVariable::NeighborId));
            if (returning && !scriptedReturn && !scriptedCompanionReturn) {
                // Older snapshots may have no authored Call 20 to bring the date home.
                const auto nid = returning->GetPersonData(VMPersonDataVariable::NeighborId);
                if (auto* date = SpawnCompanion(vm, nid, CompanionTrip::Home)) {
                    if (RestoreArrivalEffects(*date, TS1ArrivalEffectsContext::Other)) date->SnapshotMotiveData();
                    if (date->Position() == LotTilePos::OUT_OF_WORLD)
                        Primitives::VMFindLocationFor::FindLocationFor(date, returning, vm->Context);
                    if (log) { snprintf(buf, sizeof buf, "  date %s came home with %s", date->Name().c_str(), returning->Name().c_str()); log->push_back(buf); }
                }
            }
            if (returning) SelectSim(vm, returning);
            // FIX(sims): what the family bought on the trip (Vacation souvenirs/postcards, Downtown/Studio/Magic Town
            // purchases: inventory tokens) is laid out at home by the Vacation phone plugin's "Interaction - Spawn
            // Vacation Purchases" (its TEST looks for those tokens). The original pushes it when the family is back;
            // nothing did here, so purchases stayed tokens and never appeared at home.
            VMAvatar* spawner = returning != nullptr ? returning : (result.empty() ? nullptr : result[0]);
            if (!scriptedReturn && spawner)
                PushTreeByLabel(vm, spawner, "Interaction - Spawn Vacation Purchases", log);
            gs.DowntownSimGUID = 0;
            gs.TravelDay = 0; // FIX(sims)
            gs.LotTransitInfo = 0;
            gs.VisitingHouse = 0;
        }
        return result;
    }

    // Visiting an expansion lot: its ped markers/controllers finish arrival through
    // Generic Sims Calls 18/26. Family trips also need the household reconciliation
    // used by Alex's lot screen, since a destination may only request the caller.
    // Alex Simitone activates the whole household for family trips, including pets;
    // Old Town's arrival script may only request the caller (Generic Sims Call 18).
    if (IsWholeFamilyTransit(gs.LotTransitInfo)) family->SelectWholeFamily();
    else family->SelectOneMember(gs.DowntownSimGUID);
    ActivateFamily(vm, family);
    if (IsWholeFamilyTransit(gs.LotTransitInfo)) VerifyFamily(vm);
    if (UsesTransferredVisitTime(house)) {
        int16_t nid = 0;
        if (prov->GetNeighborIDForGUID(gs.DowntownSimGUID, nid)) {
            bool foundHour = false, foundMinute = false;
            const auto hour = GetSimData(nid, SLOT_HOURS, &foundHour);
            const auto minute = GetSimData(nid, SLOT_MINUTES, &foundMinute);
            if (foundHour && foundMinute && hour >= 0 && hour < 24 && minute >= 0 && minute < 60) {
                // Only the minute of day travels. Keep the destination date, tick and seconds phase.
                auto& clock = *vm->Context->Clock;
                clock.Hours = hour;
                clock.Minutes = minute;
                vm->SetGlobalValue(0, hour);
                vm->SetGlobalValue(5, minute);
                vm->SetGlobalValue(4, int16_t(clock.TimeOfDay()));
            }
        }
    } else if (gs.TravelDay > 0) {
        auto clock = vm->Context->Clock.get();
        clock->DayOfMonth = gs.TravelDay; clock->Month = gs.TravelMonth; clock->Year = gs.TravelYear;
    }
    gs.VisitingHouse = house;
    vm->SetGlobalValue(32, 0);
    EnsureTownies(vm, house, log); // FIX(sims) QA3/QA4: the generated townies of the expansion towns
    if (log) {
        snprintf(buf, sizeof buf, "house %d: visit by family #%d (Sim %08X, transit info %d); the lot completes arrival",
                 house, family->ChunkID, gs.DowntownSimGUID, gs.LotTransitInfo);
        log->push_back(buf);
    }
    return result;
}

// FIX(sims) QA3/QA4: the townies Sims.exe generates (see the header). The generator itself is not readable (SafeDisc);
// what the data fixes is used: the family numbers the expansion controllers select (Global.iff BCON 0x10F 'Special
// Family Numbers'; the ped markers' 'Can this person visit?'), the TemplateNPCs templates, the name lists in
// GameData/Live.iff (STR# 150/151 'Datable NPC Name', 160-164 'Tourist ...', 165-168 'Studiotown Celeb/Fan Name',
// 181/182 'Magic Town ... First Names') and the templates' own 'init tree' (jobs, interests, personality of
// families >= 2000).
namespace {
using FSO::Content::TS1::TS1CharacterFiles;
using FSO::Files::Formats::IFF::IffFile;
using FSO::Files::Formats::IFF::Chunks::NBRS;
using FSO::Files::Formats::IFF::Chunks::Neighbour;
using FSO::Files::Formats::IFF::Chunks::STR;
using FSO::Files::Formats::IFF::Chunks::STRLangCode;
namespace CAS = FSO::Content::TS1::CAS;

struct TownieNames {
    std::vector<std::string> Values;
    uint8_t Language = 1;
};

const TownieNames& LiveNames(int id, STRLangCode language)
{
    static std::map<std::pair<int, STRLangCode>, TownieNames> cache;
    static std::string sourceRoot;
    static std::unique_ptr<IffFile> file;
    const auto& root = FSO::Content::Content::Get()->SimsCompleteDir;
    if (sourceRoot != root) {
        sourceRoot = root;
        cache.clear();
        file.reset();
        const auto path = FSO::Content::WorldContentFiles::FindInstall(root, "GameData/Live.iff");
        try {
            if (!path.empty()) file = IffFile::OpenReadOnly(path);
        } catch (const std::exception&) {
            // Keep the existing fallback names when an optional name list cannot be read.
        }
    }
    auto [list, added] = cache.try_emplace(std::make_pair(id, language));
    if (!added) return list->second;
    auto& names = list->second;
    const auto strings = file ? file->Get<STR>(uint16_t(id)) : nullptr;
    const auto entries = strings ? strings->GetLanguageSet(language) : nullptr;
    if (entries) {
        for (const auto& entry : entries->Strings) {
            const auto start = entry.Value.find_first_not_of(' ');
            if (start == std::string::npos) continue;
            const auto end = entry.Value.find_last_not_of(' ');
            names.Values.push_back(entry.Value.substr(start, end - start + 1));
            names.Language = entry.LanguageCode;
        }
    }
    return names;
}

struct TownieMaker {
    std::function<uint64_t(uint64_t)> nextRandom;
    FSO::Content::TS1::TS1NeighborhoodProvider* prov = nullptr;
    std::set<uint32_t> avoid;
    std::map<int16_t, int> perFamily;
    int made = 0;
    // The original shows its picture + progress dialog while it fills a town (see LoadProgress::Population).
    int16_t popFamily = -1;
    int popKind = -1; bool popRenewal = false; size_t popTotal = 0, popDone = 0;
    void BeginPopulation(int kind, bool renewal, size_t total, int16_t family = -1) {
        popFamily = family; popKind = kind; popRenewal = renewal; popTotal = total; popDone = 0;
        if (total) FSO::Files::LoadProgress::Population(kind, renewal, 0, total);
    }
    void StepPopulation() {
        if (popTotal && popDone < popTotal) FSO::Files::LoadProgress::Population(popKind, popRenewal, ++popDone, popTotal);
    }
    void EndPopulation() {
        if (popTotal && popDone < popTotal) FSO::Files::LoadProgress::Population(popKind, popRenewal, popTotal, popTotal);
        popTotal = 0;
    }
    STRLangCode nameLanguage = STRLangCode::EnglishUS;
    uint8_t actualNameLanguage = 1;

    int rnd(int n) { return n <= 0 ? 0 : (int)nextRandom((uint64_t)n); }
    std::set<std::string> usedNames;
    std::string PickName(int listId, const char* fallback) {
        const auto& names = LiveNames(listId, nameLanguage);
        const auto& l = names.Values;
        actualNameLanguage = l.empty() ? 1 : names.Language;
        if (l.empty()) return fallback;
        std::string n = l[(size_t)rnd((int)l.size())];
        for (int tries = 0; tries < 8 && usedNames.count(n); tries++) n = l[(size_t)rnd((int)l.size())]; // no twins in one batch
        usedNames.insert(n);
        return n;
    }
    bool Init(VM* v) {
        prov = VMTS1Neighbourhood::Provider();
        if (prov == nullptr || prov->Neighbors == nullptr) return false;
        if (v != nullptr) nextRandom = [v](uint64_t max) { return v->Context->NextRandom(max); };
        else { // the front end fills a town when its screen opens, before any lot (and VM) exists
            static std::mt19937_64 generator{std::random_device{}()};
            nextRandom = [](uint64_t max) { return max ? generator() % max : 0; };
        }
        for (const auto& n : prov->Neighbors->Entries) {
            if (n->Unknown1 != 1) continue;
            avoid.insert(n->GUID);
            if (n->PersonData.size() > 61) perFamily[n->PersonData[61]]++;
        }
        return true;
    }
    static CAS::CASCatalog* Catalog() {
        static CAS::CASCatalog catalog;
        static std::string catalogRoot;
        const auto& root = FSO::Content::Content::Get()->SimsCompleteDir;
        if (!catalog.Built() || catalogRoot != root) {
            FSO::Content::TS1::TS1AvatarContent::SetBasePath(root);
            if (!catalog.Build()) return nullptr;
            catalogRoot = root;
        }
        return &catalog;
    }
    /// A random CAS look / personality for `sim` (age, gender, skin set by the caller). False without avatar data.
    bool RandomLook(CAS::CASSimDesc& sim) {
        auto cat = Catalog();
        if (cat == nullptr) return false;
        auto& heads = cat->Heads(sim.Age, sim.Gender, sim.Skin);
        auto& bodies = cat->Bodies(sim.Age, sim.Gender, sim.Skin);
        if (heads.empty() || bodies.empty()) return false;
        sim.Head = heads[(size_t)rnd((int)heads.size())];
        sim.Body = bodies[(size_t)rnd((int)bodies.size())];
        return true;
    }
    void RandomPersonality(CAS::CASSimDesc& sim) {
        int points = CAS::PersonalityPoints;
        for (int t = 0; t < CAS::TraitCount; t++) sim.Traits[t] = 0;
        while (points > 0) { int t = rnd(CAS::TraitCount); if (sim.Traits[t] < CAS::TraitMaxPoints) { sim.Traits[t]++; points--; } }
        sim.InitTraits([this](int n) { return rnd(n); });
    }
    /// The Hot Date+ wardrobe every new adult gets (body strings 30..33, as Make New Character).
    static void AddWardrobe(std::vector<std::string>& bs, bool female, const std::string& bodyType, CAS::CASSkin skin) {
        std::string code = std::string(female ? "f" : "m") + "a" + bodyType;
        std::string sk = CAS::SkinCode(skin);
        if (bs.size() < 34) bs.resize(34);
        bs[30] = "f100" + code + "_original,BODY=f100" + code + sk + "_original";
        bs[31] = "s100" + code + "_original,BODY=s100" + code + sk + "_original";
        bs[32] = "l100" + code + "_original,BODY=l100" + code + sk + "_original";
        bs[33] = "w100" + code + "_original,BODY=w100" + code + sk + "_original";
    }
    TS1CharacterFiles::NewCharacter Describe(uint32_t templateGUID, const CAS::CASSimDesc& sim,
                                                std::vector<std::string> bodyStrings) {
        TS1CharacterFiles::NewCharacter nc;
        nc.TemplateGUID = templateGUID;
        nc.ForcePerson = true;
        nc.FirstName = sim.FirstName;
        nc.PersonalTextLanguage = actualNameLanguage;
        if (bodyStrings.empty()) {
            nc.BodyStrings = sim.BodyStrings();
            if (sim.Age == CAS::CASAge::Adult) AddWardrobe(nc.BodyStrings, sim.Gender == CAS::CASGender::Female, sim.BodyType(), sim.Skin);
        } else nc.BodyStrings = std::move(bodyStrings);
        nc.GUID = TS1CharacterFiles::NewGUID([this]() { return (uint32_t)nextRandom(0xFFFFFFFFull); }, avoid);
        return nc;
    }
    /// Writes the character file and neighbour record. An empty body string list uses the CAS look.
    Neighbour* Make(uint32_t templateGUID, const CAS::CASSimDesc& sim, int16_t family,
                    std::vector<std::string> bodyStrings, std::vector<int16_t> pd) {
        auto nc = Describe(templateGUID, sim, std::move(bodyStrings));
        if (pd.empty()) pd = sim.PersonData(family);
        pd.resize(88, 0);
        if (nc.GUID == 0) return nullptr;
        auto userName = TS1CharacterFiles::NextUserName(prov->UserPath + "/Characters", TS1CharacterFiles::NeighbourNames(prov));
        std::string err;
        if (userName.empty() || TS1CharacterFiles::WriteCharacter(prov->UserPath, nc, userName, &err).empty()) {
            fprintf(stderr, "townies: %s\n", err.c_str());
            return nullptr;
        }
        auto n = TS1CharacterFiles::AddNeighbour(prov, nc.GUID, userName, pd);
        if (n == nullptr) return nullptr;
        avoid.insert(nc.GUID);
        perFamily[family]++;
        made++;
        if (family == popFamily) StepPopulation();
        return n;
    }
    std::optional<CAS::CASSimDesc> RandomSim(CAS::CASAge age, CAS::CASGender gender, int maleNames,
                                             int femaleNames, const std::string& surname = "",
                                             std::optional<CAS::CASSkin> skin = std::nullopt) {
        CAS::CASSimDesc sim;
        sim.Age = age;
        sim.Gender = gender;
        sim.Skin = skin ? *skin : (CAS::CASSkin)rnd(3);
        if (!RandomLook(sim)) return std::nullopt;
        RandomPersonality(sim);
        bool f = sim.Gender == CAS::CASGender::Female;
        sim.FirstName = PickName(f ? femaleNames : maleNames, f ? "Jane" : "John");
        if (!surname.empty()) sim.FirstName += " " + surname;
        return sim;
    }
    Neighbour* MakeRandom(uint32_t templateGUID, int16_t family, CAS::CASAge age, int maleNames,
                          int femaleNames, const std::string& surname = "") {
        auto gender = rnd(2) ? CAS::CASGender::Female : CAS::CASGender::Male;
        auto sim = RandomSim(age, gender, maleNames, femaleNames, surname);
        return sim ? Make(templateGUID, *sim, family, {}, {}) : nullptr;
    }
};

using FSO::Files::Formats::IFF::IffRawFile;

struct StudioCohort {
    int16_t Family;
    int Population;
    int MaleNames, FemaleNames, FamilyName;
};

bool CompleteStudioFamily(IffRawFile& file, const StudioCohort& cohort, const std::vector<uint32_t>& members,
                          bool& changed, std::string& error) {
    auto existing = file.Find("FAMI", cohort.Family);
    FAMI family;
    family.Version = 9;
    family.HouseNumber = 0;
    family.FamilyNumber = -1;
    if (existing) {
        if (existing->Data.size() < 40) {
            error = "Truncated Studio Town family record";
            return false;
        }
        st::Reader input(existing->Data);
        input.Seek(st::SeekOrigin::Begin, 36);
        const auto count = input.ReadUInt32();
        if (count > (existing->Data.size() - 40) / 4) {
            error = "Invalid Studio Town family membership";
            return false;
        }
        input.Seek(st::SeekOrigin::Begin, 0);
        family.Read(nullptr, input);
        if (family.HouseNumber || family.FamilyNumber != -1) {
            error = "A playable family already occupies a Studio Town family ID";
            return false;
        }
        std::set<uint32_t> seen;
        for (auto guid : family.FamilyGUIDs) {
            if (std::find(members.begin(), members.end(), guid) == members.end() || !seen.insert(guid).second) {
                error = "Studio Town family membership differs from the saved roster";
                return false;
            }
        }
    }
    const auto previousCount = family.FamilyGUIDs.size();
    for (auto guid : members) {
        if (std::find(family.FamilyGUIDs.begin(), family.FamilyGUIDs.end(), guid) == family.FamilyGUIDs.end())
            family.FamilyGUIDs.push_back(guid);
    }
    if (existing && previousCount == family.FamilyGUIDs.size()) return true;

    st::Writer writer;
    family.Write(nullptr, writer);
    auto bytes = writer.ToArray();
    if (existing) {
        const size_t previousEnd = 40 + 4 * previousCount;
        // Preserve the existing header and tail around the member count and new GUIDs.
        std::copy_n(bytes.begin() + 36, 4, existing->Data.begin() + 36);
        existing->Data.insert(existing->Data.begin() + previousEnd, bytes.begin() + previousEnd,
                              bytes.begin() + 40 + 4 * family.FamilyGUIDs.size());
    } else {
        file.Set("FAMI", cohort.Family, bytes);
    }
    changed = true;
    return true;
}
} // namespace

bool VMTS1Travel::InitializeStudioPopulation(FSO::Content::TS1::TS1NeighborhoodProvider& provider,
                                             bool& published, std::string& error)
{
    using namespace FSO::Content::TS1;
    using FSO::Content::WorldContentFiles::FindInstall;
    using Transaction = FSO::Files::LotRezoneTransaction;
    constexpr uint32_t templateGuid = 0x6BD3636A; // TemplateNPCs/SSCelebGeneric.iff
    constexpr StudioCohort cohorts[] = {{5000, 12, 165, 166, 0}, {5500, 18, 167, 168, 9}};
    // Former-rank order at initialization in both observed DVD rosters.
    constexpr int16_t celebrityRanks[] = {10, 9, 9, 8, 8, 7, 7, 6, 5, 4, 7, 9};
    published = false;
    auto content = FSO::Content::Content::Get();
    if (!content || provider.PreparingPersonTemplate || !provider.HasPrivateNeighbourhood() ||
        FindInstall(content->SimsCompleteDir, "ExpansionPack6/ExpansionPack6.far").empty()) return true;

    const auto& root = provider.UserPath;
    Transaction::Change neighborhood;
    if (!Transaction::Capture(root, 0, 1, {}, neighborhood, error)) return false;
    IffRawFile file;
    if (!file.Parse(neighborhood.Before, &error)) return false;
    auto savedRoster = file.Find("NBRS", 1);
    if (!savedRoster) {
        error = "The saved neighborhood has no roster for Studio Town";
        return false;
    }
    NBRS roster, additions;
    try {
        st::Reader input(savedRoster->Data);
        roster.Read(nullptr, input);
    } catch (const std::exception& problem) {
        error = std::string("Could not read the Studio Town roster: ") + problem.what();
        return false;
    }
    TownieMaker maker;
    maker.nameLanguage = STR::DefaultLangCode;
    uint32_t seed = 2166136261u;
    for (uint8_t byte : savedRoster->Data) seed = (seed ^ byte) * 16777619u;
    std::mt19937 random(seed);
    maker.nextRandom = [&](uint64_t max) { return random() % max; };

    std::map<int16_t, std::vector<uint32_t>> members;
    std::map<int16_t, int> femaleMembers;
    std::vector<int16_t> missingRanks(std::begin(celebrityRanks), std::end(celebrityRanks));
    std::set<std::string> usedFileNames;
    for (const auto& row : roster.Entries) {
        if (row->Unknown1 != 1) continue;
        usedFileNames.insert(FSO::Content::WorldContentFiles::Lower(row->Name));
        maker.avoid.insert(row->GUID);
        if (row->PersonData.size() <= 82) continue;
        const auto family = row->PersonData[61];
        if (family != 5000 && family != 5500) continue;
        members[family].push_back(row->GUID);
        femaleMembers[family] += row->PersonData[65] == 1;
        if (family == 5000) {
            auto rank = std::find(missingRanks.begin(), missingRanks.end(), row->PersonData[82]);
            if (rank != missingRanks.end()) missingRanks.erase(rank);
        }
    }
    const bool needsCharacters = std::any_of(std::begin(cohorts), std::end(cohorts), [&](const auto& cohort) {
        return members[cohort.Family].size() < size_t(cohort.Population);
    });
    std::vector<RawIffChunk> templateChunks;
    std::vector<CAS::CASSkin> skinsByGender[2];
    if (needsCharacters) {
        TS1FamilyImport::ReserveArchivedMemberGuids(root, maker.avoid);
        std::vector<uint8_t> templateBytes;
        if (!TS1CharacterFiles::LoadObjectIff(templateGuid, templateBytes) ||
            !RawIff::Parse(templateBytes, templateChunks, true)) {
            error = "Could not load the Studio Town character template";
            return false;
        }
        const auto* catalog = TownieMaker::Catalog();
        if (catalog) {
            for (auto gender : {CAS::CASGender::Male, CAS::CASGender::Female})
                for (auto skin : {CAS::CASSkin::Light, CAS::CASSkin::Medium, CAS::CASSkin::Dark})
                    if (!catalog->Heads(CAS::CASAge::Adult, gender, skin).empty() &&
                        !catalog->Bodies(CAS::CASAge::Adult, gender, skin).empty())
                        skinsByGender[int(gender)].push_back(skin);
        }
    }
    std::vector<Transaction::Change> changes;
    int nextId = 1;
    for (const auto& cohort : cohorts) {
        auto& group = members[cohort.Family];
        auto& females = femaleMembers[cohort.Family];
        const size_t startedWith = group.size();
        const int popKind = cohort.Family == 5000 ? FSO::Files::LoadProgress::Celebrities : FSO::Files::LoadProgress::Fans;
        if (group.size() < size_t(cohort.Population))
            FSO::Files::LoadProgress::Population(popKind, startedWith > 0, 0, size_t(cohort.Population) - startedWith);
        while (group.size() < size_t(cohort.Population)) {
            const auto gender = females < 7 ? CAS::CASGender::Female : CAS::CASGender::Male;
            const auto& skins = skinsByGender[int(gender)];
            const auto sim = skins.empty() ? std::nullopt : maker.RandomSim(CAS::CASAge::Adult, gender,
                cohort.MaleNames, cohort.FemaleNames, "", skins[maker.rnd(int(skins.size()))]);
            if (!sim) {
                error = "Could not choose a Studio Town character appearance";
                return false;
            }
            const auto character = maker.Describe(templateGuid, *sim, {});
            while (nextId <= INT16_MAX && roster.NeighbourByID.count(int16_t(nextId))) ++nextId;
            int number = -1;
            const auto name = TS1CharacterFiles::NextUserName(root + "/Characters", usedFileNames, -1, &number);
            if (!character.GUID || nextId > INT16_MAX || name.empty()) {
                error = "Could not allocate a Studio Town character identity";
                return false;
            }
            Transaction::Change change;
            if (!Transaction::CaptureStudioCharacter(root, unsigned(number), change, error)) return false;
            change.After = RawIff::Build(TS1CharacterFiles::Clone(templateChunks, character, name));
            changes.push_back(std::move(change));
            auto row = std::make_unique<Neighbour>();
            row->Name = name;
            row->PersonMode = 9;
            row->NeighbourID = int16_t(nextId++);
            row->GUID = character.GUID;
            row->PersonData = sim->PersonData(cohort.Family);
            row->PersonData.resize(88, 0);
            row->PersonData[70] = 0; // The DVD creates both cohorts without a stored zodiac.
            if (cohort.Family == 5000) {
                // Fill absent ranks first, keeping each existing celebrity's saved fame.
                const auto rank = missingRanks.front();
                missingRanks.erase(missingRanks.begin());
                const auto& scores = content->GetFameTuning().ScoreNeeded;
                if (rank < 10 && size_t(rank) >= scores.size()) {
                    error = "Studio Town fame tuning is missing a starting rank";
                    return false;
                }
                row->PersonData[80] = rank == 10 ? 1000 : int16_t(scores[rank]);
                row->PersonData[81] = row->PersonData[82] = rank;
            }
            usedFileNames.insert(name);
            maker.avoid.insert(row->GUID);
            females += gender == CAS::CASGender::Female;
            group.push_back(row->GUID);
            additions.Entries.push_back(std::move(row));
            FSO::Files::LoadProgress::Population(popKind, startedWith > 0, group.size() - startedWith,
                                                 size_t(cohort.Population) - startedWith);
        }
    }
    if (!additions.Entries.empty() && !TS1NeighbourhoodWriter::AppendRoster(savedRoster->Data, additions, &error))
        return false;
    bool changed = !changes.empty();
    std::unique_ptr<IffFile> uiText;
    bool namesLoaded = false;
    for (const auto& cohort : cohorts) {
        if (!CompleteStudioFamily(file, cohort, members[cohort.Family], changed, error)) return false;
        if (file.Find("FAMs", cohort.Family)) continue;
        if (!namesLoaded) {
            const auto path = FindInstall(content->SimsCompleteDir, "GameData/UIText.iff");
            try {
                if (!path.empty()) uiText = IffFile::OpenReadOnly(path);
            } catch (const std::exception& problem) {
                error = std::string("Could not read the Studio Town family names: ") + problem.what();
                return false;
            }
            namesLoaded = true;
        }
        const auto strings = uiText ? uiText->Get<STR>(271) : nullptr;
        const auto name = strings ? strings->GetStringEntry(cohort.FamilyName) : nullptr;
        if (name) {
            auto bytes = RawIff::MakeSTRFormat3({name->Value}, name->LanguageCode);
            bytes.push_back(0); // The DVD family-name chunk has one trailing zero after the STR entry.
            file.Set("FAMs", cohort.Family, bytes);
            changed = true;
        }
    }
    if (!changed) return true;
    neighborhood.After = file.Write();
    changes.push_back(std::move(neighborhood));
    if (!Transaction::CommitStudioPopulation(root, changes, error)) return false;
    published = true;
    return true;
}

// FIX(sims) QA4: Hot Date downtownies (family 2000). Downtown's ped markers ('Can this person visit?', ExpansionPack3
// PedMarkers.iff) bring any adult who lives in a house plus neighbours of family 2000; the Unleashed visitor trolley
// brings family 2000 and the tourists 3000..3009. TemplateNPCs has six archetypes (Bombshell, DonJuan, Fatale,
// LoungeL, Party, WallFlower) in six looks each (F/M x Dark/Light/Medium, OBJD type 1024: their own outfit, fixed
// personality in 'Main', interests + job 15/3 in 'init tree' when family == 2000) and HDT_Generic (type 512: random
// personality/job in 'init tree' for any family >= 2000).
int VMTS1Travel::EnsureDowntownies(VM* vm, std::vector<std::string>* log)
{
    static const int16_t FAMILY_DOWNTOWN = 2000;
    static const uint32_t HDT_GENERIC_GUID = 0x4FD5DD92;
    // HDT_<kind>_<FD FL FM MD ML MM>.iff
    static const uint32_t Archetypes[6][6] = {
        { 0x8C340B32, 0x4FAEDC1B, 0x8EE50B33, 0x8E380B32, 0xE25BDC65, 0x88980B33 }, // Bombshell
        { 0x42640F64, 0x6DBBDC45, 0x4CE70F65, 0x43BF0F64, 0xA45DDCE9, 0x4E7D0F65 }, // DonJuan
        { 0xA3050F7C, 0x1EF6DCCA, 0xAECF0F7D, 0xAE600F7D, 0x6026DCD8, 0xA97F0F7A }, // Fatale
        { 0xEB4A0F4A, 0x0083DD03, 0xF6480F4B, 0xF4540F4A, 0x553CDD1E, 0xF7520F4B }, // LoungeL
        { 0xCD170F44, 0x9205DD6F, 0xC8350F45, 0xCF690F45, 0xCB9BDD71, 0xC9C90F45 }, // Party
        { 0x34ED0F5A, 0x7730DD59, 0x374A0F5B, 0x36910F5A, 0x4053DD55, 0x318F0F5B }, // WallFlower
    };
    static const CAS::CASSkin LookSkin[3] = { CAS::CASSkin::Dark, CAS::CASSkin::Light, CAS::CASSkin::Medium };
    auto content = FSO::Content::Content::Get();
    if (content == nullptr || content->WorldObjects->Get(HDT_GENERIC_GUID, true) == nullptr) return 0; // no Hot Date
    TownieMaker tm;
    if (!tm.Init(vm)) return 0;
    if (tm.perFamily[FAMILY_DOWNTOWN] >= DOWNTOWNIES) return 0;
    int start = tm.perFamily[FAMILY_DOWNTOWN];
    tm.BeginPopulation(FSO::Files::LoadProgress::HotDate, start > 0, size_t(DOWNTOWNIES - start), FAMILY_DOWNTOWN);
    for (int i = start; i < DOWNTOWNIES && tm.perFamily[FAMILY_DOWNTOWN] < DOWNTOWNIES; i++) {
        if (i < DOWNTOWN_ARCHETYPES) {
            // one archetype of each kind per gender (kind i % 6, female for the first six), random skin tone
            int kind = i % 6, female = (i / 6) % 2 == 0 ? 1 : 0, skin = tm.rnd(3);
            uint32_t guid = Archetypes[kind][(female ? 0 : 3) + skin];
            std::vector<uint8_t> raw;
            std::vector<FSO::Content::TS1::RawIffChunk> chunks;
            std::vector<std::string> bs;
            if (content->WorldObjects->Get(guid, true) != nullptr && TS1CharacterFiles::LoadObjectIff(guid, raw) &&
                FSO::Content::TS1::RawIff::Parse(raw, chunks))
                if (auto k = FSO::Content::TS1::RawIff::Find(chunks, "STR#", 200)) bs = FSO::Content::TS1::RawIff::ReadSTRValues(k->Data);
            if (bs.size() >= 15) {
                CAS::CASSimDesc sim;
                sim.Age = CAS::CASAge::Adult;
                sim.Gender = female ? CAS::CASGender::Female : CAS::CASGender::Male;
                sim.Skin = LookSkin[skin];
                tm.RandomPersonality(sim); // the archetype's 'Main' sets its own personality
                sim.FirstName = tm.PickName(female ? 151 : 150, female ? "Jane" : "John");
                // body type from the archetype's body mesh ("B402FAfit_bmbshl01" -> "fit")
                std::string body = bs[1], type = "fit";
                auto p = body.find(female ? "FA" : "MA");
                if (p != std::string::npos && p + 5 <= body.size()) {
                    type = body.substr(p + 2, 3);
                    std::transform(type.begin(), type.end(), type.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });
                }
                TownieMaker::AddWardrobe(bs, female != 0, type, sim.Skin);
                if (tm.Make(guid, sim, FAMILY_DOWNTOWN, bs, {}) != nullptr) continue;
            }
        }
        if (tm.MakeRandom(HDT_GENERIC_GUID, FAMILY_DOWNTOWN, CAS::CASAge::Adult, 150, 151) == nullptr) break;
    }
    tm.EndPopulation();
    if (log && tm.made > 0) {
        char buf[160];
        snprintf(buf, sizeof buf, "Downtown townies: %d created (now %d)", tm.made, tm.perFamily[FAMILY_DOWNTOWN]);
        log->push_back(buf);
    }
    return tm.made;
}

// FIX(sims) QA4: Vacation tourists. VacationPedMarker 'Create a Tourist Family' brings a whole family 3000 + (1..5)
// - 1 whose members exist as neighbours (no BHAV creates them); the mailbox, phone and shuttle van accept 3000..3009.
// No TemplateNPCs template is a tourist; HDT_Generic's 'init tree' handles every family >= 2000 (and PersonGlobals
// 'Init NPC Jobs' families 3000..3010), so the tourists are cloned from it with Live.iff's tourist names.
int VMTS1Travel::EnsureTourists(VM* vm, std::vector<std::string>* log)
{
    static const uint32_t HDT_GENERIC_GUID = 0x4FD5DD92;
    auto content = FSO::Content::Content::Get();
    if (content == nullptr || content->WorldObjects->Get(HDT_GENERIC_GUID, true) == nullptr) return 0;
    TownieMaker tm;
    if (!tm.Init(vm)) return 0;
    int families = 0, existing = 0;
    for (int f = 0; f < TOURIST_FAMILIES; f++) existing += tm.perFamily[(int16_t)(3000 + f)] > 0;
    tm.BeginPopulation(FSO::Files::LoadProgress::Vacation, existing > 0, size_t(TOURIST_FAMILIES - existing)); // one step per family
    for (int f = 0; f < TOURIST_FAMILIES; f++) {
        int16_t fam = (int16_t)(3000 + f);
        if (tm.perFamily[fam] > 0) continue;
        std::string surname = tm.PickName(160, "Tourist");
        int adults = 1 + tm.rnd(2), kids = tm.rnd(3);
        if (adults + kids > 4) kids = 4 - adults;
        bool ok = true;
        for (int i = 0; i < adults + kids && ok; i++) {
            bool kid = i >= adults;
            ok = tm.MakeRandom(HDT_GENERIC_GUID, fam, kid ? CAS::CASAge::Child : CAS::CASAge::Adult,
                               kid ? 163 : 161, kid ? 164 : 162, surname) != nullptr;
        }
        if (!ok) break;
        families++;
        tm.StepPopulation();
    }
    tm.EndPopulation();
    if (log && tm.made > 0) {
        char buf[160];
        snprintf(buf, sizeof buf, "Vacation tourists: %d created in %d families", tm.made, families);
        log->push_back(buf);
    }
    return tm.made;
}

// FIX(sims) QA4: Makin' Magic townies (family 6000). PedMarkersMagic 'Can this person visit?' brings adults who live
// in a house and neighbours of family 6000 (also ClownPortal 'Only Townies'); the template is
// TemplateNPCs/MMClownieGeneric.iff (OBJD type 4096), whose 'init tree' gives family 6000 MagiCoins / ingredients,
// a job and skills. Names: Live.iff STR# 181/182.
int VMTS1Travel::EnsureMagicTownies(VM* vm, std::vector<std::string>* log)
{
    static const int16_t FAMILY_MAGIC = 6000;
    static const uint32_t MM_GENERIC_GUID = 0x22320029;
    auto content = FSO::Content::Content::Get();
    if (content == nullptr || content->WorldObjects->Get(MM_GENERIC_GUID, true) == nullptr) return 0;
    TownieMaker tm;
    if (!tm.Init(vm)) return 0;
    const int existing = tm.perFamily[FAMILY_MAGIC];
    tm.BeginPopulation(FSO::Files::LoadProgress::MagicTown, existing > 0, size_t(std::max(0, MAGIC_TOWNIES - existing)), FAMILY_MAGIC);
    while (tm.perFamily[FAMILY_MAGIC] < MAGIC_TOWNIES)
        if (tm.MakeRandom(MM_GENERIC_GUID, FAMILY_MAGIC, CAS::CASAge::Adult, 181, 182) == nullptr) break;
    tm.EndPopulation();
    if (log && tm.made > 0) {
        char buf[160];
        snprintf(buf, sizeof buf, "Magic Town townies: %d created (now %d)", tm.made, tm.perFamily[FAMILY_MAGIC]);
        log->push_back(buf);
    }
    return tm.made;
}

int VMTS1Travel::EnsureTownies(VM* vm, int house, std::vector<std::string>* log)
{
    int made = 0;
    // As in the original, arriving by taxi, bus or phone fills the townies without a population dialog: only the
    // neighbourhood map (vm == nullptr) shows them, before it opens a lot.
    struct QuietPopulation {
        std::function<void(int, bool, size_t, size_t)> saved;
        explicit QuietPopulation(bool quiet) { if (quiet) { saved = FSO::Files::LoadProgress::PopulationSink; FSO::Files::LoadProgress::PopulationSink = nullptr; } }
        ~QuietPopulation() { if (saved) FSO::Files::LoadProgress::PopulationSink = saved; }
    } quiet(vm != nullptr);
    bool downtown = house >= 21 && house <= 39, vacation = house >= 40 && house <= 49, oldTown = house >= 50 && house <= 80;
    if (downtown || oldTown) made += EnsureDowntownies(vm, log);
    if (vacation || oldTown) made += EnsureTourists(vm, log);
    if (house >= 90 && house <= 99) made += EnsureMagicTownies(vm, log);
    // Front-end population happens outside a lot save. Persist its new roster
    // before the player can leave the map or quit; retry a failed publication
    // on a later front-end population request without making duplicate NPCs.
    if (!vm) {
        static std::set<std::string> pendingRosters;
        if (auto* provider = VMTS1Neighbourhood::Provider()) {
            const auto path = provider->UserPath + "/Neighborhood.iff";
            if (made > 0) pendingRosters.insert(path);
            if (pendingRosters.count(path)) {
                std::string error;
                if (FSO::Content::TS1::TS1NeighbourhoodWriter::SaveRoster(provider, path, &error))
                    pendingRosters.erase(path);
                else {
                    std::fprintf(stderr, "townies: unable to publish the neighbourhood roster: %s\n", error.c_str());
                    if (log) log->push_back("Townie roster publication failed: " + error);
                }
            }
        }
    }
    return made;
}

}}}}
