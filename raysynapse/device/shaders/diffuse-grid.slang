// SPDX-License-Identifier: MIT
// Shared address calculation for the capture, propagation and camera passes.
// Each cell belongs to exactly one face. Never filter through to its opposite.
#ifdef DIFFUSE_CAPTURE
#define GRID diffuseData
#elif defined(LIGHT_POINTS)
#define GRID pointData
#else
#define GRID lightSet
#endif
uint gridShape(uint base,uint id) { return base+36u+48u*id; }
// Slots are sorted by source draw. Never use a sparse draw ID as an offset.
uint gridSlot(uint base,uint source) {
    uint count=GRID[base];
    if((GRID[base+10u]&1u)!=0u) return source<count?source:65534u;
    uint lo=0u,hi=count;
    [loop] while(lo<hi) {
        uint mid=(lo+hi)/2u;
        uint id=GRID[gridShape(base,mid)+30u];
        if(id==source) return mid;
        if(id<source) lo=mid+1u;
        else hi=mid;
    }
    return 65534u;
}
uint gridCell(uint base,uint cell) { return GRID[base+5u]+16u*cell; }
float3 gridRGB(uint at) { return asfloat(uint3(GRID[at],GRID[at+1u],GRID[at+2u])); }
float4 gridVector(uint at) { return float4(gridRGB(at),asfloat(GRID[at+3u])); }
struct SurfaceBound {
    float4 centre,x,y,z;
    float3 local(float3 r) { return float3(dot(r,x.xyz),dot(r,y.xyz),dot(r,z.xyz)); }
    float3 radii() { return float3(x.w,y.w,z.w); }
    float3 world(float3 r) { return x.xyz*r.x+y.xyz*r.y+z.xyz*r.z; }
};
SurfaceBound gridBound(uint at) {
    SurfaceBound b;
    b.centre=gridVector(at);
    b.x=gridVector(at+4u);
    b.y=gridVector(at+8u);
    b.z=gridVector(at+12u);
    return b;
}
uint gridFace(float3 n) {
    float3 a=abs(n);
    uint k=a.x>=max(a.y,a.z)?0u:(a.y>=a.z?1u:2u);
    return 2u*k+(n[k]<0.?1u:0u);
}
uint2 gridSize(uint info) { return uint2((info>>16u)&255u,info>>24u); }
float2 gridUV(float3 r,uint face) {
    uint k=face/2u;
    return saturate(.5+.5*float2(r[(k+1u)%3u],r[(k+2u)%3u]));
}
float3 areaReturn(float3 emission,float3 n,float3 target,float projected,float area) {
    float radius=sqrt(area*.31830988618);
    float d2=max(dot(target,target),.00001);
    float weight=saturate(projected*rsqrt(d2));
    // Integrate the clamped cosine across the horizon of the finite source.
    // The projected width tends to zero when the emitter is seen edge on.
    float cosine=dot(n,target)*rsqrt(d2);
    float width=max(.00001,radius*rsqrt(d2)*sqrt(saturate(1.-cosine*cosine)));
    float horizon=abs(cosine)<width?(cosine+width)*(cosine+width)/max(4.*width,.00001):max(0.,cosine);
    return emission*weight*horizon*area/(3.14159265*d2+area);
}

// One point on an emitter's broad face, seen from p. Returns its radiance. Solid is the angle the
// whole face fills, or zero from behind.
float3 emitterPoint(uint base,uint emitter,float3 p,float2 xi,out float3 d,out float distance,out float solid) {
    uint at=gridShape(base,emitter),k=GRID[at+19u],u=(k+1u)%3u,v=(k+2u)%3u;
    SurfaceBound b=gridBound(at);
    float4 emission=gridVector(at+20u);
    float3 r=b.radii(),offset=0.;
    float side=dot(p-b.centre.xyz,gridVector(at+4u+4u*k).xyz),projected=abs(side)-r[k];
    d=float3(0.,1.,0.);
    distance=solid=0.;
    if(side*emission.w<0.||projected<=0.) return 0.;
    offset[k]=side<0.?-1.:1.;
    offset[u]=2.*xi.x-1.;
    offset[v]=2.*xi.y-1.;
    float3 delta=b.centre.xyz+b.world(r*offset)-p;
    float d2=dot(delta,delta);
    distance=sqrt(d2);
    d=delta/max(distance,1.e-6);
    float area=4.*r[u]*r[v];
    uint root=GRID[at+31u];
    if(root>2u) {
        // Uses the area of the emissive part, not of the bounding box.
        SurfaceBound object=gridBound(at+28u);
        float2 h=float2(object.radii()[u],object.radii()[v]);
        area*=saturate(asfloat(GRID[root-1u])*(emission.w!=0.?1.:.5)/max(4.*h.x*h.y,1.e-12));
    }
    distance-=.0003;
    solid=area*projected/max(d2*sqrt(d2),1.e-9);
    return emission.xyz;
}
// A field of light probes in nested boxes around the camera. Each box has the same number of probes at twice the
// spacing of the one inside it. Probes are fixed in the world: when the camera moves, only those that enter at the
// border start again. They do not depend on surfaces or draws, so static and moving geometry read the same field. A
// probe traces the same 256 directions every time, the texels of a 16x16 octahedral map. It stores the plane that each
// ray hit and the returned light, which keeps a static scene stable and limits leaks through thin walls. It takes 527
// words: its world cell, its age (bit 31 when inside a solid, bits 16 to 18 its steps), 16 halves of first-order
// spherical harmonics (light and open sky), the 256 planes as a half distance and an octahedral normal, its step out of
// a nearby surface, the 256 colours, the brightness and colour of the direct light from emitters and the shape of the
// light, fieldShape. Word 23 of the header leads to 28 words: the centre and the inner spacing, then the distant sky's
// irradiance over pi as a mean and three slopes, the sun, and the strengths that the traced occlusion pass needs. Word
// 31 counts the boxes behind it, fieldMovers. Probes start at word 27.
static const int3 fieldSize=int3(16,8,16);
static const uint fieldProbes=2048u,fieldStride=527u,fieldLevels=4u;
// Offset of the probes from whole metres, where floors and walls often lie.
static const float3 fieldShift=float3(.37,.31,.43);
float fieldSpacing(uint base,uint level) { return asfloat(GRID[GRID[base+23u]+3u])*float(1u<<level); }
int3 fieldOrigin(uint base,uint level) {
    return int3(floor(gridRGB(GRID[base+23u])/fieldSpacing(base,level)-fieldShift+.5))-fieldSize/2;
}
uint fieldKey(uint base,int3 cell) {
    uint3 c=uint3(cell)&1023u;
    return c.x|(c.y<<10u)|(c.z<<20u)|(GRID[base+31u]<<30u);
}
uint fieldIndex(uint level,int3 cell) {
    uint3 c=uint3(cell&(fieldSize-1));
    return level*fieldProbes+c.x+16u*(c.z+16u*c.y);
}
uint fieldSlot(uint base,uint level,int3 cell) {
    return GRID[base+27u]+fieldStride*fieldIndex(level,cell);
}
#ifdef DIFFUSE_FIELD
// During capture this view's light points do not exist yet. Keep only the
// words a probe reads from another probe. Shape follows the offset here.
static const uint fieldSnapshotStride=268u;
uint fieldSnapshot(uint base) { return GRID[GRID[base+23u]+28u]; }
// During a turn each level contributes eight columns. The other eight
// are renewed on the other half of the sweep.
uint fieldUpdateIndex(uint base,uint group) {
    uint flags=GRID[base+10u],axis=(flags>>12u)&3u;
    if(axis==0u) return GRID[base+1u]+group;
    uint level=group>>10u,first=(flags>>(16u+4u*level))&15u;
    uint part=(first+(group&7u))&15u,side=(group>>3u)&15u;
    uint x=axis==1u?part:side,z=axis==1u?side:part;
    return fieldProbes*level+((group&896u)<<1u)+16u*z+x;
}
bool fieldReuseHits(uint base) { return (GRID[base+10u]&64u)!=0u; }
// Never interpret a plain snapshot of planes as mesh offsets. The step
// uses only the low 30 bits. The snapshot writes the marker before capture.
static const uint fieldHitLayout=0x80000000u;
bool fieldHasHits(uint base) {
    if(!fieldReuseHits(base)) return false;
    return (GRID[fieldSnapshot(base)+266u]&fieldHitLayout)!=0u;
}
#endif
// A probe in or next to a surface stands up to 0.45 of a spacing away from its corner.
float3 fieldStep(uint slot,float s) {
    uint w=GRID[slot+266u];
    return (float3(uint3(w,w>>10u,w>>20u)&1023u)-512.)*(s/1024.);
}
float2 octahedral(float3 d) {
    d/=abs(d.x)+abs(d.y)+abs(d.z);
    float2 s=select(d.xy>=0.,float2(1.),float2(-1.));
    float2 e=d.z>=0.?d.xy:(1.-abs(d.yx))*s;
    return e*.5+.5;
}
float3 octahedron(float2 uv) {
    float2 e=uv*2.-1.;
    float3 d=float3(e,1.-abs(e.x)-abs(e.y));
    if(d.z<0.) d.xy=(1.-abs(d.yx))*select(d.xy>=0.,float2(1.),float2(-1.));
    return normalize(d);
}
static const uint fieldOpenSky=0xffffffffu;
static const uint fieldAnimated=0x8000u; // The sign of a distance: the ray met an animated mesh.
// The opposite sides of each folded edge meet in reverse order.
int2 fieldTexel(int2 c) {
#ifdef RAYSYNAPSE_SCHEDULE_POINT_READS
    // Crossing either edge reverses the other coordinate, even at a corner.
    int2 inside=clamp(c,int2(0),int2(15));
    return select(c.yx==inside.yx,inside,15-inside);
#else
    if(c.x<0||c.x>15) { c.x=clamp(c.x,0,15); c.y=15-c.y; }
    if(c.y<0||c.y>15) { c.y=clamp(c.y,0,15); c.x=15-c.x; }
    return clamp(c,int2(0),int2(15));
#endif
}
#include "light-shape.slang"
// Visibility of a place from a probe. The four nearest rays each hold the plane of their hit. A ray counts the place as
// hidden when it lies behind that plane by more than the tolerance for a curved or bent surface. The tolerance for a
// flat wall is smaller. The place was offset from a surface at foot with the normal n, so a wall in front of that
// surface hides the place sooner. The wall test needs agreement of all rays with a hit, and normals that do not vary
// between them, which would indicate a curve. An animated mesh never counts as a wall, because it has moved since the
// ray was traced. A ray without a hit passes beside the place, so it uses the wall test as well.
// Return interpolation weight, transmitted light and evidence of a nearby blocker.
float3 fieldSees(uint slot,float3 probe,float3 p,float3 foot,float3 n) {
    float2 uv=octahedral(normalize(p-probe))*16.-.5;
    int2 lo=int2(floor(uv));
    float2 f=uv-float2(lo);
    float seen=0.,met=0.,walls=0.,agree=0.,curve=0.;
#ifndef DIFFUSE_CAPTURE
    float reach=length(p-probe),nearby=0.;
    float range=length(foot-probe);
    float2 block=0.;
#endif
#if defined(RAYSYNAPSE_SCHEDULE_POINT_READS) && !defined(DIFFUSE_FIELD)
    // All four addresses are known before decoding the first plane.
    uint planes[4];
    [unroll] for(int j=0;j<4;++j) {
        int2 t=fieldTexel(lo+int2(j&1,j>>1));
        planes[j]=GRID[slot+10u+uint(t.x+16*t.y)];
    }
#endif
    float4 facing[4]={float4(0),float4(0),float4(0),float4(0)};
    [unroll] for(int k=0;k<4;++k) {
        int2 c=fieldTexel(lo+int2(k&1,k>>1));
        float2 b=select(int2(k&1,k>>1)==1,f,1.-f);
        float w=b.x*b.y;
#if defined(RAYSYNAPSE_SCHEDULE_POINT_READS) && !defined(DIFFUSE_FIELD)
        uint plane=planes[k];
#else
        uint plane=GRID[slot+10u+uint(c.x+16*c.y)];
#endif
        if(plane==fieldOpenSky) continue;
        float3 m=octahedron(float2(float((plane>>16u)&255u),float(plane>>24u))/255.);
        float depth=f16tof32(plane&0x7fffu);
        float3 hit=probe+octahedron((float2(c)+.5)/16.)*depth,delta=p-hit;
#ifndef DIFFUSE_CAPTURE
        // A lift can cross a fold. Check the same planes at the true receiver.
        // Leave the hit a centimetre plus the angular footprint at its depth.
        float crosses=min(dot(hit-foot,m),dot(hit-foot,n));
        if((plane&fieldAnimated)==0u) block+=fieldBlocker(w,depth,range,crosses);
        nearby+=w*fieldNearHit(depth,reach,dot(hit-foot,n),(plane&fieldAnimated)!=0u);
#endif
        float behind=-dot(delta,m)-.01,far=length(delta)+.02;
        seen+=w*(1.-smoothstep(.15,.35,behind/far));
        float thick=(plane&fieldAnimated)!=0u?0.:behind-max(0.,dot(foot-hit,n));
        walls+=w*smoothstep(.05,.15,thick/far);
        agree+=w*smoothstep(0.,.05,thick);
        // Fixed bound: the Direct3D 12 compiler cannot unroll a loop that ends at k.
        [unroll] for(int j=0;j<3;++j) {
            if(j>=k) break;
            float turn=dot(m,facing[j].xyz);
            curve+=w*facing[j].w*smoothstep(.2,.6,turn)*(1.-smoothstep(.98,.998,turn));
        }
        facing[k]=float4(m,w);
        met+=w;
    }
    walls*=smoothstep(.6,.95,agree/max(met,1.e-6))*(1.-saturate(8.*curve/max(met*met,1.e-6)));
    // Of the rays that met the wall, and of all four.
    seen=min(seen,met-walls)+(1.-met)*(1.-walls*min(4.,1./max(met,1.e-6)));
#ifndef DIFFUSE_CAPTURE
    // Close to a probe the offset can point into an entirely different fold.
    float agreement=dot(p-probe,foot-probe)/max(1.e-8,reach*length(foot-probe));
    float transmission=fieldThrough(nearby,agreement);
    float cover=1.-transmission;
    transmission=min(transmission,fieldCrossing(block.x,block.y,range));
#else
    float transmission=1.,cover=0.;
#endif
    // One ray of four does not count as visible. In a closed white room a small leak would accumulate over all bounces.
    seen=saturate(seen*1.5-.5);
    return float3(seen*seen,transmission,cover);
}
// Three 9-bit mantissas and a shared exponent.
float3 fieldUnpack(uint w) {
    return float3(float(w&511u),float((w>>9u)&511u),float((w>>18u)&511u))*exp2(float(w>>27u)-24.);
}
float2 fieldHalf(uint word) { return float2(f16tof32(word&65535u),f16tof32(word>>16u)); }
#ifndef DIFFUSE_CAPTURE
// A probe can see both a wall and a skylight while the wall itself sits under a ledge.
// Test the probe's depth planes along one direction from the receiver.
// A plane on a moving mesh might already be elsewhere.
float fieldSkyPlanes(uint slot,float3 q,float s,float3 d,float distance,float margin) {
    float3 target=q+distance*d;
    if(dot(target,target)<1.e-10) return 0.;
    float2 uv=octahedral(target)*16.-.5;
    int2 lo=int2(floor(uv));
    float2 f=uv-float2(lo);
    float crossing=0.;
    [unroll] for(int k=0;k<4;++k) {
        int2 off=int2(k&1,k>>1),c=fieldTexel(lo+off);
        uint plane=GRID[slot+10u+uint(c.x+16*c.y)];
        if(plane==fieldOpenSky||(plane&fieldAnimated)!=0u) continue;
        float3 m=octahedron(float2(float((plane>>16u)&255u),float(plane>>24u))/255.);
        float range=f16tof32(plane&0x7fffu)/s;
        float3 hit=octahedron((float2(c)+.5)/16.)*range-q;
        float2 b=select(off==1,f,1.-f);
        crossing+=b.x*b.y*fieldSkyCrossing(hit,m,range,d,margin);
    }
    return crossing;
}
// A segment can pass through an overhang and end in the clear. Also look
// halfway along it. Extrapolate a plane there only if it blocks the segment
// even after allowing for the angular spread of the opening.
float fieldSkyWindow(uint slot,float3 probe,float3 p,float s,float3 slope,float mean,float narrow,float3 n) {
    float size=length(slope);
    float3 d=slope/max(size,1.e-9);
    // An opening centred behind the surface can still light it at the rim.
    float horizon=smoothstep(0.,.125,dot(n,d));
    if(horizon<=0.) return 1.;
    float3 q=(p-probe)/s;
    float crossing=fieldSkyPlanes(slot,q,s,d,fieldSkyReach,0.);
    // Root mean square chord from a sky ray to the mean direction.
    float spread=fieldSkySpread(size,mean);
    [branch] if(crossing<1. && spread<1.) {
        crossing=max(crossing,fieldSkyPlanes(slot,q,s,d,.5*fieldSkyReach,spread));
    }
    return lerp(1.,fieldSkyTransmission(crossing,narrow),horizon);
}
#endif
// Light arriving at a surface from others, as irradiance over pi, and the open share of the sky. Traced occlusion
// handles the direct light of the emitters separately.
#if defined(FIELD_ONLY) || defined(LIGHT_POINTS) || (defined(OCCLUSION) && !defined(DIFFUSE_CAPTURE))
#define FIELD_SPLIT 1
static const bool fieldSplits=true;
#elif defined(PHOTOMETRIC) && !defined(DIFFUSE_CAPTURE) && !defined(BARE_CAMERA)
#define FIELD_SPLIT 1
static const bool fieldSplits=bodyPass; // Only body passes call shadePanels.
#endif
// Largest spread of the emitters' share between points that can still be interpolated for a pixel.
static const float panelSpread=.06;
struct FieldLight {
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
    float blockedSky;
#endif
    float3 bounce;
    float sky;
#ifdef FIELD_SPLIT
    float rest;  // Luminance of the bounce without the direct light of emitters.
    float3 lamp; // Colour of that direct light, at arbitrary brightness.
    float panels; // Share of it that bodies leave, or below 0 where a surface has to evaluate shadePanels.
#endif
#ifdef FIELD_ONLY
    // As a mean and three slopes, the bounce of `rest` and the open share of the sky. fieldToward reads them.
    float4 far,open;
#endif
};
// Light of the probes at a place from all directions. The normal is applied later. See points.slang.
struct FieldPoint {
    float skyContrast; // Excess of linear over perceptual interpolation.
    float reach; // Local to the fill pass. The spacings blended here, in metres.
    float4 mean,x,y,z; // Light, and the open share of the sky in w.
    float3 shape; // How narrow the light and the open sky are, and the emitters' share. See fieldShape.
};
#ifndef DIFFUSE_CAPTURE
// A nonnegative low half is the lamp mean. A negative one stores the
// range fit instead, so take the mean from the same probe's lamp colour.
float fieldLampMean(uint slot,uint word) {
    return (word&0x8000u)!=0u?dot(fieldUnpack(GRID[slot+525u]),fieldGrey):f16tof32(word&65535u);
}
// Mean light of the nearest probes, without a visibility test, and the open share of the sky. Rest: the luminance of
// that light without the direct light of emitters.
float4 fieldAround(uint base,float3 p,out float rest) {
    float4 sum=0.;
    float weights=0.;
    rest=0.;
    [loop] for(uint level=0u;level<fieldLevels && weights<.01;++level) {
        float3 q=p/fieldSpacing(base,level)-fieldShift;
        int3 lo=int3(floor(q)),inside=lo-fieldOrigin(base,level);
        if(any(inside<0)||any(inside>=fieldSize-1)) continue;
        float3 f=q-float3(lo);
        [loop] for(uint k=0u;k<8u;++k) {
            int3 o=int3(int(k&1u),int((k>>1u)&1u),int(k>>2u)),cell=lo+o;
            uint slot=fieldSlot(base,level,cell),state=GRID[slot+1u];
            if(GRID[slot]!=fieldKey(base,cell)||(state&65535u)<8u||(state>>31u)!=0u) continue;
            float3 t=max(select(o==1,f,1.-f),.001);
            float w=t.x*t.y*t.z;
            float4 light=float4(fieldHalf(GRID[slot+2u]),fieldHalf(GRID[slot+3u]).x,fieldHalf(GRID[slot+8u]).x);
            sum+=w*light;
            rest+=w*max(0.,dot(light.rgb,fieldGrey)-fieldLampMean(slot,GRID[slot+523u]));
            weights+=w;
        }
    }
    rest/=max(weights,1.e-9);
    return sum/max(weights,1.e-9);
}
#endif
// V points to the viewer. Clear: the metres toward it that hold nothing.
FieldLight fieldLight(uint base,float3 p,float3 n,float3 v
#ifdef FIELD_ONLY
                      ,float clear
#endif
#ifdef LIGHT_POINTS
                      ,out FieldPoint point
#endif
) {
    FieldLight light;
    light.bounce=0.;
    light.sky=0.;
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
    light.blockedSky=0.;
#endif
#ifdef FIELD_SPLIT
    light.rest=0.;
    light.lamp=0.;
    light.panels=-1.;
    float dim=0.;
#endif
#ifdef FIELD_ONLY
    light.far=light.open=0.;
    float4 farGuess=0.,openGuess=0.;
#endif
#ifndef FIELD_ONLY
    static const float clear=1.e9;
#endif
    float left=1.,hidden=0.,outside=1.,through=1.;
    float4 guess=0.;
#ifdef LIGHT_POINTS
    float4 rows[4]={float4(0),float4(0),float4(0),float4(0)},guesses[4]={float4(0),float4(0),float4(0),float4(0)};
    FieldMoments spread[2],spreadGuess[2];
    [unroll] for(int b=0;b<2;++b) spread[b].squares=spread[b].mixed=spreadGuess[b].squares=spreadGuess[b].mixed=0.;
    float lampsAll=0.,lampsGuess=0.;
    point.reach=0.;
    point.skyContrast=0.;
#endif
    [loop] for(uint level=0u;level<fieldLevels;++level) {
        float s=fieldSpacing(base,level);
        int3 origin=fieldOrigin(base,level);
        // Visibility is tested from a point offset from the surface toward the viewer. At the foot of a wall the
        // surface point itself does not tell the two sides apart.
        float3 seen=p+n*(.15*s)+v*min(.3*s,clear),at=p+n*(.1*s),q=at/s-fieldShift,inside=q-float3(origin);
        float3 border=min(inside,float3(fieldSize-1)-inside);
        float fade=saturate(min(border.x,min(border.y,border.z)));
        if(fade<=0.) continue;
        outside*=1.-fade;
        int3 lo=int3(floor(q));
        float3 f=q-float3(lo);
        float3 sum=0.;
        float open=0.,weights=0.,rest=0.,trust=1.,blocked=0.;
        // At a cascade boundary the finer field can still provide the fallback.
        // A poorly supported coarse probe must not replace it with a shadow.
        float refill=fieldRefill(hidden);
#ifdef FIELD_ONLY
        float4 farAround=0.,openAround=0.;
#endif
#ifdef LIGHT_POINTS
        float4 around[4]={float4(0),float4(0),float4(0),float4(0)};
        FieldMoments spreadAround[2];
        [unroll] for(int m=0;m<2;++m) spreadAround[m].squares=spreadAround[m].mixed=0.;
        float lampsAround=0.,skyRoot=0.;
#endif
        uint shapeWord=526u;
#ifdef DIFFUSE_FIELD
        // Every probe in an updated level is being written in this dispatch.
        // Untouched levels can still be read in place.
        uint first=GRID[base+1u];
        bool updating=level*fieldProbes-first<GRID[base+5u];
        uint start=updating?fieldSnapshot(base):GRID[base+27u];
        uint stride=updating?fieldSnapshotStride:fieldStride;
        if(updating) shapeWord=fieldSnapshotStride-1u;
        uint flags=GRID[base+10u],axis=(flags>>12u)&3u;
        uint column=(flags>>(16u+4u*level))&15u;
#endif
        // Beside a curved object the offset point can lie inside it, where few probes see it. A second test then uses a
        // point straight above the surface. Both tests share one mean, which avoids an edge.
        [loop] for(uint look=0u;look<2u && trust>0.;++look) {
            [loop] for(uint k=0u;k<8u;++k) {
                int3 o=int3(int(k&1u),int((k>>1u)&1u),int(k>>2u)),cell=lo+o;
                // A new probe is not used before all of its directions are traced.
#ifdef DIFFUSE_FIELD
                uint slot;
                if(axis==0u) slot=start+stride*(fieldIndex(level,cell)-(updating?first:0u));
                else {
                    uint3 c=uint3(cell)&uint3(15u,7u,15u);
                    uint part=((axis==1u?c.x:c.z)-column)&15u,side=axis==1u?c.z:c.x;
                    uint rank=level*1024u+c.y*128u+side*8u+part;
                    slot=part<8u?fieldSnapshot(base)+fieldSnapshotStride*rank:fieldSlot(base,level,cell);
                    shapeWord=part<8u?fieldSnapshotStride-1u:526u;
                }
#else
                uint slot=fieldSlot(base,level,cell);
#endif
                uint state=GRID[slot+1u],age=state&65535u;
                if(GRID[slot]!=fieldKey(base,cell)||age<8u||(state>>31u)!=0u) continue;
                float3 t=max(select(o==1,f,1.-f),.001);
                float3 probe=(float3(cell)+fieldShift)*s+fieldStep(slot,s),to=probe-p;
                float w=.5+.5*dot(normalize(to),n);
                w=w*w+.05;
                uint planes=slot;
#ifdef DIFFUSE_FIELD
                // During the initial solve a complete set of planes is immutable.
                // New probes still write theirs but failed the age test above.
                if(fieldHasHits(base)) planes=fieldSlot(base,level,cell);
#endif
                float3 visibility=fieldSees(planes,probe,seen,p,n);
#ifdef DIFFUSE_CAPTURE
                w*=visibility.x;
#endif
                w*=t.x*t.y*t.z*min(float(age-7u),8.)*.125*trust;
                // Keep the blocked part in the denominator. Dropping this probe can give its
                // share to a brighter probe behind the obstruction or even a coarser level.
#ifndef DIFFUSE_CAPTURE
                blocked+=w*(1.-visibility.x)*visibility.z*refill;
                w*=visibility.x;
#endif
                float support=w;
                w*=visibility.y;
#if defined(RAYSYNAPSE_SCHEDULE_POINT_READS) && !defined(DIFFUSE_FIELD)
                // A fully blocked probe still contributes to the denominator.
                // All remaining terms carry either this weight or the transmission.
                [branch] if(w==0.) {
                    weights+=support;
                    continue;
                }
#endif
                float2 a=fieldHalf(GRID[slot+2u]),b=fieldHalf(GRID[slot+3u]),c=fieldHalf(GRID[slot+4u]);
                float2 d=fieldHalf(GRID[slot+5u]),e=fieldHalf(GRID[slot+6u]),g=fieldHalf(GRID[slot+7u]);
                float2 h=fieldHalf(GRID[slot+8u]),j=fieldHalf(GRID[slot+9u]);
                float4 shape=fieldShape(GRID[slot+shapeWord]);
#ifndef DIFFUSE_CAPTURE
                [branch] if(w>0. && h.x>0. && shape.z>.25) {
                    float sky=fieldSkyWindow(slot,probe,p,s,float3(h.y,j),h.x,shape.z,n);
                    h*=sky;
                    j*=sky;
                }
                // Read the full record only at the receiver. A snapshot used for
                // another bounce omits both the lamp and the range estimate.
                uint lampWord=GRID[slot+523u];
                float gain=1.;
                if((lampWord&0x8000u)!=0u) {
                    float3 slope=float3(dot(float3(b.y,c),fieldGrey),dot(float3(d,e.x),fieldGrey),dot(float3(e.y,g),fieldGrey));
                    gain=fieldRangeGain(to/s,slope,dot(float3(a,b.x),fieldGrey),f16tof32(lampWord&0x7fffu),shape.x);
                    a*=gain;b*=gain;c*=gain;d*=gain;e*=gain;g*=gain;
                }
#endif
                float4 arriving=fieldBend(float4(a,b.x,h.x),float4(b.y,c,h.y),float4(d,e.x,j.x),float4(e.y,g,j.y),shape.xxxz,shape.w,n);
                sum+=w*arriving.rgb;
                open+=w*arriving.a;
#ifdef LIGHT_POINTS
                around[0]+=w*float4(a,b.x,h.x);
                around[1]+=w*float4(b.y,c,h.y);
                around[2]+=w*float4(d,e.x,j.x);
                around[3]+=w*float4(e.y,g,j.y);
                // The shapes of the probes have different directions, so they are summed as moments and not as numbers.
                float bright=dot(float3(a,b.x),fieldGrey);
                float3 lean=float3(dot(float3(b.y,c),fieldGrey),dot(float3(d,e.x),fieldGrey),dot(float3(e.y,g),fieldGrey)),gap=float3(h.y,j);
                spreadAround[0].add(lean/max(length(lean),1.e-9),w*bright*shape.x);
                spreadAround[1].add(gap/max(length(gap),1.e-9),w*h.x*shape.z);
                lampsAround+=w*bright*shape.w;
                // Keep the receiver's blocked share in the denominator,
                // just as in the linear sky blend. Transmission is part
                // of the signal, not the interpolation weight.
                skyRoot+=support*sqrt(visibility.y*h.x);
#endif
#ifdef FIELD_SPLIT
                if(fieldSplits) {
                light.lamp+=w*fade*gain*fieldUnpack(GRID[slot+525u]);
                // Emitters are subtracted before the nonlinear response, which is stronger for an emitter alone than
                // for the whole.
                float3 grey=float3(.2126,.7152,.0722);
                float4 other=float4(dot(float3(a,b.x),grey),dot(float3(b.y,c),grey),dot(float3(d,e.x),grey),dot(float3(e.y,g),grey))-
                             gain*float4(fieldLampMean(slot,lampWord),f16tof32(lampWord>>16u),fieldHalf(GRID[slot+524u]));
                other.x=max(other.x,0.);
                rest+=w*fieldBend(other.xxxx,other.yyyy,other.zzzz,other.wwww,shape.yyyy,0.,n).x;
#ifdef FIELD_ONLY
                farAround+=w*other;
                openAround+=w*float4(h,j);
#endif
                }
#endif
                weights+=support;
            }
            trust=.15*fieldRefill(weights);
            seen=p+n*(.2*s);
        }
        // A blocker can reduce the remaining light. It cannot count as a
        // measurement and consume the fallback that lights a sparse corner.
        float next=fieldRemaining(through,weights,blocked,fade,level+1u<fieldLevels);
        left*=next/through;
        through=next;
        float share=left*fade*smoothstep(.002,.03,weights);
        light.bounce+=sum*(share/max(weights,1.e-9));
        light.sky+=open*(share/max(weights,1.e-9));
#ifdef FIELD_SPLIT
        light.rest+=rest*(share/max(weights,1.e-9));
        dim+=rest*fade;
#endif
#ifdef FIELD_ONLY
        light.far+=farAround*(share/max(weights,1.e-9));
        light.open+=openAround*(share/max(weights,1.e-9));
        farGuess+=farAround*fade;
        openGuess+=openAround*fade;
#endif
        guess+=float4(sum,open)*fade;
#ifdef LIGHT_POINTS
        [unroll] for(int r=0;r<4;++r) {
            rows[r]+=around[r]*(share/max(weights,1.e-9));
            guesses[r]+=around[r]*fade;
        }
        float part=share/max(weights,1.e-9);
        [unroll] for(int m=0;m<2;++m) {
            spread[m].squares+=spreadAround[m].squares*part;
            spread[m].mixed+=spreadAround[m].mixed*part;
            spreadGuess[m].squares+=spreadAround[m].squares*fade;
            spreadGuess[m].mixed+=spreadAround[m].mixed*fade;
        }
        // A blind fallback and the open sky supply no local scale.
        point.reach+=s*share;
        point.skyContrast+=fieldSkyExcess(around[0].w,skyRoot,weights)*part;
        lampsAll+=lampsAround*part;
        lampsGuess+=lampsAround*fade;
#endif
        hidden+=weights*fade;
        left-=share;
        // The small remainder is a level blend, not a view of the open sky.
        // On early exit a coarser grid still covers the receiver. Preserve the
        // real sky fade only at the outer boundary of the last level.
        if(left<.01*through) {
            if(level+1u<fieldLevels) outside=0.;
            break;
        }
    }
    // Trust in probes with low visibility of the place, from none at a weight of 1e-6 to all at 1e-3.
    float known=smoothstep(0.,1.,log2(max(hidden,1.e-6)*1.e6)*.1);
    // In a corner with low visibility the visible probes share their light, which avoids a dark line at the foot of a
    // wall. A place fully behind a wall gets only fieldUnseen of the light around it. Beyond the field the sky is open.
    // The rays of a probe use neither, because the leak would accumulate over the bounces.
#ifndef DIFFUSE_CAPTURE
    float4 around=0.;
    float aroundRest=0.;
    float blank=left*(1.-known)*fieldUnseen;
    [branch] if(blank>1.e-4) around=blank*fieldAround(base,p+n*.1,aroundRest);
    aroundRest*=blank;
    light.bounce+=around.rgb;
    light.sky+=around.a;
    guess*=known/max(hidden,1.e-9);
    light.bounce+=left*guess.rgb;
    light.sky+=left*guess.a;
#endif
#ifdef FIELD_SPLIT
    light.rest+=left*dim*known/max(hidden,1.e-9);
#ifndef DIFFUSE_CAPTURE
    light.rest+=aroundRest;
#endif
#endif
    light.sky=saturate(light.sky+outside);
#ifdef FIELD_ONLY
    float blind=left*known/max(hidden,1.e-9);
    light.far+=blind*farGuess;
    light.open+=blind*openGuess;
    light.open.x+=outside+around.a;
    light.far.x+=aroundRest;
#endif
#ifdef LIGHT_POINTS
    float shared=left*known/max(hidden,1.e-9);
    [unroll] for(int i=0;i<4;++i) rows[i]+=shared*guesses[i];
    rows[0]+=around;
    rows[0].w+=outside;
    [unroll] for(int m=0;m<2;++m) {
        spread[m].squares+=shared*spreadGuess[m].squares;
        spread[m].mixed+=shared*spreadGuess[m].mixed;
    }
    float bright=dot(rows[0].rgb,fieldGrey);
    // Unsupported fallbacks and the sky beyond the grid provide no
    // evidence of disagreement, but still contribute to the mean.
    point.skyContrast=saturate(point.skyContrast/max(rows[0].w,1.e-9));
    point.shape.x=spread[0].narrow(bright,float3(dot(rows[1].rgb,fieldGrey),dot(rows[2].rgb,fieldGrey),dot(rows[3].rgb,fieldGrey)));
    point.shape.y=spread[1].narrow(rows[0].w,float3(rows[1].w,rows[2].w,rows[3].w));
    point.shape.z=saturate((lampsAll+shared*lampsGuess)/max(bright,1.e-9));
    // Every probe applies its own nonlinear response. The response of the blend is slightly weaker, so it is scaled to
    // match the light above for the normal of the surface.
    float4 own=fieldBend(rows[0],rows[1],rows[2],rows[3],point.shape.xxxy,point.shape.z,n),exact=float4(light.bounce,light.sky);
    float4 scale=select(own>1.e-6,min(exact/max(own,1.e-6),4.),1.);
    point.mean=rows[0]*scale;
    point.x=rows[1]*scale;
    point.y=rows[2]*scale;
    point.z=rows[3]*scale;
#endif
    return light;
}
#ifdef FIELD_ONLY
// Evaluates a mean and three slopes for one direction, with half the slope of a linear reconstruction. The full slope
// darkens surfaces beside a bright opening too much.
float fieldToward(float4 field,float3 d) { return max(0.,field.x+1.5*dot(field.yzw,d)); }
#endif
#if !defined(DIFFUSE_CAPTURE) && !defined(FIELD_ONLY)
// Open share of the emitters' own light behind the bodies near this place, body-shade.slang. Each emitter is weighted
// by its unoccluded light at this place, and its penumbra follows its apparent width.
float shadePanels(uint base,float3 p,float3 n) {
    uint emitters=GRID[base+3u];
    float sum=0.,open=0.;
    [loop] for(uint j=0u;j<emitters;++j) {
        float3 d;
        float distance,solid;
        float3 light=emitterPoint(base,GRID[base+12u+j],p,.5,d,distance,solid);
        float weight=dot(light,float3(.2126,.7152,.0722))*solid/(PI+solid);
        // Light of the probes fades past the edge that a panel can see, so its shade does as well.
        float facing=.5+.5*dot(n,d);
        weight*=facing*facing;
        if(weight<=0.) continue;
        sum+=weight;
        open+=weight*shadeLamp(p,d,distance,clamp(sqrt(solid/PI),.001,1.));
    }
    return sum>0.?open/sum:1.;
}
#endif
#if !defined(DIFFUSE_CAPTURE) && !defined(FIELD_ONLY) && !defined(LIGHT_POINTS)
// The light of fieldLight from the points around a pixel, for a surface with the normal n.
FieldLight fieldPoints(uint base,PointView view,float3 n
#ifdef RAYSYNAPSE_EXPERIMENTAL_BLEND_POINTS
                       ,bool testPlane,out bool backed
#endif
) {
    uint info=GRID[base+23u],start=GRID[info+28u];
    int2 blocks=int2(int(GRID[info+29u]),int(GRID[info+30u]));
    float4 mean=0.,x=0.,y=0.,z=0.;
    float3 shape=0.;
    float weights=0.;
#ifdef FIELD_SPLIT
    float rest=0.,least=1.,most=0.;
    float4 lamp=0.;
#endif
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
    float4 removed=0.;
#endif
#if defined(RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE) && defined(BARE_CAMERA) && !defined(RAYSYNAPSE_GRID_FRONT)
    // Issue adjacent records together. Preserve both layers and accumulation order.
    [loop] for(uint group=0u;group<8u;group+=2u) [ForceUnroll] for(uint col=0;col<2u;++col) {
        uint k=group+col;
#else
    [loop] for(uint k=0u;k<8u;++k) {
#endif
        float near;
        uint at;
#ifdef RAYSYNAPSE_EXPERIMENTAL_BLEND_POINTS
        float w=pointWeight(view,start,blocks,k,at,near,testPlane);
#else
        float w=pointWeight(view,start,blocks,k,at,near);
#endif
        if(w<=0.) continue;
        mean+=w*float4(fieldHalf(GRID[at+2u]),fieldHalf(GRID[at+3u]));
        x+=w*float4(fieldHalf(GRID[at+4u]),fieldHalf(GRID[at+5u]));
        y+=w*float4(fieldHalf(GRID[at+6u]),fieldHalf(GRID[at+7u]));
        z+=w*float4(fieldHalf(GRID[at+8u]),fieldHalf(GRID[at+9u]));
        uint form=GRID[at+12u];
        shape+=w*float3(uint3(form,form>>11u,form>>22u)&uint3(2047u,2047u,1023u));
#if defined(FIELD_SPLIT) && defined(WEB) && !defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
        // Keep the original camera WGSL order. Slang preserves the order of these reads.
        rest+=w*f16tof32(GRID[at+10u]&0xffffu);
#endif
#if defined(FIELD_SPLIT) || defined(RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY)
        uint hue=GRID[at+11u];
#endif
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
        if(GRID[base+3u]==0u) {
            float blocked=f16tof32(hue&65535u);
            removed+=w*blocked*float4(fieldHalf(GRID[at+3u]).y,fieldHalf(GRID[at+5u]).y,
                                      fieldHalf(GRID[at+7u]).y,fieldHalf(GRID[at+9u]).y);
            hue&=0xff000000u;
        }
#endif
#ifdef FIELD_SPLIT
#if !defined(WEB) || defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
        rest+=w*f16tof32(GRID[at+10u]&0xffffu);
#endif
        float4 root=float4(uint4(hue,hue>>8u,hue>>16u,hue>>24u)&255u)/255.;
        lamp+=w*root*root;
        if(w>1.e-3) { least=min(least,root.w*root.w); most=max(most,root.w*root.w); }
#endif
        weights+=w;
    }
#ifdef RAYSYNAPSE_EXPERIMENTAL_BLEND_POINTS
    backed=weights>.005;
#endif
    float scale=1./max(weights,1.e-30);
    shape=shape*scale*float3(1.5/2047.,1.5/2047.,1./1023.)-float3(.5,.5,0.);
    float4 arriving=fieldBend(mean*scale,x*scale,y*scale,z*scale,shape.xxxy,shape.z,n);
    FieldLight light;
    float3 unperturbed=fieldBend(mean*scale,x*scale,y*scale,z*scale,shape.xxxy,shape.z,view.face).rgb;
    arriving.rgb=fieldHorizon(unperturbed,arriving.rgb,dot(view.face,n));
    light.bounce=arriving.rgb;
    light.sky=saturate(arriving.a);
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
    light.blockedSky=0.;
    // The directional response is nonlinear. Evaluate the corrected lobe before subtracting.
    [branch] if(any(removed!=0.)) {
        float4 m=(float4(mean.w,x.w,y.w,z.w)-removed)*scale;
        float corrected=fieldBend(m.xxxx,m.yyyy,m.zzzz,m.wwww,shape.yyyy,0.,n).w;
        light.blockedSky=max(0.,light.sky-saturate(corrected));
    }
#endif
#ifdef FIELD_SPLIT
    light.rest=rest*scale*dot(arriving.rgb,float3(.2126,.7152,.0722));
    light.lamp=lamp.rgb*scale;
    // Where a body touches the ground its shadow is sharper than the spacing of the points.
    light.panels=most-least>panelSpread?-1.:lamp.a*scale;
#endif
    return light;
}
bool fieldOn() { return frame.bounce.w<0. && (GRID[uint(-frame.bounce.w)+10u]&8u)!=0u; }
// For a closed box the silhouette is the intersection of angular intervals in
// three coordinate planes. Fold the centre into the positive octant, project
// the two silhouette corners onto the emitter plane and keep the tightest
// signed clearance. A distant occluder makes a softer edge at the receiver.
float boxClearance(float3 centre,float3 r,float3 ray,float radius) {
    float3 d=ray*select(centre<0.,float3(-1.),float3(1.));
    float3 lo=abs(centre)-r,hi=abs(centre)+r;
    if(any(lo>max(d,0.)+radius)) return radius;
    float3 x=select(lo.yzx<0.,lo,hi);
    float3 y=select(lo<0.,lo.yzx,hi.yzx);
    float3 a=(lo.yzx*d-x*d.yzx)*rsqrt(max(x*x+lo.yzx*lo.yzx,1.e-10));
    float3 b=(lo*d.yzx-y*d)*rsqrt(max(y*y+lo*lo,1.e-10));
    float3 edge=select(max(lo,lo.yzx)>0.,max(a,b),float3(-radius));
    return max(edge.x,max(edge.y,edge.z));
}
float3 gridSample(uint at,float3 r,uint face,bool curved,uint channel) {
    uint info=GRID[at+24u+face];
    uint2 size=gridSize(info);
    float2 coord=gridUV(r,face);
    float2 uv=curved?coord*(float2(size)-1.):clamp(coord*float2(size)-.5,0.,float2(size)-1.);
    uint2 lo=uint2(uv),hi=min(lo+1u,size-1u);
    float2 f=frac(uv);
    uint start=gridCell(uint(-frame.bounce.w),info&65535u)+channel;
    uint row0=start+16u*lo.y*size.x,row1=start+16u*hi.y*size.x;
    return lerp(lerp(gridRGB(row0+16u*lo.x),gridRGB(row0+16u*hi.x),f.x),
                lerp(gridRGB(row1+16u*lo.x),gridRGB(row1+16u*hi.x),f.x),f.y);
}

// Keep the reflected contribution. Resolve the visible solid angle of a
// single area light and the near-field visibility at the actual fragment.
// General mesh blockers use the triangle solve instead.
float3 resolveArea(uint base,uint self,float3 p,float3 n,bool curved,float3 reflected) {
    uint emitter=GRID[base+12u];
    if(self==emitter) return reflected;
    uint at=gridShape(base,emitter);
    SurfaceBound source=gridBound(at);
    float3 target=source.centre.xyz-p;
    float3 size=source.radii();
    uint k=GRID[at+19u];
    float side=-dot(target,gridVector(at+4u+4u*k).xyz);
    float4 emission=gridVector(at+20u);
    float area=4.*size[(k+1u)%3u]*size[(k+2u)%3u];
    float radius=sqrt(area*.31830988618);
    float3 mesh=side*emission.w<0.?float3(0.):areaReturn(emission.xyz,n,target,abs(side)-size[k],area);
    uint u=(k+1u)%3u,v=(k+2u)%3u;
    float3 lightU=gridVector(at+4u+4u*u).xyz*size[u];
    float3 lightV=gridVector(at+4u+4u*v).xyz*size[v];
    SurfaceBound receiver=gridBound(gridShape(base,self));
    float visibility=1.,contact=1.,total=1.;
    float3 incoming=0.;
    float occupied=0.;
    [loop] for(uint j=0u;j<GRID[base];++j) {
        if(j==self || j==emitter) continue;
        uint shape=gridShape(base,j);
        SurfaceBound b=gridBound(shape);
        if(b.centre.w==3.) continue;
        float3 o=b.local(b.centre.xyz-p);
        float3 r=b.radii();
        float3 d=b.local(target);
        float clearance=radius;
        if(b.centre.w==2.) {
            float3 q=o/r,v=d/r;
            float t=dot(q,v)/max(dot(v,v),.000001);
            if(t>0. && t<1.) clearance=(length(q-t*v)-1.)*min(r.x,min(r.y,r.z))/t;
            float gap=length(q)-1.;
            contact=min(contact,saturate(gap/.12));
        } else {
            // Only join surfaces sharing the same plane and direction. In
            // particular, do not mix the two sides of a thin wall.
            float3 localNormal=b.local(n);
            float3 gap=abs(o)-r;
            uint face=gridFace(localNormal);
            uint axis=face/2u;
            bool sameSide=abs(localNormal[axis])>.99999 && localNormal[axis]*o[axis]<0.;
            if(sameSide && abs(gap[axis])<.0002) {
                if(!curved && all(gap<.2)) {
                    // A nearby parallel floor can sit behind a thin wall.
                    // Join only if the closest point belongs to both surfaces.
                    float3 border=p+b.world(sign(o)*max(gap,0.));
                    if(all(abs(receiver.local(border-receiver.centre.xyz))<=receiver.radii()+.0002)) {
                        float f=1.-smoothstep(0.,.2,length(max(gap,0.)));
                        reflected+=f*gridSample(shape,-o/r,face,false,9u);
                        total+=f;
                    }
                }
                continue;
            }
            // A plane with the whole emitter on the receiver's side cannot
            // hide the light. The angular test by itself is an infinite line.
            float3 reach=sign(o)*d;
            if(!any(gap>max(float3(0.),reach+abs(b.local(lightU))+abs(b.local(lightV)))))
                clearance=boxClearance(o,r,d,radius);
            // The nearest perpendicular face replaces some of the incident
            // hemisphere with its own outgoing radiance. A white lit blocker
            // can increase this term. Multiplying by visibility loses it.
            if(all(gap<.18) && dot(n,b.centre.xyz-p)+dot(abs(localNormal),r)>.001) {
                float3 dist=max(gap,0.);
                float separation=length(dist);
                float3 nearest=sign(o)*dist;
                uint hit=gridFace(-nearest);
                // Cosine-weighted solid angle of a vertical half-strip of
                // height h is (1 - d / sqrt(d*d + h*h)) / 2. Add only the
                // difference from the sample half a footprint away.
                float h=.18;
                float f=.5*max(0.,.4472135955-separation*rsqrt(separation*separation+h*h));
                f*=1.-abs(localNormal[hit/2u]);
                // A back-facing receiver cannot see a direct sample through
                // its own wall. Use only the filtered reflection at that join.
                // Fade over the angular width of the light. Its centre may
                // cross the tangent plane while part of it is still visible.
                float span=abs(dot(n,lightU))+abs(dot(n,lightV))+.00001;
                float direct=smoothstep(-span,span,dot(n,target));
                float3 outgoing=lerp(gridSample(shape,-o/r,hit,false,9u)*gridRGB(shape+16u),
                                     gridSample(shape,-o/r,hit,false,6u),direct);
                incoming+=f*outgoing;
                occupied+=f;
            }
        }
        visibility=min(visibility,smoothstep(-radius,radius,clearance));
    }
    float3 indirect=reflected/total;
    indirect=indirect*(1.-min(occupied,1.))+incoming/max(1.,occupied);
    return indirect*contact+mesh*visibility;
}

float3 diffuseGrid(uint id,float3 p,float3 n) {
    uint base=uint(-frame.bounce.w);
    id=gridSlot(base,id);
    if(id==65534u) return 0.;
    uint at=gridShape(base,id);
    SurfaceBound b=gridBound(at);
    float3 r=b.local(p-b.centre.xyz)/b.radii();
    float3 localNormal=b.local(n);
    uint face=gridFace(localNormal);
    if((GRID[base+10u]&4u)!=0u) {
        // One representative per direction. Blend incident irradiance as
        // a function of the normal, without hard bands on rounded meshes.
        float3 value=0.;
        [unroll] for(uint k=0u;k<3u;++k) {
            uint other=2u*k+(localNormal[k]<0.?1u:0u);
            uint index=GRID[at+24u+other]&65535u;
            value+=localNormal[k]*localNormal[k]*gridRGB(gridCell(base,index)+9u);
        }
        return value;
    }
    if(b.centre.w==2.) {
        face=gridFace(r);
        r/=max(.0001,abs(r[face/2u]));
    }
    float3 value=gridSample(at,r,face,b.centre.w==2.,9u);
    [branch] if((GRID[base+10u]&2u)!=0u) {
        // Several neighbouring blockers can cover the whole emitter together.
        // Neither the soft silhouette approximation nor a coplanar neighbour
        // may introduce light into a region with no measured transport.
        if(!any(value>0.) && !any(gridSample(at,r,face,b.centre.w==2.,3u)>0.)) return 0.;
        value=resolveArea(base,id,p,n,b.centre.w==2.,value);
    }
    return value;
}
#endif
#undef GRID
