// Queries of a host surface shader for the opaque scene behind its surface: behind and behindAlong. Included by
// material.slang. raysynapse_stage_material builds the camera programs of a shader that calls one of them with BEHIND.
// Those draw after a copy of the opaque scene, see SceneColour in every backend. In every other program the result is
// that nothing is near.
struct Behind {
    float3 color;    // Linear light in the units of `lit`, as it leaves that place. Black without data.
    float distance;  // Metres from this surface to that place. BEHIND_FAR for the sky or an empty pixel.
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
// The colour of the opaque scene, with its distance along the view in alpha, 0 for an empty pixel. The levels below
// average it. See lobes-mip.slang.
#ifndef LOBES
[[vk::binding(18,0)]] Texture2D<float4> sceneColour : register(t10);
#endif
// The same distance in two halves that add up. See behind-depth.slang.
[[vk::binding(19,0)]] Texture2D<float4> sceneDistance : register(t10,space1);

// The pixel that is drawn. psScene sets them before the host's functions run.
static float3 behindPlace, behindFacing; // Position and normal of this surface in the world.
static float2 behindPixel;
static float behindAway;   // Its distance along the view, or 0 in a pass without the copy.
#ifdef OPEN_AIR
static float3 behindAir, behindLeft; // Light of the air in front of it, exposed, and the transmittance of the air.
#else
static float4 behindFog;   // Light of the fog in front of it and the transmittance of the fog, exposed.
#endif

float3 behindRow(int k) { return float3(frame.vp.x[k],frame.vp.y[k],frame.vp.z[k]); }
float3 behindForward() { return normalize(cameraZ()/rowScale(cameraZ())); }
// Orthographic: the offset from this surface to a pixel across the view. Otherwise the direction from the eye to a
// pixel, for a depth of one metre.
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
// From this surface to the surface in a pixel, `away` metres along the view.
float3 behindThere(float2 pixel,float away) {
    return parallelProjection() ? behindRay(pixel)+behindForward()*(away-behindAway)
                                : behindRay(pixel)*away-behindRay(behindPixel)*behindAway;
}
// Whether none of the four texels around a pixel shows something in front of this surface: nearer than it and on the
// side that it faces. The ground under water is on the other side, also where it is nearer.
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
// From this surface to the surface in a texel.
float3 behindSpot(int2 texel) {
    texel=clamp(texel,int2(0,0),int2(frame.screen.xy)-1);
    float2 pair=behindDistance(texel);
    return behindThere(float2(texel)+.5,pair.x+pair.y);
}
// One point of a ray that leaves this surface: its share of the ray, its pixel and its depth behind the surface in that
// pixel, below zero in front of it.
struct BehindStep {
    float share, gap;
    float2 pixel;
    bool hidden; // Outside of the picture, or covered by something in front of this surface. No depth is known then.
};
BehindStep behindStep(float3 way,float share) {
    BehindStep at;
    at.share=share;
    at.gap=0.;
    float4 clip=frame.vp.apply(float4(behindPlace+way*share,1.));
    at.pixel=clip.w>1e-4 ? (clip.xy/clip.w*float2(.5,-.5)+.5)*frame.screen.xy : float2(-1.,-1.);
    at.hidden=any(at.pixel<0.) || any(at.pixel>=frame.screen.xy);
    if(at.hidden) return at;
    float2 pair=behindDistance(int2(at.pixel));
    float away=pair.x+pair.y;
    at.gap=(parallelProjection() ? behindAway+dot(way,behindForward())*share : clip.w)-away;
    at.hidden=at.gap>0. && dot(behindThere(floor(at.pixel)+.5,away),behindFacing)>.002*behindAway;
    return at;
}
// Follows a ray to its first intersection with the scene. `reach` is the length of the ray to there in metres. A ray
// without an intersection continues straight to the surface in the pixel of its end. Returns the offset in pixels from
// this one to the colour. `last` is the last point in front of the scene, and hidden where something covers the
// intersection.
float2 behindTrace(float3 way,out float reach,out BehindStep last) {
    float metres=length(way);
    BehindStep near=behindStep(way,0.), far=near;
    last=near;
    last.hidden=false;
    bool met=false;
    [loop] for(int k=1;k<=8 && !met;++k) {
        far=behindStep(way,float(k)/8.);
        met=!far.hidden && far.gap>0.;
        if(!met && !far.hidden) near=far; // Behind a cover it may come out again on the other side.
    }
    if(!met && !far.hidden) {
        last=near;
        reach=metres+length(behindSpot(int2(near.pixel))-way);
        return near.pixel-behindPixel;
    }
    [loop] for(int j=0;j<6;++j) {
        BehindStep middle=behindStep(way,.5*(near.share+far.share));
        if(middle.hidden || middle.gap>0.) far=middle;
        else near=middle;
    }
    float2 shift=near.pixel-behindPixel;
    float before=min(near.gap,-1e-5);
    if(!far.hidden && far.gap-before<=8.*(far.share-near.share)*metres+.01*behindAway) {
        float part=before/(before-far.gap);
        last=near;
        reach=lerp(near.share,far.share,part)*metres;
        return shift+(far.pixel-near.pixel)*part;
    }
    last=near;
    last.hidden=true;
    // It passes behind an edge, where the intersection is not visible. See behindFill.
    reach=near.share*metres;
    return shift;
}
// An offset is exact up to half of the distance to the edge of the picture. A longer one approaches the edge
// asymptotically.
float2 behindInside(float2 shift) {
    float2 room=max(select(shift<0.,behindPixel,frame.screen.xy-behindPixel),1e-3)*.5;
    return sign(shift)*(min(abs(shift),room)+room*(1.-exp(-max(abs(shift)-room,0.)/room)));
}
// The light of the scene around a place in the picture. `blur` is a part of the picture's height.
float3 behindLight(float2 at,float blur) {
    // Blurred reads take four from a level, so that its texels do not show.
    uint width,height,levels;
    sceneColour.GetDimensions(0,width,height,levels);
    float2 extent=float2(width,height);
    float lod=clamp(log2(max(1.,blur*frame.screen.y)),0.,float(levels-1));
    float2 margin=lod>0. ? extent/float2(max(uint2(width,height)>>uint(ceil(lod)),1u)) : .5;
    float apart=.5*(exp2(lod)-1.);
    float2 centre=clamp(at,min(margin,.5*frame.screen.xy),max(frame.screen.xy-margin,.5*frame.screen.xy));
    float3 light=0.;
    [branch] if(lod>0.) {
        [unroll] for(int j=0;j<4;++j)
            light+=.25*sceneColour.SampleLevel(wrap,(centre+apart*float2((j&1)*2-1,(j&2)-1))/extent,lod).rgb;
    } else light=sceneColour.SampleLevel(wrap,centre/extent,0.).rgb;
    // The copy includes the fog up to that place. The fog in front of this surface is removed, because it is added to
    // the surface later.
#ifdef OPEN_AIR
    return clamp((light/max(frame.reserved[1].w,1e-8)-behindAir)/max(behindLeft,1e-3),0.,65000.);
#else
    return clamp((light/max(frame.reserved[1].w,1e-8)-behindFog.rgb)/max(behindFog.a,1e-3),0.,65000.);
#endif
}
Behind behindAt(float2 shift,float blur,bool clear=false) {
    bool parallel=parallelProjection();
    if(behindAway<=0.) return behindNothing(behindPlace,parallel ? behindForward() : normalize(behindPlace-frame.eyeTime.xyz));
    shift=behindInside(shift);
    // What stands in front of this surface must not show in it. Move back towards the pixel until it does not.
    float share=1.;
    [loop] for(int k=0;k<3 && share>0. && !clear;++k) {
        if(behindClear(behindPixel+shift*share)) break;
        share=k<2 ? .5*share : 0.;
    }
    float2 at=behindPixel+shift*share;
    int2 texel=clamp(int2(at),int2(0,0),int2(frame.screen.xy)-1);
    float2 pair=behindDistance(texel);
    float away=pair.x+pair.y;
    Behind found=behindNothing(behindPlace,parallel ? behindForward() : normalize(behindRay(at)));
    found.color=behindLight(at,blur);
    if(away>=BEHIND_FAR) return found;
    float3 there=behindThere(float2(texel)+.5,away);
    found.position=behindPlace+there;
    found.distance=length(there);
    found.depth=max(0.,-there.y);
    return found;
}

// Extrapolation of the ground behind a cover. behindFill sets these three.
static float2 behindAside; // The direction in the picture that is level in the world.
static float4 behindSight; // Plane coefficients: distance of a place in front of this surface.
static float behindShort;  // 1 over the length of the ray to a pixel at a distance of a metre.

float behindSafe(float below) { return abs(below)<1e-9 ? 1e-9 : below; }
float behindSide(float2 pixel) { return dot(behindSight.xyz,float3(pixel,1.)); }
float behindFar(float near) { return parallelProjection() ? -near : 1./max(near,1e-9); }
// Surface around a pixel, from one texel above it and one below, across behindAside.
struct BehindShown {
    float near;  // 1 over its distance along the view, or less that distance in a parallel view. Linear over any plane.
    float grows; // Change of `near` for a pixel down.
    float level; // The same for a plane parallel to this surface.
    float least; // The part of `level` of a slope that rises 2 metres in 5 towards the eye.
    float gap;   // Metres that it lies in front of a place.
    float under; // Metres that it lies on the far side of this surface, below zero in front of it.
};
BehindShown behindShown(float2 pixel,float deep) {
    bool parallel=parallelProjection();
    float2 down=float2(-behindAside.y,behindAside.x), at[2];
    float near[2], side[2];
    BehindShown shown;
    shown.gap=-BEHIND_FAR;
    shown.under=BEHIND_FAR;
    [unroll] for(int k=0;k<2;++k) {
        at[k]=floor(clamp(pixel+down*float(2*k-1),.5,frame.screen.xy-.5))+.5;
        float2 pair=behindDistance(int2(at[k]));
        float away=pair.x+pair.y;
        near[k]=parallel ? -away : 1./away;
        side[k]=behindSide(at[k]);
        shown.gap=max(shown.gap,deep-away);
        shown.under=min(shown.under,-(parallel ? side[k]+behindSight.w*away : side[k]*away+behindSight.w));
    }
    float apart=max(dot(at[1]-at[0],down),1.), falls=abs(parallel ? behindSight.w : side[0]*behindShort);
    shown.grows=(near[1]-near[0])/apart;
    shown.near=near[0]+shown.grows*dot(pixel-at[0],down);
    shown.level=(side[1]-side[0])*(parallel ? 1./behindSafe(behindSight.w) : shown.near/behindSafe(side[0]))/apart;
    shown.least=falls/(falls+.4);
    return shown;
}
// Whether it is about parallel to this surface. A steeper surface stands on the ground.
bool behindLies(BehindShown shown) {
    float slope=shown.grows*shown.level, even=shown.level*shown.level;
    return slope>shown.least*even && slope<5.*even;
}
// Change of `near` on the plane that continues the ground from there.
float behindGrows(BehindShown shown,float least,float most) {
    return shown.level*clamp(shown.grows/behindSafe(shown.level),least,most);
}
// Searches from a pixel to one side in growing steps for the first ground, and back to the edge of it. Returns the
// pixels to there, or -1 if there is none. The ground is defined by one of three tests, see behindSides and behindFill:
// 0: it lies on the far side of this surface, 1: less than `limit` metres in front of `deep`, 2: farther than `limit`.
static const int BEHIND_UNDER=0, BEHIND_OPEN=1, BEHIND_BESIDE=2;
bool behindGround(BehindShown shown,int asks,float limit) {
    return asks==BEHIND_UNDER ? shown.under>limit : asks==BEHIND_OPEN ? shown.gap<limit
        : behindLies(shown) && behindFar(shown.near)>limit;
}
float behindBeside(float2 at,float side,float deep,int asks,float limit,out BehindShown ground) {
    float2 to=behindAside*side, edge=select(to>0.,frame.screen.xy-.5-at,at-.5)/max(abs(to),1e-5);
    float room=min(edge.x,edge.y), grain=max(1.,frame.screen.y/1080.), hidden=.5*grain, last=hidden, open=-1.;
    float spare=-1., covered=0.;
    ground=behindShown(at,deep);
    BehindShown kept=ground;
    float cover=ground.gap;
    [loop] for(int k=0;k<7 && last<room;++k) {
        float before=last;
        last=min(2.*last+2.*grain,room);
        BehindShown shown=behindShown(at+to*last,deep);
        bool shows=behindGround(shown,asks,limit);
        if(asks==BEHIND_UNDER) {
            // An object in front of this surface may continue below it. The depth of the ground does not double within
            // a step.
            if(open>0. && shows && ground.under>.5*shown.under) break;
            if(open>0. && !shows && spare<0.) {
                spare=open;
                covered=hidden;
                kept=ground;
            }
            hidden=before;
            open=shows ? last : -1.;
            if(shows) ground=shown;
        } else if(shows) {
            open=last;
            ground=shown;
            break;
        } else {
            hidden=last;
            cover=shown.gap;
        }
    }
    if(open<0. && spare>0.) {
        open=spare;
        hidden=covered;
        ground=kept;
    }
    if(asks==BEHIND_UNDER) limit=max(limit,.5*ground.under);
    [loop] for(int j=0;j<8 && open-hidden>max(1.,.05*hidden);++j) {
        float middle=.5*(hidden+open);
        BehindShown shown=behindShown(at+to*middle,deep);
        if(behindGround(shown,asks,limit)) {
            open=middle;
            ground=shown;
        } else {
            hidden=middle;
            cover=shown.gap;
        }
    }
    // Without a step at the edge nothing covers the place.
    return asks==BEHIND_OPEN && cover-ground.gap<=.5*limit ? -1. : open;
}
// A point of the ground at the border of the covered area, with its plane.
struct BehindEdge {
    float2 pixel;
    float near, grows, counts;
};
// The ground at a covered pixel: a mean of the planes at the border, each weighted by one over the third power of its
// distance in pixels.
struct BehindRim {
    float3 light;
    float near, grows, sum;
};
void behindAdd(inout BehindRim rim,BehindEdge edge,float2 at,bool lit,float blur) {
    float near=edge.near+edge.grows*dot(at-edge.pixel,float2(-behindAside.y,behindAside.x));
    if(edge.counts<=0.) return;
    if(!parallelProjection()) near=max(near,1e-5); // A plane ends at the horizon.
    float apart=length(at-edge.pixel)+1., counts=edge.counts/(apart*apart*apart);
    rim.sum+=counts;
    rim.near+=counts*near;
    rim.grows+=counts*edge.grows;
    [branch] if(lit) rim.light+=counts*behindLight(edge.pixel,blur);
}
BehindRim behindRound(BehindEdge edges[5],float2 at,bool lit,float blur) {
    BehindRim rim;
    rim.light=0.;
    rim.near=rim.grows=rim.sum=0.;
    [unroll] for(int k=0;k<5;++k) behindAdd(rim,edges[k],at,lit,blur);
    return rim;
}
// Stores the ground at the left and right of a covered pixel in the last two edges. Returns the pixels to the nearer.
float behindSides(inout BehindEdge edges[5],float2 at,float deep) {
    BehindShown one=behindShown(at-behindAside,deep), other=behindShown(at+behindAside,deep);
    float least=.002*behindAway, gap=max(one.gap,other.gap), nearest=1e9;
    bool front=min(one.under,other.under)<-least;
    edges[3].counts=edges[4].counts=0.;
    [branch] if(front || gap>.02*behindAway) {
        [loop] for(int k=0;k<2;++k) {
            float side=float(2*k-1);
            BehindShown ground;
            float limit=front ? least : .5*gap;
            float open=behindBeside(at,side,deep,front ? BEHIND_UNDER : BEHIND_OPEN,limit,ground);
            edges[k+3].pixel=at+behindAside*side*(open+1.);
            edges[k+3].near=ground.near;
            edges[k+3].grows=ground.grows;
            edges[k+3].counts=open>0. ? 1. : 0.;
            if(open>0.) nearest=min(nearest,open);
        }
    }
    if(nearest>=1e9 && !front) {
        // Nothing covers it. The border is still preferred over an object that stands there.
        edges[3].pixel=at;
        edges[3].near=.5*(one.near+other.near);
        edges[3].grows=.5*(one.grows+other.grows);
        edges[3].counts=behindLies(one) ? 1. : 1e-5;
    }
    return nearest<1e9 ? nearest : 0.;
}
// End of a ray that passes behind an edge or out of the picture after `last`. The ground at the border of the cover is
// extended behind it.
Behind behindFill(float3 way,BehindStep last,float blur) {
    bool parallel=parallelProjection();
    float metres=length(way);
    Behind found=behindNothing(behindPlace,way/metres);
    float3 forward=behindForward(), level=cross(forward,float3(0.,1.,0.)), own=behindRay(behindPixel);
    float2 aside=float2(dot(behindRow(0),level),-dot(behindRow(1),level))*frame.screen.xy;
    behindAside=dot(level,level)>1e-4 ? normalize(aside) : float2(1.,0.);
    // Linear over the picture, so three places are sufficient.
    float here=dot(own,behindFacing);
    behindSight.x=(dot(behindRay(behindPixel+float2(256.,0.)),behindFacing)-here)/256.;
    behindSight.y=(dot(behindRay(behindPixel+float2(0.,256.)),behindFacing)-here)/256.;
    behindSight.w=parallel ? dot(forward,behindFacing) : -here*behindAway;
    behindSight.z=here-dot(behindSight.xy,behindPixel)-(parallel ? behindSight.w*behindAway : 0.);
    behindShort=1./max(length(own),1e-6);
    float4 start=frame.vp.apply(float4(behindPlace,1.)), goes=frame.vp.apply(float4(way,0.));
    float2 deep=parallel ? float2(behindAway,dot(way,forward)) : float2(start.w,goes.w);
    #define BEHIND_PIXEL(t) ((((start+goes*(t)).xy/(start+goes*(t)).w)*float2(.5,-.5)+.5)*frame.screen.xy)
    // The share of the ray that stays in the picture.
    float4 room=float4(start.w-start.xy,start.w+start.xy), falls=float4(goes.xy-goes.w,-goes.xy-goes.w);
    float4 leaves=select(falls>0.,room/max(falls,1e-9),1e9);
    float limit=max(last.share,min(1.,.999*min(min(leaves.x,leaves.y),min(leaves.z,leaves.w))));
    // Surface beside the edge, clear of the edge's own pixels.
    float2 back=last.pixel-behindPixel;
    BehindEdge edges[5]; // Beside the edge, at the left and right of that, and at the left and right of the end.
    edges[0].pixel=behindPixel+back*max(0.,1.-2./max(length(back),1.));
    BehindShown shown=behindShown(edges[0].pixel,behindAway);
    edges[0].near=shown.near;
    edges[0].grows=behindGrows(shown,shown.least,4.);
    edges[0].counts=1.;
    edges[1]=edges[2]=edges[3]=edges[4]=edges[0];
    edges[1].counts=edges[2].counts=edges[3].counts=edges[4].counts=0.;
    float beside=behindFar(shown.near);
    bool stands=!behindLies(shown);
    [branch] if(stands || !behindLies(behindShown(edges[0].pixel-2.*behindAside,behindAway))
        || !behindLies(behindShown(edges[0].pixel+2.*behindAside,behindAway))) {
        // Not ground but an object on it, such as a second stone behind the first, or the outline of one. Use the
        // ground at its left and right.
        bool found=false;
        [loop] for(int k=0;k<2;++k) {
            float side=float(2*k-1);
            BehindShown ground;
            float open=behindBeside(edges[0].pixel,side,behindAway,BEHIND_BESIDE,beside+.03*behindAway,ground);
            edges[k+1].pixel=edges[0].pixel+behindAside*side*(open+1.);
            edges[k+1].near=ground.near;
            edges[k+1].grows=behindGrows(ground,ground.least,4.);
            edges[k+1].counts=open>0. ? 1. : 0.;
            found=found || open>0.;
        }
        if(found) edges[0].counts=stands ? 0. : .1;
        else if(stands) edges[0].grows=behindGrows(shown,-1.,5.);
    }
    // Over a plane the depth of the ray below the ground is linear, so each iteration is exact for the plane it finds.
    float at=last.share, old=at, ends=1., sink=0., slope=0., low=at, high=1e3;
    float2 looked=0.;
    float nearest=0.;
    BehindRim rim;
    [loop] for(int j=0;j<3;++j) {
        float2 pixel=BEHIND_PIXEL(at);
        float w=start.w+goes.w*at, far=deep.x+deep.y*at;
        // The result beside the first end is reused for an end close to it.
        [branch] if(j==1 || j==2 && length(pixel-looked)>max(1.,.125*nearest)) {
            nearest=behindSides(edges,pixel,far);
            looked=pixel;
        }
        rim=behindRound(edges,pixel,j==2,blur);
        rim.near/=max(rim.sum,1e-30);
        rim.grows/=max(rim.sum,1e-30);
        // Change of its pixel with its share.
        float2 moves=(goes.xy*w-(start.xy+goes.xy*at)*goes.w)/(w*w)*float2(.5,-.5)*frame.screen.xy;
        float turns=rim.grows*dot(moves,float2(-behindAside.y,behindAside.x));
        sink=parallel ? far+rim.near : far*rim.near-1.;
        slope=parallel ? deep.y+turns : deep.y*rim.near+far*turns;
        ends=slope>0. ? max(at-sink/slope,last.share) : 1e3;
        old=at;
        if(j>0) {
            if(sink<0.) low=max(low,at);
            else high=min(high,at);
            if(high<1e3 && !(ends>=low && ends<=high)) ends=.5*(low+high);
        }
        at=min(ends,limit);
    }
    // It first meets the object in front of that ground.
    float meets=deep.y>0. ? max((beside-deep.x)/deep.y,last.share) : 1e3;
    [branch] if(stands && meets<ends && meets<=1.) {
        ends=meets;
        found.color=behindLight(edges[0].pixel,blur);
    } else found.color=rim.light/max(rim.sum,1e-30);
    // A ray that ends before it meets the scene continues straight to the surface there.
    float stop=min(ends,parallel || deep.x+deep.y>1e-3 ? 1. : limit), away=deep.x+deep.y*stop;
    if(ends>stop) {
        sink+=slope*(stop-old);
        away=parallel ? away-sink : away/max(1.+sink,1e-6);
    }
    if(away>.5*BEHIND_FAR) return found;
    float3 there=ends>stop ? behindThere(BEHIND_PIXEL(stop),away) : way*stop;
    found.position=behindPlace+there;
    found.distance=metres*stop+length(there-way*stop);
    found.depth=max(0.,-there.y);
    return found;
    #undef BEHIND_PIXEL
}
#endif

// The opaque scene behind this pixel. `offset` moves the lookup right and up and `blur` softens the colour, both as
// parts of the height of the picture: .02 is a fiftieth of it.
Behind behind(float2 offset=float2(0.,0.),float blur=0.) {
#ifdef BEHIND
    return behindAt(offset*float2(1,-1)*frame.screen.y,blur);
#else
    return behindNothing(float3(0.,0.,0.),float3(0.,-1.,0.));
#endif
}
// The scene along a ray that leaves this surface in `direction`, a world space direction into it. The ray ends after
// `metres`, and then the surface in the pixel of its end counts. For water:
// behindAlong(refract(-view,s.normal,1/1.33),4).
Behind behindAlong(float3 direction,float metres,float blur=0.) {
#ifdef BEHIND
    if(behindAway<=0. || !(metres>0.)) return behindAt(float2(0.,0.),blur);
    float3 way=normalize(direction);
    float reach;
    BehindStep last;
    float2 shift=behindTrace(way*metres,reach,last);
    // An end right beside a cover would read its light.
    [branch] if(last.hidden || !behindClear(behindPixel+behindInside(shift))) return behindFill(way*metres,last,blur);
    Behind found=behindAt(shift,blur,true);
    if(found.distance<BEHIND_FAR) {
        found.distance=reach;
        if(reach<=metres) {
            found.position=behindPlace+way*reach;
            found.depth=max(0.,-way.y*reach);
        }
    }
    return found;
#else
    return behindNothing(float3(0.,0.,0.),float3(0.,-1.,0.));
#endif
}
