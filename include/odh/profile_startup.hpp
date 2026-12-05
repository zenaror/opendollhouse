// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <filesystem>

namespace odh_host {
// Boot can restore an interrupted save. Checking for a profile must leave all
// of its recovery files in place for the save loader.
inline bool has_default_neighborhood(const std::filesystem::path& save_root) {
    const auto neighborhood = save_root / "UserData" / "Neighborhood.iff";
    for (const auto* suffix : {"", ".new", ".tmp", ".bak"}) {
        auto candidate = neighborhood;
        candidate += suffix;
        std::error_code error;
        if (std::filesystem::is_regular_file(candidate, error)) return true;
    }
    return false;
}
}
