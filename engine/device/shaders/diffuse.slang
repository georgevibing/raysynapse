// SPDX-License-Identifier: MIT
#include "types.slang"
#include "constants.slang"
[[vk::binding(1,0)]] RWStructuredBuffer<uint> diffuseData : register(u0);
#if defined(SKY) || defined(WEATHER)
#define CLOUD_SHADE 1
[[vk::binding(2,0)]] StructuredBuffer<uint2> cloudMap : register(t1);
#endif
#define DIFFUSE_CAPTURE 1
#include "diffuse-grid.slang"
#include "cloud-shade.slang"
#ifdef CLOUD_SHADE
// A cell of a wide ground is larger than a cloud, and has one light. Its sun is that of its place nearest to the camera.
float3 nearEye(SurfaceBound b,uint k,uint2 size,float3 p) {
    float3 reach=b.radii();
    reach[k]=0.;
    reach[(k+1u)%3u]/=float(size.x);
    reach[(k+2u)%3u]/=float(size.y);
    return p+b.world(clamp(b.local(frame.eyeTime.xyz-p),-reach,reach));
}
#endif
#ifdef FIELD_QUERY
#define DIFFUSE_QUERY 1
// The same indexed triangles as the BLAS. A render::Vertex starts with position.
StructuredBuffer<float4> fieldVertices : register(t2);
StructuredBuffer<uint> fieldIndices : register(t3);
#endif
#ifdef DIFFUSE_QUERY
RaytracingAccelerationStructure diffuseScene : register(t0);
#endif

#include "diffuse-rays.slang"

static const float inversePi=.31830988618;
void putRGB(uint at,float3 v) {
    uint3 bits=asuint(v);
    diffuseData[at]=bits.x;
    diffuseData[at+1u]=bits.y;
    diffuseData[at+2u]=bits.z;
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
    } else {
        // A sheet has no rim. A ray meets the side that looks at it.
        float3 v=b.local(d);
        r=select(b.radii()<.00011,select(v<0.,float3(2.),float3(-2.)),r);
        face=gridFace(r);
        if(v[face/2u]*r[face/2u]>=0.) return miss;
    }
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
    if(weight<=0.||!reachesLight(base,self,p,axis,distance)) return 0.;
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
            if(reachesLight(base,self,p,d,distance))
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
#include "field-solid.slang"
// A workgroup barrier in captureField cannot order reads of neighbours.
// Freeze the selected slots at the start of each pass, even during warmup.
[numthreads(64,1,1)]
void snapshotField(uint3 group:SV_GroupID,uint lane:SV_GroupIndex) {
    uint base=uint(-frame.bounce.w);
    uint src=diffuseData[base+27u]+fieldStride*(fieldUpdateIndex(base,group.x));
    uint dst=fieldSnapshot(base)+fieldSnapshotStride*group.x;
    if(fieldReuseHits(base)) {
        // Leave the 256 plane words available for hit records. Ignore any
        // earlier key on the first pass, even after an interrupted refill.
        bool first=diffuseData[diffuseData[base+23u]+32u]==0u;
        if(lane<10u) diffuseData[dst+lane]=first?0u:diffuseData[src+lane];
        if(lane==10u) {
            // A step can reset the directions yet round back to the same
            // origin. Keep the geometry of the completed phases there.
            uint age=first?0u:(diffuseData[src+1u]&65535u);
            uint centre=512u|(512u<<10u)|(512u<<20u);
            uint pose=fieldHitLayout|(first?centre:diffuseData[src+266u]);
            uint shape=first?0u:diffuseData[src+526u];
            if(age<8u) {
                pose|=fieldPartialSweep;
                uint previous=first?0u:diffuseData[dst+266u];
                shape=fieldHitPrefix(previous,first?0u:diffuseData[dst+267u],pose,age);
            }
            diffuseData[dst+266u]=pose;
            diffuseData[dst+267u]=shape;
        }
    } else {
        [unroll] for(uint j=0u;j<256u;j+=64u)
            diffuseData[dst+j+lane]=diffuseData[src+j+lane];
        if(lane<12u) diffuseData[dst+256u+lane]=diffuseData[src+(lane==11u?526u:256u+lane)];
    }
}

// One point on an emitter's broad face. Returns its mean light over the probe's sphere. Most lamps
// are small and far away. Where one cannot add as much as faint, in any colour, nobody could see
// its shadow either and no ray looks for one.
float3 fieldEmitter(uint base,uint emitter,float3 p,float2 xi,float3 faint,out float3 d) {
    float distance,solid;
    float3 light=emitterPoint(base,emitter,p,xi,d,distance,solid);
    if(solid<=0.) return 0.;
    light*=solid/(12.5663706+2.*solid);
    if(all(light<=faint)) return light;
    uint hit=firstSurface(base,miss,p,d,distance);
    return hit!=miss&&hit!=emitter?float3(0.):light;
}
groupshared float4 fieldSums[fieldRays*7u];
groupshared float fieldShares[fieldRays];
groupshared float4 fieldHits[fieldRays];
groupshared float3 fieldEmitted[fieldRays],fieldTowards[fieldRays];
groupshared float3 fieldWays[fieldRays];
groupshared uint fieldBacks[fieldRays];
groupshared uint fieldAsked[fieldRays]; // Texels of each block that need a ray besides its turn.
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
uint2 halves(float4 v) { return uint2(f32tof16(v.x)|(f32tof16(v.y)<<16u),f32tof16(v.z)|(f32tof16(v.w)<<16u)); }
// Things that moved lately, as boxes around all the places they had. The words behind word 23 of the
// header hold them from word 31 on: how many, then two corners of four words each.
uint fieldMovers(uint base,float3 p,float s) {
    uint info=diffuseData[base+23u],near=0u;
    [loop] for(uint i=0u;i<diffuseData[info+31u];++i) {
        float3 lo=gridRGB(info+32u+8u*i),hi=gridRGB(info+36u+8u*i);
        if(all(p>lo-2.*s) && all(p<hi+2.*s)) near|=1u<<i;
    }
    return near;
}
// Losing a mature probe to a moving solid can leave a surface lit by distant neighbours.
// Try a short exit before tracing this update. The swept bounds only choose a direction.
bool fieldEscape(uint base,uint movers,float3 p,float s,inout float3 moved) {
    uint info=diffuseData[base+23u];
    [loop] while(movers!=0u) {
        uint i=uint(firstbitlow(movers));
        movers&=movers-1u;
        float3 lo=p-gridRGB(info+32u+8u*i),hi=gridRGB(info+36u+8u*i)-p;
        float3 gap=min(lo,hi);
        if(any(gap<0.)) continue;
        uint axis=gap.x<=min(gap.y,gap.z)?0u:(gap.y<=gap.z?1u:2u);
        float3 d=0.;
        d[axis]=lo[axis]<hi[axis]?-1.:1.;
        float distance=s;
        float3 normal;
        bool back;
        uint hit=fieldTrace(base,p,d,distance,normal,back);
        if(!back || hit>=miss-1u) continue;
        if(diffuseData[gridShape(base,hit)+31u]!=1u) continue; // Only a closed box proves containment.
        // Test the position that fieldStep will decode, including its rounding.
        float3 next=round((moved+d*(distance+.1*s))*(1024./s))*(s/1024.);
        if(any(abs(next)>=.45*s)) continue;
        // Looking back must reach the same face without crossing another surface.
        float margin=dot(next-moved,d)-distance,limit=margin+.002;
        uint other=firstSurface(base,miss,p+(next-moved),-d,limit);
        if(other!=hit || abs(limit-margin)>.001) continue;

        moved=next;
        return true;
    }
    return false;
}

bool fieldMeets(uint base,uint movers,float3 p,float3 d) {
    uint info=diffuseData[base+23u];
    float3 inv=inverseDirection(d);
    [loop] while(movers!=0u) {
        uint i=uint(firstbitlow(movers));
        movers&=movers-1u;
        float start;
        if(interval(p,inv,gridRGB(info+32u+8u*i),gridRGB(info+36u+8u*i),1.e5,start)) return true;
    }
    return false;
}
[numthreads(fieldRays,1,1)]
void captureField(uint3 group:SV_GroupID,uint lane:SV_GroupIndex) {
    uint base=uint(-frame.bounce.w);
    uint index=fieldUpdateIndex(base,group.x),level=index/fieldProbes;
    int3 wrapped=int3(int(index&15u),int((index>>8u)&7u),int((index>>4u)&15u));
    int3 origin=fieldOrigin(base,level);
    int3 cell=origin+((wrapped-origin)&(fieldSize-1));
    float s=fieldSpacing(base,level);
    uint slot=fieldSlot(base,level,cell),key=fieldKey(base,cell);
    // Bits 0 to 15 count the updates and bits 16 to 18 the steps of a new probe.
    uint snapshot=fieldSnapshot(base)+fieldSnapshotStride*group.x;
    bool reuse=fieldHasHits(base);
    // With no movers their first word is free. Only the next snapshot reads it,
    // across a dispatch barrier. Leave the panel translation index untouched.
    if(reuse && group.x==0u && lane==0u) diffuseData[diffuseData[base+23u]+32u]=1u;
    bool known=diffuseData[reuse?snapshot:slot]==key;
    uint previous=known?diffuseData[slot+1u]:0u;
    uint age=previous&65535u,steps=age<64u?(previous>>16u)&7u:0u;
    float3 moved=known?fieldStep(slot,s):0.,p=(float3(cell)+fieldShift)*s+moved;

    // Each update renews one ray in every block of 4x2 texels, in an order that spreads them out.
    static const uint2 turns[8]={uint2(0,0),uint2(2,1),uint2(1,1),uint2(3,0),uint2(2,0),uint2(0,1),uint2(3,1),uint2(1,0)};
    uint emitters=diffuseData[base+3u];
    // A thousandth of the light that this probe has. A new probe does not know that yet.
    float3 faint=age<8u?float3(0.):float3(fieldHalf(diffuseData[slot+2u]),fieldHalf(diffuseData[slot+3u]).x)/1024.;
    float3 d,n,light;
    float distance;
    bool back;
    // Rays at something that moves go every time. Beside new ones, old ones would still see it where
    // it was and draw specks. The lanes share these rays, then each takes its own turn.
    uint movers=known?fieldMovers(base,p,s):0u,asked=0u;
    // Keep the age only with a complete replacement for every stored direction.
    bool relocated=false;
    if(movers!=0u && age>=8u) relocated=fieldEscape(base,movers,p,s,moved);
    if(relocated) {
        p=(float3(cell)+fieldShift)*s+moved;
        asked=0xfeu; // Recompute all 256 directions from the new position.
    }
    [loop] for(uint more=1u;!relocated && movers!=0u && more<8u;++more) {
        uint2 at=uint2((lane&3u)*4u,(lane>>2u)*2u)+turns[(age+level+more)&7u];
        if(fieldMeets(base,movers,p,octahedron((float2(at)+.5)/16.))) asked|=1u<<more;
    }
    fieldAsked[lane]=asked;
    GroupMemoryBarrierWithGroupSync();
    uint extra=0u;
    [loop] for(uint a=0u;movers!=0u && a<fieldRays;++a) extra+=countbits(fieldAsked[a]);
    [loop] for(int left=int((extra+fieldRays-1u-lane)/fieldRays);left>=0;--left) {
    uint block=lane,turn=0u;
    if(left>0) {
        uint item=lane+fieldRays*uint(left-1);
        block=0u;
        [loop] while(item>=countbits(fieldAsked[block])) item-=countbits(fieldAsked[block++]);
        uint bits=fieldAsked[block];
        [loop] while(item-->0u) bits&=bits-1u;
        turn=uint(firstbitlow(bits));
    }
    uint2 texel=uint2((block&3u)*4u,(block>>2u)*2u)+turns[(age+level+turn)&7u];
    uint ray=texel.x+16u*texel.y;
    d=octahedron((float2(texel)+.5)/16.);
    distance=1.e5;
    light=0.;
    uint id=miss;
    n=-d;
    back=false;
    bool sunlit=false;
#ifndef FIELD_QUERY
    uint offset=1u;
    bool repeated=false;
    if(reuse && fieldReplayPhase(age,diffuseData[snapshot+266u],diffuseData[snapshot+267u])) {
        uint record=diffuseData[snapshot+10u+ray];
        repeated=fieldRepeat(base,record,p,d,distance,n,back,id);
        if(repeated) offset=fieldHitWord(record); // An incomplete sweep writes the record back below.
        sunlit=fieldHitSun(record);
    }
    if(!repeated) id=fieldTrace(base,p,d,distance,n,back,offset);
#else
    id=fieldTrace(base,p,d,distance,n,back);
#endif
    if(id!=miss && !back) {
        uint at=gridShape(base,id);
        float3 hit=p+d*distance+n*.003;
        FieldLight field=fieldLight(base,hit,n,-d);
        uint sky=diffuseData[base+23u]+4u;
        float3 distant=gridRGB(sky)+gridRGB(sky+4u)*n.x+gridRGB(sky+8u)*n.y+gridRGB(sky+12u)*n.z;
        float3 arriving=field.bounce+field.sky*(max(distant,0.)*frame.reserved[0].w+frame.ambientExposure.rgb);
#ifndef FIELD_QUERY
        if(!repeated)
#endif
            sunlit=any(frame.radiance.rgb>0.)&&dot(n,frame.direction.xyz)>0.&&
                   reachesLight(base,miss,hit,frame.direction.xyz,1.e5);
        if(sunlit)
            arriving+=frame.radiance.rgb*(dot(n,frame.direction.xyz)*inversePi) UNDER_CLOUDS(diffuseData[base+10u],hit);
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
    uint2 normal=uint2(octahedral(dot(n,d)>0.?-n:n)*255.+.5);
    // An animated mesh moves on before the probe looks again, so fieldSees must not take it for a wall.
    bool animated=id!=miss && diffuseData[gridShape(base,id)+30u]>=diffuseData[diffuseData[base+23u]+27u];
    // Never rewrite a mature plane during this solve, even if an incomplete
    // walk needed a retry. The old position stays visible until the barrier.
    if(!reuse || age<8u) {
        diffuseData[slot+10u+ray]=id==miss?fieldOpenSky:(f32tof16(distance)|(animated?fieldAnimated:0u)|(normal.x<<16u)|(normal.y<<24u));
#ifndef FIELD_QUERY
        if(reuse)
            diffuseData[snapshot+10u+ray]=fieldHitPack(id,offset,sunlit);
#endif
    }
    diffuseData[slot+267u+ray]=fieldPack(light);
    }
    fieldEmitted[lane]=0.;
    fieldTowards[lane]=d;
    if(emitters!=0u) {
        // The same points on each emitter every time.
        uint samples=fieldRays/emitters,which=lane/samples,i=lane%samples;
        if(which<emitters) {
            float2 xi=float2((float(i)+.5)/float(samples),frac(float(i)*.61803399+.5/float(samples)));
            fieldEmitted[lane]=fieldEmitter(base,diffuseData[base+12u+which],p,xi,faint,fieldTowards[lane])/float(samples);
        }
    }
    fieldHits[lane]=float4(light,distance);
    fieldWays[lane]=d;
    fieldBacks[lane]=back?1u:0u;
    AllMemoryBarrierWithGroupSync();

    // Sum all 256 directions, eight in each lane. A new probe counts only those it has.
    uint rounds=min(age+1u,8u);
    float4 sums[7]={float4(0.),float4(0.),float4(0.),float4(0.),float4(0.),float4(0.),float4(0.)};
    float share=0.;
    float3 nearLight=0.;
    [loop] for(uint part=0u;part<8u;++part) {
        uint2 at=uint2((lane&3u)*4u,(lane>>2u)*2u)+turns[part];
        if(((age+level-part)&7u)>=rounds) continue;
        uint k=at.x+16u*at.y;
        float2 e=(float2(at)+.5)/8.-1.;
        float3 raw=float3(e,1.-abs(e.x)-abs(e.y)),way=octahedron((float2(at)+.5)/16.);
        if(raw.z<0.) raw.xy=(1.-abs(raw.yx))*select(raw.xy>=0.,float2(1.),float2(-1.));
        float w=pow(dot(raw,raw),-1.5);
        uint plane=diffuseData[slot+10u+k];
        float4 value=w*float4(fieldUnpack(diffuseData[slot+267u+k]),plane==fieldOpenSky?1.:0.);
        sums[0]+=value;
        sums[1]+=value*way.x;
        sums[2]+=value*way.y;
        sums[3]+=value*way.z;
        float bright=dot(value.rgb,fieldGrey);
        // Soften the inverse range over one probe spacing. The sign bit excludes
        // open sky and hits whose animated surface may have moved since the ray.
        float depth=f16tof32(plane&0x7fffu);
        if((plane&fieldAnimated)==0u) nearLight+=way*(bright*s*rsqrt(s*s+depth*depth));
        float3 squares=way*way,mixed=way*way.yzx;
        sums[4]+=float4(bright*squares,value.a*squares.x);
        sums[5]+=float4(bright*mixed,value.a*squares.y);
        sums[6]+=value.a*float4(mixed,squares.z);
        share+=w;
    }
    [unroll] for(uint m=0u;m<7u;++m) fieldSums[7u*lane+m]=sums[m];
    fieldShares[lane]=share;
    fieldHits[lane].xyz=nearLight;
    GroupMemoryBarrierWithGroupSync();
    if(lane!=0u) return;
    float3 mean=0.,x=0.,y=0.,w=0.;
    float4 open=0.;
    FieldMoments shine,gap;
    shine.squares=shine.mixed=gap.squares=gap.mixed=0.;
    float whole=0.;
    float3 nearSum=0.;
    uint backs=0u,nearest=0u,out=0u;
    float close=1.e5,exit=1.e5;
    [loop] for(uint i=0u;i<fieldRays;++i) {
        float4 a=fieldSums[7u*i],b=fieldSums[7u*i+1u],c=fieldSums[7u*i+2u],e=fieldSums[7u*i+3u];
        float4 f=fieldSums[7u*i+4u],g=fieldSums[7u*i+5u],h=fieldSums[7u*i+6u];
        shine.squares+=f.xyz; shine.mixed+=g.xyz;
        gap.squares+=float3(f.w,g.w,h.w); gap.mixed+=h.xyz;
        mean+=a.rgb; x+=b.rgb; y+=c.rgb; w+=e.rgb;
        open+=float4(a.a,b.a,c.a,e.a);
        whole+=fieldShares[i];
        nearSum+=fieldHits[i].xyz;
        backs+=fieldBacks[i];
        if(fieldBacks[i]!=0u) { if(fieldHits[i].w<exit) { exit=fieldHits[i].w; out=i; } }
        else if(fieldHits[i].w<close) { close=fieldHits[i].w; nearest=i; }
    }
    whole=1./max(whole,1.e-6);
    mean*=whole; x*=whole; y*=whole; w*=whole; open*=whole;
    shine.squares*=whole; shine.mixed*=whole; gap.squares*=whole; gap.mixed*=whole;
    float3 narrow;
    float3 axis=float3(dot(x,fieldGrey),dot(y,fieldGrey),dot(w,fieldGrey));
    float fit=fieldRangeFit(axis,nearSum*whole,dot(mean,fieldGrey));
    narrow.y=shine.narrow(dot(mean,fieldGrey),axis);
    narrow.z=gap.narrow(open.x,open.yzw);
    float4 lamps=0.;
    float3 lamp=0.;
    [loop] for(uint j=0u;j<fieldRays;++j) {
        float3 to=fieldTowards[j];
        float bright=dot(fieldEmitted[j],fieldGrey);
        lamps+=bright*float4(1.,to);
        shine.add(to,bright);
        lamp+=fieldEmitted[j];
        mean+=fieldEmitted[j];
        x+=fieldEmitted[j]*fieldTowards[j].x;
        y+=fieldEmitted[j]*fieldTowards[j].y;
        w+=fieldEmitted[j]*fieldTowards[j].z;
    }
    float total=dot(mean,fieldGrey);
    narrow.x=shine.narrow(total,float3(dot(x,fieldGrey),dot(y,fieldGrey),dot(w,fieldGrey)));
    uint2 h0=halves(float4(mean,x.x)),h1=halves(float4(x.yz,y.xy)),h2=halves(float4(y.z,w)),h3=halves(open),h4=halves(lamps);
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
    // A negative low half stores inverse range. The lamp's RGB in word
    // 525 still supplies its mean. Keep both slopes and the snapshot intact.
    float lampShare=lamps.x/max(total,1.e-9);
    float rangeWeight=fieldRangeWeight(fit,lampShare);
    if(rangeWeight>0.) h4.x=(h4.x&0xffff0000u)|0x8000u|f32tof16(rangeWeight);
    diffuseData[slot+523u]=h4.x;
    diffuseData[slot+524u]=h4.y;
    diffuseData[slot+525u]=fieldPack(lamp);
    diffuseData[slot+526u]=fieldShapePack(narrow,lampShare);
    // Relocation above always reacts to the current rays. A new key or
    // step clears the sweep. Posed draws come last and have no mover box.
    uint info=diffuseData[base+23u],shapes=diffuseData[base];
    bool stationary=false;
    if(shapes!=0u && diffuseData[info+31u]==0u)
        stationary=diffuseData[gridShape(base,shapes-1u)+30u]<diffuseData[info+27u];
    diffuseData[slot+1u]=(age<65535u?age+1u:65528u)|(steps<<16u)|fieldSolidState(previous,backs,stationary);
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
        uint tri=meshIntersection(root,o,v,0.,depth,visits,256u);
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
    float correction=1.;
#ifdef DIFFUSE_WIDE
    float3 contribution=0.;
    if(lane==0u) {
        if(any(frame.radiance.rgb>0.)&&dot(n,frame.direction.xyz)>0.&&
           reachesLight(base,id,p,frame.direction.xyz,1.e7))
            contribution=frame.radiance.rgb*(dot(n,frame.direction.xyz)*inversePi) UNDER_CLOUDS(diffuseData[base+10u],nearEye(b,k,size,p));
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
       reachesLight(base,id,p,frame.direction.xyz,1.e7))
        key=frame.radiance.rgb*(dot(n,frame.direction.xyz)*inversePi) UNDER_CLOUDS(diffuseData[base+10u],nearEye(b,k,size,p));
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
