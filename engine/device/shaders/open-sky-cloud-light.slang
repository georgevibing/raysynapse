// How the sun, the moon, the sky and the ground light a cloud, and the volumes that make it cheap.
//   SKYLIGHT  csCloudSky     light from above and from below at eight heights
//   DEPTHS    csCloudDepths  a block of the light volume: how deep a place lies in cloud toward the light and the sky
//   SHADOW    csCloudShadow  what the clouds leave of the light, for the ground and the haze
//   CLOUD_SHADE              cloudShade(), for passes that read it
// Lengths are kilometres. Optical depths have no unit. See docs/open-sky.md.
#ifndef OPEN_SKY_CLOUD_LIGHT
#define OPEN_SKY_CLOUD_LIGHT
#include "open-sky.slang"
#include "open-sky-cloud-shape.slang"
#if defined(SKYLIGHT) || defined(MARCH) || defined(WHOLE) || defined(SHAFTS)
// The passes that light clouds read the tables of the clear air.
[[vk::binding(12,0)]] Texture2D<float4> through : register(t7);
[[vk::binding(13,0)]] Texture2D<float4> again : register(t8);
#define SKY_AIR_BOUND
#include "open-sky-air.slang"
#endif

// Mirrors gpu::detail::CloudLamp in engine/device/open-sky.hpp.
struct CloudLamp {
    float4 toLight;   // Unit, toward the sun, or toward the moon while it gives more light. w: radius of its disc.
    float4 power;     // Its illuminance above the air.
    Rows<3> place;    // Light volume, one level each. xy: add to the air frame for the texels of the level. z: its width.
    float4 block;     // First texel x and y of the block of columns in work, then nothing, then its level.
    float4 shadow;    // Map of cloud shadow. xy: add to the air frame for its texels. z: its width. w: height of its plane.
    float4 part;      // First row of the map in work, texels across, x and z of the camera in the air frame.
    float4 march;     // Longest step count, factor on the length of a step, range in kilometres, live steps to the light.
    float4 trace;     // Traced pixels across and down, place of the sample in its pixel.
    float4 rebuilt;   // Rebuilt pixels across and down, pixels of the view that one is wide, rays that history holds or 0 for none.
    float4 depth;     // Turns the depth buffer into metres along the axis, as volume-draw.slang.
    Rows<6> flash;    // Stretches of lightning, kilometres. Mirrors gpu::detail::FlashPlaces. All w are 0 without any.
};
[[vk::binding(10,0)]] ConstantBuffer<CloudLamp> lamp : register(b2);

static const int DEPTHS_WIDE=128, DEPTHS_HIGH=32, DEPTHS_LEVELS=3, DEPTHS_BLOCK=32;
static const float OWN_WINDOW=1.6; // Cloud farther than this along the light shades as another cloud does.

// Half of what droplets scatter goes on within two degrees, as if nothing had happened. So only the other half counts
// as loss, for the light on its way in and for the picture behind on its way out. All depths here leave it out.
static const float CLOUD_TURNED=.498;
// The narrow half, seen around the light through thin cloud. c is 1 looking at the light. Per steradian.
float cloudPeak(float c) {
    const float g=.98;
    float k=1.+g*g-2.*g*c;
    return (1.-g*g)/(4.*SKY_PI*k*sqrt(k));
}
// What a view direction fixes: the other half for droplets 20 micrometres wide, after Jendersie and d'Eon, "An
// approximate Mie scattering function for fog and cloud rendering", 2023, then the wider one after a second and a third turn.
struct CloudLook { float once, twice, along; };
CloudLook cloudLook(float c) {
    const float g=.5938, a=27.1, q=.476;
    float k=1.+g*g-2.*g*c, m=1.+q*q-2.*q*c;
    CloudLook o;
    o.once=(1.-g*g)/(4.*SKY_PI*k*sqrt(k))*(1.+a*c*c)/(1.+a*(1.+2.*g*g)/3.);
    o.twice=(1.-q*q)/(4.*SKY_PI*m*sqrt(m));
    o.along=.5+.5*c;
    return o;
}
static const float CLOUD_AUREOLE=1.05; // The bright sky close around the sun enters a cloud as its beam does.
// Light that a place in a cloud sends toward the eye, for a unit of illuminance. `deep`: depth toward the light,
// `all`: through the whole cloud on the same line, `slope`: how far the surface near by turns to the light, 1 for
// straight on and below zero for the far side, `rise`: sine of the height of the light. The first part has turned once to
// three times. The second one has turned many times and has nearly lost where it came from: it fades slowly inside and is
// brighter around the light. Fitted to paths of light traced at 19000 places in heaps and sheets of every kind.
// `share`: what other clouds leave of the beam. Light that has turned many times finds a way around them.
float cloudGlow(CloudLook look,float deep,float all,float slope,float rise,float share) {
    all=max(all,deep);
    float near=exp(-deep)*look.once+1.06*deep*exp(-.733*deep)*look.twice;
    float many=.945/(4.*SKY_PI)*all/(all+3.76)*exp(.375*slope-.0859*deep)*(1.+1.08*look.along*look.along)*pow(max(rise,.04),.204);
    // A thick cloud sends back nearly all of what falls on its lit side, as a white wall does.
    float body=all/(all+104.), wall=.214*body*body*(max(0.,slope)+.66)*exp(-.014*deep);
    return near*share+many*pow(max(share,1e-6),.2)+wall*sqrt(share);
}
// Share of the light from above in what reaches a place from above and from below.
float cloudOpen(float up,float down) { return (down+5.9)/(up+down+11.8); }

#if defined(MARCH) || defined(WHOLE) || defined(SHAFTS)
#include "open-sky-flash.slang"
bool flashes() { return lamp.flash[0].w+lamp.flash[4].w>0.; }
// What a place on a cloud sends toward the eye of the light of a flash of one unit. fold: as CloudHere. What lies between
// the place and the channel holds it back, so folds and layers in front stay dark, and thin places glow.
float cloudFlash(float3 q,float fold) {
    FlashFall f=flashFall(q,lamp.flash,.02);
    const int steps=6; float far=min(f.away,4.), deep=0.;
    [loop] for(int i=0;i<steps;++i) {
        float a=float(i)/steps, b=float(i+1)/steps; a*=a*far; b*=b*far;
        deep+=cloudCoarse(q+f.to*(.5*(a+b)))*(b-a);
    }
    // Light that has turned very often gets through by one over the depth. Yet nothing is lost in a cloud: what does not
    // come out here comes out where less lies in between. So the depth counts beside that of ordinary cloud.
    float turned=min(1.3,(1.+5.*f.away)/(1.+.11*deep)), within=saturate(.05*deep);
    return f.light*turned*lerp(1.,lerp(.95,.35,fold),within)*exp(-f.away/8.)*(.5/SKY_PI)*lamp.flash[3].w;
}
#endif

// The light volume: x own depth toward the light, y own depth away from it, z cloudOpen, w what other clouds leave.
float3 depthsPlace(float3 air,int level,out float edge) {
    float wide=lamp.place[level].z;
    float2 off=abs(air.xz-lamp.part.zw)/wide;
    edge=saturate((.485-max(off.x,off.y))*12.);
    float2 l=cloudLevels();
    float k=clamp((air.y-l.x)/(l.y-l.x)*DEPTHS_HIGH,.5,DEPTHS_HIGH-.5);
    return float3((air.xz+lamp.place[level].xy)/wide,(k+level*DEPTHS_HIGH)/(DEPTHS_HIGH*DEPTHS_LEVELS));
}
float4 cloudDepths(Texture3D<float4> depths,float3 p) {
    float3 q=p+cloudAnchor();
    float4 sum=0; float left=1.;
    [loop] for(int k=0;k<DEPTHS_LEVELS;++k) {
        float edge; float3 at=depthsPlace(q,k,edge);
        if(k==DEPTHS_LEVELS-1) edge=1.;
        if(edge>0.) sum+=left*edge*depths.SampleLevel(wrap,at,0);
        left*=1.-edge;
        if(left<=0.) break;
    }
    return sum;
}

// What the clouds leave of the light at a place, from the map of csCloudShadow. It looks along the light onto the level
// lamp.shadow.w. Its width is a whole number of CLOUD_UNITs, the texels along a side a power of two. A texel: height in kilometres where the shadow begins, mean extinction from there on, optical depth of
// all, share of the light that is left below.
#if defined(SKYLIGHT) || defined(SHADOW) || defined(MARCH) || defined(WHOLE) || defined(SHAFTS) || defined(CLOUD_SHADE)
#ifndef FOG_PASS
#define FOG_PASS 1
#endif
#include "fog.slang"
#endif
#if defined(SKYLIGHT) || defined(MARCH) || defined(WHOLE) || defined(SHAFTS) || defined(CLOUD_SHADE)
[[vk::binding(16,0)]] StructuredBuffer<uint2> cloudShadow : register(t11);
float cloudShade(float3 p,float outside) { // `outside`: what to say beyond the map, the mean of csCloudSky.
    float3 way=lamp.toLight.xyz/max(.03,lamp.toLight.y);
    float2 q=p.xz+way.xz*(lamp.shadow.w-p.y), off=abs(q+cloudAnchor().xz-lamp.part.zw)/lamp.shadow.z;
    float edge=saturate(12.*(.485-max(off.x,off.y)));
    if(edge<=0.) return outside;
    // The texels stay in the air, and what leaves the map on one side comes in on the other.
    int n=int(lamp.part.y);
    float2 at=(q+cloudAnchor().xz+lamp.shadow.xy)/lamp.shadow.z*n-.5, low=floor(at), f=at-low;
    int2 a=int2(low)&(n-1), b=(a+1)&(n-1);
    uint2 v00=cloudShadow[CLOUD_HEADER+a.x+n*a.y], v10=cloudShadow[CLOUD_HEADER+b.x+n*a.y], v01=cloudShadow[CLOUD_HEADER+a.x+n*b.y], v11=cloudShadow[CLOUD_HEADER+b.x+n*b.y];
    float4 s=lerp(lerp(shadeLow(v00),shadeLow(v10),f.x),lerp(shadeLow(v01),shadeLow(v11),f.x),f.y);
    float thin=lerp(lerp(shadeHigh(v00),shadeHigh(v10),f.x),lerp(shadeHigh(v01),shadeHigh(v11),f.x),f.y);
    float inside=p.y<s.x ? exp(-min(s.z,s.y*(s.x-p.y)*length(way))) : 1.;
    return lerp(outside,thin*max(s.w,inside),edge);
}
#endif

// Width of the texels of the light volume at a place. What is finer has to be looked up in the clouds.
float cloudDepthsWidth(float3 p) {
    float2 off=abs(p.xz+cloudAnchor().xz-lamp.part.zw); float far=max(off.x,off.y);
    int k=far<.45*lamp.place[0].z ? 0 : far<.45*lamp.place[1].z ? 1 : 2;
    return lamp.place[k].z/DEPTHS_WIDE;
}

#if defined(SKYLIGHT) || defined(WHOLE) || defined(SHAFTS)
// What falls on level land at the sea without clouds: straight from sun and moon, and from the air.
float3 landBeam() {
    return sky.sunLight.rgb*skyBeam(through,smooth,0.,sky.sun.y,sky.sun.w)*max(0.,sky.sun.y)+sky.moonLight.rgb*skyBeam(through,smooth,0.,sky.moon.y,sky.moon.w)*max(0.,sky.moon.y);
}
float3 landSky() { return sky.sunLight.rgb*againGround(sky.sun.y)+sky.moonLight.rgb*againGround(sky.moon.y); }
#endif

#ifdef SKYLIGHT
static const float CLOUDS_WHITE=.2; // Share of what clouds stop that lights the clear air above and beside them.
[[vk::binding(30,0)]] RWStructuredBuffer<float4> skylightOut : register(u0);
// For each of eight heights the light from above, then for each the light from below, under and between the clouds that
// are there now. Then two values for what lies under and above them. Under: light that falls out of clouds, over pi, and
// the share of the clear sky that is seen past them. Above: skyGrey, and the mean share of the beam that they leave. Then
// for the eight heights how much more of the light from above comes from the side of sun or moon than from the other one, and
// one value for the base of closed layers.
// All light is radiance at the three wavelengths.
// One group does it all. Each of 64 threads takes six directions of a height and a part of the map of shade, and the first
// eight add up.
groupshared float4 skyAbove[64], skyBelow[64]; // Light, and the sum of its weights.
groupshared float3 skyLean[64], skyLand[64];
groupshared float4 skyOpen[64];
groupshared float skyBase[64];
[numthreads(64,1,1)]
void csCloudSky(uint member:SV_GroupIndex) {
    // What all clouds around let through: straight, and with what finds its way after many turns.
    float open=0., pass=0., gaps=0., down=0., base=0.; uint side=uint(lamp.part.y)/32u, height=member&7u;
    float slant=max(.03,lamp.toLight.y);
    [loop] for(uint i=16u*member;i<16u*member+16u;++i) {
        float4 s=shadeLow(cloudShadow[CLOUD_HEADER+(i&31u)*side+uint(lamp.part.y)*((i>>5)*side)]);
        float thick=s.z*slant, holds=.72*pow(thick,.8);
        // Fitted to light traced through closed layers with depths from 10 to 300, under a sun 6 to 60 degrees high.
        open+=s.w/1024.; pass+=1./(1.+.5*holds)/1024.; gaps+=exp(-1.5*thick)/1024.;
        // cloudOpen where a base is seen. Between two heights of the volume that is a little inside already.
        float inside=.4/DEPTHS_HIGH*thick; base+=cloudOpen(thick-inside,inside)/1024.;
        down+=((1.+1.5*slant)+(1.-1.5*slant)*s.w)/(2.+holds)/1024.; // Of a beam, straight and turned.
    }
    skyOpen[member]=float4(open,pass,gaps,down); skyBase[member]=base;
    float2 l=cloudLevels();
    float h=max(.0005,lerp(l.x,l.y,(height+.5)/8.));
    GroupMemoryBarrierWithGroupSync();
    open=0.; pass=0.; gaps=0.; down=0.; base=0.;
    [loop] for(uint j=0u;j<64u;++j) { open+=skyOpen[j].x; pass+=skyOpen[j].y; gaps+=skyOpen[j].z; down+=skyOpen[j].w; base+=skyBase[j]; }
    float seen=lerp(min(gaps,pass),pass,cloud.rain.w); // Between heaps the sky itself is seen. A layer hides it.
    // On land under them: the beam in gaps, what the air above sends through them and light that has turned inside them and
    // comes down evenly. Land and clouds throw it back and forth, over snow most of it several times.
    float3 lit=lamp.power.rgb*max(0.,lamp.toLight.y), white=.21*CLOUD_AUREOLE*cloud.rain.w*pass*(1.-pass)*lit*skyBeam(through,smooth,h,lamp.toLight.y,lamp.toLight.w);
    lit*=skyBeam(through,smooth,l.y,lamp.toLight.y,lamp.toLight.w)/SKY_PI;
    float3 straight=landBeam()*open+landSky()*seen;
    float3 above=0, below=0, lean=0, land=0; float sumUp=0, sumDown=0; float2 across=lamp.toLight.xz/max(1e-4,length(lamp.toLight.xz));
    const int rays=48, steps=10, first=6*int(member>>3u);
    [loop] for(int n=first;n<first+6;++n) {
        float y=1.-2.*(n+.5)/rays, a=2.39996323*n, s=sqrt(1.-y*y);
        float3 d=float3(s*cos(a),y,s*sin(a));
        float ground=skyGround(h,y), end=ground>0. ? ground : skyTop(h,y);
        AirPhases p; // So few directions want the smooth lobe. It holds as much light.
        p.sun=phaseWide(dot(d,sky.sun.xyz),sky.hazeLoss.w); p.moon=phaseWide(dot(d,sky.moon.xyz),sky.hazeLoss.w);
        float3 left=1., light=0;
        [loop] for(int i=0;i<steps;++i) {
            float u=float(i)/steps, v=float(i+1)/steps;
            airOnward(h,d,p,u*u*end,v*v*end,light,left);
        }
        light*=skyBand(h,d);
        // A level sheet gets the sky by the cosine. The sides of heaps see the bright horizon too.
        float w=pow(abs(y),lerp(1.,.5,cloud.rain.w));
        if(y>0.) { light+=nightAir(through,smooth,d,h); above+=w*light; lean+=2.*w*dot(d.xz,across)*light; sumUp+=w; }
        else {
            light*=pass;
            if(ground>0.) land+=w*left;
            below+=w*light; sumDown+=w;
        }
    }
    skyAbove[member]=float4(above,sumUp); skyBelow[member]=float4(below,sumDown); skyLean[member]=lean; skyLand[member]=land;
    GroupMemoryBarrierWithGroupSync();
    if(member>7u) return;
    // A layer hides the air below it, so only the sky above its top comes through.
    float4 top=0; [loop] for(uint m=7u;m<64u;m+=8u) top+=skyAbove[m];
    float3 blue=lerp(SKY_PI*top.rgb/top.w,landSky(),cloud.rain.w);
    float3 falls=(straight+blue*(pass-seen)+SKY_PI*lit*max(0.,down-open))/(1.-min(.95,sky.ground.rgb*(1.-pass)));
    float4 up=0, low=0; lean=0; land=0;
    [loop] for(uint k=member;k<64u;k+=8u) { up+=skyAbove[k]; low+=skyBelow[k]; lean+=skyLean[k]; land+=skyLand[k]; }
    low.rgb+=land*sky.ground.rgb/SKY_PI*falls;
    // White is what finds its way behind and between other clouds. None are there in a clear sky, and a closed one lets none in.
    skylightOut[member]=float4(up.rgb/up.w+white,0);
    skylightOut[8u+member]=float4(low.rgb/low.w+white,0);
    skylightOut[18u+member]=float4(lean/up.w,0);
    if(member!=7u) return;
    // What comes through a closed layer, for each part of cloudOpen at its base: the beam that has turned in it, and the
    // share of the sky.
    skylightOut[26]=float4((1.-cloud.rain.w)*lit*max(0.,down-open),pass)/base;
    skylightOut[16]=float4((falls-straight)/SKY_PI,seen);
    skylightOut[17]=float4(lit*CLOUDS_WHITE*(1.-pass),open); // Their tops send light back up into the clear air.
}
#endif

#ifdef DEPTHS
[[vk::binding(30,0)]] [format("rgba16f")] WTexture3D<float4> depthsOut : register(u0);
// One group makes a tile of columns of a block, from the lowest height to the highest.
[numthreads(8,8,1)]
void csCloudDepths(uint3 id:SV_DispatchThreadID) {
    int level=int(lamp.block.w); float4 grid=lamp.place[level];
    float voxel=grid.z/DEPTHS_WIDE; float2 l=cloudLevels(); float tall=(l.y-l.x)/DEPTHS_HIGH;
    // The texel holds the place nearest to the camera that falls on it.
    float2 air=(lamp.block.xy+id.xy+.5)*voxel-grid.xy;
    air+=grid.z*round((lamp.part.zw-air)/grid.z);
    float3 base=float3(air.x,0,air.y)-cloudAnchor(); base.y=l.x;
    float down[DEPTHS_HIGH]; float sum=0.;
    [loop] for(int k=0;k<DEPTHS_HIGH;++k) {
        float d=cloudCoarse(base+float3(0,(k+.5)*tall,0))*CLOUD_TURNED*tall;
        down[k]=sum+.5*d; sum+=d;
    }
    float open[DEPTHS_HIGH]; [loop] for(int k=0;k<DEPTHS_HIGH;++k) open[k]=cloudOpen(sum-down[k],down[k]);
    // Light that turns in a layer wanders as far to the sides as the layer is thick, so the columns around count too. The
    // light in a heap is fitted with its own column.
    float layer=.8*(1.-cloud.rain.w);
    [branch] if(layer>.01) [loop] for(int j=0;j<4;++j) {
        float3 side=base+min(1.,.5*(l.y-l.x))*float3(float(j&1)*float(j-2),0,float(1-(j&1))*float(j-1));
        float there[DEPTHS_HIGH]; float whole=0.;
        [loop] for(int k=0;k<DEPTHS_HIGH;++k) { float d=cloudCoarse(side+float3(0,(k+.5)*tall,0))*CLOUD_TURNED*tall; there[k]=whole+.5*d; whole+=d; }
        [loop] for(int k=0;k<DEPTHS_HIGH;++k) open[k]+=.25*layer*(cloudOpen(whole-there[k],there[k])-cloudOpen(sum-down[k],down[k]));
    }
    float3 way=lamp.toLight.xyz;
    [loop] for(int k=0;k<DEPTHS_HIGH;++k) {
        float3 p=base+float3(0,(k+.5)*tall,0);
        float own=0., away=0., other=0.;
        // Sections that grow with the distance.
        const int steps=9; float2 free=0.; // How far the last look says that the air is clear, toward the light and away.
        [loop] for(int i=0;i<steps;++i) {
            float a=float(i)/steps, b=float(i+1)/steps; a*=a*OWN_WINDOW; b*=b*OWN_WINDOW;
            float s=.5*(a+b), near=smoothstep(OWN_WINDOW,.5*OWN_WINDOW,s);
            float rise=s*s/(2.*sky.ground.w);
            [branch] if(s>free.x) {
                float clear, d=cloudCoarse(p+way*s+float3(0,rise,0),clear)*CLOUD_TURNED*(b-a);
                own+=d*near; other+=d*(1.-near); free.x=s+.9*clear;
            }
            [branch] if(s>free.y) { float clear; away+=cloudCoarse(p-way*s,clear)*CLOUD_TURNED*(b-a)*near; free.y=s+.9*clear; }
        }
        // Then all the way out of the layer, or a low sun would shine through a cloud far off.
        const int more=14;
        [loop] for(int i=0;i<more;++i) {
            float a=float(i)/more, b=float(i+1)/more; a=OWN_WINDOW+a*a*30.; b=OWN_WINDOW+b*b*30.;
            float s=.5*(a+b), y=p.y+way.y*s+s*s/(2.*sky.ground.w);
            if(y>l.y+.05 || other>12.) break;
            [branch] if(s>free.x) { float clear; other+=cloudCoarse(float3(p.x+way.x*s,y,p.z+way.z*s),clear)*CLOUD_TURNED*(b-a); free.x=s+.9*clear; }
        }
        depthsOut.Store(int3(int2(lamp.block.xy)+int2(id.xy),k+level*DEPTHS_HIGH),float4(min(own,6e4),min(away,6e4),open[k],exp(-other)));
    }
}
#endif

#ifdef SHADOW
[[vk::binding(30,0)]] RWStructuredBuffer<uint2> shadowOut : register(u0);
[numthreads(8,8,1)]
void csCloudShadow(uint3 id:SV_DispatchThreadID) {
    float n=lamp.part.y; uint2 at=uint2(id.x,id.y+uint(lamp.part.x));
    if(any(float2(at)>=n)) return;
    float2 l=cloudLevels(); float3 way=lamp.toLight.xyz; way/=max(.03,way.y);
    // The texel holds the place nearest to the camera that falls on it.
    float2 q=(at+.5)/n*lamp.shadow.z-lamp.shadow.xy-cloudAnchor().xz, eye=float2(sky.eye.x,sky.eye.z)*.001;
    q+=lamp.shadow.z*round((eye-q)/lamp.shadow.z);
    const int steps=32;
    float dy=(l.y-l.x)/steps, longer=length(way)*dy, sum=0., first=0., second=0., free=-1.; // How far the air is clear.
    [loop] for(int i=0;i<steps;++i) {
        float y=l.y-(i+.5)*dy;
        float3 p=float3(q.x,y,q.y); p.xz+=way.xz*(y-lamp.shadow.w);
        if(i*longer<=free) continue;
        float clear, d=cloudCoarse(p,clear)*CLOUD_TURNED*longer; free=i*longer+.9*clear;
        first+=d*y; second+=exp(-sum)*(1.-exp(-d))*y; sum+=d;
    }
    float left=exp(-sum), mean=sum>0. ? second/max(1e-5,1.-left) : l.x;
    float middle=sum>0. ? first/sum : l.x;
    // Light fades over the way from twice the distance to the mean place where it is lost.
    float top=min(l.y,mean+max(.03,mean-middle+.03));
    shadowOut[CLOUD_HEADER+at.x+uint(n)*at.y]=cloudPack(float4(top,sum/max(.03,2.*(top-middle)),sum,left),1.);
}
#endif
#endif
