// SPDX-License-Identifier: MPL-2.0
// Current-provider sprite entry only: no legacy renderer/index implementation.
#include "catalog_object_thumbnail_core.hpp"
#include <limits>
namespace odh_host {
CatalogObjectThumbnailResult CatalogObjectThumbnail::compose_prepared(
        const std::vector<CatalogObjectThumbnailSprite>& sprites,std::uint8_t rotation){
    return compose_prepared(sprites,rotation,3);
}
CatalogObjectThumbnailResult CatalogObjectThumbnail::compose_prepared(
        const std::vector<CatalogObjectThumbnailSprite>& sprites,std::uint8_t rotation,std::uint8_t zoom){
    return compose_prepared(sprites,rotation,zoom,false);
}
CatalogObjectThumbnailResult CatalogObjectThumbnail::compose_prepared(
        const std::vector<CatalogObjectThumbnailSprite>& sprites,std::uint8_t rotation,std::uint8_t zoom,bool crop_to_layers){
    CatalogObjectThumbnailResult result;
    try {
        if(rotation>3||zoom<1||zoom>3||sprites.size()>4096)throw odh::FormatError("catalog thumbnail prepared input budget exceeded");
        constexpr std::int32_t side=1024;
        odh::WorldProjection camera;camera.width=camera.height=side;camera.rotation=rotation;camera.zoom=zoom;
        std::int32_t left=side,top=side,right=0,bottom=0;
        std::vector<odh::SpriteLayer> layers;
        std::uint64_t pixels=0;
        for(const auto& item:sprites){
            if(!item.frame||!item.owner_id||item.owner_id>64)throw odh::FormatError("catalog thumbnail unauthenticated layer");
            const auto& frame=*item.frame;
            pixels+=frame.pixels.size();
            if(pixels>4*1048576)throw odh::FormatError("catalog thumbnail prepared pixel budget exceeded");
            const auto pos=odh::place_sprite(camera,item.sprite,frame,item.tile_position);
            if(pos.x<0||pos.y<0||std::int64_t(pos.x)+frame.width>side||std::int64_t(pos.y)+frame.height>side)
                throw odh::FormatError("catalog thumbnail artwork exceeds isolated camera budget");
            layers.push_back({&frame,pos.x,pos.y,pos.back_depth,pos.front_depth_delta,pos.flip,item.owner_id});
            if(crop_to_layers&&frame.width&&frame.height){
                left=std::min(left,pos.x);top=std::min(top,pos.y);
                right=std::max(right,pos.x+frame.width);bottom=std::max(bottom,pos.y+frame.height);
            }
        }
        std::uint32_t width=side,height=side;
        if(crop_to_layers){
            // Place in the same virtual camera first. Translating every layer
            // by the same amount preserves source pixel coordinates and depth.
            // For empty layers still run the compositor's validation.
            width=std::uint32_t(std::max<std::int32_t>(1,right-left));
            height=std::uint32_t(std::max<std::int32_t>(1,bottom-top));
            for(auto& layer:layers){
                layer.x-=left;
                layer.y-=top;
            }
        }
        const auto count=std::size_t(width)*height;
        odh::RasterFrame base{width,height,std::vector<std::array<std::uint8_t,4>>(
            count,{0,0,0,255}),std::vector<float>(count,std::numeric_limits<float>::infinity())};
        odh::CompositorLimits limits;limits.pixels=4*1048576;
        result=catalog_thumbnail_detail::crop_thumbnail(odh::composite_sprites(base,layers,limits,true,true));
    }catch(const odh::FormatError& error){result.status=CatalogObjectThumbnailStatus::failed;result.detail=error.what();}
    return result;
}
}
