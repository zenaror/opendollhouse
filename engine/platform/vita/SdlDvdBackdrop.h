/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <SDL.h>
#include "original_ui_art.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>
namespace odh::desktop {
using DvdBackdropTexture = std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)>;
// The DVD's 1024x768 largeback has the 800x600 screen at (112,84).
// Keep its two authored side areas only; the central canvas is independent.
inline DvdBackdropTexture CreateDvdBackdrop(SDL_Renderer* renderer,const std::filesystem::path& data) {
    odh_host::OriginalUiArt art(data,{"Downtown/largeback.bmp"});
    const auto* image=art.find("Downtown/largeback.bmp");
    constexpr int side = 112, height = 600, width = 2*side;
    if (!image || image->width!=1024 || image->height!=768 || image->pixels.size()!=1024*768)
        return {nullptr,SDL_DestroyTexture};
    std::vector<std::array<uint8_t,4>> pixels(width*height);
    for (int y=0;y<height;++y) {
        const auto* row=image->pixels.data()+size_t(y+84)*1024;
        std::copy_n(row,side,pixels.data()+size_t(y)*width);
        std::copy_n(row+912,side,pixels.data()+size_t(y)*width+side);
        for(int x=0;x<width;++x)pixels[size_t(y)*width+x][3]=255;
    }
    DvdBackdropTexture texture(SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ABGR8888,SDL_TEXTUREACCESS_STATIC,width,height),SDL_DestroyTexture);
    if (!texture || SDL_SetTextureBlendMode(texture.get(),SDL_BLENDMODE_NONE)!=0 ||
        SDL_SetTextureScaleMode(texture.get(),SDL_ScaleModeNearest)!=0 ||
        SDL_UpdateTexture(texture.get(),nullptr,pixels.data(),width*4)!=0) return {nullptr,SDL_DestroyTexture};
    return texture;
}
inline bool DrawDvdBackdrop(SDL_Renderer* renderer,SDL_Texture* texture,const SDL_Rect& canvas) {
    if (!texture || canvas.x<=0 || canvas.h<=0) return true;
    int width=0,height=0;
    if(SDL_GetRendererOutputSize(renderer,&width,&height)!=0)return false;
    const int right=canvas.x+canvas.w;
    const SDL_Rect sourceLeft{0,0,112,600},sourceRight{112,0,112,600};
    const SDL_Rect left{0,canvas.y,canvas.x,canvas.h},rightSide{right,canvas.y,width-right,canvas.h};
    return SDL_RenderCopy(renderer,texture,&sourceLeft,&left)==0 &&
        (rightSide.w<=0 || SDL_RenderCopy(renderer,texture,&sourceRight,&rightSide)==0);
}
}
