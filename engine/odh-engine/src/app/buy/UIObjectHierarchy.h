/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
// Buy-mode-only snapshot/preview. Scripted moves and global Direction setters
// retain their existing semantics; source containment is never edited by ghosts.
#include "files/formats/iff/chunks/OBJD.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "world/components/ObjectComponent.h"
#include <algorithm>
#include <array>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <cmath>
#include <cstdio>
namespace simapp {
class UIObjectHierarchy {
    using Entity=FSO::SimAntics::VMEntity;
    using Group=FSO::SimAntics::Entities::VMMultitileGroup;
    using Context=FSO::SimAntics::VMContext;
    using VM=FSO::SimAntics::VM;
    using Direction=FSO::LotView::Model::Direction;
    using Pos=FSO::LotView::Model::LotTilePos;
    struct Part {
        Entity* source=nullptr;int16_t id=0;Group* group=nullptr;
        Entity* parent=nullptr;int16_t parentID=0,slot=-1;
        Pos position;Direction direction=Direction::NORTH;
        Entity* preview=nullptr;
        FSO::LotView::Components::EntityComponent* world=nullptr;bool visible=false;
    };
    std::vector<Part> parts_;
    // Only populated by wall-opening history captures.
    std::vector<std::array<uint16_t, 4>> openingWallState_;
    static std::array<uint16_t, 4> OpeningWallState(Entity& part) {
        using namespace FSO::SimAntics;
        using Model::VMStackObjectVariable;
        const auto openingFlags = uint16_t(VMEntityFlags2::ArchitectualWindow) | uint16_t(VMEntityFlags2::ArchitectualDoor);
        return {uint16_t(part.GetValue(VMStackObjectVariable::WallPlacementFlags)),
                uint16_t(part.GetValue(VMStackObjectVariable::FlagField2) & openingFlags),
                uint16_t(part.GetValue(VMStackObjectVariable::ExclusivePlacementFlags) & 2),
                part.Object->OBJ->WallStyle};
    }
    std::unordered_map<Entity*,size_t> index_;
    std::vector<Group*> groups_,previews_; // root first; owned preview children only
    std::unordered_map<Group*,size_t> sizes_;
    Group* root_=nullptr;
    Pos origin_;Direction facing_=Direction::NORTH;
    static int Notch(Direction d){unsigned n=unsigned(d);for(int i=0;i<8;++i)if(n==(1u<<i))return i;return -1;}
    static Direction Turn(Direction d,int delta){unsigned n=unsigned(d);delta=(delta+8)%8;return Direction(((n<<delta)|(n>>(8-delta)))&255);}
    Pos Transformed(const Pos& p,const Pos& origin,int delta)const{
        if(p==Pos::OUT_OF_WORLD||origin==Pos::OUT_OF_WORLD)return Pos::OUT_OF_WORLD;
        const float r=delta*float(M_PI)/4,c=std::cos(r),s=std::sin(r);const int x=p.x-origin_.x,y=p.y-origin_.y;
        return Pos(int16_t(std::lround(origin.x+x*c-y*s)),int16_t(std::lround(origin.y+x*s+y*c)),int8_t(origin.Level+p.Level-origin_.Level));
    }
    Group* CopyCompleteGroup(Group* group,Context* ctx){
        // Authored groups created by AddObject have tile-aligned offsets.
        // Saved or combined groups may have subtile offsets, so a copy built
        // from the definition could never pass the exact layout check.
        const bool tileAligned = std::all_of(group->Offsets.begin(), group->Offsets.end(), [](const Pos& offset) {
            return offset.x % 16 == 0 && offset.y % 16 == 0;
        });
        auto* copy=tileAligned ? ctx->GhostCopyGroup(group) : nullptr;
        bool exact=copy&&copy->Objects.size()==group->Objects.size()&&copy->Offsets==group->Offsets;
        if(exact)for(size_t i=0;i<copy->Objects.size();++i)if(copy->Objects[i]->Object->GUID!=group->Objects[i]->Object->GUID){exact=false;break;}
        if(exact)return copy;
        if(copy)copy->Delete(ctx);
        // Dynamic multitile groups can contain more parts than their base GUID
        // recreates. Reuse object construction/ghost state per physical part.
        auto* result=ctx->VM->OwnGroup(new Group());result->MultiTile=group->MultiTile;result->Price=group->Price;
        for(size_t i=0;i<group->Objects.size();++i){
            auto* original=group->Objects[i];
            auto* one=ctx->CreateObjectInstance(original->Object->OBJ->GUID,Pos::OUT_OF_WORLD,original->Direction(),true,false);
            if(!one||one->Objects.size()!=1){if(one)one->Delete(ctx);result->Delete(ctx);return nullptr;}
            auto* part=one->Objects[0];one->RemoveObject(part);result->AddDynamicObject(part,group->Offsets[i]);part->MultitileGroup=result;
            part->MasterDefinition=original->MasterDefinition;part->GhostOriginal=group;
            part->SetValue(FSO::SimAntics::Model::VMStackObjectVariable::Graphic,original->GetValue(FSO::SimAntics::Model::VMStackObjectVariable::Graphic));
            part->DynamicSpriteFlags=original->DynamicSpriteFlags;part->DynamicSpriteFlags2=original->DynamicSpriteFlags2;
            part->SetDynamicSpriteFlag(0,original->IsDynamicSpriteFlagSet(0));part->PlatformState=original->PlatformState;
            if(auto* go=dynamic_cast<FSO::SimAntics::VMGameObject*>(part))go->RefreshGraphic();
        }
        return result;
    }
public:
    UIObjectHierarchy()=default;
    UIObjectHierarchy(const UIObjectHierarchy&)=delete;
    UIObjectHierarchy& operator=(const UIObjectHierarchy&)=delete;
    Entity* PreviewFor(Entity* source)const{auto it=index_.find(source);return it==index_.end()?nullptr:parts_[it->second].preview;}
    Group* Root()const{return root_;}
    size_t GroupCount()const{return groups_.size();}
    size_t PartCount()const{return parts_.size();}
    // Validate the whole group/slot graph before any IsUserMovable recursion.
    bool Capture(Group* root,VM* vm){
        if(!parts_.empty()||!root||!root->BaseObject()||!vm)return false;
        root_=root;origin_=root->BaseObject()->Position();facing_=root->BaseObject()->Direction();if(Notch(facing_)<0)return false;
        std::unordered_set<Group*> seen;groups_.push_back(root);seen.insert(root);
        for(size_t g=0;g<groups_.size();++g){
            auto* group=groups_[g];if(group->Objects.empty()||group->Objects.size()!=group->Offsets.size())return false;
            sizes_[group]=group->Objects.size();
            for(auto* e:group->Objects){
                if(!e||e->Dead||e->GhostImage||!dynamic_cast<FSO::SimAntics::VMGameObject*>(e)||e->MultitileGroup!=group||vm->GetObjectById(e->ObjectID)!=e||Notch(e->Direction())<0||index_.count(e))return false;
                index_[e]=parts_.size();parts_.push_back({e,e->ObjectID,group,e->Container,int16_t(e->Container?e->Container->ObjectID:0),e->ContainerSlot,e->Position(),e->Direction(),nullptr,e->WorldUI.get(),e->WorldUI&&e->WorldUI->Visible});
                for(int slot=0;slot<e->TotalSlots();++slot){auto* child=e->GetSlot(slot);if(!child)continue;if(child->Container!=e||child->ContainerSlot!=slot||!child->MultitileGroup)return false;
                    if(seen.insert(child->MultitileGroup).second)groups_.push_back(child->MultitileGroup);}
                if(parts_.size()>vm->Entities.size())return false;
            }
        }
        for(const auto& p:parts_){
            // A picked root may itself be on an external support. A child
            // group's other parts cannot drag an unrelated external support.
            if(p.parent&&p.group!=root_&&!index_.count(p.parent))return false;
            std::unordered_set<Entity*> chain;Entity* e=p.source;
            while(e&&index_.count(e)){if(!chain.insert(e).second)return false;e=parts_[index_.at(e)].parent;}
            if(p.parent&&(vm->GetObjectById(p.parentID)!=p.parent||p.parent->GetSlot(p.slot)!=p.source))return false;
        }
        return true;
    }
    bool SourcesCurrent(VM* vm,bool checkPose=true)const{
        if(!root_||parts_.empty())return false;
        for(auto* group:groups_){
            if(group->Objects.size()!=sizes_.at(group))return false;
            for(auto* e:group->Objects){auto it=index_.find(e);if(it==index_.end()||parts_[it->second].group!=group)return false;}
        }
        for(const auto& p:parts_){
            // Resolve identity before dereferencing the retained source pointer.
            if(vm->GetObjectById(p.id)!=p.source)return false;
            auto* e=p.source;if(e->Dead||e->WorldUI.get()!=p.world||e->MultitileGroup!=p.group||e->Container!=p.parent||(p.parent&&e->ContainerSlot!=p.slot))return false;
            if(checkPose&&(e->Position()!=p.position||e->Direction()!=p.direction))return false;
            if(p.parent&&(vm->GetObjectById(p.parentID)!=p.parent||p.parent->GetSlot(p.slot)!=e))return false;
            for(int slot=0;slot<e->TotalSlots();++slot)if(auto* child=e->GetSlot(slot)){auto it=index_.find(child);if(it==index_.end()||parts_[it->second].parent!=e||parts_[it->second].slot!=slot)return false;}
        }
        for (size_t i = 0; i < openingWallState_.size(); ++i)
            if (OpeningWallState(*parts_[i].source) != openingWallState_[i]) return false;
        return true;
    }
    static std::shared_ptr<UIObjectHierarchy> CaptureBuildMove(Group* root, VM* vm) {
        if (!root || !root->BaseObject()) return {};
        const auto* base = root->BaseObject();
        const auto* definition = base->MasterDefinition ? base->MasterDefinition :
            (base->Object ? base->Object->OBJ : nullptr);
        if (!definition) return {};
        const bool opening = vm->TS1 && (definition->BuildModeType == 1 || definition->BuildModeType == 2);
        const bool staircase = vm->TS1 && definition->BuildModeType == 3;
        const bool furniture = definition->FunctionFlags &&
            (definition->BuildModeType == 0 || definition->BuildModeType == 0xffff);
        if (!opening && !staircase && !furniture) return {};
        auto snapshot = std::make_shared<UIObjectHierarchy>();
        if (!snapshot->Capture(root, vm)) return {};
        for (const auto& part : snapshot->parts_) {
            if (part.position == Pos::OUT_OF_WORLD || part.source->EntryPoints[8].ActionFunction != 0)
                return {};
            if (opening) {
                if (part.group != root || part.parent || part.source->EntryPoints[9].ActionFunction != 0)
                    return {};
                snapshot->openingWallState_.push_back(OpeningWallState(*part.source));
            }
            if (part.group == root) {
                if (part.parent && (part.slot != 0 || part.position != part.parent->Position())) return {};
            } else if (!part.parent || part.parent->MultitileGroup != root ||
                       part.position != part.parent->Position() || part.group->Objects.size() != 1) {
                return {};
            }
        }
        return snapshot;
    }

    // This record names the destination. Its support must be available;
    // only the source record can require the item to occupy its slot now.
    bool CanReplaySupportTransferFrom(const UIObjectHierarchy& source, VM* vm) const {
        if (!vm->TS1 || !root_ || root_ != source.root_ ||
            parts_.size() != 1 || source.parts_.size() != 1) return false;
        const auto& from = source.parts_.front();
        const auto& to = parts_.front();
        if (from.source != to.source || from.id != to.id || from.group != to.group ||
            from.world != to.world || !from.parent || !to.parent || from.parent == to.parent ||
            from.slot != 0 || to.slot != 0 || !source.SourcesCurrent(vm) ||
            vm->GetObjectById(to.parentID) != to.parent) return false;
        if (from.source->TS1BuildSalePending() || from.parent->Dead || from.parent->TS1BuildSalePending() ||
            to.parent->Dead || to.parent->TS1BuildSalePending() || to.parent->Position() != to.position ||
            from.parent->Position() != from.position || to.parent->TotalSlots() < 1 ||
            to.parent->GetSlot(0)) return false;

        const auto& nodes = vm->Context->TS1HierarchyNodes;
        const auto itemSlots = nodes.find(from.id);
        const auto oldSlots = nodes.find(from.parentID);
        const auto newSlots = nodes.find(to.parentID);
        return itemSlots != nodes.end() && !itemSlots->second.Slots.empty() &&
            itemSlots->second.Slots[0] == 0 && // no other item shares the original source slot
            oldSlots != nodes.end() && oldSlots->second.Slots.size() > 1 &&
            oldSlots->second.Slots[1] == from.id &&
            newSlots != nodes.end() && newSlots->second.Slots.size() > 1 &&
            newSlots->second.Slots[1] == 0;
    }

    bool ReplayBuildMove(const UIObjectHierarchy& current, VM* vm, bool transfer) const {
        if (!current.SourcesCurrent(vm) ||
            (transfer ? !CanReplaySupportTransferFrom(current, vm) : !SourcesCurrent(vm, false)))
            return false;
        auto* context = vm->Context;
        std::vector<Group::BuildPlacement> placement;
        placement.reserve(root_->Objects.size());
        for (auto* object : root_->Objects) {
            const auto& part = parts_[index_.at(object)];
            if (part.parent && part.parent->Position() != part.position) return false;
            placement.push_back({part.position, part.direction, part.parent});
        }
        bool committed = false;
        try {
            for (const auto& part : current.parts_) {
                const auto source = context->TS1ResolvePhysicalPlacement(part.source, false);
                if (!source.Valid || source.ParentID != part.parentID ||
                    source.PhysicalSlot != (part.parent ? part.slot : -1)) return false;
            }
            root_->RestoreBuildPlacement(placement, context, [&] {
                // Slots still link each object to the same support. The
                // root's placement callback publishes those objects in order.
                for (const auto& part : parts_) {
                    if (part.group == root_) continue;
                    part.source->Direction(part.direction);
                    if (auto* view = part.source->WorldUI.get()) {
                        view->TileX = part.position.TileX();
                        view->TileY = part.position.TileY();
                    }
                }
                committed = true;
            }, true);
        } catch (const std::exception& ex) {
            std::fprintf(stderr, "build move placement: %s\n", ex.what());
        }
        if (!committed) return false;
        if (SourcesCurrent(vm)) return true;
        std::fprintf(stderr, "build move placement did not restore its recorded pose\n");
        return false;
    }

    // A live drag changes poses but must retain the same objects and slot links.
    bool RebaseCommitted(VM* vm){
        if(!SourcesCurrent(vm,false))return false;
        auto* base=root_->BaseObject();
        origin_=base->Position();facing_=base->Direction();
        for(auto& p:parts_){p.position=p.source->Position();p.direction=p.source->Direction();}
        return true;
    }
    void HideSources(VM* vm){
        if(!SourcesCurrent(vm))return;
        for(const auto& p:parts_)if(p.world){
            p.world->Visible=false;
            vm->Context->SetLightSourceHeld(p.source,true);
        }
    }
    void RestoreVisibility(VM* vm){
        for(const auto& p:parts_)if(vm->GetObjectById(p.id)==p.source&&!p.source->Dead){
            if(p.world&&p.source->WorldUI.get()==p.world)p.world->Visible=p.visible;
            vm->Context->SetLightSourceHeld(p.source,false);
        }
    }
    Group* CreateRootPreview(Context* ctx){return root_?CopyCompleteGroup(root_,ctx):nullptr;}
    bool CreatePreviews(Group* rootPreview,Context* ctx){
        if(!rootPreview||!previews_.empty()||rootPreview->Objects.size()!=root_->Objects.size())return false;
        for(size_t g=0;g<groups_.size();++g){
            auto* copy=g?CopyCompleteGroup(groups_[g],ctx):rootPreview;
            if(g&&copy)previews_.push_back(copy);
            if(!copy||copy->Objects.size()!=groups_[g]->Objects.size()){ClearPreviews(ctx);return false;}
            for(size_t i=0;i<copy->Objects.size();++i){auto& p=parts_[index_.at(groups_[g]->Objects[i])];p.preview=copy->Objects[i];p.preview->SetRoom(65534);
                if(p.preview->WorldUI)p.preview->WorldUI->Visible=p.visible;
                if(auto* c=dynamic_cast<FSO::LotView::Components::ObjectComponent*>(p.preview->WorldUI.get()))c->ForceDynamic=true;}
        }
        UpdatePreviews(rootPreview,ctx);return true;
    }
    void UpdatePreviews(Group* rootPreview,Context* ctx){
        const int delta=(Notch(rootPreview->BaseObject()->Direction())-Notch(facing_)+8)%8;
        const auto origin=rootPreview->BaseObject()->Position();
        for(auto& p:parts_)if(p.group!=root_&&p.preview){
            Entity* parent=nullptr;auto it=index_.find(p.parent);if(it!=index_.end())parent=parts_[it->second].preview;
            // Ghosts deliberately have no logical containment. Reuse the real
            // renderer SLOT chain only, and publish location for dirty tiles.
            const auto pos=parent?parent->Position():Transformed(p.position,origin,delta);
            p.preview->SetIndivPosition(pos,Turn(p.direction,delta),ctx,{});
            if(p.preview->WorldUI){p.preview->WorldUI->Container=parent?parent->WorldUI.get():nullptr;p.preview->WorldUI->ContainerSlot=p.slot;}
        }
    }
    void SetPlacementRejected(bool rejected){
        for(const auto& p:parts_)if(p.preview)
            if(auto* c=dynamic_cast<FSO::LotView::Components::ObjectComponent*>(p.preview->WorldUI.get()))
                c->SetPlacementRejected(rejected);
    }
    void ClearPreviews(Context* ctx){
        // Detach all visual links before deleting children in reverse order;
        // no source Container/GetSlot/Direction or world link is modified.
        for(auto& p:parts_)if(p.group!=root_&&p.preview&&p.preview->WorldUI)p.preview->WorldUI->Container=nullptr;
        for(auto it=previews_.rbegin();it!=previews_.rend();++it)(*it)->Delete(ctx);
        previews_.clear();for(auto& p:parts_)p.preview=nullptr;
    }
    // The user-placement hook runs after validation/SetIndivPosition of all
    // root parts but BEFORE their one normal PositionChange/BHAV publication.
    void PrepareCommitted(Direction direction,Context* ctx){
        const int delta=(Notch(direction)-Notch(facing_)+8)%8;
        const auto origin=root_->BaseObject()->Position();
        for(const auto& p:parts_)if(p.group!=root_&&ctx->VM->GetObjectById(p.id)==p.source&&!p.source->Dead){
            auto* e=p.source;ctx->UnregisterObjectPos(e);
            const auto pos=e->Container?e->Container->Position():Transformed(p.position,origin,delta);
            e->SetIndivPosition(pos,Turn(p.direction,delta),ctx,{});
            // A contained object is represented by its support, not a second
            // solid footprint (normal PlaceInSlot/PositionChange leaves none).
            if(e->Container)e->Footprint.reset();
            else e->Footprint=e->GetObstacle(pos,e->Direction());
        }
    }
    void FinishCommitted(Context* ctx){
        // Non-contained parts of a contained multi-tile group are not visited
        // through SLOT recursion. Publish each such subtree once, separately.
        for(const auto& p:parts_)if(p.group!=root_&&ctx->VM->GetObjectById(p.id)==p.source&&!p.source->Dead&&!p.source->Container)p.source->PositionChange(ctx,false);
    }
};
}
