#pragma once
#include "CloudBanks.hpp"

// Conservative homogeneous projection of a world-space brick box, clipped
// to the distant pass's near plane. Extrema of x/w and y/w on a clipped
// convex box occur at its vertices (corners and plane/edge intersections).
// Return false on uncertainty; the caller then keeps the full viewport.
namespace vc::screenBounds {
struct Bounds {double left,top,right,bottom;};
inline bool project(Vec lo,Vec hi,const float (&matrix)[4][4],Bounds& out) {
    struct Point {double x,y,z,w;};
    Point corner[8];double error=.002,xyError=.002,wError=.002;
    for(int i=0;i<8;++i) {
        const double p[]={i&1?hi.x:lo.x,i&2?hi.y:lo.y,i&4?hi.z:lo.z,1.};
        double q[4]{},mag[4]{};
        for(int j=0;j<4;++j)for(int k=0;k<4;++k) {
            const double term=p[j]*matrix[j][k];q[k]+=term;
            mag[k]+=std::abs(term);
        }
        for(auto v:q)if(!std::isfinite(v))return false;
        error=std::max(error,.002+1.e-5*mag[2]);
        xyError=std::max(xyError,.002+1.e-5*std::max(mag[0],mag[1]));
        wError=std::max(wError,.002+1.e-5*mag[3]);
        corner[i]={q[0],q[1],q[2],q[3]};
    }
    out={1.,1.,-1.,-1.};bool any=false;
    const auto add=[&](Point p) {
        if(p.w<=wError+.01)return false;
        const double x=p.x/p.w,y=-p.y/p.w;
        if(!std::isfinite(x)||!std::isfinite(y))return false;
        const double ex=(xyError+std::abs(x)*wError)/(p.w-wError),ey=(xyError+std::abs(y)*wError)/(p.w-wError);
        out.left=std::min(out.left,x-ex);out.right=std::max(out.right,x+ex);
        out.top=std::min(out.top,y-ey);out.bottom=std::max(out.bottom,y+ey);
        any=true;return true;
    };
    for(int i=0;i<8;++i) {
        const auto a=corner[i];
        if(a.z>=-error&&!add(a))return false;
        for(int axis=0;axis<3;++axis)if(!(i&(1<<axis))) {
            const auto b=corner[i|(1<<axis)];
            if((a.z>=-error)==(b.z>=-error))continue;
            const auto t=(-error-a.z)/(b.z-a.z);
            if(!add({a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,-error,a.w+(b.w-a.w)*t}))return false;
        }
    }
    return any;
}
}
