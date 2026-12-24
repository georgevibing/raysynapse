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
        // A small glow in a large part shines with its own area, not with its box.
        SurfaceBound object=gridBound(at+28u);
        float2 h=float2(object.radii()[u],object.radii()[v]);
        area*=saturate(asfloat(GRID[root-1u])*(emission.w!=0.?1.:.5)/max(4.*h.x*h.y,1.e-12));
    }
    distance-=.0003;
    solid=area*projected/max(d2*sqrt(d2),1.e-9);
    return emission.xyz;
}
// A field of light probes in nested boxes around the camera. Each box has the same number of
// probes at twice the spacing of the one inside it. Probes keep their place in the world: when the
// camera moves, only those that enter at the border start again. Nothing here belongs to a surface
// or a draw, so no surface pattern shows and a moving character reads the same smooth light.
// A probe always looks in the same 256 directions, the texels of a 16x16 octahedral map. It
// remembers the plane each ray met and the light that came back, so a still scene gives a still
// picture and a thin wall stays a wall. It takes 527 words: its world cell, its age (bit 31 when
// inside a solid, bits 16 to 18 its steps), 16 halves of first-order spherical harmonics (light and
// open sky), the 256 planes as a half distance and an octahedral normal, its step out of a nearby
// surface, the 256 colours, the brightness and colour that come straight from emitters and the shape of
// the light, fieldShape. Word 23 of the header leads to 28 words: the centre and the inner spacing,
// then the distant sky's irradiance over pi as a mean and three slopes, the sun, and the strengths that
// the traced occlusion pass needs. Word 31 counts the boxes behind it, fieldMovers.
// Probes start at word 27.
static const int3 fieldSize=int3(16,8,16);
static const uint fieldProbes=2048u,fieldStride=527u,fieldLevels=4u;
// Floors and walls often stand on whole metres. Keep the probes off them.
static const float3 fieldShift=float3(.37,.31,.43);
float fieldSpacing(uint base,uint level) { return asfloat(GRID[GRID[base+23u]+3u])*float(1u<<level); }
int3 fieldOrigin(uint base,uint level) {
    return int3(floor(gridRGB(GRID[base+23u])/fieldSpacing(base,level)-fieldShift+.5))-fieldSize/2;
}
uint fieldKey(uint base,int3 cell) {
    uint3 c=uint3(cell)&1023u;
    return c.x|(c.y<<10u)|(c.z<<20u)|(GRID[base+31u]<<30u);
}
uint fieldSlot(uint base,uint level,int3 cell) {
    uint3 c=uint3(cell&(fieldSize-1));
    return GRID[base+27u]+fieldStride*(level*fieldProbes+c.x+16u*(c.z+16u*c.y));
}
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
// How much of a place a probe sees. The four nearest rays each met a plane. The place is hidden
// from a ray when it lies behind that plane by more than a curved or bent surface would explain.
// A flat wall explains less. The place was lifted from a surface at foot with the normal n. A wall that
// stands in front of that surface hides the place sooner. It takes all rays that met something to say
// so, and no normals that turn a little from ray to ray, which tell of a curve. An animated mesh is
// never a wall: it has moved on since the ray met it, and left a dark spot there. A ray that met nothing
// passes beside the place, so it goes by the wall as well.
float fieldSees(uint slot,float3 probe,float3 p,float3 foot,float3 n) {
    float2 uv=octahedral(normalize(p-probe))*16.-.5;
    int2 lo=int2(floor(uv));
    float2 f=uv-float2(lo);
    float seen=0.,met=0.,walls=0.,agree=0.,curve=0.;
    float4 facing[4]={float4(0),float4(0),float4(0),float4(0)};
    [unroll] for(int k=0;k<4;++k) {
        int2 c=lo+int2(k&1,k>>1);
        if(c.x<0||c.x>15) { c.x=clamp(c.x,0,15); c.y=15-c.y; }
        if(c.y<0||c.y>15) { c.y=clamp(c.y,0,15); c.x=15-c.x; }
        c=clamp(c,int2(0),int2(15));
        float2 b=select(int2(k&1,k>>1)==1,f,1.-f);
        float w=b.x*b.y;
        uint plane=GRID[slot+10u+uint(c.x+16*c.y)];
        if(plane==fieldOpenSky) continue;
        float3 m=octahedron(float2(float((plane>>16u)&255u),float(plane>>24u))/255.);
        float3 hit=probe+octahedron((float2(c)+.5)/16.)*f16tof32(plane&0x7fffu),delta=p-hit;
        float behind=-dot(delta,m)-.01,far=length(delta)+.02;
        seen+=w*(1.-smoothstep(.15,.35,behind/far));
        float thick=(plane&fieldAnimated)!=0u?0.:behind-max(0.,dot(foot-hit,n));
        walls+=w*smoothstep(.05,.15,thick/far);
        agree+=w*smoothstep(0.,.05,thick);
        // A fixed end: the compiler for Direct3D 12 cannot unroll up to k.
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
    // One ray in four is no sight. In a closed white room even a sliver would bounce on for ever.
    seen=saturate(seen*1.5-.5);
    return seen*seen;
}
// Three 9-bit mantissas and a shared exponent.
float3 fieldUnpack(uint w) {
    return float3(float(w&511u),float((w>>9u)&511u),float((w>>18u)&511u))*exp2(float(w>>27u)-24.);
}
float2 fieldHalf(uint word) { return float2(f16tof32(word&65535u),f16tof32(word>>16u)); }
#include "light-shape.slang"
// Light arriving at a surface from others, as irradiance over pi, and the open share of the sky.
// Traced occlusion takes the emitters' own light apart from the rest.
#if defined(FIELD_ONLY) || defined(LIGHT_POINTS) || (defined(OCCLUSION) && !defined(DIFFUSE_CAPTURE))
#define FIELD_SPLIT 1
static const bool fieldSplits=true;
#elif defined(PHOTOMETRIC) && !defined(DIFFUSE_CAPTURE) && !defined(BARE_CAMERA)
#define FIELD_SPLIT 1
static const bool fieldSplits=bodyPass; // Only bodies ask, shadePanels.
#endif
// Points that differ by more than this in the share of the emitters' light do not stand for a pixel.
static const float panelSpread=.06;
// What a place gets that no probe sees, as in a gap narrower than their spacing: a share of the light
// around it. In a slot of 0.5 m between tall blocks a wall gets 4 to 12% of the light outside from 1 m in.
static const float fieldUnseen=.1;
struct FieldLight {
    float3 bounce;
    float sky;
#ifdef FIELD_SPLIT
    float rest;  // The brightness of the bounce without what comes straight from emitters.
    float3 lamp; // The colour of those, at any brightness.
    float panels; // The share of it that bodies leave, or below 0 where a surface has to ask shadePanels.
#endif
#ifdef FIELD_ONLY
    // As a mean and three slopes, the bounce of `rest` and the open share of the sky. fieldToward reads them.
    float4 far,open;
#endif
};
// What the probes give a place as light from all sides, turned to a normal later. See points.slang.
struct FieldPoint {
    float4 mean,x,y,z; // Light, and the open share of the sky in w.
    float3 shape; // How narrow the light and the open sky are, and the emitters' share. See fieldShape.
};
#ifndef DIFFUSE_CAPTURE
// The mean light of the nearest probes, whether they see the place or not, and the open share of the sky.
// Rest: the brightness of that light without what comes straight from emitters.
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
            rest+=w*max(0.,dot(light.rgb,fieldGrey)-fieldHalf(GRID[slot+523u]).x);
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
    float left=1.,hidden=0.,outside=1.;
    float4 guess=0.;
#ifdef LIGHT_POINTS
    float4 rows[4]={float4(0),float4(0),float4(0),float4(0)},guesses[4]={float4(0),float4(0),float4(0),float4(0)};
    FieldMoments spread[2],spreadGuess[2];
    [unroll] for(int b=0;b<2;++b) spread[b].squares=spread[b].mixed=spreadGuess[b].squares=spreadGuess[b].mixed=0.;
    float lampsAll=0.,lampsGuess=0.;
#endif
    [loop] for(uint level=0u;level<fieldLevels;++level) {
        float s=fieldSpacing(base,level);
        int3 origin=fieldOrigin(base,level);
        // Look from a point lifted off the surface toward the viewer. Right at the foot of a wall the
        // floor before and behind it look alike.
        float3 seen=p+n*(.15*s)+v*min(.3*s,clear),at=p+n*(.1*s),q=at/s-fieldShift,inside=q-float3(origin);
        float3 border=min(inside,float3(fieldSize-1)-inside);
        float fade=saturate(min(border.x,min(border.y,border.z)));
        if(fade<=0.) continue;
        outside*=1.-fade;
        int3 lo=int3(floor(q));
        float3 f=q-float3(lo);
        float3 sum=0.;
        float open=0.,weights=0.,rest=0.,trust=1.;
#ifdef FIELD_ONLY
        float4 farAround=0.,openAround=0.;
#endif
#ifdef LIGHT_POINTS
        float4 around[4]={float4(0),float4(0),float4(0),float4(0)};
        FieldMoments spreadAround[2];
        [unroll] for(int m=0;m<2;++m) spreadAround[m].squares=spreadAround[m].mixed=0.;
        float lampsAround=0.;
#endif
        // Beside a ball the lifted point can lie inside it, where few probes see it. Then look once more
        // from straight above the surface. Both looks share one mean, so neither leaves an edge.
        [loop] for(uint look=0u;look<2u && trust>0.;++look) {
            [loop] for(uint k=0u;k<8u;++k) {
                int3 o=int3(int(k&1u),int((k>>1u)&1u),int(k>>2u)),cell=lo+o;
                // A new probe waits until it has looked everywhere once.
                uint slot=fieldSlot(base,level,cell),state=GRID[slot+1u],age=state&65535u;
                if(GRID[slot]!=fieldKey(base,cell)||age<8u||(state>>31u)!=0u) continue;
                float3 t=max(select(o==1,f,1.-f),.001);
                float3 probe=(float3(cell)+fieldShift)*s+fieldStep(slot,s),to=probe-p;
                float w=.5+.5*dot(normalize(to),n);
                w=w*w+.05;
                w*=fieldSees(slot,probe,seen,p,n);
                w*=t.x*t.y*t.z*min(float(age-7u),8.)*.125*trust;
                float2 a=fieldHalf(GRID[slot+2u]),b=fieldHalf(GRID[slot+3u]),c=fieldHalf(GRID[slot+4u]);
                float2 d=fieldHalf(GRID[slot+5u]),e=fieldHalf(GRID[slot+6u]),g=fieldHalf(GRID[slot+7u]);
                float2 h=fieldHalf(GRID[slot+8u]),j=fieldHalf(GRID[slot+9u]);
                float4 shape=fieldShape(GRID[slot+526u]);
                float4 arriving=fieldBend(float4(a,b.x,h.x),float4(b.y,c,h.y),float4(d,e.x,j.x),float4(e.y,g,j.y),shape.xxxz,shape.w,n);
                sum+=w*arriving.rgb;
                open+=w*arriving.a;
#ifdef LIGHT_POINTS
                around[0]+=w*float4(a,b.x,h.x);
                around[1]+=w*float4(b.y,c,h.y);
                around[2]+=w*float4(d,e.x,j.x);
                around[3]+=w*float4(e.y,g,j.y);
                // Probes lean different ways, so their shapes add up as moments and not as numbers.
                float bright=dot(float3(a,b.x),fieldGrey);
                float3 lean=float3(dot(float3(b.y,c),fieldGrey),dot(float3(d,e.x),fieldGrey),dot(float3(e.y,g),fieldGrey)),gap=float3(h.y,j);
                spreadAround[0].add(lean/max(length(lean),1.e-9),w*bright*shape.x);
                spreadAround[1].add(gap/max(length(gap),1.e-9),w*h.x*shape.z);
                lampsAround+=w*bright*shape.w;
#endif
#ifdef FIELD_SPLIT
                if(fieldSplits) {
                light.lamp+=w*fade*fieldUnpack(GRID[slot+525u]);
                // Take the lamps away before the curve: a lamp alone bends more than the whole.
                float3 grey=float3(.2126,.7152,.0722);
                float4 other=float4(dot(float3(a,b.x),grey),dot(float3(b.y,c),grey),dot(float3(d,e.x),grey),dot(float3(e.y,g),grey))-
                             float4(fieldHalf(GRID[slot+523u]),fieldHalf(GRID[slot+524u]));
                other.x=max(other.x,0.);
                rest+=w*fieldBend(other.xxxx,other.yyyy,other.zzzz,other.wwww,shape.yyyy,0.,n).x;
#ifdef FIELD_ONLY
                farAround+=w*other;
                openAround+=w*float4(h,j);
#endif
                }
#endif
                weights+=w;
            }
            trust=.15*(1.-smoothstep(.04,.16,weights));
            seen=p+n*(.2*s);
        }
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
        lampsAll+=lampsAround*part;
        lampsGuess+=lampsAround*fade;
#endif
        hidden+=weights*fade;
        left-=share;
        if(left<.01) break;
    }
    // How far to trust probes that barely see the place, from none at a weight of 1e-6 to all at 1e-3.
    float known=smoothstep(0.,1.,log2(max(hidden,1.e-6)*1.e6)*.1);
    // In a corner that probes barely see, those share their light, so no dark line follows the foot
    // of a wall. A place fully behind a wall gets none of it, only fieldUnseen of the light around it.
    // Beyond the field the sky is open. A probe's own rays get neither, or light would leak on and on.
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
    point.shape.x=spread[0].narrow(bright,float3(dot(rows[1].rgb,fieldGrey),dot(rows[2].rgb,fieldGrey),dot(rows[3].rgb,fieldGrey)));
    point.shape.y=spread[1].narrow(rows[0].w,float3(rows[1].w,rows[2].w,rows[3].w));
    point.shape.z=saturate((lampsAll+shared*lampsGuess)/max(bright,1.e-9));
    // Every probe bends its own light. The blend bends a little less, so scale it until it gives the
    // surface itself exactly the light above.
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
// What a mean and three slopes say of one direction, with half the lean of a straight line. The whole
// lean takes too much away beside a bright opening and leaves a dim room dark.
float fieldToward(float4 field,float3 d) { return max(0.,field.x+1.5*dot(field.yzw,d)); }
#endif
#if !defined(DIFFUSE_CAPTURE) && !defined(FIELD_ONLY)
// Open share of the emitters' own light behind the bodies near this place, body-shade.slang. Each
// emitter counts by what it would send here, and its shadow is as soft as it looks wide.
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
FieldLight fieldPoints(uint base,PointView view,float3 n) {
    uint info=GRID[base+23u],start=GRID[info+28u];
    int2 blocks=int2(int(GRID[info+29u]),int(GRID[info+30u]));
    float4 mean=0.,x=0.,y=0.,z=0.;
    float3 shape=0.;
    float weights=0.;
#ifdef FIELD_SPLIT
    float rest=0.,least=1.,most=0.;
    float4 lamp=0.;
#endif
    [loop] for(uint k=0u;k<8u;++k) {
        float near;
        uint at;
        float w=pointWeight(view,start,blocks,k,at,near);
        if(w<=0.) continue;
        mean+=w*float4(fieldHalf(GRID[at+2u]),fieldHalf(GRID[at+3u]));
        x+=w*float4(fieldHalf(GRID[at+4u]),fieldHalf(GRID[at+5u]));
        y+=w*float4(fieldHalf(GRID[at+6u]),fieldHalf(GRID[at+7u]));
        z+=w*float4(fieldHalf(GRID[at+8u]),fieldHalf(GRID[at+9u]));
        uint form=GRID[at+12u];
        shape+=w*float3(uint3(form,form>>11u,form>>22u)&uint3(2047u,2047u,1023u));
#ifdef FIELD_SPLIT
        rest+=w*f16tof32(GRID[at+10u]&0xffffu);
        uint hue=GRID[at+11u];
        float4 root=float4(uint4(hue,hue>>8u,hue>>16u,hue>>24u)&255u)/255.;
        lamp+=w*root*root;
        if(w>1.e-3) { least=min(least,root.w*root.w); most=max(most,root.w*root.w); }
#endif
        weights+=w;
    }
    float scale=1./max(weights,1.e-30);
    shape=shape*scale*float3(1.5/2047.,1.5/2047.,1./1023.)-float3(.5,.5,0.);
    float4 arriving=fieldBend(mean*scale,x*scale,y*scale,z*scale,shape.xxxy,shape.z,n);
    FieldLight light;
    light.bounce=arriving.rgb;
    light.sky=saturate(arriving.a);
#ifdef FIELD_SPLIT
    light.rest=rest*scale*dot(arriving.rgb,float3(.2126,.7152,.0722));
    light.lamp=lamp.rgb*scale;
    // Where a body touches the ground its shadow is sharper than the points are close.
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
