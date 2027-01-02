#ifndef RAYSYNAPSE_DIELECTRIC_SLANG
#define RAYSYNAPSE_DIELECTRIC_SLANG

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
// n is the transmitted / incident index ratio. Includes internal reflection.
float dielectricFresnel(float c,float n) {
    c=saturate(c);
    if(n==1.) return 0.;
    float t2=1.-(1.-c*c)/(n*n);
    if(t2<=0.) return 1.;
    float transmitted=sqrt(t2);
    float rs=(c-n*transmitted)/(c+n*transmitted);
    float rp=(n*c-transmitted)/(n*c+transmitted);
    return .5*(rs*rs+rp*rp);
}
float3 mediumRadiance(float3 background,float3 scatter,float3 extinction,float distance) {
    return lerp(scatter,background,exp(-max(0.,extinction)*max(0.,distance)));
}
#endif
