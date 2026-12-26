// Volumetric fog. Matches engine/device/fog.hpp. The integrate pass writes one RGBA16F value per
// froxel, packed in two words: in-scattered radiance from the eye to the far side of the slice,
// already multiplied by the pre-exposure, and the transmittance over the same path.
// The volume starts with a header of fogHeaderWords words:
//   0 which parts it holds, one bit for each: 1 the froxels, 2<<n the air part n below.
//   1 to 3 froxels across, down and deep, 4 pivot k, 5 1/log(1 + D/k), 6 D, 7 tile pixels.
//   8 to 15 where each air part begins, in uint2 elements.
static const uint FOG_HEADER=8u; // uint2 elements before the first froxel.
// Parts behind the froxels, which Quality::openSky fills. Each begins with a header of its own. A program that does
// not know a part never reads it. Matches gpu::detail::AirPart.
static const uint AIR_FAR=0u;     // The clear air between the camera and a surface.
static const uint AIR_CLOUDS=1u;  // What clouds leave of the sun around the camera.
static const uint AIR_SHELTER=2u; // Heights of what keeps rain and snow away from the ground around the camera.
static const uint AIR_GROUND=3u;  // How wet the ground is, its puddles and its snow.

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

// One value of the clear air in 64 bits: the light as nine bits a channel over a shared exponent, and what is left as
// eleven, eleven and ten bits.
uint2 airPack(float3 light,float3 left) {
    light=clamp(light,0.,65000.);
    float most=max(light.x,max(light.y,light.z));
    float power=max(-15.,floor(log2(max(most,1e-9)))+1.);
    if(floor(most*exp2(9.-power)+.5)>=512.) power+=1.;
    uint3 c=uint3(min(511.,floor(light*exp2(9.-power)+.5)));
    uint3 t=uint3(saturate(left)*float3(2047.,2047.,1023.)+.5);
    return uint2(c.x|(c.y<<9)|(c.z<<18)|(uint(power+15.)<<27),t.x|(t.y<<11)|(t.z<<22));
}

#ifndef FOG_PASS
// The scene passes read the volume of the view being drawn. A pipeline without fog binds a
// header that says off, so every photometric program can keep the same layout.
[[vk::binding(12,0)]] StructuredBuffer<uint2> fogVolume : register(t8,space1);

// Whether something in the air lies in front of surfaces.
bool fogOn() { return (fogVolume[0].x&3u)!=0u; }
bool airHas(uint part) { return ((fogVolume[0].x>>(part+1u))&1u)!=0u; }
// Its first element. Ask airHas before.
uint airPart(uint part) {
    uint2 pair=fogVolume[4u+(part>>1u)];
    return (part&1u)!=0u ? pair.y : pair.x;
}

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

// Light that joins a ray on its way to the eye, already multiplied by the pre-exposure, and what is left of the
// light behind it. A surface shows as light + left * its own.
struct AirPath { float3 light, left; };

// The clear air of the open sky, AIR_FAR. Its header: 1/reach (reach in metres of axial depth), columns across, slices,
// 0. The far side of slice i lies at reach*((i+1)/slices)^2. Between two sides everything grows nearly with the
// distance, so that is what the blend follows.
AirPath airUnpack(uint2 v) {
    AirPath p;
    p.light=float3(v.x&511u,(v.x>>9)&511u,(v.x>>18)&511u)*exp2(float(v.x>>27)-24.);
    p.left=float3(v.y&2047u,(v.y>>11)&2047u,v.y>>22)/float3(2047.,2047.,1023.);
    return p;
}
AirPath airTexel(uint at,uint n,uint2 xy,uint z) {
    return airUnpack(fogVolume[at+2u+xy.x+n*(xy.y+n*z)]);
}
AirPath airPlane(uint at,uint n,uint2 a,uint2 b,float2 f,uint z) {
    AirPath p=airTexel(at,n,a,z), q=airTexel(at,n,uint2(b.x,a.y),z), r=airTexel(at,n,uint2(a.x,b.y),z), s=airTexel(at,n,b,z);
    AirPath o;
    o.light=lerp(lerp(p.light,q.light,f.x),lerp(r.light,s.light,f.x),f.y);
    o.left=lerp(lerp(p.left,q.left,f.x),lerp(r.left,s.left,f.x),f.y);
    return o;
}
AirPath airClear(float2 pixel,float depth) {
    uint at=airPart(AIR_FAR);
    uint4 h=uint4(fogVolume[at],fogVolume[at+1u]);
    uint n=h.y, slices=h.z;
    if(frame.finishBloom.w>=4.) pixel-=frame.jitter.xy*frame.screen.xy;
    float2 xy=clamp(pixel*frame.screen.zw*float(n)-.5,0.,float(n)-1.);
    uint2 a=uint2(xy);
    uint2 b=min(a+1u,n-1u);
    float2 f=xy-float2(a);
    float t=saturate(max(0.,depth)*asfloat(h.x))*float(slices*slices); // Slices squared.
    uint k=min(uint(sqrt(t)),slices-1u);
    float w=(t-float(k*k))/float(2u*k+1u);
    AirPath far=airPlane(at,n,a,b,f,k), path;
    if(k==0u) {
        path.light=0;
        path.left=1.;
    } else path=airPlane(at,n,a,b,f,k-1u);
    path.light=lerp(path.light,far.light,w);
    path.left=lerp(path.left,far.left,w);
    return path;
}
// Everything between the eye and a point at axial view depth `depth` metres seen through `pixel`.
AirPath airPath(float2 pixel,float depth) {
    uint parts=fogVolume[0].x;
    AirPath path;
    path.light=0;
    path.left=1.;
    [branch] if((parts&2u)!=0u) path=airClear(pixel,depth);
    // Fog lies near the eye, so it dims the light of the long way behind it.
    [branch] if((parts&1u)!=0u) {
        float4 fog=fogIntegrated(pixel,depth);
        path.light=fog.rgb+fog.a*path.light;
        path.left*=fog.a;
    }
    return path;
}

// What the clouds leave of the sun at a place, AIR_CLOUDS. A map of n x n texels that looks along the light onto the
// level `y`. Its header: middle x and z in metres, 1/width in 1/metres, y, texels along a side, share of the sun
// outside the map, then two unused words. A texel: share of the sun below the clouds, how many metres above
// `y` the shadow begins and where it is complete, 0.
float airCloudShadow(float3 p,float3 toLight) {
    uint at=airPart(AIR_CLOUDS);
    float4 h=float4(asfloat(fogVolume[at]),asfloat(fogVolume[at+1u]));
    uint2 g=fogVolume[at+2u];
    float n=float(g.x), outside=asfloat(g.y);
    float2 q=p.xz+toLight.xz*((h.w-p.y)/max(.02,toLight.y));
    float2 uv=(q-h.xy)*h.z+.5;
    float edge=saturate(16.*(.5-max(abs(uv.x-.5),abs(uv.y-.5)))); // Fades to the mean at its border.
    if(edge<=0.) return outside;
    float2 xy=clamp(uv*n-.5,0.,n-1.);
    uint2 a=uint2(xy);
    uint2 b=min(a+1u,g.x-1u);
    float2 f=xy-float2(a);
    uint from=at+4u;
    float4 t=lerp(lerp(fogUnpack(fogVolume[from+a.x+g.x*a.y]),fogUnpack(fogVolume[from+b.x+g.x*a.y]),f.x),
                  lerp(fogUnpack(fogVolume[from+a.x+g.x*b.y]),fogUnpack(fogVolume[from+b.x+g.x*b.y]),f.x),f.y);
    float inside=saturate((t.y+h.w-p.y)/max(1.,t.y-t.z));
    return lerp(outside,lerp(1.,t.x,inside),edge);
}
// 1 where there are no clouds.
float airSunShare(float3 p) {
    [branch] if((fogVolume[0].x&4u)!=0u) return airCloudShadow(p,frame.direction.xyz);
    return 1.;
}
#endif
