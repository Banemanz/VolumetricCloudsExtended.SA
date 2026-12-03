#pragma once
#include "Canopy.hpp"
#include <type_traits>
#include <new>
#include <atomic>
#include <cstring>

// Continuous world-space density sampled on fixed world-axis lattices.
// Camera motion never translates or rotates the sampling planes.
namespace vc::banks {
constexpr int Width=128, Height=128, Depth=32;
constexpr int DetailWidth=256,DetailDepth=32;
static_assert((Width&(Width-1))==0&&(DetailWidth&(DetailWidth-1))==0);
// Fixed nested lattices; finer planes fade in rather than moving the
// coarser samples. Bricks bound overdraw and keep transparent ordering local.
constexpr std::size_t MaxVertices=44000;
constexpr int BrickSteps=32;
constexpr int OccupancyXY=16,OccupancyZ=8;
// Twice-periodic XY prefix sums: constant-time conservative AABB density
// rejection even across the seam of the tiled volume. Max sum 8192.
constexpr int OccupancySpan=2*OccupancyXY+1;
constexpr std::size_t OccupancyPrefixCount=OccupancySpan*OccupancySpan*(OccupancyZ+1);
constexpr float ReferenceStep=90.f; // opacity baked for this path length
struct Vertex {Vec pos;float u{},v{},w{},alpha{},fog{1.f};};
struct Mesh {std::vector<Vertex> vertices;std::vector<std::uint16_t> indices;int slices{};};
// Four corner positions and lattice attributes, no per-frame CPU lighting,
// UV, fog, opacity or projection. A VS2 program computes the same equations.
// A universally supported D3DCOLOR input carries one-hot RGB axis flags
// and a 3-level alpha parity code. Only 16 bytes per streamed vertex.
struct GpuVertex {Vec pos;std::uint32_t lattice;};
static_assert(sizeof(GpuVertex)==16);
inline std::uint32_t latticeCode(int axis,int i) {
    const std::uint32_t parity=i%4==0?255u:i%2==0?128u:0u;
    return (parity<<24)|(255u<<((2-axis)*8));
}
// Each contiguous source span belongs to one world brick. Bounds enclose
// every vertex in the span, even if some patches are omitted by occupancy.
struct VertexSpan {Vec lo,hi;std::uint32_t begin,end;};
struct VertexRange {
    std::uint32_t begin{},end{};
    std::uint32_t count() const{return end-begin;}
};
struct ClipPlane {
    // A positive homogeneous clip distance is visible; error includes
    // absolute terms of the original shader dot products, not just their
    // potentially cancelling difference.
    std::array<double,4> coefficient,absolute;
    bool mayIntersect(const VertexSpan& span) const {
        double maximum=coefficient[3],magnitude=absolute[3];
        const float lo[]={span.lo.x,span.lo.y,span.lo.z},hi[]={span.hi.x,span.hi.y,span.hi.z};
        for(int i=0;i<3;++i) {
            maximum+=coefficient[i]*(coefficient[i]>=0?hi[i]:lo[i]);
            magnitude+=absolute[i]*std::max(std::abs(lo[i]),std::abs(hi[i]));
        }
        // Leave ambiguous/boundary spans to hardware clipping. Cost of a
        // false positive is extra vertices; false negatives are unacceptable.
        return !std::isfinite(maximum)||!std::isfinite(magnitude)||maximum>=-(.001+1.e-5*magnitude);
    }
};
struct GpuMesh {
    std::vector<GpuVertex> vertices;
    std::vector<VertexSpan> spans;
    int slices{};
    // Opt-in only for an owned, unmodified renderer source mesh. The
    // streamer invalidates this flag when it swaps out the vertex bytes.
    bool cacheGeometry=false,geometryCached=false;
    std::array<float,24> geometryKey{};
    std::uint64_t geometryEpoch{},geometryHits{};
    std::size_t triangleCount() const{return std::size_t(slices)*2;}
    VertexRange rangeFor(const ClipPlane& plane) const {
        const auto count=std::uint32_t(vertices.size());
        if(spans.empty()||spans.front().begin!=0||spans.back().end!=count)return {0,count};
        // One contiguous range per pass, no draw-call multiplication or
        // reordering. Interior irrelevant spans remain harmlessly clipped.
        auto first=spans.begin(),last=spans.end();
        while(first!=last&&!plane.mayIntersect(*first))++first;
        if(first==last)return {};
        do{--last;}while(last!=first&&!plane.mayIntersect(*last));
        return {first->begin,last->end};
    }
};
inline int verticalSteps(const Settings& s) {
    const float base=s.cumulusDetail?16.f:20.f;
    return std::max(4,int(std::ceil((s.maxSpawnZ-s.minSpawnZ)/(base*4.f)))*4);
}
inline Vec latticeSpacing(const Settings& s) {
    const float base=s.cumulusDetail?16.f:20.f;
    const float xy=base*(s.cumulusDetail?1.f:clamp(s.sizeScale,1.f,1.125f));
    return {xy,xy,(s.maxSpawnZ-s.minSpawnZ)/verticalSteps(s)};
}
struct TextureOrigin {float u,v,tile,band;};
inline TextureOrigin textureOrigin(const Settings& s,const View& v,const canopy::Drift& drift) {
    const float tile=canopy::tileWorldSize(s);
    return {float(drift.x+std::floor(double(v.pos.x)/tile-drift.x)),
        float(drift.y+std::floor(double(v.pos.y)/tile-drift.y)),tile,s.maxSpawnZ-s.minSpawnZ};
}
struct Lod {
    float start{},end{};
    float billboard(float d) const {return end>start?smooth((d-start)/(end-start)):0.f;}
    float volume(float d) const {return 1.f-billboard(d);}
};
inline Lod lod(const Settings& s,const Range& r,bool available=true,float altitudeOffset=0.f) {
    if(!s.farBillboards||!available)return {r.end,r.end};
    // Upright impostors are progressively deferred when viewed steeply
    // from high altitude; preserve volume for those grazing the top.
    const float start=std::max({s.billboardStartDistance,r.end*s.billboardStartRatio,std::abs(altitudeOffset)*3.f});
    if(start>=r.end-1.f)return {r.end,r.end};
    return {start,std::min(r.end,start+std::max(350.f,r.end*.10f))};
}
// On the normal hybrid path the distant representation is an actual
// directional projection of the density, not an unrelated canopy plane.
// Player altitude changes the fidelity radius, never the cloud field.
inline Lod hybridLod(const Settings& s,const Range& r,float playerZ,float cameraZ) {
    const float offset=cameraZ-(s.minSpawnZ+s.maxSpawnZ)*.5f;
    const auto flight=lod(s,r,true,offset);
    if(!s.farBillboards)return flight;
    const float handover=canopy::handover(s,playerZ);
    // Start the transition at 65%, but ease the expensive radius growth
    // into it; the complementary directional proxy covers the remainder.
    // Full 3D flight distance is still reached exactly at canopy height.
    const float blend=handover*mix(.68f,1.f,handover);
    // Five atlas cells per tile: keep close rays in the actual volume.
    const float cell=canopy::tileWorldSize(s)/5.f;
    // Below the cloud deck the directional canopy already represents
    // every cloud, including overhead projections. Avoid rendering a
    // second volume across the whole sky. Grow a nearby volume only as
    // the player approaches the deck; 65% still begins the flight LOD.
    // Keep the pre-handover neighbourhood tied to the actual layer base.
    // Moving the flight handover lower should not grow ground-level 3D
    // work prematurely; there is already a matching directional proxy.
    const float startHeight=s.minSpawnZ*.25f,finishHeight=std::max(s.minSpawnZ,canopy::altitude(s)*canopy::HandoverRatio);
    const float climb=smooth((playerZ-startHeight)/std::max(1.f,finishHeight-startHeight));
    const float airborne=std::max(600.f,cell*.9f);
    const float groundStart=std::min(flight.start,airborne*climb);
    const float groundEnd=std::min(r.end,groundStart+mix(220.f,std::max(500.f,cell*.9f),climb));
    return {mix(groundStart,flight.start,blend),mix(groundEnd,flight.end,blend)};
}
// Far below the deck and nearly straight up, the exact vertical
// column integration is a better/cheaper directional approximation than
// nearby orthographic impostors. Fade it out BEFORE nearby 3D grows;
// never insert the old relief surface into the actual altitude handover.
inline float columnShare(const Settings& s,const View& view,float playerZ) {
    const float stop=s.minSpawnZ*.25f,start=stop*.5f;
    if(stop<=1.f)return 0.f;
    const float ground=1.f-smooth((std::max(playerZ,view.pos.z)-start)/std::max(1.f,stop-start));
    return ground*smooth((view.forward.z-.85f)/.13f);
}
// Long optical paths accumulate many surfaces; a squared edge taper makes
// the distant bank gradually dissolve instead of terminating in a bright ring.
inline float rangeWeight(const Range& r,float d) {const float f=distanceAlpha(r,d);return f*f;}
inline float random3(int x,int y,int z,int n,int nz,std::uint32_t seed) {
    return float(canopy::hash(canopy::wrap(x,n),canopy::wrap(y,n),seed^
        (std::uint32_t(canopy::wrap(z,nz))*0x9e3779b9u))>>8)*(1.f/16777216.f);
}
inline float noise3(float u,float v,float w,int n,int nz,std::uint32_t seed) {
    const float x=u*n,y=v*n,z=w*nz;
    const int i=int(std::floor(x)),j=int(std::floor(y)),k=int(std::floor(z));
    const float a=smooth(x-i),b=smooth(y-j),c=smooth(z-k);
    const auto plane=[&](int iz) {
        return mix(mix(random3(i,j,iz,n,nz,seed),random3(i+1,j,iz,n,nz,seed),a),
                   mix(random3(i,j+1,iz,n,nz,seed),random3(i+1,j+1,iz,n,nz,seed),a),b);
    };
    return mix(plane(k),plane(k+1),c);
}
struct Volume {
    // Unique support generation, even when a new bake reuses this address.
    // Only edited on bake/load, never in the render loop.
    inline static std::atomic<std::uint64_t> nextSupportRevision{0};
    std::uint64_t supportRevision{};
    int width{},depth{};
    std::array<std::array<std::uint8_t,OccupancyXY*OccupancyXY*OccupancyZ>,2> occupied{};
    std::array<std::array<std::uint16_t,OccupancyPrefixCount>,2> occupiedPrefix{};
    // One byte encodes all eight Z occupancy cells for any periodic XY
    // rectangle. Precomputed once; no per-frame prefix sum gathers.
    // Two weather endpoints plus their exact logical union.
    std::array<std::vector<std::uint8_t>,3> rectangleMask;
    static constexpr std::size_t RectangleCount=OccupancyXY*OccupancyXY*OccupancyXY*OccupancyXY;
    static std::size_t rectangleIndex(int x,int y,int width,int height) {
        return ((std::size_t(width-1)*OccupancyXY+height-1)*OccupancyXY+y)*OccupancyXY+x;
    }
    void buildRectangleMasks() {
        supportRevision=++nextSupportRevision;
        // The normal bake has clear density as a subset of overcast.
        // Check that invariant, rather than assuming it for future caches.
        // Avoid a redundant 64 KiB union table in that common case.
        bool subset=true;
        for(std::size_t i=0;i<occupied[0].size();++i)
            if(occupied[0][i]&&!occupied[1][i]){subset=false;break;}
        try {
            for(int layer=0;layer<3;++layer) {
                if(layer==2&&subset){rectangleMask[layer].clear();break;}
                rectangleMask[layer].assign(RectangleCount,0);
            }
        } catch(const std::bad_alloc&) {
            for(auto& table:rectangleMask)std::vector<std::uint8_t>().swap(table);
            return; // retain the exact prefix path on memory-starved devices
        }
        for(int layer=0;layer<3;++layer) {
            auto& table=rectangleMask[layer];
            if(table.empty())continue;
            for(int y=0;y<OccupancyXY;++y)for(int x=0;x<OccupancyXY;++x) {
                std::uint8_t m=0;
                for(int z=0;z<OccupancyZ;++z) {
                    const auto i=(z*OccupancyXY+y)*OccupancyXY+x;
                    if(layer==2?(occupied[0][i]||occupied[1][i]):occupied[layer][i])m|=1u<<z;
                }
                table[rectangleIndex(x,y,1,1)]=m;
            }
            for(int w=1;w<=OccupancyXY;++w)for(int h=1;h<=OccupancyXY;++h) {
                if(w==1&&h==1)continue;
                for(int y=0;y<OccupancyXY;++y)for(int x=0;x<OccupancyXY;++x) {
                    const auto m=w>1?
                        table[rectangleIndex(x,y,w-1,h)]|table[rectangleIndex((x+w-1)%OccupancyXY,y,1,h)]:
                        table[rectangleIndex(x,y,1,h-1)]|table[rectangleIndex(x,(y+h-1)%OccupancyXY,1,1)];
                    table[rectangleIndex(x,y,w,h)]=std::uint8_t(m);
                }
            }
        }
    }
    // Slice-level support, finer along the sampled axis than the 16x16x8
    // brick grid. Each texel plane has a row of bitmasks over the other
    // two coarse axes. Include the adjacent texels and the orthogonal
    // cell halo; zero is a proof that the whole filtered quad is empty.
    // This table is derived RAM, never part of the disk schematic.
    std::array<std::array<std::vector<std::uint16_t>,3>,2> planeSupport;
    bool planeClearSubset{};
    static constexpr int axisCells(int axis) {return axis==2?OccupancyZ:OccupancyXY;}
    int axisTexels(int axis) const {return axis==2?depth:width;}
    void buildPlaneSupport() {
        supportRevision=++nextSupportRevision;
        planeClearSubset=false;
        for(auto& layer:planeSupport)for(auto& table:layer)table.clear();
        if(width<OccupancyXY||depth<OccupancyZ||width%OccupancyXY||depth%OccupancyZ||
           pixels[0].size()!=std::size_t(width)*width*depth||pixels[1].size()!=pixels[0].size())return;
        try {
            for(int layer=0;layer<2;++layer)for(int a=0;a<3;++a) {
                const int j=(a+1)%3,k=(a+2)%3,na=axisTexels(a),nj=axisTexels(j),nk=axisTexels(k),
                    rows=axisCells(j),cols=axisCells(k),sj=nj/rows,sk=nk/cols;
                auto& table=planeSupport[layer][a];
                std::vector<std::uint16_t> exact(std::size_t(na)*rows);
                for(int i=0;i<na;++i)for(int r=0;r<rows;++r)for(int c=0;c<cols;++c) {
                    int pos[3]{};pos[a]=i;bool found=false;
                    for(int u=r*sj-1;u<=(r+1)*sj&&!found;++u) {
                        pos[j]=u;
                        for(int v=c*sk-1;v<=(c+1)*sk;++v) {
                            pos[k]=v;
                            if(pixels[layer][index(pos[0],pos[1],pos[2])].a){found=true;break;}
                        }
                    }
                    if(found)exact[std::size_t(i)*rows+r]|=std::uint16_t(1u<<c);
                }
                table.resize(exact.size());
                const auto addressed=[&](int i){return a==2?std::clamp(i,0,na-1):canopy::wrap(i,na);};
                for(int i=0;i<na;++i)for(int r=0;r<rows;++r)
                    table[std::size_t(i)*rows+r]=exact[std::size_t(addressed(i-1))*rows+r]|
                        exact[std::size_t(i)*rows+r]|exact[std::size_t(addressed(i+1))*rows+r];
            }
            planeClearSubset=true;
            for(int a=0;a<3;++a)for(std::size_t i=0;i<planeSupport[0][a].size();++i)
                if(planeSupport[0][a][i]&~planeSupport[1][a][i])planeClearSubset=false;
        } catch(const std::bad_alloc&) {
            for(auto& layer:planeSupport)for(auto& table:layer)std::vector<std::uint16_t>().swap(table);
        }
    }
    static std::size_t prefixIndex(int x,int y,int z) {
        return (std::size_t(z)*OccupancySpan+y)*OccupancySpan+x;
    }
    std::array<std::vector<canopy::Pixel>,2> pixels; // exact clear and overcast endpoints
    std::size_t index(int x,int y,int z) const {
        return (std::size_t(std::clamp(z,0,depth-1))*width+canopy::wrap(y,width))*width+canopy::wrap(x,width);
    }
    void build(const Settings& s,const canopy::Map& map) {
        width=s.cumulusDetail?DetailWidth:Width;
        depth=s.cumulusDetail?DetailDepth:Depth;
        const auto count=std::size_t(width)*width*depth;
        std::array<std::vector<float>,2> fields{std::vector<float>(count),std::vector<float>(count)};
        // A periodic mesoscale regime and oblique roll field determine the
        // local cloud family. Bake once per column, not once per voxel.
        struct Formation {float sheet,roll,scallop;};
        std::vector<Formation> formations(std::size_t(width)*width);
        const auto seed=std::uint32_t(s.seed);
        const float base=sat((canopy::altitude(s)-s.minSpawnZ)/std::max(1.f,s.maxSpawnZ-s.minSpawnZ));
        const float clearThreshold=canopy::threshold(s,0)+.026f,wetThreshold=canopy::threshold(s,1)+.026f;
        const auto macro=[&](float u,float v) {
            return .52f*map.sample(u,v)+.12f*(map.sample(u+.018f,v)+map.sample(u-.018f,v)
                +map.sample(u,v+.018f)+map.sample(u,v-.018f));
        };
        for(int y=0;y<width;++y)for(int x=0;x<width;++x) {
            const float u=(x+.5f)/width,v=(y+.5f)/width;
            // Local cross-wind wave packets and scalloped cloud cells.
            // Integer-periodic coordinates keep the world tile seamless;
            // a slow warp and regime avoid one repeated roll direction.
            const float bend=.12f*(canopy::noise(u,v,3,seed+731)-.5f);
            const float region=smooth((canopy::noise(u,v,3,seed+733)-.30f)/.40f);
            const float wave=canopy::noise(u+v+bend,2.f*(v-u),7,seed+735);
            const float cell=canopy::noise(2.f*(u+v),u-v-bend,7,seed+737);
            const float scallop=smooth((.58f-mix(wave,cell,region))/.38f);
            formations[std::size_t(y)*width+x]={
                smooth((canopy::noise(u,v,4,seed+727)-.32f)/.42f),
                canopy::noise(u+v,2.f*(v-u),5,seed+729),scallop};
        }
        const bool growing=wetThreshold<clearThreshold;
        // The canopy supplies broad coverage, not vertical extrusion of
        // every fine 2D detail. 3D billow noise distorts both shape and
        // footprint with height; dense cores have rounded, tapering tops.
        for(int z=1;z<depth-1;++z)for(int y=0;y<width;++y)for(int x=0;x<width;++x) {
            const float u=(x+.5f)/width,v=(y+.5f)/width,h=(z+.5f)/depth;
            const float n1=noise3(u,v,h,16,5,seed+711);
            const float n2=noise3(u,v,h,36,12,seed+713);
            const float n3=noise3(u,v,h,72,24,seed+715);
            const float warpU=u+.038f*(noise3(u,v,h,9,4,seed+719)-.5f);
            const float warpV=v+.038f*(noise3(u,v,h,9,4,seed+721)-.5f);
            const float broad=macro(warpU,warpV);
            // Lower, wide bases and rounded crowns instead of pillars.
            const float tower=smooth((broad-std::min(clearThreshold,wetThreshold)+.012f)/.20f);
            const float floor=base-.24f+.045f*(n1-.5f)+.035f*(1.f-tower);
            // Correlated strong coverage has deeper crowns, while the
            // low-coverage formations retain the smaller-scale silhouette.
            const float ceiling=base+.035f+.46f*tower+.18f*(n1-.5f)+.060f*(n2-.5f);
            const auto profile=formations[std::size_t(y)*width+x];
            // Shallow, elongated humilis/stratocumulus alternate with
            // rounded cumulus. Rain fills intervening low rolls and allows
            // deeper congestus-like crowns in the same world-space cores.
            // Both endpoints stay inside the previous envelope, keeping
            // empty-space culling conservative without adding overdraw.
            const float sheet=profile.sheet;
            // Erode only portions of shallow rolls and billow crowns,
            // preserving the mass of strong cores and the support budget.
            const float scallop=.043f*profile.scallop*mix(.45f,1.f,sheet);
            const float fairRoof=ceiling-.12f*sheet-.065f*(1.f-tower)*(1.f-profile.roll)-scallop;
            const float rainRoof=ceiling-.12f*sheet*(1.f-tower)-scallop;
            const float baseErosion=.052f*sheet*profile.scallop*(1.f-tower);
            const float bottom=smooth((h-floor-baseErosion)/.075f);
            const float topTaper=.065f*smooth((h-base+.01f)/.27f);
            // Erode weak edges with a billow-shaped detail octave instead
            // of coating the whole formation in uniform high-frequency fuzz.
            const float edgeDetail=(n3-.5f)*(.095f+.055f*(1.f-tower));
            const float f=broad+.29f*(n1-.5f)+.165f*(n2-.5f)+edgeDetail-topTaper;
            const auto i=(std::size_t(z)*width+y)*width+x;
            const float gap=sheet*(.036f*(1.f-profile.roll)+.009f*profile.scallop);
            fields[0][i]=bottom*smooth((fairRoof-h)/.075f)*smooth((f-gap-clearThreshold+.006f)/.065f);
            // Reduced/equal bad-weather density keeps the same profile
            // with its own threshold (including the disabled rain endpoint).
            const float roof=growing?rainRoof:fairRoof;
            const float erosion=growing?gap*smooth((h-base+.06f)/.20f):gap;
            fields[1][i]=bottom*smooth((roof-h)/.075f)*smooth((f-erosion-wetThreshold+.006f)/.065f);
        }
        // Release the formation scratch before allocating lighting columns.
        std::vector<Formation>().swap(formations);
        for(int weather=0;weather<2;++weather)shadeField(s,fields[weather],weather);
        canopy::matchTransparentLuminance(pixels);
        buildOccupancy();
    }
    // Lighting and extinction are separate: changing shadow settings never
    // changes which voxel is occupied, or the alpha used by the projections.
    void shadeField(const Settings& s,const std::vector<float>& dField,int weather) {
        const float base=sat((canopy::altitude(s)-s.minSpawnZ)/std::max(1.f,s.maxSpawnZ-s.minSpawnZ));
        pixels[weather].resize(dField.size());
        const float density=s.cumulusDensity*s.opacity*smooth(float(target(s,float(weather)))/30.f);
        // Reuse a scalar endpoint field for a short baked light integration.
        // This is a one-time CPU calculation, not a shader/raymarch at draw.
        const float xyStep=canopy::tileWorldSize(s)/width;
        const float zStep=(s.maxSpawnZ-s.minSpawnZ)/depth;
        const int lateralStep=std::max(1,int(std::round(35.f/std::max(1.f,xyStep))));
        const int riseStep=std::max(1,int(std::round(22.f/std::max(1.f,zStep))));
        // Walk contiguous rows in descending depth order. Every
        // column retains its accumulated optical thickness, but reads
        // and writes now follow the volume's native layout.
        const auto planeSize=std::size_t(width)*width;
        std::vector<float> columns(planeSize,0.f);
        const unsigned mask=unsigned(width-1);
        for(int z=depth-1;z>=0;--z) {
            const auto plane=[&](int dz) {
                return dField.data()+std::size_t(std::clamp(z+dz,0,depth-1))*planeSize;
            };
            const auto* here=plane(0);
            const auto* nearSky=plane(riseStep);
            const auto* farSky=plane(2*riseStep);
            const auto* above=plane(1);
            const auto* below=plane(-1);
            auto* out=pixels[weather].data()+std::size_t(z)*planeSize;
            const float crownHeight=.055f*smooth((float(z)/depth-base+.09f)/.28f);
            for(int y=0;y<width;++y)for(int x=0;x<width;++x) {
                const auto i=std::size_t(y)*width+x;
                const float d=here[i];
                if(d<=0.f){out[i]={255,255,255,0};continue;}
                // Both supported widths are powers of two. Wrap XY
                // by masking, and clamp Z once per slice above.
                const auto at=[&](const float* p,int dx,int dy) {
                    return p[std::size_t(unsigned(y+dy)&mask)*width+(unsigned(x+dx)&mask)];
                };
                // Integrate four short sky paths rather than cast one
                // permanent shadow toward an arbitrary compass bearing.
                // Average transmission (not density): open sides admit
                // light even if the opposite side touches a dense bank.
                const auto path=[&](int dx,int dy) {
                    const float tau=.85f*at(nearSky,dx,dy)+.65f*at(farSky,2*dx,2*dy);
                    // Bounded rational approximation to exp(-tau), with
                    // a slightly softer tail for indirect scattering.
                    return 1.f/(1.f+tau+.55f*tau*tau);
                };
                const float sky=.25f*(path(lateralStep,0)+path(-lateralStep,0)
                    +path(0,lateralStep)+path(0,-lateralStep));
                const float topDepth=(columns[i]+.25f*d)*zStep/90.f;
                const float zenith=std::exp(-.66f*topDepth);
                // Short diffuse paths brighten the exposed billows.
                // A broader, less strongly attenuated component gives
                // multiply scattered light inside sheltered cloud cores.
                const float multiple=std::exp(-.18f*topDepth)*(.72f+.28f*sky);
                const float illumination=.48f*zenith+.32f*sky+.20f*multiple;
                const float neighbours=.25f*(at(here,1,0)+at(here,-1,0)+at(here,0,1)+at(here,0,-1));
                const float localRelief=clamp(d-neighbours,-.35f,.35f);
                const float upperRelief=sat(below[i]-above[i]);
                const float rim=(1.f-d)*sky;
                const float crown=crownHeight*sky;
                const float shade=clamp(.985f+crown-s.cumulusContrast*(.86f*(1.f-illumination)
                    +.12f*d+.40f*localRelief-.10f*upperRelief)
                    +s.cumulusRimStrength*.075f*rim,.50f,1.f);
                // Reference alpha for 90m of cloud; individual slices
                // scale this by their actual path length.
                const float alpha=1.f-std::exp(-d*(.32f+.95f*d)*density);
                const auto gray=canopy::byte(shade*255.f);
                out[i]={gray,gray,gray,canopy::byte(alpha*255.f)};
                columns[i]+=d;
            }
        }
    }
    void buildOccupancy() {
        // Conservative block maximum including the one-texel filtering
        // halo, valid even when sampling across a periodic texture seam.
        for(int layer=0;layer<2;++layer)for(int z=0;z<OccupancyZ;++z)
            for(int y=0;y<OccupancyXY;++y)for(int x=0;x<OccupancyXY;++x) {
                std::uint8_t a=0;
                for(int k=z*depth/OccupancyZ-1;k<=(z+1)*depth/OccupancyZ;++k)
                    for(int j=y*width/OccupancyXY-1;j<=(y+1)*width/OccupancyXY;++j)
                        for(int i=x*width/OccupancyXY-1;i<=(x+1)*width/OccupancyXY;++i)
                            a=std::max(a,pixels[layer][index(i,j,k)].a);
                occupied[layer][(z*OccupancyXY+y)*OccupancyXY+x]=a;
            }
        for(int layer=0;layer<2;++layer) {
            auto& p=occupiedPrefix[layer];p.fill(0);
            const auto at=[&](int x,int y,int z){return int(p[prefixIndex(x,y,z)]);};
            for(int z=1;z<=OccupancyZ;++z)for(int y=1;y<OccupancySpan;++y)for(int x=1;x<OccupancySpan;++x) {
                const bool occupiedTexel=occupied[layer][((z-1)*OccupancyXY+(y-1)%OccupancyXY)*OccupancyXY+(x-1)%OccupancyXY]>0;
                p[prefixIndex(x,y,z)]=std::uint16_t(int(occupiedTexel)+at(x-1,y,z)+at(x,y-1,z)+at(x,y,z-1)
                    -at(x-1,y-1,z)-at(x-1,y,z-1)-at(x,y-1,z-1)+at(x-1,y-1,z-1));
            }
        }
        buildRectangleMasks();
        buildPlaneSupport();
    }
    struct CellRange {int first,last;}; // half-open, wrapped XY / clamped Z
    struct CellBox {std::array<CellRange,3> axis;};
    static CellRange cellsFromFloor(int a,int b,int axis) {
        const int n=axisCells(axis);
        if(axis==2)return {std::clamp(a,0,n-1),std::clamp(b,0,n-1)+1};
        const int count=std::min(b-a+1,n);
        a=canopy::wrap(a,n);return {a,a+count};
    }
    static CellRange cells(float lo,float hi,int axis) {
        const int n=axisCells(axis);
        return cellsFromFloor(int(std::floor(lo*n)),int(std::floor(hi*n)),axis);
    }
    // Query after coarse rejection, using the actual plane coordinate
    // rather than all texels in its coarse-axis cell. The three-slice
    // union covers linear or point filtering, including rounding at seams.
    bool planeOccupiedTexel(int a,int texel,const CellBox& box,float weather) const {
        if(planeSupport[0][a].empty()||planeSupport[1][a].empty())return true;
        const int j=(a+1)%3,k=(a+2)%3,n=axisTexels(a),rows=axisCells(j),cols=axisCells(k);
        const int i=a==2?std::clamp(texel,0,n-1):canopy::wrap(texel,n);
        const auto [ja,jb]=box.axis[j];const auto [ka,kb]=box.axis[k];
        const unsigned bits=(1u<<(kb-ka))-1u;
        const unsigned shifted=bits<<ka,mask=(shifted|(shifted>>cols))&((1u<<cols)-1u);
        const auto offset=std::size_t(i)*rows;
        const auto* clear=planeSupport[0][a].data()+offset;
        const auto* wet=planeSupport[1][a].data()+offset;
        const auto scan=[&](const std::uint16_t* data) {
            for(int r=ja;r<jb;++r)if(data[r&(rows-1)]&mask)return true;
            return false;
        };
        const bool useWet=weather>.001f;
        return (weather<.999f&&(!useWet||!planeClearSubset)&&scan(clear))||(useWet&&scan(wet));
    }
    bool planeOccupied(int a,float uv,const CellBox& box,float weather) const {
        return planeOccupiedTexel(a,int(std::floor(uv*axisTexels(a))),box,weather);
    }
    // 0..255: conservative occupied Z cells; 256: allocation fallback.
    // The same lookup that rejects an empty slice also supplies its vertical
    // silhouette envelope, without scanning texels or querying more boxes.
    unsigned rectangleBits(const CellBox& box,float weather) const {
        const auto [xa,xb]=box.axis[0];
        const auto [ya,yb]=box.axis[1];
        const auto [za,zb]=box.axis[2];
        const bool clear=weather<.999f,wet=weather>.001f;
        if(!clear&&!wet)return 0;
        const auto& table=rectangleMask[clear&&wet&&!rectangleMask[2].empty()?2:wet?1:0];
        if(table.empty())return 256;
        return table[rectangleIndex(xa,ya,xb-xa,yb-ya)]&((1u<<zb)-(1u<<za));
    }
    bool potentiallyOccupied(const CellBox& box,float weather) const {
        const auto bits=rectangleBits(box,weather);
        if(bits!=256)return bits!=0;
        const auto [xa,xb]=box.axis[0];
        const auto [ya,yb]=box.axis[1];
        const auto [za,zb]=box.axis[2];
        const auto count=[&](int layer) {
            const auto& p=occupiedPrefix[layer];
            const auto at=[&](int x,int y,int z){return int(p[prefixIndex(x,y,z)]);};
            const auto area=[&](int z){return at(xb,yb,z)-at(xa,yb,z)-at(xb,ya,z)+at(xa,ya,z);};
            return area(zb)-area(za);
        };
        return (weather<.999f&&count(0)>0)||(weather>.001f&&count(1)>0);
    }
    bool potentiallyOccupied(float u0,float v0,float w0,float u1,float v1,float w1,float weather) const {
        if(w1<0.f||w0>1.f)return false;
        return potentiallyOccupied({{cells(u0,u1,0),cells(v0,v1,1),cells(w0,w1,2)}},weather);
    }
    // Share the eight addressed texels between luminance and alpha. The
    // atlas integrator can skip luminance for a rounded-to-zero alpha sample.
    // Preserve the old trilinear operation order and wrap/clamp semantics.
    template<bool OpticalOnly=false>
    canopy::Pixel sample(int layer,float u,float v,float w) const {
        if(!width||pixels[layer].empty())return {};
        const float x=canopy::fract(u)*width-.5f,y=canopy::fract(v)*width-.5f,z=sat(w)*depth-.5f;
        const int ix=int(std::floor(x)),iy=int(std::floor(y)),iz=int(std::floor(z));
        const float a=x-ix,b=y-iy,c=z-iz;
        const int x0=ix<0?width-1:ix,x1=ix+1==width?0:ix+1;
        const int y0=iy<0?width-1:iy,y1=iy+1==width?0:iy+1;
        const int z0=std::max(0,iz),z1=std::min(depth-1,iz+1);
        const auto* tex=pixels[layer].data();
        const auto row=[&](int yy,int zz) {return tex+(std::size_t(zz)*width+yy)*width;};
        const auto* p00=row(y0,z0);const auto* p10=row(y1,z0);
        const auto* p01=row(y0,z1);const auto* p11=row(y1,z1);
        const auto interp=[&](auto member) {
            const auto line=[&](const canopy::Pixel* p) {return mix(float(p[x0].*member),float(p[x1].*member),a);};
            return canopy::byte(mix(mix(line(p00),line(p10),b),mix(line(p01),line(p11),b),c));
        };
        const auto alpha=interp(&canopy::Pixel::a);
        if constexpr(OpticalOnly)if(!alpha)return {255,255,255,0};
        const auto g=interp(&canopy::Pixel::r);
        return {g,g,g,alpha};
    }
};
// The bank lighting is intentionally independent of the existing canopy.
// SA applies a further colour filter after RenderEffects (particularly strong
// at dawn); reserve headroom instead of painting every dense top near 255.
inline RGB bankLight(const canopy::Light& l,const weather::State& w) {
    if(w.flash)return l.bright;
    const float lowSun=l.day*(1.f-smooth((l.sun.z-.06f)/.44f));
    const float gain=1.f-l.day*.10f-lowSun*.18f;
    return scaleRGB(l.bright,gain);
}
// Every ray uses its dominant world axis, with a continuous optical
// weight split near diagonals. No camera-facing shells, and no hard axis
// switch when the eye crosses the diagonal. The planes themselves are
// immutable in world space, including during translation.
inline float component(Vec v,int a) {return a==0?v.x:a==1?v.y:v.z;}
inline void setComponent(Vec& v,int a,float x) {if(a==0)v.x=x;else if(a==1)v.y=x;else v.z=x;}
inline Vec axisWeights(Vec delta) {
    const float x=std::abs(delta.x),y=std::abs(delta.y),z=std::abs(delta.z);
    const float m=std::max({x,y,z, .001f});
    Vec w{smooth((x/m-.80f)/.20f),smooth((y/m-.80f)/.20f),smooth((z/m-.80f)/.20f)};
    const float sum=w.x+w.y+w.z;return sum>0.f?w*(1.f/sum):Vec{};
}
inline float planeWeight(int i,float step,float d) {
    const float fine=1.f-smooth((d-140.f)/300.f);
    const float coarse=smooth((d-620.f)/680.f);
    // Sum of fine/middle/coarse optical path lengths is constant even
    // during LOD blends. Coarse planes are an exact subset of fine ones.
    return step*(fine+(i%2==0?2.f*(1.f-fine)*(1.f-coarse):0.f)+
        (i%4==0?4.f*(1.f-fine)*coarse:0.f));
}
struct Brick {
    std::array<int,3> first,last; // half-open world lattice intervals
    Vec lo,hi;
    float nearest{}; // squared radial bound
    unsigned axes{}; // conservative eligible plane-axis mask
};
inline Brick bounds(std::array<int,3> a,std::array<int,3> b,Vec step,Vec origin,Vec eye) {
    Brick out{a,b,{},{},0};
    for(int axis=0;axis<3;++axis) {
        const float l=component(origin,axis)+a[axis]*component(step,axis),
            h=component(origin,axis)+b[axis]*component(step,axis),e=component(eye,axis);
        setComponent(out.lo,axis,l);setComponent(out.hi,axis,h);
        const float n=std::max({l-e,e-h,0.f});
        out.nearest+=n*n;
    }
    return out;
}
inline bool visible(const Brick& b,const View& v,float wx,float wy) {
    const Vec center=(b.lo+b.hi)*.5f-v.pos,half=(b.hi-b.lo)*.5f;
    const auto outside=[&](Vec n) {
        return dot(center,n)+std::abs(n.x)*half.x+std::abs(n.y)*half.y+std::abs(n.z)*half.z<-.02f;
    };
    return !outside(v.forward)&&!outside(v.forward*wx+v.right)&&!outside(v.forward*wx-v.right)
        &&!outside(v.forward*wy+v.up)&&!outside(v.forward*wy-v.up);
}
inline unsigned axisMask(const Brick& b,Vec eye) {
    const Vec lo=b.lo-eye,hi=b.hi-eye;
    const Vec minimum{std::max({lo.x,-hi.x,0.f}),std::max({lo.y,-hi.y,0.f}),std::max({lo.z,-hi.z,0.f})};
    const Vec maximum{std::max(std::abs(lo.x),std::abs(hi.x)),std::max(std::abs(lo.y),std::abs(hi.y)),std::max(std::abs(lo.z),std::abs(hi.z))};
    return unsigned(maximum.x>=std::max(minimum.y,minimum.z)*.80f)
        |(unsigned(maximum.y>=std::max(minimum.x,minimum.z)*.80f)<<1)
        |(unsigned(maximum.z>=std::max(minimum.x,minimum.y)*.80f)<<2);
}
// The nearest corner minimizes both rejection metrics. For the rare
// corner inside the 8m interior exclusion, retain the original predicate
// for the other corners. Squared distance keeps the original XYZ sum.
inline Vec closestCornerDelta(Vec lo,Vec hi) {
    return {std::abs(lo.x)<=std::abs(hi.x)?lo.x:hi.x,
        std::abs(lo.y)<=std::abs(hi.y)?lo.y:hi.y,
        std::abs(lo.z)<=std::abs(hi.z)?lo.z:hi.z};
}
template<int a>
inline float angularThreshold(Vec closest) {
    constexpr int j=(a+1)%3,k=(a+2)%3;
    return .799999f*std::max({std::abs(component(closest,j)),std::abs(component(closest,k)),.001f});
}
template<int a>
inline bool planeCandidate(Vec closest,Vec deltaLo,Vec deltaHi,float axisDelta,float minAngularDistance,float limitSq) {
    constexpr int j=(a+1)%3,k=(a+2)%3;
    const float axisDistance=std::abs(axisDelta);
    // Comparing axisDistance to .799999*itself is always true.
    if(axisDistance<minAngularDistance)return false;
    setComponent(closest,a,axisDelta);
    const float d2=dot(closest,closest);
    if(d2>limitSq)return false;
    if(d2>63.98f)return true;
    for(int q=0;q<4;++q) {
        Vec p=deltaLo;setComponent(p,a,axisDelta);
        if(q&1)setComponent(p,j,component(deltaHi,j));
        if(q&2)setComponent(p,k,component(deltaHi,k));
        const float maxDistance=std::max({std::abs(p.x),std::abs(p.y),std::abs(p.z),.001f});
        const float q2=dot(p,p);
        if(axisDistance>=.799999f*maxDistance&&q2<=limitSq&&q2>63.98f)return true;
    }
    return false;
}
inline void clearSourceMesh(Mesh& m) {
    m.vertices.clear();m.indices.clear();m.slices=0;
}
inline void clearSourceMesh(GpuMesh& m) {
    m.vertices.clear();m.spans.clear();m.slices=0;m.geometryCached=false;
}
template<bool Fast=true,class MeshType>
inline void buildMesh(MeshType& m,const Settings& s,const View& view,const Range& r,
                      const canopy::Drift& drift,float wx,float wy,const Volume* volume=nullptr,
                      float weather=0.f,bool billboardAvailable=true,bool tighten=true,bool precise=true,const Lod* sharedLod=nullptr) {
    using OutputVertex=typename decltype(m.vertices)::value_type;
    constexpr bool gpu=std::is_same_v<OutputVertex,GpuVertex>;
    const float band=s.maxSpawnZ-s.minSpawnZ;
    if(!s.hybridClouds||!s.targetProcClouds||r.end<5.f||band<1.f||
       !std::isfinite(wx)||!std::isfinite(wy)||wx<=0||wy<=0||wx>10.f||wy>10.f){clearSourceMesh(m);return;}
    const auto levels=sharedLod?*sharedLod:lod(s,r,billboardAvailable,view.pos.z-(s.minSpawnZ+s.maxSpawnZ)*.5f);
    if(view.pos.z<s.minSpawnZ-levels.end||view.pos.z>s.maxSpawnZ+levels.end){clearSourceMesh(m);return;}
    const float base=s.cumulusDetail?16.f:20.f;
    const int nz=verticalSteps(s);
    const Vec step=latticeSpacing(s),origin{0,0,s.minSpawnZ};
    const float brickSize=BrickSteps*step.x;
    const auto radiusSquared=[](float distance){const float limit=distance+.01f;return limit*limit;};
    const float outerLimitSq=radiusSquared(levels.end),middleLimitSq=radiusSquared(std::min(levels.end,1300.f)),
        innerLimitSq=radiusSquared(std::min(levels.end,440.f));
    const auto tex=textureOrigin(s,view,drift);
    const float tile=tex.tile,uOffset=tex.u,vOffset=tex.v;
    const int x0=int(std::floor((view.pos.x-levels.end)/brickSize)),x1=int(std::floor((view.pos.x+levels.end)/brickSize));
    const int y0=int(std::floor((view.pos.y-levels.end)/brickSize)),y1=int(std::floor((view.pos.y+levels.end)/brickSize));
    const auto uvCoord=[&](float p,int a){
        return a==0?p/tile-uOffset:a==1?p/tile-vOffset:(p-origin.z)/band;
    };
    // The lattice is shared across all bricks. Quantize each edge and
    // plane once, not once per intersecting cell. Keep the exact original
    // floating-point expressions (no reciprocal approximation).
    struct PlaneSample {float position,uv;int coarse,texel;};
    struct AxisSamples {
        int first{};
        std::vector<PlaneSample> centers;
        std::vector<int> edges;
    };
    static thread_local std::array<AxisSamples,3> lattice;
    // A bounded cache for coarse root bricks. It stores only exact density
    // support (not camera-dependent alpha, geometry, culling or order).
    // Small drift updates normally keep quantized texture bins unchanged.
    struct RootSupport {
        std::uint64_t epoch{};
        int occupied=-1;
        std::array<std::uint16_t,3*BrickSteps> planes;
    };
    static thread_local std::vector<RootSupport> rootSupport;
    static thread_local std::uint64_t supportEpoch=0,revision=0;
    static thread_local const Volume* previousVolume=nullptr;
    static thread_local unsigned previousWeather=0;
    static thread_local bool previousPrecise=false;
    bool cacheValid=false;
    // A growing cloud field typically has clear support wholly inside
    // rain support, at both rectangle and fine-slice resolution. Then the
    // mixed support is *exactly* the wet support: keep the root and vertex
    // caches hot when the texture lerp reaches or leaves the rain endpoint.
    // Reverse-density and allocation fallback paths retain their union.
    if constexpr(Fast)if(volume&&weather>.001f&&volume->planeClearSubset&&
        !volume->rectangleMask[1].empty()&&volume->rectangleMask[2].empty())weather=1.f;
    const unsigned weatherMask=(weather<.999f?1u:0u)|(weather>.001f?2u:0u);
    const int rootsX=x1-x0+1,rootsY=y1-y0+1,rootsZ=(nz+BrickSteps/2-1)/(BrickSteps/2);
    if constexpr(Fast)if(volume) {
        bool stable=previousVolume==volume&&revision==volume->supportRevision&&
            previousWeather==weatherMask&&previousPrecise==precise;
        const int first[]={x0*BrickSteps,y0*BrickSteps,0},last[] ={(x1+1)*BrickSteps,(y1+1)*BrickSteps,nz};
        for(int a=0;a<3;++a) {
            auto& axis=lattice[a];
            const int count=last[a]-first[a],cells=Volume::axisCells(a),texels=volume->axisTexels(a);
            const float start=component(origin,a),spacing=component(step,a);
            stable=stable&&axis.first==first[a]&&axis.centers.size()==std::size_t(count);
            axis.first=first[a];
            axis.centers.resize(count);axis.edges.resize(std::size_t(count)+1);
            for(int j=0;j<=count;++j) {
                const int i=first[a]+j;
                const int edge=int(std::floor(uvCoord(start+i*spacing,a)*cells));
                stable=stable&&axis.edges[j]==edge;
                axis.edges[j]=edge;
                if(j==count)break;
                const float position=start+(i+.5f)*spacing,uv=uvCoord(position,a);
                const int coarse=int(std::floor(uv*cells)),texel=int(std::floor(uv*texels));
                stable=stable&&axis.centers[j].coarse==coarse&&axis.centers[j].texel==texel;
                axis.centers[j]={position,uv,coarse,texel};
            }
        }
        previousVolume=volume;revision=volume->supportRevision;previousWeather=weatherMask;previousPrecise=precise;
        if(!stable)++supportEpoch;
        const auto n=std::size_t(rootsX)*rootsY*rootsZ;
        // Limit the optional cache to ~0.8 MiB. Larger custom draw ranges
        // still render exactly the same via the direct occupancy path.
        if(n<=4096&&supportEpoch!=0&&volume->supportRevision!=0) {
            try {rootSupport.resize(n);cacheValid=true;}
            catch(const std::bad_alloc&) {rootSupport.clear();}
        }
    }
    // An unmoving camera need not rebuild geometry just because wind,
    // weather interpolation or lighting uniforms change. Reuse only when
    // every camera/geometry parameter AND quantized support bin agrees.
    // All per-frame shader uniforms are still updated by the caller.
    std::array<float,24> geometryKey{};
    const auto geometryEpoch=volume?supportEpoch:0;
    bool rememberGeometry=false;
    if constexpr(Fast&&gpu)if(m.cacheGeometry&&(!volume||volume->supportRevision)) {
        geometryKey={view.pos.x,view.pos.y,view.pos.z,view.right.x,view.right.y,view.right.z,
            view.up.x,view.up.y,view.up.z,view.forward.x,view.forward.y,view.forward.z,
            wx,wy,levels.end,step.x,step.y,step.z,origin.z,band,base,float(tighten),float(volume!=nullptr),float(precise)};
        rememberGeometry=true;
        if(m.geometryCached&&m.geometryEpoch==geometryEpoch&&
           std::memcmp(m.geometryKey.data(),geometryKey.data(),sizeof(geometryKey))==0) {
            ++m.geometryHits;return;
        }
    }
    clearSourceMesh(m);
    const auto rootEntry=[&](const Brick& b)->RootSupport* {
        if constexpr(!Fast)return nullptr;
        if(!cacheValid||b.last[0]-b.first[0]!=BrickSteps||b.last[1]-b.first[1]!=BrickSteps||
           b.first[2]%(BrickSteps/2)||b.last[2]!=std::min(b.first[2]+BrickSteps/2,nz))return nullptr;
        const auto x=b.first[0]/BrickSteps-x0,y=b.first[1]/BrickSteps-y0,z=b.first[2]/(BrickSteps/2);
        auto& entry=rootSupport[(std::size_t(z)*rootsY+y)*rootsX+x];
        if(entry.epoch!=supportEpoch) {
            entry.epoch=supportEpoch;entry.occupied=-1;entry.planes.fill(0xFFFFu);
        }
        return &entry;
    };
    const auto cellBox=[&](const Brick& b) {
        Volume::CellBox box{};
        for(int a=0;a<3;++a) {
            if constexpr(Fast) {
                const auto& axis=lattice[a];
                box.axis[a]=Volume::cellsFromFloor(axis.edges[b.first[a]-axis.first],axis.edges[b.last[a]-axis.first],a);
            } else box.axis[a]=Volume::cells(uvCoord(component(b.lo,a),a),uvCoord(component(b.hi,a),a),a);
        }
        return box;
    };
    const auto occupied=[&](const Brick& b) {
        if(!volume)return true;
        if constexpr(Fast) {
            if(uvCoord(b.hi.z,2)<0.f||uvCoord(b.lo.z,2)>1.f)return false;
            auto* entry=rootEntry(b);
            if(entry&&entry->occupied>=0)return entry->occupied!=0;
            const bool result=volume->potentiallyOccupied(cellBox(b),weather);
            if(entry)entry->occupied=result;
            return result;
        } else return volume->potentiallyOccupied(uvCoord(b.lo.x,0),uvCoord(b.lo.y,1),uvCoord(b.lo.z,2),
            uvCoord(b.hi.x,0),uvCoord(b.hi.y,1),uvCoord(b.hi.z,2),weather);
    };
    const std::array<Vec,5> planes{view.forward,view.forward*wx+view.right,view.forward*wx-view.right,
        view.forward*wy+view.up,view.forward*wy-view.up};
    std::array<Vec,5> absPlanes{};
    for(int i=0;i<5;++i)absPlanes[i]={std::abs(planes[i].x),std::abs(planes[i].y),std::abs(planes[i].z)};
    const auto inView=[&](const Brick& b){
        const Vec center=(b.lo+b.hi)*.5f-view.pos,half=(b.hi-b.lo)*.5f;
        for(int i=0;i<5;++i)if(dot(center,planes[i])+dot(half,absPlanes[i])<-.02f)return false;
        return true;
    };
    // Reuse scratch allocations on the render thread, including on the
    // legacy backend. No per-frame allocation after the peak capacity.
    static thread_local std::vector<Brick> bricks,parents;
    bricks.clear();parents.clear();
    if(bricks.capacity()<512)bricks.reserve(512);
    if(parents.capacity()<384)parents.reserve(384);
    const auto closer=[](const Brick& a,const Brick& b) {
        return a.nearest!=b.nearest?a.nearest<b.nearest:a.first<b.first;
    };
    // Split only nearby bricks: identical planes and lattice phase on both
    // sides of subdivision. The smaller patches resolve angular weighting
    // and fog accurately where they subtend a large screen area.
    const auto collect=[&](auto&& self,Brick b,bool pretested)->void {
        if(!pretested&&(b.nearest>=levels.end*levels.end||!inView(b)))return;
        if((!pretested||!Fast)&&!occupied(b))return;
        const int n=std::max({b.last[0]-b.first[0],b.last[1]-b.first[1],b.last[2]-b.first[2]});
        b.axes=axisMask(b,view.pos);
        // Diagonal views need finer patches so alpha interpolation doesn't
        // reveal an axis boundary. The dominant-axis interior is cheaper.
        const float splitFactor=(b.axes&(b.axes-1))?2.25f:.85f;
        if(n>4 && b.nearest < float(n*n)*base*base*splitFactor) {
            std::array<Brick,8> children{};int count=0;
            std::array<int,3> mid{};
            for(int a=0;a<3;++a)mid[a]=(b.first[a]+b.last[a])/2;
            for(int mask=0;mask<8;++mask) {
                auto lo=b.first,hi=b.last;
                for(int a=0;a<3;++a)if(mask&(1<<a))lo[a]=mid[a];else hi[a]=mid[a];
                if(lo[0]>=hi[0]||lo[1]>=hi[1]||lo[2]>=hi[2])continue;
                children[count++]=bounds(lo,hi,step,origin,view.pos);
            }
            // Finish each cell before another parent. Parent/sibling sort
            // preserves ordering for shared rays through unequal-sized cells.
            for(int j=1;j<count;++j)for(int k=j;k>0&&closer(children[k],children[k-1]);--k)
                std::swap(children[k],children[k-1]);
            for(int j=0;j<count;++j)self(self,children[j],false);
        } else bricks.push_back(b);
    };

    // Root grid intervals are shared by every vertical brick in a column.
    // Skip entire XY columns outside the radial bound and compute their
    // endpoints only once. Keep the same XYZ accumulation and sort keys.
    struct RootInterval {int first,last;float lo,hi,nearestSq;};
    const auto rootInterval=[](int first,int last,float step,float origin,float eye) {
        const float lo=origin+first*step,hi=origin+last*step;
        const float n=std::max({lo-eye,eye-hi,0.f});
        return RootInterval{first,last,lo,hi,n*n};
    };
    static thread_local std::vector<RootInterval> rootZ;
    rootZ.clear();
    for(int z=0;z<nz;z+=BrickSteps/2)
        rootZ.push_back(rootInterval(z,std::min(z+BrickSteps/2,nz),step.z,origin.z,view.pos.z));
    const float endSq=levels.end*levels.end;
    for(int y=y0;y<=y1;++y) {
        const auto by=rootInterval(y*BrickSteps,(y+1)*BrickSteps,step.y,origin.y,view.pos.y);
        for(int x=x0;x<=x1;++x) {
            const auto bx=rootInterval(x*BrickSteps,(x+1)*BrickSteps,step.x,origin.x,view.pos.x);
            const float horizontalNearest=bx.nearestSq+by.nearestSq;
            if(horizontalNearest>=endSq)continue;
            for(const auto& bz:rootZ) {
                const float nearest=horizontalNearest+bz.nearestSq;
                if(nearest>=endSq)continue;
                const Brick b{{bx.first,by.first,bz.first},{bx.last,by.last,bz.last},
                    {bx.lo,by.lo,bz.lo},{bx.hi,by.hi,bz.hi},nearest};
                if(inView(b)) {
                    // Empty root bricks cannot contribute any fragment.
                    // Reject before sorting, not after entering recursion.
                    if constexpr(Fast)if(!occupied(b))continue;
                    parents.push_back(b);
                }
            }
        }
    }
    // Sibling grid boxes along a shared ray have a monotonic nearest bound.
    // Sorting siblings recursively keeps whole spatial cells in order.
    // Only intersecting planes inside the diagonal crossfade are approximate.
    std::sort(parents.begin(),parents.end(),closer);
    for(const auto& b:parents)collect(collect,b,true);
    // A patch's rectangle is entirely defined by its parent brick, axis
    // and plane position. Sort compact keys directly; no pointer chasing.
    struct Patch {float depth,position;unsigned axisMask;int plane;};
    std::array<Patch,3*BrickSteps> patches;
    for(const auto& b:bricks) {
        std::size_t patchCount=0;
        const auto spanStart=std::uint32_t(m.vertices.size());
        const bool trim=tighten&&volume&&!s.cumulusDetail&&b.nearest>=1300.f*1300.f;
        const int stride=b.nearest>=1300.f*1300.f?4:b.nearest>=440.f*440.f?2:1;
        // Two axes of the occupancy box are constant across every slice.
        // Compute them once, respecting the same division and floor as the
        // original query; only the sliced axis changes inside the loop.
        Volume::CellBox box{};
        if(volume)box=cellBox(b);
        auto* entry=rootEntry(b);
        // Independent closest corner coordinates minimize both squared distance
        // and the dominant-axis threshold for every plane in this brick.
        const Vec deltaLo=b.lo-view.pos,deltaHi=b.hi-view.pos;
        const Vec closest=closestCornerDelta(deltaLo,deltaHi);
        const Vec center=(b.lo+b.hi)*.5f-view.pos;
        const auto collectAxis=[&](auto axis) {
            constexpr int a=decltype(axis)::value;
            if(!(b.axes&(1u<<a)))return;
            const float eyeAxis=component(view.pos,a),axisOrigin=component(origin,a),axisStep=component(step,a);
            const float minAngularDistance=angularThreshold<a>(closest);
            constexpr int j=(a+1)%3,k=(a+2)%3;
            const float otherMax=std::max({std::abs(component(deltaLo,j)),std::abs(component(deltaHi,j)),
                                          std::abs(component(deltaLo,k)),std::abs(component(deltaHi,k))});
            int i=b.first[a];const int rem=((i%stride)+stride)%stride;if(rem)i+=stride-rem;
            // Adjacent world planes often land in the same baked occupancy cell.
            // Other dimensions and active weather endpoints are constant here.
            int lastCell=-1,lastTexel=std::numeric_limits<int>::min();bool lastOccupied=false,lastFine=true;unsigned lastBits=256;
            for(;i<b.last[a];i+=stride) {
                // A single lattice plane at the center of its finest cell.
                // Neither its position nor the density UV depends on the eye.
                const PlaneSample* sample=nullptr;
                if constexpr(Fast)if(volume)sample=&lattice[a].centers[i-lattice[a].first];
                const float plane=sample?sample->position:axisOrigin+(i+.5f)*axisStep;
                const float limitSq=i%4==0?outerLimitSq:i%2==0?middleLimitSq:innerLimitSq;
                // Reject against the camera BEFORE consulting texture support.
                if constexpr(Fast)if(!planeCandidate<a>(closest,deltaLo,deltaHi,plane-eyeAxis,minAngularDistance,limitSq))continue;
                const float uv=volume?(sample?sample->uv:uvCoord(plane,a)):0.f;
                if(volume&&a==2&&(uv<0.f||uv>1.f))continue;
                unsigned bits=256;
                std::uint16_t* cached=entry?&entry->planes[a*BrickSteps+i-b.first[a]]:nullptr;
                // On cache hits no rectangle/fine-mask reads at all.
                if(cached&&*cached!=0xFFFFu) {
                    bits=*cached;if(!bits)continue;
                } else {
                    if(volume) {
                        const auto cell=sample?Volume::cellsFromFloor(sample->coarse,sample->coarse,a):Volume::cells(uv,uv,a);
                        if(lastCell!=cell.first) {
                            auto query=box;query.axis[a]=cell;
                            lastBits=volume->rectangleBits(query,weather);
                            lastOccupied=lastBits==256?volume->potentiallyOccupied(query,weather):lastBits!=0;
                            lastCell=cell.first;
                        }
                        if(!lastOccupied){if(cached)*cached=0;continue;}
                        bits=lastBits;
                    }
                    if(!Fast&&!planeCandidate<a>(closest,deltaLo,deltaHi,plane-eyeAxis,minAngularDistance,limitSq))continue;
                    if(precise&&volume) {
                        const int texel=sample?sample->texel:int(std::floor(uv*volume->axisTexels(a)));
                        if(lastTexel!=texel) {
                            lastFine=volume->planeOccupiedTexel(a,texel,box,weather);
                            lastTexel=texel;
                        }
                        if(!lastFine){if(cached)*cached=0;continue;}
                    }
                    if(cached)*cached=std::uint16_t(bits);
                }
                {
                    Vec middle=center;
                    // Retain the original (lo+hi)*.5 expression for exact depth ordering.
                    setComponent(middle,a,(plane+plane)*.5f-eyeAxis);
                    // Trim the upper/lower empty slab only on far, fully
                    // dominant vertical slices. Fixed-function interpolation
                    // varies least here; near/diagonal/quality paths are unchanged.
                    const unsigned zMask=trim&&a!=2&&bits!=256&&otherMax<=std::abs(plane-eyeAxis)*.8f?bits:0;
                    patches[patchCount++]={dot(middle,middle),plane,unsigned(a)|(zMask<<2),i};
                }
            }
        };
        collectAxis(std::integral_constant<int,0>{});
        collectAxis(std::integral_constant<int,1>{});
        collectAxis(std::integral_constant<int,2>{});
        const auto less=[](const Patch& a,const Patch& b){
            return a.depth!=b.depth?a.depth<b.depth:(a.axisMask&3)!=(b.axisMask&3)?(a.axisMask&3)<(b.axisMask&3):a.plane<b.plane;
        };
        const auto end=patches.begin()+patchCount;
        if constexpr(Fast) {
            // Most distant bricks have one eligible axis; their planes
            // arrive in monotonic depth order. Compare the full original
            // tie-breaking key, so rounding ties never reverse ordering.
            if(!std::is_sorted(patches.begin(),end,less)) {
                if(std::is_sorted(patches.begin(),end,[&](const Patch& a,const Patch& b){return less(b,a);}))
                    std::reverse(patches.begin(),end);
                else std::sort(patches.begin(),end,less);
            }
        } else std::sort(patches.begin(),end,less);
        for(std::size_t index=0;index<patchCount;++index) {
            const auto& patch=patches[index];
            if(m.vertices.size()+4>MaxVertices)break;
            const auto offset=std::uint16_t(m.vertices.size());
            const int a=patch.axisMask&3,j=(a+1)%3,k=(a+2)%3,i=patch.plane;
            const unsigned zMask=patch.axisMask>>2;
            const auto code=latticeCode(a,i);
            Vec lower=b.lo,upper=b.hi;
            if(zMask) {
                int low=0,high=OccupancyZ;
                while(!(zMask&(1u<<low)))++low;
                while(!(zMask&(1u<<(high-1))))--high;
                // A conservative halo in the occupancy table already
                // covers trilinear filtering. Extra padding covers float UVs.
                constexpr float pad=.08f;
                lower.z=std::max(lower.z,origin.z+band*low/OccupancyZ-pad);
                upper.z=std::min(upper.z,origin.z+band*high/OccupancyZ+pad);
            }
            setComponent(lower,a,patch.position);setComponent(upper,a,patch.position);
            // The GPU representation needs only four positions and a
            // packed lattice code. Emit an axis-aligned quad in one
            // contiguous insertion, rather than branch per corner.
            if constexpr(Fast&&gpu) {
                const Vec jCorner=a==0?Vec{lower.x,upper.y,lower.z}:
                    a==1?Vec{lower.x,lower.y,upper.z}:Vec{upper.x,lower.y,lower.z};
                const Vec kCorner=a==0?Vec{lower.x,lower.y,upper.z}:
                    a==1?Vec{upper.x,lower.y,lower.z}:Vec{lower.x,upper.y,lower.z};
                m.vertices.insert(m.vertices.end(),{{lower,code},{jCorner,code},{kCorner,code},{upper,code}});
            } else {
                Vec lowerUV{},upperUV{};
                if constexpr(Fast&&!gpu) {
                    lowerUV={uvCoord(lower.x,0),uvCoord(lower.y,1),uvCoord(lower.z,2)};
                    upperUV={uvCoord(upper.x,0),uvCoord(upper.y,1),uvCoord(upper.z,2)};
                }
                for(int q=0;q<4;++q) {
                    Vec p=lower;
                    if(q&1)setComponent(p,j,component(upper,j));
                    if(q&2)setComponent(p,k,component(upper,k));
                    if constexpr(gpu) {
                        m.vertices.push_back({p,code});
                    } else {
                        const Vec delta=p-view.pos;
                        const float d=length(delta),w=Fast&&b.axes==(1u<<a)?1.f:component(axisWeights(delta),a);
                        const float cosine=std::abs(component(delta,a))/std::max(d,.001f);
                        // On the saturated coarse/far branches the full
                        // smoothstep expressions reduce to these exact values.
                        const float spacing=component(step,a);
                        const float path=(Fast&&d>=1300.f?spacing*(i%4==0?4.f:0.f):planeWeight(i,spacing,d))/std::max(cosine,.4f);
                        const float fadeDistance=std::max(80.f,s.nearFadeDistance);
                        const float nearWeight=Fast&&d>=32.f&&d-view.nearClip>=fadeDistance?1.f:
                            smooth((d-8.f)/24.f)*mix(smooth((d-view.nearClip)/fadeDistance),1.f,s.interiorHaze*.22f);
                        const float alpha=sat(path*w/ReferenceStep)*rangeWeight(r,d)*levels.volume(d)*nearWeight;
                        if constexpr(Fast) {
                            Vec uv=lowerUV;
                            if(q&1)setComponent(uv,j,component(upperUV,j));
                            if(q&2)setComponent(uv,k,component(upperUV,k));
                            m.vertices.push_back({p,uv.x,uv.y,uv.z,alpha,cloudFogFactor(s,d)});
                        } else m.vertices.push_back({p,p.x/tile-uOffset,p.y/tile-vOffset,(p.z-origin.z)/band,alpha,cloudFogFactor(s,d)});
                    }
                }
            }
            // The hardware path already owns a static reversed index
            // buffer, so there is no per-frame index allocation or fill.
            if constexpr(!gpu)m.indices.insert(m.indices.end(),{offset,std::uint16_t(offset+1),std::uint16_t(offset+2),
                std::uint16_t(offset+1),std::uint16_t(offset+3),std::uint16_t(offset+2)});
            ++m.slices;
        }
        if constexpr(gpu)if(m.vertices.size()>spanStart)
            m.spans.push_back({b.lo,b.hi,spanStart,std::uint32_t(m.vertices.size())});
        if(m.vertices.size()+4>MaxVertices)break;
    }
    if constexpr(!gpu)std::reverse(m.indices.begin(),m.indices.end()); // far first, culling disabled
    else if(rememberGeometry) {
        m.geometryKey=geometryKey;m.geometryEpoch=geometryEpoch;m.geometryCached=true;
    }
}
} // namespace vc::banks
