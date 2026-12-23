/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaAvatarPoser.h"
#include "vitaboy/AvatarRenderer.h"
#include "vitaboy/AvatarPoseNormals.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <vector>

namespace odh::vita {
namespace {
using namespace FSO::Vitaboy;
using FSO::LotView::PortablePoseOutput;
using FSO::Common::TS1::AvatarRGB;

struct PreparedPoseGeometry {
    struct BoneIndices { uint8_t Primary, Secondary; };
    std::weak_ptr<const Mesh> Owner;
    const Mesh* Geometry=nullptr;
    size_t Bones=0;
    uint64_t LastUsed=0;
    std::vector<BoneIndices> Indices;
    std::vector<MeshBoneBounds> Bounds;

    size_t Bytes() const {
        return Indices.capacity()*sizeof(BoneIndices)+Bounds.capacity()*sizeof(MeshBoneBounds);
    }
};

class PoseGeometryCache {
public:
    const PreparedPoseGeometry* Find(const FSO::LotView::PortablePoseInput::Binding& binding,size_t boneCount) {
        constexpr size_t maxBytes=128*1024;
        constexpr size_t maxEntries=32;
        const auto& owner=binding.GeometryOwner;
        if (!owner || owner.get()!=binding.Geometry || !owner->Prepared() ||
            !boneCount || boneCount>64) return nullptr;
        ++Use;
        for (auto& entry:Entries) {
            if (entry.Geometry==owner.get() && entry.Bones==boneCount && entry.Owner.lock()==owner) {
                entry.LastUsed=Use;
                return entry.Indices.empty()?nullptr:&entry;
            }
        }
        // The mesh snapshot's shared ownership is immutable. Keep only weak
        // references here, so an expired/reused address cannot inherit data.
        if (owner->VertexBuffer.size()>maxBytes/sizeof(PreparedPoseGeometry::BoneIndices)) return nullptr;
        PreparedPoseGeometry prepared;
        prepared.Owner=owner;
        prepared.Geometry=owner.get();
        prepared.Bones=boneCount;
        prepared.LastUsed=Use;
        std::array<MeshBoneBounds,64> bounds{};
        std::array<bool,64> assigned{};
        const auto index=[boneCount](float value) {
            return value>-1.f && value<float(boneCount)?static_cast<uint8_t>(value):uint8_t(0);
        };
        const auto include=[&](uint8_t bone,const Vector3& p) {
            auto& b=bounds[bone];
            if (!assigned[bone]) {
                b={bone,p,p};assigned[bone]=true;
            } else {
                b.Minimum={std::min(b.Minimum.X,p.X),std::min(b.Minimum.Y,p.Y),std::min(b.Minimum.Z,p.Z)};
                b.Maximum={std::max(b.Maximum.X,p.X),std::max(b.Maximum.Y,p.Y),std::max(b.Maximum.Z,p.Z)};
            }
        };
        const auto finite=[](const Vector3& p) {
            return std::isfinite(p.X) && std::isfinite(p.Y) && std::isfinite(p.Z);
        };
        try {
            prepared.Indices.reserve(owner->VertexBuffer.size());
            for (const auto& vertex:owner->VertexBuffer) {
                const auto weight=vertex.Parameters.Z;
                if (!(weight>=0.f && weight<=1.f) || !std::isfinite(vertex.Parameters.X) ||
                    !finite(vertex.Position) || (weight!=0 &&
                        (!std::isfinite(vertex.Parameters.Y) || !finite(vertex.BvPosition)))) {
                    // Unusual/malformed geometry keeps the original path.
                    std::vector<PreparedPoseGeometry::BoneIndices>().swap(prepared.Indices);
                    break;
                }
                const auto primary=index(vertex.Parameters.X);
                const auto secondary=weight!=0?index(vertex.Parameters.Y):uint8_t(0);
                prepared.Indices.push_back({primary,secondary});
                include(primary,vertex.Position);
                if (weight!=0) include(secondary,vertex.BvPosition);
            }
            if (!prepared.Indices.empty())
                for (size_t i=0;i<boneCount;++i)
                    if (assigned[i]) prepared.Bounds.push_back(bounds[i]);
            const size_t bytes=prepared.Bytes();
            if (bytes>maxBytes) return nullptr;
            while (!Entries.empty() && (Entries.size()>=maxEntries || Bytes+bytes>maxBytes)) {
                const auto victim=std::min_element(Entries.begin(),Entries.end(),[](const auto& a,const auto& b) {
                    return a.LastUsed<b.LastUsed;
                });
                Bytes-=victim->Bytes();
                Entries.erase(victim);
            }
            Entries.push_back(std::move(prepared));
            Bytes+=bytes;
            return Entries.back().Indices.empty()?nullptr:&Entries.back();
        } catch (const std::bad_alloc&) {
            return nullptr;
        }
    }
private:
    std::vector<PreparedPoseGeometry> Entries;
    size_t Bytes=0;
    uint64_t Use=0;
};

bool OutsidePreparedGeometry(const PreparedPoseGeometry& geometry,const std::vector<Matrix>& bones,int width,int height) {
    if (geometry.Bounds.empty()) return false;
    double left=1e30,top=1e30,right=-1e30,bottom=-1e30;
    for (const auto& bound:geometry.Bounds) {
        const auto& m=bones[static_cast<size_t>(bound.BoneIndex)];
        const auto project=[&](float x,float y,float z,float translation,double& lo,double& hi) {
            const double a=double(x)*bound.Minimum.X,A=double(x)*bound.Maximum.X;
            const double b=double(y)*bound.Minimum.Y,B=double(y)*bound.Maximum.Y;
            const double c=double(z)*bound.Minimum.Z,C=double(z)*bound.Maximum.Z;
            // Conservative margin covers the float transform and blending,
            // even where the projected box touches the viewport.
            const double magnitude=std::max(std::abs(a),std::abs(A))+
                std::max(std::abs(b),std::abs(B))+std::max(std::abs(c),std::abs(C))+std::abs(translation);
            if (!std::isfinite(magnitude) || magnitude>1e20) return false;
            const double margin=1.+magnitude*.00001;
            lo=std::min(lo,std::min(a,A)+std::min(b,B)+std::min(c,C)+translation-margin);
            hi=std::max(hi,std::max(a,A)+std::max(b,B)+std::max(c,C)+translation+margin);
            return true;
        };
        if (!project(m.M11,m.M21,m.M31,m.M41,left,right) ||
            !project(m.M12,m.M22,m.M32,m.M42,top,bottom)) return false;
    }
    return right<0 || bottom<0 || left>=width || top>=height;
}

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

template<bool PreparedGeometry>
void BuildAvatarPoseImpl(const FSO::LotView::PortablePoseInput& input, PortablePoseOutput& output) {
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
        const PreparedPoseGeometry* prepared=nullptr;
        if constexpr (PreparedGeometry) {
            thread_local PoseGeometryCache geometryCache;
            prepared=geometryCache.Find(binding,input.Bones.size());
            if (prepared && OutsidePreparedGeometry(*prepared,scratch.ScreenBones,input.Width,input.Height))
                continue;
        }
        scratch.Vertices.resize(vertices.size());
        float left=1e30f,top=1e30f,right=-1e30f,bottom=-1e30f;
        for (size_t i=0;i<vertices.size();++i) {
            const auto& v=vertices[i];
            const auto primary=prepared?size_t(prepared->Indices[i].Primary):bone(v.Parameters.X);
            auto p=Transform(v.Position,scratch.ScreenBones[primary]);
            const float blend=v.Parameters.Z;
            if (blend!=0) {
                const auto secondary=prepared?size_t(prepared->Indices[i].Secondary):bone(v.Parameters.Y);
                p=p*(1.f-blend)+Transform(v.BvPosition,scratch.ScreenBones[secondary])*blend;
            }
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

void BuildAvatarPose(const FSO::LotView::PortablePoseInput& input,PortablePoseOutput& output) {
    BuildAvatarPoseImpl<false>(input,output);
}

void BuildAvatarPosePrepared(const FSO::LotView::PortablePoseInput& input,PortablePoseOutput& output) {
    BuildAvatarPoseImpl<true>(input,output);
}

}
