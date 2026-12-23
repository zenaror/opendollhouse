/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
#include "app/Canvas.h"
#ifndef __3DS__
#include "app/ui/PortableHudDrawList.h"
#endif
#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstring>

namespace simapp {

void Canvas::BeginTransparentFrame() {
#ifndef __3DS__
    _NativeHud.reset();
#endif
    std::fill(Px.begin(),Px.end(),0);
    _HudCoverageValid=false;
    if(_HudCoverageEnabled) {
        _HudCoverageColumns=(Width+HudCellWidth-1)/HudCellWidth;
        _HudCoverage.assign(size_t(_HudCoverageColumns)*((Height+HudCellHeight-1)/HudCellHeight),0);
        if(_HudPacketsEnabled)_HudHints.assign(_HudCoverage.size(),{});
        else _HudHints.clear();
        _HudCoverageValid=true;
    }
    transparentBegin_=reinterpret_cast<uintptr_t>(Px.data());
    transparentEnd_=transparentBegin_+Px.size()*sizeof(uint32_t);
}

void Canvas::EndTransparentFrame() { transparentBegin_=transparentEnd_=0; }

void Canvas::Clear(uint32_t c) {
#ifndef __3DS__
    _NativeHud.reset();_PreviousNativeHud.reset();
#endif
    MarkHudCoverage({0,0,Width,Height});
    std::fill(Px.begin(), Px.end(), c | 0xFF000000u);
}

#ifndef __3DS__
void Canvas::PublishNativeHud(std::shared_ptr<const native_hud::DrawList> list) {
    const auto& before=_PreviousNativeHud;
    const bool same=list && before && list->Width==before->Width && list->Height==before->Height &&
        list->Sprites.size()==before->Sprites.size() &&
        std::equal(list->Sprites.begin(),list->Sprites.end(),before->Sprites.begin(),
            [](const auto& a,const auto& b){return a.Texture==b.Texture && a.X==b.X && a.Y==b.Y && a.Width==b.Width && a.Height==b.Height && a.Color==b.Color;});
    _NativeHud=same?before:std::move(list);
    _PreviousNativeHud=_NativeHud;
}
void Canvas::MaterializeNativeHud() {
    if(!_NativeHud) return;
    // The HUD sprites are straight RGBA. The ordinary transparent Canvas
    // already holds any text/menus painted above them in premultiplied form.
    std::vector<uint32_t> base;
    native_hud::RasterizePremultiplied(*_NativeHud,base);
    for(size_t i=0;i<Px.size();++i) Px[i]=native_hud::Over(Px[i],base[i],true);
    _NativeHud.reset();
    InvalidateHudCoverage();
}
#endif

void Canvas::MarkHudCoverage(const Rect& area) {
    if(!_HudCoverageValid || area.W<=0 || area.H<=0)return;
    const int left=std::max(0,area.X),top=std::max(0,area.Y);
    const int right=std::min(Width,area.Right()),bottom=std::min(Height,area.Bottom());
    if(left>=right || top>=bottom)return;
    for(int y=top/HudCellHeight;y<=(bottom-1)/HudCellHeight;++y)
        for(int x=left/HudCellWidth;x<=(right-1)/HudCellWidth;++x) {
            const auto index=size_t(y)*_HudCoverageColumns+x;
            _HudCoverage[index]=1;
            if(_HudPacketsEnabled)_HudHints[index]={};
        }
}

bool Canvas::ReplayHudPanel(const void* owner,uint64_t version,const Rect& area) {
    if(!WantsHudPackets() || !SameHudPacket(owner,version))return false;
    const int left=std::max(0,area.X),top=std::max(0,area.Y);
    const int right=std::min(Width,area.Right()),bottom=std::min(Height,area.Bottom());
    if(left>=right || top>=bottom)return false;
    // A previously drawn headline/cursor may overlap the panel. Only
    // replay an immutable packet into cells known to be transparent.
    for(int y=top/HudCellHeight;y<=(bottom-1)/HudCellHeight;++y)
        for(int x=left/HudCellWidth;x<=(right-1)/HudCellWidth;++x) {
            const auto index=size_t(y)*_HudCoverageColumns+x;
            if(_HudCoverage[index] || !_HudStatic.Cells[index].Known)return false;
        }
    for(int y=top/HudCellHeight;y<=(bottom-1)/HudCellHeight;++y)
        for(int x=left/HudCellWidth;x<=(right-1)/HudCellWidth;++x) {
            const auto index=size_t(y)*_HudCoverageColumns+x;
            const auto& hint=_HudStatic.Cells[index];
            if(hint.Cell) {
                const int cw=std::min(HudCellWidth,Width-x*HudCellWidth);
                const int ch=std::min(HudCellHeight,Height-y*HudCellHeight);
                for(int row=0;row<ch;++row)
                    std::memcpy(Px.data()+size_t(y*HudCellHeight+row)*Width+x*HudCellWidth,
                        hint.Cell->Pixels.data()+size_t(row)*cw,size_t(cw)*4);
            }
            _HudCoverage[index]=1;_HudHints[index]=hint;
        }
    return true;
}

void Canvas::HintHudPanel(const void* owner,uint64_t version,const Rect& area) {
    if(!WantsHudPackets()) {MarkHudCoverage(area);return;}
    const int left=std::max(0,area.X),top=std::max(0,area.Y);
    const int right=std::min(Width,area.Right()),bottom=std::min(Height,area.Bottom());
    if(left>=right || top>=bottom)return;
    if(!SameHudPacket(owner,version)) {
        if(_HudStatic.Width!=Width || _HudStatic.Height!=Height || _HudStatic.Owner!=owner)
            _HudStatic.Cells.assign(_HudCoverage.size(),{});
        else for(auto& hint:_HudStatic.Cells)hint.Known=false;
        _HudStatic.Owner=owner;_HudStatic.Version=version;
        _HudStatic.Width=Width;_HudStatic.Height=Height;
    }
    for(int y=top/HudCellHeight;y<=(bottom-1)/HudCellHeight;++y)
        for(int x=left/HudCellWidth;x<=(right-1)/HudCellWidth;++x) {
            const auto index=size_t(y)*_HudCoverageColumns+x;
            const bool blank=!_HudCoverage[index];
            _HudCoverage[index]=1;
            if(!blank) {_HudHints[index]={};continue;}
            auto& hint=_HudStatic.Cells[index];
            if(!hint.Known) {
                const int cw=std::min(HudCellWidth,Width-x*HudCellWidth);
                const int ch=std::min(HudCellHeight,Height-y*HudCellHeight);
                const auto* source=Px.data()+size_t(y*HudCellHeight)*Width+x*HudCellWidth;
                bool same=bool(hint.Cell),empty=true;
                for(int row=0;row<ch;++row) {
                    const auto* begin=source+size_t(row)*Width;
                    empty &= std::all_of(begin,begin+cw,[](uint32_t v){return v==0;});
                    if(same)same=std::memcmp(begin,hint.Cell->Pixels.data()+size_t(row)*cw,size_t(cw)*4)==0;
                }
                if(empty)hint.Cell.reset();
                else if(!same) {
                    auto cell=std::make_shared<odh::HudCell>();
                    cell->Pixels.resize(size_t(cw)*ch);
                    for(int row=0;row<ch;++row)
                        std::memcpy(cell->Pixels.data()+size_t(row)*cw,source+size_t(row)*Width,size_t(cw)*4);
                    hint.Cell=std::move(cell);
                }
                hint.Known=true;
            }
            _HudHints[index]=hint;
        }
}

void Canvas::FillRect(int x, int y, int w, int h, uint32_t c) {
    int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(Width, x + w), y1 = std::min(Height, y + h);
    if (x0 >= x1 || y0 >= y1) return;
    MarkHudCoverage({x0,y0,x1-x0,y1-y0});
    bool opaque = (c >> 24) >= 255;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t* row = &Px[(size_t)yy * Width];
        if (opaque) std::fill(row + x0, row + x1, c);
        else for (int xx = x0; xx < x1; xx++) BlendPx(row[xx], c);
    }
}

// Rounded rectangle with a 1px anti-aliased corner.
void Canvas::FillRoundRect(int x, int y, int w, int h, int radius, uint32_t c) {
    if (radius <= 0) { FillRect(x, y, w, h, c); return; }
    radius = std::min(radius, std::min(w, h) / 2);
    for (int yy = 0; yy < h; yy++) {
        int dy = 0;
        if (yy < radius) dy = radius - yy;
        else if (yy >= h - radius) dy = yy - (h - radius - 1);
        if (dy == 0) { FillRect(x, y + yy, w, 1, c); continue; }
        float fy = dy - 0.5f;
        float span = std::sqrt(std::max(0.0f, (float)(radius * radius) - fy * fy));
        float inset = radius - span;
        int full = (int)std::ceil(inset);
        FillRect(x + full, y + yy, w - 2 * full, 1, c);
        float cov = (float)full - inset; // partial coverage of the edge pixel
        if (full > 0) {
            int a = (int)(cov * 255);
            BlendA(x + full - 1, y + yy, c, a);
            BlendA(x + w - full, y + yy, c, a);
        }
    }
}

void Canvas::StrokeRect(int x, int y, int w, int h, uint32_t c) {
    FillRect(x, y, w, 1, c); FillRect(x, y + h - 1, w, 1, c);
    FillRect(x, y + 1, 1, h - 2, c); FillRect(x + w - 1, y + 1, 1, h - 2, c);
}

void Canvas::StrokeRoundRect(int x, int y, int w, int h, int radius, uint32_t c) {
    radius = std::min(radius, std::min(w, h) / 2);
    FillRect(x + radius, y, w - 2 * radius, 1, c);
    FillRect(x + radius, y + h - 1, w - 2 * radius, 1, c);
    FillRect(x, y + radius, 1, h - 2 * radius, c);
    FillRect(x + w - 1, y + radius, 1, h - 2 * radius, c);
    // corners: quarter circles
    for (int i = 0; i <= radius * 2; i++) {
        float a = (float)i / (radius * 2) * 1.5707963f;
        int dx = (int)std::lround(radius - std::cos(a) * radius), dy = (int)std::lround(radius - std::sin(a) * radius);
        Blend(x + dx, y + dy, c);
        Blend(x + w - 1 - dx, y + dy, c);
        Blend(x + dx, y + h - 1 - dy, c);
        Blend(x + w - 1 - dx, y + h - 1 - dy, c);
    }
}

static inline int Lerp8(int a, int b, int t, int n) { return a + (b - a) * t / std::max(1, n); }

void Canvas::GradientV(int x, int y, int w, int h, uint32_t top, uint32_t bottom) {
    for (int i = 0; i < h; i++) {
        uint32_t c = RGBA(Lerp8(top & 255, bottom & 255, i, h - 1), Lerp8((top >> 8) & 255, (bottom >> 8) & 255, i, h - 1),
                          Lerp8((top >> 16) & 255, (bottom >> 16) & 255, i, h - 1), Lerp8(top >> 24, bottom >> 24, i, h - 1));
        FillRect(x, y + i, w, 1, c);
    }
}

void Canvas::Line(int x0, int y0, int x1, int y1, uint32_t c) {
    int dx = std::abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -std::abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        Blend(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void Canvas::FillCircle(int cx, int cy, int r, uint32_t c) {
    uint32_t baseA = c >> 24;
    for (int y = -r - 1; y <= r + 1; y++) {
        for (int x = -r - 1; x <= r + 1; x++) {
            float d = std::sqrt((float)(x * x + y * y)) - (float)r;
            if (d <= -0.5f) Blend(cx + x, cy + y, c);
            else if (d < 0.5f) BlendA(cx + x, cy + y, c, (int)((0.5f - d) * baseA));
        }
    }
}

void Canvas::StrokeCircle(int cx, int cy, int r, uint32_t c) {
    uint32_t baseA = c >> 24;
    for (int y = -r - 1; y <= r + 1; y++) {
        for (int x = -r - 1; x <= r + 1; x++) {
            float d = std::fabs(std::sqrt((float)(x * x + y * y)) - (float)r);
            if (d < 1.0f) BlendA(cx + x, cy + y, c, (int)((1.0f - d) * baseA));
        }
    }
}

void Canvas::FillTriangle(int x0, int y0, int x1, int y1, int x2, int y2, uint32_t c) {
    int minX = std::max(0, std::min(x0, std::min(x1, x2))), maxX = std::min(Width - 1, std::max(x0, std::max(x1, x2)));
    int minY = std::max(0, std::min(y0, std::min(y1, y2))), maxY = std::min(Height - 1, std::max(y0, std::max(y1, y2)));
    auto edge = [](int ax, int ay, int bx, int by, int px, int py) { return (bx - ax) * (py - ay) - (by - ay) * (px - ax); };
    int area = edge(x0, y0, x1, y1, x2, y2);
    if (area == 0) return;
    for (int y = minY; y <= maxY; y++)
        for (int x = minX; x <= maxX; x++) {
            int w0 = edge(x1, y1, x2, y2, x, y), w1 = edge(x2, y2, x0, y0, x, y), w2 = edge(x0, y0, x1, y1, x, y);
            if (area > 0 ? (w0 >= 0 && w1 >= 0 && w2 >= 0) : (w0 <= 0 && w1 <= 0 && w2 <= 0)) Blend(x, y, c);
        }
}

void Canvas::Dim(int x, int y, int w, int h, int mul) {
    int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(Width, x + w), y1 = std::min(Height, y + h);
    MarkHudCoverage({x0,y0,x1-x0,y1-y0});
    for (int yy = y0; yy < y1; yy++) {
        uint32_t* row = &Px[(size_t)yy * Width];
        for (int xx = x0; xx < x1; xx++) {
            if (IsTransparentPixel(row[xx])) {
                BlendPx(row[xx],RGBA(0,0,0,255-std::clamp(mul*255/256,0,255)));
                continue;
            }
            uint32_t p = row[xx];
            uint32_t r = ((p & 255) * mul) >> 8, g = (((p >> 8) & 255) * mul) >> 8, b = (((p >> 16) & 255) * mul) >> 8;
            row[xx] = r | (g << 8) | (b << 16) | 0xFF000000u;
        }
    }
}

int Canvas::CenteredScaleSample(int position, int source, int target) {
    return std::clamp(int((2 * int64_t(position) + 1) * source / (2 * int64_t(target))), 0, source - 1);
}

static std::array<int, 2> ScalePair(int position, int source, int target) {
    return {int(int64_t(position) * source / target), Canvas::CenteredScaleSample(position, source, target)};
}

void Canvas::ScaleSamples::Prepare(int sw, int sh, int dw, int dh) {
    if (sourceWidth_ != sw || columns_.size() != size_t(dw)) {
        columns_.resize(size_t(dw));
        for (int x = 0; x < dw; ++x) columns_[x] = ScalePair(x, sw, dw);
        sourceWidth_ = sw;
    }
    if (sourceHeight_ != sh || rows_.size() != size_t(dh)) {
        rows_.resize(size_t(dh));
        for (int y = 0; y < dh; ++y) rows_[y] = ScalePair(y, sh, dh);
        sourceHeight_ = sh;
    }
}

// The touch view reuses the four sample coordinates while its geometry is unchanged.
void Canvas::BlitScaled(const uint32_t* src, int sw, int sh, const Rect& dst, bool blend,
                        ScaleSamples* samples) {
    if (dst.W <= 0 || dst.H <= 0 || sw <= 0 || sh <= 0) return;
    MarkHudCoverage(dst);
    int x0 = std::max(0, dst.X), x1 = std::min(Width, dst.X + dst.W);
    if (x0 >= x1) return;
    static std::vector<std::array<int, 2>> transientColumns; // single-threaded UI
    if (samples) samples->Prepare(sw, sh, dst.W, dst.H);
    else {
        transientColumns.resize(size_t(dst.W));
        for (int x = x0 - dst.X; x < x1 - dst.X; ++x)
            transientColumns[x] = ScalePair(x, sw, dst.W);
    }
    const auto& columns = samples ? samples->columns_ : transientColumns;
    for (int y = 0; y < dst.H; y++) {
        int dy = dst.Y + y;
        if ((unsigned)dy >= (unsigned)Height) continue;
        const auto [sy0, sy1] = samples ? samples->rows_[y] : ScalePair(y, sh, dst.H);
        const uint32_t* r0 = src + (size_t)sy0 * sw;
        const uint32_t* r1 = src + (size_t)sy1 * sw;
        uint32_t* out = &Px[(size_t)dy * Width];
        if (!blend) {
            for (int dx = x0; dx < x1; dx++) {
                const auto [sx0, sx1] = columns[dx - dst.X];
                uint32_t a = r0[sx0], b = r0[sx1], c = r1[sx0], d = r1[sx1];
                // average 4 pixels per channel: R and B together in one register, G separately
                uint32_t rb = ((a & 0x00FF00FF) + (b & 0x00FF00FF) + (c & 0x00FF00FF) + (d & 0x00FF00FF)) >> 2;
                uint32_t g = ((a & 0x0000FF00) + (b & 0x0000FF00) + (c & 0x0000FF00) + (d & 0x0000FF00)) >> 2;
                out[dx] = (rb & 0x00FF00FF) | (g & 0x0000FF00) | 0xFF000000u;
            }
            continue;
        }
        for (int dx = x0; dx < x1; dx++) {
            const auto [sx0, sx1] = columns[dx - dst.X];
            uint32_t px[4] = { r0[sx0], r0[sx1], r1[sx0], r1[sx1] };
            uint32_t sa = 0, sr = 0, sg = 0, sb = 0;
            for (auto p : px) { uint32_t al = p >> 24; sa += al; sr += (p & 255) * al; sg += ((p >> 8) & 255) * al; sb += ((p >> 16) & 255) * al; }
            if (sa == 0) continue;
            uint32_t col = (sr / sa) | ((sg / sa) << 8) | ((sb / sa) << 16) | ((sa / 4) << 24);
            BlendPx(out[dx], col);
        }
    }
}

void Canvas::Blit(const uint32_t* src, int sw, int sh, int x, int y, bool blend) {
    if (Px.empty()) return;
    MarkHudCoverage({x,y,sw,sh});
    if (!blend && !IsTransparentPixel(Px.front()) && x >= 0 && x + sw <= Width) {
        for (int yy = 0; yy < sh; yy++) {
            int dy = y + yy;
            if ((unsigned)dy >= (unsigned)Height) continue;
            std::copy(src + (size_t)yy * sw, src + (size_t)yy * sw + sw, &Px[(size_t)dy * Width + x]);
        }
        return;
    }
    for (int yy = 0; yy < sh; yy++) {
        int dy = y + yy;
        if ((unsigned)dy >= (unsigned)Height) continue;
        for (int xx = 0; xx < sw; xx++) {
            int dx = x + xx;
            if ((unsigned)dx >= (unsigned)Width) continue;
            uint32_t c = src[(size_t)yy * sw + xx];
            if (blend) BlendPx(Px[(size_t)dy * Width + dx], c);
            else Px[(size_t)dy * Width + dx] = c | 0xFF000000u;
        }
    }
}

}
