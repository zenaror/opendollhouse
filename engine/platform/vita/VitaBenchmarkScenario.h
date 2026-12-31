/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. See https://mozilla.org/MPL/2.0/. */
#pragma once

#include <cmath>
#include <cstdio>
#include <optional>

namespace odh::vita {

struct BenchmarkScenario {
    int House = 0;
    float X = 0, Y = 0;
    int Rotation = 0, Zoom = 0;
    unsigned Seed = 0;
    int LeadTicks = 0;
    int Walls = -1;
};

inline std::optional<BenchmarkScenario> ReadBenchmarkScenario(FILE* file, bool naturalCamera,
                                                              bool privateMeasurement) {
    if (!file) return std::nullopt;
    BenchmarkScenario scenario;
    const int fields = std::fscanf(file, "%d %f %f %d %d %u %d %d", &scenario.House, &scenario.X,
        &scenario.Y, &scenario.Rotation, &scenario.Zoom, &scenario.Seed, &scenario.LeadTicks, &scenario.Walls);
    char trailing = 0;
    if (fields < 6 || std::fscanf(file, " %c", &trailing) == 1 ||
        scenario.House < 1 || scenario.House > 99 ||
        !std::isfinite(scenario.X) || !std::isfinite(scenario.Y) ||
        scenario.X < 0 || scenario.X > 128 || scenario.Y < 0 || scenario.Y > 128 ||
        scenario.Rotation < 0 || scenario.Rotation > 3 || scenario.Zoom < 1 || scenario.Zoom > 3 ||
        scenario.LeadTicks < 0 || scenario.LeadTicks > (privateMeasurement && scenario.House==69 ? 720 : 600) ||
        (scenario.LeadTicks && naturalCamera) ||
        (fields == 8 && (!privateMeasurement || naturalCamera || scenario.Walls < 0 || scenario.Walls > 2)))
        return std::nullopt;
    return scenario;
}

} // namespace odh::vita
