// SPDX-License-Identifier: MPL-2.0
// Optional Linux test with an installed TS1 Complete data root. Build the
// entire engine with -DODH_VITA_XA_PREVIEW so Audio has the same layout.
#include "content/Audio.h"
#include <algorithm>
#include <array>
#include <cstdio>

int main(int argc, char** argv) {
    using FSO::Content::Audio;
    if (argc != 2) return 1;
    constexpr size_t budget = 64 * 1024;
    auto* audio = Audio::Init(argv[1], budget);
    if (!audio) return 2;
    auto fountain = audio->VitaOneShot(1345, nullptr);
    if (!fountain || !audio->CacheBytes()) return 3;
    const auto used = audio->CacheBytes();
    auto second = audio->VitaOneShot(1345, nullptr);
    if (!second || audio->CacheBytes() != used) return 4;

    std::array<int16_t, 512> x{}, y{};
    if (fountain->Read(x.data(), 512) != 512) return 5;
    // The two packed sounds cannot both fit. The evicted stream must
    // survive and its cursor must be independent of the first voice.
    auto aquarium = audio->VitaOneShot(1231, nullptr);
    if (!aquarium || audio->CacheBytes() > budget || second->Read(y.data(), 512) != 512 || x != y) return 6;

    // A looping consumer requests PCM for the same archive entry.
    auto pcm = audio->GetSFX(1231);
    if (!pcm || pcm->Channels != 1 || audio->VitaOneShot(1231, nullptr)) return 7;
    // The two show voices exceed both the regular streaming limit and
    // this test's cache. Compare independent streams against full PCM.
    if (Audio::StreamLongMonoXA) return 10;
    for (const auto id : {113473u, 112484u}) {
        if (audio->VitaOneShot(id, nullptr)) return 11;
        // An oversized decoded sample may occupy the sole LRU entry.
        // A stream larger than the budget must leave that entry untouched.
        const auto beforeVoice = audio->CacheBytes();
        Audio::StreamLongMonoXA = true;
        auto voice = audio->VitaOneShot(id, nullptr);
        Audio::StreamLongMonoXA = false;
        if (!voice || audio->CacheBytes() != beforeVoice) return 12;
        auto full = audio->GetSFX(id);
        if (!full || full->Channels != 1 || full->Rate != voice->Rate()) return 13;
        for (const int block : {127, 512}) {
            if (!voice->Rewind()) return 14;
            size_t offset = 0;
            for (int n; (n = voice->Read(x.data(), block)) > 0; offset += n) {
                if (offset + n > full->Frames() ||
                    !std::equal(x.begin(), x.begin() + n, full->Samples.begin() + offset)) return 15;
            }
            if (offset != full->Frames()) return 16;
            std::printf("XA %u block %d matched %zu frames\n", id, block, offset);
        }
    }
    Audio::Shutdown();
    size_t count = 0;
    for (int n; (n = aquarium->Read(x.data(), 512)) > 0; count += n) {
        if (count + n > pcm->Frames() ||
            !std::equal(x.begin(), x.begin() + n, pcm->Samples.begin() + count)) return 8;
    }
    if (count != pcm->Frames()) return 9;
    std::printf("XA cache eviction and PCM conversion matched %zu frames\n", count);
}
