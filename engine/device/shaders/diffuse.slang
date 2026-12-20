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

// Intersect a world or mesh-local ray without normalizing its transformed
// direction. Segment ends and the closest hit stay in world metres.
float3 inverseDirection(float3 d) {
    return 1./select(abs(d)<1.e-12,float3(1.e-12),d);
}
bool interval(float3 p,float3 inv,float3 lo,float3 hi,float limit,out float nearHit) {
    float3 a=(lo-p)*inv,b=(hi-p)*inv;
    float3 start=min(a,b),end=max(a,b);
    nearHit=max(start.x,max(start.y,start.z));
    return nearHit<limit && min(end.x,min(end.y,end.z))>=max(.0001,nearHit);
}
bool intersectsNode(uint node,float3 p,float3 inv,float limit) {
    float start;
    return interval(p,inv,gridRGB(node)-.00001,gridRGB(node+4u)+.00001,limit,start);
}
bool triangleHit(uint at,float3 o,float3 d,inout float distance) {
    float3 a=gridRGB(at),u=gridRGB(at+3u),v=gridRGB(at+6u);
    float3 h=cross(d,v),s=o-a,q=cross(s,u);
    float det=dot(u,h);
    if(abs(det)<1.e-12) return false;
    float3 t=float3(dot(s,h),dot(d,q),dot(v,q))/det;
    if(min(t.x,t.y)< -1.e-6 || t.x+t.y>1.000001 || !(t.z>.0001 && t.z<distance)) return false;
    distance=t.z;
    return true;
}
// All addresses in the triangle page exceed the reserved miss values.
uint meshIntersection(uint root,float3 o,float3 v,inout float distance,inout uint visits,uint budget) {
    float3 inv=inverseDirection(v);
    uint closest=0u;
    uint node=root,stop=diffuseData[root+3u];
    [loop] while(node<stop && visits<budget) {
        ++visits;
        uint skip=diffuseData[node+3u],triangles=diffuseData[node+7u];
        bool test=intersectsNode(node,o,inv,distance);
        uint first=node+8u;
        node=test && triangles==0u?first:skip;
        if(test) {
            [loop] for(uint j=0u;j<triangles;++j)
                if(triangleHit(first+9u*j,o,v,distance)) closest=first+9u*j;
        }
    }
    return node<stop?65534u:closest;
}

uint firstSurface(uint base,uint self,float3 p,float3 d,inout float distance) {
    if(!(distance>.0001)) return miss;
#ifdef DIFFUSE_QUERY
    RayDesc ray={p,.0001,d,distance};
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(diffuseScene,0,1,ray);
    while(q.Proceed()) {}
    if(q.CommittedStatus()==COMMITTED_TRIANGLE_HIT) {
        distance=q.CommittedRayT();
        return gridSlot(base,q.CommittedInstanceID());
    }
    return miss;
#else
    uint hit=miss;
    float3 worldInv=inverseDirection(d);
    uint top=diffuseData[base+9u],end=diffuseData[base+4u];
    uint visits=0u;
    uint budget=(diffuseData[base+10u]&4u)!=0u?1024u:256u;
    [loop] while(top<end && visits<budget) {
        ++visits;
        uint next=diffuseData[top+3u],leaf=diffuseData[top+7u];
        bool overlap=intersectsNode(top,p,worldInv,distance);
        top=overlap?top+8u:next;
        if(!overlap || leaf==0u) continue;
        uint id=leaf-1u,at=gridShape(base,id),root=diffuseData[at+31u];
        if(id==self && root==1u) continue;
        SurfaceBound b=gridBound(at+28u);
        float3 o=b.local(p-gridRGB(at)),v=b.local(d),inv=inverseDirection(v);
        float t;
        if(root==1u) {
            if(interval(o,inv,-b.radii(),b.radii(),distance,t)) {
                distance=max(t,0.);
                hit=id;
            }
            continue;
        }
        uint triangle=meshIntersection(root,o,v,distance,visits,budget);
        if(triangle==65534u) return 65534u;
        if(triangle!=0u) hit=id;
    }
    return top<end?65534u:hit;
#endif
}
uint linkedCell(uint base,uint self,float3 p,float3 d) {
    float distance=1.e7;
    uint id=firstSurface(base,self,p,d,distance);
    if(id>=miss-1u||distance<=.0001) return miss;
    uint at=gridShape(base,id);
    SurfaceBound b=gridBound(at);
    float3 r=b.local(p+d*distance-b.centre.xyz)/b.radii();
    uint face=gridFace(r);
    // A ray leaving an opaque shell has reached the inside of a blocker.
    // Its outward-facing stored value must never be returned through the solid.
    if((diffuseData[base+10u]&4u)!=0u && diffuseData[at+31u]>2u) {
        face=gridFace(b.local(-d));
    } else if(b.centre.w==2.) {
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

// Transform a triangle centroid and its area normal from mesh space.
// The inverse transpose gives the direction under non-uniform scaling.
float3 site(SurfaceBound b,SurfaceBound object,uint tri,out float3 normal,out float scale) {
    float3 u=gridRGB(tri+3u),v=gridRGB(tri+6u);
    float3 c=gridRGB(tri)+(u+v)/3.;
    float3 r=float3(length(object.x.xyz),length(object.y.xyz),length(object.z.xyz));
    float3 area=cross(u,v);
    float3 world=object.world(area);
    normal=world/max(length(world),1.e-20);
    scale=length(world)/max(length(area)*r.x*r.y*r.z,1.e-20);
    return b.centre.xyz+b.world(c/max(r,1.e-20));
}

float3 meshIrradiance(uint base,uint self,float3 p,float3 n,uint emitter,uint count,out float correction) {
    correction=1.;
    if(self==emitter) return 0.;
    uint at=gridShape(base,emitter);
    SurfaceBound b=gridBound(at);
    uint k=diffuseData[at+19u];
    float4 emission=gridVector(at+20u);
    float side=dot((p-b.centre.xyz),gridVector(at+4u+4u*k).xyz);
    if(side*emission.w<0.) return 0.;
    uint root=diffuseData[at+31u];
    if(root==2u) return 0.;
    if(root>2u && (diffuseData[base+10u]&4u)!=0u) {
        SurfaceBound object=gridBound(at+28u);
        float flux=0.;
        [loop] for(uint j=0u;j<2u;++j) {
            uint tri=diffuseData[root-3u+j];
            if(tri==0u) continue;
            float3 normal;
            float scale;
            float3 delta=site(b,object,tri,normal,scale)-p;
            float d2=dot(delta,delta);
            if(dot(n,delta)<=0.||d2<1.e-7) continue;
            float3 d=delta*rsqrt(d2);
            float area=.5*asfloat(diffuseData[root-1u])*scale;
            float distance=sqrt(d2)-.0003;
            if(firstSurface(base,self,p,d,distance)==miss)
                flux+=dot(n,d)*abs(dot(normal,d))*area/(3.14159265*d2+area);
        }
        return emission.xyz*flux;
    }
    float3 r=b.radii();
    uint u=(k+1u)%3u,v=(k+2u)%3u;
    float projected=abs(side)-r[k];
    if(projected<=0.) return 0.;
    float area=4.*r[u]*r[v]/float(count);
    float sum=0.,unoccluded=0.;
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
        float weight=dot(n,d)*projected*rsqrt(d2)*area/(3.14159265*d2+area);
        unoccluded+=weight;
        if(hit==miss||hit==emitter) sum+=weight;
    }
    // Use the same finite source at the camera on either side of a
    // mesh/analytic transition. The rays estimate its visible fraction.
    // Keep sampled incident radiance unchanged for subsequent bounces.
    if(unoccluded>1.e-12 && diffuseData[base+3u]==1u && (diffuseData[base+10u]&6u)==0u)
        correction=areaReturn(float3(1.),n,b.centre.xyz-p,projected,area*float(count)).x/unoccluded;
    return emission.xyz*sum;
}

// A sparse region has few cells but deep trees. Assign a whole group
// to one site so its light and hemisphere rays can run concurrently.
#ifdef DIFFUSE_WIDE
groupshared float3 sourceLight[10];
groupshared uint neighbours[16];
[numthreads(32,1,1)]
#else
[numthreads(64,1,1)]
#endif
void captureDiffuse(uint3 groupThread:SV_DispatchThreadID) {
    uint base=uint(-frame.bounce.w);
#ifdef DIFFUSE_WIDE
    uint cell=groupThread.x/32u,lane=groupThread.x%32u;
#else
    uint cell=groupThread.x;
    if(cell>=diffuseData[base+1u]) return;
#endif
    uint tile=diffuseData[diffuseData[base+4u]+cell];
    uint id=tile/6u,face=tile%6u,k=face/2u;
    uint at=gridShape(base,id);
    uint phase=diffuseData[base+11u]&7u;
    bool coarse=(diffuseData[base+10u]&4u)!=0u;
    SurfaceBound b=gridBound(at);
    uint info=diffuseData[at+24u+face];
    uint index=cell-(info&65535u);
    uint2 size=gridSize(info);
    float2 coord=float2(index%size.x,index/size.x);
    // Duplicate the perimeter samples of a curved chart on its neighbours.
    // Matching positions, normals and ray sets make both edge values equal.
    float2 xy=b.centre.w==2.?(coord*2.-(float2(size)-1.))/max(1.,float2(size)-1.):(coord+.5)*2./float2(size)-1.;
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
    // Project charts onto the actual mesh for non-convex receivers. An
    // opening has no outgoing surface. Never fill it with a proxy wall.
    uint root=diffuseData[at+31u];
    bool occupied=true;
    if(root>2u && b.centre.w!=2. && coarse) {
        uint tri=diffuseData[root-9u+face];
        if(tri==0u) tri=diffuseData[root-9u+(face^1u)];
        occupied=tri!=0u;
        if(occupied) {
            float3 normal;
            float scale;
            p=site(b,gridBound(at+28u),tri,normal,scale);
            n=dot(normal,n)<0.?-normal:normal;
            p+=n*.0003;
        }
    } else if(root>2u && b.centre.w!=2.) {
        SurfaceBound object=gridBound(at+28u);
        float3 o=object.local(p-b.centre.xyz);
        float3 v=object.local(-n);
        float depth=2.*b.radii()[k]+.001;
        uint visits=0u;
        uint tri=meshIntersection(root,o,v,depth,visits,256u);
        occupied=tri>65534u;
        if(occupied) {
            float3 normal=cross(gridRGB(tri+3u),gridRGB(tri+6u));
            float3 world=normalize(object.world(normal));
            p-=n*depth;
            n=dot(world,n)<0.?-world:world;
            p+=n*.0003;
        }
    }
    uint samples=diffuseData[base+2u];
    uint slot=gridCell(base,cell);
    float3 key=0.,mesh=0.;
    float limit=1.e7,correction=1.;
#ifdef DIFFUSE_WIDE
    float3 contribution=0.;
    if(lane==0u) {
        if(any(frame.radiance.rgb>0.)&&dot(n,frame.direction.xyz)>0.&&
           firstSurface(base,id,p,frame.direction.xyz,limit)==miss)
            contribution=frame.radiance.rgb*(dot(n,frame.direction.xyz)*inversePi);
    } else if(lane==1u) {
        contribution=pointIrradiance(base,id,p,n,float4(frame.pointPosition.xyz,0.),float4(frame.pointIntensity.xyz,.001),0u);
    } else if(lane<2u+diffuseData[base+7u]) {
        uint light=diffuseData[base+30u+lane];
        contribution=pointIrradiance(base,id,p,n,gridVector(light),gridVector(light+4u),light+8u);
    } else if(lane>=6u && lane<6u+diffuseData[base+3u]) {
        contribution=meshIrradiance(base,id,p,n,diffuseData[base+6u+lane],samples,correction);
    }
    if(lane<10u) sourceLight[lane]=occupied?contribution:float3(0.);
#else
    if(any(frame.radiance.rgb>0.)&&dot(n,frame.direction.xyz)>0.&&
       firstSurface(base,id,p,frame.direction.xyz,limit)==miss)
        key=frame.radiance.rgb*(dot(n,frame.direction.xyz)*inversePi);
    key+=pointIrradiance(base,id,p,n,float4(frame.pointPosition.xyz,0.),float4(frame.pointIntensity.xyz,.001),0u);
    [loop] for(uint j=0u;j<diffuseData[base+7u];++j) {
        uint light=diffuseData[base+32u+j];
        key+=pointIrradiance(base,id,p,n,gridVector(light),gridVector(light+4u),light+8u);
    }
    [loop] for(uint e=0u;e<diffuseData[base+3u];++e)
        mesh+=meshIrradiance(base,id,p,n,diffuseData[base+12u+e],samples,correction);
    if(!occupied) {
        key=0.;
        mesh=0.;
    }
    putRGB(slot,key+mesh);
    putRGB(slot+3u,mesh*correction);
    putRGB(slot+6u,(key+mesh)*gridRGB(at+16u));
#endif
    // Keep the original world-space disk for the single-frame solve. With
    // history, rotate its axes with the receiver. A turning draw no longer
    // changes all its rays when its normal crosses a world-axis pole.
    float3 axis=abs(n.y)<.98?float3(0,1,0):float3(1,0,0);
    if(diffuseData[base+23u]!=0u) {
        float3 localAxis=abs(dot(b.y.xyz,n))<.98?b.y.xyz:b.x.xyz;
        if(abs(dot(localAxis,n))<.99999 && dot(localAxis,localAxis)>.99) axis=localAxis;
    }
    float3 t=normalize(cross(axis,n));
    float3 v=cross(n,t);
    uint links=diffuseData[base+6u]+cell*2u*samples;
    uint begin=phase==0u?0u:(phase-1u)*samples;
    uint end=phase==0u?4u*samples:begin+samples;
#ifdef DIFFUSE_WIDE
    uint i=lane-10u;
    if(i>=begin && i<end) {
#else
    uint pair=0u;
    [loop] for(uint i=begin;i<end;++i) {
#endif
        float a=2.39996323*float(i);
        float z=(float(i)+.5)/float(4u*samples);
        float3 d=n*sqrt(1.-z)+(t*cos(a)+v*sin(a))*sqrt(z);
        uint indexHit=occupied?linkedCell(base,id,p,d):miss;
#ifdef DIFFUSE_WIDE
        neighbours[i]=indexHit;
    }
    GroupMemoryBarrierWithGroupSync();
    if(lane==0u) {
        [unroll] for(uint j=0u;j<6u;++j) key+=sourceLight[j];
        [unroll] for(uint j=6u;j<10u;++j) mesh+=sourceLight[j];
        putRGB(slot,key+mesh);
        putRGB(slot+3u,mesh);
        putRGB(slot+6u,(key+mesh)*gridRGB(at+16u));
    }
    uint first=lane*2u;
    if(first>=begin && first<end)
        diffuseData[links+lane]=neighbours[first]|(neighbours[first+1u]<<16u);
#else
        if((i&1u)==0u) pair=indexHit;
        else diffuseData[links+i/2u]=pair|(indexHit<<16u);
    }
#endif
}

[numthreads(64,1,1)]
void propagateDiffuse(uint3 groupThread:SV_DispatchThreadID) {
    uint base=uint(-frame.bounce.w);
    uint cell=groupThread.x;
    if(cell>=diffuseData[base+1u]) return;
    uint tile=diffuseData[diffuseData[base+4u]+cell];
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

// One thread owns each cell across this dispatch. The queue orders the
// previous filter and its camera reads before the next write to this slot.
// Store demodulated RGB before receiver albedo, exposure and analytic contact.
float3 followReceiver(uint base,uint cell,uint at,uint identity,float3 value) {
    uint address=diffuseData[base+23u]+4u*cell;
    uint source=diffuseData[at+30u];
    bool valid=cell<diffuseData[base+27u] && diffuseData[at+44u]==0u;
    uint age=0u;
    bool fits=all(value>=0.) && all(value<=65504.);
    if(valid && fits && diffuseData[address]==source && diffuseData[address+1u]==identity) {
        uint rg=diffuseData[address+2u],ba=diffuseData[address+3u];
        float3 prior=float3(f16tof32(rg&65535u),f16tof32(rg>>16u),f16tof32(ba&65535u));
        float3 magnitude=max(value,prior);
        float peak=max(magnitude.x,max(magnitude.y,magnitude.z));
        // A single visibility change may persist until the same quarter of
        // links is refreshed. Give isolated jumps one ray's weight for that
        // cycle, then admit sustained lighting changes at one quarter a frame.
        if(any(abs(value-prior)>.25*peak)) age=min(5u,(ba>>16u)+1u);
        float blend=age>0u && age<=4u ? 1./32. : .25;
        // A measured zero in the analytic path also gates the direct term.
        // Never reopen a sealed receiver using a previous reflected sample.
        if((identity&0x80000000u)==0u || any(value>0.))
            value=lerp(prior,value,blend);
    }
    // Out-of-range radiance draws unmodified and cannot poison the next
    // estimate. UINT_MAX is outside the scene's zero-based draw ID range.
    diffuseData[address]=fits?source:0xffffffffu;
    diffuseData[address+1u]=identity;
    if(fits) {
        diffuseData[address+2u]=f32tof16(value.r)|(f32tof16(value.g)<<16u);
        diffuseData[address+3u]=f32tof16(value.b)|(age<<16u);
    }
    return value;
}

// Filter only reflected radiance within each face. Preserve the visibility of
// the sampled emitter and keep the result of a fully blocked sample black.
[numthreads(64,1,1)]
void filterDiffuse(uint3 thread:SV_DispatchThreadID) {
    uint base=uint(-frame.bounce.w),cell=thread.x;
    if(cell>=diffuseData[base+1u]) return;
    uint tile=diffuseData[diffuseData[base+4u]+cell];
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
    // Round charts share a perimeter. Filter in direction space, crossing the
    // cube face at edges, so a change of dominant normal cannot open a seam.
    if(asfloat(diffuseData[at+3u])==2. && any(size>1u)) {
        uint face=tile%6u,k=face/2u;
        float3 c=0.;
        c[k]=(face&1u)!=0u?-1.:1.;
        float2 uv=(float2(xy)*2.-(float2(size)-1.))/max(1.,float2(size)-1.);
        c[(k+1u)%3u]=uv.x;
        c[(k+2u)%3u]=uv.y;
        float3 n=normalize(c);
        float3 t=normalize(cross(abs(n.y)>.9?float3(1,0,0):float3(0,1,0),n));
        float3 b=cross(n,t);
        [loop] for(int j=0;j<25;++j) {
            float2 s=float2(j%5-2,j/5-2);
            float3 q=n+.14*(s.x*t+s.y*b);
            uint other=gridFace(q);
            uint desc=diffuseData[at+24u+other];
            uint2 dims=gridSize(desc);
            uint2 pos=uint2(gridUV(q/abs(q[other/2u]),other)*(float2(dims)-1.)+.5);
            float f=1./(1.+.4*dot(s,s));
            sum+=f*gridRGB(gridCell(base,(desc&65535u)+pos.x+pos.y*dims.x)+12u);
            weights+=f;
        }
    }
    float3 direct=(diffuseData[base+10u]&2u)!=0u?float3(0.):gridRGB(slot+3u);
    float3 value=direct+(weights>0.?sum/max(weights,1.):centre);
    [branch] if(diffuseData[base+23u]!=0u) {
        // Exact chart identity, separate from the full-width source draw ID.
        // 64 x 64 maximum, six faces, two-bit kind, one analytic-light bit.
        uint identity=index|((tile%6u)<<12u)|(size.x<<15u)|(size.y<<22u)|
                      (uint(asfloat(diffuseData[at+3u]))<<29u)|((diffuseData[base+10u]&2u)<<30u);
        value=followReceiver(base,cell,at,identity,value);
    }
    putRGB(slot+9u,value);
}
