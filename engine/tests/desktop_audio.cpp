/* SPDX-License-Identifier: MPL-2.0 */
#include "SdlAudio.h"
#include "audio/WavFile.h"
#include "audio/GameAudio.h"
#include "app/front/FrontAudio.h"
#include "content/Audio.h"
#include "core/io.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/FWAV.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "files/formats/iff/chunks/STR.h"
#include "files/LoadProgress.h"
#include "hit/HITTVOn.h"
#include "hit/HITVM.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/engine/VMStackFrame.h"
#include "simantics/engine/VMThread.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/primitives/VMPlaySound.h"
#include "simantics/primitives/VMStopAllSounds.h"
#include <algorithm>
#include <fstream>
#include <iterator>
#include <SDL.h>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <stdexcept>

static void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
static uint64_t frames(simaudio::AudioMixer& mixer) {
    simaudio::AudioMixer::Guard guard(mixer);
    return mixer.FramesMixed();
}
static simaudio::SoundBufferPtr sample(int16_t value = 500) {
    auto result = std::make_shared<simaudio::SoundBuffer>();
    result->Channels = 1;
    result->Rate = 48000;
    result->Samples.assign(4000, value);
    return result;
}
struct ThrowStream final : simaudio::AudioStream {
    int reads = 0;
    int Channels() const override { return 1; }
    int Rate() const override { return 48000; }
    int Read(int16_t* output, int count) override {
        if (++reads > 1) throw std::runtime_error("injected decoder fault");
        std::fill(output, output + count, 200);
        return count;
    }
    bool Rewind() override { return true; }
};

static void checkAmbience(const std::filesystem::path& root) {
    using namespace simaudio;
    std::filesystem::create_directories(root / "SoundData");
    std::filesystem::create_directories(root / "ExpansionShared/Sound");
    std::ofstream(root / "SoundData/test.hot") <<
        "[EventMapping]\n"
        "bkground_live=36,0\nbkground_buy1=36,1\n"
        "setambience_backyard=52,0\nsetambience_beach=52,1\n"
        "setambience_park=52,2\nsetambience_downtown=52,2\nsetambience_magictown=52,3\n";
    using Bytes = std::vector<uint8_t>;
    const auto makeScore = [](int beats, bool padded = false) {
        const std::string padding = padded ? "\t\t" : "";
        std::string text = "version 7\nheader\t1024\t0\t1\t1\t2\t2\t240\t" +
            std::to_string(beats) + "\t0\t0\t0\t0\t0\t0" + padding + "\ncells\n";
        for (const char* name : {"voice.wav", "NONE", "NONE", "other.wav"}) {
            text += "cell\t1024\t0\t512\t512\t0\t0\t0\t0\t0\t8\t0\t0\t20\t0\t0\t0\t0\t0\t";
            text += std::string(name) + padding + "\n";
        }
        return Bytes(text.begin(), text.end());
    };
    const auto wave = [&](int16_t value) {
        auto buffer = std::make_shared<SoundBuffer>(*sample(value));
        buffer->Samples.assign(2 * buffer->Rate, value);
        const auto path = root / "fixture.wav";
        require(WriteWavFile(path.string(), *buffer), "write synthetic ambient sample");
        std::ifstream input(path, std::ios::binary);
        return Bytes(std::istreambuf_iterator<char>(input), {});
    };
    using Member = std::pair<std::string, Bytes>;
    const auto writeFar = [](const std::filesystem::path& path, const std::vector<Member>& members) {
        st::Writer far(st::Endian::Little);
        far.WriteCString("FAR!byAZ", 8);
        far.WriteUInt32(1);
        uint32_t end = 16;
        for (const auto& member : members) end += member.second.size();
        far.WriteUInt32(end);
        for (const auto& member : members) far.WriteBytes(member.second);
        far.WriteUInt32(members.size());
        uint32_t offset = 16;
        for (const auto& [name, payload] : members) {
            far.WriteUInt32(payload.size()); far.WriteUInt32(payload.size()); far.WriteUInt32(offset);
            far.WriteUInt32(name.size()); far.WriteBytes(Bytes(name.begin(), name.end()));
            offset += payload.size();
        }
        const auto bytes = far.ToArray();
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        require(bool(out), "write synthetic ambient bank");
    };
    const auto positive = wave(2400);
    const auto negative = wave(-2400);
    writeFar(root / "SoundData/SoundData.far", {
        {"Outdoors/sim_amb.fsc", makeScore(2)}, {"Outdoors/voice.wav", positive},
        {"Outdoors/other.wav", negative},
        {"MTOutdoors/magic_amb.fsc", makeScore(2, true)}, {"MTOutdoors/voice.wav", negative},
        {"MTOutdoors/other.wav", positive}
    });
    writeFar(root / "ExpansionShared/Sound/Sound.far", {
        {"Park/hotdatepark_amb.fsc", makeScore(2)}, {"Park/voice.wav", negative},
        {"Beach/beach.fsc", makeScore(4)}, {"Beach/voice.wav", positive}
    });
    auto& audio = GameAudio::Get();
    GameAudio::Config config;
    config.DataRoot = root.string();
    config.OutputRate = 48000;
    require(audio.Init(config), "init ambient audio fixture");
    audio.SetVolumes(1, 1, 1);
    const auto ticks = [](int count) {
        while (count-- > 0) FSO::HIT::HITVM::Get()->Tick();
    };
    const auto mixed = [&]() {
        int16_t pcm[256] = {};
        audio.Mixer()->Mix(pcm, 128);
        return pcm[254];
    };
    audio.PlayUI("setambience_backyard");
    ticks(32);
    audio.PlayUI("setambience_backyard");
    ticks(13);
    require(audio.ActiveVoices() == 0, "Backyard waits until its phase-one launch beat");
    ticks(1);
    require(audio.ActiveVoices() == 1 && mixed() == 2400, "repeat cue preserves first Backyard launch");
    audio.SetVolumes(.5f, 1, 1);
    require(mixed() > 200 && mixed() < 260, "ambient voice follows the authored dB scale on the FX slider");
    audio.SetVolumes(0, 1, 1);
    require(mixed() == 0 && audio.ActiveVoices() == 1, "FX mute leaves the ambient voice active");
    audio.SetVolumes(1, 1, 1);
    audio.SetMusicMode(MusicMode::Buy);
    require(mixed() == 0 && audio.ActiveVoices() == 0, "Buy releases ambient voices");
    audio.SetMusicMode(MusicMode::Live);
    audio.SetAmbiencePosition(100, 23);
    ticks(46);
    require(mixed() == -2400, "camera and clock select the last grid cell after returning to Live");
    audio.PlayUI("setambience_downtown");
    mixed();
    ticks(36);
    audio.PlayUI("setambience_park");
    ticks(10);
    require(audio.ActiveVoices() == 1 && mixed() == -2400, "Park aliases preserve phase and resolve their own bank sample");
    audio.PlayUI("setambience_beach");
    mixed();
    ticks(30);
    require(audio.ActiveVoices() == 0, "Beach waits through two distinct beats");
    audio.SetAmbienceInhibited(true);
    ticks(60);
    require(audio.ActiveVoices() == 0, "manual pause inhibits ambient launch");
    audio.SetAmbienceInhibited(false);
    ticks(1);
    require(audio.ActiveVoices() == 1 && mixed() == 2400, "Beach starts in its four-beat schedule");
    audio.PlayUI("setambience_magictown");
    mixed();
    ticks(46);
    require(audio.ActiveVoices() == 1 && mixed() == -2400,
            "Magic Town plays its own bank and accepts empty FSC padding");
    audio.Shutdown();
}

// Listen to the first frames while the bank index is still being built.
static void checkLoadingMusic(const std::filesystem::path& root) {
    using namespace simaudio;
    using FSO::Files::LoadProgress;
    require(!std::filesystem::exists(root), "startup fixture path must be new");
    std::filesystem::create_directories(root / "SoundData");
    std::filesystem::create_directories(root / "Music/Modes/Load");
    std::ofstream(root / "SoundData/test.hot") <<
        "[EventMapping]\nbkground_load=36,5\nbkground_fade=36,9\n";
    const auto active = root / "Music/Modes/Load/loadloop.wav";
    const auto backup = root / "Music/Modes/Load/loadloop.old.wav";
    require(WriteWavFile(active.string(), *sample(12000)), "write active loading loop");
    require(WriteWavFile(backup.string(), *sample(-12000)), "write distinct original backup");
    auto& audio = GameAudio::Get();
    GameAudio::Config config;
    config.DataRoot = root.string();
    config.OutputRate = 48000;
    const auto sampleAfterRamp = [&] {
        int16_t pcm[256] = {};
        audio.Mixer()->Mix(pcm, 128);
        return int(pcm[254]);
    };
    auto verify = [&](const std::filesystem::path& expectedPath, int percent, int expectedSample) {
        config.MusicVolume = simapp::front::OriginalVolumeGain(percent);
        bool indexedWhilePlaying = false;
        int earlySample = 0;
        LoadProgress::ProgressSink = [&](const std::string&, size_t, size_t) {
            if (indexedWhilePlaying) return;
            require(!audio.Ready() && audio.Backend(), "loading music precedes bank completion");
            require(audio.ActiveVoices() == 1, "mixer starts one loading stream while indexing");
            earlySample = sampleAfterRamp();
            require(audio.Mixer()->GroupVolume(AudioMixer::GroupMusic) == config.MusicVolume, "saved loading volume");
            indexedWhilePlaying = true;
        };
        auto capture = (root / "capture.wav").string();
        bool ready = audio.Init(config, std::make_unique<WavCaptureBackend>(capture), true);
        LoadProgress::ProgressSink = {};
        require(ready && indexedWhilePlaying, "loading loop starts during indexing");
        require(std::abs(earlySample - expectedSample) <= 1, "loading uses the saved music gain before indexing");
        const int levels[]={0,300,390,490,590,690,790,840,895,960,1024};
        for(int step=0;step<=10;++step){
            const int music=10-step,vox=(step+4)%11;
            simapp::front::FrontVolumes(step*10,music*10,vox*10);
            require(audio.Mixer()->GroupVolume(AudioMixer::GroupSFX)==levels[step]/1024.f&&
                audio.Mixer()->GroupVolume(AudioMixer::GroupMusic)==levels[music]/1024.f&&
                audio.Mixer()->GroupVolume(AudioMixer::GroupVox)==levels[vox]/1024.f&&
                audio.Mixer()->GroupVolume(AudioMixer::GroupAmbience)==levels[step]/1024.f,
                "original slider gain reaches every actual mixer group");
        }
        audio.SetVolumes(config.SfxVolume,config.MusicVolume,config.VoiceVolume);
        auto tracks = FSO::Content::Audio::Get()->ListMusic("Music/Modes/Load/");
        require(tracks.size() == 1 && tracks.front() == expectedPath.string(), "HIT must use the same single loading loop");
        audio.SetMusicMode(MusicMode::Load);
        require(audio.ActiveVoices() == 1, "repeated loading state keeps one loop");
        require(sampleAfterRamp() == earlySample, "volume jumps after sound banks become ready");
        audio.SetMusicMode(MusicMode::Fade);
        int16_t tail[256] = {};
        audio.Mixer()->Mix(tail, 128);
        require(audio.ActiveVoices() == 0, "leaving the loading screen stops the early loop");
        audio.Shutdown();

        require(audio.Init(config), "audio init before the normal loading event");
        audio.SetMusicMode(MusicMode::Load);
        auto* sequencer = FSO::HIT::HITVM::Get();
        sequencer->Tick();
        sequencer->Tick();
        require(audio.ActiveVoices() == 1 && sampleAfterRamp() == earlySample,
                "early startup and the normal loading event use the same gain");
        audio.Shutdown();
    };
    verify(active, 100, 12000);
    verify(active, 30, 1087); // Slider step 3 is 490 units, or -20.86 dB.
    verify(active, 0, 0);
    std::ofstream(active, std::ios::binary | std::ios::trunc) << "damaged";
    verify(backup, 30, -1087);
    std::filesystem::remove(active);
    verify(backup, 30, -1087);
    std::filesystem::remove(backup);
    std::string selected;
    require(!FSO::Content::Audio::OpenLoadingMusic(root.string(), selected) && selected.empty(), "missing music");
    std::filesystem::remove_all(root);
}

static void checkNeighborhoodMusic(const std::filesystem::path& root) {
    using FSO::Content::Audio;
    using FSO::Files::Formats::IFF::Chunks::STR;
    using FSO::Files::Formats::IFF::Chunks::STRLangCode;
    const auto previous = STR::DefaultLangCode;
    constexpr auto international = "Music/Modes/Nhood/";
    constexpr auto american = "Music/Modes/NhoodUS/";
    for (const char* dir : {international, american}) {
        std::filesystem::create_directories(root / dir);
        require(simaudio::WriteWavFile((root / dir / "song.wav").string(), *sample()), "neighborhood test track");
    }
    const auto check = [&](STRLangCode language, const char* expected) {
        STR::DefaultLangCode = language;
        const auto* content = Audio::Init(root.string());
        require(content->MusicModes().at(3) == expected && content->MusicModes().at(8) == expected,
                "map and family music use the selected language's playlist");
        Audio::Shutdown();
    };
    check(STRLangCode::EnglishUS, american);
    check(STRLangCode::EnglishUK, international);
    check(STRLangCode::Portuguese, international);
    std::filesystem::remove(root / international / "song.wav");
    check(STRLangCode::Portuguese, american);
    std::filesystem::remove(root / american / "song.wav");
    STR::DefaultLangCode = previous;
}

// Tiny streams expose song-boundary behavior without waiting for retail tracks.
static void checkEditingMusic(const std::filesystem::path& root) {
    using namespace simaudio;
    require(!std::filesystem::exists(root), "editing fixture must be new");
    std::filesystem::create_directories(root / "SoundData");
    std::ofstream(root / "SoundData/test.hot") <<
        "[EventMappingEquate]\nkSetMusicMode=36\n[EventMapping]\nbkground_buy1=kSetMusicMode,1\nbkground_build=kSetMusicMode,2\nbkground_live=kSetMusicMode,0\nbkground_nhood1=kSetMusicMode,3\nbkground_fade=kSetMusicMode,9\nstation_unleashed=kSetMusicMode,12\nstation_superstar=kSetMusicMode,13\nmusic_superstar_transition=kSetMusicMode,14\nmusic_magictown=kSetMusicMode,15\n"
        "station_dtnhood=kSetMusicMode,10\nstation_dtbuy=kSetMusicMode,10\nstation_ezexp=30,65537\nsetambience_downtown=52,2\n"
        "station_vacation=kSetMusicMode,11\nkill_all_objectsounds=105\n"
        "stereo_rock_cheap=30,280\nstereo_rock_mod=30,280\nstereo_country=30,260\n"
        "speakers_unl_exp=30,22901\nradio_next_song=19\n";
    auto track = std::make_shared<SoundBuffer>();
    track->Channels=1;track->Rate=48000;track->Samples.assign(48000,500);
    for (const char* mode : {"Buy", "Build", "Superstar"}) {
        auto folder=root / "Music/Modes" / mode;
        std::filesystem::create_directories(folder);
        require(WriteWavFile((folder / "song1.wav").string(),*track),"editing test song");

    }
    track->Samples.assign(12 * track->Rate, 20000);
    std::filesystem::create_directories(root / "Music/Modes/Nhood");
    require(WriteWavFile((root / "Music/Modes/Nhood/map.wav").string(),*track),"neighborhood map song");
    std::filesystem::create_directories(root / "Music/Stations/Superstar");
    require(WriteWavFile((root / "Music/Stations/Superstar/map.wav").string(),*track),"Studio map song");
    std::filesystem::create_directories(root / "Music/Stations/UnlSpeak");
    require(WriteWavFile((root / "Music/Stations/UnlSpeak/map.wav").string(),*track),"Old Town map song");
    for (const char* station : {"Rock", "Country"}) {
        const auto folder = root / "Music/Stations" / station;
        std::filesystem::create_directories(folder);
        require(WriteWavFile((folder / "a.wav").string(), *track) &&
                WriteWavFile((folder / "b.wav").string(), *track), "two songs per radio station");
    }
    const auto magicMusic = root / "Music/Modes/MakinMagic";
    std::filesystem::create_directories(magicMusic);
    require(WriteWavFile((magicMusic / "map.wav").string(),*track),"Magic Town map song");
    const auto downtownMusic = root / "Music/Modes/dt_nhood";
    std::filesystem::create_directories(downtownMusic);
    require(WriteWavFile((downtownMusic / "map.wav").string(), *track), "Downtown map song");
    const auto vacationMusic = root / "Music/Modes/Vacation";
    std::filesystem::create_directories(vacationMusic);
    require(WriteWavFile((vacationMusic / "map.wav").string(), *track), "Vacation Island map song");
    const auto restaurantMusic = root / "Music/Stations/EZExp";
    std::filesystem::create_directories(restaurantMusic);
    track->Samples.assign(12 * track->Rate, -600);
    for (int sample = 0; sample < 5; ++sample) {
        const auto file = restaurantMusic / ("lounge" + std::to_string(sample) + ".wav");
        require(WriteWavFile(file.string(), *track), "Downtown restaurant song");
    }
    auto& audio=GameAudio::Get();
    GameAudio::Config config; config.DataRoot=root.string(); config.OutputRate=48000;
    config.MusicVolume = 1.0f;
    require(audio.Init(config),"editing audio init");
    const auto& stations = FSO::Content::Audio::Get()->StationPaths();
    require(stations.at(22900).Path == "Music/Stations/UnlCheap/" &&
            stations.at(22901).Path == "Music/Stations/UnlSpeak/" &&
            stations.at(22902).Path == "Music/Stations/UnlSpeak/",
            "Old Town object stations match the DVD track registrations");
    std::vector<std::string> starts, downtownPickerCues;
    audio.Log=[&](const std::string& event) {
        if (event.find(": music-start ")!=std::string::npos) starts.push_back(event);
        if (event.find(": 36 track ")!=std::string::npos || event.find(": 52 track ")!=std::string::npos)
            downtownPickerCues.push_back(event.substr(0, event.find(':')));
    };
    auto advance=[&](int milliseconds) {
        int16_t pcm[960];
        for(int elapsed=0;elapsed<milliseconds;elapsed+=10){audio.Update(10);audio.Mixer()->Mix(pcm,480);}
    };
    audio.SetMusicMode(MusicMode::Buy);advance(100);
    require(starts.size()==1,"Buy starts one track");
    audio.SetMusicMode(MusicMode::Build);advance(200);
    require(starts.size()==1,"Build preserves the current Buy song");
    audio.SetMusicMode(MusicMode::Buy);advance(1100);
    require(starts.size()==2 && starts.back().find("bkground_buy1:")==0,"returning to Buy cancels pending Build");
    audio.SetMusicMode(MusicMode::Build);advance(1100);
    require(starts.size()==3 && starts.back().find("bkground_build:")==0,"Build playlist starts at next song boundary");
    audio.SetMusicMode(MusicMode::Buy);advance(100);
    require(starts.size()==3,"Buy preserves the current Build song");
    audio.SetMusicMode(MusicMode::Live);advance(100);
    audio.SetMusicMode(MusicMode::Build);advance(3500);
    require(starts.size()>3 && starts.back().find("bkground_build:")==0,
            "Live cancels pending Buy and re-entering Build restarts after fade");
    audio.SetMusicMode(MusicMode::Neighborhood);advance(3200);
    const auto count=starts.size();
    require(count>0 && starts.back().find("bkground_nhood1:")==0,"map music starts");
    audio.SetMusicMode(MusicMode::Fade);advance(100);
    require(audio.ActiveVoices()>0,"map music fades rather than ending at the click");
    audio.SetMusicMode(MusicMode::Live);advance(6600);
    require(audio.ActiveVoices()==1 && starts.size()==count,
            "Live keeps the outstanding map fade without introducing another song");
    advance(150);
    require(audio.ActiveVoices()==0 && starts.size()==count,"map fade ends on its original clock without boot music");
    audio.SetMusicMode(MusicMode::Neighborhood);advance(200);
    const auto beforeFailure=starts.size();
    audio.SetMusicMode(MusicMode::Fade);advance(100);
    audio.SetMusicMode(MusicMode::Neighborhood);advance(700);
    require(starts.size()==beforeFailure+1 && audio.ActiveVoices()>0 &&
            starts.back().find("bkground_nhood1:")==0,
            "quick load failure restores map music even while its previous song fades");
    simapp::front::FrontMusic("OldTownPicker");advance(3200);
    require(starts.back().find("station_unleashed:")==0 &&
            audio.NowPlaying()=="Music/Stations/UnlSpeak/","Old Town visitor picker uses its own station");
    const auto oldTownTracks = starts.size();
    const auto mixFor = [&](int remaining) {
        int16_t pcm[960] = {};
        int last = 0;
        while (remaining > 0) {
            const int chunk = std::min(remaining, 480);
            audio.Mixer()->Mix(pcm, chunk);
            last = pcm[2 * (chunk - 1)];
            remaining -= chunk;
        }
        return last;
    };
    // Only the audio callback runs here, as during a main-thread stall.
    simapp::front::FrontMusic("Live");
    require(mixFor(960) == 20000, "Old Town fade holds full gain for its first 20 ms");
    const int firstStep = mixFor(64);
    require(firstStep >= 19720 && firstStep <= 19728, "Old Town first step is 0.12 dB down");
    const int middle = mixFor(170 * 960 - 960);
    require(middle >= 2010 && middle <= 2025, "Old Town midpoint is 19.93 dB down");
    audio.SetVolumes(1, 0.5f, 1);
    const int halfVolume = mixFor(64);
    require(halfVolume >= 630 && halfVolume <= 640,
            "the live music slider acts on the raw Old Town fade level before decibel conversion");
    audio.SetVolumes(1, 1, 1);
    mixFor((342 - 170) * 960 - 129);
    require(audio.ActiveVoices() == 1, "Old Town station still plays just before the final tick");
    mixFor(1);
    advance(100);
    require(audio.ActiveVoices() == 0 && starts.size() == oldTownTracks,
            "Old Town station stops at 342 ticks and Live does not restart the station");
    simapp::front::FrontMusic("OldTownPicker");advance(100);
    simapp::front::FrontMusic("Live");advance(100);
    audio.SetMusicMode(MusicMode::Build);advance(100);
    require(starts.back().find("bkground_build:")==0 && audio.ActiveVoices() == 1,
            "Build replaces the fading Old Town station promptly");
    simapp::front::FrontMusic("MagicPicker");advance(3200);
    require(starts.back().find("music_magictown:")==0 &&
            audio.NowPlaying()=="Music/Modes/MakinMagic/","Magic Town visitor picker uses its map music");
    const auto magicTracks = starts.size();
    simapp::front::FrontMusic("Fade");advance(100);
    simapp::front::FrontMusic("Live");advance(200);
    require(audio.ActiveVoices()==1 && starts.size()==magicTracks,
            "admitting the Magic Town visitor does not cut or restart the fading picker song");
    advance(7000);
    require(audio.ActiveVoices()==0,"the Magic Town picker fades to live audio");
    simapp::front::FrontMusic("MagicPicker");advance(100);
    simapp::front::FrontMusic("Live");advance(7000);
    require(audio.ActiveVoices()==0,"cancelling the Magic Town picker restores live audio");
    audio.SetMusicEvent("station_superstar");advance(100);
    require(starts.back().find("station_superstar:")==0 && mixFor(64)==500,
            "Studio editor score is at unity with Music at 100%");
    const auto editorTracks=starts.size();
    simapp::front::FrontVolumes(100,30,100);
    const int studioQuiet=mixFor(128);
    require(studioQuiet>=44 && studioQuiet<=46,
            "Studio score Music at 30% applies raw level 490 before decibel conversion");
    simapp::front::FrontVolumes(100,0,100);
    require(mixFor(128)==0 && audio.ActiveVoices()==1 && starts.size()==editorTracks,
            "muting the Studio score keeps the same stream active");
    simapp::front::FrontVolumes(100,100,100);
    require(mixFor(128)==500 && starts.size()==editorTracks,
            "restoring the Studio score does not restart the track");
    simapp::front::FrontMusic("Live");advance(7000);
    simapp::front::FrontMusic("StudioPicker");advance(3200);
    require(starts.back().find("music_superstar_transition:")==0,
            "Studio visitor picker uses the Studio map track");
    const auto studioPickerTracks = starts.size();
    simapp::front::FrontMusic("Fade");advance(100);
    simapp::front::FrontMusic("Live");advance(6500);
    require(audio.ActiveVoices()==1 && starts.size()==studioPickerTracks,
            "Studio admission keeps the fading map track past the ordinary three-second fade");
    advance(250);
    require(audio.ActiveVoices()==0 && starts.size()==studioPickerTracks,
            "Studio Live does not restart the map or reset its 6.84-second fade clock");
    simapp::front::FrontMusic("StudioPicker");advance(100);
    simapp::front::FrontMusic("Live");advance(7000);
    require(audio.ActiveVoices()==0,"cancelling the Studio picker restores live audio");
    downtownPickerCues.clear();
    simapp::front::FrontMusic("DowntownPicker");
    require(downtownPickerCues == std::vector<std::string>{"station_dtnhood", "setambience_downtown"},
            "Downtown visitor picker starts the station before its ambient score");
    advance(100);
    require(starts.back().find("station_dtnhood:")==0 && audio.NowPlaying()=="Music/Modes/dt_nhood/",
            "Downtown visitor picker plays its own score");
    auto speaker = FSO::HIT::HITVM::Get()->PlaySoundEvent("station_ezexp");
    require(speaker != nullptr, "Downtown restaurant speaker event");
    speaker->AddOwner(21);
    simapp::front::FrontMusic("Live");advance(100);
    const auto downtownTracks = starts.size();
    require(audio.ActiveVoices()==2 && starts.back().find("station_ezexp:")==0,
            "Downtown admission fades the map while the restaurant speaker plays independently");
    advance(6500);
    require(audio.ActiveVoices()==2 && starts.size()==downtownTracks, "Downtown map keeps its slow fade in Live");
    advance(250);
    require(audio.ActiveVoices()==1 && starts.size()==downtownTracks && mixFor(64)==-600,
            "Downtown map fade finishes without interrupting or restarting the restaurant speaker");
    const auto loungeFile = [](const auto& sound) {
        return std::dynamic_pointer_cast<FSO::HIT::HITTVOn>(sound)->NowPlaying;
    };
    std::string secondLast = loungeFile(speaker);
    require(!secondLast.empty(), "The first lounge player selected a file");
    speaker->Pause();
    advance(100);
    require(audio.ActiveVoices() == 0, "Pausing the lounge stops the current sample");
    speaker->Resume();
    advance(100);
    std::string last = loungeFile(speaker);
    require(!last.empty() && last != secondLast && audio.ActiveVoices() == 1,
            "The lounge starts a different track when resumed");
    audio.LeaveLot();advance(100);
    require(audio.ActiveVoices()==0, "Leaving Downtown releases the lot-owned speaker");
    for (int attempt = 0; attempt < 12; ++attempt) {
        auto fresh = FSO::HIT::HITVM::Get()->PlaySoundEvent("station_ezexp");
        require(fresh && fresh != speaker, "The restaurant creates a fresh speaker player");
        fresh->AddOwner(21);
        advance(100);
        std::string chosen = loungeFile(fresh);
        require(!chosen.empty() && chosen != last && chosen != secondLast,
                "The fresh player excludes the last two lounge tracks");
        secondLast = std::move(last);
        last = std::move(chosen);
        speaker = std::move(fresh);
        audio.LeaveLot();
        advance(100);
    }
    audio.SetMusicEvent("station_dtbuy");advance(100);
    require(starts.back().find("station_dtbuy:")==0, "Downtown Buy shares the original mode ten station");
    const auto downtownBuyTracks = starts.size();
    simapp::front::FrontMusic("Fade");advance(100);
    simapp::front::FrontMusic("Live");advance(6500);
    require(audio.ActiveVoices()==1 && starts.size()==downtownBuyTracks, "Downtown Fade keeps the slow map tail");
    advance(250);
    require(audio.ActiveVoices()==0 && starts.size()==downtownBuyTracks,
            "Downtown Fade then Live neither restarts the score nor resets its fade clock");
    simapp::front::FrontMusic("VacationPicker");
    advance(100);
    require(starts.back().find("station_vacation:")==0 &&
            audio.NowPlaying()=="Music/Modes/Vacation/", "Vacation Island picker uses its own score");
    using namespace FSO::SimAntics;
    using namespace FSO::Files::Formats::IFF;
    IffFile iff;
    auto* radioEvent = new Chunks::FWAV();
    radioEvent->ChunkID = 1;
    radioEvent->ChunkProcessed = true;
    radioEvent->Name = "station_ezexp";
    iff.AddChunk(radioEvent);
    FSO::Content::GameObjectResource resource(&iff, nullptr, nullptr, "picker-radio-fixture", true);
    Chunks::OBJD definition;
    FSO::Content::GameObject object;
    object.OBJ = &definition;
    object.Resource = &resource;
    VMContext context(nullptr);
    VM vm(&context, nullptr);
    vm.TS1 = true;
    const bool useWorld = VM::UseWorld();
    VM::UseWorld(true);
    VMGameObject radio(&object, nullptr);
    radio.ObjectID = 7;
    radio.Thread = std::make_unique<Engine::VMThread>(&context, &radio, 16);
    Engine::VMStackFrame frame;
    frame.Thread = radio.Thread.get();
    frame.Caller = &radio;
    frame.StackObject = &radio;
    frame.CodeOwner = &object;
    Primitives::VMPlaySound playSound;
    Primitives::VMPlaySoundOperand playLoop;
    playLoop.EventID = radioEvent->ChunkID;
    playLoop.Flags = 3;
    const auto requestRadio = [&] {
        playSound.Execute(&frame, &playLoop);
        require(radio.SoundThreads.size() == 1, "one sound for the radio's explicit request");
        auto sound = radio.SoundThreads.front().Sound;
        require(sound && !sound->Dead && sound->AlreadyOwns(radio.ObjectID), "radio owns a live sound");
        return sound;
    };
    auto originRadio = requestRadio();
    originRadio->AddOwner(-1);
    advance(100);
    require(audio.ActiveVoices()==2, "the origin radio and the map music can play independently");
    simapp::front::FrontSound("kill_all_objectsounds");
    advance(100);
    require(originRadio->Dead && audio.ActiveVoices()==2,
            "object loses its sound association at once while its voice fades");
    advance(150);
    require(originRadio->Dead && audio.ActiveVoices()==1,
            "stopping object sounds preserves the map music");
    radio.TickSounds();
    require(radio.SoundThreads.empty(), "returning to the lot does not restart the radio");
    require(!originRadio->AlreadyOwns(radio.ObjectID) && originRadio->AlreadyOwns(-1),
            "type 105 detaches only the object source from a shared sound");
    auto nextRadio = requestRadio();
    require(nextRadio != originRadio, "a new script request starts a fresh radio voice");
    advance(34);
    simapp::front::FrontSound("kill_all_objectsounds");
    auto restartedRadio = requestRadio();
    require(restartedRadio != nextRadio, "an explicit request supersedes a stopped radio before the next tick");
    require(audio.ActiveVoices() == 2, "the old voice can finish fading under the map music");
    auto playback = std::dynamic_pointer_cast<FSO::HIT::HITTVOn>(restartedRadio);
    require(playback != nullptr, "fixture uses station playback");
    playback->Kill();
    radio.TickSounds();
    require(radio.SoundThreads.size() == 1 && radio.SoundThreads.front().Sound != restartedRadio
            && radio.SoundThreads.front().Sound->AlreadyOwns(radio.ObjectID),
            "a completed loop that still owns its source can restart");
    simapp::front::FrontSound("kill_all_objectsounds");
    radio.TickSounds();
    audio.LeaveLot();
    advance(34);
    require(audio.ActiveVoices() == 1, "leaving the lot releases detached tails and preserves the map music");
    const auto addStationEvent = [&](uint16_t id, const char* name) {
        auto* event = new Chunks::FWAV();
        event->ChunkID = id;
        event->ChunkProcessed = true;
        event->Name = name;
        iff.AddChunk(event);
    };
    addStationEvent(2, "stereo_rock_cheap");
    addStationEvent(3, "stereo_rock_mod");
    addStationEvent(4, "speakers_unl_exp");
    addStationEvent(5, "stereo_country");
    addStationEvent(6, "radio_next_song");
    VMGameObject secondRadio(&object, nullptr);
    secondRadio.ObjectID = 8;
    secondRadio.Thread = std::make_unique<Engine::VMThread>(&context, &secondRadio, 16);
    const auto setSource = [&](VMGameObject& source) {
        frame.Thread = source.Thread.get();
        frame.Caller = frame.StackObject = &source;
    };
    const auto requestStation = [&](VMGameObject& source, uint16_t id) {
        setSource(source);
        playLoop.EventID = id;
        playSound.Execute(&frame, &playLoop);
        require(source.SoundThreads.size() == 1, "one source association per station");
        return source.SoundThreads.front().Sound;
    };
    const auto stopStation = [&](VMGameObject& source) {
        setSource(source);
        Primitives::VMStopAllSounds stop;
        Primitives::VMStopAllSoundsOperand operand;
        stop.Execute(&frame, &operand);
    };
    auto rock = requestStation(radio, 2);
    require(requestStation(secondRadio, 3) == rock, "Rock aliases must share one station player");
    require(requestStation(radio, 3) == rock, "the same object must not register the station twice");
    advance(100);
    require(rock->AlreadyOwns(7) && rock->AlreadyOwns(8) && audio.ActiveVoices() == 2,
            "both stereos share one audible station independent of background music");
    stopStation(radio);
    advance(34);
    require(!rock->Dead && !rock->AlreadyOwns(7) && rock->AlreadyOwns(8) && audio.ActiveVoices() == 2,
            "turning off one stereo keeps the other source playing");
    auto independent = requestStation(radio, 4);
    advance(34);
    require(independent != rock && audio.ActiveVoices() == 3, "different station IDs play independently");
    VMGameObject countryRadio(&object, nullptr);
    countryRadio.ObjectID = 9;
    countryRadio.Thread = std::make_unique<Engine::VMThread>(&context, &countryRadio, 16);
    auto country = requestStation(countryRadio, 5);
    advance(300);
    const auto fileOnStation = [](const auto& thread) {
        auto station = std::dynamic_pointer_cast<FSO::HIT::HITTVOn>(thread);
        require(station && !station->NowPlaying.empty(), "station has an audible song");
        return station->NowPlaying;
    };
    const auto previousRock = fileOnStation(rock);
    const auto previousCountry = fileOnStation(country);
    const auto speakerFile = fileOnStation(independent);
    const auto nextSong = [&] {
        setSource(secondRadio);
        playLoop.EventID = 6;
        playSound.Execute(&frame, &playLoop);
    };
    require(audio.ActiveVoices() == 4, "three live stations and the background score");
    nextSong();
    nextSong();
    // Let the mixer's short anti-click release finish without ticking HIT.
    int16_t released[960];
    audio.Mixer()->Mix(released, 480);
    require(audio.ActiveVoices() == 2 && fileOnStation(rock) == previousRock &&
            fileOnStation(country) == previousCountry, "Next Song cancels both eligible notes before the audio tick");
    advance(34);
    require(fileOnStation(rock) != previousRock && fileOnStation(country) != previousCountry &&
            fileOnStation(independent) == speakerFile && audio.ActiveVoices() == 4,
            "two active residential stations advance once, leaving the public speaker and score alone");
    require(requestStation(countryRadio, 3) == rock && !country->HasOwners(),
            "retuning replaces the source's previous station association");
    advance(34);
    require(country->Dead && rock->AlreadyOwns(8) && rock->AlreadyOwns(9) && audio.ActiveVoices() == 3,
            "retuning leaves the shared station and releases the unused one");
    stopStation(countryRadio);
    nextSong();
    advance(34);
    require(country->Dead && audio.ActiveVoices() == 3, "Next Song does not restart the stopped station");
    stopStation(secondRadio);
    stopStation(radio);
    auto freshRock = requestStation(radio, 3);
    require(freshRock != rock, "a request after the last source stops cannot reuse the same playback");
    advance(34);
    require(rock->Dead && independent->Dead && audio.ActiveVoices() == 2,
            "the new Rock voice plays alongside the same background score");
    stopStation(radio);
    advance(34);
    require(audio.ActiveVoices() == 1, "stopping the last station preserves the background score");
    VM::UseWorld(useWorld);
    const auto vacationTracks = starts.size();
    simapp::front::FrontMusic("Live");
    advance(6600);
    require(audio.ActiveVoices()==1 && starts.size()==vacationTracks,
            "Vacation Island admission keeps the map track through its slow fade");
    advance(250);
    require(audio.ActiveVoices()==0 && starts.size()==vacationTracks,
            "Vacation Island Live ends the fade without restarting the score");
    audio.SetMusicMode(MusicMode::Buy);advance(3200);
    require(starts.back().find("bkground_buy1:")==0,
            "visiting an expansion picker does not change the home lot's Buy music");
    audio.SetNeighbourhood(NeighbourhoodKind::StudioTown);
    audio.SetMusicMode(MusicMode::Neighborhood);advance(3200);
    require(starts.back().find("music_superstar_transition:")==0 &&
            audio.NowPlaying()=="Music/Stations/Superstar/","Studio map uses transition playlist");
    const auto studioMapTracks = starts.size();
    audio.SetMusicMode(MusicMode::Buy);advance(80);
    require(starts.size()==studioMapTracks,"Studio editor waits for the score change");
    advance(70);
    require(starts.back().find("station_superstar:")==0 &&
            audio.NowPlaying()=="Music/Modes/Superstar/" &&
            starts.size()==studioMapTracks+1,"Studio editor replaces the map score without the ordinary fade");
    const auto studioTracks=starts.size();
    audio.SetMusicMode(MusicMode::Build);advance(100);
    require(starts.size()==studioTracks,"Studio Buy and Build preserve their shared song");
    audio.SetMusicMode(MusicMode::Neighborhood);advance(80);
    require(starts.size()==studioTracks,"Studio map waits for the score change");
    advance(70);
    require(starts.back().find("music_superstar_transition:")==0 &&
            audio.NowPlaying()=="Music/Stations/Superstar/" &&
            starts.size()==studioTracks+1,"Studio map replaces the editor score without the ordinary fade");
    audio.Log={};audio.Shutdown();std::filesystem::remove_all(root);
}

static void checkObjectFade() {
    for (int rate : {32728, 48000}) {
        using Mixer = simaudio::AudioMixer;
        Mixer mixer(rate, 2);
        // A slider changes the audible level, but not the raw 800-step envelope.
        mixer.SetGroupVolume(Mixer::GroupSFX, 0.5f);
        const int voice = mixer.Play(sample(8000), 1.0f, 0.0f, true, Mixer::GroupSFX);
        int mixed = 0;
        const auto mixTo = [&](int ms) {
            const int until = (rate * ms + 999) / 1000;
            std::vector<int16_t> output(2 * (until - mixed));
            mixer.Mix(output.data(), until - mixed);
            mixed = until;
        };
        mixTo(10); // Start between ticks of the shared 50 Hz audio clock.
        mixer.FadeHitObject(voice, 800.f / 1024.f, 1.0f, 0.0f);
        mixTo(20);
        const auto initial = mixer.LastPeak();
        mixTo(140);
        require(mixer.LastPeak() > 0 && mixer.LastPeak() < initial,
                "object fade reduces the mixed signal");
        mixTo(160);
        require(mixer.IsPlaying(voice), "reaching exact zero keeps the voice through this tick");
        mixTo(164); // Allow the mixer to settle after the final volume change.
        mixTo(179);
        require(mixer.IsPlaying(voice) && mixer.LastPeak() == 0,
                "the voice remains silent before it is reclaimed");
        mixTo(180);
        require(!mixer.IsPlaying(voice), "crossing zero ends the fade on the ninth tick");

        const int pausedVoice = mixer.Play(sample(8000), 1.0f, 0.0f, true, Mixer::GroupSFX);
        mixer.FadeHitObject(pausedVoice, 100.f / 1024.f, 1.0f, 0.0f);
        mixer.SetObjectFadesPaused(true);
        mixTo(390);
        require(mixer.IsPlaying(pausedVoice) && mixer.LastPeak() == 0,
                "a paused radio retains its pending fade and is silent");
        mixer.SetObjectFadesPaused(false);
        mixTo(400);
        require(mixer.IsPlaying(pausedVoice) && mixer.LastPeak() > 0,
                "the resumed radio plays until the first audio tick reaches zero");
        mixTo(419);
        require(mixer.IsPlaying(pausedVoice), "paused time does not advance the fade");
        mixTo(420);
        require(!mixer.IsPlaying(pausedVoice), "the pending fade ends on the next crossing");

        const int pcm = mixer.Play(sample(), 1.0f, 0.0f, true, Mixer::GroupSFX);
        mixer.SetPaused(pcm, true);
        mixer.FadeHitObject(pcm, 1.0f, 1.0f, 0.0f);
        require(!mixer.IsPlaying(pcm), "a paused PCM source can hard-stop");

        const int pausedTail = mixer.Play(sample(), 1.0f, 0.0f, true, Mixer::GroupSFX);
        mixer.FadeHitObject(pausedTail, 1.0f, 1.0f, 0.0f);
        mixer.SetObjectFadesPaused(true);
        mixer.StopObjectFades();
        require(mixer.ActiveVoices() == 0, "teardown releases even a paused detached voice");
    }
}

int main(int argc, char** argv) {
    SDL_SetMainReady();
    if (argc != 2) return 2;
    SDL_setenv("SDL_AUDIODRIVER", "dummy", 1);
    try {
        checkObjectFade();
        using Backend = odh::desktop::SdlAudio;
        simaudio::AudioMixer mixer(48000, 8);
        Backend queued(Backend::Mode::Queued);
        int voice = mixer.Play(sample(), 1, 0, true, simaudio::AudioMixer::GroupMusic);
        require(queued.Start(mixer), "queued device start");
        const auto before = frames(mixer);
        require(queued.LatencyMs() > 0, "queued baseline filled");
        SDL_Delay(300);
        require(frames(mixer) == before && queued.LatencyMs() == 0,
                "baseline reproduces drained audio during main-thread stall");
        queued.Stop();
        mixer.StopAll();

        Backend continuous(Backend::Mode::Continuous);
        voice = mixer.Play(sample(), 1, 0, true, simaudio::AudioMixer::GroupMusic);
        require(continuous.Start(mixer), "continuous device start");
        const auto start = frames(mixer);
        // No Pump call during this stall: SDL must keep serving the active voice.
        SDL_Delay(300);
        const auto mixed = frames(mixer) - start;
        require(mixed >= 8192 && mixer.IsPlaying(voice), "callback progresses independently of main");
        continuous.SetSuspended(true);
        const auto paused = frames(mixer);
        const double position = mixer.Position(voice);
        SDL_Delay(90);
        require(frames(mixer) == paused && mixer.Position(voice) == position,
                "suspended device does not consume source");
        continuous.SetSuspended(false);
        SDL_Delay(90);
        require(frames(mixer) > paused, "resume continues playback");
        // Real main-thread voice operations while the SDL callback owns mixing.
        for (int i = 0; i < 80; ++i) {
            mixer.SetVolumePan(voice, float(i % 8) / 8, float(i % 3 - 1));
            mixer.SetGroupVolume(simaudio::AudioMixer::GroupMusic, .5f);
            int effect = mixer.Play(sample(), .4f, 0, false, simaudio::AudioMixer::GroupSFX);
            mixer.SetPaused(effect, true);
            mixer.SetPaused(effect, false);
            mixer.Stop(effect);
            SDL_Delay(1);
        }
        continuous.Stop();
        continuous.Stop();
        mixer.StopAll();

        const auto directory = std::filesystem::absolute(argv[1]);
        std::filesystem::create_directories(directory);
        const auto stereoPath = directory / "stereo.wav";
        const auto slicePath = directory / "stereo-slice.bin";
        simaudio::SoundBuffer stereo;
        stereo.Channels = 2;
        stereo.Rate = 44100;
        stereo.Samples = {-32768, 32767, -257, 258, -1000, 1000};
        require(simaudio::WriteWavFile(stereoPath.string(), stereo), "write stereo PCM fixture");
        std::ifstream encoded(stereoPath, std::ios::binary);
        const std::vector<uint8_t> wav{std::istreambuf_iterator<char>(encoded), {}};
        require(wav.size() > 12, "read stereo fixture");
        constexpr long prefix = 7;
        const long length = long(wav.size()) - 3; // two whole frames and one byte of the last
        {
            std::ofstream slice(slicePath, std::ios::binary);
            slice.write("FARstub", prefix);
            slice.write(reinterpret_cast<const char*>(wav.data()), long(wav.size()));
            require(bool(slice), "write bounded stereo slice fixture");
        }
        auto slice = simaudio::WavStream::Open(slicePath.string(), prefix, length);
        int16_t decoded[6] = {0, 0, 0, 0, 1234, 1234};
        require(slice && slice->Channels() == 2 && slice->Rate() == 44100, "open embedded stereo PCM16");
        require(slice->Read(decoded, 3) == 2 && std::equal(decoded, decoded + 4, stereo.Samples.begin()) &&
                decoded[4] == 1234 && decoded[5] == 1234 && slice->Read(decoded, 3) == 0,
                "PCM16 preserves stereo samples and stops before the partial frame");
        require(slice->Rewind() && slice->Read(decoded, 1) == 1 && decoded[0] == -32768 && decoded[1] == 32767,
                "PCM16 rewind preserves the first stereo frame");

        const auto path = directory / "stream.wav";
        require(!std::filesystem::exists(path), "fixture path must be new");
        require(simaudio::WriteWavFile(path.string(), *sample()), "write private PCM fixture");
        voice = mixer.PlayStream(simaudio::WavStream::Open(path.string()), 1, 0, false,
                                 simaudio::AudioMixer::GroupMusic);
        require(voice > 0 && continuous.Start(mixer), "stream callback restart");
        SDL_Delay(200);
        require(!mixer.IsPlaying(voice), "finite stream reaches end without Pump");
        continuous.Stop();
        mixer.StopAll();
        voice = mixer.PlayStream(simaudio::WavStream::Open(path.string()), 1, 0, true,
                                 simaudio::AudioMixer::GroupMusic);
        require(voice > 0 && continuous.Start(mixer), "loop stream callback restart");
        SDL_Delay(200);
        require(mixer.IsPlaying(voice), "stream rewinds without Pump");
        continuous.Stop();
        mixer.StopAll();

        // Decoder failure cannot escape through SDL or close the device on its thread.
        mixer.PlayStream(std::make_unique<ThrowStream>(), 1, 0, false,
                         simaudio::AudioMixer::GroupMusic);
        require(continuous.Start(mixer), "fault test start");
        SDL_Delay(120);
        continuous.Pump(0);
        require(!continuous.Running(), "deferred decoder fault stops safely on main");
        mixer.StopAll();
        require(continuous.Start(mixer), "restart after callback error");
        SDL_Delay(40);
        continuous.Stop();
        mixer.StopAll();
        std::filesystem::remove(path);
        checkLoadingMusic(directory / "startup");
        checkNeighborhoodMusic(directory / "neighborhood");
        checkEditingMusic(directory / "editing");
        checkAmbience(directory / "ambience");
        SDL_Quit();
        std::cout << "continuous audio: " << mixed << " frames during 300ms main stall; lifecycle, voice operations, PCM stream/end/loop and decoder fault passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "audio contract: " << error.what() << '\n';
        SDL_Quit();
        return 1;
    }
}
