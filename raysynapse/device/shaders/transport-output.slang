struct Result {
    float4 hdr:SV_Target0;
    float4 motion:SV_Target1;
#ifdef UPSCALE_BLEND
    float2 reactiveCoverage:SV_Target2;
#endif
#ifdef SCATTER
    // For the blur (scatter.slang): the diffuse light without the colour of the skin, with the share
    // that scatters in alpha, and the square root of that colour with the scatter profile in alpha.
    float4 lit:SV_Target2;
    float4 pigment:SV_Target3;
#endif
};

// Reflection captures and inspection passes have no reactive or skin data.
[ForceInline]
void clearAuxiliary(__ref Result target) {
#ifdef UPSCALE_BLEND
    target.reactiveCoverage=0;
#endif
#ifdef SCATTER
    target.lit=target.pigment=0;
#endif
}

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

// Keep receiver motion in the super-resolution camera. Virtual cameras
// and traced transmission each carry their own history rejection rules.
[ForceInline]
void writeHistory(__ref Result o,uint id,float2 cameraPixel
#ifdef REFLECT
                  ,__constref Surface s,__constref bool currentReflection
#ifdef LOBES
                  ,__constref bool traceGlass,__constref float4 opaqueMotion
#endif
#endif
) {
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
#ifdef UPSCALE_CAMERA
    // Main super-resolution keeps receiver motion. Reflections change shading,
    // not the receiver's position; virtual cameras keep their separate history.
    if(frame.spare[0].y<=0. || frame.occlusion.y==-2.) {
#endif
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
#ifdef UPSCALE_CAMERA
    }
#endif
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
    // Read the two matrices here. Read from `a` they would occupy 32 registers during all the lighting.
    if(holds(PART_REFLECT) && frame.occlusion.y==-2. && frame.occlusion.z>0. && o.motion.z>0. &&
       (any(instances[id].world.w!=instances[id].previous.w) ||
        any(instances[id].world.x!=instances[id].previous.x) ||
        any(instances[id].world.y!=instances[id].previous.y) ||
        any(instances[id].world.z!=instances[id].previous.z))) {
        o.motion.xy*=frame.occlusion.zw;
        o.motion.z=0.;
        o.motion.w=-o.motion.w;
    }
#endif
}

#ifdef SURFACE_SAMPLES
[ForceInline]
void writeCoverage(__ref Result o,float4 coveredTint,bool widened,float2 acrossX,float2 acrossY
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
                   ,Instance a,float blockedSky
#ifdef REFLECT
                   ,__constref bool currentReflection
#endif
#endif
) {
    // A crossing shares the same two horizontal bands for every strip.
    // The two attachment alphas accumulate their own covered area. Give
    // both a small share of the other half so either can carry colour.
    [branch] if(widened && frame.finishBloom.w>=4. && frame.reserved[3].w==-1.) {
        float2 area=stripArea(coveredTint.xy,float2(acrossX.x,acrossY.x))*
                    stripArea(coveredTint.zw,float2(acrossX.y,acrossY.y));
        if(area.x+area.y<1.e-5) discard;
        area=lerp(area,area.yx,1./128.);
        o.hdr.a=area.x;
        o.motion.zw=float2(o.motion.w,area.y);
    } else if(widened && frame.finishBloom.w>=4. && frame.reserved[3].w==-2.) {
        // With continuously varying light both bands carry the regular
        // one-pixel support. Keep the same attachment layout.
        o.motion.zw=float2(o.motion.w,o.hdr.a);
    }
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
    // A negative tag in the unused opaque alpha. Preserve both coverage bands, mirrors and cutouts.
    if(blockedSky>0. && !widened && a.surface.w==0. && frame.finishBloom.w>=8. && frame.finishBloom.w<12. &&
#ifdef REFLECT
       !currentReflection &&
#endif
       frame.occlusion.y!=-2. && o.motion.z!=-2. && o.motion.z!=0. && o.motion.w>0. && o.hdr.a>=.999)
        o.hdr.a=-min(blockedSky,65000.);
#endif
}
#endif

#ifdef REFLECT
[ForceInline]
void traceSurface(__ref Result surface,float3 position,__constref Surface s,__constref Instance a) {
    float3 coarse=halfPart(clamp(position,-65000.,65000.));
    float2 packed=encodeSurface(mirrorNormal(s),mirrorRough(s),transmitting(s));
    // DrawStyle::reflects is off: an empty pixel traces nothing.
    if(!reflects(a)) packed=0.;
    surface.hdr=float4(coarse,packed.x);
    surface.motion=float4(position-coarse,packed.y);
    clearAuxiliary(surface);
}
#endif
