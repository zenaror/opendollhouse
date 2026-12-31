// SPDX-License-Identifier: MPL-2.0
#pragma once

namespace FSO::LotView::PortableTerrainWork {
// Camera catch-up can move farther than one transfer strip.
inline constexpr int MaxPanStep = 64;
// Life terrain binds the dither phase to the ground instead of the viewport.
// Thumbnails, software layers and other modes keep the original pattern.
inline bool RecolorSinglePixelBlades = false;
inline bool ClipTerrainRows = false;
// Prepare the matching Buy/Build backdrop before the loading overlay closes.
inline bool PrepareEditPair = false;
// Retain only the fixed entry projections while the camera and terrain match.
inline bool KeepEntryViews = false;
inline thread_local bool InWorldDitherTerrain = false;
}
