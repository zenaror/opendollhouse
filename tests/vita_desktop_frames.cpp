// SPDX-License-Identifier: MPL-2.0
// Desktop reference for the lot, rotation and zoom path. Run with a disposable save.
#include "world/World.h"
#include "world/PortableScene.h"
#include "world/model/Blueprint.h"
#define main odh_state_hash_original_main
#include "vita_pc_state_hash.cpp"
#undef main

#include <iostream>

#if defined(ODH_TEST_PORTABLE_PICK_BOUNDS)
#include "app/WorldPicking.h"
#include "world/components/ObjectComponent.h"

// A hot renderer bypasses the header test. Invalidate before each candidate
// query, then ask the full pixel picker for the same point in the same tick.
static void CheckPickBounds(FSO::LotView::World& world) {
    Check(world.State.BuildMode() == 0, "pick test requires Live mode");
    for (int y = 0; y < 540; y += 27) {
        for (int x = 0; x < 960; x += 24) {
            for (int radius : {0, 3}) {
                for (auto* object : world.GetBlueprint()->Objects)
                    if (object) object->OnZoomChanged(world.State);
                simapp::PortablePickBounds = true;
                auto bounded = simapp::PickObjectAt(world, nullptr, x, y, radius);
                simapp::PortablePickBounds = false;
                auto exact = simapp::PickObjectAt(world, nullptr, x, y, radius);
                Check(bounded.ObjectID == exact.ObjectID && bounded.IsAvatar == exact.IsAvatar &&
                      bounded.Depth == exact.Depth && bounded.Distance == exact.Distance,
                      "sprite header rejection changed the selected target");
            }
        }
    }
}
#endif

int main(int argc, char** argv) {
    try {
        Check(argc == 4, "expected data, disposable save, disposable cache");
        using namespace simapp;
        using FSO::SimAntics::VMContext;
        VMContext::DebugSeed = 123456;
        FSO::Common::TS1::NaturalPersonCRTStream().State = 0x12345678;
        App game;
        double clock = 0;
        App::Config options;
        options.Desktop = true;
        options.SkipIntro = true;
        options.LanguageCode = 14;
        options.DesktopLotWidth = 960;
        options.DesktopLotHeight = 540;
        options.DataRoot = argv[1];
        options.SaveRoot = argv[2];
        options.CacheDir = argv[3];
        options.NowMs = [&] { return clock; };
        Check(game.Init(options), "startup failed");
        game.Front()->Settings().Load(options.SaveRoot + "/sims_options.txt", true);
        game.Front()->FinishBootNow();
        game.Frame(AppInput(), 0);
        int x = 0, y = 0;
        Check(game.ScriptHousePos(69, x, y), "Casa 69 missing from the map");
        AppInput click;
        click.DesktopPointer = true;
        click.TouchX = x;
        click.TouchY = y;
        click.TouchDown = click.Touching = true;
        game.Frame(click, 0);
        click.TouchDown = click.Touching = false;
        click.TouchUp = true;
        game.Frame(click, 0);
        for (int i = 0; i < 240 && game.CurrentMode() != App::Mode::Live; ++i) game.Frame(AppInput(), 0);
        Check(game.Session() && game.Session()->HouseNumber == 69, "failed to enter Casa 69");
        auto& lot = *game.Session();
        Check(lot.CanEnterLive() && lot.CanEditLot() && lot.SelectedSim(), "missing playable household");
        for (int i = 0; i < 20 && !lot.Dialogs.empty(); ++i) {
            lot.RespondDialog(0, "");
            game.Frame(AppInput(), 0);
        }
        Check(lot.Dialogs.empty(), "a dialog blocks the start");
        auto& world = *lot.World();
        lot.SetWallsMode(2);
        world.State.CenterTile(st::Vector2(20.5f, 19.f));
        lot.Draw();

        world.State.Rotation(static_cast<FSO::LotView::WorldRotation>(3));
        world.State.Zoom(static_cast<FSO::LotView::WorldZoom>(2));
        lot.Draw();
        int tick = 0;
        for (int direction : {0, 1, -1, -1, 1, 1, -1, 2, 2, 2, 2}) {
            if (direction == 2) lot.Rotate(1, st::Point(960, 440));
            else if (direction) lot.Zoom(direction, st::Point(960, 440));
#if defined(ODH_TEST_PORTABLE_PICK_BOUNDS)
            CheckPickBounds(world);
#endif
            for (int i = 0; i < 4; ++i) {
                lot.Update(1, true);
                lot.Draw();
                auto& frame = lot.LastFrame();
                Check(!frame.Color.empty(), "no pixels");
                Hash h;
                h.Bytes(frame.Color.data(), frame.Color.size() * sizeof(uint32_t));
                std::cout << "[desktop] " << ++tick << ' ' << std::hex << StateHash(*lot.VM())
                          << ' ' << h.Value << std::dec << '\n';
            }
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
