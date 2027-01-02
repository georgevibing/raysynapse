#pragma once
// Copy of the opaque scene for transmissive materials (Quality::lobes) and for host shaders that read behind their
// surface. The window and every render target share it at the size of the largest view. Views are recorded in order on
// one queue, so sharing is safe.
#include "../passes/scene-copy.hpp"
#include "effects.hpp"
#include <algorithm>

namespace raysynapse::gpu::d3d12 {
struct SceneColour {
    using Copy = passes::transparency::SceneCopy<EffectContext>;
    static constexpr UINT VIEWS = 2; // All mips of the picture, then the distance for shaders that read behind their surface.
    Copy::Picture picture;
    UINT srv = 0;        // First shader-visible descriptor.
    bool seeing = false; // A shader reads behind its surface.

    [[nodiscard]] bool fits(UINT w, UINT h) const { return picture && w <= picture.size.width && h <= picture.size.height; }
    [[nodiscard]] rhi::Extent grown(UINT w, UINT h) const { return {std::max(w, picture.size.width), std::max(h, picture.size.height)}; }
    [[nodiscard]] UINT64 bytes(rhi::Extent size) const { return Copy::bytes(size, seeing); }
    // Build the replacement before draining the queue, so a failure leaves the live image and descriptors intact.
    [[nodiscard]] Copy::Picture prepare(EffectContext& effects, UINT w, UINT h) const { return Copy::picture(effects, grown(w, h), seeing); }
    void views(Context& context, const Descriptors& table) const {
        context.gpu->CreateShaderResourceView(picture.colour.resource.Get(), nullptr, table.cpu(srv));
        if (seeing)
            context.gpu->CreateShaderResourceView(picture.distance.resource.Get(), nullptr, table.cpu(srv + 1));
    }
};
} // namespace raysynapse::gpu::d3d12
