/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "app/Canvas.h"

namespace simapp {
class LotSession;

namespace front {
struct BookIngredient { Canvas icon; std::string name; uint32_t guid = 0; };
struct BookRecipe {
    int recipe = 0;
    std::array<BookIngredient, 3> ingredients;
    std::string title, description, art;
    bool known = false;
};
struct SpellbookModel {
    std::string key, caption, back, next, page;
    std::vector<BookRecipe> rows;
};

const SpellbookModel& ReadSpellbook(LotSession& session, int avatarID, bool desktop);
Canvas SpellbookIngredientImage(uint32_t guid);
}
}
