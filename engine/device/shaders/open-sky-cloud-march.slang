// Draws the clouds of the open sky.
//   COVER    csCloudCover    farthest surface that each traced pixel may show
//   MARCH    csCloudMarch    light and what is left of the light behind, one ray for many pixels
//   SHAFTS   csCloudShafts   what the shade of clouds changes in the sky behind them, in gaps and shafts
//   WHOLE    csCloudWhole    the same for every direction, for mirrors, light and small devices
//   AROUND   csCloudAround   what neighbouring rays have in common, and where the clouds in them are
//   REBUILD  csCloudRebuild  keeps the ray nearest to each place of the view from frame to frame
// What the last two read and write, besides sky, cloud and lamp:
//   AROUND   11 trace t6, 12 tracePlaces t7 -> 30 cloudPlaces u0 rgba16f, 31 around u1 rgba32ui, both as wide as the trace
//   REBUILD  11 trace t6, 12 tracePlaces t7, 13 lastRays t8, 14 around t9, 15 cloudPlaces t10 -> 30 rays u0 rg32ui, lamp.rebuilt.xy wide
// Rays are a picture for cloudMix() in open-sky-cloud-rays.slang. A place may be higher than wide.
// Light is exposed in all results. See docs/open-sky.md.
#include "open-sky-cloud-light.slang"

#ifdef COVER
#ifndef DEPTH_SAMPLES
#define DEPTH_SAMPLES 1
#endif
#if DEPTH_SAMPLES>1
[[vk::binding(12,0)]] Texture2DMS<float,DEPTH_SAMPLES> sceneDepth : register(t7);
#else
[[vk::binding(12,0)]] Texture2D<float> sceneDepth : register(t7);
#endif
// Nothing was drawn where the depth is that of an empty pixel, however near the far plane of the camera is. That is 1, or 0
// where the depth is reversed: there the values come close to 0 with the distance, and in a parallel view they fall.
float metres(float z) { if(z==(lamp.depth.x>.5*lamp.depth.z ? 1. : 0.)) return 1e9; float d=(lamp.depth.y-z*lamp.depth.w)/(z*lamp.depth.z-lamp.depth.x); return d>0. && d<1e6 ? d : 1e9; }
[[vk::binding(30,0)]] [format("r32f")] WTexture2D<float> coverOut : register(u0);
[numthreads(8,8,1)]
void csCloudCover(uint3 id:SV_DispatchThreadID) {
    if(any(float2(id.xy)>=lamp.trace.xy)) return;
    float2 wide=sky.screen.xy/lamp.trace.xy; int2 last=int2(sky.screen.xy)-1;
    float far=0.;
    [loop] for(int i=0;i<16;++i) {
        int2 p=clamp(int2((float2(id.xy)+(float2(i&3,i>>2)+.5)/4.)*wide),0,last);
#if DEPTH_SAMPLES>1
        [unroll] for(int k=0;k<DEPTH_SAMPLES;++k) far=max(far,.001*metres(sceneDepth.Load(p,k)));
#else
        far=max(far,.001*metres(sceneDepth.Load(int3(p,0))));
#endif
    }
    coverOut.Store(id.xy,far);
}
#endif

#if defined(MARCH) || defined(WHOLE) || defined(SHAFTS)
[[vk::binding(14,0)]] StructuredBuffer<float4> skylight : register(t9);
#endif
#if defined(WHOLE) || defined(SHAFTS)
// The tables of the air show land in the light of a clear sky. This is what clouds make of it where a ray ends there: light
// to add, exposed, and the share of the light in the table that stays.
float4 landUnder() {
    float3 beam=landBeam(), clear=beam+landSky(), now=beam*skylight[17].w+landSky()*skylight[16].w+SKY_PI*skylight[16].rgb, share=now/max(1e-20,clear);
    float even=min(1.,min(share.x,min(share.y,share.z)));
    return float4(skyColour(max(0.,now-even*clear)*sky.ground.rgb/SKY_PI)*sky.clock.w,even);
}
#endif

#if defined(MARCH) || defined(WHOLE) || defined(SHAFTS)
[[vk::binding(11,0)]] Texture3D<float4> depths : register(t6);
#if defined(MARCH) || defined(WHOLE)
#include "open-sky-cloud-rain.slang"
#else // The shafts of light need no rain.
struct RainRay { float3 light; float left, place, first, flash; bool behind; };
#endif

// Kilometres along a ray between two heights, or an empty span.
float2 cloudSpan(float h,float mu,float2 l) {
    float r=sky.ground.w, b=(r+h)*mu;
    float2 c=(l-h)*(2.*r+h+l), under=b*b+c; // under.x for the lower shell, under.y for the upper.
    if(under.y<=0.) return float2(0,-1);
    float2 root=sqrt(max(0.,under));
    float from, to;
    if(h<l.x) { from=root.x-b; to=root.y-b; if(skyGround(h,mu)>0.) return float2(0,-1); }
    else {
        from=h>l.y ? (mu<0. ? -b-root.y : -1.) : 0.;
        if(from<0.) return float2(0,-1);
        to=mu<0. && under.x>0. ? -b-root.x : root.y-b;
    }
    return float2(from,to);
}
// The same for all clouds.
float2 cloudSpan(float h,float mu) { return cloudSpan(h,mu,cloudLevels()); }
float3 skylightAt(uint first,float k) {
    float x=clamp(k*8.-.5,0.,7.); uint a=uint(x), b=min(a+1u,7u);
    return lerp(skylight[first+a].rgb,skylight[first+b].rgb,x-float(a));
}
// The place t kilometres along a ray, and how long a step is there.
float3 cloudOn(float h,float2 eye,float3 d,float t) { return float3(eye.x+d.x*t,skyHeight(h,d.y,t),eye.y+d.z*t); }
// It is made for a view 60 degrees high. A longer lens shows smaller things.
float cloudStride(float t) { return (.003+.0037*clamp(length(sky.up.xyz)/.577,.25,1.)*t)*lamp.march.y; }
struct CloudRay {
    float3 light; // Exposed, in the colours of the scene, with the air that lies before the cloud.
    float left;   // Share of what is behind.
    float place, first; // Kilometres to the middle of what is seen, and to the first of it, 1e4 without a cloud.
    float flash;  // Light of a lightning that gives one thousand lux at one kilometre.
};
// Light of the air from the eye to `end` kilometres under and between the clouds. `less`: 1 for what they change in it.
// The sum follows shade and sky light in proportion, so a part needs one step of the air and many looks at the shade.
float3 airUnder(float h,float2 eye,float3 d,float end,float less,inout float3 open) {
    AirPhases p; p.sun=phaseHaze(dot(d,sky.sun.xyz)); p.moon=phaseHaze(dot(d,sky.moon.xyz));
    float2 l=cloudLevels(); float3 air=0; skyReach=less>0. ? 1. : sky.airTint.w;
    float3 grey=skylight[16].rgb*skyUnder(d.y);
    const int parts=8, looks=4;
    [loop] for(int i=0;i<parts;++i) {
        float a=float(i)/parts, b=float(i+1)/parts; a*=a*end; b*=b*end;
        float shade=0.;
        [loop] for(int k=0;k<looks;++k) {
            float s=lerp(a,b,(k+.5)/looks), up=skyHeight(h,d.y,s);
            shade+=cloudShade(float3(eye.x+d.x*s,up,eye.y+d.z*s),lerp(1.,skylight[17].w,1.-smoothstep(l.x,l.y,up)))/looks;
        }
        float under=1.-smoothstep(l.x,l.y,skyHeight(h,d.y,.5*(a+b)));
        skyShade=shade-less; skyPass=lerp(1.,skylight[16].w,under)-less; skyGrey=lerp(skylight[17].rgb,grey,under);
        airOnward(h,d,p,a,b,air,open);
    }
    air*=skyBand(h,d); // As in the sky behind, and the taste for what lies in front.
    return less>0. ? air : air*skyVeil(open.g);
}
// The sky is drawn without the shade of clouds. This is what they change in it along a ray, exposed: less than zero in
// a shaft of shade. Gaps between clouds get it, and nothing in front of land, whose air knows the shade already.
float3 cloudShafts(float h,float2 eye,float3 d,float end) {
    if(end<=0. || skyGround(h,d.y)>0.) return 0;
    end=max(end,min(24./max(.16,d.y),150.)); // Clouds light the air high above them too.
    float3 open=1., c=airUnder(h,eye,d,end,1.,open);
    return sky.clock.w*float3(dot(sky.colour[0].rgb,c),dot(sky.colour[1].rgb,c),dot(sky.colour[2].rgb,c));
}
// What the ray along d meets between span.x and span.y, for an eye at height h above the sea and at `eye` in kilometres.
// `foot`: width of what the ray stands for at one kilometre. `falls`: the rain along the ray.
CloudRay cloudTrace(float h,float2 eye,float3 d,float2 span,float foot,int steps,RainRay falls) {
    float range=lamp.march.z, c=dot(d,lamp.toLight.xyz);
    CloudLook look=cloudLook(c); float peak=cloudPeak(c);
    // SkyLook::silver. Only what goes on forward gets it, and of that only what has turned once or twice: the rims.
    [branch] if(sky.cloudShade.w!=1.) { float rim=lerp(1.,sky.cloudShade.w,pow(look.along,16.)); look.once*=rim; look.twice*=rim; peak*=sky.cloudShade.w; }
    float2 l=cloudLevels();
    float left=1., t=span.x, first=1e4, weights=0., places=0., flash=0.;
    float3 light=0, behind=0, source=0; float since=0.; float3 front=0, rest=0; // Place, weight and fold of the first half kilometre of cloud, and of what is seen behind it.
    int live=int(lamp.march.w), used=0;
    CloudWay way; way.low=span; way.ice=float2(0,-1); cloudStorms=0u;
    [branch] if(cloud.reach.w>0.) {
        way.low=cloudSpan(h,d.y,cloud.reach.xz); way.ice=cloudSpan(h,d.y,cloud.reach.w-float2(CLOUD_ANVIL,0));
        [loop] for(int i=0;i<4;++i) {
            if(cloud.storms[2*i].z<=0.) continue;
            // Half the diagonal of its square, and a kilometre more, as a look toward the light may leave the ray a little.
            float3 place=cloudStormPlace(i); float2 to=place.xy-eye-cloudAnchor().xz;
            if(length(to-d.xz*clamp(dot(to,d.xz)/max(1e-6,dot(d.xz,d.xz)),0.,span.y))<.71*place.z+1.) cloudStorms|=1u<<uint(i);
        }
    }
    // Rays of a group wait for each other. So there is one loop and one look at the clouds in it, and every ray does
    // with it what it needs next: a step toward a cloud, its front, a step inside, or a look toward the light.
    const int OUTSIDE=0, FRONT=1, INSIDE=2, SUN=3;
    int state=OUTSIDE, k=0;
    float2 before=0, inner=0; // The last place outside and how far the surface was from it, and the first inside.
    float3 q=0; float s=0., w=0., gapAt=0., rawAt=0., deep=0., at=0., last=0., fine=0., middle=0., longer=0.;
    const float grows=live<4 ? 3. : 2.;
    float3 anchor=cloudAnchor(), sun=lamp.toLight.xyz;
    [loop] for(int i=0;i<500;++i) {
        // Late steps grow, as those of a wide lens do, so that nobody runs out of looks before the end of the way.
        float ds=cloudStride(t), late=max(used-.6*steps,.3*(i-300)), width=max(foot*t,.012);
        float least=.7*(ds+(.003+.0037*t)*lamp.march.y*(exp2(max(0.,late)/(.1*steps))-1.));
        float3 p;
        if(state==SUN) {
            p=q+sun*(k<live ? at+.5*longer : max(.3,2.*at)); width=max(foot*s,max(.012,.5*longer));
        } else {
            if(t>=span.y || left<.01 || used>=steps) break;
            s=t;
            if(state==FRONT) { s=lerp(before.x,inner.x,clamp(before.y/(before.y-inner.y),.15,.85)); width=max(foot*s,.001); }
            else if(state==INSIDE) { ds=min(cloudStride(t)*(2.-left),span.y-t); s=t+min(.5*ds,.025); width=max(foot*s,.001)/max(left,.2); }
            p=cloudOn(h,eye,d,s);
        }
        float3 air=p+anchor;
        CloudNearby about=cloudNearby(air,s,way,state==OUTSIDE); float gap=about.gap;
        if(state==OUTSIDE && about.reach>max(.5*ds,.05)) { before=float2(t,about.reach); t+=max(about.reach,least); continue; }
        if(state==SUN && k==live) {
            state=INSIDE;
            // Light wanders some 200 metres inside a cloud, so what is smaller shades softly and only a whole cloud has a
            // dark side. A ball turns the same at all three distances.
            float slope=.45*fine+.35*middle+.2*clamp((gap-rawAt)/max(.3,2.*at),-1.,1.);
            // The wide texels of far clouds would mix the dark inside into a surface that light grazes. What is seen
            // faces the eye, so a place beside the light's way and nearer to the eye is out of the body.
            float3 aside=1.6*max(0.,cloudDepthsWidth(q)-.375)*(c*sun-d);
            // Its mean over a texel would also put the dark inside on a lit front, so the last section reaches half a texel
            // farther before the volume takes over.
            float reach=.5*cloudDepthsWidth(q);
            float4 beyond=cloudDepths(depths,q+sun*(at+reach)+aside), around=cloudDepths(depths,q);
            float own=deep+last*reach+beyond.x, all=max(own,around.x+around.y);
            float up=saturate((q.y-l.x)/(l.y-l.x));
            float tilt=clamp(((sky.ground.w+h)*sun.y+s*c)/(sky.ground.w+q.y),-1.,1.);
            float3 beam=lamp.power.rgb*skyBeam(through,smooth,q.y,tilt,lamp.toLight.w);
            float glow=cloudGlow(look,own,all,slope,abs(tilt),beyond.w);
            // The look of a game, see render::SkyLook. A real sky takes none of these ways, so no bit of it changes.
            [branch] if(any(sky.cloudColor.rgb!=1.)) beam*=sky.cloudColor.rgb;
            [branch] if(sky.cloudColor.w!=1.) glow*=pow(clamp(glow/cloudGlow(look,.5,all,1.,abs(tilt),1.),1e-4,1.),sky.cloudColor.w-1.);
            source=CLOUD_AUREOLE*beam*glow;
            behind=beam*beyond.w;
            // Droplets take nothing away, so even light stays even, in a crease as on a billow.
            // What comes out below a closed layer comes from deep inside, so it is more than twice as bright overhead as
            // near the horizon. Fitted to light traced through closed layers.
            float4 sent=skylight[26]; float falls=lerp(max(.2,.55+.75*d.y),1.,around.z);
            source=max(source,sent.rgb*(around.z*falls));
            float3 even=lerp(skylightAt(8,up),skylightAt(0,up)*lerp(lerp(sent.w*falls,1.,around.z),1.,cloud.rain.w),around.z);
            // Under a low sun the horizon is far brighter on its side. That light comes in by what lies in its way on both
            // sides, and goes on forward.
            even+=around.z*skylightAt(18,up)*((around.y-own)/(own+around.y+11.8)+.5*c);
            [branch] if(any(sky.cloudShade.rgb!=1.)) even*=sky.cloudShade.rgb;
            source+=even;
            light+=w*source;
            continue;
        }
        CloudSeen here=cloudDetailed(air,gap,about.push,width);
        [branch] if(way.ice.y>way.ice.x) {
            if(state!=SUN && s<way.ice.x) here.gap=min(here.gap,max(.01,way.ice.x-s)); // No step across a thin end.
            else if(state==SUN || s<way.ice.y) cloudIce(air,width,here);
        }
        if(state==OUTSIDE) {
            if(here.loss>.02) {
                inner=float2(t,min(here.gap,-.0005)); k=0;
                state=before.y>0. ? FRONT : INSIDE;
            } else {
                if(.8*here.gap<ds) ++used; // Only looks that hold a ray up count.
                before=float2(t,here.gap); t+=max(least,.8*here.gap);
            }
        } else if(state==FRONT) {
            // Close in on the front with all its detail. A straight line between the two places would paint rings.
            if(here.loss>.02) inner=float2(s,min(here.gap,-.0005)); else before=float2(s,max(here.gap,.0005));
            if(++k==3) { t=inner.x; state=INSIDE; }
        } else if(state==INSIDE) {
            float loss=here.loss*CLOUD_TURNED*smoothstep(range,.8*range,s);
            t+=ds;
            if(loss<=.01) { if(here.gap>ds) { state=OUTSIDE; before=0; } continue; }
            float opaque=1.-exp(-loss*ds);
            if(weights<=0.) first=s;
            w=left*opaque; weights+=w; places+=w*s;
            left*=1.-opaque;
            // What adds little takes the light of the step before it.
            if(s-first<.5) front+=w*float3(s,1,here.fold);
            else { // Behind a gap begins another cloud. The mean of both would lie in the air between them.
                if(s*rest.y-rest.x>.5*rest.y) rest.xz=rest.y*float2(s,here.fold);
                rest+=w*float3(s,1,here.fold);
            }
            since+=w;
            if(since<.08 && weights>w) { light+=w*source; continue; }
            since=0.; q=p;
            gapAt=here.gap; rawAt=gap; deep=0.; at=0.; k=0;
            // The first is short enough for a billow, and all together reach past a texel of the light volume.
            longer=max(max(.012,.35*foot*s),.08*cloudDepthsWidth(q));
            state=SUN;
        } else { // Sections toward the light, each longer than the last.
            last=here.loss*CLOUD_TURNED; deep+=last*longer; at+=longer;
            // The way out of the cloud gets longer or shorter toward the light: that is how its surface stands.
            middle=clamp((here.gap-gapAt)/(at-.5*longer),-1.,1.);
            if(k<2) fine=middle;
            longer*=grows; ++k;
        }
    }
    // The answer to a flash, for what is seen first and for what lies behind it. Once each, after all rays are done.
    [branch] if(flashes() && weights>0.) {
        flash=front.y*cloudFlash(cloudOn(h,eye,d,front.x/front.y),front.z/front.y);
        if(rest.y>.02) flash+=rest.y*cloudFlash(cloudOn(h,eye,d,rest.x/rest.y),rest.z/rest.y);
    }
    CloudRay o;
    // A ray that ran out of light early lets nothing through.
    o.left=left<.01 ? 0. : (left-.01)/.99;
    light+=behind*peak*o.left*(1.-o.left);
    // Rain hangs before the clouds for all who stand below them, and behind them for all who fly above.
    [branch] if(falls.left<1.) {
        float hidden=1.-falls.left, seen=falls.behind ? o.left : 1.;
        if(!falls.behind) { light*=falls.left; flash*=falls.left; weights*=falls.left; places*=falls.left; }
        light+=seen*falls.light; flash+=seen*falls.flash; weights+=seen*hidden; places+=seen*hidden*falls.place;
        first=min(first,falls.first); o.left*=falls.left;
    }
    o.first=first; o.flash=flash;
    o.place=weights>0. ? places/weights : span.y>span.x ? min(span.x,range) : range;
    if(weights>0.) {
        // The air before the cloud, from the same sum as that of the sky and of surfaces.
        float3 open=1., air=airUnder(h,eye,d,o.place,0.,open);
        light=light*open+air*(1.-o.left);
        o.flash*=open.g;
    }
    o.light=min(skyColour(light)*sky.clock.w,6e4);
    return o;
}
#endif

#if defined(MARCH) || defined(WHOLE)
// Along the horizon a ray comes to the clouds so far away that none are drawn. They do not end there, or the bright air
// behind them would lie on the land as a line of light. Seen this flat they close at once: one even grey, as far as there
// are any. `reach`: kilometres to where the ray comes to them. Only from below.
void cloudsBeyond(inout CloudRay o,float h,float2 eye,float3 d,float reach) {
    float range=lamp.march.z, share=smoothstep(.8*range,range,reach), gaps=skylight[17].w;
    gaps*=gaps; share*=o.left*(1.-gaps*gaps);
    if(share<=0. || h>=cloudLevels().x) return;
    float3 open=1., air=airUnder(h,eye,d,range,0.,open);
    o.light=min(o.light+share*skyColour(.55*skylight[16].rgb*open+air)*sky.clock.w,6e4);
    if(o.first>=1e4) { o.first=.95*range; o.place=range; }
    o.left-=share;
}
#endif

// Which frame a ray is of, in the last lane of tracePlaces. 0 stands for land in front of all clouds. A frame may leave out
// rays: what the last ray there found stays, and only a ray of this frame counts as new.
float cloudStamp() { return 1.+float(uint(sky.clock.z)&63u); }

#ifdef MARCH
[[vk::binding(15,0)]] Texture2D<float> cover : register(t10);
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> traceOut : register(u0);
[[vk::binding(31,0)]] [format("rgba16f")] WTexture2D<float4> tracePlacesOut : register(u1);
// Sixteen rays that lie beside each other look for the rain together.
groupshared float2 falling[4]; // Where rain is along them.
float2 rainClear(float h,float2 eye,float2 corner) {
    float2 step=sky.screen.xy/lamp.trace.xy, span=float2(1e4,-1);
    [loop] for(int k=0;k<4;++k) {
        float2 a=rainSpan(h,normalize(skyRay((corner+4.*float2(k&1,k>>1))*step)).y);
        if(a.y>a.x) span=float2(min(span.x,a.x),max(span.y,a.y));
    }
    return span.y>span.x ? rainWhere(h,eye,normalize(skyRay((corner+2.)*step)),span) : float2(0,-1);
}
[numthreads(8,8,1)]
void csCloudMarch(uint3 id:SV_DispatchThreadID,uint3 group:SV_GroupID,uint member:SV_GroupIndex) {
    if(member<4u) {
        float2 corner=float2(group.xy*8u+4u*uint2(member&1u,member>>1u)), at=float2(sky.eye.x,sky.eye.z)*.001;
        [branch] if(rainFalls()) falling[member]=rainClear(max(.0005,sky.eye.w),at,corner);
    }
    GroupMemoryBarrierWithGroupSync();
    if(any(float2(id.xy)>=lamp.trace.xy)) return;
    float2 pixel=(float2(id.xy)+lamp.trace.zw)*sky.screen.xy/lamp.trace.xy;
    float3 ray=skyRay(pixel); float stretch=length(ray); float3 d=ray/stretch;
    float h=max(.0005,sky.eye.w);
    float2 span=cloudSpan(h,d.y); float reach=span.y>span.x ? span.x : 0.; span.y=min(span.y,lamp.march.z);
    // Surfaces in front of every cloud hide them. Nothing else shortens a ray, or the outline of a hill would stay
    // behind in the picture that lasts.
    float far=0.;
    [loop] for(int i=0;i<9;++i) far=max(far,cover.Load(int3(clamp(int2(id.xy)+int2(i%3,i/3)-1,0,int2(lamp.trace.xy)-1),0)));
    uint block=(id.x>>2u&1u)+2u*(id.y>>2u&1u);
    float2 wet=float2(0,-1);
    [branch] if(rainFalls()) { // It hangs in front of land too, and ends there.
        float2 own=rainSpan(h,d.y), all=falling[block];
        wet=float2(max(own.x,all.x),min(min(own.y,all.y),far*stretch));
    }
    bool closes=reach>.8*lamp.march.z && far*stretch>lamp.march.z;
    if((span.y<=span.x || far*stretch<span.x) && wet.y<=wet.x && !closes) {
        traceOut.Store(id.xy,float4(0,0,0,1));
        // The last lane says that nothing is known here, or when a ray found no cloud.
        tracePlacesOut.Store(id.xy,float4(lamp.march.z,1e4,0,span.y>span.x ? 0. : cloudStamp()));
        return;
    }
    // Width of a rebuilt pixel at one kilometre.
    float foot=length(sky.up.xyz)*2.*sky.screen.w*lamp.rebuilt.z;
    float2 eye=float2(sky.eye.x,sky.eye.z)*.001;
    RainRay falls=rainNone();
    [branch] if(wet.y>wet.x) falls=rainTrace(h,eye,d,wet,foot,rainStart(id.xy,uint(sky.clock.z)));
    // Nothing is seen of a cloud behind land or behind dense rain.
    span=far*stretch<span.x || (falls.left<.01 && !falls.behind) ? float2(0,-1) : span;
    CloudRay o=cloudTrace(h,eye,d,span,foot,int(lamp.march.x),falls);
    if(closes) cloudsBeyond(o,h,eye,d,reach);
    traceOut.Store(id.xy,float4(o.light,o.left));
    tracePlacesOut.Store(id.xy,float4(o.place,o.first,min(o.flash,6e4),cloudStamp()));
}
#endif

#ifdef SHAFTS
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> shaftsOut : register(u0);
// One value for two traced rays along each axis. Everything in it is wide.
[numthreads(8,8,1)]
void csCloudShafts(uint3 id:SV_DispatchThreadID) {
    float2 size=ceil(.5*lamp.trace.xy);
    if(any(float2(id.xy)>=size)) return;
    float3 d=normalize(skyRay((id.xy+.5)/size*sky.screen.xy)); float h=max(.0005,sky.eye.w);
    if(skyGround(h,d.y)>0.) { float4 land=landUnder(); shaftsOut.Store(id.xy,float4(land.rgb,land.a-1.)); return; }
    shaftsOut.Store(id.xy,float4(cloudShafts(h,float2(sky.eye.x,sky.eye.z)*.001,d,min(cloudSpan(h,d.y).y,lamp.march.z)),0));
}
#endif

#ifdef WHOLE
[[vk::binding(19,0)]] Texture2D<float4> behind : register(t13); // High clouds in the rows in work: light, and what they hide.
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> wholeOut : register(u0);
// lamp.trace.xy: size of the map, see skyUnfold. lamp.part.x: first row in work.
[numthreads(8,8,1)]
void csCloudWhole(uint3 id:SV_DispatchThreadID) {
    uint2 at=uint2(id.x,id.y+uint(lamp.part.x));
    if(any(float2(at)>=lamp.trace.xy)) return;
    float3 d=skyUnfold((at+.5)/lamp.trace.xy); float h=max(.0005,sky.eye.w), foot=3.545/lamp.trace.x;
    float2 span=cloudSpan(h,d.y), eye=float2(sky.eye.x,sky.eye.z)*.001; float reach=span.y>span.x ? span.x : 0.; span.y=min(span.y,lamp.march.z);
    float4 high=behind.Load(int3(id.xy,0));
    if(skyGround(h,d.y)>0.) { float4 land=landUnder(); high.rgb+=land.rgb*(1.-high.a); high.a=1.-(1.-high.a)*land.a; }
    RainRay falls=rainNone();
    [branch] if(rainFalls()) {
        float2 wet=rainSpan(h,d.y);
        if(wet.y>wet.x) wet=rainWhere(h,eye,d,wet);
        falls=rainTrace(h,eye,d,wet,foot,.5);
    }
    if(span.y<=span.x && falls.left>=1. && reach<=.8*lamp.march.z) { wholeOut.Store(at,float4(high.rgb,1.-high.a)); return; }
    CloudRay o=cloudTrace(h,eye,d,span,foot,int(lamp.march.x),falls);
    cloudsBeyond(o,h,eye,d,reach);
    if(o.left>0.) o.light+=o.left*cloudShafts(h,eye,d,span.y);
    wholeOut.Store(at,float4(o.light+o.left*high.rgb,o.left*(1.-high.a)));
}
#endif

#ifdef AROUND
[[vk::binding(11,0)]] Texture2D<float4> trace : register(t6);
[[vk::binding(12,0)]] Texture2D<float4> tracePlaces : register(t7);
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> cloudPlacesOut : register(u0);
[[vk::binding(31,0)]] [format("rgba32ui")] WTexture2D<uint4> aroundOut : register(u1);
// What the rays around each ray have in common: their mean and how far they scatter, and where the clouds in them are.
[numthreads(8,8,1)]
void csCloudAround(uint3 id:SV_DispatchThreadID) {
    if(any(float2(id.xy)>=lamp.trace.xy)) return;
    int2 end=int2(lamp.trace.xy)-1;
    float4 mean=0, second=0; float known=0., place=0., opaque=0., first=1e4, flash=0., smoothed=0., open=1e4;
    [loop] for(int k=0;k<9;++k) {
        int3 p=int3(clamp(int2(id.xy)+int2(k%3,k/3)-1,0,end),0);
        float4 c=trace.Load(p), q=tracePlaces.Load(p);
        if(q.w<=0.) continue;
        mean+=c; second+=c*c; known+=1.;
        // No history sharpens or calms the light of a flash. Rays count less to the sides, so that what a view reads
        // between these values has no steps where a dark scrap ends.
        float side=float((k%3==1 ? 2 : 1)*(k/3==1 ? 2 : 1)); flash+=side*q.z; smoothed+=side;
        float o=1.-c.a; place+=o*q.x; opaque+=o; first=min(first,q.y); open=min(open,q.x);
    }
    if(known<=0.) { cloudPlacesOut.Store(id.xy,float4(1e3,1e4,0,0)); aroundOut.Store(id.xy,0u); return; } // Behind land.
    mean/=known; second=sqrt(max(0.,second/known-mean*mean));
    cloudPlacesOut.Store(id.xy,float4(opaque>.001 ? place/opaque : open,first,flash/smoothed,1.));
    uint4 a=f32tof16(mean), b=f32tof16(second); aroundOut.Store(id.xy,a|b<<16u);
}
#endif

#ifdef REBUILD
#include "open-sky-cloud-rays.slang"
[[vk::binding(11,0)]] Texture2D<float4> trace : register(t6);
[[vk::binding(12,0)]] Texture2D<float4> tracePlaces : register(t7);
[[vk::binding(13,0)]] Texture2D<uint2> lastRays : register(t8);
[[vk::binding(14,0)]] Texture2D<uint4> around : register(t9);
[[vk::binding(15,0)]] Texture2D<float4> cloudPlaces : register(t10);
[[vk::binding(30,0)]] [format("rg32ui")] WTexture2D<uint2> raysOut : register(u0);
[numthreads(8,8,1)]
void csCloudRebuild(uint3 id:SV_DispatchThreadID) {
    if(any(float2(id.xy)>=lamp.rebuilt.xy)) return;
    float2 uv=(id.xy+.5)/lamp.rebuilt.xy, at=uv*lamp.trace.xy-lamp.trace.zw, pixels=sky.screen.xy/lamp.rebuilt.xy;
    int2 middle=int2(floor(at+.5)), end=int2(lamp.trace.xy)-1; int3 nearest=int3(clamp(middle,0,end),0);
    float4 place=cloudPlaces.Load(nearest);
    if(place.w<=0.) { raysOut.Store(id.xy,uint2(0,4095u)); return; } // Behind land. Nothing here is ever shown.
    // Did a ray of this frame go through this very place?
    float2 beside=(float2(middle)-at)*lamp.rebuilt.xy/lamp.trace.xy;
    bool hit=all(abs(beside)<=.5) && tracePlaces.Load(nearest).w==cloudStamp();
    // The same piece of air in the last picture.
    float3 ray=skyRay(uv*sky.screen.xy); ray/=length(ray);
    float3 moved=(sky.eye.xyz-sky.previousEye.xyz)*.001-cloudDrift(0.), v=moved+ray*place.x;
    float z=dot(v,sky.previousForward.xyz);
    float2 ndc=float2(dot(v,sky.previousRight.xyz)/dot(sky.previousRight.xyz,sky.previousRight.xyz),dot(v,sky.previousUp.xyz)/dot(sky.previousUp.xyz,sky.previousUp.xyz))/max(z,1e-6);
    float2 was=ndc*float2(.5,-.5)+.5;
    CloudKept kept; kept.seen=0; kept.spot=0; kept.age=0.;
    if(lamp.rebuilt.w>0. && sky.previousEye.w>0. && z>0. && all(was>0.) && all(was<1.)) {
        // The ray nearest to this place is kept, and only its spot moves. Mostly it is the one in the place itself. If not,
        // it is one on the sides where the borders are nearest.
        float2 to=was*lamp.rebuilt.xy; int2 base=int2(floor(to)), edge=int2(lamp.rebuilt.xy)-1, beyond=select(to-float2(base)>.5,int2(1),int2(-1));
        float best=1e9;
        [loop] for(int j=0;j<4 && best>.2;++j) {
            int2 n=clamp(base+beyond*int2(j&1,j>>1),0,edge); CloudKept c=cloudUnpack(lastRays.Load(int3(n,0)));
            c.spot+=float2(n)+.5-to; float far=dot(c.spot*pixels,c.spot*pixels)+(c.age<.5 ? 1. : 0.);
            if(c.age>0. && far<best) { best=far; kept=c; }
        }
        kept.spot=clamp(kept.spot,-1.5,1.5);
        uint4 near=around.Load(nearest); float4 mean=f16tof32(near&65535u), room=f16tof32(near>>16u);
        // How far places that lie behind each other move apart, in pixels. Where they do not, history knows better than
        // the few rays of one frame, which miss what is thin.
        float apart=length(moved-ray*dot(moved,ray))/max(place.x,.05)/(length(sky.up.xyz)*2.*sky.screen.w);
        float doubt=saturate(4.*apart/max(1.,pixels.x)-1.);
        [branch] if(doubt>0. && kept.age>0.) {
            // All four together on the line to the mean. One by one, a cloud could get its cover without its light.
            float4 off=kept.seen-mean, most=max(1.25*room,.02*max(mean,.5))/max(abs(off),1e-5);
            float4 inside=lerp(kept.seen,mean+off*saturate(min(min(most.x,most.y),min(most.z,most.w))),doubt);
            kept.age*=1.-.75*saturate(4.*abs(inside.a-kept.seen.a)); kept.seen=inside;
        }
        // A rest of the moon would shine through a closed deck.
        if(kept.seen.a<.05) kept.seen.a=min(kept.seen.a,mean.a+2.*room.a);
    }
    if(hit) {
        // Rays through the same spot are averaged as long as they agree. One through another replaces what was there.
        float4 now=trace.Load(nearest); float2 off=(kept.spot-beside)*pixels; bool same=kept.age>.9 && dot(off,off)<.02;
        float differs=max(4.*abs(now.a-kept.seen.a),2.*abs(now.g-kept.seen.g)/max(max(now.g,kept.seen.g),1e-5));
        float share=same ? max(1./(kept.age+1.),saturate(differs)) : 1.;
        kept.seen=lerp(kept.seen,now,share); kept.spot=lerp(kept.spot,beside,share); kept.age=same ? min(kept.age+1.,max(1.,lamp.rebuilt.w)) : 1.;
    } else if(kept.age<=0.) {
        // New in the picture: what lies between the rays of this frame.
        float weight=0.; int2 base=int2(floor(at));
        [loop] for(int k=0;k<4;++k) {
            int2 n=base+int2(k&1,k>>1); int3 p=int3(clamp(n,0,end),0); float2 far=1.-abs(at-float2(n));
            float w=(far.x*far.y+1e-4)*step(1e-6,tracePlaces.Load(p).w); kept.seen+=w*trace.Load(p); weight+=w;
        }
        kept.seen=weight>0. ? kept.seen/weight : f16tof32(around.Load(nearest)&65535u); kept.age=.05;
    }
    raysOut.Store(id.xy,cloudPack(kept,frac(52.9829189*frac(dot(float2(id.xy)+5.588238*float(uint(sky.clock.z)&63u),float2(.06711056,.00583715))))));
}
#endif
