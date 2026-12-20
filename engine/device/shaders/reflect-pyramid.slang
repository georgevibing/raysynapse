// The prefiltered previous frame for rough screen-space reflections (Quality::screenReflections).
// After each resolve, reflectFirst halves the new history into mip 0, premultiplied by coverage
// (history alpha above zero is a surface, zero is sky), and reflectReduce halves each mip into the
// next. The next frame's scene pass reads it as a cone of the reflected ray (Uludag 2014).
// See shaders/reflections.slang and docs/reflections.md.

[[vk::binding(0,0)]] Texture2D<float4> pyramidSource : register(t0);
[[vk::binding(1,0)]] [format("rgba16f")] WTexture2D<float4> pyramidTarget : register(u0);

float4 pyramidTap(int2 p,int2 size,bool first) {
    float4 t=pyramidSource.Load(int3(clamp(p,int2(0),size-1),0));
    if(!first) return t;
    float covered=t.a>0 ? 1. : 0.;
    return float4(max(t.rgb,0.)*covered,covered);
}
void pyramidStep(uint2 id,bool first) {
    uint tw,th,sw,sh;
    pyramidTarget.GetDimensions(tw,th);
    pyramidSource.GetDimensions(sw,sh);
    if(id.x>=tw || id.y>=th) return;
    int2 size=int2(sw,sh), p=int2(id)*2;
    float4 sum=pyramidTap(p,size,first)+pyramidTap(p+int2(1,0),size,first)+
               pyramidTap(p+int2(0,1),size,first)+pyramidTap(p+int2(1,1),size,first);
    pyramidTarget.Store(id,min(sum*.25,65000.));
}
[shader("compute")]
[numthreads(8,8,1)]
void reflectFirst(uint3 id:SV_DispatchThreadID) { pyramidStep(id.xy,true); }
[shader("compute")]
[numthreads(8,8,1)]
void reflectReduce(uint3 id:SV_DispatchThreadID) { pyramidStep(id.xy,false); }
