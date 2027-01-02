// SPDX-License-Identifier: MPL-2.0
#include "world/utils/TS1LightMap.h"
#include "files/FilePool.h"
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>

using FSO::Files::FilePool;
using namespace FSO::LotView::Utils;
namespace fs = std::filesystem;

static void Check(bool value) {
    if (!value) throw std::runtime_error("zoom light mask contract");
}
static void Compare(TS1LightMask a, TS1LightMask b) {
    Check(a.Width == b.Width && a.Height == b.Height && !!a.Data == !!b.Data);
    if (a.Data) Check(!std::memcmp(a.Data, b.Data, size_t(a.Width) * a.Height));
}
int main() {
    const auto root = fs::temp_directory_path() /
        ("odh-light-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Check(fs::create_directory(root));
    struct Cleanup {
        fs::path path;
        ~Cleanup() { std::error_code ec; fs::remove_all(path, ec); }
    } cleanup{root};
    const auto file = root / "GameData/lightMap.dat";
    fs::create_directory(file.parent_path());
    std::vector<char> bytes(TS1LightMap::FileBytes);
    for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = char((i * 13 + i / 251) % 239);
    std::ofstream(file, std::ios::binary).write(bytes.data(), bytes.size());
    const auto base = root.string();
    TS1LightMap lazy, warm;
    for (int initial : {0, 1, 2, 3}) {
        warm.Reset();
        Check(!warm.Ready() && !warm.WarmBytes());
        if (initial) Check(warm.Prepare(base, initial));
        const auto active = warm.FloorMask().Data;
        Check(warm.WarmZooms(base) && warm.WarmZooms(base));
        Check(warm.FloorMask().Data == active);
        for (int z : {2, 3, 2, 1, 2, 2}) {
            Check(lazy.Prepare(base, z));
            const auto reads = FilePool::Stats.Reads;
            const auto gen = warm.Generation();
            const bool changed = warm.SelectedZoom() != z;
            Check(warm.Prepare(base, z) && warm.SelectedZoom() == z);
            Check(FilePool::Stats.Reads == reads && warm.Generation() == gen + changed);
            Check(warm.WarmBytes() + warm.ResidentBytes() == 2018688);
            Compare(warm.FloorMask(), lazy.FloorMask());
            for (int family : {1, 2}) for (int x = -4; x <= 4; ++x) for (int y = -4; y <= 4; ++y)
                Compare(warm.WallMask(family, x, y), lazy.WallMask(family, x, y));
        }
    }
    Check(!warm.Prepare((root / "missing").string(), 2));
    Check(!warm.Ready() && !warm.WarmBytes());
    FilePool::Close(file.string());
    warm.Reset();
    std::ofstream(file, std::ios::binary).put('x');
    Check(!warm.WarmZooms(base) && !warm.Ready() && !warm.WarmBytes());
    FilePool::Close(file.string());
    std::ofstream(file, std::ios::binary).write(bytes.data(), bytes.size());
    Check(warm.Prepare(base, 2));
    Compare(warm.FloorMask(), lazy.FloorMask());
    FilePool::Close(file.string());
}
