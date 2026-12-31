#pragma once
#include "../upscaling/cloud-inputs.hpp"
// Quality::openSky of the D3D12 Pipeline: what passes/open-sky.hpp needs of this API. The views of a frame share the images. Each
// view is a list of its own that ends before the next one begins, so none reads what another one writes. See docs/open-sky.md.

#include "../passes/open-sky.hpp"
#include "effects.hpp"
#include "pipeline.hpp"
#include "timing.hpp"
#include <array>
#include <filesystem>
#include <unordered_map>
#include <vector>

namespace engine::gpu::d3d12 {

class OpenSkyPass : public passes::sky::OpenSky<EffectContext> {
    using Shared = passes::sky::OpenSky<EffectContext>;

  public:
    UINT srv = 0; // Of the atlas in each view's heap.

    // `side`: texels along a tile of the atlas. `local`: the lower half of an atlas with a second one from
    // Quality::probeEnvironment, or empty. `backwards`: the scene has reversed depth.
    void create(EffectContext& shared, const std::filesystem::path& directory, std::initializer_list<unsigned> samples, unsigned side,
                std::span<const std::uint16_t> local, bool backwards) {
        effects = &shared;
        std::vector<Passes> scenes;
        for (const unsigned count : samples)
            scenes.push_back({{nullptr, count, backwards}, {nullptr, count, backwards}});
        Shared::create(shared, side, local, 1 + unsigned(maxTargets), scenes);
        for (const auto& program : detail::clouds::programs) // A game that forgot to stage them hears it now, not with its first cloud.
            if (std::string name = std::string(program.name) + ".dxil"; !std::filesystem::exists(directory / name))
                throw std::runtime_error("Missing or invalid DXIL file: " + name);
    }
    // The atlas that surfaces read while the sky is on.
    void views(ID3D12Device& gpu, const Descriptors& table) const {
        if (ready())
            gpu.CreateShaderResourceView(atlas().resource.Get(), nullptr, table.cpu(srv));
    }
    // A copy source after encode().
    [[nodiscard]] ID3D12Resource& shares() const { return *Shared::shares().resource.Get(); }
    // Compute programs and copies can read it after encode().
    [[nodiscard]] ID3D12Resource* shadow() const {
        const auto* map = Shared::shadow();
        return map ? map->resource.Get() : nullptr;
    }
    using CloudInputs = upscaling::CloudInputs<ID3D12Resource*, GpuAddress>;
    [[nodiscard]] CloudInputs cloudInputs() const {
        auto in = moving<CloudInputs>(*effects, [](const EffectContext::Source& source) { return source.resource.Get(); });
        const auto sky = frame(*effects);
        in.sky = in.active ? sky.resource->GetGPUVirtualAddress() + sky.offset : 0;
        return in;
    }

    // What this frame of a view has to do. After it scale() is known, and encode() must follow.
    void plan(unsigned slot, const render::OpenSky& sky, const render::Perspective& camera, Inputs in) {
        kept = work;
        next(*effects);
        Shared::plan(slot, sky, camera, in, [&] { return want(*effects); });
    }

    // The frame of plan() never reached the graphics card, and nothing is on its way any more. The sky goes on from the one before.
    void lost() {
        work = kept;
        Shared::lost();
    }

    // First in the frame of a view: whatever else reads the light of the sky comes after it. The caller binds its own
    // heap again.
    void encode(List& list) {
        prepare(*effects);
        EffectContext::Recorder recorder(list, *effects);
        record(*effects, recorder);
    }
    // The clear air of the view that encode() started, behind the froxels of `air`, which is open for unordered writes.
    // The caller binds its own heap again.
    void farAir(List& list, ID3D12Resource& air, const detail::AirTable& table) {
        EffectContext::Recorder recorder(list, *effects);
        constexpr auto open = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        Shared::farAir(*effects, recorder, {{&air}, open, open}, table);
    }
    // After the opaque draws, with the targets of the scene set. The caller binds its own heap and root signature again.
    void draw(List& list, GpuAddress scene, unsigned samples, bool reversed, bool plain) {
        EffectContext::Scene open{.list = list, .frame = scene};
        Shared::draw(*effects, open, samples, reversed, plain);
    }
    struct Scene {
        ID3D12Resource* depth = nullptr;                     // Written now. Left so.
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 2> colors{}; // Render targets now. Left so.
        GpuAddress frame = 0, air = 0;
        unsigned samples = 1;
        bool reversed = false;
    };
    // The clouds of this view, once its surfaces have written their depth. The viewport stays. The caller binds its own
    // targets, heap and root signature again. `owner`: the command slot, whose descriptors are free again.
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
    detail::SkyWork kept; // As it was when the frame was planned.
};

} // namespace engine::gpu::d3d12
