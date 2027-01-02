// Volumetric fog. Matches raysynapse/device/fog.hpp. The integrate pass writes one RGBA16F value per
// froxel, packed in two words: in-scattered radiance from the eye to the far side of the slice,
// already multiplied by the pre-exposure, and the transmittance over the same path.
// The volume starts with a header of fogHeaderWords words:
//   0 which parts it holds, one bit for each: 1 the froxels, 2<<n the air part n below.
//   1 to 3 froxels across, down and deep, 4 pivot k, 5 1/log(1 + D/k), 6 D, 7 tile pixels.
//   8 to 15 where each air part begins, in uint2 elements.
static const uint FOG_HEADER=8u; // uint2 elements before the first froxel.
// Parts behind the froxels, which Quality::openSky fills. Each begins with a header of its own. A program that does not
// use a part never reads it. Matches gpu::detail::AirPart.
static const uint AIR_FAR=0u;     // The clear air between the camera and a surface.
static const uint AIR_CLOUDS=1u;  // Shadow of the clouds around the camera.
static const uint AIR_SHELTER=2u; // Height map of the shelter from rain and snow around the camera.
static const uint AIR_GROUND=3u;  // Wetness of the ground, its puddles and its snow.
static const uint AIR_WEATHER=4u; // Rain, snow, dust and a layer of fog in the air beyond the froxels.
#include "weather-air.slang"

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
// csCloudSky averages light through many shadow texels. DXIL f32tof16 can truncate,
// systematically lowering their optical depth. Match the packed halves on the other
// backends by rounding the clamped nonnegative values to nearest, ties to even.
#ifdef WEB
#define cloudHalf f32tof16
#else
uint cloudHalf(float value) {
    // For half subnormals the step is 2^-24, the spacing of floats at 0.5.
    if(value<1./16384.) return asuint(.5+value)-0x3f000000u;
    // Drop 13 fraction bits, rounding up a tie only if the retained bit is odd.
    // Subtract the difference between the exponent biases, (127-15)<<10.
    uint bits=asuint(value);
    return ((bits+0xfffu+((bits>>13u)&1u))>>13u)-0x1c000u;
}
#endif
// A texel of the map of cloud shadow. low: kilometres above the sea where the shadow of the low clouds begins, mean
// extinction from there on, total optical depth, and transmittance. high: transmittance of the thin high clouds. Those
// two are square roots in eight bits.
uint2 cloudPack(float4 low,float high) {
    low.xyz=clamp(low.xyz,0.,65000.);
    uint2 left=uint2(sqrt(saturate(float2(low.w,high)))*255.+.5);
    return uint2(cloudHalf(low.x)|(cloudHalf(low.y)<<16),cloudHalf(low.z)|(left.x<<16)|(left.y<<24));
}
#ifdef WEB
#undef cloudHalf
#endif
float4 shadeLow(uint2 v) {
    float left=float((v.y>>16)&255u)/255.;
    return float4(f16tof32(v.x),f16tof32(v.x>>16),f16tof32(v.y),left*left);
}
float shadeHigh(uint2 v) {
    float left=float(v.y>>24)/255.;
    return left*left;
}
// Share of brightness b to mix into a, at `share` of the transition between them, with perceptually uniform steps: each
// changes the result by the same ratio. A linear mix of sunlit clouds with dark ones would look like the first almost
// to its end.
float evenShare(float a,float b,float share) {
    float r=(b+1e-6)/(a+1e-6);
    return abs(r-1.)<.01 ? share : (pow(r,share)-1.)/(r-1.);
}

// One value of the clear air in 64 bits: the light as nine bits a channel over a shared exponent, and the transmittance
// as eleven, eleven and ten bits.
uint2 airPack(float3 light,float3 left) {
    light=clamp(light,0.,65000.);
    float most=max(light.x,max(light.y,light.z));
    float power=max(-15.,floor(log2(max(most,1e-9)))+1.);
    if(floor(most*exp2(9.-power)+.5)>=512.) power+=1.;
    uint3 c=uint3(min(511.,floor(light*exp2(9.-power)+.5)));
    uint3 t=uint3(saturate(left)*float3(2047.,2047.,1023.)+.5);
    return uint2(c.x|(c.y<<9)|(c.z<<18)|(uint(power+15.)<<27),t.x|(t.y<<11)|(t.z<<22));
}

// The transmittance of the clouds for the sun, AIR_CLOUDS, projected along the light onto a level plane. Its header:
//   0 middle of what it covers, x and z in metres of the scene   1 height of the plane there, 1/width in 1/metres
//   2 metres toward x and z for each metre of height             3 texels along a side, height of the sea in metres
//   4 share of the light outside of the map, and what is left of the light of the sky below the clouds
//   5 metres to add to x and z before the lookup                 6 and 7 diffuse light that comes through them instead
//   8 lowest and highest place of the low clouds in kilometres above the sea   7.y and 9 diffuse light above them
//   10 to 15 a bolt of lightning at this moment, gpu::detail::FlashHead. See open-sky-flash-surface.slang.
// Toroidal addressing: its texels are fixed to the moving air while the camera moves. See cloudPack for a texel. The
// count of texels along a side is a power of two.
static const uint CLOUD_HEADER=16u, FLASH_AT=10u;

#ifndef FOG_PASS
// The scene passes read the volume of the view being drawn. A pipeline without fog binds a
// header that says off, so every photometric program can keep the same layout.
[[vk::binding(12,0)]] StructuredBuffer<uint2> fogVolume : register(t8,space1);

#define AIR_DATA fogVolume
#if defined(TRANSPORT) && !defined(OPEN_AIR)
bool fogOn() { return fogVolume[0].x!=0u; }
#else
// Whether something in the air lies in front of surfaces.
bool fogOn() { return (fogVolume[0].x&35u)!=0u; }
#endif
#endif

// A pass that binds the volume, or the map of cloud shadow alone, under another name defines AIR_DATA.
#ifdef AIR_DATA
bool airHas(uint part) { return ((AIR_DATA[0].x>>(part+1u))&1u)!=0u; }
// Its first element. Valid only if airHas.
uint airPart(uint part) {
    uint2 pair=AIR_DATA[4u+(part>>1u)];
    return (part&1u)!=0u ? pair.y : pair.x;
}
// Transmittance of the clouds for the sun at a place in metres of the scene. The map begins at element `at`.
float cloudSun(float3 p,uint at) {
    float2 middle=asfloat(AIR_DATA[at]), plane=asfloat(AIR_DATA[at+1u]), way=asfloat(AIR_DATA[at+2u]);
    uint2 g=AIR_DATA[at+3u];
    if(g.x==0u) return 1.;
    float2 levels=asfloat(AIR_DATA[at+8u]);
    float n=float(g.x), up=.001*(p.y-asfloat(g.y)); // Kilometres above the sea.
    float outside=lerp(asfloat(AIR_DATA[at+4u].x),1.,saturate((up-levels.x)/max(.01,levels.y-levels.x)));
    float2 q=p.xz+way*(plane.x-p.y), off=abs(q-middle)*plane.y;
    float edge=saturate(12.*(.485-max(off.x,off.y))); // Fades to the mean at its border.
    if(edge<=0.) return outside;
    float2 xy=(q+asfloat(AIR_DATA[at+5u]))*plane.y*n-.5, f=frac(xy);
    uint2 a=uint2(int2(floor(xy)))&(g.x-1u), b=(a+1u)&(g.x-1u);
    uint from=at+CLOUD_HEADER;
    uint2 v00=AIR_DATA[from+a.x+g.x*a.y], v10=AIR_DATA[from+b.x+g.x*a.y], v01=AIR_DATA[from+a.x+g.x*b.y], v11=AIR_DATA[from+b.x+g.x*b.y];
    float4 t=lerp(lerp(shadeLow(v00),shadeLow(v10),f.x),lerp(shadeLow(v01),shadeLow(v11),f.x),f.y);
    float thin=lerp(lerp(shadeHigh(v00),shadeHigh(v10),f.x),lerp(shadeHigh(v01),shadeHigh(v11),f.x),f.y);
    float deep=t.x-up; // Kilometres below the top of the shadow.
    float inside=deep>0. ? exp(-min(t.z,t.y*deep*sqrt(1.+dot(way,way)))) : 1.;
    return lerp(outside,thin*max(t.w,inside),edge);
}
#endif

#ifndef FOG_PASS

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

// In-scattered light of a ray, already multiplied by the pre-exposure, and its transmittance. A surface shows as light
// + left * its own.
struct AirPath { float3 light, left; };

// The clear air of the open sky, AIR_FAR. Its header: 1/reach (reach in metres of axial depth), columns across, slices,
// 0. The far side of slice i lies at reach*((i+1)/slices)^2. Between two sides all values are nearly linear in the
// distance, so the interpolation uses the distance.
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
// Whether this program includes the weather in the air. The cameras of surfaces omit it in frames without any.
bool airWeathers() {
#ifdef TRANSPORT
    if(!holds(PART_WEATHER)) return false;
#endif
    return (fogVolume[0].x&32u)!=0u;
}
// The weather in the air as far as `depth` metres of axial depth, from where the froxels end, AIR_WEATHER. The part is
// gpu::detail::WeatherMediumFrame: light from everywhere, 1 for a parallel view, the eye, its axes, WeatherAirFrame.
float4 airWord(uint at) { return float4(asfloat(fogVolume[at]),asfloat(fogVolume[at+1u])); }
float4 airForward(float cosine,float4 g) { float4 k=1.+g*g-2.*g*cosine; return (1.-g*g)/(12.566370614*k*sqrt(k)); }
AirPath airWeather(float2 pixel,float depth) {
    uint at=airPart(AIR_WEATHER);
    AirPath path;
    path.light=0;
    path.left=1.;
    WeatherAirFrame w;
    w.more=airWord(at+16u);
    if(depth<=w.more.w) return path; // Nearer than where it begins.
    float4 ambient=airWord(at);
    w.layer=airWord(at+10u); w.fall=airWord(at+12u); w.dust=airWord(at+14u);
    if(frame.finishBloom.w>=4.) pixel-=frame.jitter.xy*frame.screen.xy;
    float2 ndc=pixel*frame.screen.zw*float2(2.,-2.)+float2(-1.,1.);
    float4 front=airWord(at+4u);
    if(depth>1e30) w.fall.xy*=1.-front.w; // The far plane shows that part of it already.
    float3 across=airWord(at+6u).xyz*ndc.x+airWord(at+8u).xyz*ndc.y, eye=airWord(at+2u).xyz, ray=front.xyz;
    if(ambient.w>0.) eye+=across; else ray+=across;
    float stretch=length(ray);
    ray/=stretch;
    float from=w.more.w*stretch, to=min(1e6,depth*stretch);
    if(to<=from) return path;
    float4 depths=weatherDepths(w,eye.y,ray.y,from,to);
    float sum=dot(depths,float4(1.));
    if(sum<=0.) return path;
    float gone=sum<1e-3?sum:1.-exp(-sum), cosine=dot(ray,frame.direction.xyz);
    float4 glow=airForward(cosine,WEATHER_FORWARD);
    // The first light layer is that of the air. See airSun.
    float3 sun=(uint(max(frame.radiance.w-1.,0.))&1u)!=0u?float3(0.):frame.radiance.rgb;
    [branch] if((fogVolume[0].x&4u)!=0u) sun*=cloudSun(eye+ray*min(to,from+150.),airPart(AIR_CLOUDS));
    float4 even=depths/sum;
    float3 white=1.-(1.-w.dust.rgb)*even.w;
    path.light=(sun*dot(even,glow)+ambient.rgb)*white*(gone*frame.reserved[1].x);
    path.left=1.-gone;
    return path;
}
// Weather and fog as far as `depth`: light and transmittance. Both are low and near, so they also attenuate the light
// of the long path behind them and of clouds.
float4 airNear(float2 pixel,float depth) {
    float4 near=float4(0,0,0,1);
    [branch] if(airWeathers()) {
        AirPath weather=airWeather(pixel,depth);
        near=float4(weather.light,weather.left.x);
    }
    [branch] if((fogVolume[0].x&1u)!=0u) { // Nearer still.
        float4 fog=fogIntegrated(pixel,depth);
        near=float4(fog.rgb+fog.a*near.rgb,fog.a*near.a);
    }
    return near;
}
// Everything between the eye and a point at axial view depth `depth` metres seen through `pixel`.
AirPath airPath(float2 pixel,float depth) {
    uint parts=fogVolume[0].x;
    AirPath path;
    path.light=0;
    path.left=1.;
#ifdef TRANSPORT
    [branch] if(!holds(PART_AIR)) {
        float4 fog=fogIntegrated(pixel,depth);
        path.light=fog.rgb;
        path.left=fog.a;
        return path;
    }
#endif
    [branch] if((parts&2u)!=0u) path=airClear(pixel,depth);
    [branch] if((parts&33u)!=0u) {
        float4 near=airNear(pixel,depth);
        path.light=near.rgb+near.a*path.light;
        path.left*=near.a;
    }
    return path;
}

// 1 without clouds.
float airSunShare(float3 p) {
    [branch] if((fogVolume[0].x&4u)!=0u) return cloudSun(p,airPart(AIR_CLOUDS));
    return 1.;
}
#endif
