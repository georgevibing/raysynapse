#pragma once
// The copy of the solid scene for transmissive materials (Quality::lobes) and for host shaders that look behind
// their surface. The window and every render target share its picture, which grows to the largest view. Views are
// recorded in order on one queue, so they can share it.
#include "../passes/scene-copy.hpp"
#include "effects.hpp"
#include <algorithm>

namespace engine::gpu::d3d12 {
struct SceneColour {
    using Copy = passes::transparency::SceneCopy<EffectContext>;
    static constexpr UINT VIEWS = 2; // All levels of the picture, then its distance for a shader that looks behind.
    Copy copy;
    Copy::Picture picture;
    UINT srv = 0;        // First shader-visible descriptor.
    bool seeing = false; // Some shader looks behind its surface.

    [[nodiscard]] bool fits(UINT w, UINT h) const { return picture && w <= picture.size.width && h <= picture.size.height; }
    // Build the replacement before draining the queue, so a failure leaves the live image and descriptors intact.
    [[nodiscard]] Copy::Picture prepare(EffectContext& effects, UINT w, UINT h) const {
        return Copy::picture(effects, {std::max(w, picture.size.width), std::max(h, picture.size.height)}, seeing);
    }
    void views(Context& context, const Descriptors& table) const {
        context.gpu->CreateShaderResourceView(picture.colour.resource.Get(), nullptr, table.cpu(srv));
        if (seeing)
            context.gpu->CreateShaderResourceView(picture.distance.resource.Get(), nullptr, table.cpu(srv + 1));
    }
};
} // namespace engine::gpu::d3d12
