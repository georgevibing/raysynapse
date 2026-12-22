// Volumetric fog passes of the photometric Pipeline. See docs/fog.md and engine/device/fog.hpp.
//   injectFog     lights one jittered sample per froxel.
//   temporalFog   blends it with the reprojected history, limited to its neighbours' range.
//   integrateFog  walks each froxel column front to back into the volume the scene passes read.
//   vsFogSky, psFogSky  fog the background, which has no surface, at the far end of the grid.
// The scattering maths is medium.slang and emission.slang, shared with custom passes.
#include "types.slang"
#include "constants.slang"

#ifdef FOG_SKY
#include "fog.slang"

#ifndef WEB
// SV_VertexID starts at 0 on Direct3D 12 whatever the first vertex is.
struct Background { uint reversed; };
ConstantBuffer<Background> background : register(b1);
#endif
// On the far plane, so only the background passes an equal depth test. A reversed depth buffer
// has its far plane at 0.
float4 vsFogSky(uint id:SV_VertexID):SV_Position {
#ifdef WEB
    bool reversed=id>=3u; // The draw starts at vertex 3.
#else
    bool reversed=background.reversed!=0;
#endif
    uint k=id%3u;
    float2 uv=float2((k<<1)&2,k&2);
    return float4(uv*float2(2,-2)+float2(-1,1),reversed?0.:1.,1);
}
struct FogSky {
    float4 hdr:SV_Target0;
    float4 motion:SV_Target1; // Write mask zero. The background keeps no motion or depth.
};
// The resolve adds the clear colour under 1 - alpha, so alpha 1 - T dims it by the fog. Blending
// over the target dims a sky picture there the same way.
FogSky psFogSky(float4 position:SV_Position) {
    FogSky o;
    float4 fog=fogIntegrated(position.xy,3.4e38);
    o.hdr=float4(fog.rgb*frame.reserved[1].w,1.-fog.a);
    o.motion=0;
    return o;
}

#else
#define FOG_PASS 1
#include "fog.slang"
#include "medium.slang"
#include "emission.slang"

struct FogFrame {
    float4 grid, depth, screen, medium, albedo, eye, forward, right, up;
    float4 previousEye, previousForward, previousRight, previousUp;
    float4 temporal, ambient, shapes;
    float4 volumes[16];
};
[[vk::binding(13,0)]] ConstantBuffer<FogFrame> fog : register(b1);

float fogSquare(float x) { return x*x; }

float fogSliceDepth(float w) {
    return fog.depth.x*(exp(w/fog.depth.y)-1.);
}
// World position of a point in froxel units: x and y across the grid, z in slices.
float3 froxelPosition(float3 c,out float depth) {
    float2 uv=c.xy*fog.grid.w*fog.screen.zw;
    float2 ndc=float2(2.*uv.x-1.,1.-2.*uv.y);
    depth=fogSliceDepth(c.z/fog.grid.z);
    float3 across=fog.right.xyz*ndc.x+fog.up.xyz*ndc.y;
    return fog.depth.w>0. ? fog.eye.xyz+across+fog.forward.xyz*depth
                          : fog.eye.xyz+(fog.forward.xyz+across)*depth;
}

float fogExtinction(float3 p) {
    float sum=fog.medium.x;
    if(fog.medium.y>0.) sum+=fog.medium.y*exp(-max(0.,p.y-fog.medium.z)*fog.medium.w);
    uint count=uint(fog.shapes.x), spheres=uint(fog.shapes.y);
    for(uint i=0u;i<count;++i) {
        float4 a=fog.volumes[2u*i], b=fog.volumes[2u*i+1u];
        float3 d=abs(p-a.xyz);
        float inside=((spheres>>i)&1u)!=0u ? b.x-length(p-a.xyz) : min(b.x-d.x,min(b.y-d.y,b.z-d.z));
        if(inside>0.) sum+=a.w*(b.w>0.?min(1.,inside/b.w):1.);
    }
    return sum;
}

#include "bounce.slang"
#ifdef SHADOW_PAGES
#include "shadow-pages.slang"
#endif

// The sun shadow the surfaces use: the camera-fitted cascades or nested sun pages when the
// pipeline assigned them, otherwise the sun map around Effects::center. Bilinear, no blur:
// a froxel is already wider than the filter.
float fogSunMap(float3 p) {
    float4 f=frame.filterData;
    if(f.w<0.) return 1.;
    float4 clip=frame.sun.apply(float4(p,1));
    float2 uv=projectUV(clip);
    if(any(uv<=0.)||any(uv>=1.)||clip.z<=0.||clip.z>=1.) return 1.;
    float bias=f.z/(2.*f.y)+1.5/f.x;
    float2 xy=uv*f.x-.5;
    float2 t=frac(xy);
    int2 base=int2(floor(xy));
    float4 lit;
    [unroll] for(int k=0;k<4;++k) {
        int2 texel=clamp(base+int2(k&1,k>>1),0,int(f.x)-1);
        float4 tap=normalDepth.Load(int3(texel,0));
        lit[k]=(tap.w==0.||casterDepth(tap)>=clip.z-bias)?1.:0.;
    }
    return lerp(lerp(lit.x,lit.y,t.x),lerp(lit.z,lit.w,t.x),t.y);
}
float fogSun(float3 p) {
#ifdef SHADOW_PAGES
    if(shadowTable[4]!=0u) return pageVisibility(PAGE_SUN,p,frame.direction.xyz,frame.direction.xyz);
#endif
    return fogSunMap(p);
}

// Local lights from the view's clustered list. Mirrors localContribution in lights.slang
// without a surface: irradiance at the point, windowed and coned as the surfaces see it.
[[vk::binding(5,0)]] StructuredBuffer<uint> lightSet : register(t0, space1);
float4 fogRecord(uint offset) {
    return asfloat(uint4(lightSet[offset],lightSet[offset+1],lightSet[offset+2],lightSet[offset+3]));
}
float3 fogLight(uint id,float3 p,float3 ray,float sigma,float g) {
    uint offset=8u+16u*id;
    float4 point=fogRecord(offset);
    float3 delta=point.xyz-p;
    float dist2=dot(delta,delta);
    if(dist2<=0. || (point.w>0. && dist2>=point.w)) return 0;
    float3 direction=delta*rsqrt(dist2);
    float4 power=fogRecord(offset+4);
    float weight=1./max(power.w,dist2);
    if(point.w>0.) weight*=fogSquare(saturate(1.-fogSquare(dist2/point.w)));
    float4 cone=fogRecord(offset+8);
    if(cone.w>-1.) {
        float3 ramp=fogRecord(offset+12).xyz;
        float3 chord=direction+cone.xyz;
        float falloff=ramp.z>0. ? (ramp.y-dot(chord,chord))*ramp.z : (dot(-direction,cone.xyz)-cone.w)*ramp.x;
        weight*=fogSquare(saturate(falloff));
        if(weight<=0.) return 0;
    }
#ifdef SHADOW_PAGES
    weight*=pageVisibility(id,p,direction,direction,true);
#endif
    return singleScatter(power.xyz*weight,0.,sigma,1.,dot(ray,direction),g);
}
float3 fogLights(float3 p,float3 ray,float sigma,float g,float2 pixel,float viewDepth) {
    uint count=lightSet[0];
    if(count==0u) return 0;
    uint stride=lightSet[1];
    uint first=0u, end=(count+31u)>>5u;
    uint tile=0u, depth=0u;
    if(stride!=0u) {
        uint2 size=uint2(lightSet[2],lightSet[3]);
        uint2 coord=min(uint2(max(pixel,0.))>>uint2(lightSet[4]),size-1u);
        tile=lightSet[6]+stride*(coord.x+coord.y*size.x);
        uint span=lightSet[tile];
        if(span==0xffffffffu) {
            tile=0u;
        } else {
            float split=asfloat(lightSet[7]);
            if(split>0. && viewDepth>=split) {
                tile+=stride*(size.x*size.y+(lightSet[5]!=0u?256u:0u));
                span=lightSet[tile];
            }
            first=span&255u;
            end=(span>>8u)&255u;
            if(lightSet[5]!=0u) {
                uint bin=clamp(asuint(max(0.,viewDepth))>>20u,936u,1191u)-936u;
                depth=lightSet[5]+bin*stride;
                uint z=lightSet[depth];
                first=max(first,z&255u);
                end=min(end,(z>>8u)&255u);
            }
        }
    }
    float3 sum=0;
    [loop] for(uint word=first;word<end;++word) {
        uint bits=0xffffffffu;
        if(tile!=0u) {
            bits=lightSet[tile+1u+word];
            if(depth!=0u) bits&=lightSet[depth+1u+word];
        } else if(word+1u==end && (count&31u)!=0u) {
            bits>>=31u-((count-1u)&31u);
        }
        [loop] while(bits!=0u) {
            uint id=32u*word+uint(firstbitlow(bits));
            bits&=bits-1u;
            sum+=fogLight(id,p,ray,sigma,g);
        }
    }
    return sum;
}

// A fixed rotation of the frame's jitter for each froxel, so neighbouring samples along a ray
// do not all sit at the same place in their froxels.
float3 froxelRotation(uint3 id) {
    uint3 v=id*uint3(1664525u,1013904223u,2654435761u)+uint3(374761393u,668265263u,2246822519u);
    v.x+=v.y*v.z; v.y+=v.z*v.x; v.z+=v.x*v.y;
    v^=v>>16u;
    v.x+=v.y*v.z; v.y+=v.z*v.x; v.z+=v.x*v.y;
    return float3(v>>8u)*(1./16777216.);
}

[[vk::binding(14,0)]] StructuredBuffer<uint2> fogHistory : register(t6);
[[vk::binding(15,0)]] RWStructuredBuffer<uint2> fogScatter : register(u0);
[[vk::binding(16,0)]] StructuredBuffer<uint2> fogRaw : register(t7);
[[vk::binding(17,0)]] RWStructuredBuffer<uint2> fogCurrent : register(u1);

uint froxelIndex(int3 c,uint3 n) {
    return uint(c.x)+n.x*(uint(c.y)+n.y*uint(c.z));
}
float4 historyTexel(int3 c,uint3 n) {
    return fogUnpack(fogHistory[froxelIndex(c,n)]);
}
// Previous frame's value at a continuous froxel coordinate, trilinear between froxel centres.
float4 historyAt(float3 c,uint3 n) {
    float3 t=clamp(c-.5,0.,float3(n)-1.);
    int3 a=int3(t);
    int3 b=min(a+1,int3(n)-1);
    float3 f=t-float3(a);
    float4 v00=lerp(historyTexel(a,n),historyTexel(int3(b.x,a.y,a.z),n),f.x);
    float4 v10=lerp(historyTexel(int3(a.x,b.y,a.z),n),historyTexel(int3(b.x,b.y,a.z),n),f.x);
    float4 v01=lerp(historyTexel(int3(a.x,a.y,b.z),n),historyTexel(int3(b.x,a.y,b.z),n),f.x);
    float4 v11=lerp(historyTexel(int3(a.x,b.y,b.z),n),historyTexel(b,n),f.x);
    return lerp(lerp(v00,v10,f.y),lerp(v01,v11,f.y),f.z);
}
// Where a world point sat in the previous frame's grid, in froxel units. False when outside.
bool reproject(float3 p,uint3 n,out float3 c) {
    c=0;
    float3 rel=p-fog.previousEye.xyz;
    float depth=dot(rel,fog.previousForward.xyz);
    float scale=1.;
    if(fog.depth.w==0.) {
        if(depth<=1e-4) return false;
        scale=1./depth;
    }
    float2 ndc=float2(dot(rel,fog.previousRight.xyz)/dot(fog.previousRight.xyz,fog.previousRight.xyz),
                      dot(rel,fog.previousUp.xyz)/dot(fog.previousUp.xyz,fog.previousUp.xyz))*scale;
    float2 uv=float2(.5*ndc.x+.5,.5-.5*ndc.y);
    c.xy=uv*fog.screen.xy/fog.grid.w;
    c.z=fogCoordinate(depth,fog.depth.x,fog.depth.y)*fog.grid.z;
    return all(c>=0.) && all(c<=float3(n));
}

// The lit medium at one point of a froxel, offset in froxel units from its corner: in-scattered
// radiance per metre and extinction.
float4 fogSample(uint3 id,float3 offset) {
    float depth;
    float3 p=froxelPosition(float3(id)+offset,depth);
    float3 ray=fog.depth.w>0. ? fog.forward.xyz : normalize(p-fog.eye.xyz);
    float sigma=fogExtinction(p);
    float3 source=0;
    [branch] if(sigma>0.) {
        float g=fog.albedo.w;
        source=singleScatter(frame.radiance.rgb*fogSun(p),0.,sigma,1.,dot(ray,frame.direction.xyz),g);
        source+=fog.ambient.rgb*sigma; // Uniform radiance scattered by any phase function.
        float3 d=frame.pointPosition.xyz-p;
        [branch] if(any(frame.pointIntensity.rgb>0.) && dot(d,d)>0.) {
            float shadow=1.;
#ifdef SHADOW_PAGES
            shadow=pageVisibility(PAGE_POINT,p,normalize(d),normalize(d));
#endif
            source+=singleScatter(frame.pointIntensity.rgb*shadow/max(.001,dot(d,d)),0.,sigma,1.,
                                  dot(ray,normalize(d)),g);
        }
        // The local light lists use the scene projection, including the subpixel shift.
        float2 pixel=(float2(id.xy)+offset.xy)*fog.grid.w;
        if(frame.finishBloom.w>=4.) pixel+=frame.jitter.xy*frame.screen.xy;
        source+=fogLights(p,ray,sigma,g,pixel,depth);
        source*=fog.albedo.rgb*frame.reserved[1].x;
    }
    return float4(source,sigma);
}
float fogRadical(uint i,uint base) {
    float f=1., r=0.;
    for(;i>0u;i/=base) {
        f/=float(base);
        r+=f*float(i%base);
    }
    return r;
}
// Samples per froxel on a frame without history. A slice near the eye is shallow, but at 10 m it
// is 0.66 m deep at the default grid, deeper than the halo of a light beside the ray, so a single
// point in it misses or hits the peak. History averages 16 jittered points; a frame without it
// takes the first FOG_FIRST of the same sequence instead, so its mean is the settled one.
#define FOG_FIRST 8u

// This frame's jittered sample of the lit medium, before any history.
[numthreads(8,8,1)]
void injectFog(uint3 id:SV_DispatchThreadID) {
    uint3 n=uint3(fog.grid.xyz);
    if(any(id>=n)) return;
    float3 rotation=froxelRotation(id);
    float4 value;
    [branch] if(fog.temporal.w>0.) {
        value=fogSample(id,frac(fog.temporal.xyz+rotation));
    } else {
        value=0;
        [loop] for(uint k=1u;k<=FOG_FIRST;++k)
            value+=fogSample(id,frac(float3(fogRadical(k,2u),fogRadical(k,3u),fogRadical(k,5u))+rotation));
        value/=float(FOG_FIRST);
    }
    fogScatter[froxelIndex(int3(id),n)]=fogPack(value);
}

// Blend this frame's sample with the history reprojected to the froxel's centre, limited to
// the range of this frame's samples around it. The limit removes the blur repeated resampling
// leaves while the camera moves, and the old light after an occluder moves.
[numthreads(8,8,1)]
void temporalFog(uint3 id:SV_DispatchThreadID) {
    uint3 n=uint3(fog.grid.xyz);
    if(any(id>=n)) return;
    int3 c0=int3(id);
    float4 value=fogUnpack(fogRaw[froxelIndex(c0,n)]);
    [branch] if(fog.temporal.w>0.) {
        float unused;
        float3 c;
        if(reproject(froxelPosition(float3(id)+.5,unused),n,c)) {
            float4 lo=value, hi=value;
            [unroll] for(int k=0;k<11;++k) {
                int3 o=k<9 ? int3(k%3-1,k/3-1,0) : int3(0,0,k==9?-1:1);
                float4 t=fogUnpack(fogRaw[froxelIndex(clamp(c0+o,0,int3(n)-1),n)]);
                lo=min(lo,t);
                hi=max(hi,t);
            }
            float4 previous=clamp(historyAt(c,n)*float4(fog.ambient.www,1.),lo,hi);
            value=lerp(value,previous,fog.temporal.w);
        }
    }
    fogCurrent[froxelIndex(c0,n)]=fogPack(value);
}

[[vk::binding(18,0)]] StructuredBuffer<uint2> fogLit : register(t8);
[[vk::binding(19,0)]] RWStructuredBuffer<uint2> fogOut : register(u2);

[numthreads(8,8,1)]
void integrateFog(uint3 id:SV_DispatchThreadID) {
    uint3 n=uint3(fog.grid.xyz);
    if(all(id.xy==0u)) {
        fogOut[0]=uint2(1u,n.x);
        fogOut[1]=uint2(n.y,n.z);
        fogOut[2]=uint2(asuint(fog.depth.x),asuint(fog.depth.y));
        fogOut[3]=uint2(asuint(fog.depth.z),uint(fog.grid.w));
        [unroll] for(uint i=4u;i<FOG_HEADER;++i) fogOut[i]=0u;
    }
    if(any(id.xy>=n.xy)) return;
    float unused;
    // The column's ray crosses each slice over a length its axial thickness times this.
    float3 nearer=froxelPosition(float3(float2(id.xy)+.5,0.),unused);
    float3 farther=froxelPosition(float3(float2(id.xy)+.5,n.z),unused);
    float stretch=length(farther-nearer)/fog.depth.z;
    float4 sum=float4(0,0,0,1);
    float before=0.;
    for(uint z=0u;z<n.z;++z) {
        uint index=id.x+n.x*(id.y+n.y*z);
        float after=fogSliceDepth(float(z+1u)/fog.grid.z);
        float4 lit=fogUnpack(fogLit[index]);
        sum=accumulateSegment(sum,emittingSegment(lit.rgb,lit.a,(after-before)*stretch));
        before=after;
        fogOut[FOG_HEADER+index]=fogPack(sum);
    }
}
#endif
