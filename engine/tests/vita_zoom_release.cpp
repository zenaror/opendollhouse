/* SPDX-License-Identifier: MPL-2.0 */
// c++ -std=c++17 vita_zoom_release.cpp $(sdl2-config --cflags --libs)
#include "../platform/vita/VitaZoomRelease.h"
#include <cstdlib>
#include <vector>
static void check(bool ok) { if (!ok) std::abort(); }

int main() {
    check(SDL_Init(SDL_INIT_EVENTS) == 0);
    constexpr auto up = SDL_CONTROLLER_BUTTON_DPAD_UP;
    constexpr auto down = SDL_CONTROLLER_BUTTON_DPAD_DOWN;
    auto button = [](int pad, Uint8 b, Uint32 type = SDL_CONTROLLERBUTTONUP) {
        SDL_Event e{};
        e.type = type;
        e.cbutton.which = pad;
        e.cbutton.button = b;
        return e;
    };
    constexpr auto live = SDL_CONTROLLER_BUTTON_A;
    for (auto b : {up, down, live}) {
        auto run = [&](std::vector<SDL_Event> queue, int consume, bool held = true, bool zoomEnabled = true, bool liveEnabled = true) {
            std::array<bool, SDL_CONTROLLER_BUTTON_MAX> buttons{};
            buttons[b] = held;
            buttons[SDL_CONTROLLER_BUTTON_BACK] = true;
            for (auto& e : queue) check(SDL_PushEvent(&e) == 1);
            odh::vita::ZoomRelease::Consume(4, buttons, zoomEnabled, liveEnabled);
            check(buttons[b] == (held && consume < 0));
            check(buttons[SDL_CONTROLLER_BUTTON_BACK]);
            if (consume >= 0) queue.erase(queue.begin() + consume);
            SDL_Event got{};
            for (const auto& e : queue) {
                check(SDL_PeepEvents(&got, 1, SDL_GETEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT) == 1);
                check(got.type == e.type && got.cbutton.which == e.cbutton.which &&
                      got.cbutton.button == e.cbutton.button);
            }
            check(!SDL_HasEvents(SDL_FIRSTEVENT, SDL_LASTEVENT));
        };
        auto release = button(4,b);
        auto press = button(4,b,SDL_CONTROLLERBUTTONDOWN);
        run({release}, 0);
        run({release}, -1, true, false, false);
        run({release}, b == live ? -1 : 0, true, true, false);
        run({release}, b == live ? 0 : -1, true, false, true);
        run({button(4,SDL_CONTROLLER_BUTTON_B), release}, -1);
        run({button(4,SDL_CONTROLLER_BUTTON_X), release}, -1);
        run({button(4,SDL_CONTROLLER_BUTTON_Y), release}, -1);
        run({button(4,b,SDL_JOYBUTTONUP), release, press}, 1);
        run({release, press, release}, 0);
        run({release}, -1, false);
        run({press, release}, -1);
        run({button(3,b), release}, -1);
        run({button(4,SDL_CONTROLLER_BUTTON_BACK), release}, -1);
        run({button(4,255), release}, -1);
        run({button(4,b,SDL_WINDOWEVENT), release}, -1);
        run({button(4,b,SDL_FINGERDOWN), release}, -1);
    }
    SDL_Quit();
}
