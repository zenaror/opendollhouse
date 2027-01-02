/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. See https://mozilla.org/MPL/2.0/. */
#include "VitaHost.h"
#include "files/VitaStageBuffer.h"
#include "VitaDisplayClock.h"
#include "VitaRawSpriteComposer.h"
#include "VitaEditPanel.h"
#include "VitaPowerProfile.h"
#include "world/utils/PortableRasterRows.h"
#include "VitaLotSpritePrefetch.h"
#include <psp2/display.h>
#include <SDL.h>
#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include "app/App.h"
#include "app/WorldPicking.h"
#include "app/buy/UICatalog.h"
#include "content/ContentManager.h"
#include "files/FilePool.h"
#include "world/World.h"
#include "world/PortableScene.h"
#include "common/VitaLotTrace.h"
#include "vitaboy/content/TS1AvatarProvider.h"
#include "common/VitaAutonomyTrace.h"
#include "simantics/primitives/VMFindBestObjectForFunction.h"
#include "common/VitaHudTrace.h"
#include "common/VitaReplayFloorTrace.h"
#include "common/VitaRouteTrace.h"
#include "common/TS1RoutePolicy.h"
#include <psp2/power.h>
#if defined(ODH_VITA_VITAGL)
#include <vitaGL.h>
#include "VitaGpuPresenter.h"
#include "VitaFrameWorker.h"
#include "VitaLargeAllocations.h"
#include "VitaLotProducer.h"
#include "VitaObjectReadAhead.h"
#include "VitaInteractionResources.h"
#include "world/utils/PortableTerrainWork.h"
#include "world/utils/PortableCameraWork.h"
#include "VitaPosePool.h"
#include "VitaHudFrame.h"
#include "app/ui/PortableHudDrawList.h"
#include "VitaThreadScheduling.h"
#endif
#include "common/TS1/TS1PersonBirth.h"
#include "app/front/FrontEnd.h"
#include "app/front/LotSave.h"
#include "app/front/FrontAudio.h"
#include "audio/GameAudio.h"
#include "core/png.h"
#include "SdlAudio.h"
#include "InputSequence.h"
#include "SdlCanvasUpload.h"
#include "SdlNeighborhoodAtlas.h"
#include "VitaStudioFrameLog.h"
#include "VitaCadenceLedger.h"
#include "common/VitaAvatarScan.h"
#include "VitaBatchLedger.h"
#include "VitaBenchmarkClock.h"
#include "VitaBenchmarkScenario.h"
#include <ctime>
#include "common/VitaMemoryTrace.h"
#include "content/Audio.h"
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "simantics/engine/VMThread.h"
#include "common/TS1TickPolicy.h"
#include "common/TS1AnimationBindingPolicy.h"
#include "common/TS1ModelPosePolicy.h"
#include "simantics/engine/VMTS1Travel.h"
#include "common/VitaVmMetadataTrace.h"
#include "common/VitaNeighborWalk.h"
#include "common/VitaSpriteWindowTrace.h"
#include "SdlConsoleKeyboard.h"
#include "SdlPortableLanguage.h"
#include "app/HandheldLanguage.h"
#include "SdlPortableInput.h"
#include "SdlCanvasWindow.h"
#define ODH_PORTABLE_DIAGNOSTICS 1
#include "ConsoleDiagnostics.h"
#include <malloc.h>
#include "files/FilePool.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/SIMI.h"
#include "files/formats/iff/chunks/VitaSpriteRuns.h"
#include "platform/common/SessionLogHooks.h"
#include "platform/common/NewlibSessionLog.h"
#include <psp2/appmgr.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include "DevBridge.h"
#include "StdioCapture.h"
#include "app/buy/UIObjectHolder.h"
#include "app/front/ThaiLineBreaks.h"
#include "DesktopHotkeys.h"
#include "SdlLanguageKeys.h"
#include "SdlOriginalCursor.h"
#include "language_picker.hpp"
#include "odh/profile_startup.hpp"
#include "reference_patch_setup.hpp"
#include "odh/host_filesystem.hpp"
#include "../console/DevicePaths.h"
#include <unistd.h>

namespace {
namespace fs = std::filesystem;

struct Options {
    fs::path data, saves, cache, screenshot, patches, importPatches;
    int width = 800, height = 600, frames = 0;
    uint8_t language = 1;
    bool skipIntro = false, silent = false;
    bool languageExplicit = false, chooseLanguage = false;
};

void Usage() {
    std::puts("OpenDollhouse — native PS Vita application\n"
        "Usage: opendollhouse [options]\n\n"
        "  --data-root DIR    Installed game data directory override\n"
        "  --save-root DIR    Writable saves override (default: user profile)\n"
        "  --cache-dir DIR    Writable cache override (default: user profile)\n"
        "  --resource-patches DIR  TS1 patches override for this run (read source)\n"
        "  --import-reference-patches DIR  Copy and select your four reference PIFF files\n"
        "  --width N         Canvas width, at least 800 (default 800)\n"
        "  --height N        Canvas height, at least 600 (default 600)\n"
        "  --language CODE   TS1 code 1..20 or locale tag (for example en-US, pt-BR)\n"
        "  --choose-language Show the startup language picker on supported hosts\n"
        "  --silent          Disable audio output\n"
        "  --skip-intro      Skip the introduction\n"
        "  --frames N        Diagnostic: exit after N frames without saving\n"
        "  --screenshot PNG  Diagnostic: save the single PC canvas on exit\n"
        "  --help            Show this help without opening a window\n\n"
        "Saves, cache and data directories must not overlap.");
}

int Integer(const std::string& value, int low, int high) {
    size_t used = 0;
    int result = 0;
    try { result = std::stoi(value, &used); }
    catch (...) { throw std::runtime_error("Invalid number: " + value); }
    if (used != value.size() || result < low || result > high)
        throw std::runtime_error("Number out of range: " + value);
    return result;
}

Options Parse(int argc, char** argv) {
    Options result;
    for (int i = 1; i < argc; ++i) {
        const std::string key = argv[i];
        auto value = [&]() -> std::string {
            if (++i >= argc || !argv[i][0]) throw std::runtime_error("Missing value for " + key);
            return argv[i];
        };
        if (key == "--data-root") result.data = value();
        else if (key == "--save-root") result.saves = value();
        else if (key == "--cache-dir") result.cache = value();
        else if (key == "--resource-patches") result.patches = value();
        else if (key == "--import-reference-patches") result.importPatches = value();
        else if (key == "--language") {
            const auto code = value();
            const auto parsed=odh_host::parse_game_language(code);
            if(!parsed)throw std::runtime_error("Unsupported language code: "+code);
            result.language=*parsed;result.languageExplicit=true;
        }
        else if (key == "--width") result.width = Integer(value(), 800, 3840);
        else if (key == "--height") result.height = Integer(value(), 600, 2160);
        else if (key == "--frames") result.frames = Integer(value(), 1, 10000000);
        else if (key == "--screenshot") result.screenshot = value();
        else if (key == "--skip-intro") result.skipIntro = true;
        else if (key == "--choose-language") result.chooseLanguage = true;
        else if (key == "--silent") result.silent = true;
        else throw std::runtime_error("Unknown option: " + key);
    }
    if (result.data.empty() || result.saves.empty() || result.cache.empty())
        throw std::runtime_error("--data-root, --save-root and --cache-dir are required; use --help.");
    return result;
}

void Prepare(Options& o) {
    const std::string mount = "ux0";
    o.data = odh::console::DevicePath(o.data.generic_string(), mount);
    o.saves = odh::console::DevicePath(o.saves.generic_string(), mount);
    o.cache = odh::console::DevicePath(o.cache.generic_string(), mount);
    if (!o.patches.empty()) o.patches = odh::console::DevicePath(o.patches.generic_string(), mount);
    if (!o.importPatches.empty()) o.importPatches = odh::console::DevicePath(o.importPatches.generic_string(), mount);
    if (!o.patches.empty() && !fs::is_directory(o.patches))
        throw std::runtime_error("The resource patch directory is not available: " + o.patches.string());
    if (!fs::is_directory(o.data / "GameData"))
        throw std::runtime_error("The data directory does not contain GameData: " + o.data.string());
    const fs::path roots[] = {o.data, o.saves, o.cache};
    for (int i = 0; i < 3; ++i)
        for (int j = i + 1; j < 3; ++j)
            if (odh::hostfs::contains_path(roots[i], roots[j]) || odh::hostfs::contains_path(roots[j], roots[i]))
                throw std::runtime_error("Data, save and cache directories must be separate and must not contain one another.");
    if (!o.screenshot.empty()) {
        o.screenshot = odh::console::DevicePath(o.screenshot.generic_string(), mount);
        if (odh::hostfs::contains_path(o.data, o.screenshot) || odh::hostfs::contains_path(o.saves, o.screenshot))
            throw std::runtime_error("Diagnostic screenshots must be outside game data and saves.");
    }
    odh_host::validate_reference_patch_source(o.saves,o.importPatches);
    odh_host::validate_reference_patch_source(o.cache,o.importPatches);
    if (!o.screenshot.empty()) odh_host::validate_reference_patch_source(o.screenshot,o.importPatches);
    odh::console::EnsureDeviceDirectory(o.saves.generic_string());
    odh::console::EnsureDeviceDirectory(o.cache.generic_string());
}

std::string SessionLogPath;

odh::console::SessionLog* ActiveSessionLog() noexcept {
#if defined(ODH_VITA_PSP2_TOOLING)
    return nullptr;
#else
    return &odh::console::CapturedLog();
#endif
}

void OpenSessionLog(const fs::path& path, const fs::path& fallback = {}) {
    SessionLogPath = path.string();
    odh::vita::CaptureStdio();
#if defined(ODH_VITA_BRIDGE_DIAGNOSTICS)
    std::printf("[vita-bridge] title_id=ODH000001 profile=diagnostics\n");
#endif
    auto& log = *ActiveSessionLog();
    if (!log.StartRecovery(path.parent_path().string()) && !fallback.empty() && fallback != path) {
        SessionLogPath = fallback.string();
        log.StartRecovery(fallback.parent_path().string());
    }
}

void ExportSessionLog() {
    if (SessionLogPath.empty() || !ActiveSessionLog()) return;
    // Run has returned, including teardown of App, SDL and the audio callback.
    FSO::Files::FilePool::CloseAll();
    std::fflush(stdout);
    std::fflush(stderr);
    std::string error;
    if (!odh::console::CapturedLog().Export(SessionLogPath, &error)) {
        sceClibPrintf("OpenDollhouse: %s\n", error.c_str());
    }
    SessionLogPath.clear();
}

double NowMs() {
    return SDL_GetPerformanceCounter() * 1000.0 / SDL_GetPerformanceFrequency();
}

uint32_t Button(SDL_Keycode key) {
    using namespace simapp;
    switch (key) {
    case SDLK_RETURN: return BTN_A;
    case SDLK_ESCAPE: return BTN_B;
    case SDLK_F5: return BTN_START;
    case SDLK_COMMA: return BTN_L;
    case SDLK_PERIOD: return BTN_R;
    case SDLK_PAGEUP: return BTN_ZR;
    case SDLK_PAGEDOWN: return BTN_ZL;
    default: return 0;
    }
}


struct SdlLifetime { ~SdlLifetime() { SDL_Quit(); } };
struct AudioLifetime { ~AudioLifetime() { simaudio::GameAudio::Get().Shutdown(); } };

constexpr const char* ConsolePerfTag="vita-perf";
// Allocator free blocks are separate from the platform's process or kernel
// memory measurements; report those domains independently.
void ConsoleMemoryText(char* buffer, size_t size) {
    const auto heap = mallinfo();
    SceKernelFreeMemorySizeInfo freeMemory{};
    freeMemory.size = sizeof(freeMemory);
    const int result = sceKernelGetFreeMemorySize(&freeMemory);
    std::snprintf(buffer, size,
        "heap_used=%llu heap_arena=%llu heap_free_blocks=%llu os_user_free=%d cdram_free=%d phycont_free=%d mem_status=%d heap_top=%llu heap_free_chunks=%llu",
        static_cast<unsigned long long>(heap.uordblks), static_cast<unsigned long long>(heap.arena),
        static_cast<unsigned long long>(heap.fordblks), result < 0 ? -1 : freeMemory.size_user,
        result < 0 ? -1 : freeMemory.size_cdram, result < 0 ? -1 : freeMemory.size_phycont, result,
        static_cast<unsigned long long>(heap.keepcost), static_cast<unsigned long long>(heap.ordblks));
}
std::string ConsoleMemoryInfo() { char buffer[384]; ConsoleMemoryText(buffer, sizeof(buffer)); return buffer; }
#if defined(ODH_VITA_VITAGL)
void ConsoleGpuMemoryCensus(double now) {
    const auto total = [](vglMemType type) { return static_cast<unsigned long>(vglMemTotal(type)); };
    const auto free = [](vglMemType type) { return static_cast<unsigned long>(vglMemFree(type)); };
    std::printf("[vita-native-gpu-memory-census] at_ms=%.3f vram_total=%lu vram_free=%lu "
        "ram_total=%lu ram_free=%lu phycont_total=%lu phycont_free=%lu "
        "budget_total=%lu budget_free=%lu heap_total=%lu heap_free=%lu\n", now,
        total(VGL_MEM_VRAM), free(VGL_MEM_VRAM), total(VGL_MEM_RAM), free(VGL_MEM_RAM),
        total(VGL_MEM_PHYCONT), free(VGL_MEM_PHYCONT), total(VGL_MEM_BUDGET), free(VGL_MEM_BUDGET),
        total(VGL_MEM_EXTERNAL), free(VGL_MEM_EXTERNAL));
}
#endif
void ConsoleStage(const char* stage) {
    char memory[384]; ConsoleMemoryText(memory, sizeof(memory));
    std::printf("[%s] ms=%.1f stage=%s %s\n", ConsolePerfTag, NowMs(), stage, memory);
    std::fflush(stdout);
}

bool LoadStartupThaiDictionary() {
    using namespace simapp::front;
    return LoadThaiLineBreakDictionary("ux0:/data/OpenDollhouse/thai-breaks.bin") ||
           LoadThaiLineBreakDictionary("app0:/thai-breaks.bin");
}

int Run(Options options) {
    Prepare(options);
#if defined(ODH_VITA_PACKAGED_FEATURE_PROFILE)
    static constexpr std::string_view packageFeatures[] = {
#include "VitaPackagedFeatures.inc"
    };
    const auto localMarkerEnabled = [](const char*, std::error_code&) { return false; };
#else
    const auto localMarkerEnabled = [&](const char* feature, std::error_code& error) {
        return fs::is_regular_file(options.saves / feature, error);
    };
#endif
    const auto featureEnabled = [&](const char* feature,std::error_code& error) {
#if defined(ODH_VITA_PACKAGED_FEATURE_PROFILE)
        return std::find(std::begin(packageFeatures), std::end(packageFeatures), feature) !=
            std::end(packageFeatures) &&
            !fs::is_regular_file(options.saves / (std::string(feature) + ".disabled"), error);
#else
        return localMarkerEnabled(feature, error);
#endif
    };
#if defined(ODH_VITA_PSP2_TOOLING)
    std::puts("[vita-stdio] sink=psp2-tooling");
    std::fflush(stdout);
#else
    fs::path logDirectory = options.cache;
    // Choose one sink at startup for the recovery, archive and final reports.
    const fs::path bridgeLogs = "ux0:/data/PluginDevVita/OpenDollhouse";
    const auto roots = {options.data, options.saves, options.cache};
    const bool separate = std::none_of(roots.begin(), roots.end(), [&](const auto& root) {
        return odh::hostfs::contains_path(root, bridgeLogs) || odh::hostfs::contains_path(bridgeLogs, root);
    });
#if defined(ODH_VITA_BRIDGE_DIAGNOSTICS)
    const bool useBridge = true;
#else
    const bool useBridge = separate && odh::vita::DevBridgeActive();
#endif
    if (useBridge && separate) {
        try {
            odh::console::EnsureDeviceDirectory(bridgeLogs.generic_string());
            logDirectory = bridgeLogs;
        } catch (const std::runtime_error&) {
            // An unavailable development directory must not prevent launch.
        }
    }
    const auto bridgeLog = bridgeLogs / "opendollhouse-session.log";
    OpenSessionLog(logDirectory / bridgeLog.filename(), options.cache / bridgeLog.filename());
    std::printf("[vita-bridge] title_id=ODH000001 log_destination=%s\n",
                SessionLogPath == bridgeLog.string() ? "bridge" : "cache");
#endif
#if defined(ODH_VITA_PACKAGED_FEATURE_PROFILE)
    std::printf("[vita-feature-profile] bundled=%u\n",unsigned(std::size(packageFeatures)));
#endif
    std::error_code powerError;
    odh::vita::PowerProfile power(localMarkerEnabled("vita-native-adaptive-clocks", powerError),NowMs());
#if defined(ODH_VITA_VITAGL)
    std::error_code memoryError;
    if (featureEnabled("vita-native-large-region", memoryError))
        odh::vita::EnableLargeAllocations();
#endif
    ConsoleStage("startup");
    const auto preparePatches = [&](const fs::path& importSource) {
        const auto selection = odh_host::prepare_reference_patches(options.saves, importSource, options.patches);
        options.patches = selection.root;
        std::printf("resource patches: %s\n", selection.diagnostic.c_str());
    };
    std::printf("\nOpenDollhouse Vita: logical canvas %dx%d\n", options.width, options.height);
    SDL_SetMainReady();
    constexpr auto portableProfile=odh::desktop::PortableInputProfile::Vita;
    constexpr bool portableEnabled=portableProfile!=odh::desktop::PortableInputProfile::Disabled;
    odh::desktop::SdlPortableInput::Configure(portableProfile);
    const auto controllerFlags=portableEnabled?(SDL_INIT_JOYSTICK|SDL_INIT_GAMECONTROLLER):0u;
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_EVENTS | controllerFlags) != 0)
        throw std::runtime_error(std::string("SDL initialization failed: ") + SDL_GetError());
    SdlLifetime sdlLifetime;
    std::printf("[ui] Thai word wrapping: %s\n",
        LoadStartupThaiDictionary() ? "TLWG dictionary loaded" : "built-in ICU dictionary");
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    const SDL_Point* fixedDisplay=nullptr;
    SDL_Point physicalSize{};
    SDL_DisplayMode displayMode{};
    if(SDL_GetCurrentDisplayMode(0,&displayMode)!=0||displayMode.w<=0||displayMode.h<=0)
        throw std::runtime_error(std::string("Cannot query Vita display: ")+SDL_GetError());
    physicalSize={displayMode.w,displayMode.h};fixedDisplay=&physicalSize;
#if defined(ODH_VITA_VITAGL)
    std::error_code glMarkerError;
    const bool requestGpuWorld = featureEnabled("vita-world-gpu", glMarkerError);
    bool requestGpuWorkerPlan = localMarkerEnabled("vita-gpu-worker-plan", glMarkerError);
    const bool requestGpuOverlap = featureEnabled("portable-frame-overlap", glMarkerError);
    const bool requestGpuScheduling = localMarkerEnabled("portable-frame-scheduling", glMarkerError);
    const bool requestGpuSemaphore = requestGpuScheduling ||
        localMarkerEnabled("portable-frame-sema", glMarkerError);
    const bool requestGpuBufferSwap = localMarkerEnabled("portable-frame-buffer-swap", glMarkerError);
    // Native Life owns the game producer independently of the presenter.
    // The scene mailbox is one dependency of that profile: the presenter
    // must be able to test readiness without waiting for the composer.
    const bool requestContinuousLife=featureEnabled("vita-native-continuous-life", glMarkerError);
    const bool requestContinuousScene=requestContinuousLife &&
        featureEnabled("vita-native-continuous-scene", glMarkerError);
    const bool requestSimThread = requestContinuousScene &&
        featureEnabled("vita-native-sim-thread", glMarkerError);
    const bool requestSimBeforeSwap = requestSimThread &&
        featureEnabled("vita-native-sim-before-swap", glMarkerError);
    const bool requestPreparedRelease = requestSimBeforeSwap &&
        featureEnabled("vita-native-plan-ready-release", glMarkerError);
    bool continuousSceneUnavailable=false;
    const bool requestSceneMailbox=requestContinuousLife ||
        featureEnabled("vita-native-scene-mailbox", glMarkerError);
    const bool requestNonblockingScene=requestSceneMailbox &&
        localMarkerEnabled("vita-native-nonblocking-scene", glMarkerError);
    const bool requestImageLifetime=featureEnabled("vita-native-image-lifetime", glMarkerError);
    const bool requestOwnedObjectGroups=featureEnabled("vita-native-owned-object-groups", glMarkerError);
    const bool requestHudPackets=localMarkerEnabled("vita-native-hud-packets", glMarkerError);
    const bool requestHudCells = featureEnabled("vita-native-hud-cells", glMarkerError);
    const bool requestNativeHudList=featureEnabled("vita-native-hud-draw-list", glMarkerError);
    const bool requestHudCoverage = featureEnabled("vita-native-hud-coverage", glMarkerError);
    const bool requestNarrowHudCoverage=featureEnabled("vita-native-hud-narrow-coverage", glMarkerError);
    const bool requestDeferredHudCapture=requestHudCells &&
        localMarkerEnabled("vita-native-deferred-hud-capture", glMarkerError);
    const bool requestNativeSimulation = localMarkerEnabled("vita-native-simulation-stage", glMarkerError);
    const bool pipelineTrace = localMarkerEnabled("vita-pipeline-trace", glMarkerError);
    const bool useVitaGL = requestGpuWorld ||
        featureEnabled("vita-render-vitagl", glMarkerError);
    if (useVitaGL) vglSetCircularPoolSize(12u * 1024 * 1024);
    const char* wantedRenderer = useVitaGL ? "opengles2" : "VITA gxm";
    int vitaRendererIndex = -1;
    for (int i=0; i<SDL_GetNumRenderDrivers(); ++i) {
        SDL_RendererInfo info{};
        if (SDL_GetRenderDriverInfo(i,&info)==0 && std::string_view(info.name)==wantedRenderer) {
            vitaRendererIndex=i;
            break;
        }
    }
    if(vitaRendererIndex<0)throw std::runtime_error(std::string("Vita renderer unavailable: ")+wantedRenderer);
#endif
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        odh::desktop::CreateCanvasWindow(options.width,options.height,fixedDisplay),SDL_DestroyWindow);
    if (!window) throw std::runtime_error(std::string("Cannot create window: ") + SDL_GetError());
    const auto createRenderer = [&] {
#if defined(ODH_VITA_VITAGL)
        return SDL_CreateRenderer(window.get(),vitaRendererIndex,SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
#else
        auto* result = SDL_CreateRenderer(window.get(), -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        return result ? result : SDL_CreateRenderer(window.get(), -1, SDL_RENDERER_SOFTWARE);
#endif
    };
#if defined(ODH_VITA_BRIDGE_DIAGNOSTICS)
    ConsoleStage("renderer-create-begin");
#endif
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer(createRenderer(), SDL_DestroyRenderer);
    if (!renderer) throw std::runtime_error(std::string("Cannot create renderer: ") + SDL_GetError());
#if defined(ODH_VITA_BRIDGE_DIAGNOSTICS)
    ConsoleStage("renderer-create-end");
#endif
    // The Vita owns presentation timing. Keep SDL's swap synchronized, as
    // the reference Vita renderer does, and use the display's refresh count
    // to choose the hand-over. Loading has no gameplay deadline.
    std::error_code displayPacingError;
    const bool nativePacing = featureEnabled("portable-frame-vblank", displayPacingError);
    const bool readyPacing = nativePacing &&
        featureEnabled("vita-native-ready-pacer", displayPacingError);
    const bool ownerReadyLatch = readyPacing &&
        localMarkerEnabled("vita-native-owner-ready-latch", displayPacingError);
    const bool displayedHover = featureEnabled("vita-native-displayed-hover", displayPacingError);
    // Prepare() already normalizes the roots and checks that they are disjoint.
    // On the regular build, paired-run controls belong to the tooling tree.
    const fs::path toolingRoot("ux0:/data/PluginDevVita");
    const bool privateMeasurement = odh::hostfs::contains_path(toolingRoot,options.saves) &&
        odh::hostfs::contains_path(toolingRoot,options.cache);
#if defined(ODH_VITA_R2_PREVIEW)
    // Only explicit private profiles can opt into the R2 observations.
    const auto probeMarker = [&](const char* name, std::error_code& error) {
        return options.saves != "ux0:/data/OpenDollhouse/saves" &&
               options.cache != "ux0:/data/OpenDollhouse/cache" &&
               fs::is_regular_file(options.saves / name, error);
    };
#elif defined(ODH_VITA_PSP2_TOOLING)
    const auto& probeMarker = localMarkerEnabled;
#else
    const auto probeMarker = [&](const char* name,std::error_code& error) {
        return privateMeasurement && fs::is_regular_file(options.saves / name,error);
    };
#endif
    const bool bufferRecovery = privateMeasurement && ActiveSessionLog() &&
        probeMarker("vita-native-buffered-recovery", displayPacingError);
    // Only execution paths can be bundled. Fixture inputs and telemetry
    // continue to require explicit markers under the private tooling roots.
    const auto executionFeature = [&](const char* name, std::error_code& error) {
#if defined(ODH_VITA_PACKAGED_FEATURE_PROFILE)
        if (featureEnabled(name, error)) return true;
#endif
        return privateMeasurement && probeMarker(name, error);
    };
#if defined(ODH_VITA_VITAGL)
    const bool keepOwnerOnZoomRelease = requestContinuousLife && privateMeasurement &&
        probeMarker("vita-native-zoom-release", displayPacingError);
    const bool keepOwnerOnLiveRelease = requestContinuousLife && privateMeasurement &&
        probeMarker("vita-native-live-release", displayPacingError);
    const bool ignoreNeutralStickEvents = requestContinuousLife &&
        executionFeature("vita-native-ignore-neutral-stick-events", displayPacingError);
    const bool requestPlanDeadline = readyPacing &&
        executionFeature("vita-native-scene-deadline",displayPacingError);
    const bool requestOwnedCamera = requestContinuousLife &&
        executionFeature("vita-native-owner-camera", displayPacingError);
    const bool requestCameraOverlap = requestOwnedCamera && requestPlanDeadline &&
        executionFeature("vita-native-camera-overlap",displayPacingError);
    const bool requestIdleOverlap = privateMeasurement && requestCameraOverlap &&
        probeMarker("vita-native-idle-overlap",displayPacingError);
#endif
#if defined(ODH_VITA_VITAGL)
    const bool requestResumeOnFinish = requestPreparedRelease &&
        executionFeature("vita-native-release-on-finish", displayPacingError);
#endif
    const bool benchmarkFixture = probeMarker("vita-native-benchmark-fixture", displayPacingError);
    const bool benchmarkNaturalCamera = benchmarkFixture &&
        probeMarker("vita-native-load-natural-camera", displayPacingError);
    const bool benchmarkAuthoredClock = benchmarkFixture && privateMeasurement &&
        probeMarker("vita-native-benchmark-authored-clock", displayPacingError);
    std::atomic_bool benchmarkCentered{false};
    int benchmarkLeadTicks=0;
    int64_t benchmarkSeedTick=-1;
    bool benchmarkCameraPrepared=false;
    double benchmarkClockAt=-1000;
#if defined(ODH_VITA_VITAGL) && (defined(ODH_VITA_PSP2_TOOLING) || defined(ODH_VITA_R2_PREVIEW))
    double gpuCensusAt=-5000;
    double largeRegionReportAt=-10000;
#endif
    int benchmarkHouse=85, benchmarkRotation=1, benchmarkZoom=2;
    int benchmarkWalls=-1;
    float benchmarkX=41.269f, benchmarkY=22.732f;
    std::optional<uint32_t> benchmarkLotSeed;
    // The old marker by itself keeps the already validated Studio85 fixture.
    // The optional companion file selects another private comparison lot.
    if(benchmarkFixture) {
        const auto scenario=options.saves/"vita-native-benchmark-scenario.txt";
        if(fs::is_regular_file(scenario,displayPacingError)) {
            auto* file=std::fopen(scenario.string().c_str(),"r");
            const auto settings=odh::vita::ReadBenchmarkScenario(file,benchmarkNaturalCamera,privateMeasurement);
            if(file)std::fclose(file);
            if(!settings)throw std::runtime_error("Invalid private Vita benchmark scenario");
            benchmarkHouse=settings->House;
            benchmarkX=settings->X;
            benchmarkY=settings->Y;
            benchmarkRotation=settings->Rotation;
            benchmarkZoom=settings->Zoom;
            benchmarkLotSeed=uint32_t(settings->Seed);
            benchmarkLeadTicks=settings->LeadTicks;
            benchmarkWalls=settings->Walls;
            std::printf("[vita-benchmark-scenario] house=%d x=%.6f y=%.6f rotation=%d zoom=%d seed=%u walls=%d\n",
                benchmarkHouse,benchmarkX,benchmarkY,benchmarkRotation,benchmarkZoom,settings->Seed,benchmarkWalls);
        }
#if !defined(ODH_VITA_PSP2_TOOLING) && !defined(ODH_VITA_R2_PREVIEW)
        if (!benchmarkLotSeed)
            throw std::runtime_error("The private Vita benchmark requires an explicit scenario");
#endif
        if (benchmarkAuthoredClock && (!benchmarkLotSeed || benchmarkNaturalCamera))
            throw std::runtime_error("The authored clock requires a private paired scenario");
    }

    odh::vita::DisplayClock displayClock;
    using PresentationScene = simapp::FramePresentation::Scene;
    auto previousScene = PresentationScene::Other;
    int previousHouse = -1, previousArea = -1;
    double lastSwap = 0;
    unsigned displayRefreshes=0,displayTarget=0;
    simapp::FramePresentation lastSubmittedScene;
    int64_t lastSubmittedTick=-1;
    int lastSubmittedSpeed=-1;
    struct WaitMeasurements {
        uint64_t VblankCalls=0,SceneEpisodes=0,SceneRepeats=0,SceneBlockingCalls=0,OwnerBlockingCalls=0;
        double VblankMs=0,SceneMs=0,SceneBlockingMs=0,OwnerBlockingMs=0,LifeMs=0;
    } waitsMeasured;
#if defined(ODH_VITA_VITAGL)
    std::unique_ptr<odh::vita::GpuPresenter> gpuPresenter;
    std::unique_ptr<odh::vita::FrameWorker> frameWorker;
    // Scene capture and VM batches use the same permanent game owner. The
    // simulation stage borrows that worker, so App and its thread-local
    // caches never move between two game threads.
    odh::vita::FrameWorker* simWorker=nullptr;
    bool vitaSchedulingActive=false;
#endif
    odh::vita::CadenceLedger cadenceLedger;
    odh::vita::BatchLedger batchLedger;
    using CadenceSource=odh::vita::CadenceLedger::Source;
    struct {
        double LoadingShown=0,LoadingEnded=0,InputReady=0,InputDelivered=0,InputCompleted=0;
        double ProbePress=0;
        bool ResponseShown=false, ProbeShown=false;
    } loadingProbe;
#if defined(ODH_VITA_R2_PREVIEW)
    const bool recordPresentations=benchmarkFixture && probeMarker("vita-native-cadence-ledger",displayPacingError);
    const bool bufferCadence=false;
#elif defined(ODH_VITA_PSP2_TOOLING)
    const bool recordPresentations=probeMarker("vita-native-cadence-ledger",displayPacingError);
    const bool bufferCadence=false;
#else
    const bool recordPresentations=probeMarker("vita-native-cadence-ledger",displayPacingError) ||
        localMarkerEnabled("vita-native-cadence-ledger",displayPacingError);
    const bool bufferCadence=privateMeasurement;
#endif
    const bool requestMotionCapture=recordPresentations && benchmarkFixture && privateMeasurement &&
        benchmarkHouse==69 && probeMarker("vita-native-benchmark-residential-motion",displayPacingError);
    if (recordPresentations && !cadenceLedger.Start((options.cache/"vita-native-cadence.csv").string(),
                                                    bufferCadence,requestMotionCapture)) {
        if (benchmarkFixture) throw std::runtime_error("Cannot start the private Vita presentation ledger");
        std::fprintf(stderr,"[vita-native-cadence] cannot start ledger\n");
    }
    const bool recordCamera=requestMotionCapture && cadenceLedger.Active();
    FSO::LotView::PortableSceneCollector::RecordCamera=recordCamera;
    // Single publication by the VM owner, read after acquiring motionSeedTick.
    unsigned long long motionSeed=0, motionSimSeed=0;
    std::atomic<int64_t> motionSeedTick{-1};
    uint64_t motionStartUs=0;
#if defined(ODH_VITA_VITAGL)
    // Private camera diagnosis uses the existing owner timings independently
    // of the legacy opcode/studio switches. No writes while Life is running.
    odh::vita::VitaStudioFrameLog cameraPhaseLog;
    const bool cameraPhases=requestMotionCapture && requestOwnedCamera &&
        probeMarker("vita-pipeline-trace",displayPacingError) &&
        cameraPhaseLog.Start((options.cache/"vita-native-camera-phases.log").string());
    if (cameraPhases)
        sceClibPrintf("[vita-camera-phases] armed house=%d windows_ms=6000-10000,16000-20000\n",benchmarkHouse);
#endif
    unsigned motionSyncCount=0;
    uint64_t visiblePublication=0;
#if defined(ODH_VITA_R2_PREVIEW)
    double firstLifeMs=0;
    bool benchmarkComplete=false;
#endif
    const auto recordCadence=[&](const simapp::FramePresentation& scene,int64_t tick,CadenceSource source,int simSpeed) {
        if(!cadenceLedger.Active())return;
#if defined(ODH_VITA_R2_PREVIEW)
        if (benchmarkCentered && scene.scene==PresentationScene::Lot && scene.house==benchmarkHouse &&
            scene.lot_mode==0 && !scene.modal && simSpeed==1) {
            if (!firstLifeMs) firstLifeMs=lastSwap;
            benchmarkComplete=lastSwap-firstLifeMs>=120000.0;
        }
#endif
        if(benchmarkFixture && scene.scene==PresentationScene::Lot && scene.house==benchmarkHouse && lastSwap-benchmarkClockAt>=1000) {
            benchmarkClockAt=lastSwap;
            std::printf("[vita-benchmark-clock] at_ms=%.3f arm=%d bus=%d gpu=%d xbar=%d\n",lastSwap,
                scePowerGetArmClockFrequency(),scePowerGetBusClockFrequency(),
                scePowerGetGpuClockFrequency(),scePowerGetGpuXbarClockFrequency());
#if defined(ODH_VITA_VITAGL) && (defined(ODH_VITA_PSP2_TOOLING) || defined(ODH_VITA_R2_PREVIEW))
            if (useVitaGL && FSO::Common::VitaMemoryTrace::Census && lastSwap-gpuCensusAt>=5000) {
                gpuCensusAt=lastSwap;
                ConsoleGpuMemoryCensus(lastSwap);
            }
            if (odh::vita::LargeAllocationsEnabled() && lastSwap-largeRegionReportAt>=10000) {
                largeRegionReportAt=lastSwap;
                odh::vita::ReportLargeAllocations(lastSwap);
                if (useVitaGL && !FSO::Common::VitaMemoryTrace::Census) ConsoleGpuMemoryCensus(lastSwap);
            }
#endif
        }
        bool packet=false,reused=false,stale=false;
        FSO::LotView::PortableSceneCamera camera;
#if defined(ODH_VITA_VITAGL)
        if(gpuPresenter && scene.scene==PresentationScene::Lot) {
            const auto draw=gpuPresenter->LastDrawTiming();
            packet=draw.WorldPacket;reused=draw.Repeat;stale=draw.Stale;
            if (recordCamera && packet) {
                // Repeats and mailbox fallback keep the camera of the actual
                // displayed world, independent of what the owner is preparing.
                if (const auto shown=gpuPresenter->DisplayedScene()) camera=shown->Frame->Camera;
            }
        }
#endif
        // Buy and Build use the software canvas. The metadata travels with
        // that drawing, including on repeats. Never read the next owner's VM.
        if (recordCamera && !packet && scene.scene==PresentationScene::Lot)
            camera=scene.drawnCamera;
        // An ordinary software frame also publishes a fresh world image. A
        // cursor-only or repeat submission of that image does not.
        if(scene.scene==PresentationScene::Lot && source==CadenceSource::Ordinary && !packet) {
            packet=true;
            reused=false;
            stale=false;
        }
        const auto atUs=uint64_t(lastSwap*1000+.5);
        if (recordCamera && camera.Zoom>0 && scene.house==benchmarkHouse && scene.lot_mode==0 &&
            !scene.modal && simSpeed==1 && motionSyncCount<3) {
            const auto seedTick=motionSeedTick.load(std::memory_order_acquire);
            if (seedTick>=0 && tick>=seedTick &&
                (!motionStartUs || atUs-motionStartUs>=uint64_t(motionSyncCount)*1000000)) {
                // The rolling session log may lose the seed receipt before exit.
                // Extend only the existing private first-presentation message.
                if (!motionStartUs) {
                    motionStartUs=atUs;
                    sceClibPrintf("[odh-residential-motion] start_us=%llu tick=%lld seed_tick=%lld seed=%llu sim_seed=%llu lead=%d\n",
                        static_cast<unsigned long long>(atUs),static_cast<long long>(tick),
                        static_cast<long long>(seedTick),motionSeed,motionSimSeed,int(benchmarkLeadTicks));
                } else {
                    sceClibPrintf("[odh-residential-motion] sync_us=%llu tick=%lld\n",
                        static_cast<unsigned long long>(atUs),static_cast<long long>(tick));
                }
                ++motionSyncCount;
            }
        }
        cadenceLedger.Record(scene,atUs,tick,source,packet,reused,stale,
            displayRefreshes,displayTarget,simSpeed,visiblePublication,camera);
    };
    auto presentDisplay = [&](const simapp::FramePresentation& scene,int64_t tick=-1,
                              CadenceSource source=CadenceSource::Callback,int simSpeed=-1) {
        const auto precedingSwap=lastSwap;
        const bool life=scene.scene==PresentationScene::Lot && scene.lot_mode==0 && !scene.modal && simSpeed>0;
        const auto submitted=[&] {
            if (benchmarkFixture && scene.house==benchmarkHouse) {
                if (scene.scene==PresentationScene::Loading) {
                    if (!loadingProbe.LoadingShown || loadingProbe.LoadingEnded) {
                        loadingProbe={};loadingProbe.LoadingShown=lastSwap;
                    }
                } else if (scene.scene==PresentationScene::Lot && loadingProbe.LoadingShown) {
                    if (!loadingProbe.LoadingEnded) {
                        loadingProbe.LoadingEnded=lastSwap;
                        std::printf("[vita-loading-end] house=%d at_ms=%.3f shown_ms=%.3f\n",
                            scene.house,lastSwap,loadingProbe.LoadingShown);
                    }
                    if (benchmarkNaturalCamera && loadingProbe.ProbePress && !loadingProbe.ProbeShown &&
                        source==CadenceSource::Ordinary && simSpeed==0) {
                        loadingProbe.ProbeShown=true;
                        std::printf("[vita-loading-control-pause] house=%d at_ms=%.3f pressed_ms=%.3f\n",
                            scene.house,lastSwap,loadingProbe.ProbePress);
                    }
                    if (loadingProbe.InputCompleted && !loadingProbe.ResponseShown && source==CadenceSource::Ordinary) {
                        loadingProbe.ResponseShown=true;
                        std::printf("[vita-loading-input-frame] house=%d at_ms=%.3f delivered_ms=%.3f frame_done_ms=%.3f\n",
                            scene.house,lastSwap,loadingProbe.InputDelivered,loadingProbe.InputCompleted);
                    }
                }
            }
            if(life && precedingSwap>0 && lastSubmittedScene==scene && lastSubmittedSpeed>0)
                waitsMeasured.LifeMs+=lastSwap-precedingSwap;
#if defined(ODH_VITA_VITAGL)
            if(life && gpuPresenter) {
                const auto timing=gpuPresenter->LastDrawTiming();
                waitsMeasured.SceneBlockingCalls+=timing.SceneBlockingWaits;
                waitsMeasured.SceneBlockingMs+=timing.SceneBlockingMs;
            }
#endif
            lastSubmittedScene=scene;lastSubmittedTick=tick;lastSubmittedSpeed=simSpeed;
            recordCadence(scene,tick,source,simSpeed);
        };
        displayRefreshes=displayTarget=0;
        const bool gameplay = scene.scene == PresentationScene::Lot;
        const bool loading = scene.scene == PresentationScene::Loading;
        if (loading) power.Loading(NowMs());
        if (!nativePacing) {
            const auto work=lastSwap>0?NowMs()-lastSwap:0;
            const auto swap=NowMs();
            SDL_RenderPresent(renderer.get());
            lastSwap=NowMs();
            if (!gameplay && !loading) power.Observe(lastSwap,work,lastSwap-swap,false);
            submitted();
            return;
        }
        const auto policy = gameplay ? odh::vita::DisplayClock::Policy::Fixed30
                                     : odh::vita::DisplayClock::Policy::Adaptive;
        if (scene.scene != previousScene || scene.house != previousHouse || scene.area != previousArea || loading) {
            displayClock.Reset(policy);
            previousScene = scene.scene;
            previousHouse = scene.house;
            previousArea = scene.area;
            lastSwap = 0;
        }
        const double workMs = lastSwap > 0 ? NowMs() - lastSwap : 0;
        if (!loading) {
            // The counter wraps after 65536 refreshes. Bound the loop even
            // if the display is suspended or returns a discontinuous value.
            const unsigned target = displayClock.Target();
            displayTarget=target;
            for (unsigned waits = 0; waits < target &&
                displayClock.Remaining(uint16_t(sceDisplayGetVcount())); ++waits) {
                const double waitStarted=life?NowMs():0;
                const int result=sceDisplayWaitVblankStart();
                if(life){++waitsMeasured.VblankCalls;waitsMeasured.VblankMs+=NowMs()-waitStarted;}
                if(result<0)break;
            }
            const auto count = displayClock.Submit(uint16_t(sceDisplayGetVcount()), workMs, scene.lot_mode != 0);
            displayRefreshes=count;
            if (target != displayClock.Target())
                std::printf("[vita-vblank] house=%d target=%u previous_refreshes=%u\n",
                    scene.house, displayClock.Target(), count);
        }
        const auto swap=NowMs();
        SDL_RenderPresent(renderer.get());
        lastSwap = NowMs();
        if (!gameplay && !loading) power.Observe(lastSwap,workMs,lastSwap-swap,displayTarget==2);
        submitted();
    };
    if (nativePacing) std::printf("[vita-vblank] gameplay=30 menu=adaptive 60/30 ready_pacing=%d\n",int(readyPacing));
    if (!portableEnabled && SDL_RenderSetLogicalSize(renderer.get(), options.width, options.height) != 0)
        throw std::runtime_error(std::string("Cannot set canvas size: ") + SDL_GetError());
    int canvasWidth=options.width,canvasHeight=options.height;
    std::error_code presentationMarkerError;
    const bool vitaWidescreen=featureEnabled("vita-lot-widescreen", presentationMarkerError);
    const bool vitaBackdrop=featureEnabled("vita-dvd-backdrop", presentationMarkerError);
    bool presentationCanvasChanged=false;
    odh::desktop::DvdBackdropTexture dvdBackdrop{nullptr,SDL_DestroyTexture};
    if(vitaBackdrop){
        try { dvdBackdrop=odh::desktop::CreateDvdBackdrop(renderer.get(),options.data); }
        catch(const std::exception& error){std::fprintf(stderr,"[vita-presentation] DVD backdrop: %s\n",error.what());}
        std::printf("[vita-presentation] DVD backdrop=%d\n",int(bool(dvdBackdrop)));
    }
    const auto drawBackdrop = [&](const SDL_Rect& viewport) {
        return odh::desktop::DrawDvdBackdrop(renderer.get(),dvdBackdrop.get(),viewport);
    };
    const auto createTexture = [&] {
        return SDL_CreateTexture(renderer.get(), SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING,
                                 canvasWidth, canvasHeight);
    };
    std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> texture(createTexture(), SDL_DestroyTexture);
    if (!texture) throw std::runtime_error(std::string("Cannot create screen texture: ") + SDL_GetError());
    const auto recreateScreenTexture = [&]() -> SDL_Texture* {
        texture.reset();
        texture.reset(createTexture());
        if (!texture) throw std::runtime_error(std::string("Cannot restore screen texture: ") + SDL_GetError());
        return texture.get();
    };

    odh::desktop::SdlPortableInput portable(window.get(),renderer.get(),options.width,options.height,portableProfile);
    std::printf("[presentation] requested_native=%dx%d engine_canvas=%dx%d fixed_display=1\n",
        physicalSize.x,physicalSize.y,options.width,options.height);
    portable.LogGeometry("startup");
    simapp::AppInput cursorInput;cursorInput.TouchX=cursorInput.TouchY=-1;
    const odh::CursorImage* softwareCursor=nullptr;
    std::string softwareCursorKey;
    bool importAtStartup = false;
    if (options.importPatches.empty() && options.patches.empty()) {
        SDL_GameControllerUpdate();
        const auto pad = SDL_GameControllerFromInstanceID(portable.ControllerId());
        importAtStartup = pad && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_BACK);
    }
    if (importAtStartup) {
        try {
            const auto inbox = options.saves.parent_path() / "reference-patches-import";
            odh_host::validate_reference_patch_source(options.cache, inbox);
            if (!options.screenshot.empty()) odh_host::validate_reference_patch_source(options.screenshot, inbox);
            preparePatches(inbox);
        } catch (const std::exception& error) {
            std::fprintf(stderr, "Reference patch import: %s\n", error.what());
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Reference patch import", error.what(), window.get());
            preparePatches({});
        }
    } else preparePatches(options.importPatches);
    if (!options.languageExplicit) {
        const auto saveRoot = options.saves.generic_string();
        const auto saved = simapp::ReadHandheldLanguage(saveRoot);
        const bool invalidSettings = !saved && simapp::HasHandheldLanguageRecord(saveRoot);
        const bool needsChoice = !saved || !odh_host::has_default_neighborhood(options.saves);
        if (needsChoice || options.chooseLanguage || portable.LanguageSelectionRequested()) {
            const auto chosen = odh::desktop::ChoosePortableLanguage(window.get(), renderer.get(), texture.get(),
                portable, options.width, options.height, saved.value_or(options.language), invalidSettings, recreateScreenTexture);
            if (!chosen) return 0;
            if (!simapp::WriteHandheldLanguage(saveRoot, *chosen))
                throw std::runtime_error("Could not save the language in " + saveRoot + "/language.txt");
            options.language = *chosen;
        } else {
            options.language = *saved;
        }
        std::printf("[language] selected=%s code=%u\n", odh_host::game_languages[options.language-1].tag,
                    unsigned(options.language));
        std::fflush(stdout);
    }
    AudioLifetime audioLifetime;
    simapp::App app;
    std::error_code canvasMarkerError;
    app.HoldSkippedCanvas(privateMeasurement &&
        probeMarker("vita-native-hold-skipped-canvas", canvasMarkerError));
    const bool vitaFullCanvas = featureEnabled("vita-canvas-full", canvasMarkerError);
    const bool vitaMapAtlas = localMarkerEnabled("vita-map-atlas", canvasMarkerError);
    app.EnableMapAtlas(vitaMapAtlas);
    const bool vitaRetainedText = localMarkerEnabled("vita-text-retained", canvasMarkerError);
    simapp::original::EnableRetainedText(vitaRetainedText);
    auto retainedTextBaseline=simapp::original::GetRetainedTextStats();
    odh::desktop::SdlNeighborhoodAtlas mapAtlas;
    unsigned mapAtlasFrames=0;
    double mapAtlasMs=0;
    odh::desktop::SdlNeighborhoodAtlas::Stages mapAtlasStages;
    using CanvasRegion = odh::desktop::SdlCanvasUpload::Region;
#if defined(ODH_VITA_VITAGL)
    // The retained GPU scene sends only the changing transparent HUD pixels.
    // Full-canvas upload experiments apply to the software scene alone.
    odh::desktop::SdlCanvasUpload canvasUpload(vitaFullCanvas && !requestGpuWorld ? CanvasRegion::FullFrame : CanvasRegion::Bounds);
#else
    odh::desktop::SdlCanvasUpload canvasUpload(vitaFullCanvas ? CanvasRegion::FullFrame : CanvasRegion::Bounds);
#endif
    double vitaCanvasUploadMs = 0.0;
    const odh::CursorImage* paintedImage = nullptr;
    SDL_Point paintedPoint{};
    odh::desktop::ConsoleFrameWindow performance(NowMs());
    namespace lotTrace = FSO::Common::VitaLotTrace;
    struct {
        double Pick=0, Draw=0, Copy=0, Cursor=0, Hover=0, HitLookup=0;
        unsigned Frames=0, Moves=0, Early=0, Hovers=0, Selections=0, HitCalls=0, HouseRedraws=0;
        double HouseRedraw=0, PopupDraw=0, ToolbarDraw=0;
        unsigned PopupDraws=0, PopupHits=0, ToolbarPasses=0, ToolbarHits=0;
        std::uint64_t HouseRegionPixels=0;
    } mapProbe;
    struct {
        unsigned Frames=0,Avatars=0;
        std::uint64_t Draw=0,Geometry=0,Lighting=0,Raster=0,Triangles=0,Pixels=0;
    } avatarProbe;
    std::error_code traceMarkerError;
    lotTrace::Enabled = localMarkerEnabled("vita-lot-trace", traceMarkerError);
    lotTrace::SlowEntityProbe = localMarkerEnabled("vita-lot-slow-entity", traceMarkerError);
    FSO::Content::TS1::TS1AvatarContent::PrewarmSuitNamesOnLoad =
        featureEnabled("vita-avatar-suit-index-loading", traceMarkerError);
    const bool cadenceEnabled = lotTrace::Enabled ||
        localMarkerEnabled("vita-cadence-only", traceMarkerError);
    lotTrace::PreparedMapPicking = featureEnabled("vita-map-prepared-picking", traceMarkerError);
    lotTrace::MapHouseRegion = featureEnabled("vita-map-house-region", traceMarkerError);
    lotTrace::MapHoverSurface = featureEnabled("vita-map-hover-surface", traceMarkerError);
    lotTrace::MapToolbarSurface = localMarkerEnabled("vita-map-toolbar-surface", traceMarkerError);
    lotTrace::MapPrimeText = vitaRetainedText&&localMarkerEnabled("vita-map-prime-text", traceMarkerError);
    lotTrace::GroupedSpriteWarm = localMarkerEnabled("vita-sprite-warm-grouped", traceMarkerError);
    lotTrace::VisualLut = localMarkerEnabled("vita-visual-lut", traceMarkerError);
    lotTrace::RetainedSpatial = featureEnabled("vita-retained-spatial", traceMarkerError);
    FSO::Common::VitaHudTrace::Quantize=featureEnabled("vita-hud-quantized", traceMarkerError);
    FSO::Common::VitaHudTrace::NativeNeedsLayers=localMarkerEnabled("vita-native-needs-layers", traceMarkerError);
    std::printf("[vita-native-needs-layers] enabled=%d\n",int(FSO::Common::VitaHudTrace::NativeNeedsLayers));
    FSO::Common::VitaHudTrace::FastCopy=localMarkerEnabled("vita-neon-copy", traceMarkerError);
    FSO::Common::VitaRouteTrace::Enabled=lotTrace::Enabled&&localMarkerEnabled("vita-route-trace", traceMarkerError);
    FSO::Common::TS1RoutePolicy::IndexedWeights=featureEnabled("vita-route-grid", traceMarkerError);
    FSO::Common::TS1RoutePolicy::CompactRouteIndex=
        privateMeasurement && FSO::Common::TS1RoutePolicy::IndexedWeights &&
        probeMarker("vita-route-compact-index", traceMarkerError);
    FSO::Common::TS1RoutePolicy::ClipGrowth=
        FSO::Common::TS1RoutePolicy::CompactRouteIndex &&
        probeMarker("vita-route-clip-growth", traceMarkerError);
    FSO::Common::TS1RoutePolicy::BatchFrontier=
        FSO::Common::TS1RoutePolicy::ClipGrowth &&
        probeMarker("vita-route-batch-frontier", traceMarkerError);
    FSO::Common::TS1RoutePolicy::BoundStrips=
        privateMeasurement && FSO::Common::TS1RoutePolicy::BatchFrontier &&
        probeMarker("vita-route-bound-strips", traceMarkerError);
    FSO::Common::TS1RoutePolicy::ReuseSearchStorage=
        FSO::Common::TS1RoutePolicy::BatchFrontier &&
        probeMarker("vita-route-search-storage", traceMarkerError);
    FSO::Common::TS1RoutePolicy::CheckStorage=
        privateMeasurement && FSO::Common::TS1RoutePolicy::ReuseSearchStorage &&
        probeMarker("vita-route-check-storage", traceMarkerError);
    FSO::Common::TS1RoutePolicy::ReadRouteFields=
        privateMeasurement && FSO::Common::TS1RoutePolicy::CheckStorage &&
        probeMarker("vita-route-object-fields", traceMarkerError);
    FSO::Common::TS1RoutePolicy::ReusePassGrid=
        FSO::Common::TS1RoutePolicy::BatchFrontier && probeMarker("vita-route-pass-grid", traceMarkerError);
    FSO::Common::TS1RoutePolicy::CheckPassageQueue=
        privateMeasurement && probeMarker("vita-route-passage-queue", traceMarkerError);
    FSO::Common::TS1RoutePolicy::WideGoalIndex=
        privateMeasurement && FSO::Common::TS1RoutePolicy::CompactRouteIndex &&
        probeMarker("vita-route-wide-goals", traceMarkerError);
    FSO::Common::TS1RoutePolicy::ReuseBorders=
        FSO::Common::TS1RoutePolicy::CompactRouteIndex &&
        probeMarker("vita-route-shared-borders", traceMarkerError);
    FSO::Common::TS1RoutePolicy::RememberExhaustedSearches=
        privateMeasurement && probeMarker("vita-route-exhausted-memo", traceMarkerError);
    FSO::Common::TS1RoutePolicy::RememberAcrossVisits=
        FSO::Common::TS1RoutePolicy::RememberExhaustedSearches &&
        probeMarker("vita-route-session-memo", traceMarkerError);
    if (FSO::Common::TS1RoutePolicy::RememberExhaustedSearches)
        std::puts("[vita-route-exhausted-memo] enabled");
    simapp::front::PortableReuseLotPictures =
        featureEnabled("vita-save-reuse-pictures", traceMarkerError);
    FSO::SimAntics::Engine::VMThread::PortablePersonCheck =
        featureEnabled("vita-vm-person-check", traceMarkerError);
#if defined(ODH_VITA_REUSE_CHOICE_WORKSPACE)
    FSO::SimAntics::Engine::VMThread::PortableChoiceLookup =
        executionFeature("vita-vm-choice-lookup", traceMarkerError);
    FSO::SimAntics::Engine::VMThread::PortableChoiceDefinitions =
        FSO::SimAntics::Engine::VMThread::PortableChoiceLookup &&
        executionFeature("vita-vm-choice-definitions", traceMarkerError);
    FSO::SimAntics::Engine::VMThread::PortableDirectChecks =
        FSO::SimAntics::Engine::VMThread::PortableChoiceLookup &&
        executionFeature("vita-vm-direct-checks", traceMarkerError);
    FSO::SimAntics::Engine::VMThread::PortableChoiceFrames =
        FSO::SimAntics::Engine::VMThread::PortableChoiceLookup &&
        executionFeature("vita-vm-choice-frames", traceMarkerError);
    FSO::SimAntics::Engine::VMThread::PortableChoicePredicates =
        FSO::SimAntics::Engine::VMThread::PortableChoiceLookup &&
        executionFeature("vita-vm-choice-predicates", traceMarkerError);
#endif
    FSO::LotView::PortableSceneCollector::PatchObjectSlots =
        executionFeature("vita-native-object-slots", traceMarkerError);
    FSO::LotView::PortableSceneCollector::PrecomputeTexelAxes =
        featureEnabled("vita-native-sprite-texel-axes", traceMarkerError);
    FSO::LotView::PortableSceneFramePool::Enabled =
        featureEnabled("vita-native-frame-storage", traceMarkerError);
    std::printf("[vita-native-frame-storage] enabled=%d\n",int(FSO::LotView::PortableSceneFramePool::Enabled));
    FSO::LotView::World::RetainPortableRotationTextures =
        featureEnabled("vita-native-rotation-textures", traceMarkerError);
    std::printf("[vita-native-rotation-textures] enabled=%d texel_axes=%d\n",
        int(FSO::LotView::World::RetainPortableRotationTextures),
        int(FSO::LotView::PortableSceneCollector::PrecomputeTexelAxes));
    FSO::SimAntics::VMContext::IncrementalEnvironmentObjects=
        featureEnabled("vita-environment-delta", traceMarkerError);
    FSO::SimAntics::VMContext::EventEnvironmentObjects=
        featureEnabled("vita-environment-events", traceMarkerError);
    std::printf("[vita-environment-events] enabled=%d\n",int(FSO::SimAntics::VMContext::EventEnvironmentObjects));
    FSO::SimAntics::VMContext::PortableVisualEvents=
        featureEnabled("vita-native-visual-events", traceMarkerError);
    std::printf("[vita-native-visual-events] enabled=%d\n",int(FSO::SimAntics::VMContext::UsePortableVisualEvents()));
    FSO::SimAntics::VMContext::PortableCastAdmission=
        featureEnabled("vita-native-cast-admission", traceMarkerError);
    std::printf("[vita-native-cast-admission] enabled=%d\n",int(FSO::SimAntics::VMContext::PortableCastAdmission));
    FSO::Common::TS1TickPolicy::PrefetchOwners =
        privateMeasurement && probeMarker("vita-vm-owner-prefetch", traceMarkerError);
    FSO::Common::TS1TickPolicy::SocialChecks =
        privateMeasurement && probeMarker("vita-vm-social-checks", traceMarkerError);
    FSO::Common::TS1TickPolicy::PersonFlagWalk =
        privateMeasurement && probeMarker("vita-vm-person-flag-walk", traceMarkerError);
    FSO::Common::TS1TickPolicy::PersonIdWalk =
        privateMeasurement && probeMarker("vita-vm-person-id-walk", traceMarkerError);
    FSO::Common::TS1TickPolicy::ChoiceIndex =
        privateMeasurement && FSO::SimAntics::Engine::VMThread::PortableChoiceDefinitions &&
        probeMarker("vita-vm-choice-index", traceMarkerError);
    FSO::Common::TS1TickPolicy::ChoiceShapes =
        privateMeasurement && probeMarker("vita-vm-choice-shapes", traceMarkerError);
    FSO::Common::TS1TickPolicy::SocialBlock =
        privateMeasurement && probeMarker("vita-vm-social-block", traceMarkerError);
    FSO::Common::TS1TickPolicy::SocialCalls =
        FSO::Common::TS1TickPolicy::SocialBlock && probeMarker("vita-vm-social-calls", traceMarkerError);
    FSO::Common::TS1TickPolicy::SocialPreview =
        privateMeasurement && FSO::Common::TS1TickPolicy::SocialCalls &&
        probeMarker("vita-vm-social-preview", traceMarkerError);
    FSO::Common::TS1TickPolicy::ChoiceZones =
        privateMeasurement && probeMarker("vita-vm-choice-zones", traceMarkerError);
    FSO::Common::TS1TickPolicy::ChoiceStack =
        privateMeasurement && probeMarker("vita-vm-choice-stack", traceMarkerError);
    FSO::Common::TS1TickPolicy::ChoiceWords =
        privateMeasurement && probeMarker("vita-vm-choice-words", traceMarkerError);
    FSO::Common::TS1TickPolicy::NativePoseMath =
        privateMeasurement && probeMarker("vita-vm-pose-math", traceMarkerError);
    FSO::Common::TS1TickPolicy::IndexEventBindings =
        privateMeasurement && probeMarker("vita-vm-event-bindings", traceMarkerError);
    FSO::Common::TS1TickPolicy::SilentCountdown =
        privateMeasurement && probeMarker("vita-vm-silent-countdown", traceMarkerError);
    FSO::Common::TS1TickPolicy::BoundRotationWindow =
        privateMeasurement && probeMarker("vita-vm-rotation-window", traceMarkerError);
    FSO::Common::TS1AnimationBindingPolicy::Enabled=
        featureEnabled("vita-native-bound-animation", traceMarkerError);
    std::printf("[vita-native-bound-animation] enabled=%d\n",
        int(FSO::Common::TS1AnimationBindingPolicy::Enabled));
    FSO::Common::TS1ModelPosePolicy::Enabled=
        featureEnabled("vita-native-identical-model-pose", traceMarkerError);
    std::printf("[vita-native-identical-model-pose] enabled=%d\n",
        int(FSO::Common::TS1ModelPosePolicy::Enabled));
    FSO::SimAntics::Primitives::VMFindBestObjectForFunction::PortableFilteredSearch=
        localMarkerEnabled("vita-native-functional-prefilter", traceMarkerError);
    if (FSO::SimAntics::Primitives::VMFindBestObjectForFunction::PortableFilteredSearch)
        std::puts("[vita-native-functional-prefilter] enabled");
    lotTrace::VmOperationsEnabled = lotTrace::Enabled && localMarkerEnabled("vita-vm-opcodes", traceMarkerError);
    FSO::Common::VitaAutonomyTrace::Enabled =
        localMarkerEnabled("vita-native-autonomy-probe", traceMarkerError);
    FSO::Common::VitaVmMetadataTrace::Enabled = lotTrace::VmOperationsEnabled;
    FSO::Common::VitaVmMetadataTrace::StudioEnabled =
        localMarkerEnabled("vita-studio85-trace", traceMarkerError);
    int traceLot=85;
    // The historic ledger format is retained for the same analysis tools.
    // A private profile can select any lot, including Vacation and Downtown.
    if (FSO::Common::VitaVmMetadataTrace::StudioEnabled) {
        const auto path=options.saves/"vita-trace-lot";
        if (auto* file=std::fopen(path.string().c_str(),"r")) {
            int requested=0;
            if (std::fscanf(file,"%d",&requested)==1 && requested>=1 && requested<=255) traceLot=requested;
            std::fclose(file);
        }
    }
    FSO::Common::VitaVmMetadataTrace::DefinitionSitesEnabled =
        FSO::Common::VitaVmMetadataTrace::StudioEnabled &&
        localMarkerEnabled("vita-neighbor-definition-sites", traceMarkerError);
    odh::vita::VitaStudioFrameLog studioLog;
    if (FSO::Common::VitaVmMetadataTrace::StudioEnabled) {
        namespace metadata=FSO::Common::VitaVmMetadataTrace;
        if(!studioLog.Start((options.cache / "vita-studio85-frames.log").string())) {
            metadata::StudioEnabled=false;
            std::fprintf(stderr,"[vita-studio85] trace disabled: no memory for frame ledger\n");
        } else {
            char header[384];
            const int count=std::snprintf(header,sizeof header,
                "[vita-studio85] session_epoch=%lld process_ms=%.3f roster_opt_in=%d indexed_definitions=%d route_grid=%d canvas_full=%d definition_sites=%d target_house=%d\n",
                static_cast<long long>(std::time(nullptr)),NowMs(),
                int(featureEnabled("vita-avatar-roster", traceMarkerError)),
                int(featureEnabled("vita-neighbor-definitions", traceMarkerError)),
                int(FSO::Common::TS1RoutePolicy::UseIndexedWeights()),int(vitaFullCanvas),int(metadata::DefinitionSitesEnabled),traceLot);
            if(count>0 && static_cast<std::size_t>(count)<sizeof header)
                studioLog.Append(header,static_cast<std::size_t>(count));
            std::printf("[vita-studio85] trace=1 path=%s\n",studioLog.Path().c_str());
        }
    }

    FSO::Common::VitaVmMetadataTrace::IndexedDefinitions = featureEnabled("vita-neighbor-definitions", traceMarkerError);
    FSO::Content::WorldObjectProvider::TemplateNeighborDefinitionWords =
        FSO::Common::VitaVmMetadataTrace::IndexedDefinitions &&
        featureEnabled("vita-neighbor-template-definitions", traceMarkerError);
    FSO::Common::VitaAvatarScan::Enabled =
        executionFeature("vita-avatar-scan", traceMarkerError);
    FSO::Common::VitaVmMetadataTrace::AvatarRoster = featureEnabled("vita-avatar-roster", traceMarkerError);
    FSO::Common::VitaVmMetadataTrace::WarmArchivedDefinitions = FSO::Common::VitaVmMetadataTrace::IndexedDefinitions &&
        featureEnabled("vita-neighbor-catalog-warm", traceMarkerError);
    const bool nativeLotSpritePrefetch=localMarkerEnabled("vita-native-lot-sprite-prefetch", traceMarkerError);
    const bool zoomPayloads=executionFeature("vita-native-zoom-payloads", traceMarkerError);
    simapp::PortablePickBounds = privateMeasurement &&
        probeMarker("vita-native-pick-bounds", traceMarkerError);
    const bool keepZoomFloors=privateMeasurement && zoomPayloads && probeMarker("vita-native-zoom-floor-frames", traceMarkerError);
    const bool warmLightMasks=executionFeature("vita-native-zoom-light-masks", traceMarkerError);
    FSO::LotView::PortableSceneCollector::ReuseMediumImages =
        zoomPayloads && executionFeature("vita-native-zoom-reuse", traceMarkerError);
#if defined(__vita__) && defined(__ARM_NEON)
    FSO::Common::VitaZoomEquality::Enabled = privateMeasurement &&
        FSO::LotView::PortableSceneCollector::ReuseMediumImages &&
        probeMarker("vita-native-zoom-block-compare", traceMarkerError);
#endif
    FSO::Files::Formats::IFF::Chunks::VitaSpriteRuns =
        executionFeature("vita-native-sprite-runs", traceMarkerError);
    FSO::LotView::PortableSceneCollector::ShadeIndexedSurfaces = zoomPayloads;
    FSO::LotView::Utils::PortableRasterRows=zoomPayloads;
    odh::vita::RawSpriteComposer::KeepArchiveWindows = privateMeasurement && zoomPayloads &&
        probeMarker("vita-native-archive-windows", traceMarkerError);
    odh::vita::RawSpriteComposer::CompareFramePalette = privateMeasurement && zoomPayloads &&
        probeMarker("vita-native-frame-palette", traceMarkerError);
    FSO::LotView::Utils::PortableCoverageBlocks = privateMeasurement && zoomPayloads &&
        probeMarker("vita-native-coverage-blocks", traceMarkerError);
    const bool nativeRotationSpritePrefetch=featureEnabled("vita-native-rotation-payload-prefetch", traceMarkerError);
#if defined(ODH_VITA_VITAGL)
    std::unique_ptr<odh::vita::ObjectReadAhead> nativeObjectReadAhead;
    constexpr auto objectReadAheadMarker = "vita-native-create-read-ahead";
    const bool warmVisitorTextures=privateMeasurement &&
        probeMarker("vita-native-visitor-textures", traceMarkerError);
    // Use the same regular SELF to measure loading with private read-ahead on or off.
    const bool warmResidentVisitors = warmVisitorTextures &&
        probeMarker("vita-native-resident-visitors", traceMarkerError);
    const bool warmMagicShow = warmVisitorTextures &&
        probeMarker("vita-native-magic-show", traceMarkerError);
    const bool warmMagicStaff = warmVisitorTextures &&
        probeMarker("vita-native-magic-staff-textures", traceMarkerError);
    const bool readPetEffects=executionFeature("vita-native-pet-effects",traceMarkerError);
    const bool readObjects=warmVisitorTextures || featureEnabled(objectReadAheadMarker, traceMarkerError) ||
        probeMarker(objectReadAheadMarker, traceMarkerError);
    const bool warmFame=executionFeature("vita-native-fame-preparation",traceMarkerError);
    FSO::Common::VitaNeighborWalk::Enabled=warmFame;
    const bool readFame=warmFame || (executionFeature("vita-native-fame-resources",traceMarkerError));
    if (readObjects || readPetEffects || readFame) {
        try {
            const bool warmMagicVisitors=privateMeasurement &&
                probeMarker("vita-native-visitor-prefetch", traceMarkerError);
            const bool warmMagicJanitor=privateMeasurement &&
                probeMarker("vita-native-janitor-prewarm", traceMarkerError);
            nativeObjectReadAhead=std::make_unique<odh::vita::ObjectReadAhead>(
                warmMagicVisitors,warmMagicJanitor,warmVisitorTextures,
                privateMeasurement && probeMarker("vita-native-magic-arrival",traceMarkerError),
                warmMagicVisitors && warmVisitorTextures && probeMarker("vita-native-visitor-ranges",traceMarkerError),
                privateMeasurement && probeMarker("vita-native-visitor-loose",traceMarkerError),
                privateMeasurement && probeMarker("vita-native-idle-window",traceMarkerError));
            std::printf("[vita-native-create-read-ahead] enabled\n");
        } catch (const std::bad_alloc&) {}
    }
#endif
    FSO::Common::VitaSpriteWindowTrace::Enabled=nativeLotSpritePrefetch ||
        localMarkerEnabled("vita-sprite-window", traceMarkerError);
    if(nativeLotSpritePrefetch || localMarkerEnabled("vita-sprite-window-64k", traceMarkerError))
        FSO::Common::VitaSpriteWindowTrace::ReadSize=64u*1024;
    FSO::Common::VitaMemoryTrace::TrimAudio=featureEnabled("vita-audio-trim", traceMarkerError);
    FSO::Content::Audio::StreamMonoXA=featureEnabled("vita-audio-mono-stream", traceMarkerError) ||
        (privateMeasurement && probeMarker("vita-audio-mono-stream", traceMarkerError));
    FSO::Content::Audio::StreamLongMonoXA = privateMeasurement &&
        FSO::Content::Audio::StreamMonoXA && probeMarker("vita-audio-long-mono", traceMarkerError);
    FSO::Common::VitaMemoryTrace::Census=localMarkerEnabled("vita-native-memory-census", traceMarkerError);
#if defined(ODH_VITA_VITAGL)
    if (useVitaGL && FSO::Common::VitaMemoryTrace::Census) ConsoleGpuMemoryCensus(NowMs());
    if (odh::vita::LargeAllocationsEnabled()) {
        odh::vita::ReportLargeAllocations(NowMs());
        if (useVitaGL && !FSO::Common::VitaMemoryTrace::Census) ConsoleGpuMemoryCensus(NowMs());
    }
#endif
    lotTrace::AvatarNeon = featureEnabled("vita-avatar-neon", traceMarkerError);
    lotTrace::AvatarBounds = localMarkerEnabled("vita-avatar-bounds", traceMarkerError);
    lotTrace::AvatarNeonCheck = lotTrace::AvatarNeon && localMarkerEnabled("vita-avatar-neon-check", traceMarkerError);
    FSO::Common::VitaReplayFloorTrace::Retain = localMarkerEnabled("vita-replay-floor", traceMarkerError);
    FSO::Common::VitaReplayFloorTrace::Architecture = featureEnabled("vita-replay-architecture", traceMarkerError);
    FSO::Common::VitaReplayFloorTrace::Partial = localMarkerEnabled("vita-replay-partial-prefix", traceMarkerError);
    lotTrace::DirectResolve = featureEnabled("vita-resolve-direct", traceMarkerError);
    lotTrace::LocalResolveTopology = featureEnabled("vita-resolve-topology", traceMarkerError);
    lotTrace::RetainWorldDamage = featureEnabled("vita-retain-world-damage", traceMarkerError);
    lotTrace::RetainFloorCommands = localMarkerEnabled("vita-retain-floor-commands", traceMarkerError);
    FSO::Common::FloorCommandTrace::Enabled = lotTrace::Enabled && lotTrace::RetainFloorCommands;
    std::printf("[vita-world] retained_damage=%d retained_floor_commands=%d\n",
        int(lotTrace::RetainWorldDamage), int(lotTrace::RetainFloorCommands));
    std::printf("[vita-map] picking=%s house_layer=%s popup=%s toolbar=%s\n", lotTrace::PreparedMapPicking ? "prepared" : "legacy",
        lotTrace::MapHouseRegion ? "region" : "full", lotTrace::MapHoverSurface ? "retained" : "draw",
        lotTrace::MapToolbarSurface ? "retained" : "draw");
    if (lotTrace::Enabled) std::puts("[vita-lot-trace] enabled");
    else if (cadenceEnabled) std::puts("[vita-cadence] enabled (no detailed probes)");
    if (cadenceEnabled || nativeLotSpritePrefetch || nativeRotationSpritePrefetch || zoomPayloads) {
        if (nativeLotSpritePrefetch || nativeRotationSpritePrefetch || zoomPayloads || featureEnabled("vita-sprite-cache", traceMarkerError)) {
            FSO::Files::EnableVitaSpritePayloadCache(options.data.generic_string(),zoomPayloads);
            const auto manifest = options.saves / "vita-sprite-warm.tsv";
            const auto recording = localMarkerEnabled("vita-sprite-record", traceMarkerError)
                ? (options.saves / "vita-sprite-observed.tsv").generic_string() : std::string{};
            FSO::Files::ConfigureVitaSpritePrefetch(
                fs::is_regular_file(manifest, traceMarkerError) ? manifest.generic_string() : std::string{}, recording);
        }
    }
    // Track the gaps between full-scene SDL submissions, including frame
    // limiting and stalls. Cursor-only presents must not inflate scene FPS.
    odh::desktop::ConsoleFrameWindow cadence;
    simapp::FramePresentation cadenceScene;
    double cadencePrevious = 0, fullSubmittedAt = 0, cadenceSlowTime = 0;
    unsigned cadenceSlow = 0;
    bool cadenceLoading = false;
    const auto reportCadence = [&](const char* reason) {
        if (cadence.Frames && cadencePrevious > cadence.Since) {
            const double duration = cadencePrevious - cadence.Since;
            std::printf("[vita-cadence] reason=%s scene=%d house=%d area=%d lot_mode=%d "
                "duration_ms=%.3f frames=%llu fps=%.3f gap_p50_upper_ms=%.2f gap_p95_upper_ms=%.2f "
                "gap_p99_upper_ms=%.2f gap_max_ms=%.2f slow_gaps=%u slow_gap_time_ms=%.2f\n",
                reason, int(cadenceScene.scene), cadenceScene.house, cadenceScene.area, cadenceScene.lot_mode,
                duration, static_cast<unsigned long long>(cadence.Frames), cadence.Fps(cadencePrevious),
                cadence.PercentileUpper(50), cadence.P95Upper(), cadence.PercentileUpper(99), cadence.WorkMax,
                cadenceSlow, cadenceSlowTime);
        }
        cadence.Reset(cadencePrevious);
        cadenceSlow = 0;
        cadenceSlowTime = 0;
    };
    const auto noteCadence = [&](const simapp::FramePresentation& traceFrame,double submittedAt) {
        if (cadenceEnabled) {
            using Scene = simapp::FramePresentation::Scene;
            const bool interactive = traceFrame.scene == Scene::Map || traceFrame.scene == Scene::Lot;
            const bool sameScene = traceFrame.scene == cadenceScene.scene && traceFrame.house == cadenceScene.house &&
                traceFrame.area == cadenceScene.area;
            if (cadenceLoading || !interactive || !sameScene || !cadencePrevious) {
                reportCadence("transition");
                cadencePrevious = interactive ? submittedAt : 0;
                cadenceScene = traceFrame;
                cadence.Reset(cadencePrevious);
            } else {
                if (cadenceScene.lot_mode != traceFrame.lot_mode) cadenceScene.lot_mode = -2;
                const double gap = submittedAt - cadencePrevious;
                cadence.Frame(gap, 0, 0, 0, 0, 0);
                if (gap > 1000.0 / 30) {
                    ++cadenceSlow;
                    cadenceSlowTime += gap;
                }
                cadencePrevious = submittedAt;
                if (cadencePrevious - cadence.Since >= 1000) {
                    reportCadence("window");
                    cadenceScene = traceFrame;
                }
            }
            cadenceLoading = false;
        }
    };
    struct LotTracePeak {
        lotTrace::Sample Phases;
        double Work = 0, Vm = 0, World = 0;
        int Frame = -1, House = -1;

        void Report(const char* phase, bool includeRebuild = false) {
            if (Frame < 0) return;
            std::printf("[vita-lot-trace] peak=%s frame=%d house=%d work_ms=%.2f vm_ms=%.2f world_ms=%.2f "
                "passes=%u owner_ms=%.2f owner_max_ms=%.2f arch_ms=%.2f entity_ms=%.2f entity_id=%d guid=%08x "
                "camera_cut_ms=%.2f world_prepare_ms=%.2f world_draw_ms=%.2f "
                "world_predraw_ms=%.2f world_raster_ms=%.2f\n",
                phase, Frame, House, Work, Vm, World, Phases.OwnerPasses, Phases.OwnerTotal / 1000.0,
                Phases.OwnerMax / 1000.0, Phases.ArchitectureTotal / 1000.0, Phases.EntityMax / 1000.0,
                int(Phases.EntityId), unsigned(Phases.EntityGuid), Phases.CameraCut / 1000.0,
                Phases.WorldPrepare / 1000.0, Phases.WorldDraw / 1000.0,
                Phases.WorldPreDraw / 1000.0, Phases.WorldRaster / 1000.0);
            if(lotTrace::VmOperationsEnabled && Phases.EntityMax)
                std::printf("[vita-vm-entity-operations] frame=%d entity=%d total_ms=%.3f root_ms=%.3f remaining_ms=%.3f root_calls=%llu max_root_ms=%.3f max_root_id=%u\n",
                    Frame,int(Phases.EntityId),Phases.EntityMax/1000.0,Phases.EntityOperationTotal/1000.0,
                    (Phases.EntityMax-std::min(Phases.EntityMax,Phases.EntityOperationTotal))/1000.0,
                    static_cast<unsigned long long>(Phases.EntityOperationCalls),Phases.EntityOperationMax/1000.0,Phases.EntityOperationId);
            if (includeRebuild) {
                const auto& rebuild = Phases.PreDraw;
                std::printf("[vita-world-rebuild] frame=%d house=%d zoom=%d buffer=%dx%d damage_zoom=%u damage_rotation=%u damage_scroll=%u "
                    "object_updates_ms=%.2f world2d_ms=%.2f before_layers_ms=%.2f composite_ms=%.2f "
                    "pool_open_ms=%.2f pool_seek_ms=%.2f pool_read_ms=%.2f pool_opens=%llu pool_seeks=%llu pool_reads=%llu pool_bytes=%llu\n",
                    Frame, House, rebuild.Zoom, rebuild.Width, rebuild.Height,
                    rebuild.ZoomChanges, rebuild.RotationChanges, rebuild.ScrollChanges,
                    rebuild.ObjectUpdates / 1000.0, rebuild.World2D / 1000.0, rebuild.BeforeLayers / 1000.0,
                    rebuild.Composite / 1000.0, rebuild.OpenTime / 1000.0, rebuild.SeekTime / 1000.0,
                    rebuild.ReadTime / 1000.0, static_cast<unsigned long long>(rebuild.Opens),
                    static_cast<unsigned long long>(rebuild.Seeks), static_cast<unsigned long long>(rebuild.Reads),
                    static_cast<unsigned long long>(rebuild.ReadBytes));
                std::printf("[vita-sprite-payload] frame=%d spr=%llu spr2=%llu hits=%llu hit_bytes=%llu retained_bytes=%llu\n",
                    Frame, static_cast<unsigned long long>(rebuild.SpriteReads),
                    static_cast<unsigned long long>(rebuild.Sprite2Reads), static_cast<unsigned long long>(rebuild.SpriteHits),
                    static_cast<unsigned long long>(rebuild.SpriteHitBytes), static_cast<unsigned long long>(rebuild.SpriteCacheBytes));
                // Shadows can run inside replay; the shadow total includes both callers.
                std::printf("[vita-world-composite] frame=%d merge_ms=%.2f replay_ms=%.2f shadows_inclusive_ms=%.2f replays=%u replay_pixels=%llu direct_replays=%u direct_pixels=%llu\n",
                    Frame, rebuild.Merge / 1000.0, rebuild.Replay / 1000.0, rebuild.Shadows / 1000.0,
                    rebuild.Replays, static_cast<unsigned long long>(rebuild.ReplayPixels),rebuild.DirectReplays,
                    static_cast<unsigned long long>(rebuild.DirectReplayPixels));
                std::printf("[vita-world-invalidation] frame=%d damage=%08x reasons=%08x native_static_transitions=%u\n",Frame,
                    unsigned(rebuild.DamageMask),unsigned(rebuild.InvalidationMask),rebuild.NativeStaticTransitions);
                constexpr const char* layers[] = {"floor", "walls", "objects"};
                for (std::size_t i = 0; i < rebuild.Full.size(); ++i) {
                    const auto& full = rebuild.Full[i];
                    const auto& partial = rebuild.Partial[i];
                    if (!full.Calls && !partial.Calls) continue;
                    std::printf("[vita-world-layer] frame=%d layer=%s full_calls=%u full_pixels=%llu full_ms=%.2f "
                        "partial_calls=%u partial_pixels=%llu partial_ms=%.2f\n",
                        Frame, layers[i], full.Calls, static_cast<unsigned long long>(full.Pixels), full.Time / 1000.0,
                        partial.Calls, static_cast<unsigned long long>(partial.Pixels), partial.Time / 1000.0);
                }
            }
            *this = {};
        }
    } vitaVmPeak, vitaWorldPeak;
    auto performanceIo = FSO::Files::FilePool::Stats;
    struct {
        unsigned long long Polls=0, Events=0, Axes=0, RightStick=0, Touches=0, Front=0, Rear=0, Delivered=0;
        double LastPoll=0, MaxPollGap=0;
        int TouchX=-1, TouchY=-1;
        size_t Queued=0, QueuePeak=0;
    } inputDiagnostics;
    auto performanceReport = [&](const char* reason, bool force = false) {
        const double now = NowMs();
        if (!force && !performance.Due(now)) return;
        if (!performance.Frames && !performance.Presents && !force) return;
        const auto io = FSO::Files::FilePool::Stats;
        const auto delta = [](uint64_t current, uint64_t previous) { return current >= previous ? current - previous : current; };
        const double frames = performance.Frames ? double(performance.Frames) : 1.0;
        const double presents = performance.Presents ? double(performance.Presents) : 1.0;
        const char* phase = "unknown";
        switch (app.CurrentMode()) {
        case simapp::App::Mode::Boot: phase = "boot"; break;
        case simapp::App::Mode::Front: phase = "front"; break;
        case simapp::App::Mode::Loading: phase = "loading-lot"; break;
        case simapp::App::Mode::LotLoadNotice: phase = "lot-load-notice"; break;
        case simapp::App::Mode::Live: phase = "lot"; break;
        case simapp::App::Mode::Error: phase = "error"; break;
        }
        char memory[384]; ConsoleMemoryText(memory, sizeof(memory));
        const auto audio = simaudio::GameAudio::Get().Backend();
        std::printf("[%s] reason=%s phase=%s window_ms=%.1f completed=%llu presents=%llu fps=%.2f "
            "work_avg_ms=%.2f work_p95_upper_ms=%.2f work_max_ms=%.2f app_avg_ms=%.2f vm_avg_ms=%.2f world_avg_ms=%.2f ui_avg_ms=%.2f "
            "upload_avg_ms=%.2f present_avg_ms=%.2f updates=%llu io_bytes=%llu io_reads=%llu io_opens=%llu io_seeks=%llu pool_open=%d "
            "audio=%s audio_latency_ms=%.2f %s\n", ConsolePerfTag, reason, phase, now - performance.Since,
            static_cast<unsigned long long>(performance.Frames), static_cast<unsigned long long>(performance.Presents), performance.Fps(now),
            performance.Work / frames, performance.P95Upper(), performance.WorkMax, performance.App / frames,
            performance.Vm / frames, performance.World / frames, performance.Ui / frames, performance.Upload / presents,
            performance.Present / presents, static_cast<unsigned long long>(performance.Updates),
            static_cast<unsigned long long>(delta(io.BytesRead, performanceIo.BytesRead)),
            static_cast<unsigned long long>(delta(io.Reads, performanceIo.Reads)),
            static_cast<unsigned long long>(delta(io.Opens, performanceIo.Opens)),
            static_cast<unsigned long long>(delta(io.Seeks, performanceIo.Seeks)), FSO::Files::FilePool::OpenCount(),
            audio ? audio->Name() : "off", audio ? audio->LatencyMs() : 0.0, memory);
        // Read the already opened mapped controller without pumping SDL again.
        auto* diagnosticPad = portable.HasController()
            ? SDL_GameControllerFromInstanceID(portable.ControllerId()) : nullptr;
        constexpr const char* inputTag="vita-input";
        std::printf("[%s] phase=%s polls=%llu poll_gap_max_ms=%.2f events=%llu axis_events=%llu rightstick_events=%llu touch_events=%llu "
            "front_events=%llu rear_events=%llu "
            "delivered=%llu controller=%d focus=%d right_raw_x=%d right_raw_y=%d "
            "touch_x=%d touch_y=%d queued=%llu queue_peak=%llu\n", inputTag, phase, inputDiagnostics.Polls, inputDiagnostics.MaxPollGap,
            inputDiagnostics.Events, inputDiagnostics.Axes, inputDiagnostics.RightStick, inputDiagnostics.Touches,
            inputDiagnostics.Front,inputDiagnostics.Rear,
            inputDiagnostics.Delivered, int(diagnosticPad!=nullptr), int(portable.Focused()),
            diagnosticPad ? int(SDL_GameControllerGetAxis(diagnosticPad,SDL_CONTROLLER_AXIS_RIGHTX)) : 0,
            diagnosticPad ? int(SDL_GameControllerGetAxis(diagnosticPad,SDL_CONTROLLER_AXIS_RIGHTY)) : 0,
            inputDiagnostics.TouchX, inputDiagnostics.TouchY, static_cast<unsigned long long>(inputDiagnostics.Queued),
            static_cast<unsigned long long>(inputDiagnostics.QueuePeak));
        inputDiagnostics.Polls=inputDiagnostics.Events=inputDiagnostics.Axes=inputDiagnostics.RightStick=0;
        inputDiagnostics.Touches=inputDiagnostics.Front=inputDiagnostics.Rear=inputDiagnostics.Delivered=0;
        inputDiagnostics.MaxPollGap=0;inputDiagnostics.QueuePeak=inputDiagnostics.Queued;
        std::printf("[portable-display] canvas_bytes=%llu presents=%llu\n",
            static_cast<unsigned long long>(canvasUpload.bytes),static_cast<unsigned long long>(performance.Presents));
        canvasUpload.bytes=0;
        std::printf("[vita-display] canvas_diff_and_transfer_avg_ms=%.2f\n", vitaCanvasUploadMs / presents);
        vitaCanvasUploadMs = 0.0;
        if (lotTrace::Enabled) {
            namespace floor=FSO::Common::VitaReplayFloorTrace;
            if (floor::Retain || floor::Architecture) {
                std::printf("[vita-replay-floor] captures=%u hits=%u architecture=%d\n", floor::Captures, floor::Hits,int(floor::Architecture));
                floor::Captures = floor::Hits = 0;
            }
            namespace floorCommands=FSO::Common::FloorCommandTrace;
            if (floorCommands::Enabled) {
                const auto& s=floorCommands::Current;
                std::printf("[vita-floor-commands] captures=%u hits=%u invalidations=%u rejected=%u captured=%llu reused=%llu peak_bytes=%llu\n",
                    s.Captures, s.Hits, s.Invalidations, s.Rejected,
                    static_cast<unsigned long long>(s.CapturedCommands), static_cast<unsigned long long>(s.ReusedCommands),
                    static_cast<unsigned long long>(s.PeakBytes));
                floorCommands::Current={};
            }
            namespace hud=FSO::Common::VitaHudTrace;
            if(hud::Current.Frames){
                const auto& u=hud::Current;const double denom=1000.0*u.Frames;
                std::printf("[vita-hud] frames=%u quantized=%d top_avg_ms=%.3f scene_inclusive_ms=%.3f copy_avg_ms=%.3f queue_avg_ms=%.3f desktop_avg_ms=%.3f panel_avg_ms=%.3f labels_avg_ms=%.3f portraits_avg_ms=%.3f needs_avg_ms=%.3f needs_hits=%u needs_misses=%u modal_avg_ms=%.3f\n",
                    u.Frames,int(hud::Quantize),u.Top/denom,u.Scene/denom,u.Copy/denom,u.Queue/denom,u.Desktop/denom,
                    u.Panel/denom,u.Labels/denom,u.Portraits/denom,u.Needs/denom,u.NeedsHits,u.NeedsMisses,u.Modal/denom);
                hud::Current={};
            }
            namespace routes=FSO::Common::VitaRouteTrace;
            if(routes::Enabled&&routes::Current.Queries){
                const auto& s=routes::Current;
                std::printf("[vita-route] queries=%u graph_runs=%u grid=%d scene_ms=%.3f obstacles_ms=%.3f build_ms=%.3f begin_ms=%.3f search_ms=%.3f refine_ms=%.3f weights=%llu regions=%llu nodes=%llu growth=%llu search_steps=%llu refine_steps=%llu\n",
                    s.Queries,s.GraphRuns,int(FSO::Common::TS1RoutePolicy::IndexedWeights),s.Scene/1000.0,s.Obstacles/1000.0,s.Build/1000.0,s.Begin/1000.0,s.Search/1000.0,s.Refine/1000.0,
                    static_cast<unsigned long long>(s.Weights),static_cast<unsigned long long>(s.Regions),static_cast<unsigned long long>(s.Nodes),
                    static_cast<unsigned long long>(s.Growth),static_cast<unsigned long long>(s.SearchSteps),static_cast<unsigned long long>(s.RefineSteps));
                routes::Current={};
            }
            namespace windows=FSO::Common::VitaSpriteWindowTrace;
            if(windows::Hits||windows::Misses){
                std::printf("[vita-sprite-window] window=%zu hits=%llu misses=%llu read_bytes=%llu hit_bytes=%llu fallbacks=%llu\n",
                    windows::ReadSize,static_cast<unsigned long long>(windows::Hits),static_cast<unsigned long long>(windows::Misses),
                    static_cast<unsigned long long>(windows::ReadBytes),static_cast<unsigned long long>(windows::HitBytes),
                    static_cast<unsigned long long>(windows::Fallbacks));
                windows::Hits=windows::Misses=windows::ReadBytes=windows::HitBytes=windows::Fallbacks=0;
            }
            namespace memory=FSO::Common::VitaMemoryTrace;
            if(memory::AudioTrims){
                std::printf("[vita-audio-trim] bytes=%llu trims=%llu retries=%llu successful=%llu\n",
                    static_cast<unsigned long long>(memory::AudioBytes),static_cast<unsigned long long>(memory::AudioTrims),
                    static_cast<unsigned long long>(memory::AudioRetries),static_cast<unsigned long long>(memory::AudioRetrySuccess));
                memory::AudioBytes=memory::AudioTrims=memory::AudioRetries=memory::AudioRetrySuccess=0;
            }
            if (lotTrace::VmOperationsEnabled) {
                const auto& operations = lotTrace::VmOperations;
                std::array<unsigned, lotTrace::VmOperations.size()> order{};
                for (unsigned i = 0; i < order.size(); ++i) order[i] = i;
                std::partial_sort(order.begin(), order.begin()+8, order.end(), [&](unsigned a, unsigned b) {
                    return operations[a].Total > operations[b].Total;
                });
                for (unsigned rank = 0; rank < 8; ++rank) {
                    const auto id = order[rank]; const auto& op = operations[id];
                    if (!op.Calls) continue;
                    std::printf("[vita-vm-operation] id=%u calls=%llu total_ms=%.3f max_ms=%.3f\n", id,
                        static_cast<unsigned long long>(op.Calls), op.Total/1000.0, op.Max/1000.0);
                }
                uint64_t rootCalls=0,rootTime=0;
                for(const auto& op:operations){rootCalls+=op.Calls;rootTime+=op.Total;}
                std::printf("[vita-vm-operation-total] calls=%llu total_ms=%.3f\n",
                    static_cast<unsigned long long>(rootCalls),rootTime/1000.0);
                lotTrace::VmOperations = {};
                for (unsigned id = 0; id < lotTrace::FunctionalSearches.size(); ++id) {
                    const auto& search = lotTrace::FunctionalSearches[id];
                    if (!search.Calls) continue;
                    std::printf("[vita-vm-functional-search] function=%u unfiltered=%u flags_or=0x%x calls=%llu total_ms=%.3f max_ms=%.3f candidates=%llu eligible=%llu check_calls=%llu check_ms=%.3f inuse_calls=%llu inuse_ms=%.3f\n",
                        id % 15, id / 15, search.Flags, static_cast<unsigned long long>(search.Calls),
                        search.Total / 1000.0, search.Max / 1000.0,
                        static_cast<unsigned long long>(search.Candidates), static_cast<unsigned long long>(search.Eligible),
                        static_cast<unsigned long long>(search.CheckCalls), search.CheckTime / 1000.0,
                        static_cast<unsigned long long>(search.InUseCalls), search.InUseTime / 1000.0);
                }
                lotTrace::FunctionalSearches = {};
                namespace metadata = FSO::Common::VitaVmMetadataTrace;
                const auto& defs=metadata::Definitions;
                if(defs.Calls)std::printf("[vita-neighbor-definition] indexed=%d calls=%llu hits=%llu misses=%llu total_ms=%.3f hit_ms=%.3f miss_ms=%.3f max_ms=%.3f\n",
                    int(metadata::IndexedDefinitions),static_cast<unsigned long long>(defs.Calls),static_cast<unsigned long long>(defs.Hits),static_cast<unsigned long long>(defs.Misses),defs.Total/1000.0,defs.HitTime/1000.0,defs.MissTime/1000.0,defs.Max/1000.0);
                metadata::Definitions={};
                const auto& roster = metadata::Roster;
                if(roster.IndexedCalls || roster.LegacyCalls)std::printf("[vita-avatar-query-roster] enabled=%d indexed_calls=%llu legacy_calls=%llu indexed_candidates=%llu legacy_candidates=%llu\n",
                    int(metadata::AvatarRoster),static_cast<unsigned long long>(roster.IndexedCalls),static_cast<unsigned long long>(roster.LegacyCalls),
                    static_cast<unsigned long long>(roster.IndexedCandidates),static_cast<unsigned long long>(roster.LegacyCandidates));
                metadata::Roster={};
                for(const auto& site:metadata::SlowExpressions){
                    if(!site.Calls)continue;
                    std::printf("[vita-vm-expression-site] owner_guid=%08x routine=%u ip=%u op=%u lhs_scope=%u lhs_data=%d rhs_scope=%u rhs_data=%d calls=%llu total_ms=%.3f max_ms=%.3f\n",
                        site.CodeOwner,site.Routine,site.Instruction,site.Operator,site.LhsOwner,site.LhsData,site.RhsOwner,site.RhsData,
                        static_cast<unsigned long long>(site.Calls),site.Total/1000.0,site.Max/1000.0);
                }
                if(metadata::ExpressionOverflowCalls)std::printf("[vita-vm-expression-site-overflow] calls=%llu total_ms=%.3f\n",static_cast<unsigned long long>(metadata::ExpressionOverflowCalls),metadata::ExpressionOverflowTime/1000.0);
                metadata::SlowExpressions={};metadata::ExpressionOverflowCalls=metadata::ExpressionOverflowTime=0;
            }
            auto& environment=FSO::SimAntics::VMContext::EnvironmentTrace;
            if(environment.Refreshes) {
                std::printf("[vita-environment] incremental=%d refreshes=%llu scans=%llu refresh_ms=%.3f scan_ms=%.3f slots=%llu changes=%llu resets=%llu fallbacks=%llu peak_bytes=%llu\n",
                    int(FSO::SimAntics::VMContext::UseIncrementalEnvironmentObjects()),
                    static_cast<unsigned long long>(environment.Refreshes),static_cast<unsigned long long>(environment.Scans),
                    environment.RefreshTime/1000.0,environment.ScanTime/1000.0,
                    static_cast<unsigned long long>(environment.Slots),static_cast<unsigned long long>(environment.Changed),
                    static_cast<unsigned long long>(environment.Resets),static_cast<unsigned long long>(environment.Fallbacks),
                    static_cast<unsigned long long>(environment.PeakBytes));
                environment={};
            }
            if (auto* session = app.Session(); session && session->VM()) {
                const auto* vm = session->VM();
                const auto& pace = vm->PortablePacing;
                std::printf("[portable-pacing] house=%d instruction_slices=%llu time_slices=%llu partial_sweeps=%llu completed_sweeps=%llu pending=%d\n",
                    session->HouseNumber, static_cast<unsigned long long>(pace.InstructionSlices),
                    static_cast<unsigned long long>(pace.TimeSlices),
                    static_cast<unsigned long long>(pace.PartialSweeps),
                    static_cast<unsigned long long>(pace.CompletedSweeps), int(vm->PortableOwnerSweepPending()));
            }
            vitaVmPeak.Report("vm");
            vitaWorldPeak.Report("world", true);
            if(avatarProbe.Frames){
                const double denom=1000.0*avatarProbe.Frames;
                std::printf("[vita-avatar] frames=%u avatars=%u draw_avg_ms=%.3f geometry_avg_ms=%.3f lighting_avg_ms=%.3f raster_avg_ms=%.3f triangles=%llu pixels=%llu\n",
                    avatarProbe.Frames,avatarProbe.Avatars,avatarProbe.Draw/denom,avatarProbe.Geometry/denom,
                    avatarProbe.Lighting/denom,avatarProbe.Raster/denom,static_cast<unsigned long long>(avatarProbe.Triangles),
                    static_cast<unsigned long long>(avatarProbe.Pixels));
                if (lotTrace::AvatarBounds) {
                    std::printf("[vita-avatar-bounds] culled=%llu\n",
                        static_cast<unsigned long long>(lotTrace::AvatarBoundsCulled));
                    lotTrace::AvatarBoundsCulled = 0;
                }
                if(lotTrace::AvatarNeonCheck){
                    std::printf("[vita-avatar-neon] compared=%llu mismatches=%llu\n",
                        static_cast<unsigned long long>(lotTrace::AvatarNeonCompared),
                        static_cast<unsigned long long>(lotTrace::AvatarNeonMismatches));
                    lotTrace::AvatarNeonCompared=lotTrace::AvatarNeonMismatches=0;
                }
                avatarProbe={};
            }
            if (mapProbe.Frames) {
                std::printf("[vita-map] frames=%u moves=%u early_cursor=%u hover_changes=%u selections=%u "
                    "pick_avg_ms=%.3f draw_avg_ms=%.2f copy_avg_ms=%.2f cursor_submit_avg_ms=%.2f hover_submit_avg_ms=%.2f "
                    "hit_calls=%u hit_lookup_total_ms=%.3f picking=%s "
                    "house_layer=%s house_redraws=%u house_redraw_ms=%.3f house_region_pixels=%llu "
                    "popup=%s popup_draws=%u popup_hits=%u popup_ms=%.3f toolbar=%s toolbar_passes=%u toolbar_hits=%u toolbar_ms=%.3f atlas_frames=%u atlas_ms=%.3f "
                    "arm_mhz=%d bus_mhz=%d gpu_mhz=%d xbar_mhz=%d\n",
                    mapProbe.Frames, mapProbe.Moves, mapProbe.Early, mapProbe.Hovers, mapProbe.Selections,
                    mapProbe.Pick / mapProbe.Frames, mapProbe.Draw / mapProbe.Frames, mapProbe.Copy / mapProbe.Frames,
                    mapProbe.Cursor / std::max(1u, mapProbe.Moves), mapProbe.Hover / std::max(1u, mapProbe.Hovers),
                    mapProbe.HitCalls, mapProbe.HitLookup, lotTrace::PreparedMapPicking ? "prepared" : "legacy",
                    lotTrace::MapHouseRegion ? "region" : "full", mapProbe.HouseRedraws, mapProbe.HouseRedraw,
                    static_cast<unsigned long long>(mapProbe.HouseRegionPixels),
                    lotTrace::MapHoverSurface ? "retained" : "draw",mapProbe.PopupDraws,mapProbe.PopupHits,mapProbe.PopupDraw,
                    lotTrace::MapToolbarSurface ? "retained" : "draw",mapProbe.ToolbarPasses,mapProbe.ToolbarHits,mapProbe.ToolbarDraw,
                    mapAtlasFrames,mapAtlasMs,
                    scePowerGetArmClockFrequency(), scePowerGetBusClockFrequency(),
                    scePowerGetGpuClockFrequency(), scePowerGetGpuXbarClockFrequency());
                if(mapAtlasFrames)std::printf("[vita-map-atlas-stage] frames=%u assets_ms=%.3f patches_ms=%.3f bind_ms=%.3f sprites_ms=%.3f cursor_ms=%.3f resolve_ms=%.3f screen_ms=%.3f\n",
                    mapAtlasFrames,mapAtlasStages.assets,mapAtlasStages.patches,mapAtlasStages.bind,mapAtlasStages.sprites,
                    mapAtlasStages.cursor,mapAtlasStages.resolve,mapAtlasStages.screen);
                const auto textStats=simapp::original::GetRetainedTextStats();
                std::printf("[vita-retained-text] hits=%llu misses=%llu bytes=%llu overflow=%llu rejected=%llu\n",
                    static_cast<unsigned long long>(textStats.hits-retainedTextBaseline.hits),
                    static_cast<unsigned long long>(textStats.misses-retainedTextBaseline.misses),
                    static_cast<unsigned long long>(textStats.retainedBytes),
                    static_cast<unsigned long long>(textStats.overflow-retainedTextBaseline.overflow),
                    static_cast<unsigned long long>(textStats.rejected-retainedTextBaseline.rejected));
                retainedTextBaseline=textStats;
                mapProbe = {};
                mapAtlasFrames=0;mapAtlasMs=0;
                mapAtlasStages={};
            }
            const auto& canvasTrace = lotTrace::Canvas;
            if (canvasTrace.Calls) {
                const auto accounted = canvasTrace.Transfer + canvasTrace.Mirror;
                const auto other = canvasTrace.Total > accounted ? canvasTrace.Total - accounted : 0;
                const double denominator = 1000.0 * canvasTrace.Calls;
                std::printf("[vita-canvas-trace] phase=%s mode=%s calls=%u no_ops=%u regions=%u bytes=%llu "
                    "total_avg_ms=%.2f transfer_avg_ms=%.2f mirror_avg_ms=%.2f other_avg_ms=%.2f\n",
                    phase, vitaFullCanvas ? "full" : "bounds", canvasTrace.Calls, canvasTrace.NoOps, canvasTrace.Regions,
                    static_cast<unsigned long long>(canvasTrace.Bytes), canvasTrace.Total / denominator,
                    canvasTrace.Transfer / denominator, canvasTrace.Mirror / denominator, other / denominator);
                lotTrace::Canvas = {};
            }
        }
        std::fflush(stdout); // preserve the latest sample if the next step fails
        performance.Reset(now); performanceIo = io;
    };
    SDL_RendererInfo rendererInfo{};
    if (SDL_GetRendererInfo(renderer.get(), &rendererInfo) == 0)
        std::printf("[%s] canvas=%dx%d renderer=%s flags=%u interval_ms=5000 p95=bucket-upper-bound osd=off\n",
            ConsolePerfTag, options.width, options.height, rendererInfo.name ? rendererInfo.name : "unknown", unsigned(rendererInfo.flags));
    ConsoleStage("app-init-pending");
    bool renderFailed = false;
    // A returned SDL submission is observable here; hardware scanout is not.
    // Cursor-only submissions reuse the last base scene and carry no VM work.
    enum class StudioPresentKind { Frame, Cursor, Callback };
    int studioFrameId=-1;
    bool studioOrdinaryPresent=false,studioFrameLoading=false;
    std::uint64_t studioPresentId=0;
    const simapp::LotSession* studioBeforeSession=nullptr;
    int studioBeforeHouse=-1;
    std::int64_t studioBeforeTick=-1,studioBeforeUpdates=-1;
    auto studioTick=[&]() -> std::int64_t {
        auto* vm=app.Session()?app.Session()->VM():nullptr;
        return vm&&vm->Context&&vm->Context->Clock?vm->Context->Clock->Ticks:-1;
    };
    struct {
        const simapp::LotSession* Session=nullptr;
        double At=0;
        std::int64_t Tick=-1,Updates=-1;
    } studioPrevious;
    namespace studioMetadata=FSO::Common::VitaVmMetadataTrace;
    struct StudioObservation {
        simapp::FramePresentation Scene;
        const simapp::LotSession* Session=nullptr; // identity only
        int Frame=-1, OwnerPasses=0;
        std::int64_t Tick=-1,Updates=-1,FrameTicks=-1,FrameUpdates=-1;
        bool Studio=false,Interactive=false,Loading=false;
        studioMetadata::StudioFrameRead Read;
        FSO::Common::VitaAutonomyTrace::Sample Autonomy;
        std::vector<studioMetadata::DefinitionSite> Sites;
        std::size_t SiteOverflow=0;
    };
    auto captureStudio = [&](StudioPresentKind kind) {
        StudioObservation o;
        if(!studioMetadata::StudioEnabled)return o;
        o.Scene=app.DrawnFrame();
        if(kind==StudioPresentKind::Callback && o.Scene.scene==simapp::FramePresentation::Scene::Loading)
            studioFrameLoading=true;
        o.Session=app.Session();
        o.Studio=o.Scene.house==traceLot || (o.Session && o.Session->HouseNumber==traceLot);
        if(!o.Studio)return o;
        o.Interactive=o.Scene.scene==simapp::FramePresentation::Scene::Lot && o.Scene.house==traceLot &&
            app.CurrentMode()==simapp::App::Mode::Live && kind!=StudioPresentKind::Callback;
        o.Frame=studioFrameId;
        o.Loading=kind!=StudioPresentKind::Cursor && studioFrameLoading;
        o.Tick=studioTick();
        o.Updates=o.Session?o.Session->Updates:-1;
        if(kind==StudioPresentKind::Frame) {
            o.OwnerPasses=app.Stats.Updates;
            const bool same=o.Session && o.Session==studioBeforeSession &&
                o.Session->HouseNumber==studioBeforeHouse && !studioFrameLoading;
            if(same && studioBeforeTick>=0 && o.Tick>=studioBeforeTick)o.FrameTicks=o.Tick-studioBeforeTick;
            if(same && o.Updates>=studioBeforeUpdates)o.FrameUpdates=o.Updates-studioBeforeUpdates;
            o.Read=studioMetadata::StudioFrame;
            if (FSO::Common::VitaAutonomyTrace::Enabled)
                o.Autonomy=FSO::Common::VitaAutonomyTrace::Snapshot();
            if(studioMetadata::DefinitionSitesEnabled) {
                o.Sites.assign(studioMetadata::DefinitionSites.begin(),
                    studioMetadata::DefinitionSites.begin()+studioMetadata::DefinitionSiteCount);
                o.SiteOverflow=studioMetadata::DefinitionSiteOverflow;
            }
        }
        return o;
    };
    auto studioReportObservation = [&](StudioPresentKind kind,double submittedAt,std::uint64_t baseBytes,
                            odh::desktop::SdlCanvasUpload::BaseChange baseChange,const StudioObservation& o) {
        if(!studioMetadata::StudioEnabled)return;
        if(!o.Studio){studioPrevious={};return;}
        const auto& scene=o.Scene;
        const auto* session=o.Session;
        const auto interactive=o.Interactive;
        const auto tick=o.Tick;
        const auto updates=o.Updates;
        const bool comparable=interactive && studioPrevious.At>0 && studioPrevious.Session==session;
        const double gap=comparable?submittedAt-studioPrevious.At:0;
        const auto tickDelta=comparable?tick-studioPrevious.Tick:0;
        const auto updateDelta=comparable?updates-studioPrevious.Updates:0;
        const bool sameTick=comparable && tick>=0 && tickDelta==0;
        const bool reusedScene=kind==StudioPresentKind::Cursor;
        using BaseChange=odh::desktop::SdlCanvasUpload::BaseChange;
        const int unchangedBase=reusedScene?1:baseChange==BaseChange::Unknown?-1:baseChange==BaseChange::Unchanged?1:0;
        const bool ordinary=kind==StudioPresentKind::Frame;
        const auto frameTicks=o.FrameTicks;
        const auto frameUpdates=o.FrameUpdates;
        const auto& sample=o.Read;
        const auto& n=sample.Neighbor;
        const auto& d=sample.Definitions;
        const auto& io=sample.IO;
        const char* source=ordinary?"frame":reusedScene?"cursor":"callback";
        auto u=[](std::uint64_t value){return static_cast<unsigned long long>(value);};
        char row[1536];
        const int rowLength=std::snprintf(row,sizeof row,
            "[vita-studio85-frame] id=%llu frame=%d source=%s interactive=%d loading_in_frame=%d mode=%d modal=%d "
            "submitted_ms=%.3f gap_ms=%.3f submit_fps=%.3f updates=%lld update_delta=%lld vm_tick=%lld tick_delta=%lld "
            "frame_ticks=%lld frame_updates=%lld owner_passes=%d same_tick=%d reused_scene=%d unchanged_base=%d base_bytes=%llu "
            "neighbor_calls=%llu neighbor_invalid=%llu roster_calls=%llu full_calls=%llu roster_candidates=%llu "
            "full_candidates=%llu visited=%llu hits=%llu neighbor_ms=%.3f "
            "scope38_calls=%llu scope38_index_hits=%llu scope38_misses=%llu scope38_ms=%.3f scope38_max_ms=%.3f "
            "io_reads=%llu io_read_ms=%.3f io_bytes=%llu io_opens=%llu io_open_ms=%.3f "
            "io_seeks=%llu io_seek_ms=%.3f io_sizes=%llu io_size_ms=%.3f\n",
            u(++studioPresentId),o.Frame,source,int(interactive),
            int(o.Loading),scene.lot_mode,int(scene.modal),
            submittedAt,gap,gap>0?1000.0/gap:0,
            static_cast<long long>(updates),static_cast<long long>(updateDelta),static_cast<long long>(tick),static_cast<long long>(tickDelta),
            static_cast<long long>(frameTicks),static_cast<long long>(frameUpdates),o.OwnerPasses,
            int(sameTick),int(reusedScene),unchangedBase,u(baseBytes),
            u(n.Calls),u(n.Invalid),u(n.RosterCalls),u(n.FullCalls),u(n.RosterCandidates),u(n.FullCandidates),u(n.Visited),u(n.Hits),n.Total/1000.0,
            u(d.Calls),u(d.Hits),u(d.Misses),d.Total/1000.0,d.Max/1000.0,
            u(io.Reads),io.ReadTime/1000.0,u(io.Bytes),u(io.Opens),io.OpenTime/1000.0,
            u(io.Seeks),io.SeekTime/1000.0,u(io.Sizes),io.SizeTime/1000.0);
        if(rowLength>0 && static_cast<std::size_t>(rowLength)<sizeof row)
            studioLog.Append(row,static_cast<std::size_t>(rowLength));
        else studioLog.DropRow();
        if(ordinary) {
            if (interactive && FSO::Common::VitaAutonomyTrace::Enabled) {
                const auto& a=o.Autonomy;
                const int count=std::snprintf(row,sizeof row,
                    "[vita-autonomy] id=%llu at_ms=%.3f calls=%u total_us=%u candidates=%u checks=%u check_us=%u\n",
                    u(studioPresentId),submittedAt,a.Calls,a.TotalUs,a.Candidates,a.Checks,a.CheckUs);
                if(count>0 && static_cast<std::size_t>(count)<sizeof row)
                    studioLog.Append(row,static_cast<std::size_t>(count));
                else studioLog.DropRow();
            }
            for(const auto& site:o.Sites) {
                const auto& siteIO=site.IO;
                const int count=std::snprintf(row,sizeof row,
                    "[vita-scope38-site] id=%llu frame=%d vm_tick=%lld guid=%08x field=%d source=%d far=%d "
                    "person=%d indexed=%d shadowed=%d elapsed_ms=%.3f reads=%llu read_ms=%.3f bytes=%llu "
                    "opens=%llu open_ms=%.3f seeks=%llu seek_ms=%.3f sizes=%llu size_ms=%.3f\n",
                    u(studioPresentId),o.Frame,static_cast<long long>(tick),unsigned(site.Guid),int(site.Field),
                    site.Source,site.FarIndex,int(site.Person),int(site.Indexed),int(site.Shadowed),site.Total/1000.0,
                    u(siteIO.Reads),siteIO.ReadTime/1000.0,u(siteIO.Bytes),u(siteIO.Opens),siteIO.OpenTime/1000.0,
                    u(siteIO.Seeks),siteIO.SeekTime/1000.0,u(siteIO.Sizes),siteIO.SizeTime/1000.0);
                if(count>0 && static_cast<std::size_t>(count)<sizeof row)
                    studioLog.Append(row,static_cast<std::size_t>(count));
                else studioLog.DropRow();
            }
            if(o.SiteOverflow) {
                const int count=std::snprintf(row,sizeof row,"[vita-scope38-site-overflow] id=%llu frame=%d dropped=%zu\n",
                    u(studioPresentId),o.Frame,o.SiteOverflow);
                if(count>0 && static_cast<std::size_t>(count)<sizeof row)
                    studioLog.Append(row,static_cast<std::size_t>(count));
                else studioLog.DropRow();
            }
        }
        if(interactive)studioPrevious={session,submittedAt,tick,updates};
        else studioPrevious={};
    };
    auto studioReport = [&](StudioPresentKind kind,double submittedAt,std::uint64_t baseBytes,
                            odh::desktop::SdlCanvasUpload::BaseChange baseChange) {
        studioReportObservation(kind,submittedAt,baseBytes,baseChange,captureStudio(kind));
    };
    double studioLastFlushAttempt=0;
    auto studioFlush = [&](bool final) {
        if(!FSO::Common::VitaVmMetadataTrace::StudioEnabled)return;
        const double start=NowMs();
        if(!final && (start-studioLastFlushAttempt<1000 ||
            (!studioLog.Due() && start-studioLastFlushAttempt<5000)))return;
        studioLastFlushAttempt=start;
        if(final) {
            char record[160];
            const int count=std::snprintf(record,sizeof record,
                "[vita-studio85-end] last_id=%llu dropped_rows=%u write_failures=%u\n",
                static_cast<unsigned long long>(studioPresentId),studioLog.Dropped(),studioLog.FailedWrites());
            if(count>0 && static_cast<std::size_t>(count)<sizeof record)
                studioLog.Append(record,static_cast<std::size_t>(count));
        }
        if(!studioLog.Pending())return;
        bool admitted=false;
        auto publish=[&]() noexcept {admitted=true;return studioLog.Flush();};
        auto& audio=simaudio::GameAudio::Get();
        auto* mixer=audio.Mixer();
        auto* backend=audio.Backend();
        // The gameplay loop has ended. Quiesce callback audio before the last
        // diagnostic write so the final tail does not depend on winning a race.
        if(final && backend)backend->SetSuspended(true);
        const bool written=(!mixer || (backend && backend->MixesOnGameThread()))?publish():mixer->WithExclusiveStorage(publish);
        const double end=NowMs();
        if(admitted || final)
            std::printf("[vita-studio85-log] final=%d admitted=%d ok=%d pending=%u dropped_rows=%u write_failures=%u flush_ms=%.3f\n",
                int(final),int(admitted),int(written),static_cast<unsigned>(studioLog.Pending()),
                studioLog.Dropped(),studioLog.FailedWrites(),end-start);
        if(!final && admitted) {
            char record[256];
            const int count=std::snprintf(record,sizeof record,
                "[vita-studio85-flush] after_id=%llu at_ms=%.3f flush_ms=%.3f ok=%d dropped_rows=%u write_failures=%u\n",
                static_cast<unsigned long long>(studioPresentId),start,end-start,int(written),
                studioLog.Dropped(),studioLog.FailedWrites());
            if(count>0 && static_cast<std::size_t>(count)<sizeof record)studioLog.Append(record,static_cast<std::size_t>(count));
        }
    };
#if defined(ODH_VITA_VITAGL)
    struct PendingGpuFrame {
        bool Ready=false,PixelsReady=false,Swapped=false,Passive=false,DeferredHudCapture=false;
        int Width=0,Height=0,Frame=-1,CursorX=-1,CursorY=-1;
        unsigned Hinted=0,Scanned=0;
        int64_t Tick=-1;
        int SimSpeed=-1;
        SDL_Rect Viewport{};
        std::shared_ptr<std::vector<uint32_t>> Pixels=std::make_shared<std::vector<uint32_t>>();
        std::optional<std::vector<uint8_t>> HudCoverage;
        std::optional<std::vector<odh::HudCellHint>> HudHints;
        std::shared_ptr<const odh::vita::HudFrame> Hud;
        std::shared_ptr<const simapp::native_hud::DrawList> NativeHud;
        std::shared_ptr<const FSO::LotView::PortableSceneFrame> World;
        std::optional<odh::CursorImage> Cursor;
        StudioObservation Observation;
        simapp::FramePresentation Scene;
        double CopyMs=0,PixelTransferMs=0,HudCaptureMs=0;
    } pendingGpu;
    odh::vita::HudFrameCache hudFrames;
    hudFrames.CompareBlocks=requestHudCells && executionFeature("vita-native-hud-blocks", glMarkerError);
    auto pipelineRow=[&](const char* row,int count,std::size_t capacity) {
        if(count>0 && std::size_t(count)<capacity)studioLog.Append(row,std::size_t(count));
        else studioLog.DropRow();
    };
    // Ordered camera input stops the continuous owner. The transition itself
    // has publication zero. Match the standalone job to its immediate or
    // deferred presentation by frame id, without enabling opcode tracing.
    const auto cameraTransition=[&](double ms) {
        if (!cameraPhases || !motionStartUs) return false;
        const double elapsed=ms-double(motionStartUs)/1000.0;
        return (elapsed>=5900 && elapsed<7900) || (elapsed>=15900 && elapsed<17900);
    };
    auto pipelinePresent=[&](int frameId,bool overlap,double start,double hudEnd,double drawEnd,
                            double swapEnd,double copyMs,double pixelTransferMs=0,bool swapped=false,
                            unsigned hinted=0,unsigned scanned=0,double hudCaptureMs=0) {
        const bool camera=cameraTransition(swapEnd);
        const bool studio=pipelineTrace && studioMetadata::StudioEnabled;
        if(!studio && !camera)return;
        const auto d=gpuPresenter->LastDrawTiming();
        char row[1024];
        const int count=std::snprintf(row,sizeof row,
            "[vita-pipeline-present] frame=%d overlap=%d begin=%.3f hud_end=%.3f draw_end=%.3f swap_end=%.3f copy_ms=%.3f pixel_transfer_ms=%.3f buffer_swapped=%d "
            "pose_stage_ms=%.3f scene_worker_ms=%.3f scene_wait_ms=%.3f scene_ms=%.3f atlas_ms=%.3f damage_ms=%.3f world_draw_ms=%.3f world_blit_ms=%.3f hud_blit_ms=%.3f cursor_ms=%.3f full=%d regions=%u display_refreshes=%u display_target=%u world_reused=%d stale_world=%d hud_hinted_cells=%u hud_scanned_cells=%u hud_capture_ms=%.3f native_hud_prepare_ms=%.3f native_hud_draw_ms=%.3f native_hud_sprites=%u native_hud_rects=%u native_hud_fallback=%d\n",
            frameId,int(overlap),start,hudEnd,drawEnd,swapEnd,copyMs,pixelTransferMs,int(swapped),
            d.PoseStage,d.SceneWorker,d.SceneWait,d.Scene,d.Atlas,d.Damage,d.WorldDraw,d.WorldBlit,d.HudBlit,d.Cursor,int(d.Full),d.Regions,displayRefreshes,displayTarget,int(d.Repeat),int(d.Stale),hinted,scanned,hudCaptureMs,d.NativeHudPrepare,d.NativeHudDraw,d.NativeHudSprites,d.NativeHudRects,int(d.NativeHudFallback));
        if (studio) pipelineRow(row,count,sizeof row);
        if (camera) {
            if (count>0 && size_t(count)<sizeof row) cameraPhaseLog.Append(row,size_t(count));
            else cameraPhaseLog.DropRow();
            if (d.Full || d.Atlas>=5) {
                const int n=std::snprintf(row,sizeof row,
                    "[vita-camera-atlas] frame=%d owners_ms=%.3f uploads=%d upload_ms=%.3f pages_before=%d pages_after=%d resets=%u placed_px=%zu\n",
                    frameId,d.ImageOwnersMs,d.AtlasUploads,d.AtlasUploadMs,d.PagesBefore,d.PagesAfter,d.AtlasResets,d.AtlasPixels);
                if (n>0 && size_t(n)<sizeof row) cameraPhaseLog.Append(row,size_t(n));
                else cameraPhaseLog.DropRow();
            }
        }
    };
#endif
    auto present = [&]() {
        const auto& canvas = app.DesktopCanvas();
        if (canvas.Width != canvasWidth || canvas.Height != canvasHeight) {
            if (vitaWidescreen) {
                mapAtlas.reset();
                canvasUpload.Invalidate();
                paintedImage=nullptr;
                canvasWidth=canvas.Width;canvasHeight=canvas.Height;
                texture.reset();texture.reset(createTexture());
                if(!texture){renderFailed=true;std::fprintf(stderr,"Vita canvas texture: %s\n",SDL_GetError());return;}
                portable.ResizeCanvas(canvasWidth,canvasHeight,cursorInput);
                presentationCanvasChanged=true;
                portable.LogGeometry("scene geometry");
            } else
            {
                renderFailed = true;
                std::fprintf(stderr, "desktop: engine returned unexpected canvas size %dx%d\n", canvas.Width, canvas.Height);
                return;
            }
        }
        const double uploadStarted = NowMs();
        bool atlasDrawn=false;
#if defined(ODH_VITA_VITAGL)
        double pipelineHudEnd=0;
#endif
        const auto studioBytesBefore=canvasUpload.bytes;
        auto studioBaseChange=odh::desktop::SdlCanvasUpload::BaseChange::Unknown;
        const auto* atlasFrame=app.MapAtlasFrame();
#if defined(ODH_VITA_VITAGL)
        if(gpuPresenter)atlasFrame=nullptr;
#endif
        if(const auto* frame=atlasFrame){
            try {
                const bool cursor=portable.Focused()&&!cursorInput.PointerCancelled;
                const auto viewport=portable.Canvas();
                atlasDrawn=mapAtlas.Draw(renderer.get(),*frame,viewport.Box,
                    cursor?cursorInput.TouchX:-1,cursor?cursorInput.TouchY:-1,cursor?softwareCursor:nullptr,dvdBackdrop.get());
            }catch(const std::exception& error){std::fprintf(stderr,"Vita map atlas: %s\n",error.what());}
            canvasUpload.Invalidate();
            paintedImage=nullptr;
            if(atlasDrawn){
                ++mapAtlasFrames;mapAtlasMs+=NowMs()-uploadStarted;
                const auto& stages=mapAtlas.timings();
                mapAtlasStages.assets+=stages.assets;mapAtlasStages.patches+=stages.patches;
                mapAtlasStages.bind+=stages.bind;mapAtlasStages.sprites+=stages.sprites;
                mapAtlasStages.cursor+=stages.cursor;mapAtlasStages.resolve+=stages.resolve;mapAtlasStages.screen+=stages.screen;
            }
            else {
                std::fprintf(stderr,"Vita map atlas falling back to canvas: %s\n",SDL_GetError());
                mapAtlas.reset();app.MaterializeMapAtlas();app.EnableMapAtlas(false);
            }
        } else if(app.CurrentMode()!=simapp::App::Mode::Front)mapAtlas.reset();
        auto draw = [&](const odh::desktop::PortableCanvas& portableCanvas) {
#if defined(ODH_VITA_VITAGL)
            if (gpuPresenter) {
                const double hudUploadStart=NowMs();
                if (gpuPresenter->UsesDirectHud() && gpuPresenter->UploadHud(canvas.Px,canvas.Width,canvas.Height)) {
                    canvasUpload.bytes+=canvas.Px.size()*sizeof(Uint32);
                    studioBaseChange=odh::desktop::SdlCanvasUpload::BaseChange::Unknown;
                } else if (!canvasUpload.Upload(texture.get(),canvas.Px,canvas.Width,canvas.Height,false,&studioBaseChange))
                    return false;
                pipelineHudEnd=NowMs();
                vitaCanvasUploadMs+=pipelineHudEnd-hudUploadStart;
                const bool visible=portable.Focused()&&!cursorInput.PointerCancelled;
                gpuPresenter->SetNativeHud(canvas.NativeHud());
                return gpuPresenter->Draw(renderer.get(),texture.get(),dvdBackdrop.get(),portableCanvas.Box,
                    canvas.Width,canvas.Height,app.PortableWorldFrame(),
                    visible?softwareCursor:nullptr,cursorInput.TouchX,cursorInput.TouchY);
            }
#endif
            bool uploaded;
            SDL_Rect* paintedCursor = nullptr;
            bool drawCursor = portable.Enabled() && portable.Focused();
            {
                const bool keepCursor = drawCursor && !cursorInput.PointerCancelled && softwareCursor &&
                    softwareCursor == paintedImage && paintedPoint.x == cursorInput.TouchX &&
                    paintedPoint.y == cursorInput.TouchY;
                const double canvasStarted = NowMs();
                const auto bytesBefore = canvasUpload.bytes;
                uploaded = canvasUpload.Upload(texture.get(), canvas.Px, canvas.Width, canvas.Height, keepCursor,
                    FSO::Common::VitaVmMetadataTrace::StudioEnabled?&studioBaseChange:nullptr);
                const double canvasElapsed = NowMs() - canvasStarted;
                vitaCanvasUploadMs += canvasElapsed;
                if (lotTrace::Enabled) {
                    lotTrace::Canvas.Total += static_cast<std::uint64_t>(canvasElapsed * 1000 + 0.5);
                    ++lotTrace::Canvas.Calls;
                    if (uploaded && canvasUpload.bytes == bytesBefore) ++lotTrace::Canvas.NoOps;
                }
                paintedCursor = &canvasUpload.paintedCursor;
                drawCursor = drawCursor && paintedCursor->w == 0;
                paintedImage = softwareCursor;
                paintedPoint = {cursorInput.TouchX, cursorInput.TouchY};
            }
            const bool queued = uploaded && (!drawCursor || odh::desktop::SdlPortableInput::UploadCursor(
                       texture.get(), canvas.Px, canvas.Width, canvas.Height, cursorInput, softwareCursor, false, paintedCursor)) &&
                SDL_RenderClear(renderer.get()) == 0 && drawBackdrop(portableCanvas.Box) &&
                SDL_RenderCopy(renderer.get(), texture.get(), nullptr, portable.Enabled() ? &portableCanvas.Box : nullptr) == 0;
            return queued;
        };
        if (!atlasDrawn && !draw(portable.Enabled() ? portable.Canvas() : odh::desktop::PortableCanvas{})) {
            renderFailed = true;
            std::fprintf(stderr, "desktop: presentation failed: %s\n", SDL_GetError());
            return;
        }
        const double uploadDone = NowMs();
        auto submittedScene=app.DrawnFrame();
        if (app.CurrentMode()==simapp::App::Mode::Loading) submittedScene.scene=PresentationScene::Loading;
        presentDisplay(submittedScene,cadenceLedger.Active()?studioTick():-1,
            studioOrdinaryPresent?CadenceSource::Ordinary:CadenceSource::Callback,
            submittedScene.scene==PresentationScene::Lot && app.Lot()?app.Lot()->EffectiveSpeed():-1);
        const double studioSubmittedAt=(FSO::Common::VitaVmMetadataTrace::StudioEnabled||cadenceEnabled)?NowMs():0;
#if defined(ODH_VITA_VITAGL)
        if(gpuPresenter && studioOrdinaryPresent && (app.DrawnFrame().house==traceLot || cameraPhases))
            pipelinePresent(studioFrameId,false,uploadStarted,pipelineHudEnd,uploadDone,studioSubmittedAt,0);
#endif
        if (cadenceEnabled) {
            fullSubmittedAt = studioSubmittedAt;
            if (app.DrawnFrame().scene == simapp::FramePresentation::Scene::Loading ||
                app.CurrentMode() == simapp::App::Mode::Loading)
                cadenceLoading = true;
        }
        performance.Presentation(uploadDone - uploadStarted, NowMs() - uploadDone);
        if (FSO::Common::VitaVmMetadataTrace::StudioEnabled)
            studioReport(studioOrdinaryPresent?StudioPresentKind::Frame:StudioPresentKind::Callback,
                studioSubmittedAt,canvasUpload.bytes-studioBytesBefore,studioBaseChange);
        if (auto backend = simaudio::GameAudio::Get().Backend()) backend->Pump(0);
        // App::Present is also called by blocking loading progress callbacks.
        // Report presentations separately rather than inventing completed FPS.
        performanceReport("periodic");
    };
#if defined(ODH_VITA_VITAGL)
    // Present a completed frame while the worker owns the following App frame.
    // Every input comes from the frozen frame or main-thread renderer state.
    std::function<void(double)> sceneWaitPoll;
    auto presentPendingGpu = [&](const std::vector<uint32_t>* borrowed=nullptr,bool allowStale=false) {
        if(!pendingGpu.Ready)return true;
        auto& snapshot=pendingGpu;
        const bool staleAllowed=requestSceneMailbox && allowStale && snapshot.Passive;
        if(requestNonblockingScene && gpuPresenter->HasRetainedWorld() && lastSubmittedScene==snapshot.Scene) {
            const double began=NowMs();
            double lastPoll=began;
            unsigned repeats=0;
            try {
                while(!gpuPresenter->WorldReady(snapshot.World,staleAllowed)) {
                    const auto now=NowMs();
                    SDL_PumpEvents();
                    if(sceneWaitPoll)sceneWaitPoll(now-lastPoll);
                    lastPoll=now;
                    // Keep the previous complete HUD and world together
                    // until the camera's exact new scene is published.
                    if(!gpuPresenter->Draw(renderer.get(),texture.get(),dvdBackdrop.get(),snapshot.Viewport,
                        snapshot.Width,snapshot.Height,nullptr,snapshot.Cursor?&*snapshot.Cursor:nullptr,
                        snapshot.CursorX,snapshot.CursorY,false,true))return false;
                    presentDisplay(lastSubmittedScene,lastSubmittedTick,CadenceSource::Repeat,lastSubmittedSpeed);
                    ++repeats;
                }
            } catch(const std::exception& error) {
                std::fprintf(stderr,"[vita-native-scene] publication failed: %s\n",error.what());
                return false;
            }
            if(repeats && snapshot.Scene.lot_mode==0 && !snapshot.Scene.modal && snapshot.SimSpeed>0) {
                ++waitsMeasured.SceneEpisodes;waitsMeasured.SceneRepeats+=repeats;
                waitsMeasured.SceneMs+=NowMs()-began;
            }
        }
        // Borrowing is only permitted for a synchronous fallback before
        // starting the next worker job.
        const double start=NowMs();
        const auto bytesBefore=canvasUpload.bytes;
        auto change=odh::desktop::SdlCanvasUpload::BaseChange::Unknown;
        bool uploaded=false;
        try {
            if(snapshot.DeferredHudCapture) {
                // The game owner may already be advancing the next frame.
                // Both pixel storage and the coverage metadata belong to
                // this publication; the presentation thread never reads App.
                const auto& pixels=borrowed?*borrowed:*snapshot.Pixels;
                const double captureStarted=NowMs();
                try {
                    snapshot.Hud=hudFrames.Capture(pixels,snapshot.Width,snapshot.Height,
                        snapshot.HudCoverage?&*snapshot.HudCoverage:nullptr,
                        snapshot.HudHints?&*snapshot.HudHints:nullptr);
                    snapshot.Hinted=hudFrames.HintedLast;snapshot.Scanned=hudFrames.ScannedLast;
                } catch(const std::bad_alloc&) {
                    hudFrames.Reset();snapshot.Hud.reset();
                }
                snapshot.HudCaptureMs=NowMs()-captureStarted;
                snapshot.HudCoverage.reset();snapshot.HudHints.reset();
            }
            if(snapshot.Hud) {
                size_t bytes=0;bool unchanged=false;
                uploaded=gpuPresenter->UploadHudCells(snapshot.Hud,bytes,unchanged);
                if(uploaded) {
                    canvasUpload.bytes+=bytes;
                    change=unchanged?odh::desktop::SdlCanvasUpload::BaseChange::Unchanged:
                        odh::desktop::SdlCanvasUpload::BaseChange::Changed;
                } else if(!snapshot.DeferredHudCapture) snapshot.Hud->Rasterize(*snapshot.Pixels);
            }
            if(!uploaded) {
                const auto& pixels=borrowed?*borrowed:*snapshot.Pixels;
                if(gpuPresenter->UsesDirectHud() && gpuPresenter->UploadHud(pixels,snapshot.Width,snapshot.Height)) {
                    canvasUpload.bytes+=pixels.size()*sizeof(Uint32);
                    uploaded=true;
                } else uploaded=canvasUpload.Upload(texture.get(),pixels,snapshot.Width,snapshot.Height,false,&change);
            }
        } catch(const std::bad_alloc&) {
            std::fprintf(stderr,"[vita-native-hud] snapshot upload allocation failed\n");
            snapshot.Ready=false;snapshot.Hud.reset();return false;
        }
        const double hudEnd=NowMs();
        vitaCanvasUploadMs+=hudEnd-start;
        gpuPresenter->SetNativeHud(snapshot.NativeHud);
        gpuPresenter->InvalidateCursor();
        if(!uploaded || !gpuPresenter->Draw(renderer.get(),texture.get(),dvdBackdrop.get(),snapshot.Viewport,
            snapshot.Width,snapshot.Height,snapshot.World,snapshot.Cursor?&*snapshot.Cursor:nullptr,
            snapshot.CursorX,snapshot.CursorY,staleAllowed)) {
            snapshot.Ready=false;
            return false;
        }
        const double drawEnd=NowMs();
        presentDisplay(snapshot.Scene,snapshot.Tick,CadenceSource::Ordinary,snapshot.SimSpeed);
        const double submittedAt=NowMs();
        if(snapshot.Scene.house==traceLot || cameraPhases)
            pipelinePresent(snapshot.Frame,true,start,hudEnd,drawEnd,submittedAt,snapshot.CopyMs,snapshot.PixelTransferMs,snapshot.Swapped,snapshot.Hinted,snapshot.Scanned,snapshot.HudCaptureMs);
        performance.Presentation(drawEnd-start,submittedAt-drawEnd);
        if(cadenceEnabled) {
            fullSubmittedAt=submittedAt;
            noteCadence(snapshot.Scene,submittedAt);
        }
        studioReportObservation(StudioPresentKind::Frame,submittedAt,canvasUpload.bytes-bytesBefore,change,snapshot.Observation);
        snapshot.Ready=false;
        snapshot.World.reset();
        snapshot.Hud.reset();
        return true;
    };
    app.Present = [&] {
        if (simWorker && simWorker->OnWorkerThread())
            simWorker->Publish(app.DesktopCanvas(),app.PortableWorldFrame());
        else if (frameWorker && frameWorker->OnWorkerThread())
            frameWorker->Publish(app.DesktopCanvas(),app.PortableWorldFrame());
        else present();
    };
#else
    app.Present = present;
#endif
    simapp::App::Config config;
    std::shared_ptr<const FSO::Files::VitaSpritePayloadCache> warmScenePayloads;
    config.DataRoot = options.data.generic_string();
    config.ResourcePatchRoot = options.patches.generic_string();
    config.SaveRoot = options.saves.generic_string();
    config.CacheDir = options.cache.generic_string();
    config.LanguageCode = options.language;
    if (nativeLotSpritePrefetch)
        config.PreparePortableLotResources=odh::vita::PrepareLotSpritePayloads;
#if defined(ODH_VITA_VITAGL)
    FSO::LotView::PortableTerrainWork::RecolorSinglePixelBlades =
        executionFeature("vita-native-blade-coverage", traceMarkerError);
    FSO::LotView::PortableTerrainWork::ClipTerrainRows =
        executionFeature("vita-native-terrain-rows", traceMarkerError);
    FSO::LotView::PortableCameraWork::StreamMovingGroups =
        executionFeature("vita-native-camera-stream",traceMarkerError);
    const bool prepareSocialResources = executionFeature("vita-native-interaction-resources", traceMarkerError);
    if (nativeObjectReadAhead || prepareSocialResources) {
        config.PreparePortableLotResources = [&, remaining = 2u](simapp::LotSession& lot) mutable {
            if (nativeLotSpritePrefetch) odh::vita::PrepareLotSpritePayloads(lot);
            if (nativeObjectReadAhead) {
                if (readObjects) {
                    nativeObjectReadAhead->Bind(lot, warmMagicStaff, warmMagicShow);
                    if (warmResidentVisitors) nativeObjectReadAhead->PrepareResidentVisitors(lot);
                } else nativeObjectReadAhead->Clear();
                if (readPetEffects) nativeObjectReadAhead->PreparePetEffects(lot);
                if (readFame) nativeObjectReadAhead->PrepareFameResources(lot,warmFame);
            }
            // The provider owns decoded definitions for the session. Bound
            // speculative additions across visits, as well as per loading screen.
            if (prepareSocialResources && remaining && odh::vita::PrepareInteractionResource(lot)) --remaining;
        };
    }
#endif
    if (executionFeature("vita-native-load-catalog",traceMarkerError)) {
        const auto prepare=config.PreparePortableLotResources;
        const bool warmEditPanel = privateMeasurement &&
            probeMarker("vita-native-load-edit-panel", traceMarkerError);
        config.PreparePortableLotResources=[prepare,warmEditPanel](simapp::LotSession& lot) {
            if (prepare) prepare(lot);
            else FSO::Files::WarmVitaSpritePayloadCache(lot.HouseNumber);
            // Use the existing catalog on the owner during loading. Its loose
            // objects, overlays and special entries must follow normal rules.
            auto* content=FSO::Content::Content::Get();
            if (content && content->WorldObjects && !simapp::UICatalog::Get().Ready())
                simapp::UICatalog::Get().Init(content->CacheDir.empty() ? content->SimsCompleteDir : content->CacheDir);
            if (warmEditPanel && lot.CanEditLot())
                odh::vita::WarmEditPanel(simapp::UIGraphics::Get());
        };
    }
    if (benchmarkFixture && !benchmarkNaturalCamera &&
        (benchmarkLotSeed || probeMarker("vita-native-load-final-camera", displayPacingError))) {
        const auto prepareCamera = [&](simapp::LotSession& lot, const char* phase) {
            if (benchmarkCentered || lot.HouseNumber!=benchmarkHouse) return;
            auto& camera=lot.World()->State;
            if (benchmarkLotSeed) {
                for (int i=0;i<4 && int(camera.Rotation())!=benchmarkRotation;++i)lot.Rotate(1);
                for (int i=0;i<3 && lot.DisplayZoom()!=benchmarkZoom;++i)lot.Zoom(lot.DisplayZoom()<benchmarkZoom?1:-1);
            }
            if (benchmarkWalls>=0 && lot.WallsMode!=benchmarkWalls)lot.SetWallsMode(benchmarkWalls);
            const st::Vector2 center(benchmarkX,benchmarkY);
            if (camera.CenterTile()!=center) camera.CenterTile(center);
            if (!benchmarkCameraPrepared) {
                auto* vm=lot.VM();
                auto event=vm->OnTS1Event;
                vm->OnTS1Event=[event](int32_t code,int32_t value) {
                    using Travel=FSO::SimAntics::Engine::Utils::VMTS1Travel;
                    if(code!=Travel::EventCameraFocus && code!=Travel::EventAutomaticCameraFocus && event)event(code,value);
                };
                benchmarkCameraPrepared=true;
            }
            std::printf("[vita-benchmark-loading-camera] at_ms=%.3f house=%d phase=%s family=%u selected=%d rotation=%d zoom=%d x=%.6f y=%.6f walls=%d\n",
                NowMs(),lot.HouseNumber,phase,unsigned(lot.Family.size()),int(lot.SelectedSim()!=nullptr),
                int(camera.Rotation()),lot.DisplayZoom(),camera.CenterTile().X,camera.CenterTile().Y,lot.WallsMode);
        };
        config.PreparePortableLotView=[&,prepareCamera](simapp::LotSession& lot) {
            if (benchmarkAuthoredClock && lot.HouseNumber==benchmarkHouse && !benchmarkCentered) {
                using FSO::Files::Formats::IFF::Chunks::SIMI;
                auto* house=lot.LoadedHouseResource();
                const auto* simi=house?house->Get<SIMI>(1):nullptr;
                auto* vm=lot.VM();
                auto& context=*vm->Context;
                auto& clock=*context.Clock;
                if (!simi || !odh::vita::SetBenchmarkAuthoredClock(clock,simi->GlobalData))
                    throw std::runtime_error("Invalid authored clock for the Vita fixture lot");
                vm->SetGlobalValue(0,int16_t(clock.Hours));
                vm->SetGlobalValue(4,int16_t(clock.TimeOfDay()));
                vm->SetGlobalValue(5,int16_t(clock.Minutes));
                vm->SetGlobalValue(6,int16_t(clock.Seconds()));
                if (auto* architecture=context.Architecture()) {
                    const int seconds=clock.Hours*3600+clock.Minutes*60+clock.Seconds();
                    architecture->SetTimeOfDay(seconds/86400.0);
                    context.ObserveSpatialPeriod();
                }
                std::printf("[vita-benchmark-authored-clock] house=%d time=%02d:%02d:%02d tick=%lld\n",
                    lot.HouseNumber,clock.Hours,clock.Minutes,clock.Seconds(),static_cast<long long>(clock.Ticks));
            }
            prepareCamera(lot,"initial");
        };
        config.FinalizePortableLotView=[&,prepareCamera](simapp::LotSession& lot) {
            prepareCamera(lot,"final");
        };
    }
    config.Desktop = true;
    config.PortableControls = portable.Enabled();
    std::error_code travelArtMarkerError;
    config.PortableTravelLoadingVariants = featureEnabled("vita-native-travel-loading-art", travelArtMarkerError);
    config.LotOpenProbe = [](FSO::SimAntics::LotOpenPhase phase, int house, uint32_t detail) noexcept {
#if defined(ODH_VITA_PSP2_TOOLING)
        std::printf("[vita-lot-open] phase=%d house=%d detail=%u\n", static_cast<int>(phase), house, unsigned(detail));
        std::fflush(stdout);
#else
        if (auto* log = ActiveSessionLog()) odh::console::NoteLot(*log, phase, house, detail);
#endif
    };
    config.SaveProbe = [](int house, bool saved, std::string_view error) noexcept {
#if defined(ODH_VITA_PSP2_TOOLING)
        std::printf("[vita-save] house=%d saved=%d error=%.*s\n", house, int(saved),
                    static_cast<int>(error.size()), error.empty() ? "" : error.data());
        std::fflush(stdout);
#else
        if (auto* log = ActiveSessionLog()) odh::console::NotePlayerSave(*log, house, saved, error);
#endif
    };
    // AppMgr's firmware 3.60 ABI exposes a system UI overlay while the
    // application is still running. Poll at most ten times per second.
    constexpr uint32_t vitaAppStateVersion = 0x03600011;
    SceAppMgrAppState vitaAppState{};
    config.HostFocusEvents = _sceAppMgrGetAppState(&vitaAppState, sizeof(vitaAppState), vitaAppStateVersion) == 0;
    bool vitaHaveFocusState = config.HostFocusEvents;
    bool vitaOverlay = vitaHaveFocusState && vitaAppState.isSystemUiOverlaid;
    double nextVitaAppState = 0;
    config.DesktopWidth = options.width;
    config.DesktopHeight = options.height;
    if(vitaWidescreen){config.DesktopLotWidth=960;config.DesktopLotHeight=540;}
    config.InitAudio = [&](bool loading, int musicVolume) {
        ConsoleStage("audio-init-begin");
        if (!options.silent) {
            simaudio::GameAudio::Config audioConfig;
            audioConfig.DataRoot = options.data.generic_string();
            audioConfig.OutputRate = 48000;
            audioConfig.MusicVolume = simapp::front::OriginalVolumeGain(musicVolume);
#if defined(ODH_VITA_VITAGL)
            simaudio::GameAudio::Get().Init(audioConfig,std::make_unique<odh::desktop::SdlAudio>(
                odh::desktop::SdlAudio::DefaultMode,vitaSchedulingActive?odh::vita::scheduling::ConfigureAudioThread:
                    pipelineTrace?odh::vita::scheduling::ObserveAudioThread:nullptr),loading);
#else
            simaudio::GameAudio::Get().Init(audioConfig, std::make_unique<odh::desktop::SdlAudio>(), loading);
#endif
        }
        ConsoleStage("audio-init-end");
    };
    config.SkipIntro = options.skipIntro;
    config.NowMs = NowMs;
    config.PortableOwnerDeadlineReached = [](double deadlineMs) {
        return NowMs() >= deadlineMs;
    };
    // Like the 3DS host, yield between complete VM updates. An overloaded
    // lot must service input and audio before trying to catch up again.
    config.VMBudgetMs = 14.0;
#if defined(ODH_VITA_VITAGL)
    if(requestContinuousLife) config.VMBudgetMs=20.0;
    config.PublishResumedTick = requestSimThread && privateMeasurement &&
        probeMarker("vita-native-publish-resumed", traceMarkerError);
#endif
    std::printf("[portable-perf] VM budget %.0f ms per frame\n", config.VMBudgetMs);
    std::error_code pacingError;
    config.PortableFramePacing = !localMarkerEnabled("portable-frame-pacing-off", pacingError);
    config.PortableSimulationDebt = config.PortableFramePacing &&
        !localMarkerEnabled("portable-frame-debt-off", pacingError);
    std::printf("[portable-perf] cooperative TS1 pacing=%d bounded debt=%d\n",
                int(config.PortableFramePacing), int(config.PortableSimulationDebt));
    std::error_code lotResolutionError;
    config.HalfResolutionLot = fs::is_regular_file(options.saves / "reduced-lot-resolution", lotResolutionError);
#if defined(ODH_VITA_VITAGL)
    if (requestGpuWorld && !config.HalfResolutionLot) {
        gpuPresenter=std::make_unique<odh::vita::GpuPresenter>();
        std::string error;
        if(!gpuPresenter->Init(error)) {
            std::fprintf(stderr,"[vita-gpu-world] initialization failed: %s\n",error.c_str());
            gpuPresenter.reset();
        } else {
            config.PortableGpuWorld=true;
            config.PortableNativeCensor=featureEnabled("vita-native-censor", pacingError);
            std::printf("[vita-native-censor] enabled=%d\n",int(config.PortableNativeCensor));
            config.PortablePoseBudget=featureEnabled("vita-gpu-pose-budget", pacingError);
            const bool preparedPoseGeometry=featureEnabled("vita-native-pose-prepared", pacingError);
            config.PortableOffscreenModel=featureEnabled("vita-native-offscreen-model", pacingError);
            std::printf("[vita-native-offscreen-model] enabled=%d\n",int(config.PortableOffscreenModel));
            config.PortablePreparedObjects=featureEnabled("vita-native-prepared-objects", pacingError);
            config.PortableSpriteGroups=featureEnabled("vita-native-world-sprite-groups", pacingError);
            simapp::PortableEditScene = config.PortableSpriteGroups &&
                executionFeature("vita-native-edit-scene", traceMarkerError);
            config.PortableNativeStaticRoles=featureEnabled("vita-native-static-roles", pacingError);
#if defined(ODH_VITA_TERRAIN_STRIPS)
            FSO::LotView::PortableSceneCollector::UseEditGround = simapp::PortableEditScene &&
                executionFeature("vita-native-edit-ground", pacingError);
            FSO::LotView::PortableSceneCollector::PrepareZoomGround = zoomPayloads &&
                executionFeature("vita-native-entry-ground", pacingError);
            FSO::LotView::PortableTerrainWork::PrepareEditPair =
                FSO::LotView::PortableSceneCollector::UseEditGround &&
                FSO::LotView::PortableSceneCollector::PrepareZoomGround &&
                executionFeature("vita-native-entry-edit-pair", pacingError);
            FSO::LotView::PortableTerrainWork::KeepEntryViews =
                FSO::LotView::PortableTerrainWork::PrepareEditPair &&
                executionFeature("vita-native-entry-views", pacingError);
            const bool terrainStrips=
                executionFeature("vita-native-retained-owner-terrain",pacingError);
            FSO::LotView::PortableSceneCollector::UseTerrainStrips=terrainStrips;
            FSO::LotView::PortableSceneCollector::UseRetainedCameraPan=terrainStrips &&
                executionFeature("vita-native-retained-camera-pan",pacingError);
            FSO::LotView::PortableSceneCollector::UseRollingTerrain =
                FSO::LotView::PortableSceneCollector::UseRetainedCameraPan &&
                executionFeature("vita-native-rolling-terrain",pacingError);
            if (FSO::LotView::PortableSceneCollector::UseRetainedCameraPan)
                std::puts("[vita-camera] retained terrain and object appearances enabled");
            gpuPresenter->EnableTerrainTransfer(terrainStrips,
                FSO::LotView::PortableSceneCollector::UseRetainedCameraPan &&
                executionFeature("vita-native-camera-layer",pacingError));
#endif
            config.PortableReuseTerrainOnRoomLight=
                executionFeature("vita-native-reuse-terrain-on-room-light",pacingError);
            if (config.PortableReuseTerrainOnRoomLight)
                std::puts("[vita-native-terrain] reuse on room light enabled");
            config.PortableSurfaceLighting=featureEnabled("vita-native-surface-lighting", pacingError);
            gpuPresenter->EnableInvalidSpriteSkip(
                localMarkerEnabled("vita-native-skip-invalid-sprites", pacingError));
            gpuPresenter->EnableGroupedDamage(featureEnabled("vita-native-grouped-damage", pacingError));
            const bool rawObjects=featureEnabled("vita-native-deferred-sprites", pacingError);
            const bool ownedObjectGroups=requestOwnedObjectGroups && requestImageLifetime && rawObjects;
            if (featureEnabled("vita-native-deferred-poses", pacingError) &&
                gpuPresenter->EnableDeferredPoses(featureEnabled("vita-native-scene-worker", pacingError),
                    featureEnabled("vita-native-avatar-mesh-cache", pacingError),requestSceneMailbox,requestImageLifetime,preparedPoseGeometry,ownedObjectGroups,zoomPayloads,
                    zoomPayloads && executionFeature("vita-native-zoom-atlas",pacingError),
                    zoomPayloads && executionFeature("vita-native-compact-atlas",pacingError))) {
                config.PortableAvatarReadModel=true;
                config.PortableRawObjects=rawObjects;
                config.PortableRawInstances=ownedObjectGroups && featureEnabled("vita-native-instance-templates", pacingError);
                config.PortableSnapshotVersions=featureEnabled("vita-native-snapshot-versions", pacingError);
                std::printf("[vita-native-snapshot-versions] enabled=%d\n",int(config.PortableSnapshotVersions));
                std::printf("[vita-native-instance-templates] enabled=%d\n",int(config.PortableRawInstances));
                std::printf("[vita-native-sprite-stage] deferred_objects=%d\n",int(config.PortableRawObjects));
                requestGpuWorkerPlan=false;
                std::printf("[vita-native-pose-stage] scene plan follows native geometry; game worker publishes snapshots\n");
            } else if (localMarkerEnabled("vita-native-pose-pool", pacingError)) {
                try {
                    auto pool=std::make_shared<odh::vita::PosePool>(preparedPoseGeometry);
                    std::printf("[vita-native-poses] workers=%u caller=1\n",pool->WorkerCount());
                    config.PortablePoses=[pool](const auto& input,auto& output) { pool->Build(input,output); };
                } catch (const std::bad_alloc&) {
                    std::fprintf(stderr,"[vita-native-poses] allocation failed; keeping the existing pose path\n");
                }
            }
            gpuPresenter->EnableProfile(FSO::Common::VitaVmMetadataTrace::StudioEnabled || cameraPhases);
            gpuPresenter->EnableDirectHud(featureEnabled("vita-gpu-direct-hud", pacingError));
            gpuPresenter->EnableHudLifetimeRing(requestHudCells || featureEnabled("vita-native-hud-lifetime-ring", pacingError));
            if(requestHudCells)std::printf("[vita-native-hud] immutable HUD cells enabled\n");
            const bool sharedSpritePayloads=config.PortableRawInstances &&
                (zoomPayloads || featureEnabled("vita-native-shared-sprite-payloads", pacingError));
            if (sharedSpritePayloads) config.PreparePortableSceneResources=[&, warmMasks=warmLightMasks && config.PortableSurfaceLighting](simapp::LotSession& lot) {
                if (warmMasks) {
                    if (auto* content=FSO::Content::Content::Get())
                        lot.World()->Get2DWorld().WarmLightMasks(content->BasePath);
                }
                warmScenePayloads=odh::vita::PrepareSharedSpritePayloads(lot,zoomPayloads,keepZoomFloors);
                std::shared_ptr<const std::vector<FSO::LotView::PortableRawSprite>> warmZoomSprites;
                if (zoomPayloads && warmScenePayloads) {
                    try { warmZoomSprites=odh::vita::DiscoverZoomSprites(lot,*warmScenePayloads); }
                    catch (const std::exception&) { warmZoomSprites.reset(); }
                }
                lot.World()->SetPortableWarmPayloads(warmScenePayloads,std::move(warmZoomSprites));
                if (zoomPayloads) warmScenePayloads.reset();
            };
            config.PortableWarmFinalEntry = featureEnabled("vita-native-final-entry-warm", pacingError);
            config.PortableArrivalSetup = config.PortableWarmFinalEntry && requestContinuousLife &&
                privateMeasurement && probeMarker("vita-native-arrival-setup", traceMarkerError);
            config.WarmPortableGpu=[&,sharedSpritePayloads](auto frame){
                if (sharedSpritePayloads && warmScenePayloads) {
                    try {
                        auto prepared=std::make_shared<FSO::LotView::PortableSceneFrame>(*frame);
                        prepared->WarmSpritePayloads=std::move(warmScenePayloads);
                        frame=std::move(prepared);
                    } catch (const std::bad_alloc&) {warmScenePayloads.reset();}
                }
                if (nativeRotationSpritePrefetch && !sharedSpritePayloads && app.Session())
                    odh::vita::PrepareRotationSpritePayloads(*app.Session());
                if(simWorker&&simWorker->OnWorkerThread()) {
                    simWorker->PublishWarm(std::move(frame));return true;
                }
                if(frameWorker&&frameWorker->OnWorkerThread()) {
                    frameWorker->PublishWarm(std::move(frame));return true;
                }
                return gpuPresenter->Prepare(std::move(frame));
            };
            config.ReleasePortableGpu=[&]{
                if(simWorker&&simWorker->OnWorkerThread())simWorker->RequestRelease();
                else if(frameWorker&&frameWorker->OnWorkerThread())frameWorker->RequestRelease();
                else if(gpuPresenter)gpuPresenter->ResetWorld();
            };
            app.EnableMapAtlas(false);
            std::printf("[vita-gpu-world] portable retained scene enabled\n");
            if (!localMarkerEnabled("portable-frame-worker-off", pacingError)) {
                frameWorker=std::make_unique<odh::vita::FrameWorker>(
                    requestGpuSemaphore || (requestNativeSimulation && requestGpuOverlap),requestGpuScheduling);
                if (!frameWorker->Available()) {
                    std::fprintf(stderr,"[portable-worker] pthread unavailable; inline frame mode\n");
                    frameWorker.reset();
                } else {
                    if(requestGpuScheduling) {
                        const int rc=odh::vita::scheduling::PinCurrent(SCE_KERNEL_CPU_MASK_USER_0);
                        vitaSchedulingActive=true;
                        std::printf("[portable-worker] main affinity request=0x%x rc=0x%x\n",
                            unsigned(SCE_KERNEL_CPU_MASK_USER_0),unsigned(rc));
                    }
                    std::printf("[portable-worker] snapshot presentation enabled overlap=%d pipeline_trace=%d semaphore=%d buffer_swap=%d scheduling=%d\n",
                        int(requestGpuOverlap),int(pipelineTrace),int(frameWorker->UsesKernelSemaphore()),int(requestGpuBufferSwap),int(vitaSchedulingActive));
                }
            }
            if (requestNativeSimulation && requestGpuOverlap && frameWorker) {
                if (frameWorker->UsesKernelSemaphore()) {
                    simWorker=frameWorker.get();
                    config.PortableDeferredSimulation=true;
                    config.PortableSimulationBatchMs=20.0;
                    std::printf("[vita-native-sim] permanent simulation owner enabled batch_ms=20\n");
                }
            }
        }
    }
#endif
    std::printf("[portable-perf] Vita lot resolution preset: %s\n",
                config.HalfResolutionLot ? "reduced" : "native");
    config.LogSteps = true;
    config.MemInfo = ConsoleMemoryInfo; // existing flushed load-step/progress/heartbeat lines
    ConsoleStage("app-init-begin");
    if(benchmarkFixture) {
        FSO::SimAntics::VMContext::DebugSeed=123456;
        FSO::Common::TS1::NaturalPersonCRTStream().State=0x12345678;
    }
    const bool recordBatches = benchmarkFixture && benchmarkLotSeed && cadenceLedger.Active();
    // The authored clock is optional outside Magic Town. All private seeded
    // scenarios need the on-lot identities, even when using a save's clock.
    if (recordBatches && !batchLedger.Start(config,privateMeasurement))
        throw std::runtime_error("Cannot allocate the private Vita batch ledger");
    const auto setBenchmarkSeed = [&](simapp::LotSession& lot) {
        auto* vm=lot.VM();
        vm->Context->RandomSeed=*benchmarkLotSeed;
        vm->Context->TS1SimulationRandomSeed=*benchmarkLotSeed;
        if (recordCamera) {
            motionSeed=vm->Context->RandomSeed;
            motionSimSeed=vm->Context->TS1SimulationRandomSeed;
            motionSeedTick.store(vm->Context->Clock->Ticks,std::memory_order_release);
        }
        if (recordBatches) batchLedger.Begin(lot);
    };
    const auto reportBenchmarkStart = [&](simapp::LotSession& lot) {
        const auto* vm=lot.VM();
        const auto& camera=lot.World()->State;
        if(benchmarkLotSeed)
            std::printf("[vita-benchmark-ready] at_ms=%.3f house=%d tick=%lld seed=%llu sim_seed=%llu\n",
                NowMs(),benchmarkHouse,static_cast<long long>(vm->Context->Clock->Ticks),
                static_cast<unsigned long long>(vm->Context->RandomSeed),
                static_cast<unsigned long long>(vm->Context->TS1SimulationRandomSeed));
        std::printf("[vita-benchmark-camera-ready] natural=%d prepared=%d rotation=%d zoom=%d x=%.6f y=%.6f walls=%d\n",
            int(benchmarkNaturalCamera),int(benchmarkCameraPrepared),int(camera.Rotation()),lot.DisplayZoom(),
            camera.CenterTile().X,camera.CenterTile().Y,lot.WallsMode);
        if (benchmarkAuthoredClock) {
            const auto& clock=*vm->Context->Clock;
            std::printf("[vita-benchmark-clock-ready] house=%d time=%02d:%02d:%02d tick=%lld\n",
                lot.HouseNumber,clock.Hours,clock.Minutes,clock.Seconds(),static_cast<long long>(clock.Ticks));
        }
    };
    if (benchmarkLeadTicks) {
        if (!recordBatches) throw std::runtime_error("A delayed Vita benchmark requires the private cadence ledger");
        const auto prepareLotView=config.PreparePortableLotView;
        config.PreparePortableLotView=[&,prepareLotView](simapp::LotSession& lot) {
            if (prepareLotView) prepareLotView(lot);
            // Include the arrival before the seeded window without scanning
            // the population until the existing completed-tick boundary.
            if (!benchmarkCentered && lot.HouseNumber==benchmarkHouse) {
                // Count ticks prepared during loading toward the same lead.
                // Finalizing the camera happens after those ticks.
                benchmarkSeedTick=lot.VM()->Context->Clock->Ticks+benchmarkLeadTicks;
                batchLedger.BeginPhases();
            }
        };
        const auto recordTick=config.CompletedTick;
        config.CompletedTick=[&,recordTick](simapp::LotSession& lot) {
            if (!benchmarkCentered && lot.HouseNumber==benchmarkHouse && benchmarkSeedTick>=0 &&
                lot.VM()->Context->Clock->Ticks==benchmarkSeedTick && lot.SelectedSim()) {
                // The VM owner has completed this tick. Seed before a
                // second tick in the batch can consume random values.
                setBenchmarkSeed(lot);
                reportBenchmarkStart(lot);
                benchmarkCentered=true;
                return;
            }
            recordTick(lot);
        };
    }
    if (!app.Init(config)) throw std::runtime_error("Game initialization failed; inspect preceding log entries.");
#if defined(ODH_VITA_VITAGL)
    static_assert(simapp::Canvas::HudCellWidth==odh::vita::HudFrame::CellWidth &&
        simapp::Canvas::HudCellHeight==odh::vita::HudFrame::CellHeight);
    app.EnablePortableHudCoverage(requestHudCells && requestHudCoverage);
    app.EnablePortableHudPackets(requestHudCells && requestHudCoverage && requestHudPackets);
    app.EnablePortableNativeHud(gpuPresenter && requestNativeHudList);
    simapp::native_hud::NarrowResidualCoverage=gpuPresenter && requestNativeHudList &&
        requestHudCells && requestHudCoverage && !requestHudPackets && requestNarrowHudCoverage;
    if(simapp::native_hud::NarrowResidualCoverage)
        std::printf("[vita-native-hud] narrow residual coverage enabled\n");
    if(gpuPresenter && requestNativeHudList)std::printf("[vita-native-hud] authored sprite list enabled\n");
    if(requestHudCells && requestHudCoverage && requestHudPackets)
        std::printf("[vita-native-hud] immutable panel packets enabled\n");
    if(requestHudCells && requestHudCoverage)std::printf("[vita-native-hud] drawing coverage enabled\n");
    if(requestDeferredHudCapture)std::printf("[vita-native-hud] deferred packet capture enabled\n");
    if(requestNonblockingScene)std::printf("[vita-native-scene] nonblocking exact publication enabled\n");
#endif
    ConsoleStage("app-init-end");
    // Mobile and console SDL backends open a software keyboard on StartTextInput.
    // Request it only while the engine has a focused text field.
    const bool softwareKeyboard = SDL_HasScreenKeyboardSupport() == SDL_TRUE;
    // Desktop text events stay enabled so typing queued just after a click is retained.
    if (softwareKeyboard) SDL_StopTextInput();
    else SDL_StartTextInput();
    bool textInputActive = !softwareKeyboard;
    odh::desktop::SdlConsoleKeyboard consoleKeyboard;

    double last = NowMs();
    using InputKind=odh::desktop::InputSequence::Kind;
    odh::desktop::InputSequence inputs;
    simapp::AppInput state;
    state.DesktopPointer=true;state.TouchX=state.TouchY=-1;portable.InitialState(state);
    std::array<bool,SDL_NUM_SCANCODES> keyboard{};
    bool suppressPrimary=false,suppressSecondary=false;
    // The neighbourhood precedes LotScreen, which used to initialize this
    // service only after entering a house. Native cursor misses are cached,
    // so bind the validated installation before the first pointer selection.
    simapp::UIGraphics::Get().Init(options.data.generic_string());
    odh::desktop::SdlOriginalCursor originalCursor;
    const bool traceInput=std::getenv("ODH_TRACE_INPUT")!=nullptr;
    unsigned traceLines=0;
    const Uint32 windowId=SDL_GetWindowID(window.get());
    auto resetCapture=[&](const char* reason, bool touchStreamInterrupted = false) {
        if(traceInput && traceLines++<256)std::printf("[desktop-input] cancel=%s queued=%zu observedHeld=%d\n",reason,inputs.Pending(),int(state.Touching));
        suppressPrimary=suppressPrimary || state.Touching;
        suppressSecondary=suppressSecondary || state.MouseRightHeld;
        inputs.Cancel();keyboard.fill(false);portable.Reset(state,touchStreamInterrupted);
        state=simapp::AppInput();state.DesktopPointer=true;state.TouchX=state.TouchY=-1;
    };
    const auto nativeFocused = [&] {
        return !vitaOverlay;
    };
    bool wasNativeFocused = true;
    const auto syncNativeFocus = [&] {
        const bool focused = nativeFocused();
        if (wasNativeFocused && !focused) resetCapture("console system focus lost", true);
        wasNativeFocused = focused;
        app.SetHostFocused(focused);
    };
    const auto inputFocused = [&] {
        if (!nativeFocused()) return false;
        return portable.Enabled() ? portable.Focused() : SDL_GetKeyboardFocus() == window.get();
    };
#if defined(ODH_VITA_VITAGL)
    sceneWaitPoll=[&](double elapsed){portable.Frame(elapsed,state,inputs,inputFocused());};
#endif
    auto keyboardState=[&](SDL_Keymod modifiers) {
        state.DesktopCtrl=(modifiers&KMOD_CTRL)!=0;
        portable.SetKeyboardShift(state,(modifiers&KMOD_SHIFT)!=0);
        state.CircleX=float(keyboard[SDL_SCANCODE_RIGHT])-float(keyboard[SDL_SCANCODE_LEFT]);
        state.CircleY=float(keyboard[SDL_SCANCODE_UP])-float(keyboard[SDL_SCANCODE_DOWN]);
    };
    int frame = 0;
    simapp::FramePresentation lastPresented;
    bool havePresented = false;
    while (!app.QuitRequested && !renderFailed) {
#if defined(ODH_VITA_R2_PREVIEW)
        if (benchmarkComplete) break;
#endif
        const double begin = NowMs();
        studioFrameId=frame;
        if (begin >= nextVitaAppState) {
            nextVitaAppState = begin + 100;
            if (_sceAppMgrGetAppState(&vitaAppState, sizeof(vitaAppState), vitaAppStateVersion) == 0) {
                vitaOverlay = vitaAppState.isSystemUiOverlaid;
                if (!vitaHaveFocusState) {
                    vitaHaveFocusState = true;
                    app.SetHostFocusEventsAvailable(true);
                    std::printf("[vita-appmgr] focus state recovered after startup\n");
                }
            }
        }
        if(inputDiagnostics.LastPoll>0)
            inputDiagnostics.MaxPollGap=std::max(inputDiagnostics.MaxPollGap,begin-inputDiagnostics.LastPoll);
        inputDiagnostics.LastPoll=begin;++inputDiagnostics.Polls;
        inputs.BeginPoll();
        syncNativeFocus();
        inputs.SetFocused(inputFocused());
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_RENDER_DEVICE_RESET) recreateScreenTexture();
            if(event.type==SDL_RENDER_DEVICE_RESET || event.type==SDL_RENDER_TARGETS_RESET)
                canvasUpload.Invalidate();
            if(event.type==SDL_RENDER_DEVICE_RESET || event.type==SDL_RENDER_TARGETS_RESET)
                mapAtlas.reset();
            inputDiagnostics.QueuePeak=std::max(inputDiagnostics.QueuePeak,inputs.Pending());
            ++inputDiagnostics.Events;
            if(event.type==SDL_CONTROLLERAXISMOTION){
                ++inputDiagnostics.Axes;
                if(event.caxis.which==portable.ControllerId() &&
                   (event.caxis.axis==SDL_CONTROLLER_AXIS_RIGHTX||event.caxis.axis==SDL_CONTROLLER_AXIS_RIGHTY))
                    ++inputDiagnostics.RightStick;
            }
            if(event.type==SDL_FINGERDOWN||event.type==SDL_FINGERMOTION||event.type==SDL_FINGERUP){
                ++inputDiagnostics.Touches;
                const auto panel=odh::desktop::ClassifyVitaTouch(event.tfinger.touchId);
                if(panel==odh::desktop::VitaTouchPanel::Front)++inputDiagnostics.Front;
                else if(panel==odh::desktop::VitaTouchPanel::Rear)++inputDiagnostics.Rear;
            }
            if(traceInput && traceLines<256 && (event.type==SDL_MOUSEBUTTONDOWN || event.type==SDL_MOUSEBUTTONUP)) {
                ++traceLines;
                std::printf("[desktop-input] SDL %s button=%u window=%u expected=%u xy=%d,%d discard=%d suppress=%d queued=%zu\n",
                    event.type==SDL_MOUSEBUTTONDOWN?"down":"up",unsigned(event.button.button),event.button.windowID,windowId,
                    event.button.x,event.button.y,int(inputs.Discarding()),int(suppressPrimary),inputs.Pending());
            }
            // The system applet owns input until the restored field receives
            // its result. Queued buttons must not become lot or CAS commands.
            if (consoleKeyboard.Field() && event.type != SDL_QUIT && event.type != SDL_WINDOWEVENT) continue;
            // Device removal/background cancellation must be observed even if
            // the ordered input queue is discarding the rest of this poll.
            if(event.type==SDL_WINDOWEVENT&&(event.window.event==SDL_WINDOWEVENT_SIZE_CHANGED||event.window.event==SDL_WINDOWEVENT_RESIZED))
                portable.LogGeometry("window-size");
            constexpr bool continuousTerrain = false;
            if(portable.Handle(event,state,inputs,inputFocused(),app.WantsTextInput(),
                app.Lot()&&app.Lot()->Holder&&app.Lot()->Holder->Holding,app.PortableReadingArea(),
                [&](int x,int y){return app.AllowsPortableWorldTouch(x,y);},continuousTerrain,
                [&](int x,int y){return app.PortableQueueTouchTarget(x,y);},
                [&](int x,int y){return app.CapturePortableLiveTouch(x,y);}))continue;
            if(inputs.Discarding() && event.type!=SDL_QUIT)continue;
            switch (event.type) {
            case SDL_QUIT: inputs.Push(state,InputKind::Action,true);break;
            case SDL_KEYDOWN: {
                if(event.key.windowID!=windowId)break;
                const auto key=event.key.keysym.sym;
                const auto scan=event.key.keysym.scancode;
                if(scan>=0 && scan<SDL_NUM_SCANCODES)keyboard[scan]=true;
                const auto modifiers=static_cast<SDL_Keymod>(event.key.keysym.mod);
                const bool textOwner=app.WantsTextInput();
                const bool gameplay=odh::desktop::PlainGameplayKey(modifiers,textOwner);
                // Enter/Escape still belong to text fields and dialogs. Other
                // gameplay edges never leak out of modified typing shortcuts.
                const bool noChord=!(modifiers&(KMOD_CTRL|KMOD_ALT|KMOD_GUI));
                const bool punctuation=!textOwner && noChord &&
                    (key==SDLK_COMMA || key==SDLK_PERIOD || key==SDLK_BACKQUOTE);
                const bool dialogKey=noChord && (key==SDLK_RETURN || key==SDLK_KP_ENTER || key==SDLK_ESCAPE);
                const auto button=(gameplay || punctuation || dialogKey) ? Button(key) : 0u;
                state.Held|=button;
                const bool previousCtrl=state.DesktopCtrl;
                keyboardState(modifiers);
                auto input=state;
                if(!event.key.repeat)input.Down=button;
                input.DesktopAction=odh::desktop::OriginalHotkey(key,modifiers,event.key.repeat,textOwner);
                using Type=simapp::AppInput::TextEvent::Type;
                auto edit=[&](Type type,bool& flag) { flag=true;input.TextEvents.push_back({type,{}}); };
                switch(key) {
                case SDLK_BACKSPACE: edit(Type::Backspace,input.TextBackspace);break;
                case SDLK_DELETE: edit(Type::Delete,input.TextDelete);input.DesktopDelete=gameplay&&!event.key.repeat;break;
                case SDLK_HOME: edit(Type::Home,input.TextHome);break;
                case SDLK_END: edit(Type::End,input.TextEnd);break;
                case SDLK_LEFT: edit(Type::Left,input.TextLeft);break;
                case SDLK_RIGHT: edit(Type::Right,input.TextRight);break;
                case SDLK_RETURN: case SDLK_KP_ENTER:
                    edit(Type::Accept,input.TextAccept);
                    input.DesktopAccept=dialogKey&&!event.key.repeat&&!textOwner;
                    break;
                case SDLK_ESCAPE: edit(Type::Cancel,input.TextCancel);input.DesktopEscape=dialogKey&&!event.key.repeat;break;
                case SDLK_COMMA: input.DesktopRotateLeft=(gameplay||punctuation)&&!event.key.repeat;break;
                case SDLK_PERIOD: input.DesktopRotateRight=(gameplay||punctuation)&&!event.key.repeat;break;
                default: break;
                }
                const bool action=previousCtrl!=state.DesktopCtrl || input.Down ||
                    input.DesktopAction!=simapp::DesktopCommand::None || input.DesktopDelete || input.DesktopRotateLeft ||
                    input.DesktopRotateRight || input.TextAccept || input.TextCancel;
                const auto kind=action?InputKind::Action:input.TextEvents.empty()?InputKind::State:InputKind::Text;
                inputs.Push(std::move(input),kind);
                break;
            }
            case SDL_TEXTINPUT: {
                if(event.text.windowID!=windowId)break;
                auto input=state;
                input.TextUTF8=event.text.text;
                input.TextEvents.push_back({simapp::AppInput::TextEvent::Type::Insert,event.text.text});
                inputs.Push(std::move(input),InputKind::Text);
                break;
            }
            case SDL_KEYUP: {
                if(event.key.windowID!=windowId)break;
                if(event.key.keysym.scancode>=0 && event.key.keysym.scancode<SDL_NUM_SCANCODES)keyboard[event.key.keysym.scancode]=false;
                state.Held&=~Button(event.key.keysym.sym);
                const bool previousCtrl=state.DesktopCtrl;
                keyboardState(static_cast<SDL_Keymod>(event.key.keysym.mod));
                inputs.Push(state,previousCtrl!=state.DesktopCtrl?InputKind::Action:InputKind::State);
                break;
            }
            case SDL_MOUSEMOTION:
                if(event.motion.windowID!=windowId)break;
                // SDL_RenderSetLogicalSize already scales event coordinates.
                state.TouchX=event.motion.x;state.TouchY=event.motion.y;
                inputs.Push(state,InputKind::State);
                break;
            case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: {
                if(event.button.windowID!=windowId)break;
                state.TouchX=event.button.x;state.TouchY=event.button.y;
                const bool down=event.type==SDL_MOUSEBUTTONDOWN;
                auto input=state;
                if(event.button.button==SDL_BUTTON_LEFT) {
                    if(suppressPrimary) { if(!down)suppressPrimary=false;break; }
                    state.Touching=down;input.Touching=down;
                    input.TouchDown=down;input.TouchUp=!down;
                    inputs.Push(std::move(input),InputKind::Action);
                } else if(event.button.button==SDL_BUTTON_RIGHT) {
                    if(suppressSecondary) { if(!down)suppressSecondary=false;break; }
                    state.MouseRightHeld=down;input.MouseRightHeld=down;
                    input.MouseRightDown=down;input.MouseRightUp=!down;
                    inputs.Push(std::move(input),InputKind::Action);
                }
                break;
            }
            case SDL_MOUSEWHEEL: {
                if(event.wheel.windowID!=windowId)break;
                auto input=state;
                input.WheelY=event.wheel.direction==SDL_MOUSEWHEEL_FLIPPED?-event.wheel.y:event.wheel.y;
                inputs.Push(std::move(input),InputKind::Action);
                break;
            }
            case SDL_WINDOWEVENT:
                if(event.window.windowID==windowId &&
                   (event.window.event==SDL_WINDOWEVENT_FOCUS_LOST || event.window.event==SDL_WINDOWEVENT_LEAVE))
                    resetCapture("focus/pointer left window", event.window.event==SDL_WINDOWEVENT_FOCUS_LOST);
                break;
            default: break;
            }
        }
        // SDL's Switch event pump refreshes the libnx state.
        syncNativeFocus();
        inputs.SetFocused(inputFocused());
        if(inputs.TakeOverflow()) {
            std::fprintf(stderr,"desktop: input queue limit reached; stale input discarded and pointer capture cancelled\n");
            resetCapture("queue overflow");
        }
        consoleKeyboard.Poll();
        if (const auto& result = consoleKeyboard.Completed(); result && inputFocused() &&
            !inputs.Discarding() && !inputs.Pending()) {
            const auto field = app.ActiveConsoleTextField();
            if (field && field->Identity == consoleKeyboard.Field()) {
                simapp::AppInput text;
                text.DesktopPointer = true;
                text.TouchX = text.TouchY = -1;
                text.ConsoleText = *result;
                inputs.Push(std::move(text), InputKind::Action);
            }
            consoleKeyboard.Close();
        }
        if(!inputs.Discarding()) {
            // Sampling is only the final state packet, never a replacement for a
            // queued press/release position. Raw SDL_GetMouseState needs conversion.
            if(!portable.Enabled()){
            int mx=0,my=0;const auto mouse=SDL_GetMouseState(&mx,&my);
            if(!(mouse&SDL_BUTTON_LMASK))suppressPrimary=false;
            if(!(mouse&SDL_BUTTON_RMASK))suppressSecondary=false;
            if(SDL_GetMouseFocus()==window.get()) {
                float lx=0,ly=0;SDL_RenderWindowToLogical(renderer.get(),mx,my,&lx,&ly);
                state.TouchX=int(std::floor(lx));state.TouchY=int(std::floor(ly));
                if((state.Touching && !(mouse&SDL_BUTTON_LMASK)) ||
                   (state.MouseRightHeld && !(mouse&SDL_BUTTON_RMASK))) {
                    // A missing release (capture/focus change) cancels, never clicks.
                    resetCapture("sampled release before event");
                }
            } else {
                if(state.Touching || state.MouseRightHeld)resetCapture("pointer outside window");
                state.TouchX=state.TouchY=-1;
            }
            }
            if(SDL_GetKeyboardFocus()==window.get()) {
                const auto keys=SDL_GetKeyboardState(nullptr);
                for(size_t i=0;i<keyboard.size();++i)keyboard[i]=keys[i]!=0;
                keyboardState(SDL_GetModState());
            }
            bool acceptsPortableInput = inputFocused();
            acceptsPortableInput = acceptsPortableInput && !consoleKeyboard.Field();
            if(portable.Enabled())portable.Frame(begin-last,state,inputs,acceptsPortableInput,app.WantsTextInput());
            else inputs.Push(state,InputKind::State);
        }
        inputDiagnostics.QueuePeak=std::max(inputDiagnostics.QueuePeak,inputs.Pending());
        auto packet=inputs.Next();
        if (benchmarkNaturalCamera && loadingProbe.LoadingEnded && !loadingProbe.ProbePress &&
            inputFocused() && packet.Type==InputKind::Action && packet.Input.TouchDown &&
            lastSubmittedScene.scene==PresentationScene::Lot && lastSubmittedScene.house==benchmarkHouse &&
            lastSubmittedSpeed>0) {
            loadingProbe.ProbePress=NowMs();
            std::printf("[vita-loading-control-press] house=%d at_ms=%.3f x=%d y=%d\n",
                benchmarkHouse,loadingProbe.ProbePress,int(packet.Input.TouchX),int(packet.Input.TouchY));
        }
        if (benchmarkFixture && loadingProbe.LoadingEnded && !loadingProbe.InputDelivered && inputFocused() &&
            app.CurrentMode()==simapp::App::Mode::Live && app.DrawnFrame().scene==PresentationScene::Lot &&
            app.DrawnFrame().house==benchmarkHouse && !app.DrawnFrame().modal) {
            if (!loadingProbe.InputReady) {
                loadingProbe.InputReady=NowMs();
                std::printf("[vita-loading-input-ready] house=%d at_ms=%.3f loading_end_ms=%.3f\n",
                    benchmarkHouse,loadingProbe.InputReady,loadingProbe.LoadingEnded);
            }
            if (packet.Type==InputKind::Action && !packet.Quit) {
                loadingProbe.InputDelivered=NowMs();
                std::printf("[vita-loading-input-delivered] house=%d at_ms=%.3f down=%u touch_down=%d\n",
                    benchmarkHouse,loadingProbe.InputDelivered,unsigned(packet.Input.Down),int(packet.Input.TouchDown));
            }
        }
#if defined(ODH_VITA_VITAGL)
        const auto& in=packet.Input;
        const bool passiveInput=packet.Type==InputKind::State && !packet.Quit && inputFocused() &&
            !in.Held && !in.Down && !in.Touching && !in.TouchDown && !in.TouchUp &&
            !in.MouseRightHeld && !in.MouseRightDown && !in.MouseRightUp && !in.PointerCancelled &&
            !in.WheelY && !in.ReadingScroll && !in.CStickX && !in.CStickY &&
            !in.DesktopAccept && !in.DesktopEscape && !in.DesktopDelete && !in.DesktopRotateLeft && !in.DesktopRotateRight &&
            !in.DesktopCtrl && !in.DesktopShift && in.DesktopAction==simapp::DesktopCommand::None &&
            in.TextEvents.empty() && in.TextUTF8.empty() && !in.ConsoleText;
        const bool passiveFrame=passiveInput && !in.CircleX && !in.CircleY;
        const auto ownerController=portable.ControllerId();
        const bool ownerCamera=requestOwnedCamera && passiveInput && !inputs.Pending() &&
            in.DesktopPointer && ownerController>=0 &&
            !keyboard[SDL_SCANCODE_LEFT] && !keyboard[SDL_SCANCODE_RIGHT] &&
            !keyboard[SDL_SCANCODE_UP] && !keyboard[SDL_SCANCODE_DOWN];
#endif
        const bool mapPointerMoved = lotTrace::Enabled &&
            (cursorInput.TouchX != packet.Input.TouchX || cursorInput.TouchY != packet.Input.TouchY);
        const double mapInputDelivered = lotTrace::Enabled ? NowMs() : 0;
        double mapEarlyCursor = 0;
        ++inputDiagnostics.Delivered;
        inputDiagnostics.TouchX=packet.Input.TouchX;inputDiagnostics.TouchY=packet.Input.TouchY;
        inputDiagnostics.Queued=inputs.Pending();
        if(traceInput && traceLines<256 && (packet.Input.TouchDown || packet.Input.TouchUp || !packet.Input.TextEvents.empty())) {
            ++traceLines;
            std::printf("[desktop-input] deliver frame=%d down=%d up=%d held=%d xy=%d,%d text=%zu pending=%zu\n",
                frame,int(packet.Input.TouchDown),int(packet.Input.TouchUp),int(packet.Input.Touching),packet.Input.TouchX,packet.Input.TouchY,
                packet.Input.TextEvents.size(),inputs.Pending());
        }
        if(packet.Quit)app.RequestDesktopQuit();
        const double elapsed = std::clamp(begin - last, 0.0, 250.0);
        last = begin;
#if defined(ODH_VITA_VITAGL)
        // While the system keyboard owns a front-end editor, its underlying
        // canvas is frozen. Keep the dialog swaps and audio pump running.
        // Cancel, submit, focus changes and queued actions take the normal path.
        if (passiveFrame && consoleKeyboard.Field() && !consoleKeyboard.Completed() &&
            !inputs.Pending() && havePresented && !pendingGpu.Ready &&
            app.CurrentMode()==simapp::App::Mode::Front && app.Front() && app.Front()->InSubScreen()) {
            const auto field = app.ActiveConsoleTextField();
            if (field && field->Identity == consoleKeyboard.Field()) {
                present();
                if (auto backend=simaudio::GameAudio::Get().Backend()) backend->Pump(0);
                ++frame;
                continue;
            }
        }
#endif
        // On a slow frame, show stick motion on the last completed scene before
        // simulation or drawing can block again. Clicks keep their ordered position.
        if(havePresented && canvasUpload.HasUploadedBase()
#if defined(ODH_VITA_VITAGL)
           && !pendingGpu.Ready
#endif
           && elapsed>=32 && app.Stats.Total>=32 &&
           inputFocused() && softwareCursor &&
           packet.Type==InputKind::State && !packet.Input.Touching && !packet.Input.MouseRightHeld &&
           (cursorInput.TouchX!=packet.Input.TouchX || cursorInput.TouchY!=packet.Input.TouchY)){
            const auto& previous=app.DesktopCanvas();
            const auto viewport=portable.Canvas();
            using Cursor=odh::desktop::SdlPortableInput;
            const double uploadStarted=NowMs();
            bool cursorPresented;
#if defined(ODH_VITA_VITAGL)
            if(gpuPresenter)cursorPresented=gpuPresenter->Draw(renderer.get(),texture.get(),dvdBackdrop.get(),
                viewport.Box,previous.Width,previous.Height,app.PortableWorldFrame(),softwareCursor,
                packet.Input.TouchX,packet.Input.TouchY);
            else
#endif
            cursorPresented=Cursor::UploadCursor(texture.get(),previous.Px,previous.Width,previous.Height,cursorInput,softwareCursor,true) &&
                Cursor::UploadCursor(texture.get(),previous.Px,previous.Width,previous.Height,packet.Input,softwareCursor,false,&canvasUpload.paintedCursor) &&
                SDL_RenderClear(renderer.get())==0 && drawBackdrop(viewport.Box) && SDL_RenderCopy(renderer.get(),texture.get(),nullptr,&viewport.Box)==0;
            if(!cursorPresented){
                std::fprintf(stderr,"portable pointer presentation failed: %s\n",SDL_GetError());
                renderFailed=true;
                break;
            }
            const double uploadDone=NowMs();
            paintedImage = softwareCursor;
            paintedPoint = {packet.Input.TouchX, packet.Input.TouchY};
            presentDisplay(app.DrawnFrame(),cadenceLedger.Active()?studioTick():-1,CadenceSource::Cursor,
                app.DrawnFrame().scene==PresentationScene::Lot && app.Lot()?app.Lot()->EffectiveSpeed():-1);
            const double studioCursorAt=FSO::Common::VitaVmMetadataTrace::StudioEnabled?NowMs():0;
            if (mapPointerMoved) mapEarlyCursor = NowMs() - mapInputDelivered;
            performance.Presentation(uploadDone-uploadStarted,NowMs()-uploadDone);
            if (FSO::Common::VitaVmMetadataTrace::StudioEnabled)
                studioReport(StudioPresentKind::Cursor,studioCursorAt,0,odh::desktop::SdlCanvasUpload::BaseChange::Unchanged);
        }
        cursorInput=packet.Input; // Cursor and engine consume the same ordered point.
        if (lotTrace::Enabled) { lotTrace::Current = {}; lotTrace::Map = {}; }
        const auto spritePayloadsBeforeFrame = lotTrace::Enabled ? FSO::Files::VitaSpritePayloadCount() : 0;
        namespace metadata=FSO::Common::VitaVmMetadataTrace;
        if (metadata::StudioEnabled) {
            metadata::StudioFrame={};
            if(metadata::DefinitionSitesEnabled)metadata::ResetDefinitionSites();
            studioBeforeSession=app.Session();
            studioBeforeHouse=studioBeforeSession?studioBeforeSession->HouseNumber:-1;
            studioFrameLoading=app.CurrentMode()==simapp::App::Mode::Loading;
            studioBeforeTick=studioTick();
            studioBeforeUpdates=studioBeforeSession?studioBeforeSession->Updates:-1;
            metadata::FrameActive=true;
        }
#if defined(ODH_VITA_VITAGL)
        auto retainedWorld=app.PortableWorldFrame();
        if(requestContinuousLife && !requestNativeSimulation && (passiveFrame || ownerCamera) && frameWorker &&
           gpuPresenter && gpuPresenter->HasRetainedWorld() && gpuPresenter->HasDirectHud() &&
           retainedWorld && havePresented && odh::vita::VitaLotProducer::StableLife(app)
           && (!benchmarkFixture || app.Session()->HouseNumber!=benchmarkHouse || benchmarkCentered ||
               (benchmarkLeadTicks>0 && benchmarkCameraPrepared))
           ) {
            // Transfer ownership once for a Life interval. No presenter
            // operation below reads App while its owner is running.
            if(pendingGpu.Ready && !presentPendingGpu(pendingGpu.PixelsReady?nullptr:&app.DesktopCanvas().Px)) {
                renderFailed=true;break;
            }
            auto visible=app.DrawnFrame();
            int64_t visibleTick=studioTick();
            int visibleSpeed=app.Lot()->EffectiveSpeed();
            const auto viewport=portable.Canvas().Box;
            const int width=app.DesktopCanvas().Width,height=app.DesktopCanvas().Height;
            std::optional<odh::CursorImage> cursor;
            if(softwareCursor)cursor=*softwareCursor;
            odh::vita::VitaLotProducer owner(*frameWorker,app);
            odh::vita::VitaLotProducer::Options ownerConfig;
            ownerConfig.FirstElapsedMs=elapsed;
            ownerConfig.NowMs=NowMs;
            ownerConfig.PickDisplayedHover=displayedHover;
            ownerConfig.OwnCameraStick=ownerCamera;
            if(displayedHover)owner.SetPresentedScene(gpuPresenter->DisplayedScene());
            const bool sceneProducer=requestContinuousScene && !continuousSceneUnavailable &&
                gpuPresenter->BeginContinuousScene(requestPlanDeadline && requestSimThread);
            const bool simThread = requestSimThread && sceneProducer &&
                config.PortableFramePacing && config.PortableSimulationDebt;
            const bool planDeadline = requestPlanDeadline && simThread;
            const bool simBeforeSwap = simThread && requestSimBeforeSwap;
            const bool prepareAhead = simBeforeSwap && requestPreparedRelease;
            ownerConfig.SimulateAfterCapture = simThread;
            ownerConfig.OverlapCameraCapture = requestCameraOverlap && ownerCamera && prepareAhead;
            ownerConfig.OverlapIdleCapture = ownerConfig.OverlapCameraCapture && requestIdleOverlap;
            if(sceneProducer)ownerConfig.PublishScene=[&](auto publication) {
                return gpuPresenter->PublishContinuousScene(std::move(publication));
            };
            if(benchmarkFixture && visible.house==benchmarkHouse) {
                auto& camera=app.Session()->World()->State;
                const auto center=camera.CenterTile();
                std::printf("[vita-benchmark-camera] at_ms=%.3f x=%.6f y=%.6f rotation=%d zoom=%d house=%d\n",
                    NowMs(),center.X,center.Y,int(camera.Rotation()),int(camera.Zoom()),benchmarkHouse);
            }
            const int priority=sceKernelGetThreadCurrentPriority();
            ownerConfig.EnterOwner=[&] {
                if(priority>=0)sceKernelChangeThreadPriority(sceKernelGetThreadId(),priority+1);
                odh::vita::CaptureStdio();
                if(vitaRetainedText)simapp::original::EnableRetainedText(true);
            };
            // The existing compact cadence ledger remains authoritative;
            // the new presentation rows identify only genuinely consumed
            // immutable publications, with their individual phase costs.
            metadata::FrameActive=false;
            const auto environmentBefore=FSO::SimAntics::VMContext::EnvironmentTrace;
            const auto visualEventsBefore=FSO::SimAntics::VMContext::VisualEventsTrace;
            const auto animationBindingsBefore=FSO::Common::TS1AnimationBindingPolicy::Counters;
            const auto modelPoseBefore=FSO::Common::TS1ModelPosePolicy::Counters;
            owner.Start(packet.Input,std::move(ownerConfig));
            std::shared_ptr<const odh::vita::VitaLotPublication> wanted;
            std::optional<odh::vita::ContinuousScenePublication> sceneReady;
            double lastPoll=NowMs();
            const double ownerBegan=lastPoll;
            unsigned shown=0,repeated=0;
            unsigned latchAttempts=0,latchReady=0;
            double latchWaitMs=0,renderReserveMs=16;
            bool stopping=false;
            bool progressVisible=false;
            std::shared_ptr<const FSO::LotView::PortableSceneFrame> progressWorld;
            const auto stopOwner=[&]{
                if(!stopping){
                    owner.RequestStop();stopping=true;
                    if(sceneProducer)gpuPresenter->RequestContinuousSceneStop();
                }
            };
            const auto orderedOwnerEvent=[&](bool includeAxes) {
                const auto firstControllerEvent=includeAxes?SDL_CONTROLLERAXISMOTION:SDL_CONTROLLERBUTTONDOWN;
                return !inputFocused() || SDL_HasEvent(SDL_QUIT) || SDL_HasEvent(SDL_WINDOWEVENT) ||
                    SDL_HasEvents(SDL_KEYDOWN,SDL_TEXTINPUT) ||
                    SDL_HasEvents(SDL_MOUSEMOTION,SDL_MOUSEWHEEL) ||
                    SDL_HasEvents(firstControllerEvent,SDL_CONTROLLERDEVICEREMAPPED) ||
                    SDL_HasEvents(SDL_FINGERDOWN,SDL_FINGERMOTION) ||
                    SDL_HasEvent(SDL_RENDER_DEVICE_RESET) || SDL_HasEvent(SDL_RENDER_TARGETS_RESET);
            };
            const auto pollOwner=[&] {
                SDL_PumpEvents();
                if ((keepOwnerOnZoomRelease || keepOwnerOnLiveRelease) && !stopping && inputFocused() &&
                    !inputs.Pending() && !inputs.Discarding() && portable.ControllerId()==ownerController)
                    portable.ConsumeVitaCommandRelease(keepOwnerOnZoomRelease, keepOwnerOnLiveRelease);
                if (ownerCamera && !stopping) {
                    // Leave the original queue untouched when a discrete
                    // event must go through the ordinary input owner.
                    if (inputs.Pending() || portable.ControllerId()!=ownerController ||
                        orderedOwnerEvent(false)) {
                        stopOwner();
                        return;
                    }
                    odh::desktop::SdlPortableInput::DropOwnedVitaCameraEvents(ownerController);
                    if (SDL_HasEvent(SDL_CONTROLLERAXISMOTION)) {
                        stopOwner();
                        return;
                    }
                    // Frame adds the sampled stick to the keyboard base.
                    state.CircleX=state.CircleY=0;
                } else if (ignoreNeutralStickEvents) {
                    odh::desktop::SdlPortableInput::DropNeutralVitaStickEvents(portable.ControllerId());
                }
                const double now=NowMs();
                portable.Frame(now-lastPoll,state,inputs,inputFocused());
                lastPoll=now;
                const bool orderedEvent=orderedOwnerEvent(true) ||
                    (ownerCamera && portable.ControllerId()!=ownerController);
                if (ownerCamera && !stopping && !orderedEvent) {
                    float x=0,y=0;
                    if (inputs.TakeCameraState(x,y)) owner.SetCameraStick(x,y);
                }
                if (orderedEvent || inputs.Pending()) stopOwner();
            };
            const auto advanceSimulation=[&] {
                pollOwner();
                if (!stopping) owner.SimulationGate().Advance();
            };
            const auto readyScene=[&](unsigned waitUs=0) {
                if(sceneProducer) {
                    if(gpuPresenter->ContinuousSceneFailed()) {
                        continuousSceneUnavailable=true;stopOwner();return false;
                    }
                    if(stopping || progressVisible)return false;
                    if(!wanted) {
                        sceneReady=gpuPresenter->TakeContinuousScene(waitUs);
                        if(sceneReady)wanted=sceneReady->Source;
                    }
                    return bool(wanted);
                }
                if(!wanted&&!progressVisible) {
                    wanted=owner.TakeLatest();
                    if(wanted)gpuPresenter->QueueNativeScene(wanted->World);
                }
                return wanted && !progressVisible && gpuPresenter->WorldReady(wanted->World,false);
            };
            while(!renderFailed) {
                if (!simThread) {
                    pollOwner();
                } else if (owner.SimulationGate().ReadyForInput()) {
                    advanceSimulation();
                } else if (ownerCamera && !stopping) {
                    pollOwner();
                } else {
                    // Leave gameplay events queued. A lifecycle event still
                    // has to be able to release an owner awaiting presentation.
                    SDL_PumpEvents();
                    if (!inputFocused() || SDL_HasEvent(SDL_QUIT) ||
                        SDL_HasEvent(SDL_WINDOWEVENT) || SDL_HasEvent(SDL_RENDER_DEVICE_RESET) ||
                        SDL_HasEvent(SDL_RENDER_TARGETS_RESET)) stopOwner();
                }
                if(frameWorker->TakeRelease()) {
                    if(sceneProducer)stopOwner();
                    gpuPresenter->ResetWorld();stopOwner();
                }
                if(auto progress=frameWorker->TakeProgress()) {
                    stopOwner();
                    if(sceneProducer)gpuPresenter->EndContinuousScene();
                    progressVisible=true;
                    visible={};visible.scene=PresentationScene::Loading;
                    visibleTick=-1;visibleSpeed=-1;
                    if(progress->Width!=canvasWidth || progress->Height!=canvasHeight) {
                        canvasWidth=progress->Width;canvasHeight=progress->Height;
                        texture.reset();texture.reset(createTexture());
                        portable.ResizeCanvas(canvasWidth,canvasHeight,state);
                        presentationCanvasChanged=true;
                    }
                    canvasUpload.Invalidate();
                    gpuPresenter->SetNativeHud({});
                    progressWorld=progress->World;
                    if(!gpuPresenter->UploadHud(progress->Pixels,progress->Width,progress->Height)) {
                        renderFailed=true;break;
                    }
                }
                bool ready=readyScene();
                if(planDeadline && !ready && !stopping && !progressVisible && lastSwap>0 &&
                    visible.scene==PresentationScene::Lot && visible.lot_mode==0 && !visible.modal &&
                    previousScene==visible.scene && previousHouse==visible.house && !owner.Ready()) {
                    const double began=NowMs();
                    const auto remaining=displayClock.Remaining(uint16_t(sceDisplayGetVcount()));
                    const double refreshMs=1000.0/60.0;
                    const double displayDeadline=std::min(lastSwap+displayClock.Target()*refreshMs,
                        began+remaining*refreshMs);
                    const double available=displayDeadline-began-renderReserveMs;
                    if (available>0.001) {
                        ++latchAttempts;
                        ready=readyScene(static_cast<unsigned>(available*1000));
                        latchWaitMs+=NowMs()-began;
                        if (ready) ++latchReady;
                    }
                } else if(!simThread && ownerReadyLatch && !ready && !stopping && !progressVisible && lastSwap>0 &&
                    previousScene==visible.scene && previousHouse==visible.house) {
                    // Use the idle part of the existing 30 Hz refresh interval to
                    // admit a completed scene. Submitting a repeat immediately
                    // would otherwise keep that scene behind an entire swap.
                    const double began=NowMs();
                    const double deadline=lastSwap+1000.0/30.0-renderReserveMs;
                    if(began<deadline) {
                        ++latchAttempts;
                        double nextPoll=began+4;
                        while(!ready && !stopping && !owner.Ready() && NowMs()<deadline &&
                            displayClock.Remaining(uint16_t(sceDisplayGetVcount()))) {
                            sceKernelDelayThread(1000);
                            const double now=NowMs();
                            if(now>=nextPoll) {pollOwner();nextPoll=now+4;}
                            ready=readyScene();
                        }
                        latchWaitMs+=NowMs()-began;
                        if(ready)++latchReady;
                    }
                }
                // Releasing the worker keeps this publication immutable. Its
                // draw still determines the visible scene and damage base.
                const bool stablePlan = prepareAhead && ready && !stopping && !progressVisible &&
                    wanted->Scene == visible && wanted->SimSpeed == visibleSpeed &&
                    wanted->Width == width && wanted->Height == height;
                if (stablePlan) {
                    owner.SimulationGate().AdvancePrepared(wanted->Sequence,[&] {
                        pollOwner();
                        return !stopping;
                    });
                    if (stopping) break;
                }
                if(ready) {
                    const auto hudStarted=NowMs();
                    bool uploaded=false;
                    if(requestHudCells) {
                        auto hud=hudFrames.Capture(*wanted->Pixels,wanted->Width,wanted->Height,
                            requestHudCoverage&&wanted->Coverage?&*wanted->Coverage:nullptr,
                            requestHudPackets&&wanted->Hints?&*wanted->Hints:nullptr);
                        size_t bytes=0;bool unchanged=false;
                        uploaded=gpuPresenter->UploadHudCells(std::move(hud),bytes,unchanged);
                        if(uploaded)canvasUpload.bytes+=bytes;
                    }
                    if(!uploaded) {
                        uploaded=gpuPresenter->UploadHud(*wanted->Pixels,wanted->Width,wanted->Height);
                        if(uploaded)canvasUpload.bytes+=wanted->Pixels->size()*sizeof(uint32_t);
                    }
                    const double hudMs=NowMs()-hudStarted;
                    gpuPresenter->SetNativeHud(wanted->Hud);
                    const auto world=sceneProducer?sceneReady->Plan->Data->Frame:wanted->World;
                    if(sceneProducer)gpuPresenter->SubmitScenePlan(sceneReady->Plan);
                    if(!uploaded || !gpuPresenter->Draw(renderer.get(),texture.get(),dvdBackdrop.get(),
                        viewport,width,height,world,inputFocused()&&cursor?&*cursor:nullptr,
                        state.TouchX,state.TouchY)) {renderFailed=true;break;}
                    if(ownerReadyLatch || planDeadline) {
                        const double observed=NowMs()-hudStarted+2;
                        // React immediately to a slower draw and decay the
                        // reservation gradually after less expensive frames.
                        renderReserveMs=std::clamp(std::max(observed,renderReserveMs*.9+observed*.1),6.0,27.0);
                    }
                    visible=wanted->Scene;visibleTick=wanted->Tick;visibleSpeed=wanted->SimSpeed;
                    visiblePublication=wanted->Sequence;
                    if (simBeforeSwap) {
                        // The draw has succeeded. Publish the damage base before
                        // allowing the worker to prepare its successor during vblank.
                        gpuPresenter->SetContinuousDisplayed(sceneReady->Plan);
                        if (displayedHover) owner.SetPresentedScene(gpuPresenter->DisplayedScene());
                        const bool resume = requestResumeOnFinish && stablePlan;
                        if ((resume || (requestCameraOverlap && ownerCamera && prepareAhead)) && !stopping)
                            pollOwner();
                        owner.SimulationGate().Presented(wanted->Sequence, resume && !stopping);
                        if (owner.SimulationGate().ReadyBeforeSwap()) advanceSimulation();
                    }
                    presentDisplay(visible,visibleTick,CadenceSource::Ordinary,visibleSpeed);
                    if (!simBeforeSwap) {
                        if(sceneProducer)gpuPresenter->SetContinuousDisplayed(sceneReady->Plan);
                        if (simThread) owner.SimulationGate().Presented(wanted->Sequence);
                        if(displayedHover)owner.SetPresentedScene(gpuPresenter->DisplayedScene());
                    }
                    const auto drawn=gpuPresenter->LastDrawTiming();
                    const double ownerMs=wanted->DoneMs-wanted->StartMs;
                    const double sceneMs=sceneProducer?sceneReady->WorkerMs:drawn.SceneWorker;
                    if (cadenceLedger.Active() && (ownerMs>=500 || sceneMs>=500))
                        std::printf("[vita-slow-state] house=%d tick=%lld at_ms=%.3f owner_ms=%.3f vm_ms=%.3f world_ms=%.3f ui_ms=%.3f scene_ms=%.3f\n",
                            visible.house,static_cast<long long>(wanted->Tick),lastSwap,ownerMs,
                            wanted->Stats.Vm,wanted->Stats.World,wanted->Stats.Ui,sceneMs);
                    const bool legacyOwnerTrace=pipelineTrace && visible.house==traceLot;
                    bool traceCameraFrame=false;
                    if (cameraPhases && motionStartUs && visible.house==benchmarkHouse) {
                        const uint64_t elapsedUs=uint64_t(lastSwap*1000+.5)-motionStartUs;
                        traceCameraFrame=(elapsedUs>=6000000 && elapsedUs<10000000) ||
                                         (elapsedUs>=16000000 && elapsedUs<20000000);
                    }
                    if(legacyOwnerTrace || traceCameraFrame) {
                        char row[512];
                        const int count=std::snprintf(row,sizeof row,
                            "[vita-native-owner-frame] seq=%llu tick=%lld at_ms=%.3f vm_ms=%.3f world_ms=%.3f ui_ms=%.3f job_wall_ms=%.3f transfer_ms=%.3f swapped=%d hud_upload_ms=%.3f scene_worker_ms=%.3f scene_wait_ms=%.3f world_draw_ms=%.3f hud_draw_ms=%.3f atlas_ms=%.3f damage_ms=%.3f full=%d\n",
                            static_cast<unsigned long long>(wanted->Sequence),static_cast<long long>(wanted->Tick),NowMs(),
                            wanted->Stats.Vm,wanted->Stats.World,wanted->Stats.Ui,ownerMs,
                            wanted->ExchangeMs,int(wanted->Swapped),hudMs,
                            sceneMs,drawn.SceneWait,
                            drawn.WorldDraw,drawn.HudBlit+drawn.NativeHudDraw,drawn.Atlas,drawn.Damage,int(drawn.Full));
                        if (legacyOwnerTrace) pipelineRow(row,count,sizeof row);
                        if (traceCameraFrame) {
                            if (count>0 && size_t(count)<sizeof row) cameraPhaseLog.Append(row,size_t(count));
                            else cameraPhaseLog.DropRow();
                        }
                    }
                    noteCadence(visible,NowMs());
                    ++shown;wanted.reset();sceneReady.reset();
                } else {
                    // A still-running scene job cannot block presentation.
                    const auto vp=portable.Canvas().Box;
                    if(!gpuPresenter->Draw(renderer.get(),texture.get(),dvdBackdrop.get(),
                        vp,canvasWidth,canvasHeight,progressVisible?progressWorld:nullptr,
                        !progressVisible&&inputFocused()&&cursor?&*cursor:nullptr,
                        state.TouchX,state.TouchY,false,!progressVisible)) {renderFailed=true;break;}
                    presentDisplay(visible,visibleTick,CadenceSource::Repeat,visibleSpeed);
                    ++repeated;
                }
#if defined(ODH_VITA_R2_PREVIEW)
                if (benchmarkComplete) break;
#endif
                if(owner.Ready())break;
            }
            owner.RequestStop();
            if(sceneProducer)gpuPresenter->RequestContinuousSceneStop();
            owner.Join();
            visiblePublication=0;
            if(sceneProducer) {
                const auto stage=gpuPresenter->EndContinuousScene();
                if(stage.Failed)continuousSceneUnavailable=true;
                std::printf("[vita-native-continuous-scene] submitted=%llu started=%llu completed=%llu taken=%llu pending_overwritten=%llu complete_overwritten=%llu rejected=%llu queue_ms=%.3f worker_ms=%.3f join_ms=%.3f failed=%d\n",
                    static_cast<unsigned long long>(stage.Submitted),static_cast<unsigned long long>(stage.Started),
                    static_cast<unsigned long long>(stage.Completed),static_cast<unsigned long long>(stage.Taken),
                    static_cast<unsigned long long>(stage.PendingOverwritten),static_cast<unsigned long long>(stage.CompleteOverwritten),
                    static_cast<unsigned long long>(owner.Statistics().SceneRejected),stage.QueueMs,stage.WorkerMs,stage.JoinMs,int(stage.Failed));
            }
            const auto counts=owner.Statistics();
            std::printf("[vita-native-owner] ms=%.3f steps=%llu publications=%llu overwritten=%llu no_buffer=%llu shown=%u repeated=%u\n",
                NowMs()-ownerBegan,static_cast<unsigned long long>(counts.Steps),
                static_cast<unsigned long long>(counts.Published),static_cast<unsigned long long>(counts.Overwritten),
                static_cast<unsigned long long>(counts.NoBuffer),shown,repeated);
            if(ownerReadyLatch || planDeadline)std::printf("[vita-native-owner-latch] attempts=%u ready=%u wait_ms=%.3f reserve_ms=%.3f\n",
                latchAttempts,latchReady,latchWaitMs,renderReserveMs);
            if(displayedHover)std::printf("[vita-native-displayed-hover] queries=%llu fallbacks=%llu\n",
                static_cast<unsigned long long>(counts.HoverQueries),static_cast<unsigned long long>(counts.HoverFallbacks));
            if(cadenceLedger.Active() && FSO::SimAntics::VMContext::UseIncrementalEnvironmentObjects()) {
                const auto& stats=FSO::SimAntics::VMContext::EnvironmentTrace;
                if(stats.Slots>=environmentBefore.Slots && stats.Changed>=environmentBefore.Changed &&
                    stats.Resets>=environmentBefore.Resets && stats.Fallbacks>=environmentBefore.Fallbacks)
                    std::printf("[vita-native-environment] events=%d keys=%llu changes=%llu resets=%llu fallbacks=%llu peak_bytes=%llu\n",
                        int(FSO::SimAntics::VMContext::UseEventEnvironmentObjects()),
                        static_cast<unsigned long long>(stats.Slots-environmentBefore.Slots),
                        static_cast<unsigned long long>(stats.Changed-environmentBefore.Changed),
                        static_cast<unsigned long long>(stats.Resets-environmentBefore.Resets),
                        static_cast<unsigned long long>(stats.Fallbacks-environmentBefore.Fallbacks),
                        static_cast<unsigned long long>(stats.PeakBytes));
            }
            if(cadenceLedger.Active() && FSO::SimAntics::VMContext::UsePortableVisualEvents()) {
                const auto& stats=FSO::SimAntics::VMContext::VisualEventsTrace;
                std::printf("[vita-native-visual-events] collects=%llu rebuilds=%llu count_inputs=%llu graphics_inputs=%llu fallbacks=%llu grid_builds=%llu grid_reused=%llu\n",
                    static_cast<unsigned long long>(stats.Collects-visualEventsBefore.Collects),
                    static_cast<unsigned long long>(stats.Rebuilds-visualEventsBefore.Rebuilds),
                    static_cast<unsigned long long>(stats.CountInputs-visualEventsBefore.CountInputs),
                    static_cast<unsigned long long>(stats.GraphicsInputs-visualEventsBefore.GraphicsInputs),
                    static_cast<unsigned long long>(stats.Fallbacks-visualEventsBefore.Fallbacks),
                    static_cast<unsigned long long>(stats.GridBuilds-visualEventsBefore.GridBuilds),
                    static_cast<unsigned long long>(stats.GridReused-visualEventsBefore.GridReused));
            }
            if(cadenceLedger.Active() && FSO::Common::TS1AnimationBindingPolicy::Enabled) {
                const auto& bindings=FSO::Common::TS1AnimationBindingPolicy::Counters;
                std::printf("[vita-native-bound-animation] poses=%llu motions=%llu fallbacks=%llu\n",
                    static_cast<unsigned long long>(bindings.BoundPoses-animationBindingsBefore.BoundPoses),
                    static_cast<unsigned long long>(bindings.BoundMotions-animationBindingsBefore.BoundMotions),
                    static_cast<unsigned long long>(bindings.FallbackPoses-animationBindingsBefore.FallbackPoses));
            }
            if(cadenceLedger.Active() && FSO::Common::TS1ModelPosePolicy::Enabled) {
                const auto& poses=FSO::Common::TS1ModelPosePolicy::Counters;
                std::printf("[vita-native-identical-model-pose] reused=%llu evaluated=%llu\n",
                    static_cast<unsigned long long>(poses.Reused-modelPoseBefore.Reused),
                    static_cast<unsigned long long>(poses.Evaluated-modelPoseBefore.Evaluated));
            }
            if(cadenceLedger.Active() && config.PortableOffscreenModel) {
                const auto& poses=FSO::Common::TS1ModelPosePolicy::Counters;
                std::printf("[vita-native-offscreen-model] channels=%llu palettes=%llu on_demand=%llu\n",
                    static_cast<unsigned long long>(poses.OffscreenChannels-modelPoseBefore.OffscreenChannels),
                    static_cast<unsigned long long>(poses.OffscreenPalettes-modelPoseBefore.OffscreenPalettes),
                    static_cast<unsigned long long>(poses.OffscreenOnDemand-modelPoseBefore.OffscreenOnDemand));
            }
            if(auto warm=frameWorker->TakeWarm())gpuPresenter->Prepare(std::move(warm));
#if defined(ODH_VITA_R2_PREVIEW)
            if (benchmarkComplete) break;
#endif
            // App is exclusively on the host again. Its actual final state
            // may be a modal or another scene; present before delivering
            // the queued action and reset the host elapsed origin.
            // No new canvas exists when the owner stops during a partial sweep.
            // Let the ordinary host path handle the transition before any draw.
            if(counts.LastCaptureSuppressed) havePresented=false;
            else if(!renderFailed)present();
            last=NowMs();
            ++frame;
            if(renderFailed)break;
            continue;
        }
        if (frameWorker && gpuPresenter && retainedWorld && havePresented &&
            (canvasUpload.HasUploadedBase() || gpuPresenter->HasDirectHud())) {
            // This is the ownership boundary. During the job the worker
            // owns App, VM, world and content caches. The presenter sees only
            // the previous immutable scene, HUD texture and a copied cursor.
            const auto oldTick=cadenceLedger.Active()?studioTick():studioBeforeTick;
            auto repeatScene=app.DrawnFrame();
            const int repeatSpeed=app.Lot()?app.Lot()->EffectiveSpeed():-1;
            std::optional<odh::CursorImage> cursorSnapshot;
            if (softwareCursor) cursorSnapshot=*softwareCursor;
            auto outgoingSeed=FSO::Common::TS1::NaturalPersonCRTStream().State;
            auto incomingSeed=outgoingSeed;
            const auto previousPlan=requestGpuWorkerPlan?gpuPresenter->CurrentScenePlan():odh::vita::GpuPresenter::ScenePlan{};
            odh::vita::GpuPresenter::ScenePlan nextPlan;
            if(pendingGpu.Ready && !pendingGpu.PixelsReady) {
                const double transferStarted=NowMs();
                try {
                    pendingGpu.Swapped=passiveFrame && app.ExchangePortableDesktopPixels(pendingGpu.Pixels);
                    if(!pendingGpu.Swapped)*pendingGpu.Pixels=app.DesktopCanvas().Px;
                    pendingGpu.PixelsReady=true;
                    pendingGpu.PixelTransferMs=NowMs()-transferStarted;
                    pendingGpu.CopyMs+=pendingGpu.PixelTransferMs;
                } catch(const std::bad_alloc&) {
                    // The old App canvas is still intact if acquisition failed.
                    if(!presentPendingGpu(&app.DesktopCanvas().Px))renderFailed=true;
                }
            }
            struct {
                double Posted=0,Entered=0,FrameDone=0,PlanDone=0,WaitBegin=0,WaitEnd=0;
                SceKernelThreadInfo Main{},Worker{},MainEnd{},WorkerEnd{};
            } timeline;
            const bool traceJob=pipelineTrace && studioMetadata::StudioEnabled && studioBeforeHouse==traceLot;
            if(traceJob) {
                timeline.Main.size=sizeof timeline.Main;
                sceKernelGetThreadInfo(sceKernelGetThreadId(),&timeline.Main);
                timeline.Posted=NowMs();
            }
            const bool cameraJob=cameraTransition(lastSwap) && repeatScene.house==benchmarkHouse;
            const bool timeJob=traceJob || cameraJob;
            const bool hadPending=pendingGpu.Ready;
            // Resolve the last full packet before delivering an actionable
            // input. A stale visual snapshot must not drive selection.
            if(requestSceneMailbox && !passiveFrame && pendingGpu.Ready &&
               !presentPendingGpu())renderFailed=true;
            if(cameraJob)timeline.Posted=NowMs();
            frameWorker->Start([&, input=packet.Input, outgoingSeed, elapsed] {
                if(timeJob)timeline.Entered=NowMs();
                if(traceJob) {
                    timeline.Worker.size=sizeof timeline.Worker;
                    sceKernelGetThreadInfo(sceKernelGetThreadId(),&timeline.Worker);
                }
                // Text overlay callbacks belong to the executing thread.
                // The App initialized them on the main thread during startup.
                simapp::original::InstallTextBackendIfNeeded();
                static thread_local bool workerStdioReady=false;
                if (!workerStdioReady) {
                    odh::vita::CaptureStdio();
                    workerStdioReady=true;
                }
                if (vitaRetainedText) simapp::original::EnableRetainedText(true);
                auto& stream=FSO::Common::TS1::NaturalPersonCRTStream();
                stream.State=outgoingSeed;
                app.Frame(input,elapsed);
                if(timeJob)timeline.FrameDone=NowMs();
                if (requestGpuWorkerPlan)
                    nextPlan=odh::vita::GpuPresenter::BuildScenePlan(app.PortableWorldFrame(),previousPlan);
                if(timeJob)timeline.PlanDone=NowMs();
                if(traceJob) {
                    timeline.WorkerEnd.size=sizeof timeline.WorkerEnd;
                    sceKernelGetThreadInfo(sceKernelGetThreadId(),&timeline.WorkerEnd);
                }
                incomingSeed=stream.State;
            });
            const double workerStart=NowMs();
            double previousPoll=workerStart;
            bool repeatOk=!renderFailed && presentPendingGpu(nullptr,passiveFrame);
            unsigned repeats=0,repeatCancelled=0;
            double repeatWaitMs=0;
            std::shared_ptr<const FSO::LotView::PortableSceneFrame> prewarm;
            while (repeatOk && !frameWorker->Ready()) {
                if (frameWorker->TakeRelease()) {
                    gpuPresenter->ResetWorld();
                    retainedWorld.reset();
                }
                if (auto pending=frameWorker->TakeWarm()) prewarm=std::move(pending);
                if (auto progress=frameWorker->TakeProgress()) {
                    repeatScene.scene=PresentationScene::Loading;
                    if (progress->Width!=canvasWidth || progress->Height!=canvasHeight) {
                        canvasWidth=progress->Width;canvasHeight=progress->Height;
                        texture.reset();texture.reset(createTexture());
                        portable.ResizeCanvas(canvasWidth,canvasHeight,state);
                        presentationCanvasChanged=true;
                    }
                    canvasUpload.Invalidate();
                    if (gpuPresenter->UsesDirectHud() && gpuPresenter->UploadHud(progress->Pixels,progress->Width,progress->Height)) {
                        canvasUpload.bytes+=progress->Pixels.size()*sizeof(Uint32);
                    } else if (!texture || SDL_UpdateTexture(texture.get(),nullptr,progress->Pixels.data(),
                        progress->Width*sizeof(Uint32))!=0) repeatOk=false;
                    retainedWorld=progress->World;
                }
                if (!repeatOk) break;
                SDL_PumpEvents();
                const auto now=NowMs();
                portable.Frame(now-previousPoll,state,inputs,inputFocused());
                previousPoll=now;
                if (frameWorker->Ready()) break;
                // The native scene producer may finish before the next
                // display deadline. Do not commit another stale frame and
                // hold the completed job behind a blocking two-vblank swap.
                if (readyPacing && repeatScene.scene==PresentationScene::Lot &&
                    previousScene==repeatScene.scene && previousHouse==repeatScene.house &&
                    lastSwap>0) {
                    const double began=NowMs();
                    const double deadline=began+34;
                    while (!frameWorker->Ready() &&
                        displayClock.Remaining(uint16_t(sceDisplayGetVcount())) &&
                        NowMs()<deadline)
                        sceKernelDelayThread(1000);
                    repeatWaitMs+=NowMs()-began;
                    if (frameWorker->Ready()) { ++repeatCancelled;break; }
                }
                const auto viewport=portable.Canvas();
                const double repeatDrawStart=traceJob?NowMs():0;
                if (!gpuPresenter->Draw(renderer.get(),texture.get(),dvdBackdrop.get(),viewport.Box,
                    canvasWidth,canvasHeight,retainedWorld,
                    inputFocused()&&cursorSnapshot?&*cursorSnapshot:nullptr,state.TouchX,state.TouchY,requestSceneMailbox && passiveFrame)) {
                    repeatOk=false;break;
                }
                const double repeatDrawEnd=traceJob?NowMs():0;
                presentDisplay(repeatScene,oldTick,CadenceSource::Repeat,
                    repeatScene.scene==PresentationScene::Lot?repeatSpeed:-1);
                ++repeats;
                if (studioMetadata::StudioEnabled && studioBeforeHouse==traceLot) {
                    const double submitted=NowMs();
                    const auto d=gpuPresenter->LastDrawTiming();
                    char row[320];
                    const int count=traceJob?
                        std::snprintf(row,sizeof row,"[vita-studio85-repeat] at_ms=%.3f vm_tick=%lld repeat=1 frame=%d draw_begin=%.3f draw_end=%.3f world_reused=%d regions=%u blit_ms=%.3f cursor_ms=%.3f display_refreshes=%u display_target=%u stale_world=%d\n",
                            submitted,static_cast<long long>(oldTick),studioFrameId,repeatDrawStart,repeatDrawEnd,
                            int(d.Repeat),d.Regions,d.WorldBlit+d.HudBlit,d.Cursor,displayRefreshes,displayTarget,int(d.Stale)):
                        std::snprintf(row,sizeof row,"[vita-studio85-repeat] at_ms=%.3f vm_tick=%lld repeat=1\n",
                            submitted,static_cast<long long>(oldTick));
                    pipelineRow(row,count,sizeof row);
                }
            }
            if(timeJob)timeline.WaitBegin=NowMs();
            const bool ownerBusy=!frameWorker->Ready();
            const double ownerWait=ownerBusy?NowMs():0;
            frameWorker->Wait();
            if(ownerBusy && repeatScene.lot_mode==0 && !repeatScene.modal && repeatSpeed>0) {
                ++waitsMeasured.OwnerBlockingCalls;waitsMeasured.OwnerBlockingMs+=NowMs()-ownerWait;
            }
            if(timeJob)timeline.WaitEnd=NowMs();
            if(cameraJob) {
                // Wait transferred App ownership back to this thread. The app
                // update includes input handling and is not VM tick time.
                char row[512];
                const int count=std::snprintf(row,sizeof row,
                    "[vita-camera-job] frame=%d posted=%.3f entered=%.3f frame_done=%.3f plan_done=%.3f wait_begin=%.3f wait_end=%.3f repeats=%u update_ms=%.3f world_ms=%.3f ui_ms=%.3f\n",
                    studioFrameId,timeline.Posted,timeline.Entered,timeline.FrameDone,timeline.PlanDone,
                    timeline.WaitBegin,timeline.WaitEnd,repeats,app.Stats.Vm,app.Stats.World,app.Stats.Ui);
                if (count>0 && size_t(count)<sizeof row) cameraPhaseLog.Append(row,size_t(count));
                else cameraPhaseLog.DropRow();
            }
            if(traceJob) {
                timeline.MainEnd.size=sizeof timeline.MainEnd;
                sceKernelGetThreadInfo(sceKernelGetThreadId(),&timeline.MainEnd);
                auto cpuMs=[](const SceKernelThreadInfo& before,const SceKernelThreadInfo& after){
                    return after.runClocks>=before.runClocks?double(after.runClocks-before.runClocks)/1000.0:-1.0;
                };
                namespace sched=odh::vita::scheduling;
                char row[768];
                const int count=std::snprintf(row,sizeof row,
                    "[vita-pipeline-job] frame=%d overlap=%d posted=%.3f entered=%.3f frame_done=%.3f plan_done=%.3f wait_begin=%.3f wait_end=%.3f job_wall_ms=%.3f repeats=%u repeat_cancelled=%u repeat_wait_ms=%.3f "
                    "main_prio=%d main_affinity=%x main_cpu=%d worker_prio=%d worker_affinity=%x worker_cpu=%d "
                    "main_cpu_ms=%.3f worker_cpu_ms=%.3f audio_affinity_rc=%x audio_affinity=%x audio_cpu=%d audio_prio=%d\n",
                    studioFrameId,int(hadPending),timeline.Posted,timeline.Entered,timeline.FrameDone,
                    timeline.PlanDone,timeline.WaitBegin,timeline.WaitEnd,timeline.PlanDone-timeline.Entered,repeats,repeatCancelled,repeatWaitMs,
                    timeline.Main.currentPriority,unsigned(timeline.Main.currentCpuAffinityMask),timeline.Main.currentCpuId,
                    timeline.Worker.currentPriority,unsigned(timeline.Worker.currentCpuAffinityMask),timeline.Worker.currentCpuId,
                    cpuMs(timeline.Main,timeline.MainEnd),cpuMs(timeline.Worker,timeline.WorkerEnd),
                    unsigned(sched::AudioAffinityResult.load(std::memory_order_relaxed)),
                    unsigned(sched::AudioAffinity.load(std::memory_order_relaxed)),sched::AudioCpu.load(std::memory_order_relaxed),
                    sched::AudioPriority.load(std::memory_order_relaxed));
                pipelineRow(row,count,sizeof row);
            }
            FSO::Common::TS1::NaturalPersonCRTStream().State=incomingSeed;
            if (frameWorker->TakeRelease()) gpuPresenter->ResetWorld();
            if (auto pending=frameWorker->TakeWarm()) prewarm=std::move(pending);
            if (prewarm && !gpuPresenter->Prepare(std::move(prewarm))) repeatOk=false;
            if (nextPlan) gpuPresenter->SubmitScenePlan(std::move(nextPlan));
            gpuPresenter->InvalidateCursor();
            if (!repeatOk) {
                pendingGpu.Ready=false;
                app.DisablePortableGpu();
                simWorker=nullptr;
                frameWorker.reset();
            }
            if (repeats && FSO::Common::VitaVmMetadataTrace::StudioEnabled)
                std::printf("[portable-worker] job_ms=%.3f repeats=%u\n",NowMs()-workerStart,repeats);
        } else {
            if(pendingGpu.Ready && !presentPendingGpu(pendingGpu.PixelsReady?nullptr:&app.DesktopCanvas().Px))renderFailed=true;
            app.Frame(packet.Input,elapsed);
        }
#else
        app.Frame(packet.Input, elapsed);
#endif
        if (benchmarkFixture && loadingProbe.InputDelivered && !loadingProbe.InputCompleted)
            loadingProbe.InputCompleted=NowMs();
        if(auto* lot=app.Session();benchmarkFixture && !benchmarkLeadTicks && lot && app.CurrentMode()==simapp::App::Mode::Live &&
            lot->HouseNumber==benchmarkHouse && !benchmarkCentered && !lot->Family.empty() &&
            (!benchmarkLotSeed || lot->SelectedSim())) {
            benchmarkCentered=true;
            auto* vm=lot->VM();
            auto& camera=lot->World()->State;
            if(benchmarkLotSeed) {
                // Run through the normal camera operations before returning
                // control to the measurement interval. The private scenario
                // sets the same explicit numerical RNG seed on both streams.
                if (!benchmarkNaturalCamera && (!benchmarkCameraPrepared || int(camera.Rotation())!=benchmarkRotation || lot->DisplayZoom()!=benchmarkZoom)) {
                    for(int i=0;i<4 && int(camera.Rotation())!=benchmarkRotation;++i)lot->Rotate(1);
                    for(int i=0;i<3 && lot->DisplayZoom()!=benchmarkZoom;++i)
                        lot->Zoom(lot->DisplayZoom()<benchmarkZoom?1:-1);
                }
                setBenchmarkSeed(*lot);
            }
            if (!benchmarkNaturalCamera && (!benchmarkCameraPrepared || camera.CenterTile()!=st::Vector2(benchmarkX,benchmarkY)))
                camera.CenterTile(st::Vector2(benchmarkX,benchmarkY));
            reportBenchmarkStart(*lot);
            if (!benchmarkNaturalCamera && !benchmarkCameraPrepared) {
                auto event=vm->OnTS1Event;
                vm->OnTS1Event=[event](int32_t code,int32_t value) {
                    using Travel=FSO::SimAntics::Engine::Utils::VMTS1Travel;
                    if(code!=Travel::EventCameraFocus && code!=Travel::EventAutomaticCameraFocus && event)event(code,value);
                };
            }
        }
        metadata::FrameActive=false;
        if (!app.Log.empty()) {
#if defined(ODH_VITA_PSP2_TOOLING)
            std::fwrite(app.Log.data(), 1, app.Log.size(), stdout);
            std::fflush(stdout);
#else
            if (auto* log = ActiveSessionLog()) log->Append(app.Log.data(), app.Log.size());
#endif
            app.Log.clear();
        }
        const bool cursorActive=portable.Enabled()?inputFocused():SDL_GetMouseFocus()==window.get() && SDL_GetKeyboardFocus()==window.get();
        const auto cursorPath=!cursorActive?std::string{}:
            (!portable.Enabled() && app.CurrentMode()==simapp::App::Mode::Loading)?std::string("Shared/cursors/HOURGLASS.cur"):
            app.Lot()?app.Lot()->DesktopCameraCursorPath():
            app.Front()?app.Front()->DesktopCursorPath():std::string{};
        if(portable.Enabled()){
            const auto requested=cursorActive?(cursorPath.empty()?std::string("Shared/cursors/Arrow.cur"):cursorPath):std::string{};
            if(requested!=softwareCursorKey){
                softwareCursorKey=requested;
                try {
                    softwareCursor=requested.empty()?nullptr:simapp::UIGraphics::Get().NativeCursor(requested);
                    if(cursorActive&&!softwareCursor)softwareCursor=simapp::UIGraphics::Get().NativeCursor("Shared/cursors/Arrow.cur");
                }catch(const std::exception& error){softwareCursor=nullptr;std::fprintf(stderr,"portable cursor: %s\n",error.what());}
            }
        }else originalCursor.Select(cursorPath);
        const auto consoleField = app.ActiveConsoleTextField();
        const bool wantsTextInput = !consoleField && !consoleKeyboard.Field() &&
            (!softwareKeyboard || app.WantsTextInput());
        if (wantsTextInput != textInputActive) {
            if (wantsTextInput) SDL_StartTextInput();
            else SDL_StopTextInput();
            textInputActive = wantsTextInput;
        }
        studioOrdinaryPresent=true;
#if defined(ODH_VITA_VITAGL)
        const auto& completedScene=app.DrawnFrame();
        const auto& completedCanvas=app.DesktopCanvas();
        const bool deferPresent=requestGpuOverlap && frameWorker && gpuPresenter && havePresented &&
            !renderFailed && !app.QuitRequested && app.CurrentMode()==simapp::App::Mode::Live &&
            completedScene.scene==simapp::FramePresentation::Scene::Lot && !completedScene.modal &&
            !completedScene.pie && !completedScene.cheats && completedScene==lastPresented &&
            app.PortableWorldFrame() && completedCanvas.Width==canvasWidth && completedCanvas.Height==canvasHeight &&
            !presentationCanvasChanged && !consoleField && !consoleKeyboard.Field();
        if(deferPresent) try {
            const auto captured=NowMs();
            pendingGpu.World=app.PortableWorldFrame();
            pendingGpu.NativeHud=completedCanvas.NativeHud();
            pendingGpu.Passive=passiveFrame;
            gpuPresenter->QueueNativeScene(pendingGpu.World);
            const bool cells=requestHudCells && gpuPresenter->UsesDirectHud();
            pendingGpu.DeferredHudCapture=cells && requestDeferredHudCapture;
            pendingGpu.PixelsReady=!pendingGpu.DeferredHudCapture && (cells || !requestGpuBufferSwap);
            pendingGpu.Swapped=false;pendingGpu.PixelTransferMs=0;pendingGpu.HudCaptureMs=0;
            pendingGpu.Hinted=pendingGpu.Scanned=0;
            if(pendingGpu.DeferredHudCapture) {
                pendingGpu.Hud.reset();pendingGpu.HudCoverage.reset();pendingGpu.HudHints.reset();
                if(const auto* coverage=requestHudCoverage?completedCanvas.HudCoverage():nullptr)
                    pendingGpu.HudCoverage=*coverage;
                if(const auto* hints=requestHudPackets?completedCanvas.HudHints():nullptr)
                    pendingGpu.HudHints=*hints;
            } else if(cells) {
                const double transferStarted=NowMs();
                pendingGpu.Hud=hudFrames.Capture(completedCanvas.Px,completedCanvas.Width,completedCanvas.Height,
                    requestHudCoverage?completedCanvas.HudCoverage():nullptr,
                    requestHudPackets?completedCanvas.HudHints():nullptr);
                pendingGpu.Hinted=hudFrames.HintedLast;pendingGpu.Scanned=hudFrames.ScannedLast;
                std::vector<uint32_t>().swap(*pendingGpu.Pixels);
                pendingGpu.PixelTransferMs=NowMs()-transferStarted;
            } else if(pendingGpu.PixelsReady) {
                const double transferStarted=NowMs();
                *pendingGpu.Pixels=completedCanvas.Px;
                pendingGpu.PixelTransferMs=NowMs()-transferStarted;
            }
            pendingGpu.Width=completedCanvas.Width;
            pendingGpu.Height=completedCanvas.Height;
            pendingGpu.Scene=completedScene;
            pendingGpu.Observation=captureStudio(StudioPresentKind::Frame);
            pendingGpu.Tick=cadenceLedger.Active()?studioTick():pendingGpu.Observation.Tick;
            pendingGpu.SimSpeed=app.Lot()?app.Lot()->EffectiveSpeed():-1;
            pendingGpu.Frame=studioFrameId;
            pendingGpu.Viewport=portable.Canvas().Box;
            pendingGpu.CursorX=cursorInput.TouchX;
            pendingGpu.CursorY=cursorInput.TouchY;
            if(portable.Focused() && !cursorInput.PointerCancelled && softwareCursor)
                pendingGpu.Cursor=*softwareCursor;
            else pendingGpu.Cursor.reset();
            pendingGpu.CopyMs=NowMs()-captured;
            pendingGpu.Ready=true;
            if(auto backend=simaudio::GameAudio::Get().Backend())backend->Pump(0);
        } catch(const std::bad_alloc&) {
            pendingGpu.Ready=false;
            pendingGpu.World.reset();
            pendingGpu.Hud.reset();hudFrames.Reset();
            std::fprintf(stderr,"[portable-worker] overlap snapshot allocation failed; presenting synchronously\n");
            present();
        } else {hudFrames.Reset();present();}
#else
        present();
#endif
        studioOrdinaryPresent=false;
        if(presentationCanvasChanged){
            // The renderer has remapped the visual cursor; discard all old
            // geometry input packets and publish cancellation before new ones.
            suppressPrimary|=state.Touching;suppressSecondary|=state.MouseRightHeld;
            keyboard.fill(false);inputs.Cancel(false);
            state=simapp::AppInput();state.DesktopPointer=true;portable.InitialState(state);
            inputs.Push(state,InputKind::State);
            presentationCanvasChanged=false;
        }
        const double completedWork = NowMs() - begin;
        const auto& traceFrame = app.DrawnFrame();
        // Repeated displays are inexpensive but the new-state producer may
        // still be late. Base the Life clock decision on completed jobs.
        if (traceFrame.scene==PresentationScene::Lot)
            power.Observe(NowMs(),completedWork,0,true);
        if (!renderFailed
#if defined(ODH_VITA_VITAGL)
            && !pendingGpu.Ready
#endif
        ) noteCadence(traceFrame,fullSubmittedAt);
        if (lotTrace::Enabled && lotTrace::Map.Measured && !renderFailed &&
            traceFrame.scene == simapp::FramePresentation::Scene::Map) {
            const auto& timings = lotTrace::Map;
            const double submit = NowMs() - mapInputDelivered;
            ++mapProbe.Frames;
            mapProbe.Pick += timings.Pick / 1000.0;
            mapProbe.HitLookup += timings.HitLookup / 1000.0;
            mapProbe.HitCalls += timings.HitCalls;
            mapProbe.HouseRedraw += timings.HouseRedraw / 1000.0;
            mapProbe.HouseRedraws += timings.HouseRedraws;
            mapProbe.HouseRegionPixels += timings.HouseRegionPixels;
            mapProbe.PopupDraw += timings.PopupDraw / 1000.0;
            mapProbe.PopupDraws += timings.PopupDraws;
            mapProbe.PopupHits += timings.PopupHits;
            mapProbe.ToolbarDraw += timings.ToolbarDraw / 1000.0;
            mapProbe.ToolbarPasses += timings.ToolbarPasses;
            mapProbe.ToolbarHits += timings.ToolbarHits;
            mapProbe.Draw += timings.Draw / 1000.0;
            mapProbe.Copy += timings.Copy / 1000.0;
            mapProbe.Selections += timings.Selected;
            if (mapPointerMoved) {
                ++mapProbe.Moves;
                mapProbe.Early += mapEarlyCursor > 0;
                mapProbe.Cursor += mapEarlyCursor > 0 ? mapEarlyCursor : submit;
            }
            if (timings.HoverChanged) { ++mapProbe.Hovers; mapProbe.Hover += submit; }
        }
        if (lotTrace::Enabled && traceFrame.scene == simapp::FramePresentation::Scene::Lot) {
            const auto& stats = app.Stats;
            const auto& sample=lotTrace::Current;
            ++avatarProbe.Frames;avatarProbe.Avatars+=sample.Avatars;
            avatarProbe.Draw+=sample.AvatarDraw;avatarProbe.Geometry+=sample.AvatarGeometry;
            avatarProbe.Lighting+=sample.AvatarLighting;avatarProbe.Raster+=sample.AvatarRaster;
            avatarProbe.Triangles+=sample.AvatarTriangles;avatarProbe.Pixels+=sample.AvatarPixels;
            const LotTracePeak peak{lotTrace::Current, completedWork, stats.Vm, stats.World, frame, traceFrame.house};
            if (stats.Vm > vitaVmPeak.Vm) vitaVmPeak = peak;
            if (stats.World > vitaWorldPeak.World) vitaWorldPeak = peak;
            if (lotTrace::Current.PreDraw.Zoom == 1 && lotTrace::Current.PreDraw.ZoomChanges == 1)
                FSO::Files::RecordVitaSpritePayloads(spritePayloadsBeforeFrame, traceFrame.house);
        }
        const bool deferredSimulation=app.HasDeferredSimulation();
        if (!deferredSimulation)
            performance.Frame(completedWork, app.Stats.Total, app.Stats.Vm, app.Stats.World, app.Stats.Ui,
                static_cast<uint64_t>(std::max(0, app.Stats.Updates)));
        if (completedWork >= 1000) {
            char memory[384]; ConsoleMemoryText(memory, sizeof(memory));
            std::printf("[%s] slow_completed_work_ms=%.2f app_ms=%.2f vm_ms=%.2f world_ms=%.2f ui_ms=%.2f %s\n",
                ConsolePerfTag, completedWork, app.Stats.Total, app.Stats.Vm, app.Stats.World, app.Stats.Ui, memory);
            std::fflush(stdout);
        }
        performanceReport("periodic");
        // Do not report from app.Present: blocking load/save callbacks also use
        // it, before the ordinary frame and its input layer have completed.
        const auto& drawn = app.DrawnFrame();
        if (!renderFailed && (!havePresented || !(drawn == lastPresented))
        ) {
            const char* scene = "other";
            switch (drawn.scene) {
                case simapp::FramePresentation::Scene::Loading: scene = "loading"; break;
                case simapp::FramePresentation::Scene::Map: scene = "map"; break;
                case simapp::FramePresentation::Scene::Lot: scene = "lot"; break;
                default: break;
            }
            std::printf("desktop: presented frame=%d scene=%s house=%d area=%d lot_mode=%d modal=%d family_picker=%d destination_picker=%d cheats=%d pie=%d\n",
                frame, scene, drawn.house, drawn.area, drawn.lot_mode, int(drawn.modal),
                int(drawn.family_picker), int(drawn.destination_picker), int(drawn.cheats), int(drawn.pie));
            std::fflush(stdout);
            lastPresented = drawn;
            havePresented = true;
        }
        if (!renderFailed && havePresented && !app.QuitRequested && inputFocused()) {
            if (auto* log = ActiveSessionLog()) {
                const auto start=NowMs();
                const auto recover = [&] {
                    odh::console::RecoverAfterFrame(*log,static_cast<uint64_t>(start));
                };
                if (bufferRecovery) {
                    FSO::Files::VitaStageBuffer window;
                    recover();
                } else {
                    recover();
                }
#if defined(ODH_VITA_VITAGL)
                // This includes the storage gate. It is not a disk-only time.
                if (cameraTransition(start)) {
                    const auto end=NowMs();
                    char row[160];
                    const int n=std::snprintf(row,sizeof row,
                        "[vita-camera-recovery] frame=%d begin=%.3f end=%.3f\n",frame,start,end);
                    if (n>0 && size_t(n)<sizeof row) cameraPhaseLog.Append(row,size_t(n));
                    else cameraPhaseLog.DropRow();
                }
#endif
            }
        }
        if(!renderFailed && inputFocused())studioFlush(false);
        ++frame;
        if (consoleField && consoleField->OpenKeyboard && !consoleKeyboard.Field() && inputFocused() && !app.QuitRequested) {
            resetCapture("console keyboard opened", true);
            consoleKeyboard.Open(*consoleField);
        }
#if defined(ODH_VITA_VITAGL)
        if (app.HasDeferredSimulation()) {
            // Capture and queue the presentable state before the VM acquires
            // ownership. The render path reads only this frozen packet.
            if (pendingGpu.Ready && !pendingGpu.PixelsReady) {
                try {
                    *pendingGpu.Pixels=app.DesktopCanvas().Px;
                    pendingGpu.PixelsReady=true;
                } catch (const std::bad_alloc&) {
                    if (!presentPendingGpu(&app.DesktopCanvas().Px)) renderFailed=true;
                }
            }
            if (simWorker && pendingGpu.Ready && pendingGpu.PixelsReady && !renderFailed) {
                const auto frozenWorld=pendingGpu.World;
                const auto frozenScene=pendingGpu.Scene;
                const auto frozenCursor=pendingGpu.Cursor;
                const auto frozenTick=pendingGpu.Tick;
                const auto frozenSpeed=pendingGpu.SimSpeed;
                const auto vp=pendingGpu.Viewport;
                const int frozenWidth=pendingGpu.Width,frozenHeight=pendingGpu.Height;
                const int frozenFrame=pendingGpu.Frame;
                const bool traceSim=pipelineTrace && studioMetadata::StudioEnabled && frozenScene.house==traceLot;
                const double posted=NowMs();
                double entered=0,done=0;
                auto seed=FSO::Common::TS1::NaturalPersonCRTStream().State;
                const int mainPriority=sceKernelGetThreadCurrentPriority();
                simWorker->Start([&] {
                    entered=NowMs();
                    static thread_local bool configured=false;
                    if (!configured) {
                        if (mainPriority>=0)
                            sceKernelChangeThreadPriority(sceKernelGetThreadId(),mainPriority+1);
                        odh::vita::CaptureStdio();
                        configured=true;
                    }
                    auto& stream=FSO::Common::TS1::NaturalPersonCRTStream();
                    stream.State=seed;
                    namespace metadata=FSO::Common::VitaVmMetadataTrace;
                    if (metadata::StudioEnabled) {
                        metadata::StudioFrame={};
                        if(metadata::DefinitionSitesEnabled)metadata::ResetDefinitionSites();
                        metadata::FrameActive=true;
                    }
                    struct EndMetadata {
                        ~EndMetadata() { FSO::Common::VitaVmMetadataTrace::FrameActive=false; }
                    } endMetadata;
                    app.RunDeferredSimulation();
                    seed=stream.State;
                    done=NowMs();
                });
                // Mutable simulation and immutable presentation now overlap.
                // Events are polled into the input queue, without touching App.
                if (!presentPendingGpu()) renderFailed=true;
                unsigned repeats=0;
                double lastPoll=NowMs();
                while (!renderFailed && !simWorker->Ready()) {
                    SDL_PumpEvents();
                    const double now=NowMs();
                    portable.Frame(now-lastPoll,state,inputs,inputFocused());
                    lastPoll=now;
                    if (simWorker->Ready()) break;
                    if (nativePacing && displayClock.Remaining(uint16_t(sceDisplayGetVcount()))) {
                        sceKernelDelayThread(1000);
                        continue;
                    }
                    if (!gpuPresenter->Draw(renderer.get(),texture.get(),dvdBackdrop.get(),vp,
                        frozenWidth,frozenHeight,frozenWorld,
                        inputFocused()&&frozenCursor?&*frozenCursor:nullptr,state.TouchX,state.TouchY)) {
                        renderFailed=true;break;
                    }
                    presentDisplay(frozenScene,frozenTick,CadenceSource::Repeat,frozenSpeed);
                    ++repeats;
                    if (traceSim) {
                        char row[192];
                        const int count=std::snprintf(row,sizeof row,
                            "[vita-studio85-repeat] at_ms=%.3f vm_tick=%lld repeat=1 frame=%d\n",
                            NowMs(),static_cast<long long>(frozenTick),frozenFrame);
                        pipelineRow(row,count,sizeof row);
                    }
                }
                const bool ownerBusy=!simWorker->Ready();
                const double ownerWait=ownerBusy?NowMs():0;
                simWorker->Wait();
                if(ownerBusy && frozenScene.lot_mode==0 && !frozenScene.modal && frozenSpeed>0) {
                    ++waitsMeasured.OwnerBlockingCalls;waitsMeasured.OwnerBlockingMs+=NowMs()-ownerWait;
                }
                FSO::Common::TS1::NaturalPersonCRTStream().State=seed;
                if (traceSim) {
                    const auto& sample=studioMetadata::StudioFrame;
                    char row[640];
                    const int count=std::snprintf(row,sizeof row,
                        "[vita-native-sim] frame=%d posted=%.3f entered=%.3f done=%.3f wait_end=%.3f job_wall_ms=%.3f owner_passes=%d tick_before=%lld tick_after=%lld repeats=%u scope38_calls=%llu scope38_ms=%.3f reads=%llu read_ms=%.3f\n",
                        frozenFrame,posted,entered,done,NowMs(),done-entered,app.Stats.Updates,
                        static_cast<long long>(frozenTick),static_cast<long long>(studioTick()),repeats,
                        static_cast<unsigned long long>(sample.Definitions.Calls),sample.Definitions.Total/1000.0,
                        static_cast<unsigned long long>(sample.IO.Reads),sample.IO.ReadTime/1000.0);
                    pipelineRow(row,count,sizeof row);
                }
                if (simWorker->TakeRelease())gpuPresenter->ResetWorld();
                if (auto warm=simWorker->TakeWarm(); warm && !gpuPresenter->Prepare(std::move(warm)))
                    renderFailed=true;
                if (simWorker->TakeProgress()) present();
            } else {
                app.RunDeferredSimulation();
            }
            app.CompleteDeferredSimulation();
            performance.Frame(NowMs()-begin,app.Stats.Total+app.Stats.Vm,
                app.Stats.Vm,app.Stats.World,app.Stats.Ui,
                static_cast<uint64_t>(std::max(0,app.Stats.Updates)));
        }
#endif
        if (options.frames && frame >= options.frames) {
            std::printf("diagnostic: frame limit %d reached; exiting without an automatic save\n", frame);
            break;
        }
        double frameInterval = 1000.0 / 60.0;
        const double remaining = frameInterval - (NowMs() - begin);
        if (remaining >= 1.0) SDL_Delay(static_cast<Uint32>(remaining));
    }
#if defined(ODH_VITA_VITAGL)
    if(pendingGpu.Ready && !renderFailed &&
        !presentPendingGpu(pendingGpu.PixelsReady?nullptr:&app.DesktopCanvas().Px))renderFailed=true;
#endif
    performanceReport("exit", true);
    const double lifeMinutes=waitsMeasured.LifeMs/60000.0;
    if(lifeMinutes>0)std::printf("[vita-native-waits] life_ms=%.3f vblank_calls=%llu vblank_ms=%.3f vblank_calls_per_min=%.3f scene_pending_episodes=%llu scene_pending_ms=%.3f scene_repeats=%llu scene_episodes_per_min=%.3f scene_blocking_calls=%llu scene_blocking_ms=%.3f scene_blocking_per_min=%.3f owner_blocking_calls=%llu owner_blocking_ms=%.3f owner_blocking_per_min=%.3f\n",
        waitsMeasured.LifeMs,static_cast<unsigned long long>(waitsMeasured.VblankCalls),waitsMeasured.VblankMs,
        waitsMeasured.VblankCalls/lifeMinutes,static_cast<unsigned long long>(waitsMeasured.SceneEpisodes),
        waitsMeasured.SceneMs,static_cast<unsigned long long>(waitsMeasured.SceneRepeats),waitsMeasured.SceneEpisodes/lifeMinutes,
        static_cast<unsigned long long>(waitsMeasured.SceneBlockingCalls),waitsMeasured.SceneBlockingMs,waitsMeasured.SceneBlockingCalls/lifeMinutes,
        static_cast<unsigned long long>(waitsMeasured.OwnerBlockingCalls),waitsMeasured.OwnerBlockingMs,waitsMeasured.OwnerBlockingCalls/lifeMinutes);
    if (cadenceEnabled) reportCadence("exit");
    studioFlush(true);
#if defined(ODH_VITA_VITAGL)
    if (cameraPhases) {
        const auto bytes=cameraPhaseLog.Pending();
        const bool ok=cameraPhaseLog.Flush();
        sceClibPrintf("[vita-camera-phases] end bytes=%u dropped=%u written=%d\n",
                      unsigned(bytes),cameraPhaseLog.Dropped(),int(ok));
    }
#endif
    if(!cadenceLedger.Finish())std::fprintf(stderr,"[vita-native-cadence] incomplete ledger\n");
    // The benchmark seed can be applied after the first interactive frame.
    // Keep both timestamps tied to the same loading transition.
    if (recordBatches && !batchLedger.Finish((options.cache / "vita-native-batches.csv").string(),
            loadingProbe.LoadingEnded, loadingProbe.InputReady))
        std::fprintf(stderr, "[vita-native-batches] incomplete ledger\n");
    FSO::Files::PublishVitaSpritePayloads();
    consoleKeyboard.Close();
    SDL_StopTextInput();
    if (!options.screenshot.empty()) {
        const auto& canvas = app.DesktopCanvas();
        // Explicit byte conversion also works on big-endian desktop targets.
        std::vector<uint8_t> bytes(canvas.Px.size() * 4);
        for (size_t i = 0; i < canvas.Px.size(); ++i)
            for (int channel = 0; channel < 4; ++channel)
                bytes[4 * i + channel] = static_cast<uint8_t>(canvas.Px[i] >> (channel * 8));
        if (!st::writePNG(options.screenshot.string(), canvas.Width, canvas.Height, bytes.data()))
            throw std::runtime_error("Cannot write screenshot: " + options.screenshot.string());
        std::printf("diagnostic: screenshot %s\n", options.screenshot.string().c_str());
    }
    if (const auto* session = app.Session())
        std::printf("desktop: session VM updates=%lld, object resets=%d\n",
            static_cast<long long>(session->Updates), session->Resets);
    std::printf("desktop: exit after %d frames, mode=%d\n", frame, static_cast<int>(app.CurrentMode()));
    return renderFailed || app.CurrentMode() == simapp::App::Mode::Error ? 1 : 0;
}
}

int odh::vita::RunHost(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--help" || std::string(argv[i]) == "-h") { Usage(); return 0; }
    int status = 1;
    try { status = Run(Parse(argc, argv)); }
    catch (const std::exception& error) {
        std::fprintf(stderr, "OpenDollhouse: %s\n", error.what());
        if (auto* log = ActiveSessionLog()) log->Note(odh::console::SessionLog::Event::RuntimeError, -1, 0, error.what());
        ConsoleStage("exception");
    }
    ExportSessionLog();
#if defined(ODH_VITA_PSP2_TOOLING)
    std::fflush(stdout);
    std::fflush(stderr);
#endif
    return status;
}
