/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. See https://mozilla.org/MPL/2.0/. */
#pragma once
#include "common/TS1DefinitionEpoch.h"
#include "common/TS1TickPolicy.h"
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

#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    // A second level for cold misses in each choice. Unlike the scratch
    // tables, it spans choices on one owner thread. Never retain frames,
    // Sim data, missing entries, sprite fallbacks or admission results.
    struct Binding {
        FSO::Files::Formats::IFF::IffFile* file = nullptr;
        Tree* tree = nullptr;
        VMRoutine* routine = nullptr;
        uint32_t version = 0;
        uint16_t number = 0;
    };
    struct Index {
        struct Set {
            std::array<Binding, 4> slots{};
            unsigned next = 0;
        };
        std::array<Set, 256> sets{};
        uint32_t revision = 0;

        void Validate() {
            const auto now = FSO::Common::TS1DefinitionEpoch::revision.load(std::memory_order_acquire);
            if (revision == now) return;
            for (auto& set : sets) set = Set{};
            revision = now;
        }

        static Index* ForOwner() {
            static thread_local std::unique_ptr<Index> owner;
            if (!owner) owner.reset(new (std::nothrow) Index{});
            return owner.get();
        }
    };
    Index* index = nullptr;
    Binding* pending = nullptr;

    Tree* Fetch(Resource* source, uint16_t id) {
        auto* file = source->MainIff();
        if (!file) return source->Get<Tree>(id);
        index->Validate();
        const auto key = reinterpret_cast<uintptr_t>(file);
        auto& set = index->sets[(id ^ (key >> 4) ^ (key >> 15)) & 255];
        for (auto& slot : set.slots) {
            if (slot.file == file && slot.number == id && slot.tree->ChunkProcessed &&
                slot.tree->ChunkID == id && slot.tree->ChunkParent == file) {
                pending = &slot;
                return slot.tree;
            }
        }
        auto* tree = source->Get<Tree>(id);
        if (tree && tree->ChunkParent == file && tree->ChunkProcessed) {
            index->Validate();
            auto& slot = set.slots[set.next++ % set.slots.size()];
            slot = {file, tree, nullptr, tree->RuntimeVer, id};
            pending = &slot;
        }
        return tree;
    }
#endif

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
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        if (compiled && !previous && FSO::Common::TS1TickPolicy::ChoiceIndex)
            index = Index::ForOwner();
#endif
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
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        auto* binding = pending;
        pending = nullptr;
        if (binding && binding->tree == tree && binding->routine &&
            binding->version == tree->RuntimeVer) {
            slot = {tree, binding->routine, binding->version};
            return binding->routine;
        }
#endif
        auto* routine = machine.Assemble(tree);
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        if (binding && binding->tree == tree) {
            binding->routine = routine;
            binding->version = tree->RuntimeVer;
        }
#endif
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
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        pending = nullptr;
#endif
        auto& entry = (*entries)[id % entries->size()];
        if (entry.source == source && entry.tree && entry.tree->ChunkID == id) return entry.tree;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
        auto* tree = index ? Fetch(source, id) : source->Get<Tree>(id);
#else
        auto* tree = source->Get<Tree>(id);
#endif
        entry = {source, tree};
        return tree;
    }
};
}
