// SPDX-License-Identifier: MIT
// What a surface gets from a light probe, beside the sum over all directions. See main.cpp.
#include "raysynapse/device/shaders/light-shape.slang"
RWStructuredBuffer<float4> results : register(u0);

// The light from a direction: 0 even light, 1 half a sky, 2 a tilted opening, 3 sun-lit ground under a sky,
// 4 two openings on opposite sides.
float3 radiance(uint light,float3 d) {
    if(light==0u) return float3(1.,.5,.25);
    if(light==1u) return d.y>0.?1.:0.;
    if(light==2u) return dot(d,normalize(float3(1.,1.,.5)))>.5?float3(1.,.8,.6):float3(.1);
    if(light==3u) return d.y>0.?float3(.4,.6,1.):float3(.5,.4,.3);
    return abs(d.x)>.6?1.:.05;
}
float3 ray(uint i,uint count) {
    float y=1.-(2.*float(i)+1.)/float(count),a=2.39996323*float(i),r=sqrt(1.-y*y);
    return float3(r*cos(a),y,r*sin(a));
}
// X: the light. Y: the normal, one of 64.
[numthreads(1,1,1)]
void shapeSample(uint3 id:SV_DispatchThreadID) {
    static const uint count=16384u;
    float3 n=ray(id.y,64u),mean=0.,x=0.,y=0.,z=0.,exact=0.;
    if(id.y<3u) n=float3(0.,1.-float(id.y),id.y==1u?1.:0.); // Up, sideways and down.
    FieldMoments moments;
    moments.squares=moments.mixed=0.;
    for(uint i=0u;i<count;++i) {
        float3 d=ray(i,count),light=radiance(id.x,d)/float(count);
        mean+=light;
        x+=light*d.x;
        y+=light*d.y;
        z+=light*d.z;
        moments.add(d,dot(light,fieldGrey));
        exact+=light*4.*max(dot(n,d),0.);
    }
    float narrow=moments.narrow(dot(mean,fieldGrey),float3(dot(x,fieldGrey),dot(y,fieldGrey),dot(z,fieldGrey)));
    float4 shape=fieldShape(fieldShapePack(float3(narrow,0.,0.),0.));
    float4 got=fieldBend(float4(mean,0.),float4(x,0.),float4(y,0.),float4(z,0.),shape.xxxx,shape.w,n);
    // A receiver looks up at a skylight. A flat ledge blocks it only between the two endpoints.
    if(id.x==0u && id.y==0u) {
        float3 up=float3(0.,1.,0.);
        float near=fieldSkyCrossing(.25*up,-up,1.,up);
        results[640]=float4(near,fieldSkyCrossing(-.25*up,-up,1.,up),
                            fieldSkyCrossing(.9*up,-up,1.,up),fieldSkyCrossing(.25*up,up,1.,up));
        // A coplanar hit, a hit within half the distance tolerance and two weighted votes.
        results[641]=float4(fieldSkyCrossing(float3(1.,0.,0.),-up,1.,up),
                            fieldSkyCrossing(.0005*up,-up,.99,up),
                            fieldSkyTransmission(.5*near,1.),fieldSkyTransmission(near,.25));
        // A distant directional source over nearby balanced light has no
        // directional inverse range. A finite emitter does, until it fills the view.
        results[642]=float4(fieldRangeFit(up,up*.75,1.),fieldRangeFit(up,up-up,2.),
                            fieldRangeFit(0.,up,1.),fieldRangeFit(up,-up,1.));
        results[643]=float4(fieldRangeGain(up,up,1.,.25,1.),fieldRangeGain(-up,up,1.,1.,1.),
                            fieldRangeGain(up,up,1.,1.,1.),fieldRangeGain(up,up,1.,0.,1.));
        results[644]=float4(fieldRangeWeight(1.,0.),fieldRangeWeight(1.,1./32.),
                            fieldRangeWeight(1.,1./16.),fieldRangeWeight(1.,1.));
        // All rays parallel, a known cone, half precision overshoot and balanced sky.
        float spread=fieldSkySpread(.4375,.5);
        results[645]=float4(fieldSkySpread(.5,.5),spread,fieldSkySpread(.5001,.5),fieldSkySpread(0.,0.));
        // A nearby ceiling still blocks the opening. The same plane farther
        // away or tilted may miss its rim. A plane behind the receiver still misses.
        results[646]=float4(fieldSkyCrossing(.25*up,-up,1.,up,spread),
                            fieldSkyCrossing(.25*up,float3(.8660254,-.5,0.),1.,up,spread),
                            fieldSkyCrossing(.4*up,-up,1.,up,spread),
                            fieldSkyCrossing(-.25*up,-up,1.,up,spread));
        // A folded blocker, the receiver itself, a distant hit and a stale one.
        results[647]=float4(fieldNearHit(.125,1.,.6,false),fieldNearHit(.125,1.,0.,false),
                            fieldNearHit(.6,1.,.6,false),fieldNearHit(.125,1.,.6,true));
        results[648]=float4(fieldThrough(.75,1.),fieldThrough(.875,1.),fieldThrough(1.,1.),fieldThrough(0.,1.));
        // One cell sideways from a point source, a hemisphere, balanced light and a far disk.
        float3 across=float3(1.,0.,0.);
        results[649]=float4(fieldRangeGain(across,up,1.,.5,1.),fieldRangeGain(across,up,1.,.5,0.),
                            fieldRangeGain(across,0.,1.,1.,1.),fieldRangeGain(across,up,1.,.5,.375));
        results[650]=float4(fieldRangeGain(across-up,up,1.,.5,1.),fieldRangeGain(-3.*up,up,1.,1.,1.),
                            fieldRangeGain(3.*across,up,1.,1.,1.),fieldRangeGain(across,0.,0.,0.,0.));
        // A lift can turn away from the receiver close to a probe.
        results[651]=float4(fieldThrough(1.,-1.),fieldThrough(1.,0.),fieldThrough(1.,.5),fieldThrough(1.,1.001));
        // A partial footprint, a nearby blocker, the receiver and a coincident probe.
        results[668]=float4(fieldCrossing(.75,.25,1.),fieldCrossing(1.,.25,1.),
                            fieldCrossing(1.,1.,1.),fieldCrossing(1.,1.,0.));
        results[669]=float4(fieldRefill(0.),fieldRefill(.04),fieldRefill(.16),fieldRefill(1.));
        // No visible light, half coverage, full coverage and a projected ratio of one.
        results[670]=float4(fieldHorizon(float3(0.,.5,1.),1.,1.),fieldHorizon(.5,1.,.5).x);
        float3 plain=float3(1.,.5,0.);
        results[671]=float4(fieldHorizon(plain,plain,1.),fieldHorizon(0.,0.,0.).x);
        float2 wall=fieldBlocker(.99,.1,1.,.9);
        float2 farHit=wall+fieldBlocker(.01,100.,1.,.9);
        results[672]=float4(fieldCrossing(wall.x,wall.y,1.),fieldCrossing(farHit.x,farHit.y,1.),
                            fieldBlocker(1.,.1,1.,0.));
        float weak=fieldRemaining(1.,0.,1.,1.,true);
        results[673]=float4(weak,fieldRemaining(weak,0.,1.,1.,true),
                            fieldRemaining(1.,0.,1.,1.,false),fieldRemaining(1.,.16,1.,1.,true));
        results[674]=float4(fieldRemaining(1.,0.,0.,1.,true),fieldRemaining(1.,0.,1.,0.,true),
                            fieldRemaining(1.,0.,1.,.5,true),fieldRemaining(1.,.02,.02,1.,true));
        // A narrow sky with its centre a quarter of the way up the face.
        // Compare a broad sky, one high above the horizon and one behind it.
        results[675]=float4(fieldSkyRim(.25,.5,.75,4.,1.),fieldSkyRim(.25,.5,.4,4.,1.),
                            fieldSkyRim(.75,.5,.75,4.,1.),fieldSkyRim(-.1,.5,.75,4.,1.));
        results[676]=float4(fieldSkyRim(.25,.5,.75,0.,1.),fieldSkyRim(.25,.5,.75,2.,1.),
                            fieldSkyRim(.25,.5,.75,3.,1.),fieldSkyRim(.25,0.,1.,4.,1.));
        results[677]=float4(fieldRimTransmission(1.,.25),fieldRimTransmission(1.,.375),
                            fieldRimTransmission(1.,.5),fieldRimTransmission(0.,0.));
        // A local blocker, the receiver itself, a foreground and a gap behind the sample.
        results[678]=float4(fieldScreenBlocker(.08,.1,.01,1.,.25),fieldScreenBlocker(.08,0.,.01,1.,.25),
                            fieldScreenBlocker(.3,.1,.01,1.,.25),fieldScreenBlocker(-.1,.1,.01,1.,.25));
        results[679]=float4(fieldReflectionTrust(0u),fieldReflectionTrust(1u<<8u),
                            fieldReflectionTrust(2u<<8u),fieldReflectionTrust(3u<<8u));
        results[680]=float4(fieldReflectionTrust(4u<<8u),fieldReflectionTrust(7u<<8u),
                            fieldReflectionTrust(8u<<8u),fieldReflectionTrust(0xfffff0ffu));
        // The largest hit uses every bit. A box still carries its shape in shade.
        uint last=fieldHitPack(2047u,fieldHitOffset(2047u,1048575u,false),true);
        uint box=fieldHitPack(9u,2u,false);
        results[681]=float4(fieldHitWord(last),fieldHitShape(last),fieldHitSun(last)?1.:0.,last==0xffffffffu?1.:0.);
        results[682]=float4(fieldHitWord(box),fieldHitShape(box),fieldHitSun(box)?1.:0.,fieldHitOffset(fieldMiss,0u,false));
        // Oversized mesh, excess shape, incomplete sky ray and exhausted mesh walk.
        results[683]=float4(fieldHitOffset(0u,1048576u,false),fieldHitOffset(2048u,8u,false),
                            fieldHitOffset(fieldMiss,0u,true),fieldHitOffset(9u,1u,false));
    }
    // The same world normal after either winding. Test the front, back,
    // a tangent and a ray just across the tangent for all four flag pairs.
    if(id.x<4u && id.y<4u) {
        float3 face=float3(-.6,.8,0.);
        float3 d=float3(0.,id.y==0u?-1.:1.,0.);
        if(id.y>=2u) d=float3(0.,id.y==2u?0.:1.e-7,1.);
        bool back=fieldBack(id.x,d,face);
        results[652u+4u*id.x+id.y]=float4(face,back?1.:0.);
    }
    uint at=2u*(64u*id.x+id.y);
    results[at]=float4(got.rgb,narrow);
    // The wide curve for lamps, as a control. It is wrong for a sky.
    results[at+1u]=float4(exact,fieldBend(float4(mean,0.),float4(x,0.),float4(y,0.),float4(z,0.),0.,1.,n).x);
}
