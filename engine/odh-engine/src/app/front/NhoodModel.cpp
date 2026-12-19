/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims front end — see NhoodModel.h. TS1(sims): new code on top of FreeSims' TS1NeighborhoodProvider.
#include "files/SafeFile.h" // FIX(sims) SAVE
#include "files/LoadProgress.h"
#include "files/FilePool.h"
#include <set>
#include <optional>
#include "content/TS1FamilyImport.h"
#include "content/TS1CharacterFiles.h"
#include "content/WorldContentFiles.h"
#include "app/front/NhoodModel.h"
#include "odh/lot_picture_placement.hpp"
#include "app/front/LotSave.h"
#include "files/LotRezoneTransaction.h"
#include "files/formats/iff/IffRawFile.h"
#include "app/LotSession.h"
#include "app/front/FrontStrings.h"
#include "app/front/FrontEnd.h"
#include "app/front/ResGraphics.h"
#include "app/Font.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/BMP.h"
#include "files/formats/iff/chunks/CTSS.h"
#include "files/formats/iff/chunks/FAMI.h"
#include "files/formats/iff/chunks/FAMs.h"
#include "content/TS1NeighbourhoodWriter.h"
#include "files/formats/iff/chunks/NBRS.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "simantics/utils/VMTS1InteractionCheckpoint.h"
#include "simantics/engine/VMTS1Travel.h"
#include "files/formats/iff/chunks/SIMI.h"
#include "files/formats/iff/chunks/STR.h"
#include "core/io.h"
#include "app/ui/OriginalTextEncoding.h"
#include "app/cas/CASSimPreview.h"
#ifndef __3DS__
#include "app/ui/OriginalPCUI.h"
#endif
#include <exception>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <charconv>
#include <cstdlib>
#include <limits>

namespace simapp { namespace front {

using namespace FSO::Files::Formats::IFF;
using namespace FSO::Files::Formats::IFF::Chunks;
using FSO::Content::TS1::TS1NeighborhoodProvider;

static TS1NeighborhoodProvider* Prov() {
    auto c = FSO::Content::Content::Get();
    return c ? c->Neighborhood.get() : nullptr;
}

// Map presentation and lot loading must resolve the same read-only source.
// An installed expansion template is valid before this neighbourhood saves it.
// Static callers for another neighbourhood retain their explicit directory.
static std::string ReadNeighbourhoodPath(const std::string& userDir, const std::string& relative) {
    auto provider = Prov();
    if (provider && provider->UserPath == userDir) {
        const auto resolved = provider->FindUserOrTemplate(relative);
        if (!resolved.empty()) return resolved;
    }
    return userDir + "/" + relative;
}

static std::string ReadHousePath(const std::string& userDir, int house) {
    char relative[40]; snprintf(relative, sizeof relative, "Houses/House%02d.iff", house);
    return ReadNeighbourhoodPath(userDir, relative);
}

// ======================================================================= areas

const AreaDef& GetAreaDef(Area a, bool unleashed) {
    // Res_Nbhd.RT: kNbhdBck_UL + kNghFrameDelta1..6_UL (Unleashed, US), kNbhdBck + kNghFrameDelta1..3 (1.0),
    // kDowntownBackground + kDowntownWater0..5, kVacationIsland (+ port/trees) + kVIWater0..4,
    // kStudiotownBackground (+ top layer), kMagiclandBackground + kMagictownWater0..5.
    static const AreaDef base = { Area::Neighbourhood, "Nbhd/NScreen.BMP", {}, {},
        { "Nbhd/DiffN1-N2_8.bmp", "Nbhd/DiffN1-N3_8.bmp", "Nbhd/DiffN1-N4_8.bmp", "Nbhd/DiffN1-N3_8.bmp" }, 300,
        1, 1, 20, "Nhood", "Nbhd/Bus_loadscreen_800x600.bmp", nullptr, nullptr, 0 };
    static const AreaDef ul = { Area::Neighbourhood, "Community/NScreen_unleashed.bmp", {}, {},
        { "Community/NScreen_unleashed_waves001.bmp", "Community/NScreen_unleashed_waves002.bmp", "Community/NScreen_unleashed_waves003.bmp",
          "Community/NScreen_unleashed_waves004.bmp", "Community/NScreen_unleashed_waves005.bmp", "Community/NScreen_unleashed_waves006.bmp" }, 220,
        4, 1, 80, "Nhood", "Community/Bus_loadscreen_800x600.bmp", nullptr, nullptr, 0 };
    static const AreaDef dt = { Area::Downtown, "Downtown/DScreen.bmp", {}, {},
        { "Downtown/dscreen00.bmp", "Downtown/dscreen01.bmp", "Downtown/dscreen02.bmp", "Downtown/dscreen03.bmp", "Downtown/dscreen04.bmp" }, 260,
        2, 21, 30, "dt_nhood", "Downtown/Taxi_loadscreen_800x600.bmp", "NghUI/Downtown.bmp", "Downtown/Return.bmp", 7 };
    static const AreaDef vi = { Area::Vacation, "VIsland/visland.bmp", { "VIsland/visland_port.bmp" }, { "VIsland/visland_trees.bmp" },
        { "VIsland/visland_waves001.bmp", "VIsland/visland_waves002.bmp", "VIsland/visland_waves003.bmp", "VIsland/visland_waves004.bmp", "VIsland/visland_waves005.bmp" }, 260,
        3, 40, 49, "Vacation", "VIsland/vacation_loadscreen_800x600.bmp", "NghUI/Vacation.bmp", "NghUI/Return.bmp", 9 };
    static const AreaDef st = { Area::StudioTown, "Studiotown/DScreen.bmp", {}, { "Studiotown/DScreen_top_layer.bmp" }, {}, 0,
        5, 81, 89, "Superstar", "Studiotown/Studiotown_loadscreen_800x600.bmp", "NghUI/Studiotown.bmp", "Studiotown/Return.bmp", 11 };
    static const AreaDef mt = { Area::MagicTown, "Magicland/DScreen.bmp", {}, {},
        { "Magicland/DScreen_waves1.bmp", "Magicland/DScreen_waves2.bmp", "Magicland/DScreen_waves3.bmp", "Magicland/DScreen_waves4.bmp",
          "Magicland/DScreen_waves5.bmp", "Magicland/DScreen_waves6.bmp" }, 240,
        // The DVD builds nine map buttons. House99 is retained as lot data.
        7, 90, 98, "MakinMagic", "Magicland/magicland_loadscreen_800x600.bmp", "NghUI/MagicLand.bmp", "Magicland/Return.bmp", 7 };
    switch (a) {
        case Area::Downtown: return dt;
        case Area::Vacation: return vi;
        case Area::StudioTown: return st;
        case Area::MagicTown: return mt;
        default: return unleashed ? ul : base;
    }
}

// ======================================================================= small IFF helpers

/// Reads chunks of the wanted types straight from the file (no full parse): (type, id) -> data.
static std::map<std::pair<std::string, int>, std::vector<uint8_t>> ReadChunks(const std::string& path, const std::vector<std::pair<std::string, int>>& wanted) {
    std::map<std::pair<std::string, int>, std::vector<uint8_t>> out;
    using FSO::Files::FilePool;
    FilePool::Close(path); // Read the current save, including a replacement since the last query.
    const int64_t size = FilePool::Size(path);
    int64_t p = 64;
    uint8_t h[76];
    while (size >= p && size - p >= static_cast<int64_t>(sizeof h)) {
        if (FilePool::ReadAt(path, p, h, sizeof h) != sizeof h) break;
        std::string type((const char*)h, 4);
        uint32_t csize = ((uint32_t)h[4] << 24) | ((uint32_t)h[5] << 16) | ((uint32_t)h[6] << 8) | h[7];
        int id = (int16_t)((h[8] << 8) | h[9]);
        if (csize < sizeof h || csize > size - p) break;
        for (auto& w : wanted) {
            if (w.first == type && (w.second == id || w.second == -99999)) {
                const auto length = csize - sizeof h;
                std::vector<uint8_t> d;
                if (length && (!FilePool::ReadAt(path, p + static_cast<int64_t>(sizeof h), length, d) || d.size() != length))
                    d.clear();
                out[std::make_pair(type, id)] = std::move(d);
                break;
            }
        }
        p += csize;
    }
    FilePool::Close(path);
    return out;
}

static std::unique_ptr<IffFile> OpenIff(const std::string& path) {
    if (!UserDataSetup::FileExists(path)) return nullptr;
    try { return std::unique_ptr<IffFile>(new IffFile(path)); } catch (...) { return nullptr; }
}

static std::vector<std::string> SplitComma(const std::string& s) {
    std::vector<std::string> r;
    size_t a = 0;
    while (true) {
        size_t c = s.find(',', a);
        std::string t = s.substr(a, c == std::string::npos ? std::string::npos : c - a);
        while (!t.empty() && (t[0] == ' ' || t[0] == '\t')) t.erase(0, 1);
        while (!t.empty() && (t.back() == ' ' || t.back() == '\r' || t.back() == '\t')) t.pop_back();
        r.push_back(t);
        if (c == std::string::npos) break;
        a = c + 1;
    }
    return r;
}

// ======================================================================= neighbourhood

bool NhoodModel::Switch(int index, const UserDataSetup& setup, std::string& error) {
    auto content = FSO::Content::Content::Get();
    auto prov = Prov();
    if (content == nullptr || prov == nullptr) { error = "The game data is not loaded."; return false; }
    BrokenIndex = -1;
    if (setup.PreparationPending(index)) {
        error = "The neighbourhood copy is incomplete. Restart to retry, or restore the neighbourhood.";
        return false;
    }
    // FIX(sims) SAVE: repair interrupted saves before anything is unloaded (src/files/SafeFile.h). Each folder's
    // leftovers once per run (three listings, ~0.1 s on the 3DS); Neighborhood.iff itself is checked every time.
    {
        std::string dir = setup.SaveRoot() + "/" + UserDataSetup::FolderName(index);
        if (!FSO::Content::TS1::IsPrivateNeighbourhood(setup.DataRoot(), setup.SaveRoot(), dir)) {
            error = "The neighbourhood is outside the writable save area.";
            return false;
        }
        if (!UserDataSetup::DirExists(dir)) {
            dir = setup.SaveRoot() + "/UserData"; // Same fallback as TS1NeighborhoodProvider::InitSpecific.
            if (!FSO::Content::TS1::IsPrivateNeighbourhood(setup.DataRoot(), setup.SaveRoot(), dir)) {
                error = "The fallback neighbourhood is outside the writable save area.";
                return false;
            }
        }
        // A converter publication spans ownership, house and zoning. Repair it
        // before ordinary one-file repair or any provider/model reads.
        if (!FSO::Files::LotRezoneTransaction::Recover(dir, error)) {
            BrokenIndex = index; return false;
        }
        static std::set<std::string> scanned;
        if (scanned.insert(dir).second) {
            int n = FSO::Files::SafeFile::RecoverDir(dir) + FSO::Files::SafeFile::RecoverDir(dir + "/Houses") +
                    FSO::Files::SafeFile::RecoverDir(dir + "/Characters");
            if (n > 0) FSO::Files::LoadProgress::Step("front: restored " + std::to_string(n) + " file(s) of an interrupted save in " + dir);
        }
        auto res = FSO::Files::SafeFile::Recover(dir + "/Neighborhood.iff", FSO::Files::SafeFile::IffValidator("NBRS"));
        if (res == FSO::Files::SafeFile::Result::Missing || res == FSO::Files::SafeFile::Result::Damaged) {
            BrokenIndex = index;
            setup.MarkBroken(index);
            error = "Neighborhood " + std::to_string(index + 1) + " could not be loaded: its save file (" + dir + "/Neighborhood.iff) is " +
                    (res == FSO::Files::SafeFile::Result::Missing ? "missing" : "damaged") + " and there is no backup of it.";
            FSO::Files::LoadProgress::Step("ERROR: " + error);
            return false;
        }
    }
    // the previous neighbourhood's characters (User*.iff GUIDs repeat between neighbourhoods)
    auto world = content->WorldObjects.get();
    if(world){auto prior=prov->CharacterFiles;
        const auto prefix=prov->UserPath+"/Characters/";
        for(const auto& entry:world->Entries)if(entry.second.FileName.compare(0,prefix.size(),prefix)==0)
            prior.push_back(entry.second.FileName);
        prior.insert(prior.end(),prov->TemplateCharacterFiles.begin(),prov->TemplateCharacterFiles.end());
        world->RemoveObjectsFromFiles(prior);
        prov->CharacterFiles.clear();prov->TemplateCharacterFiles.clear();
    }
    prov->UserDataRoot = setup.SaveRoot();
    prov->InitSpecific(index);
    if (prov->MainResource == nullptr) {
        error = "Could not open " + prov->UserPath + "/Neighborhood.iff";
        // FIX(sims) SAVE: keep the neighbourhood that was loaded (was: everything unloaded -> an empty neighbourhood)
        if (Current >= 0 && Current != index) {
            prov->InitSpecific(Current);
            if (prov->MainResource != nullptr) { prov->LoadCharacters(); if (world != nullptr) world->RebuildIndexes(); RefreshFamilies(); }
        }
        return false;
    }
    prov->LoadCharacters();
    // Complete Collection delivers pending expansion families in this save's
    // Patch folder. This explicit queue is distinct from global templates and
    // from a player's intentionally absent/deleted family.
    {
        const auto patches = FSO::Content::TS1::TS1FamilyImport::ApplyPendingPatches(prov->UserPath, setup.DataRoot());
        for (const auto& patch : patches) if (!patch.Ok) {
            error = patch.Error; return false;
        }
        if (!patches.empty()) {
            prov->InitSpecific(index);
            if (!prov->MainResource) { error = "Could not reopen neighbourhood after its family patches"; return false; }
            prov->LoadCharacters();
            if (world) world->RebuildIndexes();
        }
    }
    // Installation defaults belong to a newly created neighbourhood only.
    // Neither missing native markers nor absent template GUIDs prove newness.
    // The original installs the Unleashed template families behind its welcome dialog once the neighbourhood
    // screen is up (see InstallDeferredTemplates), so a new neighbourhood only records that this is pending.
    TemplatesDeferred = setup.TemplateFamiliesPending(index);
    // Reconcile after this neighbourhood's characters/templates are registered,
    // before publishing family lists or exposing the neighbourhood selector.
    size_t registered=0;
    if(!prov->AddMissingNeighbors(FSO::Content::TS1::PreparePersonTemplate,registered,error))return false;
    if(registered&&!FSO::Content::TS1::TS1NeighbourhoodWriter::SaveRoster(
            prov,prov->UserPath+"/Neighborhood.iff",&error)){
        // Do not expose a roster that failed to persist. Reloading also removes
        // only this attempted registration from memory; player files stay put.
        prov->InitSpecific(index);if(prov->MainResource)prov->LoadCharacters();return false;
    }
    if(registered)FSO::Files::LoadProgress::Step("front: registered "+std::to_string(registered)+" missing person templates");
    // Studio Town's celebrities and fans are made when the player enters Studio Town (EnsureStudioPopulation),
    // as the original does when that screen opens, not while the neighbourhood is being opened.
    Current = index;
    UserDir = prov->UserPath;
    _TutorialTemplate = FSO::Content::WorldContentFiles::Find(UserDir, "Tutorial.FAM");
    _PendingHomePurchase = {};
    Dirty = false;
    RefreshFamilies();
    LoadDescriptions();
    return true;
}

bool NhoodModel::InstallDeferredTemplates(const UserDataSetup& setup, std::string& error) {
    auto content = FSO::Content::Content::Get();
    auto* prov = content ? content->Neighborhood.get() : nullptr;
    if (!TemplatesDeferred || !prov || Current < 0) return true;
    const int index = Current;
    TemplatesDeferred = false;
    if (!setup.TemplateFamiliesPending(index)) return true;
    auto world = content->WorldObjects.get();
    const auto rs = FSO::Content::TS1::TS1FamilyImport::InstallTemplates(prov->UserPath, setup.DataRoot(), true,
        [](size_t done, size_t total) { FSO::Files::LoadProgress::Population(FSO::Files::LoadProgress::Unleashed, false, done, total); });
    bool complete = true, changed = false;
    for (const auto& r : rs) { complete = complete && r.Ok; changed = changed || (r.Ok && !r.Skipped); }
    if (!complete || !setup.CompleteTemplateFamilies(index)) {
        error = "Could not finish preparing the new neighbourhood's template families.";
        return false;
    }
    if (changed) {
        prov->InitSpecific(index);
        if (prov->MainResource == nullptr) { error = "Could not open " + prov->UserPath + "/Neighborhood.iff"; return false; }
        prov->LoadCharacters();
        if (world != nullptr) world->RebuildIndexes();
    }
    size_t registered = 0;
    if (!prov->AddMissingNeighbors(FSO::Content::TS1::PreparePersonTemplate, registered, error)) return false;
    if (registered && !FSO::Content::TS1::TS1NeighbourhoodWriter::SaveRoster(prov, prov->UserPath + "/Neighborhood.iff", &error)) return false;
    RefreshFamilies();
    LoadDescriptions();
    return true;
}

bool NhoodModel::EnsureStudioPopulation(std::string& error) {
    auto content = FSO::Content::Content::Get();
    auto* prov = content ? content->Neighborhood.get() : nullptr;
    if (!prov || Current < 0) return true;
    bool published = false;
    if (!FSO::SimAntics::Engine::Utils::VMTS1Travel::InitializeStudioPopulation(*prov, published, error)) return false;
    if (!published) return true;
    prov->InitSpecific(Current);
    if (!prov->MainResource) {
        error = "Could not reopen " + prov->UserPath + "/Neighborhood.iff";
        return false;
    }
    prov->LoadCharacters();
    if (auto* world = content->WorldObjects.get()) world->RebuildIndexes();
    RefreshFamilies();
    return true;
}

void NhoodModel::RefreshFamilies() {
    Families.clear();
    auto prov = Prov();
    auto content = FSO::Content::Content::Get();
    if (prov == nullptr || prov->MainResource == nullptr) return;
    for (auto fami : prov->ListFamilies()) {
        if (fami->ChunkID == 0 || fami->FamilyNumber < 0) continue; // the townie "Default" family
        FamilyInfo f;
        f.ChunkID = (int16_t)fami->ChunkID;
        const auto familyText = prov->GetFamilyText(f.ChunkID);
        f.Name = familyText.Value(0);
        f.SourceLanguage = familyText.SourceLanguage;
        f.TextUTF8 = familyText.UTF8;
        f.TextAmbiguous = familyText.Ambiguous;
        if (f.TextAmbiguous) printf("[nhood] ambiguous personal FAMs language for family %d\n", f.ChunkID);
        f.House = fami->HouseNumber;
        f.Budget = fami->Budget;
        f.NetWorth = fami->NetWorth; // Legacy name: raw FAMI ValueInArch (offset24), excludes Budget.
        f.Friends = fami->FamilyFriends;
        f.MagiCoins = prov->GetMagicoinsForFamily(*fami);
        for (auto g : fami->FamilyGUIDs) {
            SimInfo s;
            s.GUID = g;
            int16_t nid = 0;
            auto nb = prov->GetNeighborIDForGUID(g, nid) ? prov->GetNeighborByID(nid) : nullptr;
            s.NeighbourID = nid;
            if (nb) s.Name = nb->Name;
            auto obj = content->WorldObjects->Get(g, true);
            if (obj != nullptr && obj->Resource != nullptr && obj->OBJ != nullptr) {
                auto ctss = obj->Resource->Get<CTSS>(obj->OBJ->CatalogStringsID);
                const auto personal = FSO::Content::TS1::ResolvePersonalText(ctss);
                if (!personal.Value(0).empty()) s.Name = personal.Value(0);
                s.Bio = personal.Value(1);
                s.SourceLanguage = personal.SourceLanguage;
                s.TextUTF8 = personal.UTF8;
                s.TextAmbiguous = personal.Ambiguous;
                if (s.TextAmbiguous) printf("[nhood] ambiguous personal CTSS language for neighbour %d\n", nid);
                // STR# 200 'bodystring': [0] adult/child, [12] male/female (character iffs)
                // portrait: BMP_ 2002 'faces' = normal / highlighted / selected, side by side; else the 25x25 thumbnail
                auto faces = obj->Resource->Get<BMP>(2002);
                auto thumbnail = obj->Resource->Get<BMP>(2004);
                if (thumbnail) DecodeImage(thumbnail->GetData(), s.Thumbnail, true);
                if (faces) {
                    Canvas all;
                    if (DecodeImage(faces->GetData(), all, true) && all.Width >= 3) Crop(all, s.Face, 0, 0, all.Width / 3, all.Height);
                } else if (thumbnail) DecodeImage(thumbnail->GetData(), s.Face, true);
                else {
                    // MakeNewCharacter deliberately omits template portraits.
                    // Preserve every authored resource (even a failed decode);
                    // only an absent pair may use the existing HUD/CAS service.
#ifndef __3DS__
                    if (!_DeferGeneratedFaces) {
                        try {
                            Canvas generated;
                            if (OriginalPCUI::Get().GenerateFaces(obj, generated) && generated.Width >= 3 && generated.Height > 0)
                                Crop(generated, s.Face, 0, 0, generated.Width / 3, generated.Height);
                        } catch (const std::exception& error) {
                            // A missing appearance cannot block the map.
                            printf("[nhood] missing portrait for neighbour %d GUID %08X: %s\n", nid, g, error.what());
                        }
                    } else
#endif
                        s.FacePending = true;
                }
                auto body = obj->Resource->Get<STR>(200);
                if (body != nullptr) {
                    s.Child = body->GetString(0) == "child";
                    s.Female = body->GetString(12) == "female";
                    auto kind = body->GetString(0);
                    s.Pet = kind == "dog" || kind == "cat" || kind == "kat"; // FIX(sims) FB1
                }
            }
            s.FirstName = s.Name; // CTSS[0] is the complete given name, including spaces.
            f.Members.push_back(s);
        }
        Families.push_back(f);
    }
}

const Canvas& NhoodModel::FamilyFace(const SimInfo& member) const {
    if (!member.FacePending) return member.Face;
    member.FacePending = false; // Attempt only once until families are refreshed.
    try {
        auto* content = FSO::Content::Content::Get();
        if (!content || !content->WorldObjects) return member.Face;
        auto* object = content->WorldObjects->Get(member.GUID, true);
        if (!object || !object->Resource || !object->OBJ) return member.Face;
        auto* strings = object->Resource->Get<STR>(object->OBJ->BodyStringID);
        if (strings) member.Face = cas::CASSimPreview::SavedHUDPortrait(*strings);
    } catch (const std::exception& error) {
        printf("[nhood] missing portrait for neighbour %d GUID %08X: %s\n", member.NeighbourID, member.GUID, error.what());
    }
    return member.Face;
}

const FamilyInfo* NhoodModel::Family(int16_t id) const {
    for (auto& f : Families) if (f.ChunkID == id) return &f;
    return nullptr;
}

const FamilyInfo* NhoodModel::FamilyInHouse(int house) const {
    if (house <= 0) return nullptr;
    for (auto& f : Families) if (f.House == house) return &f;
    return nullptr;
}

std::vector<const FamilyInfo*> NhoodModel::Bin() const {
    std::vector<const FamilyInfo*> r;
    // FIX(sims) FB1: the Unleashed "Strays" (TemplateFamilyUnleashed/Strays_4000.FAM, family 4000: eight stray dogs and
    // cats, no person) is the stray-pet NPC family of the Old Town adoption centre, not a playable household; the
    // original family bin never lists it and a household needs at least one person. It was the only family in the bin
    // of neighbourhood 2 and every new neighbourhood, and moving it in left a lot with no controllable Sim.
    for (auto& f : Families) {
        if (f.House != 0 || f.Members.empty()) continue;
        bool person = false;
        for (auto& m : f.Members) if (!m.Pet) person = true;
        if (person) r.push_back(&f);
    }
    return r;
}

void NhoodModel::LoadDescriptions() {
    _Desc.clear();
    std::set<int> authoritative;
    // TS1NeighborhoodProvider.GetHouseNameDesc reads NeighborhoodDesc/STDesc/MTDesc (STR# 2000+house: name, desc);
    // Downtown (DTDesc) and Vacation (VIDesc) work the same way.
    static const char* files[] = { "NeighborhoodDesc.iff", "DTDesc.iff", "VIDesc.iff", "STDesc.iff", "MTDesc.iff" };
    for (auto f : files) {
        const std::string relative = std::string("Houses/") + f;
        auto iff = OpenIff(ReadNeighbourhoodPath(UserDir, relative));
        if (!iff) continue;
        for (auto str : iff->List<STR>()) {
            int house = (int)str->ChunkID - 2000;
            if (house < 0 || house > 99 || str->Length() < 1) continue;
            std::string name = str->GetString(0), desc = str->Length() > 1 ? str->GetString(1) : "";
            while (!name.empty() && (name.back() == ' ' || name.back() == ':')) name.pop_back();
            const bool primary = relative == FSO::Files::LotRezoneTransaction::LotDescriptionRelative(house);
            if (!primary && name.empty() && desc.empty()) continue;
            const auto old = _Desc.find(house);
            if (primary || (!authoritative.count(house) && (old == _Desc.end() || old->second.first.empty())))
                _Desc[house] = {std::move(name), std::move(desc)};
            if (primary) authoritative.insert(house);
        }
    }
}

static std::unique_ptr<IffFile>& LotDescriptionResource(TS1NeighborhoodProvider& provider,
                                                           int house) {
    if (house >= 21 && house <= 39) return provider.DTDesc;
    if (house >= 40 && house <= 49) return provider.VIDesc;
    if (house >= 81 && house <= 89) return provider.STDesc;
    if (house >= 90) return provider.MTDesc;
    return provider.NeighbourhoodDesc;
}

static bool PrepareLotDescription(const std::string& path, uint16_t id, uint8_t language,
                                  const std::array<std::string, 2>& text,
                                  const std::array<bool, 2>& preserve, bool createRows,
                                  std::vector<uint8_t>& bytes, std::string& error,
                                  const std::vector<uint8_t>* before = nullptr) {
    bytes.clear();
    error.clear();
    IffRawFile file;
    if (before ? !file.Parse(*before, &error) : !path.empty() && !file.Load(path, &error)) return false;
    auto* chunk = file.Find("STR#", id);
    const auto finish = [&](std::vector<uint8_t> serialized) {
        if (!FSO::Files::SafeFile::IffComplete(serialized, "STR#")) {
            error = "Cannot serialize the lot description safely";
            return false;
        }
        bytes = std::move(serialized);
        return true;
    };
    if (!chunk) {
        if (!createRows) return true;
        try {
            using namespace FSO::Content::TS1;
            auto payload = RawIff::MakeSTRFormat3(
                {text[0], text[1]}, language);
            const std::string label = "Lot " + std::to_string(id - 2000);
            if (path.empty()) return finish(RawIff::Build({{"STR#", id, 0x10, label, std::move(payload)}}));
            file.Set("STR#", id, payload, label);
            return finish(file.Write());
        } catch (const std::exception& e) {
            error = e.what();
            return false;
        }
    }
    if (chunk->Data.size() < 4 || chunk->Data[0] != 0xfd || chunk->Data[1] != 0xff) {
        // Older or custom tables were never required to convert a lot.
        if (!createRows) return true;
        error = "The lot has no supported multilingual description table";
        return false;
    }
    const auto& source = chunk->Data;
    const uint16_t rows = uint16_t(source[2] | uint16_t(source[3]) << 8);
    std::vector<uint8_t> replacement(source.begin(), source.begin() + 4);
    replacement.reserve(source.size());
    size_t pos = 4;
    unsigned selected = 0;
    const auto encode = [&](const std::string& value) {
        replacement.insert(replacement.end(), value.begin(), value.end());
        replacement.push_back(0);
    };
    try {
        for (unsigned i = 0; i < rows; ++i) {
            if (pos == source.size()) throw std::runtime_error("Truncated lot description record");
            const size_t start = pos++;
            const auto valueEnd = std::find(source.begin() + pos, source.end(), 0);
            if (valueEnd == source.end()) throw std::runtime_error("Unterminated lot description value");
            const auto commentStart = valueEnd + 1;
            const auto commentEnd = std::find(commentStart, source.end(), 0);
            if (commentEnd == source.end()) throw std::runtime_error("Unterminated lot description comment");
            const auto tag = source[start] ? source[start] : 1;
            if (tag == language && selected < 2) {
                replacement.push_back(source[start]);
                if (preserve[selected])
                    replacement.insert(replacement.end(), source.begin() + pos, commentStart);
                else
                    encode(text[selected]);
                replacement.insert(replacement.end(), commentStart, commentEnd + 1);
                ++selected;
            } else {
                replacement.insert(replacement.end(), source.begin() + start, commentEnd + 1);
            }
            pos = size_t(commentEnd + 1 - source.begin());
        }
        const unsigned count = createRows ? unsigned(rows) + 2 - selected : rows;
        if (count > UINT16_MAX) throw std::runtime_error("Lot description table has too many records");
        // Install only the edited locale if a custom lot previously fell back
        // to English. The original's existing locale rows remain untouched.
        for (; createRows && selected < 2; ++selected) {
            replacement.push_back(language);
            encode(text[selected]);
            replacement.push_back(0); // Newly added rows have no source comment.
        }
        replacement[2] = uint8_t(count);
        replacement[3] = uint8_t(count >> 8);
        replacement.insert(replacement.end(), source.begin() + pos, source.end());
        if (replacement == source) return true;
        chunk->Data = std::move(replacement);
        return finish(file.Write());
    } catch (const std::exception& e) {
        error = e.what();
        bytes.clear();
        return false;
    }
}

static bool PrepareLotZoning(const std::string& userDir, int house, bool community,
                             FSO::Files::LotRezoneTransaction::Change& change, std::string& error) {
    using Transaction = FSO::Files::LotRezoneTransaction;
    if (!Transaction::Capture(userDir, house, 3, {}, change, error)) return false;
    IffRawFile zoning;
    if (change.Existed ? !zoning.Parse(change.Before, &error) :
            !zoning.Load(ReadNeighbourhoodPath(userDir, "LotZoning.iff"), &error)) return false;
    auto raw = zoning.Find("STR#", 1);
    if (!raw) {error="The zoning file has no authoritative table";return false;}
    STR table;
    try {st::Reader reader(raw->Data);table.Read(nullptr,reader);} catch (const std::exception& e) {error=e.what();return false;}
    const auto us = STRLangCode::EnglishUS;
    const std::string prefix=std::to_string(house)+",";
    int match=-1;
    for(int i=0;i<table.Length(us);++i){
        auto row=table.GetString(i,us);auto comma=row.find(',');
        if(comma==std::string::npos)continue;
        int id=0;auto parsed=std::from_chars(row.data(),row.data()+comma,id);
        if(parsed.ec==std::errc()&&parsed.ptr==row.data()+comma&&id==house){
            if(match>=0){error="The zoning table has duplicate lot entries";return false;}match=i;
        }
    }
    const auto value=prefix+(community?"Community":"Residential");
    if(match>=0)table.SetString(match,value,us);
    else {STRItem row;row.LanguageCode=1;row.Value=value;table.AppendString(row,us);}
    st::Writer writer(st::Endian::Little);
    if(!table.Write(nullptr,writer)){error="Cannot serialize the zoning table";return false;}
    raw->Data=writer.ToArray();
    change.After = zoning.Write();
    return true;
}

std::pair<std::string, std::string> NhoodModel::LotDetails(int house) const {
    auto* provider = Prov();
    if (!provider || provider->UserPath != UserDir || house < 1 || house > 99) return {};
    const auto& resource = LotDescriptionResource(*provider, house);
    auto* table = resource ? resource->Get<STR>(uint16_t(2000 + house)) : nullptr;
    if ((!table || table->Length() == 0) && provider->NeighbourhoodDesc)
        table = provider->NeighbourhoodDesc->Get<STR>(uint16_t(2000 + house));
    if (!table) {
        const auto fallback = _Desc.find(house);
        if (fallback == _Desc.end()) return {};
        return {original::LegacyToUTF8(fallback->second.first), original::LegacyToUTF8(fallback->second.second)};
    }
    const auto value = [&](int index) {
        const auto* row = table->GetStringEntry(index);
        return row ? original::LegacyToUTF8(row->Value, row->LanguageCode) : std::string{};
    };
    return {value(0), value(1)};
}

bool NhoodModel::PrepareLotDetails(int house, const std::string& name,
                                        const std::string& desc, std::vector<uint8_t>& bytes,
                                        std::string& error) const {
    bytes.clear();
    error.clear();
    auto* provider = Prov();
    const auto relative = FSO::Files::LotRezoneTransaction::LotDescriptionRelative(house);
    if (!provider || provider->UserPath != UserDir || relative.empty() ||
        !provider->HasPrivateNeighbourhood()) {
        error = "No private neighbourhood is available for lot details";
        return false;
    }
    const auto current = LotDetails(house);
    if (name == current.first && desc == current.second) return true;
    if (name.find('\0') != std::string::npos || desc.find('\0') != std::string::npos) {
        error = "Lot details cannot contain null characters";
        return false;
    }

    return PrepareLotDescription(provider->FindUserOrTemplate(relative), uint16_t(2000 + house),
        original::TextLanguage(), {original::UTF8ToLegacy(name), original::UTF8ToLegacy(desc)},
        {name == current.first, desc == current.second}, true, bytes, error);
}

bool NhoodModel::CanImportEditorLot(int house, bool residential) const {
    auto* provider = Prov();
    const auto target = std::find_if(Lots.begin(), Lots.end(),
        [house](const LotInfo& lot) { return lot.House == house; });
    if (!provider || provider->UserPath != UserDir || !provider->HasPrivateNeighbourhood() ||
        CurrentArea != FrontEnd::AreaOfHouse(house) || Dirty || target == Lots.end() ||
        provider->GetFamilyForHouse(int16_t(house))) return false;
    if (CurrentArea != Area::Neighbourhood && (residential || !target->Community)) return false;
    const auto& visits = provider->GameState.SavedVisits;
    return std::none_of(visits.begin(), visits.end(), [house, provider](const auto& visit) {
        return (visit.second.House == house || visit.second.Home == house) && provider->FamilyAway(visit.first);
    });
}

bool NhoodModel::ImportEditorLot(int house, bool residential, const std::array<std::string, 2>& details,
                                   const std::vector<uint8_t>& archive, std::string& error) {
    using Transaction = FSO::Files::LotRezoneTransaction;
    if (!CanImportEditorLot(house, residential)) {
        error = "This lot is unavailable for import.";
        return false;
    }
    try {
        if (!FSO::Files::SafeFile::HouseIffValidator()(archive)) {
            error = "The archive is not a complete lot.";
            return false;
        }
        FSO::Files::Formats::IFF::IffFile property;
        property.Read(archive);
        const auto* simi = property.Get<SIMI>(1);
        if (!simi || simi->GlobalData.size() <= 10 || simi->GlobalData[10] != house) {
            error = "The archive does not match the destination lot.";
            return false;
        }
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }

    if (!Transaction::Recover(UserDir, error)) return false;
    Transaction::Change neighborhood, property, description;
    if (!Transaction::Capture(UserDir, house, 1, {}, neighborhood, error) ||
        !Transaction::Capture(UserDir, house, 2, archive, property, error) ||
        !Transaction::Capture(UserDir, house, 4, {}, description, error)) return false;
    if (!neighborhood.Existed) {
        error = "The private neighborhood save is missing.";
        return false;
    }
    // The map may have been open while another writer updated this save.
    // Check the exact preimage that the transaction will validate and publish.
    IffFile savedNeighborhood;
    savedNeighborhood.Read(neighborhood.Before);
    for (const auto* household : savedNeighborhood.List<FAMI>()) {
        if (household && (household->HouseNumber == house || household->ClassicVisitHouse() == house)) {
            error = "The destination is occupied or has a saved visit.";
            return false;
        }
    }
    if (!FSO::Content::TS1::TS1NeighbourhoodWriter::ValidateLotImportVisits(
            *Prov(), int16_t(house), neighborhood.Before, error)) return false;
    neighborhood.After = neighborhood.Before;
    const auto relative = Transaction::LotDescriptionRelative(house);
    if (!PrepareLotDescription(Prov()->FindUserOrTemplate(relative), uint16_t(2000 + house),
            original::TextLanguage(), details, {}, true, description.After, error,
            description.Existed ? &description.Before : nullptr)) return false;
    std::vector<Transaction::Change> changes;
    changes.push_back(std::move(neighborhood));
    changes.push_back(std::move(property));
    if (!description.After.empty()) changes.push_back(std::move(description));
    if (CurrentArea == Area::Neighbourhood && (Prov()->GetZoning(int16_t(house)) == 0) != residential) {
        Transaction::Change zoning;
        if (!PrepareLotZoning(UserDir, house, !residential, zoning, error)) return false;
        changes.push_back(std::move(zoning));
    }
    return Transaction::Commit(UserDir, house, changes, error);
}

void NhoodModel::CompleteEditorSave(int house, bool descriptionChanged) {
    Dirty = false;
    RefreshFamilies();
    if (descriptionChanged) RefreshLotDescription(house);
}

void NhoodModel::RefreshLotDescription(int house) {
    auto* provider = Prov();
    const auto relative = FSO::Files::LotRezoneTransaction::LotDescriptionRelative(house);
    if (!provider || provider->UserPath != UserDir || relative.empty()) return;
    auto replacement = OpenIff(ReadNeighbourhoodPath(UserDir, relative));
    if (!replacement) return;
    LotDescriptionResource(*provider, house) = std::move(replacement);
    LoadDescriptions();
    if (auto* lot = Lot(house)) {
        const auto details = _Desc.find(house);
        lot->Name = details != _Desc.end() ? details->second.first : std::string{};
        lot->Desc = details != _Desc.end() ? details->second.second : std::string{};
    }
}

void NhoodModel::LoadPositions(int table) {
    _Positions.clear();
    auto prov = Prov();
    if (!prov) return;
    auto entries = prov->LotMaps.find((int16_t)table);
    if (entries == prov->LotMaps.end()) return;
    for (const auto& entry : entries->second) {
        int house = std::get<0>(entry);
        if (!_Positions.count(house))
            _Positions[house] = std::make_pair(std::get<1>(entry), std::get<2>(entry));
    }
}

static std::string FormatStreetAddress(IffFile* iff, int house) {
    auto& S = FrontStrings::Get();
    std::string fmt;
    if (iff) {
        auto names = iff->Get<STR>(2000), assign = iff->Get<STR>(2001);
        if (names && assign && house >= 1 && house <= assign->Length()) {
            int street = atoi(assign->GetString(house - 1).c_str());
            if (street >= 1 && street <= names->Length()) fmt = names->GetString(street - 1);
        }
    }
    if (fmt.empty()) {
        // NghRollover street formats: Sim Lane / Wright Way (downtown) / Old Volcano Way (vacation) /
        // Studio Town Drive / Calamity Forest
        if (house >= 21 && house <= 30) fmt = S.Get(134, 13, "%s Wright Way");
        else if (house >= 40 && house <= 49) fmt = S.Get(134, 15, "%s Old Volcano Way");
        else if (house >= 81 && house <= 89) fmt = S.Get(134, 25, "%s Studio Town Drive");
        else if (house >= 90) fmt = S.Get(134, 27, "%s Calamity Forest");
        else fmt = S.Get(134, 7, "%s Sim Lane");
    }
    return Format(fmt, { std::to_string(house) });
}

std::string NhoodModel::StreetAddress(const std::string& userDir, int house) {
    const auto streets = OpenIff(ReadNeighbourhoodPath(userDir, "StreetNames.iff"));
    return FormatStreetAddress(streets.get(), house);
}

bool NhoodModel::HousePicture(const std::string& userDir, int house, Canvas& out) {
    auto chunks = ReadChunks(ReadHousePath(userDir, house), { { "BMP_", 512 } });
    auto it = chunks.find(std::make_pair(std::string("BMP_"), 512));
    return it != chunks.end() && DecodeImage(it->second, out);
}

bool NhoodModel::OpenPicture(const LotInfo& lot, Canvas& out) const {
    const int id=lot.HalfPictureFamily?1024:512;
    auto chunks=ReadChunks(ReadHousePath(UserDir,lot.House),{{"BMP_",id}});
    auto it=chunks.find(std::make_pair(std::string("BMP_"),id));
    Canvas picture;
    if(it==chunks.end()||!DecodeImage(it->second,picture))return false;
    if(lot.HalfPictureFamily||lot.Scale<=1)out=std::move(picture);
    else Resample(picture,out,std::max(1,picture.Width/lot.Scale),std::max(1,picture.Height/lot.Scale));
    return true;
}

bool NhoodModel::Unleashed() const {
    return UserDataSetup::FileExists(ReadHousePath(UserDir, 50));
}

bool NhoodModel::AreaAvailable(Area a) const {
    const AreaDef& d = GetAreaDef(a, Unleashed());
    if (a == Area::Neighbourhood) return true;
    for (int h = d.FirstHouse; h <= d.LastHouse; h++) {
        if (UserDataSetup::FileExists(ReadHousePath(UserDir, h))) return ResGraphics::Get().Exists(d.Background) || !ResGraphics::Get().IsOpen();
    }
    return false;
}

LotInfo* NhoodModel::Lot(int house) {
    for (auto& l : Lots) if (l.House == house) return &l;
    return nullptr;
}

void NhoodModel::LoadArea(Area a, const std::map<int,std::pair<int,int>>* mapPositions, bool loadThumbnail) {
    CurrentArea = a;
    Lots.clear();
    auto prov = Prov();
    const bool unleashed = Unleashed();
    const auto streets = OpenIff(ReadNeighbourhoodPath(UserDir, "StreetNames.iff"));
    const AreaDef& def = GetAreaDef(a, unleashed);
    if(mapPositions)_Positions=*mapPositions;else LoadPositions(def.LotTable);
    for (auto& kv : _Positions) {
        FSO::Files::LoadProgress::Progress("front: neighbourhood map", 0, 0); // ADDED(sims): ~40 ms per lot on the 3DS
        int h = kv.first;
        if (a != Area::Neighbourhood && (h < def.FirstHouse || h > def.LastHouse)) continue;
        LotInfo lot;
        lot.House = h;
        lot.CX = kv.second.first; lot.CY = kv.second.second;
        std::string path = ReadHousePath(UserDir, h);
        lot.Exists = UserDataSetup::FileExists(path);
        if (!lot.Exists) continue;
        lot.Community = prov != nullptr && prov->GetZoning((int16_t)h) == 1;
        if (a == Area::Downtown || a == Area::Vacation || a == Area::StudioTown) lot.Community = true;
        if (a == Area::MagicTown) lot.Community = prov == nullptr || prov->GetZoning((int16_t)h) != 0;
        auto d = _Desc.find(h);
        if (d != _Desc.end()) { lot.Name = d->second.first; lot.Desc = d->second.second; }
        lot.Address = FormatStreetAddress(streets.get(), h);
        auto fam = FamilyInHouse(h);
        lot.Family = fam ? fam->ChunkID : -1;
        // Each original picture family has its own centroid/crop packet.
        // Use half-size artwork with THMB1024, or scale the full family and
        // THMB512 together; independent crops need not have matching bounds.
        lot.Scale = (a == Area::Neighbourhood && unleashed) ? 2 : 1;
        // The one-screen presentation has already decoded its map thumbnails.
        // Lot value, zoning and magic-house rules still come from the saved lot.
        static const std::vector<std::pair<std::string,int>> facts{{"SIMI",1}};
        static const std::vector<std::pair<std::string,int>> factsAndArt{
            {"SIMI",1},{"BMP_",513},{"BMP_",512},{"BMP_",1025},{"BMP_",1024},{"THMB",512},{"THMB",1024}};
        auto chunks = ReadChunks(path,loadThumbnail ? factsAndArt : facts);
        if (loadThumbnail) {
            auto bmp = [&](int id) { auto it = chunks.find(std::make_pair(std::string("BMP_"), id)); return it == chunks.end() ? (const std::vector<uint8_t>*)nullptr : &it->second; };
            Canvas full;
            int fullW = 0, fullH = 0, fullID = 0;
            for (int id : { 513, 512 }) if (auto b = bmp(id)) if (DecodeImage(*b, full)) { fullW = full.Width; fullH = full.Height; fullID = id; break; }
            const auto readMetadata=[&](int id)->std::optional<std::array<int,5>>{
                const auto found=chunks.find(std::make_pair(std::string("THMB"),id));
                if(found==chunks.end()||found->second.size()<20)return {};
                std::array<int,5> values;
                for(size_t i=0;i<5;++i){const auto* q=found->second.data()+i*4;
                    values[i]=int(int32_t(uint32_t(q[0])|(uint32_t(q[1])<<8)|(uint32_t(q[2])<<16)|(uint32_t(q[3])<<24)));
                    if(values[i]<-32768||values[i]>32767)return {};
                }
                return values;
            };
            lot.HalfPictureFamily=false;
            const auto halfMetadata=readMetadata(1024);
            if(lot.Scale>1&&halfMetadata){
                Canvas half,halfBase;
                const auto base=bmp(1024),roof=bmp(1025);
                if(base&&roof&&DecodeImage(*base,halfBase)&&DecodeImage(*roof,half)){
                    lot.Thumb=std::move(half);lot.HalfPictureFamily=true;
                }
            }
            if(!lot.HalfPictureFamily){
                if(lot.Scale==1)lot.Thumb=std::move(full);
                else if(fullW>0)Resample(full,lot.Thumb,std::max(1,fullW/lot.Scale),std::max(1,fullH/lot.Scale));
            }
            const int divisor=lot.HalfPictureFamily?1:lot.Scale;
            const auto metadata=lot.HalfPictureFamily?*halfMetadata:
                readMetadata(512).value_or(std::array<int,5>{{fullW/2,fullH/2,0,0,0}});
            const auto origins=odh::lot_picture_origins(lot.CX,lot.CY,metadata,divisor);
            const bool baseFallback=!lot.HalfPictureFamily&&fullID==512;
            const auto selected=baseFallback?origins.base:origins.roofed;
            lot.X=selected[0];lot.Y=selected[1];
            lot.OpenDX=origins.base[0]-lot.X;lot.OpenDY=origins.base[1]-lot.Y;
        }
        auto si = chunks.find(std::make_pair(std::string("SIMI"), 1));
        if (si != chunks.end() && !si->second.empty()) {
            SIMI simi;
            try {
                st::Reader r(si->second);
                simi.ReadMetadata(r);
                lot.MagicHouseFlag = simi.GlobalData.at(22) != 0;
                if (a != Area::Neighbourhood || lot.Community)
                    lot.DestinationFeatures = uint16_t(simi.GlobalData.at(37));
                lot.Tutorial = simi.GlobalData.at(26) != 0;
                lot.Value = simi.PurchaseValue();
                lot.EmptyLot = simi.ArchitectureValue == 0;
            } catch (const std::exception& e) { std::fprintf(stderr, "SIMI metadata for house %d: %s\n", h, e.what()); }
        }
        Lots.push_back(std::move(lot));
    }
    // draw order: back to front (FIX(sims) FB1: by the lot's centre, as FreeSO orders the house buttons)
    std::stable_sort(Lots.begin(), Lots.end(), [](const LotInfo& x, const LotInfo& y) { return x.CY < y.CY; });
}

static bool IsMagicResidence(int house) { return house >= 90 && house <= 92; }

static int MagicPrice(int house) {
    const auto raw = FrontStrings::Get().Get(134, house == 91 ? 32 : 33);
    int value = 0;
    const auto parsed = std::from_chars(raw.data(), raw.data() + raw.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr == raw.data() + raw.size() && value > 0 ? value : -1;
}

std::string NhoodModel::Rollover(const LotInfo& lot, const FamilyInfo* moving,
                                 bool addressInHeader, bool choosingOldTownDestination) const {
    auto& S = FrontStrings::Get();
    auto text = [](const std::string& raw) { return original::LegacyToUTF8(raw); };
    auto familyName = [](const FamilyInfo& family) {
        if (family.TextAmbiguous) return std::string("[name unavailable]");
        return original::PersonalToUTF8(family.Name, family.SourceLanguage, family.TextUTF8);
    };
    const auto residenceWarning = choosingOldTownDestination
        ? text(S.Get(134, 20, "%s\n%s\nThis is a Residential lot. You cannot visit here."))
        : std::string();
    if (lot.Family >= 0) {
        auto f = Family(lot.Family);
        if (f && lot.Tutorial && CurrentArea == Area::Neighbourhood && !choosingOldTownDestination)
            return text(S.Get(134, 6, "Play the tutorial to learn the controls."));
        if (f && IsMagicResidence(lot.House)) {
            return Format(text(S.Get(134, 34)), {familyName(*f), text(Simoleons(f->Budget + f->NetWorth)),
                          std::to_string(f->MagiCoins), std::to_string(f->Friends)});
        }
        if (f) {
            auto summary = Format(text(S.Get(134, 0, "The %s Family\nNet Worth: %s\nFriends: %d")),
                                  {familyName(*f), text(Simoleons(f->Budget + f->NetWorth)), std::to_string(f->Friends)});
            if (choosingOldTownDestination && !lot.Community)
                summary += "\n" + residenceWarning.substr(residenceWarning.rfind('\n') + 1);
            return summary;
        }
    }
    if (lot.Community && CurrentArea == Area::Neighbourhood && addressInHeader && !choosingOldTownDestination) {
        return Format(text(S.Get(134, 17, "%s\n%s\nThis is a community lot.")),
                      {text(lot.Name), text(lot.Desc)});
    }
    std::string name = text(lot.Name.empty() ? lot.Address : lot.Name);
    std::string desc = text(lot.Desc.empty() ? (lot.Name.empty() ? S.Get(134, 23, "No Description") : lot.Address) : lot.Desc);
    if (lot.Community) {
        if ((CurrentArea == Area::Neighbourhood && !choosingOldTownDestination) || CurrentArea == Area::MagicTown)
            return Format(text(S.Get(134, 17, "%s\n%s\nThis is a community lot.")), { name, desc });
        return Format(text(S.Get(134, 21, "%s\n%s\nThis is a Community lot. Please click here to visit.")), { name, desc });
    }
    if (choosingOldTownDestination) return Format(residenceWarning, {name, desc});
    std::string cost = text(Simoleons(lot.Value));
    if (IsMagicResidence(lot.House)) {
        const int price = MagicPrice(lot.House);
        if (price < 0) return text(S.Get(132, 19, "Could not move in!"));
        std::vector<std::string> args{name, desc, cost, std::to_string(price)};
        int index = 29;
        if (moving) {
            const bool cash = moving->Budget >= lot.Value;
            const bool coins = moving->MagiCoins >= price;
            index = coins ? (cash ? 31 : 38) : (cash ? 36 : 37);
            args.push_back(familyName(*moving));
            args.push_back(coins ? text(Simoleons(moving->Budget)) : std::to_string(moving->MagiCoins));
        }
        return Format(text(S.Get(134, index)), args);
    }
    if (moving == nullptr) return Format(text(S.Get(134, 1, "%s\n%s\nCost: %s\nPick or create a family and move them in to play.")), { name, desc, cost });
    if (moving->Budget < lot.Value)
        return Format(text(S.Get(134, lot.EmptyLot ? 4 : 2, "%s\n%s\nCost: %s\nThe %s family only has %s.  They can't afford this house.")), { name, desc, cost, familyName(*moving), text(Simoleons(moving->Budget)) });
    return Format(text(S.Get(134, lot.EmptyLot ? 5 : 3, "%s\n%s\nCost: %s\nThis could be the house of your dreams!  If you buy, the family will have %s to spend on household items.")),
                  { name, desc, cost, text(Simoleons(moving->Budget - lot.Value)) });
}

// ======================================================================= actions

NhoodModel::MoveResult NhoodModel::CanMoveIn(int16_t family, int house) const {
    auto f = Family(family);
    auto prov = Prov();
    if (f == nullptr || prov == nullptr || FamilyAway(family)) return MoveResult::Missing;
    { bool person = false; for (auto& m : f->Members) if (!m.Pet) person = true; if (!person) return MoveResult::Missing; } // FIX(sims) FB1
    if (FamilyInHouse(house) != nullptr) return MoveResult::Occupied;
    if (prov->GetZoning((int16_t)house) == 1 || (house >= 21 && house <= 49) || (house >= 81 && house <= 89)) return MoveResult::Community;
    const auto lot = std::find_if(Lots.begin(), Lots.end(), [house](const LotInfo& l) { return l.House == house; });
    if (lot == Lots.end() || !lot->Exists || lot->Value < 0) return MoveResult::Missing;
    if (!IsMagicResidence(house))
        return f->Budget < lot->Value ? MoveResult::CantAfford : MoveResult::Ok;
    auto* candidate = prov->GetFamily(family);
    if (!candidate || candidate->HouseNumber != 0) return MoveResult::Missing;
    if (prov->GetFamilyForHouse(int16_t(house))) return MoveResult::Occupied;
    if (lot->MagicHouseFlag < 0) return MoveResult::Missing;
    if (lot->Community) return MoveResult::Community;
    if (lot->MagicHouseFlag) {
        const int price = MagicPrice(house);
        if (price < 0) return MoveResult::Missing;
        if (prov->GetMagicoinsForFamily(*candidate) < price) return MoveResult::NotEnoughMagiCoins;
    }
    return candidate->Budget < lot->Value ? MoveResult::CantAfford : MoveResult::Ok;
}

NhoodModel::MoveResult NhoodModel::PurchaseForEntry(int16_t family, int house, bool confirmed,
        std::unique_ptr<LotSession>& opened, std::string& error) {
    if (!confirmed) return MoveResult::Cancelled;
    if (_PendingHomePurchase.House >= 0) return MoveResult::Missing;
    auto* lot = Lot(house);
    auto* prov = Prov();
    if (!lot || !prov) return MoveResult::Missing;
    const bool magic = IsMagicResidence(house);
    if (!magic) {
        const auto result = CanMoveIn(family, house);
        if (result != MoveResult::Ok) return result;
    }
    // Confirm against the lot that will actually open, including any recovery
    // that happened after the map was drawn. Keep it for activation.
    std::unique_ptr<LotSession> session;
    try {
        session = std::make_unique<LotSession>();
        if (!session->OpenHouse(house, false, error)) return MoveResult::Missing;
        const auto* simi = session->LoadedHouseResource()->Get<SIMI>(1);
        if (!simi || simi->GlobalData.size() <= 22) return MoveResult::Missing;
        const int flag = simi->GlobalData[22] != 0;
        const int value = simi->PurchaseValue();
        const bool empty = simi->ArchitectureValue == 0;
        if (value < 0) return MoveResult::Missing;
        if (lot->Value != value || (magic ? lot->MagicHouseFlag != flag : lot->EmptyLot != empty)) {
            lot->MagicHouseFlag = flag;
            lot->Value = value;
            lot->EmptyLot = empty;
            error = "House data changed since the purchase was offered";
            return MoveResult::Missing;
        }
    } catch (const std::exception& e) { error = e.what(); return MoveResult::Missing; }
    if (magic) {
        const auto result = CanMoveIn(family, house);
        if (result != MoveResult::Ok) return result;
    }
    auto* fami = prov->GetFamily(family);
    if (!fami || fami->HouseNumber != 0) return MoveResult::Missing;
    if (prov->GetFamilyForHouse(int16_t(house))) return MoveResult::Occupied;
    if (fami->Budget < lot->Value) return MoveResult::CantAfford;
    if (prov->UserPath != UserDir || !prov->HasPrivateNeighbourhood()) {
        error = "The purchase destination is outside the writable neighbourhood.";
        return MoveResult::SaveFailed;
    }
    const int price = magic && lot->MagicHouseFlag ? MagicPrice(house) : 0;
    if (price < 0) return MoveResult::Missing;
    // The vacant lot becomes the family's live home. Its cash, ownership and
    // coin charge are only published by the first save of the occupied lot.
    prov->FamilyForHouse.insert_or_assign(int16_t(house), fami);
    fami->HouseNumber = house;
    fami->Budget -= lot->Value;
    fami->NetWorth = lot->Value;
    lot->Family = family;
    for (auto& preview : Families) if (preview.ChunkID == family) {
        preview.House = house;
        preview.Budget = fami->Budget;
        preview.NetWorth = fami->NetWorth;
    }
    _PendingHomePurchase = {house, family, price, false};
    Dirty = true;
    opened = std::move(session);
    return MoveResult::Ok;
}

bool NhoodModel::HasPendingHomePurchase(int house) const {
    return house > 0 && _PendingHomePurchase.House == house;
}

bool NhoodModel::CompleteHomeEntry(int house, std::string& error) {
    auto& purchase = _PendingHomePurchase;
    if (!HasPendingHomePurchase(house) || purchase.Entered) return true;
    auto* prov = Prov();
    auto* family = prov ? prov->GetFamilyForHouse(int16_t(house)) : nullptr;
    if (!family || family->ChunkID != uint16_t(purchase.Family) || family->HouseNumber != house) {
        error = "The new home no longer matches the incoming family.";
        return false;
    }
    if (purchase.MagiCoins > 0) {
        // House setup can run scripts. Charge the first eligible stack of each
        // resident, in family order, after successful arrival.
        struct Wallet { std::vector<InventoryItem>* Live; std::vector<InventoryItem> Paid; };
        std::vector<Wallet> wallets;
        const int balance = prov->GetMagicoinsForFamily(*family);
        int remaining = purchase.MagiCoins;
        for (const auto& stack : prov->FamilyMagiCoinStacks(*family)) {
            auto* inventory = prov->GetInventoryByNID(stack.first);
            wallets.push_back({inventory, *inventory});
            auto& paid = wallets.back().Paid;
            auto item = paid.begin() + stack.second;
            const int amount = std::min(remaining, int(item->Count));
            item->Count -= uint16_t(amount);
            remaining -= amount;
            if (!item->Count) paid.erase(item);
            if (!remaining) break;
        }
        if (remaining) {
            error = "The family no longer has enough Magic Coins to buy this home.";
            return false;
        }
        for (auto& wallet : wallets) wallet.Live->swap(wallet.Paid);
        for (auto& preview : Families) if (preview.ChunkID == purchase.Family)
            preview.MagiCoins = balance - purchase.MagiCoins;
    }
    purchase.Entered = true;
    return true;
}

bool NhoodModel::PrepareSave(std::vector<uint8_t>& bytes, std::string& error) {
    const bool requireInventory = _PendingHomePurchase.MagiCoins > 0;
    if (requireInventory && !_PendingHomePurchase.Entered) {
        error = "The family has not finished moving into its Magic Town home.";
        return false;
    }
    return FSO::Content::TS1::TS1NeighbourhoodWriter::PrepareSave(
        Prov(), UserDir + "/Neighborhood.iff", {}, bytes, &error, requireInventory);
}

bool NhoodModel::PrepareVisitSave(std::vector<uint8_t>& bytes, std::string& error) {
    if (_PendingHomePurchase.House >= 0) {
        error = "The purchased home must be saved with its neighbourhood";
        return false;
    }
    return PrepareSave(bytes, error);
}

void NhoodModel::CompleteHomeSave(int house) {
    if (HasPendingHomePurchase(house)) _PendingHomePurchase = {};
    CompletePreparedSave();
}

void NhoodModel::CompletePreparedSave() {
    if (auto* provider = Prov()) {
        for (const auto& entry : provider->GameState.SavedVisits)
            if (auto* family = provider->GetFamily(entry.first)) family->ClearClassicVisitHouse();
    }
    Dirty = false;
    RefreshFamilies();
}

bool NhoodModel::FamilyAway(int16_t family) const {
    auto prov=Prov(); return prov && prov->FamilyAway(family);
}

bool NhoodModel::ShowTutorialGuide() const {
    const auto* provider = Prov();
    return CurrentArea == Area::Neighbourhood && provider && provider->Neighborhood &&
        provider->Neighborhood->NeighborhoodData[NGBH::TutorialGuideDismissed] == 0;
}

bool NhoodModel::CanResetTutorial() const {
    auto* provider = Prov();
    if (Current < 0 || !provider || !provider->MainResource || provider->UserPath != UserDir ||
        provider->PreparingPersonTemplate || provider->GameState.VisitingHouse != 0 ||
        provider->GetZoning(7) != 0 || _TutorialTemplate.empty() || _PendingHomePurchase.House >= 0 ||
        Dirty)
        return false;
    const auto* occupant = provider->GetFamilyForHouse(7);
    return !occupant || !FamilyAway(int16_t(occupant->ChunkID));
}

bool NhoodModel::ResetTutorial(std::string& error, bool discardChanges, uint32_t restoredResident) {
    auto* provider = Prov();
    if (!CanResetTutorial() || !provider->HasPrivateNeighbourhood()) {
        error = "This neighbourhood cannot reset the tutorial";
        return false;
    }
    try {
        return FSO::Content::TS1::TS1FamilyImport::ResetTutorial(UserDir, _TutorialTemplate, error, discardChanges, restoredResident);
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

bool NhoodModel::Rezone(int house, bool community, std::string& error) {
    using Transaction = FSO::Files::LotRezoneTransaction;
    auto provider = Prov();
    auto lot = Lot(house);
    if (!provider || provider->UserPath != UserDir || !provider->HasPrivateNeighbourhood() ||
        CurrentArea != Area::Neighbourhood || !lot || !lot->Exists ||
        house < 1 || house > 80 || (house >= 21 && house <= 49)) {
        error = "This property cannot be rezoned from this map"; return false;
    }
    // The original does not demolish, evict or save when the chosen type is unchanged.
    if ((provider->GetZoning(int16_t(house)) != 0) == community) return true;
    if (Dirty) {
        error = "Save pending neighbourhood changes before changing zoning"; return false;
    }
    auto family = provider->GetFamilyForHouse(int16_t(house));
    if (family && FamilyAway(int16_t(family->ChunkID))) {
        error = "Return the travelling family home before changing this lot"; return false;
    }
    const int64_t refund = family ? int64_t(family->Budget) + family->NetWorth : 0;
    if (family && (family->NetWorth < 0 || refund < INT32_MIN || refund > INT32_MAX)) {
        error = "The property value cannot be refunded safely"; return false;
    }
    if (!Transaction::Recover(UserDir, error)) return false;
    std::vector<Transaction::Change> changes;
    Transaction::Change change;
    // Either zoning change clears the title and description in the active
    // language. Commit the reset alongside the house and zoning changes.
    const auto relativeDescription = Transaction::LotDescriptionRelative(house);
    const auto language = uint8_t(STR::DefaultLangCode);
    if (!Transaction::Capture(UserDir, house, 4, {}, change, error)) return false;
    if (!PrepareLotDescription(provider->FindUserOrTemplate(relativeDescription), uint16_t(2000 + house),
                               language ? language : 1, {}, {}, false, change.After, error,
                               change.Existed ? &change.Before : nullptr)) return false;
    const bool descriptionChanged = !change.After.empty();
    if (descriptionChanged) changes.push_back(std::move(change));
    if (family) {
        if (!Transaction::Capture(UserDir, house, 1, {}, change, error) ||
            !FSO::Content::TS1::TS1NeighbourhoodWriter::PrepareEviction(
                provider, int16_t(house), change.After, &error)) return false;
        changes.push_back(std::move(change));
    }
    // Pin the writable house preimage before load/render progress callbacks.
    if (!Transaction::Capture(UserDir, house, 2, {}, change, error)) return false;
    std::string log;
    if (!PrepareRezonedLot(house, community, change.After, error, log)) return false;
    changes.push_back(std::move(change));
    if (!PrepareLotZoning(UserDir, house, community, change, error)) return false;
    changes.push_back(std::move(change));
    if(!Transaction::Commit(UserDir,house,changes,error))return false;
    // No progress/render callbacks between durable commit and this mirror update.
    if(family){family->Budget=int32_t(refund);family->NetWorth=0;family->HouseNumber=0;
        provider->GameState.SavedVisits.erase(int16_t(family->ChunkID));
        provider->FamilyForHouse.erase(int16_t(house));}
    provider->ZoningDictionary[int16_t(house)]=community?1:0;
    if (descriptionChanged) RefreshLotDescription(house);
    RefreshFamilies();LoadArea(CurrentArea,&_Positions);
    if(!log.empty())std::printf("%s",log.c_str());
    return true;
}

bool NhoodModel::Evict(int house, bool demolish, std::string& error) {
    using Transaction = FSO::Files::LotRezoneTransaction;
    auto provider = Prov();
    auto lot = Lot(house);
    if (!provider || provider->UserPath != UserDir || !provider->HasPrivateNeighbourhood() ||
        CurrentArea != Area::Neighbourhood || !lot || !lot->Exists ||
        house < 1 || house > 80 || (house >= 21 && house <= 49)) {
        error = "This family cannot be evicted from this map";
        return false;
    }
    auto family = provider->GetFamilyForHouse(int16_t(house));
    if (!family || FamilyAway(int16_t(family->ChunkID)) || Dirty) {
        error = "The neighbourhood is not ready to evict this family";
        return false;
    }
    if (!Transaction::Recover(UserDir, error)) return false;

    // Publish the refund and prepared house together. A failed write leaves
    // both the original property and the original family balance intact.
    Transaction::Change neighbourhood, property;
    if (!Transaction::Capture(UserDir, house, 1, {}, neighbourhood, error) ||
        !Transaction::Capture(UserDir, house, 2, {}, property, error))
        return false;
    if (!FSO::Content::TS1::TS1NeighbourhoodWriter::PrepareEviction(
            provider, int16_t(house), neighbourhood.After, &error))
        return false;
    std::string log;
    const auto prepare = demolish ? PrepareBulldozedLot : PrepareVacatedLot;
    if (!prepare(house, property.After, error, log)) return false;

    // PrepareEviction checked the recorded amount and its int32 range.
    const auto refund = int32_t(int64_t(family->Budget) + family->NetWorth);
    std::vector<Transaction::Change> changes;
    changes.push_back(std::move(neighbourhood));
    changes.push_back(std::move(property));
    if (!Transaction::Commit(UserDir, house, changes, error)) return false;

    family->Budget = refund;
    family->NetWorth = 0;
    family->HouseNumber = 0;
    provider->GameState.SavedVisits.erase(int16_t(family->ChunkID));
    provider->FamilyForHouse.erase(int16_t(house));
    lot->Family = -1;
    RefreshFamilies();
    if (!log.empty()) std::printf("%s", log.c_str());
    return true;
}

bool NhoodModel::DeleteFamily(int16_t family, std::string& error) {
    using Transaction = FSO::Files::LotRezoneTransaction;
    using Writer = FSO::Content::TS1::TS1NeighbourhoodWriter;
    using FSO::Content::TS1::RawIffChunk;
    auto* prov = Prov();
    auto* content = FSO::Content::Content::Get();
    if (!prov || prov->UserPath != UserDir || !prov->HasPrivateNeighbourhood() ||
        !content || !content->WorldObjects || Dirty || _PendingHomePurchase.House >= 0) {
        error = "The neighbourhood is not ready to delete a family.";
        return false;
    }

    Transaction::Change neighbourhood;
    if (!Transaction::Recover(UserDir, error) ||
        !Transaction::Capture(UserDir, 0, 1, {}, neighbourhood, error)) return false;
    std::vector<Writer::RemovedFamilyMember> members;
    if (!Writer::PrepareFamilyDeletion(prov, family, neighbourhood.Before, neighbourhood.After, members, error))
        return false;

    // Stage dependent native snapshots while every old character definition
    // still exists. Classic lots resolve deleted visitors when opened and
    // must not be rewritten by this transaction.
    const auto houses = UserDir + "/Houses";
    bool listed = false;
    const auto files = FSO::Files::ListDirectory(houses, &listed);
    if (!listed) {
        error = "Could not check saved houses before deleting this family.";
        return false;
    }
    struct SavedLot {
        std::string Path;
        int House = 0;
        int16_t Family = 0;
        uint32_t Generation = 0;
    };
    std::vector<SavedLot> snapshots;
    for (const auto& entry : files) {
        const auto name = FSO::Content::WorldContentFiles::Lower(entry.Name);
        if (entry.IsDir || name.size() < 11 || name.compare(0,5,"house") != 0 ||
            name[5] < '0' || name[5] > '9' || name[6] < '0' || name[6] > '9' ||
            name.compare(7,4,".iff") != 0)
            continue;
        const auto suffix = name.substr(11);
        if (suffix == ".new" || suffix == ".bak" || suffix == ".tmp") {
            error = "A house has unfinished save files.";
            return false;
        }
        if (suffix.empty()) {
            const auto house = int(name[5] - '0') * 10 + int(name[6] - '0');
            snapshots.push_back({houses + "/" + entry.Name, house});
        }
    }
    std::vector<uint32_t> memberGuids;
    for (const auto& member : members) memberGuids.push_back(member.GUID);
    for (const auto& visit : prov->GameState.SavedVisits) {
        if (prov->HasSavedHomeReturn(visit.first)) continue;
        if (std::any_of(memberGuids.begin(), memberGuids.end(), [&](uint32_t guid) {
                return guid == visit.second.Caller ||
                    std::find(visit.second.Party.begin(), visit.second.Party.end(), guid) != visit.second.Party.end();
            })) {
            error = "This family is part of a saved trip.";
            return false;
        }
        snapshots.push_back({visit.second.SnapshotPath(UserDir,visit.first), visit.second.House,
                             visit.first, visit.second.Generation});
    }
    std::vector<Transaction::Change> changes;
    for (const auto& lot : snapshots) {
        try {
            const auto snapshot = IffFile::OpenReadOnly(lot.Path);
            if (!snapshot || FSO::Files::SafeFile::HasLeftover(lot.Path)) {
                error = "Could not check a saved lot before deleting this family.";
                return false;
            }
            if (FSO::SimAntics::Engine::Utils::VMTS1InteractionCheckpoint::ReferencesSavedCharacter(
                    *snapshot, memberGuids)) {
                Transaction::Change replacement;
                if (lot.Family > 0) {
                    if (!Transaction::CaptureVisitReplacement(UserDir, lot.Family, lot.Generation, replacement, error))
                        return false;
                } else {
                    if (lot.House <= 0 || lot.Path != UserDir + "/" + Transaction::Relative(2, lot.House)) {
                        error = "A dependent house uses an unexpected save path.";
                        return false;
                    }
                    if (!Transaction::CaptureHouseReplacement(UserDir, lot.House, replacement, error))
                        return false;
                }
                if (!PrepareLotAfterGuestRemoval(lot.Path, lot.House, lot.Family, replacement.Before,
                        neighbourhood.Before, memberGuids, replacement.After, error))
                    return false;
                changes.push_back(std::move(replacement));
            }
        } catch (const std::exception&) {
            error = "Could not check a saved lot before deleting this family.";
            return false;
        }
    }

    auto& world = *content->WorldObjects;
    const auto directory = UserDir + "/Characters";
    const auto filenames = FSO::Content::WorldContentFiles::List(directory);
    std::vector<std::string> paths;
    for (const auto& member : members) {
        char upper[20], lower[20];
        std::snprintf(upper,sizeof upper,"User%05u.iff",member.CharacterNumber);
        std::snprintf(lower,sizeof lower,"user%05u.iff",member.CharacterNumber);
        const bool uppercase = std::find(filenames.begin(), filenames.end(), upper) != filenames.end();
        const bool lowercase = std::find(filenames.begin(), filenames.end(), lower) != filenames.end();
        const auto path = directory + "/" + (lowercase ? lower : upper);
        const auto reference = world.Entries.find(member.GUID);
        if (uppercase == lowercase || reference == world.Entries.end() || !reference->second.Person ||
            reference->second.FileName != path || world.HasShadowedObject(member.GUID)) {
            error = "Could not verify this family owns its character files.";
            return false;
        }
        Transaction::Change character;
        if (!Transaction::CaptureCharacterRemoval(UserDir, unsigned(5+paths.size()), member.CharacterNumber,
                                                   character, error, lowercase))
            return false;
        std::vector<RawIffChunk> chunks;
        if (!FSO::Content::TS1::RawIff::Parse(character.Before, chunks)) {
            error = "A family character file is damaged.";
            return false;
        }
        bool found = false;
        for (const auto& chunk : chunks) {
            if (chunk.Type != "OBJD") continue;
            const auto& bytes = chunk.Data;
            const uint32_t guid = bytes.size() < 32 ? 0 :
                uint32_t(bytes[28]) | uint32_t(bytes[29]) << 8 | uint32_t(bytes[30]) << 16 | uint32_t(bytes[31]) << 24;
            if (bytes.size() < 32 || guid != member.GUID || bytes[18] != uint8_t(OBJDType::Person) || bytes[19] != 0) {
                error = "A family character file contains another object.";
                return false;
            }
            found = true;
        }
        if (!found) {
            error = "The character file does not contain the expected Sim.";
            return false;
        }
        changes.push_back(std::move(character));
        paths.push_back(path);
    }

    using FamilyArchive = FSO::Content::TS1::TS1FamilyImport;
    FamilyArchive::PreparedExport exported;
    if (!FamilyArchive::PrepareFamilyExportRemoval(UserDir,family,neighbourhood.Before,exported,error))
        return false;
    if (exported.Before) {
        Transaction::Change removal{};
        if (!Transaction::CaptureFamilyExportRemoval(UserDir,exported.Filename,removal,error)) return false;
        if (removal.Before!=*exported.Before) {
            error="The family export changed during deletion.";
            return false;
        }
        changes.push_back(std::move(removal));
    }
    changes.push_back(std::move(neighbourhood));
    if (!Transaction::Commit(UserDir, 0, changes, error)) return false;

    // The picker and simulation see the new state only after publication.
    auto* fami = prov->GetFamily(family);
    if (prov->GameState.ActiveFamily == fami) prov->GameState.ActiveFamily = nullptr;
    prov->GameState.FamilySpells.erase(family);
    prov->MainResource->FullRemoveChunk(fami);
    if (auto* names = prov->MainResource->Get<FAMs>(uint16_t(family)))
        prov->MainResource->FullRemoveChunk(names);
    auto& roster = *prov->Neighbors;
    for (const auto& member : members) {
        auto* removed = roster.NeighbourByID.at(member.NeighbourID);
        *removed = Neighbour{};
        removed->Unknown1 = 0;
        roster.NeighbourByID.erase(member.NeighbourID);
        roster.DefaultNeighbourByGUID.erase(member.GUID);
        if (member.SavedSlot >= roster.VacantSavedSlots.size())
            roster.VacantSavedSlots.resize(member.SavedSlot+1);
        roster.VacantSavedSlots[member.SavedSlot] = true;
        if (prov->Neighborhood) {
            auto& inventories = prov->Neighborhood->InventoryByID;
            const auto inventory = inventories.find(member.NeighbourID);
            if (inventory != inventories.end()) inventory->second.clear();
        }
        for (auto& entry : roster.NeighbourByID) {
            auto* survivor = entry.second;
            survivor->Relationships.erase(member.NeighbourID);
            auto& order = survivor->RelationshipOrder;
            order.erase(std::remove(order.begin(), order.end(), member.NeighbourID), order.end());
        }
    }
    world.RemoveObjectsFromFiles(paths);
    auto& registered = prov->CharacterFiles;
    registered.erase(std::remove_if(registered.begin(), registered.end(), [&](const auto& path) {
        return std::find(paths.begin(), paths.end(), path) != paths.end();
    }), registered.end());
    RefreshFamilies();
    return true;
}

bool NhoodModel::RecoverFamilyDeletion(std::string& error) {
    const auto* provider = Prov();
    if (!provider || provider->UserPath != UserDir || !provider->HasPrivateNeighbourhood()) return true;
    return FSO::Files::LotRezoneTransaction::Recover(UserDir, error);
}

void NhoodModel::SetBudget(int16_t family, int budget) {
    auto prov = Prov();
    auto fami = prov ? prov->GetFamily(family) : nullptr;
    if (fami == nullptr || fami->Budget == budget) return;
    // Changing cash does not change the independently cached property value.
    fami->Budget = budget;
    Dirty = true;
    RefreshFamilies();
}

bool NhoodModel::Save(std::string* error) {
    if (_PendingHomePurchase.House >= 0) {
        if (error) *error = "The purchased home must be saved with its neighbourhood";
        return false;
    }
    auto prov = Prov();
    if (prov == nullptr || prov->MainResource == nullptr) { if (error) *error = "no neighbourhood"; return false; }
    std::string path = UserDir + "/Neighborhood.iff";
    // TS1(sims): the complete neighbourhood (neighbour records incl. person data and relationships, NGBH data
    // and inventories, type attributes, families; deleted families' FAMI/FAMs removed) through the single
    // Neighborhood.iff writer, content/TS1NeighbourhoodWriter (every other chunk byte for byte). This used to rewrite
    // only the FAMI chunks, so run-time neighbour state (trips, persistent person data, inventories) was lost.
    std::vector<std::string> log;
    if (!FSO::Content::TS1::TS1NeighbourhoodWriter::Save(prov, path, {}, error, &log)) return false;
    for (auto& l : log) printf("[nhood] %s\n", l.c_str());
    Dirty = false;
    // A card refresh is presentation work after the save has committed.
    try { RefreshFamilies(); }
    catch (const std::exception&) {}
    return true;
}

}}
