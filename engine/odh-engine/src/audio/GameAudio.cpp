/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims audio — the game's sound facade.
#include "audio/GameAudio.h"
#include <cstdio>
#include <algorithm>
#include <vector> // ADDED(sims)
#include "content/Audio.h"
#include "hit/HITTVOn.h"
#include "hit/HITVM.h"
#include "audio/WavFile.h" // ADDED(sims): PlayFile

namespace simaudio {

using FSO::HIT::HITVM;
using FSO::HIT::HITVolumeGroup;

GameAudio& GameAudio::Get() {
    static GameAudio instance;
    return instance;
}

GameAudio::~GameAudio() {
    // The HIT players still hold voices in our mixer at process exit.
    StopPlayback();
}

bool GameAudio::Init(const Config& cfg) {
    return Init(cfg, nullptr, false);
}

bool GameAudio::Init(const Config& cfg, std::unique_ptr<AudioBackend> backend, bool startLoadMusic) {
    Shutdown();
    _Cfg = cfg;
    _Mixer.reset(new AudioMixer(cfg.OutputRate, cfg.Voices));
    std::string loadingTrack;
    if (backend && startLoadMusic) {
        // This original track has a known path and can stream from the installation
        // without opening a sound bank. The first frames use the saved volume.
        auto music = FSO::Content::Audio::OpenLoadingMusic(cfg.DataRoot, loadingTrack);
        if (music) {
            _Mixer->SetGroupVolume(AudioMixer::GroupMusic, cfg.MusicVolume);
            _BootMusicVoice = _Mixer->PlayStream(std::move(music), 1.0f, 0.0f, true, AudioMixer::GroupMusic);
            if (_BootMusicVoice) {
                _Mode = MusicMode::Load;
                _ModeSet = true;
            }
        }
    }
    SetBackend(std::move(backend));
    if (_BootMusicVoice) std::printf("audio: loading loop started before bank indexing: %s\n", loadingTrack.c_str());
    auto content = FSO::Content::Audio::Init(cfg.DataRoot, cfg.SampleCacheBytes);
    if (content == nullptr || content->Groups.empty()) {
        std::printf("audio: no sound banks under %s/SoundData - sound disabled\n", cfg.DataRoot.c_str());
        Shutdown();
        return false;
    }
    HITVM::Init(_Mixer.get());
    auto vm = HITVM::Get();
    vm->EventLog = [this](const std::string& evt, const std::string& info) {
        if (Log) Log(evt + ": " + info);
        // Track starts happen at transitions or song boundaries, not each frame.
        // Keep the selected file visible in device logs as well as host tools.
        if (info.compare(0, 12, "music-start ") == 0)
            std::printf("[music-track] event=%s %s\n", evt.c_str(), info.c_str());
    };
    // music the lot itself asks for (the community-lot controllers' station_* events): live mode returns to it
    vm->OnMusicEvent = [this](const std::string& evt) {
        std::printf("[music-event] source=%s neighbourhood=%d event=%s\n",
            _Requesting ? "screen" : "lot", static_cast<int>(_Nhood), evt.c_str());
        if (_Requesting) return;
        _LotMusicEvent = evt;
        _ModeSet = false; // the next SetMusicMode call takes effect again
    };
    _Ready = true;
    SetVolumes(cfg.SfxVolume, cfg.MusicVolume, cfg.VoiceVolume);
    std::printf("audio: %d banks, %zu samples indexed, mixer %d Hz x %d voices\n", (int)content->Groups.size(),
                content->IndexedSamples(), cfg.OutputRate, cfg.Voices);
    return true;
}

void GameAudio::SetBackend(std::unique_ptr<AudioBackend> backend) {
    if (_Backend) _Backend->Stop();
    _Backend = std::move(backend);
    if (_Backend && _Mixer) _Backend->Start(*_Mixer);
}

void GameAudio::StopPlayback() {
    if (_Backend) { _Backend->Stop(); _Backend.reset(); }
    HITVM::Shutdown();
}

void GameAudio::Shutdown() {
    StopPlayback();
    _Mixer.reset();
    FSO::Content::Audio::Shutdown();
    _Ready = false;
    _ModeSet = false;
    _BootMusicVoice = 0;
    _FileVoice = 0; // ADDED(sims)
}

void GameAudio::Update(double dtMs) {
    if (!_Ready) return;
    _Accum += dtMs;
    int ticks = 0;
    const double tick = 1000.0 / 60.0;
    while (_Accum >= tick && ticks < 15) { // after a long stall, catch up at most 1/4 s
        HITVM::Get()->Tick();
        _Accum -= tick;
        ticks++;
    }
    if (_Accum > tick) _Accum = 0;
}

void GameAudio::PlayUI(const std::string& evt) {
    if (!_Ready) return;
    HITVM::Get()->PlaySoundEvent(evt);
}

void GameAudio::SetAmbiencePosition(int outsidePercent, int hour) {
    if (!_Ready) return;
    static constexpr int hourColumn[24] = {
        12,12,12,12,12,1,2,3,4,4,5,6,6,7,8,9,10,11,11,11,12,12,12,12
    };
    HITVM::Get()->SetAmbiencePosition(outsidePercent >= 30 ? outsidePercent * 10 : 0,
                                    hourColumn[std::clamp(hour, 0, 23)] * 1000 / 13);
}

void GameAudio::SetAmbiencePlaying(bool playing) {
    if (_Ready) HITVM::Get()->SetAmbiencePlaying(playing);
}

void GameAudio::SetAmbienceInhibited(bool inhibited) {
    if (_Ready) HITVM::Get()->SetAmbienceInhibited(inhibited);
}

void GameAudio::SpeedChanged(int from, int to) {
    if (from == to) return;
    auto n = [](int s) { return s <= 0 ? std::string("p") : std::to_string(s > 3 ? 3 : s); };
    PlayUI("ui_speed_" + n(from) + "to" + n(to));
}

static const char* ModeEvent(MusicMode m) {
    switch (m) {
    case MusicMode::Live: return "bkground_live";
    case MusicMode::Buy: return "bkground_buy1";
    case MusicMode::Build: return "bkground_build";
    case MusicMode::Neighborhood: return "bkground_nhood1";
    case MusicMode::Load: return "bkground_load";
    case MusicMode::Credits: return "bkground_credits";
    case MusicMode::Options: return "bkground_options";
    case MusicMode::Family: return "bkground_family";
    case MusicMode::Fade: return "bkground_fade";
    case MusicMode::Downtown: return "station_dtnhood";
    case MusicMode::Vacation: return "station_vacation";
    case MusicMode::OldTown: return "station_unleashed";
    case MusicMode::StudioTown: return "station_superstar";
    case MusicMode::StudioTownTransition: return "music_superstar_transition";
    case MusicMode::MagicTown: return "music_magictown";
    case MusicMode::MagicTownCredits: return "music_magictown_credits";
    case MusicMode::MagicTownBuild: return "music_magictown_build";
    case MusicMode::MagicTownBuy: return "music_magictown_buy";
    }
    return "bkground_fade";
}

void GameAudio::SetMusicMode(MusicMode mode) {
    if (!_Ready) return;
    if (mode == MusicMode::Family) mode = MusicMode::Neighborhood; // Create-A-Family keeps the neighbourhood tune
    // the expansion neighbourhoods have their own score for the same screens
    MusicMode m = mode;
    switch (_Nhood) {
    case NeighbourhoodKind::MagicTown:
        if (mode == MusicMode::Build) m = MusicMode::MagicTownBuild;
        else if (mode == MusicMode::Buy) m = MusicMode::MagicTownBuy;
        else if (mode == MusicMode::Neighborhood) m = MusicMode::MagicTown;
        break;
    case NeighbourhoodKind::Downtown:
        if (mode == MusicMode::Neighborhood || mode == MusicMode::Buy) m = MusicMode::Downtown; // station_dtnhood/dtbuy
        break;
    case NeighbourhoodKind::Vacation:
        if (mode == MusicMode::Neighborhood) m = MusicMode::Vacation;
        break;
    case NeighbourhoodKind::OldTown:
        if (mode == MusicMode::Neighborhood) m = MusicMode::OldTown;
        break;
    case NeighbourhoodKind::StudioTown:
        if (mode == MusicMode::Neighborhood) m = MusicMode::StudioTownTransition;
        else if (mode == MusicMode::Buy || mode == MusicMode::Build) m = MusicMode::StudioTown;
        break;
    default: break;
    }
    if (_ModeSet && m == _Mode) return;
    _Mode = m;
    _ModeSet = true;
    std::string evt = ModeEvent(m);
    if (HITVM::Get()->GetEvent(evt) == nullptr) evt = ModeEvent(mode); // pack not installed: base mode
    // live mode on a lot whose objects picked a station (Downtown jazz...) goes back to that station, not silence
    if (m == MusicMode::Live && !_LotMusicEvent.empty()) evt = _LotMusicEvent;
    SetMusicEvent(evt);
    _ModeSet = true;
}

void GameAudio::BeginResidentialLoad() {
    if (!_Ready) return;
    SetMusicMode(MusicMode::Fade);
    // The DVD's map score falls silent about half a second after house entry.
    HITVM::Get()->FadeMusic(30);
}

void GameAudio::SetMusicEvent(const std::string& evt) {
    if (!_Ready) return;
    if (_BootMusicVoice) {
        _Mixer->Stop(_BootMusicVoice);
        _BootMusicVoice = 0;
    }
    _Requesting = true;
    HITVM::Get()->PlaySoundEvent(evt);
    _Requesting = false;
    _ModeSet = false;
}

std::string GameAudio::NowPlaying() const {
    if (_BootMusicVoice) return ModeEvent(MusicMode::Load);
    return _Ready ? HITVM::Get()->MusicStation() : std::string();
}

void GameAudio::SetVolumes(float sfx, float music, float voice) {
    _Cfg.SfxVolume = sfx; _Cfg.MusicVolume = music; _Cfg.VoiceVolume = voice;
    if (!_Ready) return;
    auto vm = HITVM::Get();
    vm->SetMasterVolume(HITVolumeGroup::FX, sfx);
    vm->SetMasterVolume(HITVolumeGroup::MUSIC, music);
    vm->SetMasterVolume(HITVolumeGroup::VOX, voice);
    vm->SetMasterVolume(HITVolumeGroup::AMBIENCE, sfx);
}

void GameAudio::LeaveLot() {
    _LotMusicEvent.clear();
    if (!_Ready) return;
    HITVM::Get()->KillOwned();
}

// ADDED(sims): one-shot sound files (the EA intro's soundtrack).
bool GameAudio::PlayFile(const std::string& path, float volume) {
    StopFile();
    if (!_Ready || !_Mixer) return false;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<uint8_t> data;
    uint8_t chunk[16384];
    size_t n;
    while ((n = std::fread(chunk, 1, sizeof chunk, f)) > 0) data.insert(data.end(), chunk, chunk + n);
    std::fclose(f);
    std::shared_ptr<SoundBuffer> buf = DecodeWav(data.data(), data.size());
    if (!buf || buf->Frames() == 0) {
        std::printf("audio: %s is not a PCM WAV - not played\n", path.c_str());
        return false;
    }
    _FileVoice = _Mixer->Play(buf, volume, 0.0f, false, AudioMixer::GroupMusic);
    if (Log) {
        char info[160];
        std::snprintf(info, sizeof info, "%s (%.2f s, %d Hz, %d ch)%s", path.c_str(), buf->Seconds(), buf->Rate,
                      buf->Channels, _FileVoice ? "" : " - no free voice");
        Log(std::string("file play: ") + info);
    }
    return _FileVoice != 0;
}

void GameAudio::StopFile() {
    if (_FileVoice == 0) return;
    if (_Mixer) {
        bool was = _Mixer->IsPlaying(_FileVoice);
        _Mixer->Stop(_FileVoice);
        if (Log) Log(was ? "file stop: stopped" : "file stop: had already ended");
    }
    _FileVoice = 0;
}

bool GameAudio::FilePlaying() const {
    return _FileVoice != 0 && _Mixer && _Mixer->IsPlaying(_FileVoice);
}

void GameAudio::SetSuspended(bool suspended) {
    if (_Backend) _Backend->SetSuspended(suspended);
}

}
