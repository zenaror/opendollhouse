/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.Vitaboy.Mesh (sims.common/rendering/vitaboy/Mesh.cs)
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "vitaboy/BlendData.h"
#include "vitaboy/Bone.h"

namespace FSO { namespace Vitaboy {

class IOProxy;

struct MeshBoneBounds {
    int BoneIndex = 0;
    Vector3 Minimum, Maximum;
};

/// <summary>
/// 3D Mesh.
/// </summary>
class Mesh {
public:
    /** 3D Data **/
    std::vector<VitaboyVertex> VertexBuffer;

    std::vector<int32_t> BlendVertBoneIndices;
    std::vector<Vector3> BlendVerts;
    // Authored blend normals mirror BlendVerts/BlendData. Do not allocate a
    // second normal for every unblended vertex or discard the source stream.
    std::vector<Vector3> BlendNormals;

    std::vector<int16_t> IndexBuffer;
    int32_t NumPrimitives = 0;
    std::vector<BoneBinding> BoneBindings;
    std::vector<FSO::Vitaboy::BlendData> BlendData;

    std::string SkinName;
    std::string TextureName;

    Mesh() {}

    /// <summary>
    /// Clones this mesh (caller owns the result).
    /// </summary>
    Mesh* Clone() const;

    /// <summary>
    /// Transforms the verticies making up this mesh into the designated bone positions.
    /// (Assigns the skeleton's bone indices to the vertices; runs once per mesh.)
    /// </summary>
    void Prepare(Bone* bone);

    // STUB(3ds): StoreOnGPU / InvalidateMesh / DrawGeometry / Draw were MonoGame vertex/index
    // buffer uploads; the software renderer (AvatarRenderer) reads VertexBuffer/IndexBuffer directly.
    void InvalidateMesh() { m_BoundsBoneCount = 0; m_BoneBounds.clear(); }

    // Conservative source-space bounds per influencing bone. Prepared assets
    // are immutable until invalidated; an empty result requests normal drawing.
    const std::vector<MeshBoneBounds>& BoneBounds(size_t boneCount);

    /// <summary>
    /// Reads a mesh.
    ///   bmf=false: TSO .mesh (big endian)
    ///   bmf=true : TS1 .bmf (binary, little endian) or, through CMXReadProxy, TS1 .skn (text)
    /// </summary>
    void Read(const std::vector<uint8_t>& data, bool bmf, bool keepBlendNormals = false);
    void Read(IOProxy& io, bool bmf, bool keepBlendNormals = false);

    bool Prepared() const { return m_Prepared; }
private:
    bool m_Prepared = false;
    size_t m_BoundsBoneCount = 0;
    std::vector<MeshBoneBounds> m_BoneBounds;
};

}}
