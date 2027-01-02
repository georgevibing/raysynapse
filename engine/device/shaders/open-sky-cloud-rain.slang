// Rain and snow below the clouds, for the programs that march through them. rainLook() finds the parts of a ray where
// something falls, once for all rays that lie close together, and rainTrace() returns the light from there. Without
// precipitation rainFalls() is false and nothing else here runs.
#ifndef OPEN_SKY_CLOUD_RAIN
#define OPEN_SKY_CLOUD_RAIN
#include "open-sky-cloud-light.slang"
#include "open-sky-high.slang"
#include "open-sky-rain.slang"
[[vk::binding(17,0)]] Texture2D<float4> optics : register(t12);
[[vk::binding(18,0)]] ConstantBuffer<RainFrame> rain : register(b3); // Mirrors gpu::detail::RainFrame.
static const float RAIN_RANGE=45.; // Kilometres. The air attenuates farther rain completely.

struct RainRay {
    float3 light; // Before the air between it and the eye, at the three wavelengths.
    float left;   // Share of what is behind.
    float place, first; // Kilometres to the middle of it and to where it begins, 1e4 without any.
    float flash;  // As CloudRay::flash.
    bool behind;  // It hangs behind the clouds: the eye is above them.
};
RainRay rainNone() { RainRay o; o.light=0; o.left=1.; o.place=0.; o.first=1e4; o.flash=0.; o.behind=false; return o; }
bool rainFalls() { return rain.streaks.w>0.; }

// Kilometres along a ray through the air below the clouds, or an empty span. For an eye above them it begins where the
// ray reaches the clouds.
float rainTop() { return cloudLevels().x+.7; }
float2 rainSpan(float h,float mu) {
    float top=rainTop(), r=sky.ground.w, ground=skyGround(h,mu), b=(r+h)*mu, k=b*b+(top-h)*(2.*r+h+top);
    if(h<=top) return float2(0.,min(RAIN_RANGE,ground>0. ? ground : sqrt(k)-b));
    if(ground<=0. || k<=0.) return float2(0,-1);
    float a=-b-sqrt(k);
    return float2(a,min(ground,a+RAIN_RANGE));
}
// Steps grow with the distance and begin at the same distances for all rays, so adjacent rays sample the same streaks
// without noise. Step n goes from RAIN_GROWS to the power n, less RAIN_NEAR, to where the next one begins.
static const float RAIN_NEAR=4., RAIN_GROWS=1.085;
static const int RAIN_STEPS=33; // Number of steps within RAIN_RANGE.
int rainStep(float s) { return int(floor(log2(s+RAIN_NEAR)/log2(RAIN_GROWS)+1e-3)); }
// Where something falls along rays that lie close together.
struct RainPart {
    float2 span; // Kilometres that these rays go through the air below the clouds.
    int first;   // The step that bit 0 of `steps` stands for.
    uint2 steps; // One bit for each step in which something falls.
};
RainPart rainNowhere() { RainPart o; o.span=float2(0,-1); o.first=0; o.steps=0u; return o; }
RainPart rainAlong(float2 span) { RainPart o; o.span=span; o.first=rainStep(max(0.,span.x)); o.steps=0u; return o; }
// Whether something falls in step i of the ray d. Bit 0 for the near half of the step, bit 1 for the far half. beside:
// from d to the outermost ray at its side, at one kilometre. The two halves test opposite sides.
uint rainLook(float h,float2 eye,float3 d,float2 beside,RainPart part,int i) {
    float a=pow(RAIN_GROWS,part.first+i), from=max(part.span.x,a-RAIN_NEAR), size=min(part.span.y,a*RAIN_GROWS-RAIN_NEAR)-from; uint o=0u;
    if(size<=0.) return o;
    [unroll] for(int j=0;j<2;++j) {
        float s=from+(.25+.5*j)*size; float2 at=eye+s*(d.xz+(j==0 ? -beside : beside));
        float down=max(0.,cloudBase(at)-max(0.,skyHeight(h,d.y,s)));
        at-=rain.lean.xy*(down*down);
        if(cloudRain(at+rainPush(rain,at)*down)>.001) o|=1u<<j;
    }
    return o;
}
// Combines the tests of all steps, one bit for each, those in the near halves and those in the far halves. A shower
// that is found in one half may reach into the step before or after. Dry steps at both ends of the span are left out.
void rainFound(inout RainPart part,uint2 near,uint2 far) {
    part.steps=near|far|uint2(near.x>>1u|near.y<<31u,near.y>>1u)|uint2(far.x<<1u,far.y<<1u|far.x>>31u);
    if(all(part.steps==0u)) { part.span=float2(0,-1); return; }
    int low=part.steps.x!=0u ? int(firstbitlow(part.steps.x)) : 32+int(firstbitlow(part.steps.y));
    int high=part.steps.y!=0u ? 32+int(firstbithigh(part.steps.y)) : int(firstbithigh(part.steps.x));
    part.span=float2(max(part.span.x,pow(RAIN_GROWS,part.first+low)-RAIN_NEAR),min(part.span.y,pow(RAIN_GROWS,part.first+high+1)-RAIN_NEAR));
}
// Mean light of a lightning between two places of a ray.
float rainFlash(float3 eye,float3 d,float a,float b) {
    float sum=0.;
    [unroll] for(int k=0;k<4;++k) {
        int i=k<3 ? k : 4; float share=k<3 ? lamp.flash[0].w : lamp.flash[4].w;
        if(share<=0.) continue;
        float away, light=flashAlong(eye,d,a,b,lamp.flash[i].xyz,lamp.flash[i+1].xyz,.03,away);
        // Rain hangs below the cloud, which attenuates a flash inside it.
        sum+=share*light*exp(-away/4.)*(k<3 ? .12 : 1.);
    }
    return sum*(.5/SKY_PI)*lamp.flash[1].w;
}
// Drops scatter light from behind them forward, half of it from within 26 degrees. This is the share that comes from
// above a height. y: sine of the angle by which the eye looks higher than that. Flakes scatter light over wider angles.
float rainAbove(float y) { y*=1.-.5*rain.lean.w; return .5+y/sqrt(1.+3.*y*y); }
// What falls along a ray. part: from rainFound() for all steps of the rays around it, with a span of its own. foot: as cloudTrace.
// land: kilometres to the surface that ends the ray.
RainRay rainTrace(float h,float2 eye,float3 d,RainPart part,float foot,float land) {
    float2 span=part.span;
    RainRay o=rainNone(); o.behind=h>rainTop();
    if(span.y<=span.x) return o;
    int now=rainStep(span.x); float sum=0., a=pow(RAIN_GROWS,now);
    // The colour of the beam changes slowly along the ray, so one sample at the middle is sufficient. Only the shade of
    // clouds changes quickly.
    float middle=.5*(span.x+span.y), up=skyHeight(h,d.y,middle), c=dot(d,lamp.toLight.xyz);
    float3 beam=lamp.power.rgb*skyBeam(through,smooth,max(0.,up),lamp.toLight.y,lamp.toLight.w)*rainPhase(optics,smooth,rain,c);
    // Multiple scattering in rain and haze below the clouds softens the edges of shade. Each sample uses another place
    // in a disc across the beam, the same for all rays, which avoids noise.
    float3 east=normalize(cross(lamp.toLight.xyz,float3(.1,0,1))), north=cross(east,lamp.toLight.xyz);
    // Background of the drops: land below the horizon, the sky with its other clouds above it, and the dark base of
    // their own cloud above its edge. So rain is darker than the sky, most of all close to that base.
    float3 low=skylight[8].rgb-cloudWhite(max(.0005,cloudLevels().x),skylight[18].w), base=skylight[16].rgb+.5*low;
    float3 open=skylight[0].rgb*skylight[16].w+skylight[16].rgb; float level=rainAbove(d.y), flat=sqrt(max(0.,1.-d.y*d.y));
    [loop] for(int i=0;i<=RAIN_STEPS;++i,++now) {
        // The first and the last step are clipped to the span, which avoids a visible change where the span changes.
        float from=max(span.x,a-RAIN_NEAR); a*=RAIN_GROWS; float size=min(span.y,a-RAIN_NEAR)-from, s=from+.5*size;
        if(from>=span.y) break;
        uint bit=uint(now-part.first);
        if(size<=0. || bit>63u || ((bit<32u ? part.steps.x : part.steps.y)>>(bit&31u)&1u)==0u) continue;
        float3 p=float3(eye.x+d.x*s,skyHeight(h,d.y,s),eye.y+d.z*s);
        float down, loss=rainAt(rain,p,d.xz*size,s,foot,down);
        if(loss<=0.) continue;
        float gone=o.left*(1.-exp(-loss*size)), shade=0.;
        // Three samples for each step, or a thin beam through a gap is missed in some pixels.
        [unroll] for(int j=0;j<3;++j) {
            float n=3.*now+j, turn=6.2831853*frac(.618*n), wide=.45*sqrt(frac(.5+.7549*n)), t=from+(j+.5)/3.*size;
            float3 q=float3(eye.x+d.x*t,skyHeight(h,d.y,t),eye.y+d.z*t);
            shade+=cloudShade(q+wide*(cos(turn)*east+sin(turn)*north),skylight[17].w)/3.;
        }
        shade/=1.+.5*loss; // Dense rain attenuates the light.
        float roof=rainAbove((2.*d.y-down*flat)/sqrt(4.+down*down)); // The cloud is 4 km wide.
        float3 around=low*(1.-level)+open*(level-roof)+base*roof;
        o.light+=gone*(beam*shade+around);
        o.place+=gone*s; sum+=gone; o.first=min(o.first,s); o.left-=gone;
        if(o.left<.01) break;
    }
    // Dense rain is opaque. The sky above a thick deck is many times as bright as the rain, and one percent of it would
    // be visible. cloudTrace() ends the same way.
    o.left=saturate((o.left-.01)/.99);
    o.place/=max(1e-6,sum);
    // A flash has no history, so jitter would be visible as noise. The middle of each step has none, and steps that
    // begin at the same places for all rays leave no mark where `span` changes. Only land clips them: a wall close to
    // the eye has little rain before it.
    [branch] if(flashes()) {
        const int most=24; float left=1., size=max(.5,(span.y-span.x)/most);
        [loop] for(int i=0;i<=most;++i) {
            float a=(floor(span.x/size)+i)*size, inside=min(size,land-a), s=a+.5*inside, down;
            if(a>=span.y || inside<=0. || left<.01) break;
            float3 p=float3(eye.x+d.x*s,skyHeight(h,d.y,s),eye.y+d.z*s);
            float gone=left*(1.-exp(-inside*rainAt(rain,p,d.xz*inside,s,foot,down))), light=1.;
            if(gone<=0.) continue;
            // Below clouds that the caller keeps darker than the rain, the light begins gradually.
            if(lamp.flash[3].w<1.) light=lerp(smoothstep(-.1,.8,cloudBase(p.xz)-p.y),1.,lamp.flash[3].w);
            o.flash+=gone*light*rainFlash(float3(eye.x,h,eye.y),d,a,a+inside); left-=gone;
        }
    }
    return o;
}
#endif
