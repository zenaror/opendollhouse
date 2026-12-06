/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims audio — RIFF/WAVE reading and writing.
#if defined(__3DS__) && !defined(_LARGEFILE_SOURCE)
#define _LARGEFILE_SOURCE 1
#endif
#include "audio/WavFile.h"
#include "files/Endian.h"
#include <algorithm>
#include <cstring>
#if defined(__vita__)
#include <climits>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#endif

namespace simaudio {

static uint32_t RdU32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t RdU16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

bool ParseWavHeader(const uint8_t* data, size_t size, WavInfo& info) {
    if (size < 12 || std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WAVE", 4) != 0) return false;
    size_t p = 12;
    bool haveFmt = false;
    while (size - p >= 8) {
        uint32_t len = RdU32(data + p + 4);
        if (std::memcmp(data + p, "fmt ", 4) == 0 && size - p >= 24) {
            info.Format = RdU16(data + p + 8);
            info.Channels = RdU16(data + p + 10);
            info.Rate = (int)RdU32(data + p + 12);
            info.Bits = RdU16(data + p + 22);
            haveFmt = true;
        } else if (std::memcmp(data + p, "data", 4) == 0) {
            info.DataOffset = p + 8;
            info.DataBytes = len;
            // some Maxis WAVs (and XA-converted ones) declare more data than present; the caller clamps
            return haveFmt && info.Format == 1 && (info.Bits == 16 || info.Bits == 8) && info.Channels >= 1 && info.Channels <= 2 && info.Rate > 0;
        }
        // A malformed chunk length must not wrap the cursor or repeat a header.
        p += 8;
        if (len > size - p) return false;
        p += len;
        if ((len & 1) != 0 && p < size) ++p;
    }
    return false;
}

std::shared_ptr<SoundBuffer> DecodeWav(const uint8_t* data, size_t size) {
    WavInfo info;
    if (!ParseWavHeader(data, size, info)) return nullptr;
    size_t avail = size > info.DataOffset ? size - info.DataOffset : 0;
    size_t bytes = info.DataBytes < avail ? info.DataBytes : avail;
    auto buf = std::make_shared<SoundBuffer>();
    buf->Channels = info.Channels;
    buf->Rate = info.Rate;
    const uint8_t* s = data + info.DataOffset;
    if (info.Bits == 16) {
        size_t n = bytes / 2;
        n -= n % (size_t)info.Channels;
        buf->Samples.resize(n);
        for (size_t i = 0; i < n; i++) buf->Samples[i] = (int16_t)RdU16(s + i * 2);
    } else {
        size_t n = bytes - bytes % (size_t)info.Channels;
        buf->Samples.resize(n);
        for (size_t i = 0; i < n; i++) buf->Samples[i] = (int16_t)(((int)s[i] - 128) << 8);
    }
    return buf;
}

static bool Seek(FILE* f, int64_t offset, int origin) {
#if defined(_WIN32)
    return _fseeki64(f, offset, origin) == 0;
#elif defined(__vita__)
    return offset <= LONG_MAX && std::fseek(f, static_cast<long>(offset), origin) == 0;
#else
    static_assert(sizeof(off_t) >= sizeof(int64_t), "WAV regions require 64-bit stdio offsets");
    return fseeko(f, static_cast<off_t>(offset), origin) == 0;
#endif
}

std::unique_ptr<WavStream> WavStream::Open(const std::string& path, int64_t offset, int64_t length) {
    if (offset < 0) return nullptr;
    std::unique_ptr<WavStream> s(new WavStream());
    int64_t size;
#if defined(__vita__)
    SceIoStat stat {};
    if (sceIoGetstat(path.c_str(), &stat) < 0) return nullptr;
    size = stat.st_size;
#else
    s->_F = std::fopen(path.c_str(), "rb");
    if (!s->_F || !Seek(s->_F, 0, SEEK_END)) return nullptr;
#if defined(_WIN32)
    size = _ftelli64(s->_F);
#else
    size = ftello(s->_F);
#endif
#endif
    if (size < offset) return nullptr;
    int64_t available = size - offset;
    if (length > 0) available = std::min(available, length);
    if (available < 12) return nullptr;

#if defined(__vita__)
    // The mixer owns this handle. FilePool is restricted to the game thread.
    // Keep buffered stdio for ordinary media and use native positioned reads for large regions.
    if (offset + available > LONG_MAX) {
        s->_LargeReader = sceIoOpen(path.c_str(), SCE_O_RDONLY, 0);
        if (s->_LargeReader < 0) return nullptr;
    } else {
        s->_F = std::fopen(path.c_str(), "rb");
        if (!s->_F) return nullptr;
    }
#endif
    if (s->_F && !Seek(s->_F, offset, SEEK_SET)) return nullptr;
    uint8_t hdr[512];
    const size_t got = s->ReadBytes(hdr, static_cast<size_t>(std::min<int64_t>(sizeof hdr, available)), offset);
    if (!ParseWavHeader(hdr, got, s->_Info)) return nullptr;
    s->_Info.DataBytes = static_cast<size_t>(std::min<int64_t>(s->_Info.DataBytes, available - static_cast<int64_t>(s->_Info.DataOffset)));
    s->_Base = offset;
    if (!s->Rewind()) return nullptr;
    return s;
}

WavStream::~WavStream() {
    if (_F) std::fclose(_F);
#if defined(__vita__)
    if (_LargeReader >= 0) sceIoClose(_LargeReader);
#endif
}

size_t WavStream::ReadBytes(void* dst, size_t bytes, [[maybe_unused]] int64_t offset) {
#if defined(__vita__)
    if (_LargeReader >= 0) {
        const int got = sceIoPread(_LargeReader, dst, static_cast<unsigned>(std::min<size_t>(bytes, INT_MAX)), offset);
        return got > 0 ? static_cast<size_t>(got) : 0;
    }
#endif
    return std::fread(dst, 1, bytes, _F);
}

bool WavStream::Rewind() {
    if (_F && !Seek(_F, _Base + static_cast<int64_t>(_Info.DataOffset), SEEK_SET)) return false;
    _Pos = 0;
    return true;
}

double WavStream::DurationSeconds() const {
    int fb = _Info.Channels * (_Info.Bits / 8);
    return (fb > 0 && _Info.Rate > 0) ? (double)(_Info.DataBytes / (size_t)fb) / _Info.Rate : -1.0;
}

int WavStream::Read(int16_t* out, int maxFrames) {
    if (maxFrames <= 0) return 0;
    int bps = _Info.Bits / 8;
    size_t frameBytes = (size_t)_Info.Channels * (size_t)bps;
    size_t left = _Info.DataBytes - _Pos;
    const size_t want = std::min<size_t>(maxFrames, left / frameBytes) * frameBytes;
    const int64_t offset = _Base + static_cast<int64_t>(_Info.DataOffset) + static_cast<int64_t>(_Pos);
    if (want == 0) return 0;
    if (bps == sizeof(int16_t)) {
        // PCM16 already has the mixer's layout. Only big-endian hosts need a
        // byte swap, and doing it in-place avoids a second stream buffer.
        const size_t frames = ReadBytes(out, want, offset) / frameBytes;
        _Pos += frames * frameBytes;
        if (FSO::Files::Endian::IsBigEndian()) {
            for (size_t i = 0; i < frames * size_t(_Info.Channels); ++i)
                out[i] = FSO::Files::Endian::SwapInt16(out[i]);
        }
        return static_cast<int>(frames);
    }
    _Tmp.resize(want);
    size_t got = ReadBytes(_Tmp.data(), want, offset);
    got -= got % frameBytes;
    _Pos += got;
    for (size_t i = 0; i < got; ++i) out[i] = int16_t((int(_Tmp[i]) - 128) * 256);
    return (int)(got / frameBytes);
}

static void WrU32(FILE* f, uint32_t v) { uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) }; std::fwrite(b, 1, 4, f); }
static void WrU16(FILE* f, uint16_t v) { uint8_t b[2] = { (uint8_t)v, (uint8_t)(v >> 8) }; std::fwrite(b, 1, 2, f); }

bool WavWriter::Begin(const std::string& path, int channels, int rate) {
    End();
    _F = std::fopen(path.c_str(), "wb");
    if (!_F) return false;
    _Channels = channels; _Rate = rate; _Frames = 0;
    std::fwrite("RIFF", 1, 4, _F); WrU32(_F, 36);
    std::fwrite("WAVEfmt ", 1, 8, _F); WrU32(_F, 16);
    WrU16(_F, 1); WrU16(_F, (uint16_t)channels); WrU32(_F, (uint32_t)rate);
    WrU32(_F, (uint32_t)(rate * channels * 2)); WrU16(_F, (uint16_t)(channels * 2)); WrU16(_F, 16);
    std::fwrite("data", 1, 4, _F); WrU32(_F, 0);
    return true;
}

void WavWriter::Append(const int16_t* samples, size_t frames) {
    if (!_F) return;
    size_t n = frames * (size_t)_Channels;
    for (size_t i = 0; i < n; i++) WrU16(_F, (uint16_t)samples[i]); // explicit little endian
    _Frames += frames;
}

void WavWriter::End() {
    if (!_F) return;
    uint32_t data = (uint32_t)(_Frames * (size_t)_Channels * 2);
    std::fseek(_F, 4, SEEK_SET); WrU32(_F, 36 + data);
    std::fseek(_F, 40, SEEK_SET); WrU32(_F, data);
    std::fclose(_F);
    _F = nullptr;
}

bool WriteWavFile(const std::string& path, const SoundBuffer& buf) {
    WavWriter w;
    if (!w.Begin(path, buf.Channels, buf.Rate)) return false;
    w.Append(buf.Samples.data(), buf.Frames());
    w.End();
    return true;
}

}
