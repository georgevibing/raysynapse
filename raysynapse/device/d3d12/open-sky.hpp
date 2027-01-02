#pragma once
#include "../upscaling/cloud-inputs.hpp"
// Quality::openSky of the D3D12 Pipeline: the D3D12 parts of passes/open-sky.hpp. The views of a frame share its images.
// Each view has a command list of its own, and the lists execute in order, so no view overwrites what another one still
// reads. See docs/open-sky.md.

#include "../passes/open-sky.hpp"
#include "effects.hpp"
#include "pipeline.hpp"
#include "timing.hpp"
#include <array>
#include <filesystem>
#include <functional>
#include <unordered_map>
#include <vector>

namespace raysynapse::gpu::d3d12 {

class OpenSkyPass : public passes::sky::OpenSky<EffectContext> {
    using Shared = passes::sky::OpenSky<EffectContext>;

  public:
    UINT srv = 0; // First atlas descriptor in the heap of each view.

    // `side`: texels along a tile of the atlas. `local`: lower half of an atlas with a second environment from
    // Quality::probeEnvironment, or empty. `backwards`: the scene uses reversed depth.
    void create(EffectContext& shared, const std::filesystem::path& directory, std::initializer_list<unsigned> samples, unsigned side,
                std::span<const std::uint16_t> local, bool backwards) {
        effects = &shared;
        std::vector<Passes> scenes;
        for (const unsigned count : samples)
            scenes.push_back({{nullptr, count, backwards}, {nullptr, count, backwards}});
        Shared::create(shared, side, local, 1 + unsigned(maxTargets), scenes);
        for (const auto& program : detail::clouds::programs) // Report missing shader files at creation, not at the first use of clouds.
            if (std::string name = std::string(program.name) + ".dxil"; !std::filesystem::exists(directory / name))
                throw std::runtime_error("The shader file " + name + " is missing. Stage the .dxil files of this build");
    }
    // The atlas that surfaces read while the sky is on.
    void views(ID3D12Device& gpu, const Descriptors& table) const {
        if (ready())
            gpu.CreateShaderResourceView(atlas().resource.Get(), nullptr, table.cpu(srv));
    }
    // In COPY_SOURCE after record().
    [[nodiscard]] ID3D12Resource& shares() const { return *Shared::shares().resource.Get(); }
    // Readable by compute shaders and copies after record().
    [[nodiscard]] ID3D12Resource* shadow() const {
        const auto* map = Shared::shadow();
        return map ? map->resource.Get() : nullptr;
    }
    using CloudInputs = upscaling::CloudInputs<EffectContext::Source, EffectContext::Source>;
    [[nodiscard]] CloudInputs cloudInputs() const {
        auto in = moving<CloudInputs>(*effects, std::identity());
        if (in.active)
            in.sky = frame(*effects);
        return in;
    }

    // Plans the work of this frame for a view. Afterwards scale() is valid, and prepare() and record() must follow.
    void plan(unsigned slot, const render::OpenSky& sky, const render::Perspective& camera, Inputs in) {
        Shared::plan(*effects, slot, sky, camera, in, [&] { return want(*effects); });
    }

    // After the opaque draws, with the targets of the scene set. The caller binds its own heap and root signature again.
    void draw(List& list, GpuAddress scene, unsigned samples, bool reversed, bool plain) {
        EffectContext::Scene open{.list = list, .frame = scene};
        Shared::draw(*effects, open, samples, reversed, plain);
    }
    struct Scene {
        ID3D12Resource* depth = nullptr;                     // In DEPTH_WRITE before and after.
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 2> colors{}; // In RENDER_TARGET before and after.
        GpuAddress frame = 0, air = 0;
        unsigned samples = 1;
        bool reversed = false;
    };
    // Draws the clouds of a view after its surfaces have written depth. Keeps the viewport. The caller sets its own
    // targets, heap and root signature again. `owner`: the command slot, which identifies the descriptors to reuse.
    void over(Context& context, List& list, const Scene& scene, const void* owner) {
        auto& surfaces = depths[owner];
        if (!surfaces.count())
            surfaces.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
        D3D12_DEPTH_STENCIL_VIEW_DESC dsv{DEPTH_FORMAT, scene.samples > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D,
                                          D3D12_DSV_FLAG_READ_ONLY_DEPTH, {}};
        const auto tested = surfaces.cpu(0);
        context.gpu->CreateDepthStencilView(scene.depth, &dsv, tested);
        constexpr auto reads = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_DEPTH_READ;
        const auto z = EffectContext::depth(*scene.depth);
        transition(list, *scene.depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, reads);
        {
            EffectContext::Recorder recorder(list, *effects);
            march(*effects, recorder, z);
        }
        const TimedPass pass(list, "Clouds over the view");
        list.OMSetRenderTargets(UINT(scene.colors.size()), scene.colors.data(), FALSE, &tested);
        EffectContext::Scene open{.list = list, .frame = scene.frame, .air = scene.air};
        lay(*effects, open, z, scene.samples, scene.reversed);
        transition(list, *scene.depth, reads, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    }

  private:
    EffectContext* effects = nullptr;
    std::unordered_map<const void*, Descriptors> depths;
};

} // namespace raysynapse::gpu::d3d12
