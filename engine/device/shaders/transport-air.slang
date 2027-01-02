// Volumetric fog (docs/fog.md) in the photometric programs that Quality::fogTile accepts, and the air of the open sky
// (docs/open-sky.md) in all programs that support it.
#if defined(PHOTOMETRIC) && !defined(ATMOSPHERE) && !defined(RAY) && !defined(SAMPLE_CUTOUTS) && \
    !defined(JOINT_FILTER) && !defined(DIFFERENTIAL_MOTION)
#define VOLUME_FOG 1
#endif
#if defined(VOLUME_FOG) || defined(OPEN_AIR)
#include "fog.slang"
#endif
#ifdef OPEN_AIR
#include "weather-surface.slang"
#include "open-sky-flash-surface.slang"
// Whether fog, air, clouds or weather apply in front of surfaces.
bool airOn() {
#ifndef VOLUME_FOG
    if(!holds(PART_AIR)) return false;
#endif
    return fogOn();
}
#endif
#if defined(BEHIND) || (defined(MATERIAL) && defined(LOBES))
// The fog that psScene adds to a surface at the end, `path` metres from the eye: in-scattered light and transmittance.
#ifdef OPEN_AIR
// The air in front of a surface, computed once and shared. Two inlined copies in one program make Apple's
// Metal compiler fail in a shader with lobes.
#define AIR_FIRST 1
AirPath airOfSurface(float2 pixel,float depth) {
    AirPath air;
    air.light=0;
    air.left=1.;
#ifdef REFLECT
    [branch] if(holds(PART_EFFECTS) && !(holds(PART_RARE) && frame.reserved[0].y==1) && frame.occlusion.y!=-2. && airOn())
#else
    [branch] if(holds(PART_EFFECTS) && !(holds(PART_RARE) && frame.reserved[0].y==1) && airOn())
#endif
        air=airPath(pixel,depth);
    return air;
}
AirPath airBefore(AirPath air,float path) {
    AirPath before=air;
    if(frame.fog.w>0.) {
        float left=exp(-frame.fog.w*path);
        before.light=frame.fog.rgb*frame.reserved[1].x*(1.-left)*air.left+air.light;
        before.left=left*air.left;
    }
    return before;
}
#else
float4 fogBefore(float2 pixel,float depth,float path) {
    float4 before=float4(0,0,0,1);
    if(frame.reserved[0].y==1.) return before;
    if(frame.fog.w>0.) {
        before.a=exp(-frame.fog.w*path);
        before.rgb=frame.fog.rgb*frame.reserved[1].x*(1.-before.a);
    }
#ifdef VOLUME_FOG
    [branch] if(frame.occlusion.y!=-2. && fogOn()) {
        float4 volume=fogIntegrated(pixel,depth);
        before=float4(before.rgb*volume.a+volume.rgb,before.a*volume.a);
    }
#endif
    return before;
}
#endif
#endif
#ifdef REFLECT
// Pack octahedral directions at ten bits per axis and split the nine-bit
// roughness and a layer bit over the two remaining half lanes. Use only finite, normal halves.
float surfaceBits(uint value) {
    return f16tof32(1024u+(value&16383u)+((value&16384u)<<1));
}
bool transmitting(Surface s) {
#if defined(BEHIND) || defined(SEES_BEHIND)
    return true; // The solid scene is drawn without it, so a surface behind keeps its own light.
#else
#ifdef LOBES
    if(s.lobe.transmission>0) return true;
#endif
    // An opaque texel can read a little below one: block compression stores 254
    // of 255 in many blocks and interpolation rounds. It must not split a plane
    // into opaque and glass, or take the reflection traced for a pane before it.
    return s.base.a<1.-1.5/255.;
#endif
}
float2 encodeSurface(float3 n,float rough,bool layer) {
    n/=max(1e-8,dot(abs(n),float3(1)));
    float2 p=n.xy;
    if(n.z<0) p=(1-abs(p.yx))*float2(p.x<0?-1:1,p.y<0?-1:1);
    uint2 xy=uint2(round(p*511.+511.));
    uint r=2u*uint(round(saturate(rough)*500.))+(layer?1u:0u);
    return float2(surfaceBits(xy.x+((r&31u)<<10)),surfaceBits(xy.y+((r>>5)<<10)));
}
#ifdef LOBES
// The glass draw follows the opaque copy. Trace that copy in its own
// current camera, with no glass or previous-frame highlight in the source.
// Interpolate 1/w along the projected segment. Opposite sides of an
// occluder cannot bracket a hit on one continuous surface.
float4 glassReflection(float3 origin,float3 normal,float3 view,float depth,float rough,float2 pixel,
                       out int2 opaquePixel) {
    opaquePixel=int2(-1);
    float reach=lobeLow(frame.clear.w);
    if(rough>=lobeHigh(frame.clear.w) || reach<=0. || parallelProjection()) return 0.;
    float3 dir=reflect(-view,normal);
    float4 last=frame.vp.apply(float4(origin+dir*reach,1));
    if(last.w<.001) {
        reach*=saturate((depth-.001)/max(1e-6,depth-last.w));
        last=frame.vp.apply(float4(origin+dir*reach,1));
    }
    float2 delta=(last.xy/max(.001,last.w)*float2(.5,-.5)+.5)*frame.screen.xy-pixel;
    float2 room=lerp(-pixel,frame.screen.xy-pixel,step(float2(0),delta));
    float2 clip=abs(room)/max(float2(1e-6),abs(delta));
    float end=min(1.,min(clip.x,clip.y));
    float span=max(abs(delta.x),abs(delta.y))*end;
    if(span<1. || abs(last.w-depth)<1e-6) return 0.;
    uint width,height;
    sceneColour.GetDimensions(width,height);
    float2 extent=float2(width,height);
    float2 z=1./max(float2(depth,last.w),float2(.001));
    float prior=depth;
    [loop] for(int k=1;k<=32;k++) {
        float t=end*(float(k)/32.);
        float2 at=pixel+delta*t;
        float here=1./lerp(z.x,z.y,t);
        float test=sceneColour.Load(int3(clamp(int2(at),int2(0),int2(frame.screen.xy)-1),0)).a;
        [branch] if(test>0. && (prior-test)*(here-test)<=0.) {
            float u=saturate((1./test-z.x)/(z.y-z.x));
            float2 q=pixel+delta*u;
            float4 candidate=sceneColour.Load(int3(clamp(int2(q),int2(0),int2(frame.screen.xy)-1),0));
            if(candidate.a>0. && (prior-candidate.a)*(here-candidate.a)<=0.) {
                float radius=max(1.,rough*rough*length(q-pixel));
                float3 colour=sceneColour.SampleLevel(wrap,clamp(q,radius*.5,
                    max(radius*.5,frame.screen.xy-radius*.5))/extent,log2(radius)).rgb;
                opaquePixel=clamp(int2(q),int2(0),int2(frame.screen.xy)-1);
                return float4(colour/max(1e-8,frame.reserved[1].x*frame.reserved[1].w),frame.bounce.z);
            }
        }
        prior=here;
    }
    return 0.;
}
#endif
// A single screen-space result across all photometric raster materials.
[[vk::binding(14,0)]] Texture2D<float4> reflectionImage : register(t9,space1);
#ifndef BEHIND // behind.slang has another image there.
[[vk::binding(19,0)]] Texture2D<float4> reflectedMotion : register(t10,space1);
#endif
// DrawStyle::reflects.
bool reflects(Instance a) { return a.emissive.w>=0.; }
// The sign identifies the nearest layer. Fully answered mirrors carry
// a two-unit bias so the camera resolve can skip their history, too.
float reflectConfidence(float value,Surface s,out bool current) {
    float magnitude=(value<0)==transmitting(s) ? abs(value) : 0.;
#ifdef LOBES
    if(s.lobe.hair>0) magnitude=0; // The pixel may hold the reflection of what lies behind the hair.
#endif
    current=magnitude>=2.;
    return current ? min(1.,magnitude-2.) : magnitude;
}
#endif
