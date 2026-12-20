// Include after defining float fieldHeight(float2 xz). Find a downward
// crossing along a bounded ray. Narrow features need enough coarse taps.
bool fieldHeightHit(FieldRay ray,float2 range,int taps,int refinements,out float travel) {
    float a=max(0.,range.x), end=min(ray.limit,range.y);
    travel=end;
    if(a>=end || taps<1) return false;
    float start=a,spacing=(end-a)/float(taps);
    [loop] for(int i=1;i<=taps;++i) {
        float b=min(end,start+float(i)*spacing);
        float3 p=ray.origin+b*ray.direction;
        if(p.y<=fieldHeight(p.xz)) {
            [loop] for(int j=0;j<refinements;++j) {
                float s=.5*(a+b);
                float3 v=ray.origin+s*ray.direction;
                if(v.y>fieldHeight(v.xz)) a=s;
                else b=s;
            }
            travel=b;
            return true;
        }
        a=b;
    }
    return false;
}
float3 fieldHeightNormal(float2 p,float dx) {
    float2 x=float2(dx,0.),z=x.yx;
    return normalize(float3(fieldHeight(p-x)-fieldHeight(p+x),2.*dx,
                            fieldHeight(p-z)-fieldHeight(p+z)));
}
