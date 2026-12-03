#include "../src/CloudUpper.hpp"
#include "../src/CloudScreenBounds.hpp"
#include <iostream>
#include <chrono>
#include <cstring>
#include <sstream>
#define CHECK(x) do {if(!(x)){std::cerr<<"Line "<<__LINE__<<": "<<#x<<'\n';return 1;}}while(false)
using namespace vc;
int main() {
    Settings s;
    std::ostringstream cfg;write(cfg,s);Settings copy;
    std::istringstream in(cfg.str());load(in,copy);
    CHECK(copy.upperCloudDensity==s.upperCloudDensity&&copy.upperCloudHeight==s.upperCloudHeight);
    std::istringstream bad("UpperCloudDensity=9\nUpperCloudHeight=-5\n");load(bad,copy);
    CHECK(copy.upperCloudDensity==1&&copy.upperCloudHeight==0);
    billboards::Atlas atlas;
    for(auto& pixels:atlas.pixels)pixels.resize(billboards::AtlasSize*billboards::AtlasSize,{43,43,43,17});
    upper::Field field;field.bake(s,atlas);
    CHECK(field.ready);
    for(int layer=0;layer<2;++layer)for(int y=0;y<upper::AtlasSize;++y)for(int x=0;x<upper::AtlasSize;++x) {
        const auto p=atlas.pixels[layer][std::size_t(y)*upper::AtlasSize+x];
        const int slot=y/upper::Tile*(upper::AtlasSize/upper::Tile)+x/upper::Tile;
        if(slot<upper::FirstSlot)CHECK(p.r==43&&p.a==17);
        else {CHECK(p.r==p.g&&p.r==p.b);
            if(x%upper::Tile==0||x%upper::Tile==upper::Tile-1||y%upper::Tile==0||y%upper::Tile==upper::Tile-1)CHECK(!p.a);
        }
    }
    CHECK(std::memcmp(atlas.pixels[0].data(),atlas.pixels[1].data(),atlas.pixels[0].size()*sizeof(canopy::Pixel))==0);
    for(auto b:field.bounds)CHECK(b.x1>b.x0&&b.y1>b.y0);
    // No new atlas slots; the three families have distinct baked support.
    double alpha[3]={};int slots[3]={};
    for(int variant=0;variant<upper::Variants;++variant) {
        for(int view=0;view<upper::Views;++view) {
            const int slot=upper::FirstSlot+variant*upper::Views+view;
            const int ox=slot%(upper::AtlasSize/upper::Tile)*upper::Tile,oy=slot/(upper::AtlasSize/upper::Tile)*upper::Tile;
            ++slots[variant/3];
            for(int y=0;y<upper::Tile;++y)for(int x=0;x<upper::Tile;++x)
                alpha[variant/3]+=atlas.pixels[0][std::size_t(oy+y)*upper::AtlasSize+ox+x].a;
        }
    }
    CHECK(alpha[2]/slots[2]<.5*alpha[0]/slots[0]);
    // Shared shade parameters affect the upper clouds without touching
    // optical silhouettes, gutters, or weather-dependent placement.
    {
        Settings flat=s;flat.cumulusContrast=0.f;flat.cumulusRimStrength=0.f;
        billboards::Atlas unlit;for(auto& p:unlit.pixels)p.resize(billboards::AtlasSize*billboards::AtlasSize,{43,43,43,17});
        upper::Field other;other.bake(flat,unlit);CHECK(other.ready);
        double lum[3]{},weight[3]{};
        for(int variant=0;variant<upper::Variants;++variant)for(int v=0;v<upper::Views;++v) {
            const int slot=upper::FirstSlot+variant*upper::Views+v;
            const int ox=slot%(upper::AtlasSize/upper::Tile)*upper::Tile,oy=slot/(upper::AtlasSize/upper::Tile)*upper::Tile;
            for(int y=0;y<upper::Tile;++y)for(int x=0;x<upper::Tile;++x) {
                const auto i=std::size_t(oy+y)*upper::AtlasSize+ox+x;
                const auto p=atlas.pixels[0][i],q=unlit.pixels[0][i];
                CHECK(p.a==q.a&&(!q.a||q.r==255));
                if(variant<6){lum[v]+=p.r*p.a;weight[v]+=p.a;}
            }
        }
        CHECK(weight[0]>0&&weight[2]>0&&lum[2]/weight[2]>lum[0]/weight[0]+18.);
        CHECK(std::memcmp(other.bounds.data(),field.bounds.data(),sizeof(field.bounds))==0);
        std::cout<<"Upper optical lighting: brighter tops, contrast setting, unchanged alpha bounds\n";
    }
    for(const auto& c:field.cells) {
        CHECK(c.variant<upper::Variants);
        if(c.variant>=3)CHECK(c.height<.42f);
    }
    const auto full=cloudRange(s);
    auto& c=field.cells[0];
    auto p=upper::center(s,c,5,-2,{});
    CHECK(p.z-c.radius*c.height>s.maxSpawnZ);
    canopy::Drift drift;drift.worldX=20;drift.worldY=-10;
    auto moved=upper::center(s,c,5,-2,drift);
    CHECK(std::abs(moved.x-p.x-20)<.001f&&std::abs(moved.y-p.y+10)<.001f&&moved.z==p.z);
    upper::Scratch scratch;
    View view{{-1639,1817,30},{1,0,0},{0,0,1},{0,1,0},2200,1};
    upper::buildMesh(scratch,field,s,view,full,{},.94f,.53f,0,view.pos.z);
    CHECK(scratch.mesh.indices.empty()&&scratch.mesh.vertices.empty());
    view.pos.z=1050;
    upper::buildMesh(scratch,field,s,view,full,{},.94f,.53f,0,view.pos.z);
    CHECK(!scratch.mesh.indices.empty());
    auto reference=scratch.mesh.vertices;
    upper::buildMesh(scratch,field,s,view,full,{},.94f,.53f,0,view.pos.z);
    CHECK(reference.size()==scratch.mesh.vertices.size());
    CHECK(std::memcmp(reference.data(),scratch.mesh.vertices.data(),reference.size()*sizeof(banks::Vertex))==0);
    std::size_t tris=0,maxTris=0;double totalUs=0;
    for(int i=0;i<1440;++i) {
        const float z=450.f+(i%4)*270.f, yaw=i*.047f,pitch=(i%3-1)*.52f;
        const Vec f{std::cos(yaw)*std::cos(pitch),std::sin(yaw)*std::cos(pitch),std::sin(pitch)};
        const Vec right=unit(cross(f,{0,0,1}));
        view={{-1639.f+i*.8f,1817.f-i*.7f,z},right,cross(right,f),f,2200,1};
        const auto start=std::chrono::steady_clock::now();
        upper::buildMesh(scratch,field,s,view,full,{},.94f,.53f,float(i%100)/100,view.pos.z);
        totalUs+=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
        const auto n=scratch.mesh.indices.size()/3;tris+=n;maxTris=std::max(maxTris,n);
        for(auto v:scratch.mesh.vertices)CHECK(finite(v.pos)&&v.pos.z>=s.maxSpawnZ&&v.u>=0&&v.u<=1&&v.v>=0&&v.v<=1&&v.alpha>0&&v.alpha<=1);
        for(auto index:scratch.mesh.indices)CHECK(index<scratch.mesh.vertices.size());
    }
    CHECK(tris>0&&maxTris<160);
    s.upperCloudDensity=0;
    upper::buildMesh(scratch,field,s,view,full,{},.94f,.53f,0,view.pos.z);
    CHECK(scratch.mesh.indices.empty());
    std::cout<<"PASS: upper atlas untouched original slots, gutters, deterministic placement, wind, altitude, disabled path. "
        <<"1440 airborne views: "<<double(tris)/1440<<" average / "<<maxTris<<" peak triangles, "<<totalUs/1440<<" us mean CPU mesh (host only)\n";
    // Projection bound stress: a box straddles the far plane, including
    // geometry behind the camera. Every sampled distant point is enclosed.
    const float m[4][4]={{1.2f,0,0,0},{0,0,1,1},{0,1.8f,0,0},{0,-180,-450,0}};
    screenBounds::Bounds bounds;
    CHECK(screenBounds::project({-800,-900,80},{800,8000,120},m,bounds));
    std::uint32_t rng=7251;
    auto rand=[&](){rng=rng*1664525u+1013904223u;return double(rng>>8)/16777216.;};
    for(int i=0;i<200000;++i) {
        const double x=(rand()*2-1)*800,y=-900+rand()*8900,z=80+rand()*40;
        if(y<450)continue;
        const double nx=1.2*x/y,ny=-(1.8*z-180)/y;
        CHECK(nx>=bounds.left&&nx<=bounds.right&&ny>=bounds.top&&ny<=bounds.bottom);
    }
    CHECK((bounds.bottom-bounds.top)<.2);
    std::cout<<"PASS: conservative homogeneous bound, 200000 random points\n";
}
