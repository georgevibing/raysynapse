#pragma once

// Offscreen views for the HDR Pipeline. Header only. The Pipeline creates the
// images because their layouts depend on its quality settings.

#include "scene-pass.hpp"
#include "lobes.hpp"
#include "reflections.hpp"
#include "../hud.hpp"
#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace engine::webgpu {

// Two buffers alternate with the HDR histories. The lock occupies one uint2 per
// output pixel. The larger technique appends four uint2 colour/depth records.
struct TemporalBuffers {
    std::array<wgpu::Buffer, 2> fields;
    std::uint64_t bytes = 0; // Both buffers.
    bool supersampled = false;
    void destroy() const {
        for (const auto& field : fields)
            if (field)
                field.Destroy();
    }
};

// Everything one view writes before its display image. The window owns one set
// and each render target another, so temporal history never crosses views.
struct ViewImages {
    Image hdr, motion, depth;
    std::array<Image, 2> history;
    TemporalBuffers temporal;
    std::array<wgpu::BindGroup, 2> resolve; // Indexed by write, reads the other history.
    std::array<wgpu::Buffer, 2> frames;     // The constants each of those reads.
    ReflectionImages reflect;               // Quality::screenReflections only.
    unsigned write = 0;
    std::shared_ptr<SceneColour> colour; // Quality::lobes only.

    // All but the depth, the reflections and the temporal buffers, once a new set takes over.
    void retire(const Device& gpu) const {
        for (const auto* item : {&hdr, &motion, &history[0], &history[1]})
            gpu.retire(item->texture);
        for (const auto& own : frames)
            gpu.retire(own);
        if (colour) {
            gpu.retire(colour->image.texture);
            for (const auto& limit : colour->limits)
                gpu.retire(limit);
        }
    }
};

struct DisplayTarget {
    gpu::RenderTarget shape;
    wgpu::Texture texture;
    wgpu::TextureView view, albedo; // unorm for the resolve and HUD, sRGB for scene materials
    ViewImages scene;

    // Submitted work keeps its storage until it completes. Call only once no
    // bind group that can still be submitted refers to these images.
    void destroy() const {
        for (const auto& item : {texture, scene.hdr.texture, scene.motion.texture, scene.depth.texture,
                                 scene.history[0].texture, scene.history[1].texture})
            if (item)
                item.Destroy();
        for (const auto& own : scene.frames)
            if (own)
                own.Destroy();
        if (scene.colour) {
            scene.colour->image.texture.Destroy();
            for (const auto& limit : scene.colour->limits)
                limit.Destroy();
        }
        scene.reflect.destroy();
        scene.temporal.destroy();
    }
};

struct DisplayTargets {
    std::vector<DisplayTarget> items;
    std::vector<uint8_t> rendered;        // Nonzero once drawn, in target order.
    std::vector<SurfaceMaterial> monitor; // Scene materials showing feeds. Empty without feeds.
    unsigned recorded = 0;                // Views submitted since the last window frame.
};

// Fits three 1920 x 1080 views at four samples without optional effects. Window images are separate.
inline constexpr uint64_t maxTargetBytes = uint64_t(768) << 20;

// Two RGBA16F attachments and D32 per sample, two RGBA16F histories and BGRA8.
constexpr uint64_t targetBytes(const gpu::RenderTarget& target, unsigned samples, bool reflections) {
    const auto base = uint64_t(target.width) * target.height * (uint64_t(samples) * (8 + 8 + 4) + 2 * 8 + 4);
    return base + (reflections ? gpu::detail::reflectionBytes(target.width, target.height) : 0);
}

// Call after detail::validateTargets, which bounds every extent.
inline uint64_t validateTargetMemory(std::span<const gpu::RenderTarget> targets, unsigned samples, bool reflections) {
    uint64_t bytes = 0;
    for (const auto& target : targets)
        bytes += targetBytes(target, samples, reflections);
    if (bytes > maxTargetBytes)
        throw std::length_error("HDR render targets exceed 768 MiB. Reduce their size, count or samples");
    return maxTargetBytes - bytes;
}

// Show feeds on their materials for the lifetime of the scope, including when
// recording throws. Without feeds it does nothing.
class FeedScope {
    std::vector<SurfaceMaterial>*scene = nullptr, *feeds = nullptr;

  public:
    FeedScope(std::vector<SurfaceMaterial>& materials, std::vector<SurfaceMaterial>& monitor, bool enabled) {
        if (!enabled || monitor.empty())
            return;
        scene = &materials;
        feeds = &monitor;
        scene->swap(*feeds);
    }
    ~FeedScope() {
        if (scene)
            scene->swap(*feeds);
    }
    FeedScope(const FeedScope&) = delete;
    FeedScope& operator=(const FeedScope&) = delete;
};
} // namespace engine::webgpu
