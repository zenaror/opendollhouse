/* SPDX-License-Identifier: MPL-2.0 */
#include "SdlPortableInput.h"
#include "app/front/FrontEnd.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "files/FilePool.h"
#include "files/formats/iff/IffRawFile.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>

namespace fs = std::filesystem;
using simapp::AppInput;
using simapp::Canvas;
using simapp::front::FrontEnd;
using namespace odh::desktop;

static void Check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

static void Write(const fs::path& path, std::string_view bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << bytes;
    Check(bool(out), "write fixture file");
}

static std::map<std::string, std::string> Snapshot(const fs::path& root) {
    std::map<std::string, std::string> files;
    for (const auto& file : fs::recursive_directory_iterator(root)) {
        if (!file.is_regular_file()) continue;
        std::ifstream in(file.path(), std::ios::binary);
        Check(bool(in), "read fixture file");
        files[file.path().lexically_relative(root).generic_string()] = {std::istreambuf_iterator<char>(in), {}};
    }
    return files;
}

enum class Answer { Restore, Quit, NoBackupSlot };

static void CheckRecovery(const fs::path& root, SDL_Window* window, SDL_Renderer* renderer,
                          PortableInputProfile profile, Answer answer, bool desktop) {
    const auto install = root / "installation";
    const auto saves = root / "profile";
    Write(install / "UserData/Houses/record.txt", "original house");
    FSO::Files::Formats::IFF::IffRawFile neighborhood;
    neighborhood.Set("NBRS", 1, {0, 0, 0, 0, 0x49, 0, 0, 0, 'S', 'R', 'B', 'N', 0, 0, 0, 0});
    Check(neighborhood.Save((install / "UserData/Neighborhood.iff").string()), "write recovery template");
    Write(saves / "UserData/Neighborhood.iff", "damaged player data");
    Write(saves / "UserData/Houses/record.txt", "player house");
    Write(saves / "UserData/sims_setup.txt", "previously set up\n");
    Write(saves / "UserData.damaged/marker.txt", "untouched older backup");
    if (answer == Answer::NoBackupSlot) {
        for (int slot = 2; slot <= 100; ++slot)
            Write(saves / ("UserData.damaged" + std::to_string(slot)) / "marker.txt", "earlier backup");
    }
    const auto original = Snapshot(install);
    const auto previous = Snapshot(saves);

    FrontEnd front;
    FrontEnd::Config config;
    config.DataRoot = install.string();
    config.SaveRoot = saves.string();
    config.CacheDir = (root / "cache").string();
    config.SkipIntro = true;
    config.Desktop = desktop;
    config.PortableControls = profile != PortableInputProfile::Disabled;
    front.BootContent = [&](std::string&) {
        auto* content = FSO::Content::Content::Get();
        content->SimsCompleteDir = config.DataRoot;
        content->Neighborhood = std::make_unique<FSO::Content::TS1::TS1NeighborhoodProvider>(content, false);
        return true;
    };
    Check(front.Init(config), "init frontend");
    front.LoadBootLabels();
    front.FinishBootNow();
    Check(front.CurrentState() == FrontEnd::State::Error, "one damaged neighborhood must reach boot error");
    Canvas canvas(desktop ? 800 : 400, desktop ? 600 : 240);
    Canvas touchCanvas(320, 240);
    auto frame = [&](const AppInput& input = {}) {
        front.Frame(input, 16, canvas, desktop ? canvas : touchCanvas);
    };
    frame();
    int rx = 0, ry = 0, qx = 0, qy = 0;
    if (!config.PortableControls) {
        Check(!front.ScriptButtonPos("restore", rx, ry), "PC retains its keyboard recovery prompt");
        AppInput accept;
        accept.Down = simapp::BTN_A;
        frame(accept);
    } else {
        Check(front.ScriptButtonPos("restore", rx, ry) && front.ScriptButtonPos("quit", qx, qy),
              "boot recovery must paint distinct restore and quit controls");
        Check(rx != qx, "recovery buttons overlap");
        int device = -1;
        if (profile == PortableInputProfile::Switch) {
            device = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
                SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0);
            Check(device >= 0, SDL_GetError());
        }
        struct DetachController {
            int Index;
            ~DetachController() { if (Index >= 0) SDL_JoystickDetachVirtual(Index); }
        } detach{device};
        SdlPortableInput native(window, renderer, 800, 600, profile, device >= 0);
        InputSequence queue;
        AppInput state;
        native.InitialState(state);
        auto send = [&](const SDL_Event& event) {
            queue.BeginPoll();
            native.Handle(event, state, queue, true, false, false, front.PortableReadingArea());
            while (queue.Pending()) frame(queue.Next().Input);
        };
        auto touch = [&](Uint32 type, SDL_FingerID id, int x, int y) {
            SDL_Event event{};
            event.type = type;
            event.tfinger.windowID = SDL_GetWindowID(window);
            event.tfinger.fingerId = id;
            event.tfinger.x = (x + .5f) / canvas.Width;
            event.tfinger.y = (y + .5f) / canvas.Height;
            send(event);
        };
        touch(SDL_FINGERDOWN, 1, 0, 0);
        touch(SDL_FINGERUP, 1, rx, ry);
        touch(SDL_FINGERDOWN, 2, rx, ry);
        Check(Snapshot(saves) == previous, "press or release outside its own capture changed saves");
        touch(SDL_FINGERUP, 2, qx, qy);
        touch(SDL_FINGERDOWN, 3, rx, ry);
        SDL_Event lifecycle{};
        lifecycle.type = SDL_APP_WILLENTERBACKGROUND;
        send(lifecycle);
        lifecycle.type = SDL_APP_DIDENTERFOREGROUND;
        send(lifecycle);
        touch(SDL_FINGERUP, 3, rx, ry);
        Check(Snapshot(saves) == previous && !front.QuitRequested, "abandoned recovery gesture changed saves or quit");

        if (device >= 0) {
            Check(native.HasController(), "Switch recovery did not open the controller");
            native.Frame(0, state, queue, true);
            while (queue.Pending()) frame(queue.Next().Input);
            SDL_Event motion{};
            motion.type = SDL_MOUSEMOTION;
            motion.motion.windowID = SDL_GetWindowID(window);
            motion.motion.x = rx;
            motion.motion.y = ry;
            send(motion);
            SDL_Event axis{};
            axis.type = SDL_CONTROLLERAXISMOTION;
            axis.caxis.which = native.ControllerId();
            axis.caxis.axis = SDL_CONTROLLER_AXIS_TRIGGERRIGHT;
            axis.caxis.value = 32767;
            send(axis);
            Check(Snapshot(saves) == previous, "controller press restored before release");
            axis.caxis.value = 0;
            send(axis);
        } else {
            const bool quit = answer == Answer::Quit;
            touch(SDL_FINGERDOWN, 4, quit ? qx : rx, quit ? qy : ry);
            touch(SDL_FINGERUP, 4, quit ? qx : rx, quit ? qy : ry);
        }
    }

    if (answer == Answer::Restore) {
        Check(front.CurrentState() == FrontEnd::State::Loading, "explicit recovery did not queue reload");
        frame(); // Reopen the save before the map requests commercial art.
        Check(front.Model().Current == 0 && FSO::Content::Content::Get()->Neighborhood->MainResource,
              "restored neighborhood could not be reopened");
        std::map<std::string, std::string> damaged;
        for (const auto& [name, content] : previous) {
            constexpr std::string_view prefix = "UserData/";
            if (name.compare(0, prefix.size(), prefix) == 0) damaged.emplace(name.substr(prefix.size()), content);
        }
        Check(Snapshot(saves / "UserData.damaged2") == damaged, "recovery failed to preserve the displaced profile");
        Check(Snapshot(saves / "UserData").at("Neighborhood.iff") == original.at("UserData/Neighborhood.iff"),
              "wrong neighborhood was restored");
        Check(Snapshot(saves).at("UserData.damaged/marker.txt") == previous.at("UserData.damaged/marker.txt"),
              "existing backup was changed");
    } else {
        Check(Snapshot(saves) == previous, "quitting or lacking a backup slot modified the save tree");
        if (answer == Answer::Quit) Check(front.QuitRequested, "touch could not leave the failed startup");
        else Check(front.CurrentState() == FrontEnd::State::Error && !front.QuitRequested &&
                   !front.ScriptButtonPos("restore", rx, ry) && front.ScriptButtonPos("quit", qx, qy),
                   "backup refusal did not leave a usable error dialog");
    }
    Check(Snapshot(install) == original, "recovery wrote into the installation");
}

int main() try {
    SDL_SetMainReady();
    Check(SDL_setenv("SDL_VIDEODRIVER", "dummy", 0) == 0, "set SDL video driver");
    Check(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) == 0, SDL_GetError());
    struct SdlScope { ~SdlScope() { SDL_Quit(); } } sdl;
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        SDL_CreateWindow("Boot recovery", 0, 0, 800, 600, SDL_WINDOW_HIDDEN), SDL_DestroyWindow);
    Check(bool(window), SDL_GetError());
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer(
        SDL_CreateRenderer(window.get(), -1, SDL_RENDERER_SOFTWARE), SDL_DestroyRenderer);
    Check(bool(renderer), SDL_GetError());
    const auto path = fs::temp_directory_path() / ("odh-sdl-recovery-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    Check(fs::create_directory(path), "create isolated recovery fixture");
    struct RemoveFixture {
        fs::path Path;
        ~RemoveFixture() {
            FSO::Files::FilePool::CloseAll();
            std::error_code ec;
            fs::remove_all(Path, ec);
        }
    } cleanup{path};

    const auto run = [&](const char* name, PortableInputProfile profile, Answer answer, bool desktop = true) {
        CheckRecovery(path / name, window.get(), renderer.get(), profile, answer, desktop);
        std::cout << "PASS " << name << '\n';
    };
    run("PC-keyboard-restore", PortableInputProfile::Disabled, Answer::Restore);
    run("New-3DS-confirm-restore", PortableInputProfile::Disabled, Answer::Restore, false);
    run("Android-touch-restore", PortableInputProfile::Android, Answer::Restore);
    run("Android-touch-quit", PortableInputProfile::Android, Answer::Quit);
    run("Android-no-backup-slot", PortableInputProfile::Android, Answer::NoBackupSlot);
    run("Switch-pointer-restore", PortableInputProfile::Switch, Answer::Restore);
    run("Vita-front-touch-restore", PortableInputProfile::Vita, Answer::Restore);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
