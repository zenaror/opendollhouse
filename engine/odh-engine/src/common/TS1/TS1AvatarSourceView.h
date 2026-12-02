// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <array>
#include <cmath>
#include <cstdint>

namespace FSO { namespace Common { namespace TS1 {

struct AvatarSourceViewInput {
    int Width=0,Height=0,Zoom=0,ScrollX=0,ScrollY=0,Quarter=0;
};

// Source49b248/005d0456/005d04ff/005d061b. These inputs are the ORIGINAL
// viewport and scroll domain. This function does not assert a native camera
// adapter or infer source scroll from one captured matrix. Float operations
// model the source equations, not all legacy x87 intermediate bit patterns.
inline bool OriginalAvatarView(const AvatarSourceViewInput& in,std::array<float,16>& output) {
    if(in.Width<=0 || in.Height<=0 || in.Zoom<1 || in.Zoom>3 || in.Quarter<0 || in.Quarter>3)return false;
    using M=std::array<std::array<float,3>,3>;
    using V=std::array<float,3>;
    const auto multiply=[](const M& a,const M& b) {
        M r{};for(int i=0;i<3;++i)for(int j=0;j<3;++j) {
            double sum=0;for(int k=0;k<3;++k)sum+=double(a[i][k])*b[k][j];r[i][j]=float(sum);
        }return r;
    };
    const auto transform=[](const V& v,const M& m) {
        V r{};for(int j=0;j<3;++j)r[j]=float(double(v[0])*m[0][j]+double(v[1])*m[1][j]+double(v[2])*m[2][j]);return r;
    };
    const auto rx=[](float a) {float c=std::cos(a),s=std::sin(a);return M{{{{1,0,0}},{{0,c,s}},{{0,-s,c}}}};};
    const auto ry=[](float a) {float c=std::cos(a),s=std::sin(a);return M{{{{c,0,-s}},{{0,1,0}},{{s,0,c}}}};};
    const auto inverse=[](const M& a) {
        const double det=double(a[0][0])*(double(a[1][1])*a[2][2]-double(a[1][2])*a[2][1])-
            double(a[0][1])*(double(a[1][0])*a[2][2]-double(a[1][2])*a[2][0])+
            double(a[0][2])*(double(a[1][0])*a[2][1]-double(a[1][1])*a[2][0]);
        M r{};
        for(int i=0;i<3;++i)for(int j=0;j<3;++j)
            r[j][i]=float((double(a[(i+1)%3][(j+1)%3])*a[(i+2)%3][(j+2)%3]-
                double(a[(i+1)%3][(j+2)%3])*a[(i+2)%3][(j+1)%3])/det);
        return r;
    };
    const float terrainScale=float(1.0/(std::sqrt(6.0)+std::sqrt(6.0)));
    const float high=float(double(terrainScale)*255.0*3.0+68.0);
    const float diagonal=float(std::sqrt(2.0)*3.0*64.0);
    const float far=float(double(high)*.5+std::sqrt(3.0)*double(diagonal)*.5);
    const float distance=float(double(far)-12.5);
    const float scale=float(std::sqrt(2.0)*3.0/double(16<<in.Zoom));
    const float yaw=float(double(45-in.Quarter*90)*double(3.1415927f)*double(.0055555557f));
    const auto a=multiply(rx(-.52359879016876220703125f),ry(yaw));
    auto basis=inverse(a);
    for(int i=0;i<3;++i)for(int j=i+1;j<3;++j)std::swap(basis[i][j],basis[j][i]);
    const auto eye0=transform(V{{0,0,distance}},a);
    const auto right=transform(V{{-scale,0,0}},basis);
    const auto up=transform(V{{0,-scale,0}},basis);
    constexpr float corner[4][3]={{0,0,0},{192,0,0},{192,0,192},{0,0,192}};
    V eye{};for(int i=0;i<3;++i)eye[i]=float(double(eye0[i])+corner[in.Quarter][i]+
        double((in.Width>>1)-in.ScrollX)*right[i]+double((in.Height>>1)-in.ScrollY)*up[i]);
    const double length=std::sqrt(double(eye0[0])*eye0[0]+double(eye0[1])*eye0[1]+double(eye0[2])*eye0[2]);
    V direction{};for(int i=0;i<3;++i)direction[i]=float(-double(eye0[i])/length);
    const double directionLength=std::sqrt(double(direction[0])*direction[0]+double(direction[1])*direction[1]+double(direction[2])*direction[2]);
    const float pitch=float(std::asin(-double(direction[1])/directionLength));
    float cameraYaw=float(std::acos(double(direction[2])/std::hypot(double(direction[0]),double(direction[2]))));
    if(direction[0]<0)cameraYaw=-cameraYaw;
    const auto viewRotation=inverse(multiply(rx(pitch),ry(cameraYaw)));
    const auto translated=transform(eye,viewRotation);
    std::array<float,16> result{};
    for(int i=0;i<3;++i)for(int j=0;j<3;++j)result[i*4+j]=viewRotation[i][j];
    for(int i=0;i<3;++i)result[12+i]=-translated[i];result[15]=1;
    output=result;return true;
}

}}}
