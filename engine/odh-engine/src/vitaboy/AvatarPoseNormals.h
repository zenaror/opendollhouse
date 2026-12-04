// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "vitaboy/Mesh.h"
#include <cmath>
#include <algorithm>
#include <vector>

namespace FSO { namespace Vitaboy {

inline Vector3 RotateAvatarNormal(const Vector3& n,const Matrix& m) {
    return Vector3(n.X*m.M11+n.Y*m.M21+n.Z*m.M31,
        n.X*m.M12+n.Y*m.M22+n.Z*m.M32,
        n.X*m.M13+n.Y*m.M23+n.Z*m.M33);
}

// DVD0059a02d rotates authored real and blend normals independently with
// their source bone matrices.0059a567 normalizes only a partial blend; the
// unblended authored normal and the weight1 replacement retain their length.
// The output frame is chosen by the caller's bone matrices (no translation).
// Scratch storage is reused for the next binding; authored Mesh stays shared.
inline void PoseAvatarNormals(const Mesh& mesh, const Matrix* bones, size_t boneCount, Vector3* output) {
    const auto& vertices=mesh.VertexBuffer;
    if (!boneCount) { std::fill_n(output, vertices.size(), Vector3()); return; }
    const auto safeBone=[&](int index)->const Matrix& {
        return bones[index>=0 && size_t(index)<boneCount?size_t(index):0];
    };
    for(size_t i=0;i<vertices.size();++i)
        output[i]=RotateAvatarNormal(vertices[i].Normal,safeBone(int(vertices[i].Parameters.X)));
    const size_t count=std::min(mesh.BlendData.size(),
        std::min(mesh.BlendNormals.size(),mesh.BlendVertBoneIndices.size()));
    for(size_t i=0;i<count;++i) {
        const auto& blend=mesh.BlendData[i];
        if(blend.OtherVertex<0 || size_t(blend.OtherVertex)>=vertices.size() || !(blend.Weight>0)) continue;
        auto& normal=output[size_t(blend.OtherVertex)];
        const auto other=RotateAvatarNormal(mesh.BlendNormals[i],safeBone(mesh.BlendVertBoneIndices[i]));
        if(blend.Weight>=1) { normal=other;continue; }
        normal=normal*(1-blend.Weight)+other*blend.Weight;
        const float squared=normal.X*normal.X+normal.Y*normal.Y+normal.Z*normal.Z;
        // Valid authored normals have positive length. Keep invalid content
        // finite rather than introducing a division by zero into raster setup.
        if(squared>0) normal=normal*(1/std::sqrt(squared));
    }
}

inline void PoseAvatarNormals(const Mesh& mesh, const std::vector<Matrix>& bones,
                             std::vector<Vector3>& output) {
    output.resize(mesh.VertexBuffer.size());
    PoseAvatarNormals(mesh, bones.data(), bones.size(), output.data());
}

}}
