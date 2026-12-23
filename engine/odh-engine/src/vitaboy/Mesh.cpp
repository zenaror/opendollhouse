/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.Vitaboy.Mesh (sims.common/rendering/vitaboy/Mesh.cs)
#include "vitaboy/Mesh.h"
#include "vitaboy/BCFReadProxy.h"
#include <cctype>
#include <algorithm>
#include <array>
#include <cmath>
#include <new>

namespace FSO { namespace Vitaboy {

static bool EqualsIgnoreCase(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i])) return false;
    return true;
}

Mesh* Mesh::Clone() const {
    auto result = new Mesh();
    result->BlendData = BlendData;
    result->BoneBindings = BoneBindings;
    result->NumPrimitives = NumPrimitives;
    result->IndexBuffer = IndexBuffer;
    result->VertexBuffer = VertexBuffer;
    result->BlendVerts = BlendVerts;
    result->BlendNormals = BlendNormals;
    result->BlendVertBoneIndices = BlendVertBoneIndices;
    result->SkinName = SkinName;
    result->TextureName = TextureName;
    return result;
}

//TODO: assumes that skeleton will be same configuration for all bindings of this mesh.
//If any meshes are used by pets and avatars(???) or we implement children this will need
//to be changed to support binds to multiple SKEL bases.
// (TS1 adult and child skeletons share the same bone order, so this holds for the base game.)
void Mesh::Prepare(Bone* bone) {
    if (m_Prepared) return;
    const BoneBinding* binding = nullptr;
    for (auto& x : BoneBindings) if (EqualsIgnoreCase(x.BoneName, bone->Name)) { binding = &x; break; }
    if (binding != nullptr) {
        for (int32_t i = 0; i < binding->RealVertexCount; i++) {
            auto vertexIndex = binding->FirstRealVertex + i;
            if (vertexIndex >= 0 && vertexIndex < (int32_t)VertexBuffer.size())
                VertexBuffer[vertexIndex].Parameters.X = (float)bone->Index;
        }

        for (int32_t i = 0; i < binding->BlendVertexCount; i++) {
            auto blendVertexIndex = binding->FirstBlendVertex + i;
            if (blendVertexIndex >= 0 && blendVertexIndex < (int32_t)BlendVertBoneIndices.size())
                BlendVertBoneIndices[blendVertexIndex] = bone->Index;
        }
    }

    for (auto child : bone->Children) {
        Prepare(child);
    }

    if (EqualsIgnoreCase(bone->Name, "ROOT")) {
        for (size_t i = 0; i < BlendData.size(); i++) {
            auto& data = BlendData[i];
            if (data.OtherVertex < 0 || data.OtherVertex >= (int32_t)VertexBuffer.size()) continue;

            VertexBuffer[data.OtherVertex].Parameters.Y = (float)BlendVertBoneIndices[i];
            VertexBuffer[data.OtherVertex].Parameters.Z = data.Weight;
            VertexBuffer[data.OtherVertex].BvPosition = BlendVerts[i];
        }

        InvalidateMesh();
        m_Prepared = true;
    }
}

const std::vector<MeshBoneBounds>& Mesh::BoneBounds(size_t boneCount) {
    if (!m_Prepared || boneCount == 0 || boneCount > 64) {
        InvalidateMesh();
        return m_BoneBounds;
    }
    if (boneCount == m_BoundsBoneCount) return m_BoneBounds;
    m_BoundsBoneCount = boneCount;
    m_BoneBounds.clear();

    std::array<MeshBoneBounds, 64> bounds{};
    std::array<bool, 64> assigned{};
    auto include = [&](float index, const Vector3& v) {
        if (!std::isfinite(index) || !std::isfinite(v.X) ||
            !std::isfinite(v.Y) || !std::isfinite(v.Z)) return false;
        // Match the renderer's truncation and its fallback to bone zero.
        const int bone = index > -1.f && index < float(boneCount)
            ? static_cast<int>(index) : 0;
        auto& b = bounds[bone];
        if (!assigned[bone]) {
            b = {bone, v, v};
            assigned[bone] = true;
        } else {
            b.Minimum = {std::min(b.Minimum.X, v.X), std::min(b.Minimum.Y, v.Y), std::min(b.Minimum.Z, v.Z)};
            b.Maximum = {std::max(b.Maximum.X, v.X), std::max(b.Maximum.Y, v.Y), std::max(b.Maximum.Z, v.Z)};
        }
        return true;
    };
    for (const auto& v : VertexBuffer) {
        const float w = v.Parameters.Z;
        if (!(w >= 0.f && w <= 1.f) || !include(v.Parameters.X, v.Position) ||
            (w != 0.f && !include(v.Parameters.Y, v.BvPosition)))
            return m_BoneBounds;
    }
    try {
        m_BoneBounds.reserve(std::count(assigned.begin(), assigned.end(), true));
        for (size_t i = 0; i < boneCount; ++i)
            if (assigned[i]) m_BoneBounds.push_back(bounds[i]);
    } catch (const std::bad_alloc&) {
        m_BoneBounds.clear();
    }
    return m_BoneBounds;
}

void Mesh::Read(const std::vector<uint8_t>& data, bool bmf, bool keepBlendNormals) {
    BinaryReadProxy io(data, bmf ? st::Endian::Little : st::Endian::Big);
    Read(io, bmf, keepBlendNormals);
}

/// Layout (identical for TSO .mesh, TS1 .bmf and TS1 .skn text, apart from the header):
///   [bmf/skn: pstr SkinName, pstr TextureName | mesh: int32 version]
///   int32 boneCount x pstr boneName
///   int32 faceCount x (int32 a, int32 b, int32 c)
///   int32 bindingCount x (int32 boneIndex, firstReal, realCount, firstBlend, blendCount)
///   int32 realVertexCount x (float u, float v)
///   int32 blendVertexCount x (int32 weight(0x8000 = 1.0), int32 otherVertex)
///        NOTE: the TS1 text .skn writes each blend line as "otherVertex weight" (verified on the
///        shipped skins: the first column indexes real vertices, the second is 0..0x8000).
///   int32 realVertexCount+blendVertexCount, then real vertices then blend vertices,
///        each (float px,py,pz, nx,ny,nz) with x negated for XNA handedness.
void Mesh::Read(IOProxy& io, bool bmf, bool keepBlendNormals) {
    InvalidateMesh();
    m_Prepared = false;
    if (bmf) {
        SkinName = io.ReadPascalString();
        TextureName = io.ReadPascalString();
    } else {
        auto version = io.ReadInt32(); (void)version;
    }
    auto boneCount = io.ReadInt32();
    std::vector<std::string> boneNames(boneCount > 0 ? boneCount : 0);
    for (int32_t i = 0; i < boneCount; i++) {
        boneNames[i] = io.ReadPascalString();
    }

    auto faceCount = io.ReadInt32();
    NumPrimitives = faceCount;

    IndexBuffer.resize(faceCount * 3);
    int32_t offset = 0;
    for (int32_t i = 0; i < faceCount; i++) {
        IndexBuffer[offset++] = (int16_t)io.ReadInt32();
        IndexBuffer[offset++] = (int16_t)io.ReadInt32();
        IndexBuffer[offset++] = (int16_t)io.ReadInt32();
    }

    /** Bone bindings **/
    auto bindingCount = io.ReadInt32();
    BoneBindings.resize(bindingCount);
    for (int32_t i = 0; i < bindingCount; i++) {
        BoneBinding b;
        b.BoneIndex = io.ReadInt32();
        b.FirstRealVertex = io.ReadInt32();
        b.RealVertexCount = io.ReadInt32();
        b.FirstBlendVertex = io.ReadInt32();
        b.BlendVertexCount = io.ReadInt32();
        if (b.BoneIndex >= 0 && b.BoneIndex < (int32_t)boneNames.size()) b.BoneName = boneNames[b.BoneIndex];
        BoneBindings[i] = b;
    }

    auto realVertexCount = io.ReadInt32();
    VertexBuffer.assign(realVertexCount, VitaboyVertex());

    for (int32_t i = 0; i < realVertexCount; i++) {
        VertexBuffer[i].TextureCoordinate.X = io.ReadFloat();
        VertexBuffer[i].TextureCoordinate.Y = io.ReadFloat();
    }

    /** Blend data **/
    auto blendVertexCount = io.ReadInt32();
    BlendData.resize(blendVertexCount);
    bool text = io.IsText();
    for (int32_t i = 0; i < blendVertexCount; i++) {
        if (text) { // .skn: "otherVertex weight"
            BlendData[i].OtherVertex = io.ReadInt32();
            BlendData[i].Weight = (float)io.ReadInt32() / 0x8000;
        } else {
            BlendData[i].Weight = (float)io.ReadInt32() / 0x8000;
            BlendData[i].OtherVertex = io.ReadInt32();
        }
    }

    auto realVertexCount2 = io.ReadInt32(); (void)realVertexCount2;

    for (int32_t i = 0; i < realVertexCount; i++) {
        float px = -io.ReadFloat(), py = io.ReadFloat(), pz = io.ReadFloat();
        VertexBuffer[i].Position = Vector3(px, py, pz);
        float nx = -io.ReadFloat(), ny = io.ReadFloat(), nz = io.ReadFloat();
        VertexBuffer[i].Normal = Vector3(nx, ny, nz);
    }

    BlendVerts.resize(blendVertexCount);
    BlendNormals.resize(keepBlendNormals ? blendVertexCount : 0);

    for (int32_t i = 0; i < blendVertexCount; i++) {
        float px = -io.ReadFloat(), py = io.ReadFloat(), pz = io.ReadFloat();
        BlendVerts[i] = Vector3(px, py, pz);

        float nx = -io.ReadFloat(), ny = io.ReadFloat(), nz = io.ReadFloat();
        if (keepBlendNormals) BlendNormals[i] = Vector3(nx, ny, nz);
    }

    BlendVertBoneIndices.assign(blendVertexCount, 0);
}

}}
