/* SPDX-License-Identifier: MPL-2.0 */
#include "platform/common/SessionLog.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using odh::console::SessionLog;

static void Check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

static std::string Read(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

int main(int argc, char** argv) try {
    Check(argc == 2, "expected an output directory");
    const fs::path root = fs::path(argv[1]) / "portable-session-log-fixture";
    fs::create_directories(root);
    const auto recovery = root / "opendollhouse-recovery.txt";
    const auto previous = root / "opendollhouse-previous-recovery.txt";
    const auto report = root / "opendollhouse-session.log";
    for (const auto& path : {recovery, previous, report}) fs::remove(path);

    {
        SessionLog interrupted;
        interrupted.StartRecovery(root.string());
        Check(Read(recovery).find("status=incomplete") != std::string::npos, "startup persists an incomplete marker");
        interrupted.Note(SessionLog::Event::LotRequested, 69);
        interrupted.CheckpointFirstLoad();
        const auto beforeLoad = Read(recovery);
        Check(beforeLoad.find("kind=lot-requested sample=first count=1 seq=1 house=69") != std::string::npos,
              "first loading boundary persists the selected lot");
        interrupted.Note(SessionLog::Event::LotRequested, 26);
        interrupted.CheckpointFirstLoad();
        Check(Read(recovery) == beforeLoad, "automatic loading checkpoint is limited to one per session");
        interrupted.Note(SessionLog::Event::Save, 69);
        interrupted.Checkpoint(SessionLog::CheckpointStage::PlayerSave);
        Check(Read(recovery).find("kind=save sample=first count=1 seq=3 house=69") != std::string::npos,
              "serialized checkpoint persists a gameplay milestone");
    } // A process that stops before Export leaves its recovery file.
    const auto interrupted = Read(recovery);
    fs::rename(recovery, recovery.string() + ".bak"); // interruption during SafeFile replacement
    std::ofstream(recovery.string() + ".new") << "[session-log] status=incomplete partial\n";
    {
        SessionLog anotherStartupFailure;
        anotherStartupFailure.StartRecovery(root.string());
        Check(Read(previous) == interrupted, "startup recovers the complete checkpoint and preserves it across relaunch");
    }
    SessionLog current;
    current.StartRecovery(root.string());
    Check(Read(previous) == interrupted, "a second crash during startup preserves the last useful checkpoint");
    const auto active = Read(recovery);
    Check(active.find("kind=save") == std::string::npos, "new session starts fresh");

    constexpr std::string_view boot = "boot: carreira e esta\xc3\xa7\xc3\xa3o\n";
    for (const char byte : boot) current.Append(&byte, 1);
    current.Note(SessionLog::Event::RuntimeError, 2, 1, "first error");
    const std::string bulk(256 * 1024, 'x');
    constexpr std::string_view last = "\nrecent text\n";
    for (int repeat = 0; repeat < 16; ++repeat) {
        current.Append(bulk.data(), bulk.size());
        current.Append(last.data(), last.size());
        current.Note(SessionLog::Event::LotReady, 69);
    }
    current.Note(SessionLog::Event::RuntimeError, 3, 0, std::string(159, 'a') + "\xc3\xa7 tail");
    Check(Read(recovery) == active && !fs::exists(report), "normal capture must not create or update files");
    std::string error;
    Check(!current.Export((root / "missing" / "opendollhouse-session.log").string(), &error),
          "export into a missing directory fails");
    Check(Read(recovery) == active && Read(previous) == interrupted, "failed export preserves recovery markers");
    Check(current.Export(report.string(), &error, [](FILE* file) noexcept { return std::fputs("extra diagnostic section\n", file) >= 0; }),
          "export must succeed in a writable cache");
    const auto text = Read(report);
    Check(!fs::exists(recovery) && Read(previous) == interrupted,
          "normal exit removes only the current recovery record");
    Check(text.find(boot) != std::string::npos && text.find(last) != std::string::npos, "keeps the beginning and tail");
    Check(text.find("gap before recent text") != std::string::npos, "identifies the missing interval");
    Check(text.find("kind=runtime-error sample=first count=2 seq=1 house=2 detail=1 message_truncated=0 first error") != std::string::npos,
          "first error survives wrap");
    Check(text.find("kind=runtime-error sample=latest count=2 seq=18 house=3 detail=0 message_truncated=1 " +
            std::string(159, 'a') + "\n") != std::string::npos, "latest error keeps valid UTF-8 at the boundary");
    Check(text.find("kind=lot-ready sample=latest count=16") != std::string::npos, "preserves the milestone count");
    Check(text.size() < 66 * 1024U && text.find("extra diagnostic section") != std::string::npos,
          "bounded report with separate extra section");
    std::ofstream(recovery, std::ios::binary) << active; // interrupted after publishing the completed report
    SessionLog afterExport;
    afterExport.StartRecovery(root.string());
    Check(Read(previous) == interrupted, "recovery from an already exported session is ignored on relaunch");
    fs::remove_all(root);
    std::cout << "Portable session log contract passed, collector=" << sizeof(SessionLog) << " bytes\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
