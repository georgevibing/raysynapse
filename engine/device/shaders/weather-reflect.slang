// The trace of reflect-trace.slang for applications with weather, whose ground can be wet. Applications without weather
// use the plain one. Wet ground can fill the view, so there one pixel of each 2x2 traces, alternating between frames,
// and the others reuse the hits of the rays around them. Pixels as smooth as a puddle, or on another surface than that
// one, trace their own, and at high quality all do. The rays of a group are packed into its first lanes.
groupshared float4 sharedPlane[64]; // xyz normal, w distance along the view.
groupshared float4 sharedPlace[64]; // xyz place, w roughness.
groupshared uint order[64];
groupshared Atomic<uint> wanted[2];

uint chosen(uint lane,uint2 p) {
    static const uint offsets[4]={0u,9u,1u,8u};
    uint2 quad=p>>1u;
    // Without reconstruction over time a pixel that changes would flicker.
    uint turn=reflection.currentForward.w>0. ? uint(reflection.forward.w)+quad.x+2u*quad.y : 0u;
    return (lane&~9u)+offsets[turn&3u];
}
// 1 on the same smooth surface, 0 on another one.
float alike(uint lane,uint other,float normals) {
    float4 a=sharedPlane[lane], b=sharedPlane[other];
    float3 between=sharedPlace[other].xyz-sharedPlace[lane].xyz;
    float off=max(abs(dot(between,a.xyz)),abs(dot(between,b.xyz)));
    return saturate(2.-off/(.005+.004*a.w))*exp((dot(a.xyz,b.xyz)-1.)/normals)*
           saturate(1.5-6.*abs(sharedPlace[lane].w-sharedPlace[other].w));
}

[shader("compute")]
[numthreads(8,8,1)]
void reflectTraceCS(uint3 group:SV_GroupID,uint3 local:SV_GroupThreadID,uint lane:SV_GroupIndex) {
    uint slot=group.x+group.y*rowLength;
    uint start=slot<tiles[0].load()?tiles[slot+2].load():0xffffffffu;
    uint2 corner=uint2(start&65535u,start>>16u), p=corner+local.xy;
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
    static const uint SPARSE=0xffffffffu;
    // Far water at high quality shares like rough ground. Its ripples are smaller than a pixel there.
    if(r.trace && reflection.march.y<0. && reflection.march.x<=32. && r.rough>=.12) key=SPARSE;
    else if(r.trace && (r.rough>=.2 ? radius>=4. : reflectFilm(r.rough) && distance>8.)) {
        uint3 normal=uint3(round((r.n+1.)*31.));
        key=1u+normal.x+(normal.y<<6)+(normal.z<<12)+(uint(r.rough*16.)<<18)+
            (uint(clamp(log2(max(.001,distance))*32.+384.,0.,1023.))<<22);
    }
    eligible[lane]=key;
    sharedPlane[lane]=float4(r.n,distance);
    sharedPlace[lane]=float4(r.origin,r.rough);
    sharedRay[lane]=0.;
    order[lane]=0;
    if(lane<2) wanted[lane].store(0);
    GroupMemoryBarrierWithGroupSync();
    uint base=lane&~9u, pick=chosen(lane,p);
    bool sparse=key==SPARSE;
    bool share=!sparse && key!=0 && key==eligible[base] && key==eligible[base+1] &&
               key==eligible[base+8] && key==eligible[base+9];
    bool own=r.trace && (sparse ? pick==lane || eligible[pick]!=SPARSE || alike(lane,pick,.1)<.2 : !share || lane==base);
    if(own) wanted[lane>>5].or(1u<<(lane&31));
    GroupMemoryBarrierWithGroupSync();
    uint2 mask=uint2(wanted[0].load(),wanted[1].load());
    uint first=countbits(mask.x), rays=first+countbits(mask.y);
    if(own) order[lane<32 ? countbits(mask.x&((1u<<lane)-1u)) : first+countbits(mask.y&((1u<<(lane&31))-1u))]=lane;
    GroupMemoryBarrierWithGroupSync();
    [branch] if(lane<rays) {
        uint to=order[lane];
        uint2 q=corner+uint2(to&7u,to>>3u);
        Receiver o=receiver(int2(q));
        float3 v=reflection.currentEye.w>0 ? -unit(reflection.currentForward.xyz) : unit(reflection.currentEye.xyz-o.origin);
        sharedRay[to]=reflectTrace(o.origin,o.n,v,o.rough,float2(q)+.5);
    }
    GroupMemoryBarrierWithGroupSync();
    float4 traced=sharedRay[share ? base : lane];
    [branch] if(sparse && !own) {
        // The nearest four blocks. Their own weight falls with the angle between the two faces, as wide as the cone.
        int2 block=int2(local.xy>>1u), side=int2(local.xy&1u)*2-1;
        float cone=.001+8.*r.rough*r.rough*r.rough*r.rough, weights=0.;
        float4 sum=0.;
        [loop] for(int k=0;k<4;k++) {
            int2 at=block+side*int2(k&1,k>>1);
            if(any(at<0) || any(at>3)) continue;
            uint corner4=uint(at.x*2+at.y*16), other=chosen(corner4,corner+uint2(at)*2u);
            if(eligible[other]!=SPARSE) continue;
            float2 apart=float2(int2(other&7u,other>>3u)-int2(local.xy));
            float w=(alike(lane,other,cone)+(k==0 ? .001 : 0.))/(1.+.5*dot(apart,apart));
            float4 ray=sharedRay[other];
            sum+=float4(ray.rgb*ray.a,ray.a)*w;
            weights+=w;
        }
        traced=sum.a>0. ? float4(sum.rgb/sum.a,sum.a/weights) : 0.;
    }
    if(r.trace) storeReflection(p,r,traced);
}
