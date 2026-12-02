/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#ifndef __3DS__
#include "app/ui/OriginalPresentation.h"
#include "app/ui/OriginalTextEncoding.h"
#include "app/Input.h"
#include "ui_hover.hpp"
#include "original_tooltip_view.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
namespace simapp {
// One instance per presentation context; callers supply the authentic name,
// stable target identity and current modal/focus/selection facts.
class OriginalHover {
    odh_host::UiHover Hover{odh_host::UiHoverConfig{500}};
    // Only the opaque tooltip is retained. Copy it onto the current scene each
    // frame so animation underneath never becomes part of the saved image.
    Canvas image_;
    std::string text_;
    int width_=0,height_=0;
    uint32_t foreground_=0;
    uint8_t language_=0;
    uint64_t delay_ms_=500;
    std::optional<std::chrono::steady_clock::time_point> reveal_start_;
    uint64_t reveal_target_=0;
    Rect covered_;
    Canvas underlay_;
public:
    void DiscardUnderlay() { covered_ = {}; }
    void RestoreUnderlay(Canvas& canvas) {
        if (covered_.W > 0) canvas.Blit(underlay_.Px.data(), covered_.W, covered_.H, covered_.X, covered_.Y, false);
        DiscardUnderlay();
    }
    void Clear(){Hover.clear();text_.clear();reveal_start_.reset();}
    void SetDelayMs(uint64_t delay){
        if(delay==delay_ms_)return;
        delay_ms_=delay;Hover=odh_host::UiHover(odh_host::UiHoverConfig{delay});text_.clear();reveal_start_.reset();
    }
    std::optional<odh_host::UiHoverTarget> Resolve(const AppInput& in,const std::string& name,
              uint64_t target,uint64_t context,uint64_t selection,Rect bounds,bool modal=false,bool focused=true,bool enabled=true){
        odh_host::UiHoverInput input;
        input.pointer=std::array<int32_t,2>{in.TouchX,in.TouchY};
        input.context=context;input.selection=selection;input.modal=modal;input.focused=focused;input.enabled=enabled;
        input.button_down=in.Touching;input.focused=focused&&!in.PointerCancelled;input.interacted=in.TouchDown||in.TouchUp||in.MouseRightDown||in.WheelY;
        std::optional<odh_host::UiHoverTarget> candidate;
        if(!name.empty())candidate=odh_host::UiHoverTarget{target,{bounds.X,bounds.Y,bounds.W,bounds.H},name};
        const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        return Hover.update(uint64_t(now),candidate,input);

    }
    void Draw(Canvas& canvas,const AppInput& in,const std::string& name,
              uint64_t target,uint64_t context,uint64_t selection,Rect bounds,bool modal=false,bool focused=true,bool enabled=true,
              uint32_t foreground=RGBA(0,0,0),unsigned reveal_ms=0,const Rect* mode_pane=nullptr){
        const auto visible=Resolve(in,name,target,context,selection,bounds,modal,focused,enabled);
        if(!visible){
            reveal_start_.reset();
            return;
        }
        double reveal=1;
        if(reveal_ms){
            const auto now=std::chrono::steady_clock::now();
            if(!reveal_start_ || reveal_target_!=target){
                reveal_start_=now;
                reveal_target_=target;
            }
            const double elapsed=std::chrono::duration<double,std::milli>(now-*reveal_start_).count();
            reveal=std::min(1.0,elapsed/reveal_ms);
        }
        const auto language=original::TextLanguage();
        const std::array<int,2> pointer{in.TouchX,in.TouchY};
        if(text_!=visible->text || language_!=language || width_!=canvas.Width || height_!=canvas.Height ||
            foreground_!=foreground){
            const auto bounds=odh_host::original_tooltip_layout(canvas.Width,canvas.Height,visible->text,language,pointer);
            if(bounds){
                image_.Resize(bounds->width,bounds->height);
                odh::RasterFrame tile{};
                tile.width=image_.Width;tile.height=image_.Height;tile.pixels.resize(image_.Px.size());
                // With the viewport equal to the measured box its origin is (0,0).
                odh_host::draw_original_tooltip(tile,visible->text,language,{0,0},1,
                    {uint8_t(foreground),uint8_t(foreground>>8),uint8_t(foreground>>16),uint8_t(foreground>>24)});
                original::Copy(tile,image_);
            }else image_=Canvas();
            width_=canvas.Width;height_=canvas.Height;language_=language;
            foreground_=foreground;text_=visible->text;
        }
        if(!image_.Px.empty()){
            const auto box=odh_host::position_original_tooltip(width_,height_,image_.Width,image_.Height,pointer);
            // Reveal the cached tooltip from the fixed bottom edge.
            const int rows=reveal==1?image_.Height:int(std::lround(image_.Height*reveal));
            const int skipped=image_.Height-rows;
            if(rows){
                const int y = box.y + skipped;
                if (mode_pane) {
                    const int left = std::max(box.x, mode_pane->X), top = std::max(y, mode_pane->Y);
                    const int right = std::min(box.x + image_.Width, mode_pane->Right());
                    const int bottom = std::min(y + rows, mode_pane->Bottom());
                    if (left < right && top < bottom) {
                        covered_ = Rect(left, top, right-left, bottom-top);
                        original::CaptureRegion(canvas, underlay_, covered_);
                    }
                }
                canvas.Blit(image_.Px.data()+size_t(skipped)*image_.Width,image_.Width,rows,box.x,y,false);
            }
        }
    }

};
}
#endif
