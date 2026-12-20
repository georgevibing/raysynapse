// Volumetric fog. Matches engine/device/fog.hpp. The integrate pass writes one RGBA16F value per
// froxel, packed in two words: in-scattered radiance from the eye to the far side of the slice,
// already multiplied by the pre-exposure, and the transmittance over the same path.
// The volume starts with a header of fogHeaderWords words:
//   0 on, 1 to 3 froxels across, down and deep, 4 pivot k, 5 1/log(1 + D/k), 6 D, 7 tile pixels.
static const uint FOG_HEADER=8u; // uint2 elements before the first froxel.

float fogCoordinate(float depth,float k,float inverseLog) {
    return log(1.+max(0.,depth)/k)*inverseLog;
}
uint2 fogPack(float4 v) {
    v=clamp(v,0.,65000.);
    return uint2(f32tof16(v.x)|(f32tof16(v.y)<<16),f32tof16(v.z)|(f32tof16(v.w)<<16));
}
float4 fogUnpack(uint2 v) {
    return float4(f16tof32(v.x),f16tof32(v.x>>16),f16tof32(v.y),f16tof32(v.y>>16));
}

#ifndef FOG_PASS
// The scene passes read the volume of the view being drawn. A pipeline without fog binds a
// header that says off, so every photometric program can keep the same layout.
[[vk::binding(12,0)]] StructuredBuffer<uint2> fogVolume : register(t8,space1);

bool fogOn() { return fogVolume[0].x!=0u; }

float4 fogTexel(uint2 xy,uint z,uint3 n) {
    return fogUnpack(fogVolume[FOG_HEADER+xy.x+n.x*(xy.y+n.y*z)]);
}
float4 fogPlane(uint2 a,uint2 b,float2 f,uint z,uint3 n) {
    float4 top=lerp(fogTexel(a,z,n),fogTexel(uint2(b.x,a.y),z,n),f.x);
    float4 bottom=lerp(fogTexel(uint2(a.x,b.y),z,n),fogTexel(b,z,n),f.x);
    return lerp(top,bottom,f.y);
}
// In-scattered radiance (pre-exposed) and transmittance from the eye to a point at axial view
// depth `depth` metres seen through `pixel`. Trilinear: across, between froxel centres; in
// depth, between the far sides of the slices, starting from no fog at the eye.
float4 fogIntegrated(float2 pixel,float depth) {
    uint4 h0=uint4(fogVolume[0],fogVolume[1]);
    uint4 h1=uint4(fogVolume[2],fogVolume[3]);
    uint3 n=h0.yzw;
    // The froxel grid follows the unjittered camera.
    if(frame.finishBloom.w>=4.) pixel-=frame.jitter.xy*frame.screen.xy;
    float2 xy=clamp(pixel/float(h1.w)-.5,0.,float2(n.xy)-1.);
    uint2 a=uint2(xy);
    uint2 b=min(a+1u,n.xy-1u);
    float2 f=xy-float2(a);
    float z=min(fogCoordinate(depth,asfloat(h1.x),asfloat(h1.y))*float(n.z)-1.,float(n.z)-1.);
    float below=floor(z);
    int k=int(below);
    float4 near=k<0?float4(0,0,0,1):fogPlane(a,b,f,uint(k),n);
    float4 far=fogPlane(a,b,f,uint(min(k+1,int(n.z)-1)),n);
    return lerp(near,far,z-below);
}
#endif
