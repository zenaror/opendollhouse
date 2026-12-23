/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.SimAntics.VMAvatar (entities/VMAvatar.cs)
#include "simantics/entities/VMAvatar.h"
#include "hit/HITThread.h"
#include "hit/HITVM.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/engine/VMTS1MotiveDecay.h"
#include "simantics/engine/VMTS1WaterSupport.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMRoutingFrame.h"
#include "simantics/engine/Routing/VMTS1Locomotion.h"
#include "simantics/engine/VMTS1Neighbourhood.h"
#include "files/formats/iff/chunks/CTSS.h"
#include "content/TS1PersonalText.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "common/utils/DirectionUtils.h"
#include "common/TS1AnimationBindingPolicy.h"
#include "common/TS1ModelPosePolicy.h"
#include "content/ContentManager.h"
#include "vitaboy/AvatarRenderer.h"
#include "vitaboy/content/TS1AvatarProvider.h" // HOOK(vitaboy)
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <algorithm>
#include <set>
#include <cstring>
#include <limits>
#include <type_traits>

#if __has_include("simantics/primitives/VMFindLocationFor.h")
#include "simantics/primitives/VMFindLocationFor.h"
#define ST_HAVE_FINDLOCATIONFOR 1
#endif

namespace FSO { namespace SimAntics {
using namespace FSO::Files::Formats::IFF::Chunks;
using namespace FSO::SimAntics::Model;
using namespace FSO::LotView::Model;
using FSO::LotView::Components::AvatarComponent;
using FSO::LotView::Components::ObjectComponent;
using FSO::Common::Utils::DirectionUtils;
using FSO::Vitaboy::AppearanceType;

static int TS1PostureAnimationCode(int posture) {
    switch (posture) {
        case 0: return 3;
        case 1: return 1;
        case 2: return 2;
        default: return -1;
    }
}

static void PublishOriginalAvatarMaterialFlags(VMAvatar& actor) {
    if(!actor.UseWorld || !actor.WorldUI || !actor.Thread || !actor.Thread->Context || !actor.Thread->Context->VM ||
       !actor.Thread->Context->VM->TS1) return;
    // Original cXPerson short array+58c: opaque fields68/74/84 feed
    // 00435294/00590c09. Do not use the later TSO names for these bits.
    auto ui=static_cast<AvatarComponent*>(actor.WorldUI.get());
    ui->MaterialFlags=FSO::Common::TS1::AvatarFlagsFromPersonWords(
        actor.GetPersonData(VMPersonDataVariable(68)),actor.GetPersonData(VMPersonDataVariable(74)),
        actor.GetPersonData(VMPersonDataVariable(84)));
    if(ui->Avatar) ui->Avatar->ApplyOriginalMaterialFlags(ui->MaterialFlags);
}

uint32_t VMAvatar::TEMPLATE_PERSON = 0x7FD96B54;
uint32_t VMAvatar::TEMPLATE_NPC = 0x7FD96B56;
uint32_t VMAvatar::NPC_MAID = 0xC61931DC;
uint32_t VMAvatar::NPC_GARDENER = 0xD62B91B4;
uint32_t VMAvatar::DOG_TEMPLATE = 0x3AC5D780;
uint32_t VMAvatar::CAT_TEMPLATE = 0x3762D78D;
const int32_t VMAvatar::FORCE_DELETE_TIMEOUT = 60 * 30;

namespace Engine { namespace Routing {
uint64_t TS1StopProfileSignature(FSO::Vitaboy::Animation& animation,
    const FSO::Vitaboy::Skeleton& skeleton) {
    if (!animation.EnsureKeyframes()) return 0;
    uint64_t hash = 1469598103934665603ULL;
    const auto bytes = [&](const void* data, size_t count) {
        auto p = static_cast<const uint8_t*>(data);
        while (count--) { hash ^= *p++; hash *= 1099511628211ULL; }
    };
    // Explicit scalar ordering, not object representations or pointer values.
    const auto scalar = [&](const auto& v) {
        using T = std::decay_t<decltype(v)>;
        uint64_t bits;
        if constexpr (std::is_floating_point_v<T>) {
            static_assert(sizeof(T) == sizeof(uint32_t), "profile stores float32");
            uint32_t raw; std::memcpy(&raw, &v, sizeof raw); bits = raw;
        } else bits = static_cast<uint64_t>(v);
        for (size_t i = 0; i < sizeof(T); ++i) {
            const uint8_t byte = uint8_t(bits >> (8 * i)); bytes(&byte, 1);
        }
    };
    const auto text = [&](const std::string& s) {
        scalar(static_cast<uint32_t>(s.size())); bytes(s.data(), s.size());
    };
    text(animation.Name); scalar(animation.Duration); scalar(animation.Distance);
    scalar(static_cast<uint32_t>(animation.Motions.size()));
    for (const auto& motion : animation.Motions) {
        text(motion.BoneName); scalar(motion.FrameCount); scalar(motion.FirstTranslationIndex);
        scalar(motion.FirstRotationIndex); scalar(motion.HasTranslation); scalar(motion.HasRotation);
        scalar(static_cast<uint32_t>(motion.TimeProperties.size()));
        for (const auto& group : motion.TimeProperties) { scalar(static_cast<uint32_t>(group.Items.size())); for (const auto& event : group.Items) {
            scalar(event.ID);
            scalar(static_cast<uint32_t>(event.Properties.Items.size()));
            for (const auto& item : event.Properties.Items) { scalar(static_cast<uint32_t>(item.KeyPairs.size())); for (const auto& pair : item.KeyPairs) {
                text(pair.first); text(pair.second);
            }}
        }}
    }
    scalar(static_cast<uint32_t>(animation.Translations.size()));
    for (const auto& v : animation.Translations) { scalar(v.X); scalar(v.Y); scalar(v.Z); }
    scalar(static_cast<uint32_t>(animation.Rotations.size()));
    for (const auto& q : animation.Rotations) { scalar(q.X); scalar(q.Y); scalar(q.Z); scalar(q.W); }
    scalar(static_cast<uint32_t>(skeleton.Bones.size()));
    for (const auto& bone : skeleton.Bones) {
        text(bone->Name); text(bone->ParentName);
        scalar(bone->Translation.X); scalar(bone->Translation.Y); scalar(bone->Translation.Z);
        scalar(bone->Rotation.X); scalar(bone->Rotation.Y); scalar(bone->Rotation.Z); scalar(bone->Rotation.W);
    }
    return hash ? hash : 1;
}
}}

namespace {
struct TS1AnimationChannelOrder {
    std::array<int64_t,66> small{};
    std::vector<int64_t> overflow;
    int64_t* data = nullptr;
    size_t count = 0;
    explicit TS1AnimationChannelOrder(const VMAvatar& avatar, bool classicPose = false) {
        count=avatar.Animations.size()+2;
        if (count>small.size()) {overflow.resize(count);data=overflow.data();}
        else data=small.data();
        for(size_t i=0;i<count;++i)data[i]=int64_t(i)-1;
        if ((!avatar.TS1AnimationController.OriginalLifecycle && !classicPose) || avatar.TS1ExternalAnimationClock ||
            !avatar.Thread || !avatar.Thread->Context->VM->TS1) return;
        const auto priority=[&](int64_t channel) {
            const auto state=channel==-1 ? avatar.TS1BackgroundAnimationState.get()
                : channel==int64_t(avatar.Animations.size()) ? avatar.CarryAnimationState.get()
                : avatar.Animations[size_t(channel)].get();
            return state ? state->TS1CompositionPriority : INT32_MIN;
        };
        // Source stable ascending composition order. Ordinary three channels
        // need no allocation; retain arbitrary valid persisted priorities.
        for(size_t i=1;i<count;++i) {
            const auto channel=data[i];size_t at=i;
            while(at && priority(channel)<priority(data[at-1])) {data[at]=data[at-1];--at;}
            data[at]=channel;
        }
    }
};

void SetTS1StopProfile(VMAvatar& avatar) {
    auto& model = avatar.TS1ModelMotion;
    if (!avatar.Avatar || !avatar.Avatar->BaseSkeleton) return;
    auto& names = avatar.WalkAnimations;
    if (names.size() <= 20) return;
    auto animation = FSO::Content::Content::Get()->AvatarAnimations->Get(names[20] + ".anim");
    if (!animation || !(animation->Duration > 0)) return;
    auto& cached = avatar.TS1StopProfileCache;
    if (cached.StopProfileKnown && cached.StopProfileAnimation == animation->Name
        && avatar.TS1StopProfileAnimationSource == animation
        && avatar.TS1StopProfileSkeletonSource == avatar.Avatar->BaseSkeleton) {
        model.StopPhase1 = cached.StopPhase1; model.StopPhase2 = cached.StopPhase2;
        model.StopDistance1 = cached.StopDistance1; model.StopDistance2 = cached.StopDistance2;
        model.StopProfileSignature = cached.StopProfileSignature;
        model.StopProfileAnimation = cached.StopProfileAnimation; model.StopProfileKnown = true;
        return;
    }
    if (!animation->EnsureKeyframes()) return;
    uint32_t times[2] = {};
    std::string bones[2];
    // DVD 588e2c searches motions in order and each time-property group
    // backwards, returning both the event timestamp and its owning bone.
    for (int which = 0; which < 2; ++which) {
        for (const auto& motion : animation->Motions) {
            for (const auto& group : motion.TimeProperties) {
                for (auto event = group.Items.rbegin(); event != group.Items.rend(); ++event) {
                    auto anchor = event->Properties.Get("anchor");
                    if (anchor && *anchor == (which ? "2" : "1")) {
                        times[which] = event->ID; bones[which] = motion.BoneName; break;
                    }
                }
                if (!bones[which].empty()) break;
            }
            if (!bones[which].empty()) break;
        }
    }
    if (bones[0].empty() || bones[1].empty()) return;
    FSO::Vitaboy::Avatar preview(avatar.Avatar->BaseSkeleton);
    auto first = preview.Skeleton->GetBone(bones[0]);
    auto second = preview.Skeleton->GetBone(bones[1]);
    if (!first || !second) return;
    model.StopPhase1 = float(times[0]) / animation->Duration;
    model.StopPhase2 = float(times[1]) / animation->Duration;
    auto sample = [&](float phase) {
        const float frame = phase * animation->NumFrames();
        FSO::Vitaboy::Animator::RenderFrameTS1(&preview, animation, int(frame), std::fmod(frame, 1.f), 1.f, true);
        preview.ReloadSkeleton();
    };
    sample(model.StopPhase2);
    model.StopDistance2 = (second->AbsolutePosition.Z - first->AbsolutePosition.Z) * (16.f / 3.f);
    sample(model.StopPhase1);
    model.StopDistance1 = (first->AbsolutePosition.Z - second->AbsolutePosition.Z) * (16.f / 3.f);
    if (!std::isfinite(model.StopDistance1) || !std::isfinite(model.StopDistance2)) {
        model.StopPhase1 = model.StopPhase2 = model.StopDistance1 = model.StopDistance2 = 0; return;
    }
    model.StopProfileSignature = Engine::Routing::TS1StopProfileSignature(*animation, *avatar.Avatar->BaseSkeleton);
    model.StopProfileAnimation = animation->Name;
    model.StopProfileKnown = model.StopProfileSignature != 0;
    cached.StopPhase1 = model.StopPhase1; cached.StopPhase2 = model.StopPhase2;
    cached.StopDistance1 = model.StopDistance1; cached.StopDistance2 = model.StopDistance2;
    cached.StopProfileSignature = model.StopProfileSignature;
    cached.StopProfileAnimation = model.StopProfileAnimation; cached.StopProfileKnown = model.StopProfileKnown;
    avatar.TS1StopProfileAnimationSource = animation;
    avatar.TS1StopProfileSkeletonSource = avatar.Avatar->BaseSkeleton;
}
}

uint64_t VMAvatar::StartTS1MotionRequest(Engine::VMStackFrame* owner,
    Engine::Routing::TS1MotionKind kind,
    const std::vector<Engine::Routing::TS1MotionPoint>& path) {
    if (!Thread || !owner || owner->Thread != Thread.get() || Thread->IsCheck || path.size() < 3) return 0;
    auto found = std::find_if(Thread->Stack.begin(), Thread->Stack.end(),
        [&](const auto& item) { return item.get() == owner; });
    if (found == Thread->Stack.end()) return 0;
    if (TS1ModelMotion.Kind != Engine::Routing::TS1MotionKind::None) {
        if (!OwnsTS1MotionRequest(owner) && !TS1RouteMotionTail) return 0;
        DetachTS1MotionRequest(TS1ModelMotion.Token);
    }
    auto& model = TS1ModelMotion;
    model.Kind = kind;
    model.Token = model.NextToken++;
    if (!model.Token) model.Token = model.NextToken++;
    if (!model.NextToken) model.NextToken = 1;
    owner->TS1MotionToken = model.Token;
    model.OwnerFrame = static_cast<int32_t>(found - Thread->Stack.begin());
    model.OwnerCaller = owner->Caller ? owner->Caller->ObjectID : 0;
    model.OwnerCallee = owner->Callee ? owner->Callee->ObjectID : 0;
    model.OwnerCodeGUID = owner->CodeOwner && owner->CodeOwner->OBJ ? owner->CodeOwner->OBJ->GUID : 0;
    model.OwnerRoutine = owner->Routine ? owner->Routine->ID : 0;
    model.OwnerPC = owner->InstructionPointer;
    model.Path = path; model.PathCursor = 0;
    bool rebaseHeading = UsesTS1OriginalLocomotion();
    if (TS1AnimationController.MotionStepKnown && !rebaseHeading &&
        kind == Engine::Routing::TS1MotionKind::Route && !GetPersonData(VMPersonDataVariable::IsSwimming)) {
        rebaseHeading = !IsPoolForLocomotion(*Thread->Context, Position());
    }
    if (TS1AnimationController.MotionStepKnown && rebaseHeading) {
        //589cab..cd5 rebases model88 from the published integer heading4c,
        //alongside the integer position rebase. Preserve older native adapters.
        Direction(Direction());
    }
    TS1MotionX = Position().x; TS1MotionY = Position().y;
    TS1MotionPublishedX = Position().x; TS1MotionPublishedY = Position().y;
    TS1MotionLevel = Position().Level; TS1MotionPositionKnown = true;
    model.TargetX = TS1MotionX; model.TargetY = TS1MotionY; model.TargetHeading = RadianDirection();
    model.Status = 1; model.ModelState = UsesTS1OriginalLocomotion()
        && TS1AnimationController.MotionTransitionKnown ? TS1AnimationController.ModelState : 3;
    if (UsesTS1OriginalLocomotion()) TS1AnimationController.ModelState = model.ModelState;
    model.Stopped = 0;
    model.StopRequested = false; model.Outcome = 0; model.SegmentProgress = 0;
    SetTS1StopProfile(*this);
    return model.Token;
}

bool VMAvatar::OwnsTS1MotionRequest(const Engine::VMStackFrame* owner) const {
    const auto& model = TS1ModelMotion;
    if (TS1RouteMotionTail && TS1RouteMotionTail.get() == owner) {
        return model.Kind == Engine::Routing::TS1MotionKind::Route && model.Token &&
            model.OwnerFrame == -1 && owner->Caller == this && owner->Thread == Thread.get();
    }
    return owner && model.Kind != Engine::Routing::TS1MotionKind::None && model.Token
        && owner->TS1MotionToken == model.Token && owner->Caller == this
        && owner->InstructionPointer == model.OwnerPC
        && (owner->Routine ? owner->Routine->ID : 0) == model.OwnerRoutine
        && (owner->Callee ? owner->Callee->ObjectID : 0) == model.OwnerCallee
        && (owner->CodeOwner && owner->CodeOwner->OBJ ? owner->CodeOwner->OBJ->GUID : 0) == model.OwnerCodeGUID;
}

int VMAvatar::PollTS1MotionRequest(uint64_t token, VMPlacementResult* rejectedPlacement) {
    auto& model = TS1ModelMotion;
    if (!token || model.Token != token) return 0;
    if (model.Status == 1 || model.Status == -1) return 2;
    if (model.Status != 2) return 0;
    if (!std::isfinite(TS1MotionX) || !std::isfinite(TS1MotionY)
        || TS1MotionX < -32768.f || TS1MotionX > 32767.f || TS1MotionY < -32768.f || TS1MotionY > 32767.f) return 0;
    auto target = Position();
    const bool completedNoStopRoute = model.Kind == Engine::Routing::TS1MotionKind::Route &&
        model.Outcome == 1 && GetValue(Model::VMStackObjectVariable::RoutePrefference) != 0;
    if ((UsesTS1OriginalLocomotion() || completedNoStopRoute) && TS1AnimationController.MotionStepKnown) {
        //589d8c..c0: round model80/84, then48329c(path,-1) chooses the
        //closest physical segment, excluding the final orientation point.
        const int x = int(double(TS1MotionX) + 0.5), y = int(double(TS1MotionY) + 0.5);
        Engine::Routing::TS1ConstrainedPoint closest{x,y};
        if (model.Path.size() >= 3) {
            closest = {model.Path[0].X,model.Path[0].Y};
            auto distance = [x,y](int px,int py) {
                const double dx = double(px)-x, dy = double(py)-y;
                return float(dx*dx+dy*dy);
            };
            float best = distance(closest.X,closest.Y);
            for (size_t i=0;i+2<model.Path.size();++i) {
                const auto point = Engine::Routing::TS1ConstrainToSegment(x,y,
                    model.Path[i].X,model.Path[i].Y,model.Path[i+1].X,model.Path[i+1].Y);
                const float d = distance(point.X,point.Y);
                if (d < best) { best=d; closest=point; }
            }
        }
        if (closest.X < -32768 || closest.X > 32767 || closest.Y < -32768 || closest.Y > 32767) return 0;
        target.x = int16_t(closest.X); target.y = int16_t(closest.Y);
    } else {
        target.x = static_cast<int16_t>(TS1MotionX); target.y = static_cast<int16_t>(TS1MotionY);
    }
    const auto valid = PositionValid(target, Direction(), Thread->Context);
    if (valid.Status != VMPlacementError::Success) {
        if (rejectedPlacement) *rejectedPlacement = valid;
        return 0;
    }
    const auto heading = RadianDirection();
    const auto published = SetPosition(target, Direction(), Thread->Context);
    RadianDirection(heading);
    if (published.Status != VMPlacementError::Success) {
        if (rejectedPlacement) *rejectedPlacement = published;
        return 0;
    }
    TS1MotionPublishedX = Position().x; TS1MotionPublishedY = Position().y;
    RefreshTS1Footprint();
    return 1;
}

bool VMAvatar::StopTS1MotionRequest(uint64_t token) {
    auto& model = TS1ModelMotion;
    if (!token || model.Token != token) return false;
    if (model.Status == 1 || model.Status == -1) { model.StopRequested = true; return false; }
    model.Status = 0; model.PathCursor = -1; model.StopDeadline = 0;
    model.TargetX = TS1MotionX; model.TargetY = TS1MotionY; model.TargetHeading = RadianDirection();
    model.Stopped = 1; SetTS1MotionModelState(3);
    return true;
}

void VMAvatar::AdoptTS1AnimationControllerWhenIdle(bool allowPassivePosture) {
    if (TS1AnimationController.OriginalLifecycle || !Animations.empty() ||
        !TS1AnimationController.Events.empty()) return;
    Model::VMTS1AnimationControllerState adopted;
    if (const auto& carry = CarryAnimationState) {
        if (!allowPassivePosture || !carry->Anim || !carry->TS1Clock ||
            carry->TS1CompositionPriority != 10 ||
            !carry->TimePropertyLists.empty() || !carry->EventQueue.empty()) return;
        const auto* held = GetSlot(0);
        if (held) {
            // The finished pose from automatic carry's animation selector
            // remains in the carry channel while a fresh walking route starts.
            constexpr size_t carryCode = 0x26;
            const auto& automaticCarry = WalkAnimations[carryCode];
            if (held->ObjectID == 0 || carry->Loop || !carry->EndReached ||
                carry->PlayingBackwards || carry->TS1ScriptAnimation ||
                automaticCarry.empty() || carry->Anim->Name != automaticCarry) return;
            adopted.CarryKind = 1;
            adopted.CarryCachedIndex = 0;
        } else {
            // A saved mode-2 carry pose is an independent loop at priority 10.
            if (!carry->Loop) return;
            adopted.CarryKind = 6;
        }
    }
    if (const auto& background = TS1BackgroundAnimationState) {
        const auto posture = GetPersonData(VMPersonDataVariable::Posture);
        const int code = TS1PostureAnimationCode(TS1BackgroundPosture);
        // A successful stand can start a route in the same script update.
        // Its passive seated loop is refreshed in the following model update.
        if (!allowPassivePosture || TS1PostureAnimationCode(posture) < 0 || code < 0 ||
            size_t(code) >= WalkAnimations.size() || !background->Anim ||
            background->Anim->Name != WalkAnimations[code] ||
            !background->TS1Clock || !background->Loop || background->TS1ScriptAnimation ||
            background->TS1CompositionPriority != -10 ||
            !background->TimePropertyLists.empty() || !background->EventQueue.empty()) return;
    }
    // Keep the posture loop and any measured displacement. Retire the
    // classic controller's counters and latches at this idle boundary.
    if (TS1AnimationController.MotionStepKnown) {
        adopted.MotionStepX = TS1AnimationController.MotionStepX;
        adopted.MotionStepY = TS1AnimationController.MotionStepY;
    }
    TS1AnimationController = std::move(adopted);
}

void VMAvatar::DetachTS1MotionRequest(uint64_t token) {
    auto& model = TS1ModelMotion;
    if (!token || model.Token != token) return;
    if (Thread && model.OwnerFrame >= 0 && size_t(model.OwnerFrame) < Thread->Stack.size()) {
        auto frame = Thread->Stack[model.OwnerFrame].get();
        if (frame->TS1MotionToken == token) frame->TS1MotionToken = 0;
    }
    if (TS1RouteMotionTail) {
        TS1RouteMotionTail.reset();
        auto& controller = TS1AnimationController;
        if (controller.MotionCode != -1 &&
            std::none_of(Animations.begin(), Animations.end(),
                [](const auto& animation) { return animation && animation->TS1ScriptAnimation; }))
            ClearTS1MotionAnimation();
        controller.Moving = controller.StopLatched = controller.StepLatched = 0;
        controller.MotionForegroundTransfer = 0;
        Velocity = {};
    }
    const auto next = model.NextToken;
    if (UsesTS1OriginalLocomotion()) {
        // A dead owner cannot continue its transition. Model selector/latches
        // remain lifetime state; a later request must not inherit old anchors.
        TS1AnimationController.MotionTransitionKnown = false;
        TS1AnimationController.ModelState = 3;
    }
    model = Engine::Routing::TS1MotionRequest{};
    model.NextToken = next;
}

void VMAvatar::UpdateTS1ModelMotion() {
    using namespace Engine::Routing;
    auto& model = TS1ModelMotion;
    if (!Thread || !Thread->Context || !Thread->Context->Clock) return;
    auto& controller = TS1AnimationController;
    if (controller.OriginalLifecycle && !controller.OriginalLocomotion
        && model.Kind == TS1MotionKind::None && controller.ModelState == 3 && !CurrentAnimationState()) {
        controller.OriginalLocomotion = true;
        controller.MotionCode = -1;
        controller.Moving = controller.StopLatched = controller.StepLatched = controller.MotionForegroundTransfer = 0;
        controller.MotionTransitionKnown = false;
    }
    if (TS1AnimationController.OriginalLifecycle) {
        const auto state=model.Kind==TS1MotionKind::None ? TS1AnimationController.ModelState : model.ModelState;
        if ((state==2 || (state==1 && GetPersonData(VMPersonDataVariable::DecorationFlags)==0)) &&
            CurrentAnimationState()) {
            //58f0ef/58f132: posture states retire foreground and refresh the
            //background without changing the script latch or motion request.
            Animations.clear();TS1BackgroundPosture=-1;UpdateTS1BackgroundAnimation();
            if(model.Kind!=TS1MotionKind::None) {
                model.ForegroundAnimation.clear();model.ForegroundInterruptible=0;model.BlendActive=false;
            }
        }
    }
    if (model.Kind == TS1MotionKind::None) return;
    const auto tick = Thread->Context->Clock->Ticks;
    if (model.LastModelTick == tick) return;
    const auto tail = TS1RouteMotionTail;
    const auto position = Position();
    const bool ownerValid = tail
        ? OwnsTS1MotionRequest(tail.get()) &&
            (!TS1MotionPositionKnown || (position.x == TS1MotionPublishedX &&
                position.y == TS1MotionPublishedY && position.Level == TS1MotionLevel))
        : model.OwnerFrame >= 0 && size_t(model.OwnerFrame) < Thread->Stack.size() &&
            OwnsTS1MotionRequest(Thread->Stack[model.OwnerFrame].get());
    if (!ownerValid) {
        DetachTS1MotionRequest(model.Token); return;
    }
    // A child can keep the owning route off the top of the interpreter stack.
    // Hold the placement result until that route can handle the collision.
    if (model.Kind == TS1MotionKind::Route && model.PendingCollisionStatus >= 0) return;
    model.LastModelTick = tick;
    struct PublishModelState {
        VMAvatar& Avatar;
        ~PublishModelState() {
            if (Avatar.UsesTS1OriginalLocomotion())
                Avatar.TS1AnimationController.ModelState = Avatar.TS1ModelMotion.ModelState;
        }
    } publishModelState{*this};
    UpdateTS1MotionRate(model.ModelState);
    // Source190 state0 runs the script animation and common animator only.
    // A child script can enter this state while its parent still owns a route;
    // keep the request/path/cursor alive without advancing its kinematics.
    if (TS1AnimationController.OriginalLifecycle && model.ModelState>=0 && model.ModelState<=2) return;
    if (auto clip = CurrentAnimationState()) {
        if (clip->Anim->Name != model.ForegroundAnimation) {
            model.ForegroundAnimation = clip->Anim->Name;
            model.ForegroundInterruptible = TS1AnimationController.OriginalLifecycle
                ? clip->TS1ScriptInterruptible : 0;
            model.BlendActive = false;
        }
    } else { model.ForegroundAnimation.clear(); model.ForegroundInterruptible = 0; model.BlendActive = false; }
    if (model.Status != 1 && model.Status != -1) return;
    model.ModelUpdating = true;
    struct ModelUpdateGuard { TS1MotionRequest& State; ~ModelUpdateGuard() { State.ModelUpdating = false; } } guard{model};
    if (model.Kind == TS1MotionKind::Route) {
        auto route = tail ? tail.get() : dynamic_cast<Engine::VMRoutingFrame*>(Thread->Stack[model.OwnerFrame].get());
        if (!route) { model.Status = 3; model.Outcome = 3; return; }
        // Reuse the verified planner/motion math at the model stage. Source
        // redispatch permits several state transitions, but not a second walk
        // displacement or consumption of a just-created stop window.
        for (size_t i = 0; i < model.Path.size() + 16; ++i) {
            if (UsesTS1OriginalLocomotion() && model.ModelState == 3
                && !controller.MotionTransitionKnown
                && TryTS1ShortMotion(model.TargetX, model.TargetY, model.TargetHeading)) {
                if (AdvanceTS1MotionTransition()) return;
                continue;
            }
            const auto state = route->State;
            const auto deadline = model.StopDeadline;
            const auto result = route->AdvanceTS1Model();
            if (UsesTS1OriginalLocomotion()) model.ModelState = controller.ModelState;
            else SetTS1MotionModelState(model.Status == 2 ? 3 : route->TS1MotionModelState());
            if (tail && (result == Engine::VMPrimitiveExitCode::RETURN_FALSE ||
                         model.Status == 2 || model.Status == 3 || model.PendingCollisionStatus >= 0)) {
                if (model.Status == 2 && (Position().x != TS1MotionX || Position().y != TS1MotionY))
                    PollTS1MotionRequest(model.Token);
                DetachTS1MotionRequest(model.Token);
                return;
            }
            if (result == Engine::VMPrimitiveExitCode::RETURN_FALSE) {
                model.Status = 3; model.Outcome = 3; return;
            }
            if (result != Engine::VMPrimitiveExitCode::CONTINUE || model.Status == 2
                || (state == route->State && deadline == model.StopDeadline)
                || (deadline == 0 && model.StopDeadline != 0)) return;
        }
        return;
    }

    const float eighthTurn = 0.7853981633974483f;
    const auto now = TS1AnimationTimestamp();
    // Each iteration must change state or consume a path node. Source may
    // redispatch3→9→3 in one update, unlike a per-state tick delay.
    for (size_t i = 0; i < model.Path.size() + 16; ++i) {
        if (UsesTS1OriginalLocomotion() && (controller.MotionTransitionKnown || controller.ModelState == 12)) {
            if (AdvanceTS1MotionTransition()) return;
            if (model.Status == 2 || model.Status == 3) return;
            continue;
        }
        if (model.ModelState == 4) {
            auto clip = CurrentAnimationState();
            if (clip && clip->TS1Phase < 1.f) {
                RadianDirection(model.TurnStart + clip->TS1Phase * model.TurnResidual);
                clip->Speed = TS1MotionRate;
                return;
            }
            RadianDirection(model.TargetHeading);
            Animations.clear();
            model.BlendActive = false; model.ForegroundAnimation.clear(); model.ForegroundInterruptible = 0;
            model.ModelState = 3;
            continue;
        }
        if (model.ModelState == 3) {
            if (TryTS1ShortMotion(model.TargetX, model.TargetY, model.TargetHeading)) continue;
            const auto heading = RadianDirection();
            const auto difference = UsesTS1OriginalLocomotion()
                ? TS1ModelHeadingUnits(model.TargetHeading) - TS1ModelHeadingUnits(heading)
                : (model.TargetHeading - heading) / eighthTurn;
            const auto turn = TS1SelectTurn(difference,
                TS1MotionRate, GetPersonData(VMPersonDataVariable::Gender));
            if (turn.Animate) {
                auto& names = WalkAnimations;
                if (size_t(turn.ClipCode) >= names.size()) { model.Status = 3; model.Outcome = 3; return; }
                auto animation = FSO::Content::Content::Get()->AvatarAnimations->Get(names[turn.ClipCode] + ".anim");
                if (!animation) { model.Status = 3; model.Outcome = 3; return; }
                model.TurnStart = heading;
                model.TurnResidual = turn.Residual * eighthTurn;
                if (UsesTS1OriginalLocomotion()) {
                    auto clip = SelectTS1MotionAnimation(turn.ClipCode, false);
                    clip->TS1CompositionPriority = 5;
                    BeginTS1MotionTransition(4, TS1MotionX, TS1MotionY,
                        model.TurnStart + model.TurnResidual, TS1MotionX, TS1MotionY, model.TargetHeading);
                } else {
                    Animations.clear();
                    auto clip = std::make_shared<VMAnimationState>(animation, false);
                    StartTS1Animation(clip, TS1MotionRate); Animations.push_back(clip);
                    model.ForegroundAnimation = animation->Name; model.ForegroundInterruptible = 0;
                    model.BlendActive = false;
                    model.ModelState = 4;
                }
                continue;
            }
            if (model.Status == -1) {
                model.Status = 2;
                if (!(UsesTS1OriginalLocomotion() && controller.MotionStepKnown
                    && GetValue(VMStackObjectVariable::RoutePrefference) != 0 && model.Outcome == 1))
                    model.Outcome = 2;
                return;
            }
            model.ModelState = 9;
            continue;
        }
        if (model.ModelState != 9 || model.Path.size() < 3) { model.Status = 3; model.Outcome = 3; return; }
        const size_t last = model.Path.size() - 2;
        while (model.PathCursor >= 0 && size_t(model.PathCursor) < last) ++model.PathCursor;
        const auto anchor = model.Path[last];
        const auto tangent = model.Path.back();
        const float dx = float(anchor.X) - TS1MotionX, dy = float(anchor.Y) - TS1MotionY;
        const float distance = std::sqrt(dx * dx + dy * dy);
        auto clip = CurrentAnimationState();
        const bool direct = PersonData[64] != 0;
        const bool alternate = GetValue(VMStackObjectVariable::RoutePrefference) != 0;
        if (alternate && UsesTS1OriginalLocomotion() && controller.MotionStepKnown) {
            const float threshold = GetValue(VMStackObjectVariable::WalkStyle) == 1 ? 3.f : 2.f;
            if (model.Outcome == 0 && distance >= threshold*1.5f) return;
            const float tx = float(int64_t(tangent.X)-anchor.X), ty = float(int64_t(tangent.Y)-anchor.Y);
            const float goalHeading = tx == 0.f && ty == 0.f ? 2.f*eighthTurn : std::atan2(tx,-ty);
            const int terminal = PrepareTS1NoStopTerminal(float(anchor.X),float(anchor.Y),goalHeading);
            if (terminal == 1) { AdvanceTS1NoStopTerminal(); return; }
            if (terminal == 2) return;
            if (terminal == 3) continue;
        }
        const auto step = alternate ? TS1StopWindowStep::Finalize
            : TS1StepStopWindow(model, distance, clip ? clip->TS1Phase : 0.f,
                clip != nullptr, clip && clip->EndReached, clip ? clip->Speed : 0.f,
                clip && clip->Anim ? clip->Anim->Duration : 0.f, TS1MotionRate,
                GetValue(VMStackObjectVariable::WalkStyle), direct, now, clip ? clip->Weight : 1.f);
        // A timed stop window does not create the no-stop route latch.
        if (step != TS1StopWindowStep::Finalize) return;
        if (UsesTS1OriginalLocomotion()) controller.StopLatched = controller.StepLatched = 0;
        // Body-facing paths have duplicate physical nodes; target is a copied
        // tangent, so deleting/moving that object cannot change this request.
        TS1MotionX = model.TargetX = float(anchor.X);
        TS1MotionY = model.TargetY = float(anchor.Y);
        // Source virtual98=59208a uses atan2(dY,dX), then adds2 heading
        // units. Its atan2(+0,+0) yields heading2, not atan2(+0,-0)'s4.
        const float tx = float(int64_t(tangent.X) - anchor.X), ty = float(int64_t(tangent.Y) - anchor.Y);
        model.TargetHeading = alternate && !direct ? RadianDirection()
            : tx == 0.f && ty == 0.f ? 2.f * eighthTurn : std::atan2(tx, -ty);
        model.StopDeadline = 0; model.Status = -1; model.ModelState = 3; model.SegmentProgress = 1.f;
        if (UsesTS1OriginalLocomotion()) ClearTS1MotionAnimation();
        else Animations.clear();
        model.BlendActive = false; model.ForegroundAnimation.clear(); model.ForegroundInterruptible = 0;
    }
}

static bool EqualsIgnoreCase(const std::string& a, const char* b) {
    return FSO::Content::ToLowerInvariant(a) == FSO::Content::ToLowerInvariant(b);
}

static std::vector<std::string> Split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {
        size_t p = s.find(sep, start);
        out.push_back(s.substr(start, (p == std::string::npos) ? std::string::npos : p - start));
        if (p == std::string::npos) break;
        start = p + 1;
    }
    return out;
}

// C# Convert.ToUInt64(str, 16): throws on bad input.
static uint64_t ParseHex64(const std::string& s) {
    if (s.empty()) throw std::invalid_argument("empty");
    char* end = nullptr;
    uint64_t v = strtoull(s.c_str(), &end, 16);
    if (end == nullptr || *end != '\0') throw std::invalid_argument("bad hex");
    return v;
}

void VMAvatar::Message(const std::string& value) {
    m_Message = value;
    SetPersonData(VMPersonDataVariable::ChatBaloonOn, 1);
    MessageTimeout = 150 + (int32_t)value.size() / 2;
}

void VMAvatar::BodyOutfit(uint64_t value) {
    _BodyOutfit = value;
    Avatar->Body = FSO::Content::Content::Get()->AvatarOutfits->Get(value, false);
    if (AvatarType == VMAvatarType::Adult || AvatarType == VMAvatarType::Child) Avatar->Handgroup = Avatar->Body;
}

void VMAvatar::HeadOutfit(uint64_t value) {
    _HeadOutfit = value;
    Avatar->Head = (_HeadOutfit == 0) ? nullptr : FSO::Content::Content::Get()->AvatarOutfits->Get(value, false);
}

void VMAvatar::SkinTone(AppearanceType value) {
    _SkinTone = value;
    Avatar->Appearance = value;
}

st::Vector3 VMAvatar::VisualPosition() const { return (UseWorld && WorldUI) ? WorldUI->Position : st::Vector3(); }
void VMAvatar::VisualPosition(const st::Vector3& value) {
    TS1VisualPassBaseValid = false;
    if (UseWorld && WorldUI) {
        WorldUI->Position = value;
        AvaUI()->LogicalPosition = Position();
    }
}

void VMAvatar::RadianDirection(float value) {
    _RadianDirection = value;
    if (UseWorld && WorldUI) AvaUI()->RadianDirection = value;
}

VMEntity::DirectionT VMAvatar::Direction() const {
    int midPointDir = (int)DirectionUtils::PosMod(std::nearbyint(_RadianDirection / (M_PI / 4.0)), 8);
    return (DirectionT)(1 << (midPointDir));
}
void VMAvatar::Direction(DirectionT value) {
    RadianDirection(((int)std::nearbyint(std::log2((double)(int)value))) * (float)(M_PI / 4.0));
}

// FIX(sims): The Sims 1 itself stores the species in person data 65 as 0 male, 1 female, 2/3 dog (male/female),
// 4/5 cat (male/female): that is what the shipped NBRS records and every saved house's OBJM hold for the Unleashed pets.
// FreeSO's flags (dog 8, cat 16) are accepted too. Testing only the flags made every pet loaded from a house or a
// neighbour record a person (Old Town cats cooking, dogs flushing toilets, pets eligible for every human interaction).
bool VMAvatar::IsPet() {
    return IsDog() || IsCat();
}
bool VMAvatar::IsDog() {
    auto gender = GetPersonData(VMPersonDataVariable::Gender);
    return (gender & 8) > 0 || gender == 2 || gender == 3;
}
bool VMAvatar::IsCat() {
    auto gender = GetPersonData(VMPersonDataVariable::Gender);
    return (gender & 16) > 0 || gender == 4 || gender == 5;
}

struct VMAvatar::PortableModelPoseStamp {
    struct Channel {
        const FSO::Vitaboy::Animation* Animation = nullptr;
        int32_t Frame = 0, TranslationMode = 1, RotationMode = 1;
        float Fraction = 0.f, Weight = 0.f;
        bool Loop = false;
        bool operator==(const Channel& other) const {
            return Animation == other.Animation && Frame == other.Frame &&
                TranslationMode == other.TranslationMode && RotationMode == other.RotationMode &&
                std::memcmp(&Fraction, &other.Fraction, sizeof Fraction) == 0 &&
                std::memcmp(&Weight, &other.Weight, sizeof Weight) == 0 && Loop == other.Loop;
        }
    };
    std::array<Channel, 8> Channels;
    size_t Count = 0;
    uint64_t Generation = 0;
    const FSO::Vitaboy::Skeleton* Skeleton = nullptr;
    bool Valid = false, Published = false;

    void Begin(const FSO::Vitaboy::Skeleton* skeleton, bool compatible) {
        ++Generation;
        Skeleton = skeleton; Count = 0; Valid = compatible && skeleton; Published = false;
    }
    static Channel Input(const Model::VMAnimationState& state, int32_t frame,
                         float fraction, float weight) {
        return {state.Anim, frame, state.TS1RootTranslationMode, state.TS1RootRotationMode,
                fraction, weight, state.Loop};
    }
    void Record(Channel channel) {
        // With weight 1 the ordered channel writes are assignments. Weight 0
        // contributes nothing. Blended/legacy channels stay on the full path.
        if (!Valid || (channel.Weight != 1.f && channel.Weight != 0.f) ||
            Count == Channels.size()) {
            Valid = false;
            return;
        }
        Channels[Count++] = channel;
    }
};

VMAvatar::VMAvatar(FSO::Content::GameObject* obj) : VMEntity(obj) {
    // Use the same physical cache as VMEntity; the old shadow array could
    // not grow when an original saved slot prefix exceeded the resource.
    Contained.assign(5, nullptr);
    PersonData.fill(0);
    MotiveData.fill(0);
    auto state = std::make_shared<TSOPlatform::VMTSOAvatarState>(); //todo: ts1 switch
    AvatarState = state.get();
    PlatformState = state;
    BodyStrings = Object->Resource->Get<STR>(Object->OBJ->BodyStringID);
    Visitor = false;
    SetAvatarType(BodyStrings);
    SkinTone(AppearanceType::Light);

    if (UseWorld) {
        WorldUI.reset(new AvatarComponent());
        auto avatarc = AvaUI();
        avatarc->Avatar = Avatar.get();
    }

    MotiveDecay.reset(new Entities::VMTS1MotiveDecay());
    for (int i = 0; i < 16; i++) {
        MotiveChanges[i] = VMMotiveChange();
        MotiveChanges[i].Motive = (VMMotive)i;
    }
}

VMAvatar::~VMAvatar() {}

void VMAvatar::SetAvatarType(STR* data) {
    PortableModelDeferred = PortableModelPoseDirty = false;
    if (TS1PortableModelPose) {
        // Costume/model changes can occur in callbacks while the channel
        // sampler is active. Invalidate without releasing its storage.
        TS1PortableModelPose->Begin(nullptr, false);
    } else if (FSO::Common::TS1ModelPosePolicy::Enabled) {
        try { TS1PortableModelPose = std::make_unique<PortableModelPoseStamp>(); }
        catch (const std::bad_alloc&) { /* keep the ordinary pose path */ }
    }
    const auto invalidate=[](const std::shared_ptr<VMAnimationState>& state) {
        if(state)state->TS1BindingSkeleton=nullptr;
    };
    for(const auto& state:Animations)invalidate(state);
    invalidate(TS1BackgroundAnimationState);invalidate(CarryAnimationState);
    TS1StopProfileCache = Engine::Routing::TS1MotionRequest{};
    TS1StopProfileAnimationSource = nullptr; TS1StopProfileSkeletonSource = nullptr;
    if (data == nullptr) {
        AvatarType = VMAvatarType::Adult;
    } else {
        auto type = data->GetString(0);
        if (type == "adult") AvatarType = VMAvatarType::Adult;
        else if (type == "child") AvatarType = VMAvatarType::Child;
        else if (type == "cat" || type == "kat") AvatarType = VMAvatarType::Cat; // TS1(sims): Unleashed cats are "kat"
        else if (type == "dog") AvatarType = VMAvatarType::Dog;
    }

    auto content = FSO::Content::Content::Get();
    switch (AvatarType) {
        case VMAvatarType::Adult:
        case VMAvatarType::Child: // C#: Child falls through to no case, leaving Avatar null; we keep an adult skeleton so outfits can be bound.
            // HOOK(vitaboy): TS1 children use the child skeleton (same bone layout, child proportions).
            Avatar.reset(new FSO::Vitaboy::SimAvatar(content->AvatarSkeletons->Get(AvatarType == VMAvatarType::Child ? "child.skel" : "adult.skel")));
            Avatar->Head = content->AvatarOutfits->Get(SetAvatarRandomOutfit(1), false);
            Avatar->Body = content->AvatarOutfits->Get(SetAvatarRandomOutfit(0), false);
            Avatar->Handgroup = Avatar->Body;
            break;
        case VMAvatarType::Cat: {
            auto skel = content->AvatarSkeletons->Get("kat.skel"); // TS1(sims): kat_skeleton.cmx (FreeSims "cat.skel")
            if (skel == nullptr || skel->Bones.empty()) skel = content->AvatarSkeletons->Get("cat.skel");
            Avatar.reset(new FSO::Vitaboy::SimAvatar(skel));
            Avatar->Body = content->AvatarOutfits->Get("uaa002cat_calico.oft");
            break;
        }
        case VMAvatarType::Dog:
            Avatar.reset(new FSO::Vitaboy::SimAvatar(content->AvatarSkeletons->Get("dog.skel")));
            Avatar->Body = content->AvatarOutfits->Get("uaa012dog_scottish.oft"); //;)
            break;
    }
}

void VMAvatar::ApplyBodyDemographics(STR* data, bool ts1) {
    if (!data) return;
    const auto gender = data->GetString(12);
    const auto genVar = int(VMPersonDataVariable::Gender);
    if (EqualsIgnoreCase(gender, "male")) PersonData[genVar] = 0;
    else if (EqualsIgnoreCase(gender, "female")) PersonData[genVar] = 1;
    // FIX(sims): TS1 encodes pets as 2..5 (see IsPet); FreeSO's 8/9/16/17 never reach a TS1 BHAV or a saved file.
    else if (EqualsIgnoreCase(gender, "dogmale")) PersonData[genVar] = ts1 ? 2 : 8;
    else if (EqualsIgnoreCase(gender, "dogfemale")) PersonData[genVar] = ts1 ? 3 : 9;
    else if (EqualsIgnoreCase(gender, "catmale")) PersonData[genVar] = ts1 ? 4 : 16;
    else if (EqualsIgnoreCase(gender, "catfemale")) PersonData[genVar] = ts1 ? 5 : 17;

    PersonData[int(VMPersonDataVariable::PersonsAge)] = int16_t(std::atoi(data->GetString(13).c_str()));
}

void VMAvatar::SetAvatarBodyStrings(STR* data, VMContext* context) {
    if (data == nullptr) return;

    auto body = data->GetString(1);
    auto randBody = data->GetString(10);

    try {
        if (randBody != "") {
            auto bodySpl = Split(randBody, ';');
            DefaultSuits.Daywear = ParseHex64(bodySpl[context->NextRandom((uint64_t)bodySpl.size() - 1)]);
        } else if (body != "") {
            DefaultSuits.Daywear = ParseHex64(body);
        }

        BodyOutfit(DefaultSuits.Daywear);

        auto head = data->GetString(2);
        auto randHead = data->GetString(9);

        if (randHead != "") {
            auto headSpl = Split(randHead, ';');
            HeadOutfit(ParseHex64(headSpl[context->NextRandom((uint64_t)headSpl.size() - 1)]));
        } else if (head != "") {
            HeadOutfit(ParseHex64(head));
        }
    } catch (...) {
        // HOOK(vitaboy): TS1 body strings are "suit,BODY=texture" (not TSO hex outfit ids). Register them as
        // TS1 outfits (FreeSO: new VMOutfitReference(data, head)) so the Sim gets its real body/head/hands.
        auto vbContent = FSO::Content::TS1::TS1AvatarContent::Get();
        auto ts1Body = vbContent->RegisterOutfitFromBodyStrings(data, false);
        auto ts1Head = vbContent->RegisterOutfitFromBodyStrings(data, true);
        if (ts1Body != 0) {
            DefaultSuits.Daywear = ts1Body;
            BodyOutfit(ts1Body);
            HeadOutfit(ts1Head);
        } else {
        //head or body invalid, resort to default.
        HeadOutfit(SetAvatarRandomOutfit(1));
        BodyOutfit(SetAvatarRandomOutfit(0));
        }
    }

    ApplyBodyDemographics(data, context->VM->TS1);

    auto names = data->GetString(11);
    if (names != "") {
        auto nameSpl = Split(names, ';');
        Name(nameSpl[context->NextRandom((uint64_t)nameSpl.size())]);
    }

    auto skinTone = data->GetString(14);
    if (EqualsIgnoreCase(skinTone, "lgt")) SkinTone(AppearanceType::Light);
    else if (EqualsIgnoreCase(skinTone, "med")) SkinTone(AppearanceType::Medium);
    else if (EqualsIgnoreCase(skinTone, "drk")) SkinTone(AppearanceType::Dark);
}

uint64_t VMAvatar::SetAvatarRandomOutfit(int32_t Type) {
    uint64_t id = 0x3A00000000DULL;
    // C#: new Random().Next(1, 4) (non-deterministic, values 1..3). Uses rand() here; cosmetic only.
    auto value = 1 + (rand() % 3);

    if (Type == 1) {
        switch (value) {
            case 1: id = 0x3A10000000DULL; break;
            case 2: id = 0x3A20000000DULL; break;
            case 3: id = 0x1C50000000DULL; break;
            case 4: id = 0x1C60000000DULL; break;
        }
    } else {
        switch (value) {
            case 1: id = 0x25B0000000DULL; break;
            case 2: id = 0x2600000000DULL; break;
            case 3: id = 0x50000000DULL; break;
            case 4: id = 0x70000000DULL; break;
        }
    }
    return id;
}

void VMAvatar::SetAvatarData(XmlCharacter* charInfo) {
    auto content = FSO::Content::Content::Get();
    if (charInfo != nullptr) {
        PersistID = (uint16_t)atoi(charInfo->Id.c_str());
        AppearanceType type = AppearanceType::Light;
        if (charInfo->Appearance == "Medium") type = AppearanceType::Medium;
        else if (charInfo->Appearance == "Dark") type = AppearanceType::Dark;

        uint64_t headId = 0, bodyId = 0;
        try { headId = ParseHex64(charInfo->Head); } catch (...) {}
        try { bodyId = ParseHex64(charInfo->Body); } catch (...) {}
        auto headPurchasable = content->AvatarPurchasables->Get(headId, false);
        auto bodyPurchasable = content->AvatarPurchasables->Get(bodyId, false);

        Name(charInfo->Name);
        SkinTone(type);
        AvatarType = VMAvatarType::Adult;

        auto Gender = charInfo->Gender;
        if (Gender == "Male")
            SetPersonData(VMPersonDataVariable::Gender, 0);
        else if (Gender == "Female")
            SetPersonData(VMPersonDataVariable::Gender, 1);

        auto HeadOutfitP = content->AvatarOutfits->Get(headPurchasable != nullptr ? headPurchasable->OutfitID : headId, false);
        auto BodyOutfitP = content->AvatarOutfits->Get(bodyPurchasable != nullptr ? bodyPurchasable->OutfitID : bodyId, false);
        Avatar->Head = HeadOutfitP;
        Avatar->Body = BodyOutfitP;
        Avatar->Handgroup = Avatar->Body;
    } else {
        Avatar->Head = content->AvatarOutfits->Get("mah010_baldbeard01.oft"); //default to bob newbie, why not
        Avatar->Body = content->AvatarOutfits->Get("mab002_slob.oft");
        Avatar->Handgroup = Avatar->Body;
    }

    for (size_t i = 0; i < MotiveData.size(); i++) {
        MotiveData[i] = 75;
    }
    SnapshotMotiveData();

    if (charInfo != nullptr && charInfo->Data.size() > 1) {
        SetPersonData(VMPersonDataVariable::CookingSkill, (int16_t)(charInfo->Data[0].Value));
        SetPersonData(VMPersonDataVariable::CharismaSkill, (int16_t)(charInfo->Data[1].Value));
    }
}

void VMAvatar::InitBodyData(VMContext* context) {
    //init walking strings
    // TS1(sims): children use the global 'StdChild' (151) / 'PanicChild' (160) tables (c2o-* walks/idles).
    const bool ts1Child = context->VM->TS1 && TS1Appearance.AgeType == "child";
    auto GlobWalk = context->Globals->Resource->Get<STR>(150);
    if (GlobWalk != nullptr)
        for (int i = 0; i < GlobWalk->Length() && i < 50; i++) {
            WalkAnimations[i] = GlobWalk->GetString(i);
        }

    auto GlobSwim = context->Globals->Resource->Get<STR>(158);
    if (GlobSwim != nullptr)
        for (int i = 0; i < GlobSwim->Length() && i < 50; i++) {
            SwimAnimations[i] = GlobSwim->GetString(i);
        }

    if (ts1Child) {
        // the child tables only fill the entries a child has (empty entries keep the adult one)
        auto ChildWalk = context->Globals->Resource->Get<STR>(151);
        if (ChildWalk != nullptr)
            for (int i = 0; i < ChildWalk->Length() && i < 50; i++) { auto str = ChildWalk->GetString(i); if (str != "") WalkAnimations[i] = str; }
        auto ChildSwim = context->Globals->Resource->Get<STR>(160);
        if (ChildSwim != nullptr)
            for (int i = 0; i < ChildSwim->Length() && i < 50; i++) { auto str = ChildSwim->GetString(i); if (str != "") SwimAnimations[i] = str; }
    }

    auto SpecialWalk = Object->Resource->Get<STR>(150);
    if (SpecialWalk != nullptr) {
        for (int i = 0; i < SpecialWalk->Length() && i < 50; i++) {
            auto str = SpecialWalk->GetString(i);
            if (str != "") WalkAnimations[i] = str;
        }
    }
}

void VMAvatar::PrepareForRestore(VMContext* context) {
    PortableModelDeferred = PortableModelPoseDirty = false;
    TS1LegacyTerminalPose.reset();
    if (UseWorld && WorldUI) WorldUI->ObjectID = ObjectID;
    VMEntity::PrepareForRestore(context);
}

void VMAvatar::RestorePersonData(const std::vector<int16_t>& person, const float (&motives)[16], const float* oldMotives) {
    // Classic ObjM stores 80 words through version 0x45, then 256. Only
    // the supported prefix belongs to the runtime bank. The decoded snapshot
    // retains its extra words for the saver; do not reject or overwrite them.
    std::array<int16_t,101> restoredPerson{};
    std::copy_n(person.begin(), std::min(person.size(), restoredPerson.size()), restoredPerson.begin());
    std::array<float,16> restoredMotives{}, restoredOld{};
    for (size_t i=0; i<restoredMotives.size(); ++i) {
        if (!std::isfinite(motives[i]) || motives[i] < -32768.0f || motives[i] > 32767.0f)
            throw std::runtime_error("ObjM: invalid saved motive");
        restoredMotives[i] = motives[i];
        const auto oldValue = oldMotives ? oldMotives[i] : motives[i];
        if (!std::isfinite(oldValue) || oldValue < -32768.0f || oldValue > 32767.0f)
            throw std::runtime_error("ObjM: invalid old motive");
        restoredOld[i] = oldValue;
    }
    PersonData=restoredPerson;
    MotiveData=restoredMotives; OldMotiveData=restoredOld;
}

void VMAvatar::FinishRestore(VMContext* context) {
    VMEntity::FinishRestore(context);
    // Saved person fields are already installed. Do not InheritNeighbor, run
    // Init person, default motives, or randomize names/outfits during a load.
    if (context->VM->TS1) {
        auto strings = Object->Resource->Get<STR>(Object->OBJ->BodyStringID);
        TS1Appearance = Model::VMTS1Appearance::FromBodyStrings(strings);
        if (strings) {
            auto content = FSO::Content::TS1::TS1AvatarContent::Get();
            const auto body = content->RegisterOutfitFromBodyStrings(strings, false);
            const auto head = content->RegisterOutfitFromBodyStrings(strings, true);
            if (body) { DefaultSuits.Daywear = body; BodyOutfit(body); }
            if (head) HeadOutfit(head);
            if (EqualsIgnoreCase(TS1Appearance.SkinTone, "med")) SkinTone(AppearanceType::Medium);
            else if (EqualsIgnoreCase(TS1Appearance.SkinTone, "drk")) SkinTone(AppearanceType::Dark);
            else SkinTone(AppearanceType::Light);
        }
        auto ctss = Object->Resource->Get<FSO::Files::Formats::IFF::Chunks::CTSS>(Object->OBJ->CatalogStringsID);
        const auto personal = FSO::Content::TS1::ResolvePersonalText(ctss);
        PersonalTextLanguage=personal.SourceLanguage; PersonalTextUTF8=personal.UTF8; PersonalTextAmbiguous=personal.Ambiguous;
        if (!personal.Value(0).empty()) Name(personal.Value(0));
    }
    const auto person = PersonData;
    InitBodyData(context);
    PersonData = person;
    SetPersonData(VMPersonDataVariable::CensorshipFlags, person[int(VMPersonDataVariable::CensorshipFlags)]);
    SetPersonData(VMPersonDataVariable::RenderDisplayFlags, person[int(VMPersonDataVariable::RenderDisplayFlags)]);
}

void VMAvatar::Init(VMContext* context) {
    if (UseWorld && WorldUI) WorldUI->ObjectID = ObjectID;

    if (context->VM->TS1) {
        // TS1(sims): The Sims 1 person init tree ('Init person', PersonGlobals #8192) reads the person data
        // (age, job, family number...) and sets the motives ('init motives'). So, unlike the FreeSims order below:
        //  1. body strings (gender/age/skin) and the motive defaults are set *before* the init tree runs,
        //  2. a neighbour's persistent person data is inherited from the neighbourhood (NBRS) record of its
        //     GUID, as the game does when it spawns a neighbour (FreeSO: InheritNeighbor),
        //  3. the FreeSims TSO test values (skills 1000, person data 61 = 100, ...) are not applied: in TS1
        //     person data 61 is the family number and 2-18 are the personality/skills of the character.
        Animations.clear();
        SetAvatarBodyStrings(Object->Resource->Get<STR>(Object->OBJ->BodyStringID), context);
        TS1Appearance = Model::VMTS1Appearance::FromBodyStrings(Object->Resource->Get<STR>(Object->OBJ->BodyStringID));
        { // the person's name is its catalog string 0 (CTSS #2000 in User*.iff: "Bob")
            auto ctss = Object->Resource->Get<FSO::Files::Formats::IFF::Chunks::CTSS>(Object->OBJ->CatalogStringsID);
            const auto personal = FSO::Content::TS1::ResolvePersonalText(ctss);
            PersonalTextLanguage = personal.SourceLanguage;
            PersonalTextUTF8 = personal.UTF8;
            PersonalTextAmbiguous = personal.Ambiguous;
            if (!personal.Value(0).empty()) Name(personal.Value(0));
            if (personal.Ambiguous) printf("[identity] ambiguous personal CTSS language for GUID %08x\n", (unsigned)Object->OBJ->GUID);
        }
        InitBodyData(context);
        const bool sourceBirth = !GhostImage && FSO::SimAntics::Engine::Utils::VMTS1Neighbourhood::HasBirthNeighbor(this);
        if (sourceBirth) {
            //4594bc ->420f9d: two independent sixteen-float banks, not a snapshot.
            MotiveData.fill(0); OldMotiveData.fill(0);
            MotiveData[5] = OldMotiveData[5] = 70.0f;
            MotiveData[7] = -40.0f;
        } else {
            //Keep the supported unknown-resource/ghost compatibility path.
            MotiveData.fill(75);
            SetMotiveData(VMMotive::SleepState, 0);
            SnapshotMotiveData();
        }
        FSO::SimAntics::Engine::Utils::VMTS1Neighbourhood::InheritNeighbor(this, context->VM);
        if (sourceBirth)
            InitTS1FreshBirth(context);
        else VMEntity::Init(context); // unknown-resource/ghost compatibility; no invented NBRS registration.
        return;
    }

    VMEntity::Init(context);

    Animations.clear();

    SetAvatarBodyStrings(Object->Resource->Get<STR>(Object->OBJ->BodyStringID), context);
    InitBodyData(context);

    for (size_t i = 0; i < MotiveData.size(); i++) {
        MotiveData[i] = 75;
    }

    SetMotiveData(VMMotive::SleepState, 0); //max all motives except sleep state
    SnapshotMotiveData();

    SetPersonData(VMPersonDataVariable::NeatPersonality, 1000); //for testing wash hands after toilet
    SetPersonData(VMPersonDataVariable::OnlineJobID, 1); //for testing wash hands after toilet

    SetPersonData(VMPersonDataVariable::CreativitySkill, 1000);
    SetPersonData(VMPersonDataVariable::CookingSkill, 1000);
    SetPersonData(VMPersonDataVariable::CharismaSkill, 1000);
    SetPersonData(VMPersonDataVariable::LogicSkill, 1000);
    SetPersonData(VMPersonDataVariable::BodySkill, 1000);

    SetPersonData(VMPersonDataVariable::NumOutgoingFriends, 100);
    SetPersonData(VMPersonDataVariable::IncomingFriends, 100);
}

void VMAvatar::Reset(VMContext* context) {
    EnsurePortableModelPoseCurrent();
    PortableModelDeferred = false;
    if (TS1RouteMotionTail) DetachTS1MotionRequest(TS1ModelMotion.Token);
    VMEntity::Reset(context);
    TS1LegacyTerminalPose.reset();
    SetPersonData(VMPersonDataVariable::Priority, 0); // TS1(sims): FreeSO
    Animations.clear();
    if (Headline != nullptr && HeadlineRenderer != nullptr) {
        HeadlineRenderer->Dispose();
        Headline.reset();
        HeadlineRenderer.reset();
    }
    for (auto& aprName : BoundAppearances) {
        //remove all appearances, so we don't have stuff stuck to us.
        auto apr = FSO::Content::Content::Get()->AvatarAppearances->Get(aprName);
        Avatar->RemoveAccessory(apr);
    }
    BoundAppearances.clear();
    // STUB(3ds): context.VM.EODHost.ForceDisconnect(this) — no EOD host.
}

void VMAvatar::HandleTimePropsEvent(FSO::Vitaboy::TimePropertyListItem& tp) {
    HandleTimePropsEvent(tp, true);
}

void VMAvatar::HandleTimePropsEvent(FSO::Vitaboy::TimePropertyListItem& tp, bool allowSound) {
    HandleTimePropsEvent(tp, allowSound, CurrentAnimationState());
}

void VMAvatar::HandleTimePropsEvent(FSO::Vitaboy::TimePropertyListItem& tp, bool allowSound, VMAnimationState* eventOwner) {
    const bool original = Thread && Thread->Context && Thread->Context->VM->TS1 &&
        !TS1ExternalAnimationClock && TS1AnimationController.OriginalLifecycle;
    const auto apply = [&](const std::string* key, const std::string* value) {
        const auto get = [&](const char* name) -> const std::string* {
            return key ? (*key == name ? value : nullptr) : tp.Properties.Get(name);
        };
    VMAvatar* avatar = this;
    if (original && eventOwner && key && (*key == "interruptible" || *key == "interruptable"))
        eventOwner->TS1ScriptInterruptible = int32_t(std::atoi(value->c_str()));
    if (eventOwner && eventOwner == CurrentAnimationState()
        && TS1ModelMotion.Kind != Engine::Routing::TS1MotionKind::None) {
        auto interruptible = get("interruptible");
        if (!interruptible) interruptible = get("interruptable");
        if (interruptible) TS1ModelMotion.ForegroundInterruptible = std::atoi(interruptible->c_str());
    }
    auto evt = get("xevt");
    if (evt != nullptr && eventOwner != nullptr) {
        const int32_t originalValue = int32_t(atoi(evt->c_str()));
        if (Thread && Thread->Context && Thread->Context->VM->TS1 &&
            !TS1ExternalAnimationClock && TS1AnimationController.OriginalLifecycle) {
            TS1AnimationController.Events.push_back(originalValue);
        } else {
        auto eventValue = int16_t(originalValue);
        eventOwner->EventQueue.push_back(eventValue);
        // TS1(sims): FreeSO — only events below 100 count towards the operand's expected event count. Events
        // >= 100 (101 = 'sound' cue) are extra; when the animation ends short of its count, Animate Sim queues the
        // missing ones (0, 1, ...). E.g. 'A2O-tvsmall-turnon' carries only xevt 101 and its tree switches the TV on
        // on the forced event 0: counting 101 meant small TVs never turned on and 'Watch TV' never ran.
        if (eventValue < 100) eventOwner->EventsRun++;
        }
    }
    auto rhevt = get("righthand");
    if (rhevt != nullptr) {
        auto eventValue = (int16_t)atoi(rhevt->c_str());
        // DVD0058a17c compares the current hand words before rebuilding all
        // parts/materials. A repeated event is not another appearance rebuild.
        if(avatar->Avatar->RightHandGesture.Value()!=FSO::Vitaboy::SimHandGesture(eventValue))
            avatar->Avatar->RightHandGesture = (FSO::Vitaboy::SimHandGesture)eventValue;
    }
    auto lhevt = get("lefthand");
    if (lhevt != nullptr) {
        auto eventValue = (int16_t)atoi(lhevt->c_str());
        if(avatar->Avatar->LeftHandGesture.Value()!=FSO::Vitaboy::SimHandGesture(eventValue))
            avatar->Avatar->LeftHandGesture = (FSO::Vitaboy::SimHandGesture)eventValue;
    }

    auto soundevt = get("sound");
    auto owner = this;
    if (allowSound && UseWorld && soundevt != nullptr && FSO::HIT::HITVM::Get() != nullptr) {
        bool playing = false;
        for (auto& x : owner->SoundThreads) if (x.Name == *soundevt) { playing = true; break; }
        if (!playing) {
            auto thread = FSO::HIT::HITVM::Get()->PlaySoundEvent(*soundevt);
            if (thread != nullptr) {
                auto hthread = std::dynamic_pointer_cast<FSO::HIT::HITThread>(thread);
                if (hthread != nullptr) SubmitHITVars(hthread.get());

                if (!thread->AlreadyOwns(owner->ObjectID)) thread->AddOwner(owner->ObjectID);

                Model::Sound::VMSoundEntry entry;
                entry.Sound = thread;
                entry.Pan = true;
                entry.Zoom = true;
                entry.Name = *soundevt; // (C# left Name empty, so the same event could stack up)
                owner->SoundThreads.push_back(entry);
                owner->TickSounds();
            }
        }
    }

    // TS1: animation time properties mount/unmount authored accessories.
    // Both pinned FreeSO consumers retain the literal name even without a
    // world renderer; the existing appearance resolver owns .apr/case lookup.
    auto dress = get("dress");
    if (dress != nullptr) {
        avatar->BoundAppearances.insert(*dress);
        if (UseWorld && avatar->Avatar != nullptr) {
            auto apr = FSO::Content::Content::Get()->AvatarAppearances->Get(*dress + ".apr");
            if (apr != nullptr) avatar->Avatar->AddAccessory(apr);
        }
    }
    auto undress = get("undress");
    if (undress != nullptr) {
        avatar->BoundAppearances.erase(*undress);
        if (UseWorld && avatar->Avatar != nullptr) {
            auto apr = FSO::Content::Content::Get()->AvatarAppearances->Get(*undress + ".apr");
            if (apr != nullptr) avatar->Avatar->RemoveAccessory(apr);
        }
    }

    };
    if (original) {
        //591301 consumes every authored key/value in order, including duplicate
        //xevt/hand/accessory keys. No temporary property lists are allocated.
        for (const auto& item : tp.Properties.Items)
            for (const auto& pair : item.KeyPairs) apply(&pair.first,&pair.second);
    } else apply(nullptr,nullptr);

}

void VMAvatar::SubmitHITVars(FSO::HIT::HITThread* thread) {
    if (thread == nullptr || thread->ObjectVar.empty()) return;
    // C#: thread.ObjectVar[12] = GetPersonData(VMPersonDataVariable.Gender);  (TSO's field numbering)
    // TS1(sims): The Sims' HIT code reads field 0 with getsrcdatafield and picks the male (0), female (1) or
    // child (anything else) hitlist (generic_fm_smartlists), so Simlish voices match the Sim.
    int16_t gender = GetPersonData(Model::VMPersonDataVariable::Gender);
    int field0 = (AvatarType == VMAvatarType::Child) ? 2 : (gender & 1);
    thread->ObjectVar[0] = field0;
    thread->ObjectVar[1] = GetPersonData(Model::VMPersonDataVariable::PersonsAge);
    thread->ObjectVar[12] = gender;
    SubmitSourceVars(thread, ObjectID);
    thread->WriteVar(2, field0); // arg2 = Gender (SimsGlobals.txt)
}

void VMAvatar::SubmitSourceVars(FSO::HIT::HITThread* thread, int16_t objectID) {
    if (thread == nullptr || thread->ObjectVar.empty()) return;
    // arg1 = Instance (SimsGlobals.txt). Offset so an actor's sequence group never equals GroupMusic (1),
    // GroupDialogMain (2) or GroupDialogOverlay (3).
    thread->WriteVar(1, 0x1000 + objectID);
}

void VMAvatar::Tick() {
    if (TS1PortableModelPose) TS1PortableModelPose->Published = false;
    if (TS1VisualPassBaseValid && UseWorld && WorldUI) WorldUI->Position = TS1VisualPassBase;
    TS1VisualPassBaseValid = false;
    if (Thread && Thread->Context) Thread->Context->ObserveVisualActor(this);
    Velocity = st::Vector3(0, 0, 0);
    VMEntity::Tick();
    PublishOriginalAvatarMaterialFlags(*this);

    if (m_Message != "") {
        if (MessageTimeout-- > 0) {
            if (MessageTimeout == 0) {
                SetPersonData(VMPersonDataVariable::ChatBaloonOn, 0);
                m_Message = "";
            }
        }
    }

    if (Thread != nullptr && Thread->ThreadBreak == Engine::VMThreadBreakMode::Pause) return;

    //Online job status has no source45cdf8 producer: raw TS1 PD98 must
    //remain authored state, including the immediate fresh-person Tick(0).
    if ((!Thread || !Thread->Context->VM->TS1) && PersonData[(int)VMPersonDataVariable::OnlineJobStatusFlags] == 0)
        PersonData[(int)VMPersonDataVariable::OnlineJobStatusFlags] = 1;
    if (Thread != nullptr) {
        MotiveDecay->Tick(this, Thread->Context);
        SetPersonData(VMPersonDataVariable::OnlineJobGrade, std::max((int16_t)0, Thread->Context->VM->GetGlobalValue(11))); //force job grade to what we expect
        // TS1 scripts deliberately move Sims out of world for work, travel and
        // service departure. Only the online-game recovery may place them at
        // the mailbox; doing that in TS1 undoes the authored departure.
        if (!Thread->Context->VM->TS1 && Position() == LotTilePos::OUT_OF_WORLD) {
            // Online-game recovery.
            VMEntity* mailbox = nullptr;
            for (auto x : Thread->Context->VM->Entities) {
                if (x->Object->OBJ->GUID == 0xEF121974 || x->Object->OBJ->GUID == 0x1D95C9B0) { mailbox = x; break; }
            }
#ifdef ST_HAVE_FINDLOCATIONFOR
            if (mailbox != nullptr) Primitives::VMFindLocationFor::FindLocationFor(this, mailbox, Thread->Context);
#else
            (void)mailbox; // primitives/VMFindLocationFor not translated yet
#endif
        }
    }

    VMAvatar* avatar = this;
    if (Thread && Thread->Context->VM->TS1 && !TS1ExternalAnimationClock) {
        UpdateTS1CarryAnimation();
        UpdateTS1BackgroundAnimation();
        UpdateTS1ModelMotion();
    }
    if (Thread && Thread->Context->VM->TS1 && !TS1ExternalAnimationClock) {
        int modelState = TS1AnimationController.OriginalLifecycle
            ? (TS1ModelMotion.Kind == Engine::Routing::TS1MotionKind::None
                ? TS1AnimationController.ModelState : TS1ModelMotion.ModelState)
            : (CurrentAnimationState() && CurrentAnimationState()->TS1ScriptAnimation ? 0 : 3);
        // A pending route can wait below the script that gets the Sim out of
        // a chair. The original model uses that script's state for its rate.
        const bool scriptedMotion = TS1AnimationController.OriginalLifecycle &&
            TS1AnimationController.ScriptActive && modelState == 0;
        if (TS1ModelMotion.Kind == Engine::Routing::TS1MotionKind::None && !scriptedMotion) {
            for (auto frame = Thread->Stack.rbegin(); frame != Thread->Stack.rend(); ++frame) {
                if (auto* route = dynamic_cast<Engine::VMRoutingFrame*>(frame->get());
                    route && route->UsesTS1SourceLocomotion()) {
                    modelState = route->TS1MotionModelState();
                    break;
                }
            }
        }
        UpdateTS1MotionRate(modelState);
        if (modelState == 0 && TS1HurryableAnimation && CurrentAnimationState() && CurrentAnimationState()->TS1Clock)
            CurrentAnimationState()->Speed = TS1MotionRate;
    }
    AdvanceAnimations();

    if (!UsesOriginalHeadSeek()) UpdateHeadSeek();

    if (avatar->CarryAnimationState != nullptr && !avatar->CarryAnimationState->TS1Clock) {
        auto& carry = avatar->CarryAnimationState;
        FSO::Vitaboy::Animator::RenderFrame(avatar->Avatar.get(), carry->Anim, int(carry->CurrentFrame), 0.f, 1.f);
    }

    if (Thread && Thread->Context->VM->TS1) {
        // Original SAnimator update precedes room assignment and ordered deltas.
        if (GetValue(VMStackObjectVariable::Room) != -5 &&
            Thread->Context->GetEnvironmentRoomAt(Position()) != -5)
            SetMotiveDataFloat(VMMotive::Room, Thread->Context->GetEnvironmentScore(Position()));
        for (const auto& change : TS1MotiveChanges) change.Tick(this);
    } else {
        for (auto& change : MotiveChanges) change.Tick(this);
    }

    // Native VM.Update publishes this full-tick pose directly to Draw. Apply
    // only the overlay here: FractionalAnim also interpolates world position.
    PublishAnimationPose(0.f, true);

    PersonData[(int)VMPersonDataVariable::TickCounter]++;
    if (KillTimeout > -1) {
        if (++KillTimeout > FORCE_DELETE_TIMEOUT) Delete(true, Thread->Context);
        else {
            SetPersonData(VMPersonDataVariable::RenderDisplayFlags, 1);
            SetValue(VMStackObjectVariable::Hidden, (int16_t)((KillTimeout % 30) / 15));
            if (Thread->BlockingState != nullptr) Thread->BlockingState->WaitTime = std::max<int32_t>(Thread->BlockingState->WaitTime, 1000000); //make most things time out
            UserLeaveLot(); //keep forcing
        }
    }
}

int32_t VMAvatar::TS1AnimationTimestamp() const {
    const uint32_t counter = Thread && Thread->Context && Thread->Context->Clock
        ? uint32_t(Thread->Context->Clock->Ticks) : 0;
    const uint32_t bits = counter * (TS1RawAnimationClock ? 42u : 50u);
    return bits <= 0x7fffffffu ? int32_t(bits) : int32_t(int64_t(bits) - 0x100000000LL);
}

void VMAvatar::UpdateTS1MotionRate(int modelState) {
    if (!Thread || !Thread->Context || !Thread->Context->Clock || !Thread->Context->VM->TS1) return;
    const auto tick = Thread->Context->Clock->Ticks;
    if (TS1MotionRateTick == tick) return;
    TS1MotionRateTick = tick;
    TS1MotionRate = Engine::Routing::TS1AdvanceMotionRate(TS1MotionRate,
        Engine::Routing::TS1TargetMotionRate(GetValue(Model::VMStackObjectVariable::WalkStyle),
            modelState, GetPersonData(Model::VMPersonDataVariable::Gender)));
}

void VMAvatar::StartTS1Animation(const std::shared_ptr<VMAnimationState>& state, float rate) {
    if (state && !TS1ExternalAnimationClock && Thread && Thread->Context && Thread->Context->VM->TS1)
        state->StartTS1Clock(TS1AnimationTimestamp(), rate);
}

void VMAvatar::StartTS1ForegroundAnimation(const std::shared_ptr<VMAnimationState>& state, float rate) {
    StartTS1Animation(state, rate);
    Animations.push_back(state);

    // A turn or stop leaves a transfer for the next foreground instance.
    // Starting a posture or carry animation leaves the transfer pending.
    auto& controller = TS1AnimationController;
    if (state->TS1Clock && controller.OriginalLifecycle && controller.MotionForegroundTransfer) {
        controller.MotionForegroundTransfer = 0;
        state->TS1CompositionPriority += 5;
        state->TS1RootTranslationMode = 0;
        state->TS1RootRotationMode = 0;
    }
}

void VMAvatar::UpdateTS1BackgroundAnimation() {
    // DVD590434 runs before the model state machine. Its posture loop is
    // independent of scripted foreground and must not hold up a motion request.
    const auto posture = GetPersonData(VMPersonDataVariable::Posture);
    if (TS1BackgroundPosture != posture) TS1BackgroundAnimationState.reset();
    if (!Object || !Object->OBJ || (Object->OBJ->TS1ModelFlags & 4) ||
        (TS1BackgroundAnimationState && GetPersonData(VMPersonDataVariable::Gender) <= 1)) return;
    TS1BackgroundPosture = posture;
    const int code = TS1PostureAnimationCode(posture);
    auto content = FSO::Content::Content::Get();
    if (code < 0 || size_t(code) >= WalkAnimations.size() || WalkAnimations[code].empty() ||
        !content || !content->AvatarAnimations) return;
    auto animation = content->AvatarAnimations->Get(WalkAnimations[code] + ".anim");
    if (!animation) return;
    auto state = std::make_shared<VMAnimationState>(animation, false);
    state->TS1CompositionPriority = -10;
    state->Loop = true;
    StartTS1Animation(state);
    TS1BackgroundAnimationState = std::move(state);
}

static void RenderLegacyAnimationEndPose(FSO::Vitaboy::Avatar* avatar, const Model::VMAnimationState& state,
                                         float totalWeight) {
    const float frame = state.BoundTS1PoseFrame(state.CurrentFrame);
    FSO::Vitaboy::Animator::RenderFrame(avatar, state.Anim, int(frame), std::fmod(frame, 1.f),
        state.Weight / totalWeight);
}

bool VMAvatar::CanApplyTS1LegacyTerminalPose(bool fractional) const {
    if (!TS1LegacyTerminalPose || !Thread || !Thread->Context ||
        !Thread->Context->VM->TS1 || TS1ExternalAnimationClock ||
        TS1AnimationController.OriginalLifecycle || !Animations.empty() ||
        TS1ModelMotion.Kind != Engine::Routing::TS1MotionKind::None)
        return false;
    const auto posture = PersonData[int(VMPersonDataVariable::Posture)];
    if (posture != TS1LegacyTerminalPosture) return false;
    if (posture == 0) return true;
    if (posture != 1) return false;

    // The DVD holds the seated foreground for the two model updates after
    // completion. Fractional drawing sees the counter after publication.
    const auto elapsed = Thread->Context->Clock->Ticks - TS1LegacyTerminalTick;
    return elapsed >= 0 && elapsed < (fractional ? 3 : 2);
}

const Model::VMAnimationState* VMAvatar::TS1ContainedTerminalPoseForSave() const {
    if (!Container || !CanApplyTS1LegacyTerminalPose(true) ||
        PersonData[int(VMPersonDataVariable::Posture)] != 0)
        return nullptr;
    const auto action = Thread->ActiveAction();
    return action && action->Mode == Engine::VMQueueMode::Normal &&
        action->Callee == Container && action->ActionRoutine && action->InteractionNumber >= 0
        ? TS1LegacyTerminalPose.get() : nullptr;
}

void VMAvatar::ApplyTS1LegacyTerminalPose(float totalWeight) {
    if (!TS1LegacyTerminalPose) return;
    const auto& state = *TS1LegacyTerminalPose;
    if (state.TS1Clock) {
        const float pose = state.TS1PoseFrame();
        FSO::Vitaboy::Animator::RenderFrameTS1(Avatar.get(), state.Anim, int(pose),
            std::fmod(pose, 1.f), state.Weight, false, state.TS1RootTranslationMode, state.TS1RootRotationMode);
    } else {
        RenderLegacyAnimationEndPose(Avatar.get(), state, totalWeight + state.Weight);
    }
}

void VMAvatar::QueueClassicTS1PoseEvents() {
    CollectTS1PoseEvents(nullptr);
    TS1AnimationController.ClassicPoseEventsPending = !TS1AnimationController.Events.empty();
}

void VMAvatar::RestoreTS1PoseEvents(const std::array<std::string_view, 3>& savedChannels) {
    // An exact native FIFO can contain callbacks from a previous sample or
    // two identical values from different bindings. Preserve its order.
    const auto hasPending = [](const auto& channel) {
        return channel && !channel->EventQueue.empty();
    };
    if (!TS1AnimationController.Events.empty() || TS1AnimationController.ClassicPoseEventsPending ||
        hasPending(TS1BackgroundAnimationState) || hasPending(CarryAnimationState) ||
        std::any_of(Animations.begin(), Animations.end(), hasPending)) return;
    CollectTS1PoseEvents(&savedChannels);
}

void VMAvatar::CollectTS1PoseEvents(const std::array<std::string_view, 3>* savedChannels) {
    const TS1AnimationChannelOrder order(*this, true);
    // The native save restores both the item in hand and the foreground's
    // consumed callbacks. Replaying the foreground can repeat the operation
    // that put the item there, while future callbacks still use its cursors.
    const bool keepForegroundHistory = savedChannels && GetSlot(0);
    for (size_t i = 0; i < order.count; ++i) {
        const auto channel = order.data[i];
        if (keepForegroundHistory && channel >= 0 && channel < int64_t(Animations.size()))
            continue;
        auto state = channel == -1 ? TS1BackgroundAnimationState.get()
            : channel == int64_t(Animations.size()) ? CarryAnimationState.get()
            : Animations[size_t(channel)].get();
        if (!state || state->TimePropertyLists.empty()) continue;
        auto previous = state->TS1BindingPreviousEventTime;
        if (savedChannels) {
            const auto recorded = (*savedChannels)[channel == -1 ? 0 :
                channel == int64_t(Animations.size()) ? 2 : 1];
            const auto nameEnd = recorded.find(';');
            if (nameEnd == std::string_view::npos || !state->TS1Clock || !state->Anim ||
                recorded.substr(0, nameEnd) != state->Anim->Name) continue;
            // The loaded DVD model creates fresh binding cursors and samples
            // them at the saved pose before the first script sweep.
            std::fill(state->TS1BindingEventCursors.begin(), state->TS1BindingEventCursors.end(), 0);
            previous = 0;
        }
        const auto time = state->TS1EventTime();
        DispatchTS1AnimationEvents(state, previous, time, false, &TS1AnimationController.Events);
        state->TS1BindingPreviousEventTime = time;
    }
}

void VMAvatar::AdvanceAnimations(bool allowSound) {
    AdvanceAnimationChannels(allowSound, false);
}

void VMAvatar::SampleTS1AnimationPose() {
    if (!Avatar || TS1ExternalAnimationClock) return;
    // The lot view can sample the source clock without running the person's
    // update. There is no elapsed legacy frame or locomotion step.
    AdvanceAnimationChannels(true, true);
    PublishAnimationPose(Avatar->HeadSeek.last_fraction, true);
}

bool VMAvatar::DeferPortableModelPose() {
    return PortableModelDeferred && Avatar && UsesOriginalHeadSeek() &&
        TS1AnimationController.OriginalLifecycle && !TS1LegacyTerminalPose &&
        !(GetPersonData(VMPersonDataVariable::HeadSeekState) & 1) &&
        Avatar->TS1HeadSeek.Yaw == 0.f &&
        std::none_of(Contained.begin(), Contained.end(), [](const auto* child) { return child != nullptr; });
}

void VMAvatar::MarkPortableModelPoseDirty() {
    PortableModelPoseDirty = true;
    if (TS1PortableModelPose) {
        TS1PortableModelPose->Valid = false;
        TS1PortableModelPose->Published = false;
    }
}

void VMAvatar::EnsurePortableModelPoseCurrent() {
    if (!PortableModelPoseDirty) return;
    PortableModelDeferred = false;
    if (Avatar && !Dead) {
        // Apply the latest logical channels, without advancing their events
        // or the world's interpolated position.
        RenderFractionalPose(Avatar->HeadSeek.last_fraction);
        ++FSO::Common::TS1ModelPosePolicy::Counters.OffscreenOnDemand;
    }
    PortableModelPoseDirty = false;
}

static void RenderTS1StatePose(VMAvatar& actor, Model::VMAnimationState& state,
                              int32_t frame, float fraction, float weight) {
    namespace policy = FSO::Common::TS1AnimationBindingPolicy;
    if (actor.DeferPortableModelPose()) {
        actor.MarkPortableModelPoseDirty();
        ++FSO::Common::TS1ModelPosePolicy::Counters.OffscreenChannels;
        return;
    }
    if (policy::Enabled) {
        // Do not populate or mutate the event cache from visual sampling.
        // The ordinary event path resolves it and SetAvatarType/StartTS1Clock
        // invalidate it. A new or unmatched channel still uses name lookup.
        auto* skeleton = actor.Avatar ? actor.Avatar->Skeleton : nullptr;
        if (skeleton && state.Anim && state.TS1BindingSkeleton == skeleton &&
            state.TS1BindingAnimation == state.Anim &&
            state.TS1BindingBones.size() == state.Anim->Motions.size()) {
            if (policy::Verify) {
                for (size_t i = 0; i < state.Anim->Motions.size(); ++i)
                    if (state.TS1BindingBones[i] != skeleton->GetBone(state.Anim->Motions[i].BoneName))
                        throw std::runtime_error("Cached TS1 pose binding differs from the live skeleton");
            }
            ++policy::Counters.BoundPoses;
            FSO::Vitaboy::Animator::RenderFrameTS1Bound(actor.Avatar.get(), state.Anim,
                state.TS1BindingBones, frame, fraction, weight, state.Loop,
                state.TS1RootTranslationMode, state.TS1RootRotationMode);
            return;
        }
        ++policy::Counters.FallbackPoses;
    }
    FSO::Vitaboy::Animator::RenderFrameTS1(actor.Avatar.get(), state.Anim, frame, fraction,
        weight, state.Loop, state.TS1RootTranslationMode, state.TS1RootRotationMode);
}

void VMAvatar::AdvanceAnimationChannels(bool allowSound, bool sourceClockOnly) {
    //animation update for avatars
    VMAvatar* avatar = this;
    const bool holdLegacyEnd = Thread && Thread->Context && Thread->Context->VM->TS1 &&
        !TS1ExternalAnimationClock;
    if (!sourceClockOnly && TS1LegacyTerminalPose && !CanApplyTS1LegacyTerminalPose(false))
        TS1LegacyTerminalPose.reset();
    auto* stamp = TS1PortableModelPose.get();
    if (stamp) stamp->Begin(Avatar ? Avatar->Skeleton : nullptr,
        UsesOriginalHeadSeek() && TS1AnimationController.OriginalLifecycle && !TS1LegacyTerminalPose);
    const uint64_t stampGeneration = stamp ? stamp->Generation : 0;
    float totalWeight = 0.0f;
    const TS1AnimationChannelOrder order(*this);
    for (size_t i=0;i<order.count;++i) {
        const auto channel=order.data[i];
        const bool background = channel == -1;
        const bool carry = channel == int64_t(Animations.size());
        if (carry && (!sourceClockOnly || CanApplyTS1LegacyTerminalPose(true)))
            ApplyTS1LegacyTerminalPose(totalWeight);
        auto state = background ? TS1BackgroundAnimationState.get()
            : carry ? CarryAnimationState.get() : Animations[size_t(channel)].get();
        if (!state || (!state->TS1Clock && (sourceClockOnly || carry || background))) continue;
        if (carry || background) totalWeight = 1.f;
        else totalWeight += state->Weight;
        if (state->TS1Clock) {
            const bool original=Thread && Thread->Context && Thread->Context->VM->TS1 &&
                !TS1ExternalAnimationClock && TS1AnimationController.OriginalLifecycle;
            if (original && (!PrepareTS1AnimationBindings(*state) || state->Anim->NumFrames()==0)) {
                //597c54 samples the clock but skips phase and event history
                // when none of the resource's bones bind to this skeleton.
                state->TS1Timestamp=TS1AnimationTimestamp();
                continue;
            }
            if (original || !state->EndReached || state->Loop) {
                const int32_t previousEventTime = original ? state->TS1BindingPreviousEventTime : state->TS1EventTime();
                state->AdvanceTS1Clock(TS1AnimationTimestamp());
                if (original && state->EndReached && !state->Loop) state->Speed=0;
                if (!sourceClockOnly && !carry && channel == 0 && TS1ModelMotion.BlendActive
                    && TS1ModelMotion.ForegroundAnimation == state->Anim->Name)
                    state->Weight = Engine::Routing::TS1AdvanceStopBlend(TS1ModelMotion, TS1AnimationTimestamp());
                const int32_t eventTime = state->TS1EventTime();
                const bool eventWrap = state->PlayingBackwards ? eventTime > previousEventTime : eventTime < previousEventTime;
                auto& props = state->TimePropertyLists;
                auto dispatch = [&](size_t index) {
                    // The source advances its cursor over invalid property
                    // times too, but only calls back inside the authored clip.
                    const auto id = props[index].ID;
                    if (id <= uint32_t(INT32_MAX) && double(id) <= std::trunc(double(state->Anim->Duration)))
                        HandleTimePropsEvent(props[index], allowSound, state);
                };
                auto emit = [&](int32_t limit, bool toEnd) {
                    auto& cursor = state->TS1EventCursor;
                    if (state->PlayingBackwards) {
                        while (cursor >= 0 && (toEnd || int64_t(props[size_t(cursor)].ID) >= limit))
                            dispatch(size_t(cursor--));
                    } else {
                        while (cursor < int32_t(props.size()) && (toEnd || int64_t(props[size_t(cursor)].ID) <= limit))
                            dispatch(size_t(cursor++));
                    }
                };
                if (TS1AnimationController.OriginalLifecycle) {
                    DispatchTS1AnimationEvents(state,previousEventTime,eventTime,allowSound);
                    state->TS1BindingPreviousEventTime=eventTime;
                } else if (state->Weight > 0.f && state->Anim->NumFrames() != 0 && !state->Anim->Motions.empty()) {
                    if (eventWrap) {
                        emit(0, true);
                        state->TS1EventCursor = state->PlayingBackwards ? int32_t(props.size()) - 1 : 0;
                    }
                    emit(eventTime, false);
                }
            } else if (!sourceClockOnly && !carry && channel == 0 && TS1ModelMotion.BlendActive
                && TS1ModelMotion.ForegroundAnimation == state->Anim->Name) {
                state->Weight = Engine::Routing::TS1AdvanceStopBlend(TS1ModelMotion, TS1AnimationTimestamp());
            }
            const float poseFrame = state->TS1PoseFrame();
            const float subframe = state->TS1InterpolatePose ? std::fmod(poseFrame, 1.f) : -1.f;
            const float weight = carry || background ? 1.f : state->Weight;
            RenderTS1StatePose(*this, *state, int(poseFrame), subframe, weight);
            if (stamp) {
                if (stamp->Generation != stampGeneration || !state->Anim || !state->Anim->KeyframesLoaded())
                    stamp->Valid = false;
                else stamp->Record(PortableModelPoseStamp::Input(*state, int(poseFrame), subframe, weight));
            }
            continue;
        }
        if (stamp) stamp->Valid = false;
        if (state->EndReached) {
            // Older native saves may have a legacy frame counter even in TS1.
            // Hold its saved pose over the background until the action replaces it.
            if (holdLegacyEnd && !state->Loop && state->Weight != 0)
                RenderLegacyAnimationEndPose(avatar->Avatar.get(), *state, totalWeight);
        } else if (state->Weight != 0) {
            if (state->PlayingBackwards) state->CurrentFrame -= state->Speed;
            else state->CurrentFrame += state->Speed;
            auto currentFrame = state->CurrentFrame;
            auto currentTime = currentFrame * 33.33f;
            auto& timeProps = state->TimePropertyLists;
            if (!state->PlayingBackwards) {
                for (int i = 0; i < (int)timeProps.size(); i++) {
                    auto tp = timeProps[i];
                    if (tp.ID > currentTime) {
                        break;
                    }

                    timeProps.erase(timeProps.begin());
                    i--;

                    HandleTimePropsEvent(tp, allowSound);
                }
            } else {
                for (int i = (int)timeProps.size() - 1; i >= 0; i--) {
                    auto tp = timeProps[i];
                    if (tp.ID < currentTime) {
                        break;
                    }

                    timeProps.pop_back();
                    HandleTimePropsEvent(tp, allowSound);
                }
            }

            auto status = FSO::Vitaboy::Animator::RenderFrame(avatar->Avatar.get(), state->Anim, (int)state->CurrentFrame, std::fmod(state->CurrentFrame, 1.0f), state->Weight / totalWeight);
            if (status != FSO::Vitaboy::AnimationStatus::IN_PROGRESS) {
                if (state->Loop) {
                    if (state->PlayingBackwards) state->CurrentFrame += state->Anim->NumFrames();
                    else state->CurrentFrame -= state->Anim->NumFrames();
                }
                else
                    state->EndReached = true;
            }
        }
    }
    if (stamp && stamp->Generation != stampGeneration) stamp->Valid = false;
}

void VMAvatar::UserLeaveLot() {
    // STUB(3ds): Thread.Context.VM.EODHost.ForceDisconnect(this) — no EOD host.
    for (size_t i = 0; i < Thread->Queue.size(); i++) {
        auto& x = Thread->Queue[i];
        if (x->ActionRoutine != nullptr && x->ActionRoutine->ID == LEAVE_LOT_TREE && (int)i <= Thread->ActiveQueueBlock + 1) return; //we're already leaving
    }
    auto actions = Thread->Queue;
    for (auto& action : actions) {
        Thread->CancelAction(action->UID);
    }

    auto tree = GetBHAVWithOwner(LEAVE_LOT_TREE, Thread->Context);
    if (tree == nullptr) return;
    auto routine = Thread->Context->VM->Assemble(tree->bhav);

    auto action = std::make_shared<Engine::VMQueuedAction>();
    action->Callee = this;
    action->CodeOwner = tree->owner;
    action->ActionRoutine = routine;
    action->Name = "Leave Lot";
    action->StackObject = this;
    action->Args.assign(4, 0);
    action->InteractionNumber = -1;
    action->Priority = INT16_MAX;
    action->Flags = TTABFlags::Leapfrog | TTABFlags::MustRun;
    Thread->EnqueueAction(action);
    if (KillTimeout == -1) KillTimeout = 0;
}

void VMAvatar::UpdateHeadSeek() {
    if (!Avatar || !Thread) return;
    auto& seek = PersonData[(int)VMPersonDataVariable::HeadSeekState];
    if (seek <= 0 || seek >= 8) return;
    auto target = Thread->Context->VM->GetObjectById(PersonData[(int)VMPersonDataVariable::HeadSeekObject]);
    std::optional<odh::HeadSeekQuaternion> visual;
    if (seek == 1 && target && UseWorld) {
        Avatar->HeadSeekPoseValid = false;
        if (WorldUI && target->WorldUI) if (auto lookedAt = target->WorldUI->GetLookTarget()) {
            const auto p = WorldUI->DrawPosition();
            auto difference = (*lookedAt - st::Vector3(p.X,p.Z,p.Y))*3.f;
            difference.Y -= 1.f;
            if (auto q = FSO::Vitaboy::Animator::CalculateHeadSeek(Avatar.get(),difference,RadianDirection())) {
                visual = odh::HeadSeekQuaternion{q->X,q->Y,q->Z,q->W};
                Avatar->HeadSeekPoseValid = true;
            }
        }
    }
    // Pure value service only: no previous Playback/World/VM is linked.
    odh::step_head_seek(Avatar->HeadSeek,seek,
        PersonData[(int)VMPersonDataVariable::HeadSeekTimeout],
        PersonData[(int)VMPersonDataVariable::HeadSeekFinishAction],target != nullptr,visual);
}

void VMAvatar::ApplyHeadSeek(float fraction) {
    if (!Avatar || Avatar->HeadSeek.weight <= 0) return;
    auto& head = Avatar->HeadSeek;
    odh::slide_head_seek(head,fraction-head.last_fraction);
    head.last_fraction = fraction;
    const float effect = PersonData[(int)VMPersonDataVariable::HeadSeekState] == 4 ? -fraction : fraction;
    if (Avatar->HeadSeekPoseValid) FSO::Vitaboy::Animator::ApplyHeadSeek(Avatar.get(),
        FSO::Vitaboy::Quaternion(head.current[0],head.current[1],head.current[2],head.current[3]),
        std::min(1.f,(head.weight+effect)/15.f));
}

bool VMAvatar::UsesOriginalHeadSeek() const {
    return Thread && Thread->Context && Thread->Context->VM->TS1 &&
        !TS1ExternalAnimationClock;
}

void VMAvatar::PublishAnimationPose(float fraction, bool sampleModel) {
    using namespace FSO::Vitaboy;
    if (!UsesOriginalHeadSeek()) {
        ApplyHeadSeek(fraction);
        Avatar->ReloadSkeleton();
        PortableModelPoseDirty = false;
        return;
    }

    auto& look = Avatar->TS1HeadSeek;
    auto& state = PersonData[int(VMPersonDataVariable::HeadSeekState)];
    const auto timestamp = TS1AnimationTimestamp();
    const bool advance = sampleModel && (!look.Sampled || look.Timestamp != timestamp);
    if (advance) {
        look.Timestamp = timestamp;
        look.Sampled = true;
        auto& timeout = PersonData[int(VMPersonDataVariable::HeadSeekTimeout)];
        if (timeout > 0 && --timeout == 0) state = 8;
        if (state & 1) {
            float delta = look.HeadDirection - look.TargetDirection;
            if (delta < -4.f) delta += 8.f;
            if (delta >= 4.f) delta -= 8.f;
            const float yaw = look.Yaw + std::clamp(delta, -.2f, .2f);
            look.Yaw = std::clamp(yaw, -1.5f, 1.5f);
            if (look.Yaw != yaw) {
                const auto limit = PersonData[int(VMPersonDataVariable::HeadSeekLimitAction)];
                if (limit == 0) state = 5;
                if (limit == 1) state = 4;
            }
        } else {
            look.Yaw = float(look.Yaw * .8);
        }
        if (std::abs(look.Yaw) < .01f) look.Yaw = 0.f;
    }

    const bool acquire = sampleModel && (state & 1);
    auto* head = (look.Yaw != 0.f || acquire) && Avatar->Skeleton
        ? Avatar->Skeleton->GetBone("HEAD") : nullptr;
    const auto base = head ? head->Rotation : Quaternion::Identity();
    constexpr float radiansPerOctant = float(M_PI / 4.0);
    const bool poseHead = head && look.Yaw != 0.f;
    if (poseHead) {
        const float length = std::sqrt(base.X*base.X + base.Y*base.Y + base.Z*base.Z + base.W*base.W);
        const auto q = length > 0.f ? Quaternion(base.X/length, base.Y/length, base.Z/length, base.W/length)
                                     : Quaternion::Identity();
        const auto basis = Matrix::CreateFromQuaternion(q);
        const float baseAngle = std::atan2(-basis.M23, basis.M22);
        float correction = look.Yaw * radiansPerOctant;
        const float requested = baseAngle + correction;
        if (requested < -1.2f || requested > 1.2f)
            correction = std::clamp(requested, -1.2f, 1.2f) - baseAngle;
        const float sine = std::sin(-.5f * correction), cosine = std::cos(.5f * correction);
        head->Rotation = Quaternion(q.X*cosine + q.W*sine, q.Y*cosine + q.Z*sine,
                                    q.Z*cosine - q.Y*sine, q.W*cosine - q.X*sine);
    }
    const auto posedWorld = [](VMAvatar& sim, const Bone& bone) {
        const auto* avatar = sim.AvaUI();
        // Another Sim may still have the previous frame's interpolated position.
        const auto position = sim.TS1VisualPassBaseValid ? sim.TS1VisualPassBase : avatar->Position;
        const auto origin = WorldCamera::GetWorldFromTile(avatar->DrawPositionAt(position));
        return bone.AbsoluteMatrix * Matrix::CreateRotationY(float(M_PI - sim.RadianDirection())) *
            Matrix::CreateTranslation(origin);
    };
    if (!acquire && !poseHead && DeferPortableModelPose()) {
        MarkPortableModelPoseDirty();
        ++FSO::Common::TS1ModelPosePolicy::Counters.OffscreenPalettes;
        return;
    }
    Avatar->ReloadSkeleton();
    PortableModelPoseDirty = false;
    if (sampleModel && TS1PortableModelPose) {
        TS1PortableModelPose->Published = TS1PortableModelPose->Valid &&
            !poseHead && TS1PortableModelPose->Skeleton == Avatar->Skeleton;
    }
    const bool sampleWorld = acquire && head && UseWorld && WorldUI;
    const auto headWorld = sampleWorld ? posedWorld(*this, *head) : Matrix::Identity();
    if (poseHead) {
        // The draw palette keeps the look. Restore the animated head and
        // its transforms before another Sim queries this skeleton.
        head->Rotation = base;
        const auto* parent = Avatar->Skeleton->GetBone(head->ParentName);
        Avatar->Skeleton->ComputeBonePositions(head, parent ? parent->AbsoluteMatrix : Matrix::Identity());
    }

    if (acquire && head) {
        auto& targetID = PersonData[int(VMPersonDataVariable::HeadSeekObject)];
        auto* target = targetID ? Thread->Context->VM->GetObjectById(targetID) : nullptr;
        // Top and its forward marker are attached to HEAD. For a prop the
        // reference bearing uses the horizontal logical position.
        const Vector3 topOffset(-.8f, 0, 0);
        if (auto* person = sampleWorld ? dynamic_cast<VMAvatar*>(target) : nullptr) {
            if (person != this) person->EnsurePortableModelPoseCurrent();
            const auto* targetHead = person->Avatar && person->Avatar->Skeleton
                ? person->Avatar->Skeleton->GetBone("HEAD") : nullptr;
            if (targetHead && person->WorldUI) look.Target = Transform(topOffset, posedWorld(*person, *targetHead));
        } else if (sampleWorld && target) {
            const auto position = target->Position();
            look.Target = Vector3(position.x * (3.f / 16.f), 0, position.y * (3.f / 16.f));
        }
        if (targetID && (!target || target->Position().Level != Position().Level)) {
            targetID = 0;
            state = 16;
        }
        if (!sampleWorld) return;
        const auto eye = Transform(topOffset, headWorld);
        const auto updateDirection = [eye](const Vector3& point, float& bearing) {
            const auto offset = point - eye;
            if (offset.X == 0 && offset.Z == 0) return;
            bearing = std::atan2(offset.X, -offset.Z) / radiansPerOctant;
            if (bearing < 0.f) bearing += 8.f;
        };
        updateDirection(Transform(Vector3(-.8f, 0, 100.f), headWorld), look.HeadDirection);
        updateDirection(look.Target, look.TargetDirection);
    }
}

bool VMAvatar::CanReusePortableModelPose() const {
    const auto* stamp = TS1PortableModelPose.get();
    if (PortableModelPoseDirty || !stamp || !stamp->Valid || !stamp->Published || !Avatar ||
        !Avatar->Skeleton || Avatar->Skeleton->Bones.empty() ||
        stamp->Skeleton != Avatar->Skeleton || !UsesOriginalHeadSeek() ||
        !TS1AnimationController.OriginalLifecycle || TS1LegacyTerminalPose ||
        Avatar->TS1HeadSeek.Yaw != 0.f) return false;
    const TS1AnimationChannelOrder order(*this);
    size_t next = 0;
    for (size_t i = 0; i < order.count; ++i) {
        const auto channel = order.data[i];
        const bool carry = channel == int64_t(Animations.size());
        const auto* state = carry ? CarryAnimationState.get() :
            channel == -1 ? TS1BackgroundAnimationState.get() : Animations[size_t(channel)].get();
        if (!state) continue;
        if (!state->TS1Clock || next >= stamp->Count) return false;
        const float pose = state->TS1PoseFrame();
        const float subframe = state->TS1InterpolatePose ? std::fmod(pose, 1.f) : -1.f;
        const float weight = carry ? 1.f : state->Weight;
        if (!(stamp->Channels[next++] == PortableModelPoseStamp::Input(*state, int(pose), subframe, weight)))
            return false;
    }
    return next == stamp->Count;
}

// Independent host verification saves every local and absolute bone value,
// including the palette the renderer consumes. Never reached in production.
static std::vector<float> CaptureModelPose(FSO::Vitaboy::Avatar& avatar) {
    std::vector<float> result;
    const auto matrix = [&](const FSO::Vitaboy::Matrix& m) {
        const float values[] = {m.M11,m.M12,m.M13,m.M14,m.M21,m.M22,m.M23,m.M24,
            m.M31,m.M32,m.M33,m.M34,m.M41,m.M42,m.M43,m.M44};
        result.insert(result.end(), std::begin(values), std::end(values));
    };
    for (const auto& b : avatar.Skeleton->Bones) {
        const float values[] = {b->Translation.X,b->Translation.Y,b->Translation.Z,
            b->Rotation.X,b->Rotation.Y,b->Rotation.Z,b->Rotation.W,
            b->AbsolutePosition.X,b->AbsolutePosition.Y,b->AbsolutePosition.Z};
        result.insert(result.end(), std::begin(values), std::end(values));
        matrix(b->AbsoluteMatrix);
    }
    for (const auto& m : avatar.SkelBones()) matrix(m);
    return result;
}

void VMAvatar::RenderFractionalPose(float fraction) {
    auto avatar = this;
    const bool holdLegacyEnd = Thread && Thread->Context && Thread->Context->VM->TS1 &&
        !TS1ExternalAnimationClock;
    float totalWeight = 0.0f;
    const TS1AnimationChannelOrder order(*this);
    for (size_t i=0;i<order.count;++i) {
        const auto channel=order.data[i];
        if (channel==int64_t(Animations.size())) {
            if (CanApplyTS1LegacyTerminalPose(true)) ApplyTS1LegacyTerminalPose(totalWeight);
            const auto& carry=CarryAnimationState;
            if (!carry) continue;
            const float pose=carry->TS1Clock ? carry->TS1PoseFrame() : carry->CurrentFrame;
            if(carry->TS1Clock)RenderTS1StatePose(*this, *carry, int(pose),
                carry->TS1InterpolatePose ? std::fmod(pose,1.f) : -1.f, 1.f);
            else FSO::Vitaboy::Animator::RenderFrame(Avatar.get(),carry->Anim,int(pose),0.f,1.f);
            continue;
        }
        const auto& state=channel==-1 ? TS1BackgroundAnimationState : Animations[size_t(channel)];
        if (!state) continue;
        totalWeight += state->Weight;
        if (state->TS1Clock) {
            // The DVD redraws with the last published model timestamp. Its
            // sampled phase may lie between asset keys. The display fraction
            // still applies to the world position and the head-seek overlay.
            const float pose = state->TS1PoseFrame();
            // The foreground still owns its final pose until the simulation
            // replaces it. Reapply it after the posture loop on every draw.
            RenderTS1StatePose(*this, *state, int(pose),
                state->TS1InterpolatePose ? std::fmod(pose, 1.f) : -1.f, state->Weight);
            continue;
        }
        if (state->EndReached) {
            if (holdLegacyEnd && channel >= 0 && !state->Loop && state->Weight != 0)
                RenderLegacyAnimationEndPose(avatar->Avatar.get(), *state, totalWeight);
        } else {
            float visualFrame = state->CurrentFrame;
            if (state->PlayingBackwards) visualFrame -= state->Speed / 2;
            else visualFrame += state->Speed / 2;

            FSO::Vitaboy::Animator::RenderFrame(avatar->Avatar.get(), state->Anim, (int)visualFrame, std::fmod(visualFrame, 1.0f), state->Weight / totalWeight);
        }
    }
    PublishAnimationPose(fraction, false);
}

void VMAvatar::FractionalAnim(float fraction) {
    namespace policy = FSO::Common::TS1ModelPosePolicy;
    const bool reuse = policy::Enabled && CanReusePortableModelPose();
    if (reuse) {
        ++policy::Counters.Reused;
        if (policy::Verify) {
            const auto before = CaptureModelPose(*Avatar);
            RenderFractionalPose(fraction);
            const auto after = CaptureModelPose(*Avatar);
            if (before.size() != after.size() ||
                std::memcmp(before.data(), after.data(), before.size() * sizeof(float)) != 0)
                throw std::runtime_error("Identical model pose differs from full fractional sampling");
            ++policy::Counters.Verified;
        }
    } else {
        if (policy::Enabled) ++policy::Counters.Evaluated;
        RenderFractionalPose(fraction);
        // A nonmatching visual pass may have changed the local pose.
        if (TS1PortableModelPose) TS1PortableModelPose->Published = false;
    }
    if (Thread && Thread->Context && Thread->Context->VM->TS1) {
        if (!TS1VisualPassBaseValid) {
            TS1VisualPassBase = VisualPosition();
            TS1VisualPassBaseValid = true;
        }
        // Do not invalidate the anchor through the external position setter.
        if (UseWorld && WorldUI) WorldUI->Position = TS1VisualPassBase + fraction * Velocity;
    } else VisualPosition(VisualPosition() + fraction * Velocity);
}

int16_t VMAvatar::GetPersonData(VMPersonDataVariable variable) {
    if ((uint16_t)variable > 100) throw std::runtime_error("Person Data out of bounds!");
    switch (variable) {
        // TS1(sims): FreeSO — Priority is plain person data (set when an interaction starts/ends, read by the
        // queue). FreeSims mapped it onto Queue[0].Priority.
        case VMPersonDataVariable::IsHousemate: {
            auto level = ((TSOPlatform::VMTSOAvatarState*)TSOState())->Permissions;
            return (int16_t)((level >= TSOPlatform::VMTSOAvatarPermissions::BuildBuyRoommate) ? 2 : ((level >= TSOPlatform::VMTSOAvatarPermissions::Roommate) ? 1 : 0));
        }
        default: break;
    }
    return PersonData[(uint16_t)variable];
}

void VMAvatar::SetMotiveChange(VMMotive motive, int16_t perHourChange, int16_t maxValue) {
    if (Thread && Thread->Context->VM->TS1) {
        const int id = int(motive);
        if (!((id >= 5 && id <= 9) || id == 14 || id == 15))
            throw std::runtime_error("Set motive change: unsupported classic motive");
        TS1MotiveChanges.push_back({motive, float(perHourChange) * (1.0f / 1800.0f), float(maxValue)});
        return;
    }
    auto& temp = MotiveChanges[int(motive)];
    if (temp.Ticked) {
        temp.PerHourChange = perHourChange; temp.MaxValue = maxValue; temp.Ticked = false;
    }
}

void VMAvatar::RestoreTS1MotiveChanges(const std::vector<Model::VMTS1MotiveChange>& changes) {
    for (const auto& change : changes) {
        const int id = int(change.Motive);
        if (id < 0 || id >= 16 || !std::isfinite(change.TickDelta) || !std::isfinite(change.StopAt))
            throw std::runtime_error("Invalid classic motive change");
    }
    TS1MotiveChanges = changes;
}

Model::VMMotiveChange VMAvatar::GetMotiveChange(int index) const {
    const auto slot = size_t(index & 15);
    if (!Thread || !Thread->Context->VM->TS1) return MotiveChanges[slot];
    Model::VMMotiveChange result; result.Motive = VMMotive(slot);
    for (const auto& change : TS1MotiveChanges) if (size_t(change.Motive) == slot) {
        result.PerHourChange = int16_t(std::lround(std::clamp(double(change.TickDelta) * 1800.0, -32768.0, 32767.0)));
        result.MaxValue = int16_t(std::lround(std::clamp(double(change.StopAt), -32768.0, 32767.0)));
    }
    return result;
}

bool VMAvatar::HasMotiveChange(VMMotive motive) {
    if (Thread && Thread->Context->VM->TS1) {
        for (const auto& change : TS1MotiveChanges)
            if (change.Motive == motive && change.TickDelta != 0) return true;
        return false;
    }
    return MotiveChanges[int(motive)].PerHourChange != 0;
}

void VMAvatar::ClearMotiveChanges() {
    TS1MotiveChanges.clear();
    for (auto& change : MotiveChanges) change.Clear();
}

void VMAvatar::ShowMoneyHeadline(int32_t value) {
    if (value == 0 || !Thread || !Thread->Context || !Thread->Context->Clock || ActiveMoneyHeadline() != 0) return;
    MoneyHeadlineValue = value;
    MoneyHeadlineStartTick = Thread->Context->Clock->Ticks;
}

int32_t VMAvatar::ActiveMoneyHeadline() const {
    if (MoneyHeadlineValue == 0 || !Thread || !Thread->Context || !Thread->Context->Clock) return 0;
    const auto age = Thread->Context->Clock->Ticks - MoneyHeadlineStartTick;
    // A Sim's amount is visible for 100 simulation ticks, including across a pause.
    return age >= 0 && age < 100 ? MoneyHeadlineValue : 0;
}

bool VMAvatar::SetPersonData(VMPersonDataVariable variable, int16_t value) {
    if (variable == VMPersonDataVariable::Gender && Thread && Thread->Context &&
        PersonData[int(variable)] != value) Thread->Context->VisualLightingDirty = true;
    if ((uint16_t)variable > 100) throw std::runtime_error("Person Data out of bounds!");
    switch (variable) {
        case VMPersonDataVariable::Priority:
            // TS1(sims): FreeSO — stored person data; changing it re-evaluates the queue.
            if (Thread != nullptr) Thread->QueueDirty = true;
            break;
        case VMPersonDataVariable::CensorshipFlags: // TS1(sims): the mosaic over the Sim (World::DrawCensor)
            if (WorldUI != nullptr) {
                bool female = (GetPersonData(VMPersonDataVariable::Gender) & 1) != 0;
                AvaUI()->CensorFlags = female ? value : (value & ~2);
            }
            break;
        case VMPersonDataVariable::MoneyAmmountOverHead: // FreeSO
            if (value != -32768) ShowMoneyHeadline(value);
            break;
        case VMPersonDataVariable::RenderDisplayFlags:
            if (WorldUI != nullptr) AvaUI()->DisplayFlags = (FSO::LotView::Components::AvatarDisplayFlags)value;
            if(Thread && Thread->Context && Thread->Context->VM && !Thread->Context->VM->TS1) return true;
            break;
        default: break;
    }
    PersonData[(uint16_t)variable] = value;
    if(variable==VMPersonDataVariable::IsGhost || variable==VMPersonDataVariable::RenderDisplayFlags ||
       uint16_t(variable)==84) PublishOriginalAvatarMaterialFlags(*this);
    return true;
}

float VMAvatar::GetMotiveDataFloat(VMMotive variable) const {
    if (uint32_t(variable) >= MotiveData.size()) throw std::runtime_error("Motive Data out of bounds!");
    return MotiveData[size_t(variable)];
}

float VMAvatar::GetOldMotiveDataFloat(VMMotive variable) const {
    if (uint32_t(variable) >= OldMotiveData.size()) throw std::runtime_error("Motive Data out of bounds!");
    return OldMotiveData[size_t(variable)];
}

void VMAvatar::SetMotiveDataFloat(VMMotive variable, float value) {
    if (uint32_t(variable) >= MotiveData.size() || !std::isfinite(value))
        throw std::runtime_error("Invalid motive value");
    MotiveData[size_t(variable)] = value;
}

void VMAvatar::SnapshotMotiveData() { OldMotiveData = MotiveData; }

int16_t VMAvatar::GetMotiveData(VMMotive variable) {
    const auto value = GetMotiveDataFloat(variable);
    if (!std::isfinite(value) || value <= -32768.5f || value >= 32767.5f)
        throw std::runtime_error("Motive cannot be represented by a script integer");
    return int16_t(std::lround(value));
}

bool VMAvatar::SetMotiveData(VMMotive variable, int16_t value) {
    SetMotiveDataFloat(variable, float(value));
    return true;
}

std::string VMAvatar::ToString() {
    return Name();
}

std::unique_ptr<Routing::VMObstacle> VMAvatar::GetObstacle(const LotTilePos& pos, DirectionT dir) {
    if (!(Thread && Thread->Context && Thread->Context->VM && Thread->Context->VM->TS1))
        return std::make_unique<Routing::VMObstacle>(pos.x-3, pos.y-3, pos.x+3, pos.y+3);
    const auto bounds=GetTS1NumericFootprint(pos,dir);
    // Do not normalize: even zero-width and inverted numeric results are source state.
    auto result = std::make_unique<Routing::VMObstacle>();
    result->x1=bounds[0]; result->y1=bounds[1];
    result->x2=bounds[2]; result->y2=bounds[3];
    return result;
}

void VMAvatar::ClearTS1InteractionFootprint() {
    if (GetPersonData(Model::VMPersonDataVariable::FootprintExtension) != 0) {
        SetPersonData(Model::VMPersonDataVariable::FootprintExtension, 0);
        RefreshTS1Footprint();
    }
    SetPersonData(Model::VMPersonDataVariable::RouteFootprintMask, 0);
    SetPersonData(Model::VMPersonDataVariable::NonInterruptable, 0);
}

void VMAvatar::PositionChange(VMContext* context, bool noEntryPoint) {
    if (GhostImage) return;

    auto room = context->GetObjectRoom(this);
    SetRoom(room);

    for (auto child : Contained) if (child != nullptr) {
        context->UnregisterObjectPos(child);
        child->Position(Position());
        child->PositionChange(context, noEntryPoint);
    }

    context->RegisterObjectPos(this);
    if (context->VM->TS1 && !context->TS1HierarchyPublication)
        context->VM->RefreshTS1SelectionAttachment(this);
    if (Container != nullptr) {
        // DVD4333ef ->433ef5 commits the parent's coordinates and rebuilds
        // object+100..10c even while the actor has no independent occupancy.
        RefreshTS1Footprint();
        return;
    }
    if (Position() == LotTilePos::OUT_OF_WORLD) { RefreshTS1Footprint(); return; }

    VMEntity::PositionChange(context, noEntryPoint);
}

void VMAvatar::PrePositionChange(VMContext* context) {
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
    VMEntity::PrePositionChange(context);
}

// Begin Container SLOTs interface

int32_t VMAvatar::TotalSlots() {
    return (int32_t)Contained.size();
}

void VMAvatar::TS1PhysicalHandChanged(VMEntity* previous) {
    const bool original=TS1AnimationController.OriginalLifecycle && !TS1ExternalAnimationClock &&
        Thread && Thread->Context && Thread->Context->VM && Thread->Context->VM->TS1;
    if(original)return; // source model prepass owns custom/suppressed carry
    auto* current=GetSlot(0);
    if(previous && !current)CarryAnimationState=nullptr;
    else if(current && !CarryAnimationState) {
        auto content=FSO::Content::Content::Get();
        if(!content || !content->AvatarAnimations)return; // no model resources yet
        CarryAnimationState=std::make_shared<VMAnimationState>(content->AvatarAnimations->Get("a2o-rarm-carry-loop.anim"),false);
        StartTS1Animation(CarryAnimationState);
        if(CarryAnimationState->TS1Clock)CarryAnimationState->Loop=true;
    }
}

bool VMAvatar::PlaceInSlot(VMEntity* obj, int32_t slot, bool cleanOld, VMContext* context) {
    if (obj && (TS1BuildSalePending() || obj->TS1BuildSalePending())) return false;
    if (!obj || obj->Dead || obj == this || slot < 0 || slot >= TotalSlots()) return false;
    std::set<VMEntity*> ancestors;
    for (auto parent = this->Container; parent != nullptr; parent = parent->Container)
        if (parent == obj || !ancestors.insert(parent).second) return false;
    if (!cleanOld && obj->Container && (obj->Container != this || obj->ContainerSlot != slot)) return false;
    if(context && context->VM && context->VM->TS1 && !context->TS1HierarchyPublication &&
        !obj->GhostImage && !GhostImage) {
        auto* old=GetSlot(0);
        const auto request=context->TS1PhysicalRequest(obj,this,slot);
        context->TS1PreflightPhysicalPlacement(obj,request);
        if(cleanOld)obj->PrePositionChange(context);
        context->TS1CommitPhysicalPlacement(obj,request);
        if(slot==0)TS1PhysicalHandChanged(old);
        if(UseWorld && obj->WorldUI)
            if(auto* component=dynamic_cast<ObjectComponent*>(obj->WorldUI.get()))component->ForceDynamic=true;
        obj->Position(Position());
        context->InvalidateRoofObject(obj);
        if(cleanOld)obj->PositionChange(context,false);
        return true;
    }
    if (GetSlot(slot) == obj) return true; //already in slot
    if (GetSlot(slot) != nullptr) return false;
    if (cleanOld) obj->PrePositionChange(context);

    if (!obj->GhostImage) {
        Contained[(size_t)slot] = obj;

        const bool originalCarry = TS1AnimationController.OriginalLifecycle && !TS1ExternalAnimationClock && Thread && Thread->Context
            && Thread->Context->VM && Thread->Context->VM->TS1;
        if (slot == 0 && !originalCarry) {
            CarryAnimationState = std::make_shared<VMAnimationState>(FSO::Content::Content::Get()->AvatarAnimations->Get("a2o-rarm-carry-loop.anim"), false);
            StartTS1Animation(CarryAnimationState);
            if (CarryAnimationState->TS1Clock) CarryAnimationState->Loop = true;
        }

        obj->Container = this;
        obj->ContainerSlot = (int16_t)slot;
    }
    if (UseWorld && obj->WorldUI) {
        obj->WorldUI->Container = this->WorldUI.get();
        obj->WorldUI->ContainerSlot = slot;
        auto objC = dynamic_cast<ObjectComponent*>(obj->WorldUI.get());
        if (objC != nullptr) {
            objC->ForceDynamic = true;
        }
    }
    obj->Position(Position()); //TODO: is physical position the same as the slot offset position?
    if (context && !obj->GhostImage) context->InvalidateRoofObject(obj);
    if (cleanOld) obj->PositionChange(context, false);
    return true;
}

int32_t VMAvatar::GetSlotHeight(int32_t slot) {
    if(Thread && Thread->Context && Thread->Context->VM && Thread->Context->VM->TS1 && !GhostImage) {
        const auto* metadata=Thread->Context->TS1SourceSlotMetadata(this,slot<0?-1:slot+1);
        return metadata?metadata->Height:-1;
    }
    return 5; //in hand
    //TODO: verify
}

VMEntity* VMAvatar::GetSlot(int32_t slot) {
    return slot >= 0 && slot < TotalSlots() ? Contained[(size_t)slot] : nullptr;
}

void VMAvatar::ClearSlot(int32_t slot) {
    auto child = GetSlot(slot);
    if (child == nullptr) return;
    if(Thread && Thread->Context && Thread->Context->VM && Thread->Context->VM->TS1 &&
        !Thread->Context->TS1HierarchyPublication && !GhostImage &&
        Thread->Context->TS1SourceSlot(this,slot+1)==child) {
        auto* context=Thread->Context;
        context->TS1RemovePlacement(child);
        child->ClearTS1PhysicalPlacement(context);
        if (slot == 0) TS1PhysicalHandChanged(child);
        context->InvalidateRoofObject(child);
        return;
    }
    if (Thread && Thread->Context) Thread->Context->InvalidateRoofObject(child);
    child->Container = nullptr;
    child->ContainerSlot = -1;
    const bool originalCarry = TS1AnimationController.OriginalLifecycle && !TS1ExternalAnimationClock && Thread && Thread->Context
        && Thread->Context->VM && Thread->Context->VM->TS1;
    // Original carry selection is deferred to the model prepass. In particular,
    // custom kind6 and its cached transition state cannot be inferred here.
    if (slot == 0 && !originalCarry) CarryAnimationState = nullptr;

    if (UseWorld && child->WorldUI) {
        child->WorldUI->Container = nullptr;
        child->WorldUI->ContainerSlot = 0;
        auto objC = dynamic_cast<ObjectComponent*>(child->WorldUI.get());
        if (objC != nullptr) objC->ForceDynamic = false;
    }
    Contained[(size_t)slot] = nullptr;
}

// End Container SLOTs interface

void VMAvatar::SetRoom(uint16_t room) {
    VMEntity::SetRoom(room);
    if (VM::UseWorld() && WorldUI) WorldUI->Room = (uint16_t)GetValue(VMStackObjectVariable::Room);
}

void* VMAvatar::GetIcon(void* /*gd*/, int32_t /*store*/) {
    // STUB(3ds): returned the head/body outfit thumbnail (or pet icon) as a Texture2D.
    return nullptr;
}

}}
