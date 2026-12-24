/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaPoseComposer.h"
#include "vitaboy/Texture.h"
#if defined(__vita__)
#include "common/VitaMemoryTrace.h"
#endif
#include <algorithm>
#include <cmath>
#include <cstring>
#include <type_traits>
#include <stdexcept>
#include <unordered_set>

namespace odh::vita {
namespace {
using namespace FSO::LotView;
constexpr size_t ImageBudget=12u*1024u*1024u;
using Actor=PortableAvatarReadModel::Actor;

template<class T> bool EqualBits(const T& a,const T& b) {
    static_assert(std::is_trivially_copyable_v<T>);
    return std::memcmp(&a,&b,sizeof(T))==0;
}
bool SamePosition(const st::Vector3& a,const st::Vector3& b) {
    return EqualBits(a.X,b.X)&&EqualBits(a.Y,b.Y)&&EqualBits(a.Z,b.Z);
}
bool SameMaterial(const FSO::Common::TS1::AvatarPartMaterial& a,const FSO::Common::TS1::AvatarPartMaterial& b) {
    return a.Mode==b.Mode && a.SpecialBlend==b.SpecialBlend && a.Flags==b.Flags &&
        EqualBits(a.Ambient,b.Ambient) && EqualBits(a.Diffuse,b.Diffuse) &&
        EqualBits(a.Specular,b.Specular) && EqualBits(a.Emissive,b.Emissive);
}
bool SameLighting(const PortablePoseInput& a,const PortablePoseInput& b) {
    if (bool(a.Lighting)!=bool(b.Lighting)) return false;
    if (!a.Lighting) return true;
    const auto& x=*a.Lighting;const auto& y=*b.Lighting;
    if (x.Enabled!=y.Enabled || x.Count!=y.Count || !EqualBits(x.Ambient,y.Ambient)) return false;
    for (size_t i=0;i<std::min(x.Count,x.Lights.size());++i)
        if (!SamePosition(x.Lights[i].ToLight,y.Lights[i].ToLight) || !EqualBits(x.Lights[i].Diffuse,y.Lights[i].Diffuse)) return false;
    return true;
}
bool SameContext(const Actor& a,const Actor& b) {
    const auto& x=a.Pose;const auto& y=b.Pose;
    if (a.Identity!=b.Identity||a.Level!=b.Level||a.CullOffscreen!=b.CullOffscreen||
        a.BindingIdentities!=b.BindingIdentities||x.Width!=y.Width||x.Height!=y.Height||
        !EqualBits(x.Projection,y.Projection)||!EqualBits(x.DepthScale,y.DepthScale)||!EqualBits(x.DepthOffset,y.DepthOffset)||
        x.OriginalMaterials!=y.OriginalMaterials||x.Tint.PackedValue()!=y.Tint.PackedValue()||
        x.Bindings.size()!=y.Bindings.size()||!SameLighting(x,y)) return false;
    for (size_t i=0;i<x.Bindings.size();++i) {
        const auto& l=x.Bindings[i];const auto& r=y.Bindings[i];
        if(l.Geometry!=r.Geometry||l.Image!=r.Image||!SameMaterial(l.Material,r.Material)) return false;
    }
    return true;
}
bool SamePose(const PortablePoseInput& a,const PortablePoseInput& b) {
    static_assert(sizeof(FSO::Vitaboy::Matrix)==16*sizeof(float));
    return SamePosition(a.Position,b.Position)&&EqualBits(a.Direction,b.Direction)&&a.Bones.size()==b.Bones.size()&&
        (a.Bones.empty()||std::memcmp(a.Bones.data(),b.Bones.data(),a.Bones.size()*sizeof(a.Bones.front()))==0);
}
}

PoseComposer::PoseComposer(PortablePoseBatch build,bool retainMeshes,bool stableImageEpoch)
    : _build(std::move(build)),_retainMeshes(retainMeshes),_stableImageEpoch(stableImageEpoch) {}

void PoseComposer::Reset() {
    _poses.clear();
    _images.clear();
    _previousSource.reset();
    _previousFrame.reset();
    _frames.Reset();
    _scratchOutputs.clear();
    _frameNumber=0;
    _imageBytes=0;
    ++_imageGeneration;
#if defined(__vita__)
    if (FSO::Common::VitaMemoryTrace::Census)
        FSO::Common::VitaMemoryTrace::PoseGeometryBytes.store(0, std::memory_order_relaxed);
#endif
}

std::shared_ptr<const PoseComposer::Image> PoseComposer::ImageFor(
        const std::shared_ptr<const Texture>& source) {
    if (!source || source->Width<=0 || source->Height<=0) return {};
    auto found=_images.find(source.get());
    if (found!=_images.end()) {
        const auto owner=found->second.Owner.lock();
        if (owner==source) { found->second.LastUsed=_frameNumber;return found->second.Pixels; }
        _imageBytes-=found->second.Pixels->rgba.size()*sizeof(uint32_t);
        _images.erase(found);
    }
    auto pixels=std::make_shared<Image>();
    pixels->width=source->Width;
    pixels->height=source->Height;
    pixels->from_palette=source->Paletted;
    pixels->rgba.reserve(size_t(source->Width)*source->Height);
    for (int y=0;y<source->Height;++y)
        for (int x=0;x<source->Width;++x) pixels->rgba.push_back(source->Fetch(x,y));
#if defined(__vita__)
    pixels = FSO::Common::VitaMemoryTrace::TrackImage(std::move(pixels), FSO::Common::VitaMemoryTrace::ImageKind::Avatar);
#endif
    _imageBytes+=pixels->rgba.size()*sizeof(uint32_t);
    _images.emplace(source.get(),CachedImage{source,pixels,_frameNumber});
    if(!_stableImageEpoch)++_imageGeneration;
    return pixels;
}

std::shared_ptr<const FSO::LotView::PortableAvatarMesh> PoseComposer::BuildMesh(
        int32_t identity,CachedPose& pose) {
    auto mesh=std::make_shared<PortableAvatarMesh>();
    mesh->Object=identity;
    mesh->Triangles.reserve(pose.Output.Triangles.size());
    std::unordered_map<const Texture*,uint32_t> indices;
    for (const auto& item:pose.Output.Triangles) {
        auto texture=indices.find(item.Image);
        if (texture==indices.end()) {
            const auto owner=std::find_if(pose.Owners.begin(),pose.Owners.end(),
                [&](const auto& value){return value.get()==item.Image;});
            if (owner==pose.Owners.end())
                throw std::runtime_error("native pose output has no retained texture");
            auto image=ImageFor(*owner);
            if (!image) continue;
            const auto index=uint32_t(mesh->Images.size());
            mesh->Images.push_back(std::move(image));
            texture=indices.emplace(item.Image,index).first;
        }
        auto triangle=item.Command;
        triangle.ImageIndex=texture->second;
        for (int i=0;i<3;++i) {
            triangle.U[i]*=item.Image->Width;
            triangle.V[i]*=item.Image->Height;
        }
        mesh->Triangles.push_back(triangle);
    }
    return mesh;
}

std::shared_ptr<const PoseComposer::Frame> PoseComposer::Compose(
        std::shared_ptr<const Frame> source) {
    if (!source || !source->AvatarReadModel) return source;
    if (source==_previousSource) return _previousFrame;
    ++_frameNumber;
    const auto& snapshot=*source->AvatarReadModel;
    const bool retain=_retainMeshes && source->Triangles.empty();
    auto frame=_frames.Acquire(source.get());
    frame->AvatarReadModel.reset();
    frame->AvatarPosesBuilt=frame->AvatarPosesReused=frame->AvatarPosesDeferred=0;
    enum class Decision {Build,Reuse,Defer};
    std::vector<Decision> decisions;
    std::vector<PortablePoseInput> toBuild;
    std::unordered_set<int32_t> visible;
    unsigned otherPoses=0;
    decisions.reserve(snapshot.Actors.size());
    toBuild.reserve(snapshot.Actors.size());
    for (const auto& actor:snapshot.Actors) {
        auto decision=Decision::Build;
        const auto found=_poses.find(actor.Pose.Object);
        const bool sameContext=found!=_poses.end() && (snapshot.ExactVersions?
            found->second.Exact && SameContext(*found->second.Exact,actor):
            !found->second.Exact && found->second.Context==actor.ContextVersion);
        if (snapshot.BoundedPoses && sameContext) {
            const auto& cached=found->second;
            const auto dx=actor.Pose.Position.X-cached.Position.X,dy=actor.Pose.Position.Y-cached.Position.Y;
            if (snapshot.ExactVersions?SamePose(cached.Exact->Pose,actor.Pose):cached.Pose==actor.PoseVersion)
                decision=Decision::Reuse;
            else if (!actor.Priority && (!cached.Output.Triangles.empty() ||
                    (cached.Mesh && !cached.Mesh->Triangles.empty())) &&
                     otherPoses>=snapshot.OtherPoseCap && _frameNumber-cached.FrameNumber<3 &&
                     dx*dx+dy*dy<=1.f && std::abs(actor.Pose.Position.Z-cached.Position.Z)<.5f)
                decision=Decision::Defer;
        }
        if (!retain && found!=_poses.end() && found->second.Mesh) decision=Decision::Build;
        if (decision==Decision::Build) {
            toBuild.push_back(actor.Pose);
            if (!actor.Priority) ++otherPoses;
        }
        decisions.push_back(decision);
        if (!PortableSceneFramePool::Enabled) visible.insert(actor.Pose.Object);
    }
    std::vector<PortablePoseOutput> localOutputs;
    auto& outputs=PortableSceneFramePool::Enabled&&retain?_scratchOutputs:localOutputs;
    outputs.resize(toBuild.size());
    if (!toBuild.empty()) _build(toBuild,outputs);
    size_t built=0;
    size_t recycledBytes=0;
    std::unordered_map<const Texture*,uint32_t> frameTextures;
    std::unordered_set<const Image*> packetTextures;
    for (size_t n=0;n<snapshot.Actors.size();++n) {
        const auto& actor=snapshot.Actors[n];
        auto& cached=_poses[actor.Pose.Object];
        cached.LastUsed=_frameNumber;
        if (decisions[n]==Decision::Build) {
            cached.Context=actor.ContextVersion;
            cached.Pose=actor.PoseVersion;
            cached.FrameNumber=_frameNumber;
            cached.Position=actor.Pose.Position;
            cached.Output=std::move(outputs.at(built));
            if (snapshot.ExactVersions) {
                cached.Exact.emplace();
                cached.Exact->Pose=std::move(toBuild.at(built));
                cached.Exact->Identity=actor.Identity;cached.Exact->Level=actor.Level;
                cached.Exact->CullOffscreen=actor.CullOffscreen;
                cached.Exact->BindingIdentities=actor.BindingIdentities;
            } else cached.Exact.reset();
            ++built;
            cached.Mesh.reset();
            cached.Owners.clear();
            for (const auto& binding:actor.Pose.Bindings)
                if (binding.ImageOwner) cached.Owners.push_back(binding.ImageOwner);
            ++frame->AvatarPosesBuilt;
        } else if (decisions[n]==Decision::Reuse) ++frame->AvatarPosesReused;
        else ++frame->AvatarPosesDeferred;
        if (retain) {
            if (!cached.Mesh) {
                cached.Mesh=BuildMesh(actor.Pose.Object,cached);
                const size_t bytes=cached.Output.Triangles.capacity()*sizeof(PortablePoseOutput::Triangle);
                if (PortableSceneFramePool::Enabled && decisions[n]==Decision::Build &&
                    bytes<=256*1024 && recycledBytes+bytes<=2*1024*1024) {
                    // The mesh has consumed this worker's temporary triangles.
                    // Return the cleared allocation to the next pose batch.
                    cached.Output.Triangles.clear();
                    cached.Output.Triangles.swap(outputs[built-1].Triangles);
                    recycledBytes+=bytes;
                } else std::vector<PortablePoseOutput::Triangle>().swap(cached.Output.Triangles);
            }
            // Keep the atlas images alive and current without revisiting every vertex.
            for (const auto& owner:cached.Owners) {
                auto found=_images.find(owner.get());
                if (found!=_images.end()) found->second.LastUsed=_frameNumber;
            }
            frame->AvatarMeshes.push_back(cached.Mesh);
            // Local groups already use lifetime-based atlas registration.
            // Meshes carry their own image owners, so there is no reason to
            // copy those owners into a second packet-wide image index here.
            if (source->OwnedObjectSprites.empty() || !_stableImageEpoch)
                for (const auto& image:cached.Mesh->Images)
                    if (packetTextures.insert(image.get()).second) frame->Images.push_back(image);
            continue;
        }
        for (const auto& item:cached.Output.Triangles) {
            auto texture=frameTextures.find(item.Image);
            if (texture==frameTextures.end()) {
                const auto owner=std::find_if(cached.Owners.begin(),cached.Owners.end(),
                    [&](const auto& value){return value.get()==item.Image;});
                if (owner==cached.Owners.end())
                    throw std::runtime_error("native pose output has no retained texture");
                auto image=ImageFor(*owner);
                if (!image) continue;
                const auto index=uint32_t(frame->Images.size());
                frame->Images.push_back(std::move(image));
                texture=frameTextures.emplace(item.Image,index).first;
            }
            auto triangle=item.Command;
            triangle.ImageIndex=texture->second;
            for (int i=0;i<3;++i) {
                triangle.U[i]*=item.Image->Width;
                triangle.V[i]*=item.Image->Height;
            }
            frame->Triangles.push_back(triangle);
        }
    }
    for (auto it=_poses.begin();it!=_poses.end();)
        if (PortableSceneFramePool::Enabled?it->second.LastUsed!=_frameNumber:!visible.count(it->first)) it=_poses.erase(it);else ++it;
    // Share the existing portable image budget with the world. The images
    // referenced by the frame being published must remain available, so shed
    // older native images first instead of rebuilding the active working set.
    size_t baseBytes=source->OwnedObjectImageBytes;
    for (const auto& image:source->Images)
        if (image) baseBytes+=image->rgba.size()*sizeof(uint32_t)+image->depth.size();
#if defined(__vita__)
    if (FSO::Common::VitaMemoryTrace::Census) {
        size_t bytes = 0;
        for (const auto& entry : _poses) {
            const auto& pose = entry.second;
            bytes += pose.Output.Triangles.capacity() * sizeof(PortablePoseOutput::Triangle);
            if (pose.Mesh) bytes += pose.Mesh->Triangles.capacity() * sizeof(PortableSceneTriangle);
        }
        FSO::Common::VitaMemoryTrace::PoseGeometryBytes.store(bytes, std::memory_order_relaxed);
    }
#endif
    const size_t budget=baseBytes<ImageBudget?ImageBudget-baseBytes:0;
    if (_imageBytes>budget) {
        for (auto it=_images.begin();it!=_images.end() && _imageBytes>budget;) {
            if (it->second.LastUsed==_frameNumber) { ++it;continue; }
            _imageBytes-=it->second.Pixels->rgba.size()*sizeof(uint32_t);
            it=_images.erase(it);
            if(!_stableImageEpoch)++_imageGeneration;
        }
    }
    // The legacy atlas invalidates on each resource change. The native
    // lifetime path uses this generation only for an actual cache reset.
    frame->ImageGeneration=source->ImageGeneration*0x100000000ull+_imageGeneration;
    _frames.Prime(*frame);
    _previousSource=std::move(source);
    _previousFrame=frame;
    return frame;
}
}
