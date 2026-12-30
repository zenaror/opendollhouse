// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "files/XA/XAFile.h"
#include "audio/SoundBuffer.h"
#include <algorithm>
#include <limits>

namespace FSO::Files::XA {
// Compressed bytes are immutable and shared. Each voice has its own predictor
// and cursor. No file access, locking or allocation in the mixer callback.
class VitaMonoStream final : public simaudio::AudioStream {
    std::shared_ptr<const std::vector<uint8_t>> bytes;
    int rate;
    size_t frames, pos = 0;
    int current = 0, previous = 0, a = 0, b = 0, shift = 0;
    VitaMonoStream(std::shared_ptr<const std::vector<uint8_t>> data, int hz, size_t count)
        : bytes(std::move(data)), rate(hz), frames(count) {}
public:
    static std::unique_ptr<VitaMonoStream> Open(std::shared_ptr<const std::vector<uint8_t>> data) {
        if (!data || data->size() <= 24) return {};
        const auto* p = data->data();
        if (p[0] != 'X' || p[1] != 'A' || p[10] != 1 || p[11] != 0) return {};
        const auto word = [](const uint8_t* q) {
            return uint32_t(q[0]) | uint32_t(q[1]) << 8 | uint32_t(q[2]) << 16 | uint32_t(q[3]) << 24;
        };
        const auto hz = word(p + 12);
        const size_t payload = data->size() - 24;
        if (hz < 8000 || hz > 48000 || payload > std::numeric_limits<size_t>::max() / 2) return {};
        const size_t available = (payload - (payload + 14) / 15) * 2;
        const auto declared = word(p + 4);
        const auto count = declared ? std::min(available, size_t(declared / 2)) : available;
        if (!count) return {};
        return std::unique_ptr<VitaMonoStream>(new VitaMonoStream(std::move(data), int(hz), count));
    }
    int Channels() const override { return 1; }
    int Rate() const override { return rate; }
    double DurationSeconds() const override { return double(frames) / rate; }
    bool Rewind() override { pos = 0; current = previous = 0; return true; }
    int Read(int16_t* out, int limit) override {
        if (limit <= 0) return 0;
        const size_t end = pos + std::min(frames - pos, size_t(limit));
        const int count = int(end - pos);
        while (pos < end) {
            const uint8_t* block = bytes->data() + 24 + (pos / 28) * 15;
            size_t n = pos % 28;
            if (!n) {
                const unsigned predictor = block[0] >> 4;
                a = int(XAFile::EATable[predictor]);
                b = int(XAFile::EATable[predictor + 4]);
                shift = 20 - (block[0] & 15);
            }
            const size_t stop = n + std::min(28 - n, end - pos);
            for (; n < stop; ++n, ++pos) {
                const int packed = block[1 + n / 2];
                const int nibble = (n & 1) ? packed & 15 : packed >> 4;
                const int delta = ((nibble ^ 8) - 8) * (1 << shift);
                const int next = (delta + current * a + previous * b + 128) >> 8;
                previous = current;
                current = std::clamp(next, -32768, 32767);
                *out++ = int16_t(current);
            }
        }
        return count;
    }
};
}
