// Pushes the model out from its vertical axis in rings that climb it.
// Works in the mesh's own units: looks.hpp divides metres by the model's scale.
// parameters: x = reach, y = rings per unit of height, z = rings per second,
//             w = core radius, inside which the push fades toward the axis.
// Declare the reach as Material::displacement, so culling and shadows include it.
//
// The offset depends only on the position. Vertices that share a position, such as the two
// sides of a hard edge or the seams between a model's parts, then move the same way and the
// surface stays closed. An offset along the normal or from the UV would tear those seams.
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {
    const float3 p = i.position;
    const float tau = 6.2831853;
    float phase = tau * (p.y * i.parameters.y - i.time * i.parameters.z);
    float h = i.parameters.x * (.5 + .5 * sin(phase));             // Push, 0 to reach.
    float dh = i.parameters.x * .5 * cos(phase) * tau * i.parameters.y; // Its slope along y.
    // Direction away from the axis, shorter than 1 and smooth through the core.
    float s = sqrt(dot(p.xz, p.xz) + i.parameters.w * i.parameters.w);
    float2 q = p.xz / s;
    v.position = p + float3(q.x, 0, q.y) * h;
    // Columns of the Jacobian of the move. A tangent moves with it. A normal moves with its
    // cofactor, the inverse transpose scaled by the determinant.
    float s3 = s * s * s, xz = -p.x * p.z / s3;
    float3 c0 = float3(1 + h * (1 / s - p.x * p.x / s3), 0, h * xz);
    float3 c1 = float3(q.x * dh, 1, q.y * dh);
    float3 c2 = float3(h * xz, 0, 1 + h * (1 / s - p.z * p.z / s3));
    float3 n = i.normal, t = i.tangent.xyz;
    v.normal = normalize(n.x * cross(c1, c2) + n.y * cross(c2, c0) + n.z * cross(c0, c1));
    float3 moved = c0 * t.x + c1 * t.y + c2 * t.z;
    v.tangent = normalize(moved - v.normal * dot(v.normal, moved));
}

void materialSurface(MaterialInput i, inout MaterialSurface s) {}

float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    return lit;
}
