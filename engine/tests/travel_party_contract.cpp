/* SPDX-License-Identifier: MPL-2.0 */
// Pinned Alex FreeSO VMGenericTS1Call transit protocol. The controller values
// above 1 belong to caller/date trips, not an approximate family-size flag.
#include "simantics/engine/VMTS1Travel.h"
#include "simantics/engine/VMTS1MotiveEffects.h"
#include "simantics/engine/VMTS1PersonDataState.h"
#include <array>
#include <iostream>
#include <stdexcept>
using FSO::SimAntics::Engine::Utils::VMTS1Travel;
int main() {
    struct Destination { int16_t Lot; bool HouseholdDefault; };
    const Destination destinations[] = {
        {-1,false},{0,false},{21,false},{30,false}, // return and Downtown
        {39,false},{40,true},{49,true},{50,false}, // Vacation boundaries
        {57,false},{58,true},{59,false},{60,false},{61,true},{62,false},
        {69,false},{70,true},{75,true},{76,false}, // Old Town, not every residential lot
        {81,false},{89,false},{90,false},{91,false},{99,false} // Studio and Magic
    };
    int cases=0;
    for (auto d:destinations) for (int16_t mode:{int16_t(-1),int16_t(0),int16_t(1),int16_t(2),int16_t(75)}) {
        const auto actual=VMTS1Travel::TransitInfoForDestination(d.Lot,mode);
        const auto expected=mode<=0 && d.HouseholdDefault ? int16_t(1):mode;
        if(actual!=expected || VMTS1Travel::IsWholeFamilyTransit(actual)!=(expected==1))
            throw std::runtime_error("Destination changed an explicit party mode or lost its household default");
        ++cases;
    }
    std::cout<<"travel party protocol: "<<cases<<" destination/mode cases passed\n";
    using FSO::Files::Formats::IFF::Chunks::InventoryItem;
    std::vector<InventoryItem> inventory;
    auto token=[&](uint32_t slot,uint16_t type,int16_t value) {
        InventoryItem item;item.GUID=slot;item.Type=type;item.Count=uint16_t(value);inventory.push_back(item);
    };
    std::array<int16_t,7> motives{{-31,27,-67,44,-15,18,-9}};
    std::array<int16_t,3> fameEffects{};
    int16_t outfit = 0;
    const auto saved=motives;
    int writes=0;
    auto apply=[&](uint32_t slot,int16_t value){
        if (slot < 7) motives.at(slot)=value;
        else if (slot == 9 || slot == FSO::SimAntics::Engine::Utils::TS1ClassicVacationOutfitKey) outfit=value;
        else fameEffects.at(slot-10)=value;
        ++writes;
    };
    // A saved visitor has only the clock or unknown metadata left; unrelated
    // inventory can even use a motive slot's GUID without being an effect.
    token(7,2,18);token(8,2,35);token(9,2,3);token(13,2,4);token(0,4,99);
    FSO::SimAntics::Engine::Utils::ApplyTS1ArrivalEffects(inventory,apply);
    if(motives!=saved || writes || inventory.size()!=5) throw std::runtime_error("metadata-only arrival changed saved motives/inventory");
    token(2,2,0);token(3,2,-48);token(3,2,77);
    FSO::SimAntics::Engine::Utils::ApplyTS1ArrivalEffects(inventory,apply);
    if(writes!=2 || motives[2]!=0 || motives[3]!=-48 || motives[0]!=saved[0] || motives[4]!=saved[4] || inventory.size()!=5)
        throw std::runtime_error("partial effects lost zero/signed/first-value semantics or touched unrelated state");
    const auto after=motives;
    FSO::SimAntics::Engine::Utils::ApplyTS1ArrivalEffects(inventory,apply);
    if(motives!=after || writes!=2) throw std::runtime_error("arrival replay reapplied consumed effects");
    token(10,2,33);token(11,2,34);
    FSO::SimAntics::Engine::Utils::ApplyTS1ArrivalEffects(inventory,apply);
    if(writes!=2 || inventory.size()!=7 || inventory[5].Count!=33 || inventory[6].Count!=34)
        throw std::runtime_error("arrival treated legacy companion entries as fame");
    inventory.resize(5);
    for(uint32_t i=0;i<7;++i)token(i,2,int16_t(10+i));
    token(10,2,80);token(11,2,5);token(12,2,4);
    FSO::SimAntics::Engine::Utils::ApplyTS1ArrivalEffects(inventory,apply);
    for(uint32_t i=0;i<7;++i)if(motives[i]!=int16_t(10+i))throw std::runtime_error("complete arrival lost a motive effect");
    if(fameEffects!=std::array<int16_t,3>{{80,5,4}} || outfit!=3 || inventory.size()!=4 || writes!=13)
        throw std::runtime_error("complete arrival lost outfit/fame or consumed unrelated travel metadata");
    token(12,2,2);
    FSO::SimAntics::Engine::Utils::ApplyTS1ArrivalEffects(inventory,apply);
    if(fameEffects!=std::array<int16_t,3>{{80,5,2}} || outfit!=3 || inventory.size()!=4 || writes!=14)
        throw std::runtime_error("an unambiguous partial fame record was lost");
    inventory.clear();
    token(9,2,2);token(10,2,33);token(11,2,34);
    FSO::SimAntics::Engine::Utils::BindTS1ClassicVacationOutfit(inventory,2);
    FSO::SimAntics::Engine::Utils::ApplyTS1ArrivalEffects(inventory,apply);
    if (writes!=14 || inventory.size()!=3)
        throw std::runtime_error("an unrelated arrival consumed a pending vacation outfit");
    using Arrival = FSO::SimAntics::Engine::Utils::TS1ArrivalEffectsContext;
    FSO::SimAntics::Engine::Utils::ApplyTS1ArrivalEffects(inventory,apply,Arrival::VacationFamily);
    if(outfit!=2 || writes!=15 || inventory.size()!=2 || inventory[0].Count!=33 || inventory[1].Count!=34)
        throw std::runtime_error("classic vacation arrival lost its outfit or misread ambiguous fame");
    inventory.clear();
    token(11,2,48); // Also a valid neighbour ID in the original game.
    FSO::SimAntics::Engine::Utils::ApplyTS1ArrivalEffects(inventory,apply,Arrival::StudioCaller);
    if(writes!=15 || inventory.size()!=1 || inventory[0].GUID!=11)
        throw std::runtime_error("an unbound record was interpreted as partial fame");
    std::array<int16_t,3> earlyFame{{80,5,2}};
    const auto restoreFame = [&](size_t slot,int16_t value){earlyFame.at(slot)=value;};
    FSO::SimAntics::Engine::Utils::RestoreTS1ClassicStudioFame(inventory,{90,5,3},restoreFame);
    if(inventory[0].GUID!=11 || earlyFame!=std::array<int16_t,3>{{80,5,2}})
        throw std::runtime_error("a raw record conflicting with saved fame was bound");
    FSO::SimAntics::Engine::Utils::RestoreTS1ClassicStudioFame(inventory,{90,48,3},restoreFame);
    if(earlyFame!=std::array<int16_t,3>{{80,48,2}} || inventory.size()!=1)
        throw std::runtime_error("initial Studio fame changed an absent field or consumed the packet");
    FSO::SimAntics::Engine::Utils::ApplyTS1ArrivalEffects(inventory,apply);
    if(writes!=15 || inventory.size()!=1)
        throw std::runtime_error("an unrelated arrival consumed bound Studio fame");
    FSO::SimAntics::Engine::Utils::ApplyTS1ArrivalEffects(inventory,apply,Arrival::StudioCaller);
    if(writes!=16 || !inventory.empty() || fameEffects!=std::array<int16_t,3>{{80,48,2}})
        throw std::runtime_error("Studio arrival did not preserve the two absent fame fields");
    token(FSO::SimAntics::Engine::Utils::TS1ClassicStudioFameFirstKey,2,91);
    token(10,2,82);token(11,2,9);token(12,2,3);
    FSO::SimAntics::Engine::Utils::ApplyTS1ArrivalEffects(inventory,apply,Arrival::StudioCaller);
    if(writes!=19 || !inventory.empty() || fameEffects!=std::array<int16_t,3>{{82,9,3}})
        throw std::runtime_error("old partial transfer overrode complete fame");
    token(10,2,92);token(11,2,14);token(12,2,4);
    FSO::SimAntics::Engine::Utils::RestoreTS1ClassicStudioFame(inventory,{92,14,4},restoreFame);
    if(earlyFame!=std::array<int16_t,3>{{92,14,4}} || inventory.size()!=3 || inventory.back().GUID!=12)
        throw std::runtime_error("initial complete Studio fame did not keep the original packet");

    using FSO::SimAntics::Engine::Utils::BindTS1ClassicVacationReturnOutfit;
    inventory.clear();
    token(9,2,17); token(2,2,35); token(0x842a8c3b,6,6);
    FSO::SimAntics::Engine::Utils::ApplyTS1ArrivalEffects(inventory,apply);
    if(inventory.size()!=2 || inventory[0].GUID!=9 || outfit!=2)
        throw std::runtime_error("unrelated arrival consumed the winter wardrobe");
    BindTS1ClassicVacationReturnOutfit(inventory,2);
    FSO::SimAntics::Engine::Utils::ApplyTS1ArrivalEffects(inventory,apply,Arrival::VacationReturn);
    if(outfit!=17 || inventory.size()!=1 || inventory[0].GUID!=0x842a8c3b || inventory[0].Count!=6)
        throw std::runtime_error("vacation return did not consume the winter wardrobe or preserve the score");
    token(9,2,2);
    BindTS1ClassicVacationReturnOutfit(inventory,2);
    FSO::SimAntics::Engine::Utils::ApplyTS1ArrivalEffects(inventory,apply,Arrival::VacationReturn);
    if(outfit!=17 || inventory.size()!=2 || inventory.back().GUID!=9)
        throw std::runtime_error("vacation return treated an ambiguous family size as swimwear");
    BindTS1ClassicVacationReturnOutfit(inventory,3);
    FSO::SimAntics::Engine::Utils::ApplyTS1ArrivalEffects(inventory,apply,Arrival::VacationReturn);
    if(outfit!=2 || inventory.size()!=1)
        throw std::runtime_error("vacation return lost unambiguous swimwear");
    token(9,2,17); token(9,2,17);
    BindTS1ClassicVacationReturnOutfit(inventory,2);
    FSO::SimAntics::Engine::Utils::ApplyTS1ArrivalEffects(inventory,apply,Arrival::VacationReturn);
    if(outfit!=2 || inventory.size()!=3)
        throw std::runtime_error("vacation return consumed duplicate wardrobe records");
    std::cout<<"travel arrival effects: metadata-only, partial/zero/signed, duplicates, replay, full, and vacation arrival/return passed\n";
    // Same import boundary used on real return. The canonical importer supplies
    // neighbour data; a stale house must not win over earned skills/fame, and a
    // caller-only trip must not replace the household left at home.
    std::array<int16_t,101> home{}, neighbour{};
    for(size_t i=0;i<home.size();++i) { home[i]=int16_t(100+i); neighbour[i]=int16_t(500+i); }
    home[11]=0; neighbour[11]=93;
    neighbour[80]=245; neighbour[81]=3; neighbour[82]=1;
    const auto originalHome=home;
    const std::vector<uint32_t> travellers{0xC07F6184};
    int imports=0;
    auto refresh=[&](uint32_t guid) {
        return FSO::SimAntics::Engine::Utils::RefreshReturningTS1Person(guid,travellers,
            [&](int field){return home.at(field);},
            [&](int field,int16_t value){home.at(field)=value;},
            [&](){++imports;home=neighbour;return true;});
    };
    if(refresh(0xC0C6298E) || imports || home!=originalHome)
        throw std::runtime_error("return imported neighbour state into a non-traveller");
    if(!refresh(0xC07F6184) || imports!=1 || home[11]!=93 || home[80]!=245 || home[81]!=3 || home[82]!=1)
        throw std::runtime_error("return lost canonical skill/fame progress");
    // Explicit representative execution fields, independent of the helper's
    // iteration, protect against accidentally importing a running route/queue.
    for(int field:{0,8,22,23,25,27,28,33,37,38,39,40,41,42,43,44,45,59,62,64,71,74,77,78})
        if(home[field]!=originalHome[field])throw std::runtime_error("return replaced local transient person state");
    constexpr int greet=int(FSO::SimAntics::Model::VMPersonDataVariable::GreetStatus);
    for(int16_t value:{int16_t(1),int16_t(2)}) {
        home[greet]=value;
        // Exercise the same return wrapper with the reset performed by the
        // canonical importer, rather than allowing a pre-matched source value.
        FSO::SimAntics::Engine::Utils::RefreshReturningTS1Person(0xC07F6184,travellers,
            [&](int field){return home.at(field);},
            [&](int field,int16_t v){home.at(field)=v;},
            [&](){home=neighbour;home[greet]=0;return true;});
        if(home[greet]!=value)throw std::runtime_error("durable return refresh reset the resident greeting");
    }
    std::cout<<"travel persistent person: caller-only selection, charisma/fame and local execution state passed\n";
}
