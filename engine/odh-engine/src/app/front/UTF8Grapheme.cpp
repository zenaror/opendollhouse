/* SPDX-License-Identifier: MPL-2.0 */
#include "UTF8Grapheme.h"
#include <SheenBidi/SBCodepointSequence.h>
#include <algorithm>
#include <cstdint>
#include <iterator>

namespace simapp::front {
namespace {

enum class Break : uint8_t {
    Other, CR, LF, Control, Extend, ZWJ, Regional_Indicator, Prepend, SpacingMark, L, V, T, LV, LVT
};
enum class Indic : uint8_t { None, Consonant, Extend, Linker };

template <class Property>
struct Range { char32_t Start, End; Property Value; };

#include "GraphemeBreakData.inc"

template <class Property, size_t Count>
Property Lookup(const Range<Property> (&table)[Count], char32_t code) {
    const auto next = std::upper_bound(std::begin(table), std::end(table), code,
        [](char32_t point, const Range<Property>& entry) { return point < entry.Start; });
    if (next == std::begin(table)) return {};
    const auto& range = *std::prev(next);
    return code <= range.End ? range.Value : Property{};
}

Break BreakProperty(char32_t code) {
    if (code >= 0x20 && code <= 0x7E) return Break::Other;
    if (code >= 0xAC00 && code <= 0xD7A3) return (code - 0xAC00) % 28 ? Break::LVT : Break::LV;
    return Lookup(breakProperties, code);
}

struct ScalarProperties {
    Break Boundary;
    Indic Conjunct;
    bool Pictographic;
};

ScalarProperties Properties(char32_t code) {
    return {BreakProperty(code), code < 0x300 ? Indic::None : Lookup(indicProperties, code),
            code >= 0xA9 && Lookup(pictographicProperties, code)};
}

bool IsControl(Break code) {
    return code == Break::CR || code == Break::LF || code == Break::Control;
}

bool JoinsHangul(Break previous, Break current) {
    return (previous == Break::L &&
            (current == Break::L || current == Break::V || current == Break::LV || current == Break::LVT)) ||
           ((previous == Break::LV || previous == Break::V) && (current == Break::V || current == Break::T)) ||
           ((previous == Break::LVT || previous == Break::T) && current == Break::T);
}

struct ClusterState {
    Break Previous = Break::Other;
    bool IndicBase = false, IndicLinked = false;
    bool EmojiBase = false, EmojiJoiner = false;
    bool OddRegionalIndicators = false;

    bool Joins(ScalarProperties next) const {
        const auto current = next.Boundary;
        if (Previous == Break::CR && current == Break::LF) return true;   // GB3
        if (IsControl(Previous) || IsControl(current)) return false;    // GB4/5
        if (JoinsHangul(Previous, current)) return true;                  // GB6–8
        if (current == Break::Extend || current == Break::ZWJ || current == Break::SpacingMark ||
            Previous == Break::Prepend) return true;                    // GB9–9b
        if (IndicLinked && next.Conjunct == Indic::Consonant) return true; // GB9c
        if (EmojiJoiner && next.Pictographic) return true;               // GB11
        return OddRegionalIndicators && current == Break::Regional_Indicator; // GB12/13
    }

    void Add(ScalarProperties current) {
        if (current.Conjunct == Indic::Consonant) {
            IndicBase = true;
            IndicLinked = false;
        } else if (current.Conjunct == Indic::Linker) {
            IndicLinked = IndicBase;
        } else if (current.Conjunct != Indic::Extend) {
            IndicBase = IndicLinked = false;
        }
        EmojiJoiner = current.Boundary == Break::ZWJ && EmojiBase;
        EmojiBase = current.Pictographic || (EmojiBase && current.Boundary == Break::Extend);
        OddRegionalIndicators = current.Boundary == Break::Regional_Indicator && !OddRegionalIndicators;
        Previous = current.Boundary;
    }
};

}

bool UnicodeDefaultIgnorable(char32_t code) {
    return Lookup(ignorableProperties, code);
}

size_t UTF8GraphemeLength(std::string_view text) {
    if (text.empty()) return 0;
    const auto printableAscii = [](unsigned char byte) { return byte >= 0x20 && byte <= 0x7E; };
    if (printableAscii(text.front()) && (text.size() == 1 || printableAscii(text[1]))) return 1;
    const SBCodepointSequence sequence{SBStringEncodingUTF8, text.data(), text.size()};
    SBUInteger next = 0;
    ClusterState state;
    state.Add(Properties(SBCodepointSequenceGetCodepointAt(&sequence, &next)));
    if (!next) return 1;
    while (next < sequence.stringLength) {
        const auto boundary = next;
        const auto scalar = Properties(SBCodepointSequenceGetCodepointAt(&sequence, &next));
        if (next <= boundary || !state.Joins(scalar)) return boundary;
        state.Add(scalar);
    }
    return next;
}

}
