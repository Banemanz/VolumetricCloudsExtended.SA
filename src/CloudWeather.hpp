#pragma once
#include "CloudCore.hpp"

// Portable representation of the live SA 1.0 US weather inputs. The numeric
// weather IDs are from the pinned Plugin-SDK eWeatherType; no engine globals here.
namespace vc::weather {
struct Input {
    int oldType{},newType{};
    float interpolation{},cloudCoverage{},rain{},fog{},sandstorm{},extraSunny{};
    bool scriptRain{},lightning{};
};
struct State {
    float coverage{},storm{},fog{},dust{},extraSunny{};
    bool flash{};
};
inline bool rainy(int id) {return id==8 || id==16;}
inline bool dust(int id) {return id==19;}
inline bool mist(int id) {return id==9;}
inline State sample(const Input& input) {
    const float t=sat(input.interpolation);
    const auto blend=[&](auto pred) {return mix(pred(input.oldType)?1.f:0.f,pred(input.newType)?1.f:0.f,t);};
    // CloudCoverage, Foggyness and ExtraSunnyness are already interpolated
    // by CWeather::Update. Rain and Sandstorm are separately step-limited.
    // Do not let leftover drops keep a whole storm bank after ForceWeatherNow.
    const float stormIntent=blend(rainy),dustIntent=blend(dust);
    const float cloud=sat(input.cloudCoverage);
    const float dustAmount=dustIntent; // residual particle intensity is not cloud coverage
    const float fogAmount=std::max(blend(mist),sat(input.fog)*(1.f-dustAmount));
    const float precip=input.scriptRain?std::max(stormIntent,sat(input.rain)):stormIntent;
    const float cover=std::max(cloud,input.scriptRain?precip:0.f)*(1.f-.75f*dustAmount)*(1.f-.28f*fogAmount);
    return {sat(cover),sat(precip),sat(fogAmount),sat(dustAmount),sat(input.extraSunny),input.lightning};
}
// Use the existing two density endpoints as a continuous formation gradient.
// Native CLOUDY and RAINY both report full coverage; reserve the last part
// of the blend for precipitating banks rather than switching texture sets.
inline State formations(const Settings& s,State w) {
    // Honor explicitly equal/reduced bad-weather coverage, including zero.
    if(s.badWeatherDensityMultiplier>1.f)w.coverage*=mix(.72f,1.f,w.storm);
    return w;
}
// SA time steps are in 1/50-second units. One shared transition for all
// world representations; no field regeneration on weather changes. Filter
// abrupt script/weather-zone switches as well as ordinary native ramps.
struct Transition {
    State current{};
    std::uint32_t frame{};
    bool ready{};
    State update(State target,float dt,std::uint32_t frameId) {
        if(!ready) {current=target;frame=frameId;ready=true;}
        else if(frame!=frameId) {
            frame=frameId;
            if(std::isfinite(dt)&&dt>0.f&&
               (current.coverage!=target.coverage||current.storm!=target.storm||
                current.fog!=target.fog||current.dust!=target.dust||current.extraSunny!=target.extraSunny)) {
                // Exponential response composes across frame rates; cap
                // very long stalls. Snap at sub-byte differences so stable
                // endpoint textures eventually use their single-stage path.
                const float a=1.f-std::exp(-std::min(dt,5.f)/27.5f);
                const auto approach=[&](float x,float y) {
                    return std::abs(x-y)<=.0005f?y:mix(x,y,a);
                };
                current.coverage=approach(current.coverage,target.coverage);
                current.storm=approach(current.storm,target.storm);
                current.fog=approach(current.fog,target.fog);
                current.dust=approach(current.dust,target.dust);
                current.extraSunny=approach(current.extraSunny,target.extraSunny);
            }
        }
        // Lightning is a transient native effect, never a weather fade.
        current.flash=target.flash;
        return current;
    }
};
// Geometry selection must agree with the D3D9 texture factor, including
// the exact clear/rain endpoints and capability-dependent single textures.
inline float textureBlend(float coverage) {
    return float(unsigned(sat(coverage)*255.f+.5f))/255.f;
}
inline float visibility(const State& w) {return sat((1.f-.78f*w.dust)*(1.f-.33f*w.fog));}
inline float clearOpacity(const State& w) {return 1.f-.68f*w.extraSunny;}
} // namespace vc::weather
