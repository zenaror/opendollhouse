/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include <typeinfo>

namespace FSO::Common::VitaAvatarScan {
// Set during host initialization, before the simulation starts.
inline bool Enabled = false;

inline SimAntics::VMAvatar* Find(SimAntics::VMEntity* entity) {
    // Reject only an exact game object. A different type_info address
    // (including duplicate descriptors) always takes the normal cast.
    if (Enabled && entity && &typeid(*entity) == &typeid(SimAntics::VMGameObject))
        return nullptr;
    return dynamic_cast<SimAntics::VMAvatar*>(entity);
}
}
