#include "app/ui/DesktopFamilyFriends.h"
#include "content/TS1FriendshipThreshold.h"
#include "simantics/utils/VMLotDemolitionScope.h"
/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — see LotSession.h
#include "files/SafeFile.h" // FIX(sims) SAVE
#include "files/LoadProgress.h"
#include <algorithm>
#include "app/LotSession.h"
#include "common/VitaLotTrace.h"
#include "common/VitaVmMetadataTrace.h"
#if defined(__vita__)
#include <malloc.h>
#include "common/VitaMemoryTrace.h"
#include "vitaboy/content/TS1AvatarProvider.h"
#include "files/FilePool.h"
#endif
#include "app/Input.h"
#include "app/build/PackedBuildField.h"
#include "app/front/GameOptions.h"
#include "app/front/FrontEnd.h"
#include "app/front/FrontAudio.h"
#include "app/UISounds.h"
#include "core/LotOpenPolicy.h"
#include "files/formats/iff/chunks/FAMI.h"
#include "files/formats/iff/chunks/HOUS.h"
#include "files/formats/iff/chunks/NBRS.h"
#include "app/ui/OriginalPhonebook.h"
#include "phonebook_candidates.hpp"
#include "app/ui/OriginalDialogText.h"
#include "files/formats/iff/chunks/SIMI.h"
#include "files/formats/iff/chunks/STR.h"
#include "app/WorldPicking.h"
#include "app/live/UIHeadlineRenderer.h"
#include "simantics/engine/VMTS1Neighbourhood.h"
#include "simantics/primitives/VMTS1Budget.h"
#include "simantics/primitives/VMAnimateSim.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "simantics/VM.h"
#include "simantics/primitives/VMSpecialEffect.h"
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "simantics/model/VMRuntimeHeadline.h"
#include "simantics/model/VMDialogInfo.h"
#include "simantics/utils/VMWorldActivator.h"
#include "simantics/utils/VMTS1InteractionCheckpoint.h"
#include "files/formats/iff/chunks/ODHI.h"
#include "files/formats/iff/chunks/OBJM.h"
#include "simantics/utils/VMArchitectureTools.h"
#include "simantics/utils/VMOriginalRoomCut.h"
#include "simantics/utils/VMBuildWallHistory.h"
#include "simantics/utils/VMTS1FamilyLoader.h"
#include "common/TS1/TS1LotPictures.h"
#include "common/TS1/TS1RoofLighting.h"
#include "simantics/engine/VMTS1Travel.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMTS1Outfits.h"
#include "simantics/engine/VMQueuedAction.h"
#include "simantics/engine/VMDialogOperand.h"
#include "files/formats/iff/IffFile.h"
#include "world/World.h"
#if defined(ODH_VITA_TERRAIN_STRIPS)
#include "world/PortableScene.h"
#include "world/utils/PortableRasterRows.h"
#endif
#include "world/utils/TriangleRaster.h"
#include "world/model/Blueprint.h"
#include "world/components/AvatarComponent.h"
#include <unordered_set>
#include <tuple>
#include "simantics/VMClock.h"
#include "app/front/FrontStrings.h"
#include "simantics/model/VMStackObjectVariable.h"
#include "files/formats/iff/chunks/OBJD.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <type_traits>

namespace simapp {

std::optional<int> original::FamilyFriendsSnapshot(LotSession& session) {
    if (!session.HasFamilyBudget()) return {};
    auto* content=FSO::Content::Content::Get();
    if (!content) return {};
    auto* provider=content->Neighborhood.get();
    if (!provider || !provider->Neighbors) return {};
    auto* family=provider->GameState.ActiveFamily;
    if (!family) family=provider->GetFamilyForHouse(session.HouseNumber);
    if (!family) return {};
    return DesktopFamilyFriendCount(*family,*provider->Neighbors,FSO::Content::TS1::FriendshipThreshold(*content));
}


using namespace FSO::SimAntics;
using FSO::LotView::Model::LotTilePos;
using FSO::LotView::Model::Direction;
using FSO::LotView::WorldZoom;
using FSO::LotView::WorldRotation;

static const uint32_t GOTO_GUID = 0x000007C4; // UILotControl.GOTO_GUID

static st::Vector2 EditorCameraRotationOffset(const FSO::LotView::WorldState& state) {
    // The DVD rotates the 64-by-64 ground mesh around its outer vertices,
    // while the native axes are rotated around tile (0, 0).
    const auto& space = state.WorldSpace;
    const float x = 64.0f * space.TilePxWidthHalf;
    const float y = 64.0f * space.TilePxHeightHalf;
    switch (state.Rotation()) {
        case WorldRotation::TopLeft: return {0, 0};
        case WorldRotation::TopRight: return {x, y};
        case WorldRotation::BottomRight: return {0, 2 * y};
        case WorldRotation::BottomLeft: return {-x, y};
    }
    return {};
}

static bool ValidCameraScroll(double offset) {
    // The DVD's scroll limits use its signed 16-bit viewport coordinates.
    return offset >= std::numeric_limits<int16_t>::min() && offset <= std::numeric_limits<int16_t>::max();
}

static void RestoreIdleAnimationInterrupts(const std::vector<VMAvatar*>& family) {
    for (auto* avatar : family) {
        if (!avatar || avatar->Dead || avatar->TS1ExternalAnimationClock || !avatar->Thread ||
            avatar->TS1ModelMotion.Kind != Engine::Routing::TS1MotionKind::None) continue;
        const auto& thread = *avatar->Thread;
        if (thread.ActiveQueueBlock >= 0 || thread.BlockingState || !thread.TS1ObjectUses.empty() ||
            thread.Stack.empty()) continue;
        const auto& frame = thread.Stack.back();
        if (!frame || frame->ActionTree || frame->Caller != avatar || frame->Callee != avatar ||
            !frame->Routine || frame->InstructionPointer >= frame->Routine->Instructions.size()) continue;
        const auto& instruction = frame->Routine->Instructions[frame->InstructionPointer];
        if (instruction.Opcode != 44) continue;
        const auto* operand = dynamic_cast<const Primitives::VMAnimateSimOperand*>(instruction.Operand.get());
        if (!operand || (operand->Mode() != 0 && operand->Mode() != 3)) continue;

        auto* clip = avatar->CurrentAnimationState();
        const auto& model = avatar->TS1AnimationController;
        if (!clip || clip->Loop || clip->EndReached || clip->TS1ScriptInterruptible ||
            (model.OriginalLifecycle && !model.ScriptActive)) continue;
        // The DVD equips a restored clip with the interruption default.
        // Reopen ordinary idle waits with that default, preserving authored
        // overrides and interactions already underway.
        if (std::none_of(clip->TimePropertyLists.begin(), clip->TimePropertyLists.end(), [](const auto& item) {
                return item.Properties.Get("interruptible") || item.Properties.Get("interruptable");
            })) clip->TS1ScriptInterruptible = -1;
    }
}

struct LotSession::BuildEdit {
    struct FloorCell {
        uint16_t Offset;
        uint8_t Story;
        uint16_t BeforePattern, AfterPattern;
        bool BeforePresent, AfterPresent;
    };
    struct TerrainCell {
        size_t Offset;
        int16_t BeforeHeight, AfterHeight;
    };
    struct RoofState {
        float Pitch;
        uint32_t Style;
        bool UserSet;
    };
    struct RoofChange {
        RoofState Before, After;
    };
    std::vector<FloorCell> Floors;
    std::vector<TerrainCell> Terrain;
    std::vector<uint8_t> TerrainGrass;
    std::vector<Utils::BuildWallEdit> Walls;
    struct PoolRimCell {
        size_t Offset;
        uint8_t Before, After;
        bool ReapplyOnRedo;
    };
    std::vector<PoolRimCell> PoolRim;
    std::vector<uint8_t> BeforePoolShape, AfterPoolShape;
    std::vector<int8_t> BeforePond, AfterPond;
    std::optional<RoofChange> Roof;
    int64_t BeforeBudget = 0, AfterBudget = 0;
    int BeforeSpent = 0, AfterSpent = 0;
    bool RestoreObjectEditBudget = false;
    std::function<bool(bool)> ChangeObject;
    std::function<void()> FinalizeObject;

    std::vector<PackedBuildField> Packed;
    template<class Visit>
    void VisitDeltas(Visit visit) {
        visit(Floors); visit(Terrain); visit(TerrainGrass); visit(PoolRim);
        visit(BeforePoolShape); visit(AfterPoolShape); visit(BeforePond); visit(AfterPond);
        for (auto& wall : Walls) {
            visit(wall.Cells); visit(wall.BeforeOrder); visit(wall.AfterOrder);
        }
    }
    void Compact() {
        if (!Packed.empty()) return;
        size_t index = 0;
        VisitDeltas([&](auto& values) { PackedBuildField::Pack(index++,values,Packed); });
    }
    bool Expand() {
        if (Packed.empty()) return true;
        auto visitPacked = [&](auto action) {
            size_t index = 0;
            auto field = Packed.begin();
            VisitDeltas([&](auto& values) {
                if (field != Packed.end() && field->Index == index) action(*field++,values);
                ++index;
            });
        };
        try {
            visitPacked([](const auto& field,auto& values) { field.Restore(values); });
        } catch (const std::exception&) {
            // The encoded entries remain intact for a later retry. No cursor,
            // VM object, purse or architecture mutation has happened yet.
            visitPacked([](const auto&,auto& values) { std::decay_t<decltype(values)>().swap(values); });
            return false;
        }
        Packed.clear();
        return true;
    }

    void ApplyFloors(VMArchitecture& arch, bool redo) const {
        for (const auto& cell : Floors) {
            FSO::LotView::Model::FloorTile floor;
            floor.Pattern = redo ? cell.AfterPattern : cell.BeforePattern;
            arch.SetFloor(cell.Offset % arch.Width, cell.Offset / arch.Width, cell.Story + 1, floor, true);
            arch.TS1FloorPresent[cell.Story][cell.Offset] = redo ? cell.AfterPresent : cell.BeforePresent;
        }
        if (!BeforePond.empty()) arch.TS1WaterTiles = redo ? AfterPond : BeforePond;
    }
};

LotSession::LotSession() {}

bool LotSession::ShowsFreeWillOption(int house, std::optional<int16_t> zoning) {
    using Engine::Utils::VMTS1Travel;
    if (house == 0 || zoning == 0) return true;
    if (VMTS1Travel::IsDowntownLot(house) || VMTS1Travel::IsStudioTownLot(house) ||
        VMTS1Travel::IsMagicTownVisitLot(house)) return false;
    return zoning == 1 || VMTS1Travel::IsVacationLot(house);
}

std::optional<bool> LotSession::FreeWillOption() const {
    if (!_VM) return std::nullopt;
    const auto* content = FSO::Content::Content::Get();
    const auto* hood = content ? content->Neighborhood.get() : nullptr;
    std::optional<int16_t> zoning;
    if (hood) {
        const auto lot = hood->ZoningDictionary.find(int16_t(HouseNumber));
        if (lot != hood->ZoningDictionary.end()) zoning = lot->second;
    }
    if (!ShowsFreeWillOption(HouseNumber, zoning)) return std::nullopt;
    return _VM->FreeWillEnabled;
}

void LotSession::ApplyFreeWillPreference(bool enabled) {
    _FreeWillPreference = enabled;
    if (_VM) _VM->ApplyTS1FreeWillPreference(enabled);
}

LotSession::~LotSession() {
    _BuildHistory.clear();
    // the VM's entities reference the context, world components and the house's chunks
    _VM.reset();
    _Ctx.reset();
    _Headlines.reset();
    _World.reset();
    _House.reset();
}

bool LotSession::Load(int houseNumber, int viewW, int viewH, int scrollBuffer, std::string& error,
                      bool travel, bool firstHomeEntry) {
    return OpenHouse(houseNumber, travel, error) &&
        ActivateOpenedHouse(viewW, viewH, scrollBuffer, error, travel, firstHomeEntry);
}

int LotSession::VisitLeaveTextTable() const {
    if (_VisitingNeighbourhoodCommunity) return 145;
    if (!CanEnterLive()) return 0;
    if (Engine::Utils::VMTS1Travel::IsMagicTownVisitLot(HouseNumber)) return 147; // DVD 42886f.
    switch (front::FrontEnd::AreaOfHouse(HouseNumber)) {
        case front::Area::Downtown: return 143;
        case front::Area::StudioTown: return 146;
        default: return 0;
    }
}

bool LotSession::LoadForDemolition(int houseNumber, std::string& error) {
    _PreparingDemolition = true;
    struct Reset {bool& value; ~Reset(){value=false;}} reset{_PreparingDemolition};
    return Load(houseNumber, 264, 144, 0, error, false);
}

bool LotSession::OpenHouse(int houseNumber, bool travel, std::string& error) {
    auto content = FSO::Content::Content::Get();
    auto hood = content ? content->Neighborhood.get() : nullptr;
    HouseNumber = houseNumber;
    MarkOpen(LotOpenPhase::RecoverHouse);
    std::string path;
    if (hood != nullptr) path = hood->GetHousePath(houseNumber);
    if (hood && !travel && houseNumber > 0) for (const auto* family : hood->ListFamilies()) {
        if (family->ClassicVisitHouse() == houseNumber && !hood->GameState.SavedVisits.count(int16_t(family->ChunkID))) {
            error = "The lot holds a saved visit. Open the travelling family's home to continue it.";
            return false;
        }
    }
    if (path.empty()) {
        char buf[64]; snprintf(buf, sizeof buf, "/UserData/Houses/House%02d.iff", houseNumber);
        path = content->BasePath + buf;
    }
    const std::string lotTag = "lot " + std::to_string(houseNumber) + ": "; // TS1(sims): step log (files/LoadProgress.h)
    FSO::Files::LoadProgress::Step(lotTag + "house file");
    const bool resumingVisit = hood && travel && hood->GameState.ResumeVisit && hood->GameState.ActiveFamily;
    // FIX(sims) SAVE: an interrupted house save left House<N>.iff missing (the template was loaded instead) or cut:
    // put the newest complete copy back (.new / .tmp / .bak; NhoodModel::Switch does this for the whole folder once).
    if (hood && (!resumingVisit || hood->GameState.ResumeClassicVisit)) {
        using FSO::Files::SafeFile;
        // Never repair the template returned by GetHousePath.
        char rel[48]; snprintf(rel, sizeof rel, "/Houses/House%02d.iff", houseNumber);
        const auto mine = hood->UserPath + rel;
        if (SafeFile::HasLeftover(mine) && hood->HasPrivateNeighbourhood()) {
            switch (SafeFile::Recover(mine, SafeFile::HouseIffValidator())) {
            case SafeFile::Result::Restored: path = mine; break;
            case SafeFile::Result::Ok: break;
            case SafeFile::Result::Missing:
            case SafeFile::Result::Damaged:
                using namespace FSO::Files::Formats::IFF::Chunks;
                const bool portuguese = STR::DefaultLangCode == STRLangCode::Portuguese;
                error = std::string(portuguese ? "Não foi possível recuperar o lote salvo. As cópias foram mantidas em "
                                               : "Could not recover the saved lot. Recovery files were kept in ")
                    + mine.substr(0, mine.find_last_of('/')) + ".";
                return false;
            }
        }
    }
    if (resumingVisit) {
        auto& state = hood->GameState;
        if (state.ResumeClassicVisit) {
            char name[40];
            snprintf(name, sizeof name, "/Houses/House%02d.iff", houseNumber);
            path = hood->UserPath + name;
        } else {
            const auto id = int16_t(state.ActiveFamily->ChunkID);
            auto visit = state.SavedVisits.find(id);
            if (visit == state.SavedVisits.end()) { error = "Saved visit record is missing"; return false; }
            path = visit->second.SnapshotPath(hood->UserPath, id);
        }
        if (!FSO::Files::SafeFile::Exists(path)) { error = "Saved visit snapshot is missing: " + path; return false; }
    }
    LoadedHousePath=path;
    _OpenedStockPublicLot = false;
    if (_OpenProbe) {
        // Distinguish an installed template, a neighbourhood file and a visit.
        const bool local = hood && path.size() > hood->UserPath.size() &&
            path[hood->UserPath.size()] == '/' && path.compare(0, hood->UserPath.size(), hood->UserPath) == 0;
        MarkOpen(LotOpenPhase::ReadHouse, resumingVisit ? 2u : local ? 1u : 0u);
    }
    try {
        using FSO::Files::Formats::IFF::IffFile;
        if (houseNumber == 56 && !travel && !_PreparingDemolition && hood && hood->GetZoning(56)) {
            std::vector<uint8_t> bytes;
            if (!st::ReadAllBytes(path, bytes)) throw std::runtime_error(st::LastFileError);
            auto house = std::make_unique<IffFile>();
            house->Read(bytes);
            house->SetFilename("House56.iff");
            _OpenedStockPublicLot = VMWorldActivator::IsStockPublicEditorSource(houseNumber, bytes);
            _House = std::move(house);
        } else {
            _House = std::make_unique<IffFile>(path);
        }
    }
    catch (std::exception& e) { error = "Cannot open " + path + ": " + e.what(); return false; }

    MarkOpen(LotOpenPhase::HouseOpened);
    return true;
}

bool LotSession::CanEditLot() const {
    return _AllowsLotEditing && (!_VM || _VM->TS1CanBuildBuy());
}

bool LotSession::ActivateOpenedHouse(int viewW, int viewH, int scrollBuffer, std::string& error,
                                     bool travel, bool firstHomeEntry) {
    if (!_House) { error = "No house file was opened"; return false; }
    const int houseNumber = HouseNumber;
    const std::string lotTag = "lot " + std::to_string(houseNumber) + ": ";
    auto content = FSO::Content::Content::Get();
    auto hood = content->Neighborhood.get();
    const bool resumingDowntownVisit = travel && hood && hood->GameState.ResumeVisit &&
        hood->GameState.VisitingHouse == houseNumber && Engine::Utils::VMTS1Travel::IsDowntownLot(houseNumber);
    const auto resident = hood ? hood->GetFamilyForHouse(int16_t(houseNumber)) : nullptr;
    const bool publicLot = hood && hood->GetZoning(int16_t(houseNumber)) != 0;
    _AllowsLive = LotOpeningAllowsLive(travel, publicLot, resident && !resident->FamilyGUIDs.empty());
    // Older saves lack the controller's lock owners. Keep the travel guard
    // through arrival and when reopening a visit from one of those saves.
    _AllowsLotEditing = !(travel && publicLot);
    _PublicEditor = publicLot && !_AllowsLive;
    _VisitingNeighbourhoodCommunity = travel && publicLot &&
        front::FrontEnd::AreaOfHouse(houseNumber) == front::Area::Neighbourhood;
    const bool startingNeighbourhoodVisit = _VisitingNeighbourhoodCommunity && hood &&
        !hood->GameState.ResumeVisit && !hood->GameState.ResumeClassicVisit;
    const bool hasCheckpoint = _House->HasChunkType<FSO::Files::Formats::IFF::Chunks::ODHI>();
    _LotEdited = false;
    _PublicObjectPreviewShown = false;
    _DisplayWidth = viewW;
    _DisplayHeight = viewH;
    const int scale = _HalfResolutionLot && viewW % 2 == 0 && viewH % 2 == 0 ? 2 : 1;
    viewW /= scale;
    viewH /= scale;
    _PortableModelAdmission = false;
    _PortableModelFrame = 0;
    _PortableModelHeadTargets.clear();
    _World.reset(new FSO::LotView::World(viewW, viewH));
    _CameraLimits.reset();
#if defined(ODH_VITA_TERRAIN_STRIPS)
    _ZoomLimits = {};
#endif
    _World->PresentationScale = scale;
    _GrassBrushState.clear();
    Blueprint = nullptr; // The session cutaway binding is ready only after LoadFromIff returns.
    Frame.Resize(viewW, viewH);
#if defined(__vita__) || defined(__SWITCH__)
    std::printf("[portable-perf] lot scene %dx%d, display %dx%d, zoom 2\n", viewW, viewH, _DisplayWidth, _DisplayHeight);
#endif
    _World->SetScrollBuffer(scrollBuffer);
    VM::UseWorld(true);
    _Ctx.reset(new VMContext(_World.get()));
    _Headlines.reset(new UIHeadlineRendererProvider()); // FreeSims UIHeadlineRendererProvider (balloons)
    _VM.reset(new FSO::SimAntics::VM(_Ctx.get(), _Headlines.get()));
    _VM->FreeWillEnabled = _FreeWillPreference;
    if (auto* frontend = front::GameOptions::Get().FE)
        FSO::SimAntics::Primitives::VMSpecialEffect::SetLivePIPPreference(*_Ctx, frontend->Settings().LivePIP);
    FSO::SimAntics::Utils::VMLotDemolitionScope preparation(_PreparingDemolition ? _VM.get() : nullptr);
    _VM->Init();
    _VM->OnDialog = [this](Model::VMDialogInfo& info) {
        if (info.Title == "SimAntics Exception!") { // object resets: logged, not shown (FreeSims shows them in debug)
            static int shown = 0; // TS1(sims) QA: SIM3DS_RESETLOG=N prints the first N reset reports (stack) to stdout
            static const int maxShown = getenv("SIM3DS_RESETLOG") ? atoi(getenv("SIM3DS_RESETLOG")) : 0;
            if (shown < maxShown) { shown++; printf("[reset] %s\n", info.Message.c_str()); }
            return;
        }
        PendingDialog d;
        d.Title = info.Title; d.Message = info.Message;
        d.Yes = info.Yes; d.HasYes = info.HasYes;
        d.No = info.No; d.HasNo = info.HasNo;
        d.Cancel = info.Cancel; d.HasCancel = info.HasCancel;
        original::ApplyDialogTextUTF8(info, d);
        d.Block = info.Block;
        d.CallerID = info.Caller ? info.Caller->ObjectID : 0;
        d.Type = (uint8_t)info.Operand.Type;
        // FIX(sims): the buttons come from the dialog type, a string id of 0 means the default label (FreeSO
        // UILotControl.ShowDialog / DialogDescriptors). Before, a Yes/No dialog without button strings (the Help
        // System's "Would you like the help system activated?") showed only "OK", which always answered Yes.
        {
            auto& T = simapp::front::FrontStrings::Get();
            const auto label = [&](int index, const char* fallback) {
                auto bytes = T.Get(152, index, fallback);
                if (d.TextUTF8) return original::LegacyToUTF8(bytes);
                return bytes;
            };
            auto t = info.Operand.Type;
            if (t == FSO::SimAntics::Primitives::VMDialogType::YesNo || t == FSO::SimAntics::Primitives::VMDialogType::YesNoCancel) {
                if (!d.HasYes || d.Yes.empty()) { d.Yes = label(2, "Yes"); d.HasYes = true; }
                if (!d.HasNo || d.No.empty()) { d.No = label(3, "No"); d.HasNo = true; }
                if (t == FSO::SimAntics::Primitives::VMDialogType::YesNoCancel && (!d.HasCancel || d.Cancel.empty())) { d.Cancel = label(1, "Cancel"); d.HasCancel = true; }
            }
        }
        d.IconID = info.Icon ? info.Icon->ObjectID : 0;
        d.IconMode = (static_cast<int>(info.Operand.Flags) >> 1) & 7;
        d.IconNeighborGUID = info.IconNeighborGUID;
        if (d.IconMode == 4) d.IconDescriptor = info.IconName;
        d.IndexedIconBMP = info.IndexedIconBMP;
        if (d.Type == 9 && info.Caller && !info.Caller->Dead && info.Caller->Thread) {
            // Keep the initiating thread even if an object raised the offer.
            auto thread = info.Caller->Thread.get();
            d.ChoiceCallerGUID = info.Caller->Object->OBJ->GUID;
            d.ChoiceCallerThread = thread;
            auto pet = thread->Stack.empty() ? nullptr : dynamic_cast<VMAvatar*>(thread->Stack.back()->StackObject);
            if (pet && !pet->Dead && pet->IsPet()) {
                d.AvatarID = pet->ObjectID;
                auto coats = Engine::Utils::VMTS1Outfits::ValidOutfits(pet, 0);
                for (auto& coat : coats) {
                    if (d.Choices.size() == 32768) break; // The returned clothing index is signed 16-bit.
                    PendingDialogChoice choice;
                    choice.Label = std::move(coat.BodyString);
                    choice.Value = int(d.Choices.size());
                    choice.GUID = pet->Object->OBJ->GUID;
                    d.Choices.push_back(std::move(choice));
                }
            }
        }
        if (d.Type == 12 && info.Caller) {
            auto actor=dynamic_cast<VMAvatar*>(info.Caller);
            if(!actor&&info.Caller->Thread)actor=dynamic_cast<VMAvatar*>(info.Caller->Thread->GetEntity());
            if(actor&&!actor->Dead)d.AvatarID=actor->ObjectID;
        }
        if (d.Type == 6 && info.Caller != nullptr) {
            // TS1(sims): the dressers / racks set the outfit type in temp 0 and read the answer (an index into
            // VMTS1Outfits::ValidOutfits) from temp 1 for Generic Sims Call 24/29 (Behavior.iff STR#220)
            d.AvatarID = info.Caller->ObjectID;
            if (info.Caller->Thread != nullptr) d.OutfitType = info.Caller->Thread->TempRegisters[0];
            if (dynamic_cast<VMAvatar*>(info.Caller) == nullptr && info.Caller->Thread && info.Caller->Thread->Stack.size() > 0) {
                auto so = info.Caller->Thread->Stack.back()->StackObject;
                if (so) d.AvatarID = so->ObjectID;
            }
        }
        if (d.Type == 10) {
            const auto* front = front::GameOptions::Get().FE;
            original::PreparePhonebook(*this, d, front && front->IsDesktop());
        }
        // Fresh native restore already owns its validated wait before emitting
        // the UI. Bind choice identity now: modal UI prevents a first tick.
        if ((d.Type == 9 || d.Type == 10) && d.Block && info.Caller && info.Caller->Thread) {
            auto wait = std::dynamic_pointer_cast<Primitives::VMDialogResult>(info.Caller->Thread->BlockingState);
            if (wait && !wait->Responded && uint8_t(wait->Type) == d.Type)
                d.ResolveChoiceSourceAfterUpdate(wait);
        }
        d.Tutorial = _VM->IsTS1TutorialController(info.Caller);
        // Tutorial.iff, General tutorial (BHAV 4097), uses BMP_ 5018 for
        // the welcome card. Other lessons have their own illustrations.
        d.TutorialWelcomeLogo = d.Tutorial && d.Type == 4 && d.IconMode == 3 &&
            info.Operand.IconNameStringID == 18;
        if (d.Tutorial) {
            Dialogs.erase(std::remove_if(Dialogs.begin(), Dialogs.end(), [](const PendingDialog& pending) {
                return pending.Tutorial && !pending.Block;
            }), Dialogs.end());
        }
        const auto pendingHelp = [](const auto& pending) { return pending.Type == 4 && !pending.Block; };
        if (Dialogs.size() >= 8 && !pendingHelp(d)) {
            // Continue help has no VMDialogResult. Evict the newest notification
            // rather than lose a new ordinary/critical message or its wait.
            auto help = Dialogs.end();
            for (auto it = Dialogs.begin(); it != Dialogs.end(); ++it) if (pendingHelp(*it)) help = it;
            if (help != Dialogs.end()) Dialogs.erase(help);
        }
        // Blocking producers will install a response wait. Retain it even
        // if all eight existing entries are non-removable waits/notices.
        if (d.Block || Dialogs.size() < 8) {
            if (pendingHelp(d)) Dialogs.push_back(std::move(d));
            else Dialogs.insert(std::find_if(Dialogs.begin(), Dialogs.end(), pendingHelp), std::move(d));
        }
    };
    _VM->OnSimanticsException = [this](VMEntity*, VMEntity*, const std::string&) { Resets++; };

    // LoadFromIff executes object init/load trees. Consume their camera requests
    // now, while keeping early selection events ignored as in the existing load.
    const auto focusCamera = [this](int32_t evt, int32_t value) {
        const bool automatic=evt==Engine::Utils::VMTS1Travel::EventAutomaticCameraFocus;
        if (!automatic && evt != Engine::Utils::VMTS1Travel::EventCameraFocus) return false;
        auto frontend=front::GameOptions::Get().FE;
        if(automatic && frontend && !frontend->Settings().AutoCentering){
            front::FrontSound(UISounds::Error);return true;
        }
        auto target = _VM->GetObjectById((int16_t)value);
        const auto before = _World ? _World->State.CenterTile() : st::Vector2();
        const int levelBefore = _World ? _World->State.Level() : -1;
        CenterOn(target);
        if (_World) {
            const auto after = _World->State.CenterTile();
            const auto component = target ? target->WorldUI.get() : nullptr;
            std::printf("[camera-focus] oid=%d room=%d target_level=%d center=(%.3f,%.3f)->(%.3f,%.3f) view_level=%d->%d\n",
                int(value), component ? int(component->Room) : -1, component ? int(component->Level) : -1,
                double(before.X), double(before.Y), double(after.X), double(after.Y), levelBefore, int(_World->State.Level()));
        }
        return true;
    };
    _VM->OnTS1Event = [focusCamera](int32_t evt, int32_t value) { focusCamera(evt, value); };

    FSO::Files::LoadProgress::Step(lotTag + "objects + architecture");
#if defined(__vita__)
    if (FSO::Common::VitaVmMetadataTrace::WarmArchivedDefinitions && travel && publicLot &&
        hood && hood->Neighbors && content->WorldObjects) {
        const auto started = sceKernelGetProcessTimeWide();
        try {
            std::vector<uint32_t> guids;
            guids.reserve(hood->Neighbors->NeighbourByID.size());
            for (const auto& item : hood->Neighbors->NeighbourByID)
                if (item.second) guids.push_back(item.second->GUID);
            const auto prepared = content->WorldObjects->PrepareArchivedPersonDefinitions(guids);
            std::printf("[vita-neighbor-catalog-warm] house=%d guids=%zu prepared=%zu ms=%.3f\n",
                houseNumber,guids.size(),prepared,(sceKernelGetProcessTimeWide()-started)/1000.0);
        } catch (const std::bad_alloc&) { /* the original loading path remains available */ }
    }
#endif
    try {
#if defined(__vita__)
        using FSO::Content::TS1::TS1AvatarContent;
        if (TS1AvatarContent::PrewarmSuitNamesOnLoad && !_PreparingDemolition) {
            TS1AvatarContent::SetBasePath(content->SimsCompleteDir);
            auto* avatars = TS1AvatarContent::Get();
            if (avatars->EnsureInit()) {
                const auto start = sceKernelGetProcessTimeWide();
                const auto before = FSO::Files::FilePool::Stats;
                if (avatars->BCF.PrepareSuitNamesForLoading()) {
                    const auto after = FSO::Files::FilePool::Stats;
                    std::printf("[vita-avatar-suit-index-loading] house=%d ms=%.3f opens=%llu reads=%llu bytes=%llu seeks=%llu\n",
                                houseNumber,(sceKernelGetProcessTimeWide()-start)/1000.0,
                                (unsigned long long)(after.Opens-before.Opens),
                                (unsigned long long)(after.Reads-before.Reads),
                                (unsigned long long)(after.BytesRead-before.BytesRead),
                                (unsigned long long)(after.Seeks-before.Seeks));
                    FSO::Files::LoadProgress::Step(lotTag + "objects + architecture");
                }
            }
        }
#endif
        // Lot scripts can face the camera during loading. Restore the saved
        // view before any objects run their initialize or load trees.
        const auto* house = _House->Get<FSO::Files::Formats::IFF::Chunks::HOUS>(0);
        if (house && house->CameraDir >= 0 && house->CameraDir <= 3)
            _World->State.Rotation(static_cast<WorldRotation>(house->CameraDir));
        VMWorldActivator act(_VM.get(), _World.get());
        const bool privateResidence = !travel && !publicLot && resident && _AllowsLive && !_PreparingDemolition;
        Blueprint = act.LoadFromIff(_House.get(), true, privateResidence ? LoadedHousePath : std::string{},
            _OpenedStockPublicLot && !travel && IsPublicEditor() && IsLotEditor(), _OpenProbe, houseNumber);
        _MissingPublicEditorObjects = act.LastRestore.MissingPublicEditorObjects;
        // Replacing unavailable objects changes the property before the first edit.
        if (_MissingPublicEditorObjects) MarkLotEdited();
    } catch (const VMWorldActivator::MissingResidentFiles& e) {
        using namespace FSO::Files::Formats::IFF::Chunks;
        const bool portuguese = STR::DefaultLangCode == STRLangCode::Portuguese;
        error = std::string(portuguese ? "Não foi possível carregar os moradores (" : "Could not load household members (")
            + e.what() + (portuguese ? "). Confira a pasta Characters da mesma partida e tente novamente."
                                    : "). Check the Characters folder from the same saved game and try again.");
        return false;
    } catch (std::exception& e) { error = std::string("Lot load failed: ") + e.what(); return false; }
    if (Blueprint == nullptr) { error = "Lot load failed"; return false; }
    if (_PreparingDemolition) {
        // A converter prepares an empty property, never resumes its residents,
        // actions, visitors or delayed NPC/controllers before the final commit.
        auto entities = _VM->Entities;
        for (auto e : entities) if (auto av = dynamic_cast<VMAvatar*>(e)) {
            if (av->MultitileGroup) av->MultitileGroup->Delete(_Ctx.get());
        }
        Family.clear(); _AllowsLive = false;
        _VM->SetGlobalValue(3, 0); _VM->SetGlobalValue(9, 0);
        _VM->SetGlobalValue(10, int16_t(houseNumber));
        _VM->SetGlobalValue(13, 0); _VM->SetGlobalValue(14, 0);
        _World->State.Zoom(SceneScale() == 2 ? WorldZoom::Far : WorldZoom::Medium);
        _World->State.Level(1);
        return true;
    }
    bool departureCheckpoint = false;
    try {
        departureCheckpoint = Engine::Utils::VMTS1InteractionCheckpoint::IsDeparture(*_House);
        // The source snapshot predates the return trip. Reconnect it before
        // Arrive consumes incoming time, motives, inventory and family state.
        if (departureCheckpoint) {
            Engine::Utils::VMTS1InteractionCheckpoint::Restore(*_VM, *_House,
                travel && hood && hood->GameState.ResumeVisit);
            _VM->ApplyTS1FreeWillPreference(_FreeWillPreference);
        }
    } catch (const std::exception& e) { error = e.what(); return false; }
    bool classicVacationArrival = false;
    if (travel && hood && hood->GameState.ResumeVisit) {
        // Object init trees run again when loading TS1 data. Their temporary
        // transit gate must not replace the authored state of a saved visit:
        // an already-arrived ped marker will not repeat its arrival transition.
        auto simi = _House->Get<FSO::Files::Formats::IFF::Chunks::SIMI>(1);
        if (!simi || simi->GlobalData.size() <= 34) {
            error = "Saved visit is missing its transit state";
            return false;
        }
        _VM->SetGlobalValue(34, simi->GlobalData[34]);
        auto& state = hood->GameState;
        if (state.ResumeClassicVisit) {
            const auto& globals = simi->GlobalData;
            auto* family = state.ActiveFamily;
            const auto* objects = _House->Get<FSO::Files::Formats::IFF::Chunks::OBJM>(1);
            if (!family || globals[10] != houseNumber ||
                globals[9] != int16_t(family->ChunkID) || !objects || !objects->Decoded) {
                error = "The classic visit lot does not match its saved household";
                return false;
            }
            // Only saved resident records for this household belong to the
            // party. A townie or newly spawned avatar cannot fill a missing slot.
            std::vector<uint32_t> party;
            for (const auto guid : family->FamilyGUIDs) {
                for (const auto& [id, record] : objects->ObjectData) {
                    if (!record.Instance || !record.Instance->HasPersonData || record.GUID != guid) continue;
                    auto* avatar = dynamic_cast<VMAvatar*>(_VM->GetObjectById(int16_t(id)));
                    if (!avatar || avatar->Dead || avatar->Object->OBJ->GUID != guid ||
                        std::find(party.begin(), party.end(), guid) != party.end()) {
                        error = "The classic visit contains an invalid travelling Sim";
                        return false;
                    }
                    party.push_back(guid);
                }
            }
            const bool wholeHousehold = party.size() == family->FamilyGUIDs.size();
            const bool vacation = houseNumber >= 40 && houseNumber <= 49;
            if (party.empty() || party.size() > 8 || (vacation && !wholeHousehold)) {
                error = "The classic visit is missing its travelling household";
                return false;
            }
            state.DowntownSimGUID = party.front();
            state.LotTransitInfo = wholeHousehold
                ? Engine::Utils::VMTS1Travel::TransitInfoForDestination(houseNumber, 0) : 0;
            family->RuntimeSubset = std::move(party);
            classicVacationArrival = vacation && !hasCheckpoint;
        }
    }


    // TS1(sims): the travellers arriving on an expansion lot are spawned by its ped markers a few ticks later
    // and selected through VMTS1Travel::SelectSim (EventSelectedSimChanged): add them to the controllable Sims.
    _VM->OnTS1Event = [this, focusCamera](int32_t evt, int32_t value) {
        if (focusCamera(evt, value)) return;
        if (evt == Engine::Utils::VMTS1Travel::EventTutorialComplete) {
            TutorialCompletionPending = true;
            return;
        }
        if (evt != Engine::Utils::VMTS1Travel::EventSelectedSimChanged) return;
        auto av = dynamic_cast<VMAvatar*>(_VM->GetObjectById((int16_t)value));
        if (av == nullptr) return;
        // Whole-family arrival creates its companions before selecting the caller.
        // Expose all arrived members, including pets, without waiting for a reload.
        auto content=FSO::Content::Content::Get();
        auto active=content && content->Neighborhood ? content->Neighborhood->GameState.ActiveFamily : nullptr;
        if(active) for(auto entity:_VM->Entities) {
            auto member=dynamic_cast<VMAvatar*>(entity);
            if(member && !member->Dead && IndexOfFamily(member)<0 &&
               std::find(active->RuntimeSubset.begin(),active->RuntimeSubset.end(),member->Object->OBJ->GUID)!=active->RuntimeSubset.end()) {
                bool first=Family.empty();Family.push_back(member);if(first)CenterOn(member);
            }
        }
        int idx = IndexOfFamily(av);
        // FIX(sims): the camera follows the first traveller who arrives (it stayed on the lot's saved view, often
        // a corner without the Sim, e.g. Downtown house 23)
        if (idx < 0) { bool first = Family.empty(); Family.push_back(av); idx = (int)Family.size() - 1; if (first) CenterOn(av); }
        Selected = idx;
    };
    const bool residentialReopen = !travel && !publicLot && _AllowsLive && !firstHomeEntry;
    bool classicRestored = false;
    bool interactionRestored = departureCheckpoint;
    const auto restoreInteractions = [&] {
        if (interactionRestored) return;
        if (hasCheckpoint) {
            using Checkpoint = Engine::Utils::VMTS1InteractionCheckpoint;
            const auto restoreMode = residentialReopen
                ? Checkpoint::RestoreMode::ResidentialReopen
                : Checkpoint::RestoreMode::Snapshot;
            Checkpoint::Restore(*_VM, *_House, false, false, nullptr, false, restoreMode);
            _VM->ApplyTS1FreeWillPreference(_FreeWillPreference);
        } else {
            auto* savedObjects = _House->Get<FSO::Files::Formats::IFF::Chunks::OBJM>(1);
            if (savedObjects && savedObjects->Decoded && !getenv("WA_NO_RESTORE")) {
                Engine::Utils::VMTS1InteractionCheckpoint::RestoreClassic(*_VM, *_House);
                classicRestored = true;
            }
        }
        interactionRestored = true;
    };

    MarkOpen(LotOpenPhase::Family, travel);
    FSO::Files::LoadProgress::Step(lotTag + (travel ? "travellers" : "family"));
    if (travel) {
        std::vector<std::string> log;
        try {
            // A fresh public visit can add travellers to an already occupied tile.
            // Publish the native lot's exact hierarchy before that placement.
            if (hasCheckpoint && publicLot && hood) {
                const auto& state = hood->GameState;
                if (!state.ResumeVisit && state.DowntownSimGUID && state.ActiveFamily &&
                    state.ActiveFamily->HouseNumber != houseNumber)
                    restoreInteractions();
            }
            Family = Engine::Utils::VMTS1Travel::Arrive(_VM.get(), (int16_t)houseNumber, &log, restoreInteractions);
        } catch (std::exception& e) {
            error = std::string("Travel arrival failed: ") + e.what();
            return false;
        }
        if (hood) hood->GameState.ResumeClassicVisit = false;
        for (auto& l : log) printf("[travel] %s\n", l.c_str());
        auto fam = hood != nullptr ? hood->GameState.ActiveFamily : nullptr;
        if (fam != nullptr && hood != nullptr) {
            const auto personal = hood->GetFamilyText((int16_t)fam->ChunkID);
            FamilyName = personal.Value(0); FamilyNameSourceLanguage = personal.SourceLanguage;
            FamilyNameUTF8 = personal.UTF8; FamilyNameAmbiguous = personal.Ambiguous;
        }
    } else {
        VMTS1FamilyLoader loader(_VM.get());
        try {
            auto savedObjects = _House->Get<FSO::Files::Formats::IFF::Chunks::OBJM>(1);
            Family = loader.LoadFamily((int16_t)houseNumber, nullptr, savedObjects && savedObjects->Decoded);
        }
        catch (const std::exception& e) {
            printf("[app] family load failed: %s\n", e.what());
            if (firstHomeEntry) error = std::string("Cannot move in: ") + e.what();
        }
        for (auto& l : loader.Log) printf("[family] %s\n", l.c_str());
        if (firstHomeEntry) {
            // A pending purchase must start with the entire household.
            // LoadFamily may skip a missing character without throwing.
            if (!error.empty()) return false;
            const auto* family = loader.Family;
            if (!family || Family.empty() ||
                !std::equal(Family.begin(), Family.end(),
                            family->FamilyGUIDs.begin(), family->FamilyGUIDs.end(),
                            [](const VMAvatar* avatar, uint32_t guid) {
                                return avatar && !avatar->Dead && avatar->Object->OBJ->GUID == guid;
                            })) {
                error = "Cannot move in: one or more household members could not be loaded";
                return false;
            }
        }
        if (loader.Family != nullptr && hood != nullptr) {
            const auto personal = hood->GetFamilyText((int16_t)loader.Family->ChunkID);
            FamilyName = personal.Value(0); FamilyNameSourceLanguage = personal.SourceLanguage;
            FamilyNameUTF8 = personal.UTF8; FamilyNameAmbiguous = personal.Ambiguous;
        }
    }

    try { restoreInteractions(); }
    catch (const std::exception& e) { error = e.what(); return false; }
    // Some shipped lots still carry the neighbour numbers from the
    // expansion's source neighbourhood. Restore the checkpoint with its
    // saved identity first, then bind residents to this neighbourhood.
    if (hood) for (auto* member : Family) {
        if (!member || member->Dead) continue;
        using Neighbourhood = Engine::Utils::VMTS1Neighbourhood;
        const auto guid = member->Object->OBJ->GUID;
        const auto* saved = hood->GetNeighborByID(Neighbourhood::NeighborIDOf(member));
        if (saved && saved->GUID == guid) continue;
        int16_t current = 0;
        if (hood->GetNeighborIDForGUID(guid, current) && current > 0)
            member->SetPersonData(Model::VMPersonDataVariable::NeighborId, current);
    }
    // The selected opening owns editor mode. Restore may have loaded global
    // 32 from an older snapshot, but public lot Load routines need to see
    // editor mode before they decide whether to lock Buy and Build.
    if (IsPublicEditor()) _VM->SetGlobalValue(32, 1);
    if (!travel && !publicLot && classicRestored)
        Engine::Utils::VMTS1Travel::RestoreClassicStudioArrivalFame(Family);
    if (!travel && !publicLot)
        Engine::Utils::VMTS1Travel::RestoreVacationReturnProgress(_VM.get(), Family);
    const auto area = front::FrontEnd::AreaOfHouse(houseNumber);
    const bool opensAtEditorDefault = IsLotEditor() &&
        area != front::Area::Downtown && area != front::Area::StudioTown;
    if (firstHomeEntry || opensAtEditorDefault) {
        // Downtown and Studio Town keep the saved simulation clock. Other
        // editors open at 10:00, and a new household starts at 7:00.
        auto& clock = *_Ctx->Clock;
        clock.Hours = firstHomeEntry ? 7 : 10;
        clock.Minutes = 0;
        _VM->SetGlobalValue(0, clock.Hours);
        _VM->SetGlobalValue(5, clock.Minutes);
        _VM->SetGlobalValue(4, clock.TimeOfDay());
        if (firstHomeEntry) {
            // A household does not inherit the vacant property's ledger or age.
            _VM->SetGlobalValue(28, 0);
            const auto purse = Primitives::VMTS1Budget::GetRawBudget(_VM.get());
            Primitives::VMTS1Budget::LoadState(_VM.get(), purse, {});
            _Ctx->Architecture()->SetTimeOfDay(clock.Hours / 24.0 + clock.Seconds() / 86400.0);
            _Ctx->ObserveSpatialPeriod();
        }
    }
    MarkOpen(LotOpenPhase::LoadCallbacks, static_cast<uint32_t>(Family.size()));
    // All saved objects and native interaction frames are available now. A
    // legacy foreign neighbour OID can be repaired without restarting actions.
    Engine::Utils::VMTS1Neighbourhood::RepairForeignObjectSocialReferences(_VM.get());
    try {
        const auto& departure = _VM->Departure;
        // A committed Magic portal revisit will go straight through the
        // frontend handoff. A source-lot Load callback can overwrite G34
        // before that handoff saves the already accepted departure again.
        if (!departure.caller || departure.source != departure.destination) {
            if (residentialReopen && hasCheckpoint && !departureCheckpoint)
                VMWorldActivator::RestoreTS1ResidentialControllers(*_VM, *_House);
            VMWorldActivator::RunTS1LoadCallbacks(_VM.get(), resumingDowntownVisit, hasCheckpoint, _House.get());
        }
        // Vacant homes enter editor mode after the load callbacks. Their
        // expansion controllers see the ordinary lot state during startup.
        if (IsLotEditor() && !IsPublicEditor()) _VM->SetGlobalValue(32, 1);
        if (_VM->TS1 && hasCheckpoint && !travel && IsPublicEditor() && area == front::Area::Neighbourhood)
            VMWorldActivator::RestoreTS1CommunityEditorPhone(*_VM);
        if (!travel && IsLotEditor()) VMWorldActivator::RunTS1EditorTransientUnplacement(_VM.get());
    }
    catch (const std::exception& e) { error = std::string("Object load failed: ") + e.what(); return false; }
    MarkOpen(LotOpenPhase::View);
    FSO::Files::LoadProgress::Step(lotTag + "view");
    // FreeSims UILotControl: the goto ghost used for "Go Here" pie menus on empty floor
    auto gotoGroup = _Ctx->CreateObjectInstance(GOTO_GUID, LotTilePos::OUT_OF_WORLD, Direction::NORTH, true, false);
    if (gotoGroup != nullptr && !gotoGroup->Objects.empty()) GotoObject = gotoGroup->Objects[0];

    auto arch = _Ctx->Architecture();
    auto& st = _World->State;
    st.Zoom(SceneScale() == 2 ? WorldZoom::Far : WorldZoom::Medium);
    const bool restoreSavedZoom = _VM->GetGlobalValue(26) != 0 || UsesSavedEditorCamera();
    if (!travel && restoreSavedZoom) {
        const int zoom = _VM->GetGlobalValue(2);
        if (zoom >= 1 && zoom <= 3) {
            for (int i = 0; i < 2 && DisplayZoom() != zoom; ++i)
                Zoom(DisplayZoom() < zoom ? 1 : -1);
        }
    }
    st.Level(1);
    const auto* camera = _House->Get<FSO::Files::Formats::IFF::Chunks::HOUS>(0);
    if (!travel && UsesSavedEditorCamera() && camera && camera->CameraDir >= 0 && camera->CameraDir <= 3 &&
        camera->CameraZoom == DisplayZoom() && camera->CameraZoom == _VM->GetGlobalValue(2) &&
        ValidCameraScroll(camera->CameraScrollX) && ValidCameraScroll(camera->CameraScrollY)) {
        auto& space = st.WorldSpace;
        const auto sourceScroll = ScenePoint(camera->CameraScrollX, camera->CameraScrollY);
        const st::Vector2 midpoint(space.WorldPxWidth * 0.5f, space.WorldPxHeight * 0.5f);
        st.CenterTile(space.GetTileFromScreen(midpoint - sourceScroll - EditorCameraRotationOffset(st)));
    } else {
        // Center on the level-one walls, or on the lot when there are no walls.
        int minX = 9999, minY = 9999, maxX = -1, maxY = -1;
        auto& wl = arch->Walls[0];
        for (int y = 0; y < arch->Height; y++) for (int x = 0; x < arch->Width; x++)
            if ((int)wl[(size_t)(y * arch->Width + x)].Segments != 0) { minX = std::min(minX, x); minY = std::min(minY, y); maxX = std::max(maxX, x); maxY = std::max(maxY, y); }
        if (maxX >= 0) st.CenterTile(st::Vector2((minX + maxX + 1) / 2.0f, (minY + maxY + 1) / 2.0f));
        else st.CenterTile(st::Vector2(arch->Width / 2.0f, arch->Height / 2.0f));
    }
    UpdateCutaway();

    using Engine::Utils::VMTS1Neighbourhood;
    if (!Family.empty()) {
        const auto* selected = _VM->GetObjectById(_VM->GetGlobalValue(VMTS1Neighbourhood::GLOBAL_SELECTED_PERSON));
        const auto found = std::find(Family.begin(), Family.end(), selected);
        Select(found == Family.end() ? 0 : int(found - Family.begin()));
    }
    if (startingNeighbourhoodVisit && !_VM->GetGlobalValue(VMTS1Neighbourhood::GLOBAL_SELECTED_PERSON)) {
        const auto& trip = hood->GameState;
        const auto* family = trip.ActiveFamily;
        if (family && family->HouseNumber != houseNumber &&
            Engine::Utils::VMTS1Travel::IsWholeFamilyTransit(trip.LotTransitInfo) &&
            std::find(family->RuntimeSubset.begin(), family->RuntimeSubset.end(), trip.DowntownSimGUID)
                != family->RuntimeSubset.end()) {
            // The arrival code has already placed this household. Give the
            // original party check its selected caller before autonomy runs.
            // The arrival marker still owns selection events and camera focus.
            for (auto* entity : _VM->Entities) {
                auto* caller = dynamic_cast<VMAvatar*>(entity);
                if (caller && !caller->Dead && !caller->GhostImage &&
                    caller->Object->OBJ->GUID == trip.DowntownSimGUID &&
                    caller->Position() != LotTilePos::OUT_OF_WORLD) {
                    _VM->SetGlobalValue(VMTS1Neighbourhood::GLOBAL_SELECTED_PERSON, caller->ObjectID);
                    break;
                }
            }
        }
    }
    if (!travel && (hasCheckpoint || classicRestored)) RecoverCanceledTutorial();
    if (hasCheckpoint && !travel && !departureCheckpoint && _AllowsLive && !firstHomeEntry)
        RestoreIdleAnimationInterrupts(Family);
    if (hasCheckpoint) {
        try { Engine::Utils::VMTS1InteractionCheckpoint::PresentDialogs(*_VM); }
        catch (const std::exception& e) { error = e.what(); return false; }
    }
    if (!hasCheckpoint && !classicRestored) {
        Update(4);
    } else {
        if (classicVacationArrival && classicRestored)
            Engine::Utils::VMTS1Travel::BindClassicVacationOutfits(*_VM, hood->GameState.ActiveFamily->RuntimeSubset);
        // A paused load can render before the first animation tick. Evaluate
        // the saved pose after outfits are installed, without advancing it.
        if (_VM->TS1) for (auto* entity : _VM->Entities)
            if (auto* avatar = dynamic_cast<VMAvatar*>(entity); avatar && !avatar->Dead && avatar->Avatar)
                avatar->FractionalAnim(0.f);
    }
    _SavedSimulationTick = _Ctx->Clock->Ticks;
    _SavedArchitectureRevision = arch->CommittedRevision();
    return true;
}

void LotSession::MarkLotSaved() {
    _LotEdited = false;
    _PublicObjectPreviewShown = false;
    _SavedSimulationTick = _Ctx->Clock->Ticks;
    _SavedArchitectureRevision = _Ctx->Architecture()->CommittedRevision();
}

bool LotSession::HasUnsavedHomeChanges() const {
    // Restricted passes still run while paused. Only the simulation clock
    // advancing, or a committed player change, makes an occupied home dirty.
    return _LotEdited || _Ctx->Clock->Ticks != _SavedSimulationTick ||
        _Ctx->Architecture()->CommittedRevision() != _SavedArchitectureRevision;
}

VMAvatar* LotSession::SelectedSim() {
    if (Selected < 0 || Selected >= (int)Family.size()) return nullptr;
    auto a = Family[(size_t)Selected];
    if (a == nullptr || a->Dead) return nullptr;
    return a;
}

void LotSession::Select(int index) {
    if (index < 0 || index >= (int)Family.size()) return;
    Selected = index;
    // TS1 global 3 "Selected Person ID" (Behavior.iff STR#129), as VMTS1FamilyLoader sets it
    if (_VM && _VM->GlobalState.size() > 3) _VM->SetGlobalValue(3, Family[(size_t)index]->ObjectID);
}

int LotSession::IndexOfFamily(VMEntity* e) const {
    for (size_t i = 0; i < Family.size(); i++) if (Family[i] == e) return (int)i;
    return -1;
}

uint32_t LotSession::SelectedFamilyGUID() const {
    if (Selected < 0 || size_t(Selected) >= Family.size()) return 0;
    auto* candidate = Family[size_t(Selected)];
    // Authored removal can leave the old roster holding a stale pointer.
    if (!candidate || std::find(_VM->Entities.begin(), _VM->Entities.end(), candidate) == _VM->Entities.end() ||
        candidate->Dead || !candidate->Object || !candidate->Object->OBJ) return 0;
    return candidate->Object->OBJ->GUID;
}

void LotSession::ReconcileFamily(uint32_t priorSelectedGUID, int priorSelectedIndex) {
    // This roster is for the UI. FAMI and the travelling subset own membership.
    auto content = FSO::Content::Content::Get();
    auto hood = content ? content->Neighborhood.get() : nullptr;
    auto family = Engine::Utils::VMTS1Neighbourhood::CurrentFamily(_VM.get());
    const bool visiting = hood && family && hood->GameState.VisitingHouse == HouseNumber
        && family->HouseNumber != HouseNumber;
    size_t count = 0;
    const bool admitBeforeCast = VMContext::PortableCastAdmission && _VM->TS1;
    const auto& candidates = admitBeforeCast ? _VM->AvatarQueryCandidates() : _VM->Entities;
    if (family) for (auto guid : family->FamilyGUIDs) {
        if (visiting && std::find(family->RuntimeSubset.begin(), family->RuntimeSubset.end(), guid) == family->RuntimeSubset.end()) continue;
        VMAvatar* member = nullptr;
        if (admitBeforeCast) {
            // The existing query roster preserves entity order and falls back
            // to Entities when registration is incomplete (such as ghosts).
            for (auto* entity : candidates) {
                if (!entity || entity->Dead || !entity->Object || !entity->Object->OBJ ||
                    entity->Object->OBJ->GUID != guid) continue;
                if (auto* avatar = dynamic_cast<VMAvatar*>(entity)) { member = avatar; break; }
            }
        } else {
            for (auto entity : _VM->Entities) {
                auto avatar = dynamic_cast<VMAvatar*>(entity);
                if (avatar && !avatar->Dead && avatar->Object && avatar->Object->OBJ
                    && avatar->Object->OBJ->GUID == guid) { member = avatar; break; }
            }
        }
        if (!member || std::find(Family.begin(), Family.begin() + count, member) != Family.begin() + count) continue;
        if (count < Family.size()) Family[count] = member;
        else Family.push_back(member);
        ++count;
    }
    Family.resize(count);
    int selected = -1;
    auto authoredSelection = _VM->GetObjectById(_VM->GetGlobalValue(Engine::Utils::VMTS1Neighbourhood::GLOBAL_SELECTED_PERSON));
    for (size_t index = 0; index < Family.size(); ++index) {
        if (Family[index] == authoredSelection) { selected = int(index); break; }
    }
    if (selected < 0 && priorSelectedGUID) for (size_t index = 0; index < Family.size(); ++index) {
        if (Family[index]->Object->OBJ->GUID == priorSelectedGUID) { selected = int(index); break; }
    }
    if (selected < 0 && !Family.empty()) selected = std::clamp(priorSelectedIndex, 0, int(Family.size()) - 1);
    // This reconciliation changes presentation only. The VM owns global 3
    // (including deliberate zero/temporary selections); user input writes
    // it through Select(), and KeepSelectedSim handles removed VM actors.
    Selected = selected;
}

static bool PortableAvatarInView(VMAvatar& avatar, const FSO::Vitaboy::WorldCamera& camera,
                                 const FSO::LotView::Framebuffer& frame, int level) {
    auto* component = static_cast<FSO::LotView::Components::AvatarComponent*>(avatar.WorldUI.get());
    if (!component || !component->Visible || component->Level > level) return false;
    const auto point = camera.ProjectTile(component->DrawPosition());
    const float margin = camera.TilePxWidth() * 3.f; // same conservative extent as World::DrawAvatarComponents
    return point.X >= -margin && point.X <= frame.Width + margin &&
        point.Y >= -margin && point.Y <= frame.Height + margin;
}

void LotSession::RestorePortableModelPoses() {
    if (!_PortableModelAdmission) return;
    _PortableModelAdmission = false;
    if (!_VM) return;
    for (auto* entity : _VM->Entities) {
        if (auto* avatar = dynamic_cast<VMAvatar*>(entity)) {
            avatar->SetPortableModelDeferred(false);
            if (!avatar->Dead) avatar->EnsurePortableModelPoseCurrent();
        }
    }
}

void LotSession::ConfigurePortableModelPoses(bool enabled, bool advanceFrame) {
    if (!enabled || !_VM || !_VM->TS1 || !_World) {
        RestorePortableModelPoses();
        return;
    }
    _PortableModelAdmission = true;
    // Even hidden models periodically get the latest visual pose, as in the
    // native Vita renderer. The selected actor and gameplay consumers remain current.
    if (advanceFrame) ++_PortableModelFrame;
    const bool refreshAll = _PortableModelFrame % 30 == 1;
    const auto& candidates = _VM->AvatarQueryCandidates();
    _PortableModelHeadTargets.clear();
    for (auto* entity : candidates) {
        auto* avatar = dynamic_cast<VMAvatar*>(entity);
        if (avatar && !avatar->Dead && !avatar->GhostImage &&
            (avatar->GetPersonData(Model::VMPersonDataVariable::HeadSeekState) & 1))
            _PortableModelHeadTargets.push_back(avatar->GetPersonData(Model::VMPersonDataVariable::HeadSeekObject));
    }
    const auto camera = MakeAvatarCamera(*_World);
    const auto* selected = SelectedSim();
    const int level = _World->State.Level();
    for (auto* entity : candidates) {
        auto* avatar = dynamic_cast<VMAvatar*>(entity);
        if (!avatar) continue;
        const auto* ui = static_cast<FSO::LotView::Components::AvatarComponent*>(avatar->WorldUI.get());
        const bool deferred = !refreshAll && !avatar->Dead && !avatar->GhostImage &&
            avatar != selected && ui && !ui->CensorFlags &&
            std::find(_PortableModelHeadTargets.begin(), _PortableModelHeadTargets.end(), avatar->ObjectID) == _PortableModelHeadTargets.end() &&
            !PortableAvatarInView(*avatar, camera, Frame, level);
        avatar->SetPortableModelDeferred(deferred);
    }
}

void LotSession::RefreshPortableModelsForDraw() {
    if (!_PortableModelAdmission || !_VM || !_World) return;
    const auto camera = MakeAvatarCamera(*_World);
    const int level = _World->State.Level();
    const auto* selected = SelectedSim();
    for (auto* entity : _VM->AvatarQueryCandidates()) {
        auto* avatar = dynamic_cast<VMAvatar*>(entity);
        if (avatar && !avatar->Dead && !avatar->GhostImage && avatar->HasDeferredPortableModelPose() &&
            (avatar == selected || !avatar->DeferPortableModelPose() || PortableAvatarInView(*avatar, camera, Frame, level)))
            avatar->EnsurePortableModelPoseCurrent();
    }
}

void LotSession::Update(int n, bool originalOwnerPass) {
    // An editor cannot run ordinary life, but source-independent controllers
    // still receive the restricted owner passes used by the original editor.
    if (!CanEnterLive() && !(originalOwnerPass && _VM && _VM->TS1RestrictedDispatch())) return;
    RememberDeferredTutorialResident();
    for (int i = 0; i < n; i++) {
        const auto priorSelectedGUID = SelectedFamilyGUID();
        const int priorSelectedIndex = Selected;
        if (originalOwnerPass && _VM->TS1) _VM->DispatchTS1Owner();
        else _VM->Update();
        Updates++;
        ReconcileFamily(priorSelectedGUID, priorSelectedIndex);
        for (auto& dialog : Dialogs) {
            if (dialog.Type != 9 || !dialog.Block || dialog.ChoiceSourceResolved) continue;
            auto source = _VM->GetObjectById(dialog.CallerID);
            std::shared_ptr<Model::TSOPlatform::VMAsyncState> wait;
            if (source && !source->Dead && source->Thread && source->Thread.get() == dialog.ChoiceCallerThread &&
                source->Object->OBJ->GUID == dialog.ChoiceCallerGUID) {
                auto state = std::dynamic_pointer_cast<Primitives::VMDialogResult>(source->Thread->BlockingState);
                if (state && uint8_t(state->Type) == 9 && !state->Responded) wait = state;
            }
            // The primitive installs its result after raising the dialog. An
            // absent original wait closes this binding permanently as well.
            dialog.ResolveChoiceSourceAfterUpdate(wait);
        }
        // ShowDialog is synchronous inside the primitive, just before it
        // installs VMDialogResult. Capture that exact source after the update,
        // once; a later timeout/reused ObjectID must not rebind an old prompt.
        for(auto& dialog:Dialogs)if(dialog.Type==10&&dialog.Block&&!dialog.ChoiceSourceResolved){
            auto current=dynamic_cast<VMAvatar*>(_VM->GetObjectById(dialog.CallerID));
            auto thread=current&&!current->Dead&&current->Object->OBJ->GUID==dialog.ChoiceCallerGUID&&current->GetPersonData(Model::VMPersonDataVariable::NeighborId)==dialog.ChoiceCallerNID&&current->Thread.get()==dialog.ChoiceCallerThread?current->Thread.get():nullptr;
            std::shared_ptr<Model::TSOPlatform::VMAsyncState> captured;
            if(thread&&thread->BlockingState&&thread->BlockingState->StateType()==Model::TSOPlatform::VMAsyncStateType::DialogResult){
                auto state=std::static_pointer_cast<Primitives::VMDialogResult>(thread->BlockingState);
                if(uint8_t(state->Type)==10)captured=state;
            }
            // Even a reset which removed the original wait finalizes this
            // prompt's source. Never capture a later Type10 on the same Sim.
            dialog.ResolveChoiceSourceAfterUpdate(captured);
        }
        // TS1(sims): objects lose value once a day (OBJD DailyDepreciation, down to DepreciationLimit), on the
        // object's current value (object data 41 CurrentValue, saved in the house file's OBJM records)
        int day = _Ctx->Clock->DayOfMonth;
        if (!_VM->TS1 && _LastDepreciationDay < 0) _LastDepreciationDay = day;
        else if (!_VM->TS1 && day != _LastDepreciationDay) { _LastDepreciationDay = day; DepreciateObjects(); }
    }
}

void LotSession::DepreciateObjects() {
    for (auto e : _VM->Entities) {
        auto go = dynamic_cast<VMGameObject*>(e);
        if (go == nullptr || go->MultitileGroup == nullptr || go->MultitileGroup->BaseObject() != go) continue;
        if (go->Position() == FSO::LotView::Model::LotTilePos::OUT_OF_WORLD) continue;
        auto def = go->MasterDefinition ? go->MasterDefinition : (go->Object ? go->Object->OBJ : nullptr);
        if (def == nullptr || def->DailyDepreciation == 0) continue;
        int value = go->GetValue(FSO::SimAntics::Model::VMStackObjectVariable::CurrentValue);
        if (value <= (int)def->DepreciationLimit) continue;
        value = std::max<int>((int)def->DepreciationLimit, value - (int)def->DailyDepreciation);
        go->SetValue(FSO::SimAntics::Model::VMStackObjectVariable::CurrentValue, (int16_t)value);
        if (go->MultitileGroup->Price > 0) go->MultitileGroup->Price = value;
    }
}

int LotSession::Budget() {
    using Engine::Utils::VMTS1Neighbourhood;
    if (!_VM) return 0;
    if (_VM->TS1) return Primitives::VMTS1Budget::GetRawBudget(_VM.get());
    return _VM->GetGlobalValue(VMTS1Neighbourhood::GLOBAL_BUDGET_DIV) * 10000 + _VM->GetGlobalValue(VMTS1Neighbourhood::GLOBAL_BUDGET_MOD);
}

void LotSession::SetBudget(int value) {
    if (!HasFamilyBudget()) return; // Actorless lot editing never transacts a household purse.
    using Engine::Utils::VMTS1Neighbourhood;
    if (!_VM) return;
    if (value < 0) value = 0;
    if (value != Budget()) MarkLotEdited();
    if (_VM->TS1) { Primitives::VMTS1Budget::SetBudget(_VM.get(), value); return; }
    _VM->SetGlobalValue(VMTS1Neighbourhood::GLOBAL_BUDGET_DIV, (int16_t)(value / 10000));
    _VM->SetGlobalValue(VMTS1Neighbourhood::GLOBAL_BUDGET_MOD, (int16_t)(value % 10000));
}

void LotSession::EnableBuildHistory(bool enabled, bool compact) {
    if (enabled == _BuildHistoryEnabled && compact == _CompactBuildHistory) return;
    ClearBuildHistory();
    _BuildHistoryEnabled = enabled;
    _CompactBuildHistory = compact;
}

void LotSession::ClearBuildHistory() {
    FinalizeBuildHistory(nullptr);
}

bool LotSession::ClearBuildHistory(std::string& error) {
    return FinalizeBuildHistory(&error);
}

bool LotSession::FinalizeBuildHistory(std::string* error) {
    // Keep failed finalizations for retry and hide the invalid history.
    _BuildHistoryFinalizePending = true;
    if (!FinalizeBuildRange(0, error)) return false;
    _BuildHistory.clear();
    _BuildCursor = 0;
    _BuildHistoryFinalizePending = false;
    return true;
}

bool LotSession::FinalizeBuildRange(size_t first, std::string* error) {
    try {
        for (size_t i = first; i < _BuildHistory.size(); ++i) {
            auto& edit = _BuildHistory[i];
            if (!edit.FinalizeObject) continue;
            edit.FinalizeObject();
            edit.FinalizeObject = {};
        }
    } catch (const std::exception& ex) {
        if (error) *error = ex.what();
        return false;
    }
    return true;
}

LotSession::BuildObjectHistory LotSession::BeginBuildObjectEdit() {
    if ((_BuildHistoryFinalizePending ||
        (!_BuildHistory.empty() && _Ctx->Architecture()->CommittedRevision() != _BuildRevision)) &&
        !FinalizeBuildHistory(nullptr)) return BuildObjectHistory::Blocked;
    return _BuildHistoryEnabled && _VM->TS1 ? BuildObjectHistory::Ready : BuildObjectHistory::Unavailable;
}

void LotSession::RecordBuildObjectEdit(int beforeBudget, std::function<bool(bool)> change,
                                      std::function<void()> finalize) {
    BuildEdit edit;
    edit.BeforeBudget = beforeBudget;
    edit.AfterBudget = Budget();
    edit.BeforeSpent = edit.AfterSpent = ArchitectureSpent;
    edit.ChangeObject = std::move(change);
    edit.FinalizeObject = std::move(finalize);
    RecordBuildEdit(std::move(edit));
}

bool LotSession::RecordBuildEdit(BuildEdit edit) {
    if (!FinalizeBuildRange(_BuildCursor)) {
        _BuildHistoryFinalizePending = true;
        return false;
    }
    _BuildHistory.resize(_BuildCursor);
    _BuildHistory.push_back(std::move(edit));
    _BuildCursor = _BuildHistory.size();
    _BuildRevision = _Ctx->Architecture()->CommittedRevision();
    // Keep the active gesture directly editable. Older entries retain all
    // callbacks and exact data, including the original grass for undo/redo.
    if (_CompactBuildHistory && _BuildCursor > 1) _BuildHistory[_BuildCursor - 2].Compact();
    return true;
}

bool LotSession::SetBuildRoof(float pitch, uint32_t style) {
    auto* arch = _Ctx->Architecture();
    const auto currentPitch = arch->RoofPitch;
    if (!FSO::Common::TS1::RoofPitchReplacesFactory(currentPitch, pitch)) pitch = currentPitch;
    if (pitch == currentPitch && style == arch->RoofStyle) return true;

    const auto history = BeginBuildObjectEdit();
    if (history == BuildObjectHistory::Blocked) return false;
    if (history == BuildObjectHistory::Ready) {
        // DVD roof changes join the same history as floors and walls.
        BuildEdit edit;
        edit.Roof = BuildEdit::RoofChange{{currentPitch, arch->RoofStyle, arch->RoofUserSet},
                                          {pitch, style, true}};
        edit.BeforeBudget = edit.AfterBudget = Budget();
        edit.BeforeSpent = edit.AfterSpent = ArchitectureSpent;
        if (!RecordBuildEdit(std::move(edit))) return false;
    }
    arch->SetRoof(pitch, style);
    arch->RoofUserSet = true;
    MarkLotEdited();
    return true;
}

std::vector<LotSession::StairFloorCell> LotSession::CaptureStairFloor() const {
    const auto* arch = _Ctx->Architecture();
    if (arch->Floors.size() < 2 || arch->TS1FloorPresent.size() < 2) return {};
    const auto& floor = arch->Floors[1];
    const auto& present = arch->TS1FloorPresent[1];
    std::vector<StairFloorCell> result;
    result.reserve(floor.size());
    for (size_t offset = 0; offset < floor.size(); ++offset) {
        const auto pattern = floor[offset].Pattern;
        result.push_back({pattern, offset < present.size() ? present[offset] != 0 : pattern != 0 && pattern < 65534});
    }
    return result;
}

int LotSession::FinishStairEdit(const std::vector<StairFloorCell>& before, int price,
                               std::function<bool(bool)> change, std::function<void()> finalize) {
    BuildEdit edit;
    edit.BeforeBudget = Budget();
    edit.BeforeSpent = ArchitectureSpent;
    const auto after = CaptureStairFloor();
    if (before.size() != after.size() || before.size() > UINT16_MAX) {
        SetBudget(Budget() - price);
        ClearBuildHistory();
        return HasFamilyBudget() ? -price : 0;
    }
    int64_t removedValue = 0;
    for (size_t offset = 0; offset < before.size(); ++offset) {
        const auto old = before[offset], now = after[offset];
        if (old.Pattern == now.Pattern && old.Present == now.Present) continue;
        edit.Floors.push_back({uint16_t(offset), 1, old.Pattern, now.Pattern, old.Present, now.Present});
        if (old.Present && !now.Present && old.Pattern != 0 && old.Pattern < 65534)
            removedValue += std::max<int32_t>(0, Utils::PatternReplaceCount::GetFloorPrice(old.Pattern));
    }
    // Installing or moving a stair refunds the floor it opens.
    const auto refund = std::min({(4 * removedValue + 2) / 5, int64_t(INT32_MAX) - (edit.BeforeBudget - price),
                                 int64_t(ArchitectureSpent) - INT32_MIN, int64_t(INT32_MAX)});
    ArchitectureSpent -= int(refund);
    SetBudget(int(edit.BeforeBudget - price + refund));
    edit.AfterBudget = Budget();
    edit.AfterSpent = ArchitectureSpent;
    edit.RestoreObjectEditBudget = true;
    edit.ChangeObject = std::move(change);
    edit.FinalizeObject = std::move(finalize);
    if (edit.ChangeObject) RecordBuildEdit(std::move(edit));
    else ClearBuildHistory();
    return HasFamilyBudget() ? int(refund - price) : 0;
}

bool LotSession::CanChangeBuildHistory(bool redo) {
    if (!_BuildHistoryEnabled || _BuildHistoryFinalizePending || _BuildHistory.empty()) return false;
    if (_Ctx->Architecture()->CommittedRevision() != _BuildRevision) {
        ClearBuildHistory();
        return false;
    }
    return redo ? _BuildCursor < _BuildHistory.size() : _BuildCursor > 0;
}

bool LotSession::ChangeBuildHistory(bool redo) {
    if (!CanChangeBuildHistory(redo)) return false;
    auto& edit = _BuildHistory[redo ? _BuildCursor : _BuildCursor - 1];
    if (Budget() != (redo ? edit.BeforeBudget : edit.AfterBudget) ||
        ArchitectureSpent != (redo ? edit.BeforeSpent : edit.AfterSpent)) {
        ClearBuildHistory();
        return false;
    }
    if (!edit.Expand()) return false;
    auto* arch = _Ctx->Architecture();
    const auto finish = [&] {
        if (_CompactBuildHistory && &edit != &_BuildHistory.back()) edit.Compact();
        if (redo) ++_BuildCursor;
        else --_BuildCursor;
        _BuildRevision = arch->CommittedRevision();
        arch->SignalRedraw();
        return true;
    };
    if (edit.Roof) {
        const auto& previous = redo ? edit.Roof->Before : edit.Roof->After;
        if (arch->RoofPitch != previous.Pitch || arch->RoofStyle != previous.Style ||
            arch->RoofUserSet != previous.UserSet) {
            ClearBuildHistory();
            return false;
        }
        const auto& next = redo ? edit.Roof->After : edit.Roof->Before;
        arch->SetRoof(next.Pitch, next.Style);
        arch->RoofUserSet = next.UserSet;
        MarkLotEdited();
        return finish();
    }
    if (edit.ChangeObject) {
        const auto targetBudget = redo ? edit.AfterBudget : edit.BeforeBudget;
        if (edit.RestoreObjectEditBudget && (targetBudget < 0 || targetBudget > std::numeric_limits<int>::max()))
            return false;
        if (!edit.ChangeObject(redo)) return false;
        if (edit.RestoreObjectEditBudget) {
            edit.ApplyFloors(*arch, redo);
            SetBudget(int(targetBudget));
            ArchitectureSpent = redo ? edit.AfterSpent : edit.BeforeSpent;
        }
        // A restored sale is charged at full value. Shift the expected purse
        // at each history boundary by the difference from the original edit.
        const auto adjustment = Budget() - (redo ? edit.AfterBudget : edit.BeforeBudget);
        for (auto& entry : _BuildHistory) {
            entry.BeforeBudget += adjustment;
            entry.AfterBudget += adjustment;
        }
        return finish();
    }
    const auto targetBudget = redo ? edit.AfterBudget : edit.BeforeBudget;
    if (targetBudget < 0 || targetBudget > std::numeric_limits<int>::max()) return false;
    if (!std::all_of(edit.Walls.begin(), edit.Walls.end(), [&](const auto& wall) {
            return Utils::MatchBuildWallStory(*arch, wall, redo);
        })) {
        ClearBuildHistory();
        return false;
    }
    for (const auto& cell : edit.Terrain) {
        const auto x = int16_t(cell.Offset % arch->Width);
        const auto y = int16_t(cell.Offset / arch->Width);
        if (cell.BeforeHeight != cell.AfterHeight)
            arch->SetTerrainHeight(x, y, redo ? cell.AfterHeight : cell.BeforeHeight);
    }
    // Elevation history swaps the whole saved grass map, including paint
    // applied outside the stroke since that history entry was recorded.
    for (size_t offset = 0; offset < edit.TerrainGrass.size(); ++offset) {
        auto& previous = edit.TerrainGrass[offset];
        const auto current = arch->Terrain->GrassState[offset];
        if (previous == current) continue;
        arch->SetTerrainGrass(int16_t(offset % arch->Width), int16_t(offset / arch->Width), previous);
        previous = current;
    }
    edit.ApplyFloors(*arch, redo);
    if (!edit.BeforePoolShape.empty()) {
        arch->RestoreTS1PoolRim(redo ? edit.AfterPoolShape : edit.BeforePoolShape);
    } else if (!edit.PoolRim.empty()) {
        auto rim = arch->TS1PoolRim;
        for (const auto& cell : edit.PoolRim) {
            if (!redo || cell.ReapplyOnRedo)
                rim[cell.Offset] = redo ? cell.After : cell.Before;
        }
        arch->RestoreTS1PoolRim(rim);
    }
    bool topologyChanged = false;
    for (const auto& wall : edit.Walls) {
        Utils::ApplyBuildWallStory(*arch, wall, redo);
        topologyChanged |= wall.TopologyChanges;
    }
    if (!edit.Walls.empty() && edit.Floors.empty())
        Utils::FinalizeBuildWallEdits(*arch, topologyChanged);
    SetBudget(int(targetBudget));
    ArchitectureSpent = redo ? edit.AfterSpent : edit.BeforeSpent;
    return finish();
}

void LotSession::PaintDesktopGrass(int x, int y, int signedDelta) {
    auto* arch = _Ctx->Architecture();
    if (x <= 0 || y <= 0 || x >= arch->Width - 1 || y >= arch->Height - 1) return;
    if (_GrassBrushState.empty()) _GrassBrushState = arch->Terrain->GrassState;
    auto& grass = _GrassBrushState[size_t(y) * arch->Width + x];
    // The authored grass byte has the opposite direction from the render byte.
    grass = uint8_t(std::clamp(int(grass) - signedDelta, 0, 255));
    if (arch->GetTerrainGrass(int16_t(x), int16_t(y)) == grass) return;

    const bool historyCurrent = _BuildRevision == arch->CommittedRevision();
    arch->SetTerrainGrass(int16_t(x), int16_t(y), grass);
    if (historyCurrent) _BuildRevision = arch->CommittedRevision();
    MarkLotEdited();
}

bool LotSession::RunArchitecture(std::vector<Model::VMArchitectureCommand>& commands, int& cost,
                                 std::optional<uint64_t> previousElevationRevision) {
    cost = 0;
    if (commands.empty()) return false;
    auto arch = _Ctx->Architecture();
    // VMNetArchitectureCmd.Execute sets CallerUID = the actor; RunCommands needs an avatar with that persist id
    VMEntity* actor = SelectedSim();
    if (actor == nullptr) for (auto e : _VM->Entities) if (dynamic_cast<VMAvatar*>(e)) { actor = e; break; }
    const bool actorless = !HasFamilyBudget();
    if (actor == nullptr && !actorless) return false;
    for (auto& c : commands) c.CallerUID = actorless ? 0 : actor->PersistID;
    // the price first (VMTSOGlobalLinkStub: the transaction must succeed before the commands run)
    cost = arch->SimulateCommands(commands, false, actorless);
    if (!CanAfford(cost)) return false;
    if ((_BuildHistoryFinalizePending ||
        (!_BuildHistory.empty() && arch->CommittedRevision() != _BuildRevision)) &&
        !FinalizeBuildHistory(nullptr)) return false;
    using Type = Model::VMArchitectureCommandType;
    const auto isFloor = [](const auto& command) {
        return command.Type == Type::FLOOR_RECT || command.Type == Type::FLOOR_FILL ||
               command.Type == Type::POOL_DELETE || command.Type == Type::POND_DELETE;
    };
    const auto isWall = [](const auto& command) {
        switch (command.Type) {
            case Type::WALL_LINE: case Type::WALL_DELETE: case Type::WALL_RECT:
            case Type::PATTERN_DOT: case Type::PATTERN_FILL:
                return true;
            default:
                return false;
        }
    };
    const auto isElevation = [](const auto& command) {
        return command.Type == Type::TERRAIN_RAISE || command.Type == Type::TERRAIN_FLATTEN;
    };
    const bool recordEdit = _BuildHistoryEnabled && _VM->TS1 &&
        std::all_of(commands.begin(), commands.end(), [&](const auto& command) {
            return command.level > 0 && size_t(command.level) <= arch->Walls.size() &&
                (isElevation(command) || isWall(command) || isFloor(command));
        });
    const auto beforeRevision = arch->CommittedRevision();
    decltype(arch->Floors) beforeFloors;
    decltype(arch->TS1FloorPresent) beforePresent;
    std::vector<uint8_t> beforePoolRim, beforePoolTiles;
    std::vector<int8_t> beforePond;
    std::vector<Utils::BuildWallSnapshot> beforeWalls;
    std::vector<int16_t> beforeHeights;
    std::vector<uint8_t> beforeGrass;
    const int beforeBudget = Budget(), beforeSpent = ArchitectureSpent;
    if (recordEdit && std::any_of(commands.begin(), commands.end(), isElevation)) {
        beforeHeights = arch->Terrain->Heights;
        beforeGrass = arch->Terrain->GrassState;
        // Keep the brush's working map independent of saved elevation edits.
        if (_GrassBrushState.empty()) _GrassBrushState = beforeGrass;
    }
    if (recordEdit && std::any_of(commands.begin(), commands.end(), [&](const auto& command) {
            return isWall(command) || isFloor(command);
        })) {
        beforeFloors = arch->Floors;
        beforePresent = arch->TS1FloorPresent;
        if (std::any_of(commands.begin(), commands.end(), isFloor)) {
            beforePoolRim = arch->TS1PoolRim;
            beforePoolTiles = arch->TS1PoolTiles;
            beforePond = arch->TS1WaterTiles;
        }
        for (size_t story = 0; story < arch->Walls.size(); ++story) {
            if (std::any_of(commands.begin(), commands.end(), [&](const auto& command) {
                    // A floor command can also touch diagonal wall cells.
                    return size_t(command.level) == story + 1 && !isElevation(command);
                })) {
                beforeWalls.push_back(Utils::CaptureBuildWallStory(*arch, story));
            }
        }
    }
    arch->RunCommands(commands, false, actorless);
    if (getenv("ST_DEBUG_PLACE")) for (auto& c : commands) {
        auto f = arch->GetFloor((int16_t)c.x, (int16_t)c.y, c.level); auto w = arch->GetWall((int16_t)c.x, (int16_t)c.y, c.level);
        printf("[arch] cmd %d at %d,%d L%d x2 %d y2 %d pat %d style %d -> floor %d wallsegs %d\n", (int)c.Type, c.x, c.y, (int)c.level, c.x2, c.y2, c.pattern, c.style, f.Pattern, (int)w.Segments);
    }
    SetBudget(Budget() - cost);
    ArchitectureSpent += cost; // TS1(sims)
    if (beforeRevision != arch->CommittedRevision() || cost != 0) {
        MarkLotEdited();
        if (recordEdit) {
            BuildEdit edit;
            edit.BeforeBudget = beforeBudget;
            edit.AfterBudget = Budget();
            edit.BeforeSpent = beforeSpent;
            edit.AfterSpent = ArchitectureSpent;
            for (size_t offset = 0; offset < beforeHeights.size(); ++offset) {
                const auto height = arch->Terrain->Heights[offset];
                if (beforeHeights[offset] != height)
                    edit.Terrain.push_back({offset, beforeHeights[offset], height});
            }
            if (!edit.Terrain.empty() || (!beforeGrass.empty() && beforeGrass != arch->Terrain->GrassState))
                edit.TerrainGrass = std::move(beforeGrass);
            bool supported = true;
            const bool floorPaintOnly = std::all_of(commands.begin(), commands.end(), [](const auto& command) {
                return (command.Type == Type::FLOOR_RECT || command.Type == Type::FLOOR_FILL) &&
                    command.pattern < 65534;
            });
            const bool wallLineOnly = std::all_of(commands.begin(), commands.end(), [](const auto& command) {
                return command.Type == Type::WALL_LINE || command.Type == Type::WALL_DELETE;
            });
            for (const auto& before : beforeWalls) {
                auto wall = Utils::DiffBuildWallStory(before, Utils::CaptureBuildWallStory(*arch, before.Story),
                                                      floorPaintOnly, wallLineOnly);
                if (!wall) {
                    supported = false;
                    break;
                }
                if (!wall->Cells.empty()) edit.Walls.push_back(std::move(*wall));
            }
            for (size_t story = 0; story < beforeFloors.size() && supported; ++story) {
                const auto& before = beforeFloors[story];
                const auto& after = arch->Floors[story];
                const auto& oldPresent = beforePresent[story];
                const auto& newPresent = arch->TS1FloorPresent[story];
                for (size_t offset = 0; offset < before.size(); ++offset) {
                    const auto oldPattern = before[offset].Pattern, pattern = after[offset].Pattern;
                    const bool oldCovered = offset < oldPresent.size() ? oldPresent[offset] : oldPattern != 0 && oldPattern < 65534;
                    const bool newCovered = offset < newPresent.size() ? newPresent[offset] : pattern != 0 && pattern < 65534;
                    if (oldPattern == pattern && oldCovered == newCovered) continue;
                    const bool oldWet = story == 0 && offset < beforePond.size() && beforePond[offset] != -1;
                    const bool wet = story == 0 && offset < arch->TS1WaterTiles.size() && arch->TS1WaterTiles[offset] != -1;
                    // A normal pond owns the ground water byte. Leave imported
                    // pond/pool overlaps and split-wall terrain out of this history.
                    const bool overlappingPool = oldWet && offset < beforePoolTiles.size() && beforePoolTiles[offset];
                    if (offset > UINT16_MAX || overlappingPool || oldWet != (oldPattern == 65534) || wet != (pattern == 65534)) {
                        supported = false;
                        break;
                    }
                    edit.Floors.push_back({uint16_t(offset), uint8_t(story), oldPattern, pattern, oldCovered, newCovered});
                }
            }
            if (!beforePond.empty() && beforePond != arch->TS1WaterTiles) {
                edit.BeforePond = std::move(beforePond);
                edit.AfterPond = arch->TS1WaterTiles;
            }
            const bool changesPoolShape = std::any_of(edit.Floors.begin(), edit.Floors.end(), [](const BuildEdit::FloorCell& cell) {
                return (cell.BeforePattern == UINT16_MAX) != (cell.AfterPattern == UINT16_MAX);
            });
            if (changesPoolShape) {
                // A dig or drain rebuilds the entire rim, including cells a
                // previous floor-eraser Redo may have left restored.
                edit.BeforePoolShape = std::move(beforePoolRim);
                edit.AfterPoolShape = arch->TS1PoolRim;
            } else if (!beforePoolRim.empty() && beforePoolRim != arch->TS1PoolRim) {
                const bool erasesGroundFloor = std::all_of(commands.begin(), commands.end(), [](const auto& cmd) {
                    return cmd.Type == Type::FLOOR_RECT && cmd.level == 1 && cmd.pattern == 0;
                });
                for (size_t offset = 0; offset < beforePoolRim.size(); ++offset) {
                    const auto before = beforePoolRim[offset], after = arch->TS1PoolRim[offset];
                    if (before == after) continue;
                    // PC Undo restores the dry edge. Redo reapplies the ordinary floor
                    // edits in that gesture but leaves bare edge removals undone.
                    const bool bareEdge = erasesGroundFloor && before != 0 && after == 0 &&
                        beforeFloors[0][offset].Pattern == 0 && arch->Floors[0][offset].Pattern == 0;
                    edit.PoolRim.push_back({offset, before, after, !bareEdge});
                }
            }
            if (supported && (!edit.TerrainGrass.empty() || !edit.Floors.empty() || !edit.Walls.empty() ||
                              !edit.PoolRim.empty())) {
                const bool continuesStroke = previousElevationRevision == beforeRevision &&
                    _BuildRevision == beforeRevision && !_BuildHistory.empty() &&
                    _BuildCursor == _BuildHistory.size() &&
                    std::all_of(commands.begin(), commands.end(), isElevation) &&
                    !_BuildHistory.back().TerrainGrass.empty() && _BuildHistory.back().AfterBudget == beforeBudget &&
                    _BuildHistory.back().AfterSpent == beforeSpent;
                if (continuesStroke) {
                    auto& stroke = _BuildHistory.back();
                    for (const auto& cell : edit.Terrain) {
                        auto existing = std::lower_bound(stroke.Terrain.begin(), stroke.Terrain.end(), cell.Offset,
                            [](const BuildEdit::TerrainCell& entry, size_t offset) { return entry.Offset < offset; });
                        if (existing != stroke.Terrain.end() && existing->Offset == cell.Offset) {
                            existing->AfterHeight = cell.AfterHeight;
                        } else {
                            stroke.Terrain.insert(existing, cell);
                        }
                    }
                    stroke.AfterBudget = edit.AfterBudget;
                    stroke.AfterSpent = edit.AfterSpent;
                    _BuildRevision = arch->CommittedRevision();
                } else {
                    RecordBuildEdit(std::move(edit));
                }
            } else {
                ClearBuildHistory();
            }
        } else {
            ClearBuildHistory();
        }
    }
    arch->SignalRedraw();
    return true;
}

static bool PetWaitMatches(const PendingDialog& dialog, VMEntity* source) {
    if (!source || source->Dead || !source->Object || !source->Thread) return false;
    if (!dialog.MatchesChoiceSource(source->Object->OBJ->GUID, 0, source->Thread.get(), source->Thread->BlockingState)) return false;
    if (!dialog.Block) return true;
    auto state = std::dynamic_pointer_cast<Primitives::VMDialogResult>(dialog.ChoiceCallerState.lock());
    return state && uint8_t(state->Type) == 9 && !state->Responded;
}

bool LotSession::PetChoiceCurrent(const PendingDialog& dialog) const {
    if (dialog.Type != 9 || dialog.Choices.empty()) return false;
    auto source = _VM->GetObjectById(dialog.CallerID);
    if (!PetWaitMatches(dialog, source) || source->Thread->Stack.empty()) return false;
    auto pet = dynamic_cast<VMAvatar*>(_VM->GetObjectById(dialog.AvatarID));
    return pet && !pet->Dead && pet->Object && pet->Object->OBJ->GUID == dialog.Choices.front().GUID &&
           source->Thread->Stack.back()->StackObject == pet;
}

static bool IsVacantEditorNotice(const VMEntity& caller, uint8_t type) {
    const auto& stack = caller.Thread->Stack;
    if (stack.empty() || !stack.back()->Routine || stack.back()->Routine->ID != 4119 ||
        !stack.back()->CodeOwner) return false;
    switch (stack.back()->CodeOwner->GUID) {
        case 0x8963d7c1: return type == 1; // Help System: enable/disable help.
        case 0xf9edb066: // Downtown
        case 0x48eead1c: // Vacation
        case 0x69347d77: // Old Town
        case 0x96149594: // Studio Town
        case 0xd557147b: // Magic Town
            return type == 0;
        default:
            return false;
    }
}

uint32_t LotSession::TutorialRelationshipSubject() {
    auto* selected = SelectedSim();
    auto* content=FSO::Content::Content::Get();
    auto* neighborhood=content&&content->Neighborhood?content->Neighborhood.get():nullptr;
    auto* vm = VM();
    if(!selected||!selected->Object||!vm||!neighborhood||!neighborhood->Neighbors||!content->WorldObjects)return 0;
    auto& world=*content->WorldObjects;
    const auto selectedGuid=selected->Object->GUID;
    const auto& entries=neighborhood->Neighbors->Entries;
    const auto owner=std::find_if(entries.begin(),entries.end(),[&](const auto& person){
        return person->NeighbourID>0&&person->GUID==selectedGuid;
    });
    if(owner==entries.end())return 0;
    const auto* family=neighborhood->GameState.ActiveFamily;
    const auto& avatars=vm->Context->ObjectQueries->Avatars;
    const std::string localDirectory=neighborhood->LoadedCharacterDirectory+"/";
    const auto& registeredFiles=neighborhood->CharacterFiles;
    std::unordered_set<uint32_t> seen;
    // DVD selector 3 sorts the directional relationship from the active Sim.
    // The tie uses registered character definitions; retain the load order of
    // the local character files when equivalent scores reach that tie.
    using FSO::SimAntics::Model::VMPersonDataVariable;
    using FSO::SimAntics::VMAvatar;
    using Rank=std::tuple<bool,bool,int,std::size_t,std::string_view,uint32_t>;
    std::optional<Rank> best;
    for(const auto& person:entries){
        const auto guid=person->GUID;
        if(person->NeighbourID<=0||guid==selectedGuid||!seen.insert(guid).second)continue;
        const auto relation=(*owner)->Relationships.find(person->NeighbourID);
        if(relation==(*owner)->Relationships.end()||relation->second.empty())continue;
        const auto definition=world.Entries.find(guid);
        if(definition==world.Entries.end()||!definition->second.Person)continue;

        const auto it=std::find_if(avatars.begin(),avatars.end(),[&](auto* actor){
            return actor&&!actor->Dead&&!actor->GhostImage&&actor->Object->GUID==guid;
        });
        const auto personWord=[&](int index){
            if(it!=avatars.end())return static_cast<VMAvatar*>(*it)->GetPersonData(static_cast<VMPersonDataVariable>(index));
            return std::size_t(index)<person->PersonData.size()?person->PersonData[index]:int16_t{};
        };
        const auto& path=definition->second.FileName;
        constexpr int familyNumber=61; // The TS1 word has a different meaning from TSO IncomingFriends.
        if(personWord(int(VMPersonDataVariable::PersonType))!=6&&
           (path.compare(0,localDirectory.size(),localDirectory)!=0||personWord(familyNumber)==0))continue;

        const bool inFamily=family&&std::find(family->FamilyGUIDs.begin(),family->FamilyGUIDs.end(),guid)
            !=family->FamilyGUIDs.end();
        const auto file=std::find(registeredFiles.begin(),registeredFiles.end(),path);
        Rank rank{!inFamily,it==avatars.end(),-int(relation->second.front()),
            std::size_t(file-registeredFiles.begin()),path,guid};
        if(!best||rank<*best)best=rank;
    }
    return best ? std::get<5>(*best) : 0;
}

uint64_t LotSession::FrontDialogPresentationId() {
    if (Dialogs.empty()) return 0;
    // The app's dialog view survives a lot change. Identifiers are shared by
    // sessions and assigned only on the UI thread.
    static uint64_t lastId = 0;
    auto& id = Dialogs.front().PresentationId;
    if (!id) id = ++lastId;
    return id;
}

void LotSession::RespondDialog(int code, const std::string& text) {
    if (Dialogs.empty()) return;
    if (Dialogs.front().Type == 9) {
        const auto& dialog = Dialogs.front();
        if (dialog.Block && !dialog.ChoiceSourceResolved) return;
        auto source = _VM->GetObjectById(dialog.CallerID);
        if (!PetWaitMatches(dialog, source)) {
            Dialogs.erase(Dialogs.begin());
            return; // The replacement interaction owns its own wait.
        }
        const bool accept = code == 1 && PetChoiceCurrent(dialog);
        if (accept) {
            if (std::none_of(dialog.Choices.begin(), dialog.Choices.end(), [&](const auto& choice) {
                return std::to_string(choice.Value) == text;
            })) return;
        } else if (code != 0 && PetChoiceCurrent(dialog)) return;
        if (dialog.Block) {
            auto state = std::static_pointer_cast<Primitives::VMDialogResult>(dialog.ChoiceCallerState.lock());
            state->ResponseText = accept ? text : "-1";
            state->ResponseCode = accept ? 1 : 0;
            state->Responded = true;
            MarkLotEdited();
        }
        Dialogs.erase(Dialogs.begin());
        return;
    }
    const auto& d = Dialogs.front();
    if(d.Type==10){
        auto source=dynamic_cast<VMAvatar*>(_VM->GetObjectById(d.CallerID));
        auto currentContent=FSO::Content::Content::Get();auto currentProvider=currentContent?currentContent->Neighborhood.get():nullptr;
        auto sourceRecord=currentProvider?currentProvider->GetNeighborByID(d.ChoiceCallerNID):nullptr;
        const bool sourceCurrent=source&&!source->Dead&&source->Thread&&sourceRecord&&sourceRecord->Unknown1==1&&sourceRecord->GUID==d.ChoiceCallerGUID&&
            d.MatchesChoiceSource(source->Object->OBJ->GUID,source->GetPersonData(Model::VMPersonDataVariable::NeighborId),source->Thread.get(),source->Thread->BlockingState);
        if(!sourceCurrent){
            // Closing an expired presentation never answers its replacement.
            if(code==0&&text=="-1")Dialogs.erase(Dialogs.begin());
            return;
        }
        odh_host::PhonebookSelection offered;offered.ready=d.ChoicesReady;
        std::optional<size_t> selected;
        for(size_t i=0;i<d.Choices.size();++i){const auto& choice=d.Choices[i];offered.choices.push_back({choice.Label,choice.Value});if(std::to_string(choice.Value)==text)selected=i;}
        if(text!="-1"&&!selected)return;
        const auto expected=odh_host::phonebook_response(offered,selected);
        if(!expected||expected->code!=code||expected->text!=text)return;
        if(selected){
            auto content=FSO::Content::Content::Get();auto provider=content?content->Neighborhood.get():nullptr;
            const auto& choice=d.Choices[*selected];
            auto neighbor=provider?provider->GetNeighborByID(int16_t(choice.Value)):nullptr;
            auto caller=dynamic_cast<VMAvatar*>(_VM->GetObjectById(d.CallerID));
            auto owner=caller&&provider?provider->GetNeighborByID(caller->GetPersonData(Model::VMPersonDataVariable::NeighborId)):nullptr;
            if(!caller||caller->Dead||!owner||owner->Unknown1!=1||owner->GUID!=caller->Object->OBJ->GUID||!neighbor||neighbor->Unknown1!=1||neighbor->GUID!=choice.GUID||neighbor->PersonData.size()<=65||neighbor->PersonData[61]==0||neighbor->PersonData[65]>=2)return;
            bool related=false;for(auto key:owner->OrderedRelationshipKeys())if(int16_t(uint32_t(key)&65535U)==choice.Value)related=true;
            if(!related)return;
        }
    }
    const auto callerID = d.CallerID;
    const auto type = d.Type;
    const auto blocked = d.Block;
    Dialogs.erase(Dialogs.begin());
    if (!blocked) return;
    // VMNetDialogResponseCmd
    auto caller = _VM->GetObjectById(callerID);
    if (caller == nullptr || caller->Thread == nullptr || caller->Thread->BlockingState == nullptr) return;
    if (caller->Thread->BlockingState->StateType() != Model::TSOPlatform::VMAsyncStateType::DialogResult) return;
    auto state = std::static_pointer_cast<Primitives::VMDialogResult>(caller->Thread->BlockingState);
    state->Responded = true;
    state->ResponseCode = (uint8_t)code;
    state->ResponseText = text;
    // The Help System and expansion introductions can update neighborhood
    // settings without changing the vacant property. An explicit save still
    // persists their script state.
    if (!_VM->TS1 || !IsLotEditor() || IsPublicEditor() || !IsVacantEditorNotice(*caller, type))
        MarkLotEdited();
}

void LotSession::Draw() {
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    double unused = 0;
    Draw(nullptr, unused);
}

void LotSession::Draw(const std::function<double()>* clock, double& lightingMs) {
#endif
    RefreshPortableModelsForDraw();
#if defined(__vita__)
    namespace trace = FSO::Common::VitaLotTrace;
    const auto prepareStart = trace::Enabled ? trace::Now() : 0;
#endif
    if (WallsMode == 0 && _CutUsesRoomSelection) {
        if (_CutHeightVersion != CurrentCutHeightVersion()) UpdateCutaway();
        const auto liveTarget = GetLiveCutTarget();
        const bool changedRoom = _CutLiveTarget.Room != liveTarget.Room;
        if (changedRoom || !(_CutLiveTarget.OutdoorTile == liveTarget.OutdoorTile)) {
            _CutLiveTarget = liveTarget;
            if (changedRoom) RebuildRoomCuts();
            ApplyMouseCut(false);
        }
    }
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    const double started = clock && *clock ? (*clock)() : 0;
#endif
    if (_VM && _VM->Context) _VM->Context->PrepareVisualLighting();
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    if (clock && *clock) lightingMs = (*clock)() - started;
#endif
#if defined(__vita__)
    const auto drawStart = trace::Enabled ? trace::Now() : 0;
    if (trace::Enabled) trace::Current.WorldPrepare += drawStart - prepareStart;
#endif
#if defined(__vita__) || defined(__SWITCH__)
    _World->Draw(Frame, true);
#else
    _World->Draw(Frame);
#endif
#if defined(__vita__)
    if (trace::Enabled) trace::Current.WorldDraw += trace::Now() - drawStart;
    namespace memory = FSO::Common::VitaMemoryTrace;
    if (memory::Census) {
        static thread_local uint64_t nextSample = 0;
        const auto now = trace::Now();
        if (now >= nextSample) {
            nextSample = now + 5'000'000;
            const auto iff = FSO::Files::Formats::IFF::IffFile::CensusSourcedSprites();
            const auto* avatar = FSO::Content::TS1::TS1AvatarContent::Get();
            const auto* content = FSO::Content::Content::Get();
            const auto heap = mallinfo();
            const auto images = [](memory::ImageKind kind) {
                return memory::ImageBytes[static_cast<unsigned>(kind)].load(std::memory_order_relaxed);
            };
            // Vita libc's size_t length modifier is not consistent across
            // SDK runtimes. Print unsigned long explicitly on this 32-bit host.
            const auto count = [](size_t bytes) { return static_cast<unsigned long>(bytes); };
            std::printf("[vita-native-memory-census] at_us=%llu house=%d heap_used=%llu heap_arena=%llu "
                "iff_files=%lu iff_chunks=%lu iff_frames=%lu iff_chunk=%lu iff_encoded=%lu spr=%lu spr2=%lu "
                "images_terrain=%lu images_world=%lu images_avatar=%lu images_raw=%lu images_hud=%lu pose_geometry=%lu "
                "mesh=%lu avatar_tex=%lu bcf_files=%lu keyframes=%lu object_files=%lu\n",
                static_cast<unsigned long long>(now), HouseNumber,
                static_cast<unsigned long long>(heap.uordblks), static_cast<unsigned long long>(heap.arena),
                count(iff.files), count(iff.chunks), count(iff.frames), count(iff.chunkBytes), count(iff.encodedBytes),
                count(iff.sprBytes), count(iff.spr2Bytes), count(images(memory::ImageKind::Terrain)),
                count(images(memory::ImageKind::World)), count(images(memory::ImageKind::Avatar)),
                count(images(memory::ImageKind::RawSprite)), count(images(memory::ImageKind::Hud)),
                count(memory::PoseGeometryBytes.load(std::memory_order_relaxed)),
                count(avatar ? avatar->AvatarMeshes.MemoryBytes() : 0),
                count(avatar ? avatar->AvatarTextures.MemoryBytes() : 0),
                count(avatar ? avatar->BCF.LoadedFiles() : 0), count(FSO::Vitaboy::Animation::KeyframeBytesLoaded()),
                count(content && content->WorldObjects ? content->WorldObjects->LoadedFileCount() : 0));
        }
    }
#endif
}

void LotSession::ConstrainDesktopCamera(st::Point viewportSize) {
    auto& state = _World->State;
    if (!_VM->TS1 || !Blueprint->Terrain || Blueprint->Width < 3 ||
        Blueprint->Width > 64 || Blueprint->Width != Blueprint->Height) {
        _World->DesktopCameraConstrained = false;
        return;
    }

    // The plans and camera origin are expressed in scene pixels. Scaled
    // framebuffer presentation must not expand the playable camera region.
    const int scale=SceneScale();
    viewportSize={viewportSize.X/scale,viewportSize.Y/scale};
    const auto generation = Blueprint->Terrain->OriginalHeightGeneration();
    const int zoom = int(state.Zoom()), rotation = int(state.Rotation());
    if (!_CameraLimits || _CameraLimits->TerrainGeneration != generation ||
        _CameraLimits->Viewport != viewportSize || _CameraLimits->Zoom != zoom ||
        _CameraLimits->Rotation != rotation) {
#if defined(ODH_VITA_TERRAIN_STRIPS)
        // The expensive elevation grid is identical across scales. Derive
        // the limits together, retaining only the bounds for this view.
        if (FSO::LotView::PortableSceneCollector::ReuseMediumImages && zoom >= 1 && zoom <= 3) {
            const auto& selected = _ZoomLimits[size_t(zoom - 1)];
            if (!selected || selected->TerrainGeneration != generation ||
                selected->Viewport != viewportSize || selected->Rotation != rotation) {
                const auto heights = Blueprint->Terrain->CopyOriginalHeightQuads(64, Blueprint);
                for (int z = 1; z <= 3; ++z) {
                    const auto plan = FSO::Common::TS1::PlanLotPictures(heights, Blueprint->Width,
                        viewportSize.X, viewportSize.Y, z, rotation, 29 << z);
                    _ZoomLimits[size_t(z - 1)] = DesktopCameraLimits{generation, viewportSize, z, rotation,
                        {(plan.MinX + 1) & ~3, plan.MinY}, {(plan.MaxX + 1) & ~3, plan.MaxY}};
                }
            }
            _CameraLimits = selected;
        } else
#endif
        {
            const auto heights = Blueprint->Terrain->CopyOriginalHeightQuads(64, Blueprint);
            const auto plan = FSO::Common::TS1::PlanLotPictures(heights, Blueprint->Width,
                viewportSize.X, viewportSize.Y, zoom, rotation, 29 << zoom);
            _CameraLimits = DesktopCameraLimits{generation, viewportSize, zoom, rotation,
                {(plan.MinX + 1) & ~3, plan.MinY}, {(plan.MaxX + 1) & ~3, plan.MaxY}};
        }
    }
    _World->DesktopCameraConstrained = true;
    const auto offset = Utils::OriginalRoomCutDetail::CameraGridOffset(state);
    const auto ground = Utils::OriginalRoomCutDetail::CameraGroundOrigin(state);
    const st::Vector2 origin(ground.X - offset.X, ground.Y - offset.Y);
    const auto& limits = *_CameraLimits;
    const st::Vector2 bounded(
        std::min(float(limits.Max.X), std::max(float(limits.Min.X), origin.X)),
        std::min(float(limits.Max.Y), std::max(float(limits.Min.Y), origin.Y)));
    if (bounded != origin)
        state.CenterTile(state.CenterTile() + state.WorldSpace.GetTileFromScreen(origin - bounded));
}

st::Point LotSession::DesktopCameraAnchor(st::Point viewportSize) {
    auto& state = _World->State;
    ConstrainDesktopCamera(viewportSize);
    const st::Point center(viewportSize.X / 2, viewportSize.Y / 2);
    st::Point anchor{-1, -1};
    Utils::PickOriginalWallTile(state, *Blueprint, center, SceneScale(), &anchor);
    // The outer terrain row is visible but lies outside the camera's
    // playable anchor area. Use the old view's interior quarter instead.
    if (_World->DesktopCameraConstrained && (anchor.X < 16 || anchor.Y < 16 ||
        anchor.X >= (Blueprint->Width - 1) * 16 || anchor.Y >= (Blueprint->Height - 1) * 16)) {
        using Utils::OriginalRoomCutDetail::Rotate;
        const int rotation = int(state.Rotation());
        const auto min = Rotate({0, 0}, rotation, 64 - Blueprint->Width);
        const int quarter = Blueprint->Width / 4 * 16 + 8;
        anchor = Rotate({min.X * 16 + quarter, min.Y * 16 + quarter},
            (4 - rotation) & 3, 64 * 16 - 1);
    }
    return anchor;
}

void LotSession::CenterDesktopCameraOn(st::Point viewportSize, st::Point anchor) {
    if (anchor.X < 0 || anchor.Y < 0 ||
        anchor.X >= Blueprint->Width * 16 || anchor.Y >= Blueprint->Height * 16) return;

    // Keep the terrain point at the center of the visible lot, above the HUD.
    auto& state = _World->State;
    const int scale = SceneScale();
    const st::Point center(viewportSize.X / 2, viewportSize.Y / 2);
    auto desired = center - Utils::ProjectOriginalCameraAnchor(state, *Blueprint, anchor, scale);
    desired.X = ((desired.X + scale) & ~(4*scale-1));
    const auto delta = Utils::OriginalRoomCutDetail::CameraOrigin(state, scale) - desired;
    state.CenterTile(state.CenterTile() + state.WorldSpace.GetTileFromScreen(ScenePoint(delta.X, delta.Y)));
    ConstrainDesktopCamera(viewportSize);
}

void LotSession::Rotate(int dir, std::optional<st::Point> viewportSize) {
    auto& state = _World->State;
    const int rotation = (int(state.Rotation()) + (dir > 0 ? 1 : 3)) & 3;
    const auto anchor = viewportSize ? DesktopCameraAnchor(*viewportSize) : st::Point{-1, -1};
    state.Rotation(WorldRotation(rotation));
    if (viewportSize) CenterDesktopCameraOn(*viewportSize, anchor);
    UpdateCutaway();
}

int LotSession::SceneScale() const {
    return _World ? _World->PresentationScale : 1;
}

int LotSession::DisplayZoom() const {
    return int(_World->ViewZoom());
}

bool LotSession::UsesSavedEditorCamera() const {
    return IsLotEditor();
}

std::optional<st::Point> LotSession::EditorCameraScroll() const {
    if (!UsesSavedEditorCamera() || !_World) return {};
    auto& state = _World->State;
    const auto offset = state.WorldSpace.GetScreenOffset();
    const auto origin = FSO::LotView::Utils::TileProjectionOrigin(state, {-offset.X, -offset.Y});
    // HOUS uses display pixels, independent of the render target scale.
    const auto scroll = (origin - EditorCameraRotationOffset(state)) * float(SceneScale());
    if (!ValidCameraScroll(scroll.X) || !ValidCameraScroll(scroll.Y)) return {};
    return st::Point(int32_t(scroll.X), int32_t(scroll.Y));
}

void LotSession::Zoom(int dir, std::optional<st::Point> viewportSize) {
    auto& st = _World->State;
    const int z = DisplayZoom() + (dir > 0 ? 1 : -1);
    if (z < 1 || z > 3) return;
    const auto anchor = viewportSize ? DesktopCameraAnchor(*viewportSize) : st::Point{-1, -1};
    // Far is the smallest authored sprite set. Use it at 1:1 at the widest
    // zoom so all three zoom levels keep their original field of view.
    const int scale = _HalfResolutionLot && z > 1 && _DisplayWidth % 2 == 0 && _DisplayHeight % 2 == 0 ? 2 : 1;
    if (SceneScale() != scale) {
        _World->PresentationScale = scale;
        Frame.Resize(_DisplayWidth / scale, _DisplayHeight / scale);
        st.SetDimensions(st::Vector2(float(Frame.Width), float(Frame.Height)));
        st.CenterTile(st.CenterTile());
        _World->InvalidatePreciseZoom();
        std::printf("[portable-perf] lot scene %dx%d, display %dx%d, zoom %d\n", Frame.Width, Frame.Height, _DisplayWidth, _DisplayHeight, z);
    }
    const auto assetZoom = WorldZoom(z - (scale == 2 ? 1 : 0));
    if (st.Zoom() == assetZoom) {
        if (viewportSize) CenterDesktopCameraOn(*viewportSize, anchor);
        if (Blueprint) UpdateCutaway(); // only the framebuffer changed
        return;
    }
#if defined(ODH_VITA_TERRAIN_STRIPS)
    const auto keep=[](const auto& world) {
        auto scene=FSO::LotView::Utils::PortableRasterRows ? world.PortableFrame() : nullptr;
        return scene ? scene->WarmSpritePayloads : nullptr;
    }(*_World);
#endif
    st.Zoom(assetZoom);
    if (viewportSize) CenterDesktopCameraOn(*viewportSize, anchor);
    // TS1(sims): sprite memory. An object's SPR2 holds the frames of all three zooms and decoded frames stay in
    // memory (near ones are 4x the medium ones: +17 MB on a full house). The zoom change above cleared the world's
    // texture cache and invalidated every object renderer, so no decoded pixels are referenced right now: drop them
    // all; the next frame decodes only what the new zoom shows.
    auto content = FSO::Content::Content::Get();
    if (content && content->WorldObjects) {
#if defined(ODH_VITA_TERRAIN_STRIPS)
        content->WorldObjects->DropDecodedSprites(FSO::LotView::PortableSceneCollector::ReuseMediumImages && bool(keep));
#else
        content->WorldObjects->DropDecodedSprites();
#endif
    }
    // FIX(sims) memory: the wall/floor frames (SPR#, walls.iff/floors.iff/*.wll/*.flr) of the old zoom as well
#if defined(ODH_VITA_TERRAIN_STRIPS)
    FSO::Files::Formats::IFF::IffFile::DropDecodedFrames(keep.get());
#else
    FSO::Files::Formats::IFF::IffFile::DropDecodedFrames();
#endif
    if (Blueprint) UpdateCutaway();
}

bool LotSession::CanChangeLevel(int dir, bool allowEmpty) const {
    if (!_World || !_Ctx || dir == 0) return false;
    int l = _World->State.Level() + dir;
    auto arch = _Ctx->Architecture();
    // The shared architecture reserves extra layers; the TS1 player controls
    // expose only the two original stories.
    if (l < 1 || l > 2 || l > (int)arch->Stories || (size_t)l > arch->Floors.size()) return false;
    if (dir > 0 && !allowEmpty) {
        bool any = false;
        for (auto& f : arch->Floors[(size_t)(l - 1)]) if (f.Pattern != 0) { any = true; break; }
        if (!any) for (auto& w : arch->Walls[(size_t)(l - 1)]) if ((int)w.Segments != 0) { any = true; break; }
        if (!any) return false;
    }
    return true;
}

void LotSession::ChangeLevel(int dir, bool allowEmpty) {
    if (!CanChangeLevel(dir, allowEmpty)) return;
    auto& st = _World->State;
    int l = st.Level() + dir;
    st.Level((int8_t)l);
    UpdateCutaway();
}

static constexpr uint32_t TutorialControllerGUID = 0xc3249a1d;
static constexpr size_t TutorialDeferredResidentAttribute = 4;
static VMEntity* FindTutorialController(const VM& vm) {
    for (auto* entity : vm.Entities)
        if (entity && !entity->Dead && entity->Object && entity->Object->OBJ &&
            entity->Object->OBJ->GUID == TutorialControllerGUID) return entity;
    return nullptr;
}

void LotSession::RecoverCanceledTutorial() {
    if (!_VM->TS1 || !_AllowsLive || _VM->GetGlobalValue(26) || Family.size() != 1) return;
    auto* controller = FindTutorialController(*_VM);
    if (!controller || !controller->Thread || controller->Thread->Stack.size() < 2) return;
    const auto& main = controller->Thread->Stack.front();
    if (!main || main->Caller != controller || main->CodeOwner != controller->Object ||
        !main->Routine || main->Routine->ID != 4096 || main->InstructionPointer != 1) return;

    // An early tutorial save temporarily leaves one resident out of the
    // household. Escape clears the flag without rewriting the saved objects.
    // Let the tutorial's own cancellation restore that resident before any
    // dialog or tick can resume the obsolete lesson.
    using Engine::Utils::VMTS1Neighbourhood;
    const auto& attributes = controller->AttributeData();
    if (attributes.size() <= TutorialDeferredResidentAttribute) return;
    const auto* resident = VMTS1Neighbourhood::GetNeighbor(attributes[TutorialDeferredResidentAttribute]);
    const auto* household = VMTS1Neighbourhood::CurrentFamily(_VM.get());
    auto* neighborhood = VMTS1Neighbourhood::Provider();
    if (!resident || !resident->GUID || !household || !neighborhood ||
        household->HouseNumber != HouseNumber || household->FamilyGUIDs.size() != 1) return;
    for (const auto* family : neighborhood->ListFamilies()) {
        if (family && family->ChunkID &&
            std::find(family->FamilyGUIDs.begin(), family->FamilyGUIDs.end(), resident->GUID) !=
                family->FamilyGUIDs.end()) return;
    }
    if (_VM->IsTS1TutorialController(controller) || _VM->RegisterTS1Tutorial(controller)) CancelTutorial();
}

void LotSession::StartTutorial() {
    if (!_VM || !_VM->TS1 || !_AllowsLive) return;
    if (auto* entity = FindTutorialController(*_VM)) {
        // A saved tutorial can already be inside one of Main's lesson calls,
        // after its registration instruction. Reattach the UI to that live
        // continuation without rerunning Init or rewinding the saved thread.
        // A saved later lesson can also survive clearing the tutorial flag.
        if (entity->Thread && entity->Thread->Stack.size() > 1) {
            const auto& main = entity->Thread->Stack.front();
            if (main && main->Caller == entity && main->CodeOwner == entity->Object &&
                main->Routine && main->Routine->ID == 4096) {
                const int pc = main->InstructionPointer;
                if (pc == 1 || pc == 7 || pc == 9) _VM->RegisterTS1Tutorial(entity);
            }
        }
        return;
    }
    // The DVD creates this controller through lot activation only if absent.
    if (_VM->GetGlobalValue(26))
        _Ctx->CreateObjectInstance(TutorialControllerGUID, LotTilePos::OUT_OF_WORLD, Direction::NORTH, true);
}

void LotSession::RememberDeferredTutorialResident() {
    if (_DeferredTutorialResident || !_VM->HasTS1Tutorial() || Family.size() != 1) return;
    const auto* controller = FindTutorialController(*_VM);
    if (!_VM->IsTS1TutorialController(controller) ||
        controller->AttributeData().size() <= TutorialDeferredResidentAttribute) return;
    const auto id = controller->AttributeData()[TutorialDeferredResidentAttribute];
    if (id <= 0) return;
    const auto* resident = Engine::Utils::VMTS1Neighbourhood::GetNeighbor(id);
    if (resident) _DeferredTutorialResident = resident->GUID;
}

bool LotSession::CancelTutorial() {
    if (!_VM || !_VM->HasTS1Tutorial()) return false;
    RememberDeferredTutorialResident();
    const auto selection = SelectedFamilyGUID();
    const int selectedIndex = Selected;
    const auto controllerID = _VM->CancelTS1Tutorial();
    if (!controllerID) return false;
    Dialogs.erase(std::remove_if(Dialogs.begin(), Dialogs.end(), [controllerID](const PendingDialog& dialog) {
        return dialog.Tutorial && dialog.CallerID == controllerID;
    }), Dialogs.end());
    ReconcileFamily(selection, selectedIndex);
    return true;
}

void LotSession::ScrollScreen(float dxPx, float dyPx) {
    // World::Scroll moves by basis vectors (FreeSims: GetScrollBasis); one unit of basis[0] is
    // TilePxWidth * multiplier pixels across, basis[1] the same distance down.
    auto& ws = _World->State.WorldSpace;
    int multiplier = ((1 << (3 - DisplayZoom())) * 3) / 2;
    float unitX = ws.TilePxWidth * multiplier;       // pixels per basis[0] unit
    float unitY = ws.TilePxHeight * multiplier * 2;  // pixels per basis[1] unit ((2,2) tiles down)
    if (unitX <= 0 || unitY <= 0) return;
    _World->Scroll(st::Vector2(dxPx / (unitX * SceneScale()), dyPx / (unitY * SceneScale())));
}

void LotSession::CenterOn(VMEntity* e) {
    if (!e || e->Dead || !_World) return;
    const auto level = _World->State.Level();
    // During object init the renderer can focus before the session owns its
    // Blueprint binding. Load finishes by rebuilding cutaway normally.
    if (_World->CenterTo(e->WorldUI.get()) && level != _World->State.Level() && Blueprint) UpdateCutaway();
}

void LotSession::SetWallsMode(int mode) {
    // DVD view word48 and roof byte51 are separate. Selecting uncut walls
    // explicitly hides the roof even when the wall mode was already Up.
    WallsMode = ((mode % 3) + 3) % 3;
    _RoofView = false;
    if (WallsMode == 2) _CutRooms.fill(NoCutRoom);
    UpdateCutaway();
}

void LotSession::ShowRoof() {
    if (_RoofView && WallsMode == 2) return;
    WallsMode = 2;
    _RoofView = true;
    UpdateCutaway();
}

bool LotSession::UsesOriginalRoomSelection() const {
    if (!_VM || !_VM->TS1) return false;
    const auto story = _World->State.Level();
    return story >= 1 && size_t(story) <= _Ctx->EnvironmentMaps.size() &&
        !_Ctx->EnvironmentMaps[story - 1].empty();
}

uint64_t LotSession::CurrentCutHeightVersion() const {
    // The terrain mesh can show temporary heights while a tool is held.
    // Keep the committed room masks until the tool releases that preview.
    if (!Blueprint->Terrain || _Ctx->Architecture()->TerrainPreviewShown) return _CutHeightVersion;
    return Blueprint->Terrain->OriginalHeightGeneration();
}

LotSession::LiveCutTarget LotSession::GetLiveCutTarget() const {
    if (!CanEnterLive() || _VM->GetGlobalValue(19) != 0) return {};
    const auto* entity = _VM->GetObjectById(_VM->GetGlobalValue(3));
    if (!entity || entity->Dead || entity->Position().Level != _World->State.Level()) return {};
    const auto& position = entity->Position();
    const auto roomIndex = _Ctx->GetEnvironmentRoomAt(position);
    if (roomIndex <= 0 || size_t(roomIndex) >= _Ctx->EnvironmentRooms.size()) return {};
    const auto& room = _Ctx->EnvironmentRooms[size_t(roomIndex)];
    LiveCutTarget target{room.CanonicalID, std::nullopt};
    if (room.Outside) target.OutdoorTile.emplace(position.TileX(), position.TileY());
    return target;
}

bool LotSession::SelectCutRooms(const st::Point& screen) {
    auto& world = _World->State;
    auto& projection = world.WorldSpace;
    const auto* arch = _Ctx->Architecture();
    const auto& map = _Ctx->EnvironmentMaps[world.Level() - 1];
    const auto sampleRoom = [&](int offset) -> std::optional<uint16_t> {
        const st::Point pixel{screen.X, screen.Y + offset};
        auto selected = Utils::PickOriginalWallTile(world, *Blueprint, pixel, SceneScale());
        if (!selected) {
            const auto approximate = projection.GetTileAtPosWithScroll(ScenePoint(pixel.X, pixel.Y));
            selected.emplace(int(std::floor(approximate.X)), int(std::floor(approximate.Y)));
        }
        const auto tile = *selected;
        if (tile.X < 1 || tile.Y < 1 || tile.X >= arch->Width - 1 || tile.Y >= arch->Height - 1)
            return std::nullopt;
        const auto index = size_t(tile.Y) * arch->Width + size_t(tile.X);
        if (index >= map.size()) return std::nullopt;
        const auto cell = map[index];
        const auto room = uint16_t(cell);
        // Split tiles are a distinct raw room result in the original selector.
        if (room == 0 || room != uint16_t(cell >> 16) || room >= _Ctx->EnvironmentRooms.size())
            return NoCutRoom;
        return _Ctx->EnvironmentRooms[room].CanonicalID;
    };

    const auto firstSample = sampleRoom(0);
    if (!firstSample) return false;
    const auto first = *firstSample;
    auto next = first;
    // The original checks the column below the pointer in half-diamond
    // steps. In each authored zoom three offsets fit below half a story.
    for (int step = 1; step <= 3 && next == first; ++step) {
        const auto sample = sampleRoom(step * int(projection.TilePxHeightHalf) * SceneScale());
        if (sample) next = *sample;
    }
    const auto previous = _CutRooms;
    for (const auto room : {first, next}) {
        if (room == NoCutRoom || std::find(_CutRooms.begin(), _CutRooms.end(), room) != _CutRooms.end()) continue;
        std::move_backward(_CutRooms.begin(), _CutRooms.end() - 1, _CutRooms.end());
        _CutRooms.front() = room;
    }
    return previous != _CutRooms;
}

void LotSession::RebuildRoomCuts() {
    auto* arch = _Ctx->Architecture();
    const auto& view = _World->State;
    _CutLocalEnabled = true;
    _CutWaitingForTerrain = false;
    _CutLiveTarget = _CutUsesRoomSelection ? GetLiveCutTarget() : LiveCutTarget{};
    if (_CutUsesRoomSelection) {
        std::vector<bool> combined(size_t(arch->Width) * arch->Height, false);
        bool complete = true;
        bool exterior = false;
        const std::array selected{_CutRooms[0], _CutRooms[1], _CutRooms[2], _CutLiveTarget.Room};
        for (const auto id : selected) {
            if (id == NoCutRoom) continue;
            const auto room = std::find_if(_Ctx->EnvironmentRooms.begin(), _Ctx->EnvironmentRooms.end(),
                [id, &view](const auto& record) { return record.CanonicalID == id && record.Story == view.Level(); });
            if (room == _Ctx->EnvironmentRooms.end()) continue;
            if (room->Outside) {
                exterior = true;
                continue;
            }
            auto [entry, added] = _CutRoomMasks.try_emplace(id);
            if (added) {
                entry->second = Utils::GenerateOriginalRoomCut(*_Ctx, view.Level(), view.Rotation(),
                    WorldZoom(_CutRoomZoom), uint32_t(room - _Ctx->EnvironmentRooms.begin()));
            }
            const auto& mask = entry->second;
            if (!mask || mask->size() != combined.size()) {
                if (arch->TerrainPreviewShown) {
                    _CutRoomMasks.erase(entry);
                    _CutWaitingForTerrain = true;
                }
                complete = false;
                break;
            }
            for (size_t i = 0; i < combined.size(); ++i) if ((*mask)[i]) combined[i] = true;
        }
        if (complete) {
            _RoomCuts = std::move(combined);
            _CutLocalEnabled = exterior;
            return;
        }
    }
    std::unordered_set<uint32_t> rooms;
    for (size_t i = 1; i < _Ctx->RoomInfo.size(); ++i) {
        if (!_Ctx->RoomInfo[i].Room.IsOutside) rooms.insert(uint32_t(i));
    }
    _RoomCuts = Utils::VMArchitectureTools::GenerateRoomCut(arch, view.Level(), view.Rotation(), rooms);
}

void LotSession::UpdateCutaway() {
    auto* arch = _Ctx->Architecture();
    auto& st = _World->State;
    const bool changedStory = _CutLevel != st.Level();
    const bool changedFacing = _CutRotation != int(st.Rotation());
    const bool changedSelection = _CutUsesRoomSelection != UsesOriginalRoomSelection();
    const bool changedGeometry = _CutGeometryVersion != _Ctx->VisualGeometryVersion;
    const auto heightVersion = CurrentCutHeightVersion();
    const bool resetRooms = changedStory || changedSelection || changedGeometry;
    if (resetRooms) _CutRooms.fill(NoCutRoom);
    if (resetRooms || changedFacing || _CutHeightVersion != heightVersion) {
        _CutRoomMasks.clear();
        _CutRoomZoom = int(st.Zoom());
        _CutGeometryVersion = _Ctx->VisualGeometryVersion;
        _CutHeightVersion = heightVersion;
    }
    if (changedStory || changedFacing || _CutZoom != int(st.Zoom()) || _CutScale != SceneScale())
        _MouseCutRect = {};
    _CutLevel = st.Level();
    _CutRotation = int(st.Rotation());
    _CutZoom = int(st.Zoom());
    _CutScale = SceneScale();
    _CutCamera = st.CenterTile();
    _CutUsesRoomSelection = UsesOriginalRoomSelection();
    if (WallsMode == 1) {
        Blueprint->Cutaway.assign(size_t(arch->Width) * arch->Height, true);
        st.DynamicCutaway = false;
    } else if (WallsMode == 0) {
        // Rotation and zoom invalidate the local rectangle. At a blocked
        // edge the DVD rebuilds from the retained rooms and selected Sim.
        if (CursorCutaway && _CutPointer && !_CutBorderBlocked) {
            if (_CutUsesRoomSelection && resetRooms && _CutScenePointer) SelectCutRooms(*_CutPointer);
            if (_CutUsesRoomSelection || _CutScenePointer) _MouseCutRect = ProjectLocalCut(*_CutPointer);
        }
        RebuildRoomCuts();
        st.DynamicCutaway = true;
        ApplyMouseCut(true);
    } else {
        Blueprint->Cutaway.assign(size_t(arch->Width) * arch->Height, false);
        st.DynamicCutaway = false;
    }
    // The authored Roof control selects a separate view. Walls Up alone does
    // not enable roofs; the DVD exposes both choices independently.
    // The DVD also shows lower-story roof pieces while an upper story exists.
    // RoofComponent admits the pieces up to the currently displayed story.
    st.DrawRoofs = _RoofView;
    Blueprint->Damage.push_back(FSO::LotView::Model::BlueprintDamage(FSO::LotView::Model::BlueprintDamageType::WALL_CUT_CHANGED));
}

st::Rectangle LotSession::ProjectLocalCut(const st::Point& screen) {
    auto& state = _World->State;
    auto& projection = state.WorldSpace;
    auto sample = ScenePoint(screen.X, screen.Y);
    const auto direction = Utils::VMArchitectureTools::CutCheckDir[int(state.Rotation())];
    if (!_CutUsesRoomSelection) {
        const auto tile = projection.GetTileAtPosWithScroll(sample);
        return st::Rectangle(int(tile.X - 2.5) - 2 * direction[0],
                             int(tile.Y - 2.5) - 2 * direction[1], 5, 5);
    }
    // The DVD projects four diamond heights below the cursor, then steps
    // four tiles towards the camera. Clip the segment along that diagonal.
    const st::Point lowered{screen.X, screen.Y + int(4 * projection.TilePxHeight) * SceneScale()};
    if (const auto tile = Utils::PickOriginalWallTile(state, *Blueprint, lowered, SceneScale()))
        return CutDiagonalRectangle(*tile, direction[0], direction[1]);
    sample.Y += 4 * projection.TilePxHeight;
    const auto tile = projection.GetTileAtPosWithScroll(sample);
    return CutDiagonalRectangle({int(std::floor(tile.X)), int(std::floor(tile.Y))}, direction[0], direction[1]);
}

st::Rectangle LotSession::CutDiagonalRectangle(st::Point start, int dx, int dy) const {
    const auto* arch = _Ctx->Architecture();
    std::optional<st::Point> first;
    st::Point last;
    for (int step = 0; step <= 4; ++step) {
        const st::Point current(start.X + step * dx, start.Y + step * dy);
        if (current.X < 0 || current.Y < 0 || current.X >= arch->Width || current.Y >= arch->Height)
            continue;
        if (!first) first = current;
        last = current;
    }
    if (!first) return {};
    // Rotate the half-open camera-grid interval back to canonical cells.
    // On a reversed axis the excluded endpoint is the canonical minimum.
    const int rotation = int(_World->State.Rotation());
    const int excludeLowX = rotation == 2 || rotation == 3;
    const int excludeLowY = rotation == 1 || rotation == 2;
    return st::Rectangle(std::min(first->X, last.X) + excludeLowX,
                         std::min(first->Y, last.Y) + excludeLowY,
                         std::abs(last.X - first->X), std::abs(last.Y - first->Y));
}

void LotSession::UpdateMouseCut(bool shown, int screenX, int screenY, bool reproject, bool borderBlocked) {
    if (_World == nullptr || Blueprint == nullptr) return;
    const auto& state = _World->State;
    const auto camera = state.CenterTile();
    const bool sameProjection = _CutLevel == state.Level() && _CutRotation == int(state.Rotation()) &&
                                _CutZoom == int(state.Zoom()) && _CutScale == SceneScale() &&
                                _CutCamera.X == camera.X && _CutCamera.Y == camera.Y;
    const bool inClient = screenX >= 0 && screenY >= 0 && screenX < _DisplayWidth && screenY < _DisplayHeight;
    shown = shown && inClient;
    reproject = reproject && inClient && _CutUsesRoomSelection;
    const bool samePointer = _CutPointer && _CutPointer->X == screenX && _CutPointer->Y == screenY;
    const bool stationary = shown && _CutScenePointer && samePointer;
    _CutScenePointer = shown;
    _CutBorderBlocked = borderBlocked && inClient;
    if (inClient) _CutPointer.emplace(screenX, screenY);
    else _CutPointer.reset();
    if (WallsMode != 0) return;
    if (_CutLevel != state.Level() || _CutRotation != int(state.Rotation()) ||
        _CutUsesRoomSelection != UsesOriginalRoomSelection() ||
        _CutGeometryVersion != _Ctx->VisualGeometryVersion ||
        (_CutUsesRoomSelection && _CutHeightVersion != CurrentCutHeightVersion()) ||
        (_CutWaitingForTerrain && !_Ctx->Architecture()->TerrainPreviewShown)) {
        UpdateCutaway();
        return;
    }
    const bool projectLocal = shown || reproject;
    if (CursorCutaway && (!projectLocal || (!reproject && stationary && sameProjection))) return;
    _CutZoom = int(state.Zoom());
    _CutScale = SceneScale();
    _CutCamera = camera;
    const bool changedRooms = shown && CursorCutaway && !stationary && _CutUsesRoomSelection &&
        SelectCutRooms(*_CutPointer);
    if (changedRooms) RebuildRoomCuts();
    const auto newCut = projectLocal && CursorCutaway ? ProjectLocalCut(*_CutPointer) : st::Rectangle();
    if (!changedRooms && newCut.X == _MouseCutRect.X && newCut.Y == _MouseCutRect.Y &&
        newCut.Width == _MouseCutRect.Width && newCut.Height == _MouseCutRect.Height) return;
    _MouseCutRect = newCut;
    ApplyMouseCut(false);
}

void LotSession::ApplyMouseCut(bool force) {
    auto* arch = _Ctx->Architecture();
    if (_RoomCuts.size() != size_t(arch->Width) * arch->Height) return;
    auto finalCut = _RoomCuts;
    if (_CutUsesRoomSelection) {
        const auto addArea = [&](const st::Rectangle& area) {
            for (int y = area.Top(); y < area.Bottom(); ++y)
                for (int x = area.Left(); x < area.Right(); ++x)
                    finalCut[size_t(y) * arch->Width + x] = true;
        };
        if (_CutLocalEnabled) addArea(_MouseCutRect);
        if (_CutLiveTarget.OutdoorTile) {
            // The selected Sim's exterior look-through extends from the
            // occupied tile toward the camera, independent of the cursor.
            const auto direction = Utils::VMArchitectureTools::CutCheckDir[int(_World->State.Rotation())];
            addArea(CutDiagonalRectangle(*_CutLiveTarget.OutdoorTile, -direction[0], -direction[1]));
        }
    } else if (_CutLocalEnabled && _MouseCutRect.Width > 0) {
        Utils::VMArchitectureTools::ApplyCutRectangle(arch, _World->State.Level(), finalCut, _MouseCutRect);
    }
    if (!force && finalCut == Blueprint->Cutaway) return;
    Blueprint->Cutaway = std::move(finalCut);
    if (!force) Blueprint->Damage.emplace_back(FSO::LotView::Model::BlueprintDamageType::WALL_CUT_CHANGED);
}

static void ToChoices(const std::vector<VMPieMenuInteraction>& menu, std::vector<PieChoice>& pie) {
    pie.clear();
    for (auto& m : menu) {
        PieChoice c;
        c.Name = m.Name.empty() ? std::string("???") : m.Name;
        if (m.NameText) {
            c.Name = original::DialogTextUTF8(*m.NameText);
            c.NameUTF8 = true;
        }
        c.ID = m.ID;
        c.Param0 = m.Param0;
        pie.push_back(c);
    }
}

PickResult LotSession::PickDisplayObject(int x, int y, int radius) {
    return PickObjectAt(*_World, _World->PortableFrame() ? nullptr : &Frame, x, y, radius, SceneScale());
}
#if defined(__vita__)
int16_t LotSession::PickDisplayedHover(int x,int y,int radius) {
    if(_PortableHoverPicker) {
        if(auto result=_PortableHoverPicker(x,y,radius,SceneScale()))return *result;
    }
    return PickDisplayObject(x,y,radius).ObjectID;
}
#endif

VMEntity* LotSession::PieTargetAt(int x, int y, std::vector<PieChoice>& pie, bool& isGoto,
                                 int16_t& pickedId, const LiveTouchTarget* capture) {
    pie.clear();
    isGoto = false;
    pickedId = 0;
    auto active = SelectedSim();
    if (active == nullptr) return nullptr;
    if (capture && capture->Actor != active) return nullptr;
    pickedId = capture ? capture->ObjectID : PickDisplayObject(x, y).ObjectID;
    VMEntity* obj = nullptr;
    if (pickedId > 0) {
        obj = _VM->GetObjectById(pickedId);
        if (capture && (!obj || obj != capture->Entity || obj->Dead)) return nullptr;
        if (obj != nullptr && obj->MultitileGroup != nullptr) obj = obj->MultitileGroup->GetInteractionGroupLeader(obj);
        if (capture && (obj != capture->MenuEntity || (obj && obj->Dead))) return nullptr;
        if (obj != nullptr) {
            ToChoices(obj->GetPieMenu(_VM.get(), active, false), pie);
            if (!pie.empty() || dynamic_cast<VMAvatar*>(obj) != nullptr) return obj;
        }
    }
    // empty floor (or an object without interactions): the goto object on that tile, if walkable
    if (GotoObject == nullptr) return obj;
    LotTilePos targetPos;
    if (capture) {
        targetPos = LotTilePos::FromBigTile(capture->TileX, capture->TileY, capture->Level);
    } else {
        const auto tile = _World->State.WorldSpace.GetTileAtPosWithScroll(ScenePoint(x, y));
        targetPos = LotTilePos::FromBigTile((int16_t)std::floor(tile.X), (int16_t)std::floor(tile.Y), _World->State.Level());
    }
    if (_Ctx->IsOutOfBounds(targetPos) || _Ctx->SolidToAvatars(targetPos).Solid) targetPos = LotTilePos::OUT_OF_WORLD;
    GotoObject->SetPosition(targetPos, Direction::NORTH, _Ctx.get());
    if (GotoObject->Position() == LotTilePos::OUT_OF_WORLD) return obj;
    if (obj != nullptr && pickedId > 0) return obj; // tapped an object with no interactions: no "go here" (FreeSims: error tooltip)
    ToChoices(GotoObject->GetPieMenu(_VM.get(), active, false), pie);
    isGoto = true;
    return GotoObject;
}

bool LotSession::PushInteraction(VMEntity* target, bool isGoto, const PieChoice& choice) {
    auto caller = SelectedSim();
    if (caller == nullptr || target == nullptr || caller->Thread == nullptr) return false;
    // The TS1 enqueue operation may discard a lower-priority suffix even
    // when its ring is full. Let that operation decide whether input fits.
    if (!_VM->TS1 && caller->Thread->Queue.size() >= size_t(Engine::VMThread::MAX_USER_ACTIONS)) return false;
    if (isGoto) {
        // VMNetGotoCmd: a fresh goto object at the tile, the interaction is pushed on it
        auto pos = target->Position();
        auto group = _Ctx->CreateObjectInstance(GOTO_GUID, pos, Direction::NORTH, false, false);
        VMEntity* callee = (group == nullptr || group->Objects.empty()) ? nullptr : group->Objects[0];
        if (callee == nullptr || callee->Position() == LotTilePos::OUT_OF_WORLD) return false;
        auto before = caller->Thread->Queue;
        callee->PushUserInteraction(choice.ID, caller, _Ctx.get());
        bool added = false;
        for (auto& q : caller->Thread->Queue) if (std::find(before.begin(), before.end(), q) == before.end()) {
            q->UserQueued = true; // FIX(sims)
            added = true;
        }
        if (added) MarkLotEdited();
        return added;
    }
    // VMNetInteractionCmd
    std::vector<int16_t> args = { choice.Param0, 0, 0, 0 };
    auto action = target->GetAction(choice.ID, caller, _Ctx.get(), &args);
    if (!action) return false;
    // The DVD queues the selected text, including the script's product name and price.
    if (_VM->TS1 && !choice.Name.empty() && choice.Name != "???") action->Name = choice.Name;
    if (!caller->Thread->EnqueueAction(action)) return false;
    MarkLotEdited();
    if (_VM->TS1 && (action->Flags & FSO::Files::Formats::IFF::Chunks::TTABFlags::RunImmediately) > 0) return true;
    const auto& queue = caller->Thread->Queue;
    if (std::find(queue.begin(), queue.end(), action) == queue.end()) return false;
    action->UserQueued = true;
    return true;
}

void LotSession::CancelAction(uint16_t uid) {
    auto caller = SelectedSim();
    if (caller == nullptr || caller->Thread == nullptr) return;
    const auto& queue = caller->Thread->Queue;
    if (std::any_of(queue.begin(), queue.end(), [uid](const auto& action) { return action->UID == uid; }))
        MarkLotEdited();
    caller->Thread->CancelAction(uid); // VMNetInteractionCancelCmd
}

bool LotSession::EntityScreenPos(VMEntity* e, float& sx, float& sy, float heightTiles) {
    if (e == nullptr || e->WorldUI == nullptr) return false;
    auto p = e->WorldUI->DrawPosition();
    if (p.X < -2043 && p.Y < -2043) return false;
    st::Vector3 tile(p.X, p.Y, p.Z + heightTiles);
    if (dynamic_cast<VMGameObject*>(e) != nullptr) tile = st::Vector3(p.X + 0.5f, p.Y + 0.5f, p.Z + heightTiles);
    auto s = TileToScreen(*_World, tile);
    sx = s.X; sy = s.Y;
    return true;
}

}
