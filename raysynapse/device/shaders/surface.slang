static const float PI = 3.14159265;
float pow5(float t) { return t*t*t*t*t; }
float square(float t) { return t*t; }
float3 unit(float3 v) { return v * rsqrt(max(dot(v,v), 1e-14)); }
float2 grainAxes(float3 x,float3 n,float4 brush) {
    return float2(dot(x,brush.xyz),dot(x,cross(n,brush.xyz)));
}
float2 grainScale(float4 brush) { return float2(brush.w,1/brush.w); }
float projectedLength(float3 x,float nx,float3 n,float4 brush,float alpha) {
    float2 s=grainAxes(x,n,brush)*grainScale(brush)*alpha;
    return sqrt(dot(s,s)+nx*nx);
}
float grainDistribution(float3 h,float nh,float3 n,float4 brush,float alpha) {
    float2 s=grainAxes(h,n,brush)/grainScale(brush);
    return square(alpha)/(PI*max(1e-12,square(dot(s,s)+square(nh*alpha))));
}
float3 stretchSlope(float3 x,float3 n,float4 brush,float alpha) {
    float2 s=grainAxes(x,n,brush)*grainScale(brush)*alpha;
    return n*dot(x,n)+brush.xyz*s.x+cross(n,brush.xyz)*s.y;
}
float3 fresnel(float3 f0, float cosine) { return lerp(f0,float3(1),pow5(1-saturate(cosine))); }
float3 brdf(float3 pigment,float rough,float metal,float3 n,float3 v,float3 l,float coat,float4 brush
#ifdef SAMPLE_CUTOUTS
            ,bool integrate=false,float2 distribution=float2(0)
#endif
) {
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
#ifdef SAMPLE_CUTOUTS
    // Directional quadrature supplies the two integrated distributions.
    // Keep visibility, transmission and diffuse terms common to both paths.
    if(integrate) d=distribution.x;
#endif
    float3 f = fresnel(lerp(float3(.04),pigment,metal),lh);
    // Approximate the directional albedo of 4% dielectric GGX. Use the
    // more grazing direction to keep transmission reciprocal. The rational
    // fit to GGX visible-normal integration tends to Schlick at zero alpha.
    float cosine=min(nl,nv), edge=pow5(1-cosine);
    float span=cosine+3.5*alpha;
    float transmit=.96*(1-edge*span/(span+a2*(12+38*(edge+alpha))));
    float3 base=pigment*((1-metal)*transmit/PI)+f*(masking*d);
    if(coat>0) {
        // The film uses its own correlated Smith visibility at grazing
        // angles. Carry slope filtering through to its narrower GGX lobe.
        float filmA2=max(.00042,.35*a2);
        float filmD=filmA2/(PI*square((1-nh2)+nh2*filmA2));
#ifdef SAMPLE_CUTOUTS
        if(integrate) filmD=distribution.y;
#endif
        float filmV=.5/max(.00001,nl*sqrt(nv*nv*(1-filmA2)+filmA2)+nv*sqrt(nl*nl*(1-filmA2)+filmA2));
        float filmF=.04+.96*pow5(1-lh);
        float filmAlpha=sqrt(filmA2), filmSpan=cosine+3.5*filmAlpha;
        float filmT=.96*(1-edge*filmSpan/(filmSpan+filmA2*(12+38*(edge+filmAlpha))));
        base=lerp(base,base*filmT+filmF*filmD*filmV,saturate(coat));
    }
    return base*nl;
}

// A temporal reconstruction gathers many projected samples. Average direct
// sunlight over one output pixel at this jitter location. Off, collapsed and
// downsampled views keep the full internal footprint on both axes.
float2 sunPixelScale(float finishFlags,float2 sceneSize,float2 outputSize) {
    if(finishFlags>=4. && all(sceneSize>=2.) && all(sceneSize<=outputSize))
        return sceneSize/max(1.,outputSize);
    return float2(1.);
}
