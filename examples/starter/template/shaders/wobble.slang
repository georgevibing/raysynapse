// Pushes the surface in and out along its normal in rings that climb the model.
// parameters: x = reach in metres, y = rings per metre, z = rings per second.
// Declare the reach as Material::displacement, so culling and shadows include it.
// Runs after the pose, in the camera, shadow and motion passes. Picking uses the rest shape.
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    float phase = 6.2831853 * (i.position.y * i.parameters.y - i.time * i.parameters.z);
    float push = i.parameters.x * (.5 + .5 * sin(phase));
    // The push changes with height, so the normal leans by the slope of the push.
    float3 slope = float3(0, i.parameters.x * .5 * cos(phase) * 6.2831853 * i.parameters.y, 0);
    v.position += v.normal * push;
    v.normal = normalize(v.normal - (slope - v.normal * dot(v.normal, slope)));
    v.tangent = normalize(v.tangent - v.normal * dot(v.normal, v.tangent));
}

void materialSurface(MaterialInput i, inout MaterialSurface s) {}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
