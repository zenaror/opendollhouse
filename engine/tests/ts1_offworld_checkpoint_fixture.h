// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "files/formats/iff/IffRawFile.h"
#include "files/formats/iff/chunks/ARRYWriter.h"
#include "files/formats/iff/chunks/OBJMWriter.h"
#include "simantics/VMArchitecture.h"
#include "simantics/VMContext.h"
#include "simantics/entities/VMEntity.h"

#include <algorithm>
#include <stdexcept>

namespace odh::test {

// These persistence tests need a valid classic graph, but exercise neither
// physical placement nor relationships. All their objects share one definition.
inline void WriteOffworldCheckpointGraph(
    FSO::SimAntics::VMContext& context,
    const FSO::Files::Formats::IFF::Chunks::OBJD& definition,
    FSO::Files::Formats::IFF::IffRawFile& house)
{
    using namespace FSO::Files::Formats::IFF::Chunks;

    st::Writer typeBytes(st::Endian::Little);
    typeBytes.WriteUInt32(0);
    typeBytes.WriteUInt32(2);
    typeBytes.WriteUInt32(0x6f626a74);
    typeBytes.WriteUInt32(definition.GUID);
    for (int i = 0; i < 4; ++i) typeBytes.WriteUInt16(0);
    typeBytes.WriteUInt16(1);
    typeBytes.WriteUInt16(uint16_t(definition.ObjectType));
    typeBytes.WriteByte('x');
    typeBytes.WriteByte(0);

    st::Reader typeInput(typeBytes.ToArray());
    OBJT types;
    types.Read(nullptr, typeInput);

    const auto state = context.TS1CaptureHierarchy();
    std::vector<OBJMRecordOut> objects;
    for (const auto& [id, saved] : state.Records) {
        if (saved.GUID != definition.GUID ||
            saved.Position != FSO::LotView::Model::LotTilePos::OUT_OF_WORLD ||
            std::any_of(saved.Node.Slots.begin(), saved.Node.Slots.end(), [](int slot) { return slot != 0; }))
            throw std::logic_error("expected an isolated off-world checkpoint fixture");

        OBJMRecordOut record;
        record.ObjectID = id;
        record.TypeID = 1;
        auto& instance = record.Instance;
        instance.OBJT = &types.Entries.front();
        instance.X = saved.Position.x;
        instance.Y = saved.Position.y;
        instance.Level = saved.Position.Level;
        instance.ObjectData.resize(OBJMInstance::ObjectDataCount);
        instance.ObjectData[2] = saved.RawContainer;
        instance.ObjectData[3] = saved.RawPhysicalSlot;
        instance.ObjectData[11] = id;
        instance.ObjectData[14] = saved.RawHierarchySlot;
        instance.ObjectData[26] = saved.RawParent;
        instance.ObjectData[67] = saved.RawSlotCount;
        instance.SavedSlotRecordCount = int32_t(saved.Node.Slots.size());
        instance.Slots.resize(saved.Node.Slots.size() - 1);
        objects.push_back(std::move(record));
    }
    house.Set("objt", 0, typeBytes.ToArray());
    house.Set("ObjM", 1, WriteOBJMChunk(0, 0x49, objects, {}));

    const auto& arch = *context.Architecture();
    for (size_t story = 0; story < state.TileHeads.size(); ++story) {
        const auto& heads = state.TileHeads[story];
        if (std::any_of(heads.begin(), heads.end(), [](int id) { return id != 0; }))
            throw std::logic_error("off-world checkpoint fixture has a tile occupant");
        house.Set("Arry", uint16_t(3 + 100 * story),
                  WriteARRYChunk(arch.Width, arch.Height, 2, std::vector<uint8_t>(heads.size() * 2)));
    }
}

} // namespace odh::test
