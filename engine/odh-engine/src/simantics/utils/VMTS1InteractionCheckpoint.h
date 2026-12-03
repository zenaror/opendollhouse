// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstdint>
#include <optional>
#include <vector>

namespace FSO { namespace Files { namespace Formats { namespace IFF {
class IffFile;
class IffRawFile;
}}}}
namespace FSO { namespace SimAntics {
class VM;
namespace Engine { namespace Utils {
struct TS1Departure;
class VMTS1InteractionCheckpoint {
public:
    // From this version, the bound ObjM carries the current head-look pose.
    static constexpr uint32_t HeadLookProjectionVersion = 32;
    static constexpr uint32_t LiveRouteRefreshVersion = 33;
    static constexpr uint32_t DetachedPassageWaitVersion = 34;
    static constexpr uint32_t CurrentVersion = DetachedPassageWaitVersion;
    static uint32_t SaveVersion(const VM& vm);
    static void PresentDialogs(VM& vm);
    static void RestoreClassic(VM& vm, Files::Formats::IFF::IffFile& house);
    // Only a freshly synchronized, validated ObjM can carry authoritative
    // manager words. Direct execution overlays retain the v8 compatibility path.
    // Explicit outputVersion10-13 is a lossy single-RNG compatibility projection;
    // only version14+ retains independent object-dispatch continuity.
    static void Capture(VM& vm, Files::Formats::IFF::IffRawFile& house, bool departing,
                        bool schedulerWordsBound = false, uint32_t outputVersion = CurrentVersion);
    static void Capture(VM& vm, Files::Formats::IFF::IffRawFile& house, bool departing,
                        bool schedulerWordsBound, uint32_t outputVersion,
                        std::optional<int16_t> savedDestinationFeatures);
    // Verify v11 SIMI binding before publishing globals or constructing a lot.
    // Structural preflight only: never proves origin or admits a legacy candidate.
    static bool PreflightLegacyBudget(Files::Formats::IFF::IffFile& house);
    // Complete the tutorial in the last saved house without capturing the live world.
    static bool ClearSavedTutorial(Files::Formats::IFF::IffRawFile& house);
    static void ValidateFinanceBinding(Files::Formats::IFF::IffFile& house);
    static bool IsDeparture(Files::Formats::IFF::IffFile& house);
    // Read a departure bound to this lot's persisted data, without restoring the VM.
    static bool ReadSavedDeparture(Files::Formats::IFF::IffFile& house, TS1Departure& departure);
    // Check the objects that actually have saved instances in a native
    // snapshot. Dormant OBJT definitions may survive after a guest leaves.
    static bool ReferencesSavedCharacter(Files::Formats::IFF::IffFile& house,
                                         const std::vector<uint32_t>& guids);
    /// Retire only verified visitors in a detached, strictly restored lot.
    static void RetireNativeVisitors(VM& vm, const std::vector<uint32_t>& guids);
    enum class RestoreMode { Snapshot, ResidentialReopen };
    static void Restore(VM& vm, Files::Formats::IFF::IffFile& house, bool resumeDispatch = false,
                        bool validateOnly = false, int32_t* legacyPurse = nullptr,
                        bool previewUnpublishedPortals = false,
                        RestoreMode mode = RestoreMode::Snapshot);
};
}}
}}
