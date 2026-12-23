#include "neighborhood_presentation.hpp"
#include <algorithm>
#include "original_ui_art.hpp"
#include "linux_text_renderer.hpp"
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
struct Painted { std::string text; odh_host::TextOverlayStyle style; };
std::vector<Painted> painted;
int body_height=110;
odh_host::TextOverlayExtent measure(std::string_view,std::uint8_t,int,int){return {300,body_height};}
odh_host::TextOverlayResult draw(odh::RasterFrame&,std::string_view text,std::uint8_t,odh_host::TextOverlayStyle style){
    painted.push_back({std::string(text),style});return {};
}
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}

void check_hover_surface_cache() {
    using namespace odh_host;
    PreparedNeighborhoodMap map;
    map.frame.width=800;map.frame.height=600;
    map.frame.pixels.assign(800*600,{100,100,100,255});
    map.markers={{{68,320,300},true,false}};
    odh::BitmapImage tile{};
    tile.width=tile.height=111;tile.bit_count=32;
    tile.pixels.assign(111*111,{0,0,80,128});
    OriginalUiArt art({{"Nbhd/HotspotPopupTiler.TGA",tile}});
    NeighborhoodMapPresentation view;
    view.pointer=std::array<std::int32_t,2>{320,300};
    std::string budget="Remaining: 7797";
    const auto provider=[&](std::uint16_t){return NeighborhoodHoverText{"68 Main Street","Vanilla House\n"+budget};};
    const auto render=[&]{
        painted.clear();
        return view.draw(map,&art,"Cancel",1,1,provider,{},{});
    };
    const auto render_atlas=[&]{
        auto plan=view.scene_plan(map,&art);
        require(plan.has_value(),"ordinary map should have a retained scene");
        auto toolbar=view.scene_toolbar(*plan,map,&art,"Cancel",1,1);
        NeighborhoodAtlasFrame atlas{1,std::move(*plan),std::move(toolbar),{}};
        require(view.scene_popup(atlas,map,&art,1,provider,{},{}),"popup below toolbar can be cropped");
        auto frame=atlas.scene.raster_region({0,0,800,600});
        std::copy(atlas.toolbar.pixels.begin(),atlas.toolbar.pixels.end(),frame.pixels.begin());
        require(atlas.popup.has_value(),"hover produced no atlas popup");
        const auto& popup=*atlas.popup;
        for(int row=0;row<popup.box.height;++row)
            std::copy_n(popup.frame.pixels.data()+std::size_t(row)*popup.box.width,popup.box.width,
                frame.pixels.data()+std::size_t(popup.box.y+row)*frame.width+popup.box.x);
        return frame;
    };
    const auto drew_address=[]{
        return std::any_of(painted.begin(),painted.end(),[](const auto& entry){return entry.text=="68 Main Street";});
    };
    const auto reference=render();
    view.use_hover_surface=true;
    require(render().pixels==reference.pixels&&drew_address(),"first cached popup must match the legacy draw");
    require(render().pixels==reference.pixels&&!drew_address(),"unchanged popup should reuse its exact pixels");
    require(render_atlas().pixels==reference.pixels,"vacant atlas popup must preserve the complete CPU image");
    const auto sample=std::size_t(200)*800+400;
    map.frame.pixels[sample]={200,19,77,255};
    auto changed=render();
    require(drew_address()&&changed.pixels[sample]!=reference.pixels[sample],"changed backdrop must invalidate cached pixels");
    view.use_hover_surface=false;
    require(render().pixels==changed.pixels,"changed backdrop must still match the full draw");
    view.use_hover_surface=true;
    view.hover_cache.clear();
    budget="Remaining: 6797";
    render();
    require(drew_address(),"new hover metadata must repaint the popup");
    odh::FamilyEntry family{};
    family.family.house_number=68;
    family.display_name="Residents";
    map.effective_families.push_back(family);
    map.markers[0].occupied=true;
    view.hover_cache.clear();
    view.use_hover_surface=false;
    const auto occupied=render();
    view.use_hover_surface=true;
    require(render().pixels==occupied.pixels&&drew_address(),"occupied popup must match the full draw");
    require(render().pixels==occupied.pixels&&!drew_address(),"occupied popup must reuse unchanged pixels");
    require(render_atlas().pixels==occupied.pixels,"occupied atlas popup must preserve the complete CPU image");
}
void check_toolbar_surface_cache() {
    using namespace odh_host;
    PreparedNeighborhoodMap map;
    map.frame.width=800;map.frame.height=600;
    map.frame.pixels.assign(800*600,{100,100,100,255});
    odh::BitmapImage banner{};
    banner.width=800;banner.height=52;banner.bit_count=24;
    banner.pixels.assign(800*52,{12,30,70,255});
    banner.pixels[799]={255,0,255,255};
    OriginalUiArt art({{"NghUI/banner_neighborhood.bmp",banner}});
    NeighborhoodMapPresentation view;
    unsigned neighborhood=1;
    const auto render=[&]{
        painted.clear();
        return view.draw(map,&art,"Cancel",1,neighborhood,{}, {}, {});
    };
    const auto reference=render();
    view.use_toolbar_surface=true;
    require(render().pixels==reference.pixels&&!painted.empty(),"first retained toolbar matches the unretained toolbar");
    require(render().pixels==reference.pixels&&painted.empty(),"unchanged toolbar retains its painted text and pixels");
    // Disabled state and header backdrop must invalidate independently.
    view.allow_create_family=false;
    auto disabled=render();
    require(!painted.empty()&&disabled.pixels!=reference.pixels,"disabled control invalidates retained controls");
    require(render().pixels==disabled.pixels&&painted.empty(),"disabled toolbar can be retained");
    map.frame.pixels[799]={220,31,77,255};
    auto changed=render();
    require(changed.pixels[799]==map.frame.pixels[799],"transparent banner retains new backdrop");
    neighborhood=2;
    render();
    require(!painted.empty(),"neighborhood caption change invalidates toolbar");
    view.use_toolbar_surface=false;
    require(render().pixels==changed.pixels,"retained toolbar remains pixel-identical after invalidation");
}
void check_prepared_map_hits() {
    using namespace odh_host;
    PreparedNeighborhoodMap map;
    map.marker_scale = 2;
    map.markers = {{{1,100,100},true,false}, {{2,100,100},true,false},
                   {{3,100,100},false,false}, {{4,0,200},true,false}};
    odh::BitmapImage pixel{};
    pixel.width = pixel.height = 1;
    pixel.bit_count = 24;
    pixel.pixels = {{255,255,255,255}};
    map.houses.push_back({1,{80,80,1,1},{},{80,80,21,21},pixel,{}});
    odh::BitmapImage background{};
    background.width = 800;
    background.height = 600;
    background.bit_count = 24;
    background.pixels.resize(800 * 600);
    prepare_neighborhood_presentation(map,background);

    require(pick_map_lot(map,100,100)==2,"higher installed marker must win in a mixed map");
    require(pick_map_lot(map,80,80)==1,"artwork hotspot must remain accessible beyond the marker");
    require(pick_map_lot(map,12,200)==4&&!pick_map_lot(map,13,200),"fallback must keep the inclusive radius");
    require(!pick_map_lot(map,-1,200),"selection must reject coordinates outside the map");
    map.markers[1].file_exists = false;
    require(pick_map_lot(map,100,100)==1,"prepared hits observe removal without rebuilding the artwork");
    map.markers[2].file_exists = true;
    require(pick_map_lot(map,100,100)==3,"prepared hits observe installation without rebuilding the artwork");
    map.markers[2].file_exists = false;
    prepare_neighborhood_presentation(map,background);
    require(pick_map_lot(map,100,100)==1,"repreparing the map must discard obsolete targets");
    map.houses.clear();
    prepare_neighborhood_presentation(map,background);
    require(!pick_map_lot(map,100,100),"artwork-free map must retain missing-marker occlusion");
}
}
int main(){
    using namespace odh_host;
    const auto previous=set_text_overlay_backend({measure,draw,nullptr});
    try {
        check_prepared_map_hits();
        check_hover_surface_cache();
        check_toolbar_surface_cache();
        PreparedNeighborhoodMap map;map.frame.width=800;map.frame.height=600;
        map.frame.pixels.assign(800*600,{100,100,100,255});
        map.frame.depth.assign(800*600,std::numeric_limits<float>::infinity());
        map.markers={{{68,320,300},true,false}};
        odh::BitmapImage tile{};tile.width=tile.height=111;tile.bit_count=32;
        tile.pixels.assign(111*111,{0,0,80,128});
        OriginalUiArt art({{"Nbhd/HotspotPopupTiler.TGA",tile}});
        NeighborhoodMapPresentation view;view.pointer=std::array<std::int32_t,2>{320,300};
        unsigned reads=0;std::string budget="Remaining: 7797";
        const auto provider=[&](std::uint16_t house){++reads;require(house==68,"wrong vacant lot requested");
            return NeighborhoodHoverText{"68 Main Street","Vanilla House\nCost: 12203\n"+budget};};
        const auto render=[&]{painted.clear();return view.draw(map,&art,"Cancel",1,1,provider,{},{},{});};
        auto frame=render();
        require(reads==1,"vacant rollover must request its metadata without a resident family");
        require(painted.size()>=2&&painted[0].text=="68 Main Street"&&painted[1].text.find("12203")!=std::string::npos&&
            painted[1].text.find("7797")!=std::string::npos,"vacant address, cost and remaining funds must reach the painter");
        const auto body=painted[1].style;
        require(body.wrap_lines&&body.height>=body_height&&body.x>=0&&body.y>=52&&
            body.x+body.width<=800&&body.y+body.height<=600,"vacant cost explanation must fit its measured viewport");
        const auto pixel=frame.pixels[std::size_t(200)*800+400];
        require(pixel[0]>=49&&pixel[0]<=51&&pixel[2]>=89&&pixel[2]<=91,
            "original popup alpha must blend with the map rather than paint an opaque plate");
        render();require(reads==1,"unchanged hover must reuse metadata");
        budget="Remaining: 6797";view.hover_cache.clear();render();
        require(reads==2&&painted[1].text.find("6797")!=std::string::npos,"context invalidation must replace the affordability explanation");
        body_height=360;view.hover_cache.clear();render();
        require(painted[1].style.height>=body_height,"long localized price explanations must expand the vacant popup");
        map.markers[0].occupied=true;odh::FamilyEntry family{};family.family.house_number=68;
        family.display_name="Residents";map.effective_families.push_back(family);view.hover_cache.clear();body_height=110;render();
        require(painted[1].style.width==178&&painted[1].style.height==68,
            "occupied families must retain the existing portrait-bubble text viewport");
        map.tutorial_houses = {68};
        view.pointer.reset();
        view.show_tutorial_guide = true;
        const auto guide_pixel = std::size_t(272) * 800 + 320;
        const auto guide = render();
        require(guide.pixels[guide_pixel][0] > 200 && guide.pixels[guide_pixel][1] < 80,
                "tutorial lot needs a visible guide before hovering");
        view.show_tutorial_guide = false;
        require(render().pixels[guide_pixel] == map.frame.pixels[guide_pixel],
                "dismissed guide must leave the map pixel alone");
        // A supplied three-frame strip takes precedence over the generic fallback.
        odh::BitmapImage strip{};strip.width=150;strip.height=50;strip.bit_count=24;
        strip.pixels.assign(150*50,{255,0,255,255});
        const std::array<std::array<uint8_t,4>,3> colors{{{12,34,56,255},{78,90,12,255},{34,56,78,255}}};
        for (unsigned index=0;index<colors.size();++index)
            strip.pixels[20*150+index*50+25]=colors[index];
        OriginalUiArt supplied({{"cpanel/TutHigh.bmp",strip}});
        const auto render_strip=[&]{return view.draw(map,&supplied,"Cancel",1,1,provider,{},{},{});};
        const auto strip_pixel=std::size_t(276)*800+320;
        view.show_tutorial_guide = true;
        view.time_ms=0;
        require(render_strip().pixels[strip_pixel]==colors[0],"tutorial must load frame zero from the supplied strip");
        require(render_strip().pixels[guide_pixel]==map.frame.pixels[guide_pixel],"source key must preserve map and suppress fallback");
        for (const auto index : {1,2,1,0}) {
            view.advance(map,170);
            require(render_strip().pixels[strip_pixel]==colors[std::size_t(index)],"tutorial strip must animate in ping-pong order");
        }
        view.show_tutorial_guide=false;
        require(render_strip().pixels[strip_pixel]==map.frame.pixels[strip_pixel],"dismissed guide must hide supplied art");
        view.show_tutorial_guide = true;
        map.markers[0].file_exists = false;
        require(render_strip().pixels[strip_pixel]==map.frame.pixels[strip_pixel],"missing lot must hide supplied art");
        require(render().pixels[guide_pixel] == map.frame.pixels[guide_pixel],
                "guide must not point to a missing lot");
        view.pointer = std::array<std::int32_t,2>{320,300};
        map.markers[0].file_exists=false;view.hover_cache.clear();const auto before=reads;render();
        require(reads==before,"missing lot must not request rollover metadata");
        set_text_overlay_backend(previous);std::cout<<"vacant/occupied neighborhood hover contract passed\n";return 0;
    }catch(const std::exception& error){set_text_overlay_backend(previous);std::cerr<<error.what()<<'\n';return 1;}
}
