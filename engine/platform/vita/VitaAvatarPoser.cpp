/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaAvatarPoser.h"
#include "vitaboy/AvatarRenderer.h"
#include "vitaboy/AvatarPoseNormals.h"
#include <algorithm>
#include <cmath>

namespace odh::vita {
namespace {
using namespace FSO::Vitaboy;
using FSO::LotView::PortablePoseOutput;
using FSO::Common::TS1::AvatarRGB;

struct PoseScratch {
    std::vector<Matrix> ScreenBones, WorldBones;
    std::vector<Vector3> Vertices, Normals;
    std::vector<AvatarRGB> Lights;
};

uint32_t TintChannel(unsigned value) {
    return (value + (value >> 7)) * 255 / 256;
}

uint32_t LightChannel(float value) {
    return uint32_t(std::clamp(value,0.f,1.f)*255);
}

// Match the original pixel-centre coverage and winding when preparing the
// triangle; the Vita GPU performs interpolation and depth testing itself.
bool VisibleTriangle(const Vector3& a,const Vector3& b,const Vector3& c,int width,int height) {
    if ((b.X-a.X)*(c.Y-a.Y)-(b.Y-a.Y)*(c.X-a.X)<=0) return false;
    const auto floorPixel=[](float value) { return int32_t(value+32768.f)-32768; };
    const auto minX=std::min({a.X,b.X,c.X}), maxX=std::max({a.X,b.X,c.X});
    const auto minY=std::min({a.Y,b.Y,c.Y}), maxY=std::max({a.Y,b.Y,c.Y});
    return std::max(0,-floorPixel(.5f-minX))<=std::min(width-1,floorPixel(maxX-.5f)) &&
        std::max(0,-floorPixel(.5f-minY))<=std::min(height-1,floorPixel(maxY-.5f));
}

}

void BuildAvatarPose(const FSO::LotView::PortablePoseInput& input, PortablePoseOutput& output) {
    output.Triangles.clear();
    if (input.Bones.empty() || input.Width<=0 || input.Height<=0) return;
    // Storage stays with each native worker, independent of the game's
    // content cache and the scratch owned by the PC software renderer.
    thread_local PoseScratch scratch;
    const Matrix world=Matrix::CreateRotationY(float(M_PI-input.Direction)) *
        Matrix::CreateTranslation(WorldCamera::GetWorldFromTile(input.Position));
    const Matrix projection=world*input.Projection;
    scratch.ScreenBones.resize(input.Bones.size());
    for (size_t i=0;i<input.Bones.size();++i) scratch.ScreenBones[i]=input.Bones[i]*projection;
    const auto bone=[&](float index) {
        const auto n=int32_t(index);
        return n>=0 && size_t(n)<input.Bones.size()?size_t(n):size_t(0);
    };
    const bool haveRig=input.OriginalMaterials && input.Lighting && input.Lighting->Enabled;
    if (haveRig) {
        scratch.WorldBones.resize(input.Bones.size());
        for (size_t i=0;i<input.Bones.size();++i) scratch.WorldBones[i]=input.Bones[i]*world;
    }
    for (const auto& binding:input.Bindings) {
        if (!binding.Geometry || !binding.Image || binding.Geometry->VertexBuffer.empty()) continue;
        const auto& mesh=*binding.Geometry;
        const auto& vertices=mesh.VertexBuffer;
        scratch.Vertices.resize(vertices.size());
        float left=1e30f,top=1e30f,right=-1e30f,bottom=-1e30f;
        for (size_t i=0;i<vertices.size();++i) {
            const auto& v=vertices[i];
            auto p=Transform(v.Position,scratch.ScreenBones[bone(v.Parameters.X)]);
            const float blend=v.Parameters.Z;
            if (blend!=0)
                p=p*(1.f-blend)+Transform(v.BvPosition,scratch.ScreenBones[bone(v.Parameters.Y)])*blend;
            scratch.Vertices[i]={p.X,p.Y,p.Z*input.DepthScale+input.DepthOffset};
            left=std::min(left,p.X);top=std::min(top,p.Y);
            right=std::max(right,p.X);bottom=std::max(bottom,p.Y);
        }
        if (right<0 || bottom<0 || left>=input.Width || top>=input.Height) continue;
        const bool textureOnly=input.OriginalMaterials && binding.Material.Mode==0 && !binding.Material.SpecialBlend;
        const bool lit=haveRig && binding.Material.Mode>0;
        if (lit) {
            PoseAvatarNormals(mesh,scratch.WorldBones,scratch.Normals);
            scratch.Lights.resize(vertices.size());
            for (size_t i=0;i<vertices.size();++i)
                scratch.Lights[i]=FSO::Common::TS1::AvatarVertexFactors(scratch.Normals[i],binding.Material,*input.Lighting);
        }
        const auto& indices=mesh.IndexBuffer;
        const uint32_t alpha=TintChannel(input.Tint.A)<<24;
        const uint32_t flat=textureOnly?0xffffffu:
            TintChannel(input.Tint.R)|(TintChannel(input.Tint.G)<<8)|(TintChannel(input.Tint.B)<<16);
        for (size_t i=0;i+2<indices.size();i+=3) {
            const int index[3]={indices[i],indices[i+1],indices[i+2]};
            if (std::any_of(std::begin(index),std::end(index),[&](int n){return n<0 || size_t(n)>=vertices.size();})) continue;
            if (!VisibleTriangle(scratch.Vertices[index[0]],scratch.Vertices[index[1]],scratch.Vertices[index[2]],input.Width,input.Height)) continue;
            FSO::LotView::PortableSceneTriangle triangle;
            triangle.Object=input.Object;
            for (int point=0;point<3;++point) {
                const auto n=index[point];
                const auto& v=scratch.Vertices[n];
                const auto uv=vertices[n].TextureCoordinate;
                triangle.X[point]=v.X;triangle.Y[point]=v.Y;triangle.Z[point]=v.Z;
                triangle.U[point]=uv.X;triangle.V[point]=uv.Y;
                uint32_t color=flat;
                if (lit) {
                    const auto& light=scratch.Lights[n];
                    color=LightChannel(light[0])|(LightChannel(light[1])<<8)|(LightChannel(light[2])<<16);
                }
                triangle.Tint[point]=alpha|color;
            }
            output.Triangles.push_back({binding.Image,triangle});
        }
    }
}

}
