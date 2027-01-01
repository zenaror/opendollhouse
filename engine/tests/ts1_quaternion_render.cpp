// SPDX-License-Identifier: MPL-2.0
// Exercise the real animation sampler, not a duplicate of its implementation.
#include "vitaboy/Animator.h"
#include "common/TS1TickPolicy.h"
#include <cstdio>
#include <cstring>
#include <stdexcept>
using namespace FSO::Vitaboy;
namespace {
int checks=0;
void check(bool ok,const char* name) { if(!ok) throw std::runtime_error(name); ++checks; }
bool near(float a,float b) { return std::fabs(a-b)<0.000001f; }

void CompositionModes() {
    Skeleton skeleton;
    Animation clip;
    clip.Name = "synthetic-pose-modes";
    clip.Duration = 1000;
    clip.TranslationCount = clip.RotationCount = 2;
    clip.Translations = {Vector3(10, 0, 0), Vector3(20, 0, 0)};
    clip.Rotations = {Quaternion(0, 0, 1, 0), Quaternion()};
    for (const char* name : {"ROOT", "PELVIS", "R_HAND"}) {
        auto bone = std::make_unique<Bone>();
        bone->Name = name;
        bone->CanTranslate = bone->CanRotate = 1;
        bone->CanBlend = bone->Name == "R_HAND";
        if (!skeleton.RootBone) skeleton.RootBone = bone.get();
        else bone->ParentName = "ROOT";
        skeleton.Bones.push_back(std::move(bone));
        AnimationMotion motion;
        motion.BoneName = name;
        motion.FrameCount = 2;
        motion.HasTranslation = motion.HasRotation = true;
        clip.Motions.push_back(motion);
    }

    Avatar avatar(&skeleton);
    auto* root = avatar.Skeleton->GetBone("ROOT");
    auto* pelvis = avatar.Skeleton->GetBone("PELVIS");
    auto* hand = avatar.Skeleton->GetBone("R_HAND");
    const auto reset = [&] {
        for (auto* bone : {root, pelvis, hand}) {
            bone->Translation = Vector3();
            bone->Rotation = Quaternion();
        }
    };
    const std::vector<Bone*> bindings{root, pelvis, hand};
    auto& window = FSO::Common::TS1TickPolicy::BoundRotationWindow;
    const bool previous = window;
    for (float t : {-1.f, 0.f, .009f, .01f, .011f, .5f, .989f, .99f, .991f, 1.f})
    for (int frame : {0, 1}) for (bool loop : {false, true})
    for (float w : {.25f, 1.f}) {
        auto sample = [&](bool shared) {
            window = shared;
            reset();
            Animator::RenderFrameTS1Bound(&avatar, &clip, bindings, frame, t, w, loop, 0, 0);
            std::vector<float> result;
            for (auto* bone : bindings) {
                const auto q = bone->Rotation;
                result.insert(result.end(), {q.X, q.Y, q.Z, q.W, bone->Translation.X});
            }
            return result;
        };
        const auto reference = sample(false);
        check(sample(true) == reference, "bound rotation endpoints and loop match scalar sampling");
    }
    window = previous;
    for (const float fraction : {-1.f, .5f}) {
        const float translation = fraction < 0 ? 10.f : 15.f;
        const float rotation = fraction < 0 ? 1.f : .707106781f;
        reset();
        Animator::RenderFrameTS1(&avatar, &clip, 0, fraction, .25f, false, -1, 1);
        for (auto* bone : {root, pelvis})
            check(bone->Translation.X == 0 && near(bone->Rotation.Z, rotation),
                  "unblendable bone keeps disabled translation and copies sampled rotation");
        check(near(hand->Translation.X, translation * .25f) &&
              hand->Rotation.Z > 0 && hand->Rotation.Z < rotation,
              "blendable bone applies layer weight despite the root translation mode");
        reset();
        Animator::RenderFrameTS1(&avatar, &clip, 0, fraction, .25f, false, 0, -1);
        for (auto* bone : {root, pelvis})
            check(near(bone->Translation.X, translation) && bone->Rotation.Z == 0,
                  "unblendable bone copies translation and keeps disabled rotation");
        check(near(hand->Translation.X, translation * .25f) && hand->Rotation.Z > 0,
              "blendable bone applies rotation despite the root rotation mode");
    }
    reset();
    Animator::RenderFrameTS1(&avatar, &clip, 0, -1, 0, false, 0, 0);
    check(root->Translation.X == 0 && root->Rotation.Z == 0, "zero weight writes neither root channel");
    Animator::RenderFrameTS1(&avatar, &clip, 0, -1, .005f, false, 0, 0);
    check(root->Translation.X == 10 && root->Rotation.Z == 1 && hand->Rotation.Z == 0,
          "tiny positive weight applies unblendable bone but skips blendable rotation");
    Animator::RenderFrameTS1(&avatar, &clip, 0, -1, 1.2f, false);
    check(hand->Translation.X == 10, "weight above one copies the source translation");
    reset();
    root->CanBlend = 1;
    Animator::RenderFrameTS1(&avatar, &clip, 0, -1, .25f, false, -1, -1);
    check(root->Translation.X == 2.5f && root->Rotation.Z > 0 && root->Rotation.Z < 1,
          "blendable pet root ignores the per-channel modes");
    reset();
    root->CanBlend = 0;
    Animator::RenderFrame(&avatar, &clip, 0, -1, .25f);
    check(root->Translation.X == 2.5f && root->Rotation.Z > 0 && root->Rotation.Z < 1,
          "ordinary legacy sampling still blends an unblendable source bone");
}
}
int main() {
    try {
        Skeleton skeleton;
        auto bone=std::make_unique<Bone>(); bone->Name="ROOT"; bone->CanRotate=1; bone->CanBlend=1;
        skeleton.RootBone=bone.get(); skeleton.Bones.push_back(std::move(bone));
        Avatar avatar(&skeleton);
        Animation clip; clip.Name="synthetic-quaternion"; clip.Duration=1000;
        AnimationMotion motion; motion.BoneName="ROOT"; motion.FrameCount=2; motion.HasRotation=true;
        clip.Motions.push_back(motion); clip.RotationCount=2;
        clip.Rotations={Quaternion(),Quaternion(0,0,1,0)};
        auto sampled=avatar.Skeleton->GetBone("ROOT");
        Animator::RenderFrameTS1(&avatar,&clip,0,0.75f,1.0f,false);
        check(near(sampled->Rotation.Z,0.948683298f)&&near(sampled->Rotation.W,0.316227766f),
            "TS1 key interpolation uses original normalized linear blend");
        sampled->Rotation=Quaternion();
        Animator::RenderFrame(&avatar,&clip,0,0.75f,1.0f);
        check(near(sampled->Rotation.Z,0.923879533f)&&near(sampled->Rotation.W,0.382683432f),
            "ordinary non-TS1 sampler retains spherical interpolation");
        Animator::RenderFrameTS1(&avatar,&clip,0,0.995f,1.0f,false);
        check(sampled->Rotation.Z==0&&sampled->Rotation.W==1,
            "TS1 one-percent key gate retains first key");
        sampled->Rotation=Quaternion();
        Animator::RenderFrameTS1(&avatar,&clip,1,-1,0.25f,false);
        check(near(sampled->Rotation.Z,0.316227766f)&&near(sampled->Rotation.W,0.948683298f),
            "TS1 layer weight belongs to sampled pose rather than existing pose");
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        auto& native = FSO::Common::TS1TickPolicy::NativePoseMath;
        const bool previous=native;
        const std::vector<Bone*> bound{sampled};
        const auto parent=Matrix::CreateRotationY(0.61f)*Matrix::CreateTranslation(-2,4,1);
        sampled->Translation=Vector3(-0.f,2.f,-3.f);
        for (float phase : {0.f,0.005f,0.19f,0.5f,0.995f}) {
            auto sample = [&](bool fast) {
                native=fast;
                sampled->Rotation=Quaternion(0,0,-1,0);
                Animator::RenderFrameTS1Bound(&avatar,&clip,bound,0,phase,0.33f,false,1,1);
                avatar.Skeleton->ComputeBonePositions(sampled,parent);
                return sampled->AbsoluteMatrix;
            };
            const auto ordinary=sample(false);
            const auto accelerated=sample(true);
            check(!std::memcmp(&ordinary,&accelerated,sizeof(Matrix)),
                  "bound layer and translated bone retain exact world matrix");
        }
        native=previous;
#endif
        clip.Rotations={Quaternion(0,0,0,2),Quaternion(0,0,0,2)};
        Animator::RenderFrameTS1(&avatar,&clip,0,0.5f,1.0f,false);
        check(sampled->Rotation.W==2,"identical authored keys bypass normalization");
        sampled->Rotation=Quaternion(0,0,0,2);
        Animator::RenderFrameTS1(&avatar,&clip,0,0.5f,0.5f,false);
        check(sampled->Rotation.W==2,"identical layer and existing pose bypass normalization");
        sampled->Rotation=Quaternion(0,0,1,0);
        Animator::RenderFrameTS1(&avatar,&clip,0,0.5f,0.01f,false);
        check(sampled->Rotation.Z==1&&sampled->Rotation.W==0,
            "one-percent layer gate leaves existing pose untouched");
        Animator::RenderFrameTS1(&avatar,&clip,0,0.5f,1.1f,false);
        check(sampled->Rotation.W==2,"layer weight above one copies sampled pose");
        CompositionModes();
        std::printf("PASS %d TS1 quaternion render controls\n",checks); return 0;
    } catch(const std::exception& e) { std::fprintf(stderr,"FAIL %s\n",e.what()); return 1; }
}
