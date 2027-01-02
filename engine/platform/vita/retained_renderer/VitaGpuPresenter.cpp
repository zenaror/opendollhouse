/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaGpuPresenter.h"
#if defined(ODH_VITA_TERRAIN_STRIPS)
#include "VitaTerrainTransfer.h"
#endif
#include "../VitaSceneStage.h"
#include "../VitaPosePool.h"
#include "../VitaHudFrame.h"
#include "../VitaScenePlan.h"
#include "../VitaImageLifetime.h"
#include "app/ui/PortableHudDrawList.h"
#include <unordered_map>
#include "gfx/sprite_renderer.h"
#include "gfx/lot_layer.h"
#include "core/fast_clock.h"
#include <algorithm>
#include <cstdio>

namespace odh::vita {
using FSO::LotView::PortableSceneFrame;
using ts::DrawBounds;

struct GpuPresenter::Impl {
    ts::SpriteRenderer Renderer;
    std::shared_ptr<const simapp::native_hud::DrawList> NativeHud;
    ts::DrawList NativeHudDraws;
    GLuint NativeHudFallbackTexture=0;
    int NativeHudFallbackWidth=0,NativeHudFallbackHeight=0;
    std::shared_ptr<const simapp::native_hud::DrawList> NativeHudFallbackFrame;

    std::unordered_map<const ts::Image*,std::weak_ptr<const ts::Image>> NativeHudOwners;

    void SetNativeHud(std::shared_ptr<const simapp::native_hud::DrawList> frame) {
        if(frame==NativeHud) return;
        NativeHud=std::move(frame);
        NativeHudDraws.cmds.clear();
        std::vector<const ts::Image*> retired;
        for(auto it=NativeHudOwners.begin();it!=NativeHudOwners.end();) {
            if(it->second.expired()) {
                retired.push_back(it->first);
                it=NativeHudOwners.erase(it);
            } else ++it;
        }
        if(!retired.empty())Renderer.forget(retired);
        if(!NativeHud)return;
        NativeHudDraws.cmds.reserve(NativeHud->Sprites.size());
        for(const auto& sprite:NativeHud->Sprites) {
            if(sprite.Texture) {
                NativeHudOwners.try_emplace(sprite.Texture.get(),sprite.Texture);
                NativeHudDraws.sprite(*sprite.Texture,sprite.X,sprite.Y);
            } else NativeHudDraws.rect(sprite.X,sprite.Y,sprite.Width,sprite.Height,sprite.Color);
        }
    }

    ts::LotLayer Layer;
    std::shared_ptr<const Scene> Previous;
    ScenePlan Pending;
    std::unique_ptr<SceneStage> NativePoseStage;
    const CursorImage* LastCursor = nullptr;
    GLuint CursorTexture = 0, InvertTexture = 0;
    bool HasInvert = false;
    bool Profile = false;
    bool DirectHud = false;
#if defined(ODH_VITA_TERRAIN_STRIPS)
    TerrainTransfer Terrain;
    bool UseTerrainTransfer = false;
    bool TerrainWasSeparate = false;
#endif
    bool UseCameraLayer = false;
    unsigned CameraLayerScrolls=0;
    bool UseGroupedDamage = false;
    bool UseImageLifetime = false;
    ImageLifetime ImageOwners;
    bool KeepLotAtlas=false;
    // This vitaGL release retains sampled textures for four submitted frames.
    // A five-slot ring can reuse a texture outside that window even when
    // every presentation contains new content and no repetitions occur.
    GLuint HudTextures[5]{};
    int HudSlots=3;
    int HudWidth=0,HudHeight=0,HudIndex=-1;
    std::shared_ptr<const HudFrame> HudMirrors[5];
    std::vector<uint32_t> HudScratch;
    struct WorldTimings {
        double scene=0, atlas=0, damage=0, draw=0;
        double workerPlan=0;
        uint64_t frames=0, repeats=0, full=0, regions=0, pixels=0;
        uint64_t posesBuilt=0, posesReused=0, posesDeferred=0;
        uint64_t meshesBuilt=0, meshesReused=0;
        uint64_t groupsBuilt=0, groupsReused=0;
        uint64_t imageAdds=0,imageRetires=0,imageEpochs=0,imagePrepares=0;
    } Timings;
    DrawTiming LastDraw;
    double OutputMs=0, HudMs=0, CursorMs=0;
    bool CensorActive=false;
    unsigned CensorSamples=0;
    double CensorTime=0,CensorPeak=0;

    double Stamp() const {
        return Profile ? std::chrono::duration<double,std::milli>(ts::FastClock::now().time_since_epoch()).count() : 0;
    }

    void ReportProfile() {
        if (!Profile || Timings.frames<60) return;
        const auto n=double(Timings.frames);
        std::printf("[vita-gpu-profile] frames=%llu repeats=%llu full=%llu regions_per_frame=%.2f damage_pixels=%.0f scene_ms=%.3f atlas_ms=%.3f damage_ms=%.3f fbo_draw_ms=%.3f world_blit_ms=%.3f hud_blit_ms=%.3f cursor_ms=%.3f worker_plan_ms=%.3f poses_built=%llu poses_reused=%llu poses_deferred=%llu mesh_packets_built=%llu mesh_packets_reused=%llu sprite_groups_built=%llu sprite_groups_reused=%llu image_adds=%llu image_retires=%llu image_epochs=%llu image_prepares=%llu\n",
            static_cast<unsigned long long>(Timings.frames),static_cast<unsigned long long>(Timings.repeats),
            static_cast<unsigned long long>(Timings.full),Timings.regions/n,Timings.pixels/n,
            Timings.scene/n,Timings.atlas/n,Timings.damage/n,Timings.draw/n,OutputMs/n,HudMs/n,CursorMs/n,Timings.workerPlan/n,
            static_cast<unsigned long long>(Timings.posesBuilt),static_cast<unsigned long long>(Timings.posesReused),
            static_cast<unsigned long long>(Timings.posesDeferred),
            static_cast<unsigned long long>(Timings.meshesBuilt),static_cast<unsigned long long>(Timings.meshesReused),
            static_cast<unsigned long long>(Timings.groupsBuilt),static_cast<unsigned long long>(Timings.groupsReused),
            static_cast<unsigned long long>(Timings.imageAdds),static_cast<unsigned long long>(Timings.imageRetires),
            static_cast<unsigned long long>(Timings.imageEpochs),static_cast<unsigned long long>(Timings.imagePrepares));
        Timings={};OutputMs=HudMs=CursorMs=0;
    }

    ~Impl() {
        ReleaseHud();
        if(NativeHudFallbackTexture)glDeleteTextures(1,&NativeHudFallbackTexture);
        if (CursorTexture) glDeleteTextures(1,&CursorTexture);
        if (InvertTexture) glDeleteTextures(1,&InvertTexture);
    }

    void ReleaseHud() {
        if (HudIndex>=0) glFinish();
        for (auto& texture:HudTextures) {
            if (texture) glDeleteTextures(1,&texture);
            texture=0;
        }
        for (auto& mirror:HudMirrors) mirror.reset();
        HudIndex=-1;HudWidth=HudHeight=0;
    }

    bool DrawNativeHud(int cw,int ch,int w,int h,const SDL_Rect& viewport) {
        if(!NativeHud)return true;
        for(const auto& sprite:NativeHud->Sprites) {
            if(sprite.Texture)++LastDraw.NativeHudSprites;
            else ++LastDraw.NativeHudRects;
        }
        const auto began=Stamp();
        const bool prepared=Renderer.prepare(NativeHudDraws);
        LastDraw.NativeHudPrepare=Stamp()-began;
        const auto drawBegan=Stamp();
        if(prepared) {
            Renderer.draw_viewport(NativeHudDraws,cw,ch,0,0,1,
                viewport.x,h-viewport.y-viewport.h,viewport.w,viewport.h);
            glViewport(0,0,w,h);
            LastDraw.NativeHudDraw=Stamp()-drawBegan;
            return true;
        }
        LastDraw.NativeHudFallback=true;
        // A full world atlas must not make the HUD disappear. The fallback
        // is the same immutable draw packet composed into an independent
        // premultiplied texture, only when native atlas preparation fails.
        if(NativeHudFallbackFrame!=NativeHud) {
            std::vector<uint32_t> pixels;
            try { simapp::native_hud::RasterizePremultiplied(*NativeHud,pixels); }
            catch(const std::bad_alloc&) { return false; }
            if(!NativeHudFallbackTexture)glGenTextures(1,&NativeHudFallbackTexture);
            if(!NativeHudFallbackTexture)return false;
            glBindTexture(GL_TEXTURE_2D,NativeHudFallbackTexture);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
            if(NativeHudFallbackWidth!=cw || NativeHudFallbackHeight!=ch) {
                glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,cw,ch,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
                NativeHudFallbackWidth=cw;NativeHudFallbackHeight=ch;
            } else glTexSubImage2D(GL_TEXTURE_2D,0,0,0,cw,ch,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
            if(glGetError()!=GL_NO_ERROR)return false;
            NativeHudFallbackFrame=NativeHud;
        }
        Renderer.blit_region(NativeHudFallbackTexture,cw,ch,w,h,viewport.x,viewport.y,
            viewport.w,viewport.h,0,0,cw,ch,false,ts::SpriteRenderer::BlitBlend::Premultiplied);
        LastDraw.NativeHudDraw=Stamp()-drawBegan;
        return true;
    }

    bool UploadHud(const std::vector<uint32_t>& pixels,int width,int height) {
        if (!DirectHud || width<=0 || height<=0 || pixels.size()!=size_t(width)*height) return false;
        if (width!=HudWidth || height!=HudHeight) {
            ReleaseHud();
            HudWidth=width;HudHeight=height;
        }
        // Keep the last submitted HUD immutable while the GPU/scanout uses it.
        // The full RGBA buffer takes the direct vitaGL upload path without SDL's
        // canvas mirror or CPU pixel comparison.
        const int next=(HudIndex+1)%HudSlots;
        (void)glGetError();
        ts::gl::ActiveTexture(GL_TEXTURE0);
        glPixelStorei(GL_UNPACK_ROW_LENGTH,0);
        if (!HudTextures[next]) {
            glGenTextures(1,HudTextures+next);
            glBindTexture(GL_TEXTURE_2D,HudTextures[next]);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,width,height,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
        } else {
            glBindTexture(GL_TEXTURE_2D,HudTextures[next]);
            glTexSubImage2D(GL_TEXTURE_2D,0,0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
        }
        const auto error=glGetError();
        if (error!=GL_NO_ERROR || !HudTextures[next]) {
            std::fprintf(stderr,"[vita-gpu-world] direct HUD allocation/upload failed: GL 0x%x\n",unsigned(error));
            ReleaseHud();DirectHud=false;return false;
        }
        HudIndex=next;
        HudMirrors[next].reset();
        return true;
    }

    bool UploadHudCells(std::shared_ptr<const HudFrame> frame,size_t& bytes,bool& unchanged) {
        bytes=0;unchanged=false;
        if (!DirectHud || !frame) return false;
        if (HudIndex>=0 && HudMirrors[HudIndex]==frame) { unchanged=true;return true; }
        const int next=(HudIndex+1)%HudSlots;
        const auto& old=HudMirrors[next];
        if (frame->Width!=HudWidth || frame->Height!=HudHeight || !old || !HudTextures[next]) {
            // Initial publication (or returning from a full-screen menu):
            // seed the whole texture once, including transparent pixels.
            std::vector<uint32_t> initial;
            frame->Rasterize(initial);
            if (!UploadHud(initial,frame->Width,frame->Height)) return false;
            bytes=initial.size()*sizeof(uint32_t);
            HudMirrors[HudIndex]=std::move(frame);
            return true;
        }
        // Reserve before any texture mutation. A failed allocation leaves
        // both the texture and its published mirror coherent.
        HudScratch.reserve(size_t(frame->Width)*HudFrame::CellHeight);
        (void)glGetError();
        ts::gl::ActiveTexture(GL_TEXTURE0);
        glPixelStorei(GL_UNPACK_ROW_LENGTH,0);
        glBindTexture(GL_TEXTURE_2D,HudTextures[next]);
        for(int y=0;y<frame->Rows();++y) for(int x=0;x<frame->Columns();) {
            if (frame->At(x,y)==old->At(x,y)) {++x;continue;}
            int end=x+1;
            while(end<frame->Columns() && frame->At(end,y)!=old->At(end,y)) ++end;
            frame->CopySpan(y,x,end,HudScratch);
            const int width=std::min(frame->Width,end*HudFrame::CellWidth)-x*HudFrame::CellWidth;
            glTexSubImage2D(GL_TEXTURE_2D,0,x*HudFrame::CellWidth,y*HudFrame::CellHeight,
                width,frame->HeightAt(y),GL_RGBA,GL_UNSIGNED_BYTE,HudScratch.data());
            bytes+=HudScratch.size()*sizeof(uint32_t);
            x=end;
        }
        const auto error=glGetError();
        if (error!=GL_NO_ERROR) {
            std::fprintf(stderr,"[vita-native-hud] cell upload failed: GL 0x%x\n",unsigned(error));
            ReleaseHud();DirectHud=false;bytes=0;return false;
        }
        HudIndex=next;
        HudMirrors[next]=std::move(frame);
        return true;
    }

    void ResetWorld(bool resetPoses=true) {
#if defined(ODH_VITA_TERRAIN_STRIPS)
        TerrainWasSeparate=false;
        if (resetPoses) {
            Terrain.Release();
            Renderer.release_terrain_pixels();
        } else {
            Terrain.Invalidate();
        }
#endif
        if (resetPoses && NativePoseStage) NativePoseStage->Reset();
        if (CensorActive && CensorSamples)
            std::printf("[vita-native-censor] end samples=%u mean_ms=%.3f max_ms=%.3f\n",
                CensorSamples,CensorTime/CensorSamples,CensorPeak);
        CensorActive=false;CensorSamples=0;CensorTime=CensorPeak=0;
        Pending.reset();
        ImageOwners.Clear();
        if (!Previous) return;
        Renderer.reset_atlas();
        Previous.reset();
    }

    bool World(std::shared_ptr<const PortableSceneFrame> frame,bool allowStale=false,bool loading=false) {
        RawSpriteComposer::WarmImages warm;
        if (frame && frame->AvatarReadModel) {
            if (!NativePoseStage) return false;
            const auto began=Stamp();
            const auto beforeWaits=NativePoseStage->BlockingWaits();
            try {
                auto result=NativePoseStage->Resolve(std::move(frame),allowStale);
                frame=std::move(result.FrameData);
                if (loading && !result.Stale) warm=std::move(result.Warm);
                if(result.Plan)Pending=std::move(result.Plan);
                LastDraw.SceneWorker=result.WorkerMs;
                LastDraw.SceneWait=result.WaitMs;
                LastDraw.Stale=result.Stale;
                const auto afterWaits=NativePoseStage->BlockingWaits();
                LastDraw.SceneBlockingWaits=unsigned(afterWaits.Count-beforeWaits.Count);
                LastDraw.SceneBlockingMs=afterWaits.Milliseconds-beforeWaits.Milliseconds;
            } catch (const std::exception& error) {
                std::fprintf(stderr,"[vita-native-pose-stage] %s\n",error.what());
                return false;
            }
            if (Profile) LastDraw.PoseStage=Stamp()-began;
        }

        if (!frame || !frame->Terrain) { ResetWorld(); return false; }
        if (Previous && Previous->Frame == frame) {
            LastDraw.Repeat=true;
            if (Profile) ++Timings.repeats;
            return true;
        }
        auto prepared=std::move(Pending);
        if (prepared && prepared->Data->Frame!=frame) prepared.reset();
        const int w=frame->Width,h=frame->Height;
        bool full = !Previous || !Layer.ready(w,h);
        if (!Layer.ensure(w,h)) return false;
        if (Previous && Previous->Frame->ImageGeneration != frame->ImageGeneration) {
            if (KeepLotAtlas && ImageLifetime::AcrossEpoch(*Previous->Frame,*frame)) {
                // Discard geometry/damage history before retiring old image
                // owners. Observe + forget below runs before any atlas lookup.
                Previous.reset();
#if defined(ODH_VITA_TERRAIN_STRIPS)
                TerrainWasSeparate=false;
                Terrain.Invalidate();
#endif
            } else ResetWorld(false);
            full = true;
            if (Profile && UseImageLifetime) ++Timings.imageEpochs;
        }
        const bool pan=UseCameraLayer && prepared && (prepared->PanX || prepared->PanY) &&
            Previous && prepared->HasDamageFor(Previous->Frame.get());
        if (Previous && Previous->Frame->Terrain != frame->Terrain) {
            if (!UseImageLifetime
#if defined(ODH_VITA_TERRAIN_STRIPS)
                || frame->Terrain->TerrainDelta || Previous->Frame->Terrain->TerrainDelta
#endif
                ) Renderer.forget({Previous->Frame->Terrain.get()});
            if (!pan) full=true;
        }
        const auto sceneStart=Stamp();
        auto next=prepared?prepared->Data:std::make_shared<Scene>(std::move(frame),UseGroupedDamage,Previous.get());
        const ts::Image* separateTerrain=nullptr;
        GLuint terrainTexture=0;
#if defined(ODH_VITA_TERRAIN_STRIPS)
        if (UseTerrainTransfer) {
            const auto work=Terrain.Prepare(Renderer,*next->Frame,Previous?Previous->Frame.get():nullptr);
            if (work.Mode!=TerrainTransfer::Pass::Atlas) {
                separateTerrain=next->Frame->Terrain.get();
                terrainTexture=Terrain.TextureForDraw();
            }
            if (TerrainWasSeparate!=bool(separateTerrain) || (pan && !separateTerrain)) full=true;
        }
#endif
        size_t placedBefore=0,live=0,palette=0;
        if (Profile) {
            // Exclude other passes and work done before profiling began.
            Renderer.take_uploads(LastDraw.AtlasUploads,LastDraw.AtlasUploadMs);
            LastDraw.PagesBefore=Renderer.atlas_pages();
            Renderer.atlas_pixels(placedBefore,live,palette);
        }
        const auto atlasStart=Stamp();
        const auto atlas = Renderer.atlas_resets();
        // A reset requires all of this frame's images to be in the atlas
        // again, and invalidates any unchanged GPU regions.
        if(UseImageLifetime) {
            const auto changes=ImageOwners.Observe(*next->Frame);
            if(!changes.Retired.empty())Renderer.forget(changes.Retired);
            if(Profile) {
                LastDraw.ImageOwnersMs=Stamp()-atlasStart;
                Timings.imageAdds+=changes.Added;
                Timings.imageRetires+=changes.Retired.size();
            }
            // An existing packet image can acquire a new use (atlas sprite
            // or repeating mesh texture), so prepare the active draw list.
            // Already resident immutable images are only looked up.
            if (!Renderer.prepare_odh(next->List,separateTerrain)) return false;
            if(Profile)++Timings.imagePrepares;
            if(atlas!=Renderer.atlas_resets()) {
                ImageOwners.Clear();
                ImageOwners.Observe(*next->Frame);
            }
        } else if (full || !Previous || Previous->Frame->Images.size()!=next->Frame->Images.size() ||
            Renderer.atlas_resets()!=0) {
            if (!Renderer.prepare_odh(next->List,separateTerrain)) return false;
        }
        if (atlas!=Renderer.atlas_resets()) full=true;
        if (!warm.empty()) {
            // All required images are resident. Only the GL owner may use
            // the spare shelf space, and only during final lot preparation.
            const auto start=std::chrono::steady_clock::now();
            size_t pixels=0,added=0;
            for (const auto& weak:warm) {
                if (std::chrono::steady_clock::now()-start>=std::chrono::milliseconds(180)) break;
                auto image=weak.lock();
                if (!image || image->rgba.size()>800000-pixels) continue;
                try {
                    ImageOwners.TrackWarm(image);
                    if (Renderer.warm_odh(*image)) {
                        pixels+=image->rgba.size();
                        ++added;
                    }
                } catch (const std::bad_alloc&) { break; }
            }
            std::printf("[vita-zoom-atlas] added=%zu pixels=%zu elapsed_ms=%.3f\n",added,pixels,
                std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
        }
        const auto damageStart=Stamp();
        const bool planned=prepared && prepared->HasDamageFor(Previous ? Previous->Frame.get() : nullptr);
        auto dirty = full ? std::vector<DrawBounds>{Whole(w,h)} :
            planned?prepared->Dirty:UseGroupedDamage?GroupedDamage(*Previous,*next,w,h):Damage(*Previous,*next,w,h);
        if (!full) {
            for (const auto& censor:Previous->Censors) dirty.push_back(censor.Bounds);
            for (const auto& censor:next->Censors) dirty.push_back(censor.Bounds);
        }
        const auto drawStart=Stamp();
        if (pan && !full) {
            glDisable(GL_SCISSOR_TEST);
            Layer.scroll(Renderer,prepared->PanX,prepared->PanY);
        }
        Layer.bind();
        glEnable(GL_SCISSOR_TEST);
        for (size_t k=0;k<dirty.size();++k) {
            const auto& r=dirty[k];
            glScissor(int(r.x0),h-int(r.y1),int(r.x1-r.x0),int(r.y1-r.y0));
            glDepthMask(GL_TRUE); glClearDepth(1.0); glClearColor(0,0,0,1);
            glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
            if (!Renderer.draw_odh_depth(next->List,w,h,r,separateTerrain,terrainTexture,
                    pan && !full ? &prepared->RegionCommands[k] : nullptr)) {
                glDisable(GL_SCISSOR_TEST);
                return false;
            }
        }
        glDisable(GL_SCISSOR_TEST);
        if (pan && !full) ++CameraLayerScrolls;
        const auto censorStart=Stamp();
        for(const auto& censor:next->Censors)
            if (!Renderer.draw_odh_censor(censor.Bounds,censor.Block,censor.NearDepth,w,h)) return false;
        if (Profile && !next->Censors.empty()) {
            const auto elapsed=Stamp()-censorStart;
            if (!CensorActive) {
                std::printf("[vita-native-censor] begin regions=%u",unsigned(next->Censors.size()));
                for (const auto& region:next->Frame->Censors)
                    std::printf(" actor=%d",int(region.Object));
                std::printf(" first_ms=%.3f\n",elapsed);
            }
            CensorActive=true;++CensorSamples;CensorTime+=elapsed;
            CensorPeak=std::max(CensorPeak,elapsed);
            if(CensorSamples%30==0)
                std::printf("[vita-native-censor] active samples=%u mean_ms=%.3f max_ms=%.3f\n",
                    CensorSamples,CensorTime/CensorSamples,CensorPeak);
        } else if(CensorActive) {
            std::printf("[vita-native-censor] end samples=%u mean_ms=%.3f max_ms=%.3f\n",
                CensorSamples,CensorTime/CensorSamples,CensorPeak);
            CensorActive=false;CensorSamples=0;CensorTime=CensorPeak=0;
        }
        if (Profile) {
            Renderer.take_uploads(LastDraw.AtlasUploads,LastDraw.AtlasUploadMs);
            LastDraw.PagesAfter=Renderer.atlas_pages();
            LastDraw.AtlasResets=Renderer.atlas_resets()-atlas;
            size_t placedAfter=0;
            Renderer.atlas_pixels(placedAfter,live,palette);
            // After a reset only the new page set is counted.
            LastDraw.AtlasPixels=LastDraw.AtlasResets ? placedAfter : placedAfter-placedBefore;
            LastDraw.Scene=atlasStart-sceneStart;LastDraw.Atlas=damageStart-atlasStart;
            LastDraw.Damage=drawStart-damageStart;LastDraw.WorldDraw=Stamp()-drawStart;
            LastDraw.Full=full;LastDraw.Regions=static_cast<unsigned>(dirty.size());
            Timings.scene+=LastDraw.Scene;Timings.atlas+=LastDraw.Atlas;
            Timings.damage+=LastDraw.Damage;Timings.draw+=LastDraw.WorldDraw;
            if (prepared) Timings.workerPlan+=prepared->BuildMs+prepared->DamageMs;
            Timings.full+=full;Timings.regions+=dirty.size();
            Timings.meshesBuilt+=next->MeshesBuilt;Timings.meshesReused+=next->MeshesReused;
            Timings.groupsBuilt+=next->GroupsBuilt;Timings.groupsReused+=next->GroupsReused;
            Timings.posesBuilt+=next->Frame->AvatarPosesBuilt;
            Timings.posesReused+=next->Frame->AvatarPosesReused;
            Timings.posesDeferred+=next->Frame->AvatarPosesDeferred;
            for (const auto& rectangle:dirty) Timings.pixels+=static_cast<uint64_t>(Area(rectangle));
        }
#if defined(ODH_VITA_TERRAIN_STRIPS)
        TerrainWasSeparate=bool(separateTerrain);
#endif
        Previous = std::move(next);
        return true;
    }

    bool Texture(SDL_Texture* texture,int w,int h,const SDL_Rect& dest,
            const SDL_Rect& source,ts::SpriteRenderer::BlitBlend blend) {
        if (!texture || dest.w<=0 || dest.h<=0) return true;
        int tw=0,th=0;
        if (SDL_QueryTexture(texture,nullptr,nullptr,&tw,&th)!=0) return false;
        ts::gl::ActiveTexture(GL_TEXTURE0);
        if (SDL_GL_BindTexture(texture,nullptr,nullptr)!=0) return false;
        GLint id=0;glGetIntegerv(GL_TEXTURE_BINDING_2D,&id);
        if (id) Renderer.blit_region(GLuint(id),tw,th,w,h,dest.x,dest.y,dest.w,dest.h,
            source.x,source.y,source.w,source.h,false,blend);
        if (SDL_GL_UnbindTexture(texture)!=0) return false;
        if (!id) {
            SDL_SetError("VitaGL SDL texture binding returned texture zero");
            return false;
        }
        return true;
    }

    void UploadCursorTexture(GLuint& texture,const CursorImage& cursor,bool inversion) {
        if (!texture) glGenTextures(1,&texture);
        if (!texture) return;
        std::vector<uint32_t> pixels(size_t(cursor.width)*cursor.height);
        for (size_t i=0;i<pixels.size();++i) {
            if (inversion) pixels[i] = cursor.invert[i] ? 0xffffffffu : 0;
            else if (!cursor.invert[i]) {
                const auto& p=cursor.pixels[i];
                pixels[i]=uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);
            }
        }
        glBindTexture(GL_TEXTURE_2D,texture);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,cursor.width,cursor.height,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
    }

    void Cursor(const CursorImage* image,int px,int py,const SDL_Rect& viewport,
                int cw,int ch,int w,int h) {
        if (!image || px<0 || py<0 || cw<=0 || ch<=0 || image->width<=0 || image->height<=0 ||
            image->pixels.size()!=size_t(image->width)*image->height ||
            image->invert.size()!=image->pixels.size()) return;
        if (LastCursor!=image) {
            ts::gl::ActiveTexture(GL_TEXTURE0);
            UploadCursorTexture(CursorTexture,*image,false);
            HasInvert=std::any_of(image->invert.begin(),image->invert.end(),[](auto x){return x!=0;});
            if (HasInvert) UploadCursorTexture(InvertTexture,*image,true);
            LastCursor=image;
        }
        const float sx=float(viewport.w)/cw,sy=float(viewport.h)/ch;
        const float x=viewport.x+(px-image->hotspot_x)*sx,y=viewport.y+(py-image->hotspot_y)*sy;
        const float left=std::max(float(viewport.x),x),top=std::max(float(viewport.y),y);
        const float right=std::min(float(viewport.x+viewport.w),x+image->width*sx);
        const float bottom=std::min(float(viewport.y+viewport.h),y+image->height*sy);
        if (right<=left || bottom<=top || !CursorTexture) return;
        const float u=(left-x)/sx,v=(top-y)/sy,sw=(right-left)/sx,sh=(bottom-top)/sy;
        using Blend=ts::SpriteRenderer::BlitBlend;
        Renderer.blit_region(CursorTexture,image->width,image->height,w,h,left,top,right-left,bottom-top,
            u,v,sw,sh,false,Blend::Straight);
        if (HasInvert && InvertTexture) Renderer.blit_region(InvertTexture,image->width,image->height,w,h,
            left,top,right-left,bottom-top,u,v,sw,sh,false,Blend::Invert);
    }
};

GpuPresenter::GpuPresenter() : _Impl(std::make_unique<Impl>()) {}
GpuPresenter::~GpuPresenter() = default;
void GpuPresenter::EnableProfile(bool enabled) { _Impl->Profile=enabled; }
void GpuPresenter::EnableDirectHud(bool enabled) { _Impl->DirectHud=enabled; }
#if defined(ODH_VITA_TERRAIN_STRIPS)
void GpuPresenter::EnableTerrainTransfer(bool enabled,bool cameraLayer) {
    _Impl->UseTerrainTransfer=enabled;
    _Impl->UseCameraLayer=enabled && cameraLayer;
}
#endif
void GpuPresenter::EnableInvalidSpriteSkip(bool enabled) {
    _Impl->Renderer.set_skip_invalid_sprites(enabled);
}

void GpuPresenter::EnableGroupedDamage(bool enabled) {
    _Impl->UseGroupedDamage=enabled;
    if(enabled)std::printf("[vita-native-scene] grouped damage enabled\n");
}
void GpuPresenter::EnableHudLifetimeRing(bool enabled) {
    _Impl->HudSlots=enabled?5:3;
    if (enabled) std::printf("[vita-native-hud] texture lifetime ring=%d\n",_Impl->HudSlots);
}
bool GpuPresenter::EnableDeferredPoses(bool sceneWorker,bool retainMeshes,bool mailbox,bool stableImageEpoch,bool preparedGeometry,bool ownedObjectGroups,bool reuseZoomPixels,bool warmZoomAtlas,bool compactAtlas) {
    try {
        auto pool=std::make_shared<PosePool>(preparedGeometry);
        _Impl->NativePoseStage=std::make_unique<SceneStage>(
            [pool](const auto& input,auto& output){pool->Build(input,output);},sceneWorker,_Impl->UseGroupedDamage,retainMeshes,mailbox,stableImageEpoch,ownedObjectGroups,reuseZoomPixels);
        _Impl->UseImageLifetime=stableImageEpoch;
        _Impl->KeepLotAtlas=stableImageEpoch && reuseZoomPixels;
        _Impl->Renderer.set_compact_atlas(compactAtlas && _Impl->KeepLotAtlas);
        _Impl->NativePoseStage->CollectWarmImages=warmZoomAtlas && _Impl->KeepLotAtlas && ownedObjectGroups;
        std::printf("[vita-native-pose-prepared] enabled=%d\n",int(preparedGeometry));
        std::printf("[vita-native-image-lifetime] enabled=%d\n",int(stableImageEpoch));
        std::printf("[vita-native-owned-sprite-groups] enabled=%d\n",int(ownedObjectGroups));
        std::printf("[vita-native-pose-stage] workers=%u caller=1 scene_worker=%d retained_meshes=%d mailbox=%d\n",pool->WorkerCount(),int(_Impl->NativePoseStage->Asynchronous()),int(retainMeshes),int(mailbox));
        return true;
    } catch (const std::bad_alloc&) {
        return false;
    }
}

void GpuPresenter::QueueNativeScene(std::shared_ptr<const PortableSceneFrame> scene) {
    if(!_Impl->NativePoseStage || !_Impl->NativePoseStage->Asynchronous())return;
    try { _Impl->NativePoseStage->Queue(std::move(scene),CurrentScenePlan()); }
    catch(const std::exception& error) {
        std::fprintf(stderr,"[vita-native-scene] queue failed: %s\n",error.what());
        _Impl->NativePoseStage->Reset();
    }
}

bool GpuPresenter::BeginContinuousScene(bool notifyPresenter) {
    if(!_Impl->NativePoseStage)return false;
    auto previous=CurrentScenePlan();
    if(previous && previous->Data!=_Impl->Previous)previous.reset();
    return _Impl->NativePoseStage->BeginContinuous(std::move(previous),notifyPresenter,_Impl->UseCameraLayer);
}

bool GpuPresenter::PublishContinuousScene(std::shared_ptr<const VitaLotPublication> publication) {
    // The stage pointer is fixed for the Life owner's lifetime; this method
    // deliberately never touches the presenter's GL or mutable render caches.
    return _Impl->NativePoseStage && _Impl->NativePoseStage->SubmitContinuous(std::move(publication));
}

std::optional<ContinuousScenePublication> GpuPresenter::TakeContinuousScene(unsigned waitUs) {
    return _Impl->NativePoseStage?_Impl->NativePoseStage->TakeContinuous(waitUs):std::nullopt;
}

void GpuPresenter::SetContinuousDisplayed(ScenePlan plan) {
    if(_Impl->NativePoseStage && plan && plan->Data==_Impl->Previous)
        _Impl->NativePoseStage->SetContinuousDisplayed(std::move(plan));
}

bool GpuPresenter::ContinuousSceneFailed() const {
    return _Impl->NativePoseStage && _Impl->NativePoseStage->ContinuousFailed();
}

void GpuPresenter::RequestContinuousSceneStop() {
    if(_Impl->NativePoseStage)_Impl->NativePoseStage->RequestContinuousStop();
}

ContinuousSceneStats GpuPresenter::EndContinuousScene() {
    if (_Impl->UseCameraLayer && _Impl->CameraLayerScrolls) {
        std::printf("[vita-camera-layer] completed_scrolls=%u\n",_Impl->CameraLayerScrolls);
        _Impl->CameraLayerScrolls=0;
    }
    return _Impl->NativePoseStage?_Impl->NativePoseStage->EndContinuous():ContinuousSceneStats{};
}

bool GpuPresenter::WorldReady(const std::shared_ptr<const PortableSceneFrame>& scene,bool allowStale) {
    return !_Impl->NativePoseStage || _Impl->NativePoseStage->ReadyFor(scene,allowStale);
}

bool GpuPresenter::HasRetainedWorld() const { return bool(_Impl->Previous); }

void GpuPresenter::SetNativeHud(std::shared_ptr<const simapp::native_hud::DrawList> frame) {
    _Impl->SetNativeHud(std::move(frame));
}

bool GpuPresenter::UsesDirectHud() const { return _Impl->DirectHud; }
bool GpuPresenter::HasDirectHud() const { return _Impl->DirectHud && _Impl->HudIndex>=0; }
bool GpuPresenter::UploadHud(const std::vector<uint32_t>& pixels,int width,int height) {
    return _Impl->UploadHud(pixels,width,height);
}
bool GpuPresenter::UploadHudCells(std::shared_ptr<const HudFrame> frame,size_t& bytes,bool& unchanged) {
    return _Impl->UploadHudCells(std::move(frame),bytes,unchanged);
}

GpuPresenter::ScenePlan GpuPresenter::CurrentScenePlan() const {
    if (_Impl->Pending) return _Impl->Pending;
    if (!_Impl->Previous) return {};
    try {
        auto plan=std::make_shared<PreparedScene>();
        plan->Data=_Impl->Previous;
        return plan;
    } catch (const std::bad_alloc&) { return {}; }
}

std::shared_ptr<const Scene> GpuPresenter::DisplayedScene() const {return _Impl->Previous;}

GpuPresenter::ScenePlan GpuPresenter::BuildScenePlan(std::shared_ptr<const PortableSceneFrame> frame,
        const ScenePlan& previous) {
    return BuildNativeScenePlan(std::move(frame),previous);
}

void GpuPresenter::SubmitScenePlan(ScenePlan plan) { _Impl->Pending=std::move(plan); }


bool GpuPresenter::Init(std::string& error) {
    if (const auto* missing=ts::gl::load(SDL_GL_GetProcAddress)) {
        error=missing;return false;
    }
    if (!_Impl->Renderer.init(error)) return false;
    if (!_Impl->Renderer.can_composite_depth()) {
        error="SPR2 shader cannot output depth";return false;
    }
    return true;
}

bool GpuPresenter::Prepare(std::shared_ptr<const PortableSceneFrame> scene) {
    const bool profile=_Impl->Profile;
    _Impl->Profile=false;
    const bool prepared=_Impl->World(std::move(scene),false,true);
    _Impl->Profile=profile;
    ts::gl::BindFramebuffer(GL_FRAMEBUFFER,0);
    return prepared;
}

bool GpuPresenter::Draw(SDL_Renderer* renderer,SDL_Texture* canvas,SDL_Texture* backdrop,
        const SDL_Rect& viewport,int cw,int ch,std::shared_ptr<const PortableSceneFrame> scene,
        const CursorImage* cursor,int cursorX,int cursorY,bool allowStale,bool retainedOnly) {
    _Impl->LastDraw={};
    if (SDL_RenderFlush(renderer)!=0) return false;
    // SDL's shader initialization and engine uploads share the GL context.
    // Consume the preceding error before attributing errors to this draw.
    const auto previousError=glGetError();
    if (previousError!=GL_NO_ERROR)
        std::fprintf(stderr,"[vita-gpu-world] prior GL error=0x%x\n",unsigned(previousError));
    int w=0,h=0;
    if (SDL_GetRendererOutputSize(renderer,&w,&h)!=0 || w<=0 || h<=0) return false;
    const bool hasWorld=retainedOnly?bool(_Impl->Previous):bool(scene);
    if(retainedOnly && !hasWorld)return false;
    _Impl->LastDraw.WorldPacket=hasWorld;
    if (retainedOnly) {
        _Impl->LastDraw.Repeat=true;
        if(_Impl->Profile)++_Impl->Timings.repeats;
    } else if (scene && !_Impl->World(std::move(scene),allowStale)) {
        glDisable(GL_SCISSOR_TEST);
        ts::gl::BindFramebuffer(GL_FRAMEBUFFER,0);
        return false;
    }
    if (!hasWorld) { _Impl->SetNativeHud({});_Impl->ResetWorld(); }
    const auto outputStart=_Impl->Stamp();
    ts::gl::BindFramebuffer(GL_FRAMEBUFFER,0);
    glViewport(0,0,w,h);glDisable(GL_SCISSOR_TEST);
    glClearColor(0,0,0,1);glClear(GL_COLOR_BUFFER_BIT);
    using Blend=ts::SpriteRenderer::BlitBlend;
    if (backdrop && viewport.x>0 && viewport.h>0) {
        const int right=viewport.x+viewport.w;
        if (!_Impl->Texture(backdrop,w,h,{0,viewport.y,viewport.x,viewport.h},{0,0,112,600},Blend::Opaque) ||
            !_Impl->Texture(backdrop,w,h,{right,viewport.y,w-right,viewport.h},{112,0,112,600},Blend::Opaque))
            return false;
    }
    if (hasWorld) _Impl->Renderer.blit_region(_Impl->Layer.texture(),_Impl->Layer.width(),_Impl->Layer.height(),
        w,h,viewport.x,viewport.y,viewport.w,viewport.h,0,0,_Impl->Layer.width(),_Impl->Layer.height(),
        true,Blend::Opaque);
    const auto hudStart=_Impl->Stamp();
    if(!_Impl->DrawNativeHud(cw,ch,w,h,viewport)) {
        SDL_SetError("native HUD atlas and raster fallback failed");
        return false;
    }
    if (HasDirectHud() && _Impl->HudWidth==cw && _Impl->HudHeight==ch) {
        _Impl->Renderer.blit_region(_Impl->HudTextures[_Impl->HudIndex],cw,ch,w,h,
            viewport.x,viewport.y,viewport.w,viewport.h,0,0,cw,ch,false,
            hasWorld?Blend::Premultiplied:Blend::Opaque);
    } else if (!_Impl->Texture(canvas,w,h,viewport,{0,0,cw,ch},hasWorld?Blend::Premultiplied:Blend::Opaque)) return false;
    const auto cursorStart=_Impl->Stamp();
    _Impl->Cursor(cursor,cursorX,cursorY,viewport,cw,ch,w,h);
    ts::vertex_frame_done();
    if (hasWorld && _Impl->Profile) {
        ++_Impl->Timings.frames;
        _Impl->LastDraw.WorldBlit=hudStart-outputStart;_Impl->LastDraw.HudBlit=cursorStart-hudStart;
        _Impl->LastDraw.Cursor=_Impl->Stamp()-cursorStart;
        _Impl->OutputMs+=_Impl->LastDraw.WorldBlit;_Impl->HudMs+=_Impl->LastDraw.HudBlit;
        _Impl->CursorMs+=_Impl->LastDraw.Cursor;
        _Impl->ReportProfile();
    }
    const auto error=glGetError();
    if (error!=GL_NO_ERROR) {
        SDL_SetError("VitaGL drawing failed: GL error 0x%x",unsigned(error));
        return false;
    }
    return true;
}

void GpuPresenter::ResetWorld() { _Impl->ResetWorld(); }
void GpuPresenter::InvalidateCursor() { _Impl->LastCursor=nullptr; }
GpuPresenter::DrawTiming GpuPresenter::LastDrawTiming() const { return _Impl->LastDraw; }
unsigned GpuPresenter::SceneBlockingWaitCount() const {
    return _Impl->NativePoseStage?unsigned(_Impl->NativePoseStage->BlockingWaits().Count):0;
}
double GpuPresenter::SceneBlockingWaitMs() const {
    return _Impl->NativePoseStage?_Impl->NativePoseStage->BlockingWaits().Milliseconds:0;
}
}
