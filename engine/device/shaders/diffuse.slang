// SPDX-License-Identifier: MIT
#include "types.slang"
#include "constants.slang"
[[vk::binding(1,0)]] RWStructuredBuffer<uint> diffuseData : register(u0);
#define DIFFUSE_CAPTURE 1
#include "diffuse-grid.slang"
#ifdef DIFFUSE_QUERY
RaytracingAccelerationStructure diffuseScene : register(t0);
#endif

static const float inversePi=.31830988618;
static const uint miss=65535u;
void putRGB(uint at,float3 v) {
    uint3 bits=asuint(v);
    diffuseData[at]=bits.x;
    diffuseData[at+1u]=bits.y;
    diffuseData[at+2u]=bits.z;
}

// Origin is already on the outward side of the sampling face. Tests use
// world metres. A blocker that contains the origin absorbs the sample.
uint firstSurface(uint base,uint self,float3 p,float3 d,inout float distance) {
#ifdef DIFFUSE_QUERY
    // The emitter offset can leave a segment shorter than the ray's near bound.
    if(!(distance>.0001)) return miss;
    RayDesc ray={p,.0001,d,distance};
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(diffuseScene,0,1,ray);
    while(q.Proceed()) {}
    if(q.CommittedStatus()==COMMITTED_TRIANGLE_HIT) {
        distance=q.CommittedRayT();
        return q.CommittedInstanceID();
    }
    return miss;
#else
    uint hit=miss;
    uint count=diffuseData[base];
    [loop] for(uint j=0u;j<count;++j) {
        if(j==self) continue;
        SurfaceBound b=gridBound(gridShape(base,j));
        if(b.centre.w==0.||b.centre.w==3.) continue;
        float3 o=b.local(p-b.centre.xyz),v=b.local(d);
        float3 r=b.radii();
        float t=0.;
        if(b.centre.w==2.) {
            o/=r;
            v/=r;
            float a=dot(v,v),h=dot(o,v),c=dot(o,o)-1.;
            float disc=h*h-a*c;
            if(disc<0.||h>sqrt(max(0.,disc))) continue;
            t=(-h-sqrt(max(0.,disc)))/max(1.e-16,a);
        } else {
            float3 inv=1./select(abs(v)<1.e-8,float3(1.e-8),v);
            float3 nearT=(-r-o)*inv,farT=(r-o)*inv;
            float3 low=min(nearT,farT),high=max(nearT,farT);
            t=max(low.x,max(low.y,low.z));
            if(min(high.x,min(high.y,high.z))<max(t,.0001)) continue;
        }
        if(t<distance) {
            distance=max(t,0.);
            hit=j;
        }
    }
    return hit;
#endif
}
uint linkedCell(uint base,uint self,float3 p,float3 d) {
    float distance=1.e7;
    uint id=firstSurface(base,self,p,d,distance);
    if(id==miss||distance<=.0001) return miss;
    uint at=gridShape(base,id);
    SurfaceBound b=gridBound(at);
    float3 r=b.local(p+d*distance-b.centre.xyz)/b.radii();
    uint face=gridFace(r);
    // A ray leaving an opaque shell has reached the inside of a blocker.
    // Its outward-facing stored value must never be returned through the solid.
    if(b.centre.w==2.) {
        if(dot(b.local(d)/b.radii(),r)>=0.) return miss;
        r/=max(.0001,abs(r[face/2u]));
    } else if(b.local(d)[face/2u]*r[face/2u]>=0.) return miss;
    uint info=diffuseData[at+24u+face];
    uint2 size=gridSize(info);
    float2 uv=gridUV(r,face);
    uint2 xy=b.centre.w==2.?uint2(uv*(float2(size)-1.)+.5):min(uint2(uv*float2(size)),size-1u);
    return (info&65535u)+xy.x+xy.y*size.x;
}

float3 pointIrradiance(uint base,uint self,float3 p,float3 n,float4 pos,float4 power,uint spot) {
    float3 delta=pos.xyz-p;
    float d2=dot(delta,delta);
    if(d2<1.e-8||dot(delta,n)<=0.||!any(power.xyz>0.)||(pos.w>0.&&d2>=pos.w)) return 0.;
    float distance=sqrt(d2);
    float3 axis=delta/distance;
    float weight=1.;
    if(pos.w>0.) {
        float a=d2/pos.w;
        weight=1.-a*a;
    }
    if(spot!=0u) {
        float4 cone=gridVector(spot);
        if(cone.w> -1.) {
            float3 ramp=gridRGB(spot+4u);
            float3 chord=axis+cone.xyz;
            weight*=saturate(ramp.z>0.?(ramp.y-dot(chord,chord))*ramp.z:
                                       (dot(-axis,cone.xyz)-cone.w)*ramp.x);
        }
    }
    if(weight<=0.||firstSurface(base,self,p,axis,distance)!=miss) return 0.;
    return power.xyz*(weight*weight*dot(n,axis)*inversePi/max(power.w,d2));
}

float3 meshIrradiance(uint base,uint self,float3 p,float3 n,uint emitter,uint count) {
    if(self==emitter) return 0.;
    uint at=gridShape(base,emitter);
    SurfaceBound b=gridBound(at);
    uint k=diffuseData[at+19u];
    float4 emission=gridVector(at+20u);
    float3 r=b.radii();
    uint u=(k+1u)%3u,v=(k+2u)%3u;
    float side=dot((p-b.centre.xyz),gridVector(at+4u+4u*k).xyz);
    if(side*emission.w<0.) return 0.;
    float projected=abs(side)-r[k];
    if(projected<=0.) return 0.;
    float area=4.*r[u]*r[v]/float(count);
    float sum=0.;
    [loop] for(uint i=0u;i<count;++i) {
        float3 offset=0.;
        offset[k]=side<0.?-1.:1.;
        offset[u]=(float(i)+.5)*2./float(count)-1.;
        offset[v]=(float((i*5u)%count)+.5)*2./float(count)-1.;
        float3 delta=b.centre.xyz+b.world(r*offset)-p;
        float d2=dot(delta,delta);
        if(dot(n,delta)<=0.||d2<1.e-7) continue;
        float distance=sqrt(d2);
        float3 d=delta/distance;
        distance-=.0003;
        uint hit=firstSurface(base,self,p,d,distance);
        if(hit==miss||hit==emitter)
            sum+=dot(n,d)*projected*rsqrt(d2)*area/(3.14159265*d2+area);
    }
    return emission.xyz*sum;
}

[numthreads(64,1,1)]
void captureDiffuse(uint3 groupThread:SV_DispatchThreadID) {
    uint base=uint(-frame.bounce.w);
    uint cell=groupThread.x;
    if(cell>=diffuseData[base+1u]) return;
    uint tile=diffuseData[diffuseData[base+4u]+cell/16u];
    uint id=tile/6u,face=tile%6u,k=face/2u;
    uint at=gridShape(base,id);
    SurfaceBound b=gridBound(at);
    uint info=diffuseData[at+24u+face];
    uint index=cell-(info&65535u);
    uint2 size=gridSize(info);
    float2 coord=float2(index%size.x,index/size.x);
    // Duplicate the perimeter samples of a curved chart on its neighbours.
    // Matching positions, normals and ray sets make both edge values equal.
    float2 xy=b.centre.w==2.?coord*2./(float2(size)-1.)-1.:(coord+.5)*2./float2(size)-1.;
    float3 n0=0.;
    n0[k]=(face&1u)!=0u?-1.:1.;
    float3 local=n0;
    local[(k+1u)%3u]=xy.x;
    local[(k+2u)%3u]=xy.y;
    if(b.centre.w==2.) {
        local=normalize(local);
        n0=normalize(local/b.radii());
    }
    float3 n=normalize(b.world(n0));
    float3 p=b.centre.xyz+b.world(local*b.radii())+.0003*n;
    float3 key=0.;
    float limit=1.e7;
    if(any(frame.radiance.rgb>0.)&&dot(n,frame.direction.xyz)>0.&&
       firstSurface(base,id,p,frame.direction.xyz,limit)==miss)
        key=frame.radiance.rgb*(dot(n,frame.direction.xyz)*inversePi);
    key+=pointIrradiance(base,id,p,n,float4(frame.pointPosition.xyz,0.),float4(frame.pointIntensity.xyz,.001),0u);
    [loop] for(uint j=0u;j<diffuseData[base+7u];++j) {
        uint light=8u+16u*j;
        key+=pointIrradiance(base,id,p,n,gridVector(light),gridVector(light+4u),light+8u);
    }
    uint samples=diffuseData[base+2u];
    float3 mesh=0.;
    [loop] for(uint e=0u;e<diffuseData[base+3u];++e)
        mesh+=meshIrradiance(base,id,p,n,diffuseData[base+12u+e],samples);
    uint slot=gridCell(base,cell);
    putRGB(slot,key+mesh);
    putRGB(slot+3u,mesh);
    putRGB(slot+6u,(key+mesh)*gridRGB(at+16u));
    // Cosine-weighted Fibonacci disk, fixed in world space. Pack two 16-bit
    // cell IDs per word. No frame-dependent jitter or stale lighting history.
    float3 t=normalize(cross(abs(n.y)<.98?float3(0,1,0):float3(1,0,0),n));
    float3 v=cross(n,t);
    uint links=diffuseData[base+6u]+cell*2u*samples;
    uint pair=0u;
    [loop] for(uint i=0u;i<4u*samples;++i) {
        float a=2.39996323*float(i);
        float z=(float(i)+.5)/float(4u*samples);
        float3 d=n*sqrt(1.-z)+(t*cos(a)+v*sin(a))*sqrt(z);
        uint indexHit=linkedCell(base,id,p,d);
        if((i&1u)==0u) pair=indexHit;
        else diffuseData[links+i/2u]=pair|(indexHit<<16u);
    }
}

[numthreads(64,1,1)]
void propagateDiffuse(uint3 groupThread:SV_DispatchThreadID) {
    uint base=uint(-frame.bounce.w);
    uint cell=groupThread.x;
    if(cell>=diffuseData[base+1u]) return;
    uint tile=diffuseData[diffuseData[base+4u]+cell/16u];
    uint at=gridShape(base,tile/6u);
    uint pairs=diffuseData[base+2u]*2u;
    uint links=diffuseData[base+6u]+cell*pairs;
#ifdef DIFFUSE_STEP
    const uint src=6u,dst=9u;
#else
    const uint src=9u,dst=6u;
#endif
    float3 sum=0.;
    [loop] for(uint i=0u;i<pairs;++i) {
        uint pair=diffuseData[links+i];
        uint a=pair&65535u,b=pair>>16u;
        if(a!=miss) sum+=gridRGB(gridCell(base,a)+src);
        if(b!=miss) sum+=gridRGB(gridCell(base,b)+src);
    }
    uint slot=gridCell(base,cell);
    sum/=float(2u*pairs);
    putRGB(slot+dst,(gridRGB(slot)+sum)*gridRGB(at+16u));
#ifndef DIFFUSE_STEP
    putRGB(slot+12u,sum);
#endif
}

// Filter only reflected radiance within each face. Preserve the visibility of
// the sampled emitter and keep the result of a fully blocked sample black.
[numthreads(64,1,1)]
void filterDiffuse(uint3 thread:SV_DispatchThreadID) {
    uint base=uint(-frame.bounce.w),cell=thread.x;
    if(cell>=diffuseData[base+1u]) return;
    uint tile=diffuseData[diffuseData[base+4u]+cell/16u];
    uint at=gridShape(base,tile/6u);
    uint info=diffuseData[at+24u+tile%6u];
    uint index=cell-(info&65535u);
    uint2 size=gridSize(info);
    int2 xy=int2(index%size.x,index/size.x);
    uint slot=gridCell(base,cell);
    float3 centre=gridRGB(slot+12u);
    float3 sum=0.;
    float weights=0.;
    if(asfloat(diffuseData[at+3u])!=2.&&any(centre>0.)) {
        [unroll] for(int y=-1;y<=1;++y)
            [unroll] for(int x=-1;x<=1;++x) {
                int2 pos=clamp(xy+int2(x,y),int2(0),int2(size)-1);
                uint adjacent=(info&65535u)+uint(pos.y)*size.x+uint(pos.x);
                float3 value=gridRGB(gridCell(base,adjacent)+12u);
                float weight=any(value>0.)?float((2-abs(x))*(2-abs(y))):0.;
                sum+=value*weight;
                weights+=weight;
            }
    }
    putRGB(slot+9u,gridRGB(slot+3u)+(weights>0.?sum/max(weights,1.):centre));
}
