// SPDX-License-Identifier: MPL-2.0
#include "files/formats/iff/chunks/VitaSpriteRuns.h"
#include "files/formats/iff/IffFile.h"
#include <stdexcept>

using namespace FSO::Files::Formats::IFF;
using namespace FSO::Files::Formats::IFF::Chunks;

static void require(bool ok) {
    if (!ok) throw std::runtime_error("SPR2 run contract failed");
}

static std::vector<uint8_t> sample(int width, int n, int flags) {
    st::Writer w(st::Endian::Little);
    w.WriteUInt16(width);
    w.WriteUInt16(4);
    w.WriteUInt32(flags);
    w.WriteUInt16(1);
    w.WriteUInt16(93); // Transparent index differs from the zero-filled row tail.
    w.WriteUInt32(0);
    w.WriteUInt16((4 << 13) | 2);
    for (int row = 0; row < 2; ++row) {
        const int bytes = 10 + 6 * n + 2 * (n & 1);
        w.WriteUInt16(bytes);
        for (int op : {1, 2, 3, 6}) {
            w.WriteUInt16((op << 13) | n);
            if (op == 3) continue;
            for (int i = 0; i < n; ++i) {
                if (op != 6) w.WriteByte(uint8_t(255 - i));
                w.WriteByte(uint8_t(i + 93));
                if (op == 2) w.WriteByte(uint8_t((i + row) & 31));
            }
            if (op != 1 && (n & 1)) w.WriteByte(0xab);
        }
    }
    w.WriteUInt16(5 << 13);
    return w.TakeArray();
}

int main() {
    require(!VitaSpriteRuns);
    PALT palette;
    IffFile iff;
    SPR2 parent;
    parent.ChunkParent = &iff;
    parent.DefaultPaletteID = 1;
    palette.ChunkID = 1;
    palette.ChunkProcessed = true;
    palette.Colors.resize(256);
    for (int i = 0; i < 256; ++i) palette.Colors[i].A = uint8_t(59 * i);
    iff.AddChunk(&palette);
    for (int flags : {1, 2, 3, 7}) {
        for (int n : {1, 2, 7, 8, 31, 32, 127, 256}) {
            for (int tail : {0, 3}) {
                const auto bytes = sample(n * 4 + tail, n, flags);
                st::Reader a(bytes), b(bytes);
                SPR2Frame generic(&parent), vita(&parent);
                VitaSpriteRuns = false;
                generic.ReadDeferred(1000, a);
                VitaSpriteRuns = true;
                vita.ReadDeferred(1000, b);
                require(a.pos() == bytes.size() && b.pos() == a.pos());
                require(generic.PalData == vita.PalData && generic.AlphaData == vita.AlphaData);
                require(generic.ZBufferData == vita.ZBufferData && generic.ZeroAlphaRunBits == vita.ZeroAlphaRunBits);
            }
        }
    }
    auto truncated = sample(12, 3, 7);
    truncated.resize(truncated.size() - 4);
    for (const auto& bytes : {sample(11, 3, 7), truncated}) {
        st::Reader input(bytes);
        SPR2Frame frame(&parent);
        bool rejected = false;
        try { frame.ReadDeferred(1000, input); }
        catch (const std::runtime_error&) { rejected = true; }
        require(rejected);
    }
}
