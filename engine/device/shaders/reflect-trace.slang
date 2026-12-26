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
#if defined(MULTISAMPLED) && !defined(MIRROR_HISTORY)
#define RAW_MS_MIRROR 1
[[vk::binding(8,0)]] Texture2DMS<float4> mirrorImage : register(t5);
#else
[[vk::binding(8,0)]] Texture2D<float4> mirrorImage : register(t5);
#endif
[[vk::binding(9,0)]] Texture2D<float4> mirrorColour : register(t6);
[[vk::binding(10,0)]] Texture2D<float4> mirrorDepth : register(t7);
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

float4 mirrorPoint(int2 coord) {
    int2 q=clamp(coord,int2(0),int2(reflection.mirror.xy)-1);
#ifdef RAW_MS_MIRROR
    return mirrorImage.Load(q,0);
#else
    return mirrorImage.Load(int3(q,0));
#endif
}

#ifndef RAW_MS_MIRROR
// Reduce the virtual image with coverage. For an empty destination only
// covered neighbours can scatter into it. Interpolate the depth moment and
// coverage together, so crossing a coarse cell never selects a new maximum.
float mirrorRadius(float aperture,float receiver,float distance) {
    return aperture*saturate(1.-receiver/max(1e-5,distance));
}
float2 levelUV(float2 target,uint2 size,uint level) {
    float2 cells=float2(max(uint2(1),size>>level));
    return target/(float(2u<<level)*cells);
}
// Gather contributions in fixed bands. A source contributes to the two
// levels bracketing its own projected support. Moving past an empty
// destination can no longer change the radius of every tap at once.
float4 planarScatter(float2 target,uint2 size,uint levels,float depth,float aperture,float rough) {
    float4 light=0.;
    // Keep the full signal for narrow cones. Beyond a 1/16 slope
    // ease into the fallback as the footprint doubles in width.
    float broad=smoothstep(1./16.,1./8.,rough*rough);
    uint last=min(levels-1,uint(ceil(log2(max(1.,aperture)))));
    [loop] for(uint level=0;level<=last;level++) {
        float stride=float(2u<<level);
        [unroll] for(int k=0;k<4;k++) {
            float2 offset=(float2(k&1,k>>1)-.5)*(.70710678*stride);
            float2 uv=levelUV(target+offset,size,level);
            float2 moment=mirrorDepth.SampleLevel(reflectClamp,uv,float(level)).zw;
            float radius=mirrorRadius(aperture,depth,moment.x/max(moment.y,1.e-6));
            float desired=clamp(log2(max(1.,radius))-.5,0.,float(last));
            float weight=saturate(1.-abs(desired-float(level)));
            // Beyond the support of the four taps hand the remaining
            // solid angle to the prefiltered probe (or sky).
            weight*=lerp(1.,min(1.,4./stride),broad);
            light+=mirrorColour.SampleLevel(reflectClamp,uv,float(level))*(.25*weight);
        }
    }
    // Overlapping depth bands share the same area.
    return light/max(1.,light.a);
}
#endif

// Reflection fixes every point on the receiver, so screen UV with X
// reversed addresses the virtual camera, even for an oblique plane.
float4 planarHit(float3 origin,float3 n,float rough,float2 fragment,out float covered,out float contact) {
    contact=0.;
    covered=0.;
    float3 delta=origin-reflection.center.xyz;
    float2 edge=float2(reflection.tangent.w,reflection.bitangent.w)
               -abs(float2(dot(delta,reflection.tangent.xyz),dot(delta,reflection.bitangent.xyz)));
    float alignment=dot(n,reflection.plane.xyz);
    float depth=dot(origin-reflection.currentEye.xyz,reflection.currentForward.xyz);
    float reach=reflection.limits.y*(reflection.march.x>32.?1.:.75);
    if(abs(dot(delta,reflection.plane.xyz))>.002 || alignment<.99 || depth>reach ||
       rough>=reflection.center.w || any(edge<0.)) return 0.;
    float2 uv=fragment/float2(reflection.viewport.xy);
    float2 target=float2(1.-uv.x,uv.y)*reflection.mirror.xy;
    // At the finite border fade to the ordinary trace. Inside, an empty
    // texel proves that an old screen hit cannot occupy that direction.
    covered=smoothstep(0.,max(.001,depth/reflection.viewport.y),min(edge.x,edge.y))*
            smoothstep(.99,1.,alignment)*(1.-smoothstep(.85*reach,reach,depth));
    // At matching sample density the mirror is an integer crop. Bounds
    // outside that crop were proven empty before submitting the view.
    if(reflection.currentForward.w==3.) {
        float2 offset=floor(.5*(float2(reflection.viewport.xy)-reflection.mirror.xy));
        target=float2(float(reflection.viewport.x)-fragment.x,fragment.y)-offset;
        if(any(target<0.) || any(target>=reflection.mirror.xy)) return 0.;
    }
    float4 hit=mirrorPoint(int2(target));
    // A close opaque hit blocks light arriving along this same ray.
    // Fade over the first few virtual pixels away from the contact.
    if(hit.a>0. && depth>0.)
        contact=1.-smoothstep(1.,4.,reflection.mirror.y*abs(hit.a-depth)/depth);
    float4 light=float4(hit.rgb,hit.a>0.?1.:0.);
#ifndef RAW_MS_MIRROR
    // Temporal sampling consumes the virtual camera at fractional pixel
    // positions. Preserve holes and silhouette coverage across that read.
    if(rough<.2 && reflection.currentForward.w==2.) {
        int2 start=int2(floor(target-.5));
        float2 f=frac(target-.5);
        light=0.;
        [unroll] for(int k=0;k<4;k++) {
            int2 offset=int2(k&1,k>>1);
            float2 weight=1.-abs(float2(offset)-f);
            float4 tap=mirrorPoint(start+offset);
            if(tap.a>0.) light+=float4(tap.rgb,1.)*weight.x*weight.y;
        }
    }
#endif
    [branch] if(rough>=.2) {
#ifdef RAW_MS_MIRROR
        // At four camera samples avoid a second pair of mip chains. Read
        // the footprint directly at the mirrored sample positions.
        float distance=hit.a;
        float radius=.5*rough*rough*reflection.mirror.y;
        if(distance<=0.) {
            for(int i=0;i<4;i++) {
                float2 off=float2(i&1,i>>1)-.5;
                distance=max(distance,mirrorPoint(int2(target+off*radius)).a);
            }
        }
        radius*=saturate(1.-depth/max(1e-4,distance));
        float4 sum=0;
        [loop] for(int k=0;k<16;k++) {
            float2 off=(float2(k&3,k>>2)-1.5)*.5;
            int2 q=clamp(int2(target+radius*off),int2(0),int2(reflection.mirror.xy)-1);
            float4 t=mirrorImage.Load(q,k&3);
            sum+=float4(t.rgb,t.a>0.?1.:0.);
        }
        light=sum/16.;
#else
        uint w,h,levels;
        mirrorColour.GetDimensions(0,w,h,levels);
        float aperture=.5*reflection.mirror.y*rough*rough;
        float radius=mirrorRadius(aperture,depth,hit.a);
        float4 scattered=planarScatter(target,uint2(w,h),levels,depth,aperture,rough);
        light=lerp(light,scattered,hit.a>0. ? saturate(radius) : 1.);
#endif
    }
    return float4(light.rgb*reflection.mirror.z/max(1e-5,light.a),light.a);
}

// The longest indirect axis on either device is 65535 workgroups. Split
// the append list into rows so the last 8x8 tile of a large target fits too.
[[vk::binding(11,0)]] RWStructuredBuffer<Atomic<uint>> tiles : register(u1);
[[vk::binding(0,1)]] RWStructuredBuffer<Atomic<uint>> arguments : register(u2);
static const uint rowLength=16384u;
groupshared uint eligible[64];
groupshared float4 sharedRay[64];

[shader("compute")]
[numthreads(1,1,1)]
void reflectResetCS(uint3 id:SV_DispatchThreadID) {
    tiles[0].store(0);
    tiles[1].store(0);
    arguments[0].store(0);
    arguments[1].store(0);
    arguments[2].store(1);
}

struct Receiver {
    float3 origin, n;
    float rough, cover, contact;
    float4 planar;
    bool reverse, trace;
};

Receiver receiver(int2 p) {
    Receiver r;
    r.origin=r.n=0.;
    r.cover=r.contact=r.rough=0.;
    r.planar=0.;
    r.reverse=r.trace=false;
    if(any(p>=int2(reflection.viewport.xy))) return r;
    int2 front=p;
#ifdef WEB
    // A shared render pass puts the front surface below the mirrored view.
    // Separate attachments have exactly the output height, even at reduced scale.
    uint imageWidth,imageHeight;
#ifdef MULTISAMPLED
    uint sampleCount;
    normals.GetDimensions(imageWidth,imageHeight,sampleCount);
#else
    normals.GetDimensions(imageWidth,imageHeight);
#endif
    front.y+=int(imageHeight-reflection.viewport.w);
#endif
#ifdef MULTISAMPLED
    float4 surface=normals.Load(front,0), location=positions.Load(front,0);
#else
    float4 surface=normals.Load(int3(front,0)), location=positions.Load(int3(front,0));
#endif
    uint2 code=uint2(surfaceCode(surface.w),surfaceCode(location.w));
    r.reverse=(code.x&1024u)!=0;
    r.rough=float(((code.x>>10)&30u)|((code.y>>10)<<5))/1000.;
    if(surface.w!=0 && r.rough<reflection.limits.w) {
        r.n=surfaceNormal(code);
        r.origin=surface.xyz+location.xyz;
        if(reflection.mirror.w>0.)
            r.planar=planarHit(r.origin,r.n,r.rough,float2(p)+.5,r.cover,r.contact);
        r.trace=r.cover<1. && reflection.limits.x>0.;
    }
    return r;
}

void storeReflection(uint2 p,Receiver r,float4 reflected) {
    if(r.cover>0.) {
        float weight=r.cover*r.planar.a*reflection.mirror.w;
        float tail=(1.-r.cover)*reflected.a;
        reflected=float4((r.planar.rgb*weight+reflected.rgb*tail)/max(1e-8,weight+tail),weight+tail);
    }
    if(r.cover>=1.) {
        // Reserve [4,5] for a fully covered opaque contact. The
        // transmitting layer keeps its own signed confidence.
        reflected.a=!r.reverse && reflected.a>=1. && r.contact>0. ? 4.+r.contact : 2.+reflected.a;
    }
    if(r.reverse) reflected.a=-reflected.a;
    result.Store(p,min(reflected,65000.));
}

// Finish sky, matte surfaces and complete plane answers here. Only groups
// with an outstanding ray enter the indirect dispatch.
[shader("compute")]
[numthreads(8,8,1)]
void reflectClassifyCS(uint3 id:SV_DispatchThreadID,uint lane:SV_GroupIndex) {
    Receiver r=receiver(int2(id.xy));
    if(!r.trace && all(id.xy<reflection.viewport.xy)) storeReflection(id.xy,r,0.);
    // Only the stable sharp march reads upper depth levels. The
    // dithered march needs the first level for its thickness bound.
    bool hierarchy=reflection.currentForward.w==0. && r.rough<.2;
    eligible[lane]=r.trace?(hierarchy?3u:1u):0u;
    GroupMemoryBarrierWithGroupSync();
    if(lane==0) {
        uint rays=0;
        [unroll] for(int k=0;k<64;++k) rays|=eligible[k];
        // The low bit marks the screen phase after the mirror reduction.
        if(all(id.xy==0u)) tiles[1].add(1u);
        if((rays&2u)!=0u) tiles[1].add(2u);
        if(rays!=0) {
            uint slot=tiles[0].add(1u);
            tiles[slot+2].store(id.x|(id.y<<16u));
            if(slot<rowLength) arguments[0].add(1u);
            if((slot%rowLength)==0) arguments[1].add(1u);
        }
    }
}

[shader("compute")]
[numthreads(8,8,1)]
void reflectTraceCS(uint3 group:SV_GroupID,uint3 local:SV_GroupThreadID,uint lane:SV_GroupIndex) {
    uint slot=group.x+group.y*rowLength;
    uint start=slot<tiles[0].load()?tiles[slot+2].load():0xffffffffu;
    uint2 p=uint2(start&65535u,start>>16u)+local.xy;
    Receiver r=receiver(int2(p));
    // Keep silhouettes and sharp edges at full resolution. A complete
    // rough 2x2 quad shares one cone only on a continuous surface.
    uint key=0;
    // Estimate the half-cone footprint one High rough step away (32
    // strides along the shorter screen axis). Require two full 2x2
    // intervals in the radius. A narrower cone produces block edges on
    // curved reflectors even when the quantized normals agree.
    float radius=.5*r.rough*r.rough*min(reflection.viewport.x,reflection.viewport.y)/32.;
    float distance=dot(r.origin-reflection.currentEye.xyz,reflection.currentForward.xyz);
    // Far water does so too. Its ripples are smaller than a pixel there.
    if(r.trace && (r.rough>=.2 ? radius>=4. : reflectFilm(r.rough) && distance>8.)) {
        uint3 normal=uint3(round((r.n+1.)*31.));
        key=1u+normal.x+(normal.y<<6)+(normal.z<<12)+(uint(r.rough*16.)<<18)+
            (uint(clamp(log2(max(.001,distance))*32.+384.,0.,1023.))<<22);
    }
    eligible[lane]=key;
    GroupMemoryBarrierWithGroupSync();
    uint base=lane&~9u;
    bool share=key!=0 && key==eligible[base] && key==eligible[base+1] &&
               key==eligible[base+8] && key==eligible[base+9];
    float4 traced=0.;
    if(r.trace && (!share || lane==base)) {
        float3 v=reflection.currentEye.w>0 ? -unit(reflection.currentForward.xyz) : unit(reflection.currentEye.xyz-r.origin);
        traced=reflectTrace(r.origin,r.n,v,r.rough,float2(p)+.5);
    }
    sharedRay[lane]=traced;
    GroupMemoryBarrierWithGroupSync();
    if(r.trace) storeReflection(p,r,sharedRay[share?base:lane]);
}
