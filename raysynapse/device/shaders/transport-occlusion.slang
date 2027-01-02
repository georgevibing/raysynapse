// Only programs with -DOCCLUSION=1 carry this: those of raysynapse_stage_ambient_occlusion and the lobed
// ones, which serve frames with and without it. Every other program compiles exactly as before.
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
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
#include "panel-history.slang"
#ifdef DIFFUSE_GRID
#include "transport-panel.slang"
#endif
float3 occlusionScale(float4 previous,bool parallel,float slope,float3 albedo,float3 position,bool paired,float2 gradZ,float3 face,out bool found) {
    found=false;
#else
float3 occlusionScale(float4 previous,bool parallel,float slope,float3 albedo,float3 position) {
#endif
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
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
    float3 signal=0.;
#endif
    [unroll] for(int i=0;i<4;++i) {
        int2 q=clamp(int2(base)+int2(i&1,i>>1),int2(0,0),int2(size)-1);
        uint packed=occlusionField[uint(q.y)*uint(size.x)+uint(q.x)];
        float w=((i&1)!=0?f.x:1.-f.x)*((i>>1)!=0?f.y:1.-f.y);
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
        float predicted=paired ? depth+dot(gradZ,float2(q)-t) : depth;
        float allowed=paired ? .0015*depth+.0005 : tolerance;
        float saved=paired?panelDepth(packed,face):f16tof32(packed>>16u);
        if((!paired || saved>0.) && abs(saved-predicted)<=allowed && w>0.) {
#else
        if(abs(f16tof32(packed>>16u)-depth)<=tolerance && w>0.) {
#endif
            kept+=w;
            value+=w*float((packed>>4u)&4095u)/4095.;
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
            if(paired) signal+=w*panelSignal(packed);
#endif
        }
    }
    [branch] if(!(kept>.01)) {
        // All four belong to another surface, as where 4 x samples put an object's depth in
        // a pixel the floor also covers. The texel of the 3 x 3 around with the closest
        // depth decides, if it is close enough.
        int2 centre=int2(floor(uv*size));
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
        float closest=paired ? .0015*depth+.0005 : tolerance;
#else
        float closest=tolerance;
#endif
        [unroll] for(int i=0;i<9;++i) {
            int2 q=clamp(centre+int2(i%3-1,i/3-1),int2(0,0),int2(size)-1);
            uint packed=occlusionField[uint(q.y)*uint(size.x)+uint(q.x)];
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
            float predicted=paired ? depth+dot(gradZ,float2(q)-t) : depth;
            float saved=paired?panelDepth(packed,face):f16tof32(packed>>16u);
            float miss=abs(saved-predicted);
            if(miss<=closest && (!paired || saved>0.)) {
#else
            float miss=abs(f16tof32(packed>>16u)-depth);
            if(miss<=closest) {
#endif
                closest=miss;
                kept=1.;
                value=float((packed>>4u)&4095u)/4095.;
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
                if(paired) signal=panelSignal(packed);
#endif
            }
        }
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
        // A newly exposed sliver can be wider than one pixel. Beyond the
        // immediate neighbourhood require two adjacent depths on this plane.
        [branch] if(paired) {
            [loop] for(int axis=0;axis<4;++axis) {
                int2 step=axis<2 ? int2(1,0) : int2(0,1);
                if((axis&1)!=0) step=-step;
                int2 q=centre+3*step, r=q+step;
                if(any(q<0) || any(q>=int2(size)) || any(r<0) || any(r>=int2(size))) continue;
                uint a=occlusionField[uint(q.y)*uint(size.x)+uint(q.x)];
                uint b=occlusionField[uint(r.y)*uint(size.x)+uint(r.x)];
                float2 z=float2(panelDepth(a,face),panelDepth(b,face));
                float2 delta=float2(dot(gradZ,float2(q)-t),dot(gradZ,float2(r)-t));
                // Axial depth is affine in parallel views and reciprocal affine in perspective.
                float2 plane=parallel ? depth+delta : depth*depth/max(depth-delta,1.e-6);
                float2 error=abs(z-plane);
                if(all(z>0.) && max(error.x,error.y)<closest) {
                    closest=max(error.x,error.y);
                    kept=1.;
                    signal=panelSignal(a);
                }
            }
        }
#endif
        if(!(kept>0.)) return 1.;
    }
    // OcclusionQuality::traced stores a quarter of the light's ratio to the probes. See RELIGHT.
#ifdef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
    found=true;
    if(paired) {
        float3 h=saturate(signal/kept);
        return float3(h.x,decodePanelBounce(h.y),h.z);
    }
#endif
    if(frame.occlusion.x>=4.) return lerp(1.,4.*value/kept,frame.occlusion.x-4.);
    return lerp(float3(1,1,1),occlusionBounce(value/kept,saturate(albedo)),frame.occlusion.x);
}

// A copy reader and a transmitting pane see the depth of the opaque
// receiver behind them. They cannot inherit its screen-space occlusion.
[ForceInline]
bool ownsOcclusion(__constref Surface s) {
#ifdef BEHIND
    return false;
#elif defined(LOBES)
    return s.lobe.transmission<=0;
#else
    return true;
#endif
}

[ForceInline]
float3 pointOcclusionScale(__constref PointView pointView,__constref Surface s) {
    uint size=uint(frame.occlusion.w);
    float open=pointOpen(pointView,uint(frame.occlusion.z),int2(int(size%8192u),int(size/8192u)));
    return lerp(float3(1,1,1),occlusionBounce(open,saturate(s.base.rgb)),frame.occlusion.x-8.);
}
