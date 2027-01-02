// Inline queries reuse the resident raster geometry and each material's SRV triple.
[[vk::binding(0,2)]] RaytracingAccelerationStructure hierarchy : register(t6);
struct HitVertex {float3 p,n; float2 uv; float4 t,c;};
#ifdef RAYSYNAPSE_EXPERIMENTAL_VULKAN
// The resident vertex is 64 bytes, with n at byte 12. A std430 float3
// would instead align n to byte 16. Fetch the four consecutive float4s.
[[vk::binding(1,2)]] StructuredBuffer<float4> vertexData;
HitVertex hitVertex(uint index) {
    uint i=index*4;
    float4 a=vertexData[i],b=vertexData[i+1];
    return {a.xyz,float3(a.w,b.xy),b.zw,vertexData[i+2],vertexData[i+3]};
}
// Vulkan's BLAS contain triangles only. Skipping procedural primitives
// explicitly would additionally require rayTraversalPrimitiveCulling.
#define QUERY_FLAGS 0
#else
StructuredBuffer<HitVertex> vertices : register(t7);
#define QUERY_FLAGS RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES
#endif
[[vk::binding(2,2)]] StructuredBuffer<uint> indices : register(t8);
[[vk::binding(3,2)]] StructuredBuffer<uint2> offsets : register(t9);
[[vk::binding(4,2)]] Texture2D<float4> maps[] : register(t10);

float2 sequence(float2 pixel) {
    uint i=uint(pixel.x)+uint(pixel.y)*16384;
    i=(i^(i>>16))*0x7feb352du;
    i=(i^(i>>15))*0x846ca68bu;
    i^=i>>16;
    return frac(float2(i&65535u,i>>16)*(1./65536)+frame.temporal.y*float2(.754877666,.569840296));
}
float3 sampleDirection(float3 axis,float2 u,float radius) {
    float3 t=unit(cross(abs(axis.y)<.98?float3(0,1,0):float3(1,0,0),axis));
    float angle=2*PI*u.x;
    return unit(axis+sqrt(u.y)*radius*(cos(angle)*t+sin(angle)*cross(axis,t)));
}
HitVertex hitAt(uint id,uint tri,float2 b) {
    uint first=offsets[id].x+3*tri;
#ifdef RAYSYNAPSE_EXPERIMENTAL_VULKAN
    HitVertex x=hitVertex(indices[first]), y=hitVertex(indices[first+1]), z=hitVertex(indices[first+2]);
#else
    HitVertex x=vertices[indices[first]], y=vertices[indices[first+1]], z=vertices[indices[first+2]];
#endif
    float a=1-b.x-b.y;
    HitVertex h;
    h.p=a*x.p+b.x*y.p+b.y*z.p;
    h.n=a*x.n+b.x*y.n+b.y*z.n;
    h.uv=a*x.uv+b.x*y.uv+b.y*z.uv;
    h.t=a*x.t+b.x*y.t+b.y*z.t;
    h.c=motionPacked(id)?a*vertexColor(x.c)+b.x*vertexColor(y.c)+b.y*vertexColor(z.c)
                         :a*x.c+b.x*y.c+b.y*z.c;
    return h;
}
bool covered(uint id,uint tri,float2 b) {
    Instance obj=instances[id];
    HitVertex h=hitAt(id,tri,b);
    float alpha=maps[NonUniformResourceIndex(offsets[id].y)].SampleLevel(wrap,h.uv,0).a;
    return obj.base.a*h.c.a*alpha>=obj.surface.w;
}
float visibility(float3 p,float3 d,float distance) {
    if(frame.filterData.w<0||distance<.0002) return 1;
    RayDesc ray={p,.0001,d,distance};
    RayQuery<QUERY_FLAGS | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(hierarchy,0,1,ray);
    while(q.Proceed()) {
        if(covered(q.CandidateInstanceID(),q.CandidatePrimitiveIndex(),q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    return q.CommittedStatus()==COMMITTED_TRIANGLE_HIT?0:1;
}

float3 incoming(float3 p,float3 d,float distance,float rough) {
    if(distance<=.0001) return 0;
    RayDesc ray={p,.0001,d,distance};
    RayQuery<QUERY_FLAGS> q;
    q.TraceRayInline(hierarchy,0,2,ray);
    while(q.Proceed()) {
        if(covered(q.CandidateInstanceID(),q.CandidatePrimitiveIndex(),q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    if(q.CommittedStatus()!=COMMITTED_TRIANGLE_HIT) return 0;
    uint id=q.CommittedInstanceID();
    Instance obj=instances[id];
    HitVertex h=hitAt(id,q.CommittedPrimitiveIndex(),q.CommittedTriangleBarycentrics());
    float3 x=p+d*q.CommittedRayT();
    float3 n=unit(obj.normal.apply(float4(h.n,0)).xyz);
    if(dot(d,n)>0)n=-n;
    float lod=log2(1+8*rough*q.CommittedRayT());
    uint j=offsets[id].y;
    float3 base=maps[NonUniformResourceIndex(j)].SampleLevel(wrap,h.uv,lod).rgb*h.c.rgb*obj.base.rgb;
    // The alpha of the ORM map scales the emission, as in readSurface.
    float4 surface=maps[NonUniformResourceIndex(j+2)].SampleLevel(wrap,h.uv,lod);
    obj.emissive.rgb*=surface.a;
    if(obj.detail.w>0)return base+obj.emissive.rgb;
    float metal=saturate(surface.b*obj.surface.y);
    float width=saturate(surface.g*obj.surface.x);
    float3 start=x+n*max(frame.filterData.z,.0001);
    float3 sun=frame.direction.xyz;
    float3 light=frame.ambientExposure.rgb*surface.r*base*(1-metal)+obj.emissive.rgb;
#ifdef ATMOSPHERE
    if(dot(sun,n)>0) light+=frame.radiance.rgb*atmosphereSun(atmosphereAtlas,wrap,x)
        *visibility(start,sun,2*frame.filterData.y)*brdf(base,width,metal,n,-d,sun,obj.detail.z,0);
#else
    if(dot(sun,n)>0) light+=frame.radiance.rgb*visibility(start,sun,2*frame.filterData.y)
        *brdf(base,width,metal,n,-d,sun,obj.detail.z,0);
#endif
    float3 local=frame.pointPosition.xyz-x;
    if(dot(local,n)>0&&any(frame.pointIntensity.rgb>0))
        light+=frame.pointIntensity.rgb*visibility(start,unit(local),length(local))
            *brdf(base,width,metal,n,-d,unit(local),obj.detail.z,0)/max(.001,dot(local,local));
    return light;
}

#undef QUERY_FLAGS

float3 indirectRay(float3 p,float3 n,float2 seed) {
    float3 sum=0;
    [loop] for(int k=0;k<int(frame.bounce.w);++k) {
        float2 u=frac(seed+float2(.618033989*k,k/frame.bounce.w));
        float3 d=sampleDirection(n,float2(u.x,1),sqrt(u.y/max(.00001,1-u.y)));
        sum+=incoming(p,d,frame.bounce.y,1);
    }
    return sum/frame.bounce.w;
}
float3 reflectedRay(float3 p,Surface s,float3 v,float2 seed) {
    float3 d=sampleDirection(reflect(-v,s.n),frac(seed+.5),s.rough*s.rough);
    if(dot(s.n,d)<=0)return 0;
    float3 gain=fresnel(lerp(float3(.04),s.base.rgb,s.metal),saturate(dot(s.n,v)));
    return gain*incoming(p,d,2*frame.filterData.y,s.rough)*(1-s.rough*s.rough);
}
