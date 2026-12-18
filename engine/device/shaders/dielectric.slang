#ifndef ENGINE_DIELECTRIC_SLANG
#define ENGINE_DIELECTRIC_SLANG

// Unpolarised, lossless interface. The normal faces the incident medium.
// eta is n_incident / n_transmitted. Both indices must be positive.
float dielectricReflectance(float cosIncident, float eta) {
    if (eta == 1.) return 0.;
    float c = saturate(cosIncident);
    float t2 = 1.-eta*eta*(1.-c*c);
    if (t2 <= 0.) return 1.;
    float t = sqrt(t2);
    float s = (eta*c-t)/(eta*c+t);
    float p = (c-eta*t)/(c+eta*t);
    return .5*(s*s+p*p);
}

// A unit normal and signed plane constant in dot(normal, point) = distance.
float3 reflectPoint(float3 point, float3 normal, float distance) {
    return point - 2.*(dot(point,normal)-distance)*normal;
}
#endif
