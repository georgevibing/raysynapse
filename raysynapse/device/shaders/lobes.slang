// Material lobes for the photometric scene pass, compiled only into the lobes-* programs
// that raysynapse_stage_lobes stages. Mirrored term for term by raysynapse/render/lobes.hpp.
// Included by mesh.slang under LOBES, after surface.slang.
#ifndef RAYSYNAPSE_LOBES_SLANG
#define RAYSYNAPSE_LOBES_SLANG
#include "../../render/sheen-albedo.inl"

struct Lobes {
    float3 sheen;
    float sheenRough;
    float transmission, ior, thickness, specular;
    float3 sigma;      // Absorption per metre. The three scatter distances where scatter > 0.
    float scatter;     // Share of the diffuse light that scatters below the surface (subsurface scattering).
    float profile;     // Index of its scatter distances in the table of the blur.
    float3 spread;     // Width of the soft shadow edge. Zero where the blur draws it. Set by lobeScatter.
    float depth;       // Thickness that transmitted light crosses, metres. Set by lobeScatter.
    float reach;       // The same without the thickness map, for the shadow. Set by lobeScatter.
    float3 specColour; // Linear F0 tint.
    bool gltfBrush;    // Instance::detail.xy carries glTF anisotropy.
    float coatRough;   // Roughness of a coat with its own surface, or below zero: it follows the base.
    float coatScale;   // Coat normal map scale.
    bool coatMask,coatGloss,coatBumps; // The coat has a map of its strength, roughness, normal.
    float3 coatN;      // Normal of the coat, set by readSurface.
    bool coatMirror;   // Screen reflections follow the coat and not the base. Set by readSurface.
    // An eye. Set by eyeSurface, lengths in radii of the iris.
    float iris;        // Share of the pixel that shows the iris behind the cornea. Zero: none.
    float limbus;      // Width of the soft ring around it.
    float4 cornea;     // Depth of the iris below its top, then the shape.
    float3 eyeX,eyeY,eyeZ; // The eye's axes in the world: along the texture and out of the eye.
    float2 irisFrom;   // The point of the cornea at the pixel.
    float2 irisAt;     // The point of the iris that it shows.
    float3 relief;     // Normal of the iris there, in the eye's axes.
    float irisSize;    // Metres in a radius.
    // Hair. Set by hairSurface.
    float hair;        // Metres of hair in which straight light falls to 1/e. Zero: none.
    bool strandMap;    // anisotropyMap gives the direction of the strands.
    float across,tilt; // Roughness across the strand, and the lift of its scales in radians.
    float3 strand;     // From root to tip.
    float turn;        // Radians by which the strands bend over `hair` metres of depth.
    float bend;        // The same for the surface, in the direction of the view. Never below zero.
    float3 hairColour; // The base colour, which hairSurface replaces.
    float buried;      // Units of hair over the strand, from the occlusion map.
    float outer;       // 1 where the outer side of the hair shows, -1 where the inner side does.
};

float lobeLow(float word) { return f16tof32(asuint(word)); }
float lobeHigh(float word) { return f16tof32(asuint(word)>>16); }
// Three 10-bit square roots.
float3 lobeColour(float word) {
    uint c=asuint(word);
    float3 root=float3(float(c&1023u),float((c>>10)&1023u),float((c>>20)&1023u))/1023.;
    return root*root;
}
// The sign of the thickness says that an eye or hair is stored, and the sign of the first word which.
bool hairStored(Transform normal) { return (asuint(normal.w.w)&0x8000u)!=0u && (asuint(normal.w.x)>>31)!=0u; }
bool eyeStored(Transform normal) { return (asuint(normal.w.w)&0x8000u)!=0u && (asuint(normal.w.x)>>31)==0u; }
// The middle and the radius of the iris in the texture of an eye.
float3 irisPlace(Transform normal) {
    uint first=asuint(normal.w.x);
    return float3(float2(float(first&2047u),float((first>>11)&2047u))/2048.,float(asuint(normal.w.y)&2047u)*(.5/2047.));
}
float irisLimbus(Transform normal) { return float((asuint(normal.w.y)>>11)&15u)*(.5/15.); }
// Share of the iris at a point of the texture, against the white around it. Zero for any other surface.
float irisShare(Transform normal,float2 uv) {
    if(!eyeStored(normal)) return 0;
    float3 place=irisPlace(normal);
    float away=length(uv-place.xy)/place.z;
    return away<1 ? 1-smoothstep(1-max(irisLimbus(normal),1e-4),1.,away) : 0.;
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
    // An eye is stored in the place of the sheen, the tint of the reflection and the thickness. So is hair.
    [flatten] if((asuint(normal.w.w)&0x8000u)!=0u) {
        l.sheen=0;
        l.sheenRough=0;
        l.specColour=1;
        l.thickness=0;
        l.reach=0;
    }
    l.iris=0;
    l.limbus=0;
    l.cornea=0;
    l.eyeX=l.eyeY=l.eyeZ=0;
    l.irisFrom=l.irisAt=0;
    l.relief=float3(0,0,1);
    l.irisSize=0;
    l.hair=hairStored(normal) ? lobeLow(normal.w.x) : 0.;
    l.across=float((asuint(normal.w.x)>>16)&255u)/255.;
    l.tilt=float(asuint(normal.w.y)&1023u)*(.4/1022.)-.2;
    l.strandMap=(asuint(normal.w.y)&1024u)!=0u;
    l.strand=0;
    l.turn=0;
    l.bend=0;
    l.hairColour=0;
    l.buried=0;
    l.outer=1;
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
// Energy that single-scattering GGX loses to further bounces. A fit of the GGX albedo, at most 1.2% too bright and 6%
// too dark. The further bounces return the light, tinted.
float mirrorLoss(float cosine,float alpha) {
    float t=alpha/(alpha+cosine);
    return clamp(alpha*(alpha*(1.917-.8962*alpha)-.1391*cosine)+t*(.1714-1.171*alpha*t),0.,.75);
}
// Share of light the coat passes. Its reflectance at normal incidence is 4%.
float coatTransmission(float cosine,float filmA2) { return .96*(1-fresnelFit(cosine,sqrt(filmA2))); }

// Scattering of hair, as render::lobes::hairLight in hair.hpp, which documents the constants.
// exp(-a) I0(a).
float hairBessel(float a) {
    return .5*(1+exp(-2*a))*rsqrt(sqrt(1+a*a*.25))*(1+.24273*a*a)/(1+.43023*a*a);
}
// Spread along the strand. `angles` holds the sine and cosine of the light and of the view against the
// strand's cross-section. The scales of the strand shift the light by `shift`.
float hairAlong(float4 angles,float shift,float variance) {
    float s,c;
    sincos(shift,s,c);
    float so=angles.z*c+angles.w*s, co=max(angles.w*c-angles.z*s,0.);
    // The difference 1-exp(-x) keeps its digits for a small x.
    float x=2/variance;
    return exp((angles.y*co-angles.x*so-1)/variance)*hairBessel(angles.y*co/variance)/(variance*(x<.01 ? x-.5*x*x : 1-exp(-x)));
}
// A flat top of half width `width` round zero with logistic edges, of area one.
float hairBox(float x,float width,float s) {
    float2 y=clamp(float2(x+width,x-width)/s,-60.,60.);
    float2 sum=1/(1+exp(-y));
    return (sum.x-sum.y)/(2*width);
}
float hairVariance(float along) {
    float b=clamp(along,.072,1.);
    return square(.726*b+.812*b*b+3.7*pow(b,20.));
}
// Amount of hair behind the visible strands, up to a factor. Small near the outline of a curved surface.
float hairWayOut(float xo,float co,float bend) { return pow(xo,.457)*pow(co,1.313)*pow(max(bend,1e-5),-.561); }
// Scattering of one strand: reflection, transmission and internal reflection (R, TT, TRT).
float3 hairStrand(Lobes h,float3 colour,float4 angles,float variance,float cd,float cphi) {
    float b=clamp(h.across,.05,1.), b2=b*b;
    float s=.6266570687*(.265*b+1.194*b2+5.372*pow(b,22.));
    float curl=5.969-.215*b+b2*(2.532-10.73*b+5.574*b2+.245*b2*b);
    float shift=-h.tilt, f0=square((h.ior-1)/(h.ior+1));
    float phi=acos(clamp(cphi,-1.,1.)), around=max(.5+.5*cphi,0.);
    float pass=square(1-(f0+(1-f0)*pow5(1-saturate(.666*cd)))), again=f0+(1-f0)*pow5(1-saturate(.284*cd));
    float wide=.966*pow(max(cd,.05),-.389);
    float mirror=hairAlong(angles,-2*shift,variance)*(f0+(1-f0)*pow5(1-saturate(cd*sqrt(around+.426*s))))*sqrt(around+1.149*s*s)*.25;
    float through=hairAlong(angles,shift,.25*variance)*pass*(hairBox(PI-phi,wide,s)+hairBox(PI+phi,wide,s));
    float back=hairAlong(angles,4*shift,4*variance)*pass*again
              *(.328*(.645*hairBox(phi,.301,s)+.355*hairBox(phi,1.936,s))+.007*again/(1-again));
    float3 sigma=log(colour)/curl;
    sigma*=sigma*rsqrt(1-(1-cd*cd)/square(h.ior));
    return mirror+through*exp(-2.006*sigma)+back*exp(-3.62*sigma);
}
// Light from l times the cosine, after it has crossed `depth` units of hair.
float3 hairLight(Lobes h,float rough,float3 n,float3 v,float3 l,float depth) {
    float3 colour=clamp(h.hairColour,.001,.84);
    float4 a;
    a.x=clamp(dot(h.strand,l),-.999,.999);
    a.z=clamp(dot(h.strand,v),-.999,.999);
    a.yw=sqrt(1-a.xz*a.xz);
    float3 li=(l-h.strand*a.x)/a.y, vo=(v-h.strand*a.z)/a.w;
    float ci=a.y, viewed=a.w, xi=dot(n,li), xo=max(dot(n,vo),.02), cphi=dot(li,vo);
    // Reflectance is high at a flat angle, so dark hair also passes light on near an outline.
    float slant=1-sqrt(max(.5*(1+a.y*a.w+a.x*a.z),0.));
    float3 glance=min(2.48*pow(max(slant,1e-6),1.156)*exp(-.111*pow(-log(colour),1.577)*hairWayOut(xo,viewed,h.bend)),.95);
    // The visible strands lie slightly below the surface, where the curvature has rotated them.
    float ts,tc;
    sincos(clamp(h.turn*a.z/max(a.w,.25),-.3,.3),ts,tc);
    a.xz=clamp(a.xz*tc+a.yw*float2(xi,xo)*ts,-.999,.999);
    a.yw=sqrt(1-a.xz*a.xz);
    float cd=sqrt(max(.5*(1+a.y*a.w+a.x*a.z),0.));
    float crossed=min(depth+h.buried/max(xi,.2),60.)*ci*(1-.458*(1-ci)), shift=-h.tilt, variance=hairVariance(rough);
    float lit=max(xi,0.), left=exp(-crossed);
    // Share of the light that meets its first strand where the view does.
    float y=max(-xi,.001)/xo;
    y=abs(y-1)<.01 ? 1.01 : y;
    float first, thin=max(crossed,.02);
    if(xi>0) first=left*lit/(lit+xo);
    else first=min(y*(exp(-thin)-exp(-thin*y))/((y-1)*(1-exp(-thin*y))),1.)*min(1.,2*y/(1+y));
    float3 one=hairStrand(h,colour,a,variance,cd,cphi)*(ci*first);
    float deep=hairAlong(a,min(8.471+.226*crossed,25.)*shift,variance*(.348+.516*crossed))
              *(1-exp(-6*crossed))*(max(-xi,0.)+.306)*exp(-2.625*cphi)*(xo+.165)/1.165;
    float3 C=min(colour+(1-colour)*glance,.995), L=-log(C);
    float3 open=.914+.483*L;
    float3 many=saturate(.76-.36*C);
    // The spread after a few bounces depends on the colour. The green channel is used for all three.
    float few=1.272+.775*C.y, most=few+1.612+4.407*C.y;
    float2 spread=float2(hairAlong(a,few*shift,variance*.4*few),hairAlong(a,most*shift,variance*1.215*most));
    float3 near=(ci*1.627*left*lit/(lit+xo))*C*exp(-1.498*C-(.293+.195*L)*cphi)*(open+lit)*(open+xo)/((open+1)*(open+1))
               *lerp(float3(spread.x),float3(spread.y),many);
    float3 far=(ci*.047*deep)*pow(C,.559)*exp(-(.105*pow(L,1.132)+.067)*crossed);
    float3 even=.085*pow(C,1.303)*exp(-(1+L)*(ci*xi)-(.278+.102*L)*crossed)*((xo*viewed+.244)/1.244);
    return one+near+far+even;
}
// Reflectance of hair under uniform light.
float3 hairEven(Lobes h,float3 n,float3 v) {
    float so=clamp(dot(h.strand,v),-.999,.999), co=sqrt(1-so*so), xo=max(dot(n,v)/co,.02);
    float flat=1-xo*co;
    float3 colour=clamp(h.hairColour,.001,.84);
    float3 deep=saturate(colour+(1-colour)*(.015+.095*flat*flat+colour*(flat-.037)));
    // Near an outline the path through the hair is short, so light from behind is transmitted.
    return 1-(1-deep)*(1-exp(.406*log(colour)*hairWayOut(xo,co,h.bend)));
}

// An eye: a clear cornea above a flat iris, as render::lobes::irisSeen, irisLight and irisEven. Lengths
// count in radii of the iris, in the eye's own axes. The iris lies in the plane z = 0.
float corneaHeight(float4 cornea,float2 p) {
    float r=dot(p,p);
    return cornea.x-r*(cornea.y+r*(cornea.z+r*cornea.w));
}
float3 corneaNormal(float4 cornea,float2 p) {
    float r=dot(p,p);
    return unit(float3(p*(2*(cornea.y+r*(2*cornea.z+3*r*cornea.w))),1));
}
// Reflectance of a smooth surface at the cosine of the angle in air.
float smoothFresnel(float cosine,float ior) {
    float g=sqrt(ior*ior-1+cosine*cosine), a=(g-cosine)/(g+cosine);
    return .5*a*a*(1+square((cosine*(g+cosine)-1)/(cosine*(g-cosine)+1)));
}
// Where a ray from the direction `from` that enters the cornea above `p` meets the plane of the iris.
float2 throughCornea(float4 cornea,float ior,float2 p,float3 from,out float3 way,out float3 n) {
    n=corneaNormal(cornea,p);
    float cosine=dot(n,from), eta=1/ior;
    way=n*(eta*cosine-sqrt(max(1-eta*eta*(1-cosine*cosine),0.)))-from*eta;
    return p+way.xy*(max(corneaHeight(cornea,p),0.)/max(-way.z,.05));
}
// Estimate of where light from `from` enters to reach the iris at irisAt, for a flat cornea.
float2 corneaEntry(Lobes l,float3 from) {
    float2 slant=from.xy/l.ior;
    float2 p=l.irisAt+slant*(max(corneaHeight(l.cornea,l.irisAt),.15)*rsqrt(max(1-dot(slant,slant),.01)));
    return p*min(1.,.97/max(length(p),1e-6));
}
float3 eyeAxes(Lobes l,float3 world) { return float3(dot(l.eyeX,world),dot(l.eyeY,world),dot(l.eyeZ,world)); }
// Share of the light from one direction that reaches the iris. The cornea focuses it, so a lamp at the side gives a
// bright crescent on the opposite side. Newton's method finds the entry point, and the convergence of neighbouring rays
// gives the brightness. Stores the entry point in irisEntry for the shadow of this light.
static float2 irisEntry;
float irisLight(Lobes l,float3 light) {
    float3 from=eyeAxes(l,light);
    irisEntry=l.irisFrom;
    if(from.z<-.2) return 0;
    const float step=.02;
    float2 p=corneaEntry(l,from);
    float share=0;
    [loop] for(int i=0;i<3;++i) {
        float3 way,n,unused,other;
        float2 hit=throughCornea(l.cornea,l.ior,p,from,way,n);
        float2 across=(throughCornea(l.cornea,l.ior,p+float2(step,0),from,unused,other)-hit)/step;
        float2 along=(throughCornea(l.cornea,l.ior,p+float2(0,step),from,unused,other)-hit)/step;
        float area=across.x*along.y-across.y*along.x;
        float2 miss=l.irisAt-hit;
        // The last round only measures.
        irisEntry=p;
        float open=1-smoothstep(1-max(l.limbus,.02),1.,length(p));
        float cosine=saturate(dot(n,from));
        share=open*saturate(2-20*length(miss))*(1-smoothFresnel(max(cosine,1e-3),l.ior))*cosine
             /(n.z*max(abs(area),.15))*clamp(-dot(l.relief,way)/max(-way.z,.05),0.,3.);
        float2 move=float2(miss.x*along.y-miss.y*along.x,miss.y*across.x-miss.x*across.y)/(abs(area)<.05?.05:area);
        p+=move*min(1.,.5/max(length(move),1e-6));
        p*=min(1.,1.08/max(length(p),1e-6));
    }
    return share;
}
// The same for uniform light, or one for any other surface. A curved cornea collects up to ior^2 times as much as a
// flat window.
float irisEven(Lobes l) {
    float bend=2*l.cornea.x*l.cornea.y;
    bend*=bend*bend;
    float even=lerp(.954,.98*l.ior*l.ior,bend/(bend+.0045))*(1-smoothstep(.55,1.08,length(l.irisAt)));
    return lerp(1.,even,l.iris);
}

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
        // Light beyond this depth is negligible, so geometry behind a thick part may shade it.
        l.reach=min(l.reach*size,10*max3(l.sigma));
#ifndef SCATTER
        l.spread=l.sigma*min(2.5*bend,.5/max3(l.sigma));
#endif
    }
}
// Shadow receiver of a scattering surface past the edge of the shade: raised to the height from which a curved surface
// sees the lamp again.
void scatterReceiver(Lobes l,float3 light,inout float3 p,inout float3 n) {
    // Without a soft edge the shade is dark and needs no lookup. Nor does a place past the edge, where only a normal
    // map still faces the lamp.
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
// Entry point of scatterBack: offset toward the lamp, because an ear folds back on itself, always past the far side,
// also at a slant, and slightly aside, out of the rim of a sheet that points at the lamp. The thickness map is ignored,
// because a value below the thickness of the mesh would leave the point inside.
void scatterFar(Lobes l,float3 light,inout float3 p,inout float3 n) {
    // Light on the iris came in elsewhere on the cornea, on the side of the lamp.
    [branch] if(l.iris>0) {
        float3 move=float3(irisEntry-l.irisFrom,corneaHeight(l.cornea,irisEntry)-corneaHeight(l.cornea,l.irisFrom))*l.irisSize;
        float3 there=corneaNormal(l.cornea,irisEntry);
        p+=l.eyeX*move.x+l.eyeY*move.y+l.eyeZ*move.z;
        n=l.eyeX*there.x+l.eyeY*there.y+l.eyeZ*there.z;
        return;
    }
    float facing=dot(n,light);
    p+=l.reach*(3*light-n*max(1.1+3*facing,.5));
    // The far side is assumed to have the slope of this one, so a texel wider than the thickness of the body does not
    // hide the lamp.
    n*=facing<0?-1.:1.;
}

float3 lobeBrdf(float3 pigment,float rough,float metal,float3 n,float3 v,float3 l,float coat,float4 brush,Lobes lobe) {
    float3 h=unit(l+v);
    float nl=saturate(dot(n,l)), nv=clamp(dot(n,v),.001,1.), nh=saturate(dot(n,h));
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
    // A thin body reflects less: part of the light leaves on the far side.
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
        // A thin body is curved, so some of its far side is lit when this side is edge-on.
        if(x<.5 && lobe.depth>0) scatterBack=scatterThrough(lobe.sigma,lobe.depth)*scatterCosine(-x,float3(.5))*share;
    }
    [branch] if(lobe.iris>0) {
        // The iris lies behind the cornea and is lit through it, from any side. That light has a shadow of its own, so
        // it is added to the light from behind.
        float3 matte=kept*(nl*lobe.iris);
        soft-=pigment*matte;
#ifdef SCATTER
        scatterLit-=matte;
#endif
        scatterBack=pigment*(lobe.iris*(1-metal)*irisLight(lobe,l)*(1-smoothFresnel(nv,lobe.ior))/PI);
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
        float cl=saturate(dot(c,l)), cv=clamp(dot(c,v),.001,1.), ch=saturate(dot(c,h));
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
    return (1-l.transmission)*max(0.,1-max3(l.sheen)*sheenAlbedoAt(nv,l.sheenRough))*irisEven(l);
}
// Sheen under uniform ambient radiance.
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
    float2 extent=float2(width,height), margin=.5*extent/float2(max(uint2(width,height)>>uint(ceil(lod)),1u));
    pixel=clamp(pixel,margin,max(frame.screen.xy-margin,margin));
    // The material sampler is anisotropic. Choose the two levels explicitly
    // so the copied scene follows the same roughness curve on each API.
    float2 uv=pixel/extent;
    float3 colour=sceneColour.SampleLevel(wrap,uv,floor(lod)).rgb;
    if(frac(lod)>0.)
        colour=lerp(colour,sceneColour.SampleLevel(wrap,uv,ceil(lod)).rgb,frac(lod));
    float3 behind=max(colour-front,0.);
    return behind*pigment*exp(-l.sigma*length(ray))*weight;
}
#endif
#endif
