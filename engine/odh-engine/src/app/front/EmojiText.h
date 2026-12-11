/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace simapp { class Canvas; }

namespace simapp::front {

struct EmojiMatch {
    uint16_t Sprite = 0;
    std::size_t Bytes = 0;
};

EmojiMatch MatchEmojiSequence(std::string_view text);
void PaintEmojiSprite(Canvas& canvas, uint16_t sprite, int x, int y, int size);

}
