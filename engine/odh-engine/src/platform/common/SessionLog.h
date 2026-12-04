/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <string_view>
#include "files/SafeFile.h"

namespace odh::console {

// Text stays in RAM. The first and latest typed milestones survive text wrap.
class SessionLog {
public:
    enum class Event { LotRequested, LotReady, LotFailed, Save, SaveFailed, RuntimeError, Count };
    using ExtraReport = bool (*)(FILE*) noexcept;
    enum class CheckpointStage { Startup, BeforeLoad, PlayerSave };

    void Append(const char* bytes, size_t count) noexcept {
        if (Locked.test_and_set(std::memory_order_acquire)) {
            Skipped.fetch_add(count, std::memory_order_relaxed);
            return;
        }
        if (!Frozen && count) {
            const size_t head = std::min(count, Beginning.size() - BeginningUsed);
            std::memcpy(Beginning.data() + BeginningUsed, bytes, head);
            BeginningUsed += head;
            if (count > Tail.size()) {
                Overwritten += count - Tail.size();
                bytes += count - Tail.size();
                count = Tail.size();
            }
            const size_t first = std::min(count, Tail.size() - Next);
            std::memcpy(Tail.data() + Next, bytes, first);
            std::memcpy(Tail.data(), bytes + first, count - first);
            Overwritten += Used + count - std::min(Tail.size(), Used + count);
            Used = std::min(Tail.size(), Used + count);
            Next = (Next + count) % Tail.size();
        }
        Locked.clear(std::memory_order_release);
    }

    void Note(Event event, int house = -1, unsigned detail = 0, std::string_view message = {}) noexcept {
        if (Locked.test_and_set(std::memory_order_acquire)) {
            SkippedEvents.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (!Frozen) {
            auto& pair = Events[static_cast<size_t>(event)];
            auto& record = pair.Latest;
            record.Order = ++EventSequence;
            record.House = house;
            record.Detail = detail;
            record.Length = std::min(message.size(), record.Text.size());
            // A truncation boundary can fall inside a UTF-8 character.
            if (record.Length < message.size()) {
                while (record.Length && (static_cast<unsigned char>(message[record.Length]) & 0xc0) == 0x80)
                    --record.Length;
            }
            record.Truncated = record.Length < message.size();
            if (record.Length) std::memcpy(record.Text.data(), message.data(), record.Length);
            if (pair.Count++ == 0) pair.First = record;
        }
        Locked.clear(std::memory_order_release);
    }

    // Before starting resource readers and audio. Keep the last interrupted
    // session across relaunch, independently of the last completed TXT.
    void StartRecovery(const std::string& directory) noexcept try {
        Started = std::time(nullptr);
        StartupTick = static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count());
        const std::string active = directory + "/opendollhouse-recovery.txt";
        const std::string previous = directory + "/opendollhouse-previous-recovery.txt";
        const auto interrupted = ReadCheckpoint(active);
        if (!interrupted.empty() && !AlreadyExported(directory + "/opendollhouse-session.log", interrupted)) {
            const auto prior = ReadCheckpoint(previous);
            // Repeated crashes at startup must not displace the last report
            // that reached a lot or a player save.
            const auto hasEvents = [](const std::string& report) {
                return report.find("\n[session-event] ") != std::string::npos;
            };
            const auto& keep = !hasEvents(interrupted) && hasEvents(prior) ? prior : interrupted;
            // Publish the copy before replacing the active report. If either
            // write fails there is still a validated copy of the old session.
            if (!FSO::Files::SafeFile::Write(previous, keep.data(), keep.size())) return;
        }
        RecoveryPath = active;
        Checkpoint(CheckpointStage::Startup);
    } catch (...) {
        // The game can still start when the cache cannot be written.
    }

    bool NeedsFirstLoadCheckpoint() const noexcept { return !FirstLoadCheckpoint && !RecoveryPath.empty(); }

    void CheckpointFirstLoad() noexcept {
        if (FirstLoadCheckpoint) return;
        FirstLoadCheckpoint = true;
        Checkpoint(CheckpointStage::BeforeLoad);
    }

    // Call only before resource loading or after a player save, without streaming audio.
    // Copy the milestones under the lock and release it before storage I/O.
    void Checkpoint(CheckpointStage stage) noexcept {
        if (RecoveryPath.empty() || Locked.test_and_set(std::memory_order_acquire)) return;
        if (Frozen) {
            Locked.clear(std::memory_order_release);
            return;
        }
        const auto snapshot = Events;
        Locked.clear(std::memory_order_release);
        try {
            std::string error;
            FILE* file = FSO::Files::SafeFile::BeginWrite(RecoveryPath, &error);
            if (!file) return;
            const char* stages[] = {"startup", "before-load", "player-save"};
            const bool ok = std::fprintf(file, "[session-log] status=incomplete started_unix=%lld startup_tick=%llu "
                "checkpoint_unix=%lld checkpoint=%s\n", static_cast<long long>(Started), StartupTick,
                static_cast<long long>(std::time(nullptr)), stages[static_cast<size_t>(stage)]) > 0 &&
                WriteEvents(file, snapshot) && std::fputs(CheckpointEnd.data(), file) >= 0;
            FSO::Files::SafeFile::EndWrite(RecoveryPath, file, &error, ok);
        } catch (...) {
            // Recovery is optional to gameplay, even on allocation or storage failure.
        }
    }

    // Call after the application and every game I/O producer have stopped.
    bool Export(const std::string& path, std::string* error, ExtraReport extra = nullptr) noexcept try {
        while (Locked.test_and_set(std::memory_order_acquire)) {}
        Frozen = true;
        Locked.clear(std::memory_order_release);
        FILE* file = FSO::Files::SafeFile::BeginWrite(path, error);
        if (!file) return false;
        const size_t begin = (Next + Tail.size() - Used) % Tail.size();
        const size_t first = std::min(Used, Tail.size() - begin);
        const size_t heading = static_cast<size_t>(std::min<unsigned long long>(BeginningUsed, Overwritten));
        const size_t contended = Skipped.load(std::memory_order_relaxed);
        const auto dropped = Overwritten - heading + contended;
        bool ok = std::fprintf(file, "[session-log] deferred=1 retained_bytes=%lu discarded_bytes=%llu "
            "schema=2 status=exported started_unix=%lld startup_tick=%llu head_bytes=%lu contended_bytes=%lu contended_events=%lu\n",
            static_cast<unsigned long>(heading + Used), dropped, static_cast<long long>(Started), StartupTick,
            static_cast<unsigned long>(heading), static_cast<unsigned long>(contended),
            static_cast<unsigned long>(SkippedEvents.load(std::memory_order_relaxed))) > 0;
        if (ok) ok = WriteEvents(file, Events) && std::fputs("[session-log] text begin\n", file) >= 0;
        if (ok && heading) ok = std::fwrite(Beginning.data(), 1, heading, file) == heading;
        if (ok && Overwritten > heading) ok = std::fputs("\n[session-log] gap before recent text\n", file) >= 0;
        if (ok) ok = std::fwrite(Tail.data() + begin, 1, first, file) == first &&
            std::fwrite(Tail.data(), 1, Used - first, file) == Used - first;
        if (ok && extra) ok = std::fputc('\n', file) != EOF && extra(file);
        if (!FSO::Files::SafeFile::EndWrite(path, file, error, ok)) return false;
        if (!RecoveryPath.empty()) std::remove(RecoveryPath.c_str());
        return true;
    } catch (...) {
        return false;
    }

private:
    static constexpr std::string_view CheckpointEnd = "[session-log] checkpoint end\n";

    static bool AlreadyExported(const std::string& path, const std::string& recovery) {
        long long started = 0;
        unsigned long long tick = 0;
        if (std::sscanf(recovery.c_str(), "[session-log] status=incomplete started_unix=%lld startup_tick=%llu",
                        &started, &tick) != 2) return false;
        FILE* file = std::fopen(path.c_str(), "rb");
        if (!file) return false;
        char line[512];
        const bool read = std::fgets(line, sizeof(line), file) != nullptr;
        std::fclose(file);
        const std::string_view heading = read ? std::string_view(line) : std::string_view{};
        constexpr std::string_view key = " schema=2 status=exported started_unix=";
        const size_t position = heading.find(key);
        long long exportedStarted = 0;
        unsigned long long exportedTick = 0;
        return position != std::string_view::npos &&
            std::sscanf(line + position + key.size(), "%lld startup_tick=%llu", &exportedStarted, &exportedTick) == 2 &&
            started == exportedStarted && tick == exportedTick;
    }

    static std::string ReadCheckpoint(const std::string& path) {
        constexpr size_t Limit = 4096;
        constexpr std::string_view heading = "[session-log] status=incomplete ";
        std::string text(Limit + 1, '\0');
        for (const char* suffix : {"", ".new", ".bak"}) {
            FILE* file = std::fopen((path + suffix).c_str(), "rb");
            if (!file) continue;
            const auto size = std::fread(text.data(), 1, text.size(), file);
            const bool ok = !std::ferror(file);
            std::fclose(file);
            const std::string_view report(text.data(), size);
            if (ok && size >= heading.size() + CheckpointEnd.size() && size <= Limit &&
                report.substr(0, heading.size()) == heading &&
                report.substr(size - CheckpointEnd.size()) == CheckpointEnd) {
                text.resize(size);
                return text;
            }
        }
        return {};
    }

    struct Record {
        unsigned long long Order = 0;
        int House = -1;
        unsigned Detail = 0;
        size_t Length = 0;
        bool Truncated = false;
        std::array<char, 160> Text{};
    };
    struct History {
        unsigned long long Count = 0;
        Record First, Latest;
    };
    using Milestones = std::array<History, static_cast<size_t>(Event::Count)>;

    static bool WriteEvents(FILE* file, const Milestones& events) {
        constexpr std::array<const char*, static_cast<size_t>(Event::Count)> names = {
            "lot-requested", "lot-ready", "lot-failed", "save", "save-failed", "runtime-error"
        };
        for (size_t i = 0; i < events.size(); ++i) {
            const auto& event = events[i];
            if (!event.Count) continue;
            const auto write = [&](const Record& record, const char* sample) {
                return std::fprintf(file, "[session-event] kind=%s sample=%s count=%llu seq=%llu house=%d detail=%u message_truncated=%d ",
                        names[i], sample, event.Count, record.Order, record.House, record.Detail, int(record.Truncated)) > 0 &&
                    std::fwrite(record.Text.data(), 1, record.Length, file) == record.Length && std::fputc('\n', file) != EOF;
            };
            if (!write(event.First, "first") || (event.Count > 1 && !write(event.Latest, "latest"))) return false;
        }
        return true;
    }

#ifdef __3DS__
    static constexpr size_t Budget = 32 * 1024, BeginningCapacity = 2 * 1024;
#else
    static constexpr size_t Budget = 64 * 1024, BeginningCapacity = 4 * 1024;
#endif
    std::array<char, BeginningCapacity> Beginning{};
    std::array<char, Budget - BeginningCapacity - sizeof(Milestones)> Tail{};
    Milestones Events{};
    std::atomic_flag Locked = ATOMIC_FLAG_INIT;
    std::atomic<size_t> Skipped{0}, SkippedEvents{0};
    unsigned long long Overwritten = 0, EventSequence = 0;
    size_t BeginningUsed = 0, Next = 0, Used = 0;
    bool Frozen = false, FirstLoadCheckpoint = false;
    std::time_t Started = 0;
    unsigned long long StartupTick = 0;
    std::string RecoveryPath;
};

}
