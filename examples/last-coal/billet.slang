// Static grain coordinates shared by the gas boundary and the opaque
// surface. The projected point stays on the same fibre as height changes.
float3 fibreCoord(float3 p,float4 a,float4 b) {
    float3 axis=b.xyz-a.xyz;
    float span=length(axis);
    axis/=span;
    float x=dot(p-a.xyz,axis);
    float3 across=p-a.xyz-axis*x;
    float side=length(across);
    float3 radial=across*(a.w/max(.0001,side));
    float2 gap=float2(side-a.w,max(-x,x-span));
    float distance=min(0.,max(gap.x,gap.y))+length(max(0.,gap));
    return float3(x,dot(radial,float3(-axis.z,.51,axis.x)),distance);
}

float3 nearestFibre(float3 p,float4 a,float4 b,float4 c,float4 d,float4 e,float4 f) {
    float3 log0=fibreCoord(p,a,b);
    float3 log1=fibreCoord(p,c,d);
    float3 log2=fibreCoord(p,e,f);
    float3 lower=log0.z<log1.z ? log0 : log1;
    return lower.z<log2.z ? lower : log2;
}

// Long checks between charcoal plates, interrupted by transverse breaks.
// Use the broad envelope at grid resolution and open the fine cracks only
// in the surface shader. No rolling pattern painted onto the bark.
float2 ventPattern(float2 fibre) {
    float x=fibre.x,y=fibre.y;
    float bend=sin(72.*x+41.*y)+.41*sin(151.*x-53.*y);
    float lane=sin(184.*y+1.15*bend);
    float split=sin(79.*x+1.87*sin(48.*y+.46*bend));
    float vents=smoothstep(-.47,.76,.62*lane+.69*split+.31*sin(x*137.-y*53.));
    float check=min(abs(sin(y*431.+1.72*bend)),abs(sin(x*122.+1.71*lane+.85*split)));
    return float2(vents,check);
}
