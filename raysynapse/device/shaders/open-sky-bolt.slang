// A bolt of lightning as short lines of light. Each is a quad on the screen with a minimum width of about a pixel and
// its brightness reduced to match, so a far bolt neither flickers nor vanishes. Adjacent lines add up without a visible
// joint. Mirrors gpu::detail::BoltPiece in raysynapse/device/open-sky-bolt.hpp.
#ifndef OPEN_SKY_BOLT
#define OPEN_SKY_BOLT
#include "open-sky-cloud-rays.slang"
struct BoltPiece {
    float4 from; // Metres from the camera. w: width of the channel in metres, or below zero that of the glow around it.
    float4 to;
    float4 light; // Thousands of candela of a metre of it, at the three wavelengths of the sky.
};
struct BoltCorner {
    float4 position:SV_Position;
    nointerpolation float4 ends:ENDS;   // Both ends in pixels.
    nointerpolation float4 light:LIGHT; // Radiance times pixels across. w: half of its width in pixels, below zero for glow.
    nointerpolation float far:SPACE;    // Kilometres to it.
};

// Transmittance of the air to a place `to` metres from the camera.
float3 boltLeft(float3 to) {
    float far=length(to)*.001, h=max(sky.eye.w,.0005); float3 loss=0;
    [unroll] for(int i=0;i<4;++i) loss+=airAt(max(0.,skyHeight(h,to.y*.001/max(far,1e-6),far*(i+.5)*.25))).loss;
    return exp(-loss*(.25*far));
}
// a, b: the ends in clip space. pixel: size of a pixel at one unit of depth. Vertices 0 to 5 make two triangles.
BoltCorner boltCorner(BoltPiece piece,uint k,float4 a,float4 b,float2 screen,float pixel) {
    BoltCorner o; o.position=float4(2,2,2,1); o.ends=0; o.light=0; o.far=0;
    const float closest=.5;
    if(piece.light.y<=0. || (a.w<closest && b.w<closest)) return o;
    float whole=length(piece.to.xyz-piece.from.xyz);
    if(a.w<closest) { float t=(closest-a.w)/(b.w-a.w); a=lerp(a,b,t); whole*=1.-t; }
    else if(b.w<closest) { float t=(closest-b.w)/(a.w-b.w); b=lerp(b,a,t); whole*=1.-t; }
    float2 from=(a.xy/a.w*float2(.5,-.5)+.5)*screen, to=(b.xy/b.w*float2(.5,-.5)+.5)*screen;
    float depth=.5*(a.w+b.w), metres=depth*pixel, blur=max(1.,.5*abs(piece.from.w)/metres), reach=blur+1.;
    if(any(max(from,to)<-reach) || any(min(from,to)>screen+reach)) return o;
    float2 along=to-from; float size=length(along);
    along=size>1e-3 ? along/size : float2(1,0);
    float end=k==1u||k==2u||k==4u ? 1. : 0., side=k==2u||k==4u||k==5u ? 1. : -1.;
    float2 at=lerp(from,to,end)+along*((2.*end-1.)*reach)+float2(-along.y,along.x)*(side*reach);
    float4 clip=lerp(a,b,end);
    o.position=float4((at/screen*float2(2,-2)+float2(-1,1))*clip.w,clip.z,clip.w);
    o.ends=float4(from,to);
    // The light of this piece, divided by the pixels that it covers.
    o.light=float4(piece.light.rgb*boltLeft(.5*(piece.from.xyz+piece.to.xyz))*(whole/(metres*metres*max(size,1e-2))),piece.from.w<0. ? -blur : blur);
    o.far=.0005*length(piece.from.xyz+piece.to.xyz);
    return o;
}
// Brightness at a place, in pixels: a tent filter, whose samples have the same sum for every subpixel position. So the
// thinnest line is two pixels wide and does not flicker, and the width does not depend on the brightness. Both ends
// fade over the same length, so two adjacent pieces add up to one line.
float boltShape(float2 at,float4 ends,float half) {
    bool soft=half<0.; half=abs(half);
    float2 v=ends.zw-ends.xy, p=at-ends.xy; float size=max(1e-2,length(v)); v/=size;
    float s=dot(p,v), across=dot(p,float2(-v.y,v.x));
    float shape=max(0.,1.-abs(across)/half);
    if(soft) shape*=2.*shape*shape; // Bright in the middle, with a soft edge.
    return shape/half*max(0.,smoothstep(-half,half,s)-smoothstep(-half,half,s-size));
}
// Transmittance of clouds and rain in front of it. clouds and places: the rays of the clouds of this view, and where
// they are, as cloudsOver() reads them. rays and spot: of CloudOver. far: kilometres to the bolt. half: as
// BoltCorner::light.w. The glow is light of the line that rain and thin cloud scatter by a few degrees, so twice as
// much of it is transmitted. In clear air there is next to none, and thick cloud spreads it over the whole cloud.
float boltSeen(Texture2D<uint2> clouds,Texture2D<float4> places,SamplerState smooth,float2 uv,float far,float half,float4 rays,float2 spot) {
    // Rain hangs in front of a bolt and behind it, and its places are known for groups of pixels, so several are
    // averaged.
    float left=0., share=0.;
    [unroll] for(int i=0;i<8;++i) {
        float2 off=float2((i&1)!=0 ? 1. : -1.,(i&2)!=0 ? 1. : -1.); off=i<4 ? 12.*off : 5.*float2(off.x+off.y,off.x-off.y);
        float2 at=uv+off*sky.screen.zw; float4 p=places.SampleLevel(smooth,at+spot,0);
        share+=.125*saturate(1.02-1.02*exp(-max(0.,far-p.y)/max(.01,p.x-p.y))); left+=.125*cloudUnpack(clouds.Load(int3(clamp(int2(at*rays.xy),0,int2(rays.xy)-1),0))).seen.a;
    }
    [branch] if(half>0.) { float ends; return lerp(cloudMix(clouds,uv,rays.xy,rays.zw,0.,ends).a,1.,(1.-share)*(1.-share)); } // A thin line is blurred before it is dark.
    float seen=lerp(1.,left,share);
    return .005*seen+.2*(sqrt(seen)-seen);
}
#endif
