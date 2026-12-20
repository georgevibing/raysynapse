// Analytic control. Count steps, distinct control offsets and time inputs
// on a 257-record dispatch (the final workgroup has just one live lane).
#ifdef FIELD_STEP
float4 fieldStep(uint i,uint step,uint steps) {
    return fieldRead(i)+float4(1.,float(step+1),fieldInput(0).x,float(i==256u));
}
#else
bool fieldShade(FieldRay ray,inout float3 radiance) {
    // Preserve foreground. The first 32 pixels of row 0 test interface math.
    if(ray.limit<1.e7) return false;
    if(ray.pixel.y<32. && ray.pixel.x<32.) {
        radiance=float3(dielectricFresnel(1.,1.5),dielectricFresnel(.5,1./1.5),
                        mediumRadiance(float3(1),float3(0),float3(1),1.).x);
        return true;
    }
    float4 v=fieldRead(256u);
    radiance=float3(v.x/60.,v.y/180.,v.z/5.);
    if(v.x!=v.w) radiance=float3(10,0,10);
    return true;
}
#endif
