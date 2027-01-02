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
// Texels at the clear depth are empty, regardless of the far plane of the camera: 1, or 0 for reversed depth, where the
// values approach 0 with the distance.
float metres(float z) { if(z==(lamp.depth.x>.5*lamp.depth.z ? 1. : 0.)) return 1e9; float d=(lamp.depth.y-z*lamp.depth.w)/(z*lamp.depth.z-lamp.depth.x); return d>0. && d<1e6 ? d : 1e9; }
// Kilometres to the farthest surface of a texel, and to the one that the ray of this frame meets. Logarithmic, twelve
// bits each, in steps of 0.5 %.
float coverPack(float2 far) { uint2 v=uint2(clamp((log2(max(far,1e-3))+10.)*136.5+float2(.99,.5),0.,4095.)); return float(v.x|v.y<<12u); }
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
    float own=1e9; int2 at=clamp(int2((float2(id.xy)+lamp.trace.zw)*wide),0,last);
#if DEPTH_SAMPLES>1
    [unroll] for(int k=0;k<DEPTH_SAMPLES;++k) own=min(own,.001*metres(sceneDepth.Load(at,k)));
#else
    own=.001*metres(sceneDepth.Load(int3(at,0)));
#endif
    coverOut.Store(id.xy,coverPack(float2(far,own)));
}
#endif

#if defined(MARCH) || defined(WHOLE) || defined(SHAFTS)
[[vk::binding(14,0)]] StructuredBuffer<float4> skylight : register(t9);
#endif
#if defined(WHOLE) || defined(SHAFTS)
// The tables of the air hold land in the light of a clear sky. This corrects them for clouds where a ray ends on land:
// light to add, exposed, and the share of the light in the table that stays.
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
// The same over the levels of all clouds.
float2 cloudSpan(float h,float mu) { return cloudSpan(h,mu,cloudLevels()); }
float3 skylightAt(uint first,float k) {
    float x=clamp(k*8.-.5,0.,7.); uint a=uint(x), b=min(a+1u,7u);
    return lerp(skylight[first+a].rgb,skylight[first+b].rgb,x-float(a));
}
// The place t kilometres along a ray, and how long a step is there.
float3 cloudOn(float h,float2 eye,float3 d,float t) { return float3(eye.x+d.x*t,skyHeight(h,d.y,t),eye.y+d.z*t); }
// For a vertical field of view of 60 degrees. Shorter for a narrower one.
float cloudStride(float t) { return (.003+.0037*clamp(length(sky.up.xyz)/.577,.25,1.)*t)*lamp.march.y; }
struct CloudRay {
    float3 light; // Exposed, in the colours of the scene, with the air that lies before the cloud.
    float left;   // Share of what is behind.
    float place, first; // Kilometres to the middle of what is seen, and to the first of it, 1e4 without a cloud.
    float flash;  // Response to a flash that gives 1000 lux at one kilometre.
};
// Light of the air from the eye to `end` kilometres under and between the clouds. `less`: 1 for only the change by the
// clouds. The sum is linear in shade and sky light, so a section needs one step of the air and several samples of the
// shade. Under a low sun the layers of shadow are nearly level, and each sample would draw an edge as a line. The disc
// of the sun blurs such an edge by .0046 of its distance, so the samples spread over that height, and there are more of
// them. The jitter of a ray is smaller than the gap between samples, which hides the lines without visible grain.
static float airTurn=.5; // Jitter of the ray, 0 to 1.
float3 airUnder(float h,float2 eye,float3 d,float end,float less,inout float3 open) {
    AirPhases p; p.sun=phaseHaze(dot(d,sky.sun.xyz)); p.moon=phaseHaze(dot(d,sky.moon.xyz));
    float2 l=cloudLevels(); float3 air=0; skyReach=less>0. ? 1. : sky.airTint.w;
    float3 grey=skylight[16].rgb*skyUnder(d.y);
    const int parts=4; int looks=int(lerp(16.5,4.5,smoothstep(.08,.2,lamp.toLight.y)));
    [loop] for(int i=0;i<parts;++i) {
        float a=float(i)/parts, b=float(i+1)/parts; a*=a*end; b*=b*end;
        float shade=0.;
        [loop] for(int k=0;k<looks;++k) {
            float s=lerp(a,b,(k+.5)/looks), up=skyHeight(h,d.y,s);
            float edge=.0046*min(33.,max(0.,l.y-up)/max(.03,lamp.toLight.y))*(2.*frac(.618034*(i*looks+k)+.5)-1.+2.*(airTurn-.5)/looks);
            shade+=cloudShade(float3(eye.x+d.x*s,up+edge,eye.y+d.z*s),lerp(1.,skylight[17].w,1.-smoothstep(l.x,l.y,up)))/looks;
        }
        float under=1.-smoothstep(l.x,l.y,skyHeight(h,d.y,.5*(a+b)));
        skyShade=shade-less; skyPass=lerp(1.,skylight[16].w,under)-less; skyGrey=lerp(skylight[17].rgb,grey,under);
        airOnward(h,d,p,a,b,air,open);
    }
    air*=skyBand(h,d); // As in the sky behind, and the taste for what lies in front.
    return less>0. ? air : air*skyVeil(open.g);
}
// The sky is drawn without the shade of clouds. This is the change by the clouds along a ray, exposed: negative in a
// shaft of shade. It applies to gaps between clouds, not in front of land, whose air already includes the shade.
float3 cloudShafts(float h,float2 eye,float3 d,float end) {
    if(end<=0. || skyGround(h,d.y)>0.) return 0;
    end=max(end,min(24./max(.16,d.y),150.)); // Clouds light the air high above them too.
    float3 open=1., c=airUnder(h,eye,d,end,1.,open);
    return sky.clock.w*float3(dot(sky.colour[0].rgb,c),dot(sky.colour[1].rgb,c),dot(sky.colour[2].rgb,c));
}
// Bit mask of the storms whose squares are within `aside` kilometres of a ray.
uint stormsNear(float2 eye,float3 d,float end,float aside) {
    uint near=0u;
    [loop] for(int i=0;i<4;++i) {
        if(cloud.storms[2*i].z<=0.) continue;
        float3 place=cloudStormPlace(i); float2 to=place.xy-eye-cloudAnchor().xz;
        if(length(to-d.xz*clamp(dot(to,d.xz)/max(1e-6,dot(d.xz,d.xz)),0.,end))<.71*place.z+aside) near|=1u<<uint(i);
    }
    return near;
}
// The same for their anvils. `way`: where along the ray they hang.
uint anvilsNear(float2 eye,float3 d,float2 way,float aside) {
    uint near=0u;
    [branch] if(way.y>way.x) {
        [loop] for(int i=0;i<4;++i) {
            if(cloud.storms[2*i].z<=0. || cloud.storms[2*i].w<=.25) continue;
            float3 place=cloudAnvilPlace(i); float2 to=place.xy-eye-cloudAnchor().xz;
            if(length(to-d.xz*clamp(dot(to,d.xz)/max(1e-6,dot(d.xz,d.xz)),way.x,way.y))<1.42*place.z+aside) near|=1u<<uint(i);
        }
    }
    return near;
}
#ifdef MARCH
// The rays of a group form one narrow beam. Each thread first tests one section of it against the maps, so rays skip
// sections that are empty for the whole beam, and a beam without any cloud ends at once.
static const int BEAM_PARTS=64;
groupshared float4 beamWays[4]; groupshared float2 beamIces[4]; // Spans of the rays at its corners.
groupshared Atomic<uint> beamClear[2]; // A bit for each section without cloud.
static float2 beamSpan=0; static uint2 beamOpen=0u; // For the ray of this thread: what the beam covers, sections it has to look at.
float beamStart(float i) { return lerp(beamSpan.x,beamSpan.y,i*i/(BEAM_PARTS*BEAM_PARTS)); }
float2 spanBoth(float2 a,float2 b) { return a.y<=a.x ? b : b.y<=b.x ? a : float2(min(a.x,b.x),max(a.y,b.y)); }
void beamLook(uint part,float h,float2 eye,float3 d,float wide) {
    float2 all=float2(0,-1), low=float2(0,-1), ice=float2(0,-1);
    [loop] for(int k=0;k<4;++k) { all=spanBoth(all,beamWays[k].xy); low=spanBoth(low,beamWays[k].zw); ice=spanBoth(ice,beamIces[k]); }
    if(all.y<=all.x) return;
    beamSpan=all;
    float a=beamStart(part), b=beamStart(part+1.), s=.5*(a+b);
    // Rays between the corners can enter a layer slightly earlier.
    CloudWay way; way.low=low.y>low.x ? low*float2(.98,1.02) : low; way.ice=ice.y>ice.x ? ice*float2(.98,1.02) : ice;
    cloudStorms=cloud.reach.w>0. ? stormsNear(eye,d,all.y,1.+wide*all.y) : 0u;
    cloudIces=anvilsNear(eye,d,way.ice,1.+wide*all.y); if(cloudIces==0u) way.ice=float2(0,-1);
    float3 air=cloudOn(h,eye,d,s)+cloudAnchor(); float thick=-1e3;
    [branch] if(s>=way.ice.x && s<way.ice.y) thick=cloudAnvilAt(air.xz);
    float reach=cloudNearby(air,s,way,thick,true).reach;
    // The reach looks ahead only. A section also begins behind its middle, and a layer may end there.
    if(s>=way.low.y) reach=min(reach,s-way.low.y);
    if(way.ice.y>way.ice.x && s>=way.ice.y) reach=min(reach,s-way.ice.y);
    if(reach>length(float2(.5*(b-a),wide*b))+.02) beamClear[part>>5u].or(1u<<(part&31u));
}
// The first place from t on that is not surely empty.
float beamNext(float t) {
    float u=(t-beamSpan.x)/(beamSpan.y-beamSpan.x);
    if(!(u>=0. && u<1.)) return t;
    uint i=uint(min(sqrt(u)*BEAM_PARTS,BEAM_PARTS-1.)), to=0u;
    uint rest=(i<32u ? beamOpen.x : beamOpen.y)>>(i&31u);
    if((rest&1u)!=0u) return t;
    if(rest!=0u) to=i+firstbitlow(rest);
    else if(i<32u && beamOpen.y!=0u) to=32u+firstbitlow(beamOpen.y);
    else return beamSpan.y;
    return max(t,beamStart(to));
}
#endif
// What the ray along d meets between span.x and span.y, for an eye at height h above the sea and at `eye` in kilometres.
// `foot`: width of what the ray stands for at one kilometre. `falls`: the rain along the ray.
CloudRay cloudTrace(float h,float2 eye,float3 d,float2 span,float foot,int steps,RainRay falls) {
    float range=lamp.march.z, c=dot(d,lamp.toLight.xyz);
    CloudLook look=cloudLook(c); float peak=cloudPeak(c);
    // SkyLook::silver. Applies to light that is scattered forward after one or two scattering events, at the rims.
    [branch] if(sky.cloudShade.w!=1.) { float rim=lerp(1.,sky.cloudShade.w,pow(look.along,16.)); look.once*=rim; look.twice*=rim; peak*=sky.cloudShade.w; }
    float2 l=cloudLevels();
    float left=1., t=span.x, first=1e4, weights=0., places=0., flash=0.;
    float3 light=0, behind=0, source=0; float since=0.; float3 front=0, rest=0; // Place, weight and fold of the first half kilometre of cloud, and of what is seen behind it.
    int live=int(lamp.march.w), used=0;
    CloudWay way; way.low=span; way.ice=float2(0,-1); cloudStorms=0u;
    [branch] if(cloud.reach.w>0.) {
        way.low=cloudSpan(h,d.y,cloud.reach.xz); way.ice=cloudSpan(h,d.y,cloud.reach.w-float2(CLOUD_ANVIL,0));
        cloudIces=anvilsNear(eye,d,way.ice,1.); if(cloudIces==0u) way.ice=float2(0,-1);
        cloudStorms=stormsNear(eye,d,span.y,1.); // A look toward the light may leave the ray by a kilometre.
    }
    // The threads of a group run in lockstep, so one loop with one sample of the clouds serves all states of a ray: a
    // step toward a cloud, its front, a step inside, or a step toward the light.
    const int OUTSIDE=0, FRONT=1, INSIDE=2, SUN=3;
    int state=OUTSIDE, k=0;
    float2 before=0, inner=0; // The last place outside and how far the surface was from it, and the first inside.
    float3 q=0; float s=0., w=0., gapAt=0., rawAt=0., deep=0., at=0., last=0., fine=0., middle=0., longer=0.;
    const float grows=live<4 ? 3. : 2.;
    float3 anchor=cloudAnchor(), sun=lamp.toLight.xyz;
    [loop] for(int i=0;i<500;++i) {
#ifdef MARCH
        if(state==OUTSIDE) { float next=beamNext(t); if(next>t) { t=next; before=float2(t,.0005); } }
#endif
        // Late steps grow, so that the number of samples covers the whole range.
        float ds=cloudStride(t), late=max(used-.6*steps,.3*(i-300)), width=max(foot*t,.012);
        float least=.7*(ds+(.003+.0037*t)*lamp.march.y*(exp2(max(0.,late)/(.1*steps))-1.));
        float3 p;
        if(state==SUN) {
            p=q+sun*(k<live ? at+.5*longer : max(.3,2.*at)); width=max(foot*s,max(.012,.5*longer));
        } else {
            if(t>=span.y || left<.01 || used>=steps) break;
            s=t;
            if(state==FRONT) { s=lerp(before.x,inner.x,clamp(before.y/(before.y-inner.y),.15,.85)); width=max(foot*s,.001); }
            else if(state==INSIDE) { ds=min(cloudStride(t)*(3.-2.*left),span.y-t); s=t+min(.5*ds,.025); width=max(foot*s,.001)/max(left,.2); }
            p=cloudOn(h,eye,d,s);
        }
        float3 air=p+anchor;
        bool icy=way.ice.y>way.ice.x && (state==SUN ? air.y>cloud.reach.w-CLOUD_ANVIL : s>=way.ice.x && s<way.ice.y); float ice=-1e3;
        [branch] if(icy) ice=cloudAnvilAt(air.xz);
        CloudNearby about=cloudNearby(air,s,way,ice,state==OUTSIDE); float gap=about.gap;
        if(state==OUTSIDE && about.reach>max(.5*ds,.05)) { before=float2(t,about.reach); t+=max(about.reach,least); continue; }
        if(state==SUN && k==live) {
            state=INSIDE;
            // Light diffuses over some 200 metres inside a cloud, so smaller shapes have soft shading and only a whole
            // cloud has a dark side. A sphere has the same response at all three distances.
            float slope=.45*fine+.35*middle+.2*clamp((gap-rawAt)/max(.3,2.*at),-1.,1.);
            // The wide texels of far clouds would mix the dark interior into a surface at grazing light. A visible
            // surface faces the eye, so the lookup moves out of the body: beside the direction of the light and toward
            // the eye.
            float3 aside=1.6*max(0.,cloudDepthsWidth(q)-.375)*(c*sun-d);
            // The mean over a texel would also darken a lit front, so the last section reaches half a texel farther
            // before the volume takes over.
            float reach=.5*cloudDepthsWidth(q);
            float4 beyond=cloudDepths(depths,q+sun*(at+reach)+aside), around=cloudDepths(depths,q);
            float own=deep+last*reach+beyond.x, all=max(own,around.y), rest=max(0.,around.y-around.x);
            float up=saturate((q.y-l.x)/(l.y-l.x));
            float tilt=clamp(((sky.ground.w+h)*sun.y+s*c)/(sky.ground.w+q.y),-1.,1.);
            float3 beam=lamp.power.rgb*skyBeam(through,smooth,q.y,tilt,lamp.toLight.w);
            float glow=cloudGlow(look,own,all,slope,abs(tilt),beyond.w);
            // Controls of render::SkyLook. Neutral values skip these branches and leave the result unchanged.
            [branch] if(any(sky.cloudColor.rgb!=1.)) beam*=sky.cloudColor.rgb;
            [branch] if(sky.cloudColor.w!=1.) glow*=pow(clamp(glow/cloudGlow(look,.5,all,1.,abs(tilt),beyond.w),1e-4,1.),sky.cloudColor.w-1.);
            source=CLOUD_AUREOLE*beam*glow;
            behind=beam*beyond.w;
            // Droplets do not absorb, so uniform light stays uniform. Light below a closed layer comes from deep inside
            // and is more than twice as bright overhead as near the horizon. Fitted to light traced through closed
            // layers.
            float4 sent=skylight[26]; float falls=lerp(max(.2,.55+.75*d.y),1.,around.z);
            source=max(source,sent.rgb*(around.z*falls));
            float3 even=lerp(skylightAt(8,up),skylightAt(0,up)*lerp(lerp(sent.w*falls,1.,around.z),1.,cloud.rain.w),around.z);
            // Under a low sun the horizon is far brighter on its side. That light is attenuated by what lies on both
            // sides and scatters forward.
            even+=around.z*skylightAt(18,up)*((rest-own)/(own+rest+11.8)+.5*c);
            [branch] if(any(sky.cloudShade.rgb!=1.)) even*=sky.cloudShade.rgb;
            source+=even;
            light+=w*source;
            continue;
        }
        CloudSeen here=cloudDetailed(air,gap,about.push,width);
        [branch] if(way.ice.y>way.ice.x) {
            if(state!=SUN && s<way.ice.x) here.gap=min(here.gap,max(.01,way.ice.x-s)); // No step across a thin end.
            else if(icy) cloudIce(air,width,ice,here);
        }
        if(state==OUTSIDE) {
            if(here.loss>.02) {
                inner=float2(t,min(here.gap,-.0005)); k=0;
                state=before.y>0. ? FRONT : INSIDE;
            } else {
                if(.8*here.gap<ds) ++used; // Counts only samples that limit the step.
                before=float2(t,here.gap); t+=max(least,.8*here.gap);
            }
        } else if(state==FRONT) {
            // Refines the front with full detail. Linear interpolation between the two places would cause bands.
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
            // Small contributions reuse the light of the previous step.
            if(s-first<.5) front+=w*float3(s,1,here.fold);
            else { // A gap starts another cloud. The mean of both would lie in the air between them.
                if(s*rest.y-rest.x>.5*rest.y) rest.xz=rest.y*float2(s,here.fold);
                rest+=w*float3(s,1,here.fold);
            }
            since+=w;
            if(since<.08 && weights>w) { light+=w*source; continue; }
            since=0.; q=p;
            gapAt=here.gap; rawAt=gap; deep=0.; at=0.; k=0;
            // The first section resolves a billow, and all together reach past a texel of the light volume.
            longer=max(max(.012,.35*foot*s),.08*cloudDepthsWidth(q));
            state=SUN;
        } else { // Sections toward the light, each longer than the last.
            last=here.loss*CLOUD_TURNED; deep+=last*longer; at+=longer;
            // The change of the distance to the surface toward the light gives the orientation of the surface.
            middle=clamp((here.gap-gapAt)/(at-.5*longer),-1.,1.);
            if(k<2) fine=middle;
            longer*=grows; ++k;
        }
    }
    // The response to a flash, for the front and for what lies behind it. Once each, after all rays are done.
    [branch] if(flashes() && weights>0.) {
        flash=front.y*cloudFlash(cloudOn(h,eye,d,front.x/front.y),front.z/front.y);
        if(rest.y>.02) flash+=rest.y*cloudFlash(cloudOn(h,eye,d,rest.x/rest.y),rest.z/rest.y);
    }
    CloudRay o;
    // A ray that ended early counts as opaque.
    o.left=left<.01 ? 0. : (left-.01)/.99;
    light+=behind*peak*o.left*(1.-o.left);
    // Rain is in front of the clouds for an eye below them, and behind them for an eye above.
    [branch] if(falls.left<1.) {
        float hidden=1.-falls.left, seen=falls.behind ? o.left : 1.;
        if(!falls.behind) { light*=falls.left; flash*=falls.left; weights*=falls.left; places*=falls.left; }
        light+=seen*falls.light; flash+=seen*falls.flash; weights+=seen*hidden; places+=seen*hidden*falls.place;
        first=min(first,falls.first); o.left*=falls.left;
    }
    o.first=first; o.flash=flash;
    o.place=weights>0. ? places/weights : span.y<=span.x ? range : min(span.x>0. ? span.x : .5*span.y,range); // From within a layer no way there is known.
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
// Near the horizon a ray reaches the clouds beyond the distance at which they are drawn. They continue there as a
// uniform grey layer, which covers the bright air behind them. `reach`: kilometres to where the ray comes to them. Only
// from below.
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

// Number of the frame of a ray, in the last component of tracePlaces. 0 stands for land in front of all clouds. A frame
// may skip rays: the last result stays, and only a ray of this frame counts as new.
float cloudStamp() { return 1.+float(uint(sky.clock.z)&63u); }
static const float RAY_NEAR=100.; // More than that for a ray that ended at a surface nearer than RAY_LAND.
// Exposure now over that of the frame with this stamp. Automatic exposure can change while rays are skipped.
float exposedSince(float stamp) { return lamp.exposed[min(3u,(uint(sky.clock.z)-uint(max(1.,stamp>=RAY_NEAR ? stamp-RAY_NEAR : stamp)-1.))&63u)]; }

#ifdef MARCH
#include "open-sky-cloud-rays.slang"
[[vk::binding(15,0)]] Texture2D<float> cover : register(t10);
float2 coverRead(int2 at) { uint v=uint(cover.Load(int3(at,0))); float2 far=exp2(float2(v&4095u,v>>12u)/136.5-10.); return select(far>5e5,float2(1e6),far); } // See coverPack.
[[vk::binding(20,0)]] Texture2D<uint2> lastRays : register(t14); // What the last frame kept, and where its clouds were.
[[vk::binding(21,0)]] Texture2D<float4> lastPlaces : register(t15);
// Groups of rays alternate where the history already holds the clouds. A group with any place that is new or was
// occluded is never skipped, unless lamp.block.z is below 0: that history is not displayed yet. A skipped ray keeps its
// stored values.
groupshared Atomic<uint> wanted; // Set when there is such a place.
bool turnNow(uint2 group) {
    uint turns=max(1u,uint(abs(lamp.block.z))), frame=uint(sky.clock.z);
    // The places under a ray are traced in turn. The order advances by one after each full cycle.
    uint2 under=max(1u,uint2(lamp.rebuilt.xy/lamp.trace.xy+.5));
    uint k=((group.x+group.y)&1u)+2u*(group.x&1u);
    return (frame+k+frame/(under.x*under.y))%turns==0u;
}
// Where the clouds of this ray were in the last picture, from 0 to 1, or less than 0 if they were not in it.
float2 rayBefore(uint2 id,float3 d) {
    if(lamp.rebuilt.w<=0. || sky.previousEye.w<=0.) return -1.;
    float3 v=(sky.eye.xyz-sky.previousEye.xyz)*.001-cloudDrift(0.)+d*lastPlaces.Load(int3(id,0)).x;
    float z=dot(v,sky.previousForward.xyz);
    float2 was=float2(dot(v,sky.previousRight.xyz)/dot(sky.previousRight.xyz,sky.previousRight.xyz),dot(v,sky.previousUp.xyz)/dot(sky.previousUp.xyz,sky.previousUp.xyz))/max(z,1e-6)*float2(.5,-.5)+.5;
    return z<=0. || any(was<=0.) || any(was>=1.) ? -1. : was;
}
// Whether the place that this ray goes through has an earlier ray, of land for a ray that ends there.
bool rayKept(uint2 id,float3 d,bool land) {
    float2 was=rayBefore(id,d);
    if(was.x<0.) return false;
    CloudKept k=cloudUnpack(lastRays.Load(int3(int2(was*lamp.rebuilt.xy),0))); return k.age>=.9 && (k.land>0.)==land;
}
// Kilometres along this ray that were clear in the last frame, also for the rays around it. Every fourth turn of a
// group marches the full range to find new clouds. 0 if unknown.
float rayClear(uint2 id,float3 d,uint2 group) {
    uint turns=max(1u,uint(abs(lamp.block.z)));
    if(((uint(sky.clock.z)/turns+group.x+2u*group.y)&3u)==0u) return 0.;
    float2 was=rayBefore(id,d);
    if(was.x<0.) return 0.;
    int2 middle=int2(was*lamp.trace.xy), end=int2(lamp.trace.xy)-1; float first=1e4;
    [loop] for(int k=0;k<9;++k) {
        float4 place=lastPlaces.Load(int3(clamp(middle+int2(k%3,k/3)-1,0,end),0));
        if(place.w<=0.) return 0.;
        first=min(first,abs(place.y));
    }
    if(first>=1e3) return 0.;
    float moves=length((sky.eye.xyz-sky.previousEye.xyz)*.001-cloudDrift(0.));
    return max(0.,.96*first-.1-2.*turns*moves);
}
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> traceOut : register(u0);
[[vk::binding(31,0)]] [format("rgba16f")] WTexture2D<float4> tracePlacesOut : register(u1);
// Sixteen adjacent rays share the search for the rain, each with three of the steps. Two bits for each.
groupshared uint falling[64];
RainPart rainClear(float h,uint2 corner,out float3 d,out float2 beside) {
    float2 step=sky.screen.xy/lamp.trace.xy, span=float2(1e4,-1);
    [loop] for(int k=0;k<4;++k) {
        float2 a=rainSpan(h,normalize(skyRay((float2(corner)+4.*float2(k&1,k>>1))*step)).y);
        if(a.y>a.x) span=float2(min(span.x,a.x),max(span.y,a.y));
    }
    d=normalize(skyRay((float2(corner)+2.)*step)); beside=normalize(skyRay((float2(corner)+float2(4,2))*step)).xz-d.xz;
    return rainAlong(span);
}
[numthreads(8,8,1)]
void csCloudMarch(uint3 id:SV_DispatchThreadID,uint3 group:SV_GroupID,uint member:SV_GroupIndex) {
    float2 step=sky.screen.xy/lamp.trace.xy, eye=float2(sky.eye.x,sky.eye.z)*.001; float h=max(.0005,sky.eye.w);
    if(member<4u) {
        float mu=normalize(skyRay((float2(group.xy*8u)+8.*float2(member&1u,member>>1u))*step)).y;
        float2 all=cloudSpan(h,mu), low=all, ice=float2(0,-1); all.y=min(all.y,lamp.march.z);
        if(cloud.reach.w>0.) { low=cloudSpan(h,mu,cloud.reach.xz); ice=cloudSpan(h,mu,cloud.reach.w-float2(CLOUD_ANVIL,0)); }
        beamWays[member]=float4(all,low); beamIces[member]=ice; if(member<2u) beamClear[member].store(0u);
    }
    if(member==63u) wanted.store(0u);
    float2 pixel=(float2(id.xy)+lamp.trace.zw)*step;
    float3 ray=skyRay(pixel); float stretch=length(ray); float3 d=ray/stretch;
    float2 span=cloudSpan(h,d.y); float reach=span.y>span.x ? span.x : 0.; span.y=min(span.y,lamp.march.z);
    // Surfaces in front of every cloud hide them. Nothing else shortens a ray, because the history would keep the
    // outline of a hill.
    float far=0.;
    [loop] for(int i=0;i<9;++i) far=max(far,coverRead(clamp(int2(id.xy)+int2(i%3,i/3)-1,0,int2(lamp.trace.xy)-1)).x);
    // Rain may hang before land with clouds behind it, and one ray cannot separate them later, so it ends at the land.
    // Near the eye, where rain begins, it ends too, which keeps that rain and the clouds behind it apart.
    float land=1e6; bool near=false;
    [branch] if(rainFalls()) {
        land=coverRead(int2(id.xy)).y*stretch; near=far*stretch<RAY_LAND;
        if(near) land=far*stretch; else if(land<RAY_LAND || land>1e5) land=1e6;
    }
    GroupMemoryBarrierWithGroupSync();
    bool turn=turnNow(group.xy) || flashes();
    if(!turn && lamp.block.z>0. && all(float2(id.xy)<lamp.trace.xy) && (far*stretch>=span.x || rainFalls()) && !near && !rayKept(id.xy,d,land<1e5)) wanted.or(1u);
    GroupMemoryBarrierWithGroupSync();
    turn=turn || wanted.load()!=0u;
    if(turn) {
        float3 d=normalize(skyRay((float2(group.xy*8u)+4.)*step)); float wide=0.;
        [loop] for(int k=0;k<4;++k) wide=max(wide,length(normalize(skyRay((float2(group.xy*8u)+8.*float2(k&1,k>>1))*step))-d));
        beamLook(member,h,eye,d,wide);
    }
    RainPart wet=rainNowhere();
    [branch] if(turn && rainFalls()) {
        float3 all; float2 beside; wet=rainClear(h,id.xy&~3u,all,beside);
        uint looks=0u; if(wet.span.y>wet.span.x) [loop] for(uint k=0u;k<3u;++k) looks|=rainLook(h,eye,all,beside,wet,int(16u*k+(id.x&3u)+4u*(id.y&3u)))<<(2u*k);
        falling[member]=looks;
    }
    GroupMemoryBarrierWithGroupSync();
    beamOpen=~uint2(beamClear[0].load(),beamClear[1].load());
    if(!turn || any(float2(id.xy)>=lamp.trace.xy)) return;
    [branch] if(rainFalls()) { // It hangs in front of land too, and ends there.
        float2 own=rainSpan(h,d.y); uint2 nearer=0u, farther=0u;
        [loop] for(uint k=0u;k<16u;++k) {
            uint v=falling[(member&36u)+(k&3u)+8u*(k>>2u)];
            nearer|=uint2(v&1u|(v>>2u&1u)<<16u,v>>4u&1u)<<k; farther|=uint2(v>>1u&1u|(v>>3u&1u)<<16u,v>>5u&1u)<<k;
        }
        rainFound(wet,nearer,farther);
        wet.span=float2(max(own.x,wet.span.x),min(min(own.y,wet.span.y),min(far*stretch,land)));
    }
    bool closes=reach>.8*lamp.march.z && min(far*stretch,land)>lamp.march.z;
    if((span.y<=span.x || min(far*stretch,land)<span.x) && wet.span.y<=wet.span.x && !closes) {
        traceOut.Store(id.xy,float4(0,0,0,1));
        // The last lane says that nothing is known here, or when a ray found no cloud. The second is below 0 for one that
        // ended at land.
        tracePlacesOut.Store(id.xy,land<1e5 ? float4(land,-land,0,cloudStamp()+(near ? RAY_NEAR : 0.)) : float4(lamp.march.z,1e4,0,span.y>span.x ? 0. : cloudStamp()));
        return;
    }
    // Width of a rebuilt pixel at one kilometre.
    float foot=length(sky.up.xyz)*2.*sky.screen.w*lamp.rebuilt.z;
    RainRay falls=rainNone();
    [branch] if(wet.span.y>wet.span.x) falls=rainTrace(h,eye,d,wet,foot,min(far*stretch,land));
    // Nothing is seen of a cloud behind land or behind dense rain.
    span=min(far*stretch,land)<span.x || (falls.left<=0. && !falls.behind) ? float2(0,-1) : float2(span.x,min(span.y,land));
    if(span.y>span.x) span.x=min(span.y,max(span.x,rayClear(id.xy,d,group.xy)));
    uint mixed=id.x*1664525u+id.y*22695477u+1013904223u; mixed=(mixed^mixed>>15u)*2246822519u; airTurn=float((mixed^mixed>>13u)>>8u)/16777216.;
    CloudRay o=cloudTrace(h,eye,d,span,foot,int(lamp.march.x),falls);
    if(closes) cloudsBeyond(o,h,eye,d,reach);
    traceOut.Store(id.xy,float4(o.light,o.left));
    if(land<1e5) { o.place=min(o.place,land); o.first=-clamp(o.first,.001,land); }
    tracePlacesOut.Store(id.xy,float4(o.place,o.first,min(o.flash,6e4),cloudStamp()+(near ? RAY_NEAR : 0.)));
}
#endif

#ifdef SHAFTS
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> shaftsOut : register(u0);
// One value for two traced rays along each axis. All of its content is smooth.
[numthreads(8,8,1)]
void csCloudShafts(uint3 id:SV_DispatchThreadID) {
    float2 size=ceil(.5*lamp.trace.xy);
    if(any(float2(id.xy)>=size)) return;
    float3 d=normalize(skyRay((id.xy+.5)/size*sky.screen.xy)); float h=max(.0005,sky.eye.w);
    if(skyGround(h,d.y)>0.) { float4 land=landUnder(); shaftsOut.Store(id.xy,float4(min(land.rgb,60000.),land.a-1.)); return; }
    shaftsOut.Store(id.xy,float4(clamp(cloudShafts(h,float2(sky.eye.x,sky.eye.z)*.001,d,min(cloudSpan(h,d.y).y,lamp.march.z)),-60000.,60000.),0));
}
#endif

#ifdef WHOLE
[[vk::binding(19,0)]] Texture2D<float4> behind : register(t13); // High clouds in the rows in work: light, and what they hide.
[[vk::binding(23,0)]] Texture2D<float4> before : register(t16); // The same rows of the outgoing weather during a change.
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> wholeOut : register(u0);
// lamp.trace.xy: size of the map, see skyUnfold. z: share of `before`. lamp.part.x: first row in work.
void wholeStore(uint2 at,float4 v) {
    [branch] if(lamp.trace.z>0.) {
        float4 last=before.Load(int3(at,0)); float open=skyBehind();
        v=lerp(last,v,evenShare(last.g+last.a*open,v.g+v.a*open,1.-lamp.trace.z));
    }
    wholeOut.Store(at,float4(min(v.rgb,60000.),v.a));
}
[numthreads(8,8,1)]
void csCloudWhole(uint3 id:SV_DispatchThreadID) {
    uint2 at=uint2(id.x,id.y+uint(lamp.part.x));
    if(any(float2(at)>=lamp.trace.xy)) return;
    // A third of a texel of the smaller map. The width of a whole one removes thin parts and a seventh of the light of
    // broken clouds in mirrors.
    float3 d=skyUnfold((at+.5)/lamp.trace.xy); float h=max(.0005,sky.eye.w), foot=.0046;
    float2 span=cloudSpan(h,d.y), eye=float2(sky.eye.x,sky.eye.z)*.001; float reach=span.y>span.x ? span.x : 0.; span.y=min(span.y,lamp.march.z);
    float4 high=behind.Load(int3(id.xy,0));
    if(skyGround(h,d.y)>0.) { float4 land=landUnder(); high.rgb+=land.rgb*(1.-high.a); high.a=1.-(1.-high.a)*land.a; }
    RainRay falls=rainNone();
    [branch] if(rainFalls()) {
        RainPart wet=rainAlong(rainSpan(h,d.y));
        [branch] if(wet.span.y>wet.span.x) {
            uint2 nearer=0u, farther=0u;
            [loop] for(int k=0;k<RAIN_STEPS;++k) {
                uint v=rainLook(h,eye,d,.5*foot*float2(-d.z,d.x),wet,k), bit=1u<<uint(k&31);
                if((v&1u)!=0u) { if(k<32) nearer.x|=bit; else nearer.y|=bit; }
                if((v&2u)!=0u) { if(k<32) farther.x|=bit; else farther.y|=bit; }
            }
            rainFound(wet,nearer,farther); falls=rainTrace(h,eye,d,wet,foot,1e9);
        }
    }
    if(span.y<=span.x && falls.left>=1. && reach<=.8*lamp.march.z) { wholeStore(at,float4(high.rgb,1.-high.a)); return; }
    CloudRay o=cloudTrace(h,eye,d,span,foot,int(lamp.march.x),falls);
    cloudsBeyond(o,h,eye,d,reach);
    if(o.left>0.) o.light+=o.left*cloudShafts(h,eye,d,span.y);
    wholeStore(at,float4(o.light+o.left*high.rgb,o.left*(1.-high.a)));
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
    float4 mean=0, second=0; float known=0., place=0., opaque=0., first=1e4, flash=0., dense=0., smoothed=0., open=1e4;
    [loop] for(int k=0;k<9;++k) {
        int3 p=int3(clamp(int2(id.xy)+int2(k%3,k/3)-1,0,end),0);
        float4 c=trace.Load(p), q=tracePlaces.Load(p);
        if(q.w<=0.) continue;
        c.rgb*=exposedSince(q.w);
        mean+=c; second+=c*c; known+=1.;
        // The light of a flash has no history. The weights fall toward the sides, which avoids steps at the edge of a
        // dark cloud.
        float side=float((k%3==1 ? 2 : 1)*(k/3==1 ? 2 : 1)); flash+=side*q.z; smoothed+=side;
        // Beside the outline of a near object, one ray may see kilometres of bright rain and the next one metres. Both
        // have about as much light in each kilometre, so that ratio is averaged. Even rain has its middle halfway.
        dense+=side*q.z*(1.-.5*c.a)/max(.002,q.x-abs(q.y));
        float o=1.-c.a; place+=o*q.x; opaque+=o; first=min(first,abs(q.y)); open=min(open,q.x);
    }
    if(known<=0.) { cloudPlacesOut.Store(id.xy,float4(1e3,1e4,0,0)); aroundOut.Store(id.xy,0u); return; } // Behind land.
    mean/=known; second=sqrt(max(0.,second/known-mean*mean));
    cloudPlacesOut.Store(id.xy,float4(opaque>.001 ? place/opaque : open,first,flash/smoothed,clamp(dense/smoothed,1e-4,6e4)));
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
    if(place.w<=0.) { raysOut.Store(id.xy,uint2(0,2047u)); return; } // Behind land. Nothing here is ever shown.
    // Whether a ray of this frame goes through this place.
    float2 beside=(float2(middle)-at)*lamp.rebuilt.xy/lamp.trace.xy;
    float4 there=tracePlaces.Load(nearest);
    // A near surface moves quickly on the screen, and a ray that ended there holds no sky. Its value is displayed and
    // not kept.
    if(there.w>=RAY_NEAR) { CloudKept k; k.seen=trace.Load(nearest); k.seen.rgb*=exposedSince(there.w); k.spot=0; k.age=.05; k.land=1.; raysOut.Store(id.xy,cloudPack(k,.5)); return; }
    bool hit=all(abs(beside)<=.5) && there.w==cloudStamp(); float land=there.y<0. ? 1. : 0.;
    // The same piece of air in the last picture.
    float3 ray=skyRay(uv*sky.screen.xy); ray/=length(ray);
    float3 moved=(sky.eye.xyz-sky.previousEye.xyz)*.001-cloudDrift(0.), v=moved+ray*place.x;
    float z=dot(v,sky.previousForward.xyz);
    float2 ndc=float2(dot(v,sky.previousRight.xyz)/dot(sky.previousRight.xyz,sky.previousRight.xyz),dot(v,sky.previousUp.xyz)/dot(sky.previousUp.xyz,sky.previousUp.xyz))/max(z,1e-6);
    float2 was=ndc*float2(.5,-.5)+.5;
    CloudKept kept; kept.seen=0; kept.spot=0; kept.age=0.; kept.land=0.;
    // Nothing is kept where no ray goes, because rain that has ended would stay in front of the land.
    if(there.w>0. && lamp.rebuilt.w>0. && sky.previousEye.w>0. && z>0. && all(was>0.) && all(was<1.)) {
        // The ray nearest to this place is kept, and only its offset moves. Usually it belongs to the same texel,
        // otherwise to the neighbour across the nearest border.
        float2 to=was*lamp.rebuilt.xy; int2 base=int2(floor(to)), edge=int2(lamp.rebuilt.xy)-1, beyond=select(to-float2(base)>.5,int2(1),int2(-1));
        float best=1e9;
        [loop] for(int j=0;j<4 && best>.2;++j) {
            int2 n=clamp(base+beyond*int2(j&1,j>>1),0,edge); CloudKept c=cloudUnpack(lastRays.Load(int3(n,0)));
            c.spot+=float2(n)+.5-to; float far=dot(c.spot*pixels,c.spot*pixels)+(c.age<.5 ? 1. : 0.);
            if(c.age>(c.land>0. ? .1 : 0.) && far<best) { best=far; kept=c; }
        }
        kept.spot=clamp(kept.spot,-1.5,1.5); kept.seen.rgb*=lamp.exposed.y;
        uint4 near=around.Load(nearest); float4 mean=f16tof32(near&65535u), room=f16tof32(near>>16u);
        [branch] if(lamp.power.w>0.) { // Interpolated between the rays, which hides their footprint.
            float weight=0.; int2 low=int2(floor(at)); mean=room=0;
            [loop] for(int k=0;k<4;++k) {
                int2 n=low+int2(k&1,k>>1); int3 p=int3(clamp(n,0,end),0); float2 far=1.-abs(at-float2(n));
                float w=(far.x*far.y+1e-4)*step(1e-6,cloudPlaces.Load(p).w); uint4 a=around.Load(p);
                mean+=w*f16tof32(a&65535u); room+=w*f16tof32(a>>16u); weight+=w;
            }
            weight=max(weight,1e-9); mean/=weight; room/=weight;
        }
        // Parallax between places along the ray, in pixels. Without it the history is more accurate than the few rays
        // of one frame, which miss thin clouds.
        float apart=length(moved-ray*dot(moved,ray))/max(place.x,.05)/(length(sky.up.xyz)*2.*sky.screen.w);
        // While the light changes, earlier rays are less reliable than the current neighbourhood. Their places stay
        // valid, or rayKept would send new rays through every edge in each frame.
        float moves=saturate(4.*apart/max(1.,pixels.x)-1.), doubt=max(moves,lamp.power.w);
        [branch] if(doubt>0. && kept.age>0.) {
            // All four channels move together on the line to the mean. Separately, the cover could change without the
            // light.
            float4 off=kept.seen-mean, most=max(lerp(1.25,.75,lamp.power.w)*room,.02*max(mean,.5))/max(abs(off),1e-5);
            float4 inside=lerp(kept.seen,mean+off*saturate(min(min(most.x,most.y),min(most.z,most.w))),doubt);
            kept.age=max(kept.age*(1.-.75*saturate(4.*abs(inside.a-kept.seen.a))),lamp.power.w>0. ? (1.-moves)*min(kept.age,1.) : 0.); kept.seen=inside;
        }
        // Residual transmittance would show the moon through a closed deck.
        if(kept.seen.a<.05) kept.seen.a=min(kept.seen.a,mean.a+2.*room.a);
    }
    if(hit) {
        // Rays through the same spot are averaged as long as they agree. One through another replaces what was there.
        float4 now=trace.Load(nearest); float2 off=(kept.spot-beside)*pixels; bool same=kept.age>.9 && dot(off,off)<.02 && kept.land==land;
        float differs=max(4.*abs(now.a-kept.seen.a),2.*abs(now.g-kept.seen.g)/max(max(now.g,kept.seen.g),1e-5));
        float share=same ? max(1./(kept.age+1.),saturate(differs)) : 1.;
        kept.seen=lerp(kept.seen,now,share); kept.spot=lerp(kept.spot,beside,share); kept.age=same ? min(kept.age+1.,max(1.,lamp.rebuilt.w)) : 1.; kept.land=land;
    } else if(kept.age<.15) {
        // A new place without a ray of its own starts with the interpolated rays of this frame. Rays of the next frames
        // blend in by their distance, so it sharpens over several frames. `had`: accumulated weight of the rays so far,
        // in three steps that match the ages of the packed form.
        float had=kept.age<=0. ? 0. : kept.age<.05 ? .02 : kept.age<.1 ? .1 : .5, weight=had; int2 base=int2(floor(at)); kept.seen*=had;
        [loop] for(int k=0;k<4;++k) {
            int2 n=base+int2(k&1,k>>1); int3 p=int3(clamp(n,0,end),0); float2 far=abs(at-float2(n)), side=1.-far; float4 q=tracePlaces.Load(p);
            float w=((had>0. ? exp(-24.*dot(far,far)) : side.x*side.y)+1e-4)*step(1e-6,q.w)*((q.y<0.)==(land>0.) ? 1. : 1e-3);
            float4 c=trace.Load(p); c.rgb*=exposedSince(q.w); kept.seen+=w*c; weight+=w;
        }
        kept.seen=weight>0. ? kept.seen/weight : f16tof32(around.Load(nearest)&65535u);
        kept.age=had<=0. || weight<.045 ? .0323 : weight<.22 ? .0726 : .129; kept.spot=0.; kept.land=land;
    }
    raysOut.Store(id.xy,cloudPack(kept,frac(52.9829189*frac(dot(float2(id.xy)+5.588238*float(uint(sky.clock.z)&63u),float2(.06711056,.00583715))))));
}
#endif
