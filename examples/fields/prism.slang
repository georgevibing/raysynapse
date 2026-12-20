// A stylised spectrograph. The host supplies no compute state or custom pass.
[[vk::binding(5,0)]] Texture2DArray<float4> spectra : register(t3);
[[vk::binding(6,0)]] Texture2D<float4> transmission : register(t4);
[[vk::binding(20,0)]] SamplerState pointClamp : register(s1);
[[vk::binding(21,0)]] SamplerState linearRepeat : register(s2);

bool resolvePixel(float2 pixel,inout float3 radiance) {
    float phase=resolveParameter(0).x;
    float aperture=resolveParameter(4).x;
    float spread=resolveParameter(8).y;
    // Reference swatches test array layer and mip selection, interpolation
    // across a wrap seam and independent per-frame parameters in linear RGB.
    if(pixel.y<24. && pixel.x<72.) {
        if(pixel.x<24.) radiance=spectra.SampleLevel(pointClamp,float3(-.25,.5,1.),1.).rgb;
        else if(pixel.x<48.) radiance=transmission.SampleLevel(linearRepeat,float2(1.,.5),0.).rgb;
        else radiance=float3(phase,aperture,spread);
        return true;
    }

    // Keep the opaque subject, including its stock lighting. Mark only
    // partially covered silhouette pixels so sample loss is easy to spot.
    uint covered=0;
    [unroll] for(uint i=0;i<resolveSamples;++i)
        if(resolveDepth(int2(pixel),i)>0. && resolveColor(int2(pixel),i).a>.5) ++covered;
    if(covered==resolveSamples) return false;
    if(covered>0) {
        radiance=float3(4.,.125,1.);
        return true;
    }

    float2 p=(pixel-.5*resolveScreen().xy)*resolveScreen().w;
    float sweep=sin(6.2831853*phase);
    float slope=p.y/max(abs(p.x),.001)-aperture*sweep;
    if(p.x<0.) {
        float y=p.y-p.x*aperture*sweep;
        radiance+=float3(.65,.85,1.)*(6.*exp(-abs(y)*550.)+.3*exp(-abs(y)*45.));
    } else {
        float t=.5+.5*slope/spread;
        float edge=1.-smoothstep(.46,.51,abs(t-.5));
        float3 spectrum=spectra.SampleLevel(linearClamp,float3(t,.5,0.),0.).rgb;
        float3 echo=spectra.SampleLevel(linearClamp,float3(t,.5,1.),1.).rgb;
        float3 bands=transmission.SampleLevel(linearRepeat,float2(8.*t+phase,.5),0.).rgb;
        radiance+=edge*(spectrum*(.45+bands)+.1*echo)/(p.x+.12);
    }
    return true;
}
