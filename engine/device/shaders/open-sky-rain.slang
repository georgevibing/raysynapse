// Rain and snow that hang below clouds, seen from far away. A march through the air below a cloud asks rainAt() for what
// falls through a place and rainPhase() for how it returns light, see open-sky-cloud-rain.slang. The program gives two functions of a place of the
// scene in kilometres, both from its map of clouds: cloudRain, what falls out of the cloud above it in millimetres an
// hour, and cloudBase, the height of the underside. Mirrors gpu::detail::RainFrame in engine/device/open-sky-rain.hpp.
#ifndef OPEN_SKY_RAIN
#define OPEN_SKY_RAIN
struct RainFrame {
    float4 lean;    // xy: kilometres that what falls lies behind its cloud, one kilometre below it. It grows with the
                    // square of the way. z: share that dries up on each kilometre. w: share of snow.
    float4 streaks; // xy: drift of the streaks in the cloud, kilometres. z: kilometres that streaks have fallen.
                    // w: how strong they are, 1 as in nature, or 0 when nothing
                    // falls anywhere.
};
static const float RAIN_REPEATS=2048.; // Kilometres after which streaks repeat. Drift and fall wrap here, so each of
                                       // the scales in rainAt() times this is a multiple of the 256 cells of the noise.

float rainDice(int3 p) {
    p&=255; uint n=(uint(p.x)*1597334673u)^(uint(p.y)*3812015801u)^(uint(p.z)*2798796415u);
    n=(n^(n>>15))*2246822519u; return float((n>>8)&0xffffu)/65535.;
}
float rainNoise(float3 p) { // Repeats after 256.
    int3 i=int3(floor(p)); float3 f=p-i; f=f*f*(3.-2.*f);
    float4 a=float4(rainDice(i),rainDice(i+int3(1,0,0)),rainDice(i+int3(0,0,1)),rainDice(i+int3(1,0,1)));
    float4 b=float4(rainDice(i+int3(0,1,0)),rainDice(i+int3(1,1,0)),rainDice(i+int3(0,1,1)),rainDice(i+int3(1,1,1)));
    a=lerp(a,b,f.y); a.xy=lerp(a.xz,a.yw,f.x); return lerp(a.x,a.y,f.z);
}
// Extinction per kilometre of rain and snow, for half of what they scatter: the other half only bends around the drops
// and a camera sees it as light that went on. share: of snow.
float rainLoss(float rate,float share) {
    return rate<=0. ? 0. : lerp(.183*pow(rate,.63),.95*pow(rate,.78),share);
}
// What falls through a place, per kilometre. width: kilometres that one sample stands for, on the screen or along a ray.
// Structure finer than that is left out.
float rainAt(RainFrame rain,float3 p,float width) {
    // Follow the drops up to where they left the cloud. The base there is a little higher or lower than here.
    float base=cloudBase(p.xz), fallen=base-p.y;
    if(fallen<=-.3) return 0.;
    float2 from=p.xz-rain.lean.xy*(fallen*abs(fallen));
    float rate=cloudRain(from);
    if(rate<=0.) return 0.;
    fallen=cloudBase(from)-p.y; from=p.xz-rain.lean.xy*(fallen*abs(fallen));
    float down=max(0.,fallen), wet=1.-down*rain.lean.z;
    // Rain comes in shafts, drawn out along the fall: dense and thin ones stand side by side. The broad ones are what is
    // seen from far away, because a look through kilometres of rain evens out the narrow ones.
    float2 at=from-rain.streaks.xy; float along=rain.streaks.z-down;
    float coarse=rainNoise(float3(at.x,along*.125,at.y))-.5, fine=0.;
    float2 seen=smoothstep(float2(1.2,.32),float2(.4,.1),width.xx);
    [branch] if(seen.y>0.) fine=rainNoise(float3(at.x*4.+17.,along*.5,at.y*4.+5.))-.5;
    float streak=rain.streaks.w*(2.4*coarse*seen.x+1.2*fine*seen.y);
    // Weak shafts dry up first, so the lower end is ragged and not cut.
    wet+=.45*streak*saturate(down*rain.lean.z*1.5);
    return rainLoss(rate*max(0.,1.+1.6*streak)*smoothstep(0.,.55,wet),rain.lean.w)*smoothstep(-.3,.1,fallen);
}
// What it returns of the light of the sun or moon to the eye. c: cosine between the ray and the light. Drops make the
// bows. Flakes tumble and make none.
float3 rainPhase(Texture2D<float4> optics,SamplerState smooth,RainFrame rain,float c) {
    return lerp(phaseRain(optics,smooth,c),float3(phaseIce(c)),rain.lean.w);
}
#endif
