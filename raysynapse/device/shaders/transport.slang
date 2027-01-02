#define TRANSPORT 1
#if defined(UPSCALE_BLEND) && defined(SCATTER)
#error "Scattering camera outputs do not carry blended masks"
#endif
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
// Group the stock sun quadrature on the native cascaded grid camera.
#if defined(DIFFUSE_GRID) && defined(CENTER_PAGES) && !defined(LOBES) && !defined(SCATTER) && !defined(SAMPLE_CUTOUTS) && !defined(ATMOSPHERE) && !defined(RAY) && !defined(WEB) && !defined(MATERIAL) && !defined(JOINT_FILTER)
#define SUN_ROWS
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

// Keep recipe gates and host definitions visible across the camera stages.
// Borrow aggregates in the inlined helpers to avoid copying varyings and
// changing emitted code. Sample derivatives before any conditional discard.
#include "transport-light.slang"
#include "transport-visibility.slang"
#ifdef OCCLUSION
#include "transport-occlusion.slang"
#endif
#ifdef JOINT_FILTER
#include "joint.slang"
#endif

#include "transport-air.slang"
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

#include "transport-geometry.slang"
#include "transport-surface.slang"
#include "transport-output.slang"
#include "transport-lighting.slang"

// Depth and stencil go before this program where the depth of alpha tested draws is already there.
// Then only the front surface is shaded and the discard below cuts nothing new. It stays, because the
// derivatives at the edge of a triangle depend on it. EARLY_DEPTH marks a host surface shader without
// a discard of its own. See raysynapse_stage_material.
#if defined(EARLY_DEPTH) || (defined(CENTER_PAGES) && !defined(WEB) && !defined(MATERIAL) && !defined(LOBES) && !defined(SAMPLE_CUTOUTS))
[earlydepthstencil]
#endif
Result psScene(Varying i,bool front:SV_IsFrontFace
#ifdef SUN_AT_SAMPLES
               ,uint covered:SV_Coverage
#endif
#ifdef SAMPLE_CUTOUTS
               ,uint sampleID:SV_SampleIndex
#endif
) {
#ifdef SAMPLE_CUTOUTS
    float2 cameraPixel=floor(i.clip.xy)+.5; // Vulkan gives a program that runs per sample the place of the sample.
#else
    float2 cameraPixel=i.clip.xy;
#endif
#ifdef PHOTOMETRIC
    bool faulty=false; // See showingFaults.
#endif
#ifdef SURFACE_SAMPLES
#ifdef RAYSYNAPSE_GRID_FRONT
    // The widened vertex program uses its own pipeline. Keep its coverage
    // gradients out of the ordinary front pass.
    bool widened=false;
    float2 acrossX=0.,acrossY=0.;
#else
    float2 acrossX=ddx(i.coveredTint.xz),acrossY=ddy(i.coveredTint.xz);
    // Convert back to camera coordinates for lighting, fog and velocity.
    bool widened=holds(PART_RARE) && i.leadingVertex==0xffffffffu;
#endif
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
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
    float2 occlusionGrad=float2(ddx(i.previous.w),ddy(i.previous.w));
    float occlusionSlope=abs(occlusionGrad.x)+abs(occlusionGrad.y);
#else
    float occlusionSlope=fwidth(i.previous.w);
#endif
#endif
#if defined(PHOTOMETRIC) && !defined(RAY)
    float depthSteep=fwidth(i.clip.z);
#endif
    Instance a=instances[i.id];
#if defined(MATERIAL) && defined(LOBES)
    hostLobes(a);
#endif
#ifdef RAYSYNAPSE_GRID_FRONT
    // Selected only for stock opaque draws with no coat, grain or local lights.
    a.detail.xyz=0.;
#elif defined(WEB)
    if(!holds(PART_COATS)) a.detail.xyz=0.;
#endif
    // Estimate the triangle plane while derivatives are still uniform.
    float3 facePlane=cross(ddx(i.position),ddy(i.position));
#if defined(OPEN_AIR) && !defined(OWN_WEATHER)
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
#ifdef RAYSYNAPSE_EXPERIMENTAL_VULKAN
    // Varying already supplies UV, tint and depth at the active sample.
    // Adding the raster offset again would double the cutout's footprint.
    float2 offset=float2(0.);
#else
    float2 offset=sampleOffset(sampleID);
#endif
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
    // The passes for reflections have no copy of the scene.
    behindPlace=i.position;
    behindFacing=unit(i.normal)*(front?1:-1);
    behindPixel=cameraPixel;
    behindAway=frame.occlusion.y<0. ? 0. : axialDepth;
#ifdef OPEN_AIR
    AirPath air=airOfSurface(cameraPixel,axialDepth);
    behindAir=0;
    behindLeft=1.;
    [branch] if(frame.reserved[0].y!=1. && frame.occlusion.y!=-2.) {
        AirPath airThere=airBefore(air,parallel ? max(0.,axialDepth) : length(i.position-frame.eyeTime.xyz));
        behindAir=airThere.light;
        behindLeft=airThere.left;
    }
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
    coverSurface(i.position,i.clip.xy,a,s);
// A host shader that defines OWN_WEATHER calls groundCover itself, or leaves the weather out.
#if defined(OPEN_AIR) && !defined(OWN_WEATHER)
    [branch] if(holds(PART_WEATHER) && a.detail.w==0.
#ifdef LOBES
                && s.lobe.hair<=0. && s.lobe.iris<=0.
#endif
                && weathers(a) && airHas(AIR_GROUND))
        weatherSurface(s,a,i.position,unit(i.normal)*(front?1.:-1.),footprint);
#endif
#ifdef REFLECT
    bool currentReflection=false;
#ifdef LOBES
    float4 opaqueMotion=0;
    bool traceGlass=false;
    // Capture the nearest layer drawn before the colour copy, including host normals.
    if(holds(PART_REFLECT) && frame.occlusion.y==-1. && lobeLow(a.normal.w.z)>0.) discard;
#endif
    // A blended surface too rough to reflect leaves the pixel to the surface behind it.
    if(holds(PART_REFLECT) && frame.occlusion.y==-1. && a.surface.w<0. && mirrorRough(s)>=f16tof32(asuint(frame.clear.w)>>16)) discard;
    // Carry both halves of each position coordinate to the trace. An error along
    // the receiver plane shifts the reflected edge even on a perfectly flat floor.
    // Discard after the last implicit texture gradient. The virtual eye
    // sees only the front half space, including geometry outside the main view.
    // It keeps one surface for each pixel. A blended one counts from half opacity,
    // so what stands behind smoke or a pane is not replaced by a solid sheet.
    if(holds(PART_REFLECT) && frame.occlusion.y==-2. && (dot(frame.clear,float4(i.position,1))<=0. || (a.surface.w<0. && s.base.a<.5))) discard;
#ifdef BEHIND
    if(holds(PART_REFLECT) && frame.occlusion.y==-2. && a.surface.w<0.) discard; // It would hide the surface behind it.
#endif
    [branch] if((holds(PART_SURFACE) && !holds(PART_LAYERS)) || (holds(PART_REFLECT) && frame.occlusion.y==-1.)) {
        Result surface;
        traceSurface(surface,i.position,s,a);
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
                             facePlane,front,i.uv,i.position,v,i.previous.rgb);
        // Count each surviving layer once, including a blended surface regardless
        // of opacity. The diagnostic PSO adds red and skips the depth test.
        inspection.hdr=inspectingLayers()?float4(1,0,0,0):float4(rgb,s.base.a);
        inspection.motion=float4(0);
        clearAuxiliary(inspection);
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
    [branch] if(holds(PART_AIR)) cloudLeft=airSunShare(i.position);
    key*=cloudLeft;
#endif
#if defined(SUN_ROWS) && defined(PHOTOMETRIC) && defined(RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE)
#define DEFER_GRID_SUN
    // The visibility test below selects one directional integral. Do not
    // evaluate the centre BRDF as well on lit or fully shadowed surfaces.
    float3 direct=0.;
#else
    float3 direct=key*litSurface(s,a,v,frame.direction.xyz);
#endif
#ifdef LOBES
    float3 directBack=key*scatterBack, localBack=0;
    float2 directEntry=irisEntry, localEntry=0;
#endif
#ifdef SCATTER
    // All light terms again, diffuse and without the colour of the surface.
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
#ifdef OPEN_AIR
        direct*=cloudLeft;
#endif
#ifdef REFLECT
        if(mappedHit.a>0 && frame.reserved[0].w<=0) {
            float3 f0=lerp(float3(.04),saturate(s.base.rgb),s.metal);
            float3 w=unit(v+s.n*max(0.,.001-dot(v,s.n)));
            fill+=mappedHit.a*mappedHit.rgb*reflectWeight(f0,max(.072,s.rough),saturate(dot(s.n,w)))*s.ao;
        }
#endif
    }
#elif defined(DIFFUSE_GRID) && !defined(LOBES) && !defined(SCATTER) && !defined(SAMPLE_CUTOUTS) && !defined(ATMOSPHERE) && !defined(RAY) && !defined(WEB)
    // The stock footprint uses explicit gradients and affects direct sunlight alone.
    // Wait for the shadow test. Views that bypass it keep the full footprint.
#define FILTER_VISIBLE_SUN
    float sunShare=1.;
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
#ifndef RAYSYNAPSE_GRID_FRONT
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
#endif
#ifdef SHADOW_PAGES
    pageContact=bends(a)
#ifdef LOBES
                || s.lobe.scatter>0 || any(s.lobe.sheen>0)
#endif
                ? 1. : 0.;
#endif
    float3 diffuse=frame.ambientExposure.rgb*s.ao;
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
    float blockedSky=0.;
#endif
#ifdef BAKED_LIGHT
    diffuse*=baked.sky;
#endif
#ifdef DIFFUSE_GRID
    // The probes provide the share of distant light that reaches this place, and the bounced light.
    bool useField=fieldOn();
    FieldLight field;
    bool search=cameraField(field,useField,pointView,a,i.position,s,v);
    diffuse*=field.sky;
#endif
#ifdef JOINT_FILTER
    if(useGrid) diffuse=0;
#endif
    float3 glossy=0;
#ifdef OPEN_AIR
    [branch] if(a.detail.w==0. && airFlashes()) {
        float inside=s.ao; // Rooms stay dark, as far as something knows where they are.
#ifdef BAKED_LIGHT
        inside*=saturate(3.*baked.sky);
#endif
#ifdef DIFFUSE_GRID
        inside*=saturate(3.*field.sky);
#endif
        diffuse+=airFlash(i.position,matteNormal(s),unit(i.normal)*(front?1.:-1.))*inside;
    }
#endif
#ifdef PHOTOMETRIC
    bool meter=holds(PART_RARE) && frame.reserved[0].y==1;
    bool nearBody=false;
    [branch] if(frame.direction.w>0. && a.detail.w==0 && !meter) nearBody=gatherShade(i.position);
    float3 extra=0;
#ifndef RAYSYNAPSE_GRID_FRONT
    [branch] if(frame.reserved[0].x>0) {
        float contact=receiverContact(s,a,cameraPixel,meter);
        float2 pixel=cameraPixel;
        float z=axialDepth;
#ifdef SAMPLE_CUTOUTS
        // At a cutout the directional falloff of a narrow spotlight can
        // change within one pixel. Use the same covered sample that passed
        // opacity, with reciprocal clip W already interpolated at its UV.
        pixel+=offset;
        z=parallel?position.z:1./position.w;
#endif
        // Keep the ray scratch in one scope. Moving only the parallel
        // origin into the helper changes DXC and Slang temporary order.
        float3 w,eye,receiver,origin;
        lightReceiver(pixel,z,i.position,v,parallel,facePlane,w,eye,receiver,origin);
#ifdef SHADOW_PAGES
#ifndef BARE_CAMERA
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
#endif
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
        // The shadow map and the screen trace can find the same occluder. It counts once.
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
        if(!holds(PART_RARE) || shadowTable[4]!=0u) {
            float3 at=i.position;
#ifdef SUN_AT_SAMPLES
            // Computed here and not at the top, so the path without samples holds no registers for it.
            [branch] if(frame.scene.x==4. && covered!=15u) at=coveredPosition(covered,cameraPixel,i.position,plane);
#endif
            open=holds(PART_SUN_PAGES)?pageVisibility(PAGE_SUN,at,plane,frame.direction.xyz)
                                      :fittedSun(at,plane,frame.direction.xyz);
        } else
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
        // The shadow map and the screen trace, or rays, can find the same occluder. It counts once.
        open=min(open,traced<0.?sunContact(i.clip.xyz,depthSteep):traced);
        }
#endif
#if defined(SHADOW_PAGES) && !defined(BARE_CAMERA)
        if(any(local>0)) local*=pageVisibility(PAGE_POINT,i.position,plane,unit(d));
#endif
#ifndef DEFER_GRID_SUN
        direct*=open;
#endif
#ifdef FILTER_VISIBLE_SUN
        sunShare=open;
#endif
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
#ifdef FILTER_VISIBLE_SUN
    [branch] if(sunShare!=0. && holds(PART_RARE) && frame.reserved[1].z>0 && a.surface.z>0 && any(frame.radiance.rgb>0))
    {
#ifdef SUN_ROWS
        // Without a brush or coat, discard both branches before the first sample.
        [branch] if(a.detail.z<=0. && all(a.detail.xy==0.))
            direct=key*keyFootprint(s,a,i.normal,i.tangent,i.uv,du,dv,front,v,frame.direction.xyz,true)*sunShare;
        else
#endif
            direct=key*keyFootprint(s,a,i.normal,i.tangent,i.uv,du,dv,front,v,frame.direction.xyz)*sunShare;
    }
#ifdef DEFER_GRID_SUN
    else [branch] if(sunShare!=0.)
        direct=key*litSurface(s,a,v,frame.direction.xyz)*sunShare;
#endif
#undef FILTER_VISIBLE_SUN
#endif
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
    // The screen and the capsules can find the same contact. It counts once.
    [branch] if(holds(PART_EFFECTS) && frame.occlusion.x>0. && ownsOcclusion(s))
    {
        // 8 and more: this frame's light points hold it. occlusion.zw say where they are.
        bool atPoints=frame.occlusion.x>=8.,relit=frame.occlusion.x>=4. && !atPoints;
        float3 scale;
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
        bool found=false,paired=false;
#ifdef DIFFUSE_GRID
        uint layoutTag=0u;
        if(relit) layoutTag=occlusionField[uint(frame.occlusion.z)*uint(frame.occlusion.w)+22u];
        // Only zero is an ordinary field. An unknown layout must fall back
        // to the probes instead of being decoded as scalar occlusion.
        bool savedPair=layoutTag!=0u;
        // The camera consumes the previous field. A change to per-pixel tracing
        // affects the next field, not the format of the one we are reading.
        if(layoutTag==PANEL_HISTORY && useField) {
            uint base=uint(-frame.bounce.w);
            if((lightSet[base+10u]&32u)!=0u)
                paired=occlusionField[uint(frame.occlusion.z)*uint(frame.occlusion.w)+23u]==
                       lightSet[gridShape(base,lightSet[base+12u])+30u];
        }
#endif
#endif
        [branch] if(atPoints) {
            scale=pointOcclusionScale(pointView,s);
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
        } else scale=occlusionScale(i.previous,parallel,occlusionSlope,s.base.rgb,i.position,paired,occlusionGrad,facePlane,found);
#else
        } else scale=occlusionScale(i.previous,parallel,occlusionSlope,s.base.rgb,i.position);
#endif
#ifdef DIFFUSE_GRID
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
        if(savedPair && (!paired || !found)) scale=1.;
#endif
        [branch] if(relit && useField) {
            // The ratio gives the brightness of the light. A shadow first removes light with the colour of the lamps,
            // then the rest as a whole.
            float3 grey=float3(.2126,.7152,.0722);
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
            float whole=dot(diffuse,grey),amount=frame.occlusion.x-4.;
            uint source=uint(-frame.bounce.w);
            [branch] if(paired && found) {
                float3 old=field.bounce;
                float3 panel=panelReturn(source,i.position,matteNormal(s));
                float3 hue=gridRGB(gridShape(source,lightSet[source+12u])+20u);
                float lamp=max(0.,dot(grey,old)-field.rest);
                float3 residual=max(0.,old-hue*(lamp/max(1.e-8,dot(grey,hue))));
                // While history fills, limit bright outliers to the cache estimate.
                // Never lift a fresh contact shadow to the brightness of a distant probe.
                scale.y=lerp(min(field.rest,scale.y),scale.y,scale.z);
                float energy=dot(residual,grey);
                residual=energy>1.e-7?residual*(scale.y/energy):float3(scale.y);
                float3 measured=panel*saturate(scale.x);
                field.bounce=lerp(old,residual+measured,amount);
                float gain=frame.bounce.x*s.ao;
                diffuse=max(0.,diffuse+gain*(field.bounce-old));
                lampless=max(0.,dot(diffuse,grey)-gain*lerp(lamp,dot(measured,grey),amount));
                field.lamp=hue;
                occluded*=saturate(dot(diffuse,grey)/max(whole,1.e-9));
                split=true;
            } else {
            float kept=scale.x*whole;
#else
            float whole=dot(diffuse,grey),kept=scale.x*whole;
#endif
            float lamps=clamp(frame.bounce.x*s.ao*(dot(field.bounce,grey)-field.rest),0.,whole);
            float3 lamp=field.lamp/max(dot(field.lamp,grey),1.e-9);
            float rest=whole-lamps;
            if(lamps>0.) diffuse=max(0.,kept>=rest?diffuse+lamp*(kept-whole):(diffuse-lamp*lamps)*(kept/max(rest,1.e-9)));
            else diffuse*=scale;
            field.bounce*=scale;
            lampless=min(kept,rest);
            occluded*=min(scale,1.);
            split=true;
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
            }
#endif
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
        // A body hides an emitter from one side only. The rest of the light uses the occlusion from all directions.
        // BodySky excludes the share of the screen where the light already contains it.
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
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
        // This estimate covers diffuse ambient only. Keep the scene colour intact for history rejection.
        if(!search && frame.reserved[0].w==0. && !meter && a.detail.w==0.)
            blockedSky=field.blockedSky*dot(float3(.2126,.7152,.0722),frame.ambientExposure.rgb*s.ao*
                       occluded*s.base.rgb*(1.-s.metal))*frame.reserved[1].x;
#endif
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
    // Baked light loses its full sky fraction. A live probe has already
    // lost it in the ambient pass. Both feed the same environment integral.
#ifdef BAKED_LIGHT
    float3 glow=bounceSpecular(s,v,bakedGlow);
    float3 open=baked.sky*occluded;
#ifdef REFLECT
    glow*=1.-saturate(traced.a);
    if(traced.a>0.) {
        reflectedVisibility=open;
        open=1.;
    }
#endif
    light+=glow;
#else
#ifdef REFLECT
    if(traced.a>0.) reflectedVisibility=occluded;
#endif
#ifdef DIFFUSE_GRID
    [branch] if(useField) {
        float3 glow=bounceSpecular(s,v,field.bounce);
#ifdef REFLECT
        glow*=1.-saturate(traced.a);
#endif
        light+=glow;
    }
#endif
    float3 open=occluded;
#endif
    [branch] if(frame.reserved[0].w>0 && a.detail.w==0 && !meter
#ifndef BAKED_LIGHT
                && environmentOccluded(nearBody)
#ifdef REFLECT
                && traced.a==0.
#endif
#endif
    ) {
        light+=frame.reserved[0].w*environmentLight(irradianceAtlas,wrap,s,a,v,i.position)*open;
#ifdef SCATTER
        lit+=frame.reserved[0].w*scatterLit*open;
#endif
    }
#ifndef BAKED_LIGHT
    else [branch] if(frame.reserved[0].w>0 && a.detail.w==0 && !meter) {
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
#if defined(OPEN_AIR) && defined(MATERIAL) && defined(LOBES) && !defined(BEHIND)
    AirPath air=airOfSurface(cameraPixel,axialDepth);
#endif
#ifdef MATERIAL
#ifdef LOBES
    // What glass lets through belongs to `lit`. The fog in front of it comes later, for both.
    [branch] if(s.lobe.transmission>0 && a.detail.w==0 && !meter && frame.occlusion.y!=-2.) {
#ifdef OPEN_AIR
        AirPath before=airBefore(air,parallel ? max(0.,axialDepth) : length(i.position-frame.eyeTime.xyz));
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
#ifdef AIR_FIRST
    light=light*air.left+air.light;
#ifdef SCATTER
    lit*=air.left;
#endif
#else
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
#endif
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
    light*=frame.reserved[1].w;
#ifdef SCATTER
    lit*=frame.reserved[1].w;
#endif
    // Keep texture sampling in uniform flow on WebGPU. A fragment-local
    // return or discard before readSurface invalidates implicit derivatives.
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
#ifdef UPSCALE_BLEND
        source.reactiveCoverage=float2(min(saturate(alpha),.9),saturate(alpha));
#endif
#ifdef SCATTER
        source.lit=source.pigment=0;
#endif
        return source;
    }
    [branch] if(holds(PART_LAYERS) && showingFaults())
        light=faulty || faultyLight(light) ? float3(16,0,16) : float3(.25*dot(light,float3(.2126,.7152,.0722)));
#endif
    Result o;
    o.hdr=float4(min(light,65000),s.base.a);
#ifdef UPSCALE_BLEND
    // Coverage survives equal-colour transparency; colour differences alone cannot find it.
    o.reactiveCoverage=float2(min(saturate(s.base.a),.9),saturate(s.base.a));
#endif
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
    writeHistory(o,i.id,cameraPixel
#ifdef REFLECT
                ,s,currentReflection
#ifdef LOBES
                ,traceGlass,opaqueMotion
#endif
#endif
    );
#ifdef SURFACE_SAMPLES
    writeCoverage(o,i.coveredTint,widened,acrossX,acrossY
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
                  ,a,blockedSky
#ifdef REFLECT
                  ,currentReflection
#endif
#endif
    );
    // The main opaque draw is also the input pass for the temporal resolve.
    // Store a positive normal half in the otherwise unused coverage lane.
    // The provoking vertex works on every API, including indexed WebGPU.
    if(holds(PART_DETAIL) && frame.finishBloom.w>=28. && frame.occlusion.y>=0. && o.motion.w>0. && i.leadingVertex!=0xffffffffu) {
        uint key=(i.id*2654435761u)^(i.leadingVertex*2246822519u);
        key^=key>>16u;
        o.hdr.a=f16tof32(1024u+key%30720u);
    }
#endif
    return o;
}
