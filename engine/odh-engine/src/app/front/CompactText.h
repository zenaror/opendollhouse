/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "app/front/TS1Font.h"
#include <string_view>

namespace simapp::front {

std::string FitUTF8(TS1Size size, std::string_view text, int maxWidth);
std::vector<std::string> WrapUTF8(TS1Size size, std::string_view text, int maxWidth);
int TextUTF8(Canvas& canvas, TS1Size size, int x, int y, std::string_view text, uint32_t color, uint32_t shadow = 0);
void TextCenteredUTF8(Canvas& canvas, TS1Size size, const Rect& rect, std::string_view text,
                      uint32_t color, uint32_t shadow = 0);

}
