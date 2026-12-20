// Material lobes for the photometric scene pass, compiled only into the lobes-* programs
// that engine_stage_lobes stages. Mirrored term for term by engine/render/lobes.hpp.
// Included by mesh.slang under LOBES, after surface.slang.
#ifndef ENGINE_LOBES_SLANG
#define ENGINE_LOBES_SLANG
#include "../../render/sheen-albedo.inl"

struct Lobes {
    float3 sheen;
    float sheenRough;
    float transmission, ior, thickness, specular;
    float3 sigma;      // Absorption per metre.
    float3 specColour; // Linear F0 tint.
    bool gltfBrush;    // Instance::detail.xy carries glTF anisotropy.
};

float lobeLow(float word) { return f16tof32(asuint(word)); }
float lobeHigh(float word) { return f16tof32(asuint(word)>>16); }
// Seven words in the normal transform lanes that the stock programs never read.
Lobes readLobes(Transform normal) {
    Lobes l;
    l.sheen=float3(lobeLow(normal.w.x),lobeHigh(normal.w.x),lobeLow(normal.w.y));
    l.sheenRough=lobeHigh(normal.w.y);
    l.transmission=lobeLow(normal.w.z);
    float ior=lobeHigh(normal.w.z);
    l.ior=abs(ior);
    l.gltfBrush=ior<0;
    l.thickness=lobeLow(normal.w.w);
    l.specular=lobeHigh(normal.w.w);
    l.sigma=float3(lobeLow(normal.x.w),lobeHigh(normal.x.w),lobeLow(normal.y.w));
    l.specColour=float3(lobeHigh(normal.y.w),lobeLow(normal.z.w),lobeHigh(normal.z.w));
    return l;
}

float max3(float3 v) { return max(v.x,max(v.y,v.z)); }
float3 lobeF0(Lobes l) {
    return min(square((l.ior-1)/(l.ior+1))*l.specColour,float3(1))*l.specular;
}

float sheenAlbedoAt(float cosine,float roughness) {
    float x=sqrt(saturate(cosine))*31, y=saturate(roughness)*31;
    int i=min(int(x),30), j=min(int(y),30);
    float fx=x-float(i), fy=y-float(j);
    float a=lerp(sheenAlbedo[j*32+i],sheenAlbedo[j*32+i+1],fx);
    float b=lerp(sheenAlbedo[(j+1)*32+i],sheenAlbedo[(j+1)*32+i+1],fx);
    return lerp(a,b,fy);
}
float charlieL(float x,float alpha) {
    float t=square(1-alpha);
    return lerp(21.5473,25.3245,t)/(1+lerp(3.82987,3.32435,t)*pow(x,lerp(0.19823,0.16801,t)))
           +lerp(-1.97760,-1.27393,t)*x+lerp(-4.32054,-4.85967,t);
}
float charlieLambda(float cosine,float alpha) {
    return abs(cosine)<.5 ? exp(charlieL(cosine,alpha)) : exp(2*charlieL(.5,alpha)-charlieL(1-cosine,alpha));
}
// Charlie sheen BRDF times nl, with its albedo held at or below one. The light side softens
// the terminator as Estevez and Kulla 2017 eq. 4: Lambda^(1+2(1-cos)^8).
float sheenTerm(float nv,float nl,float nh,float roughness) {
    float alpha=square(max(roughness,.072)), inverse=1/alpha;
    float d=(2+inverse)*pow(max(0.,1-nh*nh),inverse*.5)/(2*PI);
    float light=pow(charlieLambda(nl,alpha),1+2*pow(1-nl,8));
    float visibility=1/((1+charlieLambda(nv,alpha)+light)*4*nv);
    return d*visibility/max(1.,max(sheenAlbedoAt(nv,roughness),sheenAlbedoAt(nl,roughness)));
}
float sheenScale(Lobes l,float nv,float nl) {
    float peak=max3(l.sheen);
    return max(0.,min(1-peak*sheenAlbedoAt(nv,l.sheenRough),1-peak*sheenAlbedoAt(nl,l.sheenRough)));
}
float fresnelFit(float cosine,float alpha) {
    float a2=alpha*alpha, edge=pow5(1-cosine), span=cosine+3.5*alpha;
    return edge*span/(span+a2*(12+38*(edge+alpha)));
}
float dielectricRemainder(Lobes l,float cosine,float alpha) {
    float peak=max3(lobeF0(l));
    return (1-peak)-(l.specular-peak)*fresnelFit(cosine,alpha);
}

// glTF anisotropy through the stock brush: alpha_t = mix(alpha, 1, s^2), alpha_b = alpha,
// as a geometric-mean roughness and a stretch. A degenerate tangent stays isotropic.
void lobeBrush(inout float rough,inout float4 brush,Lobes l,float4 detail) {
    if(!l.gltfBrush || brush.w<=0) return;
    float strength=saturate(length(detail.xy));
    float alpha=square(max(.072,rough));
    float along=alpha+(1-alpha)*square(strength);
    brush.w=sqrt(along/alpha);
    rough=sqrt(sqrt(along*alpha));
}

float3 lobeBrdf(float3 pigment,float rough,float metal,float3 n,float3 v,float3 l,float coat,float4 brush,Lobes lobe) {
    float3 h=unit(l+v);
    float nl=saturate(dot(n,l)), nv=max(dot(n,v),.001), nh=saturate(dot(n,h));
    float alpha=square(max(.072,rough)), a2=alpha*alpha;
    float nh2=nh*nh, lh=saturate(dot(h,l));
    float d = a2 / (PI*square((1-nh2)+nh2*a2));
    float masking = .5/max(.00001,nl*sqrt(nv*nv*(1-a2)+a2)+nv*sqrt(nl*nl*(1-a2)+a2));
    [branch] if(brush.w>0) {
        d=grainDistribution(h,nh,n,brush,alpha);
        masking=.5/max(.00001,nl*projectedLength(v,nv,n,brush,alpha)+nv*projectedLength(l,nl,n,brush,alpha));
    }
    float3 f0=lobeF0(lobe);
    float w=pow5(1-lh);
    float3 f=lerp(f0+(lobe.specular-f0)*w,pigment+(1-pigment)*w,metal);
    float cosine=min(nl,nv);
    float peak=max3(f0);
    float remainder=(1-peak)-(lobe.specular-peak)*fresnelFit(cosine,alpha);
    float3 base=pigment*((1-metal)*(1-lobe.transmission)*remainder/PI)+f*(masking*d);
    [branch] if(max3(lobe.sheen)>0) {
        float clamped=max(nl,1e-5);
        base=lobe.sheen*(sheenTerm(nv,clamped,nh,lobe.sheenRough)/clamped)+base*sheenScale(lobe,nv,nl);
    }
    if(coat>0) {
        float filmA2=max(.00042,.35*a2);
        float filmD=filmA2/(PI*square((1-nh2)+nh2*filmA2));
        float filmV=.5/max(.00001,nl*sqrt(nv*nv*(1-filmA2)+filmA2)+nv*sqrt(nl*nl*(1-filmA2)+filmA2));
        float filmF=.04+.96*pow5(1-lh);
        float edge=pow5(1-cosine);
        float filmAlpha=sqrt(filmA2), filmSpan=cosine+3.5*filmAlpha;
        float filmT=.96*(1-edge*filmSpan/(filmSpan+filmA2*(12+38*(edge+filmAlpha))));
        base=lerp(base,base*filmT+filmF*filmD*filmV,saturate(coat));
    }
    return base*nl;
}

// Constant ambient and bounce on the base: the diffuse share left by transmission and sheen.
float lobeDiffuseWeight(Lobes l,float nv) {
    return (1-l.transmission)*max(0.,1-max3(l.sheen)*sheenAlbedoAt(nv,l.sheenRough));
}
// Sheen lit by an even ambient radiance.
float3 lobeSheenAmbient(Lobes l,float nv) {
    return l.sheen*(sheenAlbedoAt(nv,l.sheenRough)/max(1.,sheenAlbedoAt(nv,l.sheenRough)));
}

#ifdef TRANSPORT
// Opaque scene colour, copied after the opaque surfaces with a box-filtered mip chain.
// The copy may be larger than the view. Only the top-left view rectangle is valid.
[[vk::binding(18,0)]] Texture2D<float4> sceneColour : register(t10);

// Scene colour seen through the surface, already exposed like the HDR target. Thin walls
// pass straight through. A volume refracts the view ray by thickness in world units. `depth`
// is the surface's view depth, as the motion target stores it.
// `front` is the fog in front of this surface, exposed as the copy holds it. The copy carries
// it already and the surface adds it once: only what lies behind the surface passes.
float3 lobeTransmission(Lobes l,Instance a,float3 pigment,float rough,float metal,float3 n,float3 v,
                        float3 position,float2 pixel,float depth,float3 front) {
    float nv=max(dot(n,v),.001);
    float alpha=square(max(.072,rough));
    float weight=l.transmission*(1-metal)*dielectricRemainder(l,nv,alpha)
                *max(0.,1-max3(l.sheen)*sheenAlbedoAt(nv,l.sheenRough));
    [branch] if(a.detail.z>0) {
        // The clear coat passes what it does not reflect, as in brdf().
        float filmA2=max(.00042,.35*alpha*alpha), filmAlpha=sqrt(filmA2);
        float edge=pow5(1-nv), span=nv+3.5*filmAlpha;
        float filmT=.96*(1-edge*span/(span+filmA2*(12+38*(edge+filmAlpha))));
        weight*=lerp(1.,filmT,saturate(a.detail.z));
    }
    float3 ray=0;
    [branch] if(l.thickness>0) {
        float3 scale=float3(length(a.world.x.xyz),length(a.world.y.xyz),length(a.world.z.xyz));
        // Thickness is measured along the normal, so a flat slab lands on its far face.
        float3 into=unit(refract(-v,n,1/l.ior));
        ray=into*(l.thickness/max(dot(-n,into),.2))*scale;
        float4 clip=frame.vp.apply(float4(position+ray,1));
        float2 origin=pixel;
        if(clip.w>1e-6) pixel=(clip.xy/clip.w*float2(.5,-.5)+.5)*frame.screen.xy;
        // At most an eighth of the shorter view side away (render::lobes::maxScreenOffset).
        float2 shift=pixel-origin;
        float reach=.125*min(frame.screen.x,frame.screen.y), span=length(shift);
        if(span>reach) pixel=origin+shift*(reach/span);
        // A lookup outside the view, or onto a surface in front of this one, keeps the
        // unrefracted pixel. Level 0 alpha holds the copied view depth, 0 where nothing drew.
        bool outside=any(pixel<0) || any(pixel>=frame.screen.xy);
        float nearer=outside ? 0 : sceneColour.Load(int3(int2(pixel),0)).a;
        if(outside || (nearer>0 && nearer<depth*.998)) pixel=origin;
    }
    uint width,height,levels;
    sceneColour.GetDimensions(0,width,height,levels);
    float lod=min(log2(frame.screen.x)*saturate(rough)*saturate(l.ior*2-2),float(levels-1));
    // Keep the filter footprint inside the valid view rectangle at the sampled level.
    float margin=.5*exp2(ceil(lod));
    pixel=clamp(pixel,float2(margin,margin),max(frame.screen.xy-margin,float2(margin,margin)));
    float3 behind=max(sceneColour.SampleLevel(wrap,pixel/float2(width,height),lod).rgb-front,0.);
    return behind*pigment*exp(-l.sigma*length(ray))*weight;
}
#endif
#endif
