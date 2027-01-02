// Rain and snow below distant clouds. A march through the air below a cloud calls rainAt() for the precipitation at a
// place and rainPhase() for its phase function, see open-sky-cloud-rain.slang. The including program defines two
// functions of a place of the scene in kilometres, both from its map of clouds: cloudRain, the rain rate of the cloud
// above it in millimetres an hour, and cloudBase, the height of the underside. Mirrors gpu::detail::RainFrame in
// raysynapse/device/open-sky-rain.hpp.
#ifndef OPEN_SKY_RAIN
#define OPEN_SKY_RAIN
struct RainFrame {
    float4 lean;    // xy: kilometres that precipitation trails behind its cloud, one kilometre below it. It grows
                    // with the square of the distance. z: share that evaporates on each kilometre. w: share of snow.
    float4 streaks; // xy: drift of the streaks in the cloud, kilometres. z: kilometres that streaks have fallen.
                    // w: how strong they are, 1 as in nature, or 0 when nothing
                    // falls anywhere.
};
static const float RAIN_REPEATS=2048.; // Period of the streaks in kilometres. Drift and fall wrap here, so each of the
                                       // scales in rainAt() times this is a multiple of the 256 cells of the noise.

// Random values at the four corners of a square, 0 to 1, for two of its three numbers from uint2(i,i+1)*RAIN_DICE.
static const uint3 RAIN_DICE=uint3(1597334673u,3812015801u,2798796415u);
float4 rainDice(uint2 x,uint2 y,uint z) {
    uint4 n=uint4(x.x^y.x,x.y^y.x,x.x^y.y,x.y^y.y)^z; n=(n^(n>>15u))*2246822519u;
    return float4((n>>8u)&0xffffu)/65535.;
}
float rainNoise(float3 p) { // Repeats after 256.
    int3 i=int3(floor(p)); float3 f=p-i; f=f*f*(3.-2.*f); uint3 a=uint3(i&255)*RAIN_DICE, b=uint3((i+1)&255)*RAIN_DICE;
    float4 v=lerp(rainDice(uint2(a.x,b.x),uint2(a.y,b.y),a.z),rainDice(uint2(a.x,b.x),uint2(a.y,b.y),b.z),f.z);
    v.xy=lerp(v.xz,v.yw,f.x); return lerp(v.x,v.y,f.y);
}
// Extinction per kilometre of rain and snow, for half of what they scatter: the other half is the narrow forward peak
// and counts as transmitted. share: of snow.
float rainLoss(float rate,float share) {
    return rate<=0. ? 0. : lerp(.183*pow(rate,.63),.95*pow(rate,.78),share);
}
float rainVeins(float2 p) { // Repeats after 256.
    int2 i=int2(floor(p)); float2 f=p-i; f=f*f*(3.-2.*f); uint2 a=uint2(i&255)*RAIN_DICE.xy, b=uint2((i+1)&255)*RAIN_DICE.xy;
    float4 v=rainDice(uint2(a.x,b.x),uint2(a.y,b.y),3u*RAIN_DICE.z);
    v.xy=lerp(v.xz,v.yw,f.x); return lerp(v.x,v.y,f.y)-.5;
}
// Horizontal displacement of the precipitation by local wind, one kilometre below its cloud. It varies the widths of
// the veins and the edge of a shaft.
float2 rainPush(RainFrame rain,float2 from) {
    float2 at=from-rain.streaks.xy, w=.125*float2(4.*at.x-3.*at.y,3.*at.x+4.*at.y);
    return .5*float2(rainVeins(w+31.),rainVeins(w.yx+97.));
}
// Mean extinction by precipitation over a step of a ray, per kilometre. See rainLoss. p: a place in that step, `along`:
// the horizontal part of the whole step, kilometres. far: its distance. foot: width of what a ray stands for at one
// kilometre. Finer structure is left out. down: kilometres below the cloud.
float rainAt(RainFrame rain,float3 p,float2 along,float far,float foot,out float down) {
    down=0.;
    // Follow the drops up to where they left the cloud. The base there can have another height.
    float base=cloudBase(p.xz), fallen=base-p.y;
    if(fallen<=-.3) return 0.;
    float2 from=p.xz-rain.lean.xy*(fallen*abs(fallen));
    // Two samples for each step: a shaft below a single cloud is narrower than the long steps far away.
    float2 push=rainPush(rain,from), there=from+push*max(0.,fallen), rates=float2(cloudRain(there-.25*along),cloudRain(there+.25*along));
    if(all(rates<=0.)) return 0.;
    rates*=rates/(rates+.2); // Light rain is opaque at a distance. This softens the start of a shaft.
    fallen=cloudBase(from)-p.y; from=p.xz-rain.lean.xy*(fallen*abs(fallen));
    down=max(0.,fallen);
    // Rain falls in shafts, stretched along the fall: broad ones that move down, and in them many veins from the cloud
    // to the ground. Few are strong and most are weak, and their mean is the rain rate. Veins that would look broad
    // close to the eye fade out and finer ones fade in, so the apparent width is similar at every distance.
    float2 at=from-rain.streaks.xy; float4 seen=smoothstep(float4(1.2,.4,.2,.07),float4(.4,.12,.06,.02),float4(foot*far))*smoothstep(float4(1.,.4,.15,0.),float4(6.,3.,1.2,.4),float4(far));
    // A long step holds many narrow veins, which average out, but has only four samples. So the variance of each sample
    // is reduced.
    seen*=min(1.,sqrt(float4(2.4,1.2,.6,.24)/max(1e-3,length(along))));
    // Each scale is rotated by a Pythagorean angle, 3:4:5 or 5:12:13, which hides the grid and keeps the period.
    float2 b=.25*float2(3.*at.x-4.*at.y,4.*at.x+3.*at.y);
    float broad=3.6*seen.x*(rainNoise(float3(b.x,(rain.streaks.z-down)*.5,b.y))-.5), sum=0.;
    at+=push*(1.4+.7*down);
    // The mean of exp() of each scale. It keeps the rain rate independent of the number of visible scales.
    float even=rain.streaks.w*rain.streaks.w*dot(float4(.22,.78,.55,.55),seen*seen);
    [unroll] for(int i=0;i<4;++i) {
        float2 q=at+along*(.25*i-.375), m=.5*float2(4.*q.x-3.*q.y,3.*q.x+4.*q.y), n=.375*float2(5.*q.x-12.*q.y,12.*q.x+5.*q.y);
        float v=broad+6.*seen.y*rainVeins(m+17.)+5.*seen.z*rainVeins(n+5.);
        [branch] if(seen.w>0.) v+=5.*seen.w*rainVeins(2.5*float2(3.*q.x+4.*q.y,3.*q.y-4.*q.x)+41.);
        v*=rain.streaks.w;
        // The small drops of weak veins evaporate first, so these end above the ground.
        sum+=.25*(i<2 ? rates.x : rates.y)*exp(v-even)*smoothstep(0.,.55,1.-down*rain.lean.z*exp(-.9*v));
    }
    return rainLoss(sum,rain.lean.w)*smoothstep(-.3,.1,fallen);
}
// Phase function for the light of the sun or moon. c: cosine between the ray and the light. Drops make the rainbows.
// Snow has none.
float3 rainPhase(Texture2D<float4> optics,SamplerState smooth,RainFrame rain,float c) {
    return lerp(phaseRain(optics,smooth,c),float3(phaseIce(c)),rain.lean.w);
}
#endif
