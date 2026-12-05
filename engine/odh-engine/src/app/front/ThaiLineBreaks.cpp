/* SPDX-License-Identifier: MPL-2.0 */
#include "app/front/ThaiLineBreaks.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <utility>

namespace simapp::front {
namespace {

#include "third_party/thai_dictionary/words.inc"

constexpr std::string_view dictionaryMagic = "ODHTHAI1";
constexpr std::size_t headerBytes = 16;
constexpr unsigned maxWordLength = 32;

uint16_t ReadLE16(const uint8_t* bytes, std::size_t index) {
    return uint16_t(bytes[index * 2] | (uint16_t(bytes[index * 2 + 1]) << 8));
}

struct WordGraph {
    const uint8_t* separate = nullptr;
    const uint8_t* targets = nullptr;
    const uint8_t* labels = thaiLabels;
    const uint8_t* terminals = thaiTerminals;
    uint16_t root = thaiRoot;
    unsigned longest = thaiLongestWord;

    explicit WordGraph(const uint8_t* bytes = nullptr) {
        if (!bytes) return;
        const auto nodes = ReadLE16(bytes, 4);
        const auto edges = ReadLE16(bytes, 5);
        root = ReadLE16(bytes, 6);
        longest = ReadLE16(bytes, 7);
        separate = bytes + headerBytes;
        targets = separate + 2 * (nodes + 1);
        labels = targets + 2 * edges;
        terminals = labels + edges;
    }

    uint16_t Offset(std::size_t node) const {
        return separate ? ReadLE16(separate, node) : thaiOffsets[node];
    }

    uint16_t Target(std::size_t edge) const {
        return separate ? ReadLE16(targets, edge) : thaiTargets[edge];
    }
};

// Ownership extends through the application session. Only boot assigns it.
std::vector<uint8_t> loadedDictionary;

bool ValidDictionary(const std::vector<uint8_t>& bytes) {
    if (bytes.size() < headerBytes || bytes.size() > ThaiLineBreakDictionaryMaxBytes ||
        !std::equal(dictionaryMagic.begin(), dictionaryMagic.end(), bytes.begin())) return false;
    const auto* data = bytes.data();
    const auto nodes = ReadLE16(data, 4);
    const auto edges = ReadLE16(data, 5);
    const auto root = ReadLE16(data, 6);
    const auto longest = ReadLE16(data, 7);
    const auto required = headerBytes + 2u * (nodes + 1u) + 3u * edges + (nodes + 7u) / 8u;
    if (!nodes || !edges || root >= nodes || !longest || longest > maxWordLength ||
        required != bytes.size()) return false;

    const WordGraph graph(data);
    if (graph.Offset(0) != 0 || graph.Offset(nodes) != edges) return false;
    for (std::size_t node = 0; node < nodes; ++node) {
        const auto begin = graph.Offset(node), end = graph.Offset(node + 1);
        if (begin > end || end > edges) return false;
        uint8_t previous = 0;
        for (std::size_t edge = begin; edge < end; ++edge) {
            const auto label = graph.labels[edge];
            // Post-order serialization makes every edge point to an earlier
            // node. Check this property before exposing the graph to layout.
            if (label <= previous || label > 0x5B || graph.Target(edge) >= node)
                return false;
            previous = label;
        }
    }
    return true;
}

// A Thai UTF-8 scalar takes exactly three bytes. Return its offset in
// U+0E00–U+0E7F, or zero for a non-dictionary character.
uint8_t ThaiLetter(std::string_view text, std::size_t offset) {
    if (offset + 3 > text.size() || uint8_t(text[offset]) != 0xE0) return 0;
    const auto middle = uint8_t(text[offset + 1]);
    const auto last = uint8_t(text[offset + 2]);
    if ((middle != 0xB8 && middle != 0xB9) || (last & 0xC0) != 0x80) return 0;
    const uint8_t code = ((middle & 1) << 6) | (last & 0x3F);
    if ((code >= 1 && code <= 0x2E) || (code >= 0x30 && code <= 0x3A) ||
        (code >= 0x40 && code <= 0x4E)) return code;
    return 0;
}

bool AllowedBoundary(std::string_view run, std::size_t position) {
    if (position == run.size()) return true;
    const auto next = ThaiLetter(run, position);
    if (next == 0x31 || next == 0x33 || (next >= 0x34 && next <= 0x3A) ||
        (next >= 0x45 && next <= 0x4E)) return false;
    const auto previous = ThaiLetter(run, position - 3);
    return previous < 0x40 || previous > 0x44;  // Leading vowels bind to the following consonant.
}

struct Cost {
    std::size_t unknown = 0;
    std::size_t words = 0;

    bool NoWorseThan(const Cost& other) const {
        return unknown < other.unknown || (unknown == other.unknown && words <= other.words);
    }
};

void Segment(std::string_view run, std::size_t start, std::vector<std::size_t>& breaks, const WordGraph& graph) {
    constexpr uint8_t knownWord = 0x80;
    // The longest dictionary word bounds the lookahead. Store one byte per
    // Thai letter to reconstruct the chosen path without a full score table.
    const std::size_t slots = graph.longest + 1;
    const std::size_t letters = run.size() / 3;
    std::array<Cost, maxWordLength + 1> scores{};
    std::vector<uint8_t> decisions(letters, 1);
    for (std::size_t at = letters; at-- > 0;) {
        auto best = scores[(at + 1) % slots];
        ++best.unknown;
        uint16_t node = graph.root;
        for (std::size_t end = at; end < letters && end - at < graph.longest; ++end) {
            const auto letter = ThaiLetter(run, end * 3);
            const auto* begin = graph.labels + graph.Offset(node);
            const auto* limit = graph.labels + graph.Offset(node + 1);
            const auto* match = std::lower_bound(begin, limit, letter);
            if (match == limit || *match != letter) break;
            node = graph.Target(match - graph.labels);
            if (!(graph.terminals[node / 8] & (1u << (node % 8))) ||
                !AllowedBoundary(run, (end + 1) * 3)) continue;
            auto candidate = scores[(end + 1) % slots];
            ++candidate.words;
            // Prefer the longer leading word only when both paths recognize
            // as many letters using the same number of words.
            if (candidate.NoWorseThan(best)) {
                best = candidate;
                decisions[at] = knownWord | uint8_t(end - at + 1);
            }
        }
        scores[at % slots] = best;
    }
    bool previousKnown = false;
    for (std::size_t at = 0; at < letters;) {
        const auto decision = decisions[at];
        const bool currentKnown = (decision & knownWord) != 0;
        if (at && (previousKnown || currentKnown) && AllowedBoundary(run, at * 3))
            breaks.push_back(start + at * 3);
        previousKnown = currentKnown;
        at += decision & ~knownWord;
    }
}

}  // namespace

bool SetThaiLineBreakDictionary(std::vector<uint8_t> bytes) {
    if (!ValidDictionary(bytes)) return false;
    loadedDictionary = std::move(bytes);
    return true;
}

bool LoadThaiLineBreakDictionary(std::string_view path) {
    if (path.empty()) return false;
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary | std::ios::ate);
    const auto length = file.tellg();
    if (length < std::streampos(headerBytes) || length > std::streampos(ThaiLineBreakDictionaryMaxBytes))
        return false;
    file.seekg(0);
    std::vector<uint8_t> bytes(static_cast<std::size_t>(length));
    if (!file.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size()))) return false;
    return SetThaiLineBreakDictionary(std::move(bytes));
}

std::vector<std::size_t> ThaiLineBreaks(std::string_view paragraph) {
    std::vector<std::size_t> breaks;
    const WordGraph graph(loadedDictionary.empty() ? nullptr : loadedDictionary.data());
    for (auto start = paragraph.find('\xE0'); start != std::string_view::npos;
         start = paragraph.find('\xE0', start + 1)) {
        if (!ThaiLetter(paragraph, start)) continue;
        auto end = start + 3;
        while (ThaiLetter(paragraph, end)) end += 3;
        if (end - start > 3) Segment(paragraph.substr(start, end - start), start, breaks, graph);
        start = end - 1;
    }
    return breaks;
}

}  // namespace simapp::front
