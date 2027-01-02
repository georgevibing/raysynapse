// Path integral of an exponential density, unit density at the reference height.
// Positions, falloff and reference height must share the same length units.
// The lower endpoint formulation stays finite on steep descents.
float columnLength(float3 a, float3 b, float reference, float height) {
    float z = abs(a.y - b.y)/height;
    float mean = z < .01 ? 1. - .5*z + z*z/6. : (1.-exp(-z))/max(.01,z);
    return distance(a,b)*exp(clamp((reference-min(a.y,b.y))/height,-50.,8.))*mean;
}
