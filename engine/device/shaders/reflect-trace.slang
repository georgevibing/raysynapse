// The scene attachments are temporary inputs until the first shaded draw.
#include "types.slang"
float3 unit(float3 v) { return v * rsqrt(max(dot(v,v),1e-14)); }
#include "reflections.slang"

#ifdef MULTISAMPLED
[[vk::binding(0,0)]] Texture2DMS<float4> normals : register(t0);
[[vk::binding(1,0)]] Texture2DMS<float4> positions : register(t1);
#else
[[vk::binding(0,0)]] Texture2D<float4> normals : register(t0);
[[vk::binding(1,0)]] Texture2D<float4> positions : register(t1);
#endif
[[vk::binding(6,0)]] [format("rgba16f")] WTexture2D<float4> result : register(u0);

uint surfaceCode(float value) {
    uint bits=f32tof16(value);
    return ((bits&32767u)-1024u)|((bits&32768u)>>1);
}
float3 surfaceNormal(uint2 code) {
    float2 uv=float2(code&1023u)/511.-1.;
    float3 n=float3(uv,1-abs(uv.x)-abs(uv.y));
    if(n.z<0) n.xy=(1-abs(uv.yx))*float2(uv.x<0?-1:1,uv.y<0?-1:1);
    return unit(n);
}

[shader("compute")]
[numthreads(8,8,1)]
void reflectTraceCS(uint3 id:SV_DispatchThreadID) {
    if(any(id.xy>=reflection.viewport.xy)) return;
    int2 p=int2(id.xy);
#ifdef MULTISAMPLED
    float4 surface=normals.Load(p,0), location=positions.Load(p,0);
#else
    float4 surface=normals.Load(int3(p,0)), location=positions.Load(int3(p,0));
#endif
    float4 reflected=0;
    uint2 code=uint2(surfaceCode(surface.w),surfaceCode(location.w));
    float rough=float(((code.x>>10)&30u)|((code.y>>10)<<5))/1000.;
    [branch] if(surface.w!=0 && rough<reflection.limits.w) {
        float3 n=surfaceNormal(code);
        float3 origin=surface.xyz+location.xyz;
        float3 v=reflection.currentEye.w>0 ? -unit(reflection.currentForward.xyz) : unit(reflection.currentEye.xyz-origin);
        reflected=reflectTrace(origin,n,v,rough,float2(p)+.5);
    }
    if((code.x&1024u)!=0) reflected.a=-reflected.a;
    result.Store(id.xy,min(reflected,65000.));
}
