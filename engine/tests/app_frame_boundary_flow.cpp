/* SPDX-License-Identifier: MPL-2.0 */
// Asset-backed App frame fixtures. Input saves remain untouched.
#include "app/App.h"
#include "app/Theme.h"
#include "app/Font.h"
#include "app/cas/CASScreen.h"
#include "app/cas/CASTextInput.h"
#include "app/live/UILiveMode.h"
#include "app/buy/UICatalog.h"
#include "app/ui/CheatState.h"
#include "app/build/UIBuildMode.h"
#include "app/buy/UIBuyMode.h"
#include "app/buy/UIObjectHolder.h"
#include "app/front/FrontEnd.h"
#include "app/front/NeighbourhoodScreen.h"
#include "app/front/CASBridge.h"
#include "app/WorldPicking.h"
#include "app/front/FrontUI.h"
#include "app/front/CompactText.h"
#include "app/front/Spellbook.h"
#include "app/ui/OriginalPhonebook.h"
#include "app/ui/OriginalPCUI.h"
#include "app/ui/DialogObjectPicture.h"
#include "app/ui/LivePanelAssets.h"
#include "app/ui/DesktopFamilyFriends.h"
#include "app/ui/UIGraphics.h"
#include "app/ui/UIUCP.h"
#include "app/ui/OriginalTextEncoding.h"
#include "app/ui/GameText.h"
#include "app/front/GameOptions.h"
#include "app/front/ResGraphics.h"
#include "audio/GameAudio.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "content/TS1FamilyImport.h"
#include "content/TS1CharacterFiles.h"
#include "content/TS1JobProvider.h"
#include "content/TS1PersonalText.h"
#include "files/FilePool.h"
#include "files/formats/iff/chunks/CARR.h"
#include "files/formats/iff/chunks/BMP.h"
#include "files/formats/iff/chunks/CTSS.h"
#include "files/formats/iff/chunks/FAMI.h"
#include "files/formats/iff/chunks/NBRS.h"
#include "files/formats/iff/chunks/NGBH.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "files/formats/iff/chunks/STR.h"
#include "odh/loading_label.hpp"
#include "catalog_object_thumbnail.hpp"
#include "original_live_help.hpp"
#include "simantics/VM.h"
#include "simantics/VMArchitecture.h"
#include "simantics/VMContext.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMMultitileGroup.h"
#include "simantics/engine/VMQueuedAction.h"
#include "simantics/engine/VMDialogOperand.h"
#include "simantics/engine/VMTS1Outfits.h"
#include "simantics/engine/VMTS1Neighbourhood.h"
#include "simantics/engine/VMTS1Travel.h"
#include "simantics/engine/VMSuitProvider.h"
#include "simantics/engine/VMThread.h"
#include "simantics/model/VMDialogInfo.h"
#include "world/model/Blueprint.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <numeric>
#include <set>
#include <iostream>
#include <cmath>
#include <stdexcept>
#include <thread>
using namespace simapp;
static void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
static void click(App& a,int x,int y){AppInput i;i.DesktopPointer=true;i.TouchX=x;i.TouchY=y;i.TouchDown=i.Touching=true;a.Frame(i,0);i.TouchDown=i.Touching=false;i.TouchUp=true;a.Frame(i,0);}

// Exercise the actual App/front-end draw path. Fixture publication is limited
// to PendingDialog, just as the scheduling modes below use the VM callback.
static void frame16(App& a,AppInput input=AppInput{}){a.Frame(input,16);}
static void button16(App& a,uint32_t button){AppInput input;input.Down=button;frame16(a,input);}
static void click16(App& a,int x,int y){AppInput input;input.DesktopPointer=true;input.TouchX=x;input.TouchY=y;input.TouchDown=input.Touching=true;frame16(a,input);input.TouchDown=input.Touching=false;input.TouchUp=true;frame16(a,input);}
static void touch16(App& app, int x, int y) {
    AppInput input;
    input.TouchX = x;
    input.TouchY = y;
    input.TouchDown = input.Touching = true;
    frame16(app, input);
    input.TouchDown = input.Touching = false;
    input.TouchUp = true;
    frame16(app, input);
}
static void reportPresented(const App& a,const char* step){
 const auto& p=a.DrawnFrame();
 std::cout<<"PRESENTED_FIXTURE step="<<step<<" scene="<<int(p.scene)<<" house="<<p.house<<" area="<<p.area
  <<" modal="<<p.modal<<" family_picker="<<p.family_picker<<" destination_picker="<<p.destination_picker
  <<" cheats="<<p.cheats<<" pie="<<p.pie<<"\n";
}
static bool plainMap(const FramePresentation& p){return p.scene==FramePresentation::Scene::Map&&!p.modal&&!p.family_picker&&!p.destination_picker&&!p.cheats&&!p.pie;}
static bool plainLot(const FramePresentation& p){return p.scene==FramePresentation::Scene::Lot&&p.house==9&&!p.modal&&!p.family_picker&&!p.destination_picker&&!p.cheats&&!p.pie;}

static int worldLighting(App& app, LotSession& session) {
    using FSO::LotView::Framebuffer;
    app.Speed = 0;
    auto& world = *session.World();
    auto& blueprint = *world.GetBlueprint();
    auto& state = world.State;
    auto& settings = app.Front()->Settings();
    require(!session.Family.empty(), "Lighting fixture requires an occupied house");
    require(state.OriginalRoofLighting && blueprint.RoofComp.GetLighting().Available(),
            "Lot entry did not bind the original roof material");
    require(blueprint.RoofComp.GetLighting().Ambient == FSO::Common::TS1::RoofRGB{},
            "Original roof ambient should be zero");

    session.SetWallsMode(2);
    settings.Shadows = false;
    settings.AntiAlias = true;
    settings.Lighting = true;
    settings.TerrainDetail = 2;
    settings.ApplyCharacterDetail(2);
    app.Front()->SaveSettings();
    frame16(app);
    require(state.OriginalAvatarLighting && blueprint.AvatarLight.Active &&
            blueprint.AvatarLight.ResourceReady && state.AvatarSourceFrame.Bound,
            "The running lot did not bind the original avatar light resource");
    bool sawBlendNormals = false;
    for (const auto* component : blueprint.Avatars) {
        if (!component || !component->Avatar) continue;
        for (const auto& binding : component->Avatar->Bindings) {
            if (binding && binding->Mesh && !binding->Mesh->BlendData.empty()) {
                require(binding->Mesh->BlendNormals.size() == binding->Mesh->BlendData.size(),
                        "An avatar mesh omitted authored blend normals");
                sawBlendNormals = true;
            }
        }
    }
    require(sawBlendNormals, "Fixture did not load an avatar with blended normals");

    // Compare the same viewport and camera in both frontends. The offscreen
    // draw keeps the current pose and clock fixed while changing only lighting.
    session.CenterOn(session.Family.front());
    world.FreeCenter = true;
    Framebuffer lit(App::TOP_W, App::TOP_H), fallback(App::TOP_W, App::TOP_H);
    const auto hash = [](const Framebuffer& frame) {
        uint64_t digest = 0xcbf29ce484222325ULL;
        for (const auto color : frame.Color) digest = (digest ^ color) * 0x100000001b3ULL;
        return digest;
    };
    world.Draw(lit);
    state.OriginalAvatarLighting = false;
    world.Draw(fallback);
    state.OriginalAvatarLighting = true;
    size_t changed = 0;
    for (size_t i = 0; i < lit.Color.size(); ++i) changed += lit.Color[i] != fallback.Color[i];
    require(changed && lit.Depth == fallback.Depth,
            "Original light should change avatar color with identical depth in the same pose");
    const auto litHash = hash(lit), fallbackHash = hash(fallback);

    if (!app.IsDesktop()) {
        using Clock = std::chrono::steady_clock;
        for (int repetition = 0; repetition < 3; ++repetition) {
            for (bool enabled : {repetition % 2 == 0, repetition % 2 != 0}) {
                state.OriginalAvatarLighting = enabled;
                for (int i = 0; i < 8; ++i) world.Draw(lit);
                std::vector<double> samples;
                for (int i = 0; i < 40; ++i) {
                    const auto begin = Clock::now();
                    world.Draw(lit);
                    samples.push_back(std::chrono::duration<double, std::milli>(Clock::now() - begin).count());
                }
                std::sort(samples.begin(), samples.end());
                std::cout << "LIGHT_DRAW host_sample=" << repetition << " original=" << enabled
                          << " median_ms=" << (samples[19] + samples[20]) / 2
                          << " p95_ms=" << samples[37] << '\n';
            }
        }
        state.OriginalAvatarLighting = true;
    }
    world.FreeCenter = false;

    if (!app.IsDesktop()) {
        const auto previousMode=app.Lot()->CurrentMode;
        app.Lot()->SetMode(LotScreen::Mode::Options);
        frame16(app);
        const auto touchOption = [&](const char* id) {
            int x=0,y=0;
            require(app.ScriptButtonPos(id,x,y), "compact graphics option has no visible target");
            touch16(app,x,y);
        };
        int x=0,y=0;
        if (!app.ScriptButtonPos("gopt_lighting",x,y)) touchOption("gopt_graphics");
        const auto oldLighting = settings.Lighting;
        touchOption("gopt_lighting");
        require(state.ObjectLighting != oldLighting && state.AvatarSourceFrame.Bound &&
                state.OriginalRoofLighting, "Object lighting changed the avatar or roof lighting path");
        touchOption("gopt_lighting");
        require(state.ObjectLighting == oldLighting, "Could not restore compact Lighting");
        touchOption("gopt_chardetail0");
        require(state.CharacterDetail == 0 &&
                blueprint.RoofComp.GetRawCharacterDetail() == 0, "Compact Low did not reach the materials");
        touchOption("gopt_chardetail2");
        require(state.CharacterDetail == 2 &&
                blueprint.RoofComp.GetRawCharacterDetail() == 2, "Compact High did not reach the materials");
        app.Lot()->SetMode(previousMode);
    }

    session.ShowRoof();
    session.CenterOn(session.Family.front());
    world.FreeCenter = true;
    world.Draw(lit);
    world.FreeCenter = false;
    require(state.DrawRoofs && blueprint.RoofComp.LastStats.Pixels > 0,
            "The lit roof was not drawn");
    std::cout << "WORLD_LIGHTING layout=" << (app.IsDesktop() ? "desktop" : "compact")
              << " avatar_changed_pixels=" << changed
              << " roof_pixels=" << blueprint.RoofComp.LastStats.Pixels
              << " lit_hash=" << std::hex << litHash << " fallback_hash=" << fallbackHash
              << " roof_hash=" << hash(lit) << std::dec << '\n';
    return 0;
}

static int vacationPicker(App& app, LotSession& session) {
 require(session.CanEnterLive() && !session.Family.empty(), "Vacation fixture needs an occupied household");
 app.Speed = 0;
 PendingDialog destination;
 destination.Type = 7;
 destination.Block = true;
 session.Dialogs.push_back(destination);
 frame16(app);
 require(app.Front()->Picking() && app.DrawnFrame().destination_picker, "Vacation picker missing");

 AppInput escape;
 escape.Down = BTN_B;
 escape.TextCancel = true;
 escape.DesktopEscape = true;
 frame16(app, escape);
 require(app.Front()->Picking() && session.Dialogs.size() == 1, "keyboard Escape closed the Vacation picker");

 int x=0, y=0;
 require(app.ScriptHousePos(46, x, y), "Vacation picker beach lot missing");
 AppInput press;
 press.DesktopPointer = true;
 press.TouchX = x;
 press.TouchY = y;
 press.TouchDown = press.Touching = true;
 frame16(app, press);
 app.RequestDesktopQuit();
 frame16(app);
 require(app.DrawnFrame().destination_picker && app.DrawnFrame().modal, "window close confirmation was hidden behind the picker");
 reportPresented(app, "destination-quit-dialog");
 AppInput controllerCancel;
 controllerCancel.Down = BTN_B;
 controllerCancel.TextCancel = true;
 frame16(app, controllerCancel);
 require(app.Front()->Picking() && session.Dialogs.size() == 1 && !app.DrawnFrame().modal && !app.QuitRequested,
         "quit cancellation reached or closed the destination picker");
 reportPresented(app, "destination-quit-cancelled");

 press.TouchDown = press.Touching = false;
 press.TouchUp = true;
 frame16(app, press);
 require(app.Front()->Picking() && session.Dialogs.size() == 1,
         "a map press started before the dialog selected a lot afterward");

 frame16(app, controllerCancel);
 require(!app.Front()->Picking() && session.Dialogs.empty(), "controller Cancel did not complete");
 frame16(app);
 const auto& frame = app.DrawnFrame();
 require(app.Session() == &session && frame.scene == FramePresentation::Scene::Lot &&
         frame.house == session.HouseNumber && !frame.modal && !frame.destination_picker,
         "controller Cancel did not restore the household");
 std::cout<<"PASS Vacation picker Escape, quit confirmation and controller cancellation\n";
 return 0;
}

static int creditsPresentation(App& app) {
    int x = 0, y = 0;
    require(app.ScriptHousePos(69, x, y), "Credits setup needs the real neighborhood");
    frame16(app);
    require(app.ScriptButtonPos("credits", x, y), "the neighborhood logo is missing");
    click16(app, x, y);
    require(app.Front()->InSubScreen(), "the neighborhood logo did not open Credits");
    frame16(app);
    const auto initial = app.Top.Px;
    const auto bandStart = size_t(app.Top.Width) * (app.Top.Height / 3);
    const auto bandEnd = size_t(app.Top.Width) * (app.Top.Height * 5 / 6);
    AppInput down;
    down.Held = BTN_DOWN;
    bool animated = false;
    for (int i = 0; i < 200 && !animated; ++i) {
        frame16(app, down);
        animated = !std::equal(initial.begin() + bandStart, initial.begin() + bandEnd,
                               app.Top.Px.begin() + bandStart);
    }
    require(animated, "the Credits lines never appeared on the game canvas");
    button16(app, BTN_B);
    frame16(app);
    require(!app.Front()->InSubScreen() && plainMap(app.DrawnFrame()),
            "closing Credits did not restore the map");
    std::cout << "PASS Credits scroll on the game canvas and return to the neighborhood\n";
    return 0;
}

static int presented(App& a){
 a.Speed=0;
 bool sawLoading=false,sawTransitionLoading=false,sawMap=false;
 for(int frame=0;frame<1200;++frame){
  frame16(a);
  const auto& p=a.DrawnFrame();
  if(p.scene==FramePresentation::Scene::Loading)sawLoading=true;
  if(a.Front()->CurrentState()==front::FrontEnd::State::Neighbourhood&&p.scene==FramePresentation::Scene::Loading)
   sawTransitionLoading=true;
  if(plainMap(p)){sawMap=true;break;}
 }
 require(sawLoading&&sawTransitionLoading&&sawMap,"natural Loading->map draw boundary missing");
 require(a.CurrentMode()==App::Mode::Front&&!a.Session(),"map observation loaded a house");
 reportPresented(a,"map-after-loading");

 // Normal map Quit/Cancel input, without accepting Quit or writing settings.
 button16(a,BTN_START);
 require(a.DrawnFrame().scene==FramePresentation::Scene::Map&&a.DrawnFrame().modal,"map Quit dialog not painted");
 reportPresented(a,"map-quit-dialog");
 button16(a,BTN_B);
 require(plainMap(a.DrawnFrame())&&!a.QuitRequested,"map Cancel did not restore its input layer");
 reportPresented(a,"map-quit-cancelled");

 // Family-bin presentation is a real existing PC button and cancellation.
 int x=0,y=0;
 require(a.ScriptButtonPos("movein",x,y),"family-bin button missing on drawn map");
 click16(a,x,y);
 require(a.DrawnFrame().scene==FramePresentation::Scene::Map&&a.DrawnFrame().family_picker,"family picker not painted");
 reportPresented(a,"family-picker");
 button16(a,BTN_B);
 require(plainMap(a.DrawnFrame()),"family picker Cancel did not clear its layer");

 // ScriptHousePos may finish boot: call it ONLY after the genuine map above.
 require(plainMap(a.DrawnFrame()),"house lookup preceded drawn map readiness");
 require(a.ScriptHousePos(9,x,y),"house missing from drawn map");
 click16(a,x,y);
 for(int frame=0;frame<240&&!a.Session();++frame)frame16(a);
 require(a.Session()&&a.CurrentMode()==App::Mode::Live,"house not live");
 a.Speed=0;
 frame16(a);
 require(plainLot(a.DrawnFrame()),"completed house draw not observed");
 auto* s=a.Session();auto vm=s->VM();
 require(s->Dialogs.empty(),"unexpected baseline dialog in presented fixture");
 reportPresented(a,"lot");

 PendingDialog regular;regular.Title="Presented fixture";regular.Message="A controlled painted dialogue.";regular.HasYes=true;regular.Block=true;
 s->Dialogs.push_back(regular);
 frame16(a);
 require(a.DrawnFrame().scene==FramePresentation::Scene::Lot&&a.DrawnFrame().modal,"regular dialogue did not report its paint result");
 reportPresented(a,"regular-dialogue");
 button16(a,BTN_A);
 require(s->Dialogs.empty()&&plainLot(a.DrawnFrame()),"normal dialogue response left a painted modal");

 // Publish after SimDialogView::Update, from the actual simulation callback.
 // With no caller/wait source this pet choice must not paint, even though the
 // queue contains it during Draw. Resolve-without-owner permits its ordinary
 // stale-ticket cleanup on the following Update, without a synthetic response.
 bool published=false;const auto before=s->Updates;
 vm->OnTraceInstruction=[&](auto*,uint16_t,int){
  if(published)return;published=true;
  PendingDialog pet;pet.Type=9;pet.Title="Source-less pet fixture";pet.Block=true;pet.ChoiceSourceResolved=true;
  pet.Choices.resize(1);pet.Choices[0].Label="No owner";
  s->Dialogs.push_back(pet);
 };
 a.Speed=1;
 for(int frame=0;frame<120&&!published;++frame)frame16(a);
 vm->OnTraceInstruction=nullptr;a.Speed=0;
 require(published&&s->Updates>before,"pet fixture was not published by a real VM update");
 require(s->Dialogs.size()==1&&s->Dialogs.front().Type==9&&!s->PetChoiceCurrent(s->Dialogs.front()),"source-less pet fixture changed before draw inspection");
 require(plainLot(a.DrawnFrame()),"suppressed pet choice falsely reported a painted modal");
 reportPresented(a,"pet-suppressed");
 frame16(a);
 require(s->Dialogs.empty()&&plainLot(a.DrawnFrame()),"stale pet cleanup retained modal metadata");
 reportPresented(a,"pet-next-frame");

 // Existing chord opens the console; normal Cancel closes it. No cheat text.
 AppInput chord;chord.Held=BTN_L|BTN_R;chord.Down=BTN_SELECT;frame16(a,chord);
 require(a.DrawnFrame().scene==FramePresentation::Scene::Lot&&a.DrawnFrame().cheats,"console overlay not reported");
 reportPresented(a,"cheats-open");
 button16(a,BTN_B);frame16(a);
 require(plainLot(a.DrawnFrame()),"console Cancel retained its presentation flag");

 PendingDialog destination;destination.Type=5;destination.Title="Destination fixture";destination.Block=true;
 s->Dialogs.push_back(destination);
 frame16(a);
 require(a.CurrentMode()==App::Mode::Live&&a.Session()==s,"destination fixture changed the household session");
 require(a.DrawnFrame().scene==FramePresentation::Scene::Map&&a.DrawnFrame().destination_picker&&a.DrawnFrame().house==-1,"destination map inherited lot readiness");
 reportPresented(a,"destination-picker");

 button16(a,BTN_B);
 require(s->Dialogs.empty()&&!a.Front()->Picking(),"normal destination Cancel did not complete");
 require(a.DrawnFrame().scene==FramePresentation::Scene::Map&&a.DrawnFrame().destination_picker,"selection-completion frame lost its drawn destination layer");
 reportPresented(a,"destination-cancel-frame");
 frame16(a);
 require(a.Session()==s&&plainLot(a.DrawnFrame()),"destination Cancel did not restore the drawn house layer");
 reportPresented(a,"lot-after-destination-cancel");
 std::cout<<"PASS presented: real App.Frame draws, controlled dialogue publication, no Save or committed trip\n";
 return 0;
}

static int loadingArt(const std::string& root) {
 using namespace simapp::front;
 auto& ui=ResGraphics::Get();
 require(ui.Open(root+"/UIGraphics"),"UI archive unavailable");
 Canvas shown(800,600);
 const auto initial=RGBA(149,87,53);
 shown.Clear(initial);
 DrawLotLoadStart(shown,shown,nullptr,false);
 require(std::all_of(shown.Px.begin(),shown.Px.end(),[&](auto px){return px==initial;}),"home replaced the desktop map");
 require(std::string(FrontEnd::TravelLoadingVariant(85,5,false,false))=="kStudiotownFanGo","Studio fan trip did not select tram");
 require(std::string(FrontEnd::TravelLoadingVariant(85,5,true,false))=="kStudiotownGo","Studio fame trip did not select limousine");
 require(std::string(FrontEnd::TravelLoadingVariant(94,5,false,false))=="kMagicLandHoleGo","Magic portal did not select hole");
 require(std::string(FrontEnd::TravelLoadingVariant(94,5,false,true))=="kMagicLandGo","Magic phone did not select balloon");
 require(std::string(FrontEnd::TravelLoadingVariant(5,94,false,false))=="kMagicLandHoleGo","Magic hole return selected wrong transport");
 require(std::string(FrontEnd::TravelLoadingVariant(5,94,false,true))=="kMagicLandGo","Magic phone return selected wrong transport");
 require(FrontEnd::TravelLoadingVariant(85,5,std::nullopt,false)==nullptr,"Unknown Studio traveller changed fallback");
 require(FrontEnd::TravelLoadingVariant(45,5,true,false)==nullptr,"Vacation was changed by Studio fame");
 for(const auto* resource:{"kNeighborhoodGo","kDTGo","kVacationGo","kVacationGo2","kStudiotownGo","kStudiotownFanGo","kMagicLandGo","kMagicLandHoleGo"}) {
  Canvas expected;
  require(ui.Load(resource,expected,false)&&expected.Width==800&&expected.Height==600,"destination artwork unavailable");
  DrawLotLoadStart(shown,shown,resource,false);
  require(shown.Px==expected.Px,"desktop destination has extra startup pixels");
  DrawLotLoadStart(shown,shown,resource,true);
  require(shown.Px!=expected.Px,"missing handheld status");
  for(int y=0;y<600;++y)for(int x=0;x<800;++x)
   if(y<560||y>=588||x<310||x>=490)require(shown.Px[y*800+x]==expected.Px[y*800+x],"status damaged destination artwork");
 }
 using namespace FSO::Files::Formats::IFF::Chunks;
 Canvas english,portuguese;
 const auto systemLanguage=STR::DefaultLangCode;
 for(auto code:{STRLangCode::EnglishUS,STRLangCode(14)}) {
  STR::DefaultLangCode=code;
  shown.Clear(initial);
  DrawLotLoadStart(shown,shown,nullptr,true);
  require(shown.Px.front()==initial&&shown.Px[573*800+315]!=initial,"home handheld status or outgoing map missing");
  (code==STRLangCode::EnglishUS?english:portuguese)=shown;
 }
 STR::DefaultLangCode=systemLanguage;
 require(odh_host::loading_label(14)=="Carregando..."&&english.Px!=portuguese.Px,"handheld text did not follow language");
 Canvas top(400,240),bottom(320,240);
 top.Clear(initial); bottom.Clear(initial);
 DrawLotLoadStart(top,bottom,nullptr,true);
 require(top.Px.front()==initial&&top.Px.back()==initial&&bottom.Px.front()!=initial,"dual-screen home transition");
 auto first=bottom.Px;
 DrawLotLoadBar(bottom,0.75f);
 require(bottom.Px!=first,"missing dual-screen load progress");
 std::cout<<"PASS: eight clean desktop destination pictures and travel variant selection; localized handheld status, single/dual screen homes, progress."<<std::endl;
 return 0;
}
static int lotLoadingAudio(App& app, const std::string& mode, bool& titleMusicRequested) {
    using simaudio::MusicMode;
    auto& audio = simaudio::GameAudio::Get();
    require(audio.Ready(), "DVD sound banks missing");
    for (int frame = 0; frame < 240 && !plainMap(app.DrawnFrame()); ++frame) frame16(app);
    require(plainMap(app.DrawnFrame()), "neighborhood was not drawn");
    const bool studio = mode == "audio-studio";
    const bool downtown = mode == "audio-downtown";
    const bool resumeStudio = mode == "audio-resume-studio";
    int x = 0, y = 0;
    if (studio || downtown) {
        require(app.ScriptButtonPos(studio ? "studiotown" : "downtown", x, y), "destination button missing");
        click16(app, x, y);
        frame16(app);
        const auto area = studio ? front::Area::StudioTown : front::Area::Downtown;
        require(app.Front()->Model().CurrentArea == area, "district map did not open");
    }
    const auto expected = studio ? MusicMode::StudioTown : downtown ? MusicMode::Downtown :
                          resumeStudio ? MusicMode::Neighborhood : MusicMode::Fade;
    const int house = studio ? 85 : downtown ? 21 : 5;
    if (resumeStudio) {
        // Exercise the real map click with a prepared visit marker. This
        // case ends before loading the visit's separate lot snapshot.
        auto& neighborhood = *FSO::Content::Content::Get()->Neighborhood;
        auto* family = neighborhood.GetFamilyForHouse(house);
        require(family, "family needed to prepare the visit marker");
        auto& visit = neighborhood.GameState.SavedVisits[family->ChunkID];
        visit.Home = house;
        visit.House = 85;
    }
    titleMusicRequested = false;
    require(app.ScriptHousePos(house, x, y), "lot missing");
    click16(app, x, y);
    require(app.CurrentMode() == App::Mode::Loading, "no lot load transition");
    require(audio.CurrentMusicMode() == expected && !titleMusicRequested,
            "lot load restarted the title music or dropped the district score");
    if (resumeStudio) {
        require(app.Log.find("travel: resume saved visit to house 85") != std::string::npos,
                "the clicked home did not resolve to studio visit 85");
        std::cout << "PASS audio-resume-studio through the loading boundary\n";
        return 0;
    }
    for (int frame = 0; frame < 240 && !app.Session(); ++frame) frame16(app);
    require(app.Session() && app.Session()->HouseNumber == house, "selected lot did not open");
    if (studio) {
        AppInput enterBuild;
        enterBuild.DesktopAction = DesktopCommand::Build;
        frame16(app, enterBuild);
        require(audio.CurrentMusicMode() == MusicMode::StudioTown &&
                    audio.NowPlaying() == "Music/Modes/Superstar/" &&
                    app.Log.find("mode build\n") != std::string::npos,
                "the Studio build catalog did not keep its district music");
    }
    require(audio.CurrentMusicMode() != MusicMode::Load && !titleMusicRequested,
            "title music restarted before or during lot admission");
    std::cout << "PASS " << mode << " area audio through loading and lot " << house << '\n';
    return 0;
}

static int compactTutorial(App& app, LotSession& session) {
    // Register with a live fixture entity to exercise the UI lifecycle. There
    // is no authored wait tree on this household member.
    auto* controller = session.SelectedSim();
    require(controller && session.VM()->RegisterTS1Tutorial(controller),
            "compact tutorial fixture could not register");
    app.Speed = 0;
    PendingDialog lesson;
    lesson.Type = 4;
    lesson.Tutorial = true;
    lesson.Message = "Read this on the top screen, then use the controls below.";
    session.Dialogs.push_back(lesson);
    frame16(app);

    int x = 0, y = 0;
    auto visible = [&](const std::string& id) { return app.ScriptButtonPos(id, x, y); };
    auto tap = [&](const std::string& id) {
        require(visible(id), id.c_str());
        click16(app, x, y);
    };
    require(!app.Lot()->HasModalSimDialog() && !visible("tab_mood"),
            "nonblocking lesson captured the panel or registration did not collapse it");
    touch16(app, 24, 224);
    require(!app.DrawnFrame().modal && session.Dialogs.size() == 1,
            "compact lesson did not fold or sent a VM response");
    touch16(app, 24, 224);
    require(app.DrawnFrame().modal && session.Dialogs.size() == 1,
            "compact lesson did not reopen");
    tap("mode_live");
    require(visible("tab_mood"), "compact panel did not open behind the lesson");
    tap("compact_detail_need_0");
    require(visible("compact_detail_close"), "touching a need did not show its authored help");
    tap("compact_detail_close");
    tap("tab_job");
    using FSO::SimAntics::Model::VMPersonDataVariable;
    auto* jobs = FSO::Content::Content::Get()->Jobs.get();
    auto* career = jobs ? jobs->GetJob(1) : nullptr;
    require(career && !career->JobLevels.empty(), "fixture needs an authored career");
    auto& requirement = career->JobLevels.front().MinRequired[1];
    const auto savedRequirement = requirement;
    const auto age = controller->GetPersonData(VMPersonDataVariable::PersonsAge);
    const auto job = controller->GetPersonData(VMPersonDataVariable::JobType);
    const auto level = controller->GetPersonData(VMPersonDataVariable::JobPromotionLevel);
    controller->SetPersonData(VMPersonDataVariable::PersonsAge, 18);
    controller->SetPersonData(VMPersonDataVariable::JobType, 1);
    controller->SetPersonData(VMPersonDataVariable::JobPromotionLevel, 0);
    requirement = 0;
    frame16(app);
    const auto countMarkers = [&] {
        return std::count(app.Bottom.Px.begin(), app.Bottom.Px.end(), RGBA(195, 205, 205));
    };
    const auto withoutRequirement = countMarkers();
    requirement = 1000;
    frame16(app);
    require(countMarkers() > withoutRequirement, "compact Job panel did not draw its career threshold");
    requirement = savedRequirement;
    controller->SetPersonData(VMPersonDataVariable::PersonsAge, age);
    controller->SetPersonData(VMPersonDataVariable::JobType, job);
    controller->SetPersonData(VMPersonDataVariable::JobPromotionLevel, level);
    frame16(app);
    tap("compact_detail_career");
    require(visible("compact_detail_close"), "compact career detail did not open");
    tap("compact_detail_close");
    tap("compact_detail_skill_0");
    require(visible("compact_detail_close"), "compact skill help did not open");
    tap("compact_detail_close");
    tap("tab_pers");
    tap("compact_detail_trait_0");
    require(visible("compact_detail_close"), "compact personality help did not open");
    tap("compact_detail_close");
    tap("tab_rel");
    const auto& hits = app.Lot()->Hits;
    const auto relationship = std::find_if(hits.begin(), hits.end(), [](const auto& hit) {
        return hit.Id.rfind("compact_detail_relationship_", 0) == 0;
    });
    require(relationship != hits.end(), "compact tutorial fixture needs a known relationship");
    const auto relationshipId = relationship->Id;
    tap(relationshipId);
    require(visible("compact_detail_close"), "compact relationship help did not open");
    tap("compact_detail_close");
    tap("mode_live");
    require(!visible("tab_mood") && session.Dialogs.size() == 1 && session.Dialogs.front().Tutorial,
            "closing the compact panel answered the lesson instead");
    require(session.VM()->UnregisterTS1Tutorial(controller), "tutorial fixture could not unregister");
    std::cout << "PASS compact tutorial leaves the touch controls live and opens the authored live-panel details\n";
    return 0;
}

static int compactOptionsTouchGeometry(App& app) {
    app.Speed = 0;
    app.Lot()->SetMode(LotScreen::Mode::Options);
    frame16(app);
    require(!app.Lot()->HasModalSimDialog(), "a modal obscured Options");
    app.SetHostFocusEventsAvailable(true);
    front::GameOptions::Get().Current = front::GameOptions::Page::Play;
    frame16(app);
    const auto& hits = app.Lot()->Hits;
    const auto find = [&](const std::string& id) {
        const auto it = std::find_if(hits.begin(), hits.end(), [&](const auto& hit) { return hit.Id == id; });
        require(it != hits.end(), "compact play option was not visible");
        return it->R;
    };
    const auto background = find("gopt_background");
    const auto caption = find("gopt_help_65");
    const auto reset = find("gopt_tutorial_reset");
    for (int y = background.Y; y < background.Bottom(); ++y)
        for (int x = background.X; x < background.Right(); ++x)
            require(app.Lot()->HitAt(x, y) == "gopt_background",
                    "Another control stole a Background Simulation touch");
    for (int y = caption.Y; y < caption.Bottom(); ++y)
        for (int x = caption.X; x < caption.Right(); ++x)
            require(app.Lot()->HitAt(x, y) == "gopt_help_65",
                    "Another control stole the Background Simulation help caption");
    require(app.Lot()->HitAt(reset.X + 8, reset.Y + 8) == "gopt_tutorial_reset",
            "Reset Tutorial lost its touch target");
    std::cout << "PASS compact Background Simulation, help caption and Reset Tutorial have separate touch targets\n";
    return 0;
}

static int compactOptionsHelp(App& app) {
    app.Speed = 0;
    auto& lot = *app.Lot();
    auto& settings = app.Front()->Settings();
    auto& options = front::GameOptions::Get();
    lot.SetMode(LotScreen::Mode::Options);
    options.Current = front::GameOptions::Page::Play;
    options.Help.clear();
    options.HelpTime = 0;
    settings.QuickTips = settings.EdgeScrolling = false;
    app.Front()->SaveSettings();
    frame16(app);
    const auto path = app.Front()->SaveRoot() + "/sims_options.txt";
    const auto optionsBytes = [&] {
        std::ifstream file(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), {});
    };
    const auto hit = [&](const char* id) {
        const auto it = std::find_if(lot.Hits.begin(), lot.Hits.end(),
                                    [&](const auto& item) { return item.Id == id; });
        if (it == lot.Hits.end()) throw std::runtime_error(std::string("missing options hit: ") + id);
        return it->R;
    };
    const auto tapHit = [&](const char* id) {
        const auto r = hit(id);
        touch16(app, r.X + r.W / 2, r.Y + r.H / 2);
    };
    const auto pressHit = [&](const char* id) {
        const auto r = hit(id);
        AppInput pointer;
        pointer.TouchX = r.X + r.W / 2;
        pointer.TouchY = r.Y + r.H / 2;
        pointer.TouchDown = pointer.Touching = true;
        frame16(app, pointer);
        pointer.TouchDown = false;
        return pointer;
    };
    const auto release = [&](AppInput pointer) {
        pointer.Touching = false;
        pointer.TouchUp = true;
        frame16(app, pointer);
    };
    const auto verifyHelp = [&](int caption, const std::vector<uint32_t>& previous) {
        const auto& text = GameText::Get();
        require(options.Help == text.UIUTF8(145, caption + 1, "", false) + "\n" +
                                text.UIUTF8(145, caption + 2, "", false) &&
                options.HelpTime < 0 && app.Top.Px != previous,
                "visible caption did not open original manual help with Quick Tips off");
    };

    const auto before = optionsBytes();
    require(!before.empty(), "manual help fixture needs a disposable writable profile");
    auto pointer = pressHit("gopt_edgescroll");
    require(!settings.EdgeScrolling && optionsBytes() == before,
            "checkbox changed or persisted before release");
    pointer.TouchX = pointer.TouchY = 1;
    frame16(app, pointer);
    release(pointer);
    require(!settings.EdgeScrolling && optionsBytes() == before,
            "releasing outside the checkbox committed its preference");

    pointer = pressHit("gopt_help_62");
    require(options.Help.empty(), "caption opened help before release");
    AppInput lostFocus; lostFocus.PointerCancelled = true;
    frame16(app, lostFocus);
    release(pointer);
    require(options.Help.empty() && optionsBytes() == before,
            "a canceled caption still opened help or saved a preference");

    const auto visible = app.Top.Px;
    const auto edge = hit("gopt_edgescroll");
    touch16(app, edge.X + 19, edge.Y + edge.H / 2);
    require(!settings.EdgeScrolling && optionsBytes() == before,
            "touching the Edge Scrolling caption changed or saved the preference");
    verifyHelp(62, visible);
    tapHit("gopt_help_62");
    require(options.Help.empty(), "touching the same caption did not close manual help");
    Canvas closed(app.Top.Width, app.Top.Height);
    closed.Clear(RGBA(24, 32, 40));
    const auto closedBackground = closed.Px;
    options.DrawHelp(closed, 16);
    require(closed.Px == closedBackground, "closing manual help left its overlay visible");
    tapHit("gopt_edgescroll");
    front::FrontSettings saved;
    saved.Load(path, false, true);
    require(settings.EdgeScrolling && saved.EdgeScrolling && !saved.QuickTips,
            "checkbox did not persist its change independently of help");

    tapHit("gopt_graphics");
    const auto graphicOptions = optionsBytes();
    const auto graphics = app.Top.Px;
    tapHit("gopt_help_31");
    verifyHelp(31, graphics);
    require(optionsBytes() == graphicOptions, "radio caption changed a saved preference");
    const int previousDetail = settings.CharacterDetail;
    const int detail = (previousDetail + 1) % 3;
    const auto detailId = "gopt_chardetail" + std::to_string(detail);
    pointer = pressHit(detailId.c_str());
    require(settings.CharacterDetail == previousDetail && optionsBytes() == graphicOptions,
            "radio changed or persisted before release");
    release(pointer);
    saved.Load(path, false, true);
    require(settings.CharacterDetail == detail && saved.CharacterDetail == detail,
            "radio did not persist a selection");

    tapHit("gopt_sound");
    require(options.Help.empty(), "page switch left stale manual help");
    const auto soundOptions = optionsBytes();
    const auto sound = app.Top.Px;
    tapHit("gopt_help_44");
    verifyHelp(44, sound);
    require(optionsBytes() == soundOptions, "volume caption changed a saved preference");
    for (int step = 0; step <= 10; ++step) {
        const auto id = "gopt_sl_fx_" + std::to_string(step);
        const auto r = hit(id.c_str());
        for (int x = r.X; x < r.Right(); ++x)
            require(lot.HitAt(x, r.Y + r.H / 2) == id, "another control stole a slider step");
    }
    const int music = settings.MusicVolume;
    pointer = pressHit("gopt_sl_fx_3");
    require(settings.SoundVolume == 30, "volume slider did not start at the pressed step");
    const auto end = hit("gopt_sl_music_9");
    pointer.TouchX = end.X + end.W / 2;
    pointer.TouchY = end.Y + end.H / 2;
    frame16(app, pointer);
    require(settings.SoundVolume == 90 && settings.MusicVolume == music,
            "dragging did not track the horizontal position on the captured slider");
    frame16(app, lostFocus);
    pointer.TouchX = hit("gopt_sl_fx_10").Right() - 1;
    release(pointer);
    saved.Load(path, false, true);
    require(settings.SoundVolume == 90 && saved.SoundVolume == 90 && saved.MusicVolume == music,
            "slider lost its saved value or a stale release changed it");

    options.Help = "Long localized help";
    for (int line = 1; line <= 20; ++line) options.Help += "\nHelp line " + std::to_string(line);
    const int zoom = app.Session()->DisplayZoom();
    if (zoom != 2) lot.ZoomCamera(zoom < 2 ? 1 : -1);
    require(app.Session()->DisplayZoom() == 2, "manual help needs room to zoom in both directions");
    const auto helpFrame = [&] {
        Canvas canvas(app.Top.Width, app.Top.Height);
        canvas.Clear(RGBA(24, 32, 40));
        options.DrawHelp(canvas, 16);
        return canvas.Px;
    };
    const auto firstLines = helpFrame();
    button16(app, BTN_DOWN);
    require(helpFrame() != firstLines, "the 16th help line could not be reached");
    require(app.Session()->DisplayZoom() == 2, "scrolling help down zoomed out of the lot");
    button16(app, BTN_UP);
    require(helpFrame() == firstLines, "manual help could not scroll back to the beginning");
    require(app.Session()->DisplayZoom() == 2, "scrolling help up zoomed into the lot");
    for (int i = 0; i < 5; ++i) button16(app, BTN_DOWN);
    const auto lastLines = helpFrame();
    require(lastLines != firstLines, "manual help stopped before the last lines");
    button16(app, BTN_DOWN);
    require(helpFrame() == lastLines, "scrolling passed the end of manual help");
    require(app.Session()->DisplayZoom() == 2, "scrolling at the end of help changed lot zoom");
    tapHit("gopt_sound");
    require(options.Help.empty(), "switching pages did not close scrolled help");
    button16(app, BTN_UP);
    require(app.Session()->DisplayZoom() == 3, "normal zoom did not resume after closing help");
    button16(app, BTN_DOWN);
    require(app.Session()->DisplayZoom() == 2, "normal zoom out did not resume after closing help");
    tapHit("gopt_sound");
    tapHit("gopt_help_44");
    lot.SetMode(LotScreen::Mode::Live);
    frame16(app);
    require(options.Help.empty(), "manual help remained after leaving Options");
    lot.SetMode(LotScreen::Mode::Options);
    frame16(app);
    require(options.Current == front::GameOptions::Page::None, "opening Options left a category active");
    const auto beforeCategories = optionsBytes();
    const std::pair<const char*, const char*> categories[] = {
        {"gopt_graphics", "gopt_effects"}, {"gopt_sound", "gopt_sl_fx_1"}, {"gopt_play", "gopt_html"}
    };
    for (const auto& [category, control] : categories) {
        tapHit(category);
        const auto area = hit(control);
        tapHit(category);
        require(options.Current == front::GameOptions::Page::None, "a second tap did not close the category");
        const int x = area.X + area.W / 2, y = area.Y + area.H / 2;
        require(lot.HitAt(x, y) != control, "a closed category left its setting target active");
        touch16(app, x, y);
        require(optionsBytes() == beforeCategories, "touching a setting in a closed category saved changes");
        tapHit(category);
        hit(control);
        tapHit(category);
    }
    std::cout << "PASS compact options release, capture cancellation, slider drag, manual help, scrolling and persistence\n";
    return 0;
}

static int cancelTutorialFromOptions(App& app, LotSession& session) {
    using namespace FSO::LotView::Model;
    // Tutorial.iff, OBJD 16807. Exercise its authored cancel tree, with no
    // dialog or held object competing for the input.
    auto* tutorial = session.Context()->CreateObjectInstance(0xC3249A1D, LotTilePos::OUT_OF_WORLD,
                                                             Direction::NORTH, true);
    require(tutorial && tutorial->BaseObject(), "missing authored tutorial controller");
    auto* controller = tutorial->BaseObject();
    require(session.VM()->IsTS1TutorialController(controller) || session.VM()->RegisterTS1Tutorial(controller),
            "could not register the authored tutorial controller");
    session.Dialogs.clear();
    app.Speed = 0;
    app.Lot()->SetMode(LotScreen::Mode::Options);
    frame16(app);
    require(!app.Lot()->HasModalSimDialog(), "a modal obscured Options");
    AppInput escape;
    escape.Down = BTN_B;
    escape.TextCancel = escape.DesktopEscape = app.IsDesktop();
    frame16(app, escape);
    require(!session.VM()->HasTS1Tutorial() && app.Lot()->CurrentMode == LotScreen::Mode::Options,
            "one cancel in Options failed to stop the tutorial without leaving the panel");
    std::cout << "PASS cancel in Options executed the original tutorial cancel tree on the first input\n";
    return 0;
}

static int compactPreviewCoordinates(App& app) {
    app.Speed = 0;
    frame16(app);
    const auto& lot = *app.Lot();
    const auto view = lot.ViewRect;
    require(view.W > 0 && view.H > 0, "the compact scene preview was not drawn");
    const auto centerSample = [](int pixel, int display, int scene) {
        return int((2LL * pixel + 1) * scene / (2LL * display));
    };
    for (int y = 0; y < view.H; ++y) {
        for (int x = 0; x < view.W; ++x) {
            int tx, ty, bx, by;
            require(lot.ViewToTop(view.X + x, view.Y + y, tx, ty), "a preview pixel lost its touch target");
            require(tx == centerSample(x, view.W, app.Top.Width) &&
                    ty == centerSample(y, view.H, app.Top.Height),
                    "compact preview touch did not use the thumbnail's sampled scene pixel");
            lot.TopToView(tx, ty, bx, by);
            require(bx == view.X + x && by == view.Y + y,
                    "the compact cursor mapped back to a different preview pixel");
        }
    }
    std::cout << "PASS compact preview picking and cursor agree on all "
              << view.W * view.H << " preview pixels\n";
    return 0;
}

static int compactFocus(App& app, LotSession& session) {
    struct PointerProbe final : UICustomLotControl {
        int presses = 0, releases = 0, cancellations = 0;
        void MouseDown(LotControlState&) override { ++presses; }
        void MouseUp(LotControlState&) override { ++releases; }
        void Update(LotControlState&, bool) override {}
        void CancelPointer() override { ++cancellations; }
        void Release() override {}
    };
    app.Speed = 0;
    auto* lot = app.Lot();
    lot->SetMode(LotScreen::Mode::Build);
    require(lot->CurrentMode == LotScreen::Mode::Build, "compact fixture cannot enter Build");
    lot->Build->SetTool(UIBuildMode::Tool::Wall);
    require(lot->Build->Select(0), "fixture could not select the wall tool");
    auto probe = std::make_unique<PointerProbe>();
    auto* events = probe.get();
    lot->Build->Control = std::move(probe);
    frame16(app);

    int x = 0, y = 0;
    require(app.ScriptButtonPos("view", x, y), "compact Build touch view missing");
    AppInput press;
    press.TouchX = x; press.TouchY = y;
    press.TouchDown = press.Touching = true;
    frame16(app, press);
    require(events->presses == 1 && events->releases == 0, "touch did not begin a Build gesture");

    PendingDialog modal;
    modal.Block = true;
    modal.Message = "Focus loss with an active dialog";
    session.Dialogs.push_back(modal);
    AppInput cancel;
    cancel.PointerCancelled = true;
    frame16(app, cancel);
    require(events->cancellations == 1 && events->releases == 0, "focus loss did not cancel Build under a dialog");
    session.Dialogs.clear();

    AppInput release;
    release.TouchX = x; release.TouchY = y; release.TouchUp = true;
    frame16(app, release);
    require(events->releases == 0, "orphan touch release confirmed the cancelled Build gesture");
    frame16(app, press);
    frame16(app, release);
    require(events->presses == 2 && events->releases == 1 && events->cancellations == 1,
            "fresh gesture did not reach the preserved Build tool exactly once");
    for (const bool releaseImmediately : {false, true}) {
        const int cancellations = events->cancellations;
        frame16(app, press);
        AppInput outside;
        outside.TouchX = x;
        outside.TouchY = lot->ViewRect.Bottom();
        require(lot->HitAt(outside.TouchX, outside.TouchY) != "view",
                "fixture needs a point outside the lot preview");
        if (!releaseImmediately) {
            outside.Touching = true;
            frame16(app, outside);
            auto reenter = release;
            reenter.TouchUp = false;
            reenter.Touching = true;
            frame16(app, reenter);
        }
        outside.Touching = false;
        outside.TouchUp = true;
        frame16(app, releaseImmediately ? outside : release);
        require(events->releases == 1 && events->cancellations == cancellations + 1,
                "leaving the compact preview must cancel the Build stroke even across reentry");
    }
    std::cout << "PASS compact Build cancels on focus loss and exit from the preview\n";
    return 0;
}

static int portableDesktopTouch(App& app,LotSession& session) {
    using FSO::SimAntics::Model::VMPlacementError;
    app.Speed=0;
    CheatState::Get().Sweep=false; // Keep world scripts from opening a dialog during this gesture pair.
    app.Front()->Settings().EdgeScrolling=false;
    auto& lot=*app.Lot();
    auto& holder=*lot.Holder;
    lot.SetMode(LotScreen::Mode::Buy);
    session.SetBudget(50000);
    frame16(app);
    const auto legalPositions=[&](size_t wanted) {
        std::vector<std::pair<int,int>> screen;
        std::set<std::pair<int,int>> tiles;
        for (int y=12;y<app.Top.Height-12;y+=8) for (int x=12;x<app.Top.Width-12;x+=8) {
            if (!app.AllowsPortableWorldTouch(x,y)) continue;
            holder.Update(x,y,false);
            if (holder.Holding->CanPlace!=VMPlacementError::Success) continue;
            const auto tile=holder.Holding->TilePos;
            if (!tiles.emplace(int(std::floor(tile.X)),int(std::floor(tile.Y))).second) continue;
            screen.emplace_back(x,y);
            if (screen.size()==wanted) return screen;
        }
        return screen;
    };
    int selected=-1;
    for (int category=0;category<8 && selected<0;++category) {
        lot.Buy->Tap("cat"+std::to_string(category));
        for (size_t i=0;i<lot.Buy->Current.size();++i) {
            const auto* item=lot.Buy->Current[i];
            if (item->Price==0 || !lot.Buy->Select(int(i)) ||
                !holder.Holding || holder.Holding->CatalogAutoRepeat) continue;
            if (legalPositions(2).size()==2) {
                selected=int(i);
                break;
            }
        }
    }
    require(selected>=0,"an ordinary affordable Buy item must be available");
    require(lot.Buy->DesktopQueryVisible,"the newly selected item should describe itself");
    frame16(app);
    const auto guid=holder.Holding->GUID;
    const auto price=holder.Holding->Price;
    std::cout<<"ordinary Buy item "<<std::hex<<guid<<std::dec<<'\n';
    const auto center=session.World()->State.CenterTile();
    constexpr int panDistance=92;
    const auto positionPan=[&] {
        for (int y=40;y<app.Top.Height-40;y+=14) for (int x=40;x<app.Top.Width-panDistance-40;x+=14)
            if (app.AllowsPortableWorldTouch(x,y) && app.AllowsPortableWorldTouch(x+panDistance,y))
                return std::pair{x,y};
        const auto& query=lot.Buy->DesktopQueryRect;
        std::cout<<"pan diagnostic canvas "<<app.Top.Width<<'x'<<app.Top.Height<<
            " query "<<query.X<<','<<query.Y<<','<<query.W<<','<<query.H<<
            " open="<<lot.Buy->DesktopQueryVisible<<" dialogs="<<session.Dialogs.size()<<'\n';
        throw std::runtime_error("no world drag outside the catalog information panel");
    };
    const auto drag=[&](bool touch) {
        const auto [x,y]=positionPan();
        AppInput pan;
        pan.DesktopPointer=pan.MouseRightDown=pan.MouseRightHeld=true;
        pan.TouchCamera=touch;
        pan.TouchX=x;pan.TouchY=y;
        require(app.AllowsPortableWorldTouch(x,y),"pan anchor is covered by a control");
        frame16(app,pan);
        require(app.AllowsPortableWorldTouch(x+panDistance,y),"pan destination is covered by a control");
        pan.TouchX+=panDistance;pan.MouseRightDown=false;
        frame16(app,pan);
        const auto delta=session.World()->State.CenterTile()-center;
        pan.MouseRightHeld=false;pan.MouseRightUp=true;
        frame16(app,pan);
        return delta;
    };
    lot.Buy->DesktopQueryVisible=false;
    const auto initialFacing=holder.Holding->Dir;
    const auto pcDelta=drag(false);
    require(holder.Holding && holder.Holding->GUID==guid,"PC pan lost the ordinary catalog preview");
    const auto pcPosition=holder.Holding->TilePos;
    const auto pcFacing=holder.Holding->Dir;
    const auto pcValidity=holder.Holding->CanPlace;
    session.World()->State.CenterTile(center);
    require(lot.Buy->Select(selected),"fixture could not reopen the same description after the PC pan");
    frame16(app);
    holder.Holding->Dir=initialFacing;
    const auto touchDelta=drag(true);
    require(session.Budget()==50000 && holder.Holding && holder.Holding->GUID==guid &&
            !holder.Holding->Clicked && !lot.Buy->DesktopQueryVisible,
            "a two-finger pan must keep the object in hand and avoid a purchase");
    require(holder.Holding->TilePos==pcPosition && holder.Holding->Dir==pcFacing &&
            holder.Holding->CanPlace==pcValidity,
            "the held preview after a two-finger pan must match the PC camera gesture");
    std::cout<<"camera movement touch "<<touchDelta.X<<' '<<touchDelta.Y<<" PC "<<pcDelta.X<<' '<<pcDelta.Y<<'\n';
    require(pcDelta!=st::Vector2{} && std::abs(pcDelta.X-touchDelta.X)<.0001 &&
            std::abs(pcDelta.Y-touchDelta.Y)<.0001,
            "touch did not reproduce the PC's camera movement");
    session.World()->State.CenterTile(center);
    frame16(app);

    const auto place=[&](bool repeat) {
        const auto locations=legalPositions(1);
        require(!locations.empty(),"no legal spot in the fixture's visible lot");
        AppInput touch;
        touch.DesktopShift=repeat;touch.DesktopPointer=touch.Touching=touch.TouchDown=true;
        touch.TouchX=locations.front().first;touch.TouchY=locations.front().second;
        frame16(app,touch);
        touch.Touching=touch.TouchDown=false;touch.TouchUp=true;
        frame16(app,touch);
    };
    place(true);
    require(session.Budget()==50000-price && holder.Holding && holder.Holding->GUID==guid,
            "the touch repeat gesture did not retain another copy of the same item");
    place(false);
    require(session.Budget()==50000-2*price && !holder.Holding,
            "a normal touch should place the second item and empty the hand");
    std::cout<<"PASS Android world packets reproduce PC camera delta, two placements, and ordinary release\n";
    return 0;
}

static int compactResidualPanels(App& app,LotSession& session) {
    using FSO::SimAntics::Model::VMPersonDataVariable;
    using FSO::Files::Formats::IFF::Chunks::InventoryItem;
    using Tab=UILiveMode::Tab;
    app.Speed=0;
    auto& lot=*app.Lot();
    auto* actor=session.SelectedSim();
    auto* content=FSO::Content::Content::Get();
    require(actor && content && content->Neighborhood,"compact panel fixture requires a live actor and neighborhood");
    const auto position=[&](const char* id,int& x,int& y){return app.ScriptButtonPos(id,x,y);};
    const auto exists=[&](const char* id){int x=0,y=0;return position(id,x,y);};
    const auto tap=[&](const char* id) {
        int x=0,y=0;
        if (!position(id,x,y)) throw std::runtime_error(std::string("missing control: ")+id);
        touch16(app,x,y);
    };
    lot.SetMode(LotScreen::Mode::Live);
    frame16(app);

    auto& neighborhood=*content->Neighborhood;
    const auto* family=neighborhood.GetFamilyForHouse(session.HouseNumber);
    auto* resident=neighborhood.GetNeighborByID(actor->GetPersonData(VMPersonDataVariable::NeighborId));
    require(family && family->FamilyGUIDs.size()>=2 && resident && neighborhood.Neighbors,
            "friends counter fixture requires a multi-member household");
    bool mutualFriend=false;
    for (auto& candidate:neighborhood.Neighbors->Entries) {
        if (!candidate || candidate->PersonData.size()<=65 || !candidate->PersonData[61] ||
            candidate->PersonData[65]>1 ||
            std::find(family->FamilyGUIDs.begin(),family->FamilyGUIDs.end(),candidate->GUID)!=family->FamilyGUIDs.end())
            continue;
        resident->Relationships[candidate->NeighbourID]={100};
        candidate->Relationships[resident->NeighbourID]={100};
        mutualFriend=true;
        break;
    }
    const auto friends=original::FamilyFriendsSnapshot(session);
    require(mutualFriend && friends && *friends>0, "fixture must count an external mutual friend as on PC");
    Canvas background(48,240);
    require(UIGraphics::Get().DrawImage(background,"cpanel/Backgrounds/PanelBack.bmp",
                Rect(0,0,48,240),Rect(0,0,60,100)),"mode strip art must be present in the install");
    auto expected=background;
    require(UIGraphics::Get().DrawButtonFit(expected,"cpanel/Buttons/camera.bmp",ButtonState::Disabled,
                Rect(2,132,21,26)),"disabled camera art must be present in the install");
    Canvas controls(48,240);
    UIUCP::Draw(lot,controls,Rect(0,0,48,240));
    size_t cameraPixels=0,cameraMatches=0;
    for (int y=132;y<158;++y) for (int x=2;x<23;++x) {
        const auto pixel=expected.Px[size_t(y)*48+x];
        if (pixel==background.Px[size_t(y)*48+x]) continue;
        ++cameraPixels;
        cameraMatches+=controls.Px[size_t(y)*controls.Width+x]==pixel;
    }
    std::cout<<"disabled camera pixels "<<cameraMatches<<"/"<<cameraPixels<<'\n';
    require(cameraPixels>20 && cameraMatches==cameraPixels && !exists("mode_photo"),
            "compact photo button should match the disabled artwork without an actionable hit");
    const Rect friendCount(16,188,28,12);
    DrawTextCentered(expected,FontId::Small,friendCount,std::to_string(*friends),RGBA(41,231,90));
    int friendInk=0,friendMatches=0;
    for (int y=friendCount.Y;y<friendCount.Bottom();++y) for (int x=friendCount.X;x<friendCount.Right();++x) {
        const auto index=size_t(y)*48+x;
        if (expected.Px[index]==background.Px[index]) continue;
        ++friendInk;
        friendMatches+=controls.Px[index]==expected.Px[index];
    }
    require(friendInk>4 && friendMatches==friendInk,"compact mode panel omitted the PC household friends count");

    auto& inventory=content->Neighborhood->InitInventoryForNID(actor->GetPersonData(VMPersonDataVariable::NeighborId));
    const auto add=[&](int type,uint32_t guid,uint16_t count){
        InventoryItem item;item.Type=type;item.GUID=guid;item.Count=count;inventory.push_back(item);
    };
    inventory.clear();
    add(5,7,11);add(0,0x80000002u,22);add(4,7,33);add(7,0x99E81BECu,12);
    tap("tab_inv");
    int firstX=0,firstY=0,aliasX=0,aliasY=0;
    require(position("compact_detail_inventory_1",firstX,firstY) &&
            position("compact_detail_inventory_0",aliasX,aliasY) &&
            !exists("compact_detail_inventory_2") && !exists("compact_detail_inventory_3") &&
            aliasX>firstX+38 && aliasY==firstY,
            "signed GUID sort, alias gap and gift filtering must match PC");
    tap("compact_detail_inventory_0");
    require(exists("compact_detail_close"),"last shared alias opens its actual inventory detail");
    inventory[0].Count=12;
    frame16(app);
    require(!exists("compact_detail_close"),"a changed quantity kept a stale inventory popup");

    for (uint32_t i=0;i<80;++i) add(0,0x40000000u+i,1);
    frame16(app);
    tap("inv_next");
    require(exists("inv_prev"),"large inventory must reach the second page");
    const auto beforeNeighbor=actor->GetPersonData(VMPersonDataVariable::NeighborId);
    int16_t other=25000;
    while (content->Neighborhood->GetInventoryByNID(other)) --other;
    auto& second=content->Neighborhood->InitInventoryForNID(other);
    second=inventory;
    actor->SetPersonData(VMPersonDataVariable::NeighborId,other);
    frame16(app);
    require(!exists("inv_prev") && exists("inv_next"),"a different inventory owner did not reset pagination");
    actor->SetPersonData(VMPersonDataVariable::NeighborId,beforeNeighbor);
    tap("tab_interest");
    require(lot.Live->CurrentTab==Tab::Interests,"human can enter Interests");
    const auto pet=std::find_if(session.Family.begin(),session.Family.end(),[](auto* member) {
        return member && member->GetPersonData(VMPersonDataVariable::Gender)>=2;
    });
    require(pet!=session.Family.end(),"fixture must include the household pet");
    session.Select(int(pet-session.Family.begin()));
    frame16(app);
    require(lot.Live->CurrentTab==Tab::Mood && !exists("tab_interest") && exists("compact_detail_need_0"),
            "a pet selection should reopen the same Needs tab that PC uses");
    session.Select(session.IndexOfFamily(actor));
    frame16(app);
    require(lot.Live->CurrentTab==Tab::Mood && exists("tab_interest"),"returning to a human should restore the usable tab");

    require(content->GetFameResource()!=nullptr,"fixture must include Superstar data");
    actor->SetPersonData(VMPersonDataVariable::PersonsAge,18);
    actor->SetPersonData(VMPersonDataVariable::JobPromotionLevel,0);
    actor->SetPersonData(VMPersonDataVariable::JobType,1);
    actor->SetPersonData(VMPersonDataVariable(80),400);
    tap("tab_job");
    require(!exists("compact_detail_fame") && exists("compact_detail_career"),"employment should take precedence over fame");
    actor->SetPersonData(VMPersonDataVariable::JobType,0);
    actor->SetPersonData(VMPersonDataVariable(80),0);
    frame16(app);
    require(!exists("compact_detail_fame") && exists("compact_detail_career"),"zero-score actor must show unemployment");
    actor->SetPersonData(VMPersonDataVariable(80),400);
    actor->SetPersonData(VMPersonDataVariable(81),4);
    frame16(app);
    require(exists("compact_detail_fame") && !exists("compact_detail_career"),"eligible actor must get the Fame panel");
    tap("compact_detail_fame");
    require(exists("compact_detail_close"),"eligible actor opens the Fame detail");
    tap("compact_detail_close");

    lot.SetMode(LotScreen::Mode::Build);
    auto& build=*lot.Build;
    build.SetTool(UIBuildMode::Tool::Terrain);
    frame16(app);
    require(build.Control && exists("draw_done"),"terrain highlight must activate a tool from the start");
    const int initial=build.CaptureDesktopSelection().TerrainAction;
    tap("draw_done");
    require(!build.Control && exists("sub0"),"the armed toolbar must lead back to terrain selection");
    tap("sub1");
    require(build.Control && build.CaptureDesktopSelection().TerrainAction!=initial,
            "switching subtools should keep an active terrain control");
    const int remembered=build.CaptureDesktopSelection().TerrainAction;
    lot.SetMode(LotScreen::Mode::Live);
    require(!build.Control,"leaving Build must release its terrain control");
    lot.SetMode(LotScreen::Mode::Build);
    require(build.Control && build.CaptureDesktopSelection().TerrainAction==remembered,
            "the highlighted terrain subtool should remain active after re-entering Build");
    std::cout<<"PASS compact disabled photo, family friends, inventory aliases and invalidation, pet tab, Fame, and terrain\n";
    return 0;
}

static int compactObjectHover(App& app, LotSession& session) {
    app.Speed = 0;
    auto& lot = *app.Lot();
    lot.SetMode(LotScreen::Mode::Live);
    frame16(app);
    int bx = 0, by = 0, x = 0, y = 0;
    require(lot.ScriptObjectPos("", bx, by, nullptr) && lot.ViewToTop(bx, by, x, y),
        "hover fixture needs one visible lot object");
    (void)x;(void)y;
    int px=-1,py=-1,badX=-1,badY=-1;
    auto* actor=session.SelectedSim();
    auto* vm=session.VM();
    std::map<int16_t,bool> checked;
    for (int sy=10;sy<app.Top.Height-10 && (px<0 || badX<0);sy+=4)
        for (int sx=10;sx<app.Top.Width-10 && (px<0 || badX<0);sx+=4) {
            const auto id=session.PickDisplayObject(sx,sy,1).ObjectID;
            if (!id) continue;
            const auto [known,inserted]=checked.emplace(id,false);
            if (inserted) {
                auto* target=vm->GetObjectById(id);
                if (target && target->MultitileGroup) target=target->MultitileGroup->GetInteractionGroupLeader(target);
                known->second=target && !target->Dead && !target->GetPieMenu(vm,actor,false).empty();
            }
            if (known->second && px<0) {px=sx;py=sy;}
            if (!known->second && badX<0) {badX=sx;badY=sy;}
        }
    require(px>=0 && badX>=0,"need usable and unavailable objects in the same scene");
    lot.CursorX=badX;lot.CursorY=badY;
    lot.ShowPointer();
    frame16(app);
    require(lot.Live->CursorArt()=="Shared/cursors/LiveObjectUnavail.cur","unavailable object advertised actions");
    lot.CursorX=px;lot.CursorY=py;
    for (int i=0;i<3;++i) frame16(app);
    require(lot.Live->CursorArt()=="Shared/cursors/LiveObjectAvail.cur" ||
            lot.Live->CursorArt()=="Shared/cursors/LivePerson.cur","usable object has no usable cursor");
    const auto marks = [&] {
        size_t count = 0;
        for (int yy = std::max(0, py - 8); yy < std::min(app.Top.Height, py + 9); ++yy)
            for (int xx = std::max(0, px - 8); xx < std::min(app.Top.Width, px + 9); ++xx)
                if (app.Top.Px[size_t(yy) * app.Top.Width + xx] == RGBA(255, 218, 94, 255)) ++count;
        return count;
    };
    require(marks() >= 10, "visible lot target did not receive the compact hover indicator");
    frame16(app);
    require(marks() >= 10, "static hover did not retain its indicator");
    PendingDialog modal;
    modal.Block = true;
    modal.Message = "This modal owns input while shown";
    modal.HasYes = true;
    session.Dialogs.push_back(modal);
    frame16(app);
    require(marks() == 0 && !lot.Pie.IsOpen && !lot.CompactWorldPointerOwned(),
        "modal retained world target focus");
    AppInput press; press.Down = BTN_A;
    frame16(app, press);
    require(!lot.Pie.IsOpen, "modal confirmation reached the underlying world pointer");
    require(session.Dialogs.empty(), "confirmation did not dismiss the hover fixture modal");

    int haloX = -1, haloY = -1;
    FSO::SimAntics::VMEntity* haloTarget = nullptr;
    for (int sy = 10; sy < app.Top.Height - 10 && !haloTarget; ++sy) {
        for (int sx = 10; sx < app.Top.Width - 10 && !haloTarget; ++sx) {
            if (session.PickDisplayObject(sx, sy, 1).ObjectID) continue;
            const auto id = session.PickDisplayObject(sx, sy).ObjectID;
            if (!id) continue;
            auto* target = vm->GetObjectById(id);
            if (target && target->MultitileGroup) {
                target = target->MultitileGroup->GetInteractionGroupLeader(target);
            }
            if (!target || target->Dead || target->GetPieMenu(vm, actor, false).empty()) continue;
            haloTarget = target;
            haloX = sx;
            haloY = sy;
        }
    }
    require(haloTarget, "need a usable object reachable only outside the one-pixel hover radius");
    lot.CursorX = haloX;
    lot.CursorY = haloY;
    lot.ShowPointer();
    for (int i = 0; i < 3; ++i) frame16(app);
    const auto haloCursor = lot.Live->CursorArt();
    size_t haloMarks = 0;
    for (int yy = haloY - 8; yy <= haloY + 8; ++yy) {
        for (int xx = haloX - 8; xx <= haloX + 8; ++xx) {
            if (app.Top.Px[size_t(yy) * app.Top.Width + xx] == RGBA(255, 218, 94, 255)) ++haloMarks;
        }
    }
    frame16(app, press);
    require(lot.Pie.IsOpen && lot.PieTarget == haloTarget,
            "controller opened a different target than the halo pick");
    require((haloCursor == "Shared/cursors/LiveObjectAvail.cur" ||
             haloCursor == "Shared/cursors/LivePerson.cur") && haloMarks >= 10,
            "menu accepted a target beyond one pixel without showing the compact hover indicator");
    button16(app, BTN_B);
    require(!lot.Pie.IsOpen, "cancel did not close the halo target menu");
    std::cout << "PASS compact object pick indicator, modal ownership and controller halo at "
              << haloX << ',' << haloY << " -> " << haloTarget->ObjectID << '\n';
    return 0;
}

static int movingLiveTouch(App& app, LotSession& session) {
    using FSO::SimAntics::VMEntity;
    app.Speed=0;
    CheatState::Get().Sweep=false;
    auto& lot=*app.Lot();
    auto* vm=session.VM();
    auto* actor=session.SelectedSim();
    require(actor, "moving Live touch fixture needs a selected Sim");
    frame16(app);
    struct Contact { int x, y, topX, topY; };
    const auto locate = [&](VMEntity* entity) -> std::optional<Contact> {
        float drawnX=0, drawnY=0;
        if (!session.EntityScreenPos(entity,drawnX,drawnY,.75f)) return {};
        const auto bounds=app.IsDesktop() ? Rect(0,0,app.Top.Width,app.Top.Height) : lot.ViewRect;
        for (int y=bounds.Y+3; y<bounds.Bottom()-3; y+=4)
            for (int x=bounds.X+3; x<bounds.Right()-3; x+=4) {
                int topX=x, topY=y;
                if (app.IsDesktop()) {
                    if (!app.AllowsPortableWorldTouch(x,y)) continue;
                } else if (lot.HitAt(x,y)!="view" || !lot.ViewToTop(x,y,topX,topY)) continue;
                if (std::abs(topX-drawnX)>100 || std::abs(topY-drawnY)>100) continue;
                if (session.PickDisplayObject(topX,topY).ObjectID==entity->ObjectID)
                    return Contact{x,y,topX,topY};
            }
        return {};
    };
    VMEntity* target=nullptr;
    std::optional<Contact> contact;
    for (auto* candidate : session.Family) {
        if (!candidate || candidate==actor || candidate->Dead ||
            candidate->GetPieMenu(vm,actor,false).empty()) continue;
        if ((contact=locate(candidate))) { target=candidate; break; }
    }
    require(target && contact, "moving Live touch fixture needs a visible second Sim with interactions");
    const auto point=*contact;
    if (!app.IsDesktop()) {
        lot.CursorX=point.topX; lot.CursorY=point.topY;
        button16(app,BTN_A);
        require(lot.Pie.IsOpen && lot.PieTarget==target,"A must pick immediately");
        button16(app,BTN_B);
    }
    const auto begin = [&](const Contact& where) {
        AppInput input;
        input.DesktopPointer=app.IsDesktop();
        input.TouchX=where.x; input.TouchY=where.y;
        if (app.IsDesktop()) {
            input.LiveTouchPick=app.CapturePortableLiveTouch(where.x,where.y);
            require(input.LiveTouchPick && input.LiveTouchPick->Entity==target, "wrong Android press target");
        } else {
            input.TouchDown=input.Touching=true;
            frame16(app,input);
        }
        require(!lot.Pie.IsOpen, "the first contact must allow camera arbitration");
        return input;
    };
    const auto finish = [&](AppInput input) {
        input.TouchDown=input.Touching=app.IsDesktop();
        input.TouchUp=!app.IsDesktop();
        frame16(app,input);
    };
    const auto captured=begin(point);
    const auto start=target->Position();
    for (const auto& [dx,dy] : {std::pair{3,0}, std::pair{-3,0}, std::pair{0,3}, std::pair{0,-3},
                               std::pair{7,0}, std::pair{-7,0}, std::pair{0,7}, std::pair{0,-7}}) {
        target->SetPosition(FSO::LotView::Model::LotTilePos::FromBigTile(start.TileX()+dx,start.TileY()+dy,start.Level),
                            target->Direction(), session.Context());
        frame16(app);
        if (target->Position()!=start && target->Position().Level>0 &&
            session.PickDisplayObject(point.topX,point.topY).ObjectID!=target->ObjectID) break;
    }
    require(target->Position()!=start && target->Position().Level>0 &&
            session.PickDisplayObject(point.topX,point.topY).ObjectID!=target->ObjectID,
            "the pressed Sim must move off the pressed pixels");
    finish(captured);
    require(lot.Pie.IsOpen && lot.PieTarget==target, "a delayed tap must keep the Sim seen at press time");
    lot.Pie.Close();
    lot.PieTarget=nullptr;

    target->SetPosition(start,target->Direction(),session.Context());
    frame16(app);
    contact=locate(target);
    require(contact.has_value(), "restored Sim must be reachable for the stale target control");
    const auto removed=begin(*contact);
    vm->RemoveEntity(target);
    frame16(app);
    finish(removed);
    require(!lot.Pie.IsOpen, "a removed target must not retarget the press to floor or another Sim");
    std::cout<<"PASS Live touch preserves a moved Sim and discards a removed target\n";
    return 0;
}

static int compactCatalog(App& app, LotSession& session) {
    app.Speed = 0;
    auto* lot = app.Lot();
    session.SetBudget(0);
    lot->SetMode(LotScreen::Mode::Buy);
    auto tap = [&](const char* id) {
        int x = 0, y = 0;
        frame16(app);
        require(lot->ScriptButtonPos(id, x, y), id);
        touch16(app, x, y);
    };
    tap("mode_buy");
    require(lot->Buy->RoomCategories, "pressing active Buy did not switch to room categories");
    tap("cat0");
    require(lot->Buy->Category == 0, "room category did not open");
    lot->SetMode(LotScreen::Mode::Build);
    lot->SetMode(LotScreen::Mode::Buy);
    require(!lot->Buy->RoomCategories && lot->Buy->Category == -1 && lot->Buy->Subsort == -1,
            "fresh Buy entry retained the previous mode or category");
    const auto items = UICatalog::Get().ByFunction(0, -1);
    const auto item = std::find_if(items.begin(), items.end(), [](const auto* entry) { return entry->Price > 0; });
    require(item != items.end(), "fixture needs a paid Buy catalog item");
    lot->Buy->Current = {*item};

    const auto entities = session.VM()->Entities.size();
    require(!lot->Buy->Select(0) && lot->Buy->DesktopQueryVisible && lot->Buy->DesktopQueryUnaffordable &&
            lot->Buy->DesktopQueryItem == *item && !lot->Holder->Holding,
            "unaffordable item did not open a quote without materializing a purchase");
    frame16(app);
    const auto quoteVisible = [&] {
        for (int y = 0; y < app.Top.Height; ++y)
            if (app.Top.Px[size_t(y) * app.Top.Width + 20] == RGBA(230, 75, 65)) return true;
        return false;
    };
    require(quoteVisible() &&
            session.Budget() == 0 && session.VM()->Entities.size() == entities,
            "unaffordable compact quote was not painted or changed the household");
    button16(app, BTN_B);
    require(!lot->Buy->DesktopQueryVisible, "closing a compact quote did not return to the catalog");

    lot->SetMode(LotScreen::Mode::Build);
    lot->Build->SetTool(UIBuildMode::Tool::Door);
    const auto& doors = lot->Build->Current;
    const auto door = std::find_if(doors.begin(), doors.end(), [](const auto* entry) { return entry->Price > 0; });
    require(door != doors.end(), "fixture needs a paid Build catalog item");
    require(!lot->Build->Select(int(door - doors.begin())) && !lot->Holder->Holding &&
            !lot->Build->Control && lot->Buy->DesktopQueryVisible, "unaffordable door did not show a quote");
    frame16(app);
    require(quoteVisible() &&
            session.Budget() == 0 && session.VM()->Entities.size() == entities,
            "compact door quote was not painted or changed the household");
    button16(app, BTN_B);
    lot->Build->SetTool(UIBuildMode::Tool::Floor);
    const auto& floors = lot->Build->Current;
    const auto floor = std::find_if(floors.begin(), floors.end(), [](const auto* entry) {
        return entry->Price > 0 && entry->ResID != 0 && entry->Special == UICatalogElement::SpecialType::Floor;
    });
    require(floor != floors.end() && !session.CanAfford(int((*floor)->Price)),
            "fixture needs an unaffordable floor brush");
    require(lot->Build->Select(int(floor - floors.begin())) && lot->Build->Control,
            "unaffordable compact floor brush cannot be selected for free operations");

    using namespace FSO::SimAntics::Model;
    auto* arch = session.Context()->Architecture();
    auto tryFloor = [&](bool withFunds) {
        for (int y = 2; y + 2 < arch->Height; ++y) {
            for (int x = 2; x + 2 < arch->Width; ++x) {
                if (arch->GetFloor(x, y, 1).Pattern != 0) continue;
                VMArchitectureCommand command;
                command.Type = VMArchitectureCommandType::FLOOR_RECT;
                command.x = x; command.y = y; command.level = 1; command.pattern = (*floor)->ResID;
                std::vector<VMArchitectureCommand> commands{command};
                int cost = 0;
                const bool ran = session.RunArchitecture(commands, cost);
                if (cost <= 0) continue;
                require(ran == withFunds && arch->GetFloor(x, y, 1).Pattern == (withFunds ? command.pattern : 0),
                        "the command's actual floor cost did not gate the edit");
                return commands;
            }
        }
        throw std::runtime_error("no buildable fixture floor tile");
    };
    tryFloor(false);
    require(session.Budget() == 0, "rejected floor advanced the budget");
    session.SetBudget(1000);
    auto eraser = tryFloor(true);
    require(session.Budget() < 1000, "successful floor edit did not charge the family");
    const auto floorCommand = eraser.front();
    tap("build_undo");
    require(arch->GetFloor(floorCommand.x, floorCommand.y, 1).Pattern == 0 &&
            lot->Build->CurrentTool == UIBuildMode::Tool::Floor, "undo failed with the floor brush selected");
    tap("build_redo");
    require(arch->GetFloor(floorCommand.x, floorCommand.y, 1).Pattern == floorCommand.pattern &&
            lot->Build->CurrentTool == UIBuildMode::Tool::Floor, "redo failed with the floor brush selected");
    session.SetBudget(0);
    eraser.front().pattern = 0;
    int price = 0;
    require(session.RunArchitecture(eraser, price) && price <= 0 && session.Budget() == -price &&
            arch->GetFloor(eraser.front().x, eraser.front().y, 1).Pattern == 0,
            "the selected brush could not erase the floor with zero household cash");
    std::cout << "PASS compact catalog quote, rejected paid work, paid floor and zero-cash erasure\n";
    return 0;
}

static int retryableMapImports(App& app) {
    namespace fs=std::filesystem;
    namespace Raw=FSO::Content::TS1::RawIff;
    using FSO::Content::TS1::RawIffChunk;
    using FSO::Content::TS1::TS1FamilyImport;
    using FSO::Content::TS1::TS1FamFile;
    int x=0,y=0;
    for (int i=0;i<240 && !app.ScriptHousePos(9,x,y);++i) app.Frame({},0);
    require(app.ScriptHousePos(9,x,y),"import fixture needs the neighborhood map");
    const auto hood=fs::path(app.Front()->SaveRoot())/"UserData";
    const auto inbox=hood/"Import";
    const auto familyClaim=inbox/"RecoveryFixture.FAM.importing";
    const auto unfinished=inbox/"OngoingFixture.FAM.importing";
    const auto lotClaim=inbox/"RecoveryFixture.RDT.importing";
    fs::create_directories(inbox);
    require(!fs::exists(familyClaim) && !fs::exists(lotClaim) && !fs::exists(unfinished),
            "import fixture paths must belong to this run");
    struct Claims {
        std::array<fs::path,3> paths;
        ~Claims(){for(const auto& path:paths){std::error_code ec;fs::remove_all(path,ec);}}
    } cleanup{{familyClaim,unfinished,lotClaim}};
    fs::create_directories(familyClaim/".retry");
    fs::create_directories(lotClaim/".retry");
    fs::create_directories(unfinished);
    const auto familyPath=familyClaim/"RecoveryFixture.FAM";
    const auto lotPath=lotClaim/"RecoveryFixture.RDT";
    fs::copy_file(hood/"Tutorial.FAM",familyPath);
    fs::copy_file(familyPath,unfinished/"OngoingFixture.FAM");
    TS1FamFile family;
    require(TS1FamilyImport::Read(familyPath.string(),family),"fixture Tutorial.FAM must be a readable archive");
    std::vector<uint8_t> source;
    std::vector<RawIffChunk> chunks;
    const auto house=hood/"Houses/House09.iff";
    require(Raw::ReadFile(house.string(),source) && Raw::Parse(source,chunks),"fixture requires the existing House09");
    RawIffChunk metadata{"STR#",2000,0x10,"",Raw::MakeSTRFormat3({"Recovery fixture lot","Unchanged after declining.","999"})};
    if (auto* previous=Raw::Find(chunks,"STR#",2000)) *previous=std::move(metadata);
    else chunks.push_back(std::move(metadata));
    require(Raw::WriteFileAtomic(lotPath.string(),Raw::Build(chunks)),"write a real editor-lot format");

    front::NeighbourhoodScreen map(app.Front());
    map.Enter(front::Area::Neighbourhood);
    map.OpenImport();
    require(map.Dialog.Open && map.Dialog.Buttons.size()==3 &&
            map.Dialog.Message.find(original::UIString(family.Name))!=std::string::npos,
            "player import must offer the retryable family");
    AppInput decline;decline.Down=BTN_B;
    map.Dialog.Update(decline);
    require(map.Dialog.Open && map.Dialog.Message.find("Recovery fixture lot")!=std::string::npos,
            "player import must skip the unmarked family claim and offer the retryable editor lot");
    map.Dialog.Update(decline);
    require(!map.Dialog.Open && fs::exists(familyPath) && fs::exists(lotPath) &&
            fs::exists(unfinished/"OngoingFixture.FAM"),"declining must preserve all archive bytes");
    std::cout<<"PASS actual neighborhood family and editor-lot queue opens retryable claims and skips active ones\n";
    return 0;
}

static int compactMapToolbarTargets(App& app, const std::string& cacheDirectory) {
    int x=0, y=0;
    require(app.ScriptHousePos(9,x,y) && app.Front()->Model().Unleashed(),
            "toolbar fallback fixture needs a neighborhood with Rezone");
    require(!front::ResGraphics::Get().Open(cacheDirectory + "/missing-toolbar-art"),
            "toolbar fixture unexpectedly found UI artwork");
    front::NeighbourhoodScreen map(app.Front());
    map.Enter(front::Area::Neighbourhood);
    Canvas bottom(App::BOT_W,App::BOT_H);
    const auto frame = [&](int px, int py, bool release) {
        AppInput contact;
        contact.TouchX=px;
        contact.TouchY=py;
        contact.TouchDown=contact.Touching=!release;
        contact.TouchUp=release;
        map.Frame(contact,16,app.Top,bottom);
    };
    frame(293,28,false);
    frame(293,28,true);
    require(!map.Dialog.Open && map.Describe().find("mode 3") != std::string::npos,
            "Quit stole the touch on the visible top edge of Rezone");
    map.Enter(front::Area::Neighbourhood);
    frame(306,25,false);
    frame(306,28,true);
    require(!map.Dialog.Open && map.Describe().find("mode 0") != std::string::npos,
            "releasing over a neighboring toolbar button confirmed an old target");
    frame(306,27,false);
    frame(306,27,true);
    require(!map.Dialog.Open && map.Describe().find("mode 3") != std::string::npos,
            "toolbar margin did not choose the closest visible button");
    frame(306,28,false);
    frame(306,28,true);
    require(map.Describe().find("mode 0") != std::string::npos, "Rezone did not leave its tool mode");
    auto& lots = app.Front()->Model().Lots;
    auto lot = std::find_if(lots.begin(), lots.end(), [](const auto& record) { return record.House == 9; });
    require(lot != lots.end(), "toolbar fixture lost the residential lot");
    std::iter_swap(lot, std::prev(lots.end()));
    lots.back().X = 710;
    lots.back().Y = 86;
    lots.back().Thumb.Resize(40, 40);
    lots.back().Thumb.Clear(RGBA(255, 255, 255));
    map.SelectHouse(9);
    frame(288,40,false);
    frame(296,40,true);
    require(!map.Dialog.Open && app.Front()->RequestedLot < 0,
            "a lot click was confirmed through an overlapping toolbar button");
    frame(288,40,false);
    frame(288,40,true);
    require(map.Dialog.Open || app.Front()->RequestedLot == 9,
            "the uncovered part of the lot no longer activates");
    app.Front()->RequestedLot = -1;
    lots.erase(lots.begin(), std::prev(lots.end()));
    map.SelectHouse(9);
    frame(293,28,false);
    frame(293,28,true);
    frame(12,230,false);
    frame(18,220,true);
    require(map.Describe().find("mode 3") != std::string::npos,
            "an empty map gesture canceled the armed Rezone tool");
    frame(288,40,false);
    frame(288,40,true);
    require(map.Dialog.Open && app.Front()->RequestedLot < 0,
            "Rezone did not retain the selected tool after the empty map gesture");
    AppInput cancel;
    cancel.Down = BTN_B;
    map.Frame(cancel,16,app.Top,bottom);
    map.Frame(cancel,16,app.Top,bottom);
    require(!map.Dialog.Open && map.Describe().find("mode 0") != std::string::npos,
            "B did not cancel the armed tool explicitly");
    map.Enter(front::Area::Neighbourhood);
    frame(306,4,false);
    frame(306,4,true);
    require(map.Dialog.Open, "the visible Quit button lost its normal action");
    std::cout << "PASS compact toolbar visual hit, margin priority, cross-target release and Quit\n";
    return 0;
}

static int compactRezone(App& app) {
    front::FrontDialog choices;
    Canvas bottom(App::BOT_W, App::BOT_H);
    int result = -1, zone = -1;
    choices.ShowChoice("Lot zoning", "Current zone: residential", {"Residential", "Community"},
                       {"OK", "Cancel"}, [&](int response, int selection) {result = response; zone = selection;});
    choices.Draw(bottom);
    const auto row = choices.Choices.at(1).R;
    require(row.W > 0 && row.H > 0, "compact zoning choice was not drawn");
    AppInput tap;
    tap.TouchX = row.X + row.W / 2;
    tap.TouchY = row.Y + row.H / 2;
    tap.TouchDown = tap.Touching = true;
    choices.Update(tap);
    tap.TouchDown = tap.Touching = false;
    tap.TouchUp = true;
    choices.Update(tap);
    AppInput accept;
    accept.Down = BTN_A;
    choices.Update(accept);
    require(result == 0 && zone == 1, "compact choice did not deliver the touched zone");

    int lotX = 0, lotY = 0, x = 0, y = 0;
    require(app.ScriptHousePos(9, lotX, lotY), "fixture needs a residential map lot");
    frame16(app);
    require(app.Front()->Model().Unleashed() && app.ScriptButtonPos("rezone", x, y),
            "compact Unleashed map omitted the Rezone tool");
    const auto* record = app.Front()->Model().Lot(9);
    require(record && record->Exists, "fixture map lot unavailable");
    const auto family = record->Family;
    const auto community = record->Community;
    touch16(app, x, y);
    touch16(app, lotX, lotY);
    if (!app.DrawnFrame().modal) touch16(app, lotX, lotY);
    require(app.DrawnFrame().modal && app.ScriptButtonPos("dlg1", x, y),
            "touching the lot did not open the zone selection and Cancel");
    button16(app, BTN_B);
    record = app.Front()->Model().Lot(9);
    require(!app.DrawnFrame().modal && !app.Session() && record &&
            record->Family == family && record->Community == community,
            "canceling zone selection changed the lot or started a session");
    std::cout << "PASS compact zoning uses the shared map transaction and preserves the lot on Cancel\n";
    return 0;
}

static int desktopVisibleQueue(App& app, LotSession& session, bool portable) {
    using FSO::SimAntics::Engine::VMQueuedAction;
    app.Speed = 0;
    CheatState::Get().Sweep = false;
    require(session.Family.size() >= 2, "queue fixture needs two selectable actors");
    auto* first = session.Family[0];
    auto* second = session.Family[1];
    for (auto* actor : {first, second}) {
        require(actor && actor->Thread && actor->ObjectID != 0, "queue fixture needs a live thread");
        auto& thread = *actor->Thread;
        thread.Queue.clear();
        thread.ActiveQueueBlock = 0;
        for (uint16_t uid : {uint16_t(201), uint16_t(202)}) {
            auto action = std::make_shared<VMQueuedAction>();
            action->UID = uid;
            action->Name = "Visible action " + std::to_string(uid);
            action->IconOwner(actor);
            thread.Queue.push_back(std::move(action));
        }
    }
    session.Select(0);
    frame16(app);
    int x = 0, y = 0;
    require(app.ScriptButtonPos("queue1", x, y), "waiting action has no visible desktop target");
    session.Select(1);
    app.Lot()->Live->Tap("queue1"); // The hits still describe the first actor.
    require(first->Thread->Queue.size() == 2 && second->Thread->Queue.size() == 2,
            "a stale queue hit canceled the other actor's action with the same UID");

    frame16(app);
    require(app.ScriptButtonPos("queue1", x, y), "repainting the second actor lost their waiting action");
    click16(app, x, y);
    require(second->Thread->Queue.size() == 1 && second->Thread->Queue.front()->UID == 201 &&
            first->Thread->Queue.size() == 2, "desktop queue click did not cancel the displayed actor's waiting action");
    session.Select(0);
    frame16(app);
    require(!portable || !app.AllowsPortableWorldTouch(50,50),
            "a visible queue tile must prevent a touch starting a world gesture");
    for (const auto mode : {LotScreen::Mode::Buy, LotScreen::Mode::Build}) {
        app.Lot()->SetMode(mode);
        frame16(app);
        require(!portable || app.AllowsPortableWorldTouch(50,50),
                "the invisible queue must not block portable world capture while editing");
        AppInput pan;
        pan.DesktopPointer=true;
        pan.MouseRightDown=pan.MouseRightHeld=true;
        pan.TouchX=50;
        pan.TouchY=50;
        frame16(app,pan);
        const auto scroll=session.PlayerScrollRevision;
        pan.MouseRightDown=false;
        pan.TouchX=90;
        frame16(app,pan);
        require(session.PlayerScrollRevision>scroll, "the invisible queue must not block the desktop camera");
        pan.MouseRightHeld=false;
        pan.MouseRightUp=true;
        frame16(app,pan);
    }
    app.Lot()->SetMode(LotScreen::Mode::Live);
    frame16(app);
    if (portable) {
        require(app.ScriptButtonPos("queue1",x,y), "portable waiting action is visible");
        AppInput tap;
        tap.DesktopPointer=true;
        tap.TouchX=x;
        tap.TouchY=y;
        tap.QueueTouchCancel=app.PortableQueueTouchTarget(x,y);
        require(tap.QueueTouchCancel.has_value(), "portable release has a captured action");
        auto replacement=std::make_shared<VMQueuedAction>(*first->Thread->Queue.back());
        first->Thread->Queue.back()=replacement;
        frame16(app,tap);
        require(first->Thread->Queue.size()==2 && first->Thread->Queue.back()==replacement,
                "queued release canceled a replacement action with the same UID");
        tap.QueueTouchCancel=app.PortableQueueTouchTarget(x,y);
        require(tap.QueueTouchCancel.has_value(), "portable tap can capture the replacement after a new press");
        frame16(app,tap);
        require(first->Thread->Queue.size()==1 && first->Thread->Queue.front()->UID==201,
                "release of the same waiting action must cancel it");
        require(app.ScriptButtonPos("queue0",x,y), "portable active action is visible");
        tap.TouchX=x;
        tap.TouchY=y;
        tap.QueueTouchCancel=app.PortableQueueTouchTarget(x,y);
        require(tap.QueueTouchCancel.has_value(), "portable tap can capture the active action");
        frame16(app,tap);
        const auto canceled=app.PortableQueueTouchTarget(x,y);
        require(first->Thread->Queue.front()->Cancelled && canceled && canceled->Action.expired(),
                "tap cancels an active action and no longer arms the canceled tile");
    }
    std::cout << "PASS visible queue dispatch, stale and recycled actions, and the camera in Buy/Build\n";
    return 0;
}

static int compactParity(App& app, LotSession& session) {
    using namespace FSO::SimAntics::Engine;
    app.Speed = 0;
    frame16(app);
    require(!session.VM()->HasTS1Tutorial() && app.Lot()->CompactLivePanelOpen(),
            "the residential fixture should start in ordinary Live mode with details open");
    int liveX = 0, liveY = 0;
    require(app.ScriptButtonPos("mode_live", liveX, liveY), "Live mode icon is missing");
    int needX = 0, needY = 0;
    require(app.ScriptButtonPos("compact_detail_need_0", needX, needY), "a visible need must offer its help");
    int chairX = 0, chairY = 0;
    require(app.Lot()->ScriptObjectPos("chair", chairX, chairY, nullptr) &&
            app.Lot()->ViewToTop(chairX, chairY, app.Lot()->CursorX, app.Lot()->CursorY),
            "compact button fixture needs an actionable chair under the cursor");
    touch16(app, needX, needY);
    AppInput dismiss;
    dismiss.Down = dismiss.Held = BTN_A | BTN_B;
    frame16(app, dismiss);
    require(app.Lot()->CompactWorldPointerOwned() && !app.Lot()->Pie.IsOpen,
            "dismissing compact help must not give the same packet's A press to the world");
    frame16(app);
    button16(app, BTN_A);
    require(app.Lot()->Pie.IsOpen, "a fresh A press must open the world menu after dismissing help");
    button16(app, BTN_B);
    require(app.ScriptButtonPos("compact_detail_need_0", needX, needY), "need help must remain available");
    touch16(app, needX, needY);
    require(!app.Lot()->CompactWorldPointerOwned(), "the visible help should own compact input");
    touch16(app, liveX, liveY);
    require(!app.Lot()->CompactLivePanelOpen() && app.Lot()->CurrentMode == LotScreen::Mode::Live,
            "tapping Live again must collapse its details without leaving Live mode");
    require(app.Lot()->CompactWorldPointerOwned(), "invisible need help still blocked the compact world");
    touch16(app, liveX, liveY);
    require(app.Lot()->CompactLivePanelOpen() && app.Lot()->CompactWorldPointerOwned(),
            "reopening Live did not restore the panel with help dismissed");
    require(app.Lot()->Live->Tap("tab_interest"), "interests must be available for the selected Sim");
    frame16(app);
    const auto topic = std::find_if(app.Lot()->Hits.begin(), app.Lot()->Hits.end(), [](const auto& hit) {
        return hit.Id.rfind("interest_topic_", 0) == 0;
    });
    require(topic != app.Lot()->Hits.end(), "the selected Sim must have a visible interest");
    touch16(app, topic->R.X + topic->R.W/2, topic->R.Y + topic->R.H/2);
    require(!app.Lot()->CompactWorldPointerOwned(), "a visible interest topic should own compact input");
    touch16(app, liveX, liveY);
    require(app.Lot()->CompactWorldPointerOwned(), "invisible interest text still blocked the compact world");
    touch16(app, liveX, liveY);
    app.Lot()->Live->Tap("tab_mood");
    if (app.Lot()->Live->Expanded) app.Lot()->Live->Tap("tab_mood");
    frame16(app);
    auto& settings = app.Front()->Settings();
    require(settings.AutonomyLevel == 0 && settings.FreeWill && session.VM()->FreeWillEnabled,
            "the explicit Free Will setting lost to the legacy numeric field on entry");
    auto& options = front::GameOptions::Get();
    require(options.Tap("gopt_freewill", session.World(), session.FreeWillOption()) && !session.VM()->FreeWillEnabled,
            "turning Free Will off did not reach the VM");
    require(options.Tap("gopt_freewill", session.World(), session.FreeWillOption()) &&
            session.VM()->FreeWillEnabled && settings.AutonomyLevel == 0,
            "turning Free Will on did not reach the VM or rewrote the legacy field");
    const auto home = session.HouseNumber;
    auto& zoning = FSO::Content::Content::Get()->Neighborhood->ZoningDictionary;
    const auto currentGlobal = session.VM()->GetGlobalValue(30);
    const auto checkFreeWill = [&](int16_t house, int16_t zone, bool available) {
        const auto it = zoning.find(house);
        const std::optional<int16_t> old = it == zoning.end() ? std::nullopt : std::optional<int16_t>(it->second);
        zoning[house] = zone;
        session.HouseNumber = house;
        const auto capability = session.FreeWillOption();
        require(capability.has_value() == available, "compact Free Will does not match lot zoning");
        if (!available) {
            require(!options.Tap("gopt_freewill", session.World(), capability) && settings.FreeWill &&
                    session.VM()->FreeWillEnabled && session.VM()->GetGlobalValue(30) == currentGlobal,
                    "Free Will touched the preference or VM in a locked public lot");
        }
        if (old) zoning[house] = *old;
        else zoning.erase(house);
    };
    checkFreeWill(21, 1, false);
    checkFreeWill(86, 1, false);
    checkFreeWill(94, 1, false);
    checkFreeWill(5, 0, true);
    checkFreeWill(61, 1, true);
    checkFreeWill(46, 1, true);
    checkFreeWill(94, 0, true);
    session.HouseNumber = home;

    auto* person = session.SelectedSim();
    require(person && person->Thread, "queue fixture needs a selected resident");
    auto& thread = *person->Thread;
    thread.Queue.clear();
    thread.ActiveQueueBlock = 0;
    for (uint16_t i = 0; i < 9; ++i) {
        auto action = std::make_shared<VMQueuedAction>();
        action->UID = 200 + i;
        action->Name="Independent action "+std::to_string(i);
        action->IconOwner(person);
        thread.Queue.push_back(std::move(action));
    }
    frame16(app);
    int x = 0, y = 0;
    require(app.ScriptButtonPos("queue8", x, y), "the ninth queue item had no compact hit target");
    const auto queueLabel=[&] {
        return std::vector<uint32_t>(app.Top.Px.begin()+size_t(41)*app.Top.Width,
                                     app.Top.Px.begin()+size_t(55)*app.Top.Width);
    };
    const auto beforeInspection=queueLabel();
    touch16(app,x,y);
    require(thread.Queue.size()==9 && queueLabel()!=beforeInspection,
            "the last compact queue item must show its name without cancelling");
    require(app.ScriptButtonPos("queue7", x, y), "other action with the same icon should be inspectable");
    const auto afterFirst=queueLabel();
    touch16(app,x,y);
    require(thread.Queue.size()==9 && queueLabel()!=afterFirst,"inspection of distinct action with the same icon");
    require(app.ScriptButtonPos("queue8",x,y),"last action is still available before confirmation");
    touch16(app,x,y);
    require(thread.Queue.size()==9,"changing the inspected action cancelled the previous one");
    touch16(app,x,y);
    require(thread.Queue.size() == 8 && thread.Queue.back()->UID == 207,
            "confirming the last compact queue item removed the wrong action");
    thread.Queue.clear();
    thread.ActiveQueueBlock = -1;

    PendingDialog notice;
    notice.Title = "Compact paging fixture";
    notice.Block = true;
    notice.HasYes = true;
    for (int i = 0; i < 8; ++i) notice.Message += "This is on the first page.\n";
    for (int i = 0; i < 4; ++i) notice.Message += "The remainder is on the next page.\n";
    session.Dialogs.push_back(std::move(notice));
    frame16(app);
    const auto first = app.Top.Px;
    button16(app, BTN_DOWN);
    require(app.DrawnFrame().modal && session.Dialogs.size() == 1 && app.Top.Px != first,
            "paging the compact notice did not show the remainder or answered the dialog");
    button16(app, BTN_A);
    require(session.Dialogs.empty(), "the paged notice could not be answered");

    button16(app, BTN_START);
    require(app.ScriptButtonPos("roof", x, y), "compact camera options have no Roof control");
    touch16(app, x, y);
    require(session.RoofView() && session.World()->DesktopCameraConstrained,
            "compact controls did not show the roof or constrain the camera");
    const auto rotation = session.World()->State.Rotation();
    require(app.ScriptButtonPos("opt_rotl", x, y), "compact camera options omitted rotation");
    touch16(app, x, y);
    require(session.World()->State.Rotation() != rotation, "compact camera options did not rotate");

    session.MarkLotSaved();
    require(!session.HasUnsavedHomeChanges() && app.ScriptButtonPos("gopt_quit", x, y),
            "fixture needs a clean home and a Quit control");
    touch16(app, x, y);
    require(app.DrawnFrame().modal && app.ScriptButtonPos("dlg1", x, y) &&
            !app.ScriptButtonPos("dlg2", x, y), "clean compact home offered the extra save choice");
    button16(app, BTN_B);
    require(app.Session() == &session && !app.DrawnFrame().modal && !app.QuitRequested,
            "canceling the compact quit did not restore the home");
    std::cout << "PASS compact autonomy, full player queue, dialog paging, roof/camera and clean-home quit\n";
    return 0;
}

static constexpr int fixtureBudget = 4321;

static int compactSave(App& app, LotSession& session) {
    app.Speed = 0;
    require(session.CanEnterLive() && !session.Family.empty(), "save fixture needs an occupied home");
    session.SetBudget(fixtureBudget);
    session.MarkLotEdited();
    auto& settings = app.Front()->Settings();
    settings.ExportHTML = false;
    button16(app, BTN_START);
    int x = 0, y = 0;
    require(app.ScriptButtonPos("gopt_play", x, y), "compact Play Options missing");
    touch16(app, x, y);
    require(app.ScriptButtonPos("gopt_html", x, y), "compact HTML export option missing");
    touch16(app, x, y);
    require(settings.ExportHTML, "compact HTML export option did not apply");
    require(app.ScriptButtonPos("gopt_save", x, y), "compact Save control missing");
    touch16(app, x, y);
    frame16(app);
    require(app.Session() == &session && !session.HasUnsavedHomeChanges() &&
            app.Log.find("saved house and neighbourhood") != std::string::npos,
            "player save did not durably complete");
    require(app.Log.find("[save] exported family HTML") != std::string::npos,
            "player save did not export the requested HTML report");
    std::cout << "PASS compact player save and HTML export budget=" << session.Budget()
              << " residents=" << session.Family.size() << '\n';
    return 0;
}

static int desktopReopen(LotSession& session) {
    require(session.CanEnterLive() && !session.Family.empty() && session.Budget() == fixtureBudget,
            "PC did not reopen the occupied house and budget saved by the compact frontend");
    std::cout << "PASS PC reopened the compact save budget=" << session.Budget()
              << " residents=" << session.Family.size() << '\n';
    return 0;
}

static int looseDownloadRoundTrip(App& app, LotSession& lot, const std::string& mode) {
    using namespace FSO::SimAntics;
    using namespace FSO::SimAntics::Model;
    using namespace FSO::LotView::Model;
    constexpr uint32_t guid = 0xeebca031;
    app.Speed = 0;
    // The real UI loads the catalog lazily when the player opens Buy.
    app.Lot()->SetMode(LotScreen::Mode::Buy);
    auto* provider = FSO::Content::Content::Get()->WorldObjects.get();
    const auto* item = UICatalog::Get().ByGUID(guid);
    const auto* definition = provider->Get(guid, true);
    const auto presentInLot = [&] {
        return std::any_of(lot.VM()->Entities.begin(), lot.VM()->Entities.end(), [](const auto* object) {
            return object && !object->Dead && !object->GhostImage && object->Object && object->Object->OBJ &&
                object->Object->OBJ->GUID == guid && object->Position() != LotTilePos::OUT_OF_WORLD;
        });
    };
    if (mode == "desktop-download-absent") {
        require(!item && !definition && !presentInLot(), "fixture GUID already exists without the loose IFF");
        std::cout << "PASS loose download GUID absent from clean catalog and lot\n";
        return 0;
    }
    require(item && item->Price == 51 && definition && item->FarIndex == -1,
            "nested IFF did not reach the same catalog and object provider");
    const auto& entry = provider->Entries.at(guid);
    require(entry.Source == FSO::Content::GameObjectSource::Standalone &&
            entry.FileName.find("Downloads/Fixture/Deep/Unique.IFF") != std::string::npos,
            "object was not loaded from the loose download fixture");
    if (mode == "desktop-download-reopen") {
        require(presentInLot(), "PC did not restore the actual loose GUID from the saved house");
        std::cout << "PASS PC reopened loose download GUID " << guid << " from saved House 69\n";
        return 0;
    }
    require(!presentInLot(), "compact save profile is not pristine");
    auto* group = lot.Context()->CreateObjectInstance(guid, LotTilePos::OUT_OF_WORLD, Direction::NORTH, true);
    require(group && group->BaseObject(), "lot could not create the loose object");
    const auto placement = VMPlacementFlags::OnTerrain | VMPlacementFlags::OnFloor;
    group->BaseObject()->SetValue(VMStackObjectVariable::PlacementFlags, int16_t(placement));
    auto* architecture = lot.Context()->Architecture();
    for (int y = 2; y < architecture->Height - 2 && !presentInLot(); ++y) {
        for (int x = 2; x < architecture->Width - 2 && !presentInLot(); ++x)
            group->ChangePosition(LotTilePos::FromBigTile(int16_t(x), int16_t(y), 1), Direction::NORTH, lot.Context());
    }
    require(presentInLot(), "fixture found no legal tile for the downloaded object");
    lot.MarkLotEdited();
    button16(app, BTN_START);
    int x = 0, y = 0;
    require(app.ScriptButtonPos("gopt_save", x, y), "compact Save control missing");
    touch16(app, x, y);
    frame16(app);
    require(app.Session() == &lot && !lot.HasUnsavedHomeChanges() &&
            app.Log.find("saved house and neighbourhood") != std::string::npos,
            "compact save did not durably commit the lot");
    std::cout << "PASS compact saved loose download GUID " << guid << " to House 69\n";
    return 0;
}

static int wardrobe(App& app, LotSession& lot) {
    using FSO::SimAntics::Engine::Utils::VMTS1Outfits;
    using FSO::SimAntics::Engine::VMSuitProvider;
    using FSO::SimAntics::Primitives::VMDialogResult;
    using FSO::SimAntics::Primitives::VMDialogType;
    app.Speed = 0;
    const auto adult = std::find_if(lot.Family.begin(), lot.Family.end(), [](auto* sim) {
        return sim && !sim->IsPet() && VMTS1Outfits::CountSuits(sim, 0) > 9;
    });
    require(adult != lot.Family.end(), "Wardrobe fixture needs an adult with multiple pages");
    auto* sim = *adult;
    const int count = VMTS1Outfits::CountSuits(sim, 0);
    const auto open = [&](int16_t outfitType = 0) {
        auto answer = std::make_shared<VMDialogResult>();
        answer->Type = VMDialogType::TS1Clothes;
        sim->Thread->BlockingState = answer;
        PendingDialog prompt;
        prompt.Type = 6;
        prompt.Title = "Clothing";
        prompt.Block = true;
        prompt.CallerID = prompt.AvatarID = sim->ObjectID;
        prompt.OutfitType = outfitType;
        lot.Dialogs.push_back(prompt);
        frame16(app);
        require(app.DrawnFrame().modal && lot.Dialogs.size() == 1, "Wardrobe was not drawn");
        return answer;
    };
    const auto original = VMSuitProvider::BodyStringsOf(sim);
    const int start = std::clamp(int(VMTS1Outfits::GetSuitIndex(sim, 0)), 0, count - 1);
    Canvas emptyPanel;
    if (!app.IsDesktop()) {
        const auto empty = open(99);
        button16(app, BTN_A);
        require(!empty->Responded, "An empty wardrobe accepted a selection");
        emptyPanel = app.Top;
        button16(app, BTN_B);
        require(empty->Responded && empty->ResponseCode == 0, "Empty wardrobe could not be dismissed");
    }
    auto answer = open();
    if (!app.IsDesktop()) {
        // The fallback swatch ends at y=182. Below it the two dialogs differ
        // only where the isolated 3D preview renders the lower body.
        int modelPixels = 0;
        for (int y = 183; y < 210; ++y)
            for (int x = 22; x < 166; ++x) {
                const auto i = size_t(y) * app.Top.Width + x;
                modelPixels += app.Top.Px[i] != emptyPanel.Px[i];
            }
        require(modelPixels > 24 && modelPixels < 144 * 27, "The isolated 3D pose did not appear below the fallback swatch");
        std::cout << "WARDROBE_3D lower_pose_pixels=" << modelPixels << '\n';
    }
    int selection = start;
    auto preview = app.Top.Px;
    for (int i = 0; i < 9; ++i) {
        button16(app, BTN_RIGHT);
        selection = (selection + 1) % count;
    }
    require(!answer->Responded && lot.Dialogs.size() == 1, "Directional selection accepted the outfit");
    require(VMSuitProvider::BodyStringsOf(sim) == original, "Wardrobe preview dressed the live Sim");
    require(preview != app.Top.Px, "Selecting an outfit did not redraw the preview");
    button16(app, BTN_A);
    require(lot.Dialogs.empty() && answer->Responded && answer->ResponseCode == 1 &&
            answer->ResponseText == std::to_string(selection), "A did not confirm the previewed outfit");

    const int purchased = (selection + 1) % count;
    require(VMTS1Outfits::SetSuit(sim, 0, purchased) != -2 &&
            VMTS1Outfits::GetSuitIndex(sim, 0) == purchased, "Could not set another outfit between dialog openings");
    const auto purchasedBody = VMSuitProvider::BodyStringsOf(sim);
    answer = open();
    button16(app, BTN_A);
    require(answer->Responded && answer->ResponseText == std::to_string(purchased),
            "Reopened wardrobe did not select the new outfit");

    answer = open();
    button16(app, BTN_RIGHT);
    button16(app, BTN_B);
    require(answer->Responded && answer->ResponseCode == 0 && answer->ResponseText == "-1" &&
            VMSuitProvider::BodyStringsOf(sim) == purchasedBody, "Cancel modified the outfit");
    if (!app.IsDesktop()) {
        answer = open();
        const int pageStart = purchased / 8 * 8;
        const int slot = purchased % 8 == 0 ? 1 : 0;
        require(pageStart + slot < count, "Fixture needs another outfit on the selected page");
        AppInput interrupted;
        interrupted.TouchX = 48 + slot * 66;
        interrupted.TouchY = 55;
        interrupted.TouchDown = interrupted.Touching = true;
        frame16(app, interrupted);
        interrupted.TouchDown = interrupted.Touching = false;
        interrupted.PointerCancelled = true;
        frame16(app, interrupted);
        interrupted.PointerCancelled = false;
        interrupted.TouchUp = true;
        frame16(app, interrupted);
        require(!answer->Responded, "Interrupted touch committed an outfit");
        touch16(app, 48 + slot * 66, 55);
        require(!answer->Responded && lot.Dialogs.size() == 1 &&
                VMSuitProvider::BodyStringsOf(sim) == purchasedBody, "Touch selected and confirmed at once");
        int x = 0, y = 0;
        require(app.ScriptButtonPos("simdlg0", x, y), "Compact OK button missing");
        touch16(app, x, y);
        require(answer->Responded && answer->ResponseCode == 1 &&
                answer->ResponseText == std::to_string(pageStart + slot), "Touch OK did not confirm the selected tile");
    }
    answer = open();
    button16(app, BTN_RIGHT);
    AppInput cancelAndConfirm;
    cancelAndConfirm.DesktopPointer = app.IsDesktop();
    require(app.ScriptButtonPos("simdlg1", cancelAndConfirm.TouchX, cancelAndConfirm.TouchY),
            "Wardrobe Cancel button missing");
    cancelAndConfirm.Touching = cancelAndConfirm.TouchDown = true;
    frame16(app, cancelAndConfirm);
    require(!answer->Responded, "Pressing Wardrobe Cancel answered early");
    cancelAndConfirm.Touching = cancelAndConfirm.TouchDown = false;
    cancelAndConfirm.TouchUp = true;
    cancelAndConfirm.Down = BTN_A;
    frame16(app, cancelAndConfirm);
    require(answer->Responded && answer->ResponseCode == 1 &&
            answer->ResponseText == std::to_string((purchased + 1) % count),
            "Confirm must take precedence over a simultaneous release on Wardrobe Cancel");

    using FSO::Files::Formats::IFF::Chunks::STR;
    auto* appearance = sim->Object->Resource->Get<STR>(sim->Object->OBJ->BodyStringID);
    require(appearance, "Wardrobe fixture needs a saved head descriptor");
    const auto head = appearance->GetString(2);
    appearance->SetString(2, "m21_missing_custom_mesh,HEAD-HEAD=m21_missing_face.bmp");
    answer = open();
    button16(app, BTN_RIGHT);
    button16(app, BTN_A);
    require(!answer->Responded && lot.Dialogs.size() == 1,
            "An outfit without the Sim's valid preview must remain unconfirmed");
    button16(app, BTN_B);
    appearance->SetString(2, head);
    require(answer->Responded && answer->ResponseCode == 0 && answer->ResponseText == "-1",
            "Cancel must still answer a wardrobe with a missing head resource");
    std::cout << "PASS wardrobe layout=" << (app.IsDesktop() ? "desktop" : "compact")
              << " choices=" << count << " directional=" << selection << " reopened=" << purchased << '\n';
    return 0;
}

static int buildRepeat(App& app, LotSession& session) {
    using Tool = UIBuildMode::Tool;
    using FSO::SimAntics::Model::VMPlacementError;
    auto& holder = *app.Lot()->Holder;
    auto& build = *app.Lot()->Build;
    auto* architecture = session.Context()->Architecture();
    app.Lot()->SetMode(LotScreen::Mode::Build);
    const auto moveToFreeTile = [&](int fromX, int fromY) {
        for (int y = fromY; y < architecture->Height - 1; ++y) {
            for (int x = fromX; x < architecture->Width - 1; ++x) {
                holder.MoveSelected(st::Vector2(float(x), float(y)), 1);
                if (holder.Holding->CanPlace == VMPlacementError::Success) return true;
            }
        }
        return false;
    };
    for (const auto tool : {Tool::Door, Tool::Window, Tool::Fireplace}) {
        build.SetTool(tool);
        session.SetBudget(50000);
        int choice = -1;
        for (size_t i = 0; i < build.Current.size(); ++i) {
            if (build.Current[i]->Price > 0 && build.Select(int(i)) && holder.Holding &&
                moveToFreeTile(1, 1)) {
                choice = int(i);
                break;
            }
        }
        require(choice >= 0, "Fixture lot has no valid placement for this Build tool");
        const auto guid = holder.Holding->GUID;
        const auto price = holder.Holding->Price;
        holder.MoveSelected(st::Vector2(-1.f, -1.f), 1);
        require(!holder.PutDown(false) && holder.Holding && session.Budget() == 50000,
                "An invalid placement caused a charge or changed the preview");
        require(moveToFreeTile(1, 1) && holder.PutDown(false), "Valid Build placement failed");
        require(holder.Holding && holder.Holding->GUID == guid && session.Budget() == 50000 - price,
                "Valid Build purchase did not charge once and rearm the same item");
        session.SetBudget(price);
        require(moveToFreeTile(1, 1) && holder.PutDown(false), "Build could not spend the remaining balance");
        require(!holder.Holding && session.Budget() == 0,
                "Build rearmed an unaffordable copy or charged the wrong amount");
        std::cout << "BUILD_REPEAT layout=" << (app.IsDesktop() ? "desktop" : "compact")
                  << " tool=" << int(tool) << " guid=" << guid << " price=" << price << '\n';
    }
    std::cout << "PASS repeated door, window and fireplace placement with correct charges\n";
    return 0;
}

static int casDefault(bool desktop, const std::string& data, const std::string& save) {
    using namespace simapp::cas;
    CASScreen::Config settings;
    settings.DataRoot = data;
    settings.UserDataDir = save + "/UserData";
    settings.Desktop = desktop;
    CASScreen screen(settings);
    require(screen.Ready(), "CAS is not ready");
    screen.TextInput = [](const CASTextRequest&, std::string& value) { value = "Pat"; return true; };
    const auto press = [&](uint32_t button) { AppInput in; in.Down = button; screen.Update(in, 16); };
    if (desktop && screen.WantsTextInput()) {
        AppInput leaveName;
        leaveName.TextCancel = true;
        screen.Update(leaveName, 16);
    }
    const auto unnamed = screen.Describe();
    for (auto button : {BTN_X, BTN_A}) {
        press(button);
        require(screen.Describe() == unnamed, "an unnamed family must stay on the family page");
    }
    press(BTN_SELECT);
    if (desktop) {
        AppInput surname;
        surname.TextEvents.push_back({AppInput::TextEvent::Type::Insert, "Parity"});
        surname.TextEvents.push_back({AppInput::TextEvent::Type::Accept, {}});
        screen.Update(surname, 16);
    }
    require(screen.Describe() != unnamed, "the family surname must be confirmed before Add");
    press(BTN_X);
    if (desktop) {
        require(screen.WantsTextInput(), "First name field did not open in CAS");
        AppInput input;
        input.TextEvents.push_back({AppInput::TextEvent::Type::Insert, "Pat"});
        input.TextEvents.push_back({AppInput::TextEvent::Type::Accept, {}});
        screen.Update(input, 16);
    } else press(BTN_SELECT);
    const auto pointsLeft=[&]{
        const auto description=screen.Describe();
        const auto marker=description.rfind("points left ");
        require(marker!=std::string::npos,"must be editing a Sim");
        return std::stoi(description.substr(marker+12));
    };
    int x=0,y=0;
    require(screen.ScriptButtonPos("led0_9",x,y),"ninth trait LED must be reachable");
    const int before=pointsLeft();
    for (int gesture = 0; gesture < 4; ++gesture) {
        AppInput pointer;
        pointer.DesktopPointer=desktop;
        pointer.TouchX=x;pointer.TouchY=y;pointer.Touching=pointer.TouchDown=true;
        screen.Update(pointer,16);
        require(pointsLeft()==before,"Pressing an LED must not yet consume personality points");
        pointer.TouchDown=false;
        for (int led : {8, 7, 8, 9}) {
            require(screen.ScriptButtonPos("led0_"+std::to_string(led),pointer.TouchX,pointer.TouchY),"Trait LED coverage");
            screen.Update(pointer,16);
            require(pointsLeft()==before,"Motion across personality LEDs must not consume points");
        }
        if (gesture == 0) {
            pointer.TouchX = pointer.TouchY = 1;
        } else if (gesture == 1) {
            require(screen.ScriptButtonPos("led1_9",pointer.TouchX,pointer.TouchY),"Second trait row must be reachable");
        } else if (gesture == 2) {
            AppInput lost;
            lost.DesktopPointer = desktop;
            lost.PointerCancelled = lost.TouchUp = true;
            lost.TouchX = lost.TouchY = -1;
            screen.Update(lost,16);
        }
        pointer.Touching=false;pointer.TouchUp=true;
        screen.Update(pointer,16);
        require(pointsLeft()==before-(gesture==3),"Only release on the original row may spend one point");
    }
    press(BTN_RIGHT);
    require(pointsLeft()==before-2,"Controller should increase the selected trait once");
    press(BTN_LEFT);
    require(pointsLeft()==before-1,"Controller should refund one point from the selected trait");
    const auto currentSign = [&] {
        const auto description = screen.Describe();
        const auto marker = description.rfind(" sign ");
        require(marker != std::string::npos, "CAS sign is missing from the draft");
        return std::stoi(description.substr(marker + 6));
    };
    const auto tapSign = [&](const char* control) {
        AppInput pointer;
        require(screen.ScriptButtonPos(control, pointer.TouchX, pointer.TouchY), "Sign control is missing");
        pointer.DesktopPointer = desktop;
        pointer.TouchDown = pointer.Touching = true;
        screen.Update(pointer, 16);
        pointer.TouchDown = pointer.Touching = false;
        pointer.TouchUp = true;
        screen.Update(pointer, 16);
    };
    const int originalSign = currentSign();
    require(originalSign >= 0, "A nonempty personality must have a sign");
    for (int offset = 1; offset <= ZodiacCount; ++offset) {
        tapSign("signnext");
        require(currentSign() == (originalSign + offset) % ZodiacCount && pointsLeft() == 0,
                "Next sign must apply its complete preset, including wraparound");
    }
    tapSign("signprev");
    const int finalSign = (originalSign + ZodiacCount - 1) % ZodiacCount;
    require(currentSign() == finalSign, "Previous sign must apply its preset");
    press(BTN_A);
    if (screen.Family().Members.empty()) press(BTN_A);
    if (screen.Family().Members.empty()) std::cerr << screen.Describe() << screen.Log;
    require(screen.Family().Members.size() == 1, "CAS did not confirm the draft Sim");
    const auto& adult = screen.Family().Members.front();
    require(adult.Age == CASAge::Adult && adult.Gender == CASGender::Male,
            "The initial CAS draft was not a male adult");
    require(adult.PersonData(1)[70] == finalSign + 1, "A confirmed preset must persist its sign");
    CASSimPreview preview;
    preview.SetOriginalBodyPreview(true);
    preview.Set(adult);
    require(preview.Valid() && preview.OriginalIdleError().empty(), "CAS authored preview failed to initialize");
    Canvas pixels(100,220);
    const auto pose = [&] {
        pixels.Clear(RGBA(255,0,255));
        preview.DrawOriginalBody(pixels, Rect(0,0,pixels.Width,pixels.Height), 0, true);
        return pixels.Px;
    };
    bool animatedBetweenTicks = false;
    for (int sample = 0; sample < 10 && !animatedBetweenTicks; ++sample) {
        preview.Update(sample == 0 ? 42 : 21);
        const auto previous = pose();
        preview.Update(21);
        require(preview.OriginalIdleError().empty(), "CAS preview fell back during the animation test");
        animatedBetweenTicks = pose() != previous;
    }
    require(animatedBetweenTicks, "CAS preview must show motion between interpreter ticks at a fixed camera angle");
    std::cout << "PASS CAS signs, save data, preview interpolation and personality gestures layout=" << (desktop ? "desktop" : "compact") << '\n';
    return 0;
}

static int casModalCapture(bool desktop, const std::string& data, const std::string& save) {
    using namespace simapp::cas;
    CASScreen::Config config;
    config.DataRoot = data;
    config.UserDataDir = save + "/UserData";
    config.Desktop = desktop;
    CASScreen screen(config);
    require(screen.Ready(), "CAS capture fixture is not ready");
    screen.TextInput = [](const CASTextRequest&, std::string& name) {
        name = "Avery";
        return true;
    };
    Canvas top(desktop ? 800 : 400, desktop ? 600 : 240), bottom(320, 240);
    const auto frame = [&](AppInput input = {}) {
        input.DesktopPointer = desktop;
        screen.Update(input, 0);
        screen.Draw(top, desktop ? top : bottom);
    };
    const auto press = [&](uint32_t key) { AppInput input; input.Down = key; frame(input); };
    const auto enter = [&] {
        if (!desktop) {
            press(BTN_SELECT);
            return;
        }
        require(screen.WantsTextInput(), "The desktop CAS field did not open");
        AppInput input;
        input.TextEvents = {{AppInput::TextEvent::Type::Insert, "Avery"}, {AppInput::TextEvent::Type::Accept, {}}};
        frame(input);
    };
    frame();
    enter();
    press(BTN_X);
    enter();
    press(BTN_A);
    AppInput heldResponse;
    require(screen.ScriptButtonPos("dlg0", heldResponse.TouchX, heldResponse.TouchY),
            "The unused points warning did not open");
    heldResponse.TouchDown = heldResponse.Touching = true;
    frame(heldResponse);
    heldResponse.TouchDown = false;
    heldResponse.Down = BTN_B;
    frame(heldResponse);
    heldResponse.Down = 0;
    frame(heldResponse);
    heldResponse.Down = BTN_A;
    frame(heldResponse);
    heldResponse.Down = 0;
    heldResponse.TouchUp = true;
    heldResponse.Touching = false;
    frame(heldResponse);
    require(screen.Family().Members.empty() &&
            screen.ScriptButtonPos("dlg0", heldResponse.TouchX, heldResponse.TouchY),
            "A stale release accepted a replacement warning and committed the Sim");
    press(BTN_A);
    require(screen.Family().Members.size() == 1, "Expected a family with one draft adult");

    for (const bool cancelPointer : {false, true}) {
        press(BTN_B);
        int x = 0, y = 0;
        require(screen.ScriptButtonPos("dlg0", x, y), "The discard confirmation did not open");
        AppInput touch;
        touch.TouchX = x;
        touch.TouchY = y;
        touch.TouchDown = touch.Touching = true;
        frame(touch);
        touch.TouchDown = false;
        touch.Down = BTN_B;
        frame(touch);
        touch.Down = 0;
        frame(touch);
        touch.Down = BTN_B;
        frame(touch);
        touch.Down = 0;
        if (cancelPointer) {
            touch.PointerCancelled = true;
            frame(touch);
            touch.PointerCancelled = false;
        }
        touch.Touching = false;
        touch.TouchUp = true;
        frame(touch);
        require(!screen.Cancelled() && screen.Family().Members.size() == 1 &&
                screen.ScriptButtonPos("dlg0", x, y),
                "A stale release confirmed a replacement discard dialog");
        press(BTN_B);
    }

    if (!desktop) {
        // The two compact pages have overlapping Cancel controls with the
        // same internal action. A previous press must not cross pages.
        press(BTN_A);
        enter();
        AppInput stalePage;
        require(screen.ScriptButtonPos("cancel", stalePage.TouchX, stalePage.TouchY), "The Sim editor has no Cancel control");
        stalePage.Touching = stalePage.TouchDown = true;
        frame(stalePage);
        stalePage.TouchDown = false;
        stalePage.Down = BTN_B;
        frame(stalePage);
        stalePage.Down = 0;
        stalePage.Touching = false;
        stalePage.TouchUp = true;
        frame(stalePage);
        int x = 0, y = 0;
        require(!screen.ScriptButtonPos("dlg0", x, y) && screen.Family().Members.size() == 1,
                "A release from the Sim editor opened the family discard confirmation");
    }

    press(BTN_B);
    AppInput touch;
    require(screen.ScriptButtonPos("dlg0", touch.TouchX, touch.TouchY), "The final discard confirmation did not open");
    touch.TouchDown = touch.Touching = true;
    frame(touch);
    touch.TouchDown = touch.Touching = false;
    touch.TouchUp = true;
    frame(touch);
    require(screen.Cancelled(), "A fresh touch could not confirm discarding the family");
    std::cout << "PASS CAS " << (desktop ? "PC" : "compact") << " ignores a stale release and accepts a fresh gesture" << '\n';
    return 0;
}

static int compactCasModalReading(const std::string& overlay, const std::string& save) {
    using namespace simapp::cas;
    CASScreen::Config config;
    config.DataRoot = overlay;
    config.UserDataDir = save + "/UserData";
    CASScreen screen(config);
    require(screen.Ready(), "Compact CAS fixture is not ready");
    screen.TextInput = [](const CASTextRequest&, std::string& name) {
        name = "Avery";
        return true;
    };
    Canvas top(400,240), bottom(320,240);
    const auto frame = [&](const AppInput& input = {}) {
        screen.Update(input, 0);
        screen.Draw(top, bottom);
    };
    const auto press = [&](uint32_t button) { AppInput input; input.Down = button; frame(input); };
    frame();
    press(BTN_SELECT);
    press(BTN_X);
    press(BTN_SELECT);
    press(BTN_A); press(BTN_A);
    require(screen.Family().Members.size() == 1, "Compact CAS did not confirm the draft adult");
    press(BTN_START); press(BTN_A);
    frame();
    require(!screen.Done() && !screen.SaveResult().Error.empty(), "Missing CAS template did not produce a save error");
    const auto area = screen.DialogReadingArea();
    require(area.W > 0 && area.H > 0, "Compact CAS did not expose the long error for reading");
    const auto body = [&] {
        std::vector<uint32_t> pixels;
        for (int y = area.Y; y < area.Bottom(); ++y) {
            pixels.insert(pixels.end(), bottom.Px.begin() + y * bottom.Width + area.X,
                          bottom.Px.begin() + y * bottom.Width + area.Right());
        }
        return pixels;
    };
    const auto first = body();
    int x = 0, y = 0;
    require(screen.ScriptButtonPos("readDown", x, y), "Compact error does not offer a touch scroll control");
    AppInput touch;
    touch.TouchX = x;
    touch.TouchY = y;
    touch.TouchDown = touch.Touching = true;
    frame(touch);
    require(body() == first, "A press without release scrolled the error");
    touch.TouchDown = touch.Touching = false;
    touch.TouchUp = true;
    frame(touch);
    require(body() != first, "A completed scroll gesture left the same visible text");
    press(BTN_UP);
    require(body() == first, "The directional input did not return to the first line");
    press(BTN_DOWN);
    require(body() != first, "The directional input could not reveal the next line");
    AppInput scroll;
    scroll.ReadingScroll = -1000;
    frame(scroll);
    const auto last = body();
    require(last != first && screen.DialogReadingArea().W == area.W, "Scrolling closed or did not update the compact modal");
    const auto error = screen.SaveResult().Error;
    require(error.find("Objects.far") != std::string::npos, "The real save error must name its missing archive");
    constexpr auto font = FontId::Small;
    const auto lines = front::WrapUTF8(font, error, area.W);
    const int height = LineHeight(font);
    const int visible = area.H / height;
    require(int(lines.size()) > visible, "The error must require more than one visible window");
    Canvas finalLines(area.W, area.H);
    finalLines.Clear(RGBA(0, 0, 57));
    for (int row = 0; row < visible; ++row)
        front::TextUTF8(finalLines, font, 0, row * height, lines[lines.size() - size_t(visible - row)], theme::TextBright);
    require(last == finalLines.Px, "The final compact window omitted text from the end of the save error");
    press(BTN_DOWN);
    require(body() == last, "Scrolling past the end displaced the last lines");
    scroll.ReadingScroll = 1000;
    frame(scroll);
    require(body() == first, "The full upward scroll did not return to the start");
    press(BTN_B);
    require(screen.DialogReadingArea().W == 0 && screen.Family().Members.size() == 1,
            "Closing the save error lost the draft adult or left a stale reading area");
    std::cout << "PASS compact CAS reaches both ends of the actual save error with touch and direction" << '\n';
    return 0;
}

static int casModalReading(App& app, const std::string& data, const std::string& save, const std::string& cache) {
    namespace fs = std::filesystem;
    for (int i = 0; i < 240 && app.Front()->CurrentState() != front::FrontEnd::State::Neighbourhood; ++i)
        app.Frame(AppInput{}, 16);
    require(app.CurrentMode() == App::Mode::Front &&
            app.Front()->CurrentState() == front::FrontEnd::State::Neighbourhood, "CAS fixture did not reach the neighborhood");
    auto overlay = fs::path(cache) / "cas-missing-template";
    // The real save error includes the archive path. A long isolated install
    // view reproduces an overflowing modal without altering a game asset.
    for (int i = 0; i < 19; ++i) overlay /= std::string(175, char('a' + i)) + std::to_string(i);
    fs::create_directories(overlay / "UIGraphics");
    const auto ui = fs::path("UIGraphics") / "UIGraphics.far";
    // The PC archive guard needs a member inside this disposable install.
    fs::copy_file(fs::path(data) / ui, overlay / ui);
    if (!app.IsDesktop()) return compactCasModalReading(overlay.string(), save);
    app.Front()->ShowSubScreen(front::MakeCASScreen(overlay.string(), save + "/UserData", 0));
    const auto frame = [&](const AppInput& input = {}) { app.Frame(input, 0); };
    const auto press = [&](uint32_t button) { AppInput input; input.Down = button; frame(input); };
    const auto name = [&](const char* value) {
        if (!app.WantsTextInput()) std::cerr << app.Front()->Describe() << '\n';
        require(app.WantsTextInput(), "CAS did not open a name field");
        AppInput input;
        input.TextEvents = {{AppInput::TextEvent::Type::Insert, value}, {AppInput::TextEvent::Type::Accept, {}}};
        frame(input);
    };
    frame(); frame();
    name("Test");
    press(BTN_X);
    name("Avery");
    press(BTN_A); press(BTN_A);
    press(BTN_START); press(BTN_A);
    frame();
    const auto area = app.PortableReadingArea();
    require(area.W > 0 && area.H > 0, "CAS did not publish a reading area for the long save error");
    const auto body = [&] {
        std::vector<uint32_t> pixels;
        const auto& canvas = app.DesktopCanvas();
        for (int y = area.Y; y < area.Bottom(); ++y)
            pixels.insert(pixels.end(), canvas.Px.begin() + y * canvas.Width + area.X,
                          canvas.Px.begin() + y * canvas.Width + area.Right());
        return pixels;
    };
    const auto first = body();
    AppInput scroll;
    scroll.ReadingScroll = -1000;
    frame(scroll);
    const auto last = body();
    require(last != first && app.PortableReadingArea().W > 0, "portable CAS scroll closed the modal or left the same text");
    scroll.ReadingScroll = 1000;
    frame(scroll);
    require(body() == first, "portable CAS scroll could not return to the beginning");
    scroll.ReadingScroll = 0;
    scroll.WheelY = -1000;
    frame(scroll);
    require(body() == last, "PC mouse wheel and portable input showed different final text");
    press(BTN_A);
    require(app.PortableReadingArea().W == 0, "closing the CAS modal left a stale scroll target");
    std::cout << "PASS body of a long CAS save error at both ends using mouse wheel and portable input\n";
    return 0;
}

static void checkGlyphs(const Canvas& screen, const Canvas& glyphs, uint32_t color, int offsetX=0, int offsetY=0) {
    int expected = 0, matching = 0;
    for (int y = 0; y < glyphs.Height; ++y) {
        for (int x = 0; x < glyphs.Width; ++x) {
            if (glyphs.Px[size_t(y) * glyphs.Width + x] != color) continue;
            ++expected;
            matching += screen.Px[size_t(y + offsetY) * screen.Width + x + offsetX] == color;
        }
    }
    require(expected > 8 && matching == expected, "Expected Unicode glyphs are absent from the rendered panel");
}

static int compactCasLocalization(const std::string& data, const std::string& save, bool thai) {
    using namespace simapp::cas;
    using namespace simapp::front;
    CASScreen::Config config;
    config.DataRoot = data;
    config.UserDataDir = save + "/UserData";
    CASScreen screen(config);
    require(screen.Ready(), "Localized CAS fixture is not ready");
    screen.TextInput = [](const CASTextRequest&, std::string& value) { value = "Avery"; return true; };
    Canvas top(400, 240), bottom(320, 240);
    const auto press = [&](uint32_t key) {
        AppInput input;
        input.Down = key;
        screen.Update(input, 0);
        screen.Draw(top, bottom);
    };
    // Read the same authored UIText table independently of the screen.
    CASArt strings;
    strings.Load(data);
    const auto authored = [&](int table, int index) {
        const auto value = strings.StrUTF8(table, index, "");
        require(value.find_first_not_of(" \t\n") != std::string::npos &&
                std::any_of(value.begin(), value.end(), [](unsigned char byte) { return byte >= 128; }),
                "Expected an authored localized CAS string");
        require(CountUTF8Glyphs(value).missing == 0, "Data contains a glyph absent from the compact renderer");
        return value;
    };
    press(BTN_SELECT);
    press(BTN_X);
    press(BTN_SELECT);
    Canvas label(52, 18);
    const auto traitName = authored(130, 17);
    TextUTF8(label, FontId::Small, 0, 0, FitUTF8(FontId::Small, traitName, 52), theme::Text);
    checkGlyphs(bottom, label, theme::Text, 10, 34);
    if (!thai) {
        press(BTN_DOWN);
        Canvas detailTitle(206, LineHeight(FontId::Bold));
        const auto detail = authored(131, 1) + ": " + strings.StrUTF8(131, 2, "Low");
        TextUTF8(detailTitle, FontId::Bold, 0, 0, FitUTF8(FontId::Bold, detail, 206), theme::TextYellow);
        checkGlyphs(top, detailTitle, theme::TextYellow, 183, 119);
        const auto detailLines = WrapUTF8(TS1Size::S10, authored(131, 5), 206);
        require(!detailLines.empty(), "Expected an authored trait description");
        Canvas description(206, TextH(TS1Size::S10));
        TextUTF8(description, TS1Size::S10, 0, 0, detailLines.front(), theme::Text);
        checkGlyphs(top, description, theme::Text, 183, 146);
    }
    press(BTN_A);
    const auto dialogTitle = authored(130, 13);
    Canvas title(272, 19);
    TextCenteredUTF8(title, FontId::Bold, Rect(0, 0, 272, 16),
                     FitUTF8(FontId::Bold, dialogTitle, 252), theme::TextYellow);
    checkGlyphs(bottom, title, theme::TextYellow, 24, 46);
    const auto lines = WrapUTF8(FontId::Small, authored(130, 14), 232);
    require(!lines.empty(), "Expected a localized dialog body");
    Canvas message(232, LineHeight(FontId::Small));
    TextUTF8(message, FontId::Small, 0, 0, lines.front(), theme::TextBright);
    checkGlyphs(bottom, message, theme::TextBright, 36, 68);
    Canvas response(76, 24);
    TextCenteredUTF8(response, FontId::Bold, Rect(0,0,76,24),
                     FitUTF8(FontId::Bold, authored(152, 2), 70), theme::TextBright);
    checkGlyphs(bottom, response, theme::TextBright, 78, 158);
    require(screen.Family().Members.empty(), "Opening the warning silently committed the Sim");
    press(BTN_B);
    require(screen.Family().Members.empty() && !screen.Done(), "Declining the warning discarded or committed the family");
    press(BTN_A); press(BTN_A);
    require(screen.Family().Members.size() == 1, "Accepting the localized warning did not confirm the Sim");
    std::cout << "PASS authored " << (thai ? "Thai" : "Japanese") << " CAS trait and confirmation render with the same response" << '\n';
    return 0;
}

static int casUnicode(bool desktop, const std::string& data, const std::string& save, bool pagedBiography = false) {
    using namespace simapp::cas;
    using namespace simapp::front;
    CASScreen::Config config;
    config.DataRoot = data;
    config.UserDataDir = save + "/UserData";
    config.Desktop = desktop;
    if (pagedBiography) config.BiographyPageBytes = PagedTextEdit::SwitchPageBytes;
    CASScreen screen(config);
    require(screen.Ready(), "CAS Unicode fixture failed to initialize");
    Canvas top(desktop ? 800 : 400, desktop ? 600 : 240), bottom(320, 240);
    const auto draw = [&] { screen.Draw(top, pagedBiography ? top : bottom); };
    const auto press = [&](uint32_t key) { AppInput input; input.Down = key; screen.Update(input, 16); };
    const auto tap = [&](const char* id) {
        AppInput input;
        require(screen.ScriptButtonPos(id, input.TouchX, input.TouchY), "CAS text field is missing");
        input.DesktopPointer = desktop;
        input.TouchDown = input.Touching = true;
        screen.Update(input, 16);
        input.TouchDown = input.Touching = false;
        input.TouchUp = true;
        screen.Update(input, 16);
    };
    const std::string surname = "東京", given = "Ира", bio = "あ 東京 Ира \n";
    std::string value, old;
    bool keep = true, multiline = false;
    screen.TextInput = [&](const CASTextRequest& request, std::string& output) {
        require(request.UTF8, "Compact keyboard requested a legacy encoding");
        old = request.Initial;
        multiline = request.Multiline;
        if (multiline) require(request.Hint.find(given) != std::string::npos, "Biography prompt corrupted the Sim name");
        output = value;
        return keep;
    };
    auto commit = [&](const std::string& name) {
        require(screen.WantsTextInput(), "Desktop field is not editing");
        AppInput text;
        text.TextEvents = {{AppInput::TextEvent::Type::Insert, name}, {AppInput::TextEvent::Type::Accept, {}}};
        screen.Update(text, 16);
    };
    draw();
    if (desktop) commit(surname);
    else { value = surname; press(BTN_SELECT); }
    require(screen.Family().LastName == surname, "Surname failed UTF-8 input");
    draw();
    if (!desktop) {
        Canvas sample(400, 50);
        TextCenteredUTF8(sample, TS1Size::S16, Rect(80, 8, 240, 24), surname, theme::TextBright);
        checkGlyphs(top, sample, theme::TextBright);
    }
    press(BTN_X);
    if (desktop) commit(given);
    else { value = given; press(BTN_SELECT); }
    draw();
    if (!desktop) {
        Canvas sample(185, 18);
        TextUTF8(sample, TS1Size::S12, 0, 0, given, theme::TextBright);
        checkGlyphs(bottom, sample, theme::TextBright, 11, 6);
    }
    value = bio;
    tap("bio");
    if (pagedBiography) {
        draw();
        require(!screen.WantsTextInput() && !screen.ActiveConsoleTextField(),
                "Switch CAS should wait for the pager's Edit action");
        require(top.Px[210 * top.Width + 151] == RGBA(4, 11, 32),
                "Switch CAS did not draw the desktop biography text field");
        press(BTN_A);
        const auto field = screen.ActiveConsoleTextField();
        require(field && field->Multiline && field->MaxLength == PagedTextEdit::SwitchPageBytes,
                "Switch CAS lost the native multiline keyboard contract");
        AppInput text;
        text.ConsoleText = AppInput::ConsoleTextResult{true, bio};
        screen.Update(text, 16);
        press(BTN_X);
    } else if (desktop) {
        require(screen.WantsTextInput(), "PC biography field is not editing");
        AppInput text;
        text.TextEvents = {{AppInput::TextEvent::Type::Insert, bio}};
        screen.Update(text, 16);
        tap("firstname"); // Clicking away commits the multiline field; Enter inserts a newline.
        commit("");
    } else require(multiline, "Biography did not open the multiline keyboard");
    draw();
    if (!desktop) {
        Canvas sample(138, 13);
        TextUTF8(sample, TS1Size::S10, 0, 0, bio, theme::TextBright);
        checkGlyphs(bottom, sample, theme::TextBright, 10, 177);
    }
    keep = false;
    tap("bio");
    if (pagedBiography) {
        draw();
        press(BTN_A);
        const auto field = screen.ActiveConsoleTextField();
        require(field && field->Value == bio, "Switch CAS did not reopen with UTF-8 text");
        AppInput cancel;
        cancel.ConsoleText = AppInput::ConsoleTextResult{false, "ignored"};
        screen.Update(cancel, 16);
        press(BTN_B);
    } else if (desktop) {
        const auto field = screen.ActiveConsoleTextField();
        require(field && field->Value == bio, "PC biography did not reopen with UTF-8 text");
        AppInput cancel;
        cancel.TextCancel = true;
        screen.Update(cancel, 16);
    } else require(old == bio, "Compact biography did not reopen with UTF-8 text");
    press(BTN_A);
    if (screen.Family().Members.empty()) press(BTN_A);
    require(screen.Family().Members.size() == 1, "Unicode CAS draft did not confirm");
    const auto& member = screen.Family().Members.front();
    require(member.FirstName == given && member.Bio == bio, "UTF-8 text changed when the Sim was added");
    std::cout << "PASS CAS Unicode surname=" << surname << " given=" << given << " bio=" << bio << '\n';
    return 0;
}

static std::vector<uint8_t> popupBitmap(uint32_t color) {
    // One-pixel 8-bit BMP with a two-entry palette and padded row.
    std::vector<uint8_t> bytes(66);
    bytes[0] = 'B'; bytes[1] = 'M'; bytes[2] = 66; bytes[10] = 62;
    bytes[14] = 40; bytes[18] = bytes[22] = bytes[26] = 1;
    bytes[28] = 8; bytes[34] = 4; bytes[46] = 2;
    bytes[58] = (color >> 16) & 255; bytes[59] = (color >> 8) & 255; bytes[60] = color & 255;
    bytes[62] = 1;
    return bytes;
}

static FSO::SimAntics::VMAvatar& fixtureAdult(LotSession& lot);

static int popupDefinitionPortrait(App& app, LotSession& lot) {
    using FSO::Files::Formats::IFF::Chunks::BMP;
    using FSO::SimAntics::Model::VMDialogInfo;
    using namespace FSO::SimAntics::Primitives;
    app.Speed = 0;
    auto& actor = fixtureAdult(lot);
    auto* content = FSO::Content::Content::Get();
    std::set<uint32_t> tested;
    for (int route = 0; route < 3; ++route) {
        bool verified = false;
        for (const auto* family : content->Neighborhood->ListFamilies()) {
            for (const auto guid : family->FamilyGUIDs) {
                if (tested.count(guid) || std::any_of(lot.VM()->Entities.begin(), lot.VM()->Entities.end(),
                    [guid](const auto* e) { return e && e->Object && e->Object->GUID == guid; })) continue;
                auto* definition = content->WorldObjects->Get(guid, true);
                if (!definition || !definition->OBJ || !definition->Resource ||
                    definition->OBJ->ObjectType != FSO::Files::Formats::IFF::Chunks::OBJDType::Person) continue;
                auto* resource = definition->Resource->MainIff();
                if (!resource) continue;
                auto* strip = resource->Get<BMP>(2002);
                auto* icon = resource->Get<BMP>(2004);
                if (!strip || (route && !icon)) continue;
                tested.insert(guid);
                if (route) resource->RemoveChunk(strip);
                if (route == 2) resource->RemoveChunk(icon);

                VMDialogInfo info;
                info.Operand.Type = VMDialogType::YesNo;
                info.Block = true;
                info.Caller = &actor;
                info.IconNeighborGUID = guid;
                info.Title = "Portrait from a definition";
                info.Message = "The neighbor has no live avatar on this lot.";
                const auto show = [&](int mode) {
                    lot.Dialogs.clear();
                    info.Operand.Flags = VMDialogFlags(mode << 1);
                    lot.VM()->SignalDialog(info);
                    app.Frame(AppInput{}, 0);
                    return app.DesktopCanvas().Px;
                };
                const auto blank = show(1);
                const auto withFace = show(2);
                auto& ui = OriginalPCUI::Get();
                const auto* face = ui.DefinitionFace(definition);
                const auto source = ui.PortraitSource();
                if (route && source.rfind("generated HUD cell v2", 0) != 0) continue;
                require(face && face->Width > 0 && withFace != blank &&
                        (route || source.rfind("authored BMP2002", 0) == 0), "GUID-only popup omitted its portrait");
                uint64_t pixels = 14695981039346656037ULL;
                for (const auto pixel : face->Px) { pixels ^= pixel; pixels *= 1099511628211ULL; }
                std::cout << "PASS GUID-only portrait BMP2002=" << (route == 0) << " BMP2004=" << (route != 2)
                          << " guid=" << guid << " size=" << face->Width << 'x' << face->Height
                          << " pixels=" << pixels << " source=" << source << '\n';
                verified = true;
                break;
            }
            if (verified) break;
        }
        require(verified, "no valid definition portrait met the authored/generated route");
    }
    return 0;
}

static int ordinaryPopup(App& app, LotSession& lot) {
    using FSO::Files::Formats::IFF::Chunks::BMP;
    using FSO::Files::Formats::IFF::Chunks::STRLangCode;
    using FSO::SimAntics::Model::VMDialogInfo;
    using namespace FSO::SimAntics::Primitives;
    app.Speed = 0;
    auto& actor = fixtureAdult(lot);
    auto* content = FSO::Content::Content::Get();
    uint32_t absent = 0;
    for (const auto* family : content->Neighborhood->ListFamilies()) {
        for (const auto guid : family->FamilyGUIDs) {
            if (std::any_of(lot.VM()->Entities.begin(), lot.VM()->Entities.end(), [&](const auto* entity) {
                return entity && entity->Object && entity->Object->OBJ && entity->Object->OBJ->GUID == guid;
            })) continue;
            int16_t id = 0;
            if (!content->Neighborhood->GetNeighborIDForGUID(guid, id)) continue;
            const auto* definition = content->WorldObjects->Get(guid, true);
            if (definition && definition->Resource && definition->Resource->Get<BMP>(2002)) { absent = guid; break; }
        }
        if (absent) break;
    }
    require(absent != 0, "The fixture needs a persistent neighbor absent from this lot");
    VMDialogInfo info;
    info.Operand.Type = VMDialogType::YesNo;
    info.Block = true;
    info.Caller = info.Icon = &actor;
    info.IconNeighborGUID = absent;
    info.Title = "Popup parity";
    info.Message = "Ordinary SimAntics dialog";
    const auto show = [&](int mode) {
        lot.Dialogs.clear();
        info.Operand.Flags = VMDialogFlags(mode << 1);
        lot.VM()->SignalDialog(info);
        app.Frame(AppInput{},0);
        require(app.DrawnFrame().modal && lot.Dialogs.size() == 1, "VM popup did not reach the drawn frame");
        return app.Top.Px;
    };
    Canvas underlay;
    if (!app.IsDesktop()) {
        app.Frame(AppInput{}, 0);
        require(app.Bottom.Height >= 20, "Compact popup canvas is too short");
        underlay.Resize(app.Bottom.Width, 20);
        std::copy_n(app.Bottom.Px.begin(), underlay.Px.size(), underlay.Px.begin());
    }
    const auto blank = show(1);
    if (!app.IsDesktop()) {
        auto singleShade = underlay;
        auto doubleShade = underlay;
        singleShade.Dim(0, 0, underlay.Width, underlay.Height, 170);
        doubleShade.Dim(0, 0, underlay.Width, underlay.Height, 100);
        doubleShade.Dim(0, 0, underlay.Width, underlay.Height, 170);
        int single = 0, duplicate = 0;
        for (size_t i = 0; i < underlay.Px.size(); ++i) {
            if (singleShade.Px[i] == doubleShade.Px[i]) continue;
            if (app.Bottom.Px[i] == singleShade.Px[i]) ++single;
            if (app.Bottom.Px[i] == doubleShade.Px[i]) ++duplicate;
        }
        std::cout << "Modal underlay: " << single << " single, " << duplicate << " duplicate pixels\n";
        require(single > 100 && duplicate == 0, "Compact popup shaded the underlay twice");
    }
    const auto caller = show(0);
    const auto neighbor = show(2);
    require(caller != blank && neighbor != blank && neighbor != caller, "Popup did not distinguish stack Sim and persistent neighbor");
    const auto first = RGBA(214, 73, 128), second = RGBA(44, 175, 131);
    info.IndexedIconBMP = popupBitmap(first);
    const auto firstBitmap = show(3);
    info.IndexedIconBMP = popupBitmap(second);
    const auto secondBitmap = show(3);
    require(std::count(firstBitmap.begin(), firstBitmap.end(), first) > std::count(blank.begin(), blank.end(), first) &&
            std::count(secondBitmap.begin(), secondBitmap.end(), second) > std::count(firstBitmap.begin(), firstBitmap.end(), second),
            "The two indexed images did not paint their resource-local palette colors");
    require(show(1) == blank, "A suppressed popup showed a caller or inherited indexed picture");
    info.IconName = "job 1";
    const auto career = show(4);
    require(career != blank && career != caller && career != neighbor, "The job descriptor did not produce its own image");
    constexpr uint32_t fireplace = 0x497a0c3e;
    const auto desktopPicture = original::BuildDialogObjectPicture(fireplace, true);
    const auto compactPicture = original::BuildDialogObjectPicture(fireplace, false);
    require(desktopPicture.Width == 120 && desktopPicture.Px == compactPicture.Px &&
            std::any_of(compactPicture.Px.begin(), compactPicture.Px.end(), [](uint32_t pixel) { return pixel >> 24; }),
            "Compact authored object picture differs from the PC composition");
    info.IconName = "guid " + std::to_string(fireplace);
    const auto object = show(4);
    require(object != blank && object != career, "Object and job descriptors did not select distinct pictures");
    std::cout << "PASS popup art modes=0,1,2,3,4 neighbor_guid=" << absent
              << " indexed=two palettes named=job,guid object=120px_identical\n";

    info.HasTextParts = info.HasYes = info.HasNo = true;
    const std::string mixed = "あ Aiko 東京 Ø";
    for (auto field : {VMDialogInfo::TitleText, VMDialogInfo::MessageText, VMDialogInfo::YesText, VMDialogInfo::NoText}) {
        auto& fragments = info.TextParts[field];
        fragments.Append("\x82\xa0 ", uint8_t(STRLangCode::Japanese), false);
        fragments.Append("Aiko 東京 Ø", 0, true);
    }
    info.TextParts[VMDialogInfo::MessageText].Append("\r\nOne\r\nTwo\r\nThree\r\nFour\r\nFive\r\nSix\r\nSeven\r\nLast page", 0, true);
    auto answer = std::make_shared<VMDialogResult>();
    answer->Type = info.Operand.Type;
    actor.Thread->BlockingState = answer;
    require(show(1) != blank, "Unicode text did not change the popup pixels");
    const auto& dialog = lot.Dialogs.front();
    require(dialog.TextUTF8 && dialog.Title == mixed && dialog.Message.find(mixed) == 0 &&
            dialog.Yes == mixed && dialog.No == mixed, "The popup lost fragment-level encoding");
    int x = 0, y = 0;
    require(app.ScriptButtonPos("simdlg0", x, y), "The Unicode response button is missing");
    if (app.IsDesktop()) click16(app, x, y);
    else {
        Canvas sample(240, 12);
        const auto color = RGBA(220, 230, 255);
        front::TextUTF8(sample, front::TS1Size::S10, 0, 0, mixed, color);
        checkGlyphs(app.Bottom, sample, color, 20, 54);
        const auto beforePage = app.Bottom.Px;
        button16(app, BTN_DOWN);
        require(app.Bottom.Px != beforePage, "Long CRLF text did not page");
        button16(app, BTN_A);
    }
    require(answer->Responded && answer->ResponseCode == 0 && lot.Dialogs.empty(), "Unicode label changed the VM response");
    std::cout << "PASS popup Unicode title=message=responses mixed CP932/UTF-8; response code=0\n";
    const auto longPrompt = [&] {
        auto pending = std::make_shared<VMDialogResult>();
        pending->Type = info.Operand.Type;
        actor.Thread->BlockingState = pending;
        show(1);
        return pending;
    };
    std::string longText;
    for (int line = 1; line <= 46; ++line) {
        longText += "\r\nEntry " + std::to_string(line);
    }
    info.TextParts[VMDialogInfo::MessageText].Append(longText, 0, true);
    const auto scrolling = longPrompt();
    button16(app, BTN_DOWN);
    require(!scrolling->Responded && lot.Dialogs.size() == 1, "Scrolling alone must not answer the VM");
    button16(app, BTN_B);
    require(scrolling->Responded && scrolling->ResponseCode == 1, "Could not cancel the scrolled notice");
    struct ScrollResponse { uint32_t buttons; int code; };
    for (const auto& test : {ScrollResponse{BTN_DOWN | BTN_A, 0}, ScrollResponse{BTN_DOWN | BTN_B, 1},
                             ScrollResponse{BTN_UP | BTN_B, 1}}) {
        const auto pending = longPrompt();
        button16(app, test.buttons);
        require(pending->Responded && pending->ResponseCode == test.code && lot.Dialogs.empty(),
                "Scrolling must not consume the response issued in the same input");
    }
    for (int choice : {0,1}) {
        const auto released = longPrompt();
        AppInput scrollAndRelease;
        scrollAndRelease.DesktopPointer = app.IsDesktop();
        require(app.ScriptButtonPos(choice == 0 ? "simdlg0" : "simdlg1", scrollAndRelease.TouchX, scrollAndRelease.TouchY),
                "The long notice's reply button is missing");
        scrollAndRelease.TouchDown = scrollAndRelease.Touching = true;
        app.Frame(scrollAndRelease,0);
        require(!released->Responded, "The long notice answered on press");
        scrollAndRelease.TouchDown = scrollAndRelease.Touching = false;
        scrollAndRelease.TouchUp = true;
        scrollAndRelease.Down = BTN_DOWN;
        app.Frame(scrollAndRelease,0);
        require(released->Responded && released->ResponseCode == choice && lot.Dialogs.empty(),
                "Scrolling must preserve a completed touch response");
    }
    std::cout << "PASS popup pagination preserves simultaneous VM replies\n";
    // Confirmations consume a complete gesture just like the PC mouse path.
    enum class Gesture { OutsideRelease, Canceled, ArriveOnRelease, ReleaseOnButton };
    for (auto gesture : {Gesture::OutsideRelease, Gesture::Canceled, Gesture::ArriveOnRelease, Gesture::ReleaseOnButton}) {
        const auto pending = std::make_shared<VMDialogResult>();
        pending->Type = info.Operand.Type;
        actor.Thread->BlockingState = pending;
        show(1);
        require(app.ScriptButtonPos("simdlg0",x,y),"the first confirmation button must be present");
        AppInput pointer;
        pointer.DesktopPointer=app.IsDesktop();
        pointer.TouchX=gesture==Gesture::ArriveOnRelease ? 1 : x;
        pointer.TouchY=gesture==Gesture::ArriveOnRelease ? 1 : y;
        pointer.TouchDown=pointer.Touching=true;
        app.Frame(pointer,0);
        require(!pending->Responded && lot.Dialogs.size()==1,"pressing a confirmation must leave its VM request pending");
        pointer.TouchDown=false;
        if (gesture==Gesture::OutsideRelease || gesture==Gesture::ReleaseOnButton) {
            pointer.TouchX=1; pointer.TouchY=1;
            app.Frame(pointer,0);
        }
        if (gesture!=Gesture::OutsideRelease) {
            pointer.TouchX=x; pointer.TouchY=y;
        }
        if (gesture==Gesture::Canceled) {
            AppInput lost;
            lost.DesktopPointer=app.IsDesktop();
            lost.PointerCancelled=true;
            app.Frame(lost,0);
        }
        pointer.Touching=false; pointer.TouchUp=true;
        app.Frame(pointer,0);
        if (gesture==Gesture::ReleaseOnButton)
            require(pending->Responded && pending->ResponseCode==0 && lot.Dialogs.empty(),
                    "releasing over the pressed confirmation must reply exactly once");
        else require(!pending->Responded && lot.Dialogs.size()==1,
                     "a canceled, retargeted or outside release must not reply");
    }
    std::cout<<"PASS confirmation commits only on release over the pressed button; drag and lost capture contained\n";


    VMDialogInfo queuedNotice;
    queuedNotice.Operand.Type = VMDialogType::Message;
    queuedNotice.Operand.Flags = VMDialogFlags::Continue;
    queuedNotice.Title = "Queued notice";
    queuedNotice.Message = "This notice must wait its turn.";
    {
        std::vector<PendingDialog>().swap(lot.Dialogs);
        VMDialogInfo first = queuedNotice;
        first.Title = "Long notice";
        for (int line = 0; line < 45; ++line)
            first.Message += "\r\nLine " + std::to_string(line);
        lot.VM()->SignalDialog(first);
        app.Frame({}, 0);
        const auto initialPage = app.Top.Px;
        AppInput scroll;
        scroll.Down = BTN_DOWN;
        app.Frame(scroll, 0);
        require(initialPage != app.Top.Px, "Queued dialog control did not advance a page");
        AppInput held;
        held.DesktopPointer = app.IsDesktop();
        require(app.ScriptButtonPos("simdlg0", held.TouchX, held.TouchY), "Queued dialog reply is missing");
        held.TouchDown = held.Touching = true;
        app.Frame(held, 0);
        const auto heldPage = app.Top.Px;
        const size_t capacity = lot.Dialogs.capacity();
        require(capacity == 1, "Queued dialog control needs a full queue allocation");
        lot.VM()->SignalDialog(queuedNotice);
        require(lot.Dialogs.capacity() > capacity && lot.Dialogs.size() == 2 &&
                lot.Dialogs.front().Title == first.Title, "Queued dialog control did not grow behind the first notice");
        held.TouchDown = false;
        app.Frame(held, 0);
        require(app.Top.Px == heldPage, "Appending a notice changed the visible dialog page");
        held.Touching = false;
        held.TouchUp = true;
        app.Frame(held, 0);
        require(lot.Dialogs.size() == 1 && lot.Dialogs.front().Title == queuedNotice.Title,
                "Appending a notice changed the reply owned by the pressed button");
        std::vector<PendingDialog>().swap(lot.Dialogs);
        app.Frame({}, 0);
        std::cout << "PASS growing the SimAntics dialog queue keeps the visible page and pending reply\n";
    }

    if (!app.IsDesktop()) {
        lot.VM()->SignalDialog(queuedNotice);
        lot.VM()->SignalDialog(queuedNotice);
        app.Frame({}, 0);
        AppInput held;
        require(lot.Dialogs.size() == 2 && app.ScriptButtonPos("simdlg0", held.TouchX, held.TouchY),
                "Identical notices need distinct entries and a reply button");
        held.TouchDown = held.Touching = true;
        app.Frame(held, 0);
        lot.RespondDialog(0);
        app.Frame({}, 0);
        held.TouchDown = held.Touching = false;
        held.TouchUp = true;
        app.Frame(held, 0);
        require(lot.Dialogs.size() == 1 && lot.Dialogs.front().Title == queuedNotice.Title,
                "A replacement notice inherited the previous notice's pressed button");
        lot.RespondDialog(0);
        std::vector<PendingDialog>().swap(lot.Dialogs);
        app.Frame({}, 0);
        std::cout << "PASS a distinct notice with identical text cannot inherit a pending reply\n";

        VMDialogInfo textEntry;
        textEntry.Operand.Type = VMDialogType::TextEntry;
        textEntry.Block = true;
        textEntry.Caller = &actor;
        textEntry.Title = "Enter a long value";
        textEntry.Message = "The whole response is returned to the VM.";
        const auto textAnswer = std::make_shared<VMDialogResult>();
        textAnswer->Type = textEntry.Operand.Type;
        actor.Thread->BlockingState = textAnswer;
        lot.VM()->SignalDialog(textEntry);
        frame16(app);
        require(app.DrawnFrame().modal && lot.Dialogs.size() == 1, "VM text prompt did not appear");
        AppInput consoleConfirm;
        consoleConfirm.DesktopAction = DesktopCommand::Live;
        app.Frame(consoleConfirm, 16.f);
        button16(app, BTN_B);
        require(!textAnswer->Responded && lot.Dialogs.size() == 1, "Cancel in the editor answered the VM prompt");
        button16(app, BTN_A);
        std::string expected;
        for (int i = 0; i < 8; ++i) {
            const std::string page = std::string(506, char('a' + i)) + "東京";
            expected += page;
            cas::CASQueueScriptedText(page);
            button16(app, BTN_A);
            if (i == 0) {
                const size_t capacity = lot.Dialogs.capacity();
                lot.VM()->SignalDialog(queuedNotice);
                require(lot.Dialogs.size() == 2 && lot.Dialogs.capacity() > capacity &&
                        lot.Dialogs.front().Title == textEntry.Title,
                        "Text editor control did not grow behind the prompt");
                frame16(app);
                require(!textAnswer->Responded, "Appending a notice answered its predecessor");
            }
            if (i != 7) button16(app, BTN_RIGHT);
        }
        button16(app, BTN_X);
        require(expected.size() == 4096 && textAnswer->Responded && textAnswer->ResponseCode == 0 &&
                textAnswer->ResponseText == expected && lot.Dialogs.size() == 1 &&
                lot.Dialogs.front().Title == queuedNotice.Title,
                "The native page editor lost UTF-8 text or submitted to the wrong dialog after queue growth");
        std::cout << "PASS VM native text editor preserves the prompt on cancel and submits 4096 exact UTF-8 bytes after queue growth\n";
    }
    return 0;
}

static int desktopVMPagedEntry(App& app, LotSession& lot, bool paged) {
    using FSO::SimAntics::Model::VMDialogInfo;
    using FSO::SimAntics::Primitives::VMDialogType;
    using FSO::SimAntics::Primitives::VMDialogResult;
    app.Speed = 0;
    auto& actor = fixtureAdult(lot);
    while (!lot.Dialogs.empty()) lot.RespondDialog(0);
    VMDialogInfo prompt;
    prompt.Operand.Type = VMDialogType::TextEntry;
    prompt.Title = "Enter text";
    prompt.Message = "Value returned to SimAntics";
    prompt.Caller = &actor;
    prompt.Block = true;
    const auto answer = std::make_shared<VMDialogResult>();
    answer->Type = prompt.Operand.Type;
    actor.Thread->BlockingState = answer;
    lot.VM()->SignalDialog(prompt);
    app.Frame({}, 0);
    const auto& screen = app.DesktopCanvas();
    const auto fieldEdge = size_t(screen.Height / 2 - 90) * screen.Width + screen.Width / 2 - 252;
    require(app.DrawnFrame().modal, "SimAntics prompt was missing");
    require(app.WantsTextInput() != paged, "The VM fixture did not use the expected input route");
    if (!paged) {
        AppInput input;
        input.TextEvents = {{AppInput::TextEvent::Type::Insert, "東京 Ира"}};
        app.Frame(input, 0);
        button16(app, BTN_A);
        require(answer->Responded && answer->ResponseText == "東京 Ира",
                "Inline PC prompt did not return the UTF-8 answer");
        std::cout << "PASS PC answered the real VM prompt inline\n";
        return 0;
    }
    button16(app, BTN_A);
    require(screen.Px[fieldEdge] == RGBA(4, 11, 32), "Portable VM prompt did not draw the desktop editor field");
    button16(app, BTN_B);
    require(!answer->Responded && lot.Dialogs.size() == 1, "Cancel in the editor answered the VM");
    button16(app, BTN_A);
    button16(app, BTN_A);
    const auto field = app.ActiveConsoleTextField();
    require(field && !field->Multiline && field->Value.empty(), "VM editor did not open native single-line input");
    AppInput entry;
    entry.ConsoleText = AppInput::ConsoleTextResult{true, "東京 Ира"};
    app.Frame(entry, 0);
    button16(app, BTN_X);
    require(answer->Responded && answer->ResponseText == "東京 Ира" && lot.Dialogs.empty(),
            "Portable VM prompt changed the UTF-8 answer or left the prompt pending");
    std::cout << "PASS desktop native pager cancelled and answered the real VM prompt\n";
    return 0;
}

static void checkVisitIllustration(App& app, const char* name) {
    Canvas art;
    require(front::ResGraphics::Get().Load(name, art) && art.Width > 0 && art.Height > 0,
            "Visit illustration missing from the original resources");
    require(front::GameOptions::Get().Tap("gopt_nbhd"), "Could not request the neighborhood from Options");
    frame16(app);
    require(app.DrawnFrame().modal, "Visit exit prompt was not drawn");
    if (!app.IsDesktop()) {
        const float scale = std::min(60.f / art.Width, 60.f / art.Height);
        const int w = std::max(1, int(scale * art.Width));
        const int h = std::max(1, int(scale * art.Height));
        Canvas sample(w, h);
        sample.BlitScaled(art.Px.data(), art.Width, art.Height, Rect(0, 0, w, h), true);
        const auto& screen = app.UI();
        const int pictureX = (screen.Width - 280) / 2 + 12;
        bool found = false;
        for (int originY = 30; originY + h < screen.Height && !found; ++originY) {
            int comparable = 0, matching = 0;
            for (int y = 0; y < h; y += 3) {
                for (int x = 0; x < w; x += 3) {
                    const auto pixel = sample.Px[size_t(y) * w + x];
                    if (pixel >> 24 != 255) continue;
                    ++comparable;
                    if (screen.Px[size_t(originY + y) * screen.Width + pictureX + x] == pixel) ++matching;
                }
            }
            found = comparable > 50 && matching == comparable;
        }
        require(found, "Compact visit exit omitted or changed the original illustration");
    }
    button16(app, BTN_B);
    require(!app.DrawnFrame().modal && app.CurrentMode() == App::Mode::Live, "Cancel exited the visit");
    std::cout << "VISIT_EXIT layout=" << (app.IsDesktop() ? "desktop" : "compact") << " art=" << name << '\n';
}

static int visitArt(App& app, LotSession& home) {
    app.Speed = 0;
    const int originalHouse = home.HouseNumber;
    const int originalRoute = home.VM()->GetGlobalValue(34);
    home.HouseNumber = 26;
    require(home.VisitLeaveTextTable() == 143, "Downtown test lot is not Downtown");
    checkVisitIllustration(app, "Downtown/dtphone.bmp");
    home.HouseNumber = 81;
    require(home.VisitLeaveTextTable() == 146, "Studio test lot is not Studio Town");
    checkVisitIllustration(app, "Studiotown/stphone.bmp");
    home.HouseNumber = 93;
    require(home.VisitLeaveTextTable() == 147, "Magic test lot is not Magic Town");
    home.VM()->SetGlobalValue(34, 1);
    checkVisitIllustration(app, "Magicland/mtphone.bmp");
    home.VM()->SetGlobalValue(34, 0);
    checkVisitIllustration(app, "Magicland/mtclownhole.bmp");
    home.HouseNumber = originalHouse;
    home.VM()->SetGlobalValue(34, int16_t(originalRoute));

    std::cout << "PASS Downtown, Studio Town and both Magic Town exit illustrations\n";
    return 0;
}

static FSO::SimAntics::VMAvatar& fixtureAdult(LotSession& lot) {
    const auto actor = std::find_if(lot.Family.begin(), lot.Family.end(), [](auto* candidate) {
        return candidate && !candidate->IsPet();
    });
    require(actor != lot.Family.end(), "Fixture needs a resident Sim");
    return **actor;
}

static int liveZodiac(App& app, LotSession& session, bool desktop) {
    auto* sim = session.SelectedSim();
    require(sim && !sim->IsPet(), "Zodiac fixture needs a selected person");
    auto& lot = *app.Lot();
    lot.Live->Expanded = true;
    app.Frame(AppInput{},0);
    const auto tab = std::find_if(lot.Hits.begin(), lot.Hits.end(), [](const auto& hit) {
        return hit.Id == "tab_pers";
    });
    require(tab != lot.Hits.end(), "Personality tab is missing");
    const auto bounds = tab->R;
    if (desktop) click(app,bounds.X+bounds.W/2,bounds.Y+bounds.H/2);
    else touch16(app,bounds.X+bounds.W/2,bounds.Y+bounds.H/2);
    const auto image = [&](int sign) {
        sim->SetPersonData(FSO::SimAntics::Model::VMPersonDataVariable(70),sign);
        app.Frame(AppInput{},0);
        return (desktop ? app.Top : app.Bottom).Px;
    };
    const auto absent = image(0);
    const auto aries = image(1);
    using FSO::Content::TS1::CAS::ZodiacCount;
    const auto pisces = image(ZodiacCount);
    require(absent == image(ZodiacCount + 1), "An invalid sign should stay hidden");
    require(aries != absent && pisces != absent && aries != pisces, "The live panel did not draw the stored sign");
    std::cout << "PASS live personality displays distinct stored signs layout=" << (desktop ? "desktop" : "compact") << '\n';
    return 0;
}

static int pauseLabel(App& app, bool desktop) {
    auto& lot = *app.Lot();
    const auto& labels = GameText::Get();
    const auto japanese = labels.UIUTF8(148, 0, "Paused");
    require(japanese == "\xE3\x83\x9D\xE3\x83\xBC\xE3\x82\xBA", "fixture needs the Japanese pause caption");
    const auto draw = [&] { app.Frame(AppInput{}, 0); };
    auto& canvas = app.Top;
    Canvas expected(canvas.Width, canvas.Height);
    expected.Clear(RGBA(0, 0, 0));
    if (desktop) OriginalPCUI::Get().DrawPauseLabel(expected, labels.UI(148, 0, "Paused"));
    else {
        constexpr auto font = front::TS1Size::S12;
        const int width = front::TextWidthUTF8(font, japanese) + 8;
        const Rect caption(expected.Width-width-4, 4, width, 21);
        expected.FillRoundRect(caption, 4, RGBA(16,16,30,215));
        front::TextCenteredUTF8(expected, font, caption, japanese, RGBA(255,76,68));
    }
    app.Speed = 1;
    draw();
    const auto running = canvas.Px;
    app.Speed = 0;
    draw();
    if (desktop) {
        const int width = front::TextWidthUTF8(front::TS1Size::S12, japanese) + 8;
        for (int y = 4; y < 25; ++y)
            for (int x = canvas.Width - width - 4; x < canvas.Width - 4; ++x) {
                const size_t i = size_t(y) * canvas.Width + x;
                require(canvas.Px[i] == running[i], "desktop pause must not paint the compact badge");
            }
    }
    std::vector<size_t> ink;
    for (size_t i = 0; i < expected.Px.size(); ++i) {
        const auto pixel = expected.Px[i];
        if ((pixel&0xff) > 96 && (pixel&0xff) > 2*((pixel>>8)&0xff) && canvas.Px[i]!=running[i])
            ink.push_back(i);
    }
    require(ink.size() >= 20, "paused lot needs visible Japanese glyphs in the caption region");
    const auto paused = canvas.Px;
    const auto matches = [&] {
        return std::count_if(ink.begin(), ink.end(), [&](size_t i) { return canvas.Px[i]==paused[i]; });
    };
    if (!desktop) {
        Rect pauseButton;
        for (int speed : {1,2,3,0}) {
            const auto id = "speed"+std::to_string(speed);
            const auto it = std::find_if(lot.Hits.begin(),lot.Hits.end(),[&](const auto& hit){return hit.Id==id;});
            require(it!=lot.Hits.end(), "all four speed controls must be visible");
            const auto target = it->R;
            require(target.X>=0 && target.Y>=0 && target.Right()<=app.Bottom.Width &&
                    target.Bottom()<=app.Bottom.Height, "speed hit must be fully on the touch screen");
            for (int x = target.X; x < target.Right(); ++x)
                require(lot.HitAt(x,target.Y+target.H/2)==id, "speed controls must not overlap");
            touch16(app,target.X+target.W/2,target.Y+target.H/2);
            require(app.Speed==speed, "touch must select each visible speed");
            if (speed==0) pauseButton=target;
        }
        touch16(app,pauseButton.X+pauseButton.W/2,pauseButton.Y+pauseButton.H/2);
        require(app.Speed==3,"touching Pause again should resume the last speed");
    }
    app.Speed = 1;
    for (auto mode : {LotScreen::Mode::Buy,LotScreen::Mode::Build,LotScreen::Mode::Options}) {
        lot.SetMode(mode);
        draw();
        require(lot.ShowsPauseLabel() && lot.EffectiveSpeed()==0 && app.Speed==1,
                "editing should show the pause caption without changing the selected speed");
        require(matches() >= long(ink.size()/4), "edit mode did not draw the same Japanese caption");
    }
    lot.SetMode(LotScreen::Mode::Live);
    draw();
    require(!lot.ShowsPauseLabel() && matches() < long(ink.size()/4),
            "resuming the occupied lot should hide the caption");
    std::cout << "PASS live and editor pause caption, Japanese ink " << ink.size()
              << (desktop ? ", PC" : ", compact touch speeds 0–3") << '\n';
    return 0;
}

static void captureBuildHud(const Canvas& canvas, const char* name) {
    const char* captures = std::getenv("ODH_BUILD_HUD_CAPTURE");
    if (!captures) return;
    std::ofstream out(std::filesystem::path(captures) / name, std::ios::binary);
    out << "P6\n" << canvas.Width << ' ' << canvas.Height << "\n255\n";
    for (uint32_t pixel : canvas.Px) {
        out.put(char(pixel));
        out.put(char(pixel >> 8));
        out.put(char(pixel >> 16));
    }
    require(bool(out), "Could not write the Build HUD capture");
}

static int buildHud(App& app, LotSession& session, bool desktop, bool portable) {
    auto& lot = *app.Lot();
    auto& build = *lot.Build;
    app.Speed = 0;
    CheatState::Get().Sweep = false; // Do not let setup notices own these pointer gestures.
    app.Front()->Settings().EdgeScrolling = false;
    if (desktop) {
        AppInput f3;
        f3.DesktopAction = DesktopCommand::Build;
        app.Frame(f3, 0);
    } else lot.SetMode(LotScreen::Mode::Build);
    require(lot.CurrentMode == LotScreen::Mode::Build && lot.EffectiveSpeed() == 0,
            "Build must pause the occupied lot through its normal mode entry");
    build.SetTool(UIBuildMode::Tool::Terrain);
    const auto selectTool = [&](int index) {
        const auto tool = std::find_if(build.SubTools.begin(), build.SubTools.end(),
                                       [&](const auto& entry) { return entry.Id == index; });
        require(tool != build.SubTools.end(), "Fixture needs the terrain subtool");
        require(build.SelectSub(int(tool - build.SubTools.begin())), "Terrain subtool could not be armed");
    };
    const auto hit = [&](const std::string& id) {
        const auto found = std::find_if(lot.Hits.begin(), lot.Hits.end(), [&](const auto& target) {
            return target.Id == id;
        });
        return found != lot.Hits.end() ? found->R : Rect{};
    };
    selectTool(1);
    Canvas overlay(app.Top.Width, app.Top.Height);
    overlay.Clear(RGBA(4, 9, 21));
    const auto blank = overlay.Px;
    build.DrawTop(overlay);
    app.Frame(AppInput{}, 400); // Let the ordinary mode crossfade finish before comparing pixels.
    captureBuildHud(app.Top, "terrain-selected.ppm");
    require((overlay.Px == blank) == desktop, "The terrain card belongs only to the compact viewport");
    if (!desktop) {
        const auto card = [&] {
            overlay.Clear(RGBA(4, 9, 21));
            build.DrawTop(overlay);
            return overlay.Px;
        };
        const auto open = [&](int id) {
            selectTool(id);
            frame16(app);
            require(hit("terrain_help_next").W > 0 && !hit("terrain_help_prev").W,
                    "An authored terrain guide must open on its first page");
        };
        for (int id : {0,1,2,3}) {
            open(id);
            const int selected = build.SubSelection;
            require((hit("draw_shift").W > 0) == (id != 2),
                    "Only terrain tools that act on Invert should display it");
            const auto first = card();
            button16(app, BTN_RIGHT);
            require(card() != first && hit("terrain_help_prev").W > 0,
                    "D-pad must reach the rest of the authored terrain guide");
            const auto previous = hit("terrain_help_prev");
            touch16(app, previous.X + previous.W / 2, previous.Y + previous.H / 2);
            require(card() == first && build.SubSelection == selected && build.Control,
                    "Paging by touch must retain the active compact terrain tool");
        }
        open(1);
        const auto brush = build.SubSelection;
        const auto authored = build.SubTools[size_t(brush)].Desc;
        const auto lastPage = [&](const char* tail) {
            build.SubTools[size_t(brush)].Desc = authored + "\r" + std::string(500, 'A') + "\r" + tail;
            open(1);
            int pages = 1;
            while (hit("terrain_help_next").W > 0 && pages < 100) {
                button16(app, BTN_RIGHT);
                ++pages;
            }
            require(pages > 2 && pages < 100 && build.SubSelection == brush && build.Control,
                    "The final guide page must remain reachable without losing the brush");
            const auto last = card();
            button16(app, BTN_RIGHT);
            require(card() == last, "Advancing beyond the final terrain page must be inert");
            return last;
        };
        require(lastPage("TAIL ONE") != lastPage("TAIL TWO"),
                "The last page must paint different text beyond the authored paragraph and long token");
        build.SubTools[size_t(brush)].Desc = authored;
        open(1);
        button16(app, BTN_RIGHT);
        captureBuildHud(app.Top, "terrain-help-page-2.ppm");
        lot.SetMode(LotScreen::Mode::Buy);
        frame16(app);
        require(!hit("terrain_help_prev").W && !hit("terrain_help_next").W,
                "Terrain help controls must disappear after changing modes");
        std::cout << "PASS compact selected terrain card retained, D-pad and touch pages reach full text\n";
        return 0;
    }

    const auto button = hit("sub" + std::to_string(build.SubSelection));
    require(button.W > 0, "The selected terrain subtool lost its panel target");
    const auto& tool = build.SubTools[size_t(build.SubSelection)];
    require(!tool.Desc.empty() && UIGraphics::Get().Image(tool.Popup), "Fixture needs real terrain help art and text");
    AppInput hover;
    hover.DesktopPointer = true;
    hover.TouchX = button.X + button.W / 2;
    hover.TouchY = button.Y + button.H / 2;
    app.Frame(hover, 0);
    const auto beforeHelp = app.Top.Px;
    std::this_thread::sleep_for(std::chrono::milliseconds(550));
    app.Frame(hover, 0);
    require(!app.DrawnFrame().modal, "The terrain help fixture must stay on the lot HUD");
    require(app.Top.Px != beforeHelp, "The desktop terrain help did not open from panel hover");
    captureBuildHud(app.Top, "terrain-help.ppm");

    selectTool(2);
    app.Frame(AppInput{}, 0);
    require(!hit("build_modifier_area").W && !hit("build_modifier_erase").W,
            "Desktop Level Terrain has no invert modifier");
    require(!lot.HasContinuousTerrainTool(), "Level Terrain must keep the ordinary rectangle gesture");
    selectTool(1);
    app.Frame(AppInput{}, 0);
    const auto invert = hit("build_modifier_area");
    require((invert.W > 0) == portable && !hit("build_modifier_erase").W,
            "Lower Terrain must offer Shift inversion only to portable SDL input");

    session.SetBudget(10000);
    const auto funds = session.Budget();
    auto* arch = session.Context()->Architecture();
    const auto start = arch->Terrain->Heights;
    if (portable) {
        const int x = invert.X + invert.W / 2, y = invert.Y + invert.H / 2;
        require(lot.HitAt(x,y) == "build_modifier_area", "Another HUD control captured Invert");
        click(app, x, y);
        require(build.Shift && !build.Erase, "Invert must arm the Shift modifier and leave Ctrl off");
    }
    const auto edit = [&](AppInput pointer) {
        pointer.DesktopPointer = true;
        pointer.TouchDown = pointer.Touching = true;
        app.Frame(pointer, 0);
        pointer.TouchDown = pointer.Touching = false;
        pointer.TouchUp = true;
        app.Frame(pointer, 0);
    };
    AppInput point;
    for (int y = 100; y < app.Top.Height - 145 && arch->Terrain->Heights == start; y += 29) {
        for (int x = 45; x < app.Top.Width - 45 && arch->Terrain->Heights == start; x += 31) {
            point.TouchX = x;
            point.TouchY = y;
            point.DesktopShift = !portable;
            edit(point);
        }
    }
    auto delta = [&] {
        const auto& current = arch->Terrain->Heights;
        const auto changed = std::mismatch(start.begin(), start.end(), current.begin());
        return changed.first == start.end() ? 0 : int(*changed.second) - int(*changed.first);
    };
    require(delta() == 10, "Invert Lower Terrain must raise the clicked vertex by one step");
    const auto raised = arch->Terrain->Heights;
    if (portable) click(app, invert.X + invert.W / 2, invert.Y + invert.H / 2);
    point.DesktopShift = false;
    edit(point);
    require(arch->Terrain->Heights == start, "Lower Terrain must lower the raised vertex when inversion is off");
    require(build.Tap("build_undo") && arch->Terrain->Heights == raised &&
            build.Tap("build_undo") && arch->Terrain->Heights == start && session.Budget() == funds,
            "The two terrain edits must be independently undoable, including their budget changes");
    if (portable) {
        require(lot.HasContinuousTerrainTool(), "Lower Terrain must accept a sustained portable touch");
        const auto hold = [&](uint32_t pressDelay) {
            auto contact = point;
            contact.DesktopPointer = contact.DesktopShift = contact.TouchDown = contact.Touching = true;
            contact.TerrainPressDelayMs = pressDelay;
            app.Frame(contact, 16);
            require(delta() == 10, "A terrain hold must apply its first step on press");
            contact.TouchDown = false;
            contact.TerrainPressDelayMs = 0;
            for (uint32_t elapsed = pressDelay; elapsed < 432; elapsed += 16) app.Frame(contact, 16);
            require(delta() == 20, "A stationary terrain hold must repeat at the PC threshold");
            contact.Touching = false;
            contact.TouchUp = true;
            app.Frame(contact, 16);
            require(build.Tap("build_undo") && arch->Terrain->Heights == start && session.Budget() == funds,
                    "A repeated terrain stroke must undo as one edit");
        };
        hold(0);
        hold(120);
        selectTool(3);
        require(lot.HasContinuousTerrainTool(), "Grass must accept a sustained portable touch");
    }
    for (int category = 0; category < int(UIBuildMode::Tool::Count); ++category) {
        const auto target = hit("tool" + std::to_string(category));
        require(target.W > 0, "A Build category lost its panel target");
        if (build.CurrentTool != UIBuildMode::Tool(category))
            click(app, target.X + target.W / 2, target.Y + target.H / 2);
        require(build.CurrentTool == UIBuildMode::Tool(category), "The Build category did not open");
        const auto toolMode = build.CurrentTool;
        if (toolMode == UIBuildMode::Tool::Terrain || toolMode == UIBuildMode::Tool::Hand ||
            toolMode == UIBuildMode::Tool::Roof)
            require(hit("sub0").W > 0, "Build lost its subtool group");
        else
            require(!build.Current.empty() && hit("bitem0").W > 0, "Build lost its catalogue");
        require(!hit("draw_done").W, "The compact drawing toolbar leaked into the desktop HUD");
    }
    AppInput f2;
    f2.DesktopAction = DesktopCommand::Buy;
    app.Frame(f2, 0);
    require(lot.CurrentMode == LotScreen::Mode::Buy, "F2 did not return to Buy");
    app.Frame(AppInput{},400);
    captureBuildHud(app.Top, "buy.ppm");
    app.Frame(AppInput{}, 0);
    require(!hit("build_modifier_area").W && !hit("build_modifier_erase").W,
            "Terrain controls must disappear in Buy");
    std::cout << "PASS desktop terrain help, opposite strokes and undo, modifiers cleared in Buy; portable=" << portable << '\n';
    return 0;
}

static int editorPauseLayout(App& app, bool portable) {
    int mapX = 0, mapY = 0;
    for (int i = 0; i < 240 && !app.ScriptHousePos(69, mapX, mapY); ++i) app.Frame(AppInput{}, 0);
    require(app.ScriptHousePos(69, mapX, mapY), "Editor fixture did not finish opening the neighborhood");
    LotSession editor;
    std::string error;
    Canvas frame(app.Top.Width, app.Top.Height);
    if (!editor.Load(21, frame.Width, frame.Height, 0, error)) throw std::runtime_error(error);
    require(editor.IsPublicEditor() && !editor.CanEnterLive(), "House 21 must open as a public editor");
    editor.Dialogs.clear();
    LotScreen hud(&editor, nullptr, &frame, &frame, true);
    hud.PortableControls = portable;
    const auto draw = [&](double time, DesktopCommand action = DesktopCommand::None) {
        AppInput input;
        input.DesktopAction = action;
        hud.Input(input, 0, time);
        editor.Draw();
        hud.Draw();
    };
    draw(0, DesktopCommand::Build);
    require(hud.CurrentMode == LotScreen::Mode::Build && hud.ShowsPauseLabel(), "Editor must show its entry pause caption");
    const auto entering = frame.Px;
    captureBuildHud(frame, "public-build-entry.ppm");
    draw(3100);
    require(!hud.ShowsPauseLabel() && hud.EffectiveSpeed() == 0, "Editor caption must expire without unpausing");
    captureBuildHud(frame, "public-build-idle.ppm");
    const auto count = std::inner_product(entering.begin(), entering.begin() + size_t(frame.Width) * 95,
        frame.Px.begin(), 0, std::plus<>(), std::not_equal_to<>());
    require(count > 20, "Editor entry caption did not draw");
    const int badgeWidth = front::TextWidthUTF8(front::TS1Size::S12,
        GameText::Get().UIUTF8(148,0,"Paused")) + 8;
    for (int y = 4; y < 25; ++y)
        for (int x = frame.Width - badgeWidth - 4; x < frame.Width - 4; ++x) {
            const size_t i = size_t(y) * frame.Width + x;
            require(frame.Px[i] == entering[i], "The public editor drew a second compact pause badge");
        }
    draw(3200, DesktopCommand::Buy);
    require(hud.CurrentMode == LotScreen::Mode::Buy && hud.ShowsPauseLabel(), "Changing editor mode must renew the caption");
    draw(6300);
    require(!hud.ShowsPauseLabel() && hud.EffectiveSpeed() == 0, "Renewed caption must expire in Buy");
    draw(6400, DesktopCommand::Options);
    draw(9500);
    require(hud.ShowsPauseLabel() && hud.EffectiveSpeed() == 0, "Options must sustain the editor caption");
    std::cout << "PASS public editor pause caption expiry, renewal and Options; portable=" << portable << '\n';
    return 0;
}

static int desktopExpansionDetail(App& app, LotSession& session, bool portable, uint8_t language) {
    using PD = FSO::SimAntics::Model::VMPersonDataVariable;
    auto& actor=fixtureAdult(session);
    session.Select(session.IndexOfFamily(&actor));
    app.Speed=0;
    auto& lot=*app.Lot();
    lot.Live->Expanded=true;
    auto draw=[&] { app.Frame(AppInput{},0); };
    auto hit=[&](std::string_view id) {
        auto button=std::find_if(lot.Hits.begin(),lot.Hits.end(),[&](const auto& item){return item.Id==id;});
        return button==lot.Hits.end()?Rect{}:button->R;
    };
    auto tap=[&](std::string_view id) {
        const auto box=hit(id);
        require(box.W>0,std::string(id).c_str());
        require(lot.HitAt(box.X+box.W/2,box.Y+box.H/2)==id, "desktop expansion control is obscured");
        // Keep the fixture paused while driving each press and release.
        // House 69 otherwise schedules a notice unrelated to this HUD flow.
        session.Dialogs.clear();
        click(app,box.X+box.W/2,box.Y+box.H/2);
        draw();
    };
    auto noCompactDetail=[&] {
        return std::none_of(lot.Hits.begin(),lot.Hits.end(),[](const auto& item){
            return item.Id.rfind("compact_detail_",0)==0;
        });
    };
    auto& content=*FSO::Content::Content::Get();
    auto& neighborhood=*content.Neighborhood;
    auto& items=neighborhood.InitInventoryForNID(actor.GetPersonData(PD::NeighborId));
    items.clear();
    auto add=[&](int type,uint32_t guid) {
        auto& item=items.emplace_back();
        item.Type=type; item.GUID=guid; item.Count=2;
    };
    auto& catalog=UICatalog::Get();
    if(!catalog.Ready())catalog.Init(content.CacheDir);
    uint32_t gift=0;
    for(int category=0;category<8 && !gift;++category) {
        for(const auto* object:catalog.ByFunction(category,-1)) {
            const bool sorts_after_fixture_items=object->GUID>=0x7fff0000u && object->GUID<0x80000000u;
            const auto text=original::ReadInventoryCatalogText(content.WorldObjects->Get(object->GUID,true));
            if(text.name.empty() || text.description.empty() || sorts_after_fixture_items)continue;
            gift=object->GUID;
            break;
        }
    }
    require(gift!=0,"fixture needs a real gift detail from the catalog");
    add(0,gift);
    for(uint32_t i=0;i<12;++i)add(0,0x7fff0000u+i); // Missing object assets.
    add(7,0x99E81BECu);
    draw();
    tap("tab_inv");
    require(noCompactDetail() && hit("pc_inv_item0").W>0 && hit("pc_inv_next").W>0,
            "single-screen Inventory must expose the desktop grid, item and pager");
    tap("pc_inv_item1");
    require(!hit("pc_inv_close").W && noCompactDetail(),"unresolved gift must not draw an empty detail");
    tap("pc_inv_item0");
    require(hit("pc_inv_close").W>0,"desktop gift detail should open");
    tap("pc_inv_close");
    require(!hit("pc_inv_close").W,"desktop gift detail should close");
    tap("pc_inv_next");
    require(!hit("pc_inv_item0").W && hit("pc_inv_prev").W>0,"desktop gift page did not advance");
    tap("pc_inv_prev");
    tap("pc_inv_sort1");
    require(!hit("pc_inv_item0").W && hit("pc_inv_item13").W>0 && !hit("pc_inv_prev").W,
            "desktop magic filter must reset the page and show the magic item");

    actor.SetPersonData(PD::JobType,0);
    actor.SetPersonData(PD(80),400);
    actor.SetPersonData(PD(81),2);
    tap("tab_job");
    require(noCompactDetail() && hit("pc_fame_level").W>0,"single-screen Fame must expose its desktop detail");
    tap("pc_fame_level");
    require(hit("pc_fame_close").W>0,"desktop Fame detail should open");
    tap("pc_fame_close");
    require(!hit("pc_fame_close").W,"desktop Fame detail should close");

    auto partial=original::CaptureDesktopFame(session);
    partial.title.reset();
    partial.level_title.reset();
    require(partial.level_description && !partial.level_description->empty(),
            "fixture needs the authored Fame description");
    Canvas incomplete(app.UI().Width,app.UI().Height);
    original::DesktopFameSelection detail;
    detail.Reconcile(partial);
    detail.level_open=true;
    lot.Hits.clear();
    require(original::DrawDesktopFame(incomplete,lot,partial,detail) && hit("pc_fame_close").W>0,
            "missing Fame headings must leave the authored description open");
    std::cout<<"PASS desktop Inventory and Fame language="<<int(language)<<" portable="<<portable<<'\n';
    return 0;
}

static int liveWorkDetail(App& app, LotSession& session, bool desktop) {
    using PD = FSO::SimAntics::Model::VMPersonDataVariable;
    auto& actor = fixtureAdult(session);
    session.Select(session.IndexOfFamily(&actor));
    app.Speed = 0;
    actor.SetPersonData(PD::PersonsAge,27);
    actor.SetPersonData(PD::JobType,1);
    actor.SetPersonData(PD::JobPromotionLevel,1);
    actor.SetPersonData(PD(80),0);
    auto& lot = *app.Lot();
    const auto draw = [&] { app.Frame(AppInput{},0); };
    const auto hit = [&](const std::string& name) {
        return std::find_if(lot.Hits.begin(),lot.Hits.end(),[&](const auto& item){return item.Id==name;});
    };
    const auto visible = [&](const char* id) { return hit(id)!=lot.Hits.end(); };
    const auto tap = [&](const char* id) {
        const auto button = hit(id);
        require(button!=lot.Hits.end(),id);
        const auto target = button->R;
        if (desktop) click(app,target.X+target.W/2,target.Y+target.H/2);
        else touch16(app,target.X+target.W/2,target.Y+target.H/2);
        draw();
    };
    lot.Live->Expanded = true;
    draw();
    tap("tab_job");
    const auto* career = desktop ? "pc_career_info0" : "compact_detail_career";
    const auto* closeCareer = desktop ? "pc_career_close" : "compact_detail_close";
    tap(career);
    require(visible(closeCareer),"tap must present the initial career detail");
    actor.SetPersonData(PD::JobPerformance,10);
    draw();
    require(visible(closeCareer),"performance change alone must leave career detail open");
    actor.SetPersonData(PD::JobPromotionLevel,2);
    draw();
    require(!visible(closeCareer),"a change of career level must dismiss the old detail");
    tap(career);
    require(visible(closeCareer),"promoted career must reopen");
    tap(closeCareer);
    actor.SetPersonData(PD::JobType,0);
    actor.SetPersonData(PD(80),50);
    actor.SetPersonData(PD(81),2);
    draw();
    tap(desktop ? "pc_fame_level" : "compact_detail_fame");
    const auto* closeFame = desktop ? "pc_fame_close" : "compact_detail_close";
    require(visible(closeFame),"open Fame detail at rank two");
    const auto& canvas = app.UI();
    const auto before = canvas.Px;
    actor.SetPersonData(PD(81),4);
    draw();
    require(visible(closeFame),"Fame detail should stay open on a change of rank");
    size_t changed = 0;
    for (size_t i = 0; i < before.size(); ++i) changed += before[i]!=canvas.Px[i];
    require(changed > 100,"Fame detail must redraw the new content and art");
    if (!desktop) {
        const auto snapshot = original::CaptureDesktopFame(session);
        require(snapshot.level_title && snapshot.level_title!=snapshot.level_name, "distinct Fame detail and grid labels");
        const auto close = hit(closeFame)->R;
        size_t artDelta = 0;
        for (int y=close.Bottom();y<lot.PanelRect.Bottom()-22;++y) {
            for (int x=lot.PanelRect.Right()-68;x<lot.PanelRect.Right()-8;++x) {
                const auto i=size_t(y)*canvas.Width+x;
                artDelta += before[i]!=canvas.Px[i];
            }
        }
        require(artDelta>80,"rank change must update the preview independently of text");
        Canvas label(app.Bottom.Width,app.Bottom.Height);
        const int left = lot.PanelRect.X+6;
        const auto heading = front::WrapUTF8(FontId::Bold,*snapshot.level_title,lot.PanelRect.W-34);
        size_t ink = 0;
        for (size_t row=0;row<heading.size();++row)
            front::TextUTF8(label,FontId::Bold,left,close.Y+2+int(row)*LineHeight(FontId::Bold),
                            heading[row],theme::TextBright);
        for (size_t i=0;i<label.Px.size();++i) {
            if (label.Px[i]!=theme::TextBright) continue;
            ++ink;
            require(canvas.Px[i]==theme::TextBright,"compact Fame heading must match the PC's detail title");
        }
        require(ink>=20,"expected the rendered Fame heading");
        const auto after = canvas.Px;
        tap(closeFame);
        tap("compact_detail_fame");
        require(after==canvas.Px,"refresh and reopening must produce the same rank, description and preview");
        std::cout << "Fame preview changed pixels " << artDelta << '\n';
    }
    auto& neighborhood=*FSO::Content::Content::Get()->Neighborhood;
    const auto neighbor=actor.GetPersonData(PD::NeighborId);
    auto* resident=neighborhood.GetNeighborByID(neighbor);
    require(resident && neighborhood.Neighbors,"fixture needs the resident's neighborhood record");
    using Neighbor=FSO::Files::Formats::IFF::Chunks::Neighbour;
    Neighbor* external=nullptr;
    for (auto& candidate:neighborhood.Neighbors->Entries) {
        if (!candidate || candidate->NeighbourID==neighbor || candidate->Unknown1==0 ||
            candidate->PersonData.size()<=81 || !candidate->PersonData[61] ||
            candidate->PersonData[61]==resident->PersonData[61]) continue;
        resident->Relationships[candidate->NeighbourID]={100};
        candidate->Relationships[neighbor]={100};
        candidate->PersonData[81]=0;
        const auto total=neighborhood.GetFriendFameInHalfStars(neighbor);
        candidate->PersonData[81]=8;
        const bool counts=neighborhood.GetFriendFameInHalfStars(neighbor)==total+8;
        candidate->PersonData[81]=0;
        if (counts) { external=candidate.get(); break; }
    }
    require(external,"fixture needs a mutual friend outside the household");
    const auto baseStars=neighborhood.GetFriendFameInHalfStars(neighbor);
    if (!desktop) {
        int pages=0;
        while (visible("compact_detail_next") && pages++<24) tap("compact_detail_next");
        require(!visible("compact_detail_next") && visible("compact_detail_prev"),
                "fixture must expose the friends line on a scrolled Fame card");
    }
    draw();
    Rect friendRegion, previewRegion;
    if (desktop) {
        const auto desktopFame=original::DesktopOriginalFameLayout(canvas.Width,canvas.Height,14);
        require(desktopFame.has_value(),"native PC Fame layout");
        friendRegion=desktopFame->friends;
    } else {
        const auto panel=lot.PanelRect;
        friendRegion=Rect(panel.X+8,panel.Y+69,panel.W-84,panel.H-91);
        previewRegion=Rect(panel.Right()-68,panel.Y+69,60,panel.H-91);
    }
    const auto delta=[&](const auto& frame,const Rect& area) {
        size_t pixels=0;
        for (int y=area.Y;y<area.Bottom();++y) {
            for (int x=area.X;x<area.Right();++x) {
                const auto i=size_t(y)*canvas.Width+x;
                pixels+=frame[i]!=canvas.Px[i];
            }
        }
        return pixels;
    };
    const auto unchanged=canvas.Px;
    const auto warmIO=FSO::Files::FilePool::Stats;
    draw();
    require(delta(unchanged,friendRegion)==0,"control Fame frame must be stable");
    external->PersonData[81]=8;
    draw();
    const auto increased=delta(unchanged,friendRegion);
    require(increased>20 && delta(unchanged,previewRegion)==0 &&
            actor.GetPersonData(PD(81))==4 && visible(closeFame) &&
            neighborhood.GetFriendFameInHalfStars(neighbor)==baseStars+8,
            "friend gains must update the visible number without refreshing the rank preview");
    if (!desktop) require(visible("compact_detail_prev"),"friend gains must retain scroll");
    external->PersonData[81]=0;
    draw();
    require(delta(unchanged,friendRegion)==0 && delta(unchanged,previewRegion)==0 && visible(closeFame),
            "friend losses must restore the previous display with the same rank and scroll");
    const auto afterIO=FSO::Files::FilePool::Stats;
    if (!desktop) require(afterIO.Opens==warmIO.Opens && afterIO.Reads==warmIO.Reads,
                          "updating a warm compact Fame card should not load artwork or read resources");
    std::cout<<"PASS same-rank friend stars "<<baseStars<<" -> "<<baseStars+8<<" -> "<<baseStars
             <<", changed pixels "<<increased<<'\n';
    actor.SetPersonData(PD(80),0);
    draw();
    require(!visible(closeFame) && visible(career),"ineligible Sim must see Career without a stale Fame detail");
    std::cout << "PASS career lifetime and live Fame update, changed pixels " << changed << '\n';
    return 0;
}

static int spellbookParity(App& app, LotSession& lot) {
    using FSO::SimAntics::Engine::Utils::VMTS1Travel;
    using FSO::SimAntics::Model::VMPersonDataVariable;
    using namespace FSO::SimAntics::Primitives;
    using namespace FSO::LotView::Model;
    app.Speed = 0;
    auto& actor = fixtureAdult(lot);
    const auto findController = [&]() {
        for (auto* entity : lot.VM()->Entities)
            if (entity && !entity->Dead && entity->Object && entity->Object->OBJ &&
                entity->Object->OBJ->GUID == VMTS1Travel::MAGIC_CONTROLLER_GUID) return entity;
        return static_cast<FSO::SimAntics::VMEntity*>(nullptr);
    };
    auto* magic = findController();
    if (!magic) {
        lot.Context()->CreateObjectInstance(VMTS1Travel::MAGIC_CONTROLLER_GUID,
                                            LotTilePos::OUT_OF_WORLD, Direction::NORTH, true);
        magic = findController();
    }
    require(magic, "Fixture could not load MagicMasterSpells");
    for (int bank = 0; bank < 3; ++bank) magic->SetAttribute(bank, 0);
    const auto checkSources = [&](size_t count) {
        const auto desktop = front::ReadSpellbook(lot, actor.ObjectID, true);
        const auto& compact = front::ReadSpellbook(lot, actor.ObjectID, false);
        require(compact.rows.size() == count && desktop.rows.size() == count, "Age selection returned the wrong recipe count");
        require(!compact.caption.empty() && !compact.page.empty() && compact.caption == desktop.caption,
                "Book captions did not use the same localized resources");
        for (size_t i = 0; i < count; ++i) {
            const auto& pc = desktop.rows[i];
            const auto& small = compact.rows[i];
            require(pc.recipe == small.recipe && pc.title == small.title && pc.description == small.description &&
                    pc.known == small.known && pc.art == small.art, "Book order, art or text diverged");
            require(!small.title.empty() && !small.description.empty(), "Book entry is missing localized text");
            for (size_t slot = 0; slot < 3; ++slot)
                require(pc.ingredients[slot].guid && pc.ingredients[slot].guid == small.ingredients[slot].guid &&
                        pc.ingredients[slot].name == small.ingredients[slot].name, "Book ingredient order diverged");
        }
        return compact.rows;
    };
    require(actor.SetPersonData(VMPersonDataVariable::PersonsAge, 27), "Could not prepare adult");
    const auto adult = checkSources(21);
    require(!adult.front().known, "Adult discovery leaked from other progress");
    const int firstAdult = adult.front().recipe;
    const auto open = [&] {
        auto answer = std::make_shared<VMDialogResult>();
        answer->Type = VMDialogType::TS1Spellbook;
        actor.Thread->BlockingState = answer;
        PendingDialog prompt;
        prompt.Block = true;
        prompt.Type = uint8_t(answer->Type);
        prompt.CallerID = prompt.AvatarID = actor.ObjectID;
        lot.Dialogs.push_back(std::move(prompt));
        frame16(app);
        require(app.DrawnFrame().modal && lot.Dialogs.size() == 1, "Spellbook did not open");
        return answer;
    };
    const int panelX = (app.Top.Width - 600) / 2;
    const int panelY = std::max(0, (app.Top.Height - 600) / 2 + 10);
    const int closeX = app.IsDesktop() ? panelX + 525 : 160;
    const int closeY = app.IsDesktop() ? panelY + 345 : 217;
    const auto pageLabel = [&] {
        const Canvas& canvas = app.IsDesktop() ? app.Top : app.Bottom;
        const Rect box = app.IsDesktop() ? Rect(panelX+208,panelY+330,114,33) : Rect(120,10,80,18);
        std::vector<uint32_t> pixels;
        for (int y = box.Y; y < box.Bottom(); ++y) {
            const auto row = canvas.Px.begin() + y * canvas.Width;
            pixels.insert(pixels.end(),row+box.X,row+box.Right());
        }
        return pixels;
    };
    auto answer = open();
    const auto unknownAdult = app.Top.Px;
    magic->SetAttribute(firstAdult > 15 ? 1 : 0, int16_t(1u << (firstAdult > 15 ? firstAdult - 16 : firstAdult - 1)));
    frame16(app);
    const auto adultKnown = checkSources(21);
    require(adultKnown.front().known && adultKnown.front().title != adult.front().title &&
            adultKnown.front().description != adult.front().description && app.Top.Px != unknownAdult,
            "The adult recipe did not reveal its original text");
    const auto firstAdultPage = pageLabel();
    button16(app, BTN_RIGHT);
    const auto secondAdultPage = pageLabel();
    button16(app, BTN_RIGHT);
    const auto thirdAdultPage = pageLabel();
    require(firstAdultPage != secondAdultPage && secondAdultPage != thirdAdultPage,
            "The first three spellbook pages need distinct numbers");
    button16(app, BTN_LEFT);
    button16(app, BTN_LEFT);
    const auto turnWithTap = [&](int x, uint32_t direction) {
        const auto before = pageLabel();
        AppInput tap;
        tap.DesktopPointer = app.IsDesktop();
        tap.TouchX = x;
        tap.TouchY = closeY;
        tap.TouchDown = tap.Touching = true;
        app.Frame(tap,0);
        require(pageLabel() == before, "The spellbook moved before the tap was released");
        tap.TouchDown = tap.Touching = false;
        tap.TouchUp = true;
        tap.Down = direction;
        app.Frame(tap,0);
        require(!answer->Responded && lot.Dialogs.size() == 1, "Page navigation responded to the VM");
    };
    turnWithTap(app.IsDesktop() ? panelX+370 : 265, BTN_RIGHT);
    require(pageLabel() == thirdAdultPage, "Right and a completed Next tap must each advance once");
    turnWithTap(app.IsDesktop() ? panelX+100 : 50, BTN_LEFT);
    require(pageLabel() == firstAdultPage, "Left and a completed Back tap must each go back once");
    turnWithTap(app.IsDesktop() ? panelX+370 : 265, BTN_LEFT);
    require(pageLabel() == secondAdultPage, "Left must clamp at page one before the completed Next tap");
    button16(app, BTN_LEFT);
    button16(app, BTN_LEFT | BTN_RIGHT);
    require(pageLabel() == secondAdultPage, "Left at the first page must clamp before processing Right");

    AppInput heldBack;
    heldBack.DesktopPointer = app.IsDesktop();
    heldBack.TouchX = app.IsDesktop() ? panelX+100 : 50;
    heldBack.TouchY = closeY;
    heldBack.TouchDown = heldBack.Touching = true;
    app.Frame(heldBack,0);
    heldBack.TouchDown = false;
    heldBack.Down = BTN_LEFT;
    app.Frame(heldBack,0);
    require(pageLabel() == firstAdultPage, "Holding Back must still allow navigation to the start");
    heldBack.Touching = false;
    heldBack.TouchUp = true;
    heldBack.Down = BTN_RIGHT;
    app.Frame(heldBack,0);
    require(pageLabel() == firstAdultPage && !answer->Responded,
            "A held Back tap must still apply after the same-frame key re-enables it");
    turnWithTap(heldBack.TouchX, BTN_RIGHT);
    require(pageLabel() == firstAdultPage && !answer->Responded,
            "Back must clamp when applied, even if it was disabled at the start of the touch");

    for (int step=0; step<12; ++step) button16(app, BTN_RIGHT);
    const auto lastAdultPage = pageLabel();
    turnWithTap(app.IsDesktop() ? panelX+370 : 265, BTN_LEFT);
    require(pageLabel() == lastAdultPage && !answer->Responded,
            "Next at the end must run after Left and restore the last page");
    button16(app, BTN_B);
    require(answer->Responded && lot.Dialogs.empty(), "Could not close the adult book");

    constexpr int detailedRecipe = 21;
    magic->SetAttribute(1, int16_t(1u << (detailedRecipe - 16)));
    answer = open();
    const auto& detailed = front::ReadSpellbook(lot, actor.ObjectID, app.IsDesktop());
    auto recipe = std::find_if(detailed.rows.begin(), detailed.rows.end(),
        [&](const auto& value) { return value.recipe == detailedRecipe && value.known; });
    require(recipe != detailed.rows.end(), "Expected the discovered adult recipe with a long description");
    const int recipeIndex = int(recipe - detailed.rows.begin());
    const int rowsPerPage = app.IsDesktop() ? 4 : 6;
    const int recipeRow = recipeIndex % rowsPerPage;
    for (int page = 0; page < recipeIndex / rowsPerPage; ++page) button16(app, BTN_RIGHT);
    const int recipeX = app.IsDesktop() ? panelX+115 : 100;
    const int recipeY = app.IsDesktop() ? panelY+52+recipeRow*68+30 : 33+recipeRow*24+10;
    const auto description = [&] {
        app.Frame({},0);
        const Rect area = app.IsDesktop() ? Rect(panelX+336,panelY+54,256,175)
                                          : Rect(23,72,app.Top.Width-174,app.Top.Height-92);
        std::vector<uint32_t> pixels;
        for (int y = area.Y; y < area.Bottom(); ++y) {
            const auto row = app.Top.Px.begin() + y * app.Top.Width;
            pixels.insert(pixels.end(),row+area.X,row+area.Right());
        }
        return pixels;
    };
    const auto tapRecipe = [&] {
        if (app.IsDesktop()) click16(app,recipeX,recipeY);
        else touch16(app,recipeX,recipeY);
    };
    tapRecipe();
    const auto beginning = description();
    AppInput scroll;
    if (app.IsDesktop()) scroll.WheelY = -4;
    else scroll.Down = BTN_Y;
    app.Frame(scroll,0);
    require(description() != beginning && !answer->Responded, "The discovered recipe should scroll independently");
    tapRecipe();
    require(description() == beginning && !answer->Responded,
            "Selecting the same recipe must reopen its description at the beginning");

    AppInput reselect;
    reselect.DesktopPointer = app.IsDesktop();
    reselect.TouchX = recipeX;
    reselect.TouchY = recipeY;
    reselect.TouchDown = reselect.Touching = true;
    app.Frame(reselect,0);
    reselect.TouchDown = reselect.Touching = false;
    reselect.TouchUp = true;
    if (app.IsDesktop()) reselect.WheelY = -1;
    else reselect.Down = BTN_Y;
    app.Frame(reselect,0);
    require(description() == beginning && !answer->Responded,
            "Reselecting the recipe must return to its start after same-frame scrolling");
    button16(app,BTN_B);
    require(answer->Responded && lot.Dialogs.empty(), "Could not close the detailed recipe");

    if (!app.IsDesktop()) {
        using namespace simapp::front;
        answer = open();
        const std::string ingredientName = "Four-Leaf Clover";
        const auto hasIngredient = [&](const auto& value) {
            return std::any_of(value.ingredients.begin(), value.ingredients.end(),
                               [&](const auto& ingredient) { return ingredient.name == ingredientName; });
        };
        const auto containing = std::find_if(adult.begin(), adult.end(), hasIngredient);
        require(containing != adult.end(), "The book fixture must provide Four-Leaf Clover");
        const int index = int(containing - adult.begin());
        for (int page = 0; page < index / rowsPerPage; ++page) button16(app, BTN_RIGHT);
        for (int row = 0; row < index % rowsPerPage; ++row) button16(app, BTN_DOWN);
        const auto ingredient = std::find_if(containing->ingredients.begin(), containing->ingredients.end(),
            [&](const auto& value) { return value.name == ingredientName; });
        const int slot = int(ingredient - containing->ingredients.begin());
        const int y = 135 + slot * ((app.Top.Height - 150) / int(containing->ingredients.size()));
        const int x = app.Top.Width - 124;
        const auto wrapped = WrapUTF8(TS1Size::S9, ingredientName, 102);
        require(wrapped.size() == 2, "The name fixture must exercise wrapping");
        const int lineHeight = TextH(TS1Size::S9) + 1;
        for (size_t line = 0; line < wrapped.size(); ++line) {
            Canvas expected;
            expected.Resize(102, lineHeight);
            TextUTF8(expected, TS1Size::S9, 0, 0, wrapped[line], theme::TextBright);
            int visibleInk = 0;
            for (int row = 0; row < expected.Height; ++row) {
                for (int column = 0; column < expected.Width; ++column) {
                    const bool isInk = expected.Px[row * expected.Width + column] == theme::TextBright;
                    const int target = (y + int(line) * lineHeight + row) * app.Top.Width + x + column;
                    require(isInk == (app.Top.Px[target] == theme::TextBright),
                            "The compact book did not draw the complete ingredient name");
                    visibleInk += isInk;
                }
            }
            require(visibleInk > 0, "The ingredient line comparison needs visible glyphs");
        }
        std::cout << "PASS compact-spellbook two complete ingredient lines match the rendered canvas\n";
        button16(app, BTN_B);
        require(answer->Responded && lot.Dialogs.empty(), "Could not close the ingredient fixture");
    }

    require(actor.SetPersonData(VMPersonDataVariable::PersonsAge, 12), "Could not prepare child");
    const auto child = checkSources(9);
    require(std::none_of(child.begin(), child.end(), [](const auto& row) { return row.known; }) &&
            child.front().art != adult.front().art, "Child book used adult art or discovery flags");
    answer = open();
    const auto unknownChild = app.Top.Px;
    const int firstChild = child.front().recipe;
    magic->SetAttribute(2, int16_t(1u << (firstChild - 1)));
    frame16(app);
    const auto childKnown = checkSources(9);
    require(childKnown.front().known && childKnown.front().title != child.front().title &&
            childKnown.front().description != child.front().description && app.Top.Px != unknownChild,
            "The child recipe did not reveal its original text");
    const auto firstPage = app.Top.Px;
    button16(app, BTN_RIGHT);
    require(!answer->Responded && app.Top.Px != firstPage, "The child book did not page through recipes");
    const auto secondPage = pageLabel();
    button16(app, BTN_A);
    require(!answer->Responded && lot.Dialogs.size() == 1 && pageLabel() == secondPage,
            "A must keep the selected page of the Spellbook open");
    AppInput back;
    back.DesktopPointer = app.IsDesktop();
    back.TouchX = app.IsDesktop() ? panelX + 100 : 50;
    back.TouchY = closeY;
    back.TouchDown = back.Touching = true;
    app.Frame(back,0);
    require(pageLabel() == secondPage, "Spellbook paged before the back button was released");
    back.TouchDown = back.Touching = false;
    back.TouchUp = true;
    app.Frame(back,0);
    require(pageLabel() != secondPage && !answer->Responded, "Completed back gesture should turn the page without closing");
    const auto selectedRecipe = [&] {
        app.Frame({},0);
        const Canvas& canvas = app.IsDesktop() ? app.Top : app.Bottom;
        const Rect sample = app.IsDesktop() ? Rect(panelX+48,panelY+52,240,272) : Rect(12,33,296,146);
        std::vector<uint32_t> pixels;
        for (int y = sample.Y; y < sample.Bottom(); ++y) {
            const auto row = canvas.Px.begin() + y * canvas.Width;
            pixels.insert(pixels.end(), row + sample.X, row + sample.Right());
        }
        return pixels;
    };
    AppInput secondRecipe;
    secondRecipe.DesktopPointer = app.IsDesktop();
    secondRecipe.TouchX = app.IsDesktop() ? panelX+110 : 100;
    secondRecipe.TouchY = app.IsDesktop() ? panelY+144 : 62;
    const auto selectSecond = [&](bool whileTurning) {
        secondRecipe.TouchDown = secondRecipe.Touching = true;
        secondRecipe.TouchUp = false;
        app.Frame(secondRecipe,0);
        secondRecipe.TouchDown = false;
        if (whileTurning) {
            secondRecipe.Down = BTN_RIGHT;
            app.Frame(secondRecipe,0);
            secondRecipe.Down = 0;
        }
        secondRecipe.Touching = false;
        secondRecipe.TouchUp = true;
        app.Frame(secondRecipe,0);
        require(pageLabel() == secondPage && !answer->Responded, "Selecting a recipe closed or paged the Spellbook");
        return selectedRecipe();
    };
    button16(app, BTN_RIGHT);
    const auto defaultSecondPage = selectedRecipe();
    const auto clickedSecond = selectSecond(false);
    require(clickedSecond != defaultSecondPage, "The two rows on the second page need distinct output");
    button16(app, BTN_LEFT);
    require(selectSecond(true) == clickedSecond,
            "Releasing on the same visible row must select it after a direction changes the page");
    for (int ending = 0; ending < 4; ++ending) {
        AppInput touch;
        touch.DesktopPointer = app.IsDesktop();
        touch.TouchX = closeX;
        touch.TouchY = closeY;
        touch.TouchDown = touch.Touching = true;
        app.Frame(touch, 0);
        require(!answer->Responded && lot.Dialogs.size() == 1, "Spellbook responded to an unfinished press");
        touch.TouchDown = false;
        if (ending == 0) {
            touch.TouchX = touch.TouchY = 1;
            app.Frame(touch, 0);
        } else if (ending == 1) {
            AppInput canceled;
            canceled.DesktopPointer = app.IsDesktop();
            canceled.PointerCancelled = true;
            app.Frame(canceled, 0);
        } else if (ending == 2) {
            touch.TouchX = app.IsDesktop() ? panelX + 100 : 50;
        } else {
            touch.Down = BTN_UP;
            app.Frame(touch,0);
            touch.Down = 0;
        }
        touch.Touching = false;
        touch.TouchUp = true;
        app.Frame(touch, 0);
        require(answer->Responded == (ending == 3) && lot.Dialogs.empty() == (ending == 3),
                "Spellbook Close must answer only on completed release, including during navigation");
    }
    require(answer->ResponseCode == 0, "Spellbook supplied the wrong VM response");
    std::cout << "PASS spellbook adult=21 child=9 first_adult=" << firstAdult << " first_child=" << firstChild
              << " disclosure=separate localized_art_order_and_ingredients=equal touch_waits_for_matching_release\n";
    return 0;
}

static int phonebookParity(App& app, LotSession& lot, std::string_view pages = {}) {
    using FSO::SimAntics::Model::VMPersonDataVariable;
    using FSO::Files::Formats::IFF::Chunks::BMP;
    using namespace FSO::SimAntics::Primitives;
    app.Speed = 0;
    auto& actor = fixtureAdult(lot);
    auto* content = FSO::Content::Content::Get();
    auto* provider = content->Neighborhood.get();
    const auto nid = actor.GetPersonData(VMPersonDataVariable::NeighborId);
    auto* owner = provider->GetNeighborByID(nid);
    require(owner, "Phonebook fixture needs the current neighbor record");
    const auto familyId = owner->PersonData[61];
    for (const auto* family : provider->ListFamilies()) {
        if (!family->ChunkID || family->ChunkID == familyId || (!family->HouseNumber && family->ChunkID < 2000)) continue;
        for (const auto guid : family->FamilyGUIDs) {
            int16_t contact = 0;
            if (!provider->GetNeighborIDForGUID(guid, contact) || contact == nid) continue;
            if (!owner->Relationships.count(contact)) {
                owner->RelationshipOrder.push_back(contact);
                owner->Relationships.emplace(contact, std::vector<int16_t>{0});
            }
        }
    }
    auto answer = std::make_shared<VMDialogResult>();
    answer->Type = VMDialogType::TS1PhoneBook;
    actor.Thread->BlockingState = answer;
    PendingDialog prompt;
    prompt.Type = uint8_t(answer->Type);
    prompt.CallerID = actor.ObjectID;
    prompt.Block = true;
    original::PreparePhonebook(lot, prompt, app.IsDesktop());
    require(prompt.ChoicesReady && prompt.Choices.size() >= 3, "Original phonebook needs three eligible contacts");
    prompt.ResolveChoiceSourceAfterUpdate(answer);
    require(prompt.ChoiceSourceResolved, "Could not bind the real phonebook wait");
    if (!pages.empty()) {
        require(prompt.Choices.size() > 12, "phonebook fixture needs multiple rows and pages");
        const auto count = prompt.Choices.size();
        const auto last = prompt.Choices.back();
        lot.Dialogs.push_back(std::move(prompt));
        frame16(app);
        const auto firstPage = app.DesktopCanvas().Px;
        const auto area = app.PortableReadingArea();
        if (pages == "wheel") require(area.W == 0, "PC pointer used portable reading regions");
        else require(area.W > 0 && area.H > 0, "portable phonebook did not publish its overflowing list");
        for (size_t i = 0; i < count; ++i) {
            AppInput down;
            if (pages == "wheel") down.WheelY = -1;
            else down.ReadingScroll = -1;
            frame16(app, down);
        }
        require(app.DesktopCanvas().Px != firstPage && !answer->Responded,
                "the phonebook did not reach the final page, or scrolling dialed a number");
        if (pages == "touch") {
            // Locate the highlighted row in the rendered list, including the
            // layout changes caused by painting the selected Sim's portrait.
            const auto visibleRows = app.PortableReadingArea();
            const auto& canvas = app.DesktopCanvas();
            const int x = visibleRows.X + 1;
            int y = visibleRows.Y;
            const auto selection = RGBA(102, 76, 43);
            while (y < visibleRows.Bottom() && canvas.Px[size_t(y) * canvas.Width + x] != selection) ++y;
            require(y < visibleRows.Bottom(), "final contact is not highlighted on the drawn last page");
            click16(app, x + 6, y + 8);
            require(!answer->Responded, "touch selection called the number without confirmation");
        }
        int x = 0, y = 0;
        require(app.ScriptButtonPos("simdlg0", x, y), "Call button missing on the last page");
        click16(app, x, y);
        require(answer->Responded && answer->ResponseCode == 1 &&
                answer->ResponseText == std::to_string(last.Value), "the waiting VM did not receive the last contact");
        std::cout << "PASS phonebook pages input=" << pages << " contacts=" << count
                  << " neighbor=" << last.Value << " guid=" << last.GUID << '\n';
        return 0;
    }
    prompt.Choices.resize(3);
    const std::array<std::string, 3> names{"João", "Ира", "東京"};
    for (size_t i = 0; i < names.size(); ++i) prompt.Choices[i].Label = names[i];
    const auto expected = prompt.Choices[2];
    const auto firstGuid = prompt.Choices[0].GUID;
    const auto fallbackGuid = prompt.Choices[1].GUID;
    const auto firstPortrait = original::PhonebookPortrait(firstGuid, app.IsDesktop());
    require(firstPortrait.Width > 0, "Original portrait missing for the first contact");
    auto object = content->WorldObjects->Get(fallbackGuid, true);
    require(object && object->OBJ && object->Resource, "Fallback contact has no character resource");
    auto* character = object->Resource->MainIff();
    for (auto id : {2002, 2004}) if (auto* bmp = character->Get<BMP>(id)) character->RemoveChunk(bmp);
    const auto fallback = original::PhonebookPortrait(fallbackGuid, app.IsDesktop());
    require(fallback.Width > 0 && fallback.Px != firstPortrait.Px, "Body strings did not generate a distinct portrait");
    if (app.IsDesktop()) prompt.Choices[1].Portrait = fallback;

    lot.Dialogs.push_back(std::move(prompt));
    frame16(app);
    require(app.DrawnFrame().modal, "Phonebook was not drawn");
    if (!app.IsDesktop()) {
        const auto pixelsIn = [&](Rect rect) {
            std::vector<uint32_t> output;
            for (int y = rect.Y; y < rect.Bottom(); ++y)
                for (int x = rect.X; x < rect.Right(); ++x)
                    output.push_back(app.UI().Px[size_t(y) * app.UI().Width + x]);
            return output;
        };
        for (size_t i = 0; i < names.size(); ++i) {
            Canvas glyphs(200, 18), questionMarks(200, 18);
            const int advance = front::TextUTF8(glyphs, front::TS1Size::S10, 0, 1, names[i], RGBA(255, 255, 255));
            front::TextUTF8(questionMarks, front::TS1Size::S10, 0, 1,
                            std::string(i == 0 ? 4 : i == 1 ? 3 : 2, '?'), RGBA(255, 255, 255));
            require(glyphs.Px != questionMarks.Px, "Unicode name reduced to replacement glyphs");
            if (i) {
                const int glyphWidth = std::min(12, front::TextH(front::TS1Size::S10)) + 1;
                require(advance == glyphWidth * (i == 1 ? 3 : 2), "The Unicode row did not advance by full-width glyphs");
            }
            int visiblePixels = 0;
            const auto row = pixelsIn(Rect(28, 42 + int(i) * 21, 200, 18));
            for (size_t pixel = 0; pixel < row.size(); ++pixel)
                visiblePixels += glyphs.Px[pixel] == RGBA(255, 255, 255) && row[pixel] == glyphs.Px[pixel];
            require(visiblePixels >= 5, "Phonebook did not use Unicode glyphs in the drawn row");
        }
        touch16(app, 75, 49);
        const auto first = pixelsIn(Rect(238, 81, 60, 46));
        touch16(app, 75, 70);
        require(first != pixelsIn(Rect(238, 81, 60, 46)), "Portrait did not follow touch selection");
        button16(app, BTN_DOWN);
        button16(app, BTN_A);
    } else {
        // The PC uses the retained dialog's own row and button geometry.
        for (int step = 0; step < 3; ++step) button16(app, BTN_DOWN);
        int x = 0, y = 0;
        require(app.ScriptButtonPos("simdlg0", x, y), "Desktop Call button missing");
        click16(app, x, y);
    }
    require(answer->Responded && answer->ResponseCode == 1 &&
            answer->ResponseText == std::to_string(expected.Value), "Rendered contact did not confirm its original neighbor ID");
    std::cout << "PASS phonebook names=João,Ира,東京 portraits=original+generated neighbor=" << expected.Value
              << " guid=" << expected.GUID << '\n';

    struct DirectionalCall { std::vector<uint32_t> keys; std::optional<size_t> target; uint32_t accept = BTN_A; };
    for (const auto& call : std::initializer_list<DirectionalCall>{
             {{BTN_UP},2}, {{BTN_DOWN},0}, {{BTN_DOWN,BTN_UP},2},
             {{BTN_DOWN,BTN_DOWN,BTN_DOWN,BTN_DOWN},0}, {{BTN_UP|BTN_DOWN,BTN_DOWN},0},
             {{BTN_DOWN},1,BTN_DOWN|BTN_A}, {{BTN_UP|BTN_DOWN},std::nullopt}}) {
        auto wait = std::make_shared<VMDialogResult>();
        wait->Type = VMDialogType::TS1PhoneBook;
        actor.Thread->BlockingState = wait;
        PendingDialog book;
        book.Type = uint8_t(wait->Type);
        book.CallerID = actor.ObjectID;
        book.Block = true;
        original::PreparePhonebook(lot,book,app.IsDesktop());
        require(book.ChoicesReady && book.Choices.size() >= 3, "Reopened phonebook lost the real contact list");
        book.Choices.resize(3);
        book.ResolveChoiceSourceAfterUpdate(wait);
        const auto chosen = call.target ? std::to_string(book.Choices[*call.target].Value) : std::string();
        lot.Dialogs.push_back(std::move(book));
        app.Frame({},0);
        button16(app,BTN_A);
        require(!wait->Responded && lot.Dialogs.size() == 1, "Reopened phonebook retained the previous selection");
        for (const auto key : call.keys) {
            button16(app,key);
            require(!wait->Responded && lot.Dialogs.size() == 1, "Directional input must not place a call");
        }
        button16(app,call.accept);
        if (call.target) {
            require(wait->Responded && wait->ResponseCode == 1 && wait->ResponseText == chosen,
                    "Navigation across contact boundaries called the wrong neighbor");
        } else {
            require(!wait->Responded && lot.Dialogs.size() == 1, "Opposing direction bits selected a contact");
            button16(app,BTN_B);
            require(wait->Responded && wait->ResponseCode == 0 && wait->ResponseText == "-1",
                    "Cancel must release the phonebook wait without dialing");
        }
    }
    std::cout << "PASS phonebook directional endpoints, simultaneous keys and clean reopen\n";
    enum class CallSelection { None, OnPress, WhileHeld, BeforePress };
    for (auto selection : {CallSelection::None, CallSelection::OnPress, CallSelection::WhileHeld,
                           CallSelection::BeforePress}) {
        auto wait = std::make_shared<VMDialogResult>();
        wait->Type = VMDialogType::TS1PhoneBook;
        actor.Thread->BlockingState = wait;
        PendingDialog book;
        book.Type = uint8_t(wait->Type);
        book.CallerID = actor.ObjectID;
        book.Block = true;
        original::PreparePhonebook(lot,book,app.IsDesktop());
        require(book.ChoicesReady && !book.Choices.empty(), "The phonebook needs a first contact");
        const auto firstNeighbor = std::to_string(book.Choices.front().Value);
        book.ResolveChoiceSourceAfterUpdate(wait);
        lot.Dialogs.push_back(std::move(book));
        app.Frame({},0);
        if (selection == CallSelection::BeforePress) button16(app,BTN_DOWN);
        AppInput call;
        call.DesktopPointer = app.IsDesktop();
        require(app.ScriptButtonPos("simdlg0",call.TouchX,call.TouchY), "The phonebook Call control is unavailable");
        call.TouchDown = call.Touching = true;
        if (selection == CallSelection::OnPress) call.Down = BTN_DOWN;
        app.Frame(call,0);
        require(!wait->Responded, "Pressing Call must not commit the phonebook response");
        call.TouchDown = false;
        if (selection == CallSelection::WhileHeld) {
            call.Down = BTN_DOWN;
            app.Frame(call,0);
        }
        call.Down = 0;
        call.Touching = false;
        call.TouchUp = true;
        app.Frame(call,0);
        if (selection == CallSelection::None) {
            require(!wait->Responded, "Call without a selection must keep the phonebook open");
            button16(app,BTN_B);
            require(wait->Responded && wait->ResponseCode == 0, "Could not cancel with no contact selected");
        } else {
            require(wait->Responded && wait->ResponseCode == 1 && wait->ResponseText == firstNeighbor,
                    "A completed Call must use the neighbor selected before its release");
        }
        require(lot.Dialogs.empty(), "The phonebook wait should be removed once");
    }
    {
        auto wait = std::make_shared<VMDialogResult>();
        wait->Type = VMDialogType::TS1PhoneBook;
        actor.Thread->BlockingState = wait;
        PendingDialog book;
        book.Type = uint8_t(wait->Type);
        book.CallerID = actor.ObjectID;
        book.Block = true;
        original::PreparePhonebook(lot,book,app.IsDesktop());
        book.ResolveChoiceSourceAfterUpdate(wait);
        lot.Dialogs.push_back(std::move(book));
        app.Frame({},0);
        button16(app,BTN_DOWN);
        AppInput cancelAndConfirm;
        cancelAndConfirm.DesktopPointer = app.IsDesktop();
        require(app.ScriptButtonPos("simdlg1", cancelAndConfirm.TouchX, cancelAndConfirm.TouchY),
                "The phonebook Cancel button is not rendered");
        cancelAndConfirm.Touching = cancelAndConfirm.TouchDown = true;
        frame16(app, cancelAndConfirm);
        require(!wait->Responded, "Pressing phonebook Cancel answered the VM early");
        cancelAndConfirm.Touching = cancelAndConfirm.TouchDown = false;
        cancelAndConfirm.TouchUp = true;
        cancelAndConfirm.Down = BTN_A;
        frame16(app, cancelAndConfirm);
        require(wait->Responded && wait->ResponseCode == 0 && wait->ResponseText == "-1",
                "Completing the Cancel click must not dial the highlighted neighbor");
    }

    using FSO::Files::Formats::IFF::Chunks::STR;
    using FSO::Files::Formats::IFF::Chunks::STRLangCode;
    auto* body = object->Resource->Get<STR>(object->OBJ->BodyStringID);
    require(body, "The contact without saved portraits needs a body string table");
    const auto callWithMissingAppearance = [&](bool intactHead) {
        Canvas strictPortrait;
        bool missingAppearance = false;
        try {
            OriginalPCUI::Get().GenerateFaces(object, strictPortrait);
        } catch (const odh::FormatError&) {
            missingAppearance = true;
        }
        require(missingAppearance, "The complete portrait should reject a missing appearance resource");
        const auto headOnly = original::PhonebookPortrait(fallbackGuid, false);
        if (intactHead) require(headOnly.Width > 0, "The incomplete wardrobe fixture must retain a valid head");
        auto wait = std::make_shared<VMDialogResult>();
        wait->Type = VMDialogType::TS1PhoneBook;
        actor.Thread->BlockingState = wait;
        PendingDialog incompletePortrait;
        incompletePortrait.Type = uint8_t(wait->Type);
        incompletePortrait.CallerID = actor.ObjectID;
        incompletePortrait.Block = true;
        original::PreparePhonebook(lot, incompletePortrait, app.IsDesktop());
        auto contact = std::find_if(incompletePortrait.Choices.begin(), incompletePortrait.Choices.end(),
            [&](const auto& choice) { return choice.GUID == fallbackGuid; });
        require(incompletePortrait.ChoicesReady && contact != incompletePortrait.Choices.end(),
                "A missing appearance resource removed the phonebook contact");
        if (app.IsDesktop()) {
            require(contact->Portrait.Px == headOnly.Px &&
                    incompletePortrait.Choices.front().Portrait.Px == firstPortrait.Px,
                    "Phonebook must preserve the available art for both the affected and healthy contacts");
        }
        const auto neighbor = std::to_string(contact->Value);
        const auto steps = contact - incompletePortrait.Choices.begin() + 1;
        incompletePortrait.ResolveChoiceSourceAfterUpdate(wait);
        lot.Dialogs.push_back(std::move(incompletePortrait));
        app.Frame({},0);
        for (std::ptrdiff_t i = 0; i < steps; ++i) button16(app,BTN_DOWN);
        button16(app,BTN_A);
        require(wait->Responded && wait->ResponseCode == 1 && wait->ResponseText == neighbor,
                "The real VM did not receive the contact whose appearance was incomplete");
    };
    const auto daywear = body->GetString(1, STRLangCode::EnglishUS);
    body->SetString(1, "b999mafit_m21missingwardrobe", STRLangCode::EnglishUS);
    callWithMissingAppearance(true);
    body->SetString(1, daywear, STRLangCode::EnglishUS);
    const auto head = body->GetString(2, STRLangCode::EnglishUS);
    require(head.find(',') != std::string::npos, "The head fixture must contain a texture override");
    body->SetString(2, head.substr(0, head.find(',')) + ",HEAD-HEAD=m21-missing-custom-skin.bmp",
                    STRLangCode::EnglishUS);
    callWithMissingAppearance(false);
    body->SetString(2, head, STRLangCode::EnglishUS);
    std::cout << "PASS phonebook can call the same neighbor with a missing wardrobe or head texture\n";
    return 0;
}

static int compactLiveAssets(App& app, LotSession& session) {
    using namespace FSO::Files::Formats::IFF::Chunks;
    using FSO::Content::TS1::ResolvePersonalText;
    using FSO::SimAntics::Model::VMPersonDataVariable;
    using Neighborhood = FSO::SimAntics::Engine::Utils::VMTS1Neighbourhood;
    require(!app.IsDesktop() && app.Lot(), "This fixture needs the compact live panel");
    app.Speed = 0;
    auto& screen = *app.Lot();
    auto& live = *screen.Live;
    auto& actor = fixtureAdult(session);
    session.Select(session.IndexOfFamily(&actor));
    const auto ownId = actor.GetPersonData(VMPersonDataVariable::NeighborId);
    auto& content = *FSO::Content::Content::Get();
    auto& neighborhood = *content.Neighborhood;
    auto* own = neighborhood.GetNeighborByID(ownId);
    require(own, "The selected household resident needs an authenticated neighbor record");
    const Rect info(2, 54, 316, 184); // Full-height compact live sub-panel.
    const auto draw = [&] {
        Canvas canvas(320, 240);
        live.Expanded = true;
        screen.Hits.clear();
        live.Draw(canvas, Rect(0, 0, canvas.Width, canvas.Height));
        return canvas;
    };
    const auto hit = [&](std::string_view id) {
        const auto found = std::find_if(screen.Hits.begin(), screen.Hits.end(), [&](const auto& h) { return h.Id == id; });
        return found == screen.Hits.end() ? Rect{} : found->R;
    };
    const auto matches = [](const Canvas& actual, const Canvas& expected, int x, int y) {
        if (x < 0 || y < 0 || x + expected.Width > actual.Width || y + expected.Height > actual.Height) return false;
        int comparable = 0, equal = 0;
        for (int row = 0; row < expected.Height; ++row) {
            for (int col = 0; col < expected.Width; ++col) {
                const auto pixel = expected.Px[size_t(row) * expected.Width + col];
                if ((pixel & 0xff000000) != 0xff000000) continue;
                ++comparable;
                equal += actual.Px[size_t(y + row) * actual.Width + x + col] == pixel;
            }
        }
        return comparable >= 8 && equal * 100 >= comparable * 95;
    };
    Canvas panelBase(320, 240);
    screen.DrawPanelFrame(panelBase, Rect(0, 0, 320, 240));
    panelBase.FillRect(info, RGBA(4, 8, 50, 200));
    const auto background = [&](const Rect& where) {
        Canvas crop(where.W, where.H);
        for (int row = 0; row < where.H; ++row)
            std::copy_n(panelBase.Px.begin() + size_t(where.Y + row) * panelBase.Width + where.X,
                where.W, crop.Px.begin() + size_t(row) * where.W);
        return crop;
    };
    const auto maskUnchanged = [](Canvas& painted, const Canvas& base) {
        for (size_t i = 0; i < painted.Px.size(); ++i)
            if (painted.Px[i] == base.Px[i]) painted.Px[i] = 0;
    };
    const auto checkHelpPictures = [&](const Canvas& detail, const auto& keys, int line, const char* failure) {
        const int artHeight = (info.H - line - 26) / int(keys.size());
        for (size_t i = 0; i < keys.size(); ++i) {
            const auto result = original::BuildHelpObjectThumbnail(keys[i], false);
            const auto& image = result.image;
            require(image.width && image.height, "Missing an authored help object");
            Canvas source(image.width, image.height);
            for (size_t pixel = 0; pixel < image.pixels.size(); ++pixel) {
                const auto& rgb = image.pixels[pixel];
                source.Px[pixel] = RGBA(rgb[0], rgb[1], rgb[2], rgb[3]);
            }
            const auto scale = std::min(60.f / source.Width, float(artHeight) / source.Height);
            const int x = info.Right() - 66, y = info.Y + line + 6 + int(i) * artHeight;
            const auto base = background(Rect(x, y, std::max(1, int(source.Width * scale)),
                std::max(1, int(source.Height * scale))));
            auto expected = base;
            expected.BlitScaled(source.Px.data(), source.Width, source.Height,
                Rect(0, 0, expected.Width, expected.Height), true);
            maskUnchanged(expected, base);
            require(matches(detail, expected, x, y), failure);
        }
    };
    require(live.Tap("tab_mood"), "Cannot open Needs in the compact panel");
    require(live.Tap("compact_detail_need_0"), "Cannot consult the human Hunger help");
    const auto hunger=odh_host::original_needs_help(0,false);
    require(hunger.has_value(), "Hunger must have a shared PC reference");
    checkHelpPictures(draw(), hunger->objects, LineHeight(FontId::Small), "The compact help did not draw both authored Hunger objects");
    std::cout<<"PASS two authored PC Hunger illustrations in compact detail\n";
    require(live.Tap("compact_detail_close"), "The compact Hunger help must close");

    Canvas portrait;
    CTSS* text = nullptr;
    uint8_t sourceLanguage = 0;
    Neighbour* related = nullptr;
    FSO::Content::GameObject* definition = nullptr;
    for (const auto* family : neighborhood.ListFamilies()) {
        for (uint32_t guid : family->FamilyGUIDs) {
            int16_t id = 0;
            if (!neighborhood.GetNeighborIDForGUID(guid, id) || id == ownId ||
                Neighborhood::FindAvatarForNeighbor(session.VM(), id)) continue;
            auto* record = neighborhood.GetNeighborByID(id);
            auto* object = content.WorldObjects->Get(guid, true);
            if (!record || record->Unknown1 != 1 || record->PersonData.size() <= 70 ||
                !object || !object->Resource || !object->OBJ) continue;
            auto* ctss = object->Resource->Get<CTSS>(object->OBJ->CatalogStringsID);
            const auto resolved = ResolvePersonalText(ctss);
            auto* body = object->Resource->Get<STR>(object->OBJ->BodyStringID);
            if (!body || !resolved.SourceLanguage || resolved.Values.size() < 2) continue;
            portrait = cas::CASSimPreview::SavedHUDPortrait(*body);
            if (!portrait.Width) continue;
            related = record;
            definition = object;
            text = ctss;
            sourceLanguage = resolved.SourceLanguage;
            break;
        }
        if (related) break;
    }
    require(related && text && definition, "Requires an off-lot neighbor with authored body strings");
    // Only the in-memory fixture changes. Force the no-strip route and supply
    // recognizable localized markers without writing any authored resource.
    if (auto* bitmap = definition->Resource->MainIff()->Get<BMP>(2003))
        definition->Resource->MainIff()->RemoveChunk(bitmap);
    auto& personalStrings = text->LanguageSets[sourceLanguage - 1].Strings;
    personalStrings[0].Value = "Fixture";
    personalStrings[1].Value = "BIOCHECK";
    related->PersonData[70] = 5;
    int16_t relatedId = 0;
    require(neighborhood.GetNeighborIDForGUID(related->GUID, relatedId), "The related identity disappeared");
    related->Relationships.erase(ownId); // Keep a friendship badge out of the portrait comparison.
    own->Relationships.clear();
    own->RelationshipOrder.clear();
    own->RelationshipOrder.push_back(relatedId);
    own->Relationships.emplace(relatedId, std::vector<int16_t>{73, 0, -42, 0});
    const auto relative = "compact_detail_relationship_" + std::to_string(relatedId);
    require(live.Tap("tab_rel"), "Cannot open Relationships in the compact panel");
    const auto relations = draw();
    const auto cell = hit(relative);
    require(cell.W > 0, "The off-lot contact has no rendered hit target");
    const uint32_t backgrounds[] = {
        RGBA(209,0,0), RGBA(136,46,47), RGBA(64,93,95), RGBA(32,147,76), RGBA(0,202,57)
    };
    const auto base = backgrounds[odh_host::live_relationship_frame(-42)];
    Canvas fallback(40, 40);
    fallback.Clear(base);
    fallback.BlitScaled(portrait.Px.data(), portrait.Width, portrait.Height, Rect(1, 0, 38, 40), true);
    const int faceSize = std::min(cell.W - 14, cell.H - 20);
    Canvas expectedFace(faceSize, faceSize);
    expectedFace.BlitScaled(fallback.Px.data(), 40, 40, Rect(0,0,faceSize,faceSize), false);
    for (auto& pixel : expectedFace.Px) if (pixel == base) pixel = 0;
    require(matches(relations, expectedFace, cell.X + (cell.W - faceSize) / 2, cell.Y),
            "The away neighbor did not use the relationship-colored generated portrait");
    for (const auto& [score, delta] : {std::pair{73, 0}, std::pair{-42, 10}}) {
        const Rect location(cell.X, cell.Y + faceSize + delta, cell.W, 9);
        auto scoreBase = background(location);
        scoreBase.FillRect(0, 7, cell.W, 3, RGBA(0, 0, 30));
        const int width = score * cell.W / 200;
        scoreBase.FillRect(cell.W / 2 + std::min(width, 0), 7, std::abs(width), 3,
            width > 0 ? RGBA(40, 220, 60) : RGBA(230, 50, 40));
        auto digits = scoreBase;
        front::TextCenteredUTF8(digits, FontId::Small, Rect(0, 0, cell.W, 9), std::to_string(score), theme::Text);
        maskUnchanged(digits, scoreBase);
        require(matches(relations, digits, location.X, location.Y), "Relationship score digits are absent");
    }
    require(live.Tap(relative), "The selected contact did not open a detail card");
    const int line = LineHeight(FontId::Small);
    const auto hasBodyLine = [&](const Canvas& canvas, const front::UTF8Line& label, int available = 304) {
        const int width = std::min(available, front::TextWidthUTF8(FontId::Small, label.Visual) + 1);
        if (width <= 1) return false;
        for (int y = info.Y + line + 7; y + line <= info.Bottom() - 18; y += line) {
            const auto base = background(Rect(info.X + 6, y, width, line));
            auto expected = base;
            front::TextUTF8(expected, FontId::Small, 0, 0, label, theme::Text);
            maskUnchanged(expected, base);
            if (matches(canvas, expected, info.X + 6, y)) return true;
        }
        return false;
    };
    const auto zodiac = GameText::Get().UIUTF8(164, 4, "");
    require(!zodiac.empty(), "The fixture sign must load from the authored table");
    bool hasBio = false, hasSign = false;
    for (int step = 0; step < 32; ++step) {
        const auto detail = draw();
        hasBio |= hasBodyLine(detail, {"BIOCHECK"});
        hasSign |= hasBodyLine(detail, {front::PortableVisualOrderUTF8("Fixture (" + zodiac + ")")});
        if ((hasBio && hasSign) || !hit("compact_detail_next").W) break;
        require(live.Tap("compact_detail_next"), "Could not scroll the contact detail");
    }
    require(hasBio && hasSign, "Contact biography or conditional zodiac sign cannot be read");

    auto& catalog = UICatalog::Get();
    if (!catalog.Ready()) catalog.Init(content.CacheDir);
    uint32_t itemGuid = 0;
    Canvas plate;
    original::InventoryCatalogText itemText;
    for (int category = 0; category < 8 && !itemGuid; ++category) {
        for (const auto* item : catalog.ByFunction(category, -1)) {
            auto* obj = content.WorldObjects->Get(item->GUID, true);
            auto* bmp = original::InventoryCatalogBitmap(obj);
            if (!bmp || !UIGraphics::DecodeBMP(bmp->GetData(), plate) || plate.Width < 2) continue;
            itemText = original::ReadInventoryCatalogText(obj);
            if (itemText.name.empty() || itemText.description.empty()) continue;
            itemGuid = item->GUID;
            break;
        }
    }
    require(itemGuid, "Inventory fixture needs an authored catalog plate with localized details");
    auto& inventory = neighborhood.InitInventoryForNID(ownId);
    inventory.clear();
    inventory.emplace_back();
    inventory.back().GUID = itemGuid;
    inventory.back().Count = 2;
    inventory.back().Type = 4;
    require(live.Tap("tab_inv") && live.Tap("inv_sort0"), "Cannot open the gifts inventory grouping");
    const auto grid = draw();
    const auto slot = hit("compact_detail_inventory_0");
    require(slot.W, "The correct inventory item is missing from the grid");
    Canvas icon;
    const int half = plate.Width / 2;
    const auto small = std::min(24.f / half, 24.f / plate.Height);
    UIGraphics::Resample(plate, Rect(0, 0, half, plate.Height), icon,
        std::max(1, int(half * small)), std::max(1, int(plate.Height * small)));
    // The count overlaps only the last few rows. Keep the authored alpha mask
    // and compare fully opaque plate pixels above the count.
    Canvas plateOnly(icon.Width, std::min(icon.Height, 14));
    std::copy_n(icon.Px.begin(), plateOnly.Px.size(), plateOnly.Px.begin());
    require(matches(grid, plateOnly, slot.X + (slot.W - icon.Width) / 2, slot.Y + (slot.H - icon.Height) / 2),
            "The compact inventory did not use the catalog plate");
    require(live.Tap("compact_detail_inventory_0"), "The item must have a detail card");
    const auto itemDetail = draw();
    const auto itemRows = front::WrapUTF8(FontId::Small, itemText.description, info.W - 12 - 66);
    require(!itemRows.empty() && hasBodyLine(itemDetail, itemRows.front(), info.W - 12 - 66),
            "The inventory card did not render the authored localized description");

    require(live.Tap("tab_job"), "Cannot open Career in the compact panel");
    actor.SetPersonData(VMPersonDataVariable::JobType,0);
    actor.SetPersonData(VMPersonDataVariable(80),400);
    actor.SetPersonData(VMPersonDataVariable(81), 0); // The beginner card has two distinct previews.
    require(live.Tap("compact_detail_fame"), "Cannot open the actual fame artifact card");
    const auto rank=original::CaptureDesktopFame(session);
    require(rank.level_title.has_value(),"The beginner Fame card needs its authored PC detail title");
    const int heading=LineHeight(FontId::Bold)*int(front::WrapUTF8(FontId::Bold,*rank.level_title,info.W-30).size());
    checkHelpPictures(draw(), original::fame_activity_previews[0], heading,
        "One of the two beginner activity previews is absent");
    std::cout << "PASS off-lot neighbor " << relatedId << ": colored fallback portrait, scores 73/-42, sign and biography\n"
              << "PASS Inventory catalog plate and localized details for " << itemGuid << "; two rendered Fame previews\n";
    return 0;
}

static int catalogDetailsParity(App& app, LotSession& session) {
    using Tool = UIBuildMode::Tool;
    auto& lot = *app.Lot();
    auto& catalog = UICatalog::Get();
    app.Speed = 0;
    session.SetBudget(100000);
    const auto longDescriptions = [&](const UICatalogElement* item) {
        return item->Price > 0 && catalog.GetDetails(*item).DescriptionUTF8.size() >= 220;
    };
    const auto comparePages = [&](const UICatalogElement* item, const char* mode) {
        frame16(app);
        if (!app.IsDesktop()) {
            const auto& details = catalog.GetDetails(*item);
            constexpr auto size = front::TS1Size::S10;
            const int lineHeight = front::TextH(size) + 1;
            const int height = 39 + 4 * lineHeight;
            const int y = lot.CursorY > app.Top.Height * 5 / 8 ? 4 : app.Top.Height - height - 4;
            const int x = details.Icon.Width ? 54 : 10;
            const int width = app.Top.Width - x - 10;
            const auto lines = front::WrapUTF8(size, details.DescriptionUTF8, width);
            int effects = std::count_if(std::begin(item->Ratings), std::end(item->Ratings),
                [](auto rating) { return rating != 0; });
            for (int bit = 0; bit < 7; ++bit) effects += bool(item->SkillFlags & (1 << bit));
            const int total = int(lines.size()) + effects;
            require(total > 4, "Fixture needs more than one page of catalog text");
            const int before = session.DisplayZoom();
            for (int index = 0; index < total; ++index) {
                const auto bodyY = y + 21 + index % 4 * lineHeight;
                const bool description = index < int(lines.size());
                const auto expected = description ? RGBA(255, 255, 255) : RGBA(160, 255, 170);
                Canvas text(width, lineHeight);
                if (description) front::TextUTF8(text, size, 0, 0, lines[size_t(index)], expected);
                int matches = 0, mask = 0;
                for (int row = 0; row < lineHeight; ++row)
                    for (int column = 0; column < width; ++column) {
                        const auto pixel = app.Top.Px[size_t(bodyY + row) * app.Top.Width + x + column];
                        if (!description || text.Px[size_t(row) * width + column] == expected) {
                            ++mask;
                            matches += pixel == expected;
                        }
                    }
                require(description ? (!mask || matches * 100 >= mask * 95) : matches > 8,
                        "Catalog omitted a description line or a rating/skill");
                if (index % 4 == 3 && index + 1 < total) button16(app, BTN_RIGHT);
            }
            require(before == session.DisplayZoom(), "Reading the catalog changed the camera zoom");
            for (int page = 0; page < (total - 1) / 4; ++page) button16(app, BTN_LEFT);
            button16(app, BTN_UP);
            if (session.DisplayZoom() == before) button16(app, BTN_DOWN);
            require(session.DisplayZoom() != before, "The item card removed the camera zoom controls");
            std::cout << "COMPACT_CATALOG_LINES description=" << lines.size() << " effects=" << effects << '\n';
        }
        std::cout << "CATALOG_DETAILS mode=" << mode << " guid=" << item->GUID
                  << " description_bytes=" << catalog.GetDetails(*item).DescriptionUTF8.size() << '\n';
    };
    lot.SetMode(LotScreen::Mode::Buy);
    auto items = catalog.ByFunction(0, -1);
    const auto buy = std::find_if(items.begin(), items.end(), [&](const auto* item) {
        return longDescriptions(item) && (item->SkillFlags ||
            std::count_if(std::begin(item->Ratings), std::end(item->Ratings), [](auto rating) { return rating != 0; }) >= 2);
    });
    require(buy != items.end(), "Buy fixture needs a long description and effects");
    lot.Buy->Current = {*buy};
    require(lot.Buy->Select(0), "Could not select the Buy catalog entry");
    comparePages(*buy, "buy");
    lot.Holder->ClearSelected();

    lot.SetMode(LotScreen::Mode::Build);
    const UICatalogElement* build = nullptr;
    for (const auto tool : {Tool::Fireplace, Tool::Door, Tool::Window}) {
        lot.Build->SetTool(tool);
        const auto& entries = lot.Build->Current;
        const auto item = std::find_if(entries.begin(), entries.end(), longDescriptions);
        if (item != entries.end() && lot.Build->Select(int(item - entries.begin()))) { build = *item; break; }
    }
    require(build, "Could not select the long Build catalog entry");
    comparePages(build, "build");
    require(session.Budget() == 100000, "Reading an item card modified the household's budget");
    std::cout << "PASS catalog reached full Buy and Build item cards\n";
    return 0;
}

static int oldTownArt(App& app) {
    constexpr int home = 69;
    int x=0,y=0;
    require(app.ScriptHousePos(home,x,y), "Old Town fixture could not load the home map");
    int oldTown = -1;
    for (const auto& candidate : app.Front()->Model().Lots) {
        if (candidate.Exists && candidate.Community &&
            front::FrontEnd::AreaOfHouse(candidate.House) == front::Area::Neighbourhood) {
            oldTown = candidate.House;
            break;
        }
    }
    auto* provider = FSO::Content::Content::Get()->Neighborhood.get();
    require(oldTown > 0 && provider, "Old Town layout needs a public lot");
    app.Front()->RequestedLot = home;
    for (int frame = 0; frame < 360 && !app.Session(); ++frame) frame16(app);
    require(app.Session() && app.CurrentMode() == App::Mode::Live && !app.Session()->Family.empty(),
            "Old Town fixture could not load an occupied source lot");
    app.Speed = 0;
    app.Session()->Dialogs.clear();
    frame16(app);
    using FSO::SimAntics::Engine::Utils::VMTS1Travel;
    auto* homeSession = app.Session();
    require(VMTS1Travel::RequestLotSwitch(homeSession->VM(), homeSession->Family.front(), int16_t(oldTown)),
            "Old Town trip could not be prepared");
    // The fixture starts at arrival. The authored departure action owns the
    // save checkpoint, so omit that step and restore the travelling family
    // before the real public-lot load.
    auto& activeFamily = provider->GameState.ActiveFamily;
    auto* travellingFamily = activeFamily;
    require(travellingFamily, "The Old Town trip has no travelling family");
    activeFamily = nullptr;
    frame16(app);
    activeFamily = travellingFamily;
    require(app.CurrentMode() == App::Mode::Loading, "Old Town arrival did not start loading");
    for (int frame = 0; frame < 360 && (!app.Session() || app.Session()->HouseNumber != oldTown); ++frame)
        frame16(app);
    if (!app.Session() || app.Session()->HouseNumber != oldTown || app.Session()->VisitLeaveTextTable() != 145)
        std::cerr << "Old Town fixture expected " << oldTown << " in live mode. " << app.Log;
    require(app.Session() && app.Session()->HouseNumber == oldTown &&
            app.Session()->VisitLeaveTextTable() == 145, "Old Town visit did not open");
    app.Speed = 0;
    app.Session()->Dialogs.clear();
    checkVisitIllustration(app, "Nbhd/NeighborhoodPhone.bmp");
    std::cout << "PASS Old Town exit illustration and cancellation\n";
    return 0;
}

static int mapPointerGesture(App& app) {
    const bool desktop = app.IsDesktop();
    int x = 0, y = 0;
    for (int i = 0; i < 240 && !app.ScriptHousePos(69, x, y); ++i) frame16(app);
    require(app.ScriptHousePos(69, x, y), "Map gesture fixture did not reach the map");
    auto* frontend = app.Front();
    front::NeighbourhoodScreen map(frontend);
    map.Enter(front::Area::Neighbourhood);
    Canvas top(desktop ? 800 : 400, desktop ? 600 : 240), bottom(320, 240);
    map.Frame({}, 16, top, bottom);

    const auto testLot = [&](int house, int ending, bool activate, const auto& outcome) {
        require(map.LotPos(house, x, y), "Map gesture lot is not reachable");
        AppInput touch;
        touch.DesktopPointer = desktop;
        touch.TouchX = x;
        touch.TouchY = y;
        touch.TouchDown = touch.Touching = true;
        map.Frame(touch, 16, top, bottom);
        require(!outcome(), "Press alone must not open or visit a lot");
        touch.TouchDown = false;
        if (ending == 0) {
            touch.TouchX = 1;
            map.Frame(touch, 16, top, bottom);
        } else if (ending == 1) {
            AppInput canceled;
            canceled.DesktopPointer = desktop;
            canceled.PointerCancelled = true;
            map.Frame(canceled, 16, top, bottom);
        }
        touch.TouchUp = true;
        touch.Touching = false;
        if (ending == 3) touch.Down = BTN_A | BTN_B;
        if (ending == 4) touch.Down = BTN_B;
        map.Frame(touch, 16, top, bottom);
        require(outcome() == activate, "Lot activation must have a matching release on the selected lot");
    };
    const auto requested = [&] { return frontend->RequestedLot >= 0; };
    AppInput mapCancelAndConfirm;
    mapCancelAndConfirm.DesktopPointer = desktop;
    mapCancelAndConfirm.Down = BTN_A | BTN_B;
    require(map.LotPos(69,mapCancelAndConfirm.TouchX,mapCancelAndConfirm.TouchY), "Map fixture needs House 69");
    map.SelectHouse(69);
    map.Frame(mapCancelAndConfirm,16,top,bottom);
    require(!requested(), "Cancel plus Confirm without a release must not enter a lot");
    AppInput manage;
    manage.DesktopPointer = desktop;
    require(map.ButtonPos("bulldoze",manage.TouchX,manage.TouchY), "Expected the actual property management button");
    manage.TouchDown = manage.Touching = true;
    map.Frame(manage,16,top,bottom);
    manage.TouchDown = manage.Touching = false;
    manage.TouchUp = true;
    map.Frame(manage,16,top,bottom);
    map.SelectHouse(69);
    map.Frame(mapCancelAndConfirm,16,top,bottom);
    require(!requested() && !map.Dialog.Open, "Cancel plus Confirm must not open an eviction notice");
    manage.Touching = manage.TouchDown = true;
    manage.TouchUp = false;
    map.Frame(manage,16,top,bottom);
    manage.Touching = manage.TouchDown = false;
    manage.TouchUp = true;
    map.Frame(manage,16,top,bottom);
    map.SelectHouse(69);
    testLot(69, 4, true, [&] { return map.Dialog.Open; });
    AppInput dismiss;
    dismiss.Down = BTN_B;
    map.Frame(dismiss,16,top,bottom);
    require(!map.Dialog.Open && !requested(), "Eviction should await confirmation and cancel without entering");
    if (!desktop) {
        const auto& lots = frontend->Model().Lots;
        const auto other = std::find_if(lots.begin(), lots.end(), [](const auto& lot) { return lot.House != 69; });
        require(other != lots.end(), "First-touch control needs a second lot");
        map.SelectHouse(other->House);
        testLot(69, 2, false, requested);
        require(map.SelectedHouse() == 69, "The first compact tap should select the lot");
    }
    for (int ending : {0,1,2,3,4}) {
        frontend->RequestedLot = -1;
        map.SelectHouse(69);
        testLot(69, ending, ending >= 2, requested);
    }
    require(frontend->RequestedLot == 69, "Touch requested the wrong residential lot");
    if (!desktop) {
        frontend->RequestedLot = -1;
        AppInput controller;
        controller.Down = BTN_A;
        map.Frame(controller, 16, top, bottom);
        require(frontend->RequestedLot == 69, "The compact controller should still enter the selected lot");
    }
    frontend->RequestedLot = -1;

    int destination = -2, destinationCalls = 0;
    const auto beginPick = [&] {
        map.BeginPick(front::Area::Vacation, "Fixture destination", [&](int house) {
            destination = house;
            ++destinationCalls;
        });
        map.Frame({},16,top,bottom);
    };
    beginPick();
    const auto& lots = frontend->Model().Lots;
    const auto community = std::find_if(lots.begin(), lots.end(), [](const auto& lot) { return lot.Community; });
    require(community != lots.end(), "Destination gesture needs a vacation community lot");
    const int house = community->House;
    require(map.LotPos(house,mapCancelAndConfirm.TouchX,mapCancelAndConfirm.TouchY), "Expected a reachable Vacation lot");
    map.SelectHouse(house);
    map.Frame(mapCancelAndConfirm,16,top,bottom);
    require(destination == -1 && destinationCalls == 1, "Cancel plus Confirm must only cancel destination selection");
    for (int ending : {0,1,2,3,4}) {
        if (!map.Picking()) beginPick();
        destination = -2;
        map.SelectHouse(house);
        testLot(house, ending, ending >= 2, [&] { return destination >= 0; });
    }
    require(destination == house && destinationCalls == 4, "Touch requested the wrong vacation destination");
    std::cout << "PASS map entry and vacation destination wait for release, aborted gestures never open either lot\n";

    const auto filterPixels = [&] {
        const Canvas& canvas = desktop ? top : bottom;
        const Rect box = desktop ? Rect(18,26,757,23) : Rect(212,5,99,15);
        std::vector<uint32_t> pixels;
        for (int y = box.Y; y < box.Bottom(); ++y) {
            const auto row = canvas.Px.begin() + y * canvas.Width;
            pixels.insert(pixels.end(),row+box.X,row+box.Right());
        }
        return pixels;
    };
    std::vector<uint32_t> filtered;
    for (int ending : {2, 0, 1}) {
        destination = -1;
        map.BeginPick(front::Area::Vacation, "Fixture destinations", [&](int picked) { destination = picked; });
        AppInput neutral;
        neutral.DesktopPointer = desktop;
        map.Frame(neutral,16,top,bottom);
        const auto original = filterPixels();
        if (!desktop) {
            AppInput open;
            open.Down = BTN_X;
            map.Frame(open,16,top,bottom);
        }
        const auto opened = filterPixels();
        AppInput touch;
        touch.DesktopPointer = desktop;
        touch.TouchX = desktop ? 134 : 100;
        touch.TouchY = desktop ? 35 : 56;
        touch.TouchDown = touch.Touching = true;
        map.Frame(touch,16,top,bottom);
        const auto pressed = filterPixels();
        touch.TouchDown = false;
        if (ending == 0) {
            touch.TouchX = touch.TouchY = 1;
            map.Frame(touch,16,top,bottom);
        } else if (ending == 1) {
            AppInput canceled = neutral;
            canceled.PointerCancelled = true;
            map.Frame(canceled,16,top,bottom);
        }
        touch.Touching = false;
        touch.TouchUp = true;
        map.Frame(touch,16,top,bottom);
        if (!desktop && ending != 2) {
            AppInput close;
            close.Down = BTN_X;
            map.Frame(close,16,top,bottom);
        }
        map.Frame(neutral,16,top,bottom);
        const auto after = filterPixels();
        if (ending == 2) {
            filtered = after;
            require(after != original, "A completed click must change the selected destination filter");
        } else require(after == original, "Aborted filter click changed the destination filter");
        require(pressed != filtered && (!desktop ? pressed == opened : true) &&
                map.Picking() && destination < 0, "Filter press changed the active results or selected a lot");
    }
    std::cout << "PASS Vacation filter retains its original selection on aborted gestures\n";

    front::NhoodModel model;
    for (int ending : {0, 1, 2, 3, 4, 5, 6, 7, 8}) {
        front::FamilyPicker family;
        family.Desktop = desktop;
        std::vector<front::FamilyPicker::ImportEntry> entries;
        for (const auto& filename : {"Hick_10.FAM", "Kat_6.FAM"}) {
            front::FamilyPicker::ImportEntry entry;
            entry.Path = FSO::Content::Content::Get()->SimsCompleteDir + "/UserData/Patch/" + filename;
            FSO::Content::TS1::TS1FamFile data;
            require(FSO::Content::TS1::TS1FamilyImport::Read(entry.Path,data), "Expected a real family archive");
            entry.Info.Name = data.Name;
            entries.push_back(std::move(entry));
        }
        const auto first = entries[0].Path, second = entries[1].Path, row = entries[1].Info.Name;
        family.ShowImport(&model,std::move(entries));
        Canvas& canvas = desktop ? top : bottom;
        family.DrawBottom(canvas);
        std::string imported;
        int cancellations = 0;
        family.OnImport = [&](const std::string& path) { imported = path; };
        family.OnCancel = [&] { ++cancellations; };
        AppInput confirm;
        confirm.Down = BTN_A;
        AppInput down;
        down.Down = BTN_DOWN;
        if (ending == 4 || ending == 5) {
            const bool up = ending == 5;
            AppInput firstNavigation;
            firstNavigation.Down = (up ? BTN_UP : BTN_DOWN) | BTN_A;
            family.Update(firstNavigation);
            require(imported.empty() && family.SelectedFamily() == (up ? 1 : 0),
                    "First direction plus A must select the family without importing");
            family.Update(confirm);
            require(imported == (up ? second : first), "A must import the newly selected family");
            continue;
        }
        family.Update(down);
        family.DrawBottom(canvas);
        require(family.SelectedFamily() == 0, "Native navigation did not select the first family");
        if (ending == 6) {
            AppInput cancelAndConfirm;
            cancelAndConfirm.Down = BTN_A | BTN_B;
            family.Update(cancelAndConfirm);
            require(cancellations == 1 && imported.empty(), "B and A must only cancel the family import");
            continue;
        }
        if (ending == 3) {
            AppInput simultaneous;
            simultaneous.Down = BTN_UP | BTN_DOWN;
            family.Update(simultaneous);
            simultaneous.Down = BTN_A;
            family.Update(simultaneous);
            require(imported == second, "Opposing direction bits must keep the PC's Down precedence");
            continue;
        }
        AppInput touch;
        touch.DesktopPointer = desktop;
        require(family.RowPos(row,touch.TouchX,touch.TouchY), "Could not find the second rendered family row");
        touch.TouchDown = touch.Touching = true;
        family.Update(touch);
        require(family.SelectedFamily() == 0 && imported.empty(), "Pressing a family row changed the next import");
        touch.TouchDown = false;
        if (ending == 0) { touch.TouchX = touch.TouchY = 1; family.Update(touch); }
        if (ending == 1) { AppInput canceled; canceled.PointerCancelled = true; family.Update(canceled); }
        if (ending == 7) {
            touch.Down = BTN_UP;
            family.Update(touch);
            touch.Down = 0;
        }
        touch.TouchUp = true;
        touch.Touching = false;
        if (ending == 8) touch.Down = BTN_A;
        family.Update(touch);
        require(imported.empty(), "Selecting a family by touch must not import in the same frame");
        family.Update(confirm);
        const bool completed = ending == 2 || ending == 7 || ending == 8;
        require(imported == (completed ? second : first), "Family import received the wrong selected archive");
    }
    std::cout << "PASS family selector matches the PC for canceled touch, completed release, and combined controller input\n";

    Canvas& familyCanvas = desktop ? top : bottom;
    front::FamilyPicker pager;
    pager.Desktop = desktop;
    const std::string familyData = FSO::Content::Content::Get()->SimsCompleteDir + "/UserData/";
    std::vector<front::FamilyPicker::ImportEntry> familyArchives;
    for (const auto* file : {"Tutorial.FAM", "Patch/Kat_6.FAM", "Patch/Burb_11.FAM", "Patch/Charming_13.FAM",
                             "Patch/Goth Sr_12.FAM", "Patch/Strays_4000.FAM", "Patch/Hick_10.FAM"}) {
        FSO::Content::TS1::TS1FamFile data;
        const std::string path = familyData + file;
        require(FSO::Content::TS1::TS1FamilyImport::Read(path, data), "Expected a readable family archive");
        front::FamilyPicker::ImportEntry entry;
        entry.Path = path;
        entry.Info.Name = data.Name;
        familyArchives.push_back(std::move(entry));
    }
    const auto familyFrame = [&](const AppInput& input) {
        pager.Update(input);
        pager.DrawBottom(familyCanvas);
    };
    const auto familyKey = [&](uint32_t key) {
        AppInput input;
        input.Down = key;
        familyFrame(input);
    };
    const auto pageTouch = [&](bool back) {
        AppInput input;
        input.DesktopPointer = desktop;
        input.TouchX = desktop ? (back ? 697 : 725) : 309;
        input.TouchY = desktop ? 503 : (back ? 48 : 185);
        input.TouchDown = input.Touching = true;
        return input;
    };
    enum class PageCase { Next, Back, Drag, Cancel, Wheel, NextWithConfirm };
    for (const auto scenario : {PageCase::Next, PageCase::Back, PageCase::Drag, PageCase::Cancel,
                               PageCase::Wheel, PageCase::NextWithConfirm}) {
        pager.ShowImport(&model, familyArchives);
        pager.DrawBottom(familyCanvas);
        std::string imported;
        pager.OnImport = [&](const std::string& path) { imported = path; };
        if (scenario == PageCase::NextWithConfirm) familyKey(BTN_DOWN);
        if (scenario == PageCase::Wheel) {
            familyKey(BTN_DOWN);
            AppInput wheel;
            wheel.WheelY = -1;
            familyFrame(wheel);
            require(pager.SelectedFamily() == 0, "List scrolling must retain the selected family");
        } else {
            const bool back = scenario == PageCase::Back;
            if (back) for (size_t i = 0; i < familyArchives.size(); ++i) familyKey(BTN_DOWN);
            const int before = pager.SelectedFamily();
            AppInput arrow = pageTouch(back);
            familyFrame(arrow);
            require(pager.SelectedFamily() == before && imported.empty(),
                    "Pressing a family page control must not select or import");
            arrow.TouchDown = false;
            if (scenario == PageCase::Drag) {
                arrow.TouchX = arrow.TouchY = 1;
                familyFrame(arrow);
            } else if (scenario == PageCase::Cancel) {
                AppInput cancel;
                cancel.PointerCancelled = true;
                familyFrame(cancel);
            }
            arrow.Touching = false;
            arrow.TouchUp = true;
            if (scenario == PageCase::NextWithConfirm) arrow.Down = BTN_A;
            familyFrame(arrow);
            require(imported.empty(), "Releasing a family page control must not import in the same frame");
            if (scenario == PageCase::Drag || scenario == PageCase::Cancel) {
                require(pager.SelectedFamily() == -1, "An interrupted page gesture must keep the selection and visible list");
                AppInput first;
                first.DesktopPointer = desktop;
                first.TouchX = desktop ? 91 : 58;
                first.TouchY = desktop ? 90 : 39;
                first.TouchDown = first.Touching = true;
                familyFrame(first);
                first.TouchDown = first.Touching = false;
                first.TouchUp = true;
                familyFrame(first);
            }
        }
        const int expected = (scenario == PageCase::Next || scenario == PageCase::NextWithConfirm)
            ? int(familyArchives.size()) - 1 : 0;
        require(pager.SelectedFamily() == expected, "The family list must select the correct row after paging");
        familyKey(BTN_A);
        require(imported == familyArchives[size_t(expected)].Path, "Paging dispatched the wrong family archive");
    }
    std::cout << "PASS family page release selects the correct archive, including the partial last page\n";

    constexpr int16_t firstFamily = 100, finalFamily = firstFamily + 6;
    for (int16_t id = firstFamily; id <= finalFamily; ++id) {
        front::FamilyInfo info;
        info.ChunkID = id;
        info.Name = "Family " + std::to_string(id);
        info.Members.emplace_back();
        model.Families.push_back(std::move(info));
    }
    for (const bool back : {false, true}) {
        for (const bool archive : {false, true}) {
            pager.Show(&model, -1);
            pager.DrawBottom(familyCanvas);
            int16_t dispatched = -1;
            pager.OnMoveIn = [&](int16_t id) { dispatched = id; };
            pager.OnDelete = [&](int16_t id) { dispatched = id; };
            if (back) {
                for (const auto& family : model.Families) familyKey(BTN_DOWN);
            } else familyKey(BTN_DOWN);
            AppInput arrow = pageTouch(back);
            familyFrame(arrow);
            arrow.TouchDown = arrow.Touching = false;
            arrow.TouchUp = true;
            familyFrame(arrow);
            const int16_t expected = back ? firstFamily : finalFamily;
            require(pager.SelectedFamily() == expected && dispatched == -1,
                    "Paging the family bin must select the correct family before confirmation");
            if (archive) {
                AppInput remove;
                remove.DesktopPointer = desktop;
                require(pager.ButtonPos("delete", remove.TouchX, remove.TouchY), "Archive confirmation button missing");
                remove.TouchDown = remove.Touching = true;
                familyFrame(remove);
                remove.TouchDown = remove.Touching = false;
                remove.TouchUp = true;
                familyFrame(remove);
            } else familyKey(BTN_A);
            require(dispatched == expected, "The family bin dispatched the wrong household");
        }
    }
    std::cout << "PASS family bin passes the visible selection to move and archive callbacks\n";
    if (!desktop) {
        AppInput leavePicker;
        leavePicker.Down = BTN_B;
        map.Frame(leavePicker, 16, top, bottom);
        require(!map.Picking(), "The previous Vacation filter fixture must finish");
        const int touchX = 160, touchY = 140;
        const auto setLots = [&](bool bothExact) {
            // Touch at map (400,350). The later lot is drawn in front but
            // can contribute only a nearby pixel in the first two cases.
            auto& model = frontend->Model();
            auto exact = model.Lots.front();
            auto near = model.Lots.back();
            require(exact.House != near.House, "The fixture needs two distinct lots");
            exact.X = 400;
            near.X = bothExact ? 400 : 403;
            exact.Y = near.Y = 350;
            exact.Thumb.Resize(1, 1);
            near.Thumb.Resize(1, 1);
            exact.Thumb.Clear(RGBA(255, 0, 0));
            near.Thumb.Clear(RGBA(0, 255, 0));
            exact.Community = near.Community = true;
            exact.Exists = near.Exists = true;
            model.Lots = {std::move(exact), std::move(near)};
        };
        const auto tap = [&] {
            AppInput touch;
            touch.TouchX = touchX;
            touch.TouchY = touchY;
            touch.TouchDown = touch.Touching = true;
            map.Frame(touch, 16, top, bottom);
            touch.TouchDown = touch.Touching = false;
            touch.TouchUp = true;
            map.Frame(touch, 16, top, bottom);
        };
        map.Enter(front::Area::Neighbourhood);
        setLots(false);
        const auto exactHome = frontend->Model().Lots.front().House;
        map.SelectHouse(frontend->Model().Lots.back().House);
        tap();
        require(map.SelectedHouse() == exactHome && frontend->RequestedLot == -1,
                "A nearby lot stole the exact compact map touch");
        tap();
        require(frontend->RequestedLot == exactHome, "The exact compact map lot did not open");
        frontend->RequestedLot = -1;

        beginPick();
        destination = -2;
        setLots(false);
        const auto exactDestination = frontend->Model().Lots.front().House;
        map.SelectHouse(frontend->Model().Lots.back().House);
        tap();
        require(map.SelectedHouse() == exactDestination && destination == -2,
                "A nearby lot stole the exact Vacation destination touch");
        tap();
        require(destination == exactDestination, "The exact Vacation destination was not returned");

        map.Enter(front::Area::Neighbourhood);
        setLots(true);
        const auto foreground = frontend->Model().Lots.back().House;
        map.SelectHouse(frontend->Model().Lots.front().House);
        tap();
        require(map.SelectedHouse() == foreground, "Exact overlaps must pick the front lot");
        frontend->Model().Lots.back().X += 3;
        frontend->Model().Lots.front().X += 12;
        tap();
        require(frontend->RequestedLot == foreground, "The nearby hit fallback must still work");
        frontend->RequestedLot = -1;
        auto& axial = frontend->Model().Lots.front();
        auto& diagonal = frontend->Model().Lots.back();
        axial.X = 397;
        diagonal.Y = 353;
        map.SelectHouse(foreground);
        tap();
        require(map.SelectedHouse() == axial.House && frontend->RequestedLot == -1,
                "A further diagonal halo hit stole a nearer axial hit");
        diagonal.Y = 350;
        tap();
        require(map.SelectedHouse() == foreground && frontend->RequestedLot == -1,
                "Equally close halo hits must pick the front lot");
        std::cout << "PASS exact compact map and Vacation destinations outrank a neighbor's nearby pixels\n";
    }
    return 0;
}

static int lotActionGesture(App& app, LotSession& session) {
    app.Speed = 0;
    CheatState::Get().Sweep = false;
    auto& lot = *app.Lot();
    auto& holder = *lot.Holder;
    auto* actor = session.SelectedSim();
    require(actor && actor->Thread, "Gesture fixture needs a Sim with an action queue");
    const size_t firstQueue = actor->Thread->Queue.size();
    const int firstFunds = session.Budget();
    int x = 0, y = 0, worldX = 0, worldY = 0;
    std::string chair;
    frame16(app);
    const auto chairPosition = [&] {
        require(lot.ScriptObjectPos("chair", x, y, &chair) && lot.ViewToTop(x, y, worldX, worldY),
                "Gesture fixture could not find the original chair");
    };
    const auto start = [&] {
        AppInput touch;
        touch.DesktopPointer = app.IsDesktop();
        touch.TouchX = x;
        touch.TouchY = y;
        touch.Touching = touch.TouchDown = true;
        app.Frame(touch, 0);
        return touch;
    };
    const auto finish = [&](AppInput touch, int gesture) {
        touch.TouchDown = false;
        if (gesture == 0) {
            touch.TouchX = touch.TouchY = 1;
            app.Frame(touch, 0);
        } else if (gesture == 1) {
            AppInput lost;
            lost.DesktopPointer = app.IsDesktop();
            lost.PointerCancelled = lost.TouchUp = true;
            lost.TouchX = lost.TouchY = -1;
            app.Frame(lost, 0);
            // SDL suppresses the old mouse-up after loss of capture. Also
            // inject an old release in the compact path as a boundary check.
            if (app.IsDesktop()) return;
        }
        touch.Touching = false;
        touch.TouchUp = true;
        app.Frame(touch, 0);
    };
    chairPosition();
    for (int gesture = 0; gesture < 3; ++gesture) {
        lot.OpenPieAt(worldX, worldY);
        require(lot.Pie.IsOpen && lot.Pie.FindItem("Sit", x, y), "Chair menu did not present Sit");
        frame16(app);
        const auto touch = start();
        require(lot.Pie.IsOpen && actor->Thread->Queue.size() == firstQueue,
                "Radial press alone must not queue a Sim interaction");
        finish(touch, gesture);
        require(lot.Pie.IsOpen == (gesture != 2) && actor->Thread->Queue.size() == firstQueue + (gesture == 2),
                "Radial menu must queue exactly once after the click completes");
    }

    enum class RadialCommand { ConfirmOnPress, ConfirmWhileHeld, NavigateWhileHeld };
    for (const auto command : {RadialCommand::ConfirmOnPress, RadialCommand::ConfirmWhileHeld,
                               RadialCommand::NavigateWhileHeld}) {
        const auto before = actor->Thread->Queue.size();
        lot.OpenPieAt(worldX, worldY);
        require(lot.Pie.IsOpen && lot.Pie.FindItem("Sit", x, y), "Chair menu did not present Sit");
        frame16(app);
        auto touch = [&] {
            if (command != RadialCommand::ConfirmOnPress) return start();
            AppInput input;
            input.DesktopPointer = app.IsDesktop();
            input.TouchX = x;
            input.TouchY = y;
            input.Touching = input.TouchDown = true;
            input.Down = BTN_A;
            input.DesktopAccept = input.TextAccept = app.IsDesktop();
            app.Frame(input, 0);
            return input;
        }();
        touch.TouchDown = false;
        if (command == RadialCommand::ConfirmWhileHeld) {
            require(lot.Pie.IsOpen && actor->Thread->Queue.size() == before, "The touch already committed Sit");
            touch.Down = BTN_A;
            touch.DesktopAccept = touch.TextAccept = app.IsDesktop();
            app.Frame(touch, 0);
        } else if (command == RadialCommand::NavigateWhileHeld) {
            touch.Down = BTN_RIGHT;
            app.Frame(touch, 0);
        }
        const bool confirmed = command != RadialCommand::NavigateWhileHeld;
        require(lot.Pie.IsOpen != confirmed && actor->Thread->Queue.size() == before + size_t(confirmed),
                "Radial confirmation must activate the touch target, while direction alone keeps capture");
        touch.Down = 0;
        touch.DesktopAccept = touch.TextAccept = false;
        touch.Touching = false;
        touch.TouchUp = true;
        app.Frame(touch, 0);
        require(!lot.Pie.IsOpen && actor->Thread->Queue.size() == before + 1 &&
                actor->Thread->Queue.back()->Name.find("Sit") != std::string::npos,
                "Radial release must dispatch Sit once, including after controller input");
    }

    lot.SetMode(LotScreen::Mode::Buy);
    frame16(app);
    chairPosition();
    require(holder.PickUpAt(worldX, worldY) && holder.Holding && holder.Holding->CanDelete,
            "Sale fixture could not pick up a sellable chair");
    const auto id = holder.Holding->MoveTarget;
    const auto alive = [&] {
        const auto* object = session.VM()->GetObjectById(id);
        return object && !object->Dead;
    };
    const int value = holder.SaleValue(session.VM()->GetObjectById(id));
    require(value > 0 && alive(), "Sale fixture needs a valid price and live object");
    frame16(app);
    require(lot.ScriptButtonPos("hold_sell", x, y), "Could not find the displayed sale target");
    for (int gesture = 0; gesture < 3; ++gesture) {
        const auto touch = start();
        require(alive() && holder.Holding && session.Budget() == firstFunds,
                "Press alone must never remove an object or change funds");
        finish(touch, gesture);
        const bool sold = gesture == 2;
        require(alive() != sold && bool(holder.Holding) != sold && session.Budget() == firstFunds + (sold ? value : 0),
                "Only a completed click on Sell may remove the selected object and credit its price");
    }
    if (!app.IsDesktop()) {
        lot.Buy->Tap("cat0");
        for (size_t i = 0; i < lot.Buy->Current.size(); ++i) {
            if (lot.Buy->Select(int(i)) && holder.Holding) break;
        }
        require(holder.Holding && !holder.Holding->IsBought(), "Expected an unplaced buy preview");
        lot.Buy->DesktopQueryVisible = false;
        frame16(app);
        require(lot.ScriptButtonPos("hold_sell", x, y), "Cancel should occupy the toolbar's sale position for a new preview");
        const auto touch = start();
        require(bool(holder.Holding), "Press alone dropped the new preview");
        finish(touch, 2);
        require(!holder.Holding && session.Budget() == firstFunds + value, "Unplaced preview should cancel without touching funds");
    }
    std::cout << "PASS radial queues once on release and sale waits for release; " << chair << " credit=" << value << '\n';
    return 0;
}

static int tutorialGesture(App& app, LotSession& session) {
    app.Speed = 0;
    CheatState::Get().Sweep = false;
    auto* avatar = session.SelectedSim();
    require(avatar && session.VM()->RegisterTS1Tutorial(avatar), "Expected an adult to anchor the tutorial");
    PendingDialog lesson;
    lesson.Type = 4;
    lesson.Tutorial = true;
    lesson.Message = "Read the lesson before returning to the lot.";
    session.Dialogs.push_back(std::move(lesson));
    app.Frame({},0);
    require(app.DrawnFrame().modal && session.Dialogs.size() == 1, "The tutorial did not appear");
    for (int ending : {0,1,2,3}) {
        AppInput touch;
        touch.DesktopPointer = app.IsDesktop();
        touch.TouchX = app.IsDesktop() ? app.Top.Width-13 : 24;
        touch.TouchY = app.IsDesktop() ? 10 : 224;
        touch.TouchDown = touch.Touching = true;
        app.Frame(touch,0);
        require(app.DrawnFrame().modal == (ending < 3) && session.Dialogs.size() == 1,
                "Pressing the tutorial toggle must keep the current disclosure");
        touch.TouchDown = false;
        if (ending == 0) { touch.TouchX = touch.TouchY = 1; app.Frame(touch,0); }
        if (ending == 1) {
            AppInput canceled;
            canceled.DesktopPointer = app.IsDesktop();
            canceled.PointerCancelled = true;
            app.Frame(canceled,0);
        }
        touch.TouchUp = true;
        touch.Touching = false;
        app.Frame(touch,0);
        std::cout << "Tutorial gesture " << ending << " visible=" << app.DrawnFrame().modal
                  << " queued=" << session.Dialogs.size() << '\n';
        require(app.DrawnFrame().modal == (ending != 2) && session.Dialogs.size() == 1,
                "Tutorial toggle should follow a matched touch while leaving its VM notice pending");
    }
    std::cout << "PASS tutorial can collapse and reopen after a completed gesture, with its VM notice still pending\n";
    return 0;
}

int main(int argc,char**argv){try{
 require(argc==5,"usage: frame-boundary DATA SAVE CACHE dialog|notice|travel|normal|edge|presented|vacation-picker|loading-art|audio-home|audio-downtown|audio-studio|audio-resume-studio|compact-tutorial|compact-focus|compact-object-hover|compact-catalog|compact-lighting|desktop-lighting|compact-rezone|compact-parity|compact-live-assets|compact-save|desktop-reopen|compact-wardrobe|desktop-wardrobe|compact-build-repeat|desktop-build-repeat|compact-cas-default|desktop-cas-default|compact-zodiac|desktop-zodiac|compact-visit-art|desktop-visit-art|compact-old-town-art|desktop-old-town-art|compact-spellbook|desktop-spellbook|compact-phonebook|desktop-phonebook|compact-details|desktop-details|compact-popup|desktop-popup|compact-cas-text|desktop-cas-text|switch-cas-text|desktop-vm-entry|portable-vm-entry|compact-download-save|desktop-download-reopen|desktop-download-absent");
 if(std::string(argv[4])=="loading-art")return loadingArt(argv[1]);
 const std::string mode=argv[4];
 const bool compact = mode.rfind("compact-",0)==0;
 const bool portableVMEntry = mode == "portable-vm-entry";
 const bool vmEntry = portableVMEntry || mode == "desktop-vm-entry";
 const bool casText = mode == "switch-cas-text" || mode == "desktop-cas-text" || mode == "compact-cas-text";
 const bool phonebookPages = mode.rfind("phonebook-pages-",0)==0;
 const bool casReading = mode=="portable-cas-reading" || mode=="compact-cas-reading";
 const bool popupPortrait = mode=="desktop-popup-definition-portrait";
 const bool cancelTutorial = mode=="compact-tutorial-options" || mode=="desktop-tutorial-options";
 const bool lighting = mode=="compact-lighting" || mode=="desktop-lighting";
 const bool pause = mode=="compact-pause-label" || mode=="desktop-pause-label" || mode=="portable-pause-label";
 const bool buildHUD = mode=="compact-build-hud" || mode=="desktop-build-hud" || mode=="portable-build-hud";
 const bool editorHUD = mode=="desktop-editor-pause" || mode=="portable-editor-pause";
 const bool zodiac = mode=="desktop-zodiac" || mode=="compact-zodiac";
 const bool workDetail = mode=="compact-live-work" || mode=="desktop-live-work";
 const bool expansionDetail = mode.rfind("desktop-expansion-",0)==0 || mode.rfind("portable-expansion-",0)==0;
 const bool lotAction = mode=="compact-lot-gesture" || mode=="desktop-lot-gesture";
 const bool tutorialTouch = mode=="compact-tutorial-gesture" || mode=="desktop-tutorial-gesture";
 // Compact fixtures exercise presentation and input without independent
 // lot scripts introducing dialogs at the same frame boundary.
 if(compact || mode=="desktop-visit-art" || mode=="desktop-old-town-art")CheatState::Get().Sweep=false;
 bool titleMusicRequested = false;
 App a;App::Config c;c.DataRoot=argv[1];c.SaveRoot=argv[2];c.CacheDir=argv[3];c.Desktop=!compact;c.SkipIntro=true;c.VMBudgetMs=0;
 const bool localizedCas = mode=="compact-cas-localization" || mode=="compact-cas-thai";
 if (pause || workDetail || localizedCas)
     c.LanguageCode=workDetail ? 14 : mode=="compact-cas-thai" ? 19 : 15;
 if (buildHUD || editorHUD) c.LanguageCode = 14;
 c.PortableControls=casReading || mode=="portable-desktop-touch" || mode=="portable-queue-touch" ||
                    mode=="portable-moving-live-touch" ||
                    (phonebookPages && mode!="phonebook-pages-wheel");
 if (mode=="portable-pause-label" || mode=="portable-build-hud" || mode=="portable-editor-pause" || portableVMEntry) c.PortableControls = true;
 if(expansionDetail) {
     c.PortableControls=mode.rfind("portable-",0)==0;
     c.LanguageCode=std::stoi(mode.substr(mode.find_last_of('-')+1));
 }
 const bool audioTest = mode == "audio-home" || mode == "audio-downtown" ||
                        mode == "audio-studio" || mode == "audio-resume-studio";
 if (audioTest || mode=="compact-options-help") {
     c.InitAudio = [&](bool, int) {
         simaudio::GameAudio::Config sound;
         sound.DataRoot = c.DataRoot;
         require(simaudio::GameAudio::Get().Init(sound), "initializing sound fixture");
         simaudio::GameAudio::Get().Log = [&](const std::string& event) {
             if (event.rfind("bkground_load:", 0) == 0) titleMusicRequested = true;
         };
     };
 }
 require(a.Init(c),"init failed");
 if (editorHUD) return editorPauseLayout(a,c.PortableControls);
 if(casReading)return casModalReading(a,c.DataRoot,c.SaveRoot,c.CacheDir);
 if (mode=="desktop-cas-capture" || mode=="compact-cas-capture") {
     int x=0, y=0;
     require(a.ScriptHousePos(69,x,y), "CAS capture fixture did not finish game startup");
     return casModalCapture(c.Desktop,c.DataRoot,c.SaveRoot);
 }
 if(localizedCas)return compactCasLocalization(c.DataRoot,c.SaveRoot,mode=="compact-cas-thai");
 if (mode=="desktop-cas-default" || mode=="compact-cas-default" || casText) {
  int x=0,y=0;
  require(a.ScriptHousePos(69,x,y),"CAS fixture did not finish the game startup");
  if(casText)
   return casUnicode(c.Desktop,c.DataRoot,c.SaveRoot,mode=="switch-cas-text");
  return casDefault(c.Desktop,c.DataRoot,c.SaveRoot);
 }
 if (audioTest) return lotLoadingAudio(a, mode, titleMusicRequested);
 if(mode=="presented")return presented(a);
 if(mode=="desktop-credits" || mode=="compact-credits")return creditsPresentation(a);
 if(mode=="desktop-old-town-art" || mode=="compact-old-town-art")return oldTownArt(a);
 if(mode=="compact-rezone")return compactRezone(a);
 if(mode=="compact-map-toolbar-targets")return compactMapToolbarTargets(a,c.CacheDir);
 if(mode=="compact-retry-import" || mode=="desktop-retry-import")return retryableMapImports(a);
 if(mode=="compact-map-gesture" || mode=="desktop-map-gesture")return mapPointerGesture(a);
 if(mode=="compact-parity"){
  a.Front()->Settings().AutonomyLevel=0;
  a.Front()->Settings().FreeWill=true;
 }
 const bool looseDownload = mode=="compact-download-save" || mode=="desktop-download-reopen" || mode=="desktop-download-absent";
 const bool crossSave = mode=="compact-save" || mode=="desktop-reopen" || looseDownload;
 const bool newLotChecks = mode=="desktop-wardrobe" || mode=="compact-wardrobe" ||
                           mode=="desktop-build-repeat" || mode=="compact-build-repeat" ||
                           mode=="desktop-visit-art" || mode=="compact-visit-art" ||
                           mode=="desktop-spellbook" || mode=="compact-spellbook" ||
                           mode=="desktop-phonebook" || mode=="compact-phonebook" ||
                           mode=="desktop-details" || mode=="compact-details" ||
                           mode=="desktop-popup" || mode=="compact-popup" || vmEntry || phonebookPages || cancelTutorial || popupPortrait ||
                           mode=="portable-desktop-touch" || mode=="desktop-visible-queue" || mode=="portable-queue-touch" ||
                           mode=="portable-moving-live-touch" || mode=="compact-moving-live-touch" ||
                           pause || buildHUD || workDetail || expansionDetail || zodiac || lotAction || tutorialTouch;
 const int house=(compact || lighting || crossSave || newLotChecks)?69:mode=="vacation-picker"?5:9;
 int x=0,y=0;for(int i=0;i<240&&!a.ScriptHousePos(house,x,y);++i)a.Frame(AppInput{},0);require(a.ScriptHousePos(house,x,y),"house missing");click(a,x,y);
 if(compact && a.CurrentMode()==App::Mode::Front)click(a,x,y);
 for(int i=0;i<240&&!a.Session();++i)a.Frame(AppInput{},0);require(a.Session()&&a.CurrentMode()==App::Mode::Live,"house not live");
 auto s=a.Session();
 if(compact || lighting || crossSave || newLotChecks)s->Dialogs.clear(); // The copied house also has authentic startup notices.
 else require(s->Dialogs.empty(),"unexpected baseline dialog");
 auto vm=s->VM();
 if(mode=="vacation-picker")return vacationPicker(a,*s);
 if(mode=="compact-tutorial")return compactTutorial(a,*s);
 if(mode=="compact-options-touch-geometry")return compactOptionsTouchGeometry(a);
 if(mode=="compact-options-help")return compactOptionsHelp(a);
 if(mode=="compact-preview-coordinates")return compactPreviewCoordinates(a);
 if(mode=="compact-residual-panels")return compactResidualPanels(a,*s);
 if(cancelTutorial)return cancelTutorialFromOptions(a,*s);
 if(mode=="compact-focus")return compactFocus(a,*s);
 if(mode=="portable-desktop-touch")return portableDesktopTouch(a,*s);
 if(mode=="desktop-visible-queue" || mode=="portable-queue-touch")return desktopVisibleQueue(a,*s,c.PortableControls);
 if(mode=="portable-moving-live-touch" || mode=="compact-moving-live-touch")return movingLiveTouch(a,*s);
 if(mode=="compact-object-hover")return compactObjectHover(a,*s);
 if(mode=="compact-catalog")return compactCatalog(a,*s);
 if(mode=="compact-parity")return compactParity(a,*s);
 if(lotAction)return lotActionGesture(a,*s);
 if(tutorialTouch)return tutorialGesture(a,*s);
 if(mode=="compact-live-assets")return compactLiveAssets(a,*s);
 if(pause)return pauseLabel(a,c.Desktop);
 if(buildHUD)return buildHud(a,*s,c.Desktop,c.PortableControls);
 if(zodiac)return liveZodiac(a,*s,c.Desktop);
 if(workDetail)return liveWorkDetail(a,*s,c.Desktop);
 if(expansionDetail)return desktopExpansionDetail(a,*s,c.PortableControls,c.LanguageCode);
 if(mode=="desktop-wardrobe" || mode=="compact-wardrobe")return wardrobe(a,*s);
 if(mode=="desktop-build-repeat" || mode=="compact-build-repeat")return buildRepeat(a,*s);
 if(mode=="desktop-visit-art" || mode=="compact-visit-art")return visitArt(a,*s);
 if(mode=="desktop-spellbook" || mode=="compact-spellbook")return spellbookParity(a,*s);
 if(mode=="desktop-phonebook" || mode=="compact-phonebook")return phonebookParity(a,*s);
 if(phonebookPages)return phonebookParity(a,*s,std::string_view(mode).substr(16));
 if(mode=="desktop-details" || mode=="compact-details")return catalogDetailsParity(a,*s);
 if(mode=="desktop-popup" || mode=="compact-popup")return ordinaryPopup(a,*s);
 if(vmEntry)return desktopVMPagedEntry(a,*s,portableVMEntry);
 if(popupPortrait)return popupDefinitionPortrait(a,*s);
 if(looseDownload)return looseDownloadRoundTrip(a,*s,mode);
 if(mode=="compact-save")return compactSave(a,*s);
 if(mode=="desktop-reopen")return desktopReopen(*s);
 if(lighting)return worldLighting(a,*s);
 bool hook=false;int64_t boundary=0;const auto before=s->Updates;
 vm->OnTraceInstruction=[&](auto*,uint16_t,int){if(hook||mode=="normal"||(mode=="edge"&&s->Updates-before<151))return;hook=true;boundary=s->Updates+1;
  if(mode=="travel"){require(bool(vm->OnRequestLotSwitch),"App travel consumer missing");vm->OnRequestLotSwitch(-1);}
  else {PendingDialog d;d.Title="Scheduling fixture";d.Message="A controlled callback boundary.";d.HasYes=true;d.Block=mode=="dialog"||mode=="edge";s->Dialogs.push_back(d);}
 };
 a.Speed=3;a.Frame(AppInput{},1000);vm->OnTraceInstruction=nullptr;
 const auto after=s->Updates;const bool stop=mode=="dialog"||mode=="travel"||mode=="edge";
 std::cout<<"FRAME_BOUNDARY mode="<<mode<<" before="<<before<<" boundary="<<boundary<<" after="<<after<<" hook="<<hook<<"\n";
 require(after>before,"ordinary simulation never advanced");if(stop)require(hook&&after==boundary,"App ran updates after a blocking frontend boundary");else require(after-before>2,"ordinary or nonblocking notice stalled simulation");
 if(mode=="edge") {require(s->Dialogs.size()==1&&s->Dialogs.front().Title=="Scheduling fixture","controlled dialog changed");s->Dialogs.clear();const auto resumed=s->Updates;a.Frame(AppInput{},2);std::cout<<"FRAME_RESUME delta="<<(s->Updates-resumed)<<"\n";require(s->Updates==resumed+1,"discarded frame budget left a negative update debt");}
 std::cout<<"PASS no Save/travel Frame processed, no dialog response, diagnostic callback only\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
