// Diagnostic views of a camera in place of its light. The numbers are those of PictureLayer in pipeline.hpp.
// Every function is free of derivatives, so a branch may call it.
float3 layerCode(float3 light) { // Linear light as the display codes of sRGB.
    light=saturate(light);
    return lerp(1.055*pow(max(light,1e-6),1./2.4)-.055,12.92*light,step(light,float3(.0031308)));
}
float3 layerHue(uint key) {
    static const float3 hues[8]={float3(.91,.30,.24),float3(.20,.66,.33),float3(.25,.47,.90),float3(.95,.77,.18),
                                 float3(.67,.35,.83),float3(.15,.74,.78),float3(.96,.54,.16),float3(.85,.42,.62)};
    return hues[key&7u];
}
uint layerScramble(uint key) {
    key=(key^(key>>16u))*0x45d9f3bu;
    key=(key^(key>>16u))*0x45d9f3bu;
    return key^(key>>16u);
}
// Saturated colours of similar perceptual lightness (Oklch) for PictureLayer::clusters.
float3 clusterLayerColor(uint key) {
    uint h=layerScramble(key);
    float angle=float(h&0xffffu)*(6.2831853/65536.);
    float L=.79+.05*float((h>>16u)&255u)/255.;
    float C=.15+.04*float((h>>24u)&255u)/255.;
    float a=C*cos(angle), b=C*sin(angle);
    float l=L+.3963377774*a+.2158037573*b;
    float m=L-.1055613458*a-.0638541728*b;
    float s=L-.0894841775*a-1.2914855480*b;
    l=l*l*l; m=m*m*m; s=s*s*s;
    float3 linear=float3(4.0767416621*l-3.3077115913*m+.2309699292*s,
                         -1.2684380046*l+2.6097574011*m-.3413193965*s,
                         -.0041960863*l-.7034186147*m+1.7076147010*s);
    return layerCode(linear);
}
// Index of the sun map that a place reads first. -1 without one.
int layerSunMap(float3 p) {
#if defined(SHADOW_PAGES) && !defined(BARE_CAMERA)
    uint source=shadowTable[4];
    if(frame.reserved[2].x<=0 || frame.filterData.w<0 || source==0u) return -1;
    if(shadowTable[1]==0u) return int(tiledSun(source,p,frame.direction.xyz,frame.direction.xyz,1u,-1.));
    uint fit=shadowTable[source+4u], count=shadowTable[source+1u], first=0u;
    if(fit!=0u) {
        float4 plane=pageColumn(source+8u);
        if(dot(plane.xyz,p)+plane.w>=asfloat(shadowTable[source+6u])) {
            if(fit<2u) return -1;
            first=count+1u-fit; // The wide maps.
        }
    }
    [loop] for(uint i=first;i<16u;++i) {
        if(i>=count) break;
        float4 clip=pageMatrix(source+12u+shadowTable[7]*i).apply(float4(p,1));
        float edge=max(abs(clip.x),abs(clip.y));
        if(fit!=0u) edge=max(edge,abs(2.*clip.z/clip.w-1.));
        if(edge<=1.) return int(i);
    }
#endif
    return -1;
}
float3 pictureLayer(uint layer,Surface s,float3 glow,uint id,float3 face,bool front,float2 uv,float3 p,float3 v,float3 clusterRgb) {
    float shape=.4+.6*abs(dot(s.n,v)); // Shading that shows the form under a uniform colour.
    if(layer==9u) return layerCode(s.base.rgb);
    if(layer==10u) return float3(saturate(s.rough));
    if(layer==11u) return float3(saturate(s.metal));
    if(layer==12u) return float3(saturate(s.ao));
    if(layer==13u) return layerCode(glow/(1.+glow));
    if(layer==14u) {
        float3 n=unit(face);
        return saturate((dot(n,v)<0. ? -n : n)*.5+.5);
    }
    if(layer==15u) return shape*(front ? float3(.25,.55,.85) : float3(.95,.25,.20));
    if(layer==16u) {
        uint key=layerScramble(id+1u);
        return shape*layerHue(key)*(.6+.4*float((key>>8u)&255u)/255.);
    }
    if(layer==17u) {
        float2 cell=floor(uv*8.), tile=frac(uv);
        bool odd=frac((cell.x+cell.y)*.5)>.25;
        return float3(tile,.35)*(odd ? 1. : .55);
    }
    if(layer==19u) {
#ifdef WEB
        return shape*(holds(PART_CLUSTERS) ? clusterRgb : float3(.52));
#else
        return shape*((command.points&2u)!=0u ? clusterRgb : float3(.52));
#endif
    }
    int map=layerSunMap(p); // 18
    return shape*(map<0 ? float3(.35) : layerHue(uint(map)));
}
// NaN, infinite or negative. Tests the bits, because a compiler may assume that numbers are finite.
bool faultyLight(float3 light) {
    return any((asuint(light)&0x7f800000u)==0x7f800000u) || any(light<-1e-3);
}
