/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
#pragma once

#include "content/ContentManager.h"
#include "files/formats/iff/chunks/BHAV.h"
#include "files/formats/iff/chunks/OBJf.h"
#include <array>
#include <set>
#include <vector>

namespace FSO::SimAntics::Utils {

using FSO::Files::Formats::IFF::Chunks::BHAV;

// DVD 402741: the entry point's flags occupy the upper word before
// adding the flags of every distinct reachable tree, including the root.
inline uint32_t ClassicBehaviorVersion(const FSO::Content::GameObject& object,
                                const FSO::Content::GameGlobal* globals, uint16_t root) {
    const auto findTree = [&](uint16_t id) -> const BHAV* {
        if (id < 4096) return globals && globals->Resource ? globals->Resource->Get<BHAV>(id) : nullptr;
        if (id < 8192) return object.Resource->Get<BHAV>(id);
        return object.Resource->SemiGlobal ? object.Resource->SemiGlobal->Get<BHAV>(id) : nullptr;
    };
    if (root < 256) return 0;
    const auto* rootTree = findTree(root);
    if (!rootTree) return 0;
    uint32_t version = uint32_t(rootTree->Flags) << 16;
    std::set<uint16_t> visited{root};
    std::vector<const BHAV*> pending{rootTree};
    while (!pending.empty()) {
        const auto* tree = pending.back();
        pending.pop_back();
        version += tree->Flags;
        for (const auto& instruction : tree->Instructions) {
            const uint16_t id = instruction.Opcode & 0x7fff;
            if (id < 256 || !visited.insert(id).second) continue;
            if (const auto* child = findTree(id)) pending.push_back(child);
        }
    }
    return version;
}

inline std::array<uint32_t, 2> ClassicEntryVersions(const Content::GameObject& object,
                                                     const Content::GameGlobal* globals) {
    using FSO::Files::Formats::IFF::Chunks::OBJf;
    uint16_t init = object.OBJ->BHAV_Init;
    uint16_t main = object.OBJ->BHAV_MainID;
    if (const auto* functions = object.Resource->Get<OBJf>(object.OBJ->ChunkID)) {
        init = functions->functions.empty() ? 0 : functions->functions[0].ActionFunction;
        main = functions->functions.size() > 1 ? functions->functions[1].ActionFunction : 0;
    }
    return {ClassicBehaviorVersion(object, globals, init), ClassicBehaviorVersion(object, globals, main)};
}

} // namespace FSO::SimAntics::Utils
