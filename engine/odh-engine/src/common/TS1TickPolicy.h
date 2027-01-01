// SPDX-License-Identifier: MPL-2.0
#pragma once

namespace FSO::Common::TS1TickPolicy {
// Fixed before starting the simulation owner. These options preserve tick rate.
#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
inline bool PrefetchOwners = false;
inline bool SocialChecks = false;
inline bool PersonFlagWalk = false;
inline bool ChoiceStack = false;
inline bool ChoiceIndex = false;
inline bool ChoiceShapes = false;
inline bool SocialBlock = false;
inline bool SocialCalls = false;
inline bool SocialPreview = false;
inline bool ChoiceZones = false;
inline bool PersonIdWalk = false;
inline bool ChoiceWords = false;
inline bool NativePoseMath = false;
inline bool IndexEventBindings = false;
#endif
inline bool SilentCountdown = false;
inline bool BoundRotationWindow = false;
}
