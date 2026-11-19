// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "common/TS1/TS1AvatarLightResource.h"
#include <array>
#include <cstdint>
#include <vector>

namespace FSO::SimAntics::Model { class VMArchitectureTerrain; }

namespace FSO { namespace Common { namespace TS1 {

// Retain fixed coordinates so height follows edits to the authored terrain.
struct AvatarLampAnchor {
    int32_t FixedX=0,FixedY=0;
};
struct AvatarRoomLightSources {
    std::vector<AvatarLampAnchor> Lamps; // original ordered first6, duplicates kept
};
struct AvatarSourceFrame {
    // Caller must bind these to the original camera producer. A captured lot
    // or guessed native camera equivalence cannot enable this gate.
    bool Bound=false;
    int Quarter=0;
    std::array<float,16> View{};
    std::array<float,9> NativeNormalToView{};
    st::Vector3 ActorPosition;
    uint32_t AmbientRGBA=0;
};
struct AvatarWorldLightSources {
    bool ResourceAttempted=false,ResourceReady=false;
    bool Active=false;
    const SimAntics::Model::VMArchitectureTerrain* Terrain=nullptr;
    uint64_t Generation=0;
    std::vector<AvatarAuthoredLight> SharedLights;
    std::vector<AvatarRoomLightSources> Rooms;
    std::vector<float> Factors; // same even-byte/odd-direct keys as VisualLight
};

//00478f70. quad entries retain original packed byte order; arguments are
// SOURCE fixed-position fractional axes, not an assumed native-axis adapter.
inline float AvatarOriginalTerrainHeight(const std::array<int,4>& quad,int x,int y) {
    const double northwest=quad[1];
    if(x<0||y<0||x>16||y>16)return float(northwest);
    if(x==y)return float(northwest+double(quad[3]-quad[1])*double(y)*.0625);
    if(y<=x) {
        const double first=double(quad[0]-quad[1])*double(x)*.0625;
        return float(northwest+first+
            ((double(quad[3]-quad[1])*double(x)*.0625-first)*double(y))/double(x));
    }
    const double first=double(quad[2]-quad[1])*double(y)*.0625;
    return float(northwest+first+
        ((double(quad[3]-quad[1])*double(y)*.0625-first)*double(x))/double(y));
}
inline st::Vector3 AvatarOriginalGroundPosition(int sourceFixedX,int sourceFixedY,
                                               const std::array<int,4>& quad) {
    const float height=AvatarOriginalTerrainHeight(quad,sourceFixedX&15,sourceFixedY&15);
    const float scale=float(1.0/(std::sqrt(6.0)+std::sqrt(6.0)));
    return st::Vector3(float(sourceFixedX)*.1875f,
        float(double(height)*double(scale)*3.0),float(sourceFixedY)*.1875f);
}
inline st::Vector3 AvatarOriginalLampPosition(int sourceFixedX,int sourceFixedY,
                                             const std::array<int,4>& quad) {
    auto position = AvatarOriginalGroundPosition(sourceFixedX, sourceFixedY, quad);
    position.Y += 5.f;
    return position;
}

inline st::Vector3 AvatarOriginalStoryOffset(int story, int quarter) {
    // cXPerson graphics adds the renderer's story vector rotated with the view.
    constexpr float x[] = {.5f, -.5f, -.5f, .5f};
    constexpr float z[] = {.5f, .5f, -.5f, -.5f};
    const float aboveGround = float(story - 1);
    return st::Vector3(x[quarter & 3], 9.300511360168457f, z[quarter & 3]) * aboveGround;
}
inline uint32_t AvatarOriginalAmbientRGBA(float intensity,float minimum,float maximum) {
    //4b4ea4..ec5; pack is independent of shared-light intensity.
    const auto byte=uint32_t(int32_t(((double(maximum)-double(minimum))*double(intensity)+minimum)*255.0+.5));
    return byte|(byte<<8)|(byte<<16)|(byte<<24);
}

inline st::Vector3 AvatarNormalize(const st::Vector3& p) {
    const double length = std::sqrt(double(p.X)*p.X + double(p.Y)*p.Y + double(p.Z)*p.Z);
    return length > 0 && std::isfinite(length)
        ? st::Vector3(float(p.X/length), float(p.Y/length), float(p.Z/length))
        : st::Vector3();
}
inline st::Vector3 AvatarSourceViewPosition(const st::Vector3& p,const std::array<float,16>& m) {
    return st::Vector3(p.X*m[0]+p.Y*m[4]+p.Z*m[8]+m[12],
        p.X*m[1]+p.Y*m[5]+p.Z*m[9]+m[13],
        p.X*m[2]+p.Y*m[6]+p.Z*m[10]+m[14]);
}
inline st::Vector3 AvatarViewDirectionToNative(const st::Vector3& v,const std::array<float,9>& m) {
    // Inverse of the caller's proved orthonormal normal-frame mapping.
    return st::Vector3(v.X*m[0]+v.Y*m[1]+v.Z*m[2],
        v.X*m[3]+v.Y*m[4]+v.Z*m[5],v.X*m[6]+v.Y*m[7]+v.Z*m[8]);
}
inline st::Vector3 AvatarSourceViewDirection(const st::Vector3& p,const std::array<float,16>& m) {
    return st::Vector3(p.X*m[0]+p.Y*m[4]+p.Z*m[8],
        p.X*m[1]+p.Y*m[5]+p.Z*m[9],p.X*m[2]+p.Y*m[6]+p.Z*m[10]);
}

// Exact actor-rig arithmetic once source frame and original lamp positions
// are bound. The DVD's stdlight resource uses directional records. Other
// authored light kinds fail the gate until their full API contract is bound.
inline bool BuildAvatarLightingSnapshot(const std::vector<AvatarAuthoredLight>& shared,
    const st::Vector3* lampPositions, size_t lampCount, const AvatarSourceFrame& frame,
    float intensity,AvatarLightingSnapshot& result) {
    if(!frame.Bound)return false;
    AvatarLightingSnapshot output;
    output.Ambient={{float((frame.AmbientRGBA>>16)&255)/255.f,
        float((frame.AmbientRGBA>>8)&255)/255.f,float(frame.AmbientRGBA&255)/255.f}};
    const auto append=[&](const st::Vector3& toLight,AvatarRGB color)->bool {
        if(output.Count==output.Lights.size())return false;
        output.Lights[output.Count++]={AvatarViewDirectionToNative(toLight,frame.NativeNormalToView),color};
        return true;
    };
    for(const auto& light:shared) {
        if(light.Type==3)continue; // actor ambient replaces context ambient
        if(light.Type!=2)return false;
        //49b778..7c7/005c38c0: source packet130 has pure quarter Y rotation.
        const float angle=float((-frame.Quarter)&3)*3.1415927f*.5f;
        const float c=std::cos(angle),s=std::sin(angle);
        const st::Vector3 direction(light.Direction.X*c+light.Direction.Z*s,light.Direction.Y,
            -light.Direction.X*s+light.Direction.Z*c);
        const auto toLight=AvatarNormalize(AvatarSourceViewDirection(direction,frame.View))*(-1.f);
        auto color=light.Color;for(auto& v:color)v*=intensity;
        if(!append(toLight,color))return false;
    }
    for (size_t i=0; i<lampCount; ++i) {
        const auto& position = lampPositions[i];
        const auto delta=frame.ActorPosition-position;
        const float level=AvatarRoomLampIntensity(delta.X*delta.X+delta.Y*delta.Y+delta.Z*delta.Z);
        if(!(level>0))continue;
        // Legacy D3D type4 uses normalized VIEW-transformed POSITION,
        // independently of each vertex and without API distance attenuation.
        const auto toLight=AvatarNormalize(AvatarSourceViewPosition(position,frame.View));
        if(!append(toLight,{{level,level*(251.f/255.f),level*(209.f/255.f)}}))return false;
    }
    output.Enabled=true;result=output;return true;
}

}}}
