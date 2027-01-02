// With standard [0,1] orthographic depth the affine Z row points forward
// and its length is 1/(far-near). Normalize after rescaling so a long clip
// range does not turn a unit view direction into a near-zero vector.
bool parallelProjection() {return all(float3(frame.vp.x.w,frame.vp.y.w,frame.vp.z.w)==0);}
float3 cameraZ() {return float3(frame.vp.x.z,frame.vp.y.z,frame.vp.z.z);}
float rowScale(float3 r) {return max(max(abs(r.x),abs(r.y)),max(abs(r.z),1e-30));}
// The share of a surface at `p` that the holes of Effects::cutaways remove, from 0 to 1. The depth-first program of the
// browser repeats this in WGSL. See scene-pass in webgpu/transport.cpp.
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
                // The hole is a cone with its apex at the eye, so its size on the screen does not depend on the depth
                // of the surface.
                off=length(ray-sight*(at/reach))*reach/max(at,1e-3);
            }
            gone=max(gone,cutawayShare(gap,off,place.w,shape.x,shape.y,shape.z));
        }
    }
    return gone;
}
// Whether the hole removes this pixel. A program that shades behind its own depth passes a small `lenience`: it must
// never remove a pixel whose depth is written already, because nothing would fill it.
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
#include "picture-layers.slang"
#if defined(WEB) && defined(CLUSTERS)
[[vk::constant_id(15)]] const bool clusterLayer = false;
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
// The host streams the index of each object, so that Quality::occlusionCulling can omit some instances.
Varying vsScene(Input v,uint object:TEXCOORD6
#ifdef BAKED_LIGHT
                ,uint bounce:TEXCOORD3,float4 lamps:TEXCOORD4,float skyShare:TEXCOORD5
#endif
) {
    Varying o=vertexOf(v,object,frame.vp);
#endif
#if defined(BAKED_LIGHT) && defined(CLUSTERS)
    // Draws with values other than these are drawn from triangles. See BakedDraws.
    o.baked=float4(0,0,0,1);
    o.lamps=1.;
#elif defined(BAKED_LIGHT)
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
#if defined(CLUSTERS) && (defined(WEB) || defined(CLUSTER_LAYER))
    if(
#ifdef WEB
        clusterLayer
#else
        true
#endif
    )
        o.previous=float4(clusterLayerColor(drawnClusters[index>>7].place.z),1.);
#endif
    return o;
}
