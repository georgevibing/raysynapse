// A reflective shadow map carries directional-light flux and emitter normals.
// By default normalDepth.w stores orthographic depth plus one. Zero always means empty.
// Split depth uses .zw and moves normal.z to radianceMap.w, preserving one load per tap.
#ifdef OPEN_AIR
static float cloudLeft=1.; // Transmittance of the clouds for the sun at the surface being drawn. See psScene.
#endif
[[vk::binding(3,0)]] Texture2D<float4> normalDepth : register(t4);
[[vk::binding(4,0)]] Texture2D<float4> radianceMap : register(t5);

float casterDepth(float4 tap) {
#ifdef PHOTOMETRIC
    if(frame.reserved[3].x>0) {
        float high=tap.w+(tap.w>0?2047.:2048.);
        return (high*4096.+(tap.z+2048.))/16777216.;
    }
#endif
    return tap.w-1;
}

float sunVisibility(float3 p,float3 n) {
    const float4 f=frame.filterData;
    if(f.w<0) return 1;
    float4 clip=frame.sun.apply(float4(p+n*f.z,1));
    float2 uv=projectUV(clip);
    bool extend=false;
#ifdef PHOTOMETRIC
    extend=frame.reserved[3].y>0;
#endif
    if(any(uv<=0)||any(uv>=1)||clip.z<=0||(!extend&&clip.z>=1)) return 1;
    float cosine=saturate(dot(n,frame.direction.xyz));
    float slope=min(5,sqrt(1-cosine*cosine)/max(.001,cosine));
    // Include half a texel for rounding and the far corner of the PCF footprint.
    float bias=max(f.z/(2*f.y),.00055)+1.415*(.5+f.w)*slope/f.x;
    float sum=0;
#ifdef WEB
    // WGSL has no `precise`, and compilers move terms across a float comparison, so the code around
    // it could decide a near tie. A stored depth is a whole number of 1/2^24. Compare those.
    int limit=int(ceil((clip.z-bias)*16777216.));
#endif
    [unroll] for(int k=0;k<9;++k) {
        float2 offset=float2(k%3-1,k/3-1)*f.w;
#if defined(PHOTOMETRIC) && !defined(WEB)
        // Contraction can move a tap to the opposite side of a texel boundary.
        precise float2 xy=uv*f.x+offset;
#else
        float2 xy=uv*f.x+offset;
#endif
        int2 pixel=clamp(int2(xy),0,int(f.x)-1);
        float4 tap=normalDepth.Load(int3(pixel,0));
#ifdef WEB
        sum+=(tap.w==0||int(casterDepth(tap)*16777216.)>=limit)?1:0;
#else
        sum+=(tap.w==0||casterDepth(tap)>=clip.z-bias)?1:0;
#endif
    }
    return sum/9;
}

#ifdef LOBES
// Cubic B-spline weights of four adjacent texels.
float4 hairWeights(float f) {
    float g=1-f;
    return float4(g*g*g,3*f*f*f-6*f*f+4,3*g*g*g-6*g*g+4,f*f*f)/6;
}
// Metres between a point and the first occluder toward the sun, averaged over a few texels. Texels beside the point
// count from its own plane. `none` where the map ends.
float hairMap(float3 p,float3 n,float3 toLight,float none) {
    n*=dot(n,toLight)<0 ? -1. : 1.; // A card casts no shadow on its own back.
    const float4 f=frame.filterData;
    if(f.w<0) return none;
    float4 clip=frame.sun.apply(float4(p,1));
    float2 uv=projectUV(clip);
    if(any(uv<=0)||any(uv>=1)||clip.z<=0) return none;
    float metres=1/max(length(float3(frame.sun.x.z,frame.sun.y.z,frame.sun.z.z)),1e-9);
    // How far towards the light the plane rises over a texel, in metres.
    float3 right=unit(float3(frame.sun.x.x,frame.sun.y.x,frame.sun.z.x)), up=unit(float3(frame.sun.x.y,frame.sun.y.y,frame.sun.z.y));
    float cosine=dot(n,toLight), texel=2*f.y/f.x;
    float2 slope=float2(-dot(n,right),dot(n,up))*(texel*saturate(5*cosine)/max(cosine,.1));
    float2 at=uv*f.x-.5, part=frac(at);
    int2 base=int2(floor(at))-1;
    float4 wx=hairWeights(part.x), wy=hairWeights(part.y);
    float sum=0;
    [loop] for(int k=0;k<16;++k) {
        int2 step=int2(k&3,k>>2);
        float4 tap=normalDepth.Load(int3(clamp(base+step,0,int(f.x)-1),0));
        float rise=max(dot(slope,float2(step)-1-part),0.);
        if(tap.w!=0) sum+=wx[step.x]*wy[step.y]*max((clip.z-casterDepth(tap))*metres-rise-f.z-.5*texel,0.);
    }
    return sum;
}
#endif

float3 indirectLight(float3 p,float3 n) {
    const float4 f=frame.filterData;
    float radius=frame.bounce.y;
    if(radius<=0||frame.bounce.x<=0) return 0;
    float2 center=projectUV(frame.sun.apply(float4(p,1)));
    float3 sum=0;
    // A rotating low discrepancy disk integrates outgoing radiance over projected area.
    float turn=frame.temporal.y*2.39996323;
    [loop] for(int k=0;k<int(frame.bounce.w);++k) {
        float angle=turn+k*2.39996323;
        float2 uv=center+float2(cos(angle),sin(angle))*(radius/(2*f.y))*sqrt((k+.5)/frame.bounce.w);
        if(any(uv<0)||any(uv>=1)) continue;
        int2 texel=int2(uv*f.x);
        float4 source=normalDepth.Load(int3(texel,0));
        if(source.w==0) continue;
        float4 flux=radianceMap.Load(int3(texel,0));
#ifdef OPEN_AIR
        // A white surface reflects at most this much of the sun. Light above it is emission, which clouds do not
        // attenuate.
        flux.rgb-=min(flux.rgb,frame.radiance.rgb*(frame.reserved[1].x*.31830989))*(1.-cloudLeft);
#endif
        float2 xy=((float2(texel)+.5)/f.x)*float2(2,-2)+float2(-1,1);
        float3 delta=frame.inverseSun.apply(float4(xy,casterDepth(source),1)).xyz-p;
        float d2=max(dot(delta,delta),1e-6);
        float3 l=delta*rsqrt(d2);
        // Bound the near-field kernel to the area represented by one sample.
        float3 emitter=source.xyz;
#ifdef PHOTOMETRIC
        if(frame.reserved[3].x>0) emitter.z=flux.w;
#endif
        float cosines=saturate(dot(n,l))*saturate(-dot(emitter,l));
        sum+=flux.rgb*cosines/max(d2,radius*radius/frame.bounce.w);
    }
    return sum*(radius*radius/frame.bounce.w);
}
