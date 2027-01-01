// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "files/formats/iff/chunks/BHAV.h"
#include <array>
#include <cstdint>

namespace FSO::SimAntics::Engine {
// Private portable AI experiment. Scope this table to one synchronous choice
// and one semiglobal resource. A result describes code, never a Sim's state.
// Temporary registers and residual call words can still affect later checks.
class TS1SocialPreview {
    using Instruction = Files::Formats::IFF::Chunks::BHAVInstruction;
    struct Slot { uint16_t number; bool admitted; };
    std::array<Slot, 512> slots;
    const void* source = nullptr;

    static bool LocalEffect(const Instruction& op) {
        const auto& p = op.Operand;
        switch (op.Opcode) {
        case 1: return p[0] == 28; // zoning query into temp 0
        case 2: {
            const auto test = p[5], dest = p[6];
            if (test <= 2 || test == 8 || (test >= 14 && test <= 16)) return true;
            if (test > 17 && test != 20) return false;
            // Temps, parameters, stack object ID, indirect temp, local.
            return dest == 8 || dest == 9 || dest == 10 || dest == 11 || dest == 25;
        }
        case 24: // old relationship read to parameter, fail if missing
            return p[0] == 0 && p[2] < 4 && p[3] <= 1 && p[4] == 1;
        case 26: // read to local, no creation or resizing of relationships
            return p[1] <= 1 && p[2] == 1 && p[4] == 25 && p[5] == 0 && p[7] == 0;
        case 31: return p[4] == 129 && p[5] == 10 && p[7] == 0; // next person
        case 32: return p[6] == 10; // test type of stack object
        case 51: return p[0] == 3; // inventory lookup only
        default: return false; // includes RNG and indirect calls
        }
    }

    template<class Resolve>
    bool Inspect(uint16_t number, Resolve& resolve, unsigned depth) {
        if (depth > 12 || (number >= 4096 && number < 8192)) return false;
        auto& slot = slots[number % slots.size()];
        if (slot.number == number) return slot.admitted;
        slot = {number, false}; // recursive edge
        auto* tree = resolve(number);
        if (!tree || tree->Instructions.empty()) return false;
        for (const auto& op : tree->Instructions) {
            if (op.Breakpoint) return false;
            if (op.Opcode < 256) {
                if (!LocalEffect(op)) return false;
            } else if (!Inspect(op.Opcode, resolve, depth + 1)) return false;
        }
        slot = {number, true};
        return true;
    }

public:
    template<class Resolve>
    bool Allows(const void* resource, uint16_t number, Resolve resolve) {
        if (!resource || number < 8192) return false;
        if (!source) {
            source = resource;
            slots.fill({0, false});
        }
        return source == resource && Inspect(number, resolve, 0);
    }
};
}
