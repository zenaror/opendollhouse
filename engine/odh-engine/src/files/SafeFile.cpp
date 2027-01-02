/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims — see SafeFile.h. FIX(sims) SAVE: new code.
#if defined(__3DS__) && !defined(_LARGEFILE_SOURCE)
#define _LARGEFILE_SOURCE 1
#endif
#include "files/SafeFile.h"
#if defined(__vita__) || defined(ODH_TEST_VITA_STAGE_BUFFER)
#include "files/VitaStageBuffer.h"
#endif
#include "files/FilePool.h"
#include "files/formats/iff/IffFile.h"
#include "core/io.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <memory>
#include <utility>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace FSO { namespace Files {

uint64_t SafeFile::Writes = 0, SafeFile::Failures = 0, SafeFile::Recovered = 0;
std::function<void(const std::string&)> SafeFile::Log;

static void Say(const std::string& line) {
    if (SafeFile::Log) { SafeFile::Log(line); return; }
    std::printf("[save] %s\n", line.c_str());
    std::fflush(stdout); // On portable hosts this flush only feeds the in-memory log.
}
static std::string Errno(int e) { return std::to_string(e) + " " + (e ? std::strerror(e) : "unknown"); }
static std::string Base(const std::string& path) {
#ifdef _WIN32
    constexpr const char* separators = "/\\";
#else
    constexpr const char* separators = "/";
#endif
    const auto end = path.find_last_not_of(separators);
    if (end == std::string::npos) return {};
    const auto start = path.find_last_of(separators, end);
    const auto first = start == std::string::npos ? 0 : start + 1;
    return path.substr(first, end - first + 1);
}

static std::string LowerAscii(std::string name) {
    for (auto& ch : name) if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
    return name;
}

bool SafeFile::Exists(const std::string& path) {
#if defined(__vita__)
    return Size(path) >= 0;
#else
    struct stat st;
    return ::stat(path.c_str(), &st) == 0 && !(st.st_mode & S_IFDIR);
#endif
}

int64_t SafeFile::Size(const std::string& path) {
#if defined(__vita__)
    SceIoStat info{};
    if (sceIoGetstat(path.c_str(), &info) < 0 || !SCE_S_ISREG(info.st_mode)) return -1;
#else
#ifdef _WIN32
    struct _stat64 info{};
    if (::_stat64(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) return -1;
#else
    struct stat info{};
    if (::stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) return -1;
#endif
#endif
    return info.st_size;
}

void SafeFile::ReleaseHandles(const std::string& path) {
    // deferred chunk readers first (they load what is still on disk, then drop the path), then the pooled handle
    try { FSO::Files::Formats::IFF::IffFile::DetachSource(path); } catch (std::exception& e) { Say("detach " + path + ": " + e.what()); }
    FilePool::Close(path);
}

static bool RemoveIfThere(const std::string& p, std::string* why) {
    if (!SafeFile::Exists(p)) return true;
    errno = 0;
    if (std::remove(p.c_str()) == 0) return true;
    int e = errno;
    FilePool::CloseAll(); // a pooled reader we did not know about: give everything back and retry once
    errno = 0;
    if (std::remove(p.c_str()) == 0) return true;
    if (errno == 0) errno = e;
    if (why) *why = "remove " + Base(p) + ": " + Errno(errno);
    return false;
}

static bool RenameRetry(const std::string& from, const std::string& to, std::string* why) {
    errno = 0;
    if (std::rename(from.c_str(), to.c_str()) == 0) return true;
    int e = errno;
    FilePool::CloseAll();
    errno = 0;
    if (std::rename(from.c_str(), to.c_str()) == 0) return true;
    if (errno == 0) errno = e;
    if (why) *why = "rename " + Base(from) + " -> " + Base(to) + ": " + Errno(errno);
    return false;
}

static int64_t FilePosition(FILE* stream) {
#ifdef _WIN32
    return ::_ftelli64(stream);
#else
    return ::ftello(stream);
#endif
}

static bool Fail(const std::string& path, const std::string& tmp, const std::string& w, bool removeTmp, std::string* error) {
    SafeFile::Failures++;
    if (removeTmp) std::remove(tmp.c_str());
    Say("FAILED writing " + path + ": " + w + (removeTmp ? " (the previous file is kept)" : ""));
    if (error) *error = "Could not write " + path + " (" + w + ")";
    return false;
}

FILE* SafeFile::BeginWrite(const std::string& path, std::string* error) {
    return BeginWriteToStage(path, path + ".new", error);
}

FILE* SafeFile::BeginWriteToStage(const std::string& path, const std::string& tmp, std::string* error) {
    Writes++;
    std::string why;
    ReleaseHandles(tmp);
    if (!RemoveIfThere(tmp, &why)) { Fail(path, tmp, why, false, error); return nullptr; }
    errno = 0;
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) { FilePool::CloseAll(); errno = 0; f = std::fopen(tmp.c_str(), "wb"); }
    if (!f) { Fail(path, tmp, "open " + Base(tmp) + ": " + Errno(errno), false, error); return nullptr; }
#if defined(__vita__) || defined(ODH_TEST_VITA_STAGE_BUFFER)
    VitaStageBuffer::Configure(f);
#endif
    return f;
}

bool SafeFile::EndWrite(const std::string& path, FILE* f, std::string* error, bool writeOk,
                        BackupPolicy backupPolicy) {
    return EndWrite(path, f, error, writeOk, backupPolicy, -1);
}

bool SafeFile::EndWrite(const std::string& path, FILE* f, std::string* error, bool writeOk,
                        BackupPolicy backupPolicy, int64_t expectedBytes) {
    return EndWriteFromStage(path, path + ".new", f, error, writeOk, backupPolicy, expectedBytes);
}

bool SafeFile::EndWriteFromStage(const std::string& path, const std::string& tmp, FILE* f, std::string* error,
                                 bool writeOk, BackupPolicy backupPolicy, int64_t expectedBytes) {
    if (f == nullptr) return false;
    const auto close = [](FILE* file) { std::fclose(file); };
    std::unique_ptr<FILE, decltype(close)> stream(f, close);
    const std::string bak = path + ".bak";
    std::string why;
    // ... complete and flushed to the card before anything else is touched
    bool ok = writeOk && !std::ferror(f);
    int e = ok ? 0 : (errno ? errno : EIO);
    if (ok && std::fflush(f) != 0) { ok = false; e = errno; }
    int64_t size = -1;
    if (ok) {
#if defined(__vita__)
        // The native write moves a 64-bit offset, but newlib exposes only a 32-bit position.
        if (expectedBytes > INT32_MAX) size = expectedBytes;
        else
#endif
            size = FilePosition(f);
        if (size < 0 || (expectedBytes >= 0 && size != expectedBytes)) {
            ok = false;
            e = size < 0 && errno ? errno : EIO;
        }
    }
#if defined(_WIN32)
    // The Windows CRT exposes the durable file flush as _commit, not fsync.
    if (ok && ::_commit(::_fileno(f)) != 0) { ok = false; e = errno; }
#elif !defined(__3DS__)
    if (ok && fsync(fileno(f)) != 0 && errno != EINVAL && errno != ENOSYS) { ok = false; e = errno; } // 3DS: FSFILE_Flush
#endif // 3DS: fclose() below commits the file through the FS service (no fsync link dependency)
    if (std::fclose(stream.release()) != 0 && ok) { ok = false; e = errno; }
    if (!ok) return Fail(path, tmp, "write " + Base(tmp) + ": " + Errno(e) + (e == ENOSPC ? " (SD card full?)" : ""), true, error);
    const int64_t got = Size(tmp);
    if (got < 0 || got != size) return Fail(path, tmp, "size check " + Base(tmp) + ": " + std::to_string(got) + " of " + std::to_string(size) + " bytes", true, error);

    // 2. nothing of ours may hold the file open (the 3DS refuses to delete / rename an open file)
    ReleaseHandles(path);
    ReleaseHandles(bak);

    // 3. the current file becomes the backup (never a rename onto an existing file: FSUSER_RenameFile refuses it)
    bool hadOld = Exists(path);
    if (hadOld) {
        if (!RemoveIfThere(bak, &why)) return Fail(path, tmp, why, true, error);
        if (!RenameRetry(path, bak, &why)) return Fail(path, tmp, why, true, error);
    }
    // 4. the new file takes its place
    if (!RenameRetry(tmp, path, &why)) {
        std::string w2;
        if (hadOld && !RenameRetry(bak, path, &w2)) why += "; restoring the backup failed too (" + w2 + "), the next start restores it";
        return Fail(path, tmp, why, false, error);
    }
    // 5. done: the backup goes (a leftover is harmless: Recover() removes it once <path> validates)
    if (hadOld && backupPolicy == BackupPolicy::RemoveAfterPublish && std::remove(bak.c_str()) != 0)
        Say("note: could not remove " + bak + ": " + Errno(errno));
    return true;
}

bool SafeFile::Write(const std::string& path, const void* data, size_t size, std::string* error) {
    FILE* f = BeginWrite(path, error);
    if (f == nullptr) return false;
    bool ok = size == 0 || std::fwrite(data, 1, size, f) == size;
    return EndWrite(path, f, error, ok, BackupPolicy::RemoveAfterPublish, static_cast<int64_t>(size));
}

bool SafeFile::WriteConfirmedText(const std::string& path, const std::string& text, std::string* error) {
    const auto stage = path + ".pending";
    FILE* f = BeginWriteToStage(path, stage, error);
    if (!f) return false;
    const bool ok = text.empty() || std::fwrite(text.data(), 1, text.size(), f) == text.size();
    return EndWriteFromStage(path, stage, f, error, ok, BackupPolicy::RemoveAfterPublish, static_cast<int64_t>(text.size()));
}

// ------------------------------------------------------------------------------------------------- recovery

static uint32_t BE32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static uint32_t LE32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static bool TypeLike(const uint8_t* p) {
    for (int i = 0; i < 4; i++) if (p[i] < 0x20 || p[i] > 0x7E) return false;
    return true;
}

static bool CheckIff(const std::vector<uint8_t>& d, const char* requiredType, bool house) {
    if (d.size() < 64 + 76 || std::memcmp(d.data(), "IFF FILE 2.", 11) != 0) return false;
    // These headers are required by the lot loader for both classic and native saves.
    static constexpr std::array<std::pair<const char*, uint16_t>,4> houseChunks{{
        {"SIMI", 1}, {"HOUS", 0}, {"ObjM", 1}, {"objt", 0}
    }};
    unsigned found = 0;
    bool foundChunk = false;
    bool hasRequired = requiredType == nullptr;
    size_t off = 64, rsmpAt = 0, rsmpSize = 0;
    while (d.size() - off >= 76) {
        const uint8_t* h = d.data() + off;
        if (!TypeLike(h)) break; // filler after the last chunk
        uint32_t size = BE32(h + 4);
        if (size < 76) break;
        if (size > d.size() - off) return false; // the last chunk is cut: truncated file
        if (requiredType && std::memcmp(h, requiredType, 4) == 0) hasRequired = true;
        if (house) {
            const auto id = uint16_t(h[8] << 8 | h[9]);
            for (size_t i = 0; i < houseChunks.size(); ++i) {
                const auto& [type, requiredId] = houseChunks[i];
                if (id == requiredId && std::memcmp(h, type, 4) == 0) found |= 1u << i;
            }
        }
        if (std::memcmp(h, "rsmp", 4) == 0) { rsmpAt = off; rsmpSize = size; }
        foundChunk = true;
        off += size;
    }
    if (!foundChunk || !hasRequired || (house && found != (1u << houseChunks.size()) - 1)) return false;
    if (d.size() - off >= 8 && TypeLike(d.data() + off) && BE32(d.data() + off + 4) >= 76) return false; // a cut chunk header
    // the resource map lists every chunk: an entry past the end = the file lost its tail at a chunk boundary
    uint32_t mapOff = BE32(d.data() + 60);
    if (mapOff != 0) {
        // (some shipped houses have junk there and no map: House00 / House11 say 960 MB)
        if (mapOff < (64u << 20) && (mapOff > d.size() || d.size() - mapOff < 76)) return false;
        if (rsmpAt == mapOff && rsmpSize >= 76 + 20 && std::memcmp(d.data() + rsmpAt + 76 + 8, "pmsr", 4) == 0) {
            const uint8_t* r = d.data() + rsmpAt + 76;
            size_t n = rsmpSize - 76, p = 20;
            uint32_t version = LE32(r + 4), types = LE32(r + 16);
            for (uint32_t t = 0; t < types && n - p >= 8; t++) {
                uint32_t count = LE32(r + p + 4);
                p += 8;
                for (uint32_t i = 0; i < count; i++) {
                    if (n - p < (version == 0 ? 8u : 10u)) return true; // odd map: the chunk walk decides
                    uint32_t eo = LE32(r + p);
                    if (eo > d.size() || d.size() - eo < 76) return false;
                    p += version == 0 ? 8 : 10;
                    if (version == 0) {
                        size_t z = p;
                        while (z < n && r[z] != 0) ++z;
                        if (z == n) return true; // irregular map: the validated chunk walk decides
                        const size_t advance = (z - p + 2) & ~size_t{1};
                        if (advance > n - p) return true;
                        p += advance;
                    } else if (p < n) {
                        const size_t advance = size_t{1} + r[p];
                        if (advance > n - p) return true;
                        p += advance;
                    }
                }
            }
        }
    }
    return true;
}

bool SafeFile::IffComplete(const std::vector<uint8_t>& data, const char* requiredType) {
    return CheckIff(data, requiredType, false);
}

SafeFile::Validator SafeFile::IffValidator(const char* requiredType) {
    std::string req = requiredType ? requiredType : "";
    return [req](const std::vector<uint8_t>& d) { return IffComplete(d, req.empty() ? nullptr : req.c_str()); };
}

SafeFile::Validator SafeFile::HouseIffValidator() {
    return [](const std::vector<uint8_t>& data) { return CheckIff(data, nullptr, true); };
}

bool SafeFile::HasLeftover(const std::string& path) {
    for (const char* s : { ".new", ".tmp", ".bak" }) if (Exists(path + s)) return true;
    return false;
}

std::string SafeFile::UnusedDamageBackup(const std::string& path) {
    for (int slot = 1; slot <= 100; ++slot) {
        const auto candidate = path + ".damaged" + (slot == 1 ? "" : std::to_string(slot));
        struct stat info;
#if defined(__linux__) || defined(__APPLE__)
        const int result = lstat(candidate.c_str(), &info);
#else
        const int result = stat(candidate.c_str(), &info);
#endif
        if (result == 0) continue;
        if (errno == ENOENT) return candidate;
        break;
    }
    return {};
}

SafeFile::Result SafeFile::Recover(const std::string& path, const Validator& valid, std::string* log) {
    return Recover(path, valid, log, UINT64_MAX);
}

SafeFile::Result SafeFile::Recover(const std::string& path, const Validator& valid, std::string* log, uint64_t maxBytes) {
    return RecoverImpl(path, valid, valid, false, log, maxBytes);
}

SafeFile::Result SafeFile::RecoverConfirmedText(const std::string& path, const Validator& complete,
                                               const Validator& validBackup) {
    return RecoverImpl(path, complete, validBackup, Size(path + ".pending") >= 0, nullptr, UINT64_MAX);
}

SafeFile::Result SafeFile::RecoverImpl(const std::string& path, const Validator& valid,
                                      const Validator& validBackup, bool backupOnly,
                                      std::string* log, uint64_t maxBytes) {
    auto say = [&](const std::string& l) { Say(l); if (log) *log += l + "\n"; };
    static const char* kinds[] = { ".new", ".tmp", ".bak" }; // newest first: .new / .tmp are complete once <path> moved
    std::vector<uint8_t> data;
    bool present = Exists(path);
    if (present) {
        ReleaseHandles(path);
        if (st::ReadAllBytes(path, data, maxBytes) && valid(data)) {
            for (const char* k : kinds) {
                std::string p = path + k;
                if (Exists(p) && std::remove(p.c_str()) == 0) say("removed the leftover " + p + " (" + Base(path) + " is complete)");
            }
            return Result::Ok;
        }
    }
    for (const char* k : kinds) {
        const bool backup = std::strcmp(k, ".bak") == 0;
        if (backupOnly && !backup) continue;
        std::string cand = path + k;
        if (!Exists(cand)) continue;
        std::vector<uint8_t> c;
        ReleaseHandles(cand);
        if (!st::ReadAllBytes(cand, c, maxBytes) || !(backup ? validBackup : valid)(c)) {
            say("ignored " + cand + " (incomplete)");
            continue;
        }
        std::string why;
        std::string damaged;
        if (present) {
            damaged = UnusedDamageBackup(path);
            if (damaged.empty()) {
                say("cannot recover " + path + ": no free name to preserve the damaged file");
                return Result::Damaged;
            }
            if (!RenameRetry(path, damaged, &why)) {
                say("cannot move the damaged " + path + " aside: " + why);
                return Result::Damaged;
            }
        }
        if (!RenameRetry(cand, path, &why)) {
            say("restore by rename failed (" + why + ")");
            // Writing through SafeFile would first remove .new, which may be
            // the only verified recovery candidate.
            if (cand == path + ".new" || !Write(path, c)) {
                if (present && !Exists(path) && !RenameRetry(damaged, path, &why))
                    say("damaged file remains at " + damaged + ": " + why);
                return present ? Result::Damaged : Result::Missing;
            }
            std::remove(cand.c_str());
        }
        Recovered++;
        say(std::string("RECOVERED ") + path + " from " + Base(cand) + (present ? " (damaged file retained at " + damaged + ")" : " (it was missing)") +
            ": an interrupted save");
        for (const char* k2 : kinds) { // older leftovers are superseded now
            std::string p = path + k2;
            if (p != cand && Exists(p) && std::remove(p.c_str()) == 0) say("removed the leftover " + p);
        }
        return Result::Restored;
    }
    if (present) say("DAMAGED: " + path + " is not a complete file and there is no backup");
    return present ? Result::Damaged : Result::Missing;
}

int SafeFile::RecoverDir(const std::string& dir, std::string* log) {
    std::vector<std::string> bases;
    for (const auto& entry : ListDirectory(dir)) {
        if (entry.IsDir || entry.Name.size() < 8) continue;
        const auto suffixStart = entry.Name.size() - 4;
        const auto suffix = entry.Name.substr(suffixStart);
        const auto kind = LowerAscii(suffix);
        if (kind != ".new" && kind != ".tmp" && kind != ".bak") continue;
        const auto base = entry.Name.substr(0, suffixStart);
        const auto extension = LowerAscii(base.substr(base.size() - 4));
        if (extension != ".iff" && extension != ".fam") continue;
        // Recover uses lowercase suffixes. An uppercase entry can trigger recovery
        // when that spelling resolves on this volume, without renaming distinct paths.
        if (suffix != kind && !Exists(dir + "/" + base + kind)) continue;
        if (std::find(bases.begin(), bases.end(), base) == bases.end()) bases.push_back(base);
    }
    int restored = 0;
    const bool isHouseDirectory = LowerAscii(Base(dir)) == "houses";
    for (const auto& b : bases) {
        // Choose the validator by role, even if the sidecar uses a case alias.
        const auto name = LowerAscii(b);
        const bool isHouse = isHouseDirectory && name.size() >= 11 && name.compare(0, 5, "house") == 0 &&
            name.compare(name.size() - 4, 4, ".iff") == 0 &&
            std::all_of(name.begin() + 5, name.end() - 4, [](char ch) { return ch >= '0' && ch <= '9'; });
        const char* req = name == "neighborhood.iff" ? "NBRS" : nullptr;
        if (Recover(dir + "/" + b, isHouse ? HouseIffValidator() : IffValidator(req), log) == Result::Restored) restored++;
    }
    return restored;
}

}} // namespace FSO::Files
