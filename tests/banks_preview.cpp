#include "../src/CloudBillboards.hpp"
#include "../src/CloudUpper.hpp"
#include "../src/CloudCanopyVolume.hpp"
#include <fstream>
#include <iostream>
#include <string>
int main(int argc,char** argv) {
    if(argc<3||argc>4)return 1;
    const bool tighten=argc==3||std::string(argv[3])!="no-trim";
    const bool legacy=argc==4&&std::string(argv[3])=="legacy";
    const bool reference=argc==4&&std::string(argv[3])=="full-volume";
    const bool noUpper=argc==4&&std::string(argv[3])=="no-upper";
    using namespace vc;
    const std::string name=argv[1],path=argv[2];
    const bool rain=name=="rain"||name=="rainflight"||name=="rainhigh"||name=="rainabove",cloudy=name=="cloudy"||name=="cloudyflight"||name=="cloudyhigh"||name=="cloudyabove",night=name=="night";
    const bool dawnFlight=name=="dawn"||name=="dawnmove",dawnGround=name=="dawnground",dawnAbove=name=="dawnabove";
    const bool dawn=dawnFlight||dawnGround||dawnAbove||name=="horizondusk";
    const bool horizon=name=="horizondusk";
    const bool transition=name=="transition25"||name=="transition50"||name=="transition75";
    const Palette p=night?Palette{{18,25,34},{42,50,52},{},{}}:
        rain?Palette{{61,78,92},{134,145,146},{},{}}:cloudy?Palette{{99,136,165},{168,199,210},{},{}}:dawn?Palette{{160,240,235},{255,174,80},{},{}}:Palette{{36,145,220},{151,220,245},{},{}};
    const Vec sun=night?Vec{0,-1,-.8f}:dawn?Vec{-.8f,-.5f,.15f}:Vec{-.65f,-.35f,.85f};
    Settings s;
    if(noUpper)s.upperCloudDensity=0;
    if(name=="canopy")s.hybridClouds=false;
    if(name=="short")s.cloudDrawDistance=1800;
    if(name=="long")s.cloudDrawDistance=12000;
    if(name=="nobillboard"||reference)s.farBillboards=false;
    const int type=rain?8:cloudy?4:1;
    const float t=name=="transition25"?.25f:name=="transition50"?.5f:.75f;
    auto climate=weather::formations(s,weather::sample(transition?weather::Input{1,8,t,t,0,0,0,0,false,false}:weather::Input{type,type,0,rain||cloudy?1.f:0.f,0,0,0,0,false,false}));
    climate.coverage=weather::textureBlend(climate.coverage);
    const float pitch=horizon?.05f:transition?.38f:name=="ground"||name=="canopy"||name=="night"||dawnGround||(name=="rain"||name=="cloudy")?.38f:
        name=="upper"? .22f:(name=="high"||name=="cloudyhigh"||name=="rainhigh")? .04f:(name=="above"||name=="cloudyabove"||name=="rainabove"||dawnAbove)?-.25f:name=="zenith"?1.4f:-.04f;
    const Vec f=dawnFlight?unit(Vec{.96f,-.27f,-.17f}):Vec{0,std::cos(pitch),std::sin(pitch)};
    const Vec right=unit(cross(f,{0,0,1})),up=cross(right,f);
    View view{{-1639,1817,name=="upper"?760.f:(name=="high"||name=="cloudyhigh"||name=="rainhigh")?1250.f:(name=="above"||name=="cloudyabove"||name=="rainabove"||dawnAbove)?860.f:(name=="flight"||name=="rainflight"||name=="cloudyflight")?673.f:name=="entry"?535.f:name=="handover0"?443.f:name=="handover1"?490.f:name=="handover2"?570.f:name=="handover3"?632.f:30.f},right,up,f,2200,1};
    if(name=="ground"||name=="canopy"||name=="rain"||name=="cloudy"||name=="night"||name=="zenith"||dawnGround||horizon||transition)view.pos={2266,-1271,30};
    if(name=="midair"||name=="long"||name=="short"||name=="nobillboard"){view.pos={2532.6f,-905.3f,name=="midair"?490.f:673.f};}
    if(dawnFlight)view.pos={name=="dawn"?2164.f:2255.f,name=="dawn"?-1265.f:-1341.f,673.f};
    canopy::Map map;map.build(canopy::textureSize(s),s.seed);map.shadeWeatherLayers(s);
    banks::Volume volume;volume.build(s,map);
    const auto r=cloudRange(s);
    const auto light=canopy::liveLighting(s,p,sun,climate);
    const auto save=[&](const auto& pixels,const char* suffix){
        std::ofstream file(path+suffix,std::ios::binary);
        file.write(reinterpret_cast<const char*>(pixels.data()),pixels.size()*sizeof(canopy::Pixel));
    };
    canopyVolume::MaskPair masks{std::move(map.pixels),std::move(map.extraPixels)};
    canopyVolume::Relief relief;
    if(s.hybridClouds) {
        canopyVolume::project(s,volume,canopy::textureSize(s),masks);
        relief.build(s,volume);
    }
    save(masks[0],".canopy");save(masks[1],".extra");save(volume.pixels[0],".clear3d");save(volume.pixels[1],".wet3d");
    std::cout<<p.skyTop.r<<' '<<p.skyTop.g<<' '<<p.skyTop.b<<' '<<p.skyBottom.r<<' '<<p.skyBottom.g<<' '<<p.skyBottom.b<<'\n';
    const float blend=canopy::handover(s,view.pos.z);
    const bool directional=!legacy&&s.hybridClouds&&billboards::eligible(s,r);
    const auto lod=banks::hybridLod(s,r,view.pos.z,view.pos.z);
    const auto* sharedLod=directional?&lod:nullptr;
    const float column=directional?banks::columnShare(s,view,view.pos.z):1.f;
    const auto local=directional||reference?r:canopyVolume::volumeRange(s,r,view.pos.z,blend);
    canopyVolume::Mesh canopyMesh;
    if(relief.ready)canopyVolume::mesh(canopyMesh,relief,s,view,r,{},480.f/510.f,270.f/510.f,blend,directional?nullptr:&local);
    else {
        const auto flat=canopy::mesh(s,view,r,{},blend);
        canopyMesh.vertices.assign(flat.vertices.begin(),flat.vertices.end());
        canopyMesh.indices.assign(flat.indices.begin(),flat.indices.end());
    }
    const auto emit=[&](int layer,float opacity){
        const auto colour=relief.ready?banks::bankLight(light,climate):light.bright;
        std::cout<<layer<<' '<<canopyMesh.vertices.size()<<' '<<canopyMesh.indices.size()/3;
        if(layer==4)std::cout<<' '<<climate.coverage;
        std::cout<<'\n';
        for(const auto& v:canopyMesh.vertices) {
            const auto d=v.pos-view.pos;
            std::cout<<dot(d,view.right)<<' '<<dot(d,view.up)<<' '<<dot(d,view.forward)<<' '<<v.u<<' '<<v.v<<' '<<0.f<<' '<<v.alpha*opacity
              <<' '<<colour.r/255.f<<' '<<colour.g/255.f<<' '<<colour.b/255.f<<' '<<cloudFogFactor(s,length(d))<<'\n';
        }
        for(std::size_t i=0;i<canopyMesh.indices.size();i+=3)std::cout<<canopyMesh.indices[i]<<' '<<canopyMesh.indices[i+1]<<' '<<canopyMesh.indices[i+2]<<'\n';
    };
    billboards::Atlas atlas;
    const bool atlasReady=s.hybridClouds&&billboards::eligible(s,r);
    upper::Field highClouds;upper::Scratch highScratch;
    if(atlasReady) {
        atlas.build(s,volume);
        if(s.upperCloudDensity>0)highClouds.bake(s,atlas);
        save(atlas.pixels[0],".atlas0");save(atlas.pixels[1],".atlas1");
    }
    const auto emitUpper=[&]{
        if(!directional||!atlasReady)return;
        upper::buildMesh(highScratch,highClouds,s,view,r,{},480.f/510.f,270.f/510.f,climate.coverage,view.pos.z);
        const auto& m=highScratch.mesh;if(m.indices.empty())return;
        const auto bright=banks::bankLight(light,climate);
        std::cout<<5<<' '<<m.vertices.size()<<' '<<m.indices.size()/3<<" 0\n";
        for(const auto& v:m.vertices) {
            const auto d=v.pos-view.pos;
            std::cout<<dot(d,view.right)<<' '<<dot(d,view.up)<<' '<<dot(d,view.forward)<<' '<<v.u<<' '<<v.v<<' '<<v.w<<' '<<v.alpha*weather::visibility(climate)*weather::clearOpacity(climate)
                <<' '<<bright.r/255.f<<' '<<bright.g/255.f<<' '<<bright.b/255.f<<' '<<v.fog<<'\n';
        }
        for(std::size_t i=0;i<m.indices.size();i+=3)std::cout<<m.indices[i]<<' '<<m.indices[i+1]<<' '<<m.indices[i+2]<<'\n';
    };
    if(view.pos.z<=s.maxSpawnZ)emitUpper();
    auto lw=canopy::layerWeights(s,climate);
    if(reference||column<=1.f/255.f){}
    else if(relief.ready)emit(4,lw.base*(directional?canopyVolume::canopyWeight(1.f-column):1.f));
    else {
        if(lw.base>1.f/255.f)emit(0,lw.base);
        if(lw.extra>1.f/255.f)emit(1,lw.extra);
    }
    if(s.hybridClouds){
        const auto bankLight=banks::bankLight(light,climate);
        banks::Mesh silhouettes;
        if((directional&&column<1.f-1.f/255.f)||(!directional&&billboards::farEligible(s,local))) {

            billboards::buildMesh(silhouettes,s,view,local,{},atlas,480.f/510.f,270.f/510.f,climate.coverage,sharedLod);
            std::cout<<3<<' '<<silhouettes.vertices.size()<<' '<<silhouettes.indices.size()/3<<' '<<climate.coverage<<'\n';
            for(const auto& v:silhouettes.vertices) {
                const auto d=v.pos-view.pos;
                std::cout<<dot(d,view.right)<<' '<<dot(d,view.up)<<' '<<dot(d,view.forward)<<' '<<v.u<<' '<<v.v<<' '<<v.w<<' '<<v.alpha*weather::visibility(climate)*weather::clearOpacity(climate)*(directional?canopyVolume::canopyWeight(column):1.f)
                    <<' '<<bankLight.r/255.f<<' '<<bankLight.g/255.f<<' '<<bankLight.b/255.f<<' '<<v.fog<<'\n';
            }
            for(std::size_t i=0;i<silhouettes.indices.size();i+=3)std::cout<<silhouettes.indices[i]<<' '<<silhouettes.indices[i+1]<<' '<<silhouettes.indices[i+2]<<'\n';
        }
        banks::Mesh mesh;banks::buildMesh(mesh,s,view,local,{},480.f/510.f,270.f/510.f,&volume,climate.coverage,directional||billboards::farEligible(s,local),tighten,true,sharedLod);
        std::cout<<2<<' '<<mesh.vertices.size()<<' '<<mesh.indices.size()/3<<' '<<climate.coverage<<'\n';
        for(const auto& v:mesh.vertices){
            const auto d=v.pos-view.pos;
            std::cout<<dot(d,view.right)<<' '<<dot(d,view.up)<<' '<<dot(d,view.forward)<<' '<<v.u<<' '<<v.v<<' '<<v.w<<' '<<v.alpha*weather::visibility(climate)*weather::clearOpacity(climate)
              <<' '<<bankLight.r/255.f<<' '<<bankLight.g/255.f<<' '<<bankLight.b/255.f<<' '<<v.fog<<'\n';
        }
        for(std::size_t i=0;i<mesh.indices.size();i+=3)std::cout<<mesh.indices[i]<<' '<<mesh.indices[i+1]<<' '<<mesh.indices[i+2]<<'\n';
    }
    if(view.pos.z>s.maxSpawnZ)emitUpper();
}
