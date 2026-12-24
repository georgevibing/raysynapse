// SPDX-License-Identifier: MIT
// How a light probe remembers its light and turns it to a surface, diffuse-grid.slang.
// tools/light-shape runs this file on the CPU against the exact answer.
#pragma once
static const float3 fieldGrey=float3(.2126,.7152,.0722);
// How a light spreads over directions: the products of a direction with itself and with its next axis.
struct FieldMoments {
    float3 squares,mixed;
    [mutating] void add(float3 d,float power) {
        squares+=power*d*d;
        mixed+=power*d*d.yzx;
    }
    // How narrow the light is around the direction of its slope, from 1 for a single ray through 0 for
    // even light to -.5 for a ring around it. Light from two opposite sides has no main direction. It
    // fades there, or a small change would turn it.
    float narrow(float mean,float3 slope) {
        float size=length(slope);
        float3 axis=slope/max(size,1.e-9);
        float along=dot(squares,axis*axis)+2.*dot(mixed,axis*axis.yzx);
        return clamp((1.5*along-.5*dot(squares,1.))/max(mean,1.e-7),-.5,1.)*saturate(10.*size/max(mean,1.e-7));
    }
};
// What a probe keeps beside a mean and three slopes, which cannot tell an open sky from a lamp in a grey
// room: how narrow all light is, the light without what comes straight from emitters and the open sky,
// then the emitters' share of all light. A byte each.
uint fieldShapePack(float3 narrow,float lamps) {
    uint4 code=uint4(saturate(float4((narrow+.5)/1.5,lamps))*255.+.5);
    return code.x|(code.y<<8u)|(code.z<<16u)|(code.w<<24u);
}
float4 fieldShape(uint word) {
    float4 code=float4(uint4(word,word>>8u,word>>16u,word>>24u)&255u)/255.;
    return float4(code.xyz*1.5-.5,code.w);
}
// Irradiance over pi from a mean, three slopes and that shape: the first three bands of a light that is
// the same all around its main direction, exact for even light and for half a sky. A lamp nearby shines
// at another angle on the probe than on the surface. Its share takes a wider curve with the same mean and
// slope, which forgives that.
float4 fieldBend(float4 mean,float4 x,float4 y,float4 z,float4 narrow,float lamps,float3 n) {
    float4 slope=sqrt(x*x+y*y+z*z);
    float4 along=clamp((x*n.x+y*n.y+z*n.z)/max(slope,1.e-9),-1.,1.);
    float4 light=max(mean+2.*min(slope,.98*mean)*along+mean*narrow*(1.875*along*along-.625),0.);
    [branch] if(lamps>0.) {
        float3 strength=min(slope.rgb/max(mean.rgb,1.e-6),.98);
        float3 power=1.+2.*strength,even=(1.-strength)/(1.+strength);
        float3 wide=mean.rgb*(even+(1.-even)*(power+1.)*pow(max(.5+.5*along.rgb,1.e-4),power));
        light.rgb=lerp(light.rgb,wide,lamps);
    }
    return light;
}
