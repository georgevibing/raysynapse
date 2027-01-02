#include "types.slang"
#include "constants.slang"
#include "display.slang"
#ifdef ATMOSPHERE
#include "atmosphere.slang"
[[vk::binding(5,0)]] Texture2D<float4> atmosphereAtlas : register(t3);
#endif

// Unrolling the outer gathers inside the four-sample temporal resolve makes the
// Windows software adapter hang or draw broken pixels. Keep those loops rolled there.
#if defined(RECONSTRUCTION) && defined(FOUR_SAMPLES) && !defined(WEB)
#define RESOLVE_LOOP [loop]
#else
#define RESOLVE_LOOP [unroll]
#endif

// Bloom extraction exposure relative to the stored pre-exposure. 1 except in the
// output pass variant, where it follows the gain the view displayed last frame.
static float bloomExposureScale=1.;
#ifdef LINEAR_OUTPUT
// This view's exposure state: x EV100, y gain, z metered, w valid. See output.slang.
[[vk::binding(8,0)]] StructuredBuffer<float4> exposureStates : register(t4);
#endif

float3 sceneUnits(float3 stored) {
#ifdef PHOTOMETRIC
    return stored/frame.reserved[1].w;
#else
    return stored;
#endif
}
#ifdef FOUR_SAMPLES
[[vk::binding(1,0)]] Texture2DMS<float4,4> sceneColor : register(t0);
[[vk::binding(2,0)]] Texture2DMS<float4,4> motion : register(t1);

// Blend coverage in linear HDR, including transparent pixels over clear.
// Mixed-surface pixels have no single velocity. Exclude them from both
// directions of history reuse rather than averaging unrelated depths.
float4 readScene(int2 p) {
    float4 result=0;
    [unroll] for(int k=0;k<4;++k) {
        float4 c=sceneColor.Load(p,k);
        c.rgb=sceneUnits(c.rgb);
#ifdef ATMOSPHERE
        // Opaque coverage remains complete even for alpha-tested foliage.
        if(motion.Load(p,k).w!=0) c.a=1;
#else
        if(motion.Load(p,k).w==0) c.rgb+=frame.clear.rgb*(1-c.a);
#endif
        result+=c;
    }
    return result*.25;
}
float4 readMotion(int2 p,out float confidence) {
    confidence=1.;
    float4 mv=motion.Load(p,0);
    [unroll] for(int k=1;k<4;++k) {
        float4 next=motion.Load(p,k);
#ifdef PHOTOMETRIC
        // Adjacent triangles can round differently to binary16. Allow
        // one relative half step in both depths and 1/128 pixel in motion.
        if(any(next!=mv)) {
            if(min(min(mv.z,mv.w),min(next.z,next.w))<=0.) return 0;
            float2 movement=abs(next.xy-mv.xy)*frame.screen.xy;
            float2 depth=abs(next.zw-mv.zw);
            float2 tolerance=min(next.zw,mv.zw)*(1./1024.);
            if(any(movement > 1./128.) || any(depth > tolerance)) return 0;
            if(frame.finishBloom.w>=2.) {
                float2 uncertainty=max(movement*128.,depth/tolerance);
                confidence=min(confidence,historySupport(max(uncertainty.x,uncertainty.y)));
            }
        }
#else
        if(any(next!=mv)) return 0;
#endif
    }
    return mv;
}
#else
[[vk::binding(1,0)]] Texture2D<float4> sceneColor : register(t0);
[[vk::binding(2,0)]] Texture2D<float4> motion : register(t1);
#endif
[[vk::binding(3,0)]] Texture2D<float4> previous : register(t2);
[[vk::binding(4,0)]] SamplerState linearClamp : register(s0);

float4 vsResolve(uint id:SV_VertexID):SV_Position {
    float2 xy=float2((id<<1u)&2u,id&2u);
    return float4(xy*float2(2,-2)+float2(-1,1),0,1);
}
float3 yCoCg(float3 rgb) {
    return float3(dot(rgb,float3(.25,.5,.25)),.5*(rgb.r-rgb.b),.25*(2*rgb.g-rgb.r-rgb.b));
}
float3 fromYCoCg(float3 y) {return float3(y.x+y.y-y.z,y.x+y.z,y.x-y.y-y.z);}

// Bloom comes from the current linear scene at every tap. The atmosphere is
// integrated only once per output pixel, and is excluded even at the centre.
float3 bloomPixel(int2 p) {
#ifdef FOUR_SAMPLES
    float3 c=0;
    [unroll] for(int k=0;k<4;++k) {
        float4 texel=sceneColor.Load(p,k);
        c+=sceneUnits(texel.rgb);
#ifndef ATMOSPHERE
        if(texel.a<1. && motion.Load(p,k).w==0.) c+=frame.clear.rgb*(1.-texel.a);
#endif
    }
    return c*.25;
#else
    float4 texel=sceneColor.Load(int3(p,0));
    float3 c=sceneUnits(texel.rgb);
#ifndef ATMOSPHERE
    if(texel.a<1. && motion.Load(int3(p,0)).w==0.) c+=frame.clear.rgb*(1.-texel.a);
#endif
    return c;
#endif
}
// Extract each MSAA sample before resolving it. A fractional material alpha
// on an opaque/cutout sample is not coverage. Only the absence of opaque
// depth identifies compositing over the zero-cleared scene attachment.
float3 coveredBloom(int2 p,float3 clearGlow) {
    float3 sum=0;
#ifdef FOUR_SAMPLES
    [unroll] for(int k=0;k<4;++k) {
        float4 texel=sceneColor.Load(p,k);
        float coverage=1.;
        if(texel.a<1. && motion.Load(p,k).w==0.) coverage=saturate(texel.a);
#else
    {
        float4 texel=sceneColor.Load(int3(p,0));
        float coverage=1.;
        if(texel.a<1. && motion.Load(int3(p,0)).w==0.) coverage=saturate(texel.a);
#endif
        float3 c=max(0,sceneUnits(texel.rgb)*(frame.ambientExposure.w*bloomExposureScale));
        float peak=max(c.r,max(c.g,c.b));
        sum+=c*coveredGain(peak,coverage)+clearGlow*(1.-coverage);
    }
#ifdef FOUR_SAMPLES
    return sum*.25;
#else
    return sum;
#endif
}
float3 opticalBloom(int2 pixel,float3 center) {
    [branch] if(frame.finishBloom.z==2.) {
        int2 size=int2(frame.screen.xy);
#ifdef ATMOSPHERE
        float3 clearGlow=0;
#else
        float3 background=max(0,frame.clear.rgb*(frame.ambientExposure.w*bloomExposureScale));
        float3 clearGlow=background*bloomGain(max(background.r,max(background.g,background.b)));
#endif
        float3 sum=0;
        // Keep the per-sample variant compact on both shader targets.
        [loop] for(int y=-2;y<=2;++y) {
            [loop] for(int x=-2;x<=2;++x) {
                int2 p=int2(bloomIndex(pixel.x+x,size.x),bloomIndex(pixel.y+y,size.y));
                sum+=coveredBloom(p,clearGlow)*(bloomWeight(x)*bloomWeight(y));
            }
        }
        return sum;
    }
    // Extract each individual pixel before spatial filtering. Even a single
    // bright subpixel should contribute to a contiguous halo on both paths.
    int2 size=int2(frame.screen.xy);
    float3 sum=0;
    RESOLVE_LOOP for(int y=-2;y<=2;++y) {
        RESOLVE_LOOP for(int x=-2;x<=2;++x) {
            int2 p=int2(bloomIndex(pixel.x+x,size.x),bloomIndex(pixel.y+y,size.y));
            float3 tap=x==0 && y==0 ? center : bloomPixel(p);
            float3 c=max(0,tap*(frame.ambientExposure.w*bloomExposureScale));
            float peak=max(c.r,max(c.g,c.b));
            sum+=c*(bloomGain(peak)*bloomWeight(x)*bloomWeight(y));
        }
    }
    return sum;
}

// Optional lens and shutter blur for the display only. Both share one gather
// with fixed counts, whatever the radius.
static const uint OPTICS_SEARCH=8;
static const uint OPTICS_TAPS=16;
static const float OPTICS_BACKGROUND=131008.; // Behind every binary16 depth.

bool opticsActive() {
    // Inspection views and linear measurements always read the sharp image.
    return (frame.optics.y>0. || frame.optics.z>0.) &&
           frame.finishBloom.y<.5 && frame.reserved[0].y<=0.;
}
// Optics are specified in display pixels, taps in scene pixels.
float opticsScale() {
#ifdef PHOTOMETRIC
    if(frame.finishBloom.w>=4.) return frame.screen.y/frame.reserved[2].w;
#endif
    return 1.;
}
float opticsLimit() {return clamp(frame.optics.w,1.,32.)*opticsScale();}

// Half of the shutter streak in pixels, lens radius in pixels, view depth.
float4 opticsSurface(int2 p) {
#ifdef FOUR_SAMPLES
    // The nearest covered sample owns a mixed pixel. Averaging two surfaces
    // would invent a depth and a velocity that neither of them has.
    float4 mv=motion.Load(p,0);
    [unroll] for(int k=1;k<4;++k) {
        float4 next=motion.Load(p,k);
        if(next.w>0. && (mv.w<=0. || next.w<mv.w)) mv=next;
    }
#else
    float4 mv=motion.Load(int3(p,0));
#endif
    float limit=opticsLimit();
    bool covered=mv.w>0.;
    float radius=0.;
    if(frame.optics.y>0.) {
        float ratio=covered ? frame.optics.x/mv.w : 0.;
        radius=min(limit,frame.optics.y*opticsScale()*abs(1.-ratio));
    }
    float2 streak=0;
    if(frame.optics.z>0. && covered && mv.z>0.) {
        // Motion already excludes the jitter delta. Bound it before taking
        // the length, since a point near the old eye plane can overflow.
        streak=clamp(mv.xy*frame.screen.xy,-4096.,4096.)*(.5*frame.optics.z);
        streak*=min(1.,limit/max(length(streak),1e-6));
    }
    return float4(streak,radius,covered ? min(mv.w,65504.) : OPTICS_BACKGROUND);
}
// Scene colour over the clear, with the uncovered sky fraction in w.
float4 opticsColor(int2 p) {
#ifndef ATMOSPHERE
    return float4(bloomPixel(p),0);
#elif defined(FOUR_SAMPLES)
    float4 c=readScene(p);
    return float4(c.rgb,saturate(1.-c.a));
#else
    float4 c=sceneColor.Load(int3(p,0));
    bool covered=motion.Load(int3(p,0)).w!=0.;
    return float4(sceneUnits(c.rgb),covered ? 0. : saturate(1.-c.a));
#endif
}
// Whether a surface with this streak and lens radius covers a point d away.
float opticsReach(float2 d,float4 surface) {
    float n=dot(surface.xy,surface.xy);
    float t=n>1e-6 ? clamp(dot(d,surface.xy)/n,-1.,1.) : 0.;
    return saturate(surface.z-length(d-surface.xy*t)+1.);
}
float2 opticsDisk(uint i,uint count,float spin) {
    float angle=float(i)*2.3999632+spin;
    return float2(cos(angle),sin(angle))*sqrt((float(i)+.5)/float(count));
}
// Returns the filtered colour and the sky weight still to be added.
float4 opticsGather(float2 at,float3 center) {
    // The current image is offset by the projection jitter. Gather around the
    // same stable centre as the resolved colour.
    float2 origin=at+frame.jitter.xy*frame.screen.xy;
    int2 last=int2(frame.screen.xy)-1;
    int2 home=clamp(int2(floor(origin)),0,last);
    float4 own=opticsSurface(home);
    // A fixed screen pattern. Changing it per frame would flicker because
    // this result never enters the temporal history.
    float noise=frac(52.9829189*frac(dot(floor(at),float2(.06711056,.00583715))));
    float spin=noise*6.2831853;
    // Nearer surfaces can spread over this pixel from outside its own blur.
    float limit=opticsLimit();
    float2 streak=own.xy;
    float radius=own.z;
    for(uint i=0;i<OPTICS_SEARCH;++i) {
        float2 d=opticsDisk(i,OPTICS_SEARCH,spin)*limit;
        float4 near=opticsSurface(clamp(int2(floor(origin+d)),0,last));
        if(near.w<own.w) {
            radius=max(radius,near.z);
            if(dot(near.xy,near.xy)>dot(streak,streak)) streak=near.xy;
        }
    }
    if(max(radius,length(streak))<.5) return float4(center,0);

    float3 sum=0;
    float open=0.;
    for(uint i=0;i<OPTICS_TAPS;++i) {
        // Pair each lens position with a different stratum of shutter time.
        uint order=((i&1u)<<3u)|((i&2u)<<1u)|((i&4u)>>1u)|((i&8u)>>3u);
        float time=(float(order)+noise)*(2./float(OPTICS_TAPS))-1.;
        float2 d=opticsDisk(i,OPTICS_TAPS,spin)*radius+streak*time;
        int2 p=clamp(int2(floor(origin+d)),0,last);
        if(all(p==home)) {
            sum+=center;
            continue;
        }
        float4 tap=opticsSurface(p);
        // Something in front must reach this pixel itself. Something behind
        // shows only as far as the surface at this pixel is blurred.
        float behind=saturate((tap.w-own.w)*20./own.w);
        float weight=lerp(opticsReach(d,tap),opticsReach(d,own),behind);
        if(weight<=0.) {
            sum+=center;
            continue;
        }
        // Rejected coverage returns to the centre, so the weights total one.
        float4 c=opticsColor(p);
        sum+=lerp(center,c.rgb,weight);
        open+=c.w*weight;
    }
    return float4(sum,open)/float(OPTICS_TAPS);
}
float3 falseColour(float t) {
    float x=saturate(t)*4.;
    float3 c0=float3(.04,.07,.24), c1=float3(.08,.45,.82), c2=float3(.14,.76,.42);
    float3 c3=float3(.96,.84,.16), c4=float3(.94,.20,.14);
    if(x<1.) return lerp(c0,c1,x);
    if(x<2.) return lerp(c1,c2,x-1.);
    if(x<3.) return lerp(c2,c3,x-2.);
    return lerp(c3,c4,x-3.);
}
float3 finishDebug(int mode,float3 exposed,float4 mv,float historyWeight) {
    if(mode==1) {
        float y=dot(max(0,exposed),float3(.2126,.7152,.0722));
        if(y<=0.) return float3(0);
        if(y>=64.) return float3(1);
        return falseColour((log2(max(y,1e-6))+6.)/12.);
    }
    if(mode==2) {
        if(mv.w<=0.) return float3(0);
        float2 px=mv.xy*(frame.finishBloom.w>=4. ? frame.reserved[2].zw : frame.screen.xy);
        return float3(.5+.5*clamp(px/16.,-1.,1.),saturate(length(px)/16.));
    }
    if(mode==3) {
        if(mv.w<=0.) return float3(0.,0.,.15);
        float d=1.-saturate(log2(1.+max(0.,mv.w))/10.);
        return float3(d);
    }
    if(mode==4) {
        if(mv.w<=0.) return float3(0.,0.,.15);
        if(historyWeight<=0.) return float3(.85,.10,.15);
        return lerp(float3(.90,.55,.10),float3(.15,.90,.30),saturate(historyWeight));
    }
    float3 c=max(0,exposed);
    float peak=max(c.r,max(c.g,c.b));
    if(peak>=16.) return float3(1.,.10,.85);
    if(peak>=4.) return float3(1.,.35,.05);
    if(peak>=1.) return float3(1.,.85,.10);
    float y=dot(c,float3(.2126,.7152,.0722));
    return linearToSrgb(float3(saturate(y)))*.35;
}

#ifdef WEB
// The 3x3 neighbours of a pixel in YCoCg. The four pixels of a quad need 16 different texels. Each
// reads the four on its own side and takes the others from the pixels next to it, through fine
// derivatives. Call it in uniform control flow, with a pixel inside the scene.
struct Neighbours {
    float3 sum,squares,low,high;
};
float3 neighbour(int2 p) {
#ifdef FOUR_SAMPLES
    return yCoCg(readScene(p).rgb);
#else
    return yCoCg(sceneUnits(sceneColor.Load(int3(p,0)).rgb));
#endif
}
Neighbours neighbours(float2 position,int2 pixel,float3 own) {
    int2 side=(int2(position)&1)*2-1;
    int2 far=clamp(int2(position)+side,0,int2(frame.screen.xy)-1);
    float2 s=float2(side);
    float3 a=yCoCg(own), b=neighbour(int2(far.x,pixel.y)), c=neighbour(int2(pixel.x,far.y)), d=neighbour(far);
    float3 ax=a-s.x*ddx_fine(a), cx=c-s.x*ddx_fine(c);
    float3 ay=a-s.y*ddy_fine(a), by=b-s.y*ddy_fine(b), axy=ax-s.y*ddy_fine(ax);
    Neighbours n;
    n.sum=a+b+c+d+ax+cx+ay+by+axy;
    n.squares=a*a+b*b+c*c+d*d+ax*ax+cx*cx+ay*ay+by*by+axy*axy;
    n.low=min(min(min(min(a,b),min(c,d)),min(min(ax,cx),min(ay,by))),axy);
    n.high=max(max(max(max(a,b),max(c,d)),max(max(ax,cx),max(ay,by))),axy);
    return n;
}
#endif

struct Resolved {
    float4 display:SV_Target0;
    float4 history:SV_Target1;
};

// Cardinal cubic control. Clamp the result to the four enclosing samples.
float4 catmullWeights(float f) {
    float a=f*f,b=a*f;
    return float4(-.5*f+a-.5*b,1.-2.5*a+1.5*b,.5*f+2.*a-1.5*b,-.5*a+.5*b);
}
// Display codes, like the other surface inspectors. Interpolate *after*
// averaging MSAA samples so a half-covered first layer reads half the single-layer code.
float3 layerColor(float count) {
    float3 c=float3(42,50,82)*saturate(count);
    c=lerp(c,float3(54,80,144),saturate(count-1.));
    c=lerp(c,float3(38,104,158),saturate(count-2.));
    c=lerp(c,float3(14,130,160),saturate(count-3.));
    c=lerp(c,float3(46,172,156),saturate((count-4.)*.25));
    c=lerp(c,float3(240,178,78),saturate((count-8.)*.125));
    c=lerp(c,float3(255,218,140),saturate((count-16.)*.0625));
    return lerp(c,float3(255,250,242),saturate((count-32.)*.03125))/255.;
}

// Whether one depth is in front of another by more than a surface moves in a frame.
bool before(float a,float b) { return b-a>max(.005,.015*a); }
#ifdef RECONSTRUCTION
#include "temporal.slang"
#endif

// The samples of a pixel at an outline alternate between its two sides. A test against one depth drops the history
// there in every other frame, and the outline crawls even at rest. An application that replaces pixels has no depth for
// them, and four samples smooth an outline within the frame.
#if defined(PHOTOMETRIC) && !defined(FOUR_SAMPLES) && !defined(CUSTOM_RESOLVE) && !defined(FIELD_PROGRAM)
#define OUTLINES
// Whether an outline crosses the 3x3 pixels around this one. Like neighbours, the browser reads the pixels on its own
// side and takes the others from the quad, so call it in uniform control flow.
bool outlined(float2 position,int2 pixel,float own) {
    int2 last=int2(frame.screen.xy)-1;
#ifdef WEB
    int2 side=(int2(position)&1)*2-1,far=clamp(int2(position)+side,0,last);
    float2 s=float2(side);
    float a=own,b=motion.Load(int3(far.x,pixel.y,0)).w,c=motion.Load(int3(pixel.x,far.y,0)).w,d=motion.Load(int3(far,0)).w;
    float ax=a-s.x*ddx_fine(a),cx=c-s.x*ddx_fine(c),ay=a-s.y*ddy_fine(a),by=b-s.y*ddy_fine(b),axy=ax-s.y*ddy_fine(ax);
    float nearest=min(min(min(min(a,b),min(c,d)),min(min(ax,cx),min(ay,by))),axy);
    float farthest=max(max(max(max(a,b),max(c,d)),max(max(ax,cx),max(ay,by))),axy);
#else
    float nearest=own,farthest=own;
    [unroll] for(int k=0;k<9;++k) {
        float depth=motion.Load(int3(clamp(pixel+int2(k%3-1,k/3-1),0,last),0)).w;
        nearest=min(nearest,depth);
        farthest=max(farthest,depth);
    }
#endif
    return before(nearest,farthest);
}

// Whether the front surface is at least two pixels wide here. A thinner one is missed in some frames, and blending its
// few samples with the background would remove it.
bool wide(int2 pixel,float front,bool still,float4 around[9]) {
    int2 last=int2(frame.screen.xy)-1;
    bool covers[9];
    [unroll] for(int k=0;k<9;++k) covers[k]=around[k].w>0. && !before(front,around[k].w);
    if(covers[4]) return (covers[3] || covers[5]) && (covers[1] || covers[7]);
    // A pixel that meets it at a corner alone belongs to the outline only while that stands still.
    bool straight=covers[1] || covers[3] || covers[5] || covers[7];
    bool result=straight || still;
    // From beside it, look one pixel further in every direction that meets it.
    [unroll] for(int j=0;j<4;++j) {
        int at=straight ? 2*j+1 : (j<2 ? 2*j : 2*j+2);
        [branch] if(result && covers[at]) {
            float beyond=motion.Load(int3(clamp(pixel+2*int2(at%3-1,at/3-1),0,last),0)).w;
            result=beyond>0. && !before(front,beyond);
        }
    }
    return result;
}

struct Outline {
    float3 history; // Held to the colours around the pixel, sky included.
    float weight;
    bool found; // This pixel lies at an outline that has a motion to follow.
};
// The rule of temporal.slang, without its finer samples: both sides of an outline follow the nearer
// surface and take any earlier colour that did not stand in front of both.
Outline outline(float2 position,int2 pixel,float4 mv) {
    float2 size=frame.screen.xy;
    int2 last=int2(size)-1;
    float4 front=0;
    float backDepth=0,backNow=0,spread=0,mirrored=0;
    bool mixed=false;
    uint seen=0; // 1: open sky, 2: something blended, which has no motion to follow.
    float3 mean=0,second=0,lo=1e10,hi=-1e10;
    float4 around[9];
    [unroll] for(int k=0;k<9;++k) {
        int2 p=clamp(pixel+int2(k%3-1,k/3-1),0,last);
        float4 s=motion.Load(int3(p,0)),c=sceneColor.Load(int3(p,0));
        around[k]=s;
        c.rgb=sceneUnits(c.rgb);
#ifndef ATMOSPHERE
        if(s.w==0) c.rgb+=frame.clear.rgb*(1-c.a);
#endif
        float3 colour=yCoCg(c.rgb);
        mean+=colour;
        second+=colour*colour;
        lo=min(lo,colour);
        hi=max(hi,colour);
        if(s.w>0) {
            mirrored=max(mirrored,s.z==-2. ? s.w : 0.);
            if(s.z!=-2. || mv.z<=0. || before(s.w,mv.w)) {
                mixed=mixed || s.z<=0;
                seen|=s.z<=0 && s.z!=-2. ? 2u : 0u;
                spread=max(spread,length((s.xy-mv.xy)*size));
                if(front.w<=0 || s.w<front.w) front=s;
                if(s.z>backDepth) {
                    backDepth=s.z;
                    backNow=s.w;
                }
            }
        }
#ifndef ATMOSPHERE
        // The analytic sky joins after the history, so its share of a pixel is not kept.
        else seen|=c.a>0. ? 2u : 1u;
#endif
    }
    bool open=(seen&1u)!=0u,veiled=(seen&2u)!=0u;
    bool valid=mv.w>0 && mv.z>0,coherent=spread<.25 && !mixed;
    bool stands=front.z>0. && !veiled && (open || before(front.w,mirrored));
    // The two sides move apart, or nothing with a motion of its own lies behind.
    bool contour=valid && !mixed ? !coherent || stands : !valid && stands;
    // Depths apart that move together: an outline at rest, or a floor seen at a low angle.
    bool stair=coherent && valid && !contour && before(front.w,backNow);
    Outline result=(Outline)0;
    result.found=(contour || stair) && wide(pixel,front.w,length(front.xy*size)<.05,around);
    if(!result.found) return result;
    // On a body that turns the nearest sample moves faster than the outline. Follow the front sample
    // next to this pixel, and keep only as much memory as the motion there allows.
    float2 travel=mv.xy;
    float memory=1.;
    [branch] if(contour) {
        float2 slowest=front.xy,fastest=front.xy;
        float closest=1e10;
        travel=front.xy;
        [unroll] for(int j=0;j<9;++j) {
            float2 d=float2(j%3-1,j/3-1);
            float4 s=around[j];
            if(s.w>0. && s.z!=-2. && !before(front.w,s.w)) {
                slowest=min(slowest,s.xy);
                fastest=max(fastest,s.xy);
                float away=dot(d,d);
                travel=away<closest ? s.xy : travel;
                closest=min(closest,away);
            }
        }
        memory=.5/(.5+length((fastest-slowest)*size));
    }
    float2 from=position*frame.screen.zw+travel;
    if(any(from<0) || any(from>=1)) return result;
    float nearest=front.z-max(.005,.015*front.z);
    float farthest=contour ? 1e10 : backDepth+max(.005,.015*backDepth);
    float2 at=from*size-.5;
    int2 start=int2(floor(at));
    float2 f=frac(at);
    float4 reuse=0;
    [unroll] for(int i=0;i<4;++i) {
        int2 offset=int2(i%2,i/2);
        float4 c=previous.Load(int3(clamp(start+offset,0,last),0));
        float2 w=1.-abs(float2(offset)-f);
        bool match=c.w>0 ? c.w>nearest && c.w<farthest : contour && open;
        reuse+=float4(c.rgb,1)*(match ? w.x*w.y : 0.);
    }
    if(reuse.w<.001) return result;
    float3 old=reuse.rgb/reuse.w;
#ifdef LINEAR_OUTPUT
    old*=abs(frame.temporal.w);
#endif
    mean/=9;
    float3 span=1.5*sqrt(abs(second/9-mean*mean));
    result.history=max(0,fromYCoCg(clamp(yCoCg(old),max(lo,mean-span),min(hi,mean+span))));
    // Every read between two pixels blurs a little more, so an outline that moves keeps less.
    float between=4.*max(f.x*(1.-f.x),f.y*(1.-f.y));
    float trust=frame.temporal.x*min(1.,2.*reuse.w)/(1.+.05*length(travel*size));
    result.weight=min(trust*(contour ? lerp(1.,.6,between) : 1.),memory);
    return result;
}
#endif

#ifdef CUSTOM_RESOLVE
#include "custom-resolve.slang"
#elif defined(FIELD_PROGRAM)
#include "field-resolve.slang"
#endif

#ifdef OPEN_SKY
#include "steps.slang"
#endif

Resolved psResolve(float4 position:SV_Position) {
#ifdef WEB
    // A quad at an odd edge has pixels beyond it. They stand for the edge. See neighbours.
    int2 pixel=min(int2(position.xy),int2(frame.screen.xy)-1);
#else
    int2 pixel=int2(position.xy);
#endif
    float2 scenePosition=position.xy;
    bool sharedResolve=false;
#ifdef RECONSTRUCTION
    sharedResolve=frame.finishBloom.w>=4.;
    if(sharedResolve) {
        // Divide the extents first. At 2:1, rounding normalized UVs before
        // scaling can move a jittered sample across an exact texel boundary.
#if !defined(WEB) || defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
        precise
#endif
        float2 sceneScale=frame.screen.xy/frame.reserved[2].zw;
        scenePosition=position.xy*sceneScale;
        pixel=clamp(int2(floor(scenePosition+frame.jitter.xy*frame.screen.xy)),0,int2(frame.screen.xy)-1);
    }
#endif
    // Inspect the actual covered samples over black, without sky, colour
    // transforms or temporal feedback. Never publish diagnostics as history.
    [branch] if(inspectingSurface()) {
#ifdef FOUR_SAMPLES
        float3 rgb=float3(0);
        [unroll] for(int k=0;k<4;++k) rgb+=sceneColor.Load(pixel,k).rgb*.25;
#else
        float3 rgb=sceneColor.Load(int3(pixel,0)).rgb;
#endif
        Resolved inspection;
#ifdef LINEAR_OUTPUT
        // A negative alpha tells the output pass to show display codes as they are.
        inspection.display=float4(inspectingLayers()?layerColor(rgb.r):rgb,-1);
#else
        inspection.display=float4(inspectingLayers()?layerColor(rgb.r):rgb,1);
#endif
        inspection.history=float4(0);
        return inspection;
    }
#ifdef FOUR_SAMPLES
    float4 current=readScene(pixel);
    float confidence;
    float4 mv=readMotion(pixel,confidence);
#ifdef RECONSTRUCTION
    if(sharedResolve) mv=surfaceAt(pixel);
#endif
#else
    float confidence=1.;
    float4 current=sceneColor.Load(int3(pixel,0));
    current.rgb=sceneUnits(current.rgb);
    float4 mv=motion.Load(int3(pixel,0));
#endif
    float2 uv=position.xy*frame.screen.zw+mv.xy;
    float3 value=current.rgb;
#ifdef WEB
    Neighbours around=(Neighbours)0;
    [branch] if(!sharedResolve && frame.temporal.x>0.) around=neighbours(position.xy,pixel,current.rgb);
#endif
#ifdef OUTLINES
    bool contour=false;
    [branch] if(!sharedResolve && frame.temporal.x>0.) contour=outlined(position.xy,pixel,mv.w);
#endif
#ifdef ATMOSPHERE
    // A single integration covers all empty samples, including those
    // behind transparency. Sky pixels never reproject geometry history.
    float3 sky=0;
    bool skyReady=false;
    float uncovered=0;
    float2 skyPixel=sharedResolve ? scenePosition+frame.jitter.xy*frame.screen.xy : position.xy;
    if(!sharedResolve && mv.w==0 && current.a<1 && frame.reserved[0].y!=1) {
        sky=atmosphereSky(atmosphereAtlas,linearClamp,position.xy);
        skyReady=true;
        value+=sky*(frame.reserved[1].x*saturate(1-current.a));
    }
#elif !defined(FOUR_SAMPLES)
    if(mv.w==0) value+=frame.clear.rgb*(1-current.a);
#endif
    // Geometry-only neighbour taps have no colour or depth for a pixel
    // replaced by the application. Keep the shader result at those pixels.
    bool programPixel=false;
#ifdef CUSTOM_RESOLVE
    // The application selects which pixels reject rigid history.
    if(frame.reserved[3].w>0) programPixel=resolvePixel(position.xy,value);
    if(programPixel) mv=0;
#elif defined(FIELD_PROGRAM)
    if(frame.reserved[2].w>0.) programPixel=resolveField(position.xy,value);
    if(programPixel) mv=0.;
#endif
#ifdef ATMOSPHERE
    float3 bloomCenter=current.rgb;
#else
    float3 bloomCenter=value;
#endif
#if defined(PHOTOMETRIC) && !defined(ATMOSPHERE)
    // Projection moved the current image by jitter.xy. Gather at that offset
    // to return to the stable pixel grid, including at a cut or a mixed edge
    // with no reusable history. Motion already cancels the jitter delta.
    [branch] if(!programPixel && !sharedResolve && (uint(frame.finishBloom.w)&1u)!=0u) {
        float2 offset=frame.jitter.xy*frame.screen.xy;
        float2 f=abs(offset);
        int2 delta=int2(sign(offset));
        int2 adjacent=clamp(pixel+delta,0,int2(frame.screen.xy)-1);
        float3 x=bloomPixel(int2(adjacent.x,pixel.y));
        float3 y=bloomPixel(int2(pixel.x,adjacent.y));
        float3 xy=bloomPixel(adjacent);
        float3 lo=min(min(value,x),min(y,xy));
        float3 hi=max(max(value,x),max(y,xy));
        float4 wx=catmullWeights(f.x),wy=catmullWeights(f.y);
        float3 stable=0;
        RESOLVE_LOOP for(int j=0;j<4;++j) {
            RESOLVE_LOOP for(int i=0;i<4;++i) {
                int2 p=clamp(pixel+delta*int2(i-1,j-1),0,int2(frame.screen.xy)-1);
                stable+=bloomPixel(p)*(wx[i]*wy[j]);
            }
        }
        value=clamp(stable,lo,hi);
    }
#endif
    // Do not filter depth across a silhouette. The photometric path
    // validates the support of the colour filter, including at a cutout.
    float historyWeight=0;
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
    float blockedSky=0.;
#endif
    float weight=frame.temporal.x;
    // A current planar reflection rejects display history but can still
    // supply next frame's screen trace with a valid surface.
    float storedDepth=mv.z>0 || (frame.occlusion.y>=2. && mv.z==-2.) ? mv.w : 0;
#ifdef RECONSTRUCTION
    [branch] if(sharedResolve) {
        Reconstruction sample=reconstruct(position.xy,pixel,value,mv);
        [branch] if(frame.finishBloom.w>=28.) value=integrate(sample,position.xy);
        else {
            nextDetail[detailIndex(int2(position.xy),frame.reserved[2].zw)]=packDetail(sample.detail);
            [branch] if(frame.finishBloom.w>=12.) value=supersample(sample,position.xy);
            else value=sample.color;
#ifndef FOUR_SAMPLES
            // One unchanged frame precedes the stationary accumulator.
            // Keep the last displayed sample until a new one lands here.
            if(frame.finishBloom.w>=20. && frame.temporal.x>0.) {
                float4 prior=previous.Load(int3(int2(position.xy),0));
                if(prior.w>0.) {
#ifdef LINEAR_OUTPUT
                    prior.rgb*=abs(frame.temporal.w);
#endif
                    value=prior.rgb;
                }
            }
#endif
        }
        storedDepth=sample.depth;
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
        blockedSky=sample.blockedSky;
#endif
        historyWeight=sample.weight;
#ifdef ATMOSPHERE
        uncovered=sample.sky;
#endif
    } else
#endif
#ifdef OUTLINES
    {
        [branch] if(contour) {
            Outline edge=outline(position.xy,pixel,mv);
            value=lerp(value,edge.history,edge.weight);
            historyWeight=edge.weight;
            contour=edge.found;
        }
    }
    [branch] if(!sharedResolve && !contour && weight>0 && mv.z>0 && all(uv>=0) && all(uv<1)) {
#else
    if(weight>0&&mv.z>0&&all(uv>=0)&&all(uv<1)) {
#endif
        int2 size=int2(frame.screen.xy);
#ifdef PHOTOMETRIC
        // Validate every tap of the previous colour against the surface.
        float2 at=uv*frame.screen.xy-.5;
        int2 start=int2(floor(at));
        float2 f=frac(at);
        float4 reuse=0;
        [unroll] for(int j=0;j<4;++j) {
            int2 offset=int2(j%2,j/2);
            int2 p=clamp(start+offset,0,size-1);
            float4 c=previous.Load(int3(p,0));
            float2 w=1.-abs(float2(offset)-f);
            float error=abs(c.w-mv.z), tolerance=max(.005,.015*mv.z);
            float coeff=c.w>0 && error<tolerance ? w.x*w.y : 0.;
            // Soften only valid, contributing taps. Missing support still rejects the entire footprint.
            if(frame.finishBloom.w>=2.)
                confidence=min(confidence,1.-coeff*(1.-historySupport(error/tolerance)));
            reuse+=float4(c.rgb,1)*coeff;
        }
        // Require effectively the entire bilinear footprint. Allow for
        // floating point summation of the weights at pixel boundaries.
        if(reuse.w>.99999) {
#else
        float z=previous.Load(int3(int2(uv*frame.screen.xy),0)).w;
        if(abs(z-mv.z)<max(.005,.015*mv.z)) {
#endif
#ifdef WEB
            float3 mean=around.sum,second=around.squares,lo=around.low,hi=around.high;
#else
            float3 mean=0,second=0,lo=1e10,hi=-1e10;
            RESOLVE_LOOP for(int k=0;k<9;++k) {
                int2 q=clamp(pixel+int2(k%3-1,k/3-1),0,size-1);
#ifdef FOUR_SAMPLES
                float3 xyz=yCoCg(readScene(q).rgb);
#else
                float3 xyz=yCoCg(sceneUnits(sceneColor.Load(int3(q,0)).rgb));
#endif
                mean+=xyz; second+=xyz*xyz;
                lo=min(lo,xyz); hi=max(hi,xyz);
            }
#endif
            mean/=9;
            float3 span=1.5*sqrt(abs(second/9-mean*mean));
#ifdef PHOTOMETRIC
#ifdef LINEAR_OUTPUT
            // Automatic exposure changes the pre-exposure between frames. Bring the
            // stored history to this frame's scale instead of discarding it.
            float3 old=yCoCg(reuse.rgb/reuse.w*abs(frame.temporal.w));
#else
            float3 old=yCoCg(reuse.rgb/reuse.w);
#endif
#else
            float3 old=yCoCg(previous.SampleLevel(linearClamp,uv,0).rgb);
#endif
            float3 history=fromYCoCg(clamp(old,max(lo,mean-span),min(hi,mean+span)));
            // Reduce history for fast motion and partially covered surfaces.
            float speed=length(mv.xy*frame.screen.xy);
            historyWeight=weight*saturate(current.a)/(1+.05*speed);
#ifdef PHOTOMETRIC
            historyWeight*=confidence;
#endif
            value=lerp(value,max(0,history),historyWeight);
        }
    }
    Resolved o;
    // Store the sharp linear result before any display effect changes it.
#ifdef ATMOSPHERE
    o.history=float4(storedDepth!=0?min(value,65000.):float3(0),storedDepth);
    // Evaluate the analytic sky once at the output ray. It has no surface
    // motion, so only premultiplied scene colour enters the shared history.
    if(sharedResolve && uncovered>0 && frame.reserved[0].y!=1) {
        sky=atmosphereSky(atmosphereAtlas,linearClamp,skyPixel);
        skyReady=true;
        value+=sky*(frame.reserved[1].x*uncovered);
    }
#else
    o.history=float4(value,storedDepth);
#endif
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
    // Subtract once, after writing unmodified linear colour history. A scalar cannot recover spectral changes.
    if(blockedSky>0. && !programPixel)
        value*=saturate(1.-blockedSky/max(dot(value,float3(.2126,.7152,.0722)),1.e-8));
#endif
    [branch] if(!programPixel && opticsActive()) {
        float4 blurred=opticsGather(scenePosition,value);
        value=blurred.rgb;
#ifdef ATMOSPHERE
        // Sky is smooth at this scale. One integration serves every open tap.
        if(blurred.w>0.) {
            if(!skyReady) sky=atmosphereSky(atmosphereAtlas,linearClamp,skyPixel);
            value+=sky*(frame.reserved[1].x*blurred.w);
        }
#endif
    }
#ifdef PHOTOMETRIC
    if(frame.reserved[0].y>0) {
        float linear=value[uint(frame.reserved[1].y)];
        if(frame.reserved[0].y==1) linear=value.r*(1./32768.)+value.g*256.;
        // Keep the high 24 bits of binary32. A single half fits exactly.
        // Mixed scales and sample averages can lose low mantissa bits.
        uint word=asuint(linear);
        o.display=float4(float3((word>>24)&255u,(word>>16)&255u,(word>>8)&255u)/255.,1);
    } else
#endif
#ifdef LINEAR_OUTPUT
    {
        // The output pass meters the alpha and maps the colour for the display.
        float3 exposed=max(float3(0,0,0),value*frame.ambientExposure.w);
        // A positive temporal.w marks an adapting view: extract bloom at the gain it
        // displayed last frame rather than at the pre-exposure, which lags behind it.
        float4 state=exposureStates[0];
        if(frame.temporal.w>0. && state.w>0. && frame.reserved[1].x>0.)
            bloomExposureScale=state.y/frame.reserved[1].x;
        float luminance=dot(exposed,float3(.2126,.7152,.0722));
        int debugMode=int(frame.finishBloom.y+.5);
        if(frame.finishBloom.z>0. && debugMode>0 && debugMode<32) {
            o.display=float4(finishDebug(debugMode,exposed,mv,historyWeight),-1);
        } else {
            [branch] if(frame.finishBloom.z>0. && frame.finishBloom.x>0.)
                exposed+=opticalBloom(pixel,bloomCenter)*(frame.finishBloom.x*.25/bloomExposureScale);
            o.display=float4(exposed,luminance);
        }
    }
#else
    if(frame.finishBloom.z<=0.) {
        o.display=float4(toDisplay(value*frame.ambientExposure.w),1);
#ifdef OPEN_SKY
        o.display.rgb=hideSteps(o.display.rgb,position.xy);
#endif
    } else {
        float3 exposed=max(0,value*frame.ambientExposure.w);
        int debugMode=int(frame.finishBloom.y+.5);
        if(debugMode>0 && debugMode<32) {
            o.display=float4(finishDebug(debugMode,exposed,mv,historyWeight),1);
        } else {
            [branch] if(frame.finishBloom.x>0.)
                exposed+=opticalBloom(pixel,bloomCenter)*(frame.finishBloom.x*.25);
            o.display=float4(toFinishedDisplay(exposed,frame.finishTone),1);
#ifdef OPEN_SKY
            o.display.rgb=hideSteps(o.display.rgb,position.xy);
#endif
        }
    }
#endif
    // Invalid history must remain finite even for very bright output.
    if(programPixel) o.history=0.;
    return o;
}
