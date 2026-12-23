// SPDX-License-Identifier: MPL-2.0
#include "simantics/utils/VMTS1InteractionCheckpoint.h"
#include "simantics/utils/VMTS1BehaviorIdentity.h"
#include "simantics/utils/VMTS1ActionIcon.h"
#include "simantics/engine/VMTS1Neighbourhood.h"
#include "simantics/engine/VMTS1Travel.h"
#include "files/formats/iff/chunks/ODHI.h"
#include "files/formats/iff/chunks/ODMP.h"
#include "simantics/utils/VMTS1MotivePersistence.h"
#include "simantics/utils/VMTS1SchedulerState.h"
#include "simantics/utils/VMTS1SpatialCheckpoint.h"
#include "simantics/utils/VMTS1HierarchyPersistence.h"
#include "simantics/utils/VMTS1BudgetPersistence.h"
#include "simantics/utils/VMLotDemolitionScope.h"
#include "simantics/primitives/VMTS1Budget.h"
#include "simantics/primitives/VMAnimateSim.h"
#include "simantics/primitives/VMCreateObjectInstance.h"
#include "simantics/primitives/VMExpression.h"
#include "files/formats/iff/chunks/SIMI.h"
#include "files/formats/iff/IffRawFile.h"
#include "files/formats/iff/IffFile.h"
#include "files/Hash.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "files/formats/iff/chunks/FAMI.h"
#include "files/formats/iff/chunks/GLOB.h"
#include "simantics/VMClock.h"
#include "vitaboy/content/TS1AvatarProvider.h"
#include "simantics/model/VMStackObjectVariable.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/engine/TS1SlotGeometry.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMRoutingFrame.h"
#include "simantics/engine/TS1RouteContinuation.h"
#include "simantics/engine/VMTS1RelativePosition.h"
#include "simantics/engine/VMActionCallback.h"
#include "simantics/engine/VMTS1MotiveDecay.h"
#include "simantics/primitives/VMDialogPrivateStrings.h"
#include "simantics/primitives/VMRunTreeByName.h"
#include "simantics/engine/VMDialogHandler.h"
#include <string_view>
#include <charconv>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <map>
#include <set>
#include <stdexcept>
#include <type_traits>
#include <sstream>
#include <limits>
#include <cstdlib>
#include "files/formats/iff/chunks/OBJT.h"

namespace FSO { namespace SimAntics { namespace Engine { namespace Utils {
using namespace Files::Formats::IFF;
using namespace Files::Formats::IFF::Chunks;
using Model::VMAnimationState;

namespace {
void Require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error("Interaction checkpoint: " + why);
}

// The DVD retires its Current record only after its object-use list empties.
// An earlier trade may already have returned while its caller still owns the
// same object through a named call. Admit this shape only with the authored
// call and action identities intact, and never put it on the executable queue.
bool IsRetainedClassicInteraction(const VMThread& thread, const OBJMInteraction& current) {
    if (!current.IsValid() || current.CallerID != thread.GetEntity()->ObjectID ||
        current.UID < 0 || current.UID > 65535 || current.Priority < -32768 ||
        current.Priority > 32767 || current.ActionTreeID <= 0) return false;
    for (const auto& frame : thread.Stack) {
        if (frame && (frame->SpecialResult == VMSpecialResult::Interaction ||
                      (frame->Routine && frame->Routine->ID == uint16_t(current.ActionTreeID)))) return false;
    }
    for (const auto& use : thread.TS1ObjectUses) {
        auto* target = use.Target;
        if (!target || target->ObjectID != current.TargetID || use.StackDepth < 2 ||
            size_t(use.StackDepth) > thread.Stack.size()) continue;
        const auto& parent = *thread.Stack[size_t(use.StackDepth - 2)];
        const auto& child = *thread.Stack[size_t(use.StackDepth - 1)];
        if (!parent.Routine || parent.InstructionPointer >= parent.Routine->Instructions.size()) continue;
        const auto& instruction = parent.Routine->Instructions[parent.InstructionPointer];
        if (instruction.Opcode != 28 || parent.StackObject != target || child.CodeOwner != target->Object ||
            !child.Routine || !target->TreeByName || !target->TreeTable) continue;
        const auto* operand = static_cast<const Primitives::VMRunTreeByNameOperand*>(instruction.Operand.get());
        if (!operand || operand->Destination != 2 || !operand->StringID) continue;
        auto* global = parent.Global();
        auto* resource = operand->StringScope == 1
            ? (global ? global->Resource : nullptr) : parent.ScopeResource();
        if (!resource) continue;
        auto* strings = operand->StringScope != 1 && parent.Routine->ID >= 8192 && resource->SemiGlobal
            ? resource->SemiGlobal->Get<STR>(operand->StringTable) : nullptr;
        if (!strings) strings = resource->Get<STR>(operand->StringTable);
        std::string name;
        if (!strings || !strings->TryGetString(operand->StringID - 1, STRLangCode::Default, name)) continue;
        const auto named = target->TreeByName->find(name);
        const auto action = target->TreeTable->InteractionByIndex.find(uint32_t(current.TTAIndex));
        if (named != target->TreeByName->end() && named->second.bhav == child.Routine->Chunk &&
            action != target->TreeTable->InteractionByIndex.end() &&
            action->second->ActionFunction == uint16_t(current.ActionTreeID)) return true;
    }
    return false;
}

constexpr uint32_t socialProxyGuid = 0x9f4b8924;
constexpr size_t socialRecipient = 0, socialInitiator = 6;
constexpr size_t socialCancelRecipient = 13, socialCancelInitiator = 22;

void RestoreGreetingProxy(VMEntity* social, VMContext* context, bool hadActiveUse) {
    if (!hadActiveUse) {
        social->SetAttribute(socialCancelRecipient,1);
        social->SetAttribute(socialCancelInitiator,1);
        return;
    }
    // An active greeting's helper returns to its fresh authored state.
    // This definition has Init and Main, but no Reset tree.
    social->Reset(context);
    for (size_t i = 0; i < social->AttributeData().size(); ++i)
        social->SetAttribute(int32_t(i), 0);
    social->RunTS1InitEntry(context, false);
}

// One field order for capture and restore. Only prepare ever writes a field.
// Counts precede bounded allocations. Integers and IEEE floats are little endian.
class Archive {
public:
    st::Writer* out = nullptr;
    st::Reader* in = nullptr;
    explicit Archive(st::Writer& writer) : out(&writer) {}
    explicit Archive(st::Reader& reader) : in(&reader) {}

    template<class T> void value(T& data) {
        static_assert(std::is_arithmetic<T>::value || std::is_enum<T>::value, "scalar field");
        if constexpr (std::is_same<T, bool>::value) {
            if (out) out->WriteByte(data ? 1 : 0);
            else { auto b = in->u8(); Require(b <= 1, "invalid boolean"); data = b != 0; }
        } else {
            using Bits = std::conditional_t<sizeof(T)==8, uint64_t,
                std::conditional_t<sizeof(T)==4, uint32_t, std::conditional_t<sizeof(T)==2, uint16_t, uint8_t>>>;
            Bits bits{};
            if (out) {
                std::memcpy(&bits, &data, sizeof(data));
                if constexpr (sizeof(T)==8) { out->WriteUInt32(static_cast<uint32_t>(bits)); out->WriteUInt32(bits >> 32); }
                if constexpr (sizeof(T)==4) out->WriteUInt32(bits);
                if constexpr (sizeof(T)==2) out->WriteUInt16(bits);
                if constexpr (sizeof(T)==1) out->WriteByte(bits);
            } else {
                if constexpr (sizeof(T)==8) { bits = in->u32(); bits |= uint64_t(in->u32()) << 32; }
                if constexpr (sizeof(T)==4) bits = in->u32();
                if constexpr (sizeof(T)==2) bits = in->u16();
                if constexpr (sizeof(T)==1) bits = in->u8();
                std::memcpy(&data, &bits, sizeof(data));
            }
            if constexpr (std::is_floating_point<T>::value) Require(std::isfinite(data), "non-finite value");
        }
    }
    uint32_t count(size_t size, uint32_t limit) {
        Require(size <= limit, "collection exceeds limit");
        uint32_t n = static_cast<uint32_t>(size);
        value(n);
        Require(n <= limit, "invalid collection size");
        return n;
    }
    void string(std::string& s, uint32_t limit = 65535) {
        auto n = count(s.size(), limit);
        if (out) out->WriteBytes(reinterpret_cast<const uint8_t*>(s.data()), n);
        else s = in->cstr(n, false);
    }
    template<class C> void scalars(C& list) { for (auto& x : list) value(x); }
    template<class T> void vector(std::vector<T>& list, uint32_t limit) {
        auto n = count(list.size(), limit);
        if (in) list.resize(n);
        scalars(list);
    }
};

uint32_t RouteRoomSignature(const VMContext& context) {
    st::Writer data(st::Endian::Little);
    data.WriteUInt32(uint32_t(context.EnvironmentMaps.size()));
    for (const auto& story : context.EnvironmentMaps) {
        data.WriteUInt32(uint32_t(story.size()));
        for (const auto cell : story) data.WriteUInt32(cell);
    }
    data.WriteUInt32(uint32_t(context.EnvironmentRooms.size()));
    for (const auto& room : context.EnvironmentRooms) {
        data.WriteUInt16(room.CanonicalID);data.WriteByte(room.Story);
        data.WriteUInt32(uint32_t(room.SpatialTileOrder.size()));
        for (const auto tile : room.SpatialTileOrder) data.WriteUInt32(uint32_t(tile));
    }
    return Files::Hash::CalculateHash(data.ToArray());
}

// Counts are source room-manager state, not a fresh entity query. Bind their
// identities and tile-visit multiplicity before staging a native continuation.
void RouteRoomCounts(Archive& io, const VMContext& context, std::vector<int32_t>& counts) {
    uint32_t signature=RouteRoomSignature(context), stored=signature;
    io.value(stored);Require(stored==signature,"route room geometry changed");
    const auto n=io.count(counts.size(),2049); // 2048 canonical rooms plus native sentinel.
    Require(n==context.EnvironmentRooms.size(),"route room count domain changed");
    if (io.in) counts.resize(n);
    for (size_t i=0;i<n;++i) {
        auto canonical=context.EnvironmentRooms[i].CanonicalID;
        auto story=context.EnvironmentRooms[i].Story;
        const auto expectedID=canonical;
        const auto expectedStory=story;
        io.value(canonical);io.value(story);io.value(counts[i]);
        Require(canonical==expectedID && story==expectedStory,"route room identity changed");
        Require(counts[i]>=0,"negative cached route object count");
    }
}

uint32_t BehaviorSignature(BHAV& tree) {
    return TS1BehaviorSignature(tree);
}

uint32_t AnimationSignature(const Vitaboy::Animation& anim, const VMAnimationState& full,
                            uint32_t version = VMTS1InteractionCheckpoint::CurrentVersion) {
    st::Writer bytes(st::Endian::Little);
    bytes.WriteInt32(anim.NumFrames());
    bytes.WriteFloat(anim.Duration);
    // A resumed source-time walk also depends on the asset's displacement.
    // Older checkpoints retain their original signature algorithm.
    if (version >= 15) bytes.WriteFloat(anim.Distance);
    // Include every property's order, timestamp and payload, including non-xevt
    // sounds, gestures, suits and accessories which the avatar itself consumes.
    for (const auto& tp : full.TimePropertyLists) {
        bytes.WriteUInt32(tp.ID);
        bytes.WriteUInt32(tp.Properties.Items.size());
        for (const auto& item : tp.Properties.Items) {
            bytes.WriteUInt32(item.KeyPairs.size());
            for (const auto& kv : item.KeyPairs) {
                bytes.WriteVariableLengthPascalString(kv.first);
                bytes.WriteVariableLengthPascalString(kv.second);
            }
        }
    }
    if (version >= 21) {
        // Source cursors address authored motion/group/item positions. A flat
        // time-sorted table alone cannot bind them to their original bones.
        auto property=[&](const Vitaboy::PropertyList& list) {
            bytes.WriteUInt32(uint32_t(list.Items.size()));
            for (const auto& item:list.Items) {
                bytes.WriteUInt32(uint32_t(item.KeyPairs.size()));
                for (const auto& pair:item.KeyPairs) {
                    bytes.WriteVariableLengthPascalString(pair.first);
                    bytes.WriteVariableLengthPascalString(pair.second);
                }
            }
        };
        bytes.WriteUInt32(uint32_t(anim.Motions.size()));
        for (const auto& motion:anim.Motions) {
            bytes.WriteVariableLengthPascalString(motion.BoneName);
            bytes.WriteUInt32(motion.FrameCount);bytes.WriteFloat(motion.Duration);
            bytes.WriteByte(motion.HasTranslation?1:0);bytes.WriteByte(motion.HasRotation?1:0);
            bytes.WriteUInt32(motion.FirstTranslationIndex);bytes.WriteUInt32(motion.FirstRotationIndex);
            bytes.WriteUInt32(uint32_t(motion.Properties.size()));
            for (const auto& list:motion.Properties) property(list);
            bytes.WriteUInt32(uint32_t(motion.TimeProperties.size()));
            for (const auto& group:motion.TimeProperties) {
                bytes.WriteUInt32(uint32_t(group.Items.size()));
                for (const auto& item:group.Items) {
                    bytes.WriteUInt32(item.ID);property(item.Properties);
                }
            }
        }
    }
    return Files::Hash::CalculateHash(bytes.ToArray());
}

struct AvatarRecord {
    Routing::TS1MotionRequest modelMotion;
    std::shared_ptr<VMRoutingFrame> routeTail;
    Model::VMTS1AnimationControllerState animationController;
    std::vector<std::shared_ptr<VMAnimationState>> animations;
    std::shared_ptr<VMAnimationState> terminalPose;
    std::shared_ptr<VMAnimationState> carry;
    std::shared_ptr<VMAnimationState> background;
    int16_t backgroundPosture = -1;
    bool rawAnimationClock = false, hurryableAnimation = false, motionPositionKnown = false;
    float motionX = 0, motionY = 0, motionRate = 1;
    int16_t motionPublishedX = 0, motionPublishedY = 0;
    int8_t motionLevel = 0;
    int64_t motionRateTick = -1;
    std::array<int16_t,101> person{};
    std::array<int16_t,16> motives{};
    std::array<MotivePersistence::LegacyChange,16> changes{};
    MotivePersistence::State precision;
    std::array<int16_t,7> decayFractions{};
    int32_t decayMinute = 0, killTimeout = -1;
    int32_t leftHand = 0, rightHand = 0;
    float direction = 0;
    st::Vector3 velocity;
    uint64_t body = 0, head = 0;
    VMAvatarDefaultSuits suits{false};
    Model::VMTS1BodyPart bodyPart, headPart;
    std::vector<std::string> accessories;
    int16_t renderFlags = 0;
    bool hasFootprint = false;
    int32_t minX=0, minY=0, maxX=0, maxY=0;
};
struct Record {
    VMEntity* entity = nullptr;
    std::unique_ptr<VMThread> preparedThread;
    std::vector<int16_t> attributes, objectData, list;
    uint64_t sprites = 0, sprites2 = 0;
    int16_t mainParam = 0, mainStack = 0, slot = -1;
    uint32_t schedulerState = 0x0001ffffu;
    LotView::Model::LotTilePos position;
    VMEntity* container = nullptr;
    std::vector<VMEntity*> slots;
    std::unique_ptr<AvatarRecord> avatar;
    std::unique_ptr<SLOTItem> moveAsideSlot;
    bool numericFootprintKnown = false;
    std::array<int32_t,4> numericFootprint{};
};

void RestoreLegacyAtWorkIcon(Record& record, const OBJMInstance& instance) {
    constexpr uint32_t carPortalGuid = 0x865a6812;
    constexpr uint16_t atWorkTree = 4102, setIconTree = 4131;
    constexpr uint32_t atWorkSignature = 0x2d981d09, setIconSignature = 0xae5dbae8;
    if (!record.avatar || record.container || record.position != VMEntity::LotTilePos::OUT_OF_WORLD ||
        !instance.HasPersonData) return;

    auto& thread = *record.preparedThread;
    const auto active = thread.ActiveAction();
    auto* oldIcon = thread.TS1FlaggedUseTarget;
    const auto& savedAction = instance.PersonData.ActiveInteraction;
    if (!active || active->Mode != VMQueueMode::Normal || active->InteractionNumber != 0 ||
        !active->Callee || !active->Callee->Object || active->Callee->Object->GUID != carPortalGuid ||
        active->CodeOwner != active->Callee->Object || active->IconOwner() != record.entity ||
        !oldIcon || !oldIcon->Object || !oldIcon->Object->Resource ||
        savedAction.Icon != oldIcon->ObjectID || savedAction.CallerID != record.entity->ObjectID ||
        savedAction.TargetID != active->Callee->ObjectID || savedAction.TTAIndex != active->InteractionNumber ||
        thread.TS1ObjectUses.size() != 1) return;

    const auto& use = thread.TS1ObjectUses.front();
    if (use.Target != active->Callee || use.Flag || use.StackDepth <= 0 ||
        thread.Stack.size() != size_t(use.StackDepth) + 1) return;
    const auto& work = thread.Stack[size_t(use.StackDepth) - 1];
    const auto& wait = thread.Stack.back();
    if (!work || !wait || work->SpecialResult != VMSpecialResult::Interaction ||
        work->Routine != active->ActionRoutine || work->InstructionPointer != 11 ||
        work->Caller != record.entity || work->Callee != active->Callee ||
        !work->Routine || work->Routine->ID != atWorkTree ||
        !work->Routine->Chunk || BehaviorSignature(*work->Routine->Chunk) != atWorkSignature ||
        wait->Caller != record.entity || wait->Callee != active->Callee ||
        !wait->Routine || wait->Routine->ID != 280 || wait->InstructionPointer != 0) return;

    auto* portal = active->CodeOwner->Resource;
    auto* oldIff = oldIcon->Object->Resource->MainIff();
    if (!portal || !oldIff) return;
    const auto* setIcon = portal->MainIff() ? portal->MainIff()->Get<BHAV>(setIconTree) : nullptr;
    const auto globals = oldIff->List<GLOB>();
    if (!setIcon || TS1BehaviorSignature(*setIcon) != setIconSignature ||
        globals.size() != 1 || FSO::Content::ToLowerInvariant(globals.front()->Name) != "carglobals") return;

    // The stock work wait is reached only after the portal replaces the car
    // icon with the Sim. Older native captures saved that replacement in the
    // queue but could retain the departed car in the object-removal record.
    thread.TS1FlaggedUseTarget = record.entity;
}
}


namespace {
// A classic animation record has no per-instance interrupt setting.
constexpr int32_t ClassicAnimationInterruptible = -1;

// DVD 591eac restores normalized progress and anchors it to the current
// model clock. Asset duration, rather than keyframe count, determines when
// this clip ends. The animation's event table is needed by the clock.
std::shared_ptr<VMAnimationState> ClassicAnimation(Vitaboy::Animation* resource,
                                                  const std::string& encoded, int events,
                                                  int32_t timestamp) {
    Require(resource, "classic animation resource is unavailable");
    std::vector<std::string> parts;
    std::istringstream input(encoded); std::string part;
    while (std::getline(input, part, ';')) parts.push_back(part);
    Require(parts.size() == 8, "invalid classic animation record");
    auto number = [&](size_t i) {
        size_t used = 0; int result;
        try { result = std::stoi(parts[i], &used); }
        catch (...) { throw std::runtime_error("Interaction checkpoint: invalid classic animation number"); }
        Require(used == parts[i].size(), "invalid classic animation number");
        return result;
    };
    const int speed = number(2), frame = number(3), weight = number(4), loop = number(5);
    Require(frame >= 0 && frame <= 1000 && weight >= 0 && (loop == 0 || loop == 1) &&
            events >= 0 && events <= 255, "classic animation state is out of range");
    const bool backwards = speed < 0;
    auto state = std::make_shared<VMAnimationState>(resource, backwards);
    state->StartTS1Clock(timestamp, std::abs(float(speed) * .001f));
    // The DVD constructor at 59790e supplies this default when the classic
    // record carries phase and rate but no per-instance interrupt setting.
    state->TS1ScriptInterruptible = ClassicAnimationInterruptible;
    state->TS1Phase = float(frame) * .001f;
    state->SyncTS1Frame();
    state->Weight = float(weight) * .001f;
    state->TS1CompositionPriority = number(1);
    state->TS1RootTranslationMode = number(6);
    state->TS1RootRotationMode = number(7);
    state->Loop = loop != 0;
    state->EndReached = !state->Loop && (speed == 0 || frame == (backwards ? 0 : 1000));
    state->EventsRun = uint8_t(events);
    const auto time = state->TS1EventTime();
    const auto& properties = state->TimePropertyLists;
    // Saved thousandths are quantized. The event count can place the cursor
    // just beyond the restored time, avoiding a repeated charge or object use.
    int event = 0;
    for (size_t ordinal = 0; ordinal < properties.size(); ++ordinal) {
        const size_t index = backwards ? properties.size() - ordinal - 1 : ordinal;
        const auto& item = properties[index];
        const auto value = item.Properties.Get("xevt");
        const bool consumed = value && std::atoi(value->c_str()) < 100 && event++ < events;
        const bool elapsed = backwards ? int64_t(item.ID) >= time : int64_t(item.ID) <= time;
        if (consumed || elapsed) state->TS1EventCursor = int32_t(index) + (backwards ? -1 : 1);
    }
    return state;
}
bool IsClassicContainedTerminalPose(const OBJMPerson& person, const VMThread& thread,
                                    const VMEntity* container, int16_t actorID) {
    constexpr std::string_view frozenFlags = ";0;0;0";
    const std::string_view animation = person.Animation;
    if (!container || person.Engaged != 0 || person.AnimEventCount != 0 ||
        animation.size() <= frozenFlags.size() ||
        animation.substr(animation.size() - frozenFlags.size()) != frozenFlags)
        return false;
    const auto action = thread.ActiveAction();
    if (!action || action->Mode != VMQueueMode::Normal || action->Callee != container || !action->ActionRoutine ||
        !person.ActiveInteraction.IsValid() || person.ActiveInteraction.CallerID != actorID ||
        person.ActiveInteraction.TTAIndex != action->InteractionNumber ||
        person.ActiveInteraction.TargetID != container->ObjectID ||
        (uint16_t(person.ActiveInteraction.ActionTreeID) & 0x7fff) != action->ActionRoutine->ID ||
        thread.Stack.empty())
        return false;
    const auto& frame = *thread.Stack.back();
    return frame.Routine && frame.InstructionPointer < frame.Routine->Instructions.size() &&
        frame.Routine->Instructions[frame.InstructionPointer].Opcode != 44;
}

bool IsFrozenTerminalPose(const VMAnimationState& clip) {
    return clip.EndReached && !clip.Loop && clip.Weight > 0 && clip.Speed == 0 &&
        (clip.TS1Phase == 0 || clip.TS1Phase == 1);
}

int CountAnimationCue(const VMAnimationState* clip, int32_t cue, bool elapsedOnly = false) {
    if (!clip || !clip->Anim) return 0;
    const auto elapsed = elapsedOnly ? clip->TS1EventTime() : 0;
    if (elapsed < 0) return 0;
    int matches = 0;
    for (const auto& motion : clip->Anim->Motions)
        for (const auto& group : motion.TimeProperties)
            for (const auto& item : group.Items) {
                if (elapsedOnly && item.ID > uint32_t(elapsed)) continue;
                for (const auto& list : item.Properties.Items)
                    for (const auto& [key, value] : list.KeyPairs) {
                        if (key != "xevt") continue;
                        int32_t number = 0;
                        const auto* end = value.data() + value.size();
                        const auto parsed = std::from_chars(value.data(), end, number);
                        // An encoding we cannot identify is ambiguous during migration.
                        if (parsed.ec != std::errc{} || parsed.ptr != end) return 2;
                        if (number == cue && ++matches == 2) return 2;
                    }
            }
    return matches;
}

const Primitives::VMExpressionOperand* SavedAnimationExpression(
        const VMInstruction* instruction, Primitives::VMExpressionOperator op) {
    if (!instruction || instruction->Opcode != 2) return nullptr;
    const auto* expression = static_cast<const Primitives::VMExpressionOperand*>(instruction->Operand.get());
    return expression && expression->Operator == op ? expression : nullptr;
}

void RecoverRepeatedHeldObjectCue(VMAvatar& avatar) {
    using namespace Primitives;
    using Scopes::VMVariableScope;
    auto& controller = avatar.TS1AnimationController;
    auto& events = controller.Events;
    const auto* held = avatar.GetSlot(0);
    if (events.empty() || !held || held->Dead || held->ObjectID <= 0 ||
        held->Container != &avatar || held->ContainerSlot != 0 ||
        !held->Object || !held->Object->OBJ || !avatar.Thread || avatar.Thread->Stack.empty() ||
        avatar.Animations.size() != 1) return;
    const auto* clip = avatar.Animations.front().get();
    const auto* frame = avatar.Thread->Stack.back().get();
    if (!frame || frame->Caller != &avatar || !frame->ActionTree || !frame->Routine || !clip ||
        !clip->TS1Clock || !clip->TS1ScriptAnimation || clip->Loop || clip->PlayingBackwards || clip->EndReached) return;

    const auto& instructions = frame->Routine->Instructions;
    const auto at = [&](size_t index) -> const VMInstruction* {
        return index < instructions.size() ? &instructions[index] : nullptr;
    };
    const auto* wait = at(frame->InstructionPointer);
    if (!wait || wait->Opcode != 44) return;
    const auto* animate = static_cast<const VMAnimateSimOperand*>(wait->Operand.get());
    if (!animate || animate->Mode() != 0 || !animate->StoreFrameInLocal() ||
        animate->LocalEventNumber >= frame->Locals.size()) return;
    const auto cue = frame->Locals[animate->LocalEventNumber];
    if (cue < 100 || events.back() != cue || std::count(events.begin(), events.end(), cue) != 1) return;

    // This handler returns to the same wait after recording the instance it
    // created. Recover only when that instance and the caller's stack target
    // were both preserved, and only when the cue has one possible binding.
    const auto* dispatch = at(wait->FalsePointer);
    const auto* comparison = SavedAnimationExpression(dispatch, VMExpressionOperator::Equals);
    if (!comparison || comparison->LhsOwner != VMVariableScope::Local ||
        comparison->LhsData != animate->LocalEventNumber || comparison->RhsOwner != VMVariableScope::Literal ||
        comparison->RhsData != cue || dispatch->FalsePointer != frame->InstructionPointer) return;
    const auto* branch = at(dispatch->TruePointer);
    const auto creation = [](const VMInstruction* ins) -> const VMCreateObjectInstanceOperand* {
        if (!ins || ins->Opcode != 42) return nullptr;
        const auto* op = static_cast<const VMCreateObjectInstanceOperand*>(ins->Operand.get());
        return op && op->Position == VMCreateObjectPosition::InMyHand && op->Flags == 0 ? op : nullptr;
    };
    const auto* create = creation(branch);
    if (!create) {
        if (!SavedAnimationExpression(branch, VMExpressionOperator::Equals)) return;
        const auto* first = at(branch->TruePointer);
        const auto* second = at(branch->FalsePointer);
        const auto* alternative = creation(second);
        create = creation(first);
        if (!create || !alternative || first->TruePointer != second->TruePointer) return;
        if (alternative->GUID == held->Object->OBJ->GUID) create = alternative;
        branch = first;
    }
    if (create->GUID != held->Object->OBJ->GUID) return;
    const auto* record = at(branch->TruePointer);
    const auto* result = SavedAnimationExpression(record, VMExpressionOperator::Assign);
    if (!result || result->LhsOwner != VMVariableScope::Local || result->LhsData < 0 ||
        result->LhsData == animate->LocalEventNumber || size_t(result->LhsData) >= frame->Locals.size() ||
        result->RhsOwner != VMVariableScope::StackObjectID || frame->Locals[result->LhsData] != held->ObjectID) return;
    const auto* restore = at(record->TruePointer);
    const auto* target = SavedAnimationExpression(restore, VMExpressionOperator::Assign);
    if (!target || restore->TruePointer != frame->InstructionPointer ||
        target->LhsOwner != VMVariableScope::StackObjectID || target->RhsOwner != VMVariableScope::Local ||
        target->RhsData < 0 || target->RhsData == result->LhsData || target->RhsData == animate->LocalEventNumber ||
        size_t(target->RhsData) >= frame->Locals.size() || !frame->StackObject || frame->StackObject == held ||
        frame->Locals[target->RhsData] != frame->StackObjectID()) return;
    if (CountAnimationCue(clip, cue) != 1 || CountAnimationCue(clip, cue, true) != 1 ||
        CountAnimationCue(avatar.TS1BackgroundAnimationState.get(), cue) ||
        CountAnimationCue(avatar.CarryAnimationState.get(), cue)) return;

    events.pop_back();
    if (events.empty()) controller.ClassicPoseEventsPending = false;
}

void RestoreResidentialPoseEvents(VMAvatar& avatar, const OBJMPerson& person) {
    const auto& controller = avatar.TS1AnimationController;
    const auto modelState = avatar.TS1ModelMotion.Kind == Routing::TS1MotionKind::None
        ? controller.ModelState : avatar.TS1ModelMotion.ModelState;
    if (avatar.TS1ExternalAnimationClock || !controller.OriginalLifecycle ||
        !controller.ScriptActive || modelState < 0 || modelState > 3 ||
        avatar.Animations.size() != 1 || !avatar.Thread || avatar.Thread->Stack.empty()) return;
    const auto* clip = avatar.Animations.front().get();
    const std::string_view foreground = person.Animation;
    const auto end = foreground.find(';');
    if (!clip || !clip->TS1Clock || !clip->TS1ScriptAnimation || !clip->Anim ||
        end == std::string_view::npos || foreground.substr(0, end) != clip->Anim->Name) return;

    const auto& frame = *avatar.Thread->Stack.back();
    if (frame.Caller != &avatar || !frame.Routine ||
        frame.InstructionPointer >= frame.Routine->Instructions.size()) return;
    const auto& instruction = frame.Routine->Instructions[frame.InstructionPointer];
    if (instruction.Opcode != 44 || !instruction.Operand) return;
    const auto& operand = *static_cast<const Primitives::VMAnimateSimOperand*>(instruction.Operand.get());
    if (operand.Mode() != 0 && operand.Mode() != 3) return;

    avatar.RestoreTS1PoseEvents({person.BaseAnimation, person.Animation, person.CarryAnimation});
}

// The classic loader resumes a scripted clip from its saved thousandths.
// Apply that small phase change to the bound native clip without rebuilding
// its event cursors or making the rewind look like an animation cycle wrap.
void RestoreClassicForwardPhase(VMAnimationState& clip, std::string_view record) {
    if (!clip.TS1Clock || !clip.TS1ScriptAnimation || !clip.Anim ||
        clip.PlayingBackwards || clip.Loop || clip.EndReached ||
        !(clip.TS1Phase >= 0.f && clip.TS1Phase < 1.f) || !(clip.Speed > 0.f))
        return;

    const auto nameEnd = record.find(';');
    if (nameEnd == std::string_view::npos || record.substr(0, nameEnd) != clip.Anim->Name)
        return;
    record.remove_prefix(nameEnd + 1);
    // The progress field follows the composition priority and speed.
    for (int field = 0; field < 2; ++field) {
        const auto end = record.find(';');
        if (end == std::string_view::npos) return;
        record.remove_prefix(end + 1);
    }
    const auto progressEnd = record.find(';');
    const auto progress = int32_t(double(clip.TS1Phase) * 1000.0);
    if (progressEnd == std::string_view::npos || record.substr(0, progressEnd) != std::to_string(progress))
        return;

    if (clip.TS1BindingPreviousEventTime > clip.TS1EventTime()) return;
    clip.TS1Phase = float(progress) * .001f;
    clip.SyncTS1Frame();
    clip.TS1BindingPreviousEventTime = std::min(clip.TS1BindingPreviousEventTime, clip.TS1EventTime());
}

}

class InteractionCheckpointCodec {
public:
    InteractionCheckpointCodec(VM& vm, Archive& archive, uint32_t version) :
        ModelTickLimit(vm.Context && vm.Context->Clock ? vm.Context->Clock->Ticks : 0),
        vm(vm), io(archive), version(version) {}
    bool PreviewUnpublishedPortals = false;
    // Available only to native restore after the ODHI/ObjM signature check.
    const OBJM* BoundClassic = nullptr;
    int64_t ModelTickLimit;

    static void validateNumericFootprint(const Record& r) {
        // Signed, zero-area and inverted rectangles are literal source state.
        // Unknown is the sole tag; it may not smuggle stale bounds.
        Require(r.numericFootprintKnown || r.numericFootprint==std::array<int32_t,4>{},
                "unknown numeric footprint retains bounds");
    }
    void captureNumericFootprint(Record& r, const VMEntity& e) {
        r.numericFootprintKnown=e.TS1NumericFootprintKnown;
        r.numericFootprint=e.TS1NumericFootprint;
        validateNumericFootprint(r);
    }
    void numericFootprint(Record& r) {
        if (version < 19) return;
        io.value(r.numericFootprintKnown);io.scalars(r.numericFootprint);
        validateNumericFootprint(r);
    }
    void prepareNumericFootprints(std::map<int16_t,Record>& records, const OBJM& classic) {
        for (auto& entry : records) {
            auto& r=entry.second;
            if (version >= 19) { validateNumericFootprint(r); continue; }
            // <=18 has no generic numeric channel. Its original ObjM rectangle
            // is the authoritative retained value, including contained/OOW.
            const auto found=classic.ObjectData.find(entry.first);
            Require(found!=classic.ObjectData.end() && found->second.Instance &&
                    found->second.Instance->OBJT && r.entity && r.entity->Object && r.entity->Object->OBJ &&
                    found->second.Instance->OBJT->GUID==r.entity->Object->OBJ->GUID,
                    "legacy numeric footprint identity changed");
            const auto& b=found->second.Instance->Footprint;
            r.numericFootprintKnown=true;
            r.numericFootprint={b.MinX,b.MinY,b.MaxX,b.MaxY};
        }
    }

    // Native continuation retains the DVD manager traversal independently of
    // the VM's sorted dispatch list. Decode into staging: never reorder the
    // running world until all identities and execution records validate.
    void objectManagerOrder(bool& known, std::vector<VMEntity*>& order,
                            const std::set<int16_t>& included) {
        io.value(known);
        const auto count = io.count(order.size(), 32767);
        Require(known || count == 0, "unknown object-manager order has entries");
        Require(!known || count == included.size(), "incomplete object-manager order");
        if (io.in) order.resize(count);
        std::set<int16_t> seen;
        for (auto& entity : order) {
            if (io.out) Require(entity && entity->Object && entity->Object->OBJ,
                                "object-manager order lacks an object definition");
            reference(entity, "object-manager order");
            Require(entity && !entity->Dead && !entity->GhostImage &&
                    included.count(entity->ObjectID), "object-manager identity outside saved graph");
            Require(seen.insert(entity->ObjectID).second, "duplicate object-manager identity");
        }
    }

    void prepareLegacyManagerOrder(const std::map<int16_t, Record>& records, const OBJM& classic,
                                   bool& known, std::vector<VMEntity*>& order) {
        Require(io.in && vm.TS1 && version < 19, "unexpected legacy object-manager migration");
        Require(vm.TS1ObjectManagerOrderKnown, "legacy object-manager order is unavailable");
        vm.ValidateTS1ObjectManagerOrder();
        Require(classic.Decoded && classic.RecordOrder.size() == classic.ObjectData.size(),
                "legacy classic object-manager domain is incomplete");
        std::set<int32_t> saved;
        for (const auto id : classic.RecordOrder)
            Require(id > 0 && id <= 32767 && classic.ObjectData.count(id) && saved.insert(id).second,
                    "legacy classic object-manager identity is invalid");
        std::set<int16_t> matched;
        size_t index = 0;
        for (auto* entity : vm.TS1ObjectManagerOrder) {
            const auto id = entity->ObjectID; // live coverage/pointer identity checked above
            const auto source = classic.ObjectData.find(id);
            if (source == classic.ObjectData.end()) {
                // Genuine births already occupy the loader's authoritative
                // prefix. Their order is retained, never inferred from IDs.
                Require(index == 0 && !records.count(id), "legacy object-manager birth prefix changed");
                continue;
            }
            Require(index < classic.RecordOrder.size() && classic.RecordOrder[index++] == id,
                    "legacy object-manager order disagrees with classic records");
            Require(source->second.Instance && source->second.Instance->OBJT &&
                    source->second.Instance->OBJT->GUID == entity->Object->OBJ->GUID,
                    "legacy object-manager identity changed");
            const auto native = records.find(id);
            if (native != records.end()) {
                Require(native->second.entity == entity, "legacy native object-manager identity changed");
                matched.insert(id);
            }
        }
        Require(index == classic.RecordOrder.size() && matched.size() == records.size(),
                "legacy object-manager coverage changed");
        auto prepared = vm.TS1ObjectManagerOrder;
        order.swap(prepared);
        known = true;
    }

    static int64_t motivePhase(const VMAvatar& avatar) { return avatar.MotiveDecay->LastTick; }

    // ObjM already stores the original per-frame primitive state. ODHI8 is
    // bound to those exact ObjM bytes; restore this existing companion field
    // without adding bytes to the native graph or breaking older readers.
    void preparePrimitiveStates(std::map<int16_t, Record>& records, const OBJM& classic, const OBJT* types) {
        // New snapshots carry the actual/projected execution state directly.
        // A classic compatibility companion may intentionally differ.
        if (version >= 16) return;
        std::map<int16_t, uint32_t> owners;
        if (types) for (const auto& type : types->Entries) owners[type.TypeID] = type.GUID;
        for (auto& entry : records) {
            auto& thread = *entry.second.preparedThread;
            const auto found = classic.ObjectData.find(entry.first);
            if (found != classic.ObjectData.end() && found->second.Instance) {
                const auto& saved = found->second.Instance->Stack;
                std::vector<std::shared_ptr<VMStackFrame>> frames;
                for (const auto& frame : thread.Stack) if (!frame->IsRoutingFrame()) frames.push_back(frame);
                bool matched = saved.size() == frames.size();
                for (size_t i = 0; matched && i < saved.size(); ++i) {
                    const auto& source = saved[i]; const auto& frame = frames[i];
                    const auto owner = owners.find(source.CodeOwnerObjType);
                    matched = owner != owners.end() && frame->CodeOwner && frame->CodeOwner->OBJ &&
                        frame->CodeOwner->OBJ->GUID == owner->second && frame->Routine->ID == uint16_t(source.TreeID) &&
                        frame->InstructionPointer == uint16_t(source.NodeID) && frame->StackObjectID() == source.StackObjectID &&
                        source.Parameters.size() <= frame->Args.size() && source.Locals.size() <= frame->Locals.size() &&
                        std::equal(source.Parameters.begin(), source.Parameters.end(), frame->Args.begin()) &&
                        std::equal(source.Locals.begin(), source.Locals.end(), frame->Locals.begin());
                }
                // Some legacy internal/social records deliberately retain an
                // older classic projection while ODHI owns their live graph.
                // Never apply state from mismatched frames to that graph.
                if (matched) for (size_t i = 0; i < frames.size(); ++i) frames[i]->PrimitiveState = saved[i].PrimitiveState;
            }
            // Older native writers projected every primitive state to zero.
            // An existing non-immediate child owned by opcode17 proves that
            // this parent successfully handed over and must retry. A top-frame
            // historical retry after child return cannot be reconstructed.
            size_t action = 0;
            for (size_t i = 0; i < thread.Stack.size(); ++i) {
                const auto& child = thread.Stack[i];
                if (child->SpecialResult != VMSpecialResult::Interaction) continue;
                Require(action < thread.Queue.size(), "primitive state action boundary is unavailable");
                const auto record = thread.Queue[action++];
                if (i && !thread.Stack[i-1]->IsRoutingFrame() &&
                    thread.Stack[i-1]->GetCurrentInstruction().Opcode == 17 &&
                    (record->Flags & TTABFlags::RunImmediately) == 0 && thread.Stack[i-1]->PrimitiveState == 0)
                    thread.Stack[i-1]->PrimitiveState = 1;
            }
        }
    }


    static MotivePersistence::State classicMotives(const OBJMPerson& person, int64_t lastTick,
                                                  bool legacyNativeOrder = false) {
        MotivePersistence::State state;
        for (size_t i = 0; i < 16; ++i) {
            // Historical ODMP1 writers emitted old/current in the opposite
            // order. Only their fully validated, bound marker grants this
            // interpretation; ordinary classic files use the DVD order.
            const auto current = legacyNativeOrder ? person.MotiveDataOld[i] : person.MotiveData[i];
            const auto old = legacyNativeOrder ? person.MotiveData[i] : person.MotiveDataOld[i];
            MotivePersistence::ValidateCurrent(current);
            MotivePersistence::ValidateFloat(old);
            state.current[i] = current; state.old[i] = old;
        }
        Require(person.MotiveDeltas.size() <= 32767, "too many classic motive changes");
        for (const auto& delta : person.MotiveDeltas) {
            Model::VMTS1MotiveChange change{Model::VMMotive(delta.Motive), delta.TickDelta, delta.StopAt};
            MotivePersistence::ValidateChange(change);
            state.changes.push_back(change);
        }
        state.lastTick = lastTick;
        return state;
    }

    void prepareContainedTerminalPoses(std::map<int16_t, Record>& records, const OBJM& objm) {
        if (!vm.TS1) return;
        for (auto& [id, record] : records) {
            if (!record.avatar || !record.container) continue;
            auto& avatar = *record.avatar;
            if (static_cast<VMAvatar*>(record.entity)->TS1ExternalAnimationClock ||
                avatar.animationController.OriginalLifecycle || !avatar.animations.empty() ||
                avatar.modelMotion.Kind != Routing::TS1MotionKind::None ||
                avatar.person[int(Model::VMPersonDataVariable::Posture)] != 0)
                continue;
            const auto saved = objm.ObjectData.find(id);
            if (saved == objm.ObjectData.end() || !saved->second.Instance ||
                !saved->second.Instance->HasPersonData) continue;
            const auto& classic = saved->second.Instance->PersonData;
            if (!IsClassicContainedTerminalPose(classic, *record.preparedThread, record.container, id))
                continue;
            const auto name = classic.Animation.substr(0, classic.Animation.find(';'));
            try {
                auto* resource = Content::Content::Get()->AvatarAnimations->Get(name + ".anim");
                if (!resource) continue;
                auto clip = ClassicAnimation(resource, classic.Animation, 0, 0);
                if (IsFrozenTerminalPose(*clip)) avatar.terminalPose = std::move(clip);
            } catch (const std::runtime_error&) {
                // The authenticated native stack does not depend on the
                // optional appearance projection in an older classic record.
            }
        }
    }

    void prepareMotives(std::map<int16_t, Record>& records, IffFile& house,
                        OBJM& objm, ODHI& native, int64_t savedTick) {
        // ODHI is the only legacy authority. In particular, never add stale
        // classic float residues to the native fractions decoded above.
        for (auto& item : records) if (auto& avatar = item.second.avatar)
            avatar->precision = MotivePersistence::Migrate(avatar->motives, avatar->changes,
                                                          avatar->decayFractions, savedTick);
        auto markers = house.List<ODMP>();
        if (markers.empty()) return;
        Require(markers.size() == 1 && markers.front()->ChunkID == 1, "ambiguous ODMP");
        const auto marker = MotivePersistence::ReadMarker(markers.front()->Data, objm.SourceSignature,
            Files::Hash::CalculateHash(native.Data), native.Data.size(), savedTick);
        if (!marker.matching) return;
        size_t avatarCount = 0;
        for (const auto& item : records) if (item.second.avatar) ++avatarCount;
        Require(marker.actors.size() == avatarCount, "motive marker participant count changed");
        constexpr int neighbourIndex = int(Model::VMPersonDataVariable::NeighborId);
        for (const auto& actor : marker.actors) {
            const auto id = actor.first;
            const auto guid = actor.second.guid;
            const auto neighbour = actor.second.neighbour;
            const auto phase = actor.second.lastTick;
            auto record = records.find(id); auto classic = objm.ObjectData.find(id);
            Require(record != records.end() &&
                    record->second.avatar && classic != objm.ObjectData.end() && classic->second.Instance,
                    "unmatched motive marker participant");
            auto& saved = *record->second.avatar;
            auto live = static_cast<VMAvatar*>(record->second.entity);
            auto& instance = *classic->second.Instance;
            Require(instance.HasPersonData && instance.OBJT && instance.OBJT->GUID == guid &&
                    live->Object->OBJ->GUID == guid && saved.person[neighbourIndex] == neighbour &&
                    live->GetPersonData(Model::VMPersonDataVariable::NeighborId) == neighbour &&
                    instance.PersonData.PersonData.size() > size_t(neighbourIndex) &&
                    instance.PersonData.PersonData[neighbourIndex] == neighbour,
                    "motive marker actor identity changed");
            Require(phase >= 0 && phase <= savedTick, "invalid motive marker phase");
            saved.precision = classicMotives(instance.PersonData, phase, marker.schema == 1);
        }
    }

    // FreeSO VMTS1ActivatorNew.ConvertThread/ConvertAvatar, adapted to the
    // integrated VM. This consumes the already decoded classic records; it
    // neither runs authored Reset/Init nor restarts a valid interaction.
    void classic(OBJM& objm, OBJT& objt) {
        Require(objm.Decoded, "classic object records were not decoded");
        std::map<uint16_t, Content::GameObject*> owners;
        for (auto& type : objt.Entries) {
            if (!type.GUID) continue;
            Require(type.TypeID > 0 && !owners.count(type.TypeID), "ambiguous classic code owner type");
            Content::GameObject* owner = nullptr;
            // Definitions already materialized by the activator are the same
            // resource providers used for these saved instances.
            for (auto entity : vm.Entities) if (entity && entity->Object && entity->Object->OBJ &&
                    entity->Object->OBJ->GUID == type.GUID) { owner = entity->Object; break; }
            if (!owner) owner = Content::Content::Get()->WorldObjects->Get(type.GUID, false);
            owners.emplace(type.TypeID, owner);
        }
        auto entity = [&](int16_t id) {
            auto e = id > 0 ? vm.GetObjectById(id) : nullptr;
            if (!e || e->Dead || e->GhostImage) {
                std::string identity = "unresolved classic instance " + std::to_string(id);
                const auto saved=objm.ObjectData.find(id);
                if (saved!=objm.ObjectData.end() && saved->second.Instance && saved->second.Instance->OBJT) {
                    char guid[16];
                    std::snprintf(guid,sizeof(guid),"%08X",unsigned(saved->second.Instance->OBJT->GUID));
                    identity += " (saved GUID " + std::string(guid) + ")";
                }
                Require(false,identity);
            }
            return e;
        };
        auto routine = [&](Content::GameObject* owner, uint16_t id) {
            if (!owner || !owner->Resource) return static_cast<VMRoutine*>(nullptr);
            auto tree = id < 4096 ? (vm.Context->Globals ? vm.Context->Globals->Resource->Get<BHAV>(id) : nullptr) :
                id < 8192 ? owner->Resource->Get<BHAV>(id) :
                owner->Resource->SemiGlobal ? owner->Resource->SemiGlobal->Get<BHAV>(id) : nullptr;
            return tree && !tree->Instructions.empty() ? vm.Assemble(tree) : nullptr;
        };
        auto animation = [&](const std::string& encoded, int events, int32_t timestamp) -> std::shared_ptr<VMAnimationState> {
            if (encoded.empty()) return nullptr;
            auto name = encoded.substr(0, encoded.find(';'));
            return ClassicAnimation(Content::Content::Get()->AvatarAnimations->Get(name + ".anim"), encoded, events, timestamp);
        };
        // A queued greeting targets the social object, not necessarily the
        // visitor. The DVD leaves that object allocated, marks its cancelled
        // participants, and removes just the queued invitation that needs it.
        std::set<int16_t> cancelledSocialObjects;
        if (!objm.ClassicGuestReplacements.empty()) for (const auto& saved : objm.ObjectData) {
            const auto* inst = saved.second.Instance.get();
            if (!inst || !inst->OBJT || inst->OBJT->GUID != socialProxyGuid ||
                inst->Attributes.size() <= socialCancelInitiator) continue;
            if (objm.ClassicGuestReplacements.count(inst->Attributes[socialRecipient]) ||
                objm.ClassicGuestReplacements.count(inst->Attributes[socialInitiator])) {
                Require(saved.first > 0 && saved.first <= 32767, "invalid saved social object identity");
                cancelledSocialObjects.insert(int16_t(saved.first));
            }
        }
        std::set<int16_t> activeSocialObjects;
        const auto cannotQueue = [&](const OBJMInteraction& action) {
            return objm.ClassicGuestReplacements.count(action.TargetID) ||
                cancelledSocialObjects.count(action.TargetID);
        };
        struct Candidate {
            VMEntity* entity;
            std::unique_ptr<VMThread> thread;
            uint32_t schedulerState = 0x0001ffffu;
            VMAvatar* avatar = nullptr;
            VMEntity* unavailableUse = nullptr;
            bool reset = false;
            std::vector<std::shared_ptr<VMAnimationState>> animations;
            std::shared_ptr<VMAnimationState> terminalPose;
            std::shared_ptr<VMAnimationState> background;
            std::shared_ptr<VMAnimationState> carry;
            MotivePersistence::State precision;
        };
        std::vector<Candidate> candidates;
        std::map<VMEntity*, std::vector<VMThread::TS1ObjectUse>> retiredGuestUses;
        for (const auto& saved : objm.ObjectData) {
            try {
                Require(saved.first > 0 && saved.first <= 32767 && saved.second.Instance,
                        "invalid classic instance identity");
                const auto& inst = *saved.second.Instance;
                auto live = entity(int16_t(saved.first));
                if (objm.ClassicGuestReplacements.count(saved.first)) {
                    // Only retire the former actor's outgoing uses. Its old
                    // stack and queue must never execute on the substitute.
                    Require(live->Thread && live->Thread->TS1ObjectUses.empty(),
                            "former guest substitute already has object uses");
                    auto& uses = retiredGuestUses[live];
                    int32_t depth = 0;
                    for (const auto& use : inst.PersonData.ObjectUses) {
                        Require(use.StackLength > depth && size_t(use.StackLength) <= inst.Stack.size(),
                                "former guest has invalid object-use depth");
                        depth = use.StackLength;
                        auto* target = use.TargetID ? entity(use.TargetID) : nullptr;
                        uses.push_back({target, depth, use.Unknown2});
                    }
                    continue;
                }
                Require(inst.OBJT && live->Object->OBJ->GUID == inst.OBJT->GUID,
                        "classic instance definition changed");
                Candidate candidate; candidate.entity = live;
                candidate.schedulerState = TS1SavedSchedulerState(inst, objm.Version);
                candidate.thread = std::make_unique<VMThread>(vm.Context, live, 16);
                auto& thread = *candidate.thread;
                Require(inst.TempRegisters.size() <= thread.TempRegisters.size(), "classic temp bank too large");
                std::copy(inst.TempRegisters.begin(), inst.TempRegisters.end(), thread.TempRegisters.begin());
                // Selected Alex pin CanResume/FramesMatch: expansion patches
                // can retain a valid PC while changing the caller's meaning.
                // Reset only the incompatible instance, after all candidates
                // validate; never run a mismatched parent on a child's return.
                std::vector<VMRoutine*> routines;
                for (const auto& source : inst.Stack) {
                    auto owner = owners.find(source.CodeOwnerObjType);
                    Require(owner != owners.end(), "missing classic frame code owner");
                    auto resolved = routine(owner->second, uint16_t(source.TreeID));
                    routines.push_back(resolved);
                    if (!resolved || source.NodeID < 0 || size_t(source.NodeID) >= resolved->Instructions.size())
                        candidate.reset = true;
                }
                if (!candidate.reset) for (size_t i = 0; i + 1 < inst.Stack.size(); ++i) {
                    const auto opcode = routines[i]->Instructions[inst.Stack[i].NodeID].Opcode;
                    const bool treePrimitive = opcode == 17 || opcode == 20 || opcode == 22 || opcode == 27 ||
                                               opcode == 28 || opcode == 30 || opcode == 45;
                    if (opcode != uint16_t(inst.Stack[i+1].TreeID) && !treePrimitive) candidate.reset = true;
                }
                for (size_t i = 0; !candidate.reset && i < inst.Stack.size(); ++i) {
                    const auto& source = inst.Stack[i];
                    auto owner = owners.find(source.CodeOwnerObjType);
                    Require(owner != owners.end(), "missing classic frame code owner");
                    auto frame = std::make_shared<VMStackFrame>();
                    frame->Thread = &thread; frame->CodeOwner = owner->second;
                    frame->Routine = routine(frame->CodeOwner, uint16_t(source.TreeID));
                    Require(source.NodeID >= 0 && size_t(source.NodeID) < frame->Routine->Instructions.size(),
                            "classic frame " + std::to_string(i) + " has invalid PC");
                    frame->InstructionPointer = uint16_t(source.NodeID);
                    frame->Caller = frame->Callee = live;
                    frame->PrimitiveState = source.PrimitiveState;
                    frame->StackObjectRawID = source.StackObjectID;
                    if (!objm.ClassicAbsentPublicActors.count(source.StackObjectID))
                        frame->StackObject = vm.GetObjectById(source.StackObjectID);
                    frame->Args = source.Parameters;
                    frame->Args.resize(std::max(size_t(4), frame->Args.size()), 0);
                    const size_t localCount = frame->Routine->Locals;
                    Require(source.Locals.size() <= localCount, "classic frame local bank changed");
                    frame->Locals = source.Locals; frame->Locals.resize(localCount, 0);
                    thread.Stack.push_back(std::move(frame));
                }
                if (inst.HasPersonData) {
                    candidate.avatar = dynamic_cast<VMAvatar*>(live);
                    Require(candidate.avatar, "classic person is not an avatar");
                    const auto& person = inst.PersonData;
                    Require(person.RoutingFrameCount >= 0 &&
                            uint32_t(person.RoutingFrameCount) <= TS1RouteDefaultsLimit,
                            "invalid classic route record count");
                    thread.TS1RouteDefaultsKnown = true;
                    thread.TS1RouteDefaultsCount = candidate.reset ? 0 : uint32_t(person.RoutingFrameCount);
                    auto action = [&](const OBJMInteraction& source) {
                        Require(source.IsValid() && source.UID >= 0 && source.UID <= 65535 &&
                                source.Priority >= -32768 && source.Priority <= 32767,
                                "invalid classic queued interaction");
                        auto result = std::make_shared<VMQueuedAction>();
                        result->Callee = result->StackObject = entity(source.TargetID);
                        result->CodeOwner = result->Callee->Object;
                        result->ActionRoutine = routine(result->CodeOwner, uint16_t(source.ActionTreeID));
                        Require(result->ActionRoutine, "unresolved classic queued BHAV");
                        result->UID = uint16_t(source.UID); result->InteractionNumber = source.TTAIndex;
                        result->Args.assign(std::begin(source.Args), std::end(source.Args));
                        result->Priority = int16_t(source.Priority);
                        result->Flags2 = TSOFlags(0);
                        if (result->Callee->TreeTableStrings)
                            result->Name = result->Callee->TreeTableStrings->GetString(source.TTAIndex);
                        // Active actions resume without a fresh permission
                        // test. Pending records are rechecked only when Idle
                        // actually consumes them, as in the original engine.
                        auto available = result->Callee->GetAction(source.TTAIndex, live, vm.Context);
                        if (available) {
                            result->CheckRoutine = available->CheckRoutine;
                            result->Flags = available->Flags;
                            result->Flags2 = available->Flags2;
                        }
                        if (source.Flags & int(OBJMInteractionFlags::PushHeadContinuation))
                            result->Flags = result->Flags | TTABFlags::FSOPushHead;
                        if (source.Flags & int(OBJMInteractionFlags::CarryNameOver))
                            result->Flags = result->Flags | TTABFlags::TS1InheritActionName;
                        result->UserQueued = (source.Flags & int(OBJMInteractionFlags::UserInitiated)) != 0;
                        result->Cancelled = (source.Flags & int(OBJMInteractionFlags::UserInterrupted)) != 0;
                        if (source.Icon) result->IconOwner(entity(source.Icon));
                        // DVD cancellation injects this standard person action
                        // with an explicit null icon. Other classic null icons
                        // retain their existing target fallback until proved.
                        if (!source.Icon && source.TTAIndex == 33 && source.TargetID == live->ObjectID) {
                            auto cleanup = live->GetAction(33, live, vm.Context);
                            if (cleanup) {
                                result->CheckRoutine = cleanup->CheckRoutine;
                                result->Flags = cleanup->Flags | TTABFlags::TS1HideQueueIcon;
                            }
                        }
                        return result;
                    };
                    int boundaries = 0;
                    int32_t previousUseDepth=0;
                    for (const auto& use : person.ObjectUses) {
                        Require(use.StackLength > previousUseDepth && size_t(use.StackLength) <= inst.Stack.size(),
                                "classic object use has invalid stack depth");
                        previousUseDepth=use.StackLength;
                        auto target = use.TargetID ? entity(use.TargetID) : nullptr;
                        if (candidate.reset) continue;
                        thread.TS1ObjectUses.push_back({target,use.StackLength,use.Unknown2});
                        bool inAction = false;
                        auto& frame = thread.Stack[size_t(use.StackLength - 1)];
                        if (use.StackLength > 1) {
                            const auto& parent = thread.Stack[size_t(use.StackLength - 2)];
                            const auto opcode = parent->Routine->Instructions[parent->InstructionPointer].Opcode;
                            if (opcode == 27 || opcode == 45) frame->SpecialResult = VMSpecialResult::Retry;
                            else if (opcode == 30 || opcode == 17) {
                                if (frame->SpecialResult == VMSpecialResult::Normal) {
                                    frame->SpecialResult = VMSpecialResult::Interaction; ++boundaries;
                                } else Require(frame->SpecialResult == VMSpecialResult::Interaction, "conflicting classic interaction boundary");
                                inAction = true;
                            }
                        }
                        for (size_t i = size_t(use.StackLength - 1); i < thread.Stack.size(); ++i) {
                            if (target) thread.Stack[i]->Callee = target;
                            thread.Stack[i]->ActionTree |= inAction;
                        }
                    }
                    const auto& current = person.ActiveInteraction;
                    const bool retained = !candidate.reset && !boundaries &&
                        IsRetainedClassicInteraction(thread, current);
                    const bool active = current.IsValid() && !retained;
                    if (retained) {
                        thread.TS1RetainedCurrentInteraction = current;
                        thread.ActionUID = uint16_t(current.UID + 1);
                    }
                    if (active && cannotQueue(person.ActiveInteraction)) {
                        const auto target = person.ActiveInteraction.TargetID;
                        candidate.unavailableUse = entity(target);
                        if (cancelledSocialObjects.count(target)) activeSocialObjects.insert(target);
                    }
                    thread.TS1LastInteraction=person.LastInteraction;
                    thread.ActiveQueueBlock = active ? 0 : -1;
                    if (active) thread.Queue.push_back(action(person.ActiveInteraction));
                    if (person.ActiveInteraction.Icon) thread.TS1FlaggedUseTarget=entity(person.ActiveInteraction.Icon);
                    std::set<uint16_t> uids;
                    for (const auto& item : person.InteractionQueue)
                        if (!cannotQueue(item)) thread.Queue.push_back(action(item));
                    for (const auto& item : thread.Queue) {
                        Require(uids.insert(item->UID).second, "duplicate classic action UID");
                        thread.ActionUID = std::max(thread.ActionUID, item->UID);
                    }
                    if (!thread.Queue.empty()) {
                        do { ++thread.ActionUID; } while (uids.count(thread.ActionUID));
                    }
                    Require(candidate.reset || boundaries == (active ? 1 : 0), "classic active action has no matching stack boundary");
                    const auto timestamp = candidate.avatar->TS1AnimationTimestamp();
                    auto currentAnimation = animation(person.Animation, person.AnimEventCount, timestamp);
                    if (currentAnimation && !candidate.reset && !candidate.unavailableUse &&
                        candidate.avatar->PersonData[int(Model::VMPersonDataVariable::Posture)] == 0 &&
                        IsFrozenTerminalPose(*currentAnimation) &&
                        IsClassicContainedTerminalPose(person, thread, candidate.avatar->Container,
                                                       candidate.avatar->ObjectID))
                        candidate.terminalPose = std::move(currentAnimation);
                    else if (currentAnimation) {
                        // The classic engagement latch owns this foreground.
                        // Accumulate the model's hurry rate while the loaded
                        // clip still plays at its separately saved speed.
                        currentAnimation->TS1ScriptAnimation = !candidate.reset && person.Engaged == 1;
                        candidate.animations.push_back(std::move(currentAnimation));
                    }
                    candidate.background = animation(person.BaseAnimation, 0, timestamp);
                    candidate.carry = animation(person.CarryAnimation, 0, timestamp);
                    // The original actor constructor clears its decay stamp;
                    // its loaded global counter decides whether the first
                    // ordinary tick is due. Native ODMP phases are separate.
                    candidate.precision = classicMotives(person, 0);
                }
                candidates.push_back(std::move(candidate));
            } catch (const std::exception& e) {
                throw std::runtime_error("Classic continuation object " + std::to_string(saved.first) + ": " + e.what());
            }
        }
        // Preparation above cannot replace any live thread, animation or lock.
        // Commit the complete candidate only after every participant validates.
        for (auto& candidate : candidates) {
            if (candidate.avatar) {
                candidate.avatar->Animations = std::move(candidate.animations);
                candidate.avatar->TS1LegacyTerminalPose = std::move(candidate.terminalPose);
                candidate.avatar->TS1LegacyTerminalPosture = 0;
                candidate.avatar->TS1LegacyTerminalTick = 0;
                candidate.avatar->CarryAnimationState = std::move(candidate.carry);
                candidate.avatar->TS1BackgroundAnimationState = std::move(candidate.background);
                candidate.avatar->TS1BackgroundPosture = candidate.avatar->TS1BackgroundAnimationState
                    ? candidate.avatar->GetPersonData(Model::VMPersonDataVariable::Posture) : -1;
                candidate.avatar->TS1AnimationController=Model::VMTS1AnimationControllerState{};
                candidate.avatar->TS1AnimationController.OriginalLifecycle=false;
                candidate.avatar->TS1AnimationController.OriginalLocomotion=false;
                candidate.avatar->TS1AnimationController.MotionStepKnown=false;
                candidate.avatar->MotiveData = candidate.precision.current;
                candidate.avatar->OldMotiveData = candidate.precision.old;
                candidate.avatar->TS1MotiveChanges = std::move(candidate.precision.changes);
                candidate.avatar->MotiveDecay->LastTick = candidate.precision.lastTick;
            }
            candidate.entity->Thread = std::move(candidate.thread);
            candidate.entity->TS1SchedulerState = candidate.schedulerState;
            // A restored classic action can still be routing when a higher
            // priority action is waiting. Notify the route without executing
            // the pending action or rechecking it during lot load.
            auto& thread = *candidate.entity->Thread;
            if (!candidate.reset && candidate.avatar && !candidate.avatar->Animations.empty() &&
                !thread.Stack.empty()) {
                const auto& frame = *thread.Stack.back();
                // Recreate the paused model's callback FIFO for an Animate
                // continuation, without executing a script at load time.
                if (frame.Routine && frame.InstructionPointer < frame.Routine->Instructions.size() &&
                    frame.Routine->Instructions[frame.InstructionPointer].Opcode == 44) {
                    candidate.avatar->QueueClassicTS1PoseEvents();
                    RecoverRepeatedHeldObjectCue(*candidate.avatar);
                }
            }
            if (!candidate.reset && !candidate.unavailableUse && candidate.avatar && thread.ActiveQueueBlock == 0 &&
                thread.Queue.size() > 1 && thread.TS1ShouldNotifyIdle())
                candidate.entity->SetFlag(VMEntityFlags::InteractionCanceled, true);
        }
        for (auto& candidate : candidates) if (candidate.reset) candidate.entity->Reset(vm.Context);
        for (const auto& candidate : candidates) {
            if (!candidate.reset && candidate.unavailableUse) {
                candidate.entity->Thread->TS1ObjectUseTargetRemoved(candidate.unavailableUse);
                candidate.entity->TS1SchedulerState = candidate.schedulerState;
            }
        }
        for (auto& [guest, uses] : retiredGuestUses) {
            guest->Thread->TS1ObjectUses = std::move(uses);
            guest->Thread->DiscardTS1ObjectUses();
        }
        for (const auto id : cancelledSocialObjects) {
            RestoreGreetingProxy(entity(id), vm.Context, activeSocialObjects.count(id) != 0);
        }
        for (const auto& replacement : objm.ClassicGuestReplacements) {
            auto* guest = entity(int16_t(replacement.first));
            guest->ExecuteEntryPoint(1, vm.Context, false);
            Require(guest->Thread && !guest->Thread->Stack.empty(), "former guest has no Template Person main");
            Require(vm.QueueTS1Removal(guest,true), "former guest could not be scheduled to leave");
        }
    }

    // Referenced participants form a closure over the active stacks and queues,
    // callbacks, slots and multi-tile groups. Other avatars may also own a target.
    std::map<int16_t, VMEntity*> participants;
    void include(VMEntity* entity) {
        if (entity) {
            Require(entity->ObjectID > 0 && !entity->Dead && !entity->GhostImage &&
                    entity->Object && entity->Object->OBJ && vm.GetObjectById(entity->ObjectID) == entity,
                    "referenced entity has no live instance identity");
            participants.emplace(entity->ObjectID, entity);
        }
    }
    void reference(VMEntity*& e, const char* use) {
        if (io.out && e && (e->Dead || e->GhostImage || vm.GetObjectById(e->ObjectID) != e)) {
            throw std::runtime_error(std::string("Interaction checkpoint: ") + use + " references " +
                    (e->Dead ? "deleted " : e->GhostImage ? "ghost " : "replaced ") +
                    e->ToString() + " #" + std::to_string(e->ObjectID));
        }
        int16_t id = e ? e->ObjectID : 0;
        uint32_t guid = e ? e->Object->OBJ->GUID : 0;
        io.value(id); io.value(guid);
        if (io.in) e = id ? vm.GetObjectById(id) : nullptr;
        Require(id >= 0 && (id ? e && e->Object && e->Object->OBJ && e->Object->OBJ->GUID == guid : !guid),
                "unresolved instance " + std::to_string(id) + " GUID " + std::to_string(guid));
        include(e);
    }
    void owner(Content::GameObject*& obj) {
        uint32_t guid = obj && obj->OBJ ? obj->OBJ->GUID : 0;
        io.value(guid);
        if (io.in) obj = Content::Content::Get()->WorldObjects->Get(guid, false);
        Require(obj && obj->OBJ && obj->OBJ->GUID == guid, "missing code owner " + std::to_string(guid));
    }
    void behavior(VMRoutine*& routine, Content::GameObject* obj, bool optional, bool* historicalIdentity = nullptr) {
        if (historicalIdentity) *historicalIdentity = false;
        uint16_t id = routine ? routine->ID : 0;
        io.value(id);
        if (!id && optional) return;
        BHAV* bhav = id < 4096 ? vm.Context->Globals->Resource->Get<BHAV>(id) :
            id < 8192 ? obj->Resource->Get<BHAV>(id) :
            obj->Resource->SemiGlobal ? obj->Resource->SemiGlobal->Get<BHAV>(id) : nullptr;
        Require(bhav && !bhav->Instructions.empty() && (!io.out || (routine && routine->Chunk == bhav)), "unresolved BHAV " + std::to_string(id));
        uint32_t actual = BehaviorSignature(*bhav), signature = actual;
        io.value(signature);
        Require(TS1BehaviorSignatureMatches(*bhav, signature, io.in && version <= 24),
                "changed BHAV " + std::to_string(id));
        if (historicalIdentity) *historicalIdentity = io.in && signature != actual;
        if (io.in) routine = vm.Assemble(bhav);
    }
    void animationTiming(VMAnimationState& state, uint32_t propertyCount) {
        if (version >= 15) {
            io.value(state.TS1Clock); io.value(state.TS1ScriptAnimation); io.value(state.TS1Phase);
            io.value(state.TS1Timestamp); io.value(state.TS1EventCursor);
            if (state.TS1Clock) {
                // A model-wide clock-policy switch can produce a signed
                // negative delta. The source retains the resulting phase on
                // the nonterminal side; Archive already rejects nonfinite data.
                const int64_t low = state.PlayingBackwards ? -1 : 0;
                const int64_t high = int64_t(propertyCount) - (state.PlayingBackwards ? 1 : 0);
                Require(state.TS1EventCursor >= low && int64_t(state.TS1EventCursor) <= high,
                        "invalid animation event cursor");
            }
        } else {
            Require(!io.out || !state.TS1Clock,
                    "source animation clock requires checkpoint version15");
            if (io.in) {
                state.TS1Clock = false;
                state.TS1ScriptAnimation = false;
                state.TS1Phase = 0;
                state.TS1Timestamp = 0;
                state.TS1EventCursor = 0;
            }
        }
        if (version >= 21) {
            io.value(state.TS1ScriptInterruptible);
            // Source binding cursors are per authored motion, independent of
            // the legacy time-sorted clip property/event projection.
            io.value(state.TS1CompositionPriority);io.value(state.TS1ClaimsBonePriority);
            io.value(state.TS1BindingPreviousEventTime);
            io.vector(state.TS1BindingEventCursors,65535);
            const size_t motions=state.Anim ? state.Anim->Motions.size() : 0;
            Require(state.TS1BindingEventCursors.size()==motions,
                    "animation binding cursor/resource count mismatch");
            for (size_t i=0;i<motions;++i) {
                size_t count=0;
                for (const auto& properties:state.Anim->Motions[i].TimeProperties) count+=properties.Items.size();
                Require(count<=size_t(INT32_MAX) && state.TS1BindingEventCursors[i]>=-1 &&
                        int64_t(state.TS1BindingEventCursors[i])<=int64_t(count),
                        "invalid animation binding event cursor");
            }
        } else {
            Require(!io.out || !state.TS1ScriptInterruptible,
                    "script-interruptible animation requires checkpoint version21");
            Require(!io.out || (!state.TS1ClaimsBonePriority && state.TS1BindingPreviousEventTime==0 &&
                    std::all_of(state.TS1BindingEventCursors.begin(),state.TS1BindingEventCursors.end(),
                                [](int32_t cursor){return cursor==0;})),
                    "animation binding history requires checkpoint version21");
            if (io.in) {
                state.TS1ScriptInterruptible=0;state.TS1ClaimsBonePriority=false;
                state.TS1BindingPreviousEventTime=0;state.TS1CompositionPriority=1;
                // Derived storage matches a new instance. Legacy policy keeps
                // these zero cursors unused; this does not recover history.
                state.TS1BindingEventCursors.assign(state.Anim ? state.Anim->Motions.size() : 0,0);
            }
        }
        if (version >= 31) {
            io.value(state.TS1RootTranslationMode);
            io.value(state.TS1RootRotationMode);
        } else if (io.in) {
            state.TS1RootTranslationMode = 1;
            state.TS1RootRotationMode = 1;
        } else {
            Require(!state.HasTS1RootCompositionModes(),
                    "root composition modes require checkpoint version31");
        }
    }
    void animation(std::shared_ptr<VMAnimationState>& state) {
        bool present = bool(state); io.value(present);
        if (!present) {
            // Readers may stage from an existing shared state. An explicit
            // absence replaces that staged reference; it must not inherit the
            // old foreground/carry/background merely because it was nonnull.
            if (io.in) state.reset();
            return;
        }
        auto anim = state ? state->Anim : nullptr;
        std::string name = anim ? anim->Name : "";
        io.string(name);
        Require(!name.empty(), "animation without a resource name");
        auto resource = Content::Content::Get()->AvatarAnimations->Get(name + ".anim");
        Require(resource && (!io.out || resource == anim), "unresolved animation " + name);
        bool backwards = state && state->PlayingBackwards;
        io.value(backwards);
        auto full = std::make_shared<VMAnimationState>(resource, backwards);
        const auto resourcePropertyCount = full->TimePropertyLists.size();
        uint32_t signature = AnimationSignature(*resource, *full, version);
        uint32_t savedSignature = signature;
        io.value(savedSignature);
        Require(savedSignature == signature, "changed animation " + name);
        uint32_t remaining = io.count(state ? state->TimePropertyLists.size() : 0, full->TimePropertyLists.size());
        if (io.in) {
            state = std::move(full);
            auto& props = state->TimePropertyLists;
            if (backwards) props.resize(remaining);
            else props.erase(props.begin(), props.end() - remaining);
        }
        io.value(state->CurrentFrame); io.value(state->Speed); io.value(state->Weight);
        io.value(state->EndReached); io.value(state->Loop);
        io.value(state->EventsRun); io.vector(state->EventQueue, 65535);
        animationTiming(*state, resourcePropertyCount);
        Require(!state->TS1Clock || remaining == resourcePropertyCount,
                "source animation is missing event properties");
    }
    void callback(std::shared_ptr<VMActionCallback>& cb) {
        bool present = bool(cb); io.value(present);
        if (!present) return;
        if (io.in) cb = std::make_shared<VMActionCallback>(&vm, 0, nullptr, nullptr, nullptr, false, false);
        io.value(cb->type);
        Require(cb->type == 1, "unknown action callback");
        reference(cb->Target, "callback target"); reference(cb->StackObject, "callback stack object"); reference(cb->Caller, "callback caller");
        io.value(cb->Interaction); io.value(cb->SetParam); io.value(cb->IsTree);
        Require(cb->Target && cb->Caller && cb->Caller->Thread, "callback has no target or caller");
        uint16_t tree=uint16_t(cb->Interaction);
        if (!cb->IsTree) {
            Require(cb->Target->TreeTable && cb->Target->TreeTableStrings, "callback has no interaction table");
            auto& entries=cb->Target->TreeTable->InteractionByIndex;
            auto it=entries.find(uint8_t(cb->Interaction));
            Require(it!=entries.end() && it->second, "callback interaction is unavailable");
            tree=it->second->ActionFunction;
        }
        // VMActionCallback::Run supports private and semi-global trees.
        Require(tree>=4096,"global action callback is not implemented by the runtime");
        auto resolved=cb->Target->GetBHAVWithOwner(tree,vm.Context);
        Require(resolved && resolved->bhav,"callback action tree is unavailable");
        uint32_t actual=BehaviorSignature(*resolved->bhav), signature=actual;
        uint16_t savedTree=tree;
        io.value(savedTree); io.value(signature);
        Require(savedTree==tree && TS1BehaviorSignatureMatches(*resolved->bhav, signature, io.in && version <= 24),
                "callback routine changed");
    }
    void action(VMQueuedAction& a) {
        reference(a.Callee, "action target"); reference(a.StackObject, "action stack object");
        auto icon = io.out ? PersistedActionIcon(vm, a) : nullptr;
        reference(icon, "action icon");
        if (io.in) a.IconOwner(icon == a.Callee ? nullptr : icon);
        Require(a.Callee, "action has no target");
        owner(a.CodeOwner);
        behavior(a.ActionRoutine, a.CodeOwner, false);
        behavior(a.CheckRoutine, a.CodeOwner, true);
        io.string(a.Name); io.vector(a.Args, 4096);
        io.value(a.InteractionNumber); io.value(a.Cancelled); io.value(a.UserQueued);
        io.value(a.Priority); io.value(a.Mode); io.value(a.Flags); io.value(a.Flags2); io.value(a.UID);
        Require(a.Mode <= VMQueueMode::Idle, "unknown queue mode");
        callback(a.Callback);
    }

    void position(LotView::Model::LotTilePos& pos) {
        io.value(pos.x); io.value(pos.y); io.value(pos.Level);
    }
    void goal(VMFindLocationResult& g) {
        io.value(g.RadianDirection); position(g.Position); io.value(g.Score);
        io.value(g.FaceAnywhere); reference(g.Chair, "route chair"); io.value(g.RouteEntryFlags);
    }
    void portal(Model::VMRoomPortal& saved) {
        VMEntity* entity = io.out ? vm.GetObjectById(saved.ObjectID) : nullptr;
        if (io.out) Require(entity, "saved route names an absent portal");
        reference(entity, "route portal");
        Require(entity && entity->EntryPoints[15].ActionFunction, "route object has no portal entry point");
        saved.ObjectID = entity->ObjectID;
        io.value(saved.TargetRoom);
        const auto actualRoom = vm.Context->GetObjectRoom(entity);
        uint16_t sourceRoom = actualRoom;
        io.value(sourceRoom);
        const auto& graph = vm.Context->RoomInfo;
        Require(sourceRoom == actualRoom && sourceRoom < graph.size() && saved.TargetRoom < graph.size(),
                "route portal room changed");
        if (PreviewUnpublishedPortals) {
            Model::VMRoomPortal candidate;
            Require(!entity->GhostImage && entity->Position().Level>=1 && entity->MultitileGroup &&
                    vm.Context->FindRoomPortal(entity,sourceRoom,candidate) && candidate==saved,
                    "missing directed portal edge");
        } else {
            const auto& edges = graph[sourceRoom].Portals;
            Require(std::find(edges.begin(), edges.end(), saved) != edges.end(), "missing directed portal edge");
        }
    }

    void roomRoute(VMRoutingFrame& r) {
        io.value(r.RoomRouteInvalid);
        if (version >= VMTS1InteractionCheckpoint::LiveRouteRefreshVersion) io.value(r.ReplanOnLiveReturn);
        else if (io.in) r.ReplanOnLiveReturn = false;
        else Require(!r.ReplanOnLiveReturn, "live route refresh requires checkpoint version33");
        bool current = r.CurrentPortal.ObjectID != 0;
        io.value(current);
        if (current) portal(r.CurrentPortal);
        Require(current || r.State != VMRoutingFrameState::ROOM_PORTAL, "active portal route lacks its current edge");
        auto n = io.count(r.Rooms.size(), 32767);
        if (io.in) r.Rooms.resize(n);
        for (auto& edge : r.Rooms) portal(edge);
        std::vector<Model::VMRoomPortal> ignored(r.IgnoredRooms.begin(), r.IgnoredRooms.end());
        if (io.out) std::sort(ignored.begin(), ignored.end(), [](const auto& a, const auto& b) {
            return a.ObjectID == b.ObjectID ? a.TargetRoom < b.TargetRoom : a.ObjectID < b.ObjectID;
        });
        auto k = io.count(ignored.size(), 32767);
        if (io.in) ignored.resize(k);
        for (auto& edge : ignored) {
            portal(edge);
            if (io.in) Require(r.IgnoredRooms.insert(edge).second, "duplicate ignored portal");
        }
        if (n || k || current) {
            // Room numbers refer to generated geometry. Compare the floor maps,
            // including both halves of every tile, before accepting those IDs.
            if (!hasRoomSignature) {
                st::Writer layout(st::Endian::Little);
                for (const auto& level : vm.Context->Architecture()->Rooms) {
                    layout.WriteInt32(level.Width); layout.WriteInt32(level.Height);
                    layout.WriteUInt32(level.Map.size());
                    for (auto tile : level.Map) layout.WriteUInt32(tile);
                }
                roomSignature = Files::Hash::CalculateHash(layout.ToArray());
                hasRoomSignature = true;
            }
            uint32_t saved = roomSignature;
            io.value(saved);
            Require(saved == roomSignature, "route room map changed");
        }
    }
    void route(VMRoutingFrame& r, VMRoutingFrame* parent) {
        // The active route owns these values. Do not call InitRoutes, solve a
        // new path, push a portal BHAV, or consume another random choice on load.
        // Room transitions require identity for the reconstructed room graph.
        if (io.in) r.ParentRoute = parent;
        Require(r.ParentRoute == parent, "route parent differs from the stack");
        // M1 C2: deletion can leave an otherwise live Main route holding its
        // original target. Snapshot only that obsolete route as a failed return;
        // keep its enclosing Main, queue and lifecycle records intact. A fresh
        // route has no path/portal/goal references to resurrect or rebind. Saving
        // must not call HardFail (feedback BHAVs and lockouts mutate the live VM).
        // Ghosts and non-dead replaced instances are not evidence of deletion.
        if (io.out && r.Target && r.Target->Dead && !r.Target->GhostImage) {
            Require(!r.TS1MotionToken, "owned model route has a deleted target");
            Require(r.Target->ObjectID > 0 && r.Target->Object && r.Target->Object->OBJ &&
                    r.Target->Object->OBJ->GUID, "deleted route target has invalid identity");
            Require(r.State <= VMRoutingFrameState::FAILED &&
                    (version >= 4 || r.State != VMRoutingFrameState::ROOM_PORTAL) &&
                    r.Velocity >= 0 && r.Velocity <= 8 &&
                    std::isfinite(r.WalkDirection) && std::isfinite(r.TargetDirection) && std::isfinite(r.TurnTweak) &&
                    (r.HeldResult == -1 || r.HeldResult == int(VMPrimitiveExitCode::RETURN_TRUE) ||
                     r.HeldResult == int(VMPrimitiveExitCode::RETURN_FALSE)), "invalid routing state");
            VMRoutingFrame failed;
            failed.ParentRoute = parent;
            failed.State = VMRoutingFrameState::FAILED;
            failed.PushTick = r.PushTick;
            failed.HeldResult = int8_t(VMPrimitiveExitCode::RETURN_FALSE);
            if (r.IsTS1PassageReplanning()) failed.PassageWait = r.PassageWait;
            route(failed, parent);
            return;
        }
        io.value(r.State); io.value(r.PortalTurns); io.value(r.WaitTime);
        if (version >= 25) io.value(r.TS1MoveAsideWaiting);
        else Require(!r.TS1MoveAsideWaiting, "move-aside wait requires checkpoint version25");
        Require(!r.TS1MoveAsideWaiting || (vm.TS1 && r.WaitTime > 0 && r.State == VMRoutingFrameState::WALKING),
                "invalid move-aside wait");
        if (version >= 26) {
            auto passage = r.PassageWait;
            if (io.out && passage && passage->Blocker &&
                (!passage->HasLiveParticipants() ||
                 ((passage->Replanning || version < VMTS1InteractionCheckpoint::DetachedPassageWaitVersion) &&
                  !passage->PendingOn(passage->Blocker->Thread.get())))) {
                if (passage->Replanning) passage.reset();
                else *passage = {};
            }
            bool linked = passage.has_value();
            io.value(linked);
            if (linked) {
                auto request = passage.value_or(VMRoutingFrame::TS1PassageWait{});
                reference(request.Blocker, "passage blocker");
                reference(request.Destination, "passage request destination");
                io.value(request.Started);
                io.value(request.ActionUID);
                position(request.Position);
                if (version >= 29) io.value(request.Replanning);
                else Require(!request.Replanning, "replanning passage requires checkpoint version29");
                const bool passagePhase = request.Replanning ? request.Blocker != nullptr :
                    ((r.State == VMRoutingFrameState::INITIAL || r.State == VMRoutingFrameState::WALKING) &&
                     !r.TS1MoveAsideWaiting && r.WaitTime == 0);
                Require(vm.TS1 && passagePhase &&
                        request.Started >= 0 && request.Started <= ModelTickLimit &&
                        bool(request.Blocker) == bool(request.Destination), "invalid directed passage association");
                if (request.Blocker) {
                    Require(request.Blocker != r.Caller && dynamic_cast<VMAvatar*>(request.Blocker) &&
                            dynamic_cast<VMGameObject*>(request.Destination) &&
                            request.Destination->Object && request.Destination->Object->OBJ &&
                            request.Destination->Object->OBJ->GUID == 0x000007c4 &&
                            request.Position.Level > 0 && request.Position != LotView::Model::LotTilePos::OUT_OF_WORLD,
                            "invalid directed passage participants or origin");
                } else {
                    Require(request.Started == 0 && request.ActionUID == 0 &&
                            request.Position == LotView::Model::LotTilePos{},
                            "finished passage retains a request identity");
                }
                if (io.in) r.PassageWait = request;
            } else if (io.in) r.PassageWait.reset();
        } else Require(!r.PassageWait, "directed passage request requires checkpoint version26");
        io.value(r.CallFailureTrees); io.value(r.PushTick); io.value(r.HeldResult);
        if (version >= 15) io.value(r.TS1SourceLocomotion);
        else if (io.in) r.TS1SourceLocomotion = false;
        else Require(!vm.TS1 || !r.TS1SourceLocomotion || r.State == VMRoutingFrameState::INITIAL ||
                     r.State == VMRoutingFrameState::FAILED,
                     "source locomotion requires checkpoint version15");
        if (version >= 16) io.value(r.TS1SourceModelRouting);
        else if (io.in) r.TS1SourceModelRouting = false;
        else Require(!vm.TS1 || !r.TS1SourceModelRouting ||
                     r.State == VMRoutingFrameState::INITIAL || r.State == VMRoutingFrameState::FAILED,
                     "source path and turn state requires checkpoint version16");
        if (version >= 18) io.value(r.TS1SharedModelRouting);
        else if (io.in) r.TS1SharedModelRouting = false;
        else Require(!r.TS1MotionToken,
                     "owned model route requires checkpoint version18");
        if (version >= 19) {
            io.value(r.TS1OriginalGraphRouting);io.value(r.TS1MaximumScore);
            io.value(r.TS1MaximumScoreKnown);
            Require(r.TS1MaximumScore >= -1, "original route maximum is below its initial value");
            Require(r.TS1MaximumScoreKnown || r.TS1MaximumScore == -1,
                    "unknown original route maximum retains a score");
        } else if (io.in) {
            r.TS1OriginalGraphRouting=false;r.TS1MaximumScore=-1;r.TS1MaximumScoreKnown=false;
        } else Require(!vm.TS1 || !r.TS1OriginalGraphRouting ||
                     (r.State == VMRoutingFrameState::INITIAL && !r.TS1MaximumScoreKnown) ||
                     r.State == VMRoutingFrameState::FAILED,
                     "original route graph requires checkpoint version19");
        // Older snapshots cannot establish a route-owned request from live PD72.
        if (version >= 10) { io.value(r.TS1PendingFootprint); io.value(r.TS1PendingFootprintKnown); }
        else if (io.in) { r.TS1PendingFootprint = 0; r.TS1PendingFootprintKnown = false; }
        io.value(r.WalkDirection); io.value(r.TargetDirection); io.value(r.IgnoreRooms);
        io.value(r.Timeout); io.value(r.Retries); io.value(r.AttemptedChair); io.value(r.TurnTweak);
        io.value(r.TurnFrames); io.value(r.MoveTotalFrames); io.value(r.MoveFrames); io.value(r.Velocity);
        position(r.PreviousPosition); position(r.CurrentWaypoint);
        Require(r.State <= VMRoutingFrameState::FAILED && (version >= 4 || r.State != VMRoutingFrameState::ROOM_PORTAL) &&
                r.Velocity >= 0 && r.Velocity <= 8 &&
                (r.HeldResult == -1 || r.HeldResult == int(VMPrimitiveExitCode::RETURN_TRUE) ||
                 r.HeldResult == int(VMPrimitiveExitCode::RETURN_FALSE)), "invalid routing state");
        if (version >= 4) roomRoute(r);
        reference(r.Target, "route target");
        bool hasSlot = r.Slot != nullptr; io.value(hasSlot);
        if (hasSlot) {
            if (io.in) { r.OwnedSlot = std::make_unique<SLOTItem>(); r.Slot = r.OwnedSlot.get(); }
            auto& s = *r.Slot;
            io.value(s.Type); io.value(s.Offset.X); io.value(s.Offset.Y); io.value(s.Offset.Z);
            io.value(s.Standing); io.value(s.Sitting); io.value(s.Ground); io.value(s.Rsflags);
            io.value(s.SnapTargetSlot); io.value(s.MinProximity); io.value(s.MaxProximity);
            io.value(s.OptimalProximity); io.value(s.Gradient); io.value(s.Facing);
            io.value(s.Resolution); io.value(s.Height);
            if (version >= 13) {
                io.value(s.RoutingPolicy);
                Require(s.RoutingPolicy == FSO::Files::Formats::IFF::Chunks::SLOTRoutingPolicy::Authored ||
                        s.RoutingPolicy == FSO::Files::Formats::IFF::Chunks::SLOTRoutingPolicy::TS1RelativePosition,
                        "invalid route slot provenance");
                if (s.RoutingPolicy == FSO::Files::Formats::IFF::Chunks::SLOTRoutingPolicy::TS1RelativePosition)
                    Require(ValidTS1RelativeSlot(s), "invalid generated relative-position slot");
            } else {
                Require(io.in || s.RoutingPolicy == FSO::Files::Formats::IFF::Chunks::SLOTRoutingPolicy::Authored,
                        "legacy checkpoint cannot retain generated slot provenance");
                if (io.in) s.RoutingPolicy = FSO::Files::Formats::IFF::Chunks::SLOTRoutingPolicy::Authored;
            }
        }
        if (r.ReplanOnLiveReturn)
            Require(vm.TS1 && r.Target && r.Slot && r.TS1OriginalGraphRouting && r.TS1SharedModelRouting &&
                    (r.State == VMRoutingFrameState::BEGIN_TURN || r.State == VMRoutingFrameState::WALKING ||
                     r.State == VMRoutingFrameState::TURN_ONLY || r.State == VMRoutingFrameState::END_TURN),
                    "live route refresh lacks its active route");
        bool hasWalk = bool(r.WalkTo); io.value(hasWalk);
        if (hasWalk) {
            if (io.in) r.WalkTo = std::make_shared<std::list<st::Point>>();
            const auto n = io.count(r.WalkTo->size(), 65535);
            if (io.in) r.WalkTo->resize(n);
            for (auto& point : *r.WalkTo) { io.value(point.X); io.value(point.Y); }
        }
        bool hasChoices = bool(r.Choices); io.value(hasChoices);
        if (hasChoices) {
            if (io.in) r.Choices = std::make_unique<std::vector<VMFindLocationResult>>();
            auto n = io.count(r.Choices->size(), 65535);
            if (io.in) r.Choices->resize(n);
            for (auto& choice : *r.Choices) goal(choice);
        }
        bool hasGoal = bool(r.CurRoute); io.value(hasGoal);
        if (hasGoal) {
            if (io.in) r.CurRoute=std::make_shared<VMFindLocationResult>();
            goal(*r.CurRoute);
        }
        // Stable order for this unordered runtime set.
        std::vector<VMEntity*> blockers(r.AvatarsToConsider.begin(), r.AvatarsToConsider.end());
        if (io.out) {
            // This is a collision cache, not an interaction participant. A
            // departed avatar is no longer in the room's obstacle collection.
            // Omit only deleted, non-ghost entries from the snapshot; never
            // mutate the running route or bind a reused ID to its replacement.
            blockers.erase(std::remove_if(blockers.begin(), blockers.end(), [](auto e) {
                Require(e != nullptr, "null route blocker");
                if (!e->Dead || e->GhostImage) return false;
                Require(e->ObjectID > 0 && e->Object && e->Object->OBJ && e->Object->OBJ->GUID,
                        "deleted route blocker has invalid identity");
                return true;
            }), blockers.end());
            std::sort(blockers.begin(), blockers.end(), [](auto a, auto b){return a->ObjectID < b->ObjectID;});
        }
        auto n = io.count(blockers.size(), 32767);
        if (io.in) blockers.resize(n);
        for (auto& blocker : blockers) {
            reference(blocker, "route blocker");
            auto a = dynamic_cast<VMAvatar*>(blocker);
            Require(a, "route blocker is not an avatar");
            if (io.in) Require(r.AvatarsToConsider.insert(a).second, "duplicate route blocker");
        }
        if (r.State == VMRoutingFrameState::WALKING) Require(r.CurRoute && r.WalkTo, "walking route lacks a goal or waypoint list");
    }

    void thread(VMThread& t) {
        Require(!t.IsCheck && (version >= 8 || !t.BlockingState) && !t.EODConnection && t.ThreadBreak == VMThreadBreakMode::Active,
                "unrepresented check, debugger, async or EOD state");
        if (io.out && version < 18) for (const auto& frame : t.Stack)
            Require(frame && !frame->TS1MotionToken, "owned model frame requires checkpoint version18");
        if (io.out && version < 25) for (const auto& frame : t.Stack) {
            if (!frame || !frame->IsRoutingFrame()) continue;
            const auto* route = static_cast<const VMRoutingFrame*>(frame.get());
            Require(!route->TS1MoveAsideWaiting && !route->HasTS1MoveAsideSlot(),
                    "move-aside route requires checkpoint version25");
        }
        if (io.out && version < 26) for (const auto& frame : t.Stack) {
            if (frame && frame->IsRoutingFrame())
                Require(!static_cast<const VMRoutingFrame*>(frame.get())->HasTS1PassageWait(),
                        "directed passage request requires checkpoint version26");
        }
        // The plan is shared with the classic writer. Saving an eligible
        // leaf route records the original count-only continuation, without
        // altering the live route or its owning instruction.
        const auto projection = io.out && version >= 16
            ? BuildTS1RouteSavePlan(t, vm.TS1, version >= 18, version >= 25) : TS1RouteSavePlan{};
        Require(!io.out || version >= 16 || t.TS1RouteDefaultsCount == 0,
                "classic default route records require checkpoint version16");
        bool defaultsKnown = io.out ? projection.DefaultsKnown : false;
        uint32_t defaultsCount = io.out ? projection.DefaultsCount : 0;
        if (version >= 16) {
            io.value(defaultsKnown); io.value(defaultsCount);
            Require(defaultsCount <= TS1RouteDefaultsLimit && (defaultsKnown || defaultsCount == 0),
                    "invalid route default provenance");
        }
        if (io.in) {
            t.TS1RouteDefaultsKnown = defaultsKnown;
            t.TS1RouteDefaultsCount = defaultsCount;
        }
        io.value(t.ActiveQueueBlock); io.value(t.QueueDirty);
        io.scalars(t.TempRegisters); io.scalars(t.TempXL);
        io.value(t.LastStackExitCode); io.value(t.Interrupt); io.value(t.ActionUID); io.value(t.DialogCooldown);
        Require(t.LastStackExitCode <= VMPrimitiveExitCode::INTERRUPT, "unknown thread exit code");
        auto n = io.count(t.Queue.size(), 4096);
        Require(t.ActiveQueueBlock >= -1 && t.ActiveQueueBlock < int(n), "active queue index out of bounds");
        std::set<uint16_t> uids;
        for (uint32_t index = 0; index < n; ++index) {
            auto item = io.out ? t.Queue[index] : std::make_shared<VMQueuedAction>();
            Require(bool(item), "empty queue item");
            // EvaluateQueuePriorities erases pending actions whose target died,
            // without running their callback. Record that expiry in the file
            // and apply it only to the candidate queue built during load.
            bool expired = io.out && int(index) > t.ActiveQueueBlock && item->Callee && item->Callee->Dead;
            if (version >= 5) io.value(expired);
            if (expired) {
                int16_t target = io.out ? item->Callee->ObjectID : 0;
                uint32_t guid = io.out ? item->Callee->Object->OBJ->GUID : 0;
                io.value(item->UID); io.value(target); io.value(guid);
                Require(int(index) > t.ActiveQueueBlock && target > 0 && guid, "invalid expired queue item");
            } else {
                action(*item);
                if (io.in) t.Queue.push_back(item);
            }
            Require(uids.insert(item->UID).second, "duplicate action UID");
        }
        auto savedFrames = io.out && version >= 16 ? projection.NativeFrames : t.Stack;
        n = io.count(savedFrames.size(), 1024);
        if (io.in) t.Stack.resize(n);
        auto& frames = io.in ? t.Stack : savedFrames;
        int boundaries = 0;
        VMRoutingFrame* parent = nullptr;
        for (auto& f : frames) {
            bool routing = f && f->IsRoutingFrame();
            io.value(routing);
            if (io.in) {
                if (routing) f=std::make_shared<VMRoutingFrame>(); else f=std::make_shared<VMStackFrame>();
                f->Thread = &t;
            }
            Require(bool(f), "empty stack frame");
            bool historicalIdentity = false;
            owner(f->CodeOwner); behavior(f->Routine, f->CodeOwner, false, &historicalIdentity);
            reference(f->Caller, "frame caller"); reference(f->Callee, "frame callee");
            // FreeSO's frame marshal saves StackObjectID even when the instance
            // has been deleted. Preserve the scalar without reviving the object
            // or binding a later occupant of the same ID. Active owners and
            // targets continue to require an exact live participant.
            VMEntity* stackObject = f->StackObject;
            int16_t rawID = f->StackObjectRawID;
            if (io.out && stackObject && stackObject->Dead) {
                rawID = f->StackObjectID();
                stackObject = nullptr;
            }
            reference(stackObject, "frame stack object"); io.value(rawID);
            if (io.in) { f->StackObject = stackObject; f->StackObjectRawID = rawID; }
            io.value(f->InstructionPointer);
            if (version >= 18) io.value(f->TS1MotionToken);
            else if (io.in) f->TS1MotionToken = 0;
            else Require(!f->TS1MotionToken, "owned model frame requires checkpoint version18");
            if (version >= 24) io.value(f->TS1LegacyReach);
            if (version >= 16) {
                int32_t primitiveState = io.out ? projection.PrimitiveState(f.get()) : 0;
                io.value(primitiveState);
                if (io.in) f->PrimitiveState = primitiveState;
            }
            io.value(f->SpecialResult); io.value(f->ActionTree);
            io.vector(f->Args, 4096); io.vector(f->Locals, 4096);
            if (io.in && !routing && vm.TS1)
                TS1ExpandHistoricalLocals(*f->Routine->Chunk, f->Locals, historicalIdentity, version);
            Require(f->Caller && f->Callee && f->InstructionPointer < f->Routine->Instructions.size() &&
                    f->SpecialResult <= VMSpecialResult::Retry, "invalid saved frame");
            const bool reach = !routing && f->GetCurrentInstruction().Opcode == 47;
            // Old Reach never wrote a phase. PC47 is the structural boundary;
            // neither a clip name nor its clock can recover transfer ownership.
            if (io.in && version < 24) f->TS1LegacyReach = reach;
            Require(!f->TS1LegacyReach || reach, "legacy Reach marker outside its instruction");
            const auto actor = dynamic_cast<VMAvatar*>(f->Caller);
            const bool sourceReach = reach && vm.TS1 && !f->TS1LegacyReach && actor &&
                !actor->TS1ExternalAnimationClock && actor->TS1AnimationController.OriginalLifecycle;
            Require(version >= 24 || !io.out || !sourceReach,
                    "source Reach continuation requires checkpoint version24");
            Require(!io.out || !sourceReach || (f->PrimitiveState >= 0 && f->PrimitiveState <= 3),
                    "invalid source Reach phase");
            if (routing) { auto rf=static_cast<VMRoutingFrame*>(f.get()); route(*rf, parent); parent=rf; }
            else Require(TS1SavedLocalsSizeValid(*f->Routine->Chunk, f->Locals.size(), vm.TS1),
                         "local bank has wrong size");
            if (f->SpecialResult == VMSpecialResult::Interaction) ++boundaries;
        }
        Require(boundaries == t.ActiveQueueBlock + 1, "action frames disagree with active queue");
        if (version >= 8) {
            bool blocked = bool(t.BlockingState); io.value(blocked);
            if (blocked) {
                std::shared_ptr<Primitives::VMDialogResult> result;
                if (io.out) result = std::dynamic_pointer_cast<Primitives::VMDialogResult>(t.BlockingState);
                else result = std::make_shared<Primitives::VMDialogResult>();
                Require(bool(result), "unsupported TS1 async state");
                auto type = Model::TSOPlatform::VMAsyncStateType::DialogResult; io.value(type);
                Require(type == Model::TSOPlatform::VMAsyncStateType::DialogResult, "unsupported TS1 async tag");
                io.value(result->Responded); io.value(result->WaitTime); io.value(result->Version);
                io.value(result->Timeout); io.value(result->ResponseCode);
                io.string(result->ResponseText, VM::TS1TextInputMaxBytes); io.value(result->Type);
                Require(result->WaitTime >= 0 && result->Timeout >= 0 &&
                        uint8_t(result->Type) <= 15 && VM::IsTS1TextInputValid(result->ResponseText),
                        "invalid TS1 dialog state");
                Require(!t.Stack.empty(), "dialog wait has no source frame");
                auto frame = t.Stack.back();
                const auto& instruction = frame->Routine->Instructions[frame->InstructionPointer];
                auto operand = dynamic_cast<Primitives::VMDialogOperand*>(instruction.Operand.get());
                Require((instruction.Opcode == 36 || instruction.Opcode == 38 || instruction.Opcode == 39) &&
                        operand && operand->Type == result->Type &&
                        (operand->Flags & Primitives::VMDialogFlags::Continue) == 0,
                        "dialog wait disagrees with source primitive");
                Require(instruction.Opcode != 39 || (frame->Callee && frame->Callee->SemiGlobal),
                        "dialog semiglobal source missing");
                Require(instruction.Opcode != 38 || (frame->Global() && frame->Global()->Resource),
                        "dialog global source missing");
                // Presentation is local (same as FreeSO's HasDisplayed). Fresh
                // UI must be rebuilt, without consuming an accepted response.
                if (io.in) { result->HasDisplayed = false; t.BlockingState = result; }
            } else if (io.in) t.BlockingState.reset();
        }
        if (version >= 12) {
            auto uses=io.count(t.TS1ObjectUses.size(),1024);
            if (io.in) t.TS1ObjectUses.resize(uses);
            int32_t previous=0;
            for (auto& use : t.TS1ObjectUses) {
                int32_t depth = io.out && version >= 16 ? projection.NativeDepth(use.StackDepth) : use.StackDepth;
                reference(use.Target,"object use target");io.value(depth);io.value(use.Flag);
                if (io.in) use.StackDepth = depth;
                Require(depth>0 && size_t(depth)<=frames.size() && depth>previous,
                        "invalid object use depth");
                const auto& ownerFrame=frames[size_t(depth-1)];
                Require(ownerFrame && !ownerFrame->IsRoutingFrame() && ownerFrame->Routine,
                        "object use ends on a non-authored frame");
                previous=depth;
            }
            reference(t.TS1FlaggedUseTarget,"flagged object use target");
            auto& last=t.TS1LastInteraction;
            io.value(last.UID);io.value(last.CallerID);io.value(last.TargetID);io.value(last.Icon);
            io.value(last.TTAIndex);for(auto& argument : last.Args)io.value(argument);
            io.value(last.Priority);io.value(last.ActionTreeID);io.value(last.Attenuation);io.value(last.Flags);
        }
    }
    void outfit(uint64_t& id) {
        io.value(id);
        auto content=Content::TS1::TS1AvatarContent::Get();
        if (!content->IsTS1OutfitID(id)) return;
        std::string key;
        if (io.out) {
            auto registered=content->GetOutfit(id);
            Require(registered,"missing registered TS1 outfit");
            key=registered->Name;
        }
        io.string(key);
        if (io.in) {
            // RegisterOutfit computes Name from appearance, texture and the six
            // original hand strings. The synthetic ID alone cannot reload them.
            std::vector<std::string> parts;
            size_t start=0;
            for (;;) {
                auto end=key.find('|',start);
                parts.emplace_back(key.substr(start,end==std::string::npos?end:end-start));
                if (end==std::string::npos) break;
                start=end+1;
            }
            Require(parts.size()==2 || parts.size()==8,"invalid TS1 outfit identity");
            bool hands=parts.size()==8;
            Require(content->RegisterOutfit(parts[0],parts[1],hands,hands?&parts[2]:nullptr)==id,
                    "outfit identity changed");
        }
    }
    void routeTail(AvatarRecord& a) {
        if (version < 30) {
            Require(!a.routeTail, "detached movement requires checkpoint version30");
            return;
        }
        bool present = bool(a.routeTail);
        io.value(present);
        if (!present) return;
        Require(vm.TS1, "detached movement outside TS1");
        if (io.in) {
            a.routeTail = std::make_shared<VMRoutingFrame>();
            a.routeTail->TS1SourceLocomotion = a.routeTail->TS1SourceModelRouting =
                a.routeTail->TS1OriginalGraphRouting = a.routeTail->TS1SharedModelRouting = true;
            a.routeTail->WalkTo = std::make_shared<std::list<st::Point>>();
            a.routeTail->CurRoute = std::make_shared<VMFindLocationResult>();
        }
        auto& r = *a.routeTail;
        Require(r.WalkTo && r.CurRoute && !r.CurRoute->Chair &&
                r.TS1SourceLocomotion && r.TS1SourceModelRouting &&
                r.TS1OriginalGraphRouting && r.TS1SharedModelRouting,
                "detached movement lacks source geometry");
        io.value(r.State);
        io.value(r.WalkDirection); io.value(r.TargetDirection);
        io.value(r.TurnTweak); io.value(r.TurnFrames);
        io.value(r.MoveTotalFrames); io.value(r.MoveFrames); io.value(r.Velocity);
        position(r.PreviousPosition); position(r.CurrentWaypoint);
        goal(*r.CurRoute);
        const auto size = io.count(r.WalkTo->size(), 65535);
        if (io.in) r.WalkTo->resize(size);
        for (auto& point : *r.WalkTo) {
            io.value(point.X); io.value(point.Y);
            Require(point.X >= INT16_MIN && point.X <= INT16_MAX &&
                    point.Y >= INT16_MIN && point.Y <= INT16_MAX,
                    "detached waypoint exceeds the lot coordinate range");
        }
        Require(!r.CurRoute->Chair && r.Velocity >= 0 && r.Velocity <= 8 &&
                std::isfinite(r.WalkDirection) && std::isfinite(r.TargetDirection) &&
                std::isfinite(r.TurnTweak) && std::isfinite(r.CurRoute->RadianDirection) &&
                (r.State == VMRoutingFrameState::WALKING ||
                 r.State == VMRoutingFrameState::BEGIN_TURN ||
                 r.State == VMRoutingFrameState::TURN_ONLY ||
                 r.State == VMRoutingFrameState::END_TURN),
                "invalid detached movement geometry");
    }
    void modelMotion(Routing::TS1MotionRequest& m, bool allowScriptState = false,
                     bool detached = false) {
        Require(!m.ModelUpdating, "model update is in progress");
        allowScriptState=allowScriptState && version>=21;
        if (version < 18) {
            Require(!io.out || (m.Kind == Routing::TS1MotionKind::None && !m.Token),
                    "owned model motion requires checkpoint version18");
            if (io.in) m = Routing::TS1MotionRequest{};
            return;
        }
        io.value(m.Kind); io.value(m.Token); io.value(m.NextToken);
        io.value(m.OwnerFrame); io.value(m.OwnerCaller); io.value(m.OwnerCallee);
        io.value(m.OwnerCodeGUID); io.value(m.OwnerRoutine); io.value(m.OwnerPC);
        io.value(m.Status); io.value(m.ModelState); io.value(m.Outcome);
        io.value(m.PathCursor); io.value(m.Stopped); io.value(m.StopDeadline);
        io.value(m.StopRequested); io.value(m.LastModelTick);
        auto n = io.count(m.Path.size(), 65536);
        if (io.in) m.Path.resize(n);
        for (auto& point : m.Path) { io.value(point.X); io.value(point.Y); }
        io.value(m.TargetX); io.value(m.TargetY); io.value(m.TargetHeading);
        io.value(m.StartX); io.value(m.StartY); io.value(m.StartHeading);
        io.value(m.EndX); io.value(m.EndY); io.value(m.EndHeading);
        io.value(m.SegmentProgress); io.value(m.StopPhase1); io.value(m.StopPhase2);
        io.value(m.StopDistance1); io.value(m.StopDistance2);
        io.value(m.TurnStart); io.value(m.TurnResidual);
        io.value(m.StopProfileKnown); io.string(m.StopProfileAnimation);
        io.value(m.StopProfileSignature); io.value(m.ForegroundInterruptible);
        io.string(m.ForegroundAnimation);
        io.value(m.PendingFailureCode); io.value(m.PendingFailureBlocker);
        io.value(m.PendingCollisionStatus); io.value(m.PendingCollisionObject);
        io.value(m.BlendActive); io.value(m.BlendStart); io.value(m.BlendDuration);
        io.value(m.BlendFrom); io.value(m.BlendTo);
        Require(m.PendingFailureCode >= -1 && m.PendingFailureCode <= 13 &&
                (m.PendingFailureCode == -1 || (m.Kind == Routing::TS1MotionKind::Route && m.Status == 3)),
                "invalid deferred model routing failure");
        Require(m.PendingCollisionStatus >= -1 && m.PendingCollisionStatus <= 50 &&
                m.PendingCollisionStatus != 6 &&
                (m.PendingCollisionStatus == -1 || (m.Kind == Routing::TS1MotionKind::Route &&
                    (m.Status == 1 || m.Status == -1))), "invalid deferred model collision");
        Require(m.Status >= -1 && m.Status <= 3 && m.Outcome >= 0 && m.Outcome <= 3 &&
                (m.Stopped == 0 || m.Stopped == 1), "invalid model status, outcome or stopped flag");
        Require(m.LastModelTick >= -1 && m.LastModelTick <= ModelTickLimit,
                "model tick exceeds the saved clock");
        Require(!m.BlendActive || (m.Kind != Routing::TS1MotionKind::None &&
                    !m.ForegroundAnimation.empty() && m.BlendDuration >= 100 &&
                    m.BlendFrom >= 0 && m.BlendFrom <= 1 && m.BlendTo >= 0 && m.BlendTo <= 1),
                "invalid active model foreground blend");
        Require(uint8_t(m.Kind) <= uint8_t(Routing::TS1MotionKind::Body) && m.NextToken,
                "invalid model motion kind or next token");
        if (detached) {
            allowScriptState = false;
            Require(m.Kind == Routing::TS1MotionKind::Route && m.OwnerFrame == -1 &&
                    m.OwnerCaller == 0 && m.OwnerCallee == 0 && m.OwnerCodeGUID == 0 &&
                    m.OwnerRoutine == 0 && m.OwnerPC == 0 &&
                    (m.Status == 1 || m.Status == -1) &&
                    m.PendingFailureCode == -1 && m.PendingCollisionStatus == -1,
                    "invalid detached motion owner");
        }
        if (m.Kind == Routing::TS1MotionKind::None) {
            Require(!m.Token && m.OwnerFrame == -1 && m.Path.empty() && m.Status == 0 &&
                    m.ModelState == 3 && m.Outcome == 0 && m.Stopped == 1 && m.PathCursor == -1,
                    "inactive model motion retains ownership or active state");
        } else {
            Require(m.Token && (detached || (m.OwnerFrame >= 0 && m.OwnerFrame < 1024 &&
                    m.OwnerCaller > 0 && m.OwnerCallee > 0 && m.OwnerCodeGUID && m.OwnerRoutine)) &&
                    n >= 3 && m.PathCursor >= -1 && m.PathCursor <= int32_t(n)-2,
                    "invalid owned model motion record");
            const bool scriptState=allowScriptState && m.ModelState>=0 && m.ModelState<=2;
            const bool transitionState = version >= 22 &&
                (m.ModelState == 5 || m.ModelState == 6 || m.ModelState == 7 ||
                 m.ModelState == 11 || m.ModelState == 12);
            Require(scriptState || transitionState || m.ModelState == 3 || m.ModelState == 4 || m.ModelState == 9 ||
                    ((version >= 22 || m.Kind == Routing::TS1MotionKind::Route) && m.ModelState == 10),
                    "invalid owned model state");
            Require(m.Status == 0 ? m.Stopped == 1 && m.PathCursor == -1 :
                    m.Stopped == 0 && m.PathCursor >= 0,
                    "model stopped state disagrees with its cursor");
            Require((m.Status != 1 && m.Status != -1) || m.Outcome <= 1 ||
                    (version >= 22 && m.ModelState == 7),
                    "pending model has a terminal outcome");
            Require(m.Status != 2 || ((m.Outcome == 2 || (version >= 23 && m.Outcome == 1)) &&
                    (m.ModelState == 3 || scriptState)),
                    "ready model has an inconsistent outcome or state");
            Require(m.Status != 3 || m.Outcome == 3,
                    "failed model has no failure outcome");
        }
        Require(m.StopProfileKnown ? !m.StopProfileAnimation.empty() && m.StopProfileSignature != 0 :
                m.StopProfileAnimation.empty() && m.StopProfileSignature == 0 &&
                m.StopPhase1 == 0 && m.StopPhase2 == 0 && m.StopDistance1 == 0 && m.StopDistance2 == 0,
                "model stop profile binding disagrees with its values");
    }
    void validateModelMotion(const Routing::TS1MotionRequest& m, VMAvatar* avatar,
                             const std::vector<std::shared_ptr<VMStackFrame>>& frames,
                             const VMThread* thread = nullptr, const VMRoutingFrame* tail = nullptr) {
        size_t tokenCount = 0;
        for (const auto& frame : frames) if (frame->TS1MotionToken) {
            Require(avatar && m.Kind != Routing::TS1MotionKind::None &&
                    frame->TS1MotionToken == m.Token,
                    "dangling model frame token");
            ++tokenCount;
        }
        if (m.Kind == Routing::TS1MotionKind::None) {
            Require(tokenCount == 0, "inactive model motion has a frame token");
            return;
        }
        if (tail) {
            Require(avatar && tokenCount == 0 && m.OwnerFrame == -1,
                    "detached movement retains a script frame token");
            return;
        }
        Require(avatar && tokenCount == 1 && m.OwnerFrame >= 0 && size_t(m.OwnerFrame) < frames.size(),
                "model owner frame is missing or duplicated");
        const auto& frame = *frames[size_t(m.OwnerFrame)];
        Require((!thread || frame.Thread == thread) && frame.TS1MotionToken == m.Token && frame.Caller == avatar &&
                m.OwnerCaller == avatar->ObjectID && frame.Callee &&
                frame.Callee->ObjectID == m.OwnerCallee && frame.CodeOwner && frame.CodeOwner->OBJ &&
                frame.CodeOwner->OBJ->GUID == m.OwnerCodeGUID && frame.Routine &&
                frame.Routine->ID == m.OwnerRoutine && frame.InstructionPointer == m.OwnerPC &&
                frame.InstructionPointer < frame.Routine->Instructions.size(),
                "model owner identity differs from its frame");
        if (m.Kind == Routing::TS1MotionKind::Body) {
            Require(!frame.IsRoutingFrame() && frame.PrimitiveState == 1 &&
                    frame.Routine->Instructions[frame.InstructionPointer].Opcode == 22,
                    "body model owner is not a waiting OP22 frame");
        } else {
            auto route = dynamic_cast<const VMRoutingFrame*>(&frame);
            Require(route && route->TS1SharedModelRouting,
                    "route model owner lacks shared model routing");
        }
    }
    static bool matchesClassicRouteStack(const VMThread& thread, const TS1RouteSavePlan& projection,
                                         const OBJMInstance& classic, const OBJT& types,
                                         const VMStackFrame* unmarkedRouteOwner = nullptr) {
        const auto& uses = classic.PersonData.ObjectUses;
        if (projection.ClassicRecordCount != uint32_t(classic.PersonData.RoutingFrameCount) ||
            projection.ClassicFrames.size() != classic.Stack.size() || thread.TS1ObjectUses.size() != uses.size())
            return false;
        for (size_t i = 0; i < classic.Stack.size(); ++i) {
            const auto& f = *projection.ClassicFrames[i];
            const auto& saved = classic.Stack[i];
            const auto code = std::find_if(types.Entries.begin(), types.Entries.end(), [&](const auto& type) {
                return type.TypeID == saved.CodeOwnerObjType;
            });
            // Older saves can omit a named callback's route state. The caller
            // has already matched the exact callback and its owner.
            const bool oldCallbackState = &f == unmarkedRouteOwner &&
                f.PrimitiveState == 0 && saved.PrimitiveState == 0;
            if (code == types.Entries.end() || !f.CodeOwner || !f.CodeOwner->OBJ ||
                code->GUID != f.CodeOwner->OBJ->GUID || f.Routine->ID != uint16_t(saved.TreeID) ||
                f.InstructionPointer != uint16_t(saved.NodeID) || f.StackObjectID() != saved.StackObjectID ||
                (!oldCallbackState && projection.ClassicPrimitiveState(&f) != saved.PrimitiveState) ||
                saved.Parameters.size() > f.Args.size() || saved.Locals.size() > f.Locals.size() ||
                !std::equal(saved.Parameters.begin(), saved.Parameters.end(), f.Args.begin()) ||
                !std::equal(saved.Locals.begin(), saved.Locals.end(), f.Locals.begin()))
                return false;
        }
        for (size_t i = 0; i < uses.size(); ++i) {
            const auto& live = thread.TS1ObjectUses[i];
            const auto& saved = uses[i];
            if ((live.Target ? live.Target->ObjectID : 0) != saved.TargetID ||
                live.Flag != saved.Unknown2 || projection.ClassicDepth(live.StackDepth) != saved.StackLength)
                return false;
        }
        return true;
    }

    static void installClassicRouteDefaults(VMThread& thread, const TS1RouteSavePlan& projection,
                                            const OBJMInstance& classic) {
        for (size_t i = 0; i < classic.Stack.size(); ++i)
            projection.ClassicFrames[i]->PrimitiveState = classic.Stack[i].PrimitiveState;
        for (size_t i = 0; i < thread.TS1ObjectUses.size(); ++i)
            thread.TS1ObjectUses[i].StackDepth = classic.PersonData.ObjectUses[i].StackLength;
        thread.Stack.erase(std::remove_if(thread.Stack.begin(), thread.Stack.end(),
            [](const auto& frame) { return frame->IsRoutingFrame(); }), thread.Stack.end());
        thread.TS1RouteDefaultsCount = projection.ClassicRecordCount;
    }

    void prepareResidentialPassageRestart(Record& record, const OBJMInstance& classic, const OBJT& types) {
        auto& thread = *record.preparedThread;
        if (!classic.HasPersonData || classic.PersonData.RoutingFrameCount != 1 || record.container ||
            !thread.TS1RouteDefaultsKnown || thread.TS1RouteDefaultsCount != 0 ||
            record.avatar->modelMotion.Kind != Routing::TS1MotionKind::None ||
            classic.X != record.position.x || classic.Y != record.position.y ||
            classic.Level != record.position.Level)
            return;

        const auto frame = std::find_if(thread.Stack.begin(), thread.Stack.end(),
            [](const auto& candidate) { return candidate->IsRoutingFrame(); });
        if (frame == thread.Stack.end() || frame == thread.Stack.begin()) return;
        const auto& route = static_cast<const VMRoutingFrame&>(**frame);
        if (!route.IsOutermostRoute() || route.TS1MoveAsideWaiting || route.HasTS1MoveAsideSlot()) return;
        const auto index = size_t(frame - thread.Stack.begin());
        auto* callback = TS1PendingPassageWait(thread, index, route);
        if (!callback) return;
        const auto projection = BuildTS1RouteSavePlan(thread, true, true, true);
        auto* owner = (frame - 1)->get();
        if (projection.ClassicFrames.size() + 1 != thread.Stack.size() ||
            projection.ClassicPrimitiveState(owner) != TS1RoutePassageCallbackState ||
            !matchesClassicRouteStack(thread, projection, classic, types, owner))
            return;
        const auto callbackDepth = int32_t(index + 2);
        const bool usesCaller = std::any_of(thread.TS1ObjectUses.begin(), thread.TS1ObjectUses.end(),
            [&](const auto& use) { return use.StackDepth == callbackDepth && use.Target == record.entity; });
        if (!usesCaller) return;

        // Residential reopen restores the authored wait animation above an
        // empty route record. The instruction retries after the callback.
        callback->SpecialResult = VMSpecialResult::Retry;
        installClassicRouteDefaults(thread, projection, classic);
        owner->PrimitiveState = TS1RoutePassageCallbackState;
    }

    void prepareResidentialChairRestart(Record& record, const OBJMInstance& classic, const OBJT& types) {
        auto& avatar = *record.avatar;
        auto& thread = *record.preparedThread;
        if (!classic.HasPersonData || classic.PersonData.RoutingFrameCount != 1 ||
            !thread.TS1RouteDefaultsKnown || thread.TS1RouteDefaultsCount != 0 ||
            avatar.modelMotion.Kind != Routing::TS1MotionKind::None ||
            classic.X != record.position.x || classic.Y != record.position.y ||
            classic.Level != record.position.Level)
            return;

        const auto frame = std::find_if(thread.Stack.begin(), thread.Stack.end(),
            [](const auto& candidate) { return candidate->IsRoutingFrame(); });
        if (frame == thread.Stack.end() || frame == thread.Stack.begin()) return;
        const auto& route = static_cast<const VMRoutingFrame&>(**frame);
        if (!route.IsOutermostRoute() || route.HasTS1PassageWait() ||
            route.TS1MoveAsideWaiting || route.HasTS1MoveAsideSlot()) return;
        const auto index = size_t(frame - thread.Stack.begin());
        auto* callback = TS1PendingChairEntry(thread, index, route);
        if (!callback || callback->SpecialResult != VMSpecialResult::Normal) return;

        const auto projection = BuildTS1RouteSavePlan(thread, true, true, true);
        const auto owner = *(frame - 1);
        if (projection.ClassicFrames.size() + 1 != thread.Stack.size() ||
            projection.ClassicPrimitiveState(owner.get()) != TS1RouteChairCallbackState ||
            !matchesClassicRouteStack(thread, projection, classic, types, owner.get()))
            return;
        const auto callbackDepth = int32_t(index + 2);
        const bool usesChair = std::any_of(thread.TS1ObjectUses.begin(), thread.TS1ObjectUses.end(),
            [&](const auto& use) { return use.StackDepth == callbackDepth && use.Target == callback->Callee; });
        if (!usesChair) return;

        // Older native saves could leave the transfer pending even after the
        // chair script installed its foreground. Repair that suspended clip
        // here, while its route, callback and object use have a classic match.
        auto& controller = avatar.animationController;
        const auto& leaf = *thread.Stack.back();
        if (version < 31 && controller.OriginalLifecycle && controller.ScriptActive == 1 &&
            controller.ModelState == 0 && controller.MotionForegroundTransfer &&
            avatar.animations.size() == 1 && leaf.Caller == record.entity &&
            leaf.Routine && leaf.InstructionPointer < leaf.Routine->Instructions.size() &&
            leaf.Routine->Instructions[leaf.InstructionPointer].Opcode == 44) {
            const auto& clip = avatar.animations.front();
            if (clip && clip->TS1Clock && clip->TS1ScriptAnimation && clip->TS1CompositionPriority == 1) {
                controller.MotionForegroundTransfer = 0;
                clip->TS1CompositionPriority = 6;
                clip->TS1RootTranslationMode = 0;
                clip->TS1RootRotationMode = 0;
            }
        }

        // The DVD restores an empty route descriptor beneath the authored
        // chair function. Its retry resumes only after that function returns.
        callback->SpecialResult = VMSpecialResult::Retry;
        installClassicRouteDefaults(thread, projection, classic);
        owner->PrimitiveState = TS1RouteChairCallbackState;
    }

    // The DVD restores a count-only descriptor during a turn, walk, or run.
    // Keep the authored instruction and let its ordinary retry do the search.
    void prepareResidentialLeafRestart(Record& record, const OBJMInstance& classic,
                                       const OBJT& types, unsigned heading,
                                       const std::map<int16_t, Record>& records) {
        auto& a = *record.avatar;
        const auto& model = a.modelMotion;
        const auto& controller = a.animationController;
        auto& thread = *record.preparedThread;
        const auto& person = classic.PersonData;
        if (!classic.HasPersonData || record.container || record.position.Level <= 0 ||
            classic.X != record.position.x || classic.Y != record.position.y || classic.Level != record.position.Level ||
            person.RoutingFrameCount != 1 || !person.Animation.empty() || !person.CarryAnimation.empty() || a.carry ||
            a.person[int(Model::VMPersonDataVariable::IsSwimming)] ||
            !controller.OriginalLocomotion || controller.ScriptActive || controller.ClassicPoseEventsPending ||
            !controller.Events.empty() || a.animations.size() != 1 || !a.animations.front() ||
            a.animations.front()->TS1ScriptAnimation || !thread.TS1RouteDefaultsKnown ||
            thread.TS1RouteDefaultsCount != 0 || thread.Stack.size() < 2 ||
            model.Kind != Routing::TS1MotionKind::Route || model.Status != 1 ||
            (model.ModelState != 4 && model.ModelState != 9 && model.ModelState != 10) || model.StopRequested ||
            model.PendingCollisionStatus != -1 || model.PendingFailureCode != -1 ||
            model.OwnerFrame != int32_t(thread.Stack.size() - 1))
            return;

        const auto* route = dynamic_cast<const VMRoutingFrame*>(thread.Stack.back().get());
        if (!route || !route->IsOutermostRoute() || !route->TS1OriginalGraphRouting ||
            !route->TS1SharedModelRouting || route->HasTS1PassageWait() || route->TS1MoveAsideWaiting ||
            route->HasTS1MoveAsideSlot() || route->HeldResult != -1 ||
            (route->State != VMRoutingFrameState::BEGIN_TURN && route->State != VMRoutingFrameState::WALKING))
            return;
        if (route->OwnedSlot && route->Target) {
            const auto target = records.find(route->Target->ObjectID);
            if (target != records.end() && target->second.moveAsideSlot) return;
        }

        const auto projection = BuildTS1RouteSavePlan(thread, true);
        if (!projection.LeafProjected || projection.ClassicFrames.size() + 1 != thread.Stack.size() ||
            classic.Stack.empty() || classic.Stack.back().PrimitiveState == 0 ||
            !matchesClassicRouteStack(thread, projection, classic, types))
            return;

        installClassicRouteDefaults(thread, projection, classic);
        projectResidentialStanding(record, heading);
    }

    // On residential reopen the DVD rebuilds a suspended portal approach
    // when its walking-start clip is absent from the classic companion. The
    // exact native request remains available for snapshot/visit restoration.
    void prepareResidentialPortalRestart(Record& record, const OBJMInstance& classic,
                                         const OBJT& types, unsigned heading,
                                         const std::map<int16_t, Record>& records) {
        auto& a = *record.avatar;
        auto& model = a.modelMotion;
        auto& controller = a.animationController;
        auto& thread = *record.preparedThread;
        const auto& person = classic.PersonData;
        constexpr int walkingStartCode = 19;
        constexpr int walkingStartState = 6;
        const bool walkingStart = controller.MotionTransitionKnown && controller.MotionCode == walkingStartCode &&
            model.ModelState == walkingStartState;
        const bool walking = model.ModelState == 9 && controller.MotionCode == 20;
        if (!classic.HasPersonData || record.container || record.position.Level <= 0 ||
            classic.X != record.position.x || classic.Y != record.position.y ||
            classic.Level != record.position.Level ||
            !person.Animation.empty() || !person.CarryAnimation.empty() || a.carry ||
            a.person[int(Model::VMPersonDataVariable::IsSwimming)] ||
            !controller.OriginalLocomotion || (!walkingStart && !walking) || controller.ScriptActive != 0 ||
            controller.ClassicPoseEventsPending || !controller.Events.empty() ||
            model.Kind != Routing::TS1MotionKind::Route || model.Status != 1 ||
            model.StopRequested || model.PendingCollisionStatus != -1 || model.PendingFailureCode != -1 ||
            model.OwnerFrame < 0 || size_t(model.OwnerFrame) + 1 != thread.Stack.size() ||
            a.animations.size() != 1 || !a.animations.front() || a.animations.front()->TS1ScriptAnimation ||
            !thread.TS1RouteDefaultsKnown || thread.TS1RouteDefaultsCount != 0 ||
            person.RoutingFrameCount != 2)
            return;

        const auto moveAside = [&](const VMRoutingFrame& route) {
            if (route.TS1MoveAsideWaiting || route.HasTS1MoveAsideSlot()) return true;
            if (!route.OwnedSlot || !route.Target) return false;
            const auto target = records.find(route.Target->ObjectID);
            return target != records.end() && target->second.moveAsideSlot != nullptr;
        };
        const auto* inner = dynamic_cast<const VMRoutingFrame*>(thread.Stack.back().get());
        if (!inner || inner->State != VMRoutingFrameState::WALKING ||
            !inner->ParentRoute || !inner->TS1OriginalGraphRouting || !inner->TS1SharedModelRouting ||
            moveAside(*inner) ||
            inner->HasTS1PassageWait() || inner->HeldResult != -1 ||
            !inner->Slot || inner->Slot->RoutingPolicy != SLOTRoutingPolicy::TS1RelativePosition)
            return;
        const auto* outer = inner->ParentRoute;
        if (outer->State != VMRoutingFrameState::ROOM_PORTAL || !outer->IsOutermostRoute() ||
            !outer->TS1OriginalGraphRouting || !outer->TS1SharedModelRouting || moveAside(*outer) ||
            outer->HasTS1PassageWait() || outer->HeldResult != -1 || !inner->Target ||
            outer->CurrentPortal.ObjectID != inner->Target->ObjectID)
            return;
        const auto outerFrame = std::find_if(thread.Stack.begin(), thread.Stack.end(), [&](const auto& f) {
            return f.get() == outer;
        });
        if (outerFrame == thread.Stack.end() || outerFrame == thread.Stack.begin() ||
            outerFrame + 1 == thread.Stack.end()) return;
        auto& callback = **(outerFrame + 1);
        constexpr size_t portalEntryPoint = 15;
        if (callback.IsRoutingFrame() || callback.SpecialResult != VMSpecialResult::Normal ||
            callback.Caller != record.entity || callback.Callee != inner->Target ||
            !callback.Routine || inner->Target->EntryPoints.size() <= portalEntryPoint ||
            callback.Routine->ID != inner->Target->EntryPoints[portalEntryPoint].ActionFunction)
            return;

        // The two route owners and callback must be represented by the same
        // authored frames in both graphs. There can be no extra descriptors.
        const auto projection = BuildTS1RouteSavePlan(thread, true, true, true);
        if (projection.ClassicRecordCount != 2 ||
            projection.ClassicFrames.size() + 2 != thread.Stack.size() ||
            projection.ClassicPrimitiveState((outerFrame - 1)->get()) != 2 ||
            projection.ClassicPrimitiveState((thread.Stack.end() - 2)->get()) != 3 ||
            !matchesClassicRouteStack(thread, projection, classic, types))
            return;
        const auto callbackDepth = int32_t(outerFrame - thread.Stack.begin()) + 2;
        const bool callbackUsesPortal = std::any_of(thread.TS1ObjectUses.begin(), thread.TS1ObjectUses.end(),
            [&](const auto& use) { return use.StackDepth == callbackDepth && use.Target == inner->Target; });
        if (!callbackUsesPortal) return;

        callback.SpecialResult = VMSpecialResult::Retry;
        installClassicRouteDefaults(thread, projection, classic);
        projectResidentialStanding(record, heading);
    }
    void prepareResidentialTargetLoss(Record& record, const OBJMInstance& classic,
                                      unsigned heading, const std::map<int16_t, Record>& records) {
        auto& a = *record.avatar;
        const auto& model = a.modelMotion;
        auto& thread = *record.preparedThread;
        const auto& person = classic.PersonData;
        if (!classic.HasPersonData || !person.Animation.empty() || person.RoutingFrameCount != 1 ||
            record.container || !a.animationController.OriginalLocomotion || a.animationController.ScriptActive ||
            !a.animationController.Events.empty() || model.Kind != Routing::TS1MotionKind::Route ||
            model.Status != 1 || model.ModelState != 9 || !model.StopRequested ||
            model.PendingCollisionStatus != -1 || model.PendingFailureCode != -1 ||
            !thread.TS1RouteDefaultsKnown || thread.TS1RouteDefaultsCount != 0 || thread.Stack.size() < 2 ||
            model.OwnerFrame != int32_t(thread.Stack.size() - 1) ||
            classic.Stack.size() + 1 != thread.Stack.size())
            return;
        auto* route = dynamic_cast<VMRoutingFrame*>(thread.Stack.back().get());
        if (!route || !route->Target) return;
        const auto target = records.find(route->Target->ObjectID);
        if (target == records.end() || target->second.container) return;
        const bool outside = VMRoutingFrame::IsTS1UnplacedRouteTarget(target->second.position);
        if (!route->IsTS1WalkWithLostTarget(thread, outside)) return;
        auto& owner = *thread.Stack[thread.Stack.size() - 2];
        const auto& saved = classic.Stack.back();
        if (saved.TreeID != owner.Routine->ID || saved.NodeID != owner.InstructionPointer ||
            saved.StackObjectID != owner.StackObjectID() ||
            (saved.PrimitiveState != VMRoutingFrame::TS1LostTargetState && saved.PrimitiveState != 3) ||
            std::any_of(thread.TS1ObjectUses.begin(), thread.TS1ObjectUses.end(),
                [&](const auto& use) { return size_t(use.StackDepth) >= thread.Stack.size(); }))
            return;
        // Consume the same placeholder on the next interpreter pass. Older
        // native saves wrote generic poll state 3 for this exact boundary.
        owner.PrimitiveState = VMRoutingFrame::TS1LostTargetState;
        thread.Stack.pop_back();
        thread.TS1RouteDefaultsCount = 1;
        projectResidentialStanding(record, heading);
    }
    static void projectResidentialStanding(Record& record, unsigned heading) {
        auto& a = *record.avatar;
        auto& model = a.modelMotion;
        auto& controller = a.animationController;
        const bool detached = bool(a.routeTail);
        a.routeTail.reset();
        const auto token = model.NextToken;
        model = Routing::TS1MotionRequest{};
        model.NextToken = token;
        // No foreground script is pending. Reset the locomotion history
        // while keeping independent carry bookkeeping.
        Model::VMTS1AnimationControllerState standing;
        standing.OriginalLifecycle = controller.OriginalLifecycle;
        standing.CarrySuppressed = controller.CarrySuppressed;
        standing.CarryKind = controller.CarryKind;
        standing.CarryCachedIndex = controller.CarryCachedIndex;
        if (detached) {
            standing.Events = std::move(controller.Events);
            standing.EventsRun = controller.EventsRun;
            standing.ClassicPoseEventsPending = controller.ClassicPoseEventsPending;
        }
        controller = std::move(standing);
        a.animations.clear();
        a.motionPositionKnown = false;
        a.motionX = record.position.x;
        a.motionY = record.position.y;
        a.motionPublishedX = record.position.x;
        a.motionPublishedY = record.position.y;
        a.direction = (heading & 7u) * float(M_PI / 4.0);
        a.velocity = {};
    }
    void validateModelProfile(const Routing::TS1MotionRequest& m, VMAvatar& live) {
        if (!m.StopProfileKnown) return;
        Require(live.Avatar && live.Avatar->BaseSkeleton && !m.StopProfileAnimation.empty() &&
                m.StopProfileSignature, "model stop profile has no resource binding");
        auto resource = Content::Content::Get()->AvatarAnimations->Get(m.StopProfileAnimation + ".anim");
        Require(resource && Routing::TS1StopProfileSignature(*resource, *live.Avatar->BaseSkeleton) ==
                m.StopProfileSignature, "model stop profile animation or skeleton changed");
    }
    void avatarTiming(AvatarRecord& a) {
        if (version >= 15) {
            io.value(a.rawAnimationClock); io.value(a.hurryableAnimation);
            io.value(a.motionPositionKnown); io.value(a.motionX); io.value(a.motionY);
            io.value(a.motionLevel); io.value(a.motionRate); io.value(a.motionRateTick);
            if (version >= 16) { io.value(a.motionPublishedX); io.value(a.motionPublishedY); }
            Require(a.motionRate > 0, "invalid locomotion rate");
            Require(!a.motionPositionKnown || (a.motionLevel > 0 &&
                    a.motionX >= -32768.f && a.motionX < 32768.f &&
                    a.motionY >= -32768.f && a.motionY < 32768.f),
                    "invalid locomotion position");
        } else if (io.out) {
            Require(!a.rawAnimationClock && !a.hurryableAnimation && !a.motionPositionKnown,
                    "source model state requires checkpoint version15");
        }
    }
    static void validateAnimationController(const Model::VMTS1AnimationControllerState& state,
                                             bool fullLocomotion = false) {
        Require((state.ScriptActive==0 || state.ScriptActive==1) && state.EventsRun>=0 &&
                state.ModelState>=0 && state.ModelState<=(fullLocomotion ? 12 : 3) &&
                (state.CarrySuppressed==0 || state.CarrySuppressed==1) &&
                state.CarryKind>=0 && state.CarryKind<=6 &&
                state.CarryCachedIndex>=-1 && state.CarryCachedIndex<=0,
                "invalid animation controller state");
    }
    void animationController(AvatarRecord& a) {
        auto& state=a.animationController;
        const bool classicPosePending = state.ClassicPoseEventsPending && !state.Events.empty();
        Require(!io.out || version >= 28 || !classicPosePending,
                "pending classic animation events require checkpoint version28");
        if (version < 23 && io.out) {
            const bool zero = state.MotionStepX == 0 && state.MotionStepY == 0;
            const bool pristine = a.modelMotion.Kind == Routing::TS1MotionKind::None &&
                state.ModelState == 3 && a.animations.empty();
            Require(zero && (!state.MotionStepKnown || !state.OriginalLocomotion || pristine),
                    "source analytic motion history requires checkpoint version23");
        }
        if (version < 22 && io.out) {
            const bool defaults = state.MotionCode == -1 && state.Moving == 0 &&
                state.StopLatched == 0 && state.StepLatched == 0 && state.MotionForegroundTransfer == 0 &&
                !state.MotionTransitionKnown &&
                state.MotionStartX == 0 && state.MotionStartY == 0 && state.MotionStartHeading == 0 &&
                state.MotionEndX == 0 && state.MotionEndY == 0 && state.MotionEndHeading == 0 &&
                state.MotionSavedX == 0 && state.MotionSavedY == 0 && state.MotionSavedHeading == 0;
            const bool quiescent = a.modelMotion.Kind == Routing::TS1MotionKind::None &&
                state.ModelState == 3 && a.animations.empty();
            Require(defaults && (!state.OriginalLocomotion || quiescent),
                    "source locomotion history requires checkpoint version22");
        }
        if (version < 21) {
            if (io.out) {
                // Old readers retain the legacy adapter. Only a pristine
                // quiescent source actor may project its policy bit: runtime
                // promotion at that same boundary reconstructs default state.
                const bool defaults=state.ScriptActive==0 && state.EventsRun==0 && state.ModelState==3 &&
                    state.Events.empty() && state.CarrySuppressed==0 && state.CarryKind==0 && state.CarryCachedIndex==-1;
                const bool quiescent=a.animations.empty() && !a.carry && !a.background;
                Require(defaults && (!state.OriginalLifecycle || quiescent),
                        "animation controller requires checkpoint version21");
            } else {
                // Legacy clip EventsRun counts produced callbacks, not the
                // source model's consumed events or script admission history.
                state=Model::VMTS1AnimationControllerState{};
                state.OriginalLifecycle=false;
                state.OriginalLocomotion=false;
                state.MotionStepKnown=false;
            }
            return;
        }
        io.value(state.OriginalLifecycle);io.value(state.ScriptActive);io.value(state.EventsRun);
        io.value(state.ModelState);io.vector(state.Events,65535);
        io.value(state.CarrySuppressed);io.value(state.CarryKind);io.value(state.CarryCachedIndex);
        if (version >= 22) {
            io.value(state.OriginalLocomotion);
            io.value(state.MotionCode);io.value(state.Moving);
            io.value(state.StopLatched);io.value(state.StepLatched);
            io.value(state.MotionForegroundTransfer);
            io.value(state.MotionTransitionKnown);
            io.value(state.MotionStartX);io.value(state.MotionStartY);io.value(state.MotionStartHeading);
            io.value(state.MotionEndX);io.value(state.MotionEndY);io.value(state.MotionEndHeading);
            io.value(state.MotionSavedX);io.value(state.MotionSavedY);io.value(state.MotionSavedHeading);
            Require(state.MotionCode >= -1, "invalid source foreground code");
            Require(!state.OriginalLocomotion || state.OriginalLifecycle,
                    "source locomotion requires source animation lifecycle");
        } else {
            if (io.in) {
                // Old files carry no model/channel locomotion history. Keep
                // the adapter until an explicit quiescent promotion boundary.
                state.OriginalLocomotion = false;
                state.MotionCode = -1;
                state.Moving = state.StopLatched = state.StepLatched = 0;
                state.MotionForegroundTransfer = 0;
                state.MotionTransitionKnown = false;
                state.MotionStartX = state.MotionStartY = state.MotionStartHeading = 0;
                state.MotionEndX = state.MotionEndY = state.MotionEndHeading = 0;
                state.MotionSavedX = state.MotionSavedY = state.MotionSavedHeading = 0;
            }
        }
        if (version >= 23) {
            io.value(state.MotionStepKnown);
            io.value(state.MotionStepX);io.value(state.MotionStepY);
            Require(state.MotionStepKnown || (state.MotionStepX == 0 && state.MotionStepY == 0),
                    "unknown analytic motion retains a displacement");
        } else if (io.in) {
            // No prior wire layout stored the original model's analytic
            // steering vector. Preserve its qualified adapter until a real
            // movement proposal supplies this history; never infer velocity.
            state.MotionStepKnown = false;
            state.MotionStepX = state.MotionStepY = 0;
        }
        if (version >= 28) {
            if (io.out) state.ClassicPoseEventsPending = classicPosePending;
            io.value(state.ClassicPoseEventsPending);
        } else if (io.in) state.ClassicPoseEventsPending = false;
        Require(!state.ClassicPoseEventsPending || (!state.OriginalLifecycle && !state.Events.empty()),
                "pending classic animation events have no legacy event bank");
        validateAnimationController(state, version >= 22);
    }
    void validateAnimationModelCoupling(const AvatarRecord& a) {
        const auto& motion=a.modelMotion;
        const auto& controller=a.animationController;
        if (motion.Kind==Routing::TS1MotionKind::None) return;
        if (version >= 22) {
            const bool sourceTransition = motion.ModelState == 5 || motion.ModelState == 6 ||
                motion.ModelState == 7 || motion.ModelState == 11 || motion.ModelState == 12;
            Require(!sourceTransition || controller.OriginalLocomotion,
                    "source transition has no source locomotion policy");
            if (controller.OriginalLocomotion) {
                Require(controller.OriginalLifecycle && controller.ModelState == motion.ModelState,
                        "owned source locomotion disagrees with its controller");
                const bool needsAnchors = motion.ModelState == 4 || motion.ModelState == 5 ||
                    motion.ModelState == 6 || motion.ModelState == 7 || motion.ModelState == 11;
                Require(!needsAnchors || controller.MotionTransitionKnown,
                        "source transition has no continuation anchors");
            }
        }
        if (motion.ModelState<0 || motion.ModelState>2) return;
        Require(version>=21 && controller.OriginalLifecycle && controller.ModelState==motion.ModelState,
                "owned model script state disagrees with animation controller");
        // This is source model history, not a derivation from current PD0:
        // authored posture writes need not run the model-state reset mapper.
    }
    static void publishAnimationController(VMAvatar& live, AvatarRecord& a) noexcept {
        live.TS1AnimationController=std::move(a.animationController);
    }

    void background(AvatarRecord& a) {
        if (version < 20) {
            Require(!io.out || (!a.background && a.backgroundPosture == -1),
                    "background animation requires checkpoint version20");
            if (io.in) { a.background.reset(); a.backgroundPosture = -1; }
            return;
        }
        animation(a.background);
        //590434 caches the literal signed posture before checking0/1/2.
        // A stale or unsupported posture is valid history, not corrupt data.
        io.value(a.backgroundPosture);
    }
    static void publishBackground(VMAvatar& live, AvatarRecord& a) noexcept {
        live.TS1BackgroundAnimationState = std::move(a.background);
        live.TS1BackgroundPosture = a.backgroundPosture;
    }

    void avatar(AvatarRecord& a, VMAvatar& live) {
        Require(live.Avatar && live.MotiveDecay, "avatar has no animation or motive service");
        if (io.out) {
            a.animations = live.Animations; a.carry = live.CarryAnimationState;
            a.background = live.TS1BackgroundAnimationState;
            a.backgroundPosture = live.TS1BackgroundPosture;
            a.rawAnimationClock = live.TS1RawAnimationClock;
            a.hurryableAnimation = live.TS1HurryableAnimation;
            a.motionX = live.TS1MotionX; a.motionY = live.TS1MotionY;
            a.motionPublishedX = live.TS1MotionPublishedX; a.motionPublishedY = live.TS1MotionPublishedY;
            a.motionLevel = live.TS1MotionLevel;
            a.motionPositionKnown = live.TS1MotionPositionKnown;
            a.motionRate = live.TS1MotionRate; a.motionRateTick = live.TS1MotionRateTick;
            a.modelMotion = live.TS1ModelMotion;
            a.routeTail = live.TS1RouteMotionTail;
            a.animationController = live.TS1AnimationController;
            a.person = live.PersonData;
            a.hasFootprint = bool(live.Footprint);
            if (a.hasFootprint) {
                a.minX=live.Footprint->x1; a.minY=live.Footprint->y1;
                a.maxX=live.Footprint->x2; a.maxY=live.Footprint->y2;
            }
            for (size_t i = 0; i < 16; ++i) {
                a.motives[i] = live.GetMotiveData(Model::VMMotive(i));
                a.changes[i].motive = uint32_t(i);
                a.changes[i].ticked = true;
            }
            // A one-slot legacy reader cannot execute duplicate float deltas.
            // Emit a bounded last-record projection without residual debt; ObjM
            // remains the sole precise representation selected by ODMP.
            auto project = [](double value) {
                Require(std::isfinite(value), "non-finite motive projection");
                return int16_t(std::clamp(std::round(value), -32768., 32767.));
            };
            for (const auto& change : live.TS1MotiveChanges) {
                MotivePersistence::ValidateChange(change);
                auto& legacy = a.changes[size_t(change.Motive)];
                legacy.rate = project(double(change.TickDelta) * 1800.);
                legacy.stop = project(change.StopAt);
            }
            a.decayFractions.fill(0);
            a.decayMinute = vm.Context->Clock->Minutes / 2; a.direction = live.RadianDirection();
            a.killTimeout = live.KillTimeout;
            a.velocity = live.Velocity;
            a.body=live.BodyOutfit(); a.head=live.HeadOutfit(); a.suits=live.DefaultSuits;
            a.bodyPart=live.TS1Appearance.Body; a.headPart=live.TS1Appearance.Head;
            a.accessories.assign(live.BoundAppearances.begin(), live.BoundAppearances.end());
            std::sort(a.accessories.begin(), a.accessories.end());
            if (live.WorldUI) a.renderFlags=static_cast<int16_t>(live.AvaUI()->DisplayFlags);
            a.leftHand = int(static_cast<Vitaboy::SimHandGesture>(live.Avatar->LeftHandGesture));
            a.rightHand = int(static_cast<Vitaboy::SimHandGesture>(live.Avatar->RightHandGesture));
        }
        uint32_t n = io.count(a.animations.size(), 64);
        if (io.in) a.animations.resize(n);
        for (auto& layer : a.animations) { animation(layer); Require(bool(layer), "empty animation layer"); }
        animation(a.carry);
        avatarTiming(a);
        routeTail(a);
        modelMotion(a.modelMotion, version >= 21, bool(a.routeTail));
        validateModelProfile(a.modelMotion, live);
        if (io.out) {
            const auto frames = version >= 16 ? BuildTS1RouteSavePlan(*live.Thread, vm.TS1, version >= 18, version >= 25).NativeFrames : live.Thread->Stack;
            validateModelMotion(a.modelMotion, &live, frames, live.Thread.get(), a.routeTail.get());
        }
        io.scalars(a.person); io.scalars(a.motives);
        for (auto& change : a.changes) {
            io.value(change.rate); io.value(change.stop); io.value(change.motive);
            Require(change.motive < 16, "invalid motive change");
            io.value(change.ticked); io.value(change.residual);
        }
        io.scalars(a.decayFractions); io.value(a.decayMinute); io.value(a.direction);
        io.value(a.killTimeout); io.value(a.leftHand); io.value(a.rightHand);
        io.value(a.velocity.X); io.value(a.velocity.Y); io.value(a.velocity.Z); io.value(a.renderFlags);
        outfit(a.body); outfit(a.head); outfit(a.suits.Daywear); outfit(a.suits.Swimwear); outfit(a.suits.Sleepwear);
        for (auto part : {&a.bodyPart, &a.headPart}) {
            io.string(part->Mesh); io.string(part->Binding); io.string(part->Texture);
        }
        auto cnt=io.count(a.accessories.size(),256);
        if (io.in) a.accessories.resize(cnt);
        for (auto& name:a.accessories) {
            io.string(name);
            // ChangeSuitOrAccessory retains the requested name even if this
            // optional appearance is absent; Avatar::AddAccessory(nullptr) does
            // nothing. Preserve that distinction and reject a changed asset set.
            bool available = Content::Content::Get()->AvatarAppearances->Get(name) != nullptr;
            bool savedAvailable = version >= 6 ? available : true;
            if (version >= 6) io.value(savedAvailable);
            Require(savedAvailable == available, "bound accessory availability changed: " + name);
        }
        if (version >= 10) {
            io.value(a.hasFootprint);
            if (a.hasFootprint) { io.value(a.minX); io.value(a.minY); io.value(a.maxX); io.value(a.maxY); }
        }
        background(a);
        animationController(a);
        validateAnimationModelCoupling(a);
        if (version<21) {
            auto role=[&](const std::shared_ptr<VMAnimationState>& animation,int32_t priority) {
                if (!animation) return;
                if (io.in) animation->TS1CompositionPriority=priority;
                else Require(animation->TS1CompositionPriority==priority,
                             "animation composition priority requires checkpoint version21");
            };
            for (const auto& animation:a.animations) role(animation,1);
            role(a.carry,10);role(a.background,-10);
        }
        Require(a.leftHand >= 0 && a.leftHand <= 3 && a.rightHand >= 0 && a.rightHand <= 3, "invalid hand gesture");
    }
    void extendLegacyPhysicalPrefix(Record& r, unsigned slotsNow) {
        auto& e = *r.entity;
        const size_t savedCount = r.slots.size();
        Require(io.in && vm.TS1 && version <= 21 && savedCount < slotsNow && slotsNow <= 1024,
                "incompatible legacy slot prefix");
        Require(BoundClassic, "legacy slot prefix lacks a bound classic graph");
        const auto found = BoundClassic->ObjectData.find(e.ObjectID);
        Require(found != BoundClassic->ObjectData.end() && found->second.Instance &&
                found->second.Instance->OBJT && e.Object && e.Object->OBJ &&
                found->second.Instance->OBJT->GUID == e.Object->OBJ->GUID,
                "legacy slot prefix identity changed");
        const auto& classic = *found->second.Instance;
        Require(VMTS1HierarchyPersistence::SavedExtent(classic) == size_t(slotsNow) + 1 &&
                classic.Slots.size() == slotsNow, "legacy slot prefix classic extent changed");
        size_t constructorCount = 0;
        if (e.Slots) {
            const auto physical = e.Slots->Slots.find(0);
            if (physical != e.Slots->Slots.end()) constructorCount = physical->second.size();
        }
        if (dynamic_cast<VMAvatar*>(&e)) constructorCount += 5;
        // This proves no new declared slots, not arbitrary historical SLOT
        // identity: old supplements did not store a resource signature here.
        Require(constructorCount <= savedCount, "legacy slot prefix constructor grew");
        for (size_t i = 0; i < savedCount; ++i)
            Require(classic.Slots[i].ObjectID == (r.slots[i] ? r.slots[i]->ObjectID : 0),
                    "legacy slot prefix child changed");
        for (size_t i = savedCount; i < slotsNow; ++i)
            Require(!classic.Slots[i].ObjectID && !e.GetSlot(int(i)),
                    "legacy slot prefix omits an occupant");
        // Original434578 retains an empty classic suffix that the old native
        // physical view did not expose. LinkedSlot is source0, not physical0.
        r.slots.resize(slotsNow, nullptr);
    }
    void record(Record& r) {
        reference(r.entity, "participant");
        Require(r.entity && r.entity->Thread, "participant has no thread");
        auto& e = *r.entity;
        auto av = dynamic_cast<VMAvatar*>(&e);
        bool isAvatar = av != nullptr;
        io.value(isAvatar);
        Require(isAvatar == bool(av), "participant type changed");
        if (io.out) {
            r.attributes = e.AttributeData(); r.objectData = e.ObjectData;
            r.mainParam = e.MainParam; r.mainStack = e.MainStackOBJ;
            r.sprites = e.DynamicSpriteFlags; r.sprites2 = e.DynamicSpriteFlags2;
            r.position = e.Position(); r.container = e.Container; r.slot = e.Container ? e.ContainerSlot : -1;
            for (int i = 0; i < e.TotalSlots(); ++i) r.slots.push_back(e.GetSlot(i));
            r.list.assign(e.MyList.begin(), e.MyList.end());
            if (version >= 19) captureNumericFootprint(r,e);
        }
        io.vector(r.attributes, 32768); io.vector(r.objectData, 1024); io.vector(r.list, 32768);
        Require(r.objectData.size() == e.ObjectData.size(), "incompatible object data");
        io.value(r.mainParam); io.value(r.mainStack);
        io.value(r.sprites); io.value(r.sprites2);
        io.value(r.position.x); io.value(r.position.y); io.value(r.position.Level);
        reference(r.container, "container"); io.value(r.slot);
        auto n = io.count(r.slots.size(), 1024);
        const auto slotsNow = unsigned(e.TotalSlots());
        const bool legacyAvatarPrefix = io.in && av && slotsNow == 5 && n == 1;
        const bool legacyPhysicalPrefix = io.in && vm.TS1 && version <= 21 &&
            n < slotsNow && slotsNow <= 1024 && !legacyAvatarPrefix;
        Require(n == slotsNow || legacyAvatarPrefix || legacyPhysicalPrefix, "slot count changed");
        if (io.in) r.slots.resize(n);
        for (auto& s : r.slots) reference(s, "slot");
        if (legacyPhysicalPrefix) extendLegacyPhysicalPrefix(r, slotsNow);
        if (legacyAvatarPrefix) {
            // Checkpoints written by the prior integrated avatar stored only
            // slot 0. Accept that exact old extent only when the independently
            // loaded classic graph has an empty suffix; never discard a child.
            for (unsigned slot = n; slot < slotsNow; ++slot)
                Require(!e.GetSlot(int(slot)), "legacy avatar prefix omits an occupant");
            r.slots.resize(slotsNow, nullptr);
        }
        if (e.MultitileGroup) for (auto member : e.MultitileGroup->Objects) include(member);
        if (io.in) r.preparedThread = std::make_unique<VMThread>(vm.Context, &e, 0);
        thread(io.in ? *r.preparedThread : *e.Thread);
        if (isAvatar) { r.avatar = std::make_unique<AvatarRecord>(); avatar(*r.avatar, *av); }
        else if (io.out) validateModelMotion(Routing::TS1MotionRequest{}, nullptr, e.Thread->Stack, e.Thread.get());
        numericFootprint(r);
        auto* gameObject = dynamic_cast<VMGameObject*>(&e);
        uint8_t moveAsideSlot = 0;
        if (io.out && gameObject && gameObject->TS1MoveAsideSlot) {
            moveAsideSlot = TS1MoveAsideSlotCode(*gameObject->TS1MoveAsideSlot);
            Require(version >= 25 && moveAsideSlot && (moveAsideSlot <= 16 || version >= 27),
                    "cannot save the temporary move-aside slot");
        }
        if (version >= 25) io.value(moveAsideSlot);
        if (moveAsideSlot) {
            Require(vm.TS1 && gameObject && e.Object && e.Object->OBJ &&
                    e.Object->OBJ->GUID == 0x000007c4 && moveAsideSlot <= (version >= 27 ? 17 : 16),
                    "invalid temporary move-aside slot");
            if (io.in) r.moveAsideSlot = std::make_unique<SLOTItem>(
                moveAsideSlot == 17 ? TS1SnapMoveAsideSlot()
                                    : TS1MoveAsideSlot((moveAsideSlot - 1) & 7, moveAsideSlot > 8));
        }
    }

    void validateReachContinuations(const std::map<int16_t, Record>& records) const {
        if (version < 24 || !vm.TS1) return;
        // Thread records precede avatar records. Read-side policy must come
        // from the staged saved controller, never the constructor's live one.
        for (const auto& entry : records) for (const auto& frame : entry.second.preparedThread->Stack) {
            if (frame->IsRoutingFrame() || frame->TS1LegacyReach || frame->GetCurrentInstruction().Opcode != 47)
                continue;
            const auto* actor=dynamic_cast<const VMAvatar*>(frame->Caller);
            if (!actor || actor->TS1ExternalAnimationClock) continue;
            const auto saved=records.find(actor->ObjectID);
            Require(saved != records.end() && saved->second.avatar, "Reach caller lacks a staged avatar");
            if (saved->second.avatar->animationController.OriginalLifecycle)
                Require(frame->PrimitiveState >= 0 && frame->PrimitiveState <= 3, "invalid source Reach phase");
        }
    }

    void validatePassageRequests(const std::map<int16_t, Record>& records) const {
        if (version < 26) return;
        for (const auto& entry : records) for (const auto& frame : entry.second.preparedThread->Stack) {
            if (!frame->IsRoutingFrame()) continue;
            const auto& wait = static_cast<const VMRoutingFrame&>(*frame).PassageWait;
            if (!wait || !wait->Blocker) continue;
            const auto blocker = records.find(wait->Blocker->ObjectID);
            const auto destination = records.find(wait->Destination->ObjectID);
            const bool detachedWait = !wait->Replanning &&
                version >= VMTS1InteractionCheckpoint::DetachedPassageWaitVersion;
            Require(blocker != records.end() && destination != records.end() && destination->second.moveAsideSlot &&
                    (detachedWait || wait->PendingOn(blocker->second.preparedThread.get())),
                    "directed passage request is missing its saved action or slot");
        }
    }

    std::unique_ptr<VMTS1HierarchyState> PreparedHierarchy;
    size_t HierarchyLegacyFieldsReconciled=0;
    void publish(std::map<int16_t, Record>& records, const OBJM& objm, bool validateOnly = false,
                 const OBJT* residentialTypes = nullptr) {
        const LotView::Model::LotTilePos classicUnplaced(-16, -16, 1);
        if(vm.TS1){
            PreparedHierarchy=std::make_unique<VMTS1HierarchyState>(VMTS1HierarchyPersistence::Stage(vm,objm));
            for(const auto& entry:records){
                auto found=PreparedHierarchy->Records.find(entry.first);
                Require(found!=PreparedHierarchy->Records.end(),"native participant lacks a bound source hierarchy");
                auto& r=records.at(entry.first);auto& value=found->second;
                Require(r.objectData.size()>67,"native source scalar bank truncated");
                const auto saved=objm.ObjectData.find(entry.first);
                Require(saved!=objm.ObjectData.end()&&saved->second.Instance&&saved->second.Instance->ObjectData.size()>67,"native hierarchy has no bound classic scalar bank");
                // <=21 writers computed several classic fields while retaining
                // stale native raw words. The hash-bound classic bank is the
                // explicit legacy migration authority. New captures preflight
                // all five literal fields, so no new authored write is lost.
                for(int index:{2,3,14,26,67})if(r.objectData[index]!=saved->second.Instance->ObjectData[index]){
                    Require(version <= 21, "native source hierarchy disagrees with its bound classic scalar bank");
                    r.objectData[index]=saved->second.Instance->ObjectData[index];++HierarchyLegacyFieldsReconciled;
                }
                value.Position=r.position;value.RawParent=r.objectData[26];value.RawHierarchySlot=r.objectData[14];
                value.RawContainer=r.objectData[2];value.RawPhysicalSlot=r.objectData[3];value.RawSlotCount=r.objectData[67];
            }
            vm.Context->TS1ValidateHierarchy(*PreparedHierarchy);
        }
        for (auto& p : participants) Require(records.count(p.first), "partial participant group");
        validateReachContinuations(records);
        validatePassageRequests(records);
        prepareNumericFootprints(records,objm);
        for (auto& p : records) {
            auto& r = p.second;
            const auto* motion = r.avatar ? &r.avatar->modelMotion : nullptr;
            validateModelMotion(motion ? *motion : Routing::TS1MotionRequest{},
                                dynamic_cast<VMAvatar*>(r.entity), r.preparedThread->Stack, r.preparedThread.get(),
                                r.avatar ? r.avatar->routeTail.get() : nullptr);
            if (r.avatar && r.avatar->routeTail) {
                const auto& a = *r.avatar;
                Require(a.animationController.OriginalLocomotion && r.position.Level > 0 &&
                        !r.container && a.motionPositionKnown && a.motionLevel == r.position.Level &&
                        a.routeTail->CurRoute->Position.Level == r.position.Level &&
                        a.motionPublishedX == r.position.x && a.motionPublishedY == r.position.y &&
                        std::none_of(a.animations.begin(), a.animations.end(),
                            [](const auto& layer) { return layer && layer->TS1ScriptAnimation; }),
                        "detached movement disagrees with the saved avatar");
            }
            if (r.avatar) {
                const auto saved = objm.ObjectData.find(r.entity->ObjectID);
                Require(saved != objm.ObjectData.end() && saved->second.Instance &&
                        saved->second.Instance->OBJT && r.entity->Object && r.entity->Object->OBJ &&
                        saved->second.Instance->OBJT->GUID == r.entity->Object->OBJ->GUID,
                        "avatar footprint identity changed");
            }
            if (r.container) {
                auto& slots = records.at(r.container->ObjectID).slots;
                const bool sourceSibling=PreparedHierarchy&&VMTS1HierarchyPersistence::PhysicalMember(*PreparedHierarchy,r.container->ObjectID,r.slot,r.entity->ObjectID);
                Require(r.slot >= 0 && size_t(r.slot) < slots.size() && (slots[r.slot] == r.entity || sourceSibling), "container links disagree");
            } else Require(r.slot == -1, "invalid uncontained slot");
            std::set<VMEntity*> chain;
            for (auto cur = r.entity; cur; cur = records.at(cur->ObjectID).container)
                Require(chain.insert(cur).second, "cycle in saved containment");
            for (size_t i = 0; i < r.slots.size(); ++i) if (auto child = r.slots[i]) {
                auto& saved = records.at(child->ObjectID);
                Require(saved.container == r.entity && saved.slot == int(i), "slot links disagree");
            }
            // Recreating ordinary lot objects already placed them and their footprints.
            // A shifted multi-tile or failed placement needs its own placement transaction.
            if (!r.container && !r.avatar && !(r.entity->Position() == r.position)) {
                const auto actual = r.entity->Position();
                using LotView::Model::LotTilePos;
                // ObjM loads the DVD's unplaced pose through the engine's
                // sentinel. ODHI can retain the exact live post-unplace pose.
                // Require the classic object to corroborate it before using
                // ODHI to restore the exact coordinates below.
                bool sourceUnplaced = false;
                if (vm.TS1 && actual == LotTilePos::OUT_OF_WORLD && r.position == classicUnplaced) {
                    const auto saved = objm.ObjectData.find(r.entity->ObjectID);
                    const auto* source = saved == objm.ObjectData.end() ? nullptr : saved->second.Instance.get();
                    sourceUnplaced = source && source->OBJT && source->OBJT->GUID == r.entity->Object->OBJ->GUID &&
                        source->X == -16 && source->Y == -16 && source->Level == 1 && !r.entity->Container;
                }
                auto describe = [](LotView::Model::LotTilePos p) {
                    return std::to_string(p.x) + "," + std::to_string(p.y) + "," + std::to_string(p.Level);
                };
                // ARRY places the group at the tile center. ObjM and ODHI retain
                // signed sixteenth-tile coordinates. Admit only a translation
                // inside the already placed tiles, identical for every part.
                bool translated = !sourceUnplaced && actual.Level > 0 && actual.TileID() == r.position.TileID();
                if (translated && r.entity->MultitileGroup) for (auto part : r.entity->MultitileGroup->Objects) {
                    const auto& other = records.at(part->ObjectID);
                    const auto now = part->Position();
                    translated = translated && !other.container && now.TileID() == other.position.TileID() &&
                                 int(other.position.x) - now.x == int(r.position.x) - actual.x &&
                                 int(other.position.y) - now.y == int(r.position.y) - actual.y;
                }
                Require(sourceUnplaced || translated, "object position changed for " + r.entity->ToString() + " #" +
                        std::to_string(r.entity->ObjectID) + " saved=" + describe(r.position) +
                        " loaded=" + describe(actual));
            }
            for (int i = 0; i < r.entity->TotalSlots(); ++i)
                Require(!r.entity->GetSlot(i) || records.count(r.entity->GetSlot(i)->ObjectID), "slot acquired an external occupant");
            Require(!r.entity->Container || records.count(r.entity->Container->ObjectID), "unexpected external container");
        }
        if (validateOnly) return;
        if (residentialTypes) {
            for (auto& [id, record] : records) {
                if (!record.avatar || static_cast<VMAvatar*>(record.entity)->TS1ExternalAnimationClock)
                    continue;
                const auto& classic = objm.ObjectData.at(id);
                if (record.avatar->routeTail) projectResidentialStanding(record, classic.Direction);
                else {
                    prepareResidentialPassageRestart(record, *classic.Instance, *residentialTypes);
                    prepareResidentialChairRestart(record, *classic.Instance, *residentialTypes);
                    prepareResidentialTargetLoss(record, *classic.Instance, classic.Direction, records);
                    prepareResidentialPortalRestart(record, *classic.Instance, *residentialTypes,
                                                    classic.Direction, records);
                    prepareResidentialLeafRestart(record, *classic.Instance, *residentialTypes,
                                                  classic.Direction, records);
                }
            }
        }
        std::unique_ptr<VMTS1HierarchyPersistence::PublicationScope> hierarchyPublication;
        if(PreparedHierarchy)hierarchyPublication=std::make_unique<VMTS1HierarchyPersistence::PublicationScope>(*vm.Context);
        // Candidate belongs solely to the loader until it returns success. Detach
        // before rebuilding links; PlaceInSlot(false) dispatches no position EP.
        for (auto& p : records) {
            auto e = p.second.entity;
            if (e->Container) { vm.Context->UnregisterObjectPos(e); e->Container->ClearSlot(e->ContainerSlot); }
        }
        for (auto& p : records) {
            auto& r = p.second; auto e = r.entity;
            if (!r.container && e->Position() != r.position) {
                vm.Context->UnregisterObjectPos(e);
                e->Position(r.position);
                if (vm.TS1 && !r.avatar && r.position == classicUnplaced) {
                    // The saved numeric rectangle is restored separately. An
                    // unplaced object must stay out of the room and route caches.
                    e->Footprint.reset();
                } else if (r.avatar) e->PositionChange(vm.Context, true);
                else {
                    // Same occupied tile and group geometry. Refresh spatial
                    // queries and obstacle without executing placement trees.
                    vm.Context->RegisterObjectPos(e);
                    e->VMEntity::PositionChange(vm.Context, true);
                }
            }
        }
        std::set<int16_t> placed;
        auto place = [&](auto&& self, Record& r) -> void {
            if (!placed.insert(r.entity->ObjectID).second || !r.container) return;
            self(self, records.at(r.container->ObjectID));
            vm.Context->UnregisterObjectPos(r.entity);
            if(!PreparedHierarchy){
                Require(r.container->PlaceInSlot(r.entity, r.slot, false, vm.Context), "cannot bind validated slot");
                r.entity->PositionChange(vm.Context, true);
            } else {
                // The exact source vector, published after all field commits,
                // derives shared physical caches without evicting siblings.
                r.entity->Position(r.position);
            }
        };
        for (auto& p : records) place(place, p.second);
        for (auto& p : records) {
            auto& r = p.second; auto e = r.entity;
            Require(e->Position() == r.position, "saved participant position disagrees with its container");
            if(PreparedHierarchy){
                e->PublishTS1PhysicalSlots(r.slots);
                e->Container=r.container;e->ContainerSlot=r.slot;
                if(e->UseWorld&&e->WorldUI){
                    e->WorldUI->Container=r.container&&r.container->WorldUI?r.container->WorldUI.get():nullptr;
                    e->WorldUI->ContainerSlot=r.slot;
                }
            }
            e->ObjectData = std::move(r.objectData);
            if(VMContext::EventEnvironmentObjects)vm.Context->MarkEnvironmentObject(e->ObjectID);
            e->Attributes = std::move(r.attributes); e->MyList.assign(r.list.begin(), r.list.end());
            e->MainParam = r.mainParam; e->MainStackOBJ = r.mainStack;
            e->TS1SchedulerState = r.schedulerState;
            for (int i=0; i<128; ++i) {
                const auto flags = i < 64 ? r.sprites : r.sprites2;
                e->SetDynamicSpriteFlag(i, ((flags >> (i % 64)) & 1) != 0);
            }
            if (auto go = dynamic_cast<VMGameObject*>(e)) {
                go->TS1MoveAsideSlot = std::move(r.moveAsideSlot);
                go->RefreshGraphic();
            }
            if (r.avatar) {
                auto& a = *r.avatar; auto live = static_cast<VMAvatar*>(e);
                live->PersonData = a.person;
                live->MotiveData = a.precision.current; live->OldMotiveData = a.precision.old;
                live->TS1MotiveChanges = std::move(a.precision.changes);
                // Legacy accumulators have been consumed exactly once at prepare.
                live->MotiveDecay->MotiveFractions.fill(0);
                live->MotiveDecay->LastMinute = a.decayMinute;
                live->MotiveDecay->LastTick = a.precision.lastTick;
                live->Animations = std::move(a.animations); live->CarryAnimationState = std::move(a.carry);
                live->TS1LegacyTerminalPose = std::move(a.terminalPose);
                live->TS1LegacyTerminalPosture = a.person[int(Model::VMPersonDataVariable::Posture)];
                live->TS1LegacyTerminalTick = 0;
                live->TS1RawAnimationClock = a.rawAnimationClock;
                live->TS1HurryableAnimation = a.hurryableAnimation;
                live->TS1MotionX = a.motionX; live->TS1MotionY = a.motionY;
                live->TS1MotionPublishedX = version >= 16 ? a.motionPublishedX : live->Position().x;
                live->TS1MotionPublishedY = version >= 16 ? a.motionPublishedY : live->Position().y;
                live->TS1MotionLevel = a.motionLevel;
                live->TS1MotionPositionKnown = a.motionPositionKnown;
                live->TS1MotionRate = a.motionRate; live->TS1MotionRateTick = a.motionRateTick;
                live->TS1ModelMotion = std::move(a.modelMotion);
                live->RadianDirection(a.direction); live->Velocity=a.velocity; live->KillTimeout = a.killTimeout;
                const auto saved = objm.ObjectData.find(e->ObjectID);
                const auto& bounds = saved->second.Instance->Footprint;
                if (version >= 10) {
                    if (a.hasFootprint) live->RestoreTS1Footprint(a.minX, a.minY, a.maxX, a.maxY);
                    else {
                        // The old native registration flag did not erase the
                        // independent numeric rectangle in its classic graph.
                        live->RestoreTS1Footprint(bounds.MinX,bounds.MinY,bounds.MaxX,bounds.MaxY);
                        live->Footprint.reset();
                    }
                } else live->RestoreTS1Footprint(bounds.MinX, bounds.MinY, bounds.MaxX, bounds.MaxY);
                live->TS1Appearance.Body=std::move(a.bodyPart); live->TS1Appearance.Head=std::move(a.headPart);
                live->DefaultSuits=a.suits; live->BodyOutfit(a.body); live->HeadOutfit(a.head);
                for (const auto& old:live->BoundAppearances)
                    live->Avatar->RemoveAccessory(Content::Content::Get()->AvatarAppearances->Get(old));
                live->BoundAppearances.clear();
                for (const auto& name:a.accessories) {
                    live->Avatar->AddAccessory(Content::Content::Get()->AvatarAppearances->Get(name));
                    live->BoundAppearances.insert(name);
                }
                live->SetPersonData(Model::VMPersonDataVariable::CensorshipFlags,
                                    a.person[int(Model::VMPersonDataVariable::CensorshipFlags)]);
                live->SetPersonData(Model::VMPersonDataVariable::RenderDisplayFlags, a.renderFlags);
                live->Avatar->LeftHandGesture = static_cast<Vitaboy::SimHandGesture>(a.leftHand);
                live->Avatar->RightHandGesture = static_cast<Vitaboy::SimHandGesture>(a.rightHand);
            }
            e->Thread = std::move(r.preparedThread);
            if (r.avatar) {
                auto& live = *static_cast<VMAvatar*>(e);
                live.TS1RouteMotionTail = std::move(r.avatar->routeTail);
                if (live.TS1RouteMotionTail) {
                    live.TS1RouteMotionTail->Caller = &live;
                    live.TS1RouteMotionTail->Thread = e->Thread.get();
                    if (live.TS1MotionPositionKnown) {
                        auto visual = live.VisualPosition();
                        visual.X = live.TS1MotionX / 16.0f;
                        visual.Y = live.TS1MotionY / 16.0f;
                        live.VisualPosition(visual);
                    }
                }
            }
            // Old native records kept internal room0 in ObjectData. Publication
            // installs that bank after positioning, so normalize the script
            // sentinel here without replaying placement, Init or Reset.
            if (vm.TS1 && e->Position() == LotView::Model::LotTilePos::OUT_OF_WORLD) {
                e->SetRoom(0);
            }
        }
        // Containment placement and authored restore setters above may rebuild
        // the numeric rectangle of a later/earlier participant. Publish the
        // staged source values only after ALL those commits, independently of
        // each object's separate native occupancy Footprint.
        for (auto& entry : records) {
            auto& r=entry.second;
            if (r.avatar) {
                auto* live=static_cast<VMAvatar*>(r.entity);
                publishBackground(*live,*r.avatar);
                publishAnimationController(*live,*r.avatar);
                if (residentialTypes) {
                    const auto& classic = objm.ObjectData.at(entry.first);
                    if (classic.Instance) RestoreResidentialPoseEvents(*live, classic.Instance->PersonData);
                    RecoverRepeatedHeldObjectCue(*live);
                }
            }
            r.entity->TS1NumericFootprintKnown=r.numericFootprintKnown;
            r.entity->TS1NumericFootprint=r.numericFootprint;
        }
    }
private:
    VM& vm;
    Archive& io;
    uint32_t version;
    uint32_t roomSignature = 0;
    bool hasRoomSignature = false;
};

namespace {
void ClockState(Archive& io, VMClock& c, uint64_t& seed) {
    io.value(c.Ticks); io.value(c.MinuteFractions); io.value(c.TicksPerMinute);
    io.value(c.Hours); io.value(c.Minutes); io.value(c.DayOfMonth); io.value(c.Month); io.value(c.Year);
    io.value(c.FirePercent); io.value(seed);
    if (c.Ticks < 0 || c.TicksPerMinute <= 0 || c.MinuteFractions < 0 || c.MinuteFractions >= c.TicksPerMinute ||
        c.Minutes < 0 || c.Minutes >= 60 || c.Hours < 0 || c.Hours >= 24) {
        Require(false,"invalid clock (hours=" + std::to_string(c.Hours) + ", minutes=" + std::to_string(c.Minutes) +
            ", fraction=" + std::to_string(c.MinuteFractions) + ", ticks_per_minute=" + std::to_string(c.TicksPerMinute) +
            ", ticks=" + std::to_string(c.Ticks) + ")");
    }
}
void DepartureState(Archive& io, TS1Departure& departure) {
    io.value(departure.source); io.value(departure.destination); io.value(departure.family);
    io.value(departure.caller); io.value(departure.callerGUID);
    io.value(departure.target); io.value(departure.targetGUID);
    io.value(departure.ownerGUID); io.value(departure.actionUID); io.value(departure.tree);
    io.value(departure.requestPC); io.value(departure.nextPC); io.vector(departure.party, 8);
}

void VerifyDeparture(VM& vm, const TS1Departure& departure, VMThread* thread,
                     const std::vector<int16_t>& savedGlobals) {
    Require(departure.source == vm.GetGlobalValue(VMTS1Neighbourhood::GLOBAL_CURRENT_HOUSE) &&
            (departure.destination > 0 || departure.destination == -1), "departure lot mismatch");
    auto caller = dynamic_cast<VMAvatar*>(vm.GetObjectById(departure.caller));
    auto target = vm.GetObjectById(departure.target);
    auto provider = VMTS1Neighbourhood::Provider();
    auto family = provider ? provider->GetFamily(departure.family) : nullptr;
    Require(caller && !caller->Dead && caller->Object->GUID == departure.callerGUID &&
            target && !target->Dead && target->Object->GUID == departure.targetGUID && family &&
            !departure.party.empty() && departure.party.front() == departure.callerGUID,
            "departure household, caller or target changed");
    if (departure.destination == departure.source) {
        Require(vm.TS1 && family->HouseNumber != departure.source && savedGlobals.size() > 34 &&
                departure.ownerGUID == departure.targetGUID &&
                VMTS1Travel::IsMagicPortalRevisit(departure.source, savedGlobals[34],
                    departure.targetGUID, departure.tree), "departure lot mismatch");
    }
    std::set<uint32_t> party;
    for (auto guid : departure.party) {
        Require(party.insert(guid).second &&
                std::find(family->FamilyGUIDs.begin(), family->FamilyGUIDs.end(), guid) != family->FamilyGUIDs.end(),
                "invalid departure party");
        int present = 0;
        for (auto entity : vm.Entities) if (dynamic_cast<VMAvatar*>(entity) && !entity->Dead &&
                                            entity->Object->GUID == guid) ++present;
        Require(present == 1, "departure party is absent or ambiguous");
    }
    auto action = thread ? thread->ActiveAction() : nullptr;
    Require(action && action->UID == departure.actionUID && action->Callee == target && !thread->Stack.empty(),
            "dispatched action changed");
    const auto& frame = thread->Stack.back();
    Require(frame && frame->Caller == caller && frame->ActionTree && frame->CodeOwner &&
            frame->CodeOwner->GUID == departure.ownerGUID && frame->Routine && frame->Routine->Chunk &&
            frame->Routine->ID == departure.tree && frame->InstructionPointer == departure.nextPC &&
            departure.requestPC < frame->Routine->Chunk->Instructions.size(), "dispatch frame changed");
    const auto& instruction = frame->Routine->Chunk->Instructions[departure.requestPC];
    Require(instruction.Opcode == 1 && instruction.Operand[0] == 17 && instruction.TruePointer == departure.nextPC &&
            departure.nextPC != departure.requestPC && departure.nextPC < 253, "dispatch true edge changed");
}


}

uint32_t VMTS1InteractionCheckpoint::SaveVersion(const VM& vm) {
    uint32_t version = 24;
    for (const auto* entity : vm.Entities) {
        if (!entity || entity->Dead || entity->GhostImage) continue;
        if (const auto* avatar = dynamic_cast<const VMAvatar*>(entity)) {
            if (vm.TS1 && avatar->Avatar) {
                const auto& look = avatar->Avatar->TS1HeadSeek;
                if (look.Yaw != 0.f || look.HeadDirection != 0.f || look.TargetDirection != 0.f ||
                    look.Target.X != 0.f || look.Target.Y != 0.f || look.Target.Z != 0.f)
                    version = std::max<uint32_t>(version, HeadLookProjectionVersion);
            }
            const auto hasRootModes = [](const auto& clip) {
                return clip && clip->HasTS1RootCompositionModes();
            };
            if (hasRootModes(avatar->CarryAnimationState) || hasRootModes(avatar->TS1BackgroundAnimationState) ||
                std::any_of(avatar->Animations.begin(), avatar->Animations.end(), hasRootModes))
                version = std::max<uint32_t>(version, 31u);
            else if (avatar->TS1RouteMotionTail) version = std::max<uint32_t>(version, 30u);
            else if (avatar->TS1AnimationController.ClassicPoseEventsPending &&
                     !avatar->TS1AnimationController.Events.empty()) version = std::max<uint32_t>(version, 28u);
        }
        const auto* object = dynamic_cast<const VMGameObject*>(entity);
        if (object && object->TS1MoveAsideSlot)
            version = std::max<uint32_t>(version, TS1MoveAsideSlotCode(*object->TS1MoveAsideSlot) == 17 ? 27u : 25u);
        if (entity->Thread) for (const auto& frame : entity->Thread->Stack) {
            if (!frame || !frame->IsRoutingFrame()) continue;
            const auto* route = static_cast<const VMRoutingFrame*>(frame.get());
            if (route->IsTS1PassageReplanning()) version = std::max<uint32_t>(version, 29u);
            else if (route->HasTS1DetachedPassageWait()) version = std::max<uint32_t>(version, DetachedPassageWaitVersion);
            else if (route->HasTS1PassageWait()) version = std::max<uint32_t>(version, 26u);
            if (route->TS1MoveAsideWaiting) version = std::max<uint32_t>(version, 25u);
            if (route->TS1LiveReplanPending()) version = std::max<uint32_t>(version, LiveRouteRefreshVersion);
        }
    }
    return version;
}

void VMTS1InteractionCheckpoint::Capture(VM& vm, IffRawFile& destination, bool departing,
                                       bool schedulerWordsBound, uint32_t outputVersion) {
    Capture(vm, destination, departing, schedulerWordsBound, outputVersion, std::nullopt);
}

void VMTS1InteractionCheckpoint::Capture(VM& vm, IffRawFile& destination, bool departing,
                                       bool schedulerWordsBound, uint32_t outputVersion,
                                       std::optional<int16_t> savedDestinationFeatures) {
    Require(vm.CanCaptureTS1RemovalState(), "object-removal dispatch is incomplete");
    const auto pendingRemovals = vm.GetTS1PendingRemovalIDs();
    Require(outputVersion >= 17 || pendingRemovals.empty(),
            "pending object removals require checkpoint version17");
    // Publish no portion of a failed capture, including synchronized SIMI.
    IffRawFile house=destination;
    FSO::SimAntics::Utils::SyncTS1Budget(vm, house);
    if (outputVersion >= 14 && !vm.TS1Budget.Initialized)
        FSO::SimAntics::Utils::SyncTS1RandomState(vm, house);
    if (schedulerWordsBound || (vm.TS1 && outputVersion>=21)) {
        auto rawObjects = house.Find("ObjM", 1);
        auto rawTypes = house.Find("objt", 0);
        Require(rawObjects && rawTypes, "scheduler binding lacks classic graph");
        OBJT types; st::Reader typeInput(rawTypes->Data); types.Read(nullptr, typeInput);
        // Match the typed lot loader for imported families. Keep the original
        // type table and its mapping intact in the saved house.
        if (const auto* rawGuids = house.Find("Gtab", 1)) {
            GTAB guids;
            st::Reader guidInput(rawGuids->Data);
            guids.Read(nullptr, guidInput);
            for (auto& type : types.Entries) type.GUID = guids.Resolve(type.GUID);
        }
        OBJM objects; st::Reader objectInput(rawObjects->Data); objects.Read(nullptr, objectInput);
        std::map<uint32_t, OBJD*> definitions;
        size_t count = 0;
        for (auto e : vm.Entities) if (e && !e->Dead && !e->GhostImage && e->Object && e->Object->OBJ) {
            definitions.emplace(e->Object->OBJ->GUID, e->Object->OBJ); ++count;
        }
        Require(objects.Prepare([&](uint16_t id) {
            OBJMResource resource;
            for (auto& type : types.Entries) if (type.TypeID == id) {
                resource.OBJT = &type;
                auto definition = definitions.find(type.GUID);
                if (definition != definitions.end()) resource.OBJD = definition->second;
                break;
            }
            return resource;
        }), "scheduler binding cannot decode classic graph");
        Require(objects.ObjectData.size() == count, "scheduler binding instance count changed");
        if(vm.TS1&&outputVersion>=21)VMTS1HierarchyPersistence::VerifyBoundClassic(vm,objects,&house);
        for (auto e : vm.Entities) if (e && !e->Dead && !e->GhostImage && e->Object && e->Object->OBJ) {
            const auto saved = objects.ObjectData.find(e->ObjectID);
            Require(saved != objects.ObjectData.end() && saved->second.Instance &&
                    saved->second.Instance->OBJT && saved->second.Instance->OBJT->GUID == e->Object->OBJ->GUID,
                    "scheduler binding instance identity changed");
            if (schedulerWordsBound) {
                const auto& instance = *saved->second.Instance;
                const auto captured = TS1SavedSchedulerState(instance, objects.Version, 9);
                if (captured != e->TS1SchedulerState)
                    throw std::runtime_error("Interaction checkpoint: scheduler binding manager word changed for instance " +
                        std::to_string(e->ObjectID) + " GUID " + std::to_string(instance.OBJT->GUID) +
                        " (live " + std::to_string(e->TS1SchedulerState) + ", saved " + std::to_string(captured) +
                        ", tail " + std::to_string(instance.HasSchedulerStateTail) + ")");
            }
            if (schedulerWordsBound && dynamic_cast<VMAvatar*>(e) && !e->Container && e->Footprint &&
                e->Position() != LotView::Model::LotTilePos::OUT_OF_WORLD) {
                const auto& b = saved->second.Instance->Footprint;
                Require(e->Footprint->x1==b.MinX && e->Footprint->y1==b.MinY &&
                        e->Footprint->x2==b.MaxX && e->Footprint->y2==b.MaxY,
                        "classic avatar footprint differs from live cache");
            }
        }
    }
    bool financeBound = vm.TS1 && vm.TS1Budget.Initialized;
    Require((outputVersion>=12 && outputVersion<=CurrentVersion) || (outputVersion==10 && !financeBound) || (outputVersion==11 && financeBound),
            "unsupported capture compatibility version");
    const uint32_t captureVersion = outputVersion;
    st::Writer body(st::Endian::Little);
    Archive fields(body);
    Require(VM::IsTS1TextInputValid(vm.TS1TextInput), "invalid TS1 text input");
    InteractionCheckpointCodec codec(vm, fields, captureVersion);
    // Every persisted instance owns its Main routine, even when no avatar or
    // global controller currently references it. Restarting that routine can
    // replay one-time lifecycle effects (for example, naming a resident baby).
    // Match the classic saver identity domain and retain all live threads;
    // reference closure below still validates slots, groups and action targets.
    for (auto e : vm.Entities) {
        if (!e || e->Dead || e->GhostImage || !e->Object || !e->Object->OBJ) continue;
        Require(bool(e->Thread), "persistent instance has no execution thread " + std::to_string(e->ObjectID));
        codec.include(e);
    }
    house.Remove("ODSE", 1);
    house.Remove("ODPO", 1);
    if (codec.participants.empty()) { house.Remove("ODHI", 1); house.Remove("ODMP", 1); destination=std::move(house); return; }
    if (departing) {
        auto caller = vm.GetObjectById(vm.Departure.caller);
        VerifyDeparture(vm, vm.Departure, caller ? caller->Thread.get() : nullptr, vm.GlobalState);
    }
    Require(!house.Find("FSOV", 1), "house already has an independent FSOV snapshot");
    auto objm = house.Find("ObjM", 1);
    Require(objm, "missing ObjM");
    std::set<int16_t> done;
    while (done.size() < codec.participants.size()) {
        for (auto& p : codec.participants) {
            if (!done.insert(p.first).second) continue;
            Record record; record.entity = p.second;
            try { codec.record(record); }
            catch (const std::exception& e) { throw std::runtime_error("Object " + std::to_string(p.first) + ": " + e.what()); }
            Require(body.size() < ODHI::MaxBytes, "snapshot exceeds limit");
        }
    }
    st::Writer data(st::Endian::Little);
    // v9 makes the signature-bound ObjM manager tail authoritative. No extra
    // copy is appended to each execution record; v8 and older tails were stale.
    data.WriteUInt32(captureVersion);
    data.WriteUInt32(Files::Hash::CalculateHash(objm->Data));
    Archive header(data);
    header.value(departing);
    if (departing) DepartureState(header, vm.Departure);
    header.value(schedulerWordsBound);
    if (captureVersion>=12) header.value(financeBound);
    if (financeBound) {
        auto simi=house.Find("SIMI",1);
        Require(simi && simi->Data.size() <= UINT32_MAX, "missing or oversized synchronized SIMI");
        uint32_t length=uint32_t(simi->Data.size()), hash=Files::Hash::CalculateHash(simi->Data);
        header.value(length);header.value(hash);
    }
    auto clock = *vm.Context->Clock;
    auto seed = vm.Context->RandomSeed;
    ClockState(header, clock, seed);
    // Earlier snapshots had a single stream. Version14 preserves the separate
    // owner dispatch state without changing any per-object execution record.
    if (captureVersion >= 14) {
        auto simulationSeed = vm.Context->TS1SimulationRandomSeed;
        header.value(simulationSeed);
    }
    // Older readers expect this summary bit. The ordered owner IDs belong to ObjM.
    bool buildBuy = vm.TS1CanBuildBuy();
    header.value(vm.Ready); header.value(vm.AlternateTick); header.value(buildBuy);
    if (savedDestinationFeatures) {
        auto savedGlobals = vm.GlobalState;
        savedGlobals.at(37) = *savedDestinationFeatures;
        header.vector(savedGlobals, 4096);
    } else {
        header.vector(vm.GlobalState, 4096);
    }
    header.string(vm.TS1TextInput, VM::TS1TextInputMaxBytes);
    data.WriteUInt32(done.size());
    data.WriteBytes(body.ToArray());
    if (captureVersion >= 17) {
        // Native continuation extension: the DVD preserves pending identities
        // across a paused save/reopen, but its disk queue encoding is unproven.
        // Keep the classic graph intact and bind this ordered native FIFO to it.
        header.count(pendingRemovals.size(), 32767);
        InteractionCheckpointCodec pendingCodec(vm, header, captureVersion);
        for (const auto id : pendingRemovals) {
            Require(done.count(id), "pending removal is absent from the saved graph");
            auto entity = vm.GetObjectById(id);
            pendingCodec.reference(entity, "pending removal");
        }
    }
    if (captureVersion >= 19) {
        vm.ValidateTS1ObjectManagerOrder();
        bool known = vm.TS1ObjectManagerOrderKnown;
        std::vector<VMEntity*> order;
        if (known) for (auto entity : vm.TS1ObjectManagerOrder)
            if (entity && !entity->Dead && !entity->GhostImage && entity->Object && entity->Object->OBJ)
                order.push_back(entity);
        InteractionCheckpointCodec managerCodec(vm, header, captureVersion);
        managerCodec.objectManagerOrder(known, order, done);
        std::vector<int32_t> counts;
        for (const auto& room : vm.Context->EnvironmentRooms) counts.push_back(room.SpatialObjects);
        RouteRoomCounts(header,*vm.Context,counts);
        auto spatial=VMTS1SpatialCheckpoint::Capture(vm);
        VMTS1SpatialCheckpoint::Fields(header,vm,spatial,[&](VMEntity*& entity,const char* use) {
            if (entity) Require(entity->Object && entity->Object->OBJ,
                                "spatial cache lacks an object definition");
            managerCodec.reference(entity,use);
            Require(!entity || done.count(entity->ObjectID),"spatial cache identity outside saved graph");
        });
    }
    Require(data.size() <= ODHI::MaxBytes, "snapshot exceeds limit");
    const auto objmHash = Files::Hash::CalculateHash(objm->Data);
    const auto native = data.ToArray();
    if (vm.TS1 && !vm.Context->SetToNextCache->TS1Persons.empty()) {
        st::Writer persons(st::Endian::Little);
        persons.WriteUInt32(1);
        persons.WriteUInt32(objmHash);
        for (const auto* entity : vm.Context->SetToNextCache->TS1Persons)
            if (done.count(entity->ObjectID)) persons.WriteInt16(entity->ObjectID);
        house.Set("ODPO", 1, persons.ToArray(), "OpenDollhouse person registration order");
    }
    if (vm.TS1 && vm.TS1ObjectTableExtent > *done.rbegin()) {
        // Persist otherwise unobservable trailing holes. Keep this separate
        // from ODHI so earlier ports can still open the same execution data.
        st::Writer extent(st::Endian::Little);
        extent.WriteUInt32(1);
        extent.WriteUInt32(objmHash);
        extent.WriteInt16(vm.TS1ObjectTableExtent);
        house.Set("ODSE", 1, extent.ToArray(), "OpenDollhouse dispatch table extent");
    }
    st::Writer marker(st::Endian::Little); Archive metadata(marker);
    uint32_t schema = 2, classicHash = objmHash, nativeHash = Files::Hash::CalculateHash(native);
    uint32_t nativeBytes = uint32_t(native.size());
    metadata.value(schema); metadata.value(classicHash); metadata.value(nativeHash); metadata.value(nativeBytes);
    uint32_t avatars = 0;
    for (const auto& participant : codec.participants) if (dynamic_cast<VMAvatar*>(participant.second)) ++avatars;
    metadata.value(avatars);
    for (const auto& participant : codec.participants) if (auto avatar = dynamic_cast<VMAvatar*>(participant.second)) {
        int16_t id = participant.first;
        uint32_t guid = avatar->Object->OBJ->GUID;
        int16_t neighbour = avatar->GetPersonData(Model::VMPersonDataVariable::NeighborId);
        int64_t phase = InteractionCheckpointCodec::motivePhase(*avatar);
        Require(phase >= 0 && phase <= clock.Ticks, "invalid saved motive phase");
        metadata.value(id); metadata.value(guid); metadata.value(neighbour); metadata.value(phase);
    }
    Require(marker.size() <= ODMP::MaxBytes, "motive marker exceeds limit");
    house.Set("ODHI", 1, native, "OpenDollhouse interactions");
    house.Set("ODMP", 1, marker.ToArray(), "OpenDollhouse motive precision");
    destination=std::move(house);
}

bool VMTS1InteractionCheckpoint::ClearSavedTutorial(IffRawFile& house) {
    constexpr size_t tutorial = 26;
    constexpr size_t classicGlobal = 12 + tutorial * 2;
    auto uniqueChunk = [&](const char* type) -> IffRawFile::Chunk* {
        IffRawFile::Chunk* match = nullptr;
        for (auto& chunk : house.Chunks) if (chunk.Type == type) {
            Require(!match && chunk.ID == 1, std::string("ambiguous ") + type);
            match = &chunk;
        }
        return match;
    };
    auto* simi = uniqueChunk("SIMI");
    Require(simi && simi->Data.size() >= classicGlobal + 2, "missing tutorial SIMI field");
    st::Reader classic(simi->Data);
    classic.seek(4);
    const auto simiVersion = classic.u32();
    Require(simiVersion >= 0x12 && classic.cstr(4) == "IMIS" &&
        simi->Data.size() >= 12 + SIMI::SerializedGlobalCount(simiVersion) * 2,
        "unsupported tutorial SIMI layout");
    classic.seek(classicGlobal);
    const auto savedFlag = classic.s16();
    if (!savedFlag) return false;

    if (auto* native = uniqueChunk("ODHI")) {
        st::Reader input(native->Data);
        const auto version = input.u32();
        Require(version >= 2 && version <= CurrentVersion, "unsupported ODHI version");
        const auto objmHash = input.u32();
        auto* objm = uniqueChunk("ObjM");
        Require(objm && Files::Hash::CalculateHash(objm->Data) == objmHash, "ObjM changed since capture");
        Archive fields(input);
        bool departing = false;
        if (version >= 3) fields.value(departing);
        if (departing) {
            TS1Departure departure;
            DepartureState(fields, departure);
        }
        if (version >= 10) input.skip(1); // scheduler binding
        bool financeBound = version >= 11;
        if (version >= 12) fields.value(financeBound);
        size_t financeHashOffset = 0;
        if (financeBound) {
            const auto length = input.u32();
            financeHashOffset = input.pos();
            Require(length == simi->Data.size() && input.u32() == Files::Hash::CalculateHash(simi->Data),
                "SIMI changed since financial capture");
        }
        VMClock clock;
        uint64_t seed = 0;
        ClockState(fields, clock, seed);
        if (version >= 14) input.skip(sizeof(uint64_t)); // simulation RNG
        input.skip(3); // ready, alternate tick and build/buy state
        const auto count = fields.count(0, 4096);
        Require(count > tutorial && size_t(count) * 2 <= input.size() - input.pos(), "invalid saved global bank");
        const auto nativeGlobal = input.pos() + tutorial * 2;
        input.seek(nativeGlobal);
        Require(input.s16() == savedFlag, "native and classic tutorial fields differ");

        auto* marker = uniqueChunk("ODMP");
        const bool boundMarker = marker && MotivePersistence::ReadMarker(marker->Data, objmHash,
            Files::Hash::CalculateHash(native->Data), native->Data.size(), clock.Ticks).matching;
        auto putHash = [](std::vector<uint8_t>& data, size_t offset, uint32_t hash) {
            for (size_t i = 0; i < 4; ++i) data[offset + i] = uint8_t(hash >> (8 * i));
        };
        simi->Data[classicGlobal] = simi->Data[classicGlobal + 1] = 0;
        native->Data[nativeGlobal] = native->Data[nativeGlobal + 1] = 0;
        if (financeBound) putHash(native->Data, financeHashOffset, Files::Hash::CalculateHash(simi->Data));
        if (boundMarker) putHash(marker->Data, 8, Files::Hash::CalculateHash(native->Data));
    } else {
        simi->Data[classicGlobal] = simi->Data[classicGlobal + 1] = 0;
    }
    return true;
}

bool VMTS1InteractionCheckpoint::ReferencesSavedCharacter(IffFile& house, const std::vector<uint32_t>& guids) {
    const auto snapshots = house.List<ODHI>();
    if (snapshots.empty()) return false;
    Require(snapshots.size() == 1 && snapshots.front()->ChunkID == 1, "ambiguous ODHI");
    st::Reader input(snapshots.front()->Data);
    const auto version = input.u32();
    Require(version >= 2 && version <= CurrentVersion, "unsupported ODHI version");
    const auto instances = house.List<OBJM>();
    const auto tables = house.List<OBJT>();
    Require(instances.size() == 1 && instances.front()->ChunkID == 1 &&
            tables.size() == 1 && tables.front()->ChunkID == 0, "ambiguous saved lot object tables");
    const auto* objm = instances.front();
    Require(input.u32() == objm->SourceSignature && objm->DecodeError.empty(),
            "cannot verify the saved lot object table");

    std::map<uint16_t,uint32_t> definitions;
    // The typed OBJT reader has already applied the lot's GUID mapping.
    for (const auto& type : tables.front()->Entries) {
        if (type.TypeID != 0)
            Require(definitions.emplace(type.TypeID, type.GUID).second,
                    "duplicate saved lot object type");
    }
    bool found = false;
    for (const auto& instance : objm->IDToOBJTMap) {
        const auto type = definitions.find(instance.second);
        Require(instance.first <= INT16_MAX && type != definitions.end(), "unknown saved lot object identity");
        found |= std::find(guids.begin(), guids.end(), type->second) != guids.end();
    }
    if (found) return true;

    // A thread can keep a code owner even after its last instance disappears.
    // Every native version stores these GUIDs as literal little-endian words.
    // A match in the execution payload is reason to keep the definition, even
    // when this lightweight check cannot identify which record owns the word.
    const auto& data = snapshots.front()->Data;
    for (const auto guid : guids) {
        const uint8_t word[] = {uint8_t(guid), uint8_t(guid >> 8), uint8_t(guid >> 16), uint8_t(guid >> 24)};
        if (std::search(data.begin() + input.pos(), data.end(), std::begin(word), std::end(word)) != data.end())
            return true;
    }
    return false;
}

void VMTS1InteractionCheckpoint::RetireNativeVisitors(VM& vm, const std::vector<uint32_t>& guids) {
    Require(vm.TS1 && vm.CanCaptureTS1RemovalState(), "visitor removal needs a restored TS1 lot");
    auto* neighbourhood = VMTS1Neighbourhood::Provider();
    Require(neighbourhood != nullptr, "visitor removal needs a neighbourhood");
    const auto entities = vm.Entities;
    std::map<int16_t, VMEntity*> visitors;
    for (auto* entity : entities) {
        const auto guid = entity->Object->OBJ->GUID;
        if (std::find(guids.begin(), guids.end(), guid) == guids.end()) continue;
        auto* visitor = dynamic_cast<VMAvatar*>(entity);
        const auto id = visitor ? visitor->GetPersonData(Model::VMPersonDataVariable::NeighborId) : 0;
        const auto* registered = neighbourhood->GetNeighborByID(id);
        Require(visitor && !visitor->Dead && !visitor->GhostImage && visitor->Thread &&
                registered && registered->GUID == guid &&
                visitor->GetPersonData(Model::VMPersonDataVariable::PersonType) == 1 &&
                visitor->MultitileGroup && visitor->MultitileGroup->Objects.size() == 1,
                "saved character is not a registered visitor");
        const auto placement = vm.Context->TS1ResolvePhysicalPlacement(visitor, false);
        Require(!visitor->Container && !placement.ParentID,
                "saved visitor is using a physical support");
        const auto extent = vm.Context->TS1SourceVectorExtent(visitor);
        for (size_t slot = 1; slot < extent; ++slot)
            Require(!vm.Context->TS1SourceSlot(visitor, int(slot)), "saved visitor holds an object");
        visitors.emplace(visitor->ObjectID, visitor);
    }
    Require(!visitors.empty(), "saved character reference has no visitor instance");
    Require(!visitors.count(vm.GetGlobalValue(VMTS1Neighbourhood::GLOBAL_SELECTED_PERSON)),
            "saved visitor is selected");
    const auto retiring = [&](const VMEntity* entity) {
        return entity && visitors.count(entity->ObjectID) != 0;
    };

    std::vector<std::pair<VMEntity*, bool>> greetingObjects;
    for (auto* entity : entities) {
        if (entity->Object->OBJ->GUID != socialProxyGuid ||
            entity->AttributeData().size() <= socialCancelInitiator ||
            (!visitors.count(entity->GetAttribute(socialRecipient)) &&
             !visitors.count(entity->GetAttribute(socialInitiator))))
            continue;
        const bool active = std::any_of(entities.begin(), entities.end(), [entity](const auto* actor) {
            const auto action = actor->Thread ? actor->Thread->ActiveAction() : nullptr;
            return action && action->Callee == entity;
        });
        greetingObjects.emplace_back(entity, active);
    }

    // Keep the existing removal queue in order. This operation runs no
    // lot tick and cannot dispatch any of the previously captured requests.
    auto pending = vm.GetTS1PendingRemovalIDs();
    pending.erase(std::remove_if(pending.begin(), pending.end(), [&](int16_t id) {
        return visitors.count(id) != 0;
    }), pending.end());
    for (auto* entity : entities) {
        if (!entity->Thread || visitors.count(entity->ObjectID)) continue;
        const auto scheduler = entity->TS1SchedulerState;
        for (const auto& [visitorID, visitor] : visitors) {
            entity->Thread->TS1ObjectUseTargetRemoved(visitor);
            entity->MeToObject.erase(visitorID);
        }
        for (const auto& greeting : greetingObjects)
            entity->Thread->TS1ObjectUseTargetRemoved(greeting.first);
        entity->TS1SchedulerState = scheduler;
        // A raw scalar can be a neighbour ID, so only reject actual object
        // references here. In particular a stale StackObject must not silently
        // bind to a different object when its old instance ID is reused.
        Require(!visitors.count(entity->MainStackOBJ),
                "saved Main still targets a retired visitor");
        for (const auto& frame : entity->Thread->Stack) {
            Require(!retiring(frame->Caller) && !retiring(frame->Callee) && !retiring(frame->StackObject),
                    "an independent action still targets a retired visitor");
        }
        if (auto* avatar = dynamic_cast<VMAvatar*>(entity)) {
            const auto key = Model::VMPersonDataVariable::HeadSeekObject;
            if (visitors.count(avatar->GetPersonData(key))) avatar->SetPersonData(key, 0);
        }
    }
    {
        SimAntics::Utils::VMLotDemolitionScope silent(&vm);
        for (const auto& [id, visitor] : visitors) {
            visitor->UnplaceTS1(vm.Context, false);
            visitor->Delete(false, vm.Context);
            Require(!vm.GetObjectById(id), "guest was not retired");
        }
    }
    auto prepared = vm.PrepareTS1PendingRemovalRestore(pending);
    vm.CommitTS1PendingRemovalRestore(prepared);
    for (const auto& [proxy, active] : greetingObjects) {
        RestoreGreetingProxy(proxy, vm.Context, active);
        // Native retirement removes the actor immediately, unlike the
        // classic loader's temporary off-lot person. Do not leave a live
        // helper pointing into instance IDs that this lot may reuse.
        if (!active) {
            for (const auto participant : {socialRecipient, socialInitiator}) {
                if (visitors.count(proxy->GetAttribute(participant)))
                    proxy->SetAttribute(participant, 0);
            }
        }
    }
}

bool VMTS1InteractionCheckpoint::PreflightLegacyBudget(IffFile& house) {
    auto native=house.List<ODHI>();
    if(native.empty()) return false;
    Require(native.size()==1 && native.front()->ChunkID==1, "ambiguous ODHI");
    st::Reader input(native.front()->Data);const auto version=input.u32();
    if(version<2 || version>10) return false;
    auto classics=house.List<OBJM>();
    Require(classics.size()==1 && classics.front()->ChunkID==1, "ambiguous ObjM");
    const auto objmHash=input.u32();
    Require(objmHash==classics.front()->SourceSignature, "ObjM changed since capture");
    Archive fields(input);bool departing=false;
    if(version>=3) fields.value(departing);
    TS1Departure departure;if(departing)DepartureState(fields,departure);
    bool scheduler=false;if(version>=10)fields.value(scheduler);
    VMClock clock;uint64_t seed=0;ClockState(fields,clock,seed);
    bool ready=false,alternate=false,buildBuy=false;
    fields.value(ready);fields.value(alternate);fields.value(buildBuy);
    std::vector<int16_t> globals;fields.vector(globals,4096);
    std::string textInput;if(version>=7)fields.string(textInput,VM::TS1TextInputMaxBytes);
    Require(VM::IsTS1TextInputValid(textInput), "invalid TS1 text input");
    Require(fields.count(0,32767)>0, "empty execution supplement");
    auto markers=house.List<ODMP>();
    Require(markers.size()<=1 && (markers.empty() || markers.front()->ChunkID==1), "ambiguous ODMP");
    if(!markers.empty()) MotivePersistence::ReadMarker(markers.front()->Data,objmHash,
        Files::Hash::CalculateHash(native.front()->Data),native.front()->Data.size(),clock.Ticks);
    return true;
}

void VMTS1InteractionCheckpoint::ValidateFinanceBinding(IffFile& house) {
    auto native=house.List<ODHI>();
    if (native.empty()) return;
    Require(native.size()==1 && native.front()->ChunkID==1, "ambiguous ODHI");
    st::Reader input(native.front()->Data);const auto version=input.u32();
    Require(version>=2 && version<=CurrentVersion, "unsupported ODHI version");
    if (version<11) return;
    input.u32(); // ObjM signature is independently checked on restore.
    Archive header(input);bool departing=false;header.value(departing);
    TS1Departure departure;if(departing)DepartureState(header,departure);
    bool scheduler=false;header.value(scheduler);
    bool financeBound=true;if(version>=12)header.value(financeBound);
    if (!financeBound) return;
    uint32_t length=0,hash=0;header.value(length);header.value(hash);
    auto simis=house.List<SIMI>();
    Require(simis.size()==1 && simis.front()->ChunkID==1 &&
            simis.front()->SourceBytes==length && simis.front()->SourceSignature==hash,
            "SIMI changed since financial capture");
    Require(simis.front()->Unknown4==0, "bound SIMI has unconsumed financial delta");
}

bool VMTS1InteractionCheckpoint::IsDeparture(IffFile& house) {
    auto chunks = house.List<ODHI>();
    if (chunks.empty()) return false;
    Require(chunks.size() == 1 && chunks.front()->ChunkID == 1, "ambiguous ODHI");
    st::Reader input(chunks.front()->Data);
    auto version = input.u32();
    if (version == 2) return false;
    Require(version >= 3 && version <= CurrentVersion, "unsupported ODHI version");
    input.u32(); // ObjM signature is checked during restore.
    Archive header(input);
    bool departing = false;
    header.value(departing);
    return departing;
}

bool VMTS1InteractionCheckpoint::ReadSavedDeparture(IffFile& house, TS1Departure& departure) {
    if (!IsDeparture(house)) return false;
    auto native = house.List<ODHI>();
    auto classic = house.List<OBJM>();
    // The compressed index is available without resolving and decoding the
    // individual object resources in the visited lot.
    Require(classic.size() == 1 && classic.front()->ChunkID == 1 && classic.front()->DecodeError.empty(),
            "missing departure ObjM");
    st::Reader input(native.front()->Data);
    if (input.u32() < 14) return false;
    const auto objmHash = input.u32();
    Require(objmHash == classic.front()->SourceSignature, "ObjM changed since capture");
    Archive header(input);
    bool departing = false;
    header.value(departing);
    TS1Departure saved;
    DepartureState(header, saved);
    bool scheduler = false, financeBound = false;
    header.value(scheduler);
    header.value(financeBound);
    if (!financeBound) return false;
    ValidateFinanceBinding(house);
    const auto* simi = house.Get<SIMI>(1);
    Require(simi->GlobalData.size() > 10 && simi->GlobalData[9] == saved.family &&
            simi->GlobalData[10] == saved.source, "departure lot or household changed");
    Require(classic.front()->IDToOBJTMap.count(saved.caller) && classic.front()->IDToOBJTMap.count(saved.target),
            "saved departure caller or target is missing");
    input.u32(); // bound SIMI length
    input.u32(); // bound SIMI hash
    VMClock clock;
    uint64_t seed = 0;
    ClockState(header, clock, seed);
    const auto markers = house.List<ODMP>();
    if (markers.size() != 1 || markers.front()->ChunkID != 1) return false;
    const auto& nativeData = native.front()->Data;
    const auto marker = MotivePersistence::ReadMarker(markers.front()->Data, objmHash,
        Files::Hash::CalculateHash(nativeData), nativeData.size(), clock.Ticks);
    if (!marker.matching) return false;
    const auto caller = marker.actors.find(saved.caller);
    Require(caller != marker.actors.end() && caller->second.guid == saved.callerGUID,
            "saved departure caller changed");
    departure = std::move(saved);
    return true;
}

void VMTS1InteractionCheckpoint::Restore(VM& vm, IffFile& house, bool resumeDispatch, bool validateOnly,
        int32_t* legacyPurse, bool previewUnpublishedPortals, RestoreMode mode) {
    Require(!previewUnpublishedPortals || validateOnly, "portal preview requires validation-only mode");
    auto chunks = house.List<ODHI>();
    if (chunks.empty()) return;
    Require(vm.CanCaptureTS1RemovalState(), "object-removal dispatch is incomplete");
    Require(chunks.size() == 1 && chunks.front()->ChunkID == 1, "ambiguous ODHI");
    auto objm = house.Get<OBJM>(1);
    st::Reader input(chunks.front()->Data);
    const auto version = input.u32();
    Require(version >= 2 && version <= CurrentVersion, "unsupported ODHI version");
    Require(objm && objm->Decoded && input.u32() == objm->SourceSignature, "ObjM changed since capture");
    Archive fields(input);
    bool departing = false;
    TS1Departure departure;
    if (version >= 3) fields.value(departing);
    if (departing) DepartureState(fields, departure);
    bool schedulerWordsBound = version == 9;
    if (version >= 10) fields.value(schedulerWordsBound);
    SIMI* finance=nullptr;
    bool financeBound=version>=11;if(version>=12)fields.value(financeBound);
    if (financeBound) {
        uint32_t length=0, hash=0;fields.value(length);fields.value(hash);
        auto simis=house.List<SIMI>();
        Require(simis.size()==1 && simis.front()->ChunkID==1, "ambiguous financial SIMI");
        finance=simis.front();
        Require(finance->SourceBytes==length && finance->SourceSignature==hash, "SIMI changed since financial capture");
        Require(finance->Unknown4==0, "bound SIMI has unconsumed financial delta");
    }
    VMClock clock; uint64_t seed = 0;
    ClockState(fields, clock, seed);
    // Historical native snapshots cannot recover an unwritten owner stream;
    // their one saved state seeds both logical channels for migration.
    uint64_t simulationSeed = seed;
    if (version >= 14) fields.value(simulationSeed);
    if (version >= 14 && finance)
        Require(finance->SavedRandomState() == uint32_t(seed) &&
                finance->SavedSimulationRandomState() == uint32_t(simulationSeed),
                "native and classic random states differ");
    bool ready=false, alternate=false, buildBuy=false;
    fields.value(ready); fields.value(alternate); fields.value(buildBuy);
    std::vector<int16_t> globals;
    fields.vector(globals,4096);
    Require(globals.size()==vm.GlobalState.size(),"global bank size changed");
    if (vm.TS1 && globals.size() > 6) clock.RestoreTS1SecondPhase(globals[6]);
    if (finance) Require(globals.size()>14 && finance->GlobalData.size()>14 &&
        globals[13]==finance->GlobalData[13] && globals[14]==finance->GlobalData[14],
        "native and classic budget mirrors differ");
    // Versions2-6 did not store this channel. Empty is the original default;
    // do not infer a missing submitted name from a living parent's identity.
    std::string textInput;
    if (version >= 7) fields.string(textInput, VM::TS1TextInputMaxBytes);
    Require(VM::IsTS1TextInputValid(textInput), "invalid TS1 text input");
    const int houseID=VMTS1Neighbourhood::GLOBAL_CURRENT_HOUSE;
    Require(globals.at(houseID)==vm.GlobalState.at(houseID),"house identity changed");
    const auto n = fields.count(0, 32767);
    Require(n, "empty execution supplement");
    InteractionCheckpointCodec codec(vm, fields, version);
    codec.BoundClassic=objm;
    codec.ModelTickLimit=clock.Ticks;
    codec.PreviewUnpublishedPortals=previewUnpublishedPortals;
    std::map<int16_t, Record> records;
    for (uint32_t i = 0; i < n; ++i) {
        Record r;
        try { codec.record(r); }
        catch (const std::exception& e) { throw std::runtime_error("Participant " + std::to_string(r.entity?r.entity->ObjectID:0) + ": " + e.what()); }
        const auto id = r.entity->ObjectID;
        Require(records.emplace(id, std::move(r)).second, "duplicate participant");
    }
    std::vector<int16_t> pendingRemovals;
    if (version >= 17) {
        const auto pendingCount = fields.count(0, 32767);
        std::set<int16_t> unique;
        pendingRemovals.reserve(pendingCount);
        for (uint32_t i = 0; i < pendingCount; ++i) {
            VMEntity* entity = nullptr;
            codec.reference(entity, "pending removal");
            Require(entity && records.count(entity->ObjectID),
                    "pending removal is absent from the saved graph");
            Require(unique.insert(entity->ObjectID).second, "duplicate pending removal");
            pendingRemovals.push_back(entity->ObjectID);
        }
    }
    // Historical captures could not contain pending removals. Empty is their
    // migration default, never a queue inferred from templates or loaded Init.
    auto preparedRemovals = vm.PrepareTS1PendingRemovalRestore(pendingRemovals);
    bool managerOrderKnown = false;
    std::vector<VMEntity*> managerOrder;
    std::vector<int32_t> routeRoomCounts;
    std::unique_ptr<VMTS1SpatialCheckpoint::State> spatialState;
    if (version >= 19) {
        std::set<int16_t> included;
        for (const auto& record : records) included.insert(record.first);
        codec.objectManagerOrder(managerOrderKnown, managerOrder, included);
        RouteRoomCounts(fields,*vm.Context,routeRoomCounts);
        spatialState=std::make_unique<VMTS1SpatialCheckpoint::State>();
        VMTS1SpatialCheckpoint::Fields(fields,vm,*spatialState,[&](VMEntity*& entity,const char* use) {
            codec.reference(entity,use);
            Require(!entity || included.count(entity->ObjectID),"spatial cache identity outside saved graph");
        });
    }
    Require(!input.has_more(), "trailing execution state");
    const int16_t savedExtent = vm.TS1 ? VM::ReadTS1ObjectTableExtent(*objm) : 0;
    if (version >= 7) {
        // v7 is a complete native graph, not a partial execution overlay.
        // Validate its saved identity domain before replacing any live thread.
        Require(records.size() == objm->ObjectData.size(), "incomplete v7 instance graph");
        for (const auto& saved : objm->ObjectData)
            Require(records.count(saved.first) != 0,
                    "v7 lacks ObjM instance " + std::to_string(saved.first));
    }
    // Pre-v19 supplements did not encode traversal order. The loader has
    // already bound classic record order and genuine births; absence must not
    // erase that independently validated structural channel.
    if (vm.TS1 && version < 19)
        codec.prepareLegacyManagerOrder(records, *objm, managerOrderKnown, managerOrder);
    // Prepare manager words from the same signature-bound classic graph before
    // publishing any field or thread. Older native supplements retain their
    // historical admitted behavior, rather than consuming a stale source word.
    if (schedulerWordsBound) for (auto& entry : records) {
        const auto saved = objm->ObjectData.find(entry.first);
        Require(saved != objm->ObjectData.end() && saved->second.Instance &&
                saved->second.Instance->OBJT &&
                saved->second.Instance->OBJT->GUID == entry.second.entity->Object->OBJ->GUID,
                "scheduler state instance identity changed");
        entry.second.schedulerState = TS1SavedSchedulerState(
            *saved->second.Instance, objm->Version, version);
        if (version >= 12) RestoreLegacyAtWorkIcon(entry.second, *saved->second.Instance);
        if (version >= 12 && entry.second.avatar && saved->second.Instance->HasPersonData) {
            auto& thread = *entry.second.preparedThread;
            const auto& current = saved->second.Instance->PersonData.ActiveInteraction;
            if (thread.ActiveQueueBlock < 0 && IsRetainedClassicInteraction(thread, current))
                thread.TS1RetainedCurrentInteraction = current;
        }
        // Pre-v12 bound snapshots can recover the authoritative classic list.
        // Unbound older overlays have no trustworthy use list: do not infer it
        // from queue targets or callee changes.
        if (version<12 && entry.second.avatar && saved->second.Instance->HasPersonData) {
            auto& uses=entry.second.preparedThread->TS1ObjectUses;
            const auto& person=saved->second.Instance->PersonData;
            entry.second.preparedThread->TS1LastInteraction=person.LastInteraction;
            if (person.ActiveInteraction.Icon) {
                auto icon=vm.GetObjectById(person.ActiveInteraction.Icon);
                Require(icon && !icon->Dead,"invalid classic current interaction icon");
                entry.second.preparedThread->TS1FlaggedUseTarget=icon;
            }
            for (const auto& source : person.ObjectUses) {
                auto target=vm.GetObjectById(source.TargetID);
                const int32_t nativeDepth=entry.second.preparedThread->TS1NativeUseDepth(source.StackLength);
                Require(!source.TargetID || (target && !target->Dead),
                        "invalid classic object use");
                uses.push_back({target,nativeDepth,source.Unknown2});
            }
        }
    }
    if (version >= 10) for (const auto& entry : records) if (entry.second.avatar) {
        const auto& record = entry.second; const auto& a = *record.avatar;
        const bool inWorld = !record.container && record.position != LotView::Model::LotTilePos::OUT_OF_WORLD;
        Require(inWorld || !a.hasFootprint, "contained or out-of-world avatar has a footprint");
        if (version <= 18 && schedulerWordsBound && inWorld && a.hasFootprint) {
            const auto saved = objm->ObjectData.find(entry.first);
            Require(saved != objm->ObjectData.end() && saved->second.Instance, "missing classic avatar footprint");
            const auto& b = saved->second.Instance->Footprint;
            Require(a.minX==b.MinX && a.minY==b.MinY && a.maxX==b.MaxX && a.maxY==b.MaxY,
                    "native and classic avatar footprints differ");
        }
    }
    if (departing) {
        auto caller = records.find(departure.caller);
        VerifyDeparture(vm, departure, caller != records.end() ? caller->second.preparedThread.get() : nullptr, globals);
    }
    codec.preparePrimitiveStates(records, *objm, house.Get<OBJT>(0));
    codec.prepareMotives(records, house, *objm, *chunks.front(), clock.Ticks);
    codec.prepareContainedTerminalPoses(records, *objm);
    if (!departing && mode == RestoreMode::ResidentialReopen) {
        for (auto& [id, record] : records) {
            if (!record.avatar) continue;
            auto& avatar = *record.avatar;
            // The original resets the decay stamp when reopening a house.
            avatar.precision.lastTick = 0;

            auto* actor = static_cast<VMAvatar*>(record.entity);
            const auto saved = objm->ObjectData.find(id);
            if (actor->TS1ExternalAnimationClock || saved == objm->ObjectData.end() ||
                !saved->second.Instance) continue;
            const auto& classic = saved->second.Instance->PersonData;

            // The original anchors restored clips to the reopened lot's
            // counter. Restore the saved progress of the matching forward
            // script while retaining its native event history.
            const uint32_t bits = uint32_t(clock.Ticks) * (avatar.rawAnimationClock ? 42u : 50u);
            const int32_t timestamp = bits <= 0x7fffffffu
                ? int32_t(bits) : int32_t(int64_t(bits) - 0x100000000LL);
            const auto anchor = [timestamp](const std::shared_ptr<VMAnimationState>& clip,
                                            std::string_view classicClip) {
                const auto nameEnd = classicClip.find(';');
                if (!clip || !clip->TS1Clock || !clip->Anim || nameEnd == std::string_view::npos ||
                    classicClip.substr(0, nameEnd) != clip->Anim->Name)
                    return false;
                clip->TS1Timestamp = timestamp;
                return true;
            };
            const auto modelState = avatar.modelMotion.Kind == Routing::TS1MotionKind::None
                ? avatar.animationController.ModelState : avatar.modelMotion.ModelState;
            if (modelState >= 0 && modelState <= 3 && avatar.animations.size() == 1) {
                auto& foreground = avatar.animations.front();
                if (anchor(foreground, classic.Animation) && !validateOnly) {
                    // Match the classic constructor on a cold load. Queued
                    // animation callbacks can still set interruptibility.
                    foreground->TS1ScriptInterruptible = ClassicAnimationInterruptible;
                    RestoreClassicForwardPhase(*foreground, classic.Animation);
                }
            }
            anchor(avatar.carry, classic.CarryAnimation);
            anchor(avatar.background, classic.BaseAnimation);
        }
    }
    const auto* residentialTypes = vm.TS1 && !departing && mode == RestoreMode::ResidentialReopen
        ? house.Get<OBJT>(0) : nullptr;
    codec.publish(records, *objm, validateOnly, residentialTypes);
    if (validateOnly) {
        if (legacyPurse) {
            Require(globals.size()>14, "budget mirrors missing");
            const auto familyID=globals[VMTS1Neighbourhood::GLOBAL_CURRENT_FAMILY];
            if (version<=10) {
                auto provider=VMTS1Neighbourhood::Provider();
                auto family=provider ? provider->GameState.ActiveFamily : nullptr;
                *legacyPurse=(family && familyID>0 && int16_t(family->ChunkID)==familyID)
                    ? family->Budget : int32_t(globals[14])*10000+globals[13];
            }
            vm.TS1Budget.LegacyOwnerID=familyID;
        }
        auto simis=house.List<SIMI>();
        if (simis.size()==1 && simis.front()->LegacyBudgetCandidate) {
            vm.TS1Budget.LegacySIMIHash=simis.front()->SourceSignature;
            vm.TS1Budget.LegacyOBJMHash=objm->SourceSignature;
            vm.TS1Budget.LegacyODHIHash=Files::Hash::CalculateHash(chunks.front()->Data);
            vm.TS1Budget.LegacyCandidateValidated=true;
        }
        return;
    }
    *vm.Context->Clock = clock;
    vm.Context->RandomSeed = seed;
    vm.Context->TS1SimulationRandomSeed = simulationSeed;
    // Old checkpoints stored a last-writer bit without the originating object.
    // ObjM supplies the owners so an unrelated script cannot release their locks.
    vm.Ready=ready; vm.AlternateTick=alternate;
    // Family activation reconciles ownership and budget from FAMI. Its data
    // wins when this call also serves the low-level activator without a family.
    if (vm.GetGlobalValue(VMTS1Neighbourhood::GLOBAL_CURRENT_FAMILY)>0) {
        for (int index : {VMTS1Neighbourhood::GLOBAL_CURRENT_FAMILY, VMTS1Neighbourhood::GLOBAL_BUDGET_MOD,
                          VMTS1Neighbourhood::GLOBAL_BUDGET_DIV}) globals.at(index)=vm.GlobalState.at(index);
    }
    const bool activeFamily = vm.GetGlobalValue(VMTS1Neighbourhood::GLOBAL_CURRENT_FAMILY)>0;
    vm.GlobalState=std::move(globals);
    if (vm.TS1 && finance) {
        Primitives::VMTS1Budget::DaysType days{};
        for(size_t i=0;i<days.size() && i<finance->BudgetDays.size();++i) days[i]=finance->BudgetDays[i].Values();
        // Existing family/visit ownership wins over stale source-lot cash.
        const auto purse=activeFamily ? Primitives::VMTS1Budget::GetRawBudget(&vm) : finance->Unknown3;
        Primitives::VMTS1Budget::LoadState(&vm,purse,days);
    } else if (vm.TS1 && version<=10 && vm.TS1Budget.Initialized && !activeFamily) {
        // Older ODHI stored cash in the signed short mirrors, not SIMI.Unknown3.
        const int32_t purse=vm.TS1Budget.LegacyPromoted ? vm.TS1Budget.Purse : int32_t(vm.GlobalState[14])*10000+vm.GlobalState[13];
        Primitives::VMTS1Budget::LoadState(&vm,purse,vm.TS1Budget.Days);
    }
    vm.TS1TextInput=std::move(textInput);
    vm.CommitTS1PendingRemovalRestore(preparedRemovals);
    vm.TS1ObjectManagerOrderKnown = managerOrderKnown;
    vm.TS1ObjectManagerOrder.swap(managerOrder);
    vm.TS1ObjectTableExtent = std::max(vm.TS1ObjectTableExtent, savedExtent);
    for (size_t i=0;i<routeRoomCounts.size();++i)
        vm.Context->EnvironmentRooms[i].SpatialObjects=routeRoomCounts[i];
    if (spatialState) VMTS1SpatialCheckpoint::Publish(vm,std::move(*spatialState));
    if(codec.PreparedHierarchy){
        if(codec.HierarchyLegacyFieldsReconciled)std::fprintf(stderr,"[hierarchy-restore] reconciled_legacy_raw_words=%zu authority=bound-ObjM\n",codec.HierarchyLegacyFieldsReconciled);
        // ObjM is the graph authority. Old <=21 spatial snapshots may have
        // heads produced by the former physical-only registration; importing
        // their cache history does not make those omitted links authoritative.
        vm.Context->TS1PublishHierarchy(std::move(*codec.PreparedHierarchy),true);
    }
    // Reopening the source of a saved visit must finish its accepted transfer.
    // Loading a previous home snapshot on arrival must never rearm that trip.
    if (departing && resumeDispatch) vm.Departure = std::move(departure);
    // The pre-publication promotion applies to this restore only. A later
    // snapshot on the same VM must use its own saved financial authority.
    vm.TS1Budget.LegacyPromoted = false;
}
}}}}

namespace FSO { namespace SimAntics { namespace Engine { namespace Utils {
void VMTS1InteractionCheckpoint::PresentDialogs(VM& vm) {
    for (auto entity : vm.Entities) {
        if (!entity || entity->Dead || !entity->Thread) continue;
        auto& thread = *entity->Thread;
        auto result = std::dynamic_pointer_cast<Primitives::VMDialogResult>(thread.BlockingState);
        if (!result || result->Responded || result->HasDisplayed ||
            result->WaitTime > Primitives::VMDialogPrivateStrings::DIALOG_MAX_WAITTIME) continue;
        Require(!thread.Stack.empty(), "restored dialog has no source");
        auto frame = thread.Stack.back();
        const auto& instruction = frame->Routine->Instructions.at(frame->InstructionPointer);
        auto operand = dynamic_cast<Primitives::VMDialogOperand*>(instruction.Operand.get());
        Require(operand, "restored dialog operand changed");
        STR* strings = nullptr;
        if (instruction.Opcode == 36) strings = frame->ScopeResource()->Get<STR>(301);
        else if (instruction.Opcode == 38) strings = frame->Global()->Resource->Get<STR>(301);
        else if (instruction.Opcode == 39 && frame->Callee->SemiGlobal) strings = frame->Callee->SemiGlobal->Get<STR>(301);
        else Require(false, "restored dialog source changed");
        // Existing producer: emits text/buttons/choice metadata only. No tick,
        // PC movement, timeout step or response consumption is performed.
        VMDialogHandler::ShowDialog(frame.get(), operand, strings);
        result->HasDisplayed = true;
    }
}

void VMTS1InteractionCheckpoint::RestoreClassic(VM& vm, IffFile& house) {
    Require(house.List<ODHI>().empty(), "classic restore cannot replace an ODHI continuation");
    auto objm = house.Get<OBJM>(1); auto objt = house.Get<OBJT>(0);
    Require(objm && objt, "classic continuation is missing ObjM/objt");
    st::Writer unused; Archive archive(unused);
    InteractionCheckpointCodec codec(vm, archive, 7);
    codec.classic(*objm, *objt);
}
}}}}
