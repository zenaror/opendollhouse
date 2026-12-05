/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <algorithm>
#include <cstddef>
#include "simantics/entities/VMAvatar.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMQueuedAction.h"

namespace simapp {
// Bind all queue displays to the selected actor and its actual queue indices.
template<class Paint>
void VisitVisibleQueue(FSO::SimAntics::VMAvatar& actor, size_t limit, Paint paint) {
    using Mode = FSO::SimAntics::Engine::VMQueueMode;
    const auto& thread = *actor.Thread;
    const int active = thread.ActiveQueueBlock;
    bool seenParent = false;
    for (size_t i = 0; i < thread.Queue.size() && limit; ++i) {
        const auto& action = thread.Queue[i];
        if (!action || int(i) < active || action->HasHiddenIcon() || action->Mode == Mode::Idle ||
            (i && action->Mode == Mode::ParentExit)) continue;
        if (action->Mode == Mode::ParentIdle) {
            if (seenParent) continue;
            seenParent = true;
        }
        const int priority = int(i) == active
            ? actor.GetPersonData(FSO::SimAntics::Model::VMPersonDataVariable::Priority) : action->Priority;
        paint(i, action, int(i) == std::max(0, active), action->Cancelled && priority <= 0);
        --limit;
    }
}
}
