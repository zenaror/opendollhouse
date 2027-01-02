/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "world/PortableScene.h"
#include <unordered_map>

namespace odh::vita {
// An atlas slot is keyed by an immutable image address. The weak owner
// distinguishes a newly allocated image at a retired address without pinning
// the CPU pixels or invalidating the retained world on every new image.
class ImageLifetime {
public:
    using Image=FSO::LotView::PortableSceneImage;
    using Frame=FSO::LotView::PortableSceneFrame;
    using Group=FSO::LotView::PortableOwnedSpriteGroup;
    struct Changes {
        std::vector<const Image*> Retired;
        unsigned Added=0;
    };
    // Only immutable images survive. A new packet must still rebuild the
    // complete layer. The sealed bank identifies one lot, never a raw address
    // from the texture cache that was cleared by the camera change.
    static bool AcrossEpoch(const Frame& previous,const Frame& next) {
        return previous.WarmSpritePayloads &&
            previous.WarmSpritePayloads==next.WarmSpritePayloads &&
            previous.Width==next.Width && previous.Height==next.Height;
    }
    Changes Observe(const Frame& frame) {
        Changes result;
        for(auto it=Owners.begin();it!=Owners.end();) {
            if(it->second.expired()) {
                result.Retired.push_back(it->first);
                it=Owners.erase(it);
            } else ++it;
        }
        const auto add=[&](const std::shared_ptr<const Image>& image) {
            if(image && Owners.try_emplace(image.get(),image).second)++result.Added;
        };
        add(frame.Terrain);
        for(const auto& image:frame.Images)add(image);
        // Every live local group retains every image it references. Its
        // immutable identity lets subsequent frames skip the per-sprite
        // registration work without keeping retired groups alive.
        for(auto it=Groups.begin();it!=Groups.end();) {
            if(it->second.expired())it=Groups.erase(it);else ++it;
        }
        for(const auto& group:frame.OwnedObjectSprites) if(group) {
            if(Groups.try_emplace(group.get(),group).second)
                for(const auto& sprite:*group)add(sprite.Image);
        }
        for(const auto& mesh:frame.AvatarMeshes)
            if(mesh)for(const auto& image:mesh->Images)add(image);
        return result;
    }
    void TrackWarm(const std::shared_ptr<const Image>& image) {
        Owners.try_emplace(image.get(),image);
    }
    void Clear() { Owners.clear(); Groups.clear(); }
private:
    std::unordered_map<const Image*,std::weak_ptr<const Image>> Owners;
    std::unordered_map<const Group*,std::weak_ptr<const Group>> Groups;
};
}
