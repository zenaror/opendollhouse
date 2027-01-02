// SPDX-License-Identifier: MPL-2.0
#include "VitaImageLifetime.h"
#include <stdexcept>

using namespace FSO::LotView;
using Image = PortableSceneImage;
using Cache = PortableZoomImages<Image>;
static void Check(bool ok) {
    if (!ok) throw std::runtime_error("zoom image lifetime contract");
}
static auto Make() {
    auto p = std::make_shared<Image>();
    p->width = 2;
    p->height = 1;
    p->rgba = {0x00123456, 0xff123456};
    p->depth = {0, 127};
    return p;
}
int main() {
    Cache cache;
    odh::vita::ImageLifetime atlas;
    PortableSceneFrame view;
    view.Images.push_back(cache.Match(0, Make()));
    std::weak_ptr<const Image> first = view.Images[0];
    Check(atlas.Observe(view).Added == 1);
    view.Images.clear();
    Check(atlas.Observe(view).Retired.empty());
    view.Images.push_back(cache.Match(0, Make()));
    Check(first.lock() == view.Images[0]);
    Check(atlas.Observe(view).Added == 0);
    auto change = [&](auto edit) {
        auto p = Make();
        edit(*p);
        auto original = cache.Match(0, Make());
        Check(cache.Match(0, p) == p && original != p);
    };
    change([](Image& i) { i.rgba[0] ^= 1; });
    change([](Image& i) { i.rgba[1] ^= 0xff000000; });
    change([](Image& i) { i.depth[1]++; });
    change([](Image& i) { i.rgba.pop_back(); });
    change([](Image& i) { i.depth.clear(); });
    change([](Image& i) { i.from_palette = true; });
    change([](Image& i) { std::swap(i.width, i.height); });
    view.Images.clear();
    Check(first.expired() && atlas.Observe(view).Retired.size() == 1);
    auto large = Make();
    large->rgba.resize(Cache::Budget / 4 + 1);
    Check(cache.Match(0, large) == large && !cache.RetainedBytes());
    for (size_t i = 0; i < 256; ++i) {
        auto p = Make();
        p->rgba.resize(8192);
        cache.Match(i, p);
        Check(cache.RetainedBytes() <= Cache::Budget);
    }
    cache = {};
    Check(!cache.RetainedBytes());
}
