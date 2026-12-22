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

#ifdef DIFFUSE_FIELD
// The closest surface with its outward normal. Back is set when the ray meets a surface from
// behind, or starts inside a closed box.
uint fieldTrace(uint base,float3 p,float3 d,inout float distance,out float3 normal,out bool back) {
    normal=-d;
    back=false;
    uint hit=miss,visits=0u;
    float3 worldInv=inverseDirection(d);
    uint top=diffuseData[base+9u],end=diffuseData[base+4u];
    [loop] while(top<end && visits<1024u) {
        ++visits;
        uint next=diffuseData[top+3u],leaf=diffuseData[top+7u];
        bool overlap=intersectsNode(top,p,worldInv,distance);
        top=overlap?top+8u:next;
        if(!overlap || leaf==0u) continue;
        uint id=leaf-1u,at=gridShape(base,id),root=diffuseData[at+31u];
        SurfaceBound b=gridBound(at+28u);
        float3 o=b.local(p-gridRGB(at)),v=b.local(d),inv=inverseDirection(v);
        if(root==1u) {
            float t;
            if(interval(o,inv,-b.radii(),b.radii(),distance,t)) {
                float3 lo=(-b.radii()-o)*inv,hi=(b.radii()-o)*inv,entry=min(lo,hi),leave=max(lo,hi);
                bool within=t<-.001;
                float gone=min(leave.x,min(leave.y,leave.z));
                if(within && gone>=distance) continue;
                distance=within?gone:max(t,0.);
                hit=id;
                back=within;
                uint k=within?(leave.x<=min(leave.y,leave.z)?0u:(leave.y<=leave.z?1u:2u)):
                              (entry.x>=max(entry.y,entry.z)?0u:(entry.y>=entry.z?1u:2u));
                float3 local=0.;
                local[k]=(v[k]>0.)==within?1.:-1.;
                normal=normalize(b.world(local));
            }
            continue;
        }
        uint tri=meshIntersection(root,o,v,distance,visits,1024u);
        if(tri==65534u) break;
        if(tri!=0u) {
            hit=id;
            normal=normalize(b.world(cross(gridRGB(tri+3u),gridRGB(tri+6u))));
            back=dot(normal,d)>0.;
        }
    }
    return hit;
}
static const uint fieldRays=32u;
// One point on an emitter's broad face. Returns its mean light over the probe's sphere.
float3 fieldEmitter(uint base,uint emitter,float3 p,float2 xi,out float3 d) {
    uint at=gridShape(base,emitter),k=diffuseData[at+19u],u=(k+1u)%3u,v=(k+2u)%3u;
    SurfaceBound b=gridBound(at);
    float4 emission=gridVector(at+20u);
    float3 r=b.radii(),offset=0.;
    float side=dot(p-b.centre.xyz,gridVector(at+4u+4u*k).xyz),projected=abs(side)-r[k];
    d=float3(0.,1.,0.);
    if(side*emission.w<0.||projected<=0.) return 0.;
    offset[k]=side<0.?-1.:1.;
    offset[u]=2.*xi.x-1.;
    offset[v]=2.*xi.y-1.;
    float3 delta=b.centre.xyz+b.world(r*offset)-p;
    float d2=dot(delta,delta),distance=sqrt(d2);
    d=delta/max(distance,1.e-6);
    float area=4.*r[u]*r[v];
    uint root=diffuseData[at+31u];
    if(root>2u) {
        // A small glow in a large part shines with its own area, not with its box.
        SurfaceBound object=gridBound(at+28u);
        float2 h=float2(object.radii()[u],object.radii()[v]);
        area*=saturate(asfloat(diffuseData[root-1u])*(emission.w!=0.?1.:.5)/max(4.*h.x*h.y,1.e-12));
    }
    distance-=.0003;
    uint hit=firstSurface(base,miss,p,d,distance);
    if(hit!=miss&&hit!=emitter) return 0.;
    float solid=area*projected/max(d2*sqrt(d2),1.e-9);
    return emission.xyz*(solid/(12.5663706+2.*solid));
}
groupshared float4 fieldSums[fieldRays*4u];
groupshared float2 fieldShares[fieldRays];
groupshared float4 fieldHits[fieldRays];
groupshared float3 fieldEmitted[fieldRays],fieldTowards[fieldRays];
groupshared float3 fieldWays[fieldRays];
groupshared uint fieldBacks[fieldRays];
// Three 9-bit mantissas and a shared exponent.
uint fieldPack(float3 v) {
    v=clamp(v,0.,65000.);
    float top=max(v.x,max(v.y,v.z));
    if(top<1.e-5) return 0u;
    int e=clamp(int(floor(log2(top)))+16,0,31);
    float scale=exp2(float(24-e));
    uint3 m=min(uint3(v*scale+.5),511u);
    return m.x|(m.y<<9u)|(m.z<<18u)|(uint(e)<<27u);
}
float3 fieldUnpack(uint w) {
    return float3(float(w&511u),float((w>>9u)&511u),float((w>>18u)&511u))*exp2(float(w>>27u)-24.);
}
uint2 halves(float4 v) { return uint2(f32tof16(v.x)|(f32tof16(v.y)<<16u),f32tof16(v.z)|(f32tof16(v.w)<<16u)); }
[numthreads(fieldRays,1,1)]
void captureField(uint3 group:SV_GroupID,uint lane:SV_GroupIndex) {
    uint base=uint(-frame.bounce.w);
    uint index=diffuseData[base+1u]+group.x,level=index/fieldProbes;
    int3 wrapped=int3(int(index&15u),int((index>>8u)&7u),int((index>>4u)&15u));
    int3 origin=fieldOrigin(base,level);
    int3 cell=origin+((wrapped-origin)&(fieldSize-1));
    float s=fieldSpacing(base,level);
    uint slot=fieldSlot(base,level,cell),key=fieldKey(base,cell);
    // Bits 0 to 15 count the updates and bits 16 to 18 the steps of a new probe.
    bool known=diffuseData[slot]==key;
    uint age=known?diffuseData[slot+1u]&65535u:0u,steps=known&&age<64u?(diffuseData[slot+1u]>>16u)&7u:0u;
    float3 moved=known?fieldStep(slot,s):0.,p=(float3(cell)+fieldShift)*s+moved;

    // Each update renews one ray in every block of 4x2 texels, in an order that spreads them out.
    static const uint2 turns[8]={uint2(0,0),uint2(2,1),uint2(1,1),uint2(3,0),uint2(2,0),uint2(0,1),uint2(3,1),uint2(1,0)};
    uint2 texel=uint2((lane&3u)*4u,(lane>>2u)*2u)+turns[(age+level)&7u];
    uint ray=texel.x+16u*texel.y;
    float3 d=octahedron((float2(texel)+.5)/16.);
    float distance=1.e5;
    float3 n,light=0.;
    bool back;
    uint emitters=diffuseData[base+3u];
    uint id=fieldTrace(base,p,d,distance,n,back);
    if(id!=miss && !back) {
        uint at=gridShape(base,id);
        float3 hit=p+d*distance+n*.003;
        FieldLight field=fieldLight(base,hit,n,-d);
        uint sky=diffuseData[base+23u]+4u;
        float3 distant=gridRGB(sky)+gridRGB(sky+4u)*n.x+gridRGB(sky+8u)*n.y+gridRGB(sky+12u)*n.z;
        float3 arriving=field.bounce+field.sky*(max(distant,0.)*frame.reserved[0].w+frame.ambientExposure.rgb);
        float limit=1.e5;
        if(any(frame.radiance.rgb>0.)&&dot(n,frame.direction.xyz)>0.&&
           firstSurface(base,miss,hit,frame.direction.xyz,limit)==miss)
            arriving+=frame.radiance.rgb*(dot(n,frame.direction.xyz)*inversePi);
        arriving+=pointIrradiance(base,miss,hit,n,float4(frame.pointPosition.xyz,0.),float4(frame.pointIntensity.xyz,.001),0u);
        [loop] for(uint j=0u;j<diffuseData[base+7u];++j) {
            uint source=diffuseData[base+32u+j];
            arriving+=pointIrradiance(base,miss,hit,n,gridVector(source),gridVector(source+4u),source+8u);
        }
        light=arriving*gridRGB(at+16u);
        bool sampled=false;
        [loop] for(uint k=0u;k<emitters;++k) sampled=sampled||diffuseData[base+12u+k]==id;
        if(!sampled) light+=gridRGB(at+20u);
    }
    fieldEmitted[lane]=0.;
    fieldTowards[lane]=d;
    if(emitters!=0u) {
        // The same points on each emitter every time.
        uint samples=fieldRays/emitters,which=lane/samples,i=lane%samples;
        if(which<emitters) {
            float2 xi=float2((float(i)+.5)/float(samples),frac(float(i)*.61803399+.5/float(samples)));
            fieldEmitted[lane]=fieldEmitter(base,diffuseData[base+12u+which],p,xi,fieldTowards[lane])/float(samples);
        }
    }
    fieldHits[lane]=float4(light,distance);
    fieldWays[lane]=d;
    fieldBacks[lane]=back?1u:0u;
    GroupMemoryBarrierWithGroupSync();

    float2 facing=octahedral(dot(n,d)>0.?-n:n);
    uint2 normal=uint2(facing*255.+.5);
    diffuseData[slot+10u+ray]=id==miss?fieldOpenSky:(f32tof16(distance)|(normal.x<<16u)|(normal.y<<24u));
    diffuseData[slot+267u+ray]=fieldPack(light);
    AllMemoryBarrierWithGroupSync();

    // Sum all 256 directions, eight in each lane. A new probe counts only those it has.
    uint rounds=min(age+1u,8u);
    float4 sums[4]={float4(0.),float4(0.),float4(0.),float4(0.)};
    float share=0.;
    [loop] for(uint part=0u;part<8u;++part) {
        uint2 at=uint2((lane&3u)*4u,(lane>>2u)*2u)+turns[part];
        if(((age+level-part)&7u)>=rounds) continue;
        uint k=at.x+16u*at.y;
        float2 e=(float2(at)+.5)/8.-1.;
        float3 raw=float3(e,1.-abs(e.x)-abs(e.y)),way=octahedron((float2(at)+.5)/16.);
        if(raw.z<0.) raw.xy=(1.-abs(raw.yx))*select(raw.xy>=0.,float2(1.),float2(-1.));
        float w=pow(dot(raw,raw),-1.5);
        float4 value=w*float4(fieldUnpack(diffuseData[slot+267u+k]),diffuseData[slot+10u+k]==fieldOpenSky?1.:0.);
        sums[0]+=value;
        sums[1]+=value*way.x;
        sums[2]+=value*way.y;
        sums[3]+=value*way.z;
        share+=w;
    }
    [unroll] for(uint m=0u;m<4u;++m) fieldSums[4u*lane+m]=sums[m];
    fieldShares[lane]=float2(share,0.);
    GroupMemoryBarrierWithGroupSync();
    if(lane!=0u) return;
    float3 mean=0.,x=0.,y=0.,w=0.;
    float4 open=0.;
    float whole=0.;
    uint backs=0u,nearest=0u,out=0u;
    float close=1.e5,exit=1.e5;
    [loop] for(uint i=0u;i<fieldRays;++i) {
        float4 a=fieldSums[4u*i],b=fieldSums[4u*i+1u],c=fieldSums[4u*i+2u],e=fieldSums[4u*i+3u];
        mean+=a.rgb; x+=b.rgb; y+=c.rgb; w+=e.rgb;
        open+=float4(a.a,b.a,c.a,e.a);
        whole+=fieldShares[i].x;
        backs+=fieldBacks[i];
        if(fieldBacks[i]!=0u) { if(fieldHits[i].w<exit) { exit=fieldHits[i].w; out=i; } }
        else if(fieldHits[i].w<close) { close=fieldHits[i].w; nearest=i; }
    }
    whole=1./max(whole,1.e-6);
    mean*=whole; x*=whole; y*=whole; w*=whole; open*=whole;
    [loop] for(uint j=0u;j<fieldRays;++j) {
        mean+=fieldEmitted[j];
        x+=fieldEmitted[j]*fieldTowards[j].x;
        y+=fieldEmitted[j]*fieldTowards[j].y;
        w+=fieldEmitted[j]*fieldTowards[j].z;
    }
    uint2 h0=halves(float4(mean,x.x)),h1=halves(float4(x.yz,y.xy)),h2=halves(float4(y.z,w)),h3=halves(open);
    diffuseData[slot]=key;
    // Step out of a solid through its nearest side, or away from a surface that is too close.
    bool solid=backs>fieldRays/4u;
    float3 next=moved;
    if(solid) next+=fieldWays[out]*(exit+.1*s);
    else if(close<.1*s) next-=fieldWays[nearest]*(.1*s-close);
    bool step=steps<4u&&(solid||age<8u)&&all(abs(next)<.45*s)&&any(next!=moved);
    if(!step) next=moved;
    uint3 code=uint3(next*(1024./s)+512.5);
    diffuseData[slot+266u]=code.x|(code.y<<10u)|(code.z<<20u);
    // From its new place it has seen nothing yet.
    if(step) { diffuseData[slot+1u]=(steps+1u)<<16u; return; }
    diffuseData[slot+2u]=h0.x;
    diffuseData[slot+3u]=h0.y;
    diffuseData[slot+4u]=h1.x;
    diffuseData[slot+5u]=h1.y;
    diffuseData[slot+6u]=h2.x;
    diffuseData[slot+7u]=h2.y;
    diffuseData[slot+8u]=h3.x;
    diffuseData[slot+9u]=h3.y;
    diffuseData[slot+1u]=(age<65535u?age+1u:65528u)|(steps<<16u)|(solid?1u<<31u:0u);
}
#endif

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
    // Cosine-weighted Fibonacci disk, fixed in world space. Pack two 16-bit
    // cell IDs per word. No frame-dependent jitter or stale lighting history.
    float3 t=normalize(cross(abs(n.y)<.98?float3(0,1,0):float3(1,0,0),n));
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
    putRGB(slot+9u,direct+(weights>0.?sum/max(weights,1.):centre));
}
