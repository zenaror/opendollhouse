/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "world/PortableScene.h"
#include "vitaboy/VitaboyMath.h"
#include "common/TS1/TS1AvatarLighting.h"
#include <functional>
#include <optional>

namespace FSO::Vitaboy { class Mesh; }
namespace FSO::LotView {

// The game owner captures these values before the platform prepares the
// visible actors. The snapshot retains the prepared content assets even
// if the content cache drops its entries. Synthetic bindings may provide
// borrowed assets for a synchronous batch. No VM or entity is accessible.
struct PortablePoseInput {
    struct Binding {
        const Vitaboy::Mesh* Geometry = nullptr;
        const Vitaboy::Texture* Image = nullptr;
        Common::TS1::AvatarPartMaterial Material;
        std::shared_ptr<const Vitaboy::Mesh> GeometryOwner;
        std::shared_ptr<const Vitaboy::Texture> ImageOwner;
    };
    int32_t Object = 0;
    int Width = 0, Height = 0;
    st::Vector3 Position;
    float Direction = 0;
    Vitaboy::Matrix Projection;
    float DepthScale = 1, DepthOffset = 0;
    st::Color Tint = st::Color::White();
    bool OriginalMaterials = false;
    std::optional<Common::TS1::AvatarLightingSnapshot> Lighting;
    std::vector<Vitaboy::Matrix> Bones;
    std::vector<Binding> Bindings;
};

// Geometry work can also be scheduled after the game owner has published
// the frame. The platform owns pose reuse, scheduling and output in that mode.
struct PortableAvatarReadModel {
    struct Actor {
        PortablePoseInput Pose;
        uint64_t ContextVersion = 0, PoseVersion = 0;
        bool Priority = false;
        // Identity and fields not needed by the vertex builder, but needed
        // for exact stage-side context validation.
        uintptr_t Identity=0;
        int Level=0;
        bool CullOffscreen=false;
        std::vector<uintptr_t> BindingIdentities;
    };
    bool BoundedPoses = false;
    bool ExactVersions = false;
    unsigned OtherPoseCap = 3;
    std::vector<Actor> Actors;
};

struct PortablePoseOutput {
    struct Triangle {
        const Vitaboy::Texture* Image = nullptr;
        PortableSceneTriangle Command;
    };
    std::vector<Triangle> Triangles;
};

using PortablePoseBatch = std::function<void(const std::vector<PortablePoseInput>&,
    std::vector<PortablePoseOutput>&)>;

}
