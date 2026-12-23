/* SPDX-License-Identifier: MPL-2.0 */
// Exercise the real non-Pango service used by the other platform adapters.
#include "app/front/CompactText.h"
#include "app/front/ComplexText.h"
#include "app/front/FrontUI.h"
#include "app/ui/OriginalTextBackend.h"
#include "app/ui/OriginalPresentation.h"
#include "linux_text_renderer.hpp"
#include "neighborhood_presentation.hpp"
#include <stdexcept>
#include <iostream>
#include <algorithm>
static void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
int main(){try{
    const auto backend=simapp::original::GameFontTextBackend();
    const auto size=backend.measure("Família São João",14,14,0);
    require(size.width>0&&size.height>0,"font backend must measure accented labels");
    odh::RasterFrame frame;frame.width=240;frame.height=96;
    const std::array<uint8_t,4> sentinel{17,27,37,255};frame.pixels.assign(240*96,sentinel);
    odh_host::TextOverlayStyle style;style.x=8;style.y=10;style.width=220;style.height=48;
    style.padding=2;style.font_size_px=14;style.background={0,0,0,0};
    const auto result=backend.draw(frame,"Família São João",14,style);
    require(result.pixels_changed>0&&result.missing_glyphs==0,"portable labels must render without losing Portuguese accents");
    int top=96;
    for(unsigned y=0;y<frame.height;++y)for(unsigned x=0;x<frame.width;++x){
        const bool inside=x>=8&&x<228&&y>=10&&y<58;
        require(inside||frame.pixels[y*frame.width+x]==sentinel,"label paint must stay in its viewport");
        if(frame.pixels[y*frame.width+x]!=sentinel)top=std::min(top,int(y));
    }
    require(top>style.y+style.padding+3,"single-line labels must be vertically centered");
    // A retained glyph plan must keep the underlying image and blend order.
    simapp::original::EnableRetainedText(true);
    auto retained=frame;
    backend.draw(retained,"Família São João",14,style);
    auto moved=style;
    moved.x=-15;
    moved.y=32;
    odh::RasterFrame different=frame;
    for(size_t i=0;i<different.pixels.size();++i)
        different.pixels[i]={uint8_t(i),uint8_t(i/7),uint8_t(i/13),uint8_t(i/23)};
    auto reference=different;
    const auto cached=backend.draw(different,"Família São João",14,moved);
    require(simapp::original::GetRetainedTextStats().hits==1,"second text draw must reuse the glyph plan");
    simapp::original::EnableRetainedText(false);
    const auto uncached=backend.draw(reference,"Família São João",14,moved);
    require(different.pixels==reference.pixels&&cached.pixels_changed==uncached.pixels_changed&&
            cached.glyphs==uncached.glyphs&&cached.line_count==uncached.line_count,
            "retained glyph operations must reproduce the original clipped draw on a different backdrop");
    auto paint = [&](std::string_view text, uint8_t lang, size_t glyphs, size_t missing = 0) {
        std::fill(frame.pixels.begin(), frame.pixels.end(), sentinel);
        const auto decoded = backend.draw(frame, text, lang, style);
        require(decoded.pixels_changed > 0 && decoded.glyphs == glyphs && decoded.missing_glyphs == missing,
                "The real portable backend did not draw the expected Unicode glyphs");
        return frame.pixels;
    };
    const auto twoMissing = paint("??", 15, 2);
    const auto japanese = paint("東京", 15, 2);
    const auto simplified = paint("北京", 17, 2);
    const auto traditional = paint("臺北", 18, 2);
    const auto hangul = paint("서울", 20, 2);
    require(japanese != twoMissing && simplified != twoMissing && traditional != twoMissing &&
            hangul != twoMissing && japanese != simplified && traditional != hangul,
            "Different Unicode strings must paint their own masks, not question marks");
    const auto cyrillicInWesternUI = paint("Ира", 14, 3);
    require(cyrillicInWesternUI != paint("???", 14, 3) && cyrillicInWesternUI == paint("Ира", 13, 3),
            "A name must not be interpreted as a different script under a Western locale");
    require(paint("A𠀀B", 17, 3) != paint("A?B", 17, 3),
            "A supported supplementary character must reach the mask cache");
    require(paint("A\xCD\xB8" "B", 14, 3, 1) == paint("A?B", 14, 3),
            "An unassigned character must still be reported accurately");
    const auto hebrew = paint("שלום 123 Latin!", 12, 15);
    require(hebrew != paint("???? 123 Latin!", 12, 15),
            "The Hebrew text must not fall back to question marks");

    using namespace simapp::front;
    using simapp::Canvas;
    using simapp::FontId;
    for (const bool wrap : {false, true}) {
        const auto inkSide = [&](std::string_view text, uint8_t language) {
            odh::RasterFrame overlay;
            overlay.width = 320;
            overlay.height = 48;
            overlay.pixels.assign(320 * 48, sentinel);
            auto options = style;
            options.x = options.y = 0;
            options.width = 320;
            options.height = 48;
            options.wrap_lines = wrap;
            backend.draw(overlay, text, language, options);
            int left = 320, right = -1;
            for (size_t index = 0; index < overlay.pixels.size(); ++index) {
                if (overlay.pixels[index] == sentinel) continue;
                const int x = int(index % overlay.width);
                left = std::min(left, x);
                right = std::max(right, x);
            }
            if (left > 160) return 1;
            if (right >= 0 && right < 160) return -1;
            return 0;
        };
        require(inkSide("Alice", 1) == -1 && inkSide("שלום", 1) == 1 &&
                inkSide("Alice", 12) == 1 && inkSide("שלום", 12) == -1 &&
                inkSide("Alice שלום", 12) == 1,
                "Hebrew interface alignment must respect the paragraph direction in both layout modes");
        struct AlignmentCase { const char* Text; int Side; };
        for (const auto& sample : {
                AlignmentCase{"\u2067שלום\u2069 Alice", 1},
                AlignmentCase{"\u2066Alice\u2069 שלום", -1},
                AlignmentCase{"\u2066שלום\u2069 Alice", 1},
                AlignmentCase{"\u2067Alice\u2069 שלום", -1},
                AlignmentCase{"\u2068שלום\u2069 Alice", 1},
                AlignmentCase{"\u2068Alice\u2069 שלום", -1},
                AlignmentCase{"\u2069שלום Alice", 1},
                AlignmentCase{"\u202CAlice שלום", -1},
                AlignmentCase{"\u202AAlice שלום\u202C", -1},
                AlignmentCase{"\u202Aשלום Alice\u202C", -1},
                AlignmentCase{"\u202BAlice שלום\u202C", 1},
                AlignmentCase{"\u202Bשלום Alice\u202C", 1},
                AlignmentCase{"\u202DAlice שלום\u202C", -1},
                AlignmentCase{"\u202Dשלום Alice\u202C", -1},
                AlignmentCase{"\u202EAlice שלום\u202C", 1},
                AlignmentCase{"\u202Eשלום Alice\u202C", 1},
                AlignmentCase{"\u200EAlice שלום", -1},
                AlignmentCase{"\u200FAlice שלום", 1},
                AlignmentCase{"\u061CAlice שלום", 1}}) {
            require(inkSide(sample.Text, 1) == sample.Side && inkSide(sample.Text, 12) == -sample.Side,
                    "Overlay alignment must account for embeddings, overrides, and directional isolates");
        }
    }
    const auto neutralLines = WrapOverlayUTF8(TS1Size::S12, "123\nשלום\n456\nAlice\n789", 300);
    require(neutralLines.size() == 5 && neutralLines[0].RightToLeft &&
            neutralLines[1].RightToLeft && neutralLines[2].RightToLeft &&
            !neutralLines[3].RightToLeft && !neutralLines[4].RightToLeft,
            "Neutral lines must inherit the first direction or the preceding paragraph direction");
    const auto lineSeparators = WrapOverlayUTF8(TS1Size::S12, "123\u2028שלום\u2028Alice\u2028", 300);
    const auto paragraphSeparators = WrapOverlayUTF8(TS1Size::S12, "123\u2029שלום\u2029Alice\u2029", 300);
    require(lineSeparators.size() == 3 && lineSeparators[0].RightToLeft &&
            lineSeparators[1].RightToLeft && lineSeparators[2].RightToLeft &&
            paragraphSeparators.size() == 4 && paragraphSeparators[0].RightToLeft &&
            paragraphSeparators[1].RightToLeft && !paragraphSeparators[2].RightToLeft &&
            !paragraphSeparators[3].RightToLeft,
            "U+2028 continues the paragraph, while U+2029 resolves direction anew and keeps a final blank paragraph");
    auto longStyle = style;
    longStyle.width = 74;
    longStyle.wrap_lines = true;
    const std::string unbroken(199, 'W');
    const auto longExtent = backend.measure(unbroken, 1, longStyle.font_size_px, 70);
    std::fill(frame.pixels.begin(), frame.pixels.end(), sentinel);
    const auto firstTokenPage = backend.draw(frame, unbroken, 1, longStyle);
    const auto firstPixels = frame.pixels;
    longStyle.first_line = firstTokenPage.max_first_line;
    std::fill(frame.pixels.begin(), frame.pixels.end(), sentinel);
    const auto lastPage = backend.draw(frame, unbroken, 1, longStyle);
    require(firstTokenPage.line_count > 1 && longExtent.width <= 70 && firstTokenPage.has_more &&
            lastPage.visible_lines > 0 && lastPage.first_line == firstTokenPage.max_first_line &&
            !lastPage.has_more && frame.pixels != firstPixels,
            "A long ASCII token must break and remain reachable on the final page");
    // These are submitted as valid UTF-8 by the VM. The first samples form
    // a contextual ligature or conjunct. Spaces in the controls break it.
    struct ShapingCase {
        const char* Text;
        size_t Glyphs;
        const char* Separated;
        size_t SeparatedGlyphs;
    };
    for (const auto& sample : {
             ShapingCase{"سلام", 3, "س ل ا م", 7},
             ShapingCase{"क्षि", 2, "क ष ि", 6},
             ShapingCase{"ক্ষি", 2, "ক ষ ি", 6}}) {
        require(paint(sample.Text, 14, sample.Glyphs) !=
                paint(sample.Separated, 14, sample.SeparatedGlyphs),
                "Contextual shaping must reach the portable raster frame");
        const auto color = simapp::RGBA(255, 255, 255);
        Canvas direct(200, 28), wrapped(200, 28);
        const int advance = TextWidthUTF8(TS1Size::S12, sample.Text);
        const auto lines = WrapUTF8(TS1Size::S12, sample.Text, advance);
        require(lines.size() == 1 && TextWidthUTF8(TS1Size::S12, lines[0]) == advance &&
                TextUTF8(wrapped, TS1Size::S12, 4, 2, lines[0], color) ==
                    TextUTF8(direct, TS1Size::S12, 4, 2, sample.Text, color) &&
                wrapped.Px == direct.Px,
                "Wrapping and width measurement must use the same contextual glyphs as drawing");
        if (sample.Glyphs == 2) {
            const auto clipped = FitUTF8(TS1Size::S12, sample.Text, advance - 1);
            require(WrapUTF8(TS1Size::S12, sample.Text, advance - 1).size() == 1 &&
                    (clipped.empty() || clipped == "..."),
                    "A narrow panel must not split an Indic conjunct or detach its vowel");
        }
    }
    const auto mixedShaping = WrapUTF8(TS1Size::S12, "سلام (123) क्षि LATIN", 200);
    require(mixedShaping.size() == 1 && mixedShaping[0].RightToLeft &&
            mixedShaping[0].Visual.find("123") != std::string::npos &&
            mixedShaping[0].Visual.find("LATIN") != std::string::npos,
            "A line with mixed Arabic, Indic, Western digits and Latin must keep each directional run");
    const auto arabic = paint("سلام", 14, 3);
    int leftInk = int(frame.width), rightInk = -1;
    for (size_t pixel = 0; pixel < arabic.size(); ++pixel) {
        if (arabic[pixel] == sentinel) continue;
        const int x = int(pixel % frame.width);
        leftInk = std::min(leftInk, x);
        rightInk = std::max(rightInk, x);
    }
    require(leftInk > int(frame.width / 2) && rightInk - leftInk >= 18,
            "The unwrapped Arabic label must align to its RTL edge at a readable scale");
    Canvas wideGlyph(110, 40), clippedGlyph(24, 40);
    const auto white = simapp::RGBA(255, 255, 255);
    TextUTF8(wideGlyph, FontId::Title, 5, 5, "\uFDFD", white);
    TextUTF8(clippedGlyph, FontId::Title, -50, 5, "\uFDFD", white);
    bool pastCacheCell = false;
    for (int y = 0; y < clippedGlyph.Height; ++y) {
        for (int x = 0; x < clippedGlyph.Width; ++x) {
            const auto full = wideGlyph.Px[size_t(y) * wideGlyph.Width + x + 55];
            require(full == clippedGlyph.Px[size_t(y) * clippedGlyph.Width + x],
                    "Clipping an oversized Arabic glyph must preserve its visible pixels");
            pastCacheCell |= full != wideGlyph.Px.front();
        }
    }
    require(pastCacheCell, "An oversized Arabic glyph must paint beyond the fixed mask cell");
    for (const auto& sample : {std::pair{"بـب", "ب‌ـ‌ب"}, std::pair{"سـلام", "س‌ـ‌لام"},
                               std::pair{"ܫـܠܡܐ", "ܫ‌ـ‌ܠܡܐ"}}) {
        Canvas joined(160, 36), separated(160, 36), wrapped(160, 36);
        const int advance = TextUTF8(joined, TS1Size::S12, 0, 0, sample.first, white);
        TextUTF8(separated, TS1Size::S12, 0, 0, sample.second, white);
        const auto lines = WrapUTF8(TS1Size::S12, sample.first, advance);
        require(lines.size() == 1, "Joined tatweel did not fit its measured advance");
        TextUTF8(wrapped, TS1Size::S12, 0, 0, lines[0], white);
        require(joined.Px != separated.Px && joined.Px == wrapped.Px &&
                TextWidthUTF8(TS1Size::S12, sample.first) == advance,
                "Tatweel must join the surrounding run unless a join control explicitly breaks it");
    }
    Canvas initialJoiner(160, 36), initialNonJoiner(160, 36);
    TextUTF8(initialJoiner, TS1Size::S12, 0, 0, "ـ‍ܫ", white);
    TextUTF8(initialNonJoiner, TS1Size::S12, 0, 0, "ـ‌ܫ", white);
    require(initialJoiner.Px != initialNonJoiner.Px,
            "A joiner after initial tatweel must not render like a non-joiner in Syriac");
    for (const auto* input : {"ـ‍ܫ", "ـ‌ܫ", "ـَܫ"}) {
        const auto expectedRun = ShapeComplexRun(input, SBScriptSYRC, true, TextH(TS1Size::S12));
        require(expectedRun && !expectedRun->Glyphs.empty(), "Syriac control must shape");
        Canvas expected(160, 36), actual(160, 36);
        PaintComplexRun(expected, *expectedRun, SBScriptSYRC, 0, 0, white);
        TextUTF8(actual, TS1Size::S12, 0, 0, input, white);
        require(expected.Px == actual.Px,
                "Marks preceding the first script-specific letter must stay in the same tatweel run");
    }
    struct MissingMark {
        std::string_view Base, Marked, Separated;
        SBScript Script;
        bool RTL;
    };
    for (const auto& sample : {MissingMark{"𞤣‍𞤣", "𞤣َ‍𞤣", "𞤣َ‌𞤣", SBScriptADLM, true},
                               MissingMark{"𞤣‍𞤣", "𞤣́‍𞤣", "𞤣́‌𞤣", SBScriptADLM, true},
                               MissingMark{"ب‍ب", "ب᷀‍ب", "ب᷀‌ب", SBScriptARAB, true},
                               MissingMark{"क्षि", "क्षि᷀", {}, SBScriptDEVA, false},
                               MissingMark{"𞤣‍𞤣", "𞤣َ́‍𞤣", "𞤣َ́‌𞤣", SBScriptADLM, true},
                               MissingMark{"𞤣𞥄‍𞤣", "𞤣َ𞥄‍𞤣", "𞤣َ𞥄‌𞤣", SBScriptADLM, true},
                               MissingMark{"𞤣͏‍𞤣", "𞤣͏َ‍𞤣", "𞤣͏َ‌𞤣", SBScriptADLM, true}}) {
        constexpr auto size = TS1Size::S12;
        Canvas plain(160, 36), marked(160, 36), primary(160, 36), separated(160, 36), wrapped(160, 36);
        const int advance = TextUTF8(plain, size, 0, 0, sample.Base, white);
        require(TextUTF8(marked, size, 0, 0, sample.Marked, white) == advance &&
                TextWidthUTF8(size, sample.Marked) == advance,
                "An absent nonspacing mark must not advance or unshape the rest of a run");
        const auto run = ShapeComplexRun(sample.Marked, sample.Script, sample.RTL, TextH(size));
        require(run && !run->FallbackMarks.empty() && !CountUTF8Glyphs(sample.Marked).missing,
                "The fallback atlas must provide the absent mark");
        PaintComplexRun(primary, *run, sample.Script, 0, 0, white);
        require(primary.Px == plain.Px && marked.Px != primary.Px,
                "The fallback mark must add ink while preserving the native forms");
        if (!sample.Separated.empty()) {
            TextUTF8(separated, size, 0, 0, sample.Separated, white);
            require(separated.Px != marked.Px, "Fallback marks must preserve ZWJ/ZWNJ shaping differences");
        }
        const auto lines = WrapUTF8(size, sample.Marked, advance);
        require(lines.size() == 1 && FitUTF8(size, sample.Marked, advance) == sample.Marked,
                "A mark in the fallback face must preserve the logical text");
        TextUTF8(wrapped, size, 0, 0, lines.front(), white);
        require(wrapped.Px == marked.Px, "Measured line must paint with its fallback mark");
        const std::string extra = std::string(sample.Marked) + " ZZZZZ";
        require(FitUTF8(size, extra, advance + TextWidthUTF8(size, "...")) ==
                    std::string(sample.Marked) + "...",
                "Clipping must retain every byte of a fallback mark that fit before the ellipsis");
    }
    struct MarkBoundary {
        std::string_view Base, Marked, Separated;
    };
    for (const auto& sample : {MarkBoundary{"𞥑𞤣‍𞤣", "𞥑́𞤣‍𞤣", "𞥑́𞤣‌𞤣"},
                               MarkBoundary{"١ب‍ب", "١᷀ب‍ب", "١᷀ب‌ب"},
                               MarkBoundary{"ب؜‍ب", "ب؜᷀‍ب", "ب؜᷀‌ب"}}) {
        constexpr auto size = TS1Size::S12;
        Canvas base(160, 36), marked(160, 36), separated(160, 36);
        const auto advance = TextUTF8(base, size, 0, 0, sample.Base, white);
        require(TextUTF8(marked, size, 0, 0, sample.Marked, white) == advance &&
                TextWidthUTF8(size, sample.Marked) == advance,
                "A fallback mark following a digit or directional control is still nonspacing");
        TextUTF8(separated, size, 0, 0, sample.Separated, white);
        require(marked.Px != base.Px && marked.Px != separated.Px && !CountUTF8Glyphs(sample.Marked).missing,
                "A fallback mark at a cluster boundary must preserve the word's joining and remain visible");
    }
    for (const auto& [joinedText, separatedText] : {std::pair{"بܫ", "ب\u200Cܫ"},
                                                     std::pair{"ܫب", "ܫ\u200Cب"},
                                                     std::pair{"A\u200Dب", "A\u200Cب"},
                                                     std::pair{"1\u200Dب", "1\u200Cب"},
                                                     std::pair{"ב\u200Dب", "ב\u200Cب"},
                                                     std::pair{"بा\u200Dب", "بा\u200Cب"},
                                                     std::pair{"ب\U0001D165\u200Dب", "ب\U0001D165\u200Cب"},
                                                     std::pair{"ب\u0870\u200Dب", "ب\u0870\u200Cب"}}) {
        constexpr auto size = TS1Size::S12;
        Canvas joined(160, 36), separated(160, 36), wrapped(160, 36);
        const int width = TextUTF8(joined, size, 0, 0, joinedText, white);
        TextUTF8(separated, size, 0, 0, separatedText, white);
        require(joined.Px != separated.Px,
                "Shaping context must reach characters across font and bidirectional runs");
        require(TextWidthUTF8(size, joinedText) == width &&
                FitUTF8(size, joinedText, width) == joinedText,
                "Measuring and clipping must share the context used by the painter");
        const auto lines = WrapUTF8(size, joinedText, width);
        require(lines.size() == 1, "Measured joining text did not fit one line");
        TextUTF8(wrapped, size, 0, 0, lines.front(), white);
        require(wrapped.Px == joined.Px, "Wrapping dropped contextual shaping or fallback glyphs");
    }
    for (const std::string_view cluster : {"👍🏽", "🇧🇷", "👩‍👩‍👧‍👦", "👍🏽\u0301", "🇧🇷\u0301", "👩‍👩‍👧‍👦\u0301", "بा", "بः", "ب𝅥", "ب〮", " ́"}) {
        const std::string prefix = "WWWWWWWWWWWWA";
        const auto text = prefix + std::string(cluster) + "WWWWWB";
        const auto clusterBegin = prefix.size();
        const auto clusterEnd = clusterBegin + cluster.size();
        const auto boundary = [&](size_t byte) { return byte <= clusterBegin || byte >= clusterEnd; };
        constexpr auto size = TS1Size::S12;
        const int full = TextWidthUTF8(size, text);
        bool wrapsAtCluster = false, clipsAtCluster = false;
        for (int width = 1; width < full; ++width) {
            size_t bytes = 0;
            for (const auto& line : WrapUTF8(size, text, width)) {
                bytes += line.Logical.empty() ? line.Visual.size() : line.Logical.size();
                require(boundary(bytes), "Wrapping must not split an extended grapheme");
                wrapsAtCluster |= bytes == clusterBegin || bytes == clusterEnd;
            }
            require(bytes == text.size(), "A marked space may not be removed as wrapping whitespace");
            const auto fitted = FitUTF8(size, text, width);
            if (fitted.empty()) continue;
            require(fitted.size() >= 3 && fitted.substr(fitted.size() - 3) == "...",
                    "Overflowing grapheme control must be recut with an ellipsis");
            const auto retained = fitted.size() - 3;
            require(boundary(retained) && fitted.compare(0, retained, text, 0, retained) == 0,
                    "Clipping must keep a complete grapheme and preserve its original bytes");
            clipsAtCluster |= retained == clusterBegin || retained == clusterEnd;
        }
        require(wrapsAtCluster && clipsAtCluster, "Grapheme regression did not reach its wrapping and clipping edges");
    }
    for (const auto& [composed, separated] : {std::pair{"👍🏽", "👍\u200C🏽"},
                                                std::pair{"🇧🇷", "🇧\u200C🇷"},
                                                std::pair{"👩‍👩‍👧‍👦", "👩\u200C👩\u200C👧\u200C👦"}}) {
        constexpr auto size = TS1Size::S12;
        Canvas emoji(160, 36), split(160, 36), rtl(160, 36);
        const auto width = TextUTF8(emoji, size, 0, 0, composed, white);
        TextUTF8(split, size, 0, 0, separated, white);
        require(width == TextWidthUTF8(size, composed) && CountUTF8Glyphs(composed).visible == 1 &&
                !CountUTF8Glyphs(composed).missing && emoji.Px != split.Px,
                "Emoji ligatures must use a single sprite and keep the unjoined control distinct");
        Canvas marked(160, 36), markedSplit(160, 36), variation(160, 36);
        const auto withMark = std::string(composed) + "\u0301";
        const auto splitWithMark = std::string(separated) + "\u0301";
        const auto withVariation = std::string(composed) + "\uFE0F";
        require(TextUTF8(marked, size, 0, 0, withMark, white) == width && TextWidthUTF8(size, withMark) == width,
                "A combining mark must leave the composed emoji advance intact");
        TextUTF8(markedSplit, size, 0, 0, splitWithMark, white);
        require(marked.Px != emoji.Px && marked.Px != markedSplit.Px &&
                CountUTF8Glyphs(withMark).visible == 2 && !CountUTF8Glyphs(withMark).missing,
                "The emoji and its appended mark must both remain visible");
        require(TextUTF8(variation, size, 0, 0, withVariation, white) == width && variation.Px == emoji.Px &&
                CountUTF8Glyphs(withVariation).visible == 1,
                "An appended redundant emoji selector may not break composition");
        const auto phrase = std::string("ב") + composed + "ב";
        TextUTF8(rtl, size, 0, 0, phrase, white);
        const auto prefixWidth = TextWidthUTF8(size, "ב");
        const auto side = TextH(size);
        bool sameArt = true;
        for (int row = 0; row < side; ++row)
            for (int col = 0; col < side; ++col)
                sameArt &= rtl.Px[row * rtl.Width + prefixWidth + col] == emoji.Px[row * emoji.Width + col];
        require(CountUTF8Glyphs(phrase).visible == 3 && sameArt,
                "The RTL painter must preserve the composed emoji art");
    }
    constexpr auto emojiSize = TS1Size::S12;
    Canvas continuedFamily(160, 36), interruptedFamily(160, 36);
    const auto prefixFamily = "👩‍👩‍👧\u200C👦";
    const auto partialWidth = TextUTF8(continuedFamily, emojiSize, 0, 0, prefixFamily, white);
    TextUTF8(interruptedFamily, emojiSize, 0, 0, "👩\u200C👩\u200C👧\u200C👦", white);
    require(CountUTF8Glyphs(prefixFamily).visible == 2 &&
            partialWidth == TextWidthUTF8(emojiSize, "👩‍👩‍👧") + TextWidthUTF8(emojiSize, "👦") &&
            continuedFamily.Px != interruptedFamily.Px,
            "A trailing ZWNJ must keep the known family prefix and the following separate glyph");
    struct SelectorSample { const char* Base; const char* Variant; bool Same; };
    for (const auto& sample : {SelectorSample{"👩‍👩‍👧‍👦", "👩‍👩\uFE0F‍👧‍👦", true},
                               SelectorSample{"👩‍👩‍👧‍👦", "👩\uFE0F‍👩\uFE0F‍👧\uFE0F‍👦", true},
                               SelectorSample{"🐈‍⬛", "🐈\uFE0F‍⬛", true},
                               SelectorSample{"🏳‍🌈", "🏳\uFE0F‍🌈", true},
                               SelectorSample{"👩‍👩‍👧‍👦", "👩\uFE0F\uFE0F‍👩‍👧‍👦", false},
                               SelectorSample{"👩‍👩‍👧‍👦", "👩‍👩\uFE0E‍👧‍👦", false},
                               SelectorSample{"👩‍👩‍👧‍👦", "👩‍👩\u034F‍👧‍👦", false},
                               SelectorSample{"👩‍👩‍👧‍👦", "👩‍👩\u200C‍👧‍👦", false},
                               SelectorSample{"👩🏽‍⚕️", "👩🏽\uFE0F‍⚕️", false},
                               SelectorSample{"🇧🇷", "🇧\uFE0F🇷", false},
                               SelectorSample{"👍🏽", "👍\uFE0F🏽", false}}) {
        Canvas base(160, 36), variant(160, 36);
        const auto baseWidth = TextUTF8(base, emojiSize, 0, 0, sample.Base, white);
        const auto variantWidth = TextUTF8(variant, emojiSize, 0, 0, sample.Variant, white);
        require((base.Px == variant.Px) == sample.Same,
                "Only a valid emoji presentation selector may preserve the composed art");
        if (sample.Same) {
            require(baseWidth == variantWidth && TextWidthUTF8(emojiSize, sample.Variant) == variantWidth &&
                    CountUTF8Glyphs(sample.Variant).visible == 1 && !CountUTF8Glyphs(sample.Variant).missing,
                    "A selector inside a composed emoji must have no extra advance or glyph");
        }
    }
    Canvas hangulPrecomposed(160, 36), hangulDecomposed(160, 36), hangulMixed(160, 36);
    const int hangulWidth = TextUTF8(hangulPrecomposed, TS1Size::S12, 0, 0, "한글", white);
    TextUTF8(hangulDecomposed, TS1Size::S12, 0, 0, "한글", white);
    TextUTF8(hangulMixed, TS1Size::S12, 0, 0, "한글", white);
    const auto hangulCounts = CountUTF8Glyphs("한글");
    const auto hangulLines = WrapUTF8(TS1Size::S12, "한글", TextWidthUTF8(TS1Size::S12, "한"));
    require(hangulPrecomposed.Px == hangulDecomposed.Px && hangulDecomposed.Px == hangulMixed.Px &&
            hangulWidth == TextWidthUTF8(TS1Size::S12, "한글") &&
            hangulCounts.visible == 2 && !hangulCounts.missing && hangulLines.size() == 2 &&
            hangulLines[0].Visual == "한" && hangulLines[1].Visual == "글",
            "Hangul Jamo must compose for measurement and painting while wrapping preserves their bytes");
    for (const auto& sample : {std::pair{"မြန်မာ", size_t(6)}, std::pair{"ខ្មែរ", size_t(4)},
                               std::pair{"ສະບາຍດີ", size_t(7)}, std::pair{"བོད་ཡིག", size_t(7)},
                               std::pair{"ܫܠܡܐ", size_t(4)}, std::pair{"ᠮᠣᠩᠭᠣᠯ", size_t(6)},
                               std::pair{"ߒߞߏ", size_t(3)}, std::pair{"𞤀𞤣𞤤𞤢𞤥", size_t(5)},
                               std::pair{"ꦏꦿꦩ", size_t(2)}, std::pair{"ᬩᬮᬶ", size_t(3)}}) {
        const auto draw = paint(sample.first, 14, sample.second);
        Canvas direct(180, 32);
        require(TextUTF8(direct, TS1Size::S12, 0, 0, sample.first, white) ==
                    TextWidthUTF8(TS1Size::S12, sample.first) &&
                std::any_of(draw.begin(), draw.end(), [&](const auto& pixel) { return pixel != sentinel; }),
                "Contextual and reordered script runs must reach the actual portable painters");
    }
    for (const auto cluster : {"မြ", "ខ្មែ"}) {
        const int advance = TextWidthUTF8(TS1Size::S12, cluster);
        require(WrapUTF8(TS1Size::S12, cluster, advance - 1).size() == 1,
                "An emergency wrap must keep a reordered conjunct with its marks");
    }
    for (auto size : {TS1Size::S10, TS1Size::S14}) {
        Canvas canvas(160, 44);
        Canvas missing(160, 44);
        const auto color = simapp::RGBA(255, 255, 255);
        const int end = TextUTF8(canvas, size, 3, 0, "北京 서울 Ира", color);
        TextUTF8(missing, size, 3, 0, "?? ?? ???", color);
        require(end - 3 == TextWidthUTF8(size, "北京 서울 Ира") && canvas.Px != missing.Px,
                "The compact renderer must measure the same Unicode masks that it draws");
        require(TextWidthUTF8(size, "á") == TextWidthUTF8(size, "a"),
                "A combining acute accent must not add an advance");
    }
    require(TextWidthUTF8(FontId::Bold, "João") == simapp::TextWidth(FontId::Bold, "Jo\xE3o"),
            "The built-in Latin alphabet must preserve its authored advances");
    const auto compactLine = TextWidthUTF8(TS1Size::S10, "東京");
    const auto chineseLines = WrapUTF8(TS1Size::S10, "東京北京", compactLine);
    require(chineseLines.size() == 2 && chineseLines[0].Visual == "東京" && chineseLines[1].Visual == "北京",
            "Wrapping must split Chinese text at a complete UTF-8 boundary");
    // PangoLayout, auto-direction, exposes this visual sequence for the
    // same logical text. Reversing the entire string would scramble both runs.
    require(PortableVisualOrderUTF8("שלום 123 Latin!") == "!Latin 123 םולש",
            "Hebrew visual order must preserve number and Latin run order");
    require(PortableVisualOrderUTF8("(שָלום)") == "(םולשָ)",
            "The Hebrew combining mark must travel with its base and mirror brackets");
    const auto mixedParagraph = std::string("שלום 123 LATIN! אבג\nIndependent paragraph.");
    const int paragraphWidth = TextWidthUTF8(TS1Size::S10, "LATIN! אבג");
    const auto mixedLines = WrapUTF8(TS1Size::S10, mixedParagraph, paragraphWidth);
    require(mixedLines.size() >= 3 && mixedLines[0].RightToLeft && mixedLines[1].RightToLeft &&
            mixedLines[0].Visual == "123 םולש" && mixedLines[1].Visual == "גבא !LATIN" &&
            !mixedLines[2].RightToLeft, "A soft break must preserve the paragraph base and the next paragraph must reset it");
    require(PortableVisualOrderUTF8("LATIN! אבג") != mixedLines[1].Visual,
            "The comparison must detect the previous isolated-line algorithm");
    Canvas wrappedHebrew(210, 32), isolatedHebrew(210, 32);
    TextUTF8(wrappedHebrew, TS1Size::S10, 0, 0, mixedLines[1], simapp::RGBA(255, 255, 255));
    TextUTF8(isolatedHebrew, TS1Size::S10, 0, 0, "LATIN! אבג", simapp::RGBA(255, 255, 255));
    require(wrappedHebrew.Px != isolatedHebrew.Px, "The draw path must not resolve a wrapped line for a second time");
    auto ranges = backend.lines(mixedParagraph, 12, 10, paragraphWidth);
    require(ranges.size() == mixedLines.size() && ranges[1].top == ranges[0].bottom,
            "The editing viewport must use actual wrapped line ranges");
    std::cout << "Hebrew mixed paragraph preserved after a soft break, including punctuation and number order\n";
    // Pango/Noto Sans Thai has the same advances for all three strings.
    // Both marks lie over the base, with the tone above the vowel.
    auto renderThai = [](std::string_view text) {
        Canvas canvas(64, 36);
        TextUTF8(canvas, TS1Size::S16, 10, 2, text, simapp::RGBA(255, 255, 255));
        return canvas;
    };
    auto addedInk = [](const Canvas& before, const Canvas& after, int left = 0, int right = 64) {
        int minX=after.Width, maxX=-1, minY=after.Height, maxY=-1;
        for(int y=0;y<after.Height;++y) for(int x=left;x<std::min(right,after.Width);++x) {
            const auto pixel = size_t(y)*after.Width+x;
            if (after.Px[pixel]==before.Px[pixel]) continue;
            minX=std::min(minX,x); maxX=std::max(maxX,x);
            minY=std::min(minY,y); maxY=std::max(maxY,y);
        }
        return std::array<int,4>{minX,maxX,minY,maxY};
    };
    const auto thaiBase = renderThai("ก");
    const auto thaiVowel = renderThai("กิ");
    const auto thaiTone = renderThai("กิ่");
    const int thaiAdvance = TextWidthUTF8(TS1Size::S16, "ก");
    require(TextWidthUTF8(TS1Size::S16, "กิ่") == thaiAdvance, "Thai combining marks must have zero advance");
    const auto vowel = addedInk(thaiBase, thaiVowel), tone = addedInk(thaiVowel, thaiTone);
    require(vowel[0]>=10 && vowel[1]>=vowel[0] && vowel[1]<10+thaiAdvance &&
            tone[0]>=10 && tone[1]>=tone[0] && tone[1]<10+thaiAdvance && tone[3]<vowel[2],
            "The Thai upper vowel and tone must stack above the preceding base cell");
    const auto thaiOtherTone = renderThai("ก่");
    const auto saraAm = renderThai("ก่ำ");
    const auto standaloneTone = addedInk(thaiBase, thaiOtherTone);
    const auto saraDot = addedInk(thaiOtherTone, saraAm, 10, 10+thaiAdvance);
    const auto saraVowel = addedInk(thaiOtherTone, saraAm, 10+thaiAdvance);
    std::cout << "Thai base advance " << thaiAdvance << ", Sara Am distinct ink over base";
    for (int edge : saraDot) std::cout << ' ' << edge;
    std::cout << ", ink of following stroke";
    for (int edge : saraVowel) std::cout << ' ' << edge;
    std::cout << ", tone ink";
    for (int edge : standaloneTone) std::cout << ' ' << edge;
    std::cout << '\n';
    require(saraDot[0]<=saraDot[1] && saraDot[2]>standaloneTone[3] &&
            saraVowel[0]<=saraVowel[1] && saraVowel[2]>saraDot[3],
            "Sara Am must place its dot under the tone over the base and keep its following stroke");
    const auto vowelLine = WrapUTF8(TS1Size::S16, "กิ่", 1);
    const auto saraLine = WrapUTF8(TS1Size::S16, "ก่ำ", thaiAdvance);
    require(vowelLine.size() == 1 && vowelLine[0].Visual == "กิ่" &&
            saraLine.size() == 1 && saraLine[0].Visual == "ก่ำ",
            "A narrow Thai line must keep a vowel or tone with its consonant");
    style.width=60;style.height=30;style.wrap_lines=true;style.first_line=999;
    const auto scrolled=backend.draw(frame,"Uma casa para a família e os amigos",14,style);
    require(scrolled.line_count>1&&scrolled.first_line==scrolled.max_first_line&&!scrolled.has_more,
            "wrapped text must stop on the last full page");
    simapp::original::InstallTextBackendIfNeeded();
    const auto editLongDescription = [&] {
        FrontDialog details;
        Canvas field(800, 600);
        std::string initial;
        for (int row = 0; row < 14; ++row) initial += mixedParagraph + "\n";
        initial += "LATIN! אבג";
        std::string accepted;
        details.ShowLotDetails("Mixed text", initial, "Lot details", {"Save", "Cancel"},
            [&](int choice, const std::string&, const std::string& description) {
                if (choice == 0) accepted = description;
            });
        require(details.Draw(field), "Lot editor did not open");
        simapp::AppInput focus;
        focus.TouchDown = true;
        focus.TouchX = 260;
        focus.TouchY = 270;
        require(details.Update(focus) && details.WantsTextInput(), "Long description could not take focus");
        details.Draw(field);
        const auto last = field.Px;
        simapp::AppInput home;
        using Edit = simapp::AppInput::TextEvent;
        home.TextEvents = {{Edit::Type::Home, {}}};
        details.Update(home);
        field.Clear(simapp::RGBA(0,0,0));
        details.Draw(field);
        require(field.Px != last, "The focused viewport did not follow Home on the long wrapped description");
        simapp::AppInput edit;
        edit.TextEvents = {{Edit::Type::End, {}}, {Edit::Type::Left, {}}, {Edit::Type::Delete, {}},
                           {Edit::Type::Insert, "ת"}};
        details.Update(edit);
        simapp::AppInput save;
        save.Down = simapp::BTN_A;
        details.Update(save);
        const std::string expected = initial.substr(0, initial.size() - std::string("ג").size()) + "ת";
        require(accepted == expected, "Moving the caret in mixed text must preserve logical UTF-8 in the saved field");
        return accepted;
    };
    const auto referenceEdit = editLongDescription();
    const auto defaultBackend = odh_host::set_text_overlay_backend(backend);
    require(editLongDescription() == referenceEdit, "The portable fallback and PC must commit the same mixed text edit");
    {
        std::string description;
        for (int n = 0; n < 12; ++n) description += "abcdefghijklmnopqrstuvwxyz0123456789";
        FrontDialog details;
        Canvas field(800, 600);
        std::string accepted;
        details.ShowLotDetails("Lot", description, "Lot details", {"Save", "Cancel"},
            [&](int choice, const std::string&, const std::string& value) {
                if (choice == 0) accepted = value;
            });
        require(details.Draw(field) && details.ReadingArea().H > 0,
                "A long ASCII token must expose the lot description reading area");
        const auto first = field.Px;
        const auto readingArea = details.ReadingArea();
        simapp::AppInput scroll;
        scroll.WheelY = -100;
        scroll.TouchX = readingArea.X + 1;
        scroll.TouchY = readingArea.Y + 1;
        details.Update(scroll);
        field.Clear(simapp::RGBA(0, 0, 0));
        require(details.Draw(field) && field.Px != first,
                "Scrolling to the end of a long ASCII lot description must reveal more text");
        simapp::AppInput save;
        save.Down = simapp::BTN_A;
        details.Update(save);
        require(accepted == description, "Rendering and scrolling must preserve every byte saved by Lot Details");
    }
    odh_host::set_text_overlay_backend(defaultBackend);
    for (const auto& renderer : {defaultBackend, backend}) {
        odh_host::set_text_overlay_backend(renderer);
        for (const auto* separator : {"\u2028", "\u2029"}) {
            std::string description;
            for (int n = 0; n < 12; ++n) description += std::to_string(n) + separator;
            description += "END";
            for (const bool desktop : {true, false}) {
                FrontDialog details;
                Canvas field(desktop ? 800 : 400, desktop ? 600 : 240);
                std::string accepted;
                details.ShowLotDetails("Lot", desktop ? "" : description, "Lot details", {"Save", "Cancel"},
                    [&](int choice, const std::string&, const std::string& value) {
                        if (choice == 0) accepted = value;
                    });
                details.Draw(field);
                if (desktop) {
                    simapp::AppInput focus;
                    focus.TouchDown = true;
                    focus.TouchX = 260;
                    focus.TouchY = 270;
                    details.Update(focus);
                    require(details.WantsTextInput(), "Unicode description must accept focus");
                    simapp::AppInput insert;
                    insert.TextEvents = {{simapp::AppInput::TextEvent::Type::Insert, description}};
                    details.Update(insert);
                    focus.TouchY = 190;
                    details.Update(focus);
                }
                field.Clear(simapp::RGBA(0, 0, 0));
                details.Draw(field);
                require(!desktop || details.ReadingArea().H > 0, "Unicode lines must expose the desktop reading area");
                const auto first = field.Px;
                simapp::AppInput scroll;
                if (desktop) scroll.ReadingScroll = -100;
                else scroll.Down = simapp::BTN_DOWN;
                details.Update(scroll);
                field.Clear(simapp::RGBA(0, 0, 0));
                details.Draw(field);
                require(field.Px != first, "Unicode line and paragraph separators must enable description scrolling");
                simapp::AppInput save;
                save.Down = simapp::BTN_A;
                details.Update(save);
                require(accepted == description, "Scrolling and save must preserve Unicode separator bytes");
            }
        }
    }
    odh_host::set_text_overlay_backend(defaultBackend);
    std::cout << "Hebrew long edit: Home/End viewport and logical Left/Delete/Insert round-trip\n";
    FrontDialog dialog;
    Canvas desktop(800,600);
    std::string longNotice;
    for(int n=0;n<52;++n) longNotice += "Long notice paragraph " + std::to_string(n) + "\n";
    bool dismissed=false;
    dialog.Show("Scrollable notice",longNotice,{"OK"},[&](int){dismissed=true;});
    require(dialog.Draw(desktop) && dialog.ReadingArea().H>0,
            "A painted desktop modal with overflow must expose its reading body");
    const auto firstPage=desktop.Px;
    simapp::AppInput reading;
    reading.DesktopPointer=true;reading.TouchX=reading.TouchY=0;reading.ReadingScroll=-1;
    Canvas secondPage(800,600);
    require(dialog.Update(reading) && dialog.Draw(secondPage) && secondPage.Px!=firstPage && !dismissed,
            "Native reading input must move the modal even away from the controller cursor");
    dialog.Show("Short notice","One line",{"OK"},{});
    require(dialog.Draw(desktop) && dialog.ReadingArea().H==0,
            "A modal with no overflow must not acquire a portable reading gesture");
    Canvas dialogBackdrop(800,600);
    for(int y=0;y<600;++y)for(int x=0;x<800;++x)
        dialogBackdrop.Px[std::size_t(y)*800+x]=simapp::RGBA(x%251,y%239,(x+y)%241);
    auto background=simapp::original::Raster(dialogBackdrop);
    odh_host::NeighborhoodScenePlan scene{800,600,&background.pixels,{}, {}};
    odh_host::NeighborhoodAtlasFrame atlas{1,scene,scene.raster_region({0,0,800,52}),{}, {}};
    dialog.ShowConfirmation("Exit?","Do you want to exit?",{"OK","Cancel"},{});
    Canvas ordinary=dialogBackdrop;
    require(dialog.Draw(ordinary),"desktop confirmation must draw normally");
    int buttonX=0,buttonY=0,atlasX=0,atlasY=0;
    require(dialog.ButtonPos(0,buttonX,buttonY),"confirmation must expose its original button");
    require(dialog.DrawAtlas(atlas)&&atlas.dialog.has_value(),"atlas confirmation must produce a dialog tile");
    const auto& patch=*atlas.dialog;
    auto actual=background;
    for(int row=0;row<patch.box.height;++row)
        std::copy_n(patch.frame.pixels.data()+std::size_t(row)*patch.box.width,patch.box.width,
            actual.pixels.data()+std::size_t(row+patch.box.y)*800+patch.box.x);
    require(actual.pixels==simapp::original::Raster(ordinary).pixels&&dialog.ButtonPos(0,atlasX,atlasY)&&
        buttonX==atlasX&&buttonY==atlasY,"atlas confirmation must preserve pixels and button hit geometry");
    std::cout<<"Portable game-font labels, Latin and fallback glyph masks, UTF-8 wrapping, viewport and pagination passed\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
