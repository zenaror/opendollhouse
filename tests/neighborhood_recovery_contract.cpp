// SPDX-License-Identifier: MPL-2.0
#include "neighborhood_presentation.hpp"
#include <stdexcept>
#include <cmath>
#include <iostream>
void require(bool b,const char* m){if(!b)throw std::runtime_error(m);}
// Compare the sparse renderer with the original keyed bitmap operation on
// transparent gaps, clipped runs, and both opaque and blended animation steps.
static void check_overlay() {
    odh::BitmapImage image{11,7,24,true,{},0};
    for(unsigned i=0;i<77;++i)
        image.pixels.push_back(i%7<2 ? std::array<std::uint8_t,4>{255,0,255,255}
            : std::array<std::uint8_t,4>{std::uint8_t(i),97,120,255});
    const odh_host::NeighborhoodOverlay overlay(image);
    const auto unpacked=overlay.unpacked();
    require(unpacked.bit_count==32&&unpacked.pixels.size()==image.pixels.size(),"atlas image retains extent and alpha");
    for(int x : {-15,-3,0,4,12}) for(int y : {-2,0,4}) for(float opacity : {0.f,.27f,.5f,1.f}){
        odh::RasterFrame actual{};actual.width=12;actual.height=8;
        actual.pixels.assign(96,{80,81,83,91});
        auto expected=actual;
        auto source=image;
        if(opacity<1.f){
            source.bit_count=32;
            for(auto& pixel:source.pixels)pixel[3]=std::uint8_t(std::lround(opacity*255));
        }
        odh::blit_color_keyed_bitmap(expected,source,x,y,{255,0,255});
        overlay.draw(actual,x,y,opacity);
        require(actual.pixels==expected.pixels,"clipped overlay or fade changed pixels");
        auto atlas=unpacked;
        for(auto& pixel:atlas.pixels)pixel[3]=std::uint8_t((unsigned(pixel[3])*unsigned(std::lround(opacity*255))+127)/255);
        odh::RasterFrame uploaded{};uploaded.width=12;uploaded.height=8;uploaded.pixels.assign(96,{80,81,83,91});
        odh::blit_color_keyed_bitmap(uploaded,atlas,x,y,{255,0,255});
        require(uploaded.pixels==expected.pixels,"expanded atlas sprite changed overlay colors");
    }
}
static void check_nessie() {
    using namespace odh_host;
    PreparedNeighborhoodMap map;
    map.frame.width=800;
    map.frame.height=600;
    map.frame.pixels.assign(800*600,{44,60,100,255});
    map.background=map.frame.pixels;
    for (std::uint8_t i=1;i<=3;++i)
        map.nessie_frames.emplace_back(odh::BitmapImage{2,1,24,true,{{255,0,255,255},{i,120,30,255}},0});
    NeighborhoodMapPresentation view;
    view.time_ms=150000;
    for (unsigned mode : {1,5,7}) {
        map.mode=map.visual_mode=mode;
        const auto plan=view.scene_plan(map,nullptr);
        require(plan && plan->sprites.empty(),"Nessie appeared on an unrelated map");
    }
    struct Route { unsigned mode,visual; int startX,startY,endX,endY; };
    for (const auto& route : {Route{1,4,118,519,60,548}, Route{4,4,118,519,60,548},
                              Route{2,2,531,438,345,531}, Route{3,3,200,530,168,546}}) {
        map.mode=route.mode;
        map.visual_mode=route.visual;
        const int steps=route.endY-route.startY;
        for (int tick : {-1,0,1,2,3,steps+2,steps+3,steps+4,steps+5}) {
            view.time_ms=150000+250*tick;
            const auto plan=view.scene_plan(map,nullptr);
            const bool visible=tick>=0 && tick<steps+5;
            require(plan && plan->sprites.size()==std::size_t(visible),"incorrect Nessie phase");
            if (!visible) continue;
            const int moves=std::clamp(tick-2,0,steps);
            const int x=route.startX-2*moves,y=route.startY+moves;
            const auto& sprite=plan->sprites.front();
            require(sprite.box.x==x && sprite.box.y==y,"incorrect Nessie position");
            if(moves==steps)require(x==route.endX && y==route.endY,"incorrect Nessie endpoint");
            const auto image=sprite.overlay->unpacked();
            require(image.pixels[0][3]==0,"Nessie background became opaque in the atlas");
            const auto frame=view.draw(map,nullptr,"Cancel",1,1,{},{},{});
            const auto region=plan->raster_region({x,y,2,1});
            require(region.pixels[0]==map.frame.pixels[y*800+x] && region.pixels[1]==frame.pixels[y*800+x+1],
                    "Nessie crop and map disagree");
            require(region.pixels[1][0]==std::min({tick+1,3,steps+5-tick}),"incorrect Nessie sprite");
        }
    }
}
int main(){
 check_nessie();
 check_overlay();
 using namespace odh_host;
 odh::FamilyEntry a{},b{};a.family.member_guids={42};b.family.member_guids={42};
 FamilyPickerPresentation p;p.choices={&a,&b};p.can_move=[](const auto&){return true;};p.can_archive=[](const auto&){return true;};
 odh::BitmapImage red{25,25,24,true,{},0},green{25,25,24,true,{},0};red.pixels.assign(625,{200,0,0,255});green.pixels.assign(625,{0,200,0,255});
 int reads=0;p.scoped_portraits=[&](const auto& f,uint32_t guid){require(guid==42,"GUID changed");++reads;return &f==&a?&red:&green;};
 auto f=p.draw(nullptr,1,"Select a family","Move In","Delete","Cancel","No family","Create a family",{});
 require(reads==2,"one lookup per member");require(f.pixels[106*800+170][0]==200,"first source portrait lost");require(f.pixels[174*800+170][1]==200,"second source portrait reused first GUID");
 require(f.pixels[98*800+156][0]!=200,"export thumbnail stretched into a 35x41 face");
 PreparedNeighborhoodMap map;map.mode=7;map.frame.width=800;map.frame.height=600;
 map.frame.pixels.assign(800*600,{10,10,10,255});map.background=map.frame.pixels;
 map.markers={{{68,320,300},true,false}};
 odh::BitmapImage closed{1,1,24,true,{{200,0,0,255}},0},open{1,1,24,true,{{0,200,0,255}},0};
 map.houses.push_back(prepare_house_presentation(68,{68,320,300},{300,280,40,40},{300,280,40,40},closed,open));
 odh::BitmapImage foreground{800,600,24,true,{},0};foreground.pixels.assign(800*600,{255,0,255,255});foreground.pixels[300*800+315]={0,0,200,255};map.foreground.push_back(foreground);
 // Exercise the production hit preparation on the recovery/transition path.
 odh::BitmapImage background{800,600,24,true,map.background,0};
 prepare_neighborhood_presentation(map,background);
 require(map.lot_hits && map.lot_hits->size()==1,"recovery fixture did not prepare the hit area");
 NeighborhoodMapPresentation view;view.pointer=std::array<int32_t,2>{320,300};view.can_manage=true;
 const auto render=[&]{
     view.use_house_region=false;
     auto original=view.draw(map,nullptr,"Cancel",1,1,{}, {}, {});
     view.use_house_region=true;
     auto region=view.draw(map,nullptr,"Cancel",1,1,{}, {}, {});
     require(original.pixels==region.pixels,"retained house region changed map pixels");
     auto plan=view.scene_plan(map,nullptr);
     require(plan.has_value(),"ordinary map should permit a retained scene plan");
     auto scene=plan->raster_region({0,52,800,548});
     require(std::equal(scene.pixels.begin(),scene.pixels.end(),original.pixels.begin()+52*800),
         "retained scene plan changed world art below toolbar");
     const auto crop=plan->raster_region({309,289,25,23});
     for(unsigned y=0;y<crop.height;++y)
         require(std::equal(crop.pixels.begin()+y*crop.width,crop.pixels.begin()+(y+1)*crop.width,
             original.pixels.begin()+(289+y)*800+309),"scene crop changed clipped house layers");
     return region;
 };
 view.advance(map,0);auto before=render();require(before.pixels[300*800+320][0]==200,"closed roof missing before elapsed time");
 view.advance(map,150);auto middle=render();require(middle.pixels[300*800+320][0]>50&&middle.pixels[300*800+320][1]>50,"roof changed abruptly instead of fading");
 require(middle.pixels[300*800+315][2]==200,"foreground lost above fading roof");
 view.advance(map,150);auto after=render();require(after.pixels[300*800+320][1]==200,"open roof missing after 300 ms");
 view.pointer.reset();view.advance(map,150);auto returning=render();require(returning.pixels[300*800+320][0]>50&&returning.pixels[300*800+320][1]>50,"mouse-out did not fade roof back");
 view.pointer=std::array<int32_t,2>{320,300};
 view.advance(map,0);require(view.roofs.at(68).value==0.5f,"reversing the fade changed the current opacity");
 view.advance(map,150);require(view.roofs.at(68).value==0.75f,"reversal must interpolate from the current opacity");
 view.advance(map,150);require(view.roofs.at(68).value==1.0f,"reversal must finish in 300 ms");
 view.pointer.reset();view.advance(map,300);require(render().pixels[300*800+320][0]==200,"closed roof not restored after 300 ms");
 require(view.target_at(map,350,25)==1&&view.target_at(map,400,25)==10,"destination header controls use wrong targets");
 require(!view.target_at(map,450,25),"empty Magic Town inbox exposed import");
 view.allow_family_import=true;
 require(view.target_at(map,450,25)==13,"Magic Town archive did not enable import");
 view.managing=true;
 require(!view.target_at(map,450,25),"bulldoze mode exposed Magic Town import");
 view.managing=false;
 require(view.target_at(map,374,25)==1&&view.target_at(map,375,25)==10,"adjacent destination hitboxes overlap");
 view.picking_destination=true;
 require(!view.target_at(map,626,25),"travel picker exposed the editor exit button");
 require(!view.target_at(map,350,25)&&!view.target_at(map,400,25)&&!view.target_at(map,450,25)&&!view.target_at(map,30,25),
     "travel picker exposed controls from the lot editor or credits");
 require(view.target_at(map,320,300)==168,"travel picker lost its lot hit area");
 view.picking_destination=false;
 map.mode=2;require(!view.target_at(map,225,25),"Downtown gained a residential family control");
 require(!view.target_at(map,450,25),"Magic Town archive enabled Downtown import");
 view.allow_family_import=false;
 view.allow_lot_import=true;
 for (const unsigned mode : {2,3,5,7}) {
     map.mode=mode;
     require(view.target_at(map,450,25)==13,"regional lot archive did not enable its import control");
 }
 view.picking_destination=true;
 require(!view.target_at(map,450,25),"travel picker accepted an editor lot archive");
 view.picking_destination=false;
 NeighborhoodMapAnimation animation;animation.frames={closed,open,odh::BitmapImage{1,1,24,true,{{0,0,200,255}},0}};animation.x=50;animation.y=100;
 map.animations={animation};view.time_ms=125;auto wave=render();require(wave.pixels[100*800+50][0]>50&&wave.pixels[100*800+50][1]>50,"authored map animation did not interpolate");
 view.time_ms=750;require(render().pixels[100*800+50][1]==200,"pulsating animation did not reverse at the endpoint");
 map.animations[0].pulsates=false;require(render().pixels[100*800+50][0]==200,"looping animation did not wrap");
 std::cout<<"portrait identity, native thumbnail, roof timing, foreground, map-animation and destination-header contracts passed\n";
}
