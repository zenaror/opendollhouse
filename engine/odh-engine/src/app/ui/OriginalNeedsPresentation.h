/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#ifndef __3DS__
#include "app/ui/OriginalPresentation.h"
#include "linux_motive_panel.hpp"
#include <cmath>
#include <limits>
#include <new>
#if defined(__vita__)
#include "common/VitaHudTrace.h"
#endif
namespace simapp { namespace original {
inline Rect NeedsPaintBounds(const Canvas& canvas,const odh_host::OriginalMotivePanelGeometry& geometry){
    const auto start=geometry.tall?geometry.panel:geometry.title;
    Rect bounds{start.x,start.y,start.width,start.height};
    const auto include=[&](const odh::UiBitmapRect& r){
        if(r.width<=0||r.height<=0)return;
        const int right=std::max(bounds.Right(),r.x+r.width),bottom=std::max(bounds.Bottom(),r.y+r.height);
        bounds.X=std::min(bounds.X,r.x);bounds.Y=std::min(bounds.Y,r.y);
        bounds.W=right-bounds.X;bounds.H=bottom-bounds.Y;
    };
    include(geometry.title);
    if(geometry.tall)include(geometry.artwork);
    for(std::size_t i=0;i<geometry.labels.size();++i){
        include(geometry.labels[i]);
        const auto& meter=geometry.meters[i];
        // Five chevrons reach 20 scaled pixels on either side. Negative
        // arrows can extend left of the panel itself; retain their backdrop.
        const int margin=int(std::ceil(20.0*meter.height/5.0))+1;
        include({meter.x-margin,meter.y,meter.width+2*margin,meter.height});
    }
    return Clip(canvas,bounds);
}
inline odh_host::MotivePanelResult DrawNeeds(Canvas& canvas,odh::RasterFrame& scratch,
        const odh_host::StatusHud& status,std::uint8_t language,
        const odh::BitmapImage* art,const odh_host::OriginalControlPanelLayout& layout,
        const std::array<std::string,8>* labels,const std::string* heading,
        const odh_host::OriginalMotivePanelGeometry& geometry,const std::array<int,8>& arrows){
    const auto bounds=NeedsPaintBounds(canvas,geometry);
    Raster(canvas,scratch,bounds);
    const auto result=odh_host::draw_motive_panel(scratch,status,language,art,&layout,labels,heading,&geometry,&arrows);
    Copy(scratch,canvas,bounds);
    return result;
}

// Static glyphs and artwork can be retained independently of the live bars
// where the original's interleaved draw order cannot cause overlaps.
inline bool SeparateNeedsLayers(const odh_host::OriginalMotivePanelGeometry& geometry) {
    for(size_t i=0;i<geometry.meters.size();++i) {
        const auto& bar=geometry.meters[i];
        const int margin=int(std::ceil(20.0*bar.height/5.0))+1;
        for(size_t j=i+1;j<geometry.labels.size();++j) {
            const auto& label=geometry.labels[j];
            if(bar.x-margin<label.x+label.width && label.x<bar.x+bar.width+margin &&
                bar.y<label.y+label.height && label.y<bar.y+bar.height)return false;
        }
    }
    return true;
}

// Lives with the immutable localized artwork and labels for one data root.
// Compare the underlying pixels as well as the values: UI art can be
// translucent and the world behind the panel may have moved since last time.
class NeedsPanelCache {
public:
    bool draw(Canvas& canvas,odh::RasterFrame& scratch,const odh_host::StatusHud& status,
            std::uint8_t language,const odh::BitmapImage* art,const odh_host::OriginalControlPanelLayout& layout,
            const std::array<std::string,8>* labels,const std::string* heading,
            const odh_host::OriginalMotivePanelGeometry& geometry,const std::array<int,8>& arrows,bool layered=false){
        const auto area=NeedsPaintBounds(canvas,geometry);
        canvas.MarkHudCoverage(area);
        const auto count=size_t(area.W)*area.H;
        // The two rectangles together occupy at most 256 KiB.
        if(!count || count>32768){
            valid=false;static_valid=false;
            DrawNeeds(canvas,scratch,status,language,art,layout,labels,heading,geometry,arrows);
            return false;
        }
        // Geometry is derived solely from the viewport, the language and the
        // original artwork. Pet and human panels have separate label tables.
        // On the authored panel the meter colors are constant. The precise
        // live value affects only the integer length of its green fill.
        std::array<int,8> meters{},visible_arrows{};
        for(size_t i=0;i<meters.size();++i){
            const std::optional<int16_t> value=i<7?(status.needs?std::optional<int16_t>((*status.needs)[i]):std::nullopt):status.room_score;
            meters[i]=value?int(geometry.meters[i].width*((std::clamp<int>(*value,-100,100)+100)/200.0)):-1;
            visible_arrows[i]=value?std::clamp(arrows[i],-300,300):0;
#if defined(__vita__)
            if(!FSO::Common::VitaHudTrace::Quantize){
                meters[i]=value?int(*value):std::numeric_limits<int>::min();
                visible_arrows[i]=arrows[i];
            }
#endif
        }
        bool sameBackdrop=valid && width==canvas.Width && height==canvas.Height && last_language==language &&
            area.X==last_area.X && area.Y==last_area.Y && area.W==last_area.W && area.H==last_area.H &&
            last_labels==labels && last_heading==heading && last_art==art && last_transparent==canvas.IsTransparentFrame();
        const auto row=[&](int y){return canvas.Px.data()+size_t(area.Y+y)*canvas.Width+area.X;};
        for(int y=0;sameBackdrop && y<area.H;++y)
            sameBackdrop=std::memcmp(row(y),background.data()+size_t(y)*area.W,size_t(area.W)*4)==0;
        const bool matches=sameBackdrop && last_arrows==visible_arrows && last_meters==meters;
        if(matches){
#if defined(__vita__)
            if(FSO::Common::VitaHudTrace::Enabled)++FSO::Common::VitaHudTrace::Current.NeedsHits;
#endif
            for(int y=0;y<area.H;++y)
                std::memcpy(row(y),painted.data()+size_t(y)*area.W,size_t(area.W)*4);
            return true;
        }
#if defined(__vita__)
        if(FSO::Common::VitaHudTrace::Enabled)++FSO::Common::VitaHudTrace::Current.NeedsMisses;
#endif
        valid=false;
        background.resize(count);
        painted.resize(count);
        for(int y=0;y<area.H;++y)
            std::memcpy(background.data()+size_t(y)*area.W,row(y),size_t(area.W)*4);
        const bool useLayers=layered && SeparateNeedsLayers(geometry);
        bool layersDrawn=false;
        if(useLayers) try {
            const auto render=[&](odh_host::MotivePanelLayer part) {
                return odh_host::draw_motive_panel_layers(scratch,status,language,art,&layout,labels,heading,&geometry,&arrows,part);
            };
            if(!sameBackdrop || !static_valid) {
                Raster(canvas,scratch,area);
                render(odh_host::MotivePanelLayer::Static);
                static_pixels.resize(count);
                for(int y=0;y<area.H;++y)
                    detail::Export(scratch.pixels.data()+size_t(area.Y+y)*canvas.Width+area.X,
                        static_pixels.data()+size_t(y)*area.W,area.W);
                static_valid=true;
            } else {
                scratch.width=canvas.Width;scratch.height=canvas.Height;
                scratch.preserve_alpha=canvas.IsTransparentFrame();scratch.pixels.resize(canvas.Px.size());
                for(int y=0;y<area.H;++y)
                    detail::Import(static_pixels.data()+size_t(y)*area.W,
                        scratch.pixels.data()+size_t(area.Y+y)*canvas.Width+area.X,area.W);
            }
            render(odh_host::MotivePanelLayer::Meters);
            Copy(scratch,canvas,area);
            layersDrawn=true;
        } catch(const std::bad_alloc&) {
            static_valid=false;
            std::vector<std::uint32_t>().swap(static_pixels);
        }
        if(!layersDrawn) {
            static_valid=false;
            DrawNeeds(canvas,scratch,status,language,art,layout,labels,heading,geometry,arrows);
        }
        for(int y=0;y<area.H;++y)
            std::memcpy(painted.data()+size_t(y)*area.W,row(y),size_t(area.W)*4);
        width=canvas.Width; height=canvas.Height; last_area=area; last_language=language; last_art=art;
        last_labels=labels; last_heading=heading; last_arrows=visible_arrows;
        last_meters=meters;last_transparent=canvas.IsTransparentFrame();valid=true;
        return false;
    }
private:
    bool valid=false,static_valid=false,last_transparent=false;
    int width=0,height=0;
    Rect last_area;
    std::uint8_t last_language=0;
    const std::array<std::string,8>* last_labels=nullptr;
    const std::string* last_heading=nullptr;
    const odh::BitmapImage* last_art=nullptr;
    std::array<int,8> last_arrows{};
    std::array<int,8> last_meters{};
    std::vector<std::uint32_t> background,painted,static_pixels;
};
}}
#endif
