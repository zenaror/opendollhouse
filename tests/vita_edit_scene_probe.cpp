// SPDX-License-Identifier: MPL-2.0
// Run via vita_edit_scene_equivalence.py with a disposable Casa 69 profile.
#include "app/WorldPicking.h"
#include "app/buy/UICatalog.h"
#include "world/World.h"
#include "world/PortableScene.h"
#define main odh_state_hash_original_main
#include "vita_pc_state_hash.cpp"
#undef main

#include "app/buy/UIObjectHolder.h"
#include <cmath>
#include <set>

// Exercise the actual input path after moving the camera. Find an editable
// object on this installation rather than depending on a saved object ID.
static void CheckPickup(simapp::App& game, bool packet) {
    using namespace simapp;
    auto& lot = *game.Session();
    auto& world = *lot.World();
    auto& held = game.Lot()->Holder->Holding;
    world.State.Zoom(static_cast<FSO::LotView::WorldZoom>(2));
    world.State.CenterTile(st::Vector2(20.5f, 19.f));
    AppInput idle;
    idle.DesktopPointer = true;
    idle.TouchX = 480;
    idle.TouchY = 220;
    auto buy = idle;
    buy.DesktopAction = DesktopCommand::Buy;
    game.Frame(buy, 0);
    game.Frame(idle, 0);
    // Restricted ticks during Buy can still open queued expansion notices.
    // Settle those before measuring the camera, never during the gesture.
    for (int i = 0; i < 24; ++i) {
        if (!lot.Dialogs.empty()) lot.RespondDialog(0, "");
        game.Frame(idle, 1000.0 / 30);
    }
    Check(lot.Dialogs.empty() && !game.DrawnFrame().modal, "dialog before pan");
    const auto tick = lot.VM()->Context->Clock->Ticks;
    const auto budget = lot.Budget();
    Hash trace;
    auto step = [&](const AppInput& input) {
        game.Frame(input, 1000.0 / 30);
        Check(!game.DrawnFrame().modal, "modal during edit gesture");
        Check(game.DrawnFrame().lot_mode == int(LotScreen::Mode::Buy), "left Buy");
        Check(bool(world.PortableFrame()) == packet, "unexpected renderer during edit");
        Check(lot.VM()->Context->Clock->Ticks == tick && lot.Budget() == budget,
              "edit advanced the clock or changed the budget");
        auto center = world.State.CenterTile();
        trace.Add(center.X);
        trace.Add(center.Y);
        trace.Add(StateHash(*lot.VM()));
        trace.Add(held ? held->MoveTarget : 0);
        if (held) {
            trace.Add(held->TilePos.X);
            trace.Add(held->TilePos.Y);
        }
    };
    auto pan = [&](float x) {
        auto pad = idle;
        pad.CircleX = x;
        for (int i = 0; i < 12; ++i) step(pad);
        step(idle);
    };
    auto origin = world.State.CenterTile();
    pan(.75f);
    Check(std::abs(world.State.CenterTile().X - origin.X) > .5f, "camera did not move");
    std::set<int> tried;
    int picked = 0;
    for (int y = 160; y <= 360 && !picked; y += 8) {
        for (int x = 160; x <= 740 && !picked; x += 8) {
            auto hit = lot.PickDisplayObject(x, y);
            if (!hit.ObjectID || hit.IsAvatar || !tried.insert(hit.ObjectID).second) continue;
            auto* obj = lot.VM()->GetObjectById(hit.ObjectID);
            Check(obj != nullptr, "missing selection target");
            auto pos = obj->Position();
            const auto direction = obj->Direction();
            AppInput in = idle;
            in.TouchX = x;
            in.TouchY = y;
            step(in);
            in.TouchDown = in.Touching = true;
            step(in);
            in.TouchDown = in.Touching = false;
            in.TouchUp = true;
            step(in);
            if (!held) continue;
            Check(held->MoveTarget == hit.ObjectID, "picked a different object");
            const auto from = held->TilePos;
            in.TouchUp = false;
            in.TouchX += 96;
            in.TouchY += 32;
            step(in);
            Check(held && (held->TilePos.X != from.X || held->TilePos.Y != from.Y),
                  "preview did not move");
            in.Down = BTN_B;
            in.TextCancel = in.DesktopEscape = true;
            step(in);
            Check(!held && lot.VM()->GetObjectById(hit.ObjectID) == obj, "cancel lost object");
            const auto end = obj->Position();
            Check(pos.x == end.x && pos.y == end.y && pos.Level == end.Level,
                  "cancel changed the original tile");
            step(idle);
            Check(obj->Direction() == direction && lot.PickDisplayObject(x, y).ObjectID == hit.ObjectID,
                  "cancel changed orientation or visibility");
            picked = hit.ObjectID;
        }
    }
    Check(picked != 0, "no movable object in Casa 69");
    pan(-.75f);
    auto end = world.State.CenterTile();
    Check(std::abs(end.X - origin.X) < .01f && std::abs(end.Y - origin.Y) < .01f,
          "camera did not return");
    std::cout << "[pickup] " << picked << ' ' << budget << ' ' << trace.Value << '\n';
}

int main(int argc, char** argv) {
    using namespace simapp;
    try {
        Check(argc == 5, "expected game, profile, cache and renderer");
        const bool edit = std::string(argv[4]) == "packet";
        Check(edit || std::string(argv[4]) == "software", "unknown renderer");
        PortableEditScene = edit;
        FSO::SimAntics::VMContext::DebugSeed = 123456;
        FSO::Common::TS1::NaturalPersonCRTStream().State = 0x12345678;
        App game;
        App::Config options;
        options.Desktop = options.SkipIntro = options.PortableControls = true;
        options.PortableGpuWorld = options.PortableSpriteGroups = true;
        options.DesktopLotWidth = 960;
        options.DesktopLotHeight = 540;
        options.DataRoot = argv[1];
        options.SaveRoot = argv[2];
        options.CacheDir = argv[3];
        options.LanguageCode = 14;
        options.NowMs = [] { return 0.; };
        if (edit) {
            options.PreparePortableLotResources = [&](LotSession&) {
                UICatalog::Get().Init(options.CacheDir);
            };
        }
        Check(game.Init(options), "startup failed");
        game.Front()->Settings().Load(options.SaveRoot + "/sims_options.txt", true);
        game.Front()->FinishBootNow();
        game.Frame(AppInput(), 0);
        AppInput click;
        click.DesktopPointer = true;
        Check(game.ScriptHousePos(69, click.TouchX, click.TouchY), "Casa 69 missing");
        click.TouchDown = click.Touching = true;
        game.Frame(click, 0);
        click.TouchDown = click.Touching = false;
        click.TouchUp = true;
        game.Frame(click, 0);
        for (int i = 0; i < 240 && game.CurrentMode() != App::Mode::Live; ++i)
            game.Frame(AppInput(), 0);
        Check(game.Session() && game.Session()->HouseNumber == 69, "failed to enter Casa 69");
        auto& lot = *game.Session();
        for (int i = 0; i < 20 && !lot.Dialogs.empty(); ++i) {
            lot.RespondDialog(0, "");
            game.Frame(AppInput(), 0);
        }
        Check(lot.Dialogs.empty() && lot.CanEditLot(), "cannot edit lot");
        Check(UICatalog::Get().Ready() == edit, "unexpected catalog load phase");
        lot.SetWallsMode(2);
        game.Speed = 0;
        auto& world = *lot.World();
        for (int angle = 0; angle < 4; ++angle) {
            for (int zoom : {1, 2, 3}) {
                world.State.Rotation(static_cast<FSO::LotView::WorldRotation>(angle));
                world.State.Zoom(static_cast<FSO::LotView::WorldZoom>(zoom));
                world.State.CenterTile(st::Vector2(20.5f, 19.f));
                using Mode = LotScreen::Mode;
                for (Mode mode : {Mode::Buy, Mode::Build, Mode::Live}) {
                    game.Lot()->SetMode(mode);
                    for (int pass = 0; pass < 2; ++pass) {
                        game.Frame(AppInput(), 0);
                        Check(game.DrawnFrame().lot_mode == int(mode), "wrong mode");
                        Check(bool(world.PortableFrame()) == (edit || mode == Mode::Live),
                              "wrong render path");
                    }
                    Hash hits;
                    int count = 0;
                    for (int y = 1; y < 540; y += 11) {
                        for (int x = 0; x < 960; x += 11) {
                            auto id = lot.PickDisplayObject(x, y).ObjectID;
                            hits.Add(id);
                            count += id != 0;
                        }
                    }
                    Check(count > 0, "empty selection grid");
                    std::cout << "[edit] " << angle << ' ' << zoom << ' ' << int(mode)
                              << ' ' << StateHash(*lot.VM()) << ' ' << hits.Value << ' ' << count << '\n';
                }
            }
        }
        CheckPickup(game, edit);
        auto& catalog = UICatalog::Get();
        Check(catalog.Ready(), "catalog not loaded");
        Hash entries;
        int count = 0;
        auto record = [&](const auto& items) {
            entries.Add(items.size());
            for (auto* item : items) {
                entries.Add(item->Key());
                entries.Add(item->Price);
                entries.Add(item->Name.size());
                entries.Bytes(item->Name.data(), item->Name.size());
                ++count;
            }
        };
        for (int i = 0; i < 8; ++i) {
            record(catalog.ByFunction(i, -1));
            record(catalog.ByRoom(i));
        }
        record(catalog.Wallpapers());
        Check(count > 0, "empty catalog");
        std::cout << "[catalog-test] " << entries.Value << ' ' << count << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
