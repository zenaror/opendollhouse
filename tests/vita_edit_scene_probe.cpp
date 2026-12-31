// SPDX-License-Identifier: MPL-2.0
// Run via vita_edit_scene_equivalence.py with a disposable Casa 69 profile.
#include "app/WorldPicking.h"
#include "app/buy/UICatalog.h"
#include "world/World.h"
#include "world/PortableScene.h"
#define main odh_state_hash_original_main
#include "vita_pc_state_hash.cpp"
#undef main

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
