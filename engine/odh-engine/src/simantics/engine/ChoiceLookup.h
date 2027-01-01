/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. See https://mozilla.org/MPL/2.0/. */
#pragma once
#include "simantics/VM.h"
#include "simantics/engine/VMStackFrame.h"
#include "content/ContentManager.h"
#include "files/formats/iff/chunks/BHAV.h"
#include <array>
#include <memory>
#include <new>

namespace FSO::SimAntics::Engine {
// Resource definitions are stable within one synchronous TS1 choice.
// Never cache a decision, a score, or a live frame. In particular, a test tree
// can change the RNG, temporary registers and the current advertisements.
class ChoiceLookup {
    using Resource = FSO::Content::GameIffResource;
    using Tree = FSO::Files::Formats::IFF::Chunks::BHAV;
    struct Entry {
        Resource* source = nullptr;
        Tree* tree = nullptr;
    };
    using Table = std::array<Entry, 512>;
    std::unique_ptr<Table> entries;
    VM& machine;
    ChoiceLookup* previous;

public:
    // Scratch for writing retained words only. Never placed on the VM stack.
    VMStackFrame retained;
    ChoiceLookup(VM& owner, bool enabled)
        : entries(enabled ? new (std::nothrow) Table{} : nullptr),
          machine(owner), previous(owner.ActiveChoiceLookup) {
        machine.ActiveChoiceLookup = entries ? this : nullptr;
    }
    ~ChoiceLookup() { machine.ActiveChoiceLookup = previous; }
    ChoiceLookup(const ChoiceLookup&) = delete;
    ChoiceLookup& operator=(const ChoiceLookup&) = delete;

    Tree* Get(Resource* source, uint16_t id) {
        if (!source) return nullptr;
        auto& entry = (*entries)[id % entries->size()];
        if (entry.source == source && entry.tree && entry.tree->ChunkID == id) return entry.tree;
        auto* tree = source->Get<Tree>(id);
        entry = {source, tree};
        return tree;
    }
};
}
