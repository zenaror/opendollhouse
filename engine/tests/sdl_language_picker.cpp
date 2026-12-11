/* SPDX-License-Identifier: MPL-2.0 */
#include "SdlPortableLanguage.h"
#include "app/front/CompactText.h"
#include "linux_text_renderer.hpp"
#include <algorithm>
#include <iostream>
#include <memory>
#include <stdexcept>

using namespace odh::desktop;

static void Check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

int main() try {
    SDL_SetMainReady();
    SDL_setenv("SDL_VIDEODRIVER", "dummy", 0);
    SdlPortableInput::Configure(PortableInputProfile::Switch);
    Check(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) == 0, SDL_GetError());
    struct Shutdown { ~Shutdown() { SDL_Quit(); } } shutdown;
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        SDL_CreateWindow("Language picker fixture", 0, 0, 800, 600, SDL_WINDOW_SHOWN), SDL_DestroyWindow);
    Check(bool(window), SDL_GetError());
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer(
        SDL_CreateRenderer(window.get(), -1, SDL_RENDERER_SOFTWARE), SDL_DestroyRenderer);
    Check(bool(renderer), SDL_GetError());
    const auto makeTexture = [&] {
        return std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)>(
            SDL_CreateTexture(renderer.get(), SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, 800, 600),
            SDL_DestroyTexture);
    };
    auto texture = makeTexture();
    Check(bool(texture), SDL_GetError());
    const auto id = SDL_GetWindowID(window.get());
    const auto enqueueKey = [&](SDL_Keycode key, Uint16 modifiers = 0, bool repeat = false, Uint32 foreign = 0) {
        SDL_Event event{};
        event.type = SDL_KEYDOWN;
        event.key.windowID = id + foreign;
        event.key.repeat = repeat;
        event.key.keysym.sym = key;
        event.key.keysym.mod = modifiers;
        Check(SDL_PushEvent(&event) == 1, "could not enqueue SDL key");
    };

    // Use the fallback renderer from the consoles, even when the test host has Pango.
    odh_host::set_text_overlay_backend(simapp::original::GameFontTextBackend());
    odh_host::LanguagePicker picker(14);
    const auto native = picker.draw(800, 600, false, true, {}, {}, true);
    const auto ascii = picker.draw(800, 600, true);
    for (size_t i = 0; i < odh_host::game_languages.size(); ++i) {
        const auto& language = odh_host::game_languages[i];
        const auto glyphs = simapp::front::CountUTF8Glyphs(language.name);
        Check(glyphs.visible > 0 && glyphs.missing == 0, "language name is missing glyphs before boot");
        const auto row = size_t(56 + i * 25) * 800;
        const bool matches = std::equal(native.pixels.begin() + row, native.pixels.begin() + row + 22 * 800,
                                        ascii.pixels.begin() + row);
        Check(matches == (std::string_view(language.name) == language.ascii_name), "language picker chose wrong row text");
    }

    SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
    enqueueKey(SDLK_UP);
    enqueueKey(SDLK_TAB);
    enqueueKey(SDLK_UP, 0, true);
    enqueueKey(SDLK_DOWN, 0, false, 1);
    enqueueKey(SDLK_TAB, KMOD_SHIFT);
    enqueueKey(SDLK_KP_ENTER);
    enqueueKey(SDLK_ESCAPE);
    for (const auto expected : {LanguageKey::Previous, LanguageKey::Next, LanguageKey::None,
                                LanguageKey::None, LanguageKey::Previous, LanguageKey::Confirm,
                                LanguageKey::Cancel}) {
        SDL_Event received{};
        Check(SDL_PeepEvents(&received, 1, SDL_GETEVENT, SDL_KEYDOWN, SDL_KEYDOWN) == 1 &&
              PickerKey(received, id) == expected, "external key differs from desktop picker mapping");
    }

    SDL_RaiseWindow(window.get());
    SDL_PumpEvents();
    if (SDL_GetKeyboardFocus() != window.get()) {
        std::cout << "Native labels and keyboard events verified; SDL has no focused display for the picker loop\n";
        return 0;
    }
    int recreations = 0;
    const auto resetTexture = [&] {
        ++recreations;
        texture = makeTexture();
        Check(bool(texture), SDL_GetError());
        return texture.get();
    };
    const int device = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
        SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0);
    Check(device >= 0, SDL_GetError());
    for (const auto profile : {PortableInputProfile::Switch, PortableInputProfile::Vita}) {
        SdlPortableInput portable(window.get(), renderer.get(), 800, 600, profile);
        auto* joystick = SDL_JoystickFromInstanceID(portable.ControllerId());
        Check(joystick != nullptr, "picker did not open the virtual controller");
        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
        SDL_Event reset{};
        reset.type = SDL_RENDER_DEVICE_RESET;
        Check(SDL_PushEvent(&reset) == 1, "could not enqueue device reset");
        reset.type = SDL_RENDER_TARGETS_RESET;
        Check(SDL_PushEvent(&reset) == 1, "could not enqueue targets reset");
        enqueueKey(SDLK_UP);
        enqueueKey(SDLK_TAB);
        enqueueKey(SDLK_UP, 0, true);
        enqueueKey(SDLK_DOWN, 0, false, 1);
        enqueueKey(SDLK_TAB, KMOD_SHIFT);
        enqueueKey(SDLK_KP_ENTER);
        SDL_Event quit{};
        quit.type = SDL_QUIT;
        Check(SDL_PushEvent(&quit) == 1, "could not enqueue the timeout escape");
        const int before = recreations;
        Check(ChoosePortableLanguage(window.get(), renderer.get(), texture.get(), portable, 800, 600, 14, false,
                                     resetTexture) == 13,
              "external keyboard did not choose the same locale as the desktop sequence");
        Check(recreations == before + 1, "the picker must recreate its texture exactly once per device reset");
        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
        enqueueKey(SDLK_ESCAPE);
        enqueueKey(SDLK_RETURN);
        Check(SDL_PushEvent(&quit) == 1, "could not enqueue the timeout escape");
        Check(!ChoosePortableLanguage(window.get(), renderer.get(), texture.get(), portable, 800, 600, 14, false,
                                      resetTexture) &&
              SDL_HasEvent(SDL_KEYDOWN), "Escape did not cancel before Enter");

        const auto controllerButton = [&](SDL_GameControllerButton button) {
            Check(SDL_JoystickSetVirtualButton(joystick, button, SDL_PRESSED) == 0, SDL_GetError());
            SDL_JoystickUpdate();
            Check(SDL_JoystickSetVirtualButton(joystick, button, SDL_RELEASED) == 0, SDL_GetError());
            SDL_JoystickUpdate();
        };
        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
        controllerButton(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
        controllerButton(profile == PortableInputProfile::Vita ? SDL_CONTROLLER_BUTTON_A : SDL_CONTROLLER_BUTTON_B);
        Check(SDL_PushEvent(&quit) == 1, "could not enqueue the timeout escape");
        Check(ChoosePortableLanguage(window.get(), renderer.get(), texture.get(), portable, 800, 600, 14, false,
                                     resetTexture) == 15, "controller could not select and confirm a language");

        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
        SDL_Event touch{};
        touch.type = SDL_FINGERDOWN;
        touch.tfinger.windowID = id;
        touch.tfinger.touchId = 0;
        touch.tfinger.fingerId = 1;
        touch.tfinger.x = 0.5f;
        touch.tfinger.y = (56 + 18 * 25 + 10) / 600.f;
        Check(SDL_PushEvent(&touch) == 1, "could not enqueue touch down");
        touch.type = SDL_FINGERUP;
        Check(SDL_PushEvent(&touch) == 1 && SDL_PushEvent(&quit) == 1, "could not enqueue touch up and timeout escape");
        Check(ChoosePortableLanguage(window.get(), renderer.get(), texture.get(), portable, 800, 600, 14, false,
                                     resetTexture) == 19, "touch could not select and confirm Thai");

        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
        touch.type = SDL_FINGERDOWN;
        Check(SDL_PushEvent(&touch) == 1, "could not enqueue a touch before losing focus");
        SDL_Event focus{};
        focus.type = SDL_WINDOWEVENT;
        focus.window.windowID = id;
        focus.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
        Check(SDL_PushEvent(&focus) == 1, "could not enqueue focus loss");
        focus.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
        Check(SDL_PushEvent(&focus) == 1, "could not enqueue focus regain");
        // A system focus change can end the old touch stream without delivering UP.
        touch.tfinger.fingerId = 2;
        touch.tfinger.y = (56 + 14 * 25 + 10) / 600.f;
        Check(SDL_PushEvent(&touch) == 1, "could not enqueue a new touch after focus regain");
        touch.type = SDL_FINGERUP;
        Check(SDL_PushEvent(&touch) == 1 && SDL_PushEvent(&quit) == 1, "could not end the new touch");
        Check(ChoosePortableLanguage(window.get(), renderer.get(), texture.get(), portable, 800, 600, 14, false,
                                     resetTexture) == 15, "focus loss without UP blocked the next touch");
    }
    Check(SDL_JoystickDetachVirtual(device) == 0, SDL_GetError());
    std::cout << "Portable language picker: 20 native labels, keyboard, controller, touch and texture recovery on Switch and Vita profiles\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
