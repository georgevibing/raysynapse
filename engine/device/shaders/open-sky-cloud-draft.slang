// A flat layer with one noise. It stands in the slots of the clouds until their shaders arrive, with the same bindings.
//   NOISE    csCloudNoise    the noise, once               LEVEL    csCloudNoiseLevel  its next smaller level
//   SHADOW   csCloudShadow   the map that surfaces, fog and smoke read
//   WHOLE    csCloudWhole    the whole sky, some rows      COVER    csCloudCover       farthest surface for each ray
//   MARCH    csCloudMarch    one ray for many pixels       REBUILD  csCloudRebuild     a picture that lasts
// Mirrors gpu::detail::CloudLamp and CloudFrame in cloud-work.hpp.
#define FOG_PASS 1
#include "open-sky.slang"
#include "fog.slang"

struct CloudFrame { float4 layer, drift; };
struct CloudLamp {
    float4 toLight, power, place[3], block, shadow, part, march, trace, rebuilt, depth, flash[2];
};
[[vk::binding(1,0)]] ConstantBuffer<CloudFrame> cloud : register(b1);
[[vk::binding(2,0)]] SamplerState smooth : register(s0);
[[vk::binding(3,0)]] SamplerState wrap : register(s1);
[[vk::binding(4,0)]] Texture3D<float4> cloudNoise : register(t0);
[[vk::binding(10,0)]] ConstantBuffer<CloudLamp> lamp : register(b2);

#ifdef NOISE
[[vk::binding(30,0)]] [format("rgba8")] WTexture3D<float4> cloudNoiseOut : register(u0);
float dice(int3 c,int n) {
    uint3 v=uint3((c%n+n)%n)*uint3(1664525u,1013904223u,2654435761u)+uint3(374761393u,668265263u,2246822519u);
    v.x+=v.y*v.z; v.y+=v.z*v.x; v.z+=v.x*v.y; v^=v>>16u; v.x+=v.y*v.z; v.y+=v.z*v.x; v.z+=v.x*v.y;
    return float(v.x>>8u)/16777216.;
}
float value(float3 p,int n) {
    int3 a=int3(floor(p)); float3 f=p-float3(a); f=f*f*(3.-2.*f);
    float4 low=float4(dice(a,n),dice(a+int3(1,0,0),n),dice(a+int3(0,1,0),n),dice(a+int3(1,1,0),n));
    float4 high=float4(dice(a+int3(0,0,1),n),dice(a+int3(1,0,1),n),dice(a+int3(0,1,1),n),dice(a+int3(1,1,1),n));
    float4 m=lerp(low,high,f.z);
    return lerp(lerp(m.x,m.y,f.x),lerp(m.z,m.w,f.x),f.y);
}
[numthreads(4,4,4)]
void csCloudNoise(uint3 id:SV_DispatchThreadID) {
    float3 p=(float3(id)+.5)/64.;
    float v=.5*value(8.*p,8)+.3*value(16.*p,16)+.2*value(32.*p,32);
    cloudNoiseOut.Store(id,float4(v,v,v,1));
}
#endif
#ifdef LEVEL
[[vk::binding(30,0)]] [format("rgba8")] WTexture3D<float4> cloudNoiseOut : register(u0);
[numthreads(4,4,4)]
void csCloudNoiseLevel(uint3 id:SV_DispatchThreadID) {
    float4 sum=0;
    [unroll] for(int k=0;k<8;++k) sum+=cloudNoise.Load(int4(int3(2u*id)+int3(k&1,(k>>1)&1,k>>2),0));
    cloudNoiseOut.Store(id,.125*sum);
}
#endif

// Optical depth straight up at a place in kilometres of the scene.
float layerDepth(float2 at,float wide) {
    float2 p=(at-cloud.drift.xy)/24.;
    float n=.7*cloudNoise.SampleLevel(wrap,float3(p*1.,.3),log2(max(1.,64.*wide/24.))).x
           +.3*cloudNoise.SampleLevel(wrap,float3(p*4.,.7),log2(max(1.,256.*wide/24.))).x;
    float level=lerp(.68,.32,cloud.layer.z);
    return cloud.layer.w*cloud.layer.y*smoothstep(level-.03,level+.09,n);
}
float layerMiddle() { return cloud.layer.x+.5*cloud.layer.y; }

#ifdef SHADOW
[[vk::binding(30,0)]] RWStructuredBuffer<uint2> shadowOut : register(u0);
[numthreads(8,8,1)]
void csCloudShadow(uint3 id:SV_DispatchThreadID) {
    uint n=uint(lamp.part.y); uint2 at=uint2(id.x,id.y+uint(lamp.part.x));
    if(any(at>=n)) return;
    float3 way=lamp.toLight.xyz/max(.03,lamp.toLight.y);
    // The texel holds the place nearest to the camera that falls on it.
    float2 q=(float2(at)+.5)/float(n)*lamp.shadow.z-lamp.shadow.xy, eye=sky.eye.xz*.001;
    q+=lamp.shadow.z*round((eye-q)/lamp.shadow.z)+way.xz*(layerMiddle()-lamp.shadow.w);
    float all=.15*layerDepth(q,lamp.shadow.z/float(n))*length(way);
    float top=cloud.layer.x+cloud.layer.y;
    shadowOut[CLOUD_HEADER+at.x+n*at.y]=fogPack(float4(top,all/(cloud.layer.y*length(way)),all,exp(-all)));
}
#endif

#if defined(MARCH) || defined(WHOLE)
[[vk::binding(12,0)]] Texture2D<float4> through : register(t7);
[[vk::binding(13,0)]] Texture2D<float4> again : register(t8);
// Light that the layer adds along a ray and what it leaves, then how far away it is.
float4 layerSeen(float3 d,float wide,out float place) {
    float h=max(.0005,sky.eye.w), r=sky.ground.w, m=layerMiddle(), b=(r+h)*d.y, c=(m-h)*(2.*r+h+m), under=b*b+c;
    place=1e4;
    if(under<0. || (h<m && skyGround(h,d.y)>0.)) return float4(0,0,0,1);
    place=h<m ? sqrt(under)-b : -b-sqrt(under);
    if(place<=0. || place>lamp.march.z) { place=1e4; return float4(0,0,0,1); }
    float tilt=abs(skyTilt(h,d.y,place,m));
    float deep=layerDepth(sky.eye.xz*.001+d.xz*place,wide*place/max(.05,tilt));
    float left=exp(-.5*deep/max(.15,tilt))*smoothstep(1.,.8,place/lamp.march.z)+smoothstep(.8,1.,place/lamp.march.z);
    float sun=skyTilt(h,lamp.toLight.y,place,m);
    float3 beam=lamp.power.rgb*skyBeam(through,smooth,m,sun,lamp.toLight.w);
    float3 light=beam*(.6*exp(-.05*deep)*phaseWide(dot(d,lamp.toLight.xyz),.5)+.08*max(0.,sun))+lamp.power.rgb*.02;
    float haze=exp(-.02*place);
    return float4(skyColour(light*haze+.04*lamp.power.rgb*max(0.,sun)*(1.-haze))*(1.-left)*sky.clock.w,left);
}
#endif

#ifdef WHOLE
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> wholeOut : register(u0);
[numthreads(8,8,1)]
void csCloudWhole(uint3 id:SV_DispatchThreadID) {
    uint2 at=uint2(id.x,id.y+uint(lamp.part.x));
    if(any(float2(at)>=lamp.trace.xy)) return;
    float place;
    float4 seen=layerSeen(skyUnfold((float2(at)+.5)/lamp.trace.xy),3./lamp.trace.x,place);
    wholeOut.Store(at,float4(min(seen.rgb,6e4),seen.a));
}
#endif

#ifdef COVER
#ifdef DEPTH_SAMPLES
[[vk::binding(12,0)]] Texture2DMS<float,4> sceneDepth : register(t7);
float depthAt(int2 p,int lane) { return sceneDepth.Load(p,lane); }
#else
[[vk::binding(12,0)]] Texture2D<float> sceneDepth : register(t7);
float depthAt(int2 p,int lane) { return sceneDepth.Load(int3(p,0)); }
#endif
[[vk::binding(30,0)]] [format("r32f")] WTexture2D<float> coverOut : register(u0);
[numthreads(8,8,1)]
void csCloudCover(uint3 id:SV_DispatchThreadID) {
    if(any(float2(id.xy)>=lamp.trace.xy)) return;
    float2 wide=sky.screen.xy/lamp.trace.xy; int2 last=int2(sky.screen.xy)-1;
    float most=0.;
    [loop] for(int i=0;i<16;++i) {
        int2 p=clamp(int2((float2(id.xy)+(float2(i&3,i>>2)+.5)/4.)*wide),0,last);
        float z=depthAt(p,i&3), d=(lamp.depth.y-z*lamp.depth.w)/(z*lamp.depth.z-lamp.depth.x);
        most=max(most,d>0. && d<1e6 ? d*.001 : 1e6);
    }
    coverOut.Store(id.xy,most);
}
#endif

#ifdef MARCH
[[vk::binding(15,0)]] Texture2D<float> cover : register(t10);
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> traceOut : register(u0);
[[vk::binding(31,0)]] [format("rgba16f")] WTexture2D<float4> tracePlacesOut : register(u1);
[numthreads(8,8,1)]
void csCloudMarch(uint3 id:SV_DispatchThreadID) {
    if(any(float2(id.xy)>=lamp.trace.xy)) return;
    float3 ray=skyRay((float2(id.xy)+lamp.trace.zw)*sky.screen.xy/lamp.trace.xy); float stretch=length(ray);
    float place;
    float4 seen=layerSeen(ray/stretch,2.*length(sky.up.xyz)*sky.screen.w*lamp.rebuilt.z,place);
    if(cover.Load(int3(id.xy,0))*stretch<place) seen=float4(0,0,0,1);
    traceOut.Store(id.xy,float4(min(seen.rgb,6e4),seen.a));
    tracePlacesOut.Store(id.xy,float4(min(place,1e4),min(place,1e4),0,1));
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
    float2 uv=(float2(id.xy)+.5)/lamp.rebuilt.xy, at=uv*lamp.trace.xy-lamp.trace.zw;
    int2 a=int2(floor(at)), end=int2(lamp.trace.xy)-1; float2 f=at-float2(a);
    float4 now=0, places=0;
    [unroll] for(int k=0;k<4;++k) {
        int2 o=int2(k&1,k>>1); int3 p=int3(clamp(a+o,0,end),0); float w=(o.x==1 ? f.x : 1.-f.x)*(o.y==1 ? f.y : 1.-f.y);
        now+=w*trace.Load(p); places+=w*tracePlaces.Load(p);
    }
    float3 ray=skyRay(uv*sky.screen.xy);
    float3 v=(sky.eye.xyz-sky.previousEye.xyz)*.001-float3(cloud.drift.z,0,cloud.drift.w)+normalize(ray)*places.x;
    float z=dot(v,sky.previousForward.xyz);
    float2 ndc=float2(dot(v,sky.previousRight.xyz)/dot(sky.previousRight.xyz,sky.previousRight.xyz),dot(v,sky.previousUp.xyz)/dot(sky.previousUp.xyz,sky.previousUp.xyz))/max(z,1e-6);
    float2 was=ndc*float2(.5,-.5)+.5;
    if(lamp.rebuilt.w>0. && sky.previousEye.w>0. && z>0. && all(was>0.) && all(was<1.)) now=lerp(last.SampleLevel(smooth,was,0),now,.2);
    cloudsOut.Store(id.xy,now); cloudPlacesOut.Store(id.xy,places);
}
#endif
