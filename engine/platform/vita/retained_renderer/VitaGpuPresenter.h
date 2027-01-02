/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "world/PortableScene.h"
#include "../VitaSceneStage.h"
#include "odh/cursor.hpp"
#include <SDL.h>
#include <memory>
#include <string>

namespace simapp::native_hud { struct DrawList; }
namespace odh::vita {
struct HudFrame;
struct PreparedScene;
struct Scene;
class GpuPresenter {
public:
    using ScenePlan=std::shared_ptr<const odh::vita::PreparedScene>;
    GpuPresenter();
    ~GpuPresenter();
    bool Init(std::string& error);
    void EnableProfile(bool enabled);
    void EnableDirectHud(bool enabled);
#if defined(ODH_VITA_TERRAIN_STRIPS)
    void EnableTerrainTransfer(bool enabled,bool cameraLayer=false);
#endif
    void EnableHudLifetimeRing(bool enabled);
    void EnableInvalidSpriteSkip(bool enabled);
    void EnableGroupedDamage(bool enabled);
    bool EnableDeferredPoses(bool sceneWorker=false,bool retainMeshes=false,bool mailbox=false,bool stableImageEpoch=false,bool preparedGeometry=false,bool ownedObjectGroups=false,bool reuseZoomPixels=false,bool warmZoomAtlas=false,bool compactAtlas=false);
    void QueueNativeScene(std::shared_ptr<const FSO::LotView::PortableSceneFrame> scene);
    bool BeginContinuousScene(bool notifyPresenter=false);
    bool PublishContinuousScene(std::shared_ptr<const VitaLotPublication> publication);
    std::optional<ContinuousScenePublication> TakeContinuousScene(unsigned waitUs=0);
    void SetContinuousDisplayed(ScenePlan plan);
    bool ContinuousSceneFailed() const;
    void RequestContinuousSceneStop();
    ContinuousSceneStats EndContinuousScene();
    bool WorldReady(const std::shared_ptr<const FSO::LotView::PortableSceneFrame>& scene,bool allowStale);
    bool HasRetainedWorld() const;
    bool UsesDirectHud() const;
    bool HasDirectHud() const;
    bool UploadHud(const std::vector<uint32_t>& pixels,int width,int height);
    bool UploadHudCells(std::shared_ptr<const HudFrame> frame,size_t& bytes,bool& unchanged);
    void SetNativeHud(std::shared_ptr<const simapp::native_hud::DrawList> frame);
    struct DrawTiming {
        double PoseStage=0,SceneWorker=0,SceneWait=0,Scene=0,Atlas=0,Damage=0,WorldDraw=0,WorldBlit=0,HudBlit=0,Cursor=0;
        // World atlas only. Upload is nested inside preparation.
        double ImageOwnersMs=0,AtlasUploadMs=0;
        int AtlasUploads=0,PagesBefore=0,PagesAfter=0;
        unsigned AtlasResets=0;
        size_t AtlasPixels=0;
        double NativeHudPrepare=0,NativeHudDraw=0;
        unsigned NativeHudSprites=0,NativeHudRects=0;
        bool NativeHudFallback=false;
        unsigned Regions=0,SceneBlockingWaits=0;
        double SceneBlockingMs=0;
        bool WorldPacket=false,Repeat=false,Full=false,Stale=false;
    };
    DrawTiming LastDrawTiming() const;
    unsigned SceneBlockingWaitCount() const;
    double SceneBlockingWaitMs() const;
    ScenePlan CurrentScenePlan() const;
    std::shared_ptr<const Scene> DisplayedScene() const;
    static ScenePlan BuildScenePlan(std::shared_ptr<const FSO::LotView::PortableSceneFrame> scene,
                                    const ScenePlan& previous);
    void SubmitScenePlan(ScenePlan plan);
    bool Prepare(std::shared_ptr<const FSO::LotView::PortableSceneFrame> scene);
    // Transfers the retained world and the independent CPU HUD texture into
    // the existing SDL GL context. SDL presents that context afterward.
    bool Draw(SDL_Renderer* renderer, SDL_Texture* canvas, SDL_Texture* backdrop,
              const SDL_Rect& viewport, int canvasWidth, int canvasHeight,
              std::shared_ptr<const FSO::LotView::PortableSceneFrame> scene,
              const CursorImage* cursor, int cursorX, int cursorY,bool allowStale=false,bool retainedOnly=false);
    void ResetWorld();
    void InvalidateCursor();
private:
    struct Impl;
    std::unique_ptr<Impl> _Impl;
};
}
