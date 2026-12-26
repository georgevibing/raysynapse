// A bolt of lightning as short lines of light. Each is a square on the screen that is never thinner than a pixel can
// show, and as much dimmer as it is wider, so a far bolt neither flickers nor vanishes. Lines add up without a mark where
// they meet. Mirrors gpu::detail::BoltPiece in engine/device/open-sky-bolt.hpp.
#ifndef OPEN_SKY_BOLT
#define OPEN_SKY_BOLT
struct BoltPiece {
    float4 from; // Metres from the camera. w: width of the channel in metres.
    float4 to;   // w: light of a metre of it, thousands of candela.
};
struct BoltCorner {
    float4 position:SV_Position;
    nointerpolation float4 ends:ENDS;   // Both ends in pixels.
    nointerpolation float4 light:LIGHT; // Radiance times pixels across. w: half of its width in pixels.
    nointerpolation float far:FAR;      // Kilometres to it.
};
static const float3 BOLT_COLOUR=float3(.86,1.,1.24); // At the three wavelengths of the sky.

// What the air leaves of light from a place `to` metres from the camera.
float3 boltLeft(float3 to) {
    float far=length(to)*.001, h=max(sky.eye.w,.0005); float3 loss=0;
    [unroll] for(int i=0;i<4;++i) loss+=airAt(max(0.,skyHeight(h,to.y*.001/max(far,1e-6),far*(i+.5)*.25))).loss;
    return exp(-loss*(.25*far));
}
// a, b: the ends in clip space. pixel: size of a pixel at one unit of depth. Vertices 0 to 5 make two triangles.
BoltCorner boltCorner(BoltPiece piece,uint k,float4 a,float4 b,float2 screen,float pixel) {
    BoltCorner o; o.position=float4(2,2,2,1); o.ends=0; o.light=0; o.far=0;
    const float closest=.5;
    if(piece.to.w<=0. || (a.w<closest && b.w<closest)) return o;
    float whole=length(piece.to.xyz-piece.from.xyz);
    if(a.w<closest) { float t=(closest-a.w)/(b.w-a.w); a=lerp(a,b,t); whole*=1.-t; }
    else if(b.w<closest) { float t=(closest-b.w)/(a.w-b.w); b=lerp(b,a,t); whole*=1.-t; }
    float2 from=(a.xy/a.w*float2(.5,-.5)+.5)*screen, to=(b.xy/b.w*float2(.5,-.5)+.5)*screen;
    float depth=.5*(a.w+b.w), metres=depth*pixel, blur=max(1.,.5*piece.from.w/metres), reach=blur+1.;
    if(any(max(from,to)<-reach) || any(min(from,to)>screen+reach)) return o;
    float2 along=to-from; float size=length(along);
    along=size>1e-3 ? along/size : float2(1,0);
    float end=k==1u||k==2u||k==4u ? 1. : 0., side=k==2u||k==4u||k==5u ? 1. : -1.;
    float2 at=lerp(from,to,end)+along*((2.*end-1.)*reach)+float2(-along.y,along.x)*(side*reach);
    float4 clip=lerp(a,b,end);
    o.position=float4((at/screen*float2(2,-2)+float2(-1,1))*clip.w,clip.z,clip.w);
    o.ends=float4(from,to);
    // The light of this piece spread over the pixels that it covers.
    o.light=float4(BOLT_COLOUR*boltLeft(.5*(piece.from.xyz+piece.to.xyz))*(piece.to.w*whole/(metres*metres*max(size,1e-2))),blur);
    o.far=.0005*length(piece.from.xyz+piece.to.xyz);
    return o;
}
// How bright it is at a place, in pixels: a tent, whose samples add up to the same wherever the line lies between the
// pixels. So the thinnest line is two pixels wide and does not flicker, and a bright one is no wider than a faint one.
// Both ends fade over the same length, and two pieces that meet add up to one line.
float boltShape(float2 at,float4 ends,float half) {
    float2 v=ends.zw-ends.xy, p=at-ends.xy; float size=max(1e-2,length(v)); v/=size;
    float s=dot(p,v), across=dot(p,float2(-v.y,v.x));
    return max(0.,1.-abs(across)/half)/half*max(0.,smoothstep(-half,half,s)-smoothstep(-half,half,s-size));
}
// What clouds and rain leave of its light. clouds and places: the picture of the clouds of this view, and where they are,
// as cloudsOver() reads them. far: kilometres to the bolt.
float boltSeen(float4 clouds,float4 places,float far) {
    return lerp(1.,clouds.a,saturate(1.02-1.02*exp(-max(0.,far-places.y)/max(.01,places.x-places.y))));
}
#endif
