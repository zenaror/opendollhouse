/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.SimAntics.Primitives.VMGenericTS1Call — see VMGenericTS1Call.h
// TS1(sims): translated from FreeSO (tso.simantics/Primitives/VMGenericTS1Call.cs, MPL-2.0) where FreeSO has
// code; the rest is new and marked TS1(sims) with the BHAVs it was derived from.
#include "simantics/primitives/VMGenericTS1Call.h"
#include <algorithm>
#include <cstdlib>
#include <memory>
#include <string>
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMSimanticsException.h"
#include "simantics/engine/VMTS1Neighbourhood.h"
#include "simantics/engine/VMTS1Travel.h"
#include "simantics/engine/VMTS1MotiveEffects.h"
#include "simantics/engine/VMTS1Outfits.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/model/VMPersonDataVariable.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/FAMI.h"
#include "files/formats/iff/chunks/NBRS.h"
#include "files/formats/iff/chunks/NGBH.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "files/formats/iff/chunks/STR.h"

namespace FSO { namespace SimAntics { namespace Primitives {
using namespace FSO::SimAntics::Engine;
using namespace FSO::SimAntics::Model;
using FSO::SimAntics::Engine::Utils::VMTS1Neighbourhood;
using FSO::SimAntics::Engine::Utils::VMTS1Travel;
using FSO::SimAntics::Engine::Utils::VMTS1Outfits;
using FSO::Files::Formats::IFF::Chunks::STR;

namespace {
template<class T> T* NotNull(T* e, VMStackFrame* context) {
    if (e == nullptr) throw VMSimanticsException("NullReferenceException", context);
    return e;
}
// C# hard cast `(VMAvatar)x`
VMAvatar* AvatarCast(VMEntity* e, VMStackFrame* context) {
    if (e == nullptr) return nullptr;
    auto r = dynamic_cast<VMAvatar*>(e);
    if (r == nullptr) throw VMSimanticsException("InvalidCastException", context);
    return r;
}

// skills in fame.iff order (Cooking, Repair, Charisma, Body, Logic, Creativity) -> person data (Behavior.iff STR#200)
const int FameSkillPD[6] = { 10, 12, 11, 17, 18, 15 };
const int PD_FAME_SCORE = 80, PD_FAME_LEVEL = 81, PD_FAME_HIGHWATER = 82;
const int16_t MAX_FAME_LEVEL = 10; // fame.iff STR#1: Nobody .. Superstar (0 - 5 stars in half stars)

/// Sum of the star power (stars) of the Sim's friends: neighbours it has a daily relationship >= 50 with.
int32_t FriendStarPower(VMAvatar* avatar) {
    auto prov = VMTS1Neighbourhood::Provider();
    if (prov == nullptr || prov->Neighbors == nullptr) return 0;
    auto me = VMTS1Neighbourhood::NeighborIDOf(avatar);
    if (me <= 0) return 0;
    int32_t halfStars = 0;
    for (auto& n : prov->Neighbors->Entries) {
        if (n->NeighbourID == me) continue;
        auto rel = VMTS1Neighbourhood::GetRelationship(me, n->NeighbourID, false);
        if (rel == nullptr || rel->empty() || (*rel)[0] < 50) continue;
        auto live = VMTS1Neighbourhood::FindAvatarForNeighbor(avatar->Thread ? avatar->Thread->Context->VM : nullptr, n->NeighbourID);
        int16_t level = (live != nullptr) ? live->GetPersonData((VMPersonDataVariable)PD_FAME_LEVEL)
            : (((int32_t)n->PersonData.size() > PD_FAME_LEVEL) ? n->PersonData[PD_FAME_LEVEL] : (int16_t)0);
        halfStars += std::max<int16_t>(0, level);
    }
    return halfStars / 2;
}
}

int16_t VMGenericTS1Call::FameLevelFor(VMAvatar* avatar, int16_t level, bool promote)
{
    const auto& t = FSO::Content::Content::Get()->GetFameTuning();
    auto score = avatar->GetPersonData((VMPersonDataVariable)PD_FAME_SCORE);
    if (promote) {
        int32_t friends = -1;
        while (level < MAX_FAME_LEVEL && level < (int16_t)t.ScoreNeeded.size()) {
            // the requirement row `level` gets the Sim from `level` to `level + 1`
            if (score < t.ScoreNeeded[level]) break;
            if (level < (int16_t)t.FriendPowerNeeded.size() && t.FriendPowerNeeded[level] > 0) {
                if (friends < 0) friends = FriendStarPower(avatar);
                if (friends < t.FriendPowerNeeded[level]) break;
            }
            bool skills = true;
            if (level < (int16_t)t.SkillsNeeded.size()) {
                auto& row = t.SkillsNeeded[level];
                for (size_t i = 0; i < row.size() && i < 6; i++)
                    if (avatar->GetPersonData((VMPersonDataVariable)FameSkillPD[i]) / 100 < row[i]) { skills = false; break; }
            }
            if (!skills) break;
            level++;
        }
    } else {
        while (level > 0 && level - 1 < (int16_t)t.ScoreNeeded.size() && score < t.ScoreNeeded[level - 1]) level--;
    }
    return level;
}

VMPrimitiveExitCode VMGenericTS1Call::Execute(VMStackFrame* context, VMGenericTS1CallMode call)
{
    auto vm = context->VM();
    auto prov = VMTS1Neighbourhood::Provider();
    switch (call) {
        case VMGenericTS1CallMode::HouseTutorialComplete: //0
            // TS1(sims): FreeSO leaves this empty. The Newbie house (UserData House07, SIMI global 26 'Is Tutorial
            // House' = 1) runs the tutorial; Tutorial.iff 'cancel tutorial' / the last lesson call this, after which the
            // house is an ordinary lot (the phone plugins check global 26 before offering Go Downtown / Vacation /...).
            vm->SetGlobalValue(26, 0);
            VMTS1Travel::Signal(vm, VMTS1Travel::EventTutorialComplete, 0);
            break;
        case VMGenericTS1CallMode::PullDownTaxiDialog: //3
            // TS1(sims): the ped markers call this once the travellers are on the lot (PedMarkers 'main - middle
            // ped marker', VacationPedMarker / NeighborhoodPedMarker 'Main - Family Spawn'): the transit screen goes.
            return VMPrimitiveExitCode::GOTO_TRUE;
        /*
       MakeNewNeighbor = 7, //this one is "depracated". there's a dedicated primitive for this.
       FamilyTutorialComplete = 8,
       ArchitectureTutorialComplete = 9, */
        case VMGenericTS1CallMode::DisableBuildBuy: //10
            vm->SetTS1BuildBuyLock(context->Caller, true);
            break;
        case VMGenericTS1CallMode::EnableBuildBuy: //11
            vm->SetTS1BuildBuyLock(context->Caller, false);
            break;
        case VMGenericTS1CallMode::MyRoutingFootprintEqualsTemp0: { //15
            auto avatar = AvatarCast(context->Caller, context);
            if (avatar) {
                const auto requested = context->Thread->TempRegisters[0];
                avatar->SetPersonData(VMPersonDataVariable::RouteFootprintMask, requested);
                avatar->SetPersonData(VMPersonDataVariable::FootprintExtension, 0);
                if (!requested) avatar->RefreshTS1Footprint();
            }
            break;
        }
        // 16. Change Normal Outfit
        case VMGenericTS1CallMode::ChangeToLotInTemp0: { //17
            //-1 is this family's home lot
            return VMTS1Travel::RequestLotSwitch(vm, dynamic_cast<VMAvatar*>(context->Caller),
                context->Thread->TempRegisters[0], context) ? VMPrimitiveExitCode::GOTO_TRUE_NEXT_TICK
                                                            : VMPrimitiveExitCode::GOTO_FALSE;
        }
        case VMGenericTS1CallMode::BuildTheDowntownSimAndPlaceObjIDInTemp0: { //18
            //spawn downtown sim out of world
            context->Thread->TempRegisters[0] = 0;
            if (prov == nullptr) break;
            auto& crossDataDT = prov->GameState;
            // TS1(sims): no Sim is travelling (the lot was opened directly): nobody to build. FreeSO would
            // dereference a null avatar here (reset); the ped marker loops on temp 0 == 0 instead.
            if (crossDataDT.DowntownSimGUID == 0 || crossDataDT.ActiveFamily == nullptr) break;
            VMAvatar* control = nullptr;
            for (auto e : vm->Entities) { // TS1(sims): build it once
                auto a = dynamic_cast<VMAvatar*>(e);
                if (a != nullptr && !a->Dead && a->Object->OBJ->GUID == crossDataDT.DowntownSimGUID) { control = a; break; }
            }
            if (control == nullptr) control = VMTS1Travel::CreatePerson(vm, crossDataDT.DowntownSimGUID);
            if (control == nullptr) break;
            if (VMTS1Travel::IsWholeFamilyTransit(crossDataDT.LotTransitInfo))
                crossDataDT.ActiveFamily->SelectWholeFamily();
            else crossDataDT.ActiveFamily->SelectOneMember(crossDataDT.DowntownSimGUID);
            VMTS1Travel::ActivateFamily(vm, crossDataDT.ActiveFamily);
            if (VMTS1Travel::IsWholeFamilyTransit(crossDataDT.LotTransitInfo)) VMTS1Travel::VerifyFamily(vm);
            control->SetPersonData((VMPersonDataVariable)VMTS1Neighbourhood::PD_FAMILY_NUMBER, (int16_t)crossDataDT.ActiveFamily->ChunkID);
            VMTS1Travel::SelectSim(vm, control);
            context->Thread->TempRegisters[0] = vm->GetGlobalValue(3);
            // FreeSO Generic Sims Call 18: focus the actual selected traveller,
            // including one already admitted to this live session.
            VMTS1Travel::FocusCamera(vm, vm->GetObjectById(vm->GetGlobalValue(3)));
            break;
        }
        case VMGenericTS1CallMode::SpawnTakeBackHomeDataOfPersonInTemp0: //20
        case VMGenericTS1CallMode::SpawnDowntownDateOfPersonInTemp0: { //19
            auto ntarget = AvatarCast(vm->GetObjectById(context->Thread->TempRegisters[0]), context);
            context->Thread->TempRegisters[0] = -1;
            if (!ntarget) return VMPrimitiveExitCode::GOTO_FALSE;
            const auto trip = call == VMGenericTS1CallMode::SpawnTakeBackHomeDataOfPersonInTemp0
                ? VMTS1Travel::CompanionTrip::Home : VMTS1Travel::CompanionTrip::Outward;
            if (auto* companion = VMTS1Travel::SpawnCompanion(vm,
                ntarget->GetPersonData(VMPersonDataVariable::NeighborId), trip))
                context->Thread->TempRegisters[0] = companion->ObjectID;
            break;
        }
        case VMGenericTS1CallMode::SpawnInventorySimDataEffects: { //21
            auto eperson = AvatarCast(vm->GetObjectById(context->Thread->TempRegisters[0]), context);
            if (!eperson) return VMPrimitiveExitCode::GOTO_TRUE;
            const auto* family = prov ? prov->GameState.ActiveFamily : nullptr;
            const auto house = vm->GetGlobalValue(VMTS1Neighbourhood::GLOBAL_CURRENT_HOUSE);
            const uint32_t owner = context->CodeOwner ? context->CodeOwner->GUID : 0;
            const auto routine = context->Routine ? context->Routine->ID : 0;
            const auto pc = context->InstructionPointer;
            const bool fromVacationFamilyArrival = family &&
                VMTS1Travel::IsVacationLot(house) &&
                owner == 0x7465CB76u && routine == 4128 && pc == 52 &&
                std::find(family->RuntimeSubset.begin(), family->RuntimeSubset.end(), eperson->Object->OBJ->GUID) !=
                    family->RuntimeSubset.end();
            // The caller and the wagon follower apply their own effects
            // just before their respective return trees reset the outfit.
            const bool returnsHome = (owner == 0xABA9DF4Au && routine == 4100 && pc == 14) ||
                (owner == 0xA7C2E4B1u && routine == 4106 && pc == 21);
            const bool fromVacationReturn = returnsHome && family &&
                house == family->HouseNumber && context->Caller == eperson &&
                std::find(family->FamilyGUIDs.begin(), family->FamilyGUIDs.end(), eperson->Object->OBJ->GUID) !=
                    family->FamilyGUIDs.end();
            using Arrival = Engine::Utils::TS1ArrivalEffectsContext;
            auto arrival = Arrival::Other;
            if (fromVacationFamilyArrival) arrival = Arrival::VacationFamily;
            else if (fromVacationReturn) arrival = Arrival::VacationReturn;
            else if (VMTS1Travel::IsStudioFameArrival(*context, *eperson)) arrival = Arrival::StudioCaller;
            VMTS1Travel::RestoreArrivalEffects(*eperson, arrival);
            return VMPrimitiveExitCode::GOTO_TRUE;
        }
        case VMGenericTS1CallMode::SelectDowntownLot: //22
            //TODO: this is a pre-unleashed system I believe. likely need to add this if we want to support older TS1 versions (need testers)
            return VMPrimitiveExitCode::GOTO_TRUE;
        case VMGenericTS1CallMode::GetDowntownTimeFromSOInventory: { //23
            // DVD 450b6b reads the caller's hour, consumes it, then checks
            // the minute. An absent entry leaves the corresponding temp
            // unchanged. Call 21 deliberately leaves both clock records.
            auto* person = AvatarCast(context->Caller, context);
            auto* inventory = person && prov
                ? prov->GetInventoryByNID(person->GetPersonData(VMPersonDataVariable::NeighborId)) : nullptr;
            if (!inventory) return VMPrimitiveExitCode::GOTO_TRUE;
            const auto take = [&](uint32_t slot, int16_t& value) {
                const auto found = std::find_if(inventory->begin(), inventory->end(), [slot](const auto& item) {
                    return item.Type == int32_t(VMTS1Travel::SIMDATA_TYPE) && item.GUID == slot;
                });
                if (found == inventory->end()) return false;
                value = int16_t(found->Count);
                inventory->erase(found);
                return true;
            };
            auto& temps = context->Thread->TempRegisters;
            if (take(VMTS1Travel::SLOT_HOURS, temps[0]))
                take(VMTS1Travel::SLOT_MINUTES, temps[1]);
            return VMPrimitiveExitCode::GOTO_TRUE;
        }
        case VMGenericTS1CallMode::HotDateChangeSuitsPermanentlyCall: { //24
            //temp 0: outfit type
            //temp 1: outfit index
            // TS1(sims): FreeSO VMTS1PurchasableOutfitHelper.SetSuit (simantics/engine/VMTS1Outfits). Returns the
            // previous index in temp 1. An index the Sim cannot wear changes nothing.
            auto r = VMTS1Outfits::SetSuit(AvatarCast(context->Caller, context), context->Thread->TempRegisters[0], context->Thread->TempRegisters[1]);
            context->Thread->TempRegisters[1] = (r == -2) ? (int16_t)-1 : r;
            return VMPrimitiveExitCode::GOTO_TRUE;
        }
        // 25. SaveSimPersistentData (motives, relationships?) — VMGenericTSOCall
        case VMGenericTS1CallMode::BuildVacationFamilyPutFamilyNumInTemp0: { //26
            //in our implementation, vacation lots build the family in the same way as normal lots.
            if (prov == nullptr) break;
            auto& crossData2 = prov->GameState;
            // TS1(sims): nobody travelling (the lot was opened directly): no family to build.
            // The ped marker has no "nobody came" branch (the original never opens a vacation lot without visitors):
            // wait here until a family arrives (VMTS1Travel::Arrive) instead of resetting it.
            if (crossData2.ActiveFamily == nullptr || crossData2.DowntownSimGUID == 0)
                return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
            if (VMTS1Travel::IsWholeFamilyTransit(crossData2.LotTransitInfo)) {
                crossData2.ActiveFamily->SelectWholeFamily();
                VMTS1Travel::ActivateFamily(vm, crossData2.ActiveFamily);
                context->Thread->TempRegisters[0] = vm->GetGlobalValue(9);

                //set to 1 if we spawned a whole family.
                //seems to be from globals 34 on the lot we exited. Magic town uses 0 for a single sim, and 1 for whole family
                //(blimp, though 1 is still set for whole family when theres only one person in it!)

                VMTS1Travel::VerifyFamily(vm);
                for (auto e : vm->Entities) {
                    auto a = dynamic_cast<VMAvatar*>(e);
                    if (a != nullptr && a->Object->OBJ->GUID == crossData2.DowntownSimGUID) { VMTS1Travel::SelectSim(vm, a); break; }
                }
            } else {
                // Saved visits already contain their traveller. Restarting the
                // arrival controller must select that avatar, not clone it.
                VMAvatar* control2=nullptr;
                for(auto e:vm->Entities) {
                    auto a=dynamic_cast<VMAvatar*>(e);
                    if(a && !a->Dead && a->Object->OBJ->GUID==crossData2.DowntownSimGUID) {control2=a;break;}
                }
                if(!control2) control2=VMTS1Travel::CreatePerson(vm,crossData2.DowntownSimGUID);
                if (control2 != nullptr) {
                    crossData2.ActiveFamily->SelectOneMember(crossData2.DowntownSimGUID);
                    VMTS1Travel::ActivateFamily(vm, crossData2.ActiveFamily);
                    VMTS1Travel::SelectSim(vm, control2);
                }
                context->Thread->TempRegisters[0] = vm->GetGlobalValue(3);
            }

            context->Thread->TempRegisters[1] = (int16_t)(VMTS1Travel::IsWholeFamilyTransit(crossData2.LotTransitInfo) ? 1 : 0);
            break;
        }
        case VMGenericTS1CallMode::ReturnNumberOfAvaiableVacationLotsInTemp0: //27
            //TODO: vacation lots are disabled when other people have saved the game there! that's what this primitive checks.
            context->Thread->TempRegisters[0] = 9;
            break;
        // 28. ReturnZoningTypeOfLotInTemp0 — VMGenericTSOCall
        case VMGenericTS1CallMode::SetStackObjectsSuit: { //29
            // suit type in temp0, suit index in temp1. Returns old index in temp1. (FreeSO)
            auto r = VMTS1Outfits::SetSuit(AvatarCast(context->StackObject, context), context->Thread->TempRegisters[0], context->Thread->TempRegisters[1]);
            context->Thread->TempRegisters[1] = (r == -2) ? (int16_t)-1 : r;
            return VMPrimitiveExitCode::GOTO_TRUE;
        }
        case VMGenericTS1CallMode::GetStackObjectsSuit: //30
            context->Thread->TempRegisters[1] = VMTS1Outfits::GetSuitIndex(AvatarCast(context->StackObject, context), context->Thread->TempRegisters[0]);
            return VMPrimitiveExitCode::GOTO_TRUE;
        case VMGenericTS1CallMode::CountStackObjectSuits: //31
            // FreeSO writes the count to temp 0 (the label says temp 1; no shipped BHAV calls it).
            context->Thread->TempRegisters[0] = VMTS1Outfits::CountSuits(AvatarCast(context->StackObject, context), context->Thread->TempRegisters[0]);
            return VMPrimitiveExitCode::GOTO_TRUE;
        case VMGenericTS1CallMode::CreatePurchasedPetsNearOwner: { //32
            auto fam = VMTS1Neighbourhood::CurrentFamily(vm);
            if (fam == nullptr) return VMPrimitiveExitCode::GOTO_TRUE;
            fam->SelectWholeFamily();
            VMTS1Travel::VerifyFamily(vm);
            return VMPrimitiveExitCode::GOTO_TRUE;
        }
        // 33. AddToFamilyInTemp0 — VMGenericTSOCall
        case VMGenericTS1CallMode::PromoteFameIfNeeded: //34
        case VMGenericTS1CallMode::DemoteFameIfNeeded: { //36
            // TS1(sims): Superstar. Global 'Adjust Stack Object's Fame 1.8', ControllerStudioLot / PhonePluginStudioLots
            // 'Promotion Check', Charms 'Local adjust fame': the stack object's (else the caller's) star level (person data
            // 81) follows its fame score (80) and, for promotions, its friends' star power and skills, by the tables of
            // GameData/fame.iff; true = the level changed (the callers then show the promotion/demotion message).
            auto ava = dynamic_cast<VMAvatar*>(context->StackObject);
            if (ava == nullptr) ava = dynamic_cast<VMAvatar*>(context->Caller);
            if (ava == nullptr) return VMPrimitiveExitCode::GOTO_FALSE;
            auto old = ava->GetPersonData((VMPersonDataVariable)PD_FAME_LEVEL);
            auto level = FameLevelFor(ava, old, call == VMGenericTS1CallMode::PromoteFameIfNeeded);
            if (level == old) return VMPrimitiveExitCode::GOTO_FALSE;
            ava->SetPersonData((VMPersonDataVariable)PD_FAME_LEVEL, level);
            if (level > ava->GetPersonData((VMPersonDataVariable)PD_FAME_HIGHWATER)) ava->SetPersonData((VMPersonDataVariable)PD_FAME_HIGHWATER, level);
            VMTS1Travel::Signal(vm, VMTS1Travel::EventFameChanged, ava->ObjectID);
            return VMPrimitiveExitCode::GOTO_TRUE;
        }
        case VMGenericTS1CallMode::TakeTaxiHook: //35
            //not sure where this one is called, seems to have been added for studiotown
            break;
        case VMGenericTS1CallMode::CancelPieMenu: //37
            VMTS1Travel::Signal(vm, VMTS1Travel::EventCancelPieMenu, context->Caller ? context->Caller->ObjectID : 0); // TS1(sims)
            break;
        case VMGenericTS1CallMode::GetTokensFromString: { //38
            // TS1(sims): Makin' Magic. MagicMasterSpells 'Get Ingredients for Spell' / 'Get Spell From Ingredients' /
            // 'Get Ingredients for PressOven' / 'Get Recipe From Ingredients': temp 0 = STR# of the running object
            // (3 adult spell recipes, 4 kid charm recipes, 5/6 nectar & oven recipes), temp 1 = entry. The entry's comma
            // separated numbers go to temp 1, 2, 3...; temp 0 = how many (-1 when the table/entry does not exist).
            auto& temps = context->Thread->TempRegisters;
            auto table = context->ScopeResource()->Get<STR>((uint16_t)temps[0]);
            if (table == nullptr || temps[1] < 0 || temps[1] >= table->Length()) { temps[0] = -1; break; }
            auto str = table->GetString(temps[1]);
            int16_t n = 0;
            size_t p = 0;
            while (p < str.size() && n < (int16_t)temps.size() - 1) {
                auto c = str.find(',', p);
                auto tok = str.substr(p, (c == std::string::npos) ? std::string::npos : c - p);
                char* end = nullptr;
                auto v = strtol(tok.c_str(), &end, 10);
                if (end != tok.c_str()) temps[1 + n++] = (int16_t)v;
                if (c == std::string::npos) break;
                p = c + 1;
            }
            temps[0] = n;
            break;
        }
        case VMGenericTS1CallMode::ChildToAdult: { //39
            // TS1(sims): FreeSO leaves this empty. Temp 0 = the child (CharmsKid 'Grow Me', SocialsMagic 'Magic -
            // Kid to Adult'); Temp 1 = the grown Sim's object id (the charm then finds it a location). Same object.
            auto kid = dynamic_cast<VMAvatar*>(vm->GetObjectById(context->Thread->TempRegisters[0]));
            if (!VMTS1Outfits::ChildToAdult(kid, vm->Context)) return VMPrimitiveExitCode::GOTO_FALSE;
            context->Thread->TempRegisters[1] = kid->ObjectID;
            return VMPrimitiveExitCode::GOTO_TRUE;
        }
        case VMGenericTS1CallMode::PetToAdult: { //40
            auto pet = dynamic_cast<VMAvatar*>(vm->GetObjectById(context->Thread->TempRegisters[0]));
            if (!VMTS1Outfits::PetToAdult(pet)) return VMPrimitiveExitCode::GOTO_FALSE;
            context->Thread->TempRegisters[1] = pet->ObjectID;
            return VMPrimitiveExitCode::GOTO_TRUE;
        }
        case VMGenericTS1CallMode::HeadFlush: //41
            VMTS1Travel::Signal(vm, VMTS1Travel::EventHeadFlush, context->Caller ? context->Caller->ObjectID : 0); // TS1(sims)
            break;
        case VMGenericTS1CallMode::MakeTemp0SelectedSim: { //42
            //right now assume there's only one ts1 client, and that's us.
            auto target = vm->GetObjectById(context->Thread->TempRegisters[0]);
            if (target == nullptr || dynamic_cast<VMGameObject*>(target) != nullptr) return VMPrimitiveExitCode::GOTO_FALSE;
            VMTS1Travel::SelectSim(vm, static_cast<VMAvatar*>(target));
            return VMPrimitiveExitCode::GOTO_TRUE;
        }
        case VMGenericTS1CallMode::FamilySpellsIntoController: //43
            // TS1(sims): FreeSO leaves this empty. Called by the Magic Controller ('init tree' / 'load', on lots
            // with a family) to restore the family's made spells into its attributes 0..5.
            VMTS1Travel::LoadFamilySpells(vm, context->Caller);
            break;
        default:
            break;
    }
    return VMPrimitiveExitCode::GOTO_TRUE;
}

}}}
