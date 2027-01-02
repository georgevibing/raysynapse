// Unoccluded diffuse response of a single broad face at the receiving surface.
// Integrate the projected solid angle. Keep the closing arc when the face crosses the horizon.
float projectedArc(float3 a,float3 b,float3 n) {
    float3 c=cross(a,b);
    float inv=rsqrt(max(dot(a,a)*dot(b,b),1.e-30));
    float cosine=dot(a,b)*inv,x=saturate(abs(cosine));
    float ratio=((0.18136745691299438*x+1.321824550628662)*x+1.570796251296997)/(((0.039364248514175415*x+0.5565083622932434)*x+1.4781156778335571)*x+1.);
    float k=ratio*inv;
    if(cosine<0.) k=3.14159265*rsqrt(max(dot(c,c),1.e-30))-k;
    return dot(n,c)*k;
}
float3 panelReturn(uint base,float3 p,float3 n) {
    uint at=gridShape(base,lightSet[base+12u]),k=lightSet[at+19u];
    SurfaceBound box=gridBound(at);
    float3 r=box.radii();
    float4 emission=gridVector(at+20u);
    float3 axis=gridRGB(at+4u+4u*k);
    float side=dot(p-box.centre.xyz,axis);
    if(side*emission.w<0. || abs(side)<=r[k]) return 0.;
    float3 centre=box.centre.xyz+axis*(side>0.?r[k]:-r[k])-p;
    uint u=(k+1u)%3u,v=(k+2u)%3u;
    float3 x=r[u]*gridRGB(at+4u+4u*u),y=r[v]*gridRGB(at+4u+4u*v);
    float3 a=centre-x-y;
    float total=0.;
    float3 enter=0.,leave=0.;
    [unroll] for(uint j=0u;j<4u;++j) {
        float3 b=centre+(j<2u?x:-x)+((j==1u||j==2u)?y:-y);
        float h=dot(a,n),g=dot(b,n);
        if(h>0. && g>0.) total+=projectedArc(a,b,n);
        else if((h>0.)!=(g>0.)) {
            float3 cut=lerp(a,b,h/(h-g));
            if(h>0.) {
                leave=cut;
                total+=projectedArc(a,cut,n);
            } else {
                enter=cut;
                total+=projectedArc(cut,b,n);
            }
        }
        a=b;
    }
    total+=projectedArc(leave,enter,n);
    return emission.xyz*saturate(abs(total)/6.28318530718);
}
