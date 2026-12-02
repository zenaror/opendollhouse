// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <vector>
#include "files/formats/iff/AbstractIffChunk.h"

namespace FSO::Files::Formats::IFF::Chunks {

// Registration order of the live person registry, bound to the ObjM graph.
class ODPO : public IffChunk {
public:
    IFF_CHUNK_TYPE("ODPO")
    uint32_t ObjmSignature = 0;
    bool Recognized = false;
    bool Valid = false;
    std::vector<int16_t> Persons;

    void Read(IffFile*, st::Reader& input) override {
        input.ByteOrder(st::Endian::Little);
        Recognized = Valid = false;
        Persons.clear();
        if (input.size() < 8 || input.u32() != 1) return;
        ObjmSignature = input.u32();
        Recognized = true;
        if (input.size() > 8 + 2 * 32767 || (input.size() - 8) % 2 != 0) return;
        Persons.resize((input.size() - 8) / 2);
        for (auto& id : Persons) id = input.s16();
        Valid = true;
    }

    bool Write(IffFile*, st::Writer& output) override {
        if (!Valid) return false;
        output.ByteOrder(st::Endian::Little);
        output.WriteUInt32(1);
        output.WriteUInt32(ObjmSignature);
        for (const auto id : Persons) output.WriteInt16(id);
        return true;
    }
};

} // namespace FSO::Files::Formats::IFF::Chunks
