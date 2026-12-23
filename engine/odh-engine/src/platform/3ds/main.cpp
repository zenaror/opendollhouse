/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims — Nintendo 3DS entry point (thin platform layer).
//
// Everything game-related lives in src/app (shared with the host simulator src/tools/sim3ds_host.cpp); this
// file only does what needs libctru:
//   * New 3DS: 804 MHz + L2 cache (osSetSpeedupEnable), both screens as BGR8 framebuffers;
//   * input: hid buttons / touch / circle pad (+ ZL/ZR/C-stick, ir:rst on the New 3DS) -> simapp::AppInput;
//   * output: the app's 32-bit canvases are rotated into libctru's portrait framebuffers
//     (column-major, x -> column, y flipped: dst[(x * 240 + (239 - y)) * 3] = B,G,R);
//   * time: the ARM11 system tick.
//
// SD card layout: see src/app/README.md (sdmc:/3ds/OpenDollhouse/game/GameData/..., game/UserData/...).
#include <3ds.h>
#include <3ds/allocator/mappable.h>
#include <sys/stat.h>
#include <sys/iosupport.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <type_traits>
#include <cstdio>
#include <cerrno>
#include <cstring>
#include <exception>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <malloc.h>
#include <new>
#include <string>
#include <string_view>
#include "app/App.h"
#include "app/front/FrontAudio.h"
#include "app/Font.h"
#include "app/front/ThaiLineBreaks.h"
#include "app/HandheldLanguage.h"
#include "app/front/CompactText.h"
#include "reference_patch_setup.hpp"
#include "odh/game_languages.hpp"
#include "odh/profile_startup.hpp"
#include "audio/GameAudio.h"
#include "platform/3ds/AudioNdsp.h"
#include "files/FilePool.h"
#include "odh/ConsoleDiagnostics.h"
#include "platform/common/NewlibSessionLog.h"
#include "platform/common/SessionLogHooks.h"
#include "simantics/utils/VMWorldActivator.h"

using namespace simapp;

// TS1(sims): libctru splits the free memory into the app heap (malloc/new) and the linear heap (GPU/DSP-visible),
// giving the linear heap up to 32 MB by default. This app draws in software: linear memory only holds the framebuffers
// (~1.5 MB) and the NDSP wave buffers, so 8 MB is plenty and the game gets ~24 MB more heap (HBL: ~88 -> ~112 MB).
extern "C" { u32 __ctru_linear_heap_size = 8 * 1024 * 1024; }

// FIX(sims): replaces libctru's weak __system_allocateHeaps. With only __ctru_linear_heap_size set, libctru gives the
// app heap ALL remaining memory - but the heap area (OS_HEAP_AREA_BEGIN..END) holds at most 96 MB, so in the CIA's
// 178 MB mode (and large Homebrew Launcher takeovers) svcControlMemory failed and the app stopped in svcBreak before
// main(). Here the app heap is capped to the heap area and the rest goes to the linear heap (max 32 MB, like libctru).
extern "C" {
extern u32 __ctru_heap, __ctru_heap_size, __ctru_linear_heap;
extern char* fake_heap_start;
extern char* fake_heap_end;
void __system_allocateHeaps(void) {
    Handle reslimit = 0;
    if (R_FAILED(svcGetResourceLimit(&reslimit, CUR_PROCESS_HANDLE))) svcBreak(USERBREAK_PANIC);
    s64 maxCommit = 0, currentCommit = 0;
    ResourceLimitType reslimitType = RESLIMIT_COMMIT;
    svcGetResourceLimitLimitValues(&maxCommit, reslimit, &reslimitType, 1);
    svcGetResourceLimitCurrentValues(&currentCommit, reslimit, &reslimitType, 1);
    svcCloseHandle(reslimit);
    u32 remaining = (u32)(maxCommit - currentCommit) & ~0xFFFu;

    const u32 heapAreaMax = (u32)(OS_HEAP_AREA_END - OS_HEAP_AREA_BEGIN); // 96 MB
    const u32 linearCap = 32u << 20;
    u32 linear = 8u << 20;
    if (linear > remaining / 2) linear = (remaining / 2) & ~0xFFFu;
    u32 heap = remaining - linear;
    if (heap > heapAreaMax) {
        heap = heapAreaMax;
        linear = remaining - heap;
        if (linear > linearCap) linear = linearCap;
    }
    __ctru_heap_size = heap;
    __ctru_linear_heap_size = linear;

    if (R_FAILED(svcControlMemory(&__ctru_heap, OS_HEAP_AREA_BEGIN, 0x0, __ctru_heap_size, MEMOP_ALLOC,
                                  (MemPerm)(MEMPERM_READ | MEMPERM_WRITE))))
        svcBreak(USERBREAK_PANIC);
    if (R_FAILED(svcControlMemory(&__ctru_linear_heap, 0x0, 0x0, __ctru_linear_heap_size, MEMOP_ALLOC_LINEAR,
                                  (MemPerm)(MEMPERM_READ | MEMPERM_WRITE))))
        svcBreak(USERBREAK_PANIC);
    mappableInit(OS_MAP_AREA_BEGIN, OS_MAP_AREA_END);
    fake_heap_start = (char*)__ctru_heap;
    fake_heap_end = fake_heap_start + __ctru_heap_size;
}
}

// TS1(sims) hardware pass: every file system operation of the main thread on the SD card, counted and timed (system
// ticks around the FS service call) into FSO::Files::Fs for the step / heartbeat lines of log.txt (src/app/README.md
// "Calibrated SD cost model"). libctru's sdmc device table lives in writable memory: its entries are wrapped in place.
// Each wrapper forwards whatever the device function takes (signature-agnostic templates), so it builds with any
// newlib devoptab layout.
namespace sdhook {
static devoptab_t g_Orig;
enum Kind { kOpen, kClose, kRead, kWrite, kSeek, kStat, kDirOpen, kDirNext, kOther };
static void Account(int kind, double ms, long long bytes) {
    auto& f = FSO::Files::Fs;
    switch (kind) {
        case kOpen: f.Opens++; f.OpenMs += ms; break;
        case kClose: f.Closes++; f.CloseMs += ms; break;
        case kRead: f.Reads++; f.ReadMs += ms; if (bytes > 0) f.BytesRead += (uint64_t)bytes; break;
        case kWrite: f.Writes++; f.WriteMs += ms; if (bytes > 0) f.BytesWritten += (uint64_t)bytes; break;
        case kSeek: f.Seeks++; f.SeekMs += ms; break;
        case kStat: f.Stats++; f.StatMs += ms; break;
        case kDirOpen: f.DirOpens++; f.DirMs += ms; break;
        case kDirNext: f.DirReads++; f.DirMs += ms; break;
        default: break;
    }
}
static bool g_InHook = false;
template <typename T, T devoptab_t::*Field, int K> struct Hook;
template <typename R, typename... A, R (*devoptab_t::*Field)(A...), int K> struct Hook<R (*)(A...), Field, K> {
    static R Call(A... a) {
        // other threads (the music stream) and the log writes made by the heartbeat itself are not counted
        if (threadGetCurrent() != nullptr || g_InHook) return (g_Orig.*Field)(a...);
        u64 t0 = svcGetSystemTick();
        R r = (g_Orig.*Field)(a...);
        double ms = (double)(svcGetSystemTick() - t0) / (double)(SYSCLOCK_ARM11 / 1000);
        long long bytes = 0;
        if constexpr (std::is_integral<R>::value) bytes = (long long)r;
        Account(K, ms, bytes);
        // the heartbeat only after reads / opens / stats / directory reads: a write or close can be stdout's own flush
        // (printing from inside it would re-enter that stream)
        if (FSO::Files::FsOps::OnOp && (K == kOpen || K == kRead || K == kStat || K == kDirOpen || K == kDirNext)) {
            g_InHook = true; FSO::Files::FsOps::OnOp(); g_InHook = false;
        }
        return r;
    }
};
#define SIMS_HOOK(field, kind) if (dev->field) dev->field = &Hook<decltype(devoptab_t::field), &devoptab_t::field, kind>::Call
static void Install() {
    devoptab_t* dev = const_cast<devoptab_t*>(GetDeviceOpTab("sdmc"));
    if (dev == nullptr) return;
    g_Orig = *dev;
    SIMS_HOOK(open_r, kOpen);
    SIMS_HOOK(close_r, kClose);
    SIMS_HOOK(read_r, kRead);
    SIMS_HOOK(write_r, kWrite);
    SIMS_HOOK(seek_r, kSeek);
    SIMS_HOOK(stat_r, kStat);
    SIMS_HOOK(diropen_r, kDirOpen);
    SIMS_HOOK(dirnext_r, kDirNext);
}
#undef SIMS_HOOK
} // namespace sdhook

static const char* APP_ROOT = "sdmc:/3ds/OpenDollhouse";
static const char* DATA_ROOT = "sdmc:/3ds/OpenDollhouse/game";
static const char* SAVE_ROOT = "sdmc:/3ds/OpenDollhouse/saves";
static const char* CACHE_DIR = "sdmc:/3ds/OpenDollhouse/cache";

static double NowMs() {
    return (double)svcGetSystemTick() / (double)(SYSCLOCK_ARM11 / 1000);
}

using FSO::SimAntics::LotOpenPhase;
namespace {
constexpr size_t LotOpenCapacity = 64;
struct LotOpenSample {
    u64 Tick, BytesRead, Reads;
    uint32_t Attempt, Detail;
    int32_t HeapUsed, LinearFree, House;
    LotOpenPhase Phase;
};
struct LotOpenHistory {
    std::array<LotOpenSample, LotOpenCapacity> Samples{};
    uint32_t Count = 0, Attempt = 0;
    int PendingSubmission = 0;
};
static_assert(sizeof(LotOpenHistory) <= 4096, "New 3DS lot-open diagnostics exceeds its RAM budget");
LotOpenHistory lotOpenHistory;
bool g_recordLotOpenHistory = false;

void RecordLotOpen(LotOpenPhase phase, int house, uint32_t detail) noexcept {
    auto& history = lotOpenHistory;
    if (phase == LotOpenPhase::Requested) {
        ++history.Attempt;
        history.PendingSubmission = 0;
    } else if (phase == LotOpenPhase::RenderComplete) {
        history.PendingSubmission = house;
    } else if (phase == LotOpenPhase::FirstSubmitted || phase == LotOpenPhase::Failed) {
        history.PendingSubmission = 0;
    }
    auto& sample = history.Samples[history.Count++ % LotOpenCapacity];
    const auto& io = FSO::Files::FilePool::Stats;
    sample = {svcGetSystemTick(), io.BytesRead, io.Reads, history.Attempt, detail, -1, -1, house, phase};
    // Heap inspection can contend with allocation. Sample only at coarse
    // boundaries and keep markers near rendering/submission as timestamp-only.
    if (phase == LotOpenPhase::ReadHouse || phase == LotOpenPhase::Architecture ||
        phase == LotOpenPhase::BuildGraph || phase == LotOpenPhase::Family ||
        phase == LotOpenPhase::View || phase == LotOpenPhase::SessionReady) {
        sample.HeapUsed = mallinfo().uordblks;
        sample.LinearFree = static_cast<int32_t>(linearSpaceFree());
    }
}

const char* LotOpenName(LotOpenPhase phase) noexcept {
    switch (phase) {
        case LotOpenPhase::Requested: return "requested";
        case LotOpenPhase::BeginLoad: return "begin-load";
        case LotOpenPhase::RecoverHouse: return "resolve-and-recover-house";
        case LotOpenPhase::ReadHouse: return "read-house";
        case LotOpenPhase::HouseOpened: return "house-opened";
        case LotOpenPhase::ReuseHouse: return "reuse-open-house";
        case LotOpenPhase::Architecture: return "architecture";
        case LotOpenPhase::DecodeObjects: return "decode-objm";
        case LotOpenPhase::ResolveDefinitions: return "resolve-object-definitions";
        case LotOpenPhase::BuildGraph: return "build-entity-graph";
        case LotOpenPhase::RestoreObjects: return "restore-objects";
        case LotOpenPhase::Activated: return "world-activated";
        case LotOpenPhase::Family: return "family";
        case LotOpenPhase::LoadCallbacks: return "load-callbacks";
        case LotOpenPhase::View: return "view-and-initial-pose";
        case LotOpenPhase::SessionReady: return "session-ready";
        case LotOpenPhase::BeforeRender: return "before-render";
        case LotOpenPhase::RenderComplete: return "render-complete";
        case LotOpenPhase::FirstSubmitted: return "first-submitted";
        case LotOpenPhase::Failed: return "load-failed";
    }
    return "unknown";
}

bool WriteLotOpenHistory(FILE* file) noexcept {
    const auto& history = lotOpenHistory;
    if (!history.Count) return true;
    const auto first = history.Count > LotOpenCapacity ? history.Count - LotOpenCapacity : 0;
    char line[256];
    bool ok = true;
    const auto appendLine = [&](int size) {
        if (size <= 0 || std::fputs(line, file) < 0) ok = false;
    };
    appendLine(std::snprintf(line, sizeof(line), "[3ds-lot-open] schema=1 retained=%lu dropped=%lu\n",
        static_cast<unsigned long>(history.Count - first), static_cast<unsigned long>(first)));
    // Detail is phase-specific. Read-house 0/1/2 means template/local/visit.
    // Request and family carry travel, restore carries its mode, failure 1
    // denotes an escaped bad_alloc, and graph/session boundaries carry counts.
    for (size_t i = first; i < history.Count; ++i) {
        const auto& sample = history.Samples[i % LotOpenCapacity];
        appendLine(std::snprintf(line, sizeof(line),
            "[3ds-lot-open] seq=%lu attempt=%lu house=%d phase=%s ms=%.2f detail=%lu "
            "io_reads=%llu io_bytes=%llu heap_used_bytes=%d linear_free_bytes=%d\n",
            static_cast<unsigned long>(i + 1), static_cast<unsigned long>(sample.Attempt),
            int(sample.House), LotOpenName(sample.Phase), double(sample.Tick) / double(SYSCLOCK_ARM11 / 1000),
            static_cast<unsigned long>(sample.Detail), static_cast<unsigned long long>(sample.Reads),
            static_cast<unsigned long long>(sample.BytesRead), int(sample.HeapUsed), int(sample.LinearFree)));
    }
    return ok;
}
}

static void CaptureSessionLog() {
    const bool output = odh::console::CaptureStream(stdout);
    const bool error = odh::console::CaptureStream(stderr);
    std::printf("[3ds-stdio] stdout=%d stderr=%d sink=ram\n", output, error);
}

static void ExportSessionLog() {
    constexpr const char* path = "sdmc:/3ds/OpenDollhouse/cache/opendollhouse-session.log";
    std::fflush(stdout);
    std::fflush(stderr);
    std::string error;
    if (!odh::console::CapturedLog().Export(path, &error, WriteLotOpenHistory))
        svcOutputDebugString(error.data(), error.size());
}

struct ThreeDsPerformance {
    odh::desktop::ConsoleFrameWindow Window;
    double TopBlit=0, BottomBlit=0, Submit=0, Wait=0, LastPoll=0, MaxPollGap=0, AppBegin=0;
    uint64_t ProgressPresents=0, InputPolls=0, ButtonPolls=0, TouchDowns=0, TouchUps=0;
    uint64_t CirclePolls=0, CStickPolls=0, FrameErrors=0;
    int CircleX=0, CircleY=0, CStickX=0, CStickY=0, TouchX=-1, TouchY=-1;
    bool InApp=false;
    FSO::Files::IOStats Io;
    void Reset(double now) {
        Window.Reset(now);
        TopBlit=BottomBlit=Submit=Wait=MaxPollGap=0;
        ProgressPresents=InputPolls=ButtonPolls=TouchDowns=TouchUps=CirclePolls=CStickPolls=FrameErrors=0;
        Io=FSO::Files::FilePool::Stats;
    }
};
static ThreeDsPerformance g_performance;
static const char* Phase(const App& app) {
    switch (app.CurrentMode()) {
    case App::Mode::Boot: return "boot";
    case App::Mode::Front: return "front";
    case App::Mode::Loading: return "loading";
    case App::Mode::LotLoadNotice: return "lot-load-notice";
    case App::Mode::Live: return "live";
    case App::Mode::Error: return "error";
    }
    return "unknown";
}
static void ReportPerformance(const App& app, const char* reason, bool force=false) {
    const double now=NowMs();
    auto& p=g_performance;
    const auto& w=p.Window;
    if (!force && !w.Due(now)) return;
    const double frames=w.Frames ? double(w.Frames) : 1.0;
    const double presents=w.Presents ? double(w.Presents) : 1.0;
    const auto io=FSO::Files::FilePool::Stats;
    const auto delta=[](uint64_t a,uint64_t b) { return a>=b ? a-b : 0; };
    const auto heap=mallinfo();
    const long long heapFree=static_cast<long long>(__ctru_heap_size)-heap.arena+heap.fordblks;
    const u32 regionCapacity=osGetMemRegionSize(MEMREGION_APPLICATION);
    const u32 regionFree=osGetMemRegionFree(MEMREGION_APPLICATION);
    std::printf("[3ds-perf] reason=%s phase=%s window_ms=%.2f fps=%.2f frames=%llu presents=%llu progress_presents=%llu "
        "frame_call_avg_ms=%.2f frame_call_max_ms=%.2f frame_call_p95_upper_ms=%.2f app_inflight_ms=%.2f "
        "vm_avg_ms=%.2f world_avg_ms=%.2f ui_avg_ms=%.2f updates=%llu frame_errors=%llu "
        "top_blit_avg_ms=%.2f bottom_blit_avg_ms=%.2f submit_avg_ms=%.2f wait_avg_ms=%.2f "
        "io_bytes=%llu io_reads=%llu io_opens=%llu io_seeks=%llu open_files=%d "
        "heap_used_bytes=%llu heap_arena_bytes=%llu heap_capacity_bytes=%llu heap_free_estimate_bytes=%lld "
        "linear_free_bytes=%llu linear_capacity_bytes=%llu region_api_raw_free_bytes=%llu "
        "region_capacity_bytes=%llu region_sample_consistent=%d\n",
        reason,Phase(app),now-w.Since,w.Fps(now),static_cast<unsigned long long>(w.Frames),
        static_cast<unsigned long long>(w.Presents),static_cast<unsigned long long>(p.ProgressPresents),
        w.Work/frames,w.WorkMax,w.P95Upper(),p.InApp ? now-p.AppBegin : 0.0,
        w.Vm/frames,w.World/frames,w.Ui/frames,static_cast<unsigned long long>(w.Updates),
        static_cast<unsigned long long>(p.FrameErrors),p.TopBlit/presents,p.BottomBlit/presents,
        p.Submit/presents,p.Wait/presents,static_cast<unsigned long long>(delta(io.BytesRead,p.Io.BytesRead)),
        static_cast<unsigned long long>(delta(io.Reads,p.Io.Reads)),static_cast<unsigned long long>(delta(io.Opens,p.Io.Opens)),
        static_cast<unsigned long long>(delta(io.Seeks,p.Io.Seeks)),FSO::Files::FilePool::OpenCount(),
        static_cast<unsigned long long>(heap.uordblks),static_cast<unsigned long long>(heap.arena),
        static_cast<unsigned long long>(__ctru_heap_size),heapFree,static_cast<unsigned long long>(linearSpaceFree()),
        static_cast<unsigned long long>(__ctru_linear_heap_size),
        static_cast<unsigned long long>(regionFree),static_cast<unsigned long long>(regionCapacity),
        int(regionFree<=regionCapacity));
    std::printf("[3ds-input] polls=%llu poll_gap_max_ms=%.2f button_polls=%llu touch_downs=%llu touch_ups=%llu "
        "circle_active_polls=%llu cstick_active_polls=%llu circle_x=%d circle_y=%d cstick_x=%d cstick_y=%d touch_x=%d touch_y=%d\n",
        static_cast<unsigned long long>(p.InputPolls),p.MaxPollGap,static_cast<unsigned long long>(p.ButtonPolls),
        static_cast<unsigned long long>(p.TouchDowns),static_cast<unsigned long long>(p.TouchUps),
        static_cast<unsigned long long>(p.CirclePolls),static_cast<unsigned long long>(p.CStickPolls),
        p.CircleX,p.CircleY,p.CStickX,p.CStickY,p.TouchX,p.TouchY);
    p.Reset(now);
}

// Four pixels in a column occupy three aligned words in the BGR8 framebuffer.
// Tile the source reads so these word stores retain the cache locality of the byte path.
template<int Width>
static void BlitFullCanvas(const uint32_t* src, u8* fb) {
    constexpr int Height = 240;
    constexpr int Columns = 8;
    static_assert(Width % Columns == 0 && Height % 4 == 0);
    for (int x0 = 0; x0 < Width; x0 += Columns) {
        for (int y = 0; y < Height; y += 4) {
            const auto* row = src + y * Width + x0;
            auto* dest = fb + (x0 * Height + Height - 4 - y) * 3;
            for (int x = 0; x < Columns; ++x) {
                // The lowest LCD address in the group is the last logical row.
                const uint32_t p0 = __builtin_bswap32(row[x + 3 * Width]) >> 8;
                const uint32_t p1 = __builtin_bswap32(row[x + 2 * Width]) >> 8;
                const uint32_t p2 = __builtin_bswap32(row[x + Width]) >> 8;
                const uint32_t p3 = __builtin_bswap32(row[x]) >> 8;
                const uint32_t packed[] = {p0 | (p1 << 24), (p1 >> 8) | (p2 << 16), (p2 >> 16) | (p3 << 8)};
                std::memcpy(__builtin_assume_aligned(dest + x * Height * 3, 4), packed, sizeof packed);
            }
        }
    }
}

// Canvas (row-major RGBA, R in the low byte) -> the rotated libctru BGR8 framebuffer.
static bool BlitCanvas(const Canvas& c, gfxScreen_t screen) {
    u16 fbW = 0, fbH = 0; // fbW = 240 (screen height), fbH = 400/320 (screen width)
    u8* fb = gfxGetFramebuffer(screen, GFX_LEFT, &fbW, &fbH);
    if (fb == nullptr) return false;
    const int W = c.Width, H = c.Height;
    if (W <= 0 || H <= 0 || W > fbH || H > fbW) return false;
    const uint32_t* src = c.Px.data();
    if (H == 240 && fbW == 240 && (reinterpret_cast<uintptr_t>(fb) & 3u) == 0) {
        if (W == 400) { BlitFullCanvas<400>(src, fb); return true; }
        if (W == 320) { BlitFullCanvas<320>(src, fb); return true; }
    }
    for (int x0 = 0; x0 < W; x0 += 8) {
        int x1 = x0 + 8 < W ? x0 + 8 : W;
        for (int y = 0; y < H; y++) {
            const uint32_t* row = src + (size_t)y * W;
            for (int x = x0; x < x1; x++) {
                uint32_t p = row[x];
                u8* d = fb + ((size_t)x * fbW + (size_t)(fbW - 1 - y)) * 3;
                d[0] = (u8)(p >> 16); // B
                d[1] = (u8)(p >> 8);  // G
                d[2] = (u8)p;         // R
            }
        }
    }
    return true;
}

static std::atomic<bool> g_aptResumed{false};

// The picker runs before localized content is opened. Its font and colors are
// built into the app, so it also works on installations with no prepared cache.
static std::optional<uint8_t> StartupLanguage() {
    const auto saved = ReadHandheldLanguage(SAVE_ROOT);
    const bool invalidSettings = !saved && HasHandheldLanguageRecord(SAVE_ROOT);
    hidScanInput();
    if (saved && odh_host::has_default_neighborhood(SAVE_ROOT) && !(hidKeysHeld() & KEY_L)) {
        std::printf("[language] saved code=%u\n", unsigned(*saved));
        return saved;
    }
    std::printf("[language] picker opened previous=%u\n", unsigned(saved.value_or(0)));
    Canvas top(400,240), bottom(320,240);
    constexpr int rows = 10, rowHeight = 20;
    constexpr int cols = 2;
    static_assert(rows * cols == odh_host::game_languages.size());
    const Rect confirm(164,207,150,28), cancel(6,207,150,28);
    const auto navy = RGBA(12,24,68), blue = RGBA(33,69,132), white = RGBA(245,248,255);
    int selected = int(saved.value_or(1)) - 1;
    bool writeError = false, redraw = true;
    const Rect* pressed = nullptr;
    touchPosition touch{};
    while (aptMainLoop()) {
        if (redraw) {
            top.Clear(navy);
            const auto& lang = odh_host::game_languages[selected];
            const bool portuguese = std::string_view(lang.tag) == "pt-BR";
            front::TextCenteredUTF8(top,FontId::Title,{0,47,400,34},
                portuguese ? "Escolha o idioma do jogo" : "Choose your language",white);
            front::TextCenteredUTF8(top,FontId::Bold,{0,87,400,24},std::string(lang.name)+" ("+lang.tag+")",white);
            front::TextCenteredUTF8(top,FontId::Small,{0,139,400,24},
                portuguese ? "Use o direcional ou toque em um idioma. Depois, selecione OK."
                           : "Use the D-pad or touch a language, then select OK.",white);
            if (writeError) {
                front::TextCenteredUTF8(top,FontId::Small,{0,171,400,24},
                    portuguese ? "Não foi possível salvar o idioma. Verifique o cartão SD."
                               : "Could not save the language. Check the SD card and retry.",white);
            } else if (invalidSettings) {
                front::TextCenteredUTF8(top,FontId::Small,{0,171,400,24},
                    portuguese ? "Não foi possível ler o idioma salvo. Escolha um idioma."
                               : "Could not read the saved language. Choose a language.",white);
            }
            bottom.Clear(navy);
            for (int n=0; n<rows*cols; ++n) {
                const Rect cell((n/rows)*160+3,(n%rows)*rowHeight+1,154,rowHeight-1);
                if (n==selected) bottom.FillRoundRect(cell,3,blue);
                const auto& item = odh_host::game_languages[n];
                front::TextCenteredUTF8(bottom, FontId::Small, cell, item.name, white);
            }
            bottom.FillRoundRect(confirm,4,blue);
            bottom.FillRoundRect(cancel,4,blue);
            DrawTextCentered(bottom,FontId::Bold,confirm,"A   OK",white);
            front::TextCenteredUTF8(bottom,FontId::Bold,cancel,portuguese ? "B   Cancelar" : "B   Back",white);
            BlitCanvas(top,GFX_TOP); BlitCanvas(bottom,GFX_BOTTOM);
            gfxFlushBuffers(); gfxSwapBuffers();
            redraw = false;
        }
        gspWaitForVBlank();
        hidScanInput();
        if (!aptIsActive() || g_aptResumed.exchange(false, std::memory_order_relaxed)) {
            pressed = nullptr;
            continue;
        }
        const u32 down = hidKeysDown();
        const int before = selected;
        if (down & KEY_DUP) selected = (selected/rows)*rows + (selected%rows+rows-1)%rows;
        if (down & KEY_DDOWN) selected = (selected/rows)*rows + (selected+1)%rows;
        if (down & (KEY_DLEFT|KEY_DRIGHT)) selected = (selected+rows)%(rows*cols);
        bool accept = (down & KEY_A) != 0, back = (down & KEY_B) != 0;
        if (hidKeysHeld() & KEY_TOUCH) hidTouchRead(&touch);
        if (down & KEY_TOUCH) {
            pressed = nullptr;
            if (touch.px < 320 && touch.py < rows*rowHeight) selected = (touch.px/160)*rows + touch.py/rowHeight;
            else if (confirm.Contains(touch.px,touch.py)) pressed = &confirm;
            else if (cancel.Contains(touch.px,touch.py)) pressed = &cancel;
        }
        if (hidKeysUp() & KEY_TOUCH) {
            if (pressed && pressed->Contains(touch.px,touch.py)) {
                accept |= pressed == &confirm;
                back |= pressed == &cancel;
            }
            pressed = nullptr;
        }
        if (back) return {};
        if (accept) {
            const uint8_t code = uint8_t(selected+1);
            if (WriteHandheldLanguage(SAVE_ROOT,code)) {
                std::printf("[language] confirmed code=%u\n", unsigned(code));
                return code;
            }
            writeError = true;
        }
        redraw = selected != before || accept;
    }
    return {};
}

// Frames that took longer than a refresh (~16.7 ms) do not wait for VBlank again: the swap queued by
// gfxSwapBuffers has long taken effect by the time the next frame is written, and waiting would quantize a
// 35 ms frame to 50 ms (20 fps) instead of ~28 fps.
static double g_lastPresent = 0;
static void PresentFrame(App& app, bool progress=false, bool frameCompleted=false) {
    const double begin=NowMs();
    const bool topReady = BlitCanvas(app.Top, GFX_TOP);
    const double topDone=NowMs();
    const bool bottomReady = BlitCanvas(app.Bottom, GFX_BOTTOM);
    const double bottomDone=NowMs();
    gfxFlushBuffers();
    gfxSwapBuffers();
    const double submitted=NowMs();
    const int house = lotOpenHistory.PendingSubmission;
    if (house > 0 && !progress && frameCompleted && topReady && bottomReady &&
        app.DrawnFrame().scene == FramePresentation::Scene::Lot && app.DrawnFrame().house == house)
        RecordLotOpen(LotOpenPhase::FirstSubmitted, house, 0);
    if (submitted - g_lastPresent < 15.0) gspWaitForVBlank();
    g_lastPresent = NowMs();
    auto& p=g_performance;
    p.TopBlit+=topDone-begin;p.BottomBlit+=bottomDone-topDone;
    p.Submit+=submitted-bottomDone;p.Wait+=g_lastPresent-submitted;
    p.Window.Presentation(bottomDone-begin,g_lastPresent-bottomDone);
    if(progress)++p.ProgressPresents;
    ReportPerformance(app,progress ? "progress" : "frame");
}

// FIX(sims): HOME menu / sleep. Pause the game's own sound mixing while the app is suspended (HOME menu, sleep, power
// menu) so audio I/O does not compete with the system applets.
static aptHookCookie g_aptCookie;
static void OnAptEvent(APT_HookType hook, void*) {
    switch (hook) {
    case APTHOOK_ONSUSPEND: case APTHOOK_ONSLEEP:
        simaudio::GameAudio::Get().SetSuspended(true); break;
    case APTHOOK_ONRESTORE: case APTHOOK_ONWAKEUP:
        g_aptResumed.store(true, std::memory_order_relaxed);
        simaudio::GameAudio::Get().SetSuspended(false); break;
    default: break;
    }
}

static std::optional<std::filesystem::path> ChoosePatchOverride() {
    SwkbdState keyboard;
    swkbdInit(&keyboard, SWKBD_TYPE_NORMAL, 2, 200);
    swkbdSetHintText(&keyboard, "Folder containing .piff files on the SD card");
    swkbdSetInitialText(&keyboard, "sdmc:/");
    swkbdSetValidation(&keyboard, SWKBD_NOTEMPTY_NOTBLANK, 0, 0);
    swkbdSetButton(&keyboard, SWKBD_BUTTON_LEFT, "Cancel", false);
    swkbdSetButton(&keyboard, SWKBD_BUTTON_RIGHT, "Use folder", true);
    std::array<char, 804> path{};
    if (swkbdInputText(&keyboard, path.data(), path.size()) != SWKBD_BUTTON_RIGHT) return {};
    return path.data();
}

static std::filesystem::path PatchPathOnSD(const std::filesystem::path& selected) {
    const auto path = selected.generic_string();
    const bool absolute = path.compare(0, 6, "sdmc:/") == 0;
    if (path.empty() || path.find('\\') != std::string::npos ||
            path.find(':', absolute ? 6 : 0) != std::string::npos || (!absolute && selected.is_absolute()))
        throw std::runtime_error("A PIFF folder must be on the SD card.");
    return absolute ? selected : std::filesystem::path(APP_ROOT) / selected;
}

struct StartupPatchSelection {
    std::optional<std::filesystem::path> Root;
    int ExitStatus = 0;
};

static StartupPatchSelection StartupResourcePatches(int argc, char** argv) {
    namespace fs = std::filesystem;
    const fs::path inbox = fs::path(APP_ROOT) / "reference-patches-import";
    const auto activate = [&](const fs::path& importSource, const fs::path& overrideRoot) {
        const auto selection = odh_host::prepare_reference_patches(SAVE_ROOT, importSource, overrideRoot);
        std::printf("resource patches: %s\n", selection.diagnostic.c_str());
        return selection.root;
    };
    hidScanInput();
    const bool menu = (hidKeysHeld() & KEY_SELECT) != 0;
    bool failed = false;
    try {
        auto request = odh_host::reference_patch_arguments(argc, argv);
        if (!request.ImportSource.empty() || !request.OverrideRoot.empty())
            return {activate(request.ImportSource.empty() ? fs::path{} : PatchPathOnSD(request.ImportSource),
                             request.OverrideRoot.empty() ? fs::path{} : PatchPathOnSD(request.OverrideRoot))};
        if (!menu) return {activate({}, {})};
    } catch (const std::exception& exception) {
        std::fprintf(stderr, "%s\n", exception.what());
        failed = true;
    }

    Canvas top(400, 240);
    while (aptMainLoop()) {
        hidScanInput();
        const auto pressed = hidKeysDown();
        if (pressed & KEY_B) break;
        try {
            if (pressed & KEY_A) return {activate({}, {})};
            if (pressed & KEY_X) return {activate(inbox, {})};
            if (pressed & KEY_Y) {
                if (const auto path = ChoosePatchOverride()) return {activate({}, PatchPathOnSD(*path))};
            }
        } catch (const std::exception& exception) {
            std::fprintf(stderr, "%s\n", exception.what());
            failed = true;
        }
        top.Clear(RGBA(12, 24, 68));
        const auto white = RGBA(245, 248, 255);
        DrawTextCentered(top, FontId::Bold, {0, 23, 400, 28}, "Resource patches", white);
        DrawTextCentered(top, FontId::Small, {0, 68, 400, 18}, "A: Continue with the saved selection", white);
        DrawTextCentered(top, FontId::Small, {0, 92, 400, 18}, "X: Verify and import reference-patches-import", white);
        DrawTextCentered(top, FontId::Small, {0, 116, 400, 18}, "Y: Choose a PIFF folder for this launch", white);
        DrawTextCentered(top, FontId::Small, {0, 140, 400, 18}, "B: Close OpenDollhouse", white);
        if (failed)
            DrawTextCentered(top, FontId::Small, {0, 185, 400, 22}, "Could not load patches. See the session log.", white);
        BlitCanvas(top, GFX_TOP);
        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
    }
    return {std::nullopt, failed ? 1 : 0};
}

static int RunGame(bool isNew3DS, int argc, char** argv) {
    g_performance.Reset(NowMs());
    // The optional debug file enables detailed load steps; quiet performance logs are always active.
    bool logSteps = false;
    if (FILE* dbg = fopen("sdmc:/3ds/OpenDollhouse/debug", "r")) {
        fclose(dbg);
        logSteps = true;
    }
    printf("sims: %s 3DS, application memory %.1f MB (region API raw free %.1f MB), app heap %.1f MB, linear heap %.1f MB (free %.1f MB)\n",
           isNew3DS ? "New" : "Old", osGetMemRegionSize(MEMREGION_APPLICATION) / 1048576.0,
           osGetMemRegionFree(MEMREGION_APPLICATION) / 1048576.0, __ctru_heap_size / 1048576.0,
           __ctru_linear_heap_size / 1048576.0, linearSpaceFree() / 1048576.0);

    const bool thaiDictionary = simapp::front::LoadThaiLineBreakDictionary(
        "sdmc:/3ds/OpenDollhouse/thai-breaks.bin");
    std::printf("[ui] Thai word wrapping: %s\n", thaiDictionary ? "TLWG dictionary loaded" : "built-in ICU dictionary");
    const auto language = StartupLanguage();
    if (!language) {
        return 0;
    }

    const auto resourcePatches = StartupResourcePatches(argc, argv);
    if (!resourcePatches.Root) return resourcePatches.ExitStatus;

    auto hostApp = std::make_unique<App>();
    App* app = hostApp.get();
    App::Config cfg;
    cfg.HostFocusEvents = true;
    cfg.InitAudio = [](bool loading, int musicVolume) {
        simaudio::GameAudio::Config audio;
        audio.DataRoot = DATA_ROOT;
        audio.OutputRate = 32728;
        audio.MusicVolume = simapp::front::OriginalVolumeGain(musicVolume);
        simaudio::GameAudio::Get().Init(audio, std::make_unique<simaudio::NdspBackend>(), loading);
    };
    cfg.LanguageCode = *language;
    cfg.DataRoot = DATA_ROOT;
    cfg.SaveRoot = SAVE_ROOT;
    cfg.CacheDir = CACHE_DIR;
    cfg.ResourcePatchRoot = resourcePatches.Root->generic_string();
    cfg.ScrollBuffer = 64;      // 3 static layers x 464x304 x 8 bytes = 3.4 MB
    cfg.VMBudgetMs = 14.0;      // at most ~14 ms of SimAntics per frame; ultra speed degrades gracefully
    cfg.PortableFramePacing = true;
    cfg.PortableSimulationDebt = true;
    cfg.ThumbInterval = 2;      // touch-screen copy of the lot at half rate (saves ~1.5 M instructions/frame)
    cfg.NowMs = NowMs;
    g_recordLotOpenHistory = isNew3DS;
    cfg.LotOpenProbe = [](LotOpenPhase phase, int house, uint32_t detail) noexcept {
        odh::console::NoteLot(odh::console::CapturedLog(), phase, house, detail);
        if (g_recordLotOpenHistory) RecordLotOpen(phase, house, detail);
    };
    cfg.SaveProbe = [](int house, bool saved, std::string_view error) noexcept {
        odh::console::NotePlayerSave(odh::console::CapturedLog(), house, saved, error);
    };
    // TS1(sims): one timestamped line per loading step in log.txt with the memory left (App::InstallLoadHooks)
    cfg.LogSteps = logSteps;
    // FIX(sims) hardware pass: "app free" was osGetMemRegionFree(APPLICATION), which never changes after start-up
    // (__system_allocateHeaps commits the whole app heap before main: 46.3 MB on every line of the first log was the
    // part of the 178 MB that is in neither heap). Now: what malloc can still hand out = the heap's size minus what
    // the arena took from it, plus the free blocks inside the arena.
    cfg.MemInfo = []() {
        struct mallinfo mi = mallinfo();
        double heapFree = ((double)__ctru_heap_size - (double)mi.arena + (double)mi.fordblks) / 1048576.0;
        char buf[192];
        snprintf(buf, sizeof buf, "heap used %.1f MB (arena %.1f MB of %.1f), heap free %.1f MB, linear free %.1f MB",
                 mi.uordblks / 1048576.0, mi.arena / 1048576.0, __ctru_heap_size / 1048576.0, heapFree, linearSpaceFree() / 1048576.0);
        return std::string(buf);
    };
    app->Present = [app]() { PresentFrame(*app, true); };
    ReportPerformance(*app,"startup",true);
    bool initialized = false;
    try {
        initialized = app->Init(cfg);
        if (!initialized)
            odh::console::CapturedLog().Note(odh::console::SessionLog::Event::RuntimeError, -1, 0, "initialization failed");
    } catch (std::bad_alloc&) {
        odh::console::CapturedLog().Note(odh::console::SessionLog::Event::RuntimeError, -1, 1, "init out of memory");
        printf("init: out of memory\n");
        fflush(stdout);
    } catch (std::exception& e) {
        odh::console::CapturedLog().Note(odh::console::SessionLog::Event::RuntimeError, -1, 0, e.what());
        printf("init: %s\n", e.what());
        fflush(stdout);
    }

    AppInput in;
    double last = NowMs();
    bool wasTouching = false;
    u32 suppressedKeys = 0;
    bool wasActive = aptIsActive();
    bool failed = !initialized;
    while (!failed && aptMainLoop() && !app->QuitRequested) {
        const double poll=NowMs();
        auto& diagnostics=g_performance;
        if(diagnostics.LastPoll>0)diagnostics.MaxPollGap=std::max(diagnostics.MaxPollGap,poll-diagnostics.LastPoll);
        diagnostics.LastPoll=poll;++diagnostics.InputPolls;
        hidScanInput(); // also scans ir:rst on the New 3DS
        u32 down = hidKeysDown();
        u32 held = hidKeysHeld();
        const bool active = aptIsActive();
        const bool resumed = g_aptResumed.exchange(false, std::memory_order_relaxed);
        const bool lostCapture = resumed || active != wasActive;
        wasActive = active;
        // A press already held across APT may not start a new gesture or
        // deliver a release to the lot after the capture was cancelled.
        if (lostCapture) suppressedKeys |= held;
        suppressedKeys &= held;
        down &= ~suppressedKeys;
        held &= ~suppressedKeys;
        auto map = [](u32 k) {
            uint32_t r = 0;
            if (k & KEY_A) r |= BTN_A;
            if (k & KEY_B) r |= BTN_B;
            if (k & KEY_X) r |= BTN_X;
            if (k & KEY_Y) r |= BTN_Y;
            if (k & KEY_L) r |= BTN_L;
            if (k & KEY_R) r |= BTN_R;
            if (k & KEY_ZL) r |= BTN_ZL;
            if (k & KEY_ZR) r |= BTN_ZR;
            if (k & KEY_START) r |= BTN_START;
            if (k & KEY_SELECT) r |= BTN_SELECT;
            if (k & KEY_DUP) r |= BTN_UP;      // d-pad only (KEY_UP also includes the circle pad)
            if (k & KEY_DDOWN) r |= BTN_DOWN;
            if (k & KEY_DLEFT) r |= BTN_LEFT;
            if (k & KEY_DRIGHT) r |= BTN_RIGHT;
            return r;
        };
        in.Down = map(down);
        in.Held = map(held);
        circlePosition cp;
        hidCircleRead(&cp);
        in.CircleX = cp.dx / 156.0f;
        in.CircleY = cp.dy / 156.0f;
        in.CStickX = in.CStickY = 0;
        circlePosition cs{};
        if (isNew3DS) {
            hidCstickRead(&cs);
            in.CStickX = cs.dx / 156.0f;
            in.CStickY = cs.dy / 156.0f;
        }
        const bool touching = (held & KEY_TOUCH) != 0;
        if (touching) {
            touchPosition tp;
            hidTouchRead(&tp);
            in.TouchX = tp.px;
            in.TouchY = tp.py;
        }
        in.Touching = touching;
        in.TouchDown = touching && !wasTouching;
        in.TouchUp = !touching && wasTouching; // TouchX/Y keep the last position
        wasTouching = touching;
        if (!active || lostCapture) in = AppInput{};
        // The input packet retains the last touch coordinates across polls.
        // Cancellation applies only to the frame that lost capture.
        in.PointerCancelled = lostCapture;
        if(down & ~KEY_TOUCH)++diagnostics.ButtonPolls;
        if(in.TouchDown)++diagnostics.TouchDowns;
        if(in.TouchUp)++diagnostics.TouchUps;
        if(cp.dx||cp.dy)++diagnostics.CirclePolls;
        if(cs.dx||cs.dy)++diagnostics.CStickPolls;
        diagnostics.CircleX=cp.dx;diagnostics.CircleY=cp.dy;
        diagnostics.CStickX=cs.dx;diagnostics.CStickY=cs.dy;
        diagnostics.TouchX=in.TouchX;diagnostics.TouchY=in.TouchY;

        double now = NowMs();
        double dt = now - last;
        last = now;
        if (resumed) dt = 0; // APT suspended the process. Do not replay elapsed time.
        else if (dt > 250) dt = 250;
        app->SetHostFocused(active);
        const double frameBegin=NowMs();
        diagnostics.InApp=true;diagnostics.AppBegin=frameBegin;
        bool frameCompleted=false;
        try {
            app->Frame(in, dt);
            frameCompleted=true;
        } catch (std::bad_alloc&) {
            ++diagnostics.FrameErrors;
            odh::console::CapturedLog().Note(odh::console::SessionLog::Event::RuntimeError, -1, 1, "frame out of memory");
            printf("frame: out of memory\n");
            fflush(stdout);
        } catch (std::exception& e) {
            ++diagnostics.FrameErrors;
            odh::console::CapturedLog().Note(odh::console::SessionLog::Event::RuntimeError, -1, 0, e.what());
            printf("frame: %s\n", e.what());
            fflush(stdout);
        }
        diagnostics.InApp=false;
        if (!app->Log.empty()) {
            odh::console::CapturedLog().Append(app->Log.data(), app->Log.size());
            app->Log.clear();
        }
        if (!frameCompleted) { failed = true; break; }
        const double frameMs=NowMs()-frameBegin;
        diagnostics.Window.Frame(frameMs,frameMs,app->Stats.Vm,
            app->Stats.World,app->Stats.Ui,
            static_cast<uint64_t>(std::max(app->Stats.Updates,0)));
        PresentFrame(*app, false, true);
        if (active && !app->QuitRequested)
            odh::console::RecoverAfterFrame(odh::console::CapturedLog(), static_cast<uint64_t>(NowMs()));
    }
    ReportPerformance(*app,"shutdown",true);
    return failed ? 1 : 0;
}

int main(int argc, char** argv) {
    osSetSpeedupEnable(true); // New 3DS: 804 MHz + L2 cache (no effect on the old 3DS)
    gfxInit(GSP_BGR8_OES, GSP_BGR8_OES, false);
    gfxSet3D(false);
    bool isNew3DS = false;
    APT_CheckNew3DS(&isNew3DS);
    aptHook(&g_aptCookie, OnAptEvent, nullptr);
    // New 3DS ZL/ZR/C-stick: libctru's hidInit starts ir:rst itself and merges ZL/ZR into hidKeysHeld()

    sdhook::Install(); // TS1(sims) hardware pass: SD operations counted + timed for log.txt
    mkdir(APP_ROOT, 0777);
    mkdir(SAVE_ROOT, 0777);
    mkdir(CACHE_DIR, 0777);
    CaptureSessionLog();
    odh::console::CapturedLog().StartRecovery(CACHE_DIR);
    int status = 1;
    try {
        status = RunGame(isNew3DS, argc, argv);
    } catch (const std::bad_alloc&) {
        odh::console::CapturedLog().Note(odh::console::SessionLog::Event::RuntimeError, -1, 1, "out of memory");
        std::fprintf(stderr, "3DS: out of memory\n");
    } catch (const std::exception& error) {
        odh::console::CapturedLog().Note(odh::console::SessionLog::Event::RuntimeError, -1, 0, error.what());
        std::fprintf(stderr, "3DS: %s\n", error.what());
    }
    simaudio::GameAudio::Get().Shutdown();
    FSO::Files::FilePool::CloseAll();
    ExportSessionLog();
    aptUnhook(&g_aptCookie);
    gfxExit();
    return status;
}
