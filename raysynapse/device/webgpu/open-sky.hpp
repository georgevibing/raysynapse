#pragma once
// WebGPU part of Quality::openSky: the interface between the Pipeline and passes/open-sky.hpp. Each view is one
// submission, so queue writes stay ordered with the passes that read them and the views share their tables. See
// docs/open-sky.md.

#include "effects.hpp"
#include "parts.hpp"
#include "scene-pass.hpp"
#include "../passes/open-sky.hpp"
#include "timing.hpp"
#include <array>
#include <vector>

namespace raysynapse::webgpu {

class OpenSkyPass final : public OpenSkyPart {
  public:
    // `side`: texels per atlas tile. `local`: the lower half of an atlas with a second environment from
    // Quality::probeEnvironment, or empty. `backwards`: the scene uses reversed depth.
    void create(EffectContext& shared, const wgpu::BindGroupLayout& scene, std::initializer_list<unsigned> samples, unsigned side,
                std::span<const std::uint16_t> local, bool backwards) override {
        effects = &shared;
        std::vector<Tables::Passes> scenes;
        for (const unsigned count : samples)
            scenes.push_back({{scene, count, backwards}, {scene, count, backwards}});
        tables.create(shared, side, local, 1 + unsigned(gpu::maxTargets), scenes);
    }
    // Environment atlas sampled by surfaces while the sky is enabled.
    [[nodiscard]] const wgpu::TextureView& atlas() const override { return tables.atlas().view; }
    // Sky lighting in elements of 16 bytes: four probe coefficients in atlas units, then the mean radiance in scene
    // units, without and with the ambient scale of fog.
    [[nodiscard]] const wgpu::Buffer& shares() const override { return tables.shares().buffer; }
    // Exposure scale of the atlas values.
    [[nodiscard]] float scale() const override { return tables.scale(); }
    [[nodiscard]] std::uint64_t memory() const override { return tables.memory(); }
    // Ambient light of the current flash at the camera, for particles. Fog, smoke and haze read it from shares().
    [[nodiscard]] glm::vec3 lightning() const override { return tables.lightning(); }
    // A storm in the sky can flash at any time.
    [[nodiscard]] bool mayFlash() const override { return tables.mayFlash(); }
    // The lightning channel below the cloud.
    [[nodiscard]] gpu::detail::FlashHead strike() const override { return tables.strike(); }
    // Cloud shadow map in the layout read by fog.slang, or null without clouds.
    [[nodiscard]] wgpu::Buffer shadow() const override {
        const auto* map = tables.shadow();
        return map ? map->buffer : wgpu::Buffer{};
    }
    // This view has its own cloud images, which over() draws after its surfaces.
    [[nodiscard]] bool marched() const override { return tables.marched(); }
    [[nodiscard]] glm::vec2 carried() const override { return tables.carried(); }
    // Clouds are displayed, including ones that are fading out.
    [[nodiscard]] bool cloudy() const override { return tables.cloudy(); }
    // Clouds were requested and their programs are not ready yet.
    [[nodiscard]] bool waits() const override { return tables.waits(); }
    [[nodiscard]] bool arrives(unsigned slot) const override { return tables.arrives(slot); }
    [[nodiscard]] std::string fault() const override { return tables.fault(); }
    [[nodiscard]] unsigned age() const override { return tables.age(); }
    [[nodiscard]] CloudInputs cloudInputs() const override {
        auto in = tables.moving<CloudInputs>(*effects, std::identity());
        if (in.active)
            in.sky = tables.frame(*effects);
        return in;
    }
    void submitted() noexcept override { tables.submitted(); }
    void lost() noexcept override { tables.lost(); }
    void release(unsigned slot) override { tables.release(slot); }

    // Plans the frame of a view. Afterwards scale() is valid, and prepare() and record() must follow.
    void plan(unsigned slot, const render::OpenSky& sky, const render::Perspective& camera, Inputs in) override {
        tables.plan(*effects, slot, sky, camera, in, [&] { return tables.want(*effects); });
    }
    // Call first in the frame of a view, before anything reads the sky lighting.
    void prepare(EffectContext& shared) override { tables.prepare(shared); }
    void record(EffectContext& shared, EffectContext::Recorder& recorder) override { tables.record(shared, recorder); }
    // Records the clear air of the view started by record(), stored behind the froxels of `air`.
    void farAir(EffectContext& shared, EffectContext::Recorder& recorder, const EffectContext::Lent& air, const gpu::detail::AirTable& table) override {
        tables.farAir(shared, recorder, air, table);
    }
    // Call after the opaque draws with the scene group bound. Later draws rebind their material maps. `plain`: a view
    // without its own cloud images, such as a mirror, shows the sky panorama.
    void draw(const wgpu::RenderPassEncoder& pass, unsigned samples, bool reversed, bool plain) override {
        EffectContext::Scene open{pass};
        tables.draw(*effects, open, samples, reversed, plain);
    }
    // Draws the clouds of this view after its surfaces have written `depth`. `scene`: bind group 0 of the scene.
    void over(const wgpu::CommandEncoder& encoder, const wgpu::BindGroup& scene, const wgpu::TextureView& colour, const wgpu::TextureView& motion,
              const wgpu::TextureView& depth, glm::uvec2 size, unsigned samples, bool reversed) override {
        EffectContext::Recorder recorder(encoder);
        tables.march(*effects, recorder, {.view = depth});
        std::array colors{attachment(colour, true), attachment(motion, true)};
        const wgpu::RenderPassDepthStencilAttachment surfaces{.view = depth, .depthClearValue = 0, .depthReadOnly = true}; // Unused, but must be finite.
        const wgpu::RenderPassDescriptor desc{.label = "Clouds over the view", .colorAttachmentCount = colors.size(), .colorAttachments = colors.data(),
                                              .depthStencilAttachment = &surfaces};
        auto pass = beginPass(encoder, desc);
        pass.SetViewport(0, 0, float(size.x), float(size.y), 0, 1);
        pass.SetBindGroup(0, scene);
        EffectContext::Scene open{pass};
        tables.lay(*effects, open, {.view = depth}, samples, reversed);
        pass.End();
    }

  private:
    using Tables = gpu::passes::sky::OpenSky<EffectContext>;
    EffectContext* effects = nullptr;
    Tables tables;
};

} // namespace raysynapse::webgpu
