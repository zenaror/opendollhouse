#include "simantics/utils/VMLotDemolitionScope.h"
/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// TS1(sims): saving a lot from the app; see LotSave.h.
#include "app/front/LotSave.h"
#include "app/front/NhoodModel.h"
#include "files/LoadProgress.h"
#include "files/LotRezoneTransaction.h"
#include "app/LotSession.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "simantics/primitives/VMTS1Budget.h"
#include "simantics/utils/VMTS1LotSaver.h"
#include "simantics/utils/VMTS1InteractionCheckpoint.h"
#include "simantics/utils/VMWorldActivator.h"
#include "content/ContentManager.h"
#include "content/TS1FamilyImport.h"
#include "content/TS1NeighbourProvider.h"
#include "app/front/UserDataSetup.h"
#include "files/SafeFile.h"
#include "files/formats/iff/IffRawFile.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/FAMI.h"
#include "content/TS1CharacterFiles.h"
#include "files/formats/iff/chunks/SIMI.h"
#include "files/formats/iff/chunks/ARRY.h"
#include "world/World.h"
#include "common/TS1/TS1LotPictures.h"
#include "world/utils/TriangleRaster.h"
#include "simantics/engine/VMTS1Travel.h"
#include <cmath>
#include <stdexcept>
#include "world/model/Blueprint.h"
#include "world/components/ObjectComponent.h"
#include "world/components/TerrainComponent.h"
#include <algorithm>
#include <array>
#include <limits>
#include "simantics/VMClock.h"
#include "simantics/entities/VMEntity.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "files/formats/iff/chunks/OBJD.h"
#include <memory>
#include <set>
#include <vector>
#include "app/cas/CASFamilyWriter.h"
#include "app/front/FrontEnd.h"
#include "app/front/ResGraphics.h"
#include "app/ui/OriginalTextEncoding.h"
#include "files/formats/iff/chunks/STR.h"
#include <string_view>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#include "third_party/stb/stb_image_write.h"

namespace simapp { namespace front {

// The DVD saves independently resized full/half pairs. The second image adds
// roofs to the retained base canvas; the first inherits the live roof view.
static const int kPictureGrid = 4;

struct HalfPictures {
    std::array<FSO::Common::TS1::LotPictureSurface, 2> Images;
    FSO::Common::TS1::LotPictureMetadata Metadata;
};

struct PictureProgress {
    double Units = 0, Total = 0;
    void Add(double u) {
        Units += u;
        FSO::Files::LoadProgress::Progress("save: house pictures", (size_t)(Units * 100.0), (size_t)(Total * 100.0));
    }
};

/// Loads the sprites every object needs at the pictures' zoom (World::Draw would load them all at once).
static void PrewarmSprites(FSO::LotView::Model::Blueprint* bp, FSO::LotView::WorldState& st, PictureProgress& prog, double units) {
    auto objs = bp->Objects; // a copy: nothing may change the list while the sprites load, but be safe
    for (size_t i = 0; i < objs.size(); i++) {
        if (objs[i] == nullptr) continue;
        objs[i]->ValidateSprite(st);
        if ((i & 3) == 3) prog.Add(units * 4 / (double)objs.size());
    }
    prog.Add(units * (double)(objs.size() & 3) / (double)std::max<size_t>(1, objs.size()));
}

using namespace FSO::Common::TS1;
static bool PictureTileIsBuildable(const FSO::SimAntics::VMArchitecture& arch, int x, int y) {
    return !arch.FineBuildableArea.empty() ? arch.FineBuildableArea[size_t(y)*arch.Width+x]
                                         : arch.BuildableArea.Contains(x,y);
}

static std::pair<int, int> LotPictureCentroid(const FSO::SimAntics::VMArchitecture& arch) {
    int sumX = 0, sumY = 0, count = 0;
    for (int y = 0; y < arch.Height; ++y) for (int x = 0; x < arch.Width; ++x) {
        if (PictureTileIsBuildable(arch, x, y)) {
            sumX += x;
            sumY += y;
            ++count;
        }
    }
    count = std::max(count, 1);
    return {int(double(sumX) / count + .5), int(double(sumY) / count + .5)};
}

static std::array<LotPictureSurface,2> RenderPicturePair(LotSession& s,
    const LotPicturePlan& requested,const std::vector<uint8_t>& heights,float scale,
    int centroidX,int centroidY,LotPictureMetadata& metadata,PictureProgress& prog,
    std::optional<int8_t> exportLevel = std::nullopt,
    HalfPictures* half = nullptr) {
    auto world = s.World();
    auto ctx = s.Context();
    auto bp = s.Blueprint;
    if (!world || !ctx || !bp || !ctx->Architecture()) return {};
    ctx->PrepareVisualLighting();
    auto arch = ctx->Architecture();
    auto& st = world->State;
    const auto oldPreciseZoom=st.PreciseZoom();
    auto oldZoom = st.Zoom(); auto oldRot = st.Rotation(); auto oldLevel = st.Level(); auto oldCenter = st.CenterTile();
    auto oldCut = bp->Cutaway;
    const bool oldDynamicCut = st.DynamicCutaway;
    const auto oldBuildMode = st.BuildMode();
    bool oldRoofs = st.DrawRoofs;
    auto oldOutside = bp->OutsideColor;
    const auto oldStateOutside = st.OutsideColor;
    const auto oldRenderingThumbnail = st.RenderingThumbnail;
    const auto oldThumbnailBounds = st.ThumbnailGroundBounds;
    auto oldVisualLight = bp->VisualLight;
    const auto oldTerrainPeriod=st.TerrainPeriod;
    const auto oldTerrainDetail=st.TerrainDetail;
    const auto oldSimpleTerrain=st.SimpleTerrain;
    const auto oldTerrainSourceViewport=st.TerrainSourceViewport;
    const auto oldTerrainSourceClip=st.TerrainSourceClip;
    const auto oldAmbientLight = st._2D->AmbientLight;
    const auto oldRoofAmbient = bp->RoofComp.GetLighting().Ambient;
    const auto oldDrawAvatars = world->DrawAvatars;
    auto oldAvatarDrawHook = world->AvatarDrawHook;
    const bool oldBounds = world->TS1ScrollBounds, oldFreeCenter = world->FreeCenter;
    const st::Vector2 oldDimensions(st.WorldSpace.WorldPxWidth, st.WorldSpace.WorldPxHeight);
    // Thumbnail rendering temporarily changes the live world. Restore it on
    // success and on sprite/progress/storage exceptions alike.
    struct RestoreView {
        std::function<void()> Restore;
        ~RestoreView() noexcept { try { Restore(); } catch (...) {} }
    } restoreView{[&] {
        st.RenderingThumbnail = oldRenderingThumbnail;
        st.ThumbnailGroundBounds = oldThumbnailBounds;
        bp->VisualLight=std::move(oldVisualLight);
        st.TerrainPeriod=oldTerrainPeriod;
        st.TerrainDetail=oldTerrainDetail;
        st.SimpleTerrain=oldSimpleTerrain;
        st.TerrainSourceViewport=oldTerrainSourceViewport;
        st.TerrainSourceClip=oldTerrainSourceClip;
        st._2D->AmbientLight = oldAmbientLight;
        bp->RoofComp.SetLightingAmbient(oldRoofAmbient);
        world->DrawAvatars = oldDrawAvatars;
        world->AvatarDrawHook = std::move(oldAvatarDrawHook);
        st.Zoom(oldZoom); st.Rotation(oldRot); st.Level(oldLevel); st.BuildMode(oldBuildMode); st.PreciseZoom(oldPreciseZoom);
        st.SetDimensions(oldDimensions);
        st.CenterTile(oldCenter);
        st.DrawRoofs = oldRoofs;
        world->TS1ScrollBounds = oldBounds;
        world->FreeCenter = oldFreeCenter;
        bp->Cutaway.swap(oldCut);
        st.DynamicCutaway = oldDynamicCut;
        bp->OutsideColor = oldOutside;
        st.OutsideColor = oldStateOutside;
        world->InvalidateScroll();
        bp->Damage.push_back(FSO::LotView::Model::BlueprintDamage(FSO::LotView::Model::BlueprintDamageType::LIGHTING_CHANGED));
        bp->Damage.push_back(FSO::LotView::Model::BlueprintDamage(FSO::LotView::Model::BlueprintDamageType::FLOOR_CHANGED));
        bp->Damage.push_back(FSO::LotView::Model::BlueprintDamage(FSO::LotView::Model::BlueprintDamageType::PRECISE_ZOOM));
        bp->Damage.push_back(FSO::LotView::Model::BlueprintDamage(FSO::LotView::Model::BlueprintDamageType::WALL_CUT_CHANGED));
    }};
    // Source picture entry scopes DAY0 and High terrain quality independently
    // of the live clock and F5 actor/roof settings. The detached snapshot leaves
    // logical room scores, events and canonical light generations untouched.
    bp->VisualLight=ctx->BuildPictureVisualLighting(0);
    st.TerrainPeriod=0;st.TerrainDetail=2;st.SimpleTerrain=false;
    const int width=int(requested.RequestedWidth/scale+.5f);
    const int height=int(requested.RequestedHeight/scale+.5f);
    if(width<=0 || height<=0)throw std::runtime_error("Invalid lot-picture canvas");
    // When bounds cross, keep the existing upper-edge result without
    // invoking std::clamp on an invalid interval.
    const auto edge=[half](int offset,int lower,int upper) {
        return half && lower>upper ? upper : std::clamp(offset,lower,upper);
    };
    int screenX, screenY;
    bool canReuse = false;
    if (exportLevel) {
        // Center on the midpoint of the buildable centroid's ground tile.
        // Both floor images keep this ground registration.
        screenX = width / 2 - 16 * (centroidX - centroidY);
        screenY = height / 2 - 8 * (centroidX + centroidY + 1);
    } else {
        const auto bounds=PlanLotPictures(heights,arch->Width,width,height,1,0,58);
        canReuse = half && bounds.MinX<=bounds.MaxX && bounds.MinY<=bounds.MaxY;
        screenX=(edge(requested.OffsetX,bounds.MinX,bounds.MaxX)+1)&~3;
        screenY=edge(requested.OffsetY,bounds.MinY,bounds.MaxY);
        const int shift=scale==.25f?2:3;
        metadata={(16*(centroidX-centroidY)+screenX)>>shift,
            (8*(centroidX+centroidY)+screenY)>>shift,bounds.BaseYOff>>shift,0,0};
    }
    st.BuildMode(0);st.PreciseZoom(1);
    st.Zoom(FSO::LotView::WorldZoom::Far);
    st.Rotation(FSO::LotView::WorldRotation::TopLeft);
    const bool wallsDown = exportLevel.value_or(0) != 0;
    const bool drawRoofs = exportLevel ? !wallsDown : oldRoofs;
    st.Level(wallsDown ? *exportLevel : int8_t(2));
    bp->Cutaway.assign(size_t(arch->Width)*arch->Height,wallsDown);
    if (exportLevel) st.DynamicCutaway = false;
    st.RenderingThumbnail=true;
    bp->RoofComp.SetLightingAmbient({{0,0,0}});
    world->DrawAvatars=false;world->AvatarDrawHook={};
    // Flags bit20h is the canonical fine buildable mask. MapEdit is a UI
    // override and source picture entry explicitly clears its override.
    int rx0=arch->Width,ry0=arch->Height,rx1=-1,ry1=-1;
    for(int y=0;y<arch->Height;++y)for(int x=0;x<arch->Width;++x) {
        if(PictureTileIsBuildable(*arch,x,y)){rx0=std::min(rx0,x);ry0=std::min(ry0,y);rx1=std::max(rx1,x);ry1=std::max(ry1,y);}
    }
    if(rx1<0){rx0=ry0=0;rx1=arch->Width-1;ry1=arch->Height-1;}
    st.ThumbnailGroundBounds=st::Rectangle(rx0,ry0,rx1-rx0+1,ry1-ry0+1);
    world->TS1ScrollBounds=false;world->FreeCenter=true;
    bp->Damage.push_back(FSO::LotView::Model::BlueprintDamage(FSO::LotView::Model::BlueprintDamageType::LIGHTING_CHANGED));
    bp->Damage.push_back(FSO::LotView::Model::BlueprintDamage(FSO::LotView::Model::BlueprintDamageType::WALL_CUT_CHANGED));
    PrewarmSprites(&*bp,st,prog,1);
    std::array<LotPictureSurface,2> canvases;
    for (size_t index = 0; index < (exportLevel ? 1u : 2u); ++index) {
        auto& canvas = canvases[index];
        canvas.Width = width;
        canvas.Height = height;
        if (exportLevel) {
            canvas.Key = PackLotPictureRGB({{102,102,102}}, canvas.Format);
            canvas.Keyed = false;
        }
        canvas.Pixels.assign(size_t(width) * height, canvas.Key);
    }
    // Keep renderer layer buffers bounded on portable targets. Stitch raw565
    // words first; cubic support spans tile boundaries only after assembly.
    const int pw=(width+kPictureGrid-1)/kPictureGrid,ph=(height+kPictureGrid-1)/kPictureGrid;
    FSO::LotView::Framebuffer fb(pw,ph);
    auto copy=[&](LotPictureSurface& canvas,int x0,int y0) {
        for(int y=0;y<ph && y0+y<height;++y)for(int x=0;x<pw && x0+x<width;++x) {
            const size_t at=size_t(y)*pw+x;
            if(!std::isfinite(fb.Depth[at]))continue;
            const uint32_t c=fb.Color[at];
            canvas.Pixels[size_t(y0+y)*width+x0+x]=PackLotPictureRGB({{uint8_t(c),uint8_t(c>>8),uint8_t(c>>16)}},canvas.Format);
        }
    };
    for(int y0=0;y0<height;y0+=ph)for(int x0=0;x0<width;x0+=pw) {
        const float cx=pw*.5f-(screenX-x0),cy=ph*.5f-(screenY-y0);
        // At rotation0 TileProjectionOrigin = viewport/2 - projectedCenter.
        st.CenterTile(st::Vector2((cx/16+cy/8)*.5f,(cy/8-cx/16)*.5f));
        // Raster parity/clipping uses the complete offscreen source viewport,
        // while the tile framebuffer only restricts writes.
        st.TerrainSourceViewport=st::Rectangle(-x0,-y0,width,height);
        st.DrawRoofs=drawRoofs;world->Draw(fb);copy(canvases[0],x0,y0);
        if (exportLevel) {
            prog.Add(1);
            continue;
        }
        // The retained source target itself is565, including before any roof
        // blending. Keep its expanded WORD values in the software framebuffer.
        for(size_t i=0;i<fb.Color.size();++i) {
            const auto c=fb.Color[i];
            const auto word=std::isfinite(fb.Depth[i])
                ? PackLotPictureRGB({{uint8_t(c),uint8_t(c>>8),uint8_t(c>>16)}},LotPictureFormat::RGB565)
                : uint16_t(0xf81f);
            const auto rgb=ExpandLotPictureRGB(word,LotPictureFormat::RGB565);
            fb.Color[i]=uint32_t(rgb[0])|(uint32_t(rgb[1])<<8)|(uint32_t(rgb[2])<<16)|0xff000000u;
        }
        // Preserve this actual base/depth canvas, then add the original roof
        // producer. No second cleared screenshot or overlay-only BMP.
        st.DrawRoofs=true;bp->RoofComp.DrawInto(st,fb);copy(canvases[1],x0,y0);
        prog.Add(1);
    }
    if (exportLevel)
        return {{ResizeLotPictureTo(canvases[0],wallsDown ? 330 : 64,wallsDown ? 220 : 48),{}}};
    std::array<LotPictureSurface,2> full{{ResizeLotPicture(canvases[0],scale,scale),
                                         ResizeLotPicture(canvases[1],scale,scale)}};
    // The half-size request is rounded down before projection. An odd
    // height can shift the origin by up to four source rows.
    if (canReuse && scale==.25f && requested.RequestedWidth%2==0 && requested.RequestedHeight>=2) {
        const int halfHeight=8*(requested.RequestedHeight/2);
        const auto bounds=PlanLotPictures(heights,arch->Width,width,halfHeight,1,0,58);
        const int halfX=(edge(requested.OffsetX,bounds.MinX,bounds.MaxX)+1)&~3;
        const int halfY=edge(requested.OffsetY,bounds.MinY,bounds.MaxY);
        const int skipRows=screenY-halfY;
        if (bounds.MinX<=bounds.MaxX && bounds.MinY<=bounds.MaxY &&
            halfX==screenX && skipRows>=0 && skipRows<=height-halfHeight) {
            half->Metadata={(16*(centroidX-centroidY)+screenX)>>3,
                (8*(centroidX+centroidY)+halfY)>>3,bounds.BaseYOff>>3,0,0};
            for (size_t i=0;i<2;++i) {
                if (skipRows) {
                    auto& pixels=canvases[i].Pixels;
                    std::move(pixels.begin()+size_t(width)*skipRows,pixels.end(),pixels.begin());
                }
                canvases[i].Height=halfHeight;
                canvases[i].Pixels.resize(size_t(width)*halfHeight);
                half->Images[i]=ResizeLotPicture(canvases[i],.125f,.125f);
            }
            prog.Add(1+kPictureGrid*kPictureGrid);
        }
    }
    return full;
}

void RenderPictures(LotSession& s,const std::string&,VMTS1LotSaver& saver) {
    auto world=s.World();auto ctx=s.Context();if(!world||!ctx||!s.Blueprint||!ctx->Architecture())return;
    auto arch=ctx->Architecture();auto& state=world->State;
    const auto heights=s.Blueprint->Terrain->CopyOriginalHeightQuads(64,s.Blueprint);
    const int zoom=int(state.Zoom());
    const auto plan=PlanLotPictures(heights,arch->Width,int(state.WorldSpace.WorldPxWidth),
        int(state.WorldSpace.WorldPxHeight),zoom,int(state.Rotation()),58<<(zoom-1));
    const auto [cx, cy] = LotPictureCentroid(*arch);
    FSO::Files::LoadProgress::Step("save: house pictures");
    PictureProgress progress;progress.Total=2*(1+kPictureGrid*kPictureGrid);progress.Add(0);
    HalfPictures halfPictures;
    HalfPictures* reuse = nullptr;
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    if (PortableReuseLotPictures) reuse = &halfPictures;
#endif
    for(int half=0;half<2;++half) {
        auto requested=plan;if(half){requested.RequestedWidth/=2;requested.RequestedHeight/=2;}
        LotPictureMetadata metadata;
        std::array<LotPictureSurface,2> pair;
        if (half && reuse && halfPictures.Images[0].Valid() && halfPictures.Images[1].Valid()) {
            pair=std::move(halfPictures.Images);
            metadata=halfPictures.Metadata;
        } else {
            pair=RenderPicturePair(s,requested,heights,half?.125f:.25f,cx,cy,metadata,progress,
                std::nullopt,reuse);
        }
        const auto baseTrim=TrimLotPicture(pair[0]),roofTrim=TrimLotPicture(pair[1]);
        metadata=PlaceLotPictures(metadata,baseTrim,roofTrim);
        for(int roof=0;roof<2;++roof) {
            const auto cropped=CropLotPicture(pair[size_t(roof)],roof?roofTrim:baseTrim);
            saver.SetPicture((half?1024:512)+roof,cropped.Width,cropped.Height,LotPictureRGB(cropped));
        }
        saver.SetPictureMetadata(half?1024:512,metadata.Words());
    }
}

using LotTransaction = FSO::Files::LotRezoneTransaction;

static bool CommitLotFiles(const std::string& root, int house,
        const std::vector<LotTransaction::Change>& changes, std::string& error) {
    try {
        return LotTransaction::Commit(root, house, changes, error);
    } catch (const std::exception& failure) {
        // An I/O hook can throw after publication starts. Honor a durable commit marker.
        bool committed = false;
        std::string recovery;
        try { LotTransaction::Recover(root, recovery, &committed); }
        catch (const std::exception& e) { recovery = e.what(); }
        if (committed) return true;
        error = failure.what();
        if (!recovery.empty()) error += "; recovery: " + recovery;
        return false;
    }
}

bool PersistTutorialCompletion(const LotSession& session, std::string& error) try {
    using FSO::Files::Formats::IFF::IffRawFile;
    using FSO::SimAntics::Engine::Utils::VMTS1InteractionCheckpoint;
    auto content = FSO::Content::Content::Get();
    auto* hood = content ? content->Neighborhood.get() : nullptr;
    if (!hood || !hood->HasPrivateNeighbourhood()) {
        error = "no private neighborhood";
        return false;
    }
    const int houseNumber = session.HouseNumber;
    std::vector<LotTransaction::Change> changes(2);
    auto& houseChange = changes[0];
    auto& neighborhoodChange = changes[1];
    if (!LotTransaction::Recover(hood->UserPath, error) ||
        !LotTransaction::Capture(hood->UserPath, houseNumber, 2, {}, houseChange, error) ||
        !LotTransaction::Capture(hood->UserPath, houseNumber, 1, {}, neighborhoodChange, error)) return false;
    if (!houseChange.Existed || !neighborhoodChange.Existed) {
        error = "the tutorial house or neighborhood save is missing";
        return false;
    }
    IffRawFile house, neighborhood;
    if (!house.Parse(houseChange.Before, &error) || !neighborhood.Parse(neighborhoodChange.Before, &error)) return false;
    auto* info = neighborhood.Find("NGBH", 1);
    constexpr size_t tutorialFinished = 12 + 2;
    constexpr size_t activeLot = 12 + 2 * 2;
    if (!info || std::count_if(neighborhood.Chunks.begin(), neighborhood.Chunks.end(),
        [](const auto& chunk) { return chunk.Type == "NGBH"; }) != 1 ||
        info->Data.size() < 12 + 16 * 2 || std::string(info->Data.begin() + 8, info->Data.begin() + 12) != "HBGN") {
        error = "missing or invalid neighborhood active lot field";
        return false;
    }
    // DVD tutorial completion clears the house flag and retires the active tutorial lot.
    // Neither file is rebuilt from the household's live actions or objects.
    const bool houseChanged = VMTS1InteractionCheckpoint::ClearSavedTutorial(house);
    const bool neighborhoodChanged = info->Data[tutorialFinished] != 1 || info->Data[tutorialFinished + 1] != 0 ||
        info->Data[activeLot] != 0 || info->Data[activeLot + 1] != 0;
    if (houseChanged || neighborhoodChanged) {
        for (const auto& change : changes) {
            if (FSO::Files::SafeFile::HasLeftover(hood->UserPath + "/" + LotTransaction::Relative(change.Slot, houseNumber))) {
                error = "the tutorial save has unresolved recovery files";
                return false;
            }
        }
        info->Data[tutorialFinished] = 1;
        info->Data[tutorialFinished + 1] = 0;
        info->Data[activeLot] = info->Data[activeLot + 1] = 0;
        houseChange.After = houseChanged ? house.Write() : houseChange.Before;
        neighborhoodChange.After = neighborhoodChanged ? neighborhood.Write() : neighborhoodChange.Before;
        if (!CommitLotFiles(hood->UserPath, houseNumber, changes, error)) return false;
    }
    if (hood->Neighborhood) {
        hood->Neighborhood->NeighborhoodData[1] = 1;
        hood->Neighborhood->NeighborhoodData[2] = 0;
    }
    return true;
} catch (const std::exception& e) {
    error = e.what();
    return false;
}

using SavedLotChunks = std::vector<FSO::Content::TS1::RawIffChunk>;

static std::string EscapeHtml(std::string_view text) {
    std::string escaped;
    for (const char c : text) {
        switch (c) {
        case '&': escaped += "&amp;"; break;
        case '<': escaped += "&lt;"; break;
        case '>': escaped += "&gt;"; break;
        case '"': escaped += "&quot;"; break;
        case '\'': escaped += "&#39;"; break;
        default: escaped += c;
        }
    }
    return escaped;
}

// Embed the generated images so the whole report can be replaced atomically
// and opened offline without a browser requesting assets from the game install.
static void AppendHtmlPicture(std::string& html, const std::vector<uint8_t>& bmp, const char* alt) {
    if (bmp.size() < 54 || bmp[0] != 'B' || bmp[1] != 'M') return;
    constexpr char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    html += "<img alt=\"";
    html += alt;
    html += "\" src=\"data:image/bmp;base64,";
    for (size_t i = 0; i < bmp.size(); i += 3) {
        const size_t count = bmp.size() - i;
        const unsigned word = (unsigned(bmp[i]) << 16) |
            (count > 1 ? unsigned(bmp[i + 1]) << 8 : 0) | (count > 2 ? bmp[i + 2] : 0);
        html += digits[word >> 18];
        html += digits[(word >> 12) & 63];
        html += count > 1 ? digits[(word >> 6) & 63] : '=';
        html += count > 2 ? digits[word & 63] : '=';
    }
    html += "\">\n";
}

static void AppendHtmlCanvas(std::string& html, const Canvas& source, const char* alt) {
    Canvas opaque(source.Width, source.Height);
    opaque.Clear(RGBA(235, 238, 242));
    opaque.Blit(source.Px.data(), source.Width, source.Height, 0, 0);
    AppendHtmlPicture(html, cas::CASFamilyWriter::MakeBMP24(opaque), alt);
}

static bool ExportFamilyHtml(NhoodModel& model, int house, const SavedLotChunks& chunks,
                             std::string& error) {
    const auto* family = model.FamilyInHouse(house);
    if (!family) { error = "The saved household is unavailable"; return false; }
    using FSO::Files::Formats::IFF::Chunks::STR;
    using FSO::Files::Formats::IFF::Chunks::STRLangCode;
    const bool pt = STR::DefaultLangCode == STRLangCode::Portuguese;
    const auto name = EscapeHtml(original::PersonalLabelUTF8(family->Name, family->SourceLanguage,
        family->TextUTF8, family->TextAmbiguous));
    const char* home = pt ? "Casa" : "Home";
    const char* residents = pt ? "Moradores" : "Residents";
    std::string html = pt ? "<!doctype html>\n<html lang=\"pt-BR\">\n" : "<!doctype html>\n<html lang=\"en\">\n";
    html += "<meta charset=\"utf-8\">\n<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n";
    html += "<title>" + name + "</title>\n"
        "<style>body{font:1rem/1.5 system-ui,sans-serif;max-width:52rem;margin:2rem auto;padding:0 1rem}"
        "img{max-width:100%;height:auto}figure{display:inline-block;margin:0 1rem 1rem 0}"
        "article{margin-block:1rem}nav a{margin-right:1rem}p.bio{white-space:pre-wrap}</style>\n";
    html += "<h1>" + name + "</h1>\n<nav><a href=\"#home\">" + home +
        "</a><a href=\"#residents\">" + residents + "</a></nav>\n";
    html += std::string("<section id=\"home\"><h2>") + home + "</h2>\n";
    if (const auto* lot = model.Lot(house); lot && !lot->Address.empty()) {
        html += "<p>" + EscapeHtml(original::LegacyToUTF8(lot->Address, uint8_t(STR::DefaultLangCode))) + "</p>\n";
    }
    for (const int id : {513, 512}) {
        const auto picture = std::find_if(chunks.begin(), chunks.end(), [id](const auto& chunk) {
            return chunk.Type == "BMP_" && chunk.ID == id;
        });
        Canvas canvas;
        if (picture == chunks.end() || !DecodeImage(picture->Data, canvas)) continue;
        const char* label = id == 513 ? "Exterior" : (pt ? "Vista sem telhado" : "Roof cutaway");
        html += "<figure>";
        AppendHtmlCanvas(html, canvas, label);
        html += std::string("<figcaption>") + label + "</figcaption></figure>\n";
    }
    html += std::string("</section>\n<section id=\"residents\"><h2>") + residents + "</h2>\n";
    for (const auto& sim : family->Members) {
        const auto simName = EscapeHtml(original::PersonalLabelUTF8(sim.Name, sim.SourceLanguage,
            sim.TextUTF8, sim.TextAmbiguous));
        html += "<article><h3>" + simName + "</h3>\n";
        const auto& face = model.FamilyFace(sim);
        if (!face.Px.empty()) AppendHtmlCanvas(html, face, pt ? "Retrato" : "Portrait");
        if (!sim.Bio.empty()) {
            html += "<p class=\"bio\">" + EscapeHtml(original::PersonalLabelUTF8(sim.Bio, sim.SourceLanguage,
                sim.TextUTF8, sim.TextAmbiguous)) + "</p>\n";
        }
        html += "</article>\n";
    }
    html += "</section>\n";

    // Numeric identifiers keep exported names valid on all hosts and distinguish
    // families with duplicate names. UserDir already identifies the neighborhood.
    const auto dir = model.UserDir + "/Web Pages/Family_" + std::to_string(family->ChunkID) +
        "_House_" + std::to_string(house);
    UserDataSetup::MakeDirs(dir);
    return FSO::Files::SafeFile::WriteText(dir + "/familyhome.html", html, &error);
}

static bool ReadSavedTerrain(const SavedLotChunks& chunks, std::vector<uint8_t>& heights) {
    const FSO::Content::TS1::RawIffChunk* found = nullptr;
    for (const auto& chunk : chunks) if (chunk.Type == "Arry" && chunk.ID == 0) {
        if (found) return false;
        found = &chunk;
    }
    if (!found) return false;
    FSO::Files::Formats::IFF::Chunks::ARRY alt;
    st::Reader reader(found->Data, st::Endian::Little);
    alt.Read(nullptr, reader);
    if (alt.Width != 64 || alt.Height != 64 ||
        alt.Type != FSO::Files::Formats::IFF::Chunks::ARRYType::RLEAlt) return false;
    heights = alt.TransposeData();
    return heights.size() == 64u * 64u * 4u;
}

static void RebaseSavedLot(LotSession& session, std::string dest, const std::vector<uint8_t>& heights) {
    session.LoadedHousePath = std::move(dest);
    session.ArchitectureSpent = 0;
    session.ObjectsSpent = 0;
    auto* arch = session.Context()->Architecture();
    if (arch && arch->Terrain) arch->Terrain->SetTS1HeightSource(heights);
    if (session.Blueprint && session.Blueprint->Terrain) {
        if (!heights.empty()) session.Blueprint->Terrain->SetOriginalHeightSource(heights);
        else session.Blueprint->Terrain->SetOriginalSource({}, {}, 0);
    }
}

static bool ReadSavedHomeValue(const SavedLotChunks& chunks, int32_t& value, std::string& error) {
    const FSO::Content::TS1::RawIffChunk* info = nullptr;
    for (const auto& chunk : chunks) if (chunk.Type == "SIMI" && chunk.ID == 1) {
        if (info) { error = "Saved home has ambiguous SIMI"; return false; }
        info = &chunk;
    }
    if (!info) { error = "Saved home has no SIMI property value"; return false; }
    FSO::Files::Formats::IFF::Chunks::SIMI simi;
    st::Reader reader(info->Data);
    simi.ReadMetadata(reader);
    const auto price = int64_t(simi.LotValue) + simi.ObjectsValue + (int64_t(simi.ArchitectureValue) * 7) / 10;
    if (price < 0 || price > std::numeric_limits<int32_t>::max()) {
        error = "Saved home has an invalid property value";
        return false;
    }
    value = int32_t(price);
    return true;
}

static void PrepareLotSaver(LotSession& session, const std::string& source, bool departing,
                            VMTS1LotSaver& saver, bool renderPictures = true) {
    saver.Departing = departing;
    saver.RecomputeDestinationFeatures = session.IsPublicEditor();
    if (auto* world = session.World()) saver.CameraQuadrant = int(world->State.Rotation());
    if (const auto scroll = session.EditorCameraScroll())
        saver.EditorCamera = VMTS1LotSaver::EditorCameraView{session.DisplayZoom(), scroll->X, scroll->Y};
    if (renderPictures) RenderPictures(session, source, saver);
    saver.ArchitectureDelta = session.ArchitectureSpent;
    saver.ObjectsDelta = session.ObjectsSpent;
    FSO::Files::LoadProgress::Step("save: house file");
}

static bool SaveFamilyHome(LotSession& session, NhoodModel& model,
                              FSO::Content::TS1::TS1NeighborhoodProvider& hood,
                              const std::string& source, std::string dest, LotSaveIntent intent,
                              std::string& error, std::string& log, bool exportHtml) try {
    using Transaction = FSO::Files::LotRezoneTransaction;
    const int house = session.HouseNumber;
    auto& visits = hood.GameState.SavedVisits;
    auto* family = hood.GameState.ActiveFamily;
    if (!hood.HasPrivateNeighbourhood() || model.UserDir != hood.UserPath ||
        !family || family->HouseNumber != house || hood.GetFamilyForHouse(int16_t(house)) != family ||
        dest != hood.UserPath + "/" + Transaction::Relative(2, house)) {
        error = "The household save no longer matches this lot";
        return false;
    }

    // Pin both files before the first progress callback or thumbnail render.
    std::vector<Transaction::Change> changes(2);
    if (!Transaction::Recover(hood.UserPath, error) ||
        !Transaction::Capture(hood.UserPath, house, 1, {}, changes[0], error) ||
        !Transaction::Capture(hood.UserPath, house, 2, {}, changes[1], error))
        return false;
    FSO::Files::LoadProgress::Step("save: house " + std::to_string(house));
    VMTS1LotSaver saver(session.VM());
    saver.ReappraiseProperty = hood.GetZoning(int16_t(house)) == 0;
    PrepareLotSaver(session, source, intent == LotSaveIntent::Departure, saver);
    const bool built = saver.BuildHouse(source, changes[1].After);
    for (const auto& entry : saver.Log) log += "[save] " + entry + "\n";
    if (!built) { error = saver.Error; return false; }
    SavedLotChunks chunks;
    if (!FSO::Content::TS1::RawIff::Parse(changes[1].After, chunks)) {
        error = "Cannot read the prepared home file";
        return false;
    }
    std::vector<uint8_t> heights;
    if (!ReadSavedTerrain(chunks, heights)) {
        error = "Cannot read the prepared home terrain";
        return false;
    }
    int32_t homeValue;
    if (!ReadSavedHomeValue(chunks, homeValue, error)) return false;
    if (!saver.UpdateNeighbourhood()) { error = saver.Error; return false; }

    struct RestoreUncommitted {
        int32_t& Value;
        int32_t Previous;
        decltype(hood.GameState.SavedVisits)& Visits;
        decltype(hood.GameState.SavedVisits)::node_type Visit;
        bool Committed = false;
        ~RestoreUncommitted() {
            if (Committed) return;
            Value = Previous;
            if (Visit) Visits.insert(std::move(Visit));
        }
    } restore{family->NetWorth, family->NetWorth, visits, visits.extract(int16_t(family->ChunkID))};
    family->NetWorth = homeValue;
    FSO::Files::LoadProgress::Step("save: neighbourhood");
    if (!model.PrepareSave(changes[0].After, error)) return false;
    if (intent == LotSaveIntent::Player) {
        using FamilyImport = FSO::Content::TS1::TS1FamilyImport;
        FamilyImport::PreparedExport exported;
        Transaction::Change change{};
        if (!FamilyImport::PrepareHomeExport(hood.UserPath, int16_t(family->ChunkID),
                chunks, changes[0].After, exported, error) ||
            !Transaction::CaptureHomeExport(hood.UserPath, house, exported.Filename, change, error)) {
            return false;
        }
        if (change.Existed != exported.Before.has_value() ||
            (exported.Before && change.Before != *exported.Before)) {
            error = "The family export changed during this save";
            return false;
        }
        const auto exportDir = hood.UserPath + "/Export";
        UserDataSetup::MakeDirs(exportDir);
        if (!UserDataSetup::DirExists(exportDir)) {
            error = "Cannot create the household export directory";
            return false;
        }
        change.After = std::move(exported.Bytes);
        changes.push_back(std::move(change));
        if (exported.RetiredBefore) {
            Transaction::Change retirement{};
            if (!Transaction::CaptureHomeExportRetirement(hood.UserPath, house, exported.RetiredFilename,
                    retirement, error)) return false;
            if (retirement.Before != *exported.RetiredBefore) {
                error = "The old family export changed during this save";
                return false;
            }
            changes.push_back(std::move(retirement));
        }
    }
    const auto resultLog = "[save] home property cache " + std::to_string(house) + " = " + std::to_string(homeValue) + "\n";
    constexpr auto terrainWarning = "[save] saved home terrain will refresh on reload\n";
    constexpr auto previewWarning = "[save] saved family preview will refresh on reload\n";
    log.reserve(log.size() + resultLog.size() + std::char_traits<char>::length(terrainWarning) +
                std::char_traits<char>::length(previewWarning));
    if (!CommitLotFiles(hood.UserPath, house, changes, error)) return false;
    restore.Committed = true;

    // Rebase path/edit counters first. Cache and preview refreshes after the
    // journal commits cannot turn the durable save into a failure.
    bool rebased = true, refreshed = true;
    try { RebaseSavedLot(session, std::move(dest), heights); }
    catch (const std::exception&) { rebased = false; }
    try { model.CompleteHomeSave(house); }
    catch (const std::exception&) { refreshed = false; }
    try {
        log += resultLog;
        if (!rebased) log += terrainWarning;
        if (!refreshed) log += previewWarning;
    } catch (const std::exception&) {}
    if (exportHtml && intent == LotSaveIntent::Player) {
        try {
            std::string exportError;
            if (refreshed && ExportFamilyHtml(model, house, chunks, exportError))
                log += "[save] exported family HTML\n";
            else
                log += "[save] family HTML export failed: " +
                    (refreshed ? exportError : "household preview refresh failed") + "\n";
        } catch (const std::exception&) {
            // The optional report runs after the durable save.
            try { log += "[save] family HTML export failed\n"; }
            catch (const std::exception&) {}
        }
    }
    return true;
} catch (const std::exception& e) {
    error = e.what();
    return false;
}

struct LotExportFormat {
    const char* Extension;
    const char* Section;
};

static LotExportFormat EditorLotExportFormat(const FSO::Content::TS1::TS1NeighborhoodProvider& hood,
                                            int house) {
    const auto zoning = hood.ZoningDictionary.find(int16_t(house));
    const bool residential = zoning != hood.ZoningDictionary.end() && zoning->second == 0;
    const bool community = zoning != hood.ZoningDictionary.end() && zoning->second == 1;
    if (FSO::SimAntics::Engine::Utils::VMTS1Travel::IsMagicTownVisitLot(house)) {
        if (residential) return {".rdt", "MagicResidentialLot"};
        return {".mtl", "MagicCommunityLot"};
    }

    // Explicit zoning determines the archive extension. The SRF section
    // describes the destination, even for a lot with explicit zoning there.
    const char* zoneExtension = residential ? ".rdt" : community ? ".cmt" : nullptr;
    LotExportFormat regional{};
    switch (FrontEnd::AreaOfHouse(house)) {
    case Area::Downtown: regional = {".dtl", "DowntownLot"}; break;
    case Area::Vacation: regional = {".vil", "IslandLot"}; break;
    case Area::StudioTown: regional = {".stl", "StudiotownLot"}; break;
    default: return {zoneExtension, residential ? "ResidentialLot" : "CommunityLot"};
    }
    if (zoneExtension) regional.Extension = zoneExtension;
    return regional;
}

static int ExportedStoryCount(SavedLotChunks& chunks) {
    using namespace FSO::Content::TS1;
    using FSO::Files::Formats::IFF::Chunks::ARRY;
    const bool expanded = RawIff::Find(chunks, "Arry", 11) != nullptr;
    // A wall segment, floor tile or spatial object head makes the upper
    // story present. Wall styles without a segment do not count.
    const std::array<std::pair<int, int>, 3> arrays = {{
        {103, 2}, {expanded ? 111 : 101, expanded ? 2 : 1},
        {expanded ? 112 : 102, expanded ? 14 : 8}
    }};
    for (const auto& [id, stride] : arrays) {
        const auto* chunk = RawIff::Find(chunks, "Arry", uint16_t(id));
        if (!chunk) continue;
        ARRY array;
        st::Reader reader(chunk->Data);
        array.Read(nullptr, reader);
        const int significantBytes = id == 102 || id == 112 ? 1 : stride;
        for (size_t cell = 0; cell + stride <= array.Data.size(); cell += stride) {
            const auto start = array.Data.begin() + cell;
            if (std::any_of(start, start + significantBytes, [](uint8_t byte) { return byte != 0; })) return 2;
        }
    }
    return 1;
}

static std::string LotExportProfile(const LotExportFormat& format, const std::string& number,
                                    std::string name, std::string description, int floors, SavedLotChunks& chunks) {
    const auto* info = FSO::Content::TS1::RawIff::Find(chunks, "SIMI", 1);
    if (!info) throw std::runtime_error("lot export has no SIMI metadata");
    FSO::Files::Formats::IFF::Chunks::SIMI simi;
    st::Reader reader(info->Data);
    simi.ReadMetadata(reader);
    const auto features = uint16_t(simi.GlobalData.at(37));
    const auto profileValue = [](std::string& value) {
        std::replace(value.begin(), value.end(), '\r', ' ');
        std::replace(value.begin(), value.end(), '\n', ' ');
        const auto last = value.find_last_not_of(" \t");
        value.erase(last == std::string::npos ? 0 : last + 1);
    };
    profileValue(name);
    profileValue(description);

    std::string profile = "[" + std::string(format.Section) + "]\r\n";
    if (!description.empty()) profile += "Description=" + description + "\r\n";
    profile += "Floors=" + std::to_string(floors) + "\r\n";
    if (!name.empty()) profile += "Name=" + name + "\r\n";
    profile += "Number=" + number + "\r\n[Filters]\r\n";
    constexpr std::array<const char*, 13> names = {
        "Lodging", "Food", "Gardening", "Shopping", "PetStore", "SmallAnimal",
        "Park", "Spa", "Movie", "Model", "Music", "MagiCo", "Rides"
    };
    for (size_t index = 0; index < names.size(); ++index) {
        profile += names[index];
        profile += features & (1u << index) ? "=True\r\n" : "=False\r\n";
    }
    return profile;
}

static void WriteLotExportPreviews(LotSession& session, const std::vector<uint8_t>& heights, int floors,
                                   const std::string& base, std::string& log) {
    const auto [cx, cy] = LotPictureCentroid(*session.Context()->Architecture());
    FSO::Files::LoadProgress::Step("save: lot export previews");
    PictureProgress progress;
    progress.Total = (floors + 1) * (1 + kPictureGrid * kPictureGrid);
    progress.Add(0);
    for (int level = 0; level <= floors; ++level) {
        const bool thumb = level == 0;
        LotPicturePlan preview;
        preview.RequestedWidth = thumb ? 63 : 330;
        preview.RequestedHeight = thumb ? 47 : 220;
        LotPictureMetadata unused;
        const auto pair = RenderPicturePair(session, preview, heights, thumb ? .08f : .4f,
                                            cx, cy, unused, progress, int8_t(level));
        const auto& picture = pair[0];
        if (!picture.Valid()) throw std::runtime_error("Invalid lot export preview");

        std::vector<uint8_t> rgb;
        rgb.reserve(picture.Pixels.size() * 3);
        for (const auto word : picture.Pixels) {
            const auto color = ExpandLotPictureRGB(word, picture.Format);
            rgb.insert(rgb.end(), color.begin(), color.end());
        }
        std::vector<uint8_t> jpeg;
        const auto append = [](void* output, void* data, int size) {
            auto& bytes = *static_cast<std::vector<uint8_t>*>(output);
            const auto* input = static_cast<const uint8_t*>(data);
            bytes.insert(bytes.end(), input, input + size);
        };
        const auto path = base + (thumb ? "-thumb.jpg" : "-floor" + std::to_string(level) + ".jpg");
        std::string error;
        if (!stbi_write_jpg_to_func(append, &jpeg, picture.Width, picture.Height, 3, rgb.data(), 90))
            error = "JPEG encoder rejected the image";
        else if (FSO::Files::SafeFile::Write(path, jpeg, &error))
            continue;
        log += "[save] lot preview export failed: " + error + "\n";
    }
}

static void ExportEditorLot(LotSession& session, const NhoodModel& model, int house, const LotExportFormat& format,
                            SavedLotChunks& chunks, const std::vector<uint8_t>& heights, std::string& log) {
    using namespace FSO::Content::TS1;
    const auto [name, description] = model.LotDetails(house);
    const auto number = std::to_string(house);
    const auto legacyName = original::UTF8ToLegacy(name);
    const auto legacyDescription = original::UTF8ToLegacy(description);
    RawIffChunk metadata{"STR#", 2000, 0x10, {}, RawIff::MakeSTRFormat3(
        {legacyName, legacyDescription, number}, original::TextLanguage())};
    if (auto* existing = RawIff::Find(chunks, "STR#", 2000)) *existing = std::move(metadata);
    else chunks.push_back(std::move(metadata));

    const auto dir = model.UserDir + "/Export";
    UserDataSetup::MakeDirs(dir);
    const auto base = "L" + number;
    const auto filename = base + format.Extension;
    std::string error;
    if (!FSO::Files::SafeFile::Write(dir + "/" + filename, RawIff::Build(chunks), &error)) {
        log += "[save] lot " + filename + " export failed: " + error + "\n";
        return;
    }
    log += "[save] exported lot " + filename + "\n";

    const int floors = ExportedStoryCount(chunks);
    const auto profile = LotExportProfile(format, number, legacyName, legacyDescription, floors, chunks);
    if (!FSO::Files::SafeFile::WriteText(dir + "/" + base + ".srf", profile, &error))
        log += "[save] lot " + base + ".srf export failed: " + error + "\n";
    WriteLotExportPreviews(session, heights, floors, dir + "/" + base, log);
}

bool SaveEditorLot(LotSession& session, NhoodModel& model, std::vector<uint8_t> details,
                              std::string& error, std::string& log) {
    using Transaction = FSO::Files::LotRezoneTransaction;
    auto content = FSO::Content::Content::Get();
    auto* hood = content ? content->Neighborhood.get() : nullptr;
    const int house = session.HouseNumber;
    if (!session.IsLotEditor() || !session.VM() || !session.VM()->CanCaptureTS1RemovalState() || !hood ||
        !hood->HasPrivateNeighbourhood() || model.UserDir != hood->UserPath || model.HasPendingHomePurchase(house)) {
        error = "The lot editor does not match the active neighborhood";
        return false;
    }
    const bool residential = hood->GetZoning(int16_t(house)) == 0;
    const auto* resident = hood->GetFamilyForHouse(int16_t(house));
    if (residential && resident && !resident->FamilyGUIDs.empty()) {
        error = "The house is no longer vacant";
        return false;
    }
    std::vector<Transaction::Change> changes(details.empty() ? 2 : 3);
    if (!Transaction::Recover(model.UserDir, error) ||
        !Transaction::Capture(model.UserDir, house, 1, {}, changes[0], error) ||
        !Transaction::Capture(model.UserDir, house, 2, {}, changes[1], error)) return false;
    if (!details.empty() && !Transaction::Capture(model.UserDir, house, 4, details, changes[2], error)) return false;

    const std::string source = session.LoadedHousePath.empty() ? hood->GetHousePath(house) : session.LoadedHousePath;
    const std::string destination = model.UserDir + "/" + Transaction::Relative(2, house);
    VMTS1LotSaver saver(session.VM());
    saver.ReappraiseProperty = true;
    saver.WriteCurrentEdition = true;
    FSO::Files::LoadProgress::Step("save: house " + std::to_string(house));
    PrepareLotSaver(session, source, false, saver);
    if (!saver.BuildHouse(source, changes[1].After) || !saver.UpdateNeighbourhood()) {
        error = saver.Error;
        return false;
    }
    SavedLotChunks chunks;
    std::vector<uint8_t> heights;
    if (!FSO::Content::TS1::RawIff::Parse(changes[1].After, chunks) || !ReadSavedTerrain(chunks, heights)) {
        error = "Cannot read the prepared lot terrain";
        return false;
    }
    FSO::Files::LoadProgress::Step("save: neighbourhood");
    if (!model.PrepareSave(changes[0].After, error)) return false;

    if (!CommitLotFiles(model.UserDir, house, changes, error)) return false;

    // Post-commit refreshes must never turn a durable save into an error.
    try { RebaseSavedLot(session, destination, heights); }
    catch (const std::exception&) {}
    try { model.CompleteEditorSave(house, !details.empty()); }
    catch (const std::exception&) {}
    try {
        const auto format = EditorLotExportFormat(*hood, house);
        if (format.Extension) ExportEditorLot(session, model, house, format, chunks, heights, log);
    } catch (const std::exception& e) {
        log += "[save] lot archive export failed: " + std::string(e.what()) + "\n";
    }
    try { for (const auto& entry : saver.Log) log += "[save] " + entry + "\n"; }
    catch (const std::exception&) {}
    return true;
}

static bool SaveVisitingLot(LotSession& session, NhoodModel& model,
                            FSO::Content::TS1::TS1NeighborhoodProvider& hood,
                            const FSO::Files::Formats::IFF::Chunks::FAMI& family,
                            const std::string& source, LotSaveIntent intent,
                            std::string& error, std::string& log) {
    const int house = session.HouseNumber;
    const auto familyId = int16_t(family.ChunkID);
    if (!hood.HasPrivateNeighbourhood() || model.UserDir != hood.UserPath || familyId < 0) {
        error = "The visit save no longer matches this neighbourhood";
        return false;
    }
    // The snapshot is immutable. Publish it and the neighbourhood reference
    // together so an interrupted save can recover the previous generation.
    std::vector<LotTransaction::Change> changes(2);
    if (!LotTransaction::Recover(hood.UserPath, error) ||
        !LotTransaction::Capture(hood.UserPath, house, 1, {}, changes[1], error))
        return false;

    auto& gs = hood.GameState;
    FSO::Content::TS1::TS1SavedVisit visit;
    visit.Home = gs.ReturnHouse;
    visit.House = gs.VisitingHouse;
    visit.Transit = gs.LotTransitInfo;
    visit.Caller = gs.DowntownSimGUID;
    visit.Day = gs.TravelDay;
    visit.Month = gs.TravelMonth;
    visit.Year = gs.TravelYear;
    visit.Party = family.RuntimeSubset;
    if (visit.Party.empty() || visit.Party.size() > 8 ||
        std::find(visit.Party.begin(), visit.Party.end(), visit.Caller) == visit.Party.end()) {
        error = "Cannot save a visit with an invalid travelling party";
        return false;
    }
    std::set<uint32_t> distinct;
    for (const auto guid : visit.Party) {
        const auto live = std::count_if(session.VM()->Entities.begin(), session.VM()->Entities.end(),
            [guid](const auto* entity) {
                const auto* avatar = dynamic_cast<const FSO::SimAntics::VMAvatar*>(entity);
                return avatar && !avatar->Dead && avatar->Object->OBJ->GUID == guid;
            });
        if (!distinct.insert(guid).second || live != 1 ||
            std::find(family.FamilyGUIDs.begin(), family.FamilyGUIDs.end(), guid) == family.FamilyGUIDs.end()) {
            error = "Cannot save a visit until every travelling family member is present exactly once";
            return false;
        }
    }
    auto& visits = gs.SavedVisits;
    const auto old = visits.find(familyId);
    visit.Generation = old == visits.end() ? 1 : old->second.Generation + 1;
    std::string dest;
    for (; visit.Generation; ++visit.Generation) {
        dest = visit.SnapshotPath(hood.UserPath, familyId);
        if (!FSO::Files::SafeFile::Exists(dest) && !FSO::Files::SafeFile::HasLeftover(dest)) break;
    }
    if (!visit.Generation) {
        error = "Visit snapshot generation exhausted";
        return false;
    }
    if (!LotTransaction::CaptureNewVisit(hood.UserPath, familyId, visit.Generation, changes[0], error))
        return false;
    UserDataSetup::MakeDirs(dest.substr(0, dest.find_last_of('/')));

    FSO::Files::LoadProgress::Step("save: house " + std::to_string(house));
    VMTS1LotSaver saver(session.VM());
    // The map reads the public lot. A private visit inherits its picture.
    PrepareLotSaver(session, source, intent == LotSaveIntent::Departure, saver, false);
    struct VacationRandomSave {
        FSO::SimAntics::VMContext* Context;
        uint64_t SharedBefore = 0;
        uint64_t SimulationBefore = 0;

        explicit VacationRandomSave(FSO::SimAntics::VMContext* context) : Context(context) {
            if (!Context) return;
            SharedBefore = Context->RandomSeed;
            SimulationBefore = Context->TS1SimulationRandomSeed;
            Context->ReseedTS1RandomFromClock();
        }

        ~VacationRandomSave() {
            if (!Context) return;
            Context->RandomSeed = SharedBefore;
            Context->TS1SimulationRandomSeed = SimulationBefore;
        }
    } vacationRandom(session.VM()->TS1 && intent == LotSaveIntent::Player &&
        FSO::SimAntics::Engine::Utils::VMTS1Travel::IsVacationLot(house) ? session.Context() : nullptr);

    const bool built = saver.BuildHouse(source, changes[0].After);
    if (!built || !saver.UpdateNeighbourhood()) { error = saver.Error; return false; }
    for (const auto& entry : saver.Log) log += "[save] " + entry + "\n";
    std::vector<uint8_t> heights;
    {
        SavedLotChunks chunks;
        if (!FSO::Content::TS1::RawIff::Parse(changes[0].After, chunks) || !ReadSavedTerrain(chunks, heights)) {
            error = "Cannot read the prepared visit terrain";
            return false;
        }
    }
    struct VisitPublication {
        decltype(gs.SavedVisits)& Visits;
        decltype(gs.SavedVisits)::node_type Previous;
        int16_t Id;
        bool Committed = false;
        ~VisitPublication() {
            if (Committed) return;
            Visits.erase(Id);
            if (Previous) Visits.insert(std::move(Previous));
        }
    } publication{visits, visits.extract(familyId), familyId};
    visits.emplace(familyId, std::move(visit));
    FSO::Files::LoadProgress::Step("save: neighbourhood");
    if (!model.PrepareVisitSave(changes[1].After, error) ||
        !CommitLotFiles(hood.UserPath, 0, changes, error))
        return false;

    publication.Committed = true;
    vacationRandom.Context = nullptr;
    try { RebaseSavedLot(session, std::move(dest), heights); }
    catch (const std::exception&) { /* The committed visit can still be reopened. */ }
    try {
        model.CompletePreparedSave();
        FSO::Files::LoadProgress::Progress("save: neighbourhood", 7, 7);
    }
    catch (const std::exception&) { /* Presentation can refresh after reload. */ }
    return true;
}

bool SaveLot(LotSession& session, std::string& error, std::string& log, LotSaveIntent intent,
             NhoodModel* model, bool exportHtml) {
    if (session.VM() && !session.VM()->CanCaptureTS1RemovalState()) {
        error = "Cannot save until the current object-removal dispatch has finished";
        return false;
    }
    if (session.VM() && session.VM()->PortableOwnerSweepPending()) {
        // A portable owner pass may span several rendered frames. Complete
        // that ordinary sweep at the existing save boundary, so the classic
        // save never needs a process-local scan cursor.
        try {
            if (!session.VM()->FinishPortableOwnerSweep()) {
                error = "Cannot save until the current portable owner sweep has finished";
                return false;
            }
        } catch (const std::exception& e) {
            error = e.what();
            return false;
        }
    }
    auto content = FSO::Content::Content::Get();
    auto hood = content ? content->Neighborhood.get() : nullptr;
    if (!session.VM() || hood == nullptr) { error = "no lot"; return false; }
    std::string source = session.LoadedHousePath.empty() ? hood->GetHousePath(session.HouseNumber) : session.LoadedHousePath;
    std::string dest = VMTS1LotSaver::UserHousePath((int16_t)session.HouseNumber);
    auto& gs=hood->GameState;
    auto family=gs.ActiveFamily;
    const bool ownHome = session.CanEnterLive() && family && family->HouseNumber == session.HouseNumber;
    if (model && (ownHome || model->HasPendingHomePurchase(session.HouseNumber)))
        return SaveFamilyHome(session, *model, *hood, source, std::move(dest), intent, error, log, exportHtml);
    const bool visiting = family && gs.VisitingHouse == session.HouseNumber &&
        family->HouseNumber != session.HouseNumber;
    if (visiting) {
        if (!model) {
            error = "Saving a visit requires its neighbourhood";
            return false;
        }
        return SaveVisitingLot(session, *model, *hood, *family, source, intent, error, log);
    }

    FSO::Files::LoadProgress::Step("save: house " + std::to_string(session.HouseNumber));
    VMTS1LotSaver saver(session.VM());
    saver.ReappraiseProperty = session.IsLotEditor() || hood->GetZoning(int16_t(session.HouseNumber)) == 0;
    PrepareLotSaver(session, source, intent == LotSaveIntent::Departure, saver);
    bool ok = saver.SaveHouse(source, dest);
    if (ok) {
        std::vector<uint8_t> bytes;
        SavedLotChunks chunks;
        std::vector<uint8_t> heights;
        bool decoded = false;
        try {
            decoded = FSO::Content::TS1::RawIff::ReadFile(dest, bytes) &&
                FSO::Content::TS1::RawIff::Parse(bytes, chunks) && ReadSavedTerrain(chunks, heights);
        } catch (const std::exception&) { decoded = false; }
        if (!decoded) heights.clear();
        RebaseSavedLot(session, dest, heights);
        if (!decoded) {
            error = "House was saved, but its terrain source could not be read back";
            return false;
        }
    }
    if (ok) ok = saver.UpdateNeighbourhood();
    // Only the actual home refreshes this family's property value.
    if (ok && family && family->HouseNumber == session.HouseNumber) {
        std::vector<uint8_t> bytes;
        SavedLotChunks chunks;
        if (!FSO::Content::TS1::RawIff::ReadFile(dest, bytes) || !FSO::Content::TS1::RawIff::Parse(bytes, chunks)) {
            error = "Cannot read the saved home property value";
            return false;
        }
        int32_t value;
        if (!ReadSavedHomeValue(chunks, value, error)) return false;
        family->NetWorth = value; // Raw FAMI offset 24 excludes cash.
        log += "[save] home property cache " + std::to_string(session.HouseNumber) + " = " + std::to_string(value) + "\n";
    }
    for (const auto& entry : saver.Log) log += "[save] " + entry + "\n";
    if (!ok) { error = saver.Error; return false; }
    if (family && family->HouseNumber == session.HouseNumber) gs.SavedVisits.erase(int16_t(family->ChunkID));
    if (!model) return true;
    FSO::Files::LoadProgress::Step("save: neighbourhood");
    return model->Save(&error);
}


static bool StripEmbeddedHousehold(std::vector<uint8_t>& bytes, std::string& error);

static bool BuildBulldozedLot(int houseNumber, std::vector<uint8_t>* prepared, std::string& error,
                              std::string& log, std::optional<bool> communityZone = std::nullopt) {
    auto content = FSO::Content::Content::Get();
    auto hood = content ? content->Neighborhood.get() : nullptr;
    if (!hood) { error = "no neighbourhood"; return false; }
    if (!prepared && hood->GetFamilyForHouse(int16_t(houseNumber))) {
        error = "the lot is occupied";
        return false;
    }

    std::unique_ptr<LotSession> s(new LotSession());
    if (!s->LoadForDemolition(houseNumber, error)) return false;
    if (!s->Family.empty()) { error = "the lot is occupied"; return false; }
    auto vm = s->VM();
    FSO::SimAntics::Utils::VMLotDemolitionScope preparation(vm);
    FSO::SimAntics::Primitives::VMTS1Budget::LoadState(vm, 0, {});
    if (communityZone.has_value()) VMWorldActivator::PrepareTS1CommunityPhoneForRezone(*vm, *communityZone);
    auto ctx = s->Context();
    auto arch = ctx->Architecture();
    using FSO::SimAntics::VMMovementFlags;
    using FSO::SimAntics::Entities::VMMultitileGroup;
    using FSO::SimAntics::Model::VMStackObjectVariable;
    std::set<VMMultitileGroup*> survivors;
    const auto entities = vm->Entities;
    for (auto* entity : entities) {
        // The DVD retains authored terrain decoration and utilities by the
        // same object flag, regardless of their catalog category or name.
        if (entity->MultitileGroup &&
            (entity->GetValue(VMStackObjectVariable::MovementFlags) & int(VMMovementFlags::StaysAfterEvict)))
            survivors.insert(entity->MultitileGroup);
    }
    std::set<VMMultitileGroup*> doomed;
    int kept = 0;
    for (auto* entity : entities) {
        auto* object = dynamic_cast<FSO::SimAntics::VMGameObject*>(entity);
        if (!object || !object->MultitileGroup) continue;
        const auto pos = object->Position();
        if (pos == FSO::LotView::Model::LotTilePos::OUT_OF_WORLD || ctx->IsUserOutOfBounds(pos)) continue;
        if (survivors.count(object->MultitileGroup)) ++kept;
        else doomed.insert(object->MultitileGroup);
    }
    for (auto* entity : entities) {
        if (!survivors.count(entity->MultitileGroup)) continue;
        const auto placement = ctx->TS1ResolvePhysicalPlacement(entity, false);
        auto* parent = vm->GetObjectById(placement.ParentID);
        if (placement.PhysicalSlot >= 0 && parent && doomed.count(parent->MultitileGroup))
            entity->UnplaceTS1(ctx, false);
    }
    for (auto* group : doomed) group->Delete(ctx);
    // architecture of the buildable area (FreeSO TS1 empty lots: no walls, floors or pools inside the lot)
    for (int lvl = 0; lvl < (int)arch->Walls.size(); lvl++) {
        for (int y = 0; y < arch->Height; y++) for (int x = 0; x < arch->Width; x++) {
            if (arch->OutsideClip((int16_t)x, (int16_t)y, (int8_t)(lvl + 1))) continue;
            size_t i = (size_t)(y * arch->Width + x);
            arch->Walls[(size_t)lvl][i] = FSO::LotView::Model::WallTile();
            auto& floor = arch->Floors[(size_t)lvl][i];
            // The original clears pools and flooring but leaves the pond
            // stored in the separate ground-water channel.
            if (lvl != 0 || floor.Pattern != 65534) floor = FSO::LotView::Model::FloorTile();
            if (i < arch->TS1FloorPresent[lvl].size()) arch->TS1FloorPresent[lvl][i] = 0;
            if (i < arch->TS1WallStyleTopLeft[lvl].size()) arch->TS1WallStyleTopLeft[lvl][i] = 0;
            if (i < arch->TS1WallStyleTopRight[lvl].size()) arch->TS1WallStyleTopRight[lvl][i] = 0;
            if (lvl == 0 && i < arch->TS1PoolTiles.size()) arch->TS1PoolTiles[i] = 0;
            if (lvl == 0 && i < arch->TS1PoolRim.size()) arch->TS1PoolRim[i] = 0;
        }
    }
    arch->RegenWallsAt();
    arch->SignalRedraw();
    arch->Tick();

    std::string source = hood->GetHousePath(houseNumber);
    std::string dest = VMTS1LotSaver::UserHousePath((int16_t)houseNumber);
    VMTS1LotSaver saver(vm);
    RenderPictures(*s, source, saver); // FIX(sims) FB1
    saver.SetArchitectureValue = 0;
    int objects = 0;
    for (auto e : vm->Entities) {
        auto go = dynamic_cast<FSO::SimAntics::VMGameObject*>(e);
        if (go == nullptr || go->MultitileGroup == nullptr || go->MultitileGroup->BaseObject() != go) continue;
        if (go->Position() == FSO::LotView::Model::LotTilePos::OUT_OF_WORLD || ctx->IsUserOutOfBounds(go->Position())) continue;
        objects += std::max<int>(0, go->GetValue(FSO::SimAntics::Model::VMStackObjectVariable::CurrentValue));
    }
    saver.SetObjectsValue = objects;
    bool ok = prepared ? saver.BuildHouse(source, *prepared) : saver.SaveHouse(source, dest);
    for (auto& l : saver.Log) log += "[bulldoze] " + l + "\n";
    log += "[bulldoze] house " + std::to_string(houseNumber) + ": " + std::to_string(doomed.size()) + " objects removed, " + std::to_string(kept) + " kept\n";
    if (!ok) error = saver.Error;
    if (ok && prepared && hood->GetFamilyForHouse(int16_t(houseNumber)))
        return StripEmbeddedHousehold(*prepared, error);
    return ok;
}

bool BulldozeLot(int houseNumber, std::string& error, std::string& log) {
    return BuildBulldozedLot(houseNumber, nullptr, error, log);
}
bool PrepareBulldozedLot(int houseNumber, std::vector<uint8_t>& bytes, std::string& error, std::string& log) {
    bytes.clear();
    return BuildBulldozedLot(houseNumber, &bytes, error, log);
}

bool PrepareRezonedLot(int houseNumber, bool community, std::vector<uint8_t>& bytes,
                       std::string& error, std::string& log) {
    bytes.clear();
    return BuildBulldozedLot(houseNumber, &bytes, error, log, community);
}

static bool StripEmbeddedHousehold(std::vector<uint8_t>& bytes, std::string& error) {
    FSO::Files::Formats::IFF::IffRawFile house;
    if (!house.Parse(bytes, &error)) return false;
    std::set<uint16_t> members;
    std::set<uint16_t> families;
    for (const auto& chunk : house.Chunks) {
        if (chunk.Type == "uChr") members.insert(chunk.ID);
        if (chunk.Type == "FAMI") families.insert(chunk.ID);
    }
    if (families.empty()) return true;

    // An imported house may still contain the household's transfer package.
    // It has already been incorporated into the private neighborhood.
    std::vector<std::pair<std::string, uint16_t>> remove;
    for (const auto& chunk : house.Chunks) {
        const auto id = chunk.ID;
        const auto& type = chunk.Type;
        const bool family = (type == "FAMI" || type == "FAMs" || type == "FAMh") && families.count(id);
        const bool member = (type == "uChr" || type == "BMP_") && members.count(id);
        const bool memberText = type == "CTSS" &&
            (id == 1000 || members.count(id) || (id >= 2000 && members.count(id - 2000)));
        if (family || member || memberText || (type == "NBRS" && id == 1) || (type == "EXPi" && id == 0))
            remove.emplace_back(type, id);
    }
    for (const auto& entry : remove) house.Remove(entry.first, entry.second);
    bytes = house.Write();
    return true;
}

bool PrepareVacatedLot(int houseNumber, std::vector<uint8_t>& bytes, std::string& error, std::string& log) try {
    using namespace FSO::SimAntics;
    using Model::VMStackObjectVariable;
    using Entities::VMMultitileGroup;
    bytes.clear();
    const auto content = FSO::Content::Content::Get();
    const auto* hood = content ? content->Neighborhood.get() : nullptr;
    if (!hood || !hood->HasPrivateNeighbourhood()) {
        error = "no private neighborhood";
        return false;
    }
    LotSession session;
    if (!session.LoadForDemolition(houseNumber, error)) return false;
    const auto source = content->Neighborhood->GetHousePath(houseNumber);
    auto* vm = session.VM();
    auto* context = session.Context();
    Utils::VMLotDemolitionScope preparation(vm);
    Primitives::VMTS1Budget::LoadState(vm, 0, {});

    const auto entities = vm->Entities;
    std::set<VMMultitileGroup*> groups;
    std::set<VMMultitileGroup*> stay;
    for (auto* object : entities) {
        if (!object->MultitileGroup || !object->Object || !object->Object->OBJ) {
            error = "property contains an object without a group or definition";
            return false;
        }
        auto* group = object->MultitileGroup;
        const auto* definition = object->MasterDefinition ? object->MasterDefinition : object->Object->OBJ;
        const auto movement = object->GetValue(VMStackObjectVariable::MovementFlags);
        const auto buildCategory = definition->BuildModeType;
        groups.insert(group);
        if ((movement & int(VMMovementFlags::StaysAfterEvict)) || (buildCategory > 0 && buildCategory < 0xffff))
            stay.insert(group);
    }

    std::set<int16_t> removedIds;
    std::vector<VMEntity*> retained;
    for (auto* object : entities) {
        if (!stay.count(object->MultitileGroup)) removedIds.insert(object->ObjectID);
        else retained.push_back(object);
    }
    // Separate survivors from physical slots before recursive object removal.
    // A slot-zero predecessor on a tile is maintained by the normal unlink.
    for (auto* object : retained) {
        const auto placement = context->TS1ResolvePhysicalPlacement(object, false);
        if (placement.PhysicalSlot >= 0 && removedIds.count(placement.ParentID))
            object->UnplaceTS1(context, false);
    }
    // Follow the loaded object order when deleting whole groups.
    for (auto* object : entities) {
        if (!object->Dead && removedIds.count(object->ObjectID))
            object->MultitileGroup->Delete(context);
    }
    for (auto* object : retained) {
        if (object->Dead || vm->GetObjectById(object->ObjectID) != object) {
            error = "property cleanup removed an object that should stay";
            return false;
        }
        for (auto relation = object->MeToObject.begin(); relation != object->MeToObject.end();) {
            if (!vm->GetObjectById(int16_t(relation->first))) relation = object->MeToObject.erase(relation);
            else ++relation;
        }
    }
    VMTS1LotSaver saver(vm);
    saver.ReappraiseProperty = true;
    saver.SetObjectsValue = 0;
    RenderPictures(session, source, saver);
    std::vector<uint8_t> prepared;
    const bool saved = saver.BuildHouse(source, prepared);
    for (const auto& entry : saver.Log) log += "[eviction] " + entry + "\n";
    if (!saved) {
        error = saver.Error;
        return false;
    }
    if (!StripEmbeddedHousehold(prepared, error)) return false;
    bytes = std::move(prepared);
    log += "[eviction] house " + std::to_string(houseNumber) + ": " +
        std::to_string(groups.size() - stay.size()) + " groups removed, " +
        std::to_string(stay.size()) + " kept\n";
    return true;
} catch (const std::exception& e) {
    bytes.clear();
    error = e.what();
    return false;
}

bool PrepareLotAfterGuestRemoval(const std::string& path, int houseNumber, int16_t visitFamily,
        const std::vector<uint8_t>& before,
        const std::vector<uint8_t>& neighbourhood, const std::vector<uint32_t>& guids,
        std::vector<uint8_t>& after, std::string& error) try {
    using namespace FSO::SimAntics;
    using namespace FSO::Files::Formats::IFF;
    using FSO::Content::TS1::TS1NeighborhoodProvider;
    using Checkpoint = Engine::Utils::VMTS1InteractionCheckpoint;
    auto* content = FSO::Content::Content::Get();
    const auto* selected = content->Neighborhood.get();
    if (!selected || !selected->HasPrivateNeighbourhood()) {
        error = "Guest removal needs a private neighbourhood";
        return false;
    }
    auto isolated = std::make_unique<TS1NeighborhoodProvider>(content, false);
    isolated->MainResource = std::make_unique<IffFile>();
    isolated->MainResource->Read(neighbourhood);
    isolated->Neighbors = isolated->MainResource->Get<Chunks::NBRS>(1);
    isolated->Neighborhood = isolated->MainResource->Get<Chunks::NGBH>(1);
    isolated->TypeAttributes = isolated->MainResource->Get<Chunks::TATT>(1);
    isolated->ZoningDictionary = selected->ZoningDictionary;
    isolated->UserPath = selected->UserPath;
    isolated->UserDataRoot = selected->UserDataRoot;
    isolated->PreparingPersonTemplate = true;
    for (auto* family : isolated->ListFamilies())
        if (family->HouseNumber > 0) isolated->FamilyForHouse.emplace(int16_t(family->HouseNumber), family);

    struct RestoreRuntime {
        FSO::Content::Content& content;
        std::unique_ptr<TS1NeighborhoodProvider> selected;
        uint64_t debugSeed = VMContext::DebugSeed;
        bool world = VM::UseWorld();
        ~RestoreRuntime() {
            content.Neighborhood = std::move(selected);
            VMContext::DebugSeed = debugSeed;
            VM::UseWorld(world);
        }
    } restore{*content, std::move(content->Neighborhood)};
    content->Neighborhood = std::move(isolated);
    VM::UseWorld(false);

    IffFile house;
    house.Read(before);
    const auto* metadata = house.Get<Chunks::SIMI>(1);
    if (!metadata || metadata->GlobalData.size() <= 10 ||
            metadata->GlobalData[10] != houseNumber ||
            (visitFamily && metadata->GlobalData[9] != visitFamily)) {
        error = "The saved lot does not match its household or location";
        return false;
    }
    const auto* owner = content->Neighborhood->GetFamily(metadata->GlobalData[9]);
    if (owner && std::any_of(owner->FamilyGUIDs.begin(), owner->FamilyGUIDs.end(), [&](uint32_t guid) {
            return std::find(guids.begin(), guids.end(), guid) != guids.end();
        })) {
        error = "The family owns this saved lot or visit";
        return false;
    }
    if (!Checkpoint::ReferencesSavedCharacter(house, guids)) {
        error = "The saved lot changed before guest removal";
        return false;
    }
    const bool departing = Checkpoint::IsDeparture(house);
    const auto load = [departing](VM& vm, IffFile& source) {
        // Publish the saved placement without running authored position,
        // load, or fresh-object callbacks in this detached machine.
        Utils::VMLotDemolitionScope passive(&vm);
        VMWorldActivator activator(&vm, nullptr);
        if (!activator.LoadFromIff(&source, true))
            throw std::runtime_error("Could not prepare saved lot for guest removal");
        Checkpoint::Restore(vm, source, departing);
    };
    {
        VMContext context(nullptr);
        VM vm(&context, nullptr);
        vm.Init();
        load(vm, house);
        Checkpoint::RetireNativeVisitors(vm, guids);
        VMTS1LotSaver saver(&vm);
        saver.Departing = departing;
        if (!saver.BuildHouse(path, before, after)) {
            error = saver.Error;
            return false;
        }
    }
    IffFile verified;
    verified.Read(after);
    if (Checkpoint::ReferencesSavedCharacter(verified, guids)) {
        error = "A saved action still depends on this family";
        return false;
    }
    {
        VMContext context(nullptr);
        VM vm(&context, nullptr);
        vm.Init();
        load(vm, verified);
    }
    return true;
} catch (const std::exception& e) {
    after.clear();
    error = e.what();
    return false;
}

}}
