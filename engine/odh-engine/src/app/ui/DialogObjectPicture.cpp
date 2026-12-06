/* SPDX-License-Identifier: MPL-2.0 */
#include "app/ui/DialogObjectPicture.h"
#include "catalog_object_thumbnail.hpp"
#include "content/ContentManager.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/DGRP.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "files/formats/iff/chunks/SPR2.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace simapp::original {
namespace {
enum class ThumbnailLayers { Catalog, Help, ObjectDialog };

odh_host::CatalogObjectThumbnailResult BuildAuthoredThumbnail(std::uint32_t guid,std::uint8_t zoom,
        bool authoredFront,ThumbnailLayers layers,bool cropToLayers=false){
    odh_host::CatalogObjectThumbnailResult result;
    std::string source;
    std::size_t part_count=0,layer_count=0,frame_count=0;
    unsigned first_sprite=0,first_frame=0,first_width=0,first_height=0,first_flags=0;
    unsigned selected_chunk=0,master=0,view=0;int sub_index=0;
    const auto report=[&](){
        const char* status=result.status==odh_host::CatalogObjectThumbnailStatus::ready?"ready":
            result.status==odh_host::CatalogObjectThumbnailStatus::no_graphics?"no-graphics":"failed";
        std::fprintf(stderr,"catalog thumbnail guid=%08x source=%.180s objd=%u master=%u sub=%d view=%u/zoom%u parts=%zu layers=%zu frames=%zu first-spr2=%u:%u frame=%ux%u flags=%u status=%s image=%ux%u detail=%.240s\n",
            unsigned(guid),source.c_str(),selected_chunk,master,sub_index,view,unsigned(zoom),part_count,layer_count,frame_count,
            first_sprite,first_frame,first_width,first_height,first_flags,status,unsigned(result.image.width),
            unsigned(result.image.height),result.detail.c_str());
        return std::move(result);
    };
    try {
        namespace C=FSO::Files::Formats::IFF::Chunks;
        auto content=FSO::Content::Content::Get();
        if(!content||!content->WorldObjects)throw odh::FormatError("current object provider unavailable");
        auto& provider=*content->WorldObjects;
        auto selected=provider.Get(guid,true);
        if(!selected||!selected->OBJ||!selected->Resource||selected->OBJ->GUID!=guid)
            throw odh::FormatError("selected catalog definition unavailable from current provider");
        if(zoom<1||zoom>3)throw odh::FormatError("thumbnail zoom outside authored range");
        view=authoredFront?((unsigned(selected->OBJ->FrontDirection)+4)&7U):0;
        if(view&1U)throw odh::FormatError("thumbnail authored direction has no orthographic DGRP view");
        source=selected->Resource->Name;selected_chunk=selected->OBJ->ChunkID;
        master=selected->OBJ->MasterID;sub_index=selected->OBJ->SubIndex;
        std::vector<C::OBJD*> parts;
        const bool multi=selected->OBJ->MasterID&&selected->OBJ->SubIndex==-1;
        if(multi){
            for(auto part:selected->Resource->List<C::OBJD>())
                if(part->MasterID==selected->OBJ->MasterID&&part->SubIndex!=-1)parts.push_back(part);
        }else parts.push_back(selected->OBJ);
        part_count=parts.size();
        if(parts.empty()||parts.size()>64)throw odh::FormatError("catalog group part budget exceeded or empty");
        std::set<std::uint32_t> admitted;
        std::map<C::SPR2Frame*,std::shared_ptr<const odh::Spr2Frame>> frames;
        std::vector<odh_host::CatalogObjectThumbnailSprite> sprites;
        std::array<float,3> origin{};
        std::uint64_t decoded_pixels=0;
        const auto signed_byte=[](unsigned n){n&=255;return n<128?int(n):int(n)-256;};
        for(std::size_t n=0;n<parts.size();++n){
            auto part=parts[n];auto resolved=provider.Get(part->GUID,true);
            if(!admitted.insert(part->GUID).second||!resolved||resolved->OBJ!=part||resolved->Resource!=selected->Resource)
                throw odh::FormatError("catalog group part differs from current provider selection");
            const unsigned bits=std::uint16_t(part->SubIndex);
            std::array<float,3> position{float(signed_byte(bits>>8)),float(signed_byte(bits)),float(signed_byte(part->LevelOffset))*2.95f};
            if(!n)origin=position;
            for(unsigned axis=0;axis<3;++axis)position[axis]-=origin[axis];
            // Picture-dialog drawing (DVD 004E59FE → 0043856D) passes
            // OBJD.ThumbnailGraphic as an offset, separate from the live graphic.
            const auto thumbnail=selected->OBJ->ThumbnailGraphic;
            const auto offset=layers==ThumbnailLayers::ObjectDialog&&thumbnail<part->NumGraphics?thumbnail:0;
            if(unsigned(part->BaseGraphicID)+offset>UINT16_MAX)
                throw odh::FormatError("thumbnail DGRP index is out of range");
            auto group=resolved->Resource->Get<C::DGRP>(std::uint16_t(part->BaseGraphicID+offset));
            if(!group){if(!part->BaseGraphicID||!part->NumGraphics)continue;throw odh::FormatError("catalog initial DGRP unavailable");}
            if(!group->ChunkParent)throw odh::FormatError("catalog DGRP has no authenticated resource owner");
            // Help and dialog art draw the complete authored group. The layered
            // catalog opening graphic excludes live-only dynamic sprites.
            auto image=group->GetImage(1,zoom,view/2);
            if(!image)throw odh::FormatError("catalog initial DGRP view unavailable");
            for(const auto& layer:image->Sprites){
                if(layers==ThumbnailLayers::Catalog&&layer.SpriteID>=part->DynamicSpriteBaseId&&
                   layer.SpriteID<std::uint32_t(part->DynamicSpriteBaseId)+part->NumDynamicSprites)continue;
                if(sprites.size()>=4096||layer.SpriteID>65535)throw odh::FormatError("catalog sprite layer budget exceeded");
                auto sprite=group->ChunkParent->Get<C::SPR2>(std::uint16_t(layer.SpriteID));
                if(!sprite||layer.SpriteFrameIndex>=sprite->Frames.size())throw odh::FormatError("catalog SPR2 frame unavailable");
                auto native=sprite->Frames[layer.SpriteFrameIndex].get();
                if(!native)throw odh::FormatError("catalog SPR2 frame unavailable");
                auto cached=frames.find(native);
                if(cached==frames.end()){
                    // Check only unique frames against the remaining budget;
                    // another layer can reuse a frame even when it is exhausted.
                    const auto remaining=2*1048576-decoded_pixels;
                    constexpr std::size_t max_encoded=2*1048576*8+2048*16+16;
                    native->DecodeIfRequiredBounded(2048,remaining,max_encoded);
                    if(!native->Width||!native->Height)continue;
                    const auto count=std::uint64_t(native->Width)*native->Height;
                    decoded_pixels+=count;
                    if((native->Flags&3U)!=3U||(native->Flags&~7U)||native->ZBufferData.size()!=count||
                       (!native->PixelData.empty()?native->PixelData.size()!=count:
                        (!native->PalColors||native->PalData.size()!=count||native->AlphaData.size()!=count)))
                        throw odh::FormatError("catalog SPR2 pixel/depth data unavailable");
                    auto frame=std::make_shared<odh::Spr2Frame>();
                    frame->flags=native->Flags;frame->width=std::uint16_t(native->Width);frame->height=std::uint16_t(native->Height);
                    frame->z=native->ZBufferData;frame->pixels.reserve(std::size_t(count));
                    for(std::size_t i=0;i<count;++i){const auto color=native->ColorAt(i);frame->pixels.push_back({color.R,color.G,color.B,color.A});}
                    cached=frames.emplace(native,std::move(frame)).first;
                    frame_count=frames.size();
                    if(frame_count==1){first_sprite=layer.SpriteID;first_frame=layer.SpriteFrameIndex;
                        first_width=native->Width;first_height=native->Height;first_flags=native->Flags;}
                }
                odh::DgrpSprite drawing{};drawing.sprite_id=layer.SpriteID;drawing.frame=layer.SpriteFrameIndex;
                drawing.flags=std::uint32_t(layer.Flags);
                if(!std::isfinite(layer.SpriteOffset.X)||!std::isfinite(layer.SpriteOffset.Y)||
                   double(layer.SpriteOffset.X)<INT32_MIN||double(layer.SpriteOffset.X)>INT32_MAX||
                   double(layer.SpriteOffset.Y)<INT32_MIN||double(layer.SpriteOffset.Y)>INT32_MAX)
                    throw odh::FormatError("catalog sprite offset invalid");
                drawing.x=std::int32_t(layer.SpriteOffset.X);drawing.y=std::int32_t(layer.SpriteOffset.Y);
                const float offsets[]{layer.ObjectOffset.X,layer.ObjectOffset.Y,layer.ObjectOffset.Z};
                for(unsigned axis=0;axis<3;++axis)std::memcpy(&drawing.object_offset_bits[axis],&offsets[axis],sizeof(float));
                sprites.push_back({cached->second,drawing,position,std::uint16_t(n+1)});
                layer_count=sprites.size();
            }
        }
        result=odh_host::CatalogObjectThumbnail::compose_prepared(sprites,std::uint8_t(view/2),zoom,cropToLayers);
        return report();
    }catch(const std::exception& error){result.status=odh_host::CatalogObjectThumbnailStatus::failed;result.detail=error.what();return report();}
}

template<class Render>
odh_host::CatalogObjectThumbnailResult FitAuthoredThumbnail(int width, int height, Render render) {
    for (std::uint8_t zoom = 3; ; --zoom) {
        auto result = render(zoom);
        if (result.status != odh_host::CatalogObjectThumbnailStatus::ready || zoom == 1 ||
            ((width - int(result.image.width)) / 2 > 2 && (height - int(result.image.height)) / 2 > 2))
            return result;
    }
}

} // namespace

odh_host::CatalogObjectThumbnailResult BuildCatalogSelectionPicture(std::uint32_t guid, bool compact){
    return BuildAuthoredThumbnail(guid,3,false,ThumbnailLayers::Catalog,compact);
}

odh_host::CatalogObjectThumbnailResult BuildCatalogObjectThumbnail(std::uint32_t guid,bool compact){
    // The catalog renders the object on a larger surface before reducing it
    // to its grid cell. Fitting directly to the cell would select a tiny sprite.
    return FitAuthoredThumbnail(200, 200, [guid,compact](std::uint8_t zoom) {
        return BuildAuthoredThumbnail(guid, zoom, true, ThumbnailLayers::Catalog,compact);
    });
}
odh_host::CatalogObjectThumbnailResult BuildHelpObjectThumbnail(std::uint32_t guid, bool desktop){
    // DVD0050fcbb has nominal168x127 picture slots;0043856d tests authored
    // zoom3→2→1 and requires >2px on each side. Never resize a near bitmap.
    return FitAuthoredThumbnail(168, 127, [guid,desktop](std::uint8_t zoom) {
        return BuildAuthoredThumbnail(guid, zoom, true, ThumbnailLayers::Help, !desktop);
    });
}
Canvas BuildDialogObjectPicture(std::uint32_t guid,bool desktop){
    // The DVD picture well starts 21px from the panel edge and centers the
    // authored sprite at 81px, leaving a 120px canvas for the picture.
    constexpr int side=120;
    constexpr int center=side/2;
    auto thumbnail=FitAuthoredThumbnail(side,side,[guid,desktop](std::uint8_t zoom){
        return BuildAuthoredThumbnail(guid,zoom,true,ThumbnailLayers::ObjectDialog,!desktop);
    });
    if(thumbnail.status!=odh_host::CatalogObjectThumbnailStatus::ready)return {};
    const auto& image=thumbnail.image;
    Canvas picture(side,side);
    std::fill(picture.Px.begin(),picture.Px.end(),0);
    const Rect placement(center-int(image.width)/2,center-int(image.height)/2,int(image.width),int(image.height));
    const int left=std::max(0,placement.X),right=std::min(side,placement.Right());
    const int top=std::max(0,placement.Y),bottom=std::min(side,placement.Bottom());
    for(int y=top;y<bottom;++y){
        const auto* row=image.pixels.data()+std::size_t(y-placement.Y)*image.width+left-placement.X;
        auto* target=picture.Px.data()+std::size_t(y)*side+left;
        for(int x=left;x<right;++x){
            const auto& pixel=*row++;
            *target++=RGBA(pixel[0],pixel[1],pixel[2],pixel[3]);
        }
    }
    return picture;
}
} // namespace simapp::original
