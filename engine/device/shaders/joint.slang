// Evaluate colour, normal and packed surface channels at the same locations.
// Average radiance, keeping the shadow lookup, local lights and bounce separate.
void integrateMapped(Instance a,Surface s,float4 tint,float3 normal,float4 tangent,
                     float2 st,float2 du,float2 dv,bool front,float3 view,float3 position,
                     out float3 key,out float3 fill) {
    float3 n=unit(normal);
    float3 t=unit(tangent.xyz-n*dot(n,tangent.xyz));
    float3 b=cross(n,t)*tangent.w;
    float3 direct=0, indirect=0;
    const int dim=4;
    du/=dim; dv/=dim;
    [loop] for (int j=0;j<dim*dim;++j) {
        float2 uv=st+du*(float(j%dim)-.5*(dim-1))+dv*(float(j/dim)-.5*(dim-1));
        float3 m=normalMap.SampleGrad(wrap,uv,du,dv).xyz*2-1;
        float3 maps=orm.SampleGrad(wrap,uv,du,dv).rgb;
        s.base=albedo.SampleGrad(wrap,uv,du,dv)*tint*a.base;
        s.n=unit(n*m.z+(m.x*t+m.y*b)*a.surface.z)*(front?1:-1);
        s.rough=saturate(a.surface.x*maps.g);
        s.metal=saturate(a.surface.y*maps.b);
        s.ao=maps.r;
        s.brush=materialBrush(a.detail,s.n,t,tangent.w*(front?1:-1));
        direct+=litSurface(s,a,view,frame.direction.xyz);
        indirect+=frame.ambientExposure.rgb*s.ao*s.base.rgb*(1-s.metal);
        [branch] if(frame.reserved[0].w>0)
            indirect+=frame.reserved[0].w*environmentLight(irradianceAtlas,wrap,s,a,view,position);
    }
    key=frame.radiance.rgb*direct/(dim*dim);
    fill=indirect/(dim*dim);
}
