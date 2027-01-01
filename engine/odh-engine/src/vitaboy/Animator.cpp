/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.Vitaboy.Animator (SimsVille/Vitaboy/Animator.cs)
#include "common/TS1TickPolicy.h"
#include "vitaboy/Animator.h"
#include "vitaboy/SimAvatar.h"
#include "vitaboy/TS1Quaternion.h"
#include "common/TS1AnimationBindingPolicy.h"
#include "odh/pose.hpp"
#include <algorithm>

namespace FSO { namespace Vitaboy {

std::optional<Quaternion> Animator::CalculateHeadSeek(Avatar* avatar, const Vector3& target, float radians) {
    if (!avatar || !avatar->Skeleton) return {};
    auto head = avatar->Skeleton->GetBone("HEAD");
    auto neck = head ? avatar->Skeleton->GetBone(head->ParentName) : nullptr;
    if (!neck) return {};
    const auto& m = neck->AbsoluteMatrix;
    try {
        // XNA row-vector matrix -> previous C++ service's affine row layout.
        const auto q = odh::calculate_head_seek({m.M11,m.M21,m.M31,m.M41,
            m.M12,m.M22,m.M32,m.M42,m.M13,m.M23,m.M33,m.M43},
            {target.X,target.Y,target.Z},radians);
        return Quaternion(q[0],q[1],q[2],q[3]);
    } catch (const odh::FormatError&) { return {}; }
}

bool Animator::ApplyHeadSeek(SimAvatar* avatar, const Quaternion& rotation, float weight) {
    auto head = avatar && avatar->Skeleton ? avatar->Skeleton->GetBone("HEAD") : nullptr;
    if (!head) return false;
    head->Rotation = weight == 1 ? rotation : Quaternion::Slerp(head->Rotation,rotation,weight);
    return true;
}

AnimationHandle* Animator::RunAnimation(Avatar* avatar, Animation* animation) {
    std::unique_ptr<AnimationHandle> instance(new AnimationHandle(this));
    instance->Animation = animation;
    instance->Avatar = avatar;
    auto result = instance.get();
    Animations.push_back(std::move(instance));
    return result;
}

void Animator::DisposeAnimation(AnimationHandle* animation) {
    for (auto it = Animations.begin(); it != Animations.end(); ++it) {
        if (it->get() == animation) { Animations.erase(it); return; }
    }
}

void Animator::Update(int64_t timeMs) {
    for (size_t i = 0; i < Animations.size(); i++) {
        auto item = Animations[i].get();
        item->Update(timeMs);
        if (item->Status == AnimationStatus::COMPLETED) {
            Animations.erase(Animations.begin() + i);
            i--;
        }
    }
}

namespace {
template<bool Bound = false, bool Native = false>
AnimationStatus RenderFrameProfile(Avatar*, Animation*, int32_t, float, float, bool, bool,
                                   int32_t, int32_t, const std::vector<Bone*>* = nullptr);
}

AnimationStatus Animator::RenderFrame(Avatar* avatar, Animation* animation, int32_t frame, float fraction, float weight) {
    return RenderFrameProfile(avatar, animation, frame, fraction, weight, false, false, 1, 1);
}

AnimationStatus Animator::RenderFrameTS1(Avatar* avatar, Animation* animation, int32_t frame,
                                        float fraction, float weight, bool loop,
                                        int32_t translationMode, int32_t rotationMode) {
    return RenderFrameProfile(avatar, animation, frame, fraction, weight, loop, true, translationMode, rotationMode);
}

AnimationStatus Animator::RenderFrameTS1Bound(Avatar* avatar, Animation* animation,
        const std::vector<Bone*>& bindings, int32_t frame, float fraction, float weight,
        bool loop, int32_t translationMode, int32_t rotationMode) {
    if (!animation || bindings.size() != animation->Motions.size())
        return RenderFrameTS1(avatar, animation, frame, fraction, weight, loop, translationMode, rotationMode);
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    if (FSO::Common::TS1TickPolicy::NativePoseMath)
        return RenderFrameProfile<true, true>(avatar, animation, frame, fraction, weight, loop,
                                              true, translationMode, rotationMode, &bindings);
#endif
    return RenderFrameProfile<true>(avatar, animation, frame, fraction, weight, loop,
                                    true, translationMode, rotationMode, &bindings);
}

namespace {
template<bool Bound, bool Native>
AnimationStatus RenderFrameProfile(Avatar* avatar, Animation* animation, int32_t frame,
                                   float fraction, float weight, bool loop, bool originalPose,
                                   int32_t translationMode, int32_t rotationMode,
                                   const std::vector<Bone*>* bindings) {
    if (animation == nullptr) return AnimationStatus::COMPLETED;
    int32_t numFrames = animation->NumFrames();
    bool completed = (frame < 0 || frame > numFrames);
    frame = std::max(std::min(frame, numFrames), (int32_t)0);

    // 3DS: keyframes are loaded on first use (see Animation::EnsureKeyframes). Without them (or
    // without a skeleton) only the completion status is computed, which is all the VM needs.
    if ((!originalPose || weight > 0.f) && avatar != nullptr && avatar->Skeleton != nullptr &&
        !avatar->Skeleton->Bones.empty() && animation->EnsureKeyframes()) {
        auto& T = animation->Translations;
        auto& R = animation->Rotations;
        // All bound motions sample the same fractional frame. Beyond the
        // blend window TS1 keeps the first key, including near the loop edge.
        const bool sharedWindow = Bound && FSO::Common::TS1TickPolicy::BoundRotationWindow;
        const float firstKey = sharedWindow && fraction >= 0.f
            ? TS1QuaternionRound(1.f - fraction) : 0.f;
        const bool keepFirst = sharedWindow && !(firstKey > 0.01f && firstKey < 0.99f);
        if constexpr (Bound) FSO::Common::TS1AnimationBindingPolicy::Counters.BoundMotions += animation->Motions.size();
        for (size_t motionIndex = 0; motionIndex < animation->Motions.size(); ++motionIndex) {
            auto& motion = animation->Motions[motionIndex];
            auto* bone = Bound ? (*bindings)[motionIndex] : avatar->Skeleton->GetBone(motion.BoneName);
            if (bone == nullptr) continue; //fixes bugs with missing bones.. need to find out what R_FINGERPOLY0 is though.
            if (motion.FrameCount == 0) continue;

            auto motionFrame = frame;
            if (frame >= (int32_t)motion.FrameCount) {
                motionFrame = (int32_t)motion.FrameCount - 1;
            }

            // The DVD either skips or applies a non-blending bone's channel
            // directly. ROOT and PELVIS use this rule in the human skeleton.
            const bool direct = originalPose && !bone->CanBlend;
            if (motion.HasTranslation && (!direct || translationMode != -1)) {
                size_t i1 = (size_t)motion.FirstTranslationIndex + motionFrame;
                if (i1 < T.size()) {
                    Vector3 trans;
                    if (fraction >= 0) {
                        auto trans1 = T[i1];
                        const size_t next = frame + 1 >= (int32_t)motion.FrameCount
                            ? (loop ? (size_t)motion.FirstTranslationIndex : i1) : i1 + 1;
                        auto trans2 = next < T.size() ? T[next] : trans1;
                        trans = Vector3::Lerp(trans1, trans2, fraction);
                    } else {
                        trans = T[i1];
                    }
                    if (direct || weight == 1.f || (originalPose && weight > 1.f)) bone->Translation = trans;
                    else bone->Translation = Vector3::Lerp(bone->Translation, trans, weight);
                }
            }
            if (motion.HasRotation && (!originalPose || (direct ? rotationMode != -1 : weight > 0.01f))) {
                size_t i1 = (size_t)motion.FirstRotationIndex + motionFrame;
                if (i1 < R.size()) {
                    Quaternion quat;
                    if (fraction >= 0 && !keepFirst) {
                        auto quat1 = R[i1];
                        const size_t next = frame + 1 >= (int32_t)motion.FrameCount
                            ? (loop ? (size_t)motion.FirstRotationIndex : i1) : i1 + 1;
                        auto quat2 = next < R.size() ? R[next] : quat1;
                        // The original skips quaternion interpolation when the first key
                        // contributes <=1%, retaining that key. This differs from
                        // ordinary sampling near integer-frame boundaries.
                        if (originalPose) {
                            quat = quat1;
                            const float firstWeight = sharedWindow ? firstKey : TS1QuaternionRound(1.0f - fraction);
                            if (firstWeight > 0.01f && (quat1.X != quat2.X || quat1.Y != quat2.Y
                                || quat1.Z != quat2.Z || quat1.W != quat2.W))
                                TS1BlendQuaternion<Native>(quat1, quat2, firstWeight, quat);
                        } else quat = Quaternion::Slerp(quat1, quat2, fraction);
                    } else {
                        quat = R[i1];
                    }
                    if (originalPose) {
                        if (direct || weight >= 1.0f) bone->Rotation = quat;
                        else if (quat.X != bone->Rotation.X || quat.Y != bone->Rotation.Y
                            || quat.Z != bone->Rotation.Z || quat.W != bone->Rotation.W)
                            TS1BlendQuaternion<Native>(quat, bone->Rotation, weight, bone->Rotation);
                    } else if (weight == 1) bone->Rotation = quat;
                    else bone->Rotation = Quaternion::Slerp(bone->Rotation, quat, weight);
                }
            }
        }
    }

    if (completed || frame + 1 > numFrames) return AnimationStatus::COMPLETED;
    return AnimationStatus::IN_PROGRESS;
}

} // anonymous namespace

void AnimationHandle::Dispose() {
    Owner->DisposeAnimation(this);
}

void AnimationHandle::Update(int64_t now) {
    if (this->Status == AnimationStatus::WAITING_TO_START) {
        StartTime = now;
        this->Status = AnimationStatus::IN_PROGRESS;
    }
    if (Animation == nullptr || Avatar == nullptr) { Status = AnimationStatus::COMPLETED; return; }
    Animation->EnsureKeyframes();

    auto fps = 30.0f * Speed;
    auto fpms = fps / 1000;

    auto runTime = now - StartTime;
    uint32_t frame = (uint32_t)(runTime * fpms);

    size_t numDone = 0;

    /** Speed is 30fps by default **/
    for (auto& motion : Animation->Motions) {
        auto bone = Avatar->Skeleton->GetBone(motion.BoneName);
        auto motionFrame = frame;
        if (frame >= motion.FrameCount) {
            numDone++;
            motionFrame = motion.FrameCount - 1;
        }
        if (bone == nullptr || motion.FrameCount == 0) continue;

        if (motion.HasTranslation && motion.FirstTranslationIndex + motionFrame < Animation->Translations.size()) {
            bone->Translation = Animation->Translations[motion.FirstTranslationIndex + motionFrame];
        }
        if (motion.HasRotation && motion.FirstRotationIndex + motionFrame < Animation->Rotations.size()) {
            bone->Rotation = Animation->Rotations[motion.FirstRotationIndex + motionFrame];
        }
    }

    if (numDone == Animation->Motions.size()) {
        /** Completed! **/
        this->Status = AnimationStatus::COMPLETED;
    } else {
        Avatar->ReloadSkeleton();
    }
}

}}
