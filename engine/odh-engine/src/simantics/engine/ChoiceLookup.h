/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. See https://mozilla.org/MPL/2.0/. */
#pragma once
#include "simantics/VM.h"
#include "simantics/engine/VMStackFrame.h"
#include "content/ContentManager.h"
#include "files/formats/iff/chunks/BHAV.h"
#include "files/formats/iff/chunks/TTAB.h"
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
    using Interaction = FSO::Files::Formats::IFF::Chunks::TTABInteraction;
    using Rows = std::unordered_map<uint32_t, Interaction*>;
    struct Compiled {
        struct Code {
            Tree* tree = nullptr;
            VMRoutine* routine = nullptr;
            uint32_t version = 0;
        };
        struct Row {
            const Rows* table = nullptr;
            const Interaction* row = nullptr;
            uint32_t id = 0;
        };
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        // Only these four global calls have verified bytecode shapes. A new
        // choice owns a fresh table, including when invoked recursively.
        std::array<Code, 4> shapes{};
#endif
        std::array<Code, 512> code{};
        std::array<Row, 256> rows{};
    };
    std::unique_ptr<Compiled> compiled;
    VM& machine;
    ChoiceLookup* previous;

public:
    // Scratch for writing retained words only. Never placed on the VM stack.
    VMStackFrame retained;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    std::array<VMStackFrame, 3> social;
#endif
    ChoiceLookup(VM& owner, bool enabled, bool prepare = false)
        : entries(enabled ? new (std::nothrow) Table{} : nullptr),
          compiled(prepare && entries ? new (std::nothrow) Compiled{} : nullptr),
          machine(owner), previous(owner.ActiveChoiceLookup) {
        machine.ActiveChoiceLookup = entries ? this : nullptr;
    }
    ~ChoiceLookup() { machine.ActiveChoiceLookup = previous; }
    ChoiceLookup(const ChoiceLookup&) = delete;
    ChoiceLookup& operator=(const ChoiceLookup&) = delete;

    // Only borrow definitions during this synchronous decision. A nested
    // choice owns its own table. BHAVChanged invalidates the assembled code.
    VMRoutine* Assemble(Tree* tree) {
        if (!compiled) return machine.Assemble(tree);
        auto& slot = compiled->code[tree->ChunkID % compiled->code.size()];
        if (slot.tree == tree && slot.routine && slot.version == tree->RuntimeVer)
            return slot.routine;
        auto* routine = machine.Assemble(tree);
        slot = {tree, routine, tree->RuntimeVer};
        return routine;
    }

#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    enum class Shape : unsigned { Residence, Age, Zone, People };
    template<class Verify>
    bool Matches(Shape shape, VMRoutine* routine, Verify verify) {
        if (!compiled || !routine->Chunk) return verify();
        auto& slot = compiled->shapes[static_cast<unsigned>(shape)];
        auto* tree = routine->Chunk;
        if (slot.routine == routine && slot.tree == tree && slot.version == tree->RuntimeVer)
            return true;
        if (!verify()) return false;
        slot = {tree, routine, tree->RuntimeVer};
        return true;
    }
#endif

    static const Interaction* LookupRow(const Rows& rows, uint32_t id, ChoiceLookup* lookup) {
        auto* slot = lookup && lookup->compiled
            ? &lookup->compiled->rows[id % lookup->compiled->rows.size()] : nullptr;
        if (slot && slot->table == &rows && slot->id == id && slot->row) return slot->row;
        const auto it = rows.find(id);
        if (it == rows.end()) return nullptr;
        if (slot) *slot = {&rows, it->second, id};
        return it->second;
    }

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
