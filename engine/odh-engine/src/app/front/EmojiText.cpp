/* SPDX-License-Identifier: MPL-2.0 */
#include "app/front/EmojiText.h"
#include "app/Canvas.h"
#include <algorithm>
#include <array>
#include <iterator>
#include <zlib.h>

namespace simapp::front {
namespace {

struct EmojiSprite { uint32_t Offset; uint16_t Length; };
struct EmojiSequence { uint32_t Offset; uint8_t Length; uint16_t Sprite; };

#include "third_party/portable_shaping/EmojiData.inc"

std::string_view Key(const EmojiSequence& entry) {
    return {reinterpret_cast<const char*>(sequenceBytes + entry.Offset), entry.Length};
}

using Image = std::array<uint8_t, SpriteSide * SpriteSide * 2>;

const Image* Unpack(uint16_t id) {
    struct Entry { uint16_t Id = 0; Image Pixels; };
    static std::array<Entry, 4> cache;
    auto& entry = cache[id % cache.size()];
    if (entry.Id == id) return &entry.Pixels;
    const auto& source = sprites[id - 1];
    entry.Id = 0;
    uLongf size = entry.Pixels.size();
    if (uncompress(entry.Pixels.data(), &size, packedSprites + source.Offset, source.Length) != Z_OK ||
        size != entry.Pixels.size()) return nullptr;
    entry.Id = id;
    return &entry.Pixels;
}

constexpr auto MaxSequenceBytes = [] {
    size_t length = 0;
    for (const auto& entry : sequences) length = std::max(length, size_t(entry.Length));
    return length;
}();
constexpr std::string_view EmojiSelector = "\xEF\xB8\x8F";
constexpr std::string_view SelectedJoiner = "\xEF\xB8\x8F\xE2\x80\x8D";

EmojiMatch MatchPackedSequence(std::string_view key) {
    while (key.size() > 1) {
        const auto* found = std::lower_bound(std::begin(sequences), std::end(sequences), key,
            [](const EmojiSequence& entry, std::string_view input) { return Key(entry) < input; });
        if (found != std::end(sequences) && Key(*found) == key)
            return {uint16_t(found->Sprite + 1), key.size()};
        if (found == std::begin(sequences)) break;
        // A matching prefix sorts before the input. Any longer prefix
        // would sort after its nearest predecessor and cannot be present.
        const auto predecessor = Key(*std::prev(found));
        const auto common = std::mismatch(key.begin(), key.end(), predecessor.begin(), predecessor.end()).first;
        key = key.substr(0, common - key.begin());
    }
    return {};
}

bool CanSkipSelector(std::string_view text, size_t index) {
    if (index >= EmojiSelector.size() &&
        text.substr(index - EmojiSelector.size(), EmojiSelector.size()) == EmojiSelector) return false;
    if (index >= 4 && text.substr(index - 4, 3) == "\xF0\x9F\x8F") {
        const auto last = uint8_t(text[index - 1]);
        if (last >= 0xBB && last <= 0xBF) return false;
    }
    return true;
}

size_t NextSelectedByte(std::string_view text, size_t offset) {
    if (text.compare(offset, SelectedJoiner.size(), SelectedJoiner) == 0 && CanSkipSelector(text, offset))
        return offset + EmojiSelector.size();
    return offset;
}

EmojiMatch MatchSelectedJoiners(std::string_view text) {
    std::array<char, MaxSequenceBytes> bytes;
    size_t count = 0;
    for (size_t i = 0; i < text.size() && count < bytes.size();) {
        i = NextSelectedByte(text, i);
        bytes[count++] = text[i++];
    }
    auto match = MatchPackedSequence({bytes.data(), count});
    // Translate the accepted prefix back to input bytes without retaining
    // a second buffer or consuming selectors from the next token.
    size_t inputBytes = 0;
    for (size_t i = 0; i < match.Bytes; ++i)
        inputBytes = NextSelectedByte(text, inputBytes) + 1;
    match.Bytes = inputBytes;
    return match;
}

}

EmojiMatch MatchEmojiSequence(std::string_view text) {
    const auto exact = MatchPackedSequence(text.substr(0, MaxSequenceBytes));
    // The packed table has a matching unqualified spelling for each ZWJ
    // sequence. A base can carry one VS16 before a joiner. VS15, modifiers
    // with a trailing selector and repeated selectors can split the run.
    const auto bounded = text.substr(0, MaxSequenceBytes * 2);
    if (bounded.find(SelectedJoiner) == std::string_view::npos) return exact;
    const auto optionalSelectors = MatchSelectedJoiners(bounded);
    return optionalSelectors.Bytes > exact.Bytes ? optionalSelectors : exact;
}

void PaintEmojiSprite(Canvas& canvas, uint16_t id, int x, int y, int size) {
    if (!id || id > std::size(sprites) || size <= 0) return;
    const auto* pixels = Unpack(id);
    if (!pixels) return;
    for (int row = std::max(0, -y); row < std::min(size, canvas.Height - y); ++row) {
        for (int col = std::max(0, -x); col < std::min(size, canvas.Width - x); ++col) {
            const auto pixel = 2 * (row * SpriteSide / size * SpriteSide + col * SpriteSide / size);
            const auto rg = (*pixels)[pixel], ba = (*pixels)[pixel + 1];
            if (const int alpha = (ba & 15) * 17)
                canvas.BlendA(x + col, y + row, RGBA((rg >> 4) * 17, (rg & 15) * 17, (ba >> 4) * 17), alpha);
        }
    }
}

}
