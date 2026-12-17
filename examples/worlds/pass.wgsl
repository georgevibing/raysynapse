struct RayFrame {
    vp: mat4x4f,
    inverseVP: mat4x4f,
    previousVP: mat4x4f,
    screen: vec4f,
    eyeTime: vec4f,
}
@group(0) @binding(0) var<uniform> rsFrame: RayFrame;

@vertex fn rsVertex(@builtin(vertex_index) index: u32) -> @builtin(position) vec4f {
    let uv = vec2f(f32((index << 1u) & 2u), f32(index & 2u));
    return vec4f(uv * 2.0 - 1.0, 0.0, 1.0);
}

@fragment fn rsFragment(@builtin(position) p: vec4f) -> @location(0) vec4f {
    let ndc = (p.xy * rsFrame.screen.zw - 0.5) * vec2f(2, -2);
    // Subtract in homogeneous space to keep long focal distances stable.
    let point = rsFrame.inverseVP * vec4f(ndc, 1, 1);
    let eye = rsFrame.eyeTime.xyz;
    let direction = normalize(point.xyz - eye * point.w);
    return vec4f(world(eye, direction, rsFrame.eyeTime.w, p.xy), 1.0);
}
