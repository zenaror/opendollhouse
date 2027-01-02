// SPDX-License-Identifier: MPL-2.0
#include "files/VitaStageBuffer.h"
#include "platform/common/SessionLog.h"
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <thread>
#include <unistd.h>

namespace fs = std::filesystem;
using FSO::Files::VitaStageBuffer;
static std::atomic<int> requests{}, syncs{};
static bool refuse, failSync;
static void check(bool ok) {
    if (!ok) throw std::runtime_error("Vita staged recovery contract failed");
}

extern "C" int __real_setvbuf(FILE*, char*, int, size_t);
extern "C" int __wrap_setvbuf(FILE* f, char* buf, int mode, size_t bytes) {
    if (!buf && mode == _IOFBF && bytes == 65536) {
        ++requests;
        if (refuse) { errno = ENOMEM; return -1; }
    }
    return __real_setvbuf(f, buf, mode, bytes);
}

extern "C" int __real_fsync(int);
extern "C" int __wrap_fsync(int fd) {
    ++syncs;
    if (failSync) { errno = EIO; return -1; }
    return __real_fsync(fd);
}

static std::string readFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    check(in.good());
    return {std::istreambuf_iterator<char>(in), {}};
}

static std::string run(const fs::path& dir, bool buffered) {
    check(fs::create_directory(dir));
    odh::console::SessionLog log;
    requests = syncs = 0;
    check(log.StartRecovery(dir.string()));
    auto grant = [](auto publish) { return publish(); };
    check(!log.ServiceRecovery(0, grant));
    const std::string text(32768, 'x');
    log.Append(text.data(), text.size());
    check(!requests);
    syncs = 0;
    auto publish = [&] { check(log.ServiceRecovery(30000, grant)); };
    if (buffered) {
        VitaStageBuffer outer;
        { VitaStageBuffer nested; }
        std::thread other([] {
            auto* file = std::tmpfile();
            check(file != nullptr);
            VitaStageBuffer::Configure(file);
            check(std::fclose(file) == 0);
        });
        other.join();
        publish();
    } else publish();
    check(requests == (buffered ? 2 : 0) && syncs == 2);
    const auto path = dir / "opendollhouse-recovery.txt";
    const auto good = readFile(path);
    check(good.find(text.substr(0, 8192)) != std::string::npos);
    const auto history = dir / "opendollhouse-log-history";
    std::string segment;
    for (const auto& e : fs::recursive_directory_iterator(history))
        if (e.is_regular_file() && e.path().extension() == ".txt") segment = readFile(e.path());
    check(segment.find("from=0 through=32768") != std::string::npos);
    check(segment.find("end gap_bytes=0") != std::string::npos);
    if (buffered) {
        failSync = true;
        { VitaStageBuffer guard; check(!log.ServiceRecovery(60000, grant)); }
        failSync = false;
        check(readFile(path) == good);
        check(log.ServiceRecovery(62000, grant));
        check(requests == 3 && syncs == 4);
    }
    return segment;
}

int main() {
    char tmp[] = "/tmp/odh-recovery-XXXXXX";
    check(mkdtemp(tmp) != nullptr);
    const fs::path root(tmp);
    const auto reference = run(root / "ordinary", false);
    check(run(root / "buffered", true) == reference);
    refuse = true;
    check(run(root / "low-memory", true) == reference);
    fs::remove_all(root);
}
