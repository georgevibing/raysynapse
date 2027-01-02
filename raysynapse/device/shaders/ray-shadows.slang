// SPDX-License-Identifier: MIT
// Ray-traced shadows, between the depth of a view and its colour. After a copy of the depth, three passes over the
// picture:
// FIRST traces one ray from every pixel to a point of each light, with a different point for each of 16 neighbours.
// EDGE traces more where neighbours disagree, from several positions in the pixel to several points of the light.
// The last pass filters the remaining pattern over the width of the penumbra and writes the shade in the format of
// contact-shadows.slang. ray-shadows.hpp has the constants.
struct RayLight {
    float4 place; // To the sun, or the lamp from the eye. w: 1 for a lamp.
    float4 shape; // Radius over the distance for the sun, radius of a lamp, its range, its slot from 1.
    float4 cone;  // The axis of a spot and the cosine where its light ends.
};
struct RayFrame {
    float4 centre, across, down, forward, eye;
    uint4 layout;
    float4 settle;
    RayLight lights[5];
};
[[vk::binding(0,0)]] ConstantBuffer<RayFrame> rays : register(b0);
// Two words per pixel: the visibility of each light and the width of its penumbra. Then the depth of every pixel.
[[vk::binding(2,0)]] RWStructuredBuffer<uint> work : register(u1);
#ifdef COPY
#ifdef FOUR_SAMPLES
[[vk::binding(1,0)]] Texture2DMS<float> depthImage : register(t0);
#define DEPTH(p) depthImage.Load(p,0)
#else
[[vk::binding(1,0)]] Texture2D<float> depthImage : register(t0);
#define DEPTH(p) depthImage.Load(int3(p,0))
#endif
[shader("compute")][numthreads(8,8,1)]
void rayPass(uint3 id:SV_DispatchThreadID) {
    if(any(id.xy>=rays.layout.yz)) return;
    work[(2u*rays.layout.z+id.y)*rays.layout.y+id.x]=asuint(DEPTH(int2(id.xy)));
}
#else
[[vk::binding(3,0)]] RaytracingAccelerationStructure casters : register(t1);
[[vk::binding(4,0)]] RWStructuredBuffer<uint> shade : register(u0);
#ifdef CUTOUTS
#ifdef RAYSYNAPSE_EXPERIMENTAL_VULKAN
// The 64-byte vertex stores its normal at byte 12, unlike std430 float3.
[[vk::binding(0,1)]] StructuredBuffer<float4> cornerData;
struct Corner { float2 uv; float4 c; };
Corner corner(uint index) {
    return {cornerData[4u*index+1u].zw,cornerData[4u*index+3u]};
}
#else
struct Corner { float3 p,n; float2 uv; float4 t,c; };
StructuredBuffer<Corner> corners : register(t2);
#endif
struct Cut { uint first,map; float least; uint packed; }; // For each object: triangles, texture and the smallest alpha that blocks light.
[[vk::binding(1,1)]] StructuredBuffer<uint> triangles : register(t3);
[[vk::binding(2,1)]] StructuredBuffer<Cut> cuts : register(t4);
[[vk::binding(4,1)]] Texture2D<float4> maps[] : register(t0,space1);
[[vk::binding(3,1)]] SamplerState wrap : register(s0);
bool stops(uint object,uint tri,float2 b) {
    Cut cut=cuts[object];
    uint first=cut.first+3u*tri;
#ifdef RAYSYNAPSE_EXPERIMENTAL_VULKAN
    Corner x=corner(triangles[first]), y=corner(triangles[first+1u]), z=corner(triangles[first+2u]);
#else
    Corner x=corners[triangles[first]], y=corners[triangles[first+1u]], z=corners[triangles[first+2u]];
#endif
    float3 share=float3(1.-b.x-b.y,b);
    float2 uv=share.x*x.uv+share.y*y.uv+share.z*z.uv;
    // The colour of an animated body holds its previous position.
    float alpha=cut.packed!=0u?1.:dot(share,float3(x.c.a,y.c.a,z.c.a));
    return maps[NonUniformResourceIndex(cut.map)].SampleLevel(wrap,uv,0.).a*alpha>=cut.least;
}
#endif

bool within(int2 p) { return all(p>=0) && all(p<int2(rays.layout.yz)); }
uint word(int2 p) { return uint(p.y)*rays.layout.y+uint(p.x); }
float depthOf(int2 p) { return asfloat(work[2u*rays.layout.y*rays.layout.z+word(p)]); }
float depthAt(int2 p) { return within(p)?depthOf(p):rays.down.w; }
float axialOf(float z) {
    float key=rays.centre.w*z+rays.across.w;
    return rays.forward.w>0.?key:1./key;
}
// Relative to the eye.
float3 placeOf(float2 p,float axial) {
    float2 clip=(p/float2(rays.layout.yz)*2.-1.)*float2(1,-1);
    float3 way=rays.centre.xyz+rays.across.xyz*clip.x+rays.down.xyz*clip.y;
    return rays.forward.w>0.?way+rays.forward.xyz*axial:way*axial;
}
float3 pixelPlace(int2 p,float z) { return placeOf(float2(p)+.5,axialOf(z)); }
float3 toEye(float3 p) { return rays.forward.w>0.?-rays.forward.xyz:-p; }
float across(float3 place) { return rays.eye.w*(rays.forward.w>0.?1.:abs(dot(place,rays.forward.xyz))); } // Size of a pixel in metres.
// Depth of the neighbour on an axis that is closer in depth, most likely on the same surface, and its side.
float stepAt(int2 p,int2 axis,float own,out bool after) {
    float a=depthAt(p+axis),b=depthAt(p-axis);
    float farA=a==rays.down.w?1e30:axialOf(a),farB=b==rays.down.w?1e30:axialOf(b);
    after=abs(farA-own)<=abs(farB-own);
    return after?farA:farB;
}
// The steps on the surface for one pixel across and one down.
void surfaceAt(int2 p,float z,float3 place,out float3 right,out float3 low) {
    float own=axialOf(z);
    bool east,south;
    float x=stepAt(p,int2(1,0),own,east),y=stepAt(p,int2(0,1),own,south);
    float3 a=placeOf(float2(p)+.5+(east?float2(1,0):float2(-1,0)),x);
    float3 b=placeOf(float2(p)+.5+(south?float2(0,1):float2(0,-1)),y);
    right=east?a-place:place-a;
    low=south?b-place:place-b;
}
float3 facing(float3 right,float3 low,float3 place) {
    float3 n=normalize(cross(right,low));
    return dot(n,toEye(place))<0.?-n:n;
}
// Offset of a ray's origin from the surface: above the error of a simplified mesh and of the depth.
float lift(float3 place,float z) {
    float key=abs(rays.centre.w*z)+abs(rays.across.w), axial=abs(axialOf(z));
    return rays.settle.x+across(place)+4e-7*key*(rays.forward.w>0.?1.:axial*axial);
}
// Index within a pattern of 4 x 4 pixels.
uint cellOf(int2 p) {
    uint x=uint(p.x)&3u,y=uint(p.y)&3u,both=x^y;
    return (both&1u)<<3u|(y&1u)<<2u|(both>>1u&1u)<<1u|(y>>1u&1u);
}
float2 sobol(uint i) {
    uint second=0u;
    for(uint k=0u,v=0x80000000u;k<13u;++k,v^=v>>1u) if((i>>k&1u)!=0u) second^=v;
    return float2(reversebits(i),second)*2.3283064365386963e-10;
}
float2 disc(float2 u) {
    float angle=6.28318530718*u.y;
    return sqrt(u.x)*float2(cos(angle),sin(angle));
}
// To the first triangle that stops a ray, or -1.
float trace(RayDesc ray,uint flags) {
#ifdef CUTOUTS
#ifdef RAYSYNAPSE_EXPERIMENTAL_VULKAN
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
#else
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
#endif
    q.TraceRayInline(casters,flags,1,ray);
    while(q.Proceed())
        if(stops(q.CandidateInstanceIndex(),q.CandidatePrimitiveIndex(),q.CandidateTriangleBarycentrics())) q.CommitNonOpaqueTriangleHit();
#else
#ifdef RAYSYNAPSE_EXPERIMENTAL_VULKAN
    // The KHR path builds triangles only. SkipAABBs would additionally
    // require rayTraversalPrimitiveCulling from the ray pipeline extension.
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE> q;
#else
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE> q;
#endif
    q.TraceRayInline(casters,flags,1,ray);
    while(q.Proceed()) {}
#endif
    return q.CommittedStatus()==COMMITTED_TRIANGLE_HIT?q.CommittedRayT():-1.;
}
// A flat triangle can face away from a light that the smooth surface it approximates still faces. Rays of such a pixel
// start inside the body and may leave it within about a pixel, the tolerance for a visible silhouette of the triangles.
// The shading uses the smooth normal (transport.slang, turned).
float leaving(float3 place,float turn) { return rays.settle.w*across(place)/max(-turn,.02); }
// Sine of the largest angle of a light below a face. Below that the smooth surface is unlit as well.
static const float TURNED=.25;
// Distance to the first blocker, or -1. Up to `leave` the ray ignores back faces. The part beyond is traced first,
// because on the unlit side of a body the body itself blocks nearly every ray there.
float blocked(float3 from,float3 way,float leave,float reach) {
    RayDesc ray={from+rays.eye.xyz,min(leave,reach),way,reach};
    float hit=trace(ray,RAY_FLAG_NONE);
    if(hit>=0. || leave<=0.) return hit;
    ray.TMax=ray.TMin;
    ray.TMin=0.;
    return trace(ray,RAY_FLAG_CULL_BACK_FACING_TRIANGLES);
}
// Direction and distance to a point of a light, for a surface with the normal `n`. False inside a lamp. Part of a large
// lamp close by is behind the surface. A point there is mirrored to the other side of the light.
bool aim(RayLight light,float3 from,float3 n,float2 spot,out float3 way,out float reach) {
    bool lamp=light.place.w>0.;
    float3 to=lamp?light.place.xyz-from:light.place.xyz;
    float away=length(to);
    way=to/away;
    float3 side=normalize(cross(abs(way.y)<.9?float3(0,1,0):float3(1,0,0),way)), rise=cross(way,side);
    float3 middle=way*(lamp?away:1.),aside=(side*spot.x+rise*spot.y)*(lamp?light.shape.y:light.shape.x);
    to=middle+aside;
    if(dot(n,to)<=-TURNED*length(to)) to=middle-aside;
    float whole=length(to);
    way=to/whole;
    reach=lamp?whole-light.shape.y:1e5;
    return !lamp || away>light.shape.y;
}
// Whether the place is in the range and the cone of a light. Otherwise no ray is traced.
bool reaches(RayLight light,float3 from) {
    if(light.place.w<=0.) return true;
    float3 away=from-light.place.xyz;
    float far=length(away);
    return (light.shape.z<=0. || far<light.shape.z) && dot(away,light.cone.xyz)>=light.cone.w*far;
}

#if defined(FIRST)
[shader("compute")][numthreads(8,8,1)]
void rayPass(uint3 id:SV_DispatchThreadID) {
    int2 p=int2(id.xy);
    if(!within(p)) return;
    float z=depthOf(p);
    uint result=0u;
    if(z!=rays.down.w) {
        float3 place=pixelPlace(p,z),right,low;
        surfaceAt(p,z,place,right,low);
        float3 n=facing(right,low,place),off=n*lift(place,z),from=place+off;
        float2 spot=disc(sobol(cellOf(p)));
        for(uint i=0u;i<rays.layout.w;++i) {
            float3 way; float reach;
            if(!reaches(rays.lights[i],from)) continue;
            // Low byte: lights that a ray was traced to. High byte: those it reached. A place inside a lamp is lit by
            // it.
            if(!aim(rays.lights[i],from,n,spot,way,reach)) { result|=0x101u<<i; continue; }
            float turn=dot(n,way);
            bool under=turn<=0.;
            if(turn>-TURNED) result|=(blocked(under?place-off:from,way,under?leaving(place,turn):0.,reach)<0.?0x101u:1u)<<i;
        }
    }
    shade[rays.layout.x+word(p)]=result;
}
#elif defined(EDGE)
[shader("compute")][numthreads(8,8,1)]
void rayPass(uint3 id:SV_DispatchThreadID) {
    int2 p=int2(id.xy);
    if(!within(p)) return;
    uint own=shade[rays.layout.x+word(p)],lit=0u,dark=0u;
    [loop] for(int y=-2;y<=2;++y) for(int x=-2;x<=2;++x) {
        int2 q=p+int2(x,y);
        if(!within(q)) continue;
        uint w=shade[rays.layout.x+word(q)];
        lit|=w>>8u;
        dark|=w&~(w>>8u);
    }
    uint split=rays.settle.z>0.?own&lit&dark&31u:own&31u;
    uint values=0u,widths=0u;
    float z=0.;
    float3 place=0.,right=0.,low=0.,n=0.;
    float raise=0.,pixel=1.;
    if(split!=0u) {
        z=depthOf(p);
        place=pixelPlace(p,z);
        surfaceAt(p,z,place,right,low);
        n=facing(right,low,place);
        raise=lift(place,z);
        pixel=across(place);
    }
    uint count=uint(rays.settle.y),cell=cellOf(p);
    for(uint i=0u;i<rays.layout.w;++i) {
        uint value=(own>>(8u+i)&1u)*63u,width=0u;
        if((split>>i&1u)!=0u) {
            RayLight light=rays.lights[i];
            uint arrived=0u;
            float far=0.;
            for(uint k=0u;k<count;++k) {
                float2 inside=frac(float2(.7548776662,.5698402910)*float(k+count*cell)+float2(.5,.25))-.5;
                float3 from=place+right*inside.x+low*inside.y+n*raise;
                float3 way; float reach;
                if(!aim(light,from,n,disc(frac(sobol(k+count*cell)+float2(.37,.71))),way,reach)) { ++arrived; continue; }
                float turn=dot(n,way);
                if(turn<=-TURNED) continue;
                bool under=turn<=0.;
                float t=blocked(under?from-2.*raise*n:from,way,under?leaving(place,turn):0.,reach);
                if(t<0.) { ++arrived; continue; }
                far+=light.place.w>0.?light.shape.y*t/max(reach-t,1e-3):light.shape.x*t;
            }
            value=uint(round(float(arrived)/float(count)*63.));
            // Width of the penumbra, in half pixels.
            if(arrived<count) width=uint(clamp(round(4.*far/float(count-arrived)/pixel),0.,62.))+1u;
        }
        values|=value<<(6u*i);
        widths|=width<<(6u*i);
    }
    // The bits above select the edges to filter.
    uint at=2u*word(p);
    work[at]=values;
    work[at+1u]=widths;
    if(split!=0u) shade[rays.layout.x+word(p)+rays.layout.y*rays.layout.z]=split;
    else shade[rays.layout.x+word(p)+rays.layout.y*rays.layout.z]=0u;
}
#else
[shader("compute")][numthreads(8,8,1)]
void rayPass(uint3 id:SV_DispatchThreadID) {
    int2 p=int2(id.xy);
    if(!within(p)) return;
    uint at=rays.layout.x+word(p),pixels=rays.layout.y*rays.layout.z;
    uint values=work[2u*word(p)],split=rays.settle.z>0.?shade[at+pixels]:0u;
    float z=depthOf(p);
    float open[5];
    for(uint i=0u;i<5u;++i) open[i]=float(values>>(6u*i)&63u)/63.;
    if(split!=0u) {
        float3 place=pixelPlace(p,z),right,low;
        surfaceAt(p,z,place,right,low);
        float3 n=facing(right,low,place);
        float near=1.5*across(place);
        uint seen[25],soft[25];
        [loop] for(int j=0;j<25;++j) {
            int2 q=p+int2(j%5,j/5)-2;
            float other=depthAt(q);
            bool one=other!=rays.down.w && abs(dot(n,pixelPlace(q,other)-place))<near;
            seen[j]=one?work[2u*word(q)]|0x80000000u:0u;
            soft[j]=one?work[2u*word(q)+1u]:0u;
        }
        for(uint i=0u;i<rays.layout.w;++i) {
            if((split>>i&1u)==0u) continue;
            float width=0.,known=0.;
            for(int j=0;j<25;++j) { float w=float(soft[j]>>(6u*i)&63u); if(w>0.) { width+=w-1.; known+=1.; } }
            float reach=clamp(known>0.?.25*width/known-.5:0.,0.,1.5); // A narrow edge is not filtered.
            float sum=0.,weight=0.;
            for(int j=0;j<25;++j) {
                if(seen[j]==0u) continue;
                float2 off=abs(float2(j%5,j/5)-2.);
                float2 share=saturate(reach+1.-off);
                sum+=share.x*share.y*float(seen[j]>>(6u*i)&63u);
                weight+=share.x*share.y;
            }
            open[i]=sum/(63.*weight);
        }
    }
    uint lamps=0u,sun=255u;
    for(uint i=0u;i<rays.layout.w;++i) {
        uint value=uint(round(open[i]*255.)),slot=uint(rays.lights[i].shape.w);
        if(slot==0u) sun=value;
        else lamps|=value<<(8u*slot-8u);
    }
    shade[at]=z==rays.down.w?0u:(asuint(z)&0xffffff00u)|sun;
    shade[at+pixels]=lamps;
}
#endif
#endif
