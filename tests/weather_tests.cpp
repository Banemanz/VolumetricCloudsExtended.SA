#include "../src/CloudBanks.hpp"
#include <iostream>
#include <sstream>
#include <cstring>
#define CHECK(x) do {if(!(x)){std::cerr<<"Line "<<__LINE__<<": "<<#x<<'\n';std::exit(1);}}while(false)
using namespace vc;
bool close(float a,float b,float eps=.0001f){return std::abs(a-b)<=eps;}
int main() {
    Settings s;
    // SA ForceWeatherNow sets old and new ID immediately. Particle rain
    // can still be at full intensity while native cloud coverage is clear.
    const auto sunny=weather::sample({1,1,.8f,0.f,.95f,0,0,0,false,false});
    const auto rainy=weather::sample({8,8,.2f,1.f,0.f,0,0,0,false,false});
    const auto cloudy=weather::sample({4,4,.4f,1.f,0.f,0,0,0,false,false});
    const auto extra=weather::sample({0,0,0.f,0.f,0.f,0,0,1.f,false,false});
    const auto fog=weather::sample({9,9,.5f,1.f,0.f,1.f,0,0,false,false});
    const auto sand=weather::sample({19,19,.1f,1.f,0.f,1.f,0,0,false,false});
    const auto forced=weather::sample({1,1,0,0,1.f,0,0,0,true,false});
    CHECK(sunny.coverage==0 && sunny.storm==0);
    CHECK(rainy.coverage==1 && rainy.storm==1 && cloudy.storm==0);
    CHECK(extra.extraSunny==1 && weather::clearOpacity(extra)<.35f);
    CHECK(fog.fog==1 && fog.dust==0 && fog.coverage<cloudy.coverage);
    CHECK(sand.dust==1 && weather::visibility(sand)<.25f);
    CHECK(forced.coverage==1 && forced.storm==1);
    // The game provides interpolated coverage, fog, extra sun. Check both
    // directions and cloudy->rainy (same coverage, different lighting).
    for(int i=0;i<=100;++i) {
        const float t=i/100.f;
        const auto to=weather::sample({1,8,t,t,.1f,0,0,0,false,false});
        const auto from=weather::sample({8,1,t,1.f-t,.9f,0,0,0,false,false});
        const auto wet=weather::sample({4,8,t,1.f,0,0,0,0,false,false});
        CHECK(close(to.coverage,t)&&close(to.storm,t)&&close(from.coverage,1.f-t)&&close(from.storm,1.f-t));
        CHECK(wet.coverage==1 && close(wet.storm,t));
        const auto formation=weather::formations(s,wet);
        CHECK(close(formation.coverage,mix(.72f,1.f,t)));
        CHECK(formation.storm==wet.storm && formation.flash==wet.flash);
        CHECK(close(weather::formations(s,to).coverage,t*mix(.72f,1.f,t)));
        CHECK(close(weather::formations(s,from).coverage,(1.f-t)*mix(.72f,1.f,1.f-t)));
    }
    CHECK(weather::formations(s,sunny).coverage==0 && weather::formations(s,forced).coverage==1);
    CHECK(weather::formations(s,fog).coverage<weather::formations(s,cloudy).coverage);
    CHECK(weather::formations(s,sand).coverage<weather::formations(s,fog).coverage);
    // A forced switch should not pop, and all consumers see one shared
    // state even if rendering is called twice in a game frame.
    for(int fps:{20,30,60,144}) {
        weather::Transition fade;
        CHECK(fade.update(sunny,0,0).coverage==0);
        float last=0.f;const float dt=50.f/fps;
        for(int i=1;i<=fps;++i) {
            const auto next=fade.update(rainy,dt,i);
            CHECK(next.coverage>last&&next.coverage<1.f&&next.storm==next.coverage);
            CHECK(fade.update(rainy,dt,i).coverage==next.coverage);
            last=next.coverage;
        }
        CHECK(close(last,1.f-std::exp(-1.f/.55f),.00001f));
        auto luminous=rainy;luminous.flash=true;
        CHECK(fade.update(luminous,dt,fps).flash);
        CHECK(fade.update(rainy,0,fps+1).coverage==last);
        CHECK(!fade.update(rainy,0,fps+1).flash);
        for(int i=fps+2;i<=fps*7;++i)fade.update(rainy,dt,i);
        CHECK(fade.current.coverage==1.f&&fade.current.storm==1.f);
        const auto reversal=fade.update(sand,dt,fps*7+1);
        CHECK(reversal.coverage<1.f&&reversal.coverage>sand.coverage&&reversal.dust>0.f&&reversal.dust<1.f);
        const auto reversing=fade.update(rainy,dt,fps*7+2);
        CHECK(reversing.coverage>reversal.coverage&&reversing.dust<reversal.dust);
        fade={};CHECK(fade.update(extra,0,0).extraSunny==1.f);
    }
    float previous=-1.f;
    for(int i=0;i<=10000;++i) {
        const float c=i/10000.f,q=weather::textureBlend(c);
        CHECK(q>=previous&&std::abs(q-c)<=.5f/255.f+.000001f);
        CHECK(canopy::byte(q*255.f)==canopy::byte(c*255.f));
        CHECK((q<.999f)==(canopy::byte(q*255.f)<255));
        CHECK((q>.001f)==(canopy::byte(q*255.f)>0));
        previous=q;
    }
    // Zero-opacity color matching changes neither support nor visible
    // texels; test both endpoints and entirely empty texture locations.
    std::array<std::vector<canopy::Pixel>,2> pair{{
        {{255,255,255,0},{128,128,128,93},{160,160,160,100},{255,255,255,0}},
        {{80,80,80,64},{255,255,255,0},{120,120,120,127},{255,255,255,0}}}};
    const auto before=pair;
    canopy::matchTransparentLuminance(pair);
    for(int k=0;k<2;++k)for(std::size_t i=0;i<pair[k].size();++i) {
        CHECK(pair[k][i].a==before[k][i].a);
        if(before[k][i].a)CHECK(pair[k][i].r==before[k][i].r);
        else CHECK(pair[k][i].r==(before[1-k][i].a?before[1-k][i].r:255));
    }
    // The native fixed-function straight-alpha interpolation no longer
    // turns a newly emerging dark texel white at small blend factors.
    CHECK(mix(float(pair[0][0].r),float(pair[1][0].r),.1f)==80.f);
    const Palette noon{{35,145,220},{151,220,245},{},{}},overcast{{70,82,99},{130,139,145},{},{}},
        dark{{15,22,32},{35,48,49},{},{}};
    const Vec sun{-.65f,-.35f,.85f};
    const auto light=canopy::liveLighting(s,noon,sun,sunny);
    const auto storm=canopy::liveLighting(s,overcast,sun,rainy);
    auto flash=rainy;flash.flash=true;
    const auto n=canopy::liveLighting(s,dark,{0,-1,-.8f},rainy);
    const auto lightning=canopy::liveLighting(s,dark,{0,-1,-.8f},flash);
    CHECK(light.bright.r>220 && storm.bright.r<light.bright.r*.8f && n.bright.r<60);
    CHECK(lightning.bright.r==255 && lightning.bright.g==255 && lightning.bright.b==255);
    const auto dawn=canopy::liveLighting(s,noon,{-.8f,-.5f,.15f},sunny);
    CHECK(banks::bankLight(dawn,sunny).r<dawn.bright.r*.85f);
    const Palette sunset{{156,220,225},{255,170,90},{},{}};
    const auto golden=canopy::liveLighting(s,sunset,{-.8f,-.5f,.15f},sunny);
    const auto goldenNoon=canopy::liveLighting(s,sunset,sun,sunny);
    const auto goldenStorm=canopy::liveLighting(s,sunset,{-.8f,-.5f,.15f},rainy);
    CHECK(golden.bright.r-golden.bright.b>dawn.bright.r-dawn.bright.b+15.f);
    CHECK(std::abs(goldenNoon.bright.r-goldenNoon.bright.b)<.1f);
    CHECK(goldenStorm.bright.r-goldenStorm.bright.b<golden.bright.r-golden.bright.b);
    CHECK(golden.bright.r>=golden.bright.g&&golden.bright.g>=golden.bright.b);
    CHECK(banks::bankLight(light,sunny).r>light.bright.r*.85f);
    CHECK(close(banks::bankLight(n,rainy).r,n.bright.r));
    CHECK(banks::bankLight(lightning,flash).r==255);
    Settings reduced=s;reduced.badWeatherDensityMultiplier=.45f;
    CHECK(weather::formations(reduced,cloudy).coverage==1);
    // At full geometry opacity the optical union reproduces the actual
    // clear and overcast endpoint alpha maps, including reversed density.
    for(const auto& cfg:{s,reduced}) {
        canopy::Map masks,ref;
        masks.build(512,cfg.seed);masks.shadeWeatherLayers(cfg);
        ref.build(512,cfg.seed);
        double clearAlpha=0,rainAlpha=0;
        for(const auto& w:{sunny,rainy}) {
            const auto weights=canopy::layerWeights(cfg,w);
            ref.shade(canopy::lighting(cfg,noon,sun,w.coverage,w.storm,0),0,512);
            double sum=0;
            int maxError=0;
            for(std::size_t i=0;i<masks.pixels.size();++i) {
                const float base=masks.pixels[i].a/255.f*weights.base,ext=masks.extraPixels[i].a/255.f*weights.extra;
                const float combined=base+ext*(1.f-base);
                maxError=std::max(maxError,std::abs(int(canopy::byte(combined*255.f))-int(ref.pixels[i].a)));
                sum+=combined;
            }
            CHECK(maxError<=2);
            if(w.coverage==0)clearAlpha=sum;else rainAlpha=sum;
        }
        CHECK((cfg.badWeatherDensityMultiplier>1.f)==(rainAlpha>clearAlpha));
        // Mutating only weather never mutates pixels and coverage is monotonic.
        for(int i=0;i<101;++i) {
            auto w=weather::sample({1,8,i/100.f,i/100.f,0,0,0,0,false,false});
            auto k=canopy::layerWeights(cfg,w);
            CHECK(k.extra>=0 && k.extra<=1);
            CHECK(close(k.extra,cfg.badWeatherDensityMultiplier>=1?w.coverage:1-w.coverage));
        }
    }
    // The active volume has fixed weather endpoints; weather affects their
    // alpha/color interpolation, not generation or geometry. A forced clear
    // must select exactly the clear endpoint regardless of residual rain.
    canopy::Map map;map.build(512,s.seed);
    banks::Volume volume;volume.build(s,map);
    const auto voxelCount=volume.pixels[0].size();
    const auto endpoint=[&](std::size_t i,const weather::State& w) {
        return mix(float(volume.pixels[0][i].a),float(volume.pixels[1][i].a),w.coverage);
    };
    for(std::size_t i=0;i<voxelCount;i+=31) {
        CHECK(endpoint(i,sunny)==volume.pixels[0][i].a);
        CHECK(endpoint(i,rainy)==volume.pixels[1][i].a);
        const auto overcastFormation=weather::formations(s,cloudy);
        CHECK(close(endpoint(i,overcastFormation),mix(float(volume.pixels[0][i].a),float(volume.pixels[1][i].a),.72f)));
        const auto midway=weather::sample({1,8,.5f,.5f,0,0,0,0,false,false});
        CHECK(close(endpoint(i,midway),.5f*(volume.pixels[0][i].a+volume.pixels[1][i].a)));
    }
    // Morphology changes with weather, not just uniform optical density:
    // some columns gain deeper crowns while rain connects lower gaps.
    int openedColumns=0,deepenedColumns=0,flatColumns=0;
    for(int y=0;y<volume.width;++y)for(int x=0;x<volume.width;++x) {
        int crown[2]={-1,-1};
        for(int z=0;z<volume.depth;++z)for(int layer=0;layer<2;++layer)
            if(volume.pixels[layer][volume.index(x,y,z)].a>=24)crown[layer]=z;
        if(crown[0]<0&&crown[1]>=0)++openedColumns;
        if(crown[0]>=0&&crown[1]>=crown[0]+3)++deepenedColumns;
        if(crown[0]>=0&&crown[1]==crown[0])++flatColumns;
    }
    CHECK(openedColumns>100 && deepenedColumns>100 && flatColumns>100);
    // Density multiplier below 1 is valid, including zero in bad weather.
    Settings less=s;less.badWeatherDensityMultiplier=0;
    banks::Volume reducedVolume;reducedVolume.build(less,map);
    for(std::size_t i=0;i<voxelCount;i+=31)CHECK(reducedVolume.pixels[1][i].a==0);
    less.badWeatherDensityMultiplier=1;
    reducedVolume.build(less,map);
    CHECK(std::memcmp(reducedVolume.pixels[0].data(),reducedVolume.pixels[1].data(),voxelCount*sizeof(canopy::Pixel))==0);
    std::cout<<"Formation morphology: "<<openedColumns<<" rain-filled columns, "<<deepenedColumns<<" taller crowns, "<<flatColumns<<" unchanged crowns\n";
    std::cout<<"PASS: native weather transitions and forced switches, residual rain, fog/dust, extrasunny, lightning, "
        "static canopy endpoint opacity and reversed density, volume endpoint interpolation and live lighting\n";
}
