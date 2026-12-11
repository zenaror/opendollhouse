/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims app — platform independent input snapshot (filled by src/platform/3ds/main.cpp from libctru's
// hid, or by src/tools/sim3ds_host.cpp from a script).
#pragma once
#include <cstdint>
#ifndef __3DS__
#include <memory>
#endif
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifndef __3DS__
namespace FSO::SimAntics::Engine { class VMQueuedAction; }
#endif
namespace FSO::SimAntics { class VMEntity; }

namespace simapp {

enum Button : uint32_t {
    BTN_A = 1u << 0, BTN_B = 1u << 1, BTN_X = 1u << 2, BTN_Y = 1u << 3,
    BTN_L = 1u << 4, BTN_R = 1u << 5, BTN_ZL = 1u << 6, BTN_ZR = 1u << 7,
    BTN_START = 1u << 8, BTN_SELECT = 1u << 9,
    BTN_UP = 1u << 10, BTN_DOWN = 1u << 11, BTN_LEFT = 1u << 12, BTN_RIGHT = 1u << 13,
};

// One desktop key edge, delivered by the existing ordered input queue.
// Commands are consumed only by the active lot after modal ownership is resolved.
enum class DesktopCommand : uint8_t {
    None, Live, Buy, Build, Pause, SpeedNormal, SpeedFast, SpeedUltra,
    ZoomIn, ZoomOut, WallsUp, WallsDown, NextSim, CenterSim,
    CatalogPrevious, CatalogNext, Options
};

// A system keyboard edits a single field as a transaction. The identity is
// only compared, and the text is copied by the host before the next frame.
struct ConsoleTextField {
    const void* Identity;
    std::string_view Value;
    unsigned MaxLength; // Native keyboard capacity in UTF-16 code units.
    bool Multiline = false;
    bool OpenKeyboard = true;
};

#ifndef __3DS__
struct QueueTouchTarget {
    int Actor = 0;
    uint16_t UID = 0;
    std::weak_ptr<FSO::SimAntics::Engine::VMQueuedAction> Action;
    bool operator==(const QueueTouchTarget& other) const {
        return Actor == other.Actor && UID == other.UID &&
            !Action.owner_before(other.Action) && !other.Action.owner_before(Action);
    }
};
#endif

struct LiveTouchTarget {
#ifndef __3DS__
    std::weak_ptr<const std::uint8_t> Lot;
#endif
    const FSO::SimAntics::VMEntity* Actor = nullptr;
    const FSO::SimAntics::VMEntity* Entity = nullptr;
    const FSO::SimAntics::VMEntity* MenuEntity = nullptr;
    int16_t ObjectID = 0;
    int16_t TileX = 0, TileY = 0;
    int8_t Level = 0;
};

struct AppInput {
    // Desktop pointers use native pixels in the sole PC canvas. The Touch fields
    // carry the primary mouse button without converting through a 3DS viewport.
    bool DesktopPointer = false;
    DesktopCommand DesktopAction = DesktopCommand::None;
    // Focus loss/overflow cancels presentation capture without selecting a
    // dialog response or pretending that the player pressed Escape.
    bool PointerCancelled = false;
    bool MouseRightDown = false, MouseRightHeld = false, MouseRightUp = false;
    // A two-finger Android drag uses the camera's secondary pointer only.
    bool TouchCamera = false;
    // Time spent recognizing a touch before its terrain press was delivered.
    uint32_t TerrainPressDelayMs = 0;
    int WheelY = 0;
    // Portable reading scroll uses the active painted text viewport, which
    // need not be under the controller cursor. Positive is towards the top.
    int ReadingScroll = 0;
#ifndef __3DS__
    // An ordered touch release only cancels the same visible action it pressed.
    std::optional<QueueTouchTarget> QueueTouchCancel;
    // Live touch remembers the rendered pick made before gesture arbitration.
    bool TouchAwaitingLivePick = false;
    std::optional<LiveTouchTarget> LiveTouchPick;
#endif
    // Ordered edits preserve typing followed by Backspace/Enter in one frame.
    struct TextEvent {
        enum class Type { Insert, Backspace, Delete, Home, End, Left, Right, Accept, Cancel };
        Type Kind;
        std::string Text;
    };
    std::vector<TextEvent> TextEvents;
    std::string TextUTF8;
    bool TextBackspace = false, TextDelete = false, TextHome = false, TextEnd = false;
    bool TextLeft = false, TextRight = false, TextAccept = false, TextCancel = false;
    struct ConsoleTextResult {
        bool Accepted = false;
        std::string Value;
    };
    std::optional<ConsoleTextResult> ConsoleText;
    // Physical keyboard edges, separate from text editing and controller buttons.
    bool DesktopAccept = false, DesktopEscape = false;
    bool DesktopDelete = false, DesktopRotateLeft = false, DesktopRotateRight = false;
    bool DesktopCtrl = false, DesktopShift = false;
    uint32_t Held = 0;      // buttons currently down
    uint32_t Down = 0;      // pressed this frame
    float CircleX = 0;      // circle pad, -1..1 (right = +)
    float CircleY = 0;      // circle pad, -1..1 (up = +)
    float CStickX = 0;      // New 3DS C-stick, -1..1
    float CStickY = 0;
    bool Touching = false;  // stylus on the bottom screen
    bool TouchDown = false; // touch started this frame
    bool TouchUp = false;   // touch released this frame (TouchX/Y = last position)
    int TouchX = 0, TouchY = 0; // bottom screen pixels (0..319, 0..239)
};

}
