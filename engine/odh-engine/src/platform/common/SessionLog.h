/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include "files/SafeFile.h"

namespace odh::console {

// Text stays in RAM. The first and latest typed milestones survive text wrap.
class SessionLog {
public:
    enum class Event { LotRequested, LotReady, LotFailed, Save, SaveFailed, RuntimeError, Count };
    using ExtraReport = bool (*)(FILE*) noexcept;
    enum class CheckpointStage { Startup, BeforeLoad, PlayerSave, CompletedFrame };
    static constexpr uint64_t PeriodicCheckpointMs = 30000;
    static constexpr uint64_t CheckpointRetryMs = 2000;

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
    bool StartRecovery(const std::string& directory) noexcept try {
        // At startup a second attempt may choose a fallback directory.
        RecoveryPath.clear();
        ArchiveDirectory.clear();
        Started = std::time(nullptr);
        StartupTick = static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count());
        const std::string completed = directory + "/opendollhouse-session.log";
        FinishCompletedRotation(completed, nullptr);
        StartArchive(directory, completed);
        const std::string active = directory + "/opendollhouse-recovery.txt";
        const std::string previous = directory + "/opendollhouse-previous-recovery.txt";
        const auto interrupted = ReadCheckpoint(active);
        if (!interrupted.empty() && !AlreadyExported(completed, interrupted)) {
            // Repeated crashes at startup must not displace the last report
            // that reached a lot or a player save.
            // Publish the copy before replacing the active report. If either
            // write fails there is still a validated copy of the old session.
            if ((HasSessionEvidence(interrupted) || !HasSessionEvidence(ReadCheckpoint(previous))) &&
                !FSO::Files::SafeFile::Write(previous, interrupted.data(), interrupted.size())) return false;
        }
        RecoveryPath = active;
        if (!WriteCheckpoint(CheckpointStage::Startup)) {
            ++CheckpointFailures;
            return false;
        }
        ++CheckpointPublications;
        return true;
    } catch (...) {
        // The game can still start when the cache cannot be written.
        return false;
    }

    void RequestFirstLoadCheckpoint() noexcept {
        if (FirstLoadRequested) return;
        FirstLoadRequested = true;
        RequestCheckpoint(CheckpointStage::BeforeLoad);
    }

    // Only the game thread requests or publishes checkpoints. A save or lot
    // callback can request one without writing anything during that callback.
    void RequestCheckpoint(CheckpointStage stage) noexcept {
        PendingStage = stage;
        PendingCheckpoint = true;
    }

    // The host calls this between completed frames with its audio storage gate.
    // A true result denotes a new rolling checkpoint. Incremental history
    // also uses this exclusive window and has its own sequence and counters.
    template <class WithExclusiveStorage>
    bool ServiceRecovery(uint64_t monotonicMs, WithExclusiveStorage&& withExclusiveStorage) noexcept {
        if (RecoveryPath.empty() || Frozen) return false;
        if (!RecoveryScheduled) {
            RecoveryScheduled = true;
            NextPeriodicCheckpoint = monotonicMs + PeriodicCheckpointMs;
        }
        if (monotonicMs < NextCheckpointAttempt) return false;
        const bool checkpointDue = PendingCheckpoint || monotonicMs >= NextPeriodicCheckpoint;
        const bool archiveDue = ArchiveDue();
        if (!checkpointDue && !archiveDue) return false;
        NextCheckpointAttempt = monotonicMs + CheckpointRetryMs;
        if (checkpointDue) ++CheckpointAttempts;
        bool admitted = false;
        const bool published = withExclusiveStorage([&]() noexcept {
            admitted = true;
            const bool checkpoint = checkpointDue &&
                WriteCheckpoint(PendingCheckpoint ? PendingStage : CheckpointStage::CompletedFrame);
            if (archiveDue && !WriteArchiveSegment(false)) ++ArchiveFailures;
            return checkpoint;
        });
        if (archiveDue && !admitted) ++ArchiveDeferrals;
        if (!checkpointDue) return false;
        if (!admitted) ++CheckpointDeferrals;
        else if (!published) ++CheckpointFailures;
        else {
            ++CheckpointPublications;
            PendingCheckpoint = false;
            NextPeriodicCheckpoint = monotonicMs + PeriodicCheckpointMs;
        }
        return published;
    }

    // Call after the application and every game I/O producer have stopped.
    bool Export(const std::string& path, std::string* error, ExtraReport extra = nullptr) noexcept try {
        while (Locked.test_and_set(std::memory_order_acquire)) {}
        Frozen = true;
        Locked.clear(std::memory_order_release);
        if (!FinishCompletedRotation(path, error)) return false;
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
        if (ok) ok = std::fprintf(file, "[session-log] checkpoints_published=%llu frame_attempts=%llu "
            "deferred=%llu publication_failures=%llu\n",
            CheckpointPublications, CheckpointAttempts, CheckpointDeferrals, CheckpointFailures) > 0;
        if (ok) ok = std::fprintf(file, "[session-log] archive_available=%d archive_segments_before_exit=%llu "
            "archive_bytes_through_before_exit=%llu archive_deferrals=%llu archive_failures=%llu\n",
            int(!ArchiveDirectory.empty()), ArchiveSequence, ArchiveThrough, ArchiveDeferrals, ArchiveFailures) > 0;
        if (ok) ok = WriteEvents(file, Events) && std::fputs("[session-log] text begin\n", file) >= 0;
        if (ok && heading) ok = std::fwrite(Beginning.data(), 1, heading, file) == heading;
        if (ok && Overwritten > heading) ok = std::fputs("\n[session-log] gap before recent text\n", file) >= 0;
        if (ok) ok = std::fwrite(Tail.data() + begin, 1, first, file) == first &&
            std::fwrite(Tail.data(), 1, Used - first, file) == Used - first;
        if (ok && extra) ok = std::fputc('\n', file) != EOF && extra(file);
        if (!FSO::Files::SafeFile::EndWrite(path, file, error, ok,
                FSO::Files::SafeFile::BackupPolicy::KeepAfterPublish)) return false;
        if (!RecoveryPath.empty()) std::remove(RecoveryPath.c_str());
        const bool archived = ArchiveDirectory.empty() || WriteArchiveSegment(true);
        const bool rotated = FinishCompletedRotation(path, error);
        if (!archived && rotated && error) *error = "Session report exported, but the final log archive segment could not be published";
        return archived && rotated;
    } catch (...) {
        return false;
    }

private:
    static constexpr std::string_view CheckpointEnd = "[session-log] checkpoint end\n";
    static constexpr std::string_view CheckpointText = "[session-log] checkpoint tail begin\n";

    static std::string PreviousCompleted(const std::string& path) {
        const auto slash = path.find_last_of("/\\");
        return (slash == std::string::npos ? std::string{} : path.substr(0, slash + 1)) +
            "opendollhouse-previous-session.log";
    }

    static bool CopyReport(const std::string& sourcePath, const std::string& target, std::string* error) {
        using FSO::Files::SafeFile;
        const auto close = [](FILE* file) { std::fclose(file); };
        std::unique_ptr<FILE, decltype(close)> source(std::fopen(sourcePath.c_str(), "rb"), close);
        if (!source) {
            if (error) *error = "Read completed session log: " + std::string(std::strerror(errno));
            return false;
        }
        const int64_t expected = SafeFile::Size(sourcePath);
        if (expected < 0) {
            if (error) *error = "Cannot measure completed session log";
            return false;
        }
        FILE* destination = SafeFile::BeginWrite(target, error);
        if (!destination) return false;
        std::array<char, 2048> chunk;
        uint64_t copied = 0;
        bool ok = true;
        while (const size_t size = std::fread(chunk.data(), 1, chunk.size(), source.get())) {
            if (size > uint64_t(expected) - copied || std::fwrite(chunk.data(), 1, size, destination) != size) {
                ok = false;
                break;
            }
            copied += size;
        }
        const bool read = !std::ferror(source.get()) && copied == uint64_t(expected);
        const bool closed = std::fclose(source.release()) == 0;
        return SafeFile::EndWrite(target, destination, error, ok && read && closed,
            SafeFile::BackupPolicy::RemoveAfterPublish, static_cast<int64_t>(copied));
    }

    void StartArchive(const std::string& directory, const std::string& completed) noexcept try {
        namespace fs = std::filesystem;
        using FSO::Files::SafeFile;
        const std::string history = directory + "/opendollhouse-log-history";
        std::error_code error;
        fs::create_directory(history, error);
        if (error) return;
        const auto marker = history + "/.legacy-imported";
        if (!SafeFile::Exists(marker)) {
            const auto retain = [&](const std::string& source, const char* name) {
                const auto target = history + '/' + name;
                return SafeFile::Exists(target) || !SafeFile::Exists(source) || CopyReport(source, target, nullptr);
            };
            if (retain(completed, "legacy-latest.txt") &&
                retain(PreviousCompleted(completed), "legacy-previous.txt"))
                SafeFile::WriteText(marker, "legacy session reports checked\n");
        }
        char session[80];
        std::snprintf(session, sizeof session, "/session-%020lld-%020llu",
            static_cast<long long>(Started), StartupTick);
        ArchiveDirectory = history + session;
    } catch (...) {
        // History is optional when the cache cannot be written. Recovery and
        // the final TXT keep their original output paths.
    }

    bool ArchiveDue() noexcept {
        if (ArchiveDirectory.empty() || Locked.test_and_set(std::memory_order_acquire)) return false;
        const bool due = Overwritten + Used - ArchiveThrough >= Tail.size() / 2;
        Locked.clear(std::memory_order_release);
        return due;
    }

    bool WriteArchiveSegment(bool final) noexcept try {
        using FSO::Files::SafeFile;
        if (Locked.test_and_set(std::memory_order_acquire)) return false;
        const auto through = Overwritten + Used;
        Locked.clear(std::memory_order_release);
        if (!final && through == ArchiveThrough) return true;
        if (!ArchiveSequence) {
            std::error_code error;
            std::filesystem::create_directory(ArchiveDirectory, error);
            if (error) return false;
        }
        auto cursor = ArchiveThrough;
        char index[32];
        std::snprintf(index, sizeof index, "/%020llu.txt", ArchiveSequence + 1);
        const auto path = ArchiveDirectory + index;
        FILE* file = SafeFile::BeginWrite(path);
        if (!file) return false;
        bool ok = std::fprintf(file, "[session-history] schema=1 from=%llu through=%llu final=%d\n",
            ArchiveThrough, through, int(final)) > 0;
        uint32_t hash = 2166136261u;
        unsigned long long gaps = 0;
        while (ok && cursor < through) {
            if (Locked.test_and_set(std::memory_order_acquire)) { ok = false; break; }
            const auto earliest = Overwritten;
            if (cursor < earliest && cursor >= BeginningUsed) {
                Locked.clear(std::memory_order_release);
                const auto end = std::min(earliest, through);
                ok = std::fprintf(file, "gap %llu %llu\n", cursor, end) > 0;
                gaps += end - cursor;
                cursor = end;
                continue;
            }
            size_t count = static_cast<size_t>(std::min<unsigned long long>(through - cursor, CheckpointTail.size()));
            if (cursor < earliest) {
                // The fixed beginning can still supply the oldest bytes after
                // the rolling ring wraps before its first write window.
                const auto headEnd = std::min<unsigned long long>(earliest, BeginningUsed);
                count = static_cast<size_t>(std::min<unsigned long long>(count, headEnd - cursor));
                std::memcpy(CheckpointTail.data(), Beginning.data() + static_cast<size_t>(cursor), count);
            } else {
                const auto begin = (Next + Tail.size() - Used + static_cast<size_t>(cursor - earliest)) % Tail.size();
                const auto first = std::min(count, Tail.size() - begin);
                std::memcpy(CheckpointTail.data(), Tail.data() + begin, first);
                std::memcpy(CheckpointTail.data() + first, Tail.data(), count - first);
            }
            Locked.clear(std::memory_order_release);
            for (size_t i = 0; i < count; ++i) hash = (hash ^ static_cast<unsigned char>(CheckpointTail[i])) * 16777619u;
            ok = std::fprintf(file, "data %lu\n", static_cast<unsigned long>(count)) > 0 &&
                std::fwrite(CheckpointTail.data(), 1, count, file) == count && std::fputc('\n', file) != EOF;
            cursor += count;
        }
        if (ok) ok = std::fprintf(file, "[session-history] end gap_bytes=%llu contended_bytes=%lu hash=%08x\n",
            gaps, static_cast<unsigned long>(Skipped.load(std::memory_order_relaxed)), unsigned(hash)) > 0;
        if (!SafeFile::EndWrite(path, file, nullptr, ok)) return false;
        ++ArchiveSequence;
        ArchiveThrough = through;
        return true;
    } catch (...) {
        return false;
    }

    // A backup with no current report means the old report was moved out of
    // the way but the new session did not commit. With a current report, the
    // backup is the previous completed session. Keep it until the separate
    // history rename has committed, so a failed export cannot erase either TXT.
    static bool FinishCompletedRotation(const std::string& path, std::string* error) {
        using FSO::Files::SafeFile;
        const auto fail = [&](const std::string& operation) {
            if (error) *error = operation + ": " + std::strerror(errno);
            return false;
        };
        const std::string backup = path + ".bak";
        const std::string previous = PreviousCompleted(path);
        const std::string priorBackup = previous + ".bak";
        if (!SafeFile::Exists(backup)) {
            if (!SafeFile::Exists(priorBackup)) return true;
            if (!SafeFile::Exists(previous)) {
                if (std::rename(priorBackup.c_str(), previous.c_str()) != 0) return fail("Restore previous session log");
            } else if (std::remove(priorBackup.c_str()) != 0) return fail("Remove old previous session log backup");
            return true;
        }
        if (!SafeFile::Exists(path)) {
            if (std::rename(backup.c_str(), path.c_str()) != 0) return fail("Restore completed session log");
            return true;
        }

        if (SafeFile::Exists(previous)) {
            if (SafeFile::Exists(priorBackup) && std::remove(priorBackup.c_str()) != 0)
                return fail("Remove old previous session log backup");
            if (std::rename(previous.c_str(), priorBackup.c_str()) != 0) return fail("Back up previous session log");
        }
        if (std::rename(backup.c_str(), previous.c_str()) != 0) {
            const int saved = errno;
            if (SafeFile::Exists(priorBackup)) std::rename(priorBackup.c_str(), previous.c_str());
            errno = saved;
            return fail("Publish previous session log");
        }
        if (SafeFile::Exists(priorBackup) && std::remove(priorBackup.c_str()) != 0)
            return fail("Remove old previous session log backup");
        return true;
    }

    static unsigned TailHash(std::string_view text) noexcept {
        // Detect incomplete or damaged tails at recovery. This is not an
        // authentication mechanism.
        uint32_t hash = 2166136261u;
        for (unsigned char byte : text) hash = (hash ^ byte) * 16777619u;
        return hash;
    }

    static bool HasSessionEvidence(std::string_view report) {
        if (report.empty()) return false;
        const auto headerEnd = report.find('\n');
        return report.find("\n[session-event] ") != std::string_view::npos ||
            (report.substr(0, headerEnd).find("checkpoint=completed-frame ") != std::string_view::npos &&
             report.substr(0, headerEnd).find(" recent_bytes=0 ") == std::string_view::npos);
    }

    bool WriteCheckpoint(CheckpointStage stage) noexcept {
        if (RecoveryPath.empty() || Locked.test_and_set(std::memory_order_acquire)) return false;
        const auto snapshot = Events;
        const auto contended = Skipped.load(std::memory_order_relaxed);
        const auto contendedEvents = SkippedEvents.load(std::memory_order_relaxed);
        const auto captured = Overwritten + Used;
        size_t count = std::min(Used, CheckpointTail.size());
        const auto begin = (Next + Tail.size() - count) % Tail.size();
        const auto first = std::min(count, Tail.size() - begin);
        std::memcpy(CheckpointTail.data(), Tail.data() + begin, first);
        std::memcpy(CheckpointTail.data() + first, Tail.data(), count - first);
        Locked.clear(std::memory_order_release);
        // A byte cap can cut through the beginning of a UTF-8 character.
        size_t trim = 0;
        while (trim < count && (static_cast<unsigned char>(CheckpointTail[trim]) & 0xc0) == 0x80) ++trim;
        const std::string_view recent(CheckpointTail.data() + trim, count - trim);
        try {
            ++CheckpointSequence;
            FILE* file = FSO::Files::SafeFile::BeginWrite(RecoveryPath);
            if (!file) return false;
            const char* stages[] = {"startup", "before-load", "player-save", "completed-frame"};
            const bool ok = std::fprintf(file, "[session-log] status=incomplete started_unix=%lld startup_tick=%llu "
                "checkpoint_unix=%lld checkpoint=%s schema=3 sequence=%llu attempts=%llu "
                "deferred=%llu publication_failures=%llu captured_bytes=%llu recent_bytes=%lu "
                "lost_before_tail_bytes=%llu contended_bytes=%lu contended_events=%lu tail_hash=%08x "
                "coverage=through-checkpoint after_checkpoint=not-persisted\n",
                static_cast<long long>(Started), StartupTick, static_cast<long long>(std::time(nullptr)),
                stages[static_cast<size_t>(stage)], CheckpointSequence, CheckpointAttempts,
                CheckpointDeferrals, CheckpointFailures, captured, static_cast<unsigned long>(recent.size()),
                captured - recent.size(), static_cast<unsigned long>(contended),
                static_cast<unsigned long>(contendedEvents), TailHash(recent)) > 0 &&
                WriteEvents(file, snapshot) && std::fputs(CheckpointText.data(), file) >= 0 &&
                std::fwrite(recent.data(), 1, recent.size(), file) == recent.size() &&
                std::fputc('\n', file) != EOF && std::fputs(CheckpointEnd.data(), file) >= 0;
            return FSO::Files::SafeFile::EndWrite(RecoveryPath, file, nullptr, ok);
        } catch (...) {
            return false;
        }
    }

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

    static bool CompleteCheckpoint(std::string_view report, size_t limit) {
        constexpr std::string_view heading = "[session-log] status=incomplete ";
        if (report.size() < heading.size() + CheckpointEnd.size() || report.size() > limit ||
            report.substr(0, heading.size()) != heading ||
            report.substr(report.size() - CheckpointEnd.size()) != CheckpointEnd) return false;
        const auto header = report.substr(0, report.find('\n'));
        if (header.find(" schema=3 ") == std::string_view::npos) return report.size() <= 4096;
        const auto sizeAt = header.find(" recent_bytes=");
        const auto hashAt = header.find(" tail_hash=");
        if (sizeAt == std::string_view::npos || hashAt == std::string_view::npos) return false;
        unsigned long count = 0;
        unsigned hash = 0;
        if (std::sscanf(header.data() + sizeAt, " recent_bytes=%lu", &count) != 1 || count > CheckpointTailCapacity ||
            std::sscanf(header.data() + hashAt, " tail_hash=%x", &hash) != 1) return false;
        const auto tailSize = count + 1 + CheckpointEnd.size();
        if (report.size() < header.size() + CheckpointText.size() + tailSize) return false;
        const auto begin = report.size() - tailSize;
        if (report.substr(begin - CheckpointText.size(), CheckpointText.size()) != CheckpointText ||
            report[begin + count] != '\n') return false;
        return TailHash(report.substr(begin, count)) == hash;
    }

    static std::string ReadCheckpoint(const std::string& path) {
        constexpr size_t Limit = 5120 + CheckpointTailCapacity;
        std::string text(Limit + 1, '\0');
        for (const char* suffix : {"", ".new", ".bak"}) {
            FILE* file = std::fopen((path + suffix).c_str(), "rb");
            if (!file) continue;
            const auto size = std::fread(text.data(), 1, text.size(), file);
            const bool ok = !std::ferror(file);
            std::fclose(file);
            if (ok && CompleteCheckpoint(std::string_view(text.data(), size), Limit)) {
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
    static constexpr size_t Budget = 32 * 1024, BeginningCapacity = 2 * 1024, CheckpointTailCapacity = 4 * 1024;
#else
    static constexpr size_t Budget = 64 * 1024, BeginningCapacity = 4 * 1024, CheckpointTailCapacity = 8 * 1024;
#endif
    std::array<char, BeginningCapacity> Beginning{};
    std::array<char, Budget - BeginningCapacity - sizeof(Milestones) - CheckpointTailCapacity> Tail{};
    std::array<char, CheckpointTailCapacity> CheckpointTail{};
    Milestones Events{};
    std::atomic_flag Locked = ATOMIC_FLAG_INIT;
    std::atomic<size_t> Skipped{0}, SkippedEvents{0};
    unsigned long long Overwritten = 0, EventSequence = 0;
    size_t BeginningUsed = 0, Next = 0, Used = 0;
    bool Frozen = false, FirstLoadRequested = false;
    bool RecoveryScheduled = false, PendingCheckpoint = false;
    CheckpointStage PendingStage = CheckpointStage::CompletedFrame;
    uint64_t NextPeriodicCheckpoint = 0, NextCheckpointAttempt = 0;
    unsigned long long CheckpointSequence = 0, CheckpointAttempts = 0;
    unsigned long long CheckpointDeferrals = 0, CheckpointFailures = 0, CheckpointPublications = 0;
    std::time_t Started = 0;
    unsigned long long StartupTick = 0;
    std::string RecoveryPath;
    std::string ArchiveDirectory;
    unsigned long long ArchiveSequence = 0, ArchiveThrough = 0, ArchiveDeferrals = 0, ArchiveFailures = 0;
};

}
