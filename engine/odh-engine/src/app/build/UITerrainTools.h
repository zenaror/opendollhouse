/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — FreeSO FSO.UI/Panels/LotControls/UITerrainRaiser.cs, UITerrainFlatten.cs, UIGrassPaint.cs (FreeSims
// has no terrain tools). Terrain heights live on the tile corners (vertices); the tools send FreeSO's TERRAIN_RAISE /
// TERRAIN_FLATTEN / GRASS_DOT architecture commands, previewed through VMArchitecture.Commands like the other tools.
// TS1(sims): The Sims has separate Raise / Lower / Level tools (Build.iff STR# 128: "Click or click and drag to
// raise the terrain level. Shift-click to lower terrain again."): click raises the vertex (or the dragged rectangle of
// vertices) by one step, holding the stylus keeps raising (TS1 behaviour); "Shift" (the toolbar toggle) inverts.
// FreeSO's raiser instead drags the height with the mouse. UIBuildMode draws terrain feedback;
// the platform pointer uses SimsRaise/Lower/Level.cur.
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>
#include "app/build/UICustomLotControl.h"
#include "core/math.h"
#include "simantics/model/VMArchitectureCommand.h"

namespace simapp {

class LotSession;

class UITerrainTool : public UICustomLotControl {
public:
    enum class Mode { Raise = 0, Lower = 1, Level = 2, Grass = 3 };
    UITerrainTool(LotSession* session, Mode mode, const double* desktopClock);
    void MouseDown(LotControlState& state) override;
    void MouseUp(LotControlState& state) override;
    void Update(LotControlState& state, bool scrolled) override;
    void Release() override;
    void ObserveDesktopCtrl(bool held);
    bool DesktopLevel() const;
    bool RepeatsWhileHeld() const { return LiveElevation() || DesktopGrass(); }
    void RefreshDesktopLevelFeedback(LotControlState& state);
    bool CapturesDesktopLevelPointer() const { return Drawing && DesktopLevel(); }
    std::optional<std::array<st::Point, 2>> DesktopLevelCorners() const;

    Mode ToolMode;
    int LastCost = 0;
    bool LastPlaced = false;
    int LastFailReason = 0;
    // vertex rectangle for the top-screen markers (tile corner coordinates)
    int MarkerX0 = -1, MarkerY0 = -1, MarkerX1 = -1, MarkerY1 = -1;
    bool MarkerError = false;

    /// Portable hold cadence.
    static const int HoldFrames = 10;

private:
    LotSession* Session;
    const double* DesktopClock;
    double NextElevationStep = 0;
    std::optional<uint64_t> ElevationRevision;
    bool LiveElevation() const;
    bool DesktopGrass() const;
    void PlayTerrainError();
    double LastTerrainErrorSound = -1000;
    std::optional<st::Point> LevelStart;
    std::optional<st::Point> LevelEnd;
    std::optional<st::Point> PickLevelPoint(const LotControlState& state) const;
    bool UpdateDesktopLevel(const LotControlState& state);
    bool GrassCtrlUsed = false;
    bool GrassInitialPulse = false;
    int GrassHeldX = -1, GrassHeldY = -1, GrassHeldDelta = 0;
    double NextGrassRepeat = 0;
    void ApplyElevation(LotControlState& state, int x, int y);
    bool Drawing = false;
    int StartX = 0, StartY = 0;
    int16_t StartTerrainHeight = 0;
    int HeldFrames = 0;
    int _SoundSteps = 0;          // FIX(sims) SND: raise/lower steps already sounded this drag
    bool _WasDisallowed = false;  // FIX(sims) SND
    int LastCurX = -9999, LastCurY = -9999;
    std::vector<FSO::SimAntics::Model::VMArchitectureCommand> Commands;
    std::map<std::pair<int, int>, FSO::SimAntics::Model::VMArchitectureCommand> GrassCommands;
    void Cursor(const LotControlState& state, int& x, int& y, float& fx, float& fy);
};

}
