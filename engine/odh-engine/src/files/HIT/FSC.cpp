/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// Translated from FreeSims sims.files/HIT/FSC.cs
#include "files/HIT/FSC.h"
#include "files/HIT/HITText.h"
#include <charconv>
#include <limits>
#include <utility>

namespace FSO { namespace Files { namespace HIT {

namespace {

template<class T> T GridNumber(const std::string& field) {
    const auto value = Text::Trim(field);
    const auto* begin = value.data();
    const auto* end = begin + value.size();
    if (begin != end && *begin == '+') {
        ++begin;
        if (begin == end || *begin < '0' || *begin > '9')
            throw std::invalid_argument("Invalid FSC grid integer");
    }
    int32_t decoded = 0;
    const auto result = std::from_chars(begin, end, decoded);
    if (result.ec != std::errc{} || result.ptr != end ||
        decoded < std::numeric_limits<T>::min() || decoded > std::numeric_limits<T>::max())
        throw std::invalid_argument("FSC grid integer outside its field range");
    return static_cast<T>(decoded);
}

} // namespace

FSC FSC::ParseGridV7(const std::vector<uint8_t>& bytes) {
    const auto lines = Text::ReadLines(bytes);
    FSC score;
    if (lines.empty() || Text::Trim(lines.front()) != "version 7")
        throw std::invalid_argument("Expected FSC version 7");
    score.VersionCode = "version 7";
    size_t cursor = 1;
    auto nextFields = [&]() -> std::vector<std::string> {
        while (cursor < lines.size()) {
            const auto& line = lines[cursor++];
            const auto text = Text::Trim(line);
            if (text.empty() || text.front() == '#' || text == "cells") continue;
            auto fields = Text::Split(line, '\t');
            // The Magic Town grid pads some rows with empty trailing columns.
            while (!fields.empty() && fields.back().empty()) fields.pop_back();
            return fields;
        }
        return {};
    };
    const auto header = nextFields();
    if (header.size() != 15) throw std::invalid_argument("Invalid FSC grid header");
    uint16_t* values[] = { &score.MasterVolume, &score.Priority, &score.Min, &score.Max,
        &score.Rows, &score.Columns, &score.Tempo, &score.BPB, &score.SelX, &score.SelY,
        &score.QuanX, &score.QuanY, &score.DiffX, &score.DiffY };
    for (size_t i = 0; i < 14; ++i) *values[i] = GridNumber<uint16_t>(header[i + 1]);
    if (score.Rows < 1 || score.Rows > 64 || score.Columns < 1 || score.Columns > 64 ||
        !score.Tempo || !score.BPB || score.Min > score.Max)
        throw std::invalid_argument("Invalid FSC grid dimensions or timing");

    const size_t total = size_t(score.Rows) * score.Columns;
    score.Notes.reserve(total);
    for (size_t index = 0; index < total; ++index) {
        const auto cell = nextFields();
        if (cell.size() != 20) throw std::invalid_argument("Invalid or missing FSC grid cell");
        const auto number = [&](size_t column) { return GridNumber<uint16_t>(cell[column]); };
        FSCNote note;
        note.Volume = number(1);
        note.Rand = number(2) != 0;
        note.LRPan = number(3);
        note.FBPan = number(4);
        note.Rand2 = number(5) != 0;
        note.Fin = number(6);
        note.FOut = number(7);
        note.dly = number(8);
        note.Rand3 = number(9) != 0;
        note.Loop = number(10);
        note.Loop2 = number(11) != 0;
        note.Quant = number(12);
        note.Prob = number(13);
        note.pitchL = GridNumber<int16_t>(cell[14]);
        note.pitchR = GridNumber<int16_t>(cell[15]);
        note.Fast = number(16) != 0;
        note.GroupID = number(17);
        note.Stereo = number(18) != 0;
        auto filename = Text::Trim(cell[19]);
        if (filename.empty() || filename == "." || filename == ".." ||
            filename.find_first_of("/\\:") != std::string::npos || filename.find('\0') != std::string::npos)
            throw std::invalid_argument("Invalid FSC sample filename");
        if (Text::ToLower(filename) != "none") note.Filename = std::move(filename);
        score.Notes.push_back(std::move(note));
    }
    if (!nextFields().empty()) throw std::invalid_argument("Unexpected FSC grid cell");
    return score;
}

FSC::FSC(const std::vector<uint8_t>& Filedata)
{
    ReadFile(Filedata);
}

FSC::FSC(const std::string& Filepath)
{
    ReadFile(Text::ReadAllBytes(Filepath));
}

void FSC::ReadFile(const std::vector<uint8_t>& stream)
{
    auto lines = Text::ReadLines(stream);
    size_t li = 0;
    auto ReadLine = [&]() -> std::string { return li < lines.size() ? lines[li++] : std::string(); };
    auto U16 = [](const std::string& s) -> uint16_t { int32_t v = 0; Text::TryParseInt(s, v); return (uint16_t)v; };
    auto S16 = [](const std::string& s) -> int16_t { int32_t v = 0; Text::TryParseInt(s, v); return (int16_t)v; };

    Notes.clear();
    VersionCode = ReadLine();
    auto line = ReadLine();

    while (Text::StartsWith(line, "#") && li < lines.size())
        line = ReadLine();

    //Header
    auto Head = Text::Split(line, '\t');
    while (Head.size() < 15) Head.push_back("0");
    MasterVolume = U16(Head[1]);
    Priority = U16(Head[2]);
    Min = U16(Head[3]);
    Max = U16(Head[4]);
    Rows = U16(Head[5]);
    Columns = U16(Head[6]);
    Tempo = U16(Head[7]);
    BPB = U16(Head[8]);
    SelX = U16(Head[9]);
    SelY = U16(Head[10]);
    QuanX = U16(Head[11]);
    QuanY = U16(Head[12]);
    DiffX = U16(Head[13]);
    DiffY = U16(Head[14]);

    line = ReadLine();

    while ((Text::StartsWith(line, "#") || Text::StartsWith(line, "cells")) && li < lines.size())
        line = ReadLine();

    while (li < lines.size()) //read notes
    {
        auto line2 = ReadLine();
        auto Values = Text::Split(line2, '\t');
        if (!Text::StartsWith(line, "#") && Values.size() == 20)
        {
            FSCNote n;
            n.Volume = U16(Values[1]);
            n.Rand = Values[2] != "0";
            n.LRPan = U16(Values[3]);
            n.FBPan = U16(Values[4]);
            n.Rand2 = Values[5] != "0";

            n.Fin = U16(Values[6]);
            n.FOut = U16(Values[7]);
            n.dly = U16(Values[8]);
            n.Rand3 = Values[9] != "0";
            n.Loop = U16(Values[10]);

            n.Loop2 = Values[11] != "0";
            n.Quant = U16(Values[12]);
            n.Prob = U16(Values[13]);
            n.pitchL = S16(Values[14]);
            n.pitchR = S16(Values[15]);

            n.Fast = Values[16] != "0";
            n.GroupID = U16(Values[17]);
            n.Stereo = Values[18] != "0";
            n.Filename = Values[19];
            Notes.push_back(n);
        }
    }
}

}}} // namespace FSO::Files::HIT
