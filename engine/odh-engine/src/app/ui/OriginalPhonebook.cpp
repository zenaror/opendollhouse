/* SPDX-License-Identifier: MPL-2.0 */
#include "app/ui/OriginalPhonebook.h"
#include "app/ui/OriginalTextEncoding.h"
#include "app/cas/CASSimPreview.h"
#include "app/front/ResGraphics.h"
#ifndef __3DS__
#include "app/ui/OriginalPCUI.h"
#include "odh/avatar_body.hpp"
#endif
#include "app/LotSession.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "content/TS1PersonalText.h"
#include "simantics/VM.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/model/VMPersonDataVariable.h"
#include "files/formats/iff/chunks/CTSS.h"
#include "files/formats/iff/chunks/BMP.h"
#include "files/formats/iff/chunks/FAMI.h"
#include "files/formats/iff/chunks/STR.h"
#include "phonebook_candidates.hpp"
#include <unordered_map>
namespace simapp { namespace original {
using namespace FSO::SimAntics;
using namespace FSO::SimAntics::Model;
using namespace FSO::Files::Formats::IFF::Chunks;
Canvas PhonebookPortrait(uint32_t guid, [[maybe_unused]] bool desktop) {
    auto* content = FSO::Content::Content::Get();
    auto object = content && guid ? content->WorldObjects->Get(guid, true) : nullptr;
    if (!object || !object->OBJ || !object->Resource) return {};
    Canvas portrait;
    if (auto bmp = object->Resource->Get<BMP>(2002)) {
        Canvas faces;
        if (front::DecodeImage(bmp->GetData(), faces, true) && faces.Width >= 3)
            front::Crop(faces, portrait, 0, 0, faces.Width / 3, faces.Height);
    } else if (auto bmp = object->Resource->Get<BMP>(2004)) {
        front::DecodeImage(bmp->GetData(), portrait, true);
    }
    if (portrait.Width) return portrait;
    auto strings = object->Resource->Get<STR>(object->OBJ->BodyStringID);
    if (!strings) return {};
#ifndef __3DS__
    if (desktop) {
        odh::AvatarBodyStrings body;
        body.avatar_type = strings->GetString(0);
        body.body = strings->GetString(1);
        body.body = body.body.substr(0, body.body.find(';'));
        body.head = strings->GetString(2);
        for (size_t i = 0; i < body.hands.size(); ++i) body.hands[i] = strings->GetString(int(i + 17));
        Canvas faces;
        if (OriginalPCUI::Get().GenerateFaces(body, faces))
            front::Crop(faces, portrait, 0, 0, faces.Width / 3, faces.Height);
        return portrait;
    }
#endif
    return cas::CASSimPreview::SavedHUDPortrait(*strings);
}

void PreparePhonebook(LotSession& session,PendingDialog& dialog,bool desktop){
    odh_host::PhonebookSnapshot snapshot;
    auto content=FSO::Content::Content::Get();
    auto provider=content?content->Neighborhood.get():nullptr;
    auto caller=dynamic_cast<VMAvatar*>(session.VM()->GetObjectById(dialog.CallerID));
    auto nid=caller?caller->GetPersonData(VMPersonDataVariable::NeighborId):0;
    auto owner=provider?provider->GetNeighborByID(nid):nullptr;
    snapshot.caller_current=caller&&!caller->Dead&&owner&&owner->Unknown1==1&&owner->GUID==caller->Object->OBJ->GUID;
    snapshot.relationships_current=snapshot.caller_current;
    if(caller){dialog.ChoiceCallerGUID=caller->Object->OBJ->GUID;dialog.ChoiceCallerNID=nid;dialog.ChoiceCallerThread=caller->Thread.get();}
    using FSO::Content::TS1::TS1NeighborhoodProvider;
    constexpr auto familyField = TS1NeighborhoodProvider::PERSON_FAMILY_NUMBER;
    constexpr auto genderField = static_cast<size_t>(VMPersonDataVariable::Gender);
    constexpr int16_t firstServiceFamily = 2000; // Original phonebook permits these families without a house.
    if (snapshot.caller_current) {
        const auto callerFamily = owner->PersonData.size() > familyField
            ? owner->PersonData[familyField] : int16_t(0);
        // Family rosters supply membership. A Sim's last recorded person data
        // can still point to their former family after a move.
        std::unordered_map<int16_t, int16_t> callableMembers;
        for (const auto* family : provider->ListFamilies()) {
            const auto familyId = static_cast<int16_t>(family->ChunkID);
            if (!familyId || familyId == callerFamily ||
                (familyId < firstServiceFamily && family->HouseNumber < 1)) continue;
            for (const auto guid : family->FamilyGUIDs) {
                int16_t memberId = 0;
                if (provider->GetNeighborIDForGUID(guid, memberId)) callableMembers.emplace(memberId, familyId);
            }
        }
        for (const auto key : owner->OrderedRelationshipKeys()) {
            const auto& relationship = owner->Relationships.at(key);
            if (relationship.empty()) continue;
            const auto id = static_cast<int16_t>(static_cast<uint32_t>(key) & 65535U);
            const auto member = callableMembers.find(id);
            if (member == callableMembers.end()) continue;
            const auto* neighbor = provider->GetNeighborByID(id);
            if (!neighbor || neighbor->Unknown1 != 1 || neighbor->PersonData.size() <= genderField) continue;
            snapshot.relationship_keys.push_back(key);
            snapshot.neighbors.push_back({id, neighbor->GUID, true, member->second, neighbor->PersonData[genderField]});
        }
    }
    const auto names=[&](int16_t,uint32_t guid)->std::optional<std::string>{
        auto object=content->WorldObjects->Get(guid,true);
        if(!object||!object->Resource||!object->OBJ)return {};
        const auto personal=FSO::Content::TS1::ResolvePersonalText(object->Resource->Get<CTSS>(object->OBJ->CatalogStringsID));
        if(personal.Ambiguous||(!personal.SourceLanguage&&!personal.UTF8)||personal.Value(0).empty())return {};
        return PersonalLabelUTF8(personal.Value(0),personal.SourceLanguage,personal.UTF8,personal.Ambiguous);
    };
    const auto result=odh_host::select_phonebook_choices(snapshot,names);
    dialog.ChoicesReady=result.ready;dialog.ChoicesDiagnostic=result.diagnostic;
    if(!result.ready)printf("[phonebook] contact authority unavailable: %s\n",result.diagnostic.c_str());
    for(const auto& choice:result.choices){
        PendingDialogChoice entry;entry.Label=choice.label;entry.Value=choice.value;
        auto neighbor=provider->GetNeighborByID(int16_t(choice.value));entry.GUID=neighbor->GUID;
        if (desktop) entry.Portrait = PhonebookPortrait(entry.GUID, true);
        dialog.Choices.push_back(std::move(entry));
    }
}
}}
