/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — see UIObjectHolder.h (FreeSims UI/Panels/UIObjectHolder.cs + NetPlay VMNet{Buy,Move,Delete}ObjectCmd)
#include "app/buy/UIObjectHolder.h"
#include "app/buy/UIObjectHierarchy.h"
#include "app/LotSession.h"
#include "app/WorldPicking.h"
#include "app/buy/UICatalog.h"
#include "app/UISounds.h"
#include "app/ui/CheatState.h"
#include "simantics/VM.h"
#include "simantics/VMArchitecture.h"
#include "simantics/VMContext.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/model/VMStackObjectVariable.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "content/ContentManager.h"
#include "world/World.h"
#include "world/components/ObjectComponent.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace simapp {

using namespace FSO::SimAntics;
using FSO::SimAntics::Model::VMPlacementError;
using FSO::SimAntics::Model::VMStackObjectVariable;
using FSO::LotView::Model::LotTilePos;
using FSO::LotView::Model::Direction;

static const uint32_t TILE_CURSOR_GUID = 0x00000437;

namespace {
int ClassicBuildType(const VM& vm, const VMEntity& base) {
    const auto* definition = base.MasterDefinition ? base.MasterDefinition : base.Object->OBJ;
    return vm.TS1 ? definition->BuildModeType : 0;
}

bool IsClassicStaircase(const VM& vm, const VMEntity& base) {
    return ClassicBuildType(vm, base) == 3;
}

std::optional<std::vector<int16_t>> CaptureBuildPendingRemovals(const VM& vm) {
    try {
        return vm.GetTS1PendingRemovalIDs();
    } catch (const std::runtime_error&) {
        return std::nullopt;
    }
}

int EffectiveSaleValue(Entities::VMMultitileGroup& group) {
    const int value = std::max(0, int(group.BaseObject()->GetValue(VMStackObjectVariable::CurrentValue)));
    const bool broken = std::any_of(group.Objects.begin(), group.Objects.end(), [](auto* part) {
        return part->GetValue(VMStackObjectVariable::RepairState) != 0;
    });
    return broken ? value / 2 : value;
}

// A reversible edit keeps the same object and its authored state outside the
// lot until the editing history is discarded.
class RetainedBuildObject {
    struct Part {
        VMEntity* Entity;
        int16_t Id;
        LotTilePos Position;
        Direction Facing;
        VMEntity* Support;
        int16_t SupportId;
        uint32_t Scheduler;
    };

    VM& _Vm;
    Entities::VMMultitileGroup* _Group;
    std::vector<Part> _Parts;
    bool _Removed = false;

    bool SameIdentity(const Part& part) const {
        // The VM retains removed entity storage for the lifetime of the lot.
        // An ObjectID reused by another object can never reuse this address.
        return _Vm.GetObjectById(part.Id) == part.Entity && !part.Entity->Dead;
    }

    bool Matches(bool removed) const {
        if (_Parts.empty()) return false;
        for (size_t index = 0; index < _Parts.size(); ++index) {
            const auto& part = _Parts[index];
            auto* entity = part.Entity;
            if (!SameIdentity(part) || entity->MultitileGroup != _Group ||
                entity->TS1BuildSalePending() != removed ||
                _Group->Objects.size() != _Parts.size() || _Group->Objects[index] != entity ||
                entity->Position() != (removed ? LotTilePos::OUT_OF_WORLD : part.Position) ||
                (!removed && entity->Direction() != part.Facing) ||
                entity->Container != (removed ? nullptr : part.Support)) return false;
        }
        return true;
    }

public:
    RetainedBuildObject(VM& vm, Entities::VMMultitileGroup& group) : _Vm(vm), _Group(&group) {}

    void Finalize() {
        if (!_Removed) return;
        const bool intact = Matches(true);
        for (const auto& part : _Parts) {
            if (!SameIdentity(part)) continue;
            part.Entity->SetTS1BuildSalePending(false);
            part.Entity->TS1SchedulerState = part.Scheduler;
        }
        try {
            if (intact) {
                Base()->Delete(true, _Vm.Context);
            } else {
                // A script can have removed one part already. Finalize only the
                // remaining sold instances, never a replacement or its group.
                for (const auto& part : _Parts)
                    if (SameIdentity(part)) part.Entity->Delete(false, _Vm.Context);
            }
        } catch (...) {
            for (const auto& part : _Parts) {
                if (!SameIdentity(part)) continue;
                part.Entity->SetTS1BuildSalePending(true);
                part.Entity->TS1SchedulerState &= ~0x00010000u;
            }
            throw;
        }
        _Removed = false;
    }

    bool Capture() {
        for (auto* part : _Group->Objects) {
            if (part->Position() == LotTilePos::OUT_OF_WORLD || part->Dead || part->GhostImage) return false;
            auto* support = part->Container;
            // Only the ordinary placeable support slot is represented by
            // PositionValid. Leave unsupported placements on the normal path.
            if (support && (part->ContainerSlot != 0 || _Group->Objects.size() != 1 ||
                            support->Position() != part->Position())) return false;
            const auto slots = _Vm.Context->TS1SourceVectorExtent(part);
            for (size_t slot = 1; slot < slots; ++slot)
                if (_Vm.Context->TS1SourceSlot(part, int(slot))) return false;
            _Parts.push_back({part, part->ObjectID, part->Position(), part->Direction(),
                support, int16_t(support ? support->ObjectID : 0), 0});
        }
        return !_Parts.empty();
    }

    VMEntity* Base() const { return _Group->BaseObject(); }
    std::optional<int> Value() const {
        if (!Matches(_Removed)) return {};
        return EffectiveSaleValue(*_Group);
    }

    bool Move(bool remove, bool replayPlacement = false) {
        if (_Removed == remove || !Matches(_Removed)) return false;
        std::vector<Entities::VMMultitileGroup::BuildPlacement> placements;
        if (remove) {
            for (auto& part : _Parts) part.Scheduler = part.Entity->TS1SchedulerState;
        } else {
            placements.reserve(_Parts.size());
            for (const auto& part : _Parts) {
                if (part.Support && (_Vm.GetObjectById(part.SupportId) != part.Support || part.Support->Dead ||
                    part.Support->Position() != part.Position)) return false;
                placements.push_back({part.Position, part.Facing, part.Support});
            }
            for (const auto& part : _Parts) part.Entity->SetTS1BuildSalePending(false);
        }
        bool committed = false;
        const auto settle = [&committed] { committed = true; };
        try {
            if (remove) {
                _Group->ChangePositionForUser(LotTilePos::OUT_OF_WORLD, Base()->Direction(), _Vm.Context, settle);
            } else {
                _Group->RestoreBuildPlacement(placements, _Vm.Context, settle, replayPlacement);
            }
        } catch (const std::exception& ex) {
            // The ordinary placement code calls authored notifications
            // after committing every part. Settle the sale according to
            // what committed, even if a notification subsequently fails.
            std::fprintf(stderr, "build sale placement: %s\n", ex.what());
        }
        if (committed) _Removed = remove;
        for (const auto& part : _Parts) {
            if (!SameIdentity(part)) continue;
            part.Entity->SetTS1BuildSalePending(_Removed);
            part.Entity->TS1SchedulerState = _Removed ? part.Scheduler & ~0x00010000u : part.Scheduler;
        }
        return committed;
    }
};
}

UIObjectHolder::UIObjectHolder(LotSession* session) : Session(session) {}

UIObjectHolder::~UIObjectHolder() { ClearSelected(); }

void UIObjectHolder::SetSelected(Entities::VMMultitileGroup* Group, int price, uint32_t guid) {
    if (Holding != nullptr) ClearSelected();
    auto vm = Session->VM();
    Holding.reset(new UIObjectSelection());
    Holding->Group = Group;
    Holding->PreviousTile = Holding->Group->BaseObject()->Position();
    Holding->Dir = Group->Objects[0]->Direction();
    Holding->GUID = guid;
    for (size_t i = 0; i < Group->Objects.size(); i++) {
        auto target = Group->Objects[i];
        target->SetRoom(65534);
        if (auto go = dynamic_cast<VMGameObject*>(target)) {
            if (auto oc = dynamic_cast<FSO::LotView::Components::ObjectComponent*>(go->WorldUI.get())) oc->ForceDynamic = true;
        }
        auto cursorGroup = vm->Context->CreateObjectInstance(TILE_CURSOR_GUID, LotTilePos(target->Position()), Direction::NORTH, true, true);
        if (cursorGroup == nullptr || cursorGroup->Objects.empty()) continue;
        auto ct = cursorGroup->Objects[0];
        ct->SetPosition(LotTilePos(0, 0, 1), Direction::NORTH, vm->Context);
        if (auto oc = dynamic_cast<FSO::LotView::Components::ObjectComponent*>(ct->WorldUI.get())) oc->ForceDynamic = true;
        Holding->CursorTiles.push_back(ct);
    }
    Holding->TilePosOffset = st::Vector2(0, 0);
    // C#: WorldCatalog.GetItemByGUID(guid).Price; TS1: the OBJD catalogue price
    Holding->Price = price;
}

void UIObjectHolder::SetCatalogPreviewOverPanel(bool overPanel) {
    if (!Holding || !Holding->Group || Holding->IsBought()) return;
    const auto hide = [overPanel](VMEntity* part) {
        if (auto* component = dynamic_cast<FSO::LotView::Components::ObjectComponent*>(part->WorldUI.get()))
            component->SetPlacementPreviewHidden(overPanel);
    };
    for (auto* part : Holding->Group->Objects) hide(part);
    for (auto* cursor : Holding->CursorTiles) hide(cursor);
}

void UIObjectHolder::MoveSelected(st::Vector2 pos, int8_t level) {
    Holding->TilePos = pos;
    Holding->Level = level;
    const auto baseLevel = std::max(1, Session->World()->State.Level() - Holding->GrabbedAboveBase);
    PlaceSelectedPreview(LotTilePos::FromBigTile(int16_t(std::floor(pos.X)), int16_t(std::floor(pos.Y)),
        int8_t(baseLevel)), true);
}

void UIObjectHolder::PlaceSelectedPreview(const LotTilePos& target, bool tryOtherFacings) {
    auto vm = Session->VM();
    const auto pos = Holding->TilePos;

    //first, eject the object from any slots
    for (auto obj : Holding->Group->Objects) {
        if (!vm->TS1 && obj->Container != nullptr) obj->Container->ClearSlot(obj->ContainerSlot);
    }

    //rotate through to try all configurations
    auto dir = Holding->Dir;
    VMPlacementError status = VMPlacementError::Success;
    for (int i = 0; i < 4; i++) {
        auto res = Holding->Group->ChangePosition(target, dir, vm->Context);
        status = res.Status;
        if (getenv("ST_DEBUG_PLACE")) printf("[holder] place at (%.1f,%.1f) -> %d obstacle %s\n", pos.X, pos.Y, (int)status, res.Object ? res.Object->ToString().c_str() : "-");
        if (getenv("ST_DEBUG_PLACE") && res.Object && res.Object->Footprint) { auto f = res.Object->Footprint.get(); auto p2 = res.Object->Position(); printf("   obstacle fp %d,%d-%d,%d pos %d,%d L%d\n", f->x1, f->y1, f->x2, f->y2, p2.x, p2.y, (int)p2.Level); auto g = Holding->Group->Objects[0]->GetObstacle(target, dir); if (g) printf("   mine %d,%d-%d,%d\n", g->x1, g->y1, g->x2, g->y2); }
        if (status != VMPlacementError::MustBeAgainstWall || !tryOtherFacings) break;
        dir = (Direction)(((((int)dir) << 6) & 255) | (((int)dir) >> 2));
    }
    if (Holding->Dir != dir) Holding->Dir = dir;
    // TS1(sims): FreeSO VMPlaceRequestFlags.UserBuildableLimit — nothing bought or moved onto the street /
    // outside the lot's buildable area (house ARRY 8 flag 32)
    if (status == VMPlacementError::Success) {
        for (auto obj : Holding->Group->Objects) {
            if (vm->Context->IsUserOutOfBounds(obj->Position())) { status = VMPlacementError::LocationOutOfBounds; break; }
        }
    }

    if (status != VMPlacementError::Success) {
        Holding->Group->ChangePosition(LotTilePos::OUT_OF_WORLD, Holding->Dir, vm->Context);
        Holding->Group->SetVisualPosition(st::Vector3(std::floor(pos.X), std::floor(pos.Y),
            (((Holding->Group->Objects[0]->GetValue(VMStackObjectVariable::AllowedHeightFlags) & 1) == 1) ? 0 : 4.0f / 5.0f) + (target.Level - 1) * 2.95f),
            //^ if we can't be placed on the floor, default to table height.
            Holding->Dir, vm->Context);
    }

    const bool stair = IsClassicStaircase(*vm, *Holding->Group->BaseObject());
    for (size_t i = 0; i < Holding->Group->Objects.size() && i < Holding->CursorTiles.size(); i++) {
        auto* part = Holding->Group->Objects[i];
        auto tpos = part->VisualPosition();
        const int floorOffset = stair ? part->Object->OBJ->LevelOffset : 0;
        tpos.Z = (target.Level - 1 + floorOffset) * 2.95f;
        if (Holding->CursorTiles[i]->MultitileGroup != nullptr)
            Holding->CursorTiles[i]->MultitileGroup->SetVisualPosition(tpos, Holding->Dir, vm->Context);
    }
    if (_Hierarchy) {
        if (!_Hierarchy->SourcesCurrent(vm)) status = VMPlacementError::CantBePickedup;
        _Hierarchy->UpdatePreviews(Holding->Group, vm->Context);
    }
    if (!Holding->IsBought() && status == VMPlacementError::Success && !Session->CanAfford(Holding->Price))
        status = VMPlacementError::InsufficientFunds;
    Holding->CanPlace = status;
    if (!Holding->IsSim) {
        const bool rejected = status != VMPlacementError::Success;
        for (auto* part : Holding->Group->Objects)
            if (auto* component = dynamic_cast<FSO::LotView::Components::ObjectComponent*>(part->WorldUI.get()))
                component->SetPlacementRejected(rejected);
        if (_Hierarchy) _Hierarchy->SetPlacementRejected(rejected);
    }
}

void UIObjectHolder::ClearSelected() {
    //TODO: selected items are only spooky ghosts of the items themselves.
    if (Holding != nullptr && Session != nullptr && Session->VM() != nullptr) {
        if (PlacedDragOrigin && _Hierarchy && _Hierarchy->SourcesCurrent(Session->VM())) {
            const auto* base = _Hierarchy->Root()->BaseObject();
            const auto anchor = base->Position();
            if (base->Direction() != *PlacedDragOrigin)
                MoveObject(Holding->MoveTarget, anchor.x, anchor.y, anchor.Level, *PlacedDragOrigin, false);
        }
        auto ctx = Session->VM()->Context;
        if (_Hierarchy) { _Hierarchy->RestoreVisibility(Session->VM()); _Hierarchy->ClearPreviews(ctx); }
        Holding->Group->Delete(ctx);
        for (auto ct : Holding->CursorTiles) {
            ct->Delete(true, ctx);
            if (auto oc = dynamic_cast<FSO::LotView::Components::ObjectComponent*>(ct->WorldUI.get())) oc->ForceDynamic = false;
        }
    }
    PlacedDragOrigin.reset();
    _Hierarchy.reset();
    CancelPointerGesture();
    Holding.reset();
}

void UIObjectHolder::Rotate(int dir) {
    if (Holding == nullptr) return;
    int d = (int)Holding->Dir;
    // Direction bits N=1 E=4 S=16 W=64: a quarter turn is a 2 bit rotation of the byte
    if (dir > 0) d = ((d << 2) & 255) | (d >> 6);
    else d = ((d << 6) & 255) | (d >> 2);
    Holding->Dir = (Direction)d;
    DirChanged = true;
    PlayUISound(UISounds::ObjectRotate); // FIX(sims) SND: C# Update's drag rotation
    MoveSelected(Holding->TilePos, Holding->Level);
}

void UIObjectHolder::CancelPointerGesture() {
    MouseIsDown=MouseWasDown=MouseClicked=false;
    LastPlacedDragDirection.reset();
    if(Holding)Holding->Clicked=false;
}

void UIObjectHolder::MouseDown(int x, int y) {
    MouseIsDown = true;
    MouseDownX = x;
    MouseDownY = y;
    if (Holding != nullptr) {
        Rotation = Holding->Dir;
        DirChanged = false;
    }
}

void UIObjectHolder::MouseUp(int x, int y) {
    MouseIsDown = false;
    if (Holding != nullptr && Holding->Clicked) PutDown(false); // C#: no sound when it can't go there (Update played it)
    ShowTooltip = false;
}

bool UIObjectHolder::PutDown(bool errorSound) {
    if (Holding == nullptr) return false;
    if (Holding->CanPlace != VMPlacementError::Success) {
        LastError = Holding->CanPlace;
        if (errorSound) PlayUISound(UISounds::Error); // FIX(sims) SND: the touch "place" (C# ShowErrorAtMouse)
        return false;
    }
    auto putDown = *Holding; // copy for the callback
    // FIX(sims) SND: C# MouseUp: HITVM.PlaySoundEvent(IsBought ? ObjectMovePlace : ObjectPlace) — a purchase is the
    // cash register (ui_object_place.xa, the same sample as ui_buy_place), a move the put-down thud
    bool ok;
    if (Holding->IsBought()) {
        auto pos = Holding->Group->BaseObject()->Position();
        ok = MoveObject(Holding->MoveTarget, pos.x, pos.y, pos.Level, Holding->Dir);
    } else {
        ok = BuyHolding();
    }
    PlayUISound(!ok ? UISounds::Error : (putDown.IsBought() ? UISounds::ObjectMovePlace : UISounds::ObjectPlace)); // ADDED(sims): Error when the command failed
    putDown.Group = nullptr;
    putDown.CursorTiles.clear();
    ClearSelected();
    if (ok && OnPutDown) OnPutDown(putDown); // only confirmed placement can produce another item.
    return ok;
}

bool UIObjectHolder::BuyHolding() {
    auto pos = Holding->Group->BaseObject()->Position();
    auto base = Holding->Group->BaseObject();
    uint32_t GUID = Holding->GUID;
    if (GUID == 0) GUID = (Holding->Group->MultiTile && base->MasterDefinition) ? base->MasterDefinition->GUID : base->Object->OBJ->GUID;
    return BuyObject(GUID, pos.x, pos.y, pos.Level, Holding->Dir, Holding->Price);
}

void UIObjectHolder::SellBack() {
    if (Holding == nullptr) return;
    if (Holding->IsBought()) {
        if (!Holding->CanDelete) { LastError = VMPlacementError::CannotDeleteObject; ShowTooltip = true; PlayUISound(UISounds::Error); return; } // FIX(sims) SND
        if (_Hierarchy && !_Hierarchy->SourcesCurrent(Session->VM())) { ClearSelected(); return; }
        if (!DeleteObject(Holding->MoveTarget, true)) return;
        PlayUISound(UISounds::MoneyBack); // FIX(sims) SND: C# SellBack
    }
    auto sel = *Holding;
    sel.Group = nullptr; sel.CursorTiles.clear();
    ClearSelected();
    if (OnDelete) OnDelete(sel);
}

bool UIObjectHolder::IsRotationDrag(int dx, int dy) {
    constexpr double threshold = 24;
    return double(dx) * dx + double(dy) * dy > threshold * threshold;
}

Direction UIObjectHolder::RotationDragFacing(int dx, int dy) const {
    const int quadrant = dx > 0 ? (dy > 0 ? 1 : 0) : (dy > 0 ? 2 : 3);
    const int rotation = int(Session->World()->State.Rotation());
    return Direction(1 << (((quadrant + 4 - rotation) % 4) * 2));
}

void UIObjectHolder::RotatePlacedDuringDrag(int dx, int dy, bool previewUntilRelease) {
    ShowTooltip = false;
    if (!Holding || !_Hierarchy) return;
    if (!IsRotationDrag(dx, dy)) return;
    const auto direction = RotationDragFacing(dx, dy);
    if (LastPlacedDragDirection == direction) return;
    LastPlacedDragDirection = direction;

    auto vm = Session->VM();
    if (!_Hierarchy->SourcesCurrent(vm)) { ClearSelected(); return; }
    auto* base = _Hierarchy->Root()->BaseObject();
    const auto previous = previewUntilRelease ? Holding->Dir : base->Direction();
    if (!previewUntilRelease && !PlacedDragOrigin) PlacedDragOrigin = previous;
    if (direction == previous) return;
    const auto anchor = base->Position();
    Holding->Dir = direction;
    PlaceSelectedPreview(anchor, false);
    LastError = Holding->CanPlace;
    if (LastError == VMPlacementError::Success &&
        (previewUntilRelease || MoveObject(Holding->MoveTarget, anchor.x, anchor.y, anchor.Level, direction, false))) {
        PlayUISound(UISounds::ObjectRotate);
        if (!previewUntilRelease && !_Hierarchy->RebaseCommitted(vm)) ClearSelected();
        return;
    }
    // Keep the last legal orientation while the player continues dragging.
    Holding->Dir = previous;
    PlaceSelectedPreview(anchor, false);
    ShowTooltip = true;
    PlayUISound(UISounds::Error);
}

void UIObjectHolder::CommitPlacedDragRotation(bool previewUntilRelease) {
    if (!Holding || !_Hierarchy) return;
    auto* vm = Session->VM();
    if (previewUntilRelease) {
        // Build-mode drag is a single edit. Only the preview turned while
        // pressed, so ordinary placement can capture the untouched source.
        if (_Hierarchy->SourcesCurrent(vm) && Holding->CanPlace == VMPlacementError::Success &&
            Holding->Dir != _Hierarchy->Root()->BaseObject()->Direction())
            PutDown();
        else ClearSelected();
        return;
    }
    if (PlacedDragOrigin && _Hierarchy->SourcesCurrent(vm)) {
        auto* group = _Hierarchy->Root();
        const bool changed = group->BaseObject()->Direction() != *PlacedDragOrigin;
        PlacedDragOrigin.reset();
        if (changed) FinalizeObjectMove(group, true, {});
    }
    ClearSelected();
}

void UIObjectHolder::Update(int mouseX, int mouseY, bool mouseIsDown) {
    auto World = Session->World();
    MouseIsDown = mouseIsDown;
    MouseClicked = (MouseIsDown && (!MouseWasDown));
    if (Holding != nullptr) {
        if (MouseClicked) Holding->Clicked = true;
        if (MouseIsDown && Holding->Clicked) {
            bool updatePos = MouseClicked;
            int xDiff = mouseX - MouseDownX;
            int yDiff = mouseY - MouseDownY;
            // ADDED(sims): 24 px instead of 64 (400x240 screen)
            if (IsRotationDrag(xDiff, yDiff)) {
                const auto newDir = RotationDragFacing(xDiff, yDiff);
                if (newDir != Holding->Dir || MouseClicked) {
                    updatePos = true;
                    PlayUISound(UISounds::ObjectRotate); // FIX(sims) SND
                    Holding->Dir = newDir;
                    DirChanged = true;
                }
            }
            if (updatePos) {
                MoveSelected(Holding->TilePos, Holding->Level);
                ShowTooltip = Holding->CanPlace != VMPlacementError::Success;
                LastError = Holding->CanPlace;
                if (ShowTooltip) PlayUISound(UISounds::Error); // FIX(sims) SND: C# Update
            }
        } else {
            auto tilePos = World->State.WorldSpace.GetTileAtPosWithScroll(Session->ScenePoint(mouseX, mouseY));
            tilePos = st::Vector2(tilePos.X + Holding->TilePosOffset.X, tilePos.Y + Holding->TilePosOffset.Y);
            MoveSelected(tilePos, 1);
            LastError = Holding->CanPlace;
        }
    }
    MouseWasDown = MouseIsDown;
}

bool UIObjectHolder::PickUpAt(int x, int y) {
    //not holding an object, but one can be selected
    auto vm = Session->VM();
    auto World = Session->World();
    auto hit = Session->PickDisplayObject(x, y);
    int16_t newHover = hit.ObjectID;
    auto ent = newHover != 0 ? vm->GetObjectById(newHover) : nullptr;
    bool cheat = CheatState::Get().MoveObjects; // TS1(sims): move_objects on: Sims and every object
    auto av = dynamic_cast<VMAvatar*>(ent);
    if (av != nullptr && cheat) return PickUpSim(av, x, y);
    if (ent == nullptr || dynamic_cast<VMGameObject*>(ent) == nullptr || ent->MultitileGroup == nullptr) return false;
    auto objGroup = ent->MultitileGroup;
    auto base = objGroup->BaseObject();
    auto hierarchy = std::make_unique<UIObjectHierarchy>();
    if (!hierarchy->Capture(objGroup, vm)) { LastError = VMPlacementError::CantBePickedup; ShowTooltip = true; return false; }
    const auto objBasePos = base->Position();
    const auto viewedLevel = World->State.Level();
    // The visible rail can be drawn by a lower part of the staircase.
    const bool fromLanding = viewedLevel > objBasePos.Level && IsClassicStaircase(*vm, *base) &&
        std::any_of(objGroup->Objects.begin(), objGroup->Objects.end(), [&](const auto* part) {
            return part->Position().Level == viewedLevel && part->Object->OBJ->LevelOffset > 0;
        });
    if (objBasePos.Level != viewedLevel && !fromLanding) {
        LastError = VMPlacementError::CantEffectFirstLevelFromSecondLevel;
        ShowTooltip = true;
        PlayUISound(UISounds::Error); // FIX(sims) SND: C# Update
        return false;
    }
    // TS1(sims): C# UIObjectHolder: success = BaseObject.IsUserMovable(context, false) (the mailbox, the outside
    // trash can, objects in use stay put); the move_objects cheat skips the check (GameFacade.EnableMod in C#)
    if (!cheat) {
        auto movable = objGroup->BaseObject()->IsUserMovable(vm->Context, false);
        if (movable != VMPlacementError::Success) { LastError = movable; ShowTooltip = true; PlayUISound(UISounds::Error); return false; } // FIX(sims) SND
    }
    auto ghostGroup = hierarchy->CreateRootPreview(vm->Context);
    if (ghostGroup == nullptr) return false;
    uint32_t guid = (objGroup->MultiTile && base->MasterDefinition) ? base->MasterDefinition->GUID : base->Object->OBJ->GUID;
    SetSelected(ghostGroup, 0, guid);
    Holding->GrabbedAboveBase = viewedLevel - objBasePos.Level;
    if (!hierarchy->CreatePreviews(ghostGroup, vm->Context)) { ClearSelected(); return false; }
    _Hierarchy = std::move(hierarchy);
    _Hierarchy->HideSources(vm);
    // C#: Validator.GetDeleteMode != Disallowed && IsUserMovable(context, true) == Success
    auto canDelete = objGroup->BaseObject()->IsUserMovable(vm->Context, true) == VMPlacementError::Success;
    Holding->CanDelete = canDelete || cheat; // TS1(sims): move_objects deletes anything
    Holding->Forced = cheat;
    Holding->MoveTarget = newHover;
    auto tile = World->State.WorldSpace.GetTileAtPosWithScroll(Session->ScenePoint(x, y));
    Holding->TilePosOffset = st::Vector2(objBasePos.x / 16.0f - tile.X, objBasePos.y / 16.0f - tile.Y);
    Holding->TilePos = st::Vector2(objBasePos.x / 16.0f, objBasePos.y / 16.0f);
    if (OnPickup) OnPickup(*Holding);
    return true;
}

// TS1(sims): move_objects on: a Sim is picked up like an object. The hand holds its tile cursor; putting it down
// moves the Sim there and resets it (its queue is dropped, as in the original); "Sell" deletes the Sim from the lot
// (the family keeps it: it comes back when the lot is loaded again, the original's well-known trick).
bool UIObjectHolder::PickUpSim(VMAvatar* av, int x, int y) {
    auto vm = Session->VM();
    auto World = Session->World();
    auto pos = av->Position();
    if (pos == LotTilePos::OUT_OF_WORLD) return false;
    if (pos.Level != World->State.Level()) {
        LastError = VMPlacementError::CantEffectFirstLevelFromSecondLevel;
        ShowTooltip = true;
        PlayUISound(UISounds::Error); // FIX(sims) SND
        return false;
    }
    auto ghost = vm->Context->CreateObjectInstance(TILE_CURSOR_GUID, LotTilePos::OUT_OF_WORLD, Direction::NORTH, true, true);
    if (ghost == nullptr || ghost->Objects.empty()) return false;
    SetSelected(ghost, 0, 0);
    Holding->Dir = av->Direction();
    Holding->CanDelete = true;
    Holding->Forced = true;
    Holding->IsSim = true;
    Holding->MoveTarget = av->ObjectID;
    auto tile = World->State.WorldSpace.GetTileAtPosWithScroll(Session->ScenePoint(x, y));
    Holding->TilePosOffset = st::Vector2(pos.TileX() - tile.X + 0.5f, pos.TileY() - tile.Y + 0.5f);
    Holding->TilePos = st::Vector2(pos.TileX() + 0.5f, pos.TileY() + 0.5f);
    if (OnPickup) OnPickup(*Holding);
    return true;
}

int UIObjectHolder::SaleValue(VMEntity* obj) {
    if (dynamic_cast<VMAvatar*>(obj) != nullptr) return 0; // TS1(sims): move_objects deleting a Sim
    if (obj == nullptr || obj->MultitileGroup == nullptr) return 0;
    auto group = obj->MultitileGroup;
    auto base = group->BaseObject();
    if (!base) return 0;
    const int current = base->GetValue(VMStackObjectVariable::CurrentValue);
    const auto* def = base->MasterDefinition ? base->MasterDefinition : (base->Object ? base->Object->OBJ : nullptr);
    if (Session->VM()->TS1) {
        const int value = EffectiveSaleValue(*group);
        // The DVD pays the effective value for furniture and 80% for
        // architectural items, even when they were just placed.
        const bool furniture = def && def->FunctionFlags &&
            (def->BuildModeType == 0 || def->BuildModeType == 0xffff);
        return furniture ? value : (4 * value + 2) / 5;
    }
    int price = (def != nullptr) ? def->Price : 0;
    // TS1(sims): full refund for what was bought in this session
    if (BoughtThisSession.count(base->ObjectID)) return price;
    // TS1(sims): the object's current value (object data 41: bought price after depreciation, saved with the lot)
    if (current > 0) return current;
    if (group->Price > 0) return group->Price;
    // objects that came with the lot: catalogue price after the initial depreciation (VMNetBuyObjectCmd rule)
    if (def != nullptr && price > def->DepreciationLimit) {
        price -= def->InitialDepreciation;
        if (price < def->DepreciationLimit) price = def->DepreciationLimit;
    }
    return std::max(0, price);
}

// ---------------------------------------------------------------- VMNet*Cmd.Execute (local)

bool UIObjectHolder::BuyObject(uint32_t GUID, int16_t x, int16_t y, int8_t level, Direction dir, int price) {
    auto vm = Session->VM();
    if (!Session->CanAfford(price)) return false;
    const auto type = ClassicBuildType(*vm, *Holding->Group->BaseObject());
#if defined(__3DS__) || defined(__vita__) || defined(__SWITCH__) || defined(__ANDROID__)
    constexpr bool plant = false, fireplace = false;
#else
    const bool plant = type == 4;
    const bool fireplace = type == 5;
#endif
    const bool verifyUnchangedArchitecture = plant || fireplace;
    const bool retainPlacement = type == 1 || type == 2 || verifyUnchangedArchitecture;
    const bool staircase = type == 3;
    const auto history = (retainPlacement || staircase) ? Session->BeginBuildObjectEdit() : LotSession::BuildObjectHistory::Unavailable;
    if (history == LotSession::BuildObjectHistory::Blocked) return false;
    const bool recordPlacement = retainPlacement && history == LotSession::BuildObjectHistory::Ready;
    const auto oldFloor = staircase ? Session->CaptureStairFloor() : std::vector<LotSession::StairFloorCell>{};
    const auto beforeBudget = recordPlacement ? Session->Budget() : 0;
    const auto beforeSpent = Session->ArchitectureSpent;
    const auto objects = recordPlacement ? vm->Entities : std::vector<VMEntity*>{};
    const auto pending = recordPlacement ? CaptureBuildPendingRemovals(*vm) : std::nullopt;
    const auto beforeRevision = recordPlacement && verifyUnchangedArchitecture ? vm->Context->Architecture()->CommittedRevision() : 0;
    // TryPlace
    auto group = vm->Context->CreateObjectInstance(GUID, LotTilePos(x, y, level), dir, false, true);
    if (group == nullptr) return false;
    const auto placementRevision = recordPlacement ? vm->Context->Architecture()->CommittedRevision() : 0;
    group->ExecuteEntryPoint(11, vm->Context); //User Placement
    if (group->Objects.empty()) return false;
    if (group->BaseObject()->Position() == LotTilePos::OUT_OF_WORLD) {
        group->Delete(vm->Context);
        return false;
    }
    auto* base = group->BaseObject();
    int currentValue = base->GetValue(VMStackObjectVariable::CurrentValue);
    if (!vm->TS1) {
        currentValue = price;
        const auto* def = base->MasterDefinition ? base->MasterDefinition : base->Object->OBJ;
        if (currentValue > def->DepreciationLimit)
            currentValue = std::max<int>(def->DepreciationLimit, currentValue - def->InitialDepreciation);
        base->SetValue(VMStackObjectVariable::CurrentValue, (int16_t)std::min(32767, currentValue));
    }
    group->Price = currentValue;
    // TS1(sims): pay from the family budget
    Session->ObjectsSpent += currentValue; // TS1(sims): SIMI ObjectsValue
    const auto id = base->ObjectID;
    BoughtThisSession.insert(id);
    int delta = -price;
    std::function<bool(bool)> replay;
    std::function<void()> finalize;
    // Replaying a placement must only remove objects created by this purchase.
    // Custom objects can combine with neighbors or edit the lot in their scripts.
    const bool standalonePlacement = pending && CaptureBuildPendingRemovals(*vm) == pending &&
        Session->Budget() == beforeBudget && Session->ArchitectureSpent == beforeSpent &&
        (!verifyUnchangedArchitecture || beforeRevision == placementRevision) &&
        vm->Context->Architecture()->CommittedRevision() == placementRevision &&
        vm->Entities.size() == objects.size() + group->Objects.size() &&
        std::all_of(objects.begin(), objects.end(), [&](const auto* object) {
            return !object->Dead && vm->GetObjectById(object->ObjectID) == object;
        }) &&
        std::all_of(group->Objects.begin(), group->Objects.end(), [&](const auto* part) {
            return part->MultitileGroup == group && vm->GetObjectById(part->ObjectID) == part &&
                std::find(objects.begin(), objects.end(), part) == objects.end();
        });
    if (standalonePlacement || (staircase && history == LotSession::BuildObjectHistory::Ready)) {
        auto purchase = std::make_shared<RetainedBuildObject>(*vm, *group);
        if (purchase->Capture()) {
            replay = [this, purchase, id, currentValue, retainPlacement, price](bool redo) {
                const int budget = Session->Budget();
                if (retainPlacement && Session->HasFamilyBudget() &&
                    (redo ? !Session->CanAfford(price) : budget > std::numeric_limits<int>::max() - price))
                    return false;
                if (!purchase->Move(!redo, true)) return false;
                if (retainPlacement && Session->HasFamilyBudget()) Session->SetBudget(budget + (redo ? -price : price));
                Session->ObjectsSpent += redo ? currentValue : -currentValue;
                if (redo) BoughtThisSession.insert(id);
                else BoughtThisSession.erase(id);
                Session->MarkLotEdited();
                return true;
            };
            finalize = [purchase] { purchase->Finalize(); };
        }
    }
    if (staircase) {
        delta = Session->FinishStairEdit(oldFloor, price, std::move(replay), std::move(finalize));
    } else {
        Session->SetBudget(Session->Budget() - price);
        if (replay) Session->RecordBuildObjectEdit(beforeBudget, std::move(replay), std::move(finalize));
        else Session->ClearBuildHistory();
    }
    Session->MarkLotEdited();
    if (OnFunds && delta && Session->HasFamilyBudget()) OnFunds(delta, base);
    return true;
}

bool UIObjectHolder::MoveObject(int16_t ObjectID, int16_t x, int16_t y, int8_t level, Direction dir, bool finalize) {
    auto vm = Session->VM();
    const auto history = finalize ? Session->BeginBuildObjectEdit() : LotSession::BuildObjectHistory::Unavailable;
    if (history == LotSession::BuildObjectHistory::Blocked) return false;
    VMEntity* obj = vm->GetObjectById(ObjectID);
    if (obj == nullptr) return false;
    if (auto av = dynamic_cast<VMAvatar*>(obj)) { // TS1(sims): move_objects: the Sim goes there and resets
        if (!vm->TS1 && av->Container != nullptr) av->Container->ClearSlot(av->ContainerSlot);
        auto r = av->SetPosition(LotTilePos(x, y, level), dir, vm->Context);
        if (r.Status != VMPlacementError::Success) return false;
        av->Reset(vm->Context);
        Session->ClearBuildHistory();
        Session->MarkLotEdited();
        return true;
    }
    UIObjectHierarchy current;
    auto* hierarchy = _Hierarchy.get();
    if (hierarchy) {
        if (hierarchy->Root() != obj->MultitileGroup || !hierarchy->SourcesCurrent(vm)) { LastError = VMPlacementError::CantBePickedup; return false; }
    } else {
        if (!current.Capture(obj->MultitileGroup, vm)) { LastError = VMPlacementError::CantBePickedup; return false; }
        hierarchy = &current;
    }
    auto* base = obj->MultitileGroup->BaseObject();
    BuildMoveBefore before;
    if (history == LotSession::BuildObjectHistory::Ready) {
        before.Pose = UIObjectHierarchy::CaptureBuildMove(obj->MultitileGroup, vm);
        before.Budget = Session->Budget();
        before.ArchitectureSpent = Session->ArchitectureSpent;
        before.ObjectsSpent = Session->ObjectsSpent;
        before.ArchitectureRevision = vm->Context->Architecture()->CommittedRevision();
        const auto type = ClassicBuildType(*vm, *base);
        if (before.Pose && (type == 1 || type == 2)) {
            before.OpeningPendingRemovals = CaptureBuildPendingRemovals(*vm);
            if (before.OpeningPendingRemovals) before.OpeningEntities = vm->Entities;
        }
    }
    const auto oldPosition = base->Position();
    const auto oldDirection = base->Direction();
    const auto* oldContainer = base->Container;
    const auto oldSlot = base->ContainerSlot;
    auto result = obj->MultitileGroup->ChangePositionForUser(LotTilePos(x, y, level), dir, vm->Context,
        [&] { hierarchy->PrepareCommitted(dir, vm->Context); }, !finalize);
    LastError = result.Status;
    if (result.Status == VMPlacementError::Success) {
        hierarchy->FinishCommitted(vm->Context);
        if (finalize)
            FinalizeObjectMove(obj->MultitileGroup, base->Position() != oldPosition || base->Direction() != oldDirection ||
                base->Container != oldContainer || base->ContainerSlot != oldSlot, std::move(before));
        return true;
    }
    return false;
}

void UIObjectHolder::FinalizeObjectMove(Entities::VMMultitileGroup* group, bool changed,
                                        BuildMoveBefore before) {
    auto* vm = Session->VM();
    if (changed) Session->MarkLotEdited();
    const bool stairMove = changed && IsClassicStaircase(*vm, *group->BaseObject());
    const auto oldFloor = stairMove ? Session->CaptureStairFloor() : std::vector<LotSession::StairFloorCell>{};
    const auto originalType = ClassicBuildType(*vm, *group->BaseObject());
    const bool opening = before.Pose && (originalType == 1 || originalType == 2);
    // Moving an opening itself changes the walls. An additional authored
    // edit during User Placement cannot be reproduced by the pose record.
    const auto placedRevision = opening ? vm->Context->Architecture()->CommittedRevision() : 0;
    group->ExecuteEntryPoint(11, vm->Context);
    const bool stableOpening = !opening ||
        (before.OpeningPendingRemovals &&
         vm->Context->Architecture()->CommittedRevision() == placedRevision &&
         CaptureBuildPendingRemovals(*vm) == before.OpeningPendingRemovals &&
         vm->Entities == before.OpeningEntities);
    std::function<bool(bool)> replay;
    if (stableOpening && before.Pose && before.Budget == Session->Budget() &&
        before.ArchitectureSpent == Session->ArchitectureSpent && before.ObjectsSpent == Session->ObjectsSpent) {
        if (!changed && before.Pose->SourcesCurrent(vm)) return;
        if (auto after = UIObjectHierarchy::CaptureBuildMove(group, vm)) {
            const bool transfer = before.ArchitectureRevision == vm->Context->Architecture()->CommittedRevision() &&
                before.Pose->CanReplaySupportTransferFrom(*after, vm);
            if (transfer || before.Pose->SourcesCurrent(vm, false)) {
                replay = [this, prior = std::move(before.Pose), after, vm, transfer](bool redo) {
                    const auto& source = redo ? *prior : *after;
                    const auto& target = redo ? *after : *prior;
                    if (!target.ReplayBuildMove(source, vm, transfer)) return false;
                    Session->MarkLotEdited();
                    return true;
                };
            }
        }
    }
    if (stairMove) {
        const auto refund = Session->FinishStairEdit(oldFloor, 0, std::move(replay));
        if (OnFunds && refund != 0) OnFunds(refund, group->BaseObject());
    } else if (replay) {
        Session->RecordBuildObjectEdit(before.Budget, std::move(replay), {});
    } else {
        Session->ClearBuildHistory();
    }
}

bool UIObjectHolder::DeleteObject(int16_t ObjectID, bool CleanupAll) {
    auto vm = Session->VM();
    VMEntity* obj = vm->GetObjectById(ObjectID);
    if (obj == nullptr) return false;
    if (auto av = dynamic_cast<VMAvatar*>(obj)) { // TS1(sims): move_objects: the Sim leaves the lot (not the family)
        int idx = Session->IndexOfFamily(av);
        if (idx >= 0) {
            Session->Family.erase(Session->Family.begin() + idx);
            if (Session->Selected >= (int)Session->Family.size()) Session->Selected = (int)Session->Family.size() - 1;
            else if (Session->Selected > idx) Session->Selected--;
            if (Session->Selected >= 0) Session->Select(Session->Selected);
        }
        av->Delete(true, vm->Context);
        Session->ClearBuildHistory();
        Session->MarkLotEdited();
        return true;
    }
    int refund = SaleValue(obj);
    auto base = obj->MultitileGroup ? obj->MultitileGroup->BaseObject() : obj;
    const auto history = Session->BeginBuildObjectEdit();
    if (history == LotSession::BuildObjectHistory::Blocked) return false;
    if (obj->MultitileGroup && history == LotSession::BuildObjectHistory::Ready) {
        auto sale = std::make_shared<RetainedBuildObject>(*vm, *obj->MultitileGroup);
        if (sale->Capture()) {
            const int beforeBudget = Session->Budget();
            if (beforeBudget > std::numeric_limits<int>::max() - refund || !sale->Move(true)) return false;
            const auto id = base->ObjectID;
            BoughtThisSession.erase(id);
            Session->SetBudget(beforeBudget + refund);
            Session->ObjectsSpent -= refund;
            Session->MarkLotEdited();
            Session->RecordBuildObjectEdit(beforeBudget, [this, sale, id](bool redo) {
                const auto price = sale->Value();
                const int budget = Session->Budget();
                if (!price || (!redo && !Session->CanAfford(*price)) ||
                    (redo && budget > std::numeric_limits<int>::max() - *price) || !sale->Move(redo)) return false;
                const int delta = redo ? *price : -*price;
                Session->SetBudget(budget + delta);
                Session->ObjectsSpent -= delta;
                if (redo) BoughtThisSession.erase(id);
                else BoughtThisSession.insert(id);
                Session->MarkLotEdited();
                if (OnFunds && Session->HasFamilyBudget()) OnFunds(delta, redo ? nullptr : sale->Base());
                return true;
            }, [sale] { sale->Finalize(); });
            if (OnFunds && Session->HasFamilyBudget()) OnFunds(refund, nullptr);
            return true;
        }
    }
    auto pos = base->Position();
    BoughtThisSession.erase(base->ObjectID);
    obj->Delete(CleanupAll, vm->Context);
    // TS1(sims): GlobalLink.PerformTransaction(Maxis -> caller, group.Price) = back into the family budget
    Session->SetBudget(Session->Budget() + refund);
    Session->ObjectsSpent -= refund; // TS1(sims): SIMI ObjectsValue
    Session->ClearBuildHistory();
    Session->MarkLotEdited();
    if (OnFunds && Session->HasFamilyBudget()) OnFunds(refund, nullptr);
    (void)pos;
    return true;
}

}
