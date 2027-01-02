// Quality::openSky: the clear air between the camera and its surfaces, written behind the froxels of the fog volume,
// where every program of the camera finds it. See AIR_FAR in fog.slang and detail::AirTable in fog.hpp.
#define FOG_PASS 1
#define AIR_DATA airOut
#include "open-sky-air.slang"
#include "fog.slang"

struct AirFar {
    uint4 shape; // Where it begins, columns across, slices, 0.
};
[[vk::binding(7,0)]] ConstantBuffer<AirFar> far : register(b1);
[[vk::binding(8,0)]] RWStructuredBuffer<uint2> airOut : register(u0);

// Each column is integrated from the eye outward. The far side of slice i lies at reach*((i+1)/slices)^2 of axial
// depth, as airClear in fog.slang reads it. The scene is flat and can extend beyond the horizon of the planet, so the
// ground does not end a ray: below the sea the air keeps its density at the sea.
[numthreads(8,8,1)]
void csFar(uint3 id:SV_DispatchThreadID) {
    uint at=far.shape.x, n=far.shape.y, slices=far.shape.z;
    if(all(id.xy==0u)) {
        airOut[at]=uint2(asuint(.001/sky.shell.z),n);
        airOut[at+1u]=uint2(slices,0u);
    }
    if(any(id.xy>=n)) return;
    float2 pixel=(float2(id.xy)+.5)/float(n)*sky.screen.xy;
    float3 ray=skyRay(pixel);
    float stretch=length(ray), h=max(.0005,sky.eye.w+.001*skyStart(pixel).y);
    float3 d=ray/stretch;
    AirPhases phases=airPhases(d,length(sky.right.xyz)/float(n));
    float3 light=0, left=1.;
    float from=0.;
    const uint steps=2u;
    // Clouds shade the air, reduce the light of the sky below them and replace it with transmitted light.
    bool cloudy=airHas(AIR_CLOUDS); uint clouds=cloudy ? airPart(AIR_CLOUDS) : 0u;
    float pass=1.; float3 grey=0, above=0; float2 levels=0;
    if(cloudy) {
        pass=asfloat(airOut[clouds+4u].y); levels=asfloat(airOut[clouds+8u]);
        grey=float3(asfloat(airOut[clouds+6u]),asfloat(airOut[clouds+7u].x));
        above=float3(asfloat(airOut[clouds+7u].y),asfloat(airOut[clouds+9u]));
    }
    grey*=skyUnder(d.y);
    float3 start=sky.eye.xyz+skyStart(pixel);
    float band=skyBand(h,d); skyReach=sky.airTint.w;
    [loop] for(uint z=0u;z<slices*steps;++z) {
        float w=float(z+1u)/float(slices*steps), to=w*w*sky.shell.z*stretch;
        if(cloudy) {
            float middle=.5*(from+to), up=skyHeight(h,d.y,middle), under=1.-smoothstep(levels.x,levels.y,up);
            float3 p=start+d*(1000.*middle); p.y=start.y+1000.*(up-h);
            skyShade=cloudSun(p,clouds); skyPass=lerp(1.,pass,under); skyGrey=lerp(above,grey,under);
        }
        airOnward(h,d,phases,from,to,light,left);
        from=to;
        if(z%steps==steps-1u) airOut[at+2u+id.x+n*(id.y+n*(z/steps))]=airPack(skyColour(light*(band*skyVeil(left.g)))*sky.clock.w,skyTint(left));
    }
}
