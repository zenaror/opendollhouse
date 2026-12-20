/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. See https://mozilla.org/MPL/2.0/. */
#include <SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include "app/App.h"
#include "common/VitaLotTrace.h"
#if defined(ODH_PLATFORM_VITA)
#include <psp2/power.h>
#endif
#include "app/front/FrontEnd.h"
#include "app/front/FrontAudio.h"
#include "audio/GameAudio.h"
#include "core/png.h"
#include "SdlAudio.h"
#include "InputSequence.h"
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH) || defined(__ANDROID__)
#include "SdlCanvasUpload.h"
#endif
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
#include "SdlConsoleKeyboard.h"
#include "SdlPortableLanguage.h"
#include "app/HandheldLanguage.h"
#endif
#include "SdlPortableInput.h"
#include "SdlCanvasWindow.h"
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH) || defined(__ANDROID__)
#define ODH_PORTABLE_DIAGNOSTICS 1
#include "ConsoleDiagnostics.h"
#include <malloc.h>
#endif
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH) || defined(__ANDROID__)
#include "files/FilePool.h"
#include "platform/common/SessionLogHooks.h"
#if defined(__ANDROID__)
#include "platform/common/SessionLog.h"
#else
#include "platform/common/NewlibSessionLog.h"
#endif
#endif
#if defined(ODH_PLATFORM_VITA)
#include <psp2/appmgr.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/sysmem.h>
#include "../vita/DevBridge.h"
#include "../vita/StdioCapture.h"
#elif defined(ODH_PLATFORM_SWITCH)
#include <switch.h>
#elif defined(__ANDROID__)
#include "../android/AndroidDiagnostics.h"
#endif
#include "app/buy/UIObjectHolder.h"
#include "app/front/ThaiLineBreaks.h"
#include "DesktopHotkeys.h"
#include "SdlLanguageKeys.h"
#include "SdlOriginalCursor.h"
#include "language_picker.hpp"
#include "odh/profile_startup.hpp"
#include "reference_patch_setup.hpp"
#include "odh/host_filesystem.hpp"
#if !defined(ODH_PLATFORM_VITA) && !defined(ODH_PLATFORM_SWITCH)
#include "DesktopPaths.h"
#endif
#ifdef ODH_DESKTOP_LANGUAGE_SETUP
#ifndef _WIN32
#include "linux_language_setup.hpp"
#else
#include "app/HandheldLanguage.h"
#endif
#include "app/ui/OriginalTextBackend.h"
#endif
#ifdef ODH_DESKTOP_PANGO
#include "linux_text_runtime.hpp"
#endif
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
#include "../console/DevicePaths.h"
#endif
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace {
namespace fs = std::filesystem;

struct Options {
    fs::path data, saves, cache, screenshot, patches, importPatches;
    int width = 800, height = 600, frames = 0;
    uint8_t language = 1;
    bool skipIntro = false, silent = false;
    bool languageExplicit = false, chooseLanguage = false;
#if defined(__ANDROID__)
    bool canvasBands = false;
#endif
};

void Usage() {
    std::puts("OpenDollhouse — native desktop application\n"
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
#if defined(__ANDROID__)
        "  --canvas-bands   Diagnostic: compare full-width band uploads on Android\n"
#endif
        "  --help            Show this help without opening a window\n\n"
        "The PC uses one screen. Saves, cache and data directories must not overlap.");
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
#if defined(__ANDROID__)
        else if (key == "--canvas-bands") result.canvasBands = true;
#endif
        else throw std::runtime_error("Unknown option: " + key);
    }
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
    if (result.data.empty() || result.saves.empty() || result.cache.empty())
        throw std::runtime_error("--data-root, --save-root and --cache-dir are required; use --help.");
#endif
#if !defined(ODH_DESKTOP_LANGUAGE_SETUP) && !defined(ODH_PLATFORM_VITA) && !defined(ODH_PLATFORM_SWITCH)
    if(result.chooseLanguage && !result.languageExplicit)
        throw std::runtime_error("Use --language on this platform.");
#endif
    return result;
}

void Prepare(Options& o) {
#if !defined(ODH_PLATFORM_VITA) && !defined(ODH_PLATFORM_SWITCH)
    if (o.data.empty()) {
        std::unique_ptr<char, decltype(&SDL_free)> base(SDL_GetBasePath(), SDL_free);
        o.data = odh_host::desktop_installed_data_root(base ? fs::u8path(base.get()) : fs::path{});
    }
    const auto environment = [](const char* name) {
#ifdef _WIN32
        // Environment values are UTF-16 on Windows; narrow getenv uses the ACP.
        std::wstring wideName;
        for (const char c : std::string(name)) wideName.push_back(static_cast<wchar_t>(c));
        const wchar_t* value = _wgetenv(wideName.c_str());
        return value ? fs::path(value).u8string() : std::string{};
#else
        const char* value = std::getenv(name); return value ? std::string(value) : std::string{};
#endif
    };
    odh_host::DesktopUserEnvironment user{environment("ODH_SAVE_ROOT"), environment("ODH_CACHE_ROOT"),
        environment("XDG_DATA_HOME"), environment("XDG_CACHE_HOME"), environment("HOME")};
#if defined(__linux__) && !defined(__ANDROID__)
    odh_host::desktop_writable_defaults(o.saves, o.cache, {}, user, true);
#else
    // Fully explicit paths do not need a writable platform preference directory.
    std::unique_ptr<char, decltype(&SDL_free)> prefs(
        ((o.saves.empty() && user.saves.empty()) || (o.cache.empty() && user.cache.empty()))
            ? SDL_GetPrefPath(nullptr, "opendollhouse") : nullptr, SDL_free);
    odh_host::desktop_writable_defaults(o.saves, o.cache,
        prefs ? fs::u8path(prefs.get()) : fs::path{}, user, false);
#endif
#endif
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
#ifdef ODH_PLATFORM_VITA
    const std::string mount = "ux0";
#else
    const std::string mount = "sdmc";
#endif
    o.data = odh::console::DevicePath(o.data.generic_string(), mount);
    o.saves = odh::console::DevicePath(o.saves.generic_string(), mount);
    o.cache = odh::console::DevicePath(o.cache.generic_string(), mount);
    if (!o.patches.empty()) o.patches = odh::console::DevicePath(o.patches.generic_string(), mount);
    if (!o.importPatches.empty()) o.importPatches = odh::console::DevicePath(o.importPatches.generic_string(), mount);
#else
    o.data = fs::canonical(o.data);
    o.saves = fs::weakly_canonical(fs::absolute(o.saves));
    o.cache = fs::weakly_canonical(fs::absolute(o.cache));
    if (!o.patches.empty()) o.patches = fs::canonical(o.patches);
#endif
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
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
        o.screenshot = odh::console::DevicePath(o.screenshot.generic_string(), mount);
#else
        o.screenshot = fs::weakly_canonical(fs::absolute(o.screenshot));
#endif
        if (odh::hostfs::contains_path(o.data, o.screenshot) || odh::hostfs::contains_path(o.saves, o.screenshot))
            throw std::runtime_error("Diagnostic screenshots must be outside game data and saves.");
    }
    odh_host::validate_reference_patch_source(o.saves,o.importPatches);
    odh_host::validate_reference_patch_source(o.cache,o.importPatches);
    if (!o.screenshot.empty()) odh_host::validate_reference_patch_source(o.screenshot,o.importPatches);
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
    odh::console::EnsureDeviceDirectory(o.saves.generic_string());
    odh::console::EnsureDeviceDirectory(o.cache.generic_string());
#else
    const bool newSaveRoot = !fs::exists(o.saves);
    fs::create_directories(o.saves);
    if (newSaveRoot && (odh::hostfs::contains_path(o.saves, o.cache) ||
                        odh::hostfs::contains_path(o.cache, o.saves) ||
                        (!o.screenshot.empty() && odh::hostfs::contains_path(o.saves, o.screenshot))))
        throw std::runtime_error("The new save directory overlaps the selected cache or screenshot.");
    fs::create_directories(o.cache);
#endif
}

#if defined(ODH_PORTABLE_DIAGNOSTICS)
std::string SessionLogPath;
#if defined(__ANDROID__)
std::unique_ptr<odh::console::SessionLog> AndroidLog;
FILE* AndroidLogStream = nullptr;
FILE* AndroidOriginalOutput = nullptr;
FILE* AndroidOriginalError = nullptr;
int WriteAndroidLog(void* context, const char* bytes, int count) {
    if (count > 0) static_cast<odh::console::SessionLog*>(context)->Append(bytes, size_t(count));
    return count;
}
#endif

odh::console::SessionLog* ActiveSessionLog() noexcept {
#if defined(__ANDROID__)
    return AndroidLogStream ? AndroidLog.get() : nullptr;
#else
    return &odh::console::CapturedLog();
#endif
}

void OpenSessionLog(const fs::path& path, const fs::path& fallback = {}) {
    SessionLogPath = path.string();
#if defined(ODH_PLATFORM_VITA)
    odh::vita::CaptureStdio();
#elif defined(ODH_PLATFORM_SWITCH)
    const bool output = odh::console::CaptureStream(stdout);
    const bool error = odh::console::CaptureStream(stderr);
    std::printf("[switch-stdio] stdout=%d stderr=%d sink=ram\n", output, error);
#else
    AndroidLog = std::make_unique<odh::console::SessionLog>();
    AndroidLogStream = fwopen(AndroidLog.get(), WriteAndroidLog);
    if (!AndroidLogStream || std::setvbuf(AndroidLogStream, nullptr, _IONBF, 0) != 0) {
        if (AndroidLogStream) std::fclose(AndroidLogStream);
        AndroidLogStream = nullptr;
        AndroidLog.reset();
        SessionLogPath.clear();
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Could not capture Android session log");
        return;
    }
    AndroidOriginalOutput = stdout;
    AndroidOriginalError = stderr;
    stdout = stderr = AndroidLogStream;
#endif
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
#if defined(__ANDROID__)
    stdout = AndroidOriginalOutput;
    stderr = AndroidOriginalError;
    std::fclose(AndroidLogStream);
    AndroidLogStream = nullptr;
    if (!AndroidLog->Export(SessionLogPath, &error))
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", error.c_str());
    AndroidLog.reset();
#else
    if (!odh::console::CapturedLog().Export(SessionLogPath, &error)) {
#if defined(ODH_PLATFORM_VITA)
        sceClibPrintf("OpenDollhouse: %s\n", error.c_str());
#else
        svcOutputDebugString(error.data(), error.size());
#endif
    }
#endif
    SessionLogPath.clear();
}
#else
void OpenLog(const fs::path& path) {
    FILE* log = std::fopen(path.string().c_str(), "a");
    if (!log) throw std::runtime_error("Cannot open log: " + path.string());
    std::printf("Log: %s\n", path.string().c_str());
    std::fflush(stdout);
#ifdef _WIN32
    const int resultOut = _dup2(_fileno(log), _fileno(stdout));
    const int resultErr = _dup2(_fileno(log), _fileno(stderr));
#else
    const int resultOut = dup2(fileno(log), fileno(stdout));
    const int resultErr = dup2(fileno(log), fileno(stderr));
#endif
    std::fclose(log);
    if (resultOut < 0 || resultErr < 0) throw std::runtime_error("Cannot redirect application log.");
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
}
#endif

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

#ifdef ODH_DESKTOP_LANGUAGE_SETUP
std::optional<uint8_t> ChooseLanguage(SDL_Window* window,SDL_Renderer* renderer,SDL_Texture* texture,
        int width,int height,uint8_t initial,bool invalidSettings) {
    simapp::original::InstallTextBackendIfNeeded();
    odh_host::LanguagePicker picker(initial);
    const auto windowID=SDL_GetWindowID(window);
    bool dirty=true;std::optional<std::pair<int,int>> pressed;
    for(;;){
        if(dirty){
            std::string_view notice;
            if(invalidSettings){
                notice=picker.language()==14 ?
                    "Configurações ilegíveis. Confirme para guardar uma cópia e criar novas configurações." :
                    "Unreadable settings: confirm to preserve a backup and create new settings.";
            }
            const auto frame=picker.draw(width,height,false,true,notice,{},true);
            SDL_SetWindowTitle(window,picker.title(false).c_str());
            if(SDL_UpdateTexture(texture,nullptr,frame.pixels.data(),width*4)!=0 ||
               SDL_RenderClear(renderer)!=0 || SDL_RenderCopy(renderer,texture,nullptr,nullptr)!=0)
                throw std::runtime_error(std::string("Language picker presentation failed: ")+SDL_GetError());
            SDL_RenderPresent(renderer);dirty=false;
        }
        SDL_Event event;
        if(!SDL_WaitEventTimeout(&event,100))continue;
        if(event.type==SDL_QUIT)return {};
        using odh::desktop::LanguageKey;
        switch (odh::desktop::PickerKey(event, windowID)) {
            case LanguageKey::Previous: picker.move(-1); dirty=true; break;
            case LanguageKey::Next: picker.move(1); dirty=true; break;
            case LanguageKey::Confirm: return picker.language();
            case LanguageKey::Cancel: return {};
            case LanguageKey::None: break;
        }
        if(event.type==SDL_WINDOWEVENT && event.window.windowID==windowID){
            dirty=true;if(event.window.event==SDL_WINDOWEVENT_FOCUS_LOST)pressed.reset();
        }
        if((event.type==SDL_MOUSEBUTTONDOWN||event.type==SDL_MOUSEBUTTONUP) &&
           event.button.windowID==windowID && event.button.button==SDL_BUTTON_LEFT){
            // SDL supplies logical coordinates in this existing window.
            const auto point=std::make_pair(event.button.x,event.button.y);
            if(event.type==SDL_MOUSEBUTTONDOWN)pressed=point;
            else {
                auto down=picker,up=picker;
                if(pressed && down.click(pressed->first,pressed->second,width) &&
                   up.click(point.first,point.second,width) && down.language()==up.language())return up.language();
                pressed.reset();
            }
        }
    }
}
#endif

struct SdlLifetime { ~SdlLifetime() { SDL_Quit(); } };
struct AudioLifetime { ~AudioLifetime() { simaudio::GameAudio::Get().Shutdown(); } };

#if defined(ODH_PORTABLE_DIAGNOSTICS)
#if defined(ODH_PLATFORM_VITA)
constexpr const char* ConsolePerfTag="vita-perf";
#elif defined(ODH_PLATFORM_SWITCH)
constexpr const char* ConsolePerfTag="switch-perf";
#else
constexpr const char* ConsolePerfTag="android-perf";
#endif
// Allocator free blocks are separate from the platform's process or kernel
// memory measurements; report those domains independently.
void ConsoleMemoryText(char* buffer, size_t size) {
#if defined(__ANDROID__)
    odh::android::MemoryText(buffer,size);
#else
    const auto heap = mallinfo();
#if defined(ODH_PLATFORM_VITA)
    SceKernelFreeMemorySizeInfo freeMemory{};
    freeMemory.size = sizeof(freeMemory);
    const int result = sceKernelGetFreeMemorySize(&freeMemory);
    std::snprintf(buffer, size,
        "heap_used=%llu heap_arena=%llu heap_free_blocks=%llu os_user_free=%d cdram_free=%d phycont_free=%d mem_status=%d",
        static_cast<unsigned long long>(heap.uordblks), static_cast<unsigned long long>(heap.arena),
        static_cast<unsigned long long>(heap.fordblks), result < 0 ? -1 : freeMemory.size_user,
        result < 0 ? -1 : freeMemory.size_cdram, result < 0 ? -1 : freeMemory.size_phycont, result);
#else
    u64 total=0,used=0;
    const Result totalResult=svcGetInfo(&total,InfoType_TotalMemorySize,CUR_PROCESS_HANDLE,0);
    const Result usedResult=svcGetInfo(&used,InfoType_UsedMemorySize,CUR_PROCESS_HANDLE,0);
    std::snprintf(buffer,size,
        "heap_used=%llu heap_arena=%llu heap_free_blocks=%llu process_total=%llu process_used=%llu total_status=%u used_status=%u",
        static_cast<unsigned long long>(heap.uordblks),static_cast<unsigned long long>(heap.arena),
        static_cast<unsigned long long>(heap.fordblks),static_cast<unsigned long long>(total),
        static_cast<unsigned long long>(used),unsigned(totalResult),unsigned(usedResult));
#endif
#endif
}
std::string ConsoleMemoryInfo() { char buffer[256]; ConsoleMemoryText(buffer, sizeof(buffer)); return buffer; }
void ConsoleStage(const char* stage) {
    char memory[256]; ConsoleMemoryText(memory, sizeof(memory));
    std::printf("[%s] ms=%.1f stage=%s %s\n", ConsolePerfTag, NowMs(), stage, memory);
    std::fflush(stdout);
}
#endif

#if !defined(ODH_DESKTOP_PANGO)
bool LoadStartupThaiDictionary() {
    using namespace simapp::front;
#if defined(ODH_PLATFORM_SWITCH)
    return LoadThaiLineBreakDictionary("sdmc:/switch/OpenDollhouse/thai-breaks.bin");
#elif defined(ODH_PLATFORM_VITA)
    return LoadThaiLineBreakDictionary("ux0:/data/OpenDollhouse/thai-breaks.bin") ||
           LoadThaiLineBreakDictionary("app0:/thai-breaks.bin");
#elif defined(__ANDROID__)
    // SDL resolves this name against the APK assets. Nothing is copied to disk,
    // and the renderer never opens the asset during gameplay.
    const auto close = [](SDL_RWops* file) { SDL_RWclose(file); };
    std::unique_ptr<SDL_RWops, decltype(close)> file(SDL_RWFromFile("thai-breaks.bin", "rb"), close);
    if (!file) return false;
    const auto size = SDL_RWsize(file.get());
    if (size <= 0 || size > static_cast<Sint64>(ThaiLineBreakDictionaryMaxBytes)) return false;
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    return SDL_RWread(file.get(), bytes.data(), 1, bytes.size()) == bytes.size() &&
           SetThaiLineBreakDictionary(std::move(bytes));
#else
    std::unique_ptr<char, decltype(&SDL_free)> base(SDL_GetBasePath(), SDL_free);
    if (!base) return false;
    const auto path = (fs::u8path(base.get()) / "../share/opendollhouse/thai-breaks.bin").lexically_normal().u8string();
    return LoadThaiLineBreakDictionary(std::string_view(reinterpret_cast<const char*>(path.data()), path.size()));
#endif
}
#endif

int Run(Options options) {
    Prepare(options);
#ifdef __APPLE__
    // Only write the .command launch record after Prepare has checked all roots.
    if (std::getenv("ODH_MAC_LAUNCHER")) {
        if (FILE* record = std::fopen((options.cache / "launcher.log").c_str(), "a")) {
            std::fprintf(record, "OpenDollhouse launch\nGame data: %s\nSaves: %s\nLog: %s/opendollhouse.log\n",
                         options.data.c_str(), options.saves.c_str(), options.cache.c_str());
            std::fclose(record);
        }
    }
#endif
#if defined(ODH_PORTABLE_DIAGNOSTICS)
    fs::path logDirectory = options.cache;
#if defined(ODH_PLATFORM_VITA)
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
#endif
#if defined(ODH_PLATFORM_VITA)
    const auto bridgeLog = bridgeLogs / "opendollhouse-session.log";
    OpenSessionLog(logDirectory / bridgeLog.filename(), options.cache / bridgeLog.filename());
    std::printf("[vita-bridge] title_id=ODH000001 log_destination=%s\n",
                SessionLogPath == bridgeLog.string() ? "bridge" : "cache");
#else
    OpenSessionLog(logDirectory / "opendollhouse-session.log");
#endif
    ConsoleStage("startup");
#else
    OpenLog(options.cache / "opendollhouse.log");
#endif
    const auto preparePatches = [&](const fs::path& importSource) {
        const auto selection = odh_host::prepare_reference_patches(options.saves, importSource, options.patches);
        options.patches = selection.root;
        std::printf("resource patches: %s\n", selection.diagnostic.c_str());
    };
#if !defined(ODH_PLATFORM_VITA) && !defined(ODH_PLATFORM_SWITCH)
    preparePatches(options.importPatches);
#endif
    std::printf("\nOpenDollhouse desktop: single canvas %dx%d\n", options.width, options.height);
#ifdef ODH_DESKTOP_LANGUAGE_SETUP
#ifdef _WIN32
    const auto saveRoot = options.saves.generic_string();
    const auto savedLanguage = !options.languageExplicit
        ? simapp::ReadHandheldLanguage(saveRoot) : std::optional<uint8_t>{};
    if (savedLanguage) options.language = *savedLanguage;
#else
    odh_host::LinuxLanguageSetup languageSetup;
    if(!options.languageExplicit){
        languageSetup.load();
        options.language=odh_host::game_language_or_english(languageSetup.config.language_code);
        if(!languageSetup.readable)std::fprintf(stderr,"language settings: %s\n",languageSetup.diagnostic.c_str());
    }
#endif
#endif
    SDL_SetMainReady();
#if defined(ODH_PLATFORM_VITA)
    constexpr auto portableProfile=odh::desktop::PortableInputProfile::Vita;
#elif defined(ODH_PLATFORM_SWITCH)
    constexpr auto portableProfile=odh::desktop::PortableInputProfile::Switch;
#elif defined(__ANDROID__)
    constexpr auto portableProfile=odh::desktop::PortableInputProfile::Android;
#else
    constexpr auto portableProfile=odh::desktop::PortableInputProfile::Disabled;
#endif
    constexpr bool portableEnabled=portableProfile!=odh::desktop::PortableInputProfile::Disabled;
    odh::desktop::SdlPortableInput::Configure(portableProfile);
#if defined(__ANDROID__)
    // Let the engine honor Background Simulation when an Activity is hidden.
    // SDL still owns the surface, audio device and resume events.
    SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "0");
#endif
    const auto controllerFlags=portableEnabled?(SDL_INIT_JOYSTICK|SDL_INIT_GAMECONTROLLER):0u;
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_EVENTS | controllerFlags) != 0)
        throw std::runtime_error(std::string("SDL initialization failed: ") + SDL_GetError());
    SdlLifetime sdlLifetime;
#if !defined(ODH_DESKTOP_PANGO)
    std::printf("[ui] Thai word wrapping: %s\n",
        LoadStartupThaiDictionary() ? "TLWG dictionary loaded" : "built-in ICU dictionary");
#endif
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    const SDL_Point* fixedDisplay=nullptr;
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
    SDL_Point physicalSize{};
#endif
#if defined(ODH_PLATFORM_VITA)
    SDL_DisplayMode displayMode{};
    if(SDL_GetCurrentDisplayMode(0,&displayMode)!=0||displayMode.w<=0||displayMode.h<=0)
        throw std::runtime_error(std::string("Cannot query Vita display: ")+SDL_GetError());
    physicalSize={displayMode.w,displayMode.h};fixedDisplay=&physicalSize;
#elif defined(ODH_PLATFORM_SWITCH)
    // SDL's Switch mode list is static1920x1080, whereas the native layer
    // reports its initial buffer extent (normally1280x720). Query BEFORE
    // SDL_CreateWindow changes that extent to the requested window size.
    u32 nativeWidth=0,nativeHeight=0;
    const Result dimensionsResult=nwindowGetDimensions(nwindowGetDefault(),&nativeWidth,&nativeHeight);
    if(R_FAILED(dimensionsResult)||!nativeWidth||!nativeHeight||nativeWidth>16384||nativeHeight>16384)
        throw std::runtime_error("Cannot query Switch native window dimensions: "+std::to_string(dimensionsResult));
    physicalSize={int(nativeWidth),int(nativeHeight)};fixedDisplay=&physicalSize;
#endif
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        odh::desktop::CreateCanvasWindow(options.width,options.height,fixedDisplay),SDL_DestroyWindow);
    if (!window) throw std::runtime_error(std::string("Cannot create window: ") + SDL_GetError());
    const auto createRenderer = [&] {
        auto* result = SDL_CreateRenderer(window.get(), -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        return result ? result : SDL_CreateRenderer(window.get(), -1, SDL_RENDERER_SOFTWARE);
    };
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer(createRenderer(), SDL_DestroyRenderer);
    if (!renderer) throw std::runtime_error(std::string("Cannot create renderer: ") + SDL_GetError());
    if (!portableEnabled && SDL_RenderSetLogicalSize(renderer.get(), options.width, options.height) != 0)
        throw std::runtime_error(std::string("Cannot set canvas size: ") + SDL_GetError());
    const auto createTexture = [&] {
        return SDL_CreateTexture(renderer.get(), SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING,
                                 options.width, options.height);
    };
    std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> texture(createTexture(), SDL_DestroyTexture);
    if (!texture) throw std::runtime_error(std::string("Cannot create screen texture: ") + SDL_GetError());
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
    const auto recreateScreenTexture = [&]() -> SDL_Texture* {
        texture.reset();
        texture.reset(createTexture());
        if (!texture) throw std::runtime_error(std::string("Cannot restore screen texture: ") + SDL_GetError());
        return texture.get();
    };
#endif

    odh::desktop::SdlPortableInput portable(window.get(),renderer.get(),options.width,options.height,portableProfile);
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
    std::printf("[presentation] requested_native=%dx%d engine_canvas=%dx%d fixed_display=1\n",
        physicalSize.x,physicalSize.y,options.width,options.height);
    portable.LogGeometry("startup");
#elif defined(__ANDROID__)
    portable.LogGeometry("startup");
#endif
    simapp::AppInput cursorInput;cursorInput.TouchX=cursorInput.TouchY=-1;
    const odh::CursorImage* softwareCursor=nullptr;
    std::string softwareCursorKey;
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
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
#endif
    AudioLifetime audioLifetime;
#ifdef ODH_DESKTOP_PANGO
    // Keep the preserved font-map cache for the complete UI session instead
    // of creating a separate map for every measurement and label.
    odh_host::LinuxTextRuntime textRuntime;
#endif
#ifdef ODH_DESKTOP_LANGUAGE_SETUP
#ifdef _WIN32
    const bool needsLanguageChoice = !savedLanguage || !odh_host::has_default_neighborhood(options.saves);
    const bool invalidSettings = !savedLanguage && simapp::HasHandheldLanguageRecord(saveRoot);
#else
    const bool needsLanguageChoice = !options.languageExplicit && languageSetup.needs_choice_for_save(options.saves);
    const bool invalidSettings = !languageSetup.readable;
#endif
    if(!options.languageExplicit && (options.chooseLanguage || needsLanguageChoice)){
        const auto chosen=ChooseLanguage(window.get(),renderer.get(),texture.get(),options.width,options.height,
            options.language,invalidSettings);
        if(!chosen)return 0;
#ifdef _WIN32
        if(!simapp::WriteHandheldLanguage(saveRoot,*chosen)){
            const auto error = "Could not save the selected language in " + saveRoot + "/language.txt";
            std::fprintf(stderr,"OpenDollhouse: %s\n",error.c_str());
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"OpenDollhouse",error.c_str(),window.get());
            return 1;
        }
#else
        fs::path backup;std::string error;
        if(!languageSetup.confirm(*chosen,backup,error)){
            const std::string message="Could not save the selected language. "+error+
                (backup.empty()?"":" Previous settings are preserved at "+backup.string());
            const std::string userMessage=*chosen==14 ?
                "Não foi possível salvar o idioma. Consulte o registro do OpenDollhouse para obter detalhes." : message;
            std::fprintf(stderr,"OpenDollhouse: %s\n",message.c_str());
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"OpenDollhouse",userMessage.c_str(),window.get());
            return 1;
        }
        if(!backup.empty())std::printf("language settings preserved at %s\n",backup.string().c_str());
#endif
        options.language=*chosen;
        SDL_SetWindowTitle(window.get(),"OpenDollhouse");
        // No picker key/release can activate the next screen.
        SDL_FlushEvents(SDL_KEYDOWN,SDL_KEYUP);
        SDL_FlushEvents(SDL_MOUSEBUTTONDOWN,SDL_MOUSEBUTTONUP);
    }
#ifdef _WIN32
    std::printf("[language] selected=%s code=%u\n", odh_host::game_languages[options.language-1].tag,
                unsigned(options.language));
#endif
#endif
    simapp::App app;
#if defined(ODH_PLATFORM_VITA) && defined(ODH_PORTABLE_DIAGNOSTICS)
    std::error_code canvasMarkerError;
    const bool vitaFullCanvas = fs::is_regular_file(options.saves / "vita-canvas-full", canvasMarkerError);
    using CanvasRegion = odh::desktop::SdlCanvasUpload::Region;
    odh::desktop::SdlCanvasUpload canvasUpload(vitaFullCanvas ? CanvasRegion::FullFrame : CanvasRegion::Bounds);
    double vitaCanvasUploadMs = 0.0;
#elif defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
    odh::desktop::SdlCanvasUpload canvasUpload;
#elif defined(__ANDROID__)
    odh::desktop::SdlCanvasUpload canvasUpload(odh::desktop::SdlCanvasUpload::Region::FullWidthBands);
    const bool useCanvasBands = options.canvasBands && options.width == 800 && options.height == 600;
    std::uint64_t fullCanvasBytes = 0;
    bool rebuildAndroidTexture = false;
    bool androidNeedsFrame = false;
    bool androidInBackground = false;
    SDL_Point lastAndroidCursor{-1, -1};
#endif
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH) || defined(__ANDROID__)
    const odh::CursorImage* paintedImage = nullptr;
    SDL_Point paintedPoint{};
#endif
#if defined(ODH_PORTABLE_DIAGNOSTICS)
    odh::desktop::ConsoleFrameWindow performance(NowMs());
#if defined(ODH_PLATFORM_VITA)
    namespace lotTrace = FSO::Common::VitaLotTrace;
    struct {
        double Pick=0, Draw=0, Copy=0, Cursor=0, Hover=0;
        unsigned Frames=0, Moves=0, Early=0, Hovers=0, Selections=0;
    } mapProbe;
    std::error_code traceMarkerError;
    lotTrace::Enabled = fs::is_regular_file(options.saves / "vita-lot-trace", traceMarkerError);
    if (lotTrace::Enabled) {
        std::puts("[vita-lot-trace] enabled");
        if (fs::is_regular_file(options.saves / "vita-sprite-cache", traceMarkerError)) {
            FSO::Files::EnableVitaSpritePayloadCache(options.data.generic_string());
            const auto manifest = options.saves / "vita-sprite-warm.tsv";
            const auto recording = fs::is_regular_file(options.saves / "vita-sprite-record", traceMarkerError)
                ? (options.saves / "vita-sprite-observed.tsv").generic_string() : std::string{};
            FSO::Files::ConfigureVitaSpritePrefetch(
                fs::is_regular_file(manifest, traceMarkerError) ? manifest.generic_string() : std::string{}, recording);
        }
    }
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
                std::printf("[vita-world-composite] frame=%d merge_ms=%.2f replay_ms=%.2f shadows_inclusive_ms=%.2f replays=%u replay_pixels=%llu\n",
                    Frame, rebuild.Merge / 1000.0, rebuild.Replay / 1000.0, rebuild.Shadows / 1000.0,
                    rebuild.Replays, static_cast<unsigned long long>(rebuild.ReplayPixels));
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
#endif
    auto performanceIo = FSO::Files::FilePool::Stats;
#if defined(ODH_PLATFORM_VITA) || defined(__ANDROID__)
    struct {
        unsigned long long Polls=0, Events=0, Axes=0, RightStick=0, Touches=0, Front=0, Rear=0, Delivered=0;
        double LastPoll=0, MaxPollGap=0;
        int TouchX=-1, TouchY=-1;
        size_t Queued=0, QueuePeak=0;
    } inputDiagnostics;
#endif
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
        char memory[256]; ConsoleMemoryText(memory, sizeof(memory));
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
#if defined(ODH_PLATFORM_VITA) || defined(__ANDROID__)
        // Read the already opened mapped controller without pumping SDL again.
        auto* diagnosticPad = portable.HasController()
            ? SDL_GameControllerFromInstanceID(portable.ControllerId()) : nullptr;
#if defined(__ANDROID__)
        constexpr const char* inputTag="android-input";
#else
        constexpr const char* inputTag="vita-input";
#endif
        std::printf("[%s] phase=%s polls=%llu poll_gap_max_ms=%.2f events=%llu axis_events=%llu rightstick_events=%llu touch_events=%llu "
#if defined(ODH_PLATFORM_VITA)
            "front_events=%llu rear_events=%llu "
#endif
            "delivered=%llu controller=%d focus=%d right_raw_x=%d right_raw_y=%d "
            "touch_x=%d touch_y=%d queued=%llu queue_peak=%llu\n", inputTag, phase, inputDiagnostics.Polls, inputDiagnostics.MaxPollGap,
            inputDiagnostics.Events, inputDiagnostics.Axes, inputDiagnostics.RightStick, inputDiagnostics.Touches,
#if defined(ODH_PLATFORM_VITA)
            inputDiagnostics.Front,inputDiagnostics.Rear,
#endif
            inputDiagnostics.Delivered, int(diagnosticPad!=nullptr), int(portable.Focused()),
            diagnosticPad ? int(SDL_GameControllerGetAxis(diagnosticPad,SDL_CONTROLLER_AXIS_RIGHTX)) : 0,
            diagnosticPad ? int(SDL_GameControllerGetAxis(diagnosticPad,SDL_CONTROLLER_AXIS_RIGHTY)) : 0,
            inputDiagnostics.TouchX, inputDiagnostics.TouchY, static_cast<unsigned long long>(inputDiagnostics.Queued),
            static_cast<unsigned long long>(inputDiagnostics.QueuePeak));
        inputDiagnostics.Polls=inputDiagnostics.Events=inputDiagnostics.Axes=inputDiagnostics.RightStick=0;
        inputDiagnostics.Touches=inputDiagnostics.Front=inputDiagnostics.Rear=inputDiagnostics.Delivered=0;
        inputDiagnostics.MaxPollGap=0;inputDiagnostics.QueuePeak=inputDiagnostics.Queued;
#endif
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
        std::printf("[portable-display] canvas_bytes=%llu presents=%llu\n",
            static_cast<unsigned long long>(canvasUpload.bytes),static_cast<unsigned long long>(performance.Presents));
        canvasUpload.bytes=0;
#if defined(ODH_PLATFORM_VITA)
        std::printf("[vita-display] canvas_diff_and_transfer_avg_ms=%.2f\n", vitaCanvasUploadMs / presents);
        vitaCanvasUploadMs = 0.0;
#endif
#elif defined(__ANDROID__)
        std::printf("[portable-display] mode=%s canvas_bytes=%llu presents=%llu\n", useCanvasBands ? "bands" : "full",
            static_cast<unsigned long long>(canvasUpload.bytes + fullCanvasBytes),
            static_cast<unsigned long long>(performance.Presents));
        canvasUpload.bytes = fullCanvasBytes = 0;
#endif
#if defined(ODH_PLATFORM_VITA)
        if (lotTrace::Enabled) {
            vitaVmPeak.Report("vm");
            vitaWorldPeak.Report("world", true);
            if (mapProbe.Frames) {
                std::printf("[vita-map] frames=%u moves=%u early_cursor=%u hover_changes=%u selections=%u "
                    "pick_avg_ms=%.2f draw_avg_ms=%.2f copy_avg_ms=%.2f cursor_submit_avg_ms=%.2f hover_submit_avg_ms=%.2f "
                    "arm_mhz=%d bus_mhz=%d gpu_mhz=%d xbar_mhz=%d\n",
                    mapProbe.Frames, mapProbe.Moves, mapProbe.Early, mapProbe.Hovers, mapProbe.Selections,
                    mapProbe.Pick / mapProbe.Frames, mapProbe.Draw / mapProbe.Frames, mapProbe.Copy / mapProbe.Frames,
                    mapProbe.Cursor / std::max(1u, mapProbe.Moves), mapProbe.Hover / std::max(1u, mapProbe.Hovers),
                    scePowerGetArmClockFrequency(), scePowerGetBusClockFrequency(),
                    scePowerGetGpuClockFrequency(), scePowerGetGpuXbarClockFrequency());
                mapProbe = {};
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
#endif
        std::fflush(stdout); // preserve the latest sample if the next step fails
        performance.Reset(now); performanceIo = io;
    };
    SDL_RendererInfo rendererInfo{};
    if (SDL_GetRendererInfo(renderer.get(), &rendererInfo) == 0)
        std::printf("[%s] canvas=%dx%d renderer=%s flags=%u interval_ms=5000 p95=bucket-upper-bound osd=off\n",
            ConsolePerfTag, options.width, options.height, rendererInfo.name ? rendererInfo.name : "unknown", unsigned(rendererInfo.flags));
    ConsoleStage("app-init-pending");
#endif
    bool renderFailed = false;
#if defined(__ANDROID__)
    bool androidSubmitted = false;
#endif
    auto present = [&]() {
#if defined(__ANDROID__)
        androidSubmitted = false;
        if (androidInBackground) return;
#endif
        const auto& canvas = app.DesktopCanvas();
        if (canvas.Width != options.width || canvas.Height != options.height) {
            renderFailed = true;
            std::fprintf(stderr, "desktop: engine returned unexpected canvas size %dx%d\n", canvas.Width, canvas.Height);
            return;
        }
#if defined(ODH_PORTABLE_DIAGNOSTICS)
        const double uploadStarted = NowMs();
#endif
        auto draw = [&](const odh::desktop::PortableCanvas& portableCanvas) {
            bool uploaded;
            SDL_Rect* paintedCursor = nullptr;
            bool drawCursor = portable.Enabled() && portable.Focused();
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH) || defined(__ANDROID__)
#if defined(__ANDROID__)
            if (useCanvasBands)
#endif
            {
                const bool keepCursor = drawCursor && !cursorInput.PointerCancelled && softwareCursor &&
                    softwareCursor == paintedImage && paintedPoint.x == cursorInput.TouchX &&
                    paintedPoint.y == cursorInput.TouchY;
#if defined(ODH_PLATFORM_VITA) && defined(ODH_PORTABLE_DIAGNOSTICS)
                const double canvasStarted = NowMs();
                const auto bytesBefore = canvasUpload.bytes;
#endif
                uploaded = canvasUpload.Upload(texture.get(), canvas.Px, canvas.Width, canvas.Height, keepCursor);
#if defined(ODH_PLATFORM_VITA) && defined(ODH_PORTABLE_DIAGNOSTICS)
                const double canvasElapsed = NowMs() - canvasStarted;
                vitaCanvasUploadMs += canvasElapsed;
                if (lotTrace::Enabled) {
                    lotTrace::Canvas.Total += static_cast<std::uint64_t>(canvasElapsed * 1000 + 0.5);
                    ++lotTrace::Canvas.Calls;
                    if (uploaded && canvasUpload.bytes == bytesBefore) ++lotTrace::Canvas.NoOps;
                }
#endif
                paintedCursor = &canvasUpload.paintedCursor;
                drawCursor = drawCursor && paintedCursor->w == 0;
                paintedImage = softwareCursor;
                paintedPoint = {cursorInput.TouchX, cursorInput.TouchY};
            }
#if defined(__ANDROID__)
            else
#endif
#endif
#if !defined(ODH_PLATFORM_VITA) && !defined(ODH_PLATFORM_SWITCH)
            {
                uploaded = SDL_UpdateTexture(texture.get(), nullptr, canvas.Px.data(), canvas.Width * sizeof(Uint32)) == 0;
#if defined(__ANDROID__)
                if (uploaded) fullCanvasBytes += canvas.Px.size() * sizeof(Uint32);
#endif
            }
#endif
            const bool queued = uploaded && (!drawCursor || odh::desktop::SdlPortableInput::UploadCursor(
                       texture.get(), canvas.Px, canvas.Width, canvas.Height, cursorInput, softwareCursor, false, paintedCursor)) &&
                SDL_RenderClear(renderer.get()) == 0 &&
                SDL_RenderCopy(renderer.get(), texture.get(), nullptr, portable.Enabled() ? &portableCanvas.Box : nullptr) == 0;
#if defined(__ANDROID__)
            // RenderCopy queues work. Check submission explicitly during recovery.
            return queued && (!androidNeedsFrame || SDL_RenderFlush(renderer.get()) == 0);
#else
            return queued;
#endif
        };
#if defined(__ANDROID__)
        auto viewport = portable.Canvas();
        if (androidNeedsFrame && (viewport.Box.w <= 0 || viewport.Box.h <= 0)) return;
        if (rebuildAndroidTexture) {
            texture.reset();
            texture.reset(createTexture());
        }
        bool drawn = texture && viewport.Box.w > 0 && viewport.Box.h > 0 && draw(viewport);
        if (!drawn && androidNeedsFrame) {
            texture.reset();
            renderer.reset();
            renderer.reset(createRenderer());
            if (renderer) {
                portable.SetRenderer(renderer.get());
                texture.reset(createTexture());
                canvasUpload.Invalidate();
                viewport = portable.Canvas();
                if (viewport.Box.w <= 0 || viewport.Box.h <= 0) return;
                drawn = texture && viewport.Box.w > 0 && viewport.Box.h > 0 && draw(viewport);
            }
        } else if (!drawn && useCanvasBands && texture && viewport.Box.w > 0 && viewport.Box.h > 0) {
            // A failed partial update must never present a mixture of two frames.
            canvasUpload.Invalidate();
            drawn = draw(viewport);
        }
        if (!drawn) {
#else
        if (!draw(portable.Enabled() ? portable.Canvas() : odh::desktop::PortableCanvas{})) {
#endif
            renderFailed = true;
            std::fprintf(stderr, "desktop: presentation failed: %s\n", SDL_GetError());
            return;
        }
#if defined(ODH_PORTABLE_DIAGNOSTICS)
        const double uploadDone = NowMs();
#endif
        SDL_RenderPresent(renderer.get());
#if defined(__ANDROID__)
        androidSubmitted = true;
        if (!androidNeedsFrame && portable.Focused() && !cursorInput.PointerCancelled)
            lastAndroidCursor = {cursorInput.TouchX, cursorInput.TouchY};
        if (androidNeedsFrame) {
            std::printf("[portable-display] android_resume_submit texture_reset=%d\n", int(rebuildAndroidTexture));
            androidNeedsFrame = rebuildAndroidTexture = false;
        }
#endif
#if defined(ODH_PORTABLE_DIAGNOSTICS)
        performance.Presentation(uploadDone - uploadStarted, NowMs() - uploadDone);
#endif
        if (auto backend = simaudio::GameAudio::Get().Backend()) backend->Pump(0);
#if defined(ODH_PORTABLE_DIAGNOSTICS)
        // App::Present is also called by blocking loading progress callbacks.
        // Report presentations separately rather than inventing completed FPS.
        performanceReport("periodic");
#endif
    };
    app.Present = present;
    simapp::App::Config config;
    config.DataRoot = options.data.generic_string();
    config.ResourcePatchRoot = options.patches.generic_string();
    config.SaveRoot = options.saves.generic_string();
    config.CacheDir = options.cache.generic_string();
    config.LanguageCode = options.language;
    config.Desktop = true;
    config.PortableControls = portable.Enabled();
#if defined(ODH_PORTABLE_DIAGNOSTICS)
    config.LotOpenProbe = [](FSO::SimAntics::LotOpenPhase phase, int house, uint32_t detail) noexcept {
        if (auto* log = ActiveSessionLog()) odh::console::NoteLot(*log, phase, house, detail);
    };
    config.SaveProbe = [](int house, bool saved, std::string_view error) noexcept {
        if (auto* log = ActiveSessionLog()) odh::console::NotePlayerSave(*log, house, saved, error);
    };
#endif
#if defined(ODH_PLATFORM_VITA)
    // AppMgr's firmware 3.60 ABI exposes a system UI overlay while the
    // application is still running. Poll at most ten times per second.
    constexpr uint32_t vitaAppStateVersion = 0x03600011;
    SceAppMgrAppState vitaAppState{};
    config.HostFocusEvents = _sceAppMgrGetAppState(&vitaAppState, sizeof(vitaAppState), vitaAppStateVersion) == 0;
    bool vitaHaveFocusState = config.HostFocusEvents;
    bool vitaOverlay = vitaHaveFocusState && vitaAppState.isSystemUiOverlaid;
    double nextVitaAppState = 0;
#else
    config.HostFocusEvents = true;
#endif
    config.DesktopWidth = options.width;
    config.DesktopHeight = options.height;
    config.InitAudio = [&](bool loading, int musicVolume) {
#if defined(ODH_PORTABLE_DIAGNOSTICS)
        ConsoleStage("audio-init-begin");
#endif
        if (!options.silent) {
            simaudio::GameAudio::Config audioConfig;
            audioConfig.DataRoot = options.data.generic_string();
            audioConfig.OutputRate = 48000;
            audioConfig.MusicVolume = simapp::front::OriginalVolumeGain(musicVolume);
            simaudio::GameAudio::Get().Init(audioConfig, std::make_unique<odh::desktop::SdlAudio>(), loading);
        }
#if defined(ODH_PORTABLE_DIAGNOSTICS)
        ConsoleStage("audio-init-end");
#endif
    };
    config.SkipIntro = options.skipIntro;
    config.NowMs = NowMs;
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
    // Like the 3DS host, yield between complete VM updates. An overloaded
    // lot must service input and audio before trying to catch up again.
    config.VMBudgetMs = 14.0;
    std::printf("[portable-perf] VM budget %.0f ms per frame\n", config.VMBudgetMs);
#endif
#if defined(ODH_PLATFORM_VITA)
    std::error_code lotResolutionError;
    config.HalfResolutionLot = fs::is_regular_file(options.saves / "reduced-lot-resolution", lotResolutionError);
    std::printf("[portable-perf] Vita lot resolution preset: %s\n",
                config.HalfResolutionLot ? "reduced" : "native");
#endif
    config.LogSteps = true;
#if defined(ODH_PORTABLE_DIAGNOSTICS)
    config.MemInfo = ConsoleMemoryInfo; // existing flushed load-step/progress/heartbeat lines
    ConsoleStage("app-init-begin");
#endif
    if (!app.Init(config)) throw std::runtime_error("Game initialization failed; inspect preceding log entries.");
#if defined(ODH_PORTABLE_DIAGNOSTICS)
    ConsoleStage("app-init-end");
#endif
    // Mobile and console SDL backends open a software keyboard on StartTextInput.
    // Request it only while the engine has a focused text field.
    const bool softwareKeyboard = SDL_HasScreenKeyboardSupport() == SDL_TRUE;
    // Desktop text events stay enabled so typing queued just after a click is retained.
    if (softwareKeyboard) SDL_StopTextInput();
    else SDL_StartTextInput();
    bool textInputActive = !softwareKeyboard;
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
    odh::desktop::SdlConsoleKeyboard consoleKeyboard;
#endif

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
#if defined(ODH_PLATFORM_SWITCH) || defined(ODH_PLATFORM_VITA)
    const auto nativeFocused = [&] {
#if defined(ODH_PLATFORM_SWITCH)
        const auto focus = appletGetFocusState();
        return focus != AppletFocusState_OutOfFocus && focus != AppletFocusState_Background;
#else
        return !vitaOverlay;
#endif
    };
    bool wasNativeFocused = true;
    const auto syncNativeFocus = [&] {
        const bool focused = nativeFocused();
        if (wasNativeFocused && !focused) resetCapture("console system focus lost", true);
        wasNativeFocused = focused;
        app.SetHostFocused(focused);
    };
#endif
#if defined(ODH_PLATFORM_SWITCH)
    PadState nativePad{};
    int nativePadDevice = -1;
    std::uint64_t nativePadSources = 0;
    const auto syncSwitchController = [&] {
        // Match SDL 2.28.5: the first slot merges player one and handheld,
        // while each remaining slot reads only its numbered Npad.
        const int device = portable.SwitchControllerDevice();
        const auto player = static_cast<HidNpadIdType>(HidNpadIdType_No1 + device);
        if (nativePadDevice != device) {
            if (device == 0) padInitializeDefault(&nativePad);
            else padInitialize(&nativePad, player);
            nativePadDevice = device;
            nativePadSources = 0;
        }
        padUpdate(&nativePad);
        const bool connected = padIsConnected(&nativePad);
        const auto sources = connected ?
            (std::uint64_t(padGetStyleSet(&nativePad)) << 2) |
            (padIsNpadActive(&nativePad, player) ? 1u : 0u) |
            (device == 0 && padIsHandheld(&nativePad) ? 2u : 0u) : 0;
        const bool sourceChanged = nativePadSources && nativePadSources != sources;
        nativePadSources = sources;
        const auto left = padGetStickPos(&nativePad, 0);
        const auto right = padGetStickPos(&nativePad, 1);
        constexpr int stickDeadzone = 5898; // same 18% deadzone as the portable cursor
        const bool neutral = !padGetButtons(&nativePad) &&
            std::abs(left.x) <= stickDeadzone && std::abs(left.y) <= stickDeadzone &&
            std::abs(right.x) <= stickDeadzone && std::abs(right.y) <= stickDeadzone;
        portable.ObserveSwitchController(connected, neutral, sourceChanged, state, inputs);
    };
#endif
    const auto inputFocused = [&] {
#if defined(__ANDROID__)
        if (androidInBackground || androidNeedsFrame) return false;
#elif defined(ODH_PLATFORM_SWITCH) || defined(ODH_PLATFORM_VITA)
        if (!nativeFocused()) return false;
#endif
        return portable.Enabled() ? portable.Focused() : SDL_GetKeyboardFocus() == window.get();
    };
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
        const double begin = NowMs();
#if defined(ODH_PLATFORM_VITA)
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
#endif
#if defined(ODH_PLATFORM_VITA) || defined(__ANDROID__)
        if(inputDiagnostics.LastPoll>0)
            inputDiagnostics.MaxPollGap=std::max(inputDiagnostics.MaxPollGap,begin-inputDiagnostics.LastPoll);
        inputDiagnostics.LastPoll=begin;++inputDiagnostics.Polls;
#endif
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
        inputs.BeginPoll();
        syncNativeFocus();
        inputs.SetFocused(inputFocused());
#else
        inputs.SetFocused(inputFocused());
        inputs.BeginPoll();
#endif
#if defined(ODH_PLATFORM_SWITCH)
        syncSwitchController();
#endif
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
#if defined(ODH_PLATFORM_SWITCH)
            // PollEvent can refresh SDL's pad state. Check the real connection
            // before an old slot's queued press or release reaches gameplay.
            if (event.type >= SDL_CONTROLLERAXISMOTION && event.type <= SDL_CONTROLLERDEVICEREMAPPED)
                syncSwitchController();
#endif
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
            if (event.type == SDL_RENDER_DEVICE_RESET) recreateScreenTexture();
            if(event.type==SDL_RENDER_DEVICE_RESET || event.type==SDL_RENDER_TARGETS_RESET)
                canvasUpload.Invalidate();
#elif defined(__ANDROID__)
            if (event.type == SDL_APP_WILLENTERBACKGROUND) {
                androidInBackground = true;
                app.SetHostSurfaceAvailable(false);
            }
            if (event.type == SDL_APP_DIDENTERFOREGROUND) {
                androidInBackground = false;
                app.SetHostSurfaceAvailable(true);
            }
            if (event.type == SDL_RENDER_DEVICE_RESET) rebuildAndroidTexture = true;
            if (event.type == SDL_APP_DIDENTERFOREGROUND || event.type == SDL_RENDER_DEVICE_RESET ||
                event.type == SDL_RENDER_TARGETS_RESET) {
                canvasUpload.Invalidate();
                androidNeedsFrame = true;
                resetCapture("Android presentation changed");
            }
#endif
#if defined(ODH_PLATFORM_VITA) || defined(__ANDROID__)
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
                if(event.tfinger.touchId==0)++inputDiagnostics.Front;
                else if(event.tfinger.touchId==1)++inputDiagnostics.Rear;
            }
#endif
            if(traceInput && traceLines<256 && (event.type==SDL_MOUSEBUTTONDOWN || event.type==SDL_MOUSEBUTTONUP)) {
                ++traceLines;
                std::printf("[desktop-input] SDL %s button=%u window=%u expected=%u xy=%d,%d discard=%d suppress=%d queued=%zu\n",
                    event.type==SDL_MOUSEBUTTONDOWN?"down":"up",unsigned(event.button.button),event.button.windowID,windowId,
                    event.button.x,event.button.y,int(inputs.Discarding()),int(suppressPrimary),inputs.Pending());
            }
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
            // The system applet owns input until the restored field receives
            // its result. Queued buttons must not become lot or CAS commands.
            if (consoleKeyboard.Field() && event.type != SDL_QUIT && event.type != SDL_WINDOWEVENT) continue;
#endif
            // Device removal/background cancellation must be observed even if
            // the ordered input queue is discarding the rest of this poll.
#if defined(ODH_PORTABLE_DIAGNOSTICS)
            if(event.type==SDL_WINDOWEVENT&&(event.window.event==SDL_WINDOWEVENT_SIZE_CHANGED||event.window.event==SDL_WINDOWEVENT_RESIZED))
                portable.LogGeometry("window-size");
#endif
#if defined(__ANDROID__)
            const bool continuousTerrain = event.type == SDL_FINGERDOWN && app.Lot() && app.Lot()->HasContinuousTerrainTool();
#else
            constexpr bool continuousTerrain = false;
#endif
            if(portable.Handle(event,state,inputs,inputFocused(),app.WantsTextInput(),
                app.Lot()&&app.Lot()->Holder&&app.Lot()->Holder->Holding,app.PortableReadingArea(),
                [&](int x,int y){return app.AllowsPortableWorldTouch(x,y);},continuousTerrain,
                [&](int x,int y){return app.PortableQueueTouchTarget(x,y);},
                [&](int x,int y){return app.CapturePortableLiveTouch(x,y);}))continue;
#if defined(__ANDROID__)
            if ((androidInBackground || androidNeedsFrame) && event.type != SDL_QUIT) continue;
#endif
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
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
        // SDL's Switch event pump refreshes the libnx state.
        syncNativeFocus();
#endif
#if defined(ODH_PLATFORM_SWITCH)
        syncSwitchController();
#endif
        inputs.SetFocused(inputFocused());
        if(inputs.TakeOverflow()) {
            std::fprintf(stderr,"desktop: input queue limit reached; stale input discarded and pointer capture cancelled\n");
            resetCapture("queue overflow");
        }
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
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
#endif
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
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
            acceptsPortableInput = acceptsPortableInput && !consoleKeyboard.Field();
#endif
#if defined(__ANDROID__)
            if (acceptsPortableInput && !inputs.Pending()) {
                portable.CommitTerrainHold(SDL_GetTicks(),state,inputs,[&](int x,int y) {
                    return app.Lot() && app.Lot()->HasContinuousTerrainTool() &&
                           !app.WantsTextInput() && !app.PortableReadingArea().Contains(x,y) &&
                           app.AllowsPortableWorldTouch(x,y);
                });
            }
#endif
            if(portable.Enabled())portable.Frame(begin-last,state,inputs,acceptsPortableInput,app.WantsTextInput());
            else inputs.Push(state,InputKind::State);
        }
#if defined(ODH_PLATFORM_VITA) || defined(__ANDROID__)
        inputDiagnostics.QueuePeak=std::max(inputDiagnostics.QueuePeak,inputs.Pending());
#endif
        auto packet=inputs.Next();
#if defined(ODH_PLATFORM_VITA)
        const bool mapPointerMoved = lotTrace::Enabled &&
            (cursorInput.TouchX != packet.Input.TouchX || cursorInput.TouchY != packet.Input.TouchY);
        const double mapInputDelivered = lotTrace::Enabled ? NowMs() : 0;
        double mapEarlyCursor = 0;
#endif
#if defined(ODH_PLATFORM_VITA) || defined(__ANDROID__)
        ++inputDiagnostics.Delivered;
        inputDiagnostics.TouchX=packet.Input.TouchX;inputDiagnostics.TouchY=packet.Input.TouchY;
        inputDiagnostics.Queued=inputs.Pending();
#endif
        if(traceInput && traceLines<256 && (packet.Input.TouchDown || packet.Input.TouchUp || !packet.Input.TextEvents.empty())) {
            ++traceLines;
            std::printf("[desktop-input] deliver frame=%d down=%d up=%d held=%d xy=%d,%d text=%zu pending=%zu\n",
                frame,int(packet.Input.TouchDown),int(packet.Input.TouchUp),int(packet.Input.Touching),packet.Input.TouchX,packet.Input.TouchY,
                packet.Input.TextEvents.size(),inputs.Pending());
        }
        if(packet.Quit)app.RequestDesktopQuit();
        const double elapsed = std::clamp(begin - last, 0.0, 250.0);
        last = begin;
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
        // On a slow frame, show stick motion on the last completed scene before
        // simulation or drawing can block again. Clicks keep their ordered position.
        if(havePresented && canvasUpload.HasUploadedBase() && elapsed>=32 && app.Stats.Total>=32 &&
           inputFocused() && softwareCursor &&
           packet.Type==InputKind::State && !packet.Input.Touching && !packet.Input.MouseRightHeld &&
           (cursorInput.TouchX!=packet.Input.TouchX || cursorInput.TouchY!=packet.Input.TouchY)){
            const auto& previous=app.DesktopCanvas();
            const auto viewport=portable.Canvas();
            using Cursor=odh::desktop::SdlPortableInput;
#if defined(ODH_PORTABLE_DIAGNOSTICS)
            const double uploadStarted=NowMs();
#endif
            if(!Cursor::UploadCursor(texture.get(),previous.Px,previous.Width,previous.Height,cursorInput,softwareCursor,true) ||
               !Cursor::UploadCursor(texture.get(),previous.Px,previous.Width,previous.Height,packet.Input,softwareCursor,false,&canvasUpload.paintedCursor) ||
               SDL_RenderClear(renderer.get())!=0 || SDL_RenderCopy(renderer.get(),texture.get(),nullptr,&viewport.Box)!=0){
                std::fprintf(stderr,"portable pointer presentation failed: %s\n",SDL_GetError());
                renderFailed=true;
                break;
            }
#if defined(ODH_PORTABLE_DIAGNOSTICS)
            const double uploadDone=NowMs();
#endif
            paintedImage = softwareCursor;
            paintedPoint = {packet.Input.TouchX, packet.Input.TouchY};
            SDL_RenderPresent(renderer.get());
#if defined(ODH_PLATFORM_VITA)
            if (mapPointerMoved) mapEarlyCursor = NowMs() - mapInputDelivered;
#endif
#if defined(ODH_PORTABLE_DIAGNOSTICS)
            performance.Presentation(uploadDone-uploadStarted,NowMs()-uploadDone);
#endif
        }
#endif
        cursorInput=packet.Input; // Cursor and engine consume the same ordered point.
#if defined(__ANDROID__)
        // The engine still receives the cancellation packet. Redraw the last
        // presented pointer separately, before accepting another gesture.
        if (androidNeedsFrame && !androidInBackground) portable.RestoreSurfacePointer(lastAndroidCursor, cursorInput);
        // A running but unfocused Activity can stop simulation like PC.
        // SDL/Android still controls whether the process is suspended at all.
        app.SetHostFocused(!androidInBackground && SDL_GetKeyboardFocus()==window.get());
#elif !defined(ODH_PLATFORM_VITA) && !defined(ODH_PLATFORM_SWITCH)
        app.SetHostFocused(SDL_GetKeyboardFocus()==window.get());
#endif
#if defined(ODH_PLATFORM_VITA) && defined(ODH_PORTABLE_DIAGNOSTICS)
        if (lotTrace::Enabled) { lotTrace::Current = {}; lotTrace::Map = {}; }
        const auto spritePayloadsBeforeFrame = lotTrace::Enabled ? FSO::Files::VitaSpritePayloadCount() : 0;
#endif
        app.Frame(packet.Input, elapsed);
#if defined(ODH_PORTABLE_DIAGNOSTICS)
        if (!app.Log.empty()) {
            if (auto* log = ActiveSessionLog()) log->Append(app.Log.data(), app.Log.size());
            app.Log.clear();
        }
#else
        // Frame has rendered the canvas. Export before presentation so an SDL
        // failure still leaves the last player command in the existing log.
        if (!app.Log.empty() && !std::ferror(stdout)) {
            const auto written = std::fwrite(app.Log.data(), 1, app.Log.size(), stdout);
            if (std::fflush(stdout) == 0) app.Log.erase(0, written);
            if (std::ferror(stdout)) std::fputs("Application log write failed; unexported messages retained.\n", stderr);
        }
#endif
#if defined(__ANDROID__)
        const bool cursorActive = portable.Focused();
#else
        const bool cursorActive=portable.Enabled()?inputFocused():SDL_GetMouseFocus()==window.get() && SDL_GetKeyboardFocus()==window.get();
#endif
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
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
        const auto consoleField = app.ActiveConsoleTextField();
        const bool wantsTextInput = !consoleField && !consoleKeyboard.Field() &&
            (!softwareKeyboard || app.WantsTextInput());
#else
        const bool wantsTextInput = !softwareKeyboard || app.WantsTextInput();
#endif
        if (wantsTextInput != textInputActive) {
            if (wantsTextInput) SDL_StartTextInput();
            else SDL_StopTextInput();
            textInputActive = wantsTextInput;
        }
        present();
#if defined(ODH_PORTABLE_DIAGNOSTICS)
        const double completedWork = NowMs() - begin;
#if defined(ODH_PLATFORM_VITA)
        const auto& traceFrame = app.DrawnFrame();
        if (lotTrace::Enabled && lotTrace::Map.Measured && !renderFailed &&
            traceFrame.scene == simapp::FramePresentation::Scene::Map) {
            const auto& timings = lotTrace::Map;
            const double submit = NowMs() - mapInputDelivered;
            ++mapProbe.Frames;
            mapProbe.Pick += timings.Pick / 1000.0;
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
            const LotTracePeak peak{lotTrace::Current, completedWork, stats.Vm, stats.World, frame, traceFrame.house};
            if (stats.Vm > vitaVmPeak.Vm) vitaVmPeak = peak;
            if (stats.World > vitaWorldPeak.World) vitaWorldPeak = peak;
            if (lotTrace::Current.PreDraw.Zoom == 1 && lotTrace::Current.PreDraw.ZoomChanges == 1)
                FSO::Files::RecordVitaSpritePayloads(spritePayloadsBeforeFrame, traceFrame.house);
        }
#endif
        performance.Frame(completedWork, app.Stats.Total, app.Stats.Vm, app.Stats.World, app.Stats.Ui,
            static_cast<uint64_t>(std::max(0, app.Stats.Updates)));
#if !defined(__ANDROID__)
        if (completedWork >= 1000) {
            char memory[256]; ConsoleMemoryText(memory, sizeof(memory));
            std::printf("[%s] slow_completed_work_ms=%.2f app_ms=%.2f vm_ms=%.2f world_ms=%.2f ui_ms=%.2f %s\n",
                ConsolePerfTag, completedWork, app.Stats.Total, app.Stats.Vm, app.Stats.World, app.Stats.Ui, memory);
            std::fflush(stdout);
        }
#endif
        performanceReport("periodic");
#endif
        // Do not report from app.Present: blocking load/save callbacks also use
        // it, before the ordinary frame and its input layer have completed.
        const auto& drawn = app.DrawnFrame();
        if (!renderFailed && (!havePresented || !(drawn == lastPresented))
#if defined(__ANDROID__)
            && androidSubmitted
#endif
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
#if defined(ODH_PORTABLE_DIAGNOSTICS)
        if (!renderFailed && havePresented && !app.QuitRequested && inputFocused())
            if (auto* log = ActiveSessionLog()) odh::console::RecoverAfterFrame(*log, static_cast<uint64_t>(NowMs()));
#endif
        ++frame;
        if (options.frames && frame >= options.frames) {
            std::printf("diagnostic: frame limit %d reached; exiting without an automatic save\n", frame);
            break;
        }
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
        if (consoleField && consoleField->OpenKeyboard && !consoleKeyboard.Field() && inputFocused() && !app.QuitRequested) {
            resetCapture("console keyboard opened", true);
            consoleKeyboard.Open(*consoleField);
#if defined(ODH_PLATFORM_SWITCH)
            // swkbdShow runs a modal applet. Do not spend that interval
            // advancing the simulation after it gives back control.
            last = NowMs();
#endif
        }
#endif
        double frameInterval = 1000.0 / 60.0;
#if defined(__ANDROID__)
        if (androidInBackground) frameInterval = app.HostPausesSimulation() ? 100.0 : 1000.0 / 30.0;
#endif
        const double remaining = frameInterval - (NowMs() - begin);
        if (remaining >= 1.0) SDL_Delay(static_cast<Uint32>(remaining));
    }
#if defined(ODH_PORTABLE_DIAGNOSTICS)
    performanceReport("exit", true);
#if defined(ODH_PLATFORM_VITA)
    FSO::Files::PublishVitaSpritePayloads();
#endif
#endif
#if defined(ODH_PLATFORM_VITA) || defined(ODH_PLATFORM_SWITCH)
    consoleKeyboard.Close();
#endif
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

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--help" || std::string(argv[i]) == "-h") { Usage(); return 0; }
    int status = 1;
    try { status = Run(Parse(argc, argv)); }
    catch (const std::exception& error) {
        std::fprintf(stderr, "OpenDollhouse: %s\n", error.what());
#if defined(ODH_PORTABLE_DIAGNOSTICS)
        if (auto* log = ActiveSessionLog()) log->Note(odh::console::SessionLog::Event::RuntimeError, -1, 0, error.what());
        ConsoleStage("exception");
#endif
#if !defined(ODH_PLATFORM_VITA) && !defined(ODH_PLATFORM_SWITCH)
        // A GUI launch has no terminal on Windows. SDL supports this before Init.
        if (argc == 1) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "OpenDollhouse", error.what(), nullptr);
#endif
    }
#if defined(ODH_PORTABLE_DIAGNOSTICS)
    ExportSessionLog();
#endif
    return status;
}
