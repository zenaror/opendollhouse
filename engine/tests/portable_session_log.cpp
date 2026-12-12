/* SPDX-License-Identifier: MPL-2.0 */
#include "audio/AudioMixer.h"
#include "audio/WavFile.h"
#include "platform/common/SessionLog.h"

#include <array>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#if defined(__linux__)
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using odh::console::SessionLog;
using FSO::Files::SafeFile;
using simaudio::AudioMixer;

constexpr std::string_view Active = "opendollhouse-recovery.txt";
constexpr std::string_view Previous = "opendollhouse-previous-recovery.txt";
constexpr std::string_view Exported = "opendollhouse-session.log";
constexpr std::string_view PreviousExport = "opendollhouse-previous-session.log";
constexpr std::string_view Archive = "opendollhouse-log-history";
constexpr std::string_view BeforeCrash = "\ncheckpoint-just-before-crash\n";
constexpr std::string_view BeforeBurst = "beginning-before-any-eligible-window\n";
constexpr std::string_view AfterCheckpoint = "\nafter-checkpoint-must-not-be-in-recovery\n";
constexpr std::string_view PublicationTail = "\nwrapping-new-publication\n";

#if defined(__linux__) && defined(ODH_RECOVERY_TEST_WRAP_RENAME)
static std::function<void()> DuringRecoveryPublication;
#endif

static void Check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

static std::string Read(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

static void Write(const fs::path& path, std::string_view contents) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    stream.close();
    Check(bool(stream), "fixture write failed");
}

static void Append(SessionLog& log, std::string_view line) { log.Append(line.data(), line.size()); }

static constexpr auto Ready = [](auto publish) noexcept { return publish(); };
static constexpr auto Busy = [](auto) noexcept { return false; };

static void TestStartupFallback(const fs::path& root) {
    const auto primary = root / "primary";
    const auto fallback = root / "cache";
    const auto stagingCollision = primary / (std::string(Active) + ".new");
    fs::create_directories(stagingCollision);
    fs::create_directories(fallback);
    Write(stagingCollision / "sentinel", "pre-existing entry");
    Write(primary / Exported, "previous complete report");

    SessionLog log;
    Append(log, "startup lines before destination selection\n");
    Check(!log.StartRecovery(primary.string()), "startup must report a publication failure");
    Check(log.StartRecovery(fallback.string()), "startup must publish to a writable fallback");
    Append(log, "frames after selecting the cache\n");
    log.RequestCheckpoint(SessionLog::CheckpointStage::CompletedFrame);
    Check(log.ServiceRecovery(0, Ready), "later checkpoints must use the selected fallback");
    const auto recovery = Read(fallback / Active);
    Check(recovery.find("frames after selecting the cache") != std::string::npos,
          "the selected checkpoint must contain the captured frames");
    Check(log.Export((fallback / Exported).string(), nullptr), "final report must use the fallback");
    const auto completed = Read(fallback / Exported);
    Check(completed.find("startup lines before destination selection") != std::string::npos &&
              completed.find("frames after selecting the cache") != std::string::npos,
          "the selected report must retain the entire startup capture");
    Check(!fs::exists(primary / Active) && Read(stagingCollision / "sentinel") == "pre-existing entry" &&
              Read(primary / Exported) == "previous complete report",
          "fallback must preserve the previous destination");
}

class Stream : public simaudio::AudioStream {
public:
    int Channels() const override { return 1; }
    int Rate() const override { return 22050; }
    int Read(int16_t* out, int frames) override {
        std::fill_n(out, frames, int16_t(0));
        ++Reads;
        return frames;
    }
    bool Rewind() override { return true; }
    int Reads = 0;
};

struct RefillBarrier {
    std::mutex Lock;
    std::condition_variable Changed;
    bool Entered = false, Released = false;
};

class BlockingStream final : public Stream {
public:
    explicit BlockingStream(RefillBarrier& barrier) : Barrier(barrier) {}
    int Read(int16_t* out, int frames) override {
        // The first read happens while registering the voice on the game
        // thread. A short first buffer forces the next Mix into its refill.
        if (!Reads) return Stream::Read(out, std::min(8, frames));
        std::unique_lock<std::mutex> wait(Barrier.Lock);
        Barrier.Entered = true;
        Barrier.Changed.notify_all();
        Barrier.Changed.wait(wait, [&] { return Barrier.Released; });
        return Stream::Read(out, frames);
    }
private:
    RefillBarrier& Barrier;
};

static void TestMixerWindow(const fs::path& root) {
    fs::create_directories(root);
    SessionLog log;
    log.StartRecovery(root.string());
    const auto writesBefore = SafeFile::Writes;
    log.RequestCheckpoint(SessionLog::CheckpointStage::PlayerSave);
    std::mutex lock;
    AudioMixer mixer;
    mixer.SetLock([](void* data) { static_cast<std::mutex*>(data)->lock(); },
                  [](void* data) { static_cast<std::mutex*>(data)->unlock(); }, &lock,
                  [](void* data) { return static_cast<std::mutex*>(data)->try_lock(); });
    std::array<int16_t, 64> output{};

    RefillBarrier refill;
    Check(mixer.PlayStream(std::make_unique<BlockingStream>(refill), 1, 0, true, AudioMixer::GroupMusic),
          "could not start the barrier-backed refill");
    std::thread runningRefill([&]() { mixer.Mix(output.data(), static_cast<int>(output.size() / 2)); });
    {
        std::unique_lock<std::mutex> wait(refill.Lock);
        refill.Changed.wait(wait, [&] { return refill.Entered; });
    }
    const auto reserved = []() noexcept { return true; };
    auto attempt = std::async(std::launch::async, [&]() {
        return log.ServiceRecovery(0, [&](auto publish) noexcept { return mixer.WithExclusiveStorage(publish); });
    });
    const bool returnedBeforeRefill = attempt.wait_for(std::chrono::seconds(1)) == std::future_status::ready;
    {
        std::lock_guard<std::mutex> notify(refill.Lock);
        refill.Released = true;
    }
    refill.Changed.notify_all();
    runningRefill.join();
    Check(!attempt.get() && returnedBeforeRefill && SafeFile::Writes == writesBefore,
          "a blocked refill must defer recovery without waiting for the mixer lock or writing");
    mixer.StopAll();

    auto pcm = std::make_shared<simaudio::SoundBuffer>();
    pcm->Samples.assign(1024, 1200);
    Check(mixer.Play(pcm, 1, 0, true, AudioMixer::GroupSFX), "could not queue PCM");
    bool nested = true, newStream = true;
    int pcmPeak = 0;
    Check(log.ServiceRecovery(SessionLog::CheckpointRetryMs, [&](auto publish) noexcept {
        return mixer.WithExclusiveStorage([&]() noexcept {
            nested = mixer.WithExclusiveStorage(reserved);
            std::thread callback([&]() {
                newStream = mixer.PlayStream(std::make_unique<Stream>(), 1, 0, true, AudioMixer::GroupMusic) != 0;
                mixer.Mix(output.data(), static_cast<int>(output.size() / 2));
                pcmPeak = mixer.LastPeak();
            });
            callback.join(); // Real mixing enters the lock while the checkpoint owns storage.
            return publish();
        });
    }) && SafeFile::Writes == writesBefore + 1 && !nested && !newStream && pcmPeak > 0,
          "an exclusive checkpoint must write once while leaving in-memory PCM mixing available");
    Check(mixer.PlayStream(std::make_unique<Stream>(), 1, 0, true, AudioMixer::GroupMusic) != 0,
          "opening streams must resume as soon as the window closes");
    std::cout << "audio gate deferred before releasing a blocked refill, blocked stream admission during publication, mixed PCM peak="
              << pcmPeak << '\n';
}

struct DecoderUse {
    unsigned Reads = 0, Rewinds = 0, Closes = 0, Overlaps = 0;
    bool StorageHeld = false;
};

class AuditedWavStream final : public simaudio::AudioStream {
public:
    AuditedWavStream(std::unique_ptr<simaudio::WavStream> source, DecoderUse& use)
        : Source(std::move(source)), Use(use) {}
    ~AuditedWavStream() override { ++Use.Closes; Use.Overlaps += Use.StorageHeld; }
    int Channels() const override { return Source->Channels(); }
    int Rate() const override { return Source->Rate(); }
    int Read(int16_t* out, int frames) override {
        ++Use.Reads;
        Use.Overlaps += Use.StorageHeld;
        return Source->Read(out, frames);
    }
    bool Rewind() override {
        ++Use.Rewinds;
        Use.Overlaps += Use.StorageHeld;
        return Source->Rewind();
    }
private:
    std::unique_ptr<simaudio::WavStream> Source;
    DecoderUse& Use;
};

static void TestContinuousStreaming(const fs::path& root) {
    fs::create_directories(root);
    simaudio::SoundBuffer tone;
    tone.Channels = 2;
    tone.Rate = 44100;
    for (int i = 0; i < 9217; ++i) {
        tone.Samples.push_back(int16_t(1800 + i % 221));
        tone.Samples.push_back(int16_t(2400 - i % 183));
    }
    const auto wav = (root / "loop.wav").string();
    Check(simaudio::WriteWavFile(wav, tone), "cannot prepare file-backed audible PCM");
    auto decoded = simaudio::WavStream::Open(wav);
    Check(bool(decoded), "cannot open the WAV loop");
    DecoderUse use;
    std::mutex lock;
#ifdef __3DS__
    constexpr int Rate = 32728;
#else
    constexpr int Rate = 48000;
#endif
    constexpr int CallbackFrames = 1024;
    AudioMixer mixer(Rate), control(Rate);
    mixer.SetLock([](void* data) { static_cast<std::mutex*>(data)->lock(); },
                  [](void* data) { static_cast<std::mutex*>(data)->unlock(); }, &lock,
                  [](void* data) { return static_cast<std::mutex*>(data)->try_lock(); });
    mixer.SetStreamReadAhead(true);
    const auto voice = mixer.PlayStream(std::make_unique<AuditedWavStream>(std::move(decoded), use),
                                        1, 0, true, AudioMixer::GroupMusic);
    const auto controlVoice = control.PlayStream(simaudio::WavStream::Open(wav), 1, 0, true, AudioMixer::GroupMusic);
    Check(voice && controlVoice, "both layouts need the same real WAV loop");
    std::array<int16_t, CallbackFrames * 2> output{}, expected{};
    bool samePCM = true, audibleWhilePublishing = true, silentWhilePaused = true;
    int callbacksAtPublication = 0;
    bool paused = false;
    const auto mix = [&](int frames) {
        mixer.Mix(output.data(), frames);
        control.Mix(expected.data(), frames);
        samePCM &= std::equal(output.begin(), output.begin() + frames * 2, expected.begin());
    };
    const auto probePublication = [&]() {
        // The callback runs on a different thread while the real checkpoint's
        // storage window is held. The comparison mixer is only an oracle and
        // reads after the production window has closed.
        std::thread callback([&]() { mixer.Mix(output.data(), CallbackFrames); });
        callback.join();
        ++callbacksAtPublication;
        if (paused) silentWhilePaused &= mixer.LastPeak() == 0;
        else audibleWhilePublishing &= mixer.LastPeak() > 0 &&
            std::all_of(output.begin(), output.end(), [](int16_t value) { return value >= 1700; });
    };
    const auto storageGate = [&](auto publish) noexcept {
        return mixer.WithExclusiveStorage([&]() noexcept {
            use.StorageHeld = true;
#if defined(__linux__) && defined(ODH_RECOVERY_TEST_WRAP_RENAME)
            DuringRecoveryPublication = probePublication;
#else
            probePublication();
#endif
            const bool result = publish();
#if defined(__linux__) && defined(ODH_RECOVERY_TEST_WRAP_RENAME)
            DuringRecoveryPublication = {};
#endif
            use.StorageHeld = false;
            return result;
        });
    };
    SessionLog log;
    log.StartRecovery(root.string());
    const auto writes = SafeFile::Writes;
    int playingWrites = 0, pausedWrites = 0;
    for (int attempt = 0; attempt < 90; ++attempt) {
        if (attempt == 45) {
            paused = true;
            mixer.SetPaused(voice, true);
            control.SetPaused(controlVoice, true);
        }
        for (int remaining = Rate * 2; remaining > 0;) {
            const int frames = std::min(CallbackFrames, remaining);
            mix(frames);
            remaining -= frames;
        }
        if (attempt == 0 || attempt == 45) {
            log.Note(SessionLog::Event::Save, 69, unsigned(attempt));
            log.RequestCheckpoint(SessionLog::CheckpointStage::PlayerSave);
        }
        Append(log, paused ? "loop paused, frame completed\n" : "loop playing, frame completed\n");
        const bool written = log.ServiceRecovery(uint64_t(attempt) * 2000, storageGate);
        if (written) {
            control.Mix(expected.data(), CallbackFrames);
            samePCM &= output == expected;
            if (paused) ++pausedWrites;
            else ++playingWrites;
        }
    }
    Check(samePCM && audibleWhilePublishing && silentWhilePaused, "no change to audible or paused PCM at callback-sized windows");
    Check(playingWrites == 3 && pausedWrites == 3 && callbacksAtPublication == 6 && SafeFile::Writes - writes == 6,
          "180 s retain all six due checkpoints without stopping the loop");
    Check(use.Reads > 100 && use.Rewinds > 100 && use.Overlaps == 0 && mixer.IsPlaying(voice),
          "a live WAV really read and looped, with no decoder I/O during publication");
    const auto latest = Read(root / Active);
    Check(latest.find("checkpoint=completed-frame schema=3 sequence=7 attempts=6 deferred=0") != std::string::npos &&
          latest.find("loop paused, frame completed") != std::string::npos,
          "startup, save and periodic milestones survive active and paused loops");

    paused = false;
    mixer.SetPaused(voice, false);
    control.SetPaused(controlVoice, false);
    mix(CallbackFrames);
    Append(log, std::string(34000, 'h'));
    const auto beforeArchive = SafeFile::Writes;
    Check(!log.ServiceRecovery(179000, storageGate),
          "history pressure between periodic checkpoints cannot publish another rolling checkpoint");
    control.Mix(expected.data(), CallbackFrames);
    Check(SafeFile::Writes == beforeArchive + 1 && Read(root / Active) == latest &&
          callbacksAtPublication == 7 && output == expected && use.Overlaps == 0,
          "archive-only publication uses the same exclusive window while preserving buffered PCM");
    mix(CallbackFrames);
    int fullCallbacks = 0;
    bool fellSilent = false, heldPosition = false;
    Check(mixer.WithExclusiveStorage([&]() noexcept {
        use.StorageHeld = true;
        for (int i = 0; i < 12; ++i) {
            const auto before = mixer.Position(voice);
            mixer.Mix(output.data(), CallbackFrames);
            if (std::all_of(output.begin(), output.end(), [](int16_t value) { return value >= 1700; })) ++fullCallbacks;
            if (mixer.LastPeak() == 0) {
                fellSilent = true;
                heldPosition = mixer.Position(voice) == before;
            }
        }
        use.StorageHeld = false;
        return true;
    }), "forced long storage window could not start");
    const auto beforeResume = mixer.Position(voice);
    mixer.Mix(output.data(), CallbackFrames);
    Check(fullCallbacks >= 1 && fellSilent && heldPosition && mixer.Position(voice) > beforeResume && mixer.LastPeak() >= 1800,
          "bounded PCM margin fades if exhausted and resumes the same stream without a seek or lost frames");
    const auto closes = use.Closes;
    bool closeDeferred = false;
    Check(mixer.WithExclusiveStorage([&]() noexcept {
        use.StorageHeld = true;
        mixer.StopAll();
        closeDeferred = use.Closes == closes && !mixer.IsPlaying(voice);
        use.StorageHeld = false;
        return true;
    }), "cannot exercise decoder close");
    Check(closeDeferred && use.Closes == closes + 1 && use.Overlaps == 0, "decoder close is deferred through the exclusive window");
    std::cout << "audio: 90 polls/180s (" << Rate << " Hz); save/periodic checkpoints active=" << playingWrites
              << " paused=" << pausedWrites << " deferrals=0; PCM matched " << callbacksAtPublication
              << " callbacks of " << CallbackFrames << " frames including archive-only publication; long window margin=" << fullCallbacks
              << " full callbacks then fade/hold/resume; reads=" << use.Reads << " rewinds=" << use.Rewinds
              << " closes=" << use.Closes << " overlaps=" << use.Overlaps << '\n';
}

static void TestCheckpoints(const fs::path& root) {
    fs::create_directories(root);
    const auto active = root / Active;
    const auto previous = root / Previous;
    const auto report = root / Exported;
    SessionLog log;
    log.StartRecovery(root.string());
    const auto startup = Read(active);
    Check(startup.find("status=incomplete") != std::string::npos, "startup must persist an incomplete marker");
    log.Note(SessionLog::Event::LotRequested, 69);
    log.RequestFirstLoadCheckpoint();
    Check(Read(active) == startup, "the lot callback must not write during frame work");
    Check(log.ServiceRecovery(0, Ready), "first presented loading frame must persist the pending milestone");
    const auto beforeLoad = Read(active);
    Check(beforeLoad.find("kind=lot-requested sample=first count=1 seq=1 house=69") != std::string::npos,
          "first loading boundary persists the selected lot");
    log.Note(SessionLog::Event::LotRequested, 26);
    log.RequestFirstLoadCheckpoint();
    const auto writes = SafeFile::Writes;
    Check(!log.ServiceRecovery(4000, Ready) && SafeFile::Writes == writes, "loading checkpoint is requested only once");
    log.Note(SessionLog::Event::Save, 69);
    log.RequestCheckpoint(SessionLog::CheckpointStage::PlayerSave);
    Check(Read(active) == beforeLoad && log.ServiceRecovery(4000, Ready),
          "the save callback requests a checkpoint after the frame without performing its I/O");
    const auto lastCheckpoint = Read(active);
    Check(lastCheckpoint.find("kind=save sample=first count=1 seq=3 house=69") != std::string::npos,
          "serialized checkpoint persists a gameplay milestone");

    constexpr std::string_view boot = "boot: carreira e esta\xc3\xa7\xc3\xa3o\n";
    Append(log, boot);
    log.Note(SessionLog::Event::RuntimeError, 2, 1, "first error");
    const std::string bulk(256 * 1024, 'x');
    constexpr std::string_view last = "\nrecent text\n";
    for (int repeat = 0; repeat < 16; ++repeat) {
        Append(log, bulk);
        Append(log, last);
        log.Note(SessionLog::Event::LotReady, 69);
    }
    log.Note(SessionLog::Event::RuntimeError, 3, 0, std::string(159, 'a') + "\xc3\xa7 tail");
    Check(Read(active) == lastCheckpoint && !fs::exists(report), "normal capture must not create or update files");
    std::string error;
    Check(!log.Export((root / "missing" / Exported).string(), &error),
          "export into a missing directory must fail");
    Check(Read(active) == lastCheckpoint, "failed export preserves recovery");
    Check(log.Export(report.string(), &error, [](FILE* file) noexcept {
        return std::fputs("extra diagnostic section\n", file) >= 0;
    }), "export must succeed in a writable cache");
    const auto text = Read(report);
    Check(!fs::exists(active), "normal exit removes only the current recovery record");
    Check(text.find(boot) != std::string::npos && text.find(last) != std::string::npos, "keeps the beginning and tail");
    Check(text.find("gap before recent text") != std::string::npos, "identifies the missing interval");
    Check(text.find("kind=runtime-error sample=first count=2 seq=4 house=2 detail=1 message_truncated=0 first error") != std::string::npos,
          "first error survives wrap");
    Check(text.find("kind=runtime-error sample=latest count=2 seq=21 house=3 detail=0 message_truncated=1 " +
            std::string(159, 'a') + "\n") != std::string::npos, "latest error keeps valid UTF-8 at the boundary");
    Check(text.find("kind=lot-ready sample=latest count=16") != std::string::npos, "preserves the milestone count");
    Check(text.size() < 66 * 1024U && text.find("extra diagnostic section") != std::string::npos,
          "bounded report with separate extra section");
    Write(root / Active, lastCheckpoint); // A stop immediately after publishing the completed report.
    SessionLog afterExport;
    afterExport.StartRecovery(root.string());
    Check(!fs::exists(previous), "recovery from an already exported session is ignored on relaunch");
    std::cout << "clean export bytes=" << text.size() << ", appending after save performed no file writes\n";
}

#if defined(__linux__)
#if defined(ODH_RECOVERY_TEST_WRAP_RENAME)
static bool KillOnPublication = false;
static bool ArchiveOutOfSpace = false;
static unsigned ArchiveSpaceFailures = 0;
enum class CompletedBoundary { None, BeforeReplace, AfterReplace, BeforeHistoryReplace };
static CompletedBoundary KillDuringCompletedRotation = CompletedBoundary::None;
extern "C" int __real_rename(const char* from, const char* to);
extern "C" int __wrap_rename(const char* from, const char* to) {
    // Observe the real SafeFile replacement after it closes the complete .new
    // and moves the old target to .bak, immediately before publishing .new.
    std::string_view source(from), dest(to);
    const bool publication = source.size() == dest.size() + 4 &&
        source.substr(0, dest.size()) == dest && source.substr(dest.size()) == ".new";
    const auto target = [&](std::string_view name) {
        return publication && dest.size() >= name.size() && dest.substr(dest.size() - name.size()) == name;
    };
    if (target(Active)) {
        if (KillOnPublication) ::kill(::getpid(), SIGKILL);
    }
    const bool archiveTarget = publication && dest.find("/opendollhouse-log-history/session-") != std::string_view::npos;
    if (DuringRecoveryPublication && (target(Active) || archiveTarget)) DuringRecoveryPublication();
    const auto archiveBackup = std::string_view("opendollhouse-session.log.bak");
    if (KillDuringCompletedRotation == CompletedBoundary::BeforeHistoryReplace &&
        dest.size() >= PreviousExport.size() && dest.substr(dest.size() - PreviousExport.size()) == PreviousExport &&
        source.size() >= archiveBackup.size() && source.substr(source.size() - archiveBackup.size()) == archiveBackup)
        ::kill(::getpid(), SIGKILL);
    if (ArchiveOutOfSpace && archiveTarget) {
        ++ArchiveSpaceFailures;
        errno = ENOSPC;
        return -1;
    }
    const bool completed = target(Exported);
    if (completed && KillDuringCompletedRotation == CompletedBoundary::BeforeReplace) ::kill(::getpid(), SIGKILL);
    const int result = __real_rename(from, to);
    if (completed && result == 0 && KillDuringCompletedRotation == CompletedBoundary::AfterReplace) ::kill(::getpid(), SIGKILL);
    return result;
}
#endif

static void KillSelf() {
    ::kill(::getpid(), SIGKILL);
    std::_Exit(99);
}

static std::string ArchiveBlock(std::string_view label, unsigned index) {
    return std::string(label) + "-block-" + std::to_string(index) + '\n' +
        std::string(6144, char('a' + index % 26)) + '\n';
}

static int ArchiveChild(SessionLog& log, const fs::path& root, std::string_view mode) {
    const bool pressure = mode == "archive-pressure";
    for (unsigned i = 0; i < (pressure ? 6u : 24u); ++i) {
        Append(log, ArchiveBlock(mode, i));
#if defined(ODH_RECOVERY_TEST_WRAP_RENAME)
        ArchiveOutOfSpace = mode == "archive-space" && ArchiveSpaceFailures == 0;
#endif
        log.ServiceRecovery(i * 2000, Ready);
#if defined(ODH_RECOVERY_TEST_WRAP_RENAME)
        ArchiveOutOfSpace = false;
#endif
    }
#if defined(ODH_RECOVERY_TEST_WRAP_RENAME)
    if (mode == "archive-space") Check(ArchiveSpaceFailures == 2, "inject ENOSPC during both real publish attempts");
#endif
    if (pressure) {
        Append(log, std::string(256 * 1024, 'p'));
        Append(log, "\npressure-end\n");
        const auto writes = SafeFile::Writes;
        log.ServiceRecovery(12000, Busy);
        Check(SafeFile::Writes == writes, "heavy capture cannot write when the storage gate denies admission");
        log.ServiceRecovery(14000, Ready);
        Append(log, "\nunpublished-after-boundary\n");
        KillSelf();
    }
    std::string error;
    Check(log.Export((root / Exported).string(), &error), "archive session should close normally");
    return 0;
}

static int Child(const fs::path& root, std::string_view mode) {
    SessionLog log;
    log.StartRecovery(root.string());
    if (mode == "relaunch") return 0;
    if (mode.substr(0, 8) == "archive-") return ArchiveChild(log, root, mode);
    if (mode.substr(0, 7) == "normal-") {
        Append(log, std::string(mode) + "-head\n");
        Append(log, std::string(256 * 1024, 's'));
        Append(log, "\n" + std::string(mode) + "-tail\n");
        log.Note(SessionLog::Event::LotReady, 69, 0, mode);
        log.RequestCheckpoint(SessionLog::CheckpointStage::BeforeLoad);
        Check(log.ServiceRecovery(0, Ready), "completed session fixture needs a distinct recovery record");
#if defined(ODH_RECOVERY_TEST_WRAP_RENAME)
        if (mode == "normal-c-before") KillDuringCompletedRotation = CompletedBoundary::BeforeReplace;
        if (mode == "normal-d-after") KillDuringCompletedRotation = CompletedBoundary::AfterReplace;
        if (mode == "normal-e-history") KillDuringCompletedRotation = CompletedBoundary::BeforeHistoryReplace;
#endif
        const auto extra = mode == "normal-failed" ? +[](FILE*) noexcept { return false; } : nullptr;
        std::string error;
        const bool exported = log.Export((root / Exported).string(), &error, extra);
        Check(exported == (mode != "normal-failed"), "unexpected result from the normal export fixture");
        return 0;
    }
    const auto startup = Read(root / Active);
    const auto writesAtStart = SafeFile::Writes;
    Check(!log.ServiceRecovery(0, Ready), "periodic checkpoint must start with a full ordinary interval");
    Check(!log.ServiceRecovery(29999, Ready), "no early rolling checkpoint during quiet gameplay");
    Append(log, BeforeBurst);
    const std::string bulk(256 * 1024, 'q');
    for (int i = 0; i < 16; ++i) Append(log, bulk);
    log.Note(SessionLog::Event::LotRequested, 69);
    log.Note(SessionLog::Event::LotReady, 69);
    Append(log, BeforeCrash);
    Check(!log.ServiceRecovery(30000, Busy), "no checkpoint while reader owns storage");
    Check(!log.ServiceRecovery(31999, Busy), "refusal may not busy poll");
    Check(!log.ServiceRecovery(32000, Busy), "still no IO window while the reader owns storage");
    Check(SafeFile::Writes == writesAtStart && Read(root / Active) == startup,
          "millions of captured bytes and two denied windows must do zero file writes");
    if (mode == "no-window") KillSelf();
    Check(log.ServiceRecovery(34000, Ready), "a suitable late frame must capture the long-session tail");
    if (mode == "crash") {
        Append(log, AfterCheckpoint);
        KillSelf();
    }
#if defined(ODH_RECOVERY_TEST_WRAP_RENAME)
    if (mode == "publishing") {
        log.Note(SessionLog::Event::RuntimeError, 69, 42, "wrapper enters actual rename transaction");
        Append(log, PublicationTail);
        log.RequestCheckpoint(SessionLog::CheckpointStage::PlayerSave);
        KillOnPublication = true;
        log.ServiceRecovery(36000, Ready);
        return 98; // The real transaction must be interrupted by the wrapper.
    }
#endif
    return 97;
}

static void Run(const char* executable, const fs::path& root, const char* mode, bool killExpected) {
    const auto child = ::fork();
    Check(child >= 0, "fork failed");
    if (child == 0) {
        ::execl(executable, executable, root.c_str(), mode, nullptr);
        std::_Exit(127);
    }
    int status = 0;
    Check(::waitpid(child, &status, 0) == child, "waitpid failed");
    if (killExpected) Check(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL, "expected real SIGKILL without Export");
    else Check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "the recovery relaunch must complete");
}

struct SegmentReport {
    std::string Text;
    unsigned long long Through = 0, Gaps = 0;
    bool Final = false;
    unsigned Segments = 0;
};

static SegmentReport ReadSegments(const fs::path& session) {
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(session))
        if (entry.path().extension() == ".txt") files.push_back(entry.path());
    std::sort(files.begin(), files.end());
    SegmentReport result;
    for (const auto& path : files) {
        std::ifstream file(path, std::ios::binary);
        std::string line;
        unsigned long long from = 0, through = 0;
        int final = 0;
        const bool read = bool(std::getline(file, line));
        Check(read && std::sscanf(line.c_str(), "[session-history] schema=1 from=%llu through=%llu final=%d",
              &from, &through, &final) == 3 && from == result.Through && !result.Final, "segments must be contiguous and ordered");
        uint32_t hash = 2166136261u;
        unsigned long long gaps = 0;
        while (std::getline(file, line) && line.rfind("[session-history] end ", 0) != 0) {
            unsigned long count = 0;
            unsigned long long begin = 0, end = 0;
            if (std::sscanf(line.c_str(), "gap %llu %llu", &begin, &end) == 2) {
                Check(begin == result.Through && end > begin && end <= through, "gap must describe the actual missing range");
                gaps += end - begin;
                result.Through = end;
            } else {
                Check(std::sscanf(line.c_str(), "data %lu", &count) == 1 && count && count <= 8192 &&
                      result.Through + count <= through, "data record must stay in bounds");
                std::string payload(count, '\0');
                file.read(payload.data(), static_cast<std::streamsize>(count));
                Check(bool(file) && file.get() == '\n', "a segment cannot accept an incomplete payload");
                for (unsigned char byte : payload) hash = (hash ^ byte) * 16777619u;
                result.Text += payload;
                result.Through += count;
            }
        }
        unsigned long long recordedGaps = 0;
        unsigned long contended = 0;
        unsigned expectedHash = 0;
        Check(std::sscanf(line.c_str(), "[session-history] end gap_bytes=%llu contended_bytes=%lu hash=%x",
             &recordedGaps, &contended, &expectedHash) == 3 && recordedGaps == gaps &&
             !contended && expectedHash == hash && result.Through == through && file.peek() == EOF,
             "published segment must have a verified boundary, length, gaps and checksum");
        result.Gaps += gaps;
        result.Final = final != 0;
        ++result.Segments;
    }
    return result;
}

static void TestIncrementalHistory(const char* executable, const fs::path& root) {
    fs::create_directories(root);
    Write(root / Exported, "legacy completed text\n");
    Write(root / PreviousExport, "legacy earlier text\n");
    for (const auto* mode : {"archive-a", "archive-b", "archive-c", "archive-space"})
        Run(executable, root, mode, false);
    Check(Read(root / Exported).find("archive-space-block-12") == std::string::npos,
          "the compact final TXT alone cannot contain the middle of the long session");
    Run(executable, root, "archive-pressure", true);
    Run(executable, root, "relaunch", false);
    const auto history = root / Archive;
    Check(Read(history / "legacy-latest.txt") == "legacy completed text\n" &&
          Read(history / "legacy-previous.txt") == "legacy earlier text\n", "first startup keeps preexisting last/prior reports");
    unsigned completed = 0, interrupted = 0;
    for (const auto& entry : fs::directory_iterator(history)) {
        if (!entry.is_directory()) continue;
        const auto report = ReadSegments(entry.path());
        if (report.Final) {
            const auto sep = report.Text.find("-block-");
            Check(sep != std::string::npos && report.Segments > 2, "long history must use incremental publication");
            const auto label = report.Text.substr(0, sep);
            std::string expected;
            for (unsigned i = 0; i < 24; ++i) expected += ArchiveBlock(label, i);
            Check(report.Text == expected && report.Gaps == 0 && report.Through == expected.size(),
                  "complete history preserves the original middle beyond RAM, including a retry after ENOSPC");
            ++completed;
        } else {
            Check(report.Text.find("pressure-end") != std::string::npos &&
                  report.Text.find("unpublished-after-boundary") == std::string::npos && report.Gaps > 0,
                  "pressure marks overwritten bytes, and abrupt exit stops at the last published segment");
            ++interrupted;
            std::cout << "archive: abrupt boundary=" << report.Through << " bytes, missing=" << report.Gaps << " bytes\n";
        }
    }
    Check(completed == 4 && interrupted == 1, "archive retains three successive sessions, ENOSPC retry and independent crash");
    std::cout << "archive: four complete histories over 147000 bytes each, original middle and legacy TXT preserved\n";
}

static void TestRetainedSessions(const char* executable, const fs::path& root) {
    fs::create_directories(root);
    const auto active = root / Active;
    const auto latest = root / Exported;
    const auto prior = root / PreviousExport;
    const auto crashed = root / Previous;
    Run(executable, root, "normal-a", false);
    const auto first = Read(latest);
    Check(first.find("normal-a-head") != std::string::npos && first.find("normal-a-tail") != std::string::npos &&
          first.find("gap before recent text") != std::string::npos && first.size() < 66 * 1024 && !fs::exists(prior),
          "first normal session keeps bounded head/tail and a declared gap");
    Run(executable, root, "normal-b", false);
    const auto second = Read(latest);
    Check(second.find("normal-b-head") != std::string::npos && second.find("normal-b-tail") != std::string::npos &&
          second.find("normal-a-tail") == std::string::npos && first == Read(prior) && !fs::exists(active),
          "separate processes retain both completed sessions before collecting their TXT files");
    Run(executable, root, "normal-failed", false);
    Check(Read(latest) == second && Read(prior) == first && fs::exists(active),
          "an unsuccessful export may not overwrite either completed report");
    Run(executable, root, "crash", true);
    const auto abrupt = Read(active);
    Run(executable, root, "relaunch", false);
    Check(Read(latest) == second && Read(prior) == first && Read(crashed) == abrupt &&
          abrupt.find(BeforeCrash) != std::string::npos && abrupt.find(AfterCheckpoint) == std::string::npos,
          "a subsequent interrupted session has its own recovery report without displacing A or B");
#if defined(ODH_RECOVERY_TEST_WRAP_RENAME)
    Run(executable, root, "normal-c-before", true);
    const auto beforeCommit = Read(active);
    Check(!fs::exists(latest) && Read(latest.string() + ".bak") == second && Read(prior) == first,
          "the real process died after stashing B but before publishing C");
    Run(executable, root, "relaunch", false);
    Check(Read(latest) == second && Read(prior) == first && Read(crashed) == beforeCommit &&
          beforeCommit.find("normal-c-before-tail") != std::string::npos,
          "relaunch restores uncommitted rotation and retains C only as interrupted");
    Run(executable, root, "normal-d-after", true);
    const auto afterCommit = Read(latest);
    Check(afterCommit.find("normal-d-after-tail") != std::string::npos &&
          Read(latest.string() + ".bak") == second && Read(prior) == first,
          "the real process died after publishing D but before rotating its predecessor into history");
    Run(executable, root, "relaunch", false);
    Check(Read(latest) == afterCommit && Read(prior) == second && Read(crashed) == beforeCommit &&
          !fs::exists(latest.string() + ".bak"), "relaunch promotes B into history and recognizes D as already exported");
    Run(executable, root, "normal-e-history", true);
    const auto historyCommit = Read(latest);
    Check(!fs::exists(prior) && Read(prior.string() + ".bak") == second &&
          Read(latest.string() + ".bak") == afterCommit && historyCommit.find("normal-e-history-tail") != std::string::npos,
          "the real process died between the history backup and the previous-session publication");
    Run(executable, root, "relaunch", false);
    Check(Read(latest) == historyCommit && Read(prior) == afterCommit && Read(crashed) == beforeCommit &&
          !fs::exists(latest.string() + ".bak") && !fs::exists(prior.string() + ".bak"),
          "the next session repairs the isolated history transaction and removes its temporary backups");
#endif
    std::cout << "retention: normal A/B bytes=" << first.size() << '/' << second.size()
              << "; failed export and independent abrupt report preserved both"
#if defined(ODH_RECOVERY_TEST_WRAP_RENAME)
              << "; real SIGKILL at three completed/history publication boundaries recovered both reports"
#endif
              << '\n';
}

static void TestAbruptRecovery(const char* executable, const fs::path& root) {
    const auto active = root / Active;
    const auto previous = root / Previous;
    const auto report = root / Exported;
    fs::create_directories(root);
    Run(executable, root, "crash", true);
    const auto interrupted = Read(active);
    constexpr size_t CaptureBytes = 16 * 256 * 1024 + BeforeCrash.size() + BeforeBurst.size();
#ifdef __3DS__
    constexpr size_t TailBytes = 4096;
#else
    constexpr size_t TailBytes = 8192;
#endif
    Check(interrupted.find(BeforeCrash) != std::string::npos && interrupted.find(AfterCheckpoint) == std::string::npos,
          "recovery must contain exactly through the last checkpoint");
    Check(interrupted.find("checkpoint=completed-frame schema=3 sequence=2 attempts=3 deferred=2 publication_failures=0") != std::string::npos,
          "checkpoint must report its real sequence, attempts and deferrals");
    Check(interrupted.find("captured_bytes=" + std::to_string(CaptureBytes) +
                          " recent_bytes=" + std::to_string(TailBytes) +
                          " lost_before_tail_bytes=" + std::to_string(CaptureBytes - TailBytes)) != std::string::npos,
          "checkpoint must count the original bytes, retained tail and gap");
    Check(interrupted.size() < TailBytes + 5120 && !fs::exists(report), "recovery is bounded and a clean report is absent after SIGKILL");
    const auto archive = root / Archive;
    int archiveCount = 0;
    for (const auto& entry : fs::directory_iterator(archive)) {
        if (!entry.is_directory()) continue;
        const auto log = ReadSegments(entry.path());
        Check(log.Text.find(BeforeBurst) == 0 && log.Text.find(BeforeCrash) != std::string::npos &&
              log.Text.find(AfterCheckpoint) == std::string::npos && log.Gaps > 0,
              "a late first archive salvages the fixed beginning and recent ring, with a genuine gap in between");
        ++archiveCount;
    }
    Check(archiveCount == 1, "a late eligible window must publish the original session's archive");
    Run(executable, root, "relaunch", false);
    Check(Read(previous) == interrupted, "a new process must preserve the whole verified TXT byte for byte");
    Run(executable, root, "no-window", true);
    Check(Read(active).find("checkpoint=startup") != std::string::npos &&
          Read(active).find(BeforeCrash) == std::string::npos, "no eligible window must leave the startup boundary");
    Run(executable, root, "relaunch", false);
    Check(Read(previous) == interrupted && !fs::exists(report),
          "a second restart with no eligible window must keep the last useful interrupted TXT");
    std::cout << "SIGKILL and relaunch recovered " << TailBytes << " recent bytes out of " << CaptureBytes
              << " (gap " << CaptureBytes - TailBytes << "), with zero writes in denied windows\n";

#if defined(ODH_RECOVERY_TEST_WRAP_RENAME)
    const auto publishRoot = root / "publishing";
    fs::create_directories(publishRoot);
    Run(executable, publishRoot, "publishing", true);
    const auto publishTarget = publishRoot / Active;
    const auto newReport = fs::path(publishTarget.string() + ".new");
    const auto backup = fs::path(publishTarget.string() + ".bak");
    const auto pending = Read(newReport);
    const auto lastCommitted = Read(backup);
    Check(!fs::exists(publishTarget) && pending.find(PublicationTail) != std::string::npos &&
          lastCommitted.find(BeforeCrash) != std::string::npos, "actual replacement must leave both complete candidates");
    Run(executable, publishRoot, "relaunch", false);
    Check(Read(publishRoot / Previous) == pending, "relaunch must adopt a complete unpublished candidate");

    const auto corruptRoot = root / "corrupt";
    fs::create_directories(corruptRoot);
    auto corrupt = pending;
    corrupt[corrupt.find(PublicationTail) + 2] ^= 1; // Keep the same byte size and final marker.
    Write((corruptRoot / Active).string() + ".new", corrupt);
    Write((corruptRoot / Active).string() + ".bak", lastCommitted);
    Run(executable, corruptRoot, "relaunch", false);
    Check(Read(corruptRoot / Previous) == lastCommitted, "relaunch must reject a torn tail with an intact final marker");
    std::cout << "SIGKILL between real renames adopted a validated .new, and a corrupt tail restored .bak\n";
#endif
}
#endif

int main(int argc, char** argv) try {
#if defined(__linux__)
    if (argc == 3) return Child(argv[1], argv[2]);
#endif
    Check(argc == 2, "expected an output directory");
    const fs::path root = fs::path(argv[1]) / "portable-session-log-fixture";
    fs::remove_all(root);
    TestStartupFallback(root / "startup-fallback");
    TestMixerWindow(root / "mixer");
    TestContinuousStreaming(root / "continuous");
    TestCheckpoints(root / "normal");
#if defined(__linux__)
    TestAbruptRecovery(argv[0], root / "crashes");
    TestRetainedSessions(argv[0], root / "history");
    TestIncrementalHistory(argv[0], root / "incremental");
#endif
    if (!std::getenv("ODH_KEEP_SESSION_LOG_FIXTURE")) fs::remove_all(root);
    std::cout << "Portable session log contract passed, collector=" << sizeof(SessionLog) << " bytes\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
