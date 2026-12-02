/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// TS1(sims): writes the in-memory neighbourhood (TS1NeighborhoodProvider) back into Neighborhood.iff, complete
// and in the original layout. The single writer of that file: NhoodModel::Save (front end "Save", leaving a lot with
// "Yes") and VMTS1LotSaver / simsave call it.
//
// Chunks written from memory (every other chunk - XXXX filler, FAMs names, unknown ones - byte for byte):
//   NBRS  every neighbour record: person data (the provider keeps 88 of the 80/256 shorts; the rest stay as saved),
//         relationships; records added at run time (Generic Sims Call 7, ...) are appended as new slots. Records
//         that did not change keep their bytes (incl. the 0xA3 pad bytes FreeSims' Neighbour::Save replaces by 0).
//   NGBH  the 16 neighbourhood data shorts (tutorial state, the expansion "help shown" counters ...) and, for Hot Date
//         and later files, the per-neighbour inventories (Hot Date gifts, Magic Town ingredients ...).
//   TATT  type attributes (field encoded, as the game writes them; FreeSims wrote them uncompressed).
//   FAMI  house, family number, budget, net worth, friends, flags and members patched into the saved record, which
//         keeps its version (7 base game / 9 later); deleted families' FAMI and FAMs are removed.
//   FSPL  FIX(sims): private chunk, the Makin' Magic spells each family has made (GameState.FamilySpells).
//   ODHV private OpenDollhouse per-family saved visits, referencing immutable destination snapshots.
// The rsmp resource map is regenerated (IffRawFile). Runtime action queues are not stored by ODHV.
#pragma once
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

namespace FSO { namespace Content { namespace TS1 { class TS1NeighborhoodProvider; } } }
namespace FSO::Files::Formats::IFF::Chunks { class NBRS; }
namespace FSO::Files::Formats::IFF { class IffRawFile; }

namespace FSO { namespace Content { namespace TS1 {

class TS1NeighbourhoodWriter {
public:
    struct RemovedFamilyMember {
        int16_t NeighbourID;
        uint32_t GUID;
        unsigned CharacterNumber;
        std::size_t SavedSlot;
    };
    /// Build a deletion from the saved bytes without changing the live model.
    static bool PrepareFamilyDeletion(TS1NeighborhoodProvider* provider, int16_t family,
                                      const std::vector<uint8_t>& before, std::vector<uint8_t>& after,
                                      std::vector<RemovedFamilyMember>& members, std::string& error);
    /// Prepare an eviction using the existing FAMI serializer; no provider mutation/publication.
    static bool PrepareEviction(TS1NeighborhoodProvider* prov, int16_t house,
                                std::vector<uint8_t>& bytes, std::string* error);
    // Retire a completed trip when the family leaves the property it returned to.
    static bool RetireSavedHomeReturn(TS1NeighborhoodProvider& prov, int16_t family,
                                    Files::Formats::IFF::IffRawFile& file, std::string* error);
    /// Serialize the current neighbourhood without modifying the saved file.
    static bool PrepareSave(TS1NeighborhoodProvider* prov, const std::string& path,
                            const std::vector<int16_t>& deletedFamilies, std::vector<uint8_t>& bytes,
                            std::string* error);
    /// Writes `path` (normally <prov->UserPath>/Neighborhood.iff). Returns false with *error set.
    static bool Save(TS1NeighborhoodProvider* prov, const std::string& path, const std::vector<int16_t>& deletedFamilies,
                     std::string* error = nullptr, std::vector<std::string>* log = nullptr);
    // Publishes FAMI and NGBH in the same write. No render/progress callbacks
    // execute after this commit point.
    static bool SavePurchase(TS1NeighborhoodProvider* prov, const std::string& path,
                             const std::vector<int16_t>& deletedFamilies, bool requireInventory, std::string* error);
    /// Publish only NBRS on neighbourhood entry; all other chunk payloads stay exact.
    static bool SaveRoster(TS1NeighborhoodProvider* prov,const std::string& path,std::string* error);
    /// Finish a loaded vacation return using the already persisted trip effects.
    static bool CompleteVacationReturn(TS1NeighborhoodProvider& prov, int16_t family,
                                       int16_t origin, std::string& error);
    /// Append new neighbours without reserializing any existing roster record.
    static bool AppendRoster(std::vector<uint8_t>& bytes,
                             const FSO::Files::Formats::IFF::Chunks::NBRS& neighbours,
                             std::string* error);
    /// FIX(sims): reads the private "FSPL" chunks (Makin' Magic family spells) into prov->GameState.FamilySpells.
    static void LoadFamilySpells(TS1NeighborhoodProvider* prov, const std::string& path);
};

}}}
