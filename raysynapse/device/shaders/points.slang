// Light points: smooth light terms of a view at one place in each block of 4x4 pixels, and at a second
// one where the block holds another surface. light-points.slang writes them into the light buffer
// and the camera pass mixes the points around a pixel. See light-points.hpp and docs/indirect-light.md.
// A point is thirteen words: 0 its key (the inverse axial depth, or the axial depth of a parallel view,
// 0 for none), 1 its normal, place in the block and unsmoothed openness, 2 to 9 light as in a probe,
// 10 the share of that light that does not come straight from emitters and the openness, both as
// halves, 11 the hue of the emitters and the share of their light that bodies leave, a byte each and
// as square roots, which keep dark values fine, 12 the shape of the light, fieldShape: how narrow it
// and the open sky are in 11 bits each and the emitters' share in 10.
static const uint pointStride=13u;
static const float pointReach=.03; // Metres off a point's plane beyond which a surface is another one.

uint encodeNormal(float3 n) {
    float2 o=n.xy/(abs(n.x)+abs(n.y)+abs(n.z));
    if(n.z<0.) o=(1.-abs(o.yx))*float2(o.x>=0.?1.:-1.,o.y>=0.?1.:-1.);
    uint2 q=uint2(round(saturate(o*.5+.5)*255.));
    return q.x|(q.y<<8u);
}
float3 decodeNormal(uint bits) {
    float2 o=float2(float(bits&255u),float((bits>>8u)&255u))/255.*2.-1.;
    float3 n=float3(o,1.-abs(o.x)-abs(o.y));
    if(n.z<0.) n.xy=(1.-abs(n.yx))*float2(n.x>=0.?1.:-1.,n.y>=0.?1.:-1.);
    return normalize(n);
}

#ifdef POINT_PLACE
// Position of a point, from its first two words. After horizon.slang.
struct Place {
    int2 pixel;
    float3 p,n; // From the eye.
};
bool placeFrom(uint2 words,int2 block,out Place place) {
    float key=asfloat(words.x);
    place.pixel=0;
    place.p=place.n=0.;
    if(key<=0.) return false;
    place.pixel=4*block+int2(int((words.y>>16u)&3u),int((words.y>>18u)&3u));
    place.p=positionAt(float2(place.pixel)+.5,(key-occlusion.depth.y)/occlusion.depth.x);
    place.n=decodeNormal(words.y);
    return true;
}
float3 toEye(float3 p) { return parallelView()?-occlusion.forward.xyz:-normalize(p); }
// Weights 1 2 2 2 1 on each axis give every cell of the 4 x 4 noise pattern the same total.
static const float pointTaps[5]={1.,2.,2.,2.,1.};
// Weight of a point for another one, two blocks away at most. Zero off its plane.
float pointBeside(Place place,Place near,int2 d) {
    float w=pointTaps[d.x+2]*pointTaps[d.y+2]*saturate(1.-abs(dot(near.p-place.p,place.n))/(.1*occlusion.right.w));
    float facing=saturate(dot(place.n,near.n));
    facing*=facing;
    facing*=facing;
    return w*facing*facing;
}
#endif

#ifdef POINT_READ
// Pixel data for the comparison with its points. Key: as in a point. On a plane it is linear on the screen, and slope
// is its change per pixel. Face: the plane of the surface, toward the viewer. Off: the metres off that plane for each
// metre of depth.
struct PointView {
    float2 pixel;
    float key;
    float2 slope;
    float3 face;
    float off;
    bool parallel;
};
// The weight of one of the eight points around a pixel, 0 for an empty one. At is its first word and
// near runs from 1 on the pixel's own plane to 0 far from it.
float pointWeight(PointView view,uint start,int2 blocks,uint k,out uint at,out float near
#if defined(RAYSYNAPSE_EXPERIMENTAL_BLEND_POINTS) || !defined(WEB) || defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
                  , bool backing=false
#endif
) {
    // A point lies at (1.5, 1.5) of its block, unless that pixel shows no surface or another one.
    int2 block=clamp(int2(floor((view.pixel-1.5)*.25))+int2(int(k&1u),int((k>>1u)&1u)),int2(0),blocks-1);
    at=start+pointStride*uint((int(k>>2u)*blocks.y+block.y)*blocks.x+block.x);
    near=0.;
    float has=asfloat(lightSet[at]);
    if(has<=0.) return 0.;
    uint bits=lightSet[at+1u];
    float2 place=float2(4*block+int2(int((bits>>16u)&3u),int((bits>>18u)&3u)))+.5;
    float want=view.key+dot(view.slope,place-view.pixel);
    float gap=view.off*(view.parallel?abs(want-has):abs(1./max(want,1.e-6)-1./has));
    float facing=saturate(dot(decodeNormal(bits),view.face));
    float2 beside=saturate(1.-abs(place-view.pixel)*.25);
    near=1./(1.+gap/pointReach);
    // The last term selects the best of several poor points where none is good.
#ifdef RAYSYNAPSE_EXPERIMENTAL_BLEND_POINTS
    // At a grazing angle a distant wall can have a tiny perpendicular gap.
    // Compare axial depth at the sample's own pixel. Allow a millimetre of
    // numerical overlap and taper the weight away from the decal.
    if(backing) {
        if(want<=0.) return 0.;
        float behind=view.parallel?has-want:1./has-1./want;
        float support=smoothstep(-.002,-.001,behind)*(1.-smoothstep(.03,.05,behind));
        return support*(beside.x*beside.y+.002)*exp(-gap*gap/(pointReach*pointReach))*
               facing*facing*facing*facing*smoothstep(.8,.96,facing);
    }
#endif
    return (beside.x*beside.y+.002)*exp(-gap*gap/(pointReach*pointReach))*facing*facing*facing*facing+1.e-6*near*near*(.05+facing);
}
// The share of the sky that nearby surfaces leave open. 1 where no point lies near the pixel's own
// plane, as for glass in front of everything that the depth holds.
float pointOpen(PointView view,uint start,int2 blocks) {
    float open=0.,weights=0.,closest=0.;
    [loop] for(uint k=0u;k<8u;++k) {
        float near;
        uint at;
        float w=pointWeight(view,start,blocks,k,at,near);
        if(w<=0.) continue;
        open+=w*f16tof32(lightSet[at+10u]>>16u);
        weights+=w;
        closest=max(closest,near);
    }
    return lerp(1.,open/max(weights,1.e-30),smoothstep(.06,.17,closest));
}
#endif
