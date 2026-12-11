/* SPDX-License-Identifier: MPL-2.0 */
// Build the compact OpenDollhouse sprite data from a pinned Color Emoji font
// and the sequence list from the corresponding Unicode Emoji release.
#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb-ft.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr int Side = 20;
using Image = std::array<uint8_t, Side * Side * 2>;

void AppendUTF8(std::string& text, uint32_t cp) {
    if (cp < 0x80) {
        text += char(cp);
        return;
    }
    const int length = cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    constexpr int leads[] = {0, 0, 0xC0, 0xE0, 0xF0};
    text += char(leads[length] | (cp >> (6 * (length - 1))));
    for (int shift = (length - 2) * 6; shift >= 0; shift -= 6)
        text += char(0x80 | ((cp >> shift) & 0x3F));
}

Image Raster(const FT_Bitmap& bitmap) {
    Image image{};
    const auto rows = int(bitmap.rows), columns = int(bitmap.width);
    const double scale = double(Side) / std::max(rows, columns);
    const int height = std::max(1, int(std::lround(rows * scale)));
    const int width = std::max(1, int(std::lround(columns * scale)));
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            // The source glyph's BGRA samples are premultiplied. Average the
            // coverage before converting to straight four-bit channels.
            const int x0 = x * columns / width, x1 = std::max(x0 + 1, (x + 1) * columns / width);
            const int y0 = y * rows / height, y1 = std::max(y0 + 1, (y + 1) * rows / height);
            std::array<unsigned, 4> total{};
            for (int row = y0; row < y1; ++row)
                for (int col = x0; col < x1; ++col)
                    for (int channel = 0; channel < 4; ++channel)
                        total[channel] += bitmap.buffer[row * bitmap.pitch + col * 4 + channel];
            if (!total[3]) continue;
            const auto straight = [&](int channel) { return std::min(15u, (15u * total[channel] + total[3] / 2u) / total[3]); };
            const unsigned samples = (x1 - x0) * (y1 - y0);
            const unsigned alpha = (total[3] * 15u + samples * 255u / 2u) / (samples * 255u);
            if (!alpha) continue;
            const auto offset = 2 * ((y + (Side - height) / 2) * Side + x + (Side - width) / 2);
            image[offset] = uint8_t((straight(2) << 4) | straight(1));
            image[offset + 1] = uint8_t((straight(0) << 4) | alpha);
        }
    }
    return image;
}

std::vector<uint8_t> Pack(const Image& image) {
    uLongf bytes = compressBound(image.size());
    std::vector<uint8_t> packed(bytes);
    if (compress2(packed.data(), &bytes, image.data(), image.size(), Z_BEST_COMPRESSION) != Z_OK)
        throw std::runtime_error("could not compress emoji glyph");
    packed.resize(bytes);
    return packed;
}

void PrintBytes(std::ostream& out, const std::vector<uint8_t>& bytes) {
    const char* hex = "0123456789abcdef";
    for (size_t i = 0; i < bytes.size(); ++i) {
        if (i % 24 == 0) out << "    ";
        const auto value = bytes[i];
        out << "0x" << hex[value >> 4] << hex[value & 15] << ',';
        out << (i % 24 == 23 || i + 1 == bytes.size() ? '\n' : ' ');
    }
}

}

int main(int argc, char** argv) {
    if (argc != 4) {
        std::cerr << "usage: pack-emoji FONT EMOJI_TEST OUT\n";
        return 2;
    }
    FT_Library library = nullptr;
    FT_Face face = nullptr;
    if (FT_Init_FreeType(&library) || FT_New_Face(library, argv[1], 0, &face) ||
        !face->num_fixed_sizes || FT_Select_Size(face, 0)) return 1;
    auto* font = hb_ft_font_create_referenced(face);
    auto* buffer = hb_buffer_create();
    std::ifstream data(argv[2]);
    std::ofstream out(argv[3]);
    if (!data || !out) return 1;
    std::map<std::string, uint32_t> keys;
    std::map<uint32_t, std::vector<uint8_t>> bitmaps;
    unsigned multi = 0;
    for (std::string line; std::getline(data, line);) {
        const auto semicolon = line.find(';');
        if (line.empty() || line[0] == '#' || semicolon == line.npos) continue;
        std::istringstream scalars(line.substr(0, semicolon));
        unsigned count = 0;
        std::string sequence;
        for (uint32_t cp; scalars >> std::hex >> cp; ++count) AppendUTF8(sequence, cp);
        if (count < 2) continue;
        ++multi;
        hb_buffer_clear_contents(buffer);
        hb_buffer_add_utf8(buffer, sequence.data(), int(sequence.size()), 0, int(sequence.size()));
        hb_buffer_guess_segment_properties(buffer);
        hb_shape(font, buffer, nullptr, 0);
        unsigned glyphCount = 0;
        const auto* glyph = hb_buffer_get_glyph_infos(buffer, &glyphCount);
        if (glyphCount != 1 || !glyph->codepoint) continue;
        const auto id = glyph->codepoint;
        if (!bitmaps.count(id)) {
            if (FT_Load_Glyph(face, id, FT_LOAD_COLOR) || face->glyph->bitmap.pixel_mode != FT_PIXEL_MODE_BGRA ||
                !face->glyph->bitmap.width || !face->glyph->bitmap.rows || face->glyph->bitmap.pitch <= 0) continue;
            bitmaps.emplace(id, Pack(Raster(face->glyph->bitmap)));
        }
        keys.emplace(sequence, id);
    }
    hb_buffer_destroy(buffer);
    hb_font_destroy(font);
    FT_Done_Face(face);
    FT_Done_FreeType(library);
    if (keys.empty()) return 1;

    out << "// Generated with pack-emoji.cpp. See the Noto Color Emoji notice.\n";
    out << "constexpr int SpriteSide = " << Side << ";\n";
    std::vector<uint8_t> artwork;
    std::map<uint32_t, unsigned> slots;
    out << "constexpr EmojiSprite sprites[]{\n";
    for (const auto& [glyph, bitmap] : bitmaps) {
        slots.emplace(glyph, slots.size());
        out << "    {" << artwork.size() << ", " << bitmap.size() << "},\n";
        artwork.insert(artwork.end(), bitmap.begin(), bitmap.end());
    }
    out << "};\nconstexpr uint8_t packedSprites[]{\n";
    PrintBytes(out, artwork);
    std::vector<uint8_t> strings;
    out << "};\nconstexpr EmojiSequence sequences[]{\n";
    for (const auto& [key, glyph] : keys) {
        out << "    {" << strings.size() << ", " << key.size() << ", " << slots.at(glyph) << "},\n";
        strings.insert(strings.end(), key.begin(), key.end());
    }
    out << "};\nconstexpr uint8_t sequenceBytes[]{\n";
    PrintBytes(out, strings);
    out << "};\n";
    std::cout << keys.size() << '/' << multi << " multi-codepoint entries, " << bitmaps.size()
              << " unique sprites, " << artwork.size() << " packed bytes, " << strings.size() << " key bytes\n";
}
