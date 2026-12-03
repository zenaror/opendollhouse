/* SPDX-License-Identifier: MPL-2.0 */
#include "app/LotScreen.h"
#include "app/App.h"
#include "app/build/UIBuildMode.h"
#include "app/build/UIFloorPainter.h"
#include "app/buy/UICatalog.h"
#include "content/ContentManager.h"
#include "files/formats/iff/IffRawFile.h"
#include "simantics/VMContext.h"
#include "simantics/VMArchitecture.h"
#include "simantics/utils/VMTS1LotSaver.h"
#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <utility>
#include "app/buy/UIObjectHolder.h"
#include <cstdio>
#include <stdexcept>

static void Require(bool value,const char* message){if(!value)throw std::runtime_error(message);}

static void RoofBuildHistory(simapp::App& app) {
    auto& session = *app.Session();
    auto& build = *app.Lot()->Build;
    auto* arch = session.Context()->Architecture();
    auto* roofs = FSO::Content::Content::Get()->WorldRoofs.get();
    const auto originalPitch = arch->RoofPitch;
    const auto originalStyle = arch->RoofStyle;
    const bool originalUserSet = arch->RoofUserSet;
    Require(roofs && roofs->Count() > 1 && originalStyle < uint32_t(roofs->Count()),
            "fixture requires two or more roof styles");

    using namespace FSO::SimAntics::Model;
    const auto pattern = build.Current[1]->ResID;
    int floorX = 0, floorY = 0;
    for (int y = 2; y + 2 < arch->Height && floorY == 0; ++y) {
        for (int x = 2; x + 2 < arch->Width; ++x) {
            if (arch->GetFloor(x, y, 1).Pattern != 0) continue;
            VMArchitectureCommand floor;
            floor.Type = VMArchitectureCommandType::FLOOR_RECT;
            floor.x = x;
            floor.y = y;
            floor.level = 1;
            floor.pattern = pattern;
            std::vector<VMArchitectureCommand> commands{floor};
            int cost = 0;
            if (!session.RunArchitecture(commands, cost) || arch->GetFloor(x, y, 1).Pattern != pattern) continue;
            floorX = x;
            floorY = y;
            break;
        }
    }
    Require(floorY != 0 && session.CanChangeBuildHistory(false), "fixture floor must enter history");
    const int budget = session.Budget();
    const int spent = session.ArchitectureSpent;

    build.SetTool(simapp::UIBuildMode::Tool::Roof);
    const auto pitchButton = originalPitch == 1.0f ? "sub0" : "sub2";
    const float newPitch = originalPitch == 1.0f ? 0.4f : 1.0f;
    const uint32_t newStyle = (originalStyle + 1u) % uint32_t(roofs->Count());
    const std::string styleButton = "roofstyle" + std::to_string(newStyle);
    const auto matches = [&](float pitch, uint32_t style) {
        return arch->RoofPitch == pitch && arch->RoofStyle == style;
    };
    Require(build.Tap(pitchButton) && matches(newPitch, originalStyle), "pitch must preserve style");
    Require(build.Tap(styleButton) && matches(newPitch, newStyle), "style must preserve pitch");
    Require(build.Tap(styleButton), "click the selected style again");
    Require(build.Tap("build_undo") && matches(newPitch, originalStyle), "Undo restores only the style");
    Require(build.Tap(pitchButton) && session.CanChangeBuildHistory(true),
            "clicking the selected pitch must preserve Redo");
    Require(build.Tap("build_undo") && matches(originalPitch, originalStyle) &&
            arch->RoofUserSet == originalUserSet && arch->GetFloor(floorX, floorY, 1).Pattern == pattern &&
            session.Budget() == budget && session.ArchitectureSpent == spent,
            "Undo restores original roof and leaves prior floor and purse intact");
    Require(build.Tap("build_undo") && arch->GetFloor(floorX, floorY, 1).Pattern == 0,
            "floor must remain the next undo after both roof entries");
    Require(build.Tap("build_redo") && arch->GetFloor(floorX, floorY, 1).Pattern == pattern &&
            build.Tap("build_redo") && matches(newPitch, originalStyle) &&
            build.Tap("build_redo") && matches(newPitch, newStyle) && arch->RoofUserSet &&
            session.Budget() == budget && session.ArchitectureSpent == spent &&
            !session.CanChangeBuildHistory(true), "Redo restores floor, pitch and style in order");

    // Exercise the real house writer in memory, without publishing to the fixture profile.
    VMTS1LotSaver saver(session.VM());
    const auto savedRoof = [&] {
        std::vector<uint8_t> bytes;
        FSO::Files::Formats::IFF::IffRawFile house;
        Require(saver.BuildHouse(session.LoadedHousePath, bytes) && house.Parse(bytes),
                "cannot serialize the edited house");
        const auto* chunk = house.Find("HOUS", 0);
        Require(chunk && chunk->Data.size() >= 39, "fixture has no roof save metadata");
        const auto& roof = chunk->Data;
        const uint32_t bits = uint32_t(roof[34]) | (uint32_t(roof[35]) << 8) |
                              (uint32_t(roof[36]) << 16) | (uint32_t(roof[37]) << 24);
        float pitch;
        std::memcpy(&pitch, &bits, sizeof pitch);
        const auto nameEnd = std::find(roof.begin() + 38, roof.end(), uint8_t(0));
        Require(nameEnd != roof.end(), "roof name must be terminated");
        const auto style = uint32_t(roofs->NameToID(std::string(roof.begin() + 38, nameEnd) + ".bmp"));
        return std::pair{pitch, style};
    };
    Require(savedRoof() == std::pair{newPitch, newStyle}, "writer must persist the redone roof pitch and style");
    const float direction = originalPitch >= 1.5f ? -1.0f : 1.0f;
    const float nearPitch = originalPitch + direction * 1.0e-5f;
    Require(session.SetBuildRoof(nearPitch, originalStyle) && matches(nearPitch, originalStyle),
            "a small pitch change must update the editor");
    Require(savedRoof() == std::pair{nearPitch, originalStyle},
            "writer must persist a small pitch change without a new style");
    const float closePitch = originalPitch + direction * 5.0e-7f;
    Require(session.SetBuildRoof(newPitch, originalStyle) &&
            session.SetBuildRoof(closePitch, originalStyle) && matches(closePitch, originalStyle),
            "a change from a different preset must keep its exact final pitch");
    Require(savedRoof() == std::pair{closePitch, originalStyle},
            "writer must persist the final pitch even when it nearly matches the original file");
    std::puts("PASS floor, roof pitch and style Undo/Redo, unchanged selections and HOUS save metadata");
}

// Optional protected-data fixture: DATA_ROOT SAVE_ROOT CACHE_ROOT HOUSE.
// No Save call. This supplements the no-data routing cases in ordinary CTest.
static void ArmedBuildReturn(char** argv){
    simapp::App app;simapp::App::Config cfg;cfg.Desktop=true;cfg.SkipIntro=true;
    cfg.DataRoot=argv[1];cfg.SaveRoot=argv[2];cfg.CacheDir=argv[3];
    Require(app.Init(cfg),"isolated build fixture initialization failed");
    int x=0,y=0;Require(app.ScriptHousePos(std::atoi(argv[4]),x,y),"fixture house not found");
    simapp::AppInput press;press.DesktopPointer=true;press.TouchX=x;press.TouchY=y;press.TouchDown=press.Touching=true;
    app.Frame(press,0);press.TouchDown=press.Touching=false;press.TouchUp=true;app.Frame(press,0);
    for(int frame=0;frame<100 && app.CurrentMode()!=simapp::App::Mode::Live;++frame)app.Frame({},0);
    Require(app.CurrentMode()==simapp::App::Mode::Live&&app.Lot()&&app.Session(),"fixture house did not become live");
    auto& lot=*app.Lot();
    lot.SetMode(simapp::LotScreen::Mode::Build);
    for (int i = 0; i < 12 && lot.HasModalSimDialog(); ++i) {
        const auto& dialog = app.Session()->Dialogs.front();
        Require(app.ScriptButtonPos(dialog.HasNo ? "simdlg1" : "simdlg0", x, y),
                "fixture dialog has no dismiss button");
        simapp::AppInput click;
        click.DesktopPointer = true;
        click.TouchX = x;
        click.TouchY = y;
        click.TouchDown = click.Touching = true;
        app.Frame(click, 15);
        click.TouchDown = click.Touching = false;
        click.TouchUp = true;
        app.Frame(click, 15);
    }
    Require(!lot.HasModalSimDialog(), "fixture entry left a dialog open");
    lot.Build->CurrentTool=simapp::UIBuildMode::Tool::Floor;lot.Build->Selection=37;
    lot.Build->Control=std::make_unique<simapp::UIFloorPainter>(app.Session(),std::vector<int>{1});
    const auto* selected=lot.Build->Control.get();
    lot.P={};lot.P.Active=lot.P.Down=lot.P.Held=true;lot.P.X=200;lot.P.Y=200;lot.Build->PointerUpdate();
    lot.P.Down=false;lot.P.X=400;lot.P.Y=300;lot.Build->PointerUpdate();
    auto arch=app.Session()->Context()->Architecture();
    bool armed=false;for(const auto& cmd:arch->Commands)armed=armed||cmd.x2>0||cmd.y2>0;
    Require(armed,"fixture did not arm a real multi-tile floor stroke");
    const int budget=app.Session()->Budget();
    simapp::AppInput cancel;cancel.DesktopPointer=true;cancel.PointerCancelled=true;lot.Input(cancel,0,0);
    Require(arch->Commands.empty(),"cancel retained build preview commands");
    lot.P={};lot.P.Active=true;lot.P.X=420;lot.P.Y=320;lot.Build->PointerUpdate();
    Require(!arch->Commands.empty(),"active hover did not restore the selected floor preview");
    for(const auto& cmd:arch->Commands)Require(cmd.x2==0&&cmd.y2==0,"return to active canvas resumed the cancelled multi-tile Drawing stroke");
    Require(lot.Build->Control.get()==selected&&lot.Build->Selection==37,"cancel discarded the selected build tool");
    Require(app.Session()->Budget()==budget,"cancel or hover committed a build transaction");
    lot.Build->Control->Release();lot.Build->Control.reset();
    std::puts("PASS armed real Build cancellation, active return, preserved selection and budget");

    auto sendMode = [&](simapp::DesktopCommand command, bool held = false) {
        simapp::AppInput input;
        input.DesktopAction = command;
        input.DesktopPointer = true;
        input.TouchX = 420;
        input.TouchY = 320;
        input.Touching = held;
        app.Frame(input, 15);
    };
    lot.Build->SetTool(simapp::UIBuildMode::Tool::Floor);
    app.Frame({}, 15);
    constexpr int firstOnSecondPage = 10;
    Require(lot.Build->Current.size() > firstOnSecondPage, "fixture needs two floor pages");
    Require(app.ScriptButtonPos("bitem9", x, y) && !app.ScriptButtonPos("bitem10", x, y),
            "the 800-pixel Build catalogue must end its first page at the tenth item");
    sendMode(simapp::DesktopCommand::CatalogNext);
    Require(lot.Build->Page == 1 && app.ScriptButtonPos("bitem10", x, y) &&
            !app.ScriptButtonPos("bitem9", x, y), "the next page must start at the eleventh item");
    const auto* rememberedFloor = lot.Build->Current[firstOnSecondPage];
    Require(lot.Build->Select(firstOnSecondPage, true), "cannot select the first floor on the second page");
    lot.P = {};
    lot.P.Active = lot.P.Down = lot.P.Held = true;
    lot.P.X = 200;
    lot.P.Y = 200;
    lot.Build->PointerUpdate();
    lot.P.Down = false;
    lot.P.X = 400;
    lot.P.Y = 300;
    lot.Build->PointerUpdate();
    armed = false;
    for (const auto& cmd : arch->Commands) armed = armed || cmd.x2 > 0 || cmd.y2 > 0;
    Require(armed, "selected floor did not start a preview before the mode change");

    const auto committed = arch->CommittedRevision();
    sendMode(simapp::DesktopCommand::Options, true);
    Require(lot.CurrentMode == simapp::LotScreen::Mode::Options &&
            !lot.Build->Control && arch->Commands.empty(), "F5 must discard the active stroke");
    sendMode(simapp::DesktopCommand::Build, true);
    Require(lot.CurrentMode == simapp::LotScreen::Mode::Build, "F3 did not reopen Build");
    Require(lot.Build->Page == 1 && app.ScriptButtonPos("bitem10", x, y),
            "F3 must restore the page of the remembered floor");

    lot.P = {};
    lot.P.Active = true;
    lot.P.X = 420;
    lot.P.Y = 320;
    lot.Build->PointerUpdate();
    const auto selection = lot.Build->Selection;
    Require(selection >= 0 && size_t(selection) < lot.Build->Current.size() &&
            lot.Build->Current[size_t(selection)] == rememberedFloor,
            "returning through F3 changed the remembered floor");
    Require(dynamic_cast<simapp::UIFloorPainter*>(lot.Build->Control.get()) && !arch->Commands.empty(),
            "returning through F3 did not arm the remembered floor");
    for (const auto& cmd : arch->Commands)
        Require(cmd.x2 == 0 && cmd.y2 == 0, "F3 restored a stroke instead of a fresh floor tool");

    lot.P.Up = true;
    lot.Build->PointerUpdate();
    Require(arch->CommittedRevision() == committed && app.Session()->Budget() == budget &&
            !app.Session()->CanChangeBuildHistory(false),
            "releasing the previous stroke after F3 must not commit construction");
    lot.Build->Control->Release();
    lot.Build->Control.reset();
    std::puts("PASS F5 cancels the old stroke and F3 restores the remembered floor ready for a new click");
    RoofBuildHistory(app);
}
int main(int argc,char** argv){try{
    // Protected data needs a fresh process, before the no-data case
    // initializes the shared catalog against its synthetic session.
    if (argc == 5) {
        ArmedBuildReturn(argv);
        return 0;
    }
    Require(argc==1,"usage: [DATA_ROOT SAVE_ROOT CACHE_ROOT HOUSE]");
    // Exercise actual LotScreen routing and actual holder consumers, with an
    // empty session: no game data, simulation, purchase, placement or save.
    simapp::LotSession session;simapp::UIStrings strings;
    simapp::Canvas top(800,600),bottom(800,600);
    simapp::LotScreen lot(&session,&strings,&top,&bottom,true);
    Require(lot.Build->CurrentTool == simapp::UIBuildMode::Tool::Hand,
            "a new PC lot must start Build with the Hand tool selected");
    for(const auto mode:{simapp::LotScreen::Mode::Buy,simapp::LotScreen::Mode::Options}){
        lot.CurrentMode=mode;
        auto& holder=*lot.Holder;
        holder.Holding=std::make_unique<simapp::UIObjectSelection>();
        holder.Holding->Clicked=true;
        holder.MouseDown(200,200);
        const auto* ghost=holder.Holding.get();
        lot.P.Active=lot.P.Down=lot.P.Held=true;
        simapp::AppInput cancel;cancel.DesktopPointer=true;cancel.PointerCancelled=true;
        // Stale flags must not escape the cancellation route to actions.
        cancel.Down=simapp::BTN_B|simapp::BTN_START;cancel.TouchUp=true;
        cancel.DesktopDelete=true;cancel.MouseRightDown=true;
        lot.Input(cancel,16,100);
        Require(holder.Holding.get()==ghost&&!holder.Holding->Clicked,
                "cancellation must reset the gesture without deleting/placing the ghost");
        holder.MouseUp(200,200);
        Require(holder.Holding.get()==ghost&&!holder.Holding->Clicked,
                "a later button release cannot commit the cancelled gesture");
        Require(!lot.P.Active&&!lot.P.Down&&!lot.P.Held&&!lot.P.Up,
                "cancelled primary pointer cannot remain active or emit Up");
        Require(lot.CurrentMode==mode&&!lot.LeaveRequested&&!lot.QuitRequested,
                "cancel must not become Escape, a mode action or a departure");
    }
    std::puts("PASS actual LotScreen cancellation routing to Buy/Options and holder without action");
    return 0;
}catch(const std::exception& error){std::fprintf(stderr,"cancellation routing: %s\n",error.what());return 1;}}
