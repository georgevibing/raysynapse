#pragma once
#include "../upscaling/cloud-inputs.hpp"
// Quality::openSky of the D3D12 Pipeline: what draws the picture on the far plane, the clouds and lightning. All else is in
// passes/open-sky.hpp. The views of a frame share the images. Each view is a list of its own that ends before the next one
// begins, so none reads what another one writes. See docs/open-sky.md.

#include "../hud.hpp"
#include "../passes/open-sky.hpp"
#include "effects.hpp"
#include "geometry.hpp"
#include "pipeline.hpp"
#include "timing.hpp"
#include <array>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <future>
#include <memory>
#include <unordered_map>
#include <vector>

namespace engine::gpu::d3d12 {

class OpenSkyPass : public passes::sky::OpenSky<EffectContext> {
    using Tables = passes::sky::OpenSky<EffectContext>;

  public:
    static constexpr auto READS = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    UINT srv = 0; // Of the atlas in each view's heap.

    // `side`: texels along a tile of the atlas. `local`: the lower half of an atlas with a second one from
    // Quality::probeEnvironment, or empty. `backwards`: the scene has reversed depth.
    void create(Context& context, EffectContext& shared, const std::filesystem::path& directory, std::initializer_list<unsigned> samples, unsigned side,
                std::span<const std::uint16_t> local, bool backwards) {
        auto& gpu = *context.gpu.Get();
        effects = &shared;
        Tables::create(shared, side, local, 1 + unsigned(maxTargets));

        // The picture on the far plane, where nothing wrote depth. The stars are added to it.
        auto around = d3d12::sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
        around.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        const D3D12_DESCRIPTOR_RANGE pictures{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, SRVS, 1, 0, 0};
        D3D12_ROOT_PARAMETER reversed{};
        reversed.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        reversed.Constants = {1, 0, 1};
        const std::array sees{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), reversed, descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 2), table(pictures),
                              descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 3)};
        const std::array samplers{d3d12::sampler(1, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP), around};
        pictureRoot = signature(gpu, sees, samplers);
        const Shader vs(directory / "open-sky-vs.dxil"), ps(directory / "open-sky-ps.dxil"), starVs(directory / "open-sky-stars-vs.dxil"),
            starPs(directory / "open-sky-stars-ps.dxil");
        auto picture = screen(*pictureRoot.Get(), vs, ps), spots = screen(*pictureRoot.Get(), starVs, starPs);
        adding(spots);
        for (const unsigned count : samples)
            for (auto [desc, to] : {std::pair{&picture, &paints}, std::pair{&spots, &stars}}) {
                desc->SampleDesc.Count = count;
                desc->RasterizerState.MultisampleEnable = count > 1;
                (*to)[count == 4] = build(context, *desc);
            }
        // The clouds over all that, and lightning over them.
        auto air = descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 8);
        air.Descriptor.RegisterSpace = 1;
        const D3D12_DESCRIPTOR_RANGE clouded{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 5, 1, 0, 0}, held{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 1, 0, 0};
        const std::array lays{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), reversed, descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 2),
                              descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 3), table(clouded), air},
            casts{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), reversed, descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 2),
                  descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 3), table(held), descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 3)};
        overRoot = signature(gpu, lays, samplers);
        boltRoot = signature(gpu, casts, samplers);
        covers = std::make_shared<Covers>();
        cover = [to = covers, over = overRoot, bolt = boltRoot, counts = std::vector<unsigned>(samples), folder = directory, backwards](ID3D12Device& device) {
            makeCovers(device, folder, *over.Get(), *bolt.Get(), counts, backwards, *to);
        };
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
    [[nodiscard]] ID3D12Resource& shares() const { return *Tables::shares().resource.Get(); }
    [[nodiscard]] std::uint64_t memory() const { return bytes + Tables::memory(); }
    // Compute programs and copies can read it after encode().
    [[nodiscard]] ID3D12Resource* shadow() const {
        const auto* map = Tables::shadow();
        return map ? map->resource.Get() : nullptr;
    }
    [[nodiscard]] std::string fault() const { return !waits() ? std::string() : Tables::fault().empty() ? why : Tables::fault(); }
    using CloudInputs = upscaling::CloudInputs<ID3D12Resource*, GpuAddress>;
    [[nodiscard]] CloudInputs cloudInputs() const {
        auto in = moving<CloudInputs>(*effects, [](const EffectContext::Source& source) { return source.resource.Get(); });
        in.sky = in.active ? at(frame(*effects)) : 0;
        return in;
    }

    // What this frame of a view has to do. After it scale() is known, and encode() must follow.
    void plan(Context& context, unsigned slot, const render::OpenSky& sky, const render::Perspective& camera, Inputs in) {
        kept = work;
        next(*effects);
        Tables::plan(slot, sky, camera, in, [&] { return want(context); });
    }

    // The frame of plan() never reached the graphics card, and nothing is on its way any more. The sky goes on from the one before.
    void lost() {
        work = kept;
        Tables::lost();
    }

    // First in the frame of a view: whatever else reads the light of the sky comes after it. The caller binds its own
    // heap again. `owner`: the command slot, whose descriptors are free again.
    void encode(Context& context, List& list, const void* owner) {
        prepare(*effects);
        EffectContext::Recorder recorder(list, *effects);
        record(*effects, recorder);
        frames = at(frame(*effects)), overs = at(Tables::over(*effects));
        board = &boards[owner], drawn = 0;
        if (!board->count())
            board->create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, DRAWS * SRVS);
    }
    // The clear air of the view that encode() started, behind the froxels of `air`, which is open for unordered writes.
    // The caller binds its own heap again.
    void farAir(List& list, ID3D12Resource& air, const detail::AirTable& table) {
        EffectContext::Recorder recorder(list, *effects);
        constexpr auto open = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        Tables::farAir(*effects, recorder, {{&air}, open, open}, table);
    }
    // After the opaque draws, with the targets of the scene set. `scene`: its constants. The caller binds
    // its own heap and root signature again. `plain`: a view that has no clouds of its own, such as the one in a mirror,
    // shows those of the whole sky.
    void draw(List& list, GpuAddress scene, unsigned samples, bool reversed, bool plain) {
        const auto& clouds = work.clouds;
        ID3D12DescriptorHeap* heaps[] = {board->get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetGraphicsRootSignature(pictureRoot.Get());
        list.SetGraphicsRootConstantBufferView(0, scene);
        list.SetGraphicsRoot32BitConstant(1, reversed, 0);
        list.SetGraphicsRootConstantBufferView(2, frames);
        list.SetGraphicsRootDescriptorTable(3, seen(pictures(*effects, plain)));
        list.SetGraphicsRootConstantBufferView(4, overs);
        list.SetPipelineState(paints[samples == 4].Get());
        list.DrawInstanced(3, 1, 0, 0);
        if (work.stars) {
            list.SetPipelineState(stars[samples == 4].Get());
            list.DrawInstanced(3, work.stars, 0, 0);
        }
        if (clouds.on && (plain || !own())) {
            layer(list, scene, 0, reversed, seen(std::array{read(clouds.whole[0]), read(clouds.whole[1])}));
            list.SetPipelineState(covers->wholes[samples == 4].Get());
            list.DrawInstanced(3, 1, 0, 0);
        }
    }
    struct Scene {
        ID3D12Resource* depth = nullptr;                     // Written now. Left so.
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 2> colors{}; // Render targets now. Left so.
        GpuAddress frame = 0, air = 0;
        unsigned samples = 1;
        bool reversed = false;
    };
    // The clouds of this view, once its surfaces have written their depth. The viewport stays. The caller binds its own
    // targets, heap and root signature again.
    void over(Context& context, List& list, const Scene& scene, const void* owner) {
        const auto& clouds = work.clouds;
        const bool many = scene.samples == 4;
        const auto z = EffectContext::depth(*scene.depth);
        auto& surfaces = depths[owner];
        if (!surfaces.count())
            surfaces.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
        D3D12_DEPTH_STENCIL_VIEW_DESC dsv{DEPTH_FORMAT, many ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D,
                                          D3D12_DSV_FLAG_READ_ONLY_DEPTH, {}};
        context.gpu->CreateDepthStencilView(scene.depth, &dsv, surfaces.cpu(0));
        constexpr auto reads = READS | D3D12_RESOURCE_STATE_DEPTH_READ;
        transition(list, *scene.depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, reads);
        {
            EffectContext::Recorder recorder(list, *effects);
            march(*effects, recorder, z);
        }
        const TimedPass pass(list, "Clouds over the view");
        ID3D12DescriptorHeap* heaps[] = {board->get()};
        list.SetDescriptorHeaps(1, heaps);
        const auto tested = surfaces.cpu(0);
        list.OMSetRenderTargets(UINT(scene.colors.size()), scene.colors.data(), FALSE, &tested);
        list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        layer(list, scene.frame, scene.air, scene.reversed,
              seen(std::array{read(clouds.picture[0]), read(clouds.distances[0]), z, read(clouds.picture[1]), read(clouds.distances[1])}));
        for (const auto* program : {&covers->planes, &covers->nears}) {
            list.SetPipelineState((*program)[many].Get());
            list.DrawInstanced(3, 1, 0, 0);
        }
        auto& pieces = channels[owner];
        if (clouds.mayFlash && !pieces) { // Before the first bolt, which must not wait.
            constexpr UINT64 size = detail::boltMost * sizeof(detail::BoltPiece);
            pieces = context.buffer(size, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Lightning");
            bytes += size;
        }
        if (!clouds.bolts.empty()) {
            {
                const Mapping mapped(*pieces.Get());
                std::memcpy(mapped.data(), clouds.bolts.data(), clouds.bolts.size() * sizeof(detail::BoltPiece));
            }
            list.SetGraphicsRootSignature(boltRoot.Get());
            list.SetPipelineState(covers->flashes[many].Get());
            list.SetGraphicsRootConstantBufferView(0, scene.frame);
            list.SetGraphicsRoot32BitConstant(1, scene.reversed, 0);
            list.SetGraphicsRootConstantBufferView(2, frames);
            list.SetGraphicsRootConstantBufferView(3, overs);
            list.SetGraphicsRootDescriptorTable(4, seen(std::array{read(clouds.picture[clouds.flashes]), read(clouds.distances[clouds.flashes])}));
            list.SetGraphicsRootShaderResourceView(5, pieces->GetGPUVirtualAddress());
            list.DrawInstanced(6, UINT(clouds.bolts.size()), 0, 0);
        }
        transition(list, *scene.depth, reads, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    }

  private:
    // The programs of the clouds and what draws them, made beside the frames the first time that something needs them.
    [[nodiscard]] bool want(Context& context) {
        if (cover)
            coming = std::async(std::launch::async, [device = context.gpu, make = std::exchange(cover, nullptr)] {
                try {
                    make(*device.Get());
                } catch (const std::exception& e) { // The sky goes on without them and says why.
                    return std::string(e.what());
                }
                return std::string();
            });
        const bool made = Tables::want(*effects);
        if (coming.valid() && coming.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            why = coming.get();
            context.diagnostics();
        }
        return made && !coming.valid() && why.empty();
    }
    [[nodiscard]] EffectContext::Source read(std::uint32_t id) const { return cloud(*effects, id); }
    [[nodiscard]] static GpuAddress at(const EffectContext::Source& source) { return source.resource->GetGPUVirtualAddress() + source.offset; }
    // A table for a draw of this view: its first descriptors read these. No list that is on its way reads it.
    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE seen(std::span<const EffectContext::Source> each) {
        if (drawn == DRAWS)
            throw std::logic_error("The sky has no room for another table of descriptors");
        const UINT at = drawn++ * SRVS;
        for (UINT i = 0; i < SRVS; ++i)
            effects->show(i < each.size() ? each[i] : EffectContext::Source(), board->cpu(at + i));
        return board->gpu(at);
    }
    // Adds to what is there and leaves the motion alone.
    static void adding(D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc) {
        desc.BlendState.IndependentBlendEnable = TRUE;
        auto& adds = desc.BlendState.RenderTarget[0];
        adds.BlendEnable = TRUE;
        adds.SrcBlend = adds.DestBlend = adds.DestBlendAlpha = D3D12_BLEND_ONE;
        adds.SrcBlendAlpha = D3D12_BLEND_ZERO;
        adds.BlendOp = adds.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        desc.BlendState.RenderTarget[1].RenderTargetWriteMask = 0;
    }
    // Colour and motion, tested against a depth that stays.
    static D3D12_GRAPHICS_PIPELINE_STATE_DESC screen(ID3D12RootSignature& root, const Shader& vertex, const Shader& pixel) {
        auto desc = graphics(&root, vertex, pixel.code(), true, true);
        desc.NumRenderTargets = 2;
        desc.RTVFormats[0] = desc.RTVFormats[1] = HDR_FORMAT;
        desc.DepthStencilState.DepthEnable = TRUE;
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_EQUAL;
        desc.DSVFormat = DEPTH_FORMAT;
        return desc;
    }
    // What draws the clouds and lightning over a picture, for 1 and 4 samples. Only a sky with clouds needs it, so it
    // comes with their programs, from their thread.
    struct Covers {
        std::array<Pipeline, 2> wholes, planes, nears, flashes;
    };
    static void makeCovers(ID3D12Device& device, const std::filesystem::path& folder, ID3D12RootSignature& over, ID3D12RootSignature& bolt,
                           std::span<const unsigned> counts, bool backwards, Covers& to) {
        const Shader vs(folder / "open-sky-vs.dxil"), boltVs(folder / "open-sky-bolts-vs.dxil"), boltPs(folder / "open-sky-bolts-ps.dxil");
        const auto make = [&](std::array<Pipeline, 2>& made, unsigned count, D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, const char* name) {
            desc.SampleDesc.Count = count;
            desc.RasterizerState.MultisampleEnable = count > 1;
            if (const HRESULT hr = device.CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&made[count == 4])); FAILED(hr))
                throw std::runtime_error(std::format("open-sky-{}: 0x{:08X}", name, static_cast<unsigned>(hr)));
        };
        const auto lay = [&](std::array<Pipeline, 2>& made, unsigned count, const char* name, D3D12_COMPARISON_FUNC where, bool moves) {
            const Shader paint(folder / (std::string("open-sky-") + name + ".dxil"));
            auto desc = screen(over, vs, paint);
            desc.DepthStencilState.DepthFunc = where;
            desc.BlendState.IndependentBlendEnable = TRUE;
            auto& blend = desc.BlendState.RenderTarget[0]; // What is there already counts by their alpha.
            blend.BlendEnable = TRUE;
            blend.SrcBlend = blend.DestBlendAlpha = D3D12_BLEND_ONE;
            blend.DestBlend = D3D12_BLEND_SRC_ALPHA;
            blend.SrcBlendAlpha = D3D12_BLEND_ZERO;
            blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            if (!moves)
                desc.BlendState.RenderTarget[1].RenderTargetWriteMask = 0;
            make(made, count, desc, name);
        };
        for (const unsigned count : counts) {
            lay(to.wholes, count, "over-whole", D3D12_COMPARISON_FUNC_EQUAL, false);
            lay(to.planes, count, "over-plane", D3D12_COMPARISON_FUNC_EQUAL, true);
            lay(to.nears, count, count == 4 ? "over-near-many" : "over-near", D3D12_COMPARISON_FUNC_NOT_EQUAL, false);
            // Lines of light, tested against the scene.
            auto lines = screen(bolt, boltVs, boltPs);
            adding(lines);
            lines.DepthStencilState.DepthFunc = backwards ? D3D12_COMPARISON_FUNC_GREATER_EQUAL : D3D12_COMPARISON_FUNC_LESS_EQUAL;
            make(to.flashes, count, lines, "bolts");
        }
    }
    static constexpr UINT SRVS = 6;  // The most that a draw reads.
    static constexpr UINT DRAWS = 5; // Tables for the view, its mirrors, what lies over it and lightning.

    // Without `air` the programs that read it must not run.
    void layer(List& list, GpuAddress frame, GpuAddress air, bool reversed, D3D12_GPU_DESCRIPTOR_HANDLE pictures) const {
        ID3D12DescriptorHeap* heaps[] = {board->get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetGraphicsRootSignature(overRoot.Get());
        list.SetGraphicsRootConstantBufferView(0, frame);
        list.SetGraphicsRoot32BitConstant(1, reversed, 0);
        list.SetGraphicsRootConstantBufferView(2, frames);
        list.SetGraphicsRootConstantBufferView(3, overs);
        list.SetGraphicsRootDescriptorTable(4, pictures);
        list.SetGraphicsRootShaderResourceView(5, air ? air : frame);
    }
    ComPtr<ID3D12RootSignature> pictureRoot, overRoot, boltRoot;
    std::array<Pipeline, 2> paints, stars; // For 1 and 4 samples.
    std::shared_ptr<Covers> covers;
    std::function<void(ID3D12Device&)> cover; // Makes them, once.
    std::future<std::string> coming;          // Says what went wrong.
    std::string why;                          // They never come.
    EffectContext* effects = nullptr;
    std::unordered_map<const void*, Descriptors> boards; // What the draws of a command slot read.
    Descriptors* board = nullptr;                        // The one that records.
    UINT drawn = 0;                                       // Tables of it that have been used.
    std::unordered_map<const void*, Descriptors> depths;
    std::unordered_map<const void*, Resource> channels; // The pieces of a bolt.
    detail::SkyWork kept;                               // As it was when the frame was planned.
    GpuAddress frames = 0, overs = 0;                   // The constants of the view being recorded.
    std::uint64_t bytes = 0;                            // Of the bolts.
};

} // namespace engine::gpu::d3d12
