/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.SimAntics.VMAvatar (entities/VMAvatar.cs)
// Motives, person data, relationships, routing/animation state: translated.
// STUB(3ds): body mesh / outfit / head rendering, HIT sound events, thumbnails (see STUBS.md).
#pragma once
namespace FSO { namespace SimAntics { namespace Engine { namespace Utils { class InteractionCheckpointCodec; }}}}
#include <array>
#include <string_view>
#include <unordered_set>
#include "simantics/entities/VMEntity.h"
#include "simantics/model/VMMotive.h"
#include "simantics/model/VMPersonDataVariable.h"
#include "simantics/model/VMMotiveChange.h"
#include "simantics/model/VMAnimationState.h"
#include "simantics/model/VMTS1AnimationControllerState.h"
#include "simantics/engine/Routing/VMTS1MotionRequest.h"
#include "simantics/model/TSOPlatform/VMTSOAvatarState.h"
#include "simantics/model/VMTS1Appearance.h"
#include "vitaboy/Appearance.h"

namespace FSO { namespace HIT { class HITThread; } }
namespace FSO { namespace SimAntics {
namespace Entities { class VMTS1MotiveDecay; }
namespace Engine { class VMStackFrame; class VMRoutingFrame; }
namespace Primitives { class VMAnimateSim; }

enum class VMAvatarType : uint8_t { Adult, Child, Cat, Dog };

class VMAvatarDefaultSuits {
public:
    uint64_t Daywear;
    uint64_t Swimwear;
    uint64_t Sleepwear;
    explicit VMAvatarDefaultSuits(bool female) {
        Daywear = 0x24C0000000DULL;
        Swimwear = (uint64_t)((female) ? 0x620000000DULL : 0x5470000000DULL);
        Sleepwear = (uint64_t)((female) ? 0x5150000000DULL : 0x5440000000DULL);
    }
};

// STUB(3ds): FSO.LotView.Model.XmlCharacter (FreeSims character xml). Only the fields SetAvatarData reads.
class XmlCharacter {
public:
    struct DataEntry { int32_t Value = 0; };
    std::string Id = "0";
    std::string Name;
    std::string Appearance = "Light";
    std::string Gender = "Male";
    std::string Head = "0";
    std::string Body = "0";
    std::vector<DataEntry> Data;
};

class VMAvatar : public VMEntity {
public:
    // CTSS identity provenance; Name remains source bytes in the engine.
    uint8_t PersonalTextLanguage = 1;
    bool PersonalTextUTF8 = false, PersonalTextAmbiguous = false;
    static uint32_t TEMPLATE_PERSON;
    static uint32_t TEMPLATE_NPC;
    static uint32_t NPC_MAID;
    static uint32_t NPC_GARDENER;
    static uint32_t DOG_TEMPLATE;
    static uint32_t CAT_TEMPLATE;

    std::unique_ptr<FSO::Vitaboy::SimAvatar> Avatar;

    /** Animation vars **/
    Model::TSOPlatform::VMTSOAvatarState* AvatarState; // owned by PlatformState

    std::vector<std::shared_ptr<Model::VMAnimationState>> Animations;
    Model::VMAnimationState* CurrentAnimationState() const { return (Animations.size() == 0) ? nullptr : Animations[0].get(); }
    std::shared_ptr<Model::VMAnimationState> CarryAnimationState;
    // Original model+14 is independent of the foreground at model+0c.
    // A background loop must never block a scripted turn or its completion.
    std::shared_ptr<Model::VMAnimationState> TS1BackgroundAnimationState;
    int16_t TS1BackgroundPosture = -1;
    Model::VMTS1AnimationControllerState TS1AnimationController;
    bool TS1RawAnimationClock = false;
    bool TS1HurryableAnimation = false;
    // The isolated CAS preview owns a separate renderer clock/controller.
    bool TS1ExternalAnimationClock = false;
    float TS1MotionX = 0, TS1MotionY = 0;
    // The original publishes a path-constrained integer position while the
    // model retains its unconstrained floating-point proposal.
    int16_t TS1MotionPublishedX = 0, TS1MotionPublishedY = 0;
    int8_t TS1MotionLevel = 0;
    bool TS1MotionPositionKnown = false;
    float TS1MotionRate = 1.f;
    int64_t TS1MotionRateTick = -1;
    int32_t TS1AnimationTimestamp() const;
    void AdoptTS1AnimationControllerWhenIdle(bool allowPassivePosture = false);
    void StartTS1Animation(const std::shared_ptr<Model::VMAnimationState>& state, float rate = 1.f);
    void StartTS1ForegroundAnimation(const std::shared_ptr<Model::VMAnimationState>& state, float rate = 1.f);
    bool StartTS1ReachAnimation(float convertedHeight);
    bool TS1ReachAnimationComplete() const;
    void EndTS1ReachAnimation();
    void UpdateTS1MotionRate(int modelState);
    Engine::Routing::TS1MotionRequest TS1ModelMotion;
    // Movement can outlive the interaction that requested it.
    std::shared_ptr<Engine::VMRoutingFrame> TS1RouteMotionTail;
    // Reconstructable setup cache, never active ownership or saved model state.
    Engine::Routing::TS1MotionRequest TS1StopProfileCache;
    const FSO::Vitaboy::Animation* TS1StopProfileAnimationSource = nullptr;
    const FSO::Vitaboy::Skeleton* TS1StopProfileSkeletonSource = nullptr;
    uint64_t StartTS1MotionRequest(Engine::VMStackFrame* owner,
        Engine::Routing::TS1MotionKind kind,
        const std::vector<Engine::Routing::TS1MotionPoint>& path);
    bool OwnsTS1MotionRequest(const Engine::VMStackFrame* owner) const;
    int PollTS1MotionRequest(uint64_t token, VMPlacementResult* rejectedPlacement = nullptr);
    bool StopTS1MotionRequest(uint64_t token);
    void DetachTS1MotionRequest(uint64_t token);
    void UpdateTS1ModelMotion();
    bool UsesTS1OriginalLocomotion() const;
    void SetTS1MotionModelState(int32_t state);
    Model::VMAnimationState* SelectTS1MotionAnimation(int32_t code, bool loop, bool reverse = false);
    void ClearTS1MotionAnimation();
    void BeginTS1MotionTransition(int32_t state, float endX, float endY, float endHeading,
        float savedX, float savedY, float savedHeading);
    bool AdvanceTS1MotionTransition();
    bool TryTS1StartMotion(float dx, float dy, float headingDifference);
    bool TryTS1ShortMotion(float targetX, float targetY, float heading);
    bool TryTS1StopMotion();
    //0 adapter,1 ordinary final proposal,2 ready,3 reverse-stop transition.
    int PrepareTS1NoStopTerminal(float goalX, float goalY, float goalHeading);
    bool AdvanceTS1NoStopTerminal();
    void FinalizeTS1NoStopTerminal();

    const std::string& Message() const { return m_Message; }
    void Message(const std::string& value);

    int32_t MessageTimeout = 0;
    st::Vector3 Velocity; //used for 60 fps walking animation
    // Presentation-only anchor: repeated renders between TS1 owner passes
    // sample one position, rather than accumulating interpolation offsets.
    st::Vector3 TS1VisualPassBase;
    bool TS1VisualPassBaseValid = false;
    bool Visitor = false;

    /*
        APPEARANCE DATA
    */
    VMAvatarDefaultSuits DefaultSuits = VMAvatarDefaultSuits(false);
    std::unordered_set<std::string> BoundAppearances;
    /// TS1(sims): The Sims 1 body/head/hand mesh + texture names from this person's body strings
    /// (character iff STR# 200), filled in Init. FreeSims' BodyOutfit/HeadOutfit are TSO outfit ids and are
    /// random placeholders for TS1 people; the body (Vitaboy) code should read this instead.
    Model::VMTS1Appearance TS1Appearance;

    uint64_t BodyOutfit() const { return _BodyOutfit; }
    void BodyOutfit(uint64_t value);
    uint64_t HeadOutfit() const { return _HeadOutfit; }
    void HeadOutfit(uint64_t value);
    FSO::Vitaboy::AppearanceType SkinTone() const { return _SkinTone; }
    void SkinTone(FSO::Vitaboy::AppearanceType value);

    st::Vector3 VisualPosition() const override;
    void VisualPosition(const st::Vector3& value) override;
    float RadianDirection() const override { return _RadianDirection; }
    void RadianDirection(float value) override;
    DirectionT Direction() const override;
    void Direction(DirectionT value) override;

    //inferred properties
    std::array<std::string, 50> WalkAnimations;
    std::array<std::string, 50> SwimAnimations;

    /// FreeSims VMAvatar.SubmitHITVars: gives a HIT thread this Sim's data fields (TS1: field 0 = gender, 0 male,
    /// 1 female, 2 child; arg1 = the speaking instance, arg2 = gender).
    void SubmitHITVars(FSO::HIT::HITThread* thread);
    /// TS1(sims): the source fields any object passes (arg1 = instance).
    static void SubmitSourceVars(FSO::HIT::HITThread* thread, int16_t objectID);

    bool IsPet();
    // Transient presentation state for MoneyAmmountOverHead and MoneyOverHead32Bit.
    void ShowMoneyHeadline(int32_t value);
    int32_t ActiveMoneyHeadline() const;
    bool IsDog();
    bool IsCat();

    explicit VMAvatar(FSO::Content::GameObject* obj);
    ~VMAvatar() override;

    void SetAvatarType(FSO::Files::Formats::IFF::Chunks::STR* data);
    void SetAvatarBodyStrings(FSO::Files::Formats::IFF::Chunks::STR* data, VMContext* context);
    uint64_t SetAvatarRandomOutfit(int32_t Type);
    void SetAvatarData(XmlCharacter* charInfo);
    void InitBodyData(VMContext* context);
    void Init(VMContext* context) override;
    void InitTS1FreshBirth(VMContext* context, bool runFirstTick = true);
    void RunTS1VisitorInit(VMContext* context);
    int64_t TS1PersonTickCounter(int64_t ordinary) const { return TS1FreshPersonTick ? 0 : ordinary; }
    void PrepareForRestore(VMContext* context) override;
    void FinishRestore(VMContext* context) override;
    /// Saved data installation without action/UI callbacks; FinishRestore publishes visuals.
    void RestorePersonData(const std::vector<int16_t>& person, const float (&motives)[16], const float* oldMotives = nullptr);
    void Reset(VMContext* context) override;
    void Tick() override;
    /// Advance authored animation channels/events without a household tick.
    /// World Tick calls this same block; isolated UI previews can reuse it.
    void AdvanceAnimations(bool allowSound = true);
    void SampleTS1AnimationPose();
    void UpdateTS1BackgroundAnimation();
    void UpdateTS1CarryAnimation();
    void DispatchTS1AnimationEvents(Model::VMAnimationState* state,
        int32_t previousTime, int32_t eventTime, bool allowSound,
        std::vector<int32_t>* classicPoseEvents = nullptr);
    void QueueClassicTS1PoseEvents();
    void RestoreTS1PoseEvents(const std::array<std::string_view, 3>& savedChannels);
    bool PrepareTS1AnimationBindings(Model::VMAnimationState& state);
    void HandleTimePropsEvent(FSO::Vitaboy::TimePropertyListItem& tp, bool allowSound, Model::VMAnimationState* eventOwner);
    void UserLeaveLot();
    void FractionalAnim(float fraction);
    void SetPortableModelDeferred(bool deferred) { PortableModelDeferred = deferred; }
    bool DeferPortableModelPose();
    void MarkPortableModelPoseDirty();
    void EnsurePortableModelPoseCurrent();
    bool HasDeferredPortableModelPose() const { return PortableModelPoseDirty; }
    const Model::VMAnimationState* TS1ContainedTerminalPoseForSave() const;
    void TS1PhysicalHandChanged(VMEntity* previous);

    virtual int16_t GetPersonData(Model::VMPersonDataVariable variable);
    virtual void SetMotiveChange(Model::VMMotive motive, int16_t PerHourChange, int16_t MaxValue);
    bool HasMotiveChange(Model::VMMotive motive);
    const std::vector<Model::VMTS1MotiveChange>& GetTS1MotiveChanges() const { return TS1MotiveChanges; }
    void RestoreTS1MotiveChanges(const std::vector<Model::VMTS1MotiveChange>& changes);
    /// Compatibility summary (last matching record); TS1 persistence uses the ordered vector.
    Model::VMMotiveChange GetMotiveChange(int index) const;
    virtual void ClearMotiveChanges();
    virtual bool SetPersonData(Model::VMPersonDataVariable variable, int16_t value);
    virtual int16_t GetMotiveData(Model::VMMotive variable);
    float GetMotiveDataFloat(Model::VMMotive variable) const;
    float GetOldMotiveDataFloat(Model::VMMotive variable) const;
    void SetMotiveDataFloat(Model::VMMotive variable, float value);
    void SnapshotMotiveData();
    virtual bool SetMotiveData(Model::VMMotive variable, int16_t value);

    std::string ToString() override;
    std::unique_ptr<Model::Routing::VMObstacle> GetObstacle(const LotTilePos& pos, DirectionT dir) override;
    // Rebuild the occupied TS1 rectangle without executing placement trees.
    // DVD 0045e839: reset the person interaction's route footprint state.
    void ClearTS1InteractionFootprint();
    void PositionChange(VMContext* context, bool noEntryPoint) override;
    void PrePositionChange(VMContext* context) override;

    // Begin Container SLOTs interface
    int32_t TotalSlots() override;
    bool PlaceInSlot(VMEntity* obj, int32_t slot, bool cleanOld, VMContext* context) override;
    int32_t GetSlotHeight(int32_t slot) override;
    VMEntity* GetSlot(int32_t slot) override;
    void ClearSlot(int32_t slot) override;
    // End Container SLOTs interface

    void SetRoom(uint16_t room) override;
    void* GetIcon(void* gd, int32_t store) override; // STUB(3ds)

private:
    struct PortableModelPoseStamp;
    std::unique_ptr<PortableModelPoseStamp> TS1PortableModelPose;
    bool PortableModelDeferred = false;
    bool PortableModelPoseDirty = false;
    bool CanReusePortableModelPose() const;
    void RenderFractionalPose(float fraction);
    void AdvanceAnimationChannels(bool allowSound, bool sourceClockOnly);
    void CollectTS1PoseEvents(const std::array<std::string_view, 3>* savedChannels);
    int32_t MoneyHeadlineValue = 0;
    int64_t MoneyHeadlineStartTick = 0;
    bool TS1FreshPersonTick = false; // synchronous Tick(0) argument; never model clock/persistent state
    void UpdateHeadSeek();
    void ApplyHeadSeek(float fraction);
    bool UsesOriginalHeadSeek() const;
    void PublishAnimationPose(float fraction, bool sampleModel);
    bool CanApplyTS1LegacyTerminalPose(bool fractional) const;
    void ApplyTS1LegacyTerminalPose(float totalWeight);
    friend class FSO::SimAntics::Engine::Utils::InteractionCheckpointCodec;
    friend class Primitives::VMAnimateSim;
    std::string m_Message = "";
    std::array<Model::VMMotiveChange, 16> MotiveChanges;
    std::unique_ptr<Entities::VMTS1MotiveDecay> MotiveDecay;
    std::array<int16_t, 101> PersonData; // C# allocates 100 but allows index 100 through the bounds check
    std::array<float, 16> MotiveData;
    std::array<float, 16> OldMotiveData{};
    std::vector<Model::VMTS1MotiveChange> TS1MotiveChanges;
    float _RadianDirection = 0;

    int32_t KillTimeout = -1;
    static const int32_t FORCE_DELETE_TIMEOUT;
    const uint16_t LEAVE_LOT_TREE = 8373;

    uint64_t _BodyOutfit = 0;
    uint64_t _HeadOutfit = 0;
    FSO::Vitaboy::AppearanceType _SkinTone = FSO::Vitaboy::AppearanceType::Light;
    void ApplyBodyDemographics(FSO::Files::Formats::IFF::Chunks::STR* data, bool ts1);
    FSO::Files::Formats::IFF::Chunks::STR* BodyStrings = nullptr;
    VMAvatarType AvatarType = VMAvatarType::Adult;

    // Display the last frame after the classic-save adapter releases its
    // completed opcode. This state does not own a running or saved action.
    std::shared_ptr<Model::VMAnimationState> TS1LegacyTerminalPose;
    int16_t TS1LegacyTerminalPosture = 0;
    int64_t TS1LegacyTerminalTick = 0;

    void HandleTimePropsEvent(FSO::Vitaboy::TimePropertyListItem& tp);
    void HandleTimePropsEvent(FSO::Vitaboy::TimePropertyListItem& tp, bool allowSound);
    FSO::LotView::Components::AvatarComponent* AvaUI() const { return (FSO::LotView::Components::AvatarComponent*)WorldUI.get(); }
};
}}
