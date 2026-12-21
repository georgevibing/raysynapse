// The prefiltered previous frame for rough screen-space reflections (Quality::screenReflections).
// reflectFirst halves the source into mip 0, premultiplied by coverage
// (history alpha above zero is a surface, zero is sky), and reflectReduce halves each mip into the
// next. The next frame's scene pass reads it as a cone of the reflected ray (Uludag 2014).
// See shaders/reflections.slang and docs/reflections.md.

[[vk::binding(0,0)]] Texture2D<float4> pyramidSource : register(t0);
[[vk::binding(1,0)]] [format("rgba16f")] WTexture2D<float4> pyramidTarget : register(u0);

[[vk::binding(2,0)]] Texture2D<float4> rangeSource : register(t1);
[[vk::binding(3,0)]] [format("rgba16f")] WTexture2D<float4> rangeTarget : register(u1);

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
#ifdef WEB
    // The full-size camera supplies dimensions for the combined mirror/front pass.
    // Crop before colour taps and bounds reduction, including the last odd row.
    if(first) {
        uint w,h;
        rangeSource.GetDimensions(w,h);
        if(sh>h) {
            sw=w-w/4;
            sh=h-h/4;
        }
    }
#endif
    int2 size=int2(sw,sh), p=int2(id)*2;
    float4 sum=pyramidTap(p,size,first)+pyramidTap(p+int2(1,0),size,first)+
               pyramidTap(p+int2(0,1),size,first)+pyramidTap(p+int2(1,1),size,first);
    pyramidTarget.Store(id,min(sum*.25,65000.));
    // Exclude sky. The last cell absorbs any odd trailing row or column.
    int2 end=min(size,p+2);
    if(id.x+1==tw) end.x=size.x;
    if(id.y+1==th) end.y=size.y;
    float2 bounds=float2(65504,0);
    for(int y=p.y;y<end.y;y++) for(int x=p.x;x<end.x;x++) {
#ifdef WEB
        float4 t=first ? pyramidSource.Load(int3(x,y,0)) : rangeSource.Load(int3(x,y,0));
#else
        float4 t=rangeSource.Load(int3(x,y,0));
#endif
        float2 pair=first ? t.aa : t.rg;
        if(pair.y>0) bounds=float2(min(pair.x,bounds.x),max(pair.y,bounds.y));
    }
    rangeTarget.Store(id,float4(bounds,0,0));
}
[shader("compute")]
[numthreads(8,8,1)]
void reflectFirst(uint3 id:SV_DispatchThreadID) { pyramidStep(id.xy,true); }
[shader("compute")]
[numthreads(8,8,1)]
void reflectReduce(uint3 id:SV_DispatchThreadID) { pyramidStep(id.xy,false); }
