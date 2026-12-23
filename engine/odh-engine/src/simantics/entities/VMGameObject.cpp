/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.SimAntics.VMGameObject (entities/VMGameObject.cs)
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/engine/VMThread.h"
#include "simantics/model/TSOPlatform/VMTSOObjectState.h"
#include "simantics/model/TSOPlatform/VMTSOLotState.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "common/utils/DirectionUtils.h"
#include <cmath>
#include <algorithm>
#include <cstdio>
namespace FSO { namespace SimAntics {
using namespace FSO::Files::Formats::IFF::Chunks;
using namespace FSO::SimAntics::Model;
using namespace FSO::LotView::Model;
using FSO::LotView::Components::ObjectComponent;
using FSO::Common::Utils::DirectionUtils;

VMGameObject::VMGameObject(FSO::Content::GameObject* def, ObjectComponent* worldUI) : VMEntity(def) {
    this->WorldUI.reset(worldUI);
    PlatformState = std::make_shared<TSOPlatform::VMTSOObjectState>(); //todo: ts1 switch
}

void VMGameObject::SetDynamicSpriteFlag(uint16_t index, bool set) {
    VMEntity::SetDynamicSpriteFlag(index, set);
    if (this->WorldUI != nullptr) {
        ObjUI()->DynamicSpriteFlags = this->DynamicSpriteFlags;
        ObjUI()->DynamicSpriteFlags2 = this->DynamicSpriteFlags2;
    }
}

bool VMGameObject::SetValue(VMStackObjectVariable var, int16_t value) {
    const bool result = VMEntity::SetValue(var, value);
    if (result && (var == VMStackObjectVariable::Flags || var == VMStackObjectVariable::FlagField2))
        RefreshCutawayFlags();
    return result;
}

void VMGameObject::RefreshCutawayFlags() {
    if (!UseWorld || !WorldUI) return;
    const auto flags = VMEntityFlags(GetValue(VMStackObjectVariable::Flags));
    const auto architecture = VMEntityFlags2::ArchitectualWindow | VMEntityFlags2::ArchitectualDoor;
    const auto flags2 = VMEntityFlags2(GetValue(VMStackObjectVariable::FlagField2));
    // Some stock doors rely only on their architectural flag.
    auto* view = ObjUI();
    view->WallOpening = !GhostImage && (flags2 & architecture) > 0;
    const bool hideForCutaway = (flags & VMEntityFlags::HideForCutaway) > 0 || view->WallOpening;
    if (view->HideForCutaway && !hideForCutaway) view->CutawayHidden(false);
    view->HideForCutaway = hideForCutaway;
}

int16_t VMGameObject::GetValue(VMStackObjectVariable var) {
    return VMEntity::GetValue(var);
}

bool VMGameObject::RefreshGraphic() {
    if (!UseWorld) return true;
    RefreshCutawayFlags(); // Saved object banks can be installed without invoking the setters.
    auto newGraphic = Object->OBJ->BaseGraphicID + ObjectData[(int)VMStackObjectVariable::Graphic];
    auto dgrp = Object->Resource->Get<DGRP>((uint16_t)newGraphic);
    if (dgrp != nullptr) {
        ObjUI()->DGRP = dgrp;
        return true;
    }
    return false;
}

void VMGameObject::SetRoom(uint16_t room) {
    VMEntity::SetRoom(room);
    // NOTE: if something computationally intensive happens here, take into account
    // that the previous value of room may equal the new value if the client resyncs
    // so checking for a difference and only acting when there is is likely a bad idea.
    RefreshLight();
}

void VMGameObject::RefreshLight() {
    if (UseWorld && WorldUI) {
        if (Disabled >= VMGameObjectDisableFlags::LotCategoryWrong) WorldUI->Room = 65533; //grayscale
        else {
            // DVD 00438022: signed nonzero contribution, excluding Portal(8).
            const bool ts1 = Thread && Thread->Context && Thread->Context->VM && Thread->Context->VM->TS1;
            const auto flags = VMEntityFlags2(GetValue(VMStackObjectVariable::FlagField2));
            const bool luminous = ts1 ? (GetValue(VMStackObjectVariable::LightingContribution) != 0 &&
                Object && Object->OBJ && Object->OBJ->ObjectType != OBJDType::Portal) :
                ((flags & VMEntityFlags2::GeneratesLight) > 0 && GetValue(VMStackObjectVariable::LightingContribution) > 0 &&
                (flags & (VMEntityFlags2::ArchitectualWindow | VMEntityFlags2::ArchitectualDoor)) == 0);
            WorldUI->Room = luminous
                ? (uint16_t)65535 : (uint16_t)GetValue(VMStackObjectVariable::Room);
        }
    }
}

void VMGameObject::PrepareForRestore(VMContext* context) {
    if (UseWorld && WorldUI) {
        WorldUI->ObjectID = ObjectID;
        ObjUI()->AuthoredTS1Object = context->VM->TS1 && !GhostImage;
    }
    PersistID = (uint32_t)ObjectID; //temporary til theres a system to manage these
    if (Slots != nullptr && Slots->Slots.find(0) != Slots->Slots.end()) {
        auto& s0 = Slots->Slots[0];
        Contained.assign(s0.size(), nullptr);
        if (UseWorld && WorldUI) {
            ObjUI()->ContainerSlots.clear();
            for (auto& item : s0) ObjUI()->ContainerSlots.push_back(&item);
        }
    }
    VMEntity::PrepareForRestore(context);
}

void VMGameObject::FinishRestore(VMContext* context) {
    VMEntity::FinishRestore(context);
    RefreshGraphic();
}

void VMGameObject::Init(VMContext* context) {
    if (context->VM->TS1 && !GhostImage) {
        PrepareTS1Fresh(context);
        CompleteTS1Fresh(context);
        return;
    }
    PrepareForRestore(context);
    ExecuteEntryPoint(0, context, true);
    StartMainAfterRestore(context);
}

float VMGameObject::RadianDirection() const {
    double dir = std::log2((double)(int)Direction()) * (M_PI / 4);
    if (dir > M_PI) dir -= 2 * M_PI;
    return (float)dir;
}

void VMGameObject::RadianDirection(float value) {
    // NOTE: faithful to the C# (which divides by 8 rather than PI/4).
    Direction((DirectionT)(1 << (int)((int)std::nearbyint(DirectionUtils::PosMod(value, (float)M_PI * 2) / 8) % 8)));
}

void VMGameObject::Direction(DirectionT value) {
    if (_Direction != value && !GhostImage && Thread && Thread->Context &&
        Object && Object->OBJ && Object->OBJ->Shadow != 0xffff)
        Thread->Context->ObjectShadowsDirty = true;
    _Direction = value;
    if (UseWorld && WorldUI) WorldUI->Direction = value;
}

bool VMGameObject::PartOfPortal() {
    for (auto obj : MultitileGroup->Objects) {
        if (obj->Portal) return true;
    }
    return false;
}

st::Vector3 VMGameObject::VisualPosition() const {
    return (UseWorld && WorldUI) ? (WorldUI->Position + st::Vector3(0.5f, 0.5f, 0.0f)) : st::Vector3();
}
void VMGameObject::VisualPosition(const st::Vector3& value) {
    if (UseWorld && WorldUI) WorldUI->Position = value - st::Vector3(0.5f, 0.5f, 0.0f);
}

std::string VMGameObject::ToString() {
    if (MultitileGroup != nullptr && MultitileGroup->Name != "") return MultitileGroup->Name;
    auto strings = Object->Resource->Get<CTSS>(Object->OBJ->CatalogStringsID);
    if (strings != nullptr) {
        return strings->GetString(0);
    }
    auto label = Object->OBJ->ChunkLabel;
    if (label.size() > 0) {
        return label;
    }
    char buf[16];
    snprintf(buf, sizeof(buf), "%X", (unsigned)Object->OBJ->GUID);
    return buf;
}

void VMGameObject::DisableIfTSOCategoryWrong(VMContext* context) {
    //if (context.VM.TS1) return;
    OBJD* obj = Object->OBJ;
    if (MasterDefinition != nullptr) obj = MasterDefinition;
    auto category = context->VM->TSOState()->PropertyCategory;
    auto flag = (1 << category);
    if (category == 7) flag |= 2; //money objects are allowed on welcome lots too. (fso change, disabling this is todo)
    const auto previous = Disabled;
    if (category != 255 && obj->LotCategories > 0 && (obj->LotCategories & flag) == 0)
        Disabled |= VMGameObjectDisableFlags::LotCategoryWrong;
    else
        Disabled &= ~VMGameObjectDisableFlags::LotCategoryWrong;
    if (VMContext::PortableVisualEvents && Disabled != previous) context->MarkEnvironmentObject(ObjectID);
}

// Begin Container SLOTs interface

int32_t VMGameObject::TotalSlots() {
    return (int32_t)Contained.size();
}

bool VMGameObject::PlaceInSlot(VMEntity* obj, int32_t slot, bool cleanOld, VMContext* context) {
    if (obj && (TS1BuildSalePending() || obj->TS1BuildSalePending())) return false;
    if(context && context->VM && context->VM->TS1 && !context->TS1HierarchyPublication &&
        obj && !obj->GhostImage && !GhostImage) {
        if(obj==this || obj->Dead || slot<0 || slot>=TotalSlots())return false;
        size_t remaining=context->VM->Entities.size()+1;
        for(auto* parent=Container;parent;parent=parent->Container) {
            if(parent==obj || !remaining--)return false;
        }
        if(!cleanOld && obj->Container && (obj->Container!=this || obj->ContainerSlot!=slot))return false;
        const auto request=context->TS1PhysicalRequest(obj,this,slot);
        context->TS1PreflightPhysicalPlacement(obj,request);
        if(cleanOld)obj->PrePositionChange(context);
        context->TS1CommitPhysicalPlacement(obj,request);
        obj->Position(Position());
        context->InvalidateRoofObject(obj);
        if(cleanOld)obj->PositionChange(context,false);
        return true;
    }
    auto occupant = GetSlot(slot);
    if (occupant == obj) return true; //already in slot
    // A ghost may share only its original group's slot. It has no logical
    // containment entry and must never evict the real object from the support.
    const bool ownPreviewSlot = occupant && obj->GhostImage && obj->GhostOriginal &&
        std::find(obj->GhostOriginal->Objects.begin(), obj->GhostOriginal->Objects.end(), occupant)
            != obj->GhostOriginal->Objects.end();
    if (occupant != nullptr && !ownPreviewSlot) return false;
    if (cleanOld) obj->PrePositionChange(context);

    if (slot > -1 && slot < (int32_t)Contained.size()) {
        if (!obj->GhostImage) {
            Contained[slot] = obj;
            obj->Container = this;
            obj->ContainerSlot = (int16_t)slot;
        }
        if (UseWorld && obj->WorldUI) {
            obj->WorldUI->Container = this->WorldUI.get();
            obj->WorldUI->ContainerSlot = slot;
        }
        obj->Position(Position()); //TODO: is physical position the same as the slot offset position?
        if (context && !obj->GhostImage) context->InvalidateRoofObject(obj);
        if (cleanOld) obj->PositionChange(context, false);
        return true;
    }
    return false;
}

VMEntity* VMGameObject::GetSlot(int32_t slot) {
    if (slot > -1 && slot < (int32_t)Contained.size()) return Contained[slot];
    else return nullptr;
}

int32_t VMGameObject::GetSlotHeight(int32_t slot) {
    if(Thread && Thread->Context && Thread->Context->VM && Thread->Context->VM->TS1 && !GhostImage) {
        const auto* metadata=Thread->Context->TS1SourceSlotMetadata(this,slot<0?-1:slot+1);
        return metadata?metadata->Height:-1;
    }
    if (slot < TotalSlots()) return Slots->Slots[0][0].Height;
    else return -1;
}

void VMGameObject::ClearSlot(int32_t slot) {
    if (slot > -1 && slot < (int32_t)Contained.size()) {
        if (Contained[slot] == nullptr) return; //what..
        if(Thread && Thread->Context && Thread->Context->VM && Thread->Context->VM->TS1 &&
            !Thread->Context->TS1HierarchyPublication && !GhostImage) {
            auto* child=Contained[size_t(slot)];auto* context=Thread->Context;
            context->TS1RemovePlacement(child);
            child->ClearTS1PhysicalPlacement(context);
            context->InvalidateRoofObject(child);
            return;
        }
        if (Thread && Thread->Context) Thread->Context->InvalidateRoofObject(Contained[slot]);
        Contained[slot]->Container = nullptr;
        Contained[slot]->ContainerSlot = -1;
        if (UseWorld && Contained[slot]->WorldUI) {
            Contained[slot]->WorldUI->Container = nullptr;
            Contained[slot]->WorldUI->ContainerSlot = -1;
        }
        Contained[slot] = nullptr;
    }
}

// End Container SLOTs interface

void* VMGameObject::GetIcon(void* /*gd*/, int32_t /*store*/) {
    // STUB(3ds): returned the catalog BMP (CatalogStringsID + store*2000) as a Texture2D.
    return nullptr;
}

// Shipped classic lots can keep scenery outside their active architecture.
// Its pose and identity are valid, but no wall/support cell exists there.
static bool HasArchitectureCell(const LotTilePos& position, VMArchitecture* architecture) {
    return position.x >= 0 && position.x < architecture->Width * 16 &&
        position.y >= 0 && position.y < architecture->Height * 16 &&
        position.Level >= 1 && position.Level <= architecture->Stories;
}

void VMGameObject::PrePositionChange(VMContext* context) {
    RememberTS1Footprint();
    Footprint.reset();
    if (GhostImage && UseWorld) {
        if (WorldUI && WorldUI->Container != nullptr) {
            WorldUI->Container = nullptr;
            WorldUI->ContainerSlot = 0;
        }
        return;
    }

    context->UnregisterObjectPos(this);
    const bool wasContained=Container!=nullptr;
    if(context->VM && context->VM->TS1 && !GhostImage && !context->TS1HierarchyPublication) {
        context->TS1RemovePlacement(this);
        ClearTS1PhysicalPlacement(context);
        if(wasContained)return;
    } else if (Container != nullptr) {
        Container->ClearSlot(ContainerSlot);
        return;
    }
    if (Position() == LotTilePos::OUT_OF_WORLD) return;

    auto arch = context->Architecture();
    if (!HasArchitectureCell(Position(), arch)) return;
    if (((VMEntityFlags2)ObjectData[(int)VMStackObjectVariable::FlagField2] & (VMEntityFlags2::ArchitectualWindow | VMEntityFlags2::ArchitectualDoor)) > 0) { //if wall or door, attempt to place style on wall
        auto placeFlags = (WallPlacementFlags)ObjectData[(int)VMStackObjectVariable::WallPlacementFlags];
        auto dir = DirectionToWallOff(Direction());
        if ((placeFlags & WallPlacementFlags::WallRequiredInFront) > 0) SetWallStyle((dir) % 4, arch, 0);
        if ((placeFlags & WallPlacementFlags::WallRequiredOnRight) > 0) SetWallStyle((dir + 1) % 4, arch, 0);
        if ((placeFlags & WallPlacementFlags::WallRequiredBehind) > 0) SetWallStyle((dir + 2) % 4, arch, 0);
        if ((placeFlags & WallPlacementFlags::WallRequiredOnLeft) > 0) SetWallStyle((dir + 3) % 4, arch, 0);
    }
    SetWallUse(arch, false);
    if (GetValue(VMStackObjectVariable::Category) == 8) context->Architecture()->SetObjectSupported(Position().TileX(), Position().TileY(), Position().Level, false);

    VMEntity::PrePositionChange(context);
}

std::unique_ptr<Routing::VMObstacle> VMGameObject::GetObstacle(const LotTilePos& pos, DirectionT dir) {
    if (GetFlag(VMEntityFlags::HasZeroExtent)) return nullptr;

    auto idir = (DirectionToWallOff(dir) * 4);
    uint32_t rotatedFPM = (uint32_t)(Object->OBJ->FootprintMask << idir);
    rotatedFPM = (rotatedFPM >> 16) | (rotatedFPM & 0xFFFF);

    int tileWidth = Object->OBJ->TileWidth / 2;
    if (tileWidth == 0) tileWidth = 8;

    return std::unique_ptr<Routing::VMObstacle>(new Routing::VMObstacle(
        (pos.x + tileWidth) - ((int)(rotatedFPM >> 4) & 0xF),
        (pos.y + tileWidth) - ((int)(rotatedFPM >> 8) & 0xF),
        (pos.x - tileWidth) + ((int)(rotatedFPM >> 12) & 0xF),
        (pos.y - tileWidth) + ((int)rotatedFPM & 0xF)));
}

void VMGameObject::PositionChange(VMContext* context, bool noEntryPoint) {
    PositionChangeInternal(context, noEntryPoint, false);
}

void VMGameObject::RestorePositionAfterUserPlacementFailure(VMContext* context) {
    PositionChangeInternal(context, true, true);
}

void VMGameObject::PositionChangeInternal(VMContext* context, bool noEntryPoint, bool rollback) {
    if (GhostImage) return;

    auto room = context->GetObjectRoom(this);
    SetRoom(room);

    for (size_t i = 0; i < Contained.size(); i++) {
        if (Contained[i] != nullptr) {
            context->UnregisterObjectPos(Contained[i]);
            Contained[i]->Position(Position());
            if (rollback) {
                if (auto go = dynamic_cast<VMGameObject*>(Contained[i])) go->RestorePositionAfterUserPlacementFailure(context);
                else Contained[i]->PositionChange(context, true);
            } else Contained[i]->PositionChange(context, noEntryPoint); //recursive
        }
    }

    context->RegisterObjectPos(this);
    if (Container != nullptr || Position() == LotTilePos::OUT_OF_WORLD) {
        if (context->VM && context->VM->TS1) RefreshTS1Footprint();
        return;
    }

    auto arch = context->Architecture();
    if (!HasArchitectureCell(Position(), arch)) {
        VMEntity::PositionChange(context, noEntryPoint);
        return;
    }

    if (((VMEntityFlags2)ObjectData[(int)VMStackObjectVariable::FlagField2] & (VMEntityFlags2::ArchitectualWindow | VMEntityFlags2::ArchitectualDoor)) > 0) { //if wall or door, attempt to place style on wall
        if (Object->OBJ->WallStyle > 21 && Object->OBJ->WallStyle < 256) {
            //first thing's first, is the style between 22-255 inclusive? If it is, then the style is stored in the object. Need to load its sprites and change the id for the objd.
            auto id = Object->OBJ->WallStyleSpriteID;
            FSO::Content::WallStyle style;
            style.LogicalType = Object->OBJ->WallStyle;
            style.WallsUpFar = Object->Resource->Get<SPR>(id);
            style.WallsUpMedium = Object->Resource->Get<SPR>((uint16_t)(id + 1));
            style.WallsUpNear = Object->Resource->Get<SPR>((uint16_t)(id + 2));
            style.WallsDownFar = Object->Resource->Get<SPR>((uint16_t)(id + 3));
            style.WallsDownMedium = Object->Resource->Get<SPR>((uint16_t)(id + 4));
            style.WallsDownNear = Object->Resource->Get<SPR>((uint16_t)(id + 5));
            Object->OBJ->WallStyle = FSO::Content::Content::Get()->WorldWalls->AddDynamicWallStyle(style);
        }

        auto placeFlags = (WallPlacementFlags)ObjectData[(int)VMStackObjectVariable::WallPlacementFlags];
        auto dir = DirectionToWallOff(Direction());
        if ((placeFlags & WallPlacementFlags::WallRequiredInFront) > 0) SetWallStyle((dir) % 4, arch, Object->OBJ->WallStyle);
        if ((placeFlags & WallPlacementFlags::WallRequiredOnRight) > 0) SetWallStyle((dir + 1) % 4, arch, Object->OBJ->WallStyle);
        if ((placeFlags & WallPlacementFlags::WallRequiredBehind) > 0) SetWallStyle((dir + 2) % 4, arch, Object->OBJ->WallStyle);
        if ((placeFlags & WallPlacementFlags::WallRequiredOnLeft) > 0) SetWallStyle((dir + 3) % 4, arch, Object->OBJ->WallStyle);
    }
    SetWallUse(arch, true);
    if (GetValue(VMStackObjectVariable::Category) == 8) context->Architecture()->SetObjectSupported(Position().TileX(), Position().TileY(), Position().Level, true);

    if (!rollback && EntryPoints[8].ActionFunction != 0) UpdateDynamicMultitile(context);

    VMEntity::PositionChange(context, noEntryPoint);
}
}}
