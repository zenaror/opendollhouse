/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <SDL.h>

namespace odh::desktop {
enum class LanguageKey { None, Previous, Next, Confirm, Cancel };

inline LanguageKey PickerKey(const SDL_Event& event, Uint32 window) {
    if (event.type != SDL_KEYDOWN || event.key.windowID != window || event.key.repeat)
        return LanguageKey::None;
    switch (event.key.keysym.sym) {
    case SDLK_UP: return LanguageKey::Previous;
    case SDLK_DOWN: return LanguageKey::Next;
    case SDLK_TAB: return (event.key.keysym.mod & KMOD_SHIFT) ? LanguageKey::Previous : LanguageKey::Next;
    case SDLK_RETURN: case SDLK_KP_ENTER: return LanguageKey::Confirm;
    case SDLK_ESCAPE: return LanguageKey::Cancel;
    default: return LanguageKey::None;
    }
}
}
