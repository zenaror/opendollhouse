// SPDX-License-Identifier: MPL-2.0
// Asset-backed persistence boundary test. Supply isolated SAVE/CACHE roots.
// Saves an ordinary cooking notice before and immediately after normal UI OK.
// Saving with a modal through SaveLot is a prepared boundary, not a claim that
// the player's Save button is accessible while that modal is displayed.
#include "app/App.h"
#include "app/ui/CheatState.h"
#include "app/cas/CASTextInput.h"
#include "app/front/FrontEnd.h"
#include "app/front/LotSave.h"
#include "simantics/VM.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMDialogOperand.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/utils/VMTS1LotSaver.h"
#include "files/formats/iff/IffRawFile.h"
#include "tools/json.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
namespace fs = std::filesystem;
using namespace simapp;
using namespace FSO::SimAntics;
using namespace FSO::SimAntics::Engine;
using namespace FSO::Files::Formats::IFF;
static void need(bool ok, const std::string& why) { if (!ok) throw std::runtime_error(why); }
static void click(App& app, int x, int y) {
    AppInput i; i.DesktopPointer=true; i.TouchX=x; i.TouchY=y;
    i.TouchDown=i.Touching=true; app.Frame(i,0);
    i.TouchDown=i.Touching=false; i.TouchUp=true; app.Frame(i,0);
}
static void button(App& app, const std::string& name) {
    int x=0,y=0; need(app.ScriptButtonPos(name,x,y),"missing button "+name); click(app,x,y);
}
static void consoleText(App& app, bool accepted, const std::string& text) {
    AppInput input;
    input.ConsoleText = AppInput::ConsoleTextResult{accepted, text};
    app.Frame(input, 0);
}
static void checkCasConsoleText(App& app) {
    button(app, "movein");
    button(app, "add");
    for (int i=0; i<4; ++i) app.Frame(AppInput{}, 0);
    button(app, "familyname");
    auto field = app.ActiveConsoleTextField();
    need(field && field->Value.empty() && field->MaxLength == 20, "CAS surname input was not initialized");
    const auto* identity = field->Identity;
    const std::string surname = u8"José 雪";
    consoleText(app, true, surname);
    need(!app.ActiveConsoleTextField(), "CAS native Submit left the surname field editing");
    button(app, "familyname");
    field = app.ActiveConsoleTextField();
    need(field && field->Identity == identity && field->Value == surname, "CAS keyboard does not start with the existing surname");
    consoleText(app, false, "unsubmitted");
    button(app, "familyname");
    field = app.ActiveConsoleTextField();
    need(field && field->Value == surname, "CAS native Cancel changed the surname");
    consoleText(app, true, u8"Lúcia 東京");
    button(app, "familyname");
    field = app.ActiveConsoleTextField();
    need(field && field->Value == u8"Lúcia 東京", "CAS native Submit appended to the surname");
    consoleText(app, false, "");
    button(app, "add");
    button(app, "bio");
    field = app.ActiveConsoleTextField();
    need(field && field->Multiline, "CAS bio did not request a multiline keyboard");
    const std::string bio = u8"Café\n東京";
    consoleText(app, true, bio);
    need(!app.ActiveConsoleTextField(), "CAS native Submit inserted a newline instead of ending bio editing");
    button(app, "bio");
    field = app.ActiveConsoleTextField();
    need(field && field->Value == bio, "CAS native Submit lost multiline UTF-8");
    AppInput physicalReturn;
    physicalReturn.TextEvents.push_back({AppInput::TextEvent::Type::Accept, {}});
    app.Frame(physicalReturn, 0);
    field = app.ActiveConsoleTextField();
    need(field && field->Value == bio + '\n', "physical Return stopped inserting a bio newline");
}
static std::vector<uint8_t> state(LotSession& session) {
    VMTS1LotSaver saver(session.VM());
    std::vector<uint8_t> house;
    const bool captured = saver.BuildHouse(session.LoadedHousePath, house);
    need(captured, saver.Error);
    IffRawFile raw;
    std::string error;
    const bool parsed = raw.Parse(house, &error);
    need(parsed, error);
    const auto chunk=raw.Find("ODHI",1); need(chunk&&chunk->Data.size()>8,"missing ODHI");
    auto bytes=chunk->Data; std::fill(bytes.begin()+4,bytes.begin()+8,0); return bytes;
}
static std::vector<uint8_t> read(const fs::path& path) {
    std::ifstream in(path,std::ios::binary); need(bool(in),"cannot read state");
    return {std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>()};
}
static void save(App& app, const fs::path& expected) {
    auto s=app.Session(); const auto before=state(*s); const int budget=s->Budget();
    std::string error,log; need(front::SaveLot(*s,error,log),"SaveLot: "+error);
    need(app.Front()->SaveNeighbourhood(),"SaveNeighbourhood: "+app.Front()->Error);
    const auto after=state(*s); need(after==before&&s->Budget()==budget,"Save mutated live state");
    std::ofstream out(expected,std::ios::binary);
    out.write(reinterpret_cast<const char*>(after.data()),after.size()); need(bool(out),"cannot write expected state");
}
static bool cooking(const PendingDialog& d) {
    return d.Block&&d.Title=="Congratulations!"&&d.Message.find(" has received 1 Cooking Skill Point.")!=std::string::npos;
}
int main(int argc,char** argv) {
    fs::path output; std::string result,error,message; int caller=0; bool exact=false;
    try {
        need(argc==8,"usage: pending-save|pending-fresh|answered-fresh|save-current|fresh-current|text-desktop|text-compact|text-console|cas-console DATA SAVE CACHE HOUSE REPORT STATE");
        const std::string mode=argv[1]; output=argv[6];
        const bool textEntry = mode=="text-desktop" || mode=="text-compact" || mode=="text-console";
        need(textEntry||mode=="cas-console"||mode=="pending-save"||mode=="pending-fresh"||mode=="answered-fresh"||mode=="save-current"||mode=="fresh-current","unknown mode");
        const auto data=fs::weakly_canonical(argv[2]),saveRoot=fs::weakly_canonical(argv[3]),cache=fs::weakly_canonical(argv[4]);
        const auto inside=[](const fs::path& a,const fs::path& b) { auto r=a.lexically_relative(b); return !r.empty()&&*r.begin()!=".."; };
        need(data!=saveRoot&&!inside(saveRoot,data)&&!inside(data,saveRoot)&&!inside(cache,data)&&!inside(cache,saveRoot),"separate DATA/SAVE/CACHE roots required");
        for(const auto& artifact:{fs::weakly_canonical(output),fs::weakly_canonical(argv[7])})
            need(!inside(artifact,data)&&!inside(artifact,saveRoot)&&!inside(artifact,cache),"report/state must be outside data/save/cache roots");
        App app; App::Config cfg; cfg.Desktop=mode!="text-compact";cfg.HostFocusEvents=true; cfg.SkipIntro=true; cfg.VMBudgetMs=0; cfg.LanguageCode=1;
        cfg.DataRoot=data.string(); cfg.SaveRoot=saveRoot.string(); cfg.CacheDir=cache.string(); need(app.Init(cfg),"App init failed");
        app.Front()->FinishBootNow(); app.SetHostFocused(false); app.Speed=0; app.Frame(AppInput{},0);
        if (mode=="cas-console") {
            app.SetHostFocused(true);
            checkCasConsoleText(app);
            result="PASS_CAS_CONSOLE_TEXT_UTF8";
        } else {
        int x=0,y=0; need(app.ScriptHousePos(std::stoi(argv[5]),x,y),"house absent"); click(app,x,y);
        if (!cfg.Desktop && app.CurrentMode() == App::Mode::Front) click(app,x,y);
        for(int i=0;i<240&&!app.Session()&&app.CurrentMode()!=App::Mode::Error;++i)app.Frame(AppInput{},0);
        auto s=app.Session(); need(s&&app.CurrentMode()==App::Mode::Live,"App load: "+app.Log);
        need(s->Updates==0,"load advanced before fresh inspection");
        app.SetHostFocused(true);
        if (textEntry) {
            // Keep authentic lot controllers from queueing unrelated notices
            // when the synthetic dialog releases its blocking state.
            CheatState::Get().Sweep = false;
            using FSO::SimAntics::Primitives::VMDialogResult;
            using FSO::SimAntics::Primitives::VMDialogType;
            VMEntity* owner = nullptr;
            for (auto* entity : s->VM()->Entities) {
                if (entity && !entity->Dead && entity->Thread && !entity->Thread->BlockingState &&
                    s->VM()->GetObjectById(entity->ObjectID) == entity) {
                    owner = entity;
                    break;
                }
            }
            need(owner && s->Dialogs.empty(),"text fixture needs a caller and an empty dialog queue");
            auto wait = std::make_shared<VMDialogResult>();
            wait->Type = VMDialogType::TextEntry;
            wait->HasDisplayed = true;
            owner->Thread->BlockingState = wait;
            PendingDialog prompt;
            prompt.Title = "Test name";
            prompt.Message = "Enter a name";
            prompt.Type = uint8_t(wait->Type);
            prompt.CallerID = owner->ObjectID;
            prompt.Block = true;
            s->Dialogs.push_back(prompt);
            app.Frame(AppInput{},0);
            need(app.WantsTextInput() == cfg.Desktop,"text prompt selected the wrong keyboard");
            const std::string name = u8"José 雪";
            if (mode=="text-console") {
                auto field = app.ActiveConsoleTextField();
                need(field && field->OpenKeyboard && field->Value.empty(), "VM native text field was not offered");
                AppInput edit;
                edit.TextEvents.push_back({AppInput::TextEvent::Type::Insert,u8"prévio"});
                app.Frame(edit,0);
                consoleText(app,false,"unsubmitted");
                field = app.ActiveConsoleTextField();
                need(field && !field->OpenKeyboard && field->Value==u8"prévio" && !wait->Responded &&
                    s->Dialogs.size()==1,"VM native Cancel consumed the prompt or changed its text");
                button(app,"simdlg0");
                field = app.ActiveConsoleTextField();
                need(field && field->OpenKeyboard && !wait->Responded,"VM OK did not reopen the native text field");
                consoleText(app,true,name);
            } else if (cfg.Desktop) {
                AppInput input;
                input.TextEvents.push_back({AppInput::TextEvent::Type::Insert,name});
                input.TextAccept = true;
                app.Frame(input,0);
            } else {
                AppInput accept;
                accept.Down = BTN_A;
                app.Frame(accept,0);
                need(!s->Dialogs.empty() && !wait->Responded,"native keyboard cancellation answered the VM");
                cas::CASQueueScriptedText(name);
                app.Frame(accept,0);
            }
            const bool answered = std::none_of(s->Dialogs.begin(), s->Dialogs.end(), [&](const auto& dialog) {
                return dialog.Type == uint8_t(VMDialogType::TextEntry) && dialog.Title == "Test name";
            });
            need(answered && wait->Responded && wait->ResponseCode == 0 && wait->ResponseText == name,
                 "the dialog did not deliver the original UTF-8 response to its caller");
            need(!app.WantsTextInput(),"closing the text dialog retained keyboard input");
            result = mode=="text-console" ? "PASS_CONSOLE_VM_TEXT_UTF8" :
                cfg.Desktop ? "PASS_DESKTOP_VM_TEXT_UTF8" : "PASS_COMPACT_VM_TEXT_UTF8";
        } else if(mode=="save-current") {
            save(app,argv[7]); result="PASS_CURRENT_SAVE_REQUIRES_FRESH";
        } else if(mode=="pending-save") {
            button(app,"speed1");
            for(int i=0;i<1500&&s->Dialogs.empty();++i)app.Frame(AppInput{},1000./60.);
            need(s->Dialogs.size()==1&&cooking(s->Dialogs.front()),"expected single normal cooking notice");
            const auto& notice=s->Dialogs.front(); caller=notice.CallerID; message=notice.Message;
            auto e=s->VM()->GetObjectById(caller); need(e&&e->Thread&&e->Thread->BlockingState,"notice has no wait state");
            need(!e->Thread->BlockingState->Responded,"notice already answered");
            save(app,argv[7]); result="PASS_PENDING_SAVE_REQUIRES_FRESH";
        } else {
            exact=state(*s)==read(argv[7]); need(exact,"fresh execution differs from saved state");
            if(mode=="fresh-current") {
                result="PASS_CURRENT_FRESH_EXACT_EXECUTION";
            } else if(mode=="pending-fresh") {
                need(s->Dialogs.size()==1&&cooking(s->Dialogs.front()),"fresh pending notice not presented before first tick");
                caller=s->Dialogs.front().CallerID; message=s->Dialogs.front().Message;
                auto e=s->VM()->GetObjectById(caller); auto wait=e&&e->Thread?e->Thread->BlockingState:nullptr;
                need(wait&&!wait->Responded,"pending wait missing");
                button(app,"simdlg0");
                need(s->Updates==0&&s->Dialogs.empty()&&wait->Responded&&e->Thread->BlockingState==wait,"normal OK did not retain unconsumed response boundary");
                // Same profile, second isolated process: replace pending snapshot
                // with answered state only after exact restoration was checked.
                save(app,argv[7]); result="PASS_PENDING_FRESH_AND_ANSWERED_SAVE_REQUIRES_FRESH";
            } else {
                need(s->Dialogs.empty(),"accepted response displayed again");
                VMEntity* owner=nullptr;
                for(auto e:s->VM()->Entities)if(e&&!e->Dead&&e->Thread&&e->Thread->BlockingState) {
                    need(!owner,"unexpected additional response state"); owner=e;
                }
                need(owner&&owner->Thread->BlockingState->Responded,"fresh accepted response missing");
                caller=owner->ObjectID; const auto resets=s->Resets; const int budget=s->Budget();
                button(app,"speed1");
                for(int i=0;i<8&&owner->Thread->BlockingState;++i)app.Frame(AppInput{},1000./60.);
                need(!owner->Thread->BlockingState&&s->Resets==resets&&s->Budget()==budget,"accepted response did not continue normally");
                need(std::none_of(s->Dialogs.begin(),s->Dialogs.end(),[&](const auto& d){return d.CallerID==caller;}),"consumed response re-prompted");
                result="PASS_ANSWERED_FRESH_CONSUMED_ONCE";
            }
        }
        }
    } catch(const std::exception& e) { result="FAIL_OR_BLOCKED"; error=e.what(); }
    if(!output.empty()) {
        std::ofstream out(output);
        out<<"{\"status\":"<<json_utf8(result)<<",\"error\":"<<json_utf8(error)<<",\"caller\":"<<caller
           <<",\"message\":"<<json_utf8(message)<<",\"fresh_exact\":"<<(exact?"true":"false")
           <<",\"scope\":\"asset-backed production App/SaveLot; modal Save and zero-dt response boundary are deliberately prepared; no natural player timing claim\"}\n";
    }
    std::cout<<result<<": "<<error<<'\n'; return error.empty()?0:1;
}
