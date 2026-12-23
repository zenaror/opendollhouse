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
    struct Changes {
        std::vector<const Image*> Retired;
        unsigned Added=0;
    };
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
        for(const auto& mesh:frame.AvatarMeshes)
            if(mesh)for(const auto& image:mesh->Images)add(image);
        return result;
    }
    void Clear() { Owners.clear(); }
private:
    std::unordered_map<const Image*,std::weak_ptr<const Image>> Owners;
};
}
