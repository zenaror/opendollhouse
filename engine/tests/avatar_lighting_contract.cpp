// SPDX-License-Identifier: MPL-2.0
#include "vitaboy/AvatarPoseNormals.h"
#include "common/TS1/TS1AvatarLightingSources.h"
#include "vitaboy/AvatarRenderer.h"
#include <stdexcept>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <vector>

using namespace FSO::Common::TS1;
using namespace FSO::Vitaboy;
static void Check(bool value) {if(!value)throw std::runtime_error("avatar lighting contract failed");}
static bool close(float a,float b) {return std::fabs(a-b)<1e-6f;}

int main() {try {
    Mesh mesh;
    mesh.VertexBuffer.resize(2);
    mesh.VertexBuffer[0].Normal=Vector3(2,0,0);
    mesh.VertexBuffer[1].Normal=Vector3(0,0,3);
    mesh.BlendNormals={Vector3(0,2,0)};
    mesh.BlendVertBoneIndices={1};
    FSO::Vitaboy::BlendData blend;
    blend.OtherVertex=0;blend.Weight=.5f;mesh.BlendData.push_back(blend);
    auto translated=Matrix::CreateTranslation(90,80,70);
    std::vector<Matrix> bones{translated,Matrix::Identity()};
    std::vector<Vector3> normals;
    PoseAvatarNormals(mesh,bones,normals);
    const float diagonal=1/std::sqrt(2.f);
    Check(close(normals[0].X,diagonal)&&close(normals[0].Y,diagonal));
    Check(close(normals[1].Z,3)); // source retains unblended length before API
    mesh.BlendData[0].Weight=1;
    PoseAvatarNormals(mesh,bones,normals);
    Check(close(normals[0].X,0)&&close(normals[0].Y,2));
    mesh.BlendData[0].Weight=0;
    PoseAvatarNormals(mesh,bones,normals);
    Check(close(normals[0].X,2)&&close(normals[0].Y,0));
    auto clone=mesh.Clone();
    Check(clone->BlendNormals.size()==1&&clone->BlendNormals[0]==mesh.BlendNormals[0]);
    delete clone;

    AvatarPartMaterial material;material.Initialize(2);
    AvatarLightingSnapshot rig;rig.Enabled=true;rig.Ambient={{.5f,.5f,.5f}};
    rig.Count=1;rig.Lights[0].ToLight=Vector3(1,0,0);rig.Lights[0].Diffuse={{.5f,.5f,.5f}};
    auto front=AvatarVertexFactors(Vector3(2,0,0),material,rig);
    auto back=AvatarVertexFactors(Vector3(-2,0,0),material,rig);
    Check(close(front[0],1)&&close(back[0],.5f));
    // Final API normalization is separate from authored partial-blend rules.
    rig.Lights[0].Diffuse={{.2f,.2f,.2f}};
    Check(close(AvatarVertexFactors(Vector3(2,0,0),material,rig)[0],.7f));
    material.ApplyFlags({true,false,false},2);
    auto flagged=AvatarVertexFactors(Vector3(-1,0,0),material,rig);
    Check(close(flagged[0],1.5f*17/255)&&close(flagged[1],1));
    material.Initialize(0);
    Check(AvatarVertexFactors(Vector3(-1,0,0),material,rig)==AvatarRGB({{1,1,1}}));
    Check(close(AvatarRoomLampIntensity(224),1)&&close(AvatarRoomLampIntensity(225),1));
    Check(close(AvatarRoomLampIntensity(400),1/88.5f)&&close(AvatarRoomLampIntensity(401),0));

    AvatarLightTransition transition;
    transition.Apply(.5f,1000);Check(close(transition.Value(1000),.5f));
    transition.Apply(1.f,1000);Check(close(transition.Value(1000),.5f));
    Check(close(transition.Value(1125),.75f)&&close(transition.Value(1250),1.f));
    const auto deadline=transition.Deadline;
    transition.Apply(1.0001f,1100);Check(transition.Deadline==deadline);
    transition.Apply(.25f,1125);Check(close(transition.Value(1125),.75f));
    Check(close(transition.Value(1375),.25f));

    Check(AvatarOriginalAmbientRGBA(.5f,0,1)==0x80808080u);
    Check(AvatarOriginalAmbientRGBA(1,0,1)==0xffffffffu);
    const std::array<int,4> heights{{40,20,60,80}};
    Check(close(AvatarOriginalTerrainHeight(heights,0,0),20));
    Check(close(AvatarOriginalTerrainHeight(heights,16,0),40));
    Check(close(AvatarOriginalTerrainHeight(heights,0,16),60));
    Check(close(AvatarOriginalTerrainHeight(heights,16,16),80));
    Check(close(AvatarOriginalTerrainHeight(heights,8,8),50));
    const auto ground = AvatarOriginalGroundPosition(408,456,heights);
    Check(AvatarOriginalStoryOffset(1,0)==Vector3());
    Check(AvatarOriginalStoryOffset(2,0)==Vector3(.5f,9.300511360168457f,.5f));
    Check(AvatarOriginalStoryOffset(2,1)==Vector3(-.5f,9.300511360168457f,.5f));
    Check(AvatarOriginalStoryOffset(2,2)==Vector3(-.5f,9.300511360168457f,-.5f));
    Check(AvatarOriginalStoryOffset(2,3)==Vector3(.5f,9.300511360168457f,-.5f));
    Check(AvatarOriginalLampPosition(408,456,heights)==ground+Vector3(0,5,0));
    AvatarSourceFrame frame;
    AvatarLightingSnapshot snapshot;
    std::vector<AvatarAuthoredLight> lights;
    AvatarAuthoredLight light;light.Type=2;light.Direction=Vector3(0,0,-1);light.Color={{1,1,1}};
    lights.push_back(light);
    Check(!BuildAvatarLightingSnapshot(lights,nullptr,0,frame,.5f,snapshot));
    frame.Bound=true;frame.View={{1,0,0,0,0,1,0,0,0,0,1,0,0,0,10,1}};
    frame.NativeNormalToView={{1,0,0,0,1,0,0,0,1}};
    frame.AmbientRGBA=0x80808080u;
    const std::array<Vector3,2> lampPositions{{Vector3(0,0,5),Vector3(0,0,5)}};
    Check(BuildAvatarLightingSnapshot(lights,lampPositions.data(),lampPositions.size(),frame,.5f,snapshot));
    Check(snapshot.Count==3&&close(snapshot.Lights[0].Diffuse[0],.5f));
    Check(close(snapshot.Ambient[0],128.f/255.f));
    Check(snapshot.Lights[1].ToLight==snapshot.Lights[2].ToLight);
    // Unsupported authored kinds fail atomically; they are not guessed.
    lights[0].Type=1;
    Check(!BuildAvatarLightingSnapshot(lights,nullptr,0,frame,.5f,snapshot));
    Check(snapshot.Count==3);

    std::vector<uint8_t> bytes;
    const auto word=[&](uint32_t v) {for(unsigned i=0;i<4;++i)bytes.push_back(uint8_t(v>>(8*i)));};
    word(0xb0b0b0b0u);word(1);word(0xb0b0b0b1u);
    for(unsigned i=0;i<18;++i) {
        if(i==6)word(2);
        else {float v=i==10?1.f:float(i);uint32_t raw;std::memcpy(&raw,&v,4);word(raw);}
    }
    std::vector<AvatarAuthoredLight> authored;
    Check(ReadAvatarLightResource(bytes,authored)&&authored.size()==1&&authored[0].Type==2);
    Check(close(authored[0].Direction.Z,5)&&close(authored[0].Intensity,1));
    bytes.pop_back();Check(!ReadAvatarLightResource(bytes,authored));
    Check(authored.size()==1); // truncated resource cannot partly replace live rig
    Skeleton skeleton;auto root=std::make_unique<Bone>();root->Name="ROOT";root->ParentName="NULL";
    skeleton.Bones.push_back(std::move(root));Avatar actor(&skeleton);
    Mesh triangle;
    const Vector3 positions[]={{-.8f,0,0},{.8f,0,0},{0,1.6f,0}};
    const Vector3 directions[]={{1,0,0},{0,1,0},{0,0,1}};
    for(int i=0;i<3;++i) {VitaboyVertex v;v.Position=positions[i];v.Normal=directions[i];v.TextureCoordinate={.5f,.5f};triangle.VertexBuffer.push_back(v);}
    triangle.IndexBuffer={0,1,2};
    Texture texture;texture.Width=texture.Height=1;texture.Paletted=false;texture.Pixels={0xff3264c8};
    auto binding=std::make_shared<AvatarBindingInstance>();binding->Mesh=&triangle;binding->Texture=&texture;
    actor.Bindings={binding};actor.ApplyOriginalCharacterDetail(2,false);
    WorldCamera camera;camera.ViewDimensions={96,96};
    AvatarLightingSnapshot lighting;lighting.Enabled=true;lighting.Ambient={{.2f,.2f,.2f}};
    lighting.Count=1;lighting.Lights[0].ToLight={1,0,0};lighting.Lights[0].Diffuse={{.6f,.6f,.6f}};
    AvatarDrawOptions options;options.OriginalMaterials=true;options.OriginalLighting=&lighting;
    options.Cull=AvatarCullMode::None;options.DepthTest=options.DepthWrite=false;
    std::vector<uint8_t> pixels(96*96*4);Framebuffer framebuffer(96,96,pixels.data());ZBuffer z;
    auto drawn=DrawAvatar(framebuffer,z,camera,actor,{0,0,0},float(M_PI),options);
    Check(drawn.Pixels>0);
    int low=255,high=0;
    for(size_t i=0;i<pixels.size();i+=4)if(pixels[i+3]) {
        Check(pixels[i]>=41&&pixels[i]<=165);
        low=std::min(low,int(pixels[i]));high=std::max(high,int(pixels[i]));
    }
    Check(high-low>20); // actual raster has a Gouraud gradient, not uniform tint
    lighting.Ambient={{.62f,.62f,.62f}};
    lighting.Count=0;
    std::fill(pixels.begin(),pixels.end(),0);
    DrawAvatar(framebuffer,z,camera,actor,{0,0,0},float(M_PI),options);
    for(size_t i=0;i<pixels.size();i+=4)if(pixels[i+3]) {
        // Red reaches the next 565 code only when the expanded texel is
        // lit and rounded before conversion, as in the DVD capture.
        Check(pixels[i]==132 && pixels[i+1]==60 && pixels[i+2]==24 && pixels[i+3]==255);
    }
    actor.Bindings[0]->OriginalMaterial.Mode=0;
    std::fill(pixels.begin(),pixels.end(),0);
    DrawAvatar(framebuffer,z,camera,actor,{0,0,0},float(M_PI),options);
    for(size_t i=0;i<pixels.size();i+=4)if(pixels[i+3])
        Check(pixels[i]==206 && pixels[i+1]==101 && pixels[i+2]==49 && pixels[i+3]==255);
    std::puts("avatar lighting contract passed");return 0;
} catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}}
