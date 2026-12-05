// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "app/Canvas.h"
#include "odh/ui_bitmap.hpp"

namespace simapp::cas {

// BMP2002 contains the 35×41 interiors of three normal 45px F1 frames.
inline void ComposeSavedFaces(const odh::BitmapImage& head, const odh::BitmapImage* people, Canvas& out) {
    if (head.width != 35 || head.height != 41)
        throw odh::FormatError("Expected a 35x41 HUD portrait");
    odh::RasterFrame frame{};
    frame.width = frame.height = 45;
    frame.pixels.assign(45*45,{0,0,80,255});
    if (people) {
        if (!people->width || people->width % 4) throw odh::FormatError("Invalid PeopleTemplate strip");
        odh::blit_color_keyed_bitmap(frame,*people,{0,0,45,45},
            odh::UiBitmapRect{0,0,int(people->width/4),int(people->height)},{255,0,255});
    }
    odh::blit_color_keyed_bitmap(frame,head,{5,2,35,41},std::nullopt,{255,0,255});
    out.Resize(105,41);
    for (int y=0; y<41; ++y) for (int x=0; x<35; ++x) {
        const auto& p = frame.pixels[size_t(y+2)*45+x+5];
        for (int i=0; i<3; ++i) out.Px[size_t(y)*105+i*35+x]=RGBA(p[0],p[1],p[2],p[3]);
    }
}
}
