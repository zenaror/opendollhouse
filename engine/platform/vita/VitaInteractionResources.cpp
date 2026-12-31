/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaInteractionResources.h"
#include "app/LotSession.h"
#include "content/ContentManager.h"
#include "files/formats/iff/PIFFRegistry.h"
#include "files/formats/iff/chunks/BHAV.h"
#include "files/formats/iff/chunks/TTAB.h"
#include "simantics/VM.h"
#include "simantics/entities/VMAvatar.h"
#include "files/formats/iff/chunks/OBJf.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "files/formats/iff/chunks/SLOT.h"
#include "files/formats/iff/chunks/STR.h"
#include "files/formats/iff/chunks/TTAs.h"
#include <map>
#include <set>

namespace odh::vita {
bool PrepareInteractionResource(simapp::LotSession& lot) {
    using namespace FSO::Files::Formats::IFF;
    using Chunks::BHAV;
    if (!lot.VM() || !lot.CanEnterLive()) return false;
    auto* content = FSO::Content::Content::Get();
    if (!content || !content->WorldObjects) return false;

    // Different actors can offer the same menu. Resolve an action in its
    // own semiglobal scope, and count each distinct action tree once.
    std::map<IffFile*, std::set<uint16_t>> actions;
    for (auto* entity : lot.VM()->Entities) {
        auto* actor = dynamic_cast<FSO::SimAntics::VMAvatar*>(entity);
        if (!actor || actor->Dead || actor->GhostImage || !actor->TreeTable || !actor->SemiGlobal) continue;
        auto* iff = actor->SemiGlobal->MainIff();
        if (!iff) continue;
        auto& ids = actions[iff];
        for (const auto& item : actor->TreeTable->Interactions) {
            if (item && item->ActionFunction >= 8192) ids.insert(item->ActionFunction);
        }
    }

    std::map<uint32_t, unsigned> counts;
    for (const auto& [iff, ids] : actions) {
        for (auto* chunk : iff->SilentListAll()) {
            if (!chunk->ChunkProcessed || chunk->ChunkType != "BHAV" || !ids.count(chunk->ChunkID)) continue;
            std::set<uint32_t> references;
            for (const auto& op : static_cast<const BHAV*>(chunk)->Instructions) {
                if (op.Opcode != 42 || (op.Operand[5] & 4)) continue; // dynamic neighbor
                const auto& b = op.Operand;
                references.insert(uint32_t(b[0]) | uint32_t(b[1]) << 8 |
                                  uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24);
            }
            for (auto guid : references) ++counts[guid];
        }
    }

    auto& provider = *content->WorldObjects;
    uint32_t selected = 0;
    unsigned best = 1;
    for (const auto& [guid, count] : counts) {
        if (count <= best) continue;
        const auto it = provider.Entries.find(guid);
        if (it == provider.Entries.end()) continue;
        const auto& ref = it->second;
        if (ref.Person || ref.Source != FSO::Content::GameObjectSource::Far ||
            provider.HasShadowedObject(guid) || PIFFRegistry::GetPIFFs(ref.FileName + ".iff")) continue;
        if (!provider.UnloadedObjectFile(guid, 512u * 1024)) continue;
        selected = guid;
        best = count;
    }
    if (!selected) return false;
    const auto* object = provider.Get(selected, false);
    if (!object || !object->OBJ || !object->Resource) return false;

    // Resolve the same immutable chunks as VMEntity's constructor. Leave
    // attribute values, action checks and instance creation to the live tick.
    const auto& definition = *object->OBJ;
    auto* resource = object->Resource;
    if (definition.UsesFnTable) resource->Get<Chunks::OBJf>(definition.ChunkID);
    resource->Get<Chunks::SLOT>(definition.SlotID);
    resource->Get<Chunks::STR>(256);
    const auto table = definition.TreeTableID;
    if (resource->Get<Chunks::TTAB>(table)) {
        resource->Get<Chunks::TTAs>(table);
    } else if (auto* shared = resource->SemiGlobal) {
        shared->Get<Chunks::TTAB>(table);
        shared->Get<Chunks::TTAs>(table);
    }
    return true;
}
}
