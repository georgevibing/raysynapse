// SPDX-License-Identifier: MIT
// Shared address calculation for the capture, propagation and camera passes.
// A tile belongs to exactly one face. Never filter through to its opposite.
#ifdef DIFFUSE_CAPTURE
#define GRID diffuseData
#else
#define GRID lightSet
#endif
uint gridShape(uint base,uint id) { return base+32u+32u*id; }
uint gridCell(uint base,uint cell) { return GRID[base+5u]+16u*cell; }
float3 gridRGB(uint at) { return asfloat(uint3(GRID[at],GRID[at+1u],GRID[at+2u])); }
float4 gridVector(uint at) { return float4(gridRGB(at),asfloat(GRID[at+3u])); }
struct SurfaceBound {
    float4 centre,x,y,z;
    float3 local(float3 r) { return float3(dot(r,x.xyz),dot(r,y.xyz),dot(r,z.xyz)); }
    float3 radii() { return float3(x.w,y.w,z.w); }
    float3 world(float3 r) { return x.xyz*r.x+y.xyz*r.y+z.xyz*r.z; }
};
SurfaceBound gridBound(uint at) {
    SurfaceBound b;
    b.centre=gridVector(at);
    b.x=gridVector(at+4u);
    b.y=gridVector(at+8u);
    b.z=gridVector(at+12u);
    return b;
}
uint gridFace(float3 n) {
    float3 a=abs(n);
    uint k=a.x>=max(a.y,a.z)?0u:(a.y>=a.z?1u:2u);
    return 2u*k+(n[k]<0.?1u:0u);
}
uint2 gridSize(uint info) { return uint2((info>>16u)&255u,info>>24u); }
float2 gridUV(float3 r,uint face) {
    uint k=face/2u;
    return saturate(.5+.5*float2(r[(k+1u)%3u],r[(k+2u)%3u]));
}
#ifndef DIFFUSE_CAPTURE
float3 diffuseGrid(uint id,float3 p,float3 n) {
    uint base=uint(-frame.bounce.w);
    uint at=gridShape(base,id);
    SurfaceBound b=gridBound(at);
    float3 r=b.local(p-b.centre.xyz)/b.radii();
    uint face=gridFace(b.local(n));
    if(b.centre.w==2.) {
        face=gridFace(r);
        r/=max(.0001,abs(r[face/2u]));
    }
    uint info=GRID[at+24u+face];
    uint2 size=gridSize(info);
    float2 coord=gridUV(r,face);
    float2 uv=b.centre.w==2.?coord*(float2(size)-1.):clamp(coord*float2(size)-.5,0.,float2(size)-1.);
    uint2 lo=uint2(uv),hi=min(lo+1u,size-1u);
    float2 f=frac(uv);
    uint start=gridCell(base,info&65535u)+9u;
    uint row0=start+16u*lo.y*size.x,row1=start+16u*hi.y*size.x;
    return lerp(lerp(gridRGB(row0+16u*lo.x),gridRGB(row0+16u*hi.x),f.x),
                lerp(gridRGB(row1+16u*lo.x),gridRGB(row1+16u*hi.x),f.x),f.y);
}
#endif
#undef GRID
