// The blur of light under a scattering surface (Quality::scatterBlur). The skin pass of transport.slang
// draws such surfaces complete and keeps their diffuse light apart. These steps follow:
//   psGather  the diffuse light of the scattering samples of a pixel, with their depth in alpha
//   psAcross  that light blurred along x
//   psHalve   a copy of either at half the size, again and again, for the taps that lie far apart
//   psAlong   blurred along y, minus what the camera program already drew, tinted. Added to the picture
// So a pixel without scattering keeps its value, and the picture is whole without these steps.
// Compile with FOUR_SAMPLES for a camera with four samples. See render::lobes::scatterKernel.
static const int TAPS=6;      // On each side of the centre.
static const int PROFILES=16; // render::lobes::scatterProfiles.
// How wide the light is that a tap stands for, over its offset. The centre's is over the first offset.
static const float SPAN[TAPS+1]={.8512,1.3025,.7435,.5787,.53,.5818,.5606};

// Mirrored by detail::ScatterFrame.
struct ScatterFrame {
    float4 lens;                        // xy: pixels a metre covers one metre away. z: 1 for a parallel camera.
                                        // w: metres between surfaces that share no light.
    float4 area;                        // xy: the view in pixels. zw: one over the size of `light` and `blurred`,
                                        // which halve evenly.
    float4 distance[PROFILES];          // rgb: metres.
    float4 kernel[PROFILES*(TAPS+1)];   // rgb: weight. a: offset in metres. The centre comes first.
};
// passes/scatter.hpp has the same numbers and registers.
[[vk::binding(0,0)]] ConstantBuffer<ScatterFrame> frame : register(b0);
#ifdef FOUR_SAMPLES
[[vk::binding(1,0)]] Texture2DMS<float4> lit : register(t1);
[[vk::binding(2,0)]] Texture2DMS<float4> pigment : register(t2);
[[vk::binding(3,0)]] Texture2DMS<float4> motion : register(t3);
static const int SAMPLES=4;
float4 at(Texture2DMS<float4> image,int2 p,int k) { return image.Load(p,k); }
#else
[[vk::binding(1,0)]] Texture2D<float4> lit : register(t1);
[[vk::binding(2,0)]] Texture2D<float4> pigment : register(t2);
[[vk::binding(3,0)]] Texture2D<float4> motion : register(t3);
static const int SAMPLES=1;
float4 at(Texture2D<float4> image,int2 p,int k) { return image.Load(int3(p,0)); }
#endif
[[vk::binding(4,0)]] Texture2D<float4> light : register(t0,space2);   // From psGather.
[[vk::binding(5,0)]] Texture2D<float4> blurred : register(t1,space2); // From psAcross.
[[vk::binding(6,0)]] SamplerState smooth : register(s0);

float4 vsScatter(uint id : SV_VertexID) : SV_Position {
    float2 uv=float2((id<<1)&2,id&2);
    return float4(uv*float2(2,-2)+float2(-1,1),0,1);
}

float4 psGather(float4 position : SV_Position) : SV_Target0 {
    int2 p=int2(position.xy);
    float3 sum=0;
    float depth=0, count=0;
    [unroll] for(int k=0;k<SAMPLES;++k) {
        float4 l=at(lit,p,k);
        if(l.a>0) {
            sum+=l.rgb;
            depth+=at(motion,p,k).w;
            count+=1;
        }
    }
    if(count==0) discard; // The image starts at zero, which no light crosses.
    return float4(sum,depth)/count;
}

// The D3D12 fractional sample can change depth enough to reject light near a moving edge.
// Use the same blend for depth and light, with explicit weights on that path.
#ifdef WEB
#define atLevel(image,uv,level) image.SampleLevel(smooth,uv,level)
#else
float4 atLevel(Texture2D<float4> image,float2 uv,float level) {
    // See scatterLevels. SampleLevel clamps for smaller views.
    float where=clamp(level,0.,6.), lower=floor(where);
    float4 a=image.SampleLevel(smooth,uv,lower);
    return lerp(a,image.SampleLevel(smooth,uv,lower+1.),where-lower);
}
#endif

// One axis of the diffusion. Light that comes from another depth travelled further, and light from
// another object is as far away as that object. What is left out goes to the other taps, so a flat
// wall of light stays as it is.
float3 spread(Texture2D<float4> image,float2 position,float4 centre,uint profile,float2 axis) {
    float scale=dot(frame.lens.xy,axis)/(frame.lens.z>0 ? 1. : centre.a);
    float3 fade=1/max(2*frame.distance[profile].rgb,1e-7);
    uint first=profile*uint(TAPS+1);
    // Half floats hold a depth to about a thousandth.
    float slack=centre.a*(1./512);
    float2 texel=frame.area.zw;
    float level=log2(SPAN[0]*frame.kernel[first+1].a*scale)-.5; // Below zero reads the light itself.
    float most=.5*min(frame.area.x,frame.area.y);               // A small view has fewer copies.
    float rim=min(.5*exp2(ceil(max(level,0.))),most);           // No blend reaches past the view.
    float4 near=atLevel(image,clamp(position,rim,frame.area.xy-rim)*texel,level);
    float3 weight=frame.kernel[first].rgb, whole=weight;
    float3 sum=weight*lerp(centre.rgb,near.rgb,exp(-max(abs(near.a-centre.a)-slack,0.)*fade));
    [unroll] for(int k=1;k<=TAPS;++k) {
        float4 tap=frame.kernel[first+uint(k)];
        level=log2(SPAN[k]*tap.a*scale)-.5;
        rim=min(.5*exp2(ceil(max(level,0.))),most);
        [unroll] for(int side=-1;side<=1;side+=2) {
            float2 q=clamp(position+axis*(float(side)*tap.a*scale),rim,frame.area.xy-rim);
            float4 l=atLevel(image,q*texel,level);
            float gap=max(abs(l.a-centre.a)-slack,0.);
            float3 w=tap.rgb*exp((tap.a-sqrt(tap.a*tap.a+gap*gap))*fade);
            sum+=w*l.rgb;
            whole+=w;
        }
    }
    return sum/max(whole,1e-6);
}
#ifdef WEB
#undef atLevel
#endif
// The mean of the scattering texels among four. Where none scatters the copy stays at zero too. So it
// does where a surface ends in front of another one: a mean of the two would carry light across. The
// next texel to the right and below counts, so that the sampler does not blend two copies of either.
float4 psHalve(float4 position : SV_Position) : SV_Target0 {
    int2 p=2*int2(position.xy);
#ifdef ENGINE_EXPERIMENTAL_VULKAN
    // A Vulkan image fetch outside the last quad need not return zero.
    uint w,h;
    light.GetDimensions(w,h);
#endif
    float4 sum=0;
    float count=0, least=1e9, most=0;
    [unroll] for(int k=0;k<9;++k) {
        int2 q=int2(k%3,k/3);
#ifdef ENGINE_EXPERIMENTAL_VULKAN
        if(any(p+q>=int2(w,h))) continue;
#endif
        float4 l=light.Load(int3(p+q,0));
        if(l.a>0) {
            least=min(least,l.a);
            most=max(most,l.a);
            if(all(q<2)) { sum+=l; count+=1; }
        }
    }
    if(count==0 || most-least>frame.lens.w) discard;
    return sum/count;
}
uint profileAt(int2 p) {
    [unroll] for(int k=0;k<SAMPLES;++k)
        if(at(lit,p,k).a>0) return min(uint(at(pigment,p,k).a*255.+.5),uint(PROFILES-1));
    return 0u;
}

float4 psAcross(float4 position : SV_Position) : SV_Target0 {
    int2 p=int2(position.xy);
    float4 centre=light.Load(int3(p,0));
    if(centre.a==0) discard;
    return float4(spread(light,position.xy,centre,profileAt(p),float2(1,0)),centre.a);
}

struct Scattered {
    float4 colour : SV_Target0;
#ifdef FOUR_SAMPLES
    uint covered : SV_Coverage;
#endif
};
Scattered psAlong(float4 position : SV_Position) {
    int2 p=int2(position.xy);
    float4 before=light.Load(int3(p,0)), centre=blurred.Load(int3(p,0));
    if(centre.a==0) discard;
    float3 change=spread(blurred,position.xy,centre,profileAt(p),float2(0,1))-before.rgb;
    // The colour of the surface and the share that scatters, over the samples it covers.
    float3 tint=0;
    float count=0;
    uint covered=0;
    [unroll] for(int k=0;k<SAMPLES;++k) {
        float share=at(lit,p,k).a;
        if(share>0) {
            float3 root=at(pigment,p,k).rgb;
            tint+=root*root*share;
            count+=1;
            covered|=1u<<uint(k);
        }
    }
    Scattered o;
    o.colour=float4(change*tint/max(count,1),0);
#ifdef FOUR_SAMPLES
    o.covered=covered;
#endif
    return o;
}
