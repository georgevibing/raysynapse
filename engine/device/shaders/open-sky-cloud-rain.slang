// Rain and snow below the clouds, for the programs that march through them. They ask rainWhere() for the part of a ray
// where something falls, once for all rays that lie close together, and rainTrace() for the light from there. While
// nothing falls anywhere rainFalls() is false, and nothing else in here runs.
#ifndef OPEN_SKY_CLOUD_RAIN
#define OPEN_SKY_CLOUD_RAIN
#include "open-sky-cloud-light.slang"
#include "open-sky-high.slang"
#include "open-sky-rain.slang"
[[vk::binding(17,0)]] Texture2D<float4> optics : register(t12);
[[vk::binding(18,0)]] ConstantBuffer<RainFrame> rain : register(b3); // Mirrors gpu::detail::RainFrame.
static const float RAIN_RANGE=45.; // Kilometres. The air has swallowed it by then.

struct RainRay {
    float3 light; // Before the air between it and the eye, at the three wavelengths.
    float left;   // Share of what is behind.
    float place, first; // Kilometres to the middle of it and to where it begins, 1e4 without any.
    float flash;  // As CloudRay::flash.
    bool behind;  // It hangs behind the clouds: the eye is above them.
};
RainRay rainNone() { RainRay o; o.light=0; o.left=1.; o.place=0.; o.first=1e4; o.flash=0.; o.behind=false; return o; }
bool rainFalls() { return rain.streaks.w>0.; }

// Kilometres along a ray through the air below the clouds, or an empty span. From above it begins where the ray comes
// down to them.
float rainTop() { return cloudLevels().x+.7; }
float2 rainSpan(float h,float mu) {
    float top=rainTop(), r=sky.ground.w, ground=skyGround(h,mu), b=(r+h)*mu, k=b*b+(top-h)*(2.*r+h+top);
    if(h<=top) return float2(0.,min(RAIN_RANGE,ground>0. ? ground : sqrt(k)-b));
    if(ground<=0. || k<=0.) return float2(0,-1);
    float a=-b-sqrt(k);
    return float2(a,min(ground,a+RAIN_RANGE));
}
// The part of `span` where something falls, for all rays close to d, or an empty span. The map of what falls has texels
// of half a kilometre, so wide steps find everything that is large enough to be seen.
float2 rainWhere(float h,float2 eye,float3 d,float2 span) {
    const int looks=40; float size=(span.y-span.x)/looks, low=1e4, high=-1.;
    [loop] for(int i=0;i<looks;++i) {
        float s=span.x+(i+.5)*size; float2 at=eye+d.xz*s;
        float down=max(0.,cloudBase(at)-max(0.,skyHeight(h,d.y,s)));
        if(cloudRain(at-rain.lean.xy*(down*down))<=.05) continue;
        low=min(low,s-size); high=s+size;
    }
    return float2(max(low,span.x),min(high,span.y));
}
// 0 to 1 for a pixel, unlike its neighbours, so that what few steps leave is fine grain and not a pattern: chance less the
// mean of the four beside it, spread evenly again. The parts of the golden ratio fill the gaps from frame to frame.
float rainStart(uint2 pixel,uint frame) {
    int3 p=int3(pixel,5);
    float a=rainDice(p)-.25*(rainDice(p+int3(1,0,0))+rainDice(p-int3(1,0,0))+rainDice(p+int3(0,1,0))+rainDice(p-int3(0,1,0)));
    float b=min(abs(a),.8); b=b<.2 ? b : .5-(.8-b)*(.8-b)/1.2;
    return frac(.5+(a<0. ? -b : b)+.61803399*(frame&1023u));
}
// Mean light of a lightning between two places of a ray.
float rainFlash(float3 eye,float3 d,float a,float b) {
    float sum=0.;
    [unroll] for(int k=0;k<4;++k) {
        int i=k<3 ? k : 4; float share=k<3 ? lamp.flash[0].w : lamp.flash[4].w;
        if(share<=0.) continue;
        float away, light=flashAlong(eye,d,a,b,lamp.flash[i].xyz,lamp.flash[i+1].xyz,.03,away);
        // Rain hangs below the cloud, which holds back what shines in it.
        sum+=share*light*exp(-away/4.)*(k<3 ? .12 : 1.);
    }
    return sum*(.5/SKY_PI)*lamp.flash[1].w;
}
// What falls along the part `span` of a ray. dice: rainStart(). foot: as cloudTrace.
RainRay rainTrace(float h,float2 eye,float3 d,float2 span,float foot,float dice) {
    RainRay o=rainNone(); o.behind=h>rainTop();
    if(span.y<=span.x) return o;
    const int steps=10; float size=(span.y-span.x)/steps, sum=0.;
    // The beam reddens slowly along the ray, so one look at the middle does. Only the shade of clouds changes quickly.
    float middle=.5*(span.x+span.y), up=skyHeight(h,d.y,middle), c=dot(d,lamp.toLight.xyz);
    float3 beam=lamp.power.rgb*skyBeam(through,smooth,max(0.,up),lamp.toLight.y,lamp.toLight.w)*rainPhase(optics,smooth,rain,c);
    // Between the clouds and the ground light has turned in the rain and haze before it arrives here, so the edges of
    // shade are soft: a random place in a disc across the beam, for each step.
    float3 east=normalize(cross(lamp.toLight.xyz,float3(.1,0,1))), north=cross(east,lamp.toLight.xyz);
    [loop] for(int i=0;i<steps;++i) {
        float a=span.x+i*size, s=a+dice*size; float3 p=float3(eye.x+d.x*s,skyHeight(h,d.y,s),eye.y+d.z*s);
        float roof, loss=rainAt(rain,p,d.xz*size,foot*s,roof);
        if(loss<=0.) continue;
        float gone=o.left*(1.-exp(-loss*size)), turn=6.2831853*frac(5.*dice+.618*i), wide=.45*sqrt(frac(11.*dice+.7549*i));
        float shade=cloudShade(p+wide*(cos(turn)*east+sin(turn)*north),skylight[17].w)/(1.+.5*loss); // Little gets deep into dense rain.
        float3 around=.5*(skylight[0].rgb*(skylight[16].w*(1.-roof))+skylight[16].rgb+skylight[8].rgb*(1.-.5*roof));
        o.light+=gone*(beam*shade+around);
        o.place+=gone*s; sum+=gone; o.first=min(o.first,s); o.left-=gone;
        if(o.left<.01) break;
    }
    o.place/=max(1e-6,sum);
    // Nothing of a flash comes from the frames before, so its grain would be seen. The middle of each step has none, and
    // steps that begin at the same places for all rays leave no mark where `span` changes.
    [branch] if(flashes()) {
        const int most=24; float left=1.; size=max(.5,(span.y-span.x)/most);
        [loop] for(int i=0;i<=most;++i) {
            float a=(floor(span.x/size)+i)*size, s=a+.5*size, roof;
            if(a>=span.y || left<.01) break;
            float3 p=float3(eye.x+d.x*s,skyHeight(h,d.y,s),eye.y+d.z*s);
            float gone=left*(1.-exp(-size*rainAt(rain,p,d.xz*size,foot*s,roof))), light=1.;
            if(gone<=0.) continue;
            // Below clouds that a game keeps darker than the rain, the light begins softly and not at a line.
            if(lamp.flash[3].w<1.) light=lerp(smoothstep(-.1,.8,cloudBase(p.xz)-p.y),1.,lamp.flash[3].w);
            o.flash+=gone*light*rainFlash(float3(eye.x,h,eye.y),d,a,a+size); left-=gone;
        }
    }
    return o;
}
#endif
