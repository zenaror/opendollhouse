// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "common/TS1/TS1AvatarLighting.h"
#include <cstdint>
#include <cstring>
#include <vector>

namespace FSO { namespace Common { namespace TS1 {

struct AvatarAuthoredLight {
    st::Vector3 Position,Direction;
    int Type=-1; // source .lgt types:0point,1spot,2directional,3ambient
    AvatarRGB Color{{0,0,0}};
    float Intensity=0;
    std::array<uint32_t,7> Parameters{}; // retained source2c..44, no guessed names
};

//005c4f80/005c7640: little-endian container and independently versioned
// records. Resource bytes remain installation-owned; no commercial constants
// or resource/object identifiers are embedded in the renderer.
inline bool ReadAvatarLightResource(const std::vector<uint8_t>& bytes,
                                   std::vector<AvatarAuthoredLight>& output) {
    size_t cursor=0;
    const auto word=[&](uint32_t& result)->bool {
        if(cursor>bytes.size() || bytes.size()-cursor<4)return false;
        result=uint32_t(bytes[cursor])|uint32_t(bytes[cursor+1])<<8|
            uint32_t(bytes[cursor+2])<<16|uint32_t(bytes[cursor+3])<<24;
        cursor+=4;return true;
    };
    uint32_t magic,count;
    if(!word(magic)||magic!=0xb0b0b0b0u||!word(count)||count>5)return false;
    std::vector<AvatarAuthoredLight> result;
    result.reserve(count);
    for(uint32_t i=0;i<count;++i) {
        uint32_t version;
        if(!word(version)||(version!=0xb0b0b0b0u&&version!=0xb0b0b0b1u))return false;
        const size_t words=version==0xb0b0b0b1u?18:14;
        uint32_t raw[18]{};
        for(size_t j=0;j<words;++j)if(!word(raw[j]))return false;
        const auto scalar=[&](size_t j) {float f;std::memcpy(&f,&raw[j],4);return f;};
        AvatarAuthoredLight light;
        light.Position=st::Vector3(scalar(0),scalar(1),scalar(2));
        light.Direction=st::Vector3(scalar(3),scalar(4),scalar(5));
        light.Type=int32_t(raw[6]);
        light.Color={{scalar(7),scalar(8),scalar(9)}};
        light.Intensity=scalar(10);
        for(size_t j=0;j<7;++j)light.Parameters[j]=raw[11+j];
        if(light.Type<0||light.Type>3)return false;
        for (size_t j=0; j<11; ++j) {
            if (j!=6 && !std::isfinite(scalar(j))) return false;
        }
        result.push_back(light);
    }
    // Read contract permits a trailing stream payload, matching the source.
    output.swap(result);return true;
}

}}}
