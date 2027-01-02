// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <array>
#include <cstddef>
#include <memory>
#include <utility>
#if defined(__vita__) && defined(__ARM_NEON)
#include "common/VitaZoomEquality.h"
#endif

namespace FSO::LotView {
// A slot is only a lookup hint. Texture pointers, palette identities and
// spatial lighting keys can all change between zooms. Reuse the atlas owner
// only after comparing the actual samples, including transparent RGB and Z.
template<class Image>
class PortableZoomImages {
    using Owner = std::shared_ptr<const Image>;
    std::array<Owner,128> Slots{};
    size_t Used = 0;

    static size_t Bytes(const Image& image) {
        return image.rgba.capacity() * sizeof(image.rgba[0]) + image.depth.capacity();
    }
    template<class Plane>
    static bool SamePlane(const Plane& a, const Plane& b) {
#if defined(__vita__) && defined(__ARM_NEON)
        if (Common::VitaZoomEquality::Enabled) {
            if (a.size() != b.size()) return false;
            if (a.empty()) return true;
            return Common::VitaZoomEquality::Equal(
                reinterpret_cast<const uint8_t*>(a.data()),
                reinterpret_cast<const uint8_t*>(b.data()), a.size() * sizeof(a[0]));
        }
#endif
        return a == b;
    }
public:
    static constexpr size_t Budget = 1024u * 1024u;
    size_t RetainedBytes() const { return Used; }

    Owner Match(size_t index, Owner image) {
        if (!image || index >= Slots.size() || image->TerrainDelta) return image;
        auto& slot = Slots[index];
        if (slot && slot->width == image->width && slot->height == image->height &&
            slot->from_palette == image->from_palette && SamePlane(slot->rgba, image->rgba) &&
            SamePlane(slot->depth, image->depth)) return slot;

        if (slot) {
            Used -= Bytes(*slot);
            slot.reset();
        }
        const size_t cost = Bytes(*image);
        if (cost && cost <= Budget - Used) {
            slot = image;
            Used += cost;
        }
        return image;
    }
};
}
