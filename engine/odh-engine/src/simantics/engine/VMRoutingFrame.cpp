/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.SimAntics.Engine.VMRoutingFrame (see header for an overview)
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include "simantics/engine/VMRoutingFrame.h"
#include "common/VitaLotTrace.h"
#include "common/TS1RoutePolicy.h"
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
#include <functional>
#include "simantics/engine/Routing/TS1RoomGeometryCache.h"
#endif
#if defined(__vita__)
#include "common/VitaRouteTrace.h"
#endif
#include "simantics/engine/VMTS1WaterSupport.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMSimanticsException.h"
#include "simantics/engine/Routing/VMRectRouter.h"
#include "simantics/engine/Routing/VMTS1Locomotion.h"
#include "simantics/engine/Routing/VMTS1RoutePath.h"
#include "simantics/engine/Routing/VMTS1RouteWorld.h"
#include "app/ui/CheatState.h"
#include "simantics/engine/TS1SlotGeometry.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "common/utils/DirectionUtils.h"
#include "content/ContentManager.h"
#include <unordered_map>
#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <optional>
#include <tuple>

namespace FSO { namespace SimAntics { namespace Engine {
using namespace FSO::Files::Formats::IFF::Chunks;
using namespace FSO::SimAntics::Model;
using namespace FSO::SimAntics::Model::Routing;
using FSO::LotView::Model::LotTilePos;
using FSO::Common::Utils::DirectionUtils;
using st::Point;

uint16_t VMRoutingFrame::ROUTE_FAIL_TREE = 398;
uint32_t VMRoutingFrame::GOTO_GUID = 0x000007C4;
int16_t VMRoutingFrame::SHOO_INTERACTION = 3;
uint16_t VMRoutingFrame::SHOO_TREE = 4107;
int32_t VMRoutingFrame::WAIT_TIMEOUT = 10 * 30; //10 seconds
int32_t VMRoutingFrame::MAX_RETRIES = 10;

static VMEntity* NonNull(VMEntity* e) {
    if (e == nullptr) throw VMSimanticsException("Object reference not set to an instance of an object.", nullptr);
    return e;
}

int16_t VMRoutingFrame::WalkStyle() {
    return (InPool()) ? (int16_t)0 : Caller->GetValue(VMStackObjectVariable::WalkStyle);
}

int VMRoutingFrame::TS1GaitModelState() {
    if (WalkStyle() != 1) return 9;
    auto& avatar = *static_cast<VMAvatar*>(Caller);
    if (!TS1SharedModelRouting || !avatar.UsesTS1OriginalLocomotion() ||
        !avatar.OwnsTS1MotionRequest(this)) return 10;

    // The movement model keeps its selected gait on the final segment.
    // An existing foreground can also prevent switching to the run gait.
    const auto state = avatar.TS1AnimationController.ModelState;
    if (state == 10) return 10;
    if (WalkTo && WalkTo->empty()) {
        if (state == 9) return 9;
        // A turn can finish inside the stop window. The standing model
        // enters the walking loop before taking its next terminal step.
        if (state == 3 && avatar.TS1AnimationController.MotionForegroundTransfer &&
            avatar.TS1ModelMotion.StopDeadline > 0) return 9;
    }
    const auto* clip = avatar.CurrentAnimationState();
    return clip && clip->TS1ScriptInterruptible == 0 ? 9 : 10;
}

bool VMRoutingFrame::InPool() const {
    return IsPoolForLocomotion(*VM()->Context, Caller->Position());
}

void VMRoutingFrame::Init() {
    if (VM()->TS1) {
        TS1OriginalGraphRouting = VM()->TS1ObjectManagerOrderKnown;
        TS1PendingFootprint = static_cast<VMAvatar*>(Caller)->GetPersonData(VMPersonDataVariable::RouteFootprintMask);
        TS1PendingFootprintKnown = true;
    }
    ParentRoute = GetParentFrame();
    if (ParentRoute != nullptr) {
        AvatarsToConsider = ParentRoute->AvatarsToConsider;
    } else {
        for (auto obj : VM()->Entities) {
            auto colAvatar = dynamic_cast<VMAvatar*>(obj);
            if (colAvatar != nullptr && colAvatar->Thread != nullptr && colAvatar->Thread->Stack.size() > 0) {
                auto colTopFrame = colAvatar->Thread->Stack.back().get();
                if (colTopFrame != nullptr && colTopFrame->IsRoutingFrame()) {
                    auto colRoute = (VMRoutingFrame*)colTopFrame;
                    if (colRoute->WaitTime > 0) AvatarsToConsider.insert(colAvatar);
                }
            }
        }
    }
}

bool VMRoutingFrame::InitRoutes(SLOTItem* slot, VMEntity* target) {
    Init();

    Slot = slot;
    Target = target;
    auto found = AttemptRoute(nullptr);

    if (found == VMRouteFailCode::Success) return true;
    else HardFail(found, nullptr);
    return false;
}

bool VMRoutingFrame::InitRoutes(const std::vector<VMFindLocationResult>& choices) { //returns false if we can't find a single route
    Init();

    Choices.reset(new std::vector<VMFindLocationResult>(choices)); //should be ordered by most preferred first, with a little bit of random shuffling to keep things interesting for "wander"
    //style movements. Also includes flags dictating if this route goes through walls etc.
    auto found = VMRouteFailCode::NoValidGoals;
    while (found != VMRouteFailCode::Success && Choices->size() > 0) {
        found = AttemptRoute(std::make_shared<VMFindLocationResult>((*Choices)[0]));
        Choices->erase(Choices->begin());
    }

    if (found == VMRouteFailCode::Success) return true;
    else HardFail(found, nullptr);
    return false;
}

void VMRoutingFrame::InvalidateRoomRoute() {
    RoomRouteInvalid = true;
}

void VMRoutingFrame::InvalidateTS1LiveRoute() {
    if (TS1OriginalGraphRouting && TS1SharedModelRouting && Slot && Target &&
        (State == VMRoutingFrameState::BEGIN_TURN || State == VMRoutingFrameState::END_TURN ||
         State == VMRoutingFrameState::WALKING || State == VMRoutingFrameState::TURN_ONLY))
        ReplanOnLiveReturn = true;
}

void VMRoutingFrame::SoftFail(VMRouteFailCode code, VMEntity* blocker) {
    auto found = VMRouteFailCode::NoValidGoals;
    while (found != VMRouteFailCode::Success && Choices != nullptr && Choices->size() > 0) {
        found = AttemptRoute(std::make_shared<VMFindLocationResult>((*Choices)[0]));
        Choices->erase(Choices->begin());
    }

    if (found != VMRouteFailCode::Success) HardFail(code, blocker);
}

// TS1(sims): FreeSO VMRoutingFrame.IntersectsOurDestination.
bool VMRoutingFrame::IntersectsOurDestination(const VMFindLocationResult& target) const {
    if (CurRoute == nullptr) return false;
    if (target.Chair != nullptr && target.Chair == CurRoute->Chair) return true;
    auto pos = CurRoute->Position;
    auto tpos = target.Position;
    return tpos.x >= pos.x - 6 && tpos.x <= pos.x + 6 && tpos.y >= pos.y - 6 && tpos.y <= pos.y + 6; // C# VMObstacle.Contains
}

void VMRoutingFrame::HardFail(VMRouteFailCode code, VMEntity* blocker, bool allowFeedback) {
    ReplanOnLiveReturn = false;
    State = VMRoutingFrameState::FAILED;
    TS1MoveAsideWaiting = false;
    CancelTS1PassageRequest();
    auto avatar = (VMAvatar*)Caller;
    if (TS1SharedModelRouting && avatar->TS1ModelMotion.ModelUpdating && avatar->OwnsTS1MotionRequest(this)) {
        // The model produces a failure; the interpreter owns authored calls.
        // Keep the exact payload for the next script-stage dispatch/save.
        avatar->TS1ModelMotion.Status = 3;
        avatar->TS1ModelMotion.Outcome = 3;
        avatar->TS1ModelMotion.PendingFailureCode = static_cast<int16_t>(code);
        avatar->TS1ModelMotion.PendingFailureBlocker = blocker ? blocker->ObjectID : 0;
        return;
    }
    // The authored failure tree owns any object cooldown.
    if (allowFeedback && CallFailureTrees && ParentRoute == nullptr) {
        auto bhav = Global()->Resource->Get<BHAV>(ROUTE_FAIL_TREE);
        const auto depth=Thread->Stack.size();
        Thread->ExecuteSubRoutine(this, bhav, CodeOwner, Primitives::VMSubRoutineOperand((int16_t)code, (blocker == nullptr) ? (int16_t)0 : blocker->ObjectID, 0, 0));
        if (VM()->TS1 && !Thread->IsCheck && Thread->Stack.size()>depth) {
            auto target=VM()->GetObjectById(StackObjectID());
            if (target && !target->Dead) {
                auto child=Thread->Stack.back();
                child->Callee=target;child->StackObject=target;child->StackObjectRawID=target->ObjectID;
                Thread->AcquireTS1ObjectUse(target);
            }
        }
    }
    avatar->SetPersonData(VMPersonDataVariable::RouteResult, (int16_t)code);
    // ADDED(sims): diagnostics for simlife (ROUTE_DEBUG=1).
    static const bool routeDebug = getenv("ROUTE_DEBUG") != nullptr;
    if (routeDebug) printf("   [route] %s failed code %d target %s blocker %s\n", Caller->ToString().c_str(), (int)code,
        Target ? Target->ToString().c_str() : "-", blocker ? blocker->ToString().c_str() : "-");
}

bool VMRoutingFrame::DoRoomRoute(VMFindLocationResult* route) {
    Rooms.clear();
    auto* context = VM()->Context;

    LotTilePos dest;
    if (Slot != nullptr && Target != nullptr) {
        //take destination pos from object. Estimate room closeness using distance to object, not destination.
        dest = Target->Position();
    } else {
        if (route != nullptr) dest = route->Position;
        else return false; //???
    }

    auto destRoom = context->GetRoomAt(dest);
    auto myRoom = context->GetRoomAt(Caller->Position());
    std::unordered_map<uint16_t, std::vector<VMRoomPortal>> environmentEdges;
    std::unordered_map<int16_t, uint16_t> savedTargetRooms;

    // Relative routes use the original room partition. Keep the portal
    // identities in the existing checkpoint format, which uses RoomInfo.
    if (Slot != nullptr && Slot->RoutingPolicy == SLOTRoutingPolicy::TS1RelativePosition) {
        auto* actor = dynamic_cast<VMAvatar*>(Caller);
        if (!actor || context->IsOutOfBounds(Caller->Position()) || context->IsOutOfBounds(dest)) return false;
        const auto sourceEnvironment = context->GetEnvironmentRoomAt(Caller->Position());
        const auto destEnvironment = context->GetEnvironmentRoomAt(dest);
        const bool exceptionalRoom = (actor->GetPersonData(VMPersonDataVariable::IsGhost) & 1) ||
            (actor->GetPersonData(static_cast<VMPersonDataVariable>(84)) & 1);
        if (exceptionalRoom || sourceEnvironment == destEnvironment) {
            IgnoreRooms = false;
            return true;
        }
        if (!actor->GetFlag(VMEntityFlags::CanWalk)) return false;
        if (sourceEnvironment <= 0 || destEnvironment <= 0 ||
            sourceEnvironment > UINT16_MAX || destEnvironment > UINT16_MAX) return false;
        myRoom = uint16_t(sourceEnvironment);
        destRoom = uint16_t(destEnvironment);
        for (const auto& room : context->RoomInfo) {
            for (const auto& edge : room.Portals) {
                if (IgnoredRooms.count(edge)) continue;
                auto* part = VM()->GetObjectById(edge.ObjectID);
                if (!part || part->Dead || !part->MultitileGroup) continue;
                const auto from = context->GetEnvironmentRoomAt(part->Position());
                if (from <= 0 || from > UINT16_MAX) continue;
                for (auto* mate : part->MultitileGroup->Objects) {
                    if (!mate || mate == part || !mate->EntryPoints[15].ActionFunction ||
                        context->GetObjectRoom(mate) != edge.TargetRoom) continue;
                    const auto to = context->GetEnvironmentRoomAt(mate->Position());
                    if (!mate->Dead && to > 0 && to <= UINT16_MAX && to != from) {
                        environmentEdges[uint16_t(from)].emplace_back(edge.ObjectID, uint16_t(to));
                        savedTargetRooms.emplace(edge.ObjectID, edge.TargetRoom);
                    }
                    break;
                }
            }
        }
        if (environmentEdges.empty()) return false;
    }

    IgnoreRooms = (Slot != nullptr && (Slot->Rsflags & SLOTFlags::IgnoreRooms) > 0);

    if (destRoom == myRoom || IgnoreRooms) return true;
    else {
        // The original TS1 room search prices both sides of a doorway.
        // Its internal edges cost distance plus one; the two endpoints
        // (the Sim and the target) contribute distance only.
        const bool originalCosts = VM()->TS1 && TS1OriginalGraphRouting && Slot && Target;
        const bool targetHasZeroDistance = originalCosts && Target->Object && Target->Object->OBJ &&
            Target->Object->OBJ->ObjectType == OBJDType::SimType;
        const auto distance = [&](const LotTilePos& from, const LotTilePos& to) {
            if (!originalCosts) return GetDist(from, to);
            const double dx = (from.x - to.x) / 16.0;
            const double dy = (from.y - to.y) / 16.0;
            const double dz = (from.Level - to.Level) * 20.0;
            return std::sqrt(dx * dx + dy * dy + dz * dz);
        };
        const auto distanceToTarget = [&](const LotTilePos& from) {
            return targetHasZeroDistance ? 0.0 : distance(from, dest);
        };
        const auto pairedExit = [&](VMEntity& entrance, const VMRoomPortal& portal) -> VMEntity* {
            if (!entrance.MultitileGroup) return nullptr;
            const auto room = environmentEdges.empty() ? portal.TargetRoom : savedTargetRooms.at(portal.ObjectID);
            for (auto* other : entrance.MultitileGroup->Objects) {
                if (other && other != &entrance && !other->Dead && other->EntryPoints[15].ActionFunction &&
                    context->GetObjectRoom(other) == room) return other;
            }
            return nullptr;
        };

        std::vector<VMRoomPortal> openSet; //we use this like a queue, but we need certain functions for sorted queue that are only provided by list.
        std::unordered_set<VMRoomPortal> closedSet;

        std::unordered_map<VMRoomPortal, double> gScore;
        std::unordered_map<VMRoomPortal, double> fScore;
        struct PortalArrival {
            LotTilePos position;
            size_t firstPortal;
        };
        std::unordered_map<VMRoomPortal, PortalArrival> sourceArrivals;
        std::unordered_map<VMRoomPortal, VMRoomPortal> parents;

        auto StartPortal = VMRoomPortal(Caller->ObjectID, myRoom); //consider the sim as a portal to this room (as a starting point)
        openSet.push_back(StartPortal);
        gScore[StartPortal] = 0;
        if (originalCosts) sourceArrivals.emplace(StartPortal, PortalArrival{Caller->Position(), 0});
        fScore[StartPortal] = distanceToTarget(Caller->Position());

        auto sortedInsert = [&](const VMRoomPortal& portal) {
            auto myScore = fScore[portal];
            for (size_t i = 0; i < openSet.size(); i++) {
                const auto& queued = openSet[i];
                if (myScore < fScore[queued] || (originalCosts && myScore == fScore[queued] &&
                    sourceArrivals.at(portal).firstPortal < sourceArrivals.at(queued).firstPortal)) {
                    openSet.insert(openSet.begin() + i, portal);
                    return;
                }
            }
            openSet.push_back(portal);
        };

        while (openSet.size() != 0) {
            auto current = openSet[0];
            openSet.erase(openSet.begin());

            if (current.TargetRoom == destRoom) {
                //this portal gets us to the room.
                while (current != StartPortal) //push previous portals till we get to our first "portal", the sim in its current room (we have already "traversed" this portal)
                {
                    Rooms.emplace_back(current.ObjectID, environmentEdges.empty()
                        ? current.TargetRoom : savedTargetRooms.at(current.ObjectID));
                    current = parents[current];
                }
                return true;
            }

            closedSet.insert(current);

            const std::vector<VMRoomPortal>* portals = nullptr;
            if (!environmentEdges.empty()) {
                auto found = environmentEdges.find(current.TargetRoom);
                if (found != environmentEdges.end()) portals = &found->second;
            } else if (current.TargetRoom < context->RoomInfo.size()) {
                portals = &context->RoomInfo[current.TargetRoom].Portals;
            }
            if (!portals) continue;

            const auto arrival = originalCosts ? sourceArrivals.at(current).position :
                NonNull(VM()->GetObjectById(current.ObjectID))->Position();
            for (size_t index = 0; index < portals->size(); ++index) {
                const auto& portal = (*portals)[index];
                if (closedSet.count(portal) || (environmentEdges.empty() && IgnoredRooms.count(portal))) continue;

                auto* entrance = VM()->GetObjectById(portal.ObjectID);
                if (originalCosts && (!entrance || entrance->Dead)) continue;
                const auto entry = NonNull(entrance)->Position();
                auto exit = entry;
                auto gFromCurrent = gScore[current] + distance(arrival, entry);
                const auto firstPortal = !originalCosts || current == StartPortal ? index :
                    sourceArrivals.at(current).firstPortal;
                if (originalCosts) {
                    const auto* mate = pairedExit(*entrance, portal);
                    if (!mate) continue;
                    exit = mate->Position();
                    gFromCurrent += distance(entry, exit) + 1.0;
                    if (current != StartPortal) gFromCurrent += 1.0;
                }
                auto newcomer = std::find(openSet.begin(), openSet.end(), portal) == openSet.end();

                if (newcomer || gFromCurrent < gScore[portal] || (originalCosts &&
                    gFromCurrent == gScore[portal] && firstPortal < sourceArrivals.at(portal).firstPortal)) {
                    parents[portal] = current; //best parent for now
                    if (originalCosts) sourceArrivals.insert_or_assign(portal, PortalArrival{exit, firstPortal});
                    gScore[portal] = gFromCurrent;
                    fScore[portal] = gFromCurrent + distanceToTarget(exit);
                    if (newcomer) { //add and move to relevant position
                        sortedInsert(portal);
                    } else { //remove and reinsert to refresh sort
                        openSet.erase(std::find(openSet.begin(), openSet.end(), portal));
                        sortedInsert(portal);
                    }
                }
            }
        }

        return false;
    }
}

VMRouteFailCode VMRoutingFrame::AttemptRoute(std::shared_ptr<VMFindLocationResult> route) { //returns false if there is no room portal route to the destination room.
    //if route is not null, we are on a DIRECT route, where either the SLOT has been resolved or a route has already been passed to us.
    //resets some variables either way, so that the route can start again.

    CurRoute = route;

    WalkTo = nullptr; //reset routing state
    AttemptedChair = false;
    TurnTweak = 0;

    return (DoRoomRoute(route.get())) ? VMRouteFailCode::Success : VMRouteFailCode::NoRoomRoute;
}

namespace {
struct TS1PlannedWalk {
    Point Start;
    uint32_t Candidate;
    std::vector<Point> Points;
};

#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
// Passage retries can ask the same bounded graph question in one tick.
// Keep only exhausted searches. The graph's ordered input is the key;
// blocker removal, movement or a change in authored priority misses it.
class TS1ExhaustedSearchMemo {
    struct Entry {
        Point Start;
        Routing::TS1RouteGraphOptions Options;
        int64_t Budget;
        std::vector<Routing::TS1RouteRect> Weights;
        std::vector<Routing::TS1RouteGraphGoal> Goals;
    };
    static constexpr size_t MaxWeights = 2048;
    static constexpr size_t MaxGoals = 64;
    // A bounded, thread-local history can survive a lot switch. It holds
    // only ordered geometry and graph options, never VM or object pointers.
    static constexpr size_t NormalSlots=3, SessionSlots=6;
    std::array<std::optional<Entry>,SessionSlots> History;
    bool Session=false;
    const VMContext* Context = nullptr;
    int64_t Tick = -1;
    size_t Next = 0;

    static bool EqualRect(const Routing::TS1RouteRect& a, const Routing::TS1RouteRect& b) {
        return a.X1==b.X1 && a.Y1==b.Y1 && a.X2==b.X2 && a.Y2==b.Y2 && a.Weight==b.Weight;
    }
    static auto OptionsKey(const Routing::TS1RouteGraphOptions& o) {
        return std::tie(o.LimitSize,o.LimitAspect,o.Refine,o.AppendGoalCenter,o.MaxSize,
                        o.MaxAspect,o.DefaultWeight,o.MaxRegions,o.MaxNodes,o.MaxEdges);
    }
public:
    void Enter(const VMContext& context) {
        const auto tick = context.Clock->Ticks;
        const bool session = FSO::Common::TS1RoutePolicy::RememberAcrossVisits;
        if (Session==session && (session || (Context==&context && Tick==tick))) return;
        Session=session;
        History={};
        Next=0;
        Context=session ? nullptr : &context;
        Tick=tick;
    }

    bool Contains(Point start, const Routing::TS1RouteGraphOptions& options, int64_t budget,
                  const std::vector<Routing::TS1RouteRect>& first,
                  const std::vector<Routing::TS1RouteRect>& second,
                  const std::vector<Routing::TS1RouteGraphGoal>& goals) const {
        return std::any_of(History.begin(),History.end(),[&](const auto& entry) {
            return entry && entry->Start==start && OptionsKey(entry->Options)==OptionsKey(options) &&
                entry->Budget==budget &&
                entry->Weights.size()==first.size()+second.size() && entry->Goals.size()==goals.size() &&
                std::equal(goals.begin(),goals.end(),entry->Goals.begin(),[](const auto& a,const auto& b) {
                    return a.OriginalIndex==b.OriginalIndex && EqualRect(a.Rect,b.Rect);
                }) &&
                std::equal(first.begin(),first.end(),entry->Weights.begin(),EqualRect) &&
                std::equal(second.begin(),second.end(),entry->Weights.begin()+first.size(),EqualRect);
        });
    }

    void Remember(Routing::TS1RouteGraphState& graph, int64_t budget) {
        // Keep the same aggregate vector capacity ceilings as the tick memo.
        const size_t scale=Session ? SessionSlots/NormalSlots : 1;
        if (graph.Weights.capacity()>MaxWeights/scale || graph.Goals.capacity()>MaxGoals/scale) return;
        History[Next]=Entry{graph.Start,graph.Options,budget,std::move(graph.Weights),std::move(graph.Goals)};
        Next=(Next+1)%(Session ? SessionSlots : NormalSlots);
    }
};
#endif

std::optional<TS1PlannedWalk> FindTS1OriginalPath(VMAvatar& caller,
        const std::vector<VMFindLocationResult>& candidates, int32_t maximumScore,
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        VMAvatar* ignoredBlocker = nullptr, const std::function<bool()>& canRequest = {}) {
#else
        VMAvatar* ignoredBlocker = nullptr) {
#endif
    using namespace Routing;
    if (candidates.empty()) return std::nullopt;
    auto& context = *caller.Thread->Context;
    const auto position=caller.Position();
    const auto room=context.GetEnvironmentRoomAt(position);
    if (room<=0 || size_t(room)>=context.EnvironmentRooms.size()) return std::nullopt;
    const auto& roomRecord=context.EnvironmentRooms[room];
    const bool exceptional=(caller.GetPersonData(VMPersonDataVariable::IsGhost)&1) ||
        (caller.GetPersonData(static_cast<VMPersonDataVariable>(84))&1);
    TS1RouteSceneInput scene;
    scene.RoomRouteFlag72=roomRecord.Outside;
#if defined(__vita__)
    namespace trace=FSO::Common::VitaRouteTrace;
    if(trace::Enabled)++trace::Current.Queries;
#endif
    if (!exceptional) {
#if defined(__vita__)
        trace::Timer timer(trace::Current.Scene);
#endif
        scene=TS1CollectRouteRoomScene(caller,true,simapp::CheatState::Get().MoveObjects);
    }
    const bool ordinaryStyle=caller.GetValue(VMStackObjectVariable::WalkStyle)==0;
    scene.OptionalPhaseRequested=ordinaryStyle || !scene.RoomRouteFlag72;
    std::vector<TS1RouteRect> weightsA,weightsB;
    if (!exceptional) {
        {
#if defined(__vita__)
            trace::Timer timer(trace::Current.Obstacles);
#endif
            weightsA=TS1CollectRouteObjectObstacles(caller, ignoredBlocker);
        }
        auto built=[&]{
#if defined(__vita__)
            trace::Timer timer(trace::Current.Build);
#endif
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
            if (FSO::Common::TS1RoutePolicy::BatchFrontier) {
                static thread_local TS1RoomGeometryCache rooms;
                return rooms.Build(scene);
            }
#endif
            return BuildTS1RouteScene(scene);
        }();
        if (built.Status!=TS1RouteSceneStatus::Ready) return std::nullopt;
        weightsB=std::move(built.Rectangles);
    }
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    // Slot scoring consumes RNG and obstacle check trees can mutate queues.
    // Only the graph itself is pure. Recheck admission after those effects.
    if (canRequest && !canRequest()) return std::nullopt;
#endif
    std::vector<TS1RouteGraphGoal> goals;
    for (size_t i=0;i<candidates.size();++i) {
        const auto& goal=candidates[i];
        if (goal.Score<=0) continue;
        const int32_t x=goal.Position.x,y=goal.Position.y;
        goals.push_back({{x,y,x+1,y+1,TS1SlotGoalPenalty(maximumScore,int32_t(goal.Score))},uint32_t(i)});
    }
    if (goals.empty()) return std::nullopt;
    const auto halfTiles=roomRecord.Environment.HalfTiles;
    const auto tileCount=halfTiles/2;
    const float density=halfTiles ? float(TS1RouteRoomObjectCount(caller))/float(halfTiles)
        : std::numeric_limits<float>::infinity();
    TS1RouteGraphOptions options;
    options.DefaultWeight=ordinaryStyle && scene.RoomRouteFlag72 ? 3 : 0;
    options.MaxSize=64;
    options.LimitSize=exceptional || (double(density)<=0.2 && tileCount>99);
    if (options.LimitSize) options.MaxSize=128;
    const int64_t budget=std::min<int64_t>(1000,int64_t(tileCount)*goals.size()+50);
    VMTS1RouteGraph graph;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    struct ScratchScope {
        VMTS1RouteGraph& Graph;
        ~ScratchScope() { Graph.ReleaseSearchStorage(); }
    } scratch{graph};
#endif
    graph.EnableIndexedWeights(FSO::Common::TS1RoutePolicy::UseIndexedWeights());
    const st::Point start(position.x,position.y);
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    TS1ExhaustedSearchMemo* exhausted = nullptr;
    if (FSO::Common::TS1RoutePolicy::UseExhaustedSearchMemo()) {
        static thread_local TS1ExhaustedSearchMemo memo;
        memo.Enter(context);
        exhausted = &memo;
    }
#endif
    const auto run=[&](TS1RouteGraphOptions config) {
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        if (exhausted && exhausted->Contains(start,config,budget,weightsA,weightsB,goals))
            return false;
#endif
        const bool begun=[&]{
#if defined(__vita__)
            trace::Timer timer(trace::Current.Begin);
#endif
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
            // The unrestricted pass above must have succeeded on these
            // exact inputs. Never carry the grid over to a retry or a new Sim.
            if (config.LimitSize && tileCount>=257 && config.MaxSize==128 &&
                FSO::Common::TS1RoutePolicy::ReusePassGrid)
                return graph.BeginLimitedPass();
#endif
            return graph.Begin(start,goals,weightsA,weightsB,config);
        }();
        if (!begun) return false;
        const auto withinBudget=[&]{return int64_t(graph.State.SearchSteps+graph.State.RefineSteps)<=budget;};
        {
#if defined(__vita__)
            trace::Timer timer(trace::Current.Search);
#endif
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
            if (FSO::Common::TS1RoutePolicy::BatchFrontier) graph.SearchThrough(budget);
            else
#endif
                while (graph.State.Stage==TS1RouteGraphStage::Searching&&withinBudget()) graph.Step();
        }
        {
#if defined(__vita__)
            trace::Timer timer(trace::Current.Refine);
#endif
            while (graph.State.Stage==TS1RouteGraphStage::Refining&&withinBudget()) graph.Step();
        }
#if defined(__vita__)
        if(trace::Enabled){
            auto& s=trace::Current;++s.GraphRuns;s.Weights+=graph.State.Weights.size();
            s.Regions+=graph.State.Regions.size();s.Nodes+=graph.State.Nodes.size();s.Growth+=graph.State.GrowthAttempts;
            s.SearchSteps+=graph.State.SearchSteps;s.RefineSteps+=graph.State.RefineSteps;
        }
#endif
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        if (exhausted && graph.State.Stage==TS1RouteGraphStage::Searching && !withinBudget()) {
            exhausted->Remember(graph.State,budget);
            return false;
        }
#endif
        return !graph.State.Points.empty() && (graph.State.Stage==TS1RouteGraphStage::Done ||
                                              graph.State.Stage==TS1RouteGraphStage::Refining);
    };
    // DVD first checks an unrestricted graph on large sparse rooms. A failed
    // first pass is terminal; a successful one is rebuilt with limited growth.
    if (tileCount>=257 && options.LimitSize) {
        auto unlimited=options;unlimited.LimitSize=false;
        if (!run(unlimited)) return std::nullopt;
    }
    if (!run(options)) return std::nullopt;
    const auto selected=graph.SelectedOriginalIndex();
    if (selected>=candidates.size()) return std::nullopt;
    return TS1PlannedWalk{start,selected,std::move(graph.State.Points)};
}
}

bool VMRoutingFrame::AttemptTS1OriginalWalk() {
    if (!Slot || !CurRoute || !TS1MaximumScoreKnown) return false;
    std::vector<VMFindLocationResult> candidates{*CurRoute};
    if (Choices) candidates.insert(candidates.end(),Choices->begin(),Choices->end());
    auto plan = FindTS1OriginalPath(*static_cast<VMAvatar*>(Caller), candidates, TS1MaximumScore);
    if (!plan) return false;
    const auto selected = plan->Candidate;
    CurRoute=std::make_shared<VMFindLocationResult>(candidates[selected]);
    if (!Choices) Choices=std::make_unique<std::vector<VMFindLocationResult>>();
    Choices->clear();
    for (size_t i=0;i<candidates.size();++i) if (i!=selected) Choices->push_back(candidates[i]);
    CurrentWaypoint=LotTilePos::OUT_OF_WORLD;
    const auto start = plan->Start;
    if (start==st::Point(CurRoute->Position.x,CurRoute->Position.y)) {
        State=VMRoutingFrameState::TURN_ONLY;return true;
    }
    WalkTo=std::make_shared<std::list<st::Point>>(plan->Points.begin(),plan->Points.end());
    // Refined routes can repeat the start. A stationary first segment does
    // not supply a travel heading and would trigger a turn towards north.
    while (!WalkTo->empty() && WalkTo->front()==start) WalkTo->pop_front();
    if (WalkTo->empty()) return false;
    AdvanceWaypoint();return true;
}

bool VMRoutingFrame::AttemptWalk() {
    if (VM()->TS1 && TS1OriginalGraphRouting && Slot) return AttemptTS1OriginalWalk();
    //find shortest path to destination tile. Simple A* pathfind.
    //portals are used to traverse floors, so we do not care about the floor each point is on.
    //when evaluating possible adjacent tiles we use the Caller's current floor.

    LotTilePos startPos = Caller->Position();
    CurrentWaypoint = LotTilePos::OUT_OF_WORLD;
    auto myRoom = VM()->Context->GetRoomAt(startPos);
    if (myRoom >= VM()->Context->RoomInfo.size()) return false;

    auto& roomInfo = VM()->Context->RoomInfo[myRoom];
    std::vector<VMObstacle> obstacles;

    int bx = (roomInfo.Room.Bounds.X - 1) << 4;
    int by = (roomInfo.Room.Bounds.Y - 1) << 4;
    int width = (roomInfo.Room.Bounds.Width + 2) << 4;
    int height = (roomInfo.Room.Bounds.Height + 2) << 4;
    obstacles.push_back(VMObstacle(bx - 16, by - 16, bx + width + 16, by));
    obstacles.push_back(VMObstacle(bx - 16, by + height, bx + width + 16, by + height + 16));

    obstacles.push_back(VMObstacle(bx - 16, by - 16, bx, by + height + 16));
    obstacles.push_back(VMObstacle(bx + width, by - 16, bx + width + 16, by + height + 16));

    auto ents = roomInfo.Entities; //copy: entry points may change room membership
    for (auto obj : ents) {
        auto ft = obj->Footprint.get();

        auto flags = (VMEntityFlags)obj->GetValue(VMStackObjectVariable::Flags);
        std::vector<int16_t> a1 = { obj->ObjectID, 0, 0, 0 };
        std::vector<int16_t> a2 = { Caller->ObjectID, 0, 0, 0 };
        if (obj != Caller && ft != nullptr &&
            (dynamic_cast<VMGameObject*>(obj) != nullptr || AvatarsToConsider.count(dynamic_cast<VMAvatar*>(obj))) &&
            ((flags & VMEntityFlags::DisallowPersonIntersection) > 0 || (flags & VMEntityFlags::AllowPersonIntersection) == 0)
            && (!(Caller->ExecuteEntryPoint(5, VM()->Context, true, obj, &a1)
                || obj->ExecuteEntryPoint(5, VM()->Context, true, Caller, &a2))))
            obstacles.push_back(VMObstacle(ft->x1 - 3, ft->y1 - 3, ft->x2 + 3, ft->y2 + 3));
    }

    obstacles.insert(obstacles.end(), roomInfo.Room.WallObs.begin(), roomInfo.Room.WallObs.end());
    if (!IgnoreRooms) obstacles.insert(obstacles.end(), roomInfo.Room.RoomObs.begin(), roomInfo.Room.RoomObs.end());

    auto startPoint = Point((int)startPos.x, (int)startPos.y);
    auto endPoint = Point((int)CurRoute->Position.x, (int)CurRoute->Position.y);

    // FIX(sims) QA2: two Sims meeting in a doorway stop on the wall line (shooed mid-portal), each a few units inside
    // the wall / other room's obstacle of its own room. Every later route then failed at once ("start inside an
    // obstacle") and both stood there until they starved (CAS family, house 1: Alice/Cid 2 game days, all motives
    // -100). A start point less than 3/4 tile inside an obstacle is nudged out to the nearest free point of the same
    // room (at most 12 units, invisible) before routing; deeper overlaps still fail as before.
    for (int pass = 0; pass < 2; pass++) {
        const VMObstacle* inside = nullptr;
        for (auto& rect : obstacles) if (rect.HardContains(startPoint)) { inside = &rect; break; }
        if (inside == nullptr) break;
        bool moved = false;
        if (pass == 0) {
            const Point cands[4] = { Point(inside->x1 - 1, startPoint.Y), Point(inside->x2 + 1, startPoint.Y),
                                     Point(startPoint.X, inside->y1 - 1), Point(startPoint.X, inside->y2 + 1) };
            int best = -1, bestD = 13;
            for (int c = 0; c < 4; c++) {
                int d = std::abs(cands[c].X - startPoint.X) + std::abs(cands[c].Y - startPoint.Y);
                if (d >= bestD) continue;
                LotTilePos np((int16_t)cands[c].X, (int16_t)cands[c].Y, startPos.Level);
                if (VM()->Context->GetRoomAt(np) != myRoom) continue;
                bool free = true;
                for (auto& r2 : obstacles) if (r2.HardContains(cands[c])) { free = false; break; }
                if (!free) continue;
                best = c; bestD = d;
            }
            if (best >= 0) {
                auto storedDir = ((VMAvatar*)Caller)->RadianDirection();
                LotTilePos np((int16_t)cands[best].X, (int16_t)cands[best].Y, startPos.Level);
                auto res = Caller->SetPosition(np, VM()->TS1 ? Caller->Direction() : FSO::LotView::Model::Direction::NORTH, VM()->Context);
                ((VMAvatar*)Caller)->RadianDirection(storedDir);
                if (res.Status == VMPlacementError::Success) { startPos = np; startPoint = cands[best]; moved = true; }
            }
        }
        if (!moved) return false;
    }

    std::vector<VMObstacle*> map;
    for (auto& o : obstacles) map.push_back(&o);
    Routing::VMRectRouter router(map);

    // DVD482558 searches all admitted goals together, for authored OP45 as
    // well as generated OP27 descriptors. Preserve candidate order on ties.
    if (Slot != nullptr && (VM()->TS1 || Slot->RoutingPolicy == SLOTRoutingPolicy::TS1RelativePosition)) {
        std::vector<VMFindLocationResult> candidates{*CurRoute};
        if (Choices != nullptr) candidates.insert(candidates.end(), Choices->begin(), Choices->end());
        double maxScore = candidates.front().Score;
        for (const auto& goal : candidates) maxScore = std::max(maxScore, goal.Score);
        std::vector<Routing::VMWeightedGoal> goals;
        std::vector<size_t> candidateIndices;
        for (size_t i=0; i<candidates.size(); ++i) {
            const auto& goal = candidates[i];
            if (VM()->TS1 && goal.Score <= 0) continue;
            const auto penalty = VM()->TS1
                ? TS1SlotGoalPenalty(int32_t(maxScore), int32_t(goal.Score))
                : int32_t(16 * (maxScore - goal.Score));
            goals.push_back({Point(goal.Position.x, goal.Position.y), penalty, VM()->TS1});
            candidateIndices.push_back(i);
        }
        auto selected = router.Route(startPoint, goals);
        if (selected.Path == nullptr || selected.Goal >= candidateIndices.size()) return false;
        const auto selectedIndex = candidateIndices[selected.Goal];
        CurRoute = std::make_shared<VMFindLocationResult>(candidates[selectedIndex]);
        if (Choices == nullptr) Choices = std::make_unique<std::vector<VMFindLocationResult>>();
        Choices->clear();
        for (size_t i = 0; i < candidates.size(); ++i)
            if (i != selectedIndex) Choices->push_back(candidates[i]);
        endPoint = Point(CurRoute->Position.x, CurRoute->Position.y);
        if (startPoint == endPoint) {
            State = VMRoutingFrameState::TURN_ONLY;
            return true;
        }
        WalkTo = std::move(selected.Path);
        if (!WalkTo->empty() && WalkTo->front() == startPoint) WalkTo->pop_front();
        if (WalkTo->empty()) return false;
        AdvanceWaypoint();
        return true;
    }

    if (startPoint == endPoint) {
        State = VMRoutingFrameState::TURN_ONLY;
        return true;
    }

    WalkTo = router.Route(startPoint, endPoint);
    if (WalkTo != nullptr) {
        if (WalkTo->front() != endPoint) WalkTo->pop_front();
        AdvanceWaypoint();
    }
    return (WalkTo != nullptr);
}

double VMRoutingFrame::GetDist(const LotTilePos& pos1, const LotTilePos& pos2) {
    return std::sqrt(std::pow(pos1.x - pos2.x, 2) + std::pow(pos1.y - pos2.y, 2)) / 16.0 + std::abs(pos1.Level - pos2.Level) * 10;
}

const VMEntity* VMRoutingFrame::PendingTS1Chair() const {
    return State == VMRoutingFrameState::INITIAL && AttemptedChair && CurRoute ? CurRoute->Chair : nullptr;
}

bool VMRoutingFrame::PushEntryPoint(int32_t entryPoint, VMEntity* ent, std::optional<uint8_t> chairExit) {
    if (ent == nullptr) return false;
    if (ent->EntryPoints[entryPoint].ActionFunction != 0) {
        bool Execute;
        if (ent->EntryPoints[entryPoint].ConditionFunction != 0) //check if we can definitely execute this...
        {
            auto Behavior = ent->GetBHAVWithOwner(ent->EntryPoints[entryPoint].ConditionFunction, VM()->Context);
            if (Behavior != nullptr) {
                auto frame = std::make_shared<VMStackFrame>();
                frame->Caller = Caller;
                frame->Callee = ent;
                frame->CodeOwner = Behavior->owner;
                frame->StackObject = ent;
                frame->Routine = VM()->Assemble(Behavior->bhav);
                frame->Args.assign(4, 0);
                Execute = (VMThread::EvaluateCheck(VM()->Context, Caller, frame) == VMPrimitiveExitCode::RETURN_TRUE);
            }
            else Execute = true;
        } else {
            Execute = true;
        }

        if (Execute) {
            //push it onto our stack, except now the object owns our soul! when we are returned to we can evaluate the result and determine if the action failed.
            auto Behavior = ent->GetBHAVWithOwner(ent->EntryPoints[entryPoint].ActionFunction, VM()->Context);
            if (Behavior == nullptr) return false; //invalid id
            auto routine = VM()->Assemble(Behavior->bhav);
            auto childFrame = std::make_shared<VMStackFrame>();
            childFrame->Routine = routine;
            childFrame->Caller = Caller;
            childFrame->Callee = ent;
            childFrame->CodeOwner = Behavior->owner;
            childFrame->StackObject = ent;
            childFrame->ActionTree = ActionTree;
            childFrame->Args.assign(routine->Arguments, 0);
            if (chairExit) {
                childFrame->Args.resize(std::max(size_t(4), childFrame->Args.size()), 0);
                childFrame->Args[0] = *chairExit;
            }
            if (VM()->TS1 && TS1PendingFootprintKnown)
                static_cast<VMAvatar*>(Caller)->SetPersonData(VMPersonDataVariable::RouteFootprintMask, 0);
            if (!Thread->Push(childFrame)) return false;
            if (VM()->TS1 && !Thread->IsCheck)
                Thread->AcquireTS1ObjectUse(ent);
            if (chairExit)
                static_cast<VMAvatar*>(Caller)->SetPersonData(VMPersonDataVariable::RouteEntryFlags, *chairExit);
            return true;
        } else {
            return false; //could not execute portal function. todo: re-evaluate room route
        }
    } else {
        return false;
    }
}

bool VMRoutingFrame::UsesTS1SourceLocomotion() const {
    return VM()->TS1 && TS1SourceLocomotion;
}

bool VMRoutingFrame::UsesTS1SourceTurning() const {
    return UsesTS1SourceLocomotion() && TS1SourceModelRouting;
}

bool VMRoutingFrame::UsesTS1SourceLookahead() const {
    return UsesTS1SourceLocomotion() && TS1SourceModelRouting;
}

bool VMRoutingFrame::HasTS1MoveAsideSlot() const {
    auto* destination = dynamic_cast<const VMGameObject*>(Target);
    return OwnedSlot && destination && !destination->Dead && destination->TS1MoveAsideSlot;
}

bool VMRoutingFrame::IsTS1MoveAsideRouteTo(const VMEntity* destination) const {
    return Target == destination && HasTS1MoveAsideSlot();
}

int VMRoutingFrame::TS1MotionModelState() {
    auto avatar = static_cast<VMAvatar*>(Caller);
    if (TS1SharedModelRouting && avatar->UsesTS1OriginalLocomotion()
        && (avatar->TS1AnimationController.MotionTransitionKnown
            || avatar->TS1AnimationController.ModelState == 12))
        return avatar->TS1AnimationController.ModelState;
    switch (State) {
        case VMRoutingFrameState::BEGIN_TURN:
        case VMRoutingFrameState::END_TURN: return 4;
        case VMRoutingFrameState::TURN_ONLY:
            // The rate update precedes the final turn, so an owned
            // terminal anchor still reports its gait, including after
            // reconstruction from a classic save.
            if (TS1OriginalGraphRouting && TS1SharedModelRouting &&
                avatar->OwnsTS1MotionRequest(this))
                return TS1GaitModelState();
            return 4;
        case VMRoutingFrameState::WALKING:
        case VMRoutingFrameState::SHOOED: {
            const int gait = TS1GaitModelState();
            // The new model first computes its rate in the stationary
            // state, then chooses its gait using the old foreground.
            if (gait == 9 && WalkStyle() == 1 && avatar->TS1AnimationController.ModelState == 3)
                return 3;
            return gait;
        }
        default: return 3;
    }
}

bool VMRoutingFrame::StartTS1RouteMotion(VMAvatar& avatar) {
    std::vector<Routing::TS1MotionPoint> path;
    path.push_back({Caller->Position().x, Caller->Position().y});
    if (CurrentWaypoint != LotTilePos::OUT_OF_WORLD)
        path.push_back({CurrentWaypoint.x, CurrentWaypoint.y});
    if (WalkTo) for (const auto& point : *WalkTo) path.push_back({point.X, point.Y});
    if (path.size() == 1) path.push_back(path.front());
    const auto goal = CurRoute ? CurRoute->Position : Caller->Position();
    path.back() = {goal.x, goal.y};
    // The orientation point is not traversed. The planner still owns
    // segment geometry; the request owns its immutable input copy.
    if (TS1OriginalGraphRouting && Slot && Target && CurRoute) {
        const auto heading=[](VMEntity* entity) {
            const auto flags=unsigned(entity->Direction());
            for (unsigned i=0;i<8;++i) if (flags==(1u<<i)) return i;
            return 0u;
        };
        Routing::TS1RouteFacing facing;
        facing.Facing=int32_t(Slot->Facing);facing.Flags=uint32_t(Slot->Rsflags);
        facing.Target={Target->Position().x,Target->Position().y};
        facing.TargetHeading=heading(Target);facing.CallerHeading=heading(Caller);
        if (!Routing::TS1AppendRouteFacing(path,facing)) {
            HardFail(VMRouteFailCode::NoPath,nullptr);
            return false;
        }
        const auto& physical=path[path.size()-2];const auto& orientation=path.back();
        CurRoute->RadianDirection=std::atan2(float(int64_t(orientation.X)-physical.X),
            -float(int64_t(orientation.Y)-physical.Y));
        // FaceAnywhere is resolved only after the selected physical
        // path supplies its last approach segment (DVD45c4fa).
        CurRoute->FaceAnywhere=false;
    } else {
        const double heading = CurRoute && !CurRoute->FaceAnywhere ? CurRoute->RadianDirection : Caller->RadianDirection();
        path.push_back({int32_t(goal.x + std::sin(heading) * 16), int32_t(goal.y - std::cos(heading) * 16)});
    }

    if (!avatar.StartTS1MotionRequest(this, Routing::TS1MotionKind::Route, path)) return false;
    if (TS1OriginalGraphRouting && State == VMRoutingFrameState::TURN_ONLY && Slot &&
        Slot->RoutingPolicy == SLOTRoutingPolicy::TS1RelativePosition && !InPool() &&
        !avatar.GetPersonData(VMPersonDataVariable::IsSwimming)) {
        // The model starts a fresh route from the published eight-way
        // heading. A preceding body turn can leave a fractional heading
        // even when a classic save supplied no movement step history.
        avatar.Direction(avatar.Direction());
        avatar.TS1ModelMotion.TargetHeading = avatar.RadianDirection();
    }
    return true;
}

static bool TS1RouteModelAllowsIdle(const VMAvatar& avatar);

static bool TS1RouteMadeProgress(const LotTilePos& position, const Routing::TS1MotionPoint& start) {
    const int64_t dx = int64_t(position.x) - start.X;
    const int64_t dy = int64_t(position.y) - start.Y;
    return dx * dx + dy * dy > 64;
}

bool VMRoutingFrame::ReplanTS1FromCurrentPosition() {
    if (!Slot || !Target) return false;
    ReplanOnLiveReturn = false;
    // Re-enter slot planning from the last accepted position. The old
    // destination choices can be stale after a collision.
    WalkTo.reset();
    CurrentWaypoint = LotTilePos::OUT_OF_WORLD;
    Choices.reset();
    CurRoute.reset();
    TS1MaximumScore = -1;
    TS1MaximumScoreKnown = false;
    AttemptedChair = false;
    State = VMRoutingFrameState::INITIAL;
    return true;
}

bool VMRoutingFrame::IsTS1UnplacedRouteTarget(LotTilePos position) {
    return position == LotTilePos::OUT_OF_WORLD || position == LotTilePos(-16, -16, 1);
}

bool VMRoutingFrame::IsTS1WalkWithLostTarget(const VMThread& thread, bool targetOutside) const {
    const auto& stack = thread.Stack;
    if (!targetOutside || stack.size() < 2 || stack.back().get() != this)
        return false;
    const auto& owner = *stack[stack.size() - 2];
    return TS1OriginalGraphRouting && TS1SharedModelRouting && UsesTS1SourceLookahead() && !thread.IsCheck &&
        State == VMRoutingFrameState::WALKING && !ParentRoute && !PassageWait && !TS1MoveAsideWaiting &&
        WaitTime == 0 && HeldResult == -1 && WalkTo && CurRoute && !CurRoute->Chair && !RoomRouteInvalid &&
        !owner.IsRoutingFrame() && owner.Routine && owner.StackObject == Target && owner.Thread == &thread &&
        owner.InstructionPointer < owner.Routine->Instructions.size() && owner.Routine->Instructions[owner.InstructionPointer].Opcode == 45;
}

bool VMRoutingFrame::CanRetainTS1WalkAfterTargetLoss() const {
    auto* avatar = static_cast<VMAvatar*>(Caller);
    if (!Thread || !avatar ||
        !IsTS1WalkWithLostTarget(*Thread, Target && IsTS1UnplacedRouteTarget(Target->Position())))
        return false;
    const auto& model = avatar->TS1ModelMotion;
    return !InPool() && avatar->UsesTS1OriginalLocomotion() && avatar->TS1MotionPositionKnown &&
        avatar->TS1AnimationController.ScriptActive == 0 && model.Status == 1 &&
        avatar->GetValue(VMStackObjectVariable::RoutePrefference) == 0 &&
        model.PendingCollisionStatus == -1 && model.PendingFailureCode == -1 &&
        std::none_of(avatar->Animations.begin(), avatar->Animations.end(),
            [](const auto& animation) { return animation && animation->TS1ScriptAnimation; });
}

bool VMRoutingFrame::HasTS1TargetLossStop() const {
    if (!CanRetainTS1WalkAfterTargetLoss()) return false;
    const auto& avatar = *static_cast<const VMAvatar*>(Caller);
    const auto& model = avatar.TS1ModelMotion;
    return avatar.OwnsTS1MotionRequest(this) && model.StopRequested && model.ModelState == 9;
}

VMPrimitiveExitCode VMRoutingFrame::Tick() {
#if defined(__vita__)
    FSO::Common::VitaLotTrace::VmOperationScope scope(FSO::Common::VitaLotTrace::RoutingOperation);
#endif
    if (IsTS1PassageReplanning()) {
        const auto* blocker = PassageWait->Blocker;
        if (!blocker || !PassageWait->PendingOn(blocker->Thread.get())) PassageWait.reset();
    }
    if (PassageWait && !PassageWait->Replanning) return TickCore();
    auto avatar = static_cast<VMAvatar*>(Caller);
    if (TS1SharedModelRouting && avatar->OwnsTS1MotionRequest(this)) {
        auto& model = avatar->TS1ModelMotion;
        // Keep the current geometry without keeping the abandoned action alive.
        if (CanRetainTS1WalkAfterTargetLoss()) {
            if (!model.StopRequested) {
                avatar->StopTS1MotionRequest(model.Token);
                return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
            }
            auto tail = std::make_shared<VMRoutingFrame>();
            tail->Caller = Caller;
            tail->Thread = Thread;
            tail->State = State;
            tail->TS1SourceLocomotion = TS1SourceLocomotion;
            tail->TS1SourceModelRouting = TS1SourceModelRouting;
            tail->TS1OriginalGraphRouting = TS1OriginalGraphRouting;
            tail->TS1SharedModelRouting = TS1SharedModelRouting;
            tail->WalkTo = std::move(WalkTo);
            tail->CurRoute = std::move(CurRoute);
            tail->PreviousPosition = PreviousPosition;
            tail->CurrentWaypoint = CurrentWaypoint;
            tail->WalkDirection = WalkDirection;
            tail->TargetDirection = TargetDirection;
            tail->MoveTotalFrames = MoveTotalFrames;
            tail->MoveFrames = MoveFrames;
            tail->Velocity = Velocity;
            tail->TurnFrames = TurnFrames;
            tail->TurnTweak = TurnTweak;
            avatar->TS1RouteMotionTail = std::move(tail);
            model.OwnerFrame = -1;
            model.OwnerCaller = model.OwnerCallee = 0;
            model.OwnerCodeGUID = model.OwnerRoutine = model.OwnerPC = 0;
            TS1MotionToken = 0;
            model.StopRequested = false;
            return VMPrimitiveExitCode::RETURN_FALSE;
        }
        if (model.PendingCollisionStatus >= 0) {
            const auto status = model.PendingCollisionStatus;
            auto blocker = VM()->GetObjectById(model.PendingCollisionObject);
            const bool sourceCollision = TS1OriginalGraphRouting && UsesTS1SourceLookahead()
                && State == VMRoutingFrameState::WALKING
                && status == int16_t(VMPlacementError::CantIntersectOtherObjects)
                && !model.Path.empty();
            const bool madeProgress = sourceCollision && TS1RouteMadeProgress(Caller->Position(), model.Path.front());
            avatar->DetachTS1MotionRequest(model.Token);
            if (madeProgress && ReplanTS1FromCurrentPosition()) return VMPrimitiveExitCode::CONTINUE;
            if (sourceCollision && !madeProgress) {
                // DVD state 6 looks for a person blocking the route, even
                // when the first contact was with a static object.
                if (TryTS1Passage())
                    return VMPrimitiveExitCode::CONTINUE;
                if (dynamic_cast<VMGameObject*>(blocker)) {
                    // The source model reports terminal failure without a
                    // planner error or blocker after the passage search fails.
                    HardFail(VMRouteFailCode::Unknown, nullptr);
                    return VMPrimitiveExitCode::CONTINUE;
                }
            }
            return ResolveMovementCollision(status, blocker);
        }
        if (model.PendingFailureCode >= 0) {
            const auto code = static_cast<VMRouteFailCode>(model.PendingFailureCode);
            auto blocker = VM()->GetObjectById(model.PendingFailureBlocker);
            avatar->DetachTS1MotionRequest(model.Token);
            HardFail(code, blocker);
            return VMPrimitiveExitCode::CONTINUE;
        }
        const auto next = Thread->Queue.empty() ? nullptr : Thread->Queue.front();
        const bool maximum = VM()->TS1 && !Thread->IsCheck && !ActionTree && ParentRoute == nullptr
            && Thread->ActiveQueueBlock == -1 && next && !next->Cancelled && next->Callee
            && !next->Callee->Dead && next->Mode == VMQueueMode::Normal
            && next->Priority >= int16_t(VMQueuePriority::Maximum);
        const bool cancelled = (avatar->GetFlag(VMEntityFlags::InteractionCanceled) || maximum)
            && avatar->GetPersonData(VMPersonDataVariable::NonInterruptable) == 0;
        const bool planner = State == VMRoutingFrameState::INITIAL || State == VMRoutingFrameState::ROOM_PORTAL
            || State == VMRoutingFrameState::STAND_FUNC || State == VMRoutingFrameState::FAILED;
        const bool invalidated = RoomRouteInvalid && State != VMRoutingFrameState::BEGIN_TURN
            && State != VMRoutingFrameState::END_TURN;
        if (ReplanOnLiveReturn && !planner && !invalidated && !cancelled &&
            Slot && Target && !Target->Dead && !Thread->TS1ShouldNotifyIdle()) {
            if (State == VMRoutingFrameState::BEGIN_TURN && (model.Status == 1 || model.Status == -1))
                return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
            // A turn already in progress finishes before the route is rebuilt.
            // A turn that just ended still owns the old path until its first step.
            const bool atPathStart = State == VMRoutingFrameState::WALKING &&
                model.PathCursor == 0 && !model.Path.empty() && MoveFrames == 0;
            if (!atPathStart && !avatar->StopTS1MotionRequest(model.Token))
                return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
            avatar->DetachTS1MotionRequest(model.Token);
            if (ReplanTS1FromCurrentPosition()) return TickCore();
            ReplanOnLiveReturn = false;
        }
        const bool originalLocomotion = avatar->UsesTS1OriginalLocomotion();
        const bool classicDryWalk = !originalLocomotion && State == VMRoutingFrameState::WALKING
            && !InPool() && !avatar->GetPersonData(VMPersonDataVariable::IsSwimming);
        const bool sourceMotion = !planner && !invalidated && !Thread->IsCheck && TS1OriginalGraphRouting
            && UsesTS1SourceLookahead() && (originalLocomotion || classicDryWalk);
        // The interpreter requests an authored route stop only when the
        // current animation allows it, then waits for the model to finish.
        if (sourceMotion && !maximum && (model.StopRequested ||
            (Thread->TS1ShouldNotifyIdle() && (classicDryWalk
                ? !avatar->CurrentAnimationState() || model.ForegroundInterruptible != 0
                : TS1RouteModelAllowsIdle(*avatar))))) {
            const auto token = model.Token;
            if (!avatar->StopTS1MotionRequest(token)) return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
            avatar->DetachTS1MotionRequest(token);
            HardFail(VMRouteFailCode::Interrupted, nullptr);
            return VMPrimitiveExitCode::CONTINUE;
        }
        if (planner || invalidated || (cancelled && (!sourceMotion || maximum))) {
            avatar->DetachTS1MotionRequest(model.Token);
            return TickCore();
        }
    }
    const bool motionState = State == VMRoutingFrameState::BEGIN_TURN || State == VMRoutingFrameState::END_TURN
        || State == VMRoutingFrameState::WALKING || State == VMRoutingFrameState::TURN_ONLY
        || State == VMRoutingFrameState::SHOOED;
    if (UsesTS1SourceLookahead() && TS1SharedModelRouting && motionState && !Thread->IsCheck) {
        if (!avatar->OwnsTS1MotionRequest(this)) {
            if (!StartTS1RouteMotion(*avatar))
                return State == VMRoutingFrameState::FAILED ? VMPrimitiveExitCode::CONTINUE
                                                            : VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
            avatar->SetTS1MotionModelState(TS1MotionModelState());
        }
        VMPlacementResult rejectedPlacement(VMPlacementError::Success);
        const int result = avatar->PollTS1MotionRequest(TS1MotionToken, &rejectedPlacement);
        if (result == 2) return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
        const auto& path = avatar->TS1ModelMotion.Path;
        std::optional<VMEntity::DirectionT> finalFacing;
        if (result == 1 && TS1OriginalGraphRouting && path.size() >= 2 &&
            Caller->GetValue(VMStackObjectVariable::RoutePrefference) == 0) {
            // DVD 45b951 publishes facing from the last two records after
            // validating arrival. Keep the continuous angle until then.
            const auto& anchor = path[path.size() - 2];
            const auto& tangent = path.back();
            const auto heading = TS1SlotHeadingBetween({anchor.X, anchor.Y}, {tangent.X, tangent.Y});
            finalFacing = VMEntity::DirectionT(1u << heading);
        }
        const auto token = TS1MotionToken;
        const bool personBlockedArrival = TS1OriginalGraphRouting &&
            rejectedPlacement.Status == VMPlacementError::CantIntersectOtherObjects &&
            dynamic_cast<VMAvatar*>(rejectedPlacement.Object);
        const bool madeProgress = personBlockedArrival && !path.empty() &&
            TS1RouteMadeProgress(avatar->Position(), path.front());
        if (!avatar->StopTS1MotionRequest(token)) return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
        avatar->DetachTS1MotionRequest(token);
        if (result == 1) {
            const auto completion = CompleteRoute();
            if (completion == VMPrimitiveExitCode::RETURN_TRUE && finalFacing) {
                const bool footprintTurned = avatar->Direction() != *finalFacing;
                avatar->Direction(*finalFacing);
                if (footprintTurned) avatar->RefreshTS1Footprint();
                if (avatar->UsesTS1OriginalLocomotion()) {
                    // DVD 58f11b enters the stationary ready state. A
                    // no-stop route bypasses this boundary and keeps its gait.
                    auto& controller = avatar->TS1AnimationController;
                    controller.Moving = controller.StepLatched = 0;
                    avatar->Velocity = {};
                }
            }
            return completion;
        }
        if (personBlockedArrival) {
            const auto position = avatar->Position();
            avatar->TS1MotionX = position.x;
            avatar->TS1MotionY = position.y;
            auto visual = avatar->VisualPosition();
            visual.X = position.x / 16.0f;
            visual.Y = position.y / 16.0f;
            avatar->VisualPosition(visual);
            if ((madeProgress && ReplanTS1FromCurrentPosition()) || (!madeProgress && TryTS1Passage()))
                return VMPrimitiveExitCode::CONTINUE;
        }
        HardFail(VMRouteFailCode::Unknown, nullptr);
        return VMPrimitiveExitCode::CONTINUE;
    }
    return TickCore();
}

VMPrimitiveExitCode VMRoutingFrame::AdvanceTS1Model() {
    auto avatar = static_cast<VMAvatar*>(Caller);
    if (avatar->UsesTS1OriginalLocomotion() && (avatar->TS1AnimationController.MotionTransitionKnown
        || avatar->TS1AnimationController.ModelState == 12)) {
        const auto previous = avatar->TS1AnimationController.ModelState;
        if (avatar->AdvanceTS1MotionTransition()) return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
        if (previous == 4 && State == VMRoutingFrameState::BEGIN_TURN) {
            State = VMRoutingFrameState::WALKING;
            WalkDirection = TargetDirection;
        } else if (previous == 4 && State == VMRoutingFrameState::END_TURN) {
            return CompleteRoute();
        }
        if (avatar->TS1ModelMotion.Status == 2 || avatar->TS1ModelMotion.Status == 3)
            return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
    }
    // Planning/portal/chair/failure BHAV dispatch belongs to the interpreter.
    // Invalidating rooms from placement cannot execute scripts in this stage.
    if ((RoomRouteInvalid && State != VMRoutingFrameState::BEGIN_TURN && State != VMRoutingFrameState::END_TURN)
        || (State != VMRoutingFrameState::BEGIN_TURN && State != VMRoutingFrameState::END_TURN
            && State != VMRoutingFrameState::WALKING && State != VMRoutingFrameState::TURN_ONLY
            && State != VMRoutingFrameState::SHOOED)) return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
    return TickCore();
}

// DVD model vtable +0x30 (589eb1): some motion states allow idle
// immediately, while script and walk states consult the foreground clip.
static bool TS1RouteModelAllowsIdle(const VMAvatar& avatar) {
    const int state = avatar.TS1AnimationController.ModelState;
    const auto* clip = avatar.CurrentAnimationState();
    return (state >= 1 && state <= 3) ||
        ((state == 0 || state == 9 || state == 10) &&
            (!clip || clip->TS1ScriptInterruptible != 0));
}

VMPrimitiveExitCode VMRoutingFrame::TickCore() {
    auto avatar = (VMAvatar*)Caller;
    if (UsesTS1SourceLocomotion() && !TS1SharedModelRouting) avatar->UpdateTS1MotionRate(TS1MotionModelState());
    if (VM()->TS1 && TS1PendingFootprintKnown)
        avatar->SetPersonData(VMPersonDataVariable::RouteFootprintMask, TS1PendingFootprint);

    // TS1: an explicit maximum-priority service handoff must leave a Main route
    // through its normal failure path before Main can reach its authored AllowPush.
    // Ordinary queued work and action/check trees retain their existing scheduling.
    const auto nextAction = Thread->Queue.empty() ? nullptr : Thread->Queue.front();
    const bool retainedMovement = avatar->TS1RouteMotionTail.get() == this;
    const bool maximumMainHandoff = !retainedMovement && VM()->TS1 && !Thread->IsCheck && !ActionTree
        && ParentRoute == nullptr && Thread->ActiveQueueBlock == -1
        && nextAction != nullptr && !nextAction->Cancelled && nextAction->Callee != nullptr
        && !nextAction->Callee->Dead && nextAction->Mode == VMQueueMode::Normal
        && nextAction->Priority >= (int16_t)VMQueuePriority::Maximum;
    // The model update can cross a turn into walking in the same tick.
    // Its interpreter owns the cancellation decision for that whole move.
    const bool sourceModelUpdating = TS1SharedModelRouting && TS1OriginalGraphRouting
        && UsesTS1SourceLookahead() && avatar->UsesTS1OriginalLocomotion()
        && avatar->TS1ModelMotion.ModelUpdating && avatar->OwnsTS1MotionRequest(this);
    // DVD state 2 checks notification before the first door in a room path.
    const bool sourceInitialPortal = State == VMRoutingFrameState::INITIAL &&
        VM()->TS1 && TS1OriginalGraphRouting && Slot && Target && !Rooms.empty() &&
        !Thread->IsCheck && avatar->UsesTS1OriginalLocomotion() && avatar->GetFlag(VMEntityFlags::CanWalk);
    // Authored same-room slots check idle notification before probing destinations.
    const bool sourceInitialSlot = State == VMRoutingFrameState::INITIAL &&
        VM()->TS1 && TS1OriginalGraphRouting && Slot && Target && !OwnedSlot &&
        !Thread->IsCheck && avatar->GetFlag(VMEntityFlags::CanWalk) &&
        ((avatar->GetPersonData(VMPersonDataVariable::IsGhost) & 1) ||
            avatar->GetValue(VMStackObjectVariable::Room) ==
                Target->GetValue(VMStackObjectVariable::Room));
    if ((sourceInitialPortal || sourceInitialSlot) && !maximumMainHandoff &&
        Thread->TS1ShouldNotifyIdle() && TS1RouteModelAllowsIdle(*avatar)) {
        TS1ImmediateFailure = true;
        HardFail(VMRouteFailCode::Interrupted, nullptr);
        return VMPrimitiveExitCode::CONTINUE;
    }
    if (State != VMRoutingFrameState::FAILED
        && (maximumMainHandoff || (!retainedMovement && !sourceModelUpdating && !sourceInitialPortal &&
            avatar->GetFlag(VMEntityFlags::InteractionCanceled)))
        && avatar->GetPersonData(VMPersonDataVariable::NonInterruptable) == 0) {
        HardFail(VMRouteFailCode::Interrupted, nullptr);
        return VMPrimitiveExitCode::CONTINUE;
    }

    if (PassageWait && !PassageWait->Replanning) return TickTS1PassageWait();
    if (WaitTime > 0) {
        if (Velocity > 0) Velocity--;

        if (UsesTS1SourceLocomotion()) {
            // Waiting does not advance translation. The active authored walk
            // clip remains available; TSO keeps its three-way velocity blend.
            StartWalkAnimation();
        } else {
            if (avatar->Animations.size() < 3) StartWalkAnimation();
            avatar->Animations[0]->Weight = (8 - Velocity) / 8.0f;
            avatar->Animations[1]->Weight = (Velocity / 8.0f) * 0.66f;
            avatar->Animations[2]->Weight = (Velocity / 8.0f) * 0.33f;
        }

        WaitTime--;
        Timeout--;
        if (WaitTime == 0 || Timeout <= 0) TS1MoveAsideWaiting = false;
        if (Timeout <= 0) {
            //try again. not sure if we should reset timeout for the new route
            SoftFail(VMRouteFailCode::NoPath, nullptr);
            if (State != VMRoutingFrameState::FAILED) {
                Velocity = 0;
                State = VMRoutingFrameState::WALKING;
            }
        } else return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
    }

    if (RoomRouteInvalid && State != VMRoutingFrameState::BEGIN_TURN && State != VMRoutingFrameState::END_TURN) {
        RoomRouteInvalid = false;
        IgnoredRooms.clear();

        WalkTo = nullptr; //reset routing state
        if (!DoRoomRoute(CurRoute.get())) {
            if (CurRoute != nullptr) SoftFail(VMRouteFailCode::NoRoomRoute, nullptr);
            else HardFail(VMRouteFailCode::NoRoomRoute, nullptr);
        } else if (Rooms.size() > 0) {
            State = VMRoutingFrameState::INITIAL;
        }
    }

    switch (State) {
        case VMRoutingFrameState::STAND_FUNC:
            if (VM()->TS1 && TS1OriginalGraphRouting && Slot && Target) {
                if (Thread->LastStackExitCode != VMPrimitiveExitCode::RETURN_TRUE ||
                    avatar->GetPersonData(VMPersonDataVariable::Posture) != 0) {
                    HardFail(VMRouteFailCode::CantStand, nullptr);
                    return VMPrimitiveExitCode::CONTINUE;
                }
                // DVD45aecf re-enters room and slot planning after the stand
                // entry, using the position that the chair actually published.
                State = VMRoutingFrameState::INITIAL;
                RoomRouteInvalid = true;
                WalkTo.reset();
                CurrentWaypoint = LotTilePos::OUT_OF_WORLD;
                Choices.reset();
                CurRoute.reset();
                TS1MaximumScore = -1;
                TS1MaximumScoreKnown = false;
                AttemptedChair = false;
                return VMPrimitiveExitCode::CONTINUE;
            }
            if (Thread->LastStackExitCode == VMPrimitiveExitCode::RETURN_TRUE) {
                State = VMRoutingFrameState::INITIAL;
                if (avatar->GetPersonData(VMPersonDataVariable::Posture) == 1) avatar->SetPersonData(VMPersonDataVariable::Posture, 0);
                if (UsesTS1SourceLookahead() && WalkTo) {
                    const auto position = Caller->Position();
                    const int64_t dx = int64_t(position.x) - PreviousPosition.x;
                    const int64_t dy = int64_t(position.y) - PreviousPosition.y;
                    auto* context = VM()->Context;
                    const bool relative = Slot && Slot->RoutingPolicy == SLOTRoutingPolicy::TS1RelativePosition;
                    const auto roomAt = [&](const LotTilePos& point) {
                        return relative ? context->GetEnvironmentRoomAt(point) : context->GetRoomAt(point);
                    };
                    RoomRouteInvalid = position.Level != PreviousPosition.Level ||
                        (position != PreviousPosition && roomAt(position) != roomAt(PreviousPosition));
                    // DVD45aecf rechecks the approach from the published position
                    // after standing if it moved more than eight subtiles.
                    if (RoomRouteInvalid || dx * dx + dy * dy > 64) {
                        WalkTo.reset();
                        CurrentWaypoint = LotTilePos::OUT_OF_WORLD;
                        if (Slot && Target) {
                            Choices.reset();
                            CurRoute.reset();
                            TS1MaximumScoreKnown = false;
                        }
                    }
                }
            } else {
                auto resultID = avatar->GetValue(VMStackObjectVariable::PrimitiveResultID);
                SoftFail(VMRouteFailCode::CantStand, (resultID == 0) ? nullptr : VM()->GetObjectById(resultID));
            }
            return VMPrimitiveExitCode::CONTINUE;
        case VMRoutingFrameState::INITIAL:
        case VMRoutingFrameState::ROOM_PORTAL: {
            //check if the room portal that just finished succeeded.
            if (State == VMRoutingFrameState::ROOM_PORTAL) {
                // DVD 45b13e checks pending work before continuing across rooms.
                if (VM()->TS1 && TS1OriginalGraphRouting && !Thread->IsCheck &&
                    avatar->UsesTS1OriginalLocomotion() && Thread->TS1ShouldNotifyIdle() &&
                    TS1RouteModelAllowsIdle(*avatar)) {
                    HardFail(VMRouteFailCode::Interrupted, nullptr);
                    return VMPrimitiveExitCode::CONTINUE;
                }
                bool replan = Thread->LastStackExitCode != VMPrimitiveExitCode::RETURN_TRUE;
                if (!replan && Slot && Slot->RoutingPolicy == SLOTRoutingPolicy::TS1RelativePosition) {
                    // The portal script can choose a different exit from the
                    // one implied by its registered door or stair pieces.
                    auto* context = VM()->Context;
                    auto* next = Rooms.empty() ? Target : VM()->GetObjectById(Rooms.back().ObjectID);
                    replan = !next || context->GetEnvironmentRoomAt(avatar->Position()) !=
                        context->GetEnvironmentRoomAt(next->Position());
                }
                if (replan) {
                    IgnoredRooms.insert(CurrentPortal);
                    State = VMRoutingFrameState::INITIAL;
                    if (!DoRoomRoute(CurRoute.get())) {
                        SoftFail(VMRouteFailCode::NoRoomRoute, nullptr); //todo: reattempt room route with portal we tried removed.
                        return VMPrimitiveExitCode::CONTINUE;
                    }
                }
            }

            if (Rooms.size() > 0) { //push portal function of next portal
                CurrentPortal = Rooms.back();
                Rooms.pop_back();
                auto ent = VM()->GetObjectById(CurrentPortal.ObjectID);
                State = VMRoutingFrameState::ROOM_PORTAL;
                if (!PushEntryPoint(15, ent)) //15 is portal function
                    SoftFail(VMRouteFailCode::NoRoomRoute, nullptr); //could not execute portal function
                return VMPrimitiveExitCode::CONTINUE;
            }

            const bool sourceSeated = VM()->TS1 && TS1OriginalGraphRouting && Slot && Target &&
                avatar->GetPersonData(VMPersonDataVariable::Posture) == 1;
            VMEntity* currentChair = nullptr;
            if (sourceSeated) {
                const auto placement = VM()->Context->TS1ResolvePhysicalPlacement(avatar, true);
                auto* parent = VM()->GetObjectById(placement.ParentID);
                if (parent && parent->EntryPoints.size() > 26 && parent->EntryPoints[26].ActionFunction)
                    currentChair = parent;
            }
            uint8_t chairExit = 0;

            //if we're here, room route is OK. start routing to a destination.
            if (Choices == nullptr) {
                //perform slot parse.
                if (Slot == nullptr) {
                    HardFail(VMRouteFailCode::Unknown, nullptr);
                    return VMPrimitiveExitCode::CONTINUE; //this should never happen. If it does, someone has used the routing system incorrectly.
                }

                // DVD 45b2f7: a notified Sim can abort before sampling any destination.
                if (State == VMRoutingFrameState::INITIAL && VM()->TS1 &&
                    TS1OriginalGraphRouting && Target && !Thread->IsCheck &&
                    avatar->GetFlag(VMEntityFlags::CanWalk) &&
                    ((avatar->GetPersonData(VMPersonDataVariable::IsGhost) & 1) ||
                        avatar->GetValue(VMStackObjectVariable::Room) ==
                            Target->GetValue(VMStackObjectVariable::Room)) &&
                    Thread->TS1ShouldNotifyIdle() && TS1RouteModelAllowsIdle(*avatar)) {
                    TS1ImmediateFailure = true;
                    HardFail(VMRouteFailCode::Interrupted, nullptr);
                    return VMPrimitiveExitCode::CONTINUE;
                }

                VMSlotParser parser(Slot);

                Choices.reset(new std::vector<VMFindLocationResult>(parser.FindAvaliableLocations(Target, VM()->Context, avatar)));
                CurRoute.reset();
                if (VM()->TS1) {
                    TS1MaximumScore=parser.TS1MaximumScore;
                    TS1MaximumScoreKnown=true;
                    chairExit=parser.TS1ChairExitMask;
                }
                if (sourceSeated && !currentChair && !Choices->empty()) {
                    // DVD state 7 ends the route before walking if a seated
                    // actor has no supporting object with a sit transition.
                    TS1ImmediateFailure = true;
                    HardFail(VMRouteFailCode::Unknown, nullptr, false);
                    return VMPrimitiveExitCode::CONTINUE;
                }
                if (Choices->empty() && !currentChair) {
                    // The destination itself may be occupied. DVD 45aecf
                    // still attempts passage after the initial search fails.
                    if (parser.FailCode == VMRouteFailCode::DestTileOccupiedPerson &&
                        TryTS1Passage()) return VMPrimitiveExitCode::CONTINUE;
                    HardFail(parser.FailCode, parser.Blocker);
                    return VMPrimitiveExitCode::CONTINUE;
                }
                if (!Choices->empty()) {
                    CurRoute = std::make_shared<VMFindLocationResult>((*Choices)[0]);
                    Choices->erase(Choices->begin());
                }
            }

            if (currentChair) {
                // DVD4818d9 checks all candidates for the current chair
                // before either standing or choosing a weighted path.
                if (!CurRoute || CurRoute->Chair != currentChair) {
                    const auto sameChair = std::find_if(Choices->begin(), Choices->end(),
                        [currentChair](const auto& candidate) { return candidate.Chair == currentChair; });
                    if (sameChair != Choices->end()) CurRoute = std::make_shared<VMFindLocationResult>(*sameChair);
                }
                if (CurRoute && CurRoute->Chair == currentChair) {
                    avatar->SetPersonData(VMPersonDataVariable::RouteEntryFlags, int16_t(CurRoute->RouteEntryFlags));
                    const auto result = CompleteRoute();
                    // DVD 45b34f enters and retires arrival state 8 in this visit.
                    TS1CompletedInCurrentChair = result == VMPrimitiveExitCode::RETURN_TRUE;
                    return result;
                }
                State = VMRoutingFrameState::STAND_FUNC;
                if (!PushEntryPoint(27, currentChair, chairExit))
                    HardFail(VMRouteFailCode::CantStand, nullptr);
                return VMPrimitiveExitCode::CONTINUE;
            }

            if (CurRoute == nullptr) {
                HardFail(VMRouteFailCode::NoValidGoals, nullptr);
                return VMPrimitiveExitCode::CONTINUE;
            }

            // DVD45c4fa chooses the weighted destination before consulting
            // that destination's chair. A chair in the first array entry is
            // not necessarily the selected chair. Selection builds the path
            // but does not begin physical movement.
            if (VM()->TS1 && Slot && !AttemptedChair && WalkTo == nullptr) {
                if (!AttemptWalk()) {
                    // The DVD retries the full set of goals after waiting for
                    // passage. A failed retry ends the route and releases its
                    // outstanding request (45b262, 45b3e9, 45ba92).
                    if (TS1OriginalGraphRouting && IsTS1PassageReplanning()) {
                        HardFail(VMRouteFailCode::NoPath, nullptr);
                    } else if (State == VMRoutingFrameState::INITIAL && Target &&
                        TS1OriginalGraphRouting && !OwnedSlot && CallFailureTrees &&
                        !Thread->IsCheck && Retries == MAX_RETRIES &&
                        avatar->GetFlag(VMEntityFlags::CanWalk) &&
                        avatar->GetPersonData(VMPersonDataVariable::Posture) == 0) {
                        if (!TryTS1InitialPassage()) HardFail(VMRouteFailCode::NoPath, nullptr);
                    } else if (!TryTS1Passage()) {
                        SoftFail(VMRouteFailCode::NoPath, nullptr);
                    }
                    return VMPrimitiveExitCode::CONTINUE;
                }
                if (CurRoute->Chair) State = VMRoutingFrameState::INITIAL;
            }

            // The selected chair's entry26 takes over before the walker.
            if (CurRoute->Chair != nullptr) {
                if (VM()->TS1)
                    avatar->SetPersonData(VMPersonDataVariable::RouteEntryFlags,
                        int16_t(CurRoute->RouteEntryFlags));
                if (VM()->TS1 && Caller->Container == CurRoute->Chair)
                    return CompleteRoute();
                if (!AttemptedChair) {
                    AttemptedChair = true;
                    if (PushEntryPoint(26, CurRoute->Chair)) return VMPrimitiveExitCode::CONTINUE;
                    else {
                        SoftFail(VMRouteFailCode::CantSit, nullptr);
                        return VMPrimitiveExitCode::CONTINUE;
                    }
                } else {
                    if (Thread->LastStackExitCode == VMPrimitiveExitCode::RETURN_TRUE) return CompleteRoute();
                    if (VM()->TS1 && TS1OriginalGraphRouting) {
                        // DVD 45b566 ends the route if the selected chair's
                        // entry fails. The caller decides what to try next.
                        const auto code = avatar->GetPersonData(VMPersonDataVariable::RouteResult);
                        HardFail(code ? static_cast<VMRouteFailCode>(code) : VMRouteFailCode::CantSit, nullptr);
                    } else {
                        SoftFail(VMRouteFailCode::CantSit, nullptr);
                    }
                    return VMPrimitiveExitCode::CONTINUE;
                }
            }

            //If we are sitting, and the target is not this seat we need to call the stand function on the object we are contained within.
            if (avatar->GetPersonData(VMPersonDataVariable::Posture) == 1) {
                State = VMRoutingFrameState::STAND_FUNC;
                //push it onto our stack, except now the portal owns our soul! when we are returned to we can evaluate the result and determine if the route failed.
                auto chair = Caller->Container;

                if (chair == nullptr) avatar->SetPersonData(VMPersonDataVariable::Posture, 0); //we're sitting, but are not bound to a chair. Just instantly get up..
                else {
                    if (!PushEntryPoint(27, chair)) //27 is stand. TODO: set up an enum for these
                        HardFail(VMRouteFailCode::CantStand, nullptr);
                    return VMPrimitiveExitCode::CONTINUE;
                }
            }

            //no chair, we just need to walk to the spot. Start the within-room routing.
            if (WalkTo == nullptr) {
                if (!AttemptWalk()) {
                    SoftFail(VMRouteFailCode::NoPath, nullptr);
                    return VMPrimitiveExitCode::CONTINUE;
                }
            }
            if (State != VMRoutingFrameState::TURN_ONLY) BeginWalk();

            return VMPrimitiveExitCode::CONTINUE;
        }
        case VMRoutingFrameState::FAILED:
            return VMPrimitiveExitCode::RETURN_FALSE;
        case VMRoutingFrameState::TURN_ONLY:
            if (TS1SharedModelRouting && avatar->OwnsTS1MotionRequest(this)
                && avatar->TS1ModelMotion.Status == 1) {
                const int terminal = StepTS1FinalAnchor();
                if (terminal == 3) {
                    State = VMRoutingFrameState::WALKING;
                    return VMPrimitiveExitCode::CONTINUE;
                }
                if (terminal != 2) return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
            }
            return (EndWalk()) ? CompleteRoute() : VMPrimitiveExitCode::CONTINUE;
        case VMRoutingFrameState::SHOOED:
            StartWalkAnimation();
            State = VMRoutingFrameState::WALKING;
            return VMPrimitiveExitCode::CONTINUE;
        case VMRoutingFrameState::BEGIN_TURN:
        case VMRoutingFrameState::END_TURN:
            if (UsesTS1SourceTurning() && avatar->CurrentAnimationState() &&
                avatar->CurrentAnimationState()->TS1Clock) {
                auto clip = avatar->CurrentAnimationState();
                // The original FSM reads the previous animation phase before
                // the common clock advancement. Root rotation is in the clip;
                // only the residual changes the model's world heading.
                if (clip->TS1Phase < 1.0f) {
                    avatar->RadianDirection(static_cast<float>(WalkDirection +
                        clip->TS1Phase * TurnTweak));
                    clip->Speed = avatar->TS1MotionRate;
                    return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
                }
            }
            if (avatar->CurrentAnimationState() == nullptr || avatar->CurrentAnimationState()->EndReached ||
                (UsesTS1SourceTurning() && avatar->CurrentAnimationState()->TS1Clock &&
                    avatar->CurrentAnimationState()->TS1Phase >= 1.0f)) {
                if (State == VMRoutingFrameState::BEGIN_TURN) {
                    State = VMRoutingFrameState::WALKING;
                    WalkDirection = TargetDirection;
                    avatar->RadianDirection((float)TargetDirection);
                    // After the initial portal turn, a classic controller
                    // can hand off to the original gait selector if its
                    // remaining animation channels are already passive.
                    const auto& motion = avatar->TS1ModelMotion;
                    const bool atPathStart = motion.PathCursor == 0 && !motion.Path.empty()
                        && avatar->TS1MotionX == motion.Path.front().X
                        && avatar->TS1MotionY == motion.Path.front().Y;
                    const auto* clip = avatar->CurrentAnimationState();
                    if (atPathStart && !ReplanOnLiveReturn && clip && avatar->Animations.size() == 1 && clip->TS1Clock
                        && !clip->Loop && !clip->TS1ScriptAnimation
                        && !Thread->IsCheck && !avatar->TS1ExternalAnimationClock
                        && TS1OriginalGraphRouting && TS1SharedModelRouting && UsesTS1SourceTurning()
                        && !avatar->TS1AnimationController.OriginalLifecycle
                        && !avatar->TS1AnimationController.MotionTransitionKnown
                        && !InPool() && !avatar->GetPersonData(VMPersonDataVariable::IsSwimming)
                        && avatar->GetPersonData(VMPersonDataVariable::Posture) == 0 && !avatar->Container
                        && avatar->OwnsTS1MotionRequest(this) && motion.ModelUpdating
                        && ParentRoute && ParentRoute->State == VMRoutingFrameState::ROOM_PORTAL
                        && Target && ParentRoute->CurrentPortal.ObjectID == Target->ObjectID
                        && Slot && Slot->RoutingPolicy == SLOTRoutingPolicy::TS1RelativePosition
                        && Thread->TS1RouteDefaultsKnown && Thread->TS1RouteDefaultsCount == 0) {
                        auto previous = std::move(avatar->Animations);
                        avatar->Animations.clear();
                        avatar->AdoptTS1AnimationControllerWhenIdle(true);
                        if (avatar->UsesTS1OriginalLocomotion()) {
                            avatar->ClearTS1MotionAnimation();
                            avatar->TS1AnimationController.MotionForegroundTransfer = 1;
                            return VMPrimitiveExitCode::CONTINUE;
                        }
                        avatar->Animations = std::move(previous);
                    }
                    StartWalkAnimation();
                    if (ReplanOnLiveReturn) return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
                    return VMPrimitiveExitCode::CONTINUE;
                } else {
                    if (!CurRoute->FaceAnywhere) avatar->RadianDirection(CurRoute->RadianDirection);

                    //reset animation, so that we're facing the correct direction afterwards.
                    avatar->Animations.clear();

                    if (TS1SharedModelRouting && avatar->TS1ModelMotion.ModelUpdating)
                        return CompleteRoute();

                    auto& anims = InPool() ? avatar->SwimAnimations : avatar->WalkAnimations;

                    auto animation = FSO::Content::Content::Get()->AvatarAnimations->Get(anims[3] + ".anim");
                    auto state = std::make_shared<VMAnimationState>(animation, false);
                    state->Loop = true;
                    if (UsesTS1SourceLocomotion()) avatar->StartTS1Animation(state, avatar->TS1MotionRate);
                    avatar->Animations.push_back(state);

                    return CompleteRoute(); //we are here!
                }
            } else {
                avatar->RadianDirection(avatar->RadianDirection() + TurnTweak); //while we're turning, adjust our direction
                return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
            }
        case VMRoutingFrameState::WALKING: {
            if (WalkTo == nullptr) {
                if (!AttemptWalk()) {
                    SoftFail(VMRouteFailCode::NoPath, nullptr);
                }
                return VMPrimitiveExitCode::CONTINUE;
            }

            const bool sourceWalkStop = TS1OriginalGraphRouting && TS1SharedModelRouting &&
                UsesTS1SourceLookahead() && avatar->OwnsTS1MotionRequest(this) && !InPool() &&
                !avatar->GetPersonData(VMPersonDataVariable::IsSwimming) &&
                Caller->GetValue(VMStackObjectVariable::RoutePrefference) == 0;
            // DVD58eb35 uses a squared displacement epsilon before gait.
            const float stillDistanceSquared = sourceWalkStop ? 1e-6f : 1e-12f;
            if (UsesTS1SourceLookahead() && TS1SharedModelRouting && WalkTo->empty()
                && avatar->OwnsTS1MotionRequest(this)) {
                const int anchor = StepTS1FinalAnchor();
                if (anchor == 2) return EndWalk() ? CompleteRoute() : VMPrimitiveExitCode::CONTINUE;
                if (anchor == 3) {
                    if (!avatar->AdvanceTS1NoStopTerminal()) return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
                    return EndWalk() ? CompleteRoute() : VMPrimitiveExitCode::CONTINUE;
                }
                if (avatar->UsesTS1OriginalLocomotion() && avatar->TS1AnimationController.MotionTransitionKnown)
                    return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
                const float dx = CurrentWaypoint.x - avatar->TS1MotionX;
                const float dy = CurrentWaypoint.y - avatar->TS1MotionY;
                if (anchor == 1 && dx * dx + dy * dy <= stillDistanceSquared)
                    return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
            }

            if (!UsesTS1SourceLocomotion() && WalkTo->size() == 0 && MoveTotalFrames - MoveFrames <= 28 && CanPortalTurn()) //7+6+5+4...
            {
                //tail off
                if (Velocity <= 0) Velocity = 1;
                if (Velocity > 1) Velocity--;
            } else {
                //get started
                if (Velocity < 8) Velocity++;
            }

            if (UsesTS1SourceLocomotion()) {
                if (!sourceWalkStop && (!TS1SharedModelRouting || !avatar->UsesTS1OriginalLocomotion()))
                    StartWalkAnimation();
            } else {
                if (avatar->Animations.size() < 3) StartWalkAnimation();
                avatar->Animations[0]->Weight = (8 - Velocity) / 8.0f;
                avatar->Animations[1]->Weight = (Velocity / 8.0f) * 0.66f;
                avatar->Animations[2]->Weight = (Velocity / 8.0f) * 0.33f;
            }

            if (!UsesTS1SourceLocomotion()) MoveFrames += Velocity;
            if (MoveFrames >= MoveTotalFrames) {
                MoveFrames = MoveTotalFrames;
                //move us to the final spot, then attempt an advance.
            }
            //normal sims can move 0.05 units in a frame.

            if (!UsesTS1SourceLookahead() && TurnFrames > 0) {
                avatar->RadianDirection((float)(TargetDirection + DirectionUtils::Difference(TargetDirection, WalkDirection) * (TurnFrames / 10.0)));
                TurnFrames--;
            }
            else if (!UsesTS1SourceLookahead()) avatar->RadianDirection((float)TargetDirection);

            auto diff = CurrentWaypoint - PreviousPosition;
            if (MoveTotalFrames != 0) {
                diff.x = (int16_t)((diff.x * MoveFrames) / MoveTotalFrames);
                diff.y = (int16_t)((diff.y * MoveFrames) / MoveTotalFrames);
            }

            auto nextPosition = PreviousPosition + diff;
            float motionX = 0, motionY = 0;
            float analyticalStepX = 0, analyticalStepY = 0;
            if (UsesTS1SourceLocomotion()) {
                const auto position = Caller->Position();
                const bool externalPlacement = avatar->TS1MotionPositionKnown && (UsesTS1SourceLookahead()
                    ? (avatar->TS1MotionPublishedX != position.x || avatar->TS1MotionPublishedY != position.y)
                    : (static_cast<int>(avatar->TS1MotionX) != position.x ||
                        static_cast<int>(avatar->TS1MotionY) != position.y));
                if (!avatar->TS1MotionPositionKnown || avatar->TS1MotionLevel != position.Level || externalPlacement) {
                    // A placement/teleport outside this route invalidates the
                    // fractional position. Never carry fractions to a new tile.
                    avatar->TS1MotionX = position.x;
                    avatar->TS1MotionY = position.y;
                    avatar->TS1MotionLevel = position.Level;
                    avatar->TS1MotionPublishedX = position.x;
                    avatar->TS1MotionPublishedY = position.y;
                    avatar->TS1MotionPositionKnown = true;
                }
                motionX = avatar->TS1MotionX;
                motionY = avatar->TS1MotionY;
                const bool original = TS1SharedModelRouting && avatar->UsesTS1OriginalLocomotion();
                auto animation = avatar->CurrentAnimationState();
                auto& locomotionNames = InPool() ? avatar->SwimAnimations : avatar->WalkAnimations;
                const size_t gaitCode = TS1GaitModelState() == 10 ? 21 : 20;
                const auto& locomotionName = locomotionNames[gaitCode];
                auto locomotion = original || !animation || (sourceWalkStop && animation->Anim->Name != locomotionName)
                    ? FSO::Content::Content::Get()->AvatarAnimations->Get(locomotionName + ".anim")
                    : animation->Anim;
                if (!locomotion) throw std::runtime_error("Missing TS1 locomotion resource");
                auto aim = Point(CurrentWaypoint.x, CurrentWaypoint.y);
                if (UsesTS1SourceLookahead()) {
                    // DVD 58e6cf chooses the search radius from WalkStyle,
                    // even when the foreground still uses the walking gait.
                    const size_t lookaheadCode = original && Caller->GetValue(VMStackObjectVariable::WalkStyle) != 0
                        ? 21 : original ? 20 : gaitCode;
                    const auto* lookahead = lookaheadCode == gaitCode ? locomotion
                        : FSO::Content::Content::Get()->AvatarAnimations->Get(locomotionNames[lookaheadCode] + ".anim");
                    const float radius = (lookahead ? lookahead : locomotion)->Distance * 0.5f * (16.0f / 3.0f);
                    const bool stillApproaching = !WalkTo->empty();
                    aim = TS1Lookahead(motionX, motionY, radius);
                    // The look-ahead can reach the last segment during this
                    // update. Check the stop window before installing a gait.
                    if (sourceWalkStop && stillApproaching && WalkTo->empty()) {
                        const int anchor = StepTS1FinalAnchor();
                        if (anchor == 2) return EndWalk() ? CompleteRoute() : VMPrimitiveExitCode::CONTINUE;
                        const float dx = aim.X - motionX;
                        const float dy = aim.Y - motionY;
                        if (anchor == 1 && dx * dx + dy * dy <= stillDistanceSquared)
                            return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
                    }
                }
                const float dx = aim.X-motionX;
                const float dy = aim.Y-motionY;
                const float remaining = std::sqrt(dx * dx + dy * dy);
                float steeringDifference = 0.f;
                if (UsesTS1SourceLookahead() && remaining > 1e-6f) {
                    const float desired = std::atan2(dx, -dy);
                    const float difference = Routing::TS1SelectTurn(
                        static_cast<float>(DirectionUtils::Difference(avatar->RadianDirection(), desired) / (M_PI / 4.0)),
                        avatar->TS1MotionRate, avatar->GetPersonData(VMPersonDataVariable::Gender)).Difference;
                    steeringDifference = difference;
                    const bool pet = avatar->GetPersonData(VMPersonDataVariable::Gender) > 1;
                    const float factor = avatar->TS1MotionRate < 1.0f ? avatar->TS1MotionRate : 1.0f;
                    const float turnThreshold = pet ? 0.8f : 2.0f / factor;
                    if (difference >= turnThreshold || difference <= -turnThreshold) {
                        float turnDifference = difference;
                        TargetDirection = desired;
                        if (original) {
                            const float target = Routing::TS1SteeringHeadingUnits(dx, dy);
                            const auto current = Routing::TS1ModelHeadingUnits(avatar->RadianDirection());
                            turnDifference = target - float(DirectionUtils::PosMod(current, 8.0));
                            TargetDirection = (target > 4.f ? target - 8.f : target) * (M_PI / 4.0);
                        }
                        if (Turn(turnDifference * (M_PI / 4.0))) {
                            if (original) avatar->TS1AnimationController.Moving = 0;
                            State = VMRoutingFrameState::BEGIN_TURN;
                            return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
                        }
                    }
                    const float limit = (pet ? 0.057f : 0.2f) / factor;
                    const float headingStep = std::max(-limit, std::min(limit, difference));
                    avatar->RadianDirection(avatar->RadianDirection() + headingStep * static_cast<float>(M_PI / 4.0));
                }
                if (original) {
                    if (avatar->TryTS1StartMotion(dx, dy, steeringDifference))
                        return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
                    StartWalkAnimation();
                    animation = avatar->CurrentAnimationState();
                    locomotion = animation->Anim;
                } else if (sourceWalkStop) {
                    StartWalkAnimation();
                    animation = avatar->CurrentAnimationState();
                }
                const float step = Routing::TS1MotionStep(locomotion->Distance,
                    locomotion->Duration, animation->Speed);
                // The dry model can stride past the final anchor and turn
                // back before its stop window ends. Keep the fractional step
                // and constrain only the physical position to the segment.
                const int motionCode = avatar->TS1AnimationController.MotionCode;
                const bool useTerminalGait = original && UsesTS1SourceLookahead() && WalkTo->empty() &&
                    CurRoute && avatar->OwnsTS1MotionRequest(this) &&
                    avatar->TS1ModelMotion.Status == 1 &&
                    (motionCode == 21 ||
                     (motionCode == 20 && sourceWalkStop)) &&
                    Caller->GetValue(VMStackObjectVariable::RoutePrefference) == 0 &&
                    avatar->GetPersonData(static_cast<VMPersonDataVariable>(64)) == 0;
                if (!useTerminalGait && (!UsesTS1SourceLookahead() || WalkTo->empty()) && remaining <= step) {
                    analyticalStepX = CurrentWaypoint.x - motionX;
                    analyticalStepY = CurrentWaypoint.y - motionY;
                    motionX = CurrentWaypoint.x;
                    motionY = CurrentWaypoint.y;
                    MoveFrames = MoveTotalFrames;
                } else if (remaining > 0.0f) {
                    analyticalStepX = step * dx / remaining;
                    analyticalStepY = step * dy / remaining;
                    motionX += analyticalStepX;
                    motionY += analyticalStepY;
                }
                // Finite metadata can still produce a step larger than the
                // coordinate type. Reject the proposal before any float-to-
                // integer conversion or placement; keep the last safe state.
                if (!std::isfinite(motionX) || !std::isfinite(motionY) ||
                    motionX < -32768.0f || motionX >= 32768.0f ||
                    motionY < -32768.0f || motionY >= 32768.0f)
                    return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
                if (UsesTS1SourceLookahead()) {
                    // Source model tuple is Y/X; the native adapter is X/Y.
                    // Both rounding and segment projection are axis symmetric.
                    const auto constrained = Routing::TS1ConstrainToSegment(
                        int(double(motionX) + 0.5), int(double(motionY) + 0.5),
                        PreviousPosition.x, PreviousPosition.y, CurrentWaypoint.x, CurrentWaypoint.y);
                    if (constrained.X < -32768 || constrained.X > 32767 ||
                        constrained.Y < -32768 || constrained.Y > 32767)
                        return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
                    nextPosition = LotTilePos(static_cast<int16_t>(constrained.X),
                        static_cast<int16_t>(constrained.Y), position.Level);
                } else {
                    nextPosition = LotTilePos(static_cast<int16_t>(motionX),
                        static_cast<int16_t>(motionY), position.Level);
                }
            }
            if (TS1SharedModelRouting && (avatar->UsesTS1OriginalLocomotion() ||
                (UsesTS1SourceLookahead() && avatar->OwnsTS1MotionRequest(this) && !InPool() &&
                 !avatar->GetPersonData(VMPersonDataVariable::IsSwimming) &&
                 Caller->GetValue(VMStackObjectVariable::RoutePrefference) != 0))) {
                //58ee50/5b: remember the analytical proposal before validation,
                //not a rounded physical displacement or renderer velocity.
                // Fresh dry no-stop routes can acquire this history even when
                // a classic save is still using the older animation controller.
                auto& controller = avatar->TS1AnimationController;
                controller.MotionStepX = analyticalStepX; controller.MotionStepY = analyticalStepY;
                controller.MotionStepKnown = true;
            }
            auto storedDir = avatar->RadianDirection();
            auto result = Caller->SetPosition(nextPosition, VM()->TS1 ? Caller->Direction() : FSO::LotView::Model::Direction::NORTH, VM()->Context);
            avatar->RadianDirection(storedDir);
            if (result.Status != VMPlacementError::Success && result.Status != VMPlacementError::CantBeThroughWall) {
                if (TS1SharedModelRouting && avatar->TS1ModelMotion.ModelUpdating
                    && avatar->OwnsTS1MotionRequest(this)) {
                    avatar->TS1ModelMotion.PendingCollisionStatus = static_cast<int16_t>(result.Status);
                    avatar->TS1ModelMotion.PendingCollisionObject = result.Object ? result.Object->ObjectID : 0;
                    return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
                }
                return ResolveMovementCollision(static_cast<int16_t>(result.Status), result.Object);
            }
            if (UsesTS1SourceLocomotion()) {
                avatar->Velocity = st::Vector3((motionX - avatar->TS1MotionX) / 16.0f,
                    (motionY - avatar->TS1MotionY) / 16.0f, 0);
                avatar->TS1MotionX = motionX;
                avatar->TS1MotionY = motionY;
                avatar->TS1MotionPublishedX = Caller->Position().x;
                avatar->TS1MotionPublishedY = Caller->Position().y;
                Caller->VisualPosition(st::Vector3(motionX / 16.0f, motionY / 16.0f,
                    (Caller->Position().Level - 1) * 2.95f));
                if (TS1SharedModelRouting && avatar->TryTS1StopMotion())
                    return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
            } else {
                float t = (MoveTotalFrames == 0) ? 1.0f : MoveFrames / (float)MoveTotalFrames;
                Caller->VisualPosition(st::Vector3::Lerp(PreviousPosition.ToVector3(), CurrentWaypoint.ToVector3(), t));
                float tv = (MoveTotalFrames == 0) ? 0.0f : Velocity / (float)MoveTotalFrames;
                auto velocity = st::Vector3::Lerp(PreviousPosition.ToVector3(), CurrentWaypoint.ToVector3(), tv) - PreviousPosition.ToVector3();
                velocity.Z = 0;
                avatar->Velocity = velocity;
            }

            if (MoveTotalFrames == MoveFrames) {
                MoveTotalFrames = 0;
                while (MoveTotalFrames == 0) {
                    auto remains = AdvanceWaypoint();
                    if (!remains) {
                        MoveTotalFrames = -1;
                        if (EndWalk()) return CompleteRoute();
                    }
                }
            }
            return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
        }
    }
    return VMPrimitiveExitCode::GOTO_FALSE; //???
}

VMPrimitiveExitCode VMRoutingFrame::ResolveMovementCollision(int16_t status, VMEntity* blocker) {
    auto avatar = static_cast<VMAvatar*>(Caller);
    const VMPlacementResult result(static_cast<VMPlacementError>(status), blocker);
                //route failure, either something changed or we hit an avatar
                //on both cases try again, but if we hit an avatar then detect if they have a routing frame and stop us for a bit.
                //we stop the first collider because in most cases they're walking across our walk direction and the problem will go away after a second once they're past.
                //
                //if we need to route around a stopped avatar we add them to our "avatars to consider" set.

                bool routeAround = true;
                VMRoutingFrame* colRoute = nullptr;

                auto colAvatar = dynamic_cast<VMAvatar*>(result.Object);
                if (colAvatar != nullptr) {
                    VMStackFrame* colTopFrame = (colAvatar->Thread != nullptr && colAvatar->Thread->Stack.size() > 0) ? colAvatar->Thread->Stack.back().get() : nullptr;

                    //we already attempted to move around this avatar... if this happens too much give up.
                    if (AvatarsToConsider.count(colAvatar) && --Retries <= 0) {
                        SoftFail(VMRouteFailCode::NoPath, avatar);
                        return VMPrimitiveExitCode::CONTINUE;
                    }

                    if (colTopFrame != nullptr && colTopFrame->IsRoutingFrame()) {
                        colRoute = (VMRoutingFrame*)colTopFrame;
                        routeAround = (colRoute->WaitTime > 0);
                    }
                    else {
                        // FIX(sims) QA3: FreeSO counts a retry when the blocker is not walking (standing in the doorway,
                        // using something there). Without it a Sim blocked by a standing Sim shooed and waited forever.
                        --Retries;
                    }
                    if (routeAround) AvatarsToConsider.insert(colAvatar);
                }

                if (result.Object == nullptr || dynamic_cast<VMGameObject*>(result.Object) != nullptr) {
                    //this should not happen often. An object or other feature has blocked our path due to some change in its position.
                    //repeated occurances indicate that we are stuck in something.
                    //todo: is this safe for the robot lot?
                    if (--Retries <= 0) {
                        SoftFail(VMRouteFailCode::NoPath, avatar);
                        return VMPrimitiveExitCode::CONTINUE;
                    }
                }

                if (routeAround) {
                    auto oldWalk = std::make_shared<std::list<Point>>(*WalkTo);
                    if (AttemptWalk()) return VMPrimitiveExitCode::CONTINUE;
                    else {
                        //failed to walk around the object
                        if (colAvatar != nullptr) {
                            WalkTo = oldWalk;
                            if (CanShooAvatar(colAvatar)) {
                                const int moveAsideHeading = PlanTS1MoveAside(*colAvatar);
                                AvatarsToConsider.erase(colAvatar);
                                auto* callee = CreateMoveAsideMarker(*colAvatar, moveAsideHeading);
                                if (callee && VM()->TS1) {
                                    auto* marker = dynamic_cast<VMGameObject*>(callee);
                                    const bool directed = marker && marker->TS1MoveAsideSlot;
                                    const bool queued = colAvatar->Thread->EnqueueTS1MoveAside(callee,
                                        avatar->GetPersonData(VMPersonDataVariable::Priority));
                                    if (directed && queued && State == VMRoutingFrameState::WALKING) {
                                        if (BeginTS1PassageWait(*colAvatar, *marker))
                                            return VMPrimitiveExitCode::CONTINUE;
                                        TS1MoveAsideWaiting = true;
                                    }
                                } else if (callee && colRoute != nullptr) {
                                    colRoute->State = VMRoutingFrameState::SHOOED;
                                    colRoute->WalkTo = nullptr;
                                    colRoute->AvatarsToConsider.insert(avatar); //just to make sure they don't try route through us.

                                    auto tree = callee->GetBHAVWithOwner(SHOO_TREE, VM()->Context);
                                    if (tree != nullptr) {
                                        auto blockerThread = result.Object->Thread.get();
                                        auto before = blockerThread->Stack.size();
                                        blockerThread->ExecuteSubRoutine(colRoute, tree->bhav, tree->owner, Primitives::VMSubRoutineOperand());
                                        // FIX(sims): FreeSO — the shoo tree runs on the Destination object. FreeSims left the
                                        // blocked route's callee/stack object in the frame, so 'Move out of way' read the routing slot
                                        // of whatever the blocker was walking to (null ref / missing key -> the blocker was reset).
                                        if (blockerThread->Stack.size() > before) {
                                            auto frame = blockerThread->Stack.back();
                                            frame->StackObject = callee;
                                            frame->Callee = callee;
                                        }
                                    }

                                } else if (callee) {
                                    callee->PushUserInteraction(SHOO_INTERACTION, result.Object, VM()->Context);
                                }
                            }
                            WalkInterrupt(60);
                            return VMPrimitiveExitCode::CONTINUE;
                        }
                        SoftFail(VMRouteFailCode::DestTileOccupied, result.Object);
                        return VMPrimitiveExitCode::CONTINUE;
                    }
                } else {
                    WalkInterrupt(30);
                    return VMPrimitiveExitCode::CONTINUE;
                }
    return VMPrimitiveExitCode::CONTINUE;
}

#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
int VMRoutingFrame::PlanTS1MoveAside(VMAvatar& blocker, bool initialPassage) {
#else
int VMRoutingFrame::PlanTS1MoveAside(VMAvatar& blocker) {
#endif
    if (!VM()->TS1 || !TS1OriginalGraphRouting || !Slot || !Target ||
        !blocker.TS1NumericFootprintKnown || blocker.Container ||
        static_cast<VMAvatar*>(Caller)->GetPersonData(VMPersonDataVariable::Posture) != 0)
        return -1;
    auto* context = VM()->Context;
    VMSlotParser parser(Slot);
    parser.TS1IgnoredBlocker = &blocker;
    auto goals = parser.FindAvaliableLocations(Target, context, Caller);
    // The hypothetical route is used only to give the blocker a direction.
    // The requester must still replan against every actual obstacle.
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    std::function<bool()> canRequest;
    if (initialPassage && FSO::Common::TS1RoutePolicy::CheckPassageQueue)
        canRequest = [this, &blocker] { return CanShooAvatar(&blocker); };
    auto plan = FindTS1OriginalPath(*static_cast<VMAvatar*>(Caller), goals,
                                    parser.TS1MaximumScore, &blocker, canRequest);
#else
    auto plan = FindTS1OriginalPath(*static_cast<VMAvatar*>(Caller), goals, parser.TS1MaximumScore, &blocker);
#endif
    if (!plan) return -1;
    const auto position = blocker.Position();
    return TS1MoveAsideHeading(plan->Points, {position.x, position.y}, blocker.TS1NumericFootprint);
}

VMEntity* VMRoutingFrame::CreateMoveAsideMarker(VMAvatar& blocker, int heading) {
    auto* context = VM()->Context;
    auto* group = context->CreateObjectInstance(GOTO_GUID, blocker.Position(),
        FSO::LotView::Model::Direction::NORTH, VM()->TS1);
    if (!group || group->Objects.empty()) return nullptr;
    auto* destination = group->Objects.front();
    auto* marker = dynamic_cast<VMGameObject*>(destination);
    if (marker && heading >= 0 && VM()->TS1) {
        auto slot = TS1MoveAsideSlot(unsigned(heading), false);
        VMSlotParser parser(&slot);
        auto goals = parser.FindAvaliableLocations(marker, context, &blocker);
        if (!FindTS1OriginalPath(blocker, goals, parser.TS1MaximumScore))
            slot = TS1MoveAsideSlot(unsigned(heading), true);
        marker->TS1MoveAsideSlot = std::make_unique<SLOTItem>(slot);
    }
    return destination;
}

bool VMRoutingFrame::RequestTS1Passage(VMAvatar& blocker, int heading) {
    auto* marker = CreateMoveAsideMarker(blocker, heading);
    if (!marker || marker->Dead || !blocker.Thread->EnqueueTS1MoveAside(marker,
            static_cast<VMAvatar*>(Caller)->GetPersonData(VMPersonDataVariable::Priority)) ||
        !BeginTS1PassageWait(blocker, *marker)) return false;

    // Replan from the current scene. A canceled request consumes a retry.
    // FinishTS1PassageRequest restores the allowance on success.
    State = VMRoutingFrameState::INITIAL;
    --Retries;
    return true;
}

namespace {
bool IsNearbyTS1PassageObstacle(VMAvatar& candidate, const VMAvatar& requester) {
    if (&candidate == &requester || candidate.Dead || candidate.Container ||
        !candidate.TS1NumericFootprintKnown) return false;
    const auto origin = requester.Position();
    const auto position = candidate.Position();
    const int dx = int(position.x) - origin.x, dy = int(position.y) - origin.y;
    if (position.Level != origin.Level || std::abs(dx) > 48 || std::abs(dy) > 48 ||
        dx * dx + dy * dy > 48 * 48) return false;
    // The DVD applies the person-obstacle predicate across room boundaries.
    const auto flags = uint16_t(candidate.GetValue(VMStackObjectVariable::Flags));
    const bool walkable = (flags & 4) ? !(flags & 2) : bool(flags & 16);
    return !walkable || candidate.GetValue(VMStackObjectVariable::RoutePenalty) != 0;
}

VMAvatar* FirstTS1PassageBlocker(const std::vector<st::Point>& path,
                                const std::vector<VMAvatar*>& candidates) {
    // DVD 45bd9a walks the path first, using candidate order for ties.
    for (size_t i = 1; i < path.size(); ++i) {
        const auto start = path[i - 1];
        const int dx = path[i].X - start.X, dy = path[i].Y - start.Y;
        const int steps = std::max(std::abs(dx), std::abs(dy)) + 1;
        for (int step = 0; step < steps; ++step) {
            const int x = int(start.X + double(step) * dx / steps + .5);
            const int y = int(start.Y + double(step) * dy / steps + .5);
            for (auto* candidate : candidates) {
                if (candidate->Dead || candidate->Container) continue;
                const auto& bounds = candidate->TS1NumericFootprint;
                if (x >= bounds[0] && x < bounds[2] && y >= bounds[1] && y < bounds[3])
                    return candidate;
            }
        }
    }
    return nullptr;
}
}

bool VMRoutingFrame::TryTS1InitialPassage() {
    auto& avatar = *static_cast<VMAvatar*>(Caller);
    std::vector<VMAvatar*> candidates;
    for (auto* entity : VM()->TS1ObjectManagerOrder) {
        auto* candidate = dynamic_cast<VMAvatar*>(entity);
        if (candidate && IsNearbyTS1PassageObstacle(*candidate, avatar))
            candidates.push_back(candidate);
    }
    if (candidates.empty()) return false;

    // A person can affect route planning even if their queue already holds
    // a request and they cannot receive another one.
    for (auto* candidate : candidates) {
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        const int heading = PlanTS1MoveAside(*candidate, true);
#else
        const int heading = PlanTS1MoveAside(*candidate);
#endif
        if (heading >= 0 && CanShooAvatar(candidate) && RequestTS1Passage(*candidate, heading))
            return true;
    }

    VMSlotParser parser(Slot);
    auto goals = parser.FindAvaliableLocations(Target, VM()->Context, &avatar);
    auto plan = FindTS1OriginalPath(avatar, goals, parser.TS1MaximumScore);
    if (!plan) return false;
    auto* blocker = FirstTS1PassageBlocker(plan->Points, candidates);
    if (!blocker || !CanShooAvatar(blocker)) return false;
    const auto position = blocker->Position();
    const int heading = TS1MoveAsideHeading(plan->Points, {position.x, position.y},
        blocker->TS1NumericFootprint);
    return heading >= 0 && RequestTS1Passage(*blocker, heading);
}

bool VMRoutingFrame::TryTS1Passage() {
    if (!TS1OriginalGraphRouting || !Slot || !Target || Thread->IsCheck ||
        Retries < MAX_RETRIES) return false;
    auto* avatar = static_cast<VMAvatar*>(Caller);
    if (!avatar->GetFlag(VMEntityFlags::CanWalk) ||
        avatar->GetPersonData(VMPersonDataVariable::Posture) != 0) return false;
    // DVD45bb94 looks for a person blocking an initial or stalled route.
    // Ask only when omitting that person makes a path possible.
    const auto people = VM()->TS1ObjectManagerOrder;
    for (auto* entity : people) {
        auto* blocker = dynamic_cast<VMAvatar*>(entity);
        if (!blocker || !IsNearbyTS1PassageObstacle(*blocker, *avatar) || !CanShooAvatar(blocker)) continue;
        const int heading = PlanTS1MoveAside(*blocker);
        if (heading >= 0 && RequestTS1Passage(*blocker, heading))
            return true;
    }
    return false;
}

bool VMRoutingFrame::PushTS1PassageAction(const char* name, VMEntity* stackObject) {
    // DVD 45b671/45b721 look up the name in the requester's resource.
    // Pets reuse the human callback IDs for unrelated interactions.
    auto* names = Caller->TreeByName;
    if (!names) return false;
    const auto entry = names->find(name);
    if (entry == names->end() || !entry->second.bhav) return false;
    auto child = std::make_shared<VMStackFrame>();
    child->Caller = child->Callee = Caller;
    child->StackObject = stackObject;
    child->StackObjectRawID = stackObject->ObjectID;
    child->CodeOwner = Caller->Object;
    child->Routine = VM()->Assemble(entry->second.bhav);
    child->ActionTree = ActionTree;
    if (!Thread->Push(child)) return false;
    Thread->AcquireTS1ObjectUse(Caller, 0);
    return true;
}

bool VMRoutingFrame::BeginTS1PassageWait(VMAvatar& blocker, VMEntity& destination) {
    const auto& queue = blocker.Thread->Queue;
    for (const auto& action : queue) {
        if (!action || action->Cancelled || action->Callee != &destination ||
            action->InteractionNumber != SHOO_INTERACTION) continue;
        PassageWait = TS1PassageWait{&blocker, &destination, VM()->Context->Clock->Ticks, action->UID, Caller->Position()};
        // The accepted request survives a missing ask animation; DVD
        // 45b676/45b68a replan immediately if that animation cannot start.
        if (!PushTS1PassageAction(TS1PassageAskAnimation, &blocker))
            ReplanAfterTS1PassageWait(true);
        return true;
    }
    return false;
}

void VMRoutingFrame::FinishTS1PassageRequest(VMEntity* blocker, VMEntity* destination, uint16_t actionUID, bool success) {
    if (PassageWait && PassageWait->Blocker == blocker && PassageWait->Destination == destination &&
        PassageWait->ActionUID == actionUID) {
        if (PassageWait->Replanning) PassageWait.reset();
        else *PassageWait = {};
        if (success) Retries = MAX_RETRIES;
    }
}

bool VMRoutingFrame::ReferencesTS1Object(const VMEntity& object) const {
    return Target == &object ||
        (PassageWait && (PassageWait->Blocker == &object || PassageWait->Destination == &object));
}

void VMRoutingFrame::ForgetTS1PassageObject(VMEntity* object) {
    if (PassageWait && (PassageWait->Blocker == object || PassageWait->Destination == object)) {
        if (PassageWait->Replanning) PassageWait.reset();
        else *PassageWait = {};
    }
}

bool VMRoutingFrame::TS1PassageWait::HasLiveParticipants() const {
    return Blocker && !Blocker->Dead && Destination && !Destination->Dead;
}

bool VMRoutingFrame::HasTS1DetachedPassageWait() const {
    return PassageWait && !PassageWait->Replanning && PassageWait->HasLiveParticipants() &&
        !PassageWait->PendingOn(PassageWait->Blocker->Thread.get());
}

bool VMRoutingFrame::TS1PassageWait::PendingOn(const VMThread* thread) const {
    if (!thread || !HasLiveParticipants()) return false;
    return std::any_of(thread->Queue.begin(), thread->Queue.end(), [&](const auto& action) {
        return action && !action->Cancelled && action->UID == ActionUID &&
            action->Callee == Destination && action->InteractionNumber == SHOO_INTERACTION &&
            action->Mode == VMQueueMode::Normal;
    });
}

void VMRoutingFrame::CancelTS1PassageRequest() {
    if (!PassageWait) return;
    const auto request = *PassageWait;
    PassageWait.reset();
    if (!request.Blocker || request.Blocker->Dead || !request.Blocker->Thread ||
        !request.Destination || request.Destination->Dead) return;
    auto* thread = request.Blocker->Thread.get();
    if (request.PendingOn(thread))
        thread->CancelAction(request.ActionUID);
}

VMPrimitiveExitCode VMRoutingFrame::TickTS1PassageWait() {
    const auto request = *PassageWait;
    // The requester waits for a route result or the timer even when a higher
    // priority interaction has pruned the recipient's request from the queue.
    if (request.HasLiveParticipants() && VM()->Context->Clock->Ticks - request.Started < 100) {
        if (Thread->TS1ShouldNotifyIdle()) {
            // The wait tree would return immediately on notification.
            // Let the clip advance until the pending action can interrupt.
            if (!TS1RouteModelAllowsIdle(static_cast<const VMAvatar&>(*Caller)))
                return VMPrimitiveExitCode::CONTINUE_NEXT_TICK;
            HardFail(VMRouteFailCode::Interrupted, nullptr);
            return VMPrimitiveExitCode::CONTINUE;
        }
        if (PushTS1PassageAction(TS1PassageWaitAnimation, Caller)) return VMPrimitiveExitCode::CONTINUE;
    }
    ReplanAfterTS1PassageWait(request.Blocker && request.PendingOn(request.Blocker->Thread.get()));
    return VMPrimitiveExitCode::CONTINUE;
}

void VMRoutingFrame::ReplanAfterTS1PassageWait(bool pending) {
    // Completion or route exit still owns the outstanding request.
    if (pending) PassageWait->Replanning = true;
    else PassageWait.reset();
    // The path selected before the request may no longer lead around the Sim.
    // Rebuild destinations from the original slot and the current scene.
    Choices.reset();
    CurRoute.reset();
    RoomRouteInvalid = true;
    State = VMRoutingFrameState::INITIAL;
}

bool VMRoutingFrame::CanShooAvatar(VMAvatar* avatar) {
    if (VM()->TS1 && (Thread->IsCheck || !avatar->Thread)) return false;
    const auto hasOutstandingPassage = [](const VMRoutingFrame* route) {
        if (!route || !route->PassageWait || !route->PassageWait->Blocker) return false;
        const auto& passage = *route->PassageWait;
        return !passage.Replanning || passage.PendingOn(passage.Blocker->Thread.get());
    };
    if (hasOutstandingPassage(this)) return false;
    VMRoutingFrame* topRoute = nullptr;
    //look for top frame
    if (avatar->Thread != nullptr) {
        for (int i = (int)avatar->Thread->Stack.size() - 1; i >= 0; i--) {
            auto frame = avatar->Thread->Stack[i].get();
            if (frame->IsRoutingFrame()) {
                topRoute = (VMRoutingFrame*)frame;
                break;
            }
        }
    }

    if (hasOutstandingPassage(topRoute)) return false;

    //check both the top route frame its parent for ones postponed by shooing,
    //as the top frame will most likely be walking as part of the shoo, and the postponed frame will be the parent.
    //check the parent too just in case they got shooed this frame by another avatar
    if (topRoute != nullptr && (topRoute->State == VMRoutingFrameState::SHOOED || (topRoute->ParentRoute != nullptr && topRoute->ParentRoute->State == VMRoutingFrameState::SHOOED)))
        return false;

    //check if the shoo interaction is present on their action queue. callee GUID (destination obj) and
    //interaction id must match.
    if (avatar->Thread != nullptr)
        for (auto& x : avatar->Thread->Queue)
            if (x && x->Callee && x->Callee->Object && x->Callee->Object->GUID == GOTO_GUID &&
                x->InteractionNumber == SHOO_INTERACTION) return false;

    return true;
}

void VMRoutingFrame::WalkInterrupt(int32_t waitTime) {
    if (State == VMRoutingFrameState::WALKING) {
        //only wait if we're walking
        WaitTime = std::max(waitTime, WaitTime);
    }
}

VMRoutingFrame* VMRoutingFrame::GetParentFrame() {
    //look for parent frame
    for (int i = (int)Thread->Stack.size() - 2; i >= 0; i--) {
        auto frame = Thread->Stack[i].get();
        if (frame->IsRoutingFrame()) {
            return (VMRoutingFrame*)frame;
        }
    }
    return nullptr;
}

bool VMRoutingFrame::CanPortalTurn() {
    auto rf = ParentRoute;
    if (rf == nullptr) rf = this;
    return (rf->State != VMRoutingFrameState::ROOM_PORTAL || rf->PortalTurns++ == 0);
}

void VMRoutingFrame::BeginWalk() { //faces the avatar towards the initial walk direction and begins walking.
    WalkDirection = Caller->RadianDirection();
    auto directionDiff = DirectionUtils::Difference(Caller->RadianDirection(), TargetDirection);

    bool hardStart = CanPortalTurn();
    Velocity = (hardStart) ? 0 : 8;

    if (UsesTS1SourceLookahead()) {
        // Beginning a path is not the source's final in-place orientation
        // state. Ordinary walking can steer through a small mismatch; only
        // a sharp heading difference enters the standing turn FSM.
        auto avatar = static_cast<VMAvatar*>(Caller);
        if (TS1SharedModelRouting && !Thread->IsCheck &&
            !avatar->TS1AnimationController.OriginalLifecycle &&
            !avatar->TS1ExternalAnimationClock && Thread->TS1RouteDefaultsKnown &&
            Thread->TS1RouteDefaultsCount == 0 && avatar->TS1ModelMotion.Kind == Routing::TS1MotionKind::None) {
            const bool standingRoute = TS1OriginalGraphRouting && !InPool()
                && !avatar->GetPersonData(VMPersonDataVariable::IsSwimming)
                && avatar->GetPersonData(VMPersonDataVariable::Posture) == 0
                && !avatar->Container
                && !avatar->TS1AnimationController.MotionTransitionKnown;
            const bool carrying = avatar->GetSlot(0) != nullptr;
            const bool idleRoute = standingRoute && IsOutermostRoute() && !ActionTree
                && Thread->ActiveQueueBlock == -1 && !carrying;
            // A fresh route to an object's slot can start after the pickup
            // clip has finished. The item stays in the physical hand;
            // adoption still requires idle foreground and carry channels.
            const bool actionRoute = standingRoute && hardStart && ActionTree && Slot && Target
                && Thread->ActiveQueueBlock >= 0;
            const bool carryingRoute = actionRoute && carrying;
            // A restored action can finish its classic animation before
            // requesting a fresh relative route. Its drained controller can
            // then use the same start and turn transitions as a new action.
            const bool relativeRoute = actionRoute && IsOutermostRoute()
                && Slot->RoutingPolicy == SLOTRoutingPolicy::TS1RelativePosition;
            // An ordinary authored slot action can also begin after all of
            // the imported animation channels have drained.
            const bool authoredSlot = actionRoute && IsOutermostRoute() && !OwnedSlot
                && Slot->RoutingPolicy == SLOTRoutingPolicy::Authored;
            if (avatar->IsPet() || idleRoute || carryingRoute || relativeRoute || authoredSlot) {
                avatar->AdoptTS1AnimationControllerWhenIdle(true);
            }
        }
        const bool sourceStart = hardStart && TS1SharedModelRouting
            && avatar->UsesTS1OriginalLocomotion() && !Thread->IsCheck;
        const bool sourceHeading = sourceStart && avatar->TS1AnimationController.MotionStepKnown;
        const bool rebaseHeading = sourceHeading &&
            avatar->TS1ModelMotion.Kind == Routing::TS1MotionKind::None;
        if (rebaseHeading) {
            // The source model copies the published heading before it
            // classifies the first turn. The previous route's fractional
            // heading can choose a different clip even in the same octant.
            avatar->Direction(avatar->Direction());
            WalkDirection = avatar->RadianDirection();
            directionDiff = DirectionUtils::Difference(WalkDirection, TargetDirection);
        }
        bool terminalApproach = WalkTo && WalkTo->empty();
        if (sourceStart && WalkTo && !WalkTo->empty()
            && PreviousPosition != LotTilePos::OUT_OF_WORLD && CurrentWaypoint != LotTilePos::OUT_OF_WORLD) {
            // The initial turn uses the same rounded segment sample as the
            // gait update. Leave the path cursor untouched until motion starts.
            const auto position = Caller->Position();
            const auto& names = InPool() ? avatar->SwimAnimations : avatar->WalkAnimations;
            const size_t gaitCode = WalkStyle() == 1 ? 21 : 20;
            const auto content = FSO::Content::Content::Get();
            if (content && content->AvatarAnimations && gaitCode < names.size() && PreviousPosition.Level == position.Level
                && CurrentWaypoint.Level == position.Level) {
                const auto gait = content->AvatarAnimations->Get(names[gaitCode] + ".anim");
                if (gait) {
                    const float radius = gait->Distance * 0.5f * (16.0f / 3.0f);
                    auto sample = Routing::TS1SegmentLookahead(position.x, position.y,
                        PreviousPosition.x, PreviousPosition.y, CurrentWaypoint.x, CurrentWaypoint.y, radius);
                    if (!sample.Found && TS1OriginalGraphRouting) {
                        Point start(CurrentWaypoint.x, CurrentWaypoint.y);
                        // Inspect the same intermediate segments as the gait
                        // update without consuming them. The last physical
                        // segment aims directly at the route destination.
                        for (auto next = WalkTo->begin(); next != WalkTo->end() && !sample.Found; ++next) {
                            const auto& end = *next;
                            if (std::next(next) == WalkTo->end()) {
                                terminalApproach = true;
                                sample = {true, CurRoute->Position.x, CurRoute->Position.y};
                                break;
                            }
                            sample = Routing::TS1SegmentLookahead(position.x, position.y,
                                start.X, start.Y, end.X, end.Y, radius);
                            start = end;
                        }
                    }
                    if (sample.Found && (sample.X != position.x || sample.Y != position.y)) {
                        TargetDirection = std::atan2(float(sample.X - position.x), -float(sample.Y - position.y));
                        directionDiff = DirectionUtils::Difference(Caller->RadianDirection(), TargetDirection);
                    }
                }
            }
        }
        const bool pet = avatar->GetPersonData(VMPersonDataVariable::Gender) > 1;
        const float factor = avatar->TS1MotionRate < 1.0f ? avatar->TS1MotionRate : 1.0f;
        const float threshold = pet ? 0.8f : 2.0f / factor;
        constexpr double eighthTurn = M_PI / 4.0;
        // A published heading is a whole octant. The render angle is a
        // float in radians and its round trip can cross a turn threshold.
        const float startOctant = static_cast<float>(WalkDirection / eighthTurn);
        const float angularDifference = sourceHeading
            ? static_cast<float>(TargetDirection / eighthTurn) -
                (rebaseHeading ? std::round(startOctant) : startOctant)
            : static_cast<float>(directionDiff / eighthTurn);
        const float difference = Routing::TS1SelectTurn(angularDifference, avatar->TS1MotionRate,
            avatar->GetPersonData(VMPersonDataVariable::Gender)).Difference;
        const bool dryStopRoute = TS1SharedModelRouting && TS1OriginalGraphRouting && !InPool() &&
            !avatar->GetPersonData(VMPersonDataVariable::IsSwimming) &&
            Caller->GetValue(VMStackObjectVariable::RoutePrefference) == 0;
        if (hardStart && (difference >= threshold || difference <= -threshold)) {
            // If lookahead reaches the final segment, evaluate the stop
            // window before the turn replaces the preceding gait.
            const auto* foreground = avatar->CurrentAnimationState();
            const bool ended = foreground && foreground->EndReached && !foreground->Loop && foreground->Anim;
            const auto motionCode = avatar->TS1AnimationController.MotionCode;
            const bool interruptibleGait = foreground && foreground->Anim && !foreground->TS1ScriptAnimation &&
                foreground->TS1ScriptInterruptible != 0 && (motionCode == 20 || motionCode == 21);
            if (sourceStart && dryStopRoute && Slot && Target && CurRoute && terminalApproach &&
                (!foreground || ended || interruptibleGait) && avatar->TS1ModelMotion.Kind == Routing::TS1MotionKind::None) {
                if (StartTS1RouteMotion(*avatar)) {
                    const float dx = CurRoute->Position.x - avatar->TS1MotionX;
                    const float dy = CurRoute->Position.y - avatar->TS1MotionY;
                    if (interruptibleGait)
                        avatar->TS1ModelMotion.ForegroundInterruptible = foreground->TS1ScriptInterruptible;
                    const auto stop = Routing::TS1StepStopWindow(avatar->TS1ModelMotion, std::sqrt(dx * dx + dy * dy),
                        foreground ? foreground->TS1Phase : 0.f, foreground != nullptr, ended,
                        foreground ? foreground->Speed : 0.f, foreground ? foreground->Anim->Duration : 0.f,
                        avatar->TS1MotionRate, WalkStyle(), false, avatar->TS1AnimationTimestamp(),
                        foreground ? foreground->Weight : 1.f);
                    if (stop == Routing::TS1StopWindowStep::Created && !WalkTo->empty()) {
                        // The request already owns the complete path. Advance
                        // its cursor without changing the prepared heading.
                        const auto heading = TargetDirection;
                        while (AdvanceWaypoint()) {}
                        TargetDirection = heading;
                    }
                } else if (State == VMRoutingFrameState::FAILED) {
                    return;
                }
            }
            if (sourceStart && !avatar->TS1ModelMotion.ModelUpdating) {
                // The DVD updates the rate before the model enters the turn.
                // This route can start the turn during script dispatch.
                const auto stateBeforeTurn = avatar->TS1ModelMotion.Kind == Routing::TS1MotionKind::None
                    ? avatar->TS1AnimationController.ModelState : avatar->TS1ModelMotion.ModelState;
                avatar->UpdateTS1MotionRate(stateBeforeTurn);
            }
            if (Turn(sourceStart ? difference * eighthTurn : directionDiff)) {
                State = VMRoutingFrameState::BEGIN_TURN;
                return;
            }
        }
        State = VMRoutingFrameState::WALKING;
        if (!dryStopRoute && (!TS1SharedModelRouting || !avatar->UsesTS1OriginalLocomotion()))
            StartWalkAnimation();
        return;
    }

    if (hardStart && Turn(directionDiff)) {
        State = VMRoutingFrameState::BEGIN_TURN;
    } else {
        State = VMRoutingFrameState::WALKING;
        Caller->RadianDirection((float)TargetDirection);
        StartWalkAnimation();
    }
}

VMPrimitiveExitCode VMRoutingFrame::CompleteRoute() {
    if (!VM()->TS1) return VMPrimitiveExitCode::RETURN_TRUE;
    auto avatar = static_cast<VMAvatar*>(Caller);
    auto& motion = avatar->TS1ModelMotion;
    if (TS1SharedModelRouting && motion.ModelUpdating && avatar->OwnsTS1MotionRequest(this)) {
        const bool completedNoStop = motion.Outcome == 1 && avatar->TS1AnimationController.MotionStepKnown
            && Caller->GetValue(VMStackObjectVariable::RoutePrefference) != 0
            && (motion.Status == 2 || avatar->UsesTS1OriginalLocomotion());
        motion.Status = 2;
        avatar->SetTS1MotionModelState(3);
        if (!completedNoStop) motion.Outcome = 2;
        return VMPrimitiveExitCode::RETURN_TRUE;
    }
    const auto request = TS1PendingFootprintKnown ? TS1PendingFootprint : int16_t(0);
    if (request) avatar->SetPersonData(VMPersonDataVariable::FootprintExtension, request);
    const auto valid = avatar->PositionValid(avatar->Position(), avatar->Direction(), VM()->Context);
    if (valid.Status != VMPlacementError::Success) {
        if (request) avatar->SetPersonData(VMPersonDataVariable::FootprintExtension, 0);
        if (avatar->GetPersonData(VMPersonDataVariable::Posture) == 0) {
            HardFail(VMRouteFailCode::Unknown, valid.Object);
            return VMPrimitiveExitCode::CONTINUE;
        }
        return VMPrimitiveExitCode::RETURN_TRUE;
    }
    avatar->RefreshTS1Footprint();
    return VMPrimitiveExitCode::RETURN_TRUE;
}

bool VMRoutingFrame::EndWalk() { //returns true if we should exit immediately.
    auto avatar = (VMAvatar*)Caller;
    if (TS1SharedModelRouting && avatar->OwnsTS1MotionRequest(this)
        && avatar->TS1ModelMotion.Status == 1) {
        // The model creates/consumes its stop window before this planner
        // proceeds to the final orientation. Reaching the last waypoint alone
        // must not complete the request or consume a just-created window.
        State = VMRoutingFrameState::TURN_ONLY;
        return false;
    }
    WalkDirection = Caller->RadianDirection();
    TargetDirection = CurRoute->RadianDirection;

    avatar->SetPersonData(VMPersonDataVariable::RouteEntryFlags, (int16_t)CurRoute->RouteEntryFlags);
    //45b951: OD9 bypasses the final facing assignment, not just its animation.
    if (TS1SharedModelRouting
        && (avatar->UsesTS1OriginalLocomotion() ||
            (avatar->TS1ModelMotion.Status == 2 && avatar->TS1ModelMotion.Outcome == 1))
        && avatar->TS1AnimationController.MotionStepKnown
        && Caller->GetValue(VMStackObjectVariable::RoutePrefference) != 0) return true;

    // The final turn subtracts the DVD model's headings in eighth-turn units.
    // Subtracting radians first can move an exact boundary past the cutoff.
    constexpr double eighthTurn = M_PI / 4.0;
    const bool sourceTurning = UsesTS1SourceTurning();
    const auto directionDiff = sourceTurning
        ? (Routing::TS1ModelHeadingUnits(TargetDirection) - Routing::TS1ModelHeadingUnits(WalkDirection)) * eighthTurn
        : DirectionUtils::Difference(WalkDirection, TargetDirection);
    const auto& motion = avatar->TS1ModelMotion;
    // The DVD model can turn after consuming its stop window while the
    // parent script is still waiting for the portal route to finish.
    const bool sourceFinalFacing = sourceTurning && TS1OriginalGraphRouting && TS1SharedModelRouting &&
        avatar->UsesTS1OriginalLocomotion() && avatar->OwnsTS1MotionRequest(this) &&
        motion.ModelUpdating && motion.Status == -1;
    if (!CurRoute->FaceAnywhere && (sourceFinalFacing || CanPortalTurn()) && Turn(directionDiff)) {
        State = VMRoutingFrameState::END_TURN;
    } else {
        if (!CurRoute->FaceAnywhere) avatar->RadianDirection(CurRoute->RadianDirection);
        return true; //we are here!
    }
    return false;
}

int VMRoutingFrame::StepTS1FinalAnchor() {
    auto avatar = static_cast<VMAvatar*>(Caller);
    auto& model = avatar->TS1ModelMotion;
    if (!CurRoute || !avatar->OwnsTS1MotionRequest(this)) return 0;
    const float dx = CurRoute->Position.x - avatar->TS1MotionX;
    const float dy = CurRoute->Position.y - avatar->TS1MotionY;
    const float distance = std::sqrt(dx * dx + dy * dy);
    auto clip = avatar->CurrentAnimationState();
    const bool direct = avatar->GetPersonData(static_cast<VMPersonDataVariable>(64)) != 0;
    Routing::TS1StopWindowStep step;
    if (Caller->GetValue(VMStackObjectVariable::RoutePrefference) != 0) {
        const float threshold = WalkStyle() == 1 ? 3.f : 2.f;
        if (model.Outcome == 0 && distance >= threshold * 1.5f) return 0;
        model.Outcome = 1;
        const int terminal = avatar->UsesTS1OriginalLocomotion() || !InPool()
            ? avatar->PrepareTS1NoStopTerminal(CurRoute->Position.x, CurRoute->Position.y,
                CurRoute->FaceAnywhere ? avatar->RadianDirection() : CurRoute->RadianDirection)
            : 0;
        if (terminal == 1) return 3; // last-direction proposal through WALKING validation
        if (terminal == 2) return 2;
        if (terminal == 3) return 1; // reversed-start state7, no displacement this call
        step = Routing::TS1StopWindowStep::Finalize;
    } else {
        step = Routing::TS1StepStopWindow(model, distance, clip ? clip->TS1Phase : 0.f,
            clip != nullptr, clip && clip->EndReached, clip ? clip->Speed : 0.f,
            clip && clip->Anim ? clip->Anim->Duration : 0.f, avatar->TS1MotionRate,
            WalkStyle(), direct, avatar->TS1AnimationTimestamp(), clip ? clip->Weight : 1.f);
    }
    // Let an eligible start clip begin even when a stop window exists.
    if (step != Routing::TS1StopWindowStep::Finalize)
        return step == Routing::TS1StopWindowStep::Created ? 1 : 0;
    if (avatar->UsesTS1OriginalLocomotion())
        avatar->TS1AnimationController.StopLatched = avatar->TS1AnimationController.StepLatched = 0;
    model.TargetX = avatar->TS1MotionX = CurRoute->Position.x;
    model.TargetY = avatar->TS1MotionY = CurRoute->Position.y;
    model.TargetHeading = CurRoute->FaceAnywhere ? avatar->RadianDirection() : CurRoute->RadianDirection;
    model.PathCursor = model.Path.size() >= 2 ? int32_t(model.Path.size() - 2) : -1;
    model.StopDeadline = 0; model.Status = -1; avatar->SetTS1MotionModelState(3);
    model.SegmentProgress = 1.f;
    if (avatar->UsesTS1OriginalLocomotion()) avatar->ClearTS1MotionAnimation();
    else avatar->Animations.clear();
    model.BlendActive = false; model.ForegroundAnimation.clear(); model.ForegroundInterruptible = 0;
    return 2;
}

bool VMRoutingFrame::Turn(double directionDiff) {
    auto obj = (VMAvatar*)Caller;
    int off = (directionDiff > 0) ? 0 : 1;
    auto absDiff = std::abs(directionDiff);
    auto& anims = (InPool()) ? obj->SwimAnimations : obj->WalkAnimations;

    if (UsesTS1SourceTurning()) {
        const auto turn = Routing::TS1SelectTurn(static_cast<float>(directionDiff / (M_PI / 4.0)),
            obj->TS1MotionRate, obj->GetPersonData(VMPersonDataVariable::Gender));
        if (!turn.Animate) return false;
        WalkDirection = obj->RadianDirection();
        TurnTweak = turn.Residual * static_cast<float>(M_PI / 4.0);
        if (TS1SharedModelRouting && obj->UsesTS1OriginalLocomotion()) {
            if (!obj->OwnsTS1MotionRequest(this)) {
                obj->TS1MotionX = obj->Position().x; obj->TS1MotionY = obj->Position().y;
                obj->TS1MotionPublishedX = obj->Position().x; obj->TS1MotionPublishedY = obj->Position().y;
                obj->TS1MotionPositionKnown = true;
            }
            obj->ClearTS1MotionAnimation();
            auto clip = obj->SelectTS1MotionAnimation(turn.ClipCode, false);
            clip->TS1CompositionPriority = 5; //58f5ea→598687
            obj->BeginTS1MotionTransition(4, obj->TS1MotionX, obj->TS1MotionY,
                float(WalkDirection + TurnTweak), obj->TS1MotionX, obj->TS1MotionY, float(TargetDirection));
        } else {
            obj->Animations.clear();
            PlayAnim(anims[turn.ClipCode], obj);
        }
        return true;
    }

    std::string animName;
    if (absDiff >= M_PI - 0.01) //full 180 turn
    {
        animName = anims[4 + off];
        TurnTweak = 0;
    } else if (absDiff >= (M_PI / 2) - 0.01) //>=90 degree turn
    {
        animName = anims[6 + off];
        TurnTweak = (float)(absDiff - (M_PI / 2));
    } else if (absDiff >= (M_PI / 4) - 0.01) //>=45 degree turn
    {
        animName = anims[8 + off];
        TurnTweak = (float)(absDiff - (M_PI / 4));
    } else {
        //turning animation not needed for small rotations!
        return false;
    }

    obj->Animations.clear();
    auto anim = PlayAnim(animName, obj);
    if (!UsesTS1SourceLocomotion() && WalkStyle() == 1) anim->Speed = 2.0f;
    auto frames = anim->Anim->NumFrames();
    TurnTweak /= (frames == 0) ? 1.0f : frames / anim->Speed;
    if (off == 1) TurnTweak = -TurnTweak;
    return true;
}

void VMRoutingFrame::StartWalkAnimation() {
    auto obj = (VMAvatar*)Caller;
    auto pool = InPool();
    auto& anims = (pool) ? obj->SwimAnimations : obj->WalkAnimations;

    if (UsesTS1SourceLocomotion()) {
        if (TS1SharedModelRouting && obj->UsesTS1OriginalLocomotion()) {
            const int gait = TS1GaitModelState();
            const int code = gait == 10 ? 21 : 20;
            const auto previous = obj->CurrentAnimationState();
            const bool replacing = !previous || obj->TS1AnimationController.MotionCode != code;
            const float phase = previous && previous->Anim->IsMoving ? previous->TS1Phase : 0.f;
            const auto clip = obj->SelectTS1MotionAnimation(code, true);
            if (replacing) { clip->TS1Phase = phase; clip->SyncTS1Frame(); }
            clip->Speed = obj->TS1MotionRate;
            auto& controller = obj->TS1AnimationController;
            controller.Moving = controller.StepLatched = 1;
            obj->SetTS1MotionModelState(gait);
            return;
        }
        const auto& name = anims[(WalkStyle() == 1) ? 21 : 20];
        if (obj->Animations.size() != 1 || obj->Animations[0]->Anim->Name != name ||
            !obj->Animations[0]->TS1Clock) {
            obj->Animations.clear();
            auto state = PlayAnim(name, obj);
            state->Loop = true;
        }
        obj->Animations[0]->Speed = obj->TS1MotionRate;
        if (!obj->TS1ModelMotion.BlendActive
            || obj->TS1ModelMotion.ForegroundAnimation != obj->Animations[0]->Anim->Name)
            obj->Animations[0]->Weight = 1.0f;
        return;
    }

    if (obj->Animations.size() == 3 &&
        obj->Animations[0]->Anim->Name == anims[3] &&
        obj->Animations[1]->Anim->Name == anims[(WalkStyle() == 1) ? 21 : 20]) return; //hacky check to test if we're already doing a walking animation.

    //we set up a very specific collection of animations.
    //The original game gets its walk animation by confusingly combining two of the walk animations and running them at 1.5x speed.
    //We also want to store the standing pose in the first animation slot so that we can blend into and out of it with velocity.

    obj->Animations.clear();
    auto anim = PlayAnim(anims[3], obj); //stand animation (TODO: what about swimming?)
    anim->Weight = 0.0f;
    anim->Loop = true;
    anim = PlayAnim(anims[(WalkStyle() == 1) ? 21 : 20], obj); //Run full:Walk Full
    anim->Weight = 0.66f;
    anim->Speed = 1.5f;
    anim->Loop = true;
    anim = PlayAnim(anims[(WalkStyle() == 1 || pool) ? 21 : (obj->IsPet() ? 20 : 25)], obj); //Run full:Walk Half
    anim->Weight = 0.33f;
    anim->Speed = 1.5f;
    anim->Loop = true;
}

VMAnimationState* VMRoutingFrame::PlayAnim(const std::string& name, VMAvatar* avatar) {
    auto animation = FSO::Content::Content::Get()->AvatarAnimations->Get(name + ".anim");
    // C#: new VMAnimationState(null) threw a NullReferenceException (caught by the thread -> reset); don't crash.
    if (animation == nullptr) throw std::runtime_error("Object reference not set to an instance of an object. (missing animation " + name + ")");
    auto state = std::make_shared<VMAnimationState>(animation, false);
    if (UsesTS1SourceLocomotion()) avatar->StartTS1Animation(state, avatar->TS1MotionRate);
    avatar->Animations.push_back(state);
    return state.get();
}

Point VMRoutingFrame::TS1Lookahead(float x, float y, float radius) {
    // The last point remains the goal in the current native path adapter.
    // Original near-end anchor sampling/retiming is a separate source contract.
    while (!WalkTo->empty()) {
        const auto sample = Routing::TS1SegmentLookahead(x, y,
            PreviousPosition.x, PreviousPosition.y, CurrentWaypoint.x, CurrentWaypoint.y, radius);
        if (sample.Found) return Point(sample.X, sample.Y);
        if (!AdvanceWaypoint()) break;
    }
    return Point(CurrentWaypoint.x, CurrentWaypoint.y);
}

bool VMRoutingFrame::AdvanceWaypoint() {
    if (WalkTo->size() == 0) return false;

    const auto previousWaypoint = CurrentWaypoint;
    auto point = WalkTo->front();
    WalkTo->pop_front();
    auto avatar = static_cast<VMAvatar*>(Caller);
    if (TS1SharedModelRouting && avatar->OwnsTS1MotionRequest(this)
        && avatar->TS1ModelMotion.PathCursor + 1 < int32_t(avatar->TS1ModelMotion.Path.size()) - 1)
        ++avatar->TS1ModelMotion.PathCursor;
    if (WalkTo->size() > 0) {
        CurrentWaypoint = LotTilePos((int16_t)point.X, (int16_t)point.Y, Caller->Position().Level);
    }
    else CurrentWaypoint = CurRoute->Position; //go directly to position at last
    PreviousPosition = UsesTS1SourceLookahead() && previousWaypoint != LotTilePos::OUT_OF_WORLD
        ? previousWaypoint : Caller->Position();
    MoveFrames = 0;

    MoveTotalFrames = ((LotTilePos::Distance(CurrentWaypoint, Caller->Position()) * 20) / 2);
    if (((VMAvatar*)Caller)->IsPet() || InPool()) MoveTotalFrames *= 2;
    MoveTotalFrames = std::max<int32_t>(1, MoveTotalFrames / ((WalkStyle() == 1) ? 3 : 1));

    WalkDirection = Caller->RadianDirection();
    TargetDirection = std::atan2((double)(CurrentWaypoint.x - Caller->Position().x), (double)(Caller->Position().y - CurrentWaypoint.y)); //y+ as north. x+ is -90 degrees.
    TurnFrames = 10;
    return true;
}

}}}
