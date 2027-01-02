/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <SDL.h>
#include <array>

namespace odh::vita {
// Zoom and Live commands fire on press. A matching release only clears the
// controller latch. Process it without handing the App back to the host.
class ZoomRelease {
    using Buttons = std::array<bool, SDL_CONTROLLER_BUTTON_MAX>;
    SDL_JoystickID pad;
    Buttons& held;
    bool zoom, live;
    bool prefix = true;

    static bool Eligible(Uint8 b, bool zoom, bool live) {
        return (zoom && (b == SDL_CONTROLLER_BUTTON_DPAD_UP || b == SDL_CONTROLLER_BUTTON_DPAD_DOWN))
            || (live && b == SDL_CONTROLLER_BUTTON_A);
    }

    static int SDLCALL Filter(void* data, SDL_Event* event) {
        auto& state = *static_cast<ZoomRelease*>(data);
        if (!state.prefix) return 1;
        // SDL may also queue the raw joystick release. Leave it in place.
        if (event->type == SDL_JOYBUTTONUP && event->jbutton.which == state.pad) return 1;
        state.prefix = false;
        if (event->type != SDL_CONTROLLERBUTTONUP || event->cbutton.which != state.pad)
            return 1;
        const auto b = event->cbutton.button;
        if (!Eligible(b, state.zoom, state.live) || !state.held[b]) return 1;
        state.held[b] = false;
        return 0;
    }

    ZoomRelease(SDL_JoystickID id, Buttons& buttons, bool zoom, bool live)
        : pad(id), held(buttons), zoom(zoom), live(live) {}
public:
    static void Consume(SDL_JoystickID pad, Buttons& held, bool zoom, bool live) {
        const bool pendingZoom = zoom && (held[SDL_CONTROLLER_BUTTON_DPAD_UP] || held[SDL_CONTROLLER_BUTTON_DPAD_DOWN]);
        const bool pendingLive = live && held[SDL_CONTROLLER_BUTTON_A];
        if (pad < 0 || (!pendingZoom && !pendingLive) || !SDL_HasEvent(SDL_CONTROLLERBUTTONUP)) return;
        ZoomRelease state(pad, held, zoom, live);
        SDL_FilterEvents(Filter, &state);
    }
};
}
