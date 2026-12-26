// The air around the high clouds, once for each view: see highAirRead in open-sky-high.slang.
#include "open-sky.slang"
#include "open-sky-high.slang"
[[vk::binding(1,0)]] ConstantBuffer<HighFrame> high : register(b1);
[[vk::binding(2,0)]] SamplerState smooth : register(s0);
[[vk::binding(3,0)]] Texture2D<float4> through : register(t0);
[[vk::binding(4,0)]] Texture2D<float4> again : register(t1);
[[vk::binding(8,0)]] [format("rgba16f")] WTexture2D<float4> highAirOut : register(u0);

float3 againAt(float h,float mu) {
    return again.SampleLevel(smooth,insideTexels(float2(.5+.5*sign(mu)*sqrt(abs(mu)),sqrt(saturate(h/sky.shell.x))),float2(32,32)),0).rgb;
}
// Light of the sun scattered toward height h, where it stands at the cosine `tilt`, up to `end` kilometres.
// `c`: cosine between the ray and the sun.
void gathered(float h,float mu,float tilt,float c,float end,int steps,out float3 thin,out float3 dust,out float3 left) {
    thin=0; dust=0; left=1.;
    float phase=phaseMolecules(c), r=sky.ground.w;
    [loop] for(int i=0;i<steps;++i) {
        float a=float(i)/steps, b=float(i+1)/steps, from=a*a*end, to=b*b*end, t=.5*(from+to), there=skyHeight(h,mu,t);
        Air air=airAt(there);
        float3 step=exp(-air.loss*(to-from)), weight=left*(1.-step)/max(1e-9,air.loss);
        float high=clamp(((r+h)*tilt+t*c)/(r+there),-1.,1.);
        float3 sun=sky.sunLight.rgb*skyBeam(through,smooth,there,high,sky.sun.w);
        thin+=weight*(air.molecules*phase*sun+(air.molecules+air.haze)*sky.sunLight.rgb*againAt(there,high));
        dust+=weight*air.haze*sun;
        left*=step;
    }
}
[numthreads(8,8,1)]
void csHighAir(uint3 id:SV_DispatchThreadID) {
    uint2 size=uint2(HIGH_AIR);
    if(any(id.xy>=size) || id.z>1u) return;
    float4 layer=id.z==0u ? high.ice : high.middle;
    float h=clamp(sky.eye.w,.0005,sky.shell.x-.01), top=layer.x-.5*layer.y;
    float3 d=highRay(float2((id.x+.5)/size.x,float(id.y)/(size.y-1)),h,top);
    float far=max(0.,highReach(h,d.y,top));
    float3 thin, dust, left;
    float c=dot(d,sky.sun.xyz), r=sky.ground.w;
    gathered(h,d.y,sky.sun.y,c,far,14,thin,dust,left);
    float tilt=clamp(((r+h)*sky.sun.y+far*c)/(r+top),-1.,1.);
    float3 sun=sky.sunLight.rgb*skyBeam(through,smooth,top,tilt,sky.sun.w);
    // What the layer sees above and below itself, from ten directions.
    float3 all=0; float s=sqrt(saturate(1.-tilt*tilt));
    const int rays=10;
    [loop] for(int n=0;n<rays;++n) {
        float y=1.-2.*(n+.5)/rays, w=2.39996323*n, k=sqrt(1.-y*y);
        float cosine=y*tilt+k*cos(w)*s, ground=skyGround(top,y), end=ground>0. ? ground : skyTop(top,y);
        float3 a, b, open;
        gathered(top,y,tilt,cosine,end,5,a,b,open);
        all+=a+b*phaseHaze(cosine,sky.hazeLoss.w);
        if(ground>0.) {
            float up=clamp(((r+top)*tilt+ground*cosine)/r,-1.,1.);
            float3 light=skyBeam(through,smooth,0.,up,sky.sun.w)*max(0.,up)+SKY_PI*againAt(0.,up);
            all+=open*sky.ground.rgb/SKY_PI*sky.sunLight.rgb*light;
        }
    }
    all/=rays;
    float gain=sky.clock.w; uint2 at=id.xy+uint2(0,id.z*4u*size.y);
    highAirOut.Store(at,float4(sun*left*gain,tilt));
    highAirOut.Store(at+uint2(0,size.y),float4(all*left*gain,1));
    highAirOut.Store(at+uint2(0,2u*size.y),float4(thin*gain,dot(left,1./3.)));
    highAirOut.Store(at+uint2(0,3u*size.y),float4(dust*gain,1));
}
