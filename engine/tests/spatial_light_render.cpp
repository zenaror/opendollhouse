// SPDX-License-Identifier: MPL-2.0
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#define private public
#include "world/World2D.h"
#include "world/utils/_2DWorldBatch.h"
#include "world/utils/WorldCamera.h"
#undef private
#include "world/PortableScene.h"
#include "world/utils/PortableRasterRows.h"
using namespace FSO::LotView;
using namespace FSO::LotView::Utils;
using namespace FSO::Common::TS1;
static void Check(bool value,const char* reason){if(!value)throw std::runtime_error(reason);}
static uint8_t Byte(size_t offset){return uint8_t((offset*13+offset/251)%239);}
static void Loader(){
    TS1LightMap m;std::string error;
    const size_t floorOffsets[]{1744256,1769344,1869696};
    for(int z=1;z<=3;++z){
        std::vector<std::pair<size_t,size_t>> reads;
        Check(m.Load(z,TS1LightMap::FileBytes,[&](size_t off,size_t n,auto& out){
            Check(off+n<=TS1LightMap::FileBytes,"payload outside source");reads.push_back({off,n});
            out.resize(n);for(size_t i=0;i<n;++i)out[i]=Byte(off+i);return true;
        },error),"load selected zoom");
        const size_t expectedResident[]{96128,384512,1538048};
        Check(m.ResidentBytes()==expectedResident[z-1]&&reads.size()==3,"bounded selected-zoom residency");
        const int w=16<<(z-1),h=(58<<(z-1))+(8<<z),fw=224<<(z-1);
        const int radii[]{4,4,3,2};
        for(int family=0;family<2;++family){
            size_t base=252416;
            for(int f=0;f<=family;++f)for(int zoom=1;zoom<=3;++zoom){
                if(f==family&&zoom==z)goto found;
                base+=size_t(30)*(16<<(zoom-1))*((58<<(zoom-1))+(8<<zoom));
            }
            found:;
            size_t record=0;
            for(int d=0;d<4;++d)for(int lateral=-radii[d];lateral<=radii[d];++lateral,++record){
                const auto view=family==0?m.WallMask(1,-d,-lateral):m.WallMask(2,lateral,-d);
                Check(view.Data&&view.Width==w&&view.Height==h,"authored wall selector");
                uint8_t value=0;Check(view.Read(w-1,h-1,value),"wall final sample");
                Check(value==Byte(base+(record+1)*size_t(w)*h-1),"wall source offset");
            }
        }
        Check(!m.WallMask(1,1,0).Data&&!m.WallMask(2,0,1).Data&&!m.WallMask(10,0,0).Data&&
              !m.WallMask(1,std::numeric_limits<int>::min(),0).Data,"wall admission/bounds");
        for(int rotation=0;rotation<4;++rotation)for(int x=-3;x<=3;++x)for(int y=-3;y<=3;++y){
            int dx=x,dy=y;m.RotatePair(dx,dy,rotation);const int rx[]{x,-y,-x,y},ry[]{y,x,-y,-x};
            Check(dx==rx[rotation]&&dy==ry[rotation],"camera pair rotation");
            uint8_t value=0;Check(m.FloorSample(dx,dy,0,0,value),"floor projected sample");
            const int step=32<<(z-1);size_t index=size_t((6+dx+dy)*(step/4))*fw+(6+dx-dy)*(step/2);
            Check(value==Byte(floorOffsets[z-1]+index),"floor authored projected origin");
        }
        uint8_t byte=0;Check(!m.FloorSample(4,0,0,0,byte),"floor consumer radius differs from producer");
        const auto gen=m.Generation();const auto before=m.FloorMask().Data;
        Check(!m.Load(z,TS1LightMap::FileBytes,[](size_t,size_t,auto&){return false;},error),"read failure");
        Check(m.Generation()==gen&&m.FloorMask().Data==before,"failed transaction preserved old publication");
    }
    m.Reset();Check(!m.Ready()&&m.ResidentBytes()==0,"reset releases masks");
}
static void Fragments(){
    TS1LightMap masks;std::string error;
    Check(masks.Load(1,TS1LightMap::FileBytes,[](size_t,size_t n,auto& out){out.assign(n,8);return true;},error),"constant authored fixture");
    VisualLighting light;light.Enabled=true;light.Width=light.Height=1;light.Tones={16};light.Intensities={128};
    light.SpatialMaps.assign(1,std::vector<SpatialCell>(1));
    light.SpatialMaps[0][0].Slots[0]={0,0};light.SpatialMaps[0][0].Slots[1]={0,0};
    std::vector<st::Color> pixels(8,st::Color(200,120,80));Texture2D tex;tex.Width=4;tex.Height=2;tex.Data=pixels.data();
    std::vector<st::Color> ambient(65536,st::Color::White());
    _2DWorldBatch batch;batch.VisualLight=&light;batch.SpatialMasks=&masks;batch.SpatialEnabled=true;batch.AmbientLight=ambient.data();
    _2DSprite sprite;sprite.Pixel=&tex;sprite.SrcRect={0,0,4,2};sprite.AbsoluteDestRect={0,0,4,2};
    sprite.SpatialSurface=1;sprite.SpatialFrameExact=true;sprite.SpatialFrameScreen={0,0};sprite.SpatialStory=1;
    sprite.VisualSample=VisualLighting::FirstKey;
    WorldCamera camera;
    auto paint=[&](Framebuffer& target) {
        batch.Target = &target;
        batch.Begin(&camera);
        // This fixture supplies a resolved light sample and projected origin.
        batch.Sprites[int(sprite.RenderMode)].push_back(&sprite);
        batch.End();
    };
    auto draw=[&](bool cached){Framebuffer f(4,2);f.Clear(cached?0:0xff203040u);if(cached)f.EnableRoom(true);
        paint(f);return f;};
    PortableSceneCollector scene;
    Framebuffer portableTarget(4,2);
    auto capture = [&]() {
        scene.Begin(4,2);
        batch.Target = &portableTarget;
        batch.PortableCapture = &scene;
        batch.Begin(&camera);
        batch.Sprites[int(sprite.RenderMode)].push_back(&sprite);
        batch.End();
        batch.PortableCapture = nullptr;
        scene.Finish();
        const auto frame = scene.Latest();
        Check(frame && frame->Sprites.size() == 1, "one portable surface");
        return frame->Images.at(frame->Sprites.front().ImageIndex);
    };
    const auto first = capture();
    Check(first->rgba == draw(false).Color, "portable and desktop use the same spatial light");
    light.Intensities[0] = 135;
    const auto brighter = capture();
    Check(brighter->rgba == draw(false).Color && brighter != first,
          "a changed intensity within one ambient tone must not reuse the old sprite");
    light.SpatialMaps[0][0].Slots[1] = {};
    Check(capture()->rgba == draw(false).Color, "a single lamp must not reuse a two-lamp image");
    light.SpatialMaps[0][0].Slots[1] = {0,0};
    light.Intensities[0] = 128;
    Check(capture() == first, "unchanged surface lighting reuses the immutable sprite");
    for(int alpha:{255,128})for(int q:{128,135,255}){
        for(auto& p:pixels)p.A=uint8_t(alpha);light.Intensities[0]=uint8_t(q);light.Tones[0]=uint8_t(q>>3);
        auto direct=draw(false),layer=draw(true);Framebuffer joined(4,2);joined.Clear(0xff203040u);
        World2D world;world.AmbientLight=ambient.data();world.VisualLight=&light;world.MergeLayer(layer,joined,{0,0,4,2});
        if(alpha==255)Check(direct.Color==joined.Color,"opaque spatial source transformed once before cache merge");
        else {
            // Partial cache coverage is deliberately reconstructed from source
            // fragments by World2D's existing replay; a raw MergeLayer has an
            // intermediate integer rounding and is not the final image.
            Check(layer.IsTransparentTile(0),"partial spatial cache requests fragment replay");
            Framebuffer replay(4,2);replay.Clear(0xff203040u);replay.ResolvePrelit=true;
            paint(replay);
            Check(direct.Color==replay.Color,"partial spatial source replay");
        }
        const auto lit=PresentVisual565(pixels[0],uint8_t(std::min(q+16,255)>>3));
        if(alpha==255)Check(direct.Color[0]==lit.PackedValue(),"two source masks added before quantization/saturation");
        Check(layer.HasSpatialSurface&&batch.SpatialInvalidCoordinates==0,"potential spatial dependency and valid sample");
    }
    for(auto& p:pixels)p.A=255;light.Intensities[0]=255;light.Tones[0]=32;
    auto bypass=draw(false);Check(bypass.Color[0]==PresentVisual565(pixels[0],32).PackedValue(),"base palette is not saturated LUT");
    light.Tones[0]=31;auto saturated=draw(false);Check(saturated.Color!=bypass.Color,"same q, different bypass state");
    batch.SpatialEnabled=false;auto off=draw(true);Check(off.HasSpatialSurface,"F5 off keeps potential dependency");
    batch.SpatialEnabled=true;light.SpatialMaps[0][0]=SpatialCell{};auto empty=draw(true);Check(empty.HasSpatialSurface,"zero sources keeps potential dependency");
    light.SpatialMaps[0][0].Slots[0]={0,0};sprite.AbsoluteDestRect={-2,-1,4,2};sprite.SpatialFrameScreen={-2,-1};
    auto clipped=draw(false);Check(clipped.Color[0]==saturated.Color[0]&&batch.SpatialInvalidCoordinates==0,"viewport clip retains full-frame sample origin");
    // Two separate projected samples, with only the first changing intensity.
    sprite.AbsoluteDestRect={0,0,4,2};sprite.SpatialFrameScreen={0,0};
    auto second=sprite;second.VisualSample=VisualLighting::FirstKey+1;
    second.AbsoluteDestRect={4,0,4,2};second.SpatialFrameScreen={4,0};
    light.Tones={32,16};light.Intensities={255,128};
    auto paintBoth=[&](Framebuffer& target){
        batch.Target=&target;batch.Begin(&camera);
        batch.Sprites[int(sprite.RenderMode)].push_back(&sprite);
        batch.Sprites[int(second.RenderMode)].push_back(&second);batch.End();
    };
    Framebuffer partial(8,2);partial.EnableRoom(true);partial.Clear(0);
    partial.BeginSpatialDependencies(true);paintBoth(partial);partial.CaptureSpatialDependencies=false;
    Check(partial.SpatialDependenciesValid&&partial.SpatialDependencies.size()==2,"complete spatial dependency capture");
    const auto oldTones=light.Tones,oldIntensities=light.Intensities;
    light.Tones[0]=31;light.Intensities[0]=248;
    auto changed=World2D::ChangedSpatialBounds(partial,oldTones,oldIntensities,light);
    Check(changed&&changed->X==0&&changed->Y==0&&changed->Width==4&&changed->Height==2,"one light sample invalidates only its projected bounds");
    partial.ClearRect(0,0,4,2,0);partial.SetClip(0,0,4,2);
    partial.BeginSpatialDependencies(false,true);paintBoth(partial);partial.ResetClip();
    Framebuffer complete(8,2);complete.EnableRoom(true);complete.Clear(0);paintBoth(complete);
    Check(partial.Color==complete.Color&&partial.Depth==complete.Depth&&partial.Room==complete.Room,
        "retained spatial update must match full source repaint in color, depth and light keys");
    auto unchanged=World2D::ChangedSpatialBounds(partial,light.Tones,light.Intensities,light);
    Check(unchanged&&unchanged->Width==0,"unchanged spatial samples need no raster work");
    partial.BeginSpatialDependencies(false);
    Check(!World2D::ChangedSpatialBounds(partial,oldTones,oldIntensities,light),"incomplete geometry snapshot must fall back to full repaint");
    std::cout<<"fragment/cache/clip checks passed; samples="<<batch.SpatialSamples<<'\n';
}
static void IndexedSurfaces() {
    Check(!PortableSceneCollector::ShadeIndexedSurfaces,"indexed shading must be opt-in");
    const auto previous=PortableSceneCollector::PrecomputeTexelAxes;
    PortableSceneCollector::PrecomputeTexelAxes=true;
    std::array<st::Color,256> palette{};
    palette[255]=st::Color(240,130,78,0);
    palette[1]=st::Color(8,13,127,200);
    const uint8_t pixels[]={255,1,0,255,1,255,0,1};
    const uint8_t alpha[]={1,2,3,128,0,255,2,4};
    const uint8_t masks[]={255,0,1,2,3,254};
    const uint8_t z[]={99,111,55,66};
    Texture2D tex,mask,depth;
    tex.Width=4;tex.Height=2;tex.Index=pixels;tex.Alpha=alpha;tex.Palette=palette.data();
    mask=tex;mask.Width=2;mask.Height=3;mask.Alpha=masks;
    depth.Width=depth.Height=2;depth.Alpha8=z;
    VisualLighting light;light.Enabled=true;light.Tones={16};
    _2DWorldBatch batch;batch.VisualLight=&light;
    WorldCamera camera;
    _2DSprite sprite;sprite.Pixel=&tex;sprite.Depth=&depth;sprite.VisualSample=VisualLighting::FirstKey;
    sprite.SrcRect={0,0,4,2};sprite.AbsoluteDestRect={0,0,7,5};
    auto capture=[&](bool enabled) {
        PortableSceneCollector::ShadeIndexedSurfaces=enabled;
        PortableSceneCollector scene;
        scene.Begin(7,5);
        scene.Submit(sprite,camera,st::Vector2(0,0),batch);
        scene.Finish();
        return scene.Latest()->Images.at(0);
    };
    for (int flags=0;flags<16;++flags) {
        sprite.FlipHorizontally=flags&1;sprite.FlipVertically=flags&2;
        sprite.Mask=(flags&4)?&mask:nullptr;
        sprite.RenderMode=sprite.Mask?_2DBatchRenderMode::WALL:_2DBatchRenderMode::Z_BUFFER;
        light.Tones[0]=(flags&8)?32:16;
        const auto expected=capture(false),actual=capture(true);
        Check(expected->rgba.size()==35 && expected->depth.size()==35 &&
            expected->rgba==actual->rgba && expected->depth==actual->depth,
            "indexed shading must preserve color, alpha and depth");
    }
    // Contiguous X with a subrectangle, optional mask, vertical flip
    // and independently scaled sample rows. Match the generic path.
    mask=tex;
    depth.Width=4;depth.Height=1;
    sprite.SrcRect={1,0,3,2};sprite.AbsoluteDestRect={0,0,3,5};
    for (int flags=0;flags<8;++flags) {
        sprite.FlipHorizontally=flags&1;sprite.FlipVertically=flags&2;
        sprite.Mask=(flags&4)?&mask:nullptr;
        sprite.RenderMode=sprite.Mask?_2DBatchRenderMode::WALL:_2DBatchRenderMode::Z_BUFFER;
        PortableRasterRows=false;
        const auto expected=capture(false);
        PortableRasterRows=true;
        const auto actual=capture(true);
        Check(expected->rgba.size()==15 && expected->depth.size()==15 &&
            expected->rgba==actual->rgba && expected->depth==actual->depth,
            "contiguous surface changed alpha, RGB or depth");
    }
    // Exercise the dense path (>=4096 pixels), including unaligned starts,
    // uniform and mixed groups, independent masks and a partial final group.
    Check(!PortableCoverageBlocks,"coverage blocks must be opt-in");
    constexpr int stride=83, height=67;
    std::vector<uint8_t> indices(stride*height), coverage(indices.size()),
                         wall(indices.size()), depths(indices.size());
    for (int i=0;i<256;++i) palette[i]=st::Color(i,255-i,(i*13)&255,255);
    for (int i=0;i<stride*height;++i) {
        indices[i]=uint8_t(i*17);
        depths[i]=uint8_t(i*11);
        const int row=i/stride;
        coverage[i]=row%3==0 ? 0 : row%3==1 ? 255 : uint8_t(i);
        wall[i]=row%4==0 ? 255 : row%4==1 ? 0 : uint8_t(255-i);
    }
    tex.Width=stride;tex.Height=height;tex.Index=indices.data();tex.Alpha=coverage.data();
    mask=tex;mask.Alpha=wall.data();
    depth.Width=stride;depth.Height=height;depth.Alpha8=depths.data();
    sprite.FlipHorizontally=false;
    for (int flags=0;flags<16;++flags) {
        const int width=64+(flags&7);
        sprite.SrcRect={3,1,width,65};
        sprite.AbsoluteDestRect={0,0,width,64};
        sprite.FlipVertically=flags&1;
        sprite.Mask=(flags&8)?&mask:nullptr;
        sprite.RenderMode=sprite.Mask?_2DBatchRenderMode::WALL:_2DBatchRenderMode::Z_BUFFER;
        light.Tones[0]=(flags&2)?16:32;
        PortableCoverageBlocks=false;
        const auto generic=capture(false), dense=capture(true);
        PortableCoverageBlocks=true;
        const auto blocks=capture(true);
        Check(blocks->rgba.size()==size_t(width*64) && blocks->depth.size()==blocks->rgba.size() &&
              blocks->rgba==generic->rgba && blocks->depth==generic->depth &&
              blocks->rgba==dense->rgba && blocks->depth==dense->depth,
              "dense coverage changed RGB, transparency or depth");
    }
    PortableCoverageBlocks=false;
    PortableRasterRows=false;
    PortableSceneCollector::ShadeIndexedSurfaces=false;
    PortableSceneCollector::PrecomputeTexelAxes=previous;
}
int main(){try{IndexedSurfaces();Loader();Fragments();std::cout<<"spatial authored render checks passed\n";return 0;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
