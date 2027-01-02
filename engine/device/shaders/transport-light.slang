// The colour of the sun on this draw. None where the two share no light layer.
float3 keyLight(Instance a) {
    float3 key=frame.radiance.rgb;
    [flatten] if(!sunReaches(frame.radiance.w,a)) key=0;
    return key;
}

Varying vsLight(Input v,uint id:OBJECT_NUMBER) {
    return vertex(v,id,frame.sun);
}

struct LightSample {
    float4 normalDepth : SV_Target0;
    float4 outgoing : SV_Target1;
};

LightSample psLight(Varying i,bool front:SV_IsFrontFace) {
    Instance a=instances[i.id];
    Surface s=readSurface(i.uv,i.color,i.normal,i.tangent,front,a);
#ifdef MATERIAL
    hostSurface(s,a,i.position,i.normal,i.tangent,i.uv,i.color,front);
#endif
#ifdef LOBE_SHADOW
    if(lobeShadowCut(a)) discard;
    // Hair cards may be wound against their normals. The sun sees the side that faces it.
    if(lobeHair(a) && dot(s.n,frame.direction.xyz)<0) s.n=-s.n;
#endif
    float cosine=saturate(dot(s.n,frame.direction.xyz));
    float3 reflected=keyLight(a)*s.base.rgb*(1-s.metal)*cosine/PI;
#ifdef ATMOSPHERE
    reflected*=atmosphereSun(atmosphereAtlas,wrap,i.position);
#endif
    // Compensate for projected area and cap grazing transport to avoid singularities.
    float3 outgoing=a.emissive.rgb+(a.detail.w>0?s.base.rgb:reflected);
    LightSample o;
    o.normalDepth=float4(s.n,i.clip.z+1);
#ifdef PHOTOMETRIC
    outgoing*=frame.reserved[1].x;
    outgoing=min(outgoing/max(cosine,.15),65000);
    o.outgoing=float4(outgoing,1);
    if(frame.reserved[3].x>0) {
        // Base 4096 digits fit exactly in half when shifted into [-2048,2048].
        // Skip high zero (clear), and include z=1 by allowing low=+2048.
        float value=round(saturate(i.clip.z)*16777216.);
        float high=min(floor(value/4096.),4095.);
        o.normalDepth.zw=float2((value-high*4096.)-2048.,high-(high<2048.?2048.:2047.));
        o.outgoing.w=s.n.z;
    }
#else
    o.outgoing=float4(outgoing/max(cosine,.15),1);
#endif
    return o;
}
