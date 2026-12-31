#pragma once
// Quality::openSky of the WebGPU Pipeline: what passes/open-sky.hpp needs of this API. Each view is one submission, so queue writes
// stay ordered with the passes that read them and the views share their tables. See docs/open-sky.md.

#include "effects.hpp"
#include "parts.hpp"
#include "scene-pass.hpp"
#include "../passes/open-sky.hpp"
#include "timing.hpp"
#include <array>
#include <vector>

namespace engine::webgpu {

class OpenSkyPass final : public OpenSkyPart {
  public:
    // `side`: texels along a tile of the atlas. `local`: the lower half of an atlas with a second one from
    // Quality::probeEnvironment, or empty. `backwards`: the scene has reversed depth.
    void create(EffectContext& shared, const wgpu::BindGroupLayout& scene, std::initializer_list<unsigned> samples, unsigned side,
                std::span<const std::uint16_t> local, bool backwards) override {
        effects = &shared;
        std::vector<Tables::Passes> scenes;
        for (const unsigned count : samples)
            scenes.push_back({{scene, count, backwards}, {scene, count, backwards}});
        tables.create(shared, side, local, 1 + unsigned(gpu::maxTargets), scenes);
    }
    // The atlas that surfaces read while the sky is on.
    [[nodiscard]] const wgpu::TextureView& atlas() const override { return tables.atlas().view; }
    // The light of the sky for others, in elements of 16 bytes: four values for probes in the unit of the atlas, then
    // the light from everywhere in the unit of the scene, plain and for fog.
    [[nodiscard]] const wgpu::Buffer& shares() const override { return tables.shares().buffer; }
    // The atlas holds light times this.
    [[nodiscard]] float scale() const override { return tables.scale(); }
    [[nodiscard]] std::uint64_t memory() const override { return tables.memory(); }
    // The light of a flash at this moment around the camera, from everywhere, for drops. Fog, smoke and haze have it in shares().
    [[nodiscard]] glm::vec3 lightning() const override { return tables.lightning(); }
    // A bolt may strike at any moment.
    [[nodiscard]] bool mayFlash() const override { return tables.mayFlash(); }
    // The channel of a bolt below the cloud.
    [[nodiscard]] gpu::detail::FlashHead strike() const override { return tables.strike(); }
    // The map of what the clouds leave of the sun, as fog.slang reads it, or nothing without clouds.
    [[nodiscard]] wgpu::Buffer shadow() const override {
        const auto* map = tables.shadow();
        return map ? map->buffer : wgpu::Buffer{};
    }
    // This view has clouds of its own, which over() draws after its surfaces.
    [[nodiscard]] bool marched() const override { return tables.marched(); }
    [[nodiscard]] glm::vec2 carried() const override { return tables.carried(); }
    // Clouds are in the picture, also those that the game took away a moment ago.
    [[nodiscard]] bool cloudy() const override { return tables.cloudy(); }
    // Clouds are wanted, and what draws them is still on its way.
    [[nodiscard]] bool waits() const override { return tables.waits(); }
    [[nodiscard]] bool arrives(unsigned slot) const override { return recovery.arrives(slot) || tables.arrives(slot); }
    [[nodiscard]] std::string fault() const override { return tables.fault(); }
    [[nodiscard]] unsigned age() const override { return recovery.rebuild ? 0 : tables.age(); }
    [[nodiscard]] CloudInputs cloudInputs() const override {
        auto in = tables.moving<CloudInputs>(*effects, [](const EffectContext::Source& source) { return source.view; });
        const auto sky = tables.frame(*effects);
        if (in.active)
            in.sky = {.binding = 0, .buffer = sky.buffer, .offset = sky.offset, .size = sky.bytes};
        return in;
    }
    // No allocation on the exception path. The next view rebuilds the
    // scattering tables, atlas and cloud histories on the existing device.
    void abandon() noexcept override { recovery.abandon(); }
    void release(unsigned slot) override { tables.release(slot); }

    // What this frame of a view has to do. After it scale() is known, and encode() must follow.
    void plan(unsigned slot, const render::OpenSky& sky, const render::Perspective& camera, Inputs in) override {
        if (recovery.rebuild)
            tables.lost();
        else
            tables.next(*effects);
        recovery.prepare(slot, tables.work, in, tables.newest, tables.blank);
        tables.plan(slot, sky, camera, in, [&] { return tables.want(*effects); });
    }
    // First in the frame of a view: whatever else reads the light of the sky comes after it.
    void encode(const wgpu::CommandEncoder& encoder) override {
        tables.prepare(*effects);
        EffectContext::Recorder recorder(encoder);
        tables.record(*effects, recorder);
    }
    // The clear air of the view that encode() started, behind the froxels of `air`.
    void farAir(const wgpu::CommandEncoder& encoder, const wgpu::Buffer& air, const gpu::detail::AirTable& table) override {
        EffectContext::Recorder recorder(encoder);
        tables.farAir(*effects, recorder, {{.buffer = air}}, table);
    }
    // After the opaque draws, with the scene's group set. Later draws bind their own maps again. `plain`: a view that
    // has no clouds of its own, such as the one in a mirror, shows those of the whole sky.
    void draw(const wgpu::RenderPassEncoder& pass, unsigned samples, bool reversed, bool plain) override {
        EffectContext::Scene open{pass};
        tables.draw(*effects, open, samples, reversed, plain);
    }
    // The clouds of this view, once its surfaces have written `depth`. `scene`: the group of the scene.
    void over(const wgpu::CommandEncoder& encoder, const wgpu::BindGroup& scene, const wgpu::TextureView& colour, const wgpu::TextureView& motion,
              const wgpu::TextureView& depth, glm::uvec2 size, unsigned samples, bool reversed) override {
        EffectContext::Recorder recorder(encoder);
        tables.march(*effects, recorder, {.view = depth});
        std::array colors{attachment(colour, true), attachment(motion, true)};
        const wgpu::RenderPassDepthStencilAttachment surfaces{.view = depth, .depthClearValue = 0, .depthReadOnly = true}; // The value is unused, but must be finite.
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
    gpu::passes::sky::Recovery<1 + gpu::maxTargets> recovery;
};

} // namespace engine::webgpu
