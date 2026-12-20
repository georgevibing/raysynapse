// Perspective cameras, positive axial depth. Color queries are linear and
// unexposed. The ray marcher takes the first MSAA sample at each tap.
float3 sceneRay(float2 pixel,out float3 a,out float3 b,out float3 w) {
    float2 ndc=pixel*frame.screen.zw*float2(2.,-2.)+float2(-1.,1.);
    w=float3(frame.vp.x.w,frame.vp.y.w,frame.vp.z.w);
    b=float3(frame.vp.x.y,frame.vp.y.y,frame.vp.z.y)-ndc.y*w;
    a=float3(frame.vp.x.x,frame.vp.y.x,frame.vp.z.x)-ndc.x*w;
    float3 ray=normalize(cross(b,a));
    return dot(ray,w)<0.?-ray:ray;
}
float sceneDepthAt(int2 pixel) {
#ifdef FOUR_SAMPLES
    return motion.Load(pixel,0).w;
#else
    return motion.Load(int3(pixel,0)).w;
#endif
}
float3 sceneStoredAt(int2 pixel) {
#ifdef FOUR_SAMPLES
    return sceneUnits(sceneColor.Load(pixel,0).rgb);
#else
    return sceneUnits(sceneColor.Load(int3(pixel,0)).rgb);
#endif
}
float4 traceScene(float3 world,float3 ray,float limit,out float hit) {
    hit=limit;
    if(limit<=.005) return 0.;
    float4 start=frame.vp.apply(float4(world,1));
    float4 stepClip=frame.vp.apply(float4(ray,0));
    float last=.005;
    [loop] for(int i=1;i<=27;++i) {
        float t=min(limit,.022*i+.0085*i*i+.0008*i*i*i);
        float4 clip=start+t*stepClip;
        float2 uv=projectUV(clip);
        if(clip.w<=0. || any(uv<0.) || any(uv>=1.)) break;
        int2 pixel=int2(uv*frame.screen.xy);
        float d=sceneDepthAt(pixel);
        float previousDepth=start.w+last*stepClip.w;
        if(d>0. && d<=max(previousDepth,clip.w) && d>=min(previousDepth,clip.w)-.034) {
            hit=abs(stepClip.w)>.001?clamp((d-start.w)/stepClip.w,last,t):t;
            float edge=min(min(uv.x,uv.y),min(1.-uv.x,1.-uv.y));
            return float4(sceneStoredAt(pixel)/frame.reserved[1].x,smoothstep(.0,.028,edge));
        }
        if(t>=limit) break;
        last=t;
    }
    return 0.;
}
float3 sceneColorAt(int2 pixel) {
    return sceneStoredAt(clamp(pixel,int2(0),int2(frame.screen.xy)-1))/frame.reserved[1].x;
}
