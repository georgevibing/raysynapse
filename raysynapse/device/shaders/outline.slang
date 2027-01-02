// Outlines around selected draws. The marked draws are first rendered into a depth and stencil image of their own,
// without temporal jitter and at output size, with the programs of a shadow page. The stencil holds the index of their
// outline. These passes then find the hidden parts, measure the distance to the shape and blend the colours over the
// finished picture. See docs/outlines.md.
// Scalar functions also run in the portable device tests.

// Distance from the centre of a pixel to the edge of the shape, in pixels. The nearest covered pixel lies dx and dy
// away and the shape covers `cover` of it. Below zero the centre lies inside.
float outlineEdge(float dx,float dy,float cover) {
    return sqrt(dx*dx+dy*dy)+.5f-cover;
}
// Coverage of a pixel by a line of this width. `own` is the coverage by the shape.
float outlineCover(float edge,float width,float own) {
    return clamp(width-edge+.5f,0.f,1.f)*(1.f-own);
}
// Whether a surface at `scene` metres hides one at `here`. Zero is open sky, or a pixel without one distance. Half
// floats hold the scene with a relative precision of about 1/2000.
bool outlineHides(float scene,float here,float margin) {
    return scene>0.f && scene<here-margin-here*(1.f/512.f);
}

#ifndef __cplusplus
#include "display.slang"

struct OutlineFrame { // raysynapse::gpu::detail::OutlineFrame.
    float4 depth,place,other;
    float4 looks[28]; // Each outline: line, hidden line, fill, hidden fill.
    float4 widths[2];
};
[[vk::binding(0,0)]] ConstantBuffer<OutlineFrame> frame : register(b0);

struct OutlineVarying { float4 position:SV_Position; };
OutlineVarying vsOutline(uint id:SV_VertexID) {
    OutlineVarying o;
    o.position=float4(float2((id<<1)&2,id&2)*float2(2,-2)+float2(-1,1),0,1);
    return o;
}

#ifdef FIND
#ifdef WEB
#define STENCIL x
#else
#define STENCIL y // The second plane of R24G8.
#endif
#ifdef FOUR_SAMPLES
static const int SAMPLES=4;
[[vk::binding(1,0)]] Texture2DMS<float4,4> marks : register(t0);
[[vk::binding(2,0)]] Texture2DMS<uint4,4> numbers : register(t1);
float markDepth(int2 p,int k) { return marks.Load(p,k).x; }
uint markNumber(int2 p,int k) { return numbers.Load(p,k).STENCIL; }
#else
static const int SAMPLES=1;
[[vk::binding(1,0)]] Texture2D<float4> marks : register(t0);
[[vk::binding(2,0)]] Texture2D<uint4> numbers : register(t1);
float markDepth(int2 p,int k) { return marks.Load(int3(p,0)).x; }
uint markNumber(int2 p,int k) { return numbers.Load(int3(p,0)).STENCIL; }
#endif
// The resolved scene of this frame. Its alpha is the distance of the surface at each pixel.
[[vk::binding(3,0)]] Texture2D<float4> scene : register(t2);

// x the share of the pixel the shape covers, y the number of its outline, plus 8 where it is hidden.
float2 psFind(OutlineVarying i):SV_Target0 {
    int2 p=int2(i.position.xy);
    float nearest=0,covered=0;
    uint number=0;
    [unroll] for(int k=0;k<SAMPLES;++k) {
        float z=markDepth(p,k);
        if(z>0) covered+=1./float(SAMPLES);
        if(z>nearest) {
            nearest=z;
            number=markNumber(p,k);
        }
    }
    if(number==0u) return 0;
    float here=frame.depth.x>0 ? frame.depth.x/nearest : frame.depth.y+frame.depth.z*nearest;
    // The scene keeps one distance for a pixel, and these draws can lie between its samples. The shape is hidden only
    // where all pixels around it are in front.
    uint w,h;
    scene.GetDimensions(w,h);
    int2 at=p+int2(frame.place.xy);
    bool hidden=true;
    [loop] for(int j=0;j<9 && hidden;++j) {
        int2 q=clamp(at+int2(j%3-1,j/3-1),int2(0),int2(w,h)-1);
        hidden=outlineHides(scene.Load(int3(q,0)).a,here,frame.other.y);
    }
    return float2(covered,float(number+(hidden?8u:0u))/255.);
}
#endif

#if defined(SPREAD) || defined(SHOW)
[[vk::binding(4,0)]] Texture2D<float4> found : register(t3);
#endif
#ifdef SPREAD
// The nearest covered pixel of the same row: x how far, y what the shape covers of it, z its number.
float4 psSpread(OutlineVarying i):SV_Target0 {
    int2 p=int2(i.position.xy);
    int reach=int(frame.other.x),last=int(frame.place.z)-1;
    float best=1e6;
    float4 result=0;
    [loop] for(int x=max(-reach,-p.x);x<=min(reach,last-p.x);++x) {
        float2 there=found.Load(int3(p+int2(x,0),0)).xy;
        float edge=outlineEdge(float(x),0,there.x);
        if(there.x>0 && edge<best) {
            best=edge;
            result=float4(float(abs(x))/255.,there,1);
        }
    }
    return result;
}
#endif

#ifdef SHOW
[[vk::binding(5,0)]] Texture2D<float4> spread : register(t4);

float4 lookOf(uint number,uint part) {
    return frame.looks[((number&7u)-1u)*4u+part+(number>>3u)];
}
// Straight alpha, over the picture in display encoding.
float4 psShow(OutlineVarying i):SV_Target0 {
    int2 p=int2(i.position.xy)-int2(frame.place.xy);
    int reach=int(frame.other.x),last=int(frame.place.w)-1;
    float best=1e6;
    uint number=0;
    [loop] for(int y=max(-reach,-p.y);y<=min(reach,last-p.y);++y) {
        float4 there=spread.Load(int3(p+int2(0,y),0));
        float edge=outlineEdge(there.x*255.,float(y),there.y);
        if(there.w>0 && edge<best) {
            best=edge;
            number=uint(there.z*255.+.5);
        }
    }
    float2 own=found.Load(int3(p,0)).xy;
    float4 line=0,fill=0;
    if(number!=0u) {
        uint n=(number&7u)-1u;
        line=lookOf(number,0u);
        line.a*=outlineCover(best,frame.widths[n>>2u][n&3u],own.x);
    }
    if(own.x>0) {
        fill=lookOf(uint(own.y*255.+.5),2u);
        fill.a*=own.x;
    }
#if !defined(WEB) || defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
    // As on the HUD, an HDR window takes linear light.
    if(frame.other.z>0) {
        line.rgb=float3(srgbDecode(line.r),srgbDecode(line.g),srgbDecode(line.b))*frame.other.z;
        fill.rgb=float3(srgbDecode(fill.r),srgbDecode(fill.g),srgbDecode(fill.b))*frame.other.z;
    }
#endif
    // The two never cover the same part of a pixel.
    float alpha=line.a+fill.a;
    return float4((line.rgb*line.a+fill.rgb*fill.a)/max(alpha,1e-6),alpha);
}
#endif
#endif
