// Share the projected normal covariance matrix among the four quad lanes.
// Use four-way dot products to accumulate all normal samples.
float projectedDistribution(float2 variance,float3 cov,float4 X,float4 Y,float4 Z) {
    float xx=variance.x+cov.x;
    float yy=variance.y+cov.y;
    float xy=cov.z;
    float det=max(1e-14,xx*yy-xy*xy);
    float4 den=max(1e-14,yy*X*X+xx*Y*Y-2*xy*X*Y+det*Z*Z);
    float4 w=select(Z>0,1.0/den,0.0);
    return .25*det*sqrt(det)*dot(w,w)/PI;
}
float3 stratumNormal(float3 m, float3 n, float3 t, float3 b, float signZ, float strength) {
    return unit(n*m.z+(m.x*t+m.y*b)*strength)*signZ;
}
// Transport the mean brush into each sampled tangent plane by the
// shortest rotation. At zero variance these coordinates reduce to
// grainAxes(h,n,brush), including oblique incidence. Projecting the
// brush onto h instead would change even a perfectly flat finish.
float3 stratumFrame(float3 n,float3 axis,float3 bitan,float3 h,Surface s) {
    if(s.brush.w<=0) return float3(dot(n,axis),dot(n,bitan),dot(n,h));
    float3 bisector=n+s.n;
    float3 local=h-n*(dot(h,bisector)/max(1e-6,dot(s.n,bisector)));
    return float3(grainAxes(local,s.n,s.brush),dot(n,h));
}
float3 sampleFootprint(uint sampleID,Surface s,Instance a,float3 normal,float4 tangent,float2 st,float2 du,float2 dv,bool front,float3 view,float3 source) {
    float3 n=unit(normal);
    float3 t=unit(tangent.xyz-n*dot(n,tangent.xyz));
    float3 b=cross(n,t)*tangent.w;
    float signZ=front?1:-1;
    // Isotropic lobes need only a common frame around the half vector.
    float3 h=unit(view+source);
    float3 axis=unit(cross(h,abs(h.z)<.8?float3(0,0,1):float3(1,0,0)));
    float3 bitan=cross(h,axis);
    float3 sum=0;
    const int dim=4;
    du/=dim; dv/=dim;

    // Voronoi of the D3D 4x sample pattern in a 4x4 grid. The four
    // stratum centers nearest each coverage test form one packet.
    // 0 0 0 1
    // 2 0 1 1
    // 2 2 3 1
    // 2 3 3 3
    uint cells = sampleID==0u ? 0x5210u : sampleID==1u ? 0xb763u :
                 sampleID==2u ? 0xc984u : 0xfedau;
    [loop] for (int step=0;step<4;++step) {
        int j=int((cells>>(4u*uint(step)))&15u);
        float2 uv=st+du*(float(j%dim)-.5*(dim-1))+dv*(float(j/dim)-.5*(dim-1));
        float2 x=du*.25,y=dv*.25;
        float3 p=stratumNormal(normalMap.SampleGrad(wrap,uv-x-y,du*.5,dv*.5).xyz*2-1,n,t,b,signZ,a.surface.z);
        float3 q=stratumNormal(normalMap.SampleGrad(wrap,uv+x-y,du*.5,dv*.5).xyz*2-1,n,t,b,signZ,a.surface.z);
        float3 r=stratumNormal(normalMap.SampleGrad(wrap,uv-x+y,du*.5,dv*.5).xyz*2-1,n,t,b,signZ,a.surface.z);
        float3 f=stratumNormal(normalMap.SampleGrad(wrap,uv+x+y,du*.5,dv*.5).xyz*2-1,n,t,b,signZ,a.surface.z);
        s.n=unit(p+q+r+f);
        s.rough=saturate(a.surface.x*orm.SampleGrad(wrap,uv,du,dv).g);
        s.brush=materialBrush(a.detail,s.n,t,tangent.w*signZ);
        float a2=square(square(max(.072,s.rough)));
        float stretch=max(1,s.brush.w*s.brush.w);
        float2 variance=a2*float2(stretch,1/stretch);
        float film=max(.00042,.35*a2);
        float3 k0=stratumFrame(p,axis,bitan,h,s);
        float3 k1=stratumFrame(q,axis,bitan,h,s);
        float3 k2=stratumFrame(r,axis,bitan,h,s);
        float3 k3=stratumFrame(f,axis,bitan,h,s);

        float4 X=float4(k0.x,k1.x,k2.x,k3.x);
        float4 Y=float4(k0.y,k1.y,k2.y,k3.y);
        float4 Z=float4(k0.z,k1.z,k2.z,k3.z);
        float4 dX=X-dot(X,float4(.25));
        float4 dY=Y-dot(Y,float4(.25));
        // Unnormalized second moments. The empirical coefficient
        // multiplies a sum of four terms rather than their mean.
        float3 cov=0.1*float3(dot(dX,dX),dot(dY,dY),dot(dX,dY));
        float2 pair=float2(projectedDistribution(variance,cov,X,Y,Z),projectedDistribution(float2(film),cov,X,Y,Z));
        sum+=brdf(s.base.rgb,s.rough,s.metal,s.n,view,source,a.detail.z,s.brush,true,pair);
    }
    return sum*.25;
}
