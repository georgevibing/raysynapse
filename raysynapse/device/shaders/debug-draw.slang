// Debug shapes over the finished picture: every line and triangle of render::DebugDraw in one draw of six
// vertices an instance, without a vertex buffer. The resolved scene holds the distance of the surface at each
// pixel, so a shape can fade or end where something stands in front. See docs/debug-draw.md.
// Scalar functions also run in the portable device tests.

// Coverage of a pixel by a line whose middle is `away` pixels from it.
float debugCover(float away,float width) {
    return clamp(width*.5f-away+.5f,0.f,1.f);
}
// Whether a surface at `scene` metres hides a shape at `here`. Zero is open sky. The tolerance lets a shape lie on a
// surface, and grows with the distance because half floats have a relative precision of about 1/2000.
bool debugHides(float scene,float here) {
    return scene>0.f && scene<here-.01f-here*(1.f/256.f);
}

#ifndef __cplusplus
#include "display.slang"

struct DebugFrame { // raysynapse::gpu::detail::DebugFrame.
    float4 eye;     // w above zero for a parallel lens.
    float4 right;   // w half the width of the picture, at one metre through a perspective lens.
    float4 up;      // w half the height.
    float4 forward; // w the near plane.
    float4 size;    // xy pixels, z display white in an HDR window or zero, w the far plane.
};
struct DebugRecord { // raysynapse::render::DebugRecord.
    float3 a;
    uint color;
    float3 b;
    float width;
    float3 c;
    uint flags;
};
[[vk::binding(0,0)]] ConstantBuffer<DebugFrame> frame : register(b0);

struct DebugVarying {
    float4 position : SV_Position;
    float away : TEXCOORD0;                  // A triangle: metres along the view.
    nointerpolation float4 color : TEXCOORD1;
    nointerpolation float4 ends : TEXCOORD2; // A line: both ends in pixels.
    nointerpolation float4 shape : TEXCOORD3; // Width, and the distance of both ends, inverted in perspective.
    nointerpolation uint flags : TEXCOORD4;
};

#ifdef VERTEX
[[vk::binding(1,0)]] StructuredBuffer<DebugRecord> records : register(t0);

float3 seen(float3 p) {
    float3 way=p-frame.eye.xyz;
    return float3(dot(way,frame.right.xyz),dot(way,frame.up.xyz),dot(way,frame.forward.xyz));
}
float2 onScreen(float3 v) {
    float w=frame.eye.w>0 ? 1. : v.z;
    return (float2(v.x/frame.right.w,-v.y/frame.up.w)/w*.5+.5)*frame.size.xy;
}
DebugVarying vsDebug(uint vertexID : SV_VertexID,uint instanceID : SV_InstanceID) {
    DebugRecord r=records[instanceID];
    DebugVarying o;
    o.position=float4(0,0,0,1);
    o.away=0;
    o.color=float4(float(r.color&255u),float((r.color>>8u)&255u),float((r.color>>16u)&255u),float(r.color>>24u))/255.;
    o.ends=0;
    o.shape=float4(r.width,0,0,0);
    o.flags=r.flags;
    bool parallel=frame.eye.w>0;
    float close=frame.forward.w;
    if((r.flags&1u)!=0u) {
        // The second triangle of an instance has no size.
        float3 p=vertexID==1u ? r.b : vertexID==2u ? r.c : r.a;
        float3 v=seen(p);
        float z=parallel ? (frame.size.w-v.z)/(frame.size.w-close) : close;
        o.position=float4(v.x/frame.right.w,v.y/frame.up.w,z,parallel ? 1. : v.z);
        o.away=v.z;
        // Faces at a grazing angle to the view are darker, which shows the form of a solid shape.
        float3 n=cross(r.b-r.a,r.c-r.a);
        float3 way=parallel ? frame.forward.xyz : r.a-frame.eye.xyz;
        float size=length(n)*length(way);
        o.color.rgb*=.55+.45*(size>0 ? abs(dot(n,way))/size : 1.);
        return o;
    }
    float3 a=seen(r.a),b=seen(r.b);
    close*=1.0001;
    if(a.z<close && b.z<close)
        return o; // All six corners at one place.
    if(a.z<close) a=lerp(a,b,(close-a.z)/(b.z-a.z));
    else if(b.z<close) b=lerp(b,a,(close-b.z)/(a.z-b.z));
    float2 from=onScreen(a),to=onScreen(b),way=to-from;
    float size=length(way);
    way=size>1e-4 ? way/size : float2(1,0);
    // One more pixel around the line for its antialiased edge.
    uint corner=(0xDA4u>>(2u*vertexID))&3u;
    float reach=r.width*.5+1.;
    float2 at=(corner&1u)!=0u ? to+way*reach : from-way*reach;
    at+=float2(-way.y,way.x)*((corner&2u)!=0u ? reach : -reach);
    o.position=float4(at/frame.size.xy*float2(2,-2)+float2(-1,1),.5,1);
    o.ends=float4(from,to);
    o.shape.yz=parallel ? float2(a.z,b.z) : float2(1./a.z,1./b.z);
    return o;
}
#endif

#ifdef FRAGMENT
[[vk::binding(2,0)]] Texture2D<float4> scene : register(t1);

float sceneAt(int2 p) {
    uint w,h;
    scene.GetDimensions(w,h);
    return scene.Load(int3(clamp(p,int2(0,0),int2(int(w),int(h))-1),0)).a;
}
// Straight alpha, over the picture in display encoding.
float4 psDebug(DebugVarying i) : SV_Target0 {
    int2 p=int2(i.position.xy);
    float4 color=i.color;
    float here=i.away;
    bool face=(i.flags&1u)!=0u;
    if(!face) {
        float2 way=i.ends.zw-i.ends.xy,off=i.position.xy-i.ends.xy;
        float t=saturate(dot(off,way)/max(dot(way,way),1e-6));
        color.a*=debugCover(length(off-way*t),i.shape.x);
        here=lerp(i.shape.y,i.shape.z,t);
        if(frame.eye.w<=0) here=1./here;
    }
    uint depth=(i.flags>>1u)&3u;
    if(depth!=2u && color.a>0) {
        // A line on a slope is wider than the place it stands for. It is hidden only where all pixels around it are
        // covered.
        bool hidden=debugHides(sceneAt(p),here);
        if(!face && hidden)
            hidden=debugHides(sceneAt(p+int2(1,1)),here) && debugHides(sceneAt(p+int2(-1,1)),here) &&
                   debugHides(sceneAt(p+int2(1,-1)),here) && debugHides(sceneAt(p+int2(-1,-1)),here);
        if(hidden) color.a*=depth==1u ? 0. : .25;
    }
#if !defined(WEB) || defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
    // As on the HUD, an HDR window takes linear light.
    if(frame.size.z>0)
        color.rgb=float3(srgbDecode(color.r),srgbDecode(color.g),srgbDecode(color.b))*frame.size.z;
#endif
    return color;
}
#endif
#endif
