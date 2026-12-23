/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <SDL.h>
#include "neighborhood_presentation.hpp"
#include "SdlDvdBackdrop.h"
#include "odh/cursor.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <cstdint>
#include <map>
#include <memory>
#include <tuple>
#include <vector>
namespace odh::desktop {
// A logical 800x600 render target keeps sampler and letterbox behavior the
// same as the CPU canvas. Immutable map sprites share retained atlas pages.
class SdlNeighborhoodAtlas {
    using Texture=std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)>;
    using Pixel=std::array<std::uint8_t,4>;
    struct Page {
        Texture texture{nullptr,SDL_DestroyTexture};
        int x=0,y=0,row=0;
    };
    struct Entry {std::size_t page=0;SDL_Rect rect{};};
    // Texture identity and prepared sampling. Opacity is a draw property.
    using Key=std::tuple<std::uintptr_t,bool,int,int,int,int,int,int>;
    // TheSimsVita uses 2048-wide pages; a 800x600 wave frame would
    // monopolize an entire 1024-wide page. Limit this map atlas to two.
    static constexpr int pageSize=2048;
    static constexpr std::size_t maxPages=2;
    std::vector<Page> pages_;
    std::map<Key,Entry> entries_;
    Texture target_{nullptr,SDL_DestroyTexture},toolbar_{nullptr,SDL_DestroyTexture},popup_{nullptr,SDL_DestroyTexture},cursor_{nullptr,SDL_DestroyTexture};
    std::uint64_t generation_=0;
    int cursorWidth_=0,cursorHeight_=0;
    int popupWidth_=0,popupHeight_=0;
    const odh::CursorImage* cursorImage_=nullptr;
    std::vector<Pixel> toolbarPixels_,popupPixels_;
    bool failed_=false;

    static bool samePixels(const std::vector<Pixel>& a,const std::vector<Pixel>& b){
        return a.size()==b.size()&&(a.empty()||std::memcmp(a.data(),b.data(),a.size()*sizeof(Pixel))==0);
    }

    bool texture(SDL_Renderer* renderer,Texture& result,int w,int h,int access,SDL_BlendMode blend){
        result.reset(SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ABGR8888,access,w,h));
        return result && SDL_SetTextureBlendMode(result.get(),blend)==0 && SDL_SetTextureScaleMode(result.get(),SDL_ScaleModeNearest)==0;
    }
    bool addPage(SDL_Renderer* renderer){
        if(pages_.size()>=maxPages)return false;
        Page page;
        if(!texture(renderer,page.texture,pageSize,pageSize,SDL_TEXTUREACCESS_STATIC,SDL_BLENDMODE_BLEND))return false;
        pages_.push_back(std::move(page));return true;
    }
    bool place(SDL_Renderer* renderer,int w,int h,Entry& entry){
        if(w<=0||h<=0||w>pageSize||h>pageSize)return false;
        for(std::size_t i=0;i<=pages_.size();++i){
            if(i==pages_.size()&&!addPage(renderer))return false;
            auto& page=pages_[i];
            int x=page.x,y=page.y,row=page.row;
            if(x+w>pageSize){x=0;y+=row;row=0;}
            if(y+h>pageSize)continue;
            entry={i,{x,y,w,h}};page.x=x+w;page.y=y;page.row=std::max(row,h);return true;
        }
        return false;
    }
    const Entry* retain(SDL_Renderer* renderer,const Key& key,int w,int h,const Pixel* pixels){
        const auto found=entries_.find(key);if(found!=entries_.end())return &found->second;
        Entry entry;
        if(!place(renderer,w,h,entry)||SDL_UpdateTexture(pages_[entry.page].texture.get(),&entry.rect,pixels,w*sizeof(Pixel))!=0)return nullptr;
        return &entries_.emplace(key,entry).first->second;
    }
    const Entry* retainSprite(SDL_Renderer* renderer,const odh_host::NeighborhoodSceneSprite& sprite){
        const auto& b=sprite.box;
        const auto crop=sprite.source.value_or(odh::UiBitmapRect{});
        const auto address=reinterpret_cast<std::uintptr_t>(sprite.overlay?static_cast<const void*>(sprite.overlay):static_cast<const void*>(sprite.image));
        const Key key{address,sprite.overlay!=nullptr,b.width,b.height,crop.x,crop.y,crop.width,crop.height};
        if(const auto found=entries_.find(key);found!=entries_.end())return &found->second;
        if(b.width<=0||b.height<=0||b.width>pageSize||b.height>pageSize)return nullptr;
        const auto expanded=sprite.overlay?std::optional<odh::BitmapImage>(sprite.overlay->unpacked()):std::nullopt;
        const auto* image=expanded?&*expanded:sprite.image;
        if(!image||!image->width||!image->height||image->pixels.size()!=std::size_t(image->width)*image->height)return nullptr;
        const auto source=sprite.source.value_or(odh::UiBitmapRect{0,0,int(image->width),int(image->height)});
        if(source.x<0||source.y<0||source.width<=0||source.height<=0||
           std::int64_t(source.x)+source.width>image->width||std::int64_t(source.y)+source.height>image->height)return nullptr;
        std::vector<Pixel> pixels(std::size_t(b.width)*b.height);
        for(int y=0;y<b.height;++y)for(int x=0;x<b.width;++x){
            const auto sy=source.y+std::int64_t(y)*source.height/b.height;
            const auto sx=source.x+std::int64_t(x)*source.width/b.width;
            auto p=image->pixels[std::size_t(sy)*image->width+sx];
            if(p[0]==255&&p[1]==0&&p[2]==255)p={0,0,0,0};
            else if(image->bit_count!=32)p[3]=255;
            pixels[std::size_t(y)*b.width+x]=p;
        }
        return retain(renderer,key,b.width,b.height,pixels.data());
    }
    bool draw(SDL_Renderer* renderer,const Entry& entry,const SDL_Rect& dest,std::uint8_t opacity){
        auto* tex=pages_[entry.page].texture.get();
        return SDL_SetTextureAlphaMod(tex,opacity)==0 && SDL_RenderCopy(renderer,tex,&entry.rect,&dest)==0;
    }
    bool cursor(SDL_Renderer* renderer,const odh_host::NeighborhoodAtlasFrame& atlas,
            int px,int py,const odh::CursorImage* image){
        const auto& plan=atlas.scene;
        const auto& toolbar=atlas.toolbar;
        if(!image||px<0||py<0)return true;
        const auto n=std::size_t(image->width)*image->height;
        if(image->pixels.size()!=n||image->invert.size()!=n)return false;
        const int ox=px-image->hotspot_x,oy=py-image->hotspot_y;
        // The normal map Arrow.cur has no inverted pixels. As in the retained
        // renderer, move its texture without re-reading the underlying scene.
        if(std::none_of(image->invert.begin(),image->invert.end(),[](std::uint8_t p){return p!=0;})){
            if(cursorImage_!=image||!cursor_){
                if(!texture(renderer,cursor_,image->width,image->height,SDL_TEXTUREACCESS_STATIC,SDL_BLENDMODE_BLEND)||
                   SDL_UpdateTexture(cursor_.get(),nullptr,image->pixels.data(),image->width*sizeof(Pixel))!=0)return false;
                cursorImage_=image;cursorWidth_=image->width;cursorHeight_=image->height;
            }
            const SDL_Rect dest{ox,oy,int(image->width),int(image->height)};
            return SDL_RenderCopy(renderer,cursor_.get(),nullptr,&dest)==0;
        }
        const int x=std::max(0,ox),y=std::max(0,oy);
        const int w=std::min(int(plan.width),ox+int(image->width))-x,h=std::min(int(plan.height),oy+int(image->height))-y;
        if(w<=0||h<=0)return true;
        auto patch=plan.raster_region({x,y,w,h});
        for(int row=0;row<h;++row)for(int col=0;col<w;++col){
            auto& dest=patch.pixels[std::size_t(row)*w+col];
            if(y+row<int(toolbar.height))dest=toolbar.pixels[std::size_t(y+row)*toolbar.width+x+col];
            const auto* overlay=atlas.dialog?&*atlas.dialog:atlas.popup?&*atlas.popup:nullptr;
            if(overlay&&overlay->box.contains(x+col,y+row)){
                const auto& popup=*overlay;
                dest=popup.frame.pixels[std::size_t(y+row-popup.box.y)*popup.box.width+x+col-popup.box.x];
            }
            const auto at=std::size_t(y+row-oy)*image->width+x+col-ox;
            const auto& source=image->pixels[at];
            if(image->invert[at])for(int k=0;k<3;++k)dest[k]^=255;
            else if(source[3])dest=source;
        }
        if(cursorImage_||w!=cursorWidth_||h!=cursorHeight_||!cursor_){
            if(!texture(renderer,cursor_,w,h,SDL_TEXTUREACCESS_STREAMING,SDL_BLENDMODE_NONE))return false;
            cursorWidth_=w;cursorHeight_=h;
        }
        cursorImage_=nullptr;
        const SDL_Rect box{x,y,w,h};
        return SDL_UpdateTexture(cursor_.get(),nullptr,patch.pixels.data(),w*sizeof(Pixel))==0 &&
            SDL_RenderCopy(renderer,cursor_.get(),nullptr,&box)==0;
    }
public:
    struct Stages {double assets=0,patches=0,bind=0,sprites=0,cursor=0,resolve=0,screen=0;};
    const Stages& timings() const {return timings_;}
    void reset(){entries_.clear();pages_.clear();target_.reset();toolbar_.reset();popup_.reset();cursor_.reset();
        toolbarPixels_.clear();popupPixels_.clear();cursorImage_=nullptr;generation_=0;failed_=false;}
    bool Draw(SDL_Renderer* renderer,const odh_host::NeighborhoodAtlasFrame& atlas,
              const SDL_Rect& viewport,int cursorX,int cursorY,const odh::CursorImage* image,SDL_Texture* backdrop=nullptr){
        const auto& plan=atlas.scene;
        const auto& toolbar=atlas.toolbar;
        if(atlas.dialog&&atlas.popup)return false;
        const auto* overlay=atlas.dialog?&*atlas.dialog:atlas.popup?&*atlas.popup:nullptr;
        timings_={};
        const double scale=1000.0/double(SDL_GetPerformanceFrequency());
        const auto clock=[scale](){return double(SDL_GetPerformanceCounter())*scale;};
        double started=clock();
        if(atlas.generation!=generation_){reset();generation_=atlas.generation;}
        if(failed_||!SDL_RenderTargetSupported(renderer)||plan.width!=800||plan.height!=600||
           !plan.background||plan.background->size()!=800*600||toolbar.width!=800||toolbar.height!=52)return false;
        if(!target_&&(!texture(renderer,target_,800,600,SDL_TEXTUREACCESS_TARGET,SDL_BLENDMODE_NONE)||
                      !texture(renderer,toolbar_,800,52,SDL_TEXTUREACCESS_STREAMING,SDL_BLENDMODE_NONE))){failed_=true;return false;}
        const Key key{reinterpret_cast<std::uintptr_t>(plan.background),false,800,600,0,0,0,0};
        const auto* base=retain(renderer,key,800,600,plan.background->data());
        for(const auto& sprite:plan.warmSprites)if(!retainSprite(renderer,sprite)){failed_=true;return false;}
        if(!plan.warmSprites.empty())std::printf("[vita-map-atlas] prepared=%u pages=%u retained=%u\n",
            unsigned(plan.warmSprites.size()),unsigned(pages_.size()),unsigned(entries_.size()));
        std::vector<const Entry*> sprites;sprites.reserve(plan.sprites.size());
        for(const auto& sprite:plan.sprites)sprites.push_back(retainSprite(renderer,sprite));
        if(!base||std::find(sprites.begin(),sprites.end(),nullptr)!=sprites.end()){failed_=true;return false;}
        timings_.assets=clock()-started;started=clock();
        if(!samePixels(toolbarPixels_,toolbar.pixels)){
            if(SDL_UpdateTexture(toolbar_.get(),nullptr,toolbar.pixels.data(),800*sizeof(Pixel))!=0){failed_=true;return false;}
            toolbarPixels_=toolbar.pixels;
        }
        if(overlay){
            const auto& popup=*overlay;
            if(!popup_||popupWidth_!=popup.box.width||popupHeight_!=popup.box.height){
                if(!texture(renderer,popup_,popup.box.width,popup.box.height,SDL_TEXTUREACCESS_STREAMING,SDL_BLENDMODE_NONE)){failed_=true;return false;}
                popupWidth_=popup.box.width;popupHeight_=popup.box.height;
                popupPixels_.clear();
            }
            if(!samePixels(popupPixels_,popup.frame.pixels)){
                if(SDL_UpdateTexture(popup_.get(),nullptr,popup.frame.pixels.data(),popup.box.width*sizeof(Pixel))!=0){failed_=true;return false;}
                popupPixels_=popup.frame.pixels;
            }
        }
        timings_.patches=clock()-started;started=clock();
        if(SDL_SetRenderTarget(renderer,target_.get())!=0){failed_=true;return false;}
        struct RestoreTarget {
            SDL_Renderer* renderer;
            ~RestoreTarget(){if(renderer)SDL_SetRenderTarget(renderer,nullptr);}
        } restore{renderer};
        timings_.bind=clock()-started;started=clock();
        const SDL_Rect full{0,0,800,600};
        bool ok=draw(renderer,*base,full,255);
        for(std::size_t i=0;ok&&i<sprites.size();++i){
            const auto& sprite=plan.sprites[i];const auto& b=sprite.box;
            ok=draw(renderer,*sprites[i],{b.x,b.y,b.width,b.height},std::uint8_t(std::lround(std::clamp(sprite.opacity,0.f,1.f)*255)));
        }
        const SDL_Rect bar{0,0,800,52};
        ok=ok&&SDL_RenderCopy(renderer,toolbar_.get(),nullptr,&bar)==0;
        if(ok&&overlay){const auto& b=overlay->box;const SDL_Rect box{b.x,b.y,b.width,b.height};ok=SDL_RenderCopy(renderer,popup_.get(),nullptr,&box)==0;}
        timings_.sprites=clock()-started;started=clock();
        ok=ok&&cursor(renderer,atlas,cursorX,cursorY,image);
        timings_.cursor=clock()-started;started=clock();
        if(SDL_SetRenderTarget(renderer,nullptr)!=0)ok=false;
        else restore.renderer=nullptr;
        timings_.resolve=clock()-started;started=clock();
        if(ok)ok=SDL_RenderClear(renderer)==0&&DrawDvdBackdrop(renderer,backdrop,viewport)&&SDL_RenderCopy(renderer,target_.get(),nullptr,&viewport)==0;
        timings_.screen=clock()-started;
        failed_|=!ok;return ok;
    }
private:
    Stages timings_{};
};
}
