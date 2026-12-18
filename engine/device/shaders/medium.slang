// Mirrors engine/render/medium.hpp. Validate coefficients before submission.
// The cosine uses propagation directions, equivalently dot(viewRay,toLight).
float henyeyGreenstein(float cosine, float g) {
    float a=abs(g), k=1.-a;
    float d=k*k+2.*(a-g*clamp(cosine,-1.,1.));
    return k*(1.+a)/(12.566370614359172*d*sqrt(d));
}

// Directional irradiance -> radiance per metre. Sum over incident lights
// before integrating the segment once with its total extinction.
float3 singleScatter(float3 irradiance, float opticalDepth, float extinction,
                     float albedo, float cosine, float g) {
    return irradiance*(exp(-opticalDepth)*henyeyGreenstein(cosine,g)*albedo*extinction);
}

// Projected log-index gradient per metre -> tangent-space displacement.
float2 refractiveStep(float2 projectedGradient, float distanceToSample,
                      float distanceToSurface, float stepMetres) {
    return projectedGradient*((1.-distanceToSample/distanceToSurface)*stepMetres);
}

// Positive linear view depth with zero for empty pixels.
float refractionWeight(float centerDepth, float tapDepth, float tolerance) {
    if(centerDepth<=0. || tapDepth<=0.) return 0.;
    return 1.-smoothstep(.5*tolerance,tolerance,abs(tapDepth-centerDepth));
}
