/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — see UITerrainTools.h (FreeSO UITerrainRaiser / UITerrainFlatten / UIGrassPaint)
#include "app/build/UITerrainTools.h"
#include "app/build/UIWallPlacer.h"
#include "app/LotSession.h"
#include "app/UISounds.h"
#include "app/ui/UIUCP.h"
#include "app/ui/GameText.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "simantics/utils/VMOriginalRoomCut.h"
#include "world/World.h"
#include <algorithm>
#include <cmath>

namespace simapp {

using namespace FSO::SimAntics;
using FSO::SimAntics::Model::VMArchitectureCommand;
using FSO::SimAntics::Model::VMArchitectureCommandType;

UITerrainTool::UITerrainTool(LotSession* session, Mode mode, const double* desktopClock)
    : ToolMode(mode), Session(session), DesktopClock(desktopClock) {}

bool UITerrainTool::LiveElevation() const {
    return DesktopClock && Session->VM()->TS1 && (ToolMode == Mode::Raise || ToolMode == Mode::Lower);
}

bool UITerrainTool::DesktopGrass() const {
    return DesktopClock && Session->VM()->TS1 && ToolMode == Mode::Grass;
}

bool UITerrainTool::DesktopLevel() const {
    return DesktopClock && Session->VM()->TS1 && ToolMode == Mode::Level;
}

std::optional<st::Point> UITerrainTool::PickLevelPoint(const LotControlState& state) const {
    st::Point packed{-1, -1};
    const auto& blueprint = *Session->Blueprint;
    const auto tile = Utils::PickOriginalWallTile(Session->World()->State, blueprint,
        {state.MouseX, state.MouseY}, 1, &packed);
    if (!tile || tile->X <= 0 || tile->Y <= 0 ||
        tile->X >= blueprint.Width - 1 || tile->Y >= blueprint.Height - 1 ||
        packed.X < 0 || packed.Y < 0) return std::nullopt;
    return packed;
}

std::optional<std::array<st::Point, 2>> UITerrainTool::DesktopLevelCorners() const {
    if (!Drawing || !LevelStart || !LevelEnd) return std::nullopt;
    using namespace Utils::OriginalRoomCutDetail;
    const int rotation = int(Session->World()->State.Rotation());
    const int inverse = (4 - rotation) & 3;
    const auto from = Rotate(*LevelStart, rotation, SourceStride * 16 - 1);
    const auto to = Rotate(*LevelEnd, rotation, SourceStride * 16 - 1);
    const st::Point first{from.X / 16 + (to.X < from.X), from.Y / 16 + (to.Y < from.Y)};
    const st::Point last{to.X / 16 + (to.X >= from.X), to.Y / 16 + (to.Y >= from.Y)};
    return std::array{Rotate(first, inverse, SourceStride), Rotate(last, inverse, SourceStride)};
}

bool UITerrainTool::UpdateDesktopLevel(const LotControlState& state) {
    if (Session->World()->State.Level() != 1) {
        if (!Drawing) MarkerX0 = MarkerY0 = MarkerX1 = MarkerY1 = -1;
        return false;
    }
    using namespace Utils::OriginalRoomCutDetail;
    auto* arch = Session->Context()->Architecture();
    const int rotation = int(Session->World()->State.Rotation());
    const int inverse = (4 - rotation) & 3;
    if (Drawing) {
        if (state.PointerHeld && (state.MouseX != LastCurX || state.MouseY != LastCurY)) {
            LastCurX = state.MouseX;
            LastCurY = state.MouseY;
            if (const auto point = PickLevelPoint(state)) LevelEnd = point;
        }
    }
    const auto start = Drawing ? LevelStart : PickLevelPoint(state);
    const auto end = Drawing ? LevelEnd : start;
    if (!start || !end) {
        MarkerX0 = MarkerY0 = MarkerX1 = MarkerY1 = -1;
        return false;
    }

    const auto from = Rotate(*start, rotation, SourceStride * 16 - 1);
    const auto to = Rotate(*end, rotation, SourceStride * 16 - 1);
    const st::Point minCell{std::min(from.X, to.X) / 16, std::min(from.Y, to.Y) / 16};
    const st::Point farVertex{std::max(from.X, to.X) / 16 + 1, std::max(from.Y, to.Y) / 16 + 1};
    // The corner lattice has one more element per side than the tile lattice.
    const auto a = Rotate(minCell, inverse, SourceStride);
    const auto b = Rotate(farVertex, inverse, SourceStride);
    MarkerX0 = std::min(a.X, b.X);
    MarkerY0 = std::min(a.Y, b.Y);
    MarkerX1 = std::max(a.X, b.X);
    MarkerY1 = std::max(a.Y, b.Y);
    const auto corners = DesktopLevelCorners();
    if (!corners) return false;
    const auto source = (*corners)[0];
    if (source.X < 0 || source.Y < 0 || source.X >= arch->Width || source.Y >= arch->Height) return false;
    VMArchitectureCommand command;
    command.Type = VMArchitectureCommandType::TERRAIN_FLATTEN;
    command.x = MarkerX0;
    command.y = MarkerY0;
    command.x2 = MarkerX1 - MarkerX0;
    command.y2 = MarkerY1 - MarkerY0;
    command.style = uint16_t(arch->GetTerrainHeight(int16_t(source.X), int16_t(source.Y)));
    command.level = 1;
    command.pattern = uint16_t(Model::VMTerrainSlope::DesktopLevel);
    if (!Commands.empty()) {
        const auto& previous = Commands.front();
        if (previous.x == command.x && previous.y == command.y && previous.x2 == command.x2 &&
            previous.y2 == command.y2 && previous.style == command.style) return false;
    }
    Commands.assign(1, command);
    arch->Commands = Commands;
    return true;
}

void UITerrainTool::RefreshDesktopLevelFeedback(LotControlState& state) {
    state.Tooltip.clear();
    state.TooltipError = MarkerError = false;
    const bool held = Drawing && !Commands.empty();
    const auto* arch = Session->Context()->Architecture();
    int reason = held ? arch->LastFailReason : 0;
    if (held && Session->World()->State.Level() != 1)
        reason = int(Model::VMDesktopLevelError::Obstructed);
    if (held && reason == 0 && !Session->CanAfford(arch->LastTestCost))
        reason = int(Model::VMDesktopLevelError::InsufficientFunds);
    if (reason != 0) {
        state.Tooltip = GameText::Get().LevelTerrainError(reason);
        state.TooltipError = MarkerError = true;
    } else if (held && arch->LastTestCost > 0) {
        state.Tooltip = UIUCP::Money(arch->LastTestCost);
    }
    const st::Rectangle selection = MarkerX0 >= 0
        ? st::Rectangle(MarkerX0, MarkerY0, MarkerX1 - MarkerX0, MarkerY1 - MarkerY0)
        : st::Rectangle{};
    if (auto* terrain = Session->Blueprint->Terrain.get())
        terrain->SetBuildSelection(selection, reason != 0);
}

void UITerrainTool::PlayTerrainError() {
    if (*DesktopClock - LastTerrainErrorSound <= 400) return;
    LastTerrainErrorSound = *DesktopClock;
    PlayUISound(UISounds::Error);
}

void UITerrainTool::ObserveDesktopCtrl(bool held) {
    if (held && DesktopGrass()) GrassCtrlUsed = true;
}

void UITerrainTool::ApplyElevation(LotControlState& state, int x, int y) {
    auto& arch = *Session->Context()->Architecture();
    LastFailReason = 0;
    MarkerError = false;
    state.Tooltip.clear();
    state.TooltipError = false;
    if (x < 0 || y < 0 || x >= arch.Width || y >= arch.Height) return;

    const bool lower = (ToolMode == Mode::Lower) != state.ShiftDown;
    const int current = arch.GetTerrainHeight(int16_t(x), int16_t(y));
    const int next = std::clamp(current + (lower ? -10 : 10), 0, 640);
    if (next == current) return;

    VMArchitectureCommand cmd;
    cmd.Type = VMArchitectureCommandType::TERRAIN_RAISE;
    cmd.x = x; cmd.y = y; cmd.level = 1;
    cmd.style = uint16_t(next);
    std::vector<VMArchitectureCommand> commands{cmd};
    int cost = 0;
    arch.LastFailReason = 0;
    const auto before = arch.CommittedRevision();
    const bool ran = Session->RunArchitecture(commands, cost, ElevationRevision);
    LastFailReason = arch.LastFailReason;
    state.TooltipError = !ran && !Session->CanAfford(cost);
    if (state.TooltipError) state.Tooltip = UIUCP::Money(cost);
    MarkerError = LastFailReason != 0 || state.TooltipError;
    if (arch.CommittedRevision() != before) {
        LastPlaced = true;
        LastCost += cost;
        ElevationRevision = arch.CommittedRevision();
        PlayUISound(lower ? UISounds::TerrainLower : UISounds::TerrainRaise);
    } else if (MarkerError && !_WasDisallowed) {
        PlayUISound(UISounds::Error);
    }
    _WasDisallowed = MarkerError;
}

void UITerrainTool::Cursor(const LotControlState& state, int& x, int& y, float& fx, float& fy) {
    auto tilePos = Session->World()->State.WorldSpace.GetTileAtPosWithScroll(st::Vector2((float)state.MouseX, (float)state.MouseY));
    fx = tilePos.X; fy = tilePos.Y;
    // FreeSO: the nearest vertex (Math.Round)
    x = (int)std::lround(tilePos.X);
    y = (int)std::lround(tilePos.Y);
}

void UITerrainTool::MouseDown(LotControlState& state) {
    if (Drawing) return;
    if (DesktopGrass()) {
        Drawing = true;
        GrassInitialPulse = true;
        GrassHeldX = GrassHeldY = -1;
        return;
    }
    if (DesktopLevel()) {
        LastFailReason = 0;
        if (Session->World()->State.Level() != 1) {
            LastFailReason = int(Model::VMDesktopLevelError::GroundFloorOnly);
            PlayTerrainError();
            return;
        }
        LevelStart = LevelEnd = PickLevelPoint(state);
        LastCurX = state.MouseX;
        LastCurY = state.MouseY;
        Drawing = LevelStart.has_value();
        return;
    }
    int x, y; float fx, fy;
    Cursor(state, x, y, fx, fy);
    auto arch = Session->Context()->Architecture();
    auto& terrain = *arch->Terrain;
    if (ToolMode != Mode::Grass && (y >= terrain.Height || x >= terrain.Width || x < 0 || y < 0)) return;
    Drawing = true;
    StartX = x; StartY = y;
    HeldFrames = 0;
    if (LiveElevation()) {
        NextElevationStep = *DesktopClock + 400 - state.TerrainPressDelayMs;
        ElevationRevision.reset();
        LastPlaced = false;
        LastCost = 0;
        _WasDisallowed = false;
        ApplyElevation(state, x, y);
        return;
    }
    _SoundSteps = 0;
    // FIX(sims) SND: FreeSO UIGrassPaint: BuildDragToolDown; TS1's level tool has its own mouse-down event (raise /
    // lower sound each step in Update: ui_terrain_raise / ui_terrain_lower)
    if (ToolMode == Mode::Grass) PlayUISound(UISounds::BuildDragToolDown);
    else if (ToolMode == Mode::Level) PlayUISound(UISounds::TerrainLevelMouseDown);
    if (ToolMode != Mode::Grass) StartTerrainHeight = terrain.Heights[(size_t)(y * terrain.Width + x)];
    GrassCommands.clear();
    LastCurX = LastCurY = -9999;
}

void UITerrainTool::MouseUp(LotControlState& state) {
    (void)state;
    if (DesktopGrass()) {
        Drawing = false;
        return;
    }
    auto arch = Session->Context()->Architecture();
    if (LiveElevation()) {
        if (!Drawing) {
            LastPlaced = false;
            LastCost = LastFailReason = 0;
        }
        Drawing = false;
        ElevationRevision.reset();
        return;
    }
    arch->Commands.clear();
    std::vector<VMArchitectureCommand> cmds = Commands;
    if (ToolMode == Mode::Grass) { cmds.clear(); for (auto& kv : GrassCommands) cmds.push_back(kv.second); }
    int cost = 0;
    arch->LastFailReason = 0;
    const auto before = arch->CommittedRevision();
    const bool attempted = Drawing && !cmds.empty();
    const bool upstairsLevel = DesktopLevel() && Session->World()->State.Level() != 1;
    const bool ran = attempted && !upstairsLevel && Session->RunArchitecture(cmds, cost);
    LastPlaced = ran;
    LastFailReason = arch->LastFailReason;
    if (DesktopLevel()) {
        MarkerX0 = MarkerY0 = MarkerX1 = MarkerY1 = -1;
        LastPlaced = arch->CommittedRevision() != before;
        if (attempted) {
            if (upstairsLevel) LastFailReason = int(Model::VMDesktopLevelError::Obstructed);
            if (LastFailReason == 0 && !Session->CanAfford(cost) && !ran)
                LastFailReason = int(Model::VMDesktopLevelError::InsufficientFunds);
            if (LastFailReason != 0) PlayTerrainError();
            else if (ran) PlayUISound(UISounds::TerrainLevel);
        }
    } else if (Drawing) {
        if (ToolMode == Mode::Level) PlayUISound(UISounds::TerrainLevelMouseUp);
        else if (ToolMode == Mode::Grass) PlayUISound(LastPlaced ? UISounds::BuildDragToolPlace : UISounds::BuildDragToolUp);
    }
    LastCost = cost;
    LevelStart.reset();
    LevelEnd.reset();
    Commands.clear();
    GrassCommands.clear();
    arch->SignalTerrainRedraw();
    arch->SignalRedraw();
    Drawing = false;
}

void UITerrainTool::Release() {
    // End input for this gesture and remove any preview.
    Drawing=false; Commands.clear(); GrassCommands.clear(); HeldFrames=0; _SoundSteps=0;
    LastCurX=LastCurY=-9999; _WasDisallowed=false; LastPlaced=false; LastCost=0;
    MarkerX0=MarkerY0=MarkerX1=MarkerY1=-1; MarkerError=false;
    ElevationRevision.reset();
    LevelStart.reset();
    LevelEnd.reset();
    if (DesktopLevel()) {
        if (auto* terrain = Session->Blueprint->Terrain.get()) terrain->SetBuildSelection({});
    }
    auto arch = Session->Context()->Architecture();
    arch->Commands.clear();
    arch->SignalTerrainRedraw();
    arch->SignalRedraw();
}

void UITerrainTool::Update(LotControlState& state, bool scrolled) {
    (void)scrolled;
    auto arch = Session->Context()->Architecture();
    if (DesktopGrass()) {
        const auto tile = Utils::PickOriginalWallTile(Session->World()->State, *Session->Blueprint,
            {state.MouseX, state.MouseY}, 1);
        const bool inside = tile && tile->X > 0 && tile->Y > 0 &&
            tile->X < arch->Width - 1 && tile->Y < arch->Height - 1;
        MarkerX0 = inside ? tile->X : -1;
        MarkerY0 = inside ? tile->Y : -1;
        MarkerX1 = inside ? tile->X + 1 : -1;
        MarkerY1 = inside ? tile->Y + 1 : -1;
        state.Tooltip.clear();
        state.TooltipError = false;
        if (Drawing && state.PointerHeld) {
            if (inside) {
                const int delta = state.CtrlDown ? -50 : (GrassCtrlUsed ? 50 : 10);
                // Separate the paint pulses from rendering. A short click on
                // the DVD delivered three pulses, followed by roughly one
                // pulse per 5 ms while held in the reference session.
                constexpr double repeatMs = 5;
                const double now = *DesktopClock;
                int pulses = 0;
                if (GrassHeldX != tile->X || GrassHeldY != tile->Y || GrassHeldDelta != delta) {
                    pulses = GrassInitialPulse ? 3 : 1;
                    GrassHeldX = tile->X;
                    GrassHeldY = tile->Y;
                    GrassHeldDelta = delta;
                    const double pressDelay = GrassInitialPulse ? state.TerrainPressDelayMs : 0;
                    pulses = int(std::min(26.0, pulses + std::floor(pressDelay / repeatMs)));
                    NextGrassRepeat = now + repeatMs - std::fmod(pressDelay, repeatMs);
                } else if (now >= NextGrassRepeat) {
                    const double due = 1 + std::floor((now - NextGrassRepeat) / repeatMs);
                    NextGrassRepeat += due * repeatMs;
                    // No more than 26 pulses can alter an 8-bit grass value.
                    pulses = int(std::min(26.0, due));
                }
                if (pulses) Session->PaintDesktopGrass(tile->X, tile->Y, pulses * delta);
            } else {
                GrassHeldX = GrassHeldY = -1;
                PlayTerrainError();
            }
            GrassInitialPulse = false;
        }
        return;
    }
    auto& terrain = *arch->Terrain;
    int x, y; float fx, fy;
    Cursor(state, x, y, fx, fy);
    bool changed = false;

    if (LiveElevation()) {
        MarkerX0 = MarkerX1 = x;
        MarkerY0 = MarkerY1 = y;
        if (Drawing && state.PointerHeld && *DesktopClock >= NextElevationStep &&
            x >= 0 && y >= 0 && x < arch->Width && y < arch->Height) {
            NextElevationStep = *DesktopClock + 100;
            ApplyElevation(state, x, y);
        }
        return;
    }
    if (DesktopLevel()) {
        if (UpdateDesktopLevel(state)) arch->SignalRedraw();
        return;
    }
    if (ToolMode == Mode::Grass) {
        // FreeSO UIGrassPaint: each tile the stylus crosses gets greener (Shift: browner)
        int tx = (int)std::floor(fx), ty = (int)std::floor(fy);
        MarkerX0 = tx; MarkerY0 = ty; MarkerX1 = tx + 1; MarkerY1 = ty + 1;
        if (Drawing && (tx != LastCurX || ty != LastCurY) && tx >= 0 && ty >= 0 && tx < terrain.Width && ty < terrain.Height) {
            auto key = std::make_pair(tx, ty);
            VMArchitectureCommand cmd;
            auto it = GrassCommands.find(key);
            if (it != GrassCommands.end()) cmd = it->second;
            else { cmd.Type = VMArchitectureCommandType::GRASS_DOT; cmd.x = tx; cmd.y = ty; cmd.pattern = 0; cmd.level = 1; }
            int mod = state.ShiftDown ? 128 : -128;
            cmd.pattern = (uint16_t)(int16_t)std::min(255, std::max(-255, (int)(int16_t)cmd.pattern + mod));
            GrassCommands[key] = cmd;
            LastCurX = tx; LastCurY = ty;
            changed = true;
        }
        auto& cmds = arch->Commands;
        cmds.clear();
        for (auto& kv : GrassCommands) cmds.push_back(kv.second);
    } else {
        int sx = Drawing ? StartX : x, sy = Drawing ? StartY : y;
        int smallX = std::min(sx, x), smallY = std::min(sy, y), bigX = std::max(sx, x), bigY = std::max(sy, y);
        if (ToolMode == Mode::Level && !Drawing) { smallX = bigX = x; smallY = bigY = y; }
        MarkerX0 = smallX; MarkerY0 = smallY; MarkerX1 = bigX; MarkerY1 = bigY;
        std::vector<VMArchitectureCommand> next;
        if (Drawing) {
            HeldFrames++;
            VMArchitectureCommand cmd;
            cmd.level = 1;
            if (ToolMode == Mode::Level) {
                // FreeSO UITerrainFlatten: the dragged rectangle takes the height of the vertex it started at
                if (smallX != bigX || smallY != bigY) {
                    cmd.Type = VMArchitectureCommandType::TERRAIN_FLATTEN;
                    cmd.x = smallX; cmd.y = smallY; cmd.x2 = bigX - smallX; cmd.y2 = bigY - smallY;
                    cmd.style = (uint16_t)StartTerrainHeight;
                    cmd.pattern = uint16_t(state.CtrlDown ? Model::VMTerrainSlope::PortableSmooth
                                                          : Model::VMTerrainSlope::Standard);
                    next.push_back(cmd);
                }
            } else {
                const int steps = std::min(20, 1 + HeldFrames / HoldFrames);
                bool lower = (ToolMode == Mode::Lower) != state.ShiftDown;
                // FIX(sims) SND: TS1 ui_terrain_raise / ui_terrain_lower (bank track ui_terrain_rand) for every step
                if (steps > _SoundSteps) { _SoundSteps = steps; PlayUISound(lower ? UISounds::TerrainLower : UISounds::TerrainRaise); }
                int16_t ref = lower ? INT16_MAX : INT16_MIN;
                for (int vy = smallY; vy <= bigY; vy++) for (int vx = smallX; vx <= bigX; vx++) {
                    if (vx < 0 || vy < 0 || vx >= terrain.Width || vy >= terrain.Height) continue;
                    auto h = terrain.Heights[(size_t)(vy * terrain.Width + vx)];
                    ref = lower ? std::min(ref, h) : std::max(ref, h);
                }
                if (ref != INT16_MAX && ref != INT16_MIN) {
                    const int ceiling = Session->VM()->TS1 ? 64 : 255;
                    const int stepUnits = Session->VM()->TS1 ? 1 : 2;
                    const int nh = std::clamp(ref + (lower ? -1 : 1) * std::min(steps, ceiling) * stepUnits * 10,
                        0, ceiling * 10);
                    cmd.Type = (smallX == bigX && smallY == bigY) ? VMArchitectureCommandType::TERRAIN_RAISE : VMArchitectureCommandType::TERRAIN_FLATTEN;
                    cmd.x = smallX; cmd.y = smallY; cmd.x2 = bigX - smallX; cmd.y2 = bigY - smallY;
                    cmd.style = (uint16_t)nh;
                    cmd.pattern = 0;
                    next.push_back(cmd);
                }
            }
        }
        if (next.size() != Commands.size() || (!next.empty() && !(next[0].Type == Commands[0].Type && next[0].x == Commands[0].x &&
            next[0].y == Commands[0].y && next[0].x2 == Commands[0].x2 && next[0].y2 == Commands[0].y2 && next[0].style == Commands[0].style))) {
            Commands = next;
            changed = true;
        }
        auto& cmds = arch->Commands;
        cmds.clear();
        for (auto& c : Commands) cmds.push_back(c);
    }
    if (changed) arch->SignalRedraw();

    state.Tooltip.clear();
    state.TooltipError = false;
    MarkerError = false;
    if (!arch->Commands.empty()) {
        auto cost = arch->LastTestCost;
        if (cost != 0) {
            state.TooltipError = !Session->CanAfford(cost);
            state.Tooltip = (cost < 0) ? ("-" + UIUCP::Money(-cost)) : UIUCP::Money(cost);
        } else if (arch->LastFailReason != 0) MarkerError = true;
        if (state.TooltipError) MarkerError = true;
    }
    // FIX(sims) SND: FreeSO plays Error while the change is unaffordable / blocked (every frame); once when it becomes so
    bool disallowed = state.TooltipError || MarkerError;
    if (Drawing && disallowed && !_WasDisallowed) PlayUISound(UISounds::Error);
    _WasDisallowed = disallowed;
}

}
