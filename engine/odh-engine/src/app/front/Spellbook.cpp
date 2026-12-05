/* SPDX-License-Identifier: MPL-2.0 */
#include "app/front/Spellbook.h"
#include "app/LotSession.h"
#include "app/front/FrontStrings.h"
#include "app/front/ResGraphics.h"
#include "app/ui/OriginalTextEncoding.h"
#include "app/ui/UIGraphics.h"
#include "content/ContentManager.h"
#include "content/TS1PersonalText.h"
#include "files/formats/iff/chunks/BMP.h"
#include "files/formats/iff/chunks/CTSS.h"
#include "files/formats/iff/chunks/STR.h"
#include "simantics/VM.h"
#include "simantics/engine/VMTS1Travel.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/model/VMPersonDataVariable.h"
#include <charconv>
#include <cstdio>
#include <optional>
#include <string_view>

namespace simapp::front {
namespace {

Canvas IngredientImage(FSO::Content::GameObject& object) {
    using FSO::Files::Formats::IFF::Chunks::BMP;
    Canvas icon;
    if (auto bitmap = object.Resource->Get<BMP>(object.OBJ->CatalogStringsID)) {
        Canvas strip;
        if (UIGraphics::DecodeBMP(bitmap->GetData(), strip) && strip.Width >= 2 && strip.Height > 0)
            Crop(strip, icon, 0, 0, strip.Width / 2, strip.Height);
    }
    return icon;
}

int BookNumber(std::string_view value) {
    int number = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), number);
    return parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size() ? number : -1;
}

std::optional<std::array<int, 3>> IngredientNumbers(std::string_view formula) {
    std::array<int, 3> numbers{};
    for (size_t slot = 0; slot < numbers.size(); ++slot) {
        const auto comma = formula.find(',');
        if ((comma == std::string_view::npos) != (slot + 1 == numbers.size())) return {};
        const auto ingredient = BookNumber(formula.substr(0, comma));
        if (ingredient < 1 || ingredient > 31) return {}; // TBD 50/51 rows.
        numbers[slot] = ingredient;
        if (comma != std::string_view::npos) formula.remove_prefix(comma + 1);
    }
    return numbers;
}

std::string BookText(FSO::Files::Formats::IFF::Chunks::STR* table, int index) {
    if (!table || index < 0) return {};
    size_t language = original::TextLanguage() - 1;
    const auto& languages = table->LanguageSets;
    if (language >= languages.size() || languages[language].Strings.empty()) language = 0;
    if (language >= languages.size() || size_t(index) >= languages[language].Strings.size()) return {};
    return original::PersonalToUTF8(languages[language].Strings[size_t(index)].Value, uint8_t(language + 1),
                                   table->SourceFormat == -1 || table->SourceFormat == -4);
}

}

Canvas SpellbookIngredientImage(uint32_t guid) {
    auto* content = FSO::Content::Content::Get();
    auto object = content && guid ? content->WorldObjects->Get(guid, true) : nullptr;
    return object && object->OBJ && object->Resource ? IngredientImage(*object) : Canvas{};
}

const SpellbookModel& ReadSpellbook(LotSession& session, int avatarID, bool desktop) {
    using namespace FSO::Files::Formats::IFF::Chunks;
    using FSO::SimAntics::Engine::Utils::VMTS1Travel;
    using FSO::SimAntics::Model::VMPersonDataVariable;
    static SpellbookModel data;
    auto* content = FSO::Content::Content::Get();
    auto* vm = session.VM();
    auto* avatar = vm ? dynamic_cast<FSO::SimAntics::VMAvatar*>(vm->GetObjectById(avatarID)) : nullptr;
    const bool eligible = avatar && !avatar->IsPet();
    const bool child = eligible && avatar->GetPersonData(VMPersonDataVariable::PersonsAge) < 18;

    FSO::SimAntics::VMEntity* controller = nullptr;
    if (vm) {
        for (auto* entity : vm->Entities) {
            if (entity && !entity->Dead && entity->Object && entity->Object->OBJ &&
                entity->Object->OBJ->GUID == VMTS1Travel::MAGIC_CONTROLLER_GUID) {
                controller = entity;
                break;
            }
        }
    }
    std::string key = (content ? content->SimsCompleteDir : "") + ":" + std::to_string(original::TextLanguage()) +
        ":" + std::to_string(reinterpret_cast<uintptr_t>(content ? content->WorldObjects.get() : nullptr)) +
        ":" + std::to_string(child) + ":" + std::to_string(avatarID) + ":" + session.FamilyName +
        ":" + std::to_string(desktop) + ":" + std::to_string(eligible) + ":" + std::to_string(controller != nullptr);
    if (controller) {
        const auto& attributes = controller->AttributeData();
        for (size_t bank = 0; bank < 6; ++bank)
            key += ":" + std::to_string(bank < attributes.size() ? uint16_t(attributes[bank]) : 0);
    }
    if (data.key == key) return data;
    data = {};
    data.key = std::move(key);
    if (!content || !eligible || !controller) return data;

    try {
        FSO::Files::Formats::IFF::IffFile text(content->SimsCompleteDir + "/GameData/magic.iff");
        const auto label = [&](int table, int index) { return BookText(text.Get<STR>(uint16_t(table)), index); };
        const auto family = original::PersonalLabelUTF8(session.FamilyName, session.FamilyNameSourceLanguage,
                                                        session.FamilyNameUTF8, session.FamilyNameAmbiguous);
        data.caption = Format(label(1, 0), {family});
        data.back = label(1, 2);
        data.next = label(1, 3);
        data.page = label(1, 4);
        auto definition = content->WorldObjects->Get(VMTS1Travel::MAGIC_CONTROLLER_GUID, true);
        if (!definition || !definition->Resource) return data;
        auto* recipes = definition->Resource->Get<STR>(child ? 4 : 3);
        auto* order = definition->Resource->Get<STR>(child ? 16 : 15);
        auto* lookup = definition->Resource->Get<STR>(7);
        if (!recipes || !order || !lookup || order->LanguageSets.empty()) return data;
        // The original numeric order is independent of UI language. Formulas
        // use the selected resource set, just like Generic Sims Call 38.
        const auto count = order->LanguageSets[0].Strings.size();
        for (size_t position = 1; position < count && position <= 128; ++position) {
            const int id = BookNumber(order->GetString(int(position), STRLangCode::EnglishUS));
            if (id < 1 || id > 31) continue;
            const auto ingredients = IngredientNumbers(recipes->GetString(id));
            if (!ingredients) continue;

            BookRecipe row;
            row.recipe = id;
            row.known = VMTS1Travel::SpellbookRecipeKnown(controller->AttributeData(), child, id);
            const bool spell = !child && id >= 13;
            const int textIndex = row.known ? id : spell ? 24 : 0;
            row.title = label(child ? 13 : 12, textIndex);
            row.description = label(child ? 9 : 8, textIndex);
            row.art = child ? "cpanel/Backgrounds/SPELLBOOK_CharmMakerKid.bmp" :
                      spell ? "cpanel/Backgrounds/SPELLBOOK_WandCharger.bmp" :
                              "cpanel/Backgrounds/SPELLBOOK_CharmMakerAdult.bmp";

            for (size_t slot = 0; slot < ingredients->size(); ++slot) {
                const auto raw = lookup->GetString((*ingredients)[slot], STRLangCode::EnglishUS);
                uint32_t guid = 0;
                const auto parsed = std::from_chars(raw.data(), raw.data() + raw.size(), guid, 16);
                if (parsed.ec != std::errc{} || parsed.ptr != raw.data() + raw.size()) continue;
                auto object = content->WorldObjects->Get(guid, true);
                if (!object || !object->OBJ || !object->Resource) continue;
                auto& ingredient = row.ingredients[slot];
                ingredient.guid = guid;
                if (auto strings = object->Resource->Get<CTSS>(object->OBJ->CatalogStringsID)) {
                    const auto personal = FSO::Content::TS1::ResolvePersonalText(strings);
                    if (!personal.Ambiguous && (personal.SourceLanguage || personal.UTF8))
                        ingredient.name = original::PersonalToUTF8(personal.Value(0), personal.SourceLanguage, personal.UTF8);
                }
                if (desktop) ingredient.icon = IngredientImage(*object);
            }
            data.rows.push_back(std::move(row));
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[ui] original spellbook resources: %s\n", error.what());
    }
    return data;
}

}
