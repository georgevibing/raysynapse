// Both targets are UNORM. Apply display encoding exactly once.
float3 toDisplay(float3 linear) {
    linear=max(0,linear);
    float3 mapped=linear/(1+linear);
    return select(mapped<=.0031308,12.92*mapped,1.055*pow(mapped,1/2.4)-.055);
}
