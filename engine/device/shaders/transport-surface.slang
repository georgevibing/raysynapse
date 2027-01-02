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
#ifdef UPSCALE_CAMERA
    float alpha=albedo.SampleBias(wrap,i.uv,frame.spare[0].x).a*tint.a*a.base.a;
#else
    float alpha=albedo.Sample(wrap,i.uv).a*tint.a*a.base.a;
#endif
    if(alpha<a.surface.w) discard;
#endif
#ifdef PHOTOMETRIC
    if(cutawayHole(a,i.position,i.clip.xy,0.)) discard;
#endif
#ifdef REFLECT
    // A mirrored view removes what lies behind its plane, as psScene does.
    if(frame.occlusion.y==-2. && (dot(frame.clear,float4(i.position,1))<=0. || (a.surface.w<0. && alpha<.5))) discard;
#endif
}
#endif

[ForceInline]
void coverSurface(float3 position,float2 pixel,__constref Instance a,__ref Surface s) {
#ifdef PHOTOMETRIC
    // Transparent surfaces fade evenly.
    [branch] if(a.surface.w<0) s.base.a*=1-cutawayAt(a,position);
    else if(cutawayHole(a,position,pixel,1./512.)) discard;
#endif
}
