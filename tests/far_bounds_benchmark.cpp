#include "../src/CloudScreenBounds.hpp"
#include "../src/CloudCanopyVolume.hpp"
#include <iostream>
using namespace vc;
// Build with g++ -std=c++17 -O3 tests/far_bounds_benchmark.cpp -o boundsbench
// Same source spans, complementary distant projection and 4px guard as
// GpuPasses::restrictTo. This counts skipped composite destination pixels,
// not elapsed GPU time or total cloud rendering savings.
int main(){
 Settings s;canopy::Map map;map.build(canopy::textureSize(s),s.seed);map.shadeWeatherLayers(s);banks::Volume vol;vol.build(s,map);const auto range=cloudRange(s);
 for(float z:{450.f,635.f,800.f,1000.f,1250.f})for(float sceneDistance:{450.f,2200.f}) {
  unsigned eligible=0,bounded=0;double sum=0,largest=0;
  banks::GpuMesh mesh;canopy::Drift drift;
  for(int i=0;i<480;++i) {
    const float yaw=i*.043f,pitch=i%120<30?1.35f:i%120<60?.38f:i%120<90?-.25f:0.f;
    const Vec f{std::cos(yaw)*std::cos(pitch),std::sin(yaw)*std::cos(pitch),std::sin(pitch)},right=unit(cross(f,{0,0,1})),up=cross(right,f);
    const View v{{2239.f+i*2.f,-1262.f-i*.8f,z},right,up,f,sceneDistance,1};
    const auto lod=banks::hybridLod(s,range,z,z);
    banks::buildMesh(mesh,s,v,range,drift,.94f,.53f,&vol,float(i%100)/100,true,true,true,&lod);
    if(mesh.vertices.empty())continue;
    const float extended=std::max(sceneDistance+100.f,2*range.end+sceneDistance),a=extended/(extended-sceneDistance);
    const float m[4][4]={{right.x/.94f,up.x/.53f,a*f.x,f.x},{right.y/.94f,up.y/.53f,a*f.y,f.y},{right.z/.94f,up.z/.53f,a*f.z,f.z},{-dot(v.pos,right)/.94f,-dot(v.pos,up)/.53f,-a*dot(v.pos,f)-a*sceneDistance,-dot(v.pos,f)}};
    banks::ClipPlane plane{};for(int k=0;k<4;++k){plane.coefficient[k]=m[k][2];plane.absolute[k]=std::abs(m[k][2]);}
    const auto r=mesh.rangeFor(plane);if(r.count()<1024)continue;++eligible;
    Vec lo{1.e30f,1.e30f,1.e30f},hi{-1.e30f,-1.e30f,-1.e30f};
    for(auto b:mesh.spans)if(b.end>r.begin&&b.begin<r.end) {
      lo={std::min(lo.x,b.lo.x),std::min(lo.y,b.lo.y),std::min(lo.z,b.lo.z)};
      hi={std::max(hi.x,b.hi.x),std::max(hi.y,b.hi.y),std::max(hi.z,b.hi.z)};
    }
    screenBounds::Bounds b;if(!screenBounds::project(lo,hi,m,b))continue;
    const double w=std::min(640.,std::ceil((double(clamp(float(b.right),-1.f,1.f))+1)*320)+4)-std::max(0.,std::floor((double(clamp(float(b.left),-1.f,1.f))+1)*320)-4),
      h=std::min(360.,std::ceil((double(clamp(float(b.bottom),-1.f,1.f))+1)*180)+4)-std::max(0.,std::floor((double(clamp(float(b.top),-1.f,1.f))+1)*180)-4);
    const double save=1-w*h/(640*360);if(save>.25){++bounded;sum+=save;largest=std::max(largest,save);}
  }
  std::cout<<"Z "<<z<<" far "<<sceneDistance<<": "<<bounded<<"/"<<eligible<<" bounded, mean savings "<<(eligible?100*sum/eligible:0)<<"%, peak "<<100*largest<<"%"<<std::endl;
 }
}
