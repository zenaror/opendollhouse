// SPDX-License-Identifier: MPL-2.0
// Compile on Linux with this directory first on the include path.
// Do not link SDL. An accidental return to SDL_iconv must fail this test.
#define ODH_PLATFORM_VITA
#include "SdlConsoleKeyboard.h"
#include "InputSequence.h"
#include "app/cas/CASTextInput.h"
#include "odh/cas_controls.hpp"
#include <cassert>
int main() {
    using namespace simapp;
    using namespace odh::desktop;
    SdlConsoleKeyboard keyboard;
    InputSequence queue;
    std::string surname;
    auto enter = [&](std::u16string value, int button, int result) {
        keyboard.Open({&surname, surname, cas::KeyboardUnits(cas::NameCharacters)});
        assert(keyboard.Field()==&surname && !keyboard.Completed());
        assert(ime.maxTextLength>=value.size());
        if (!surname.empty()) {
            const std::u16string expected=u"Conceição";
            assert(std::equal(expected.begin(),expected.end(),ime.initialText));
            assert(ime.initialText[expected.size()]==0);
        }
        keyboard.Poll();
        assert(!keyboard.Completed());
        std::copy(value.begin(),value.end(),ime.inputTextBuffer);
        reply={result,button};
        status=SCE_COMMON_DIALOG_STATUS_FINISHED;
        keyboard.Poll();
        assert(keyboard.Completed() && status==0);
        AppInput packet;
        packet.ConsoleText=keyboard.Completed();
        keyboard.Close();
        assert(queue.Push(packet,InputSequence::Kind::Action));
        auto event=queue.Next().Input.ConsoleText;
        assert(event && !queue.Next().Input.ConsoleText);
        if(event->Accepted) surname=event->Value;
        return event->Accepted;
    };
    assert(enter(u"Conceição",2,0) && surname=="Conceição");
    assert(odh_host::cas_control_enabled(odh_host::CasControl::add,false,!surname.empty(),false,0,false));
    assert(!enter(u"Ignorar",1,0) && surname=="Conceição");
    assert(!enter(u"Ignorar",2,1) && surname=="Conceição");
    assert(!enter(std::u16string(1,0xd800),2,0) && surname=="Conceição");
    assert(enter(u"",2,0) && surname.empty());
    assert(enter(u"東京 🌙",2,0) && surname=="東京 🌙");
}
