#pragma once
// Quality::virtualGeometry on WebGPU. Cluster selection: ../passes/clusters.hpp.

#include "effects.hpp"
#include "../passes/clusters.hpp"
#include <algorithm>

namespace raysynapse::webgpu {

struct ClusterPass : gpu::passes::selection::ClusterPass<EffectContext> {
    // Maximum size of one buffer in bytes.
    static std::uint64_t most(const wgpu::Limits& limits) { return std::min(limits.maxStorageBufferBindingSize, limits.maxBufferSize) & ~std::uint64_t(15); }
};

// Maps a failed allocation to the label of its buffer, as shown in a GPU capture.
constexpr const char* shortOfClusters(gpu::passes::visibility::Short what) {
    using enum gpu::passes::visibility::Short;
    return what == lists      ? "The GPU has too little free memory for clusters (Virtual geometry)"
           : what == readback ? "The GPU has too little free memory for clusters (Readback)"
           : what == depth    ? "The GPU has too little free memory for clusters (Depth bounds)"
                              : nullptr;
}
constexpr const char* shortOfCulling(gpu::passes::visibility::Short what) {
    using enum gpu::passes::visibility::Short;
    return what == lists      ? "The GPU has too little free memory for occlusion culling (Occlusion culling)"
           : what == readback ? "The GPU has too little free memory for occlusion culling (Readback)"
           : what == depth    ? "The GPU has too little free memory for occlusion culling (Depth bounds)"
                              : nullptr;
}

} // namespace raysynapse::webgpu
