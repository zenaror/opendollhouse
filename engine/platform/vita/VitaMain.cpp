/* SPDX-License-Identifier: MPL-2.0 */
#include <psp2/kernel/processmgr.h>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <vector>
#include "VitaHost.h"

// Use VitaSDK's default 128 MiB newlib heap. Reserving 256 MiB up front
// can fail before main, when C++ global constructors first allocate memory.
int main(int argc, char** argv) {
#if defined(ODH_VITA_PSP2_TOOLING)
    std::setvbuf(stdout, nullptr, _IOLBF, BUFSIZ);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    // LOADP may launch a title without forwarding arguments. Keep USB profiling
    // runs from touching the regular profile if that happens.
    const char* saves = nullptr;
    const char* cache = nullptr;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--save-root") == 0) saves = argv[++i];
        else if (std::strcmp(argv[i], "--cache-dir") == 0) cache = argv[++i];
    }
    if (!saves || !cache || !*saves || !*cache) {
        std::fputs("[vita-stdio] USB profiling requires explicit save and cache roots\n", stderr);
        sceKernelExitProcess(2);
        return 2;
    }
    std::printf("[vita-stdio] saves=%s cache=%s\n", saves, cache);
#endif
    const char* args[] = {"OpenDollhouse", "--data-root", "ux0:/data/OpenDollhouse/game",
#ifdef ODH_VITA_BRIDGE_DIAGNOSTICS
        "--save-root", "ux0:/data/OpenDollhouse/bridge-saves",
        "--cache-dir", "ux0:/data/OpenDollhouse/bridge-cache"};
#else
        "--save-root", "ux0:/data/OpenDollhouse/saves",
        "--cache-dir", "ux0:/data/OpenDollhouse/cache"};
#endif
    std::vector<const char*> launchArgs(std::begin(args), std::end(args));
    int firstOption = 1;
#if defined(ODH_VITA_PSP2_TOOLING) || defined(ODH_VITA_PACKAGED_FEATURE_PROFILE)
    // LOADP supplies the loaded SELF path as an extra first argument on retail.
    if (argc > 1) {
        const char* leaf = std::strrchr(argv[1], '/');
        if (leaf && std::strstr(argv[1], ":/") && std::strcmp(leaf, "/eboot.bin") == 0)
            firstOption = 2;
    }
#endif
    for (int i = firstOption; i < argc; ++i) launchArgs.push_back(argv[i]);
    launchArgs.push_back(nullptr);
    const int status = odh::vita::RunHost(int(launchArgs.size()) - 1, const_cast<char**>(launchArgs.data()));
    sceKernelExitProcess(status);
    return status;
}
