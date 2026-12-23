/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

namespace odh::vita {

// Must run before SDL creates the vitaGL pools. The arena has process
// lifetime, including allocations that outlive the game host.
bool EnableLargeAllocations();
bool LargeAllocationsEnabled();
void ReportLargeAllocations(double nowMs);

} // namespace odh::vita
