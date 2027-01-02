// The air around the high clouds, once for each view: see highAirRead in open-sky-high.slang.
#include "open-sky-air.slang"
#include "open-sky-high.slang"
[[vk::binding(5,0)]] ConstantBuffer<HighFrame> high : register(b1);
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> highAirOut : register(u0);

// Mean light that reaches height `top` from all sides under a body at the cosine `tilt`, for a light of 1 above the air.
// This is the share of ray n of AROUND_RAYS.
static const int AROUND_RAYS=32;
float3 fromAround(int n,float top,float tilt,float radius) {
    // At dusk most of the light comes from a narrow arch over the horizon toward the sun, from air more than 100 km
    // away. So half of the rays sample it: 60 degrees to both sides and 30 up and down, a sixth of the sphere, dense
    // along the horizon. The others share the rest evenly. x points to the sun.
    const int half=AROUND_RAYS/2, steps=14, others=13; // Of the even ones that miss the arch.
    float u=((n%half)+.5)/half, y, turn, share;
    if(n<half) { float v=2.*u-1.; y=.5*v*abs(v); turn=(frac(.618034*n)-.5)*(2.*SKY_PI/3.); share=abs(v)/(3.*half); }
    else {
        y=1.-2.*u; turn=2.39996323*(n-half)+.4;
        if(abs(y)<.5 && cos(turn)>.5) return 0;
        share=5./(6.*others);
    }
    float4 body=float4(sqrt(saturate(1.-tilt*tilt)),tilt,0,radius); float level=sqrt(1.-y*y);
    float3 d=float3(level*cos(turn),y,level*sin(turn)), light=0, left=1.; float r=sky.ground.w;
    float along=dot(d,body.xyz), ground=skyGround(top,y), end=ground>0. ? ground : min(600.,skyTop(top,y));
    [loop] for(int i=0;i<steps;++i) {
        float a=float(i)/steps, b=float(i+1)/steps, from=a*a*end, to=b*b*end, t=.5*(from+to), there=max(0.,skyHeight(top,y,t));
        Air air=airAt(there); float3 thin=0, dust;
        airFrom(top,d,t,there,skyTilt(top,y,t,there),air,body,float3(1),thin,dust);
        float3 step=exp(-air.loss*(to-from)), weight=left*(1.-step)/max(1e-9,air.loss);
        light+=weight*(thin+dust*phaseWide(along,sky.hazeLoss.w));
        left*=step;
    }
    if(ground>0.) {
        float up=clamp(((r+top)*tilt+ground*along)/r,-1.,1.);
        light+=left*sky.ground.rgb/SKY_PI*(skyBeam(through,smooth,0.,up,radius)*max(0.,up)+againGround(up));
    }
    return light*share;
}
// The value varies slowly between texels, so the 64 threads of a group compute it together, one ray each, for the
// lowest and the highest place of the sun or moon that their texels see. Each texel then interpolates between the two.
groupshared float2 seenTilts[64];
groupshared float3 aroundSun[64], aroundMoon[64];
// Refraction bends a beam that grazes the earth by up to a degree before it reaches a layer, which extends the red
// light on high clouds after sunset. Returns the cosine of the equivalent straight beam.
float bentUp(float tilt,float top) {
    float r=sky.ground.w, lowest=(r+top)*sqrt(saturate(1.-tilt*tilt))-r;
    return tilt+.0175*min(1.5,sky.molecules.g/.0123)*exp(-max(0.,lowest)/8.)*smoothstep(0.,-.03,tilt);
}
float3 between(float3 a,float3 b,float low,float high,float v) { // Geometric interpolation.
    return exp(lerp(log(max(a,1e-12)),log(max(b,1e-12)),high-low>1e-5 ? saturate((v-low)/(high-low)) : 0.));
}
// Dispatch exactly HIGH_AIR / 8 groups, twice as deep: the ice, then the middle layer.
[numthreads(8,8,1)]
void csHighAir(uint3 id:SV_DispatchThreadID,uint n:SV_GroupIndex) {
    uint2 size=uint2(HIGH_AIR);
    float4 layer=id.z==0u ? high.ice : high.middle;
    float h=clamp(sky.eye.w,.0005,sky.shell.x-.01), top=layer.x-.5*layer.y, r=sky.ground.w;
    float3 d=highRay(float2((id.x+.5)/size.x,float(id.y)/(size.y-1)),h,top);
    float far=max(0.,highReach(h,d.y,top));
    float2 tilts=clamp(((r+h)*float2(sky.sun.y,sky.moon.y)+far*float2(dot(d,sky.sun.xyz),dot(d,sky.moon.xyz)))/(r+top),-1.,1.);
    seenTilts[n]=tilts;
    GroupMemoryBarrierWithGroupSync();
    float2 low=1., high2=-1.;
    [loop] for(int i=0;i<64;++i) { low=min(low,seenTilts[i]); high2=max(high2,seenTilts[i]); }
    // Two groups of 32 threads: one for the lowest tilt, one for the highest.
    float2 mine=n<32u ? low : high2; int ray=int(n&31u);
    aroundSun[n]=fromAround(ray,top,mine.x,sky.sun.w);
    aroundMoon[n]=0;
    if(sky.moonLight.g>0.) aroundMoon[n]=fromAround(ray,top,mine.y,sky.moon.w);
    GroupMemoryBarrierWithGroupSync();
    float3 sunA=0, sunB=0, moonA=0, moonB=0;
    [loop] for(int i=0;i<AROUND_RAYS;++i) { sunA+=aroundSun[i]; sunB+=aroundSun[i+32]; moonA+=aroundMoon[i]; moonB+=aroundMoon[i+32]; }
    float3 all=sky.sunLight.rgb*between(sunA,sunB,low.x,high2.x,tilts.x)+sky.moonLight.rgb*between(moonA,moonB,low.y,high2.y,tilts.y);

    float3 thin=0, dust=0, left=1.; float moon=phaseHaze(dot(d,sky.moon.xyz));
    const int steps=14;
    [loop] for(int i=0;i<steps;++i) {
        float a=float(i)/steps, b=float(i+1)/steps, from=a*a*far, to=b*b*far;
        AirLight air=airLight(h,d,.5*(from+to));
        float3 step=exp(-air.loss*(to-from)), weight=left*(1.-step)/max(1e-9,air.loss);
        thin+=weight*(air.thin+air.moonHaze*moon); dust+=weight*air.haze; left*=step;
    }
    float tilt=clamp(((r+h)*high.body.y+far*dot(d,high.body.xyz))/(r+top),-1.,1.);
    float3 sun=high.power.rgb*skyBeam(through,smooth,top,bentUp(tilt,top),sky.sun.w);
    float gain=sky.clock.w, band=skyBand(h,d); uint2 at=id.xy+uint2(0,id.z*4u*size.y);
    highAirOut.Store(at,float4(min(sun*left*gain,60000.),tilt));
    highAirOut.Store(at+uint2(0,size.y),float4(min(all*left*gain,60000.),1));
    highAirOut.Store(at+uint2(0,2u*size.y),float4(min(thin*(band*gain),60000.),1));
    highAirOut.Store(at+uint2(0,3u*size.y),float4(min(dust*(band*gain),60000.),1));
}
