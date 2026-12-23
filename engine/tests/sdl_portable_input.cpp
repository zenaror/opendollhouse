/* SPDX-License-Identifier: MPL-2.0 */
#include "SdlPortableInput.h"
#include "SdlCanvasUpload.h"
#include "app/ui/DesktopCamera.h"
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
using namespace odh::desktop;
using simapp::AppInput;
static void Check(bool okay,const char* why){if(!okay)throw std::runtime_error(why);}
static std::vector<AppInput> Drain(InputSequence& q){std::vector<AppInput> r;while(q.Pending())r.push_back(q.Next().Input);return r;}
static SDL_Event Finger(Uint32 type,SDL_Window* w,SDL_FingerID id,float x,float y,SDL_TouchID device=0){
 SDL_Event e{};e.type=type;e.tfinger.windowID=SDL_GetWindowID(w);e.tfinger.touchId=device;e.tfinger.fingerId=id;e.tfinger.x=x;e.tfinger.y=y;return e;
}
static SDL_Event Pad(Uint32 type,SDL_JoystickID id,Uint8 button){SDL_Event e{};e.type=type;e.cbutton.which=id;e.cbutton.button=button;e.cbutton.state=type==SDL_CONTROLLERBUTTONDOWN?SDL_PRESSED:SDL_RELEASED;return e;}
static void CheckAndroidSurfacePointer(SDL_Window* window, SDL_Renderer* renderer) {
    SdlPortableInput input(window, renderer, 800, 600, PortableInputProfile::Android, false);
    InputSequence queue;
    AppInput state;
    input.Handle(Finger(SDL_FINGERDOWN, window, 12, .5f, .5f), state, queue, true, false);
    Check(state.Touching, "active capture before Android background");
    const SDL_Point presented{state.TouchX, state.TouchY};
    SDL_Event event{};
    event.type = SDL_APP_WILLENTERBACKGROUND;
    input.Handle(event, state, queue, true, false);
    event.type = SDL_APP_DIDENTERFOREGROUND;
    input.Handle(event, state, queue, false, false);
    const auto cancelled = queue.Next().Input;
    auto visual = cancelled;
    input.RestoreSurfacePointer(presented, visual);
    Check(cancelled.PointerCancelled && !cancelled.Touching && cancelled.TouchX == -1,
          "surface restoration leaves the engine cancellation intact");
    Check(!visual.PointerCancelled && visual.TouchX == presented.x && visual.TouchY == presented.y,
          "first Android presentation can paint the last point without input");
    queue.BeginPoll();
    input.Frame(0, state, queue, true);
    Check(!state.Touching && state.TouchX == presented.x && state.TouchY == presented.y,
          "stationary cursor persists after Android recovery");
    Drain(queue);
    input.Handle(Finger(SDL_FINGERMOTION, window, 12, .7f, .5f), state, queue, true, false);
    Check(!queue.Pending(), "old Android gesture cannot resume without a new press");
    input.Handle(Finger(SDL_FINGERDOWN, window, 13, .7f, .5f), state, queue, true, false);
    Check(queue.Pending() == 1 && queue.Next().Input.TouchDown && state.TouchX > presented.x,
          "fresh Android gesture does not require a release from the lost Surface");
}
static void CheckCanvasTransition(SDL_Window* window,SDL_Renderer* renderer) {
    SdlPortableInput input(window,renderer,800,600,PortableInputProfile::Vita,false);
    InputSequence queue;AppInput state;
    input.Handle(Finger(SDL_FINGERDOWN,window,21,.5f,.5f),state,queue,true,false);
    Check(state.Touching&&state.TouchX==400&&state.TouchY==300,"center point in 4:3 canvas");
    Drain(queue);
    input.ResizeCanvas(960,540,state);
    Check(state.PointerCancelled&&!state.Touching&&state.TouchX==480&&state.TouchY==270,
        "same physical point across canvas geometry with cancellation");
    input.Handle(Finger(SDL_FINGERMOTION,window,21,.6f,.5f),state,queue,true,false);
    Check(!queue.Pending(),"old finger cannot restore capture after resize");
    input.Handle(Finger(SDL_FINGERUP,window,21,.6f,.5f),state,queue,true,false);
    Check(!queue.Pending(),"old release cannot activate gameplay");
    input.Handle(Finger(SDL_FINGERDOWN,window,22,.5f,.5f),state,queue,true,false);
    Check(state.Touching&&state.TouchX==480&&state.TouchY==270&&queue.Next().Input.TouchDown,
        "fresh touch follows new geometry");
}
static void CheckTouchAfterBackground(SDL_Window* window, SDL_Renderer* renderer,
                                       PortableInputProfile profile, SDL_TouchID device) {
    SdlPortableInput input(window, renderer, 800, 600, profile, false);
    InputSequence queue;
    AppInput state;
    const auto touch = [&](Uint32 type, int id, bool focused = true) {
        input.Handle(Finger(type, window, id, .65f, .45f, device), state, queue, focused, false);
        return Drain(queue);
    };
    Check(touch(SDL_FINGERDOWN, 1).front().TouchDown, "the initial touch owns capture");
    SDL_Event event{};
    event.type = SDL_APP_WILLENTERBACKGROUND;
    input.Handle(event, state, queue, true, false);
    const auto cancellation = Drain(queue);
    Check(cancellation.size() == 1 && cancellation.front().PointerCancelled && !state.Touching,
          "background must cancel once without choosing the control");
    event.type = SDL_APP_DIDENTERFOREGROUND;
    input.Handle(event, state, queue, false, false);
    queue.BeginPoll();
    Check(touch(SDL_FINGERMOTION, 1).empty(), "stale motion cannot restore capture");
    const auto fresh = touch(SDL_FINGERDOWN, 2);
    Check(fresh.size() == 1 && fresh.front().TouchDown,
          "fresh touch after foreground must work when the old release was lost");
    Check(touch(SDL_FINGERUP, 1).empty() && state.Touching,
          "a delayed release must not release the newly owned touch");
    const auto released = touch(SDL_FINGERUP, 2);
    Check(released.size() == 1 && released.front().TouchUp && !state.Touching,
          "the new touch retains its own release");
}

static void CheckTouchExit(SDL_Window* window, SDL_Renderer* renderer, PortableInputProfile profile,
                           bool motionBeforeRelease) {
    SdlPortableInput input(window,renderer,800,600,profile,false);
    InputSequence queue;
    AppInput state;
    const auto send=[&](Uint32 type, int finger, float x) {
        queue.BeginPoll();
        input.Handle(Finger(type,window,finger,x,.45f),state,queue,true,false);
        return Drain(queue);
    };
    Check(send(SDL_FINGERDOWN,1,.50f).front().TouchDown, "touch owns the canvas");
    Check(send(SDL_FINGERDOWN,2,.55f).empty(), "another finger cannot steal an active touch");
    const auto exit=send(motionBeforeRelease?SDL_FINGERMOTION:SDL_FINGERUP,1,.01f);
    Check(!exit.empty() && exit.front().PointerCancelled && !state.Touching, "leaving the canvas cancels once");
    Check(send(SDL_FINGERUP,2,.55f).empty(), "release from rejected finger does not activate anything");
    if (motionBeforeRelease) {
        Check(send(SDL_FINGERDOWN,3,.45f).empty(), "another contact cannot adopt an interrupted drag");
        Check(send(SDL_FINGERUP,1,.02f).empty(), "normal outside UP retires the cancelled finger");
        Check(send(SDL_FINGERUP,3,.45f).empty(), "rejected contact never publishes release");
    }
    const auto next=send(SDL_FINGERDOWN,4,.45f);
    Check(next.size()==1 && next.front().TouchDown, "fresh touch works without an extra release");
    Check(send(SDL_FINGERUP,4,.45f).front().TouchUp, "new touch retains its own release");
}

static void CheckAndroidWorldTouch(SDL_Window* window, SDL_Renderer* renderer) {
    SdlPortableInput input(window,renderer,800,600,PortableInputProfile::Android,false);
    InputSequence queue;
    AppInput state;
    const auto world=[](int x,int y){return x>=70 && x<750 && y>=80 && y<420;};
    const auto send=[&](Uint32 type,int id,float x,float y, Uint32 time, bool holding=true, bool terrain=false,
                        const simapp::Rect& reading={}) {
        auto event=Finger(type,window,id,x,y);
        event.tfinger.timestamp=time;
        queue.BeginPoll();
        input.Handle(event,state,queue,true,false,holding,reading,world,terrain);
        return Drain(queue);
    };
    for (int i=0; i<2; ++i) {
        const auto pending=send(SDL_FINGERDOWN,1,.46f,.5f,1000+i*1000);
        Check(std::none_of(pending.begin(),pending.end(),[](const auto& item){return item.TouchDown;}),
              "holding establishes the preview without placing it");
        const auto edges=send(SDL_FINGERUP,1,.46f,.5f,1450+i*1000);
        Check(edges.size()==3 && edges[0].TouchDown && edges[1].TouchUp && edges[0].DesktopShift &&
              edges[1].DesktopShift && !edges[2].DesktopShift,"hold to place and retain the selection");
    }
    send(SDL_FINGERDOWN,2,.50f,.5f,3000);
    auto click=send(SDL_FINGERUP,2,.50f,.5f,3200);
    Check(click.size()==2 && click[0].TouchDown && click[1].TouchUp &&
          !click[0].DesktopShift && !click[1].DesktopShift,"ordinary touch places a single object");
    auto ui=send(SDL_FINGERDOWN,3,.50f,.94f,3250);
    Check(ui.size()==1 && ui[0].TouchDown && !ui[0].TouchCamera,"HUD keeps immediate single-finger presses");
    send(SDL_FINGERUP,3,.50f,.94f,3300);

    const float worldEdge=419.5f/600, hudEdge=420.5f/600;
    send(SDL_FINGERDOWN,30,.50f,worldEdge,3310,false);
    const auto crossed=send(SDL_FINGERUP,30,.50f,hudEdge,3320,false);
    Check(crossed.size()==2 && crossed[0].TouchDown && crossed[0].TouchY==419 &&
          crossed[1].TouchUp && crossed[1].TouchY==420,
          "world press retains its origin when a short release crosses into the HUD");
    const auto hudPress=send(SDL_FINGERDOWN,31,.50f,hudEdge,3330,false);
    const auto hudRelease=send(SDL_FINGERUP,31,.50f,worldEdge,3340,false);
    Check(hudPress.size()==1 && hudPress[0].TouchDown && hudPress[0].TouchY==420 &&
          hudRelease.size()==1 && hudRelease[0].TouchUp && hudRelease[0].TouchY==419,
          "a press beginning in the HUD still receives its immediate edge and actual release");

    send(SDL_FINGERDOWN,10,.42f,.47f,3500);
    const auto start=send(SDL_FINGERDOWN,11,.48f,.53f,3520);
    Check(start.size()==1 && start[0].TouchCamera && start[0].MouseRightDown && !start[0].TouchDown,
          "two fingers start camera capture before an object press");
    const auto drag=send(SDL_FINGERMOTION,10,.60f,.47f,3570);
    Check(drag.size()==1 && drag[0].MouseRightHeld && drag[0].TouchCamera && !drag[0].Touching,
          "two-finger camera motion emits no placement or rotation");
    simapp::original::DesktopCamera touchCamera, mouseCamera;
    touchCamera.Update(start[0],true,false,false,{},16);
    auto mouseStart=start[0]; mouseStart.TouchCamera=false;
    mouseCamera.Update(mouseStart,true,false,false,{},16);
    auto mouseDrag=drag[0]; mouseDrag.TouchCamera=false;
    const auto mouse=mouseCamera.Update(mouseDrag,true,false,false,{},16);
    const auto touch=touchCamera.Update(drag[0],true,false,false,{},16);
    Check(touch.horizontal>0 && touch.horizontal==mouse.horizontal && touch.vertical==mouse.vertical,
          "touch pan uses the same scrolling calculation as PC with edge scrolling disabled");
    const auto end=send(SDL_FINGERUP,10,.60f,.47f,3600);
    Check(end.size()==1 && end[0].TouchCamera && end[0].MouseRightUp && !end[0].TouchUp,
          "pan release is exclusive to the camera");
    Check(send(SDL_FINGERMOTION,11,.52f,.5f,3610).empty(), "remaining finger cannot turn a pan into placement");
    send(SDL_FINGERUP,11,.52f,.5f,3620);
    send(SDL_FINGERDOWN,4,.50f,.5f,3650);
    const auto rotate=send(SDL_FINGERMOTION,4,.56f,.5f,3700);
    Check(rotate.size()==2 && rotate[0].TouchDown && rotate[1].Touching && !rotate[1].TouchCamera,
          "one-finger drag still starts the ordinary object gesture");
    send(SDL_FINGERUP,4,.56f,.5f,3800);
    // Android reuses finger IDs after both contacts lift. When a motion
    // cancels a pan, either contact can be the first to release.
    for (const bool secondaryFirst : {true,false}) {
        send(SDL_FINGERDOWN,1,.42f,.47f,4000);
        auto begin=send(SDL_FINGERDOWN,2,.48f,.53f,4020);
        Check(begin.size()==1 && begin[0].TouchCamera && begin[0].MouseRightDown,
              "two fingers must work after cancelled capture and reversed release order");
        const auto border=send(SDL_FINGERMOTION,1,.01f,.47f,4070);
        Check(border.size()==1 && border[0].TouchCamera && border[0].MouseRightUp,
              "outside motion releases only the camera");
        Check(send(SDL_FINGERUP,secondaryFirst?2:1,.48f,.53f,4100).empty(), "first release must not place");
        Check(send(SDL_FINGERUP,secondaryFirst?1:2,.48f,.53f,4130).empty(), "second release must not place");
        send(SDL_FINGERDOWN,2,.47f,.53f,4200);
        const auto fresh=send(SDL_FINGERUP,2,.47f,.53f,4250);
        Check(fresh.size()==2 && fresh[0].TouchDown && fresh[1].TouchUp,
              "both cancelled finger IDs must be reusable on their next touch");
    }

    const auto terrainFrame = [&](Uint32 time, bool allow = true, bool currentOnly = false) {
        queue.BeginPoll();
        input.CommitTerrainHold(time,state,queue,[&](int x,int y){
            return allow && world(x,y) && (!currentOnly || x == state.TouchX);
        });
        input.Frame(16,state,queue,true);
        return Drain(queue);
    };
    const auto pressed = [](const auto& packets){
        return std::any_of(packets.begin(),packets.end(),[](const auto& item){return item.TouchDown;});
    };
    send(SDL_FINGERDOWN,20,.50f,.5f,5000,false,true);
    const int initialTerrainX = state.TouchX;
    Check(!pressed(terrainFrame(5080)), "initial touch still has a chance to become a camera gesture");
    send(SDL_FINGERMOTION,20,.503f,.5f,5090,false,true);
    const int newTerrainX = state.TouchX;
    Check(newTerrainX > initialTerrainX && newTerrainX - initialTerrainX < 6,
          "fixture must move into a different screen pixel inside the gesture margin");
    Check(!pressed(terrainFrame(5120,false)), "a modal that now owns the canvas must block the terrain hold");
    Check(!pressed(terrainFrame(5120,true,true)), "a blocked anchor must not emit a terrain stroke");
    const auto started = terrainFrame(5120);
    Check(pressed(started) && started.front().TouchDown && started.front().TouchX == initialTerrainX,
          "a sustained terrain stroke must begin at its original position before release");
    Check(started.front().TerrainPressDelayMs == 120,
          "terrain repeat starts at contact even when arbitration delays the first press");
    const auto held = terrainFrame(6100);
    const auto delivered = held.empty() ? queue.Next().Input : held.back();
    Check(held.size() <= 1 && delivered.TerrainPressDelayMs == 0 && delivered.Touching && !delivered.TouchDown && delivered.TouchX == newTerrainX,
          "terrain receives a sustained pointer state without a second press");
    const auto release = send(SDL_FINGERUP,20,.50f,.5f,6150,false,true);
    Check(release.size() == 1 && release[0].TouchUp && !release[0].Touching,
          "releasing the terrain stroke commits only once");

    send(SDL_FINGERDOWN,21,.42f,.47f,6200,false,true);
    const auto terrainPan = send(SDL_FINGERDOWN,22,.48f,.53f,6240,false,true);
    Check(terrainPan.size() == 1 && terrainPan[0].MouseRightDown && terrainPan[0].TouchCamera,
          "two fingers retain the ability to pan while a terrain tool is armed");
    Check(!pressed(terrainFrame(6400)), "the two-finger pan must not start a terrain stroke");
    send(SDL_FINGERUP,21,.42f,.47f,6450,false,true);
    send(SDL_FINGERUP,22,.48f,.53f,6490,false,true);

    const simapp::Rect lesson(400,240,100,100);
    send(SDL_FINGERDOWN,32,.42f,.47f,6500,false,false,lesson);
    const auto overLesson=send(SDL_FINGERDOWN,33,.55f,.5f,6520,false,false,lesson);
    Check(overLesson.empty(), "a second contact on the lesson cannot start panning");
    send(SDL_FINGERUP,33,.55f,.5f,6530,false,false,lesson);
    const auto ownRelease=send(SDL_FINGERUP,32,.42f,.47f,6540,false,false,lesson);
    Check(ownRelease.size()==2 && ownRelease[0].TouchDown && ownRelease[1].TouchUp,
          "the original world contact still owns the click");
}
static void CheckAndroidLiveTouch(SDL_Window* window, SDL_Renderer* renderer) {
    SdlPortableInput input(window,renderer,800,600,PortableInputProfile::Android,false);
    InputSequence queue;
    AppInput state;
    int picks=0;
    int16_t object=85;
    const auto pick = [&](int,int) -> std::optional<simapp::LiveTouchTarget> {
        ++picks;
        simapp::LiveTouchTarget target;
        target.ObjectID=object;
        return target;
    };
    const auto send = [&](Uint32 type, SDL_FingerID finger, float x, Uint32 time) {
        queue.BeginPoll();
        auto event=Finger(type,window,finger,x,.5f);
        event.tfinger.timestamp=time;
        input.Handle(event,state,queue,true,false,false,{},[](int,int){return true;},false,{},pick);
        return Drain(queue);
    };
    const auto initial=send(SDL_FINGERDOWN,40,.50f,1000);
    Check(picks==1 && initial.size()==1 && !initial[0].TouchDown && !initial[0].LiveTouchPick &&
          initial[0].TouchAwaitingLivePick && queue.Next().Input.TouchAwaitingLivePick,
          "live touch snapshots the rendered target without dispatching during pan arbitration");
    object=17;
    const auto tap=send(SDL_FINGERUP,40,.50f,1060);
    Check(picks==1 && tap.size()==2 && tap[0].TouchDown && tap[0].LiveTouchPick &&
          tap[0].LiveTouchPick->ObjectID==85 && !tap[0].TouchAwaitingLivePick &&
          tap[1].TouchUp && !tap[1].LiveTouchPick,
          "the delayed press carries the original target exactly once");
    send(SDL_FINGERDOWN,41,.50f,2000);
    const auto pan=send(SDL_FINGERDOWN,42,.57f,2040);
    Check(picks==2 && pan.size()==1 && pan[0].TouchCamera && !pan[0].LiveTouchPick && !pan[0].TouchDown,
          "a second finger discards the pending interaction and keeps only the camera");
    send(SDL_FINGERUP,41,.50f,2060);
    send(SDL_FINGERUP,42,.57f,2070);
}

static void CheckAndroidQueueTouch(SDL_Window* window, SDL_Renderer* renderer) {
    SdlPortableInput input(window,renderer,800,600,PortableInputProfile::Android,false);
    InputSequence queue;
    AppInput state;
    auto identity = std::make_shared<int>(0);
    auto otherIdentity = std::make_shared<int>(0);
    const auto token = [](const auto& owner) {
        return std::shared_ptr<FSO::SimAntics::Engine::VMQueuedAction>(owner,nullptr);
    };
    const simapp::QueueTouchTarget original{13,202,token(identity)};
    auto action = original;
    const auto target = [&](int x, int y) -> std::optional<simapp::QueueTouchTarget> {
        if (x>=350 && x<450 && y>=270 && y<330) return action;
        return {};
    };
    const auto send = [&](Uint32 type, float y, Uint32 time) {
        queue.BeginPoll();
        auto event = Finger(type,window,5,.5f,y);
        event.tfinger.timestamp=time;
        input.Handle(event,state,queue,true,false,false,{}, {},false,target);
        return Drain(queue);
    };
    const auto hasNoPress = [](const auto& packets) {
        return std::all_of(packets.begin(),packets.end(),[](const auto& packet) {
            return !packet.TouchDown && !packet.TouchUp && !packet.Touching && !packet.QueueTouchCancel;
        });
    };
    Check(hasNoPress(send(SDL_FINGERDOWN,.5f,1000)), "a queue touch begins as hover");
    Check(hasNoPress(send(SDL_FINGERUP,.5f,1600)), "release after inspection keeps the action");
    send(SDL_FINGERDOWN,.5f,2000);
    const auto tap=send(SDL_FINGERUP,.5f,2100);
    Check(tap.size()==1 && tap[0].QueueTouchCancel && *tap[0].QueueTouchCancel==original &&
          !tap[0].TouchDown && !tap[0].TouchUp && !queue.Next().Input.QueueTouchCancel,
          "a tap dispatches one identity-bound cancellation without any world click");
    send(SDL_FINGERDOWN,.5f,3000);
    Check(hasNoPress(send(SDL_FINGERMOTION,.4f,3100)), "a drag out of the action remains hover-only");
    Check(hasNoPress(send(SDL_FINGERUP,.5f,3200)), "dragging back into the action does not restore the tap");
    send(SDL_FINGERDOWN,.5f,4000);
    action.Action=token(otherIdentity);
    Check(hasNoPress(send(SDL_FINGERUP,.5f,4100)), "same actor and reused UID cannot cancel a replacement action");
    action=original;
    send(SDL_FINGERDOWN,.5f,5000);
    SDL_Event event{};
    event.type=SDL_APP_WILLENTERBACKGROUND;
    input.Handle(event,state,queue,true,false);
    Drain(queue);
    event.type=SDL_APP_DIDENTERFOREGROUND;
    input.Handle(event,state,queue,false,false);
    Check(hasNoPress(send(SDL_FINGERUP,.5f,5100)), "suspend discards the queued touch");
}

static void CheckVirtualControllerActions(SDL_Window* window, SDL_Renderer* renderer, PortableInputProfile profile) {
    const int device=SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
        SDL_CONTROLLER_AXIS_MAX,SDL_CONTROLLER_BUTTON_MAX,0);
    Check(device>=0,SDL_GetError());
    SdlPortableInput input(window,renderer,800,600,profile);
    auto* joystick=SDL_JoystickFromInstanceID(input.ControllerId());
    Check(joystick!=nullptr,"virtual controller opened by the portable backend");
    SDL_FlushEvents(SDL_CONTROLLERAXISMOTION,SDL_CONTROLLERDEVICEREMAPPED);
    AppInput state;
    InputSequence events;
    input.InitialState(state);
    input.Frame(0,state,events,true);
    Drain(events);
    const auto pump=[&](bool holding=false, const simapp::Rect& reading={}) {
        SDL_JoystickUpdate();
        SDL_Event e{};
        while(SDL_PeepEvents(&e,1,SDL_GETEVENT,SDL_CONTROLLERAXISMOTION,SDL_CONTROLLERDEVICEREMAPPED)>0)
            input.Handle(e,state,events,true,false,holding,reading);
    };
    const auto button=[&](SDL_GameControllerButton key,bool pressed,bool holding=false,const simapp::Rect& reading={}) {
        Check(SDL_JoystickSetVirtualButton(joystick,key,pressed)==0,SDL_GetError());
        pump(holding,reading);
    };
    const auto axis=[&](SDL_GameControllerAxis key,Sint16 value) {
        Check(SDL_JoystickSetVirtualAxis(joystick,key,value)==0,SDL_GetError());
        pump();
    };
    button(SDL_CONTROLLER_BUTTON_B,true,true);
    button(SDL_CONTROLLER_BUTTON_B,false,true);
    auto commands=Drain(events);
    Check(commands.size()==1&&commands[0].DesktopEscape&&commands[0].TextCancel&&
          (commands[0].Down&simapp::BTN_B)&&!commands[0].DesktopDelete,
          "virtual pad B cancels a held object exactly once");
    button(SDL_CONTROLLER_BUTTON_BACK,true);
    input.SetKeyboardShift(state,false);
    button(SDL_CONTROLLER_BUTTON_B,true,true);
    button(SDL_CONTROLLER_BUTTON_B,false,true);
    commands=Drain(events);
    Check(commands.size()==2&&commands[0].DesktopShift&&commands[1].DesktopDelete&&
          !commands[1].TextCancel,"virtual pad modifier can deliberately sell");
    axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT,32767);
    axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT,-32768);
    commands=Drain(events);
    Check(commands.size()==2&&commands[0].TouchDown&&commands[1].TouchUp&&
          commands[0].DesktopShift&&commands[1].DesktopShift,
          "virtual pad delivers the purchase modifier for both placement edges");
    input.SetKeyboardShift(state,true);
    button(SDL_CONTROLLER_BUTTON_BACK,false);
    Check(state.DesktopShift,"releasing the pad modifier retains keyboard Shift");
    input.SetKeyboardShift(state,false);
    Drain(events);

    input.Handle(Finger(SDL_FINGERDOWN,window,50,.5f,.5f),state,events,true,false);
    Check(Drain(events).front().TouchDown,"touch owns slider or lot gesture before a remap");
    SDL_Event remap{};
    remap.type=SDL_CONTROLLERDEVICEREMAPPED;
    remap.cdevice.which=input.ControllerId();
    input.Handle(remap,state,events,true,false);
    commands=Drain(events);
    Check(state.Touching && std::none_of(commands.begin(),commands.end(),[](const auto& item){
        return item.PointerCancelled || item.TouchUp;
    }),"remapping controller does not cancel a touch capture");
    input.Handle(Finger(SDL_FINGERUP,window,50,.5f,.5f),state,events,true,false);
    Check(Drain(events).front().TouchUp,"only the original finger releases the slider or lot gesture");
    input.Frame(0,state,events,true);
    Drain(events);

    const int x=state.TouchX;
    axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT,32767);
    axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT,22000);
    commands=Drain(events);
    Check(commands.size()==1&&commands[0].MouseRightDown&&commands[0].MouseRightHeld&&
          !commands[0].TouchDown,"virtual pad L2 emits one secondary click");
    axis(SDL_CONTROLLER_AXIS_RIGHTX,32767);
    input.Frame(100,state,events,true);
    commands=Drain(events);
    Check(commands.size()==1&&commands[0].TouchX>x&&commands[0].MouseRightHeld&&
          !commands[0].MouseRightDown,"right stick drags the held virtual secondary pointer");
    axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT,-32768);
    axis(SDL_CONTROLLER_AXIS_RIGHTX,0);
    commands=Drain(events);
    Check(commands.size()==1&&commands[0].MouseRightUp&&!commands[0].MouseRightHeld,
          "virtual pad L2 releases the secondary pointer exactly once");

    const simapp::Rect reading(200,160,400,300);
    button(SDL_CONTROLLER_BUTTON_DPAD_DOWN,true,false,reading);
    button(SDL_CONTROLLER_BUTTON_DPAD_DOWN,false,false,reading);
    commands=Drain(events);
    Check(commands.size()==1&&commands[0].ReadingScroll==-1&&
          commands[0].DesktopAction==simapp::DesktopCommand::None,
          "virtual D-pad scrolls a reading area without zooming");
    button(SDL_CONTROLLER_BUTTON_B,true);
    button(SDL_CONTROLLER_BUTTON_B,false);
    commands=Drain(events);
    Check(commands.size()==1&&commands[0].DesktopEscape&&!commands[0].DesktopDelete,
          "virtual pad Escape reaches empty-handed consumers");
    axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT,32767);
    Drain(events);
    Check(SDL_JoystickDetachVirtual(device)==0,SDL_GetError());
    input.Frame(0,state,events,true);
    commands=Drain(events);
    Check(commands.size()==1&&commands[0].PointerCancelled&&!state.MouseRightHeld,
          "disconnect cancels a virtual secondary capture without activating it");
}
static void CheckCanvasUpload() {
    constexpr int w=800, h=600;
    using Surface=std::unique_ptr<SDL_Surface,decltype(&SDL_FreeSurface)>;
    using Renderer=std::unique_ptr<SDL_Renderer,decltype(&SDL_DestroyRenderer)>;
    using Texture=std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)>;
    Surface surface(SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_ABGR8888), SDL_FreeSurface);
    Renderer renderer(SDL_CreateSoftwareRenderer(surface.get()),SDL_DestroyRenderer);
    Texture texture(SDL_CreateTexture(renderer.get(),SDL_PIXELFORMAT_ABGR8888,SDL_TEXTUREACCESS_STREAMING,w,h),SDL_DestroyTexture);
    Check(bool(texture),"portable canvas texture");
    SdlCanvasUpload upload;
    std::vector<Uint32> pixels(w*h,0xff123456), readback(w*h);
    auto verify=[&](std::size_t expectedBytes) {
        upload.bytes=0;
        Check(upload.Upload(texture.get(),pixels,w,h),"upload completed canvas");
        Check(upload.bytes==expectedBytes,"expected canvas upload bytes");
        Check(SDL_RenderCopy(renderer.get(),texture.get(),nullptr,nullptr)==0,"copy retained texture");
        Check(SDL_RenderReadPixels(renderer.get(),nullptr,SDL_PIXELFORMAT_ABGR8888,readback.data(),w*4)==0 &&
              readback==pixels,"every displayed pixel matches full upload");
    };
    verify(pixels.size()*4);
    verify(0);
    using Change=SdlCanvasUpload::BaseChange;
    Change change=Change::Unknown;
    Check(upload.Upload(texture.get(),pixels,w,h,false,&change) && change==Change::Unchanged,
          "unchanged canvas is identified");
    const SDL_Rect cursor{240,33,4,3};
    Uint32 fakeCursor[12]{};
    Check(SDL_UpdateTexture(texture.get(),&cursor,fakeCursor,4*4)==0,"paint cursor for trace");
    upload.paintedCursor=cursor;
    upload.bytes=0;
    Check(upload.Upload(texture.get(),pixels,w,h,false,&change) && change==Change::Unchanged &&
          upload.bytes==cursor.w*cursor.h*sizeof(Uint32),"cursor restoration does not count as a new base");
    pixels[0]^=1;
    Check(upload.Upload(texture.get(),pixels,w,h,false,&change) && change==Change::Changed,
          "changed canvas is identified");
    Check(SDL_UpdateTexture(texture.get(),&cursor,fakeCursor,4*4)==0,"paint previous cursor");
    upload.paintedCursor=cursor;
    pixels[180*w+50]^=0x12;
    pixels.back()^=0x34;
    verify((4*3 + 1 + 1)*sizeof(Uint32));
    verify(0);
    // A changing control overlaps the old cursor and crosses a band boundary.
    Check(SDL_UpdateTexture(texture.get(),&cursor,fakeCursor,4*4)==0,"repaint cursor");
    upload.paintedCursor=cursor;
    pixels[31*w+239]^=0x45;
    verify(5*5*sizeof(Uint32));
    verify(0);
    // A narrow animation extending through many bands must stay a narrow transfer.
    for (int y=0; y<440; ++y) pixels[y*w+205] ^= 0x876543;
    verify(440*sizeof(Uint32));

    // The software pointer can stay in the texture while other regions change.
    Check(SDL_UpdateTexture(texture.get(),&cursor,fakeCursor,4*4)==0,"paint stationary pointer");
    upload.paintedCursor=cursor;
    upload.bytes=0;
    pixels[1]^=0x12;
    Check(upload.Upload(texture.get(),pixels,w,h,true) && upload.bytes==sizeof(Uint32) &&
          upload.paintedCursor.w==cursor.w,"retain pointer outside damaged region");
    Check(SDL_RenderCopy(renderer.get(),texture.get(),nullptr,nullptr)==0 &&
          SDL_RenderReadPixels(renderer.get(),nullptr,SDL_PIXELFORMAT_ABGR8888,readback.data(),w*4)==0 &&
          readback[cursor.y*w+cursor.x]==0 && readback[1]==pixels[1],"pointer is still displayed");
    // A background change beneath an inverted pointer requires a new composition.
    pixels[cursor.y*w+cursor.x]^=0x34;
    Check(upload.Upload(texture.get(),pixels,w,h,true) && upload.paintedCursor.w==0,
          "damage underneath invalidates pointer");
    // Repaint the whole pointer as the presentation code does, then hide it.
    Check(SDL_UpdateTexture(texture.get(),&cursor,fakeCursor,4*4)==0,"redraw stationary pointer");
    upload.paintedCursor=cursor;
    verify(cursor.w*cursor.h*sizeof(Uint32));
    for(std::size_t i=0;i<pixels.size();++i) pixels[i]^=0x876543;
    verify(pixels.size()*4);
    upload.Invalidate();
    verify(pixels.size()*4);

    upload = SdlCanvasUpload(SdlCanvasUpload::Region::FullWidthBands);
    verify(pixels.size()*4);
    verify(0);
    pixels[31*w+50] ^= 0x38;
    pixels[32*w+50] ^= 0x38;
    verify(32*w*sizeof(Uint32));
    Check(SDL_UpdateTexture(texture.get(),&cursor,fakeCursor,4*4)==0,"paint cursor for band upload");
    upload.paintedCursor=cursor;
    pixels[180*w+50]^=0x12;
    upload.bytes=0;
    Check(upload.Upload(texture.get(),pixels,w,h,true) && upload.bytes==16*w*sizeof(Uint32) &&
          upload.paintedCursor.w==cursor.w,"untouched band retains the cursor");
    verify(16*w*sizeof(Uint32));

    texture.reset();
    texture.reset(SDL_CreateTexture(renderer.get(),SDL_PIXELFORMAT_ABGR8888,SDL_TEXTUREACCESS_STREAMING,w,h));
    Check(bool(texture),"recreate texture with the same dimensions");
    upload.Invalidate();
    verify(pixels.size()*4);
    verify(0);

    upload = SdlCanvasUpload(SdlCanvasUpload::Region::FullFrame);
    Check(upload.Upload(texture.get(),pixels,w,h,false,&change) && change==Change::Unknown,
          "full upload cannot establish equality without a retained base");
    verify(pixels.size()*sizeof(Uint32));
    verify(pixels.size()*sizeof(Uint32));
    Check(SDL_UpdateTexture(texture.get(),&cursor,fakeCursor,4*4)==0,"paint cursor for full upload");
    upload.paintedCursor=cursor;
    Check(upload.Upload(texture.get(),pixels,w,h,true) && upload.paintedCursor.w==0,
          "full upload invalidates the retained cursor so presentation can repaint it");
    verify(pixels.size()*sizeof(Uint32));
}
// Replace the backing pixels without changing the logical size, just as a
// device reset can. A target reset may also retain no usable base.
static void CheckResetPresentation(Uint32 eventType, bool move) {
    constexpr int w = 64, h = 48;
    using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)>;
    using Renderer = std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)>;
    using Texture = std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)>;
    Surface surface(SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ABGR8888), SDL_FreeSurface);
    Renderer renderer(SDL_CreateSoftwareRenderer(surface.get()), SDL_DestroyRenderer);
    Texture texture(nullptr, SDL_DestroyTexture);
    auto recreate = [&] {
        texture.reset(SDL_CreateTexture(renderer.get(), SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, w, h));
        Check(bool(texture), "create reset fixture texture");
    };
    recreate();
    std::vector<Uint32> canvas(w * h), readback(w * h);
    for (std::size_t i = 0; i < canvas.size(); ++i) canvas[i] = 0xff000000u | Uint32(i);
    odh::CursorImage cursor;
    cursor.width = 2;
    cursor.height = 1;
    cursor.pixels = {{{0, 0, 0, 0}}, {{255, 255, 255, 255}}};
    cursor.invert = {1, 0};
    SdlCanvasUpload upload;
    AppInput point;
    point.TouchX = 3;
    point.TouchY = 7;
    auto paint = [&] {
        Check(SdlPortableInput::UploadCursor(texture.get(), canvas, w, h, point, &cursor, false,
                                              &upload.paintedCursor), "paint reset fixture cursor");
    };
    auto present = [&] {
        Check(SDL_RenderCopy(renderer.get(), texture.get(), nullptr, nullptr) == 0, "copy reset frame");
        SDL_RenderPresent(renderer.get());
        Check(SDL_RenderReadPixels(renderer.get(), nullptr, SDL_PIXELFORMAT_ABGR8888, readback.data(),
                                   w * sizeof(Uint32)) == 0, "read reset frame");
        auto expected = canvas;
        const auto at = point.TouchY * w + point.TouchX;
        expected[at] ^= 0x00ffffffu;
        expected[at + 1] = 0xffffffffu;
        Check(readback == expected, "presented frame after SDL reset differs from the full scene and cursor");
    };
    Check(upload.Upload(texture.get(), canvas, w, h), "upload initial scene");
    paint();
    present();
    if (eventType == SDL_RENDER_DEVICE_RESET) recreate();
    std::vector<Uint32> lost(w * h, 0xffff00ffu);
    Check(SDL_UpdateTexture(texture.get(), nullptr, lost.data(), w * sizeof(Uint32)) == 0, "discard old base");
    upload.Invalidate();
    auto hover = [&](int nextX) {
        if (upload.HasUploadedBase() && point.TouchX != nextX) {
            Check(SdlPortableInput::UploadCursor(texture.get(), canvas, w, h, point, &cursor, true),
                  "restore previous cursor background");
            point.TouchX = nextX;
            paint();
            present();
            return true;
        }
        point.TouchX = nextX;
        return false;
    };
    Check(!hover(move ? 21 : point.TouchX), "wait for scene upload after reset");
    upload.bytes = 0;
    Check(upload.Upload(texture.get(), canvas, w, h, true) && upload.bytes == canvas.size() * sizeof(Uint32)
          && upload.paintedCursor.w == 0, "rebuild the entire base before painting the cursor");
    paint();
    present();
    Check(hover(point.TouchX + 1), "early hover resumes on restored texture");
    canvas.back() ^= 0x80u;
    upload.bytes = 0;
    Check(upload.Upload(texture.get(), canvas, w, h, true) && upload.bytes == sizeof(Uint32),
          "incremental updates resume after reset");
    present();
}
int main(){SDL_SetMainReady();try{
 SDL_setenv("SDL_VIDEODRIVER","dummy",1);SDL_setenv("SDL_AUDIODRIVER","dummy",1);
 SdlPortableInput::Configure(PortableInputProfile::Switch);
 Check(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_GAMECONTROLLER|SDL_INIT_JOYSTICK|SDL_INIT_EVENTS)==0,SDL_GetError());
 struct End{~End(){SDL_Quit();}} end;
 CheckCanvasUpload();
 for (auto type : {SDL_RENDER_DEVICE_RESET, SDL_RENDER_TARGETS_RESET})
     for (bool moving : {false, true}) CheckResetPresentation(type, moving);
 std::unique_ptr<SDL_Window,decltype(&SDL_DestroyWindow)> window(SDL_CreateWindow("input fixture",0,0,1280,720,SDL_WINDOW_SHOWN),SDL_DestroyWindow);Check(bool(window),SDL_GetError());
 std::unique_ptr<SDL_Renderer,decltype(&SDL_DestroyRenderer)> renderer(SDL_CreateRenderer(window.get(),-1,SDL_RENDERER_SOFTWARE),SDL_DestroyRenderer);Check(bool(renderer),SDL_GetError());
 CheckAndroidSurfacePointer(window.get(),renderer.get());
 CheckCanvasTransition(window.get(),renderer.get());
    for(const auto profile : {PortableInputProfile::Switch,PortableInputProfile::Vita,PortableInputProfile::Android}) {
        CheckTouchExit(window.get(),renderer.get(),profile,false);
        CheckTouchExit(window.get(),renderer.get(),profile,true);
    }
    CheckTouchAfterBackground(window.get(), renderer.get(), PortableInputProfile::Switch, 0);
    CheckTouchAfterBackground(window.get(), renderer.get(), PortableInputProfile::Vita, 0);
    CheckTouchAfterBackground(window.get(), renderer.get(), PortableInputProfile::Vita, 1);
    CheckAndroidWorldTouch(window.get(),renderer.get());
    CheckAndroidLiveTouch(window.get(),renderer.get());
    CheckAndroidQueueTouch(window.get(),renderer.get());
 const auto box=PortableCanvas::Fit(1280,720,800,600);Check(box.Box.x==160&&box.Box.y==0&&box.Box.w==960&&box.Box.h==720,"uniform letterbox");
 Check(box.Point(.5,.5,1280,720)==std::optional<std::array<int,2>>({400,300}),"center maps once");
 Check(!box.Point(0,.5,1280,720)&&!box.Point(1,.5,1280,720)&&!box.Point(.875,.5,1280,720),"black bars/right boundary rejected");
 Check(box.Point(.125,0,1280,720)==std::optional<std::array<int,2>>({0,0}),"content origin");
 Check(PortableCanvas::Fit(800,600,800,600).Point(1,1,800,600)==std::optional<std::array<int,2>>({799,599}),"physical last pixel remains actionable");
 Check(!box.Point(std::nan(""),.5,1280,720),"nonfinite rejected");
 { // Exercise the exact raw-target presentation used by portable main.cpp.
 std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)> t(SDL_CreateTexture(renderer.get(),SDL_PIXELFORMAT_ABGR8888,SDL_TEXTUREACCESS_STREAMING,800,600),SDL_DestroyTexture);
 std::vector<Uint32> pixels(800*600,0xff224466u);Check(SDL_UpdateTexture(t.get(),nullptr,pixels.data(),800*4)==0,"fixture texture upload");
 SDL_SetRenderDrawColor(renderer.get(),0,0,0,255);SDL_RenderClear(renderer.get());Check(SDL_RenderCopy(renderer.get(),t.get(),nullptr,&box.Box)==0,"explicit content rectangle renders");
 auto pixel=[&](int x,int y){Uint32 v=0;const SDL_Rect r{x,y,1,1};Check(SDL_RenderReadPixels(renderer.get(),&r,SDL_PIXELFORMAT_ABGR8888,&v,4)==0,"read in-memory presentation");return v;};
 Check(pixel(159,360)==0xff000000u&&pixel(160,360)==0xff224466u&&pixel(1119,360)==0xff224466u&&pixel(1120,360)==0xff000000u,"drawn letterbox agrees with input boundary");
 SDL_FlushEvents(SDL_FIRSTEVENT,SDL_LASTEVENT);auto raw=Finger(SDL_FINGERDOWN,window.get(),99,.01f,.5f);Check(SDL_PushEvent(&raw)==1,"raw touch fixture enqueued");SDL_Event event{};Check(SDL_PollEvent(&event)&&event.type==SDL_FINGERDOWN&&event.tfinger.x==.01f,"portable event keeps black-bar coordinates");
 Check(SDL_RenderSetLogicalSize(renderer.get(),800,600)==0,"unchanged PC automatic logical presentation available");
 raw=Finger(SDL_FINGERDOWN,window.get(),99,.01f,.5f);Check(SDL_PushEvent(&raw)==1,"logical touch fixture enqueued");
 // Peep this event after the real renderer watch, independent of a preceding
 // PollEvent cycle's internal sentinel; no SDL touch conversion is simulated.
 Check(SDL_PeepEvents(&event,1,SDL_GETEVENT,SDL_FINGERDOWN,SDL_FINGERDOWN)==1&&event.tfinger.x==0,"SDL logical mode clamps bar touch, motivating raw portable rectangle");
 Check(SDL_RenderSetLogicalSize(renderer.get(),0,0)==0,"restore raw portable target after PC fixture");
 }
 const int device=SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,SDL_CONTROLLER_AXIS_MAX,SDL_CONTROLLER_BUTTON_MAX,0);Check(device>=0,SDL_GetError());
 SDL_Joystick* joystick=SDL_JoystickOpen(device);Check(joystick!=nullptr,SDL_GetError());
 { // One runtime owner and one real SDL virtual controller, no App/VM/display.
 SdlPortableInput portable(window.get(),renderer.get(),800,600,PortableInputProfile::Switch);
 Check(portable.HasController(),"SDL-mapped virtual controller opens");
 InputSequence q;AppInput state;portable.InitialState(state);q.SetFocused(true);q.BeginPoll();portable.Frame(0,state,q,true);Drain(q);
 auto touch=[&](SDL_Event e,bool focus=true){portable.Handle(e,state,q,focus,false);};
 touch(Finger(SDL_FINGERDOWN,window.get(),7,.5f,.5f));
 SDL_Event synth{};synth.type=SDL_MOUSEBUTTONDOWN;synth.button.which=SDL_TOUCH_MOUSEID;synth.button.windowID=SDL_GetWindowID(window.get());synth.button.button=SDL_BUTTON_LEFT;touch(synth);
 touch(Finger(SDL_FINGERDOWN,window.get(),8,.8f,.8f));touch(Finger(SDL_FINGERUP,window.get(),8,.8f,.8f));
 touch(Finger(SDL_FINGERMOTION,window.get(),7,.6f,.5f));touch(Finger(SDL_FINGERUP,window.get(),7,.6f,.5f));
 auto packets=Drain(q);unsigned downs=0,ups=0;for(auto& p:packets){downs+=p.TouchDown;ups+=p.TouchUp;}
 Check(downs==1&&ups==1&&packets.front().TouchX==400&&packets.back().TouchX==506&&!packets.back().Touching,"one finger, no synthesized duplicate, ordered drag/release");
 q.BeginPoll();touch(Finger(SDL_FINGERDOWN,window.get(),1,.01f,.5f));Check(!q.Pending(),"bar down never acquires");
 auto wrong=Finger(SDL_FINGERDOWN,window.get(),1,.5f,.5f);wrong.tfinger.windowID++;touch(wrong);Check(!q.Pending(),"foreign window rejected");
 touch(Finger(SDL_FINGERDOWN,window.get(),1,.5f,.5f));touch(Finger(SDL_FINGERMOTION,window.get(),1,.01f,.5f));
 packets=Drain(q);Check(packets.size()==1&&packets[0].PointerCancelled&&packets[0].TouchX==-1,"leaving content cancels, never click-up");
 q.BeginPoll();touch(Finger(SDL_FINGERDOWN,window.get(),2,.5f,.5f));Check(!q.Pending(),"second finger cannot adopt cancelled contact");touch(Finger(SDL_FINGERUP,window.get(),1,.01f,.5f));touch(Finger(SDL_FINGERDOWN,window.get(),2,.5f,.5f));Check(q.Pending()==1,"new gesture after old release");
 q.SetFocused(false);portable.Reset(state);state=AppInput();state.DesktopPointer=true;state.TouchX=state.TouchY=-1;
 packets=Drain(q);Check(packets.size()==1&&packets[0].PointerCancelled,"focus discards queued press");touch(Finger(SDL_FINGERUP,window.get(),2,.5f,.5f),false);
 q.SetFocused(true);q.BeginPoll();portable.Frame(0,state,q,true);Drain(q);
 SDL_JoystickSetVirtualAxis(joystick,SDL_CONTROLLER_AXIS_RIGHTX,26000);SDL_JoystickSetVirtualAxis(joystick,SDL_CONTROLLER_AXIS_LEFTY,-20000);SDL_JoystickUpdate();
 const int before=400;state.CircleX=state.CircleY=0;portable.Frame(100,state,q,true);packets=Drain(q);Check(state.TouchX>before&&state.CircleY>0,"right stick cursor, left stick camera");
 SDL_JoystickSetVirtualAxis(joystick,SDL_CONTROLLER_AXIS_RIGHTX,0);SDL_JoystickSetVirtualAxis(joystick,SDL_CONTROLLER_AXIS_LEFTY,0);SDL_JoystickUpdate();
 auto button=[&](Uint8 b,bool holding=false,bool text=false,const simapp::Rect& reading={}){
   portable.Handle(Pad(SDL_CONTROLLERBUTTONDOWN,portable.ControllerId(),b),state,q,true,text,holding,reading);
   portable.Handle(Pad(SDL_CONTROLLERBUTTONUP,portable.ControllerId(),b),state,q,true,text,holding,reading);
   return Drain(q);
 };
 packets=button(SDL_CONTROLLER_BUTTON_A);Check(packets.size()==1&&packets[0].DesktopAction==simapp::DesktopCommand::Live,"bottom mode button");
 packets=button(SDL_CONTROLLER_BUTTON_X);Check(packets[0].DesktopAction==simapp::DesktopCommand::Buy,"left mode button");
 packets=button(SDL_CONTROLLER_BUTTON_Y);Check(packets[0].DesktopAction==simapp::DesktopCommand::Build,"top mode button");
 packets=button(SDL_CONTROLLER_BUTTON_B,true);
 Check(packets.size()==1&&(packets[0].Down&simapp::BTN_B)&&packets[0].DesktopEscape&&
       packets[0].TextCancel&&!packets[0].DesktopDelete,"cancel returns a grabbed object without selling it");
 packets=button(SDL_CONTROLLER_BUTTON_B);
 Check(packets.size()==1&&(packets[0].Down&simapp::BTN_B)&&packets[0].DesktopEscape&&!packets[0].DesktopDelete,
       "back/cancel is Escape without an object in hand too");
 packets=button(SDL_CONTROLLER_BUTTON_START);Check(packets[0].DesktopAction==simapp::DesktopCommand::Pause&&!packets[0].Down,"pause does not synthesize map-exit Start");
 packets=button(SDL_CONTROLLER_BUTTON_LEFTSHOULDER);Check((packets[0].Down&simapp::BTN_L)&&packets[0].DesktopRotateLeft,"camera/object rotation uses existing command path");
 portable.Handle(Pad(SDL_CONTROLLERBUTTONDOWN,portable.ControllerId(),SDL_CONTROLLER_BUTTON_BACK),state,q,true,false);
 packets=Drain(q);Check(packets.size()==1&&packets[0].DesktopShift,"Select holds the purchase modifier");
 packets=button(SDL_CONTROLLER_BUTTON_B,true);
 Check(packets.size()==1&&packets[0].DesktopDelete&&!packets[0].Down&&!packets[0].DesktopEscape,
       "Select plus back deliberately sells the held object");
 packets=button(SDL_CONTROLLER_BUTTON_DPAD_RIGHT);Check(packets[0].DesktopAction==simapp::DesktopCommand::SpeedUltra,"modifier exposes third speed");
 packets=button(SDL_CONTROLLER_BUTTON_DPAD_UP);Check(packets[0].Down&simapp::BTN_ZR,"modifier exposes floor up");
 portable.Handle(Pad(SDL_CONTROLLERBUTTONUP,portable.ControllerId(),SDL_CONTROLLER_BUTTON_BACK),state,q,true,false);
 packets=Drain(q);Check(packets.size()==1&&!packets[0].DesktopShift,"Select release clears the purchase modifier");
 const simapp::Rect reading(200,160,400,300);
 packets=button(SDL_CONTROLLER_BUTTON_DPAD_UP,false,false,reading);
 Check(packets.size()==1&&packets[0].ReadingScroll==1&&packets[0].DesktopAction==simapp::DesktopCommand::None,
       "D-pad up reads preceding text without zooming the lot");
 packets=button(SDL_CONTROLLER_BUTTON_DPAD_DOWN,false,false,reading);
 Check(packets.size()==1&&packets[0].ReadingScroll==-1&&!q.Next().Input.ReadingScroll,
       "D-pad down reads following text once per edge");
 packets=button(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
 Check(packets.size()==1&&packets[0].ReadingScroll==0&&packets[0].DesktopAction==simapp::DesktopCommand::ZoomOut,
       "without a scrolling document D-pad still zooms");
 packets=button(SDL_CONTROLLER_BUTTON_A,false,true);Check(packets[0].TextAccept&&packets[0].DesktopAction==simapp::DesktopCommand::None,"text owner accepts without mode switch");
 SDL_Event axis{};axis.type=SDL_CONTROLLERAXISMOTION;axis.caxis.which=portable.ControllerId();axis.caxis.axis=SDL_CONTROLLER_AXIS_TRIGGERRIGHT;axis.caxis.value=32767;
 portable.Handle(axis,state,q,true,false);portable.Handle(axis,state,q,true,false);axis.caxis.value=15000;portable.Handle(axis,state,q,true,false);axis.caxis.value=0;portable.Handle(axis,state,q,true,false);packets=Drain(q);
 Check(packets.size()==2&&packets[0].TouchDown&&packets[0].Touching&&packets[1].TouchUp&&!packets[1].Touching,"trigger one held click/release only");
 // Route actual virtual-driver trigger edges through SDL's event queue.
 SDL_FlushEvents(SDL_FIRSTEVENT,SDL_LASTEVENT);SDL_JoystickSetVirtualAxis(joystick,SDL_CONTROLLER_AXIS_TRIGGERRIGHT,32767);SDL_JoystickUpdate();SDL_Event queued{};
 while(SDL_PeepEvents(&queued,1,SDL_GETEVENT,SDL_CONTROLLERAXISMOTION,SDL_CONTROLLERDEVICEREMAPPED)>0)portable.Handle(queued,state,q,true,false);
 SDL_JoystickSetVirtualAxis(joystick,SDL_CONTROLLER_AXIS_TRIGGERRIGHT,-32768);SDL_JoystickUpdate();
 while(SDL_PeepEvents(&queued,1,SDL_GETEVENT,SDL_CONTROLLERAXISMOTION,SDL_CONTROLLERDEVICEREMAPPED)>0)portable.Handle(queued,state,q,true,false);
 packets=Drain(q);downs=0;ups=0;for(auto& p:packets){downs+=p.TouchDown;ups+=p.TouchUp;}Check(downs==1&&ups==1,"actual SDL virtual-trigger queue delivers exactly one click");
 q.BeginPoll();touch(Finger(SDL_FINGERDOWN,window.get(),4,.5f,.5f));axis.caxis.value=32767;portable.Handle(axis,state,q,true,false);touch(Finger(SDL_FINGERUP,window.get(),4,.5f,.5f));axis.caxis.value=0;portable.Handle(axis,state,q,true,false);packets=Drain(q);downs=0;for(auto& p:packets)downs+=p.TouchDown;Check(downs==1,"touch and trigger cannot own two primary clicks");
 // Sampled physical mouse release cancels only that source's capture.
 q.BeginPoll();SDL_Event physical{};physical.type=SDL_MOUSEBUTTONDOWN;physical.button.windowID=SDL_GetWindowID(window.get());physical.button.which=0;physical.button.button=SDL_BUTTON_LEFT;physical.button.x=640;physical.button.y=360;
 portable.Handle(physical,state,q,true,false);Check(state.Touching,"physical mouse press owns capture");Drain(q);
 Check(!(SDL_GetMouseState(nullptr,nullptr)&SDL_BUTTON_LMASK),"fixture physical mouse is released, missing-up event intentionally absent");portable.Frame(0,state,q,true);packets=Drain(q);Check(packets.size()==1&&packets[0].PointerCancelled&&!state.Touching,"missing physical-mouse release cancels instead of clicking");
 q.BeginPoll();portable.Handle(physical,state,q,true,false);Check(state.Touching,"fresh mouse gesture accepted after sampled release");physical.type=SDL_MOUSEBUTTONUP;portable.Handle(physical,state,q,true,false);Drain(q);
 q.BeginPoll();physical.type=SDL_MOUSEBUTTONDOWN;portable.Handle(physical,state,q,true,false);Check(state.Touching,"mouse owns gesture before focus loss");
 q.SetFocused(false);portable.Reset(state);state=AppInput();state.DesktopPointer=true;state.TouchX=state.TouchY=-1;Drain(q);
 q.SetFocused(true);q.BeginPoll();portable.Frame(0,state,q,true);Drain(q);portable.Handle(physical,state,q,true,false);Check(state.Touching,"mouse released outside clears suppression before first new gesture");physical.type=SDL_MOUSEBUTTONUP;portable.Handle(physical,state,q,true,false);Drain(q);
 q.BeginPoll();touch(Finger(SDL_FINGERDOWN,window.get(),40,.5f,.5f));Drain(q);portable.Frame(0,state,q,true);packets=Drain(q);Check(state.Touching&&std::none_of(packets.begin(),packets.end(),[](const auto& p){return p.PointerCancelled;}),"touch hold ignores released physical mouse");touch(Finger(SDL_FINGERUP,window.get(),40,.5f,.5f));Drain(q);
 q.BeginPoll();portable.Frame(0,state,q,true);Drain(q);axis.caxis.value=32767;portable.Handle(axis,state,q,true,false);Drain(q);portable.Frame(0,state,q,true);packets=Drain(q);Check(state.Touching&&std::none_of(packets.begin(),packets.end(),[](const auto& p){return p.PointerCancelled;}),"controller hold ignores released physical mouse");axis.caxis.value=0;portable.Handle(axis,state,q,true,false);Drain(q);
 q.BeginPoll();axis.caxis.value=32767;portable.Handle(axis,state,q,true,false);Drain(q);
 Check(state.Touching,"controller owns a gesture before disconnect");
 SDL_Event removed{};removed.type=SDL_CONTROLLERDEVICEREMOVED;removed.cdevice.which=portable.ControllerId();
 Check(SDL_JoystickDetachVirtual(device)==0,SDL_GetError());
 // Some backends see attachment loss before delivering the removal event.
 portable.Frame(0,state,q,true);packets=Drain(q);
 Check(!portable.HasController()&&!state.Touching&&packets.size()==1&&packets[0].PointerCancelled&&packets[0].TouchX==-1,
       "sampled disconnect cancels a held gesture without a click");
 portable.Handle(removed,state,q,true,false);
 Check(!q.Pending(),"late disconnect event must not cancel the gesture twice");
 }
 SDL_JoystickClose(joystick);
 { // Switch SDL keeps the slot attached when its native source disappears.
 const int v=SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,SDL_CONTROLLER_AXIS_MAX,SDL_CONTROLLER_BUTTON_MAX,0);Check(v>=0,SDL_GetError());
 SdlPortableInput portable(window.get(),renderer.get(),800,600,PortableInputProfile::Switch);
 InputSequence q;AppInput state;portable.InitialState(state);
 const auto id=portable.ControllerId();
 auto* fixedSlot=SDL_JoystickFromInstanceID(id);
 Check(fixedSlot&&SDL_JoystickGetAttached(fixedSlot),"Switch fixture keeps an SDL slot attached");
 auto sample=[&](bool connected,bool neutral,bool changed=false){portable.ObserveSwitchController(connected,neutral,changed,state,q);};
 auto trigger=[&](Sint16 value){SDL_Event event{};event.type=SDL_CONTROLLERAXISMOTION;event.caxis.which=id;
  event.caxis.axis=SDL_CONTROLLER_AXIS_TRIGGERRIGHT;event.caxis.value=value;portable.Handle(event,state,q,true,false);};
 sample(true,true);portable.Frame(0,state,q,true);Drain(q);
 trigger(32767);Check(state.Touching&&!Drain(q).empty(),"Switch native fixture starts a held trigger");
 sample(false,false);auto packets=Drain(q);
 Check(!portable.HasController()&&!state.Touching&&packets.size()==1&&packets[0].PointerCancelled,
       "native disconnect cancels the held gesture with no SDL removal");
 q.BeginPoll();sample(false,false);trigger(0);
 Check(!q.Pending(),"ongoing absence and stale release do not repeat cancellation");
 portable.Handle(Finger(SDL_FINGERDOWN,window.get(),41,.5f,.5f),state,q,true,false);Drain(q);
 sample(true,false);Check(!portable.HasController()&&state.Touching&&!q.Pending(),"native hold blocks reopen without discarding front touch");
 portable.Handle(Finger(SDL_FINGERUP,window.get(),41,.5f,.5f),state,q,true,false);
 packets=Drain(q);Check(packets.size()==1&&packets[0].TouchUp&&!packets[0].PointerCancelled,
       "touch gesture still completes while the controller is unavailable");
 sample(true,true);Check(portable.HasController()&&portable.ControllerId()==id,"neutral native pad reopens the same SDL slot");
 trigger(0);trigger(32767);
 sample(true,false);portable.Frame(0,state,q,true);Drain(q);trigger(32767);
 Check(!q.Pending()&&!state.Touching,"stale SDL edges and native non-neutral state cannot arm the reopened slot");
 sample(true,true);portable.Frame(0,state,q,true);Drain(q);trigger(32767);trigger(0);
 packets=Drain(q);Check(packets.size()==2&&packets[0].TouchDown&&packets[1].TouchUp,
       "first fresh trigger gesture works again without restarting the game");
 SDL_Event mouse{};mouse.type=SDL_MOUSEBUTTONDOWN;mouse.button.windowID=SDL_GetWindowID(window.get());
 mouse.button.button=SDL_BUTTON_LEFT;mouse.button.x=640;mouse.button.y=360;
 portable.Handle(mouse,state,q,true,false);Drain(q);
 sample(true,false,true);
 Check(!portable.HasController()&&state.Touching&&!q.Pending(),"connected source transition preserves mouse capture");
 mouse.type=SDL_MOUSEBUTTONUP;portable.Handle(mouse,state,q,true,false);packets=Drain(q);
 Check(packets.size()==1&&packets[0].TouchUp&&!packets[0].PointerCancelled,"mouse release still works after source transition");
 Check(SDL_JoystickDetachVirtual(v)==0,SDL_GetError());
 }
 { // Vita rear halves are independent L2/R2; front remains direct touch.
 const int v=SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,SDL_CONTROLLER_AXIS_MAX,SDL_CONTROLLER_BUTTON_MAX,0);Check(v>=0,SDL_GetError());
 SdlPortableInput portable(window.get(),renderer.get(),800,600,PortableInputProfile::Vita);
 InputSequence q;AppInput state;portable.InitialState(state);portable.Frame(0,state,q,true);Drain(q);
 auto rear=[&](Uint32 type,SDL_FingerID id,float x,bool focus=true,bool text=false){portable.Handle(Finger(type,window.get(),id,x,.5f,1),state,q,focus,text);};
 const auto origin=std::array<int,2>{state.TouchX,state.TouchY};
 rear(SDL_FINGERDOWN,10,.75f);auto packets=Drain(q);Check(packets.size()==1&&packets[0].TouchDown&&state.Touching,"rear right starts held cursor click");
 Check(state.TouchX==origin[0]&&state.TouchY==origin[1],"rear buttons never move cursor");
 SDL_Joystick* vitaPad=SDL_JoystickFromInstanceID(portable.ControllerId());Check(vitaPad,"Vita virtual pad instance");SDL_JoystickSetVirtualAxis(vitaPad,SDL_CONTROLLER_AXIS_RIGHTX,32767);SDL_JoystickUpdate();portable.Frame(100,state,q,true);packets=Drain(q);Check(state.Touching&&state.TouchX>origin[0]&&!packets.empty()&&!packets.back().TouchDown,"right stick drags cursor while rear R2 remains held");SDL_JoystickSetVirtualAxis(vitaPad,SDL_CONTROLLER_AXIS_RIGHTX,0);SDL_JoystickUpdate();
 rear(SDL_FINGERDOWN,11,.25f);Check(!q.Pending()&&state.Touching,"rear left does not steal rear right's pointer capture");
 rear(SDL_FINGERMOTION,11,.9f);rear(SDL_FINGERMOTION,10,.1f);Check(!q.Pending()&&state.Touching,"crossing halves neither repeats nor reassigns trigger");
 rear(SDL_FINGERDOWN,12,.75f);rear(SDL_FINGERUP,12,.75f);Check(!q.Pending()&&state.Touching,"second rear finger cannot steal or release right trigger");
 rear(SDL_FINGERUP,11,.9f);Check(!q.Pending()&&state.Touching,"left release leaves right held");
 rear(SDL_FINGERUP,10,.1f);packets=Drain(q);Check(packets.size()==1&&packets[0].TouchUp&&!state.Touching,"right finger release ends exactly one click");
 rear(SDL_FINGERDOWN,13,.25f);packets=Drain(q);
 Check(packets.size()==1&&packets[0].MouseRightDown&&state.MouseRightHeld,"rear left starts secondary pointer capture");
 rear(SDL_FINGERDOWN,14,.75f);rear(SDL_FINGERUP,14,.75f);
 Check(!q.Pending()&&state.MouseRightHeld&&!state.Touching,"rear right cannot steal or release rear left's pointer capture");
 rear(SDL_FINGERMOTION,13,.75f);rear(SDL_FINGERUP,13,.75f);packets=Drain(q);
 Check(packets.size()==1&&packets[0].MouseRightUp&&!state.MouseRightHeld,"rear release follows the original secondary finger");
 portable.Handle(Pad(SDL_CONTROLLERBUTTONDOWN,portable.ControllerId(),SDL_CONTROLLER_BUTTON_BACK),state,q,true,false);
 Drain(q);
 rear(SDL_FINGERDOWN,15,.25f);packets=Drain(q);
 Check(packets.size()==2&&packets[0].DesktopAction==simapp::DesktopCommand::NextSim&&
       packets[1].DesktopAction==simapp::DesktopCommand::CenterSim,"Select plus rear left preserves next Sim and center");
 rear(SDL_FINGERUP,15,.25f);
 portable.Handle(Pad(SDL_CONTROLLERBUTTONUP,portable.ControllerId(),SDL_CONTROLLER_BUTTON_BACK),state,q,true,false);
 Drain(q);
 rear(SDL_FINGERDOWN,20,.25f);Drain(q);rear(SDL_FINGERDOWN,21,.75f);Drain(q);
 q.SetFocused(false);portable.Reset(state);state=AppInput();state.DesktopPointer=true;state.TouchX=state.TouchY=-1;packets=Drain(q);Check(packets.size()==1&&packets[0].PointerCancelled&&!packets[0].Touching,"focus cancels both rear roles without selecting anything");
 q.SetFocused(true);q.BeginPoll();rear(SDL_FINGERDOWN,22,.75f);Check(!q.Pending(),"held cancelled rear half requires its old release");
 rear(SDL_FINGERUP,20,.25f);rear(SDL_FINGERUP,21,.75f);rear(SDL_FINGERUP,22,.75f);rear(SDL_FINGERDOWN,23,.75f);packets=Drain(q);Check(packets.size()==1&&packets[0].TouchDown,"fresh rear press accepted after old release");rear(SDL_FINGERUP,23,.75f);Drain(q);
 rear(SDL_FINGERDOWN,30,.25f,true,true);rear(SDL_FINGERMOTION,30,.25f);Check(!q.Pending(),"L2 never types or switches Sims while editing text");rear(SDL_FINGERUP,30,.25f);
 portable.Handle(Finger(SDL_FINGERDOWN,window.get(),31,.55f,.5f,0),state,q,true,false);Drain(q);const int frontX=state.TouchX;
 rear(SDL_FINGERDOWN,32,.75f);Check(!q.Pending()&&state.Touching&&state.TouchX==frontX,"rear cannot take front-owned click");
 portable.Handle(Finger(SDL_FINGERUP,window.get(),31,.55f,.5f,0),state,q,true,false);packets=Drain(q);Check(packets.size()==1&&packets[0].TouchUp,"front gesture retains own release");rear(SDL_FINGERMOTION,32,.75f);rear(SDL_FINGERUP,32,.75f);Check(!q.Pending()&&!state.Touching,"held rear gesture cannot adopt front capture after release");
 rear(SDL_FINGERDOWN,33,.75f);Drain(q);portable.Handle(Finger(SDL_FINGERDOWN,window.get(),34,.8f,.5f,0),state,q,true,false);portable.Handle(Finger(SDL_FINGERUP,window.get(),34,.8f,.5f,0),state,q,true,false);Check(!q.Pending()&&state.Touching,"front cannot release rear-owned click");rear(SDL_FINGERUP,33,.75f);Drain(q);
 rear(SDL_FINGERDOWN,35,std::nan(""));Check(!q.Pending(),"nonfinite rear DOWN rejected");
 const auto id=portable.ControllerId();portable.Frame(0,state,q,true);Drain(q);
 portable.Handle(Pad(SDL_CONTROLLERBUTTONDOWN,id,SDL_CONTROLLER_BUTTON_LEFTSHOULDER),state,q,true,false);portable.Handle(Pad(SDL_CONTROLLERBUTTONUP,id,SDL_CONTROLLER_BUTTON_LEFTSHOULDER),state,q,true,false);
 portable.Handle(Pad(SDL_CONTROLLERBUTTONDOWN,id,SDL_CONTROLLER_BUTTON_RIGHTSHOULDER),state,q,true,false);portable.Handle(Pad(SDL_CONTROLLERBUTTONUP,id,SDL_CONTROLLER_BUTTON_RIGHTSHOULDER),state,q,true,false);packets=Drain(q);Check(packets.size()==2&&packets[0].DesktopRotateLeft&&packets[1].DesktopRotateRight&&!packets[1].TouchDown,"physical Vita L/R remain L1/R1 camera rotation");
 SDL_JoystickDetachVirtual(v);
 }
 { // Android keeps direct touch with no pad, then accepts hotplug/mapping.
 SdlPortableInput portable(window.get(),renderer.get(),800,600,PortableInputProfile::Android);
 InputSequence q;AppInput state;portable.InitialState(state);portable.Frame(0,state,q,true);Drain(q);Check(!portable.HasController(),"Android touch does not require controller");
 portable.Handle(Finger(SDL_FINGERDOWN,window.get(),1,.5f,.5f,9),state,q,true,false);portable.Handle(Finger(SDL_FINGERUP,window.get(),1,.5f,.5f,9),state,q,true,false);auto packets=Drain(q);Check(packets.size()==2&&packets[0].TouchDown&&packets[1].TouchUp,"Android direct touch works before pad connection");
 portable.Handle(Finger(SDL_FINGERDOWN,window.get(),2,.01f,.5f,9),state,q,true,false);Check(!q.Pending(),"Android black-bar touch does not click");
 const int v=SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,SDL_CONTROLLER_AXIS_MAX,SDL_CONTROLLER_BUTTON_MAX,0);Check(v>=0,SDL_GetError());SDL_Event added{};added.type=SDL_CONTROLLERDEVICEADDED;added.cdevice.which=v;portable.Handle(added,state,q,true,false);Check(portable.HasController(),"Android opens newly connected mapped controller");portable.Frame(0,state,q,true);Drain(q);
 const auto id=portable.ControllerId();portable.Handle(Pad(SDL_CONTROLLERBUTTONDOWN,id,SDL_CONTROLLER_BUTTON_X),state,q,true,false);portable.Handle(Pad(SDL_CONTROLLERBUTTONUP,id,SDL_CONTROLLER_BUTTON_X),state,q,true,false);packets=Drain(q);Check(packets.size()==1&&packets[0].DesktopAction==simapp::DesktopCommand::Buy,"Android external pad uses physical left-face buy mapping");
 auto axis=[&](Uint8 control,Sint16 value,bool text=false){SDL_Event e{};e.type=SDL_CONTROLLERAXISMOTION;e.caxis.which=id;e.caxis.axis=control;e.caxis.value=value;portable.Handle(e,state,q,true,text);};
 axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT,20000);axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT,21000);
 axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT,20000);axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT,25000);packets=Drain(q);
 Check(packets.size()==1&&packets[0].TouchDown&&!state.MouseRightHeld,"Android R2 keeps ownership during an L2 press");
 axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT,0);Check(!q.Pending()&&state.Touching,"L2 release does not release R2");
 axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT,0);packets=Drain(q);
 Check(packets.size()==1&&packets[0].TouchUp&&!state.Touching,"Android R2 release matches its press");
 portable.Handle(Finger(SDL_FINGERDOWN,window.get(),3,.5f,.5f,9),state,q,true,false);Drain(q);axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT,20000);Check(!q.Pending(),"front touch wins ownership over R2");portable.Handle(Finger(SDL_FINGERUP,window.get(),3,.5f,.5f,9),state,q,true,false);Drain(q);axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT,22000);Check(!q.Pending()&&!state.Touching,"held trigger cannot adopt released front capture on analog noise");axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT,0);
 axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT,20000,true);axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT,25000);Check(!q.Pending(),"text-owned L2 stays suppressed until release");axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT,0);
 axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT,20000);Drain(q);SDL_JoystickDetachVirtual(v);SDL_Event removed{};removed.type=SDL_CONTROLLERDEVICEREMOVED;removed.cdevice.which=id;portable.Handle(removed,state,q,true,false);packets=Drain(q);Check(!portable.HasController()&&packets.size()==1&&packets[0].PointerCancelled,"Android observed disconnect cancels held controller click");q.BeginPoll();portable.Frame(0,state,q,true);Drain(q);portable.Handle(Finger(SDL_FINGERDOWN,window.get(),4,.6f,.5f,9),state,q,true,false);portable.Handle(Finger(SDL_FINGERUP,window.get(),4,.6f,.5f,9),state,q,true,false);packets=Drain(q);Check(packets.size()==2&&packets[0].TouchDown&&packets[1].TouchUp,"Android touch continues after controller disconnect");
 }
 { // Portable cursor is a presentation-only texture update, including CUR inversion.
 std::unique_ptr<SDL_Surface,decltype(&SDL_FreeSurface)> s(SDL_CreateRGBSurfaceWithFormat(0,8,8,32,SDL_PIXELFORMAT_ABGR8888),SDL_FreeSurface);
 std::unique_ptr<SDL_Renderer,decltype(&SDL_DestroyRenderer)> r(SDL_CreateSoftwareRenderer(s.get()),SDL_DestroyRenderer);
 std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)> t(SDL_CreateTexture(r.get(),SDL_PIXELFORMAT_ABGR8888,SDL_TEXTUREACCESS_STREAMING,8,8),SDL_DestroyTexture);
 std::vector<Uint32> canvas(64,0xff332211u);const auto original=canvas;SDL_UpdateTexture(t.get(),nullptr,canvas.data(),8*4);
 odh::CursorImage cursor;cursor.width=cursor.height=2;cursor.hotspot_x=cursor.hotspot_y=1;cursor.pixels={{{0,0,0,255}},{{0,0,0,0}},{{0,0,0,0}},{{255,255,255,255}}};cursor.invert={0,0,1,0};
 AppInput input;input.TouchX=input.TouchY=3;Check(SdlPortableInput::UploadCursor(t.get(),canvas,8,8,input,&cursor),"cursor upload");SDL_RenderCopy(r.get(),t.get(),nullptr,nullptr);
 std::vector<Uint32> out(64);SDL_RenderReadPixels(r.get(),nullptr,SDL_PIXELFORMAT_ABGR8888,out.data(),8*4);
 Check(out[2*8+2]==0xff000000u&&out[2*8+3]==0xff332211u&&out[3*8+2]==0xffccddeeu&&out[3*8+3]==0xffffffffu,"authored cursor opacity/transparency/inversion/hotspot");Check(canvas==original,"cursor never changes engine canvas");
 Check(SdlPortableInput::UploadCursor(t.get(),canvas,8,8,input,&cursor,true),"restore previous cursor rectangle");
 input.TouchX=0;input.TouchY=0;
 Check(SdlPortableInput::UploadCursor(t.get(),canvas,8,8,input,&cursor),"draw cursor clipped at canvas edge");
 SDL_RenderCopy(r.get(),t.get(),nullptr,nullptr);
 SDL_RenderReadPixels(r.get(),nullptr,SDL_PIXELFORMAT_ABGR8888,out.data(),8*4);
 Check(out[2*8+2]==original[2*8+2]&&out[3*8+3]==original[3*8+3]&&out[0]==0xffffffffu&&canvas==original,
       "immediate pointer movement restores previous background and preserves hotspot");
 }
 {SdlPortableInput disabled(window.get(),renderer.get(),800,600,PortableInputProfile::Disabled);InputSequence q;AppInput state;Check(!disabled.Handle(Finger(SDL_FINGERDOWN,window.get(),1,.5f,.5f),state,q,true,false),"PC keeps existing event path");}
 for (const auto profile : {PortableInputProfile::Switch, PortableInputProfile::Vita, PortableInputProfile::Android}) {
    CheckVirtualControllerActions(window.get(),renderer.get(),profile);
    SdlPortableInput native(window.get(), renderer.get(), 800, 600, profile, false);
    InputSequence events;
    AppInput input;
    const simapp::Rect readingArea(200,160,400,300);
    auto finger = [&](Uint32 type, SDL_FingerID id, float x, float y, const simapp::Rect& area) {
        native.Handle(Finger(type,window.get(),id,x,y),input,events,true,false,false,area,
            [&](int px,int py){return readingArea.Contains(px,py);});
    };
    finger(SDL_FINGERDOWN,1,.5f,.5f,readingArea);
    Check(!events.Pending(),"reading body over the world defers a press until tap versus swipe is known");
    finger(SDL_FINGERMOTION,1,.5f,.43f,readingArea);
    finger(SDL_FINGERUP,1,.5f,.43f,readingArea);
    auto packets = Drain(events);
    Check(packets.size()==1 && packets[0].ReadingScroll<0 && !packets[0].TouchDown && !packets[0].TouchUp,
          "front touch swipe reads the next lines without clicking");
    finger(SDL_FINGERDOWN,2,.5f,.5f,readingArea);
    finger(SDL_FINGERUP,2,.51f,.51f,readingArea);
    packets = Drain(events);
    Check(packets.size()==2 && packets[0].TouchDown && packets[1].TouchUp && !packets[0].ReadingScroll,
          "brief touch still generates one ordered tap");
    finger(SDL_FINGERDOWN,3,.5f,.5f,readingArea);
    finger(SDL_FINGERMOTION,3,.6f,.5f,readingArea);
    finger(SDL_FINGERUP,3,.6f,.5f,readingArea);
    Check(!events.Pending(), "horizontal swipe must not masquerade as a tap");
    finger(SDL_FINGERDOWN,4,.5f,.5f,readingArea);
    finger(SDL_FINGERMOTION,4,.5f,.43f,{});
    finger(SDL_FINGERUP,4,.5f,.43f,{});
    packets = Drain(events);
    Check(packets.size()==1 && packets[0].PointerCancelled && !packets[0].ReadingScroll,
          "disappearing or changing viewport cancels an owned gesture");
    events.BeginPoll();
    finger(SDL_FINGERDOWN,5,.80f,.50f,readingArea);
    finger(SDL_FINGERUP,5,.80f,.50f,readingArea);
    packets = Drain(events);
    Check(packets.size()==2 && packets[0].TouchDown && packets[1].TouchUp,
          "touch outside the reading body uses immediate ordinary capture");
 }
 std::cout<<"PASS portable SDL geometry, ordered single-touch/cancel/focus, real virtual controller/modes/ownership/detach, Vita rear L2/R2, Android touch/controller coexistence, software cursor and PC-disabled path\n";
 return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
