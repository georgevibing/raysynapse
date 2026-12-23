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
    float3 sigma;      // Absorption per metre. The three scatter distances where scatter > 0.
    float scatter;     // Share of the diffuse light that leaves beside where it came in.
    float profile;     // Number of its three distances in the blur's table.
    float3 spread;     // Width of the soft shadow edge. Zero where the blur draws it. Set by lobeScatter.
    float depth;       // Metres of the body that light from behind crosses. Set by lobeScatter.
    float reach;       // The same without the thickness map, for the shadow. Set by lobeScatter.
    float3 specColour; // Linear F0 tint.
    bool gltfBrush;    // Instance::detail.xy carries glTF anisotropy.
    float coatRough;   // Roughness of a coat with its own surface, or below zero: it follows the base.
    float coatScale;   // Coat normal map scale.
    bool coatMask,coatGloss,coatBumps; // The coat has a map of its strength, roughness, normal.
    float3 coatN;      // Normal of the coat, set by readSurface.
    bool coatMirror;   // Screen reflections follow the coat and not the base. Set by readSurface.
};

float lobeLow(float word) { return f16tof32(asuint(word)); }
float lobeHigh(float word) { return f16tof32(asuint(word)>>16); }
// Three 10-bit square roots.
float3 lobeColour(float word) {
    uint c=asuint(word);
    float3 root=float3(float(c&1023u),float((c>>10)&1023u),float((c>>20)&1023u))/1023.;
    return root*root;
}
// Seven words in the normal transform lanes that the stock programs never read.
Lobes readLobes(Transform normal) {
    Lobes l;
    l.sheen=lobeColour(normal.w.x);
    l.sheenRough=abs(lobeLow(normal.w.y));
    l.coatMask=(asuint(normal.w.y)&0x8000u)!=0u;
    l.coatRough=lobeHigh(normal.w.y);
    float share=lobeLow(normal.w.z);
    l.transmission=max(share,0.);
    // Below zero: the number of the scatter profile with the share as its fraction.
    l.profile=floor(max(-share,0.));
    l.scatter=saturate((max(-share,0.)-l.profile)*(128./127.));
    l.spread=0;
    l.depth=0;
    float ior=lobeHigh(normal.w.z);
    l.ior=abs(ior);
    l.gltfBrush=ior<0;
    l.thickness=lobeLow(normal.w.w);
    l.reach=l.thickness;
    l.specular=abs(lobeHigh(normal.w.w));
    l.coatGloss=(asuint(normal.w.w)>>31)!=0u;
    l.sigma=float3(lobeLow(normal.x.w),lobeHigh(normal.x.w),abs(lobeLow(normal.y.w)));
    l.coatBumps=(asuint(normal.y.w)&0x8000u)!=0u;
    l.coatScale=lobeHigh(normal.y.w);
    l.specColour=lobeColour(normal.z.w);
    l.coatN=float3(0);
    l.coatMirror=false;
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

// GGX alpha squared of the coat: its own roughness, or sharper than the base it follows.
float coatAlpha2(Lobes l,float alpha) {
    return l.coatRough>=0 ? square(square(max(.072,l.coatRough))) : max(.00042,.35*alpha*alpha);
}
// Share of the light that a rough mirror loses because one bounce of it hits the surface again. A
// fit of the GGX albedo, at most 1.2% too bright and 6% too dark. The bounces that follow give the light back, tinted.
float mirrorLoss(float cosine,float alpha) {
    float t=alpha/(alpha+cosine);
    return clamp(alpha*(alpha*(1.917-.8962*alpha)-.1391*cosine)+t*(.1714-1.171*alpha*t),0.,.75);
}
// Share of light the coat passes. Its reflectance at normal incidence is 4%.
float coatTransmission(float cosine,float filmA2) { return .96*(1-fresnelFit(cosine,sqrt(filmA2))); }

// Scattering, as render::lobes::scatterThrough, scatterKept, scatterCosine and scatterWidth.
float3 scatterThrough(float3 distance,float metres) {
    return .25*exp(-metres/distance)+.75*exp(-metres/(3*distance));
}
float3 scatterKept(float3 distance,float metres,float3 pigment) {
    float3 bright=pigment*pigment;
    return 1-lerp(scatterThrough(distance,2*metres),scatterThrough(distance,metres),bright*bright);
}
float3 scatterCosine(float cosine,float3 width) {
    float3 past=max(cosine+width,0.);
    return select(cosine>=width,float3(max(cosine,0.)),past*past/max(4*width,1e-6));
}
// Light through the thin body of the last lobeBrdf, which does not include it: another shadow falls on
// the far side. Zero for any other surface.
static float3 scatterBack;
#ifdef SCATTER
// The diffuse part of the last lobeBrdf without its colour, kept apart for the blur.
static float3 scatterLit;
// The same, summed over the lamps by lights.slang.
static float3 scatterLamps;
#endif
// Once for each pixel, after readSurface. `bend` is how fast the mesh turns, in radians a metre.
void lobeScatter(inout Lobes l,Instance a,float bend) {
    [branch] if(l.scatter>0) {
        float size=pow(abs(determinant(float3x3(a.world.x.xyz,a.world.y.xyz,a.world.z.xyz))),1./3.);
        l.depth=l.thickness*size;
        // Hardly any light crosses more, so what stands behind a thick part may shade it.
        l.reach=min(l.reach*size,10*max3(l.sigma));
#ifndef SCATTER
        l.spread=l.sigma*min(2.5*bend,.5/max3(l.sigma));
#endif
    }
}
// Where the light of a scattering surface came in past the edge of the shade: from as high above the
// surface as a round one needs to see the lamp again. The shadow is looked up there.
void scatterReceiver(Lobes l,float3 light,inout float3 p,inout float3 n) {
    // Without a soft edge the shade is dark, and there is nothing to look up. Nor is there past the edge,
    // where only a normal map still faces the lamp.
    float wide=max3(l.spread);
    [branch] if(l.scatter>0 && wide>0) {
        float facing=dot(n,light);
        if(abs(facing)<wide) {
            p+=n*(1.25*max3(l.sigma)*wide*square(.5-.5*facing/wide));
            // The shadow lookup keeps clear of a surface along its normal, which has to face the lamp.
            n=unit(n+light*max(.05-facing,0.));
        }
    }
}
// Where scatterBack came in: well towards the lamp, since an ear folds back on itself, always past the
// far side, also at a slant, and a little aside, out of the rim of a sheet that points at the lamp. The
// thickness map does not count, since one that is thinner than the mesh would leave the point inside.
void scatterFar(Lobes l,float3 light,inout float3 p,inout float3 n) {
    float facing=dot(n,light);
    p+=l.reach*(3*light-n*max(1.1+3*facing,.5));
    // The far side slopes about as this one does, so a texel wider than the body is thin does not hide
    // the lamp.
    n*=facing<0?-1.:1.;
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
    [branch] if(coat>0 && lobe.coatRough>=0 && metal>0) {
        // A brushed metal loses less: count its smoother direction.
        float lost=mirrorLoss(nv,alpha/max(brush.w,1.));
        f*=1+saturate(4*coat)*metal*pigment*(lost/(1-lost));
    }
    float cosine=min(nl,nv);
    float peak=max3(f0);
    float remainder=(1-peak)-(lobe.specular-peak)*fresnelFit(cosine,alpha);
    // A thin body sends back less: part of the light leaves on the far side.
    float3 kept=(1-metal)*(1-lobe.transmission)*remainder/PI;
    [branch] if(lobe.scatter>0 && lobe.depth>0) kept*=lerp(float3(1),scatterKept(lobe.sigma,lobe.depth,pigment),lobe.scatter);
    float3 base=pigment*kept+f*(masking*d);
    float3 soft=0;
    scatterBack=0;
#ifdef SCATTER
    scatterLit=kept*nl;
#endif
    [branch] if(lobe.scatter>0) {
        // Light past the shadow edge came in where the surface still faced the lamp.
        float x=dot(n,l), share=(1-metal)*lobe.scatter/PI;
#ifndef SCATTER
        soft=(scatterCosine(x,lobe.spread)-nl)*pigment
            *(share*((1-peak)-(lobe.specular-peak)*fresnelFit(min(max(nl,.25),nv),alpha)));
#endif
        // A thin body is round, so some of its far side is lit when this side stands edge on.
        if(x<.5 && lobe.depth>0) scatterBack=scatterThrough(lobe.sigma,lobe.depth)*scatterCosine(-x,float3(.5))*share;
    }
    [branch] if(max3(lobe.sheen)>0) {
        float clamped=max(nl,1e-5), scale=sheenScale(lobe,nv,nl);
        base=lobe.sheen*(sheenTerm(nv,clamped,nh,lobe.sheenRough)/clamped)+base*scale;
        soft*=scale;
#ifdef SCATTER
        scatterLit*=scale;
#endif
    }
    base=base*nl+soft;
    [branch] if(coat>0) {
        // The coat reflects at its own normal and passes what is left to the base below.
        float3 c=lobe.coatRough>=0 ? lobe.coatN : n;
        float cl=saturate(dot(c,l)), cv=max(dot(c,v),.001), ch=saturate(dot(c,h));
        float filmA2=coatAlpha2(lobe,alpha);
        float filmD=filmA2/(PI*square((1-ch*ch)+ch*ch*filmA2));
        float filmV=.5/max(.00001,cl*sqrt(cv*cv*(1-filmA2)+filmA2)+cv*sqrt(cl*cl*(1-filmA2)+filmA2));
        float filmF=.04+.96*pow5(1-lh);
        float passed=coatTransmission(lobe.coatRough>=0 ? cv : min(cl,cv),filmA2);
        base=lerp(base,base*passed+filmF*filmD*filmV*cl,saturate(coat));
        scatterBack*=lerp(1.,coatTransmission(cv,filmA2),saturate(coat));
#ifdef SCATTER
        scatterLit*=lerp(1.,passed,saturate(coat));
#endif
    }
    return base;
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
        // The clear coat passes what it does not reflect.
        float cv=l.coatRough>=0 ? max(dot(l.coatN,v),.001) : nv;
        weight*=lerp(1.,coatTransmission(cv,coatAlpha2(l,alpha)),saturate(a.detail.z));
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
