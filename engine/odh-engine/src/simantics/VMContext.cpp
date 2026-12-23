#include "simantics/utils/VMTS1ObjectAge.h"
/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.SimAntics.VMContext
#include "simantics/VMContext.h"
#include "common/TS1/TS1ObjectShadowMask.h"
#include "common/TS1/TS1Random.h"
#include "common/VitaLotTrace.h"
#include "simantics/VM.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/engine/VMRoutingFrame.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/TS1FootprintWall.h"
#include "simantics/engine/VMAmbientSound.h"
#include "simantics/engine/VMChangeActionString.h"
#include "simantics/model/VMBuildableAreaInfo.h"
#include "simantics/model/TSOPlatform/VMTSOLotState.h"
#include "content/TS1NeighbourProvider.h"
#include <random>
#include <algorithm>
#include <bitset>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace FSO { namespace SimAntics {
using namespace FSO::LotView::Model;
using namespace FSO::SimAntics::Model;
using namespace FSO::Files::Formats::IFF::Chunks;
using FSO::LotView::Components::ObjectComponent;
using FSO::LotView::Components::AvatarComponent;
using Engine::VMPrimitiveRegistration;

bool VMContext::UseWorld = true;
bool VMContext::IncrementalEnvironmentObjects = false;
bool VMContext::EventEnvironmentObjects = false;
bool VMContext::PortableVisualEvents = false;
VMContext::VisualEventTrace VMContext::VisualEventsTrace{};
bool VMContext::PortableCastAdmission = false;
VMContext::EnvironmentInputTrace VMContext::EnvironmentTrace{};

bool VMContext::UseIncrementalEnvironmentObjects() {
#if defined(__linux__) && !defined(__ANDROID__)
    static const bool hostOptIn = [] {
        const char* value = std::getenv("ODH_TS1_ENVIRONMENT_DELTA");
        return value && std::strcmp(value, "1") == 0;
    }();
    return IncrementalEnvironmentObjects || hostOptIn;
#else
    return IncrementalEnvironmentObjects;
#endif
}

bool VMContext::UseEventEnvironmentObjects() {
#if defined(__linux__) && !defined(__ANDROID__)
    static const bool hostOptIn = [] {
        const char* value = std::getenv("ODH_TS1_ENVIRONMENT_EVENTS");
        return value && std::strcmp(value, "1") == 0;
    }();
    if(hostOptIn)EventEnvironmentObjects=true;
#endif
    return EventEnvironmentObjects;
}

bool VMContext::UsePortableVisualEvents() {
#if defined(__linux__) && !defined(__ANDROID__)
    static const bool hostOptIn = [] {
        const char* value = std::getenv("ODH_TS1_VISUAL_EVENTS");
        return value && std::strcmp(value, "1") == 0;
    }();
    if (hostOptIn) PortableVisualEvents = true;
#endif
    // The room-light collector shares the proven position, lifecycle and
    // object-data notifications, but consumes them at its own cadence.
    return PortableVisualEvents && UseEventEnvironmentObjects();
}

static bool VerifyPortableVisualEvents() {
#if defined(__linux__) && !defined(__ANDROID__)
    static const bool verify = [] {
        const char* value = std::getenv("ODH_TS1_VISUAL_EVENTS_VERIFY");
        return value && std::strcmp(value, "1") == 0;
    }();
    return verify;
#else
    return false;
#endif
}

// Valid only for the geometry generation that owns the immutable tile visits.
// A slot describes the values observed by the last logical environment refresh,
// independent of entity lifetime, and keeps no pointer to the entity itself.
struct VMContext::EnvironmentObjectCache {
    using Visits = std::vector<std::pair<uint16_t, uint32_t>>;
    struct Key {
        LotTilePos Position;
        int16_t Impact = 0, Light = 0;
        bool Active = false, Lit = false, Portal = false;
        bool operator==(const Key& other) const {
            return Active == other.Active && (!Active ||
                (Position == other.Position && Impact == other.Impact && Light == other.Light &&
                 Lit == other.Lit && Portal == other.Portal));
        }
    };
    struct Slot {
        Key Value;
        int16_t ID = 0;
        const Visits* TileVisits = nullptr;
    };
    struct Totals {
        int64_t Impact = 0, GoodObjects = 0, WindowLight = 0, ArtificialLight = 0;
    };
    uint64_t Geometry = 0;
    const VMArchitecture* Architecture = nullptr;
    std::vector<Slot> Slots;
    std::vector<Totals> Rooms;
    struct Events {
        static constexpr size_t MaxDirty = 2048;
        std::bitset<32768> Seen;
        std::array<int16_t,MaxDirty> Dirty{};
        size_t Count = 0;
        bool Rebuild = true;

        auto begin() const {return Dirty.begin();}
        auto end() const {return Dirty.begin()+Count;}
        void Clear() noexcept {
            for(const auto id:*this)Seen.reset(size_t(id));
            Count=0;
            Rebuild=false;
        }
        void Mark(int16_t id) noexcept {
            if(Rebuild || id<=0 || Seen.test(size_t(id)))return;
            if(Count==MaxDirty) {Rebuild=true;return;}
            Dirty[Count++]=id;
            Seen.set(size_t(id));
        }
    };
    std::unique_ptr<Events> Changes;

    static Key ReadKey(VMEntity* entity) {
        Key key;
        if (!entity || entity->Dead || entity->GetValue(VMStackObjectVariable::Hidden) != 0 ||
            entity->GetValue(VMStackObjectVariable::Room) < 0) return key;
        key.Active = true;
        key.Position = entity->Position();
        key.Impact = entity->GetValue(VMStackObjectVariable::RoomImpact);
        key.Lit = (uint16_t(entity->GetValue(VMStackObjectVariable::FlagField2)) & 0x400) != 0;
        if (key.Lit) {
            key.Light = entity->GetValue(VMStackObjectVariable::LightingContribution);
            key.Portal = entity->Object && entity->Object->OBJ && entity->Object->OBJ->ObjectType == OBJDType::Portal;
        }
        return key;
    }

    static const Visits* FindVisits(const VMContext& context, const Key& key) {
        if (!key.Active || !context.Architecture()) return nullptr;
        const auto pos = key.Position;
        if (context.GetEnvironmentRoomAt(pos) < 0 || pos.Level < 1 ||
            size_t(pos.Level) > context.EnvironmentTileRooms.size()) return nullptr;
        const auto& tiles = context.EnvironmentTileRooms[pos.Level - 1];
        const auto entry = tiles.find(pos.TileY() * context.Architecture()->Width + pos.TileX());
        return entry == tiles.end() ? nullptr : &entry->second;
    }

    void Apply(const VMContext& context, const Slot& slot, int direction) {
        if (!slot.TileVisits) return;
        const auto& key = slot.Value;
        for (const auto& visit : *slot.TileVisits) {
            const auto id = visit.first;
            if (id == 0 || id >= Rooms.size()) continue;
            auto& totals = Rooms[id];
            const int64_t weight = int64_t(direction) * int32_t(visit.second);
            if (!context.EnvironmentRooms[id].Outside || key.Impact < 0) totals.Impact += int64_t(key.Impact) * weight;
            if (key.Impact >= 0) totals.GoodObjects += weight;
            if (key.Lit) {
                if (key.Portal) totals.WindowLight += int64_t(key.Light) * weight;
                else totals.ArtificialLight += int64_t(key.Light) * weight;
            }
        }
    }

    bool Publish(VMContext& context) const {
        const auto fits = [](int64_t value) {
            return value >= std::numeric_limits<int32_t>::min() && value <= std::numeric_limits<int32_t>::max();
        };
        for (const auto& room : Rooms) {
            if (!fits(room.Impact) || !fits(room.GoodObjects) || !fits(room.WindowLight) || !fits(room.ArtificialLight)) return false;
        }
        for (size_t i = 0; i < Rooms.size(); ++i) {
            auto& input = context.EnvironmentRooms[i].Environment;
            input.RoomImpact = int32_t(Rooms[i].Impact);
            input.GoodObjectCount = int32_t(Rooms[i].GoodObjects);
            input.WindowLight = int32_t(Rooms[i].WindowLight);
            input.ArtificialLight = int32_t(Rooms[i].ArtificialLight);
        }
        return true;
    }
};

// Rendering only needs counts of people and active lamps per canonical room.
// Keep those contributions separately from the logical environment scores:
// people may cross rooms before the next environment score refresh.
struct VMContext::VisualCountCache {
    using Visits = EnvironmentObjectCache::Visits;
    struct Contribution {
        const Visits* Tiles = nullptr;
        bool Person = false, Lamp = false;
        bool operator==(const Contribution& other) const {
            return Tiles == other.Tiles && Person == other.Person && Lamp == other.Lamp;
        }
    };
    struct Slot {
        int16_t ID = 0;
        Contribution Value;
    };
    VisualCounts Counts;
    EnvironmentObjectCache::Events Changes, GraphicsChanges;
    std::vector<Slot> Slots;
    // Renderer-only work buffers; a repeated room palette does not
    // regenerate every tile in the lot.
    std::vector<uint8_t> TonesScratch, IntensitiesScratch, GridScratch;
    std::vector<uint8_t> GridRoomBytes, NextGridRoomBytes;
    uint64_t Geometry = 0;
    const VMArchitecture* Architecture = nullptr;
    size_t EntityCount = 0;

    static Contribution Read(const VMContext& context, VMEntity* entity) {
        if (!entity || entity->Dead || !entity->Object || !entity->Object->OBJ ||
            entity->GetValue(VMStackObjectVariable::Hidden) != 0 ||
            entity->GetValue(VMStackObjectVariable::Room) < 0) return {};
        const auto type = entity->Object->OBJ->ObjectType;
        const auto position = entity->Position();
        if (position.Level < 1 || size_t(position.Level) > context.EnvironmentTileRooms.size()) return {};
        const auto* arch = context.Architecture();
        const int x = position.TileX(), y = position.TileY();
        if (x < 0 || y < 0 || x >= arch->Width || y >= arch->Height) return {};
        const bool person = type == OBJDType::Person;
        const bool lamp = x > 0 && y > 0 && x < arch->Width - 1 && y < arch->Height - 1 &&
            type != OBJDType::Portal && (uint16_t(entity->GetValue(VMStackObjectVariable::FlagField2)) & 0x400);
        if (!person && !lamp) return {};
        const auto& tiles = context.EnvironmentTileRooms[position.Level - 1];
        const auto found = tiles.find(y * arch->Width + x);
        if (found == tiles.end()) return {};
        return {&found->second, person, lamp};
    }

    void Apply(const VMContext& context, const Contribution& value, int direction) {
        if (!value.Tiles) return;
        for (const auto& visit : *value.Tiles) {
            const auto id = context.EnvironmentRooms[visit.first].CanonicalID;
            const auto weight = int(visit.second) * direction;
            if (value.Person) Counts.People[id] += weight;
            if (value.Lamp) Counts.Lamps[id] += weight;
        }
    }

    bool Update(VMContext& context) {
        auto& vm = *context.VM;
        const auto entityCount = vm.Entities.size();
        // Only the indexed, live object table participates. Test fixtures,
        // temporary preview rosters and table replacements can use the
        // original scan without interpreting an ambiguous object ID.
        constexpr size_t maxSlots = 8192;
        if (entityCount > maxSlots) return false;
        const bool rebuild = Changes.Rebuild || Geometry != context.VisualGeometryVersion ||
            Architecture != context.Architecture() || (Changes.Count == 0 && EntityCount != entityCount);
        if (rebuild) {
            ++VisualEventsTrace.Rebuilds;
            VisualEventsTrace.CountInputs += entityCount;
            Counts.People.fill(0);
            Counts.Lamps.fill(0);
            Slots.clear();
            int16_t last = 0;
            for (auto* entity : vm.Entities) {
                if (!entity || entity->ObjectID <= last || vm.GetObjectById(entity->ObjectID) != entity) return false;
                last = entity->ObjectID;
                const auto value = Read(context, entity);
                if (!value.Tiles) continue;
                Slots.push_back({last, value});
                Apply(context, value, 1);
            }
            Geometry = context.VisualGeometryVersion;
            Architecture = context.Architecture();
            GraphicsChanges.Rebuild = true;
        } else {
            VisualEventsTrace.CountInputs += Changes.Count;
            const auto byId = [](const Slot& slot, int16_t id) { return slot.ID < id; };
            for (const auto id : Changes) {
                const auto value = Read(context, vm.GetObjectById(id));
                auto slot = std::lower_bound(Slots.begin(), Slots.end(), id, byId);
                if (slot != Slots.end() && slot->ID == id) {
                    if (slot->Value == value) continue;
                    Apply(context, slot->Value, -1);
                    if (!value.Tiles) { Slots.erase(slot); continue; }
                    slot->Value = value;
                } else {
                    if (!value.Tiles) continue;
                    Slots.insert(slot, {id, value});
                }
                Apply(context, value, 1);
            }
        }
        EntityCount = entityCount;
        Changes.Clear();
        return true;
    }

    void RefreshGraphics(VMContext& context) {
        const auto refresh = [](VMEntity* entity) {
            if (auto* object = dynamic_cast<VMGameObject*>(entity)) object->RefreshLight();
        };
        if (GraphicsChanges.Rebuild) {
            VisualEventsTrace.GraphicsInputs += context.VM->Entities.size();
            for (auto* entity : context.VM->Entities) refresh(entity);
        } else {
            VisualEventsTrace.GraphicsInputs += GraphicsChanges.Count;
            for (const auto id : GraphicsChanges) refresh(context.VM->GetObjectById(id));
        }
        GraphicsChanges.Clear();
    }
};

void VMContext::MarkEnvironmentObject(int16_t objectId) noexcept {
    if(EnvironmentCache && EnvironmentCache->Changes)EnvironmentCache->Changes->Mark(objectId);
    if (PortableVisualCounts) {
        PortableVisualCounts->Changes.Mark(objectId);
        PortableVisualCounts->GraphicsChanges.Mark(objectId);
    }
}

void VMContext::InvalidateEnvironmentObjectInputs() noexcept {
    if(EnvironmentCache && EnvironmentCache->Changes)EnvironmentCache->Changes->Rebuild=true;
    if (PortableVisualCounts) {
        PortableVisualCounts->Changes.Rebuild = true;
        PortableVisualCounts->GraphicsChanges.Rebuild = true;
    }
}

bool VMContext::UpdateEnvironmentObjectsIncrementally() {
    constexpr size_t maxCacheBytes = 256 * 1024;
    const size_t count = VM && Architecture() ? VM->Entities.size() : 0;
    const size_t roomCount = EnvironmentRooms.size();
    const bool eventMode=UseEventEnvironmentObjects();
    const size_t eventBudget=eventMode?sizeof(EnvironmentObjectCache::Events):0;
    const size_t slotBudget=maxCacheBytes-eventBudget;
    if (roomCount > slotBudget / sizeof(EnvironmentObjectCache::Totals) ||
        count > (slotBudget - roomCount * sizeof(EnvironmentObjectCache::Totals)) / sizeof(EnvironmentObjectCache::Slot)) {
        EnvironmentCache.reset();
        ++EnvironmentTrace.Fallbacks;
        return false;
    }
    try {
        if (!EnvironmentCache) EnvironmentCache = std::make_unique<EnvironmentObjectCache>();
        auto& cache = *EnvironmentCache;
        const bool changedMode=bool(cache.Changes)!=eventMode;
        if(changedMode) {
            if(eventMode)cache.Changes=std::make_unique<EnvironmentObjectCache::Events>();
            else cache.Changes.reset();
        }
        const bool rebuild=changedMode || (cache.Changes && cache.Changes->Rebuild) ||
            cache.Geometry != VisualGeometryVersion || cache.Architecture != Architecture() ||
            cache.Rooms.size() != EnvironmentRooms.size();
        if (rebuild) {
            cache.Slots.clear();
            cache.Rooms.assign(EnvironmentRooms.size(), {});
            cache.Geometry = VisualGeometryVersion;
            cache.Architecture = Architecture();
            ++EnvironmentTrace.Resets;
        }
        // Allow amortized growth while keeping the optional workspace bounded.
        // Allocate before changing totals; shrinking subtracts the old tail.
        const size_t maxSlots = (slotBudget - roomCount * sizeof(EnvironmentObjectCache::Totals)) /
                                sizeof(EnvironmentObjectCache::Slot);
        if (count > cache.Slots.capacity()) {
            const size_t desired = std::max(count, cache.Slots.capacity() + cache.Slots.capacity() / 2);
            cache.Slots.reserve(std::min(maxSlots, desired));
        }
        const auto update=[&](EnvironmentObjectCache::Slot& slot,VMEntity* entity) {
            const auto key = EnvironmentObjectCache::ReadKey(entity);
            if (key == slot.Value) return;
            ++EnvironmentTrace.Changed;
            cache.Apply(*this, slot, -1);
            slot.Value = key;
            slot.TileVisits = EnvironmentObjectCache::FindVisits(*this, key);
            cache.Apply(*this, slot, 1);
        };
        if(cache.Changes && !rebuild && VM) {
            auto& events=*cache.Changes;
            const auto byId=[](const auto& slot,int16_t id){return slot.ID<id;};
            // Remove retired IDs before inserting replacements so storage is
            // bounded even when many objects are replaced in one game tick.
            for(const auto id:events)if(!VM->GetObjectById(id)) {
                const auto slot=std::lower_bound(cache.Slots.begin(),cache.Slots.end(),id,byId);
                if(slot!=cache.Slots.end() && slot->ID==id) {
                    cache.Apply(*this,*slot,-1);
                    cache.Slots.erase(slot);
                }
            }
            for(const auto id:events)if(auto* entity=VM->GetObjectById(id)) {
                ++EnvironmentTrace.Slots;
                auto slot=std::lower_bound(cache.Slots.begin(),cache.Slots.end(),id,byId);
                if(slot==cache.Slots.end() || slot->ID!=id) {
                    if(cache.Slots.size()>=count) {EnvironmentCache.reset();++EnvironmentTrace.Fallbacks;return false;}
                    slot=cache.Slots.insert(slot,EnvironmentObjectCache::Slot{});
                    slot->ID=id;
                }
                update(*slot,entity);
            }
            events.Clear();
            if(cache.Slots.size()!=count) {EnvironmentCache.reset();++EnvironmentTrace.Fallbacks;return false;}
        } else {
            for (size_t i=count;i<cache.Slots.size();++i)cache.Apply(*this,cache.Slots[i],-1);
            cache.Slots.resize(count);
            EnvironmentTrace.Slots+=count;
            for(size_t i=0;i<count;++i) {
                auto* entity=VM->Entities[i];
                if(cache.Changes)cache.Slots[i].ID=entity?entity->ObjectID:0;
                update(cache.Slots[i],entity);
            }
            if(cache.Changes)cache.Changes->Clear();
        }
#if defined(__linux__) && !defined(__ANDROID__)
        // Diagnostic assertions independently read every live entity, so an
        // overlooked mutation cannot be disguised as a faster cache on PC.
        static const bool verify=[] {const auto* v=std::getenv("ODH_TS1_ENVIRONMENT_EVENTS_VERIFY");return v && std::strcmp(v,"1")==0;}();
        if(cache.Changes && verify) {
            EnvironmentObjectCache reference;
            reference.Rooms.resize(roomCount);
            for(size_t i=0;i<count;++i) {
                auto* entity=VM->Entities[i];
                EnvironmentObjectCache::Slot fresh;
                fresh.ID=entity?entity->ObjectID:0;
                fresh.Value=EnvironmentObjectCache::ReadKey(entity);
                fresh.TileVisits=EnvironmentObjectCache::FindVisits(*this,fresh.Value);
                const auto& cached=cache.Slots[i];
                if(cached.ID!=fresh.ID || !(cached.Value==fresh.Value) || cached.TileVisits!=fresh.TileVisits)
                    throw std::runtime_error("Environment notification missed a changed object");
                reference.Apply(*this,fresh,1);
            }
            for(size_t i=0;i<roomCount;++i) {
                const auto& a=reference.Rooms[i];const auto& b=cache.Rooms[i];
                if(a.Impact!=b.Impact || a.GoodObjects!=b.GoodObjects || a.WindowLight!=b.WindowLight ||
                    a.ArtificialLight!=b.ArtificialLight)
                    throw std::runtime_error("Environment event totals differ from a full refresh");
            }
        }
#endif
        const size_t bytes = cache.Slots.capacity() * sizeof(EnvironmentObjectCache::Slot) +
                             cache.Rooms.capacity() * sizeof(EnvironmentObjectCache::Totals)+eventBudget;
        if (bytes > maxCacheBytes) {
            EnvironmentCache.reset();
            ++EnvironmentTrace.Fallbacks;
            return false;
        }
        EnvironmentTrace.PeakBytes = std::max<uint64_t>(EnvironmentTrace.PeakBytes, bytes);
        if (cache.Publish(*this)) return true;
    } catch (const std::bad_alloc&) {
        // The normal full scan needs no retained workspace.
    }
    EnvironmentCache.reset();
    ++EnvironmentTrace.Fallbacks;
    return false;
}


// The complete engine requires both primitive tables. Keep these calls unresolved
// here so static-library linking must pull in their real implementations. Empty
// weak defaults silently discarded the tables and made missing opcodes succeed.

void VMContext::Architecture(std::unique_ptr<FSO::SimAntics::VMArchitecture> value) {
    if (_Arch != nullptr) _Arch->WallsChanged = nullptr;
    value->WallsChanged = [this](FSO::SimAntics::VMArchitecture* caller) { WallsChanged(caller); };
    _Arch = std::move(value);
}

VMContext::VMContext(FSO::LotView::World* world) : VMContext(world, nullptr) {}

VMContext::VMContext(FSO::LotView::World* world, VMContext* oldContext)
    : VMContext(world, oldContext, true) {}

VMContext::VMContext(FSO::LotView::World* world, VMContext* oldContext, bool consumeDebugSeed) {
    //oldContext is passed in case we need to inherit certain things, like the ambient sound player
    this->World = world;
    this->Clock.reset(new FSO::SimAntics::VMClock());
    this->SetToNextCache.reset(new VMSetToNextCache(this));
    this->ObjectQueries.reset(new VMObjectQueries(this));

    if (oldContext == nullptr) {
        this->Ambience = std::make_shared<Engine::VMAmbientSound>();
    } else {
        this->Ambience = oldContext->Ambience;
    }

    std::random_device rd;
    RandomSeed = ((uint64_t)rd() << 32) ^ (uint64_t)rd(); //when resuming state, this should be set.
    if (RandomSeed == 0) RandomSeed = 0x2545F4914F6CDD1DULL;
    _UsesDebugSeed = consumeDebugSeed && DebugSeed != 0;
    if (_UsesDebugSeed) RandomSeed = DebugSeed++ * 2654435761ULL + 1;
    TS1SimulationRandomSeed = RandomSeed;
    Clock->TicksPerMinute = 30; //1 minute per irl second

    // Primitive table (C# registers each primitive inline here; see README.md for the full opcode list).
    RegisterDefaultPrimitives(this);
    RegisterTS1ExpansionPrimitives(this); // TS1(sims): primitives/VMTS1Primitives.cpp (25 Alter Budget, 51 Manage Inventory, ...)
    if (Primitives[50] == nullptr) {
        auto reg = new VMPrimitiveRegistration(new Primitives::VMChangeActionString());
        reg->Opcode = 50;
        reg->Name = "change_action_string";
        reg->OperandModel = VMPrimitiveRegistration::Model<Primitives::VMChangeActionStringOperand>();
        AddPrimitive(reg);
    }
}

VMContext::~VMContext() {}

/// Returns a random number between 0 and less than the specified maximum.
uint64_t VMContext::DebugSeed = 0; // FIX(sims) QA

void VMContext::ReseedTS1RandomFromClock() {
    const auto timeSeed = [] {
        using namespace std::chrono;
        return static_cast<uint32_t>(duration_cast<milliseconds>(
            steady_clock::now().time_since_epoch()).count());
    };
    // The DVD reads the dispatcher seed first and then the shared seed.
    TS1SimulationRandomSeed = timeSeed();
    RandomSeed = timeSeed();
}

uint64_t VMContext::NextRandom(uint64_t max) {
    if (max == 0) return 0;
    if (VM && VM->TS1) {
        // The DVD substitutes owner+ac only for the manager's object sweep,
        // then restores the shared slot before clock/daily/UI callbacks. Keep
        // semantic fields stable so a nested save can capture both streams.
        auto& state = VM->EntityTickRunning() ? TS1SimulationRandomSeed : RandomSeed;
        return Common::TS1::RandomStep(state) % max;
    }
    RandomSeed ^= RandomSeed >> 12;
    RandomSeed ^= RandomSeed << 25;
    RandomSeed ^= RandomSeed >> 27;
    return (RandomSeed * (uint64_t)(2685821657736338717ULL)) % max;
}

void VMContext::WallsChanged(FSO::SimAntics::VMArchitecture* /*caller*/) {
    RegeneratePortalInfo();

    //TODO: this could get very slow! find a way to make this quicker.
    for (auto obj : VM->Entities) {
        if (dynamic_cast<VMAvatar*>(obj) != nullptr && obj->Thread != nullptr) {
            for (auto& frame : obj->Thread->Stack) {
                if (frame->IsRoutingFrame()) {
                    ((Engine::VMRoutingFrame*)frame.get())->InvalidateRoomRoute();
                }
            }
        }
    }
}

void VMContext::InvalidateTS1LiveRoutes() {
    for (auto* person : SetToNextCache->TS1Persons) {
        if (!person->Thread || person->Dead || person->GhostImage) continue;
        for (const auto& frame : person->Thread->Stack)
            if (frame && frame->IsRoutingFrame())
                static_cast<Engine::VMRoutingFrame&>(*frame).InvalidateTS1LiveRoute();
    }
}

ObjectComponent* VMContext::MakeObjectComponent(FSO::Content::GameObject* obj) {
    // if (UseWorld) return World.MakeObjectComponent(obj);
    return new ObjectComponent(obj);
}

bool VMContext::IsUserOutOfBounds(const LotTilePos& pos) {
    // TS1(sims): map_edit cheat: objects may go anywhere on the lot (street, sidewalk)
    if (_Arch->MapEdit) return pos.TileX() < 0 || pos.TileY() < 0 || pos.TileX() >= _Arch->Width || pos.TileY() >= _Arch->Height || pos.Level < 1 || pos.Level > _Arch->BuildableFloors;
    auto& fine = Architecture()->FineBuildableArea;
    if (!fine.empty()) {
        if (pos.TileX() < 0 || pos.TileX() >= _Arch->Width) return false;
        else if (pos.TileY() < 0 || pos.TileY() >= _Arch->Height) return false;
        else if (pos.Level < 1 || pos.Level > _Arch->BuildableFloors) return false;
        else {
            return !fine[pos.TileX() + pos.TileY() * _Arch->Width];
        }
    } else {
        auto area = Architecture()->BuildableArea;
        return (pos.TileX() < area.X || pos.TileY() < area.Y || pos.Level < 1 || pos.TileX() >= area.Right() || pos.TileY() >= area.Bottom() || pos.Level > _Arch->BuildableFloors);
    }
}

void VMContext::UpdateTSOBuildableArea() {
    //if (VM.TS1) return;
    VMBuildableAreaInfo::UpdateOverbudgetObjects(VM);
    auto lotSInfo = VM->TSOState()->Size;
    auto area = GetTSOBuildableArea(lotSInfo);
    Architecture()->UpdateBuildableArea(area, ((lotSInfo >> 8) & 255) + 2);
}

st::Rectangle VMContext::GetTSOBuildableArea(int32_t lotSInfo) {
    if (Architecture() == nullptr) return st::Rectangle();
    //note: sync on this DOES matter as the OOB check performs on some primitives, and objects are double checked before placement.

    auto lotSize = lotSInfo & 255;
    auto lotDir = (lotSInfo >> 16);

    auto dim = VMBuildableAreaInfo::BuildableSizes[std::min<int32_t>(10, lotSize)];

    //need to rotate the lot dir towards the road. bit weird cos we're rotating a rectangle

    float w = (float)Architecture()->Width;
    float h = (float)Architecture()->Height;
    st::Vector2 corners[4] = {
        st::Vector2(6, 6), // top, default orientation
        st::Vector2(w - 7, 6), // right
        st::Vector2(w - 7, h - 7), // bottom
        st::Vector2(6, h - 7) // left
    };
    st::Vector2 perpIncrease[4] = {
        st::Vector2(0, -1), //bottom left road side
        st::Vector2(-1, 0),
        st::Vector2(0, -1),
        st::Vector2(-1, 0)
    };

    //rotation 0: move perp from closer point to top bottom -> left (90 degree ccw of perp)
    //rotation 1: choose closer pt to top left->top (90 degree ccw of perp)
    //rotation 2: choose closer pt to top top->right (90 degree cw of perp)

    auto pt1 = corners[(lotDir + 2) % 4];
    auto pt2 = corners[(lotDir + 3) % 4];

    auto ctr = (pt1 + pt2) / 2;
    auto lotBase = ctr + perpIncrease[((3 - lotDir) % 4 + 4) % 4] * (float)dim / 2;
    if (lotDir == 0 || lotDir == 3) lotBase += perpIncrease[lotDir] * (float)(dim);

    return st::Rectangle((int)lotBase.X, (int)lotBase.Y, dim, dim);
}

static Common::TS1::SpatialEmitter SpatialSource(VMContext& ctx, VMEntity* entity);

void VMContext::RegeneratePortalInfo() {
    RoomInfo.assign(Architecture()->RoomData.size(), VMRoomInfo());
    for (size_t i = 0; i < RoomInfo.size(); i++) {
        RoomInfo[i].Entities.clear();
        RoomInfo[i].Portals.clear();
        RoomInfo[i].Room = Architecture()->RoomData[i];
        // TS1(sims): FreeSO keys a room's lighting and room score by its "light base room" (the first of a group
        // of rooms joined by open divisions). This port does not group rooms, so every room is its own base. FreeSims
        // left it 0, so GetRoomScore always returned room 0's score (0): the Room motive was always 0.
        RoomInfo[i].Room.LightBaseRoom = (uint16_t)i;
        RoomInfo[i].Light = RoomLighting();
    }

    for (auto obj : VM->Entities) {
        auto room = GetObjectRoom(obj);
        VM::AddToObjList(RoomInfo[room].Entities, obj);
        if (obj->EntryPoints[15].ActionFunction != 0) { //portal object
            AddRoomPortal(obj, room);
        }
        obj->SetRoom(room);
    }

    RebuildEnvironmentGeometry();
    EnvironmentPeriod = -1;
    EnvironmentObjectsDirty = true;
    for (uint16_t i = 0; i < RoomInfo.size(); i++) {
        RefreshLighting(i, i == (RoomInfo.size() - 1));
    }
    if (VM && VM->TS1) {
        // F0 updates every object's Room29 after the new flood, before the
        // synchronous manager pass. Preserve head/lifetime history; only the
        // canonical room identity changes through a split or merge.
        for (auto* entity : VM->Entities) {
            const auto found = SpatialPlacements.find(entity);
            if (found != SpatialPlacements.end()) found->second.Room = SpatialSource(*this, entity).ObjectRoom;
        }
        FlushSpatialLighting();
    }
    if (VM::UseWorld() && World != nullptr) World->InvalidateZoom();
}

void VMContext::RefreshLighting(uint16_t room, bool commit) {
    if (RoomInfo.empty() || room >= RoomInfo.size()) return;
    auto& info = RoomInfo[room];
    info.Light.AmbientLight = 0;
    info.Light.OutsideLight = 0;
    if (info.Room.IsOutside) {
        info.Light.OutsideLight = 100;
    } else {
        float areaScale = std::max(1.0f, info.Room.Area / 100.0f);
        for (auto ent : info.Entities) {
            auto flags2 = (VMEntityFlags2)ent->GetValue(VMStackObjectVariable::FlagField2);
            auto cont = ent->GetValue(VMStackObjectVariable::LightingContribution);
            if (cont > 0) {
                if ((flags2 & (VMEntityFlags2::ArchitectualWindow | VMEntityFlags2::ArchitectualDoor)) > 0)
                    info.Light.OutsideLight += (uint16_t)std::min(100.0f, cont / areaScale);
                else
                    info.Light.AmbientLight += (uint16_t)std::min(100.0f, cont / areaScale);
            }
        }
        if (info.Light.OutsideLight > 100) info.Light.OutsideLight = 100;
    }

    RefreshRoomScore(room); // TS1(sims): FreeSO computes the room score with the lighting

    if (commit && UseWorld && Blueprint != nullptr) {
        Blueprint->Light.resize(RoomInfo.size());
        for (size_t i = 0; i < RoomInfo.size(); i++) {
            Blueprint->Light[i] = RoomInfo[i].Light;
        }
        Blueprint->Damage.push_back(BlueprintDamage(BlueprintDamageType::LIGHTING_CHANGED));
    }
}

// Legacy non-TS1 consumer retains its existing visual-room score. TS1 uses the
// separately cached original environment partitions, never native room aliases.
void VMContext::RefreshRoomScore(uint16_t room) {
    VisualLightingDirty = true;
    EnvironmentObjectsDirty = true;
    if (VM && VM->TS1) return;
    if (RoomInfo.empty() || room == 0 || room >= RoomInfo.size()) return;
    room = RoomInfo[room].Room.LightBaseRoom;
    if (room >= RoomInfo.size()) return;
    auto& info = RoomInfo[room];
    int32_t roomScore = 0;
    for (auto ent : info.Entities) {
        auto roomImpact = ent->GetValue(VMStackObjectVariable::RoomImpact);
        if (roomImpact != 0) roomScore += roomImpact;
    }
    float areaRScale = std::max(1.0f, info.Room.Area / 12.0f);
    if (info.Room.IsOutside) areaRScale = 30;
    roomScore = (int16_t)(roomScore / areaRScale);
    roomScore -= (info.Room.IsOutside) ? 15 : 10;
    info.Light.RoomScore = (int16_t)std::min<int32_t>(100, std::max<int32_t>(-100, roomScore));
}

void VMContext::RefreshEnvironmentScores() {
    const int period = Clock ? Clock->TimeOfDay() : 0;
    if (!EnvironmentObjectsDirty && period == EnvironmentPeriod) return;
#if defined(__vita__)
    Common::VitaLotTrace::PhaseTimer refreshTimer(EnvironmentTrace.RefreshTime);
    if (Common::VitaLotTrace::Enabled) ++EnvironmentTrace.Refreshes;
#endif
    ++EnvironmentScoreRefreshes;
    if (EnvironmentObjectsDirty) {
#if defined(__vita__)
        Common::VitaLotTrace::PhaseTimer scanTimer(EnvironmentTrace.ScanTime);
        if (Common::VitaLotTrace::Enabled) ++EnvironmentTrace.Scans;
#endif
        ++EnvironmentObjectPasses;
        const bool incremental=VM && VM->TS1 && UseIncrementalEnvironmentObjects();
        if (!incremental) EnvironmentCache.reset();
        if (!incremental || !UpdateEnvironmentObjectsIncrementally()) {
            for (auto& room : EnvironmentRooms) {
                auto& input = room.Environment;
                input.RoomImpact = input.WindowLight = input.ArtificialLight = input.GoodObjectCount = 0;
            }
            auto architecture = Architecture();
            // One entity pass per coalesced invalidation; no geometry scans per actor.
            if (VM && architecture) for (auto ent : VM->Entities) {
                if (!ent || ent->Dead || ent->GetValue(VMStackObjectVariable::Hidden) != 0 ||
                    ent->GetValue(VMStackObjectVariable::Room) < 0) continue;
                const auto pos = ent->Position();
                if (GetEnvironmentRoomAt(pos) < 0 || pos.Level < 1 ||
                    size_t(pos.Level) > EnvironmentTileRooms.size()) continue;
                const auto& tiles = EnvironmentTileRooms[pos.Level - 1];
                const auto entries = tiles.find(pos.TileY() * architecture->Width + pos.TileX());
                if (entries == tiles.end()) continue;
                // The PC scans every object at a visited coordinate. A split tile
                // can contribute to both adjacent environment rooms.
                for (const auto& entry : entries->second) {
                    const auto id = entry.first;
                    if (id == 0 || id >= EnvironmentRooms.size()) continue;
                    auto& room = EnvironmentRooms[id];
                    const int32_t weight = int32_t(entry.second);
                    auto& input = room.Environment;
                    const auto impact = ent->GetValue(VMStackObjectVariable::RoomImpact);
                    if (!room.Outside || impact < 0) input.RoomImpact += impact * weight;
                    if (impact >= 0) input.GoodObjectCount += weight;
                    if ((uint16_t(ent->GetValue(VMStackObjectVariable::FlagField2)) & 0x400) != 0 &&
                        pos.TileX() > 0 && pos.TileY() > 0 && pos.TileX() < architecture->Width - 1 &&
                        pos.TileY() < architecture->Height - 1) {
                        const auto light = ent->GetValue(VMStackObjectVariable::LightingContribution);
                        if (ent->Object->OBJ->ObjectType == OBJDType::Portal) input.WindowLight += light * weight;
                        else input.ArtificialLight += light * weight;
                    }
                }
            }
        }
    }
    const Common::TS1::EnvironmentTunings defaults;
    auto content = Content::Content::Get();
    auto provider = content ? content->WorldObjectGlobals.get() : nullptr;
    if (provider) provider->InitCurves();
    const auto& tuning = provider ? provider->Environment : defaults;
    float outdoorSum = 0;
    for (size_t id = 1; id < EnvironmentRooms.size(); ++id) {
        auto& room = EnvironmentRooms[id];
        const auto result = Common::TS1::EvaluateEnvironment(room.Environment, tuning, room.Outside,
            Common::TS1::EnvironmentDaylight(period));
        room.Score = result.Score; room.LightFactor = result.LightFactor;
        if (room.Outside) outdoorSum += room.Score;
    }
    OutdoorEnvironmentScore = Common::TS1::EvaluateOutdoorEnvironment(outdoorSum, tuning, period);
    EnvironmentPeriod = period;
    EnvironmentObjectsDirty = false;
}

void VMContext::ScanVisualCounts(VisualCounts& counts, bool refreshGraphics, bool verifyGraphics) {
    auto& [people, lamps] = counts;
    people.fill(0);
    lamps.fill(0);
    const auto* arch = Architecture();
    for (auto* ent : VM->Entities) {
        if (refreshGraphics) if (auto* object = dynamic_cast<VMGameObject*>(ent)) {
            const auto before = verifyGraphics && object->WorldUI ? object->WorldUI->Room : 0;
            object->RefreshLight();
            if (verifyGraphics && object->WorldUI && before != object->WorldUI->Room)
                throw std::runtime_error("Visual object lighting event was missed");
        }
        if (!ent || ent->Dead || !ent->Object || !ent->Object->OBJ ||
            ent->GetValue(VMStackObjectVariable::Hidden) != 0 || ent->GetValue(VMStackObjectVariable::Room) < 0) continue;
        const auto pos = ent->Position();
        if (pos.Level < 1 || size_t(pos.Level) > EnvironmentTileRooms.size()) continue;
        if (pos.TileX() < 0 || pos.TileY() < 0 || pos.TileX() >= arch->Width || pos.TileY() >= arch->Height) continue;
        const auto& tiles = EnvironmentTileRooms[pos.Level - 1];
        const auto found = tiles.find(pos.TileY() * arch->Width + pos.TileX());
        if (found == tiles.end()) continue;
        const auto type = ent->Object->OBJ->ObjectType;
        const bool valid = pos.TileX() > 0 && pos.TileY() > 0 && pos.TileX() < arch->Width - 1 && pos.TileY() < arch->Height - 1;
        for (const auto& visit : found->second) {
            const auto id = EnvironmentRooms[visit.first].CanonicalID;
            if (type == OBJDType::Person) people[id] += int(visit.second);
            if (valid && type != OBJDType::Portal &&
                (uint16_t(ent->GetValue(VMStackObjectVariable::FlagField2)) & 0x400)) lamps[id] += int(visit.second);
        }
    }
}

const VMContext::VisualCounts& VMContext::CollectVisualCounts(bool refreshGraphics) {
    if (VM->TS1 && UsePortableVisualEvents()) {
        try {
            if (!PortableVisualCounts) PortableVisualCounts = std::make_unique<VisualCountCache>();
            auto& cache = *PortableVisualCounts;
            if (cache.Update(*this)) {
                ++VisualEventsTrace.Collects;
                if (refreshGraphics) cache.RefreshGraphics(*this);
                if (VerifyPortableVisualEvents()) {
                    if (!VisualCountScratch) VisualCountScratch = std::make_unique<VisualCounts>();
                    ScanVisualCounts(*VisualCountScratch, refreshGraphics, refreshGraphics);
                    if (VisualCountScratch->People != cache.Counts.People || VisualCountScratch->Lamps != cache.Counts.Lamps)
                        throw std::runtime_error("Visual occupancy events differ from the full object scan");
                }
                return cache.Counts;
            }
        } catch (const std::bad_alloc&) {
            // The ordinary scan can run without the retained event workspace.
        }
        ++VisualEventsTrace.Fallbacks;
    }
    PortableVisualCounts.reset();
    if (!VisualCountScratch) VisualCountScratch = std::make_unique<VisualCounts>();
    ScanVisualCounts(*VisualCountScratch, refreshGraphics);
    return *VisualCountScratch;
}

void VMContext::ObserveVisualActor(VMEntity* entity, bool removing) {
    auto* actor = dynamic_cast<VMAvatar*>(entity);
    if (!actor || (!removing && actor->Dead) || !VM || !VM->TS1 || !Blueprint || !Architecture()) return;
    const int env = removing ? -5 : GetEnvironmentRoomAt(actor->Position());
    const int room = env > 0 ? int(EnvironmentRooms[size_t(env)].CanonicalID) : -5;
    const bool human = actor->GetPersonData(VMPersonDataVariable::Gender) < 2;
    auto& previous = VisualActorRooms[actor];
    const int old = previous.Room;
    previous = {room, human};
    if (old != room) VisualLightingDirty = true;
    if (old == room || !human) return;
    // Observe at the actor tick boundary. Several VM ticks may happen before
    // one draw; publication must not erase an intermediate visit to a pet room.
    RefreshEnvironmentScores();
    const auto& [people, lamps] = CollectVisualCounts();
    const auto setOverhead = [&](int id, bool value) {
        if (id < 0 || VisualRoomFlags[size_t(id)] != 0 || bool(VisualOverhead[size_t(id)]) == value) return;
        VisualOverhead[size_t(id)] = value;
        for (auto& record : EnvironmentRooms) if (record.Story && record.CanonicalID == id) {
            // The original setter tests the last manager collection, not a
            // newly counted render snapshot. Keep source events independent.
            if (record.SpatialLamps == 0 && record.SpatialLightFactor < .8f) SpatialSchedule.Mark(id);
            if (lamps[size_t(id)] == 0 && record.LightFactor < .8f) {
                record.VisualEventByte = Common::TS1::VisualByte(value ? .8f : record.LightFactor);
                record.VisualEventScoreVersion = EnvironmentScoreRefreshes;
            }
            break;
        }
    };
    if (old >= 0 && people[size_t(old)] == 0) setOverhead(old, false);
    if (room >= 0) setOverhead(room, true);
    VisualLightingDirty = true;
}

void VMContext::RemoveVisualActor(VMEntity* entity) {
    ObserveVisualActor(entity, true);
    VisualActorRooms.erase(entity);
    VisualLightingDirty = true;
}

static Common::TS1::SpatialEmitter SpatialSource(VMContext& ctx, VMEntity* entity) {
    Common::TS1::SpatialEmitter result;
    const auto pos = entity->Position();
    result.Position = {pos.TileX(), pos.TileY(), pos.Level};
    const auto env = ctx.GetEnvironmentRoomAt(pos);
    result.ObjectRoom = entity->GetValue(VMStackObjectVariable::Room) >= 0 && env > 0 && size_t(env) < ctx.EnvironmentRooms.size() ?
        int16_t(ctx.EnvironmentRooms[size_t(env)].CanonicalID) : int16_t(-5);
    result.Hidden = entity->GetValue(VMStackObjectVariable::Hidden);
    result.SourceMode = entity->GetValue(VMStackObjectVariable::LightSource);
    result.Contribution = entity->GetValue(VMStackObjectVariable::LightingContribution);
    result.Flags2 = uint16_t(entity->GetValue(VMStackObjectVariable::FlagField2));
    return result;
}

void VMContext::SetLightSourceHeld(VMEntity* entity, bool held) {
    if (!VM || !VM->TS1 || !entity) return;
    const auto existing = std::find(HeldLightSources.begin(), HeldLightSources.end(), entity);
    if (held) {
        if (existing != HeldLightSources.end() || entity->GhostImage) return;
        const auto source = SpatialSource(*this, entity);
        if (source.SourceMode != 1 && !(source.Flags2 & 0x400)) return;
        HeldLightSources.push_back(entity);
    } else {
        if (existing == HeldLightSources.end()) return;
        HeldLightSources.erase(existing);
    }
    VisualLightingDirty = true;
}

void VMContext::RefreshSpatialRoom(VMEntity* entity) {
    if (!VM || !VM->TS1 || !entity || entity->GetValue(VMStackObjectVariable::Room) < 0) return;
    const auto env = GetEnvironmentRoomAt(entity->Position());
    if (env > 0 && size_t(env) < EnvironmentRooms.size()) SpatialSchedule.Mark(EnvironmentRooms[size_t(env)].CanonicalID);
}

void VMContext::RefreshSpatialObject(VMEntity* entity) {
    // F2 resolves the object's current room and immediately broadcasts F1.
    RefreshSpatialRoom(entity);
}

void VMContext::ObserveSpatialPeriod() {
    if (!VM || !VM->TS1 || !Architecture()) return;
    const int period = Clock ? Clock->TimeOfDay() : 0;
    if (SpatialPeriod == period) return;
    SpatialPeriod = period;
    for (const auto& room : EnvironmentRooms) if (room.Story) SpatialSchedule.Mark(room.CanonicalID);
    // 00416050 DD is followed immediately by 0046716c. Do not lose A->B->A
    // phase transitions when multiple simulation ticks precede a single draw.
    FlushSpatialLighting();
}

template<typename Visit>
static void VisitRoomObjects(VMContext& ctx, const Model::VMEnvironmentRoom& room,
                            std::vector<VMEntity*>& pending, Visit visit) {
    const auto& heads = ctx.SpatialTileHeads[room.Story - 1];
    for (const auto tile : room.SpatialTileOrder) {
        if (tile < 0 || size_t(tile) >= heads.size()) continue;
        auto* root = ctx.VM->GetObjectById(heads[size_t(tile)]);
        if (!root) continue;
        pending.clear();
        pending.push_back(root);
        size_t remaining = ctx.VM->Entities.size() + 1;
        while (!pending.empty() && remaining--) {
            auto* entity = pending.back();
            pending.pop_back();
            if (!entity || entity->Dead) continue;
            visit(entity);
            // 0043f371/0043f3b9: root followed by ascending-slot preorder DFS.
            for (int slot = int(ctx.TS1SourceVectorExtent(entity)) - 1; slot >= 0; --slot)
                if (auto* child = ctx.TS1SourceSlot(entity,slot)) pending.push_back(child);
        }
    }
}

static void AppendAvatarLampAnchor(VMContext& ctx, const Common::TS1::SpatialEmitter& source,
                                  LotTilePos position, std::vector<Common::TS1::AvatarLampAnchor>& lamps) {
    if (lamps.size() >= 6 || source.Hidden || source.ObjectRoom < 0 || !(source.Flags2 & 0x400) ||
        !source.Contribution || source.SourceMode != 1 || !ctx.SpatialLights.Interior(source.Position)) return;
    Common::TS1::AvatarLampAnchor light;
    light.FixedX = position.x;
    light.FixedY = position.y;
    lamps.push_back(light);
}

void VMContext::FlushSpatialLighting() {
    if (!VM || !VM->TS1 || !Architecture() || !SpatialSchedule.StoryMask) return;
    RefreshEnvironmentScores(); // independent existing logical-score cache
    const auto* arch = Architecture();
    Common::TS1::SpatialRoomMapView map{arch->Width, arch->Height, &EnvironmentMaps, &SpatialCanonicalIds};
    std::vector<uint16_t> ordered;
    SpatialRoomIndices.resize(VisualOverhead.size());
    for (size_t i = 1; i < EnvironmentRooms.size(); ++i) {
        const auto id = EnvironmentRooms[i].CanonicalID;
        ordered.push_back(id); SpatialRoomIndices[id] = i;
    }
    std::sort(ordered.begin(), ordered.end());
    // Allocate before consuming any dirty bit or mutating source cells. Reuse
    // this bounded DFS workspace across occupied visits, rather than allocate
    // once per tile during a partially completed collection.
    std::vector<VMEntity*> pending;
    pending.reserve(VM->Entities.size() + 1);
    ++SpatialCollectorPasses;
    SpatialSchedule.Flush(ordered, [&](uint16_t id) {
        auto& room = EnvironmentRooms[SpatialRoomIndices[id]];
        // 00466d14 snapshots BEFORE resetting counters. Overhead can have
        // changed since the last collection, so caching the old effective
        // result would introduce an extra F1 and alter future source order.
        const float previousFactor = Common::TS1::DirectVisualFactor(room.SpatialLightFactor,
            room.SpatialPool, VisualOverhead[id], room.SpatialLamps, room.SpatialPeople);
        const bool collectActorLamps = Blueprint && Blueprint->AvatarLight.Active;
        if (collectActorLamps) room.AvatarLampAnchors.clear();
        int people = 0, lamps = 0, objects = 0;
        VisitRoomObjects(*this, room, pending, [&](VMEntity* entity) {
            const auto source = SpatialSource(*this, entity);
            ++SpatialObjectVisits;
            if (!source.Hidden && source.ObjectRoom >= 0 && entity->Object && entity->Object->OBJ) {
                ++objects;
                const auto type = entity->Object->OBJ->ObjectType;
                if (type == OBJDType::Person) ++people;
                if ((source.Flags2 & 0x400) && SpatialLights.Interior(source.Position) && type != OBJDType::Portal) ++lamps;
            }
            if (collectActorLamps) AppendAvatarLampAnchor(*this, source, entity->Position(), room.AvatarLampAnchors);
            SpatialLights.CollectVisit(source, map);
        });
        const float factor = Common::TS1::DirectVisualFactor(room.LightFactor, room.Pool,
            VisualOverhead[id], lamps, people);
        room.SpatialLightFactor = room.LightFactor; room.SpatialPool = room.Pool;
        room.SpatialLamps = lamps; room.SpatialPeople = people;
        room.SpatialObjects = objects;
        if (previousFactor != factor) SpatialSchedule.Mark(id); // synchronous original changed-factor F1
    });
    SpatialSnapshotDirty = true;
}

void VMContext::RemoveSpatialEntity(VMEntity* entity) {
    SetLightSourceHeld(entity, false);
    // Normal removal already ran PrePositionChange. The fallback is for direct
    // RemoveEntity users, without inventing a second duplicate-pair erasure.
    const auto found = SpatialPlacements.find(entity);
    if (found != SpatialPlacements.end() && found->second.Registered) {
        const auto source = SpatialSource(*this, entity);
        SpatialLights.Unregister(source);
        if (source.Flags2 & 0x400) RefreshSpatialObject(entity);
        SpatialSnapshotDirty = true;
    }
    if(VM && VM->TS1 && !TS1HierarchyPublication && entity && TS1HierarchyNodes.count(entity->ObjectID)) {
        auto* parent=TS1SourceParent(entity);
        const int slot=entity->ObjectData[int(VMStackObjectVariable::SlotHierNumber)];
        bool attached=parent && slot>=0 && size_t(slot)<TS1SourceVectorExtent(parent) && TS1SourceSlot(parent,slot)==entity;
        const auto p=entity->Position();
        if(!parent && p.Level>=1 && p.Level<=2 && p.TileX()>=0 && p.TileY()>=0 &&
            Architecture() && p.TileX()<Architecture()->Width && p.TileY()<Architecture()->Height) {
            const size_t cell=size_t(p.TileY())*Architecture()->Width+p.TileX();
            attached=cell<SpatialTileHeads[p.Level-1].size() && SpatialTileHeads[p.Level-1][cell]==entity->ObjectID;
        }
        // A direct RemoveEntity still unlinks its actual source membership.
        // Normal PrePositionChange already lifted its successor; do not clear
        // that successor's head a second time.
        if(attached)TS1RemovePlacement(entity);
    }
    InvalidateRoofObject(entity);
    // 0044127f captures old room before removing and sends F3 afterward,
    // including the normal path that has already unregistered its placement.
    if (found != SpatialPlacements.end() && entity->GetValue(VMStackObjectVariable::RoomImpact) != 0)
        SpatialSchedule.Mark(found->second.Room);
    SpatialPlacements.erase(entity);
}

Common::TS1::VisualLighting VMContext::BuildPictureVisualLighting(int period) {
    if (period < 0 || period > 3) throw std::invalid_argument("Invalid picture lighting period");
    if (!Blueprint || !Architecture()) return {};
    // PrepareVisualLighting must settle the actual live period before this
    // detached snapshot. Picture capture never changes the simulation's clock,
    // room scores, event bytes, occupancy history or refresh counters.
    auto visual = Blueprint->VisualLight;
    if (!HeldLightSources.empty() && visual.SpatialMaps != SpatialLights.Maps) {
        visual.SpatialMaps = SpatialLights.Maps;
        ++visual.SpatialGeneration;
    }
    visual.Period=period;
    if (!visual.Enabled || !VM || !VM->TS1) return visual;
    const Common::TS1::EnvironmentTunings defaults;
    const auto content = Content::Content::Get();
    const auto provider = content ? content->WorldObjectGlobals.get() : nullptr;
    const auto& tuning = provider ? provider->Environment : defaults;
    const auto& [people, lamps] = CollectVisualCounts();
    visual.Tones.assign(EnvironmentRooms.size()*2,0);
    visual.Intensities.assign(EnvironmentRooms.size()*2,0);
    visual.Grid.assign(size_t(2)*visual.Width*visual.Height,0);
    visual.JunctionAmbientTone=32;
    for (size_t i=1;i<EnvironmentRooms.size();++i) {
        const auto& room=EnvironmentRooms[i];
        const auto light=Common::TS1::EvaluateEnvironment(room.Environment,tuning,room.Outside,
            Common::TS1::EnvironmentDaylight(period)).LightFactor;
        const auto id=room.CanonicalID;
        const auto direct=Common::TS1::DirectVisualFactor(light,room.Pool,
            VisualOverhead[id],lamps[id],people[id]);
        const auto byte=Common::TS1::VisualByte(room.Outside?light:direct);
        constexpr float inv255=1.0f/255.0f;
        visual.Tones[i*2]=Common::TS1::VisualTone(float(byte*inv255),period);
        visual.Tones[i*2+1]=Common::TS1::VisualTone(direct,period);
        if (room.Story == 1 && id == 0) visual.JunctionAmbientTone = visual.Tones[i*2+1];
        visual.Intensities[i*2]=Common::TS1::VisualIntensity(float(byte*inv255),period);
        visual.Intensities[i*2+1]=Common::TS1::VisualIntensity(direct,period);
        for (const auto& tile:room.EnvironmentTileVisits)
            visual.Grid[size_t(room.Story-1)*visual.Width*visual.Height+size_t(tile.first)]=byte;
    }
    visual.Period=period;
    // A different renderer snapshot must not inherit a token for cached pixels
    // with different colors. Capture restores the original snapshot and tokens.
    ++visual.Generation;
    ++visual.IntensityGeneration;
    return visual;
}

static uint8_t AuthoredShadowPattern(OBJD& definition) {
    if (definition.MasterID == 0) return uint8_t(definition.Shadow);
    if (!definition.ChunkParent || definition.SubIndex == -1) return 0;
    const int x = int8_t(uint16_t(definition.SubIndex) >> 8);
    const int y = uint16_t(definition.SubIndex) & 0xff;
    // Relative offsets in the source definition's own axes, before any turn.
    static constexpr int neighbors[8][2] = {
        {0, -1}, {-1, 0}, {0, 1}, {1, 0}, {-1, -1}, {-1, 1}, {1, 1}, {1, -1}
    };
    const auto parts = definition.ChunkParent->List<OBJD>();
    uint8_t pattern = 0;
    for (unsigned bit = 0; bit < 8; ++bit) {
        const int nx = x + neighbors[bit][0], ny = y + neighbors[bit][1];
        if (nx < 0 || ny < 0) continue;
        for (const auto* part : parts) {
            if (part->MasterID != definition.MasterID || part->LevelOffset != 0 ||
                uint16_t(part->SubIndex) != ((nx << 8) | ny)) continue;
            if (part->Shadow != 0xffff) pattern |= uint8_t(1u << bit);
            break;
        }
    }
    return Common::TS1::ObjectShadowMaskCache::IsProceduralPattern(pattern) ? pattern : 0;
}

void VMContext::PrepareObjectShadows() {
    if (!Blueprint->CollectObjectShadows || !ObjectShadowsDirty) return;
    auto* architecture = Architecture();
    std::vector<FSO::LotView::Model::Blueprint::ObjectShadowCaster> casters;
    for (size_t story = 0; story < SpatialTileHeads.size(); ++story) {
        const auto& heads = SpatialTileHeads[story];
        for (size_t tile = 0; tile < heads.size(); ++tile) {
            const int x = int(tile % architecture->Width);
            const int y = int(tile / architecture->Width);
            auto* object = VM->GetObjectById(heads[tile]);
            size_t remaining = VM->Entities.size() + 1;
            for (; object && remaining--; object = TS1SourceSlot(object, 0)) {
                auto* definition = object->Object ? object->Object->OBJ : nullptr;
                if (!definition || object->Dead || object->GhostImage ||
                    object->GetValue(VMStackObjectVariable::Hidden) ||
                    (object->GetValue(VMStackObjectVariable::Flags) & 4) ||
                    definition->ObjectType == OBJDType::Person || definition->ObjectType == OBJDType::Cursor ||
                    definition->Shadow == 0xffff) continue;
                // The first eligible tile-chain member wins in the DVD.
                const auto direction = unsigned(object->Direction());
                unsigned facing = 0;
                while (facing < 7 && !(direction & (1u << facing))) ++facing;
                casters.push_back({x, y, int(story + 1),
                    Common::TS1::RotateObjectShadowPattern(AuthoredShadowPattern(*definition), facing / 2),
                    int16_t(definition->ShadowBrightness)});
                break;
            }
        }
    }
    if (Blueprint->ObjectShadows != casters) {
        Blueprint->ObjectShadows.swap(casters);
        ++Blueprint->ObjectShadowRevision;
    }
    ObjectShadowsDirty = false;
}

void VMContext::PrepareVisualLighting() {
    if (!VM || !VM->TS1 || !Blueprint || !Architecture()) return;
    PrepareObjectShadows();
    PrepareRoofGeometry();
    ObserveSpatialPeriod();
    FlushSpatialLighting();
    const int period = Clock ? Clock->TimeOfDay() : 0;
    if (!VisualLightingDirty && !EnvironmentObjectsDirty && !SpatialSnapshotDirty && VisualLightingPeriod == period) return;
    RefreshEnvironmentScores();
    ++VisualLightingRefreshes;
    const auto* arch = Architecture();
    if (!Blueprint->VisualLight.Enabled) {
        for (auto* ent : VM->Entities) ObserveVisualActor(ent);
        FlushSpatialLighting(); // bootstrap actor F1 belongs before this snapshot
    }
    const auto& [people, lamps] = CollectVisualCounts(true);
    for (size_t i = 1; i < EnvironmentRooms.size(); ++i) {
        auto& room = EnvironmentRooms[i];
        const auto id = room.CanonicalID;
        if (VisualScoreVersion != EnvironmentScoreRefreshes || room.VisualPeople != people[id] ||
            room.VisualLamps != lamps[id] || room.VisualInputLight != room.LightFactor) {
            const float direct = Common::TS1::DirectVisualFactor(room.LightFactor, room.Pool,
                VisualOverhead[id], lamps[id], people[id]);
            room.VisualMapByte = Common::TS1::VisualByte(room.Outside ? room.LightFactor : direct);
            room.VisualPeople = people[id]; room.VisualLamps = lamps[id]; room.VisualInputLight = room.LightFactor;
        }
    }
    for (auto& record : EnvironmentRooms)
        if (record.VisualEventByte >= 0 && record.VisualEventScoreVersion == EnvironmentScoreRefreshes)
            record.VisualMapByte = uint8_t(record.VisualEventByte);
    auto& visual = Blueprint->VisualLight;
    const bool wasEnabled = visual.Enabled;
    const bool periodChanged = visual.Period != period;
    const bool geometryChanged = visual.GeometryGeneration != VisualGeometryVersion;
    auto& avatarLight = Blueprint->AvatarLight;
    if (avatarLight.Active && !avatarLight.ResourceAttempted) {
        avatarLight.ResourceAttempted = true;
        if (auto* content = Content::Content::Get()) {
            const auto path = content->SimsCompleteDir + "/GameData/Lights/stdlight.lgt";
            if (auto* file = std::fopen(path.c_str(), "rb")) {
                std::array<uint8_t, 8 + 5 * 76> bytes{};
                const auto count = std::fread(bytes.data(), 1, bytes.size(), file);
                std::fclose(file);
                avatarLight.ResourceReady = Common::TS1::ReadAvatarLightResource(
                    {bytes.begin(), bytes.begin() + count}, avatarLight.SharedLights);
            }
        }
    }
    if (avatarLight.ResourceReady) {
        if (avatarLight.Generation == 0 || geometryChanged) {
            std::vector<VMEntity*> pending;
            pending.reserve(VM->Entities.size() + 1);
            for (size_t i = 1; i < EnvironmentRooms.size(); ++i) {
                auto& room = EnvironmentRooms[i];
                room.AvatarLampAnchors.clear();
                VisitRoomObjects(*this, room, pending, [&](VMEntity* entity) {
                    AppendAvatarLampAnchor(*this, SpatialSource(*this, entity), entity->Position(), room.AvatarLampAnchors);
                });
            }
        }
        avatarLight.Terrain = arch->Terrain.get();
        avatarLight.Rooms.resize(EnvironmentRooms.size());
        avatarLight.Factors.resize(EnvironmentRooms.size() * 2);
        ++avatarLight.Generation;
    }
    std::vector<std::vector<uint32_t>> maps;
    if (geometryChanged) maps.assign(EnvironmentMaps.begin(), EnvironmentMaps.begin() + std::min<size_t>(2, EnvironmentMaps.size()));
    if (EnvironmentRooms.size() * 2 > Common::TS1::VisualLighting::JunctionKey - Common::TS1::VisualLighting::FirstKey ||
        Blueprint->Light.size() >= Common::TS1::VisualLighting::FirstKey)
        throw std::runtime_error("TS1 visual sample capacity exceeded");
    // Under the native profile the published grid is independent of the
    // scratch buffers. Never rebuild it if the exact sequence of room bytes
    // and geometry have stayed the same, including overlapping tile visits.
    auto* cache = PortableVisualCounts.get();
    std::vector<uint8_t> localTones, localIntensities, localGrid;
    auto& tones = cache ? cache->TonesScratch : localTones;
    auto& intensities = cache ? cache->IntensitiesScratch : localIntensities;
    auto& grid = cache ? cache->GridScratch : localGrid;
    tones.assign(EnvironmentRooms.size() * 2, 0);
    intensities.assign(EnvironmentRooms.size() * 2, 0);
    const size_t gridSize = size_t(2) * arch->Width * arch->Height;
    if (cache) cache->NextGridRoomBytes.assign(EnvironmentRooms.size(), 0);
    else grid.assign(gridSize, 0);
    struct HeldRoomLight {
        int Artificial = 0, Windows = 0, Lamps = 0;
        bool AdjustPalette = false;
        bool Recollect = false;
    };
    std::unordered_map<uint16_t, HeldRoomLight> heldRooms;
    std::unique_ptr<Common::TS1::SpatialPublisher> preview;
    for (auto* entity : HeldLightSources) {
        if (entity->Dead || !entity->Object || !entity->Object->OBJ) continue;
        const auto source = SpatialSource(*this, entity);
        const auto pos = source.Position;
        if (!SpatialLights.Interior(pos) || size_t(pos.Story) > EnvironmentTileRooms.size()) continue;
        const bool active = !source.Hidden && source.ObjectRoom >= 0 && (source.Flags2 & 0x400);
        const bool mapped = source.SourceMode == 1;
        if (!active && !mapped) continue;
        // A zero contribution can erase a colocated light even in another source mode.
        const bool recollect = mapped || (active && source.Contribution == 0);
        if (recollect) {
            if (!preview) preview = std::make_unique<Common::TS1::SpatialPublisher>(SpatialLights);
            preview->Unregister(source);
        }
        const auto& rooms = EnvironmentTileRooms[pos.Story - 1];
        const auto at = rooms.find(pos.Y * arch->Width + pos.X);
        if (at == rooms.end()) continue;
        const bool portal = entity->Object->OBJ->ObjectType == OBJDType::Portal;
        for (const auto& [room, count] : at->second) {
            auto& held = heldRooms[room];
            held.Recollect |= recollect;
            if (!active) continue;
            held.AdjustPalette = true;
            if (portal) held.Windows += source.Contribution * int(count);
            else {
                held.Artificial += source.Contribution * int(count);
                held.Lamps += int(count);
            }
        }
    }
    if (preview) {
        // Recollect the affected rooms in source order. A remaining lamp at
        // the same coordinates can still contribute, including on split tiles.
        Common::TS1::SpatialRoomMapView map{arch->Width, arch->Height, &EnvironmentMaps, &SpatialCanonicalIds};
        std::vector<VMEntity*> pending;
        pending.reserve(VM->Entities.size() + 1);
        std::vector<uint16_t> affected;
        for (const auto& [id, held] : heldRooms)
            if (held.Recollect && id > 0 && id < EnvironmentRooms.size()) affected.push_back(id);
        std::sort(affected.begin(), affected.end(), [&](uint16_t a, uint16_t b) {
            return EnvironmentRooms[a].CanonicalID < EnvironmentRooms[b].CanonicalID;
        });
        for (const auto id : affected) VisitRoomObjects(*this, EnvironmentRooms[id], pending, [&](VMEntity* entity) {
            if (std::find(HeldLightSources.begin(), HeldLightSources.end(), entity) == HeldLightSources.end())
                preview->CollectVisit(SpatialSource(*this, entity), map);
        });
    }
    const auto& mapsToRender = preview ? preview->Maps : SpatialLights.Maps;
    const bool spatialChanged = !wasEnabled || visual.Width != arch->Width || visual.Height != arch->Height || visual.SpatialMaps != mapsToRender;
    std::vector<std::vector<Common::TS1::SpatialCell>> spatialMaps;
    if (spatialChanged) spatialMaps = preview ? std::move(preview->Maps) : SpatialLights.Maps;
    const Common::TS1::EnvironmentTunings defaults;
    const auto content = Content::Content::Get();
    const auto provider = content ? content->WorldObjectGlobals.get() : nullptr;
    const auto& tuning = provider ? provider->Environment : defaults;
    uint8_t junctionAmbientTone = 32;
    for (size_t i = 1; i < EnvironmentRooms.size(); ++i) {
        const auto& room = EnvironmentRooms[i];
        float factor = room.LightFactor;
        const auto held = heldRooms.find(uint16_t(i));
        const bool adjustPalette = held != heldRooms.end() && held->second.AdjustPalette;
        const int removedLamps = adjustPalette ? held->second.Lamps : 0;
        if (adjustPalette) {
            auto input = room.Environment;
            input.WindowLight -= held->second.Windows;
            input.ArtificialLight -= held->second.Artificial;
            factor = Common::TS1::EvaluateEnvironment(input, tuning, room.Outside,
                Common::TS1::EnvironmentDaylight(period)).LightFactor;
        }
        const float direct = Common::TS1::DirectVisualFactor(factor, room.Pool,
            VisualOverhead[room.CanonicalID], lamps[room.CanonicalID] - removedLamps, people[room.CanonicalID]);
        const uint8_t byte = adjustPalette ? Common::TS1::VisualByte(room.Outside ? factor : direct)
            : room.VisualMapByte;
        if (avatarLight.ResourceReady) {
            auto& drawLamps = avatarLight.Rooms[i].Lamps;
            drawLamps = room.AvatarLampAnchors;
            if (held != heldRooms.end() && held->second.Recollect) {
                std::vector<VMEntity*> pending;
                drawLamps.clear();
                VisitRoomObjects(*this, room, pending, [&](VMEntity* entity) {
                    if (std::find(HeldLightSources.begin(), HeldLightSources.end(), entity) == HeldLightSources.end())
                        AppendAvatarLampAnchor(*this, SpatialSource(*this, entity), entity->Position(), drawLamps);
                });
            }
            const float maximum = period == 0 ? 1.f : .8f;
            avatarLight.Factors[i * 2] = std::clamp(float(byte) / 255.f, .5f, maximum);
            avatarLight.Factors[i * 2 + 1] = std::clamp(direct, .5f, maximum);
        }
        constexpr float inv255 = 1.0f / 255.0f;
        tones[i * 2] = Common::TS1::VisualTone(float(byte * inv255), period);
        tones[i * 2 + 1] = Common::TS1::VisualTone(direct, period);
        if (room.Story == 1 && room.CanonicalID == 0) junctionAmbientTone = tones[i * 2 + 1];
        intensities[i * 2] = Common::TS1::VisualIntensity(float(byte * inv255), period);
        intensities[i * 2 + 1] = Common::TS1::VisualIntensity(direct, period);
        if (cache) cache->NextGridRoomBytes[i] = byte;
        else for (const auto& tile : room.EnvironmentTileVisits)
            grid[size_t(room.Story - 1) * arch->Width * arch->Height + size_t(tile.first)] = byte;
    }
    bool gridChanged = true;
    if (cache) {
        gridChanged = !wasEnabled || geometryChanged || visual.Width != arch->Width ||
            visual.Height != arch->Height || visual.Grid.size() != gridSize ||
            cache->GridRoomBytes != cache->NextGridRoomBytes;
        if (gridChanged || VerifyPortableVisualEvents()) {
            grid.assign(gridSize, 0);
            for (size_t i = 1; i < EnvironmentRooms.size(); ++i) {
                const auto& room = EnvironmentRooms[i];
                for (const auto& tile : room.EnvironmentTileVisits)
                    grid[size_t(room.Story - 1) * arch->Width * arch->Height + size_t(tile.first)] =
                        cache->NextGridRoomBytes[i];
            }
            if (!gridChanged && grid != visual.Grid)
                throw std::runtime_error("Retained visual light grid differs from room visits");
        }
        if (gridChanged) ++VisualEventsTrace.GridBuilds;
        else ++VisualEventsTrace.GridReused;
    }
    // Publish one coherent renderer-owned snapshot after all allocations succeed.
    visual.Width = arch->Width; visual.Height = arch->Height;
    if (geometryChanged) { visual.Maps.swap(maps); visual.GeometryGeneration = VisualGeometryVersion; }
    if (gridChanged) visual.Grid.swap(grid);
    if (cache) cache->GridRoomBytes.swap(cache->NextGridRoomBytes);
    visual.Enabled = true;
    visual.Period = period;
    const bool intensityChanged = !wasEnabled || visual.Intensities != intensities;
    const bool tonesChanged = !wasEnabled || visual.Tones != tones ||
        visual.JunctionAmbientTone != junctionAmbientTone;
    if (spatialChanged) { visual.SpatialMaps.swap(spatialMaps); ++visual.SpatialGeneration; }
    if (intensityChanged) {
        visual.Intensities.swap(intensities); ++visual.IntensityGeneration;
    }
    if (tonesChanged) {
        visual.Tones.swap(tones);
        visual.JunctionAmbientTone = junctionAmbientTone;
        ++visual.Generation;
    }
    if (tonesChanged || intensityChanged || spatialChanged || periodChanged)
        Blueprint->Damage.push_back(BlueprintDamage(BlueprintDamageType::LIGHTING_CHANGED));
    SpatialSnapshotDirty = false;
    VisualLightingDirty = false;
    VisualLightingPeriod = period;
    VisualScoreVersion = EnvironmentScoreRefreshes;
    for (auto& record : EnvironmentRooms) record.VisualEventByte = -1;
}

int32_t VMContext::GetEnvironmentRoomAt(const LotTilePos& pos) const {
    if (!_Arch || pos.TileX() <= 0 || pos.TileY() <= 0 || pos.TileX() >= _Arch->Width - 1 ||
        pos.TileY() >= _Arch->Height - 1 || pos.Level < 1 || size_t(pos.Level) > EnvironmentMaps.size()) return -5;
    const auto& map = EnvironmentMaps[pos.Level - 1];
    const size_t off = size_t(pos.TileY() * _Arch->Width + pos.TileX());
    if (off >= map.size()) return -5;
    const auto segments = uint8_t(_Arch->Walls[pos.Level - 1][off].Segments);
    return Common::TS1::ResolveEnvironmentRoom(map, _Arch->Width, _Arch->Height,
        pos.TileX(), pos.TileY(), pos.x & 15, pos.y & 15, segments);
}

float VMContext::GetEnvironmentScore(const LotTilePos& pos) {
    RefreshEnvironmentScores();
    const auto room = GetEnvironmentRoomAt(pos);
    if (room <= 0 || size_t(room) >= EnvironmentRooms.size()) return 0;
    float score = EnvironmentRooms[room].Outside ? OutdoorEnvironmentScore : EnvironmentRooms[room].Score;
    if (room == 1 && score < 0) { // original logical room zero only
        const auto house = VM ? VM->GetGlobalValue(10) : 0;
        const auto content = Content::Content::Get();
        const bool residential = house == 0 ||
            (content && content->Neighborhood && content->Neighborhood->GetZoning(house) == 0);
        if (!residential) score = 0;
    }
    return score;
}

bool VMContext::FindRoomPortal(VMEntity* obj, uint16_t room, VMRoomPortal& edge) {
    //find other portal part, must be in other room to count...
    for (auto obj2 : obj->MultitileGroup->Objects) {
        auto room2 = GetObjectRoom(obj2);
        if (obj != obj2 && room2 != room && obj2->EntryPoints[15].ActionFunction != 0) {
            edge=VMRoomPortal(obj->ObjectID, room2);
            return true;
        }
    }
    return false;
}

void VMContext::AddRoomPortal(VMEntity* obj, uint16_t room) {
    VMRoomPortal edge;
    if (FindRoomPortal(obj,room,edge)) RoomInfo[room].Portals.push_back(edge);
}

void VMContext::RemoveRoomPortal(VMEntity* obj, uint16_t room) {
    auto& portals = RoomInfo[room].Portals;
    for (size_t i = 0; i < portals.size(); i++) {
        if (portals[i].ObjectID == obj->ObjectID) {
            portals.erase(portals.begin() + i);
            break;
        }
    }
}

// OUT_OF_WORLD has an existing special cache bucket. A real coordinate
// outside the architecture must not alias a different tile/floor through the
// linear tile offset, while GUID/category identity indices remain available.
static bool HasObjectTileIndex(const LotTilePos& position, VMArchitecture* architecture) {
    if (position == LotTilePos::OUT_OF_WORLD) return true;
    return position.x >= 0 && position.x < architecture->Width * 16 &&
        position.y >= 0 && position.y < architecture->Height * 16 &&
        position.Level >= 1 && position.Level <= architecture->Stories;
}

static bool MovedObjectAffectsEnvironment(VMContext* context, VMEntity* obj) {
    if (!context->VM || !context->VM->TS1) return true;
    if (obj->GetValue(VMStackObjectVariable::RoomImpact) != 0 ||
        obj->GetValue(VMStackObjectVariable::LightingContribution) != 0 ||
        (uint16_t(obj->GetValue(VMStackObjectVariable::FlagField2)) & 0x400) != 0) return true;
    const auto room = context->GetEnvironmentRoomAt(obj->Position());
    // Zero-contribution objects cannot alter the interior formula when moving.
    // Outdoor good-object counts still depend on their tile/visit multiplicity.
    if (room <= 0 || size_t(room) >= context->EnvironmentRooms.size()) return true;
    const auto pos = obj->Position();
    if (pos.Level < 1 || size_t(pos.Level) > context->EnvironmentTileRooms.size()) return true;
    const auto& tiles = context->EnvironmentTileRooms[pos.Level - 1];
    const auto entries = tiles.find(pos.TileY() * context->Architecture()->Width + pos.TileX());
    if (entries == tiles.end()) return true;
    for (const auto& entry : entries->second)
        if (entry.first < context->EnvironmentRooms.size() &&
            context->EnvironmentRooms[entry.first].Outside) return true;
    return false;
}

void VMContext::RegisterObjectPos(VMEntity* obj) {
    if(EventEnvironmentObjects)MarkEnvironmentObject(obj->ObjectID);
    VisualLightingDirty = true;
    if (obj->Object && obj->Object->OBJ && obj->Object->OBJ->ObjectType != OBJDType::Person &&
        obj->Object->OBJ->Shadow != 0xffff && !obj->GhostImage) ObjectShadowsDirty = true;
    auto pos = obj->Position();
    if (pos.Level < 1) return;

    //add object to room

    auto room = GetObjectRoom(obj);
    if (room < RoomInfo.size()) {
        VM::AddToObjList(RoomInfo[room].Entities, obj);
        if (obj->EntryPoints[15].ActionFunction != 0) { //portal
            AddRoomPortal(obj, room);
        }
    }
    obj->SetRoom(room);
    if (VM && VM->TS1) {
        const auto source = SpatialSource(*this, obj);
        auto& previous = SpatialPlacements[obj];
        if (previous.Room != source.ObjectRoom && obj->GetValue(VMStackObjectVariable::RoomImpact) != 0) {
            SpatialSchedule.Mark(previous.Room); SpatialSchedule.Mark(source.ObjectRoom);
        }
        previous = {source.ObjectRoom, true};
        if (!TS1HierarchyPublication && !obj->GhostImage) {
            TS1EnsureHierarchy(obj);
            // Re-publishing room/light caches for a supported child does not
            // detach its original source link or reverse its sibling order.
            // In particular, literal script writes to raw14/26 are not an
            // implicit request to repair or relink the independent vector.
            if(TS1HierarchyNodes.at(obj->ObjectID).NeedsPlacement)TS1CommitPhysicalPlacement(obj,TS1PhysicalRequest(obj,obj->Container,
                obj->Container?obj->ContainerSlot:-1));
        }
    }
    InvalidateRoofObject(obj);
    if (obj->GetValue(VMStackObjectVariable::LightingContribution) > 0)
        RefreshLighting(room, true);
    else if (room < RoomInfo.size() && MovedObjectAffectsEnvironment(this, obj))
        EnvironmentObjectsDirty = true;

    if (HasObjectTileIndex(pos, Architecture())) SetToNextCache->RegisterObjectPos(obj);
}

void VMContext::UnregisterObjectPos(VMEntity* obj) {
    if(EventEnvironmentObjects)MarkEnvironmentObject(obj->ObjectID);
    VisualLightingDirty = true;
    if (obj->Object && obj->Object->OBJ && obj->Object->OBJ->ObjectType != OBJDType::Person &&
        obj->Object->OBJ->Shadow != 0xffff && !obj->GhostImage) ObjectShadowsDirty = true;
    if (VM && VM->TS1) {
        const auto source = SpatialSource(*this, obj);
        SpatialLights.Unregister(source);
        // Source unlink is an explicit placement operation. This cache-only
        // unregister also runs for children while their owner moves.
        SpatialPlacements[obj].Registered = false;
        if (source.Flags2 & 0x400) RefreshSpatialObject(obj);
        SpatialSnapshotDirty = true;
    }
    InvalidateRoofObject(obj);
    //remove object from room

    auto room = GetObjectRoom(obj);
    if (room < RoomInfo.size()) {
        auto& ents = RoomInfo[room].Entities;
        auto it = std::find(ents.begin(), ents.end(), obj);
        if (it != ents.end()) ents.erase(it);
        if (obj->EntryPoints[15].ActionFunction != 0) { //portal
            RemoveRoomPortal(obj, room);
        }
    }
    if (obj->GetValue(VMStackObjectVariable::LightingContribution) > 0)
        RefreshLighting(room, true);
    else if (room < RoomInfo.size() && MovedObjectAffectsEnvironment(this, obj))
        EnvironmentObjectsDirty = true;

    if (HasObjectTileIndex(obj->Position(), Architecture())) SetToNextCache->UnregisterObjectPos(obj);
}

// TS1(sims): FreeSO VMContext.SlopeVertexCheck / CheckSlopeValid — a terrain vertex may only move when no wall,
// object (that needs level ground) or floor tile (TS1: floors are always level) touches it.
bool VMContext::SlopeVertexCheck(int32_t x, int32_t y) {
    for (int8_t i = 1; i <= 5; i++) {
        auto pos = LotTilePos::FromBigTile((int16_t)x, (int16_t)y, i);
        if (!CheckSlopeValid(pos)) return false;
        pos.x -= 16;
        if (!CheckSlopeValid(pos)) return false;
        pos.y -= 16;
        if (!CheckSlopeValid(pos)) return false;
        pos.x += 16;
        if (!CheckSlopeValid(pos)) return false;
    }
    return true;
}

bool VMContext::CheckSlopeValid(const LotTilePos& pos) {
    if (pos.x < 0 || pos.y < 0) return true;
    if (pos.TileX() >= _Arch->Width || pos.TileY() >= _Arch->Height || pos.Level > _Arch->Stories) return true;
    auto objs = SetToNextCache->GetObjectsAt(pos);
    if (objs != nullptr) {
        for (auto obj : *objs) {
            if (obj->SlopeValid() != VMPlacementError::Success) return false;
        }
    }
    if (_Arch->GetWall(pos.TileX(), pos.TileY(), pos.Level).Segments != 0) return false;
    if (_Arch->GetFloor(pos.TileX(), pos.TileY(), pos.Level).Pattern != 0) return false; // TS1(sims)
    return true;
}

bool VMContext::CheckWallValid(const LotTilePos& pos, const WallTile& wall) {
    // TS1(sims): FreeSO — no walls on sloped terrain
    if ((int)wall.Segments > 0 && pos.Level == 1 && _Arch->GetTerrainSloped(pos.TileX(), pos.TileY())) return false;
    auto objs = SetToNextCache->GetObjectsAt(pos);
    if (objs == nullptr) return true;
    for (auto obj : *objs) {
        if (obj->WallChangeValid(wall, obj->Direction(), false) != VMPlacementError::Success) return false;
    }
    return true;
}

bool VMContext::CheckFloorValid(const LotTilePos& pos, const FloorTile& floor) {
    // TS1(sims): floors and pools need level terrain
    if (floor.Pattern != 0 && pos.Level == 1 && _Arch->GetTerrainSloped(pos.TileX(), pos.TileY())) return false;
    auto objs = SetToNextCache->GetObjectsAt(pos);
    if (objs == nullptr) return true;
    for (auto obj : *objs) {
        if (obj->FloorChangeValid(floor, pos.Level) != VMPlacementError::Success) return false;
    }
    return true;
}

VMSolidResult VMContext::SolidToAvatars(const LotTilePos& pos) {
    if (IsOutOfBounds(pos) || (pos.Level < 1) ||
        (pos.Level != 1 && Architecture()->GetFloor(pos.TileX(), pos.TileY(), pos.Level).Pattern == 0)) { VMSolidResult r; r.Solid = true; return r; }
    auto objs = SetToNextCache->GetObjectsAt(pos);
    if (objs == nullptr) return VMSolidResult();
    for (auto obj : *objs) {
        if (obj == nullptr) continue;
        auto flags = (VMEntityFlags)obj->GetValue(VMStackObjectVariable::Flags);
        if (((flags & VMEntityFlags::DisallowPersonIntersection) > 0) || (flags & (VMEntityFlags::AllowPersonIntersection | VMEntityFlags::HasZeroExtent)) == 0) {
            VMSolidResult r;
            r.Solid = true;
            r.Chair = (obj->EntryPoints[26].ActionFunction != 0) ? obj : nullptr;
            return r; //solid to people
        }
    }
    return VMSolidResult();
}

bool VMContext::IsOutOfBounds(const LotTilePos& pos) {
    return (pos.x < 0 || pos.y < 0 || pos.Level < 1 || pos.TileX() >= _Arch->Width || pos.TileY() >= _Arch->Height || pos.Level > _Arch->Stories);
}

VMPlacementResult VMContext::GetAvatarPlace(VMEntity* target, const LotTilePos& pos, Direction dir) {
    return GetAvatarPlace(target, pos, dir, false);
}

namespace {
bool TS1ResolvedPlacementParent(VMContext& context, VMEntity& entity) {
    //432664 resolves ParentId while the literal SlotHierNumber(+66) is zero,
    //then returns that resolved object's parent. This is unrelated to a child
    //occupying this entity's own slot0 or its native zero-based ContainerSlot.
    return context.TS1ResolvePhysicalPlacement(&entity,true).ParentID!=0;
}

VMEntity* TS1AvatarPlacementBlocker(VMContext& context, VMAvatar& actor,
    const LotTilePos& position, const std::array<int32_t,4>& bounds, const VMEntity* ignoredBlocker) {
    //4338a5 uses4325af's tile head and live4328d2(slot0) successors, across
    //room boundaries. The authored rectangle can overlap a neighboring room
    //even though the candidate's center passed481593's room test.
    static constexpr int offsets[9][2]={{0,-1},{1,-1},{1,0},{1,1},{0,1},
        {-1,1},{-1,0},{-1,-1},{0,0}}; //006c2924/006c2948
    const auto& arch=*context.Architecture();
    const auto& heads=context.VM->Context->SpatialTileHeads[position.Level-1];
    for (const auto& offset : offsets) {
        const int x=position.TileX()+offset[0],y=position.TileY()+offset[1];
        if (x<1 || y<1 || x>=arch.Width-1 || y>=arch.Height-1) continue;
        auto* object=context.VM->GetObjectById(heads[size_t(y)*arch.Width+x]);
        size_t visited=0;
        while (object) {
            if (++visited>context.VM->Entities.size()+1) throw std::runtime_error("Original placement has a cyclic tile object chain");
            if (object!=&actor && object!=ignoredBlocker) {
                const auto flags=uint16_t(object->GetValue(VMStackObjectVariable::Flags));
                const bool walkable=(flags&4) ? !(flags&2) : bool(flags&16);
                if (!walkable &&
                    !actor.ExecuteEntryPoint(5,&context,true,object) &&
                    !object->ExecuteEntryPoint(5,&context,true,&actor)) {
                    //Both callbacks run before overlap. The caller's bounds
                    //remain frozen; the other object's numeric fields are read
                    //after callbacks, even if its occupancy has disappeared.
                    if (!object->TS1NumericFootprintKnown)
                        throw std::runtime_error("Original placement lacks numeric object bounds");
                    const auto& other=object->TS1NumericFootprint;
                    if (other[0]<bounds[2] && other[2]>bounds[0] &&
                        other[1]<bounds[3] && other[3]>bounds[1]) return object;
                }
            }
            object=context.TS1SourceSlot(object,0);
        }
    }
    return nullptr;
}

bool TS1PlacementCrossesWall(VMContext& context, VMEntity& target,
    const LotTilePos& pos, const std::array<int32_t,4>& bounds) {
    //4338a5 checks this flag after object callbacks. Its numeric rectangle was
    // captured before them; neither registered occupancy nor callback-mutated
    // placement bounds substitute for that rectangle.
    if (!context.VM || !context.VM->TS1 ||
        (uint16_t(target.GetValue(VMStackObjectVariable::PlacementFlags))&0x400)) return false;
    const auto& arch=*context.Architecture();
    if (pos.Level<1 || size_t(pos.Level)>arch.Walls.size()) return false;
    const auto& walls=arch.Walls[pos.Level-1];
    const auto count=size_t(arch.Width)*arch.Height;
    const auto& left=arch.TS1WallStyleTopLeft[pos.Level-1];
    const auto& right=arch.TS1WallStyleTopRight[pos.Level-1];
    const auto style=[&](int x,int y,bool topLeft) -> uint16_t {
        const auto offset=size_t(y)*arch.Width+x;
        const auto& logical=topLeft?left:right;
        return logical.size()==count ? logical[offset] :
            (topLeft?walls[offset].TopLeftStyle:walls[offset].TopRightStyle);
    };
    //476f46..476f72 uses min>>4 through (max-1)>>4. Do not normalize or
    // categorically discard empty/inverted numeric rectangles: the literal
    // source loops can still visit a tile when both endpoints occupy it.
    const int minX=std::max<int64_t>(0,int64_t(bounds[0])>>4);
    const int minY=std::max<int64_t>(0,int64_t(bounds[1])>>4);
    const int maxX=std::min<int64_t>(arch.Width-1,(int64_t(bounds[2])-1)>>4);
    const int maxY=std::min<int64_t>(arch.Height-1,(int64_t(bounds[3])-1)>>4);
    for (int y=minY;y<=maxY;++y) for (int x=minX;x<=maxX;++x) {
        const auto offset=size_t(y)*arch.Width+x;
        uint8_t bits=uint8_t(walls[offset].Segments)&0x33;
        std::array<uint16_t,6> styles{style(x,y,true),style(x,y,false),0,0,
            style(x,y,false),style(x,y,false)};
        //479737 includes the two neighbor-owned sides.476f33 ignores their
        // geometry, but their place in its bit traversal must remain intact.
        if (x+1<arch.Width && (int(walls[offset+1].Segments)&1)) {
            bits|=4;styles[2]=style(x+1,y,true);
        }
        if (y+1<arch.Height && (int(walls[offset+arch.Width].Segments)&2)) {
            bits|=8;styles[3]=style(x,y+1,false);
        }
        if (Engine::TS1FootprintCrossesWall(bounds,x,y,bits,styles)) return true;
    }
    return false;
}
}

VMPlacementResult VMContext::GetAvatarPlace(VMEntity* target, const LotTilePos& pos, Direction dir,
                                           bool allAvatarsSolid, const VMEntity* ignoredBlocker) {
    //avatars cannot be placed in slots under any circumstances, so we skip a few steps.

    auto footprint = target->GetObstacle(pos, dir);
    const auto ts1Bounds=VM && VM->TS1 ? target->GetTS1NumericFootprint(pos,dir) : std::array<int32_t,4>{};
    uint16_t room = GetRoomAt(pos);

    VMPlacementError status = VMPlacementError::Success;
    VMEntity* statusObj = nullptr;

    if (VM && VM->TS1) {
        if (auto* actor=dynamic_cast<VMAvatar*>(target)) {
            //4338cb: source ghosts bypass the whole object/wall check.4338e2
            //also admits a PD84 person without a slot1 occupant or a resolved
            //placement parent; this is independent of allAvatarsSolid.
            const bool ghost=actor->GetPersonData(static_cast<VMPersonDataVariable>(68))&1;
            const bool special=actor->GetPersonData(static_cast<VMPersonDataVariable>(84))&1;
            if (ghost || (special && !TS1SourceSlot(actor,1) && !TS1ResolvedPlacementParent(*this,*actor))) return VMPlacementResult();
            if (pos.Level<1 || size_t(pos.Level)>SpatialTileHeads.size() ||
                SpatialTileHeads[pos.Level-1].size()!=size_t(_Arch->Width)*_Arch->Height)
                throw std::runtime_error("Original avatar placement lacks its tile object grid");
            if (auto* blocker=TS1AvatarPlacementBlocker(*this,*actor,pos,ts1Bounds,ignoredBlocker))
                return VMPlacementResult(VMPlacementError::CantIntersectOtherObjects,blocker);
            return TS1PlacementCrossesWall(*this,*target,pos,ts1Bounds)
                ? VMPlacementResult(VMPlacementError::CantBeThroughWall) : VMPlacementResult();
        }
    }

    if (footprint == nullptr || pos.Level < 1 || room >= RoomInfo.size()) {
        //4338a5 still passes433dbb's numeric rectangle to476f33 when the
        //object has no registered/physical occupancy (including zero extent).
        if (TS1PlacementCrossesWall(*this,*target,pos,ts1Bounds))
            return VMPlacementResult(VMPlacementError::CantBeThroughWall);
        return VMPlacementResult(status);
    }

    auto objs = RoomInfo[room].Entities; //copy: entry points may change room membership
    for (auto obj : objs) {
        if (obj->MultitileGroup == target->MultitileGroup) continue;
        auto oFoot = obj->Footprint.get();

        std::vector<int16_t> a1 = { obj->ObjectID, 0, 0, 0 };
        std::vector<int16_t> a2 = { target->ObjectID, 0, 0, 0 };
        if (oFoot != nullptr && oFoot->Intersects(*footprint)
            && (!(target->ExecuteEntryPoint(5, this, true, obj, &a1)
                || obj->ExecuteEntryPoint(5, this, true, target, &a2)))) {
            auto flags = (VMEntityFlags)obj->GetValue(VMStackObjectVariable::Flags);
            bool allowAvatars = ((flags & VMEntityFlags::DisallowPersonIntersection) == 0) && ((flags & VMEntityFlags::AllowPersonIntersection) > 0);
            if (allAvatarsSolid && dynamic_cast<VMAvatar*>(obj) != nullptr) allowAvatars = false;
            if (!allowAvatars) {
                status = VMPlacementError::CantIntersectOtherObjects;
                statusObj = obj;
                if (obj->EntryPoints[26].ActionFunction != 0) break; //select chairs immediately.
            }
        }
    }
    if (status==VMPlacementError::Success && TS1PlacementCrossesWall(*this,*target,pos,ts1Bounds))
        return VMPlacementResult(VMPlacementError::CantBeThroughWall);
    return VMPlacementResult(status, statusObj);
}

VMPlacementResult VMContext::GetObjPlace(VMEntity* target, const LotTilePos& pos, Direction dir) {
    return GetObjPlace(target, pos, dir, true);
}

VMPlacementResult VMContext::GetObjPlace(VMEntity* target, const LotTilePos& pos, Direction dir,
                                         bool allowIntersectionScripts) {
    //ok, this might be confusing...
    int16_t allowedHeights = target->GetValue(VMStackObjectVariable::AllowedHeightFlags);
    int16_t weight = target->GetValue(VMStackObjectVariable::Weight);
    bool noFloor = (allowedHeights & 1) == 0;

    auto flags = (VMEntityFlags)target->GetValue(VMStackObjectVariable::Flags);
    bool allowAvatars = ((flags & VMEntityFlags::DisallowPersonIntersection) == 0) && ((flags & VMEntityFlags::AllowPersonIntersection) > 0);

    auto footprint = target->GetObstacle(pos, dir);
    const auto ts1Bounds=VM && VM->TS1 ? target->GetTS1NumericFootprint(pos,dir) : std::array<int32_t,4>{};
    uint16_t room = GetRoomAt(pos);

    VMPlacementError status = (noFloor) ? VMPlacementError::HeightNotAllowed : VMPlacementError::Success;
    VMEntity* statusObj = nullptr;

    if (footprint == nullptr || pos.Level < 1 || room >= RoomInfo.size()) {
        if (status==VMPlacementError::Success && TS1PlacementCrossesWall(*this,*target,pos,ts1Bounds))
            return VMPlacementResult(VMPlacementError::CantBeThroughWall);
        return VMPlacementResult(status);
    }

    auto objs = RoomInfo[room].Entities; //copy: entry points may change room membership
    const bool admitBeforeCast = PortableCastAdmission && VM && VM->TS1;
    for (auto obj : objs) {
        if (obj->MultitileGroup == target->MultitileGroup ||
            (admitBeforeCast ? (allowAvatars && dynamic_cast<VMAvatar*>(obj) != nullptr)
                             : (dynamic_cast<VMAvatar*>(obj) != nullptr && allowAvatars))
            || (target->GhostImage && target->GhostOriginal != nullptr &&
                std::find(target->GhostOriginal->Objects.begin(), target->GhostOriginal->Objects.end(), obj) != target->GhostOriginal->Objects.end())) continue;
        auto oFoot = obj->Footprint.get();

        if (oFoot != nullptr && oFoot->Intersects(*footprint)) {
            if (allowIntersectionScripts) {
                std::vector<int16_t> a1 = { obj->ObjectID, 0, 0, 0 };
                std::vector<int16_t> a2 = { target->ObjectID, 0, 0, 0 };
                if (target->ExecuteEntryPoint(5, this, true, obj, &a1) ||
                    obj->ExecuteEntryPoint(5, this, true, target, &a2)) continue;
            } else if (target->EntryPoints[5].ActionFunction > 255 || obj->EntryPoints[5].ActionFunction > 255) {
                // Build history has no authored placement transaction to
                // roll back. Do not run live intersection checks for it.
                return VMPlacementResult(VMPlacementError::CantIntersectOtherObjects, obj);
            }
            statusObj = obj;
            status = VMPlacementError::CantIntersectOtherObjects;

            //this object is technically solid. Check if we can place on top of it
            // A move preview leaves the real object in its support slot. Its
            // own source group occupies that slot legitimately; other objects
            // still block it. This is the same source exclusion as collisions.
            auto occupant = obj->GetSlot(0);
            const bool ownPreviewSlot = occupant && target->GhostImage && target->GhostOriginal &&
                std::find(target->GhostOriginal->Objects.begin(), target->GhostOriginal->Objects.end(), occupant)
                    != target->GhostOriginal->Objects.end();
            if (allowedHeights > 1 && obj->TotalSlots() > 0 &&
                (occupant == nullptr || occupant == target || ownPreviewSlot)) {
                //first check if we have a slot 0, which is what we place onto. then check if it's empty,
                //then check if the object can support this one's weight.
                //we also need to make sure that the height of this specific slot is allowed.

                if (((1 << (obj->GetSlotHeight(0) - 1)) & allowedHeights) > 0) {
                    if (weight < obj->GetValue(VMStackObjectVariable::SupportStrength)) {
                        return VMPlacementResult(VMPlacementError::Success, obj);
                    } else {
                        status = VMPlacementError::CantSupportWeight;
                    }
                } else {
                    if (noFloor) {
                        if ((allowedHeights & (1 << 3)) > 0) status = VMPlacementError::CounterHeight;
                        else status = (obj->GetSlotHeight(0) == 8) ? VMPlacementError::CannotPlaceComputerOnEndTable : VMPlacementError::HeightNotAllowed;
                    }
                }
            }
        }
    }
    if (status==VMPlacementError::Success && TS1PlacementCrossesWall(*this,*target,pos,ts1Bounds))
        return VMPlacementResult(VMPlacementError::CantBeThroughWall);
    return VMPlacementResult(status, statusObj);
}

uint16_t VMContext::GetObjectRoom(VMEntity* obj) {
    if (obj->Position() == LotTilePos::OUT_OF_WORLD) return 0;
    if (obj->Position().Level < 1 || obj->Position().Level > _Arch->Stories) return 0;
    const auto position = obj->Position();
    if (position.x < 0 || position.y < 0 || position.TileX() >= _Arch->Width || position.TileY() >= _Arch->Height) return 0;
    auto& map = Architecture()->Rooms[obj->Position().Level - 1].Map;
    size_t off = (size_t)(obj->Position().TileX() + obj->Position().TileY() * _Arch->Width);
    if (off >= map.size()) return 0;
    return (uint16_t)map[off];
}

uint16_t VMContext::GetRoomAt(const LotTilePos& pos) {
    if (pos.TileX() < 0 || pos.TileX() >= _Arch->Width) return 0;
    else if (pos.TileY() < 0 || pos.TileY() >= _Arch->Height) return 0;
    else if (pos.Level < 1 || pos.Level > _Arch->Stories) return 0;
    else {
        auto& map = Architecture()->Rooms[pos.Level - 1].Map;
        size_t off = (size_t)(pos.TileX() + pos.TileY() * _Arch->Width);
        if (off >= map.size()) return 0;
        return (uint16_t)map[off];
    }
}

int16_t VMContext::GetRoomScore(uint16_t room) {
    if (room >= RoomInfo.size()) return 0;
    const auto base = RoomInfo[room].Room.LightBaseRoom;
    return base < RoomInfo.size() ? RoomInfo[base].Light.RoomScore : 0;
}

Entities::VMMultitileGroup* VMContext::GhostCopyGroup(Entities::VMMultitileGroup* group) {
    auto newGroup = CreateObjectInstance(((group->MultiTile) ? group->BaseObject()->MasterDefinition->GUID : group->BaseObject()->Object->OBJ->GUID), LotTilePos::OUT_OF_WORLD, group->BaseObject()->Direction(), true, false);

    if (newGroup != nullptr) {
        newGroup->Price = group->Price;
        for (size_t i = 0; i < std::min(newGroup->Objects.size(), group->Objects.size()); i++) {
            newGroup->Objects[i]->GhostOriginal = group;
            newGroup->Objects[i]->SetValue(VMStackObjectVariable::Graphic, group->Objects[i]->GetValue(VMStackObjectVariable::Graphic));
            newGroup->Objects[i]->DynamicSpriteFlags = group->Objects[i]->DynamicSpriteFlags;
            newGroup->Objects[i]->DynamicSpriteFlags2 = group->Objects[i]->DynamicSpriteFlags2;
            newGroup->Objects[i]->SetDynamicSpriteFlag(0, group->Objects[i]->IsDynamicSpriteFlagSet(0));
            newGroup->Objects[i]->PlatformState = group->Objects[i]->PlatformState;
            auto go = dynamic_cast<VMGameObject*>(newGroup->Objects[i]);
            if (go != nullptr) go->RefreshGraphic();
        }
    }

    return newGroup;
}

Entities::VMMultitileGroup* VMContext::CreateObjectInstance(uint32_t GUID, const LotTilePos& pos, Direction direction, bool ghostImage, bool ts1) {
    return CreateObjectInstance(GUID, pos, direction, 0, 0, ghostImage, ts1);
}

Entities::VMMultitileGroup* VMContext::CreateObjectInstance(uint32_t GUID, const LotTilePos& pos, Direction direction, bool ts1) {
    return CreateObjectInstance(GUID, pos, direction, 0, 0, false, ts1);
}

Entities::VMMultitileGroup* VMContext::CreateObjectInstance(uint32_t GUID, const LotTilePos& pos, Direction direction, int16_t MainStackOBJ, int16_t MainParam, bool ghostImage, bool ts1) {
    return CreateObjectInstanceImpl(GUID,pos,direction,MainStackOBJ,MainParam,ghostImage,ts1,0);
}

Entities::VMMultitileGroup* VMContext::CreateTS1ScriptObjectInstance(uint32_t guid, const LotTilePos& pos,
                                                                  int16_t facingObjectId) {
    return CreateObjectInstanceImpl(guid,pos,std::nullopt,0,0,false,false,facingObjectId);
}

Entities::VMMultitileGroup* VMContext::CreateObjectInstanceImpl(uint32_t GUID, const LotTilePos& pos,
    std::optional<Direction> direction, int16_t MainStackOBJ, int16_t MainParam, bool ghostImage, bool ts1,
    int16_t facingObjectId) {
    auto objDefinition = FSO::Content::Content::Get()->WorldObjects->Get(GUID, ts1);
    if (objDefinition == nullptr) {
        return nullptr;
    }
    const auto placementDirection = [&](VMEntity* object) {
        if (direction) return *direction;
        // OP42 normally retains the result of Init. With flag 0x20, the
        // original looks up the reference again after creating the object.
        if (const auto* reference = VM->GetObjectById(facingObjectId)) {
            const auto facing = reference->Direction();
            if (objDefinition->OBJ->ObjectType == OBJDType::Person) return facing;
            const auto mask = unsigned(facing);
            // The DVD clears the low bit of the heading index for furniture.
            return (mask & 0x55u) ? facing : Direction(mask >> 1);
        }
        return object ? object->Direction() : Direction::NORTH;
    };

    auto master = objDefinition->OBJ->MasterID;
    if (master != 0 && objDefinition->OBJ->SubIndex == -1) {
        std::vector<FSO::Content::GameObject*> parts;
        std::vector<uint32_t> partGuids;
        for (const auto* part : objDefinition->Resource->List<OBJD>()) {
            if (part->MasterID != master || part->SubIndex == -1) continue;
            auto* definition = FSO::Content::Content::Get()->WorldObjects->Get(part->GUID, ts1);
            if (!definition) continue;
            parts.push_back(definition);
            if (VM->TS1 && !ghostImage) partGuids.push_back(definition->OBJ->GUID);
        }
        if (VM->TS1 && !ghostImage && !VM->CanAllocateTS1ObjectIDs(partGuids.data(), partGuids.size()))
            return nullptr;
        auto group = VM->OwnGroup(new Entities::VMMultitileGroup());
        group->MultiTile = true;
        for (auto* definition : parts) {
            auto worldObject = new ObjectComponent(definition);
            auto vmObject = (VMGameObject*)VM->OwnEntity(new VMGameObject(definition, worldObject));
            vmObject->GhostImage = ghostImage;
            if (UseWorld && Blueprint != nullptr) Blueprint->AddObject(worldObject);

            vmObject->MasterDefinition = objDefinition->OBJ;
            vmObject->UseTreeTableOf(objDefinition, ts1);

            vmObject->MainParam = MainParam;
            vmObject->MainStackOBJ = MainStackOBJ;
            group->AddObject(vmObject);

            vmObject->MultitileGroup = group;
            if (!ghostImage) VM->AddEntity(vmObject);
        }

        if (VM->TS1) {
            for(auto e:group->Objects) Utils::StampTS1ObjectCreation(*e,*Clock);
            if(auto base=group->BaseObject()) base->SetValue(VMStackObjectVariable::CurrentValue,Utils::TS1AgeShort(objDefinition->OBJ->Price));
            group->Price=objDefinition->OBJ->Price;
        }
        group->Init(this);
        if (VM->TS1) {
            for(auto e:group->Objects) Utils::RefreshTS1ObjectAge(*e,*Clock);
            if(auto base=group->BaseObject()) group->Price=base->GetValue(VMStackObjectVariable::CurrentValue);
        }
        VMPlacementError couldPlace = group->ChangePosition(pos, placementDirection(group->BaseObject()), this).Status;
        (void)couldPlace;
        return group;
    } else {
        const auto objectGuid = objDefinition->OBJ->GUID;
        if (VM->TS1 && !ghostImage && !VM->CanAllocateTS1ObjectIDs(&objectGuid, 1))
            return nullptr;
        auto group = VM->OwnGroup(new Entities::VMMultitileGroup());
        if (objDefinition->OBJ->ObjectType == OBJDType::Person) //person
        {
            auto vmObject = (VMAvatar*)VM->OwnEntity(new VMAvatar(objDefinition));
            vmObject->MultitileGroup = group;
            group->AddObject(vmObject);

            vmObject->GhostImage = ghostImage;
            if (!ghostImage) VM->AddEntity(vmObject);

            if (UseWorld && Blueprint != nullptr && vmObject->WorldUI) Blueprint->AddAvatar((AvatarComponent*)vmObject->WorldUI.get());

            vmObject->MainParam = MainParam;
            vmObject->MainStackOBJ = MainStackOBJ;

            if (VM->TS1) Utils::StampTS1ObjectCreation(*vmObject,*Clock);
            group->Init(this);
            if (VM->TS1) {
                Utils::RefreshTS1ObjectAge(*vmObject,*Clock);
                vmObject->SetValue(VMStackObjectVariable::CurrentValue,Utils::TS1AgeShort(objDefinition->OBJ->Price));
                group->Price=vmObject->GetValue(VMStackObjectVariable::CurrentValue);
            }
            vmObject->SetPosition(pos, placementDirection(vmObject), this);

            return group;
        } else {
            auto worldObject = new ObjectComponent(objDefinition);
            auto vmObject = (VMGameObject*)VM->OwnEntity(new VMGameObject(objDefinition, worldObject));

            vmObject->MultitileGroup = group;

            group->AddObject(vmObject);

            vmObject->GhostImage = ghostImage;
            if (!ghostImage) VM->AddEntity(vmObject);
            if (UseWorld && Blueprint != nullptr) Blueprint->AddObject(worldObject);

            vmObject->MainParam = MainParam;
            vmObject->MainStackOBJ = MainStackOBJ;

            if (VM->TS1) Utils::StampTS1ObjectCreation(*vmObject,*Clock);
            group->Init(this);
            if (VM->TS1) {
                Utils::RefreshTS1ObjectAge(*vmObject,*Clock);
                vmObject->SetValue(VMStackObjectVariable::CurrentValue,Utils::TS1AgeShort(objDefinition->OBJ->Price));
                group->Price=vmObject->GetValue(VMStackObjectVariable::CurrentValue);
            }
            vmObject->SetPosition(pos, placementDirection(vmObject), this);

            return group;
        }
    }
}

void VMContext::RemoveObjectInstance(VMEntity* target) {
    target->PrePositionChange(this);
    if (!target->GhostImage) {
        VM->RemoveEntity(target);
    }
    if (UseWorld && Blueprint != nullptr && target->WorldUI) {
        if (dynamic_cast<VMGameObject*>(target) != nullptr) Blueprint->RemoveObject((ObjectComponent*)target->WorldUI.get());
        else Blueprint->RemoveAvatar((AvatarComponent*)target->WorldUI.get());
    }
    // STUB(3ds): VM.EODHost.ForceDisconnectObj(target) — no EOD host.
}

void VMContext::AddPrimitive(std::unique_ptr<VMPrimitiveRegistration> primitive) {
    auto op = primitive->Opcode;
    if (op > 255) return;
    Primitives[op] = std::move(primitive);
}

}}
