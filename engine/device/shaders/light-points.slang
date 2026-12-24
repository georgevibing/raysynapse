// SPDX-License-Identifier: MIT
// The passes that fill light points (points.slang), between the depth of a view and its colour.
// PLACE picks the points. PROBES gives each the light of the probes around it. SHADE searches the
// horizon around each and SMOOTH evens out the noise of that search. A frame runs those it needs.
#define LIGHT_POINTS 1
#define POINT_PLACE 1
#include "horizon.slang"
#include "points.slang"
[[vk::binding(3,0)]] RWStructuredBuffer<uint> pointData : register(u0);

uint pointWord(int3 id) {
    uint3 layout=occlusion.layout.xyz;
    return layout.x+pointStride*((uint(id.z)*layout.z+uint(id.y))*layout.y+uint(id.x));
}
bool placeAt(int3 id,out Place place) {
    uint at=pointWord(id);
    return placeFrom(uint2(pointData[at],pointData[at+1u]),id.xy,place);
}

#ifdef PLACE
float3 faceAt(int2 px,float3 p) {
    float3 n=cross(tangent(px,p,int2(1,0),0.),tangent(px,p,int2(0,1),0.)),v=toEye(p);
    float size=length(n);
    // A lone pixel has no plane. It faces the viewer.
    n=size>1e-20?n/size:v;
    return dot(n,v)<0.?-n:n;
}
void place(int3 id,int k,float z,float3 n) {
    uint at=pointWord(id);
    pointData[at]=asuint(depthKey(z));
    pointData[at+1u]=encodeNormal(n)|(uint(k)<<16u)|0xfff00000u;
    pointData[at+10u]=f32tof16(1.)<<16u;
}
[shader("compute")][numthreads(8,8,1)]
void pointPass(uint3 group:SV_DispatchThreadID) {
    int3 id=int3(group);
    if(any(group.xy>=occlusion.layout.yz)) return;
    int2 corner=4*id.xy;
    // Pixels from the middle of the block outwards, as y * 4 + x.
    static const int outward[16]={5,6,9,10,1,2,4,7,8,11,13,14,0,3,12,15};
    float depths[16];
    int chosen=-1;
    [unroll] for(int i=0;i<16;++i) {
        int k=outward[i];
        int2 p=corner+int2(k&3,k>>2);
        depths[k]=all(p<extent())?depthAt(p):occlusion.depth.z;
        if(chosen<0 && !isSky(depths[k])) chosen=k;
    }
    int3 behind=int3(id.xy,1);
    pointData[pointWord(id)]=0u;
    pointData[pointWord(behind)]=0u;
    if(chosen<0) return;
    int2 px=corner+int2(chosen&3,chosen>>2);
    float3 p=positionAt(float2(px)+.5,depths[chosen]),n=faceAt(px,p);
    place(id,chosen,depths[chosen],n);
    // The first pixel off that plane stands for the other surface. Without one, a plane seen at a
    // flat angle gets its second point where the block reaches farthest along it. Light of probes changes
    // much from one end to the other, so there the first point moves to the near end. A search for shade
    // alone keeps its middle place, which is calmer in motion.
    int other=-1;
    bool apart=false;
    float reach=.0025*dot(p,p);
    [loop] for(int j=0;j<16;++j) {
        int k=outward[j];
        if(isSky(depths[k])) continue;
        float3 to=positionAt(float2(corner+int2(k&3,k>>2))+.5,depths[k])-p;
        bool off=abs(dot(to,n))>pointReach;
        if(off || dot(to,to)>reach) {
            other=k;
            reach=dot(to,to);
        }
        apart=off;
        if(off) break;
    }
    if(other<0) return;
    bool ends=!apart && occlusion.depth.w>0.;
    if(ends) {
        int first=chosen;
        float nearest=dot(p,p),farthest=nearest;
        other=chosen;
        [loop] for(int j=0;j<16;++j) {
            int k=outward[j];
            if(isSky(depths[k])) continue;
            float3 to=positionAt(float2(corner+int2(k&3,k>>2))+.5,depths[k]);
            float away=dot(to,to);
            if(away<nearest) { nearest=away; first=k; }
            if(away>farthest) { farthest=away; other=k; }
        }
        px=corner+int2(first&3,first>>2);
        float3 start=faceAt(px,positionAt(float2(px)+.5,depths[first]));
        // At the rim of a surface the depth around a pixel tells no normal. Then its plane does.
        place(id,first,depths[first],dot(start,n)<.9?n:start);
    }
    int2 to=corner+int2(other&3,other>>2);
    float3 facing=faceAt(to,positionAt(float2(to)+.5,depths[other]));
    if(ends && dot(facing,n)<.9) facing=n;
    place(behind,other,depths[other],facing);
}
#endif

#ifdef PROBES
// The bodies of body-shade.slang lie in the same buffer.
#define lightSet pointData
static const float PI=3.14159265;
float square(float t) { return t*t; }
float4 localRecord(uint at) { return asfloat(uint4(pointData[at],pointData[at+1u],pointData[at+2u],pointData[at+3u])); }
#include "body-shade.slang"
#include "diffuse-grid.slang"
[shader("compute")][numthreads(8,8,1)]
void pointPass(uint3 group:SV_DispatchThreadID) {
    int3 id=int3(group);
    Place place;
    if(any(group.xy>=occlusion.layout.yz) || !placeAt(id,place)) return;
    FieldPoint point;
    uint base=uint(occlusion.depth.w);
    float3 p=place.p+occlusion.eye.xyz;
    FieldLight light=fieldLight(base,p,place.n,toEye(place.p),point);
    uint at=pointWord(id);
    float4 rows[4]={point.mean,point.x,point.y,point.z};
    [unroll] for(uint i=0u;i<4u;++i) {
        // Half floats hold up to 65504. Brighter light than that would come back as infinity.
        uint4 h=f32tof16(clamp(rows[i],-65000.,65000.));
        pointData[at+2u+2u*i]=h.x|(h.y<<16u);
        pointData[at+3u+2u*i]=h.z|(h.w<<16u);
    }
    uint3 form=uint3(saturate(float3((point.shape.xy+.5)/1.5,point.shape.z))*float3(2047.,2047.,1023.)+.5);
    pointData[at+12u]=form.x|(form.y<<11u)|(form.z<<22u);
    float rest=light.rest/max(dot(light.bounce,float3(.2126,.7152,.0722)),1.e-9);
    pointData[at+10u]=f32tof16(clamp(rest,0.,65000.))|(f32tof16(1.)<<16u);
    float panels=1.;
    [branch] if(gatherShade(p)) panels=shadePanels(base,p,place.n);
    float4 hue=float4(light.lamp/max(max(light.lamp.x,max(light.lamp.y,light.lamp.z)),1.e-9),panels);
    uint4 code=uint4(round(255.*sqrt(saturate(hue))));
    pointData[at+11u]=code.x|(code.y<<8u)|(code.z<<16u)|(code.w<<24u);
}
#endif

#ifdef SHADE
[shader("compute")][numthreads(8,8,1)]
void pointPass(uint3 group:SV_DispatchThreadID) {
    int3 id=int3(group);
    Place place;
    if(any(group.xy>=occlusion.layout.yz) || !placeAt(id,place)) return;
    // The second point of a block looks in other directions than the first.
    float2 noise=noiseAt(id.xy+int2(id.z,2*id.z));
    float open=horizonOpen(float2(place.pixel)+.5,place.p,place.n,toEye(place.p),noise);
    uint at=pointWord(id)+1u;
    pointData[at]=(pointData[at]&0xfffffu)|(uint(round(saturate(.5*open)*4095.))<<20u);
}
#endif

#ifdef SMOOTH
[shader("compute")][numthreads(8,8,1)]
void pointPass(uint3 group:SV_DispatchThreadID) {
    int3 id=int3(group);
    int2 blocks=int2(occlusion.layout.yz);
    Place place;
    if(any(id.xy>=blocks) || !placeAt(id,place)) return;
    float sum=0.,weights=0.;
    [loop] for(int k=0;k<50;++k) {
        int2 d=int2((k>>1)%5,(k>>1)/5)-2;
        int3 other=int3(id.xy+d,k&1);
        Place near;
        if(any(other.xy<0) || any(other.xy>=blocks) || !placeAt(other,near)) continue;
        float w=pointBeside(place,near,d);
        sum+=w*float(pointData[pointWord(other)+1u]>>20u);
        weights+=w;
    }
    float open=weights>0.?min(1.,sum/weights*(2./4095.)):1.;
    uint at=pointWord(id)+10u;
    pointData[at]=(pointData[at]&0xffffu)|(f32tof16(open)<<16u);
}
#endif
