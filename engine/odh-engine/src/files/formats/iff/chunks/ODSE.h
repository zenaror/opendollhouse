// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "files/formats/iff/AbstractIffChunk.h"

namespace FSO::Files::Formats::IFF::Chunks {

// Optional high-water mark of the TS1 object's indexed dispatch table.
class ODSE : public IffChunk {
public:
    IFF_CHUNK_TYPE("ODSE")
    uint32_t ObjmSignature = 0;
    int16_t Extent = 0;
    bool Recognized = false;

    void Read(IffFile*, st::Reader& input) override {
        input.ByteOrder(st::Endian::Little);
        if (input.size() != 10 || input.u32() != 1) return;
        ObjmSignature = input.u32();
        Extent = input.s16();
        Recognized = true;
    }

    bool Write(IffFile*, st::Writer& output) override {
        if (!Recognized) return false;
        output.ByteOrder(st::Endian::Little);
        output.WriteUInt32(1);
        output.WriteUInt32(ObjmSignature);
        output.WriteInt16(Extent);
        return true;
    }
};

} // namespace FSO::Files::Formats::IFF::Chunks
