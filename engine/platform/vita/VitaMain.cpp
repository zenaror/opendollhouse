/* SPDX-License-Identifier: MPL-2.0 */
#include <psp2/kernel/processmgr.h>
// The same application and VM own the game on every SDL target.
#define main OdhDesktopMain
#include "../desktop/main.cpp"
#undef main

// Use VitaSDK's default 128 MiB newlib heap. Reserving 256 MiB up front
// can fail before main, when C++ global constructors first allocate memory.
int main(int argc, char** argv) {
    const char* args[] = {"OpenDollhouse", "--data-root", "ux0:/data/OpenDollhouse/game",
#ifdef ODH_VITA_BRIDGE_DIAGNOSTICS
        "--save-root", "ux0:/data/OpenDollhouse/bridge-saves",
        "--cache-dir", "ux0:/data/OpenDollhouse/bridge-cache"};
#else
        "--save-root", "ux0:/data/OpenDollhouse/saves",
        "--cache-dir", "ux0:/data/OpenDollhouse/cache"};
#endif
    std::vector<const char*> launchArgs(std::begin(args), std::end(args));
    for (int i = 1; i < argc; ++i) launchArgs.push_back(argv[i]);
    launchArgs.push_back(nullptr);
    const int status = OdhDesktopMain(int(launchArgs.size()) - 1, const_cast<char**>(launchArgs.data()));
    sceKernelExitProcess(status);
    return status;
}
