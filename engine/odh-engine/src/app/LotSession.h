/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — one loaded lot: the world renderer, the SimAntics VM, the family, and the player's
// commands (select Sim, pie menu, queue/cancel interactions), mirroring FreeSims' UILotControl /
// UIPieMenu / UIInteractionQueue and the VMNet*Cmd commands they send.
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include "core/math.h"
#include <string>
#include <vector>
#include <functional>
#include "world/Framebuffer.h"
#include "app/Canvas.h"

namespace FSO {
namespace SimAntics { namespace Model { struct VMArchitectureCommand; } }
namespace SimAntics { enum class LotOpenPhase : uint8_t; }
namespace LotView { class World; namespace Model { class Blueprint; } }
namespace SimAntics { class VM; class VMContext; class VMEntity; class VMAvatar; namespace Engine { class VMThread; } namespace Model { class VMDialogInfo; class VMHeadlineRendererProvider; namespace TSOPlatform { class VMAsyncState; } } }
namespace Files { namespace Formats { namespace IFF { class IffFile; } } }
}

namespace simapp {

struct PickResult;
struct LiveTouchTarget;

/// One pie menu choice (C# UIPieMenuItem / VMPieMenuInteraction).
struct PieChoice {
    std::string Name;      // full name ("Category/Sub/Item" splits into levels)
    uint8_t ID = 0;        // TTAB interaction index
    int16_t Param0 = 0;
    bool NameUTF8 = false; // Presentation provenance only; legacy callers unchanged.
};

/// A dialog raised by the VM (VMDialogInfo), shown by the UI.
struct PendingDialogChoice {std::string Label;int32_t Value=0;uint32_t GUID=0;Canvas Portrait;};
struct PendingDialog {
    std::string Title, Message, Yes, No, Cancel;
    bool TextUTF8 = false; // Explicit presentation contract; manually queued legacy notices default to false.
    bool HasYes = false, HasNo = false, HasCancel = false;
    uint32_t ChoiceCallerGUID = 0;
    int16_t ChoiceCallerNID = 0;
    const FSO::SimAntics::Engine::VMThread* ChoiceCallerThread = nullptr; // Compare only; never dereference a saved owner pointer.
    std::weak_ptr<FSO::SimAntics::Model::TSOPlatform::VMAsyncState> ChoiceCallerState;
    bool ChoiceSourceResolved = false;
    void ResolveChoiceSourceAfterUpdate(const std::shared_ptr<FSO::SimAntics::Model::TSOPlatform::VMAsyncState>& state) {
        if(ChoiceSourceResolved)return;
        ChoiceSourceResolved=true;ChoiceCallerState=state;
    }
    bool MatchesChoiceSource(uint32_t guid,int16_t nid,
            const FSO::SimAntics::Engine::VMThread* thread,
            const std::shared_ptr<FSO::SimAntics::Model::TSOPlatform::VMAsyncState>& state) const {
        const auto expectedState=ChoiceCallerState.lock();
        return guid==ChoiceCallerGUID&&nid==ChoiceCallerNID&&ChoiceCallerThread&&ChoiceCallerThread==thread&&
            (!Block||(ChoiceSourceResolved&&expectedState&&expectedState==state));
    }
    bool ChoicesReady = false;
    std::string ChoicesDiagnostic;
    std::vector<PendingDialogChoice> Choices; // Type 10 contacts or type 9 appearance keys, indices and source GUIDs.
    bool Block = false;
    bool Tutorial = false;
    bool TutorialWelcomeLogo = false;
    int16_t CallerID = 0;
    uint8_t Type = 0;      // VMDialogOperand.Type (TS1 5/7/8/11/13 = lot selection: answer with the house number)
    int16_t IconID = 0;    // VMDialogInfo.Icon (the object whose picture the TS1 dialog shows)
    uint8_t IconMode = 0; // 0 auto, 1 none, 2 neighbor, 3 indexed, 4 named
    uint32_t IconNeighborGUID = 0;
    std::string IconDescriptor; // Expanded named illustration for mode 4.
    std::vector<uint8_t> IndexedIconBMP;
    // TS1(sims): the Clothing dialog (type 6): whose outfits (the Sim) and which outfit type (caller's temp 0)
    int16_t AvatarID = 0;
    int16_t OutfitType = 0;
    uint64_t PresentationId = 0; // Assigned when first shown, retained through queue changes.
};

class LotSession {
public:
    LotSession();
    ~LotSession();

    /// Loads UserData/Houses/HouseNN.iff and its family. View size = the top screen.
    /// travel = arriving from another lot (expansion packs): VMTS1Travel::Arrive instead of VMTS1FamilyLoader.
    std::string LoadedHousePath;
    // Read-only presentation consumers authenticate retained SIMI/ARRY metadata.
    // The returned resource remains owned by this active session.
    FSO::Files::Formats::IFF::IffFile* LoadedHouseResource() const { return _House.get(); }
    bool Load(int houseNumber, int viewW, int viewH, int scrollBuffer, std::string& error,
              bool travel = false, bool firstHomeEntry = false);

    // A confirmed residential purchase hands the same open IFF to the live loader.
    bool LoadForDemolition(int houseNumber, std::string& error);
    bool OpenHouse(int houseNumber, bool travel, std::string& error);
    using OpenProbe = void (*)(FSO::SimAntics::LotOpenPhase, int house, uint32_t detail) noexcept;
    void SetOpenProbe(OpenProbe probe) { _OpenProbe = probe; }
    void SetHalfResolutionLot(bool enabled) { _HalfResolutionLot = enabled; }
    // Supply the host preference before loading any authored object routines.
    void ApplyFreeWillPreference(bool enabled);
    int SceneScale() const;
    st::Vector2 ScenePoint(int x, int y) const { return st::Vector2(float(x) / SceneScale(), float(y) / SceneScale()); }
    int DisplayZoom() const;
    std::optional<st::Point> EditorCameraScroll() const;
    uint32_t PlayerScrollRevision = 0;
    PickResult PickDisplayObject(int x, int y, int radius = 3);
#if defined(__vita__)
    using PortableHoverPicker=std::function<std::optional<int16_t>(int,int,int,int)>;
    void SetPortableHoverPicker(PortableHoverPicker picker) { _PortableHoverPicker=std::move(picker); }
    int16_t PickDisplayedHover(int x,int y,int radius=3);
#endif
    bool ActivateOpenedHouse(int viewW, int viewH, int scrollBuffer, std::string& error,
                             bool travel = false, bool firstHomeEntry = false);

    // Fixed for this opening, independent of later spawn/death roster changes.
    bool CanEnterLive() const { return _AllowsLive; }
    bool CanEditLot() const;
    int VisitLeaveTextTable() const;
    bool CanSaveFromOptions() const { return VisitLeaveTextTable() == 0; }
    static bool ShowsFreeWillOption(int house, std::optional<int16_t> zoning);
    std::optional<bool> FreeWillOption() const;
    bool HasFamilyBudget() const { return CanEnterLive(); }
    bool IsLotEditor() const { return !_AllowsLive && !_PreparingDemolition; }
    bool IsPublicEditor() const { return _PublicEditor; }
    bool HasMissingPublicEditorObjects() const { return _MissingPublicEditorObjects; }
    bool LotHasEdits() const { return _LotEdited; }
    void MarkLotEdited() { _LotEdited = true; }
    bool PublicObjectPreviewShown() const { return _PublicObjectPreviewShown; }
    void MarkPublicObjectPreviewShown() { _PublicObjectPreviewShown = true; }
    void MarkLotSaved();
    bool HasUnsavedHomeChanges() const;
    bool CanAfford(int cost) { return !HasFamilyBudget() || cost <= Budget(); }
    int HouseNumber = 0;
    std::string FamilyName;
    uint8_t FamilyNameSourceLanguage = 1;
    bool FamilyNameUTF8 = false, FamilyNameAmbiguous = false;
    FSO::LotView::World* World() { return _World.get(); }
    FSO::SimAntics::VM* VM() { return _VM.get(); }
    FSO::SimAntics::VMContext* Context() { return _Ctx.get(); }
    FSO::LotView::Model::Blueprint* Blueprint = nullptr;

    // ---- family / selection ----
    std::vector<FSO::SimAntics::VMAvatar*> Family;
    int Selected = -1;
    FSO::SimAntics::VMAvatar* SelectedSim();
    void Select(int index);
    int IndexOfFamily(FSO::SimAntics::VMEntity* e) const;

    // ---- simulation ----
    /// Runs n legacy half-frames, or n complete original owner passes when requested.
    void Update(int n, bool originalOwnerPass = false);
    void ConfigurePortableModelPoses(bool enabled, bool advanceFrame);
    void RestorePortableModelPoses();
    /// TS1(sims): the daily object depreciation (run when the game day changes)
    void DepreciateObjects();
    /// TS1(sims): build / buy spending of this session (the saver adds it to SIMI Architecture/ObjectsValue)
    int ArchitectureSpent = 0, ObjectsSpent = 0;
    int64_t Updates = 0;
    std::vector<PendingDialog> Dialogs;
    uint64_t FrontDialogPresentationId();
    bool PetChoiceCurrent(const PendingDialog& dialog) const;
    uint32_t TutorialRelationshipSubject();
    void RespondDialog(int code, const std::string& text = ""); // answers Dialogs.front() (0 yes/ok, 1 no, 2 cancel; text = ResponseText)
    int Resets = 0;               // SimAntics exceptions so far

    // ---- money (TS1(sims): the family budget is the VM global pair GLOBAL_BUDGET_DIV * 10000 + MOD)
    int Budget();
    void SetBudget(int value);
    /// ADDED(sims): VMNetArchitectureCmd executed locally (+ the TS1 cost from the family budget). Returns false
    /// (and changes nothing) when the family cannot afford it; `cost` = the cost (negative = refund).
    void PaintDesktopGrass(int x, int y, int signedDelta);
    bool RunArchitecture(std::vector<FSO::SimAntics::Model::VMArchitectureCommand>& commands, int& cost,
                         std::optional<uint64_t> previousElevationRevision = {});
    bool SetBuildRoof(float pitch, uint32_t style);
    void EnableBuildHistory(bool enabled, bool compact = false);
    void ClearBuildHistory();
    bool ClearBuildHistory(std::string& error);
    enum class BuildObjectHistory { Unavailable, Ready, Blocked };
    BuildObjectHistory BeginBuildObjectEdit();
    void RecordBuildObjectEdit(int beforeBudget, std::function<bool(bool)> change,
                               std::function<void()> finalize);
    struct StairFloorCell {
        uint16_t Pattern;
        bool Present;
    };
    std::vector<StairFloorCell> CaptureStairFloor() const;
    int FinishStairEdit(const std::vector<StairFloorCell>& before, int price,
                        std::function<bool(bool)> change, std::function<void()> finalize = {});
    bool CanChangeBuildHistory(bool redo);
    bool ChangeBuildHistory(bool redo);

    // ---- view ----
    /// World::Draw into LastFrame() (sized like the view).
    void Draw();
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
    void Draw(const std::function<double()>* clock, double& lightingMs);
#endif
    FSO::LotView::Framebuffer& LastFrame() { return Frame; }
    void Rotate(int dir, std::optional<st::Point> viewportSize = {}); // +1 clockwise
    void ConstrainDesktopCamera(st::Point viewportSize);
    void Zoom(int dir, std::optional<st::Point> viewportSize = {}); // +1 = closer
    bool CanChangeLevel(int dir, bool allowEmpty = false) const;
    void ChangeLevel(int dir, bool allowEmpty = false);
    void ScrollScreen(float dxPx, float dyPx); // moves the view by screen pixels
    void StartTutorial();
    bool CancelTutorial();
    uint32_t DeferredTutorialResident() const { return _DeferredTutorialResident; }
    bool TutorialCompletionPending = false;
    bool RetryTutorialCompletionOnLeave = false;
    void CenterOn(FSO::SimAntics::VMEntity* e);
    int WallsMode = 0;          // 0 cutaway (TS1 default "walls cutaway"), 1 walls down, 2 walls up
    void SetWallsMode(int mode);
    void ShowRoof();
    bool RoofView() const { return _RoofView; }
    void UpdateCutaway();
    /// A panel transition can move the local cut without selecting a room.
    void UpdateMouseCut(bool shown, int screenX, int screenY, bool reproject = false, bool borderBlocked = false);
    bool CursorCutaway = true;

    // ---- interaction (FreeSims UILotControl.OnMouse / UIPieMenu) ----
    /// Picks what is under top-screen pixel (x,y). Returns the interaction target (group leader) or the goto
    /// object for an empty walkable tile, and fills its pie menu for the selected Sim (may be empty).
    FSO::SimAntics::VMEntity* PieTargetAt(int x, int y, std::vector<PieChoice>& pie, bool& isGoto,
                                       int16_t& pickedId, const LiveTouchTarget* capture = nullptr);
    /// VMNetInteractionCmd / VMNetGotoCmd: queue the choice on the selected Sim.
    bool PushInteraction(FSO::SimAntics::VMEntity* target, bool isGoto, const PieChoice& choice);
    /// VMNetInteractionCancelCmd (UIInteractionQueue click).
    void CancelAction(uint16_t uid);
    FSO::SimAntics::VMEntity* GotoObject = nullptr;

    /// Screen position (top view) of an entity's centre, for markers and for the host script ("tap object X").
    bool EntityScreenPos(FSO::SimAntics::VMEntity* e, float& sx, float& sy, float heightTiles = 0.0f);

private:
    bool _PortableModelAdmission = false;
    uint32_t _PortableModelFrame = 0;
    std::vector<int16_t> _PortableModelHeadTargets;
    void RefreshPortableModelsForDraw();
#if defined(__vita__)
    PortableHoverPicker _PortableHoverPicker;
#endif
    OpenProbe _OpenProbe = nullptr;
    void MarkOpen(FSO::SimAntics::LotOpenPhase phase, uint32_t detail = 0) const noexcept {
        if (_OpenProbe) _OpenProbe(phase, HouseNumber, detail);
    }
    bool UsesSavedEditorCamera() const;
    struct BuildEdit;
    bool FinalizeBuildRange(size_t first, std::string* error = nullptr);
    bool RecordBuildEdit(BuildEdit edit);
    bool FinalizeBuildHistory(std::string* error);
    bool _BuildHistoryEnabled = false;
    bool _CompactBuildHistory = false;
    bool _BuildHistoryFinalizePending = false;
    std::vector<BuildEdit> _BuildHistory;
    size_t _BuildCursor = 0;
    uint64_t _BuildRevision = 0;
    std::vector<uint8_t> _GrassBrushState;
    uint32_t SelectedFamilyGUID() const;
    void ReconcileFamily(uint32_t priorSelectedGUID, int priorSelectedIndex);
    void RecoverCanceledTutorial();
    void RememberDeferredTutorialResident();
    uint32_t _DeferredTutorialResident = 0;
    bool _PreparingDemolition = false;
    bool _AllowsLive = false;
    bool _AllowsLotEditing = true;
    bool _PublicEditor = false;
    bool _VisitingNeighbourhoodCommunity = false;
    bool _LotEdited = false;
    bool _PublicObjectPreviewShown = false;
    int64_t _SavedSimulationTick = 0;
    uint64_t _SavedArchitectureRevision = 0;
    bool _MissingPublicEditorObjects = false;
    bool _OpenedStockPublicLot = false;
    int _LastDepreciationDay = -1;
    std::unique_ptr<FSO::LotView::World> _World;
    std::unique_ptr<FSO::SimAntics::VMContext> _Ctx;
    std::unique_ptr<FSO::SimAntics::Model::VMHeadlineRendererProvider> _Headlines; // app/live/UIHeadlineRenderer
    std::unique_ptr<FSO::SimAntics::VM> _VM;
    std::unique_ptr<FSO::Files::Formats::IFF::IffFile> _House;
    FSO::LotView::Framebuffer Frame;
    bool _FreeWillPreference = true;
    bool _HalfResolutionLot = false;
    bool _RoofView = false;
    int _DisplayWidth = 0, _DisplayHeight = 0;
    struct DesktopCameraLimits {
        uint64_t TerrainGeneration;
        st::Point Viewport;
        int Zoom, Rotation;
        st::Point Min, Max;
    };
    std::optional<DesktopCameraLimits> _CameraLimits;
#if defined(ODH_VITA_TERRAIN_STRIPS)
    std::array<std::optional<DesktopCameraLimits>,3> _ZoomLimits{};
#endif
    std::vector<bool> _RoomCuts;
    st::Rectangle _MouseCutRect;
    std::optional<st::Point> _CutPointer;
    bool _CutScenePointer = false;
    bool _CutBorderBlocked = false;
    st::Vector2 _CutCamera;
    int _CutLevel = 0;
    int _CutZoom = 0;
    int _CutRotation = 0;
    int _CutScale = 0;
    static constexpr uint16_t NoCutRoom = UINT16_MAX;
    std::array<uint16_t, 3> _CutRooms{NoCutRoom, NoCutRoom, NoCutRoom};
    struct LiveCutTarget {
        uint16_t Room = NoCutRoom;
        std::optional<st::Point> OutdoorTile;
    };
    LiveCutTarget _CutLiveTarget;
    std::unordered_map<uint16_t, std::optional<std::vector<bool>>> _CutRoomMasks;
    uint64_t _CutGeometryVersion = 0;
    uint64_t _CutHeightVersion = 0;
    int _CutRoomZoom = 0;
    bool _CutUsesRoomSelection = false;
    bool _CutLocalEnabled = true;
    bool _CutWaitingForTerrain = false;
    bool UsesOriginalRoomSelection() const;
    uint64_t CurrentCutHeightVersion() const;
    LiveCutTarget GetLiveCutTarget() const;
    bool SelectCutRooms(const st::Point& screen);
    void RebuildRoomCuts();
    st::Point DesktopCameraAnchor(st::Point viewportSize);
    void CenterDesktopCameraOn(st::Point viewportSize, st::Point anchor);
    st::Rectangle ProjectLocalCut(const st::Point& screen);
    st::Rectangle CutDiagonalRectangle(st::Point start, int dx, int dy) const;
    void ApplyMouseCut(bool force);
};

}
