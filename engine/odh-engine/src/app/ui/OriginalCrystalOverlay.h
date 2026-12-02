/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#ifndef __3DS__
#include "app/Canvas.h"
#include "odh/raster.hpp"
#include <algorithm>
#include <cmath>

namespace simapp {
inline void ComposeCrystal(Canvas& canvas,const std::vector<float>& depth,const Rect& viewport,
        const odh::RasterFrame& layer,const std::array<uint32_t,2>& origin,float bias){
    const int left=std::max(0,viewport.X),top=std::max(0,viewport.Y);
    const int right=std::min(canvas.Width,viewport.Right()),bottom=std::min(canvas.Height,viewport.Bottom());
    if(left>=right || top>=bottom)return;
    // Clear samples have infinite depth and leave the scene visible.
    const int ox=viewport.X+int(origin[0]),oy=viewport.Y+int(origin[1]);
    const int endX=std::min(right,ox+int(layer.width)),endY=std::min(bottom,oy+int(layer.height));
    for(int y=std::max(top,oy);y<endY;++y)for(int x=std::max(left,ox);x<endX;++x){
        const auto local=size_t(y-oy)*layer.width+size_t(x-ox),target=size_t(y)*canvas.Width+x;
        const float crystalDepth=layer.depth[local]+bias;
        if(std::isfinite(crystalDepth) && crystalDepth<=depth[target]){
            const auto& p=layer.pixels[local];
            canvas.Px[target]=RGBA(p[0],p[1],p[2],p[3]);
        }
    }
}
}
#endif
