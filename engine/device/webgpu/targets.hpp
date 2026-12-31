#pragma once

// Offscreen views for the HDR Pipeline. Header only. The Pipeline creates the
// images because their layouts depend on its quality settings.

#include "effects.hpp"
#include "scene-pass.hpp"
#include "reflections.hpp"
#include "../hud.hpp"
#include "../passes/scene-copy.hpp"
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

// The copy of the solid scene for transmissive materials (Quality::lobes) and for host shaders that look behind their
// surface, with the first groups of the scene programs that read it.
struct SceneColour {
    gpu::passes::transparency::SceneCopy<EffectContext>::Picture picture;
    // The transmissive pass's group 0, cached separately for each occlusion read buffer.
    struct Binding {
        unsigned generation{};
        wgpu::Buffer field;
        wgpu::BindGroup group;
    };
    std::array<Binding, 3> samples;
    std::array<std::array<Binding, 3>, 2> travel; // One group per feedback write and AO read pair.
    std::array<Binding, 3> seen;                  // For host shaders that look behind their surface.
    std::array<std::array<Binding, 3>, 2> glassSeen; // For glass whose host shader looks behind it too.
};

// Everything one view writes before its display image. The window owns one set
// and each render target another, so temporal history never crosses views.
struct ViewImages {
    Image hdr, motion, depth;
    std::array<Image, 2> history;
    TemporalBuffers temporal;
    std::array<wgpu::BindGroup, 2> resolve; // Indexed by write, reads the other history.
    std::array<wgpu::Buffer, 2> frames;     // The constants each of those reads.
    std::shared_ptr<ReflectionImages> reflect; // Quality::screenReflections only.
    unsigned write = 0;
    std::shared_ptr<SceneColour> colour; // Quality::lobes only.

    [[nodiscard]] wgpu::Texture reflected() const { return reflect ? reflect->trace.result.texture : wgpu::Texture{}; }
    [[nodiscard]] bool mirrored() const { return reflect && reflect->radiance.texture; }
    [[nodiscard]] std::uint64_t mirrorExtra() const { return reflect ? reflect->extraBytes : 0; }

    // All but the depth, the reflections and the temporal buffers, once a new set takes over.
    void retire(const Device& gpu) const {
        for (const auto* item : {&hdr, &motion, &history[0], &history[1]})
            gpu.retire(item->texture);
        for (const auto& own : frames)
            gpu.retire(own);
        if (colour)
            gpu.retire(colour->picture.colour.texture);
    }
};

struct DisplayTarget {
    gpu::RenderTarget shape;
    wgpu::Texture texture;
    wgpu::TextureView view, albedo; // unorm for the resolve and HUD, sRGB for scene materials
    ViewImages scene;

    // A profile replacement borrows the displayed picture until its new scene
    // images are accepted. Retiring that candidate must leave the picture live.
    void retire(const Device& gpu, bool picture) const {
        if (picture) gpu.retire(texture);
        scene.retire(gpu);
        gpu.retire(scene.depth.texture);
        for (const auto& field : scene.temporal.fields) gpu.retire(field);
        if (scene.colour) gpu.retire(scene.colour->picture.distance.texture);
        if (scene.reflect)
            scene.reflect->retire(gpu);
    }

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
        if (scene.colour)
            scene.colour->picture.colour.texture.Destroy();
        if (scene.reflect)
            scene.reflect->destroy();
        scene.temporal.destroy();
    }
};

struct DisplayTargets {
    std::vector<DisplayTarget> items;
    std::vector<uint8_t> rendered;        // Nonzero once drawn, in target order.
    std::vector<SurfaceMaterial> monitor; // Scene materials showing feeds. Empty without feeds.
    unsigned recorded = 0;                // Views submitted in this window frame.
    std::uint64_t frame = 0;
};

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
