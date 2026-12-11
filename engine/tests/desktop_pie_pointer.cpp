/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. https://mozilla.org/MPL/2.0/ */
#include "app/PieMenu.h"
#include "app/front/FrontUI.h"
#include "app/front/FamilyPicker.h"
#include "app/front/CompactText.h"
#include "app/cas/CASTextInput.h"
#include "files/formats/iff/chunks/STR.h"
#include <cstdio>
#include <stdexcept>
using namespace simapp;
static void require(bool value,const char* why){if(!value)throw std::runtime_error(why);}
static AppInput pointer(int x,int y,bool down=false,bool up=false){AppInput i;i.TouchX=x;i.TouchY=y;i.TouchDown=down;i.TouchUp=up;i.Touching=down;return i;}

static void compact_menu_pages() {
    std::vector<PieChoice> choices;
    for (int id = 0; id < 145; ++id) {
        PieChoice item;
        item.Name = "Ира 東京 " + std::to_string(id + 1000);
        item.NameUTF8 = true;
        item.ID = uint8_t(id);
        choices.push_back(std::move(item));
    }
    PieMenu menu;
    PieChoice result;
    Canvas canvas(320, 240), portrait(4, 4);
    const auto sample = RGBA(195, 250, 145);
    portrait.Clear(sample);
    menu.Open(choices, "東京", Rect(0,0,320,240), -1, -1, true);
    require(menu.VisibleLabels().size() == 8, "long compact menu did not limit the visible page");
    menu.Draw(canvas, &portrait);
    require(canvas.Px[126 * 320 + 160] == sample, "long menu omitted the central resident portrait");
    int x=0,y=0;
    require(menu.CompactPointer(pointer(220,220,true),result)==PieMenu::Result::None && !menu.FindItem("1008",x,y),
            "press alone changed the menu page");
    require(menu.CompactPointer(pointer(160,126,false,true),result)==PieMenu::Result::None && !menu.FindItem("1008",x,y),
            "release on a different control changed the page or closed the menu");
    menu.CompactPointer(pointer(220,220,true),result);
    require(menu.CompactPointer(pointer(220,220,false,true),result)==PieMenu::Result::Navigated,
            "a completed touch on Next did not open the second page");
    require(menu.FindItem("1008",x,y), "the newly visible option did not receive a touch target");
    menu.CompactPointer(pointer(x,y,true),result);
    menu.CancelCompactPointer();
    require(menu.CompactPointer(pointer(x,y,false,true),result)==PieMenu::Result::None && menu.IsOpen,
            "an old release after cancellation activated a pie choice");
    menu.CompactPointer(pointer(x,y,true),result);
    require(menu.CompactPointer(pointer(x,y,false,true),result)==PieMenu::Result::Chosen && result.ID==8,
            "touch selected the previous page index");
    menu.Open(choices, "東京", Rect(0,0,320,240), -1, -1, true);
    for (size_t i=0; i<choices.size(); ++i) menu.Button(1,0,false,false,result);
    require(menu.VisibleLabels().size() == 1 && menu.FindItem("1144",x,y),
            "145-action menu did not reach the last nonempty page");
    require(menu.Button(0,0,true,false,result)==PieMenu::Result::Chosen && result.ID==144,
            "control selection did not preserve the absolute interaction index");

    choices.resize(2);
    choices[0].Name = "Talk/Chat";
    choices[1].Name = "Talk/Story";
    menu.Open(choices, "Nested actions", Rect(0,0,320,240), -1, -1, true);
    require(menu.FindItem("Talk",x,y), "nested action category is absent");
    require(menu.CompactPointer(pointer(x,y,true),result)==PieMenu::Result::None && !menu.FindItem("Chat",x,y),
            "press alone opened a nested action category");
    require(menu.CompactPointer(pointer(x,y,false,true),result)==PieMenu::Result::Navigated && menu.FindItem("Chat",x,y),
            "completed click did not open the nested action category");
    menu.CompactPointer(pointer(x,y,true),result);
    require(menu.Button(0,0,false,true,result)==PieMenu::Result::Navigated, "native back did not leave the submenu");
    require(menu.CompactPointer(pointer(x,y,false,true),result)==PieMenu::Result::None && menu.FindItem("Talk",x,y),
            "a release armed in the submenu activated the replacement menu");
    std::puts("compact menu: 145 actions, central portrait, touch and directional page commits");
}

static void compact_menu_wide_labels() {
    std::vector<PieChoice> choices(10);
    for (size_t i = 0; i < choices.size(); ++i) {
        choices[i].Name = "Action " + std::to_string(100 + i) + " with a long localized label";
        choices[i].ID = uint8_t(i);
    }
    PieMenu menu;
    PieChoice result;
    const auto tap = [&](int x, int y) {
        require(menu.Input(pointer(x,y,true),result,0)==PieMenu::Result::None,
                "touch press activated an action");
        return menu.Input(pointer(x,y,false,true),result,0);
    };
    const Rect area(0,0,320,240);
    for (size_t i = 0; i < choices.size(); ++i) {
        menu.Open(choices, "Actions", area);
        require(menu.VisibleLabels().size()==8, "overlapping radial labels must use the compact pages");
        if (i>=8) require(tap(220,220)==PieMenu::Result::Navigated, "touch did not open the second page");
        int x=0, y=0;
        require(menu.FindItem(std::to_string(100+i),x,y), "action is absent from its page");
        require(tap(x,y)==PieMenu::Result::Chosen && result.ID==i,
                "touch chose a different action from the visible label");
    }

    choices.resize(3);
    for (size_t i = 0; i < choices.size(); ++i) choices[i].Name = "Action " + std::to_string(100+i);
    menu.Open(choices, "Actions", area);
    int x=0, y=0;
    require(menu.FindItem("100",x,y) && x==160 && y<100,
            "short compact menus should remain radial");
}

static void compact_combined_pie_input() {
    using Result = PieMenu::Result;
    std::vector<PieChoice> choices(3);
    choices[0].Name = "First"; choices[0].ID = 17;
    choices[1].Name = "Second"; choices[1].ID = 29;
    choices[2].Name = "Talk/Chat"; choices[2].ID = 42;
    PieMenu menu;
    PieChoice result;
    const auto reset = [&] {
        menu.Open(choices, "Actions", Rect(0,0,320,240));
        menu.Button(0,1,false,false,result);
    };
    const auto touch = [&](const char* label, bool down, bool up, uint32_t key = 0) {
        int x = 0, y = 0;
        require(menu.FindItem(label,x,y), "Expected a visible interaction");
        auto input = pointer(x,y,down,up);
        input.Touching = !up;
        input.Down = key;
        return menu.Input(input,result,0);
    };
    for (const bool release : {false,true}) {
        reset();
        require(touch("First",true,false)==Result::None, "Touch alone selected First before release");
        require(touch("Second",false,release,BTN_A)==Result::Chosen && result.ID==29,
                "Confirmation during a drag must use the current action");
    }

    reset();
    touch("First",true,false);
    auto outside = pointer(0,0);
    outside.Touching = true;
    outside.Down = BTN_A;
    require(menu.Input(outside,result,0)==Result::None && menu.IsOpen,
            "Confirming a touch outside the action list dispatched the previous highlight");
    require(touch("First",false,true)==Result::Chosen && result.ID==17,
            "Ignoring confirm outside a target must leave the original touch capture intact");

    reset();
    require(touch("Talk",true,false,BTN_A)==Result::Navigated, "Confirming a category must open its submenu");
    int x = 0, y = 0;
    require(menu.FindItem("Chat",x,y), "The submenu is missing Chat");
    const auto stale = pointer(x,y,false,true);
    require(menu.Input(stale,result,0)==Result::None && menu.IsOpen, "A release from the previous menu chose a submenu item");

    reset();
    touch("First",true,false);
    require(touch("First",false,true,BTN_A|BTN_B)==Result::Chosen && result.ID==17,
            "A completed pointer action must take precedence over controller buttons");
    choices.resize(13);
    for (size_t i = 0; i < choices.size(); ++i) {
        choices[i].Name = "Action " + std::to_string(100 + i);
        choices[i].ID = uint8_t(i);
    }
    const auto resetPage = [&] {
        reset();
        for (int step = 0; step < 7; ++step) menu.Button(0,1,false,false,result);
    };
    for (const bool confirm : {false,true}) {
        resetPage();
        require(touch("Action 101",true,false)==Result::None, "Press prematurely chose an interaction");
        require(touch("Action 101",false,false,BTN_DOWN)==Result::None, "Direction dispatched an interaction");
        const auto response = touch("Action 109",false,true,confirm ? BTN_A : 0);
        if (confirm) {
            require(response==Result::Chosen && result.ID==9,
                    "Confirm must choose the visible hover after changing page");
        } else {
            require(response==Result::None && menu.IsOpen,
                    "An old release activated an interaction on the replacement page");
        }
    }

    resetPage();
    auto arrow = pointer(220,220,true);
    arrow.Down = BTN_A;
    require(menu.Input(arrow,result,0)==Result::None && menu.IsOpen,
            "Confirm over a page arrow selected a previous highlight");
    require(menu.Input(pointer(220,220,false,true),result,0)==Result::Navigated &&
            menu.FindItem("Action 108",x,y), "Arrow release was lost after confirm");
    std::puts("compact menu: confirm follows the visible touch target across page changes");
}

static void portable_text_pages() {
    front::PagedTextEdit edit;
    auto key = [&](uint32_t down) {
        AppInput input;
        input.Down = down;
        return edit.Update(input,false);
    };
    auto applet = [&](bool accepted, std::string value) {
        AppInput input;
        input.ConsoleText = AppInput::ConsoleTextResult{accepted,std::move(value)};
        return edit.Update(input,false);
    };
    edit.Start("Description", {}, 4096, true);
    std::string expected;
    for (int page=0; page<8; ++page) {
        key(BTN_A);
        const auto field = edit.ActiveConsoleTextField();
        require(field && field->MaxLength==512 && field->Multiline,
                "native edit exceeded its page capacity");
        const std::string content(512,char('A'+page));
        if (page==0) {
            applet(true,std::string(513,'x'));
            require(!key(BTN_X), "an oversized applet result was committed");
            key(BTN_A);
        }
        applet(true,content);
        expected += content;
        if (page<7) key(BTN_RIGHT);
    }
    key(BTN_LEFT);
    key(BTN_A);
    require(edit.ActiveConsoleTextField()->Value==std::string(512,'G'), "reopening a page lost its previous contents");
    applet(false,"uncommitted text");
    const auto received = key(BTN_X);
    require(received && received->Accepted && received->Value==expected,
            "multi-page applet failed to submit the full 4,096-byte field");
    const auto unicode = std::string(511,'x') + "東京 Ира";
    edit.Start("Biografia",unicode,4096,true);
    const auto kept = key(BTN_X);
    require(kept && kept->Value==unicode, "UTF-8 was broken at a native keyboard page boundary");
    for (unsigned cap : {front::PagedTextEdit::SwitchPageBytes, front::PagedTextEdit::DefaultPageBytes}) {
        const std::string prefix(cap-4, 'A');
        for (std::string cluster : {"क्षि", "한", "👩‍🔬", "🇧🇷"}) {
            const auto text = prefix + cluster;
            edit.Start("Free text", text, 4096, false, cap);
            key(BTN_A);
            require(edit.ActiveConsoleTextField() && edit.ActiveConsoleTextField()->Value == prefix,
                    "The page boundary separated part of a grapheme from the rest");
            applet(false,{});
            key(BTN_RIGHT);
            key(BTN_A);
            require(edit.ActiveConsoleTextField() && edit.ActiveConsoleTextField()->Value == cluster,
                    "Reopening the next page must return the intact grapheme");
            applet(false,{});
            const auto receivedCluster = key(BTN_X);
            require(receivedCluster && receivedCluster->Value == text, "Pagination changed the logical UTF-8 bytes");
        }
        const std::string early(cap-1,'A');
        edit.Start("Page seam", early + "aAB", 4096, false, cap);
        key(BTN_RIGHT);
        key(BTN_A);
        require(edit.ActiveConsoleTextField() && edit.ActiveConsoleTextField()->Value == "AB",
                "The page seam test did not begin with the expected prefill");
        applet(true,"\u0301AB");
        key(BTN_A);
        require(edit.ActiveConsoleTextField() && edit.ActiveConsoleTextField()->Value == "a\u0301AB",
                "A joining mark added while editing must repaginate both sides of the seam");
        applet(false,{});
        const auto joined = key(BTN_X);
        require(joined && joined->Value == early + "a\u0301AB", "Repagination lost an edit at the page seam");
    }
    std::string overlong = "a";
    for (unsigned i=0; i<front::PagedTextEdit::SwitchPageBytes; ++i) overlong += "\u0301";
    edit.Start("Large grapheme", overlong, 4096, false, front::PagedTextEdit::SwitchPageBytes);
    key(BTN_A);
    require(!edit.ActiveConsoleTextField(), "The native applet must not receive a grapheme beyond its prefill capacity");
    const auto untouchedOverlong = key(BTN_X);
    require(untouchedOverlong && untouchedOverlong->Value == overlong,
            "The portable editor truncated an existing grapheme beyond its applet capacity");
    // Exercise the shorter Switch prefill across supplementary characters and
    // a later page. Try an oversized result before accepting the original.
    std::string longBio = "あ";
    for (int i=0; i<198; ++i) longBio += "𠮷";
    longBio += "Z";
    const auto pageLimit = front::PagedTextEdit::SwitchPageBytes;
    edit.Start("Biography", longBio, 800, true, pageLimit);
    std::string reopened;
    while (reopened.size() < longBio.size()) {
        key(BTN_A);
        const auto field = edit.ActiveConsoleTextField();
        require(field && field->MaxLength<=2*pageLimit && field->Value.size()<=pageLimit && !field->Value.empty(),
                "Switch sent too many bytes to the native prefill");
        std::string original(field->Value);
        if (reopened.empty()) {
            applet(true,std::string(field->MaxLength+1,'X'));
            require(!key(BTN_X), "Switch committed a result beyond the prefill capacity");
            key(BTN_A);
            require(edit.ActiveConsoleTextField()->Value==original, "Overflow replaced the previous page");
        }
        reopened += original;
        applet(true, std::move(original));
        if (reopened.size() < longBio.size()) key(BTN_RIGHT);
    }
    const auto acceptedSwitch = key(BTN_X);
    require(acceptedSwitch && acceptedSwitch->Accepted && acceptedSwitch->Value==longBio && reopened==longBio,
            "Switch lost bytes while confirming an existing supplementary biography");
    const auto almostFull=std::string(506,'a')+"𠮷Z";
    edit.Start("Lot title",almostFull,512,false,pageLimit);
    key(BTN_RIGHT);
    key(BTN_RIGHT);
    key(BTN_A);
    auto lastPage=std::string(edit.ActiveConsoleTextField()->Value);
    lastPage.insert(lastPage.size()-1,"QR");
    applet(true,lastPage);
    const auto pageTitle = key(BTN_X);
    require(pageTitle && pageTitle->Accepted && pageTitle->Value==std::string(506,'a')+"𠮷QZ",
            "a paged title did not use the remaining byte of capacity before its suffix");

    std::string firstPage;
    for (int i=0; i<80; ++i) firstPage+="東";
    const std::string laterPages=std::string(250,'b')+"ท้าย";
    edit.Start("Lot title",firstPage+laterPages,512,false,pageLimit);
    key(BTN_A);
    require(edit.ActiveConsoleTextField()->Value==firstPage,"test did not fill the UTF-8 page");
    firstPage.insert(60,"Q");
    applet(true,firstPage);
    key(BTN_RIGHT);
    key(BTN_A);
    const auto next=edit.ActiveConsoleTextField();
    require(next && next->Value.size()<=pageLimit && next->Value.substr(0,3)=="東",
            "an insertion into a full page did not move intact bytes into the next page");
    applet(false,{});
    const auto flowed=key(BTN_X);
    require(flowed && flowed->Accepted && flowed->Value==firstPage+laterPages,
            "moving the page boundary changed the untouched suffix");

    const std::string firstAscii(240,'a');
    edit.Start("Lot title",firstAscii+laterPages,512,false,pageLimit);
    key(BTN_A);
    const auto ascii=edit.ActiveConsoleTextField();
    require(ascii && ascii->Value==firstAscii && ascii->MaxLength>pageLimit,
            "a full ASCII prefill has no room for native insertions");
    const auto editedAscii=firstAscii.substr(0,60)+"Q"+firstAscii.substr(60);
    applet(true,editedAscii);
    const auto asciiFlowed=key(BTN_X);
    require(asciiFlowed && asciiFlowed->Accepted && asciiFlowed->Value==editedAscii+laterPages,
            "a full ASCII page lost the middle insertion or the next page");

    const std::string fullTitle=std::string(507,'a')+"𠮷Z";
    require(cas::LimitEditedText(fullTitle,std::string(507,'a')+"Q𠮷Z",512,cas::TextUnits::Bytes)==fullTitle,
            "native title edit displaced a suffix at the byte limit");
    require(cas::LimitEditedText("a𠮷Z","a東京𠮷Z",10,cas::TextUnits::Bytes)=="a東𠮷Z",
            "native title edit used a partial UTF-8 sequence or lost its suffix");
    const std::string fullName="aaaaaaaaaaaaaaaaaa𠮷Z";
    require(cas::LimitEditedText(fullName,"aaaaaaaaaQaaaaaaaaa𠮷Z",20)==fullName,
            "native name editing displaced the unchanged suffix at the character limit");
    require(cas::LimitEditedText("Joao𠮷Z","JoãoXYZ𠮷Z",8)=="JoãoXY𠮷Z",
            "native replacement did not use the available scalars and retain the suffix");
    require(cas::LimitEditedText(fullName,"aaaaaaaaaaaaaaaaaaZ",20)=="aaaaaaaaaaaaaaaaaaZ",
            "native deletion of a supplementary character was blocked");
    require(cas::LimitEditedText("𠮷𠮷Z","𠮷東京𠮷Z",4)=="𠮷東𠮷Z",
            "native insertion split a supplementary scalar or displaced its suffix");

    edit.Start("Biography", longBio, 800, true, pageLimit, 200);
    key(BTN_A);
    std::string beforeEdit(edit.ActiveConsoleTextField()->Value);
    const std::string atStart=beforeEdit.substr(0,3) + "X" + beforeEdit.substr(3);
    applet(true,atStart);
    key(BTN_A);
    require(edit.ActiveConsoleTextField()->Value==beforeEdit,
            "character cap in one Switch page displaced a scalar belonging to the biography");
    applet(true,beforeEdit);
    const auto keptFull = key(BTN_X);
    require(keptFull && keptFull->Accepted && keptFull->Value==longBio,
            "an insertion at total capacity truncated the last page of the biography");
    using FSO::Files::Formats::IFF::Chunks::STR;
    const auto previousLanguage=STR::DefaultLangCode;
    STR::DefaultLangCode=decltype(STR::DefaultLangCode)(15);
    edit.Start("説明", "東京", 4096, true);
    key(BTN_A);
    applet(true,std::string(513,'x'));
    Canvas rendered(320,240), expectedJapan(320,240), emptyJapan(320,240);
    edit.Draw(rendered, false);
    const Rect warning(8,189,304,15);
    expectedJapan.Clear(front::col::Navy);
    emptyJapan.Clear(front::col::Navy);
    front::TextCenteredUTF8(expectedJapan,front::TS1Size::S10,warning,
        "このページの文字数制限を超えています",front::col::TextBlue);
    front::TextButton button;
    button.R=Rect(130,207,54,20);
    button.Draw(emptyJapan,true);
    button.Label="編集";
    button.Draw(expectedJapan,true);
    for (const auto area : {warning,button.R}) {
        int localized=0;
        for (int y=area.Y;y<area.Bottom();++y) for (int x=area.X;x<area.Right();++x) {
            const auto i=size_t(y)*rendered.Width+x;
            if (expectedJapan.Px[i]==emptyJapan.Px[i]) continue;
            require(rendered.Px[i]==expectedJapan.Px[i],"Japanese editor omitted the localized command or warning");
            ++localized;
        }
        require(localized>5,"Japanese label must produce visible ink");
    }
    require(!key(BTN_X), "the localized length warning allowed the oversized page to commit");
    const auto cancelled=key(BTN_B);
    require(cancelled && !cancelled->Accepted, "cancelling the localized editor did not preserve the caller's data");
    auto& desktopArt = front::FrontArt::Get().OriginalDialogTiles;
    const auto savedArt = desktopArt;
    const auto tileColor = RGBA(127, 48, 202);
    desktopArt.Resize(36, 36);
    desktopArt.Clear(tileColor);
    std::string manyLines;
    for (int i = 0; i < 24; ++i) manyLines += i < 12 ? "東京\n" : "Ира\n";
    Canvas desktop(800,600);
    using InputResult = AppInput::ConsoleTextResult;
    const auto drawDesktop = [&] {
        desktop.Clear(RGBA(100, 120, 140));
        edit.Draw(desktop, true);
    };
    edit.Start("説明", {}, 4096, true, front::PagedTextEdit::SwitchPageBytes);
    drawDesktop();
    require(edit.ReadingArea().W == 0 && !edit.ActiveConsoleTextField(),
            "An empty desktop page must draw without opening the applet or a scroll region");
    edit.Start("説明", manyLines, 4096, true, front::PagedTextEdit::SwitchPageBytes);
    drawDesktop();
    require(desktop.Px[166 * desktop.Width + 137] == tileColor,
            "The portable desktop editor did not draw the authored dialog tiles");
    const auto firstVisiblePage = desktop.Px;
    require(edit.ReadingArea().H > 0, "The desktop editor hid overflow inside a native page");
    AppInput scroll;
    scroll.ReadingScroll = -100;
    edit.Update(scroll, false);
    drawDesktop();
    require(desktop.Px != firstVisiblePage, "Desktop reading input did not reveal the rest of the native page");
    scroll.ReadingScroll = 100;
    edit.Update(scroll, false);
    drawDesktop();
    require(desktop.Px == firstVisiblePage, "Desktop reading input did not return to the first line");

    AppInput click;
    click.TouchX = 400;
    click.TouchY = 422;
    click.TouchDown = click.Touching = true;
    edit.Update(click, false);
    click.TouchDown = click.Touching = false;
    click.TouchUp = true;
    edit.Update(click, false);
    const auto desktopField = edit.ActiveConsoleTextField();
    require(desktopField && desktopField->Multiline && desktopField->Value == manyLines &&
            desktopField->MaxLength == front::PagedTextEdit::SwitchPageBytes,
            "The visible desktop edit button did not request the bounded keyboard");
    applet(false, "ignored");
    const std::optional<InputResult> desktopResult = key(BTN_X);
    require(desktopResult && desktopResult->Accepted && desktopResult->Value == manyLines,
            "Desktop pagination changed the UTF-8 text after keyboard cancellation");
    desktopArt = savedArt;
    STR::DefaultLangCode=previousLanguage;
    std::puts("portable applet: 4,096 bytes, page overflow refused, cancellation and UTF-8 boundary preserved");
}

static void compact_details_reader() {
    using namespace simapp::front;
    std::string title;
    std::string before;
    for (int i=0; i<42; ++i) before += "Description " + std::to_string(i) + "\n";
    std::string saved;
    bool accepted=false;
    Canvas screen(320,240);
    FrontDialog dialog;
    dialog.ShowLotDetails("Lot",before,"Lot details",{"Save","No","Cancel"},
        [&](int choice,const std::string& name,const std::string& description) {
            accepted=choice==0;title=name;saved=description;
        });
    require(dialog.Draw(screen), "compact lot details did not open");
    const auto first=screen.Px;
    AppInput down; down.Down=BTN_DOWN;
    dialog.Update(down);
    screen.Clear(RGBA(0,0,0));
    dialog.Draw(screen);
    require(first!=screen.Px, "compact lot reader could not scroll the existing description");
    const std::string name(129,'C');
    cas::CASQueueScriptedText(name);
    dialog.Update(pointer(60,72,true));
    dialog.Draw(screen);
    dialog.Update(pointer(60,111,true));
    AppInput confirm; confirm.Down=BTN_X;
    dialog.Update(confirm);
    confirm.Down=BTN_A;
    dialog.Update(confirm);
    require(accepted && title==name && saved==before && saved.size()>512,
            "compact lot details truncated a 129-byte title or long existing description");

    NhoodModel model;
    FamilyPicker picker;
    FamilyPicker::ImportEntry family;
    family.Info.Name="東京"; family.Info.TextUTF8=true;
    for (int i=0; i<8; ++i) {
        SimInfo member;
        member.FirstName="Ира "+std::to_string(i);
        member.TextUTF8=true;
        member.Bio=before;
        member.Face.Resize(8,8);
        member.Face.Clear(i==7?RGBA(197,222,105):RGBA(108,28,192));
        family.Info.Members.push_back(std::move(member));
    }
    picker.ShowImport(&model,{std::move(family)});
    Canvas top(400,240);
    picker.DrawTop(top);
    require(top.Px[79 * 400 + 31]!=RGBA(108,28,192), "the compact picker selected a family on open");
    AppInput select;
    select.Down=BTN_DOWN;
    picker.Update(select);
    top.Clear(RGBA(0,0,0));
    picker.DrawTop(top);
    require(top.Px[79 * 400 + 31]==RGBA(108,28,192), "the compact picker did not select the first family");
    AppInput right;right.Down=BTN_RIGHT;
    for (int i=0; i<7; ++i) {picker.Update(right);top.Clear(RGBA(0,0,0));picker.DrawTop(top);}
    require(top.Px[79 * 400 + 31]==RGBA(197,222,105), "last adult was omitted from the compact family picker");
    const auto biography=top.Px;
    AppInput next;next.Down=BTN_ZR;
    picker.Update(next);top.Clear(RGBA(0,0,0));picker.DrawTop(top);
    require(top.Px!=biography, "the last family member's long biography could not be read");
    std::vector<FamilyPicker::ImportEntry> many;
    for (int i=0;i<8;++i) {
        FamilyPicker::ImportEntry entry;
        entry.Path="Family"+std::to_string(i)+".fam";
        entry.Info.Name="Family "+std::to_string(i);
        many.push_back(std::move(entry));
    }
    std::string imported;
    picker.OnImport=[&](const std::string& path){imported=path;};
    picker.ShowImport(&model,std::move(many));
    Canvas bottom(320,240);
    picker.DrawBottom(bottom);
    AppInput rowTouch;
    rowTouch.TouchDown=rowTouch.Touching=true;
    rowTouch.TouchX=309;
    rowTouch.TouchY=185;
    picker.Update(rowTouch);
    picker.Update({});
    picker.Update(pointer(rowTouch.TouchX,rowTouch.TouchY,false,true));
    picker.DrawBottom(bottom);
    rowTouch.TouchX=70;
    rowTouch.TouchY=39;
    picker.Update(rowTouch);
    picker.Update(pointer(rowTouch.TouchX,rowTouch.TouchY,false,true));
    AppInput confirmFamily;
    confirmFamily.Down=BTN_A;
    picker.Update(confirmFamily);
    require(imported=="Family6.fam","a completed page gesture must select the first family on the new page");
    std::puts("compact lot and family details: 129-byte title, 512+ byte description, eighth resident and biography, and touch scrolling");
}

static void compact_paged_description_reader() {
    using namespace simapp::front;
    std::string description;
    for (int line = 1; line < 15; ++line)
        description += "Prefix " + std::to_string(line) + "\n";
    const std::string lastLine = "END-15";
    description += lastLine;
    require(description.size() < PagedTextEdit::DefaultPageBytes, "fixture crossed a logical page boundary");

    FrontDialog dialog;
    Canvas screen(320, 240);
    bool accepted = false;
    std::string received;
    dialog.ShowLotDetails("Lot", "Old description", "Lot details", {"Save", "No", "Cancel"},
        [&](int choice, const std::string&, const std::string& text) {
            accepted = choice == 0;
            received = text;
        });
    const auto draw = [&] {
        screen.Clear(RGBA(40, 60, 80));
        require(dialog.Draw(screen), "compact lot description editor did not draw");
    };
    const auto key = [&](uint32_t down) {
        AppInput input;
        input.Down = down;
        dialog.Update(input);
    };
    draw();
    dialog.Update(pointer(60, 111, true));
    dialog.Update(pointer(60, 111, false, true));
    draw();
    cas::CASQueueScriptedText(description);
    key(BTN_A);
    draw();

    Canvas witness(320, 240);
    TextUTF8(witness, TS1Size::S10, 18, 170, lastLine, col::Text);
    size_t ink = 0;
    const auto visibleInk = [&] {
        size_t count = 0;
        for (size_t i = 0; i < witness.Px.size(); ++i)
            if (witness.Px[i] == col::Text && screen.Px[i] == col::Text) ++count;
        return count;
    };
    for (const auto pixel : witness.Px) if (pixel == col::Text) ++ink;
    const auto first = screen.Px;
    require(ink > 0 && visibleInk() < ink, "last-line witness already visible before scrolling");
    for (int i = 0; i < 3; ++i) key(BTN_DOWN);
    draw();
    require(visibleInk() == ink, "the fifteenth line was unreachable within the 512-byte page");
    const auto last = screen.Px;
    for (int i = 0; i < 3; ++i) key(BTN_UP);
    draw();
    require(screen.Px == first, "scrolling up did not restore the first lines");

    dialog.Update(pointer(291, 180, true));
    AppInput cancel;
    cancel.PointerCancelled = true;
    dialog.Update(cancel);
    dialog.Update(pointer(291, 180, false, true));
    draw();
    require(screen.Px == first, "canceled scroll touch changed the preview");
    dialog.Update(pointer(291, 180, true));
    dialog.Update(pointer(291, 180, false, true));
    draw();
    require(screen.Px == last, "touch scrolling did not reach the same final lines");

    key(BTN_X);
    draw();
    key(BTN_A);
    require(accepted && received == description, "reading the edited description changed the saved bytes");
    std::puts("compact lot description: line 15 after applet, scroll/cancel and byte-exact confirmation");
}
int main(){try{
 for(auto size:{std::pair{800,600},std::pair{1024,768},std::pair{1280,720}}){
  PieMenu menu;menu.Desktop=true;PieChoice chosen;
  auto open=[&]{menu.Open({{"Talk/About Work",7},{"Talk/About Interests",8},{"Wave",9}},"",Rect(0,0,size.first,size.second-100),size.first/2,(size.second-100)/2);};
  auto click=[&](const char* label){int x=0,y=0;require(menu.FindItem(label,x,y),"option not found");menu.Pointer(pointer(x,y,true),chosen);return menu.Pointer(pointer(x,y,false,true),chosen);};
  open();
  require(menu.Pointer(pointer(size.first/2,(size.second-100)/2,false,true),chosen)==PieMenu::Result::None&&menu.IsOpen,"opening mouse release dismissed the menu");
  require(click("Wave")==PieMenu::Result::Chosen&&chosen.ID==9&&!menu.IsOpen,"normal click did not choose action");
  open();require(click("Talk")==PieMenu::Result::Navigated&&menu.IsOpen,"category click did not open submenu");
  require(click("About Work")==PieMenu::Result::Chosen&&chosen.ID==7,"submenu click chose wrong action");
  open();menu.Pointer(pointer(1,1,true),chosen);
  require(menu.Pointer(pointer(1,1,false,true),chosen)==PieMenu::Result::Closed&&!menu.IsOpen,"new outside click did not close menu");
  open();int x=0,y=0;require(menu.FindItem("Wave",x,y),"option not found after reopen");menu.Pointer(pointer(x,y,true),chosen);
  auto cancel=pointer(1,1);cancel.PointerCancelled=true;menu.Pointer(cancel,chosen);
  require(menu.Pointer(pointer(1,1,false,true),chosen)==PieMenu::Result::None&&menu.IsOpen,"cancelled press leaked into a later release");
  auto right=pointer(1,1);right.MouseRightDown=true;
  require(menu.Pointer(right,chosen)==PieMenu::Result::Closed&&!menu.IsOpen,"right click did not close menu");
  std::printf("desktop pie pointer %dx%d: open/release, choose, submenu, outside, focus cancellation, right cancel pass\n",size.first,size.second);
 }
 compact_menu_pages();
 compact_menu_wide_labels();
 compact_combined_pie_input();
 portable_text_pages();
 compact_details_reader();
 compact_paged_description_reader();
 return 0;
}catch(const std::exception& e){std::fprintf(stderr,"desktop pie pointer failed: %s\n",e.what());return 1;}}
