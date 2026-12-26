// Draws the clouds of the open sky.
//   COVER    csCloudCover    farthest surface that each traced pixel may show
//   MARCH    csCloudMarch    light and what is left of the light behind, one ray for many pixels
//   REBUILD  csCloudRebuild  puts these rays into a picture that lasts
//   CLOUDS_SHOWN             cloudsOver(), for the passes that lay them over the sky and over surfaces
// Light is exposed in all results. See docs/open-sky.md.
#include "open-sky-cloud-light.slang"

// One value for each pixel and frame that spreads well over both.
float cloudGrain(uint2 pixel,float turn) {
    return frac(52.9829189*frac(dot(float2(pixel),float2(.06711056,.00583715)))+turn*.618034);
}

#ifdef COVER
[[vk::binding(12,0)]] Texture2D<float> sceneDepth : register(t7);
[[vk::binding(30,0)]] [format("r32f")] WTexture2D<float> coverOut : register(u0);
[numthreads(8,8,1)]
void csCloudCover(uint3 id:SV_DispatchThreadID) {
    if(any(float2(id.xy)>=lamp.trace.xy)) return;
    float2 wide=sky.screen.xy/lamp.trace.xy; int2 last=int2(sky.screen.xy)-1;
    float far=0.;
    [loop] for(int i=0;i<16;++i) {
        int2 p=clamp(int2((float2(id.xy)+(float2(i&3,i>>2)+.5)/4.)*wide),0,last);
        float z=sceneDepth.Load(int3(p,0)), d=(lamp.depth.y-z*lamp.depth.w)/(z*lamp.depth.z-lamp.depth.x);
        far=max(far,d>0. && d<1e6 ? d*.001 : 1e6);
    }
    coverOut.Store(id.xy,far);
}
#endif

#ifdef MARCH
[[vk::binding(11,0)]] Texture3D<float4> depths : register(t6);
[[vk::binding(12,0)]] Texture2D<float4> through : register(t7);
[[vk::binding(13,0)]] Texture2D<float4> again : register(t8);
[[vk::binding(14,0)]] StructuredBuffer<float4> skylight : register(t9);
[[vk::binding(15,0)]] Texture2D<float> cover : register(t10);
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> traceOut : register(u0);
[[vk::binding(31,0)]] [format("rgba16f")] WTexture2D<float4> tracePlacesOut : register(u1);

// Kilometres along a ray where clouds can be, or an empty span.
float2 cloudSpan(float h,float mu) {
    float2 l=cloudLevels();
    float r=sky.ground.w, b=(r+h)*mu;
    float2 c=(l-h)*(2.*r+h+l), under=b*b+c; // under.x for the lower shell, under.y for the upper.
    if(under.y<=0.) return float2(0,-1);
    float2 root=sqrt(max(0.,under));
    float from, to;
    if(h<l.x) { from=root.x-b; to=root.y-b; if(skyGround(h,mu)>0.) return float2(0,-1); }
    else {
        from=h>l.y ? (mu<0. ? -b-root.y : -1.) : 0.;
        if(from<0.) return float2(0,-1);
        to=mu<0. && under.x>0. ? -b-root.x : root.y-b;
    }
    return float2(from,to);
}
float3 skylightAt(uint row,float k) {
    float x=clamp(k*8.-.5,0.,7.); uint a=uint(x), b=min(a+1u,7u);
    return lerp(skylight[8u*row+a].rgb,skylight[8u*row+b].rgb,x-float(a));
}
// Light that joins between the eye and `end` kilometres, and what is left.
void airBefore(float h,float3 d,float end,out float3 light,out float3 left) {
    light=0, left=1.;
    const int steps=8; float c=dot(d,sky.sun.xyz), m=dot(d,sky.moon.xyz);
    [loop] for(int i=0;i<steps;++i) {
        float a=float(i)/steps, b=float(i+1)/steps, from=a*a*end, to=b*b*end, t=.5*(from+to), there=skyHeight(h,d.y,t);
        Air air=airAt(there);
        float3 step=exp(-air.loss*(to-from)), weight=left*(1.-step)/max(1e-9,air.loss);
        [unroll] for(int k=0;k<2;++k) {
            float4 toward=k==0 ? sky.sun : sky.moon; float3 power=k==0 ? sky.sunLight.rgb : sky.moonLight.rgb;
            float tilt=clamp(((sky.ground.w+h)*toward.y+t*(k==0 ? c : m))/(sky.ground.w+there),-1.,1.), w=k==0 ? c : m;
            float2 uv=insideTexels(float2(.5+.5*sign(tilt)*sqrt(abs(tilt)),sqrt(saturate(there/sky.shell.x))),float2(32,32));
            light+=weight*power*((air.molecules*phaseMolecules(w)+air.haze*phaseHaze(w,sky.hazeLoss.w))*skyBeam(through,smooth,there,tilt,toward.w)
                +(air.molecules+air.haze)*again.SampleLevel(smooth,uv,0).rgb);
        }
        left*=step;
    }
}

[numthreads(8,8,1)]
void csCloudMarch(uint3 id:SV_DispatchThreadID) {
    if(any(float2(id.xy)>=lamp.trace.xy)) return;
    float2 pixel=(float2(id.xy)+lamp.trace.zw)*sky.screen.xy/lamp.trace.xy;
    float3 ray=skyRay(pixel); float stretch=length(ray); float3 d=ray/stretch;
    float h=max(.0005,sky.eye.w);
    float2 span=cloudSpan(h,d.y);
    float range=lamp.march.z;
    span.y=min(span.y,range);
    // Surfaces in front of every cloud hide them. Nothing else shortens a ray, or the outline of a hill would stay
    // behind in the picture that lasts.
    float far=0.;
    [loop] for(int i=0;i<9;++i) far=max(far,cover.Load(int3(clamp(int2(id.xy)+int2(i%3,i/3)-1,0,int2(lamp.trace.xy)-1),0)));
    if(span.y<=span.x || far*stretch<span.x) {
        traceOut.Store(id.xy,float4(0,0,0,1));
        tracePlacesOut.Store(id.xy,float4(span.y>span.x ? span.x : range,1e4,0,0));
        return;
    }
    float c=dot(d,lamp.toLight.xyz);
    float peak=cloudPeak(c), wide=cloudWide(c);
    float foot=length(sky.up.xyz)*2.*sky.screen.w*lamp.rebuilt.z*sky.screen.x*sky.screen.z; // Width of a rebuilt pixel at one kilometre.
    float2 l=cloudLevels();
    uint2 grainAt=uint2(pixel);
    float grain=cloudGrain(grainAt,0.);
    float left=1., t=span.x, first=-1., weights=0., places=0., glow=0.;
    float3 light=0; float shareBelow=0.;
    int steps=int(lamp.march.x), live=int(lamp.march.w);
    [loop] for(int i=0;i<steps;++i) {
        if(t>=span.y || left<.01) break;
        float there=skyHeight(h,d.y,t);
        float3 p=float3(sky.eye.x*.001+d.x*t,there,sky.eye.z*.001+d.z*t);
        float ds=(.003+.0037*t)*lamp.march.y;
        float reach=cloudReach(p);
        if(reach>.5*ds) { t+=max(reach,.5*ds); continue; }
        ds=min(ds,span.y-t);
        float s=t+ds*grain;
        there=skyHeight(h,d.y,s);
        p=float3(sky.eye.x*.001+d.x*s,there,sky.eye.z*.001+d.z*s);
        CloudHere here=cloudAt(p,max(foot*s,.001));
        float loss=here.loss*smoothstep(range,.8*range,s);
        if(loss>.01) {
            float opaque=1.-exp(-loss*ds);
            // Light comes from the front of a thick step. Stand where it does.
            float in_=-log(1.-grain*opaque)/loss;
            float3 q=p+d*(in_-ds*grain);
            if(first<0.) { first=t+in_; }
            float deep=0., at=0.;
            float size=max(.012,.35*foot*s);
            [loop] for(int k=0;k<live;++k) { // Sections toward the light, each longer than the last.
                float long=size*(k==0 ? 1. : k==1 ? 2.5 : k==2 ? 5. : 9.);
                float3 a=q+lamp.toLight.xyz*(at+.5*long);
                deep+=cloudAt(a,max(foot*s,.5*long)).loss*long; at+=long;
            }
            float4 beyond=cloudDepths(depths,q+lamp.toLight.xyz*at), around=cloudDepths(depths,q);
            float own=deep+beyond.x, all=max(own,beyond.x+beyond.y);
            float k=saturate((there-l.x)/(l.y-l.x));
            float tilt=clamp(((sky.ground.w+h)*lamp.toLight.y+s*c)/(sky.ground.w+there),-1.,1.);
            float3 beam=lamp.power.rgb*skyBeam(through,smooth,there,tilt,lamp.toLight.w)*beyond.w;
            float spread=cloudFluence(own,all,here.kind,abs(tilt))*cloudLeaving(all,c)/(4.*SKY_PI);
            float3 source=beam*((peak+wide)*exp(-.5*own)+spread);
            source+=lerp(lerp(skylightAt(2,k),skylightAt(1,k),beyond.w),skylightAt(0,k),around.z);
            light+=left*opaque*source;
            float w=left*opaque; weights+=w; places+=w*s;
            left*=1.-opaque;
        }
        t+=ds;
    }
    // A ray that ran out of light early lets nothing through.
    left=left<.01 ? 0. : (left-.01)/.99;
    float place=weights>0. ? places/weights : span.x;
    if(weights>0.) {
        float3 air, open; airBefore(h,d,place,air,open);
        light=light*open+air*(1.-left);
    }
    traceOut.Store(id.xy,float4(min(light*sky.clock.w,6e4),left));
    tracePlacesOut.Store(id.xy,float4(place,first<0. ? 1e4 : first,glow,0));
}
#endif

#ifdef REBUILD
[[vk::binding(11,0)]] Texture2D<float4> trace : register(t6);
[[vk::binding(12,0)]] Texture2D<float4> tracePlaces : register(t7);
[[vk::binding(13,0)]] Texture2D<float4> last : register(t8);
[[vk::binding(14,0)]] Texture2D<float4> lastPlaces : register(t9);
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> cloudsOut : register(u0);
[[vk::binding(31,0)]] [format("rgba16f")] WTexture2D<float4> cloudPlacesOut : register(u1);
[numthreads(8,8,1)]
void csCloudRebuild(uint3 id:SV_DispatchThreadID) {
    if(any(float2(id.xy)>=lamp.rebuilt.xy)) return;
    cloudsOut.Store(id.xy,trace.Load(int3(int2(id.xy),0)));
    cloudPlacesOut.Store(id.xy,tracePlaces.Load(int3(int2(id.xy),0)));
}
#endif

#ifdef CLOUDS_SHOWN
[[vk::binding(11,0)]] Texture2D<float4> clouds : register(t6);
[[vk::binding(12,0)]] Texture2D<float4> cloudPlaces : register(t7);
// The clouds between the eye and a surface `far` kilometres away along the ray: light, and what is left behind it.
float4 cloudsOver(float2 uv,float far) {
    float4 c=clouds.SampleLevel(smooth,uv,0);
    float4 p=cloudPlaces.SampleLevel(smooth,uv,0);
    if(far>=1e5 || c.a>=1.) return c;
    // Thinned evenly from the first cloud on, so that the mean place is right.
    float share=1.-exp(-max(0.,far-p.y)/max(.01,p.x-p.y));
    share=min(1.,share*1.02);
    float left=lerp(1.,c.a,share);
    return float4(c.rgb*share,left);
}
#endif
