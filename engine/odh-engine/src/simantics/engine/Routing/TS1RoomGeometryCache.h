// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "simantics/engine/Routing/VMTS1RouteScene.h"
#include <array>
#include <cstring>
#include <new>
#include <type_traits>
#include <utility>

namespace FSO::SimAntics::Engine::Routing {
// Only the pure room pass is reusable. Live object checks, including their
// script side effects, still run on every query before this lookup.
class TS1RoomGeometryCache {
    struct Entry {
        TS1RouteSceneInput Input;
        TS1RouteSceneResult Result;
        bool Matches(const TS1RouteSceneInput& s) const {
            static_assert(std::is_trivially_copyable_v<TS1RouteSceneTile>);
            // Byte comparison is conservative: different padding can only
            // cause a miss. Never use room numbers or pointer identity alone.
            return Result.Status==TS1RouteSceneStatus::Ready &&
                Input.RequestedRoom==s.RequestedRoom && Input.Story==s.Story &&
                Input.WorldSize==s.WorldSize && Input.MaxRectangles==s.MaxRectangles &&
                Input.OptionalPhaseRequested==s.OptionalPhaseRequested &&
                Input.RoomRouteFlag72==s.RoomRouteFlag72 &&
                Input.WorldZoningKind==s.WorldZoningKind && Input.TerrainOverride==s.TerrainOverride &&
                Input.Tiles.size()==s.Tiles.size() &&
                std::memcmp(Input.Tiles.data(),s.Tiles.data(),s.Tiles.size()*sizeof(TS1RouteSceneTile))==0;
        }
    };
    std::array<Entry,3> Rooms;
    size_t Next=0;
public:
    // May take ownership of Tiles only. The caller still uses RoomRouteFlag72.
    TS1RouteSceneResult Build(TS1RouteSceneInput& scene) {
        if (scene.Tiles.capacity()>4096) return BuildTS1RouteScene(scene);
        for (const auto& e:Rooms) if (e.Matches(scene)) return e.Result;
        auto result=BuildTS1RouteScene(scene);
        if (result.Status!=TS1RouteSceneStatus::Ready || result.Rectangles.size()>512) return result;
        try {
            auto saved=result;
            auto& entry=Rooms[Next];
            entry.Input=std::move(scene);
            entry.Result=std::move(saved);
            Next=(Next+1)%Rooms.size();
        } catch (const std::bad_alloc&) {
            // Cache admission is optional. Keep the original result.
        }
        return result;
    }
};
}
