#include "simantics/engine/VMTS1Travel.h"
#include "odh/neighborhood_tutorial_arrow.hpp"
/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims front end — see NeighbourhoodScreen.h. TS1(sims).
#include "app/front/NeighbourhoodScreen.h"
#include "common/VitaLotTrace.h"
#include "app/front/LotSave.h"
#include "app/ui/UIGraphics.h"
#include "content/WorldContentFiles.h"
#include "content/TS1FamilyImport.h"
#include "app/front/CASBridge.h"
#include "app/front/FrontEnd.h"
#include "app/front/FrontStrings.h"
#include "app/front/TS1Font.h"
#include "app/front/CompactText.h"
#include "app/front/CompactControlText.h"
#include "app/ui/OriginalTextEncoding.h"
#include "files/LoadProgress.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <tuple>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <charconv>
#include <filesystem>
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "files/SafeFile.h"
#ifndef __3DS__
#include "content/TS1LotLocationFiles.h"
#include "neighborhood_presentation.hpp"
#include "app/ui/OriginalNeighborhoodResources.h"
#include "original_ui_art.hpp"
#include "app/ui/OriginalPresentation.h"
#include "app/ui/OriginalInput.h"
#include "app/ui/OriginalTextBackend.h"
#endif

namespace simapp { namespace front {
namespace {
std::string PersonalFamilyLabel(const FamilyInfo& family) {
    if (family.TextAmbiguous) return "[name unavailable]";
    return original::PersonalToUTF8(family.Name, family.SourceLanguage, family.TextUTF8);
}
std::string InterfaceLabel(const std::string& raw) {
    return original::LegacyToUTF8(raw);
}
namespace fs = std::filesystem;
namespace WCF = FSO::Content::WorldContentFiles;

bool IsPrivateImportDirectory(const std::string& queue, const std::string& saveRoot, const std::string& dataRoot) {
    if (queue.empty() || !FSO::Content::TS1::IsPrivateNeighbourhood(dataRoot, saveRoot, queue))
        return false;
    std::error_code error;
    return fs::symlink_status(queue, error).type() == fs::file_type::directory && !error &&
        fs::symlink_status(fs::path(queue).parent_path(), error).type() == fs::file_type::directory && !error;
}

bool ReadyImportClaim(const fs::path& archive) {
    const auto directory = archive.parent_path();
    const std::string prefix = archive.filename().string() + ".importing";
    const std::string name = directory.filename().string();
    if (name != prefix && (name.compare(0, prefix.size() + 1, prefix + "-") != 0 ||
        name.size() == prefix.size() + 1 || name.find_first_not_of("0123456789", prefix.size() + 1) != std::string::npos))
        return false;
    std::error_code error;
    return fs::symlink_status(directory, error).type() == fs::file_type::directory && !error &&
        fs::symlink_status(directory / ".retry", error).type() == fs::file_type::directory && !error;
}

bool IsQueuedImportPath(const fs::path& path, const fs::path& queue) {
    const auto parent = path.parent_path();
    return parent == queue || (parent.parent_path() == queue && ReadyImportClaim(path));
}

bool IsPrivateImportFile(const std::string& path, const std::string& saveRoot, const std::string& dataRoot,
                         const char* extension) {
    const auto queue = WCF::Find(saveRoot, "UserData/Import");
    if (!IsQueuedImportPath(fs::path(path), fs::path(queue)) ||
        WCF::Lower(fs::path(path).extension().string()) != extension ||
        !IsPrivateImportDirectory(queue, saveRoot, dataRoot)) return false;
    std::error_code error;
    return fs::symlink_status(path, error).type() == fs::file_type::regular && !error;
}

std::vector<std::string> ListPrivateImports(const std::string& queue, const char* extension) {
    auto result = WCF::FilesWithExt(queue, extension, false);
    constexpr const char* claim = ".importing";
    for (const auto& entry : FSO::Files::ListDirectory(queue)) {
        if (!entry.IsDir) continue;
        const size_t suffix = entry.Name.rfind(claim);
        if (suffix == std::string::npos) continue;
        const auto path = fs::path(queue) / entry.Name / entry.Name.substr(0, suffix);
        if (WCF::Lower(path.extension().string()) == extension && ReadyImportClaim(path))
            result.push_back(path.string());
    }
    result.erase(std::remove_if(result.begin(), result.end(), [](const std::string& path) {
        std::error_code error;
        return fs::symlink_status(path, error).type() != fs::file_type::regular || error;
    }), result.end());
    std::sort(result.begin(), result.end());
    return result;
}

}


// Import previews contain explicit user exports only. Installer templates are
// consumed separately from the neighbourhood's Patch queue, never offered as
// user exports simply because their GUIDs are absent from a saved family.
static std::vector<FamilyPicker::ImportEntry> ReadFamilyImportExports(const std::string& userDir,
        const std::string& saveRoot, const std::string& dataRoot, Area area, bool firstOnly = false) {
    namespace WCF = FSO::Content::WorldContentFiles;
    if (area != Area::Neighbourhood && area != Area::MagicTown) return {};
    const bool magic = area == Area::MagicTown;
    const auto* extension = magic ? ".mtf" : ".fam";
    const auto queue = WCF::Find(saveRoot, "UserData/Import");
    std::vector<std::string> files;
    if (IsPrivateImportDirectory(queue, saveRoot, dataRoot)) files = ListPrivateImports(queue, extension);
    if (!magic && queue.empty()) {
        for (const auto& dir : {WCF::Find(userDir, "Export"), WCF::Find(saveRoot, "Export"),
                               WCF::Find(dataRoot, "Export")}) {
            for (auto& f : WCF::FilesWithExt(dir, ".fam", false)) {
                std::error_code error;
                if (!fs::is_regular_file(f, error) || error) continue;
                if (std::find(files.begin(), files.end(), f) == files.end()) files.push_back(std::move(f));
            }
        }
    }
    std::vector<FamilyPicker::ImportEntry> entries;
    for (auto& f : files) {
        FSO::Content::TS1::TS1FamFile fam;
        if (!FSO::Content::TS1::TS1FamilyImport::Read(f, fam)) continue;
        FamilyPicker::ImportEntry e;
        e.Path = f;
        e.Info.ChunkID = fam.FamilyID;
        e.Info.Name = fam.Name.empty() ? WCF::BaseNameNoExt(f) : fam.Name;
        e.Info.Budget = fam.Budget;
        for (auto& m : fam.Members) {
            SimInfo si;
            si.GUID = m.GUID; si.FirstName = m.FirstName.empty() ? m.UserName : m.FirstName; si.Bio = m.Bio;
            if (m.PersonData.size() > 65) si.Female = m.PersonData[65] != 0;   // person data 65: gender
            if (!m.Thumbnail.Data.empty()) UIGraphics::DecodeBMP(m.Thumbnail.Data, si.Face);
            e.Info.Members.push_back(std::move(si));
        }
        entries.push_back(std::move(e));
        if (firstOnly) break;
    }
    return entries;
}

namespace {
using FSO::Content::TS1::TS1FamFile;
using FSO::Content::TS1::TS1FamilyImport;
namespace RawIff = FSO::Content::TS1::RawIff;

const char* CommunityLotExtension(Area area) {
    switch (area) {
    case Area::Neighbourhood: return ".cmt";
    case Area::Downtown: return ".dtl";
    case Area::Vacation: return ".vil";
    case Area::StudioTown: return ".stl";
    case Area::MagicTown: return ".mtl";
    default: return nullptr;
    }
}

std::string EditorLotImportTitle(Area area, bool residential) {
    auto& strings = FrontStrings::Get();
    switch (area) {
    case Area::Downtown: return strings.Get(169, 3, "Import Downtown Lot");
    case Area::Vacation: return strings.Get(170, 3, "Import Vacation Island Lot");
    case Area::StudioTown: return strings.Get(173, 3, "Import Studio Town Lot");
    case Area::MagicTown: return strings.Get(174, 3, "Import Magic Town Lot");
    default: return residential ? strings.Get(172, 0, "Import Residential Lot") :
                                  strings.Get(172, 1, "Import Community Lot");
    }
}

std::vector<std::string> EditorLotImportQueue(Area area, const std::string& saveRoot,
                                                 const std::string& dataRoot) {
    const char* extension = CommunityLotExtension(area);
    if (!extension) return {};
    const auto folder = WCF::Find(saveRoot, "UserData/Import");
    if (!IsPrivateImportDirectory(folder, saveRoot, dataRoot)) return {};
    const auto read = [&](const char* suffix) { return ListPrivateImports(folder, suffix); };
    auto lots = read(extension);
    if (area == Area::Neighbourhood) {
        auto residential = read(".rdt");
        residential.insert(residential.end(), std::make_move_iterator(lots.begin()),
            std::make_move_iterator(lots.end()));
        return residential;
    }
    return lots;
}

bool MissingImportPath(const fs::path& path) {
    std::error_code ec;
    const auto type = fs::symlink_status(path, ec).type();
    return type == fs::file_type::not_found && (!ec || ec == std::errc::no_such_file_or_directory);
}

// Transfer the staged name into a private, exclusively created claim first.
// The claim survives an interruption without putting the import back in the queue.
class ImportArchiveClaim {
public:
    explicit ImportArchiveClaim(const std::string& source) : _Source(source), _Retry(ReadyImportClaim(_Source)) {
        if (_Retry) {
            _Archive = _Source;
            _Directory = _Archive.parent_path();
            _Source = _Directory.parent_path() / _Archive.filename();
        }
    }

    bool Take() {
        std::error_code error;
        if (_Retry) return fs::remove(_Directory / ".retry", error) && !error;
        const auto base = _Source.string() + ".importing";
        _Directory = base;
        for (unsigned attempt = 1; !fs::create_directory(_Directory, error); ++attempt) {
            if (attempt > 100 || (error && error != std::errc::file_exists)) return false;
            _Directory = base + "-" + std::to_string(attempt);
        }
        _Archive = _Directory / _Source.filename();
        FSO::Files::SafeFile::ReleaseHandles(_Source.string());
        fs::rename(_Source, _Archive, error);
        if (!error) return true;
        fs::remove(_Directory, error);
        return false;
    }

    bool Matches(const std::vector<uint8_t>& expected) const {
        std::error_code error;
        if (fs::symlink_status(_Archive, error).type() != fs::file_type::regular || error)
            return false;
        std::vector<uint8_t> bytes;
        return RawIff::ReadFile(_Archive.string(), bytes) && bytes == expected;
    }

    bool Restore() const {
        std::error_code error;
        // Publish without replacing another producer's file. On volumes without
        // hard links, the same queue can show the intact, explicitly retryable claim.
        fs::create_hard_link(_Archive, _Source, error);
        if (error) return fs::create_directory(_Directory / ".retry", error) && !error;
        Discard();
        return true;
    }

    bool Discard() const {
        FSO::Files::SafeFile::ReleaseHandles(_Archive.string());
        std::error_code error;
        if (!fs::remove(_Archive, error) || error) return false;
        return fs::remove(_Directory, error) && !error;
    }

private:
    fs::path _Source, _Directory, _Archive;
    bool _Retry;
};

std::string FormatImportText(const std::string& format, const std::string& family, int house) {
    std::string result;
    for (size_t offset = 0; offset < format.size();) {
        if (format.compare(offset, 7, "$family") == 0) {
            result += family;
            offset += 7;
        } else if (format.compare(offset, 4, "$lot") == 0) {
            result += std::to_string(house);
            offset += 4;
        } else {
            result += format[offset++];
        }
    }
    return result;
}

struct QueuedFamilyImport {
    TS1FamFile Family;
    std::vector<uint8_t> Source;
};
}

static const int MAP_W = 800, MAP_H = 600;
static const float BS = 0.4f;   // touch screen scale of the 800x600 screens
// FIX(sims) FB1: the banner at half the original size (was 0.42: 22 px buttons, too small to hit on the console):
// 53x52 frames -> 27x26, the banner art 800x52 -> 320x26 (the map's own 0.4 would make it 21 px tall)
static const float BTN = 0.5f;
static const int BAR_H = 26;

namespace {
struct DestinationFilter {
    uint16_t feature;
    int label;
    const char* fallback;
    const char* englishCaption;
    const char* portugueseCaption;
};
constexpr std::array<DestinationFilter, 7> magicFilters{{
    {0x1000, 12, "Show Amusement Parks", "Amusement", "Parques"},
    {0x0020,  1, "Show Small Animal Shops", "Pet shops", "Animais"},
    {0x0008,  2, "Show Shopping Lots", "Shopping", "Compras"},
    {0x0004,  3, "Show Gardening Shops", "Gardening", "Jardinagem"},
    {0x0002,  4, "Show Food Areas", "Food", "Alimenta\xe7\xe3o"},
    {0x0040,  5, "Show Recreation Areas", "Recreation", "Recrea\xe7\xe3o"},
    {0x0800, 11, "Show Magic Lots", "Magic", "Magia"}
}};
constexpr std::array<DestinationFilter, 7> travelFilters{{
    {0x0010, 0, "Show Dog and Cat Shops", "Dogs and cats", "C\xe3""es e gatos"},
    {0x0020, 1, "Show Small Animal Shops", "Pet shops", "Animais"},
    {0x0008, 2, "Show Shopping Lots", "Shopping", "Compras"},
    {0x0004, 3, "Show Gardening Shops", "Gardening", "Jardinagem"},
    {0x0002, 4, "Show Food Areas", "Dining", "Restaurantes"},
    {0x0040, 5, "Show Recreation Areas", "Recreation", "Recrea\xe7\xe3o"},
    {0x0001, 6, "Show Lodging", "Lodging", "Hospedagem"}
}};
constexpr std::array<DestinationFilter, 9> studioFilters{{
    travelFilters[1], travelFilters[2], travelFilters[3], travelFilters[4], travelFilters[5],
    {0x0080, 7, "Show Spa Locations", "Spa", "Spa"},
    {0x0100, 8, "Show Acting Opportunities", "Acting", "Atua\xe7\xe3o"},
    {0x0200, 9, "Show Fashion Opportunities", "Fashion", "Moda"},
    {0x0400, 10, "Show Music Opportunities", "Music", "M\xfasica"}
}};
struct DestinationFilterGroup {
    const DestinationFilter* Options;
    int Count;
    int Initial;
};

DestinationFilterGroup DestinationFilters(Area area) {
    switch (area) {
    case Area::Neighbourhood: return {travelFilters.data(), int(travelFilters.size()), 3};
    case Area::Downtown:
    case Area::Vacation: return {travelFilters.data(), int(travelFilters.size()), 4};
    case Area::StudioTown: return {studioFilters.data(), int(studioFilters.size()), -1};
    case Area::MagicTown: return {magicFilters.data(), int(magicFilters.size()), 6};
    default: return {nullptr, 0, -1};
    }
}

constexpr size_t firstDestinationFilterTarget = 20;
// The original's destination picker: round 50x52 buttons on a bar whose bumps sit every 50 px, centred on the map.
Rect DestinationFilterBox(int index, int count) {
    return Rect(MAP_W / 2 - count * 25 + 2 + index * 50, 17, 50, 52);
}
// Artwork of a category: its round toolbar button (NghUI) and its map marker (cpanel).
const char* DestinationFilterArt(uint16_t feature, bool marker) {
    switch (feature) {
    case 0x0010: return marker ? "FilterDogCat" : "FilterDogCatBtn";
    case 0x0020: return marker ? "FilterSmallAnimal" : "FilterSmallAnimalBtn";
    case 0x0008: return marker ? "FilterShopping" : "FilterShoppingBtn";
    case 0x0004: return marker ? "FilterGardening" : "FilterGardeningBtn";
    case 0x0002: return marker ? "FilterFood" : "FilterFoodBtn";
    case 0x0040: return marker ? "FilterPark" : "FilterRecreationBtn";
    case 0x0001: return marker ? "FilterLodging" : "FilterLodgingBtn";
    case 0x0080: return marker ? "FilterSpa" : "FilterSpaBtn";
    case 0x0100: return marker ? "FilterMovie" : "FilterMovieBtn";
    case 0x0200: return marker ? "FilterModel" : "FilterModelBtn";
    case 0x0400: return marker ? "FilterMusic" : "FilterMusicBtn";
    case 0x0800: return marker ? "FilterMagic" : "FilterMagicBtn";
    case 0x1000: return marker ? "FilterRides" : "FilterRidesBtn";
    }
    return nullptr;
}
std::string DestinationFilterKey(uint16_t feature, bool marker) {
    const char* leaf = DestinationFilterArt(feature, marker);
    return leaf ? std::string(marker ? "cpanel/" : "NghUI/") + leaf + ".bmp" : std::string();
}
const Rect compactFilterButton(208, 3, 108, 20);
Rect CompactFilterRow(int index) {
    return Rect(16, 29 + index * 21, 288, 19);
}
}
#ifndef __3DS__
struct NeighbourhoodScreen::DesktopPresentation {
    odh_host::PreparedNeighborhoodMap Map;
    odh_host::NeighborhoodMapPresentation View;
    std::map<uint32_t,odh::BitmapImage> Faces, Thumbnails;
    std::vector<FamilyPicker::ImportEntry> Imports;
    bool HasLotImport = false;
    std::unique_ptr<odh_host::OriginalUiArt> Art;
    bool Unleashed = false;
    int SelectedFilter = -1;
    std::tuple<int,int,int,int> Context{-1,-1,0,0};
};
void NeighbourhoodScreen::PrepareDesktopPresentation(){
    _AtlasFrame.reset();
    ++_AtlasGeneration;
    _AtlasWarmPending=true;
    _Original=std::make_shared<DesktopPresentation>();auto& p=*_Original;auto& map=p.Map;
    p.SelectedFilter = DestinationFilters(_Area).Initial;
    auto& M=_FE->Model();
    p.Imports = ReadFamilyImportExports(M.UserDir, _FE->SaveRoot(), _FE->_Cfg.DataRoot, _Area);
    p.HasLotImport = !EditorLotImportQueue(_Area, _FE->SaveRoot(), _FE->_Cfg.DataRoot).empty();
    const unsigned mode=_Area==Area::Neighbourhood?1:_Area==Area::Downtown?2:_Area==Area::Vacation?3:_Area==Area::StudioTown?5:7;
    auto* provider=FSO::Content::Content::Get()->Neighborhood.get();
    if(!provider)throw odh::FormatError("no neighborhood provider for PC map");
    map=original::PrepareNeighborhoodMapResources(M,_FE->_Cfg.DataRoot+"/UIGraphics/UIGraphics.far",mode,
        original::TextLanguage(),*provider);
#if defined(__vita__)
    // The diagnostic marker selects the prepared or legacy hit test in the same VPK.
    if (!FSO::Common::VitaLotTrace::PreparedMapPicking) map.lot_hits.reset();
    p.View.use_house_region = FSO::Common::VitaLotTrace::MapHouseRegion;
    p.View.use_hover_surface = FSO::Common::VitaLotTrace::MapHoverSurface;
    p.View.use_toolbar_surface = FSO::Common::VitaLotTrace::MapToolbarSurface;
#endif
    // This canvas only displays colors. Map layers are already in paint order.
    std::vector<float>().swap(map.frame.depth);
    std::map<int,std::pair<int,int>> points;
    for(const auto& marker:map.markers)points.emplace(marker.location.house,std::make_pair(marker.location.x,marker.location.y));
    M.LoadArea(_Area,&points,false);
    if (_Area == Area::Neighbourhood)
        for (const auto& lot : M.Lots)
            if (lot.Tutorial) map.tutorial_houses.push_back(uint16_t(lot.House));
    p.Unleashed=M.Unleashed();
    for(const auto& family:M.Families){
        odh::FamilyEntry entry{};entry.chunk_id=family.ChunkID;entry.display_name=original::PersonalLabelUTF8(family.Name,family.SourceLanguage,family.TextUTF8,family.TextAmbiguous);
        entry.family.house_number=family.House;entry.family.budget=family.Budget;
        entry.family.value_in_arch=family.NetWorth;entry.family.family_friends=family.Friends;
        for(const auto& member:family.Members){entry.family.member_guids.push_back(member.GUID);
            if(member.Face.Width)p.Faces.emplace(member.GUID,original::Bitmap(member.Face));
            if(member.Thumbnail.Width)p.Thumbnails.emplace(member.GUID,original::Bitmap(member.Thumbnail));}
        map.effective_families.push_back(std::move(entry));
    }
    p.Art=std::make_unique<odh_host::OriginalUiArt>(_FE->_Cfg.DataRoot,std::vector<std::string>{"NghUI/Downtown.bmp","NghUI/Vacation.bmp","NghUI/Studiotown.bmp","NghUI/Magicland.bmp",
        "NghUI/banner_neighborhood.bmp","NghUI/banner_downtown.bmp","NghUI/Exit.bmp","NghUI/MoveIn.bmp",
        "NghUI/Bulldoze.bmp","NghUI/Rezone.bmp","NghUI/Import.bmp","NghUI/Return.bmp","NghUI/Previous.bmp",
        "NghUI/Next.bmp","NghUI/Current.bmp","NghUI/TheSimsLogo.bmp","NghUI/InetBtn.bmp",
        "Downtown/Return.bmp","Downtown/Bulldoze.bmp","Downtown/Import.bmp","VIsland/Import.bmp",
        "Studiotown/Return.bmp","Studiotown/Bulldoze.bmp","Studiotown/import.bmp",
        "Magicland/Return.bmp","Magicland/Bulldoze.bmp","Magicland/Import.bmp","Nbhd/HotSpotPopupBkg.bmp",
        "Nbhd/HotSpotPopupBkgAlpha.bmp","Nbhd/HotspotPopupTiler.TGA","CPanel/People/PeopleTemplate.bmp"},
        [] {
            std::vector<std::string> names{"NghUI/filter_toolbar_Unleashed.bmp","NghUI/filter_toolbar_Studiotown.bmp",
                "CPanel/TutHigh.bmp"};
            for (int i = 0; i < 18; ++i) names.push_back("Studiotown/Nhood_superstar_car" + std::to_string(i) + ".bmp");
            for (int i = 1; i <= 16; ++i) names.push_back("Magicland/Nhood_balloon" + std::to_string(i) + ".bmp");
            for (const char* n : {"Magicland/Nhood_balloon_shadow.tga","Magicland/DScreen_mistA.tga","Magicland/DScreen_mistB.tga","Magicland/DScreen_mistC.tga"}) names.push_back(n);
            for (int i = 1; i <= 3; ++i) names.push_back("Nbhd/ness0" + std::to_string(i) + ".bmp");
            for (const auto* group : {&travelFilters, &magicFilters})
                for (const auto& filter : *group)
                    for (const bool marker : {false, true}) names.push_back(DestinationFilterKey(filter.feature, marker));
            for (const auto& filter : studioFilters)
                for (const bool marker : {false, true}) names.push_back(DestinationFilterKey(filter.feature, marker));
            return names;
        }());
#if defined(__vita__)
    if(FSO::Common::VitaLotTrace::MapPrimeText&&_Mode==Mode::Normal&&!_PickDone){
        const auto start=FSO::Common::VitaLotTrace::Now();
        const auto hoverText=[&](uint16_t house){
            odh_host::NeighborhoodHoverText content;
            if(const auto* lot=M.Lot(house)){
                content.address=original::LegacyToUTF8(lot->Address);
                content.family_summary=LotRollover(*lot,true,false);
            }
            return content;
        };
        const auto portraits=[&](uint32_t guid)->const odh::BitmapImage*{
            auto face=p.Faces.find(guid);return face==p.Faces.end()?nullptr:&face->second;
        };
        const auto knownPortraits=[&](uint32_t guid)->const odh::BitmapImage*{
            const auto miniature=p.Thumbnails.find(guid);
            return miniature==p.Thumbnails.end()?portraits(guid):&miniature->second;
        };
        try{p.View.prepare_popup_text(map,p.Art.get(),original::TextLanguage(),hoverText,portraits,knownPortraits);}
        catch(const std::bad_alloc&){}
        const auto stats=original::GetRetainedTextStats();
        std::printf("[vita-map-prime-text] elapsed_ms=%.3f misses=%llu retained_bytes=%llu overflow=%llu rejected=%llu\n",
            double(FSO::Common::VitaLotTrace::Now()-start)/1000.0,static_cast<unsigned long long>(stats.misses),
            static_cast<unsigned long long>(stats.retainedBytes),static_cast<unsigned long long>(stats.overflow),
            static_cast<unsigned long long>(stats.rejected));
    }
#endif
}
void NeighbourhoodScreen::MaterializeAtlasFrame(Canvas& canvas){
    if(!_AtlasFrame)return;
    const auto& atlas=*_AtlasFrame;
    auto frame=atlas.scene.raster_region({0,0,int(atlas.scene.width),int(atlas.scene.height)});
    std::copy(atlas.toolbar.pixels.begin(),atlas.toolbar.pixels.end(),frame.pixels.begin());
    for(const auto* overlay:{atlas.popup?&*atlas.popup:nullptr,atlas.dialog?&*atlas.dialog:nullptr})if(overlay){
        const auto& popup=*overlay;
        for(int row=0;row<popup.box.height;++row)
            std::copy_n(popup.frame.pixels.data()+std::size_t(row)*popup.box.width,popup.box.width,
                frame.pixels.data()+std::size_t(popup.box.y+row)*frame.width+popup.box.x);
    }
    original::Copy(frame,canvas);
    _AtlasFrame.reset();
}
void NeighbourhoodScreen::FrameDesktop(const AppInput& in,Canvas& top,double dtMs){
#if defined(__vita__)
    namespace trace = FSO::Common::VitaLotTrace;
    if (trace::Enabled) trace::Map.Measured = true;
#endif
    // An action may enter a lot and retain the last map under its native load.
    if(_AtlasFrame&&(!_FE->MapAtlasAllowed||in.Down||in.TouchDown||in.TouchUp||in.MouseRightDown||
        in.DesktopAction!=DesktopCommand::None||in.DesktopAccept||in.DesktopEscape))
        MaterializeAtlasFrame(top);
    _AtlasFrame.reset();
    if(!_Original)PrepareDesktopPresentation();auto owner=_Original;auto& p=*owner;auto& view=p.View;auto& map=p.Map;
    auto& M=_FE->Model();
    const auto filters = DestinationFilters(_Area);
    view.picking_destination = _PickDone && filters.Count > 0;
    view.can_manage=!_PickDone&&std::any_of(M.Lots.begin(),M.Lots.end(),[](const auto& lot){return lot.Exists;});
    view.allow_create_family=!_PickDone;
    view.allow_family_import=!_PickDone&&!p.Imports.empty();
    view.allow_lot_import=!_PickDone&&p.HasLotImport;
    view.previous_available=!_PickDone&&_Area==Area::Neighbourhood;
    view.next_available=!_PickDone&&_Area==Area::Neighbourhood;

    view.show_tutorial_guide = _Mode == Mode::Normal && !_PickDone && M.ShowTutorialGuide();
    view.managing=_Mode==Mode::Evict;
    view.rezoning=_Mode==Mode::Rezone;
    view.can_rezone=!_PickDone&&_Area==Area::Neighbourhood&&p.Unleashed;
    view.community.clear();for(const auto& lot:M.Lots)view.community[lot.House]=lot.Community;
    uint16_t availableFeatures = 0;
    if (view.picking_destination)
        for (const auto& lot : M.Lots)
            if (lot.Community) availableFeatures |= lot.DestinationFeatures;
    const auto controlAt = [&](int x, int y) -> std::optional<size_t> {
        if (view.picking_destination) {
            for (int index = 0; index < filters.Count; ++index) {
                if (!DestinationFilterBox(index, filters.Count).Contains(x,y)) continue;
                if (availableFeatures & filters.Options[index].feature)
                    return firstDestinationFilterTarget + size_t(index);
                return {};
            }
        }
        return view.target_at(map,x,y);
    };
    const bool separateMap = top.Width != MAP_W || top.Height != MAP_H;
    _DesktopMapX = std::max(0, (top.Width - MAP_W) / 2);
    _DesktopMapY = std::max(0, (top.Height - MAP_H) / 2);
    const Rect mapBounds(_DesktopMapX, _DesktopMapY, MAP_W, MAP_H);
    auto input = original::PointerInput(in, mapBounds.X, mapBounds.Y);
    if (!mapBounds.Contains(in.TouchX, in.TouchY)) input.pointer_cancelled = true;
    view.pointer=input.pointer_position;
    if(input.pointer_cancelled||input.pointer_overflow)view.pointer.reset();
    if(Dialog.Open){view.activation.reset();Dialog.Update(in);}
    else if(Picker.Open){view.activation.reset();Picker.Update(in);}
    else {
#if defined(__vita__)
        const auto pickStarted = trace::Enabled ? trace::Now() : 0;
#endif
        int index=-1;
        if (view.pointer && (*view.pointer)[1] >= 52) {
            auto hovered = odh_host::pick_map_lot(map, (*view.pointer)[0], (*view.pointer)[1]);
            if (hovered) for (size_t i=0;i<M.Lots.size();++i) if(M.Lots[i].House==*hovered){index=int(i);break;}
        }
#if defined(__vita__)
        if (trace::Enabled) {
            trace::Map.Pick += trace::Now() - pickStarted;
            trace::Map.HoverChanged |= index != _Sel;
        }
#endif
        if(index!=_Sel){_Sel=index;if(index>=0)Sound("ui_nhood_rollover");}
        auto click=view.activation.click(input,controlAt);
#if defined(__vita__)
        if (trace::Enabled) trace::Map.Selected |= bool(click);
#endif
        if(click){auto target=controlAt((*click)[0],(*click)[1]);
            if(target){
                if(*target>=100){for(size_t i=0;i<M.Lots.size();++i)if(M.Lots[i].House==int(*target-100)){Activate(int(i));break;}}
                else if (*target >= firstDestinationFilterTarget && *target < firstDestinationFilterTarget + size_t(filters.Count)) {
                    p.SelectedFilter = int(*target - firstDestinationFilterTarget);
                    Sound("ui_click");
                }
                else if(*target==8)OnButton("movein");else if(*target==9)OnButton("exit");
                else if(*target==10)OnButton("bulldoze");else if(*target==11)OnButton("prev");else if(*target==12)OnButton("next");
                else if(*target==13)OnButton("import");else if(*target==14)OnButton("credits");else if(*target==15)OnButton("rezone");
                else {unsigned next=unsigned(*target);if(next==1||next==map.mode)OnButton("return");else if(next==2)OnButton("downtown");
                    else if(next==3)OnButton("vacation");else if(next==5)OnButton("studiotown");else if(next==7)OnButton("magictown");}
            }
        }
        const bool categoryPicker = view.picking_destination;
        if ((in.Down & BTN_START) && !(categoryPicker && in.DesktopAction == DesktopCommand::Options))
            OnButton("exit");
        if (in.Down & BTN_B) {
            SetToolMode(Mode::Normal);_MovingFamily=-1;view.activation.reset();
            // These PC inputs leave the authored destination picker open.
            const bool keepPicker = (in.DesktopEscape && (_Area == Area::Vacation || categoryPicker)) ||
                (categoryPicker && in.MouseRightDown);
            if (_PickDone && !keepPicker) FinishPick(-1);
        }
    }
    if(_FE->RequestedLot>=0||_FE->CurrentState()==FrontEnd::State::SubScreen)return;
    // A completed action can replace the entire map. Resolve its owner again.
    if(_Original.get()!=&p){FrameDesktop(AppInput(),top);return;}
    if (Picker.Open || Dialog.Open) view.pointer.reset();
    const auto* moving_family=_Mode==Mode::MoveIn?M.Family(_MovingFamily):nullptr;
    // Rollover includes affordability and remaining funds. Reusing a family id
    // after its budget changes must not reuse the former price explanation.
    auto context=std::make_tuple(int(_Mode),int(_MovingFamily),moving_family?moving_family->Budget:0,
                                 moving_family?moving_family->MagiCoins:0);if(p.Context!=context){view.hover_cache.clear();p.Context=context;}
    view.import_destination = Dialog.Open ? _ImportPreviewHouse : -1;
    if (view.import_destination >= 0) view.pointer.reset();
    view.advance(map,dtMs);
    view.destination_markers.clear();
    std::vector<std::array<int, 2>> pickMarkers;
    if (view.picking_destination && p.SelectedFilter >= 0) {
        const auto feature = filters.Options[p.SelectedFilter].feature;
        for (const auto& lot : M.Lots)
            if (lot.Community && (lot.DestinationFeatures & feature))
                pickMarkers.push_back({lot.CX, lot.CY});
    }
    if(Picker.Open){
        if (separateMap) top.Clear(RGBA(0,0,45));
        Picker.DrawBottom(top);
        RecordDrawnFrame(Dialog.Draw(top));
        return;
    }
#if defined(__vita__)
    const auto drawStarted = trace::Enabled ? trace::Now() : 0;
#endif
    const auto cancel=original::LegacyToUTF8(FrontStrings::Get().Get(152,1,"Cancel"));
    const auto hoverText=[&](uint16_t house){
        odh_host::NeighborhoodHoverText text;
        if (const auto* lot=M.Lot(house)) {
            text.address=original::LegacyToUTF8(lot->Address);
            text.family_summary=LotRollover(*lot,true,view.picking_destination);
        }
        return text;
    };
    const auto portraits=[&](uint32_t guid)->const odh::BitmapImage*{auto it=p.Faces.find(guid);return it==p.Faces.end()?nullptr:&it->second;};
    const auto knownPortraits=[&](uint32_t guid)->const odh::BitmapImage*{
        auto miniature=p.Thumbnails.find(guid);if(miniature!=p.Thumbnails.end())return &miniature->second;
        auto face=p.Faces.find(guid);return face==p.Faces.end()?nullptr:&face->second;
    };
    if(_FE->MapAtlasAllowed&&!separateMap&&_Mode==Mode::Normal&&!_PickDone){
        try {
            if(auto plan=view.scene_plan(map,p.Art.get(),_AtlasWarmPending)){
                auto toolbar=view.scene_toolbar(*plan,map,p.Art.get(),cancel,original::TextLanguage(),M.Current+1);
                auto atlas=std::make_shared<odh_host::NeighborhoodAtlasFrame>(
                    odh_host::NeighborhoodAtlasFrame{_AtlasGeneration,std::move(*plan),std::move(toolbar),{}, {}});
                if(view.scene_popup(*atlas,map,p.Art.get(),original::TextLanguage(),hoverText,portraits,knownPortraits)&&
                   (!Dialog.Open||Dialog.DrawAtlas(*atlas))){
                    _AtlasFrame=std::move(atlas);
                    _AtlasWarmPending=false;
#if defined(__vita__)
                    if(trace::Enabled)trace::Map.Draw+=trace::Now()-drawStarted;
#endif
                    RecordDrawnFrame(Dialog.Open);
                    return;
                }
            }
        }catch(const std::bad_alloc&){} // Keep the software map on constrained devices.
    }
    auto frame=view.draw(map,p.Art.get(),cancel,original::TextLanguage(),M.Current+1,hoverText,portraits,knownPortraits);
    if (separateMap && _DesktopMapCanvas.Width == 0) _DesktopMapCanvas.Resize(MAP_W, MAP_H);
    auto& mapCanvas = separateMap ? _DesktopMapCanvas : top;
    if (view.picking_destination && p.Art) {
        const std::array<uint8_t, 3> key{255, 0, 255};
        // The original frames the map in dark blue: 15 px on each side and at the bottom.
        {
            const int w = int(frame.width), h = int(frame.height);
            const auto paint = [&](int x, int y, uint8_t g, uint8_t b) {
                if (x >= 0 && y >= 0 && x < w && y < h) frame.pixels[std::size_t(y) * w + x] = {0, g, b, 255};
            };
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < 15; ++x) { paint(x, y, uint8_t(10 + y / 40), uint8_t(92 + y / 30)); paint(w - 1 - x, y, uint8_t(26 + y / 40), uint8_t(100 + y / 25)); }
            for (int y = h - 15; y < h; ++y)
                for (int x = 0; x < w; ++x) paint(x, y, uint8_t(y == h - 1 ? 18 : 34), uint8_t(y == h - 1 ? 80 : 122));
        }
        if (const auto* bar = p.Art->find(_Area == Area::StudioTown ? "NghUI/filter_toolbar_Studiotown.bmp"
                                                                      : "NghUI/filter_toolbar_Unleashed.bmp"))
            odh::blit_color_keyed_bitmap(frame, *bar, {0, 0, int(bar->width), int(bar->height)}, std::nullopt, key);
        // Markers of the chosen category stand above their lots: frame 0, or 1 under the pointer.
        if (p.SelectedFilter >= 0)
            if (const auto* mark = p.Art->find(DestinationFilterKey(filters.Options[p.SelectedFilter].feature, true))) {
                const int span = int(mark->width) / 3;
                for (const auto& at : pickMarkers) {
                    const int x = at[0] - span / 2, y = std::max(56, at[1] - 62);
                    const bool hot = view.pointer && !Dialog.Open &&
                        std::abs((*view.pointer)[0] - at[0]) <= span / 3 && (*view.pointer)[1] >= y && (*view.pointer)[1] <= y + 48;
                    odh::blit_color_keyed_bitmap(frame, *mark, {x, y, span, int(mark->height)},
                        odh::UiBitmapRect{(hot ? 1 : 0) * span, 0, span, int(mark->height)}, key);
                }
            }
        for (int index = 0; index < filters.Count; ++index) {
            const auto& filter = filters.Options[index];
            const auto* icon = p.Art->find(DestinationFilterKey(filter.feature, false));
            if (!icon) continue;
            const auto box = DestinationFilterBox(index, filters.Count);
            const bool active = (availableFeatures & filter.feature) != 0;
            const bool hover = !Dialog.Open && view.pointer && box.Contains((*view.pointer)[0], (*view.pointer)[1]);
            const int state = !active ? 3 : p.SelectedFilter == index ? 2 : hover ? 1 : 0;
            const int span = int(icon->width) / 4;
            odh::blit_color_keyed_bitmap(frame, *icon, {box.X, box.Y, span, int(icon->height)},
                odh::UiBitmapRect{state * span, 0, span, int(icon->height)}, key);
        }
    }
#if defined(__vita__)
    const auto copyStarted = trace::Enabled ? trace::Now() : 0;
    if (trace::Enabled) trace::Map.Draw += copyStarted - drawStarted;
#endif
    original::Copy(frame,mapCanvas);
#if defined(__vita__)
    if (trace::Enabled) trace::Map.Copy += trace::Now() - copyStarted;
#endif
    if (view.picking_destination) {
        auto& strings = FrontStrings::Get();
        const auto language = original::TextLanguage();
        std::string hint;
        int hintCenter = 0;
        for (int index = 0; index < filters.Count; ++index) {
            const auto& filter = filters.Options[index];
            const auto box = DestinationFilterBox(index, filters.Count);
            const bool active = (availableFeatures & filter.feature) != 0;
            const auto label = strings.Get(171,filter.label,filter.fallback);
            auto caption = label;
            (void)active; (void)caption;
            if (!Dialog.Open && view.pointer && box.Contains((*view.pointer)[0],(*view.pointer)[1])) {
                hint = label;
                hintCenter = box.X + box.W / 2;
            }
        }
        TextCentered(mapCanvas,TS1Size::S12,Rect(130,0,540,24),Fit(TS1Size::S12,_PickTitle,380),
            RGBA(255,255,255),RGBA(0,0,35,200));
        if (!hint.empty()) {
            constexpr int hintWidth = 300;
            const Rect hintBox(std::clamp(hintCenter - hintWidth / 2, 0, MAP_W - hintWidth), 52, hintWidth, 20);
            TextCentered(mapCanvas, TS1Size::S10, hintBox, Fit(TS1Size::S10, hint, hintWidth - 8),
                RGBA(255,255,255), RGBA(0,0,35,220));
        }
    }
    if (separateMap) {
        top.Clear(RGBA(0,0,45));
        top.Blit(mapCanvas.Px.data(), MAP_W, MAP_H, mapBounds.X, mapBounds.Y, false);
    }
    const bool modalDrawn = Dialog.Draw(top);
    RecordDrawnFrame(modalDrawn);
}
#endif

// ======================================================================= spans (animation overlays)

void NeighbourhoodScreen::Spans::Build(const Canvas& c, int ox, int oy, int w, int h) {
    W = w;
    Start.clear(); Len.clear(); Px.clear();
    for (int y = 0; y < c.Height; y++) {
        int dy = oy + y;
        if (dy < 0 || dy >= h) continue;
        int x = 0;
        while (x < c.Width) {
            while (x < c.Width && (c.Px[(size_t)y * c.Width + x] >> 24) == 0) x++;
            int s = x;
            while (x < c.Width && (c.Px[(size_t)y * c.Width + x] >> 24) != 0 && x - s < 60000) x++;
            if (x > s) {
                int dx0 = std::max(0, ox + s), dx1 = std::min(w, ox + x);
                if (dx1 > dx0) {
                    Start.push_back((uint32_t)(dy * w + dx0));
                    Len.push_back((uint16_t)(dx1 - dx0));
                    for (int k = dx0; k < dx1; k++) Px.push_back(c.Px[(size_t)y * c.Width + (k - ox)]);
                }
            }
        }
    }
}

void NeighbourhoodScreen::Spans::Draw(Canvas& dst, int camX, int camY) const {
    size_t p = 0;
    for (size_t i = 0; i < Start.size(); i++) {
        int y = (int)(Start[i] / (uint32_t)W), x0 = (int)(Start[i] % (uint32_t)W);
        int n = Len[i];
        int dy = y - camY;
        if (dy >= 0 && dy < dst.Height) {
            uint32_t* row = &dst.Px[(size_t)dy * dst.Width];
            for (int k = 0; k < n; k++) {
                int dx = x0 + k - camX;
                if (dx < 0 || dx >= dst.Width) continue;
                uint32_t c = Px[p + k];
                if ((c >> 24) == 255) row[dx] = c; else Canvas::BlendPx(row[dx], c);
            }
        }
        p += n;
    }
}

// ======================================================================= set-up

NeighbourhoodScreen::NeighbourhoodScreen(FrontEnd* fe) : _FE(fe) {}

void NeighbourhoodScreen::Sound(const char* name) { if (_FE->Sound) _FE->Sound(name); }

NeighbourhoodScreen::~NeighbourhoodScreen() { SetToolMode(Mode::Normal); }

void NeighbourhoodScreen::SetToolMode(Mode mode) {
    if(_Mode==mode)return;
    _CompactPressedHouse = -1;
    if(_Mode==Mode::Evict){
        Sound("ui_nhood_bdoze_end");
    }
    _Mode=mode;
    UpdateCompactButtonStates();
    if(mode==Mode::Evict){
        // BdozeStart itself starts track 1551 (GenericLooped); BdozeStop
        // kills that track. A second explicit loop would double its volume.
        Sound("ui_nhood_bdoze");
    }
}


void NeighbourhoodScreen::Enter(Area a) {
    auto& M = _FE->Model();
    _Area = a;
    SetToolMode(Mode::Normal);
    _MovingFamily = -1;
    _Sel = -1;
    _CompactPressedHouse = -1;
    _CompactFilterPressed = -1;
    _ManualCam = false;
    _PopulatePending = true;
#ifndef __3DS__
    if(!_FE->IsDesktop())
#endif
    M.LoadArea(a);
    BuildArt();
    FSO::Files::LoadProgress::Progress("front: neighbourhood map", 0, 0); // ADDED(sims)
    BuildButtons();
    const AreaDef& def = GetAreaDef(a, M.Unleashed());
    if (_FE->Music && !_PickDone) _FE->Music(def.Music);
    // start on the first occupied lot (or the first lot)
    for (size_t i = 0; i < M.Lots.size(); i++) if (M.Lots[i].Family >= 0) { _Sel = (int)i; break; }
    if (_Sel < 0 && !M.Lots.empty()) _Sel = 0;
    if (_Sel >= 0 && !_FE->IsDesktop()) {
        auto& l = M.Lots[(size_t)_Sel];
        _CamX = (float)(l.X + l.Thumb.Width / 2 - 96); _CamY = (float)(l.Y + l.Thumb.Height / 2 - 122);
    }
}

void NeighbourhoodScreen::BuildArt() {
#ifndef __3DS__
    if(_FE->IsDesktop()){
        _Base=Canvas();_MapTop=Canvas();_MapBottom=Canvas();_Over.clear();_AnimTop.clear();_AnimBottom.clear();
        PrepareDesktopPresentation();_HasMap=true;return;
    }
#endif
    auto& ui = ResGraphics::Get();
    auto& M = _FE->Model();
    const AreaDef& def = GetAreaDef(_Area, M.Unleashed());
    _Base = Canvas(); _Over.clear(); _AnimTop.clear(); _AnimBottom.clear();
    _HasMap = ui.Load(def.Background, _Base);
    FSO::Files::LoadProgress::Progress("front: neighbourhood map", 0, 0); // ADDED(sims) progress ticks (save overlay)
    if (!_HasMap || _Base.Width != MAP_W || _Base.Height != MAP_H) {
        // no UIGraphics: a plain lawn so the lots are still there
        _Base.Resize(MAP_W, MAP_H);
        _Base.GradientV(0, 0, MAP_W, MAP_H, RGBA(70, 120, 50), RGBA(40, 90, 40));
    }
    for (auto u : def.Under) {
        Canvas l;
        if (ui.Load(u, l)) _Base.Blit(l.Px.data(), l.Width, l.Height, 0, 0, true);
    }
    // the holes the animation fills (magenta in the map)
    int hx0 = MAP_W, hy0 = MAP_H, hx1 = -1, hy1 = -1;
    for (int y = 0; y < MAP_H; y++) for (int x = 0; x < MAP_W; x++)
        if ((_Base.Px[(size_t)y * MAP_W + x] >> 24) == 0) { hx0 = std::min(hx0, x); hy0 = std::min(hy0, y); hx1 = std::max(hx1, x); hy1 = std::max(hy1, y); }
    bool first = true;
    for (auto a : def.Anim) {
        Canvas f;
        if (!ui.Load(a, f)) continue;
        int ox = 0, oy = 0;
        if ((f.Width != MAP_W || f.Height != MAP_H) && hx1 >= 0) {
            // a smaller frame (Magicland waves 647x362): align its picture with the map's hole
            int fx0 = f.Width, fy0 = f.Height;
            for (int y = 0; y < f.Height; y++) for (int x = 0; x < f.Width; x++)
                if ((f.Px[(size_t)y * f.Width + x] >> 24) != 0) { fx0 = std::min(fx0, x); fy0 = std::min(fy0, y); }
            ox = hx0 - fx0; oy = hy0 - fy0;
        }
        if (first) {
            for (int y = 0; y < f.Height; y++) for (int x = 0; x < f.Width; x++) {
                int dx = ox + x, dy = oy + y;
                if (dx < 0 || dy < 0 || dx >= MAP_W || dy >= MAP_H) continue;
                uint32_t& d = _Base.Px[(size_t)dy * MAP_W + dx];
                if ((d >> 24) == 0) d = f.Px[(size_t)y * f.Width + x];
            }
            first = false;
        }
        Spans t; t.Build(f, ox, oy, MAP_W, MAP_H);
        _AnimTop.push_back(std::move(t));
        Canvas full(MAP_W, MAP_H), sm;
        for (auto& p : full.Px) p = 0;
        for (int y = 0; y < f.Height; y++) for (int x = 0; x < f.Width; x++) {
            int dx = ox + x, dy = oy + y;
            if (dx >= 0 && dy >= 0 && dx < MAP_W && dy < MAP_H) full.Px[(size_t)dy * MAP_W + dx] = f.Px[(size_t)y * f.Width + x];
        }
        Resample(full, sm, 320, 240);
        Spans b; b.Build(sm, 0, 0, 320, 240);
        _AnimBottom.push_back(std::move(b));
        FSO::Files::LoadProgress::Progress("front: neighbourhood map", 0, 0); // ADDED(sims)
    }
    for (auto& p : _Base.Px) if ((p >> 24) == 0) p = RGBA(24, 48, 96); // any hole left: deep water
    FSO::Files::LoadProgress::Progress("front: neighbourhood map", 0, 0); // ADDED(sims)
    for (auto o : def.Over) {
        Canvas l;
        if (ui.Load(o, l)) _Over.push_back(std::move(l));
    }
    FSO::Files::LoadProgress::Progress("front: neighbourhood map", 0, 0); // ADDED(sims)
    _AnimMs = def.AnimMs > 0 ? def.AnimMs : 250;
    // banner, popup
    _Banner = Canvas();
    {   // FIX(sims) FB1: banner art stretched to the touch screen's width at the buttons' height
        Canvas full;
        if (ui.Load(_Area == Area::Neighbourhood || _Area == Area::MagicTown ? "kNghBarBkg" : "kDTBarBkg", full)) Resample(full, _Banner, 320, BAR_H);
    }
    _Popup = Canvas();
    Canvas alpha;
    if (ui.Load("kHotspotPopupBkg", _Popup, false) && ui.Load("kHotspotPopupAlphaBkg", alpha, false) && alpha.Width == _Popup.Width && alpha.Height == _Popup.Height) {
        for (size_t i = 0; i < _Popup.Px.size(); i++) {
            uint32_t a = alpha.Px[i] & 255;
            _Popup.Px[i] = (_Popup.Px[i] & 0x00FFFFFFu) | (std::min<uint32_t>(_FE->IsDesktop()?255:235, a) << 24);
        }
    }
    _PopupPortraitFrame = Canvas();
    if (_FE->IsDesktop()) {
        Canvas strip;
        if (ui.Load("CPanel/People/PeopleTemplate.bmp", strip) && strip.Width >= 180)
            Crop(strip, _PopupPortraitFrame, 0, 0, 45, 45);
    }
    _CurrentBtn = Canvas();
    ui.LoadScaled("kNghCurrent", 0.62f, _CurrentBtn); // FIX(sims) FB1: 23x30 -> 14x19, fits the 26 px banner
    Composite();
}

void NeighbourhoodScreen::Composite() {
    auto& M = _FE->Model();
#ifndef __3DS__
    if(_FE->IsDesktop()){PrepareDesktopPresentation();return;}
#endif
    _OpenHouse = -1; // FIX(sims) FB1: lots reloaded
    _MapTop = _Base;
    for (auto& l : M.Lots) if (l.Thumb.Width > 0) _MapTop.Blit(l.Thumb.Px.data(), l.Thumb.Width, l.Thumb.Height, l.X, l.Y, true);
    for (auto& o : _Over) _MapTop.Blit(o.Px.data(), o.Width, o.Height, 0, 0, true);
    if (const char* dump = getenv("SIM3DS_MAPDUMP")) { // FIX(sims) FB1: host check of the lot placement (800x600 PPM)
        std::string fn = std::string(dump) + "/map_" + std::to_string(M.Current + 1) + "_" + std::to_string((int)_Area) + ".ppm";
        if (FILE* f = fopen(fn.c_str(), "wb")) {
            fprintf(f, "P6 %d %d 255\n", _MapTop.Width, _MapTop.Height);
            for (auto p : _MapTop.Px) { unsigned char rgb[3] = { (unsigned char)(p & 255), (unsigned char)((p >> 8) & 255), (unsigned char)((p >> 16) & 255) }; fwrite(rgb, 1, 3, f); }
            fclose(f);
        }
    }
    Resample(_MapTop, _MapBottom, 320, 240);
}

void NeighbourhoodScreen::RefreshLots() {
    auto& M = _FE->Model();
    int house = SelectedHouse();
    _CompactPressedHouse = -1;
#ifndef __3DS__
    if(!_FE->IsDesktop())
#endif
    M.LoadArea(_Area);
    Composite();
    RefreshCompactImportAvailability();
    _Sel = -1;
    for (size_t i = 0; i < M.Lots.size(); i++) if (M.Lots[i].House == house) _Sel = (int)i;
}

void NeighbourhoodScreen::BeginPick(Area a, const std::string& title, std::function<void(int)> done) {
    _PickDone = done;
    _PickTitle = title;
    _CompactDestinationFilter = DestinationFilters(a).Initial;
    _CompactFiltersOpen = false;
    Enter(a);
    if (a == Area::StudioTown && _FE->Music) _FE->Music("StudioPicker");
    // start on the first lot that can be visited
    auto& M = _FE->Model();
    for (size_t i = 0; i < M.Lots.size(); i++) if (M.Lots[i].Community) { _Sel = (int)i; break; }
    // FIX(sims) QA3: the title is already the mode line (top left); the tooltip banner repeated it.
}

void NeighbourhoodScreen::FinishPick(int house) {
    auto cb = _PickDone;
    _PickDone = nullptr;
    _PickTitle.clear();
    _CompactFiltersOpen = false;
    _CompactPressedHouse = -1;
    _CompactFilterPressed = -1;
    BuildButtons();
    if (cb) cb(house);
}

void NeighbourhoodScreen::BuildButtons() {
    auto& ui = ResGraphics::Get();
    auto& M = _FE->Model();
    auto& T = FrontStrings::Get();
    _Buttons.clear();
    auto add = [&](const std::string& id, const char* art, int x, const std::string& tip, int states = 4) -> UIButton& {
        UIButton b;
        b.Id = id;
        b.Load(ui, art, _FE->IsDesktop() ? 1.0f : BTN, states);
        b.X = x; b.Y = 0;
        if (_FE->IsDesktop()) {
            // Authored 800x600 PC toolbar: logo, neighbourhood selector, family,
            // eviction/import, expansion destinations, quit. Never a touch-screen strip.
            static const std::map<std::string,int> positions = {
                {"credits",0},{"prev",108},{"next",148},{"movein",205},
                {"bulldoze",256},{"import",307},{"downtown",358},
                {"vacation",460},{"studiotown",409},{"magictown",511},
                {"exit",562},{"return",748}};
            auto at = positions.find(id);
            if (at != positions.end()) b.X = at->second;
        }
        b.PadY = 3; // FIX(sims) FB1: a little below the banner still hits
        b.Tooltip = tip;
        if (b.Texture.Width == 0) { b.Texture.Resize(26 * states, 26); for (auto& p : b.Texture.Px) p = RGBA(40, 70, 150); }
        _Buttons.push_back(std::move(b));
        return _Buttons.back();
    };
    if (_PickDone) {
        // lot selection from a lot (taxi / phone): only the way back
        const AreaDef& def = GetAreaDef(_Area, M.Unleashed());
        add("return", def.ReturnButton ? def.ReturnButton : "NghUI/Return.bmp", 4, T.Get(152, 1, "Cancel"));
        return;
    }
    if (_Area == Area::Neighbourhood) {
        // FIX(sims) FB1: layout for the 0.5 banner (logo 35, buttons 27, Previous / Next 13 + the number 14 between)
        add("credits", "kNghSimsLogoEn", 1, T.Get(151, 8, "Credits"), 1);
        add("movein", "kNghMoveIn", 38, T.Get(151, 0, "Select or Create Family"));
        add("bulldoze", "kNghBulldoze", 65, T.Get(151, M.Unleashed() ? 10 : 1, "Evict or Bulldoze"));
        add("import", "kNghImport", 92, T.Get(151, 6, "Import Family")); // TS1(sims): OpenImport (.FAM)
        struct Tr { Area A; const char* Id; const char* Art; int Tip, Fail; };
        static const Tr tr[] = { { Area::Downtown, "downtown", "kNghExitToDowntown", 7, 0 }, { Area::Vacation, "vacation", "kNghExitToVacation", 9, 1 },
                                 { Area::StudioTown, "studiotown", "kNghExitToStudiotown", 11, 3 }, { Area::MagicTown, "magictown", "kNghExitToMagicland", 12, 4 } };
        int x = 122;
        for (auto& t : tr) {
            bool ok = M.AreaAvailable(t.A);
            auto& b = add(t.Id, t.Art, x, ok ? T.Get(151, t.Tip, "") : T.Get(225, t.Fail, "Please purchase the expansion pack"));
            b.Disabled = !ok;
            x += 27;
        }
        add("prev", "kNghPrevious", 233, T.Get(151, 4, "Switch To Previous Neighborhood")).PadX = 5;
        add("next", "kNghNext", 263, T.Get(151, 5, "Switch To Next Neighborhood")).PadX = 5;
        add("exit", "kNghExit", 293, T.Get(151, 2, "Quit"));
        if (!_FE->IsDesktop() && M.Unleashed())
            add("rezone", "NghUI/Rezone.bmp", 293, T.Get(250, 0, "Rezone Lot")).Y = BAR_H + 2;
    } else {
        int tips = _Area == Area::Downtown ? 169 : _Area == Area::Vacation ? 170 : _Area == Area::StudioTown ? 173 : 174;
        const AreaDef& def = GetAreaDef(_Area, M.Unleashed());
        add("credits", _Area == Area::Downtown ? "kDowntownCredits" : _Area == Area::StudioTown ? "kStudiotownCredits" : "kNghSimsLogoEn", 1, T.Get(tips, 2, "Credits"), 1);
        add("return", def.ReturnButton, 38, T.Get(tips, 0, "Return to Neighborhood View"));
        add("bulldoze", _Area == Area::Downtown ? "kDowntownBulldoze" : _Area == Area::StudioTown ? "kStudiotownBulldoze" : "kNghBulldoze", 65, T.Get(tips, 4, "Bulldoze Lot"));
        add("import", _Area == Area::Downtown ? "kDowntownImport" : _Area == Area::Vacation ? "kVacationImport" : _Area == Area::StudioTown ? "kStudiotownImport" : "kMagictownImport",
            92, T.Get(tips, 3, "Import Lot"));
        if (_Area == Area::MagicTown) add("movein", "kNghMoveIn", 119, T.Get(174, 5, "Select or Create Family"));
        add("exit", "kNghExit", 293, T.Get(151, 2, "Quit"));
    }
    RefreshCompactImportAvailability();
}

void NeighbourhoodScreen::RefreshCompactImportAvailability() {
    if (_FE->IsDesktop() || _PickDone) return;
    const auto& save = _FE->SaveRoot();
    const auto& data = _FE->_Cfg.DataRoot;
    const auto& user = _FE->Model().UserDir;
    _CompactImportAvailable = !EditorLotImportQueue(_Area, save, data).empty() ||
        !ReadFamilyImportExports(user, save, data, _Area, true).empty();
    UpdateCompactButtonStates();
}

void NeighbourhoodScreen::UpdateCompactButtonStates() {
    if (_FE->IsDesktop() || _PickDone) return;
    const bool managing = _Mode == Mode::Evict;
    const bool rezoning = _Mode == Mode::Rezone;
    const auto& model = _FE->Model();
    const bool canManage = std::any_of(model.Lots.begin(), model.Lots.end(), [](const auto& lot) { return lot.Exists; });
    for (auto& button : _Buttons) {
        const auto& id = button.Id;
        if (id == "bulldoze") button.Disabled = rezoning || !canManage;
        else if (id == "rezone") button.Disabled = managing;
        else if (managing || rezoning) button.Disabled = true;
        else if (id == "import") button.Disabled = !_CompactImportAvailable;
        else if (id == "downtown") button.Disabled = !model.AreaAvailable(Area::Downtown);
        else if (id == "vacation") button.Disabled = !model.AreaAvailable(Area::Vacation);
        else if (id == "studiotown") button.Disabled = !model.AreaAvailable(Area::StudioTown);
        else if (id == "magictown") button.Disabled = !model.AreaAvailable(Area::MagicTown);
        else button.Disabled = false;
    }
}

// ======================================================================= helpers

int NeighbourhoodScreen::SelectedHouse() const {
    auto& M = _FE->Model();
    return (_Sel >= 0 && _Sel < (int)M.Lots.size()) ? M.Lots[(size_t)_Sel].House : -1;
}

void NeighbourhoodScreen::SelectHouse(int house) {
    auto& M = _FE->Model();
    for (size_t i = 0; i < M.Lots.size(); i++) if (M.Lots[i].House == house) {
        _Sel = (int)i;
        _ManualCam = false;
        _CompactPressedHouse = -1;
    }
}

int NeighbourhoodScreen::LotAtBottom(int x, int y) const {
    auto& M = _FE->Model();
    int mx = (int)(x / BS), my = (int)(y / BS);
    const auto opaqueAt = [](const LotInfo& lot, int mapX, int mapY) {
        const int x = mapX - lot.X;
        const int y = mapY - lot.Y;
        return x >= 0 && y >= 0 && x < lot.Thumb.Width && y < lot.Thumb.Height &&
               (lot.Thumb.Px[size_t(y) * lot.Thumb.Width + x] >> 24) > 0;
    };
    // A pixel under the finger wins over the touch margin. Inside the
    // margin, compare distances before breaking ties by draw order.
    int nearby = -1;
    constexpr int margin = 3;
    int nearbyDistance = 2 * margin * margin + 1;
    for (int i = int(M.Lots.size()) - 1; i >= 0; --i) {
        const auto& lot = M.Lots[size_t(i)];
        if (opaqueAt(lot, mx, my)) return i;
        for (int dy = -margin; dy <= margin; dy += margin) {
            for (int dx = -margin; dx <= margin; dx += margin) {
                const int distance = dx * dx + dy * dy;
                if (distance && distance < nearbyDistance && opaqueAt(lot, mx + dx, my + dy)) {
                    nearby = i;
                    nearbyDistance = distance;
                }
            }
        }
    }
    if (nearby >= 0) return nearby;
    // the closest lot centre within 14 touch pixels (small or hidden pictures)
    int best = -1, bestD = 14 * 14;
    for (int i = 0; i < (int)M.Lots.size(); i++) {
        auto& l = M.Lots[(size_t)i];
        int cx = (int)((l.X + std::max(20, l.Thumb.Width) / 2) * BS), cy = (int)((l.Y + std::max(12, l.Thumb.Height) / 2) * BS);
        int d = (cx - x) * (cx - x) + (cy - y) * (cy - y);
        if (d < bestD) { bestD = d; best = i; }
    }
    return best;
}

void NeighbourhoodScreen::EnterLot(int house) {
    Sound("ui_nhood_click");
    // As in the original, opening a lot on the neighbourhood map (a house or a community lot) also fills Hot Date's
    // townies and Vacation's tourists first, behind their dialogs over this map, and only then loads the lot. Lots
    // opened from Studio Town or Magic Town's own map load directly.
    if (_Area == Area::Neighbourhood) PopulateBeforeDowntown();
    _FE->RequestedLot = house;
    _FE->Log += "enter lot " + std::to_string(house) + "\n";
}

void NeighbourhoodScreen::OpenPicker(int target) {
    auto& T = FrontStrings::Get();
    Picker.Desktop=_FE->IsDesktop();
    Picker.Show(&_FE->Model(), target);
    Picker.OnCancel = [this]() { Picker.Close(); SetToolMode(Mode::Normal); };
    Picker.OnMoveIn = [this](int16_t fam) {
        int target = Picker.TargetLot;
        Picker.Close();
        if (target >= 0) { TryMoveIn(fam, target); return; }
        SetToolMode(Mode::MoveIn);
        _MovingFamily = fam;
        auto f = _FE->Model().Family(fam);
        Tip(f ? Format(InterfaceTextUTF8("Move In: %s", "Mudar família: %s"),
                    { Format(FrontStrings::Get().GetUTF8(134, 0, "The %s Family"), { PersonalFamilyLabel(*f) }) })
              : InterfaceTextUTF8("Move In", "Mudar família"));
    };
    Picker.OnCreate = [this, target]() {
        // "Create New Family": the Create-A-Sim screen (src/app/cas, see CASBridge.h)
        Picker.Close();
        auto& M = _FE->Model();
        _FE->ShowSubScreen(MakeCASScreen(_FE->_Cfg.DataRoot, M.UserDir, M.Current), [this, target]() {
            // CAS saved the new family into Neighborhood.iff (+ its User*.iff): re-open the neighbourhood
            std::string err;
            _FE->Model().Switch(_FE->Model().Current, _FE->_Setup, err);
            RefreshLots();
            if (_FE->Music) _FE->Music(GetAreaDef(_Area, _FE->Model().Unleashed()).Music);
            OpenPicker(target);
        });
    };
    Picker.OnDelete = [this, &T](int16_t fam) {
        auto f = _FE->Model().Family(fam);
        if (!f) return;
        std::string name = PersonalFamilyLabel(*f);
        Dialog.Show(InterfaceLabel(T.Get(128, 6, "Delete Family?")), Format(InterfaceLabel(T.Get(128, 7, "Are you sure you want to delete the \"%s\" family?")), { name }),
                    { T.Get(152, 2, "Yes"), T.Get(152, 3, "No") }, [this, fam](int r) {
            if (r != 0) return;
            std::string error;
            auto& model = _FE->Model();
            const bool deleted = model.DeleteFamily(fam, error);
            std::string recovery;
            if (!model.RecoverFamilyDeletion(recovery)) {
                _FE->Log += "family deletion recovery pending: " + recovery + "\n";
                _FE->Error = "The family save needs recovery. Quit and reopen this neighborhood. " + recovery;
                _FE->_State = FrontEnd::State::Error;
                return;
            }
            if (deleted) {
                _FE->Log += "deleted family\n";
                return;
            }
            _FE->Log += "family deletion failed: " + error + "\n";
            auto& strings = FrontStrings::Get();
            Dialog.Show(strings.Get(132,18,"Error!"), error, {strings.Get(152,0,"OK")}, nullptr);
        });
    };
}

// Player archives in the map's import inbox are distinct from installer defaults.
void NeighbourhoodScreen::OpenImport() {
    auto& M = _FE->Model();
    const bool queued = IsPrivateImportDirectory(WCF::Find(_FE->SaveRoot(), "UserData/Import"),
        _FE->SaveRoot(), _FE->_Cfg.DataRoot);
    auto entries = ReadFamilyImportExports(M.UserDir, _FE->SaveRoot(), _FE->_Cfg.DataRoot, _Area);
    if (queued) {
        _ImportQueue.clear();
        _MagicFamilyPlaced = false;
        for (auto& entry : entries) _ImportQueue.push_back({std::move(entry.Path), true});
        for (auto& path : EditorLotImportQueue(_Area, _FE->SaveRoot(), _FE->_Cfg.DataRoot))
            _ImportQueue.push_back({std::move(path), false});
        AdvanceImportQueue();
        return;
    }
    Picker.Desktop=_FE->IsDesktop();
    Picker.ShowImport(&M, std::move(entries));
    Picker.OnCancel = [this]() { Picker.Close(); SetToolMode(Mode::Normal); };
    Picker.OnImport = [this](const std::string& path) {
        auto& T = FrontStrings::Get();
        FSO::Content::TS1::TS1FamFile fam;
        std::string err;
        Picker.Close();
        if (!FSO::Content::TS1::TS1FamilyImport::Read(path, fam, &err)) { Dialog.Show(T.Get(131, 10, "Error"), err, { T.Get(152, 0, "OK") }, nullptr); return; }
        FSO::Content::TS1::TS1FamilyImport::Options opts;
        opts.MoveIntoHouse = false; // The manual export browser stages families for move-in.
        opts.WriteHouse = false;
        auto r = FSO::Content::TS1::TS1FamilyImport::Import(_FE->Model().UserDir, fam, opts);
        if (!r.Ok) { Dialog.Show(T.Get(131, 10, "Error"), r.Error, { T.Get(152, 0, "OK") }, nullptr); return; }
        _FE->Log += "imported family " + fam.Name + "\n";
        Sound("ui_nhood_click");
        std::string e2;
        _FE->Model().Switch(_FE->Model().Current, _FE->_Setup, e2); // re-read Neighborhood.iff + the new characters
        RefreshLots();
        OpenPicker(-1); // the family bin, with the imported family
    };
}

void NeighbourhoodScreen::AdvanceImportQueue() {
    if (_ImportQueue.empty()) {
        RefreshCompactImportAvailability();
        return;
    }
    auto entry = std::move(_ImportQueue.front());
    _ImportQueue.pop_front();
    if (entry.Family) {
        ConfirmQueuedFamilyImport(entry.Path);
    } else if (_MagicFamilyPlaced) {
        // Once a Magic Town family takes a house, the DVD finishes the
        // household pass and leaves its staged community lots for a later click.
        _ImportQueue.clear();
    } else {
        ConfirmQueuedEditorLotImport(entry.Path);
    }
}

void NeighbourhoodScreen::ConfirmQueuedEditorLotImport(const std::string& path) {
    auto& model = _FE->Model();
    auto& strings = FrontStrings::Get();
    const auto showError = [this](const std::string& message) {
        auto& text = FrontStrings::Get();
        _FE->Log += "lot import: " + message + "\n";
        Dialog.Show(text.Get(131, 10, "Error"), message, {text.Get(152, 0, "OK")}, [this](int) { AdvanceImportQueue(); });
    };
    const bool residential = _Area == Area::Neighbourhood &&
        WCF::Lower(fs::path(path).extension().string()) == ".rdt";
    const auto* extension = residential ? ".rdt" : CommunityLotExtension(_Area);
    const auto sourceLocal = [this, path, area = _Area, extension] {
        return extension && _Area == area &&
            IsPrivateImportFile(path, _FE->SaveRoot(), _FE->_Cfg.DataRoot, extension);
    };
    auto archive = std::make_shared<std::vector<uint8_t>>();
    std::vector<FSO::Content::TS1::RawIffChunk> chunks;
    if (!sourceLocal() || !RawIff::ReadFile(path, *archive) ||
        !FSO::Files::SafeFile::HouseIffValidator()(*archive) || !RawIff::Parse(*archive, chunks)) {
        showError("Could not read the staged lot.");
        return;
    }
    const auto* metadata = RawIff::Find(chunks, "STR#", 2000);
    // The DVD exporter writes three null-terminated STR# format -3 rows.
    const bool editorFormat = metadata && metadata->Data.size() >= 4 &&
        metadata->Data[0] == 0xfd && metadata->Data[1] == 0xff &&
        metadata->Data[2] == 3 && metadata->Data[3] == 0;
    const auto rows = editorFormat ? RawIff::ReadSTRValues(metadata->Data) : std::vector<std::string>{};
    int house = 0;
    if (rows.size() == 3) {
        const auto end = rows[2].data() + rows[2].size();
        const auto parsed = std::from_chars(rows[2].data(), end, house);
        if (parsed.ec != std::errc() || parsed.ptr != end) house = 0;
    }
    const bool canPlace = model.CanImportEditorLot(house, residential);
    const std::array<std::string, 2> details = rows.size() == 3 ?
        std::array<std::string, 2>{rows[0], rows[1]} : std::array<std::string, 2>{};
    _ImportPreviewHouse = canPlace ? house : -1;
    auto description = InterfaceLabel(details[0]);
    if (!details[1].empty()) {
        if (!description.empty()) description += "\n\n";
        description += InterfaceLabel(details[1]);
    }
    if (!canPlace) {
        if (!description.empty()) description += "\n\n";
        description += InterfaceLabel(InterfaceText(
            "The lot in this archive is unavailable on this map.",
            "O lote deste arquivo não está disponível neste mapa."));
    }
    std::vector<std::string> buttons;
    if (canPlace) buttons.push_back(strings.Get(143, 6, "Yes"));
    buttons.push_back(strings.Get(143, 7, "No"));
    buttons.push_back(strings.Get(144, 4, "Delete"));
    const int cancel = canPlace ? 1 : 0;
    const auto apply = [this, path, archive, sourceLocal, showError, house, residential, details,
            neighborhood = model.Current, userDir = model.UserDir](bool deleting) {
        if (!sourceLocal()) {
            showError("The staged archive changed. Open Import again.");
            return;
        }
        auto& current = _FE->Model();
        if (!deleting && (current.UserDir != userDir || current.Current != neighborhood ||
                         !current.CanImportEditorLot(house, residential))) {
            showError("The destination lot changed. Open Import again.");
            return;
        }
        ImportArchiveClaim claim(path);
        if (!claim.Take()) {
            showError("Could not claim the staged lot.");
            return;
        }
        if (!claim.Matches(*archive)) {
            showError(claim.Restore() ? "The archive changed." :
                "The archive changed and remains in its claim folder.");
            RefreshLots();
            return;
        }
        if (!deleting) {
            std::string error;
            const auto recoveryError = [&](const std::string& reason) {
                _FE->Error = "Quit and reopen this neighborhood to recover the lot save. " + reason;
                _FE->Log += _FE->Error + "\n";
                _FE->_State = FrontEnd::State::Error;
                _ImportQueue.clear();
            };
            try {
                if (!current.ImportEditorLot(house, residential, details, *archive, error)) {
                    const auto journal = userDir + "/.odh-rezone-journal";
                    if (!MissingImportPath(journal) || FSO::Files::SafeFile::HasLeftover(journal)) {
                        recoveryError(error + " The archive remains in its claim folder.");
                        return;
                    }
                    showError(error + (claim.Restore() ? "" : " The archive remains in its claim folder."));
                    RefreshLots();
                    return;
                }
            } catch (const std::exception& failure) {
                recoveryError(std::string(failure.what()) + " The archive remains in its claim folder.");
                return;
            }
            if (!current.Switch(neighborhood, _FE->_Setup, error)) {
                recoveryError(error + " The lot was saved and the archive remains in its claim folder.");
                return;
            }
            _FE->Log += "imported editor lot " + std::to_string(house) + "\n";
            Sound("ui_nhood_click");
        }
        const bool removed = claim.Discard();
        RefreshLots();
        if (removed) AdvanceImportQueue();
        else showError("The archive claim still needs cleanup.");
    };
    Dialog.Show(EditorLotImportTitle(_Area, residential),
        description.empty() ? WCF::BaseNameNoExt(path) : description, buttons,
        [this, apply, cancel](int answer) {
        _ImportPreviewHouse = -1;
        if (answer == cancel) {
            AdvanceImportQueue();
            return;
        }
        if (answer == cancel + 1) {
            auto& text = FrontStrings::Get();
            Dialog.Show(text.Get(154, 17, "Delete this archive?"),
                InterfaceText("Remove this lot from the import folder?",
                              "Remover este lote da pasta de importação?"),
                {text.Get(152, 2, "Yes"), text.Get(152, 3, "No")},
                [this, apply](int confirm) {
                    if (confirm == 0) apply(true);
                    else AdvanceImportQueue();
                }, 1);
            return;
        }
        apply(false);
    }, cancel);
    const auto* picture = RawIff::Find(chunks, "BMP_", 512);
    if (!picture) picture = RawIff::Find(chunks, "BMP_", 513);
    if (picture) {
#ifndef __3DS__
        if (_FE->IsDesktop()) {
            try {
                Dialog.SetIllustration(odh::read_bmp(odh::View(picture->Data.data(), picture->Data.size()),
                    {}, odh::BmpExtentPolicy::iff_container));
            } catch (const odh::FormatError&) {
                // A missing or unsupported preview does not change the lot data.
            }
            return;
        }
#endif
        Canvas preview;
        if (DecodeImage(picture->Data, preview, false))
            Dialog.SetCompactIllustration(std::move(preview));
    }
}

void NeighbourhoodScreen::ConfirmQueuedFamilyImport(const std::string& path) {
    auto& model = _FE->Model();
    auto& strings = FrontStrings::Get();
    const auto showError = [this](const std::string& message) {
        auto& text = FrontStrings::Get();
        _FE->Log += "family import: " + message + "\n";
        Dialog.Show(text.Get(154, 19, "Family import failed"), message,
            {text.Get(152, 0, "OK")}, [this](int) { AdvanceImportQueue(); });
    };
    auto incoming = std::make_shared<QueuedFamilyImport>();
    const auto area = _Area;
    const auto* extension = area == Area::MagicTown ? ".mtf" : ".fam";
    std::string error;
    if (!IsPrivateImportFile(path, _FE->SaveRoot(), _FE->_Cfg.DataRoot, extension) ||
        !RawIff::ReadFile(path, incoming->Source) ||
        !TS1FamilyImport::ReadBytes(path, incoming->Source, incoming->Family, &error)) {
        showError(error.empty() ? "Could not read the staged family." : error);
        return;
    }

    const auto* lot = model.Lot(incoming->Family.HouseNumber);
    const bool canPlace = lot && lot->House > 0 && !lot->Community && !incoming->Family.HouseChunks.empty();
    const int house = canPlace ? lot->House : 0;
    const int occupant = canPlace ? lot->Family : -1;
    const auto* resident = occupant >= 0 ? model.Family(int16_t(occupant)) : nullptr;
    if (occupant >= 0 && (!resident || model.FamilyAway(int16_t(occupant)))) {
        showError(InterfaceLabel(strings.Get(131, 16, "The household is currently away.")));
        return;
    }

    const auto sourceLocal = [this, path, area, extension] {
        return _Area == area && IsPrivateImportFile(path, _FE->SaveRoot(), _FE->_Cfg.DataRoot, extension);
    };
    const auto recoveryError = [this](const std::string& message) {
        _FE->Log += "family import needs recovery: " + message + "\n";
        _FE->Error = "Quit and reopen this neighborhood to recover the family save. " + message;
        _FE->_State = FrontEnd::State::Error;
        _ImportQueue.clear();
    };
    const auto name = incoming->Family.Name.empty() ? WCF::BaseNameNoExt(path) : incoming->Family.Name;
    const auto intro = FormatImportText(InterfaceLabel(strings.Get(143, 0, "Import the $family household?")),
        InterfaceLabel(name), house);
    std::string destination = InterfaceLabel(strings.Get(143, 1, "The household will appear in the family list."));
    if (resident)
        destination = FormatImportText(InterfaceLabel(strings.Get(143, 2,
            "Replace the $family household in lot $lot? Its members will move to the family list.")),
            PersonalFamilyLabel(*resident), house);
    else if (canPlace)
        destination = FormatImportText(InterfaceLabel(strings.Get(143, lot->Exists && !lot->EmptyLot ? 4 : 3,
            "The household will move to lot $lot.")), {}, house);
    _ImportPreviewHouse = canPlace ? house : -1;
    Dialog.Show(strings.Get(143, 8, "Import Family"), intro + "\n\n" + destination,
        {strings.Get(143, 6, "Yes"), strings.Get(143, 7, "No"), strings.Get(144, 4, "Delete")},
        [this, path, incoming, sourceLocal, showError, recoveryError, house, occupant, neighborhood = model.Current,
            userDir = model.UserDir](int answer) {
        _ImportPreviewHouse = -1;
        if (answer == 1) {
            AdvanceImportQueue();
            return;
        }
        auto& text = FrontStrings::Get();
        if (answer == 2) {
            Dialog.Show(text.Get(154, 17, "Delete this archive?"),
                text.Get(154, 18, "Remove the selected family file from the import folder?"),
                {text.Get(152, 2, "Yes"), text.Get(152, 3, "No")},
                [this, path, incoming, sourceLocal, showError](int confirm) {
                    if (confirm != 0) {
                        AdvanceImportQueue();
                        return;
                    }
                    if (!sourceLocal()) {
                        showError("The staged archive changed. Open Import Family again.");
                        return;
                    }
                    ImportArchiveClaim claim(path);
                    if (!claim.Take()) {
                        showError("Could not claim the staged family archive for deletion.");
                        return;
                    }
                    if (!claim.Matches(incoming->Source)) {
                        showError(claim.Restore() ? "The archive changed before deletion." :
                            "The archive changed before deletion and remains in its claim folder.");
                    } else if (!claim.Discard()) {
                        showError("Could not finish removing the staged archive.");
                    }
                    RefreshLots();
                    if (!Dialog.Open) AdvanceImportQueue();
                }, 1);
            return;
        }

        auto& current = _FE->Model();
        const auto* target = house ? current.Lot(house) : nullptr;
        if (!sourceLocal() || current.UserDir != userDir || current.Current != neighborhood ||
            (house && (!target || target->Community || target->Family != occupant))) {
            showError("The archive or destination changed. Open Import Family again.");
            return;
        }

        ImportArchiveClaim claim(path);
        if (!claim.Take()) {
            showError("Could not claim the archive for import. Check for an interrupted import.");
            return;
        }
        if (!claim.Matches(incoming->Source)) {
            showError(claim.Restore() ? "The archive changed before import." :
                "The archive changed before import and remains in its claim folder.");
            RefreshLots();
            return;
        }

        TS1FamilyImport::Result result;
        try {
            result = TS1FamilyImport::ImportToHouse(userDir, incoming->Family, house, occupant);
        } catch (const std::exception& exception) {
            recoveryError(std::string("The archive remains in its claim folder. ") + exception.what());
            return;
        }
        if (!result.Ok) {
            const auto journal = userDir + "/.odh-rezone-journal";
            if (!MissingImportPath(journal) || FSO::Files::SafeFile::HasLeftover(journal)) {
                recoveryError(result.Error + " The archive remains in its claim folder.");
                return;
            }
            const bool restored = claim.Restore();
            showError(result.Error + (restored ? "" : " The archive remains in its claim folder."));
            RefreshLots();
            return;
        }

        const bool removed = claim.Discard();
        _FE->Log += "imported family " + incoming->Family.Name + "\n";
        Sound("ui_nhood_click");
        std::string reloadError;
        if (!current.Switch(neighborhood, _FE->_Setup, reloadError)) {
            recoveryError(reloadError.empty() ? "The family was saved, but reloading it failed." : reloadError);
            return;
        }
        if (_Area == Area::MagicTown && house > 0) _MagicFamilyPlaced = true;
        RefreshLots();
        if (removed) AdvanceImportQueue();
        else showError("The family was saved. The import claim still needs cleanup.");
    }, 1);
}
void NeighbourhoodScreen::TryMoveIn(int16_t fam, int house) {
    auto& M = _FE->Model();
    auto& T = FrontStrings::Get();
    auto lot = M.Lot(house);
    if (!lot) return;
    auto r = M.CanMoveIn(fam, house);
    // FIX(sims) FB1: every move-in attempt in log.txt (neighbourhood folder, family, lot, result) for hardware reports
    FSO::Files::LoadProgress::Step("front: move in family " + std::to_string(fam) + " -> house " + std::to_string(house) + " in " + M.UserDir + ": result " + std::to_string((int)r));
    std::vector<std::string> ok = { T.Get(152, 0, "OK") };
    switch (r) {
        case NhoodModel::MoveResult::Occupied: Dialog.Show(T.Get(132, 14, "House Occupied"), T.Get(132, 15, "This house is occupied by another family."), ok, nullptr); return;
        case NhoodModel::MoveResult::Community:
            if (house >= 90) Dialog.Show(T.Get(132, 22, "Magic Town Lot"), T.Get(132, 23, "You cannot move a family into the lots in Calamity Forest."), ok, nullptr);
            else Dialog.Show(T.Get(132, 12, "Community Lot"), T.Get(132, 13, "You cannot move a family into a community lot."), ok, nullptr);
            return;
        case NhoodModel::MoveResult::NotEnoughMagiCoins:
        case NhoodModel::MoveResult::CantAfford: Sound("ui_nhood_error"); Dialog.Show(T.Get(132, 2, "Sorry"), T.Get(132, 3, "You can't afford it."), ok, nullptr); return;
        case NhoodModel::MoveResult::Missing: Dialog.Show(T.Get(132, 18, "Error!"), T.Get(132, 19, "Could not move in!"), ok, nullptr); return;
        default: break;
    }
    bool emptyLot = house >= 90 && house <= 92 ? lot->MagicHouseFlag == 0 : lot->EmptyLot;
    Dialog.Show(T.Get(132, emptyLot ? 6 : 0, "Purchase House?"), T.Get(132, emptyLot ? 7 : 1, "Are you sure you want to buy this house?"),
                { T.Get(152, 2, "Yes"), T.Get(152, 3, "No") }, [this, fam, house](int res) {
        auto& M = _FE->Model();
        std::string reason;
        auto result = M.PurchaseForEntry(fam, house, res == 0, _FE->PurchasedSession, reason);
        if (result == NhoodModel::MoveResult::Cancelled) return;
        if (result != NhoodModel::MoveResult::Ok) {
            auto& strings = FrontStrings::Get();
#ifndef __3DS__
            if (_Original) _Original->View.hover_cache.clear();
#endif
            _FE->Log += "move-in failed: " + (reason.empty() ? _FE->Error : reason) + "\n";
            Dialog.Show(strings.Get(132,18,"Error!"), strings.Get(132,19,"Could not move in!"),
                        {strings.Get(152,0,"OK")}, nullptr);
            return;
        }
        _FE->RequestedLot = house; // The live lot receives the new owner and balance.
        Sound("ui_buy_place");
        SetToolMode(Mode::Normal); _MovingFamily = -1;
        if (M.HasPendingHomePurchase(house)) SelectHouse(house);
        _FE->Log += "moved in to " + std::to_string(house) + "\n";
        EnterLot(house); // the game goes straight into the new home
    });
}

void NeighbourhoodScreen::TryEvict(int house) {
    auto& M = _FE->Model();
    auto& T = FrontStrings::Get();
    auto lot = M.Lot(house);
    if (!lot) return;
    std::vector<std::string> ok = { T.Get(152, 0, "OK") };
    if (lot->Family >= 0) {
        if(M.FamilyAway((int16_t)lot->Family)) {
            Dialog.Show(T.Get(131,17,"Not So Fast!"),T.Get(131,16,"This family is currently on vacation. Strict laws forbid evictions of Sims while they are away from home."),ok,nullptr);
            return;
        }
        const auto family = lot->Family;
        auto f = M.Family(family);
        if (!f) return;
        const auto worth = int64_t(f->Budget) + f->NetWorth;
        if (worth < INT32_MIN || worth > INT32_MAX) return;
        const auto evict = [this, house, family](bool demolish) {
            auto& model = _FE->Model();
            const auto* current = model.Lot(house);
            if (!current || current->Family != family) return;
            std::string error;
            if (!model.Evict(house, demolish, error)) {
                _FE->Log += std::string(demolish ? "evict and bulldoze" : "evict") +
                    " failed for lot " + std::to_string(house) + ": " + error + "\n";
                auto& strings = FrontStrings::Get();
                Dialog.Show(strings.Get(131, 10, "Error"), error,
                            {strings.Get(152, 0, "OK")}, nullptr);
                return;
            }
            Sound("ui_nhood_bdoze_evict");
            RefreshLots();
            _FE->Log += "evicted " + std::to_string(house) + "\n";
        };
        const bool built = !lot->EmptyLot;
        Dialog.Show(InterfaceLabel(T.Get(131, 2, "Evict Family?")),
                    Format(InterfaceLabel(T.Get(131, 3, "The %s family has net worth of %s.  Do you want to evict them?")),
                           {PersonalFamilyLabel(*f), InterfaceLabel(Simoleons(int(worth)))}),
                    {T.Get(152, 2, "Yes"), T.Get(152, 3, "No")}, [this, evict, built](int answer) {
            if (answer != 0) return;
            if (!built) {
                evict(false);
                return;
            }
            auto& strings = FrontStrings::Get();
            Dialog.Show(InterfaceLabel(strings.Get(131, 0, "Bulldoze House?")),
                        InterfaceLabel(strings.Get(131, 1, "Do you want to bulldoze this house?")),
                        {strings.Get(152, 2, "Yes"), strings.Get(152, 3, "No")},
                        [evict](int choice) { if (choice == 0 || choice == 1) evict(choice == 0); });
        });
    } else if (!lot->EmptyLot) {
        Dialog.Show(T.Get(131, 0, "Bulldoze House?"), T.Get(131, 1, "Do you want to bulldoze this house?"), { T.Get(152, 2, "Yes"), T.Get(152, 3, "No") }, [this, &T, house](int r) {
            if (r != 0) return;
            // TS1(sims): front::BulldozeLot (src/app/front/LotSave.h)
            std::string err, lg;
            if (front::BulldozeLot(house, err, lg)) {
                Sound("ui_nhood_bdoze_evict");
                _FE->Log += lg;
                RefreshLots();
            } else {
                _FE->Log += "bulldoze failed for lot " + std::to_string(house) + ": " + err + "\n";
                Dialog.Show(T.Get(131, 10, "Error"), err, { T.Get(152, 0, "OK") }, nullptr);
            }
        });
    } else {
        Dialog.Show(T.Get(131, 4, "Nothing to Bulldoze"), T.Get(131, 5, "There is nothing here to bulldoze."), ok, nullptr);
    }
}

void NeighbourhoodScreen::TryRezone(int house) {
    auto& M=_FE->Model();auto& T=FrontStrings::Get();
    auto* lot=M.Lot(house);
    if(_PickDone||_Area!=Area::Neighbourhood||!M.Unleashed()||!lot||!lot->Exists)return;
    const bool previous=lot->Community;const int16_t family=lot->Family;
    Dialog.ShowChoice(InterfaceLabel(T.Get(250,0)),
        Format(InterfaceLabel(T.Get(250,1)),{InterfaceLabel(T.Get(251,previous?1:0))}),
        {InterfaceLabel(T.Get(251,0)),InterfaceLabel(T.Get(251,1))},
        {T.Get(152,0,"OK"),T.Get(152,1,"Cancel")},
        [this,house,previous,family](int result,int choice){
            if(result!=0||choice<0||choice>1||bool(choice)==previous)return;
            auto& M=_FE->Model();auto& T=FrontStrings::Get();auto* lot=M.Lot(house);
            if(!lot||lot->Community!=previous||lot->Family!=family)return;
            const bool community=choice!=0;
            const auto commit=[this,house,previous,family,community](){
                auto& M=_FE->Model();auto& T=FrontStrings::Get();auto* current=M.Lot(house);
                // No stale prompt may evict a different family or zone a changed lot.
                if(!current||current->Community!=previous||current->Family!=family)return;
                std::string error;
                if(!M.Rezone(house,community,error)){
                    Dialog.Show(T.Get(131,10,"Error"),error,{T.Get(152,0,"OK")},nullptr);return;
                }
                RefreshLots();SelectHouse(house);
                _FE->Log+="rezoned "+std::to_string(house)+"\n";
            };
            const auto demolition=[this,commit](){
                auto& T=FrontStrings::Get();
                Dialog.Show(InterfaceLabel(T.Get(131,8)),InterfaceLabel(T.Get(131,9)),
                    {T.Get(152,2,"Yes"),T.Get(152,3,"No")},
                    [commit](int result){if(result==0)commit();});
            };
            if(family>=0){
                if(M.FamilyAway(family)){
                    Dialog.Show(T.Get(131,17),T.Get(131,16),{T.Get(152,0,"OK")},nullptr);return;
                }
                const auto* f=M.Family(family);if(!f)return;
                const auto total=std::int64_t(f->Budget)+f->NetWorth;
                if(total<-2147483648LL||total>2147483647LL)return;
                Dialog.Show(InterfaceLabel(T.Get(131,6)),
                    Format(InterfaceLabel(T.Get(131,7)),{PersonalFamilyLabel(*f),InterfaceLabel(Simoleons(int(total)))}),
                    {T.Get(152,2,"Yes"),T.Get(152,3,"No")},
                    [demolition](int result){if(result==0)demolition();});
            }else demolition();
        });
}

void NeighbourhoodScreen::Activate(int idx) {
    auto& M = _FE->Model();
    if (idx < 0 || idx >= (int)M.Lots.size()) return;
    auto& lot = M.Lots[(size_t)idx];
    if (_PickDone) {
        auto& T = FrontStrings::Get();
        if (lot.Community) { Sound("ui_nhood_click"); FinishPick(lot.House); }
        else if (_Area == Area::Neighbourhood) {
            Dialog.Show(T.Get(260, 0, "Unable to Visit Lot"),
                        T.Get(260, 1, "Only community lots can be visited. Choose another destination."),
                        {T.Get(152, 0, "OK")}, nullptr);
        }
        else Dialog.Show(lot.Name.empty() ? lot.Address : lot.Name, T.Get(134, 20, "x\nx\nThis is a Residential lot. You cannot visit here.").substr(T.Get(134, 20, "x\nx\nThis is a Residential lot. You cannot visit here.").rfind('\n') + 1),
                         { T.Get(152, 0, "OK") }, nullptr);
        return;
    }
    if (_Mode == Mode::Rezone) { TryRezone(lot.House); return; }
    if (_Mode == Mode::Evict) { TryEvict(lot.House); return; }
    if (_Mode == Mode::MoveIn && _MovingFamily >= 0) { TryMoveIn(_MovingFamily, lot.House); return; }
    if (_Area == Area::MagicTown && !lot.Community && lot.Family < 0) {
        auto& strings = FrontStrings::Get();
        Dialog.Show(strings.Get(133, 0, "No one lives here!"),
                    strings.Get(133, 1, "You must pick a family and move them in first."),
                    {strings.Get(152, 0, "OK")}, nullptr);
        Canvas strip;
        if (ResGraphics::Get().Load("NghUI/MoveIn.bmp", strip) && strip.Width >= 4 && strip.Width % 4 == 0) {
            Canvas icon;
            Crop(strip, icon, 0, 0, strip.Width / 4, strip.Height);
#ifndef __3DS__
            if (_FE->IsDesktop()) Dialog.SetIllustration(original::Bitmap(icon));
            else
#endif
            Dialog.SetCompactIllustration(std::move(icon));
        }
        return;
    }
    EnterLot(lot.House);
}

void NeighbourhoodScreen::GoToNeighbourhood(int n) {
    std::string err;
    auto& M = _FE->Model();
    if (!M.Switch(n, _FE->_Setup, err)) {
        if (M.BrokenIndex == n) { OfferRestore(n); return; } // FIX(sims) SAVE
        Dialog.Show("Error", err, { "OK" }, nullptr);
        return;
    }
    const bool saved = _FE->SaveSettings();
    Enter(Area::Neighbourhood);
    if (!saved) {
        auto& text = FrontStrings::Get();
        Dialog.Show(text.Get(131, 10, "Error"),
            InterfaceText("Could not remember this neighborhood.", "Não foi possível guardar esta vizinhança."),
            {text.Get(152, 0, "OK")}, nullptr);
    }
    _FE->Log += "neighbourhood " + std::to_string(n + 1) + "\n";
}

// FIX(sims) SAVE: the user's v6 card: Neighborhood.iff of UserData was gone after a save; switching to it said
// "Could not open ...", left the provider unloaded (every neighbourhood looked empty) and the "empty neighbourhood:
// create a new one?" path could not help (the folder's setup marker was there). Now: the reason, and a restore of only
// that neighbourhood from the original game.
void NeighbourhoodScreen::OfferRestore(int n) {
    auto& T = FrontStrings::Get();
    const auto label = InterfaceText("Neighborhood", "Vizinhança");
    const auto name = T.Get(145, 1, label.c_str()) + " " + std::to_string(n + 1);
    const auto file = UserDataSetup::FolderName(n) + "/Neighborhood.iff";
    _FE->Log += "broken neighbourhood " + std::to_string(n + 1) + "\n";
    if (!_FE->_Setup.CanRestore(n)) {
        Dialog.Show(name, Format(InterfaceText(
            "The save file for this neighborhood (%s) is missing or damaged. The original game files for this neighborhood could not be found.",
            "O arquivo salvo desta vizinhança (%s) está ausente ou danificado. Os arquivos originais desta vizinhança não foram encontrados."), {file}),
            {T.Get(152, 0, "OK")}, nullptr);
        return;
    }
    const auto no = InterfaceText("No", "Não");
    Dialog.Show(name, Format(InterfaceText(
        "The save file for this neighborhood (%s) is missing or damaged, and no backup was found.\n\nRestore this neighborhood from the original game? This restores its families and houses to their initial state.",
        "O arquivo salvo desta vizinhança (%s) está ausente ou danificado, e nenhuma cópia de segurança foi encontrada.\n\nDeseja restaurar esta vizinhança a partir do jogo original? As famílias e casas desta vizinhança voltarão ao estado inicial."), {file}),
        {InterfaceText("Restore", "Restaurar"), T.Get(152, 3, no.c_str())}, [this, n, name](int r) {
        if (r != 0) return;
        std::string err;
        FSO::Files::LoadProgress::Step("front: restoring " + UserDataSetup::FolderName(n) + " from the install");
        if (!_FE->_Setup.RestoreFromInstall(n, &err)) {
            Dialog.Show(name, Format(InterfaceText("Could not restore the neighborhood. %s",
                "Não foi possível restaurar a vizinhança. %s"), {err}), {FrontStrings::Get().Get(152, 0, "OK")}, nullptr);
            return;
        }
        GoToNeighbourhood(n);
    });
}

void NeighbourhoodScreen::SwitchNeighbourhood(int dir) {
    auto& T = FrontStrings::Get();
    auto& M = _FE->Model();
    int n = M.Current + dir;
    if (n < 0) n = UserDataSetup::MaxNeighbourhoods - 1;
    if (n >= UserDataSetup::MaxNeighbourhoods) n = 0;
    auto avail = _FE->_Setup.Available();
    bool exists = std::find(avail.begin(), avail.end(), n) != avail.end();
    if (exists) { GoToNeighbourhood(n); return; }
    auto broken = _FE->_Setup.Broken(); // FIX(sims) SAVE: set up, but its Neighborhood.iff is gone
    if (std::find(broken.begin(), broken.end(), n) != broken.end()) { OfferRestore(n); return; }
    if (!_FE->_Setup.HasTemplates()) {
        Tip(InterfaceTextUTF8("No other neighborhoods.", "Não há outras vizinhanças."));
        return;
    }
    // TS1(sims) wording: the game silently created UserDataN from TemplateUserData
    Dialog.Show(T.Get(145, 1, "Neighborhood") + " " + std::to_string(n + 1),
                InterfaceText("This neighborhood is empty. Create a new neighborhood here?",
                              "Esta vizinhança está vazia. Criar uma nova vizinhança aqui?"),
                { T.Get(152, 2, "Yes"), T.Get(152, 3, "No") }, [this, n](int r) {
        if (r != 0) return;
        _FE->_Setup.PlanNew(n);
        while (_FE->_Setup.Step(1u << 30)) {}
        GoToNeighbourhood(n);
    });
}

std::string NeighbourhoodScreen::DesktopCursorPath() const {
    if(Dialog.Open || Picker.Open)return "Shared/cursors/Arrow.cur";
    if(_Mode==Mode::Rezone)return "Shared/cursors/Rezone.cur";
    return _Mode==Mode::Evict?"Shared/cursors/BULLDOZE.cur":"Shared/cursors/Arrow.cur";
}

void NeighbourhoodScreen::OnButton(const std::string& id, bool quitShortcut) {
    if (!_FE->IsDesktop() && !quitShortcut && std::none_of(_Buttons.begin(), _Buttons.end(), [&](const UIButton& button) {
            return button.Id == id && button.Visible && !button.Disabled;
        })) return;
    auto& T = FrontStrings::Get();
    if(id=="rezone"){
        if(_PickDone||_Area!=Area::Neighbourhood||!_FE->Model().Unleashed())return;
        Sound("ui_click");SetToolMode(_Mode==Mode::Rezone?Mode::Normal:Mode::Rezone);return;
    }
    if(id=="bulldoze"){
        if(!_FE->IsDesktop())Sound("ui_click");
        SetToolMode(_Mode==Mode::Evict?Mode::Normal:Mode::Evict);return;
    }
    // Another banner action leaves the tool before navigating/replacing UI.
    if (_Mode == Mode::Rezone || _Mode == Mode::Evict)
        SetToolMode(Mode::Normal);
    Sound("ui_click");
    if (id == "credits") { _FE->ShowSubScreen(MakeCreditsScreen()); return; }
    if (id == "movein") { SetToolMode(Mode::Normal); OpenPicker(-1); return; }
    if (id == "import") {
        SetToolMode(Mode::Normal); OpenImport(); return;
    }
    if (id == "downtown") { PopulateBeforeDowntown(); Enter(Area::Downtown); return; }
    if (id == "vacation") { Enter(Area::Vacation); return; }
    if (id == "studiotown") { Enter(Area::StudioTown); return; }
    if (id == "magictown") { Enter(Area::MagicTown); return; }
    if (_PickDone && (id == "return" || id == "exit")) { FinishPick(-1); return; }
    if (id == "return") { Enter(Area::Neighbourhood); return; }
    if (id == "prev") { SwitchNeighbourhood(-1); return; }
    if (id == "next") { SwitchNeighbourhood(+1); return; }
    if (id == "exit") {
        const auto title = T.Get(153, 1, "Quit?");
        const auto message = T.Get(153, 2, "Are you sure you want to quit?");
        const auto respond = [this](int r) {
            if (r == 0) { _FE->SaveSettings(); _FE->QuitRequested = true; }
        };
        if (_FE->IsDesktop())
            Dialog.ShowConfirmation(title, message, { T.Get(152, 0, "OK"), T.Get(152, 1, "Cancel") }, respond);
        else
            Dialog.Show(title, message, { T.Get(152, 2, "Yes"), T.Get(152, 3, "No") }, respond);
        return;
    }
}

// ======================================================================= frame

void NeighbourhoodScreen::RecordDrawnFrame(bool modalDrawn) {
    _DrawnFrame.scene = FramePresentation::Scene::Map;
    _DrawnFrame.area = static_cast<int>(_Area);
    _DrawnFrame.modal = modalDrawn;
    _DrawnFrame.family_picker = Picker.Open;
    _DrawnFrame.destination_picker = Picking();
}

bool NeighbourhoodScreen::CompactDestinationInput(const AppInput& input) {
    if (!_PickDone) return false;
    const auto filters = DestinationFilters(_Area);
    if (filters.Count == 0) return false;
    constexpr int launcher = -2;
    if (input.PointerCancelled) {
        const bool captured = _CompactFiltersOpen || _CompactFilterPressed != -1;
        _CompactFilterPressed = -1;
        return captured;
    }
    if (!_CompactFiltersOpen) {
        const bool hit = compactFilterButton.Contains(input.TouchX, input.TouchY);
        if (input.TouchDown) _CompactFilterPressed = hit ? launcher : -1;
        const bool captured = _CompactFilterPressed == launcher;
        if ((input.Down & BTN_X) || (captured && input.TouchUp && hit)) {
            _CompactFilterPressed = -1;
            _CompactFilterCursor = std::max(0, _CompactDestinationFilter);
            _CompactFiltersOpen = true;
            return true;
        }
        if (input.TouchUp) _CompactFilterPressed = -1;
        return captured;
    }
    if (input.Down & (BTN_B | BTN_X)) {
        _CompactFiltersOpen = false;
        _CompactFilterPressed = -1;
        return true;
    }
    if (input.Down & BTN_UP) _CompactFilterCursor = std::max(0, _CompactFilterCursor - 1);
    if (input.Down & BTN_DOWN) _CompactFilterCursor = std::min(filters.Count - 1, _CompactFilterCursor + 1);
    int picked = input.Down & BTN_A ? _CompactFilterCursor : -1;
    if (input.TouchDown || input.TouchUp) {
        int hit = -1;
        for (int i = 0; i < filters.Count; ++i) {
            if (CompactFilterRow(i).Contains(input.TouchX, input.TouchY)) { hit = i; break; }
        }
        if (input.TouchDown) _CompactFilterPressed = hit;
        if (input.TouchUp) {
            if (hit >= 0 && hit == _CompactFilterPressed) picked = hit;
            _CompactFilterPressed = -1;
        }
    }
    if (picked >= 0) {
        const auto feature = filters.Options[picked].feature;
        const auto& lots = _FE->Model().Lots;
        if (std::any_of(lots.begin(), lots.end(), [feature](const auto& lot) {
                return lot.Community && (lot.DestinationFeatures & feature);
            })) {
            _CompactDestinationFilter = picked;
            _CompactFiltersOpen = false;
            _CompactFilterPressed = -1;
            Sound("ui_click");
        }
    }
    return true;
}

void NeighbourhoodScreen::DrawCompactDestinationFilters(Canvas& canvas) {
    if (!_PickDone) return;
    const auto filters = DestinationFilters(_Area);
    if (filters.Count == 0) return;
    const auto& lots = _FE->Model().Lots;
    auto label = [&](int i) {
        const auto& option = filters.Options[i];
        const auto language = original::TextLanguage();
        if (language == 1) return std::string(option.englishCaption);
        if (language == 14) return original::LegacyToUTF8(option.portugueseCaption, 14);
        return FrontStrings::Get().GetUTF8(171, option.label, option.fallback);
    };
    auto draw = [&](const Rect& rect, const std::string& text, bool selected, bool enabled) {
        canvas.FillRoundRect(rect, 4, selected ? RGBA(46, 71, 165) : RGBA(15, 23, 91));
        TextCenteredUTF8(canvas, TS1Size::S10, rect, FitUTF8(TS1Size::S10, text, rect.W - 6),
            enabled ? RGBA(255, 255, 255) : RGBA(127, 142, 177));
    };
    if (!_CompactFiltersOpen) {
        draw(compactFilterButton, _CompactDestinationFilter >= 0 ? label(_CompactDestinationFilter)
                : CompactControls().destinations, false, true);
        if (_CompactDestinationFilter >= 0) {
            const auto feature = filters.Options[_CompactDestinationFilter].feature;
            for (const auto& lot : lots) if (lot.Community && (lot.DestinationFeatures & feature)) {
                const int x = int(lot.CX * BS);
                const int y = std::max(BAR_H + 5, int((lot.CY - 27) * BS));
                canvas.FillTriangle(x - 4, y - 5, x + 4, y - 5, x, y + 3, RGBA(255, 223, 65));
            }
        }
        return;
    }
    canvas.FillRoundRect(Rect(10, 5, 300, 26 + filters.Count * 21), 5, RGBA(9, 16, 71));
    TextCenteredUTF8(canvas, TS1Size::S11, Rect(18, 8, 284, 18), CompactControls().destinations, RGBA(255, 240, 127));
    for (int i = 0; i < filters.Count; ++i) {
        const auto feature = filters.Options[i].feature;
        const bool available = std::any_of(lots.begin(), lots.end(), [feature](const auto& lot) {
            return lot.Community && (lot.DestinationFeatures & feature);
        });
        draw(CompactFilterRow(i), label(i), _CompactFilterCursor == i, available);
    }
}

void NeighbourhoodScreen::Frame(const AppInput& in, double dtMs, Canvas& top, Canvas& bottom) {
    FrameBody(in, dtMs, top, bottom);
    // The original fills an expansion town with its NPCs when that town's screen opens, behind a picture dialog
    // with a progress bar. The map is already drawn at this point, so the dialog sits on the town itself.
    if (_PopulatePending) { _PopulatePending = false; PopulateArea(); }
}

void NeighbourhoodScreen::PopulateArea() {
    // Same moments as the original: Superstar's celebrities and fans, then Makin' Magic's townies, when the
    // neighbourhood screen opens; each dialog is a no-op once its NPCs exist.
    using FSO::SimAntics::Engine::Utils::VMTS1Travel;
    if (_Area != Area::Neighbourhood) return;
    std::string error;
    if (_FE->Model().TemplatesDeferred) {
        const bool ok = _FE->Model().InstallDeferredTemplates(_FE->_Setup, error);
        if (!ok) { std::printf("[front] Unleashed families: %s\n", error.c_str()); _FE->Log += "Unleashed families failed: " + error + "\n"; }
        Enter(Area::Neighbourhood); // the new families and their lots are on the map now; Enter re-arms the other dialogs
        return;
    }
    if (!_FE->Model().EnsureStudioPopulation(error)) {
        std::printf("[front] Studio Town population: %s\n", error.c_str());
        _FE->Log += "Studio Town population failed: " + error + "\n";
    }
    VMTS1Travel::EnsureTownies(nullptr, 90);
}

void NeighbourhoodScreen::PopulateBeforeDowntown() {
    // Selecting Downtown fills Hot Date's townies and then Vacation's tourists, each behind its own dialog over
    // the screen the player is leaving; only then does the area change.
    using FSO::SimAntics::Engine::Utils::VMTS1Travel;
    VMTS1Travel::EnsureTownies(nullptr, 21);
    VMTS1Travel::EnsureTownies(nullptr, 40);
}

void NeighbourhoodScreen::FrameBody(const AppInput& in, double dtMs, Canvas& top, Canvas& bottom) {
    _DrawnFrame = {};
    auto& M = _FE->Model();
    _Time += dtMs;
    if (_TipTime > 0) _TipTime -= dtMs;
#ifndef __3DS__
    if(_FE->IsDesktop()){FrameDesktop(in,top,dtMs);return;}
#endif
    // ---------------- input (dialog > picker > banner > map)
    const auto cancelToolbar = [&] {
        for (auto& button : _Buttons) button.Update(AppInput{});
    };
    if (in.TouchDown || in.PointerCancelled) _CompactPressedHouse = -1;
    if (Dialog.Open || Picker.Open) _CompactFilterPressed = -1;
    if (Dialog.Open) { _CompactPressedHouse = -1; cancelToolbar(); Dialog.Update(in); }
    else if (Picker.Open) { _CompactPressedHouse = -1; cancelToolbar(); Picker.Update(in); }
    else if (CompactDestinationInput(in)) { _CompactPressedHouse = -1; cancelToolbar(); }
    else {
        if ((in.Down & BTN_Y) && _PopupPages > 1) _PopupPage = (_PopupPage + 1) % _PopupPages;
        const AppInput canceled;
        const auto& bannerInput = in.PointerCancelled ? canceled : in;
        const UIButton* target = nullptr;
        if (bannerInput.TouchDown || bannerInput.Touching || bannerInput.TouchUp) {
            int bestDistance = std::numeric_limits<int>::max();
            for (auto it = _Buttons.rbegin(); it != _Buttons.rend(); ++it) {
                const auto& button = *it;
                if (!button.Visible || !button.Bounds().Contains(in.TouchX, in.TouchY)) continue;
                const Rect visible(button.X, button.Y, button.Width(), button.Height());
                const int dx = in.TouchX - std::clamp(in.TouchX, visible.X, visible.Right() - 1);
                const int dy = in.TouchY - std::clamp(in.TouchY, visible.Y, visible.Bottom() - 1);
                const int distance = dx * dx + dy * dy;
                // Exact coverage wins over the touch margin, and ties follow paint order.
                if (distance < bestDistance) {
                    target = &button;
                    bestDistance = distance;
                    if (distance == 0) break;
                }
            }
        }
        // Releasing on the toolbar cannot confirm a lot underneath it,
        // including when no toolbar button captured the original press.
        const bool overToolbar = target || in.TouchY < BAR_H;
        AppInput outside = bannerInput;
        outside.TouchDown = false;
        outside.TouchX = outside.TouchY = -1000;
        for (auto& b : _Buttons) {
            const bool click = b.Update(&b == target ? bannerInput : outside);
            if (&b == target && (b.Pressed() || bannerInput.TouchDown)) {
                _Tip = original::UIString(b.Tooltip);
                _TipTime = 2000;
            }
            if (b.Id == "bulldoze") b.Selected = _Mode == Mode::Evict;
            if (click) { const auto id = b.Id; OnButton(id); break; }
        }
        if (_FE->RequestedLot >= 0) return;
        if (!overToolbar && in.TouchDown && !in.PointerCancelled) {
            int i = LotAtBottom(in.TouchX, in.TouchY);
            if (i >= 0) {
                if (i == _Sel) _CompactPressedHouse = M.Lots[size_t(i)].House;
                else { _Sel = i; _ManualCam = false; Sound("ui_nhood_rollover"); }
            } else if (_Mode == Mode::Normal) {
                // touching empty map: the top screen looks there
                _CamX = in.TouchX / BS - 200; _CamY = in.TouchY / BS - 120; _ManualCam = true;
            }
        }
        if (in.TouchUp) {
            const int pressed = _CompactPressedHouse;
            _CompactPressedHouse = -1;
            if (!overToolbar && pressed >= 0 && pressed == SelectedHouse() &&
                LotAtBottom(in.TouchX, in.TouchY) == _Sel) {
                const bool picking = Picking();
                Activate(_Sel);
                if (_FE->RequestedLot >= 0 || (picking && !Picking())) return;
            }
        }
        // buttons: d-pad walks the lots, A = click the lot, B = cancel the mode, X = family bin, START = quit
        if (!M.Lots.empty() && (in.Down & (BTN_LEFT | BTN_RIGHT | BTN_UP | BTN_DOWN))) {
            int cur = std::max(0, _Sel);
            auto& c = M.Lots[(size_t)cur];
            int cx = c.X + c.Thumb.Width / 2, cy = c.Y + c.Thumb.Height / 2;
            int best = -1; int64_t bestScore = int64_t{1} << 40;
            for (int i = 0; i < (int)M.Lots.size(); i++) {
                if (i == cur) continue;
                auto& l = M.Lots[(size_t)i];
                int dx = l.X + l.Thumb.Width / 2 - cx, dy = l.Y + l.Thumb.Height / 2 - cy;
                bool okDir = ((in.Down & BTN_LEFT) && dx < -8) || ((in.Down & BTN_RIGHT) && dx > 8) || ((in.Down & BTN_UP) && dy < -8) || ((in.Down & BTN_DOWN) && dy > 8);
                if (!okDir) continue;
                long along = (in.Down & (BTN_LEFT | BTN_RIGHT)) ? std::abs(dx) : std::abs(dy);
                long across = (in.Down & (BTN_LEFT | BTN_RIGHT)) ? std::abs(dy) : std::abs(dx);
                long score = along + across * 2;
                if (score < bestScore) { bestScore = score; best = i; }
            }
            if (best >= 0) { _Sel = best; _CompactPressedHouse = -1; _ManualCam = false; Sound("ui_nhood_rollover"); }
        }
        if (in.Down & BTN_B) _CompactPressedHouse = -1;
        else if ((in.Down & BTN_A) && _Sel >= 0) { _CompactPressedHouse = -1; Activate(_Sel); }
        if (_PickDone) { if (in.Down & (BTN_B | BTN_START)) FinishPick(-1); }
        else {
        if (in.Down & BTN_B) { SetToolMode(Mode::Normal); _MovingFamily = -1; }
        if (in.Down & BTN_X) OnButton("movein");
        if (in.Down & BTN_START) OnButton("exit", true);
        if (in.Down & BTN_L) { for (auto& b : _Buttons) if (b.Id == "prev" && !b.Disabled) { SwitchNeighbourhood(-1); break; } }
        if (in.Down & BTN_R) { for (auto& b : _Buttons) if (b.Id == "next" && !b.Disabled) { SwitchNeighbourhood(+1); break; } }
        }
        // circle pad / c-stick: look around on the top screen
        float cx = in.CircleX + in.CStickX, cy = in.CircleY + in.CStickY;
        if (std::fabs(cx) > 0.15f || std::fabs(cy) > 0.15f) {
            float px = 320.0f * (float)dtMs / 1000.0f;
            _CamX += cx * px; _CamY -= cy * px; _ManualCam = true;
        }
    }
    if (_FE->RequestedLot >= 0 || _FE->CurrentState() == FrontEnd::State::SubScreen) return;
    // ---------------- camera follows the selection
    if (!_ManualCam && _Sel >= 0 && _Sel < (int)M.Lots.size()) {
        auto& l = M.Lots[(size_t)_Sel];
        // the lot in the left half, its popup beside it on the right
        float tx = (float)(l.X + l.Thumb.Width / 2) - 96, ty = (float)(l.Y + l.Thumb.Height / 2) - 122;
        float k = std::min(1.0f, (float)dtMs / 140.0f);
        _CamX += (tx - _CamX) * k; _CamY += (ty - _CamY) * k;
    }
    _CamX = std::max(0.0f, std::min((float)(MAP_W - top.Width), _CamX));
    _CamY = std::max(0.0f, std::min((float)(MAP_H - top.Height), _CamY));
    DrawTop(top);
    const bool modalDrawn = DrawBottom(bottom);
    RecordDrawnFrame(modalDrawn);
}

// ======================================================================= drawing

std::string NeighbourhoodScreen::LotRollover(const LotInfo& lot,bool desktop,bool picking) {
    auto& model=_FE->Model();
    const auto* moving=_Mode==Mode::MoveIn ? model.Family(_MovingFamily) : nullptr;
    auto text=model.Rollover(lot,moving,desktop,picking && _Area==Area::Neighbourhood);
    if (_Mode!=Mode::Rezone) return text;
    auto& strings=FrontStrings::Get();
    if (lot.Family<0) return InterfaceLabel(Format(strings.Get(134,19),{lot.Name,lot.Desc}));
    const auto hint=strings.Get(134,9);
    return text+"\n"+InterfaceLabel(hint.substr(hint.rfind('\n')+1));
}

void NeighbourhoodScreen::DrawPopup(Canvas& top, const LotInfo& lot, int sx, int sy) {
    auto& M = _FE->Model();
    std::string text = LotRollover(lot,_FE->IsDesktop(),bool(_PickDone));
    if (_Mode == Mode::Evict) {
        auto& T = FrontStrings::Get();
        if (lot.Family >= 0) {
            const auto hint = T.Get(134, 9, "x\nx\nx\nClick to evict this family.");
            text += "\n" + InterfaceLabel(hint.substr(hint.rfind('\n')+1));
        } else if (!lot.EmptyLot) text += "\n" + InterfaceLabel(T.Get(134, 10, "Click to demolish this house."));
        else text += "\n" + InterfaceLabel(T.Get(134, 11, "There is no one to evict and nothing to demolish."));
    }
    if(_FE->IsDesktop()) {
        if(_Popup.Width>0) top.Blit(_Popup.Px.data(),_Popup.Width,_Popup.Height,sx,sy,true);
        auto colour=RGBA(187,198,195);
        Text(top,TS1Size::S10,sx+14,sy+4,Fit(TS1Size::S10,lot.Address,178),colour);
        int y=sy+40;
        auto lines=Wrap(TS1Size::S9,text,178);
        const auto* family=lot.Family>=0?M.Family(lot.Family):nullptr;
        for(const auto& line:lines) {
            if(y+TextH(TS1Size::S9)>sy+(family?108:155)) break;
            Text(top,TS1Size::S9,sx+14,y,line,colour); y+=19;
        }
        if(family) for(size_t i=0;i<family->Members.size() && i<8;++i) {
            int x=sx+14+int(i%6)*25,py=sy+110+int(i/6)*25;
            if (_PopupPortraitFrame.Width > 0)
                top.BlitScaled(_PopupPortraitFrame.Px.data(), _PopupPortraitFrame.Width,
                               _PopupPortraitFrame.Height, Rect(x, py, 24, 24), true);
            const auto& face=family->Members[i].Face;
            if(face.Width>0 && face.Height>0) {
                float scale=std::min(22.f/face.Width,22.f/face.Height);
                int w=int(face.Width*scale),h=int(face.Height*scale);
                top.BlitScaled(face.Px.data(),face.Width,face.Height,Rect(x+1+(22-w)/2,py+1+(22-h)/2,w,h),true);
            }
        }
        return;
    }
    const int pw = _Popup.Width > 0 ? _Popup.Width : 200;
    const int minimumHeight = _Popup.Height > 0 ? _Popup.Height : 166;
    constexpr int inset = 13;
    constexpr int lineHeight = 14;
    constexpr int addressLineHeight = 15;
    constexpr int facePitch = 26;
    constexpr int portraitHeight = 28;
    constexpr int footerHeight = 17;
    const auto address = lot.Address.empty() ? std::vector<UTF8Line>{}
        : WrapUTF8(TS1Size::S11, original::LegacyToUTF8(lot.Address), pw - 2 * inset);
    const auto lines = WrapUTF8(TS1Size::S10, text, pw - 2 * inset);
    const auto* family = lot.Family >= 0 ? M.Family(lot.Family) : nullptr;
    std::string members;
    if (family) for (const auto& member : family->Members)
        members += (members.empty() ? "" : ", ") + original::PersonalLabelUTF8(
            member.FirstName, member.SourceLanguage, member.TextUTF8, member.TextAmbiguous);
    const auto memberLines = members.empty() ? std::vector<UTF8Line>{}
        : WrapUTF8(TS1Size::S9, members, pw - 2 * inset);
    const size_t faces = family ? family->Members.size() : 0;
    const size_t facesPerRow = size_t(std::max(1, (pw - 2 * inset) / facePitch));
    const size_t portraitRows = (faces + facesPerRow - 1) / facesPerRow;
    const size_t addressEnd = address.size();
    const size_t descriptionEnd = addressEnd + lines.size();
    const size_t portraitEnd = descriptionEnd + portraitRows;
    const size_t rowCount = portraitEnd + memberLines.size();
    const auto height = [&](size_t row) {
        if (row < addressEnd) return addressLineHeight;
        return row >= descriptionEnd && row < portraitEnd ? portraitHeight : lineHeight;
    };

    // Address, description and resident rows share the page. A long title or
    // household uses additional pages without clipping later rows.
    const int available = top.Height - 4;
    const int header = 12;
    const int rowsHeight = int(address.size()) * addressLineHeight +
        int(lines.size() + memberLines.size()) * lineHeight + int(portraitRows) * portraitHeight;
    const int padding = 10;
    const int footer = rowsHeight > available - header - padding ? footerHeight : 0;
    const int pageHeight = std::max(portraitHeight, available - header - padding - footer);
    if (_PopupHouse != lot.House) { _PopupHouse = lot.House; _PopupPage = 0; }
    size_t first = 0, end = 0;
    int shownHeight = 0;
    _PopupPages = 0;
    for (size_t row = 0; ; ) {
        const size_t pageStart = row;
        int used = 0;
        while (row < rowCount && used + height(row) <= pageHeight)
            used += height(row++);
        if (_PopupPages <= _PopupPage) { first = pageStart; end = row; shownHeight = used; }
        ++_PopupPages;
        if (row == rowCount) break;
    }
    _PopupPage = std::min(_PopupPage, _PopupPages - 1);
    const int ph = std::min(available, std::max(minimumHeight, header + shownHeight + padding + footer));
    sy = std::clamp(sy, 2, top.Height - ph - 2);
    if (_Popup.Width > 0 && ph == _Popup.Height) top.Blit(_Popup.Px.data(), _Popup.Width, _Popup.Height, sx, sy, true);
    else {
        auto& art = FrontArt::Get();
        if (art.PopupTiler.Width > 0) NineSlice(top, art.PopupTiler, Rect(sx, sy, pw, ph), 30);
        else top.FillRoundRect(sx, sy, pw, ph, 12, RGBA(0, 0, 80, 220));
    }
    const auto shadow = RGBA(0, 0, 30, 200);
    int y = sy + header;
    for (size_t row = first; row < end; ++row) {
        if (row < addressEnd) {
            TextUTF8(top, TS1Size::S11, sx + inset, y, address[row], RGBA(255, 216, 96), shadow);
        } else if (row < descriptionEnd) {
            TextUTF8(top, TS1Size::S10, sx + inset, y, lines[row - addressEnd], RGBA(255, 255, 255), shadow);
        } else if (row < portraitEnd) {
            const size_t offset = (row - descriptionEnd) * facesPerRow;
            const size_t count = std::min(facesPerRow, faces - offset);
            for (size_t i = 0; i < count; ++i) {
                const auto& member = family->Members[offset + i];
                const int x = sx + inset + int(i) * facePitch;
                const Rect cell(x, y, 25, 25);
                if (member.Thumbnail.Width > 0) {
                    const auto& thumbnail = member.Thumbnail;
                    top.BlitScaled(thumbnail.Px.data(), thumbnail.Width, thumbnail.Height, cell, true);
                    continue;
                }
                const auto& face = M.FamilyFace(member);
                if (face.Width == 0) continue;
                if (_PopupPortraitFrame.Width > 0)
                    top.BlitScaled(_PopupPortraitFrame.Px.data(), _PopupPortraitFrame.Width,
                        _PopupPortraitFrame.Height, cell, true);
                else
                    top.FillRect(x, y, cell.W, cell.H, RGBA(0, 0, 40));
                top.BlitScaled(face.Px.data(), face.Width, face.Height, Rect(x + 1, y + 1, 22, 22), true);
            }
        } else {
            TextUTF8(top, TS1Size::S9, sx + inset, y, memberLines[row - portraitEnd], RGBA(150, 200, 255), shadow);
        }
        y += height(row);
    }
    if (_PopupPages > 1) {
        const std::string page = "Y  " + std::to_string(_PopupPage + 1) + "/" + std::to_string(_PopupPages);
        TextCentered(top, TS1Size::S9, {sx, sy + ph - 18, pw, 14}, page, RGBA(255, 216, 96));
    }
}

void NeighbourhoodScreen::DrawTop(Canvas& top) {
    auto& M = _FE->Model();
    int cx = (int)_CamX, cy = (int)_CamY;
    for (int y = 0; y < top.Height; y++) {
        int sy = cy + y;
        if (sy < 0 || sy >= _MapTop.Height) continue;
        int copyW = std::min(top.Width, _MapTop.Width - cx);
        if (copyW > 0) std::copy_n(_MapTop.Px.begin() + (size_t)sy * _MapTop.Width + cx, copyW, top.Px.begin() + (size_t)y * top.Width);
    }
    if (!_AnimTop.empty()) {
        // 1.0 neighbourhood deltas ping-pong; the wave loops cycle
        int n = (int)_AnimTop.size();
        int f = (int)(_Time / _AnimMs) % n;
        _AnimTop[(size_t)f].Draw(top, cx, cy);
        // the lots stay in front of the water
        for (auto& l : M.Lots) {
            if (l.Thumb.Width == 0 || l.X + l.Thumb.Width < cx || l.X > cx + top.Width || l.Y + l.Thumb.Height < cy || l.Y > cy + top.Height) continue;
            top.Blit(l.Thumb.Px.data(), l.Thumb.Width, l.Thumb.Height, l.X - cx, l.Y - cy, true);
        }
        for (auto& o : _Over) BlitWindow(top, o, cx, cy);
    }
    // the selected lot glows (TS1 lights the house under the cursor)
    if (_Sel >= 0 && _Sel < (int)M.Lots.size()) {
        auto& l = M.Lots[(size_t)_Sel];
        float pulse = 0.5f + 0.5f * std::sin((float)_Time / 260.0f);
        uint32_t tint = _Mode == Mode::Evict ? RGBA(255, 60, 40) : (_Mode == Mode::MoveIn ? RGBA(120, 255, 120) : RGBA(255, 255, 210));
        int a = _FE->IsDesktop() ? 0 : 30 + (int)(50 * pulse);
        // Align the family's base picture (512 or1024) with its own crop,
        // including an independently trimmed left edge.
        if (_OpenHouse != l.House) { _OpenPic = Canvas(); M.OpenPicture(l, _OpenPic); _OpenHouse = l.House; }
        const Canvas& pic = _OpenPic.Width > 0 ? _OpenPic : l.Thumb;
        int px0 = _OpenPic.Width > 0 ? l.X + l.OpenDX : l.X;
        int py0 = _OpenPic.Width > 0 ? l.Y + l.OpenDY : l.Y;
        if (_OpenPic.Width > 0) top.Blit(_OpenPic.Px.data(), _OpenPic.Width, _OpenPic.Height, px0 - cx, py0 - cy, true);
        for (int y = 0; y < pic.Height; y++) for (int x = 0; x < pic.Width; x++) {
            uint32_t p = pic.Px[(size_t)y * pic.Width + x];
            if ((p >> 24) < 128) continue;
            top.BlendA(px0 - cx + x, py0 - cy + y, tint, a);
        }
        // popup beside the lot
        int lx = l.X - cx, ly = l.Y - cy;
        int pw = _Popup.Width > 0 ? _Popup.Width : 200, ph = _Popup.Height > 0 ? _Popup.Height : 166;
        int sx = lx + l.Thumb.Width / 2 + 40;
        if (sx + pw > top.Width) sx = lx + l.Thumb.Width / 2 - 40 - pw;
        sx = std::max(2, std::min(top.Width - pw - 2, sx));
        int sy = ly + l.Thumb.Height / 2 - ph / 2;
        sy = std::max(2, std::min(top.Height - ph - 2, sy));
        if (_FE->IsDesktop()) { sx = std::max(2, std::min(top.Width-pw-2,lx+(l.Thumb.Width-pw)/2)); sy = std::max(54,ly-ph-6); }
        if (!Picker.Open && !_FE->IsDesktop()) DrawPopup(top, l, sx, sy);
    }
    if (_Area == Area::Neighbourhood && _Mode == Mode::Normal && !_PickDone && M.ShowTutorialGuide()) {
        for (const auto& lot : M.Lots) {
            if (!lot.Exists || !lot.Tutorial) continue;
            odh_host::paint_tutorial_arrow(lot.CX - cx,lot.CY - cy,[&](int x,int y,bool rim) {
                top.Blend(x,y,rim ? RGBA(85,24,27) : RGBA(229,50,44));
            });
        }
    }
    // mode line (top-left), tooltip (bottom)
    auto& T = FrontStrings::Get();
    std::string mode;
    if (_PickDone) mode = original::UIString(_PickTitle);
    else if (_Mode == Mode::Evict) mode = T.GetUTF8(151, M.Unleashed() ? 10 : 1, "Evict or Bulldoze");
    else if (_Mode == Mode::MoveIn) {
        if (const auto* f = M.Family(_MovingFamily))
            mode = Format(InterfaceTextUTF8("Move In: %s", "Mudar família: %s"), { PersonalFamilyLabel(*f) });
    }
    if (!mode.empty()) {
        mode = FitUTF8(TS1Size::S12, mode, top.Width - 24);
        int w = TextWidthUTF8(TS1Size::S12, mode) + 16;
        top.FillRoundRect(4, 4, w, 20, 8, RGBA(0, 0, 60, 190));
        TextUTF8(top, TS1Size::S12, 12, 6, mode, _Mode == Mode::Evict ? RGBA(255, 140, 120) : RGBA(160, 255, 160), RGBA(0, 0, 0, 200));
    }
    if (_TipTime > 0 && !_Tip.empty()) {
        int w = std::min(top.Width - 8, TextWidthUTF8(TS1Size::S12, _Tip) + 20);
        Rect r((top.Width - w) / 2, top.Height - 26, w, 21);
        top.FillRoundRect(r, 8, RGBA(0, 0, 50, 200));
        top.StrokeRoundRect(r.X, r.Y, r.W, r.H, 8, RGBA(120, 150, 230, 200));
        TextCenteredUTF8(top, TS1Size::S12, r, FitUTF8(TS1Size::S12, _Tip, r.W - 12), RGBA(255, 255, 255), RGBA(0, 0, 0, 200));
    }
    if (Picker.Open && !_FE->IsDesktop()) Picker.DrawTop(top);
}

bool NeighbourhoodScreen::DrawBottom(Canvas& bottom) {
    auto& M = _FE->Model();
    if (Picker.Open) {
        Picker.DrawBottom(bottom);
        return Dialog.Draw(bottom);
    }
    bottom.Blit(_MapBottom.Px.data(), _MapBottom.Width, _MapBottom.Height, 0, 0, false);
    if (!_AnimBottom.empty()) {
        int f = (int)(_Time / _AnimMs) % (int)_AnimBottom.size();
        _AnimBottom[(size_t)f].Draw(bottom, 0, 0);
        // keep the lots in front: re-blit their scaled pictures where they overlap water spans
        for (auto& l : M.Lots) {
            if (l.Thumb.Width == 0) continue;
            int x0 = (int)(l.X * BS), y0 = (int)(l.Y * BS), x1 = (int)((l.X + l.Thumb.Width) * BS), y1 = (int)((l.Y + l.Thumb.Height) * BS);
            for (int y = std::max(0, y0); y < std::min(bottom.Height, y1); y++)
                for (int x = std::max(0, x0); x < std::min(bottom.Width, x1); x++) {
                    int px = (int)(x / BS) - l.X, py = (int)(y / BS) - l.Y;
                    if (px < 0 || py < 0 || px >= l.Thumb.Width || py >= l.Thumb.Height) continue;
                    if ((l.Thumb.Px[(size_t)py * l.Thumb.Width + px] >> 24) > 200) bottom.Px[(size_t)y * bottom.Width + x] = _MapBottom.Px[(size_t)y * _MapBottom.Width + x];
                }
        }
    }
    // the top screen's view
    int vx = (int)(_CamX * BS), vy = (int)(_CamY * BS), vw = (int)(400 * BS), vh = (int)(240 * BS);
    bottom.StrokeRect(vx, vy, vw, vh, RGBA(255, 255, 255, 110));
    // selection marker
    if (_Sel >= 0 && _Sel < (int)M.Lots.size()) {
        auto& l = M.Lots[(size_t)_Sel];
        float pulse = 0.5f + 0.5f * std::sin((float)_Time / 200.0f);
        int x = (int)(l.X * BS), y = (int)(l.Y * BS), w = std::max(8, (int)(l.Thumb.Width * BS)), h = std::max(6, (int)(l.Thumb.Height * BS));
        uint32_t c = _Mode == Mode::Evict ? RGBA(255, 80, 60) : (_Mode == Mode::MoveIn ? RGBA(120, 255, 120) : RGBA(255, 230, 90));
        int a = 140 + (int)(100 * pulse);
        // a diamond around the lot (lots are isometric)
        int mx = x + w / 2, my = y + h / 2;
        for (int t = 0; t < 2; t++) {
            int hw = w / 2 + 2 + t, hh = h / 2 + 2 + t;
            uint32_t cc = (c & 0x00FFFFFFu) | ((uint32_t)a << 24);
            bottom.Line(mx - hw, my, mx, my - hh, cc); bottom.Line(mx, my - hh, mx + hw, my, cc);
            bottom.Line(mx + hw, my, mx, my + hh, cc); bottom.Line(mx, my + hh, mx - hw, my, cc);
        }
    }
    // banner + buttons
    if (_Banner.Width > 0) bottom.Blit(_Banner.Px.data(), _Banner.Width, _Banner.Height, 0, 0, true);
    else bottom.FillRect(0, 0, bottom.Width, BAR_H, RGBA(40, 40, 120, 220));
    for (auto& b : _Buttons) {
        if (b.Id == "rezone") b.Selected = _Mode == Mode::Rezone;
        b.Draw(bottom);
    }
    if (_Area == Area::Neighbourhood) {
        // the neighbourhood number between Previous and Next (NghUI/Current.bmp)
        int x = 248, y = 3;
        if (_CurrentBtn.Width > 0) { bottom.Blit(_CurrentBtn.Px.data(), _CurrentBtn.Width, _CurrentBtn.Height, x, y, true); }
        else bottom.FillRect(x, y, 14, 19, RGBA(10, 20, 80));
        TextCentered(bottom, TS1Size::S11, Rect(x, y, _CurrentBtn.Width > 0 ? _CurrentBtn.Width : 14, _CurrentBtn.Height > 0 ? _CurrentBtn.Height : 19),
                     std::to_string(M.Current + 1), RGBA(255, 255, 255), RGBA(0, 0, 0, 200));
    }
    DrawCompactDestinationFilters(bottom);
    return Dialog.Draw(bottom);
}

// ======================================================================= scripting

bool NeighbourhoodScreen::LotPos(int house, int& x, int& y) const {
    auto& M = _FE->Model();
#ifndef __3DS__
    if (_FE->IsDesktop() && _Original) {
        const auto& map = _Original->Map;
        if (!M.Lot(house)) return false;
        for (const auto& marker : map.markers) {
            if (!marker.file_exists || marker.location.house != house) continue;
            const auto art = std::find_if(map.houses.begin(), map.houses.end(),
                [house](const auto& candidate) { return candidate.house == house; });
            const int radius = static_cast<int>(6 * map.marker_scale);
            const odh::UiBitmapRect hit = art != map.houses.end() ? art->hit : odh::UiBitmapRect{
                marker.location.x - radius, marker.location.y - radius, 2 * radius + 1, 2 * radius + 1};
            const int centerX = hit.x + hit.width / 2;
            const int centerY = hit.y + hit.height / 2;
            const auto matches = [&](int px, int py) {
                return _Original->View.target_at(map, px, py) == static_cast<size_t>(100 + house);
            };
            if (matches(centerX, centerY)) {
                x = _DesktopMapX + centerX;
                y = _DesktopMapY + centerY;
                return true;
            }
            // Another lot can cover the center when the map hit rectangles overlap.
            for (int py = std::max(52, hit.y); py < std::min(MAP_H, hit.y + hit.height); ++py) {
                for (int px = std::max(0, hit.x); px < std::min(MAP_W, hit.x + hit.width); ++px) {
                    if (!matches(px, py)) continue;
                    x = _DesktopMapX + px;
                    y = _DesktopMapY + py;
                    return true;
                }
            }
        }
        return false;
    }
#endif
    for (auto& l : M.Lots) {
        if (l.House != house) continue;
        // a covered pixel near the picture centre
        int cx = l.Thumb.Width / 2, cy = l.Thumb.Height / 2;
        for (int r = 0; r < 40; r += 2) for (int dy = -r; dy <= r; dy += 2) for (int dx = -r; dx <= r; dx += 2) {
            int px = cx + dx, py = cy + dy;
            if (px < 0 || py < 0 || px >= l.Thumb.Width || py >= l.Thumb.Height) continue;
            if ((l.Thumb.Px[(size_t)py * l.Thumb.Width + px] >> 24) == 0) continue;
            x = (int)((l.X + px) * BS); y = (int)((l.Y + py) * BS);
            if (y < BAR_H + 2) continue;
            if (LotAtBottom(x, y) >= 0 && M.Lots[(size_t)LotAtBottom(x, y)].House == house) {
                if (_FE->IsDesktop()) { x = l.X+px; y = l.Y+py; }
                return true;
            }
        }
        x = (int)((l.X + cx) * BS); y = (int)((l.Y + cy) * BS);
        if (_FE->IsDesktop()) { x = l.X+cx; y = l.Y+cy; }
        return true;
    }
    return false;
}

bool NeighbourhoodScreen::ButtonPos(const std::string& id, int& x, int& y) {
#ifndef __3DS__
    if(_FE->IsDesktop()&&!Dialog.Open&&!Picker.Open){
        using namespace odh_host;odh::UiBitmapRect box{};
        if(_PickDone)return false;
        if(id=="credits")box=logo_button;else if(id=="movein")box=family_button;else if(id=="bulldoze")box=manage_button;else if(id=="rezone")box=rezone_button;else if(id=="import")box=_Area==Area::Neighbourhood?import_button:odh::UiBitmapRect{425,0,50,52};
        else if(id=="prev")box=previous_neighborhood;else if(id=="next")box=next_neighborhood;else if(id=="exit"||id=="return")box=exit_button;
        else if(id=="downtown")box=region_button(0);else if(id=="vacation")box=region_button(1);else if(id=="studiotown")box=region_button(2);else if(id=="magictown")box=region_button(3);
        if(box.width){x=_DesktopMapX+box.x+box.width/2;y=_DesktopMapY+box.y+box.height/2;return true;}
    }
#endif
    if (Dialog.Open && id.rfind("dlg", 0) == 0) return Dialog.ButtonPos(atoi(id.c_str() + 3), x, y);
    if (Picker.Open) {
        if (id.rfind("pick:", 0) == 0) return Picker.RowPos(id.substr(5), x, y);
        return Picker.ButtonPos(id, x, y);
    }
    for (auto& b : _Buttons) if (b.Id == id) { x = b.X + b.Width() / 2; y = b.Y + b.Height() / 2; return true; }
    return false;
}

std::string NeighbourhoodScreen::Describe() const {
    auto& M = _FE->Model();
    char b[160];
    snprintf(b, sizeof b, "nbhd %d area %d, %zu lots, selected %d, mode %d, picker %d, dialog '%s'", M.Current + 1, (int)_Area, M.Lots.size(), SelectedHouse(), (int)_Mode, Picker.Open ? 1 : 0, Dialog.Open ? Dialog.Title.c_str() : "");
    return b;
}

}}
