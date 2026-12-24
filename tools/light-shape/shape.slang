// SPDX-License-Identifier: MIT
// What a surface gets from a light probe, beside the sum over all directions. See main.cpp.
#include "engine/device/shaders/light-shape.slang"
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
    uint at=2u*(64u*id.x+id.y);
    results[at]=float4(got.rgb,narrow);
    // The wide curve for lamps, as a control. It is wrong for a sky.
    results[at+1u]=float4(exact,fieldBend(float4(mean,0.),float4(x,0.),float4(y,0.),float4(z,0.),0.,1.,n).x);
}
