/* SPDX-License-Identifier: MPL-2.0 */
#include "app/front/CompactText.h"
#include "app/front/ThaiLineBreaks.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::pair<std::string, std::vector<std::size_t>> Paragraph(std::string_view marked) {
    std::pair<std::string, std::vector<std::size_t>> sample;
    for (const auto letter : marked) {
        if (letter == '|') sample.second.push_back(sample.first.size());
        else sample.first += letter;
    }
    return sample;
}
}

int main(int argc, char** argv) {
    try {
        using namespace simapp::front;
        require(argc == 2, "pass the repository's separate TLWG data file");
        const std::vector<std::string_view> pangoWords = {
            "ภาษา|ไทย|ไม่|มี|ช่องว่าง|ระหว่าง|คำ|แต่|เรา|ยัง|อ่าน|ได้|อย่าง|เป็น|ธรรมชาติ",
            "วัน|นี้|อากาศ|ดี|มาก|เรา|จะ|พา|ครอบครัว|ไป|เดิน|เล่น|ใน|สวน|สาธารณะ|และ|กลับ|บ้าน|ตอน|เย็น",
            "ครอบครัว|ของ|ฉัน|กำลัง|ทำ|อาหาร|เย็น|ใน|ครัว|แล้ว|เรา|จะ|กิน|ข้าว|ด้วย|กัน",
            "หนังสือ|เล่ม|นี้|อธิบาย|วิธี|สร้าง|บ้าน|ซื้อ|ของ|และ|ดูแล|ครอบครัว|ใน|เกม",
            "สวัสดี|ครับ|วัน|นี้|คุณ|ต้องการ|ซื้อ|ของ|หรือ|เดินทาง|ไป|เยี่ยม|เพื่อน|ที่|บ้าน",
            "เด็กๆ|กำลัง|เล่น|อยู่|ใน|สวน|ทุก|คน|มี|ความ|สุข",
        };
        const auto fallback = Paragraph("ภาษา|ไทย|ไม่มี|ช่อง|ว่าง|ระหว่าง|คำ|แต่|เรา|ยัง|อ่าน|ได้|อย่าง|เป็น|ธรรมชาติ");
        require(!LoadThaiLineBreakDictionary(std::string(argv[1]) + ".missing") &&
                ThaiLineBreaks(fallback.first) == fallback.second,
            "a missing data file must preserve the built-in ICU dictionary");
        const auto firstPC = Paragraph(pangoWords.front());
        require(firstPC.second != fallback.second, "the fixture must distinguish ICU and TLWG");
        require(LoadThaiLineBreakDictionary(argv[1]), "the checked-in TLWG data file must load");
        std::size_t referenceCuts = 0;
        for (const auto marked : pangoWords) {
            const auto [paragraph, expected] = Paragraph(marked);
            require(ThaiLineBreaks(paragraph) == expected, "TLWG file must reproduce the PC fixture's boundary");
            referenceCuts += expected.size();
        }
        require(referenceCuts == 85, "the PC reference should exercise 85 internal lexical boundaries");
        std::ifstream source(argv[1], std::ios::binary);
        std::vector<uint8_t> damaged(std::istreambuf_iterator<char>{source}, {});
        require(damaged.size() > 16, "malformed dictionary test needs the valid source data");
        damaged[16] = 1;  // The first node offset must be zero.
        require(!SetThaiLineBreakDictionary(std::move(damaged)) &&
                ThaiLineBreaks(firstPC.first) == firstPC.second,
            "an invalid replacement must preserve the active dictionary");
        require(!SetThaiLineBreakDictionary(std::vector<uint8_t>(ThaiLineBreakDictionaryMaxBytes + 1)),
            "oversized dictionary must fail preflight");

        // Pango 1.52 and its Thai dictionary give these lexical boundaries.
        const std::vector<std::string> words = {"ครอบครัว", "ของ", "ฉัน", "กำลัง", "ทำ", "อาหาร", "เย็น", "ใน",
            "ครัว", "แล้ว", "เรา", "จะ", "กิน", "ข้าว", "ด้วย", "กัน"};
        std::string prose;
        std::vector<std::size_t> reference;
        for (int repetition = 0; repetition < 4; ++repetition) {
            for (const auto& word : words) {
                if (!prose.empty()) reference.push_back(prose.size());
                prose += word;
            }
        }
        require(ThaiLineBreaks(prose) == reference, "long Thai paragraph must retain its lexical breaks");
        const std::string prefix = "Olá 🙂 ";
        auto shifted = reference;
        for (auto& offset : shifted) offset += prefix.size();
        require(ThaiLineBreaks(prefix + prose + " trailer") == shifted,
            "Thai offsets must address UTF-8 bytes in the original paragraph");
        require(ThaiLineBreaks("A paragraph with 東京 and Ира").empty(),
            "non-Thai scripts must bypass the Thai dictionary");
        require(ThaiLineBreaks("กิ่").empty(), "a Thai word break may not split combining marks");

        const int maxWidth = TextWidthUTF8(TS1Size::S10, words[0] + words[1]) - 1;
        const auto lines = WrapUTF8(TS1Size::S10, prose, maxWidth);
        require(lines.size() > 4 && lines.front().Visual == words[0] && !lines.front().RightToLeft,
            "compact wrapper must choose a whole word before the line edge");
        std::string assembled;
        for (const auto& line : lines) {
            require(!line.Visual.empty() && !line.RightToLeft && TextWidthUTF8(TS1Size::S10, line.Visual) <= maxWidth,
                "every compact line must fit its viewport");
            if (!assembled.empty())
                require(std::binary_search(reference.begin(), reference.end(), assembled.size()),
                    "compact wrapper must prefer lexical boundaries over character edges");
            assembled += line.Visual;
        }
        require(assembled == prose, "Thai word wrapping must preserve original bytes");

        const std::string unknown = "ฌฌฌฌฌฌฌฌฌฌฌฌ";
        const auto fallbackLines = WrapUTF8(TS1Size::S10, unknown, TextWidthUTF8(TS1Size::S10, "ฌฌ"));
        assembled.clear();
        for (const auto& line : fallbackLines) assembled += line.Visual;
        require(fallbackLines.size() > 1 && assembled == unknown,
            "an unrecognized word longer than the viewport must still make progress");
        std::cout << "Thai paragraph " << prose.size() << " bytes, " << reference.size()
                  << " lexical breaks, " << lines.size() << " compact lines, TLWG " << referenceCuts
                  << "/85 PC cuts and ICU fallback\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
