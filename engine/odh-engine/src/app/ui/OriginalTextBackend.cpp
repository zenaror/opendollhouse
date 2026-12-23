/* SPDX-License-Identifier: MPL-2.0 */
#include "app/ui/OriginalTextBackend.h"
#ifndef __3DS__
#include "app/front/TS1Font.h"
#include "app/front/CompactText.h"
#include "linux_text_renderer.hpp"
#include "linux_text_codec.hpp"
#include <algorithm>
#include <cstdlib>
#include <list>
#include <limits>
#include <stdexcept>
#include <tuple>

namespace simapp { namespace original {
namespace {
struct EncodedText {
    std::string bytes;
    size_t glyphs = 0, missing = 0;
    bool utf8 = false;
};

EncodedText Encode(std::string_view text) {
    if (auto bytes = front::CompactFontBytes(text)) {
        const auto glyphs = std::count_if(bytes->begin(), bytes->end(), [](unsigned char c) { return c >= 32; });
        return {std::move(*bytes), size_t(glyphs), 0, false};
    }
    const auto counts = front::CountUTF8Glyphs(text);
    return {std::string(text), counts.visible, counts.missing, true};
}

front::TS1Size Font(int pixels) {
    constexpr front::TS1Size sizes[]={front::TS1Size::S9,front::TS1Size::S10,
        front::TS1Size::S11,front::TS1Size::S12,front::TS1Size::S14,
        front::TS1Size::S16,front::TS1Size::S20};
    auto best=sizes[0];int distance=std::numeric_limits<int>::max();
    for(auto size:sizes){const int delta=std::abs(front::TextH(size)-pixels);
        if(delta<distance){best=size;distance=delta;}}
    return best;
}

std::string OverlayFontBytes(std::string text, bool wrap) {
    if (wrap) {
        // CR and CRLF each delimit one paragraph, just like LF.
        size_t written = 0;
        for (size_t read = 0; read < text.size(); ++read) {
            const char c = text[read];
            if (c == '\r' && read + 1 < text.size() && text[read + 1] == '\n') continue;
            text[written++] = c == '\r' ? '\n' : c;
        }
        text.resize(written);
    } else {
        for (char& c : text) if (c == '\r' || c == '\n') c = ' ';
    }
    return text;
}

odh_host::TextOverlayExtent Measure(std::string_view text,uint8_t,int pixels,int wrap) {
    const auto font = Font(pixels);
    const auto encoded = Encode(text);
    const int available = wrap > 0 ? wrap : std::numeric_limits<int>::max() / 2;
    const int lineHeight = std::max(1, front::TextH(font));
    int width = 0;
    if (encoded.utf8) {
        if (wrap <= 0) return {front::TextWidthUTF8(font, front::FitOverlayUTF8(font, encoded.bytes, available)),
                               lineHeight};
        const auto lines = front::WrapOverlayUTF8(font, encoded.bytes, available);
        for (const auto& line : lines) width = std::max(width, front::TextWidthUTF8(font, line));
        return {width, int(lines.size()) * lineHeight};
    }
    auto bytes = OverlayFontBytes(encoded.bytes, wrap > 0);
    if (wrap <= 0) return {front::TextW(font, bytes), lineHeight};
    const auto lines = front::Wrap(font, bytes, available, true);
    for (const auto& line : lines) width = std::max(width, front::TextW(font, line));
    return {width, int(lines.size()) * lineHeight};
}
std::vector<odh_host::TextOverlayLineRange> MeasureLines(std::string_view text, uint8_t language, int pixels, int width) {
    const int lineHeight = std::max(1, front::TextH(Font(pixels)));
    const auto extent = Measure(text, language, pixels, width);
    std::vector<odh_host::TextOverlayLineRange> ranges;
    ranges.reserve(size_t(extent.height / lineHeight));
    for (int y = 0; y < extent.height; y += lineHeight)
        ranges.push_back({y, y + lineHeight});
    return ranges;
}
std::string TutorialBytes(std::string_view text, uint8_t language) {
    auto bytes = odh_host::utf8_to_legacy_text(text, language);
    std::replace(bytes.begin(), bytes.end(), '\t', ' ');
    return bytes;
}

template<const front::TS1Font* (*face_provider)()>
odh_host::TextOverlayExtent MeasureAuthored(std::string_view text,uint8_t language,int,int width) {
    if(text.empty())return {};
    const auto& face=*face_provider();
    const auto bytes=TutorialBytes(text,language);
    // A heading may consist of spaces. Its unwrapped advance still sets
    // the initial text well beside the illustration.
    if(width<=0&&bytes.find('\n')==std::string::npos)return {face.Width(bytes),face.LineHeight()};
    const auto lines=front::Wrap(face,bytes,width>0?width:std::numeric_limits<int>::max()/2);
    int extent=0;
    for(const auto& line:lines)extent=std::max(extent,face.Width(line));
    return {extent,int(lines.size())*face.LineHeight()};
}

struct TextKey {
    std::string bytes;
    bool utf8=false;
    const front::TS1Font* authored=nullptr;
    unsigned generation=0;
    uint8_t language=1;
    int fontSize=0,width=0,height=0,padding=0;
    bool wrap=false,centered=false,right=false;
    size_t first=0;
    std::optional<int> scroll;
    std::array<uint8_t,4> foreground{};
    bool operator==(const TextKey& other)const{
        return std::tie(bytes,utf8,authored,generation,language,fontSize,width,height,padding,wrap,centered,right,first,scroll,foreground)==
            std::tie(other.bytes,other.utf8,other.authored,other.generation,other.language,other.fontSize,other.width,other.height,
                other.padding,other.wrap,other.centered,other.right,other.first,other.scroll,other.foreground);
    }
};
struct TextPlan {
    TextKey key;
    odh_host::TextOverlayResult result;
    // Each glyph operation has the same source RGB. Retain a local pixel
    // index and its exact effective alpha in one word (the maximum surface
    // admits fewer than 2^19 pixels).
    std::vector<uint32_t> blends;
    size_t bytes()const{return blends.capacity()*sizeof(uint32_t)+key.bytes.capacity();}
};
thread_local bool retainedTextEnabled=false;
thread_local RetainedTextStats retainedStats;
thread_local std::list<TextPlan> retainedText;

static uint32_t PackPixel(const std::array<uint8_t,4>& pixel){return RGBA(pixel[0],pixel[1],pixel[2],pixel[3]);}
static std::array<uint8_t,4> UnpackPixel(uint32_t packed){
    return {uint8_t(packed),uint8_t(packed>>8),uint8_t(packed>>16),uint8_t(packed>>24)};
}

odh_host::TextOverlayResult ReplayText(const TextPlan& plan,odh::RasterFrame& frame,const odh_host::TextOverlayStyle& style){
    auto result=plan.result;result.pixels_changed=0;
    const auto source=PackPixel(plan.key.foreground)&0x00ffffffu;
    for(size_t first=0;first<plan.blends.size();){
        const auto index=plan.blends[first]>>8;
        const int x=style.x+int(index%unsigned(style.width)),y=style.y+int(index/unsigned(style.width));
        size_t end=first+1;
        while(end<plan.blends.size()&&(plan.blends[end]>>8)==index)++end;
        if(x>=0&&y>=0&&x<int(frame.width)&&y<int(frame.height)){
            auto& target=frame.pixels[size_t(y)*frame.width+x];
            auto packed=PackPixel(target);
            for(size_t n=first;n<end;++n)Canvas::BlendPx(packed,source|((plan.blends[n]&255u)<<24));
            const auto next=UnpackPixel(packed);
            if(next!=target){target=next;++result.pixels_changed;}
        }
        first=end;
    }
    return result;
}

bool ValidateTextPlan(std::vector<Canvas::BlendOperation>& blends,const Canvas& canvas,
        const std::vector<uint32_t>& background,const odh::RasterFrame& frame,
        const odh_host::TextOverlayStyle& style,int padding,size_t actualChanges){
    const auto inner=[&](const Canvas::BlendOperation& op){
        const int x=int(op.index%unsigned(style.width)),y=int(op.index/unsigned(style.width));
        return x>=padding&&y>=padding&&x<style.width-padding&&y<style.height-padding;
    };
    blends.erase(std::remove_if(blends.begin(),blends.end(),[&](const auto& op){return !inner(op);}),blends.end());
    std::stable_sort(blends.begin(),blends.end(),[](const auto& a,const auto& b){return a.index<b.index;});
    size_t changed=0;
    for(size_t first=0;first<blends.size();){
        const auto index=blends[first].index;
        auto pixel=background[index];size_t end=first;
        do{Canvas::BlendPx(pixel,blends[end].color);++end;}while(end<blends.size()&&blends[end].index==index);
        if(pixel!=canvas.Px[index])return false;
        const int x=style.x+int(index%unsigned(style.width)),y=style.y+int(index/unsigned(style.width));
        if(x>=0&&y>=0&&x<int(frame.width)&&y<int(frame.height)&&pixel!=background[index])++changed;
        first=end;
    }
    return changed==actualChanges;
}

void StoreTextPlan(TextPlan plan){
    constexpr size_t maxBytes=2*1024*1024,maxEntries=128;
    const auto bytes=plan.bytes();if(bytes>maxBytes)return;
    while(!retainedText.empty()&&(retainedText.size()>=maxEntries||retainedStats.retainedBytes+bytes>maxBytes)){
        retainedStats.retainedBytes-=retainedText.back().bytes();retainedText.pop_back();
    }
    retainedText.push_front(std::move(plan));retainedStats.retainedBytes+=bytes;
}

odh_host::TextOverlayResult DrawEncoded(odh::RasterFrame& frame,const EncodedText& encoded,
        odh_host::TextOverlayStyle style,const front::TS1Font* authored=nullptr, uint8_t language=1) {
    odh_host::TextOverlayResult result;
    if(style.width<=0 || style.height<=0 || style.width>3840 || style.height>2160 ||
       frame.pixels.size()!=uint64_t(frame.width)*frame.height)return result;
    std::optional<TextKey> key;
    std::vector<Canvas::BlendOperation> blends;
    if(retainedTextEnabled&&style.background[3]==0&&encoded.bytes.size()<=1024&&style.width<=800&&style.height<=600){
        try {
            key=TextKey{encoded.bytes,encoded.utf8,authored,front::FontGeneration(),language,style.font_size_px,
                style.width,style.height,style.padding,style.wrap_lines,style.centered,style.right_aligned,
                style.first_line,style.pixel_scroll_y,style.foreground};
            const auto found=std::find_if(retainedText.begin(),retainedText.end(),[&](const auto& plan){return plan.key==*key;});
            if(found!=retainedText.end()){
                ++retainedStats.hits;
                retainedText.splice(retainedText.begin(),retainedText,found);
                return ReplayText(retainedText.front(),frame,style);
            }
            ++retainedStats.misses;
            blends.reserve(std::min<size_t>(32768,size_t(style.width)*style.height));
        }catch(const std::bad_alloc&){key.reset();}
    }
    result.glyphs=encoded.glyphs;result.missing_glyphs=encoded.missing;
    const auto font=Font(style.font_size_px);
    const int height=authored?authored->LineHeight():std::max(1,front::TextH(font));
    const int padding=std::clamp(style.padding,0,std::min(style.width,style.height)/2);
    const int innerWidth=std::max(1,style.width-2*padding),innerHeight=std::max(0,style.height-2*padding);
    std::vector<std::string> lines;
    std::vector<front::UTF8Line> unicode;
    if (authored) lines = front::Wrap(*authored, encoded.bytes, innerWidth);
    else if (encoded.utf8) {
        if (style.wrap_lines) unicode = front::WrapOverlayUTF8(font, encoded.bytes, innerWidth);
        else unicode.push_back(front::FitOverlayUTF8(font, encoded.bytes, innerWidth));
    }
    else {
        auto bytes = OverlayFontBytes(encoded.bytes, style.wrap_lines);
        if (style.wrap_lines) lines = front::Wrap(font, bytes, innerWidth, true);
        else lines.push_back(front::Fit(font, bytes, innerWidth));
    }
    result.line_count = lines.size() + unicode.size();
    const size_t rows = std::max<size_t>(1, innerHeight / height);
    result.max_first_line = result.line_count > rows ? result.line_count - rows : 0;
    result.first_line = std::min(style.first_line, result.max_first_line);
    int offset = int(result.first_line) * height;
    if (style.pixel_scroll_y) {
        offset = std::clamp(*style.pixel_scroll_y, 0, std::max(0, int(result.line_count) * height - innerHeight));
        result.first_line = size_t(offset / height);
    }
    Canvas canvas(style.width,style.height);
    for(int y=0;y<style.height;++y)for(int x=0;x<style.width;++x) {
        const int sx=style.x+x,sy=style.y+y;
        if(sx>=0&&sy>=0&&sx<int(frame.width)&&sy<int(frame.height)) {
            const auto& p=frame.pixels[size_t(sy)*frame.width+sx];canvas.Px[size_t(y)*style.width+x]=RGBA(p[0],p[1],p[2],p[3]);
        }
    }
    const auto& bg=style.background;canvas.FillRect(0,0,style.width,style.height,RGBA(bg[0],bg[1],bg[2],bg[3]));
    const auto background=canvas.Px;const auto& fg=style.foreground;
    if(key)canvas.BeginBlendTrace(blends);
    result.visible_lines=0;
    for (size_t index = result.first_line; index < result.line_count; ++index) {
        const int y = style.wrap_lines ? padding + int(index) * height - offset : (style.height - height) / 2;
        if (y >= style.height - padding) break;
        if (y + height <= padding) continue;
        const auto& line = unicode.empty() ? lines[index] : unicode[index].Visual;
        const int width = authored ? authored->Width(line) :
            !unicode.empty() ? front::TextWidthUTF8(font, unicode[index]) : front::TextW(font, line);
        int x = padding;
        if (style.centered) x += (innerWidth - width) / 2;
        else if (!authored) {
            const bool right = style.right_aligned || language == 12;
            const bool rtl = !unicode.empty() && unicode[index].RightToLeft;
            if (right != rtl) x += innerWidth - width;
        } else if (style.right_aligned) x += innerWidth - width;
        const auto color = RGBA(fg[0], fg[1], fg[2], fg[3]);
        if (authored) authored->Draw(canvas, x, y, line, color);
        else if (!unicode.empty()) front::TextUTF8(canvas, font, x, y, unicode[index], color);
        else front::Text(canvas, font, x, y, line, color);
        ++result.visible_lines;
    }
    result.has_more = style.wrap_lines && offset + innerHeight < int(result.line_count) * height;
    const bool complete=key&&canvas.EndBlendTrace();
    for(int y=0;y<style.height;++y)for(int x=0;x<style.width;++x) {
        const int sx=style.x+x,sy=style.y+y;if(sx<0||sy<0||sx>=int(frame.width)||sy>=int(frame.height))continue;
        const size_t local=size_t(y)*style.width+x;
        const auto pixel=(x<padding||x>=style.width-padding||y<padding||y>=style.height-padding)?background[local]:canvas.Px[local];
        std::array<uint8_t,4> next{uint8_t(pixel),uint8_t(pixel>>8),uint8_t(pixel>>16),uint8_t(pixel>>24)};
        auto& target=frame.pixels[size_t(sy)*frame.width+sx];if(target!=next){target=next;++result.pixels_changed;}
    }
    if(key&&!complete)++retainedStats.overflow;
    if(complete)try{
        const auto rgb=PackPixel(key->foreground)&0x00ffffffu;
        if(ValidateTextPlan(blends,canvas,background,frame,style,padding,result.pixels_changed)&&
           std::all_of(blends.begin(),blends.end(),[&](const auto& op){return (op.color&0x00ffffffu)==rgb;})){
            std::vector<uint32_t> compact;
            compact.reserve(blends.size());
            for(const auto& op:blends)compact.push_back((op.index<<8)|(op.color>>24));
            StoreTextPlan(TextPlan{std::move(*key),result,std::move(compact)});
        }else ++retainedStats.rejected;
    }catch(const std::bad_alloc&){}
    return result;
}
odh_host::TextOverlayResult Draw(odh::RasterFrame& frame,std::string_view text,
                               uint8_t language,odh_host::TextOverlayStyle style) {
    return DrawEncoded(frame,Encode(text),style,nullptr,language);
}
template<const front::TS1Font* (*face_provider)()>
odh_host::TextOverlayResult DrawAuthored(odh::RasterFrame& frame,std::string_view text,
                               uint8_t language,odh_host::TextOverlayStyle style) {
    auto bytes=TutorialBytes(text,language);
    const auto glyphs=std::count_if(bytes.begin(),bytes.end(),[](unsigned char c){return c>=32;});
    return DrawEncoded(frame,{std::move(bytes),size_t(glyphs),0},style,face_provider());
}
template<const front::TS1Font* (*face_provider)()>
const odh_host::TextOverlayBackend* AuthoredTextBackend(std::string_view text,uint8_t language) {
    // The asset is a single-byte Western font. Keep the host shaper for text
    // that requires other code pages or glyphs absent from that font.
    if(language>11&&language!=14)return nullptr;
    const auto* face=face_provider();
    if(!face)return nullptr;
    try {
        auto bytes=TutorialBytes(text,language);
        for(auto& c:bytes)if(c=='\r'||c=='\n')c=' ';
        if(!face->CanDraw(bytes))return nullptr;
    }catch(const std::invalid_argument&){
        return nullptr;
    }
    static const odh_host::TextOverlayBackend backend{MeasureAuthored<face_provider>,DrawAuthored<face_provider>};
    return &backend;
}
}
odh_host::TextOverlayBackend GameFontTextBackend() { return {Measure,Draw,MeasureLines}; }
void EnableRetainedText(bool enabled){
    retainedTextEnabled=enabled;
    if(!enabled){retainedText.clear();retainedStats={};}
}
RetainedTextStats GetRetainedTextStats(){return retainedStats;}
const odh_host::TextOverlayBackend* TutorialBodyTextBackend(std::string_view text,uint8_t language) {
    return AuthoredTextBackend<front::TutorialBodyFont>(text,language);
}
const odh_host::TextOverlayBackend* PictureDialogTitleTextBackend(std::string_view text,uint8_t language) {
    return AuthoredTextBackend<front::PictureDialogTitleFont>(text,language);
}
const odh_host::TextOverlayBackend* ConfirmationTextBackend(std::string_view text,uint8_t language) {
    return AuthoredTextBackend<front::ConfirmationFont>(text,language);
}
void InstallTextBackendIfNeeded() {
    if(!odh_host::text_overlay_backend_available())odh_host::set_text_overlay_backend(GameFontTextBackend());
}
}}
#else
namespace simapp { namespace original { void InstallTextBackendIfNeeded() {} }}
#endif
