/* SPDX-License-Identifier: MPL-2.0 */
// Real IFF/FAM readers and filesystem writes; no commercial fixtures or IO stubs.
#include "content/ContentManager.h"
#include "content/TS1FamilyImport.h"
#include "files/LotRezoneTransaction.h"
#include "files/formats/iff/chunks/NBRS.h"
#include "files/formats/iff/chunks/NGBH.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "files/formats/iff/chunks/OBJT.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>

namespace fs=std::filesystem;
using namespace FSO::Content;
using namespace FSO::Content::TS1;
using namespace FSO::Files::Formats::IFF::Chunks;
namespace {
constexpr std::uint32_t person=0xd3a79911;
constexpr std::uint32_t secondPerson=0xd3a79912;
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
void word(std::vector<std::uint8_t>& bytes,std::size_t pos,std::uint32_t value){
    for(unsigned i=0;i<4;++i)bytes.at(pos+i)=std::uint8_t(value>>(i*8));
}
std::vector<std::uint8_t> read(const fs::path& path){
    std::vector<std::uint8_t> bytes;require(RawIff::ReadFile(path.string(),bytes),"cannot read fixture/result");return bytes;
}
void write(const fs::path& path,const std::vector<RawIffChunk>& chunks){
    require(RawIff::WriteFileAtomic(path.string(),RawIff::Build(chunks)),"cannot write fixture");
}
RawIffChunk neighbors(bool populated, bool addSecond=false){
    NBRS records;
    auto add = [&](std::uint32_t guid, int16_t id, const char* filename) {
        auto resident = std::make_unique<Neighbour>();
        resident->Version = 4;
        resident->Name = filename;
        resident->NeighbourID = id;
        resident->GUID = guid;
        resident->PersonMode = 5;
        resident->PersonData.assign(88, 0);
        records.NeighbourByID[id] = resident.get();
        records.DefaultNeighbourByGUID[guid] = id;
        records.Entries.push_back(std::move(resident));
    };
    if(populated){
        add(person, 3, "user00003");
        if (addSecond) add(secondPerson, 8, "user00008");
    }
    st::Writer out(st::Endian::Little);records.Write(nullptr,out);
    RawIffChunk result;result.Type="NBRS";result.ID=1;result.Data=out.ToArray();return result;
}
RawIffChunk strings(const char* type,unsigned id,const std::vector<std::string>& values){
    RawIffChunk result;result.Type=type;result.ID=id;result.Data=RawIff::MakeSTRFormat3(values);return result;
}
// A retail-imported lot retains its old objt type and stores the new GUID in Gtab #1.
void verifyImportedLotTable() {
    constexpr uint32_t guest = 0xc0ffee01, unrelated = 0x13579bdf;
    RawIffChunk table; table.Type = "objt"; table.ID = 0;
    st::Writer entries(st::Endian::Little);
    entries.WriteUInt32(0); entries.WriteUInt32(2); entries.WriteUInt32(0x6f626a74);
    uint16_t id = 0;
    for (uint32_t guid : {person, unrelated}) {
        entries.WriteUInt32(guid);
        for (int i = 0; i < 4; ++i) entries.WriteUInt16(0);
        entries.WriteUInt16(++id); entries.WriteUInt16(uint16_t(OBJDType::Person));
        entries.WriteUInt16(0); // empty name and word padding
    }
    table.Data = entries.ToArray();
    RawIffChunk mapping; mapping.Type = "Gtab"; mapping.ID = 1; mapping.Data.assign(32, 0);
    word(mapping.Data,8,0x47746162); word(mapping.Data,12,2);
    word(mapping.Data,16,person); word(mapping.Data,20,guest);
    word(mapping.Data,24,guest); word(mapping.Data,28,0xc0ffee02);
    auto decoded = [&](const std::vector<RawIffChunk>& chunks) {
        FSO::Files::Formats::IFF::IffFile file;
        file.Read(RawIff::Build(chunks));
        return file.Get<OBJT>(0)->Entries;
    };
    auto original = decoded({table});
    require(original.at(0).GUID == person, "plain lot changed a resident GUID");
    auto moved = decoded({table,mapping});
    require(moved.size() == 2 && moved[0].GUID == 0xc0ffee02 && moved[0].TypeID == 1 &&
            moved[1].GUID == unrelated && moved[1].TypeID == 2, "imported lot lost resident or object identity");
    auto cycle = mapping;
    word(cycle.Data,28,person);
    bool cycleRejected = false;
    try { decoded({table,cycle}); } catch (const std::exception&) { cycleRejected = true; }
    require(cycleRejected, "cyclic Gtab accepted");
    mapping.Data.pop_back();
    bool rejected = false;
    try { decoded({table,mapping}); } catch (const std::exception&) { rejected = true; }
    require(rejected, "truncated Gtab accepted");
}
struct Fixture {
    fs::path root;
    TS1FamFile family;
    explicit Fixture(fs::path path):root(std::move(path)){
        fs::create_directories(root/"Characters");fs::create_directories(root/"Houses");
        auto content=Content::Get();content->WorldObjects=std::make_unique<WorldObjectProvider>(content);
        RawIffChunk object;object.Type="OBJD";object.ID=1;object.Data.assign(256,0);
        word(object.Data,0,138);word(object.Data,28,TS1CharacterFiles::TEMPLATE_PERSON_GUID);
        object.Data[18]=2;
        write(root/"person-template.iff",{object});
        GameObjectReference reference;reference.ID=TS1CharacterFiles::TEMPLATE_PERSON_GUID;
        reference.FileName=(root/"person-template.iff").string();reference.Source=GameObjectSource::Standalone;
        content->WorldObjects->Entries[reference.ID]=reference;
        write(root/"Neighborhood.iff",{neighbors(false)});
        RawIffChunk fami;fami.Type="FAMI";fami.ID=10;fami.Data.assign(44,0);
        word(fami.Data,12,56);word(fami.Data,20,20000);word(fami.Data,36,1);word(fami.Data,40,person);
        RawIffChunk house;house.Type="HOUS";house.ID=1;house.Data={11,22,33,44};
        write(root/"synthetic.FAM",{fami,neighbors(true),strings("FAMs",10,{"Test household"}),
            strings("uChr",3,{"adult","authored-body","authored-head"}),
            strings("CTSS",3,{"Test resident","Authored biography"}),house});
        require(TS1FamilyImport::Read((root/"synthetic.FAM").string(),family),"real FAM reader rejected fixture");
        require(family.Members.size()==1&&family.Members[0].GUID==person,"FAM lost resident identity");
    }
    auto import(bool recovery=false){TS1FamilyImport::Options options;options.BootstrapRecovery=recovery;
        return TS1FamilyImport::Import(root.string(),family,options);}
    std::size_t characters() const {std::size_t count=0;for(const auto& item:fs::directory_iterator(root/"Characters"))
        if(item.path().extension()==".iff")++count;return count;}
    fs::path templates() const {
        const auto data=root/"installed";
        fs::create_directories(data/"TemplateFamilyUnleashed");fs::create_directories(data/"TemplateCommunity");
        fs::copy_file(root/"synthetic.FAM",data/"TemplateFamilyUnleashed/synthetic.FAM",fs::copy_options::overwrite_existing);
        RawIffChunk old;old.Type="HOUS";old.ID=1;old.Data={8,7,6,5};
        write(data/"TemplateCommunity/House56.iff",{old});return data;
    }
    void oldReceipt(const fs::path& data) {
        require(import(true).Ok,"prepare already committed family");
        fs::copy_file(data/"TemplateCommunity/House56.iff",root/"Houses/House56.iff",fs::copy_options::overwrite_existing);
        fs::create_directories(root/"Patch");
        fs::copy_file(root/"synthetic.FAM",root/"Patch/synthetic.FAM.applied");
    }
    void verify() const {
        std::vector<RawIffChunk> chunks;require(RawIff::Parse(read(root/"Neighborhood.iff"),chunks),"bad committed neighborhood");
        auto nbrs=RawIff::Find(chunks,"NBRS",1);require(nbrs,"committed neighborhood has no residents");
        NBRS records;st::Reader in(nbrs->Data,st::Endian::Little);records.Read(nullptr,in);
        require(records.NeighbourByID.size()==1&&records.DefaultNeighbourByGUID.count(person)==1,
            "retry duplicated or changed the resident GUID");
        unsigned families=0;for(const auto& c:chunks)if(c.Type=="FAMI")++families;
        require(families==1&&characters()==1,"retry duplicated family or character file");
        require(fs::is_regular_file(root/"Houses/House56.iff"),"completed family has no house");
    }
};

void inventoryRow(st::Writer& out, int16_t owner, std::vector<InventoryItem> items) {
    out.WriteInt32(1);
    out.WriteInt16(owner);
    out.WriteInt32(static_cast<int32_t>(items.size()));
    for (auto& item : items) item.SerializeInto(out);
}

InventoryItem token(uint32_t guid, uint16_t count) {
    InventoryItem item;
    item.Type = 7;
    item.GUID = guid;
    item.Count = count;
    return item;
}

const auto coins = token(0x99e81bec, 4);
const auto supplies = token(0xf1345678, 17);
const auto unrelated = token(0xa1345678, 29);

RawIffChunk neighborhoodInventory(std::vector<InventoryItem> first,
                                  std::vector<InventoryItem> second = {}) {
    st::Writer out(st::Endian::Little);
    out.WriteInt32(0);
    out.WriteInt32(0x49);
    out.WriteCString("HBGN", 4);
    for (int i = 0; i < 16; ++i) out.WriteInt16(int16_t(i * 17));
    out.WriteInt32(second.empty() ? 2 : 3);
    inventoryRow(out, 9, {unrelated});
    inventoryRow(out, 1, std::move(first));
    if (!second.empty()) inventoryRow(out, 2, std::move(second));
    for (uint8_t byte : {0xa3, 0, 0x7a, 4, 0x77}) out.WriteByte(byte);
    return {"NGBH", 1, 0x10, "", out.ToArray()};
}

fs::path inventoryFamily(const Fixture& fixture, bool truncate = false, uint32_t version = 0x49) {
    std::vector<RawIffChunk> chunks;
    require(RawIff::Parse(read(fixture.root / "synthetic.FAM"), chunks), "cannot parse family fixture");
    auto* family = RawIff::Find(chunks, "FAMI", 10);
    family->Data.resize(48);
    word(family->Data, 36, 2);
    word(family->Data, 44, secondPerson);
    *RawIff::Find(chunks, "NBRS", 1) = neighbors(true, true);
    chunks.push_back(strings("uChr", 8, {"adult", "second-body", "second-head"}));
    chunks.push_back(strings("CTSS", 8, {"Second resident", ""}));

    RawIffChunk info{"EXPi", 0, 0x10, "", std::vector<uint8_t>(31, 0)};
    word(info.Data, 4, 0x3f);
    word(info.Data, 8, 0x45585069);
    info.Data[12] = 10;
    // Neither FAMI roster order nor the obsolete IDs inside FINV pick the owner.
    info.Data[14] = 8;
    info.Data[16] = 3;
    info.Data[30] = 14;
    chunks.push_back(std::move(info));

    st::Writer out(st::Endian::Little);
    out.WriteInt32(0);
    out.WriteUInt32(version);
    out.WriteCString("VNIF", 4);
    out.WriteInt32(2);
    inventoryRow(out, 3, {supplies});
    inventoryRow(out, 8, {coins});
    auto bytes = out.ToArray();
    if (truncate) bytes.pop_back();
    chunks.push_back({"FINV", 2, 0x10, "", std::move(bytes)});

    const auto path = fixture.root / "with-inventory.FAM";
    write(path, chunks);
    return path;
}

void verifyInventoryImport(const fs::path& root) {
    Fixture fixture(root);
    require(!fixture.family.Members[0].Inventory, "old family unexpectedly acquired an inventory section");
    const auto path = inventoryFamily(fixture);
    require(TS1FamilyImport::Read(path.string(), fixture.family), "valid FINV family was rejected");
    const auto neighborhood = root / "Neighborhood.iff";
    write(neighborhood, {neighbors(false), neighborhoodInventory({})});

    TS1FamilyImport::Options options;
    options.MoveIntoHouse = false;
    options.WriteHouse = false;
    const auto result = TS1FamilyImport::Import(root.string(), fixture.family, options);
    require(result.Ok && result.NeighbourIDs == std::vector<int16_t>{1, 2} &&
            result.GUIDs == std::vector<uint32_t>{person, secondPerson} &&
            result.HouseNumber == 0 && fs::is_empty(root / "Houses"),
            "inventory import did not publish the expected residents in the family bin");

    std::vector<RawIffChunk> saved;
    require(RawIff::Parse(read(neighborhood), saved), "cannot reopen imported neighborhood");
    auto* payload = RawIff::Find(saved, "NGBH", 1);
    require(payload && payload->Data == neighborhoodInventory({coins}, {supplies}).Data,
            "inventory import misplaced a row or changed unrelated inventory, header or suffix");
    NGBH reopened;
    st::Reader input(payload->Data, st::Endian::Little);
    reopened.Read(nullptr, input);
    require(reopened.InventoryByID.at(1).at(0).Count == 4 &&
            reopened.InventoryByID.at(2).at(0).GUID == supplies.GUID &&
            reopened.InventoryByID.at(9).at(0).Count == 29, "cold NGBH reader lost imported items");

    payload->Data = neighborhoodInventory({token(coins.GUID, 2)}, {supplies}).Data;
    write(neighborhood, saved);
    const auto beforeRetry = read(neighborhood);
    const auto retry = TS1FamilyImport::Import(root.string(), fixture.family, options);
    require(retry.Ok && retry.Skipped && fixture.characters() == 2 &&
            read(neighborhood) == beforeRetry, "duplicate family import reset spent coins or added a resident");
}

void verifyLegacyInventoryImport(const fs::path& root) {
    Fixture fixture(root);
    const auto path = inventoryFamily(fixture, false, 0x40);
    require(TS1FamilyImport::Read(path.string(), fixture.family), "Hot Date FINV was rejected");
    TS1FamilyImport::Options options;
    options.MoveIntoHouse = false;
    options.WriteHouse = false;
    const auto imported = TS1FamilyImport::Import(root.string(), fixture.family, options);
    require(imported.Ok && imported.NeighbourIDs == std::vector<int16_t>{1, 2},
            "could not import family in an older neighborhood without NGBH");
    std::vector<RawIffChunk> chunks;
    require(RawIff::Parse(read(root / "Neighborhood.iff"), chunks), "cannot read older save");
    const auto* inventory = RawIff::Find(chunks, "NGBH", 1);
    require(inventory, "imported inventory section missing from older save");
    NGBH reopened;
    st::Reader input(inventory->Data, st::Endian::Little);
    reopened.Read(nullptr, input);
    require(reopened.Version == 0x40 && reopened.InventoryByID.at(1).at(0).Count == 4 &&
            reopened.InventoryByID.at(2).at(0).GUID == supplies.GUID,
            "legacy import did not persist both inventories");
}

void verifyRejectedInventories(const fs::path& root) {
    for (bool badExport : {true, false}) {
        Fixture fixture(root / (badExport ? "truncated-finv" : "truncated-ngbh"));
        const auto path = inventoryFamily(fixture, badExport);
        const auto neighborhood = fixture.root / "Neighborhood.iff";
        if (!badExport) {
            auto inventory = neighborhoodInventory({});
            inventory.Data.resize(52); // first owner record is incomplete
            write(neighborhood, {neighbors(false), std::move(inventory)});
        }
        const auto before = read(neighborhood);
        TS1FamFile family;
        const bool readOk = TS1FamilyImport::Read(path.string(), family);
        if (badExport) {
            require(!readOk, "truncated FINV accepted");
        } else {
            require(readOk, "control FINV rejected");
            const auto result = TS1FamilyImport::Import(fixture.root.string(), family, {});
            require(!result.Ok, "import into truncated NGBH reported success");
        }
        require(read(neighborhood) == before && fixture.characters() == 0 &&
                fs::is_empty(fixture.root / "Houses"), "invalid inventory partially imported the household");
    }
}

void truncateLastChunk(const fs::path& path, const char* type) {
    auto bytes = read(path);
    st::Reader input(bytes, st::Endian::Big);
    input.seek(60);
    const auto resourceMap = input.ReadUInt32();
    std::string lastType;
    while (input.pos() < resourceMap) {
        const auto start = input.pos();
        lastType = input.ReadCString(4);
        const auto size = input.ReadUInt32();
        require(size >= 76 && size <= resourceMap - start, "invalid test fixture chunk size");
        input.seek(start + size);
    }
    require(lastType == type, "test inventory chunk must follow all other data chunks");
    // Omit the optional map so rejection depends on the incomplete declared payload.
    for (size_t i = 60; i < 64; ++i) bytes[i] = 0;
    bytes.resize(resourceMap - 1);
    require(RawIff::WriteFileAtomic(path.string(), bytes), "cannot write physically truncated fixture");
}

void verifyPhysicallyTruncatedInventories(const fs::path& root) {
    for (bool badExport : {true, false}) {
        Fixture fixture(root / (badExport ? "short-family-file" : "short-neighborhood-file"));
        const auto path = inventoryFamily(fixture);
        const auto neighborhood = fixture.root / "Neighborhood.iff";
        write(neighborhood, {neighbors(false), neighborhoodInventory({})});
        if (badExport)
            truncateLastChunk(path, "FINV");
        else
            truncateLastChunk(neighborhood, "NGBH");

        const auto before = read(neighborhood);
        TS1FamFile family;
        const bool readOk = TS1FamilyImport::Read(path.string(), family);
        if (badExport) {
            require(!readOk, "family file split inside FINV was accepted as complete");
        } else {
            require(readOk, "complete control family file rejected");
            const auto result = TS1FamilyImport::Import(fixture.root.string(), family, {});
            require(!result.Ok, "neighborhood split inside NGBH was accepted as complete");
        }
        require(read(neighborhood) == before && fixture.characters() == 0 &&
                fs::is_empty(fixture.root / "Houses"), "physically truncated file partially imported the household");
    }
}

void verifyHomeExportRecovery(const fs::path& root) {
    using Bytes = std::vector<uint8_t>;
    const auto exports = root / "Export";
    const auto housePath = root / "Houses/House56.iff";
    const auto rosterPath = root / "Neighborhood.iff";
    fs::create_directories(exports);
    fs::create_directories(root / "Houses");
    fs::create_directories(root / "Characters");

    RawIffChunk family{"FAMI", 10, 0x10, "", Bytes(44, 0)};
    word(family.Data, 8, 0x46414d49);
    word(family.Data, 4, 7);
    word(family.Data, 12, 56);
    word(family.Data, 16, 42);
    word(family.Data, 20, 750);
    word(family.Data, 36, 1);
    word(family.Data, 40, person);
    write(rosterPath, {family, neighbors(true), strings("FAMs", 10, {"Resident household"})});
    RawIffChunk simulation{"SIMI", 1, 0x10, "", Bytes(34, 0)};
    simulation.Data[32] = 56;
    const std::vector<RawIffChunk> house{simulation};
    write(housePath, house);
    OBJD character;
    character.ObjectType = OBJDType::Person;
    character.GUID = person;
    character.BodyStringID = 201;
    character.CatalogStringsID = 2001;
    st::Writer definition(st::Endian::Little);
    require(character.Write(nullptr, definition), "cannot encode export character definition");
    write(root / "Characters/User00003.iff", {
        {"OBJD", 1, 0x10, "", definition.ToArray()},
        strings("STR#", 201, {"adult", "authored-body", "authored-head"}),
        strings("CTSS", 2001, {"Test resident", "Authored biography"}),
    });

    const auto neighborhood = read(rosterPath);
    const auto previousHouse = read(housePath);
    std::string error;
    const auto prepare = [&](TS1FamilyImport::PreparedExport& output) {
        error.clear();
        const bool ready = TS1FamilyImport::PrepareHomeExport(root.string(), 10, house, neighborhood, output, error);
        require(read(rosterPath) == neighborhood && read(housePath) == previousHouse,
            "preparing a household export wrote the home or neighborhood");
        return ready;
    };
    const auto writeImage = [&](const std::string& name, const Bytes& image) {
        require(RawIff::WriteFileAtomic((exports / name).string(), image), "cannot write export recovery image");
    };
    const auto images = [&] {
        std::map<std::string, Bytes> files;
        for (const auto& entry : fs::directory_iterator(exports))
            files.emplace(entry.path().filename().string(), read(entry.path()));
        return files;
    };
    const auto reset = [&] {
        for (const auto& entry : fs::directory_iterator(exports)) fs::remove(entry.path());
    };

    TS1FamilyImport::PreparedExport output;
    if (!prepare(output)) throw std::runtime_error("cannot prepare control household export: " + error);
    const auto canonicalName = output.Filename;
    const auto owned = output.Bytes;
    require(canonicalName == "Resident household_10.FAM" && !output.Before && images().empty(),
        "empty export directory changed during preparation");
    TS1FamFile reopened;
    require(TS1FamilyImport::ReadBytes(canonicalName, owned, reopened) &&
            reopened.Members.size() == 1 && reopened.Members.front().FirstName == "Test resident",
        "control export omitted the resident catalog text");
    std::vector<RawIffChunk> archive;
    require(RawIff::Parse(owned, archive, true), "cannot parse control export");
    auto* record = RawIff::Find(archive, "FAMI", 10);
    require(record != nullptr, "control export omitted the family");
    word(record->Data, 20, 850);
    const auto updated = RawIff::Build(archive);
    word(record->Data, 40, secondPerson);
    auto* neighbourChunk = RawIff::Find(archive, "NBRS", 1);
    require(neighbourChunk != nullptr, "control export omitted the roster");
    NBRS neighbourRecords;
    st::Reader source(neighbourChunk->Data, st::Endian::Little);
    neighbourRecords.Read(nullptr, source);
    neighbourRecords.NeighbourByID.at(3)->GUID = secondPerson;
    st::Writer changedRoster(st::Endian::Little);
    require(neighbourRecords.Write(nullptr, changedRoster), "cannot encode foreign roster");
    neighbourChunk->Data = changedRoster.ToArray();
    const auto foreign = RawIff::Build(archive);
    require(TS1FamilyImport::ReadBytes("Foreign.FAM", foreign, reopened) &&
            reopened.GUIDs == std::vector<uint32_t>{secondPerson}, "foreign control archive is malformed");

    const std::string alternate = "Former household name_10.fam";
    const std::string secondAlias = "Another household name_10.FAM";
    const auto expectRecovered = [&](const Bytes& before) {
        if (!prepare(output)) throw std::runtime_error("cannot recover owned household export: " + error);
        require(output.Filename == alternate && output.Before && *output.Before == before &&
                images() == std::map<std::string, Bytes>{{alternate, before}},
            "recovery changed the export name or its logical preimage");
        reset();
    };
    writeImage(alternate, owned);
    writeImage(alternate + ".new", updated);
    writeImage(alternate + ".bak", owned);
    expectRecovered(owned);
    writeImage(alternate + ".bak", owned);
    expectRecovered(owned);
    writeImage(alternate, owned);
    writeImage(alternate + ".new", Bytes(owned.begin(), owned.begin() + 80));
    expectRecovered(owned);

    const Bytes unknown{0xa1, 0xe2, 0xf3};
    writeImage(alternate, unknown);
    require(prepare(output) && output.Filename == canonicalName && !output.Before &&
            images() == std::map<std::string, Bytes>{{alternate, unknown}},
        "unrelated damaged export blocked Save or was modified");
    reset();

    const std::string generatedAlias = "Resident household (2)_10.FAM";
#ifndef _WIN32
    // Model a removable filesystem listing that omitted existing names while
    // direct path reads still work. Restore access even after a failed check.
    struct HideExportListing {
        fs::path Directory;
        fs::perms Previous;
        explicit HideExportListing(const fs::path& path)
            : Directory(path), Previous(fs::status(path).permissions()) {
            fs::permissions(Directory,fs::perms::owner_write|fs::perms::owner_exec);
        }
        ~HideExportListing() {
            std::error_code ignored;
            fs::permissions(Directory,Previous,ignored);
        }
        bool Effective() const {
            std::error_code error;
            static_cast<void>(fs::directory_iterator(Directory,error));
            return error==std::errc::permission_denied;
        }
    };
    writeImage(canonicalName, owned);
    {
        const HideExportListing hidden(exports);
        if (hidden.Effective()) {
            require(prepare(output) && output.Filename==canonicalName && output.Before==owned,
                "a directly accessible owned export was lost when omitted from the listing");
        }
    }
    reset();
    writeImage(canonicalName, foreign);
    writeImage(generatedAlias, foreign);
    {
        const HideExportListing hidden(exports);
        if (hidden.Effective()) {
            require(prepare(output) && output.Filename=="Resident household (3)_10.FAM" && !output.Before,
                "a directly accessible foreign export was accepted as a free filename");
        }
    }
    require(images()==std::map<std::string,Bytes>{{canonicalName,foreign},{generatedAlias,foreign}},
        "checking filenames omitted from the listing changed existing archives");
    reset();
#endif
    const auto commitPreparedHome = [&](bool fail) {
        using Transaction = FSO::Files::LotRezoneTransaction;
        std::vector<Transaction::Change> changes(3);
        require(Transaction::Capture(root.string(), 56, 1, neighborhood, changes[0], error) &&
                Transaction::Capture(root.string(), 56, 2, previousHouse, changes[1], error) &&
                Transaction::CaptureHomeExport(root.string(), 56, output.Filename, changes[2], error),
            "cannot capture prepared export save");
        require(!changes[2].Existed && !output.Before, "new alias collides with an existing file");
        changes[2].After = output.Bytes;
        return Transaction::Commit(root.string(), 56, changes, error, [fail](unsigned step) {
            return fail && step == 4;
        });
    };
    std::vector<RawIffChunk> previousNumber;
    require(RawIff::Parse(owned,previousNumber,true),"cannot parse previous-family fixture");
    word(RawIff::Find(previousNumber,"FAMI",10)->Data,16,41);
    const auto historicalRoster=RawIff::Build(previousNumber);
    for (const auto* historical : {&foreign, &unknown, &historicalRoster}) {
        // The foreign control shares the current FAMI ID and FamilyNumber.
        // Its residents differ, as after deleting and recreating a CAS family.
        writeImage(canonicalName, *historical);
        const auto original = images();
        require(prepare(output) && output.Filename == generatedAlias && !output.Before && images() == original,
            "historical conventional export prevented selecting a free alias");
        require(!commitPreparedHome(true) && images() == original && !fs::exists(root / ".odh-rezone-journal"),
            "failed first Save left a new alias or damaged the historical archive");
        require(commitPreparedHome(false) && images() == std::map<std::string, Bytes>{
                    {canonicalName, *historical}, {generatedAlias, owned}},
            "first Save did not preserve the historical archive and publish its own export");
        const auto committed = images();
        require(prepare(output) && output.Filename == generatedAlias && output.Before &&
                *output.Before == owned && images() == committed,
            "later Save abandoned its owned alias while the historical name remained");
        reset();
    }
    for (const std::string suffix : {".new", ".bak", ".tmp"}) {
        writeImage("Resident Household_10.fam", foreign);
        writeImage("Resident Household (2)_10.fAm" + suffix, unknown);
        const auto before = images();
        require(prepare(output) && output.Filename == "Resident household (3)_10.FAM" &&
                !output.Before && images() == before,
            "case variant or recovery companion did not reserve an export basename");
        reset();
    }

    const auto expectConflict = [&](const char* message) {
        const auto before = images();
        require(!prepare(output) && !error.empty() && images() == before, message);
        reset();
    };
    writeImage(alternate, owned);
    writeImage(alternate + ".new", foreign);
    expectConflict("a foreign companion was overwritten or ignored");
    writeImage(alternate, owned);
    writeImage(alternate + ".new", unknown);
    expectConflict("an unexplained companion was overwritten or ignored");
    writeImage(alternate + ".bak", owned);
    writeImage(secondAlias, updated);
    expectConflict("duplicate owned aliases caused recovery or created a third export");
    writeImage(canonicalName, foreign);
    writeImage(generatedAlias, owned);
    writeImage(generatedAlias + ".new", unknown);
    expectConflict("an alias with conflicting companions was bypassed on a later Save");
}
}
int main(){
    const auto root=fs::temp_directory_path()/("odh-family-import-recovery-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup{fs::path path;~Cleanup(){Content::Get()->WorldObjects.reset();std::error_code ec;fs::remove_all(path,ec);}}cleanup{root};
    try{
        verifyImportedLotTable();
        verifyInventoryImport(root / "inventory");
        verifyLegacyInventoryImport(root / "legacy-inventory");
        verifyRejectedInventories(root);
        verifyPhysicallyTruncatedInventories(root);
        verifyHomeExportRecovery(root / "home-export");
        {
            Fixture f(root/"normal");require(f.import().Ok,"normal real family import failed");f.verify();
            const auto old=read(f.root/"Neighborhood.iff");fs::remove(f.root/"Houses/House56.iff");
            const auto skipped=f.import();require(skipped.Ok&&skipped.Skipped,"explicit duplicate import no longer skips");
            require(!fs::exists(f.root/"Houses/House56.iff"),"ordinary duplicate import recreated deliberately deleted house");
            require(f.import(true).Ok,"authorized recovery of previously committed family failed");f.verify();
            require(read(f.root/"Neighborhood.iff")==old,"house-only recovery changed family or resident data");
        }
        {
            Fixture f(root/"house-failure");const auto before=read(f.root/"Neighborhood.iff");
            fs::remove(f.root/"Houses");{std::ofstream block(f.root/"Houses");block<<"blocked directory";}
            require(!f.import(true).Ok,"failed house write reported completed family");
            require(read(f.root/"Neighborhood.iff")==before,"failed house write committed residents before their house");
            fs::remove(f.root/"Houses");fs::create_directory(f.root/"Houses");
            require(f.import(true).Ok,"authorized retry failed after removing IO obstruction");f.verify();
        }
        {
            Fixture f(root/"custom-house");RawIffChunk custom;custom.Type="HOUS";custom.ID=1;custom.Data={9,8,7,6};
            write(f.root/"Houses/House56.iff",{custom});const auto before=read(f.root/"Houses/House56.iff");
            require(f.import(true).Ok,"family import with existing house failed");f.verify();
            require(read(f.root/"Houses/House56.iff")==before,"bootstrap overwrote existing house");
        }
        {
            Fixture f(root/"pending-patch");fs::create_directory(f.root/"Patch");
            fs::copy_file(f.root/"synthetic.FAM", f.root/"Patch/installer.FAM");
            auto results=TS1FamilyImport::ApplyPendingPatches(f.root.string());
            require(results.size()==1&&results[0].Ok,"explicit installer queue failed");f.verify();
            require(!fs::exists(f.root/"Patch/installer.FAM")&&fs::exists(f.root/"Patch/installer.FAM.applied"),
                    "committed installer source was not preserved/consumed");
            const auto neighborhood=read(f.root/"Neighborhood.iff");
            require(TS1FamilyImport::ApplyPendingPatches(f.root.string()).empty(),"consumed queue replayed");
            // Simulate interruption after the atomic neighbourhood commit and
            // before queue acknowledgement. The exact family must be reused.
            fs::rename(f.root/"Patch/installer.FAM.applied",f.root/"Patch/installer.FAM");
            results=TS1FamilyImport::ApplyPendingPatches(f.root.string());
            require(results.size()==1&&results[0].Ok&&results[0].Skipped,"committed installer retry duplicated family");
            f.verify();require(read(f.root/"Neighborhood.iff")==neighborhood,"installer retry rewrote committed residents");
            // Consuming the source prevents a later intentionally absent family
            // from being repopulated on load, without an absence-based heuristic.
            write(f.root/"Neighborhood.iff",{neighbors(false)});
            require(TS1FamilyImport::ApplyPendingPatches(f.root.string()).empty(),"deleted family resurrected from global defaults");
        }
        {
            Fixture f(root/"pending-installer-house");const auto data=f.templates();
            fs::copy_file(data/"TemplateCommunity/House56.iff",f.root/"Houses/House56.iff");
            const auto old=read(f.root/"Houses/House56.iff");fs::create_directory(f.root/"Patch");
            fs::copy_file(f.root/"synthetic.FAM",f.root/"Patch/synthetic.FAM");
            const auto result=TS1FamilyImport::ApplyPendingPatches(f.root.string(),data.string());
            require(result.size()==1&&result[0].Ok,"pending installer house was not completed");f.verify();
            require(read(f.root/"Houses/House56.iff")==RawIff::Build(f.family.HouseChunks),"pending family retained incompatible template house");
            require(read(f.root/"Houses/House56.iff.pre-family-template")==old,"pending installer lost permanent preimage");
        }
        {
            Fixture f(root/"applied-installer-house");const auto data=f.templates();f.oldReceipt(data);
            const auto old=read(f.root/"Houses/House56.iff"),nbh=read(f.root/"Neighborhood.iff");
            std::map<fs::path,std::vector<std::uint8_t>> chars;
            for(const auto& file:fs::directory_iterator(f.root/"Characters"))chars[file.path()]=read(file.path());
            const auto result=TS1FamilyImport::ApplyPendingPatches(f.root.string(),data.string());
            require(result.size()==1&&result[0].Ok&&!result[0].Skipped,"applied installer house was not repaired");
            require(read(f.root/"Houses/House56.iff")==RawIff::Build(f.family.HouseChunks),"repair did not install corresponding FAM house");
            require(read(f.root/"Houses/House56.iff.pre-family-template")==old,"repair preimage differs");
            require(read(f.root/"Neighborhood.iff")==nbh,"house repair rewrote roster");
            for(const auto& file:chars)require(read(file.first)==file.second,"house repair reset imported character");
            require(TS1FamilyImport::ApplyPendingPatches(f.root.string(),data.string()).empty(),"repair was not idempotent");
        }
        for(int mode=0;mode<8;++mode){
            Fixture f(root/("preserve-applied-"+std::to_string(mode)));const auto data=f.templates();f.oldReceipt(data);
            auto house=f.root/"Houses/House56.iff";
            if(mode==0){RawIffChunk edit;edit.Type="HOUS";edit.ID=1;edit.Data={1,2,3,4};write(house,{edit});}
            if(mode==1)fs::remove(house);
            if(mode==2)write(f.root/"Neighborhood.iff",{neighbors(false)}); // deleted household
            if(mode==3){ // moved household
                std::vector<RawIffChunk> chunks;require(RawIff::Parse(read(f.root/"Neighborhood.iff"),chunks),"parse fixture");
                for(auto& chunk:chunks)if(chunk.Type=="FAMI")word(chunk.Data,12,57);
                write(f.root/"Neighborhood.iff",chunks);
            }
            if(mode==4){std::ofstream changed(f.root/"Patch/synthetic.FAM.applied",std::ios::app|std::ios::binary);changed.put('x');}
            if(mode==5)for(const auto& file:fs::directory_iterator(f.root/"Characters"))fs::remove(file.path());
            if(mode==6){ // changed family member, despite same lot and resident still present
                std::vector<RawIffChunk> chunks;require(RawIff::Parse(read(f.root/"Neighborhood.iff"),chunks),"parse fixture");
                for(auto& chunk:chunks)if(chunk.Type=="FAMI")word(chunk.Data,40,person+1);
                write(f.root/"Neighborhood.iff",chunks);
            }
            const auto before=fs::exists(house)?read(house):std::vector<std::uint8_t>{};
            const auto roster=read(f.root/"Neighborhood.iff");
            const auto result=TS1FamilyImport::ApplyPendingPatches(f.root.string(),mode==7?std::string():data.string());
            require(result.empty(),"consumed receipt replayed absent, edited, untrusted, moved or incomplete family");
            require((fs::exists(house)?read(house):std::vector<std::uint8_t>{})==before&&read(f.root/"Neighborhood.iff")==roster,
                "ineligible repair changed house or roster");
            require(!fs::exists(house.string()+".pre-family-template"),"ineligible repair wrote preimage");
        }
        {
            Fixture f(root/"conflicting-preimage");const auto data=f.templates();f.oldReceipt(data);
            const auto house=f.root/"Houses/House56.iff";const auto before=read(house);
            {std::ofstream bad(house.string()+".pre-family-template");bad<<"preexisting unrelated bytes";}
            const auto result=TS1FamilyImport::ApplyPendingPatches(f.root.string(),data.string());
            require(result.size()==1&&!result[0].Ok&&read(house)==before,"conflicting preimage was overwritten or ignored");
        }
#if defined(__linux__)
        {
            Fixture f(root/"external-patch");
            fs::create_directory(root/"outside-queue");
            fs::copy_file(f.root/"synthetic.FAM",root/"outside-queue/installer.FAM");
            fs::create_directory_symlink(root/"outside-queue",f.root/"Patch");
            const auto before=read(f.root/"Neighborhood.iff");
            const auto results=TS1FamilyImport::ApplyPendingPatches(f.root.string());
            require(results.size()==1&&!results[0].Ok,"external symlink queue admitted");
            require(fs::exists(root/"outside-queue/installer.FAM")&&read(f.root/"Neighborhood.iff")==before,
                    "rejected external queue changed files");
        }
#endif
        std::cout<<"real FAM: inventory transfer, import, house failure/retry, household export recovery and house preservation passed\n";
        return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
