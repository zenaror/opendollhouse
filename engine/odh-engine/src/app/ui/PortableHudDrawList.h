/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#ifndef __3DS__
#include "world/PortableScene.h"
#include "original_control_panel.hpp"
#if defined(__vita__)
#include "common/VitaMemoryTrace.h"
#endif

#include <algorithm>
#include <map>
#include <memory>
#include <tuple>
#include <vector>

namespace simapp::native_hud {
// Configured once before the platform starts its owner. Default retains
// the conservative raster coverage on existing platforms.
inline bool NarrowResidualCoverage = false;
using Image=FSO::LotView::PortableSceneImage;
struct Sprite {
    std::shared_ptr<const Image> Texture;
    int X=0,Y=0;
    int Width=0,Height=0;
    uint32_t Color=0;
};
struct DrawList {
    int Width=0,Height=0;
    std::vector<Sprite> Sprites;
};
inline uint32_t Over(uint32_t above,uint32_t below,bool premultiplied) {
    const unsigned a=above>>24, inv=255-a;
    if(!a)return below;
    if(a==255)return above;
    uint32_t result=(a+((below>>24)*inv+127)/255)<<24;
    for(unsigned shift=0;shift<24;shift+=8) {
        const unsigned s=(above>>shift)&255,d=(below>>shift)&255;
        const unsigned value=premultiplied?s+(d*inv+127)/255:(s*a+d*inv+127)/255;
        result|=std::min(value,255u)<<shift;
    }
    return result;
}
inline void RasterizePremultiplied(const DrawList& list,std::vector<uint32_t>& pixels) {
    pixels.assign(size_t(list.Width)*list.Height,0);
    for(const auto& sprite:list.Sprites) {
        const int width=sprite.Texture?sprite.Texture->width:sprite.Width;
        const int height=sprite.Texture?sprite.Texture->height:sprite.Height;
        for(int y=std::max(0,sprite.Y);y<std::min(list.Height,sprite.Y+height);++y)
            for(int x=std::max(0,sprite.X);x<std::min(list.Width,sprite.X+width);++x) {
                auto& pixel=pixels[size_t(y)*list.Width+x];
                const auto source=sprite.Texture?sprite.Texture->rgba[size_t(y-sprite.Y)*width+x-sprite.X]:sprite.Color;
                pixel=Over(source,pixel,false);
            }
    }
}


inline std::shared_ptr<const Image> CaptureStatic(const odh::RasterFrame& frame,odh::UiBitmapRect box) {
    auto texture=std::make_shared<Image>();
    texture->width=box.width;texture->height=box.height;
    texture->rgba.reserve(size_t(box.width)*box.height);
    for(int y=0;y<box.height;++y)for(int x=0;x<box.width;++x) {
        const auto& p=frame.pixels[size_t(box.y+y)*frame.width+box.x+x];
        const unsigned a=p[3];
        const auto straight=[&](unsigned v){return a?std::min(255u,(v*255+a/2)/a):0u;};
        texture->rgba.push_back(straight(p[0])|(straight(p[1])<<8)|(straight(p[2])<<16)|(a<<24));
    }
#if defined(__vita__)
    return FSO::Common::VitaMemoryTrace::TrackImage(std::move(texture), FSO::Common::VitaMemoryTrace::ImageKind::Hud);
#else
    return texture;
#endif
}

inline std::shared_ptr<const Image> CapturePremultiplied(int width,int height,const std::vector<uint32_t>& pixels) {
    auto texture=std::make_shared<Image>();
    texture->width=width;texture->height=height;
    texture->rgba.reserve(pixels.size());
    for(auto pixel:pixels) {
        const unsigned a=pixel>>24;
        const auto channel=[&](unsigned shift){return a?std::min(255u,(((pixel>>shift)&255)*255+a/2)/a):0u;};
        texture->rgba.push_back(channel(0)|(channel(8)<<8)|(channel(16)<<16)|(a<<24));
    }
#if defined(__vita__)
    return FSO::Common::VitaMemoryTrace::TrackImage(std::move(texture), FSO::Common::VitaMemoryTrace::ImageKind::Hud);
#else
    return texture;
#endif
}

// The source artwork stays on the UI owner. Published packets never contain a
// pointer into the art or a reference to a Canvas. The destination-sized
// textures retain the original nearest-neighbour sample rule at every scale.
class ArtCache {
    using Rect=odh::UiBitmapRect;
    using Key=std::tuple<const odh::BitmapImage*,int,int,int,int,int,int>;
    std::map<Key,std::shared_ptr<const Image>> Images;
public:
    void Reset() { Images.clear(); }

    static std::shared_ptr<const Image> Materialize(const odh_host::OriginalPanelSprite& sprite) {
        const auto& input=*sprite.image;
        const Rect& src=sprite.source;
        const Rect& dst=sprite.destination;
        if(src.x<0 || src.y<0 || src.width<=0 || src.height<=0 ||
           src.x+src.width>int(input.width) || src.y+src.height>int(input.height) ||
           input.pixels.size()!=size_t(input.width)*input.height || dst.width<=0 || dst.height<=0)
            throw odh::FormatError("invalid native HUD sprite");
        auto texture=std::make_shared<Image>();
        texture->width=dst.width;
        texture->height=dst.height;
        texture->rgba.resize(size_t(dst.width)*dst.height);
        for(int y=0;y<dst.height;++y) {
            const auto sourceRow=size_t(src.y+int64_t(y)*src.height/dst.height)*input.width;
            for(int x=0;x<dst.width;++x) {
                const auto& rgba=input.pixels[sourceRow+src.x+int64_t(x)*src.width/dst.width];
                const unsigned alpha=rgba[0]==255 && rgba[1]==0 && rgba[2]==255 ? 0 :
                    input.bit_count==32 ? rgba[3] : 255;
                texture->rgba[size_t(y)*dst.width+x]=alpha ?
                    uint32_t(rgba[0])|(uint32_t(rgba[1])<<8)|(uint32_t(rgba[2])<<16)|(uint32_t(alpha)<<24) : 0;
            }
        }
#if defined(__vita__)
        return FSO::Common::VitaMemoryTrace::TrackImage(std::move(texture), FSO::Common::VitaMemoryTrace::ImageKind::Hud);
#else
        return texture;
#endif
    }

    // For panel assets whose lifetime is exactly this cache's owner. Portrait
    // or other replaceable artwork uses Materialize directly or a cache owned
    // by that specific asset. This avoids stale pointer/address reuse.
    void Append(DrawList& list,const odh_host::OriginalPanelSprite& sprite) {
        const auto& src=sprite.source;
        const auto& dst=sprite.destination;
        if(!sprite.image || dst.width<=0 || dst.height<=0) return;
        Key key{sprite.image,src.x,src.y,src.width,src.height,dst.width,dst.height};
        auto found=Images.find(key);
        if(found==Images.end()) found=Images.emplace(key,Materialize(sprite)).first;
        list.Sprites.push_back({found->second,dst.x,dst.y});
    }
    void Append(DrawList& list,const odh_host::OriginalPanelSprites& sprites) {
        for(const auto& sprite:sprites) Append(list,sprite);
    }
};
}
#endif
