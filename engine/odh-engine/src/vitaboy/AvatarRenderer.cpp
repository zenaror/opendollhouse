/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// AvatarRenderer - software rasterizer for Vitaboy avatars (see AvatarRenderer.h)
#include "vitaboy/AvatarRenderer.h"
#include "world/PortableScene.h"
#include <type_traits>
#include "vitaboy/AvatarPoseNormals.h"
#include "common/VitaLotTrace.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <new>
#include <vector>
#if defined(__vita__) && defined(__ARM_NEON)
#include <arm_neon.h>
#include <cstring>
#endif

namespace FSO { namespace Vitaboy {

using FSO::LotView::WorldRotation;

// ---------------------------------------------------------------- WorldCamera

static float RotationYDegrees(WorldRotation r) {
    switch (r) {
        case WorldRotation::TopLeft: return 315.0f;
        case WorldRotation::TopRight: return 225.0f;
        case WorldRotation::BottomRight: return 135.0f;
        case WorldRotation::BottomLeft: return 45.0f;
    }
    return 0.0f;
}

Matrix WorldCamera::Projection() const {
    float diagnal = 64.0f;
    float depthRange = 256.0f;
    if (Zoom == WorldZoom::Medium) {
        diagnal = 128.0f;
        depthRange = 128.0f;
    } else if (Zoom == WorldZoom::Near) {
        diagnal = 256.0f;
        depthRange = 64.0f;
    }
    diagnal *= PreciseZoom;
    depthRange /= PreciseZoom;

    double isoScale = std::sqrt(WorldUnitsPerTile * WorldUnitsPerTile * 2.0f) / diagnal;
    // C#: hb/vb come from the device viewport, hb2/vb2 from ViewDimensions; here they are the same surface.
    auto hb = (float)(ViewDimensions.X * isoScale);
    auto vb = (float)(ViewDimensions.Y * isoScale);
    auto hb2 = (float)(ViewDimensions.X * isoScale);
    auto vb2 = (float)(ViewDimensions.Y * isoScale);

    return Matrix::CreateOrthographicOffCenter(-hb2, -hb2 + (hb * 2), vb2 - (vb * 2), vb2, -(150.0f + depthRange - 64), depthRange);
}

Matrix WorldCamera::GetRotationMatrix() const {
    auto view = Matrix::Identity();
    view *= Matrix::CreateRotationY(MathHelper::ToRadians(RotationYDegrees(Rotation)));
    view *= Matrix::CreateRotationX(MathHelper::ToRadians(30.0f));
    return view;
}

Matrix WorldCamera::View() const {
    auto centerX = CenterTile.X * WorldUnitsPerTile;
    auto centerY = CenterTile.Y * WorldUnitsPerTile;
    auto offset = Vector3(-centerX, 0.0f, -centerY);
    auto view = Matrix::Identity();
    view *= Matrix::CreateTranslation(offset.X, offset.Y, offset.Z);
    view *= Matrix::CreateRotationY(MathHelper::ToRadians(RotationYDegrees(Rotation)));
    view *= Matrix::CreateRotationX(MathHelper::ToRadians(30.0f));
    return view;
}

Matrix WorldCamera::ViewProjectionViewport() const {
    Matrix vp;
    vp.M11 = ViewDimensions.X / 2;
    vp.M22 = -ViewDimensions.Y / 2;
    vp.M41 = ViewDimensions.X / 2 + PixelOffset.X;
    vp.M42 = ViewDimensions.Y / 2 + PixelOffset.Y;
    return View() * Projection() * vp;
}

Vector3 WorldCamera::ProjectWorld(const Vector3& world) const {
    return Transform(world, ViewProjectionViewport());
}

float WorldCamera::TilePxWidth() const {
    switch (Zoom) {
        case WorldZoom::Far: return 32.0f * PreciseZoom;
        case WorldZoom::Medium: return 64.0f * PreciseZoom;
        case WorldZoom::Near: return 128.0f * PreciseZoom;
    }
    return 128.0f;
}

Vector2 WorldCamera::ScreenFromTile(const Vector3& tile) const {
    float TilePxWidthHalf = TilePxWidth() / 2, TilePxHeightHalf = TilePxWidth() / 4;
    float OneUnitDistance = (float)std::sqrt(std::pow(TilePxWidth(), 2) / 2.0);
    float zf = tile.Z * OneUnitDistance * (float)std::cos(M_PI / 6);
    float screenx = 0, screeny = 0;
    switch (Rotation) {
        case WorldRotation::TopLeft:
            screenx = ((tile.X - tile.Y) * TilePxWidthHalf);
            screeny = ((tile.X + tile.Y) * TilePxHeightHalf) - zf;
            break;
        case WorldRotation::TopRight:
            screenx = ((-tile.X - tile.Y) * TilePxWidthHalf);
            screeny = ((tile.X - tile.Y) * TilePxHeightHalf) - zf;
            break;
        case WorldRotation::BottomRight:
            screenx = ((-tile.X + tile.Y) * TilePxWidthHalf);
            screeny = ((-tile.X - tile.Y) * TilePxHeightHalf) - zf;
            break;
        case WorldRotation::BottomLeft:
            screenx = ((tile.X + tile.Y) * TilePxWidthHalf);
            screeny = ((-tile.X + tile.Y) * TilePxHeightHalf) - zf;
            break;
    }
    return Vector2(screenx, screeny);
}

// ---------------------------------------------------------------- rasterizer

struct ScreenVert { float x, y, z; };

#if defined(__vita__) && defined(__ARM_NEON)
// TheSimsVita's skinning keeps the native multiply/add order. Here each
// SIMD lane is a screen coordinate because this engine uses per-vertex bones.
// Use explicit operations (no reciprocal or approximate lighting).
static float32x4_t TransformPositionNeon(const Vector3& v, const Matrix& m) {
    static_assert(sizeof(Matrix)==16*sizeof(float), "contiguous matrix rows");
    float rows[16];
    std::memcpy(rows,&m,sizeof(rows));
    auto result=vmulq_n_f32(vld1q_f32(rows),v.X);
    result=vaddq_f32(result,vmulq_n_f32(vld1q_f32(rows+4),v.Y));
    result=vaddq_f32(result,vmulq_n_f32(vld1q_f32(rows+8),v.Z));
    return vaddq_f32(result,vld1q_f32(rows+12));
}
static Vector3 ProjectNeon(const Vector3& position, const Matrix& bone,
                           const Vector3& blendPosition, const Matrix* blendBone, float weight) {
    auto result=TransformPositionNeon(position,bone);
    if(blendBone){
        const auto blend=TransformPositionNeon(blendPosition,*blendBone);
        result=vaddq_f32(vmulq_n_f32(result,1.0f-weight),vmulq_n_f32(blend,weight));
    }
    return {vgetq_lane_f32(result,0),vgetq_lane_f32(result,1),vgetq_lane_f32(result,2)};
}
#endif


namespace {

enum class RasterColor { Tint, OriginalTexture, OriginalLit };

template<class T, size_t N>
T* WorkBuffer(std::array<T, N>* retained, std::vector<T>& transient, size_t count) {
    if (retained && count <= N) return retained->data();
    transient.resize(count);
    return transient.data();
}

struct RasterTarget {
    Framebuffer* fb;
    ZBuffer* zb;
    int32_t cx0, cy0, cx1, cy1; // clip, exclusive max
    const Texture* tex;
    uint32_t tintR, tintG, tintB, tintA; // 0..256
    bool bilinear, depthTest, depthWrite;
    AvatarCullMode cull;
    AvatarDrawResult* stats;
    AvatarDepthWriter depthWriter = nullptr;
    void* depthContext = nullptr;
    FSO::LotView::PortableSceneCollector* portableCapture = nullptr;
    int32_t portableOwner = 0;
    float zLo = 0.0f, zHi = 1.0f; // clip range of the stored depth
};

template<unsigned Bits>
uint8_t ExpandColorChannel(unsigned value) {
    const unsigned code = value >> (8 - Bits);
    return uint8_t((code << (8 - Bits)) | (code >> (2 * Bits - 8)));
}

template<unsigned Bits>
uint8_t LightOriginalChannel(unsigned texel, float factor) {
    const auto source = ExpandColorChannel<Bits>(texel);
    const auto lit = unsigned(source * std::clamp(factor, 0.f, 1.f) + .5f);
    return ExpandColorChannel<Bits>(lit);
}

template<RasterColor Color, bool Capture>
void RasterTriangle(RasterTarget& t, const ScreenVert& a0, const ScreenVert& b0, const ScreenVert& c0,
                    const Vector2& ta0, const Vector2& tb0, const Vector2& tc0,
                    const FSO::Common::TS1::AvatarRGB* ca=nullptr,
                    const FSO::Common::TS1::AvatarRGB* cb=nullptr,
                    const FSO::Common::TS1::AvatarRGB* cc=nullptr) {
    constexpr bool Gouraud = Color == RasterColor::OriginalLit;
    // signed area in screen space (y down). Positive = clockwise on screen.
    float area = (b0.x - a0.x) * (c0.y - a0.y) - (b0.y - a0.y) * (c0.x - a0.x);
    if (area == 0) return;
    if (t.cull == AvatarCullMode::Back && area < 0) return;
    if (t.cull == AvatarCullMode::Front && area > 0) return;
    const ScreenVert *a = &a0, *b = &b0, *c = &c0;
    const Vector2 *ta = &ta0, *tb = &tb0, *tc = &tc0;
    if (area < 0) { std::swap(b, c); std::swap(tb, tc); if constexpr(Gouraud) std::swap(cb,cc); area = -area; }

    // FSO_CPP (3DS): tight pixel-centre bounds (x + 0.5 inside [min, max]) with a cheap floor; most avatar triangles
    // are a few pixels, so triangles that cover no pixel centre are rejected before any setup.
    auto ffloor = [](float v) { return (int32_t)(v + 32768.0f) - 32768; };
    float fminx = std::min(a->x, std::min(b->x, c->x)), fmaxx = std::max(a->x, std::max(b->x, c->x));
    float fminy = std::min(a->y, std::min(b->y, c->y)), fmaxy = std::max(a->y, std::max(b->y, c->y));
    int32_t minx = std::max(t.cx0, -ffloor(0.5f - fminx));
    int32_t maxx = std::min(t.cx1 - 1, ffloor(fmaxx - 0.5f));
    int32_t miny = std::max(t.cy0, -ffloor(0.5f - fminy));
    int32_t maxy = std::min(t.cy1 - 1, ffloor(fmaxy - 0.5f));
    if (minx > maxx || miny > maxy) return;
    t.stats->TrianglesDrawn++;
    if (t.portableCapture) {
        if (!t.tex) return;
        const ScreenVert* points[] = {a,b,c};
        const Vector2* uv[] = {ta,tb,tc};
        const FSO::Common::TS1::AvatarRGB* light[] = {ca,cb,cc};
        FSO::LotView::PortableSceneTriangle triangle;
        triangle.Object = t.portableOwner;
        for (int i = 0; i < 3; ++i) {
            triangle.X[i] = points[i]->x;
            triangle.Y[i] = points[i]->y;
            triangle.Z[i] = points[i]->z;
            triangle.U[i] = uv[i]->X;
            triangle.V[i] = uv[i]->Y;
            uint32_t red = t.tintR * 255 / 256, green = t.tintG * 255 / 256,
                blue = t.tintB * 255 / 256;
            if constexpr (Gouraud) {
                red = uint32_t(std::clamp((*light[i])[0],0.f,1.f)*255);
                green = uint32_t(std::clamp((*light[i])[1],0.f,1.f)*255);
                blue = uint32_t(std::clamp((*light[i])[2],0.f,1.f)*255);
            } else if constexpr (Color == RasterColor::OriginalTexture) red = green = blue = 255;
            triangle.Tint[i] = red | (green << 8) | (blue << 16) | ((t.tintA * 255 / 256) << 24);
        }
        t.portableCapture->SubmitTriangle(*t.tex,triangle);
        return;
    }

    float inv = 1.0f / area;
    // edge functions E(p) = (q1.x-q0.x)*(p.y-q0.y) - (q1.y-q0.y)*(p.x-q0.x), >= 0 inside
    float e0dx = -(c->y - b->y), e0dy = (c->x - b->x); // opposite a
    float e1dx = -(a->y - c->y), e1dy = (a->x - c->x); // opposite b
    float e2dx = -(b->y - a->y), e2dy = (b->x - a->x); // opposite c
    float px = minx + 0.5f, py = miny + 0.5f;
    float e0row = (c->x - b->x) * (py - b->y) - (c->y - b->y) * (px - b->x);
    float e1row = (a->x - c->x) * (py - c->y) - (a->y - c->y) * (px - c->x);
    float e2row = (b->x - a->x) * (py - a->y) - (b->y - a->y) * (px - a->x);
    // inclusive edges: pixels on a shared edge may be written twice (same texel, depth-tested), no gaps

    // FSO_CPP (3DS): attributes as planes stepped per pixel (was 3 barycentric multiplies per attribute per pixel);
    // texture coordinates pre-scaled to texels.
    const Texture* tex = t.tex;
    const bool fastTex = tex != nullptr && !t.bilinear && tex->WidthMask && tex->HeightMask;
    float tw = fastTex ? (float)tex->Width : 1.0f, th = fastTex ? (float)tex->Height : 1.0f;
    // w0 = e0*inv weights a, w1 = e1*inv weights b, w2 = 1 - w0 - w1 weights c:
    // A = c + (A_a - A_c) * w0 + (A_b - A_c) * w1
    auto grad = [&](float va, float vb, float vc, float& dx, float& dy, float& row) {
        float ka = (va - vc) * inv, kb = (vb - vc) * inv;
        dx = ka * e0dx + kb * e1dx;
        dy = ka * e0dy + kb * e1dy;
        row = vc + ka * e0row + kb * e1row;
    };
    float zdx, zdy, zrow, udx, udy, urow, vdx, vdy, vrow;
    grad(a->z, b->z, c->z, zdx, zdy, zrow);
    grad(ta->X * tw, tb->X * tw, tc->X * tw, udx, udy, urow);
    grad(ta->Y * th, tb->Y * th, tc->Y * th, vdx, vdy, vrow);

    float rdx=0,rdy=0,rrow=1,gdx=0,gdy=0,grow=1,bdx=0,bdy=0,brow=1;
    if constexpr(Gouraud) {
        grad((*ca)[0],(*cb)[0],(*cc)[0],rdx,rdy,rrow);
        grad((*ca)[1],(*cb)[1],(*cc)[1],gdx,gdy,grow);
        grad((*ca)[2],(*cb)[2],(*cc)[2],bdx,bdy,brow);
    }

    float* zbase = (t.zb && t.zb->Depth) ? t.zb->Depth : nullptr;
    const int32_t zstride = zbase ? t.zb->Stride : 0;
    const bool depthTest = zbase && t.depthTest, depthWrite = zbase && t.depthWrite;
    uint8_t* const pbase = t.fb->Pixels;
    const int32_t pstride = t.fb->Stride;
    const uint32_t tr = t.tintR, tg = t.tintG, tb2 = t.tintB, ta2 = t.tintA;
    int32_t drawn = 0;

    for (int32_t y = miny; y <= maxy; y++) {
        float e0 = e0row, e1 = e1row, e2 = e2row;
        float z = zrow, u = urow, v = vrow;
        float red=rrow,green=grow,blue=brow;
        float* zp = zbase ? zbase + y * zstride : nullptr;
        uint8_t* prow = pbase + y * pstride;
        for (int32_t x = minx; x <= maxx; x++) {
            if (e0 >= 0 && e1 >= 0 && e2 >= 0 && z >= t.zLo && z <= t.zHi && !(depthTest && zp[x] < z)) {
                uint32_t col;
                if (fastTex) {
                    int32_t ix = ((int32_t)(u + 65536.0f)) & tex->WidthMask, iy = ((int32_t)(v + 65536.0f)) & tex->HeightMask;
                    int32_t i = iy * tex->Width + ix;
                    col = tex->Paletted ? tex->Palette[tex->Indices[i]] : tex->Pixels[i];
                } else if (tex) col = t.bilinear ? tex->SampleBilinear(u / tw, v / th) : tex->SampleNearest(u / tw, v / th);
                else col = 0xFF808080u;
                uint8_t* p = prow + x * 4;
                if constexpr(Gouraud) {
                    // Opaque PC lot materials sample a 565 texel before
                    // modulation. Round the lit channel before repacking it.
                    p[0] = LightOriginalChannel<5>(col & 255, red);
                    p[1] = LightOriginalChannel<6>((col >> 8) & 255, green);
                    p[2] = LightOriginalChannel<5>((col >> 16) & 255, blue);
                } else if constexpr (Color == RasterColor::OriginalTexture) {
                    p[0] = ExpandColorChannel<5>(col & 255);
                    p[1] = ExpandColorChannel<6>((col >> 8) & 255);
                    p[2] = ExpandColorChannel<5>((col >> 16) & 255);
                } else {
                p[0] = (uint8_t)(((col & 255) * tr) >> 8);
                p[1] = (uint8_t)((((col >> 8) & 255) * tg) >> 8);
                p[2] = (uint8_t)((((col >> 16) & 255) * tb2) >> 8);
                }
                p[3] = (uint8_t)((((col >> 24) & 255) * ta2) >> 8);
                if (depthWrite) {
                    zp[x] = z;
                    if constexpr (Capture) t.depthWriter(t.depthContext,x,y,z);
                }
                drawn++;
            }
            e0 += e0dx; e1 += e1dx; e2 += e2dx;
            z += zdx; u += udx; v += vdx;
            if constexpr(Gouraud) {red+=rdx;green+=gdx;blue+=bdx;}
        }
        e0row += e0dy; e1row += e1dy; e2row += e2dy;
        zrow += zdy; urow += udy; vrow += vdy;
        if constexpr(Gouraud) {rrow+=rdy;grow+=gdy;brow+=bdy;}
    }
    t.stats->Pixels += drawn;
}

} // namespace

struct AvatarDrawScratch::Geometry {
    std::array<Matrix, BoneLimit> BoneToScreen;
    std::array<ScreenVert, VertexLimit> Vertices;
};

struct AvatarDrawScratch::Lighting {
    std::array<Matrix, BoneLimit> BoneToWorld;
    std::array<Vector3, VertexLimit> Normals;
    std::array<FSO::Common::TS1::AvatarRGB, VertexLimit> Factors;
};

AvatarDrawScratch::AvatarDrawScratch() noexcept {
    // Raw work storage, excluding the owning pointers and allocator metadata.
    // 707 loose Complete Collection meshes sampled: 512 BMF / 526 SKN p95
    // vertices, only three SKN above 768, largest at 916.
#if defined(__3DS__)
    static_assert(sizeof(Geometry) + sizeof(Lighting) <= 31 * 1024);
#elif defined(__vita__)
    static_assert(sizeof(Geometry) + sizeof(Lighting) <= 35 * 1024);
#else
    static_assert(sizeof(Geometry) + sizeof(Lighting) <= 42 * 1024);
#endif
}
AvatarDrawScratch::~AvatarDrawScratch() = default;

AvatarDrawResult DrawAvatar(Framebuffer& color, ZBuffer& depth, const WorldCamera& camera, Avatar& avatar,
                            const Vector3& tilePosition, float radianDirection, const AvatarDrawOptions& options) {
    return DrawAvatar(color,depth,camera,avatar,tilePosition,radianDirection,options,nullptr,nullptr);
}

AvatarDrawResult DrawAvatar(Framebuffer& color, ZBuffer& depth, const WorldCamera& camera, Avatar& avatar,
                            const Vector3& tilePosition, float radianDirection, const AvatarDrawOptions& options,
                            AvatarDepthWriter writer, void* context) {
    return DrawAvatar(color, depth, camera.ViewProjectionViewport(), avatar, tilePosition, radianDirection,
                      options, nullptr, writer, context);
}

// With convex skin weights the transformed vertex lies in the union's
// bounding rectangle. Work in doubles and expand for rounding in the scalar
// and NEON float projections, including cancellation of large translations.
static bool AvatarOutside(Avatar& avatar, const Matrix* matrices, size_t boneCount,
                          const RasterTarget& t) {
    double left = 1e30, top = 1e30, right = -1e30, bottom = -1e30;
    bool found = false;
    for (auto& binding : avatar.Bindings) {
        auto* mesh = binding->Mesh;
        if (!mesh || mesh->VertexBuffer.empty()) continue;
        const auto& bounds = mesh->BoneBounds(boneCount);
        if (bounds.empty()) return false;
        for (const auto& b : bounds) {
            const Matrix& m = matrices[b.BoneIndex];
            const auto project = [&](float x, float y, float z, float offset,
                                     double& minimum, double& maximum) {
                const double a = double(x) * b.Minimum.X, A = double(x) * b.Maximum.X;
                const double c = double(y) * b.Minimum.Y, C = double(y) * b.Maximum.Y;
                const double e = double(z) * b.Minimum.Z, E = double(z) * b.Maximum.Z;
                const double magnitude = std::max(std::abs(a), std::abs(A)) +
                    std::max(std::abs(c), std::abs(C)) + std::max(std::abs(e), std::abs(E)) + std::abs(offset);
                if (!std::isfinite(magnitude) || magnitude > 1e20) return false;
                const double margin = 1.0 + magnitude * 0.00001;
                minimum = std::min(minimum, std::min(a,A) + std::min(c,C) + std::min(e,E) + offset - margin);
                maximum = std::max(maximum, std::max(a,A) + std::max(c,C) + std::max(e,E) + offset + margin);
                return true;
            };
            if (!project(m.M11,m.M21,m.M31,m.M41,left,right) ||
                !project(m.M12,m.M22,m.M32,m.M42,top,bottom)) return false;
            found = true;
        }
    }
    return found && (right < t.cx0 || left >= t.cx1 || bottom < t.cy0 || top >= t.cy1);
}

AvatarDrawResult DrawAvatar(Framebuffer& color, ZBuffer& depth, const Matrix& viewProjectionViewport, Avatar& avatar,
                            const Vector3& tilePosition, float radianDirection, const AvatarDrawOptions& options,
                            AvatarDrawScratch* scratch, AvatarDepthWriter writer, void* context) {
    AvatarDrawResult result;
    if (color.Pixels == nullptr || color.Width <= 0 || color.Height <= 0) return result;
    auto& skelBones = avatar.SkelBones();
    if (skelBones.empty()) return result;

    // AvatarComponent.Draw: world._3D.DrawMesh(Matrix.CreateRotationY((float)(Math.PI-RadianDirection))*this.World, ...)
    // EntityComponent.World: Matrix.CreateTranslation(WorldSpace.GetWorldFromTile(Position))
    Matrix world = Matrix::CreateRotationY((float)(M_PI - radianDirection)) *
                   Matrix::CreateTranslation(WorldCamera::GetWorldFromTile(tilePosition));
    Matrix wvp = world * viewProjectionViewport;

    // vsVitaboy: position = (1-w)*mul(pos, SkelBindings[x]) + w*mul(bv, SkelBindings[y]); then World*View*Projection.
    // The camera is orthographic (affine), so fold each bone matrix with the whole transform.
    if (scratch && skelBones.size() <= AvatarDrawScratch::BoneLimit && !scratch->GeometryWork)
        scratch->GeometryWork.reset(new (std::nothrow) AvatarDrawScratch::Geometry);
    auto* geometry = scratch ? scratch->GeometryWork.get() : nullptr;
    std::vector<Matrix> transientBoneToScreen;
    auto* boneToScreen = WorkBuffer(geometry ? &geometry->BoneToScreen : nullptr, transientBoneToScreen, skelBones.size());
    if (static_cast<size_t>(options.HeadBone) < skelBones.size()) {
        Matrix collapsed = wvp;
        collapsed.M11 = collapsed.M12 = collapsed.M13 = 0;
        collapsed.M21 = collapsed.M22 = collapsed.M23 = 0;
        collapsed.M31 = collapsed.M32 = collapsed.M33 = 0;
        std::fill_n(boneToScreen, skelBones.size(), collapsed);
        boneToScreen[options.HeadBone] = skelBones[options.HeadBone] * wvp;
    } else {
        for (size_t i = 0; i < skelBones.size(); i++) boneToScreen[i] = skelBones[i] * wvp;
    }

    RasterTarget t;
    t.fb = &color;
    t.zb = (depth.Depth != nullptr && depth.Width >= color.Width && depth.Height >= color.Height) ? &depth : nullptr;
    t.cx0 = 0; t.cy0 = 0; t.cx1 = color.Width; t.cy1 = color.Height;
    if (options.Clip.Width > 0 && options.Clip.Height > 0) {
        t.cx0 = std::max(t.cx0, options.Clip.X); t.cy0 = std::max(t.cy0, options.Clip.Y);
        t.cx1 = std::min(t.cx1, options.Clip.X + options.Clip.Width); t.cy1 = std::min(t.cy1, options.Clip.Y + options.Clip.Height);
    }
    if (options.CullOffscreen && options.HeadBone < 0 &&
        AvatarOutside(avatar, boneToScreen, skelBones.size(), t)) {
#if defined(__vita__)
        if (FSO::Common::VitaLotTrace::Enabled) ++FSO::Common::VitaLotTrace::AvatarBoundsCulled;
#endif
        return result;
    }
    t.tintR = options.Tint.R + (options.Tint.R >> 7); // 255 -> 256
    t.tintG = options.Tint.G + (options.Tint.G >> 7);
    t.tintB = options.Tint.B + (options.Tint.B >> 7);
    t.tintA = options.Tint.A + (options.Tint.A >> 7);
    t.bilinear = options.Bilinear;
    t.depthTest = options.DepthTest;
    t.depthWrite = options.DepthWrite;
    t.cull = options.Cull;
    t.stats = &result;
    t.depthWriter = writer;
    t.depthContext = context;
    t.portableCapture = options.PortableCapture;
    t.portableOwner = options.PortableOwner;
    const float dS = options.DepthScale, dO = options.DepthOffset;
    t.zLo = std::min(dO, dS + dO); t.zHi = std::max(dO, dS + dO);

    float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
    std::vector<ScreenVert> transientVertices;
    std::vector<Vector3> transientNormals;
    std::vector<FSO::Common::TS1::AvatarRGB> transientFactors;
    std::vector<Matrix> transientBoneToWorld;
    Matrix* boneToWorld = nullptr;
    const bool haveRig=options.OriginalMaterials && options.OriginalLighting && options.OriginalLighting->Enabled;
    int32_t nbones = (int32_t)skelBones.size();
    for (auto& binding : avatar.Bindings) {
        Mesh* mesh = binding->Mesh;
        if (mesh == nullptr) continue;
        // DVD005d337d/005d378c: mode0 selects TEXTURE; modes1/2 modulate
        // DIFFUSE. The existing ambient shader remains the lit fallback until
        // the actor-owned light rig is available. Sampling stays independent.
        const bool textureOnly=options.OriginalMaterials && binding->OriginalMaterial.Mode==0 &&
            !binding->OriginalMaterial.SpecialBlend;
        t.tintR=textureOnly?256:options.Tint.R+(options.Tint.R>>7);
        t.tintG=textureOnly?256:options.Tint.G+(options.Tint.G>>7);
        t.tintB=textureOnly?256:options.Tint.B+(options.Tint.B>>7);
        t.tex = binding->Texture;
        auto& vb = mesh->VertexBuffer;
        if (vb.empty()) continue;
        float meshMinX = 1e30f, meshMinY = 1e30f, meshMaxX = -1e30f, meshMaxY = -1e30f;
        auto* sv = WorkBuffer(geometry ? &geometry->Vertices : nullptr, transientVertices, vb.size());
#if defined(__vita__)
        namespace trace=FSO::Common::VitaLotTrace;
        const auto geometryStart=trace::Enabled?trace::Now():0;
#endif
        for (size_t i = 0; i < vb.size(); i++) {
            auto& v = vb[i];
            int32_t bx = (int32_t)v.Parameters.X;
            if (bx < 0 || bx >= nbones) bx = 0;
            const float w = v.Parameters.Z;
            const Matrix* blendBone = nullptr;
            if (w != 0) {
                int32_t by = (int32_t)v.Parameters.Y;
                if (by < 0 || by >= nbones) by = 0;
                blendBone = &boneToScreen[by];
            }
            const auto scalar = [&] {
                Vector3 p = Transform(v.Position,boneToScreen[bx]);
                if(blendBone) p = p * (1.0f - w) + Transform(v.BvPosition,*blendBone) * w;
                return p;
            };
            Vector3 p;
#if defined(__vita__) && defined(__ARM_NEON)
            if(trace::AvatarNeon){
                p=ProjectNeon(v.Position,boneToScreen[bx],v.BvPosition,blendBone,w);
                if(trace::AvatarNeonCheck){
                    const auto reference=scalar();
                    ++trace::AvatarNeonCompared;
                    static_assert(sizeof(Vector3)==3*sizeof(float), "exact projection comparison");
                    if(std::memcmp(&p,&reference,sizeof(p))!=0){
                        ++trace::AvatarNeonMismatches;
                        p=reference;
                    }
                }
            } else
#endif
            p=scalar();
            sv[i] = ScreenVert{ p.X, p.Y, p.Z * dS + dO };
            meshMinX = std::min(meshMinX, p.X); meshMaxX = std::max(meshMaxX, p.X);
            meshMinY = std::min(meshMinY, p.Y); meshMaxY = std::max(meshMaxY, p.Y);
        }
#if defined(__vita__)
        if(trace::Enabled)trace::Current.AvatarGeometry+=trace::Now()-geometryStart;
#endif
        minX = std::min(minX, meshMinX); maxX = std::max(maxX, meshMaxX);
        minY = std::min(minY, meshMinY); maxY = std::max(maxY, meshMaxY);
        // A posed binding entirely outside the viewport or pick rectangle cannot
        // cover a pixel. Keep counting valid faces for the renderer's diagnostics.
        const bool visible = meshMaxX >= t.cx0 && meshMinX < t.cx1 &&
                             meshMaxY >= t.cy0 && meshMinY < t.cy1;
        const bool gouraud=visible && haveRig && binding->OriginalMaterial.Mode>0;
        FSO::Common::TS1::AvatarRGB* factors = nullptr;
        if(gouraud) {
#if defined(__vita__)
            trace::PhaseTimer lightingTime(trace::Current.AvatarLighting);
#endif
            if (geometry && skelBones.size() <= AvatarDrawScratch::BoneLimit &&
                vb.size() <= AvatarDrawScratch::VertexLimit && !scratch->LightingWork)
                scratch->LightingWork.reset(new (std::nothrow) AvatarDrawScratch::Lighting);
            auto* lighting = scratch ? scratch->LightingWork.get() : nullptr;
            if (!boneToWorld) {
                boneToWorld = WorkBuffer(lighting ? &lighting->BoneToWorld : nullptr, transientBoneToWorld, skelBones.size());
                for(size_t i=0;i<skelBones.size();++i) boneToWorld[i]=skelBones[i]*world;
            }
            auto* normals = WorkBuffer(lighting ? &lighting->Normals : nullptr, transientNormals, vb.size());
            PoseAvatarNormals(*mesh, boneToWorld, skelBones.size(), normals);
            factors = WorkBuffer(lighting ? &lighting->Factors : nullptr, transientFactors, vb.size());
            for (size_t i = 0; i < vb.size(); ++i)
                factors[i] = FSO::Common::TS1::AvatarVertexFactors(normals[i], binding->OriginalMaterial,
                    *options.OriginalLighting);
        }
        auto& ib = mesh->IndexBuffer;
        const auto raster = [&](auto color, int i0,int i1,int i2,
                const FSO::Common::TS1::AvatarRGB* a=nullptr, const FSO::Common::TS1::AvatarRGB* b=nullptr,
                const FSO::Common::TS1::AvatarRGB* c=nullptr) {
            constexpr auto mode=decltype(color)::value;
            if (writer) RasterTriangle<mode,true>(t,sv[i0],sv[i1],sv[i2],vb[i0].TextureCoordinate,
                vb[i1].TextureCoordinate,vb[i2].TextureCoordinate,a,b,c);
            else RasterTriangle<mode,false>(t,sv[i0],sv[i1],sv[i2],vb[i0].TextureCoordinate,
                vb[i1].TextureCoordinate,vb[i2].TextureCoordinate,a,b,c);
        };

        int32_t nv = (int32_t)vb.size();
#if defined(__vita__)
        trace::PhaseTimer rasterTime(trace::Current.AvatarRaster);
#endif
        for (size_t f = 0; f + 2 < ib.size(); f += 3) {
            int32_t i0 = ib[f], i1 = ib[f + 1], i2 = ib[f + 2];
            if (i0 < 0 || i1 < 0 || i2 < 0 || i0 >= nv || i1 >= nv || i2 >= nv) continue;
            result.Triangles++;
            if(visible) {
                if (gouraud)
                    raster(std::integral_constant<RasterColor,RasterColor::OriginalLit>{},i0,i1,i2,&factors[i0],&factors[i1],&factors[i2]);
                else if (haveRig && textureOnly)
                    raster(std::integral_constant<RasterColor,RasterColor::OriginalTexture>{},i0,i1,i2);
                else
                    raster(std::integral_constant<RasterColor,RasterColor::Tint>{},i0,i1,i2);
            }
        }
    }
    if (maxX >= minX) {
        result.MinX = (int32_t)std::floor(minX); result.MinY = (int32_t)std::floor(minY);
        result.MaxX = (int32_t)std::ceil(maxX); result.MaxY = (int32_t)std::ceil(maxY);
    }
    return result;
}


}}
