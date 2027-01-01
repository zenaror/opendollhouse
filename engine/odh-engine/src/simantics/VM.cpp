#include "common/TS1DefinitionEpoch.h"
#include "simantics/primitives/VMTS1Budget.h"
/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.SimAntics.VM
#if defined(__vita__) || defined(ODH_VITA_NEIGHBOR_PREVIEW)
#include "common/VitaNeighborWalk.h"
#endif
#include "simantics/VM.h"
#include "common/TS1TickPolicy.h"
#include "common/VitaLotTrace.h"
#include "common/VitaVmMetadataTrace.h"
#if defined(__vita__)
#include "resource.hpp"
#endif
#include "simantics/utils/VMLotDemolitionScope.h"
#include "simantics/utils/VMTS1ObjectAge.h"
#include "simantics/model/VMStackObjectVariable.h"
#include "hit/HITSound.h"
#include "simantics/VMContext.h"
#include "simantics/VMAI.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/utils/VMTS1ObjectGroups.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMSubRoutineOperand.h"
#include "simantics/engine/VMRoutingFrame.h"
#include "simantics/engine/VMTS1Travel.h"
#include "simantics/engine/VMTS1Neighbourhood.h"
#include "world/components/ObjectComponent.h"
#include "simantics/engine/translator/VMTranslator.h"
#include "simantics/model/TSOPlatform/VMTSOLotState.h"
#include "simantics/primitives/VMSleep.h"
#include "simantics/primitives/VMBreakPoint.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "files/formats/iff/chunks/ODSE.h"
#include "files/formats/iff/chunks/ODPO.h"
#include <algorithm>
#include <chrono>
#include <iterator>
#include <limits>
#include <stdexcept>
#include "json.hpp"

namespace FSO { namespace SimAntics {
using namespace FSO::SimAntics::Model;
using FSO::Files::Formats::IFF::Chunks::BHAV;

bool VM::IsTS1TextInputValid(const std::string& text) {
    return text.size() <= TS1TextInputMaxBytes && text.find('\0') == std::string::npos
        && odh_json_detail::valid_utf8(text);
}

static bool _UseWorld = true;
bool VM::UseWorld() { return _UseWorld; }
void VM::UseWorld(bool value) {
    _UseWorld = value;
    VMContext::UseWorld = value;
    VMEntity::UseWorld = value;
}

TSOPlatform::VMTSOLotState* VM::TSOState() const {
    return (PlatformState != nullptr && PlatformState->IsTSOLotState()) ? (TSOPlatform::VMTSOLotState*)PlatformState.get() : nullptr;
}

std::unordered_map<BHAV*, std::unique_ptr<VMRoutine>>& VM::_Assembled() {
    static std::unordered_map<BHAV*, std::unique_ptr<VMRoutine>> map;
    return map;
}
std::vector<VM*>& VM::LiveVMs() { // subscribers of the static OnBHAVChange event
    static std::vector<VM*> list;
    return list;
}

VM::VM(VMContext* context, VMHeadlineRendererProvider* headline) {
    context->VM = this;
    this->Context = context;
    Headline = headline;
    TuningCache.reset(new VMTuningCache());
    FreeWill.reset(new VMFreeWill(this));
    LiveVMs().push_back(this); // OnBHAVChange += VM_OnBHAVChange;
}

VM::~VM() {
    auto& l = LiveVMs();
    l.erase(std::remove(l.begin(), l.end(), this), l.end());
    for (auto& e : EntityStore) e->Thread.reset(); // threads reference entities; drop them first
}

VMEntity* VM::OwnEntity(VMEntity* entity) {
    EntityStore.emplace_back(entity);
    return entity;
}
Entities::VMMultitileGroup* VM::OwnGroup(Entities::VMMultitileGroup* group) {
    GroupStore.emplace_back(group);
    return group;
}

/// Gets an entity from this VM.
VMEntity* VM::GetObjectById(int16_t id) {
    auto it = ObjectsById.find(id);
    if (it != ObjectsById.end()) return it->second;
    return nullptr;
}

VMEntity* VM::GetObjectByPersist(uint32_t id) {
    for (auto x : Entities) if (x->PersistID == id) return x;
    return nullptr;
}

const std::vector<VMEntity*>& VM::AvatarQueryCandidates() const {
#if defined(__vita__)
    const auto* cache = Context ? Context->SetToNextCache.get() : nullptr;
    // A query cache excludes ghosts. During construction and in incomplete
    // synthetic VMs, fall back to the full list so live IDs keep precedence.
    bool useRoster = TS1 && cache && cache->RegisteredObjectCount() == Entities.size() &&
        ObjectsById.size() == Entities.size();
    namespace trace = FSO::Common::VitaVmMetadataTrace;
    useRoster = useRoster && trace::AvatarRoster;
    if (trace::Enabled) {
        auto& result = trace::Roster;
        if (useRoster) {
            ++result.IndexedCalls;
            result.IndexedCandidates += cache->Avatars.size();
        } else {
            ++result.LegacyCalls;
            result.LegacyCandidates += Entities.size();
        }
    }
    return useRoster ? cache->Avatars : Entities;
#else
    // The desktop query observes the original entity order, including
    // avatars whose ghost or dead flags changed outside cache registration.
    return Entities;
#endif
}

/// Initializes this Virtual Machine.
void VM::Init() {
    // Init on a new, empty machine is an authoritative empty lifecycle.
    // Merely constructing a synthetic VM or adding an object is not.
    if (TS1 && Entities.empty() && ObjectsById.empty()) {
        TS1ObjectTableExtent = 0;
        TS1ObjectManagerOrder.clear();
        TS1ObjectManagerOrderKnown = true;
        TS1RemovedObjectIdentities.clear();
    }
    Context->Globals = FSO::Content::Content::Get()->WorldObjectGlobals->Get("global", false);
    PlatformState = std::make_shared<TSOPlatform::VMTSOLotState>();
    PlatformState->ActivateValidator(this);
    GlobalState.assign(38, 0); // FIX(sims): FreeSO `new short[38]` (TS1 globals 0-37)
    GlobalState[20] = 255; //Game Edition. Basically, what "expansion packs" are running. Let's just say all of them.
    GlobalState[25] = 4; //as seen in EA-Land edith's simulator globals, this needs to be set for people to do their idle interactions.
    GlobalState[17] = 4; //Runtime Code Version, is this in EA-Land.
    // STUB(3ds): if (Driver is VMServerDriver) EODHost = new VMEODHost();
}

void VM::Reset() {
    std::vector<VMEntity*> avatars;
    for (auto x : Entities) if (dynamic_cast<VMAvatar*>(x) != nullptr && x->PersistID > 65535) avatars.push_back(x);
    //TODO: all avatars with persist ID are not npcs in TSO. right now though everything has a persist ID...
    for (auto avatar : avatars) avatar->Delete(true, Context);

    auto ents = Entities;
    for (auto ent : ents) {
        if (ent->Thread != nullptr) {
            if (ent->Thread->BlockingState != nullptr) ent->Thread->BlockingState = nullptr;
            if (ent->Thread->EODConnection != nullptr) ent->Thread->EODConnection = nullptr;
        }
        if (ent->Object->OBJ->GUID == 0x3929AADC) ent->Delete(true, Context);
    }
    //foreach (var ent in ents) ent.Reset(Context); duplicates dogs apparently?? tf
}

void VM::UpdateTuning() {
    TuningCache->UpdateTuning(this);
}

void VM::Update() {
    // The primitive returns to its true edge within the dispatching tick.
    // Additional updates at high speed must yield to the pending lot switch.
    if (Departure.caller) return;
    if (LastFrameSpeed != SpeedMultiplier) {
        // C# collected the sounds of SoundEntities, a set FreeSims never fills (so its pause never happened).
        // TS1(sims): every entity's sounds: TVs, radios and loops pause with the game, as in The Sims.
        std::vector<std::shared_ptr<FSO::HIT::HITSound>> allSounds;
        for (auto ent : Entities) {
            for (auto& x : ent->SoundThreads) if (x.Sound != nullptr) allSounds.push_back(x.Sound);
        }

        if (SpeedMultiplier < 1 && LastFrameSpeed >= 1) for (auto& x : allSounds) x->Pause();
        else if (SpeedMultiplier >= 1 && LastFrameSpeed < 1) for (auto& x : allSounds) x->Resume();
        LastFrameSpeed = SpeedMultiplier;
    }

    if (!Ready || AlternateTick) {
        Tick();
    } else {
        //fractional animation for avatars
        for (auto obj : Entities) {
            auto ava = dynamic_cast<VMAvatar*>(obj);
            if (ava != nullptr) ava->FractionalAnim(0.5f);
        }
    }
    AlternateTick = !AlternateTick;
}

void VM::Tick() {
    if (BHAVDirty) {
        for (auto ent : Entities) if (ent->Thread != nullptr) ent->Thread->RoutineDirty = true;
        BHAVDirty = false;
    }

    //Tick for the Free Will control
    // TS1(sims): FreeSims' random visitor "free will" is not TS1 behaviour (FreeSO removed it): TS1 Sims and
    // visitors choose through their own main trees ('try autonomy' -> Find Best Interaction).
    if (Context->Blueprint != nullptr && !TS1)
        FreeWill->Tick(this);

    // STUB(3ds): C# ran `Driver.Tick(this)` (VMNetDriver: local/client/server) which applied queued net
    // commands and then called InternalTick. Single player on 3DS: tick directly.
    InternalTick();
    Ready = true;
}

bool VM::TS1RestrictedDispatch() const {
    return TS1 && (GlobalState.at(17) != 0 ||
        (GlobalState.at(19) != 0 && GlobalState.at(10) != 0));
}

void VM::DispatchTS1Owner() {
    const bool restricted = TS1RestrictedDispatch();
    const bool wasReady = Ready;
    Tick();
    // A paused owner pass must not choose the next branch of the legacy
    // fractional-animation adapter or initialize an ordinary actor pose.
    if (restricted) Ready = wasReady;
}

namespace {
uint64_t PortableNowUs() {
#if defined(__vita__)
    return FSO::Common::VitaLotTrace::Now();
#else
    return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}
}

void VM::BeginPortableOwnerPass(std::function<bool()> shouldYield) {
    PortableAtomicOwners = true;
    PortableBudgetActive = true;
    PortableYieldAfterOwner = std::move(shouldYield);
}

void VM::EndPortableOwnerBudget() {
    PortableBudgetActive = false;
    PortableYieldAfterOwner = {};
    if (!PortableOwnerSweepPending()) PortableAtomicOwners = false;
}

void VM::BeginPortableOwnerBudget(double remainingMs) {
    PortableBudgetActive = true;
    PortableDeadlineUs = PortableNowUs() + uint64_t(std::max(0.0, remainingMs) * 1000.0);
}

bool VM::PortableDeadlineReached() const {
    return PortableBudgetActive && PortableNowUs() >= PortableDeadlineUs;
}

uint64_t VM::PortableInstructionLimit() const {
    // A large neighborhood may legitimately make a nested visitor-count scan.
    // Keep a runaway guard relative to that workload instead of making the
    // desktop's single-visit instruction ceiling a portable fault.
    const auto* hood = Engine::Utils::VMTS1Neighbourhood::Provider();
    const uint64_t neighbors = hood && hood->Neighbors ? hood->Neighbors->Entries.size() : 0;
    return std::max<uint64_t>(Engine::VMThread::MAX_LOOP_COUNT,
        (neighbors * neighbors + Entities.size()) * 15 + 10000);
}

bool VM::FinishPortableOwnerSweep() {
    if (!PortableOwnerSweepPending()) return true;
    if (!CanCaptureTS1RemovalState()) return false;
    struct Restore {
        VM& Machine;
        const bool Active;
        explicit Restore(VM& vm) : Machine(vm), Active(vm.PortableBudgetActive) {
            Machine.PortableBudgetActive = false;
            Machine.PortableFinishingSweep = true;
        }
        ~Restore() {
            Machine.PortableBudgetActive = Active;
            Machine.PortableFinishingSweep = false;
        }
    } restore(*this);
    InternalTick();
    if (!PortableOwnerSweepPending()) PortableAtomicOwners = false;
    return !PortableOwnerSweepPending() && !TS1InterruptedSlot && CanCaptureTS1RemovalState();
}

// DVD daily callback4322f2: calendar age precedes value depreciation.
static void TS1DailyObjects(VM& vm) {
    using V=FSO::SimAntics::Model::VMStackObjectVariable;
    auto narrow=[](int32_t n) { uint16_t b=uint16_t(n);return b<=0x7fff?int16_t(b):int16_t(int32_t(b)-0x10000); };
    for (auto e:vm.Entities) {
        if (!e || e->Dead || e->GhostImage) continue;
        Utils::RefreshTS1ObjectAge(*e,*vm.Context->Clock);
        auto def=e->Object?e->Object->OBJ:nullptr;
        if (!def) continue;
        if (def->MasterID!=0) {
            if (!dynamic_cast<VMGameObject*>(e) || !e->MultitileGroup ||
                e->MultitileGroup->BaseObject()!=e || !e->MasterDefinition) continue;
            def=e->MasterDefinition;
        }
        if (def->SelfDepreciating) continue;
        const int value=e->GetValue(V::CurrentValue);
        const int loss=(value==narrow(def->Price) && def->InitialDepreciation)
            ? narrow(def->InitialDepreciation):narrow(def->DailyDepreciation);
        const auto next=std::max<int16_t>(narrow(value-loss),narrow(def->DepreciationLimit));
        e->SetValue(V::CurrentValue,next);
        if (e->MultitileGroup && e->MultitileGroup->BaseObject()==e) e->MultitileGroup->Price=next;
    }
}

static bool HasTS1LegacyMainSleep(const VMEntity& entity) {
    using namespace Engine;
    using FSO::Files::Formats::IFF::Chunks::OBJDType;
    if (entity.TS1SchedulerDelay() != -1 || !entity.Thread || !entity.Object ||
        !entity.Object->OBJ || entity.Object->OBJ->ObjectType == OBJDType::Person ||
        entity.Thread->Stack.size() != 2) return false;

    for (const auto& frame : entity.Thread->Stack) {
        if (!frame || !frame->Routine || frame->IsRoutingFrame() || frame->ActionTree ||
            frame->SpecialResult != VMSpecialResult::Normal || frame->Caller != &entity ||
            frame->Callee != &entity || frame->CodeOwner != entity.Object) return false;
    }
    const auto& main = *entity.Thread->Stack.front();
    const auto& wait = *entity.Thread->Stack.back();
    if (entity.EntryPoints.size() <= 1 || entity.EntryPoints[1].ActionFunction != main.Routine->ID ||
        main.InstructionPointer >= main.Routine->Instructions.size() ||
        wait.InstructionPointer != 0 || wait.Routine->Instructions.size() != 1) return false;

    const auto& call = main.Routine->Instructions[main.InstructionPointer];
    const auto& sleep = wait.Routine->Instructions.front();
    constexpr uint8_t returnTrue = 254;
    if (call.Opcode < 256 || call.Opcode != wait.Routine->ID ||
        call.TruePointer != main.InstructionPointer || sleep.Opcode != 0 ||
        sleep.TruePointer != returnTrue) return false;

    const auto* arguments = dynamic_cast<const Primitives::VMSubRoutineOperand*>(call.Operand.get());
    const auto* operand = dynamic_cast<const Primitives::VMSleepOperand*>(sleep.Operand.get());
    if (!arguments || !operand || operand->StackVarToDec < 0 ||
        size_t(operand->StackVarToDec) >= arguments->Arguments.size() ||
        size_t(operand->StackVarToDec) >= wait.Args.size()) return false;

    const auto initial = arguments->Arguments[operand->StackVarToDec];
    // Below -1000 the old native primitive counted the word as unsigned.
    // A strictly lower negative value proves this call already decremented it.
    return initial < -1000 && wait.Args[operand->StackVarToDec] < initial;
}

void VM::RecoverTS1Breakpoint(VMEntity& entity) {
    // DVD 439b54 notifies persons before resetting the faulting instance.
    // 45e8fd unwinds the affected person's uses from the tail. Each of
    // those targets can notify its own users before it restarts.
    std::vector<VMEntity*> resetting;
    const auto live = [this](const VMEntity* target) {
        return target && !target->Dead && !target->GhostImage && target->Thread &&
            GetObjectById(target->ObjectID) == target;
    };
    const auto recover = [&](const auto& self, VMEntity* target, VMEntity* source) -> void {
        if (!live(target) || std::find(resetting.begin(), resetting.end(), target) != resetting.end())
            return;
        auto& thread = *target->Thread;
        const auto notify = [&](VMEntity* changed) {
            const auto people = Context->SetToNextCache->TS1Persons;
            for (auto* person : people) {
                if (person != changed) self(self, person, changed);
            }
        };
        if (dynamic_cast<VMAvatar*>(target)) {
            const auto referencesSource = [source](const auto& action) {
                return action && (action->Callee == source || action->IconOwner() == source);
            };
            const bool abort = !source || thread.TS1FlaggedUseTarget == source ||
                std::any_of(thread.TS1ObjectUses.begin(), thread.TS1ObjectUses.end(),
                    [source](const auto& use) { return use.Target == source; });
            if (!abort) {
                const auto first = thread.Queue.begin() +
                    std::min(thread.Queue.size(), size_t(thread.ActiveQueueBlock + 1));
                const auto tail = std::remove_if(first, thread.Queue.end(), referencesSource);
                if (tail != thread.Queue.end()) {
                    thread.Queue.erase(tail, thread.Queue.end());
                    thread.QueueDirty = true;
                }
                return;
            }

            resetting.push_back(target);
            while (!thread.TS1ObjectUses.empty()) {
                const auto use = thread.TS1ObjectUses.back();
                if (use.StackDepth <= 0 || size_t(use.StackDepth) > thread.Stack.size()) {
                    thread.DiscardTS1ObjectUses();
                    break;
                }
                thread.DetachTS1StackMotion(size_t(use.StackDepth - 1));
                thread.DropFrames(size_t(use.StackDepth - 1));
                thread.RetireTS1ObjectUse();
                if (live(use.Target)) {
                    notify(use.Target);
                    self(self, use.Target, nullptr);
                }
                if (!live(target)) break;
            }
            if (live(target)) {
                std::vector<std::shared_ptr<Engine::VMQueuedAction>> pending;
                if (source) {
                    const auto first = thread.Queue.begin() +
                        std::min(thread.Queue.size(), size_t(thread.ActiveQueueBlock + 1));
                    std::copy_if(first, thread.Queue.end(), std::back_inserter(pending),
                        [&](const auto& action) {
                            return action && !referencesSource(action) && live(action->Callee) &&
                                (!action->IconOwner() || live(action->IconOwner()));
                        });
                }
                const auto delay = target->TS1SchedulerDelay();
                target->Reset(Context);
                target->TS1SetSchedulerDelay(delay);
                thread.Queue = std::move(pending);
            }
            resetting.pop_back();
            return;
        }
        if (source) return;

        thread.RecoverTS1Breakpoint(true);
    };

    const auto people = Context->SetToNextCache->TS1Persons;
    for (auto* person : people) {
        if (person != &entity) recover(recover, person, &entity);
    }
    recover(recover, &entity, nullptr);
}

void VM::InternalTick() {
#if defined(__vita__) || defined(ODH_VITA_NEIGHBOR_PREVIEW)
    FSO::Common::VitaNeighborWalk::Tick neighborWalk;
#endif
    if (TS1 && TS1DrainingRemovals)
        throw std::runtime_error("Object removal did not finish; reload the last saved lot");
    // STUB(3ds): GlobalLink.Tick / EODHost.Tick — no TSO server.
    auto publishClock = [&]() {
        GlobalState[6] = (int16_t)Context->Clock->Seconds();
        GlobalState[5] = (int16_t)Context->Clock->Minutes;
        GlobalState[0] = (int16_t)Context->Clock->Hours;
        // TS1(sims): FreeSO GetGlobalValue reads Day of Month / Month / Year (globals 1, 7, 8) from the clock.
        GlobalState[1] = (int16_t)Context->Clock->DayOfMonth;
        GlobalState[7] = (int16_t)Context->Clock->Month;
        GlobalState[8] = (int16_t)Context->Clock->Year;
        GlobalState[4] = (int16_t)Context->Clock->TimeOfDay();
        Context->ObserveSpatialPeriod();
    };
    auto advanceClock = [&]() {
        const auto previousDay=Context->Clock->DayOfMonth;
        Context->Clock->Tick(TS1);
        publishClock();
        if (TS1 && Context->Clock->DayOfMonth!=previousDay) {
            // The original increments this short once at the ordinary day carry.
            const uint16_t bits=uint16_t(GlobalState[28])+uint16_t(1);
            GlobalState[28]=bits<=0x7fff ? int16_t(bits) : int16_t(int32_t(bits)-0x10000);
            TS1DailyObjects(*this);
            // FAMh statistical-history append is a separate source callback;
            // it is still unimplemented, not a second financial transaction.
            Primitives::VMTS1Budget::RolloverDay(this);
            Context->Clock->FinishCalendarCarry();
            GlobalState[1]=int16_t(Context->Clock->DayOfMonth);
            GlobalState[7]=int16_t(Context->Clock->Month);
            GlobalState[8]=int16_t(Context->Clock->Year);
        }
    };
    const bool restricted = !PortableFinishingSweep && TS1RestrictedDispatch();
    const bool continuingPortableSweep = TS1 && !restricted && PortableOwnerSweepPending();
    // TS1 dispatch observes the old time; the clock advances only after the
    // completed ordinary sweep. Keep the independent TSO order unchanged.
    if (TS1) {
        if (!continuingPortableSweep) publishClock();
    }
    else advanceClock();

#if defined(__vita__)
    namespace trace = FSO::Common::VitaLotTrace;
    const auto architectureStart = trace::Enabled ? trace::Now() : 0;
#endif
    if (!continuingPortableSweep) Context->Architecture()->Tick();
#if defined(__vita__)
    if (trace::Enabled) trace::Current.ArchitectureTotal += trace::Now() - architectureStart;
#endif

    std::vector<VMTS1RemovalRequest> legacyWaits;
    if (TS1) {
        for (const auto& request : TS1PendingRemovals) {
            if (request.PreserveLegacyWait) legacyWaits.push_back(request);
        }
    }
    {
        // Match the scheduler boundary, not the whole VM update: architecture
        // work and frontend queries outside this region clone check registers.
        struct EntityTickScope {
            bool& active;
            bool previous;
            explicit EntityTickScope(bool& value) : active(value), previous(value) { active = true; }
            ~EntityTickScope() { active = previous; }
        } running(EntityTickActive);
        if (TS1) {
            const auto dispatch = [&](VMEntity* obj) -> bool {
                // The DVD gates the whole virtual tick, including motive work.
                if (obj->Dead) return false;
                const uint32_t required = restricted ? 0x00030000u : 0x00010000u;
                const bool countingDown = (obj->TS1SchedulerState & required) == required &&
                    obj->TS1SchedulerDelay() > 0;
                if (!obj->TS1AdmitSchedulerTick(restricted)) {
                    // Native owner-side audio maintenance also refreshes pan
                    // and restarts finished loops (e.g. a sleeping stereo).
                    // Preserve only that existing adapter work on admitted
                    // countdown visits; no scripts/headlines/OD25 or virtual Tick.
                    if (countingDown && !obj->SoundThreads.empty()) {
                        obj->TickSounds();
                        return true;
                    }
                    return false;
                }
                if (std::any_of(legacyWaits.begin(), legacyWaits.end(),
                    [obj](const auto& request) {
                        return request.ID == obj->ObjectID && request.Identity == obj &&
                            HasTS1LegacyMainSleep(*obj);
                    })) return false;
                struct OwnerThread {
                    Engine::VMThread*& Slot;
                    ~OwnerThread() { Slot = nullptr; }
                };
                {
                    TS1DispatchingThread = obj->Thread.get();
                    OwnerThread runningThread{TS1DispatchingThread};
#if defined(__vita__)
                    const bool slowProbe = trace::SlowEntityProbe && PortableBudgetActive;
                    const bool measureEntity = trace::Enabled || slowProbe;
                    const auto entityStart = measureEntity ? trace::Now() : 0;
                    trace::VmEntityScope entityOperations;
                    const auto id = measureEntity ? obj->ObjectID : 0;
                    const auto guid = measureEntity && obj->Object && obj->Object->OBJ
                        ? obj->Object->OBJ->GUID : 0;
                    const auto* entry=slowProbe && obj->Thread && !obj->Thread->Stack.empty()
                        ? obj->Thread->Stack.back().get():nullptr;
                    const int routine=entry && entry->Routine?int(entry->Routine->ID):-1;
                    const int instruction=entry?int(entry->InstructionPointer):-1;
                    const auto startReads=slowProbe?resource_io_counters().reads.load(std::memory_order_relaxed):0;
                    const auto startBytes=slowProbe?resource_io_counters().bytes.load(std::memory_order_relaxed):0;
#endif
                    obj->Tick();
#if defined(__vita__)
                    if (measureEntity) {
                        const auto ended=trace::Now();
                        const auto elapsed=ended-entityStart;
                        if (slowProbe && elapsed>=400000) {
                            const auto reads=resource_io_counters().reads.load(std::memory_order_relaxed)-startReads;
                            const auto bytes=resource_io_counters().bytes.load(std::memory_order_relaxed)-startBytes;
                            std::printf("[vita-slow-entity] tick=%lld entity=%d guid=%08x entry_bhav=%d entry_ip=%d at_us=%llu elapsed_us=%llu process_direct_reads=%llu process_direct_bytes=%llu\n",
                                static_cast<long long>(Context->Clock->Ticks),int(id),unsigned(guid),routine,instruction,
                                static_cast<unsigned long long>(ended),static_cast<unsigned long long>(elapsed),
                                static_cast<unsigned long long>(reads),static_cast<unsigned long long>(bytes));
                        }
                        if (trace::Enabled && elapsed > trace::Current.EntityMax) {
                            trace::Current.EntityMax = elapsed;
                            trace::Current.EntityId = id;
                            trace::Current.EntityGuid = guid;
                            trace::Current.EntityOperationTotal=entityOperations.Ledger.Total;
                            trace::Current.EntityOperationMax=entityOperations.Ledger.Max;
                            trace::Current.EntityOperationCalls=entityOperations.Ledger.Calls;
                            trace::Current.EntityOperationId=entityOperations.Ledger.Id;
                        }
                    }
#endif
                }
                if (obj->TS1SchedulerState & TS1BreakpointPending) {
                    TS1InterruptedSlot = obj->ObjectID;
                    RecoverTS1Breakpoint(*obj);
                }
                return true;
            };
            // DVD 46d66f snapshots the slot limit and reads each live entry.
            // Skip empty slots via the sorted list. A mutation can shift the
            // index, so resume strictly after the ID already visited.
            const auto limit = continuingPortableSweep ? PortableOwnerLimit :
                std::max(TS1ObjectTableExtent, Entities.empty() ? int16_t(0) : Entities.back()->ObjectID);
            const auto resume = TS1InterruptedSlot ? TS1InterruptedSlot :
                (continuingPortableSweep ? PortableOwnerCursor : int16_t(0));
            TS1InterruptedSlot = 0;
            size_t index = resume ? size_t(std::lower_bound(Entities.begin(), Entities.end(), resume,
                [](const VMEntity* candidate, int16_t id) { return candidate->ObjectID < id; }) - Entities.begin()) : 0;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
            const bool prefetch=FSO::Common::TS1TickPolicy::PrefetchOwners &&
                PortableAtomicOwners && PortableBudgetActive && !restricted;
#endif
            while (index < Entities.size()) {
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
                // Warm the next scheduler records without retaining pointers
                // across dispatch. A script can replace or remove any owner.
                if (prefetch && index+4<Entities.size()) {
                    const auto* ahead=Entities[index+4];
                    __builtin_prefetch(&ahead->ObjectID,0,0);
                    __builtin_prefetch(&ahead->TS1SchedulerState,0,0);
                    __builtin_prefetch(&ahead->SoundThreads,0,0);
                }
#endif
                auto* obj = Entities[index];
                const auto id = obj->ObjectID;
                if (id > limit) break;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
                // Silent countdown cannot mutate the object table. Keep every
                // deadline boundary, audio visit and restricted pass on dispatch.
                if (FSO::Common::TS1TickPolicy::SilentCountdown && PortableAtomicOwners &&
                    PortableBudgetActive && !restricted && id > 0 && !obj->Dead &&
                    (obj->TS1SchedulerState & 0x00010000u) && obj->TS1SchedulerDelay() > 0 &&
                    obj->SoundThreads.empty() && (index + 1) % 16 != 0) {
                    obj->TS1SchedulerState &= ~TS1BreakpointPending;
                    obj->TS1AdmitSchedulerTick();
                    ++index;
                    continue;
                }
#endif
                bool worked = false;
                if (id > 0) {
                    // A fault ends this pass before clock advance and deferred
                    // removals. The next owner pass resumes at the same slot.
                    obj->TS1SchedulerState &= ~TS1BreakpointPending;
                    worked = dispatch(obj);
                    if (TS1InterruptedSlot) return;
                }
                if (index < Entities.size() && Entities[index]->ObjectID == id) {
                    ++index;
                } else {
                    index = std::upper_bound(Entities.begin(), Entities.end(), id,
                        [](int16_t visited, const VMEntity* candidate) {
                            return visited < candidate->ObjectID;
                        }) - Entities.begin();
                }
                if (!restricted && PortableBudgetActive && index < Entities.size() &&
                        Entities[index]->ObjectID <= limit && (worked || index % 16 == 0) &&
                        (PortableAtomicOwners ? PortableYieldAfterOwner() : PortableDeadlineReached())) {
                    PortableOwnerCursor = Entities[index]->ObjectID;
                    PortableOwnerLimit = limit;
                    ++PortablePacing.PartialSweeps;
                    return;
                }
            }
            if (!restricted && (PortableBudgetActive || continuingPortableSweep)) {
                PortableOwnerCursor = PortableOwnerLimit = 0;
                ++PortablePacing.CompletedSweeps;
            }
        } else {
            const auto snapshot = Entities;
            for (auto* obj : snapshot) {
                Context->NextRandom(1);
                obj->Tick();
            }
        }
    }
    if (TS1 && !restricted) advanceClock();
    // DVD46d461 passes !ordinary to441311. Queued script removals remain
    // pending during restricted scans and are drained after an ordinary one.
    if (TS1 && !restricted) DrainTS1Removals();
    if (TS1 && !restricted) Engine::Utils::VMTS1Travel::KeepSelectedSim(this); // FIX(sims) H1
    //Context.SetToNextCache.VerifyPositions(); use only for debug!
}

/// Adds an entity to this Virtual Machine.
void VM::AddEntity(VMEntity* entity) {
    // TS1(sims): a saved object being restored takes its saved id (see PendingIDsByGUID).
    bool pending = false;
    if (!PendingIDsByGUID.empty() && entity->Object != nullptr && entity->Object->OBJ != nullptr) {
        auto pit = PendingIDsByGUID.find(entity->Object->OBJ->GUID);
        if (pit != PendingIDsByGUID.end() && pit->second > 0 && ObjectsById.find(pit->second) == ObjectsById.end()) {
            entity->ObjectID = pit->second;
            ReservedObjectIDs.erase(pit->second);
            PendingIDsByGUID.erase(pit);
            pending = true;
        }
    }
    if (!pending) {
        if (ObjectId <= 0 || ObjectsById.count(ObjectId) || ReservedObjectIDs.count(ObjectId))
            ObjectId = NextObjID();
        if (ObjectId == 0) throw std::overflow_error("No free object IDs");
        entity->ObjectID = ObjectId;
    }
    ObjectsById[entity->ObjectID] = entity;
    if (TS1) TS1ObjectTableExtent = std::max(TS1ObjectTableExtent, entity->ObjectID);
    AddToObjList(this->Entities, entity);
    if(VMContext::EventEnvironmentObjects)Context->MarkEnvironmentObject(entity->ObjectID);
    if (TS1 && TS1ObjectManagerOrderKnown && !entity->GhostImage && !entity->Dead &&
        entity->Object && entity->Object->OBJ)
        TS1ObjectManagerOrder.insert(TS1ObjectManagerOrder.begin(), entity);
    if (!entity->GhostImage) Context->SetToNextCache->NewObject(entity);
    if (TS1 && !entity->GhostImage) Context->TS1EnsureHierarchy(entity);
    ObjectId = NextObjID();
}

bool VM::CanAllocateTS1ObjectIDs(const uint32_t* guids, size_t count) const {
    constexpr size_t capacity = std::numeric_limits<int16_t>::max();
    if (count == 0) return true;
    if (ObjectsById.size() >= capacity || count > capacity - ObjectsById.size()) return false;
    // Most lots have enough room even if every saved reservation occupies a slot.
    if (count + ObjectsById.size() + ReservedObjectIDs.size() <= capacity) return true;
    size_t available = capacity - ObjectsById.size();
    for (const auto id : ReservedObjectIDs)
        if (id > 0 && !ObjectsById.count(id)) --available;
    if (count <= available) return true;
    // A saved member can claim its own reserved ID, but no two members can
    // claim the same identity.
    std::unordered_set<int16_t> claimed;
    for (size_t i = 0; i < count; ++i) {
        const auto saved = PendingIDsByGUID.find(guids[i]);
        if (saved != PendingIDsByGUID.end() && saved->second > 0 &&
            ReservedObjectIDs.count(saved->second) && !ObjectsById.count(saved->second))
            claimed.insert(saved->second);
    }
    return count - claimed.size() <= available;
}

void VM::AddToObjList(std::vector<VMEntity*>& list, VMEntity* entity) {
    if (list.size() == 0) { list.push_back(entity); return; }
    int id = entity->ObjectID - 1;
    int max = (int)list.size() - 1;
    int min = 0;
    while (max - 1 > min) {
        int mid = (max + min) / 2;
        int nid = list[mid]->ObjectID;
        if (id < nid) max = mid;
        else min = mid;
    }
    int index = (list[min]->ObjectID > id) ? min : ((list[max]->ObjectID > id) ? max : max + 1);
    list.insert(list.begin() + index, entity);
}

void VM::ValidateTS1ObjectManagerOrder() const {
    if (!TS1ObjectManagerOrderKnown) {
        if (!TS1ObjectManagerOrder.empty())
            throw std::runtime_error("TS1 manager: unknown order retains entries");
        return;
    }
    std::unordered_set<const VMEntity*> domain;
    for (auto* entity : Entities)
        if (entity && !entity->Dead && !entity->GhostImage && entity->Object && entity->Object->OBJ)
            if (!domain.insert(entity).second)
                throw std::runtime_error("TS1 manager: duplicate live instance");
    if (domain.size() != TS1ObjectManagerOrder.size())
        throw std::runtime_error("TS1 manager: incomplete ordered instance domain");
    for (auto* entity : TS1ObjectManagerOrder) {
        if (!entity || !domain.erase(entity) || entity->ObjectID <= 0 ||
            !entity->Object->OBJ->GUID)
            throw std::runtime_error("TS1 manager: invalid ordered instance");
        const auto found = ObjectsById.find(entity->ObjectID);
        if (found == ObjectsById.end() || found->second != entity)
            throw std::runtime_error("TS1 manager: ordered identity was replaced");
    }
}

bool VM::HasTS1ObjectIdentity(int16_t id, uint32_t guid) const {
    const auto matches = [=](const VMEntity* entity) {
        return entity && !entity->GhostImage && !entity->Dead && entity->ObjectID == id && entity->Object && entity->Object->OBJ &&
            entity->Object->OBJ->GUID == guid;
    };
    // Owned ghosts and sandbox temporaries are not deletion evidence. Only
    // the exact genuine registration removed through RemoveEntity qualifies.
    return std::any_of(Entities.begin(), Entities.end(), matches) ||
        std::any_of(TS1RemovedObjectIdentities.begin(), TS1RemovedObjectIdentities.end(),
            [=](const auto& identity) { return identity.ID == id && identity.GUID == guid; });
}

void VM::RecordTS1DemolishedIdentity(int16_t id, uint32_t guid) {
    if (!TS1 || !Utils::VMLotDemolitionScope::Active(this) || id <= 0 || !guid || GetObjectById(id))
        throw std::runtime_error("Demolition cannot retire an unverified saved instance");
    TS1RemovedObjectIdentities.push_back({id, guid});
}

int16_t VM::ReadTS1ObjectTableExtent(const FSO::Files::Formats::IFF::Chunks::OBJM& objects) {
    if (!objects.ChunkParent) return 0;
    int16_t savedExtent = 0;
    for (const auto* extent : objects.ChunkParent->List<FSO::Files::Formats::IFF::Chunks::ODSE>()) {
        // An older port can carry this optional chunk forward after changing ObjM.
        if (!extent->Recognized || extent->ObjmSignature != objects.SourceSignature) continue;
        if (extent->ChunkID != 1 || savedExtent != 0 || extent->Extent <= 0)
            throw std::runtime_error("TS1 manager: invalid dispatch table extent");
        for (const auto& record : objects.ObjectData)
            if (record.first > extent->Extent)
                throw std::runtime_error("TS1 manager: dispatch extent below saved object ID");
        savedExtent = extent->Extent;
    }
    return savedExtent;
}

bool VM::EstablishTS1ObjectManagerOrderFromClassic(
    const FSO::Files::Formats::IFF::Chunks::OBJM& objects,
    const std::unordered_set<int16_t>& demolishedInstances) {
    if (!TS1) return false;
    if (!objects.Decoded) {
        TS1ObjectManagerOrderKnown = false;
        TS1ObjectManagerOrder.clear();
        return false;
    }
    TS1ObjectTableExtent = std::max(TS1ObjectTableExtent, ReadTS1ObjectTableExtent(objects));
    if (objects.RecordOrder.size() != objects.ObjectData.size())
        throw std::runtime_error("TS1 manager: incomplete classic record order");
    std::unordered_set<int32_t> saved;
    std::vector<VMEntity*> suffix;
    bool complete = true;
    for (const auto id : objects.RecordOrder) {
        const auto record = objects.ObjectData.find(id);
        if (id <= 0 || id > 32767 || !saved.insert(id).second || record == objects.ObjectData.end())
            throw std::runtime_error("TS1 manager: invalid classic ordered identity");
        auto* entity = GetObjectById(int16_t(id));
        const auto expectedGUID = record->second.Instance && record->second.Instance->OBJT
            ? record->second.Instance->OBJT->GUID : record->second.GUID;
        if (!entity && Utils::VMLotDemolitionScope::Active(this) && demolishedInstances.count(int16_t(id)))
            continue;
        if (!entity || entity->Dead || entity->GhostImage || !entity->Object || !entity->Object->OBJ ||
            entity->Object->OBJ->GUID != expectedGUID) {
            complete = false; continue;
        }
        suffix.push_back(entity);
    }
    // The original reads saved people in record order and appends anything
    // registered later. Native saves can preserve a different live order.
    auto& persons = Context->SetToNextCache->TS1Persons;
    const FSO::Files::Formats::IFF::Chunks::ODPO* savedPersons = nullptr;
    if (objects.ChunkParent) {
        for (const auto* order : objects.ChunkParent->List<FSO::Files::Formats::IFF::Chunks::ODPO>()) {
            if (!order->Recognized || order->ObjmSignature != objects.SourceSignature) continue;
            if (savedPersons || order->ChunkID != 1)
                throw std::runtime_error("TS1 person registry: ambiguous saved order");
            if (!order->Valid) throw std::runtime_error("TS1 person registry: malformed saved order");
            savedPersons = order;
        }
    }
    std::vector<VMEntity*> restoredPersons;
    restoredPersons.reserve(persons.size());
    std::unordered_set<VMEntity*> registered(persons.begin(), persons.end());
    auto appendPerson = [&](VMEntity* entity) {
        if (registered.erase(entity)) restoredPersons.push_back(entity);
    };
    if (savedPersons) {
        std::unordered_set<int16_t> seen;
        for (const auto id : savedPersons->Persons) {
            const auto record = objects.ObjectData.find(id);
            if (id <= 0 || !seen.insert(id).second || record == objects.ObjectData.end() ||
                !record->second.Instance || !record->second.Instance->HasPersonData)
                throw std::runtime_error("TS1 person registry: invalid saved identity");
            appendPerson(GetObjectById(id));
        }
        for (auto* entity : suffix) {
            if (registered.count(entity))
                throw std::runtime_error("TS1 person registry: incomplete saved order");
        }
    } else {
        for (auto* entity : suffix) appendPerson(entity);
    }
    for (auto* entity : persons) appendPerson(entity);
    persons.swap(restoredPersons);

    std::vector<VMEntity*> prepared;
    if (TS1ObjectManagerOrderKnown) {
        ValidateTS1ObjectManagerOrder();
        // Saved construction order is an adapter detail; only genuine births
        // retain prepend order ahead of the disk-ordered saved suffix.
        for (auto* entity : TS1ObjectManagerOrder)
            if (!saved.count(entity->ObjectID)) prepared.push_back(entity);
    } else {
        // Disk order is sufficient only when every live instance is saved.
        // There is no authoritative birth ordering for unknown extra objects.
        for (auto* entity : Entities)
            if (entity && !entity->Dead && !entity->GhostImage && entity->Object && entity->Object->OBJ &&
                !saved.count(entity->ObjectID)) complete = false;
    }
    if (!complete) {
        TS1ObjectManagerOrderKnown = false;
        TS1ObjectManagerOrder.clear();
        return false;
    }
    prepared.insert(prepared.end(), suffix.begin(), suffix.end());
    TS1ObjectManagerOrder.swap(prepared);
    TS1ObjectManagerOrderKnown = true;
    ValidateTS1ObjectManagerOrder();
    // A replaced visitor leaves under the Template Person GUID. Its original
    // saved instance must also be recognized on the next write of this lot.
    for (const auto& guest : objects.ClassicGuestReplacements)
        TS1RemovedObjectIdentities.push_back({int16_t(guest.first), guest.second.SavedGUID});
    for (const auto& [id, guid] : objects.ClassicAbsentPublicActors)
        TS1RemovedObjectIdentities.push_back({int16_t(id), guid});
    return true;
}

/// Removes an entity from this Virtual Machine.
bool VM::QueueTS1Removal(VMEntity* entity, bool scriptRequest) {
    if (!TS1 || !entity || entity->GhostImage ||
        (!EntityTickActive && !TS1DrainingRemovals && !scriptRequest)) return false;
    if (entity->Dead || entity == TS1RemovingNow) return true;
    if (GetObjectById(entity->ObjectID) != entity) return false;
    for (const auto& pending : TS1PendingRemovals)
        if (pending.ID == entity->ObjectID && pending.Identity == entity) return true;
    TS1PendingRemovals.push_back({entity->ObjectID,entity});
    // TS1 442f82 unplaces the target before the next script instruction.
    // Publish the freed container or tile successor while the target's
    // ID and outstanding uses are still valid.
    // Register the request first so pickup callbacks can request it again.
    if (scriptRequest && (entity->Container || Context->TS1SourceSlot(entity, 0)))
        entity->UnplaceTS1(Context);
    return true;
}

bool VM::CanCaptureTS1RemovalState() const {
    if (EntityTickActive || TS1InterruptedSlot || TS1DrainingRemovals || TS1InterpreterCalls!=0) return false;
    return std::none_of(Entities.begin(),Entities.end(),[](const VMEntity* entity) {
        return entity && entity->Thread && entity->Thread->TS1SynchronousCallRunning();
    });
}

bool VM::TS1ScriptImmediateMode() const {
    if (!EntityTickActive) return true;
    // The DVD's immediate wrapper temporarily clears the execution-mode byte,
    // including calls nested inside an ordinary object's dispatch.
    return std::any_of(Entities.begin(),Entities.end(),[](const VMEntity* entity) {
        return entity && entity->Thread && entity->Thread->TS1ImmediateCallRunning();
    });
}

std::vector<int16_t> VM::GetTS1PendingRemovalIDs() const {
    if (!CanCaptureTS1RemovalState())
        throw std::runtime_error("Object-removal dispatch is incomplete");
    std::vector<int16_t> ids;
    ids.reserve(TS1PendingRemovals.size());
    std::unordered_set<int16_t> seen;
    for (const auto& request:TS1PendingRemovals) {
        const auto found=ObjectsById.find(request.ID);
        if (!TS1 || request.ID<=0 || !request.Identity || found==ObjectsById.end() ||
            found->second!=request.Identity || request.Identity->ObjectID!=request.ID ||
            request.Identity->Dead || request.Identity->GhostImage || !request.Identity->Object ||
            !request.Identity->Object->OBJ || !request.Identity->Thread ||
            std::find(Entities.begin(),Entities.end(),request.Identity)==Entities.end() ||
            !seen.insert(request.ID).second)
            throw std::runtime_error("Invalid pending object-removal identity");
        ids.push_back(request.ID);
    }
    return ids;
}

std::deque<VMTS1RemovalRequest> VM::PrepareTS1PendingRemovalRestore(const std::vector<int16_t>& ids) const {
    if (!CanCaptureTS1RemovalState())
        throw std::runtime_error("Object-removal dispatch is incomplete");
    std::deque<VMTS1RemovalRequest> prepared;
    std::unordered_set<int16_t> seen;
    for (const auto id:ids) {
        const auto found=ObjectsById.find(id);
        const auto entity=found==ObjectsById.end()?nullptr:found->second;
        if (!TS1 || id<=0 || !entity || entity->ObjectID!=id || entity->Dead || entity->GhostImage ||
            !entity->Object || !entity->Object->OBJ || !entity->Thread ||
            std::find(Entities.begin(),Entities.end(),entity)==Entities.end() || !seen.insert(id).second)
            throw std::runtime_error("Invalid restored object-removal identity");
        prepared.push_back({id,entity});
    }
    return prepared;
}

void VM::CommitTS1PendingRemovalRestore(std::deque<VMTS1RemovalRequest>& prepared) noexcept {
    TS1PendingRemovals.swap(prepared);
}

void VM::PreserveTS1LegacyWaitsAfterNativeLoad() {
    // The next ordinary sweep can retire these objects while they are still
    // waiting. Keep the authored Sleep signed and the paused save bytes intact.
    // A new load re-derives this flag after the FIFO has been restored or
    // rebuilt by the Load callbacks.
    for (auto& request : TS1PendingRemovals) {
        const auto* entity = GetObjectById(request.ID);
        request.PreserveLegacyWait = entity && entity == request.Identity &&
            !entity->Dead && HasTS1LegacyMainSleep(*entity);
    }
}

void VM::DrainTS1Removals() {
    if (TS1DrainingRemovals || TS1PendingRemovals.empty()) return;
    struct Scope {
        VM& Owner;
        bool Complete = false;
        explicit Scope(VM& vm) : Owner(vm) { Owner.TS1DrainingRemovals=true; }
        // On failure retain the incomplete-drain barrier: no further sweep or
        // save may publish a partly removed group. A fresh lot load recovers.
        ~Scope() { if (Complete) { Owner.TS1RemovingNow=nullptr;Owner.TS1DrainingRemovals=false; } }
    } draining(*this);
    while (!TS1PendingRemovals.empty()) {
        const auto request=TS1PendingRemovals.front();
        TS1PendingRemovals.pop_front();
        auto* entity=GetObjectById(request.ID);
        if (entity!=request.Identity || !entity || entity->Dead) continue;
        TS1RemovingNow=entity;
        const bool detached = FSO::SimAntics::Utils::DetachTS1DynamicMultitile(*entity, Context);
        entity->Delete(!detached,Context);
        TS1RemovingNow=nullptr;
    }
    draining.Complete=true;
}

bool VM::RegisterTS1Tutorial(VMEntity* controller) {
    // 00444c08 accepts the first registration and rejects a second request.
    if (!TS1 || TS1TutorialController || !controller || controller->Dead ||
        GetObjectById(controller->ObjectID) != controller) return false;
    TS1TutorialController = controller;
    if (OnTS1TutorialRegistration) OnTS1TutorialRegistration(true);
    return true;
}

bool VM::UnregisterTS1Tutorial(VMEntity* controller) {
    if (!controller || TS1TutorialController != controller) return false;
    TS1TutorialController = nullptr;
    if (OnTS1TutorialRegistration) OnTS1TutorialRegistration(false);
    return true;
}

bool VM::RunTS1TutorialTree(VMEntity* controller, const char* name) {
    if (!controller || controller->Dead || !controller->Thread || !controller->TreeByName) return false;
    const auto tree = controller->TreeByName->find(name);
    if (tree == controller->TreeByName->end() || !tree->second.bhav) return false;
    auto frame = std::make_shared<Engine::VMStackFrame>();
    frame->Caller = frame->Callee = frame->StackObject = controller;
    frame->StackObjectRawID = controller->ObjectID;
    frame->CodeOwner = controller->Object;
    frame->Routine = Assemble(tree->second.bhav);
    auto& thread = *controller->Thread;
    const auto count = size_t(frame->Routine->Arguments);
    if (count > thread.TempRegisters.size()) return false;
    frame->Args.assign(std::max<size_t>(4, count), 0);
    std::copy_n(thread.TempRegisters.begin(), count, frame->Args.begin());
    return thread.RunTS1SynchronousCall(std::move(frame));
}

const VMEntity* VM::TS1TutorialHelpTarget() const {
    const auto* controller = TS1TutorialController;
    if (!controller || controller->Dead || !controller->TreeByName) return nullptr;
    const auto tree = controller->TreeByName->find("show situation info");
    return tree != controller->TreeByName->end() && tree->second.bhav ? controller : nullptr;
}

bool VM::ShowTS1TutorialSituation() {
    // DVD 00444cb3 forwards the help button to the registered controller.
    return RunTS1TutorialTree(TS1TutorialController, "show situation info");
}

void VM::PollTS1Tutorial(const std::function<bool(int16_t, int16_t)>& isSatisfied) {
    auto* controller = TS1TutorialController;
    if (!controller) return;
    // 00476675 asks the authored controller for its outstanding event and then
    // calls its acknowledgement only on a matching observation of the UI.
    if (!RunTS1TutorialTree(controller, "query wait event") || TS1TutorialController != controller) {
        isSatisfied(0, 0); // The original poll resets its observation when no event is offered.
        return;
    }
    const auto& temps = controller->Thread->TempRegisters;
    if (isSatisfied(temps[0], temps[1]) && TS1TutorialController == controller)
        RunTS1TutorialTree(controller, "got wait event");
}

int16_t VM::CancelTS1Tutorial() {
    auto* controller = TS1TutorialController;
    if (!controller) return 0;
    const auto id = controller->ObjectID;
    // 00429f1a calls the authored restore before removing the controller.
    if (GetObjectById(id) != controller || !RunTS1TutorialTree(controller, "cancel tutorial")) return 0;
    if (GetObjectById(id) == controller && !controller->Dead) controller->Delete(false, Context);
    return id;
}

void VM::SetTS1BuildBuyLock(const VMEntity* owner, bool locked) {
    if (!owner || owner->Dead || owner->GhostImage || GetObjectById(owner->ObjectID) != owner) return;
    const bool wasEnabled = TS1CanBuildBuy();
    if (locked) {
        TS1BuildBuyLocks.push_back(owner->ObjectID);
    } else {
        const auto lock = std::find(TS1BuildBuyLocks.begin(), TS1BuildBuyLocks.end(), owner->ObjectID);
        if (lock != TS1BuildBuyLocks.end()) TS1BuildBuyLocks.erase(lock);
    }
    if (TS1CanBuildBuy() != wasEnabled)
        Engine::Utils::VMTS1Travel::Signal(this, Engine::Utils::VMTS1Travel::EventBuildBuyChange, TS1CanBuildBuy());
}

void VM::RemoveEntity(VMEntity* entity) {
    UnregisterTS1Tutorial(entity);
    if (TS1 && HasTS1SelectionObjects() && entity &&
        GetObjectById(entity->ObjectID) == entity &&
        GetGlobalValue(Engine::Utils::VMTS1Neighbourhood::GLOBAL_SELECTED_PERSON) == entity->ObjectID) {
        SetGlobalValue(Engine::Utils::VMTS1Neighbourhood::GLOBAL_SELECTED_PERSON, 0);
    }
    const auto registered = entity ? ObjectsById.find(entity->ObjectID) : ObjectsById.end();
    if (!TS1BuildBuyLocks.empty() && registered != ObjectsById.end() && registered->second == entity) {
        const auto newEnd = std::remove(TS1BuildBuyLocks.begin(), TS1BuildBuyLocks.end(), entity->ObjectID);
        TS1BuildBuyLocks.erase(newEnd, TS1BuildBuyLocks.end());
        if (TS1CanBuildBuy())
            Engine::Utils::VMTS1Travel::Signal(this, Engine::Utils::VMTS1Travel::EventBuildBuyChange, 1);
    }
    if (TS1 && entity && !entity->GhostImage && entity->Object && entity->Object->OBJ &&
        registered != ObjectsById.end() && registered->second == entity) {
        const VMTS1ObjectIdentity identity{entity->ObjectID, entity->Object->OBJ->GUID};
        if (std::none_of(TS1RemovedObjectIdentities.begin(), TS1RemovedObjectIdentities.end(),
            [&](const auto& previous) { return previous.ID == identity.ID && previous.GUID == identity.GUID; }))
            TS1RemovedObjectIdentities.push_back(identity);
    }
    TS1ObjectManagerOrder.erase(std::remove(TS1ObjectManagerOrder.begin(),
        TS1ObjectManagerOrder.end(), entity), TS1ObjectManagerOrder.end());
    Context->RemoveSpatialEntity(entity);
    if (TS1 && entity) Context->TS1HierarchyNodes.erase(entity->ObjectID);
    if (TS1) for (auto other : Entities)
        if (other && other!=entity && other->Thread) other->Thread->TS1ObjectUseTargetRemoved(entity);
    if (TS1 && entity && entity->Thread) {
        if (dynamic_cast<VMAvatar*>(entity)) {
            const auto stack = entity->Thread->Stack;
            for (const auto& frame : stack)
                if (frame && frame->IsRoutingFrame())
                    static_cast<Engine::VMRoutingFrame*>(frame.get())->CancelTS1PassageRequest();
        }
        entity->Thread->DiscardTS1ObjectUses();
    }
    if (TS1) if (auto avatar = dynamic_cast<VMAvatar*>(entity)) {
        for (auto other : Entities) if (other && other->Thread)
            for (const auto& frame : other->Thread->Stack)
                if (frame && frame->IsRoutingFrame())
                    static_cast<Engine::VMRoutingFrame*>(frame.get())->ForgetAvatar(avatar);
    }
    auto it = std::find(Entities.begin(), Entities.end(), entity);
    if (it != Entities.end()) {
        if(VMContext::EventEnvironmentObjects)Context->MarkEnvironmentObject(entity->ObjectID);
        Context->SetToNextCache->RemoveObject(entity);
        Entities.erase(it);
        ObjectsById.erase(entity->ObjectID);
        if (ObjectId == 0 || entity->ObjectID < ObjectId) ObjectId = entity->ObjectID;
    }
    entity->Dead = true;
    Context->RemoveVisualActor(entity);
}

void VM::DeleteFromObjList(std::vector<VMEntity*>& list, VMEntity* entity) {
    if (list.size() == 0) { return; }
    int id = entity->ObjectID;
    int max = (int)list.size();
    int min = 0;
    while (max > min) {
        int mid = (max + min) / 2;
        int nid = list[mid]->ObjectID;
        if (id < nid) max = mid;
        else if (id == nid) {
            list.erase(list.begin() + mid); //found it
            return;
        }
        else min = mid + 1;
    }
    //list.RemoveAt(min);
}

/// Finds the next free object ID and remembers it for use when making another object.
int16_t VM::NextObjID() {
    constexpr int capacity = std::numeric_limits<int16_t>::max();
    if (ObjectsById.size() >= capacity) return 0;
    const int start = std::max(1, int(ObjectId));
    const auto available = [this](int id) {
        return !ObjectsById.count(int16_t(id)) && !ReservedObjectIDs.count(int16_t(id));
    };
    for (int id = start; id <= capacity; ++id)
        if (available(id)) return int16_t(id);
    // A load can release reserved slots below the cursor.
    for (int id = 1; id < start; ++id)
        if (available(id)) return int16_t(id);
    return 0;
}

int16_t VM::GetGlobalValue(uint16_t var) {
    // should this be in VMContext?
    // FIX(sims): FreeSO bounds globals by the array (TS1 has 38: Behavior.iff STR#129, 33 "Machine Level" ..
    // 37 "Filter Flags for Transit Screen" are read by the expansion packs' controllers). FreeSims capped at 32.
    if (var >= GlobalState.size()) throw std::runtime_error("Global Access out of bounds!");
    return GlobalState[var];
}

bool VM::SetGlobalValue(uint16_t var, int16_t value) {
    if (var >= GlobalState.size()) throw std::runtime_error("Global Access out of bounds!"); // FIX(sims): see Get
    const bool selectionChanged = var == Engine::Utils::VMTS1Neighbourhood::GLOBAL_SELECTED_PERSON &&
        GlobalState[var] != value;
    GlobalState[var] = value;
    if (selectionChanged) RefreshTS1SelectionAttachment();
    return true;
}

void VM::CreateTS1SelectionObjects() {
    if (!TS1 || !TS1ObjectManagerOrderKnown || Utils::VMLotDemolitionScope::Active(this)) return;
    using FSO::LotView::Model::Direction;
    using FSO::LotView::Model::LotTilePos;
    using FSO::LotView::Components::ObjectComponent;
    const auto create = [&](uint32_t guid) -> VMEntity* {
        auto* group = Context->CreateObjectInstance(guid, LotTilePos::OUT_OF_WORLD, Direction::NORTH, false);
        if (!group) return nullptr;
        auto* child = group->BaseObject();
        if (!child || child->Dead) return nullptr;
        child->SetFlag(VMEntityFlags::ShowDynObjNameInTooltip, true);
        if (auto* object = dynamic_cast<ObjectComponent*>(child->WorldUI.get())) object->DrawnByLotOverlay = true;
        return child;
    };
    // These are separately owned instances, even if the lot already
    // contains a saved object with the same resource GUID.
    if (!TS1SelectionCrystal || TS1SelectionCrystal->Dead) TS1SelectionCrystal = create(0x2f726fff);
    if (!TS1DateCrystal || TS1DateCrystal->Dead) TS1DateCrystal = create(0x0baa71c5);
    RefreshTS1SelectionAttachment();
}

bool VM::HasTS1SelectionObjects() const {
    return (TS1SelectionCrystal && !TS1SelectionCrystal->Dead) ||
           (TS1DateCrystal && !TS1DateCrystal->Dead);
}

void VM::RemoveTS1SelectionObjects() {
    // A custom interaction can refer to the manager-owned instances.
    // Reject before deletion can clear a queue or leave a dead stack target.
    const auto isOwned = [&](const VMEntity* object) {
        return object && !object->Dead &&
            (object == TS1SelectionCrystal || object == TS1DateCrystal);
    };
    const auto checkReference = [&](const VMEntity* object) {
        if (isOwned(object))
            throw std::runtime_error("Cannot save an active reference to a selection decoration");
    };
    for (const auto& request : TS1PendingRemovals) checkReference(request.Identity);
    for (const auto* entity : Entities) {
        if (!entity || entity->Dead || isOwned(entity) || !entity->Thread) continue;
        const auto& thread = *entity->Thread;
        checkReference(thread.TS1FlaggedUseTarget);
        for (const auto* interaction : {&thread.TS1LastInteraction, &thread.TS1RetainedCurrentInteraction}) {
            checkReference(GetObjectById(interaction->TargetID));
            checkReference(GetObjectById(interaction->Icon));
        }
        for (const auto& use : thread.TS1ObjectUses) checkReference(use.Target);
        for (const auto& action : thread.Queue) {
            if (!action) continue;
            checkReference(action->Callee);
            checkReference(action->IconOwner());
        }
        for (const auto& frame : thread.Stack) {
            if (!frame) continue;
            checkReference(frame->Caller);
            checkReference(frame->Callee);
            checkReference(frame->StackObject);
            if (frame->IsRoutingFrame()) {
                const auto& route = static_cast<const Engine::VMRoutingFrame&>(*frame);
                for (const auto* owned : {TS1SelectionCrystal, TS1DateCrystal}) {
                    if (isOwned(owned) && route.ReferencesTS1Object(*owned)) checkReference(owned);
                }
            }
        }
    }
    for (auto** owned : {&TS1SelectionCrystal, &TS1DateCrystal}) {
        auto* object = *owned;
        if (object && !object->Dead && GetObjectById(object->ObjectID) == object) object->Delete(false, Context);
        *owned = nullptr;
    }
}

void VM::DetachTS1SelectionFrom(const VMEntity& owner) {
    auto* object = TS1SelectionCrystal;
    if (object && !object->Dead && object->Container == &owner && GetObjectById(object->ObjectID) == object)
        object->UnplaceTS1(Context, false);
}

void VM::RefreshTS1SelectionAttachment(const VMAvatar* moved) {
    auto* object = TS1SelectionCrystal;
    if (!object || object->Dead || GetObjectById(object->ObjectID) != object) return;
    const auto selected = GetGlobalValue(Engine::Utils::VMTS1Neighbourhood::GLOBAL_SELECTED_PERSON);
    if (moved && moved->ObjectID != selected && object->Container != moved) return;
    auto* owner = dynamic_cast<VMAvatar*>(GetObjectById(selected));
    constexpr int headSlot = 1;
    constexpr int headSourceSlot = headSlot + 1;
    if (owner && !owner->Dead && !owner->GhostImage && Context->TS1CaptureRawLink(owner).Valid) {
        const auto* metadata = Context->TS1SourceSlotMetadata(owner, headSourceSlot);
        auto* physical = owner->GetSlot(headSlot);
        auto* source = Context->TS1SourceSlot(owner, headSourceSlot);
        if (metadata && (metadata->Flags & 2) && (!physical || physical == object) && (!source || source == object)) {
            if (object->Container != owner || object->ContainerSlot != headSlot)
                owner->PlaceInSlot(object, headSlot, true, Context);
            return;
        }
    }
    if (object->Container) object->UnplaceTS1(Context, false);
}

VMRoutine* VM::Assemble(BHAV* bhav) {
    auto& assembled = _Assembled();
    auto it = assembled.find(bhav);
    if (it != assembled.end()) return it->second.get();
    auto routine = Engine::VMTranslator::Assemble(this, bhav);
    auto result = routine.get();
    assembled[bhav] = std::move(routine);
    return result;
}

bool VM::ReleaseAssembled() { // TS1(sims): see VM.h
    if (!LiveVMs().empty()) return false;
    auto& assembled = _Assembled();
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    FSO::Common::TS1DefinitionEpoch::Invalidate();
#endif
    assembled.clear();
    std::unordered_map<BHAV*, std::unique_ptr<VMRoutine>>().swap(assembled);
    return true;
}

void VM::BHAVChanged(BHAV* bhav) {
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    FSO::Common::TS1DefinitionEpoch::Invalidate();
#endif
    bhav->RuntimeVer++;
    // NOTE: C# drops the cached routine; frames may still point at it, so we keep the old one alive
    // by leaking it into a graveyard instead of freeing it.
    static std::vector<std::unique_ptr<VMRoutine>> graveyard;
    auto& assembled = _Assembled();
    auto it = assembled.find(bhav);
    if (it != assembled.end()) { graveyard.push_back(std::move(it->second)); assembled.erase(it); }
    for (auto vm : LiveVMs()) vm->VM_OnBHAVChange();
}

void VM::SignalDialog(VMDialogInfo& info) {
    if (OnDialog) OnDialog(info);
}

std::unique_ptr<VMSandboxRestoreState> VM::Sandbox() {
    std::unique_ptr<VMSandboxRestoreState> state(new VMSandboxRestoreState());
    std::array<std::vector<int16_t>,2> privateHeads;
    for(size_t story=0;story<privateHeads.size();++story)
        privateHeads[story].assign(Context->SpatialTileHeads[story].size(),0);
    auto privateQueries=std::make_unique<VMSetToNextCache>(Context);
    state->Entities = Entities;
    state->ObjectId = ObjectId;
    state->TS1ObjectTableExtent = TS1ObjectTableExtent;
    state->ObjectsById = ObjectsById;
    state->SetToNext = std::move(Context->SetToNextCache);
    state->PendingRemovals = std::move(TS1PendingRemovals);
    state->TS1ObjectManagerOrderKnown = TS1ObjectManagerOrderKnown;
    state->TS1ObjectManagerOrder = std::move(TS1ObjectManagerOrder);
    state->TS1RemovedObjectIdentities = std::move(TS1RemovedObjectIdentities);
    state->TS1BuildBuyLocks = std::move(TS1BuildBuyLocks);
    state->TS1HierarchyNodes = std::move(Context->TS1HierarchyNodes);
    state->TS1TileHeads = std::move(Context->SpatialTileHeads);
    state->TS1HierarchyPublication = Context->TS1HierarchyPublication;
    Context->TS1HierarchyNodes.clear();
    Context->SpatialTileHeads=std::move(privateHeads);
    Context->TS1HierarchyPublication=false;
    TS1PendingRemovals.clear();

    Context->SetToNextCache=std::move(privateQueries);
    if(VMContext::EventEnvironmentObjects)Context->InvalidateEnvironmentObjectInputs();
    Entities.clear();
    ObjectsById.clear();
    ObjectId = 1;
    TS1ObjectTableExtent = 0;
    TS1ObjectManagerOrder.clear();
    TS1ObjectManagerOrderKnown = TS1;
    TS1RemovedObjectIdentities.clear();
    TS1BuildBuyLocks.clear();

    return state;
}

void VM::SandboxRestore(std::unique_ptr<VMSandboxRestoreState> state) {
    if(VMContext::EventEnvironmentObjects)Context->InvalidateEnvironmentObjectInputs();
    Entities = std::move(state->Entities);
    ObjectsById = std::move(state->ObjectsById);
    ObjectId = state->ObjectId;
    TS1ObjectTableExtent = state->TS1ObjectTableExtent;
    Context->SetToNextCache = std::move(state->SetToNext);
    TS1PendingRemovals = std::move(state->PendingRemovals);
    TS1ObjectManagerOrder = std::move(state->TS1ObjectManagerOrder);
    TS1ObjectManagerOrderKnown = state->TS1ObjectManagerOrderKnown;
    TS1RemovedObjectIdentities = std::move(state->TS1RemovedObjectIdentities);
    TS1BuildBuyLocks = std::move(state->TS1BuildBuyLocks);
    Context->TS1HierarchyNodes=std::move(state->TS1HierarchyNodes);
    Context->SpatialTileHeads=std::move(state->TS1TileHeads);
    Context->TS1HierarchyPublication=state->TS1HierarchyPublication;
}

void VM::BreakpointHit(VMEntity* entity) {
    if (!OnBreakpoint) entity->Thread->ThreadBreak = Engine::VMThreadBreakMode::Active; //no handler..
    else OnBreakpoint(entity);
}

}}
