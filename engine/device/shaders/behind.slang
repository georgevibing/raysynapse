// What a host surface shader can ask about the solid scene behind its surface: behind and behindAlong.
// Included by material.slang. engine_stage_material builds the camera programs of a shader that calls one of
// them with BEHIND. Those draw after a copy of the solid scene, see SceneColour in both backends. Every other
// program answers that nothing is near.
struct Behind {
    float3 color;    // Linear light in the units of `lit`, as it leaves that place. Black where nothing is known.
    float distance;  // Metres from this surface to that place. BEHIND_FAR where only the sky or nothing is.
    float depth;     // Metres that it lies below this surface, straight down. 0 above it. BEHIND_FAR as above.
    float3 position; // Where it is in world space.
};
static const float BEHIND_FAR=65504.;

Behind behindNothing(float3 from,float3 way) {
    Behind none;
    none.color=0.;
    none.distance=none.depth=BEHIND_FAR;
    none.position=from+way*BEHIND_FAR;
    return none;
}

#ifdef BEHIND
// The colour of the solid scene as it was drawn, with its distance along the view in alpha, 0 where nothing
// drew. The levels below average it. See lobes-mip.slang.
#ifndef LOBES
[[vk::binding(18,0)]] Texture2D<float4> sceneColour : register(t10);
#endif
// The same distance in two halves that add up. See behind-depth.slang.
[[vk::binding(19,0)]] Texture2D<float4> sceneDistance : register(t10,space1);

// The pixel that is drawn. psScene sets them before the host's functions run.
static float3 behindPlace, behindFacing; // This surface in the world, and the way it faces.
static float2 behindPixel;
static float behindAway;   // Its distance along the view, or 0 in a pass without the copy.
static float4 behindFog;   // Light of the fog in front of it and what the fog lets through, exposed.

float3 behindRow(int k) { return float3(frame.vp.x[k],frame.vp.y[k],frame.vp.z[k]); }
float3 behindForward() { return normalize(cameraZ()/rowScale(cameraZ())); }
// With an orthographic lens the way from this surface to a pixel across the view. Otherwise the way from the
// eye to a pixel, a metre deep.
float3 behindRay(float2 pixel) {
    float2 ndc=(pixel-.5*frame.screen.xy)*(float2(2,-2)*frame.screen.zw);
    float3 x=behindRow(0), y=behindRow(1), w=behindRow(3);
    [branch] if(parallelProjection()) {
        float2 apart=(pixel-behindPixel)*(float2(2,-2)*frame.screen.zw);
        return x*(apart.x/dot(x,x))+y*(apart.y/dot(y,y));
    }
    float3 r=cross(x-ndc.x*w,y-ndc.y*w);
    return r/dot(r,w);
}
// From this surface to what a pixel shows `away` metres along the view.
float3 behindThere(float2 pixel,float away) {
    return parallelProjection() ? behindRay(pixel)+behindForward()*(away-behindAway)
                                : behindRay(pixel)*away-behindRay(behindPixel)*behindAway;
}
// Whether none of the four texels around a pixel shows something in front of this surface: nearer than it and on
// the side that it faces. The ground under water is on the other side, also where it is nearer.
bool behindClear(float2 at) {
    int2 corner=int2(floor(at-.5)), last=int2(frame.screen.xy)-1;
    bool clear=true;
    [unroll] for(int k=0;k<4;++k) {
        int2 texel=clamp(corner+int2(k&1,k>>1),int2(0,0),last);
        float away=sceneColour.Load(int3(texel,0)).a;
        if(away>0. && away<behindAway*.998 && dot(behindThere(float2(texel)+.5,away),behindFacing)>-.002*behindAway) clear=false;
    }
    return clear;
}
float2 behindDistance(int2 texel) { return sceneDistance.Load(int3(texel,0)).rg; }
// How far the end of a way from this surface lies behind what shows in its pixel, below zero in front of it.
// What stands in front of this surface does not count. BEHIND_FAR outside the picture.
float behindGap(float3 way,out float2 pixel) {
    float4 clip=frame.vp.apply(float4(behindPlace+way,1.));
    pixel=clip.w>1e-4 ? (clip.xy/clip.w*float2(.5,-.5)+.5)*frame.screen.xy : float2(-1.,-1.);
    if(any(pixel<0.) || any(pixel>=frame.screen.xy)) return BEHIND_FAR;
    float2 pair=behindDistance(int2(pixel));
    float away=pair.x+pair.y, gap=(parallelProjection() ? behindAway+dot(way,behindForward()) : clip.w)-away;
    return gap>0. && dot(behindThere(floor(pixel)+.5,away),behindFacing)>.002*behindAway ? -1e-4 : gap;
}
// Pixels from this one to the first place where a way into the scene meets it, or to the end of the way. A way
// that passes behind an edge stops before it: nothing in the picture tells what it meets there.
float2 behindTrace(float3 way) {
    float2 pixel;
    float near=0., far=1., before=min(behindGap(0.,pixel),-1e-5), after=0.;
    [loop] for(int k=1;k<=8;++k) {
        far=float(k)/8.;
        after=behindGap(way*far,pixel);
        if(after>0.) break;
        near=far;
        before=min(after,-1e-5);
    }
    if(after<=0.) return pixel-behindPixel;
    [loop] for(int j=0;j<6;++j) {
        float middle=.5*(near+far), gap=behindGap(way*middle,pixel);
        if(gap>0.) {
            far=middle;
            after=gap;
        } else {
            near=middle;
            before=min(gap,-1e-5);
        }
    }
    bool edge=after-before>8.*(far-near)*length(way)+.01*behindAway;
    float4 clip=frame.vp.apply(float4(behindPlace+way*(edge ? near : lerp(near,far,saturate(before/(before-after)))),1.));
    float2 shift=clip.w>1e-4 ? (clip.xy/clip.w*float2(.5,-.5)+.5)*frame.screen.xy-behindPixel : float2(0.,0.);
    return edge ? shift*max(0.,1.-2./max(length(shift),1.)) : shift; // Clear of the edge's own pixels.
}
Behind behindAt(float2 shift,float blur) {
    bool parallel=parallelProjection();
    if(behindAway<=0.) return behindNothing(behindPlace,parallel ? behindForward() : normalize(behindPlace-frame.eyeTime.xyz));
    // Half of the way to the edge of the picture an offset is exact. A longer one ends ever closer to the edge
    // and never leaves it.
    float2 room=max(select(shift<0.,behindPixel,frame.screen.xy-behindPixel),1e-3)*.5;
    shift=sign(shift)*(min(abs(shift),room)+room*(1.-exp(-max(abs(shift)-room,0.)/room)));
    // What stands in front of this surface must not show in it. Come back towards the pixel until it does not.
    float share=1.;
    [loop] for(int k=0;k<3 && share>0.;++k) {
        if(behindClear(behindPixel+shift*share)) break;
        share=k<2 ? .5*share : 0.;
    }
    float2 at=behindPixel+shift*share;
    int2 texel=clamp(int2(at),int2(0,0),int2(frame.screen.xy)-1);
    float2 pair=behindDistance(texel);
    float away=pair.x+pair.y;
    // Blurred reads take four from a level, so that its texels do not show.
    uint width,height,levels;
    sceneColour.GetDimensions(0,width,height,levels);
    float2 extent=float2(width,height);
    float lod=clamp(log2(max(1.,blur*frame.screen.y)),0.,float(levels-1));
    float margin=max(.5,exp2(ceil(lod))*(lod>0. ? 1. : .5)), apart=.5*(exp2(lod)-1.);
    float2 centre=clamp(at,min(margin,.5*frame.screen.xy),max(frame.screen.xy-margin,.5*frame.screen.xy));
    float3 light=0.;
    [branch] if(lod>0.) {
        [unroll] for(int j=0;j<4;++j)
            light+=.25*sceneColour.SampleLevel(wrap,(centre+apart*float2((j&1)*2-1,(j&2)-1))/extent,lod).rgb;
    } else light=sceneColour.SampleLevel(wrap,centre/extent,0.).rgb;
    // The copy has the fog up to that place in it. Take out what lies before this surface, which gets it later.
    light=clamp((light/max(frame.reserved[1].w,1e-8)-behindFog.rgb)/max(behindFog.a,1e-3),0.,65000.);
    Behind found=behindNothing(behindPlace,parallel ? behindForward() : normalize(behindRay(at)));
    found.color=light;
    if(away>=BEHIND_FAR) return found;
    float3 there=behindThere(float2(texel)+.5,away);
    found.position=behindPlace+there;
    found.distance=length(there);
    found.depth=max(0.,-there.y);
    return found;
}
#endif

// The solid scene behind this pixel. `offset` moves the look right and up and `blur` softens the colour, both in
// parts of the height of the picture: .02 is a fiftieth of it.
Behind behind(float2 offset=float2(0.,0.),float blur=0.) {
#ifdef BEHIND
    return behindAt(offset*float2(1,-1)*frame.screen.y,blur);
#else
    return behindNothing(float3(0.,0.,0.),float3(0.,-1.,0.));
#endif
}
// What a ray reaches that leaves this surface in `direction`, a world space way into it. It ends after `metres`,
// and then what shows at its end counts. For water: behindAlong(refract(-view,s.normal,1/1.33),4).
Behind behindAlong(float3 direction,float metres,float blur=0.) {
#ifdef BEHIND
    return behindAt(behindAway>0. && metres>0. ? behindTrace(normalize(direction)*metres) : float2(0.,0.),blur);
#else
    return behindNothing(float3(0.,0.,0.),float3(0.,-1.,0.));
#endif
}
