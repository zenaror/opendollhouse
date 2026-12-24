/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "world/PortablePose.h"
#include <unordered_map>

namespace odh::vita {

// The native scene stage owns animated geometry and the associated images.
// Its input is an immutable game snapshot; it never queries App or the VM.
class PoseComposer {
public:
    explicit PoseComposer(FSO::LotView::PortablePoseBatch build,bool retainMeshes=false,bool stableImageEpoch=false);
    std::shared_ptr<const FSO::LotView::PortableSceneFrame> Compose(
        std::shared_ptr<const FSO::LotView::PortableSceneFrame> source);
    void Reset();
private:
    using Texture=FSO::Vitaboy::Texture;
    using Image=FSO::LotView::PortableSceneImage;
    using Frame=FSO::LotView::PortableSceneFrame;
    struct CachedPose {
        uint64_t Context=0,Pose=0,FrameNumber=0;
        uint64_t LastUsed=0;
        st::Vector3 Position;
        FSO::LotView::PortablePoseOutput Output;
        std::shared_ptr<const FSO::LotView::PortableAvatarMesh> Mesh;
        std::vector<std::shared_ptr<const Texture>> Owners;
        std::optional<FSO::LotView::PortableAvatarReadModel::Actor> Exact;
    };
    struct CachedImage {
        std::weak_ptr<const Texture> Owner;
        std::shared_ptr<const Image> Pixels;
        uint64_t LastUsed=0;
    };
    std::shared_ptr<const Image> ImageFor(const std::shared_ptr<const Texture>& source);
    FSO::LotView::PortablePoseBatch _build;
    bool _retainMeshes=false,_stableImageEpoch=false;
    std::shared_ptr<const FSO::LotView::PortableAvatarMesh> BuildMesh(int32_t identity,CachedPose& pose);
    std::unordered_map<int32_t,CachedPose> _poses;
    std::unordered_map<const Texture*,CachedImage> _images;
    FSO::LotView::PortableSceneFramePool _frames;
    std::vector<FSO::LotView::PortablePoseOutput> _scratchOutputs;
    std::shared_ptr<const Frame> _previousSource,_previousFrame;
    uint64_t _frameNumber=0,_imageGeneration=0;
    size_t _imageBytes=0;
};
}
