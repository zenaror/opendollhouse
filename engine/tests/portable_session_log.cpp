/* SPDX-License-Identifier: MPL-2.0 */
#include "audio/AudioMixer.h"
#include "platform/common/SessionLog.h"

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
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
constexpr std::string_view BeforeCrash = "\ncheckpoint-just-before-crash\n";
constexpr std::string_view AfterCheckpoint = "\nafter-checkpoint-must-not-be-in-recovery\n";
constexpr std::string_view PublicationTail = "\nwrapping-new-publication\n";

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
    auto* stream = new Stream;
    Check(mixer.PlayStream(std::unique_ptr<Stream>(stream), 1, 0, true, AudioMixer::GroupMusic) != 0,
          "could not install a stream");
    bool ran = false;
    Check(!mixer.WithNoStreaming([&]() noexcept { ran = true; return true; }) && !ran,
          "a live stream must keep ownership, with no checkpoint");
    std::array<int16_t, 64> output{};
    mixer.Mix(output.data(), static_cast<int>(output.size() / 2));
    Check(stream->Reads > 0, "the stream must really access its decoder outside the window");
    mixer.StopAll();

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
        return log.ServiceRecovery(0, [&](auto publish) noexcept { return mixer.WithNoStreaming(publish); });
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
        return mixer.WithNoStreaming([&]() noexcept {
            nested = mixer.WithNoStreaming(reserved);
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
extern "C" int __real_rename(const char* from, const char* to);
extern "C" int __wrap_rename(const char* from, const char* to) {
    // Observe the real SafeFile replacement after it closes the complete .new
    // and moves the old target to .bak, immediately before publishing .new.
    std::string_view source(from), dest(to);
    if (KillOnPublication && source.size() == dest.size() + 4 &&
        source.substr(0, dest.size()) == dest && source.substr(dest.size()) == ".new" &&
        dest.size() >= Active.size() && dest.substr(dest.size() - Active.size()) == Active)
        ::kill(::getpid(), SIGKILL);
    return __real_rename(from, to);
}
#endif

static void KillSelf() {
    ::kill(::getpid(), SIGKILL);
    std::_Exit(99);
}

static int Child(const fs::path& root, std::string_view mode) {
    SessionLog log;
    log.StartRecovery(root.string());
    if (mode == "relaunch") return 0;
    const auto startup = Read(root / Active);
    const auto writesAtStart = SafeFile::Writes;
    Check(!log.ServiceRecovery(0, Ready), "periodic checkpoint must start with a full ordinary interval");
    const std::string bulk(256 * 1024, 'q');
    for (int i = 0; i < 16; ++i) Append(log, bulk);
    log.Note(SessionLog::Event::LotRequested, 69);
    log.Note(SessionLog::Event::LotReady, 69);
    Append(log, BeforeCrash);
    Check(!log.ServiceRecovery(29999, Ready), "no early write during long gameplay");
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

static void TestAbruptRecovery(const char* executable, const fs::path& root) {
    const auto active = root / Active;
    const auto previous = root / Previous;
    const auto report = root / Exported;
    fs::create_directories(root);
    Run(executable, root, "crash", true);
    const auto interrupted = Read(active);
    constexpr size_t CaptureBytes = 16 * 256 * 1024 + BeforeCrash.size();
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
    Check(interrupted.size() < TailBytes + 5120 && !fs::exists(report), "only the bounded recovery may exist after SIGKILL");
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
    TestMixerWindow(root / "mixer");
    TestCheckpoints(root / "normal");
#if defined(__linux__)
    TestAbruptRecovery(argv[0], root / "crashes");
#endif
    if (!std::getenv("ODH_KEEP_SESSION_LOG_FIXTURE")) fs::remove_all(root);
    std::cout << "Portable session log contract passed, collector=" << sizeof(SessionLog) << " bytes\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
