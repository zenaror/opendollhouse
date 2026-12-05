/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims audio — the software mixer.
#include "audio/AudioMixer.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace simaudio {

static const int kStreamWindow = 2048; // frames decoded per stream refill
static const int kRampFrames = 64;     // volume ramp length (~2 ms) for starts of changes / stops
static constexpr int kHitVolumeMax = 1024;
static constexpr int kHitFadeHz = 50;
static constexpr int kSlowFadeStep = 3;
static constexpr int kObjectFadeStep = 100;

static int HitAttenuation(int volume) {
    return volume == 0 ? -10000 : 4000 * volume / kHitVolumeMax - 4000;
}

static int HitVolume(float gain) {
    return int(std::clamp(gain, 0.0f, 1.0f) * kHitVolumeMax);
}

struct AudioMixer::Voice {
    bool Active = false;
    bool Paused = false;
    bool Loop = false;
    bool Stopping = false;  // fading out, then freed
    uint16_t Gen = 0;
    int Group = 0;
    float Volume = 1.0f, Pan = 0.0f;
    GainCurve Curve = GainCurve::Linear;
    int FadeVolume = -1;
    int SlowFadeStartVolume = kHitVolumeMax;
    int FadePhase = 0;
    bool ObjectFade = false;
    // source
    SoundBufferPtr Buf;
    std::unique_ptr<AudioStream> Stream;
    std::vector<int16_t> Window;  // stream: decoded frames [0, WinFrames)
    int WinFrames = 0;
    bool StreamEnded = false;
    bool StreamWaiting = false;
    int StreamFadeOut = 0;
    int32_t LastStreamL = 0, LastStreamR = 0;
    const int16_t* Data = nullptr;
    size_t Frames = 0;
    int Channels = 1, SrcRate = 22050;
    uint64_t Pos = 0;   // 32.32 fixed point, in source frames (relative to the window for streams)
    uint64_t Step = 0;  // 32.32 source frames per output frame (no long-term drift)
    uint64_t StreamBase = 0; // stream: source frames dropped from the window so far
    // gains (Q14), current and target
    int32_t GL = 0, GR = 0, TL = 0, TR = 0;
    bool Fresh = true;

    void Clear() {
        Active = Paused = Loop = Stopping = false;
        Curve = GainCurve::Linear;
        FadeVolume = -1;
        FadePhase = 0;
        ObjectFade = false;
        Buf.reset(); Stream.reset();
        Window.clear(); Window.shrink_to_fit();
        WinFrames = 0; StreamEnded = StreamWaiting = false; StreamFadeOut = 0;
        LastStreamL = LastStreamR = 0;
        Data = nullptr; Frames = 0; Pos = 0; StreamBase = 0; Fresh = true;
    }
};

AudioMixer::AudioMixer(int outputRate, int maxVoices) : _Rate(outputRate) {
    for (int i = 0; i < maxVoices; i++) _Voices.emplace_back(new Voice());
}

AudioMixer::~AudioMixer() {}

AudioMixer::Voice* AudioMixer::Find(int handle) const {
    if (handle <= 0) return nullptr;
    int idx = handle & 0xFF;
    uint16_t gen = (uint16_t)((handle >> 8) & 0xFFFF);
    if (idx >= (int)_Voices.size()) return nullptr;
    Voice* v = _Voices[idx].get();
    return (v->Active && v->Gen == gen) ? v : nullptr;
}

void AudioMixer::TargetGains(Voice* v) const {
    float g = v->Volume * _Groups[v->Group];
    if (v->Curve == GainCurve::Hit) {
        int volume = HitVolume(g);
        if (v->ObjectFade) {
            const int external = v->FadeVolume * HitVolume(_Groups[v->Group]) / kHitVolumeMax;
            volume = external * HitVolume(v->Volume) / kHitVolumeMax;
        } else if (v->FadeVolume >= 0) {
            // Track 515 multiplies its current fade level by the live external
            // gain before converting to hundredths of a decibel.
            volume = v->FadeVolume * volume / kHitVolumeMax;
        }
        g = volume ? std::pow(10.0f, HitAttenuation(volume) / 2000.0f) : 0.0f;
    }
    g *= _Master;
    if (g < 0) g = 0;
    if (g > 4) g = 4;
    if (v->Curve == GainCurve::Linear && v->FadeVolume >= 0) {
        // Retail maps the effective HIT volume to hundredths of a dB. Apply the change in dB
        // relative to the starting level. Keep the taper independent of later slider
        // movement so lowering the music volume cannot make a fading song louder.
        const int initial = v->SlowFadeStartVolume;
        const int current = v->FadeVolume * initial / kHitVolumeMax;
        g *= std::pow(10.0f, (HitAttenuation(current) - HitAttenuation(initial)) / 2000.0f);
    }
    float pan = std::max(-1.0f, std::min(1.0f, v->Pan));
    // balance law: centre = unity on both sides, a hard pan silences the far side
    float l = pan > 0 ? 1.0f - pan : 1.0f;
    float r = pan < 0 ? 1.0f + pan : 1.0f;
    v->TL = (int32_t)(g * l * 16384.0f);
    v->TR = (int32_t)(g * r * 16384.0f);
    if (v->Stopping) v->TL = v->TR = 0;
}

int AudioMixer::Start(Voice* v, int group, float volume, float pan, bool loop) {
    // caller holds the lock and has filled the source fields
    int idx = -1;
    for (size_t i = 0; i < _Voices.size(); i++) if (_Voices[i].get() == v) idx = (int)i;
    v->Active = true;
    v->Paused = false;
    v->Stopping = false;
    v->Loop = loop;
    v->Group = (group >= 0 && group < GroupCount) ? group : GroupSFX;
    v->Volume = volume;
    v->Pan = pan;
    v->Pos = 0;
    v->StreamBase = 0;
    v->Step = ((uint64_t)v->SrcRate << 32) / (uint64_t)_Rate;
    v->Fresh = true;
    TargetGains(v);
    v->GL = v->TL; v->GR = v->TR; // start at the target: keeps the attack of short sounds
    if (++_NextGen == 0) _NextGen = 1;
    v->Gen = _NextGen;
    return (int)(((uint32_t)v->Gen << 8) | (uint32_t)idx);
}

int AudioMixer::Play(SoundBufferPtr buf, float volume, float pan, bool loop, int group, float pitch,
                     GainCurve curve) {
    if (!buf || buf->Frames() == 0) return 0;
    Guard g(*this);
    for (auto& vp : _Voices) {
        Voice* v = vp.get();
        if (v->Active || (_StreamWindowReserved && v->Stream)) continue;
        v->Clear();
        v->Buf = buf;
        v->Data = buf->Samples.data();
        v->Frames = buf->Frames();
        v->Channels = buf->Channels;
        v->Curve = curve;
        v->SrcRate = (int)(buf->Rate * (pitch > 0 ? pitch : 1.0f));
        return Start(v, group, volume, pan, loop);
    }
    return 0;
}

int AudioMixer::PlayStream(std::unique_ptr<AudioStream> stream, float volume, float pan, bool loop, int group,
                           GainCurve curve) {
    if (!stream) return 0;
    Guard g(*this);
    if (_StreamWindowReserved) return 0;
    for (auto& vp : _Voices) {
        Voice* v = vp.get();
        if (v->Active) continue;
        v->Clear();
        v->Curve = curve;
        v->Channels = stream->Channels();
        v->SrcRate = stream->Rate();
        v->Stream = std::move(stream);
        const int capacity = (_StreamReadAhead ? 2 : 1) * kStreamWindow + 8;
        v->Window.assign(size_t(capacity) * v->Channels, 0);
        v->WinFrames = 0;
        int h = Start(v, group, volume, pan, loop);
        RefillStream(v);
        return h;
    }
    return 0;
}

bool AudioMixer::RefillStream(Voice* v) {
    // keeps the frames the interpolator still needs (idx-1 .. end) and decodes the next chunk after them
    int keep = 0;
    int ch = v->Channels;
    if (v->WinFrames > 0) {
        size_t idx = (size_t)(v->Pos >> 32);
        if (idx >= (size_t)v->WinFrames) idx = (size_t)v->WinFrames - 1;
        size_t from = idx > 0 ? idx - 1 : 0;
        keep = v->WinFrames - (int)from;
        if (keep > 0) std::memmove(v->Window.data(), v->Window.data() + from * ch, (size_t)keep * ch * sizeof(int16_t));
        v->Pos -= (uint64_t)from << 32;
        v->StreamBase += from;
    }
    const int available = std::min(kStreamWindow, int(v->Window.size() / ch) - keep);
    int got = v->Stream->Read(v->Window.data() + (size_t)keep * ch, available);
    if (got <= 0 && v->Loop) {
        if (v->Stream->Rewind()) got = v->Stream->Read(v->Window.data() + (size_t)keep * ch, available);
    }
    if (got <= 0) { v->StreamEnded = true; v->WinFrames = keep; v->Frames = (size_t)keep; return false; }
    v->WinFrames = keep + got;
    v->Data = v->Window.data();
    v->Frames = (size_t)v->WinFrames;
    return true;
}

void AudioMixer::Stop(int voice) {
    Guard g(*this);
    Voice* v = Find(voice);
    if (v == nullptr) return;
    if (v->Paused) { RetireVoice(v); return; }
    v->Stopping = true;
    TargetGains(v);
}

void AudioMixer::FadeHitMusicSlow(int voice) {
    Guard g(*this);
    Voice* v = Find(voice);
    if (v != nullptr && !v->Stopping && v->FadeVolume < 0) {
        const float gain = std::clamp(v->Volume * _Groups[v->Group] * _Master, 0.0f, 1.0f);
        const int effective = int(gain * kHitVolumeMax);
        v->SlowFadeStartVolume = effective ? effective : kHitVolumeMax;
        v->FadeVolume = kHitVolumeMax;
    }
}

void AudioMixer::FadeHitObject(int voice, float sourceVolume, float baseVolume, float pan) {
    Guard g(*this);
    Voice* v = Find(voice);
    if (v == nullptr || v->Stopping || v->ObjectFade) return;
    if (v->Paused) {
        RetireVoice(v);
        return;
    }
    v->ObjectFade = true;
    v->FadeVolume = HitVolume(sourceVolume);
    v->FadePhase = HitFadeClockPhase();
    v->Volume = baseVolume;
    v->Pan = pan;
    v->Curve = GainCurve::Hit;
    TargetGains(v);
}

int AudioMixer::HitFadeClockPhase() const {
    return int((_FramesMixed % _Rate) * kHitFadeHz % _Rate);
}

void AudioMixer::SetVoicePaused(Voice& voice, bool paused) {
    if (voice.ObjectFade && voice.Paused && !paused)
        voice.FadePhase = HitFadeClockPhase();
    voice.Paused = paused;
}

void AudioMixer::SetObjectFadesPaused(bool paused) {
    Guard g(*this);
    for (auto& v : _Voices) {
        if (v->Active && v->ObjectFade && !v->Stopping) SetVoicePaused(*v, paused);
    }
}

void AudioMixer::StopObjectFades() {
    Guard g(*this);
    for (auto& v : _Voices) {
        if (!v->Active || !v->ObjectFade) continue;
        if (v->Paused) {
            RetireVoice(v.get());
            continue;
        }
        v->Stopping = true;
        TargetGains(v.get());
    }
}

void AudioMixer::StopGroup(int group) {
    Guard g(*this);
    for (auto& vp : _Voices) if (vp->Active && vp->Group == group) { vp->Stopping = true; TargetGains(vp.get()); }
}

void AudioMixer::StopAll() {
    Guard g(*this);
    for (auto& vp : _Voices) if (vp->Active) RetireVoice(vp.get());
}

bool AudioMixer::IsPlaying(int voice) const {
    Guard g(*this);
    Voice* v = Find(voice);
    return v != nullptr && !v->Stopping;
}

void AudioMixer::SetVolumePan(int voice, float volume, float pan) {
    Guard g(*this);
    Voice* v = Find(voice);
    if (v == nullptr || (v->Volume == volume && v->Pan == pan)) return;
    v->Volume = volume;
    v->Pan = pan;
    TargetGains(v);
}

void AudioMixer::SetPaused(int voice, bool paused) {
    Guard g(*this);
    Voice* v = Find(voice);
    if (v != nullptr) SetVoicePaused(*v, paused);
}

void AudioMixer::SetLooping(int voice, bool loop) {
    Guard g(*this);
    Voice* v = Find(voice);
    if (v != nullptr) v->Loop = loop;
}

double AudioMixer::Position(int voice) const {
    Guard g(*this);
    Voice* v = Find(voice);
    if (v == nullptr) return -1;
    return (double)(v->StreamBase + (v->Pos >> 32)) / (v->SrcRate > 0 ? v->SrcRate : 1);
}

void AudioMixer::SetGroupVolume(int group, float vol) {
    Guard g(*this);
    if (group < 0 || group >= GroupCount) return;
    _Groups[group] = vol;
    for (auto& vp : _Voices) if (vp->Active) TargetGains(vp.get());
}

float AudioMixer::GroupVolume(int group) const {
    return (group >= 0 && group < GroupCount) ? _Groups[group] : 0.0f;
}

void AudioMixer::SetMasterVolume(float vol) {
    Guard g(*this);
    _Master = vol;
    for (auto& vp : _Voices) if (vp->Active) TargetGains(vp.get());
}

int AudioMixer::ActiveVoices() const {
    Guard g(*this);
    int n = 0;
    for (auto& vp : _Voices) if (vp->Active) n++;
    return n;
}

bool AudioMixer::ReserveStreamWindow() {
    Guard g(*this, true);
    if (!g.Acquired()) return false;
    if (_StreamWindowReserved) return false;
    _StreamWindowReserved = true;
    return true;
}

void AudioMixer::ReleaseStreamWindow() {
    Guard g(*this);
    _StreamWindowReserved = false;
    for (const auto& voice : _Voices)
        if (!voice->Active && voice->Stream) voice->Clear();
}

void AudioMixer::RetireVoice(Voice* v) {
    // A file-backed decoder can close its file in the destructor.
    if (_StreamWindowReserved && v->Stream) v->Active = false;
    else v->Clear();
}

// 4-point Catmull-Rom interpolation, t in Q15. Cheap on the ARM11 (SMULL) and much cleaner than linear for the
// 22 kHz -> 32.7 kHz effects and the 44.1 kHz -> 32.7 kHz music.
static inline int32_t Cubic(int16_t p0, int16_t p1, int16_t p2, int16_t p3, int32_t t) {
    // PCM16 coefficients and shifted intermediates fit in 32 bits. Widen only
    // the Q15 products so ARM11 can use a single long multiply for each one.
    const int32_t a = 3 * (p1 - p2) + p3 - p0;
    const int32_t b = 2 * p0 - 5 * p1 + 4 * p2 - p3;
    const int32_t c = p2 - p0;
    int32_t y = int32_t((int64_t(t) * a) >> 15);
    y = int32_t((int64_t(t) * (b + y)) >> 15);
    y = int32_t((int64_t(t) * (c + y)) >> 16);
    return p1 + y;
}

void AudioMixer::MixVoice(Voice* v, int32_t* acc, int frames) {
    const int ch = v->Channels;
    const bool rememberStreamSample = v->Stream && (_StreamReadAhead || _StreamWindowReserved);
    if (v->StreamWaiting && !_StreamWindowReserved) {
        v->StreamWaiting = false;
        v->GL = v->GR = 0;
    }
    int rampLeft = (v->GL != v->TL || v->GR != v->TR) ? kRampFrames : 0;
    int32_t dL = rampLeft ? (v->TL - v->GL) / kRampFrames : 0;
    int32_t dR = rampLeft ? (v->TR - v->GR) / kRampFrames : 0;
    const bool wrap = v->Loop && !v->Stream;

    for (int i = 0; i < frames; i++) {
        size_t idx = (size_t)(v->Pos >> 32);
        // source exhausted / stream window used up?
        if (v->Stream) {
            if (!v->StreamEnded && idx + 2 >= (size_t)v->WinFrames) {
                if (_StreamWindowReserved) {
                    // An unusually slow publication can outlast the decoded
                    // PCM. Fade to silence without advancing the stream, then
                    // ramp back in when the callback can refill again.
                    if (!v->StreamWaiting) {
                        v->StreamWaiting = true;
                        v->StreamFadeOut = kRampFrames;
                    }
                    for (; i < frames && v->StreamFadeOut > 0; ++i) {
                        const int gain = --v->StreamFadeOut;
                        acc[i * 2] += v->LastStreamL * gain / kRampFrames;
                        acc[i * 2 + 1] += v->LastStreamR * gain / kRampFrames;
                    }
                    return;
                }
                RefillStream(v);
                idx = (size_t)(v->Pos >> 32);
            }
            if (v->StreamEnded && idx >= (size_t)v->WinFrames) { RetireVoice(v); return; }
        } else if (idx >= v->Frames) {
            if (v->Loop) { v->Pos -= (uint64_t)v->Frames << 32; idx = (size_t)(v->Pos >> 32); }
            else { v->Clear(); return; }
        }
        const int16_t* d = v->Data;
        const size_t n = v->Frames;
        // neighbours: wrap for looped sounds, hold the edge sample otherwise
        size_t i0 = idx > 0 ? idx - 1 : (wrap ? n - 1 : 0);
        size_t i2 = idx + 1 < n ? idx + 1 : (wrap ? (idx + 1) % n : n - 1);
        size_t i3 = idx + 2 < n ? idx + 2 : (wrap ? (idx + 2) % n : n - 1);
        int32_t t = (int32_t)((v->Pos >> 17) & 0x7FFF);
        int32_t l, r;
        if (ch == 1) {
            l = r = Cubic(d[i0], d[idx], d[i2], d[i3], t);
        } else {
            l = Cubic(d[i0 * 2], d[idx * 2], d[i2 * 2], d[i3 * 2], t);
            r = Cubic(d[i0 * 2 + 1], d[idx * 2 + 1], d[i2 * 2 + 1], d[i3 * 2 + 1], t);
        }
        if (rampLeft > 0) {
            v->GL += dL; v->GR += dR;
            if (--rampLeft == 0) { v->GL = v->TL; v->GR = v->TR; }
        }
        const int32_t left = (l * v->GL) >> 14, right = (r * v->GR) >> 14;
        acc[i * 2] += left;
        acc[i * 2 + 1] += right;
        if (rememberStreamSample) {
            v->LastStreamL = left;
            v->LastStreamR = right;
        }
        v->Pos += v->Step;
    }
    if (v->Stopping && rampLeft == 0 && v->GL == 0 && v->GR == 0) RetireVoice(v);
}

void AudioMixer::MixFadingVoice(Voice* v, int frames) {
    int offset = 0;
    while (v->Active && offset < frames) {
        // Carry the remainder between callbacks, including at the 3DS's 32728 Hz output rate.
        const int untilTick = (_Rate - v->FadePhase + kHitFadeHz - 1) / kHitFadeHz;
        const int chunk = std::min(frames - offset, untilTick);
        MixVoice(v, _Acc.data() + offset * 2, chunk);
        if (!v->Active) return;
        offset += chunk;
        v->FadePhase += chunk * kHitFadeHz;
        if (v->FadePhase >= _Rate) {
            v->FadePhase -= _Rate;
            v->FadeVolume -= v->ObjectFade ? kObjectFadeStep : kSlowFadeStep;
            // cTrack stops on crossing the target; an exact zero stays
            // silent until the following audio tick.
            if (v->FadeVolume < 0 || (!v->ObjectFade && v->FadeVolume == 0)) {
                RetireVoice(v); return;
            }
            TargetGains(v);
        }
    }
}

void AudioMixer::Mix(int16_t* out, int frames) {
    Guard g(*this);
    if ((int)_Acc.size() < frames * 2) _Acc.resize((size_t)frames * 2);
    std::fill(_Acc.begin(), _Acc.begin() + (size_t)frames * 2, 0);
    for (auto& vp : _Voices) {
        Voice* v = vp.get();
        if (!v->Active || v->Paused) continue;
        if (v->FadeVolume >= 0) MixFadingVoice(v, frames);
        else MixVoice(v, _Acc.data(), frames);
        if (_StreamReadAhead && !_StreamWindowReserved && v->Active && v->Stream) {
            // A partial chunk just before the loop boundary may need a second
            // refill. Keep the callback work and extra PCM bounded.
            for (int fill = 0; fill < 2 && !v->StreamEnded &&
                    (v->Pos >> 32) + kStreamWindow > uint64_t(v->WinFrames); ++fill)
                RefillStream(v);
        }
    }
    int peak = 0;
    for (int i = 0; i < frames * 2; i++) {
        int32_t s = _Acc[i];
        // soft knee above ~-1.4 dBFS so stacked voices saturate gently instead of hard clipping
        if (s > 28000) s = 28000 + ((s - 28000) >> 2);
        else if (s < -28000) s = -28000 + ((s + 28000) >> 2);
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        out[i] = (int16_t)s;
        int a = s < 0 ? -s : s;
        if (a > peak) peak = a;
    }
    _LastPeak = peak;
    _FramesMixed += (uint64_t)frames;
}

}
