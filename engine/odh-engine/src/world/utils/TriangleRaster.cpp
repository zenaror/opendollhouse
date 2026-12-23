/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims: triangle rasterizer, see TriangleRaster.h
#include "world/utils/TriangleRaster.h"
#include "world/WorldState.h"
#include "world/utils/_2DWorldBatch.h"
#include <algorithm>
#include <cmath>

namespace FSO { namespace LotView { namespace Utils {

st::Vector2 TileProjectionOrigin(WorldState& world) {
    return TileProjectionOrigin(world, world._2D->GetScroll());
}

st::Vector2 TileProjectionOrigin(WorldState& world, st::Vector2 scroll) {
    auto& ws = world.WorldSpace;
    st::Vector3 corner(0, 0, 0);
    switch (world.Rotation()) {
        case WorldRotation::TopLeft: corner = st::Vector3(0, 0, 0); break;
        case WorldRotation::TopRight: corner = st::Vector3(0, 1, 0); break;
        case WorldRotation::BottomRight: corner = st::Vector3(1, 1, 0); break;
        case WorldRotation::BottomLeft: corner = st::Vector3(1, 0, 0); break;
    }
    auto cs = ws.GetScreenFromTile(corner);
    return st::Vector2(std::floor(ws.CadgeWidth / 2) - cs.X - scroll.X, ws.CadgeBaseLine - ws.TilePxHeight / 2 - cs.Y - scroll.Y);
}

RasterTexture RasterTexture::Half() const {
    RasterTexture r;
    if (!Valid() || Width < 2 || Height < 2) return *this;
    r.Width = Width / 2; r.Height = Height / 2;
    r.Pixels.resize((size_t)(r.Width * r.Height));
    for (int y = 0; y < r.Height; y++) for (int x = 0; x < r.Width; x++) {
        uint32_t s[4] = { Pixels[(size_t)((2 * y) * Width + 2 * x)], Pixels[(size_t)((2 * y) * Width + 2 * x + 1)],
                          Pixels[(size_t)((2 * y + 1) * Width + 2 * x)], Pixels[(size_t)((2 * y + 1) * Width + 2 * x + 1)] };
        uint32_t out = 0;
        for (int ch = 0; ch < 4; ch++) {
            uint32_t sum = 0;
            for (int i = 0; i < 4; i++) sum += (s[i] >> (ch * 8)) & 0xFF;
            out |= ((sum + 2) / 4) << (ch * 8);
        }
        r.Pixels[(size_t)(y * r.Width + x)] = out;
    }
    r.Average = Average;
    return r;
}

namespace {
struct PreparedTextureSampler {
    const uint32_t* Pixels;
    int Width,Height,MaskU,MaskV;
    bool PowerOfTwoU,PowerOfTwoV;
    explicit PreparedTextureSampler(const RasterTexture* texture)
        :Pixels(texture ? texture->Pixels.data() : nullptr),
         Width(texture ? texture->Width : 1),Height(texture ? texture->Height : 1),
         MaskU(Width-1),MaskV(Height-1),
         PowerOfTwoU((Width&(Width-1))==0),PowerOfTwoV((Height&(Height-1))==0) {}
    int Axis(int coordinate,int size,int mask,bool powerOfTwo) const {
        if(powerOfTwo) return coordinate&mask;
        const int wrapped=coordinate%size;
        return wrapped<0 ? wrapped+size : wrapped;
    }
    uint32_t Fetch(int x,int y) const {
        x=Axis(x,Width,MaskU,PowerOfTwoU);
        y=Axis(y,Height,MaskV,PowerOfTwoV);
        return Pixels[size_t(y)*Width+x];
    }
    template<RasterFilter Filter,bool FastWrap=false> uint32_t Sample(float u,float v) const {
        if constexpr(Filter==RasterFilter::Point) {
            const int x=int(std::floor(u)),y=int(std::floor(v));
            if constexpr(FastWrap) return Pixels[size_t(y&MaskV)*Width+(x&MaskU)];
            return Fetch(x,y);
        } else {
            const float tx=u-.5f,ty=v-.5f;
            const float floorX=std::floor(tx),floorY=std::floor(ty);
            const int x=int(floorX),y=int(floorY);
            const float ax=tx-floorX,ay=ty-floorY;
            const uint32_t c00=Fetch(x,y),c10=Fetch(x+1,y),c01=Fetch(x,y+1),c11=Fetch(x+1,y+1);
            uint32_t result=0;
            for(int shift=0;shift<32;shift+=8) {
                const float top=float((c00>>shift)&255)*(1-ax)+float((c10>>shift)&255)*ax;
                const float bottom=float((c01>>shift)&255)*(1-ax)+float((c11>>shift)&255)*ax;
                const uint32_t channel=uint32_t(top*(1-ay)+bottom*ay+.5f);
                result|=std::min(channel,uint32_t(255))<<shift;
            }
            return result;
        }
    }
};
}
uint32_t RasterTexture::Sample(float u,float v,const RasterSampling& sampling) const {
    if(!Valid()) return 0;
    const PreparedTextureSampler sampler(this);
    if(sampling.Filter==RasterFilter::Linear) return sampler.Sample<RasterFilter::Linear>(u,v);
    return sampler.Sample<RasterFilter::Point>(u,v);
}

template<RasterFilter Filter,bool FastWrap=false>
static void DrawSampledTriangle(Framebuffer& fb, const RasterVertex& a, const RasterVertex& b0, const RasterVertex& c0,
                  const RasterTexture* tex, uint32_t flatColor, float depthBias, RasterStats* stats, uint16_t room) {

    const RasterVertex* B = &b0; const RasterVertex* C = &c0;
    float area = (B->x - a.x) * (C->y - a.y) - (B->y - a.y) * (C->x - a.x);
    if (std::fabs(area) < 1e-6f) return;
    if (area < 0) { std::swap(B, C); area = -area; }
    const RasterVertex& b = *B; const RasterVertex& c = *C;

    // Keep the full framebuffer's scanline origin when drawing a damage
    // rectangle. Restarting the floating-point recurrence at the clipped
    // edge changes rounding and can select a different depth winner.
    const int32_t scanX = std::max<int32_t>(0, (int32_t)std::floor(std::min(a.x, std::min(b.x, c.x))));
    const int32_t minX = std::max(scanX, fb.ClipX0);
    int32_t maxX = std::min(std::min(fb.Width, fb.ClipX1) - 1, (int32_t)std::ceil(std::max(a.x, std::max(b.x, c.x))));
    int32_t minY = std::max(std::max<int32_t>(0, fb.ClipY0), (int32_t)std::floor(std::min(a.y, std::min(b.y, c.y))));
    int32_t maxY = std::min(std::min(fb.Height, fb.ClipY1) - 1, (int32_t)std::ceil(std::max(a.y, std::max(b.y, c.y))));
    if (minX > maxX || minY > maxY) return;
    if (stats) stats->Triangles++;

    // attribute planes: A(x,y) = A0 + dAx * (x - a.x) + dAy * (y - a.y)
    float inv = 1.0f / area;
    float e1x = b.x - a.x, e1y = b.y - a.y, e2x = c.x - a.x, e2y = c.y - a.y;
    auto plane = [&](float va, float vb, float vc, float& dx, float& dy) {
        float d1 = vb - va, d2 = vc - va;
        dx = (d1 * e2y - d2 * e1y) * inv;
        dy = (d2 * e1x - d1 * e2x) * inv;
    };
    float zdx, zdy, udx, udy, vdx, vdy, rdx, rdy, gdx, gdy, bdx, bdy;
    plane(a.z, b.z, c.z, zdx, zdy);
    plane(a.u, b.u, c.u, udx, udy);
    plane(a.v, b.v, c.v, vdx, vdy);
    plane(a.r, b.r, c.r, rdx, rdy);
    plane(a.g, b.g, c.g, gdx, gdy);
    plane(a.b, b.b, c.b, bdx, bdy);

    // edge functions (inside when all >= 0 with CCW-in-screen orientation as set up above)
    auto edge = [](const RasterVertex& p, const RasterVertex& q, float x, float y) {
        return (q.x - p.x) * (y - p.y) - (q.y - p.y) * (x - p.x);
    };
    float ex0 = -(c.y - b.y), ey0 = (c.x - b.x);  // d/dx, d/dy of edge(b,c)
    float ex1 = -(a.y - c.y), ey1 = (a.x - c.x);
    float ex2 = -(b.y - a.y), ey2 = (b.x - a.x);

    const bool hasTex = tex != nullptr && tex->Valid();
    // Select filter/fast wrapping once per triangle, outside the pixel loop.
    const PreparedTextureSampler sampler(hasTex ? tex : nullptr);
    int32_t drawn = 0;

    for (int32_t y = minY; y <= maxY; y++) {
        float py = y + 0.5f, px0 = scanX + 0.5f;
        float w0 = edge(b, c, px0, py), w1 = edge(c, a, px0, py), w2 = edge(a, b, px0, py);
        float dxp = px0 - a.x, dyp = py - a.y;
        float z = a.z + depthBias + zdx * dxp + zdy * dyp;
        float u = a.u + udx * dxp + udy * dyp, v = a.v + vdx * dxp + vdy * dyp;
        float lr = a.r + rdx * dxp + rdy * dyp, lg = a.g + gdx * dxp + gdy * dyp, lb = a.b + bdx * dxp + bdy * dyp;
        // The skipped prefix still advances the same float accumulators as
        // an unclipped draw, but must not test or write framebuffer pixels.
        for (int32_t x = scanX; x < minX; ++x) {
            w0 += ex0; w1 += ex1; w2 += ex2;
            z += zdx; u += udx; v += vdx; lr += rdx; lg += gdx; lb += bdx;
        }
        uint32_t* crow = &fb.Color[(size_t)y * fb.Width];
        float* drow = &fb.Depth[(size_t)y * fb.Width];
        uint16_t* rrow = fb.Room.empty() ? nullptr : &fb.Room[(size_t)y * fb.Width];
        for (int32_t x = minX; x <= maxX; x++) {
            if (w0 >= 0 && w1 >= 0 && w2 >= 0 && z <= drow[x]) {
                uint32_t t = hasTex ? sampler.Sample<Filter,FastWrap>(u,v) : flatColor;
                int32_t r = (int32_t)((t & 0xFF) * lr), g = (int32_t)(((t >> 8) & 0xFF) * lg), bb = (int32_t)(((t >> 16) & 0xFF) * lb);
                const size_t pixel = (size_t)y * fb.Width + x;
                if (rrow) {
                    if (!fb.ResolvePrelit) fb.ClearPrelit(pixel); // opaque overwrite
                }
                if ((rrow && fb.ResolvePrelit && fb.IsPrelit(pixel)) ||
                    (fb.DeferredOutsideTint && room == Framebuffer::OUTSIDE_LIGHT_ROOM)) {
                    const auto light = fb.CachedLight(room);
                    r = (std::clamp<int32_t>(r, 0, 255) * (light.R + (light.R >> 7))) >> 8;
                    g = (std::clamp<int32_t>(g, 0, 255) * (light.G + (light.G >> 7))) >> 8;
                    bb = (std::clamp<int32_t>(bb, 0, 255) * (light.B + (light.B >> 7))) >> 8;
                }
                crow[x] = Framebuffer::Pack((uint8_t)std::min<int32_t>(255, std::max<int32_t>(0, r)), (uint8_t)std::min<int32_t>(255, std::max<int32_t>(0, g)),
                                            (uint8_t)std::min<int32_t>(255, std::max<int32_t>(0, bb)), 255);
                drow[x] = z;
                if (rrow) rrow[x] = room;
                drawn++;
            }
            w0 += ex0; w1 += ex1; w2 += ex2;
            z += zdx; u += udx; v += vdx; lr += rdx; lg += gdx; lb += bdx;
        }
        (void)ey0; (void)ey1; (void)ey2;
    }
    if (stats) stats->Pixels += drawn;
}

void DrawTriangle(Framebuffer& fb,const RasterVertex& a,const RasterVertex& b,const RasterVertex& c,
                  const RasterTexture* texture,uint32_t flatColor,float depthBias,RasterStats* stats,uint16_t room,
                  const RasterSampling* sampling) {
    static constexpr RasterSampling pointWrap{};
    const auto& state=sampling ? *sampling : pointWrap;
    if(state.Filter==RasterFilter::Linear) {
        DrawSampledTriangle<RasterFilter::Linear>(fb,a,b,c,texture,flatColor,depthBias,stats,room);
    } else if(!texture || !texture->Valid() || ((texture->Width&(texture->Width-1))==0 && (texture->Height&(texture->Height-1))==0)) {
        DrawSampledTriangle<RasterFilter::Point,true>(fb,a,b,c,texture,flatColor,depthBias,stats,room);
    } else {
        DrawSampledTriangle<RasterFilter::Point>(fb,a,b,c,texture,flatColor,depthBias,stats,room);
    }
}

}}}
