/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// FSO.SimAntics.Model.VMSetToNextCache
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include <unordered_map>
#include "world/model/LotTilePos.h"
namespace FSO { namespace SimAntics {
class VMEntity; class VMContext;
namespace Model {
class VMSetToNextCache {
public:
    std::vector<VMEntity*> Avatars;
    std::vector<VMEntity*> TS1Persons;
    explicit VMSetToNextCache(VMContext* context) : Context(context) {}
    void RegisterCategory(VMEntity* obj, int16_t category);
    void RemoveCategory(VMEntity* obj, int16_t category);
    void RegisterObjectPos(VMEntity* ent);
    void UnregisterObjectPos(VMEntity* ent);
    /// Debug function. Call to make sure positions are correctly registered.
    void VerifyPositions();
    void NewObject(VMEntity* obj);
    void RemoveObject(VMEntity* obj);
    std::size_t RegisteredObjectCount() const { return RegisteredObjects; }
    std::vector<VMEntity*>* GetObjectsAt(const FSO::LotView::Model::LotTilePos& pos);
    std::vector<VMEntity*>* GetObjectsByGUID(uint32_t guid);
    const std::vector<VMEntity*>* SearchTS1ObjectsByGUID(uint32_t guid);
    std::vector<VMEntity*>* GetObjectsByCategory(int16_t category);
private:
    struct GUIDSearch {
        std::vector<VMEntity*> Objects;
        bool TS1Visited = false;
    };
    VMContext* Context;
    std::size_t RegisteredObjects = 0;
    std::unordered_map<int32_t, std::vector<VMEntity*>> TileToObjects;
    std::unordered_map<int16_t, std::vector<VMEntity*>> ObjectsByCategory;
    std::unordered_map<uint32_t, GUIDSearch> ObjectsByGUID;
    int32_t GetOffest(const FSO::LotView::Model::LotTilePos& pos);
};
}}}
