// SPDX-License-Identifier: MPL-2.0
#include "audio/AudioMixer.h"
#include "files/XA/VitaMonoStream.h"
#include <array>
#include <cstdio>
#include <random>

using namespace FSO::Files::XA;
using namespace simaudio;

static bool compare(std::vector<uint8_t> input) {
    auto bytes = std::make_shared<const std::vector<uint8_t>>(std::move(input));
    XAFile original(*bytes);
    auto stream = VitaMonoStream::Open(bytes);
    if (!original.SampleCount()) return !stream;
    if (!stream || stream->Channels() != 1 || stream->Rate() != int(original.SampleRate()) ||
        stream->DurationSeconds() != double(original.SampleCount()) / original.SampleRate()) return false;
    std::array<int16_t, 2049> chunk{};
    size_t pos = 0;
    constexpr int lengths[] = {1, 27, 2, 2049, 13, 2048};
    for (int part = 0; ; ++part) {
        const int n = stream->Read(chunk.data(), lengths[part % 6]);
        if (n == 0) break;
        if (n < 0 || pos + n > original.SampleCount() ||
            !std::equal(chunk.begin(), chunk.begin() + n, original.Samples() + pos)) return false;
        pos += n;
    }
    if (pos != original.SampleCount() || !stream->Rewind()) return false;
    auto buffer = std::make_shared<SoundBuffer>();
    buffer->Rate = stream->Rate();
    buffer->Samples.assign(original.Samples(), original.Samples() + pos);
    AudioMixer whole(48000), windowed(48000);
    const int a = whole.Play(buffer, .9f, .1f, false, AudioMixer::GroupVox);
    const int b = windowed.PlayStream(std::move(stream), .9f, .1f, false, AudioMixer::GroupVox);
    if (!a || !b) return false;
    std::array<int16_t, 1024> left{}, right{};
    for (size_t i = 0; i < pos * 6 + 1024; i += 512) {
        whole.Mix(left.data(), 512);
        windowed.Mix(right.data(), 512);
        if (left != right || whole.IsPlaying(a) != windowed.IsPlaying(b)) return false;
        if (!whole.IsPlaying(a)) return true;
    }
    return false;
}

int main() {
    std::mt19937 rng(7);
    for (unsigned i = 0; i < 96; ++i) {
        // Incomplete blocks, odd declared sizes, padding and multiple mixer refills.
        std::vector<uint8_t> data(25 + i + (i >= 32 ? 8192 : 0));
        data[0] = 'X'; data[1] = 'A'; data[10] = 1;
        data[12] = 0x22; data[13] = 0x56;
        if (i % 2) data[4] = uint8_t(i);
        for (size_t j = 24; j < data.size(); ++j) data[j] = uint8_t(rng());
        if (!compare(data)) {
            std::fprintf(stderr, "XA mismatch at case %u\n", i);
            return 1;
        }
        data[10] = 2;
        if (VitaMonoStream::Open(std::make_shared<const std::vector<uint8_t>>(data))) return 1;
    }
    return 0;
}
