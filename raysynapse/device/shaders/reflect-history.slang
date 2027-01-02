// Resolve the virtual camera before reducing its image. Its motion already
// removes the two projection jitters. Nothing here samples the real camera.
#include "types.slang"
#include "constants.slang"
#include "display.slang"

#ifdef MULTISAMPLED
[[vk::binding(1,0)]] Texture2DMS<float4> radiance : register(t0);
[[vk::binding(2,0)]] Texture2DMS<float4> velocity : register(t1);
#else
[[vk::binding(1,0)]] Texture2D<float4> radiance : register(t0);
[[vk::binding(2,0)]] Texture2D<float4> velocity : register(t1);
#endif
[[vk::binding(3,0)]] Texture2D<float4> previous : register(t2);
[[vk::binding(4,0)]] [format("rgba16f")] WTexture2D<float4> resolved : register(u0);

float4 observation(int2 p,out float4 mv) {
#ifdef MULTISAMPLED
    mv=0.;
    float4 sum=0.;
    [unroll] for(int k=0;k<4;k++) {
        float4 t=radiance.Load(p,k);
        if(t.a>0.) {
            if(mv.w<=0. || t.a<mv.w) mv=velocity.Load(p,k);
            sum+=float4(t.rgb,1.);
        }
    }
    return float4(sum.rgb/max(1.,sum.a),mv.w);
#else
    mv=velocity.Load(int3(p,0));
    return radiance.Load(int3(p,0));
#endif
}

float3 yCoCg(float3 rgb) {
    return float3(dot(rgb,float3(.25,.5,.25)),.5*(rgb.r-rgb.b),.25*(2*rgb.g-rgb.r-rgb.b));
}
float3 fromYCoCg(float3 y) {return float3(y.x+y.y-y.z,y.x+y.z,y.x-y.y-y.z);}

[shader("compute")]
[numthreads(8,8,1)]
void reflectHistoryCS(uint3 id:SV_DispatchThreadID) {
    uint w,h;
    resolved.GetDimensions(w,h);
    if(any(id.xy>=uint2(w,h))) return;
    int2 p=int2(id.xy),size=int2(frame.screen.xy);
    // Mips cover the reserved extent even when this tier draws less.
    if(any(p>=size)) {
        resolved.Store(id.xy,float4(0.));
        return;
    }
    float4 mv;
    float4 tap=observation(p,mv);
    if(tap.w<=0.) {
        resolved.Store(id.xy,float4(0.));
        return;
    }
    float3 value=tap.rgb;
    // The main resolve consumes the mirror in the *current* jittered
    // camera. Its history grid also kept the previous projection shift.
    float2 at=float2(p)+(mv.xy-frame.jitter.zw)*frame.screen.xy;
    if(frame.temporal.x>0. && mv.z>0. && all(at>=-.5) && all(at<frame.screen.xy-.5)) {
        int2 start=int2(floor(at));
        float2 f=frac(at);
        float4 reuse=0.;
        float confidence=1.;
        [unroll] for(int k=0;k<4;k++) {
            int2 offset=int2(k&1,k>>1);
            float4 c=previous.Load(int3(clamp(start+offset,0,size-1),0));
            float2 weight=1.-abs(float2(offset)-f);
            float error=abs(c.w-mv.z), tolerance=max(.005,.015*mv.z);
            float coeff=c.w>0 && error<tolerance ? weight.x*weight.y : 0.;
            if(frame.finishBloom.w>=2.)
                confidence=min(confidence,1.-coeff*(1.-historySupport(error/tolerance)));
            reuse+=float4(c.rgb,1)*coeff;
        }
        // Match the photometric resolve's depth support, variance clip,
        // pre-exposure and speed response in the virtual view's own pixels.
        if(reuse.w>.99999) {
            float3 mean=0,second=0,lo=1e10,hi=-1e10;
            [unroll] for(int j=0;j<9;j++) {
                int2 q=clamp(p+int2(j%3-1,j/3-1),0,size-1);
                float4 unused;
                float3 xyz=yCoCg(observation(q,unused).rgb);
                mean+=xyz; second+=xyz*xyz;
                lo=min(lo,xyz); hi=max(hi,xyz);
            }
            mean/=9;
            float3 span=1.5*sqrt(abs(second/9-mean*mean));
            // Direct SDR does not have an exposure buffer. Its scale is one.
            float scale=frame.temporal.w==0. ? 1. : abs(frame.temporal.w);
            float3 old=yCoCg(reuse.rgb/reuse.w*scale);
            float3 history=fromYCoCg(clamp(old,max(lo,mean-span),min(hi,mean+span)));
            float speed=length(mv.xy*frame.screen.xy);
            value=lerp(value,max(0.,history),frame.temporal.x*confidence/(1.+.05*speed));
        }
    }
    resolved.Store(id.xy,float4(min(value,65000.),tap.w));
}
