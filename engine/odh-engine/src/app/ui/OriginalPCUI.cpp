#ifndef __3DS__
/* SPDX-License-Identifier: MPL-2.0 */
#include "app/ui/OriginalPCUI.h"
#include "app/ui/PortableHudDrawList.h"
#include "app/cas/SavedCASFaces.h"
#include "app/live/VisibleQueue.h"
#include "app/ui/DialogObjectPicture.h"
#include "app/ui/OriginalPresentation.h"
#include "app/front/TS1Font.h"
#include "app/front/ResGraphics.h"
#include "app/cas/CASSimPreview.h"
#include "linux_text_renderer.hpp"
#include "content/ContentManager.h"
#include "simantics/entities/VMAvatar.h"
#include "simantics/entities/VMGameObject.h"
#include "simantics/engine/VMThread.h"
#include "simantics/engine/VMQueuedAction.h"
#include "simantics/model/VMPersonDataVariable.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/chunks/BMP.h"
#include "files/formats/iff/chunks/STR.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "vitaboy/SimAvatar.h"
#include "character_ui_images.hpp"
#include "catalog_info_text.hpp"
#include "catalog_object_thumbnail.hpp"
#include "original_button_state.hpp"
#include "app/ui/RetainedControlPanel.h"
#include "app/ui/RetainedRegion.h"
#include <cctype>
#include <cstdio>
#include <cmath>
#include <set>
#include "app/ui/OriginalTextEncoding.h"
#include "linux_cas_preview.hpp"
#include "resource.hpp"
#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>
namespace simapp {
namespace {
using Avatar=FSO::SimAntics::VMAvatar;
using Entity=FSO::SimAntics::VMEntity;
using BMP=FSO::Files::Formats::IFF::Chunks::BMP;
using STR=FSO::Files::Formats::IFF::Chunks::STR;
#if defined(__vita__) || defined(__SWITCH__) || defined(__ANDROID__)
constexpr bool UseResidentHudPortraits = true;
#else
constexpr bool UseResidentHudPortraits = false;
#endif

Canvas canvas(const odh::BitmapImage& b){Canvas c(int(b.width),int(b.height));for(size_t i=0;i<c.Px.size();++i){const auto& p=b.pixels[i];c.Px[i]=RGBA(p[0],p[1],p[2],b.bit_count==32?p[3]:255);if(p[0]==255&&p[1]==0&&p[2]==255)c.Px[i]=0;}return c;}
odh::AvatarBodyStrings body_input(STR* s){
    odh::AvatarBodyStrings body;
    if(!s)return body;
    body.avatar_type=s->GetString(0);body.body=s->GetString(1);body.head=s->GetString(2);
    // BodySTR can author alternate daywear entries; source uses its first
    // segment for the immutable descriptor, not an arbitrary new outfit.
    body.body=body.body.substr(0,body.body.find(';'));
    for(size_t i=0;i<6;++i)body.hands[i]=s->GetString(int(i+17));
    return body;
}
odh::AvatarBodyStrings body_input(Avatar* a){
    return body_input(a->Object->Resource->Get<STR>(a->Object->OBJ->BodyStringID));
}
}
struct OriginalPCUI::Impl {
    std::string root,last_source;
    odh_host::OriginalControlPanelArt panel;
    native_hud::ArtCache nativePanelArt;
    int nativePanelWidth=0,nativePanelHeight=0;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    original::RetainedControlPanel panel_layer{panel};
#endif
    odh_host::OriginalQueueView queue;
    odh_host::CatalogInfoView catalog;
    odh_host::CatalogInfoScrollState catalog_scroll;
    odh_host::CatalogInfoLayout catalog_layout{};
    std::string catalog_selection;
    bool catalog_open=false;
    double catalog_opened_ms=0;
    std::uint32_t thumbnail_guid=0;
    odh_host::CatalogObjectThumbnailResult thumbnail;
    std::unique_ptr<odh_host::LinuxCasPreview> portraits;
    odh::RasterFrame surface{};
    front::TS1Font pause_font;
    bool pause_font_prepared=false;
    std::string pause_key;
    Canvas pause_label;
    odh_host::OriginalPanelState last_state{};odh_host::OriginalControlPanelLayout last_layout{};
    struct Faces {std::string source,input;odh_host::CharacterUiImages images;std::vector<Canvas> canvases;std::optional<odh::BitmapImage> generated;
        bool triedResident = false;
        native_hud::ArtCache nativePortraitArt;
        std::shared_ptr<const odh::BitmapImage> nativeFallback;
#if defined(__vita__) || defined(__SWITCH__)
        original::RetainedRegion cell;
        unsigned last_frame=4;
#endif
    };
    // A definition-only popup and a live resident may have different outfits.
    std::map<std::pair<uint32_t,bool>,Faces> characters;
    std::map<uint32_t,std::optional<odh::BitmapImage>> icons;
    struct AvatarIcon {std::vector<uint8_t> bytes;std::optional<odh::BitmapImage> image;};
    std::map<uint32_t,AvatarIcon> avatar_icons;
    explicit Impl(const std::string& r):root(r),panel(r),queue(r),catalog(r){}
    odh_host::LinuxCasPreview& preview(){
        if (!portraits) {
            odh::LiveInstallDirectory cached_directory = nullptr;
#if defined(__vita__) || defined(__SWITCH__)
            cached_directory = FSO::Files::VisitLiveInstallDirectory;
#endif
            portraits = std::make_unique<odh_host::LinuxCasPreview>(root, FSO::Content::Content::Get()->CacheDir, cached_directory);
        }
        return *portraits;
    }
    void copy_in(const Canvas& c,int y,int h){
        original::Raster(c,surface,Rect{0,y,c.Width,h});
    }
    void copy_out(Canvas& c,int y,int h){original::Copy(surface,c,Rect{0,y,c.Width,h});}
    const odh::BitmapImage* generated(const odh::AvatarBodyStrings& body){
        auto image=preview().hud_portrait(body);
        last_source=portraits->portrait_source();
        if(!image)throw odh::FormatError("original HUD portrait: "+portraits->diagnostic());
        return image;
    }
    Faces& faces(Avatar* a) { return faces(a->Object, a); }
    Faces& faces(FSO::Content::GameObject* object, Avatar* avatar = nullptr) {
        const uint32_t guid=object->GUID;
        const auto body=body_input(object->Resource->Get<STR>(object->OBJ->BodyStringID));
        std::string input="hud-cell-v2:"+object->Resource->Name;
        const bool resident = UseResidentHudPortraits && avatar && avatar->Avatar;
        const bool definitionOnly = UseResidentHudPortraits && !avatar;
        const auto key = std::make_pair(guid, definitionOnly);
        input+='\0';input+=body.avatar_type;
        for(const auto* part:{&body.body,&body.head,&body.hands[0],&body.hands[1],&body.hands[2],&body.hands[3],&body.hands[4],&body.hands[5]}){input+='\0';input+=*part;}
        auto found=characters.find(key);
        if(found!=characters.end()){
            auto& cached = found->second;
            if (cached.input == input && (!resident || cached.triedResident || !cached.images.faces.empty())) {
                last_source = cached.source;
                return cached;
            }
            characters.erase(found);
        }
        if(characters.size()>=64)characters.erase(characters.begin());
        Faces f;f.input=std::move(input);f.triedResident=resident;
        // The household bar needs only this resident's face strip. Other panels
        // request their own images when opened.
        auto* iff=object->Resource->MainIff();
        if(auto* strip=iff ? iff->Get<BMP>(2002) : nullptr){
            for(auto* chunk:iff->SilentListAll())
                if(chunk!=strip && chunk->ChunkID==2002 && chunk->ChunkType==BMP::TYPE)
                    throw odh::FormatError("duplicate character UI image resource");
            const auto& bytes=strip->GetData();
            try {
                f.images=odh_host::read_character_ui_image(2002,odh::View(bytes.data(),bytes.size()));
            } catch (const odh::FormatError&) {
                // Treat a malformed strip like a missing portrait.
            }
        }
        if (!f.images.faces.empty()) {
            for (const auto& face : f.images.faces) f.canvases.push_back(canvas(face));
            last_source = "authored BMP2002 guid="+std::to_string(guid)+" resource="+object->Resource->Name;
        } else {
            last_source.clear();
            if (resident) {
                auto portrait = cas::CASSimPreview::ResidentHUDPortrait(*avatar->Avatar, avatar->IsPet());
                if (portrait.Width) {
                    f.generated = original::Bitmap(portrait);
                    f.canvases.push_back(std::move(portrait));
                    last_source = "generated resident HUD cell guid="+std::to_string(guid);
                }
            } else if (!UseResidentHudPortraits || definitionOnly) {
                if (const auto* portrait = preview().hud_portrait(body)) {
                    f.generated = *portrait;
                    f.canvases.push_back(canvas(*portrait));
                    last_source = portraits->portrait_source();
                }
            }
            if (f.canvases.empty()) {
                if (const auto* thumb = authored_avatar_icon(object)) {
                    f.canvases.push_back(canvas(*thumb));
                    last_source = "fallback BMP2004 guid="+std::to_string(guid);
                }
            }
        }
        if (UseResidentHudPortraits && !last_source.empty())
            std::printf("[portable-portrait] %s\n", last_source.c_str());
        f.source=last_source;return characters.emplace(key,std::move(f)).first->second;
    }
    const odh::BitmapImage* authored_avatar_icon(FSO::Content::GameObject* object){
        // This small portrait has its own background and border.
        if(auto raw=object->Resource->Get<BMP>(2004)){
            const auto& bytes=raw->GetData();
            if(bytes.size()>1024*1024)return nullptr;
            auto found=avatar_icons.find(object->GUID);
            if(found!=avatar_icons.end() && found->second.bytes==bytes)
                return found->second.image?&*found->second.image:nullptr;
            if(avatar_icons.size()>=64)avatar_icons.erase(avatar_icons.begin());
            auto& entry=avatar_icons[object->GUID];entry.bytes=bytes;entry.image.reset();
            try{
                std::string data(reinterpret_cast<const char*>(bytes.data()),bytes.size());
                std::istringstream stream(data,std::ios::binary);
                odh::BitmapLimits limits;limits.width=limits.height=256;limits.pixels=65536;
                entry.image=odh::read_bmp(odh::View(stream,data.size()),limits,odh::BmpExtentPolicy::iff_container);
            }catch(const odh::FormatError&){return nullptr;}
            return &*entry.image;
        }
        return nullptr;
    }
    const odh::BitmapImage* live_avatar_portrait(Avatar* avatar){
        if(!avatar->Avatar || !avatar->Avatar->BaseSkeleton)return nullptr;
        odh_host::LiveAvatarPortraitInput input;
        input.skeleton=avatar->Avatar->BaseSkeleton->Name;
        input.head_outfit=avatar->HeadOutfit();input.body_outfit=avatar->BodyOutfit();
        const auto appearance=avatar->Avatar->Appearance.Value();
        input.skin_tone=int(appearance);
        const auto part=[&](FSO::Vitaboy::Outfit* outfit,const char* label){
            if(!outfit)return std::string{};
            const auto selected=outfit->GetAppearance(appearance);
            if(!selected.HasFileName || selected.FileName.empty())
                throw odh::FormatError("TS1 queue portrait requires a named current outfit");
            std::string name=selected.FileName;
            std::string suffix=name.size()>=4?name.substr(name.size()-4):std::string{};
            std::transform(suffix.begin(),suffix.end(),suffix.begin(),[](unsigned char c){return char(std::tolower(c));});
            if(suffix==".apr")name.resize(name.size()-4);
            if(!outfit->TS1TextureID.empty())name+=std::string(",")+label+"="+outfit->TS1TextureID;
            return name;
        };
        try{
            input.head=part(avatar->Avatar->Head.Value(),"HEAD-HEAD");
            input.body=part(avatar->Avatar->Body.Value(),"BODY");
            // Use the current handgroup's real TS1 records, not BodySTR defaults.
            // The frontal renderer selects its static idle gesture.
            auto handgroup=avatar->Avatar->Handgroup.Value();
            if(handgroup && handgroup->LiteralHandgroup){
                const auto& hands=handgroup->LiteralHandgroup->LightSkin;
                const FSO::Vitaboy::Gesture* gestures[]={&hands.LeftHand.Idle,&hands.RightHand.Idle,
                    &hands.LeftHand.Pointing,&hands.RightHand.Pointing,&hands.LeftHand.Fist,&hands.RightHand.Fist};
                for(size_t i=0;i<6;++i)if(!gestures[i]->Name.empty() && gestures[i]->Name!=".apr"){
                    auto name=gestures[i]->Name;
                    if(name.size()>=4 && name.substr(name.size()-4)==".apr")name.resize(name.size()-4);
                    input.hands[i]=name;
                    // SimAvatar uses the idle texture for every gesture.
                    const auto& texture=i%2?hands.RightHand.Idle.TexName:hands.LeftHand.Idle.TexName;
                    if(!texture.empty())input.hands[i]+=",HAND="+texture;
                }
            }
            if(input.head.empty() && input.body.empty())return nullptr;
            input.accessories.assign(avatar->BoundAppearances.begin(),avatar->BoundAppearances.end());
            std::sort(input.accessories.begin(),input.accessories.end());
            return preview().live_portrait(input);
        }catch(const odh::FormatError&){return nullptr;}
    }
    const odh::BitmapImage* icon(Entity* e){
        if(!e || !e->Object || !e->Object->Resource)return nullptr;
        const uint32_t guid=e->Object->GUID;auto found=icons.find(guid);if(found!=icons.end())return found->second?&*found->second:nullptr;
        if(icons.size()>=16)icons.erase(icons.begin());
        auto& image=icons[guid];
        auto obj=dynamic_cast<FSO::SimAntics::VMGameObject*>(e);if(!obj)return nullptr;
        auto definition=obj->MasterDefinition?obj->MasterDefinition:obj->Object->OBJ;
        const uint16_t id=definition->CatalogStringsID;
        if(auto raw=e->Object->Resource->Get<BMP>(id)){
            const auto& data=raw->GetData();std::string bytes(reinterpret_cast<const char*>(data.data()),data.size());std::istringstream stream(bytes,std::ios::binary);
            odh::BitmapLimits limits;limits.width=limits.height=256;limits.pixels=65536;
            image=odh::read_bmp(odh::View(stream,bytes.size()),limits,odh::BmpExtentPolicy::iff_container);
        }
        return image?&*image:nullptr;
    }
};
OriginalPCUI::OriginalPCUI(const std::string& root):P(new Impl(root)){}
OriginalPCUI::~OriginalPCUI()=default;
OriginalPCUI& OriginalPCUI::Get(){static std::unique_ptr<OriginalPCUI> instance;auto root=FSO::Content::Content::Get()->SimsCompleteDir;if(!instance||instance->P->root!=root)instance.reset(new OriginalPCUI(root));return *instance;}
void OriginalPCUI::DrawPanel(Canvas& c,odh_host::OriginalPanelMode mode,const odh_host::OriginalPanelState& state,native_hud::DrawList* native){
    P->last_state=state;
    P->last_layout=odh_host::original_control_panel_layout(c.Width,c.Height);
    if(mode!=odh_host::OriginalPanelMode::live){
        P->last_state.live_tabs.fill(false);
        P->last_state.inventory_enabled=false;
    }
    if(native) {
        if(P->nativePanelWidth!=c.Width || P->nativePanelHeight!=c.Height) {
            P->nativePanelArt.Reset();
            P->nativePanelWidth=c.Width;P->nativePanelHeight=c.Height;
        }
        P->nativePanelArt.Append(*native,P->panel.sprites(c.Width,c.Height,mode,state));
        return;
    }
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    // Canvas RGBA bytes match the original artwork renderer on these targets.
    odh::UiBitmapSurface target{static_cast<uint32_t>(c.Width),static_cast<uint32_t>(c.Height),
        reinterpret_cast<unsigned char*>(c.Px.data()),c.Px.size(),c.IsTransparentFrame()};
    P->panel_layer.draw(target,mode,state,&c);
#else
    P->copy_in(c,c.Height-183,183);
    P->panel.draw(P->surface,mode,state);
    P->copy_out(c,c.Height-183,183);
#endif
}
const Canvas* OriginalPCUI::Face(Avatar* a,int frame){
    if(!a||!a->Object||!a->Object->Resource)return nullptr;
    const auto& f=P->faces(a);
    return f.canvases.empty()?nullptr:&f.canvases[std::clamp(frame,0,int(f.canvases.size())-1)];
}
const Canvas* OriginalPCUI::DefinitionFace(FSO::Content::GameObject* object){
    if(!object||!object->Resource||!object->OBJ||
       object->OBJ->ObjectType!=FSO::Files::Formats::IFF::Chunks::OBJDType::Person)return nullptr;
    const auto& faces = P->faces(object).canvases;
    return faces.empty() ? nullptr : &faces.front();
}
void OriginalPCUI::DrawPortrait(Canvas& c,odh::UiBitmapRect r,bool selected,Avatar* a,native_hud::DrawList* native){
    if(!a || !a->Object || !a->Object->Resource)return;
    auto& f=P->faces(a);
    const auto* image = !f.images.faces.empty() ? &f.images.faces.front() :
        f.generated ? &*f.generated : P->authored_avatar_icon(a->Object);
    const Rect bounds{r.x,r.y,r.width,r.height};
    const auto contains=[&](const std::optional<std::array<int,2>>& p){return p&&r.contains((*p)[0],(*p)[1]);};
    const auto state=odh_host::original_button_frame(true,selected,contains(P->last_state.pointer),contains(P->last_state.press_origin));
    if(native) {
        // The fallback definition art may be evicted independently of Faces,
        // so this resident cache owns an immutable copy of that small icon.
        if(image && f.images.faces.empty() && !f.generated) {
            if(!f.nativeFallback)f.nativeFallback=std::make_shared<const odh::BitmapImage>(*image);
            image=f.nativeFallback.get();
        }
        odh_host::OriginalPanelSprites sprites;
        P->panel.append_portrait_sprites(sprites,r,state,image,true);
        f.nativePortraitArt.Append(*native,sprites);
        return;
    }
    const auto paint=[&]{
        original::Raster(c,P->surface,bounds);
        P->panel.draw_portrait_state(P->surface,r,state,image,true);
        original::Copy(P->surface,c,bounds);
    };
#if defined(__vita__) || defined(__SWITCH__)
    f.cell.draw(c,bounds,state==f.last_frame,paint);
    f.last_frame=state;
#else
    paint();
#endif
}
std::vector<odh_host::QueueTile> OriginalPCUI::QueueTiles(Avatar* a,int width,int height){
    std::vector<odh_host::QueueTile> tiles;
    if (!a || !a->Thread || width <= 0 || height <= 0) return tiles;
    VisitVisibleQueue(*a, a->Thread->Queue.size(), [&](size_t index, const auto& action, bool active, bool cancelled) {
        const int x = 32 + int(tiles.size()) * 50;
        tiles.push_back({{a->ObjectID, 1, 1, action->UID}, {x, 32, 45, 45}, index, active, cancelled});
    });
    return tiles;
}
void OriginalPCUI::DrawQueue(Canvas& c,Avatar* a){
    if(!a||!a->Thread)return;
    auto tiles=QueueTiles(a,c.Width,c.Height);
    if(tiles.empty())return;
    // The current engine marks cancellation synchronously on the selected
    // actor's action. A bare UID from another actor must never add a red X.
    for(const auto& tile:tiles){
        const Rect bounds=original::Clip(c,{tile.box.x,tile.box.y,tile.box.width,tile.box.height});
        if (!bounds.W || !bounds.H) continue;
        const auto& action=a->Thread->Queue[tile.action_index];
        auto owner=action->IconOwner();
        const odh::BitmapImage* image = nullptr;
        auto kind = odh_host::QueueIconKind::object;
        if (auto* avatar = dynamic_cast<Avatar*>(owner)) {
            kind = odh_host::QueueIconKind::avatar_portrait;
            if (avatar->Object && avatar->Object->Resource) {
                const auto& faces = P->faces(avatar);
                // The action queue and F1 use the same decoded or generated cell.
                if (!faces.images.faces.empty()) image = &faces.images.faces.front();
                else if (faces.generated) image = &*faces.generated;
                if (!image && !UseResidentHudPortraits) image = P->live_avatar_portrait(avatar);
                if (!image) {
                    kind = odh_host::QueueIconKind::avatar_thumbnail;
                    image = P->authored_avatar_icon(avatar->Object);
                }
            }
        } else {
            image = P->icon(owner);
        }
        original::Raster(c,P->surface,bounds);
        P->queue.draw_tile(P->surface,tile,image,kind);
        original::Copy(P->surface,c,bounds);
    }
}
void OriginalPCUI::DrawPauseLabel(Canvas& target,const std::string& rawCaption) {
    if(!P->pause_font_prepared){
        P->pause_font.LoadCaption(front::ResGraphics::Get().Raw("Fonts/variablesans_48.ffn"));
        P->pause_font_prepared=true;
    }
    const auto key=std::to_string(original::TextLanguage())+":"+std::to_string(target.Width)+":"+rawCaption;
    if(P->pause_key!=key){
        P->pause_key=key;
        if(P->pause_font.CanDraw(rawCaption)){
            P->pause_label=Canvas(P->pause_font.Width(rawCaption),P->pause_font.LineHeight());
            P->pause_label.Clear(0);
            P->pause_font.Draw(P->pause_label,0,0,rawCaption,RGBA(255,0,0));
            // Canvas clears/blends onto opaque black. This authored face paints
            // pure red with no shadow layer: its red channel is glyph coverage.
            // Restore that coverage before caching a transparent scene overlay.
            for(auto& pixel:P->pause_label.Px)
                pixel=RGBA(255,0,0,uint8_t(pixel));
        }else{
            // This small authored face only contains its Latin pause alphabet.
            // Preserve selected-language glyphs through the existing host shaper
            // when that face cannot represent them; do not silently drop letters.
            const auto text=original::LegacyToUTF8(rawCaption);
            const auto language=original::TextLanguage();
            const auto extent=odh_host::measure_text_overlay(text,language,64);
            odh::RasterFrame image{};image.width=std::max(1,std::min(target.Width-8,extent.width));
            image.height=std::max(1,extent.height);image.pixels.resize(size_t(image.width)*image.height,{0,0,0,0});
            odh_host::TextOverlayStyle style;style.x=style.y=style.padding=0;
            style.width=image.width;style.height=image.height;style.font_size_px=64;
            style.foreground={255,0,0,255};style.background={0,0,0,0};style.centered=true;
            odh_host::draw_text_overlay(image,text,language,style);
            P->pause_label=canvas(odh::BitmapImage{image.width,image.height,32,true,std::move(image.pixels),0});
        }
    }
    const auto& label=P->pause_label;
    // Original PT1024 caption: origin400,20; 224px advance, exact 3104px
    // opaque-red glyph mask. Position stays centered as the viewport changes.
    target.Blit(label.Px.data(),label.Width,label.Height,(target.Width-label.Width)/2,20,true);
}

bool OriginalPCUI::DrawPieHead(Canvas& canvas,Avatar* a,std::array<std::int32_t,2> center,std::array<std::int32_t,2> target){
    if (!a || !a->Object || !a->Object->Resource) return false;
    const auto* image=P->preview().pie_portrait(body_input(a),center,target);
    if (!image || image->width!=200 || image->height!=200) return false;
    original::DrawPortraitBitmap(canvas,*image,center[0]-100,center[1]-100);
    return true;
}
Canvas OriginalPCUI::PetBody(Avatar* pet, const std::string& outfit) {
    auto body = body_input(pet);
    body.body = outfit;
    auto image = P->preview().pet_body(body);
    return canvas(image);
}
bool OriginalPCUI::GenerateFaces(FSO::Content::GameObject* object,Canvas& faces){
    if(!object||!object->Resource||!object->OBJ)return false;
    auto strings=object->Resource->Get<STR>(object->OBJ->BodyStringID);
    if(!strings)return false;
    // Resolve the immutable character resource through exactly the same
    // descriptor as HUD avatars; no VM/instance or assumed adult appearance.
    return GenerateFaces(body_input(strings),faces);
}
std::vector<odh::BitmapImage> OriginalPCUI::GenerateRelationshipPortraits(FSO::Content::GameObject* object){
    if(!object||!object->Resource||!object->OBJ)return {};
    auto* strings=object->Resource->Get<STR>(object->OBJ->BodyStringID);
    if(!strings)return {};
    try {
        return P->preview().relationship_portraits(body_input(strings));
    } catch(const odh::FormatError&) {
        // A missing appearance must leave the relationship scores accessible.
        return {};
    }
}
bool OriginalPCUI::GenerateFaces(const odh::AvatarBodyStrings& body,Canvas& faces){
    const auto* raw=P->generated(body);if(!raw)return false;
    cas::ComposeSavedFaces(*raw,P->panel.find("cpanel\\people\\peopletemplate.bmp"),faces);
    return true;
}
std::string OriginalPCUI::ControlAt(int x,int y)const{
    using A=odh_host::OriginalPanelAction;
    switch(P->panel.hit(P->last_layout,x,y,P->last_state)){
        case A::pause:return "speed0";case A::rotate_camera_left:return "rotate_left";case A::rotate_camera_right:return "rotate_right";
        case A::zoom_in:return "zoom_in";case A::zoom_out:return "zoom_out";case A::walls_up:return "walls_up";case A::walls_down:return "walls_down";
        case A::level_up:return "level_up";case A::level_down:return "level_down";case A::walls_cutaway:return "walls_cut";case A::options:return "mode_options";
        case A::roof:return "roof";
        case A::live_needs:return "tab_mood";case A::live_relationships:return "tab_rel";case A::live_career:return "tab_job";case A::live_personality:return "tab_pers";case A::live_interests:return "tab_interest";case A::live_house:return "tab_house";
        case A::live_inventory:return "tab_inv";
        case A::speed_normal:return "speed1";case A::speed_fast:return "speed2";case A::speed_ultra:return "speed3";default:return {};
    }
}
bool OriginalPCUI::IsControl(const std::string& id){
    static const std::set<std::string> ids={"speed0","speed1","speed2","speed3","rotate_left","rotate_right","zoom_in","zoom_out","walls_up","walls_down","level_up","level_down","walls_cut","roof","mode_options","tab_mood","tab_rel","tab_job","tab_pers","tab_interest","tab_house","tab_inv"};
    return ids.count(id)!=0;
}
odh_host::CatalogObjectThumbnailResult OriginalPCUI::BuildCatalogThumbnail(std::uint32_t guid){
    return original::BuildCatalogObjectThumbnail(guid);
}
odh_host::CatalogObjectThumbnailResult OriginalPCUI::BuildHelpThumbnail(std::uint32_t guid){
    return original::BuildHelpObjectThumbnail(guid);
}
Canvas OriginalPCUI::BuildDialogObjectPicture(std::uint32_t guid){
    return original::BuildDialogObjectPicture(guid,true);
}
std::string OriginalPCUI::PrepareCatalogThumbnail(std::uint32_t guid){
    // Popup ownership stays local; grid requests never replace this selection.
    P->thumbnail_guid=guid;P->thumbnail={}; // Failure cannot retain an earlier selection.
    P->thumbnail=original::BuildCatalogSelectionPicture(guid);
    return P->thumbnail.status==odh_host::CatalogObjectThumbnailStatus::ready?std::string{}:P->thumbnail.detail;
}
const odh::BitmapImage* OriginalPCUI::CatalogThumbnail(std::uint32_t guid)const{
    return P->thumbnail_guid==guid&&P->thumbnail.status==odh_host::CatalogObjectThumbnailStatus::ready?&P->thumbnail.image:nullptr;
}
odh::UiBitmapRect OriginalPCUI::DrawCatalogInfo(Canvas& c,const odh_host::CatalogInfoContent& content,
        const std::string& selection,double timeMs,CatalogInfoAppearance appearance) {
    if (!P->catalog_open || timeMs < P->catalog_opened_ms) P->catalog_opened_ms=timeMs;
    if (!P->catalog_open || P->catalog_selection!=selection) P->catalog_scroll.reset();
    P->catalog_selection=selection;
    P->catalog_open=true;
    const auto language=original::TextLanguage();
    const auto measure=odh_host::catalog_info_text_measure(language);
    P->catalog_layout=P->catalog_scroll.prepare(c.Width,c.Height,content,measure);
    const auto panel=P->catalog_layout.panel;
    const Rect whole{panel.x,panel.y,panel.width,panel.height};
    const auto progress=appearance==CatalogInfoAppearance::Immediate ? 1.0
        : std::clamp((timeMs-P->catalog_opened_ms)/250.0,0.0,1.0);
    if (progress==0) return panel;

    const bool sliding=appearance==CatalogInfoAppearance::Slide && progress<1;
    if (sliding) {
        // Move the card on its own so transparent corners reveal the current
        // scene at the destination rather than dragging scenery up with it.
        P->surface.width=c.Width;
        P->surface.height=c.Height;
        P->surface.pixels.resize(c.Px.size());
        const auto area=original::Clip(c,whole);
        for (int y=area.Y;y<area.Y+area.H;++y)
            std::fill_n(P->surface.pixels.data()+size_t(y)*c.Width+area.X,area.W,
                        std::array<uint8_t,4>{});
    } else {
        original::Raster(c,P->surface,whole);
    }
    P->catalog.draw(P->surface,content,odh_host::catalog_info_text_painter(language),measure,
        &P->catalog_scroll,odh_host::catalog_info_scroll_painter(language),odh_host::catalog_info_heading_painter(language));
    if (progress>=1) {
        original::Copy(P->surface,c,whole);
        return panel;
    }

    const int offset=sliding ? whole.H-int(std::lround(whole.H*progress)) : 0;
    const int fade=sliding ? 255 : int(std::lround(255*progress));
    const auto region=original::Clip(c,{whole.X,whole.Y+offset,whole.W,whole.H-offset});
    for (int y=region.Y;y<region.Y+region.H;++y) {
        auto* dest=c.Px.data()+size_t(y)*c.Width+region.X;
        const auto* source=P->surface.pixels.data()+size_t(y-offset)*c.Width+region.X;
        for (int x=0;x<region.W;++x) {
            const auto& pixel=source[x];
            Canvas::BlendPx(dest[x],RGBA(pixel[0],pixel[1],pixel[2],(pixel[3]*fade+127)/255));
        }
    }
    return panel;
}
bool OriginalPCUI::ScrollCatalogInfo(int wheel,int x,int y){
    return P->catalog_open&&P->catalog_scroll.consume({-wheel,0},P->catalog_layout,x,y);
}
Rect OriginalPCUI::CatalogReadingArea() const {
    if (!P->catalog_open || P->catalog_layout.max_scroll <= 0) return {};
    const auto& body = P->catalog_layout.body;
    return {body.x, body.y, body.width, body.height};
}
void OriginalPCUI::ClearCatalogInfo(){P->catalog_open=false;P->catalog_selection.clear();P->catalog_scroll.reset();}
const std::string& OriginalPCUI::PortraitSource()const{return P->last_source;}
}

#endif
