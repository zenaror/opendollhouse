/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#if defined(__vita__)
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
namespace FSO::Common::VitaMemoryTrace {
inline bool TrimAudio = false;
inline std::uint64_t AudioBytes = 0, AudioTrims = 0, AudioRetries = 0, AudioRetrySuccess = 0;
inline bool Census = false;
enum class ImageKind : unsigned { Terrain, World, Avatar, RawSprite, Hud, Count };
inline std::array<std::atomic<size_t>, static_cast<unsigned>(ImageKind::Count)> ImageBytes{};
inline std::atomic<size_t> PoseGeometryBytes{0};

// Count owned pixel allocations through the final consumer's release, including
// obsolete generations waiting for the presenter. Only the diagnostic profile
// creates the additional aliasing owner/control block.
template<class Image>
std::shared_ptr<Image> TrackImage(std::shared_ptr<Image> image, ImageKind kind, size_t extraBytes=0) {
    if (!Census || !image) return image;
    const size_t bytes = image->rgba.capacity() * sizeof(uint32_t) + image->depth.capacity() + extraBytes;
    auto* pointer = image.get();
    auto& counter = ImageBytes[static_cast<unsigned>(kind)];
    counter.fetch_add(bytes, std::memory_order_relaxed);
    return std::shared_ptr<Image>(pointer,
        [owner = std::move(image), kind, bytes](Image*) mutable {
            owner.reset();
            ImageBytes[static_cast<unsigned>(kind)].fetch_sub(bytes, std::memory_order_relaxed);
        });
}
}
#endif
