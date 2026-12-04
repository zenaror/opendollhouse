/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

namespace odh::vita {
// Capture both the SDK legacy streams and this thread's newlib streams in RAM.
// Call on the application thread before starting SDL threads.
void CaptureStdio();
}
