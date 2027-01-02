#if defined(SHADOW_PAGES) && defined(CENTER_PAGES) && !defined(LOBES)
#define SUN_AT_SAMPLES 1
// Position on the plane of a triangle at the centroid of its covered samples, for a pixel with four. The centre of the
// pixel can lie beyond the edge of the triangle, above or below the surface there.
float3 coveredPosition(uint covered,float2 pixel,float3 position,float3 plane) {
    // The standard 4x sample pattern of every backend.
    static const float2 places[4]={float2(-.125,-.375),float2(.375,-.125),float2(-.375,.125),float2(.125,.375)};
    float2 middle=0.;
    float many=0.;
    [unroll] for(uint k=0u;k<4u;++k) {
        float seen=float((covered>>k)&1u);
        middle+=seen*places[k];
        many+=seen;
    }
    middle/=max(many,1.);
    float3 right=float3(frame.vp.x.x,frame.vp.y.x,frame.vp.z.x),up=float3(frame.vp.x.y,frame.vp.y.y,frame.vp.z.y);
    float3 from,ray;
    [branch] if(parallelProjection()) {
        float2 step=middle*float2(2,-2)*frame.screen.zw;
        from=position+right*(step.x/dot(right,right))+up*(step.y/dot(up,up));
        ray=cameraZ();
    } else {
        float2 ndc=(pixel+middle-.5*frame.screen.xy)*(float2(2,-2)*frame.screen.zw);
        float3 w=float3(frame.vp.x.w,frame.vp.y.w,frame.vp.z.w);
        from=frame.eyeTime.xyz;
        ray=cross(right-ndc.x*w,up-ndc.y*w);
    }
    float3 moved=from+ray*(dot(plane,position-from)/dot(plane,ray));
    // The plane of a triangle seen edge-on has no such position close by.
    float3 far=position-frame.eyeTime.xyz,shift=moved-position;
    return dot(shift,shift)<.01*dot(far,far)?moved:position;
}
#endif

#ifdef DIFFUSE_GRID
// Return the source actually chosen. Sky history can use an estimate from
// a light point, including a backed blend, but never from a probe search.
[ForceInline]
bool cameraField(__ref FieldLight field,bool useField,__constref PointView pointView,
                 __constref Instance a,float3 position,__constref Surface s,float3 v) {
    field.bounce=0.;
    field.sky=1.;
#ifdef RAYSYNAPSE_GRID_FRONT
    bool search=false; // This variant always has points from the same view.
#elif defined(WEB)
    bool search=holds(PART_PROBES);
#else
    bool search=command.points==0;
#endif
    [branch] if(useField) {
#ifdef RAYSYNAPSE_EXPERIMENTAL_BLEND_POINTS
        uint base=uint(-frame.bounce.w);
        bool testPlane=search && command.cutDone==4u && a.surface.w<0. && a.detail.w==0. && lightSet[base+3u]==0u;
        [branch] if(!search || testPlane) {
            bool backed;
            field=fieldPoints(base,pointView,matteNormal(s),testPlane,backed);
            if(backed) search=false;
        }
        [branch] if(search) field=fieldLight(base,position,matteNormal(s),v);
#else
        [branch] if(search) field=fieldLight(uint(-frame.bounce.w),position,matteNormal(s),v);
        else field=fieldPoints(uint(-frame.bounce.w),pointView,matteNormal(s));
#endif
    }
    return search;
}
#endif

#if defined(BAKED_LIGHT) || defined(DIFFUSE_GRID)
// Uniform bounce reaches metal and gloss as well as diffuse surfaces. Hair
// already accounts for this term in hairEven. A screen hit replaces it.
[ForceInline]
float3 bounceSpecular(__constref Surface s,float3 v,float3 bounce) {
    float3 f0=lerp(float3(.04),saturate(s.base.rgb),s.metal);
    float3 n=s.n, w=unit(v+n*max(0.,.001-dot(v,n)));
    float3 glow=bounce*reflectWeight(f0,max(.072,s.rough),saturate(dot(n,w)));
#ifdef LOBES
    if(s.lobe.hair>0) glow=0;
#endif
    return glow;
}
#endif

#if defined(PHOTOMETRIC) && !defined(RAYSYNAPSE_GRID_FRONT)
// Hair and glass must never consume the opaque receiver's lamp contact.
[ForceInline]
float receiverContact(__constref Surface s,__constref Instance a,float2 cameraPixel,bool meter) {
    float contact=0.;
#ifdef REFLECT
    if(holds(PART_REFLECT) && frame.occlusion.y>=2. && a.detail.w==0 && !meter && !transmitting(s) && reflects(a))
        contact=saturate(reflectionImage.Load(int3(int2(cameraPixel),0)).a-4.);
#ifdef LOBES
    if(s.lobe.hair>0) contact=0;
#endif
#endif
    return contact;
}

// A narrow spot is sensitive to interpolation error in world XYZ. Intersect
// the two pixel planes through the eye and scale by the sample's clip W.
// The returned position is relative to eye, with w its camera depth axis.
[ForceInline]
void lightReceiver(float2 pixel,float z,float3 position,float3 v,bool parallel,float3 facePlane,
                   __ref float3 w,__ref float3 eye,__ref float3 receiver,__ref float3 origin) {
    float2 ndc=(pixel-.5*frame.screen.xy)*(float2(2,-2)*frame.screen.zw);
    w=float3(frame.vp.x.w,frame.vp.y.w,frame.vp.z.w);
    float3 r=cross(float3(frame.vp.x.x,frame.vp.y.x,frame.vp.z.x)-ndc.x*w,
                   float3(frame.vp.x.y,frame.vp.y.y,frame.vp.z.y)-ndc.y*w);
    float den=dot(r,w);
    eye=abs(den)>1.e-12 ? frame.eyeTime.xyz : float3(0);
    receiver=abs(den)>1.e-12 ? r*(z/den) : position;
    origin=0;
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
        float t=dot(facePlane,(position-eye)-origin)/incidence;
        if(t*den>0.) receiver=origin+r*t;
    }
}
#endif

#if defined(PHOTOMETRIC) && !defined(BAKED_LIGHT)
[ForceInline]
bool environmentOccluded(bool nearBody) {
#ifdef OCCLUSION_APPLY
    return nearBody || (holds(PART_EFFECTS) && frame.occlusion.x>0.);
#else
    return nearBody;
#endif
}
#endif
