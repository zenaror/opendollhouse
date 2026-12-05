/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims audio — the software mixer: N voices of in-memory sounds or streams, cubic (Catmull-Rom) resampling
// to one output rate (32728 Hz = the 3DS DSP rate; any rate on the host), per-voice volume/pan with click-free
// ramps, four volume groups (HITVolumeGroup: FX, MUSIC, VOX, AMBIENCE), stereo s16 output.
//
// Threading: the game thread starts/stops/updates voices; Mix() runs where the platform wants it (the 3DS backend's
// audio thread, or inline on the host). Every public method takes the lock the backend installs with SetLock()
// (no lock by default = single threaded).
#pragma once
#include <cstdint>
#include <memory>
#include <vector>
#include "audio/SoundBuffer.h"

namespace simaudio {

class AudioMixer {
public:
    enum Group { GroupSFX = 0, GroupMusic = 1, GroupVox = 2, GroupAmbience = 3, GroupCount = 4 };
    enum class GainCurve { Linear, Hit };

    explicit AudioMixer(int outputRate = 32728, int maxVoices = 32);
    ~AudioMixer();

    int OutputRate() const { return _Rate; }
    int MaxVoices() const { return (int)_Voices.size(); }

    /// Plays a decoded sound. Returns a voice handle (> 0), or 0 when no voice is free / buf is empty.
    int Play(SoundBufferPtr buf, float volume, float pan, bool loop, int group, float pitch = 1.0f,
             GainCurve curve = GainCurve::Linear);
    /// Plays a stream (decoded in chunks while mixing). Takes ownership.
    int PlayStream(std::unique_ptr<AudioStream> stream, float volume, float pan, bool loop, int group,
                   GainCurve curve = GainCurve::Linear);

    void Stop(int voice);            // fades out over ~2 ms (no click) and frees the voice
    void FadeHitMusicSlow(int voice); // retail HIT FadeAndKillTrackSlow envelope
    void FadeHitObject(int voice, float sourceVolume, float baseVolume, float pan);
    void SetObjectFadesPaused(bool paused);
    void StopObjectFades();
    void StopGroup(int group);
    void StopAll();
    bool IsPlaying(int voice) const; // true until the sound ends or is stopped (paused voices count as playing)
    void SetVolumePan(int voice, float volume, float pan);
    void SetPaused(int voice, bool paused);
    void SetLooping(int voice, bool loop);
    /// Seconds played so far (source time), -1 if the handle is dead.
    double Position(int voice) const;

    void SetGroupVolume(int group, float v);
    float GroupVolume(int group) const;
    void SetMasterVolume(float v);
    float MasterVolume() const { return _Master; }

    /// Mixes `frames` stereo frames into out (interleaved L,R s16).
    void Mix(int16_t* out, int frames);

    int ActiveVoices() const;
    // The asynchronous portable backends opt in before starting their callback.
    // Keep one extra decoded chunk per streaming voice for short storage windows.
    void SetStreamReadAhead(bool enabled) noexcept { _StreamReadAhead = enabled; }

    // Between completed host frames, try to exclude decoder storage operations.
    // An ongoing refill defers the reservation. Buffered streams and resident
    // effects can keep mixing while no decoder may read, rewind or close.
    template <class Work>
    bool WithExclusiveStorage(Work&& work) noexcept {
        if (!ReserveStreamWindow()) return false;
        struct Window {
            AudioMixer& Mixer;
            ~Window() { Mixer.ReleaseStreamWindow(); }
        } release{*this};
        return work();
    }
    uint64_t FramesMixed() const { return _FramesMixed; }
    /// Peak |sample| of the last Mix call (0..32767), for meters/tests.
    int LastPeak() const { return _LastPeak; }

    typedef void (*LockFn)(void* ctx);
    using TryLockFn = bool (*)(void* ctx);
    void SetLock(LockFn lock, LockFn unlock, void* ctx, TryLockFn tryLock = nullptr) {
        _Lock = lock; _Unlock = unlock; _LockCtx = ctx; _TryLock = tryLock;
    }

    struct Guard {
        const AudioMixer& M;
        explicit Guard(const AudioMixer& m, bool tryOnly = false) : M(m) {
            if (!M._Lock) return;
            if (tryOnly) Held = M._TryLock && M._TryLock(M._LockCtx);
            else { M._Lock(M._LockCtx); Held = true; }
        }
        ~Guard() { if (Held && M._Unlock) M._Unlock(M._LockCtx); }
        bool Acquired() const { return Held || !M._Lock; }
    private:
        bool Held = false;
    };

private:
    struct Voice;
    std::vector<std::unique_ptr<Voice>> _Voices;
    std::vector<int32_t> _Acc;
    int _Rate;
    float _Groups[GroupCount] = { 1, 1, 1, 1 };
    float _Master = 1.0f;
    uint64_t _FramesMixed = 0;
    int _LastPeak = 0;
    uint16_t _NextGen = 1;
    LockFn _Lock = nullptr, _Unlock = nullptr;
    TryLockFn _TryLock = nullptr;
    void* _LockCtx = nullptr;
    bool _StreamWindowReserved = false;
    bool _StreamReadAhead = false;

    Voice* Find(int handle) const;
    int HitFadeClockPhase() const;
    void SetVoicePaused(Voice& voice, bool paused);
    int Start(Voice* v, int group, float volume, float pan, bool loop);
    void TargetGains(Voice* v) const;
    void MixVoice(Voice* v, int32_t* acc, int frames);
    void MixFadingVoice(Voice* v, int frames);
    void RetireVoice(Voice* v);
    bool RefillStream(Voice* v);
    bool ReserveStreamWindow();
    void ReleaseStreamWindow();
};

}
