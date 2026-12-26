// Draws the clouds of the open sky.
//   COVER    csCloudCover    farthest surface that each traced pixel may show
//   MARCH    csCloudMarch    light and what is left of the light behind, one ray for many pixels
//   SHAFTS   csCloudShafts   what the shade of clouds changes in the sky behind them, in gaps and shafts
//   WHOLE    csCloudWhole    the same for every direction, for mirrors, light and small devices
//   REBUILD  csCloudRebuild  puts these rays into a picture that lasts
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
float metres(float z) { float d=(lamp.depth.y-z*lamp.depth.w)/(z*lamp.depth.z-lamp.depth.x); return d>0. && d<1e6 ? d : 1e9; }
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

// Kilometres along a ray where clouds can be, or an empty span.
float2 cloudSpan(float h,float mu) {
    float2 l=cloudLevels();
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
float3 skylightAt(uint row,float k) {
    float x=clamp(k*8.-.5,0.,7.); uint a=uint(x), b=min(a+1u,7u);
    return lerp(skylight[8u*row+a].rgb,skylight[8u*row+b].rgb,x-float(a));
}
// The place t kilometres along a ray, and how long a step is there.
float3 cloudOn(float h,float2 eye,float3 d,float t) { return float3(eye.x+d.x*t,skyHeight(h,d.y,t),eye.y+d.z*t); }
float cloudStride(float t) { return (.003+.0037*t)*lamp.march.y; }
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
    const int parts=8, looks=4;
    [loop] for(int i=0;i<parts;++i) {
        float a=float(i)/parts, b=float(i+1)/parts; a*=a*end; b*=b*end;
        float shade=0.;
        [loop] for(int k=0;k<looks;++k) {
            float s=lerp(a,b,(k+.5)/looks), up=skyHeight(h,d.y,s);
            shade+=cloudShade(float3(eye.x+d.x*s,up,eye.y+d.z*s),lerp(1.,skylight[17].w,1.-smoothstep(l.x,l.y,up)))/looks;
        }
        float under=1.-smoothstep(l.x,l.y,skyHeight(h,d.y,.5*(a+b)));
        skyShade=shade-less; skyPass=lerp(1.,skylight[16].w,under)-less; skyGrey=lerp(skylight[17].rgb,skylight[16].rgb,under);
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
    CloudLook look=cloudLook(c);
    float2 l=cloudLevels();
    float left=1., t=span.x, first=1e4, weights=0., places=0., flash=0.;
    float3 light=0, behind=0, source=0; float flare=0., since=0.;
    float coarse=foot*max(1.,lamp.rebuilt.x/lamp.trace.x); // As far as rays lie apart.
    int live=int(lamp.march.w), used=0;
    // Rays of a group wait for each other, so the way to a cloud and the way through it have loops of their own.
    [loop] for(int body=0;body<24;++body) {
        if(t>=span.y || left<.01 || used>=steps) break;
        // Come close to the surface and begin right on it, so that rays beside each other see the same depth.
        float2 before=0; bool inside=false, near=body>0; // The last place outside and how far the surface was from it.
        [loop] for(int i=used;i<steps;++i) {
            if(t>=span.y) break;
            ++used;
            // Late steps grow, so that nobody runs out of them before the end of the way.
            float ds=cloudStride(t), least=.7*ds*exp2(max(0.,used-.6*steps)/(.12*steps)); float3 p=cloudOn(h,eye,d,t);
            if(!near) {
                float reach=cloudReach(p);
                if(reach>.5*ds) { before=float2(t,reach); t+=max(reach,least); continue; }
                near=true;
            }
            CloudHere here=cloudAt(p,max(coarse*t,.012)); // The finest billows cost most and hardly move the front.
            if(here.loss>.02) {
                inside=true;
                // Close in on the front with all its detail. A straight line between the two places would paint rings.
                float2 a=before, b=float2(t,min(here.gap,-.0005));
                // A long step may have gone through the front and into something behind it.
                int parts=a.y>0. ? min(8,int(ceil((t-a.x)/(1.2*ds)))) : 1; float part=(t-a.x)/parts;
                [loop] for(int k=1;k<parts;++k) {
                    float m=b.x-part*(parts-k); CloudHere there=cloudAt(cloudOn(h,eye,d,m),max(coarse*m,.012));
                    if(there.loss>.02) { b=float2(m,min(there.gap,-.0005)); break; }
                    a=float2(m,max(there.gap,.0005));
                }
                if(a.y>0.) [loop] for(int k=0;k<3;++k) {
                    float m=lerp(a.x,b.x,clamp(a.y/(a.y-b.y),.15,.85));
                    here=cloudAt(cloudOn(h,eye,d,m),max(foot*m,.001));
                    if(here.loss>.02) b=float2(m,min(here.gap,-.0005)); else a=float2(m,max(here.gap,.0005));
                }
                t=b.x;
                break;
            }
            before=float2(t,here.gap); t+=max(least,.8*here.gap);
            near=here.gap<.3;
        }
        if(!inside) break;
        [loop] for(int i=0;i<48;++i) {
            if(t>=span.y || left<.01) break;
            float ds=min(cloudStride(t)*(2.-left),span.y-t); // Longer where less of it is seen.
            // What is seen of a thick step is its front, so its light is worked out there.
            float s=t+min(.5*ds,.025); float3 q=cloudOn(h,eye,d,s);
            CloudHere here=cloudAt(q,max(foot*s,.001)/max(left,.2)); // What is seen less needs less detail.
            float loss=here.loss*CLOUD_TURNED*smoothstep(range,.8*range,s);
            t+=ds;
            if(loss<=.01) { if(here.gap>ds) break; continue; }
            float opaque=1.-exp(-loss*ds);
            if(weights<=0.) first=s;
            float w=left*opaque; weights+=w; places+=w*s;
            left*=1.-opaque;
            // What adds little takes the light of the step before it.
            since+=w;
            if(since<.08 && weights>w) { light+=w*source; flash+=w*flare; continue; }
            since=0.;
            float deep=0., at=0., fine=0., middle=0.;
            // The first is short enough for a billow, and all together reach past a texel of the light volume.
            float size=max(max(.012,.35*foot*s),.08*cloudDepthsWidth(q)), long=size, grows=live<4 ? 3. : 2.;
            [loop] for(int k=0;k<live;++k) { // Sections toward the light, each longer than the last.
                float3 a=q+lamp.toLight.xyz*(at+.5*long);
                CloudHere there=cloudAt(a,max(coarse*s,max(.012,.5*long)));
                deep+=there.loss*CLOUD_TURNED*long; at+=long;
                // The way out of the cloud gets longer or shorter toward the light: that is how its surface stands.
                middle=clamp((there.gap-here.gap)/(at-.5*long),-1.,1.);
                if(k<2) fine=middle;
                long*=grows;
            }
            // Light wanders some 200 metres inside a cloud, so what is smaller shades softly and only a whole cloud has a
            // dark side. A ball turns the same at all three distances.
            float3 inAir=q+cloudAnchor(); float wide=max(.3,2.*at);
            float slope=.45*fine+.35*middle+.2*clamp((cloudGap(inAir+lamp.toLight.xyz*wide)-cloudGap(inAir))/wide,-1.,1.);
            // The wide texels of far clouds would mix the dark inside into a surface that light grazes. What is seen
            // faces the eye, so a place beside the light's way and nearer to the eye is out of the body.
            float3 aside=1.6*max(0.,cloudDepthsWidth(q)-.375)*(c*lamp.toLight.xyz-d);
            float4 beyond=cloudDepths(depths,q+lamp.toLight.xyz*at+aside), around=cloudDepths(depths,q);
            float own=deep+beyond.x, all=max(own,around.x+around.y);
            float k=saturate((q.y-l.x)/(l.y-l.x));
            float tilt=clamp(((sky.ground.w+h)*lamp.toLight.y+s*c)/(sky.ground.w+q.y),-1.,1.);
            float3 beam=lamp.power.rgb*skyBeam(through,smooth,q.y,tilt,lamp.toLight.w);
            source=beam*cloudGlow(look,own,all,slope,abs(tilt),beyond.w);
            behind=beam*beyond.w;
            // Droplets take nothing away, so even light stays even, in a crease as on a billow.
            source+=lerp(skylightAt(1,k),skylightAt(0,k),around.z);
            light+=w*source; flare=0.;
            [branch] if(lamp.flash[0].w+lamp.flash[1].w>0.) [unroll] for(int k=0;k<2;++k) {
                float3 to=lamp.flash[k].xyz-q; float square=dot(to,to);
                if(lamp.flash[k].w>0.) flare+=exp(-sqrt(square)/lamp.flash[k].w)/(square+.04)*(.5/SKY_PI);
            }
            flash+=w*flare;
        }
    }
    CloudRay o;
    // A ray that ran out of light early lets nothing through.
    o.left=left<.01 ? 0. : (left-.01)/.99;
    light+=behind*cloudPeak(c)*o.left*(1.-o.left);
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
    o.light=min(o.light+share*skyColour(skylight[16].rgb*open+air)*sky.clock.w,6e4);
    if(o.first>=1e4) { o.first=.95*range; o.place=range; }
    o.left-=share;
}
#endif

#ifdef MARCH
[[vk::binding(15,0)]] Texture2D<float> cover : register(t10);
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> traceOut : register(u0);
[[vk::binding(31,0)]] [format("rgba16f")] WTexture2D<float4> tracePlacesOut : register(u1);
// Sixteen rays that lie beside each other cross the empty air in front of them together, as one cone.
groupshared float clear[4];
groupshared float2 falling[4]; // Where rain is along them.
float cloudClear(float h,float2 eye,float2 corner) {
    float2 step=sky.screen.xy/lamp.trace.xy;
    float3 d=normalize(skyRay((corner+2.)*step)), e=normalize(skyRay(corner*step)), g=normalize(skyRay((corner+4.)*step));
    float wide=max(length(d-e),length(d-g));
    float2 a=cloudSpan(h,d.y), b=cloudSpan(h,e.y), c=cloudSpan(h,g.y);
    if(a.y<=a.x || b.y<=b.x || c.y<=c.x) return 0.;
    float t=min(a.x,min(b.x,c.x)), end=min(a.y,lamp.march.z);
    [loop] for(int i=0;i<48;++i) {
        float r=cloudReach(cloudOn(h,eye,d,t))-t*wide;
        if(r<=.02*t || t>=end) break; // Alone the rays get farther with one step.
        t+=r/(1.+wide);
    }
    return t;
}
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
        clear[member]=cloudClear(max(.0005,sky.eye.w),at,corner);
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
        // The last lane says that nothing is known here, or that there is no cloud to know.
        tracePlacesOut.Store(id.xy,float4(lamp.march.z,1e4,0,span.y>span.x ? 0. : 1.));
        return;
    }
    // Width of a rebuilt pixel at one kilometre.
    float foot=length(sky.up.xyz)*2.*sky.screen.w*lamp.rebuilt.z;
    float2 eye=float2(sky.eye.x,sky.eye.z)*.001;
    RainRay falls=rainNone();
    [branch] if(wet.y>wet.x) falls=rainTrace(h,eye,d,wet,foot,rainStart(id.xy,uint(sky.clock.z)));
    // Nothing is seen of a cloud behind land or behind dense rain.
    span=far*stretch<span.x || (falls.left<.01 && !falls.behind) ? float2(0,-1) : float2(max(span.x,clear[block]),span.y);
    CloudRay o=cloudTrace(h,eye,d,span,foot,int(lamp.march.x),falls);
    if(closes) cloudsBeyond(o,h,eye,d,reach);
    traceOut.Store(id.xy,float4(o.light,o.left));
    tracePlacesOut.Store(id.xy,float4(o.place,o.first,min(o.flash,6e4),1));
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

#ifdef REBUILD
[[vk::binding(11,0)]] Texture2D<float4> trace : register(t6);
[[vk::binding(12,0)]] Texture2D<float4> tracePlaces : register(t7);
[[vk::binding(13,0)]] Texture2D<float4> last : register(t8);
[[vk::binding(14,0)]] Texture2D<float4> lastPlaces : register(t9);
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> cloudsOut : register(u0);
[[vk::binding(31,0)]] [format("rgba16f")] WTexture2D<float4> cloudPlacesOut : register(u1);
// Keeps thin parts sharp where the picture moves by parts of a pixel. The result stays between the four values around
// the place, or what it adds to an edge would add up from frame to frame.
float4 cloudSharp(Texture2D<float4> image,float2 uv,float2 size) {
    float2 at=uv*size-.5, base=floor(at), f=at-base;
    float2 w0=f*(-.5+f*(1.-.5*f)), w1=1.+f*f*(-2.5+1.5*f), w2=f*(.5+f*(2.-1.5*f)), w3=f*f*(-.5+.5*f), w=w1+w2;
    float2 m=(base+.5+w2/w)/size, a=(base-.5)/size, b=(base+2.5)/size;
    float4 sum=image.SampleLevel(smooth,m,0)*w.x*w.y
        +image.SampleLevel(smooth,float2(a.x,m.y),0)*w0.x*w.y+image.SampleLevel(smooth,float2(b.x,m.y),0)*w3.x*w.y
        +image.SampleLevel(smooth,float2(m.x,a.y),0)*w.x*w0.y+image.SampleLevel(smooth,float2(m.x,b.y),0)*w.x*w3.y;
    sum/=w.x*w.y+(w0.x+w3.x)*w.y+w.x*(w0.y+w3.y);
    int2 end=int2(size)-1, i=clamp(int2(base),0,end), j=min(i+1,end);
    float4 p=image.Load(int3(i,0)), q=image.Load(int3(j,0)), r=image.Load(int3(i.x,j.y,0)), t=image.Load(int3(j.x,i.y,0));
    return clamp(sum,min(min(p,q),min(r,t)),max(max(p,q),max(r,t)));
}
[numthreads(8,8,1)]
void csCloudRebuild(uint3 id:SV_DispatchThreadID) {
    if(any(float2(id.xy)>=lamp.rebuilt.xy)) return;
    float2 uv=(id.xy+.5)/lamp.rebuilt.xy, at=uv*lamp.trace.xy-lamp.trace.zw, across=lamp.rebuilt.xy/lamp.trace.xy;
    int2 middle=int2(floor(at+.5)), end=int2(lamp.trace.xy)-1;
    float2 off=at-float2(middle);
    float4 soft=0, mean=0, second=0, low=1e9, high=-1e9;
    float known=0., weight=0., place=0., opaque=0., first=1e4, flash=0., open=1e4;
    [loop] for(int k=0;k<9;++k) {
        int2 d=int2(k%3,k/3)-1; int3 p=int3(clamp(middle+d,0,end),0);
        float4 c=trace.Load(p), q=tracePlaces.Load(p);
        if(q.w<=0.) continue;
        float2 far=max(0.,1.-abs(off-float2(d))); float w=far.x*far.y+1e-4;
        soft+=c*w; flash+=q.z*w; weight+=w;
        mean+=c; second+=c*c; low=min(low,c); high=max(high,c); known+=1.;
        float o=1.-c.a; place+=o*q.x; opaque+=o; first=min(first,q.y); open=min(open,q.x);
    }
    if(known<=0.) { // Behind land. Nothing here is ever shown.
        cloudsOut.Store(id.xy,float4(0,0,0,1)); cloudPlacesOut.Store(id.xy,float4(1e3,1e4,0,0));
        return;
    }
    soft/=weight; flash/=weight; mean/=known; second=sqrt(max(0.,second/known-mean*mean));
    place=opaque>.001 ? place/opaque : open;
    // Where the ray of this frame went through this very pixel, and how much it counts.
    float2 beside=max(0.,1.-abs(off*across)); float hit=beside.x*beside.y;
    if(tracePlaces.Load(int3(clamp(middle,0,end),0)).w<=0.) hit=0.;
    float4 now=trace.Load(int3(clamp(middle,0,end),0));
    // The same piece of air in the last picture.
    float3 ray=skyRay(uv*sky.screen.xy); ray/=length(ray);
    float3 v=(sky.eye.xyz-sky.previousEye.xyz)*.001-cloudDrift(0.)+ray*place;
    float z=dot(v,sky.previousForward.xyz);
    float2 ndc=float2(dot(v,sky.previousRight.xyz)/dot(sky.previousRight.xyz,sky.previousRight.xyz),dot(v,sky.previousUp.xyz)/dot(sky.previousUp.xyz,sky.previousUp.xyz))/max(z,1e-6);
    float2 was=ndc*float2(.5,-.5)+.5;
    float held=0.; float4 kept=soft;
    if(lamp.rebuilt.w>0. && sky.previousEye.w>0. && z>0. && all(was>0.) && all(was<1.)) {
        float4 n=lastPlaces.GatherAlpha(smooth,was);
        held=min(min(n.x,n.y),min(n.z,n.w));
        if(held>0.) {
            held=lastPlaces.SampleLevel(smooth,was,0).w;
            kept=cloudSharp(last,was,lamp.rebuilt.xy);
            // How far places that lie behind each other move apart, in rebuilt pixels.
            float3 moved=(sky.eye.xyz-sky.previousEye.xyz)*.001-cloudDrift(0.);
            float apart=length(moved-ray*dot(moved,ray))/max(place,.05)/(length(sky.up.xyz)*2./lamp.rebuilt.y);
            float room=lerp(3.,1.,saturate(apart));
            float4 a=max(low,mean-room*second), b=min(high,mean+room*second);
            // Few rays miss what is thin. Where nothing moves in front of something else, history knows better.
            float4 wide=(high-low)*.75*saturate(1.-2.*apart);
            if(apart<.5) { a=min(a,low-wide); b=max(b,high+wide); }
            // All four together on the line to the mean. One by one, a cloud could get its cover without its light.
            float4 out_=kept-mean, most=max(select(out_>0.,b-mean,mean-a),.02*max(mean,.5))/max(abs(out_),1e-5);
            float4 inside=mean+out_*saturate(min(min(most.x,most.y),min(most.z,most.w)));
            float wrong=saturate(4.*abs(inside.a-kept.a));
            held*=1.-.75*wrong; kept=inside;
        }
    }
    float share=held>0. ? hit/(held+hit) : 0.;
    float4 result=lerp(kept,now,share);
    // The sun is far brighter than a cloud, so what is left of an earlier, thinner cloud must not let it through.
    result.a=min(result.a,high.a+.5*(high.a-low.a));
    held=min(held>0. ? held+hit : max(.3*hit,.05),max(1.,lamp.rebuilt.w));
    cloudsOut.Store(id.xy,float4(max(result.rgb,0.),saturate(result.a)));
    cloudPlacesOut.Store(id.xy,float4(place,first,flash,held));
}
#endif
