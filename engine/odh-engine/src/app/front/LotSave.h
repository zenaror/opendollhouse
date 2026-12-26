/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// TS1(sims): "Save" of a lot from the app — the house file (VMTS1LotSaver) with a fresh neighbourhood picture,
// and the lot's Sims and money into the neighbourhood. Called by AppFlow for Options "Save" and for "Yes" in the
// "Save?" / "Quit?" dialogs when leaving a lot. See src/simantics/STUBS_save.md.
#pragma once
#include <string>
#include <vector>
#include <cstdint>

namespace simapp { class LotSession; }
class VMTS1LotSaver;

namespace simapp { namespace front {
class NhoodModel;

#if defined(__vita__) || defined(ODH_VITA_R2_PREVIEW)
/// Set once by the Vita host before opening a lot. Both thumbnails still
/// use independent filters on the original RGB565 surface.
inline bool PortableReuseLotPictures = false;
#endif

/// Prepares the lot's map pictures in memory, restoring the live view afterward.
/// Does not write a save or advance the simulation.
void RenderPictures(LotSession& session, const std::string& source, VMTS1LotSaver& saver);

enum class LotSaveIntent { Internal, Player, Departure };

/// Writes the private lot. Occupied homes with a model and visits save their
/// neighbourhood in the same transaction. A visit requires a model.
/// Returns false with `error` set; `log` gets the saver's notes.
bool SaveLot(LotSession& session, std::string& error, std::string& log,
             LotSaveIntent intent = LotSaveIntent::Internal, NhoodModel* model = nullptr,
             bool exportHtml = false);
bool SaveEditorLot(LotSession& session, NhoodModel& model, std::vector<uint8_t> details,
                              std::string& error, std::string& log);
bool PersistTutorialCompletion(const LotSession& session, std::string& error);

/// TS1(sims): "Bulldoze" of an unoccupied house in the neighbourhood: loads the lot, removes every object on the
/// buildable area except the mailbox and the outdoor trash can (what TS1 leaves on an empty lot), all walls, floors
/// and pools of the buildable area (the terrain, the street and the sidewalk stay), and saves it as an empty lot
/// (SIMI ArchitectureValue = 0: the neighbourhood then offers it as "empty lot"). Writes the user house file only.
bool BulldozeLot(int houseNumber, std::string& error, std::string& log);
/// Prepare the same demolition without saving, spawning a family or replaying actions.
bool PrepareBulldozedLot(int houseNumber, std::vector<uint8_t>& bytes, std::string& error, std::string& log);
bool PrepareRezonedLot(int houseNumber, bool community, std::vector<uint8_t>& bytes,
                       std::string& error, std::string& log);
/// Prepare the property left after an eviction without writing it or changing the neighborhood.
bool PrepareVacatedLot(int houseNumber, std::vector<uint8_t>& bytes, std::string& error, std::string& log);
/// Prepare a native lot after retiring visitors, without updating the live neighbourhood.
bool PrepareLotAfterGuestRemoval(const std::string& path, int houseNumber, int16_t visitFamily,
    const std::vector<uint8_t>& before,
    const std::vector<uint8_t>& neighbourhood, const std::vector<uint32_t>& guids,
    std::vector<uint8_t>& after, std::string& error);

}}
