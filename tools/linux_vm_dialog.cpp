#include "original_win_button.hpp"
#include "linux_vm_dialog.hpp"
#include "original_button_state.hpp"

#include "linux_text_renderer.hpp"
#include "odh/ui_bitmap.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <stdexcept>

namespace odh_host {
namespace {
using Color=std::array<std::uint8_t,4>;

void fill(odh::RasterFrame& frame,std::int32_t x,std::int32_t y,
          std::int32_t width,std::int32_t height,Color color) {
    const auto left=std::clamp<std::int64_t>(x,0,frame.width);
    const auto top=std::clamp<std::int64_t>(y,0,frame.height);
    const auto right=std::clamp<std::int64_t>(static_cast<std::int64_t>(x)+width,0,frame.width);
    const auto bottom=std::clamp<std::int64_t>(static_cast<std::int64_t>(y)+height,0,frame.height);
    for(auto row=top;row<bottom;++row)for(auto column=left;column<right;++column)
        frame.pixels[static_cast<std::size_t>(row)*frame.width+static_cast<std::size_t>(column)]=color;
}

std::int32_t input_height(const VmMessageDialogLayout& layout){return layout.height<180?22:30;}
std::int32_t input_y(const VmMessageDialogLayout& layout){return layout.ok_y-input_height(layout)-8;}
void draw_scroll_status(odh::RasterFrame& frame,const VmMessageDialogLayout& layout,
        const TextOverlayResult& page,std::uint8_t language,std::uint8_t type,bool portable) {
    if(page.line_count<=page.visible_lines)return;
    TextOverlayStyle style;style.x=layout.x+18;style.height=18;style.font_size_px=11;style.padding=1;
    style.foreground={246,244,231,255};style.background={68,72,75,0};
    if(type==3) {
        style.y=layout.ok_y+6;style.width=layout.ok_x-style.x-4;
    }else {style.y=layout.ok_y-24;style.width=layout.width-36;}
    if(style.width<40)return;
    const auto text=std::to_string(page.first_line+1)+"-"+
        std::to_string(page.first_line+page.visible_lines)+"/"+std::to_string(page.line_count)+
        (portable ? "  D-pad / swipe" : "  PgUp/PgDn");
    (void)draw_text_overlay(frame,text,language,style);
}
}

namespace {
constexpr int choice_row_height=22;
constexpr int content_margin=18;
constexpr int tutorial_margin=22;
constexpr int tutorial_hint_font=17;
constexpr int tutorial_lesson_font=16;
constexpr int authored_lesson_margin=21;
constexpr int dialog_image_gap=12;
constexpr int tutorial_image_gap=18;
constexpr int picture_margin=21;
constexpr int picture_gap=18;
constexpr int picture_title_font=20;
constexpr int picture_body_font=17;
constexpr int picture_button_width=100;
constexpr int picture_button_height=33;
constexpr int picture_measure_limit=8192;
constexpr int confirmation_margin=16;
constexpr int confirmation_title_padding=2;
constexpr int confirmation_text_gap=8;
constexpr int confirmation_font=21;
constexpr int confirmation_response_font=23;
constexpr int authored_response_tracking=1;

int message_offset(bool compact,bool hint,bool has_title,bool authored){
    if(compact)return has_title?26:6;
    if(hint)return has_title?46:authored?authored_lesson_margin:tutorial_margin;
    return has_title?40:16;
}

struct IllustratedTextFlow {
    std::size_t prefix_bytes=0,prefix_draw_bytes=0;
    int prefix_height=0,tail_y=0,tail_height=0,total_height=0;
};
IllustratedTextFlow illustrated_text_flow(std::string_view text,std::uint8_t language,
        int font,int narrow_width,int full_width,int overlap,bool lesson,
        decltype(TextOverlayBackend::measure) measure_text){
    struct Cache {
        std::string text;std::uint8_t language;int font,narrow,full,overlap;bool lesson;
        decltype(TextOverlayBackend::measure) measure_text;
        IllustratedTextFlow flow;
    };
    static thread_local std::optional<Cache> cache;
    if(cache&&cache->text==text&&cache->language==language&&cache->font==font&&
       cache->narrow==narrow_width&&cache->full==full_width&&cache->overlap==overlap&&
       cache->lesson==lesson&&cache->measure_text==measure_text)return cache->flow;
    IllustratedTextFlow flow;
    if(text.empty())return flow;
    const auto measure=[&](std::string_view part,int width){return part.empty()?0:
        measure_text(part,language,font,width).height;};
    const int exclusion=lesson?overlap+tutorial_image_gap:overlap;
    int exclusion_height=0;
    if(exclusion>0){
        const int line_height=std::max(1,measure_text("Ag",language,font,0).height);
        // Desktop lessons reserve breathing room below the illustration and
        // snap its exclusion to the closest complete text row, ties down.
        const int rows=lesson?(2*exclusion+line_height-1)/(2*line_height):
            (exclusion+line_height-1)/line_height;
        const int top_height=rows*line_height;
        exclusion_height=top_height;
        std::vector<std::size_t> boundaries{0};
        for(std::size_t at=1;at<text.size();++at)
            if((static_cast<unsigned char>(text[at])&0xc0)!=0x80)boundaries.push_back(at);
        boundaries.push_back(text.size());
        std::size_t low=0,high=boundaries.size()-1;
        while(low<high){const auto middle=low+(high-low+1)/2;
            if(narrow_width>0&&measure(text.substr(0,boundaries[middle]),narrow_width)<=top_height)low=middle;
            else high=middle-1;
        }
        auto cut=boundaries[low];
        const auto space=[](char c){return c==' '||c=='\t'||c=='\r'||c=='\n';};
        if(cut&&cut<text.size()&&!space(text[cut])&&!space(text[cut-1])){
            const auto previous=text.find_last_of(" \t\r\n",cut-1);
            const auto word_begin=previous==std::string_view::npos?0:previous+1;
            const auto next=text.find_first_of(" \t\r\n",cut);
            const auto word_end=next==std::string_view::npos?text.size():next;
            // A normal word moves intact to the wide region; genuinely long
            // words retain the renderer's character-wrap behavior, UTF8-safe.
            if(measure_text(text.substr(word_begin,word_end-word_begin),language,font,0).width<=narrow_width)
                cut=word_begin;
        }
        while(cut<text.size()&&(text[cut]==' '||text[cut]=='\t'))++cut;
        if(cut<text.size()&&text[cut]=='\r')++cut;
        if(cut<text.size()&&text[cut]=='\n')++cut;
        flow.prefix_bytes=cut;flow.prefix_draw_bytes=cut;
        if(cut<text.size()){
            while(flow.prefix_draw_bytes&&(text[flow.prefix_draw_bytes-1]==' '||text[flow.prefix_draw_bytes-1]=='\t'))--flow.prefix_draw_bytes;
            if(flow.prefix_draw_bytes&&text[flow.prefix_draw_bytes-1]=='\n')--flow.prefix_draw_bytes;
            if(flow.prefix_draw_bytes&&text[flow.prefix_draw_bytes-1]=='\r')--flow.prefix_draw_bytes;
        }
        flow.prefix_height=measure(text.substr(0,flow.prefix_draw_bytes),narrow_width);
    }
    if(flow.prefix_bytes<text.size()){
        flow.tail_y=std::max(flow.prefix_height,lesson?exclusion_height:overlap+2);
        flow.tail_height=measure(text.substr(flow.prefix_bytes),full_width);
    }
    flow.total_height=flow.tail_height?flow.tail_y+flow.tail_height:flow.prefix_height;
    cache=Cache{std::string(text),language,font,narrow_width,full_width,overlap,lesson,measure_text,flow};return flow;
}

struct PicturePopup {
    int art_width,art_height,title_height,body_y;
    decltype(TextOverlayBackend::measure) measure_body;
    decltype(TextOverlayBackend::measure) measure_title;
};

PicturePopup picture_popup_metrics(const odh::DialogState& state,
        std::uint8_t language,const VmDialogAppearance& appearance) {
    const auto measure_title=appearance.title_text?appearance.title_text->measure:measure_text_overlay;
    const auto measure_body=appearance.body_text?appearance.body_text->measure:measure_text_overlay;
    const auto title_height=state.prompt.title.empty()?0:
        measure_title("Ag",language,picture_title_font,0).height;
    const auto& art=*appearance.illustration;
    return {int(art.width),int(art.height),
        title_height,picture_margin+(title_height?title_height+picture_gap:0),measure_body,measure_title};
}

VmMessageDialogLayout picture_popup_layout(int fw,int fh,const odh::DialogState& state,
        std::uint8_t language,const VmDialogAppearance& appearance) {
    const auto popup=picture_popup_metrics(state,language,appearance);
    const int width_limit=fw-2*picture_margin;
    const int art_width=std::min(popup.art_width,width_limit-picture_gap-72);
    const double scale=std::min({1.0,double(art_width)/popup.art_width,
        double(fh-4*picture_margin-picture_button_height)/popup.art_height});
    const int slot_width=std::max(1,int(popup.art_width*scale));
    const int slot_height=std::max(1,int(popup.art_height*scale));
    const auto title=state.prompt.title;
    const int title_width=title.empty()?0:popup.measure_title(title,language,picture_title_font,0).width+4;
    const auto count=static_cast<int>(vm_dialog_button_count(state.instruction.operands[5]));
    const int minimum=std::min(picture_measure_limit,std::max(count*(picture_button_width+30),
        title.empty()?slot_width:slot_width+picture_gap+std::max(1,title_width)));
    const int image_end=picture_margin+slot_height;
    const auto body=state.prompt.message;
    const auto height_for=[&](int width) {
        const auto flow=illustrated_text_flow(body,language,picture_body_font,
            width-slot_width-picture_gap,width,image_end-popup.body_y,false,popup.measure_body);
        return std::max(image_end,popup.body_y+flow.total_height)+
            picture_gap+picture_button_height+picture_margin;
    };
    const auto aspect=[&](int width){return double(width+2*picture_margin)/height_for(width);};
    // With a heading beside the picture, wrap first at the width of that
    // row. The purely illustrated body uses the ordinary starting width.
    // Find the preferred width before fitting it to the viewport. Clipping a
    // measurement trial early changes the result even if the dialog fits.
    constexpr double target=2.0;
    const int initial=title.empty()?std::max(300,minimum):minimum;
    int width=initial;
    const double initial_aspect=aspect(initial);
    if(std::abs(initial_aspect-target)>.05){
        int low=initial,high=initial;
        while(aspect(high)<target && high<picture_measure_limit)high=std::min(picture_measure_limit,2*high);
        for(int i=0;i<9 && aspect(low)>target && low>minimum;++i)low=std::max(minimum,low/2);
        for(int i=0;i<9 && high-low>20;++i){
            const int mid=(low+high)/2;
            if(aspect(mid)<target)low=mid;
            else high=mid;
        }
        width=std::abs(aspect(low)-target)<std::abs(aspect(high)-target)?low:high;
    }
    width=std::min(width,width_limit);
    const int height=std::min(height_for(width),fh-2*picture_margin);
    const int button_width=std::min(picture_button_width,width/count);
    const int button_gap=(width-count*button_width)/(count+1);
    width+=2*picture_margin;
    const int x=(fw-width)/2,y=(fh-height)/2;
    return {x,y,width,height,x+picture_margin+button_gap,
        y+height-picture_margin-picture_button_height,button_width,picture_button_height,
        {x+picture_margin,y+picture_margin,slot_width,slot_height},
        uint8_t(count),slot_width+picture_gap,image_end};
}

VmMessageDialogLayout confirmation_layout(int fw,int fh,const odh::DialogState& state,
        std::uint8_t language,const VmDialogAppearance& appearance) {
    const auto measure=appearance.body_text?appearance.body_text->measure:measure_text_overlay;
    const auto text=[&](std::string_view label,int column=0) {
        return measure(label,language,confirmation_font,column);
    };
    const auto& prompt=state.prompt;
    if(prompt.title.size()>4096 || prompt.message.size()>4096)
        throw std::invalid_argument("dialog text outside layout budget");
    const int margin=confirmation_margin;
    const int title_width=prompt.title.empty()?0:text(prompt.title).width+2*confirmation_title_padding;
    const int title_height=prompt.title.empty()?0:text(prompt.title).height+2*confirmation_title_padding;
    const int line_height=text("Ag").height;
    int column=std::max(200-2*margin,title_width);
    // Allow an ordinary sentence to fit on one line before measuring its
    // height. Longer descriptions keep their wrapped text at the last width.
    if(text(prompt.message,column).height>line_height)column=column*3/2;
    if(text(prompt.message,column).height>line_height)column=column*4/3;

    const int count=static_cast<int>(vm_dialog_button_count(state.instruction.operands[5]));
    const int frame_width=appearance.button_strip?int(appearance.button_strip->width/4):65;
    const int frame_height=appearance.button_strip?int(appearance.button_strip->height):33;
    const int padding=std::max(0,2*((frame_width-1)/2-10));
    const auto measure_response=appearance.response_text?appearance.response_text->measure:measure_text_overlay;
    const auto response_width=[&](std::string_view label) {
        return label.empty()?0:measure_response(label,language,confirmation_response_font,0).width+
            (appearance.response_text?authored_response_tracking:0);
    };
    const int label_width=std::max({response_width(prompt.yes),response_width(prompt.no),response_width(prompt.cancel)});
    const int width_limit=fw-2*margin;
    const int button_width=std::min(std::max(100,label_width+padding),
        (width_limit-(count+3)*margin)/count);
    const int width=std::min(width_limit,std::max(column+2*margin,count*button_width+(count+3)*margin));
    const int body_height=text(prompt.message,std::min(column,width-2*margin)).height;
    const int height=std::min(fh-2*margin,title_height+body_height+frame_height+3*margin+confirmation_text_gap);
    const int x=(fw-width)/2,y=(fh-height)/2;
    const int gap=(width-2*margin-count*button_width)/(count+1);
    VmMessageDialogLayout layout{x,y,width,height,x+margin+gap,y+height-margin-frame_height,
        button_width,frame_height,{},uint8_t(count)};
    layout.response_stride=button_width+gap;
    layout.confirmation_title_height=title_height;
    return layout;
}

odh::UiBitmapRect illustration_extent(int fw,int fh,const odh::DialogState& state,const VmDialogAppearance& appearance){
    const auto* image=appearance.illustration;
    if(!image||!image->width||!image->height)return {};
    const bool compact=fh<240;
    const int rows=std::min<std::size_t>(4,state.prompt.choices.size());
    const auto max_width=std::min(appearance.tutorial_corner?563:520,fw-32),max_height=std::min(312,fh-32);
    constexpr int text_column_min=72;
    const int image_gap=appearance.tutorial_hint&&!compact?tutorial_image_gap:dialog_image_gap;
    const auto w=max_width-2*content_margin-image_gap-text_column_min;
    const auto h=max_height-(compact?8:content_margin)-(appearance.tutorial_hint?0:33)-(compact?8:12)-8-
        (state.instruction.operands[5]==3?36:0)-(rows?rows*choice_row_height+8:0);
    if(w<1||h<1)return {};
    const double scale=std::min({1.0,double(w)/image->width,double(h)/image->height});
    return {0,0,
        std::max(1,int(image->width*scale)),std::max(1,int(image->height*scale))};
}
VmMessageDialogLayout content_layout(int fw,int fh,const odh::DialogState& state,
        std::uint8_t language,const VmDialogAppearance& appearance){
    const bool compact=fh<240;
    const bool tutorial_card=appearance.tutorial_card||appearance.tutorial_hint;
    const bool desktop_lesson=appearance.tutorial_hint&&!compact;
    const bool authored=appearance.body_text!=nullptr;
    const auto measure_body=authored?appearance.body_text->measure:measure_text_overlay;
    const int fontsize=compact?11:desktop_lesson?tutorial_lesson_font:
        tutorial_card?tutorial_hint_font:(appearance.tutorial_corner?19:15);
    const auto& title=state.prompt.title;const auto& message=state.prompt.message;
    if(title.size()>4096||message.size()>4096)throw std::invalid_argument("dialog text outside layout budget");
    const int rows=std::min<std::size_t>(4,state.prompt.choices.size());
    const int count=appearance.tutorial_hint?0:
        state.instruction.operands[5]==10&&appearance.phonebook_cancel_button?2:static_cast<int>(vm_dialog_button_count(state.instruction.operands[5]));
    const int button_w=count>1?104:92;
    const int max_w=std::min(appearance.tutorial_corner?563:520,fw-32);
    const int margin=authored?authored_lesson_margin:tutorial_card?tutorial_margin:content_margin;
    const int controls_min_w=std::max(tutorial_card?260:280,count*(button_w+16)+24);
    auto illustration=illustration_extent(fw,fh,state,appearance);
    const int image_gap=desktop_lesson?tutorial_image_gap:dialog_image_gap;
    const int image_w=illustration.width?illustration.width+image_gap:0;
    const int image_top=compact?8:margin;
    const int min_w=std::min(max_w,authored?
        2*margin+(illustration.width?illustration.width:100):
        std::max(controls_min_w,image_w+2*margin+76));
    const bool input=state.instruction.operands[5]==3;
    const int title_h=title.empty()?0:(compact?22:28);
    const auto wanted_height=[&](int width){
        const int full_width=width-2*margin-(authored?0:2);
        const int column=full_width-image_w;
        const auto body_h=message.empty()?fontsize:illustration.width?
            illustrated_text_flow(message,language,fontsize,column,full_width,
                image_top+illustration.height-message_offset(compact,tutorial_card,!title.empty(),authored),
                desktop_lesson,measure_body).total_height:
            measure_body(message,language,fontsize,std::max(20,column-(desktop_lesson?0:2))).height;
        return 2*margin+(count?43:0)+std::max(title_h+body_h+(authored?9:8),illustration.height)
            +(input?36:0)+(rows?rows*choice_row_height+8:0);
    };
    int width=max_w;
    if(authored){
        // Start with the illustration width (or a text-only minimum). Grow the
        // text area until both sides of the desired aspect have been sampled.
        constexpr double target=2;
        const auto aspect=[&](int candidate){return double(candidate)/wanted_height(candidate);};
        int lo=min_w,hi=min_w;
        double low=aspect(lo),high=low;
        while(hi<max_w&&high<target&&std::abs(low-target)>.05){
            hi=std::min(max_w,2*hi-2*margin);
            high=aspect(hi);
        }
        if(high>=target){
            while(hi-lo>20){
                const int mid=lo+(hi-lo)/2;
                const auto ratio=aspect(mid);
                if(ratio<target){lo=mid;low=ratio;}
                else {hi=mid;high=ratio;}
            }
        }
        width=std::abs(low-target)<std::abs(high-target)?lo:hi;
    }else if(desktop_lesson){
        // Choose the closer shape across the ratio, since a wrap can cause a
        // discontinuous jump in height. Keep an initial fit within tolerance.
        const auto aspect=[&](int candidate){return double(candidate)/wanted_height(candidate);};
        constexpr double target=2;
        width=std::clamp(300,min_w,max_w);
        const double initial=aspect(width);
        if(std::abs(initial-target)>.05){
            int lo=initial<target?width:min_w;
            int hi=initial<target?max_w:width;
            while(hi-lo>20){
                const int mid=lo+(hi-lo)/2;
                if(aspect(mid)<target)lo=mid;
                else hi=mid;
            }
            width=std::abs(aspect(lo)-target)<std::abs(aspect(hi)-target)?lo:hi;
        }
    }else if(tutorial_card&&!compact){
        // The DVD's observed lesson cards are about twice as wide as tall.
        // Fit the localized text to that shape, within the available viewport.
        int lo=min_w,hi=max_w;
        while(lo<hi){
            const int mid=lo+(hi-lo)/2;
            if(mid>=2*wanted_height(mid))hi=mid;
            else lo=mid+1;
        }
        width=lo;
    }else if(!appearance.tutorial_corner){
        const auto title_w=title.empty()?0:measure_text_overlay(title,language,fontsize).width;
        const auto text_w=message.empty()?0:measure_text_overlay(message,language,fontsize).width;
        const int pref=std::max(title_w,std::min(480,text_w)*2/3+image_w)+2*margin;
        width=std::clamp(pref,min_w,max_w);
    }
    const int height=std::clamp(wanted_height(width),std::min(126,fh-32),std::min(312,fh-32));
    const int x=appearance.tutorial_corner?fw-width:(fw-width)/2,y=appearance.tutorial_corner?0:(fh-height)/2;
    const int bw=count?std::min(button_w,(width-24)/count-8):0;
    if(illustration.width){illustration.x=x+margin;illustration.y=y+image_top;}
    return {x,y,width,height,x+(width-bw)/2,y+height-(compact?8:12)-(count?33:0),bw,count?33:0,
            illustration,uint8_t(count)};
}
}

std::optional<VmMessageDialogLayout> vm_message_dialog_layout(
        std::uint32_t fw,std::uint32_t fh,const odh::DialogState& state,
        std::uint8_t language,const VmDialogAppearance& appearance){
    if(fw<240||fh<160||fw>8192||fh>8192)return {};
    if(appearance.confirmation&&fw>=640&&fh>=240)
        return confirmation_layout(fw,fh,state,language,appearance);
    const bool picture=appearance.picture_popup&&fh>=240&&appearance.illustration&&
        appearance.illustration->width&&appearance.illustration->height&&state.instruction.operands[5]<=2;
    if(!appearance.tutorial_card&&!appearance.tutorial_hint&&!picture)
        return content_layout(fw,fh,state,language,appearance);

    struct MeasuredLayout {
        unsigned width,height,art_width,art_height;
        std::uint8_t language,type;
        std::size_t choices;
        bool corner,hint,picture;
        const TextOverlayBackend* body_text;
        const TextOverlayBackend* title_text;
        std::string title,message;
        VmMessageDialogLayout layout;
    };
    static thread_local std::optional<MeasuredLayout> previous;
    const auto* art=appearance.illustration;
    const unsigned aw=art?art->width:0,ah=art?art->height:0;
    const auto type=state.instruction.operands[5];
    const auto choices=state.prompt.choices.size();
    if(previous&&previous->width==fw&&previous->height==fh&&previous->art_width==aw&&previous->art_height==ah&&
       previous->language==language&&previous->type==type&&previous->choices==choices&&
       previous->corner==appearance.tutorial_corner&&previous->hint==appearance.tutorial_hint&&
       previous->picture==picture&&
       previous->body_text==appearance.body_text&&
       previous->title_text==appearance.title_text&&
       previous->title==state.prompt.title&&
       previous->message==state.prompt.message)return previous->layout;
    const auto layout=picture?picture_popup_layout(fw,fh,state,language,appearance):
        content_layout(fw,fh,state,language,appearance);
    previous=MeasuredLayout{fw,fh,aw,ah,language,type,choices,appearance.tutorial_corner,appearance.tutorial_hint,
        picture,appearance.body_text,appearance.title_text,
        state.prompt.title,state.prompt.message,layout};
    return layout;
}

bool vm_message_dialog_ok_hit(const VmMessageDialogLayout& layout,
        std::int32_t x,std::int32_t y) noexcept {
    return x>=layout.ok_x&&y>=layout.ok_y&&x<layout.ok_x+layout.ok_width&&
        y<layout.ok_y+layout.ok_height;
}

std::string expand_vm_dialog_local_references(std::string_view input,
        const std::vector<std::int16_t>& locals) {
    if(input.size()>4096)throw std::invalid_argument("VM dialog text exceeds its byte budget");
    std::string output;
    output.reserve(input.size());
    for(std::size_t cursor=0;cursor<input.size();){
        if(input[cursor]!='$'){
            output.push_back(input[cursor++]);
            continue;
        }
        std::size_t marker=cursor;
        if(input.compare(cursor,8,"$$Local:")==0){
            output.push_back('$');
            ++marker;
        }
        if(input.compare(marker,7,"$Local:")!=0)
            throw std::invalid_argument("VM dialog contains an unsupported string marker");
        const auto first_digit=marker+7;
        auto end=first_digit;
        while(end<input.size()&&input[end]>='0'&&input[end]<='9')++end;
        if(end==first_digit)throw std::invalid_argument("VM dialog Local reference has no index");
        std::size_t index=0;
        const auto parsed=std::from_chars(input.data()+first_digit,input.data()+end,index);
        if(parsed.ec!=std::errc{}||parsed.ptr!=input.data()+end||index>=locals.size())
            throw std::invalid_argument("VM dialog Local reference is outside the saved frame");
        output+=std::to_string(locals[index]);
        cursor=end;
        if(output.size()>4096)throw std::invalid_argument("expanded VM dialog text exceeds its byte budget");
    }
    return output;
}

static void draw_original_dialog_panel(odh::RasterFrame& frame,const VmMessageDialogLayout& l,
        const odh::BitmapImage& tiles){
    if(tiles.width!=36||tiles.height!=36)
        throw odh::FormatError("original popup tile atlas must be 36 by 36");
    constexpr int side=12;
    const int xs[]={l.x,l.x+side,l.x+l.width-side,l.x+l.width};
    const int ys[]={l.y,l.y+side,l.y+l.height-side,l.y+l.height};
    for(int row=0;row<3;++row)for(int column=0;column<3;++column)
        for(int y=ys[row];y<ys[row+1];y+=side)for(int x=xs[column];x<xs[column+1];x+=side){
            const int w=std::min(side,xs[column+1]-x),h=std::min(side,ys[row+1]-y);
            odh::blit_color_keyed_bitmap(frame,tiles,{x,y,w,h},
                odh::UiBitmapRect{column*side,row*side,w,h},{255,0,255});
        }
}
static TextOverlayResult draw_dialog_body(odh::RasterFrame& frame,std::string_view title,
        std::string_view message,std::uint8_t language,
        std::size_t first_line,bool text_input,std::optional<int> body_bottom_limit,
        const VmDialogAppearance& appearance,const std::optional<VmMessageDialogLayout>& layout, bool compact_input) {
    if(!layout||frame.pixels.size()!=static_cast<std::size_t>(frame.width)*frame.height||
       title.size()>4096||message.empty()||message.size()>4096)
        throw std::invalid_argument("VM message dialog input is outside its bounded profile");

    if(appearance.panel_tiles)draw_original_dialog_panel(frame,*layout,*appearance.panel_tiles);
    else {
    fill(frame,layout->x,layout->y,layout->width,layout->height,{38,43,48,255});
    fill(frame,layout->x,layout->y,layout->width,4,{82,186,170,255});
    fill(frame,layout->x+1,layout->y+1,layout->width-2,layout->height-2,{68,72,75,255});
    }

    TextOverlayStyle style;
    const bool tutorial_card=appearance.tutorial_card||appearance.tutorial_hint;
    const bool desktop_lesson=appearance.tutorial_hint&&!compact_input;
    const bool authored=appearance.body_text!=nullptr;
    const auto draw_body=authored?appearance.body_text->draw:draw_text_overlay;
    const auto measure_body=authored?appearance.body_text->measure:measure_text_overlay;
    if(layout->response_stride>0){
        style.x=layout->x+confirmation_margin;
        style.y=layout->y+confirmation_margin;
        style.width=layout->width-2*confirmation_margin;
        style.font_size_px=confirmation_font;
        style.background={0,0,0,0};
        if(!title.empty()){
            style.height=layout->confirmation_title_height;
            style.padding=confirmation_title_padding;
            (void)draw_body(frame,title,language,style);
            style.y+=layout->confirmation_title_height+confirmation_text_gap;
        }
        style.padding=0;
        style.height=layout->ok_y-confirmation_margin-style.y;
        style.centered=true;
        style.wrap_lines=true;
        style.first_line=first_line;
        return draw_body(frame,message,language,style);
    }
    const bool picture=layout->picture_inset>0;
    const auto margin=picture?picture_margin:authored?authored_lesson_margin:tutorial_card?tutorial_margin:content_margin;
    style.x=layout->x+margin;style.width=layout->width-2*margin;style.padding=2;
    style.foreground={246,244,231,255};style.background={68,72,75,0};
    const auto icon=layout->illustration;
    if(icon.width)odh::blit_color_keyed_bitmap(frame,*appearance.illustration,icon,
        std::nullopt,{255,0,255});
    if(icon.width){
        const int image_w=picture?layout->picture_inset:
            icon.width+(desktop_lesson?tutorial_image_gap:dialog_image_gap);
        style.x+=image_w;style.width-=image_w;
    }
    int picture_title_height=0;
    if(picture&&!title.empty()){
        const auto draw=appearance.title_text?appearance.title_text->draw:draw_text_overlay;
        const auto measure=appearance.title_text?appearance.title_text->measure:measure_text_overlay;
        picture_title_height=measure("Ag",language,picture_title_font,0).height;
        auto heading=style;
        heading.x-=picture_gap/2;
        heading.y=layout->y+picture_margin;
        heading.height=picture_title_height;
        heading.font_size_px=picture_title_font;
        heading.padding=0;
        heading.centered=true;
        (void)draw(frame,title,language,heading);
    }else if(!title.empty()){
        style.y=layout->y+(compact_input?6:12);style.height=compact_input?20:26;
        style.font_size_px=compact_input?11:(appearance.tutorial_corner?21:15);
        style.centered=appearance.center_title;
        (void)draw_text_overlay(frame,title,language,style);
    }
    style.y=layout->y+(picture?picture_margin+(picture_title_height?picture_title_height+picture_gap:0):
        message_offset(compact_input,tutorial_card,!title.empty(),authored));
    const auto default_bottom=text_input?input_y(*layout)-4:layout->ok_y-4;
    style.height=body_bottom_limit.value_or(default_bottom)-style.y;
    style.font_size_px=picture?picture_body_font:compact_input?11:desktop_lesson?tutorial_lesson_font:
        tutorial_card?tutorial_hint_font:(appearance.tutorial_corner?19:15);
    style.padding=authored||picture?0:1;
    if(style.height<=style.padding*2)throw std::invalid_argument("VM dialog has no room for message text");
    if(icon.width){
        const auto flow=illustrated_text_flow(message,language,style.font_size_px,
            style.width-2*style.padding,layout->width-2*margin-2*style.padding,
            (picture?layout->y+layout->picture_bottom:icon.y+icon.height)-style.y,desktop_lesson,measure_body);
        if(flow.total_height+2*style.padding<=style.height){
            TextOverlayResult complete{};complete.line_count=0;complete.visible_lines=0;
            const auto append=[&](const TextOverlayResult& part){
                complete.glyphs+=part.glyphs;complete.missing_glyphs+=part.missing_glyphs;
                complete.pixels_changed+=part.pixels_changed;complete.line_count+=part.line_count;
                complete.visible_lines+=part.visible_lines;
            };
            style.wrap_lines=true;style.first_line=0;style.centered=false;
            if(flow.prefix_draw_bytes){auto top=style;top.height=flow.prefix_height+2*style.padding;
                append(draw_body(frame,message.substr(0,flow.prefix_draw_bytes),language,top));}
            if(flow.prefix_bytes<message.size()){auto tail=style;
                tail.x=layout->x+margin;tail.width=layout->width-2*margin;
                tail.y+=flow.tail_y;tail.height=flow.tail_height+2*style.padding;
                append(draw_body(frame,message.substr(flow.prefix_bytes),language,tail));}
            complete.first_line=0;complete.max_first_line=0;complete.has_more=false;return complete;
        }
    }
    if(!text_input&&!body_bottom_limit&&style.height>=48&&
       measure_body(message,language,style.font_size_px,style.width-2*style.padding).height>
            style.height-2*style.padding)style.height-=20;
    style.wrap_lines=true;style.first_line=first_line;
    // Genuine overflow/compact input retains the existing complete, scrollable
    // text column instead of dropping words to force the illustrated layout.
    style.centered=!icon.width&&!tutorial_card;
    const auto page=draw_body(frame,message,language,style);

    return page;
}

namespace {
odh::UiBitmapRect response_box(const VmMessageDialogLayout& l,std::size_t count,std::size_t index){
    if(index>=count)return {};
    const int width=l.ok_width;
    if(l.response_stride>0)
        return {l.ok_x+static_cast<int>(index)*l.response_stride,l.ok_y,width,l.ok_height};
    if(l.picture_inset>0){
        const int gap=(l.width-2*picture_margin-static_cast<int>(count)*width)/static_cast<int>(count+1);
        return {l.ok_x+static_cast<int>(index)*(width+gap),l.ok_y,width,l.ok_height};
    }
    const int gap=std::min(width/2,(l.width-static_cast<int>(count)*width)/static_cast<int>(count+1));
    const int total=count*width+(count-1)*gap;
    return {l.x+(l.width-total)/2+static_cast<int>(index)*(width+gap),l.ok_y,width,l.ok_height};
}
void draw_response(odh::RasterFrame& frame,odh::UiBitmapRect box,std::string_view label,
        std::uint8_t language,bool focused,const VmDialogAppearance& appearance,bool disabled=false,std::size_t index=0){
    if(label.empty()||label.size()>4096)throw std::invalid_argument("VM dialog response label outside bounds");
    if(const auto* strip=appearance.button_strip){
        if(strip->width!=260||strip->height!=33)throw odh::FormatError("invalid original WinBtn strip");
        const bool hover=appearance.response_pointer&&box.contains((*appearance.response_pointer)[0],(*appearance.response_pointer)[1]);
        // Keyboard focus colors the caption but does not depress the artwork.
        const auto state=original_button_frame(!disabled,false,hover,appearance.pressed_response==index);
        if(!draw_original_win_button(frame,*strip,box,state))
            odh::blit_color_keyed_bitmap(frame,*strip,box,odh::UiBitmapRect{int(state)*65,0,65,33},{255,0,255});
    }else{
        fill(frame,box.x,box.y,box.width,box.height,focused?Color{137,107,59,255}:Color{102,76,43,255});
    }
    TextOverlayStyle style;style.x=box.x;style.y=box.y;style.width=box.width;style.height=box.height;
    style.font_size_px=appearance.confirmation?confirmation_response_font:14;style.padding=2;style.background={0,0,0,0};
    style.centered=true;
    const bool hover=appearance.response_pointer&&box.contains((*appearance.response_pointer)[0],(*appearance.response_pointer)[1]);
    const bool caption_focus=appearance.response_pointer?hover:focused;
    style.foreground=disabled?Color{128,128,128,255}:appearance.button_strip&&caption_focus?Color{255,255,0,255}:Color{255,250,231,255};
    const auto draw=appearance.response_text?appearance.response_text->draw:draw_text_overlay;
    (void)draw(frame,label,language,style);
}
}

TextOverlayResult draw_vm_message_dialog(odh::RasterFrame& frame,std::string_view title,
        std::string_view message,std::string_view ok_label,std::uint8_t language,std::size_t first_line,
        bool text_input,std::optional<int> body_bottom_limit,const VmDialogAppearance& appearance){
    odh::DialogState state;state.prompt.title=title;state.prompt.message=message;
    state.instruction.operands[5]=text_input?3:0;
    const auto bounds=vm_message_dialog_layout(frame.width,frame.height,state,language,appearance);
    const auto page=draw_dialog_body(frame,title,message,language,first_line,text_input,body_bottom_limit,appearance,bounds,frame.height<240);
    const auto layout=*bounds;
    draw_response(frame,response_box(layout,1,0),ok_label,language,false,appearance);
    if(!body_bottom_limit)draw_scroll_status(frame,layout,page,language,text_input?3:0,appearance.portable_scroll_hint);
    return page;
}

std::string expand_vm_dialog_text(std::string_view input,const VmDialogSubstitution& substitute){return odh::expand_dialog_text(input,substitute);}
namespace {
int choice_rows(const VmMessageDialogLayout& layout) {
    return std::max(1,(layout.ok_y-layout.y-90)/choice_row_height);
}
int choice_top(const VmMessageDialogLayout& layout) {
    return layout.ok_y-4-choice_rows(layout)*choice_row_height;
}
}
std::size_t vm_dialog_choice_index(const odh::DialogState& state,int delta) {
    const auto& choices=state.prompt.choices;
    if(choices.empty())return 0;
    auto current=std::find_if(choices.begin(),choices.end(),[&](const auto& c){
        return std::to_string(c.value)==state.input;
    });
    const auto count=static_cast<int>(choices.size());
    const int index=current==choices.end()?0:static_cast<int>(current-choices.begin());
    return static_cast<std::size_t>((index+delta%count+count)%count);
}
std::optional<std::size_t> vm_dialog_choice_hit(const VmMessageDialogLayout& layout,
        const odh::DialogState& state,int x,int y) {
    const int top=choice_top(layout);
    if(x<layout.x+18||x>=layout.x+layout.width-18||y<top||y>=layout.ok_y-4)return {};
    const auto rows=static_cast<std::size_t>(choice_rows(layout));
    const auto index=vm_dialog_choice_index(state)/rows*rows+(y-top)/choice_row_height;
    if(index>=state.prompt.choices.size())return {};
    return index;
}
std::optional<odh::UiBitmapRect> vm_dialog_choice_rect(const VmMessageDialogLayout& layout,const odh::DialogState& state,std::size_t index){
    const auto rows=std::size_t(choice_rows(layout));const auto start=vm_dialog_choice_index(state)/rows*rows;
    if(index<start||index>=start+rows||index>=state.prompt.choices.size())return {};
    return odh::UiBitmapRect{layout.x+18,choice_top(layout)+int(index-start)*choice_row_height,layout.width-36,choice_row_height};
}
odh::UiBitmapRect vm_dialog_button_rect(const VmMessageDialogLayout& l,std::uint8_t,std::size_t index){return response_box(l,l.response_count,index);}
std::size_t vm_dialog_button_count(std::uint8_t type) noexcept {return type==1?2U:type==2?3U:1U;}
std::optional<std::uint8_t> vm_dialog_button_hit(const VmMessageDialogLayout& layout,std::uint8_t,std::int32_t x,std::int32_t y) noexcept {
    const auto count=layout.response_count;
    for(std::size_t n=0;n<count;++n)
        if(response_box(layout,count,n).contains(x,y))return static_cast<std::uint8_t>(n);
    return {};
}
static TextOverlayResult paint_vm_dialog(odh::RasterFrame& frame,const odh::DialogState& state,
        std::uint8_t language,std::size_t first_line,const VmDialogAppearance& appearance,
        const std::optional<VmMessageDialogLayout>& layout, bool compact){
    const auto type=state.instruction.operands[5];
    const auto default_label=[](std::string_view supplied,std::string_view fallback){
        return supplied.empty()?fallback:supplied;
    };
    const auto cancel=default_label(appearance.cancel,language==14?"Cancelar":"Cancel");
    std::string_view first=state.prompt.yes;
    if(first.empty())first=type==1||type==2?default_label(appearance.yes,"Yes"):default_label(appearance.ok,"OK");
    if(odh::dialog_selector_type(type)&&state.prompt.choices.empty()&&!(type==10&&appearance.phonebook_cancel_button))
        first=state.prompt.cancel.empty()?cancel:std::string_view(state.prompt.cancel);
    const auto has_rows=layout&&odh::dialog_selector_type(type)&&!state.prompt.choices.empty();
    const auto page=draw_dialog_body(frame,state.prompt.title,state.prompt.message.empty()?" ":state.prompt.message,
        language,first_line,type==3,has_rows?std::optional<int>(choice_top(*layout)):std::nullopt,appearance,layout,compact);
    if(!layout)return page;
    const auto count=layout->response_count;
    const std::array<std::string_view,3> labels{{first,
        type==10&&appearance.phonebook_cancel_button?(state.prompt.cancel.empty()?cancel:std::string_view(state.prompt.cancel)):(state.prompt.no.empty()?default_label(appearance.no,"No"):std::string_view(state.prompt.no)),
        state.prompt.cancel.empty()?cancel:std::string_view(state.prompt.cancel)}};
    const bool contact_selected=std::any_of(state.prompt.choices.begin(),state.prompt.choices.end(),[&](const auto& c){return std::to_string(c.value)==state.input;});
    for(std::size_t n=0;n<count;++n)
        draw_response(frame,response_box(*layout,count,n),labels[n],language,
            !appearance.confirmation&&n==state.selected_button,appearance,
            type==10&&appearance.phonebook_cancel_button&&n==0&&!contact_selected,n);
    TextOverlayStyle style;style.font_size_px=14;style.padding=2;style.foreground={255,250,231,255};
    style.background={0,0,0,0};
    if(odh::dialog_selector_type(type)&&!state.prompt.choices.empty()){
        const int rows=choice_rows(*layout);
        const auto selected=vm_dialog_choice_index(state);
        const auto start=selected/rows*rows;
        const int top=choice_top(*layout);
        fill(frame,layout->x+18,top,layout->width-36,rows*choice_row_height,{46,52,57,255});
        style.x=layout->x+18;style.width=layout->width-36;style.height=choice_row_height;
        style.font_size_px=13;style.wrap_lines=false;
        for(int row=0;row<rows;++row){
            const auto index=start+row;
            if(index>=state.prompt.choices.size())break;
            style.y=top+row*choice_row_height;
            if(index==selected&&(!(type==10&&appearance.phonebook_cancel_button)||contact_selected))fill(frame,style.x,style.y,style.width,style.height,{102,76,43,255});
            (void)draw_text_overlay(frame,state.prompt.choices[index].label,language,style);
        }
        // The paired native phone-book buttons occupy the entire bottom row;
        // the existing keyboard hint must not paint across Call/Cancel.
        if(type==10&&appearance.phonebook_cancel_button)return page;
        style.y=layout->ok_y;style.width=layout->ok_x-style.x-4;
        const auto position=std::to_string(selected+1)+" / "+std::to_string(state.prompt.choices.size());
        (void)draw_text_overlay(frame,position+"   Tab   Esc",language,style);
        return page;
    }
    if(type==3){
        const auto y=input_y(*layout);const auto height=input_height(*layout);
        fill(frame,layout->x+18,y,layout->width-36,height,{27,31,35,255});
        style.x=layout->x+20;style.y=y;style.width=layout->width-40;style.height=height;
        (void)draw_text_overlay(frame,state.input+"|",language,style);
    }
    draw_scroll_status(frame,*layout,page,language,type,appearance.portable_scroll_hint);
    return page;
}

TextOverlayResult draw_vm_dialog(odh::RasterFrame& frame,const odh::DialogState& state,
        std::uint8_t language,std::size_t first_line,const VmDialogAppearance& appearance){
    const auto layout=vm_message_dialog_layout(frame.width,frame.height,state,language,appearance);
    return paint_vm_dialog(frame,state,language,first_line,appearance,layout,frame.height<240);
}

TextOverlayResult draw_vm_dialog_tile(odh::RasterFrame& tile,const odh::DialogState& state,
        std::uint8_t language,std::size_t first_line,VmDialogAppearance appearance,
        VmMessageDialogLayout layout,bool compact_display){
    if(tile.width!=std::uint32_t(layout.width) || tile.height!=std::uint32_t(layout.height))
        throw std::invalid_argument("VM dialog tile must match its measured bounds");
    if(appearance.response_pointer){
        const auto x=(*appearance.response_pointer)[0],y=(*appearance.response_pointer)[1];
        if(x<layout.x || y<layout.y || x>=layout.x+layout.width || y>=layout.y+layout.height)
            appearance.response_pointer.reset();
        else appearance.response_pointer=std::array<int,2>{{x-layout.x,y-layout.y}};
    }
    layout.ok_x-=layout.x;layout.ok_y-=layout.y;
    layout.illustration.x-=layout.x;layout.illustration.y-=layout.y;
    layout.x=0;layout.y=0;
    return paint_vm_dialog(tile,state,language,first_line,appearance,layout,compact_display);
}


} // namespace odh_host
