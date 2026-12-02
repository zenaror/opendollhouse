/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "files/formats/iff/AbstractIffChunk.h"
#include <stdexcept>

namespace FSO { namespace Files { namespace Formats { namespace IFF { namespace Chunks {

// Legacy object catalogue text. The description precedes the optional name.
class CATS : public IffChunk {
public:
    IFF_CHUNK_TYPE("CATS")
    std::string Description, Name;

    void Read(IffFile*, st::Reader& stream) override {
        Description.clear();
        Name.clear();
        try {
            Description = stream.ReadNullTerminatedString();
            if (stream.has_more()) Name = stream.ReadNullTerminatedString();
        } catch (const std::runtime_error&) {
            // An unterminated optional field never reads beyond the chunk.
        }
    }
};

}}}}}
