// How the sun, the moon, the sky and the ground light a cloud, and the volumes that make it cheap.
//   SKYLIGHT  csCloudSky     light from above and from below at eight heights, without clouds
//   DEPTHS    csCloudDepths  a block of the light volume: how deep a place lies in cloud toward the light and the sky
//   SHADOW    csCloudShadow  what the clouds leave of the light, for the ground and the haze
// Lengths are kilometres. Optical depths have no unit. See docs/open-sky.md.
#ifndef OPEN_SKY_CLOUD_LIGHT
#define OPEN_SKY_CLOUD_LIGHT
#include "open-sky.slang"
#include "open-sky-cloud-shape.slang"

// Mirrors gpu::detail::CloudLamp in engine/device/open-sky.hpp.
struct CloudLamp {
    float4 toLight;   // Unit, toward the sun, or toward the moon while it gives more light. w: radius of its disc.
    float4 power;     // Its illuminance above the air. w: 1 without what the light volume held before.
    float4 place[3];  // Light volume, one level each: middle x and z in the frame of the drifting air, width, 0.
    float4 block;     // First texel x, y, z of the block that this frame renews. w: its level.
    float4 shadow;    // Map of cloud shadow: middle x and z of the scene, width, height of its plane.
    float4 part;      // First row of the map that this frame renews, texels across, 0, 0.
    float4 march;     // Longest step count, factor on the length of a step, range in kilometres, live steps to the light.
    float4 trace;     // Traced pixels across and down, place of the sample in its pixel.
    float4 rebuilt;   // Rebuilt pixels across and down, share of the picture that a rebuilt pixel is wide, 0.
    float4 depth;     // Turns the depth buffer into metres along the axis, as volume-draw.slang.
    float4 flash[2];  // Places of lightning, kilometres. w: reach of its light, or 0.
};
[[vk::binding(10,0)]] ConstantBuffer<CloudLamp> lamp : register(b2);

static const int DEPTHS_WIDE=128, DEPTHS_HIGH=32, DEPTHS_LEVELS=3, DEPTHS_BLOCK=32;
static const float OWN_WINDOW=1.6; // Cloud farther than this along the light shades as another cloud does.

// Scattering of droplets 20 micrometres wide, per steradian: a narrow peak and a wide part, after Jendersie and
// d'Eon, "An approximate Mie scattering function for fog and cloud rendering", 2023. c is 1 looking at the light.
float cloudPeak(float c) {
    const float g=.97;
    float k=1.+g*g-2.*g*c;
    return .502*(1.-g*g)/(4.*SKY_PI*k*sqrt(k));
}
float cloudWide(float c) {
    const float g=.5938, a=27.1;
    float k=1.+g*g-2.*g*c;
    return .498*(1.-g*g)/(4.*SKY_PI*k*sqrt(k))*(1.+a*c*c)/(1.+a*(1.+2.*g*g)/3.);
}
// Light that has scattered many times, as fluence for a unit of illuminance. `deep`: optical depth toward the light,
// `all`: through the whole cloud on the same line, `heap`: 1 for a lone cloud, 0 for a wide sheet, `slope`: sine of
// the height of the light. Fitted to traced photons: light builds up over the first depths, which darkens edges, and
// falls in a straight line to the far side, which darkens bases.
float cloudFluence(float deep,float all,float heap,float slope) {
    all=max(all,deep);
    float lone=2.94*all/(all+2.45)*(1.-.95*exp(-deep/1.78))*pow(max(0.,1.-deep/(all+4.17)),1.63);
    // A sheet takes light over its area, so a low sun lights it less.
    float s=max(.02,slope), v=deep*s, w=all*s;
    float wide=1.70*s*(1.+1.9*s)*w/(w+3.53)*(1.-.81*exp(-v/1.62))*max(0.,1.-v/(w+4.42));
    return lerp(wide,lone,heap);
}
// How bright that light leaves toward the eye, against an even glow.
float cloudLeaving(float all,float c) {
    float f=.5+.5*c;
    return 1.9*lerp(all/(all+10.),1.,f*f);
}
// Share of the light from above in what reaches a place from above and from below.
float cloudOpen(float up,float down) { return (down+4.4)/(up+down+8.8); }

// The light volume: x own depth toward the light, y own depth away from it, z cloudOpen, w what other clouds leave.
float3 depthsPlace(float3 q,int level,out float edge) {
    float wide=lamp.place[level].z;
    float2 off=abs(q.xz-lamp.place[level].xy)/wide;
    edge=saturate((.485-max(off.x,off.y))*12.);
    float2 l=cloudLevels();
    float k=clamp((q.y+cloudAnchor().y-l.x)/(l.y-l.x)*DEPTHS_HIGH,.5,DEPTHS_HIGH-.5);
    return float3(q.xz/wide,(k+level*DEPTHS_HIGH)/(DEPTHS_HIGH*DEPTHS_LEVELS));
}
float4 cloudDepths(Texture3D<float4> depths,float3 p) {
    float3 q=p-cloudAnchor();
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

// What the clouds leave of the light at a place, from the map of csCloudShadow.
float cloudShade(Texture2D<float4> shadow,float3 p) {
    float3 way=lamp.toLight.xyz/max(.03,lamp.toLight.y);
    float2 uv=(p.xz+way.xz*(lamp.shadow.w-p.y)-lamp.shadow.xy)/lamp.shadow.z;
    float edge=saturate(12.*(.5-max(abs(uv.x),abs(uv.y))));
    if(edge<=0.) return 1.;
    float4 s=shadow.SampleLevel(wrap,uv+.5,0);
    float inside=p.y<s.x ? exp(-.5*min(s.z,s.y*(s.x-p.y)*length(way))) : 1.;
    return lerp(1.,max(s.w,inside),edge);
}

#ifdef SKYLIGHT
[[vk::binding(11,0)]] Texture2D<float4> through : register(t6);
[[vk::binding(12,0)]] Texture2D<float4> again : register(t7);
[[vk::binding(30,0)]] RWStructuredBuffer<float4> skylightOut : register(u0);
// For each of eight heights: light from above, light from below with the sun on the ground, the same without it, and
// the light itself. All are radiance, but the last is illuminance.
[numthreads(8,1,1)]
void csCloudSky(uint3 id:SV_DispatchThreadID) {
    float2 l=cloudLevels();
    float h=lerp(l.x,l.y,(id.x+.5)/8.);
    float3 above=0, lit=0, dim=0; float sumUp=0, sumDown=0;
    const int rays=48, steps=10;
    [loop] for(int n=0;n<rays;++n) {
        float y=1.-2.*(n+.5)/rays, a=2.39996323*n, s=sqrt(1.-y*y);
        float3 d=float3(s*cos(a),y,s*sin(a));
        float ground=skyGround(h,y), end=ground>0. ? ground : skyTop(h,y);
        float3 left=1., sunny=0, shaded=0;
        [loop] for(int i=0;i<steps;++i) {
            float u=float(i)/steps, v=float(i+1)/steps, from=u*u*end, to=v*v*end, there=skyHeight(h,y,.5*(from+to));
            Air air=airAt(there);
            float3 step=exp(-air.loss*(to-from)), weight=left*(1.-step)/max(1e-9,air.loss);
            float3 rest=0;
            [unroll] for(int k=0;k<2;++k) {
                float4 to_=k==0 ? sky.sun : sky.moon; float3 light=k==0 ? sky.sunLight.rgb : sky.moonLight.rgb;
                float tilt=to_.y, c=dot(d,to_.xyz);
                float2 uv=insideTexels(float2(.5+.5*sign(tilt)*sqrt(abs(tilt)),sqrt(saturate(there/sky.shell.x))),float2(32,32));
                rest+=(air.molecules+air.haze)*light*again.SampleLevel(smooth,uv,0).rgb;
                sunny+=weight*(air.molecules*phaseMolecules(c)+air.haze*phaseHaze(c,sky.hazeLoss.w))*light*skyBeam(through,smooth,there,tilt,to_.w);
            }
            shaded+=weight*rest;
            left*=step;
        }
        if(ground>0.) {
            float3 up=left*sky.ground.rgb/SKY_PI;
            sunny+=up*(sky.sunLight.rgb*skyBeam(through,smooth,0.,sky.sun.y,sky.sun.w)*max(0.,sky.sun.y)
                +sky.moonLight.rgb*skyBeam(through,smooth,0.,sky.moon.y,sky.moon.w)*max(0.,sky.moon.y));
        }
        // Cosine weights: what crosses a level plane.
        if(y>0.) { above+=y*(sunny+shaded); sumUp+=y; }
        else { lit-=y*(sunny+shaded); dim-=y*shaded; sumDown-=y; }
    }
    skylightOut[id.x]=float4(above/sumUp,0);
    // The sky lights the ground too.
    float3 bounce=sky.ground.rgb*above/sumUp*.8;
    skylightOut[8u+id.x]=float4(lit/sumDown+bounce,0);
    skylightOut[16u+id.x]=float4(dim/sumDown+bounce*.6,0);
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
    // The texel holds the place nearest to the middle of the level that falls on it.
    float2 cell=lamp.block.xy+id.xy+.5, middle=grid.xy/voxel;
    cell+=DEPTHS_WIDE*round((middle-cell)/DEPTHS_WIDE);
    float3 base=float3(cell.x*voxel,0,cell.y*voxel)+cloudAnchor(); base.y=l.x;
    float down[DEPTHS_HIGH]; float sum=0.;
    [loop] for(int k=0;k<DEPTHS_HIGH;++k) {
        float d=cloudCoarse(base+float3(0,(k+.5)*tall,0))*tall;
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
            float d=cloudCoarse(p+way*s+float3(0,rise,0))*(b-a);
            own+=d*near; other+=d*(1.-near);
            away+=cloudCoarse(p-way*s)*(b-a)*near;
        }
        float share=exp(-.5*other);
        if(lamp.power.w>0.) { // Nothing to build on: go all the way now.
            float far=0.; const int more=14;
            [loop] for(int i=0;i<more;++i) {
                float a=float(i)/more, b=float(i+1)/more; a=OWN_WINDOW+a*a*30., b=OWN_WINDOW+b*b*30.;
                float s=.5*(a+b); float3 q=p+way*s; q.y+=s*s/(2.*sky.ground.w);
                if(q.y>l.y+.05) break;
                far+=cloudCoarse(q)*(b-a);
            }
            share*=exp(-.5*far);
        } else {
            float3 q=p+way*OWN_WINDOW; q.y+=OWN_WINDOW*OWN_WINDOW/(2.*sky.ground.w);
            float2 off=abs(q.xz-cloudAnchor().xz-lamp.place[2].xy);
            if(q.y<l.y+.05 && max(off.x,off.y)<.48*lamp.place[2].z) { float4 there=cloudDepths(depths,q); share*=there.w*exp(-.5*there.x); }
        }
        depthsOut.Store(int3(id.xy,k),float4(min(own,6e4),min(away,6e4),cloudOpen(sum-down[k],down[k]),share));
    }
}
#endif

#ifdef SHADOW
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> shadowOut : register(u0);
// x: height in kilometres where the shadow begins, y: mean extinction from there, z: optical depth of all, w: share of
// the light that is left below.
[numthreads(8,8,1)]
void csCloudShadow(uint3 id:SV_DispatchThreadID) {
    float n=lamp.part.y; uint2 at=uint2(id.x,id.y+uint(lamp.part.x));
    if(any(float2(at)>=n)) return;
    float2 l=cloudLevels(); float3 way=lamp.toLight.xyz; way/=max(.03,way.y);
    float2 q=lamp.shadow.xy+((at+.5)/n-.5)*lamp.shadow.z;
    const int steps=32;
    float dy=(l.y-l.x)/steps, longer=length(way)*dy, sum=0., first=0., second=0.;
    [loop] for(int i=0;i<steps;++i) {
        float y=l.y-(i+.5)*dy;
        float3 p=float3(q.x,y,q.y); p.xz+=way.xz*(y-lamp.shadow.w);
        float d=cloudCoarse(p)*longer;
        first+=d*y; second+=exp(-.5*sum)*(1.-exp(-.5*d))*y; sum+=d;
    }
    float left=exp(-.5*sum), mean=sum>0. ? second/max(1e-5,1.-left) : l.x;
    float middle=sum>0. ? first/sum : l.x;
    // Light fades over the way from twice the distance to the mean place where it is lost.
    float top=min(l.y,mean+max(.03,mean-middle+.03));
    shadowOut.Store(at,float4(top,sum/max(.03,2.*(top-middle)),sum,left));
}
#endif
#endif
