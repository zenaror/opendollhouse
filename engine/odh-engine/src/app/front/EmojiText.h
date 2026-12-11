/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <cstdint>
#include <string_view>

namespace simapp { class Canvas; }

namespace simapp::front {

uint16_t EmojiSequenceSprite(std::string_view grapheme);
void PaintEmojiSprite(Canvas& canvas, uint16_t sprite, int x, int y, int size);

}
