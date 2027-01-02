// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <string_view>

namespace raysynapse::webgpu::depthShaders {
inline constexpr std::string_view opaque = "@fragment fn psDepth() {}";

// Match the camera's alpha multiplication and cutaway grain exactly. Only the
// optional upscaling fragment reads the bias from the last block of the frame.
template<bool biased>
inline constexpr auto cutouts = [] {
    constexpr std::string_view frame = R"(
struct Draw { transforms: array<vec4<f32>, 12>, base: vec4<f32>, emissive: vec4<f32>, surface: vec4<f32>, detail: vec4<f32> }
struct Frame { vp: mat4x4<f32>, others: array<vec4<f32>, 12>, eye: vec4<f32>, more: array<vec4<f32>, 31>, cutaways: array<vec4<f32>, 8>)";
    constexpr std::string_view tail = biased ? ", gap: array<vec4<f32>, 5>, spare: array<vec4<f32>, 3>" : "";
    constexpr std::string_view body = R"( }
@group(0) @binding(0) var<uniform> frame: Frame;
@group(0) @binding(1) var<storage, read> draws: array<Draw>;
@group(0) @binding(2) var wrap: sampler;
@group(1) @binding(0) var albedo: texture_2d<f32>;
fn gone(p: vec3<f32>) -> f32 {
    var most = 0.0;
    for (var k = 0u; k < 4u; k++) {
        let place = frame.cutaways[2u * k];
        let shape = frame.cutaways[2u * k + 1u];
        if (!(place.w > 0.0)) { break; }
        var gap: f32;
        var off: f32;
        if (all(vec3<f32>(frame.vp[0].w, frame.vp[1].w, frame.vp[2].w) == vec3<f32>(0.0))) {
            let z = vec3<f32>(frame.vp[0].z, frame.vp[1].z, frame.vp[2].z);
            let along = normalize(z / max(max(abs(z.x), abs(z.y)), max(abs(z.z), 1e-30)));
            gap = dot(place.xyz - p, along);
            off = length(place.xyz - p - along * gap);
        } else {
            let sight = place.xyz - frame.eye.xyz;
            let reach = max(length(sight), 1e-3);
            let ray = p - frame.eye.xyz;
            let at = dot(ray, sight) / reach;
            gap = reach - at;
            off = length(ray - sight * (at / reach)) * reach / max(at, 1e-3);
        }
        if (gap > shape.y && off < place.w) {
            let edge = clamp((place.w - off) / max(place.w * shape.x, 1e-4), 0.0, 1.0);
            let front = clamp((gap - shape.y) / max(shape.y, 0.05), 0.0, 1.0);
            most = max(most, shape.z * edge * edge * (3.0 - 2.0 * edge) * front);
        }
    }
    return most;
}
@fragment fn psDepth(@builtin(position) clip: vec4<f32>, @location(0) position: vec3<f32>, @location(2) uv: vec2<f32>, @location(4) color: vec4<f32>, @interpolate(flat) @location(5) id: u32) {
    let base = )";
    constexpr std::string_view fetch = biased ? "textureSampleBias(albedo, wrap, uv, frame.spare[0].x)"
                                              : "textureSample(albedo, wrap, uv)";
    constexpr std::string_view mask = R"( * color * draws[id].base;
    if (base.a < draws[id].surface.w) { discard; }
    if ((u32(abs(draws[id].emissive.w)) & 65536u) != 0u) {
        let pixel = floor(clip.xy);
        let share = gone(position);
        if (share > 0.0 && share > fract(52.9829189 * fract(0.06711056 * pixel.x + 0.00583715 * pixel.y) + frame.cutaways[1].w)) { discard; }
    }
})";
    std::array<char, frame.size() + tail.size() + body.size() + fetch.size() + mask.size() + 1> code{};
    auto out = code.begin();
    for (auto part : {frame, tail, body, fetch, mask})
        for (char c : part) *out++ = c;
    return code;
}();
} // namespace raysynapse::webgpu::depthShaders
