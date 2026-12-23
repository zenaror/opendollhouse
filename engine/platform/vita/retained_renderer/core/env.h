/* SPDX-License-Identifier: MPL-2.0
 * Renderer adapted from The Sims Vita by Marco, revision 71035027.
 * ODH retains its own world, simulation and resource pipeline.
 */
#pragma once
// The debug switches (TS_...), read from the environment once each and kept. std::getenv walks the
// whole environment every call (on Windows, a long one; on the Vita, under newlib's lock): the VM
// asked it on every routine return, and free will on the PC spent two thirds of its time in it (the
// sampler, 2026-11-05). The environment isn't changed once the game runs (the Vita's env.txt is
// set before anything asks).
//
// TS_ENV("NAME"): a static of its own at each call site, read the first time (a guard's test after
// that). ts::env: the same through a per-thread table (0.5 us a lookup on the Vita: its thread-local
// storage is slow), for a name that isn't a literal.
#include <cstdlib>
#include <optional>
#include <string>
#include <unordered_map>

#define TS_ENV(name) ([]() -> const char * { static const char *const ts_env_value = std::getenv(name); return ts_env_value; }())

namespace ts {

inline const char *env(const char *name)
{
    thread_local std::unordered_map<std::string, std::optional<std::string>> seen;
    if (auto it = seen.find(name); it != seen.end())
        return it->second?it->second->c_str():nullptr;
    const char *v = std::getenv(name);
    auto inserted=seen.emplace(name,v?std::optional<std::string>(v):std::nullopt);
    return inserted.first->second?inserted.first->second->c_str():nullptr;
}

} // namespace ts
