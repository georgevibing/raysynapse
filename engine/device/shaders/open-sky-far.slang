// Quality::openSky: the clear air between the camera and its surfaces, written behind the froxels of the fog volume,
// where every program of the camera finds it. See AIR_FAR in fog.slang and detail::AirTable in fog.hpp.
#define FOG_PASS 1
#include "open-sky-air.slang"
#include "fog.slang"

struct AirParts {
    uint4 at[2]; // Where the parts of the volume begin, for its header.
    uint4 shape; // Bits of the parts, 1 where no fog writes the first word, columns across, slices.
};
[[vk::binding(7,0)]] ConstantBuffer<AirParts> parts : register(b1);
[[vk::binding(8,0)]] RWStructuredBuffer<uint2> airOut : register(u0);

// Each column goes from the eye outward. The far side of slice i lies at reach*((i+1)/slices)^2 of axial depth, as
// airClear in fog.slang reads it. A flat world goes on where the round planet would end, so nothing stops a ray at
// the ground: below the sea the air stays as dense as at the sea.
[numthreads(8,8,1)]
void csFar(uint3 id:SV_DispatchThreadID) {
    uint n=parts.shape.z, slices=parts.shape.w, at=parts.at[0].x;
    if(all(id.xy==0u)) {
        if(parts.shape.y!=0u) airOut[0]=uint2(parts.shape.x,0u);
        airOut[4]=parts.at[0].xy;
        airOut[5]=parts.at[0].zw;
        airOut[6]=parts.at[1].xy;
        airOut[7]=parts.at[1].zw;
        airOut[at]=uint2(asuint(.001/sky.shell.z),n);
        airOut[at+1u]=uint2(slices,0u);
    }
    if(any(id.xy>=n)) return;
    float2 pixel=(float2(id.xy)+.5)/float(n)*sky.screen.xy;
    float3 ray=skyRay(pixel);
    float stretch=length(ray), g=sky.hazeLoss.w, r=sky.ground.w;
    float3 d=ray/stretch;
    float h=clamp(sky.eye.w+.001*skyStart(pixel).y,.0005,sky.shell.x-.01);
    float sunPhase=phaseMolecules(dot(d,sky.sun.xyz)), moonPhase=phaseMolecules(dot(d,sky.moon.xyz));
    float sunHaze=phaseHaze(dot(d,sky.sun.xyz),g), moonHaze=phaseHaze(dot(d,sky.moon.xyz),g);
    float3 light=0, left=1.;
    float from=0.;
    const uint steps=2u;
    [loop] for(uint z=0u;z<slices*steps;++z) {
        float w=float(z+1u)/float(slices*steps), to=w*w*sky.shell.z*stretch, t=.5*(from+to);
        float there=skyHeight(h,d.y,t);
        Air air=airAt(there);
        float3 step=exp(-air.loss*(to-from)), weight=left*(1.-step)/max(1e-9,air.loss);
        float sunTilt=clamp(((r+h)*sky.sun.y+t*dot(d,sky.sun.xyz))/(r+there),-1.,1.);
        float moonTilt=clamp(((r+h)*sky.moon.y+t*dot(d,sky.moon.xyz))/(r+there),-1.,1.);
        float3 sun=sky.sunLight.rgb*skyBeam(through,smooth,there,sunTilt,sky.sun.w);
        float3 moon=sky.moonLight.rgb*skyBeam(through,smooth,there,moonTilt,sky.moon.w);
        float3 all=(air.molecules+air.haze)*(sky.sunLight.rgb*againAt(there,sunTilt)+sky.moonLight.rgb*againAt(there,moonTilt));
        light+=weight*(sun*(air.molecules*sunPhase+air.haze*sunHaze)+moon*(air.molecules*moonPhase+air.haze*moonHaze)+all);
        left*=step;
        from=to;
        if(z%steps==steps-1u) airOut[at+2u+id.x+n*(id.y+n*(z/steps))]=airPack(skyColour(light)*sky.clock.w,left);
    }
}
