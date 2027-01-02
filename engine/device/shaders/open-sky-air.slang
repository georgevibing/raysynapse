// The clear air of Quality::openSky, as four small tables.
//   csThrough  how much of a beam reaches a height from a direction outside
//   csAgain    light that the air scatters more than once
//   csView     the whole sky from the camera: molecules and repeated scattering apart from the haze, whose
//              bright forward lobe the picture adds at every pixel
//   csLobes    the mean light of the sky and its slope along each axis, for whatever is lit by it
// After Hillaire, A Scalable and Production Ready Sky and Atmosphere Rendering Technique (2020), with the standard
// atmosphere, three wavelengths, and multiple scattering that is iterated to convergence and keeps its direction.
#include "open-sky.slang"
#include "open-sky-night.slang"
#ifndef SKY_AIR_BOUND // Defined by files that declare smooth, around, through and again at other bindings.
#include "types.slang"

[[vk::binding(1,0)]] SamplerState smooth : register(s0);
[[vk::binding(2,0)]] SamplerState around : register(s1);
[[vk::binding(3,0)]] Texture2D<float4> through : register(t0);
[[vk::binding(4,0)]] Texture2D<float4> again : register(t1);
#endif

#ifdef THROUGH
[[vk::binding(8,0)]] [format("rgba16f")] WTexture2D<float4> throughOut : register(u0);
[numthreads(8,8,1)]
void csThrough(uint3 id:SV_DispatchThreadID) {
    float2 size=float2(256,64);
    if(any(float2(id.xy)>=size)) return;
    float h, mu;
    throughRay(float2(id.xy)/(size-1.),h,mu);
    float end=skyTop(h,mu);
    float3 depth=0;
    const int steps=40;
    [loop] for(int i=0;i<steps;++i) {
        float a=float(i)/steps, b=float(i+1)/steps; // Finer near the receiving height, because haze lies low.
        depth+=airAt(skyHeight(h,mu,end*.5*(a*a+b*b))).loss*(end*(b*b-a*a));
    }
    throughOut.Store(id.xy,float4(exp(-depth),1));
}
#endif

// Multiply scattered light at a height and for a height of the sun, for a beam of 1 above the air. Six blocks of 32x32:
// the logarithm of its mean over all directions; its first moment upward and then toward the sun, as shares of that
// mean, where 1 is a beam; and its second moments up-up, side-side and up-side, the first two minus the 1/3 of uniform
// light. The alpha of the first three rows is the irradiance of the sky on the ground at the three wavelengths, also as
// a logarithm.
static const float AGAIN_SIZE=32., AGAIN_BLOCKS=6.;
struct Again { float3 mean, up, side, upUp, sideSide, upSide; };
float againColumn(float mu) { return (.5+.5*sign(mu)*sqrt(min(1.,abs(mu)*(mu<0. ? 2.5 : 1.))))*(AGAIN_SIZE-1.)+.5; }
Again againAt(float h,float mu) {
    float2 at=float2(againColumn(mu),sqrt(saturate(h/sky.shell.x))*(AGAIN_SIZE-1.)+.5)/float2(AGAIN_SIZE,AGAIN_BLOCKS*AGAIN_SIZE);
    Again a;
    a.mean=exp2(again.SampleLevel(smooth,at,0).rgb);
    a.up=again.SampleLevel(smooth,at+float2(0,1./AGAIN_BLOCKS),0).rgb;
    a.side=again.SampleLevel(smooth,at+float2(0,2./AGAIN_BLOCKS),0).rgb;
    a.upUp=again.SampleLevel(smooth,at+float2(0,3./AGAIN_BLOCKS),0).rgb;
    a.sideSide=again.SampleLevel(smooth,at+float2(0,4./AGAIN_BLOCKS),0).rgb;
    a.upSide=again.SampleLevel(smooth,at+float2(0,5./AGAIN_BLOCKS),0).rgb;
    return a;
}
// Irradiance of the sky on level ground at the sea: pi times its mean radiance.
float3 againGround(float mu) {
    float x=againColumn(mu)/AGAIN_SIZE, y=AGAIN_BLOCKS*AGAIN_SIZE;
    return exp2(float3(again.SampleLevel(smooth,float2(x,.5/y),0).a,again.SampleLevel(smooth,float2(x,1.5/y),0).a,
        again.SampleLevel(smooth,float2(x,2.5/y),0).a));
}
// In-scattering of that light into a ray, per kilometre. Haze scatters forward, so the direction of the light matters:
// most comes from the side of the sun, and more from the horizon than from above. The first moment fits a lobe to that,
// and the second corrects its next order. `up` and `side`: cosines of the ray to the two axes.
float3 againScattered(Again a,Air air,float up,float side) {
    float g=sky.hazeLoss.w;
    float3 toward=a.up*up+a.side*side, lean=min(.98,sqrt(a.up*a.up+a.side*a.side));
    float3 k=max(1e-3,1.+g*g*lean*lean-2.*g*toward);
    float3 shape=7.5*(a.sideSide*side*side+a.upUp*up*up+2.*a.upSide*up*side-(a.sideSide+a.upUp)*(1.-up*up-side*side));
    float3 lobe=(1.-g*g*lean*lean)/(k*sqrt(k))+g*g*(shape-2.5*(3.*toward*toward-lean*lean));
    return a.mean*(air.molecules*(1.+.1*shape)+air.haze*max(.05,lobe));
}

// Light that is added to a ray at one place, per kilometre. The light of the haze does not include phaseHaze() of its
// source yet.
struct AirLight {
    float3 thin;     // From the molecules, and what was scattered before.
    float3 haze;     // From the sun by the haze.
    float3 moonHaze; // From the moon by the haze.
    float3 loss;     // Extinction per kilometre.
};
// Effect of clouds on the light at the current place. A pass that has the values sets them before airLight() or
// airOnward().
static float skyShade=1.; // Transmittance for the beams of sun and moon.
static float skyPass=1.;  // Transmittance for the light of the sky.
static float3 skyGrey=0;  // Mean radiance that the clouds transmit from all directions instead.
// Light that the air under clouds scatters along a ray, for an irradiance of pi from the clouds, by the sine of the
// elevation of the ray. Closed clouds are darker toward the horizon than overhead, and haze scatters forward.
float3 skyUnder(float y) { return .41+(y>0. ? .6 : .3)*y+.5*sky.ground.rgb; }
static float skyReach=1.; // Share of the air that counts, for airOnward(). Before surfaces it is sky.airTint.w.
void airFrom(float h,float3 d,float t,float there,float tilt,Air air,float4 body,float3 light,inout float3 thin,out float3 haze) {
    float along=dot(d,body.xyz), high=clamp(((sky.ground.w+h)*body.y+t*along)/(sky.ground.w+there),-1.,1.);
    float3 beam=skyBeam(through,smooth,there,high,body.w)*skyShade;
    Again a=againAt(there,high);
    float side=(along-tilt*high)/sqrt(max(1e-4,1.-high*high));
    thin+=light*(air.molecules*phaseMolecules(along)*beam+againScattered(a,air,tilt,side)*skyPass);
    haze=light*air.haze*beam;
}
// The place is `t` kilometres along the unit direction d from height h.
AirLight airLight(float h,float3 d,float t) {
    float there=max(0.,skyHeight(h,d.y,t)), tilt=skyTilt(h,d.y,t,there);
    Air air=airAt(there);
    AirLight a;
    a.loss=air.loss;
    a.thin=(air.molecules+air.haze)*skyGrey;
    a.moonHaze=0;
    airFrom(h,d,t,there,tilt,air,sky.sun,sky.sunLight.rgb,a.thin,a.haze);
    [branch] if(sky.moonLight.g>0.) airFrom(h,d,t,there,tilt,air,sky.moon,sky.moonLight.rgb,a.thin,a.moonHaze);
    return a;
}

// Phase functions of haze and molecules for sun and moon, averaged over a ray and its neighbours up to `width` radians
// away. The glow of haze around the sun is narrower than a cell of a coarse grid, which would undersample it.
struct AirPhases { float sun, moon; };
AirPhases airPhases(float3 d,float width) {
    AirPhases p;
    p.sun=0;
    p.moon=0;
    float3 side=normalize(cross(d,abs(d.y)<.9 ? float3(0,1,0) : float3(1,0,0))), over=cross(side,d);
    [loop] for(int i=0;i<16;++i) {
        float2 at=((float2(i&3,i>>2)+.5)*.5-1.)*width;
        float3 e=normalize(d+side*at.x+over*at.y);
        p.sun+=phaseHaze(dot(e,sky.sun.xyz))/16.;
        p.moon+=phaseHaze(dot(e,sky.moon.xyz))/16.;
    }
    return p;
}
// Integrates along the unit direction d from height h, from one distance in kilometres to the next. `light` is the
// in-scattered light and `left` the transmittance, both at the three wavelengths. Start with 0 and 1. Aerial
// perspective and the sky use the same sum, so they match at the horizon.
void airOnward(float h,float3 d,AirPhases p,float from,float to,inout float3 light,inout float3 left) {
    AirLight air=airLight(h,d,.5*(from+to));
    float3 step=exp(-air.loss*((to-from)*skyReach)), weight=left*(1.-step)/max(1e-9,air.loss);
    light+=weight*(air.thin+air.haze*p.sun+air.moonHaze*p.moon);
    left*=step;
}

#ifdef AGAIN
[[vk::binding(8,0)]] [format("rgba16f")] WTexture2D<float4> againOut : register(u0);
// Light that reaches height h from direction d under a sun of 1. `share` accumulates the share of a uniform light that
// is scattered back from that direction.
float3 againRay(float h,float3 d,float3 toSun,float phase,inout float3 share) {
    float ground=skyGround(h,d.y), end=ground>0. ? ground : skyTop(h,d.y), r=sky.ground.w;
    float along=dot(d,toSun);
    bool known=again.Load(int3(0,int(AGAIN_SIZE),0)).a>0.;
    float3 light=0, left=1.;
    const int steps=12;
    [loop] for(int i=0;i<steps;++i) {
        float a=float(i)/steps, b=float(i+1)/steps;
        float from=a*a*end, to=b*b*end, t=.5*(from+to), there=max(0.,skyHeight(h,d.y,t));
        Air air=airAt(there);
        float3 step=exp(-air.loss*(to-from)), weight=left*(1.-step)/max(1e-9,air.loss);
        float high=clamp(((r+h)*toSun.y+t*along)/(r+there),-1.,1.), tilt=skyTilt(h,d.y,t,there);
        float3 beam=skyBeam(through,smooth,there,high,.00465), more=0;
        if(known) {
            Again q=againAt(there,high);
            float side=(along-tilt*high)/sqrt(max(1e-4,1.-high*high));
            more=againScattered(q,air,tilt,side);
        }
        light+=weight*(beam*(air.molecules*phaseMolecules(along)+air.haze*phase)+more);
        share+=weight*(air.molecules+air.haze);
        left*=step;
    }
    if(ground>0.) {
        float high=clamp(((r+h)*toSun.y+ground*along)/r,-1.,1.);
        float3 falls=skyBeam(through,smooth,0.,high,.00465)*max(0.,high);
        if(known) falls+=againGround(high);
        light+=left*sky.ground.rgb/SKY_PI*falls;
        share+=left*sky.ground.rgb;
    }
    return light;
}
// After sunset the high air is lit from a strip a few degrees thick along the horizon. With a quarter of these
// directions the sky at dusk is a quarter too dark, or red instead of blue.
static const uint AGAIN_WAYS=256u;
groupshared float3 againLight[AGAIN_WAYS], againShare[AGAIN_WAYS], againFalls[AGAIN_WAYS];
// Directions of half a sphere, dense around the horizon that is seen from height h and toward the sun: with a sun 9
// degrees below the horizon nearly all light comes from there. w: share of the sphere that this one stands for.
float4 againWay(float n,float h) {
    float t=2.*(n+.5)/AGAIN_WAYS-1., low=skyHorizon(h), side=t<0. ? 1.+low : 1.-low, u=frac(.61803399*n);
    float y=low+side*t*(.15+.85*abs(t)), w=SKY_PI*u*(.25+.75*u), s=sqrt(max(0.,1.-y*y));
    return float4(s*cos(w),y,s*sin(w),side*(.15+1.7*abs(t))*(.25+1.5*u)/AGAIN_WAYS);
}
// Starts from an estimate, and each pass brings the table closer to its fixed point. Bind the table of the last pass as
// `again`, or one filled with zero. Three passes after an abrupt change of the air are close to converged.
// 32x32 groups, one for each place. Each thread samples one direction. The light is symmetric about the plane through
// sun and zenith, so half of a sphere is sufficient.
[numthreads(256,1,1)]
void csAgain(uint3 place:SV_GroupID,uint n:SV_GroupIndex) {
    if(any(place.xy>=uint2(AGAIN_SIZE))) return;
    // While weather changes the air, a frame updates one of the heights and keeps the others.
    uint first=uint(sky.work.y);
    bool keep=place.y<first || place.y>=first+uint(sky.work.z);
    float2 uv=float2(place.xy)/(AGAIN_SIZE-1.);
    float k=2.*uv.x-1., mu=k*abs(k)*(k<0. ? .4 : 1.), g=sky.hazeLoss.w, h=max(.0005,uv.y*uv.y*sky.shell.x*.9999);
    float3 toSun=float3(sqrt(saturate(1.-mu*mu)),mu,0), light=0, share=0, falls=0;
    [branch] if(!keep) {
        // Few directions undersample the narrow glow of the haze. Normalized to keep its energy.
        float all=0.;
        [loop] for(uint i=0u;i<AGAIN_WAYS;++i) {
            float4 way=againWay(i,h);
            all+=phaseWide(dot(way.xyz,toSun),g)*4.*SKY_PI*way.w;
        }
        float3 d=againWay(n,h).xyz;
        light=againRay(h,d,toSun,phaseWide(dot(d,toSun),g)/all,share);
        [branch] if(place.y<3u) { // Cosine-weighted directions for level ground.
            float y=sqrt(1.-(n+.5)/AGAIN_WAYS), w=SKY_PI*frac(.61803399*n), s=sqrt(1.-y*y);
            float3 unused=0;
            d=float3(s*cos(w),y,s*sin(w));
            falls=againRay(.0005,d,toSun,phaseWide(dot(d,toSun),g),unused);
        }
    }
    againLight[n]=light;
    againShare[n]=share;
    againFalls[n]=falls;
    GroupMemoryBarrierWithGroupSync();
    // The first six threads write one block each.
    if(n>=uint(AGAIN_BLOCKS)) return;
    uint2 at=place.xy+uint2(0,n*uint(AGAIN_SIZE));
    float4 last=again.Load(int3(int2(at),0));
    if(keep) { againOut.Store(at,last); return; }
    float3 mean=0, sum=0;
    share=0;
    falls=0;
    [loop] for(uint i=0u;i<AGAIN_WAYS;++i) {
        float4 d=againWay(i,h);
        float3 part=againLight[i]*d.w;
        mean+=part;
        share+=againShare[i]*d.w;
        falls+=againFalls[i]*(SKY_PI/AGAIN_WAYS);
        sum+=part*(n==1u ? d.y : n==2u ? d.x : n==3u ? d.y*d.y : n==4u ? d.x*d.x : d.x*d.y);
    }
    if(n>0u) { // First and second moments.
        sum/=max(1e-30,mean);
        againOut.Store(at,float4(n<3u ? clamp(sum,-1.,1.) : n<5u ? sum-1./3. : sum,1));
        return;
    }
    if(again.Load(int3(0,int(AGAIN_SIZE),0)).a>0.) {
        // Over-relaxation, which converges faster over white ground or in thick haze.
        float3 before=exp2(last.rgb);
        mean=max(.25*before,before+(mean-before)/max(.3,1.-.5*share));
    } else mean/=max(.05,1.-share);
    againOut.Store(at,float4(log2(max(1e-18,mean)),place.y<3u ? log2(max(1e-18,falls[place.y])) : 0.));
}
#endif

#ifdef VIEW
[[vk::binding(8,0)]] [format("rgba16f")] WTexture2D<float4> viewOut : register(u0);
[[vk::binding(9,0)]] [format("rgba16f")] WTexture2D<float4> hazeOut : register(u1);
[numthreads(8,8,1)]
void csView(uint3 id:SV_DispatchThreadID) {
    if(any(float2(id.xy)>=SKY_VIEW)) return;
    float h=max(sky.eye.w,.0005), r=sky.ground.w;
    bool ground;
    float3 d=viewRay(id.xy,h,ground);
    float b=(r+h)*d.y, c=h*(2.*r+h);
    float start=0., end=ground ? c/(-b+sqrt(max(0.,b*b-c))) : skyTop(h,d.y);
    if(h>sky.shell.x) { // From outside. The ring of air ends at the border of the picture.
        float over=(h-sky.shell.x)*(2.*r+h+sky.shell.x);
        start=over/(-b+sqrt(max(0.,b*b-over)));
    }
    float3 thin=0, haze=0, moonHaze=0, left=1.;
    const int steps=32;
    [loop] for(int i=0;i<steps;++i) {
        float a=float(i)/steps, z=float(i+1)/steps;
        if(start<=0.) { a*=a; z*=z; } // Finer near the eye.
        float from=lerp(start,end,a), to=lerp(start,end,z);
        AirLight air=airLight(h,d,.5*(from+to));
        float3 step=exp(-air.loss*(to-from)), weight=left*(1.-step)/max(1e-9,air.loss);
        thin+=weight*air.thin;
        haze+=weight*air.haze;
        moonHaze+=weight*air.moonHaze;
        left*=step;
    }
    float band=skyBand(h,d);
    thin*=band; haze*=band; moonHaze*=band;
    if(ground) {
        // The bare planet, where no geometry of the scene covers it.
        float high=clamp(((r+h)*sky.sun.y+end*dot(d,sky.sun.xyz))/r,-1.,1.);
        float3 falls=sky.sunLight.rgb*(skyBeam(through,smooth,0.,high,sky.sun.w)*max(0.,high)+againGround(high));
        if(sky.moonLight.g>0.) {
            high=clamp(((r+h)*sky.moon.y+end*dot(d,sky.moon.xyz))/r,-1.,1.);
            falls+=sky.moonLight.rgb*(skyBeam(through,smooth,0.,high,sky.moon.w)*max(0.,high)+againGround(high));
        }
        thin+=left*sky.ground.rgb/SKY_PI*falls;
    }
    // SkyLook::horizonGlow has no practical limit, and infinity in a half float would become NaN in skyColour.
    viewOut.Store(id.xy,min(float4(thin,moonHaze.r)*sky.clock.w,60000.));
    hazeOut.Store(id.xy,min(float4(haze,moonHaze.b)*sky.clock.w,60000.));
}
#endif

#ifdef LOBES
[[vk::binding(5,0)]] Texture2D<float4> view : register(t2);
[[vk::binding(6,0)]] Texture2D<float4> haze : register(t3);
[[vk::binding(8,0)]] RWStructuredBuffer<float4> lobesOut : register(u0);
// One group. 512 directions; the lower half of the sphere shows the lit ground. Sun and moon are not included.
[numthreads(1,1,1)]
void csLobes() {
    float h=max(sky.eye.w,.0005);
    float3 mean=0, x=0, y=0, z=0;
    const int rays=512;
    [loop] for(int n=0;n<rays;++n) {
        float up=1.-2.*(n+.5)/rays, w=2.39996323*n, s=sqrt(1.-up*up);
        float3 d=float3(s*cos(w),up,s*sin(w));
        float2 uv=viewPlace(d,h);
        float4 a=view.SampleLevel(around,uv,0), b=haze.SampleLevel(around,uv,0);
        // A smooth lobe of the same energy, because there are few directions.
        float3 light=(a.rgb+b.rgb*phaseWide(dot(d,sky.sun.xyz),sky.hazeLoss.w)
            +viewMoon(a.a,b.a)*phaseWide(dot(d,sky.moon.xyz),sky.hazeLoss.w))/sky.clock.w+nightAir(through,smooth,d,h);
        mean+=light; x+=light*d.x; y+=light*d.y; z+=light*d.z;
    }
    // As detail::environmentLobes: irradiance over pi, as a mean and a slope for each axis.
    mean/=rays; x*=2./rays; y*=2./rays; z*=2./rays;
    lobesOut[0]=float4(skyColour(mean),0);
    float3 m[3]={sky.colour[0].rgb,sky.colour[1].rgb,sky.colour[2].rgb};
    lobesOut[1]=float4(dot(m[0],x),dot(m[1],x),dot(m[2],x),0);
    lobesOut[2]=float4(dot(m[0],y),dot(m[1],y),dot(m[2],y),0);
    lobesOut[3]=float4(dot(m[0],z),dot(m[1],z),dot(m[2],z),0);
}
#endif
