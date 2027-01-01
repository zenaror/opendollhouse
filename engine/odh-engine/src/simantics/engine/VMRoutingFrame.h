/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.SimAntics.Engine.VMRoutingFrame
//
// Determines the path to a set destination from an avatar and provides a system to walk them there. First finds the
// set of room portals to get to the target's room (calls their portal functions in order), then pathfinds to the relevant
// position once in the same room.
//
// If in the same room or a flag is set to "ignore rooms", the room step is ignored and the character is directly routed
// to the specified position. Pathfinders are normally pushed to the stack, but behave completely differently from
// stack frames. You can imagine an example case, where the avatar is currently routing to a door, but the final destination
// is the piano.
//
// STACK:
// Private: Interaction - Play (piano)
// Private: route to piano and sit (piano)
// VMPathFinder: Go on top of, opposing direction. (this is passed as a position and direction.)
// Semi-global: Portal function (door)
// Semi-global: Goto door and gace through (door)
// VMPathFinder: Go on top of, same direction. (passed as position direction, but this time destination is in same room, so we call no portal functions)
//
// Once the first portal function returns true, we will pop back to the initial VMPathFinder to route to the second or the object.
// This can repeat many times.
//
// However, if a portal function returns false, we will need to re-evaluate the portal route to the
// destination, discounting the route from the previous portal to the portal we failed to route to. (nodes are no longer connected)
// The Sims 1 does not do this, but routing problems annoy me as much as everyone else. :)
#pragma once
namespace FSO { namespace SimAntics { namespace Engine { namespace Utils { class InteractionCheckpointCodec; }}}}

#include <cstdint>
#include <vector>
#include <list>
#include <memory>
#include <optional>
#include <unordered_set>
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMPrimitiveExitCode.h"
#include "simantics/engine/VMSlotParser.h"
#include "simantics/model/VMRoomInfo.h"
#include "simantics/model/VMAnimationState.h"
#include "simantics/model/Routing/VMRouteFailCode.h"

namespace FSO { namespace SimAntics {
class VMAvatar;
namespace Engine {

enum class VMRoutingFrameState : uint8_t {
    INITIAL,

    BEGIN_TURN,
    WALKING,
    TURN_ONLY,
    END_TURN,

    SHOOED, //recalculate route once the stack gets back here.
    ROOM_PORTAL,
    STAND_FUNC,
    FAILED
};

class VMRoutingFrame : public VMStackFrame {
public:
    static constexpr auto TS1PassageAskAnimation = "route ask to move animation";
    static constexpr auto TS1PassageWaitAnimation = "route waiting animation";
    /// TS1(sims): FreeSO IntersectsOurDestination.
    bool IntersectsOurDestination(const VMFindLocationResult& target) const;
    std::shared_ptr<std::list<st::Point>> WalkTo; // null == C# null
    VMRoutingFrameState State = VMRoutingFrameState::INITIAL;
    int32_t PortalTurns = 0;
    int32_t WaitTime = 0;
    bool TS1MoveAsideWaiting = false;
    bool CallFailureTrees = false;
    // Interpreter-side yield for immediate route results that require it.
    // A deferred result is consumed on the next visit.
    int64_t PushTick = -1;
    int8_t HeldResult = -1;
    // Consumed only in the sweep that pushed this route.
    bool TS1ImmediateFailure = false;
    bool TS1CompletedInCurrentChair = false;
    int16_t TS1PendingFootprint = 0;
    bool TS1PendingFootprintKnown = false;
    // Restored pre-15 routes retain their previous integer movement contract.
    // Fresh routes use authored TS1 animation distance and model-clock state.
    bool TS1SourceLocomotion = true;
    // Pre-16 routes store TurnTweak as a per-tick adjustment. New source
    // turns store a complete residual, sampled by authored clip phase.
    bool TS1SourceModelRouting = true;
    // Older native snapshots retain their pre-request movement policy.
    bool TS1SharedModelRouting = true;
    // Native19 admits original graph/tangent rules only for newly planned
    // routes. Older checkpoints retain their serialized adapter policy.
    bool TS1OriginalGraphRouting = true;
    int32_t TS1MaximumScore = -1;
    bool TS1MaximumScoreKnown = false;
    bool UsesTS1SourceLocomotion() const;
    bool UsesTS1SourceTurning() const;
    bool UsesTS1SourceLookahead() const;
    bool HasTS1MoveAsideSlot() const;
    bool IsTS1MoveAsideRouteTo(const VMEntity* destination) const;
    bool HasTS1PassageWait() const { return PassageWait.has_value(); }
    bool HasTS1DetachedPassageWait() const;
    bool IsTS1PassageReplanning() const { return PassageWait && PassageWait->Replanning; }
    void FinishTS1PassageRequest(VMEntity* blocker, VMEntity* destination, uint16_t actionUID, bool success);
    bool ReferencesTS1Object(const VMEntity& object) const;
    void ForgetTS1PassageObject(VMEntity* object);
    void CancelTS1PassageRequest();
    int TS1MotionModelState();

    VMRoutingFrame() {}
    bool IsRoutingFrame() const override { return true; }
    bool IsOutermostRoute() const { return ParentRoute == nullptr; }
    const VMEntity* PendingTS1Chair() const;

    // ADDED(primitives): keeps alive a SLOTItem a primitive built on the fly (C# `new SLOTItem{...}` passed to InitRoutes
    // stayed alive through GC because `Slot` referenced it). Set it before InitRoutes(OwnedSlot.get(), ...).
    std::unique_ptr<FSO::Files::Formats::IFF::Chunks::SLOTItem> OwnedSlot;

    bool InitRoutes(FSO::Files::Formats::IFF::Chunks::SLOTItem* slot, VMEntity* target);
    bool InitRoutes(const std::vector<VMFindLocationResult>& choices); //returns false if we can't find a single route
    void InvalidateRoomRoute();
    void InvalidateTS1LiveRoute();
    bool TS1LiveReplanPending() const { return ReplanOnLiveReturn; }
    void SoftFail(Model::Routing::VMRouteFailCode code, VMEntity* blocker);
    VMPrimitiveExitCode Tick();
    bool HasTS1TargetLossStop() const;
    static bool IsTS1UnplacedRouteTarget(FSO::LotView::Model::LotTilePos position);
    static constexpr int32_t TS1LostTargetState = 20;
    VMPrimitiveExitCode AdvanceTS1Model();
    void WalkInterrupt(int32_t waitTime);
    void ForgetAvatar(VMAvatar* avatar) { AvatarsToConsider.erase(avatar); }

private:
    friend class FSO::SimAntics::Engine::Utils::InteractionCheckpointCodec;
    friend class VMThread;
    VMPrimitiveExitCode TickCore();
    static uint16_t ROUTE_FAIL_TREE;

    static uint32_t GOTO_GUID;
    static int16_t SHOO_INTERACTION;
    static uint16_t SHOO_TREE;

    //each within-room route gets these allowances separately.
    static int32_t WAIT_TIMEOUT; //10 seconds
    static int32_t MAX_RETRIES;

    std::vector<Model::VMRoomPortal> Rooms; // C# Stack<VMRoomPortal>: top == back()
    Model::VMRoomPortal CurrentPortal;

    double WalkDirection = 0;
    double TargetDirection = 0;
    bool IgnoreRooms = false;

    int32_t Timeout = WAIT_TIMEOUT;
    int32_t Retries = MAX_RETRIES;

    bool AttemptedChair = false;
    float TurnTweak = 0;
    int32_t TurnFrames = 0;

    int32_t MoveTotalFrames = 0;
    int32_t MoveFrames = 0;
    int32_t Velocity = 0;
    VMRoutingFrame* ParentRoute = nullptr;

    int16_t WalkStyle();
    int TS1GaitModelState();
    bool InPool() const;
    bool CanRetainTS1WalkAfterTargetLoss() const;
    bool IsTS1WalkWithLostTarget(const VMThread& thread, bool targetOutside) const;

    std::unordered_set<Model::VMRoomPortal> IgnoredRooms;
    std::unordered_set<VMAvatar*> AvatarsToConsider;

    FSO::LotView::Model::LotTilePos PreviousPosition;
    FSO::LotView::Model::LotTilePos CurrentWaypoint = FSO::LotView::Model::LotTilePos::OUT_OF_WORLD;

    bool RoomRouteInvalid = false;
    bool ReplanOnLiveReturn = false;
    FSO::Files::Formats::IFF::Chunks::SLOTItem* Slot = nullptr;
    VMEntity* Target = nullptr;
    struct TS1PassageWait {
        VMEntity* Blocker = nullptr;
        VMEntity* Destination = nullptr;
        int64_t Started = 0;
        uint16_t ActionUID = 0;
        FSO::LotView::Model::LotTilePos Position;
        bool Replanning = false;
        bool HasLiveParticipants() const;
        bool PendingOn(const VMThread* thread) const;
    };
    std::optional<TS1PassageWait> PassageWait;
    std::unique_ptr<std::vector<VMFindLocationResult>> Choices; // null == C# null
    std::shared_ptr<VMFindLocationResult> CurRoute;             // null == C# null

    void Init();
    void HardFail(Model::Routing::VMRouteFailCode code, VMEntity* blocker, bool allowFeedback = true);
    bool DoRoomRoute(VMFindLocationResult* route);
    Model::Routing::VMRouteFailCode AttemptRoute(std::shared_ptr<VMFindLocationResult> route);
    /// Pathfinds to the destination position from the current. The room pathfind should get us to the same room before we do this.
    bool AttemptWalk();
    bool AttemptTS1OriginalWalk();
    double GetDist(const FSO::LotView::Model::LotTilePos& pos1, const FSO::LotView::Model::LotTilePos& pos2);
    bool PushEntryPoint(int32_t entryPoint, VMEntity* ent,
        std::optional<uint8_t> chairExit = std::nullopt);
    bool CanShooAvatar(VMAvatar* avatar);
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    int PlanTS1MoveAside(VMAvatar& blocker, bool initialPassage=false);
#else
    int PlanTS1MoveAside(VMAvatar& blocker);
#endif
    VMEntity* CreateMoveAsideMarker(VMAvatar& blocker, int heading);
    bool RequestTS1Passage(VMAvatar& blocker, int heading);
    bool TryTS1InitialPassage();
    bool TryTS1Passage();
    bool BeginTS1PassageWait(VMAvatar& blocker, VMEntity& destination);
    bool PushTS1PassageAction(const char* name, VMEntity* stackObject);
    VMPrimitiveExitCode TickTS1PassageWait();
    void ReplanAfterTS1PassageWait(bool pending);
    VMRoutingFrame* GetParentFrame();
    bool CanPortalTurn();
    void BeginWalk();
    VMPrimitiveExitCode CompleteRoute();
    bool EndWalk(); //returns true if we should exit immediately.
    bool StartTS1RouteMotion(VMAvatar& avatar);
    bool ReplanTS1FromCurrentPosition();
    int StepTS1FinalAnchor();
    VMPrimitiveExitCode ResolveMovementCollision(int16_t status, VMEntity* blocker);
    bool Turn(double directionDiff);
    void StartWalkAnimation();
    Model::VMAnimationState* PlayAnim(const std::string& name, VMAvatar* avatar);
    bool AdvanceWaypoint();
    st::Point TS1Lookahead(float x, float y, float radius);
};
}}}
