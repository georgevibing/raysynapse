#define TRANSPORT 1
#if defined(BAKED_LIGHT) && !defined(PHOTOMETRIC)
#define PHOTOMETRIC 1 // Vertex recipes leave it out. Only photometric cameras draw baked light.
#endif
#if defined(PHOTOMETRIC) && !defined(RAY) && !defined(ATMOSPHERE) && !defined(PLAIN_MATERIAL)
#define REFLECT 1
#endif
// Host materials can animate at fixed geometry. They keep the ordinary
// motion path and the existing material interface, including the plain PS.
#if !defined(MATERIAL) && !defined(RAY)
#define SURFACE_SAMPLES 1
#endif
#include "mesh.slang"
#include "cutaway.slang"
#ifdef BAKED_LIGHT
#if defined(RAY) || defined(INDIRECT_SURFACES) || defined(DIFFUSE_GRID) || defined(JOINT_FILTER)
#error "Baked light has no variant of this camera program"
#endif
#include "baked.slang"
#endif
#ifdef ATMOSPHERE
#include "atmosphere.slang"
[[vk::binding(11,0)]] Texture2D<float4> atmosphereAtlas : register(t4,space1);
#endif

// The colour of the sun on this draw. None where the two share no light layer.
float3 keyLight(Instance a) {
    float3 key=frame.radiance.rgb;
    [flatten] if(!sunReaches(frame.radiance.w,a)) key=0;
    return key;
}

Varying vsLight(Input v,uint id:SV_InstanceID) {
    return vertex(v,id,frame.sun);
}

struct LightSample {
    float4 normalDepth : SV_Target0;
    float4 outgoing : SV_Target1;
};

LightSample psLight(Varying i,bool front:SV_IsFrontFace) {
    Instance a=instances[i.id];
    Surface s=readSurface(i.uv,i.color,i.normal,i.tangent,front,a);
#ifdef MATERIAL
    hostSurface(s,a,i.position,i.normal,i.tangent,i.uv,i.color,front);
#endif
#ifdef LOBE_SHADOW
    if(lobeShadowCut(a)) discard;
    // Hair cards may be wound against their normals. The sun sees the side that faces it.
    if(lobeHair(a) && dot(s.n,frame.direction.xyz)<0) s.n=-s.n;
#endif
    float cosine=saturate(dot(s.n,frame.direction.xyz));
    float3 reflected=keyLight(a)*s.base.rgb*(1-s.metal)*cosine/PI;
#ifdef ATMOSPHERE
    reflected*=atmosphereSun(atmosphereAtlas,wrap,i.position);
#endif
    // Compensate for projected area and cap grazing transport to avoid singularities.
    float3 outgoing=a.emissive.rgb+(a.detail.w>0?s.base.rgb:reflected);
    LightSample o;
    o.normalDepth=float4(s.n,i.clip.z+1);
#ifdef PHOTOMETRIC
    outgoing*=frame.reserved[1].x;
    outgoing=min(outgoing/max(cosine,.15),65000);
    o.outgoing=float4(outgoing,1);
    if(frame.reserved[3].x>0) {
        // Base 4096 digits fit exactly in half when shifted into [-2048,2048].
        // Skip high zero (clear), and include z=1 by allowing low=+2048.
        float value=round(saturate(i.clip.z)*16777216.);
        float high=min(floor(value/4096.),4095.);
        o.normalDepth.zw=float2((value-high*4096.)-2048.,high-(high<2048.?2048.:2047.));
        o.outgoing.w=s.n.z;
    }
#else
    o.outgoing=float4(outgoing/max(cosine,.15),1);
#endif
    return o;
}

#ifdef RAY
#include "queries.slang"
#else
#include "bounce.slang"
// The single sun map on a surface. Bumps move its lookup from pixel to pixel, and a smooth coat above
// them would show the difference as hatching in its highlight. Such a coat looks up at the surface
// itself, and the sun fades out where that turns away: bumps there would still catch leaked light.
float surfaceSun(Surface s,float coat,float3 position,float3 surface,bool front) {
#ifdef LOBES
    bool own=s.lobe.coatRough>=0 && coat>0;
    float3 n=own ? unit(surface)*(front?1.:-1.) : s.n;
    float open=sunVisibility(position,n);
    // A faint coat fades the sun less, and without a sun map nothing leaks.
    if(own && frame.filterData.w>=0) open*=lerp(1.,saturate(1+10*dot(n,frame.direction.xyz)),saturate(4*coat));
    return open;
#else
    return sunVisibility(position,s.n);
#endif
}
#endif

#ifdef PHOTOMETRIC
#ifdef SHADOW_PAGES
#include "shadow-pages.slang"
#endif
#ifdef LOBES
// Metres of hair in front of a pixel where no shadow map says it: a lock about ten times as thick as light
// goes straight, lit from outside.
float hairGuess(Lobes l,float3 n,float3 toLight) { return 10*l.hair*max(-l.outer*dot(n,toLight),0.); }
// Depth of hair that the sun crosses to a pixel, in units of MaterialLobes::hair.
float hairSun(Lobes l,float3 p,float3 n,float3 plane) {
    float3 toLight=frame.direction.xyz;
    float guess=hairGuess(l,n,toLight);
#ifdef SHADOW_PAGES
    if(!holds(PART_RARE) || shadowTable[4]!=0u) return hairPages(PAGE_SUN,p,plane,toLight,guess)/l.hair;
#endif
    return hairMap(p,plane,toLight,guess)/l.hair;
}
// The sun on a lobed surface, or on the far side of a thin one. `plane` is the side of the triangle
// that faces the viewer.
float lobeSun(Surface s,float coat,float3 position,float3 surface,float3 plane,bool front,bool far) {
    if(far) scatterFar(s.lobe,frame.direction.xyz,position,plane);
    else scatterReceiver(s.lobe,frame.direction.xyz,position,plane);
#ifdef SHADOW_PAGES
    if(!holds(PART_RARE) || shadowTable[4]!=0u)
        return holds(PART_SUN_PAGES)?pageVisibility(PAGE_SUN,position,plane,frame.direction.xyz)
                                    :fittedSun(position,plane,frame.direction.xyz);
#endif
    [branch] if(far || s.lobe.scatter>0) return sunVisibility(position,plane);
    return surfaceSun(s,coat,position,surface,front);
}
#endif
// Rays also reach a flat triangle that is just turned away from a light, where the round surface it stands for is not.
// How much of the light that surface sees. 1 where the triangle itself faces the light.
float turned(float3 face,float3 between,float3 toLight) {
    return dot(face,toLight)*dot(face,between)>0.?1.:saturate(8.*dot(between,toLight));
}
#include "lights.slang"
// The sun that contact-shadows.slang leaves to a pixel. `steep` is the change of its depth to the next one.
// Glass and thin lines wrote no depth, so the shade there is that of a surface behind them.
uint contactPixel(float3 clip) { return uint(frame.contact.x)+uint(clip.y)*uint(frame.contact.y)+uint(clip.x); }
bool contactOwn(uint word,float3 clip,float steep) {
    return abs(asfloat(word&0xffffff00u)-clip.z)<=2.*steep+1e-4*clip.z;
}
float sunContact(float3 clip,float steep) {
    if(!holds(PART_CONTACT) || frame.contact.z<=0.) return 1.;
    uint word=lightSet[contactPixel(clip)];
    return contactOwn(word,clip,steep)?1.-frame.contact.z*(1.-float(word&255u)/255.):1.;
}
// The sun that rays found, or -1 where the shadow map has to say: without them, and behind what wrote the depth.
float sunRays(float3 clip,float steep,float3 face,float3 between) {
#ifndef WEB
    if(frame.rays.x>0.) {
        uint word=lightSet[contactPixel(clip)];
        if(contactOwn(word,clip,steep)) return float(word&255u)/255.*turned(face,between,frame.direction.xyz);
    }
#endif
    return -1.;
}
#if defined(SHADOW_PAGES) && !defined(BARE_CAMERA)
// The same for lamps, once before localLights. lampContact in lights.slang reads what this finds.
void lampContacts(float3 clip,float steep,float3 between) {
    if(!holds(PART_CONTACT_LAMPS) || frame.contact.w<=0.) return;
    uint pixel=contactPixel(clip);
    if(!contactOwn(lightSet[pixel],clip,steep)) return;
    uint shades=lightSet[pixel+uint(frame.contact.y)*uint(frame.contact.w)];
#ifndef WEB
    if(frame.rays.y>0.) {
        lampRays=true;
        lampSmooth=between;
        lampDark=frame.contactStrengths*(1.-float4(uint4(shades,shades>>8u,shades>>16u,shades>>24u)&255u)/255.);
        lampKeep=frame.rays.z>0.?float4(1.):1.-frame.contactStrengths;
        return;
    }
#endif
    // One to eight ones for each lamp. None where no line came by.
    float4 steps=float4(uint4(countbits(shades&255u),countbits(shades>>8u&255u),countbits(shades>>16u&255u),countbits(shades>>24u)));
    lampDark=frame.contactStrengths*select(steps>0.,(8.-steps)/7.,0.);
}
#endif
#if (defined(MATERIAL) || defined(LOBES)) && !defined(DIFFUSE_GRID) && defined(REFLECT)
#define MATERIAL_PATCHES 1
#endif
#if defined(DIFFUSE_GRID) || defined(OCCLUSION)
#define POINT_READ 1
#include "points.slang"
#endif
#if defined(INDIRECT_SURFACES) || defined(MATERIAL_PATCHES)
#include "indirect.slang"
#elif defined(DIFFUSE_GRID)
#include "diffuse-grid.slang"
#endif
#include "environment.slang"
[[vk::binding(6,0)]] Texture2D<float4> irradianceAtlas : register(t1,space1);
#endif

// Only programs with -DOCCLUSION=1 carry this: those of engine_stage_ambient_occlusion and the lobed
// ones, which serve frames with and without it. Every other program compiles exactly as before.
#ifdef OCCLUSION
#if !defined(PHOTOMETRIC) || defined(RAY) || defined(DIFFERENTIAL_MOTION) || defined(JOINT_FILTER)
#error "Ambient occlusion needs a photometric raster program"
#endif
#define OCCLUSION_APPLY 1
// The view's ambient occlusion from the last frame (ambient-occlusion.slang, FILTER).
// frame.occlusion: x strength, or 0 with no usable field; y 1 where the renderer reset the
// motion; zw the field's width and height. Light points of this frame: 8 more in x, their first word
// in z and blocks across + 8192 * down in w.
[[vk::binding(13,0)]] StructuredBuffer<uint> occlusionField : register(t5,space1);
// Jimenez et al. 2016, equation 10, per channel. ambient-occlusion.hpp, multiBounce.
float3 occlusionBounce(float v,float3 albedo) {
    float3 a=2.0404*albedo-.3324, b=-4.7951*albedo+.6417, c=2.7552*albedo+.6903;
    return min(1.,max(float3(v,v,v),((v*a+b)*v+c)*v));
}
float occlusionHeader(uint at) { return asfloat(occlusionField[at]); }
// Reproject the surface into the last frame's field. Pixels whose stored depth does not
// match, or that were off the screen, keep their light: a revealed surface is never dark.
// After a reset of the renderer every motion is zero, so the field's own camera (its
// header) finds the point instead. That holds for still geometry; a moving object meets
// the depth test.
float3 occlusionScale(float4 previous,bool parallel,float slope,float3 albedo,float3 position) {
    float2 size=frame.occlusion.zw;
    float depth=previous.w;
    float2 uv=projectUV(float4(previous.xyz,parallel?1.:depth));
    [branch] if(frame.occlusion.y==1. || frame.occlusion.y==3. || frame.occlusion.y==7.) {
        uint at=uint(size.x)*uint(size.y);
        float4x4 project;
        [unroll] for(int r=0;r<4;++r)
            [unroll] for(int c=0;c<4;++c)
                project[r][c]=occlusionHeader(at+uint(r*4+c));
        float3 eye=float3(occlusionHeader(at+16u),occlusionHeader(at+17u),occlusionHeader(at+18u));
        float3 forward=float3(occlusionHeader(at+19u),occlusionHeader(at+20u),occlusionHeader(at+21u));
        float3 relative=position-eye;
        uv=projectUV(mul(project,float4(relative,1)));
        depth=dot(relative,forward);
    }
    if(!(depth>1e-6)) return 1.;
    if(any(uv<0.) || any(uv>1.)) return 1.;
    float2 t=uv*size-.5, base=floor(t), f=t-base;
    float tolerance=max(.02*depth,2.*slope);
    float kept=0., value=0.;
    [unroll] for(int i=0;i<4;++i) {
        int2 q=clamp(int2(base)+int2(i&1,i>>1),int2(0,0),int2(size)-1);
        uint packed=occlusionField[uint(q.y)*uint(size.x)+uint(q.x)];
        float w=((i&1)!=0?f.x:1.-f.x)*((i>>1)!=0?f.y:1.-f.y);
        if(abs(f16tof32(packed>>16u)-depth)<=tolerance && w>0.) {
            kept+=w;
            value+=w*float((packed>>4u)&4095u)/4095.;
        }
    }
    [branch] if(!(kept>.01)) {
        // All four belong to another surface, as where 4 x samples put an object's depth in
        // a pixel the floor also covers. The texel of the 3 x 3 around with the closest
        // depth decides, if it is close enough.
        int2 centre=int2(floor(uv*size));
        float closest=tolerance;
        [unroll] for(int i=0;i<9;++i) {
            int2 q=clamp(centre+int2(i%3-1,i/3-1),int2(0,0),int2(size)-1);
            uint packed=occlusionField[uint(q.y)*uint(size.x)+uint(q.x)];
            float miss=abs(f16tof32(packed>>16u)-depth);
            if(miss<=closest) {
                closest=miss;
                kept=1.;
                value=float((packed>>4u)&4095u)/4095.;
            }
        }
        if(!(kept>0.)) return 1.;
    }
    // OcclusionQuality::traced stores a quarter of the light's ratio to the probes. See RELIGHT.
    if(frame.occlusion.x>=4.) return lerp(1.,4.*value/kept,frame.occlusion.x-4.);
    return lerp(float3(1,1,1),occlusionBounce(value/kept,saturate(albedo)),frame.occlusion.x);
}
#endif

#ifdef JOINT_FILTER
#include "joint.slang"
#endif

// Volumetric fog (docs/fog.md) in the photometric programs that Quality::fogTile accepts, and the air of the open sky
// (docs/open-sky.md) in all that know it.
#if defined(PHOTOMETRIC) && !defined(ATMOSPHERE) && !defined(RAY) && !defined(SAMPLE_CUTOUTS) && \
    !defined(JOINT_FILTER) && !defined(DIFFERENTIAL_MOTION)
#define VOLUME_FOG 1
#endif
#if defined(VOLUME_FOG) || defined(OPEN_AIR)
#include "fog.slang"
#endif
#ifdef OPEN_AIR
#include "weather-surface.slang"
// Whether something in the air lies in front of surfaces.
bool airOn() {
#ifndef VOLUME_FOG
    if(!holds(PART_AIR)) return false;
#endif
    return fogOn();
}
#endif
#if defined(BEHIND) || (defined(MATERIAL) && defined(LOBES))
// The fog that psScene lays over a surface at the end, `path` metres from the eye: its light and what it lets through.
#ifdef OPEN_AIR
AirPath airBefore(float2 pixel,float depth,float path) {
    AirPath before;
    before.light=0;
    before.left=1.;
    if(frame.reserved[0].y==1.) return before;
    if(frame.fog.w>0.) {
        before.left=exp(-frame.fog.w*path);
        before.light=frame.fog.rgb*frame.reserved[1].x*(1.-before.left);
    }
    [branch] if(frame.occlusion.y!=-2. && airOn()) {
        AirPath air=airPath(pixel,depth);
        before.light=before.light*air.left+air.light;
        before.left*=air.left;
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
    return true; // The solid scene is in the picture without it, so what lies behind keeps its own light.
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
#if defined(REFLECT) || defined(BAKED_LIGHT) || defined(DIFFUSE_GRID)
// Split-sum weight of the base lobe without an environment table (Karis 2014).
float3 reflectWeight(float3 f0,float rough,float nv) {
    const float4 c0=float4(-1,-.0275,-.572,.022);
    const float4 c1=float4(1,.0425,1.04,-.04);
    float4 r=rough*c0+c1;
    float a004=min(r.x*r.x,exp2(-9.28*nv))*r.x+r.y;
    float2 ab=float2(-1.04,1.04)*a004+r.zw;
    return saturate(f0*ab.x+ab.y);
}
#endif

// With standard [0,1] orthographic depth the affine Z row points forward
// and its length is 1/(far-near). Normalize after rescaling so a long clip
// range does not turn a unit view direction into a near-zero vector.
bool parallelProjection() {return all(float3(frame.vp.x.w,frame.vp.y.w,frame.vp.z.w)==0);}
float3 cameraZ() {return float3(frame.vp.x.z,frame.vp.y.z,frame.vp.z.z);}
float rowScale(float3 r) {return max(max(abs(r.x),abs(r.y)),max(abs(r.z),1e-30));}
// How much of a surface at `p` the holes of Effects::cutaways take, from 0 to 1. The depth-first program
// of the browser repeats this in WGSL. See scene-pass in webgpu/transport.cpp.
float cutawayAt(Instance a,float3 p) {
    float gone=0;
    [branch] if(holds(PART_CUTAWAYS) && cutsAway(a)) {
        for(uint k=0;k<4u && frame.cutaways[2*k].w>0;++k) {
            float4 place=frame.cutaways[2*k],shape=frame.cutaways[2*k+1];
            float3 to=place.xyz-p;
            float gap,off;
            if(parallelProjection()) {
                float3 along=unit(cameraZ()/rowScale(cameraZ()));
                gap=dot(to,along);
                off=length(to-along*gap);
            } else {
                float3 sight=place.xyz-frame.eyeTime.xyz;
                float reach=max(length(sight),1e-3);
                float3 ray=p-frame.eyeTime.xyz;
                float at=dot(ray,sight)/reach;
                gap=reach-at;
                // The hole is a cone with its tip at the eye, so it looks as wide on whatever it opens.
                off=length(ray-sight*(at/reach))*reach/max(at,1e-3);
            }
            gone=max(gone,cutawayShare(gap,off,place.w,shape.x,shape.y,shape.z));
        }
    }
    return gone;
}
// Whether this pixel is one of the gone ones. A program that shades behind its own depth passes a small
// `lenience`: it must never cut a pixel whose depth is there already, or nothing would fill it.
bool cutawayHole(Instance a,float3 p,float2 pixel,float lenience) {
    float gone=cutawayAt(a,p);
    return gone>0 && gone>cutawayGrain(floor(pixel.x),floor(pixel.y),frame.cutaways[1].w)+lenience;
}

// The WebGPU opaque and transparent pipelines share one module. Only
// transparent draws can carry a footprint. Specialize at pipeline creation.
#ifdef WEB
[[vk::constant_id(12)]] const bool emitterPass = false;
#else
static const bool emitterPass = true;
#endif

#ifdef THIN_FOOTPRINT
// Project the full edge, including nonuniform object scale and perspective.
// Move only clip XY, leaving the true depth test and lighting position alone.
float2 footprintOffset(float4 clip,float4 across,float side,out float2 shape) {
    shape=0.;
    if(clip.w<=0. || clip.w-across.w<=0.) return 0.;
    float2 span=(across.xy-clip.xy*(across.w/clip.w))/(clip.w-across.w);
    float2 size=frame.finishBloom.w>=4. ? frame.reserved[2].zw : frame.screen.xy;
    float2 axis=float2(.5,-.5)*size*span;
    float pixels=length(axis);
    if(pixels<1.e-6) return 0.;
    // In the single-sample output pass rasterize all pixel centres whose
    // unit square could intersect this strip. Opposite vertices must have
    // opposite distances, with the same orientation along the whole edge.
    bool split=frame.finishBloom.w>=4. && frame.reserved[3].w==-1.;
    float extra=split ? 1.414214 : max(0.,1.-pixels);
    shape=float2(.5*side*(pixels+extra),pixels);
    return span*(.5*clip.w*extra/pixels);
}
float2 widen(inout Varying o,Instance a,float4 axis,Input v) {
    if(axis.w==0.) return float2(0.,-1.);
    // Only the GPU copy of a single-joint part uses the tangent frame.
    // Packed motion provides its previous point, but only the current basis.
    if(axis.w<0.) {
        float3 t=v.tangent.xyz,b=cross(v.normal,t)*v.tangent.w;
        axis=float4(unit(t*axis.x+b*axis.y+v.normal*axis.z),-axis.w);
    }
    // Choose the same orientation along the whole strip. Under
    // perspective the larger projected component can change mid-edge.
    float major=abs(axis.x)>abs(axis.y) ? axis.x : axis.y;
    float side=sign(abs(major)>abs(axis.z) ? major : axis.z);
    float4 edge=float4(axis.xyz*axis.w,0.);
    float2 coverage,unused;
    o.clip.xy+=footprintOffset(o.clip,frame.vp.apply(a.world.apply(edge)),side,coverage);
    o.previous.xy+=footprintOffset(o.previous,frame.previous.apply(a.previous.apply(edge)),side,unused);
    return coverage;
}
#endif
#ifdef CLUSTERS
Varying vsScene(uint index:SV_VertexID) {
    uint id,vertexIndex;
    Input v=clusterCorner(index,id,vertexIndex);
    Varying o=vertex(v,id,frame.vp);
#ifdef SURFACE_SAMPLES
    o.leadingVertex=vertexIndex;
#endif
#elif defined(SURFACE_SAMPLES)
Varying vsScene(Input v,uint object:TEXCOORD6,uint vertexIndex:SV_VertexID
#ifdef THIN_FOOTPRINT
                ,float4 across:TEXCOORD1,float4 secondary:TEXCOORD2
#endif
#ifdef BAKED_LIGHT
                ,uint bounce:TEXCOORD3,float4 lamps:TEXCOORD4,float skyShare:TEXCOORD5
#endif
) {
    Varying o=vertexOf(v,object,frame.vp);
    o.leadingVertex=vertexIndex;
#else
// The host streams the number of each object, so that Quality::occlusionCulling can leave out some copies.
Varying vsScene(Input v,uint object:TEXCOORD6
#ifdef BAKED_LIGHT
                ,uint bounce:TEXCOORD3,float4 lamps:TEXCOORD4,float skyShare:TEXCOORD5
#endif
) {
    Varying o=vertexOf(v,object,frame.vp);
#endif
#ifdef BAKED_LIGHT
    o.baked=float4(bakedBounce(bounce),skyShare);
    o.lamps=lamps;
#endif
    // The photometric path shares this vertex entry with standard raster.
    // Enlarge only the support of a declared small emitter. Leave clip Z
    // and W alone so the rasterizer still tests the surface against depth.
    float4 footprint=instances[o.id].detail;
    // A compact emitter footprint is expressed in the primary camera's
    // pixels. The mirror and the surface capture rasterize its mesh.
    [branch] if(emitterPass && footprint.w==2. && frame.reserved[1].w>0. && frame.occlusion.y>=0.) {
        float2 center=(footprint.xy*frame.screen.zw-.5)*float2(2,-2)*o.clip.w;
        // Bound both diagonals of the filtered square, with margin for a
        // tessellated silhouette. The pixel shader evaluates the true weight.
        o.clip.xy-=float2(2,-2)*frame.jitter.xy*o.clip.w;
        float scale=1.6*(1.+2./max(footprint.z,1e-6));
        o.clip.xy=center+(o.clip.xy-center)*scale;
    }
#ifdef PRECISE_CAMERA
    // Use the same arithmetic on the history path as on the current clip.
    precise float4 previous=frame.previous.apply(o.previous);
    o.previous=previous;
#else
    o.previous=frame.previous.apply(o.previous);
#endif
#ifdef THIN_FOOTPRINT
    Instance draw=instances[o.id];
    float2 first=widen(o,draw,across,v);
    float2 second=widen(o,draw,secondary,v);
    float weight=saturate(first.y)*(second.y<0. ? 1. : saturate(second.y));
    // After reconstruction this pass writes to the unjittered output grid.
    if(frame.finishBloom.w>=4.) o.clip.xy-=float2(2,-2)*frame.jitter.xy*o.clip.w;
    o.color.a=weight;
    o.coveredTint.a=weight;
    if(frame.finishBloom.w>=4. && frame.reserved[3].w==-1.)
        o.coveredTint=float4(first,second);
    // The alpha output must carry geometric coverage through source-over.
    // No indexed draw can address vertex UINT32_MAX.
    o.leadingVertex=0xffffffffu;
#endif
    // Clip W stays one for UV and covered-sample interpolation. Its previous
    // lane is free to carry previous axial depth for the history test. A lens
    // or clip-plane change already resets previousVP to the current matrix.
    float previousDepth=o.previous.w;
    [branch] if(parallelProjection()) {
        float scale=rowScale(cameraZ());
        float3 axis=cameraZ()/scale;
        previousDepth=(dot(axis,o.position-frame.eyeTime.xyz)+(o.previous.z-o.clip.z)/scale)
                      *rsqrt(dot(axis,axis));
    }
#ifdef DIFFERENTIAL_MOTION
    // Interpolate the change before dividing by depth. This cancels the
    // shared rasterisation error on adjacent subpixel triangles. Keep
    // previous w independently for reprojection and the history test.
    float3 deltaClip=o.previous.xyw-o.clip.xyw;
    o.previous=float4(deltaClip,previousDepth);
#else
    o.previous.w=previousDepth;
#endif
    // A replacement or teleport has no previous surface. The all-zero matrix
    // marker cannot be an affine transform, including on a moving material.
    // Clear after the orthographic depth reconstruction as well.
    if(frame.finishBloom.w>=4. && all(instances[o.id].previous.x.xyz==0.))
        o.previous=float4(0.);
    return o;
}
#include "picture-layers.slang"

// Estimate an isotropic footprint. Hardware anisotropy and sampler bias may differ.
float3 albedoMipColor(float2 du,float2 dv) {
    uint w,h,levels;
    albedo.GetDimensions(0,w,h,levels);
    if(levels<=1) return float3(.5);
#ifdef SAMPLE_CUTOUTS
    // cutoutColor gathers the base level even under minification.
    return float3(0,1,1);
#else
    float2 size=float2(w,h);
    float2 dx=du*size, dy=dv*size;
    float lod=min(.5*log2(max(1.,max(dot(dx,dx),dot(dy,dy)))),float(levels-1));
    // Cyan, green, yellow, red and magenta at levels 0, 2, 4, 6 and 8+.
    return saturate(float3(.5*lod-1,3-.5*lod,abs(.5*lod-2)-1));
#endif
}

#ifdef SAMPLE_CUTOUTS
#include "cutouts.slang"
#endif

#ifdef PHOTOMETRIC
// Projected equal-area square convolved with a separable unit tent. See
// render::emitterCoverage. Evaluate before exposure and before the halo.
float2 emitterIntegral(float2 t) {
    float2 q=clamp(t,-1.,1.);
    return .5+q*(1.-.5*abs(q));
}
float emitterWeight(float2 distancePx,float widthPx) {
    float2 w=emitterIntegral(distancePx+.5*widthPx)-emitterIntegral(distancePx-.5*widthPx);
    return saturate(w.x)*saturate(w.y);
}
#endif

struct Result {
    float4 hdr:SV_Target0;
    float4 motion:SV_Target1;
#ifdef SCATTER
    // For the blur (scatter.slang): the diffuse light without the colour of the skin, with the share
    // that scatters in alpha, and the square root of that colour with the scatter profile in alpha.
    float4 lit:SV_Target2;
    float4 pigment:SV_Target3;
#endif
};
#ifdef SURFACE_SAMPLES
// CDF of the projection of a uniform rectangle. Convolving two uniform
// intervals gives a linear middle and quadratic tails, including at a
// grazing angle where one interval disappears.
float2 stripCDF(float2 x,float2 extent) {
    float a=max(1.e-6,max(extent.x,extent.y));
    float b=min(extent.x,extent.y);
    float2 t=abs(x);
    // Bound the unused quadratic before interpolation. At an axis-aligned
    // edge b vanishes and an unbounded tail cancels the linear value.
    float2 ramp=min(b,max(0.,.5*(a+b)-t));
    float2 tail=ramp*ramp/max(1.e-9,2.*a*b);
    tail=lerp(tail,.5-t/a,step(t,.5*(a-b)));
    return .5+sign(x)*(.5-tail);
}
float2 stripArea(float2 shape,float2 gradient) {
    if(shape.y<0.) return 1.;
    float2 centre=shape.x+float2(-.25,.25)*gradient.y;
    float2 extent=abs(gradient)*float2(1.,.5);
    return saturate(stripCDF(centre+.5*shape.y,extent)-stripCDF(centre-.5*shape.y,extent));
}
#endif
#ifdef CUT_DEPTH
// The depth of an alpha tested draw, before psScene shades it. Read the tint and multiply as psScene
// and readSurface do, so that both cut the same pixels, also at the edges of a multisampled triangle.
// A host surface shader may lower the alpha, so it runs here too.
void psCutDepth(Varying i
#ifdef MATERIAL
                ,bool front:SV_IsFrontFace
#endif
) {
    Instance a=instances[i.id];
    float4 tint=i.color;
    if(frame.reserved[3].w>0) tint=i.coveredTint;
#ifdef MATERIAL
    Surface s=readSurface(i.uv,tint,i.normal,i.tangent,front,a);
    hostSurface(s,a,i.position,i.normal,i.tangent,i.uv,tint,front);
    float alpha=s.base.a;
#else
    float alpha=albedo.Sample(wrap,i.uv).a*tint.a*a.base.a;
    if(alpha<a.surface.w) discard;
#endif
#ifdef PHOTOMETRIC
    if(cutawayHole(a,i.position,i.clip.xy,0.)) discard;
#endif
#ifdef REFLECT
    // A mirrored view cuts what stands behind its plane, as psScene does.
    if(frame.occlusion.y==-2. && (dot(frame.clear,float4(i.position,1))<=0. || (a.surface.w<0. && alpha<.5))) discard;
#endif
}
#endif
// Depth and stencil go before this program where the depth of alpha tested draws is already there.
// Then only the front surface is shaded and the discard below cuts nothing new. It stays, because the
// derivatives at the edge of a triangle depend on it. EARLY_DEPTH marks a host surface shader without
// a discard of its own. See engine_stage_material.
#if defined(EARLY_DEPTH) || (defined(CENTER_PAGES) && !defined(WEB) && !defined(MATERIAL) && !defined(LOBES) && !defined(SAMPLE_CUTOUTS))
[earlydepthstencil]
#endif
Result psScene(Varying i,bool front:SV_IsFrontFace
#ifdef SAMPLE_CUTOUTS
               ,uint sampleID:SV_SampleIndex
#endif
) {
    float2 cameraPixel=i.clip.xy;
#ifdef PHOTOMETRIC
    bool faulty=false; // See showingFaults.
#endif
#ifdef SURFACE_SAMPLES
    float2 acrossX=ddx(i.coveredTint.xz),acrossY=ddy(i.coveredTint.xz);
    // Convert back to camera coordinates for lighting, fog and velocity.
    bool widened=holds(PART_RARE) && i.leadingVertex==0xffffffffu;
    if(widened && frame.finishBloom.w>=4.)
        cameraPixel=(cameraPixel/frame.reserved[2].zw+frame.jitter.xy)*frame.screen.xy;
#endif
#ifdef SHADOW_PAGES
    // Interpolated shading normals generally differ from the receiver plane.
    float3 face=unit(cross(ddx(i.position),ddy(i.position)));
    float3 plane=face*(dot(face,i.normal)<0?-1:1)*(front?1:-1);
#endif
    float2 du=ddx(i.uv), dv=ddy(i.uv);
#ifdef LOBES
    float bend=length(fwidth(unit(i.normal)))/max(length(fwidth(i.position)),1e-6);
    float3 dx=ddx(i.position), dy=ddy(i.position);
    float3 bx=ddx(unit(i.normal)), by=ddy(unit(i.normal));
#endif
#ifdef OCCLUSION_APPLY
    float occlusionSlope=fwidth(i.previous.w);
#endif
#if defined(PHOTOMETRIC) && !defined(RAY)
    float depthSteep=fwidth(i.clip.z);
#endif
    Instance a=instances[i.id];
#if defined(MATERIAL) && defined(LOBES)
    hostLobes(a);
#endif
#ifdef WEB
    if(!holds(PART_COATS)) a.detail.xyz=0.;
#endif
    // Estimate the triangle plane while derivatives are still uniform.
    float3 facePlane=cross(ddx(i.position),ddy(i.position));
#ifdef OPEN_AIR
    float footprint=length(fwidth(i.position)); // Metres in a pixel, for the weather.
#endif
    bool parallel=holds(PART_RARE) && parallelProjection();
    float3 v=unit(frame.eyeTime.xyz-i.position);
    float axialDepth=i.viewDepth;
    [branch] if(parallel) {
        v=-unit(cameraZ()/rowScale(cameraZ()));
        axialDepth=dot(v,frame.eyeTime.xyz-i.position);
    }
#ifdef POINT_READ
    // What light points are compared with, while derivatives are still uniform.
    PointView pointView;
    pointView.pixel=cameraPixel;
    pointView.key=parallel?axialDepth:1./axialDepth;
    pointView.slope=float2(ddx(pointView.key),ddy(pointView.key));
    pointView.face=unit(facePlane);
    if(dot(pointView.face,v)<0.) pointView.face=-pointView.face;
    pointView.off=parallel?abs(dot(v,pointView.face)):abs(dot(i.position-frame.eyeTime.xyz,pointView.face))*pointView.key;
    pointView.parallel=parallel;
#endif
#ifdef SAMPLE_CUTOUTS
    float2 offset=sampleOffset(sampleID);
    float4 position=atSample(float4(i.uv,parallel?axialDepth:0.,1)/i.viewDepth,offset);
    float4 tint=atSample(i.color/i.viewDepth,offset);
    if(position.w<=0) discard;
    float2 uv=position.xy/position.w;
    float4 base=cutoutColor(a,uv,tint/position.w);
    Surface s=readSurface(uv,base,i.normal,i.tangent,front,a,du,dv);
#else
    float4 tint=i.color;
#ifdef PHOTOMETRIC
    if(holds(PART_DETAIL) && frame.reserved[3].w>0) tint=i.coveredTint;
#endif
    Surface s=readSurface(i.uv,tint,i.normal,i.tangent,front,a);
#ifdef SURFACE_SAMPLES
    // An opaque map can carry unrelated data in alpha. Only geometric
    // coverage sets the source-over weight for a widened footprint.
    if(widened) s.base.a=tint.a;
#endif
#endif
#ifdef BEHIND
    // No copy of the scene stands behind the passes for reflections.
    behindPlace=i.position;
    behindFacing=unit(i.normal)*(front?1:-1);
    behindPixel=cameraPixel;
    behindAway=frame.occlusion.y<0. ? 0. : axialDepth;
#ifdef OPEN_AIR
    AirPath airThere=airBefore(cameraPixel,axialDepth,parallel ? max(0.,axialDepth) : length(i.position-frame.eyeTime.xyz));
    behindAir=airThere.light;
    behindLeft=airThere.left;
#else
    behindFog=fogBefore(cameraPixel,axialDepth,parallel ? max(0.,axialDepth) : length(i.position-frame.eyeTime.xyz));
#endif
#endif
#ifdef MATERIAL
    hostSurface(s,a,i.position,i.normal,i.tangent,i.uv,tint,front);
#endif
#ifdef LOBES
    eyeSurface(s,a,tint,i.uv,du,dv,dx,dy,i.normal,i.tangent,front,v);
    lobeScatter(s.lobe,a,bend);
    hairSurface(s,a,du,dv,dx,dy,bx,by,i.normal,i.tangent,front,v);
#ifdef SHADOW_PAGES
    [branch] if(s.lobe.hair>0) plane=face*(dot(face,v)<0?-1:1);
#endif
#endif
#ifdef PHOTOMETRIC
    // What is seen through anyway thins out evenly.
    [branch] if(a.surface.w<0) s.base.a*=1-cutawayAt(a,i.position);
    else if(cutawayHole(a,i.position,i.clip.xy,1./512.)) discard;
#endif
// A host shader that defines OWN_WEATHER calls groundCover itself, or leaves the weather out.
#if defined(OPEN_AIR) && !defined(OWN_WEATHER)
#ifdef LOBES
    [branch] if(holds(PART_WEATHER) && a.detail.w==0. && s.lobe.hair<=0. && s.lobe.iris<=0. && weathers(a) && airHas(AIR_GROUND))
#else
    [branch] if(holds(PART_WEATHER) && a.detail.w==0. && weathers(a) && airHas(AIR_GROUND))
#endif
        weatherSurface(s,a,i.position,unit(i.normal)*(front?1.:-1.),i.uv,tint.rgb*a.base.rgb,footprint);
#endif
#ifdef REFLECT
    bool currentReflection=false;
#ifdef LOBES
    float4 opaqueMotion=0;
    bool traceGlass=false;
#endif
    // Capture the nearest layer drawn before the colour copy, including host normals.
#ifdef LOBES
    if(holds(PART_REFLECT) && frame.occlusion.y==-1. && lobeLow(a.normal.w.z)>0.) discard;
#endif
    // A blended surface too rough to reflect leaves the pixel to what stands behind it.
    if(holds(PART_REFLECT) && frame.occlusion.y==-1. && a.surface.w<0. && mirrorRough(s)>=f16tof32(asuint(frame.clear.w)>>16)) discard;
    // Carry both halves of each position coordinate to the trace. An error along
    // the receiver plane shifts the reflected edge even on a perfectly flat floor.
    // Discard after the last implicit texture gradient. The virtual eye
    // sees only the front half space, including geometry outside the main view.
    // It keeps one surface for each pixel. A blended one counts from half opacity,
    // so what stands behind smoke or a pane is not replaced by a solid sheet.
    if(holds(PART_REFLECT) && frame.occlusion.y==-2. && (dot(frame.clear,float4(i.position,1))<=0. || (a.surface.w<0. && s.base.a<.5))) discard;
#ifdef BEHIND
    if(holds(PART_REFLECT) && frame.occlusion.y==-2. && a.surface.w<0.) discard; // It would hide what stands there.
#endif
    [branch] if((holds(PART_SURFACE) && !holds(PART_LAYERS)) || (holds(PART_REFLECT) && frame.occlusion.y==-1.)) {
        Result surface;
        float3 coarse=f16tof32(f32tof16(clamp(i.position,-65000.,65000.)));
        float2 packed=encodeSurface(mirrorNormal(s),mirrorRough(s),transmitting(s));
        // DrawStyle::reflects is off: an empty pixel traces nothing.
        if(!reflects(a)) packed=0.;
        surface.hdr=float4(coarse,packed.x);
        surface.motion=float4(i.position-coarse,packed.y);
#ifdef SCATTER
        surface.lit=surface.pigment=0;
#endif
        return surface;
    }
#endif
#ifdef BAKED_LIGHT
    Baked baked=readBaked(i.baked,i.lamps,a,matteNormal(s));
    bakedLamps=baked.lamps;
#endif
    // Preserve material coverage and straight alpha. Bypass all lighting
    // and exposure once the normal map and face orientation are known.
    [branch] if((holds(PART_LAYERS) && holds(PART_SURFACE)) || (holds(PART_RARE) && inspectingSurface())) {
        Result inspection;
        float3 rgb=saturate(s.n*.5+.5);
        [branch] if(inspectingMip()) rgb=albedoMipColor(du,dv);
        else [branch] if(holds(PART_LAYERS) && frame.finishBloom.y>8.)
            rgb=pictureLayer(uint(frame.finishBloom.y),s,a.emissive.rgb*frame.reserved[1].x*frame.reserved[1].w,i.id,
                             facePlane,front,i.uv,i.position,v);
        // Count each surviving layer once, including a blended surface regardless
        // of opacity. The diagnostic PSO adds red and skips the depth test.
        inspection.hdr=inspectingLayers()?float4(1,0,0,0):float4(rgb,s.base.a);
        inspection.motion=float4(0);
#ifdef SCATTER
        inspection.lit=inspection.pigment=0;
#endif
        return inspection;
    }
    // The light alone, as it falls on matte grey.
    [branch] if(holds(PART_LAYERS) && showingLightOnly()) {
        s.base.rgb=.5;
        s.metal=0.;
    }
    float3 d=frame.pointPosition.xyz-i.position;
    float3 key=keyLight(a);
#ifdef OPEN_AIR
    [branch] if(holds(PART_AIR)) key*=airSunShare(i.position);
#endif
    float3 direct=key*litSurface(s,a,v,frame.direction.xyz);
#ifdef LOBES
    float3 directBack=key*scatterBack, localBack=0;
    float2 directEntry=irisEntry, localEntry=0;
#endif
#ifdef SCATTER
    // Every term of the light once more, diffuse and without the colour of the surface.
    float3 directLit=key*scatterLit, localLit=0, lit=0;
    scatterLamps=0;
#endif
// The footprint integral reads the stock maps and would undo a host normal.
#if defined(PHOTOMETRIC) && !defined(MATERIAL)
#ifdef JOINT_FILTER
    float3 fill=0;
    bool useGrid=frame.reserved[1].z>0 && a.surface.z>0 && a.detail.w==0;
    [branch] if(useGrid) {
#ifdef REFLECT
        // Every mapped tap evaluates the environment. Replace its base lobe there,
        // or weight the resolved hit once if the scene has no environment.
        float4 mappedHit=0;
        [branch] if(holds(PART_REFLECT) && frame.occlusion.y>=2. && frame.reserved[0].y!=1 && reflects(a)) {
            mappedHit=reflectionImage.Load(int3(int2(cameraPixel),0));
            mappedHit.a=reflectConfidence(mappedHit.a,s,currentReflection);
            if(frame.reserved[0].w>0)
                reflectSpecular=float4(mappedHit.rgb/frame.reserved[0].w,mappedHit.a);
        }
#endif
        integrateMapped(a,s,tint,i.normal,i.tangent,i.uv,du,dv,front,v,i.position,direct,fill);
#ifdef REFLECT
        if(mappedHit.a>0 && frame.reserved[0].w<=0) {
            float3 f0=lerp(float3(.04),saturate(s.base.rgb),s.metal);
            float3 w=unit(v+s.n*max(0.,.001-dot(v,s.n)));
            fill+=mappedHit.a*mappedHit.rgb*reflectWeight(f0,max(.072,s.rough),saturate(dot(s.n,w)))*s.ao;
        }
#endif
    }
#else
    // A broad specular lobe does not guarantee a smooth diffuse response
    // at the terminator. Integrate both over the same normal footprint.
    [branch] if(holds(PART_RARE)
#ifdef LOBES
                && s.lobe.iris<=0 // A cornea is smooth, and the iris behind it has a relief of its own.
                && s.lobe.hair<=0 // The lamps come once the depth of hair is known.
#endif
                && frame.reserved[1].z>0 && a.surface.z>0 && any(frame.radiance.rgb>0))
#ifdef SAMPLE_CUTOUTS
        direct=key*sampleFootprint(sampleID,s,a,i.normal,i.tangent,i.uv,du,dv,front,v,frame.direction.xyz);
#else
    {
        direct=key*keyFootprint(s,a,i.normal,i.tangent,i.uv,du,dv,front,v,frame.direction.xyz);
#ifdef LOBES
        directBack=key*scatterBack;
#endif
#ifdef SCATTER
        directLit=key*scatterLit;
#endif
    }
#endif
#endif
#endif
#ifdef ATMOSPHERE
    float3 beam=atmosphereSun(atmosphereAtlas,wrap,i.position);
    direct*=beam;
#ifdef LOBES
    directBack*=beam;
#endif
#endif
#if defined(PHOTOMETRIC) && !defined(WEB)
    // Keep native point radiance identical with and without a shadow
    // table. Receiver arithmetic must not change its rounding.
    precise float3 local=0;
#else
    float3 local=0;
#endif
    [branch] if(holds(PART_RARE) && any(frame.pointIntensity.rgb>0))
    {
        local=frame.pointIntensity.rgb*litSurface(s,a,v,unit(d))/max(.001,dot(d,d));
#ifdef LOBES
        localBack=frame.pointIntensity.rgb*scatterBack/max(.001,dot(d,d));
        localEntry=irisEntry;
#endif
#ifdef SCATTER
        localLit=frame.pointIntensity.rgb*scatterLit/max(.001,dot(d,d));
#endif
    }
#ifdef SHADOW_PAGES
    pageContact=bends(a)
#ifdef LOBES
                || s.lobe.scatter>0 || any(s.lobe.sheen>0)
#endif
                ? 1. : 0.;
#endif
    float3 diffuse=frame.ambientExposure.rgb*s.ao;
#ifdef BAKED_LIGHT
    diffuse*=baked.sky;
#endif
#ifdef DIFFUSE_GRID
    // Probes know how much of the distant light reaches this place, and what others return.
    bool useField=fieldOn();
    FieldLight field;
    field.bounce=0.;
    field.sky=1.;
#ifdef WEB
    bool search=holds(PART_PROBES);
#else
    bool search=command.points==0;
#endif
    [branch] if(useField) {
        [branch] if(search) field=fieldLight(uint(-frame.bounce.w),i.position,matteNormal(s),v);
        else field=fieldPoints(uint(-frame.bounce.w),pointView,matteNormal(s));
    }
    diffuse*=field.sky;
#endif
#ifdef JOINT_FILTER
    if(useGrid) diffuse=0;
#endif
    float3 glossy=0;
#ifdef PHOTOMETRIC
    bool meter=holds(PART_RARE) && frame.reserved[0].y==1;
    bool nearBody=false;
    [branch] if(frame.direction.w>0. && a.detail.w==0 && !meter) nearBody=gatherShade(i.position);
    float3 extra=0;
    [branch] if(frame.reserved[0].x>0) {
        float contact=0.;
#ifdef REFLECT
        if(holds(PART_REFLECT) && frame.occlusion.y>=2. && a.detail.w==0 && !meter && !transmitting(s) && reflects(a))
            contact=saturate(reflectionImage.Load(int3(int2(cameraPixel),0)).a-4.);
#ifdef LOBES
        if(s.lobe.hair>0) contact=0;
#endif
#endif
        // Interpolating world XYZ can move a sub-milliradian beam across
        // the pixel. Intersect the two pixel planes through the eye and
        // scale that ray by interpolated clip W (including camera jitter).
        float2 pixel=cameraPixel;
        float z=axialDepth;
#ifdef SAMPLE_CUTOUTS
        // At a cutout the directional falloff of a narrow spotlight can
        // change within one pixel. Use the same covered sample that passed
        // opacity, with reciprocal clip W already interpolated at its UV.
        pixel+=offset;
        z=parallel?position.z:1./position.w;
#endif
        float2 ndc=(pixel-.5*frame.screen.xy)*(float2(2,-2)*frame.screen.zw);
        float3 w=float3(frame.vp.x.w,frame.vp.y.w,frame.vp.z.w);
        float3 r=cross(float3(frame.vp.x.x,frame.vp.y.x,frame.vp.z.x)-ndc.x*w,
                       float3(frame.vp.x.y,frame.vp.y.y,frame.vp.z.y)-ndc.y*w);
        float den=dot(r,w);
        float3 eye=abs(den)>1.e-12 ? frame.eyeTime.xyz : float3(0);
        float3 receiver=abs(den)>1.e-12 ? r*(z/den) : i.position;
        float3 origin=0;
        [branch] if(parallel) {
            // Orthographic rays start at distinct points on the eye plane.
            // Undo jitter in UV, then invert the orthogonal X and Y rows.
            float2 xy=ndc-frame.jitter.xy*float2(2,-2);
            float3 right=float3(frame.vp.x.x,frame.vp.y.x,frame.vp.z.x);
            float3 up=float3(frame.vp.x.y,frame.vp.y.y,frame.vp.z.y);
            origin=right*(xy.x/dot(right,right))+up*(xy.y/dot(up,up));
            eye=frame.eyeTime.xyz;
            w=-v;
            r=w;
            den=1.;
            receiver=origin+r*z;
        }
#ifdef SAMPLE_CUTOUTS
        bool usePlane=true;
#else
        bool usePlane=frame.reserved[3].z>0.;
#endif
        // The rasterized depth can be biased by snapped edge positions.
        // Anchor an eye ray in the original triangle plane instead. Near
        // parallel, degenerate or behind-eye hits retain interpolated depth.
        float incidence=dot(facePlane,r);
        if(usePlane && abs(den)>1.e-12 && incidence*incidence>1.e-8*dot(facePlane,facePlane)*dot(r,r)) {
            float t=dot(facePlane,(i.position-eye)-origin)/incidence;
            if(t*den>0.) receiver=origin+r*t;
        }
#ifdef SHADOW_PAGES
#if defined(PHOTOMETRIC) && !defined(BARE_CAMERA)
        lampContacts(i.clip.xyz,depthSteep,unit(i.normal)*(front?1:-1));
#endif
#ifndef SAMPLE_CUTOUTS
        // Uniform for the whole draw. Keep the unshadowed spot loop free
        // of per-light page lookups, retaining sun and built-in point pages.
        [branch] if(holds(PART_SPOTS) && frame.reserved[0].x>1.)
            extra=localLights(s,a,v,i.position,receiver,eye,cameraPixel,axialDepth,dot(w,receiver),plane,true,contact);
        else
#endif
            extra=localLights(s,a,v,i.position,receiver,eye,cameraPixel,axialDepth,dot(w,receiver),plane,false,contact);
#else
        extra=localLights(s,a,v,i.position,receiver,eye,cameraPixel,axialDepth,dot(w,receiver),
                          unit(i.normal)*(front?1:-1),false,contact);
#endif
    }
    float3 exposedBounce=0;
    if(a.detail.w==0&&!meter) {
#else
    if(a.detail.w==0) {
#endif
#ifdef RAY
        float3 plane=unit(i.normal)*(front?1:-1);
        float3 p=i.position+plane*max(frame.filterData.z,.0001);
        float2 seed=sequence(cameraPixel);
        float3 sun=sampleDirection(frame.direction.xyz,seed,frame.filterData.w/frame.filterData.x);
        direct*=visibility(p,sun,2*frame.filterData.y);
        if(any(local>0)) local*=visibility(p,unit(d),length(d));
        if(frame.bounce.x>0&&frame.bounce.y>0)
            diffuse+=frame.bounce.x*indirectRay(p,s.n,seed);
        if(frame.bounce.z>0)
            glossy=frame.bounce.z*reflectedRay(p,s,v,seed);
#else
#ifdef LOBES
#ifndef SHADOW_PAGES
        float3 plane=unit(s.lobe.hair>0 ? facePlane : i.normal*(front?1:-1));
#endif
        [branch] if(s.lobe.hair>0) {
            direct=key*hairLight(s.lobe,s.rough,s.n,v,frame.direction.xyz,hairSun(s.lobe,i.position,s.n,plane));
#ifdef ATMOSPHERE
            direct*=beam;
#endif
            [branch] if(holds(PART_RARE) && any(frame.pointIntensity.rgb>0)) {
                float3 toward=unit(d);
#if defined(SHADOW_PAGES) && !defined(BARE_CAMERA)
                float deep=hairPages(PAGE_POINT,i.position,plane,toward,hairGuess(s.lobe,s.n,toward))/s.lobe.hair;
#else
                float deep=hairGuess(s.lobe,s.n,toward)/s.lobe.hair;
#endif
                local=frame.pointIntensity.rgb*hairLight(s.lobe,s.rough,s.n,v,toward,deep)/max(.001,dot(d,d));
            }
        } else {
        // What the map and the picture both see darkens once.
        float open=sunRays(i.clip.xyz,depthSteep,facePlane,unit(i.normal)*(front?1:-1));
        [branch] if(open<0. || frame.rays.z>0.)
            open=min(lobeSun(s,a.detail.z,i.position,i.normal,plane,front,false),open<0.?sunContact(i.clip.xyz,depthSteep):open);
        direct*=open;
        irisEntry=directEntry;
        [branch] if(any(directBack>0)) directBack*=lobeSun(s,a.detail.z,i.position,i.normal,plane,front,true);
#ifdef SCATTER
        directLit*=open;
#endif
#if defined(SHADOW_PAGES) && !defined(BARE_CAMERA)
        if(any(local>0)) {
            float3 at=i.position, facing=plane;
            scatterReceiver(s.lobe,unit(d),at,facing);
            float shown=pageVisibility(PAGE_POINT,at,facing,unit(d));
            local*=shown;
#ifdef SCATTER
            localLit*=shown;
#endif
        }
        [branch] if(any(localBack>0)) {
            float3 at=i.position, facing=plane;
            irisEntry=localEntry;
            scatterFar(s.lobe,unit(d),at,facing);
            localBack*=pageVisibility(PAGE_POINT,at,facing,unit(frame.pointPosition.xyz-at));
        }
#endif
        }
#else
        float open=1.;
#ifdef PHOTOMETRIC
        float traced=sunRays(i.clip.xyz,depthSteep,facePlane,unit(i.normal)*(front?1:-1));
        open=traced;
        [branch] if(traced<0. || frame.rays.z>0.) {
#endif
#ifdef SHADOW_PAGES
#ifdef CENTER_PAGES
        if(!holds(PART_RARE) || shadowTable[4]!=0u)
            open=holds(PART_SUN_PAGES)?pageVisibility(PAGE_SUN,i.position,plane,frame.direction.xyz)
                                      :fittedSun(i.position,plane,frame.direction.xyz);
        else
#else
        uint sun=shadowTable[4];
        if(!holds(PART_RARE) || sun!=0u) {
            // At a partially covered pixel, centre interpolation can land
            // outside the receiver and across an unrequested page boundary.
            float3 hit=shadowTable[sun+3u]!=0u?i.sunReceiver:i.position;
            open=holds(PART_SUN_PAGES)?pageVisibility(PAGE_SUN,hit,plane,frame.direction.xyz)
                                      :fittedSun(hit,plane,frame.direction.xyz);
        } else
#endif
            open=surfaceSun(s,a.detail.z,i.position,i.normal,front);
#else
        open=surfaceSun(s,a.detail.z,i.position,i.normal,front);
#endif
#ifdef PHOTOMETRIC
        // What the map and the picture, or rays, both see darkens once.
        open=min(open,traced<0.?sunContact(i.clip.xyz,depthSteep):traced);
        }
#endif
#if defined(SHADOW_PAGES) && !defined(BARE_CAMERA)
        if(any(local>0)) local*=pageVisibility(PAGE_POINT,i.position,plane,unit(d));
#endif
        direct*=open;
#endif
#ifdef PHOTOMETRIC
#ifdef INDIRECT_SURFACES
        diffuse+=frame.bounce.x*patchLight(i.position,matteNormal(s));
#else
#ifdef MATERIAL_PATCHES
        [branch] if(frame.bounce.w<0.)
            diffuse+=frame.bounce.x*patchLight(i.position,matteNormal(s));
        else {
#elif defined(DIFFUSE_GRID)
        [branch] if(useField) diffuse+=frame.bounce.x*field.bounce*s.ao;
        else [branch] if(frame.bounce.w<0.)
            diffuse+=frame.bounce.x*diffuseGrid(i.id,i.position,matteNormal(s));
        else {
#endif
        // Flux already carries this frame's exposure from the light pass.
        [branch] if(holds(PART_BOUNCE))
            exposedBounce=frame.bounce.x*indirectLight(i.position,matteNormal(s))*s.base.rgb*(1-s.metal);
#ifdef LOBES
        exposedBounce*=lobeDiffuseWeight(s.lobe,max(dot(s.n,v),.001));
#endif
#if defined(DIFFUSE_GRID) || defined(MATERIAL_PATCHES)
        }
#endif
#endif
#else
        diffuse+=frame.bounce.x*indirectLight(i.position,s.n);
#endif
#endif
    }
#ifdef BAKED_LIGHT
    float3 bakedGlow=0;
    [branch] if(a.detail.w==0 && !meter) {
        bakedGlow=baked.bounce*s.baked*s.ao;
        diffuse+=bakedGlow;
    }
#endif
#ifdef PHOTOMETRIC
    // Ambient, bounce, environment and probe light only. Direct and emitted light stay.
    float3 occluded=1.;
    bool split=false; // Already applied, lamps apart from the rest.
    float lampless=0.;
    [branch] if(nearBody) occluded=shadeSky(i.position,unit(i.normal)*(front?1:-1));
    float3 bodySky=occluded,screenOpen=1.;
#ifdef OCCLUSION_APPLY
    // The screen and the capsules can find the same contact. It darkens once.
#ifdef BEHIND
    #define OWN_SHADE false // It draws after the copy of the solid scene, and the shade is that of what is behind it.
#elif defined(LOBES)
    // Glass writes no depth, so the shade at its pixels belongs to what is behind it.
    #define OWN_SHADE (s.lobe.transmission<=0)
#else
    #define OWN_SHADE true
#endif
    [branch] if(holds(PART_EFFECTS) && frame.occlusion.x>0. && OWN_SHADE)
    {
        // 8 and more: this frame's light points hold it. occlusion.zw say where they are.
        bool atPoints=frame.occlusion.x>=8.,relit=frame.occlusion.x>=4. && !atPoints;
        float3 scale;
        [branch] if(atPoints) {
            uint size=uint(frame.occlusion.w);
            float open=pointOpen(pointView,uint(frame.occlusion.z),int2(int(size%8192u),int(size/8192u)));
            scale=lerp(float3(1,1,1),occlusionBounce(open,saturate(s.base.rgb)),frame.occlusion.x-8.);
        } else scale=occlusionScale(i.previous,parallel,occlusionSlope,s.base.rgb,i.position);
#ifdef DIFFUSE_GRID
        [branch] if(relit && useField) {
            // The ratio says how bright the light is. What a shadow takes away first has the colour
            // of the lamps, then the rest fades as a whole.
            float3 grey=float3(.2126,.7152,.0722);
            float whole=dot(diffuse,grey),kept=scale.x*whole;
            float lamps=clamp(frame.bounce.x*s.ao*(dot(field.bounce,grey)-field.rest),0.,whole);
            float3 lamp=field.lamp/max(dot(field.lamp,grey),1.e-9);
            float rest=whole-lamps;
            if(lamps>0.) diffuse=max(0.,kept>=rest?diffuse+lamp*(kept-whole):(diffuse-lamp*lamps)*(kept/max(rest,1.e-9)));
            else diffuse*=scale;
            field.bounce*=scale;
            lampless=min(kept,rest);
            occluded*=min(scale,1.);
            split=true;
        } else
#endif
        {
            screenOpen=scale;
            occluded=relit?occluded*scale:min(occluded,scale);
        }
    }
#endif
#if defined(DIFFUSE_GRID) && defined(FIELD_SPLIT)
    [branch] if(nearBody && useField) {
        // A body hides an emitter from one side only. The rest of the light takes the shade from
        // all around. BodySky is without the screen's share where that is in the light already.
        float3 grey=float3(.2126,.7152,.0722),screen=split?float3(1.):screenOpen,body=split?bodySky:occluded;
        float whole=dot(diffuse,grey);
        if(!split) lampless=whole-frame.bounce.x*s.ao*(dot(field.bounce,grey)-field.rest);
        float3 lamp=min(diffuse,field.lamp*(clamp(whole-lampless,0.,whole)/max(dot(field.lamp,grey),1.e-9)));
        float panels=field.panels;
        [branch] if(panels<0.) panels=shadePanels(uint(-frame.bounce.w),i.position,unit(i.normal)*(front?1:-1));
        float3 lit=(diffuse-lamp)*body+lamp*min(screen,panels);
        field.bounce*=dot(lit,grey)/max(whole,1.e-9);
        diffuse=lit;
#ifdef BAKED_LIGHT
        if(!split) bakedGlow*=occluded;
#endif
        split=true;
    }
#endif
    [branch] if(!split && any(occluded!=1.)) {
        diffuse*=occluded;
#ifdef BAKED_LIGHT
        bakedGlow*=occluded;
#endif
        exposedBounce*=occluded;
    }
#ifdef DIFFUSE_GRID
    [branch] if(useField) {
        field.bounce*=frame.bounce.x*s.ao*(split?float3(1.):occluded);
        occluded*=field.sky;
        nearBody=true;
    }
#endif
#endif
#ifdef LOBES
    float lobeView=max(dot(s.n,v),.001);
    float3 light=a.emissive.rgb+direct+directBack+local+localBack+glossy+diffuse*(s.base.rgb*(1-s.metal)*lobeDiffuseWeight(s.lobe,lobeView)
                                                             +lobeSheenAmbient(s.lobe,lobeView));
#ifdef SCATTER
    lit=directLit+localLit+scatterLamps+diffuse*((1-s.metal)*lobeDiffuseWeight(s.lobe,lobeView));
#endif
#else
    float3 light=a.emissive.rgb+direct+local+glossy+diffuse*s.base.rgb*(1-s.metal);
#endif
#ifdef PHOTOMETRIC
#ifdef JOINT_FILTER
    if(useGrid) light+=fill;
    else {
#endif
#ifdef REFLECT
    // The previous frame along the mirror direction replaces the environment's base specular
    // lobe by its confidence, or adds to the analytic lobe without an environment.
    float4 traced=0;
    [branch] if(holds(PART_REFLECT) && frame.occlusion.y>=2. && a.detail.w==0 && !meter && reflects(a)) {
#ifdef LOBES
        if(lobeLow(a.normal.w.z)>0.) {
            // The pane and the opaque capture have different correspondences.
            // Under reconstruction keep the transmitted capture (including
            // planar light) but retain the probe/sky specular on the pane.
            if(frame.finishBloom.w<4.) {
                int2 q;
                traced=glassReflection(i.position,mirrorNormal(s),v,axialDepth,mirrorRough(s),cameraPixel,q);
                traceGlass=mirrorRough(s)<lobeHigh(frame.clear.w) && lobeLow(frame.clear.w)>0. && !parallelProjection();
                // The held draw binds opaque motion in place of reflection radiance.
                // Blended draws invalidate motion regardless of these outputs.
                if(traced.a>0.) opaqueMotion=reflectionImage.Load(int3(q,0));
            }
        } else
#endif
        {
            traced=reflectionImage.Load(int3(int2(cameraPixel),0));
            traced.a=reflectConfidence(traced.a,s,currentReflection);
        }
    }
    [branch] if(traced.a>0) {
        [branch] if(frame.reserved[0].w>0) reflectSpecular=float4(traced.rgb/frame.reserved[0].w,traced.a);
        else {
            float3 f0=lerp(float3(.04),saturate(s.base.rgb),s.metal);
            float3 n=mirrorNormal(s), w=unit(v+n*max(0.,.001-dot(v,n)));
            float share=1.;
#ifdef LOBES
            if(s.lobe.coatMirror) { f0=.04; share=saturate(a.detail.z); }
#endif
            light+=traced.a*traced.rgb*reflectWeight(f0,max(.072,mirrorRough(s)),saturate(dot(n,w)))*s.ao*share;
        }
    }
#endif
#ifdef BAKED_LIGHT
    {
        // The bounce also shines on metal and gloss. It arrives from all sides, so weigh it like
        // a uniform surrounding and let a reflection found on the screen replace it.
        float3 f0=lerp(float3(.04),saturate(s.base.rgb),s.metal);
        float3 n=s.n, w=unit(v+n*max(0.,.001-dot(v,n)));
        float3 glow=bakedGlow*reflectWeight(f0,max(.072,s.rough),saturate(dot(n,w)));
#ifdef LOBES
        if(s.lobe.hair>0) glow=0; // hairEven has all of it.
#endif
        // Only the open share of the distant light arrives. The occlusion above darkens it too.
        float3 open=baked.sky*occluded;
#ifdef REFLECT
        glow*=1.-saturate(traced.a);
        if(traced.a>0.) {
            reflectedVisibility=open;
            open=1.;
        }
#endif
        light+=glow;
        [branch] if(frame.reserved[0].w>0 && a.detail.w==0 && !meter)
        {
            light+=frame.reserved[0].w*environmentLight(irradianceAtlas,wrap,s,a,v,i.position)*open;
#ifdef SCATTER
            lit+=frame.reserved[0].w*scatterLit*open;
#endif
        }
    }
#else
#ifdef REFLECT
    if(traced.a>0.) reflectedVisibility=occluded;
    #define APPLY_OCCLUSION (traced.a==0.)
#else
    #define APPLY_OCCLUSION true
#endif
#ifdef OCCLUSION_APPLY
    #define ANY_OCCLUSION (nearBody || (holds(PART_EFFECTS) && frame.occlusion.x>0.))
#else
    #define ANY_OCCLUSION nearBody
#endif
#ifdef DIFFUSE_GRID
    // The bounce also shines on metal and gloss, like a uniform surrounding.
    [branch] if(useField) {
        float3 f0=lerp(float3(.04),saturate(s.base.rgb),s.metal);
        float3 n=s.n, w=unit(v+n*max(0.,.001-dot(v,n)));
        float3 glow=field.bounce*reflectWeight(f0,max(.072,s.rough),saturate(dot(n,w)));
#ifdef LOBES
        if(s.lobe.hair>0) glow=0; // hairEven has all of it.
#endif
#ifdef REFLECT
        glow*=1.-saturate(traced.a);
#endif
        light+=glow;
    }
#endif
    [branch] if(frame.reserved[0].w>0 && a.detail.w==0 && !meter && ANY_OCCLUSION && APPLY_OCCLUSION)
    {
        light+=frame.reserved[0].w*environmentLight(irradianceAtlas,wrap,s,a,v,i.position)*occluded;
#ifdef SCATTER
        lit+=frame.reserved[0].w*scatterLit*occluded;
#endif
    } else
    [branch] if(frame.reserved[0].w>0 && a.detail.w==0 && !meter) {
        light+=frame.reserved[0].w*environmentLight(irradianceAtlas,wrap,s,a,v,i.position);
#ifdef SCATTER
        lit+=frame.reserved[0].w*scatterLit;
#endif
    }
#endif
#ifdef JOINT_FILTER
    }
#endif
    light+=extra;
#endif
    if(a.detail.w>0) light=s.base.rgb+a.emissive.rgb;
#ifdef PHOTOMETRIC
#ifdef ATMOSPHERE
    // The bounce texture is pre-exposed. Apply path extinction to it
    // without dividing by the gain, which can be close to zero.
    float3 delta=i.position-frame.eyeTime.xyz;
    float distance=length(delta);
    light=light*frame.reserved[1].x+exposedBounce;
    if(distance>.000001) {
        AirResponse air=airTrace(atmosphereAtlas,wrap,airModel(atmosphereAtlas),
                                 delta/distance,distance*.001,0.,false);
        light=air.transmittance*light+air.radiance*frame.reserved[1].x;
    }
#else
    light=light*frame.reserved[1].x+exposedBounce;
#ifdef SCATTER
    lit=lit*frame.reserved[1].x+exposedBounce/max(s.base.rgb,1e-3);
#endif
#ifdef MATERIAL
#ifdef LOBES
    // What glass lets through belongs to `lit`. The fog in front of it comes later, for both.
    [branch] if(s.lobe.transmission>0 && a.detail.w==0 && !meter && frame.occlusion.y!=-2.) {
#ifdef OPEN_AIR
        AirPath before=airBefore(cameraPixel,axialDepth,parallel ? max(0.,axialDepth) : length(i.position-frame.eyeTime.xyz));
        float gain=frame.reserved[1].w;
        light+=lobeTransmission(s.lobe,a,s.base.rgb,s.rough,s.metal,s.n,v,i.position,cameraPixel,axialDepth,
                                before.light*gain)/max(before.left*gain,1e-8);
#else
        float4 before=fogBefore(cameraPixel,axialDepth,parallel ? max(0.,axialDepth) : length(i.position-frame.eyeTime.xyz));
        float gain=frame.reserved[1].w;
        light+=lobeTransmission(s.lobe,a,s.base.rgb,s.rough,s.metal,s.n,v,i.position,cameraPixel,axialDepth,
                                before.rgb*gain)/max(before.a*gain,1e-8);
#endif
    }
#endif
    float3 hosted=materialColor(hostInput(a,i.position,i.normal,i.uv,tint,front),hostView(s,a),v,light);
    [branch] if(holds(PART_LAYERS) && showingFaults()) faulty=faulty || faultyLight(hosted);
    light=max(hosted,0.);
#endif
    [branch] if(holds(PART_EFFECTS) && frame.fog.w>0 && !meter) {
        float path=parallel ? max(0.,axialDepth) : length(i.position-frame.eyeTime.xyz);
        light=lerp(frame.fog.rgb*frame.reserved[1].x,light,exp(-frame.fog.w*path));
#ifdef SCATTER
        lit*=exp(-frame.fog.w*path);
#endif
    }
#endif
#ifdef OPEN_AIR
    // The air in front of this surface, transparent or not: blending keeps the order right.
    AirPath air;
    air.light=0;
    air.left=1.;
#ifdef REFLECT
    [branch] if(holds(PART_EFFECTS) && !meter && frame.occlusion.y!=-2. && airOn()) {
#else
    [branch] if(holds(PART_EFFECTS) && !meter && airOn()) {
#endif
        air=airPath(cameraPixel,axialDepth);
        light=light*air.left+air.light;
#ifdef SCATTER
        lit*=air.left;
#endif
    }
#elif defined(VOLUME_FOG)
    // The fog in front of this surface, transparent or not: blending keeps the order right.
    float4 volume=float4(0,0,0,1);
#ifdef REFLECT
    [branch] if(holds(PART_EFFECTS) && !meter && frame.occlusion.y!=-2. && fogOn()) {
#else
    [branch] if(holds(PART_EFFECTS) && !meter && fogOn()) {
#endif
        volume=fogIntegrated(cameraPixel,axialDepth);
        light=light*volume.a+volume.rgb;
#ifdef SCATTER
        lit*=volume.a;
#endif
    }
#endif
    if(meter) {
        // Encode the requested lux channel in two linear half lanes. Dim
        // values retain their mantissa and sunlight keeps its old range.
        // Alpha blending and MSAA can mix both scales before the resolve.
        float3 sunLux=key*saturate(dot(s.n,frame.direction.xyz));
#ifdef ATMOSPHERE
        sunLux*=beam;
#endif
        float3 pointLux=frame.pointIntensity.rgb*saturate(dot(s.n,unit(d)))/max(.001,dot(d,d));
        float lux=(sunLux+pointLux+extra)[uint(frame.reserved[1].y)];
        light=lux<1 ? float3(lux*32768.,0,0) : float3(0,lux*(1./256.),0);
    }
#endif
#ifdef PHOTOMETRIC
    light*=frame.reserved[1].w;
#ifdef SCATTER
    lit*=frame.reserved[1].w;
#endif
#endif
    // Keep texture sampling in uniform flow on WebGPU. A fragment-local
    // return or discard before readSurface invalidates implicit derivatives.
#ifdef PHOTOMETRIC
#ifdef REFLECT
    [branch] if(emitterPass && a.detail.w==2. && frame.occlusion.y>=0.) {
#else
    [branch] if(emitterPass && a.detail.w==2.) {
#endif
        float alpha=a.base.a*emitterWeight(cameraPixel-a.detail.xy,a.detail.z);
        if(alpha<=0.) discard;
        Result source;
        float3 exposed=a.emissive.rgb*frame.reserved[1].x*frame.reserved[1].w;
#ifdef OPEN_AIR
        exposed=exposed*air.left+air.light*frame.reserved[1].w;
#elif defined(VOLUME_FOG)
        exposed=exposed*volume.a+volume.rgb*frame.reserved[1].w;
#endif
        source.hdr=float4(frame.reserved[0].y==1?float3(0):min(exposed,65000.),alpha);
        source.motion=float4(0);
#ifdef SCATTER
        source.lit=source.pigment=0;
#endif
        return source;
    }
#endif
#ifdef PHOTOMETRIC
    [branch] if(holds(PART_LAYERS) && showingFaults())
        light=faulty || faultyLight(light) ? float3(16,0,16) : float3(.25*dot(light,float3(.2126,.7152,.0722)));
#endif
    Result o;
    o.hdr=float4(min(light,65000),s.base.a);
#ifdef SCATTER
    o.lit=float4(min(lit,65000),a.detail.w>0 || meter ? 0 : s.lobe.scatter);
    o.pigment=float4(sqrt(saturate(s.base.rgb)),s.lobe.profile/255.);
#endif
#ifdef REFLECT
    if(holds(PART_REFLECT) && frame.occlusion.y==-2.) o.hdr.a=clamp(axialDepth,1e-4,65000.);
#endif
#if defined(LOBES) && !defined(MATERIAL)
    // Add the copied opaque scene through the surface. It is exposed and fogged already, so
    // the fog in front of this surface, which `light` holds, is taken out of it.
    [branch] if(s.lobe.transmission>0 && a.detail.w==0 && !meter && frame.occlusion.y!=-2.) {
        float3 front=0;
#ifndef ATMOSPHERE
        [branch] if(frame.fog.w>0) { // Lighting::fogDensity, as above, exposed.
            float path=parallel ? max(0.,axialDepth) : length(i.position-frame.eyeTime.xyz);
            front=frame.fog.rgb*frame.reserved[1].x*frame.reserved[1].w*(1-exp(-frame.fog.w*path));
        }
#endif
#ifdef OPEN_AIR
        front+=air.light*frame.reserved[1].w;
#elif defined(VOLUME_FOG)
        front+=volume.rgb*frame.reserved[1].w;
#endif
        o.hdr.rgb=min(o.hdr.rgb+lobeTransmission(s.lobe,a,s.base.rgb,s.rough,s.metal,s.n,v,i.position,cameraPixel,
                                                       axialDepth,front),65000);
    }
#endif
    // The resolved history lives at pixel centers, independent of the sampling jitter.
    float previousW=parallel?1.:i.previous.w;
#ifdef DIFFERENTIAL_MOTION
    // For current NDC q, previous NDC minus q is (deltaXY - q*deltaW)/previousW.
    // Avoid reusing a surface at or behind the previous eye plane.
    float2 centreNdc=(cameraPixel-.5*frame.screen.xy)*float2(2.,-2.)*frame.screen.zw;
    float2 displacement=(i.previous.xy-centreNdc*i.previous.z)/max(1e-6,previousW);
    float2 motion=displacement*float2(.5,-.5)+frame.jitter.zw;
    o.motion=i.previous.w>=1e-6 ? float4(motion,i.previous.w,i.viewDepth) : float4(0,0,0,i.viewDepth);
#else
    float2 motion=projectUV(float4(i.previous.xyz,previousW))-cameraPixel*frame.screen.zw+frame.jitter.zw;
    o.motion=float4(motion,i.previous.w,i.viewDepth);
#endif
    [branch] if(parallel) {
        // Zero in the half-precision coverage lane means background. Keep
        // covered edge samples and reject history outside its usable range.
        o.motion.w=clamp(axialDepth,6.103515625e-5,65504.);
        if(o.motion.w!=axialDepth || !(i.previous.w>0 && i.previous.w<=65504.)) o.motion.z=0;
    }
#ifdef REFLECT
#ifdef LOBES
    // A missed screen ray must drop the old reflected hit, even on a
    // stationary pane. On a hit validate depth and motion at the source.
    if(traceGlass) {
        if(opaqueMotion.z>0. && opaqueMotion.w>0.) o.motion=opaqueMotion;
        else o.motion.xyz=float3(0.,0.,-1.);
    }
#endif
    // Reserve -2 for a current planar answer, including when a vertex
    // has just crossed the previous eye plane.
    if(currentReflection) {
        bool carried=false;
#ifndef BEHIND
        [branch] if(holds(PART_REFLECT) && frame.occlusion.y>=6. && mirrorRough(s)<.2 && !transmitting(s)) {
            float2 full=frame.screen.xy;
            float2 output=frame.finishBloom.w>=4. ? frame.reserved[2].zw : full;
            float2 crop=min(full,output-floor(.25*output));
            float2 source=float2(full.x-cameraPixel.x,cameraPixel.y)-floor(.5*(full-crop));
            if(all(source>=0.) && all(source<crop)) {
                float4 velocity=reflectedMotion.Load(int3(int2(source),0));
                if(velocity.w<0. && o.motion.z>0.) {
                    // Follow the moving image but leave the receiver's
                    // physical depth available to the next screen trace.
                    o.motion.xy=velocity.xy*float2(-1,1);
                    carried=true;
                }
            }
        }
#endif
        if(!carried) o.motion.xyz=float3(0.,0.,-2.);
    } else if(holds(PART_REFLECT) && frame.occlusion.y>=2.) o.motion.z=max(o.motion.z,-1.);
#endif
    // Negative previous depth rejects on this frame and seeds a fresh opaque
    // surface for the next. Blending clears xyz to zero and never seeds one.
    if(holds(PART_DETAIL) && frame.finishBloom.w>=4. && !(o.motion.z>0. && o.motion.z<=65504.)
#ifdef REFLECT
       && !currentReflection
#endif
    )
        o.motion.xyz=float3(0.,0.,-1.);
#ifdef REFLECT
    // Virtual colour already carries its own positive axial depth. In the
    // separate velocity attachment a negative W identifies a moving solid.
    // Zero previous depth bypasses the mirror history for this sample only.
    // Read the two matrices here. Taken from `a` they would hold 32 registers through all the lighting.
    if(holds(PART_REFLECT) && frame.occlusion.y==-2. && frame.occlusion.z>0. && o.motion.z>0. &&
       (any(instances[i.id].world.w!=instances[i.id].previous.w) ||
        any(instances[i.id].world.x!=instances[i.id].previous.x) ||
        any(instances[i.id].world.y!=instances[i.id].previous.y) ||
        any(instances[i.id].world.z!=instances[i.id].previous.z))) {
        o.motion.xy*=frame.occlusion.zw;
        o.motion.z=0.;
        o.motion.w=-o.motion.w;
    }
#endif
#ifdef SURFACE_SAMPLES
    // A crossing shares the same two horizontal bands for every strip.
    // The two attachment alphas accumulate their own covered area. Give
    // both a small share of the other half so either can carry colour.
    [branch] if(widened && frame.finishBloom.w>=4. && frame.reserved[3].w==-1.) {
        float2 area=stripArea(i.coveredTint.xy,float2(acrossX.x,acrossY.x))*
                    stripArea(i.coveredTint.zw,float2(acrossX.y,acrossY.y));
        if(area.x+area.y<1.e-5) discard;
        area=lerp(area,area.yx,1./128.);
        o.hdr.a=area.x;
        o.motion.zw=float2(o.motion.w,area.y);
    } else if(widened && frame.finishBloom.w>=4. && frame.reserved[3].w==-2.) {
        // With continuously varying light both bands carry the regular
        // one-pixel support. Keep the same attachment layout.
        o.motion.zw=float2(o.motion.w,o.hdr.a);
    }
    // The main opaque draw is also the input pass for the temporal resolve.
    // Store a positive normal half in the otherwise unused coverage lane.
    // The provoking vertex works on both APIs, including indexed WebGPU.
    if(holds(PART_DETAIL) && frame.finishBloom.w>=28. && frame.occlusion.y>=0. && o.motion.w>0. && i.leadingVertex!=0xffffffffu) {
        uint key=(i.id*2654435761u)^(i.leadingVertex*2246822519u);
        key^=key>>16u;
        o.hdr.a=f16tof32(1024u+key%30720u);
    }
#endif
    return o;
}
