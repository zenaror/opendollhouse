/* SPDX-License-Identifier: MPL-2.0 */
#include "DevBridge.h"

#include <array>
#include <cstdlib>
#include <memory>
#include <string_view>
#include <psp2/io/fcntl.h>
#include <psp2/net/net.h>
#include <psp2/sysmodule.h>

namespace odh::vita {
namespace {
struct ProbeNetwork {
    bool loadedModule = false;
    bool initialized = false;
    int socket = -1;
    std::unique_ptr<void, decltype(&std::free)> memory{nullptr, std::free};

    ~ProbeNetwork() {
        if (socket >= 0) sceNetSocketClose(socket);
        if (initialized) sceNetTerm();
        if (loadedModule) sceSysmoduleUnloadModule(SCE_SYSMODULE_NET);
    }

    bool Open() {
        if (sceSysmoduleIsLoaded(SCE_SYSMODULE_NET) != SCE_SYSMODULE_LOADED) {
            if (sceSysmoduleLoadModule(SCE_SYSMODULE_NET) < 0) return false;
            loadedModule = true;
        }
        socket = sceNetSocket("odh_bridge_probe", SCE_NET_AF_INET, SCE_NET_SOCK_STREAM, 0);
        if (socket == static_cast<int>(SCE_NET_ERROR_ENOTINIT)) {
            constexpr int bufferSize = 128 * 1024;
            memory.reset(std::malloc(bufferSize));
            if (!memory) return false;
            SceNetInitParam parameters{memory.get(), bufferSize, 0};
            if (sceNetInit(&parameters) < 0) return false;
            initialized = true;
            socket = sceNetSocket("odh_bridge_probe", SCE_NET_AF_INET, SCE_NET_SOCK_STREAM, 0);
        }
        if (socket < 0) return false;
        constexpr int timeoutUs = 250000;
        return sceNetSetsockopt(socket, SCE_NET_SOL_SOCKET, SCE_NET_SO_SNDTIMEO,
                                &timeoutUs, sizeof(timeoutUs)) >= 0 &&
               sceNetSetsockopt(socket, SCE_NET_SOL_SOCKET, SCE_NET_SO_RCVTIMEO,
                                &timeoutUs, sizeof(timeoutUs)) >= 0;
    }
};
} // namespace

bool DevBridgeActive() {
    // Same authenticated, read-only loopback probe as the bridge launcher.
    // Never retain the token in game state or include it in a report.
    char request[] = "AUTH 0000000000000000000000000000000000000000000000000000000000000000 build\n";
    const auto token = sceIoOpen("ur0:data/vita-dev-bridge/token.txt", SCE_O_RDONLY, 0);
    if (token < 0) return false;
    const auto bytes = sceIoRead(token, request + 5, 64);
    sceIoClose(token);
    if (bytes != 64 ||
        std::string_view(request + 5, 64).find_first_not_of("0123456789abcdefABCDEF") !=
            std::string_view::npos) return false;

    ProbeNetwork net;
    if (!net.Open()) return false;
    SceNetSockaddrIn address{};
    address.sin_len = sizeof(address);
    address.sin_family = SCE_NET_AF_INET;
    address.sin_port = sceNetHtons(1348);
    address.sin_addr.s_addr = sceNetHtonl(0x7F000001u);
    if (sceNetConnect(net.socket, reinterpret_cast<SceNetSockaddr*>(&address), sizeof(address)) < 0 ||
        sceNetSend(net.socket, request, sizeof(request) - 1, 0) != sizeof(request) - 1) return false;

    std::array<char, 512> response;
    size_t used = 0;
    while (used < response.size()) {
        const int count = sceNetRecv(net.socket, response.data() + used, response.size() - used, 0);
        if (count <= 0) return false;
        used += count;
        const std::string_view line(response.data(), used);
        if (const auto newline = line.find('\n'); newline != std::string_view::npos) {
            const auto status = line.substr(0, newline);
            return status.substr(0, 16) == "OK build bridge=" &&
                   status.find(" enabled=1 ") != std::string_view::npos;
        }
    }
    return false;
}
}
