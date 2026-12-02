// SPDX-License-Identifier: MPL-2.0
#include "simantics/VM.h"
#include "simantics/VMContext.h"
#include "simantics/engine/VMThread.h"
#include "simantics/entities/VMAvatar.h"
#include "files/HIT/Hot.h"
#include "hit/HITThread.h"
#include "world/World.h"
#include <cmath>
#include <cstdio>

namespace {
class SilentSound final : public FSO::HIT::HITThread {
public:
    bool Tick() override { UpdateTS1SourceControls(); return true; }
    void Pause() override {}
    void Resume() override {}
    void Dispose() override {}
};

bool CheckOriginalControls() {
    using namespace FSO::Files::HIT;
    const std::string source =
        "[EventMappingEquate]\nkSplStereo=10001\nkSplNormal=20\n"
        "[Track]\n280=0,radio,900,1,1,2,kSplStereo,@loop,0\n"
        "1346=0,fountain,1024,2,1,1,kSplNormal,@loop,1345\n";
    const std::vector<uint8_t> bytes(source.begin(), source.end());
    Hot bank(bytes);
    bank.Load(bytes);
    auto& radio = bank.Tracks.at(280);
    auto& fountain = bank.Tracks.at(1346);
    if (radio.SoundPressure != 10001 || fountain.SoundPressure != 20) return false;

    SilentSound sound;
    sound.AddOwner(1);
    sound.ActiveTrack = &fountain;
    sound.SetTS1SoundPosition(1, {259, 370, 800, 600, 2, false});
    sound.Tick();
    if (sound.Volume != 744.f / 1024 || std::abs(sound.Pan + .2020f) > .001f) return false;
    sound.VolumeSet = false;
    sound.SetVolume(.25f, sound.Pan);
    if (sound.Volume != .25f || sound.PreviousVolume != 744.f / 1024) return false;
    sound.SetTS1SoundPosition(1, {259, 370, 800, 600, 2, true});
    sound.Tick();
    if (sound.Volume != 744.f / 1024) return false;

    sound.SetTS1SoundPosition(1, {655, 370, 800, 600, 2, true});
    sound.Tick();
    if (sound.Volume != 435.f / 1024 || std::abs(sound.Pan - .3477f) > .001f) return false;

    sound.ActiveTrack = &radio;
    sound.SetTS1SoundPosition(1, {-440, 370, 800, 600, 3, true});
    sound.Tick();
    if (sound.Volume != 480.f / 1024) return false;

    sound.ActiveTrack = &fountain;
    sound.SetTS1SoundPosition(1, {0, 370, 800, 600, 3, false});
    sound.AddOwner(2);
    sound.SetTS1SoundPosition(2, {640, 370, 800, 600, 3, false});
    sound.Tick();
    if (sound.Volume != 1.f || std::abs(sound.Pan + .0450f) > .001f) return false;
    sound.RemoveOwner(1);
    sound.Tick();
    return sound.Volume == 1.f && std::abs(sound.Pan - .332f) < .001f;
}
}

int main() {
    using namespace FSO::LotView;
    using namespace FSO::SimAntics;
    if (!CheckOriginalControls()) {
        std::fprintf(stderr, "original source gain, pan, or owner aggregation differs\n");
        return 1;
    }
    VM::UseWorld(true);
    FSO::Files::Formats::IFF::Chunks::OBJD definition;
    definition.GUID = 0x12345678;
    FSO::Files::Formats::IFF::IffFile iff;
    FSO::Content::GameObjectResource resource(&iff, nullptr, nullptr, "sound-test", true);
    FSO::Content::GameObject object;
    object.OBJ = &definition;
    object.GUID = definition.GUID;
    object.Resource = &resource;

    for (const int scale : {1, 2}) {
        World world(800 / scale, 600 / scale);
        world.PresentationScale = scale;
        world.State.Zoom(scale == 2 ? WorldZoom::Far : WorldZoom::Medium);
        world.State.CenterTile({24, 24});
        VMContext context(&world);
        VMAvatar sim(&object);
        sim.Thread = std::make_unique<Engine::VMThread>(&context, &sim, 8);
        auto sound = std::make_shared<SilentSound>();
        FSO::SimAntics::Model::Sound::VMSoundEntry entry;
        entry.Sound = sound;
        entry.Pan = true;
        sim.SoundThreads.push_back(entry);

        // Move the source across the screen. The VM must use this world's
        // camera and width even when the renderer uses a smaller lot surface.
        auto& space = world.State.WorldSpace;
        for (const float fraction : {0.25f, 0.75f}) {
            const auto tile = space.GetTileAtPosWithScroll(
                {fraction * space.WorldPxWidth, 0.5f * space.WorldPxHeight});
            sim.WorldUI->Position = {tile.X, tile.Y, 0};
            const auto pixel = space.GetScreenFromTile(sim.WorldUI->DrawPosition()) + space.GetScreenOffset();
            const auto expectedPan = pixel.X / space.WorldPxWidth - 0.5f;
            sound->VolumeSet = false;
            sim.TickSounds();
            if (!sound->VolumeSet || !std::isfinite(sound->Pan) ||
                (fraction < 0.5f ? sound->Pan >= 0 : sound->Pan <= 0) ||
                std::abs(sound->Pan - expectedPan) > 0.001f) {
                std::fprintf(stderr, "scale %d: expected pan %.3f, observed %.3f (set=%d)\n",
                             scale, expectedPan, sound->Pan, int(sound->VolumeSet));
                return 1;
            }
        }

        VM vm(&context, nullptr);
        vm.TS1 = true;
        world.State.Zoom(scale == 2 ? WorldZoom::Medium : WorldZoom::Near);
        sim.ObjectID = 37;
        sound->AddOwner(sim.ObjectID);
        const auto upperLeft = space.GetTileAtPosWithScroll({180.f / scale, 192.f / scale});
        sim.WorldUI->Position = {upperLeft.X, upperLeft.Y, 0};
        sim.TickSounds();
        sound->Tick();
        if (sound->Volume != 1.f || std::abs(sound->Pan + .3026f) > .002f) {
            std::fprintf(stderr, "scale %d: sound must follow the displayed tile, got %.3f / %.3f\n",
                         scale, sound->Volume, sound->Pan);
            return 1;
        }
    }
}
