// Detail.xy holds an oriented tangent-space axis scaled by anisotropy.
// Rotate the brush in the mapped normal's plane. A degenerate tangent
// uses the isotropic response, including when a map bends the normal 90°.
float4 materialBrush(float4 detail, float3 n, float3 tangent, float handedness = 1) {
    float strength = saturate(length(detail.xy));
    float3 t = tangent - n * dot(n, tangent);
    if (strength < 1e-5 || dot(t, t) < 1e-10) return float4(0);
    t = normalize(t);
    float3 axis = normalize(t * detail.x + cross(n, t) * (handedness * detail.y));
    // Area-preserving roughness stretch, bounded for grazing angles.
    return float4(axis, rsqrt(1.0 - 0.9 * strength));
}
