// The clear air of Quality::openSky, as four small tables.
//   csThrough  how much of a beam reaches a height from a direction outside
//   csAgain    light that the air scatters more than once
//   csView     the whole sky from the camera: molecules and repeated scattering apart from the haze, whose
//              bright forward lobe the picture adds at every pixel
//   csLobes    the mean light of the sky and its slope along each axis, for whatever is lit by it
#include "open-sky.slang"
#include "types.slang"

[[vk::binding(1,0)]] SamplerState smooth : register(s0);
[[vk::binding(2,0)]] SamplerState around : register(s1);
[[vk::binding(3,0)]] Texture2D<float4> through : register(t0);
[[vk::binding(4,0)]] Texture2D<float4> again : register(t1);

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
        float a=float(i)/steps, b=float(i+1)/steps;
        depth+=airAt(skyHeight(h,mu,end*.5*(a+b))).loss*(end/steps);
    }
    throughOut.Store(id.xy,float4(exp(-depth),1));
}
#endif

float3 againAt(float h,float mu) {
    return again.SampleLevel(smooth,insideTexels(float2(.5+.5*sign(mu)*sqrt(abs(mu)),sqrt(saturate(h/sky.shell.x))),float2(32,32)),0).rgb;
}

#ifdef AGAIN
[[vk::binding(8,0)]] [format("rgba16f")] WTexture2D<float4> againOut : register(u0);
[numthreads(8,8,1)]
void csAgain(uint3 id:SV_DispatchThreadID) {
    float2 uv=float2(id.xy)/31.;
    if(any(id.xy>=32u)) return;
    float k=2.*uv.x-1., mu=sign(k)*k*k, h=max(.0005,uv.y*uv.y*sky.shell.x*.9999);
    float3 toSun=float3(sqrt(saturate(1.-mu*mu)),mu,0);
    float3 light=0, share=0;
    const int rays=64, steps=20;
    [loop] for(int n=0;n<rays;++n) {
        float y=1.-2.*(n+.5)/rays, w=2.39996323*n, s=sqrt(1.-y*y);
        float3 d=float3(s*cos(w),y,s*sin(w));
        float ground=skyGround(h,d.y), end=ground>0. ? ground : skyTop(h,d.y);
        float3 left=1.;
        [loop] for(int i=0;i<steps;++i) {
            float a=float(i)/steps, b=float(i+1)/steps;
            float from=a*a*end, to=b*b*end, t=.5*(from+to), there=skyHeight(h,d.y,t);
            Air air=airAt(there);
            float3 scatter=air.molecules+air.haze, step=exp(-air.loss*(to-from));
            float tilt=clamp(((sky.ground.w+h)*mu+t*dot(d,toSun))/(sky.ground.w+there),-1.,1.);
            float3 weight=left*(1.-step)/max(1e-9,air.loss);
            light+=weight*scatter*skyBeam(through,smooth,there,tilt,.00465)/(4.*SKY_PI);
            share+=weight*scatter;
            left*=step;
        }
        if(ground>0.) {
            float tilt=clamp(((sky.ground.w+h)*mu+ground*dot(d,toSun))/sky.ground.w,-1.,1.);
            light+=left*sky.ground.rgb/SKY_PI*skyBeam(through,smooth,0.,tilt,.00465)*max(0.,tilt);
        }
    }
    light/=rays; share/=rays;
    againOut.Store(id.xy,float4(light/max(1e-3,1.-share),1));
}
#endif

#if defined(VIEW)
// Light scattered toward height h along the unit direction d, up to `end` kilometres. `haze` still lacks its phase
// for the sun, `hazeMoon` for the moon.
void airGathered(float h,float3 d,float end,int steps,out float3 thin,out float3 haze,out float3 left) {
    thin=0, haze=0, left=1.;
    float sunPhase=phaseMolecules(dot(d,sky.sun.xyz)), moonPhase=phaseMolecules(dot(d,sky.moon.xyz));
    float moonHaze=phaseHaze(dot(d,sky.moon.xyz),sky.hazeLoss.w);
    [loop] for(int i=0;i<steps;++i) {
        float a=float(i)/steps, b=float(i+1)/steps;
        float from=a*a*end, to=b*b*end, t=.5*(from+to), there=skyHeight(h,d.y,t);
        Air air=airAt(there);
        float3 step=exp(-air.loss*(to-from)), weight=left*(1.-step)/max(1e-9,air.loss);
        float r=sky.ground.w;
        float sunTilt=clamp(((r+h)*sky.sun.y+t*dot(d,sky.sun.xyz))/(r+there),-1.,1.);
        float moonTilt=clamp(((r+h)*sky.moon.y+t*dot(d,sky.moon.xyz))/(r+there),-1.,1.);
        float3 sun=sky.sunLight.rgb*skyBeam(through,smooth,there,sunTilt,sky.sun.w);
        float3 moon=sky.moonLight.rgb*skyBeam(through,smooth,there,moonTilt,sky.moon.w);
        float3 all=(air.molecules+air.haze)*(sky.sunLight.rgb*againAt(there,sunTilt)+sky.moonLight.rgb*againAt(there,moonTilt));
        thin+=weight*(air.molecules*(sunPhase*sun+moonPhase*moon)+air.haze*moonHaze*moon+all);
        haze+=weight*air.haze*sun;
        left*=step;
    }
}
[[vk::binding(8,0)]] [format("rgba16f")] WTexture2D<float4> viewOut : register(u0);
[[vk::binding(9,0)]] [format("rgba16f")] WTexture2D<float4> hazeOut : register(u1);
[numthreads(8,8,1)]
void csView(uint3 id:SV_DispatchThreadID) {
    uint2 size=uint2(256,144);
    if(any(id.xy>=size)) return;
    float h=clamp(sky.eye.w,.0005,sky.shell.x-.01);
    float3 d=viewRay(float2((id.x+.5)/size.x,float(id.y)/(size.y-1)),h);
    float ground=skyGround(h,d.y), end=ground>0. ? ground : skyTop(h,d.y);
    float3 thin, haze, left;
    airGathered(h,d,end,40,thin,haze,left);
    viewOut.Store(id.xy,float4(thin*sky.clock.w,1));
    hazeOut.Store(id.xy,float4(haze*sky.clock.w,1));
}
#endif

#ifdef LOBES
[[vk::binding(5,0)]] Texture2D<float4> view : register(t2);
[[vk::binding(6,0)]] Texture2D<float4> haze : register(t3);
[[vk::binding(8,0)]] RWStructuredBuffer<float4> lobesOut : register(u0);
// One group. 512 directions, the lower half of the sphere showing the lit ground.
[numthreads(1,1,1)]
void csLobes() {
    float h=clamp(sky.eye.w,.0005,sky.shell.x-.01);
    float3 mean=0, x=0, y=0, z=0;
    const int rays=512;
    [loop] for(int n=0;n<rays;++n) {
        float up=1.-2.*(n+.5)/rays, w=2.39996323*n, s=sqrt(1.-up*up);
        float3 d=float3(s*cos(w),up,s*sin(w));
        float2 uv=viewPlace(d,h);
        float3 light=view.SampleLevel(around,uv,0).rgb+haze.SampleLevel(around,uv,0).rgb*phaseHaze(dot(d,sky.sun.xyz),sky.hazeLoss.w);
        light/=sky.clock.w;
        mean+=light; x+=light*d.x; y+=light*d.y; z+=light*d.z;
    }
    // As detail::environmentLobes: irradiance over pi, as a mean and a slope for each axis.
    lobesOut[0]=float4(mean/rays,0);
    lobesOut[1]=float4(2.*x/rays,0);
    lobesOut[2]=float4(2.*y/rays,0);
    lobesOut[3]=float4(2.*z/rays,0);
}
#endif
