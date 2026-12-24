#include "odh/neighborhood_tutorial_arrow.hpp"
#include "original_win_button.hpp"
// SPDX-License-Identifier: MPL-2.0
// Presentation moved from neighborhood_screen.cpp; no LinuxWindow or player store.
#include "neighborhood_presentation.hpp"
#include "original_ui_art.hpp"
#include "linux_text_renderer.hpp"
#if defined(__vita__)
#include "../engine/odh-engine/src/common/VitaLotTrace.h"
#endif
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <iostream>
namespace odh_host {
void ui_image(odh::RasterFrame& frame,const OriginalUiArt* art,const char* key,odh::UiBitmapRect box,unsigned states,unsigned state){
    const auto* image=art?art->find(key):nullptr;
    if(!image)return;
    if(!states||state>=states||image->width%states)throw odh::FormatError("invalid original neighborhood button strip");
    if(states==4&&original_win_button_key(key)&&draw_original_win_button(frame,*image,box,state))return;
    const int span=static_cast<int>(image->width/states);
    odh::blit_color_keyed_bitmap(frame,*image,box,odh::UiBitmapRect{static_cast<int>(state)*span,0,span,
        static_cast<int>(image->height)},{255,0,255});
}
#ifdef ODH_HAVE_LINUX_TEXT_RENDERER
void ui_caption(odh::RasterFrame& frame,odh::UiBitmapRect box,const std::string& label,std::uint8_t language){
    TextOverlayStyle style;style.x=box.x;style.y=box.y;style.width=box.width;style.height=box.height;
    style.font_size_px=13;style.padding=1;style.centered=true;style.background={0,0,0,0};
    (void)draw_text_overlay(frame,label,language,style);
}
#endif
// Optional artwork is checked per control: a partial archive may contain the
// banner while missing an individual button. Always paint its real hit area.
void ui_button(odh::RasterFrame& frame,const OriginalUiArt* art,const char* key,odh::UiBitmapRect box,
        unsigned state,const std::string& caption,std::uint8_t language,bool always_caption){
    const bool installed=art&&art->find(key);
    if(installed)ui_image(frame,art,key,box,4,state);
    else{
        const std::array<std::uint8_t,4> fill=state==3?std::array<std::uint8_t,4>{48,48,63,255}:
            std::array<std::uint8_t,4>{20,48,96,255};
        for(int y=box.y;y<box.y+box.height;++y)for(int x=box.x;x<box.x+box.width;++x){
            const bool edge=x==box.x||x==box.x+box.width-1||y==box.y||y==box.y+box.height-1;
            frame.pixels[std::size_t(y)*frame.width+x]=edge?std::array<std::uint8_t,4>{135,150,167,255}:fill;
        }
    }
#ifdef ODH_HAVE_LINUX_TEXT_RENDERER
    if(!installed||always_caption)ui_caption(frame,box,caption,language);
#else
    (void)caption;(void)language;(void)always_caption;
#endif
}
void prepare_neighborhood_presentation(PreparedNeighborhoodMap& map,const odh::BitmapImage& image){
    std::stable_sort(map.markers.begin(),map.markers.end(),[](const auto& a,const auto& b){return a.location.y<b.location.y;});
    const auto depth=[&](uint16_t house){auto marker=std::find_if(map.markers.begin(),map.markers.end(),[&](const auto& m){return m.location.house==house;});return marker==map.markers.end()?0:marker->location.y;};
    std::stable_sort(map.houses.begin(),map.houses.end(),[&](const auto& a,const auto& b){return depth(a.house)<depth(b.house);});
    std::map<std::uint16_t, odh::UiBitmapRect> artwork_hits;
    for (const auto& house : map.houses) artwork_hits.emplace(house.house, house.hit);
    std::vector<odh::NeighborhoodMarker> fallback;
    std::vector<PreparedNeighborhoodMap::LotHit> lot_hits;
    lot_hits.reserve(map.markers.size());
    const auto radius = std::int64_t{6} * map.marker_scale;
    for (const auto& marker : map.markers) {
        const auto& location = marker.location;
        const auto art = artwork_hits.find(location.house);
        if (art != artwork_hits.end()) {
            lot_hits.push_back({location.house, art->second});
            continue;
        }
        if (marker.file_exists) fallback.push_back(marker);
        const auto left = std::max<std::int64_t>(0, location.x - radius);
        const auto top = std::max<std::int64_t>(0, location.y - radius);
        const auto right = std::min<std::int64_t>(800, location.x + radius + 1);
        const auto bottom = std::min<std::int64_t>(600, location.y + radius + 1);
        if (left < right && top < bottom) {
            lot_hits.push_back({location.house, {int(left), int(top), int(right-left), int(bottom-top)}});
        } else lot_hits.push_back({location.house,{}});
    }
    map.frame=odh::draw_neighborhood_map(image,fallback,map.marker_scale);
    map.background=map.frame.pixels;
    draw_map_houses(map.frame,map,std::nullopt);
    map.lot_hits = std::move(lot_hits);
}
namespace {
void fade_keyed(odh::RasterFrame& frame,const odh::BitmapImage& image,odh::UiBitmapRect box,float opacity){
    if(opacity<=0)return;
    if(opacity>=1){odh::blit_color_keyed_bitmap(frame,image,box,std::nullopt,{255,0,255});return;}
    auto faded=image;faded.bit_count=32;const auto alpha=unsigned(std::lround(opacity*255));
    for(auto& pixel:faded.pixels)pixel[3]=uint8_t((unsigned(pixel[3])*alpha+127)/255);
    odh::blit_color_keyed_bitmap(frame,faded,box,std::nullopt,{255,0,255});
}
}

namespace {
// Ambient map life, measured from the original (Sims.exe + captures): Studio Town
// traffic, the Magic Town balloon and mist, and the Nessie sprites.
constexpr double kPi=3.14159265358979323846;
const odh::BitmapImage* ambient_art(const OriginalUiArt* art,const std::string& key){return art?art->find(key):nullptr;}
void ambient_blit(odh::RasterFrame& frame,const odh::BitmapImage& image,int x,int y,float opacity=1,float scale=1){
    fade_keyed(frame,image,{x,y,int(image.width*scale),int(image.height*scale)},opacity);
}
// Distance travelled by a stop-and-go lane at time t (seconds).
double lane_travel(double t,double period,double moving,double vmax){
    t=std::max(0.0,t);
    const double n=std::floor(t/period),tau=t-n*period;
    const double per=vmax*moving/2;
    const double part=tau<=moving?vmax*(tau/2-moving/(4*kPi)*std::sin(2*kPi*tau/moving)):per;
    return n*per+part;
}
template<typename Paint>
void visit_studio_traffic(const OriginalUiArt* art,double time_ms,Paint paint){
    struct Lane{int c;bool leftward;double spacing,period,moving,vmax,phase;};
    static constexpr Lane lanes[]{
        {738,true,38,6.0,2.4,40,0.0},{750,true,45,7.0,2.6,38,1.7},{762,true,45,5.5,2.2,42,3.1},
        {786,false,75,6.5,2.5,40,0.9},{798,false,95,7.5,2.6,38,2.3},{810,false,125,5.0,2.2,42,4.0}};
    struct Car{int x,y;const odh::BitmapImage* image;};
    std::vector<Car> cars;
    const double t=time_ms/1000.0;
    unsigned lane_index=0;
    for(const auto& lane:lanes){
        const int high=830,low=3*(lane.c-600)-30;
        const double length=double(high-low);
        const int count=std::max(1,int(length/lane.spacing));
        for(int j=0;j<count;++j){
            const double delay=(count-1-j)*0.4;
            const double p=std::fmod(j*lane.spacing+lane_travel(t+lane.phase-delay,lane.period,lane.moving,lane.vmax),length);
            const int x=lane.leftward?high-int(p):low+int(p);
            const unsigned hash=(lane_index*131u+unsigned(j))*2654435761u;
            const unsigned type=(hash>>16)%9;
            const auto* image=ambient_art(art,"Studiotown/Nhood_superstar_car"+std::to_string(type*2+(lane.leftward?0:1))+".bmp");
            if(image)cars.push_back({x,lane.c-x/3,image});
        }
        ++lane_index;
    }
    std::sort(cars.begin(),cars.end(),[](const Car& a,const Car& b){return a.y<b.y;});
    for(const auto& car:cars){
        if(car.y<52)continue;
        paint(*car.image,car.x,car.y,1.f,1.f);
    }
}
template<typename Paint>
void visit_magic_town_sky(const OriginalUiArt* art,double time_ms,Paint paint){
    const double t=time_ms/1000.0;
    if(const auto* shadow=ambient_art(art,"Magicland/Nhood_balloon_shadow.tga")){
        const double p=std::fmod(t/61.0,1.0),a=2*kPi*p;
        paint(*shadow,int(428-198*std::sin(a))-29+4,int(318+100*std::cos(a))-17+30,0.6f,1.f);
    }
    {
        const double p=std::fmod(t/61.0,1.0),a=2*kPi*p;
        const int sprite=int(std::floor(8+16*p+0.4))%16+1;
        if(const auto* balloon=ambient_art(art,"Magicland/Nhood_balloon"+std::to_string(sprite)+".bmp"))
            paint(*balloon,int(428-198*std::sin(a))-29,int(318+100*std::cos(a))-17,1.f,1.f);
    }
    static constexpr const char* mists[]{"A","B","C"};
    static constexpr int origins[3][2]{{20,50},{160,90},{250,50}};
    for(int i=0;i<3;++i){
        const auto* mist=ambient_art(art,std::string("Magicland/DScreen_mist")+mists[i]+".tga");
        if(!mist)continue;
        const double cycle=std::fmod(t/18.0+i/3.0,1.0);
        const double s=std::sin(kPi*cycle);
        const float opacity=float(0.8*s*s);
        paint(*mist,origins[i][0]+int(t*5.0+i*40)%90-45,origins[i][1]-int(t*2.0+i*20)%40+20,opacity,1.8f);
    }
}
// The DVD uses separate origins and endpoints for the Unleashed map
// (55c425, 55dff8), Downtown (54caf3, 54d6c9) and Vacation (56b968, 56c579).
// The expanded residential map keeps the neighbourhood's logical mode 1.
template<typename Paint>
void visit_nessie(const PreparedNeighborhoodMap& map,double time_ms,Paint paint){
    constexpr double tick_ms=250,first_ms=150000,period_ms=240000;
    if(map.nessie_frames.size()!=3 || time_ms<first_ms)return;
    struct Route { int x,y,steps; };
    Route route;
    if(map.visual_mode==4)route={118,519,29};
    else if(map.mode==2)route={531,438,93};
    else if(map.mode==3)route={200,530,16};
    else return;

    const double since=std::fmod(time_ms-first_ms,period_ms);
    const int tick=int(since/tick_ms);
    if(tick>=route.steps+5)return;
    const int moves=std::clamp(tick-2,0,route.steps);
    const int frame=std::min({tick,2,route.steps+4-tick});
    paint(map.nessie_frames[std::size_t(frame)],route.x-2*moves,route.y+moves,1.f);
}
}
NeighborhoodOverlay::NeighborhoodOverlay(odh::BitmapImage image):image_(std::move(image)){
    // Other images retain the checked general compositor.
    if(image_.bit_count==32 || image_.width>800 || image_.height>600 ||
       !image_.width || !image_.height ||
       image_.pixels.size()!=std::size_t(image_.width)*image_.height)return;
    std::vector<Run> runs;
    std::size_t count=0;
    for(unsigned y=0;y<image_.height;++y){
        const auto* row=image_.pixels.data()+std::size_t(y)*image_.width;
        unsigned start=0;
        for(unsigned x=0;x<=image_.width;++x){
            if(x<image_.width && !(row[x][0]==255 && row[x][1]==0 && row[x][2]==255)){
                if(row[x][3]!=255)return; // Preserve the source's authored fade.
                continue;
            }
            if(x>start){
                if(runs.size()==4096)return;
                runs.push_back({int(start),int(y),int(x-start)});
                count+=x-start;
            }
            start=x+1;
        }
    }
    decltype(image_.pixels) visible;
    visible.reserve(count);
    for(const auto& run:runs){
        const auto first=image_.pixels.begin()+std::size_t(run.y)*image_.width+run.x;
        visible.insert(visible.end(),first,first+run.length);
    }
    runs_=std::move(runs);
    image_.pixels=std::move(visible);
    packed_=true;
}

void NeighborhoodOverlay::draw(odh::RasterFrame& target,int x,int y,float opacity) const{
    if(!packed_){
        fade_keyed(target,image_,{x,y,int(image_.width),int(image_.height)},opacity);
        return;
    }
    if(!target.width || !target.height ||
       std::uint64_t(target.width)*target.height!=target.pixels.size())
        throw odh::FormatError("UI bitmap destination frame is malformed");
    const unsigned alpha=unsigned(std::lround(std::clamp(opacity,0.0f,1.0f)*255));
    if(!alpha)return;
    std::size_t offset=0;
    for(const auto& run:runs_){
        const auto* source=image_.pixels.data()+offset;
        offset+=run.length;
        const std::int64_t left=std::int64_t(x)+run.x, row=std::int64_t(y)+run.y;
        if(row<0 || row>=target.height)continue;
        const auto begin=std::max<std::int64_t>(0,left);
        const auto end=std::min<std::int64_t>(target.width,left+run.length);
        if(end<=begin)continue;
        source+=begin-left;
        auto* dest=target.pixels.data()+std::size_t(row)*target.width+begin;
        if(alpha==255)std::copy_n(source,end-begin,dest);
        else for(auto i=begin;i<end;++i,++source,++dest){
            for(unsigned channel=0;channel<3;++channel)
                (*dest)[channel]=std::uint8_t(((*source)[channel]*alpha+(*dest)[channel]*(255-alpha)+127)/255);
            (*dest)[3]=255;
        }
    }
}
odh::BitmapImage NeighborhoodOverlay::unpacked() const {
    if(!packed_)return image_;
    odh::BitmapImage result{image_.width,image_.height,32,true,{},0};
    result.pixels.assign(std::size_t(image_.width)*image_.height,{0,0,0,0});
    std::size_t offset=0;
    for(const auto& run:runs_){
        std::copy_n(image_.pixels.data()+offset,run.length,
            result.pixels.data()+std::size_t(run.y)*image_.width+run.x);
        offset+=run.length;
    }
    return result;
}

odh::RasterFrame NeighborhoodScenePlan::raster_region(odh::UiBitmapRect crop) const {
    if(!background || !width || !height || crop.x<0 || crop.y<0 || crop.width<=0 || crop.height<=0 ||
       std::int64_t(crop.x)+crop.width>width || std::int64_t(crop.y)+crop.height>height ||
       background->size()!=std::size_t(width)*height)
        throw odh::FormatError("invalid map scene crop");
    odh::RasterFrame frame{};
    frame.width=unsigned(crop.width);frame.height=unsigned(crop.height);
    frame.pixels.resize(std::size_t(frame.width)*frame.height);
    for(int row=0;row<crop.height;++row)
        std::copy_n(background->data()+std::size_t(crop.y+row)*width+crop.x,crop.width,
                    frame.pixels.data()+std::size_t(row)*frame.width);
    for(const auto& sprite:sprites){
        auto box=sprite.box;box.x-=crop.x;box.y-=crop.y;
        if(box.x>=crop.width || box.y>=crop.height || std::int64_t(box.x)+box.width<=0 ||
           std::int64_t(box.y)+box.height<=0 || sprite.opacity<=0)continue;
        if(sprite.overlay)sprite.overlay->draw(frame,box.x,box.y,sprite.opacity);
        else if(sprite.source)odh::blit_color_keyed_bitmap(frame,*sprite.image,box,sprite.source,{255,0,255});
        else if(sprite.image)fade_keyed(frame,*sprite.image,box,sprite.opacity);
    }
    return frame;
}
namespace {
template<typename Overlay,typename Bitmap>
void visit_scene_overlays(const PreparedNeighborhoodMap& map,const OriginalUiArt* art,double time_ms,
        Overlay overlay,Bitmap bitmap){
    for(const auto& animation:map.animations){
        const auto count=animation.frames.size();if(!count||!animation.frame_ms)continue;
        const auto total=animation.pulsates&&count>1?count*2-2:count;
        const auto cycle=std::fmod(time_ms/double(animation.frame_ms),double(total));
        const auto step=size_t(cycle);
        const auto index=[&](size_t n){n%=total;return n<count?n:total-n;};
        overlay(animation.frames[index(step)],animation.x,animation.y,1.f);
        overlay(animation.frames[index(step+1)],animation.x,animation.y,float(cycle-step));
    }
    visit_nessie(map,time_ms,overlay);
    if(map.mode==5)visit_studio_traffic(art,time_ms,bitmap);
    for(const auto& image:map.foreground)overlay(image,0,0,1.f);
    if(map.mode==7)visit_magic_town_sky(art,time_ms,bitmap);
}
float house_openness(const NeighborhoodHouseArt& house, std::optional<std::uint16_t> hovered,
                     const std::map<std::uint16_t,float>* roof_openness) {
    if (!house.open) return 0;
    if (!roof_openness) return hovered == house.house ? 1.0f : 0.0f;
    const auto state = roof_openness->find(house.house);
    return state == roof_openness->end() ? 0.0f : state->second;
}

void draw_map_house(odh::RasterFrame& frame,const NeighborhoodHouseArt& house,float amount,int left,int top) {
    const auto shift = [left,top](odh::UiBitmapRect box) {
        box.x -= left;
        box.y -= top;
        return box;
    };
    if (amount > 0) odh::blit_color_keyed_bitmap(frame,*house.open,shift(house.open_box),std::nullopt,{255,0,255});
    if (amount >= 1) return;
    if (amount <= 0) {
        odh::blit_color_keyed_bitmap(frame,house.closed,shift(house.closed_box),std::nullopt,{255,0,255});
        return;
    }
    fade_keyed(frame,house.closed,shift(house.closed_box),1-amount);
}

// The prepared map already contains the complete closed-house layer. Restore
// only the region that differs in an opening or closing roof, then replay each
// overlapping house in the original paint order. The scratch frame preserves
// the sampling and blending rules of the full renderer at clipped edges.
void redraw_house_region(odh::RasterFrame& frame,odh::RasterFrame& scratch,
                         const PreparedNeighborhoodMap& map,std::optional<std::uint16_t> hovered,
                         const std::map<std::uint16_t,float>* roofs) {
    const int width = int(frame.width), height = int(frame.height);
    int left = width, top = height, right = 0, bottom = 0;
    const auto extend = [&](odh::UiBitmapRect box) {
        if (box.width <= 0 || box.height <= 0) return;
        left = std::min(left,std::clamp(box.x,0,width));
        top = std::min(top,std::clamp(box.y,0,height));
        right = std::max(right,int(std::clamp<std::int64_t>(std::int64_t(box.x)+box.width,0,width)));
        bottom = std::max(bottom,int(std::clamp<std::int64_t>(std::int64_t(box.y)+box.height,0,height)));
    };
    for (const auto& house : map.houses) {
        if (house_openness(house,hovered,roofs) <= 0) continue;
        extend(house.closed_box);
        extend(house.open_box);
    }
    if (left >= right || top >= bottom) return;
    scratch.width = unsigned(right-left);
    scratch.height = unsigned(bottom-top);
    scratch.pixels.resize(size_t(scratch.width)*scratch.height);
    for (int y=top; y<bottom; ++y) {
        std::copy_n(map.background.data()+size_t(y)*frame.width+left,scratch.width,
                    scratch.pixels.data()+size_t(y-top)*scratch.width);
    }
    const auto intersects = [&](odh::UiBitmapRect box) {
        return box.width > 0 && box.height > 0 &&
            std::int64_t(box.x)+box.width > left && box.x < right &&
            std::int64_t(box.y)+box.height > top && box.y < bottom;
    };
    for (const auto& house : map.houses) {
        const float amount = house_openness(house,hovered,roofs);
        if (!intersects(house.closed_box) && (amount <= 0 || !intersects(house.open_box))) continue;
        draw_map_house(scratch,house,amount,left,top);
    }
    for (int y=top; y<bottom; ++y) {
        std::copy_n(scratch.pixels.data()+size_t(y-top)*scratch.width,scratch.width,
                    frame.pixels.data()+size_t(y)*frame.width+left);
    }
#if defined(__vita__)
    namespace trace = FSO::Common::VitaLotTrace;
    if (trace::Enabled) trace::Map.HouseRegionPixels += std::uint64_t(scratch.width)*scratch.height;
#endif
}
}
void draw_map_houses(odh::RasterFrame& frame,const PreparedNeighborhoodMap& map,std::optional<std::uint16_t> hovered,
                     const std::map<std::uint16_t,float>* roof_openness) {
    for (const auto& house : map.houses)
        draw_map_house(frame,house,house_openness(house,hovered,roof_openness),0,0);
}
void NeighborhoodMapPresentation::advance(const PreparedNeighborhoodMap& map,double elapsed_ms){
    if(!std::isfinite(elapsed_ms)||elapsed_ms<0)return;
    constexpr double roof_fade_ms = 300.0;
    time_ms+=elapsed_ms;
    const auto hovered=pointer&&(*pointer)[1]>=52?pick_map_lot(map,(*pointer)[0],(*pointer)[1]):std::nullopt;
    for(const auto& house:map.houses){
        auto& transition=roofs[house.house];const float target=hovered==house.house&&house.open?1.0f:0.0f;
        if(target!=transition.target){transition.start=transition.value;transition.target=target;transition.elapsed_ms=0;}
        // DVD hover-in, hover-out and mid-fade reversal all interpolate
        // from the current opacity over 300 ms.
        transition.elapsed_ms=std::min(roof_fade_ms,transition.elapsed_ms+elapsed_ms);
        transition.value=transition.start+(transition.target-transition.start)*float(transition.elapsed_ms/roof_fade_ms);
    }
}

namespace {
odh::UiBitmapRect occupied_popup_bounds(const odh::RasterFrame& frame,const odh::LotLocation& spot) {
    constexpr int width=200,height=166;
    return {std::clamp(spot.x+4,0,int(frame.width)-width),std::clamp(spot.y-height-6,0,int(frame.height)-height),width,height};
}
}
// NBRS.Name identifies character files such as "user00001" and may be
// literally "iffname" for player creations. Display only the localized CTSS
// for a unique person definition, never the NBRS string or filename.
static void draw_house_bubble_at(odh::RasterFrame& frame,const OriginalUiArt* art,odh::UiBitmapRect box,
        const NeighborhoodHoverText& text,const odh::FamilyEntry& family,
        const NeighborhoodPortraitProvider& portraits,const std::string& resident_names,std::uint8_t language){
    const int x=box.x,y=box.y,width=box.width,height=box.height;
    const auto* base=art?art->find("Nbhd/HotSpotPopupBkg.bmp"):nullptr;
    const auto* alpha=art?art->find("Nbhd/HotSpotPopupBkgAlpha.bmp"):nullptr;
    const bool masked=base&&alpha&&base->width==width&&base->height==height&&alpha->width==width&&alpha->height==height;
    for(int dy=0;dy<height;++dy)for(int dx=0;dx<width;++dx){
        const auto at=static_cast<std::size_t>(dy*width+dx);
        const auto opacity=masked?alpha->pixels[at][0]:160;
        const auto color=masked?base->pixels[at]:std::array<std::uint8_t,4>{0,0,82,255};
        auto& pixel=frame.pixels[static_cast<std::size_t>(y+dy)*frame.width+x+dx];
        for(unsigned c=0;c<3;++c)pixel[c]=static_cast<std::uint8_t>((color[c]*opacity+pixel[c]*(255-opacity)+127)/255);
    }
#ifdef ODH_HAVE_LINUX_TEXT_RENDERER
    TextOverlayStyle style;style.x=x+14;style.y=y+4;style.width=width-22;style.height=28;style.font_size_px=14;
    style.padding=0;style.background={0,0,0,0};
    if(!text.address.empty())(void)draw_text_overlay(frame,text.address,language,style);
    style.y=y+40;style.height=68;style.font_size_px=13;style.wrap_lines=true;
    if(!text.family_summary.empty())(void)draw_text_overlay(frame,text.family_summary,language,style);
    if(!portraits&&!resident_names.empty()){
        style.y=y+110;style.height=50;
        (void)draw_text_overlay(frame,resident_names,language,style);
    }
#else
    (void)text;(void)resident_names;(void)language;
#endif
    if(portraits)for(std::size_t i=0;i<family.family.member_guids.size()&&i<8;++i){
        if(const auto* face=portraits(family.family.member_guids[i])){
            const odh::UiBitmapRect box{x+14+int(i%6)*25,y+110+int(i/6)*25,25,25};
            if(face->width==25&&face->height==25){
                // BMP_2004 already contains the authored blue miniature frame.
                // The original rollover uses it at its native 25x25 extent.
                odh::blit_color_keyed_bitmap(frame,*face,box,std::nullopt,{255,0,255});
            }else{
                // Retain the earlier generated-head fallback for characters
                // without an authored miniature; never replace authored art.
                ui_image(frame,art,"CPanel/People/PeopleTemplate.bmp",box,4);
                odh::blit_color_keyed_bitmap(frame,*face,{box.x+1,box.y+1,22,22},std::nullopt,{255,0,255});
            }
        }
    }
}
void draw_house_bubble(odh::RasterFrame& frame,const OriginalUiArt* art,const odh::LotLocation& spot,
        const NeighborhoodHoverText& text,const odh::FamilyEntry& family,
        const NeighborhoodPortraitProvider& portraits,const std::string& resident_names,std::uint8_t language){
    draw_house_bubble_at(frame,art,occupied_popup_bounds(frame,spot),text,family,portraits,resident_names,language);
}

namespace {
// Complete Collection provides the resizable kHotspotPopupTiler (Res_Nbhd.RT).
// Its observed vacant-house rollover is wider than the occupied portrait plate.
// Preserve the existing FrontUI::NineSlice source mapping and authored alpha.
odh::UiBitmapRect vacant_popup_bounds(const odh::RasterFrame& frame,const odh::LotLocation& spot,
        const NeighborhoodHoverText& text,std::uint8_t language){
    // Original 1024x768 frame contains an unscaled 800x600 map.
    // Vacant popup painted bounds are x417..772 (356px); low-alpha
    // authored edges account for the remaining ~4px of its 360px box.
    const int width=std::min(360,int(frame.width));
    int content_height=106;
#ifdef ODH_HAVE_LINUX_TEXT_RENDERER
    content_height=measure_text_overlay(text.family_summary,language,13,width-40).height;
#endif
    const int height=std::min(std::max(190,content_height+80),int(frame.height)-52);
    if(height<=0)return {};
    const int x=std::clamp(spot.x+4,0,int(frame.width)-width);
    const int y=std::clamp(spot.y-height-6,52,int(frame.height)-height);
    return {x,y,width,height};
}

void draw_vacant_lot_bubble_at(odh::RasterFrame& frame,const OriginalUiArt* art,
        odh::UiBitmapRect box,const NeighborhoodHoverText& text,std::uint8_t language){
    const auto* tile=art?art->find("Nbhd/HotspotPopupTiler.TGA"):nullptr;
    if(!tile||!tile->width||!tile->height)return;
    if(box.height<=0)return;
    const int x=box.x,y=box.y,width=box.width,height=box.height;
    const int border=std::min({30,int(tile->width)/2,int(tile->height)/2,width/2,height/2});
    for(int dy=0;dy<height;++dy){
        const int sy=dy<border?dy:dy>=height-border?int(tile->height)-(height-dy):
            border+int(std::int64_t(dy-border)*(int(tile->height)-2*border)/std::max(1,height-2*border));
        for(int dx=0;dx<width;++dx){
            const int sx=dx<border?dx:dx>=width-border?int(tile->width)-(width-dx):
                border+int(std::int64_t(dx-border)*(int(tile->width)-2*border)/std::max(1,width-2*border));
            const auto& source=tile->pixels[std::size_t(sy)*tile->width+sx];
            auto& target=frame.pixels[std::size_t(y+dy)*frame.width+x+dx];
            for(unsigned c=0;c<3;++c)target[c]=std::uint8_t((source[c]*source[3]+target[c]*(255-source[3])+127)/255);
        }
    }
#ifdef ODH_HAVE_LINUX_TEXT_RENDERER
    TextOverlayStyle style;style.x=x+20;style.y=y+20;style.width=width-40;style.height=28;
    style.font_size_px=14;style.padding=0;style.background={0,0,0,0};
    style.foreground={187,198,195,255};
    if(!text.address.empty())(void)draw_text_overlay(frame,text.address,language,style);
    style.y=y+58;style.height=height-76;style.font_size_px=13;style.wrap_lines=true;
    if(!text.family_summary.empty())(void)draw_text_overlay(frame,text.family_summary,language,style);
#else
    (void)text;(void)language;
#endif
}
void draw_vacant_lot_bubble(odh::RasterFrame& frame,const OriginalUiArt* art,
        const odh::LotLocation& spot,const NeighborhoodHoverText& text,std::uint8_t language){
    draw_vacant_lot_bubble_at(frame,art,vacant_popup_bounds(frame,spot,text,language),text,language);
}
} // namespace

namespace {
using HoverSurface=NeighborhoodMapPresentation::HoverSurface;
bool same_popup(const HoverSurface& surface,const odh::LotLocation& spot,const odh::RasterFrame& frame,
                std::uint8_t language,const OriginalUiArt* art,bool occupied,const NeighborhoodHoverText& text,
                const std::string& residents,const std::vector<std::uint32_t>& members,
                const std::array<const odh::BitmapImage*,8>& portraits) {
    return surface.house==spot.house && surface.marker_x==spot.x && surface.marker_y==spot.y &&
        surface.frame_width==frame.width && surface.frame_height==frame.height &&
        surface.language==language && surface.art==art &&
        surface.occupied==occupied && surface.text.address==text.address &&
        surface.text.family_summary==text.family_summary && surface.residents==residents &&
        surface.members==members && surface.portraits==portraits;
}

bool popup_backdrop_equal(const odh::RasterFrame& frame,const HoverSurface& surface) {
    const auto& box=surface.box;
    if(box.width<=0 || box.height<=0 || box.x<0 || box.y<0 ||
        std::int64_t(box.x)+box.width>frame.width || std::int64_t(box.y)+box.height>frame.height ||
        surface.before.size()!=std::size_t(box.width)*box.height || surface.after.size()!=surface.before.size())return false;
    for(int row=0;row<box.height;++row) {
        const auto* current=frame.pixels.data()+std::size_t(box.y+row)*frame.width+box.x;
        const auto* before=surface.before.data()+std::size_t(row)*box.width;
        if(std::memcmp(current,before,std::size_t(box.width)*sizeof(*current))!=0)return false;
    }
    return true;
}

void capture_popup(const odh::RasterFrame& frame,odh::UiBitmapRect box,
                   std::vector<std::array<std::uint8_t,4>>& pixels) {
    pixels.resize(std::size_t(box.width)*box.height);
    for(int row=0;row<box.height;++row)
        std::copy_n(frame.pixels.data()+std::size_t(box.y+row)*frame.width+box.x,box.width,
                    pixels.data()+std::size_t(row)*box.width);
}

HoverSurface& prepare_popup_surface(NeighborhoodMapPresentation& view,const odh::RasterFrame& frame,
        const OriginalUiArt* art,const odh::NeighborhoodMarker& marker,const NeighborhoodHoverText& text,
        const odh::FamilyEntry* family,const NeighborhoodPortraitProvider& portraits,const std::string& residents,
        std::uint8_t language) {
    const bool occupied=family!=nullptr && marker.occupied;
    static const std::vector<std::uint32_t> empty_members;
    const auto& members=occupied?family->family.member_guids:empty_members;
    std::array<const odh::BitmapImage*,8> images{};
    if(occupied && portraits)for(std::size_t i=0;i<std::min(images.size(),members.size());++i)
        images[i]=portraits(members[i]);
    auto& cached=view.hover_surface;
    if(!cached || !same_popup(*cached,marker.location,frame,language,art,occupied,text,residents,members,images)) {
        if(!cached)cached.emplace();
        cached->before.clear();cached->after.clear();
        cached->house=marker.location.house;cached->language=language;cached->art=art;cached->occupied=occupied;
        cached->marker_x=marker.location.x;cached->marker_y=marker.location.y;
        cached->frame_width=frame.width;cached->frame_height=frame.height;
        cached->text=text;cached->residents=residents;cached->members=members;cached->portraits=images;
        cached->box=occupied?occupied_popup_bounds(frame,marker.location):vacant_popup_bounds(frame,marker.location,text,language);
    }
    return *cached;
}

template<typename Draw>
void draw_hover_surface(NeighborhoodMapPresentation& view,odh::RasterFrame& frame,
        const OriginalUiArt* art,const odh::NeighborhoodMarker& marker,const NeighborhoodHoverText& text,
        const odh::FamilyEntry* family,const NeighborhoodPortraitProvider& portraits,const std::string& residents,
        std::uint8_t language,Draw draw) {
#if defined(__vita__)
    namespace trace = FSO::Common::VitaLotTrace;
    trace::PhaseTimer timer(trace::Map.PopupDraw);
    if(trace::Enabled)++trace::Map.PopupDraws;
#endif
    if(!view.use_hover_surface) { draw(); return; }
    auto& surface=prepare_popup_surface(view,frame,art,marker,text,family,portraits,residents,language);
    const auto& box=surface.box;
    if(box.width<=0 || box.height<=0 || box.x<0 || box.y<0 ||
        std::int64_t(box.x)+box.width>frame.width || std::int64_t(box.y)+box.height>frame.height) {draw();return;}
    if(popup_backdrop_equal(frame,surface)){
        for(int row=0;row<box.height;++row)
            std::copy_n(surface.after.data()+std::size_t(row)*box.width,box.width,
                        frame.pixels.data()+std::size_t(box.y+row)*frame.width+box.x);
#if defined(__vita__)
        if(trace::Enabled)++trace::Map.PopupHits;
#endif
    }else{
        capture_popup(frame,box,surface.before);
        draw();
        capture_popup(frame,box,surface.after);
    }
}

template<typename Draw>
void visit_map_popup(NeighborhoodMapPresentation& view,const PreparedNeighborhoodMap& map,
        std::optional<std::uint16_t> hovered,const NeighborhoodHoverTextProvider& hover_text,
        const NeighborhoodPortraitProvider& portraits,const NeighborhoodPortraitProvider& known_portraits,
        const std::function<std::string(std::uint32_t)>& resident_name,Draw draw,bool preparing=false){
    if(!hovered||(!preparing&&(!view.pointer||(*view.pointer)[1]<52)))return;
    const auto found=std::find_if(map.effective_families.begin(),map.effective_families.end(),
        [&](const auto& f){return f.family.house_number==*hovered;});
    const auto* family=found==map.effective_families.end()?nullptr:&*found;
    const auto marker=std::find_if(map.markers.begin(),map.markers.end(),
        [&](const auto& m){return m.location.house==*hovered;});
    if(marker==map.markers.end()||!marker->file_exists)return;
    auto entry=view.hover_cache.try_emplace(*hovered);
    if(entry.second){
        if(view.hover_surface){view.hover_surface->before.clear();view.hover_surface->after.clear();}
        if(hover_text)try{entry.first->second=hover_text(*hovered);}
        catch(const odh::FormatError& error){
            std::clog<<"OpenDollhouse: lot "<<*hovered<<" hover text unavailable: "<<error.what()<<'\n';
        }
        if(family&&marker->occupied&&entry.first->second.family_summary.empty())entry.first->second.family_summary=
            family->display_name+"\n§ "+std::to_string(static_cast<std::int64_t>(family->family.budget)+family->family.value_in_arch);
    }
    if(!marker->occupied){
        if(!entry.first->second.family_summary.empty())draw(*marker,entry.first->second,nullptr,NeighborhoodPortraitProvider{},std::string{});
    }else if(family){
        std::string residents;
        if(!portraits)for(const auto guid:family->family.member_guids){
            const auto id=map.unique_neighbors.find(guid);
            if(id==map.unique_neighbors.end()||!id->second)continue;
            const auto name=resident_name?resident_name(guid):std::string();
            if(name.empty())continue;
            if(!residents.empty())residents+=", ";
            residents+=name;
        }
        draw(*marker,entry.first->second,family,known_portraits,residents);
    }
}
}

std::optional<std::uint16_t> pick_map_lot(const PreparedNeighborhoodMap& map,std::int32_t x,std::int32_t y){
#if defined(__vita__)
    namespace trace = FSO::Common::VitaLotTrace;
    trace::PhaseTimer lookup(trace::Map.HitLookup);
    if (trace::Enabled) ++trace::Map.HitCalls;
#endif
    if(map.houses.empty())return odh::pick_neighborhood_lot(map.markers,map.marker_scale,x,y);
    if(x<0||y<0||x>=800||y>=600)return std::nullopt;
    if (map.lot_hits && map.lot_hits->size()==map.markers.size()) {
        bool valid=true;
        for (size_t i=map.markers.size();i>0;--i) {
            const auto& marker=map.markers[i-1];
            const auto& hit=(*map.lot_hits)[i-1];
            if(hit.house!=marker.location.house){valid=false;break;}
            if(marker.file_exists && hit.bounds.contains(x,y)) return hit.house;
        }
        if(valid)return std::nullopt;
    }
    for(auto marker=map.markers.rbegin();marker!=map.markers.rend();++marker){
        if(!marker->file_exists)continue;
        const auto house=std::find_if(map.houses.begin(),map.houses.end(),[&](const auto& value){return value.house==marker->location.house;});
        if(house!=map.houses.end()){
            if(house->hit.contains(x,y))return house->house;
        }else if(std::abs(x-marker->location.x)<=static_cast<int>(6*map.marker_scale)&&
                 std::abs(y-marker->location.y)<=static_cast<int>(6*map.marker_scale))return marker->location.house;
    }
    return std::nullopt;
}

std::optional<std::size_t> FamilyPickerPresentation::target_at(int x,int y)const{
        if(cancel_box.contains(x,y))return 0;
        if(creating&&add_box.contains(x,y))return 1;
        if(creating&&archive_box.contains(x,y))return entry()&&can_archive(*entry())?std::optional<std::size_t>{2}:std::nullopt;
        if(move_box.contains(x,y))return entry()&&can_move(*entry())?std::optional<std::size_t>{3}:std::nullopt;
        if(rename&&entry()&&rename_box.contains(x,y))return 4;
        if(previous_box.contains(x,y))return first?std::optional<std::size_t>{5}:std::nullopt;
        if(next_box.contains(x,y))return first+page_size<choices.size()?std::optional<std::size_t>{6}:std::nullopt;
        if(x>=row_x&&x<row_x+690&&y>=row_y&&y<row_y+int(page_size)*row_height){
            const auto i=first+std::size_t((y-row_y)/row_height);
            if(i<choices.size())return 100+i;
        }
        return {};
}
unsigned FamilyPickerPresentation::state(std::size_t id,bool enabled)const{
        const auto hovered=pointer?target_at((*pointer)[0],(*pointer)[1]):std::nullopt;
        return !enabled?3U:hovered==id&&activation.pressed()==id?1U:hovered==id?2U:0U;
}
odh::RasterFrame FamilyPickerPresentation::draw(const OriginalUiArt* art,std::uint8_t language,const std::string& localized_title,
    const std::string& localized_action,const std::string& localized_archive,const std::string& localized_cancel,
    const std::string& localized_no_family_title,const std::string& localized_no_family_message,
    const NeighborhoodPortraitProvider& portraits)const{
    odh::RasterFrame frame{};
    draw_color(frame,art,language,localized_title,localized_action,localized_archive,localized_cancel,
               localized_no_family_title,localized_no_family_message,portraits);
    frame.depth.assign(frame.pixels.size(),std::numeric_limits<float>::infinity());
    return frame;
}
void FamilyPickerPresentation::draw_color(odh::RasterFrame& frame,const OriginalUiArt* art,std::uint8_t language,const std::string& localized_title,
    const std::string& localized_action,const std::string& localized_archive,const std::string& localized_cancel,
    const std::string& localized_no_family_title,const std::string& localized_no_family_message,
    const NeighborhoodPortraitProvider& portraits)const{
    const auto* background=art?art->find(magic_town?"Nbhd/PickBkgMagic.bmp":"Nbhd/PickBkg.bmp"):nullptr;
    if(!background&&art)background=art->find("Nbhd/PickBkg.bmp");
    const auto* rows=art?art->find("Nbhd/FamilyPickItemBkg.bmp"):nullptr;
        frame.width=800;frame.height=600;
        if(background)frame.pixels=background->pixels;
        else frame.pixels.assign(800*600,{0,0,82,255});

#ifdef ODH_HAVE_LINUX_TEXT_RENDERER
        TextOverlayStyle text;text.background={0,0,0,0};text.padding=1;text.centered=true;
        text.x=0;text.y=4;text.width=800;text.height=35;text.font_size_px=21;
        (void)draw_text_overlay(frame,localized_title,language,text);
#endif
        for(std::size_t r=0;r<page_size;++r){
            const auto i=first+r;const int y=row_y+int(r)*row_height;
            const bool active=selected==i;
            const bool hovered=pointer&&target_at((*pointer)[0],(*pointer)[1])==100+i;
            if(rows)odh::blit_color_keyed_bitmap(frame,*rows,{row_x,y,690,68},
                odh::UiBitmapRect{0,active||(hovered&&activation.pressed()==100+i)?136:hovered?68:0,690,68},{255,0,255});
            if(i>=choices.size())continue;
            const auto& family=*choices[i];
#ifdef ODH_HAVE_LINUX_TEXT_RENDERER
            text.x=61;text.y=y;text.width=455;text.height=23;text.centered=false;text.font_size_px=16;
            (void)draw_text_overlay(frame,family.display_name.empty()?"Family "+std::to_string(family.family.family_number):family.display_name,language,text);
            text.x=magic_town?530:564;text.y=y+24;text.width=102;text.height=22;text.centered=true;text.font_size_px=13;
            const auto worth=static_cast<std::int64_t>(family.family.value_in_arch)+family.family.budget;
            auto amount=std::to_string(worth);
            const auto sign=worth<0?1U:0U;
            if(language==1||language==2||language==14){
                for(auto at=amount.size();at>sign+3;at-=3)amount.insert(at-3,1,language==14?'.':',');
            }
            (void)draw_text_overlay(frame,"§"+amount,language,text);
            text.x=magic_town?632:648;text.width=50;
            (void)draw_text_overlay(frame,std::to_string(family.family.family_friends),language,text);
            if(magic_town&&magicoins){
                const auto coins=std::to_string(magicoins(family));
                // Keep the authored column centre and the native font size;
                // a nonzero wallet must not inherit a one-digit clip box.
                const auto extent=measure_text_overlay(coins,language,text.font_size_px);
                text.width=std::max(30,extent.width+2*text.padding);
                text.x=697-text.width/2;
                (void)draw_text_overlay(frame,coins,language,text);
            }

#endif
            for(std::size_t member=0;member<family.family.member_guids.size();++member){
                const odh::UiBitmapRect box{150+int(member)*48,y+20,45,45};
                ui_image(frame,art,"CPanel/People/PeopleTemplate.bmp",box,4);
                const auto guid=family.family.member_guids[member];
                const auto* head=scoped_portraits?scoped_portraits(family,guid):portraits?portraits(guid):nullptr;
                if(head){
                    // Family exports contain authored 25x25 thumbnails, while
                    // resident face cells are 35x41. Keep each resource's aspect
                    // and native size instead of stretching an export into a head.
                    const double scale=std::min({1.0,35.0/head->width,41.0/head->height});
                    const int width=std::max(1,int(head->width*scale));
                    const int height=std::max(1,int(head->height*scale));
                    odh::blit_color_keyed_bitmap(frame,*head,{box.x+(45-width)/2,box.y+(45-height)/2,width,height},std::nullopt,{255,0,255});
                }
            }
        }
        ui_button(frame,art,"Nbhd/NbhdTileBtn.bmp",cancel_box,state(0,true),localized_cancel,language,true);
        if(creating)ui_button(frame,art,"Nbhd/PAFAddFamily.bmp",add_box,state(1,true),language==14?"Criar família":"Create family",language);
        if(creating)ui_button(frame,art,"Nbhd/PAFDeleteFamily.bmp",archive_box,state(2,entry()&&can_archive(*entry())),localized_archive,language);
        ui_button(frame,art,"Nbhd/PAFMoveIn.bmp",move_box,state(3,entry()&&can_move(*entry())),localized_action,language);
#ifdef ODH_HAVE_LINUX_TEXT_RENDERER
        if(rename&&entry())ui_caption(frame,rename_box,language==14?"Renomear família":"Rename family",language);
        if(rename&&!std::any_of(choices.begin(),choices.end(),[&](auto e){return can_move(*e);})){
            text.x=60;text.y=485;text.width=600;text.height=28;text.font_size_px=13;text.centered=true;
            (void)draw_text_overlay(frame,choices.empty()?localized_no_family_title:localized_no_family_message,language,text);
        }
#endif
        if(choices.size()>page_size){
            ui_button(frame,art,"NghUI/Previous.bmp",previous_box,state(5,first!=0),"‹",language);
            ui_button(frame,art,"NghUI/Next.bmp",next_box,state(6,first+page_size<choices.size()),"›",language);
        }

 }
} // namespace odh_host

namespace odh_host {
int neighborhood_arrow_at(std::int32_t x,std::int32_t y) noexcept {
    if(previous_neighborhood.contains(x,y))return -1;
    if(next_neighborhood.contains(x,y))return 1;
    return 0;
}
unsigned neighborhood_mode_button_at(std::int32_t x, std::int32_t y) noexcept {
    for(std::size_t i=0;i<travel_modes.size();++i)if(region_button(i).contains(x,y))return travel_modes[i];
    return 0;
}

namespace {
struct MapControl {size_t target;odh::UiBitmapRect box;const char* art;std::string caption;bool enabled;bool selected=false;};
std::vector<MapControl> map_controls(const PreparedNeighborhoodMap& map,const NeighborhoodMapPresentation& view,
                                     const std::string& cancel,std::uint8_t language){
    if(view.picking_destination)return {};
    const bool normal=!view.managing&&!view.rezoning;
    std::vector<MapControl> controls;
    if(map.mode==1||map.mode==4||map.mode==7)
        controls.push_back({8,family_button,"NghUI/MoveIn.bmp",language==14?"Famílias":"Families",normal&&view.allow_create_family});
    if(map.mode==1||map.mode==4){
        controls.push_back({11,previous_neighborhood,"NghUI/Previous.bmp","‹",normal&&view.previous_available});
        controls.push_back({12,next_neighborhood,"NghUI/Next.bmp","›",normal&&view.next_available});
        controls.push_back({13,import_button,"NghUI/Import.bmp",language==14?"Importar":"Import",normal&&(view.allow_family_import||view.allow_lot_import)});
        controls.push_back({10,manage_button,"NghUI/Bulldoze.bmp",language==14?"Despejar":"Evict",view.can_manage&&!view.rezoning,view.managing});
        controls.push_back({15,rezone_button,"NghUI/Rezone.bmp",language==14?"Zona":"Zone",view.can_rezone&&!view.managing,view.rezoning});
        const std::array<const char*,4> pt{"Centro","Férias","Estúdio","Magia"},en{"Downtown","Vacation","Studio","Magic"};
        for(size_t i=0;i<travel_modes.size();++i){const auto mode=travel_modes[i];
            controls.push_back({mode,region_button(i),region_icons[i],language==14?pt[i]:en[i],normal&&map.region_available[mode]});}
        controls.push_back({9,exit_button,"NghUI/Exit.bmp",cancel,normal});
    }else{
        // Complete Collection destination maps have their own compact banner:
        // residents at 200, neighbourhood at 325, bulldoze at 375, lot import at 425.
        const char* home=map.mode==2?"Downtown/Return.bmp":map.mode==5?"Studiotown/Return.bmp":map.mode==7?"Magicland/Return.bmp":"NghUI/Return.bmp";
        const char* bulldoze=map.mode==2?"Downtown/Bulldoze.bmp":map.mode==5?"Studiotown/Bulldoze.bmp":map.mode==7?"Magicland/Bulldoze.bmp":"NghUI/Bulldoze.bmp";
        const char* import=map.mode==2?"Downtown/Import.bmp":map.mode==3?"VIsland/Import.bmp":map.mode==5?"Studiotown/import.bmp":"Magicland/Import.bmp";
        controls.push_back({1,{325,0,50,52},home,language==14?"Voltar":"Back",normal});
        controls.push_back({10,{375,0,50,52},bulldoze,language==14?"Demolir":"Bulldoze",view.can_manage&&!view.rezoning,view.managing});
        const bool can_import = normal && (view.allow_lot_import || (map.mode==7 && view.allow_family_import));
        controls.push_back({13,{425,0,50,52},import,language==14?"Importar lote":"Import lot",can_import});
    }
    return controls;
}

template<typename Draw>
void draw_toolbar_pass(odh::RasterFrame& frame, bool enabled,
        std::optional<NeighborhoodMapPresentation::ToolbarSurface>& cache,
        const OriginalUiArt* art, unsigned mode, unsigned neighborhood, std::uint8_t language,
        bool destination, const std::string& cancel,
        const std::vector<std::pair<std::size_t,unsigned>>& states, Draw draw) {
#if defined(__vita__)
    namespace trace = FSO::Common::VitaLotTrace;
    trace::PhaseTimer timer(trace::Map.ToolbarDraw);
    if(trace::Enabled) ++trace::Map.ToolbarPasses;
#endif
    if(!enabled || frame.height < 52 || frame.width != 800) {draw();return;}
    const auto count=std::size_t(frame.width)*52;
    if(!cache)cache.emplace();
    auto& surface=*cache;
    const bool same=surface.art==art && surface.width==frame.width && surface.height==frame.height &&
        surface.mode==mode && surface.neighborhood==neighborhood && surface.language==language &&
        surface.destination==destination && surface.cancel==cancel && surface.states==states &&
        surface.before.size()==count && surface.after.size()==count;
    if(same && std::memcmp(surface.before.data(),frame.pixels.data(),count*sizeof(frame.pixels.front()))==0){
        std::copy_n(surface.after.data(),count,frame.pixels.data());
#if defined(__vita__)
        if(trace::Enabled) ++trace::Map.ToolbarHits;
#endif
        return;
    }
    surface.art=art;surface.width=frame.width;surface.height=frame.height;surface.mode=mode;
    surface.neighborhood=neighborhood;surface.language=language;surface.destination=destination;
    surface.cancel=cancel;surface.states=states;
    surface.before.assign(frame.pixels.begin(),frame.pixels.begin()+count);
    draw();
    surface.after.assign(frame.pixels.begin(),frame.pixels.begin()+count);
}

void paint_map_header(NeighborhoodMapPresentation& view,odh::RasterFrame& frame,const PreparedNeighborhoodMap& map,
        const OriginalUiArt* art,std::uint8_t language,unsigned neighborhood_number){
    draw_toolbar_pass(frame,view.use_toolbar_surface,view.header_surface,art,map.mode,neighborhood_number,
        language,view.picking_destination,{}, {},[&]{
            ui_image(frame,art,map.mode==1||map.mode==4?"NghUI/banner_neighborhood.bmp":"NghUI/banner_downtown.bmp",{0,0,800,52});
            if(!view.picking_destination)ui_image(frame,art,"NghUI/TheSimsLogo.bmp",{5,0,70,52});
        });
}

void paint_map_controls(NeighborhoodMapPresentation& view,odh::RasterFrame& frame,const PreparedNeighborhoodMap& map,
        const OriginalUiArt* art,const std::string& localized_cancel,std::uint8_t language,unsigned neighborhood_number){
    auto controls=map_controls(map,view,localized_cancel,language);
    std::vector<std::pair<std::size_t,unsigned>> states;
    states.reserve(controls.size());
    for(auto& control:controls){
        if(control.box.width==50&&art&&art->find(control.art))control.box.width=53;
        const bool hover=view.pointer&&control.box.contains((*view.pointer)[0],(*view.pointer)[1]);
        const bool pressed=view.activation.pressed()==control.target;
        states.emplace_back(control.target,!control.enabled?3U:control.selected||(pressed&&hover)?1U:hover?2U:0U);
    }
    draw_toolbar_pass(frame,view.use_toolbar_surface,view.controls_surface,art,map.mode,neighborhood_number,
        language,view.picking_destination,localized_cancel,states,[&]{
            for(std::size_t i=0;i<controls.size();++i){
                const auto& control=controls[i];
                ui_button(frame,art,control.art,control.box,states[i].second,control.caption,language);
            }
            // The far-right icon is the original Internet/update control.
            if(!view.picking_destination)ui_image(frame,art,"NghUI/InetBtn.bmp",{761,0,39,52},4);
#ifdef ODH_HAVE_LINUX_TEXT_RENDERER
            if(!view.picking_destination&&(map.mode==1||map.mode==4))
                ui_caption(frame,{126,6,20,24},std::to_string(neighborhood_number),language);
#endif
        });
}
}

odh::RasterFrame NeighborhoodMapPresentation::scene_toolbar(const NeighborhoodScenePlan& plan,
        const PreparedNeighborhoodMap& map,const OriginalUiArt* art,const std::string& localized_cancel,
        std::uint8_t language,unsigned neighborhood_number){
    auto frame=plan.raster_region({0,0,int(plan.width),52});
    paint_map_header(*this,frame,map,art,language,neighborhood_number);
    paint_map_controls(*this,frame,map,art,localized_cancel,language,neighborhood_number);
    return frame;
}

bool NeighborhoodMapPresentation::scene_popup(NeighborhoodAtlasFrame& atlas,const PreparedNeighborhoodMap& map,
        const OriginalUiArt* art,std::uint8_t language,const NeighborhoodHoverTextProvider& hover_text,
        const NeighborhoodPortraitProvider& portraits,const NeighborhoodPortraitProvider& known_portraits,
        const std::function<std::string(std::uint32_t)>& resident_name){
    bool supported=true;
    const auto hovered=pointer?pick_map_lot(map,(*pointer)[0],(*pointer)[1]):std::nullopt;
    visit_map_popup(*this,map,hovered,hover_text,portraits,known_portraits,resident_name,
        [&](const odh::NeighborhoodMarker& marker,const NeighborhoodHoverText& text,const odh::FamilyEntry* family,
            const NeighborhoodPortraitProvider& faces,const std::string& residents){
#if defined(__vita__)
            namespace trace=FSO::Common::VitaLotTrace;
            trace::PhaseTimer timer(trace::Map.PopupDraw);
            if(trace::Enabled)++trace::Map.PopupDraws;
#endif
            const auto box=family?occupied_popup_bounds(map.frame,marker.location):vacant_popup_bounds(map.frame,marker.location,text,language);
            if(box.width<=0||box.height<=0)return;
            // The original draws the header before the popup and controls after it.
            // A popup crossing that boundary continues through the full CPU path.
            if(box.y<52){supported=false;return;}
            auto frame=atlas.scene.raster_region(box);
            const odh::UiBitmapRect local{0,0,box.width,box.height};
            const auto paint=[&]{
                if(family)draw_house_bubble_at(frame,art,local,text,*family,faces,residents,language);
                else draw_vacant_lot_bubble_at(frame,art,local,text,language);
            };
            if(use_hover_surface){
                auto& surface=prepare_popup_surface(*this,map.frame,art,marker,text,family,faces,residents,language);
                if(surface.before==frame.pixels&&surface.after.size()==frame.pixels.size()){
                    frame.pixels=surface.after;
#if defined(__vita__)
                    if(trace::Enabled)++trace::Map.PopupHits;
#endif
                }else{
                    surface.before=frame.pixels;
                    paint();
                    surface.after=frame.pixels;
                }
            }else paint();
            atlas.popup=NeighborhoodAtlasFrame::Popup{box,std::move(frame)};
        });
    return supported;
}
void NeighborhoodMapPresentation::prepare_popup_text(const PreparedNeighborhoodMap& map,
        const OriginalUiArt* art,std::uint8_t language,const NeighborhoodHoverTextProvider& hover_text,
        const NeighborhoodPortraitProvider& portraits,const NeighborhoodPortraitProvider& known_portraits){
    for(const auto& marker:map.markers){
        if(!marker.file_exists)continue;
        visit_map_popup(*this,map,marker.location.house,hover_text,portraits,known_portraits,{},
            [&](const odh::NeighborhoodMarker& item,const NeighborhoodHoverText& content,const odh::FamilyEntry* family,
                const NeighborhoodPortraitProvider& faces,const std::string& residents){
                const auto box=family?occupied_popup_bounds(map.frame,item.location):vacant_popup_bounds(map.frame,item.location,content,language);
                if(box.width<=0||box.height<=0)return;
                odh::RasterFrame scratch;
                scratch.width=box.width;scratch.height=box.height;
                scratch.pixels.assign(size_t(box.width)*box.height,{0,0,0,255});
                const odh::UiBitmapRect local{0,0,box.width,box.height};
                if(family)draw_house_bubble_at(scratch,art,local,content,*family,faces,residents,language);
                else draw_vacant_lot_bubble_at(scratch,art,local,content,language);
            },true);
    }
}
std::optional<std::size_t> NeighborhoodMapPresentation::target_at(const PreparedNeighborhoodMap& map,int x,int y)const{
    if(!picking_destination&&logo_button.contains(x,y))
        return managing||rezoning?std::nullopt:std::optional<size_t>{14};
    for(const auto& control:map_controls(map,*this,{},map.language))
        if(control.box.contains(x,y))return control.enabled?std::optional<size_t>{control.target}:std::nullopt;
    if(y<52)return {};
    if(const auto house=pick_map_lot(map,x,y))return 100+*house;
    return {};
}
template<typename Sprite,typename Fallback>
static void visit_tutorial_guide(const PreparedNeighborhoodMap& map,const OriginalUiArt* art,
        double elapsed_ms,Sprite sprite,Fallback fallback) {
    const auto* strip = art ? art->find("CPanel/TutHigh.bmp") : nullptr;
    const bool valid_strip = strip && strip->width >= 3 && strip->width % 3 == 0 && strip->height;
    // Use the same three-frame ping-pong cadence as the in-lot tutorial highlight.
    constexpr int frames[]{0, 1, 2, 1};
    const auto phase = static_cast<std::size_t>(std::fmod(elapsed_ms * 6.0 / 1000.0, 4.0));
    for (const auto& marker : map.markers) {
        if (!marker.file_exists || std::find(map.tutorial_houses.begin(), map.tutorial_houses.end(),
            marker.location.house) == map.tutorial_houses.end()) continue;
        if (valid_strip) {
            const int width = static_cast<int>(strip->width / 3);
            const int height = static_cast<int>(strip->height);
            sprite(*strip,
                {marker.location.x - width / 2, marker.location.y - height + 6, width, height},
                {frames[phase] * width, 0, width, height});
            continue;
        }
        fallback(marker.location.x,marker.location.y);
    }
}

std::optional<NeighborhoodScenePlan> NeighborhoodMapPresentation::scene_plan(
        const PreparedNeighborhoodMap& map,const OriginalUiArt* art,bool preload) const {
    NeighborhoodScenePlan plan{map.frame.width,map.frame.height,
        map.background.empty()?&map.frame.pixels:&map.background,{}, {}};
    if(!map.background.empty()){
        const auto hovered=pointer?pick_map_lot(map,(*pointer)[0],(*pointer)[1]):std::nullopt;
        for(const auto& house:map.houses){
            const auto state=roofs.find(house.house);
            const float openness=!house.open?0.f:roofs.empty()?(hovered==house.house?1.f:0.f):
                state==roofs.end()?0.f:state->second.value;
            if(openness>0)plan.sprites.push_back({&*house.open,nullptr,house.open_box,1.f,{}});
            if(openness<1)plan.sprites.push_back({&house.closed,nullptr,house.closed_box,1-openness,{}});
        }
    }
    visit_scene_overlays(map,art,time_ms,[&](const NeighborhoodOverlay& overlay,int x,int y,float opacity){
        if(opacity>0)plan.sprites.push_back({nullptr,&overlay,{x,y,overlay.width(),overlay.height()},opacity,{}});
    },[&](const odh::BitmapImage& image,int x,int y,float opacity,float scale){
        if(opacity>0)plan.sprites.push_back({&image,nullptr,{x,y,int(image.width*scale),int(image.height*scale)},opacity,{}});
    });
    bool supported=true;
    if(show_tutorial_guide)visit_tutorial_guide(map,art,time_ms,
        [&](const odh::BitmapImage& image,odh::UiBitmapRect box,odh::UiBitmapRect source){
            plan.sprites.push_back({&image,nullptr,box,1.f,source});
        },[&](int,int){supported=false;});
    if(!supported)return std::nullopt;
    if(preload){
        for(const auto& house:map.houses){
            plan.warmSprites.push_back({&house.closed,nullptr,house.closed_box,1.f,{}});
            if(house.open)plan.warmSprites.push_back({&*house.open,nullptr,house.open_box,1.f,{}});
        }
        const auto warmOverlay=[&](const NeighborhoodOverlay& overlay){
            plan.warmSprites.push_back({nullptr,&overlay,{0,0,overlay.width(),overlay.height()},1.f,{}});
        };
        for(const auto& animation:map.animations)for(const auto& overlay:animation.frames)warmOverlay(overlay);
        for(const auto& overlay:map.foreground)warmOverlay(overlay);
    }
    return plan;
}

static void draw_tutorial_guide(odh::RasterFrame& frame,const PreparedNeighborhoodMap& map,
        const OriginalUiArt* art,double elapsed_ms) {
    visit_tutorial_guide(map,art,elapsed_ms,[&](const odh::BitmapImage& image,
            odh::UiBitmapRect box,odh::UiBitmapRect source){
        odh::blit_color_keyed_bitmap(frame,image,box,source,{255,0,255});
    },[&](int mx,int my){
        paint_tutorial_arrow(mx,my,[&](int x,int y,bool rim) {
            if (x < 0 || x >= int(frame.width) || y < 52 || y >= int(frame.height)) return;
            frame.pixels[std::size_t(y) * frame.width + x] = rim
                ? std::array<std::uint8_t,4>{85,24,27,255}
                : std::array<std::uint8_t,4>{229,50,44,255};
        });
    });
}

odh::RasterFrame NeighborhoodMapPresentation::draw(const PreparedNeighborhoodMap& map,const OriginalUiArt* art,
    const std::string& localized_cancel,std::uint8_t language,unsigned neighborhood_number,
    const NeighborhoodHoverTextProvider& hover_text,const NeighborhoodPortraitProvider& portraits,
    const NeighborhoodPortraitProvider& known_portraits,const std::function<std::string(std::uint32_t)>& resident_name){
        const auto hovered_lot=pointer?pick_map_lot(map,(*pointer)[0],(*pointer)[1]):std::nullopt;
        const bool opening=roofs.empty()?hovered_lot.has_value():
            std::any_of(roofs.begin(),roofs.end(),[](const auto& roof){return roof.second.value>0;});
        const bool redraw_houses=opening&&!map.background.empty();
        const bool region=redraw_houses && use_house_region;
        odh::RasterFrame frame{map.frame.width, map.frame.height,
                               redraw_houses && !region ? map.background : map.frame.pixels,
                               map.frame.depth, map.frame.tested_samples, map.frame.shaded_samples,
                               map.frame.owner_ids};
        if(redraw_houses){
            std::map<std::uint16_t,float> openness;
            for(const auto& entry:roofs)openness.emplace(entry.first,entry.second.value);
#if defined(__vita__)
            namespace trace = FSO::Common::VitaLotTrace;
            trace::PhaseTimer houseTimer(trace::Map.HouseRedraw);
            if (trace::Enabled) ++trace::Map.HouseRedraws;
#endif
            const auto* states=roofs.empty()?nullptr:&openness;
            if (region) redraw_house_region(frame,house_region_scratch,map,hovered_lot,states);
            else draw_map_houses(frame,map,hovered_lot,states);
        }
        visit_scene_overlays(map,art,time_ms,[&](const NeighborhoodOverlay& overlay,int x,int y,float opacity){
            overlay.draw(frame,x,y,opacity);
        },[&](const odh::BitmapImage& image,int x,int y,float opacity,float scale){
            ambient_blit(frame,image,x,y,opacity,scale);
        });
        if (show_tutorial_guide) draw_tutorial_guide(frame, map, art, time_ms);
        if (picking_destination) for (const auto& center : destination_markers) {
            constexpr int radius = 7;
            for (int y = std::max(52, center[1] - radius); y <= std::min(int(frame.height) - 1, center[1] + radius); ++y) {
                for (int x = std::max(0, center[0] - radius); x <= std::min(int(frame.width) - 1, center[0] + radius); ++x) {
                    const int dx = x - center[0], dy = y - center[1];
                    const int distance = dx * dx + dy * dy;
                    if (distance > radius * radius) continue;
                    auto& pixel = frame.pixels[std::size_t(y) * frame.width + x];
                    if (distance <= 9) pixel = {50, 205, 222, 255};
                    else if (distance >= 36) pixel = {240, 245, 255, 255};
                    else pixel = {22, 30, 62, 255};
                }
            }
        }
        const bool show_community_bounds = picking_destination && (map.mode == 1 || map.mode == 4 || map.mode == 7);
        if (rezoning || show_community_bounds || import_destination >= 0) for (const auto& house : map.houses) {
            if (import_destination >= 0 && house.house != import_destination) continue;
            const auto marker=std::find_if(map.markers.begin(),map.markers.end(),[&](const auto& m){return m.location.house==house.house;});
            if(marker==map.markers.end()||!marker->file_exists)continue;
            const auto zone=community.find(house.house);
            const bool public_lot = zone != community.end() && zone->second;
            if (show_community_bounds && !public_lot) continue;
            const std::array<uint8_t,4> color=import_destination >= 0 ? std::array<uint8_t,4>{255,226,72,255} :
                show_community_bounds ? std::array<uint8_t,4>{75,120,205,255} :
                marker->occupied?std::array<uint8_t,4>{255,0,0,255}:
                public_lot?std::array<uint8_t,4>{0,0,255,255}:std::array<uint8_t,4>{0,255,0,255};
            // The saved thumbnail contains the isometric terrain diamond below
            // its building; keep the authored bounds instead of fixed markers.
            const auto& box=house.closed_box;const int w=box.width;
            const int bottom=box.y+box.height-1,cy=bottom-w/4;
            const std::array<std::array<int,2>,4> points{{{box.x,cy},{box.x+w/2,bottom-w/2},{box.x+w-1,cy},{box.x+w/2,bottom}}};
            for(unsigned edge=0;edge<4;++edge){auto a=points[edge],b=points[(edge+1)%4];
                const int dx=std::abs(b[0]-a[0]),dy=-std::abs(b[1]-a[1]);
                const int sx=a[0]<b[0]?1:-1,sy=a[1]<b[1]?1:-1;int error=dx+dy;
                for(;;){if(a[0]>=0&&a[1]>=52&&a[0]<int(frame.width)&&a[1]<int(frame.height))frame.pixels[std::size_t(a[1])*frame.width+a[0]]=color;
                    if(a==b)break;const int twice=2*error;if(twice>=dy){error+=dy;a[0]+=sx;}if(twice<=dx){error+=dx;a[1]+=sy;}}
            }
        }
        paint_map_header(*this,frame,map,art,language,neighborhood_number);
        visit_map_popup(*this,map,hovered_lot,hover_text,portraits,known_portraits,resident_name,
            [&](const odh::NeighborhoodMarker& marker,const NeighborhoodHoverText& text,const odh::FamilyEntry* family,
                const NeighborhoodPortraitProvider& faces,const std::string& residents){
                draw_hover_surface(*this,frame,art,marker,text,family,faces,residents,language,[&]{
                    if(family)draw_house_bubble(frame,art,marker.location,text,*family,faces,residents,language);
                    else draw_vacant_lot_bubble(frame,art,marker.location,text,language);
                });
            });
        paint_map_controls(*this,frame,map,art,localized_cancel,language,neighborhood_number);
        return frame;
}
NeighborhoodHouseArt prepare_house_presentation(std::uint16_t house,const odh::LotLocation& location,
    odh::UiBitmapRect box,odh::UiBitmapRect open_box,odh::BitmapImage closed,std::optional<odh::BitmapImage> open){
    const auto width=box.width,height=box.height;
    return NeighborhoodHouseArt{house,box,open_box,{location.x-width/2,location.y-width/4,width,height/2},
        std::move(closed),std::move(open)};
}
}
