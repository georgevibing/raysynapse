// Quality::openSky: light of the sky for surfaces, as an environment atlas that is computed at run time. Layout and
// filters are those of materials/environment.hpp, so every program that reads a baked atlas can read this one. One
// program for each define.
//   WHOLE    the whole sky as the faces of a cube, exposed as the view that made it
//   SMALLER  the next smaller level of that cube
//   TILE     one tile of the atlas: ten widths of a highlight, then the irradiance of a matte surface over pi
//   TABLE    the last tile, which does not depend on the sky
//   LOBES    the mean light and its slope along each axis, for light probes and fog
//   BLEND    the atlas that surfaces read, blended from the last two complete ones, with the light of lightning
//   SHINE    the same for the lobes, and the ambient light for fog and smoke
#include "open-sky.slang"
#include "types.slang"
#include "open-sky-flash-light.slang"

static const float WHOLE_LEVELS=6.; // 128 texels along an edge down to 4.
struct SkyLightStep {
    float4 tile;   // Number, texels along its side, texels along an edge of the cube, exposure of the view over
                   // that of the newer picture with clouds or 0 without them.
    float4 blend;  // Share of the older and of the newer one, light in the unit of the scene for one of the result, share
                   // of the newer picture with clouds.
    float4 turns;  // Index of the one being computed, of the older and of the newer one, tile.w for the older picture.
    float4 around; // Other ambient light, scale of the total for fog.
    FlashSky flash;
};
#if defined(TILE) || defined(TABLE) || defined(LOBES) || defined(BLEND) || defined(SHINE)
[[vk::binding(1,0)]] ConstantBuffer<SkyLightStep> work : register(b1);
#endif

float3 faceRay(uint face,float2 uv) {
    float2 p=2.*uv-1.;
    if(face==0u) return float3(1,-p.y,-p.x);
    if(face==1u) return float3(-1,-p.y,p.x);
    if(face==2u) return float3(p.x,1,p.y);
    if(face==3u) return float3(p.x,-1,-p.y);
    if(face==4u) return float3(p.x,-p.y,1);
    return float3(-p.x,-p.y,-1);
}

#ifdef WHOLE
#include "open-sky-night.slang"
#define FOG_PASS 1
#include "fog.slang"
[[vk::binding(2,0)]] SamplerState around : register(s0);
[[vk::binding(3,0)]] Texture2D<float4> view : register(t0);
[[vk::binding(4,0)]] Texture2D<float4> haze : register(t1);
[[vk::binding(5,0)]] Texture2D<float4> through : register(t2);
[[vk::binding(1,0)]] SamplerState smooth : register(s1);
[[vk::binding(6,0)]] ConstantBuffer<SkyLightStep> work : register(b1);
[[vk::binding(7,0)]] Texture2D<float4> clouds : register(t3); // The whole sky with clouds, see skyFold.
[[vk::binding(9,0)]] Texture2D<float4> before : register(t4); // The previous picture. Mirrors show the same mix.
[[vk::binding(10,0)]] Texture2D<float4> galaxy : register(t5);
[[vk::binding(8,0)]] [format("rgba16f")] WTexture2DArray<float4> wholeOut : register(u0);
// Mirrors and calm water show the brightest stars too, as wide spots that do not twinkle.
groupshared float3 starWay[64], starLight[64];
// Excludes the discs of sun and moon, whose light reaches surfaces directly. Below the horizon the tables show the
// ground of OpenSky::air lit by sun, moon and sky, so surfaces that face down receive light from there.
[numthreads(8,8,1)]
void csWhole(uint3 id:SV_DispatchThreadID,uint own:SV_GroupIndex) {
    uint width, height, faces;
    wholeOut.GetDimensions(width,height,faces);
    float h=max(sky.eye.w,.0005);
    bool night=sky.stars[0].w>0.;
    [branch] if(night) {
        Star s=starPlace(own);
        starWay[own]=s.direction; starLight[own]=starShine(s,through,galaxy,smooth,h,0.);
    }
    GroupMemoryBarrierWithGroupSync();
    if(id.x>=width || id.y>=height || id.z>=6u) return;
    float3 d=normalize(faceRay(id.z,(float2(id.xy)+.5)/float2(width,height)));
    float3 light=skyLight(view,haze,around,d,h)+nightAir(through,smooth,d,h)*sky.clock.w;
    [branch] if(night && d.y>skyHorizon(h)) {
        const float tight=5000.; // One over the square of their width in radians, which is about that of a texel.
        float band; float3 far=milkyWay(galaxy,smooth,nightClear(through,smooth,d,h),starMap(d),band);
        [loop] for(uint i=0u;i<64u;++i) far+=starLight[i]*(tight/(2.*SKY_PI)*exp(tight*min(0.,dot(starWay[i],d)-1.)));
        light+=far*sky.clock.w;
    }
    light=skyColour(light);
    [branch] if(work.tile.w>0.) {
        float2 at=skyFold(d);
        float4 b=clouds.SampleLevel(smooth,at,0);
        b.rgb=b.rgb*work.tile.w+light*b.a;
        // A fresh sky has no previous picture. Do not fetch a retired slot or
        // round a full contribution through the perceptual transition.
        [branch] if(work.blend.w<1.) {
            float4 a=before.SampleLevel(smooth,at,0);
            a.rgb=a.rgb*work.turns.w+light*a.a;
            light=lerp(a.rgb,b.rgb,evenShare(a.g,b.g,work.blend.w));
        } else light=b.rgb;
    }
    wholeOut.Store(id,float4(clamp(light,0.,60000.),1));
}
#endif

#ifdef SMALLER
[[vk::binding(3,0)]] Texture2DArray<float4> larger : register(t0);
[[vk::binding(8,0)]] [format("rgba16f")] WTexture2DArray<float4> wholeOut : register(u0);
[numthreads(8,8,1)]
void csSmaller(uint3 id:SV_DispatchThreadID) {
    uint width, height, faces;
    wholeOut.GetDimensions(width,height,faces);
    if(id.x>=width || id.y>=height || id.z>=6u) return;
    float4 sum=0;
    [unroll] for(uint k=0u;k<4u;++k) sum+=larger.Load(int4(int2(2u*id.xy+uint2(k&1u,k>>1)),int(id.z),0));
    wholeOut.Store(id,.25*sum);
}
#endif

#if defined(TILE) || defined(TABLE)
[[vk::binding(8,0)]] [format("rgba16f")] WTexture2D<float4> atlasOut : register(u0);
#endif

#if defined(TILE) || defined(BLEND)
// Direction of a texel of a tile, not normalized.
float3 tileRay(uint2 id,uint s) {
    // A border texel holds the texel across the edge of the octahedron.
    uint end=s-1u, i=clamp(id.x,1u,end-1u), j=clamp(id.y,1u,end-1u);
    if(id.x==0u || id.x==end) j=end-j;
    if(id.y==0u || id.y==end) i=end-i;
    float2 p=2./float(s-2u)*(float2(i,j)-.5)-1.;
    float3 n=float3(p.x,1.-abs(p.x)-abs(p.y),p.y);
    if(n.y<0.) n.xz=(1.-abs(p.yx))*float2(p.x<0. ? -1. : 1.,p.y<0. ? -1. : 1.);
    return n;
}
#endif

#ifdef TILE
[[vk::binding(2,0)]] SamplerState smooth : register(s0);
[[vk::binding(3,0)]] TextureCube<float4> whole : register(t0);
float smithMasking(float c,float a2) { return 2.*c/(c+sqrt(c*c*(1.-a2)+a2)); }
[numthreads(8,8,1)]
void csTile(uint3 id:SV_DispatchThreadID) {
    uint tile=uint(work.tile.x), s=uint(work.tile.y);
    if(any(id.xy>=s)) return;
    float3 n=tileRay(id.xy,s);
    float pixel=2./float(s-2u);
    float shorter=1./length(n);
    float footprint=pixel*pixel*shorter*shorter*shorter;
    n*=shorter;
    float3 x=normalize(cross(abs(n.y)<.9999 ? float3(0,1,0) : float3(1,0,0),n)), y=cross(n,x);
    float texel=4.*SKY_PI/(6.*work.tile.z*work.tile.z);
    bool matte=tile==10u;
    float alpha=float(tile*tile)/81., a2=alpha*alpha;
    float3 light=0;
    if(tile==0u) light=whole.SampleLevel(smooth,n,max(0.,.5*log2(footprint/texel))).rgb;
    else {
        float weights=0.;
        const uint taps=matte ? 128u : 40u;
        [loop] for(uint k=0u;k<taps;++k) {
            float z=(float(k)+.5)/float(taps), turn=2.39996322973*float(k);
            float c=matte ? sqrt(1.-z) : (1.-z*(1.+a2))/(1.-z*(1.-a2));
            if(c<=0.) continue;
            float across=sqrt(max(0.,1.-c*c)), term=(1.-c)+a2*(1.+c);
            float room=(matte ? SKY_PI/max(.7,c) : SKY_PI*term*term/a2)/float(taps);
            float weight=matte ? 1. : smithMasking(c,a2);
            float3 d=x*(across*cos(turn))+y*(across*sin(turn))+n*c;
            // Half a level wider than its share, which hides the pattern of few directions. Matte surfaces have many
            // directions, and a wider footprint would add light from behind them.
            float level=clamp(.5*log2(max(footprint,room)/texel)+(matte ? 0. : .5),0.,WHOLE_LEVELS-1.);
#ifndef WEB
            // All 128 diffuse taps straddle one integer level. D3D12 can snap
            // each to the same mip. Preserve the solid-angle footprint.
            [branch] if(matte) {
                float lower=floor(level);
                float3 lo=whole.SampleLevel(smooth,d,lower).rgb;
                float3 hi=whole.SampleLevel(smooth,d,lower+1.).rgb;
                light+=lerp(lo,hi,level-lower);
            } else
#endif
                light+=weight*whole.SampleLevel(smooth,d,level).rgb;
            weights+=weight;
        }
        light/=max(1e-6,weights);
    }
    atlasOut.Store(id.xy+s*uint2(tile%4u,tile/4u),float4(clamp(light,0.,65000.),1));
}
#endif

#ifdef TABLE
// ibl::integral of materials/environment.hpp.
float3 mirrorShare(float nv,float rough) {
    float alpha=max(.072,rough);
    alpha*=alpha;
    float a2=alpha*alpha, vx=sqrt(max(0.,1.-nv*nv)), stretch=sqrt(vx*vx*a2+nv*nv);
    float sx=vx*alpha/stretch, sz=nv/stretch;
    float energy=0., edge=0., meanX=0., meanZ=0.;
    const uint count=512u;
    [loop] for(uint i=0u;i<count;++i) {
        float turn=2.39996322973*float(i), z=1.-(float(i)+.5)/float(count)*(1.+sz);
        float radius=sqrt(max(0.,1.-z*z));
        float3 h=normalize(float3((sx+cos(turn)*radius)*alpha,sin(turn)*radius*alpha,sz+z));
        float vh=saturate(vx*h.x+nv*h.z), nl=2.*vh*h.z-nv;
        if(nl<=0.) continue;
        float g=nl*(stretch+nv)/(nl*stretch+nv*sqrt(nl*nl*(1.-a2)+a2));
        float t=1.-vh, t2=t*t;
        energy+=g;
        edge+=g*t2*t2*t;
        meanX+=g*(2.*vh*h.x-vx);
        meanZ+=g*nl;
    }
    float horizontal=max(0.,-meanX)/max(.001,vx), vertical=max(0.,meanZ-horizontal*nv);
    return float3(min(1.,energy/float(count)),min(1.,edge/float(count)),vertical/max(.001,horizontal+vertical));
}
[numthreads(8,8,1)]
void csTable(uint3 id:SV_DispatchThreadID) {
    uint s=uint(work.tile.y);
    if(any(id.xy>=s)) return;
    uint2 at=clamp(id.xy,1u,s-2u);
    float c=float(at.x-1u)/float(s-3u), rough=float(at.y-1u)/float(s-3u);
    float3 value=mirrorShare(c*c,rough);
    if(at.x==s-2u) {
        // At normal incidence mirror direction and normal coincide. The limit is taken from the next sample.
        float beside=float(s-4u)/float(s-3u);
        value.z=mirrorShare(beside*beside,rough).z;
    }
    atlasOut.Store(id.xy+s*uint2(3,2),float4(value,1));
}
#endif

#ifdef LOBES
[[vk::binding(3,0)]] Texture2DArray<float4> small : register(t0);
[[vk::binding(8,0)]] RWStructuredBuffer<float4> lobesOut : register(u0);
[numthreads(1,1,1)]
void csSkyLobes() {
    uint first=4u*uint(work.turns.x);
    float3 mean=0, x=0, y=0, z=0;
    float all=0.;
    [loop] for(uint k=0u;k<384u;++k) {
        uint3 at=uint3(k%8u,(k/8u)%8u,k/64u);
        float3 d=faceRay(at.z,(float2(at.xy)+.5)/8.);
        float near=1./length(d), weight=near*near*near;
        d*=near;
        float3 light=weight*small.Load(int4(int3(at),0)).rgb;
        mean+=light; x+=light*d.x; y+=light*d.y; z+=light*d.z;
        all+=weight;
    }
    // As detail::environmentLobes: irradiance over pi, as a mean and a slope for each axis.
    lobesOut[first]=float4(mean/all,0);
    lobesOut[first+1u]=float4(2.*x/all,0);
    lobesOut[first+2u]=float4(2.*y/all,0);
    lobesOut[first+3u]=float4(2.*z/all,0);
}
#endif

#ifdef BLEND
[[vk::binding(3,0)]] Texture2D<float4> older : register(t0);
[[vk::binding(4,0)]] Texture2D<float4> newer : register(t1);
[[vk::binding(8,0)]] [format("rgba16f")] WTexture2D<float4> atlasOut : register(u0);
[numthreads(8,8,1)]
void csBlend(uint3 id:SV_DispatchThreadID) {
    uint s=uint(work.tile.y);
    if(id.x>=4u*s || id.y>=3u*s) return;
    float4 b=newer.Load(int3(int2(id.xy),0));
    bool table=id.x>=3u*s && id.y>=2u*s;
    // The two slots can reference the same atlas while a new one is in progress.
    // Scale its light once, preserving constant radiance across that transition.
    float3 light=b.rgb*(work.blend.x+work.blend.y);
    [branch] if(work.turns.y!=work.turns.z) {
        float4 a=older.Load(int3(int2(id.xy),0));
        light=a.rgb*work.blend.x+b.rgb*work.blend.y;
    }
    [branch] if(!table && any(work.flash.color.rgb>0.)) {
        uint2 at=id.xy/s; uint tile=at.x+4u*at.y;
        light+=flashSky(work.flash,normalize(tileRay(id.xy-s*at,s)),tile==10u ? 2. : float(tile)/9.);
    }
    atlasOut.Store(id.xy,table ? b : float4(min(light,65000.),1));
}
#endif

#ifdef SHINE
[[vk::binding(3,0)]] StructuredBuffer<float4> lobes : register(t0);
[[vk::binding(8,0)]] RWStructuredBuffer<float4> distantOut : register(u0);
// Four values as in the atlas, for the probes. Then the ambient light for smoke, and for fog.
[numthreads(1,1,1)]
void csShine() {
    uint older=4u*uint(work.turns.y), newer=4u*uint(work.turns.z);
    [unroll] for(uint k=0u;k<4u;++k) distantOut[k]=float4(lobes[older+k].rgb*work.blend.x+lobes[newer+k].rgb*work.blend.y+work.flash.color.rgb*work.flash.matte[k],0);
    float3 around=work.around.rgb+max(0.,lobes[older].rgb*work.blend.x+lobes[newer].rgb*work.blend.y)*work.blend.z;
    distantOut[4]=float4(around,0);
    distantOut[5]=float4(around*work.around.w,0);
}
#endif
