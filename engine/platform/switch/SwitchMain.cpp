/* SPDX-License-Identifier: MPL-2.0 */
#define main OdhDesktopMain
#include "../desktop/main.cpp"
#undef main
int main(int argc, char** argv) {
    const char* args[] = {"OpenDollhouse", "--data-root", "sdmc:/switch/OpenDollhouse/game",
        "--save-root", "sdmc:/switch/OpenDollhouse/saves", "--cache-dir", "sdmc:/switch/OpenDollhouse/cache"};
    std::vector<const char*> launchArgs(std::begin(args), std::end(args));
    for (int i = 1; i < argc; ++i) launchArgs.push_back(argv[i]);
    launchArgs.push_back(nullptr);
    return OdhDesktopMain(int(launchArgs.size()) - 1, const_cast<char**>(launchArgs.data()));
}
