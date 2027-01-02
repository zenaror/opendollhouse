/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <SDL.h>
#include <array>

namespace odh::vita {
// D-pad commands fire on press. A matching release only clears the
// controller latch. Process it without handing the App back to the host.
class ZoomRelease {
    using Buttons = std::array<bool, SDL_CONTROLLER_BUTTON_MAX>;
    SDL_JoystickID pad;
    Buttons& held;
    bool prefix = true;

    static int SDLCALL Filter(void* data, SDL_Event* event) {
        auto& state = *static_cast<ZoomRelease*>(data);
        if (!state.prefix) return 1;
        // SDL may also queue the raw joystick release. Leave it in place.
        if (event->type == SDL_JOYBUTTONUP && event->jbutton.which == state.pad) return 1;
        state.prefix = false;
        if (event->type != SDL_CONTROLLERBUTTONUP || event->cbutton.which != state.pad)
            return 1;
        const auto b = event->cbutton.button;
        if ((b != SDL_CONTROLLER_BUTTON_DPAD_UP && b != SDL_CONTROLLER_BUTTON_DPAD_DOWN)
            || !state.held[b]) return 1;
        state.held[b] = false;
        return 0;
    }

    ZoomRelease(SDL_JoystickID id, Buttons& buttons) : pad(id), held(buttons) {}
public:
    static void Consume(SDL_JoystickID pad, Buttons& held) {
        if (pad < 0 || (!held[SDL_CONTROLLER_BUTTON_DPAD_UP] && !held[SDL_CONTROLLER_BUTTON_DPAD_DOWN])
            || !SDL_HasEvent(SDL_CONTROLLERBUTTONUP)) return;
        ZoomRelease state(pad, held);
        SDL_FilterEvents(Filter, &state);
    }
};
}
