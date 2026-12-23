/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — a tiny 32-bit software canvas for the UI (both screens).
// Pixels use the same packing as FSO::LotView::Framebuffer: R | G<<8 | B<<16 | A<<24 (bytes R,G,B,A).
// Platform code converts a canvas to the console framebuffer format (src/platform/3ds/main.cpp)
// or to PNG (src/tools/sim3ds_host.cpp).
#pragma once
#include "odh/hud_packet.hpp"
#include <array>
#include <cstdint>
#include <vector>
#include <string>
#include <memory>

namespace simapp {
#ifndef __3DS__
namespace native_hud { struct DrawList; }
#endif

inline uint32_t RGBA(int r, int g, int b, int a = 255) {
    return (uint32_t)(r & 255) | ((uint32_t)(g & 255) << 8) | ((uint32_t)(b & 255) << 16) | ((uint32_t)(a & 255) << 24);
}

struct Rect {
    int X = 0, Y = 0, W = 0, H = 0;
    Rect() {}
    Rect(int x, int y, int w, int h) : X(x), Y(y), W(w), H(h) {}
    bool Contains(int px, int py) const { return px >= X && py >= Y && px < X + W && py < Y + H; }
    int Right() const { return X + W; }
    int Bottom() const { return Y + H; }
};

class Canvas {
public:
    struct BlendOperation {std::uint32_t index,color;};
    // Optional bounded recording of glyph blends in their original order.
    // The caller reserves capacity; overflowing disables recording only.
    void BeginBlendTrace(std::vector<BlendOperation>& trace){blendTrace_=&trace;traceOverflow_=false;}
    bool EndBlendTrace(){blendTrace_=nullptr;return !traceOverflow_;}
    class ScaleSamples {
        friend class Canvas;
        void Prepare(int sw, int sh, int dw, int dh);
        std::vector<std::array<int, 2>> columns_, rows_;
        int sourceWidth_ = 0, sourceHeight_ = 0;
    };

    int Width = 0, Height = 0;
    std::vector<uint32_t> Px;

    Canvas() {}
    Canvas(int w, int h) { Resize(w, h); }
    void Resize(int w, int h) { Width = w; Height = h; Px.assign((size_t)w * h, RGBA(0, 0, 0)); InvalidateHudCoverage();
#ifndef __3DS__
        _NativeHud.reset();_PreviousNativeHud.reset();
#endif
    }

    void Clear(uint32_t c);
    // The portable world lives on the GPU. Compose the HUD into a separate
    // premultiplied surface; intermediate artwork keeps its ordinary format.
    void BeginTransparentFrame();
    static void EndTransparentFrame();
    class TransparentScope {
        uintptr_t Begin,End;
    public:
        explicit TransparentScope(Canvas& canvas):Begin(transparentBegin_),End(transparentEnd_) {canvas.BeginTransparentFrame();}
        ~TransparentScope(){transparentBegin_=Begin;transparentEnd_=End;}
        TransparentScope(const TransparentScope&)=delete;
        TransparentScope& operator=(const TransparentScope&)=delete;
    };

    bool IsTransparentFrame() const { return !Px.empty() && IsTransparentPixel(Px.front()); }
    // Optional conservative bounds of writes after the transparent HUD clear.
    // Direct pixel producers mark their destination before writing it.
    static constexpr int HudCellWidth=64,HudCellHeight=32;
    void EnableHudCoverage(bool enabled) { _HudCoverageEnabled=enabled;InvalidateHudCoverage(); }
    void EnableHudPackets(bool enabled) { _HudPacketsEnabled=enabled;_HudStatic={};InvalidateHudCoverage(); }
    bool WantsHudPackets() const { return _HudCoverageValid && _HudPacketsEnabled; }
#ifndef __3DS__
    void EnableNativeHud(bool enabled) { _NativeHudEnabled=enabled;_NativeHud.reset();_PreviousNativeHud.reset(); }
    bool WantsNativeHud() const { return _NativeHudEnabled && IsTransparentFrame(); }
    void PublishNativeHud(std::shared_ptr<const native_hud::DrawList> list);
    std::shared_ptr<const native_hud::DrawList> NativeHud() const { return _NativeHud; }
    void MaterializeNativeHud();
#endif

    const std::vector<odh::HudCellHint>* HudHints() const { return WantsHudPackets()?&_HudHints:nullptr; }
    bool ReplayHudPanel(const void* owner,uint64_t version,const Rect& area);
    void HintHudPanel(const void* owner,uint64_t version,const Rect& area);
    void InvalidateHudCoverage() { _HudCoverageValid=false; }
    const std::vector<uint8_t>* HudCoverage() const { return _HudCoverageValid?&_HudCoverage:nullptr; }
    void MarkHudCoverage(const Rect& area);
    void FillRect(int x, int y, int w, int h, uint32_t c);          // opaque or alpha-blended by c's alpha
    void FillRect(const Rect& r, uint32_t c) { FillRect(r.X, r.Y, r.W, r.H, c); }
    void FillRoundRect(int x, int y, int w, int h, int radius, uint32_t c);
    void FillRoundRect(const Rect& r, int radius, uint32_t c) { FillRoundRect(r.X, r.Y, r.W, r.H, radius, c); }
    void StrokeRect(int x, int y, int w, int h, uint32_t c);
    void StrokeRoundRect(int x, int y, int w, int h, int radius, uint32_t c);
    void GradientV(int x, int y, int w, int h, uint32_t top, uint32_t bottom);
    void Line(int x0, int y0, int x1, int y1, uint32_t c);
    void FillCircle(int cx, int cy, int r, uint32_t c);
    void StrokeCircle(int cx, int cy, int r, uint32_t c);
    void FillTriangle(int x0, int y0, int x1, int y1, int x2, int y2, uint32_t c);
    /// Darkens/tints a region (multiplies colour by mul/256 and adds c).
    void Dim(int x, int y, int w, int h, int mul);
    void Blend(int x, int y, uint32_t c) {
        if ((unsigned)x >= (unsigned)Width || (unsigned)y >= (unsigned)Height) return;
        MarkHudPixel(x,y);
        const auto index=(size_t)y * Width + x;
        RecordBlend(index,c);
        BlendPx(Px[index], c);
    }
    /// Alpha blend of `alpha` (0..255) times colour c (its own alpha is ignored).
    void BlendA(int x, int y, uint32_t c, int alpha) {
        if ((unsigned)x >= (unsigned)Width || (unsigned)y >= (unsigned)Height || alpha <= 0) return;
        MarkHudPixel(x,y);
        uint32_t ca = (uint32_t)((((c >> 24) & 255) * (uint32_t)alpha) / 255);
        const auto index=(size_t)y * Width + x;
        const auto color=(c & 0x00FFFFFFu) | (ca << 24);
        RecordBlend(index,color);
        BlendPx(Px[index],color);
    }
    /// Copies (with scaling, box-averaged) a 32-bit image into dst rect; blend: use the source alpha.
    void BlitScaled(const uint32_t* src, int sw, int sh, const Rect& dst, bool blend = false,
                    ScaleSamples* samples = nullptr);
    /// Maps a destination pixel's center to a source pixel, as sampled by BlitScaled.
    static int CenteredScaleSample(int position, int source, int target);
    /// Copies a 32-bit image at x,y (alpha blended unless opaque).
    void Blit(const uint32_t* src, int sw, int sh, int x, int y, bool blend = true);

    static inline void BlendPx(uint32_t& d, uint32_t c) {
        uint32_t a = c >> 24;
        if (a == 0) return;
        if (a >= 255) { d = c | 0xFF000000u; return; }
        uint32_t ia = 255 - a;
        if (IsTransparentPixel(d)) {
            const uint32_t r = ((c & 255) * a + (d & 255) * ia) / 255;
            const uint32_t g = (((c >> 8) & 255) * a + ((d >> 8) & 255) * ia) / 255;
            const uint32_t b = (((c >> 16) & 255) * a + ((d >> 16) & 255) * ia) / 255;
            const uint32_t alpha = a + ((d >> 24) * ia) / 255;
            d = r | (g << 8) | (b << 16) | (alpha << 24);
            return;
        }
        uint32_t r = ((c & 255) * a + (d & 255) * ia) / 255;
        uint32_t g = (((c >> 8) & 255) * a + ((d >> 8) & 255) * ia) / 255;
        uint32_t b = (((c >> 16) & 255) * a + ((d >> 16) & 255) * ia) / 255;
        d = r | (g << 8) | (b << 16) | 0xFF000000u;
    }

private:
#ifndef __3DS__
    bool _NativeHudEnabled=false;
    std::shared_ptr<const native_hud::DrawList> _NativeHud,_PreviousNativeHud;
#endif
    bool _HudCoverageEnabled=false,_HudCoverageValid=false;
    int _HudCoverageColumns=0;
    std::vector<uint8_t> _HudCoverage;
    bool _HudPacketsEnabled=false;
    std::vector<odh::HudCellHint> _HudHints;
    struct StaticHudPacket {
        const void* Owner=nullptr;
        uint64_t Version=0;
        int Width=0,Height=0;
        std::vector<odh::HudCellHint> Cells;
    } _HudStatic;
    bool SameHudPacket(const void* owner,uint64_t version) const {
        return _HudStatic.Owner==owner && _HudStatic.Version==version &&
            _HudStatic.Width==Width && _HudStatic.Height==Height;
    }
    void MarkHudPixel(int x,int y) {
        if(_HudCoverageValid) {
            const auto index=size_t(y/HudCellHeight)*_HudCoverageColumns+x/HudCellWidth;
            _HudCoverage[index]=1;
            if(_HudPacketsEnabled)_HudHints[index]={};
        }
    }
    inline static thread_local uintptr_t transparentBegin_ = 0, transparentEnd_ = 0;
    static bool IsTransparentPixel(const uint32_t& pixel) {
        const auto address = reinterpret_cast<uintptr_t>(&pixel);
        return transparentBegin_ && address >= transparentBegin_ && address < transparentEnd_;
    }
    std::vector<BlendOperation>* blendTrace_=nullptr;
    bool traceOverflow_=false;
    void RecordBlend(std::size_t index,std::uint32_t color){
        if(!blendTrace_||!(color>>24))return;
        if(blendTrace_->size()==blendTrace_->capacity()){
            blendTrace_=nullptr;traceOverflow_=true;return;
        }
        blendTrace_->push_back({std::uint32_t(index),color});
    }
};

}
