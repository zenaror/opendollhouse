// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "common/TS1TickPolicy.h"
#include "simantics/entities/VMAvatar.h"
#include <typeinfo>

namespace FSO::SimAntics::Engine {
inline VMAvatar* ScriptPerson(VMEntity* entity) {
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    // A positive identity match proves the exact dynamic type. A subclass
    // or a second copy of the type descriptor takes the ordinary RTTI path.
    if (FSO::Common::TS1TickPolicy::SocialChecks && entity &&
        &typeid(*entity) == &typeid(VMAvatar))
        return static_cast<VMAvatar*>(entity);
#endif
    return dynamic_cast<VMAvatar*>(entity);
}
}
