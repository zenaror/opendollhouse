/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// sims — the App's top-level screen flow (App members kept here, next to the front end they drive):
//
//   Boot -> Front (intro, loading screen, neighbourhood, Create-A-Sim)  --enter lot-->  Loading  -->  Live
//   Live --Options "Neighborhood" / "Quit" (+ "Save?" dialog)-->  Front / quit
//
// TS1(sims): the dialogs are the game's own (STR#153 AppStrings 3/4 "Save" "Do you want to save the game?",
// 5/6 "Quit?" "Do you want to save before quitting?"; STR#152 Yes/No/Cancel).
#include "files/SafeFile.h" // FIX(sims) SAVE
#include "app/App.h"
#include "app/Font.h"
#include "app/front/FrontAudio.h"
#include "app/front/FrontEnd.h"
#include "app/front/FrontStrings.h"
#include "app/front/FrontUI.h"
#include "app/front/GameOptions.h"
#include "app/front/LotSave.h"
#include "app/front/SimDialogView.h"
#include "app/front/SaveOverlay.h"
#include "app/ui/OriginalTextEncoding.h"
#include "simantics/VM.h"
#include "simantics/primitives/VMSpecialEffect.h"
#include "simantics/VMContext.h"
#include "simantics/entities/VMAvatar.h"
#include "vitaboy/SimAvatar.h"
#include "world/World.h"
#include "files/FilePool.h"
#include "files/LoadProgress.h"
#include "app/front/TS1Font.h"
#include <new>
#include "simantics/engine/VMTS1Travel.h"
#include "files/formats/iff/chunks/STR.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "files/formats/iff/chunks/FAMI.h"
#include "files/formats/iff/IffFile.h"
#include "vitaboy/content/TS1AvatarProvider.h"
#include "app/ui/UIGraphics.h"
#include "app/ui/GameText.h"
#include "app/buy/UICatalog.h"
#include "app/buy/UIObjectHolder.h"
#include "app/build/UIBuildMode.h"
#include "app/live/UIHeadlineRenderer.h"
#include "audio/GameAudio.h"
#include <algorithm>
#include <cstdio>
#include <cctype>
#include <random>
#include <unordered_set>
#include <utility>

namespace simapp {

static bool FlowFileExists(const std::string& p) {
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

template <class Save>
static bool SaveAndDismissTutorialGuide(Save save) {
    const auto* content = FSO::Content::Content::Get();
    auto* neighbourhood = content && content->Neighborhood ? content->Neighborhood->Neighborhood : nullptr;
    auto* guideDismissed = neighbourhood
        ? &neighbourhood->NeighborhoodData[neighbourhood->TutorialGuideDismissed] : nullptr;
    // Publish the guide change with the ordinary lot save. Merely entering
    // a house, or returning to the map without saving, keeps the guide.
    struct GuideSave {
        int16_t* Word;
        int16_t Before;
        bool Saved = false;
        ~GuideSave() { if (Word && !Saved) *Word = Before; }
    } guide{guideDismissed, guideDismissed ? *guideDismissed : int16_t(0)};
    if (guideDismissed) *guideDismissed = 1;

    guide.Saved = save();
    return guide.Saved;
}

static bool SavePendingTutorialCompletion(LotSession& session, std::string& error) {
    if (!session.TutorialCompletionPending && !session.RetryTutorialCompletionOnLeave) return true;
    session.TutorialCompletionPending = false;
    const bool saved = front::PersistTutorialCompletion(session, error);
    session.RetryTutorialCompletionOnLeave = !saved;
    return saved;
}

// All save consumers share the same failure boundary: storage exceptions must
// not escape into the application or discard the live lot.
static bool SaveLotAndNeighbourhood(LotSession& session, front::FrontEnd& front,
                                    std::string& error, std::string& log, front::LotSaveIntent intent,
                                    bool exportHtml = false) {
    try {
        return SaveAndDismissTutorialGuide([&] {
            return front::SaveLot(session, error, log, intent, &front.Model(), exportHtml);
        });
    } catch (const std::exception& e) {
        error = e.what();
    }
    return false;
}

// The object index (<cache>/objects.cache) is rebuilt when the app's OBJD reading changes: a version stamp next to it
// (cache_version.txt) and the stale index deleted once (the next boot re-indexes Objects.far).
// 3: archive paths relative to the install + Downloads/*.far sorted (portable caches, tools/simcache), every cache
//    that stores archive indexes is rebuilt
static const int CACHE_VERSION = 3; // 2: OBJD parsing fixed (lot UI pass)
int App::CacheVersion() { return CACHE_VERSION; }

void App::CheckCacheVersion() {
    std::string stamp = _Cfg.CacheDir + "/cache_version.txt";
    int have = 0, language = 0;
    if (FILE* f = fopen(stamp.c_str(), "r")) {
        const int fields = fscanf(f, "%d %d", &have, &language);
        if (fields < 1) have = 0;
        fclose(f);
    }
    if (have == CACHE_VERSION && language == _Cfg.LanguageCode) return;
    // The index is language-neutral; localized catalog labels are not.
    if (have != CACHE_VERSION && remove((_Cfg.CacheDir + "/objects.cache").c_str()) == 0) Log += "objects.cache was made by an older version: re-indexing\n";
    // TS1(sims): the caches holding archive indexes (catalogue, expansion walls/floors) go with it
    for (const char* n : { "/catalog.cache", "/wallfloorwll.cache", "/wallfloorflr.cache" }) remove((_Cfg.CacheDir + n).c_str());
    FSO::Files::SafeFile::WriteText(stamp, std::to_string(CACHE_VERSION) + " " + std::to_string(_Cfg.LanguageCode) + "\n"); // FIX(sims) SAVE
}

/// TS1(sims): memory between lots. The engine (like C#) keeps every object file it ever loaded; on the 3DS that
/// is 10-40 MB per lot visited, so once the lot's VM and World are gone the object files are freed again (the
/// controller objects every lot creates stay) together with the assembled BHAV routines keyed by their pointers.
void App::UnloadLot() {
    _TravelSavePrompt = TravelSavePrompt::None;
    _LotQuitDialog = false;
    _DesktopLotCloseRequested = false;
    _InitialVacationSavePending = false;
    std::vector<std::string> residentHeads;
#if defined(__vita__) || defined(__SWITCH__)
    if (_Session && _Session->VM()) {
        const auto& live = _Session->VM()->Entities;
        for (auto* member : _Session->Family) {
            if (!member || std::find(live.begin(), live.end(), member) == live.end() ||
                member->Dead || !member->Avatar) continue;
            const auto* head = member->Avatar->Head.Value();
            if (head && !head->TS1TextureID.empty()) residentHeads.push_back(head->TS1TextureID);
        }
    }
#endif
    _PendingLotDetails.reset();
    if (_Lot) _DesktopBuildSelection = _Lot->Build->CaptureDesktopSelection();
    _Lot.reset();
    _Session.reset();
    front::FrontLotUnloaded();
    auto c = FSO::Content::Content::Get();
    if (c == nullptr || !c->WorldObjects) return;
    if (!FSO::SimAntics::VM::ReleaseAssembled()) return; // a VM is still alive: keep everything
    std::unordered_set<uint32_t> keep(c->WorldObjects->ControllerObjects.begin(), c->WorldObjects->ControllerObjects.end());
    int n = c->WorldObjects->ReleaseLoaded(keep);
    FSO::Files::Formats::IFF::IffFile::DropDecodedFrames(); // FIX(sims) memory: decoded wall/floor/kept-object frames
    // FIX(sims) memory: caches only the lot uses (avatar meshes/textures/keyframes, lot UI art, catalogue details,
    // headline sprites): they were kept for the whole session (~15 MB back in the neighbourhood)
    if (auto av = FSO::Content::TS1::TS1AvatarContent::Get()) av->ReleaseCaches(residentHeads);
    UIGraphics::Get().ReleaseImages();
    UICatalog::Get().TrimDetails(0);
    UIHeadlineRenderer::Unload();
    Log += "released " + std::to_string(n) + " object files of the lot (" + std::to_string(c->WorldObjects->LoadedFileCount()) + " kept)\n";
}

/// The DVD applies the Free Will preference separately from unrelated settings.
void App::ApplyPlaySettings() {
    if (!_Session || !_Front) return;
    auto& st = _Front->Settings();
    // Apply after opening a lot and whenever the player changes these settings.
    if (auto world = _Session->World()) {
        const bool desktop = _Front->IsDesktop();
        world->DrawAvatarShadows = desktop && st.Shadows;
        world->State.OriginalObjectShadows = st.Shadows;
        world->State.OriginalSpriteAntialiasing = st.AntiAlias;
        world->State.OriginalSpriteOpaqueCoverage = !st.AntiAlias;
        if (world->State.ObjectLighting != st.Lighting) {
            world->State.ObjectLighting = st.Lighting;
            if(auto blueprint=world->GetBlueprint())blueprint->Damage.push_back(
                FSO::LotView::Model::BlueprintDamage(FSO::LotView::Model::BlueprintDamageType::LIGHTING_CHANGED));
        }
        const bool simpleTerrain = st.HandheldGraphics && st.TerrainDetail == 0;
        if (world->State.SimpleTerrain != simpleTerrain) {
            world->State.SimpleTerrain = simpleTerrain;
            world->Get2DWorld().Invalidate();
        }
        world->State.TerrainDetail = st.TerrainDetail;
        if (auto blueprint = world->GetBlueprint()) {
            const bool collectShadows = (desktop && !st.HandheldGraphics) || st.Shadows;
            if (blueprint->CollectObjectShadows != collectShadows) {
                blueprint->CollectObjectShadows = collectShadows;
                if (auto* context = _Session->Context(); collectShadows && context)
                    context->ObjectShadowsDirty = true;
            }
            auto& state = world->State;
            auto& roof = blueprint->RoofComp;
            const bool firstBind = state.CharacterDetail < 0;
            const bool materialCommand = !firstBind &&
                (state.CharacterDetailRevision != st.CharacterDetailRevision ||
                 state.CharacterDetail != st.CharacterDetail);
            if(firstBind || materialCommand) for(auto component:blueprint->Avatars) {
                if(!component || !component->Avatar) continue;
                if(auto vm=_Session->VM()) if(auto actor=dynamic_cast<FSO::SimAntics::VMAvatar*>(vm->GetObjectById(component->ObjectID))) {
                    using Word=FSO::SimAntics::Model::VMPersonDataVariable;
                    component->MaterialFlags=FSO::Common::TS1::AvatarFlagsFromPersonWords(
                        actor->GetPersonData(Word(68)),actor->GetPersonData(Word(74)),actor->GetPersonData(Word(84)));
                }
                component->Avatar->ApplyOriginalMaterialFlags(component->MaterialFlags);
                if(materialCommand && component->Avatar->OriginalCharacterDetail<0)
                    component->Avatar->ApplyOriginalCharacterDetail(state.CharacterDetail,false);
                component->Avatar->ApplyOriginalCharacterDetail(st.CharacterDetail,materialCommand);
            }
            if (firstBind || materialCommand)
                roof.SetCharacterDetail(st.CharacterDetail, materialCommand);
            state.CharacterDetail = st.CharacterDetail;
            state.CharacterDetailRevision = st.CharacterDetailRevision;
            // The world renderer uses the same materials on both layouts.
            // Roofs have their own directional light and zero D3D ambient.
            roof.SetLightingAmbient({{0,0,0}});
            if (!state.OriginalAvatarLighting) {
                state.OriginalAvatarLighting = true;
                blueprint->AvatarLight.Active = true;
                if (auto* context = _Session->Context()) context->VisualLightingDirty = true;
            }
            state.OriginalRoofLighting = roof.GetLighting().Available();
        }
        if (st.HandheldGraphics)
            std::printf("[portable-graphics] shadows=%d simple_terrain=%d terrain_detail=%d "
                        "object_lighting=%d character_detail=%d\n", int(st.Shadows),
                        int(simpleTerrain), st.TerrainDetail, int(st.Lighting), st.CharacterDetail);
    }
    if (auto* context = _Session->Context())
        FSO::SimAntics::Primitives::VMSpecialEffect::SetLivePIPPreference(*context, st.LivePIP);
    const bool freeWill = st.FreeWill;
    if (auto vm = _Session->VM()) {
        if (vm->FreeWillEnabled != freeWill) {
            _Session->ApplyFreeWillPreference(freeWill);
            Log += std::string("free will: ") + (freeWill ? "on\n" : "off\n");
        }
    }
    if (OnPlaySettings) OnPlaySettings(freeWill, st.AutonomyLevel);
}

// The original UIText.iff supplies the failure dialog but has no retry button.
static const char* RetrySaveLabel() {
    static const char* const labels[] = {
        "Retry", "Retry", "Retry", "Réessayer", "Erneut versuchen", "Riprova",
        "Reintentar", "Opnieuw proberen", "Prøv igen", "Försök igen", "Prøv igjen",
        "Yritä uudelleen", "נסה שוב", "Повторить", "Tentar novamente", "再試行",
        "Spróbuj ponownie", "重试", "重試", "ลองอีกครั้ง", "다시 시도"
    };
    auto lang = static_cast<unsigned>(FSO::Files::Formats::IFF::Chunks::STR::DefaultLangCode);
    return labels[lang < sizeof(labels) / sizeof(labels[0]) ? lang : 0];
}

void App::SaveInitialVacationVisit() {
    if (!_InitialVacationSavePending || !_Session || _TravelPending || _Session->VM()->Departure.caller) return;
    const auto* content = FSO::Content::Content::Get();
    auto* hood = content ? content->Neighborhood.get() : nullptr;
    auto* family = hood ? hood->GameState.ActiveFamily : nullptr;
    if (!family || hood->GameState.VisitingHouse != _Session->HouseNumber ||
        family->RuntimeSubset.empty()) return;
    // The destination's arrival scripts supply the party over simulation passes.
    const auto& arrived = _Session->Family;
    if (!std::all_of(family->RuntimeSubset.begin(), family->RuntimeSubset.end(), [&](uint32_t guid) {
        return std::any_of(arrived.begin(), arrived.end(), [guid](const FSO::SimAntics::VMAvatar* sim) {
            return sim && !sim->Dead && sim->Object->OBJ->GUID == guid;
        });
    })) return;

    _InitialVacationSavePending = false;
    const auto id = int16_t(family->ChunkID);
    // An explicit save may already have recorded the arrival.
    if (hood->GameState.SavedVisits.count(id)) return;
    std::string error;
    bool saved = false;
    try {
        saved = front::SaveLot(*_Session, error, Log, front::LotSaveIntent::Internal, &_Front->Model());
    } catch (const std::exception& ex) {
        error = ex.what();
    }
    if (saved) Log += "travel: saved initial vacation stay\n";
    else Log += "travel: initial vacation save failed; the active visit remains open: " + error + "\n";
}

/// Expansion-pack travel (src/simantics/engine/VMTS1Travel.h): the lot selection dialogs open the destination map;
/// Generic Sims Call 17 (GameState.PendingLotSwitch) unloads this lot and loads the destination behind the trip screen.
bool App::TravelFlow(const AppInput& in, double dtMs, bool inputBlocked) {
    using FSO::SimAntics::Engine::Utils::VMTS1Travel;
    auto content = FSO::Content::Content::Get();
    auto hood = content ? content->Neighborhood.get() : nullptr;
    if (!_Session || _PendingLeave || _TravelSavePrompt == TravelSavePrompt::Quit) return false;
    if (auto vm = _Session->VM()) if (!vm->OnRequestLotSwitch) vm->OnRequestLotSwitch = [this](int16_t lot) { _TravelPending = true; _TravelRequest = lot; };
    // A resumed dispatch has already committed Call 17. Recover only its
    // frontend notification; do not execute the primitive or advance its VM.
    // A failed save still waits for the player's explicit Retry button.
    if (!_TravelPending && !(_LotDialog && _LotDialog->Open)) {
        auto vm = _Session->VM();
        if (vm && vm->Departure.caller) {
            _TravelRequest = vm->Departure.destination;
            _TravelPending = true;
        }
    }
    // a lot switch was requested (taxi, boat, limo, phone): go
    if (_TravelPending || (hood != nullptr && hood->GameState.PendingLotSwitch > 0)) {
        RestoreExchangedDesktopPixels();
        int16_t lot = _TravelPending ? _TravelRequest : hood->GameState.PendingLotSwitch;
        _TravelPending = false;
        if (hood != nullptr) hood->GameState.PendingLotSwitch = -1;
        int16_t house = VMTS1Travel::ResolveLot(lot);
        Log += "travel: lot " + std::to_string(lot) + " -> house " + std::to_string(house) + "\n";
        auto restartPickerScore = std::exchange(_RetryPickerScore, std::nullopt);
        const auto& audio = simaudio::GameAudio::Get();
        auto restoreScore = restartPickerScore;
        if (audio.Ready()) {
            const auto mode = audio.CurrentMusicMode();
            if (mode == simaudio::MusicMode::OldTown || mode == simaudio::MusicMode::Vacation)
                restoreScore = mode;
        }
        auto retry = [this, lot, restoreScore]() {
            // Keep the accepted Call 17 at its committed edge. The button
            // retries this frontend request without calling the primitive again.
            _AudioLotMode = -1;
            RefreshLotAmbience();
            _TravelSavePrompt = TravelSavePrompt::Retry;
            auto& strings = front::FrontStrings::Get();
            _LotDialog->Show(strings.Get(153,15,"Save House"),
                strings.Get(153,14,"An error was encountered saving the house."),
                { RetrySaveLabel() }, [this,lot,restoreScore](int) {
                    _TravelSavePrompt = TravelSavePrompt::None;
                    _TravelRequest = lot;
                    _TravelPending = true;
                    _RetryPickerScore = restoreScore;
                });
        };
        if (house <= 0) {
            Log += "travel: destination unavailable; keeping the active lot\n";
            retry();
            return true;
        }
        const char* travelLoadingVariant = nullptr;
        if (_Cfg.PortableTravelLoadingVariants) {
            using FSO::SimAntics::VMAvatar;
            using FSO::SimAntics::Model::VMPersonDataVariable;
            auto* vm = _Session->VM();
            if (vm) {
                const auto& departure = vm->Departure;
                auto* traveller = dynamic_cast<VMAvatar*>(vm->GetObjectById(departure.caller));
                if (traveller && departure.callerGUID &&
                    traveller->Object->OBJ->GUID != departure.callerGUID)
                    traveller = nullptr;
                if (!traveller && hood && hood->GameState.DowntownSimGUID) {
                    const auto guid = hood->GameState.DowntownSimGUID;
                    const auto found = std::find_if(_Session->Family.begin(), _Session->Family.end(),
                        [guid](const VMAvatar* sim) {
                            return sim && !sim->Dead && sim->Object->OBJ->GUID == guid;
                        });
                    if (found != _Session->Family.end()) traveller = *found;
                }
                std::optional<bool> studioFameTrack;
                if (traveller) {
                    // TS1 person data 80 is fame; 56 is the ordinary career.
                    studioFameTrack = traveller->GetPersonData(VMPersonDataVariable(80)) > 0 &&
                        traveller->GetPersonData(VMPersonDataVariable::JobType) == 0;
                }
                travelLoadingVariant = front::FrontEnd::TravelLoadingVariant(
                    house, _Session->HouseNumber, studioFameTrack, vm->GetGlobalValue(34) != 0);
                if (travelLoadingVariant)
                    Log += std::string("travel: selected loading art ") + travelLoadingVariant + "\n";
            }
        }
#if defined(__vita__)
        // Present the existing travel art while the departing lot is saved.
        // Commit the travel request only after the save succeeds.
        const bool earlyTravelLoading = _Cfg.PortableTravelLoadingVariants && _Cfg.Desktop && _Front;
        const auto previousLoadHouse = _LoadHouse;
        const auto previousTravelFrom = _TravelFrom;
        const auto previousTravelVariant = _TravelLoadingVariant;
        const bool previousLoadTravel = _LoadTravel;
        if (earlyTravelLoading) {
            _LoadHouse = house;
            _TravelFrom = _Session->HouseNumber;
            _TravelLoadingVariant = travelLoadingVariant;
            _LoadTravel = true;
            ResizeDesktopCanvas(false);
            _Front->BeginLotLoading();
            _Front->DrawTravelLoading(house, _TravelFrom, Top, UI(), travelLoadingVariant);
            _DrawnFrame = {};
            _DrawnFrame.scene = FramePresentation::Scene::Loading;
            _DrawnFrame.house = house;
            if (Present) Present();
        }
#endif
        // FIX(sims): like TS1, a trip from the family's home lot saves the game first (house + neighbourhood). The
        // home lot is reloaded from its house file when the family comes back, so without this everything done at
        // home since the last save (objects bought, the Makin' Magic starter kit opened, skills ...) was lost and
        // the one-time expansion letters / starter kit came again after every trip.
        if (hood != nullptr && _Front && hood->GameState.ActiveFamily != nullptr) {
            auto fam = hood->GameState.ActiveFamily;
            _Front->Model().SetBudget((int16_t)fam->ChunkID, _Session->Budget());
            BeginSaveOverlay(); // ADDED(sims) save progress
            std::string err;
            auto& dispatch = _Session->VM()->Departure;
            bool ok = !dispatch.caller || dispatch.destination == lot;
            if (!ok) err = "The pending destination changed after dispatch";
            if (ok) ok = SavePendingTutorialCompletion(*_Session, err) &&
                         SaveLotAndNeighbourhood(*_Session, *_Front, err, Log, front::LotSaveIntent::Departure);
            if (!ok) Log += "travel save failed: " + err + "\n";
            EndSaveOverlay();
            if (!ok) {
#if defined(__vita__)
                if (earlyTravelLoading) {
                    _LoadHouse = previousLoadHouse;
                    _TravelFrom = previousTravelFrom;
                    _TravelLoadingVariant = previousTravelVariant;
                    _LoadTravel = previousLoadTravel;
                    ResizeDesktopCanvas(true);
                    _Front->BeginLotLoading();
                }
#endif
                Log += "travel: save before the trip failed; keeping the active lot\n";
                retry();
                return true;
            }
            Log += "travel: saved house and neighbourhood before the trip\n";
        }
        _TravelFrom = _Session->HouseNumber;
        _TravelLoadingVariant = travelLoadingVariant;
        UnloadLot();
        if (restartPickerScore == simaudio::MusicMode::OldTown) front::FrontMusic("OldTownPicker");
        else if (restartPickerScore == simaudio::MusicMode::Vacation) front::FrontMusic("VacationPicker");
        _LoadHouse = house;
        _LoadFrames = 0;
        _LoadTravel = true;
        _Mode = Mode::Loading;
        return true;
    }
    // a lot selection dialog (types 5/7/8/11/13): the map, answered with the house number
    if (!_Session->Dialogs.empty() && front::SimDialogView::IsLotSelection(_Session->Dialogs.front().Type)) {
        RestoreExchangedDesktopPixels();
        if (!_Front->Picking()) {
            auto& d = _Session->Dialogs.front();
            // FIX(sims) REL: the phone plugins' 'Ask for Lot' dialogs point their message at string 1 of the plugin's own
            // table, which is not a map prompt: "Do you need a ride downtown?" in the Vacation plugin too, "There's almost
            // always a balloon drifting nearby. Call back..." in Magic Town's, empty in Studio Town's. The map title now
            // comes from UIText STR# 213 'Vacation Dialog Strings' / 212 'Go Downtown Dialog Strings' (the EXE's tables).
            auto& FS = front::FrontStrings::Get();
            const auto map = VMTS1Travel::LotMapForDialog(d.Type);
            const int titleTable = map == 3 ? 213 : 212;
            std::string title = FS.Get(titleTable, 0,
                map == 3 ? "Where would you like to stay?" : "Where would you like to go?");
#if defined(__3DS__) || defined(__vita__) || defined(__SWITCH__) || defined(__ANDROID__)
            // Keep this UI-only choice independent of the simulation RNG.
            static std::mt19937 pickerTitleRandom(static_cast<uint64_t>(Now() * 1000.0));
            const auto index = std::uniform_int_distribution<int>(0, 2)(pickerTitleRandom);
            title = FS.Get(titleTable, index, "Choose Destination...");
#else
            if (_Cfg.Desktop) {
                // The PC picker draws one of three prompts per opening using a UI RNG.
                static std::mt19937 pickerTitleRandom(std::random_device{}());
                const auto index = std::uniform_int_distribution<int>(0, 2)(pickerTitleRandom);
                title = FS.Get(titleTable, index, "Choose Destination...");
            }
#endif
            while (!title.empty() && (unsigned char)title.back() <= 32) title.pop_back();
            if (title.empty()) {
                title = ToLatin1(d.Message.empty() ? d.Title : d.Message);
                size_t nl = title.find('\n');
                if (nl != std::string::npos) title.resize(nl);
            }
            _Front->BeginLotPick(map, title, [this, map](int house) {
                if (!_Session) return;
                if ((map == 2 || map == 3) && house <= 0) {
                    front::FrontMusic("Fade");
                    RefreshLotAmbience();
                }
                if ((map == 2 || map == 3 || map == 4 || map == 5 || map == 7) && house <= 0)
                    _AudioLotMode = -1; // Restore origin audio after a scored picker.
                // Keep the selected map's score until travel takes over, as on
                // a trip started from an already-playing home lot.
                if (house > 0 && _Lot) _AudioLotMode = int(_Lot->CurrentMode);
                // Both pinned Simitone HouseSelected handlers return the signed lot, including -1.
                _Session->RespondDialog(house > 0 ? 1 : 0, std::to_string(house));
            });
        }
        if (_Front->Picking()) {
            AppInput blocked;
            blocked.DesktopPointer = _Cfg.Desktop;
            blocked.PointerCancelled = true;
            blocked.TouchX = blocked.TouchY = -1;
            const bool resized = ResizeDesktopCanvas(false);
            _Front->PickFrame(inputBlocked || resized ? blocked : in, dtMs, Top, UI());
            _DrawnFrame = _Front->DrawnFrame();
            if (_LotDialog && _LotDialog->Open)
                _DrawnFrame.modal = _LotDialog->Draw(UI()) || _DrawnFrame.modal;
            if (!_Front->Log.empty()) { Log += _Front->Log; _Front->Log.clear(); }
            return true;
        }
    }
    return false;
}

bool App::FrontBoot() {
    _Front.reset(new front::FrontEnd());
    _LotDialog.reset(new front::FrontDialog());
    _SimDialog.reset(new front::SimDialogView());
    _Front->SettingsChanged = [this](const front::FrontSettings&) { ApplyPlaySettings(); };
    _Front->SettingsSaveFailed = [this] {
        if (_Mode != Mode::Live) return;
        auto& text = front::FrontStrings::Get();
        _LotDialog->Show(text.Get(131, 10, "Error"),
            front::InterfaceText("Could not save the options.", "Não foi possível salvar as opções."),
            {text.Get(152, 0, "OK")}, nullptr);
    };
    front::GameOptions::Get().FE = _Front.get();
    _Front->Music = front::FrontMusic;
    _Front->Sound = front::FrontSound;
    _Front->IntroSound = front::FrontIntroSound; // ADDED(sims)
    _Front->BootContent = [this](std::string& error) -> bool {
        try {
            FSO::Content::Content::Init(_Cfg.DataRoot, _Cfg.CacheDir, _Cfg.ResourcePatchRoot);
        } catch (std::bad_alloc&) {
            error = "Out of memory while loading the game data (step: " + _LoadStep + "). Start sims as the CIA "
                    "(178 MB mode) or from the Homebrew Launcher via title takeover.";
            FSO::Files::LoadProgress::Step("FATAL: " + error);
            return false;
        } catch (std::exception& e) {
            error = std::string("Could not load the game data: ") + e.what();
            FSO::Files::LoadProgress::Step("FATAL: " + error);
            return false;
        }
        auto content = FSO::Content::Content::Get();
        if (content == nullptr || content->WorldObjects->Entries.empty()) {
            error = "No objects found. Copy GameData/Objects/Objects.far (and the rest of GameData) to " + _Cfg.DataRoot;
            return false;
        }
        return true;
    };
    front::FrontEnd::Config fc;
    fc.Desktop = _Cfg.Desktop;
    fc.PortableControls = _Cfg.PortableControls;
    fc.HostFocusEvents = _Cfg.HostFocusEvents;
    fc.DataRoot = _Cfg.DataRoot;
    fc.SaveRoot = _Cfg.SaveRoot;
    fc.CacheDir = _Cfg.CacheDir;
    fc.SkipIntro = _Cfg.SkipIntro;
    fc.NowMs = [this] { return Now(); };
    _Front->Init(fc);
    const bool loading = _Front->CurrentState() == front::FrontEnd::State::Loading;
    if (Present) {
        _Front->DrawInitialFrame(Top, UI());
        _DrawnFrame = _Front->DrawnFrame();
        Present();
        if (_Cfg.LogSteps) {
            std::printf("[startup] first artwork presented at %.0f ms after app init\n", Now() - _LoadT0);
            std::fflush(stdout);
        }
    }
    _Front->LoadBootLabels();
    _Mode = Mode::Front;
    if (loading && Present) {
        _Front->DrawInitialFrame(Top, UI());
        Present();
    }
    auto& st = _Front->Settings();
    if (_Cfg.InitAudio) _Cfg.InitAudio(loading, st.MusicVolume);
    front::FrontVolumes(st.SoundVolume, st.MusicVolume, st.VoxVolume);
    if (loading && _Front->Music) _Front->Music("Load");
    CheckCacheVersion();
    _Str.Load(_Cfg.DataRoot + "/GameData");
    if (!FlowFileExists(_Cfg.CacheDir + "/objects.cache")) Log += "first run: Objects.far will be indexed during the loading screen\n";
    return true;
}

// TS1(sims): the loaders report steps and progress through files/LoadProgress.h. Each step becomes a timestamped
// log line with the platform's memory summary and the SD I/O so far. Long steps redraw the loading screen with
// a counter. The portable hosts keep these lines in memory until the session ends.
// Hardware pass (26 Oct): when a step ends, a "done" line gives what it cost (time, file system operations and the time
// the FS service took for them, from files/FilePool.h FsOps; the host adds its 3DS estimate), and every ~2 s inside a
// step that touches the SD card a "...still in" heartbeat line is written (FsOps::OnOp), so the last lines of a log
// always say where the time goes.
static App* g_LogApp = nullptr;

void App::RemoveLoadHooks() {
    if (g_LogApp != this) return;
    g_LogApp = nullptr;
    FSO::Files::FsOps::OnOp = nullptr;
    FSO::Files::LoadProgress::StepSink = {};
    FSO::Files::LoadProgress::ProgressSink = {};
    FSO::Files::LoadProgress::PopulationSink = {};
}

static std::string FsDelta(const FSO::Files::FsOps& a, const FSO::Files::FsOps& b, const FSO::Files::IOStats& ia, const FSO::Files::IOStats& ib) {
    char buf[320];
    std::snprintf(buf, sizeof buf, "fs %llu opens %.2f s, %llu stats %.2f s, %llu dirs+%llu dir reads %.2f s, %llu reads %.2f MB %.2f s, %llu seeks, %llu writes %.2f s | pool %llu opens, %llu files",
                  (unsigned long long)(a.Opens - b.Opens), (a.OpenMs - b.OpenMs) / 1000.0, (unsigned long long)(a.Stats - b.Stats), (a.StatMs - b.StatMs) / 1000.0,
                  (unsigned long long)(a.DirOpens - b.DirOpens), (unsigned long long)(a.DirReads - b.DirReads), (a.DirMs - b.DirMs) / 1000.0,
                  (unsigned long long)(a.Reads - b.Reads), (a.BytesRead - b.BytesRead) / 1048576.0, (a.ReadMs - b.ReadMs + a.SeekMs - b.SeekMs) / 1000.0,
                  (unsigned long long)(a.Seeks - b.Seeks), (unsigned long long)(a.Writes - b.Writes), (a.WriteMs - b.WriteMs + a.CloseMs - b.CloseMs) / 1000.0,
                  (unsigned long long)(ia.Opens - ib.Opens), (unsigned long long)(ia.Files - ib.Files));
    return buf;
}

void App::LogStepCost(const char* tag, const std::string& extra) {
    if (!_Cfg.LogSteps || _LoadStep.empty()) return;
    double now = Now();
    auto& fs = FSO::Files::Fs;
    std::string est;
    if (_Cfg.CpuMs) { // host: the console estimate = modelled SD time + CPU time scaled to the 804 MHz ARM11
        FSO::Files::FsOps d;
        d.Opens = fs.Opens - _StepFs0.Opens; d.Stats = fs.Stats - _StepFs0.Stats; d.DirOpens = fs.DirOpens - _StepFs0.DirOpens;
        d.DirReads = fs.DirReads - _StepFs0.DirReads; d.Reads = fs.Reads - _StepFs0.Reads; d.Seeks = fs.Seeks - _StepFs0.Seeks;
        d.Closes = fs.Closes - _StepFs0.Closes; d.BytesRead = fs.BytesRead - _StepFs0.BytesRead; d.BytesWritten = fs.BytesWritten - _StepFs0.BytesWritten;
        double io = fs.TotalMs() - _StepFs0.TotalMs();
        double cpu = (_Cfg.CpuMs() - _StepCpu0) * FSO::Files::SdCostModel::CpuFactor;
        char b[96];
        std::snprintf(b, sizeof b, " | est. 3DS %.1f s (sd %.1f + cpu %.1f)", (io + cpu) / 1000.0, io / 1000.0, cpu / 1000.0);
        est = b;
    }
    std::printf("[%8.3f s]   %s %s: %.2f s%s | %s%s%s\n", (now - _LoadT0) / 1000.0, tag, _LoadStep.c_str(), (now - _StepT0) / 1000.0, est.c_str(),
                FsDelta(fs, _StepFs0, FSO::Files::FilePool::Stats, _StepIo0).c_str(), extra.empty() ? "" : " | ", extra.c_str());
    std::fflush(stdout);
    _LastLogLine = now;
}

void App::Heartbeat() {
    if (!_Cfg.LogSteps) return;
    double now = Now();
    if (now - _LastLogLine < 2000) return;
    LogStepCost("...still in", _Cfg.MemInfo ? _Cfg.MemInfo() : std::string());
}

void App::BeginStep(const std::string& what) { FSO::Files::LoadProgress::Step(what); }

void App::InstallLoadHooks() {
    using FSO::Files::LoadProgress;
    _LoadT0 = Now();
    _StepT0 = _LoadT0;
    if (_Cfg.CpuMs) _StepCpu0 = _Cfg.CpuMs();
    g_LogApp = this;
    FSO::Files::FsOps::OnOp = []() { if (g_LogApp) g_LogApp->Heartbeat(); };
    LoadProgress::StepSink = [this](const std::string& what) {
        if (_Cfg.LogSteps) LogStepCost("done"); // what the previous step cost
        _LoadStep = what;
        _StepIoStart = FSO::Files::FilePool::Stats.BytesRead;
        _StepT0 = Now();
        _StepFs0 = FSO::Files::Fs;
        _StepIo0 = FSO::Files::FilePool::Stats;
        if (_Cfg.CpuMs) _StepCpu0 = _Cfg.CpuMs();
        if (_Saving) SaveOverlayReport(what, 0, 0, true); // ADDED(sims) save progress
        if (_Mode == Mode::Loading && _Front) { // FIX(sims) FB1: the classic lot loading screen follows the steps
            _Front->LotLoadStep(what);
            PumpLoadAudio();
            if (Present) { _LastProgressDraw = Now(); LoadProgressFrame(std::string(), -1.0f); }
        }
        if (_Mode == Mode::Front && _Front && _Front->InSubScreen() && Present) {
            // the sub screen's loading state shows the step: "cas: skin catalogue" -> "Skin catalogue"
            std::string label = what;
            size_t colon = label.find(": ");
            if (colon != std::string::npos && colon < 10) label = label.substr(colon + 2);
            if (!label.empty()) label[0] = (char)std::toupper((unsigned char)label[0]);
            _LastProgressDraw = Now();
            LoadProgressFrame(label, -1.0f);
        }
        if (!_Cfg.LogSteps) return;
        auto& io = FSO::Files::FilePool::Stats;
        std::printf("[%8.3f s] %s | %s | io %.1f MB, %llu opens, %llu seeks\n", (Now() - _LoadT0) / 1000.0, what.c_str(),
                    _Cfg.MemInfo ? _Cfg.MemInfo().c_str() : "", io.BytesRead / 1048576.0, (unsigned long long)io.Opens,
                    (unsigned long long)io.Seeks);
        std::fflush(stdout);
        _LastLogLine = Now();
    };
    // The expansion town-filling dialog (original: picture + progress bar). It is drawn over the loading frame that
    // is up, once per NPC, so the wait is visible instead of a frozen screen.
    LoadProgress::PopulationSink = [this](int kind, bool renewal, size_t done, size_t total) {
        _Population = {done < total, kind, renewal, done, total};
        if (!Present) return;
        const bool wasActive = _Population.Active;
        _Population.Active = true; // draw the final full bar once
        _LastProgressDraw = Now();
        LoadProgressFrame(std::string(), -1.0f);
        _Population.Active = wasActive;
    };
    LoadProgress::ProgressSink = [this](const std::string& what, size_t done, size_t total) {
        double now = Now();
        if (_Mode == Mode::Loading) PumpLoadAudio(); // FIX(sims) FB1
        if (_Cfg.LogSteps && now - _LastLogLine > 2000) {
            char b[160];
            std::snprintf(b, sizeof b, "%s %zu/%zu", what.c_str(), done, total);
            LogStepCost("...still in", std::string(b) + (_Cfg.MemInfo ? " | " + _Cfg.MemInfo() : std::string()));
        }
        // ADDED(sims) save progress: the "Saving..." overlay; a save's reports never draw another screen (Bulldoze
        // saves from the neighbourhood screen, which would otherwise show the boot loading screen)
        if (_Saving) { SaveOverlayReport(what, done, total, false); return; }
        if (what.compare(0, 6, "save: ") == 0) return;
        if (what == "front: neighbourhood map" && (!_Front || _Front->CurrentState() != front::FrontEnd::State::Loading)) return;
        if (now - _LastProgressDraw < 150 || !Present) return;
        _LastProgressDraw = now;
        char buf[160];
        auto& io = FSO::Files::FilePool::Stats;
        if (total > 0) std::snprintf(buf, sizeof buf, "%s: %zu / %zu", what.c_str(), done, total);
        else std::snprintf(buf, sizeof buf, "%s: %zu (%.1f MB read)", what.c_str(), done, (io.BytesRead - _StepIoStart) / 1048576.0);
        LoadProgressFrame(buf, total > 0 ? (float)done / (float)total : -1.0f);
    };
}

// ADDED(sims) save progress: the "Saving..." overlay (front/SaveOverlay.h). The save steps report through
// files/LoadProgress.h: front/LotSave "save: house pictures" (one report per World::Draw pass of the two neighbourhood
// pictures), VMTS1LotSaver "save: house file" (records, the other houses' type tables, the file), and
// TS1NeighbourhoodWriter "save: neighbourhood". Each report pumps the sound (PumpLoadAudio) and the overlay is redrawn
// and shown at most every kSaveRedrawMs; the reports are placed so that no stretch between two of them takes more than
// ~0.18 s on the 3DS (host check: the "save: ... longest without a redraw" log line, in the 3DS estimate; ~0.2 s).
// The share of each step in the bar follows its cost on the 3DS (host estimate, House05).
namespace {
struct SavePhase { const char* Step; float From, To; const char* Label; };
const SavePhase kSavePhases[] = {
    { "save: house pictures",             0.00f, 0.78f, "Drawing house picture" },   // ~3.3 s
    { "save: house file",                 0.78f, 0.98f, "Writing house file" },      // ~0.5-0.9 s
    { "front: back to the neighbourhood", 0.98f, 0.98f, "Writing neighbourhood" },
    { "save: neighbourhood",              0.98f, 1.00f, "Writing neighbourhood" },   // < 0.1 s
    // leaving the lot: the overlay stays up (at 100 %) while the neighbourhood map loads (~3.5 s), which reports per lot
    // and per picture of its art (NhoodModel::LoadArea, NeighbourhoodScreen::BuildArt)
    { "front: neighbourhood map",         1.00f, 1.00f, "Loading the neighbourhood" },
};
}

/// Redraw interval of the overlay. A redraw (copy of the composed screens, two lines of text, the bar, and the
/// platform's blit of both screens) is a few ms on the 3DS, so this costs little and keeps the time between two shown
/// frames under ~kSaveRedrawMs + the longest stretch between two reports.
static const double kSaveRedrawMs = 50;

double App::SaveClock() const {
    if (_Cfg.CpuMs) return _Cfg.CpuMs() * FSO::Files::SdCostModel::CpuFactor + FSO::Files::Fs.TotalMs();
    return Now();
}

void App::BeginSaveOverlay() {
    RestoreExchangedDesktopPixels();
    if (_Saving) return;
    std::string lotName;
    if (!_Cfg.Desktop && _Session && _Front) {
        auto& model = _Front->Model();
        if (const auto* lot = model.Lot(_Session->HouseNumber)) {
            lotName = model.LotDetails(lot->House).first;
            if (lotName.empty()) lotName = original::LegacyToUTF8(lot->Name.empty() ? lot->Address : lot->Name);
        }
    }
    if (!_SaveView) _SaveView.reset(new front::SaveOverlay());
    _SaveView->Begin(Top, UI(), lotName);
    _Saving = true;
    _SaveFraction = 0;
    _SaveStepLabel = kSavePhases[0].Label;
    _SaveGapMax = 0;
    _SaveGapWhere.clear();
    _SaveDraws = 0;
    _SaveBegin = SaveClock();
    _SaveLastDraw = _SaveBegin;
    SaveOverlayDraw();
}

void App::SaveOverlayReport(const std::string& what, size_t done, size_t total, bool step) {
    for (auto& ph : kSavePhases) {
        if (what != ph.Step) continue;
        float f = ph.From;
        if (!step && total > 0) f = ph.From + (ph.To - ph.From) * std::min(1.0f, (float)done / (float)total);
        _SaveFraction = std::max(_SaveFraction, f);
        _SaveStepLabel = ph.Label;
        break;
    }
    PumpLoadAudio(); // the lot's sounds / music keep playing
    if (step || SaveClock() - _SaveLastDraw >= kSaveRedrawMs) SaveOverlayDraw();
}

void App::SaveOverlayDraw() {
    _SaveView->Draw(Top, UI(), _SaveStepLabel, _SaveFraction);
    double t = SaveClock(); // what the screen stood still for, up to this redraw (the platform's Present not included)
    if (t - _SaveLastDraw > _SaveGapMax) { _SaveGapMax = t - _SaveLastDraw; _SaveGapWhere = _LoadStep; }
    _SaveDraws++;
    if (Present) Present();
    _SaveLastDraw = SaveClock();
}

void App::EndSaveOverlay() {
    if (!_Saving) return;
    // TS1 shows nothing when a save is done (no "saved" message in the game), so the overlay just closes at 100 %
    _SaveFraction = 1.0f;
    SaveOverlayDraw();
    char b[256];
    std::snprintf(b, sizeof b, "save: %d redraws in %.1f s%s, longest without a redraw %.0f ms (in '%s')\n", _SaveDraws,
                  (SaveClock() - _SaveBegin) / 1000.0, _Cfg.CpuMs ? " (3DS estimate)" : "", _SaveGapMax, _SaveGapWhere.c_str());
    Log += b;
    if (_Cfg.LogSteps) { std::printf("%s", b); std::fflush(stdout); }
    _Saving = false;
    _SaveView->End();
}

/// Presents the retained canvas or the current loading art during a blocking load.
void App::LoadProgressFrame(const std::string& text, float fraction) {
    if (_Mode == Mode::Front && _Front && _Front->InSubScreen()) {
        if (!_Front->DrawSubProgress(text, fraction, Top, UI())) return; // TS1(sims): Create-A-Sim opening
    } else if (_Mode == Mode::Front && _Front && _Front->CurrentState() == front::FrontEnd::State::Loading) {
        _Front->DrawBootProgress(text, fraction, Top, UI());
    } else if (_Mode == Mode::Loading && _Front) {
        const bool retainFrame = _Front->ShouldRetainLotLoadingFrame(_LoadHouse, _LoadTravel);
        if (_LoadTravel) _Front->DrawTravelLoading(_LoadHouse, _TravelFrom, Top, UI(), _TravelLoadingVariant);
        else _Front->DrawLotLoading(_LoadHouse, Top, UI());
        if (!retainFrame) {
            _DrawnFrame = {};
            _DrawnFrame.scene = FramePresentation::Scene::Loading;
            _DrawnFrame.house = _LoadHouse;
        }
    } else if (_Mode == Mode::Front && _Population.Active) {
        // the neighbourhood screen was just drawn into Top; the dialog goes over it
    } else {
        return;
    }
    if (_Population.Active) front::DrawPopulationDialog(Top, _Population.Kind, _Population.Renewal, _Population.Done, _Population.Total);
    Present();
}

#ifndef __3DS__
const odh_host::NeighborhoodAtlasFrame* App::MapAtlasFrame() const {
    return _Mode==Mode::Front&&_Front&&_DrawnFrame.scene==FramePresentation::Scene::Map&&
        !_DrawnFrame.cheats?_Front->AtlasFrame():nullptr;
}
void App::MaterializeMapAtlas(){
    if(_Front)_Front->MaterializeAtlasFrame(Top);
}
#endif
void App::FrontFrame(const AppInput& in, double dtMs) {
    _Front->Frame(in, dtMs, Top, UI());
    _DrawnFrame = _Front->DrawnFrame();
    if (!_Front->Log.empty()) { Log += _Front->Log; _Front->Log.clear(); }
    if (_Front->QuitRequested) { QuitRequested = true; return; }
    if (_Front->RequestedLot >= 0) {
        _LoadHouse = _Front->RequestedLot;
        _TravelLoadingVariant = nullptr;
        // Selecting a family's home resumes its saved visit without an extra PC screen.
        auto content=FSO::Content::Content::Get();
        auto hood=content ? content->Neighborhood.get() : nullptr;
        auto family=hood ? hood->GetFamilyForHouse((int16_t)_LoadHouse) : nullptr;
        if(family) {
            auto& gs=hood->GameState;
            auto it=gs.SavedVisits.find((int16_t)family->ChunkID);
            if(it!=gs.SavedVisits.end()) {
                const auto& v=it->second;
                const bool returning = hood->HasSavedHomeReturn(it->first);
                gs.ActiveFamily=family;family->RuntimeSubset=v.Party;
                gs.ReturnHouse=v.Home;gs.VisitingHouse=v.House;gs.DowntownSimGUID=v.Caller;gs.LotTransitInfo=v.Transit;
                gs.TravelDay=v.Day;gs.TravelMonth=v.Month;gs.TravelYear=v.Year;
                gs.ResumeVisit = !returning;
                if (returning) {
                    // The accepted departure already saved the wallet and traveller effects.
                    // Reapply those effects to the saved home without running the visit again.
                    _LoadReturningHome = true;
                    _TravelFrom = v.House;
                    Log += "travel: continue saved return directly at house " + std::to_string(v.Home) + "\n";
                } else {
                    _LoadHouse = v.House;
                    _LoadTravel = true;
                    _TravelFrom = v.Home;
                    Log += "travel: resume saved visit to house " + std::to_string(v.House) + "\n";
                }
            } else if (const auto destination = family->ClassicVisitHouse()) {
                gs.ActiveFamily = family;
                gs.ReturnHouse = int16_t(_LoadHouse);
                gs.VisitingHouse = destination;
                gs.ResumeVisit = gs.ResumeClassicVisit = true;
                _TravelFrom = _LoadHouse;
                _LoadHouse = destination;
                _LoadTravel = true;
                Log += "travel: resume classic visit to house " + std::to_string(destination) + "\n";
            }
        }
        _LoadFrames = 0;
        _Mode = Mode::Loading;
    }
}

void App::FlushTutorialCompletion(bool leaving) {
    if (!_Session || (!_Session->TutorialCompletionPending &&
        !(leaving && _Session->RetryTutorialCompletionOnLeave))) return;
    std::string error;
    if (!SavePendingTutorialCompletion(*_Session, error))
        Log += "tutorial completion could not be saved: " + error + "\n";
}

void App::FinishLeave(bool save, bool quit) {
    RestoreExchangedDesktopPixels();
    if (quit && _TravelSavePrompt == TravelSavePrompt::Quit) {
        // Exit from a blocked departure without trying to write or reopen
        // the saved neighborhood in the process being closed.
        UnloadLot();
        QuitRequested = true;
        return;
    }
    if (!save) FlushTutorialCompletion(true);
    const bool discardingVisit = _Session && !_Session->CanSaveFromOptions();
    std::optional<front::Area> destination;
    if (discardingVisit) destination = front::Area::Neighbourhood;
    if (discardingVisit && _Session->VisitLeaveTextTable() == 147) {
        const auto home = FSO::SimAntics::Engine::Utils::VMTS1Travel::ResolveLot(-1);
        if (home >= 90 && home <= 92 && _Front->Model().AreaAvailable(front::Area::MagicTown))
            destination = front::Area::MagicTown; // DVD 517263: the family's home is in Magic Town.
    }
    int16_t family = -1;
    int budget = -1;
    if (_Session) {
        budget = _Session->Budget();
        auto c = FSO::Content::Content::Get();
        auto fam = c && c->Neighborhood ? c->Neighborhood->GetFamilyForHouse((int16_t)_Session->HouseNumber) : nullptr;
        if (fam) {
            family = (int16_t)fam->ChunkID;
            // A travel picker can leave the map on another area after the household has returned.
            const auto homeArea = front::FrontEnd::AreaOfHouse(_Session->HouseNumber);
            if (!discardingVisit && homeArea != _Front->Model().CurrentArea) destination = homeArea;
        }
        if (save) {
            if (!SaveOpenLot(true)) return;
            budget = _Session->Budget();
        }
    }
    UnloadLot();
    FSO::Files::LoadProgress::Step("front: back to the neighbourhood"); // TS1(sims) hardware pass
    _Front->ReturnFromLot(family, budget, save, save, destination);
    EndSaveOverlay(); // ADDED(sims) save progress
    FSO::Files::LoadProgress::Step("front: neighbourhood ready");
    if (!_Front->Log.empty()) { Log += _Front->Log; _Front->Log.clear(); }
    Log += std::string("left the lot") + (save ? " (saved)" : "") + "\n";
    if (quit) { QuitRequested = true; return; }
    _Mode = Mode::Front;
}

void App::FinishTutorialReset(bool save) {
    RestoreExchangedDesktopPixels();
    if (!_Session || !_Front->Model().CanResetTutorial()) return;
    if (save && !SaveOpenLot(false)) return;

    BeginSaveOverlay();
    std::string error;
    const auto restoredResident = _Session->HouseNumber == 7 ? _Session->DeferredTutorialResident() : 0;
    if (!_Front->Model().ResetTutorial(error, !save, restoredResident)) {
        EndSaveOverlay();
        Log += "tutorial reset failed: " + error + "\n";
        auto& strings = front::FrontStrings::Get();
        _LotDialog->Show(strings.Get(153, 7, "Reset Tutorial"),
            strings.Get(153, 9, "The tutorial could not be reset."),
            { strings.Get(152, 0, "OK") }, nullptr);
        return;
    }
    UnloadLot();
    _Front->ReturnFromLot(-1, -1, false, false, front::Area::Neighbourhood);
    EndSaveOverlay();
    _Mode = Mode::Front;
    Log += "tutorial reset; returned to neighbourhood\n";
}

/// The lot and neighborhood use the same save and error handling from all game buttons.
bool App::SaveOpenLot(bool leaving) {
    if (!_Session || !_Session->CanSaveFromOptions()) return false;
    if (leaving && _Lot && _Lot->Holder->Holding) _Lot->Holder->ClearSelected();
    BeginSaveOverlay();
    std::string error;
    bool saved = false;
    try {
        if (!SavePendingTutorialCompletion(*_Session, error)) throw std::runtime_error(error);
        // Closing the window can save directly from Build. Finalize off-world
        // sales before the lot writer snapshots live entities and references.
        if (!_Session->ClearBuildHistory(error)) throw std::runtime_error(error);
        auto content = FSO::Content::Content::Get();
        auto family = content && content->Neighborhood ?
            content->Neighborhood->GetFamilyForHouse(int16_t(_Session->HouseNumber)) : nullptr;
        if (family) _Front->Model().SetBudget(int16_t(family->ChunkID), _Session->Budget());

        if (_PendingLotDetails) {
            const auto& [name, description] = *_PendingLotDetails;
            auto& model = _Front->Model();
            std::vector<uint8_t> details;
            if (model.PrepareLotDetails(_Session->HouseNumber, name, description, details, error)) {
                saved = SaveAndDismissTutorialGuide([&] {
                    return front::SaveEditorLot(*_Session, model, std::move(details), error, Log);
                });
            }
        } else {
            saved = SaveLotAndNeighbourhood(*_Session, *_Front, error, Log, front::LotSaveIntent::Player,
                _Front->Settings().ExportHTML);
        }
    } catch (const std::exception& ex) {
        error = ex.what();
    }
    if (_Cfg.SaveProbe) _Cfg.SaveProbe(_Session->HouseNumber, saved, error);
    if (saved) {
        _Session->MarkLotSaved();
        _PendingLotDetails.reset();
        if (!leaving) {
            EndSaveOverlay();
            Log += "saved house and neighbourhood\n";
        }
        return true;
    }

    Log += std::string(leaving ? "save failed; keeping the active lot: " : "house save failed: ") + error + "\n";
    EndSaveOverlay();
    auto& strings = front::FrontStrings::Get();
    _LotDialog->Show(strings.Get(153, 15, "Save House"),
        strings.Get(153, 14, "An error was encountered saving the house."),
        { strings.Get(152, 0, "OK") }, nullptr);
    return false;
}

void App::ConfirmLotQuit() {
    auto& strings = front::FrontStrings::Get();
    _LotQuitDialog = true;
    _LotDialog->ShowConfirmation(strings.Get(153, 1, "Quit?"), strings.Get(153, 2, "Are you sure you want to quit?"),
        { strings.Get(152, 0, "OK"), strings.Get(152, 1, "Cancel") },
        [this](int result) {
            _LotQuitDialog = false;
            if (result == 0) _PendingLeave = 4;
        });
}

/// Before the lot UI sees the input: the options panel's game buttons and their dialogs. True = input consumed.
bool App::LotFlow(const AppInput& in) {
    auto& T = front::FrontStrings::Get();
    const bool waitingForRetry = _TravelSavePrompt == TravelSavePrompt::Retry;
    const auto* vm = _Session ? _Session->VM() : nullptr;
    const bool departureAccepted = !_LotDialog->Open && vm && vm->Departure.caller;
    if (_Cfg.Desktop && _Lot && _Lot->QuitRequested && (waitingForRetry || departureAccepted)) {
        _Lot->QuitRequested = false;
        _DesktopLotCloseRequested = false;
        _TravelSavePrompt = TravelSavePrompt::Quit;
        std::optional<front::FrontDialog> retry;
        if (waitingForRetry) {
            AppInput cancelled;
            cancelled.PointerCancelled = true;
            _LotDialog->Update(cancelled);
            retry.emplace(std::move(*_LotDialog));
        }
        // Keep the accepted request until the player chooses. Cancel either
        // restores the Retry prompt or lets TravelFlow process that request.
        _LotDialog->Show(T.Get(153, 1, "Quit?"), T.Get(153, 2, "Are you sure you want to quit?"),
            { T.Get(152, 0, "OK"), T.Get(152, 1, "Cancel") },
            [this, retry = std::move(retry)](int result) mutable {
                if (result == 0) { _PendingLeave = 4; return; }
                _TravelSavePrompt = retry ? TravelSavePrompt::Retry : TravelSavePrompt::None;
                if (retry) *_LotDialog = std::move(*retry);
            });
        return true;
    }
    if (_LotDialog->Open) {
        // The existing exit prompt owns repeated window-close requests.
        // Defer a close behind other dialogs until the player resolves them.
        if (_Lot && (_LotQuitDialog || _TravelSavePrompt == TravelSavePrompt::Quit)) {
            _Lot->QuitRequested = false;
            _DesktopLotCloseRequested = false;
        }
        _LotDialog->Update(in);
        return true;
    }
    auto act = front::GameOptions::Get().TakeAction();
    if (_Lot && _Lot->LeaveRequested) { _Lot->LeaveRequested = false; act = front::GameOptions::Action::Neighbourhood; }
    [[maybe_unused]] const bool desktopWindowClose =
        _Lot && _Lot->QuitRequested && _DesktopLotCloseRequested;
    if (_Lot && _Lot->QuitRequested) {
        _Lot->QuitRequested = false;
        _DesktopLotCloseRequested = false;
        act = front::GameOptions::Action::Quit;
    }
    std::vector<std::string> ync = { T.Get(152, 2, "Yes"), T.Get(152, 3, "No"), T.Get(152, 1, "Cancel") };
    const bool editorLot = _Session && _Session->IsLotEditor();
    const int visitLeaveText = _Session ? _Session->VisitLeaveTextTable() : 0;
    const bool uneditedEditorLot = editorLot &&
        !_Session->LotHasEdits() && !_Session->PublicObjectPreviewShown() && !_PendingLotDetails;
    auto editorSaveDialog = [&](const std::string& message, const std::vector<std::string>& buttons) {
        _LotQuitDialog = act == front::GameOptions::Action::Quit;
#if defined(__SWITCH__) || defined(__vita__)
        _LotDialog->PortableKeyboard = true;
#endif
        auto details = _PendingLotDetails ? *_PendingLotDetails
            : _Front->Model().LotDetails(_Session->HouseNumber);
        _LotDialog->ShowLotDetails(details.first, details.second, message, buttons,
            [this, act](int result, const std::string& name, const std::string& description) {
                _LotQuitDialog = false;
                if (result == 0) {
                    _PendingLotDetails.emplace(name, description);
                    if (act == front::GameOptions::Action::Neighbourhood) {
                        _PendingLeave = 1;
                    } else if (SaveOpenLot(false) && act == front::GameOptions::Action::Quit) {
                        ConfirmLotQuit();
                    }
                } else if (result == 1) {
                    if (act == front::GameOptions::Action::Neighbourhood) _PendingLeave = 2;
                    if (act == front::GameOptions::Action::Quit) ConfirmLotQuit();
                }
            });
    };
    switch (act) {
        case front::GameOptions::Action::ResetTutorial:
            if (!_Session || !_Front->Model().CanResetTutorial()) return true;
            _LotDialog->Show(T.Get(153, 7, "Reset Tutorial"),
                T.Get(153, 8, "Reset the tutorial? The family living on the tutorial lot will be evicted."),
                { T.Get(152, 0, "OK"), T.Get(152, 1, "Cancel") }, [this, ync](int result) {
                    if (result != 0) return;
                    auto& strings = front::FrontStrings::Get();
                    _LotDialog->Show(strings.Get(153, 3, "Save"),
                        strings.Get(153, 4, "Do you want to save the game?"), ync, [this](int answer) {
                            if (answer == 0 || answer == 1) _PendingTutorialReset = answer == 0;
                        });
                });
            return true;
        case front::GameOptions::Action::Neighbourhood:
            if (visitLeaveText) {
                const auto& text = GameText::Get();
                const bool magicTown = visitLeaveText == 147;
                // Use the same return route for Magic Town's instructions and illustration.
                const bool returnThroughHole = magicTown && _Session->VM()->GetGlobalValue(34) != 1;
                const int body = returnThroughHole ? 2 : 0;
                const char* illustration = "";
                switch (visitLeaveText) {
                    case 143: illustration = "Downtown/dtphone.bmp"; break;
                    case 145: illustration = "Nbhd/NeighborhoodPhone.bmp"; break;
                    case 146: illustration = "Studiotown/stphone.bmp"; break;
                    case 147:
                        illustration = returnThroughHole ? "Magicland/mtclownhole.bmp" : "Magicland/mtphone.bmp";
                        break;
                }
                _LotDialog->Show(text.Live(visitLeaveText, 1, "Leaving?"),
                    text.Live(visitLeaveText, body,
                        "Leaving now discards changes from this visit. Use a public phone to go home and keep them."),
                    { T.Get(152, 0, "OK"), T.Get(152, 1, "Cancel") },
                    [this](int result) { if (result == 0) _PendingLeave = 2; }, -1, illustration);
                return true;
            }
            if (uneditedEditorLot && _Session->IsPublicEditor()) {
                // The original shows the lot's name and description when leaving a community lot opened for editing,
                // even without changes: with the save question on the neighbourhood map's lots, with only OK on Magic
                // Town's.
                if (_Session->HouseNumber >= 90 && _Session->HouseNumber <= 99) {
                    const auto details = _Front->Model().LotDetails(_Session->HouseNumber);
                    _LotDialog->ShowLotDetails(details.first, details.second, std::string(), { T.Get(152, 0, "OK") },
                        [this](int, const std::string&, const std::string&) { _PendingLeave = 2; });
                } else {
                    editorSaveDialog(T.Get(153, 4, "Do you want to save the game?"), ync);
                }
                return true;
            }
            if (uneditedEditorLot) {
                _PendingLeave = 2;
                return true;
            }
            if (editorLot) {
                editorSaveDialog(T.Get(153, 4, "Do you want to save the game?"), ync);
                return true;
            }
            _LotDialog->ShowConfirmation(T.Get(153, 3, "Save"), T.Get(153, 4, "Do you want to save the game?"), ync, [this](int r) {
                if (r == 2) return;
                _PendingLeave = r == 0 ? 1 : 2;
            });
            return true;
        case front::GameOptions::Action::Quit:
            if (uneditedEditorLot || visitLeaveText) {
                ConfirmLotQuit();
                return true;
            }
            if (_Session && _Session->CanEnterLive() &&
                !_Session->HasUnsavedHomeChanges() && vm &&
                !vm->Departure.caller &&
                !_Front->Model().HasPendingHomePurchase(_Session->HouseNumber)) {
                const auto* provider = FSO::Content::Content::Get()->Neighborhood.get();
                if (provider && !provider->GameState.VisitingHouse) {
                    ConfirmLotQuit();
                    return true;
                }
            }
            if (editorLot && !(_Session->IsPublicEditor() && desktopWindowClose)) {
                editorSaveDialog(T.Get(153, 4, "Do you want to save the game?"), ync);
                return true;
            }
            _LotQuitDialog = true;
            _LotDialog->ShowConfirmation(T.Get(153, 5, "Quit?"), T.Get(153, 6, "Do you want to save before quitting?"), ync, [this](int r) {
                _LotQuitDialog = false;
                if (r == 2) return;
                _PendingLeave = r == 0 ? 3 : 4;
            });
            return true;
        case front::GameOptions::Action::Save:
            if (editorLot) {
                editorSaveDialog(T.Get(153, 15, "Save House"), { T.Get(152, 0, "OK") });
                return true;
            }
            SaveOpenLot(false);
            return true;
        default:
            break;
    }
    return false;
}

}
