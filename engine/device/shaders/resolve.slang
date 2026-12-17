#include "types.slang"
#include "constants.slang"
#include "display.slang"
#ifdef ATMOSPHERE
#include "atmosphere.slang"
[[vk::binding(5,0)]] Texture2D<float4> atmosphereAtlas : register(t3);
#endif

float3 sceneUnits(float3 stored) {
#ifdef PHOTOMETRIC
    return stored/frame.reserved[1].w;
#else
    return stored;
#endif
}
#ifdef FOUR_SAMPLES
[[vk::binding(1,0)]] Texture2DMS<float4,4> sceneColor : register(t0);
[[vk::binding(2,0)]] Texture2DMS<float4,4> motion : register(t1);

// Blend coverage in linear HDR, including transparent pixels over clear.
// Mixed-surface pixels have no single velocity. Exclude them from both
// directions of history reuse rather than averaging unrelated depths.
float4 readScene(int2 p) {
    float4 result=0;
    [unroll] for(int k=0;k<4;++k) {
        float4 c=sceneColor.Load(p,k);
        c.rgb=sceneUnits(c.rgb);
#ifdef ATMOSPHERE
        // Opaque coverage remains complete even for alpha-tested foliage.
        if(motion.Load(p,k).w!=0) c.a=1;
#else
        if(motion.Load(p,k).w==0) c.rgb+=frame.clear.rgb*(1-c.a);
#endif
        result+=c;
    }
    return result*.25;
}
float4 readMotion(int2 p) {
    float4 mv=motion.Load(p,0);
    [unroll] for(int k=1;k<4;++k) {
        float4 next=motion.Load(p,k);
#ifdef PHOTOMETRIC
        // Adjacent triangles can round differently to binary16. Allow
        // one relative half step in both depths and 1/128 pixel in motion.
        if(any(next!=mv)) {
            if(min(min(mv.z,mv.w),min(next.z,next.w))<=0.) return 0;
            if(any(abs(next.xy-mv.xy)*frame.screen.xy > 1./128.)) return 0;
            if(any(abs(next.zw-mv.zw) > min(next.zw,mv.zw)*(1./1024.))) return 0;
        }
#else
        if(any(next!=mv)) return 0;
#endif
    }
    return mv;
}
#else
[[vk::binding(1,0)]] Texture2D<float4> sceneColor : register(t0);
[[vk::binding(2,0)]] Texture2D<float4> motion : register(t1);
#endif
[[vk::binding(3,0)]] Texture2D<float4> previous : register(t2);
[[vk::binding(4,0)]] SamplerState linearClamp : register(s0);

float4 vsResolve(uint id:SV_VertexID):SV_Position {
    float2 xy=float2((id<<1u)&2u,id&2u);
    return float4(xy*float2(2,-2)+float2(-1,1),0,1);
}
float3 yCoCg(float3 rgb) {
    return float3(dot(rgb,float3(.25,.5,.25)),.5*(rgb.r-rgb.b),.25*(2*rgb.g-rgb.r-rgb.b));
}
float3 fromYCoCg(float3 y) {return float3(y.x+y.y-y.z,y.x+y.z,y.x-y.y-y.z);}

struct Resolved {
    float4 display:SV_Target0;
    float4 history:SV_Target1;
};

Resolved psResolve(float4 position:SV_Position) {
    int2 pixel=int2(position.xy);
#ifdef FOUR_SAMPLES
    float4 current=readScene(pixel);
    float4 mv=readMotion(pixel);
#else
    float4 current=sceneColor.Load(int3(pixel,0));
    current.rgb=sceneUnits(current.rgb);
    float4 mv=motion.Load(int3(pixel,0));
#endif
    float2 uv=position.xy*frame.screen.zw+mv.xy;
    float3 value=current.rgb;
#ifdef ATMOSPHERE
    // A single integration covers all empty samples, including those
    // behind transparency. Sky pixels never reproject geometry history.
    if(mv.w==0 && current.a<1 && frame.reserved[0].y!=1) {
        float3 sky=atmosphereSky(atmosphereAtlas,linearClamp,position.xy);
        value+=sky*(frame.reserved[1].x*saturate(1-current.a));
    }
#elif !defined(FOUR_SAMPLES)
    if(mv.w==0) value+=frame.clear.rgb*(1-current.a);
#endif
    // Do not filter depth across a silhouette. The photometric path
    // validates the support of the colour filter, including at a cutout.
    float weight=frame.temporal.x;
    if(weight>0&&mv.z>0&&all(uv>=0)&&all(uv<1)) {
        int2 size=int2(frame.screen.xy);
#ifdef PHOTOMETRIC
        // Validate every tap of the previous colour against the surface.
        float2 at=uv*frame.screen.xy-.5;
        int2 start=int2(floor(at));
        float2 f=frac(at);
        float4 reuse=0;
        [unroll] for(int j=0;j<4;++j) {
            int2 offset=int2(j%2,j/2);
            int2 p=clamp(start+offset,0,size-1);
            float4 c=previous.Load(int3(p,0));
            float2 w=1.-abs(float2(offset)-f);
            float coeff=c.w>0 && abs(c.w-mv.z)<max(.005,.015*mv.z) ? w.x*w.y : 0.;
            reuse+=float4(c.rgb,1)*coeff;
        }
        // Require effectively the entire bilinear footprint. Allow for
        // floating point summation of the weights at pixel boundaries.
        if(reuse.w>.99999) {
#else
        float z=previous.Load(int3(int2(uv*frame.screen.xy),0)).w;
        if(abs(z-mv.z)<max(.005,.015*mv.z)) {
#endif
            float3 mean=0,second=0,lo=1e10,hi=-1e10;
            [unroll] for(int k=0;k<9;++k) {
                int2 q=clamp(pixel+int2(k%3-1,k/3-1),0,size-1);
#ifdef FOUR_SAMPLES
                float3 xyz=yCoCg(readScene(q).rgb);
#else
                float3 xyz=yCoCg(sceneUnits(sceneColor.Load(int3(q,0)).rgb));
#endif
                mean+=xyz; second+=xyz*xyz;
                lo=min(lo,xyz); hi=max(hi,xyz);
            }
            mean/=9;
            float3 span=1.5*sqrt(abs(second/9-mean*mean));
#ifdef PHOTOMETRIC
            float3 old=yCoCg(reuse.rgb/reuse.w);
#else
            float3 old=yCoCg(previous.SampleLevel(linearClamp,uv,0).rgb);
#endif
            float3 history=fromYCoCg(clamp(old,max(lo,mean-span),min(hi,mean+span)));
            // Reduce history for fast motion and partially covered surfaces.
            float speed=length(mv.xy*frame.screen.xy);
            value=lerp(value,max(0,history),weight*saturate(current.a)/(1+.05*speed));
        }
    }
    Resolved o;
    o.display=float4(toDisplay(value*frame.ambientExposure.w),1);
#ifdef PHOTOMETRIC
    if(frame.reserved[0].y>0) {
        float linear=value[uint(frame.reserved[1].y)];
        if(frame.reserved[0].y==1) linear=value.r*(1./32768.)+value.g*256.;
        // Keep the high 24 bits of binary32. A single half fits exactly.
        // Mixed scales and sample averages can lose low mantissa bits.
        uint word=asuint(linear);
        o.display=float4(float3((word>>24)&255u,(word>>16)&255u,(word>>8)&255u)/255.,1);
    }
#endif
#ifdef ATMOSPHERE
    o.history=float4(mv.z>0?min(value,65000.):float3(0),mv.z>0?mv.w:0);
#else
    o.history=float4(value,mv.z>0?mv.w:0);
#endif
    return o;
}
