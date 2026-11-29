#pragma once
#include "CloudBillboards.hpp"

// Sparse high-altitude cumulus impostors in the unused 24 atlas tiles.
// Independent from the main density field, but lit/faded by the same weather.
// No extra texture, per-frame noise/RNG, spawn allocations, or volume slices.
namespace vc::upper {
constexpr int Variants=8,Views=3,FirstSlot=int(billboards::SlotCount);
constexpr int Grid=16,Tile=billboards::TileW,AtlasSize=billboards::AtlasSize;
constexpr float Cell=1350.f,MaxRadius=450.f;
constexpr int MaxClouds=21*21;
static_assert(FirstSlot+Variants*Views==AtlasSize/Tile*(AtlasSize/Tile));
struct Lobe {Vec p,r;};
struct Cloud {
    float x,y,radius,height,offset,rank;
    unsigned variant,turn;
};
struct Field {
    std::array<Cloud,Grid*Grid> cells{};
    std::array<billboards::Atlas::Bounds,Variants*Views> bounds{};
    bool ready{};
    void bake(const Settings& s,billboards::Atlas& atlas) {
        if(ready)return;
        if(atlas.pixels[0].size()!=AtlasSize*AtlasSize||atlas.pixels[1].size()!=atlas.pixels[0].size())return;
        const auto seed=std::uint32_t(s.seed)^0x98126F5Bu;
        const auto random=[&](int i,int j,unsigned salt) {
            return float(canopy::hash(i,j,seed+salt*0x9e3779b9U)>>8)*(1.f/16777216.f);
        };
        for(int y=0;y<Grid;++y)for(int x=0;x<Grid;++x) {
            auto& c=cells[y*Grid+x];
            c={mix(.17f,.83f,random(x,y,1)),mix(.17f,.83f,random(x,y,2)),
                mix(240.f,MaxRadius,random(x,y,3)),mix(.42f,.72f,random(x,y,4)),
                random(x,y,5),random(x,y,6),unsigned(random(x,y,7)*Variants),unsigned(random(x,y,8)*4)};
        }
        // Each texture is an optical projection of the same group of
        // overlapping 3D ellipsoids. Analytic ray chords give softly rounded
        // billows without an expensive 3D bake or texture sample loop.
        for(int variant=0;variant<Variants;++variant) {
            std::array<Lobe,9> lobes{};
            lobes[0]={{0,0,-.12f},{.57f,.50f,.47f}};
            for(int i=1;i<int(lobes.size());++i) {
                const float a=2.f*Pi*(float(i-1)/8.f+.09f*(random(variant,i,12)-.5f));
                const float spread=mix(.24f,.46f,random(variant,i,13));
                const float z=mix(-.22f,.33f,random(variant,i,14));
                lobes[i]={{std::cos(a)*spread,std::sin(a)*spread,z},
                    {mix(.28f,.49f,random(variant,i,15)),mix(.30f,.48f,random(variant,i,16)),
                     mix(.26f,.49f,random(variant,i,17))}};
            }
            for(int v=0;v<Views;++v) {
                const int slot=FirstSlot+variant*Views+v,ox=slot%(AtlasSize/Tile)*Tile,oy=slot/(AtlasSize/Tile)*Tile;
                auto& bound=bounds[variant*Views+v];bound={};
                for(int y=0;y<Tile;++y)for(int x=0;x<Tile;++x) {
                    canopy::Pixel pixel{255,255,255,0};
                    if(x>0&&y>0&&x<Tile-1&&y<Tile-1) {
                        const float sx=(2.f*(x+.5f-1)/(Tile-2)-1.f),sy=1.f-2.f*(y+.5f-1)/(Tile-2);
                        float tau=0,illumination=0;
                        for(const auto& l:lobes) {
                            const float a=(sx-l.p.x)/l.r.x;
                            const float b=v==1?(sy-l.p.z)/l.r.z:((v==0?-sy:sy)-l.p.y)/l.r.y;
                            const float q=1.f-a*a-b*b;
                            if(q<=0)continue;
                            // Rounded optical edges. Exact transparent texels
                            // retain a gutter on every tile, even when filtered.
                            const float chord=q*std::sqrt(q)*(v==1?l.r.y:l.r.z)*2.7f;
                            const float shade=clamp(.72f+.17f*(v==0?-1.f:v==2?1.f:sy)+.08f*a+.08f*b,.42f,1.f);
                            tau+=chord;illumination+=chord*shade;
                        }
                        if(tau>0.f) {
                            const float edge=smooth((.99f-std::max(std::abs(sx),std::abs(sy)))/.17f);
                            const auto alpha=canopy::byte((1.f-std::exp(-tau))*edge*255.f);
                            const auto grey=canopy::byte(255.f*illumination/tau);
                            pixel={grey,grey,grey,alpha};
                            if(alpha)bound=billboards::Atlas::unite(bound,{std::uint8_t(std::max(1,x-1)),
                                std::uint8_t(std::max(1,y-1)),std::uint8_t(std::min(Tile-1,x+2)),std::uint8_t(std::min(Tile-1,y+2))});
                        }
                    }
                    const auto i=std::size_t(oy+y)*AtlasSize+ox+x;
                    atlas.pixels[0][i]=atlas.pixels[1][i]=pixel;
                }
            }
        }
        ready=true;
    }
};
// Restrict activation to flight: zero added draw work on the ground.
// The geometry is always above maxSpawnZ, never spawned relative to camera Z.
inline float altitudeWeight(const Settings& s,float playerZ) {
    return smooth((playerZ-(s.minSpawnZ-180.f))/180.f);
}
inline Vec center(const Settings& s,const Cloud& c,int x,int y,const canopy::Drift& drift) {
    return {float((double(x)+c.x)*Cell+drift.worldX),float((double(y)+c.y)*Cell+drift.worldY),
        s.maxSpawnZ+c.radius*.85f+35.f+c.offset*s.upperCloudHeight};
}
struct Card {Vec center,right,up;float alpha,depth,fog;unsigned index;};
struct Scratch {
    std::array<Card,2*MaxClouds> cards{};
    banks::Mesh mesh;
};
inline void buildMesh(Scratch& out,const Field& field,const Settings& s,const View& v,const Range& r,
        const canopy::Drift& drift,float wx,float wy,float weather,float playerZ) {
    auto& mesh=out.mesh;mesh.vertices.clear();mesh.indices.clear();mesh.slices=0;
    const float altitude=altitudeWeight(s,playerZ);
    if(!field.ready||s.upperCloudDensity<=0.f||altitude<=1.f/255.f||!s.targetProcClouds||r.end<=1.f||
       !finite(v.pos)||!std::isfinite(wx)||!std::isfinite(wy)||wx<=0.f||wy<=0.f)return;
    const double ex=(double(v.pos.x)-drift.worldX)/Cell,ey=(double(v.pos.y)-drift.worldY)/Cell;
    if(!std::isfinite(ex)||!std::isfinite(ey)||std::abs(ex)>1.e8||std::abs(ey)>1.e8)return;
    const int ix=int(std::floor(ex)),iy=int(std::floor(ey)),span=std::min(10,int(std::ceil((r.end+MaxRadius*1.42f)/Cell)));
    const float population=s.upperCloudDensity*(.85f+.30f*sat(weather));
    const float limit=(r.end+MaxRadius)*(r.end+MaxRadius);
    const float ext=MaxRadius*1.42f,fx=ext*std::sqrt(1+wx*wx),fy=ext*std::sqrt(1+wy*wy);
    std::size_t count=0;
    for(int y=iy-span;y<=iy+span;++y)for(int x=ix-span;x<=ix+span;++x) {
        const auto& c=field.cells[(unsigned(y)&(Grid-1))*Grid+(unsigned(x)&(Grid-1))];
        if(c.rank>=population)continue;
        const Vec p=center(s,c,x,y,drift),d=p-v.pos;
        const float depth=dot(d,v.forward);
        if(depth+ext<=0||std::abs(dot(d,v.right))>wx*depth+fx||std::abs(dot(d,v.up))>wy*depth+fy)continue;
        const float d2=dot(d,d);if(d2>limit||d2<1.f)continue;
        const float distance=std::sqrt(d2);
        // Fade to zero before crossing a cloud centre: no gigantic near
        // translucent quad or abrupt pole during a close fly-through.
        const float alpha=altitude*smooth((population-c.rank)/.10f)*smooth((distance-c.radius*.45f)/(c.radius*.9f))*
            banks::rangeWeight(r,distance)*sat(s.opacity*s.cumulusDensity)*.98f;
        if(alpha<=1.f/255.f)continue;
        const Vec dir=d*(1.f/distance);
        const float pole=smooth((std::abs(dir.z)-.35f)/.55f);
        const float horizontal=std::sqrt(dir.x*dir.x+dir.y*dir.y);
        const Vec right=horizontal>.0001f?Vec{dir.y/horizontal,-dir.x/horizontal,0}:Vec{1,0,0};
        const Vec up=cross(right,dir);
        const float fog=cloudFogFactor(s,distance);
        const auto append=[&](unsigned index,Vec right,Vec up,float weight) {
            const float opacity=alpha*weight*(1.f+.25f*(1.f-weight));
            if(opacity>1.f/255.f&&count<out.cards.size())out.cards[count++]={p,right,up,opacity,distance,fog,index};
        };
        append(c.variant*Views+1,right*c.radius,up*(c.radius*c.height),1.f-pole);
        if(pole>0.f) {
            // Top/bottom tiles are horizontal world planes, not camera-yaw
            // billboards. Four seeded rotations preserve variety at zenith.
            constexpr Vec rotations[]={{1,0,0},{0,1,0},{-1,0,0},{0,-1,0}};
            const Vec rgt=rotations[c.turn];
            const Vec vertical=cross(rgt,{0,0,dir.z>=0.f?1.f:-1.f});
            append(c.variant*Views+(dir.z>=0.f?0:2),rgt*c.radius,vertical*c.radius,pole);
        }
    }
    std::sort(out.cards.begin(),out.cards.begin()+count,[](const Card& a,const Card& b){
        if(a.depth!=b.depth)return a.depth>b.depth;
        if(a.center.x!=b.center.x)return a.center.x<b.center.x;
        if(a.center.y!=b.center.y)return a.center.y<b.center.y;
        return a.index<b.index;
    });
    mesh.vertices.reserve(count*4);mesh.indices.reserve(count*6);
    for(std::size_t i=0;i<count;++i) {
        const auto& c=out.cards[i];const auto b=field.bounds[c.index];if(!b.x1)continue;
        const unsigned slot=FirstSlot+c.index,ox=slot%(AtlasSize/Tile)*Tile,oy=slot/(AtlasSize/Tile)*Tile;
        const auto start=std::uint16_t(mesh.vertices.size());
        for(int j=0;j<4;++j) {
            const float x=j&1?b.x1:b.x0,y=j&2?b.y1:b.y0;
            const float u=(x-1)/(Tile-2),w=(y-1)/(Tile-2);
            mesh.vertices.push_back({c.center+c.right*(2*u-1)+c.up*(1-2*w),(ox+x)/AtlasSize,(oy+y)/AtlasSize,0,c.alpha,c.fog});
        }
        for(int j:{0,2,1,1,2,3})mesh.indices.push_back(std::uint16_t(start+j));
    }
}
}
