/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "VitaTerrainUploadPlan.h"
#include "gfx/sprite_renderer.h"
#include "world/PortableTerrainDelta.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <new>
#include <vector>

namespace odh::vita {

// Owned and consumed by the one VitaGL context used by the world presenter.
// Only the two staging textures and the initial upload source receive CPU
// writes. The two retained destinations are written by the graphics queue.
class TerrainTransfer {
public:
    using Frame=FSO::LotView::PortableSceneFrame;
    using Image=FSO::LotView::PortableSceneImage;
    using Delta=FSO::LotView::PortableTerrainDelta;

    enum class Pass : unsigned { Atlas, Anchored, Strips, Reused };
    struct Work {
        Pass Mode=Pass::Atlas;
        unsigned Bytes=0,Replacements=0;
    };

    void Invalidate() { Valid.reset(); }
    void Release() { Invalidate(); Buffers.reset(); Suspended=false; }

    Work Prepare(ts::SpriteRenderer& renderer,const Frame& next,const Frame* displayed) {
        Work result;
        if (!next.Terrain || Suspended) return result;
        const auto& image=*next.Terrain;
        if (Buffers && (Buffers->Width!=image.width || Buffers->Height!=image.height)) Release();
        if (Buffers && vglMemFree(VGL_MEM_VRAM)<AtlasReserve) {
            Release();
            Suspended=true;
            return result;
        }
        if (Valid.lock()==next.Terrain) return {Pass::Reused,0,0};
        const auto& delta=next.TerrainScroll;
        if (!displayed || !displayed->Terrain || delta.Base.lock()!=displayed->Terrain ||
            next.ImageGeneration!=displayed->ImageGeneration ||
            !Matches(image,next.Width,next.Height) || !Matches(*displayed->Terrain,next.Width,next.Height)) {
            Invalidate();
            return result;
        }

        const auto uploads=TerrainUploadPlan::Build(next.Width,next.Height,delta.Shift,delta.Repaired);
        if (!uploads.Count) {
            Invalidate();
            return result;
        }

        const bool anchor=Valid.lock()!=displayed->Terrain;
        try {
            if (!Ensure(next.Width,next.Height)) return result;
            auto& b=*Buffers;
            if (anchor) {
                result.Replacements+=b.Source.Upload(b.Width,b.Height,renderer.terrain_pixels(*displayed->Terrain));
                result.Bytes+=unsigned(Size(b.Width,b.Height)*sizeof(uint32_t));
                b.Target[b.Current].Bind();
                renderer.blit_region(b.Source.Id,b.Width,b.Height,b.Width,b.Height,
                    0,0,b.Width,b.Height,0,0,b.Width,b.Height,false,ts::SpriteRenderer::BlitBlend::Opaque);
            }

            glDisable(GL_SCISSOR_TEST);
            const unsigned dest=1-b.Current;
            b.Target[dest].Bind();
            renderer.blit(b.Target[b.Current].Color.Id,b.Width,b.Height,b.Width,b.Height,
                delta.Shift.X,delta.Shift.Y,false);
            for (size_t i=0;i<uploads.Count;++i) {
                const auto& upload=uploads.Uploads[i];
                const auto& rectangle=upload.Bounds;
                const int width=rectangle.Width,height=rectangle.Height;
                const auto& texture=upload.Horizontal?b.Wide:b.Tall;
                const auto& repair=delta.Repaired[upload.Repair];
                const int pitch=image.TerrainDelta?repair.Width:b.Width;
                const size_t sourceOffset=image.TerrainDelta?
                    size_t(rectangle.Y-repair.Y)*pitch+size_t(rectangle.X-repair.X):
                    size_t(rectangle.Y)*pitch+size_t(rectangle.X);
                const uint32_t* source=image.TerrainDelta?
                    image.TerrainDelta->Strip(upload.Repair):image.rgba.data();
                const uint32_t* pixels=source+sourceOffset;
                if (pitch!=width && height>1) {
                    b.Scratch.resize(Size(width,height));
                    for (int y=0;y<height;++y)
                        std::copy_n(pixels+size_t(y)*pitch,width,b.Scratch.begin()+size_t(y)*width);
                    pixels=b.Scratch.data();
                }
                result.Replacements+=texture.Upload(width,height,pixels);
                result.Bytes+=unsigned(Size(width,height)*sizeof(uint32_t));
                renderer.blit_region(texture.Id,texture.Width,texture.Height,b.Width,b.Height,
                    rectangle.X,rectangle.Y,width,height,0,0,width,height,false,ts::SpriteRenderer::BlitBlend::Opaque);
            }
            ts::gl::BindFramebuffer(GL_FRAMEBUFFER,0);
            if (glGetError()!=GL_NO_ERROR) {
                Release();
                Suspended=true;
                return {};
            }
            b.Current=dest;
            Valid=next.Terrain;
            result.Mode=anchor?Pass::Anchored:Pass::Strips;
            return result;
        } catch (const std::bad_alloc&) {
            ts::gl::BindFramebuffer(GL_FRAMEBUFFER,0);
            Release();
            Suspended=true;
            return {};
        }
    }

    GLuint TextureForDraw() const { return Buffers->Target[Buffers->Current].Color.Id; }

private:
    static constexpr int Band=TerrainUploadPlan::Band;
    static constexpr size_t AtlasReserve=4u*1024u*1024u;
    static size_t Size(int w,int h) { return size_t(w)*size_t(h); }
    static bool Matches(const Image& image,int w,int h) {
        return w>0 && h>0 && w<=960 && h<=544 && image.width==w && image.height==h &&
            Delta::HasColor(image);
    }
    struct Texture {
        int Width,Height;
        GLuint Id=0;
        Texture(int width,int height):Width(width),Height(height) {
            glGenTextures(1,&Id);
            if (!Id) return;
            ts::gl::ActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D,Id);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,Width,Height,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
        }
        ~Texture() { if (Id) glDeleteTextures(1,&Id); }
        Texture(const Texture&)=delete;
        Texture& operator=(const Texture&)=delete;

        bool Upload(int width,int height,const uint32_t* source) const {
            ts::gl::ActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D,Id);
            glPixelStorei(GL_UNPACK_ROW_LENGTH,0);
            const void* before=vglGetTexDataPointer(GL_TEXTURE_2D);
            glTexSubImage2D(GL_TEXTURE_2D,0,0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,source);
            return before!=vglGetTexDataPointer(GL_TEXTURE_2D);
        }
    };
    struct Surface {
        Texture Color;
        GLuint Fbo=0;
        bool Ready=false;
        Surface(int w,int h):Color(w,h) {
            if (!Color.Id) return;
            ts::gl::GenFramebuffers(1,&Fbo);
            if (!Fbo) return;
            Bind();
            glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,Color.Id,0);
            Ready=ts::gl::CheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE;
        }
        ~Surface() { if (Fbo) ts::gl::DeleteFramebuffers(1,&Fbo); }
        Surface(const Surface&)=delete;
        Surface& operator=(const Surface&)=delete;
        void Bind() const { ts::gl::BindFramebuffer(GL_FRAMEBUFFER,Fbo); }
    };
    struct Storage {
        int Width,Height;
        Surface Target[2];
        Texture Source,Wide,Tall;
        std::vector<uint32_t> Scratch;
        unsigned Current=0;
        Storage(int w,int h):Width(w),Height(h),Target{{w,h},{w,h}},Source(w,h),Wide(w,Band),Tall(Band,h) {
            ts::gl::BindFramebuffer(GL_FRAMEBUFFER,0);
            Scratch.reserve(Size(std::max(w,h),Band));
        }
        bool Ready() const { return Target[0].Ready && Target[1].Ready && Source.Id && Wide.Id && Tall.Id; }
    };

    bool Ensure(int width,int height) {
        if (Buffers) return true;
        // Three RGBA images, two potential depth buffers, staging and space
        // left for the existing world/HUD atlases. Err toward the old path.
        const size_t need=5*Size(width,height)*sizeof(uint32_t)+1024u*1024u+AtlasReserve;
        if (vglMemFree(VGL_MEM_VRAM)<need) return false;
        auto b=std::make_unique<Storage>(width,height);
        if (!b->Ready() || glGetError()!=GL_NO_ERROR) {
            Suspended=true;
            return false;
        }
        Buffers=std::move(b);
        return true;
    }

    std::unique_ptr<Storage> Buffers;
    std::weak_ptr<const Image> Valid;
    bool Suspended=false;
};
} // namespace odh::vita
