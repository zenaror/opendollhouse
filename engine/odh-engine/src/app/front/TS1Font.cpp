/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims front end — see TS1Font.h. TS1(sims): new code.
#include "app/front/TS1Font.h"
#include "app/front/ResGraphics.h"
#include "app/Font.h"
#include "app/ui/RetainedRegion.h"
#ifndef __3DS__
#include "app/ui/PortableHudDrawList.h"
#endif
#include <algorithm>
#include <cstdio>

namespace simapp { namespace front {

static inline uint16_t U16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t U32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

bool TS1Font::Load(const std::vector<uint8_t>& d) {
    _Atlas.clear();
    if (d.size() < 64 || d[0] != 'F' || d[1] != 'N' || d[2] != 'T' || d[3] != 'F') return false;
    int count = U16(d.data() + 10);
    uint32_t atlasOff = U32(d.data() + 28);
    if (32 + (size_t)count * 11 > d.size() || atlasOff + 16 > d.size()) return false;
    for (auto& g : _G) g = Glyph();
    int bottom = 0;
    for (int i = 0; i < count; i++) {
        const uint8_t* e = d.data() + 32 + i * 11;
        int ch = U16(e);
        if (ch < 0 || ch > 255) continue;
        Glyph g;
        g.W = e[2]; g.H = e[3]; g.X = U16(e + 4); g.Y = U16(e + 6);
        g.Left = (int8_t)e[8]; g.Right = (int8_t)e[9]; g.Top = (int8_t)e[10];
        _G[ch] = g;
        if (ch > ' ' && ch < 127 && g.H > 1) bottom = std::max(bottom, g.Top + g.H); // ASCII extent (accented capitals reach higher)
    }
    _AtlasW = U16(d.data() + atlasOff + 4);
    _AtlasH = U16(d.data() + atlasOff + 6);
    size_t bytes = ((size_t)_AtlasW * _AtlasH + 1) / 2;
    if (atlasOff + 16 + bytes > d.size()) bytes = d.size() - atlasOff - 16;
    _Atlas.assign(d.begin() + atlasOff + 16, d.begin() + atlasOff + 16 + bytes);
    // line height: the cap/descender extent of the face (e.g. 12 pt -> 17 px)
    _Line = bottom;
    return true;
}

#ifndef __3DS__
bool TS1Font::LoadPanelCounter(const std::vector<uint8_t>& data) {
    if(!Load(data))return false;
    // The DVD counter's captured 0/1 masks and measured field agree with
    // byte 9 as bearing/advance; byte 8 is not a second added bearing.
    for(auto& glyph:_G){glyph.Left=glyph.Right;glyph.Right=0;}
    return true;
}

bool TS1Font::LoadCaption(const std::vector<uint8_t>& data) {
    if(!Load(data))return false;
    // The authored pause face uses glyph width plus bearing for its advance.
    // This matches the original caption's full opaque glyph mask exactly;
    // retain the established metrics of every other registered font.
    for(auto& glyph:_G){glyph.Left=glyph.Right;glyph.Right=0;}
    return true;
}
bool TS1Font::LoadTutorialBody(const std::vector<uint8_t>& data) {
    if(!LoadCaption(data))return false;
    int top=0,bottom=0;
    for(int ch=33;ch<256;++ch){
        const auto& glyph=_G[ch];
        if(ch==160||!glyph.W||!glyph.H)continue;
        top=std::min(top,int(glyph.Top));
        bottom=std::max(bottom,glyph.Top+glyph.H);
    }
    if(bottom<=top){_Atlas.clear();return false;}
    for(int ch=33;ch<256;++ch){
        auto& glyph=_G[ch];
        if(ch==160||!glyph.W||!glyph.H)continue;
        if(glyph.Top-top>127){_Atlas.clear();return false;}
        glyph.Top=int8_t(glyph.Top-top);
    }
    _Line=bottom-top;
    return true;
}
bool TS1Font::CanDraw(const std::string& text) const {
    if(!Loaded() || text.empty())return false;
    for(unsigned char ch:text)if(ch!=' ' && (ch<32 || !_G[ch].W))return false;
    return true;
}
#endif

int TS1Font::Advance(unsigned char ch) const {
    const Glyph& g = _G[ch];
    if (ch == ' ') return g.Top < 0 ? -g.Top : std::max(3, _Line / 4);
    if (g.W == 0) return _G['?'].Left + _G['?'].W + _G['?'].Right;
    return g.Left + g.W + g.Right;
}

int TS1Font::Width(const std::string& s) const {
    int w = 0;
    for (unsigned char ch : s) if (ch >= 32) w += Advance(ch);
    return w;
}

Rect TS1Font::InkBounds(const std::string& text) const {
    int pen=0,left=0,right=0,top=0,bottom=0;
    for(unsigned char ch:text) {
        if(ch<32)continue;
        const auto& g=_G[ch];
        if(ch!=' ' && g.W && g.H) {
            left=std::min(left,pen+g.Left); right=std::max(right,pen+g.Left+g.W);
            top=std::min(top,int(g.Top)); bottom=std::max(bottom,g.Top+g.H);
        }
        pen+=Advance(ch);
    }
    return {left,top,right-left,bottom-top};
}

int TS1Font::Draw(Canvas& c, int x, int y, const std::string& s, uint32_t color) const {
    for (unsigned char ch : s) {
        if (ch < 32) continue; // \r and other control bytes in the game's strings
        const Glyph& g = _G[ch];
        if (ch != ' ' && g.W > 0) {
            int gx = x + g.Left, gy = y + g.Top;
            for (int yy = 0; yy < g.H; yy++) {
                int ay = g.Y + yy;
                if (ay >= _AtlasH) break;
                for (int xx = 0; xx < g.W; xx++) {
                    size_t i = (size_t)ay * _AtlasW + g.X + xx;
                    if ((i >> 1) >= _Atlas.size()) continue;
                    uint8_t b = _Atlas[i >> 1];
                    int v = (i & 1) ? (b & 15) : (b >> 4);
                    if (v) c.BlendA(gx + xx, gy + yy, color, v * 17);
                }
            }
        }
        x += Advance(ch);
    }
    return x;
}

// ---------------------------------------------------------------- registry + fallbacks

static TS1Font g_Fonts[7];
#ifndef __3DS__
static TS1Font g_FamilyCounter;
#endif
static const int kSizes[7] = { 9, 10, 11, 12, 14, 16, 20 };
static bool g_Loaded = false;
static unsigned g_FontGeneration=0;
unsigned FontGeneration(){return g_FontGeneration;}

static int SlotOf(TS1Size s) {
    for (int i = 0; i < 7; i++) if (kSizes[i] == (int)s) return i;
    return 3;
}

bool LoadTS1Fonts() {
    ++g_FontGeneration;
    auto& ui = ResGraphics::Get();
    g_Loaded = false;
    if (!ui.IsOpen()) return false;
    for (int i = 0; i < 7; i++) {
        char name[64];
        snprintf(name, sizeof name, "Fonts/variablesans_%02d.ffn", kSizes[i]);
        if (g_Fonts[i].Load(ui.Raw(name))) g_Loaded = true;
    }
#ifndef __3DS__
    g_FamilyCounter.LoadPanelCounter(ui.Raw("Fonts/variablesans_10.ffn"));
#endif
    return g_Loaded;
}

bool TS1FontsLoaded() { return g_Loaded; }

static FontId Fallback(TS1Size s) {
    if ((int)s <= 10) return FontId::Small;
    if ((int)s <= 12) return FontId::Bold;
    return FontId::Title;
}

static const TS1Font* FontFor(TS1Size s) {
    if (!g_Loaded) return nullptr;
    const TS1Font& f = g_Fonts[SlotOf(s)];
    return f.Loaded() ? &f : nullptr;
}

int TextW(TS1Size s, const std::string& text) {
    if (auto f = FontFor(s)) return f->Width(text);
    return TextWidth(Fallback(s), text);
}

int TextH(TS1Size s) {
    if (auto f = FontFor(s)) return f->LineHeight();
    return LineHeight(Fallback(s));
}

int Text(Canvas& c, TS1Size s, int x, int y, const std::string& text, uint32_t color, uint32_t shadow) {
    if (auto f = FontFor(s)) {
        if ((shadow >> 24) != 0) f->Draw(c, x + 1, y + 1, text, shadow);
        return f->Draw(c, x, y, text, color);
    }
    if ((shadow >> 24) != 0) DrawText(c, Fallback(s), x + 1, y + 1, text, shadow);
    return DrawText(c, Fallback(s), x, y, text, color);
}

void TextCentered(Canvas& c, TS1Size s, const Rect& r, const std::string& text, uint32_t color, uint32_t shadow) {
    int w = TextW(s, text), h = TextH(s);
    Text(c, s, r.X + (r.W - w) / 2, r.Y + (r.H - h) / 2, text, color, shadow);
}

static void DrawPanelLabelWithFont(Canvas& c,const TS1Font* font,TS1Size size,const Rect& box,
                                  const std::string& text,uint32_t color,PanelLabelSlot slot,bool rightAligned) {
#if defined(__vita__) || defined(__SWITCH__)
    if(font) {
        // Independent bounded cells: changing friends must not evict funds.
        // Original font bearings can extend past the nominal label rectangle.
        struct Label {
            original::RetainedRegion pixels;
            std::string text;
            Rect ink;
            int width=0;
            const TS1Font* font=nullptr;
            unsigned generation=0;
            uint32_t color=0;
        };
        static Label labels[3];
        auto& label=labels[static_cast<unsigned>(slot)];
        const bool same=label.font==font && label.generation==g_FontGeneration && label.text==text && label.color==color;
        if(!same) {
            label.ink=font->InkBounds(text);label.width=font->Width(text);
            label.text=text;label.color=color;label.font=font;label.generation=g_FontGeneration;
        }
        const int x=box.X+(rightAligned?box.W-label.width:(box.W-label.width)/2),y=box.Y+(box.H-font->LineHeight())/2;
        auto area=label.ink;area.X+=x;area.Y+=y;
        label.pixels.draw(c,area,same,[&]{font->Draw(c,x,y,text,color);});
        return;
    }
#endif
    const int width=font?font->Width(text):TextW(size,text),height=font?font->LineHeight():TextH(size);
    const int x=box.X+(rightAligned?box.W-width:(box.W-width)/2),y=box.Y+(box.H-height)/2;
    if(font)font->Draw(c,x,y,text,color);else Text(c,size,x,y,text,color);
}

void DrawPanelLabel(Canvas& c,TS1Size size,const Rect& box,const std::string& text,uint32_t color) {
    DrawPanelLabel(c,size,box,text,color,size==TS1Size::S9?PanelLabelSlot::Clock:PanelLabelSlot::Funds);
}

void DrawPanelLabel(Canvas& c,TS1Size size,const Rect& box,const std::string& text,uint32_t color,
                    PanelLabelSlot slot,bool rightAligned) {
    DrawPanelLabelWithFont(c,FontFor(size),size,box,text,color,slot,rightAligned);
}

#ifndef __3DS__
static bool AppendNativeLabelWithFont(native_hud::DrawList& list,const TS1Font* font,
        const Rect& box,const std::string& text,uint32_t color,PanelLabelSlot slot,bool rightAligned) {
    if(!font)return false;
    struct Label {
        const TS1Font* Font=nullptr;
        unsigned Generation=0;
        std::string Text;
        uint32_t Color=0;
        Rect Ink{};
        int TextWidth=0;
        std::shared_ptr<const native_hud::Image> Texture;
    };
    thread_local Label cache[3];
    auto& known=cache[static_cast<unsigned>(slot)];
    try {
        if(known.Font!=font || known.Generation!=g_FontGeneration || known.Text!=text || known.Color!=color) {
            const auto ink=font->InkBounds(text);
            std::shared_ptr<const native_hud::Image> image;
            if(ink.W>0 && ink.H>0) {
                Canvas tile(ink.W,ink.H);
                Canvas::TransparentScope target(tile);
                font->Draw(tile,-ink.X,-ink.Y,text,color);
                image=native_hud::CapturePremultiplied(ink.W,ink.H,tile.Px);
            }
            known={font,g_FontGeneration,text,color,ink,font->Width(text),std::move(image)};
        }
        if(known.Texture) {
            const int x=box.X+(rightAligned?box.W-known.TextWidth:(box.W-known.TextWidth)/2);
            const int y=box.Y+(box.H-font->LineHeight())/2;
            list.Sprites.push_back({known.Texture,x+known.Ink.X,y+known.Ink.Y});
        }
        return true;
    } catch(const std::bad_alloc&) {
        return false;
    }
}
bool AppendNativePanelLabel(native_hud::DrawList& list,TS1Size size,const Rect& box,
        const std::string& text,uint32_t color,PanelLabelSlot slot) {
    return AppendNativeLabelWithFont(list,FontFor(size),box,text,color,slot,false);
}

Rect FamilyFriendsCounterBounds(int canvasHeight) {
    const auto* font=g_Loaded&&g_FamilyCounter.Loaded()?&g_FamilyCounter:FontFor(TS1Size::S10);
    auto width=[&](const char* text){return font?font->Width(text):TextW(TS1Size::S10,text);};
    const int right=178-width("$9,999,999"),w=width("999");
    return {right-w,canvasHeight-22,w,font?font->LineHeight():TextH(TS1Size::S10)};
}

bool AppendNativeFamilyFriends(native_hud::DrawList& list,int canvasHeight,const std::string& text) {
    const auto* font=g_Loaded&&g_FamilyCounter.Loaded()?&g_FamilyCounter:FontFor(TS1Size::S10);
    return AppendNativeLabelWithFont(list,font,FamilyFriendsCounterBounds(canvasHeight),text,
        RGBA(41,231,90),PanelLabelSlot::FamilyFriends,true);
}
void DrawFamilyFriendsCounter(Canvas& c,const std::string& text) {
    const auto* font=g_Loaded&&g_FamilyCounter.Loaded()?&g_FamilyCounter:FontFor(TS1Size::S10);
    // DVD active color 0x29e65e after its RGB565 packing and presentation.
    DrawPanelLabelWithFont(c,font,TS1Size::S10,FamilyFriendsCounterBounds(c.Height),text,
                           RGBA(41,231,90),PanelLabelSlot::FamilyFriends,true);
}

static const TS1Font* OriginalWrappedFace(TS1Font& face,unsigned& loadedGeneration,const char* resource) {
    if(!g_Loaded)return nullptr;
    if(loadedGeneration!=g_FontGeneration){
        face.LoadTutorialBody(ResGraphics::Get().Raw(resource));
        loadedGeneration=g_FontGeneration;
    }
    return face.Loaded()?&face:nullptr;
}

const TS1Font* TutorialBodyFont() {
    static TS1Font face;
    static unsigned generation=0;
    return OriginalWrappedFace(face,generation,"Fonts/variablesans_12.ffn");
}

const TS1Font* PictureDialogTitleFont() {
    static TS1Font face;
    static unsigned generation=0;
    return OriginalWrappedFace(face,generation,"Fonts/variablesans_14.ffn");
}

const TS1Font* ConfirmationFont() {
    static TS1Font face;
    static unsigned generation=0;
    return OriginalWrappedFace(face,generation,"Fonts/variablesans_11.ffn");
}
#endif

template<class Measure>
static std::vector<std::string> WrapLines(const std::string& text,int maxWidth,
                                         Measure measure,bool splitLongWords) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= text.size()) {
        size_t nl = text.find('\n', start);
        std::string para = text.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        if (!para.empty() && para.back() == '\r') para.pop_back();
        std::string line;
        size_t p = 0;
        while (p < para.size()) {
            size_t sp = para.find(' ', p);
            std::string word = para.substr(p, sp == std::string::npos ? std::string::npos : sp - p);
            std::string cand = line.empty() ? word : line + " " + word;
            if (!line.empty() && measure(cand) > maxWidth) { lines.push_back(line); line = word; }
            else line = cand;
            while(splitLongWords && line.size()>1 && measure(line)>maxWidth){
                size_t end=1;
                while(end<line.size()&&measure(line.substr(0,end+1))<=maxWidth)++end;
                lines.push_back(line.substr(0,end));
                line.erase(0,end);
            }
            if (sp == std::string::npos) break;
            p = sp + 1;
        }
        lines.push_back(line);
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    return lines;
}

std::vector<std::string> Wrap(TS1Size s, const std::string& text, int maxWidth, bool splitLongWords) {
    return WrapLines(text,maxWidth,[s](const std::string& line){return TextW(s,line);},splitLongWords);
}

#ifndef __3DS__
std::vector<std::string> Wrap(const TS1Font& font,const std::string& text,int maxWidth) {
    return WrapLines(text,maxWidth,[&font](const std::string& line){return font.Width(line);},true);
}
#endif

std::string Fit(TS1Size s, const std::string& text, int maxWidth) {
    if (TextW(s, text) <= maxWidth) return text;
    std::string t = text;
    while (!t.empty() && TextW(s, t + "...") > maxWidth) t.pop_back();
    return t + "...";
}

}}
