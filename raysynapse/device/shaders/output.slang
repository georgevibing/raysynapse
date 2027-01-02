// Output pass of gpu::Pipeline: meter, adapt and encode for the display.
// Scalar functions also run in the portable output tests. See docs/exposure.md.
#include "display.slang"
#ifdef OPEN_SKY
#include "steps.slang"
#else
#define hideSteps(codes,at) codes
#endif

static const uint OUTPUT_BINS=128u;
static const float METER_FLOOR=-14.f; // log2 cd/m2 of the darkest voting pixel
static const float METER_SPAN=32.f;   // log2 range covered by the bins
static const float FRACTION_SCALE=255.f;
static const uint STATE_STRIDE=16u; // float4 per view slot: 256 bytes, a WebGPU storage offset.

// Bin position of a scene luminance in cd/m2, or a negative value for a pixel
// too dark to vote. The integer part is the bin, the rest the place inside it.
float meterPosition(float luminance) {
    if(!(luminance>exp2(METER_FLOOR))) return -1.f;
    float x=(log2(luminance)-METER_FLOOR)*(float(OUTPUT_BINS)/METER_SPAN);
    return min(x,float(OUTPUT_BINS)-.001f);
}
// One frame of exponential adaptation in EV. Exact for any frame time while the
// target holds still, so the time constant is 1 / rate at every frame rate.
float adaptStep(float current,float target,float seconds,float brighter,float darker) {
    float rate=target>current ? brighter : darker;
    return current+(target-current)*(1.f-exp(-seconds*rate));
}

// Sharpening. A pixel gains contrast against its four neighbours, less where they already
// differ, so that no channel leaves 0 to 1. The bounds follow Robust Contrast-Adaptive
// Sharpening in AMD FidelityFX Super Resolution 1. Works on values from sharpenEncode.
static const float SHARPEN_MOST=.1875f; // Largest weight of one neighbour.
// Most negative weight for one channel. low and high span the pixel and its neighbours.
float sharpenLimit(float low,float high) {
    return max(-low/(4.f*max(high,1.e-5f)),(1.f-high)/min(4.f*low-4.f,-1.e-5f));
}
// noise is how far the pixel stands out from the mean of its neighbours, over their whole
// range: 1 for a lone grain, which gets half.
float sharpenWeight(float limit,float noise,float strength) {
    return max(-SHARPEN_MOST,min(limit,0.f))*strength*(1.f-.5f*clamp(noise,0.f,1.f));
}
float sharpenMix(float middle,float neighbours,float weight) {
    return (weight*neighbours+middle)/(4.f*weight+1.f);
}

#ifndef __cplusplus
// Mirrors OutputFrame in output.hpp, which lists the free bits and the other mirrors. An option in frame.w needs a mask in
// both comparisons of that word below.
struct OutputFrame {
    float4 exposure; // x pre-exposure gain, y automatic, z cut, w seconds
    float4 adapt;    // x brighter, y darker, z compensation, w EV100 without votes
    float4 meter;    // x low, y high, z minimum, w maximum
    float4 tone;     // Finish: filmic, temperature, contrast, saturation
    float4 display;  // x HDR, y headroom, z output scale, w finish active
    uint4 view;      // x state slot, y width, z height, w bloom pyramid levels (0 without)
    uint4 frame;     // x this view's frame number, y bloom mix and z sharpening as float bits, w alpha is a depth
};
[[vk::binding(0,0)]] ConstantBuffer<OutputFrame> output : register(b0);

#ifdef METER
[[vk::binding(1,0)]] Texture2D<float4> scene : register(t0);
[[vk::binding(2,0)]] RWStructuredBuffer<Atomic<uint>> bins : register(u0);
groupshared Atomic<uint> localCount[OUTPUT_BINS];
groupshared Atomic<uint> localFraction[OUTPUT_BINS];

// One vote per 2x2 block. Alpha holds the pre-exposed luminance, or a negative
// marker for inspection views that must not vote.
[shader("compute")][numthreads(16,16,1)]
void meterScene(uint3 id:SV_DispatchThreadID,uint index:SV_GroupIndex) {
    if(index<OUTPUT_BINS) {
        localCount[index].store(0u);
        localFraction[index].store(0u);
    }
    GroupMemoryBarrierWithGroupSync();
    uint2 pixel=id.xy*2u;
    if(all(pixel<output.view.yz)) {
        float4 c=scene.Load(int3(int2(pixel),0));
        float exposed=output.frame.w!=0u ? dot(max(0,c.rgb),float3(.2126,.7152,.0722)) : c.a;
        float position=exposed>=0. ? meterPosition(exposed/output.exposure.x) : -1.;
        if(position>=0.) {
            uint bin=uint(position);
            localCount[bin].add(1u);
            localFraction[bin].add(uint((position-float(bin))*FRACTION_SCALE+.5));
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if(index<OUTPUT_BINS) {
        uint count=localCount[index].load();
        if(count!=0u) {
            bins[index].add(count);
            bins[OUTPUT_BINS+index].add(localFraction[index].load());
        }
    }
}
#endif

#ifdef ADAPT
[[vk::binding(2,0)]] RWStructuredBuffer<uint> bins : register(u0);
[[vk::binding(3,0)]] RWStructuredBuffer<float4> states : register(u1);
groupshared uint counts[OUTPUT_BINS];
groupshared uint fractions[OUTPUT_BINS];

// One group. Read and clear the histogram, then one thread forms the trimmed
// mean and steps the view's state: x EV100, y gain, z metered EV100, w valid.
[shader("compute")][numthreads(128,1,1)]
void adaptExposure(uint index:SV_GroupIndex) {
    counts[index]=bins[index];
    fractions[index]=bins[OUTPUT_BINS+index];
    bins[index]=0u;
    bins[OUTPUT_BINS+index]=0u;
    GroupMemoryBarrierWithGroupSync();
    if(index!=0u) return;
    float total=0.;
    for(uint i=0u;i<OUTPUT_BINS;++i) total+=float(counts[i]);
    float lo=total*output.meter.x, hi=total*output.meter.y;
    float before=0., kept=0., sum=0.;
    for(uint i=0u;i<OUTPUT_BINS;++i) {
        float count=float(counts[i]);
        if(count==0.) continue;
        float taken=max(0.,min(before+count,hi)-max(before,lo));
        before+=count;
        if(taken>0.) {
            float inside=float(fractions[i])/(FRACTION_SCALE*count);
            sum+=taken*(METER_FLOOR+(float(i)+inside)*(METER_SPAN/float(OUTPUT_BINS)));
            kept+=taken;
        }
    }
    uint slot=output.view.x*STATE_STRIDE;
    float4 last=states[slot];
    bool valid=last.w>0. && output.exposure.z==0.;
    float metered, target;
    if(kept>0.) {
        metered=sum/kept+3.; // EV100 = log2(L * 100 / 12.5)
        target=clamp(metered,output.meter.z,output.meter.w)-output.adapt.z;
    } else {
        metered=valid ? last.z : output.adapt.w;
        target=valid ? last.x : output.adapt.w;
    }
    float ev=valid ? adaptStep(last.x,target,output.exposure.w,output.adapt.x,output.adapt.y) : target;
    states[slot]=float4(ev,exp2(-ev)/1.2,metered,1.);
    states[slot+1u]=float4(asfloat(output.frame.x),total,target,0.);
}
#endif

#ifdef DISPLAY
[[vk::binding(1,0)]] Texture2D<float4> scene : register(t0);
#ifdef ADAPTIVE_RESOLVE
StructuredBuffer<uint> tiles : register(t1);
#else
[[vk::binding(4,0)]] StructuredBuffer<float4> states : register(t1);
#endif
// Level 0 of the bloom pyramid (bloom.slang), the sum of every level. Read only when view.w > 0.
[[vk::binding(5,0)]] Texture2D<float4> bloomSum : register(t2);
[[vk::binding(6,0)]] SamplerState bloomEdges : register(s0);

// The normalized pyramid blur at a view pixel: a 3x3 tent over level 0, whose texel
// centres lie at half the view's pixel coordinates, divided by the number of levels.
// Four filtered samples, as bloomTent in bloom.slang.
float3 bloomGlow(float2 pixel) {
    uint w,h;
    bloomSum.GetDimensions(w,h);
    float2 texel=1./float2(w,h);
    float2 at=pixel*.5-.5, base=floor(at), f=at-base;
    float2 a=(base-.5+(2.-f)/(3.-2.*f))*texel, b=(base+1.5+f/(1.+2.*f))*texel;
    float2 share=(3.-2.*f)*.25;
    float3 low=lerp(bloomSum.SampleLevel(bloomEdges,b,0).rgb,bloomSum.SampleLevel(bloomEdges,float2(a.x,b.y),0).rgb,share.x);
    float3 high=lerp(bloomSum.SampleLevel(bloomEdges,float2(b.x,a.y),0).rgb,bloomSum.SampleLevel(bloomEdges,a,0).rgb,share.x);
    return lerp(low,high,share.y)*(1./float(output.view.w));
}

// Maps exposed light to 0 to 1 and back, with nearly perceptually uniform steps.
float3 sharpenEncode(float3 c) { return sqrt(c/(1.+max(c.r,max(c.g,c.b)))); }
float3 sharpenDecode(float3 c) { c*=c; return c/max(1.-max(c.r,max(c.g,c.b)),1e-5); }
float3 sharpenTap(int2 pixel,float gain) {
    int2 last=int2(output.view.yz)-1;
    return sharpenEncode(max(0,scene.Load(int3(clamp(pixel,int2(0,0),last),0)).rgb*gain));
}
float3 sharpened(int2 pixel,float3 exposed,float gain,float strength) {
    float3 e=sharpenEncode(exposed);
    float3 a=sharpenTap(pixel+int2(0,-1),gain), b=sharpenTap(pixel+int2(-1,0),gain);
    float3 c=sharpenTap(pixel+int2(1,0),gain), d=sharpenTap(pixel+int2(0,1),gain);
    float3 low=min(e,min(min(a,b),min(c,d))), high=max(e,max(max(a,b),max(c,d))), sum=a+b+c+d;
    float limit=max(sharpenLimit(low.r,high.r),max(sharpenLimit(low.g,high.g),sharpenLimit(low.b,high.b)));
    float3 luma=float3(.25,.5,.25);
    float span=max(dot(high-low,luma),1e-5);
    float weight=sharpenWeight(limit,abs(dot(sum*.25-e,luma))/span,strength);
    return sharpenDecode(saturate(float3(sharpenMix(e.r,sum.r,weight),sharpenMix(e.g,sum.g,weight),sharpenMix(e.b,sum.b,weight))));
}

float4 vsOutput(uint id:SV_VertexID):SV_Position {
    float2 xy=float2((id<<1u)&2u,id&2u);
    return float4(xy*float2(2,-2)+float2(-1,1),0,1);
}
float3 encodeHdr(float3 display) {
#if defined(WEB) && !defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
    // The extended canvas reads sRGB-encoded values with 1 at the system's SDR white.
    return float3(srgbEncode(display.r),srgbEncode(display.g),srgbEncode(display.b));
#else
    return display*output.display.z; // scRGB: 1 is 80 nits
#endif
}
float4 psOutput(float4 position:SV_Position):SV_Target0 {
    float4 c=scene.Load(int3(int2(position.xy),0));
    bool hdr=output.display.x>0.;
    if(output.frame.w==0u && c.a<0.) {
        // Inspection views are display codes already. Show them at paper white.
        if(!hdr) return float4(c.rgb,1);
#if defined(WEB) && !defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
        return float4(c.rgb,1);
#else
        float3 lin=float3(srgbDecode(c.r),srgbDecode(c.g),srgbDecode(c.b));
        return float4(lin*output.display.z,1);
#endif
    }
#ifdef ADAPTIVE_RESOLVE
    // Manual SDR only. Apply after tone mapping and keep this out of both histories.
    uint2 p=uint2(position.xy);
    uint address=tiles[(p.y/8)*((output.view.y+7)/8)+p.x/8];
    float stable=float(address>>20)/1023.;
    address&=0xfffffu;
    float shift=0.;
    [branch] if(address>=256u) shift=asfloat(tiles[address-256u+(p.y%8)*8+p.x%8]);
    float3 rgb=toFinishedDisplay(max(0.,c.rgb),output.tone);
    float3 y=float3(.2126,.7152,.0722);
    float here=dot(y,rgb);
    // Each aligned quad already has two of the four adjacent display values.
    // Read before diverging on confidence. Clamp partial quads at the view boundary.
    float2 pair=float2(QuadReadAcrossX(here),QuadReadAcrossY(here));
    [branch] if(stable==0.) return float4(saturate(rgb+shift/255.),1.);
    int2 end=int2(output.view.yz)-1;
    int2 d=2*int2(p&1u)-1;
    pair=select(int2(p)-d>end,here.xx,pair);
    float4 taps=float4(pair.x,0.,pair.y,0.);
    [unroll] for(int k=0;k<2;++k) {
        int2 site=clamp(int2(p)+(k==0 ? int2(d.x,0) : int2(0,d.y)),0,end);
        taps[k*2+1]=dot(y,toFinishedDisplay(max(0.,scene.Load(int3(site,0)).rgb),output.tone));
    }
    // Attenuate each axis across a steep edge.
    float2 residual=here-.5*(taps.xz+taps.yw);
    float2 slope=abs(taps.xz-taps.yw);
    float2 detail=residual*(1.-smoothstep(.06,.32,slope));
    float high=dot(detail,float2(1.,1.))*255.;
    float delta=clamp(high*.70,-4.75,4.75);
    return float4(saturate(rgb+clamp(delta*stable+shift,-4.75,4.75)/255.),1.);
#else
    float gain=output.exposure.y>0. ? states[output.view.x*STATE_STRIDE].y : output.exposure.x;
    float scale=gain/output.exposure.x, sharpen=asfloat(output.frame.z);
    // Sharpen the scene before the bloom is added.
    [branch] if(sharpen>0.) c.rgb=sharpened(int2(position.xy),max(0,c.rgb*scale),scale,sharpen)/scale;
    // The pyramid is linear, so mixing it in at the stored pre-exposure and scaling after
    // is the same as at the displayed gain. Metering read the alpha, before the glow.
    [branch] if(output.view.w>0u) c.rgb=lerp(c.rgb,bloomGlow(position.xy),asfloat(output.frame.y));
    float3 exposed=max(0,c.rgb*scale);
    if(!hdr) {
        if(output.display.w>0.) return float4(hideSteps(toFinishedDisplay(exposed,output.tone),position.xy),1);
        return float4(hideSteps(toDisplay(exposed),position.xy),1);
    }
    return float4(encodeHdr(toOutputDisplay(exposed,output.tone,output.display.y)),1);
#endif
}
#endif
#endif
