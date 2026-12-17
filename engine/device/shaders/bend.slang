// Bidirectional small-angle bending about a pinned collar in local +Y.
// The application submits load, rate, compliance and slope limits; the
// kernel is independent of scene names and of the source of the forces.
struct Profile {
    float4 pivotScale;
    // Signed inverses of bend lengths in metres, then vertical compliance.
    float4 reach;
    // Each pair carries X/Z angles and their phase correction at each end.
    float4 top, bottom, priorTop, priorBottom;
    uint count;
    float collar;
    uint inputBase, outputBase;
};
struct Vertex64 {
    float4 positionNormalX;
    float4 normalYZUv;
    float4 tangent;
    float4 color;
};
[[vk::binding(0,0)]] ConstantBuffer<Profile> bend : register(b0);
[[vk::binding(1,0)]] StructuredBuffer<Vertex64> bindPose : register(t0);
[[vk::binding(2,0)]] RWStructuredBuffer<Vertex64> posed : register(u0);

float3 offset(float3 arm, float2 turn, float2 vertical) {
    return float3(-turn.y * arm.y,vertical.y * arm.x - vertical.x * arm.z, turn.x * arm.y);
}

[numthreads(128,1,1)]
void bendVertices(uint3 thread : SV_DispatchThreadID) {
    uint i=thread.x;
    if (i>=bend.count) return;
    Vertex64 v=bindPose[bend.inputBase+i];
    float3 p=v.positionNormalX.xyz;
    float3 q=p-bend.pivotScale.xyz;
    bool low=q.y<0.;
    float4 section=low ? bend.bottom : bend.top;
    float4 previous=low ? bend.priorBottom : bend.priorTop;
    float k=low ? bend.reach.y : bend.reach.x;
    float compliance=low ? bend.reach.w : bend.reach.z;
    float scale=bend.pivotScale.w;
    float h=saturate(k*(q.y*scale)-abs(k)*bend.collar);
    float weight=h*h*(3.-2.*h);
    float slope=6.*h*(1.-h)*k*scale;
    float2 angle=weight*(section.xy+(1.-weight)*section.zw);
    float2 prior=weight*(previous.xy+(1.-weight)*previous.zw);
    float2 turn=angle-bend.top.xy;
    float2 vertical=compliance*angle-bend.top.xy;
    float2 rate=slope*(section.xy+(1.-2.*weight)*section.zw);
    float3 last=p+offset(q,prior-bend.priorTop.xy,compliance*prior-bend.priorTop.xy);
    float3 point=p+offset(q,turn,vertical);
    float3 n=float3(v.positionNormalX.w,v.normalYZUv.xy);
    float3 t=v.tangent.xyz;
    if (any(bend.top!=0.) || any(bend.bottom!=0.)) {
        // Gradient of the same field used for displacement, with one
        // varying column. Transport normals by its inverse transpose.
        float a=turn.y+rate.y*q.y;
        float b=1.+compliance*(rate.y*q.x-rate.x*q.z);
        float c=turn.x+rate.x*q.y;
        float ny=(n.y+a*n.x-c*n.z)/(b+vertical.y*a+vertical.x*c);
        n=normalize(float3(n.x-vertical.y*ny,ny,n.z+vertical.x*ny));
        t=normalize(float3(t.x-a*t.y,vertical.y*t.x+b*t.y-vertical.x*t.z,t.z+c*t.y));
    }
    uint3 rgb=uint3(saturate(v.color.xyz)*255.+.5);
    v.positionNormalX=float4(point,n.x);
    v.normalYZUv.xy=n.yz;
    v.tangent.xyz=t;
    v.color=float4(last,float(rgb.x|(rgb.y<<8)|(rgb.z<<16)));
    posed[bend.outputBase+i]=v;
}
