// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "common/TS1/TS1AvatarMaterial.h"
#include "core/math.h"
#include <array>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace FSO { namespace Common { namespace TS1 {

using AvatarRGB=std::array<float,3>;
// The snapshot owns no content or simulation state. Producer converts the
// source directional/parallel-point lights into the chosen normal frame once
// per actor; the rasterizer never searches world entities or lights per pixel.
struct AvatarNormalLight {
    st::Vector3 ToLight;
    AvatarRGB Diffuse{{0,0,0}};
};
struct AvatarLightingSnapshot {
    bool Enabled=false;
    AvatarRGB Ambient{{0,0,0}};
    std::array<AvatarNormalLight,16> Lights;
    size_t Count=0;
};

// Fixed-function diffuse and ambient material arithmetic before the texture
// stage. Source SPECULARENABLE is0 for ordinary actor draws; emissive remains
// part of diffuse RGB and therefore still contributes for the opaque flags.
// These floats model API arithmetic; they do not promise a particular legacy
// driver's final byte rounding. Vertex factors are interpolated by Gouraud.
inline AvatarRGB AvatarVertexFactors(const st::Vector3& normal,
    const AvatarPartMaterial& material,const AvatarLightingSnapshot& rig) {
    if(material.Mode==0) return {{1,1,1}};
    // Installed DVD D3D3 backend creates NORMALIZENORMALS=TRUE, and its
    // Device3 setter leaves that fixed default in place. Normalize again at
    // the lighting stage after the caller's bone/world normal transform.
    const float squared=normal.X*normal.X+normal.Y*normal.Y+normal.Z*normal.Z;
    const auto n=squared>0?normal*(1.f/std::sqrt(squared)):st::Vector3();
    AvatarRGB diffuse{{0,0,0}};
    for(size_t i=0;i<std::min(rig.Count,rig.Lights.size());++i) {
        const auto& light=rig.Lights[i];
        const float dot=std::clamp(n.X*light.ToLight.X+
            n.Y*light.ToLight.Y+n.Z*light.ToLight.Z,0.f,1.f);
        for(size_t c=0;c<3;++c) diffuse[c]+=dot*light.Diffuse[c];
    }
    AvatarRGB result;
    for(size_t c=0;c<3;++c) result[c]=std::clamp(material.Emissive[c]+
        material.Ambient[c]*rig.Ambient[c]+material.Diffuse[c]*diffuse[c],0.f,1.f);
    return result;
}

//00592a16/005929ce and004734bd/00473496. This belongs to the
// renderer's actor instance and wall-clock domain; never serialize it or drive
// it with simulation ticks. The original unsigned deadline comparison (including
// its wrap behavior) is kept, independently of the host's monotonic epoch.
struct AvatarLightTransition {
    float Target=-1.f,Slope=0.f;
    uint32_t Deadline=0;
    float Value(uint32_t now) const {
        if(now>=Deadline)return Target;
        return std::clamp(float(double(Target)-double(Deadline-now)*double(Slope)),0.f,1.f);
    }
    void Apply(float requested,uint32_t now,bool immediate=false) {
        if(Target<0)immediate=true;
        if(!(std::fabs(double(Target)-double(requested))>.001))return;
        const float previous=immediate?requested:Value(now);
        const int32_t duration=immediate?-1:250;
        Slope=float((double(requested)-double(previous))/double(duration));
        Target=requested;Deadline=now+uint32_t(duration);
    }
};

//004b4bc7: ordered comparisons intentionally leave distance400 included.
inline float AvatarRoomLampIntensity(float squaredDistance) {
    if(squaredDistance>400.f) return 0.f;
    return squaredDistance>=225.f?1.f/((squaredDistance-225.f)*.5f+1.f):1.f;
}

}}}
