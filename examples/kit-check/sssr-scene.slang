// SPDX-License-Identifier: MIT
// Injected into the test camera's psScene after the stock surface evaluation.
// Retain the renderer's energy and exposure conventions. Defer only the
// single-scatter weight and its incident radiance, including its IBL fallback.
float3 response=0;
if(a.detail.w==0 && !meter && s.rough<reflection.limits.w && reflection.limits.x>0) {
    float3 f0=lerp(float3(.04),saturate(s.base.rgb),s.metal);
    float3 w=unit(v+s.n*max(0.,.001-dot(v,s.n)));
    float nv=saturate(dot(s.n,w)), rough=max(.072,s.rough);
    response=reflectWeight(f0,rough,nv);
    if(frame.reserved[0].w>0) {
        uint width,height;
        irradianceAtlas.GetDimensions(width,height);
        float2 integral=envIntegral(irradianceAtlas,wrap,4./float(width),nv,rough).xy;
        float3 broad;
        envWeights(f0,integral,response,broad);
        reflectSpecular=float4(0,0,0,reflection.limits.x);
    }
    response*=reflection.limits.x*s.ao*frame.reserved[1].w;
    if(frame.fog.w>0)
        response*=exp(-frame.fog.w*(parallel?max(0.,axialDepth):length(i.position-frame.eyeTime.xyz)));
}
