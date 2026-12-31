#pragma once
// Quality::virtualGeometry on WebGPU. What picks the clusters of a frame: ../passes/clusters.hpp.

#include "effects.hpp"
#include "../passes/clusters.hpp"
#include <algorithm>

namespace engine::webgpu {

struct ClusterPass : gpu::passes::selection::ClusterPass<EffectContext> {
    // Bytes of one buffer.
    static std::uint64_t most(const wgpu::Limits& limits) { return std::min(limits.maxStorageBufferBindingSize, limits.maxBufferSize) & ~std::uint64_t(15); }
};

// What a reason calls the buffer that the browser refused: the label that a capture of the graphics card shows.
constexpr const char* shortOfClusters(gpu::passes::visibility::Short what) {
    using enum gpu::passes::visibility::Short;
    return what == lists      ? "The graphics card has too little free memory for clusters (Virtual geometry)"
           : what == readback ? "The graphics card has too little free memory for clusters (Readback)"
           : what == depth    ? "The graphics card has too little free memory for clusters (Depth bounds)"
                              : nullptr;
}
constexpr const char* shortOfCulling(gpu::passes::visibility::Short what) {
    using enum gpu::passes::visibility::Short;
    return what == lists      ? "The graphics card has too little free memory for occlusion culling (Occlusion culling)"
           : what == readback ? "The graphics card has too little free memory for occlusion culling (Readback)"
           : what == depth    ? "The graphics card has too little free memory for occlusion culling (Depth bounds)"
                              : nullptr;
}

} // namespace engine::webgpu
