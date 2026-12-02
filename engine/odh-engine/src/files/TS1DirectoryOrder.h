/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
#pragma once
#include "files/FilePool.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace FSO::Files {

inline std::string TS1VirtualPath(std::string path) {
    for (auto& c : path) {
        if (c == '/') c = '\\';
        else if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    }
    return path;
}

inline uint32_t TS1FilenameHash(const std::string& filename) {
    uint32_t hash = 0;
    for (unsigned char byte : filename) {
        const int value = byte < 128 ? byte : int(byte) - 256;
        hash = (hash + value) * 1025u;
        hash ^= hash >> 6;
    }
    hash *= 9u;
    return (hash ^ (hash >> 11)) * 32769u;
}

// Insertion order is the FAR manifest order for archive members and the
// case-folded filename order for loose entries. Call with normalized names.
inline std::vector<std::string> TS1DirectoryOrder(std::vector<std::string> names) {
    constexpr std::array<size_t, 18> capacities{
        193, 389, 769, 1543, 3079, 6151, 12289, 24593, 49157,
        98317, 196613, 393241, 786433, 1572869, 3145739, 6291469, 12582917, 25165843
    };
    size_t capacity = 0;
    std::vector<std::vector<std::string>> buckets(capacities[capacity]);
    std::unordered_set<std::string> seen;
    seen.reserve(names.size());
    for (auto& name : names) {
        if (seen.size() == buckets.size() && capacity + 1 < capacities.size()) {
            std::vector<std::vector<std::string>> grown(capacities[++capacity]);
            for (auto& bucket : buckets) {
                for (auto it = bucket.rbegin(); it != bucket.rend(); ++it)
                    grown[TS1FilenameHash(*it) % grown.size()].push_back(std::move(*it));
            }
            buckets = std::move(grown);
        }
        if (seen.insert(name).second)
            buckets[TS1FilenameHash(name) % buckets.size()].push_back(std::move(name));
    }
    std::vector<std::string> ordered;
    ordered.reserve(seen.size());
    for (auto& bucket : buckets)
        for (auto it = bucket.rbegin(); it != bucket.rend(); ++it)
            ordered.push_back(std::move(*it));
    return ordered;
}

// Enumerate each directory before walking into its children.
inline std::vector<std::string> TS1FarMemberOrder(const std::vector<std::string>& names) {
    std::unordered_map<std::string, std::vector<std::string>> directories;
    for (const auto& path : names) {
        size_t start = 0;
        for (;;) {
            const auto end = path.find('\\', start);
            const auto parent = start == 0 ? std::string() : path.substr(0, start - 1);
            directories[parent].push_back(path.substr(start, end - start));
            if (end == std::string::npos) break;
            start = end + 1;
        }
    }
    std::vector<std::string> members;
    const auto append = [&](auto&& self, const std::string& directory) -> void {
        const auto children = directories.find(directory);
        if (children == directories.end()) return;
        for (const auto& name : TS1DirectoryOrder(children->second)) {
            const auto path = directory.empty() ? name : directory + '\\' + name;
            members.push_back(path);
            self(self, path);
        }
    };
    append(append, std::string());
    return members;
}

inline std::vector<DirEntry> TS1OrderedInstallDirectory(const std::string& directory) {
    auto entries = ListInstallDirectory(directory, true);
    std::vector<std::string> names;
    std::unordered_map<std::string, size_t> index;
    names.reserve(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        auto name = TS1VirtualPath(entries[i].Name);
        if (!index.emplace(name, i).second) return {};
        names.push_back(std::move(name));
    }
    std::sort(names.begin(), names.end());
    std::vector<DirEntry> ordered;
    ordered.reserve(entries.size());
    for (const auto& name : TS1DirectoryOrder(std::move(names)))
        ordered.push_back(std::move(entries[index.at(name)]));
    return ordered;
}

}
