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
#if defined(SKYLIGHT) || defined(MARCH) || defined(WHOLE)
// The passes that light clouds read the tables of the clear air.
[[vk::binding(12,0)]] Texture2D<float4> through : register(t7);
[[vk::binding(13,0)]] Texture2D<float4> again : register(t8);
#define SKY_AIR_BOUND
#include "open-sky-air.slang"
#endif

// Mirrors gpu::detail::CloudLamp in engine/device/open-sky.hpp.
struct CloudLamp {
    float4 toLight;   // Unit, toward the sun, or toward the moon while it gives more light. w: radius of its disc.
    float4 power;     // Its illuminance above the air. w: 1 without what the light volume held before.
    float4 place[3];  // Light volume, one level each. xy: add to the air frame for the texels of the level. z: its width.
    float4 block;     // First texel x and y of the block of columns in work, its place in the pile of this frame, its level.
    float4 shadow;    // Map of cloud shadow. xy: add to the air frame for its texels. z: its width. w: height of its plane.
    float4 part;      // First row of the map in work, texels across, x and z of the camera in the air frame.
    float4 march;     // Longest step count, factor on the length of a step, range in kilometres, live steps to the light.
    float4 trace;     // Traced pixels across and down, place of the sample in its pixel.
    float4 rebuilt;   // Rebuilt pixels across and down, pixels of the view that one is wide, rays that history holds or 0 for none.
    float4 depth;     // Turns the depth buffer into metres along the axis, as volume-draw.slang.
    float4 flash[2];  // Places of lightning, kilometres. w: reach of its light, or 0.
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
// approximate Mie scattering function for fog and cloud rendering", 2023, then the same after a second turn.
struct CloudLook { float once, twice, along; };
CloudLook cloudLook(float c) {
    const float g=.5938, a=27.1, q=.584;
    float k=1.+g*g-2.*g*c, m=1.+q*q-2.*q*c;
    CloudLook o;
    o.once=(1.-g*g)/(4.*SKY_PI*k*sqrt(k))*(1.+a*c*c)/(1.+a*(1.+2.*g*g)/3.);
    o.twice=(1.-q*q)/(4.*SKY_PI*m*sqrt(m));
    o.along=.5+.5*c;
    return o;
}
// How much of the light around a cloud comes from others in the sun, where half of the sky is covered, times four.
static const float NEIGHBOURS=.12;
float cloudSoft(float s,float w) { return .5*(s+sqrt(s*s+w*w)); }
// Light that a place in a cloud sends toward the eye, for a unit of illuminance. `deep`: depth toward the light,
// `all`: through the whole cloud on the same line, `slope`: how far the surface near by turns to the light, 1 for
// straight on and below zero for the far side, `heap`: 1 for a lone cloud, 0 for a wide sheet, `rise`: sine of the
// height of the light. Fitted to photons traced through balls and sheets from very thin to very thick, seen from
// every side. Light that has turned many times leaves a thick cloud as from a matt surface with a soft edge to its
// night side, and a thin one from everywhere.
float cloudGlow(CloudLook look,float deep,float all,float slope,float heap,float rise) {
    all=max(all,deep);
    // Something else of the cloud stands in the light: it comes on long ways only.
    float over=max(0.,deep-5./max(slope,.04));
    slope=lerp(min(slope,-.3),slope,exp(-over/8.));
    float near=exp(-deep), lone=0., wide=0.;
    if(heap>0.) {
        float many=6.68*all/(all+6.77)*cloudSoft(slope,6.2*pow(all+.5,-.97)+.042)*(1.-exp(-deep/.586));
        lone=near*(look.once+.2*deep*look.twice)+many*lerp(.9*all/(all+9.),1.78,pow(look.along,4.2))/(4.*SKY_PI);
    }
    if(heap<1.) {
        // A sheet lets nothing out at its sides, so more light comes through.
        float s=max(.02,rise), w=all*s;
        float many=4.42*w/(w+4.79)*cloudSoft(slope,s*(11.32*pow(w+.5,-.7)+.005))*(1.-.64*exp(-min(deep*s,20.)/.418));
        wide=near*(look.once+1.15*deep*look.twice)+many*lerp(w/(w+8.05),1.005,pow(look.along,2.46))/(4.*SKY_PI);
    }
    return lerp(wide,lone,heap);
}
// Share of the light from above in what reaches a place from above and from below.
float cloudOpen(float up,float down) { return (down+2.8)/(up+down+5.6); }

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
static const uint SHADOW_HEADER=6u; // Elements that the map begins with, for readers without a CloudLamp.
#if defined(SKYLIGHT) || defined(SHADOW) || defined(MARCH) || defined(WHOLE) || defined(CLOUD_SHADE)
#ifndef FOG_PASS
#define FOG_PASS 1
#endif
#include "fog.slang"
#endif
#if defined(SKYLIGHT) || defined(MARCH) || defined(WHOLE) || defined(CLOUD_SHADE)
[[vk::binding(16,0)]] StructuredBuffer<uint2> cloudShadow : register(t11);
float cloudShade(float3 p,float outside) { // `outside`: what to say beyond the map, the mean of csCloudSky.
    float3 way=lamp.toLight.xyz/max(.03,lamp.toLight.y);
    float2 q=p.xz+way.xz*(lamp.shadow.w-p.y), off=abs(q-float2(sky.eye.x,sky.eye.z)*.001)/lamp.shadow.z;
    float edge=saturate(12.*(.485-max(off.x,off.y)));
    if(edge<=0.) return outside;
    // The texels stay in the air, and what leaves the map on one side comes in on the other.
    int n=int(lamp.part.y);
    float2 at=(q+cloudAnchor().xz+lamp.shadow.xy)/lamp.shadow.z*n-.5, low=floor(at), f=at-low;
    int2 a=int2(low)&(n-1), b=(a+1)&(n-1);
    float4 s=lerp(lerp(fogUnpack(cloudShadow[SHADOW_HEADER+a.x+n*a.y]),fogUnpack(cloudShadow[SHADOW_HEADER+b.x+n*a.y]),f.x),
        lerp(fogUnpack(cloudShadow[SHADOW_HEADER+a.x+n*b.y]),fogUnpack(cloudShadow[SHADOW_HEADER+b.x+n*b.y]),f.x),f.y);
    float inside=p.y<s.x ? exp(-min(s.z,s.y*(s.x-p.y)*length(way))) : 1.;
    return lerp(outside,max(s.w,inside),edge);
}
#endif

// Width of the texels of the light volume at a place. What is finer has to be looked up in the clouds.
float cloudDepthsWidth(float3 p) {
    float2 off=abs(p.xz+cloudAnchor().xz-lamp.part.zw); float far=max(off.x,off.y);
    int k=far<.45*lamp.place[0].z ? 0 : far<.45*lamp.place[1].z ? 1 : 2;
    return lamp.place[k].z/DEPTHS_WIDE;
}

#ifdef SKYLIGHT
[[vk::binding(30,0)]] RWStructuredBuffer<float4> skylightOut : register(u0);
// For each of eight heights the light from above, then for each the light from below, under and between the clouds that
// are there now. Then two values for the air under them: skyGrey with skyPass, and the mean share of the beam that
// clouds leave. All light is radiance at the three wavelengths.
[numthreads(8,1,1)]
void csCloudSky(uint3 id:SV_DispatchThreadID) {
    // What all clouds around let through: straight, and with what finds its way after many turns.
    float open=0., pass=0.; uint side=uint(lamp.part.y)/32u;
    float slant=max(.03,lamp.toLight.y);
    [loop] for(uint i=0u;i<1024u;++i) {
        float4 s=fogUnpack(cloudShadow[SHADOW_HEADER+(i&31u)*side+uint(lamp.part.y)*((i>>5)*side)]);
        open+=s.w/1024.; pass+=1./(1.+s.z*slant/5.6)/1024.;
    }
    float2 l=cloudLevels();
    float h=max(.0005,lerp(l.x,l.y,(id.x+.5)/8.));
    float3 above=0, below=0; float sumUp=0, sumDown=0;
    const int rays=48, steps=10;
    [loop] for(int n=0;n<rays;++n) {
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
        if(y>0.) { above+=y*(light+nightAir(through,smooth,d,h)); sumUp+=y; } // Cosine weights: what crosses a level plane.
        else {
            if(ground>0.) light+=left*sky.ground.rgb/SKY_PI*(sky.sunLight.rgb*(againGround(sky.sun.y)+skyBeam(through,smooth,0.,sky.sun.y,sky.sun.w)*max(0.,sky.sun.y))
                +sky.moonLight.rgb*(againGround(sky.moon.y)+skyBeam(through,smooth,0.,sky.moon.y,sky.moon.w)*max(0.,sky.moon.y)));
            below-=y*light; sumDown-=y;
        }
    }
    // Other clouds in the light. None are beside a cloud in a clear sky, and a closed one is flat.
    float3 white=NEIGHBOURS*open*(1.-open)*lamp.power.rgb*skyBeam(through,smooth,h,lamp.toLight.y,lamp.toLight.w)/SKY_PI;
    skylightOut[id.x]=float4(above/sumUp+white,0);
    skylightOut[8u+id.x]=float4(below/sumDown*pass+white,0);
    if(id.x!=7u) return;
    // Light that has turned inside the clouds comes down evenly, and some of it up again from the ground.
    float3 falls=lamp.power.rgb*skyBeam(through,smooth,l.y,lamp.toLight.y,lamp.toLight.w)*max(0.,lamp.toLight.y)*max(0.,pass-open);
    skylightOut[16]=float4(falls*(.5/SKY_PI)*(1.+sky.ground.rgb),pass);
    skylightOut[17]=float4(open,0,0,0);
}
#endif

#ifdef DEPTHS
[[vk::binding(11,0)]] Texture3D<float4> depths : register(t6);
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
    float3 way=lamp.toLight.xyz;
    [loop] for(int k=0;k<DEPTHS_HIGH;++k) {
        float3 p=base+float3(0,(k+.5)*tall,0);
        float own=0., away=0., other=0.;
        // Sections that grow with the distance.
        const int steps=9;
        [loop] for(int i=0;i<steps;++i) {
            float a=float(i)/steps, b=float(i+1)/steps; a*=a*OWN_WINDOW, b*=b*OWN_WINDOW;
            float s=.5*(a+b), near=smoothstep(OWN_WINDOW,.5*OWN_WINDOW,s);
            float rise=s*s/(2.*sky.ground.w);
            float d=cloudCoarse(p+way*s+float3(0,rise,0))*CLOUD_TURNED*(b-a);
            own+=d*near; other+=d*(1.-near);
            away+=cloudCoarse(p-way*s)*CLOUD_TURNED*(b-a)*near;
        }
        float share=exp(-other);
        if(lamp.power.w>0.) { // Nothing to build on: go all the way now.
            float far=0.; const int more=14;
            [loop] for(int i=0;i<more;++i) {
                float a=float(i)/more, b=float(i+1)/more; a=OWN_WINDOW+a*a*30., b=OWN_WINDOW+b*b*30.;
                float s=.5*(a+b); float3 q=p+way*s; q.y+=s*s/(2.*sky.ground.w);
                if(q.y>l.y+.05) break;
                far+=cloudCoarse(q)*CLOUD_TURNED*(b-a);
            }
            share*=exp(-far);
        } else {
            float3 q=p+way*OWN_WINDOW; q.y+=OWN_WINDOW*OWN_WINDOW/(2.*sky.ground.w);
            float2 off=abs(q.xz+cloudAnchor().xz-lamp.part.zw);
            if(q.y<l.y+.05 && max(off.x,off.y)<.48*lamp.place[2].z) { float4 there=cloudDepths(depths,q); share*=there.w*exp(-there.x); }
        }
        depthsOut.Store(int3(id.xy,k+int(lamp.block.z)*DEPTHS_HIGH),float4(min(own,6e4),min(away,6e4),cloudOpen(sum-down[k],down[k]),share));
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
    float dy=(l.y-l.x)/steps, longer=length(way)*dy, sum=0., first=0., second=0.;
    [loop] for(int i=0;i<steps;++i) {
        float y=l.y-(i+.5)*dy;
        float3 p=float3(q.x,y,q.y); p.xz+=way.xz*(y-lamp.shadow.w);
        float d=cloudCoarse(p)*CLOUD_TURNED*longer;
        first+=d*y; second+=exp(-sum)*(1.-exp(-d))*y; sum+=d;
    }
    float left=exp(-sum), mean=sum>0. ? second/max(1e-5,1.-left) : l.x;
    float middle=sum>0. ? first/sum : l.x;
    // Light fades over the way from twice the distance to the mean place where it is lost.
    float top=min(l.y,mean+max(.03,mean-middle+.03));
    shadowOut[SHADOW_HEADER+at.x+uint(n)*at.y]=fogPack(float4(top,sum/max(.03,2.*(top-middle)),sum,left));
}
#endif
#endif
