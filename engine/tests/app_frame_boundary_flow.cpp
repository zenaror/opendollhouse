/* SPDX-License-Identifier: MPL-2.0 */
// Asset-backed App frame scheduling fixture. No input saves or state edits.
#include "app/App.h"
#include "app/front/FrontEnd.h"
#include "app/front/ResGraphics.h"
#include "audio/GameAudio.h"
#include "content/ContentManager.h"
#include "content/TS1NeighbourProvider.h"
#include "files/formats/iff/chunks/STR.h"
#include "odh/loading_label.hpp"
#include "simantics/VM.h"
#include <iostream>
#include <stdexcept>
using namespace simapp;
static void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
static void click(App& a,int x,int y){AppInput i;i.DesktopPointer=true;i.TouchX=x;i.TouchY=y;i.TouchDown=i.Touching=true;a.Frame(i,0);i.TouchDown=i.Touching=false;i.TouchUp=true;a.Frame(i,0);}

// Exercise the actual App/front-end draw path. Fixture publication is limited
// to PendingDialog, just as the scheduling modes below use the VM callback.
static void frame16(App& a,AppInput input=AppInput{}){a.Frame(input,16);}
static void button16(App& a,uint32_t button){AppInput input;input.Down=button;frame16(a,input);}
static void click16(App& a,int x,int y){AppInput input;input.DesktopPointer=true;input.TouchX=x;input.TouchY=y;input.TouchDown=input.Touching=true;frame16(a,input);input.TouchDown=input.Touching=false;input.TouchUp=true;frame16(a,input);}
static void reportPresented(const App& a,const char* step){
 const auto& p=a.DrawnFrame();
 std::cout<<"PRESENTED_FIXTURE step="<<step<<" scene="<<int(p.scene)<<" house="<<p.house<<" area="<<p.area
  <<" modal="<<p.modal<<" family_picker="<<p.family_picker<<" destination_picker="<<p.destination_picker
  <<" cheats="<<p.cheats<<" pie="<<p.pie<<"\n";
}
static bool plainMap(const FramePresentation& p){return p.scene==FramePresentation::Scene::Map&&!p.modal&&!p.family_picker&&!p.destination_picker&&!p.cheats&&!p.pie;}
static bool plainLot(const FramePresentation& p){return p.scene==FramePresentation::Scene::Lot&&p.house==9&&!p.modal&&!p.family_picker&&!p.destination_picker&&!p.cheats&&!p.pie;}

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
 for(const auto* resource:{"kNeighborhoodGo","kDTGo","kVacationGo","kVacationGo2","kStudiotownGo","kMagicLandGo"}) {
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
 std::cout<<"PASS: six clean desktop destination pictures; localized handheld status, single/dual screen homes, progress."<<std::endl;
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

int main(int argc,char**argv){try{
 require(argc==5,"usage: frame-boundary DATA SAVE CACHE dialog|notice|travel|normal|edge|presented|vacation-picker|loading-art|audio-home|audio-downtown|audio-studio|audio-resume-studio");
 if(std::string(argv[4])=="loading-art")return loadingArt(argv[1]);
 const std::string mode=argv[4];
 bool titleMusicRequested = false;
 App a;App::Config c;c.DataRoot=argv[1];c.SaveRoot=argv[2];c.CacheDir=argv[3];c.Desktop=true;c.SkipIntro=true;c.VMBudgetMs=0;
 const bool audioTest = mode == "audio-home" || mode == "audio-downtown" ||
                        mode == "audio-studio" || mode == "audio-resume-studio";
 if (audioTest) {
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
 if (audioTest) return lotLoadingAudio(a, mode, titleMusicRequested);
 if(mode=="presented")return presented(a);
 const int house=mode=="vacation-picker"?5:9;
 int x=0,y=0;for(int i=0;i<240&&!a.ScriptHousePos(house,x,y);++i)a.Frame(AppInput{},0);require(a.ScriptHousePos(house,x,y),"house missing");click(a,x,y);
 for(int i=0;i<240&&!a.Session();++i)a.Frame(AppInput{},0);require(a.Session()&&a.CurrentMode()==App::Mode::Live,"house not live");
 auto s=a.Session();require(s->Dialogs.empty(),"unexpected baseline dialog");auto vm=s->VM();
 if(mode=="vacation-picker")return vacationPicker(a,*s);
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
