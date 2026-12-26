// The air around the high clouds, once for each view: see highAirRead in open-sky-high.slang.
#include "open-sky-air.slang"
#include "open-sky-high.slang"
[[vk::binding(5,0)]] ConstantBuffer<HighFrame> high : register(b1);
[[vk::binding(30,0)]] [format("rgba16f")] WTexture2D<float4> highAirOut : register(u0);

// Mean light that reaches height `top` from all sides under a body at the cosine `tilt`, for a light of 1 above the air.
float3 fromAround(float top,float tilt,float radius) {
    float4 body=float4(sqrt(saturate(1.-tilt*tilt)),tilt,0,radius); float3 all=0; float r=sky.ground.w;
    const int rays=8, steps=4;
    [loop] for(int n=0;n<rays;++n) {
        float y=1.-2.*(n+.5)/rays, w=2.39996323*n, k=sqrt(1.-y*y);
        float3 d=float3(k*cos(w),y,k*sin(w)), light=0, left=1.;
        float along=dot(d,body.xyz), ground=skyGround(top,y), end=ground>0. ? ground : skyTop(top,y);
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
        all+=light/rays;
    }
    return all;
}
// Air bends a beam that grazes the earth by up to a degree before it comes up to a layer. The last red light on high
// clouds lives on it. Gives the cosine under which the beam arrives as if it had come straight.
float bentUp(float tilt,float top) {
    float r=sky.ground.w, lowest=(r+top)*sqrt(saturate(1.-tilt*tilt))-r;
    return tilt+.0175*min(1.5,sky.molecules.g/.0123)*exp(-max(0.,lowest)/8.)*smoothstep(0.,-.03,tilt);
}
[numthreads(8,8,1)]
void csHighAir(uint3 id:SV_DispatchThreadID) {
    uint2 size=uint2(HIGH_AIR);
    if(any(id.xy>=size) || id.z>1u) return;
    float4 layer=id.z==0u ? high.ice : high.middle;
    float h=clamp(sky.eye.w,.0005,sky.shell.x-.01), top=layer.x-.5*layer.y, r=sky.ground.w;
    float3 d=highRay(float2((id.x+.5)/size.x,float(id.y)/(size.y-1)),h,top);
    float far=max(0.,highReach(h,d.y,top));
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
    float3 all=sky.sunLight.rgb*fromAround(top,clamp(((r+h)*sky.sun.y+far*dot(d,sky.sun.xyz))/(r+top),-1.,1.),sky.sun.w);
    if(sky.moonLight.g>0.) all+=sky.moonLight.rgb*fromAround(top,clamp(((r+h)*sky.moon.y+far*dot(d,sky.moon.xyz))/(r+top),-1.,1.),sky.moon.w);
    float gain=sky.clock.w; uint2 at=id.xy+uint2(0,id.z*4u*size.y);
    highAirOut.Store(at,float4(sun*left*gain,tilt));
    highAirOut.Store(at+uint2(0,size.y),float4(all*left*gain,1));
    highAirOut.Store(at+uint2(0,2u*size.y),float4(thin*gain,1));
    highAirOut.Store(at+uint2(0,3u*size.y),float4(dust*gain,1));
}
