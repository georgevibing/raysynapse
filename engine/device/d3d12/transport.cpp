#include "../passes/reflection.hpp"
#include "../passes/submission.hpp"
#include <iostream>
#include "../transport.hpp"
#include "../camera-names.hpp"
#include "../passes/stream.hpp"
#include "../passes/deform.hpp"
#include "../passes/pages.hpp"
#include "../passes/light-points.hpp"
#include "../passes/material.hpp"
#include "../passes/temporal.hpp"
#include "../passes/view-constants.hpp"
#include "../passes/view-plan.hpp"
#include "../passes/sky.hpp"
#include "../passes/upscale-bridge.hpp"
#include "../passes/output.hpp"
#include "../passes/frame-imports.hpp"
#include "../passes/frame-order.hpp"
#include "../../materials/sky.hpp"
#include "../../render/atmosphere.hpp"
#include <cstring>
#include "bend.hpp"
#include "field.hpp"
#include "skinning.hpp"
#include "pipeline.hpp"
#include "upscale-camera.hpp"
#include "rays.hpp"
#include "diffuse.hpp"
#include "slot.hpp"
#include "overlay.hpp"
#include "focus.hpp"
#include "outline.hpp"
#include "debug-draw.hpp"
#include "output.hpp"
#include "fog.hpp"
#include "volumes.hpp"
#include "sky.hpp"
#include "air.hpp"
#include "open-sky.hpp"
#include "reflections.hpp"
#include "targets.hpp"
#include "upscale-part.hpp"
#include "upscale/transport-owner.hpp"
#include "ambient-occlusion.hpp"
#include "clusters.hpp"
#include "depth-pyramid.hpp"
#include "hidden.hpp"
#include "../passes/visibility.hpp"
#include "../passes/cluster-walk.hpp"
#include "contact-shadows.hpp"
#include "ray-shadows.hpp"
#include "lobes.hpp"
#include "scatter.hpp"
#include "pictures.hpp"
#include "terrain-layers.hpp"
#include "timing.hpp"
#include "weather.hpp"
#include <algorithm>
#include <bit>
#include <cstdio>
#include <optional>
#include <unordered_map>

namespace engine::gpu {
void passes::warn(const char* message) {
    std::clog << message << '\n';
}

namespace mx = passes::mixed;
namespace fo = passes::frame;
namespace tx = passes::transparency;
namespace mr = passes::material;
namespace po = passes::output;
namespace d3d12 {
namespace {
struct PipelineVendors final : VendorSession {
    upscale::vendor::TransportOwner owner;
    mutable std::array<UINT64, 2> vendorPeaks{};

    PipelineVendors(const VendorUpscaling& config, bool started) : owner(config, started) {}
    static std::unique_ptr<VendorSession> start(const VendorUpscaling& config, bool prepare, bool started) {
        if (prepare && (!config.nvidiaRuntime.empty() || !config.amdRuntime.empty()))
            return std::make_unique<PipelineVendors>(config, started);
        upscale::vendor::TransportOwner::validate(config);
        return {};
    }
    void bind(ID3D12Device& device) override { owner.bind(device); }
    void attach(IDXGISwapChain3*& chain) override { owner.attach(chain); }
    void presented() override { owner.presented(); }
    void stop() noexcept override { owner.stop(); }
    upscale::vendor::TransportOwner& transport() override { return owner; }
    void memory(render::MemoryReport& report) const override {
        const auto add = [](UINT64 a, UINT64 b) { return b > UINT64_MAX - a ? UINT64_MAX : a + b; };
        for (unsigned index = 0; index < 2; ++index) {
            const bool nvidia = index == 0;
            if (!owner.requested(nvidia)) continue;
            const auto bytes = owner.bytes(nvidia);
            const bool live = nvidia ? owner.dlss() != nullptr : owner.amd() != nullptr;
            if (!bytes && !live) continue;
            vendorPeaks[index] = std::max(vendorPeaks[index], bytes);
            report.uses.push_back({std::string(nvidia ? "DLSS vendor history" : "AMD vendor history") +
                                   (bytes ? "" : " (not known)"), render::MemoryKind::texture,
                                   bytes, vendorPeaks[index], 1});
            report.bytes = add(report.bytes, bytes);
            report.peak = add(report.peak, vendorPeaks[index]);
        }
        std::ranges::stable_sort(report.uses, std::ranges::greater{}, &render::MemoryUse::bytes);
    }
};

constexpr auto READ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
constexpr auto DRAWING = D3D12_RESOURCE_STATE_RENDER_TARGET;
constexpr auto PRESENTING = D3D12_RESOURCE_STATE_PRESENT;
enum Root : UINT {
    FRAME,
    DRAW,
    INSTANCES,
    MATERIAL,
    SUN,
    HIERARCHY,
    VERTICES,
    INDICES,
    OFFSETS,
    MAPS,
    LOCALS,
    ATLAS,
    PAGE_TABLE,
    DEPTH_PAGES,
    ATMOSPHERE
};
enum Target : UINT { NORMALS, FLUX, HDR, MOTION, HISTORY0, HISTORY1, COUNT };
constexpr UINT POST_INPUTS = COUNT;
constexpr UINT RESERVED = POST_INPUTS + 6;
// TargetView stores the view-sized images in the same order, starting at HDR.
static_assert(UINT(MOTION) - UINT(HDR) == UINT(TargetView::MOTION) &&
              UINT(HISTORY0) - UINT(HDR) == UINT(TargetView::HISTORY0) &&
              UINT(HISTORY1) - UINT(HDR) == UINT(TargetView::HISTORY1));

#ifdef ENGINE_STUDIO_BENCHMARK
// One query set per command slot. Slot::begin waits on the previous use before
// recording again, even if the host skipped reading one or more warmup frames.
struct StudioTimestamps {
    enum Stamp : UINT { FRAME_START, LIGHT_START, SCENE_START, RESOLVE_START, FRAME_END, SHADE_START, SHADE_END, STAMP_COUNT };
    using Ticks = std::array<UINT64, STAMP_COUNT>;
    ComPtr<ID3D12QueryHeap> queries;
    Resource readback;

    void create(Context& context) {
        const D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, STAMP_COUNT, 0};
        check(context.gpu->CreateQueryHeap(&desc, IID_PPV_ARGS(&queries)), "Create studio timestamps");
        readback = context.buffer(sizeof(Ticks), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK,
                                  L"Studio timestamp readback");
    }

    void mark(List& list, Stamp stamp) const {
        if (!queries)
            return;
        list.EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, stamp);
        if (stamp == SCENE_START) // A frame without the shade passes counts them as nothing.
            for (const auto none : {SHADE_START, SHADE_END})
                list.EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, none);
        if (stamp == FRAME_END)
            list.ResolveQueryData(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, STAMP_COUNT, readback.Get(),
                                  0);
    }

    BenchmarkSample read(Context& context, UINT64 serial) const {
        if (!queries || !serial)
            throw std::logic_error("Enable benchmarking and render a frame before reading timestamps");
        context.wait(serial);
        context.diagnostics();
        Ticks ticks{};
        const Mapping mapped(*readback.Get(), {0, sizeof(ticks)});
        std::memcpy(ticks.data(), mapped.data(), sizeof(ticks));
        if (!context.frequency || !std::ranges::is_sorted(ticks.begin(), ticks.begin() + SHADE_START) || ticks[SHADE_START] > ticks[SHADE_END] || ticks[FRAME_START] == ticks[FRAME_END])
            throw std::runtime_error("Invalid studio graphics queue timestamps");
        const auto ms = [&](Stamp from, Stamp to) {
            return static_cast<double>(ticks[to] - ticks[from]) * 1000.0 /
                   static_cast<double>(context.frequency);
        };
        return {.lightMs = ms(LIGHT_START, SCENE_START),
                .sceneMs = ms(SCENE_START, RESOLVE_START),
                .resolveMs = ms(RESOLVE_START, FRAME_END),
                .gpuMs = ms(FRAME_START, FRAME_END),
                .videoBytes = context.allocated(),
                .shadeMs = ms(SHADE_START, SHADE_END)};
    }
};
#endif

// With Quality::lobes each material table also holds the lobe maps, t0-t8 in space 2:
// the scene colour table (t10 on) is unbounded. With ambient occlusion or lobes the signature ends with
// the occlusion field, at root parameter *field (t5 in space 1).
ComPtr<ID3D12RootSignature> transportSignature(ID3D12Device& gpu, bool physical, bool pages, bool sky, bool lobes,
                                               bool occlusion, UINT* field, bool reflect = false, UINT* clusters = nullptr,
                                               UINT* pictures = nullptr) {
    const std::array<D3D12_DESCRIPTOR_RANGE, 2> materialRanges{
        D3D12_DESCRIPTOR_RANGE{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 1, 0, 0},
        D3D12_DESCRIPTOR_RANGE{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT(std::tuple_size_v<render::LobeMaps>), 0, 2, 3}};
    const auto& material = materialRanges[0];
    const D3D12_DESCRIPTOR_RANGE fields{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 4, 0, 0};
    const D3D12_DESCRIPTOR_RANGE maps{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT_MAX, 10, 0, 0};
    D3D12_ROOT_PARAMETER draw{};
    draw.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    draw.Constants = {1, 0, 3}; // The Draw block of mesh.slang.
    const auto srv = [](UINT binding) { return descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, binding); };
    const D3D12_DESCRIPTOR_RANGE atlas{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1, 1, 0};
    auto locals = srv(0);
    locals.Descriptor.RegisterSpace = 1;
    auto pageTable = srv(2);
    pageTable.Descriptor.RegisterSpace = 1;
    const D3D12_DESCRIPTOR_RANGE pageAtlas{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 3, 1, 0};
    const D3D12_DESCRIPTOR_RANGE air{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 4, 1, 0};
    const std::array params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0),
                            draw,
                            srv(0),
                            table(material),
                            table(fields),
                            srv(6),
                            srv(7),
                            srv(8),
                            srv(9),
                            table(maps),
                            locals,
                            table(atlas),
                            pageTable,
                            table(pageAtlas),
                            table(air)};
    auto compare =
        sampler(1, D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
    compare.ComparisonFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
    const std::array samplers{
        sampler(0, physical ? D3D12_FILTER_ANISOTROPIC : D3D12_FILTER_MIN_MAG_MIP_LINEAR,
                D3D12_TEXTURE_ADDRESS_MODE_WRAP),
        compare, sampler(2, D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP),
        sampler(3, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP)};
    const size_t count = sky ? params.size() : size_t(pages ? ATMOSPHERE : physical ? PAGE_TABLE : LOCALS);
    // Photometric programs without atmosphere read the volumetric fog, or a header that says off.
    // Programs that read the occlusion field take it last.
    std::vector<D3D12_ROOT_PARAMETER> chosen(params.begin(), params.begin() + std::ptrdiff_t(count));
    if (lobes)
        chosen[MATERIAL].DescriptorTable = {UINT(materialRanges.size()), materialRanges.data()};
    if (physical && !sky) {
        chosen.push_back(srv(8));
        chosen.back().Descriptor.RegisterSpace = 1;
    }
    // One result for all raster materials. Use the environment as an inert binding when off.
    const D3D12_DESCRIPTOR_RANGE reflection{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 9, 1, 0};
    const D3D12_DESCRIPTOR_RANGE reflectedMotion{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 10, 1, 0};
    if (reflect) {
        chosen.push_back(table(reflection));
        chosen.push_back(table(reflectedMotion));
    }
    if (occlusion) {
        auto parameter = srv(5);
        parameter.Descriptor.RegisterSpace = 1;
        *field = UINT(chosen.size());
        chosen.push_back(parameter);
    }
    if (clusters) { // Quality::virtualGeometry: what is drawn, the pool and the tree, for its vertex programs.
        *clusters = UINT(chosen.size());
        for (UINT i = 0; i < 3; ++i) {
            chosen.push_back(srv(i));
            chosen.back().Descriptor.RegisterSpace = 3;
        }
    }
    const D3D12_DESCRIPTOR_RANGE painted{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, PictureSet::VIEWS, 0, 4, 0};
    if (pictures) { // Quality::hostPictures, for the pixel programs of host shaders.
        *pictures = UINT(chosen.size());
        chosen.push_back(table(painted));
        chosen.back().ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    }
    return signature(gpu, chosen, std::span(samplers).first(pages ? 3 : 1));
}

D3D12_STATIC_SAMPLER_DESC resolveSampler(UINT slot, ResolveSampler mode) {
    switch (mode) {
    case ResolveSampler::nearestClamp:
        return sampler(slot, D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
    case ResolveSampler::linearClamp:
        return sampler(slot, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
    case ResolveSampler::linearRepeat:
        return sampler(slot, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP);
    case ResolveSampler::anisotropicRepeat:
        return sampler(slot, D3D12_FILTER_ANISOTROPIC, D3D12_TEXTURE_ADDRESS_MODE_WRAP);
    }
    throw std::invalid_argument("Invalid resolve sampler");
}

// The cameras, fog, fire and smoke that know the air of the open sky, or that and weather. Named as stage.cmake stages them.
const char* airPrefix(const Quality& quality) { return quality.weather ? "weather-" : quality.openSky ? "sky-" : ""; }

struct TransportStates {
    std::shared_ptr<UpscaleCameras> upscaleCameras;
    using Sides = std::array<Pipeline, 2>;
    ComPtr<ID3D12RootSignature> mesh, screen;
    ComPtr<ID3D12RootSignature> screenLinear; // screen plus the view's exposure state, last parameter.
    UINT historyState = 0; // First of the optional detail SRV and UAV.
    UINT linearState = 0;                     // Root parameter of that state.
    UINT occlusionField = 0;                  // Root parameter of the ambient occlusion field, if reserved.
    UINT pictures = 0;                        // And of Quality::hostPictures.
    Sides light, opaque, blended, caster;
    std::optional<Sides> masked, integrated, alternate, layers, maskedLayers, thin;
    std::optional<Sides> scattering; // Quality::scatterBlur: lobed surfaces that keep their light apart.
    std::optional<Sides> emitters; // Blended draws that drop the history of what is behind them.
    // The stock camera program with shadow pages tests depth before it runs, so alpha tested draws
    // write theirs first with cutDepth. solidDepth does the same for the rest, where that pays.
    // In a mirrored view cutDepth writes the depth of every draw, cut at the plane.
    std::optional<Sides> cutDepth, solidDepth;
    struct Camera {
        Sides opaque, shaded; // shaded follows a depth draw and writes none.
    };
    std::optional<Camera> paged, bare; // bare: only the sun casts a shadow and no body shades.
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
    std::optional<Sides> solidCaster; // Stock shadow pages without an alpha test.
    std::optional<Sides> frontPoints; // Stock, uncoated, lit by the sun and the grid alone.
#endif
    std::optional<Camera> records;     // The reflection pass: ends with the surface, before the light.
    Pipeline resolve;
    Pipeline composite, compositeLinear;
    Pipeline resolveLinear; // With Quality::outputPass: exposed linear colour for the output pass.
    UINT fogVolume = 0;     // Root parameter of the fog volume. Zero when the programs have none.
    UINT reflectTable = 0;
    // Quality::virtualGeometry: the root parameter of its three buffers, and the same programs with the
    // vertex stage that reads clusters, by the program they stand for.
    UINT clusterRoot = 0;
    struct Twins {
        struct Pair {
            Shader own, other;
            std::string layerVs;
        };
        std::vector<Pair> pairs;
        std::vector<std::shared_ptr<const std::vector<std::byte>>> psCopies;
        std::shared_ptr<const std::vector<std::byte>> copyPs(const D3D12_SHADER_BYTECODE& code) {
            const auto* bytes = static_cast<const std::byte*>(code.pShaderBytecode);
            for (const auto& existing : psCopies)
                if (existing->size() == code.BytecodeLength &&
                    !std::memcmp(existing->data(), bytes, code.BytecodeLength))
                    return existing;
            return psCopies.emplace_back(std::make_shared<std::vector<std::byte>>(bytes, bytes + code.BytecodeLength));
        }
        Twins(const std::filesystem::path& dir, const Quality& quality) {
            const auto add = [&](const std::string& own, const std::string& other, std::string layerVs = {}) {
                pairs.push_back({Shader(dir / (own + ".dxil")), Shader(dir / (other + ".dxil")), std::move(layerVs)});
            };
            const std::string camera = quality.bakedLight ? "baked-" : "";
            add(camera + "physical-scene-vs", camera + "cluster-scene-vs", camera + "cluster-layer-vs");
            add("page-vs", "cluster-page-vs");
            for (const auto& name : quality.shaders)
                if (detail::movesClusters(dir, name, quality.bakedLight)) {
                    add(camera + detail::materialVertexProgram(name, "scene"),
                        camera + detail::materialVertexProgram(name, "cluster-scene"),
                        camera + detail::materialVertexProgram(name, "cluster-layer"));
                    add(detail::materialVertexProgram(name, "page"), detail::materialVertexProgram(name, "cluster-page"));
                }
        }
    };
    struct ClusterLayerRecipe {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc;
        ComPtr<ID3D12RootSignature> root;
        std::shared_ptr<const std::vector<std::byte>> ps;
        std::string vs;
        ID3D12PipelineState* fallback = nullptr;
    };
    struct ClusterLayerCache {
        std::unordered_map<ID3D12PipelineState*, ClusterLayerRecipe> recipes;
        std::unordered_map<std::string, Shader> shaders;
        std::unordered_map<ID3D12PipelineState*, Pipeline> layered;
    };
    std::shared_ptr<Twins> twins; // While create() runs.
    std::unordered_map<ID3D12PipelineState*, Pipeline> clustered;
    std::shared_ptr<ClusterLayerCache> clusterLayers;
    bool hasClusterLayer(ID3D12PipelineState* base) const {
        return clusterLayers && clusterLayers->recipes.contains(base);
    }
    const Pipeline& clusterLayer(Context& ctx, const std::filesystem::path& dir, ID3D12PipelineState* base) const {
        auto& cache = *clusterLayers;
        if (const auto found = cache.layered.find(base); found != cache.layered.end())
            return found->second;
        const auto it = cache.recipes.find(base);
        if (it == cache.recipes.end())
            return clustered.at(base);
        const auto& recipe = it->second;
        const Pipeline* full = nullptr;
        if (upscaleCameras && recipe.fallback)
            full = std::addressof(clusterLayer(ctx, dir, recipe.fallback));
        auto vsIt = cache.shaders.find(recipe.vs);
        if (vsIt == cache.shaders.end())
            vsIt = cache.shaders.emplace(recipe.vs, Shader(dir / recipe.vs)).first;
        auto desc = recipe.desc;
        desc.pRootSignature = recipe.root.Get();
        desc.VS = vsIt->second.code();
        desc.PS = {recipe.ps->data(), recipe.ps->size()};
        auto program = d3d12::build(ctx, desc);
        if (upscaleCameras) {
            upscaleCameras->remember(program, desc);
            if (full) upscaleCameras->fallback(program, *full);
        }
        return cache.layered.emplace(base, std::move(program)).first->second;
    }
    Pipeline build(Context& ctx, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc) {
        auto made = d3d12::build(ctx, desc);
        if (upscaleCameras) upscaleCameras->remember(made, desc);
        if (!twins || desc.BlendState.RenderTarget[0].BlendEnable)
            return made;
        const auto same = [&](const Shader& other) {
            const auto code = other.code();
            return desc.VS.BytecodeLength == code.BytecodeLength &&
                   !std::memcmp(desc.VS.pShaderBytecode, code.pShaderBytecode, code.BytecodeLength);
        };
        const auto other = std::ranges::find_if(twins->pairs, same, [](const Twins::Pair& pair) -> const Shader& { return pair.own; });
        if (other != twins->pairs.end() && !clustered.contains(made.Get())) {
            auto twin = desc;
            twin.VS = other->other.code();
            twin.InputLayout = {};
            auto program = d3d12::build(ctx, twin);
            if (upscaleCameras) upscaleCameras->remember(program, twin);
            clustered.emplace(made.Get(), std::move(program));
            if (!other->layerVs.empty() && desc.NumRenderTargets > 0 && desc.PS.pShaderBytecode && desc.PS.BytecodeLength) {
                if (!clusterLayers)
                    clusterLayers = std::make_shared<ClusterLayerCache>();
                auto saved = twins->copyPs(desc.PS);
                auto recipeDesc = twin;
                recipeDesc.VS = {};
                recipeDesc.PS = {};
                recipeDesc.CachedPSO = {};
                clusterLayers->recipes.emplace(
                    made.Get(),
                    ClusterLayerRecipe{recipeDesc, desc.pRootSignature, std::move(saved), other->layerVs + ".dxil"});
            }
        }
        return made;
    }
    // One set per host shader, in Quality::shaders order. With Quality::lobes the program of lobed stock materials
    // comes next, and then one for the lobed materials of each host shader. See detail::LobeRoute.
    struct Host {
        Sides light, opaque, blended, caster;
        std::optional<Sides> layers;
        // A shader without a discard of its own tests depth before it runs. cutDepth and solidDepth
        // write that depth first, as for the stock surfaces. shaded follows them, draws only at the same
        // depth and cuts nothing.
        std::optional<Sides> cutDepth, solidDepth;
        Sides shaded;
        std::optional<Camera> records; // As the stock one. shaded is empty without cutDepth.
        struct Plain {
            Sides opaque, blended, shaded;
        };
        std::optional<Plain> plain;

        const Sides& colour(bool reflecting, bool inspect, bool blend) const {
            if (inspect)
                return layers.value();
            if (!reflecting && plain)
                return blend ? plain->blended : plain->opaque;
            return blend ? blended : opaque;
        }
        const Sides& behindDepth(bool reflecting) const {
            return !reflecting && plain ? plain->shaded : shaded;
        }
    };
    std::vector<Host> hosts;

    // Derive the blended and layer-count variants from one opaque description.
    static D3D12_GRAPHICS_PIPELINE_STATE_DESC countLayers(D3D12_GRAPHICS_PIPELINE_STATE_DESC desc) {
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        desc.BlendState.IndependentBlendEnable = TRUE;
        auto& red = desc.BlendState.RenderTarget[0];
        red.BlendEnable = TRUE;
        red.SrcBlend = red.DestBlend = D3D12_BLEND_ONE;
        red.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED;
        desc.BlendState.RenderTarget[1].RenderTargetWriteMask = 0;
        return desc;
    }
    static D3D12_GRAPHICS_PIPELINE_STATE_DESC blend(D3D12_GRAPHICS_PIPELINE_STATE_DESC desc, bool keepMotion = true) {
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.BlendState.IndependentBlendEnable = TRUE;
        auto& target = desc.BlendState.RenderTarget[0];
        target.BlendEnable = TRUE;
        target.SrcBlend = D3D12_BLEND_SRC_ALPHA;
        target.DestBlend = target.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
        // What is seen through a blended surface keeps the motion and depth of the opaque one behind it, so
        // its edges go on being reconstructed. Otherwise clear the motion and retain the depth.
        auto& motion = desc.BlendState.RenderTarget[1];
        if (keepMotion) {
            motion.RenderTargetWriteMask = 0;
            return desc;
        }
        motion.BlendEnable = TRUE;
        motion.SrcBlend = motion.DestBlend = motion.SrcBlendAlpha = D3D12_BLEND_ZERO;
        motion.DestBlendAlpha = D3D12_BLEND_ONE;
        return desc;
    }
    // Vertex streams of a camera program: the scene, thin widths in slot 1, baked light in slot 2, the number of
    // each object in slot 3. Sky and lamps use their own views in slots 4 and 5.
    static std::vector<D3D12_INPUT_ELEMENT_DESC> streams(const D3D12_INPUT_LAYOUT_DESC& scene, bool widths,
                                                         bool bakedLight) {
        std::vector<D3D12_INPUT_ELEMENT_DESC> out(scene.pInputElementDescs,
                                                  scene.pInputElementDescs + scene.NumElements);
        const auto add = [&](UINT id, DXGI_FORMAT format, UINT slot, UINT offset) {
            out.push_back({"TEXCOORD", id, format, slot, offset, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
        };
        out.push_back({"TEXCOORD", 6, DXGI_FORMAT_R32_UINT, d3d12::Geometry::NUMBERS, 0, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1});
        if (widths)
            for (UINT axis = 0; axis < 2; ++axis)
                add(1 + axis, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, axis * 16);
        if (bakedLight) {
            add(3, DXGI_FORMAT_R32_UINT, 2, offsetof(render::BakedLight, bounce));
            add(4, DXGI_FORMAT_R8G8B8A8_UNORM, d3d12::Geometry::LAMPS, 0);
            add(5, DXGI_FORMAT_R32_FLOAT, d3d12::Geometry::SKY, 0);
        }
        return out;
    }
    void create(Context& ctx, const std::filesystem::path& dir, bool trace, const Quality& quality, bool hasThin = false,
                bool withClusters = false) {
        const bool physical = quality.photometric, pages = quality.shadowPages != 0,
                   sky = quality.atmosphere != nullptr;
        const UINT samples = quality.sceneSamples;
        if (quality.photometric && quality.upscale && samples == 1) upscaleCameras = std::make_shared<UpscaleCameras>(ctx);
        const bool reflect = physical && !sky && !trace;
        mesh = transportSignature(*ctx.gpu.Get(), physical, pages, sky, quality.lobes, quality.ambientOcclusion || quality.lobes,
                                  &occlusionField, reflect, withClusters ? &clusterRoot : nullptr,
                                  quality.hostPictures.empty() ? nullptr : &pictures);
        if (withClusters)
            twins = std::make_shared<Twins>(dir, quality);
        fogVolume = physical && !sky ? UINT(pages ? ATMOSPHERE : PAGE_TABLE) : 0;
        if (reflect)
            reflectTable = fogVolume + 1;
        // Only camera pixel shaders read the diffuse grid. Keep the original
        // binaries for unreserved profiles and every other pass. Baked light also has its own
        // camera vertex programs.
        const bool bakedLight = quality.bakedLight;
        const std::string variant =
            bakedLight ? "baked-"
            : quality.diffuseGrid && physical && !trace && !quality.indirectSurfaces ? "grid-" : "";
        const std::string ordinary = sky ? "atmosphere-" : physical ? "physical-" : "";
        const auto pixel = [&](const std::string& name) { return dir / (ordinary + name + "-ps.dxil"); };
        const bool early = pages && !quality.directionalRefinement;
        // Every camera program has a variant that knows the air of the open sky, and one that knows wet, snowy and dusty
        // ground too. A dry frame skips that by a branch. Reading rays takes time in every pixel even while they are off, so
        // those cameras are programs of their own as well.
        const detail::CameraVariant seen{airPrefix(quality), quality.rayShadows && ctx.raytracing && early && !trace, variant};
        const auto cameraProgram = [&](const std::string& name) {
            const auto file = dir / name;
            if (seen.rays && !std::filesystem::exists(file))
                throw std::runtime_error("Quality::rayShadows needs " + name + ". Call engine_stage_ray_shadows for the target and build again");
            Shader result(file);
            if (upscaleCameras) upscaleCameras->source(result, file);
            return result;
        };
        // Ambient occlusion has its own camera programs. The stock ones stay as they are.
        const std::string scene = std::string(quality.indirectSurfaces ? "indirect-" : "") +
                                  (quality.ambientOcclusion ? "occlusion-" : "") +
                                  (trace ? "ray" : pages ? detail::pageProgram(quality) : "scene");
        const auto vertex = bakedLight                      ? "baked-physical-scene-vs.dxil"
                            : quality.differentialMotion    ? "physical-motion-scene-vs.dxil"
                            : quality.directionalRefinement ? "pages-scene-vs.dxil"
                            : physical                      ? "physical-scene-vs.dxil"
                                                            : "scene-vs.dxil";
        const auto passName = quality.differentialMotion ? "motion-" + scene : scene;
        const Shader vs(dir / vertex), ps(cameraProgram(seen.name(ordinary + passName + "-ps.dxil")));
        std::optional<Shader> coverage, filter, featureVertex;
        if (hasThin) {
            featureVertex.emplace(dir / (bakedLight ? "baked-physical-thin-vs.dxil"
                                         : quality.differentialMotion ? "physical-thin-motion-vs.dxil"
                                         : quality.directionalRefinement ? "physical-thin-pages-vs.dxil"
                                                                         : "physical-thin-vs.dxil"));
            thin.emplace();
        }
        if (quality.jointFiltering) {
            filter.emplace(dir / detail::CameraVariant{seen.air, false, variant}.name(ordinary + "joint-ps.dxil"));
            integrated.emplace();
        }
        if (quality.separateCoverage)
            alternate.emplace();
        else if (quality.photometric)
            emitters.emplace();
        if (quality.sampleCutouts) {
            coverage.emplace(cameraProgram(seen.name(ordinary + "coverage-" + scene + "-ps.dxil")));
            masked.emplace();
        }
        if (quality.layerInspection) {
            layers.emplace();
            if (coverage)
                maskedLayers.emplace();
        }
        std::optional<Shader> cut, few, recording;
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
        std::optional<Shader> front;
#endif
        if (early) {
            cut.emplace(dir / "cut-depth-ps.dxil"), cutDepth.emplace();
            if (upscaleCameras) upscaleCameras->source(*cut, dir / "cut-depth-ps.dxil");
            solidDepth.emplace();
            paged.emplace();
            if (const auto file = dir / seen.name(ordinary + passName + "-ps.dxil", true); std::filesystem::exists(file)) {
                few.emplace(file), bare.emplace();
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
                // The optional program has no upscaling variant. A missing file keeps the regular camera.
                if (samples == 1 && !upscaleCameras && file.filename() == "bare-grid-physical-occlusion-center-pages-ps.dxil") {
                    const auto path = dir / "points-grid-physical-occlusion-center-pages-ps.dxil";
                    if (std::filesystem::exists(path)) {
                        front.emplace(path);
                        frontPoints.emplace();
                    }
                }
#endif
                if (upscaleCameras) upscaleCameras->source(*few, file);
            }
            if (const auto file = dir / detail::CameraVariant{seen.air}.name("surface-ps.dxil"); quality.screenReflections && std::filesystem::exists(file))
                recording.emplace(file), records.emplace();
        }
        const auto sceneLayout = graphics(mesh.Get(), vs, ps.code(), false).InputLayout;
        const auto layout = streams(sceneLayout, false, bakedLight), wideLayout = streams(sceneLayout, true, bakedLight);
        const D3D12_INPUT_LAYOUT_DESC cameraLayout{layout.data(), UINT(layout.size())};
        for (size_t side = 0; side < 2; ++side) {
            auto desc = graphics(mesh.Get(), vs, ps.code(), side != 0);
            desc.InputLayout = cameraLayout;
            desc.NumRenderTargets = 2;
            desc.RTVFormats[0] = desc.RTVFormats[1] = HDR_FORMAT;
            desc.SampleDesc.Count = samples;
            if (quality.reversedDepth)
                desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
            desc.RasterizerState.MultisampleEnable = samples > 1;
            opaque[side] = build(ctx, desc);
            if (early) {
                auto depth = desc;
                depth.NumRenderTargets = 0;
                depth.RTVFormats[0] = depth.RTVFormats[1] = DXGI_FORMAT_UNKNOWN;
                depth.PS = {};
                (*solidDepth)[side] = build(ctx, depth);
                depth.PS = cut->code();
                (*cutDepth)[side] = build(ctx, depth);
                auto shade = desc;
                shade.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
                paged->opaque[side] = opaque[side];
                paged->shaded[side] = build(ctx, shade);
                if (few) {
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
                    if (front) {
                        shade.PS = front->code();
                        (*frontPoints)[side] = build(ctx, shade);
                    }
#endif
                    shade.PS = few->code();
                    bare->shaded[side] = build(ctx, shade);
                    shade.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
                    bare->opaque[side] = build(ctx, shade);
                    if (upscaleCameras) {
                        upscaleCameras->fallback(bare->opaque[side], paged->opaque[side]);
                        upscaleCameras->fallback(bare->shaded[side], paged->shaded[side]);
                        if (withClusters) {
                            upscaleCameras->fallback(clustered.at(bare->opaque[side].Get()), clustered.at(paged->opaque[side].Get()));
                            upscaleCameras->fallback(clustered.at(bare->shaded[side].Get()), clustered.at(paged->shaded[side].Get()));
                            if (clusterLayers) {
                                if (const auto it = clusterLayers->recipes.find(bare->opaque[side].Get()); it != clusterLayers->recipes.end())
                                    it->second.fallback = paged->opaque[side].Get();
                                if (const auto it = clusterLayers->recipes.find(bare->shaded[side].Get()); it != clusterLayers->recipes.end())
                                    it->second.fallback = paged->shaded[side].Get();
                            }
                        }
                    }
                }
                if (recording) {
                    shade.PS = recording->code();
                    shade.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
                    records->shaded[side] = build(ctx, shade);
                    shade.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
                    records->opaque[side] = build(ctx, shade);
                }
            }
            if (featureVertex) {
                auto support = desc;
                support.VS = featureVertex->code();
                support.InputLayout = {wideLayout.data(), UINT(wideLayout.size())};
                support.BlendState.IndependentBlendEnable = TRUE;
                support.BlendState.RenderTarget[0].BlendEnable = TRUE;
                auto& hdr = support.BlendState.RenderTarget[0];
                hdr.SrcBlend = D3D12_BLEND_SRC_ALPHA;
                hdr.DestBlend = hdr.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
                if (samples == 1 && (quality.temporalScale != TemporalScale::off || quality.upscale)) {
                    auto& velocity = support.BlendState.RenderTarget[1];
                    velocity = hdr;
                    velocity.SrcBlend = D3D12_BLEND_ONE;
                    velocity.DestBlend = D3D12_BLEND_ZERO;
                }
                (*thin)[side] = build(ctx, support);
            }
            if (filter) {
                desc.PS = filter->code();
                (*integrated)[side] = build(ctx, desc);
                desc.PS = ps.code();
            }
            if (coverage) {
                desc.PS = coverage->code();
                (*masked)[side] = build(ctx, desc);
                desc.PS = ps.code(); // Blends retain their continuous material alpha.
            }
            if (layers) {
                auto count = countLayers(desc);
                (*layers)[side] = build(ctx, count);
                if (coverage) {
                    count.PS = coverage->code();
                    (*maskedLayers)[side] = build(ctx, count);
                }
            }
            const auto fresh = blend(desc, false);
            desc = blend(desc, !alternate);
            // Preserve source-over order on each sample. Neither mask touches
            // the other's destinations and the opaque depth is read-only.
            if (alternate) {
                desc.SampleMask = 0xau;
                (*alternate)[side] = build(ctx, desc);
                desc.SampleMask = 0x5u;
            }
            blended[side] = build(ctx, desc);
            if (emitters)
                (*emitters)[side] = build(ctx, fresh);
        }
        if (pages || quality.weather) { // The map of what keeps rain away is drawn like a shadow page.
            const Shader pageVs(dir / "page-vs.dxil"), pagePs(dir / "page-ps.dxil");
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
            std::optional<Shader> onlyPosition;
            const auto solidFile = dir / "solid-page-vs.dxil";
            if (pages && frontPoints && std::filesystem::exists(solidFile)) {
                onlyPosition.emplace(solidFile);
                solidCaster.emplace();
            }
#endif
            for (size_t side = 0; side < 2; ++side) {
                auto depth = graphics(mesh.Get(), pageVs, pagePs.code(), side != 0);
                depth.NumRenderTargets = 0;
                depth.RTVFormats[0] = DXGI_FORMAT_UNKNOWN;
                depth.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
                caster[side] = build(ctx, depth);
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
                if (solidCaster) {
                    depth.VS = onlyPosition->code();
                    depth.PS = {};
                    (*solidCaster)[side] = build(ctx, depth);
                }
#endif
            }
        }
        if (!trace) {
            const Shader lightVs(dir / "light-vs.dxil"), lightPs(pixel("light"));
            for (size_t side = 0; side < 2; ++side) {
                auto desc = graphics(mesh.Get(), lightVs, lightPs.code(), side != 0);
                desc.NumRenderTargets = 2;
                desc.RTVFormats[0] = desc.RTVFormats[1] = HDR_FORMAT;
                light[side] = build(ctx, desc);
            }
        }
        for (const auto& name : quality.shaders) {
            const auto program = [&](const char* pass, const std::string& prefix = {}, bool vertexStage = false) {
                const auto file = vertexStage ? detail::materialVertexProgram(name, pass)
                                              : detail::materialProgram(name, pass);
                return Shader(dir / (prefix + file + ".dxil"));
            };
            auto& host = hosts.emplace_back();
            // A host shader staged with VERTEX moves vertices in every pass that draws it.
            const bool moves = detail::movesVertices(dir, name);
            const auto vertexProgram = [&](const char* pass, const char* stock) {
                return dir / (moves ? detail::materialVertexProgram(name, pass) + ".dxil" : stock);
            };
            std::optional<Shader> cameraVs;
            if (moves)
                cameraVs.emplace(program("scene", bakedLight ? "baked-" : "", true));
            const Shader& surfaceVs = cameraVs ? *cameraVs : vs;
            // The terrain layer program has no occlusion variant: layered ground is drawn
            // without darkening, and still occludes through its depth.
            const auto camera = std::string(quality.ambientOcclusion && name != terrainLayersShader
                                                ? "occlusion-" : "") + (pages ? detail::pageProgram(quality) : "scene");
            // The shared reflection and dual-atlas branches change the generated DXIL
            // even when idle. Prepare the plain program too if strength can drop to zero.
            const bool plain = !quality.probeEnvironment && !quality.indirectSurfaces && variant.empty();
            auto prefixed = seen;
            if (plain && !quality.screenReflections)
                prefixed.light = "plain-";
            const auto surfaceOf = [&](const detail::CameraVariant& kind) {
                return cameraProgram(kind.name(detail::materialProgram(name, camera.c_str()) + ".dxil"));
            };
            const Shader surface(surfaceOf(prefixed)), sunVs(vertexProgram("light", "light-vs.dxil")), sun(program("light"));
            std::optional<Shader> unreflected;
            if (plain && quality.screenReflections) {
                prefixed.light = "plain-";
                unreflected.emplace(surfaceOf(prefixed));
                host.plain.emplace();
            }
            if (quality.layerInspection)
                host.layers.emplace();
            // engine_stage_material builds it for a shader that leaves discarding to the cutoff.
            std::optional<Shader> holes;
            if (const auto file = dir / (detail::materialProgram(name, "cut-depth") + ".dxil"); std::filesystem::exists(file)) {
                holes.emplace(file), host.cutDepth.emplace(), host.solidDepth.emplace();
                if (upscaleCameras) upscaleCameras->source(*holes, file);
            }
            std::optional<Shader> brief; // Needs a build that staged it. Else the whole program records the surface.
            if (const auto file = dir / detail::CameraVariant{seen.air}.name(detail::materialProgram(name, "surface") + ".dxil");
                quality.screenReflections && pages && std::filesystem::exists(file))
                brief.emplace(file), host.records.emplace();
            for (size_t side = 0; side < 2; ++side) {
                auto desc = graphics(mesh.Get(), surfaceVs, surface.code(), side != 0);
                desc.InputLayout = cameraLayout;
                desc.NumRenderTargets = 2;
                desc.RTVFormats[0] = desc.RTVFormats[1] = HDR_FORMAT;
                desc.SampleDesc.Count = samples;
                if (quality.reversedDepth)
                    desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
                desc.RasterizerState.MultisampleEnable = samples > 1;
                host.opaque[side] = build(ctx, desc);
                host.blended[side] = build(ctx, blend(desc));
                if (brief) {
                    auto record = desc;
                    record.PS = brief->code();
                    host.records->opaque[side] = build(ctx, record);
                    if (holes) {
                        record.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
                        record.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_EQUAL;
                        host.records->shaded[side] = build(ctx, record);
                    }
                }
                if (unreflected) {
                    auto idle = desc;
                    idle.PS = unreflected->code();
                    host.plain->opaque[side] = build(ctx, idle);
                    host.plain->blended[side] = build(ctx, blend(idle));
                    if (holes) {
                        idle.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
                        idle.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_EQUAL;
                        host.plain->shaded[side] = build(ctx, idle);
                    }
                }
                if (holes) {
                    auto depth = desc;
                    depth.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
                    depth.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_EQUAL;
                    host.shaded[side] = build(ctx, depth);
                    depth.DepthStencilState = desc.DepthStencilState;
                    depth.NumRenderTargets = 0;
                    depth.RTVFormats[0] = depth.RTVFormats[1] = DXGI_FORMAT_UNKNOWN;
                    depth.PS = holes->code();
                    (*host.cutDepth)[side] = build(ctx, depth);
                    depth.PS = {};
                    (*host.solidDepth)[side] = build(ctx, depth);
                }
                if (host.layers)
                    (*host.layers)[side] = build(ctx, countLayers(desc));
                auto reflected = graphics(mesh.Get(), sunVs, sun.code(), side != 0);
                reflected.NumRenderTargets = 2;
                reflected.RTVFormats[0] = reflected.RTVFormats[1] = HDR_FORMAT;
                host.light[side] = build(ctx, reflected);
            }
            if (pages || quality.weather) {
                const Shader pageVs(vertexProgram("page", "page-vs.dxil")), pagePs(program("page"));
                for (size_t side = 0; side < 2; ++side) {
                    auto depth = graphics(mesh.Get(), pageVs, pagePs.code(), side != 0);
                    depth.NumRenderTargets = 0;
                    depth.RTVFormats[0] = DXGI_FORMAT_UNKNOWN;
                    depth.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
                    host.caster[side] = build(ctx, depth);
                }
            }
        }
        if (quality.lobes) {
            // Its sun map and shadow page programs thin out the shadow of a transmissive surface. Lobes refuse
            // ray tracing, so the sun map exists.
            auto& lobed = hosts.emplace_back();
            const Shader lightVs(dir / "light-vs.dxil"), lightPs(dir / "lobes-light-ps.dxil");
            for (size_t side = 0; side < 2; ++side) {
                auto desc = graphics(mesh.Get(), lightVs, lightPs.code(), side != 0);
                desc.NumRenderTargets = 2;
                desc.RTVFormats[0] = desc.RTVFormats[1] = HDR_FORMAT;
                lobed.light[side] = build(ctx, desc);
            }
            if (pages || quality.weather) {
                const Shader pageVs(dir / "page-vs.dxil"), pagePs(dir / "lobes-page-ps.dxil");
                for (size_t side = 0; side < 2; ++side) {
                    auto depth = graphics(mesh.Get(), pageVs, pagePs.code(), side != 0);
                    depth.NumRenderTargets = 0;
                    depth.RTVFormats[0] = DXGI_FORMAT_UNKNOWN;
                    depth.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
                    lobed.caster[side] = build(ctx, depth);
                }
            }
            // One program serves with and without ambient occlusion, so the name has no occlusion prefix.
            const std::string lobePass = pages ? std::string(detail::pageProgram(quality)) : std::string("scene");
            const auto camera = [&](Host& own, const Shader& vertexShader, const std::string& prefix) {
                const Shader surface(cameraProgram(seen.name(prefix + lobePass + "-ps.dxil")));
                if (quality.layerInspection)
                    own.layers.emplace();
                for (size_t side = 0; side < 2; ++side) {
                    auto desc = graphics(mesh.Get(), vertexShader, surface.code(), side != 0);
                    desc.InputLayout = cameraLayout;
                    desc.NumRenderTargets = 2;
                    desc.RTVFormats[0] = desc.RTVFormats[1] = HDR_FORMAT;
                    desc.SampleDesc.Count = samples;
                    if (quality.reversedDepth)
                        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
                    desc.RasterizerState.MultisampleEnable = samples > 1;
                    own.opaque[side] = build(ctx, desc);
                    own.blended[side] = build(ctx, blend(desc));
                    // The stock depth programs serve lobed surfaces too: same vertices, same alpha test. Those of a
                    // host shader have the depth program of that shader.
                    desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
                    desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_EQUAL;
                    own.shaded[side] = build(ctx, desc);
                    desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
                    if (own.layers)
                        (*own.layers)[side] = build(ctx, countLayers(desc));
                }
            };
            camera(lobed, vs, "lobes-");
            const auto kept = detail::lobedShaders(dir, quality);
            for (size_t i = 0; i < quality.shaders.size(); ++i) {
                auto& own = hosts.emplace_back(); // The sun map and the shadow pages use the programs without lobes.
                if (i >= kept.size() || !kept[i])
                    continue;
                const auto& name = quality.shaders[i];
                std::optional<Shader> moved;
                if (detail::movesVertices(dir, name))
                    moved.emplace(dir / ((bakedLight ? "baked-" : "") + detail::materialVertexProgram(name, "scene") + ".dxil"));
                camera(own, moved ? *moved : vs, "material-" + name + "-lobes-");
            }
            if (quality.scatterBlur) {
                const Shader apart(cameraProgram(seen.name("lobes-scatter-" + lobePass + "-ps.dxil")));
                scattering.emplace();
                for (size_t side = 0; side < 2; ++side) {
                    auto desc = graphics(mesh.Get(), vs, apart.code(), side != 0);
                    desc.InputLayout = cameraLayout;
                    desc.NumRenderTargets = 4;
                    desc.RTVFormats[0] = desc.RTVFormats[1] = desc.RTVFormats[2] = HDR_FORMAT;
                    desc.RTVFormats[3] = ScatterPass::PIGMENT;
                    desc.SampleDesc.Count = samples;
                    if (quality.reversedDepth)
                        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
                    desc.RasterizerState.MultisampleEnable = samples > 1;
                    (*scattering)[side] = build(ctx, desc);
                }
            }
        }
        twins.reset();
        const D3D12_DESCRIPTOR_RANGE inputs{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 0, 0, 0};
        const auto* program = quality.resolve;
        const UINT textures = program ? static_cast<UINT>(program->textures.size()) : (sky ? 1u : 0u);
        const D3D12_DESCRIPTOR_RANGE extra{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, textures, 3, 0, 0};
        const bool field = quality.field.enabled();
        const std::array params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), table(inputs),
                                field ? descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 3) : table(extra),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 4)};
        std::array<D3D12_STATIC_SAMPLER_DESC, 1 + ResolveProgram::maxSamplers> samplers{
            resolveSampler(0, ResolveSampler::linearClamp)};
        UINT samplerCount = 1;
        if (program) {
            for (const auto mode : program->samplers) {
                samplers[samplerCount] = resolveSampler(samplerCount, mode);
                ++samplerCount;
            }
        }
        const size_t parameters = field ? 4 : (textures ? 3 : 2);
        std::vector<D3D12_ROOT_PARAMETER> chosen(params.begin(), params.begin() + parameters);
        std::string prefix;
        if (quality.temporalScale != TemporalScale::off || (quality.photometric && quality.upscale)) {
            historyState = UINT(chosen.size());
            chosen.push_back(descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 5));
            chosen.push_back(descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 2));
            prefix = "temporal-";
        }
        screen = signature(*ctx.gpu.Get(), chosen, std::span(samplers).first(samplerCount));
        // With an open sky another program hides the steps of 8 bits, unless the output pass does, and spares the history of an even sky.
        const auto resolved = [&](const std::string& name) {
            return quality.openSky && (!prefix.empty() || !name.starts_with("linear-")) ? dir / ("open-sky-" + prefix + name + "-ps.dxil") : pixel(prefix + name);
        };
        auto post = resolved(samples == 4 ? "resolve4" : "resolve");
        if (program)
            post = dir / (samples == 4 ? "custom-resolve4-ps.dxil" : "custom-resolve-ps.dxil");
        if (field)
            post = dir / (samples == 4 ? "field-resolve4-ps.dxil" : "field-resolve-ps.dxil");
        const Shader screenVs(dir / "resolve-vs.dxil"), screenPs(post);
        auto desc = graphics(screen.Get(), screenVs, screenPs.code(), true, true);
        desc.NumRenderTargets = 2;
        desc.RTVFormats[0] = OUTPUT_FORMAT;
        desc.RTVFormats[1] = HDR_FORMAT;
        resolve = build(ctx, desc);
        const auto foreground = [&](bool linear) {
            auto layer = desc;
            const auto path = std::string(linear ? "thin-linear-" : "thin-") + std::to_string(samples) + ".dxil";
            const Shader ps(dir / path);
            layer.PS = ps.code();
            layer.NumRenderTargets = 1;
            layer.RTVFormats[1] = DXGI_FORMAT_UNKNOWN;
            return build(ctx, layer);
        };
        if (hasThin && historyState)
            composite = foreground(false);
        if (quality.outputPass) {
            chosen.push_back(descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 4));
            linearState = UINT(chosen.size() - 1);
            screenLinear = signature(*ctx.gpu.Get(), chosen, std::span(samplers).first(samplerCount));
            const Shader linearPs(resolved(samples == 4 ? "linear-resolve4" : "linear-resolve"));
            desc.pRootSignature = screenLinear.Get();
            desc.PS = linearPs.code();
            desc.RTVFormats[0] = HDR_FORMAT;
            resolveLinear = build(ctx, desc);
            if (hasThin && historyState)
                compositeLinear = foreground(true);
        }
    }
};
} // namespace
} // namespace d3d12

struct Pipeline::Impl {
    d3d12::Context context;
    d3d12::Display display;
    d3d12::Descriptors rtvs, dsv, heap;
    d3d12::Geometry geometry;
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
    // Raw scenes can supply signed alpha even though imported colours are normalized.
    bool solidPageInputs = false;
#endif
    struct MapSets {
        std::vector<render::MaterialMaps> originals;
        bool hidden = false;
        detail::MapBudget<d3d12::Bindings, d3d12::FRAME_COUNT> budget;
    };
    std::unique_ptr<MapSets> sets;
    d3d12::PictureSet pictures; // Quality::hostPictures.
    // The terrain_layers host shader reads each material's layers through the MAPS table.
    d3d12::TerrainLayerSet terrainLayers;
    int terrainHost = -1;
    template <class Emit>
    void layered(d3d12::List& list, const d3d12::Descriptors& table, std::span<const unsigned> ids, int shader,
                 Emit&& emit) const {
        if (shader < 0 || shader != terrainHost) {
            emit(ids);
            return;
        }
        size_t first = 0;
        for (size_t i = 1; i <= ids.size(); ++i)
            if (i == ids.size() || scene.draws[ids[i]].material != scene.draws[ids[first]].material) {
                const auto material = scene.draws[ids[first]].material;
                list.SetGraphicsRootDescriptorTable(d3d12::MAPS, table.gpu(terrainLayers.first(material)));
                emit(ids.subspan(first, i - first));
                first = i;
            }
        // Give MAPS back to the pass: lobed programs read the scene-colour copy there.
        if (colour)
            list.SetGraphicsRootDescriptorTable(d3d12::MAPS, table.gpu(colour->srv));
    }
    struct WindowImages {
        d3d12::Resource depth;
        std::array<d3d12::Resource, d3d12::COUNT - d3d12::HDR> color;
        UINT64 stockColorBytes = 0;
    };
    // Keep the display, scene and flight slots common. Each prepared profile
    // has a disjoint descriptor range, even when it shares some images.
    struct Raster {
        RasterProfile profile;
        d3d12::TransportStates states;
        struct Deferred {
            Quality quality;
            bool thin;
        };
        std::optional<Deferred> deferred; // Optional upscaling spare: compile only on its first selection.
        WindowImages window;
        std::array<d3d12::Resource, d3d12::HDR> light;
        d3d12::Resource lightDepth;
        UINT srv = 0, rtv = d3d12::FRAME_COUNT, dsv = 0;
    };
    ViewProfile profile;
    d3d12::TemporalPair temporal;
    // A view without a history binds this pair to the reconstruction root. The stock path reads neither.
    d3d12::TemporalPair noDetail;
    UINT64 submittedBytes = 0;
    bool submittedEnhanced = false;
    Raster primary;
    std::unique_ptr<Raster> alternate;
    Raster* raster = &primary;
    std::array<d3d12::Slot, d3d12::FRAME_COUNT> slots;
    d3d12::PassTimer timing;
#ifdef ENGINE_STUDIO_BENCHMARK
    std::array<d3d12::StudioTimestamps, d3d12::FRAME_COUNT> timestamps;
    // Targets use independent command slots. A dedicated query heap cannot
    // overwrite a direct draw's pending readback. In probe mode only, wait on
    // each view before reusing this heap and collect the whole composition.
    d3d12::StudioTimestamps targetTimer;
    BenchmarkSample targetSum{}, lastComposition{};
    UINT64 lastTargetSerial = 0;

    void measureTarget(UINT64 serial, bool composite) {
        if (!targetTimer.queries)
            return;
        const auto view = targetTimer.read(context, serial);
        if (composite) {
            targetSum.resolveMs += view.gpuMs; // Final clear, display quads and HUD.
        } else {
            targetSum.lightMs += view.lightMs;
            targetSum.sceneMs += view.sceneMs;
            targetSum.resolveMs += view.resolveMs;
        }
        targetSum.gpuMs += view.gpuMs;
        targetSum.videoBytes = std::max(targetSum.videoBytes, view.videoBytes);
    }
#endif
    d3d12::Resource environment, localData, atmosphere;
    passes::lighting::PointPass<d3d12::EffectContext> lightPoints;
    bool canPoint = false; // Quality::diffuseGrid or ambientOcclusion.
    LightPointState lastPoints;
    d3d12::ContactPass contacts; // Quality::contactShadows.
    mx::Sequence cameraOrder;
    bool lastContact = false;
    unsigned lastContactLamps = 0;
    d3d12::RayShadowPass rayShadows; // Quality::rayShadows, on a card that can trace.
    RayShadowState lastRays;
    d3d12::ScatterPass scatter; // Quality::scatterBlur.
    // Quality::virtualGeometry: the meshes, the passes that pick from them and the view that draws now.
    std::optional<clusters::Store> clusterStore;
    std::string clusterReason;
    d3d12::ClusterPass picks;
    clusters::Current standing;
    std::unique_ptr<clusters::Constants> clusterFrame;
    // The depth that both of them test against, and Quality::occlusionCulling.
    d3d12::DepthPyramid farthest;
    d3d12::HiddenPass hiding;
    passes::visibility::Writer visibilityWriter;
    static constexpr passes::selection::Walk<d3d12::Pipeline> clusterWalk{};
    std::string cullingReason;
    // Neither asks for memory again in the frames after it found none, unless the scene changes.
    passes::visibility::MemoryWait pickWait, hideWait;
    std::vector<unsigned> own, stand;
    ScatterMode lastScatter = ScatterMode::none;
    uint64_t lastDiffuseTail = 0;
    uint64_t lightPrefix = 0; // Point offset on a pipeline without a diffuse grid.
    // Room for what the largest view so far keeps there.
    void reserveLight(uint64_t bytes) {
        const auto kept = localData->GetDesc().Width;
        if (bytes <= kept)
            return;
        context.drain();
        auto grown = context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Local lights",
                                    D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        const auto allocator = context.allocator();
        const auto list = context.commandList(*allocator.Get());
        list->CopyBufferRegion(grown.Get(), 0, localData.Get(), 0, kept); // The probes stay.
        context.wait(context.submit(*list.Get()));
        localData = std::move(grown);
    }
    detail::PointDepthCoverage depthCoverage;
    bool probeLight = false;
    bool depthHolds(const d3d12::TransportStates& states, std::span<const unsigned> draws, const detail::Holes& cut,
                    const detail::LobeRoute& route, bool offscreen) {
        using Status = detail::PointDepthSupport;
        const bool split = std::ranges::find(thin.enabled, 1) != thin.enabled.end();
        // Without sampleCutouts every stock draw has a depth program.
        const auto asked = states.hosts.empty() && !states.masked ? draws.first(0) : draws;
        return depthCoverage.complete(offscreen, split, asked, scene, route, seeing, cut, [&](const render::Material& m, bool holes) {
            const bool program = m.shader < 0 || states.hosts[size_t(m.shader)].cutDepth;
            return program && !(holes && states.masked) ? Status::ready : Status::missing;
        });
    }
    std::vector<d3d12::Resource> resolveTextures;
    std::unique_ptr<d3d12::FieldPass> field;
    bool submissionFailed = false;
    // The solid scene behind transmissive surfaces (Quality::lobes) and those of `seeing`, and the lobe program.
    std::unique_ptr<d3d12::SceneColour> colour;
    std::vector<uint8_t> seeing; // Host shaders that call behind, by Quality::shaders index, or empty.
    std::vector<uint8_t> lobedHosts; // Those staged with LOBES, or empty.
    int lobeProgram = -1;
    detail::ThinDraws thin;
    d3d12::Resource widths, splitIndices;
    D3D12_INDEX_BUFFER_VIEW splitView{};
    D3D12_VERTEX_BUFFER_VIEW widthView{};
    tx::Lists late;
    detail::ReceiverDraws receivers; // Of the reflection pass.
    std::array<d3d12::Resource, d3d12::FRAME_COUNT> localUpload;
    d3d12::Resource shadowDepth;
    d3d12::Resource shadowStill; // The depth of what stands still, with Quality::movingShadows. Waits to be copied from.
    UINT pageCapacity = 0;
    std::array<d3d12::Resource, d3d12::FRAME_COUNT> shadowUpload;
    bool reverse = false;
    bool hasEnvironment = false;
    glm::vec3 fogSky{0}; // The environment's mean radiance, which fog scatters as its ambient.
    UINT firstMaterial = d3d12::RESERVED;
    const render::Scene& scene;
    detail::SkinUpload skin;
    d3d12::BendPass bends;
    d3d12::SkinPass skins;
    std::unique_ptr<d3d12::Rays> rays;
    d3d12::DiffusePass diffuse;
    // Optional post-resolve HUD, created by the first nonempty setHud, render target set or present.
    // The window's draw keeps its quads and uploads here. A present brings its own.
    struct Overlay {
        d3d12::HudPass pass;
        std::array<d3d12::UploadRing, d3d12::FRAME_COUNT> rings;
        std::vector<HudQuad> quads;
        std::shared_ptr<const render::GlyphSheet> sheet;
    };
    std::unique_ptr<Overlay> overlay;
    Overlay& ensureOverlay() {
        if (!overlay) {
            auto next = std::make_unique<Overlay>();
            next->pass.create(context, shaderDirectory, geometry.textures);
            if (hdrActive)
                next->pass.enableHdr(context);
            overlay = std::move(next);
        }
        return *overlay;
    }
    // Optional offscreen views, created by the first configureTargets or presentTargets.
    std::unique_ptr<d3d12::TargetSet> views;
    std::vector<render::MaterialMaps> bound; // Scene textures per material. Empty with live maps.
    bool bent = false;
    passes::deform::Frame posing;
    std::filesystem::path shaderDirectory;
    std::string airName; // Before the name of a program that knows the air of an open sky or weather. Empty without either.
    // Quality::outputPass: automatic exposure and HDR for the window.
    std::optional<d3d12::EffectContext> effectContext; // For what is written once for every graphics API.
    d3d12::EffectContext& shared() { return effectContext ? *effectContext : effectContext.emplace(context, shaderDirectory); }
    d3d12::OutputPass mapping;
    std::array<std::array<passes::FrameImports, d3d12::FRAME_COUNT>, d3d12::OutputPass::SLOTS> imports;
    d3d12::FocusPass focus; // Quality::focusBlur.
    d3d12::OutlinePass outlines;
    d3d12::DebugPass debugShapes;
    detail::OutputTrack track{d3d12::OutputPass::SLOTS};
    // Quality::ambientOcclusion: the camera depth is typeless so the pass can read it.
    d3d12::OcclusionPass occlusion;
    bool readableDepth = false;
    // Quality::fogTile: volumetric fog. Every photometric program without atmosphere reads what the
    // fog and the open sky put into `air`, or a header that says off.
    d3d12::AirVolume air;
    d3d12::FogPass fog;
    d3d12::VolumePass volumes; // Quality::volumes.
    detail::VolumeFrame smoke; // What it does for the view being recorded.
    d3d12::SkyPass sky, atmosphereSky; // Quality::sky and optional FSR atmosphere sky.
    d3d12::OpenSkyPass openSky; // Quality::openSky.
    d3d12::WeatherPass falling; // Quality::weather.
    std::array<glm::vec3, 4> skyAround{}; // Light from all around in Quality::environment, for drops.
    // A view owns its result across frames. Each camera program samples the same descriptor.
    d3d12::ReflectionPass reflect;
    struct WindowReflection {
        d3d12::Resource pyramid, range, result;
        d3d12::MirrorTargets mirror;
    };
    WindowReflection windowReflection; // Empty while the profile has no reflections.
    bool mirrors = false, temporalMirror = false;
    bool upscalePrepared = false; // Optional history allocations may be refused without losing the frame.
    passes::temporal::SampleSwitch sampleSwitch;
    struct UpscaleView {
        struct Foreground {
            d3d12::Descriptors table;
            d3d12::Resource color, motion, sharp;
            UINT64 lastUse = 0;
        };
        std::unique_ptr<d3d12::UpscalePart> part;
        std::unique_ptr<Foreground> foreground;
        passes::temporal::UpscalePolicy policy;
        UpscaleReason lastVendorError = UpscaleReason::none;
        std::string lastVendorDetail;
        unsigned lastVendorProvider = 0;
        d3d12::Resource inputColor, inputReflection;
        ID3D12Resource* reflectionHistory = nullptr; // Borrowed from part; descriptors change only after viewFence.
        passes::temporal::Sample sample;
        glm::vec2 clipPlanes{};
    };
    std::shared_ptr<const d3d12::UpscaleShared> upscaleShared;
    std::vector<UpscaleView> upscales; // Window, then target generation's slots.
    UINT reflectBase = 0;
    Output request;
    OutputState state;
    bool hdrActive = false;
    glm::vec4 clearHint{};
    D3D12_CLEAR_VALUE displayHint(bool hdr) const {
        using namespace d3d12;
        const auto color = hdr ? po::clearColor(clearHint, request.paperWhite / detail::scRgbWhite) : glm::vec4(0, 0, 0, 1);
        return {hdr ? HDR_FORMAT : OUTPUT_FORMAT, {{color.r, color.g, color.b, color.a}}};
    }
    unsigned checks = 0;
    bool vsync = true;
    unsigned width = 0, height = 0, write = 0;
    size_t cursor = 0;
    bool rendered = false;
    std::vector<uint8_t> moving; // Host shaders with materialVertex, by Quality::shaders index.

#ifdef ENGINE_STUDIO_BENCHMARK
    [[nodiscard]] size_t latestSlot() const {
        if (!rendered)
            throw std::logic_error("Render a frame before waiting for a benchmark result");
        return (cursor + slots.size() - 1) % slots.size();
    }
#endif

    Impl(render::Scene& scene, const Config& config, Quality& quality)
        : context({.validate = config.debug, .validateShaders = config.debugShaders, .mark = config.markPasses, .software = config.softwareAdapter, .follow = config.trackMemory,
                   .preference = config.preferLowPower ? DXGI_GPU_PREFERENCE_MINIMUM_POWER : DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                   .vendorUpscaling = &config.vendorUpscaling, .prepareVendors = quality.upscale.has_value(),
                   .startVendors = d3d12::PipelineVendors::start}),
          scene(scene), skin(scene) {
        using namespace d3d12;
        detail::checkSkinSource(scene, quality.skinning, quality.computeBend);
        moving = detail::movingShaders(config.shaderDirectory, quality);
        seeing = detail::seeingShaders(config.shaderDirectory, quality);
        lobedHosts = detail::lobedShaders(config.shaderDirectory, quality);
        readableDepth = !seeing.empty();
        detail::checkPicturesRead(config.shaderDirectory, quality);
        checkExtent(config.width, config.height);
        shaderDirectory = config.shaderDirectory;
        airName = d3d12::airPrefix(quality);
        vsync = config.vsync;
        const bool trace = passes::rays::transport(quality.tracing, context.raytracing ? nullptr : "Required DXR 1.1 unavailable");
        detail::resolveShadowFallback(quality, trace);
#ifdef ENGINE_STUDIO_BENCHMARK
        if (quality.benchmark)
            for (auto& timer : timestamps)
                timer.create(context);
#endif
        reverse = quality.reversedDepth;
        upscalePrepared = quality.photometric && quality.upscale.has_value();
        readableDepth |= upscalePrepared;
        profile = {quality.temporalScale, quality.temporalHistory, quality.screenReflections};
        primary.profile = {quality.sceneSamples, quality.shadowResolution};
        detail::checkBaked(scene, quality.bakedLight);
        const bool hasThin = thin.prepare(scene, quality);
        if (hasThin) {
            std::vector<render::ThinFeature> packed;
            const auto stream = thin.upload(scene, quality, packed);
            const auto bytes = UINT(stream.size_bytes());
            widths = context.buffer(bytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                    L"Thin geometry");
            const Mapping mapped(*widths.Get());
            std::memcpy(mapped.data(), stream.data(), bytes);
            widthView = {widths->GetGPUVirtualAddress(), bytes, sizeof(render::ThinFeature)};
            const auto indices = thin.splitIndices(scene);
            if (!indices.empty()) {
                const auto size = UINT(indices.size() * sizeof(std::uint32_t));
                splitIndices = context.buffer(size, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                              L"Thin camera indices");
                const Mapping data(*splitIndices.Get());
                std::memcpy(data.data(), indices.data(), size);
                splitView = {splitIndices->GetGPUVirtualAddress(), size, DXGI_FORMAT_R32_UINT};
            }
        }
        if (quality.virtualGeometry) {
            if (const auto* obstacle = detail::geometryObstacle(quality, scene, config.shaderDirectory)) {
                clusterReason = obstacle;
            } else {
                clusterStore.emplace(std::uint64_t(quality.virtualGeometry) << 20, clusters::ENTRIES);
                clusterFrame = std::make_unique<clusters::Constants>();
                picks.create(context, config.shaderDirectory);
            }
        }
        if (const auto* obstacle = detail::cullingObstacle(quality, scene, config.shaderDirectory))
            cullingReason = obstacle;
        else
            hiding.create(context, config.shaderDirectory);
        if (picks.ready() || hiding.ready()) {
            farthest.create(context, config.shaderDirectory,
                            quality.sceneSamples == 4 || (!quality.upscale && quality.alternateRaster && quality.alternateRaster->sceneSamples == 4));
            readableDepth = true;
        }
        primary.states.create(context, config.shaderDirectory, trace, quality, hasThin, clusterStore.has_value());
        if (quality.field.enabled())
            field = std::make_unique<FieldPass>(context, config.shaderDirectory, quality.field);
        if (quality.photometric)
            ++firstMaterial;
        if (quality.shadowPages) {
            ++firstMaterial;
            // Keep the alternate profile's depth views clear of a later upgrade.
            pageCapacity = quality.sunCache ? (std::max)(quality.shadowPages, render::shadows::TILE_COUNT) : quality.shadowPages;
        }
        if (quality.lobes || !seeing.empty()) {
            colour = std::make_unique<d3d12::SceneColour>();
            colour->srv = firstMaterial;
            colour->seeing = !seeing.empty();
            firstMaterial += d3d12::SceneColour::VIEWS + (colour->seeing ? d3d12::SceneColour::SEEING : 0);
        }
        if (quality.scatterBlur) {
            scatter.srv = firstMaterial;
            firstMaterial += d3d12::ScatterPass::VIEWS;
        }
        if (quality.screenReflections) {
            reflectBase = firstMaterial;
            firstMaterial += 2;
            mirrors = !quality.reflectionPlanes.empty() &&
                      quality.reflectionTechnique == ReflectionTechnique::automatic;
            temporalMirror = mirrors && (quality.temporalScale != TemporalScale::off || (quality.photometric && quality.upscale.has_value()));
            reflect.create(context, config.shaderDirectory, OutputPass::SLOTS, quality.sceneSamples, mirrors,
                           temporalMirror, quality.weather);
        }
        if (quality.sky) {
            sky.srv = firstMaterial;
            firstMaterial += d3d12::SkyPass::DESCRIPTORS;
        }
        if (quality.openSky)
            openSky.srv = firstMaterial++;
        for (size_t i = 0; i < quality.shaders.size(); ++i)
            if (quality.shaders[i] == terrainLayersShader) {
                terrainHost = int(i);
                terrainLayers.base = firstMaterial;
                firstMaterial += TerrainLayerSet::DESCRIPTORS;
            }
        if (!quality.hostPictures.empty()) {
            pictures.create(context, quality.hostPictures);
            pictures.base = firstMaterial;
            firstMaterial += PictureSet::VIEWS;
        }
        if (quality.atmosphere)
            ++firstMaterial;
        if (quality.resolve)
            firstMaterial += static_cast<UINT>(quality.resolve->textures.size());
        if (quality.alternateRaster) {
            alternate = std::make_unique<Raster>();
            alternate->profile = *quality.alternateRaster;
            alternate->srv = firstMaterial;
            alternate->rtv += COUNT;
            // Page slices own slots [2, 2 + pageCapacity).
            alternate->dsv = 2 + pageCapacity;
            firstMaterial += RESERVED;
            if (alternate->profile.sceneSamples == primary.profile.sceneSamples) {
                alternate->states = primary.states;
            } else {
                auto other = quality;
                other.sceneSamples = alternate->profile.sceneSamples;
                other.shadowResolution = alternate->profile.shadowResolution;
                other.alternateRaster.reset();
                if (quality.upscale)
                    alternate->deferred = Raster::Deferred{std::move(other), hasThin};
                else
                    alternate->states.create(context, config.shaderDirectory, false, other, hasThin, clusterStore.has_value());
            }
        }
        auto bindings = render::bindMaterials(scene);
        const auto lobeMaps = quality.lobes ? render::bindLobeMaps(scene) : std::vector<render::LobeMaps>{};
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
        solidPageInputs = quality.shadowPages && !quality.materialMaps && !quality.skinning && !quality.computeBend &&
                          std::ranges::none_of(scene.textures, [](const auto& map) { return map.format == render::Format::rgba16f; }) &&
                          std::ranges::all_of(scene.vertices, [](const auto& vertex) { return vertex.color.a >= 0; });
#endif
        geometry.compression.forceUncompressed = config.forceUncompressedTextures;
        geometry.upload(context, heap, scene, bindings,
                        {.reserved = firstMaterial, .hitRecords = trace, .bakedLight = quality.bakedLight,
                         .lobes = lobeMaps,
                         .writableVertices = quality.skinning && quality.skinning->output() == render::Skinning::Output::scene});
        if (terrainHost >= 0) {
            terrainLayers.create(context, geometry.compression, terrainLayers.base);
            terrainLayers.views(*context.gpu.Get(), heap);
        }
        if (pictures)
            pictures.views(*context.gpu.Get(), heap);
        if (quality.materialMaps) {
            sets = std::make_unique<MapSets>();
            sets->originals = std::move(bindings);
        } else {
            bound = std::move(bindings);
        }
        bent = quality.computeBend;
        if (quality.sky) {
            sky.create(context, config.shaderDirectory, *primary.states.mesh.Get(), quality.sceneSamples, *quality.sky);
            sky.views(*context.gpu.Get(), heap);
        }
        if (const auto* scattered = quality.atmosphere) {
            atmosphere = uploadAtlas(context, scattered->width, scattered->height, scattered->rgba16f);
            context.gpu->CreateShaderResourceView(atmosphere.Get(), nullptr, heap.cpu(firstMaterial - 1));
        }
        if (quality.photometric) {
            hasEnvironment = quality.environment != nullptr;
            const auto* env = quality.environment;
            if (env && (quality.fogTile || quality.volumes))
                fogSky = detail::environmentMean(*env);
            std::vector<uint16_t> stacked;
            const auto atlas = detail::environmentUpload(quality, stacked);
            environment = uploadAtlas(context, atlas.width, atlas.height, atlas.pixels);
            context.gpu->CreateShaderResourceView(environment.Get(), nullptr, heap.cpu(RESERVED));
            if (quality.openSky) {
                const auto* local = quality.probeEnvironment;
                openSky.create(context, config.shaderDirectory,
                               alternate ? std::initializer_list<unsigned>{quality.sceneSamples, alternate->profile.sceneSamples}
                                         : std::initializer_list<unsigned>{quality.sceneSamples},
                               local ? materials::ibl::tileSize(local->width, local->height) : detail::skyTile,
                               local ? std::span<const std::uint16_t>(local->rgba16f) : std::span<const std::uint16_t>{}, quality.reversedDepth);
                openSky.views(*context.gpu.Get(), heap);
                readableDepth = true; // The clouds end at the surfaces.
            }
            if (const auto* program = quality.resolve) {
                resolveTextures.reserve(program->textures.size());
                for (const auto& texture : program->textures) {
                    if (!texture.layers.empty())
                        resolveTextures.push_back(uploadArray(context, texture.layers));
                    else if (!texture.rgba16f.empty())
                        resolveTextures.push_back(
                            uploadAtlas(context, texture.width, texture.height, texture.rgba16f));
                    else
                        resolveTextures.push_back(
                            uploadAtlas(context, texture.width, texture.height, texture.rgba8));
                }
                resolveViews(heap);
            }
            const auto lightBytes = quality.diffuseGrid
                                        ? triangleBegin + detail::DiffuseReservation{}.bytes()
                                        : render::lights::MAX_BYTES + (quality.shadowPages ? render::shadows::MAX_BYTES : 0);
            localData = context.buffer(lightBytes,
                                       D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Local lights",
                                       quality.diffuseGrid || quality.ambientOcclusion || quality.volumes || quality.contactShadows || quality.rayShadows
                                           ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS
                                           : D3D12_RESOURCE_FLAG_NONE);
            lightPrefix = lightBytes;
            probeLight = quality.diffuseGrid;
            if ((quality.diffuseGrid || quality.ambientOcclusion) && !trace) {
                canPoint = readableDepth = true;
            }
            if (quality.contactShadows && !trace) {
                contacts.create(context, config.shaderDirectory);
                readableDepth = true;
            }
            if (quality.rayShadows && !trace && context.raytracing) {
                rayShadows.create(context, config.shaderDirectory);
                readableDepth = true;
            }
            if (quality.diffuseGrid && (quality.temporalScale != TemporalScale::off || quality.upscale))
                (void)diffuse.prepare(context, shaderDirectory, airName, geometry, scene, skin.firstDraw(), DiffuseLight::shared);
        }
        if (quality.computeBend) {
            const auto pose = skin.bindPose();
            bends.create(context, config.shaderDirectory, pose, pose.size());
        }
        if (quality.skinning) {
            if (quality.skinning->vertices()) // A setup that takes actors later may start empty.
                (void)skin.bindPose();
            skins.create(context, config.shaderDirectory, *quality.skinning, scene,
                         (quality.temporalScale != TemporalScale::off || (quality.photometric && quality.upscale)));
        }
        const UINT profiles = alternate ? 2 : 1;
        rtvs.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV,
                    FRAME_COUNT + profiles * COUNT + (colour ? d3d12::SceneColour::TARGETS + 1 : 0));
        if (colour) {
            colour->rtv = FRAME_COUNT + profiles * COUNT;
            colour->create(context, primary.states.mesh.Get(), config.shaderDirectory, quality.sceneSamples,
                           quality.lobes && quality.screenReflections);
            if (alternate && alternate->profile.sceneSamples != quality.sceneSamples)
                colour->create(context, primary.states.mesh.Get(), config.shaderDirectory, alternate->profile.sceneSamples, false);
            colour->views(context, heap);
            colour->targets(context, rtvs);
            if (quality.lobes)
                lobeProgram = int(quality.shaders.size());
        }
        if (quality.scatterBlur)
            scatter.create(context, primary.states.mesh.Get(), config.shaderDirectory, quality.sceneSamples);
        dsv.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 2 * profiles + pageCapacity);
        if (quality.shadowPages)
            allocatePages(quality.shadowPages, quality.pageSize, quality.movingShadows);
        if (trace) {
            rays = std::make_unique<Rays>();
            std::vector<RayPolicy> rules;
            // A live policy can turn any slot into a cutout. Keep candidate tests available.
            for (size_t i = 0; i < scene.draws.size(); ++i)
                rules.push_back({.mask = 3, .opaque = false, .refittable = i >= scene.deform.firstDraw});
            rays->create(context, geometry, rules);
            for (auto& slot : slots)
                slot.acceleration = context.buffer(rays->stagingBytes(), D3D12_RESOURCE_STATE_GENERIC_READ,
                                                   D3D12_HEAP_TYPE_UPLOAD, L"TLAS updates");
        } else {
            lightTargets(primary);
            if (alternate)
                lightTargets(*alternate);
        }
        if (quality.ambientOcclusion) {
            occlusion.create(context, config.shaderDirectory, d3d12::airPrefix(quality), quality.sceneSamples, quality.diffuseGrid);
            readableDepth = true;
        }
        if (quality.volumes) {
            volumes.create(context, config.shaderDirectory, d3d12::airPrefix(quality), quality.shadowPages != 0, quality.sceneSamples, quality.volumes);
            readableDepth = true;
        }
        clearHint = config.offscreenClear;
        display.create(context, static_cast<HWND>(config.window), config.width, config.height);
        if (primary.states.historyState)
            noDetail = historyPair(16);
        resize(config.width, config.height);
        if (quality.outputPass)
            mapping.create(context, config.shaderDirectory, quality.bloomPyramid ? &shared() : nullptr, quality.openSky ? "open-sky-output-ps.dxil" : "output-ps.dxil");
        if (quality.focusBlur)
            focus.create(context, config.shaderDirectory, d3d12::OutputPass::SLOTS);
        if (quality.outlineSamples)
            outlines.create(context, config.shaderDirectory, *primary.states.mesh.Get(), quality.shaders, quality.outlineSamples);
        if (quality.debugDraw)
            debugShapes.create(context, config.shaderDirectory);
        if (primary.states.fogVolume)
            air.create(context);
        if (quality.fogTile)
            fog.create(context, config.shaderDirectory, d3d12::airPrefix(quality), quality.shadowPages != 0, *primary.states.mesh.Get(),
                       quality.sceneSamples, quality.fogTile, quality.fogSlices);
        if (quality.weather) {
            if (quality.environment)
                skyAround = detail::environmentLobes(*quality.environment);
            falling.create(context, config.shaderDirectory, quality.shadowPages != 0, *primary.states.mesh.Get(), quality.sceneSamples);
        }
        state.format = "R8G8B8A8_UNORM sRGB";
    }

    // Decide SDR or HDR for the window and switch the swap chain when it changes.
    void evaluate() {
        static_assert(noexcept(display.probe()), "A display check must never throw out of a frame");
        const auto found = request.hdr == Hdr::off ? detail::DisplayProbe{} : display.probe();
        auto next = po::state(request, found, state, mapping.ready(),
                              {"R16G16B16A16_FLOAT scRGB (linear Rec.709, 1 = 80 nits)", "R8G8B8A8_UNORM sRGB"});
        if (next.hdr != display.hdr()) {
            display.encode(context, rtvs, next.hdr, displayHint(next.hdr));
            rendered = false;
        }
        hdrActive = next.hdr;
        if (hdrActive && overlay)
            overlay->pass.enableHdr(context);
        state = std::move(next);
        context.diagnostics();
    }
    // scRGB value of display white, zero in SDR.
    [[nodiscard]] float hdrScale() const { return hdrActive ? request.paperWhite / detail::scRgbWhite : 0.f; }
    void pageView(const d3d12::Descriptors& table, UINT layers) {
        using namespace d3d12;
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_R32_FLOAT;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2DArray.MipLevels = 1;
        view.Texture2DArray.ArraySize = layers;
        context.gpu->CreateShaderResourceView(shadowDepth.Get(), &view, table.cpu(RESERVED + 1));
    }
    d3d12::Resource pageImage(UINT layers, UINT size, D3D12_RESOURCE_STATES first = d3d12::READ, bool optional = false) {
        using namespace d3d12;
        auto desc = imageDesc(size, size, DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
        desc.DepthOrArraySize = static_cast<UINT16>(layers);
        D3D12_CLEAR_VALUE clear{};
        clear.Format = DEPTH_FORMAT;
        if (optional)
            return context.tryCreate(desc, first, D3D12_HEAP_TYPE_DEFAULT, L"Shadow pages", &clear);
        return context.create(desc, first, D3D12_HEAP_TYPE_DEFAULT, L"Shadow pages", &clear);
    }
    void pageSlices(UINT layers) {
        using namespace d3d12;
        pageView(heap, layers);
        D3D12_DEPTH_STENCIL_VIEW_DESC slice{};
        slice.Format = DEPTH_FORMAT;
        slice.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
        slice.Texture2DArray.ArraySize = 1;
        for (UINT i = 0; i < layers; ++i) {
            slice.Texture2DArray.FirstArraySlice = i;
            context.gpu->CreateDepthStencilView(shadowDepth.Get(), &slice, dsv.cpu(i + 2));
        }
    }
    void allocatePages(UINT layers, UINT size, bool keepStill) {
        shadowDepth = pageImage(layers, size);
        if (keepStill)
            shadowStill = pageImage(layers, size, D3D12_RESOURCE_STATE_COPY_SOURCE);
        pageSlices(layers);
        for (auto& upload : shadowUpload)
            upload = pageUpload();
    }
    // The new pool exists before the queue is drained, so a failure keeps the old one.
    bool resizePages(UINT layers, UINT size, bool optional) {
        requireUsable();
        auto next = pageImage(layers, size, d3d12::READ, optional);
        if (!next)
            return false;
        d3d12::Resource still;
        if (shadowStill) {
            still = pageImage(layers, size, D3D12_RESOURCE_STATE_COPY_SOURCE, optional);
            if (!still)
                return false;
        }
        context.drain();
        shadowDepth = std::move(next);
        shadowStill = std::move(still);
        pageSlices(layers);
        if (views)
            for (const auto& target : views->targets)
                pageView(target.heap, layers);
        if (sets && sets->budget.active())
            pageView(sets->budget.active()->heap, layers);
        context.diagnostics();
        return true;
    }
    // Between the page array, ready to draw, and the layers that hold what stands still.
    std::vector<D3D12_RESOURCE_BARRIER> pageBarriers;
    void copyPages(ID3D12GraphicsCommandList& list, const passes::pages::Batch& updates) {
        constexpr auto DRAWN = D3D12_RESOURCE_STATE_DEPTH_WRITE, FROM = D3D12_RESOURCE_STATE_COPY_SOURCE,
                       INTO = D3D12_RESOURCE_STATE_COPY_DEST;
        const auto turn = [&](bool back) {
            pageBarriers.clear();
            const auto add = [&](ID3D12Resource* resource, UINT layer, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
                D3D12_RESOURCE_BARRIER barrier{};
                barrier.Transition = {resource, layer, back ? after : before, back ? before : after};
                pageBarriers.push_back(barrier);
            };
            updates.copies([&](unsigned layer, bool save) {
                add(shadowDepth.Get(), layer, DRAWN, save ? FROM : INTO);
                if (save)
                    add(shadowStill.Get(), layer, FROM, INTO);
            });
            if (!pageBarriers.empty())
                list.ResourceBarrier(UINT(pageBarriers.size()), pageBarriers.data());
            return !pageBarriers.empty();
        };
        if (!turn(false))
            return;
        updates.copies([&](unsigned slot, bool save) {
            const auto layer = [&](const d3d12::Resource& pages) {
                D3D12_TEXTURE_COPY_LOCATION at{};
                at.pResource = pages.Get();
                at.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                at.SubresourceIndex = slot;
                return at;
            };
            const auto from = layer(save ? shadowDepth : shadowStill), to = layer(save ? shadowStill : shadowDepth);
            list.CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        });
        turn(true);
    }
    d3d12::Resource pageUpload() {
        // Up to 256 update records fit in the same 64 KiB allocation unit.
        return context.buffer(render::shadows::MAX_BYTES + pageCapacity * sizeof(detail::PageFrame),
                              D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Shadow updates");
    }
    ~Impl() {
        try {
            context.drain();
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
        }
    }
    d3d12::Resource makeDepth(unsigned w, unsigned h, UINT samples, bool sceneDepth, bool optional = false) {
        using namespace d3d12;
        D3D12_CLEAR_VALUE clear{};
        clear.Format = DEPTH_FORMAT;
        clear.DepthStencil = {sceneDepth && reverse ? 0.f : 1.f, 0};
        auto desc = imageDesc(w, h, DEPTH_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
        desc.SampleDesc.Count = samples;
        if (sceneDepth && readableDepth)
            desc.Format = DXGI_FORMAT_R32_TYPELESS;
        return optional
            ? context.tryCreate(desc, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_HEAP_TYPE_DEFAULT, L"Upscale raster depth", &clear)
            : context.create(desc, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_HEAP_TYPE_DEFAULT, L"Depth", &clear);
    }
    d3d12::Resource makeColor(unsigned w, unsigned h, UINT samples, bool optional = false) {
        using namespace d3d12;
        D3D12_CLEAR_VALUE clear{};
        clear.Format = HDR_FORMAT;
        auto desc = imageDesc(w, h, HDR_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        desc.SampleDesc.Count = samples;
        return optional
            ? context.tryCreate(desc, READ, D3D12_HEAP_TYPE_DEFAULT, L"Upscale raster lighting and history", &clear)
            : context.create(desc, READ, D3D12_HEAP_TYPE_DEFAULT, L"Lighting and history", &clear);
    }
    void colorViews(const Raster& set, UINT index) {
        auto* image = surface(set, index, nullptr).Get();
        context.gpu->CreateRenderTargetView(image, nullptr, rtvs.cpu(set.rtv + index));
        context.gpu->CreateShaderResourceView(image, nullptr, heap.cpu(set.srv + index));
    }
    void lightTargets(Raster& set) {
        using namespace d3d12;
        const auto size = set.profile.shadowResolution;
        const bool shared = &set != &primary && size == primary.profile.shadowResolution;
        set.lightDepth = shared ? primary.lightDepth : makeDepth(size, size, 1, false);
        context.gpu->CreateDepthStencilView(set.lightDepth.Get(), nullptr, dsv.cpu(set.dsv + 1));
        for (UINT i = NORMALS; i <= FLUX; ++i) {
            set.light[i] = shared ? primary.light[i] : makeColor(size, size, 1);
            colorViews(set, i);
        }
    }
    // A target replaces only the view-sized images. The light map is shared.
    static const d3d12::Resource& surface(const Raster& set, UINT index, d3d12::TargetView* offscreen) {
        if (index < d3d12::HDR)
            return set.light[index];
        return offscreen ? offscreen->images[index - d3d12::HDR] : set.window.color[index - d3d12::HDR];
    }
    void postViews(const Raster& set, const d3d12::Descriptors& table, d3d12::TargetView* offscreen = nullptr) {
        using namespace d3d12;
        if (!offscreen && !set.window.depth)
            return; // A lazy inactive profile has no image descriptors to recreate after a scene edit.
        if (colour)
            for (UINT i = 0; i < 2; ++i) // A render target has one depth for both rasters.
                if (offscreen || i == (&set == &primary ? 0u : 1u))
                    colour->depthView(context, table, offscreen ? offscreen->images[TargetView::DEPTH].Get() : set.window.depth.Get(), i);
        ID3D12Resource* sharp = nullptr;
        if (!surface(set, HISTORY0, offscreen))
            for (const auto& view : upscales)
                if (view.inputColor.Get() == surface(set, HDR, offscreen).Get() && view.part) {
                    sharp = view.part->result();
                    break;
                }
        for (UINT i = 0; i < 2; ++i) {
            const UINT fields[] = {HDR, MOTION, HISTORY0 + 1 - i};
            for (UINT slot = 0; slot < 3; ++slot) {
                auto* image = slot == 2 && sharp ? sharp : surface(set, fields[slot], offscreen).Get();
                D3D12_SHADER_RESOURCE_VIEW_DESC none{};
                none.Format = HDR_FORMAT; none.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                none.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; none.Texture2D.MipLevels = 1;
                context.gpu->CreateShaderResourceView(image, image ? nullptr : &none,
                                                      table.cpu(set.srv + POST_INPUTS + 3 * i + slot));
            }
        }
        if (auto* image = offscreen ? offscreen->reflection.Get() : windowReflection.result.Get(); reflectBase && image) {
            context.gpu->CreateShaderResourceView(image, nullptr, table.cpu(reflectBase));
            const auto& mirror = offscreen ? offscreen->mirror : windowReflection.mirror;
            if (mirror.motion && mirror.motion->GetDesc().SampleDesc.Count == 1)
                context.gpu->CreateShaderResourceView(mirror.motion.Get(), nullptr, table.cpu(reflectBase + 1));
        } else if (reflectBase) {
            // The view profile has no reflections. Never leave a descriptor of a released image.
            D3D12_SHADER_RESOURCE_VIEW_DESC none{};
            none.Format = HDR_FORMAT;
            none.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            none.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            none.Texture2D.MipLevels = 1;
            for (UINT i = 0; i < 2; ++i)
                context.gpu->CreateShaderResourceView(nullptr, &none, table.cpu(reflectBase + i));
        }
    }
    UINT firstResolve() const { return firstMaterial - static_cast<UINT>(resolveTextures.size()); }
    void resolveViews(const d3d12::Descriptors& table) {
        UINT slot = firstResolve();
        for (const auto& texture : resolveTextures)
            context.gpu->CreateShaderResourceView(texture.Get(), nullptr, table.cpu(slot++));
    }
    // Recreate SRVs from resources. Shader-visible heaps cannot be copy sources.
    void reservedViews(const d3d12::Descriptors& table, d3d12::TargetView* offscreen = nullptr) {
        using namespace d3d12;
        for (UINT i = 0; i < COUNT; ++i)
            if (surface(primary, i, offscreen))
                context.gpu->CreateShaderResourceView(surface(primary, i, offscreen).Get(), nullptr, table.cpu(i));
        postViews(primary, table, offscreen);
        if (environment)
            context.gpu->CreateShaderResourceView(environment.Get(), nullptr, table.cpu(RESERVED));
        if (shadowDepth)
            pageView(table, shadowDepth->GetDesc().DepthOrArraySize);
        sky.views(*context.gpu.Get(), table);
        openSky.views(*context.gpu.Get(), table);
        if (atmosphere)
            context.gpu->CreateShaderResourceView(atmosphere.Get(), nullptr, table.cpu(firstMaterial - 1));
        resolveViews(table);
        if (colour)
            colour->views(context, table);
        if (terrainLayers)
            terrainLayers.views(*context.gpu.Get(), table);
        if (pictures)
            pictures.views(*context.gpu.Get(), table);
    }
    // Quality::alternateRaster and lobes exclude each other, so the window has one motion image.
    void scatterViews(UINT slot, d3d12::TargetView* offscreen) {
        if (scatter.ready())
            scatter.views(context, slot, *surface(primary, d3d12::MOTION, offscreen).Get(),
                          offscreen ? offscreen->heap : heap);
    }
    // The blur of a render target counts against what all of them may hold. Without room it draws the edge.
    bool scatterFits(UINT slot, UINT w, UINT h) const {
        return passes::scatter::fits(slot, scatter.fits(slot, w, h), {w, h}, primary.profile.sceneSamples,
                                     views ? views->targets.size() : 0, passes::temporal::targetBudget,
                                     [&](unsigned i, bool replacing) {
                                         return views->targets[i].imageBytes + (replacing ? 0 : scatter.bytes(1 + i));
                                     });
    }
    void targetTables(d3d12::TargetView& target, std::span<const UINT> materials) {
        using namespace d3d12;
        const auto albedo = feedView(true);
        // A monitor's own view keeps the scene textures, so it never samples its attachment.
        const bool monitors = target.shape.material == UINT32_MAX;
        for (const auto m : materials)
            for (UINT j = 0; j < geometry.stride; ++j) {
                ID3D12Resource* feed = nullptr;
                if (monitors && j == 0)
                    for (const auto& other : views->targets)
                        if (other.shape.material == m)
                            feed = other.images[TargetView::COLOR].Get();
                const auto image = j < 3 ? bound[m][j] : geometry.lobeMaps.at(m)[j - 3];
                context.gpu->CreateShaderResourceView(feed ? feed : geometry.textures.at(image).Get(),
                                                      feed ? &albedo : nullptr,
                                                      target.heap.cpu(geometry.materialOffset[m] + j));
            }
    }
    SceneStorage edit(const render::SceneEdit& change) {
        using namespace d3d12;
        requireUsable();
        pickWait.retry();
        hideWait.retry();
        picks.edited();
        if (rays || sets || bent)
            throw std::logic_error("Scene edits need Tracing::raster, Quality::computeBend = false and "
                                   "Quality::materialMaps = false");
        (void)detail::SkinUpload{scene}; // The tail must describe the edited scene.
        skins.follows(scene);
        (void)geometry.collect(context);
        const auto vertices = geometry.vbv.SizeInBytes / sizeof(render::Vertex);
        const auto indices = geometry.ibv.SizeInBytes / sizeof(std::uint32_t);
        const auto result = geometry.edit(context, heap, scene, change);
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
        // New streams need not obey the original alpha bounds. Avoid a full scan on edits.
        if (!change.vertices.empty() || !change.textures.empty())
            solidPageInputs = false;
#endif
        const auto serial = context.latest();
        if (!change.levelsOnly) {
            diffuse.edited(change, vertices, indices, scene);
            rayShadows.scene.edited(change, vertices, indices, scene);
            skin.rebind();
            skins.edited();
        }
        bound = geometry.maps;
        if (result.heapReplaced) {
            reservedViews(heap);
            scatterViews(0, nullptr);
            if (alternate) {
                for (UINT i = 0; i < COUNT; ++i)
                    if (surface(*alternate, i, nullptr))
                        context.gpu->CreateShaderResourceView(surface(*alternate, i, nullptr).Get(), nullptr,
                                                              heap.cpu(alternate->srv + i));
                postViews(*alternate, heap);
            }
        }
        if (views) {
            std::vector<UINT> all(geometry.materialOffset.size());
            for (UINT m = 0; m < all.size(); ++m)
                all[m] = m;
            for (auto& target : views->targets) {
                if (target.heap.count() == heap.count()) {
                    targetTables(target, result.materials);
                    continue;
                }
                Descriptors next;
                next.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, heap.count());
                geometry.retired.push_back({serial, {}, std::move(target.heap), UINT32_MAX, 0});
                target.heap = std::move(next);
                reservedViews(target.heap, &target);
                scatterViews(1 + UINT(&target - views->targets.data()), &target);
                targetTables(target, all);
            }
        }
        if (overlay)
            overlay->pass.refresh(context, geometry.textures, change.textures);
        context.diagnostics();
        UINT64 retiring = geometry.spareImages.held();
        for (const auto& item : geometry.retired)
            retiring += item.bytes;
        return {result.uploaded, geometry.vertexCapacity + geometry.indexCapacity + geometry.bakedCapacity, retiring,
                skins.reserved(),
                result.grew};
    }
    void replaceMaps(std::span<const MaterialMap> maps) {
        if (!sets || sets->budget.failed())
            throw std::logic_error("Material map edits unavailable");
        if (maps.empty()) {
            sets->budget.reset();
            return;
        }
        const detail::MapSet plan(sets->originals.size(), maps);
        ID3D12QueryHeap* start = nullptr;
#ifdef ENGINE_STUDIO_BENCHMARK
        static_assert(d3d12::StudioTimestamps::FRAME_START == 0);
        start = timestamps[cursor].queries.Get();
#endif
        const auto charge = d3d12::measureMaps(*context.gpu.Get(), plan, firstMaterial, geometry.compression);
        sets->budget.replace(charge, [&](auto spare) {
            auto next = geometry.replacePlanned(context, sets->originals, plan, firstMaterial,
                                                std::move(spare), start);
            reservedViews(next->heap);
            context.diagnostics();
            return next;
        });
    }
    std::optional<UINT64> localHeadroom(UINT64 reserved = 0) const noexcept {
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if (FAILED(context.adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)) || !info.Budget)
            return std::nullopt;
        const auto room = info.Budget - std::min(info.CurrentUsage, info.Budget);
        return room - std::min(room, reserved);
    }
    // The window's pair. A failed DXGI query cannot establish headroom for the larger tier.
    d3d12::TemporalPair prepareHistory(unsigned w, unsigned h, UINT64 reserved = 0) const {
        using namespace d3d12;
        TemporalPair pair;
        const auto headroom = localHeadroom(reserved);
        auto budget = std::min(passes::temporal::windowBudget, headroom.value_or(passes::temporal::windowBudget));
        // A separate committed allocation is rounded up for each member.
        const auto alignment = UINT64(D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT);
        budget -= budget % (2 * alignment);
        if (profile.temporalScale == TemporalScale::off)
            return pair;
        const auto bytes = detail::temporalBytes(headroom ? profile.temporalHistory : TemporalHistory::output, w, h,
                                                 UINT64(1) << 27, budget);
        if (!bytes) // Nothing fits. The view draws the stock resolve.
            return pair;
        const auto desc = bufferDesc(bytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        const auto size = 2 * context.gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
        if (size > budget)
            return pair;
        pair = historyPair(bytes, upscalePrepared);
        pair.enhanced = pair.bytes && bytes == UINT64(w) * h * 40;
        return pair;
    }
    d3d12::TemporalPair historyPair(UINT64 bytes, bool optional = false) const {
        d3d12::TemporalPair pair;
        pair.bytes = bytes * 2;
        for (auto& buffer : pair.data) {
            buffer = optional
                ? context.tryBuffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Temporal detail",
                                    D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)
                : context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Temporal detail",
                                 D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            if (!buffer) return {}; // Release a partly prepared pair; the caller records no charge.
        }
        const auto desc = pair.data[0]->GetDesc();
        pair.allocationBytes = 2 * context.gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
        return pair;
    }
    WindowReflection reflectWindow(unsigned w, unsigned h, UINT64 reserved = 0) {
        using namespace d3d12;
        WindowReflection next;
        if (!profile.screenReflections)
            return next;
        next.pyramid = ReflectionPass::image(context, w, h);
        next.range = ReflectionPass::image(context, w, h);
        next.result = ReflectionPass::result(context, w, h);
        next.mirror.prepareTrace(context, w, h);
        if (mirrors)
            next.mirror.prepare(context, w, h, primary.profile.sceneSamples, reverse,
                                localHeadroom(reserved).value_or(passes::temporal::targetBudget), temporalMirror);
        return next;
    }
    // At a view's edit boundary, after its preceding submission has finished.
    // Both previous slots alias sharp for SR: tracing finishes before encode
    // overwrites it. Restoring stock history reinstalls the ordinary pair.
    void reflectionViews(unsigned slot, unsigned w, unsigned h, ID3D12Resource* sharp = nullptr) {
        using namespace d3d12;
        if (!profile.screenReflections)
            return;
        auto* const target = slot ? &views->targets.at(slot - 1) : nullptr;
        const auto& owner = lazyRaster() ? *raster : primary;
        auto* history0 = sharp ? sharp : surface(owner, HISTORY0, target).Get();
        auto* history1 = sharp ? sharp : surface(owner, HISTORY1, target).Get();
        const auto& pyramid = target ? target->pyramid : windowReflection.pyramid;
        const auto& range = target ? target->depthRange : windowReflection.range;
        const auto& result = target ? target->reflection : windowReflection.result;
        if (!history0 || !history1 || !pyramid || !range || !result)
            return;
        reflect.views(context, slot, *history0, *history1, *pyramid.Get(), *range.Get(),
                      *surface(owner, HDR, target).Get(), *surface(owner, MOTION, target).Get(), *result.Get(),
                      target ? target->mirror : windowReflection.mirror, w, h);
    }
    // Call with the queue drained.
    void adoptReflection(WindowReflection&& next, unsigned w, unsigned h) {
        windowReflection = std::move(next);
        reflectionViews(0, w, h);
    }
    // Every committed buffer is rounded up, and a binding holds at most 128 MiB.
    static std::vector<std::uint64_t> shareHistory(std::span<const RenderTarget> shapes, std::uint64_t room, TemporalHistory tier) {
        return passes::temporal::shareTargets(shapes, room, tier, UINT64(1) << 27, D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT);
    }
    // Give prospective targets what the view profile keeps. imageBytes holds the images' charge.
    // A profile edit passes which existing views still keep stock colour history;
    // an absent pair also defers detail storage until the off/fallback path asks.
    void furnish(std::vector<d3d12::TargetView>& next, std::span<const uint8_t> stock = {}) {
        using namespace d3d12;
        if (profile.screenReflections)
            for (auto& view : next) {
                const auto w = view.shape.width, h = view.shape.height;
                view.pyramid = ReflectionPass::image(context, w, h);
                view.depthRange = ReflectionPass::image(context, w, h);
                view.reflection = ReflectionPass::result(context, w, h);
                view.mirror.prepareTrace(context, w, h);
            }
        UINT64 remaining = passes::temporal::targetBudget;
        for (const auto& view : next)
            remaining -= std::min(view.imageBytes, remaining);
        // Attachments are already resident. The card may have less room than the cap leaves.
        // A failed DXGI query cannot establish headroom for the larger tier.
        const auto headroom = localHeadroom();
        remaining = std::min(remaining, headroom.value_or(remaining));
        if (profile.temporalScale != TemporalScale::off) {
            std::vector<RenderTarget> shapes(next.size());
            for (std::size_t i = 0; i != next.size(); ++i)
                if (stock.empty() || stock[i]) shapes[i] = next[i].shape;
            const auto shares = shareHistory(shapes, remaining, headroom ? profile.temporalHistory : TemporalHistory::output);
            for (std::size_t i = 0; i != next.size(); ++i) {
                if (!shares[i]) continue;
                auto& pair = next[i].temporal;
                // Provider fallback checks resident pairs before prepareDetail.
                // Keep those eager. All others wait for their first temporal view.
                if (upscalePrepared) {
                    pair = historyPair(shares[i], true);
                    pair.enhanced = pair.bytes && shares[i] == UINT64(shapes[i].width) * shapes[i].height * 40;
                } else {
                    pair.plan = {shares[i], passes::temporal::pairBytes(shares[i], D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT)};
                }
                const auto charge = pair.plan.charge + pair.allocationBytes;
                next[i].imageBytes += charge;
                remaining -= charge;
            }
        }
        // Earlier views get first choice of the remaining room for optional mirror attachments.
        if (mirrors && profile.screenReflections)
            for (auto& view : next) {
                const auto used = view.mirror.prepare(context, view.shape.width, view.shape.height,
                                                      primary.profile.sceneSamples, reverse, remaining, temporalMirror);
                view.imageBytes += used;
                remaining -= used;
            }
    }
    void reflectTargets() {
        using namespace d3d12;
        if (!views || !profile.screenReflections)
            return;
        for (UINT i = 0; i < views->targets.size(); ++i) {
            const auto& t = views->targets[i];
            reflectionViews(1 + i, t.shape.width, t.shape.height);
        }
    }
    // Replace what `next` keeps differently. The images and pictures of every view stay. Everything
    // new exists before the queue is drained, so a failure keeps the old profile drawing.
    void configureViews(const ViewProfile& next) {
        using namespace d3d12;
        requireUsable();
        const auto old = std::exchange(profile, next);
        try {
            // Save the new profile while SR owns this view. Do not silently
            // reconstruct stock histories that releaseStock() deliberately freed.
            TemporalPair history;
            if (!upscalePrepared || (stockImage(0, 0) && stockImage(0, 1)))
                history = prepareHistory(width, height);
            auto reflection = reflectWindow(width, height);
            std::vector<TargetView> parts;
            if (views) {
                std::vector<RenderTarget> shapes;
                for (const auto& target : views->targets)
                    shapes.push_back(target.shape);
                const auto bytes =
                    checkTargetMemory(context, shapes, primary.profile.sceneSamples, profile.screenReflections,
                                      passes::temporal::targetBudget);
                parts.resize(shapes.size());
                std::vector<uint8_t> stock;
                if (upscalePrepared) stock.resize(shapes.size());
                for (size_t i = 0; i < parts.size(); ++i) {
                    parts[i].shape = shapes[i];
                    parts[i].imageBytes = bytes[i];
                    if (upscalePrepared) {
                        const auto& images = views->targets[i].images;
                        stock[i] = images[TargetView::HISTORY0] && images[TargetView::HISTORY1];
                        for (const UINT image : {TargetView::HISTORY0, TargetView::HISTORY1})
                            if (!images[image]) {
                                const auto desc = targetDesc(shapes[i], image, primary.profile.sceneSamples);
                                const auto absent = context.gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
                                parts[i].imageBytes -= std::min(parts[i].imageBytes, absent);
                            }
                    }
                }
                furnish(parts, stock);
            }
            context.drain();
            temporal = std::move(history);
            adoptReflection(std::move(reflection), width, height);
            postViews(lazyRaster() ? *raster : primary, heap);
            if (sets && sets->budget.active())
                postViews(lazyRaster() ? *raster : primary, sets->budget.active()->heap);
            for (size_t i = 0; i < parts.size(); ++i) {
                auto& target = views->targets[i];
                target.temporal = std::move(parts[i].temporal);
                target.reflection = std::move(parts[i].reflection);
                target.depthRange = std::move(parts[i].depthRange);
                target.pyramid = std::move(parts[i].pyramid);
                target.mirror = std::move(parts[i].mirror);
                target.imageBytes = parts[i].imageBytes;
                postViews(primary, target.heap, &target);
            }
            reflectTargets();
        } catch (...) {
            profile = old;
            throw;
        }
        context.diagnostics();
    }
    bool lazyRaster() const {
        return upscalePrepared && alternate && alternate->profile.sceneSamples != primary.profile.sceneSamples;
    }
    d3d12::Resource& stockImage(unsigned slot, unsigned index) {
        return slot ? views->targets.at(slot - 1).images[d3d12::TargetView::HISTORY0 + index]
                    : raster->window.color[d3d12::HISTORY0 - d3d12::HDR + index];
    }
    d3d12::TemporalPair& stockDetail(unsigned slot) {
        return slot ? views->targets.at(slot - 1).temporal : temporal;
    }
    UINT64& stockColorBytes(unsigned slot) {
        return slot ? views->targets.at(slot - 1).stockColorBytes : raster->window.stockColorBytes;
    }
    UINT64 stockBytes(unsigned slot) {
        return stockColorBytes(slot) + stockDetail(slot).allocationBytes;
    }
    UINT64 viewFence(unsigned slot) const {
        UINT64 serial = 0;
        if (slot) {
            for (const auto& flight : views->targets.at(slot - 1).flights) serial = std::max(serial, flight.slot.serial);
        } else for (const auto& flight : slots) serial = std::max(serial, flight.serial);
        return serial;
    }
    // At an edit boundary only. Do not overwrite descriptors or release a view
    // still referenced by a submitted list. The display keeps its last picture
    // while the fence advances; this does not wait on the device.
    bool releaseStock(unsigned slot) {
        if (!stockBytes(slot)) return true;
        if (!context.finished(viewFence(slot))) return false;
        const auto old = stockBytes(slot);
        if (stockDetail(slot).bytes && slot < upscales.size()) upscales[slot].policy.gaveUp();
        stockImage(slot, 0).Reset(); stockImage(slot, 1).Reset(); stockDetail(slot) = {};
        stockColorBytes(slot) = 0;
        if (!slot && alternate && alternate->profile.sceneSamples == primary.profile.sceneSamples) {
            // A shadow-only alternate borrows these same two images.
            auto& spare = raster == &primary ? *alternate : primary;
            for (unsigned i = 0; i != 2; ++i) spare.window.color[d3d12::HISTORY0 - d3d12::HDR + i].Reset();
            spare.window.stockColorBytes = 0;
        }
        if (slot) {
            auto& target = views->targets.at(slot - 1);
            target.imageBytes -= std::min(target.imageBytes, old);
        }
        return true;
    }
    // Bytes of one stock picture, as the device rounds it up.
    UINT64 stockPicture(upscaling::Extent size) const {
        const auto desc = d3d12::imageDesc(size.width, size.height, d3d12::HDR_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        return context.gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
    }
    // Everything `wanted` or nothing. The caller has checked the fence of this view and its budget.
    passes::temporal::UpscaleHost::Answer restoreStock(unsigned slot, upscaling::Extent size,
                                                       const passes::temporal::UpscaleHost::Wanted& wanted) {
        using namespace d3d12;
        using Answer = passes::temporal::UpscaleHost::Answer;
        const auto refuse = [](const char* what) {
            return Answer{Answer::State::refused, UpscaleReason::memoryRefused, what};
        };
        std::array<Resource, 2> next;
        TemporalPair pair;
        const bool colors = wanted.pictures, fields = wanted.field != 0;
        const auto one = colors ? stockPicture(size) : 0;
        const auto desc = imageDesc(size.width, size.height, HDR_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        D3D12_CLEAR_VALUE clear{}; clear.Format = HDR_FORMAT;
        if (colors) for (auto& image : next) {
            image = context.tryCreate(desc, READ, D3D12_HEAP_TYPE_DEFAULT, L"Upscale fallback history", &clear);
            // Both candidate images die; no size or descriptor was published.
            if (!image) return refuse("The graphics card refused an Upscale fallback history image");
        }
        if (fields) {
            pair = historyPair(wanted.field, true);
            pair.enhanced = wanted.field == UINT64(size.width) * size.height * 40;
            if (!pair.bytes) return refuse("The graphics card refused Temporal detail for the upscale fallback");
        }
        const auto charge = 2 * one + pair.allocationBytes;
        if (colors) {
            for (unsigned i = 0; i != 2; ++i) stockImage(slot, i) = std::move(next[i]);
            stockColorBytes(slot) = 2 * one;
        }
        if (fields) stockDetail(slot) = std::move(pair);
        if (slot) {
            auto& target = views->targets.at(slot - 1);
            target.imageBytes += charge;
            for (unsigned i = 0; i != 2; ++i)
                context.gpu->CreateRenderTargetView(stockImage(slot, i).Get(), nullptr, target.rtvs.cpu(TargetView::HISTORY0 + i));
            postViews(primary, target.heap, &target);
        } else {
            for (unsigned i = 0; i != 2; ++i) colorViews(*raster, HISTORY0 + i);
            if (alternate && alternate->profile.sceneSamples == primary.profile.sceneSamples) {
                auto& spare = raster == &primary ? *alternate : primary;
                for (unsigned i = 0; i != 2; ++i) {
                    spare.window.color[HISTORY0 - HDR + i] = stockImage(0, i);
                    colorViews(spare, HISTORY0 + i);
                }
                spare.window.stockColorBytes = stockColorBytes(0);
            }
            postViews(*raster, heap);
            if (sets && sets->budget.active()) postViews(*raster, sets->budget.active()->heap);
        }
        reflectionViews(slot, size.width, size.height);
        return {};
    }
    static mx::Attachment attachmentShape(const d3d12::Resource& image) {
        const auto shape = image->GetDesc();
        return {{UINT(shape.Width), shape.Height}, shape.SampleDesc.Count};
    }
    bool windowImages(WindowImages& next, unsigned w, unsigned h, UINT samples, bool optional = false) {
        using namespace d3d12;
        next.stockColorBytes = 0;
        next.depth = makeDepth(w, h, samples, true, optional);
        if (!next.depth) {
            if (optional) sampleSwitch.refuse(UpscaleReason::memoryRefused, "The graphics card refused Upscale raster depth; the previous picture is retained");
            return false;
        }
        for (UINT i = HDR; i < COUNT; ++i) {
            next.color[i - HDR] = makeColor(w, h, i == HDR || i == MOTION ? samples : 1, optional);
            if (!next.color[i - HDR]) {
                if (optional) sampleSwitch.refuse(UpscaleReason::memoryRefused, "The graphics card refused Upscale raster lighting and history; the previous picture is retained");
                return false;
            }
        }
        mx::checkAttachments({w, h}, samples, attachmentShape(next.depth), attachmentShape(next.color[0]),
                             attachmentShape(next.color[MOTION - HDR]));
        const auto history = next.color[HISTORY0 - HDR]->GetDesc();
        next.stockColorBytes = 2 * context.gpu->GetResourceAllocationInfo(0, 1, &history).SizeInBytes;
        return true;
    }
    // Called between frames. Descriptors change only after every old user has
    // finished; until the candidate succeeds, the selected profile stays intact.
    bool switchRaster(bool wait) {
        auto* next = raster == &primary ? alternate.get() : &primary;
        if (!next)
            return false;
        if (lazyRaster()) {
            if (sampleSwitch.rests())
                return false;
            // Only direct window submissions read these attachments. Targets
            // own their images and must not postpone a window-only switch.
            if (wait) context.wait(viewFence(0));
            if (!context.finished(viewFence(0))) {
                sampleSwitch.hold(UpscaleReason::notPrepared, "Waiting for the previous view before replacing raster images");
                return false;
            }
            try {
                WindowImages images;
                if (!windowImages(images, width, height, next->profile.sceneSamples, true))
                    return false;
                if (next->deferred) {
                    d3d12::TransportStates states;
                    const auto& deferred = *next->deferred;
                    states.create(context, shaderDirectory, false, deferred.quality, deferred.thin, clusterStore.has_value());
                    next->states = std::move(states);
                    next->deferred.reset();
                }
                if (farthest.ready())
                    farthest.prepareSamples(context, shaderDirectory, next->profile.sceneSamples);
                context.diagnostics();
                next->window = std::move(images);
                windowViews(*next);
                raster->window = {};
            } catch (const DeviceLost&) { throw; }
              catch (const std::bad_alloc&) {
                sampleSwitch.refuse(UpscaleReason::memoryRefused, "The requested raster profile could not allocate its programs");
                return false;
            } catch (const std::exception& e) {
                sampleSwitch.refuse(UpscaleReason::evaluationFailed, e.what());
                return false;
            }
        }
        raster = next;
        sampleSwitch.done();
        write = 0;
        return true;
    }
    // Prewarm the shared scene-colour copy only when the scene already has a consumer.
    // Scenes without transmissive materials or behind-reading shaders keep the 1x1 placeholder until needed.
    [[nodiscard]] bool sceneUsesColour() const {
        if (!colour)
            return false;
        if (colour->seeing)
            return true;
        if (lobeProgram < 0 || (context.software && shadowDepth))
            return false;
        const detail::LobeRoute route{lobeProgram, lobedHosts};
        return std::ranges::any_of(scene.materials, [&](const render::Material& material) {
            return detail::transmissive(material, route);
        });
    }
    // Drain the queue, swap in a prepared transmission copy and rebind every live descriptor table.
    void adoptColour(d3d12::SceneColour::Allocation&& next) {
        if (!colour || !next)
            return;
        context.drain();
        colour->adopt(std::move(next));
        colour->views(context, heap);
        colour->targets(context, rtvs);
        if (views)
            for (const auto& target : views->targets)
                colour->views(context, target.heap);
        if (sets && sets->budget.active())
            colour->views(context, sets->budget.active()->heap);
    }
    // Grow the shared transmission copy to cover a view. Builds the replacement before draining
    // so an allocation failure leaves the existing image and descriptors intact.
    void growColour(unsigned w, unsigned h) {
        if (!colour || colour->fits(w, h))
            return;
        adoptColour(colour->prepare(context, w, h));
    }
    void windowViews(const Raster& set) {
        using namespace d3d12;
        depthStencilView(*context.gpu.Get(), *set.window.depth.Get(), dsv.cpu(set.dsv));
        for (UINT i = HDR; i < COUNT; ++i)
            colorViews(set, i);
        postViews(set, heap);
    }
    void resize(unsigned w, unsigned h) {
        using namespace d3d12;
        if (w == width && h == height)
            return;
        // On the dual path, fail a target allocation before touching either
        // live profile. A shadow-only change can share the window images.
        WindowImages first, second;
        if (lazyRaster()) {
            checkExtent(w, h);
            windowImages(first, w, h, raster->profile.sceneSamples);
        } else if (alternate) {
            checkExtent(w, h);
            windowImages(first, w, h, primary.profile.sceneSamples);
            if (alternate->profile.sceneSamples == primary.profile.sceneSamples)
                second = first;
            else
                windowImages(second, w, h, alternate->profile.sceneSamples);
        }
        TemporalPair history;
        const auto planned = views ? views->pendingHistory() : 0;
        if (primary.states.historyState) {
            checkExtent(w, h);
            history = prepareHistory(w, h, planned);
        }
        SceneColour::Allocation nextColour;
        if (sceneUsesColour() && !colour->fits(w, h)) {
            checkExtent(w, h);
            nextColour = colour->prepare(context, w, h);
        }
        // Only presentTargets clears the window. The hint matches its usual opaque black.
        const auto hint = displayHint(display.hdr());
        display.resize(context, rtvs, w, h, &hint);
        temporal = std::move(history);
        rendered = false;
        if (lazyRaster()) {
            primary.window = {};
            alternate->window = {};
            raster->window = std::move(first);
        } else if (alternate) {
            primary.window = std::move(first);
            alternate->window = std::move(second);
            windowViews(*alternate);
        } else {
            windowImages(primary.window, w, h, primary.profile.sceneSamples);
        }
        if (profile.screenReflections) {
            windowReflection = {}; // Make room first, as for the images above.
            adoptReflection(reflectWindow(w, h, planned), w, h);
        }
        windowViews(lazyRaster() ? *raster : primary);
        // Adopt after display.resize; retain the explicit drain because Display::resize only drains
        // when images[0] is live (not on first resize or after an earlier failed display resize).
        adoptColour(std::move(nextColour));
        scatter.release(0); // It also reads the old motion image.
        lightPoints.release(0);
        // Display::resize drained the queue before releasing the old targets.
        // Spare tables get a fresh prefix on the next edit.
        if (sets && sets->budget.active())
            reservedViews(sets->budget.active()->heap);
        width = w;
        height = h;
        write = 0;
        context.diagnostics();
    }

    void requireUsable() const {
        if (submissionFailed || (views && views->failed))
            throw std::logic_error("Recreate the pipeline after a failed submission");
    }

    d3d12::TargetSet& ensureViews() {
        if (views)
            return *views;
        if (!localData)
            throw std::logic_error("Pipeline render targets require Quality::photometric");
        if (rays)
            throw std::logic_error("Pipeline render targets require Tracing::raster");
        if (sets)
            throw std::logic_error("Pipeline render targets require Quality::materialMaps = false");
        if (bent)
            throw std::logic_error("Pipeline render targets require Quality::computeBend = false");
        auto next = std::make_unique<d3d12::TargetSet>();
        (void)ensureOverlay();
#ifdef ENGINE_STUDIO_BENCHMARK
        if (timestamps[0].queries)
            targetTimer.create(context);
#endif
        views = std::move(next);
        return *views;
    }

    void configureTargets(std::span<const RenderTarget> list) {
        using namespace d3d12;
        requireUsable();
        detail::validateTargets(list, geometry.materialOffset.size(), D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION);
        if (list.empty()) {
            if (views && !views->targets.empty()) {
                context.drain();
                for (UINT i = 1; i < d3d12::OutputPass::SLOTS; ++i) {
                    track.forget(i);
                    if (mapping.ready())
                        mapping.release(i);
                    if (focus.ready())
                        focus.release(i);
                    if (occlusion.ready())
                        occlusion.release(i);
                    if (fog.ready())
                        fog.release(i);
                    if (openSky.ready())
                        openSky.release(i);
                    if (falling.ready())
                        falling.release(i);
                    scatter.release(i);
                    lightPoints.release(i);
                }
                for (UINT i = 0; i < maxTargets; ++i)
                    overlay->pass.setFeed(context, i, nullptr);
                views->targets.clear();
                views->drawn.clear();
            }
            return;
        }
        auto& v = ensureViews();
        if (std::ranges::equal(list, v.targets, {}, {}, &TargetView::shape))
            return;
        const auto& offsets = geometry.materialOffset;
        const UINT descriptors = heap.count(); // Same layout as the window table, spare room included.
        if (descriptors > D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1 / list.size())
            throw std::length_error("Too many materials for this number of pipeline render targets");
        const auto samples = primary.profile.sceneSamples;
        const auto bytes = checkTargetMemory(context, list, samples, profile.screenReflections, passes::temporal::targetBudget);
        if (sceneUsesColour()) {
            unsigned maxW = 0, maxH = 0;
            for (const auto& shape : list) {
                maxW = std::max(maxW, shape.width);
                maxH = std::max(maxH, shape.height);
            }
            growColour(maxW, maxH);
        }

        // Build the whole replacement first. A failure here leaves the current set intact.
        std::vector<UINT> feeds(offsets.size(), UINT32_MAX);
        for (UINT i = 0; i < list.size(); ++i)
            if (list[i].material != UINT32_MAX)
                feeds[list[i].material] = i;
        std::vector<TargetView> next;
        next.reserve(list.size());
        for (size_t i = 0; i < list.size(); ++i) {
            next.push_back(createTarget(context, list[i], samples, reverse, descriptors, readableDepth));
            const auto& images = next.back().images;
            mx::checkAttachments({list[i].width, list[i].height}, samples, attachmentShape(images[TargetView::DEPTH]),
                                 attachmentShape(images[TargetView::HDR]), attachmentShape(images[TargetView::MOTION]));
            next.back().imageBytes = bytes[i];
        }
        furnish(next);
        const auto albedo = feedView(true);
        for (auto& target : next) {
            reservedViews(target.heap, &target);
            // A monitor's own view keeps the scene textures, so it never samples its attachment.
            const bool monitors = target.shape.material == UINT32_MAX;
            for (UINT m = 0; m < offsets.size(); ++m)
                for (UINT j = 0; j < geometry.stride; ++j) {
                    const bool feed = monitors && j == 0 && feeds[m] != UINT32_MAX;
                    const auto image = j < 3 ? bound[m][j] : geometry.lobeMaps.at(m)[j - 3];
                    auto* source = feed ? next[feeds[m]].images[TargetView::COLOR].Get()
                                        : geometry.textures.at(image).Get();
                    context.gpu->CreateShaderResourceView(source, feed ? &albedo : nullptr,
                                                          target.heap.cpu(offsets[m] + j));
                }
        }
        std::vector<uint8_t> drawn(next.size(), 0);
        const auto allocator = context.allocator();
        const auto commands = context.commandList(*allocator.Get());
        for (const auto& target : next)
            clearTarget(*commands.Get(), target);

        // Like resize, retire every frame that can read the old set. This also finishes the clears.
        v.failed = true;
        (void)context.submit(*commands.Get());
        context.drain();
        for (UINT i = 1; i < d3d12::OutputPass::SLOTS; ++i) {
            track.forget(i);
            if (mapping.ready())
                mapping.release(i);
            if (focus.ready())
                focus.release(i);
            if (occlusion.ready())
                occlusion.release(i);
            if (fog.ready())
                fog.release(i);
            if (openSky.ready())
                openSky.release(i);
            if (falling.ready())
                falling.release(i);
            scatter.release(i);
            lightPoints.release(i);
        }
        v.targets = std::move(next);
        v.drawn = std::move(drawn);
        reflectTargets();
        for (UINT i = 0; i < maxTargets; ++i)
            overlay->pass.setFeed(context, i,
                                  i < v.targets.size() ? v.targets[i].images[TargetView::COLOR].Get() : nullptr);
        context.diagnostics();
        v.failed = false;
    }

    // Count window frames once, regardless of how many targets were drawn for the HUD.
    void checkDisplay() {
        if (po::checkDisplay(request.hdr, true, checks)) {
            checks = 0;
            evaluate();
        }
    }

    void presentTargets(const Hud& hud, glm::vec4 clear) {
        using namespace d3d12;
        requireUsable();
        // Validation failures record nothing, so the caller can correct the input and retry.
        validateLighting({.clear = clear});
        auto& v = ensureViews();
        auto& pass = overlay->pass;
        detail::checkHud(hud.quads(), pass.modes(), v.drawn, pass.formats());
        checkDisplay();
        v.failed = true;
        auto& slot = v.slots[v.cursor];
        PassTimer::Submission timed(timing, context);
        auto& list = openCommands(context, slot);
        auto& ring = v.rings[v.cursor];
        ring.reset();
        const auto index = display.acquire();
        auto& window = display.surface(index);
        const auto output = rtvs.cpu(index);
#ifdef ENGINE_STUDIO_BENCHMARK
        // The composite has no light or scene draw. Populate all five slots
        // for the shared readback validator and charge it entirely to resolve.
        targetTimer.mark(list, StudioTimestamps::FRAME_START);
        targetTimer.mark(list, StudioTimestamps::LIGHT_START);
        targetTimer.mark(list, StudioTimestamps::SCENE_START);
        targetTimer.mark(list, StudioTimestamps::RESOLVE_START);
#endif
        transition(list, window, PRESENTING, DRAWING);
        const float scale = hdrScale();
        const po::Surface picture{reinterpret_cast<std::uintptr_t>(&window), {width, height},
                                  std::uint32_t(hdrActive ? HDR_FORMAT : OUTPUT_FORMAT), hdrActive, scale};
        clear = picture.clear(clear);
        if (picture.hdr)
            pass.enableHdr(context);
        {
            const TimedPass hudPass(list, "HUD");
            list.ClearRenderTargetView(output, &clear.x, 0, nullptr);
            pass.draw(context, list, ring, output, width, height, hud.quads(), hud.glyphSheet(), scale);
        }
        transition(list, window, DRAWING, PRESENTING);
#ifdef ENGINE_STUDIO_BENCHMARK
        targetTimer.mark(list, StudioTimestamps::FRAME_END);
#endif
        timed.close(list);
        slot.serial = context.submit(list);
        timed.sent(slot.serial);
#ifdef ENGINE_STUDIO_BENCHMARK
        measureTarget(slot.serial, true);
        lastTargetSerial = slot.serial;
        lastComposition = targetSum;
        targetSum = {};
#endif
        v.cursor = (v.cursor + 1) % v.slots.size();
        posing.presented();
        display.present(context, vsync);
        context.diagnostics();
        rendered = true;
        v.failed = false;
    }

    // The views share one pair of outline images, which must not shrink and grow as they take turns.
    glm::uvec2 largestView() const {
        glm::uvec2 out(width, height);
        if (views)
            for (const auto& target : views->targets)
                out = glm::max(out, glm::uvec2(target.shape.width, target.shape.height));
        return out;
    }

    // Null selects the window path. Throws before anything is recorded.
    d3d12::TargetView* selectTarget(const Packet& packet) {
        if (packet.target == UINT32_MAX)
            return nullptr;
        if (!views || packet.target >= views->targets.size())
            throw std::invalid_argument("Render target out of range");
        auto& target = views->targets[packet.target];
        const auto expected = detail::targetViewport(packet.temporal.scale, target.shape.width, target.shape.height,
                                                     packet.upscalePrepared, packet.upscale);
        if (packet.view.screen.x != float(expected.width) || packet.view.screen.y != float(expected.height))
            throw std::invalid_argument("Prepare the view at its render target size");
        const auto lightBytes = packet.lightWords.size_bytes();
        if (packet.instances.size() != geometry.draws.size() || !lightBytes ||
            lightBytes > render::lights::MAX_BYTES + (packet.diffuseOffset ? packet.reservation.grid : 0))
            throw std::invalid_argument("Invalid render target packet");
        (void)skin.changed(); // Reject a changed vertex or draw range here.
        return &target;
    }

    // Light and integrate the view's fog. Before the scene pass, with its heap bound.
    void fogVolume(d3d12::List& list, const Packet& packet, const Effects& effects, const passes::weather::Camera& airPlan,
                   const detail::Constants& frame, const d3d12::Descriptors& active, D3D12_GPU_VIRTUAL_ADDRESS base, UINT slot,
                   glm::uvec2 size, d3d12::TargetView* offscreen, std::uint32_t parts, passes::fog::Pending& pending) {
        using namespace d3d12;
        FogPass::Inputs in;
        in.frame = base;
        in.lights = localData->GetGPUVirtualAddress();
        in.sunMap = active.gpu(raster->srv + NORMALS);
        in.textures = {surface(*raster, NORMALS, offscreen).Get(), localData.Get()};
        if (shadowDepth) {
            in.pageTable = localData->GetGPUVirtualAddress() + render::lights::MAX_BYTES;
            in.pageAtlas = active.gpu(RESERVED + 1);
            in.textures.push_back(shadowDepth.Get());
        }
        in.owner = offscreen ? static_cast<const void*>(&offscreen->flights[offscreen->cursor])
                             : static_cast<const void*>(&slots[cursor]);
        in.ambient = airPlan.ambient;
        in.gain = frame.reserved[1].x;
        in.cut = passes::view::History::cutsFog(packet.effectCut);
        in.volume = &air.buffer();
        in.parts = parts;
        if (airPlan.clear) {
            in.around = &openSky.shares();
            in.aroundAt = OpenSkyPass::FOG;
        }
        if (airPlan.work.misty)
            in.weather = airPlan.work.medium.air;
        fog.record(context, list, slot, effects.fog, packet.camera, size, in, pending);
    }

    // A frame until the graphics card has it. One that ends before, for example because there is no memory for something
    // that it needs, is given up: the next one can begin, and nothing counts on commands that never ran.
    struct Unsent {
        Impl& my;
        UINT view;                          // The output slot.
        UINT flight = 0;                    // Which of the frames of the view.
        d3d12::List* list = nullptr;        // Once it is open.
        d3d12::UpscalePart* upscale = nullptr;
        d3d12::UpscalePart::Ticket upscaleTicket{};
        bool opened = false;                // The sky has planned it.
        bool sent = false;
        bool vendorSubmitted = false;
        ~Unsent() {
            if (!sent)
                my.giveUp(*this);
        }
    };
    // What a pass notes while it records, and nobody else takes back. The states of images begin and end each list the
    // same, and buffers fall back to COMMON. Painted pictures, skin, clusters, histories of the picture and the field
    // wait for the submission. Gas and fog belong to the scene list, even if a separate display list fails.
    void giveUp(const Unsent& frame) noexcept {
        if (frame.vendorSubmitted && frame.upscale) {
            try { frame.upscale->reset(); } catch (...) {}
        }
        if (!frame.view || frame.vendorSubmitted)
            if (auto* vendors = context.vendors()) vendors->advanceFrame();
        if (frame.upscaleTicket.value) {
            try { frame.upscale->discarded(frame.upscaleTicket); } catch (...) {}
        }
        if (frame.list)
            (void)frame.list->Close(); // An open list keeps its allocator, so no frame could begin again.
        try {
            context.drain(); // Frames on their way may read what this one replaced.
        } catch (const std::exception&) { // It has stopped, and the next call says so. A mistake is in the log.
        }
        if (mapping.ready())
            mapping.abandon();
        if (overlay)
            overlay->pass.lost();
        if (rays)
            rays->lost();
        diffuse.lost();
        rayShadows.scene.lost();
        volumes.lost();
        if (frame.opened)
            openSky.lost(*context.gpu.Get());
        falling.lost();
        hiding.lost(frame.view, frame.flight);
        picks.lost(frame.view, frame.flight);
        if (frame.view)
            views->failed = false; // Nothing of it was sent.
    }

    bool record(const Packet& packet, const Lighting& lights, const Effects& effects, FrameStats::Totals* stats,
                bool separateResolve) {
        using namespace d3d12;
        requireUsable();
        if (sets && sets->budget.failed())
            throw std::logic_error("Recreate the pipeline after a failed submission");
        if (!geometry.retired.empty())
            (void)geometry.collect(context);
        const auto plan = field ? field->prepare(context, packet.field) : FieldPass::Plan{};
        auto* const offscreen = selectTarget(packet);
        const auto poseView = posing.begin(packet.windowFrame, offscreen != nullptr, packet.view.reset, skin);
        passes::pages::Batch pageWork;
        if (shadowDepth) {
            const auto pool = shadowDepth->GetDesc();
            pageWork = {packet.shadowWords, packet.changes, pool.Height, pool.DepthOrArraySize, bool(shadowStill)};
        }
        auto* const flight = offscreen ? &offscreen->flights[offscreen->cursor] : nullptr;
        auto& slot = flight ? flight->slot : slots[cursor];
        const UINT viewWidth = offscreen ? offscreen->shape.width : width;
        const UINT viewHeight = offscreen ? offscreen->shape.height : height;
        const UINT historyWrite = offscreen ? offscreen->write : write;
        auto& detailPair = offscreen ? offscreen->temporal : temporal;
        submittedBytes = detailPair.bytes;
        submittedEnhanced = detailPair.enhanced;
        const auto& states = raster->states;
        const auto resolution = raster->profile.shadowResolution;
        if (!offscreen)
            checkDisplay();
        const UINT outputSlot = offscreen ? 1 + packet.target : 0;
        const po::Mapping finishing(effects, outputSlot, hdrActive, falling.ready() && packet.weather.drops.count > 0,
                                    focus.ready());
        const po::Overlays overlays(outputSlot, packet.outline.active(), packet.debug.active(),
                                    overlay && !overlay->quads.empty(), effects.lastPass != nullptr);
        const bool automatic = finishing.automatic, pyramid = finishing.pyramid;
        const bool defocused = finishing.defocused, raining = finishing.rain;
        auto* const upscale = packet.upscalePrepared && outputSlot < upscales.size() ? &upscales[outputSlot] : nullptr;
        if (upscale) { upscale->lastVendorError = UpscaleReason::none; upscale->lastVendorDetail.clear(); }
        auto* const upPart = upscale ? upscale->part.get() : nullptr;
        const auto resolveRoute = passes::temporal::route(packet.upscale.active, upPart != nullptr, upscale && upscale->policy.stockOnly(),
                                                          [&] { return upPart->vendorActive(); },
                                                          [&] { return upPart->status().spatialReady; });
        const bool fsr = resolveRoute == mx::Resolve::upscale, spatial = resolveRoute == mx::Resolve::spatial;
        const bool vendor = fsr && packet.upscale.active != UpscaleActive::fsr31;
        if (states.upscaleCameras) {
            states.upscaleCameras->begin(fsr);
            if (fsr && states.upscaleCameras->waiting()) return false;
        }
#ifdef RAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE
        const auto& tone = effects.finish;
        const bool revisit = mapping.acceptsTiles(viewWidth, viewHeight) && packet.recoverEdges && !detailPair.enhanced &&
                             raster->profile.sceneSamples == 1 && packet.temporal.width < viewWidth &&
                             packet.temporal.height < viewHeight && !fsr && !spatial && !field &&
                             !automatic && !defocused && !raining && !pyramid && (offscreen || !hdrActive) &&
                             !(reflect.ready() && profile.screenReflections && effects.reflections > 0) &&
                             !effects.openSky.enabled() && effects.measurement == Measurement::none &&
                             detail::finishEnabled(tone) && tone.debug == 0 && tone.layer == PictureLayer::finished &&
                             tone.bloom == 0 && tone.sharpen == 0 && tone.defocus == 0 && tone.shutter == 0;
#else
        constexpr bool revisit = false;
#endif
        const bool linear = finishing.linear(mapping.ready(), revisit);
        // Thin draws come over the resolved picture. Without a resolve that enlarges they belong to the opaque pass.
        const bool thinOverlay = po::foreground(!thin.features.empty(), packet.temporal.scale != TemporalScale::off, fsr);
        const auto surfacePlan = passes::view::surfaces(scene, packet.opaque, packet, effects, {lobeProgram, lobedHosts, seeing, scatter.ready()},
                                                        [&] { return scatterFits(outputSlot, viewWidth, viewHeight); });
        const auto& [route, inspect, copies, scatterMode] = surfacePlan;
        lastScatter = scatterMode;
        late.begin();
        const bool needColour = copies.first, blurs = scatterMode == ScatterMode::blur;
        if (needColour)
            growColour(viewWidth, viewHeight);
        Lighting exposed = lights;
        D3D12_CPU_DESCRIPTOR_HANDLE linearTarget{};
        passes::temporal::ExposureFrame exposure;
        Unsent unsent{*this, outputSlot};
        unsent.upscale = upPart;
        if (mapping.ready()) {
            // Every frame of the view, so the history scale stays current across paths. The reading
            // this frame stores must be here, so scripted runs repeat their pixels.
            if (automatic)
                mapping.await(context, outputSlot, track.wanted(outputSlot));
            mapping.poll(context, [&](UINT at, std::uint32_t generation, const ExposureReading& reading) {
                track.read(at, generation, reading);
            });
            exposed.exposure = exposure.begin(track, outputSlot, lights.exposure, packet.hostCut, automatic);
        }
        if (linear)
            linearTarget = mapping.prepare(context, outputSlot, viewWidth, viewHeight);
        if (linear && pyramid)
            mapping.prepareBloom(context, outputSlot);
        const auto feedbackImage = [&] {
            return mx::feedback(mx::resolve(fsr, spatial),
                                [&] { return surface(*raster, HISTORY0 + historyWrite, offscreen).Get(); },
                                [&] { return surface(*raster, HDR, offscreen).Get(); },
                                [&] { return upPart->result(); });
        };
        if (defocused)
            focus.prepare(context, outputSlot, historyWrite, mapping.image(outputSlot), *feedbackImage(), viewWidth, viewHeight);
        if (overlays.outline) {
            outlines.reserve(context, packet.outline.area, {viewWidth, viewHeight}, largestView());
            if (finishing.hdr)
                outlines.enableHdr(context);
        }
        if (overlays.debug && finishing.hdr)
            debugShapes.enableHdr(context);
        const bool opened = openSky.ready() && effects.openSky.enabled();
        const passes::view::History last{.drawn = !offscreen || views->drawn[packet.target]};
        auto frame = detail::viewConstants(packet, exposed, effects,
            {.shadowResolution = resolution, .firstDraw = skin.firstDraw(), .samples = raster->profile.sceneSamples,
             .output = {viewWidth, viewHeight}, .fsr = fsr, .defocused = defocused, .supersampled = detailPair.enhanced,
             .history = last.color(), .photometric = localData != nullptr,
             .environment = hasEnvironment || opened,
             .strands = localData && lobeProgram >= 0 && detail::anyHair(scene, detail::LobeRoute{lobeProgram, lobedHosts}),
             .alternate = states.alternate.has_value(), .thin = widths != nullptr, .atmosphere = atmosphere != nullptr,
             .pages = shadowDepth != nullptr, .reversed = reverse});
        if (opened) {
            const glm::uvec2 size{packet.temporal.width, packet.temporal.height};
            unsent.opened = true;
            openSky.plan(context, outputSlot, effects.openSky, packet.camera,
                         passes::sky::inputs(frame, exposed, effects, packet.camera, size, packet.effectCut, raster->profile.sceneSamples));
            frame.reserved[0].w = passes::sky::atlasScale(effects, openSky.scale());
        }
        detail::OutputFrame finalPass{};
        if (linear) {
            finalPass = finishing.frame(frame, exposure.pre, exposure.scale, packet.hostCut, outputSlot,
                                        {viewWidth, viewHeight}, finishing.hdr ? state.peak / state.paperWhite : 1.f,
                                        hdrScale(), exposure.frames());
        }
        // Reject CPU tail revisions and unsupported packing before recording.
        const auto skinning = skins.profile(effects.packedMotion, effects.firstPackedDraw);
        auto* const poseOwner = poseView.owns(skinning.count) ? &skins : nullptr;
        if (skinning.count || packet.bend.count)
            (void)skin.bindPose();
        const std::span<const render::Instance> rows = packet.instances;
        const passes::stream::Frame streams(skin, rows, geometry.draws.size(), geometry.vbv.SizeInBytes,
                                            rows.size_bytes(), skinning.count || packet.bend.count);
        slot.stageVertices(context, skin, streams.skin);
        auto& lightStage = flight ? flight->lights : localUpload[cursor];
        const passes::lighting::Upload lightUpload(packet);
        const passes::lighting::Bounce bounceWork(packet.diffuseCells, packet.diffuseField, packet.diffuseWide);
        const auto uploadBytes = lightUpload.bytes();
        if (localData && (!lightStage || lightStage->GetDesc().Width < uploadBytes)) {
            context.wait(slot.serial);
            lightStage = context.buffer(std::bit_ceil(uploadBytes), D3D12_RESOURCE_STATE_GENERIC_READ,
                                        D3D12_HEAP_TYPE_UPLOAD, L"Light changes");
        }
        // A view may be recorded several times before the window path advances,
        // so each flight stages its own table. slot.begin() waits for its last use.
        auto& pageStage = flight ? flight->shadows : shadowUpload[cursor];
        if (shadowDepth && !pageStage)
            pageStage = pageUpload();
        const bool accumulate = packet.view.sampling == render::Sampling::temporal;
        const UINT samples = raster->profile.sceneSamples;
        const auto lightBegin = probeLight ? packet.pointsBegin() : lightPrefix;
        const bool shades = !rays && states.paged;
        const auto lightPlan = passes::view::lights(packet, effects, frame, {lightBegin, lightBegin, UINT64_MAX},
            {.points = canPoint && shades, .contacts = contacts.created() && shades, .occlusion = occlusion.ready()},
            [&] { return depthHolds(states, packet.opaque, {packet.instances, frame}, route, offscreen != nullptr); });
        const auto& [occlude, pointWork, occluder, touching, pointsBegin, contactBegin] = lightPlan;
        const auto atPoints = pointWork.selected;
        const bool points = pointWork.bytes != 0;
        const auto traced = rayShadows.created() && shades ? detail::raysShown(effects, frame, packet.shadowWords) : detail::ContactLights{};
        // The trees of a new scene come in over some frames. The shadow maps draw until they are there.
        d3d12::RayScene::Look casting;
        if (traced.any())
            casting = rayShadows.scene.look(context, scene, geometry, packet.instances, packet.casters, packet.rayLevels,
                                            frame.temporal.z >= 0 ? unsigned(frame.temporal.z) : UINT32_MAX,
                                            [&](unsigned id, const render::Material& material, const render::Instance& inst) {
                                                const auto mesh = packet.store && !packet.choices.empty() ? packet.choices[id].mesh : render::clusters::NONE;
                                                return passes::rays::caster(material, inst,
                                                    {.lobes = colour && !effects.disableLobes,
                                                     .solid = material.shader >= 0 && !packet.motion.moves(material.shader) &&
                                                              states.hosts[size_t(material.shader)].cutDepth,
                                                     .streamed = mesh != render::clusters::NONE && !scene.clusters.meshes[mesh]->away.empty()});
                                            },
                                            [&] { return localHeadroom(); });
        std::optional<passes::rays::Shadows> rayBatch;
        if (traced.any() && casting.ready)
            rayBatch = passes::rays::layout(packet.temporal.width, packet.temporal.height, samples, contactBegin, UINT64_MAX);
        if (rayBatch)
            try {
                rayShadows.prepare(context, *rayBatch);
                reserveLight(rayBatch->coverage.offset + rayBatch->coverage.size);
            } catch (const DeviceLost&) {
                throw;
            } catch (const std::runtime_error&) { // As without memory for the trees.
                rayShadows.scene.pause();
                casting.full = true;
                rayBatch.reset();
            }
        detail::ContactPlan contactPlan;
        detail::RayFrame rayPlan;
        unsigned lamps = 0;
        if (rayBatch)
            rayPlan = detail::rayView(frame, effects, traced, packet.lightWords, packet.shadowWords, packet.temporal.width,
                                      packet.temporal.height, reverse, unsigned(contactBegin / 4), casting.mapped, lamps);
        const auto obstacle = passes::rays::obstacle(
            {.device = rayShadows.created(), .pages = shadowDepth != nullptr, .program = states.paged.has_value(),
             .light = traced.any(), .memory = !casting.full, .binding = rayBatch || !casting.ready,
             .caster = !casting.empty, .built = casting.ready});
        lastRays = passes::rays::shadows(effects.rayShadows.enabled, obstacle, traced.sun, lamps);
        const bool tracing = lastRays.drawn;
        const bool contact = passes::rays::contact(touching.any(), lastRays);
        if (points && !lightPoints.ready(samples))
            lightPoints.add(shared(), d3d12::OutputPass::SLOTS, samples, probeLight, occlusion.ready());
        if (contact && !contacts.ready(samples))
            contacts.add(context, samples);
        if (const auto bytes = lightPlan.bytes(packet, contact, bounceWork))
            reserveLight(bytes);
        if (contact)
            contactPlan = lightPlan.contact(frame, packet, effects, reverse);
        lastContact = contact;
        lastContactLamps = contactPlan.count - unsigned(contactPlan.sun);
        using Occluder = passes::occlusion::Source;
        if (occluder.source == Occluder::points) {
            // This path never binds a field. Retire the drained pair on acceptance.
            if (occlusion.bytes(outputSlot))
                context.drain();
            frame.occlusion = detail::pointOcclusion(occlude.strength, unsigned(pointsBegin / 4),
                                                     packet.temporal.width, packet.temporal.height);
        } else if (occlusion.ready())
            frame.occlusion = occlusion.prepare(
                context, outputSlot, packet.temporal.width, packet.temporal.height, occlude,
                last.cutsOcclusion(packet.effectCut), packet.view.reset,
                detail::occlusionCamera(packet.view.inverseVP, glm::vec3(packet.view.eyeTime)), accumulate, occluder);
        const auto sceneImage = [&](UINT attachment) {
            return reinterpret_cast<std::uintptr_t>(surface(*raster, attachment, offscreen).Get());
        };
        auto& depth = offscreen ? *offscreen->images[TargetView::DEPTH].Get() : *raster->window.depth.Get();
        const auto cameraInputs = [&] {
            return mx::Inputs{reinterpret_cast<std::uintptr_t>(&depth), sceneImage(HDR), sceneImage(MOTION),
                              {sceneImage(HISTORY0 + 1 - historyWrite), sceneImage(HISTORY0 + historyWrite)},
                              fsr ? reinterpret_cast<std::uintptr_t>(upPart->result()) : 0};
        };
        const auto depthDesc = contact ? depth.GetDesc() : D3D12_RESOURCE_DESC{};
        const auto contactCapacity = contact ? localData->GetDesc().Width : 0;
        const auto contactBinding = [&]() -> mx::Binding {
            if (!contact) return {};
            const auto id = reinterpret_cast<std::uintptr_t>(&depth); // The SRV is made from this resource.
            return {id, id, {UINT(depthDesc.Width), depthDesc.Height}, depthDesc.SampleDesc.Count,
                    reinterpret_cast<std::uintptr_t>(localData.Get()), contactCapacity, contactBegin, frame.contact};
        };
        const mx::Camera mixed(
            {.slot = outputSlot, .samples = samples, .raster = {packet.temporal.width, packet.temporal.height},
             .output = {viewWidth, viewHeight}, .reverse = reverse, .points = points, .traced = tracing,
             .occlusion = occluder.source == Occluder::field && occlusion.running(), .current = occlusion.current(),
             .upscale = fsr, .spatial = spatial, .linear = linear},
            cameraInputs(), contact ? &contactPlan : nullptr, contactCapacity);
        mx::Recording cameraWork(cameraOrder, mixed, contactBinding());
        if (blurs && !scatter.fits(outputSlot, viewWidth, viewHeight)) {
            context.drain();
            scatter.allocate(context, outputSlot, viewWidth, viewHeight);
            scatterViews(outputSlot, offscreen);
        }
        const bool reflectionCut = passes::reflection::cut(packet.effectCut, fsr, packet.view.reset);
        const bool preparedTrace = reflect.ready() && profile.screenReflections;
        const auto trace = preparedTrace
            ? passes::reflection::prepare(reflect.history(outputSlot), detail::reflectionStrength(effects),
                                          packet.camera, frame.reserved[1].x, {viewWidth, viewHeight},
                                          reflectionCut, packet.mirror)
            : passes::reflection::Trace{};
        const bool reflecting = trace.active;
        const bool reflectionHistoryValid = trace.usable;
        if (reflecting)
            detail::enableReflections(frame, effects.screenReflections, packet.mirror.moving);
        // A follower or a resting view reads the field as submitted. Do not update the TLAS,
        // consume an upload slot or report a new tracing preference for a skipped dispatch.
        const bool reuseField = packet.diffuseField && packet.diffuseReuse && diffuse.hasField();
        const auto technique = packet.diffuseOffset && !reuseField
                                   ? diffuse.prepare(context, shaderDirectory, airName, geometry, scene, skin.firstDraw(),
                                                     effects.diffuseLight, !packet.probeMasks.empty(), packet.probeRanges)
                                   : DiffuseTechnique::off;
        bool queryContact = false;
#ifndef RAYSYNAPSE_EXPERIMENTAL_PANEL_GI
        queryContact = technique == DiffuseTechnique::hardwareProbes && occluder.rays;
#endif
        if (queryContact)
            occlusion.prepareContact(context, shaderDirectory, airName);
        // The extra resolve constants and the borrowed frame inputs share
        // this slot's fence. Only the programmed paths need a second block.
        const auto post = [&] {
            return po::resolveFrame(frame, lights.ambient, effects.resolve, packet.field,
                                    field ? field->program : FieldProgram{});
        };
        // What the frame can do without asks for its memory before the list opens. Later a refusal costs the frame.
        const UINT flightIndex = unsent.flight = UINT(offscreen ? offscreen->cursor : cursor);
        if (effectContext)
            effectContext->begin(flightIndex);
        const glm::uvec2 pixels{packet.temporal.width, packet.temporal.height};
        const auto airView = passes::view::air(packet, effects, frame,
            opened ? passes::view::Sky{true, openSky.carried(), openSky.lightning(), openSky.cloudy()} : passes::view::Sky{},
            exposed.ambient, hasEnvironment ? fogSky : glm::vec3(0), skyAround, falling.ready(), fog.ready() ? fog.froxelBytes(pixels) : 0);
        const auto& [airPlan, airs] = airView;
        const bool misty = airPlan.work.misty, wetted = airPlan.work.ground, fogged = airPlan.fogged;
        const bool pictured = passes::sky::pictured({.opened = opened, .panorama = sky.ready(), .atmosphere = atmosphereSky.ready(), .fsr = fsr},
                                                    packet.camera, effects);
        const auto opaqueDraws = thin.partition(packet.opaque, inspect, scene);
        const std::span<const render::Draw> triangleDraws = packet.ranges.empty() ? scene.draws : packet.ranges;
        const bool picking = packet.store && packet.picked.active();
        auto* const feed = picking ? packet.store : packet.feed;
        passes::visibility::Occlusion hiddenWork;
        bool culling = packet.hidden.active();
        pyramid::Seen seen;
        if (feed || hiding.ready())
            context.wait(slot.serial);
        if (hiding.ready())
            hiding.collect(outputSlot, flightIndex);
        if (feed) {
            auto& looks = clusterFrame->views;
            passes::visibility::views(looks, frame.vp, pixels, packet.changes, [&] { return packet.shadowWords.front(); });
            pickWait.refuse(); // Unless this returns.
            picks.prepare(context, outputSlot, flightIndex, *feed, packet.picked, looks, pixels, clusterWalk);
            pickWait.retry();
        }
        if (culling && !(farthest.reserve(context, outputSlot, pixels) && hiding.reserve(context, outputSlot, flightIndex, packet.hidden))) {
            hideWait.refuse(packet.hidden); // Every object draws.
            culling = false;
        }
        if (picking || culling)
            seen = farthest.begin(outputSlot, reverse, frame.vp, packet.view.reset);
        if (culling)
            hiding.begin(outputSlot, packet.hidden, frame.vp, pixels, reverse, seen, farthest.address(outputSlot),
                         hiddenWork, visibilityWriter);
        const bool upscaleForeground = fsr && widths;
        bool foregroundDrawn = false;
        const auto foreground = [&] {
            return passes::temporal::Feedback::foreground(frame, viewWidth, viewHeight,
                                                          !thin.radialCoverage && !effects.continuousLighting);
        };
        auto& list = upscaleForeground ? slot.begin(context, std::array{frame, post(), foreground()}, streams.instances)
                     : separateResolve ? slot.begin(context, std::array{frame, post()}, streams.instances)
                                     : slot.begin(context, frame, streams.instances);
        unsent.list = &list;
        auto& flightImports = imports[outputSlot][flightIndex];
        flightImports.retire([&](auto fence) { return context.finished(fence); });
        passes::FrameImports::Recording recording{flightImports};
        PassTimer::Submission timed(timing, context); // After the wait for this slot, so that its times are there.
        fo::Order<fo::d3d12> steps;
        if (fsr) upPart->beginMasks(list);
        if (offscreen)
            views->failed = true; // Cleared once this view is submitted.
        if (pictures)
            pictures.record(context, list, slot.pictures);
        // Hidden bindings stay charged as live. Resize refreshes their descriptor
        // prefix too. Only a submitted set can be hidden, so it has no transfer.
        const auto* current = sets && !sets->hidden ? sets->budget.active() : nullptr;
        const auto& active = offscreen ? offscreen->heap : current ? current->heap : heap;
        const UINT around = opened ? openSky.srv : RESERVED; // Where surfaces find the light from around them.
        auto* transfer = sets && sets->budget.pending() ? current->batch->list.Get() : nullptr;
#ifdef ENGINE_STUDIO_BENCHMARK
        const auto& timer = offscreen ? targetTimer : timestamps[cursor];
        if (!transfer)
            timer.mark(list, StudioTimestamps::FRAME_START);
#endif
        if (opened) {
            steps(fo::sky);
            openSky.encode(context, list, &slot);
            if (fsr && !upPart->prepareClouds(openSky.cloudInputs()))
                return false;
        }
        if (localData) {
            steps(fo::lights);
            auto& stage = lightStage;
            const Mapping mapped(*stage.Get());
            // Each list has a separate ExecuteCommandLists. This buffer decays
            // to COMMON between executions. The first copy promotes it to COPY_DEST.
            lightUpload.record(pointsBegin, [&](auto words, size_t cursor, rhi::ByteRange output) {
                std::memcpy(static_cast<std::byte*>(mapped.data()) + cursor, words.data(), words.size_bytes());
                if (packet.diffuseOffset && output.offset == packet.diffuseBegin() && opened) {
                    if (packet.distantWord) {
                        const auto scale = packet.distantWord + packet.distantScale;
                        std::memcpy(mapped.data() + 4ull * scale, &frame.reserved[0].w, sizeof(float));
                    }
                    if (openSky.shadow()) {
                        const auto word = packet.diffuseOffset + packet.bounceFlags;
                        const std::uint32_t flags = packet.lightWords[word] | packet.bounceClouds;
                        std::memcpy(mapped.data() + 4ull * word, &flags, sizeof(flags));
                    }
                }
                list.CopyBufferRegion(localData.Get(), output.offset, stage.Get(), cursor, output.size);
                if (opened && packet.distantWord && output.offset == packet.diffuseBegin())
                    list.CopyBufferRegion(localData.Get(), lightUpload.gridAddress(packet.distantWord, 16), &openSky.shares(), 0, 64);
            });
            if (shadowDepth) {
                auto& upload = *pageStage.Get();
                const Mapping data(upload);
                std::memcpy(data.data(), packet.shadowWords.data(), packet.shadowWords.size_bytes());
                auto* transforms = static_cast<std::byte*>(data.data()) + render::shadows::MAX_BYTES;
                pageWork.constants<detail::PageFrame>(frame.temporal.z, frame.eyeTime.w, [&](size_t, unsigned layer, const detail::PageFrame& constant) {
                    std::memcpy(transforms + layer * sizeof(constant), &constant, sizeof(constant));
                });
                list.CopyBufferRegion(localData.Get(), render::lights::MAX_BYTES, &upload, 0,
                                      packet.shadowWords.size_bytes());
            }
            transition(list, *localData.Get(), D3D12_RESOURCE_STATE_COPY_DEST, READ);
        }
        auto* const shade = opened ? openSky.shadow() : nullptr; // Of clouds on everything.
        VolumePass::Inputs gas;
        passes::volume::Pending gasWork;
        passes::fog::Pending fogWork;
        const auto submittedScene = [&] {
            gasWork.submitted();
            fogWork.submitted();
        };
        // The images of the clouds cannot do without memory. The smoke can, so it asks after them.
        passes::view::smoke(smoke, packet, effects, frame, airView, samples, "The graphics card has no memory left for more cells",
                            [&] { return volumes.reserve(context, smoke, packet.lamps.size()); });
        if (!smoke.jobs.empty()) {
            gas.frame = slot.upload->GetGPUVirtualAddress();
            gas.lights = localData.Get();
            gas.sunMap = surface(*raster, NORMALS, offscreen).Get();
            if (shadowDepth) {
                gas.pageTable = localData->GetGPUVirtualAddress() + render::lights::MAX_BYTES;
                gas.pageAtlas = shadowDepth.Get();
                gas.pages = shadowDepth->GetDesc().DepthOrArraySize;
            }
            gas.clouds = opened ? openSky.shadow() : nullptr;
            gas.owner = &slot;
            gas.view = outputSlot;
            gas.flight = flightIndex;
            {
                const TimedPass pass(list, "Fire and smoke");
                steps(fo::smoke);
                volumes.step(context, list, smoke, *packet.volumes, gas, gasWork);
                if (opened)
                    volumes.around(context, list, smoke, gas, openSky.shares(), OpenSkyPass::EVERYWHERE);
            }
        }
        steps(fo::pose);
        bool deformed = packet.bend.count != 0;
        if (skinning.count || deformed) {
            const TimedPass pass(list, skinning.count ? "Skinning" : "Bend");
            // A skipped still pose keeps the resident tail and the current BLAS.
            if (skinning.count) {
                deformed = poseOwner && poseOwner->encode(context, list, slot.posing, *geometry.vertices.Get(),
                    skin.offset(), skinning, poseView.reset, offscreen != nullptr, packet.pose);
            } else
                bends.encode(list, *geometry.vertices.Get(), skin.offset(), packet.bend, false);
            if (deformed)
                transition(list, *geometry.vertices.Get(),
                           skins.direct() ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_COPY_DEST,
                           D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER |
                               D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
        } else {
            deformed = slot.updateVertices(list, geometry, streams.skin);
        }
#ifdef ENGINE_STUDIO_BENCHMARK
        // The light phase builds the shadow map or updates the DXR hierarchy.
        timer.mark(list, StudioTimestamps::LIGHT_START);
#endif
        if (deformed)
            rayShadows.scene.posed();
        if (rays) {
            rays->setMasks(packet.masks);
            {
                const TimedPass pass(list, "Ray tracing structures");
                steps(fo::trees);
                rays->update(list, packet.instances, *slot.acceleration.Get(), deformed);
            }
        }
        const auto base = slot.upload->GetGPUVirtualAddress();
        const auto resolveBase = base + (separateResolve ? sizeof(frame) : 0);
        const auto instances = upscaleForeground ? base + 3 * sizeof(frame) : resolveBase + sizeof(frame);
        if (picking || culling)
            farthest.open(list, outputSlot);
        geometry.counting = culling ? &packet.hidden : nullptr;
        geometry.counted = &hiding;
        if (feed)
            picks.begin(list, outputSlot, flightIndex, *feed, packet.picked, *clusterFrame, pixels, samples, reverse, seen, picking ? farthest.address(outputSlot) : 0);
        const d3d12::GpuAddress cloudsOnBounce = airName.empty() ? 0 : shade ? shade->GetGPUVirtualAddress() : air.none();
        uint64_t snapshotBytes = 0;
        if (technique != DiffuseTechnique::off) {
            const TimedPass pass(list, "Bounce light");
            steps(fo::bounce);
            const auto& masks = technique == DiffuseTechnique::hardwareProbes ? packet.probeMasks : packet.masks;
            snapshotBytes = diffuse.encode(list, *localData.Get(), base, cloudsOnBounce, bounceWork,
                                           technique, packet.diffuseReuse, masks, packet.instances, deformed, geometry);
        }
        ID3D12DescriptorHeap* heaps[] = {active.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetGraphicsRootSignature(states.mesh.Get());
        UINT pointsWord = 0;
        const auto setPoints = [&](UINT value) {
            pointsWord = value;
            list.SetGraphicsRoot32BitConstant(DRAW, value, 2);
        };
        const auto clearDrawFlags = [&] {
            pointsWord = 0;
            list.SetGraphicsRoot32BitConstants(DRAW, 2, std::array{0u, 0u}.data(), 1); // Draw::cutDone and points.
        };
        clearDrawFlags();
        list.SetGraphicsRootConstantBufferView(FRAME, base);
        list.SetGraphicsRootShaderResourceView(INSTANCES, instances);
        const auto bindClusters = [&] {
            if (!picking)
                return;
            list.SetGraphicsRootShaderResourceView(states.clusterRoot, picks.drawnAddress());
            list.SetGraphicsRootShaderResourceView(states.clusterRoot + 1, picks.poolAddress());
            list.SetGraphicsRootShaderResourceView(states.clusterRoot + 2, picks.treeAddress());
        };
        bindClusters();
        // Clusters may stand behind something. A view without such ones, or without any, has one round of them.
        const passes::visibility::Recovery recovery{picking && picks.again(outputSlot, flightIndex), culling};
        // What the next draws take from the clusters. Without a view the lists hold ordinary draws alone.
        const auto view = [&](unsigned index, clusters::Current::Rounds rounds = clusters::Current::Rounds::both) {
            if (picking)
                standing.enter(packet.picked, index, scene.draws.size(), recovery.picked(rounds));
            packet.hidden.enter(recovery.hiddenRound(index, rounds));
        };
        // Draw every object, for a view without lists of its own.
        const auto leave = [&] {
            standing.leave();
            packet.hidden.enter(hidden::NONE);
        };
        leave();
        if (localData) {
            list.SetGraphicsRootShaderResourceView(LOCALS, localData->GetGPUVirtualAddress());
            list.SetGraphicsRootDescriptorTable(ATLAS, active.gpu(around));
        }
        // Any buffer serves while the field is off: the shader reads it only with a strength.
        D3D12_GPU_VIRTUAL_ADDRESS cameraField = 0;
        if (states.occlusionField) {
            cameraField = occluder.source == Occluder::field && frame.occlusion.x > 0 && !occlusion.current()
                              ? occlusion.field(outputSlot)
                              : localData->GetGPUVirtualAddress();
            list.SetGraphicsRootShaderResourceView(states.occlusionField, cameraField);
        }
        if (atmosphere)
            list.SetGraphicsRootDescriptorTable(ATMOSPHERE, active.gpu(firstMaterial - 1));
        if (colour)
            list.SetGraphicsRootDescriptorTable(MAPS, active.gpu(colour->srv));
        if (states.reflectTable) {
            list.SetGraphicsRootDescriptorTable(states.reflectTable, active.gpu(RESERVED));
            list.SetGraphicsRootDescriptorTable(states.reflectTable + 1, active.gpu(RESERVED));
        }
        const auto bindPictures = [&](const d3d12::Descriptors& table) {
            if (states.pictures)
                list.SetGraphicsRootDescriptorTable(states.pictures, table.gpu(pictures.base));
        };
        bindPictures(active);
        geometry.bind(list);
        geometry.chosen = packet.ranges;
        const auto drawWith = [&](const d3d12::Descriptors& maps, const auto& ids, const auto& pipelines,
                                  FrameStats::Pass* counts = nullptr, std::span<const render::Draw> ranges = {}) {
            const auto ordinary = [&](std::span<const unsigned> some) {
                geometry.draw(list, maps, some, DRAW, MATERIAL,
                              [&](unsigned, unsigned, unsigned side) {
                                  return Binding{states.upscaleCameras ? states.upscaleCameras->pick(pipelines[side]) : pipelines[side].Get()};
                              }, counts, ranges);
            };
            if (!standing.any())
                return ordinary(ids);
            if (passes::selection::split(standing, ids, culling, own, stand))
                ordinary(own);
            if (stand.empty())
                return;
            const auto triangles = picks.indexView();
            const auto argumentBytes = picks.argumentBytes();
            list.IASetIndexBuffer(&triangles);
            const bool clusterView = effects.finish.debug == int(PictureLayer::clusters);
            bool clusterFlag = false;
            for (const auto id : stand) {
                const auto material = scene.draws[id].material;
                auto* const base = pipelines[geometry.twoSided.at(material) ? 1 : 0].Get();
                const bool showClusters = clusterView && states.hasClusterLayer(base);
                if (showClusters != clusterFlag) {
                    list.SetGraphicsRoot32BitConstant(DRAW, pointsWord | (showClusters ? 2u : 0u), 2);
                    clusterFlag = showClusters;
                }
                const auto& program = showClusters ? states.clusterLayer(context, shaderDirectory, base)
                                                   : states.clustered.at(base);
                list.SetPipelineState(states.upscaleCameras ? states.upscaleCameras->pick(program) : program.Get());
                list.SetGraphicsRootDescriptorTable(MATERIAL, maps.gpu(geometry.materialOffset[material]));
                passes::selection::draw(standing.bin(id), unsigned(packet.picked.parts[clusters::PICTURE].bins.size()),
                                        standing.rounds, argumentBytes, [&](UINT64 offset) { picks.draw(list, offset); });
            }
            if (clusterFlag)
                list.SetGraphicsRoot32BitConstant(DRAW, pointsWord, 2);
            list.IASetIndexBuffer(&geometry.ibv);
        };
        const auto draw = [&](const auto& ids, const auto& pipelines, FrameStats::Pass* counts = nullptr) {
            drawWith(active, ids, pipelines, counts);
        };
        const bool custom = !states.hosts.empty();
        const auto meshBinding = [&] {
            return mr::Binding{cameraInputs(), {geometry.vbv.BufferLocation, geometry.ibv.BufferLocation, instances}};
        };
        const mr::Surfaces materialPass(cameraWork, meshBinding().mesh, scene, states.hosts.size(), route, seeing);
        // sampleCutouts tests stock cutouts only when shading them.
        const bool cutsFirst = states.cutDepth && !states.masked;
        const auto depthFirst = [&](std::span<const unsigned> visible, bool solids, bool mirror = false,
                                    std::vector<std::uint8_t>* marks = nullptr) {
            const auto allowed = [&](mr::Program program) {
                return program.host < 0 ? bool(states.paged) : bool(states.hosts[size_t(program.host)].cutDepth);
            };
            const auto select = [&](auto ids, mr::Program program, auto emit) {
                using Choice = const TransportStates::Sides*;
                // The mirror's clipping plane applies even to whole surfaces.
                if (program.host < 0) {
                    const Choice whole = effects.jointFiltering ? nullptr : mirror ? &*states.cutDepth :
                                         solids ? &*states.solidDepth : nullptr;
                    return emit(ids, whole, cutsFirst ? &*states.cutDepth : nullptr);
                }
                const auto& host = states.hosts[size_t(program.host)];
                layered(list, active, ids, program.shader, [&](auto part) {
                    emit(part, mirror ? &*host.cutDepth : solids ? &*host.solidDepth : nullptr, &*host.cutDepth);
                });
            };
            materialPass.depth(meshBinding(), visible, detail::Holes(packet.instances, frame), marks, allowed,
                               select, [&](auto ids, const auto& pipeline) { draw(ids, pipeline); });
        };
        bool pointsDrawn = false; // The probe light of this view is at its light points.
        // The colour of a host surface, behind that depth where it went first.
        const auto hostDraws = [&](std::span<const unsigned> ids, int shader, const TransportStates::Sides& once,
                                   const TransportStates::Sides& shaded, bool whole, FrameStats::Pass* counts = nullptr) {
            const auto emit = [&](std::span<const unsigned> part, bool first) {
                using Choice = const TransportStates::Sides*;
                detail::drawOpaque(part, detail::Holes(packet.instances, frame), Choice(first && whole ? &shaded : &once),
                                   first ? std::optional<Choice>(&shaded) : std::nullopt,
                                   [&](auto some, Choice chosen) {
                                       list.SetGraphicsRoot32BitConstant(DRAW, chosen == &shaded, 1);
                                       setPoints(chosen == &shaded && pointsDrawn ? 1u : 0u);
                                       draw(some, *chosen, counts);
                                   });
            };
            const int own = route.host(shader);
            const bool first = own < 0 ? states.paged.has_value() : states.hosts[size_t(own)].cutDepth.has_value();
            if (route.lobed(shader))
                detail::splitGlass(ids, scene, [&](auto part, bool glass) { emit(part, first && !glass); });
            else
                layered(list, active, ids, shader, [&](auto part) { emit(part, first); });
            clearDrawFlags();
        };
        if (shadowDepth) {
            if (!pageWork.empty()) {
                steps(fo::pages);
                const auto matrices = pageStage->GetGPUVirtualAddress() + render::shadows::MAX_BYTES;
                // Pages outlive this view. Cut masks with the original maps so a
                // monitor feed bound for one target never reaches the shared pool.
                const auto& maps = offscreen ? heap : active;
                const auto select = [&](const d3d12::Descriptors& table) {
                    ID3D12DescriptorHeap* bindings[] = {table.get()};
                    list.SetDescriptorHeaps(1, bindings);
                    list.SetGraphicsRootDescriptorTable(ATLAS, table.gpu(around));
                    if (atmosphere)
                        list.SetGraphicsRootDescriptorTable(ATMOSPHERE, table.gpu(firstMaterial - 1));
                    if (colour)
                        list.SetGraphicsRootDescriptorTable(MAPS, table.gpu(colour->srv));
                    // Every bound table must lie in the heap that is set, also one these draws
                    // do not read.
                    if (states.reflectTable) {
                        list.SetGraphicsRootDescriptorTable(states.reflectTable, table.gpu(RESERVED));
                        list.SetGraphicsRootDescriptorTable(states.reflectTable + 1, table.gpu(RESERVED));
                    }
                    bindPictures(table);
                };
                if (offscreen)
                    select(maps);
                const auto side = packet.shadowWords.front();
                viewport(list, side, side);
                transition(list, *shadowDepth.Get(), READ, D3D12_RESOURCE_STATE_DEPTH_WRITE);
                const auto render = [&](size_t change, const render::shadows::Update& update,
                                        std::span<const unsigned> casting, bool clear) {
                    const TimedPass pass(list, "Shadow page");
                    view(clusters::Lists::page(change, !clear), clusters::Current::Rounds::first);
                    const auto layer = dsv.cpu(2 + update.slot);
                    list.OMSetRenderTargets(0, nullptr, FALSE, &layer);
                    if (clear)
                        list.ClearDepthStencilView(layer, D3D12_CLEAR_FLAG_DEPTH, 0, 0, 0, nullptr);
                    list.SetGraphicsRootConstantBufferView(FRAME, matrices + update.slot *
                                                                                 sizeof(detail::PageFrame));
                    detail::splitShaders(casting, scene, custom, effects.disableLobes ? -1 : lobeProgram, [&](auto ids, int shader) {
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
                        // Stock psPage only discards below the resolved alpha cutoff. Check every
                        // instance before material batching, including overrides on shared meshes.
                        // Cluster draws use their own vertex program. Keep their usual caster.
                        if (shader < 0 && states.solidCaster && solidPageInputs && !standing.any() &&
                            std::ranges::all_of(ids, [&](unsigned id) { return packet.instances[id].base.a >= 0; })) {
                            detail::drawOpaque(ids, detail::Holes(packet.instances), states.caster, {}, [&](auto part, const auto& chosen) {
                                drawWith(maps, part, chosen, nullptr, update.ranges);
                            }, nullptr, &*states.solidCaster);
                            return;
                        }
#endif
                        drawWith(maps, ids, shader < 0 ? states.caster : states.hosts[size_t(shader)].caster, nullptr,
                                 update.ranges);
                    });
                };
                pageWork.turns(picking ? &packet.picked : nullptr, [&](unsigned turn) {
                    const TimedPass pass(list, "Pick clusters for shadows");
                    picks.pick(list, outputSlot, flightIndex, turn, instances, clusterWalk);
                }, [&](const auto& pages) {
                    pages.record(render, [&](const auto& batch) { copyPages(list, batch); });
                });
                transition(list, *shadowDepth.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, READ);
                list.SetGraphicsRootConstantBufferView(FRAME, base);
                if (offscreen)
                    select(active);
                leave();
            }
            list.SetGraphicsRootShaderResourceView(PAGE_TABLE, localData->GetGPUVirtualAddress() +
                                                                   render::lights::MAX_BYTES);
            list.SetGraphicsRootDescriptorTable(DEPTH_PAGES, active.gpu(RESERVED + 1));
        }
        const auto rtv = [&](UINT i) {
            return offscreen && i >= HDR ? offscreen->rtvs.cpu(i - HDR) : rtvs.cpu(raster->rtv + i);
        };
        const auto start = [&](UINT id, UINT zslot, const glm::vec4& clear, bool keepDepth = false) {
            for (UINT i = id; i <= id + 1; ++i)
                transition(list, *surface(*raster, i, offscreen).Get(), READ, DRAWING);
            const auto first = rtv(id);
            const auto z = offscreen && zslot == 0 ? offscreen->dsv.cpu(0) : dsv.cpu(raster->dsv + zslot);
            list.OMSetRenderTargets(2, &first, TRUE, &z);
            constexpr float black[4]{};
            list.ClearRenderTargetView(first, &clear.x, 0, nullptr);
            list.ClearRenderTargetView(rtv(id + 1), black, 0, nullptr);
            if (!keepDepth)
                list.ClearDepthStencilView(z, D3D12_CLEAR_FLAG_DEPTH, zslot == 0 ? mixed.clear : 1.f, 0, 0,
                                           nullptr);
        };
        const auto finish = [&](UINT id) {
            for (UINT i = id; i <= id + 1; ++i)
                transition(list, *surface(*raster, i, offscreen).Get(), DRAWING, READ);
        };
        if (rays) {
            list.SetGraphicsRootShaderResourceView(HIERARCHY, rays->address());
            list.SetGraphicsRootShaderResourceView(VERTICES, geometry.vertices->GetGPUVirtualAddress());
            list.SetGraphicsRootShaderResourceView(INDICES, geometry.indices->GetGPUVirtualAddress());
            list.SetGraphicsRootShaderResourceView(OFFSETS, geometry.hitDraws->GetGPUVirtualAddress());
            list.SetGraphicsRootDescriptorTable(MAPS, active.gpu(firstMaterial));
        } else {
            const TimedPass pass(list, "Reflective shadow map");
            steps(fo::sun);
            viewport(list, resolution, resolution);
            start(NORMALS, 1, glm::vec4(0));
            detail::splitShaders(packet.shadows[0], scene, custom, effects.disableLobes ? -1 : lobeProgram, [&](auto ids, int shader) {
                layered(list, active, ids, shader, [&](auto part) {
                    draw(part, shader < 0 ? states.light : states.hosts[size_t(shader)].light);
                });
            });
            finish(NORMALS);
            list.SetGraphicsRootDescriptorTable(SUN, active.gpu(raster->srv + NORMALS));
        }
        if (fog.ready() && !fogged)
            fog.disable(outputSlot, fogWork);
        bool reflectReady = false; // The reflections of this view are there to read.
        bool measured = false;     // The surfaces that draw now find the distance of the solid scene in the second table.
        const auto secondTable = [&](bool reflections) {
            return active.gpu(measured ? colour->srv + SceneColour::VIEWS : reflections && packet.mirror.moving ? reflectBase + 1 : RESERVED);
        };
        // Everything the scene programs read, after a pass with its own descriptors and signature.
        const auto rebind = [&] {
            list.SetDescriptorHeaps(1, heaps);
            list.SetGraphicsRootSignature(states.mesh.Get());
            clearDrawFlags();
            list.SetGraphicsRootConstantBufferView(FRAME, base);
            list.SetGraphicsRootShaderResourceView(INSTANCES, instances);
            list.SetGraphicsRootShaderResourceView(LOCALS, localData->GetGPUVirtualAddress());
            list.SetGraphicsRootDescriptorTable(ATLAS, active.gpu(around));
            list.SetGraphicsRootDescriptorTable(SUN, active.gpu(raster->srv + NORMALS));
            if (states.occlusionField)
                list.SetGraphicsRootShaderResourceView(states.occlusionField, cameraField);
            if (atmosphere)
                list.SetGraphicsRootDescriptorTable(ATMOSPHERE, active.gpu(firstMaterial - 1));
            if (colour)
                list.SetGraphicsRootDescriptorTable(MAPS, active.gpu(colour->srv));
            if (states.reflectTable) {
                list.SetGraphicsRootDescriptorTable(states.reflectTable, active.gpu(reflectReady ? reflectBase : RESERVED));
                list.SetGraphicsRootDescriptorTable(states.reflectTable + 1, secondTable(reflectReady));
            }
            if (shadowDepth) {
                list.SetGraphicsRootShaderResourceView(PAGE_TABLE, localData->GetGPUVirtualAddress() + render::lights::MAX_BYTES);
                list.SetGraphicsRootDescriptorTable(DEPTH_PAGES, active.gpu(RESERVED + 1));
            }
            if (states.fogVolume)
                list.SetGraphicsRootShaderResourceView(states.fogVolume, air.address());
            bindPictures(active);
            bindClusters();
            geometry.bind(list);
        };
        steps(fo::air);
        if (const auto* const above = airPlan.work.shelter) {
            // The map of what keeps rain away. Its draws are those of a shadow page.
            const bool drawn = falling.shelter(context, list, outputSlot, *above, frame.temporal.z, frame.eyeTime.w, &slot, [&](List&, GpuAddress constants) {
                list.SetGraphicsRootConstantBufferView(FRAME, constants);
                leave();
                detail::splitShaders(above->draws, scene, custom, effects.disableLobes ? -1 : lobeProgram, [&](auto ids, int shader) {
                    drawWith(active, ids, shader < 0 ? states.caster : states.hosts[size_t(shader)].caster, nullptr, above->ranges);
                });
            });
            const auto strike = opened ? openSky.strike() : detail::FlashHead{};
            if (strike.base.w > 0)
                falling.shade(context, list, outputSlot, detail::shadeHead(above->place, packet.camera.eye, strike.base, strike.foot), drawn, &slot);
            if (drawn || strike.base.w > 0)
                rebind();
        }
        if (states.fogVolume) {
            air.begin(context, list, airs, fogged, &slot);
            if (shade) {
                const auto copy = passes::weather::cloudCopy(airs, shade->GetDesc().Width, air.bytes());
                list.CopyBufferRegion(&air.buffer(), copy.target, shade, copy.source, copy.bytes);
            }
            if (airPlan.sharing())
                falling.share(context, list, outputSlot, air, airs, airPlan.work, opened ? &openSky.shares() : nullptr,
                              OpenSkyPass::EVERYWHERE, &slot);
            air.open(list);
            if (fogged) {
                const TimedPass pass(list, "Fog");
                steps(fo::fog);
                fogVolume(list, packet, effects, airPlan, frame, active, base, outputSlot, pixels, offscreen, airs.bits, fogWork);
            }
            if (airPlan.clear)
                openSky.farAir(context, list, air.buffer(), airs, &slot);
            air.close(list);
            list.SetGraphicsRootShaderResourceView(states.fogVolume, air.address());
        }
        if (smoke.any()) {
            const TimedPass pass(list, "Light on smoke");
            steps(fo::smokeLight);
            volumes.shine(context, list, smoke, gas);
            rebind();
        }
        if (airPlan.clear) // The far air brought its own heap.
            rebind();
        // `constants`: those of the view that the targets belong to.
        const auto drawSky = [&](D3D12_GPU_VIRTUAL_ADDRESS constants, bool mirrored) {
            if (opened) {
                openSky.draw(context, list, constants, samples, reverse, mirrored);
                rebind();
            } else if (sky.ready()) {
                sky.draw(list, active, MATERIAL, DRAW, reverse);
            } else {
                atmosphereSky.drawAtmosphere(list, DRAW, reverse);
            }
        };
#ifdef ENGINE_STUDIO_BENCHMARK
        timer.mark(list, StudioTimestamps::SCENE_START);
#endif
        viewport(list, packet.temporal.width, packet.temporal.height);
        // Give the graphics root its tables again after a compute pass with a heap of its own.
        const auto restore = [&](bool reflections) {
            list.SetDescriptorHeaps(1, heaps);
            list.SetGraphicsRootDescriptorTable(ATLAS, active.gpu(around));
            list.SetGraphicsRootDescriptorTable(SUN, active.gpu(raster->srv + NORMALS));
            if (atmosphere)
                list.SetGraphicsRootDescriptorTable(ATMOSPHERE, active.gpu(firstMaterial - 1));
            if (colour)
                list.SetGraphicsRootDescriptorTable(MAPS, active.gpu(colour->srv));
            if (states.reflectTable) {
                list.SetGraphicsRootDescriptorTable(states.reflectTable, active.gpu(reflections ? reflectBase : RESERVED));
                list.SetGraphicsRootDescriptorTable(states.reflectTable + 1,
                                                    active.gpu(reflections && packet.mirror.moving ? reflectBase + 1 : RESERVED));
            }
            if (shadowDepth)
                list.SetGraphicsRootDescriptorTable(DEPTH_PAGES, active.gpu(RESERVED + 1));
            bindPictures(active);
        };
        if (picking) {
            const TimedPass pass(list, "Pick clusters");
            steps(fo::clusters);
            picks.pick(list, outputSlot, flightIndex, clusters::PICTURE, instances, clusterWalk);
        }
        recovery.record(packet.hidden.looks(), [&] {
            const auto z = offscreen ? offscreen->dsv.cpu(0) : dsv.cpu(raster->dsv);
            TimedPass nearest(list, "Depth");
            steps(fo::visibility);
            list.OMSetRenderTargets(0, nullptr, FALSE, &z);
            list.ClearDepthStencilView(z, D3D12_CLEAR_FLAG_DEPTH, reverse ? 0.f : 1.f, 0, 0, nullptr);
            view(clusters::Lists::CAMERA, clusters::Current::Rounds::first);
            depthFirst(opaqueDraws, true);
        }, [&] {
            const TimedPass pass(list, "Depth pyramid");
            farthest.cover(context, list, outputSlot, flightIndex,
                           offscreen ? *offscreen->images[TargetView::DEPTH].Get() : *raster->window.depth.Get(),
                           passes::visibility::Depth(samples));
        }, [&] {
            const TimedPass pass(list, "Pick clusters again");
            picks.pickAgain(list, outputSlot, flightIndex, instances, clusterWalk);
        }, [&] {
            const TimedPass pass(list, "Look for hidden objects");
            hiding.look(list, hiddenWork);
        }, [&](bool missing) {
            restore(false);
            view(clusters::Lists::CAMERA, clusters::Current::Rounds::second);
            if (missing) {
                const TimedPass pass(list, "Depth");
                depthFirst(opaqueDraws, true);
            }
            cameraWork.stored(cameraInputs(), mx::Producer::visibility);
        });
        view(clusters::Lists::CAMERA);
        if (reflecting) {
            const auto& previous = reflect.history(outputSlot);
            auto cfg = trace.constants(previous, packet.camera, effects.screenReflections, {packet.temporal.width, packet.temporal.height},
                                       ReflectionPass::levels(viewWidth, viewHeight), accumulate, wetted);
            // `after` says that the depth of all of them is there.
            const auto capture = [&](const auto& visible, bool mirror = false, bool after = false) {
                // What the plane cuts must not leave its depth, or it hides the reflection behind it.
                const bool clip = mirror && states.paged && !effects.jointFiltering;
                if (!after)
                    depthFirst(visible, false, mirror);
                // Only a mirrored view needs the light. Both have the same surface, so either can record it.
                const auto* const stock = !states.paged ? nullptr : !mirror && states.records ? &*states.records : &*states.paged;
                detail::splitShaders(visible, scene, custom, route, [&](auto run, int shader) {
                    if (shader >= 0) {
                        const auto& host = states.hosts[size_t(shader)];
                        const bool own = !mirror && host.records;
                        hostDraws(run, shader, own ? host.records->opaque : host.opaque,
                                  own ? host.records->shaded : host.shaded, mirror || after);
                    } else
                        detail::drawOpaque(run, detail::Holes(packet.instances, frame), !stock ? states.opaque : clip || after ? stock->shaded : stock->opaque,
                                           cutsFirst ? std::optional(stock->shaded) : states.masked,
                                           [&](auto ids, const auto& psos) { draw(ids, psos); },
                                           effects.jointFiltering ? &states.integrated.value() : nullptr);
                });
            };
            auto& targetMirror = offscreen ? offscreen->mirror : windowReflection.mirror;
            const bool mirrorActive = packet.mirror.index != UINT32_MAX;
            std::optional<detail::Constants> mirrored;
            if (mirrorActive) {
                if (!targetMirror.radiance)
                    throw std::logic_error("Missing reflection plane target");
                detail::mirrorTrace(cfg, packet.mirror, frame,
                                    effects.reflections);
                mirrored = detail::mirrorConstants(frame, packet.mirror, previous.source, reflectionCut);
            }
            steps(fo::surfaces);
            const auto address =
                reflect.upload(outputSlot, flightIndex, cfg, frame,
                               mirrored ? &*mirrored : nullptr);
            if (mirrorActive) {
                const TimedPass pass(list, "Mirrored view");
                list.SetGraphicsRootConstantBufferView(
                    FRAME, address + ReflectionPass::STRIDE);
                viewport(list, packet.mirror.size.x, packet.mirror.size.y);
                targetMirror.begin(list, reverse);
                leave();
                capture(packet.mirrorDraws, true);
                view(clusters::Lists::CAMERA);
                if (pictured)
                    drawSky(address + ReflectionPass::STRIDE, true);
                targetMirror.end(list);
                viewport(list, packet.temporal.width, packet.temporal.height);
            }
            TimedPass surfaces(list, "Reflection surfaces");
            list.SetGraphicsRootConstantBufferView(FRAME, address + 256);
            start(HDR, 0, glm::vec4(0), cameraWork.hasDepth());
            if (packet.captureFront()) {
                const auto depthPlan = mr::Front::prepare(
                    receivers, packet.opaque, packet.receivers, triangleDraws, scene.draws.size(),
                    {packet.temporal.width, packet.temporal.height}, cameraWork.hasDepth(), false,
                    [&](auto& ahead) { depthFirst(packet.opaque, true, false, &ahead); });
                if (depthPlan.fill)
                    depthFirst(receivers.depth, true);
                capture(receivers.whole);
                if (depthPlan.fill && depthPlan.first)
                    depthFirst(receivers.behind, true);
                capture(receivers.behind, false, depthPlan.first);
                capture(packet.panes);
            }
            finish(HDR);
            if (packet.captureFront()) {
                const bool eligible = mr::separateDepth(bool(states.paged), inspect, effects.jointFiltering);
                const auto covered = [&] {
                    return materialPass.covers(eligible, packet.opaque, opaqueDraws, packet.panes).store;
                };
                cameraWork.stored(cameraInputs(), mr::ReflectionDepth::producer(points, receivers.whole, covered));
            }
            surfaces.end();
            TimedPass follow(list, "Trace reflections");
            steps(fo::reflections);
            auto& output = offscreen ? offscreen->reflection : windowReflection.result;
            auto& prefiltered = offscreen ? offscreen->pyramid : windowReflection.pyramid;
            auto& bounds = offscreen ? offscreen->depthRange : windowReflection.range;
            auto& previousReflection = fsr ? *upPart->result() : *surface(*raster, HISTORY0 + 1 - historyWrite, offscreen).Get();
            if (fsr)
                transition(list, previousReflection, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, READ);
            reflect.computeTrace(list, outputSlot, 1 - historyWrite, address,
                                 *surface(*raster, HDR, offscreen).Get(), *surface(*raster, MOTION, offscreen).Get(),
                                 previousReflection, *output.Get(),
                                 *prefiltered.Get(), *bounds.Get(), targetMirror, cfg);
            if (fsr)
                transition(list, previousReflection, READ, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            follow.end();
            list.SetDescriptorHeaps(1, heaps);
            list.SetGraphicsRootConstantBufferView(FRAME, base);
            list.SetGraphicsRootDescriptorTable(ATLAS, active.gpu(around));
            list.SetGraphicsRootDescriptorTable(SUN, active.gpu(raster->srv + NORMALS));
            list.SetGraphicsRootDescriptorTable(states.reflectTable, active.gpu(reflectBase));
            if (packet.mirror.moving)
                transition(list, *targetMirror.motion.Get(), DRAWING, READ);
            list.SetGraphicsRootDescriptorTable(states.reflectTable + 1,
                                                active.gpu(packet.mirror.moving ? reflectBase + 1 : RESERVED));
            if (shadowDepth)
                list.SetGraphicsRootDescriptorTable(DEPTH_PAGES, active.gpu(RESERVED + 1));
            if (colour)
                list.SetGraphicsRootDescriptorTable(MAPS, active.gpu(colour->srv));
            bindPictures(active);
        }
        reflectReady = reflecting;
        start(HDR, 0, glm::vec4(0), cameraWork.hasDepth());
        // Lamps, the built-in point light and bodies that shade a frame take registers from every pixel.
        const bool sunOnly = packet.shadeOffset == 0 && !detail::localPages(packet.shadowWords);
        const auto* const stock = !states.paged ? nullptr : sunOnly && states.bare ? &*states.bare : &*states.paged;
        const auto& solid = inspect ? states.layers.value() : stock ? stock->opaque : states.opaque;
        const bool early = stock || std::ranges::any_of(states.hosts, [](const auto& host) { return host.cutDepth.has_value(); });
        const bool whole = cameraWork.hasDepth() || mixed.prepass || recovery.active() ||
                           (mr::separateDepth(early, inspect, effects.jointFiltering) &&
                            detail::depthPays(opaqueDraws, triangleDraws, packet.temporal.width, packet.temporal.height));
        const bool cutFirst = stock && cutsFirst && !inspect;
        const std::optional<TransportStates::Sides> holes =
            cutFirst ? std::optional(stock->shaded) : std::nullopt;
        const auto& cutouts = inspect ? states.maskedLayers : cutFirst ? holes : states.masked;
        const auto drawDepth = [&] {
            const TimedPass pass(list, "Depth");
            steps(fo::depth);
            depthFirst(opaqueDraws, whole);
        };
        if (cameraWork.needsDepth()) {
            drawDepth();
            cameraWork.stored(cameraInputs(), mx::Producer::fill);
        } else if (early && !inspect && !cameraWork.hasDepth())
            drawDepth(); // Optional early rejection for the opaque pass alone.
#ifdef ENGINE_STUDIO_BENCHMARK
        if (contact || traced.any())
            timer.mark(list, StudioTimestamps::SHADE_START);
#endif
        cameraWork.shade(contactBinding(), [&](const auto& work) {
            const TimedPass pass(list, "Contact shadows");
            steps(fo::contacts);
            contacts.record(context, list, mixed.view.slot, flightIndex, mixed.view.samples, depth, *localData.Get(), work);
        });
        if (traced.any()) {
            const TimedPass pass(list, "Trees for shadow rays");
            steps(fo::trees);
            rayShadows.scene.update(list, geometry, tracing);
        }
        if (tracing) {
            const TimedPass pass(list, "Shadow rays");
            steps(fo::rays);
            cameraWork.sample(cameraInputs(), mx::Reader::rays, [&] {
                rayShadows.record(context, list, outputSlot, flightIndex, depth, *localData.Get(), geometry, active, *rayBatch, rayPlan);
            });
        }
#ifdef ENGINE_STUDIO_BENCHMARK
        if (contact || traced.any())
            timer.mark(list, StudioTimestamps::SHADE_END);
#endif
        if (points) {
            steps(fo::points);
            auto constants = detail::pointFrame(frame.vp, glm::vec3(frame.eyeTime), packet.temporal.width, packet.temporal.height,
                                                reverse, atPoints.probes ? packet.diffuseBegin() / 4 : 0,
                                                unsigned(pointsBegin / 4), occlude, packet.shadeOffset);
#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY
            // Point frames have no occlusion history. Reserve its unused valid bit for this view only.
            if (atPoints.probes && samples == 1 && passes::temporal::Feedback::recoversEdges(frame.finishBloom.w) &&
                frame.reserved[0].w == 0 && !reflecting)
                constants.view.temporal.z = 1;
#endif
            cameraWork.sample(cameraInputs(), mx::Reader::points, [&] {
                const d3d12::EffectContext::Lent z{d3d12::EffectContext::depth(depth), D3D12_RESOURCE_STATE_DEPTH_WRITE,
                                                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE};
                const d3d12::EffectContext::Lent light{{localData}, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                                       D3D12_RESOURCE_STATE_UNORDERED_ACCESS};
                d3d12::EffectContext::Recorder recorder(list, *effectContext);
                lightPoints.record(*effectContext, recorder, outputSlot, samples, z, light, constants,
                                   passes::lighting::draws(pointWork));
            });
        }
        const auto drawOcclusion = [&] {
            auto lens = occlusion.pending().lens(frame, reverse, packet.lampMoved, pointsBegin,
                                                  occlusion.pending().traced() && localData ? localData->GetDesc().Width : 0);
#ifdef RAYSYNAPSE_EXPERIMENTAL_CONTACT_REUSE
            if (occlusion.pending().traced()) {
                // Only a completed probe pass fills the directional point rows. Traced contact
                // never needs the horizon slice count. Reserve a negative value for this draw.
                if (queryContact && atPoints.probes && samples == 1 && !reflecting && lens.temporal.z > 0 &&
                    frame.temporal.x > 0 && passes::temporal::Feedback::recoversEdges(frame.finishBloom.w) &&
                    packet.temporal.width < viewWidth && packet.temporal.height < viewHeight)
                    lens.control.x = -1.f;
            }
#endif
            const TimedPass pass(list, "Ambient occlusion");
            occlusion.record(context, list, outputSlot, UINT(offscreen ? offscreen->cursor : cursor), depth,
                             *surface(*raster, MOTION, offscreen).Get(),
                             lens, localData.Get(), cloudsOnBounce,
                             queryContact ? diffuse.contactScene(geometry) : std::array<d3d12::GpuAddress, 3>{});
            list.SetDescriptorHeaps(1, heaps);
        };
        if (mixed.ambient == mx::Occlusion::current) {
            steps(fo::ambient);
            cameraWork.sample(cameraInputs(), mx::Reader::ambient, drawOcclusion);
            // Keep the new field out of earlier passes, including the depth prepass.
            if (states.occlusionField) {
                cameraField = occlusion.field(outputSlot);
                list.SetGraphicsRootShaderResourceView(states.occlusionField, cameraField);
            }
        }
        const auto opaqueDepth = cameraWork.opaque(cameraInputs(), contactBinding(), true);
        if (opaqueDepth.sampled)
            restore(reflecting);
        pointsDrawn = atPoints.probes;
        lastPoints = atPoints;
        lastDiffuseTail = std::max(pointWork.bytes, snapshotBytes);
        auto* const opaqueStats = stats ? &stats->opaque : nullptr;
        auto* const transparentStats = stats ? &stats->transparent : nullptr;
        TimedPass solids(list, "Opaque");
        steps(fo::opaque);
        const auto opaqueRun = [&](auto run, mr::Program program) {
            const auto shader = program.shader;
            if (shader >= 0) {
                const auto& host = states.hosts[size_t(shader)];
                const auto& chosen = host.colour(reflecting, inspect, false);
                if (inspect && program.lobed && (needColour || blurs))
                    draw(run, chosen, opaqueStats);
                else if (inspect)
                    layered(list, active, run, shader, [&](auto part) { draw(part, chosen, opaqueStats); });
                else
                    hostDraws(run, shader, chosen, host.behindDepth(reflecting), whole, opaqueStats);
                return;
            }
            detail::drawOpaque(run, detail::Holes(packet.instances, frame), solid, cutouts,
                               [&](auto ids, const auto& statesForPart) {
                                   // Only the surfaces in front have points. All others look for probes themselves.
                                   const bool front = pointsDrawn && statesForPart[0] == stock->shaded[0];
                                   setPoints(front ? 1u : 0u);
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
                                   // Test the final instance values, including edits and emitter metadata.
                                   if (front && states.frontPoints && states.bare && stock == &*states.bare &&
                                       !reflecting && !inspect && frame.reserved[0].x <= 0 &&
                                       glm::all(glm::lessThanEqual(glm::vec3(frame.pointIntensity), glm::vec3(0))) &&
                                       std::ranges::all_of(ids, [&](unsigned id) {
                                           // A cluster corner has a hash key rather than a bounded vertex ID.
                                           return (!standing.any() || standing.bin(id) == clusters::NONE) &&
                                                  glm::vec3(packet.instances[id].detail) == glm::vec3(0);
                                       })) {
                                       draw(ids, *states.frontPoints, opaqueStats);
                                       return;
                                   }
#endif
                                   draw(ids, statesForPart, opaqueStats);
                               },
                               effects.jointFiltering ? &states.integrated.value() : nullptr,
                               whole && stock ? &stock->shaded : nullptr);
        };
        materialPass.opaque(meshBinding(), opaqueDraws, late, needColour, blurs, opaqueRun);
        // Thin and blended surfaces wrote no depth first, so no points stand for them.
        clearDrawFlags();
        const auto splitDraw = [&](const auto& ids, const auto& pipelines, const auto& ranges) {
            if (splitIndices)
                list.IASetIndexBuffer(&splitView);
            geometry.draw(list, active, ids, DRAW, MATERIAL,
                          [&](unsigned, unsigned, unsigned side) { return Binding{pipelines[side].Get()}; },
                          opaqueStats, ranges);
            if (splitIndices)
                list.IASetIndexBuffer(&geometry.ibv);
        };
        if (!thin.remainders.empty())
            splitDraw(thin.remainders, solid, thin.background);
        if (!thin.features.empty() && !thinOverlay) {
            list.IASetVertexBuffers(1, 1, &widthView);
            splitDraw(thin.features, *states.thin, thin.foreground);
        }
        if (pictured)
            drawSky(base, false);
        if (fogged) // The background has no surface to carry the fog in front of it.
            fog.background(list, DRAW, reverse);
        else if (misty)
            falling.background(list, DRAW, reverse);
        solids.end();
        if (blurs) {
            const TimedPass pass(list, "Scattered light");
            const auto z = offscreen ? offscreen->dsv.cpu(0) : dsv.cpu(raster->dsv);
            scatter.record(list, outputSlot, UINT(offscreen ? offscreen->cursor : cursor),
                           {sceneImage(HDR), sceneImage(MOTION), reinterpret_cast<std::uintptr_t>(&depth)}, rtv(HDR),
                           *surface(*raster, MOTION, offscreen).Get(), rtv(MOTION), z, packet.scatter, frame.vp,
                           {packet.temporal.width, packet.temporal.height}, active, FRAME, MATERIAL,
                           [&] {
                               // With light points every one of these has written its depth first.
                               setPoints(pointsDrawn ? 1u : 0u);
                               draw(late.skin, *states.scattering, opaqueStats);
                               setPoints(0u);
                           });
            late.skin.clear();
            const auto first = rtv(HDR);
            list.OMSetRenderTargets(2, &first, TRUE, &z);
            list.SetGraphicsRootConstantBufferView(FRAME, base);
        }
        const bool cloudy = opened && pictured && openSky.marched();
        auto maskPlan = passes::bridge::masks(fsr, needColour, cloudy, smoke.any(), reflecting,
                                               packet.upscale.active == UpscaleActive::dlss);
        const auto resumeCamera = [&] {
            rebind();
            const auto first = rtv(HDR);
            const auto z = offscreen ? offscreen->dsv.cpu(0) : dsv.cpu(raster->dsv);
            list.OMSetRenderTargets(2, &first, TRUE, &z);
            viewport(list, packet.temporal.width, packet.temporal.height);
        };
        maskPlan.begin(reflectionHistoryValid, opened && pictured,
                       [&] { upPart->reflectionMask(list, base); resumeCamera(); },
                       [&] { if (upPart->clouds(list, flightIndex, packet.view.reset)) resumeCamera(); },
                       [&] { upPart->snapshot(list, base); resumeCamera(); });
        if (cloudy) { // Glass, blended surfaces and smoke come after it, in front of all clouds.
            openSky.over(context, list,
                         {offscreen ? offscreen->images[TargetView::DEPTH].Get() : raster->window.depth.Get(), {rtv(HDR), rtv(MOTION)}, base,
                          air.address(), samples, reverse}, &slot);
            rebind();
            const auto first = rtv(HDR);
            const auto z = offscreen ? offscreen->dsv.cpu(0) : dsv.cpu(raster->dsv);
            list.OMSetRenderTargets(2, &first, TRUE, &z);
        }
        VolumePass::Scene behind;
        const auto drawGas = [&](std::size_t begin, std::size_t end) {
            const TimedPass pass(list, "Smoke over the scene");
            volumes.draw(list, begin, end, gas, behind);
            rebind();
            const auto first = rtv(HDR);
            const auto z = offscreen ? offscreen->dsv.cpu(0) : dsv.cpu(raster->dsv);
            list.OMSetRenderTargets(2, &first, TRUE, &z);
            viewport(list, packet.temporal.width, packet.temporal.height);
        };
        const auto blendedDraws = [&](std::span<const unsigned> ids) {
            detail::splitShaders(ids, scene, custom, route, [&](auto run, int shader) {
                if (shader >= 0) {
                    const auto& host = states.hosts[size_t(shader)];
                    layered(list, active, run, shader, [&](auto part) {
                        draw(part, host.colour(reflecting, inspect, true), transparentStats);
                    });
                } else {
#ifdef RAYSYNAPSE_EXPERIMENTAL_BLEND_POINTS
                    // This stock blend has no prepass cutout. The second draw word is unused here.
                    // Leave the points word zero so ordinary shader variants retain the full lookup.
                    bool fitView = passes::temporal::Feedback::recoversEdges(frame.finishBloom.w);
#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE
                    // Native by request. A reduced view can also rasterize at full size on restart.
                    fitView |= profile.temporalScale == TemporalScale::native && packet.temporal.scale == TemporalScale::native &&
                               packet.temporal.width == viewWidth && packet.temporal.height == viewHeight;
#endif
                    const bool allowFit = pointsDrawn && !inspect && samples == 1 && !reflecting && fitView;
                    if (allowFit)
                        list.SetGraphicsRoot32BitConstant(DRAW, 4u, 1);
#endif
                    draw(run, inspect ? solid : states.blended, transparentStats);
#ifdef RAYSYNAPSE_EXPERIMENTAL_BLEND_POINTS
                    if (allowFit)
                        list.SetGraphicsRoot32BitConstant(DRAW, 0u, 1);
#endif
                }
            });
        };
        const auto blendedSurfaces = [&](std::span<const unsigned> some) {
            if (some.empty())
                return;
            const TimedPass pass(list, "Transparent");
            if (fsr) {
                const std::array targets{rtv(HDR), rtv(MOTION), upPart->maskView()};
                const auto z = offscreen ? offscreen->dsv.cpu(0) : dsv.cpu(raster->dsv);
                list.OMSetRenderTargets(UINT(targets.size()), targets.data(), FALSE, &z);
            }
            if (states.emitters && !inspect)
                detail::splitEmitters(some, std::span(std::as_const(packet.instances)), [&](auto ids, bool emitter) {
                    if (emitter)
                        draw(ids, *states.emitters, transparentStats);
                    else
                        blendedDraws(ids);
                });
            else
                blendedDraws(some);
        };
        tx::Prefix prefix;
        const auto depthOf = [&](unsigned id) { return detail::drawDistance(scene, packet.instances, packet.camera, id); };
        if (smoke.any()) {
            behind = {surface(*raster, HDR, offscreen).Get(),
                      offscreen ? offscreen->images[TargetView::DEPTH].Get() : raster->window.depth.Get(), rtv(HDR),
                      air.lit() ? air.address() : 0, {packet.temporal.width, packet.temporal.height}};
            volumes.open(context, smoke, gas, behind);
            prefix = late.beforeCopy(copies, smoke, packet.transparent,
                {scene, packet.instances, frame.vp, {packet.temporal.width, packet.temporal.height}}, seeing, route, depthOf);
            prefix.draw(packet.transparent, smoke, depthOf, blendedSurfaces, drawGas);
        }
        if (copies.first) {
            // Transmissive surfaces see the opaque scene. Then blended surfaces draw over them.
            const TimedPass pass(list, "Transmissive");
            const bool sharpMotion = fsr && reflecting && lobeProgram >= 0;
            if (sharpMotion)
                transition(list, *upPart->result(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, READ);
            const auto currentCopy = [&] {
                return tx::Binding{outputSlot, sceneImage(HDR), reinterpret_cast<std::uintptr_t>(colour->image.Get()),
                                   reinterpret_cast<std::uintptr_t>(colour->distance.Get())};
            };
            auto* const travel = reflecting && lobeProgram >= 0
                                     ? (fsr ? upPart->result() : surface(*raster, HISTORY0 + historyWrite, offscreen).Get())
                                     : nullptr;
            const rhi::Extent size{viewWidth, viewHeight};
            const tx::Pyramid chain({colour->width, colour->height}, size, colour->levels,
                                    travel ? size : rhi::Extent{});
            const auto copyScene = [&](tx::Version, bool distance) {
                colour->record(list, *surface(*raster, HDR, offscreen).Get(), *surface(*raster, MOTION, offscreen).Get(),
                               active.gpu(raster->srv + HDR), samples, chain, active, rtvs, MATERIAL, DRAW,
                               travel, fsr ? upPart->resultView() : rtv(HISTORY0 + historyWrite));
                if (distance)
                    colour->measure(list, depth, active.gpu(colour->depthSlot(raster == &primary ? 0 : 1)), samples, viewWidth,
                                    viewHeight, rtvs, MATERIAL);
                const auto first = rtv(HDR);
                const auto z = offscreen ? offscreen->dsv.cpu(0) : dsv.cpu(raster->dsv);
                list.OMSetRenderTargets(2, &first, TRUE, &z);
                viewport(list, packet.temporal.width, packet.temporal.height);
            };
            const auto measure = [&](bool on) {
                measured = on;
                list.SetGraphicsRootDescriptorTable(states.reflectTable + 1, secondTable(reflecting));
            };
            const auto readers = [&](tx::Draws ids, tx::Version) {
                measure(true);
                detail::splitShaders(ids, scene, custom, route, [&](auto run, int shader) {
                    layered(list, active, run, shader, [&](auto part) {
                        draw(part, states.hosts[size_t(shader)].colour(reflecting, inspect, false), opaqueStats);
                    });
                });
                measure(false);
            };
            const auto glass = [&](tx::Draws ids, tx::Version) {
                // Held glass traces the opaque copy. The resolve writes this
                // feedback image later, and reads only the opposite slot.
                if (reflecting)
                    list.SetGraphicsRootDescriptorTable(
                        states.reflectTable, active.gpu(raster->srv + POST_INPUTS + 3 * (1 - historyWrite) + 2));
                detail::splitShaders(ids, scene, custom, route, [&](auto run, int shader) {
                    const auto& host = states.hosts[size_t(shader)];
                    if (const bool own = detail::seesBehind(seeing, route.host(shader)); own != measured)
                        measure(own);
                    draw(run, inspect ? host.layers.value() : host.opaque, opaqueStats);
                });
                if (reflecting)
                    list.SetGraphicsRootDescriptorTable(states.reflectTable, active.gpu(reflectBase));
            };
            tx::Sequence(copies, late).record(mixed, currentCopy, copyScene, readers, glass);
            if (prefix.jobs && late.writesDepth())
                volumes.depthChanged();
            if (copies.blendedDistance != measured)
                measure(copies.blendedDistance);
            if (sharpMotion)
                transition(list, *upPart->result(), READ, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        if (smoke.any())
            prefix.finish(packet.transparent, smoke, depthOf, blendedSurfaces, drawGas);
        else
            blendedSurfaces(packet.transparent);
        if (states.alternate)
            draw(packet.transparent, *states.alternate, stats ? &stats->transparent : nullptr);
        if (measured) {
            measured = false;
            list.SetGraphicsRootDescriptorTable(states.reflectTable + 1, secondTable(reflecting));
        }
        if (states.upscaleCameras && !states.upscaleCameras->finish()) return false;
        maskPlan.finish([&] { upPart->composite(list, base); },
                        [&] { upPart->reflectionSnapshot(list, base); },
                        [&] {
                            passes::bridge::reactive(smoke, pixels, passes::bridge::Coverage::draw,
                                                     [&](auto rect) { upPart->reactive(list, base, rect); });
                        });
        finish(HDR);
        if (packet.mirror.moving) {
            auto& targetMirror = offscreen ? offscreen->mirror : windowReflection.mirror;
            transition(list, *targetMirror.motion.Get(), READ, DRAWING);
        }
        if (mixed.ambient == mx::Occlusion::next)
            drawOcclusion();
#ifdef ENGINE_STUDIO_BENCHMARK
        timer.mark(list, StudioTimestamps::RESOLVE_START);
#endif
        if (packet.temporal.scale != TemporalScale::off || fsr || spatial)
            viewport(list, viewWidth, viewHeight);
        if (field) {
            const TimedPass pass(list, "Field");
            field->encode(list, cursor, plan, flightImports.field);
        }
        if (vendor) {
            d3d12::upscale::vendor::Frame input;
            input.presentedFrame = context.vendors()->presentedFrame();
            std::memcpy(input.viewProjection.data(), &frame.vp[0][0], sizeof(float) * 16);
            auto previousVp = packet.view.previousVP;
            if (reverse) {
                detail::Constants previous{};
                previous.vp = previousVp;
                const auto previousPlanes = packet.view.reset || upscale->clipPlanes.x <= 0.f ? packet.clipPlanes : upscale->clipPlanes;
                detail::reverseDepth(previous, previousPlanes);
                previousVp = previous.vp;
            }
            std::memcpy(input.previousViewProjection.data(), &previousVp[0][0], sizeof(float) * 16);
            input.eye = {packet.view.eyeTime.x, packet.view.eyeTime.y, packet.view.eyeTime.z};
            input.jitter = {double(packet.view.jitter.x), double(packet.view.jitter.y)};
            input.previousJitter = {double(packet.view.jitter.x - packet.view.jitter.z), double(packet.view.jitter.y - packet.view.jitter.w)};
            input.nearClip = packet.clipPlanes.x; input.farClip = packet.clipPlanes.y;
            input.verticalFov = 2.f * std::atan(packet.camera.halfExtent().y);
            input.preExposure = frame.reserved[1].x;
            input.milliseconds = float(upscale->sample.elapsed(packet.view.eyeTime.w) * 1000.);
            input.reset = packet.view.reset;
            const auto beforeSerial = context.latest();
            cameraWork.split();
            d3d12::UpscalePart::VendorProgress progress{};
            bool accepted = false;
            try {
                accepted = upPart->evaluateVendor(list, *slot.allocator.Get(), input, resolveBase, flightIndex, &progress, transfer);
            } catch (...) {
                // Either list may have executed before its fence signal failed.
                // A confirmed scene alone does not release the provider flight.
                if (progress.sceneClosed)
                    submissionFailed = true;
                if (progress.sceneSubmitted)
                    submittedScene();
                if (context.latest() != beforeSerial) slot.serial = context.latest();
                if (progress.sceneClosed) unsent.list = nullptr;
                if (progress.vendorSubmitted) unsent.vendorSubmitted = true;
                if (sets && transfer) {
                    if (progress.transferSubmitted) sets->budget.submitted(cursor);
                    else sets->budget.fail();
                }
                throw;
            }
            if (context.latest() != beforeSerial) slot.serial = context.latest(); // Covers all accepted lists before display recording.
            if (progress.sceneSubmitted)
                submittedScene();
            if (!accepted) {
                const auto failure = upPart->status();
                const unsigned failedProvider = packet.upscale.active == UpscaleActive::dlss ? 0u : 1u;
                upscale->policy.refuse(failedProvider, failure.reason, failure.detail);
                upscale->lastVendorError = failure.reason;
                upscale->lastVendorDetail = failure.detail;
                upscale->lastVendorProvider = failedProvider;
                return false;
            }
            if (transfer) {
                sets->budget.submitted(cursor);
                transfer = nullptr;
            }
            unsent.vendorSubmitted = true;
            // Reset opened a fresh display list. Its state is independent of
            // everything a provider changed on its private list.
            list.SetDescriptorHeaps(1, heaps);
            list.SetGraphicsRootSignature(states.mesh.Get());
            list.SetPipelineState(states.resolve.Get());
            list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        }
        // Offscreen views never touch the swap chain. presentTargets acquires it once per frame.
        const UINT index = offscreen ? 0 : display.acquire();
        auto& target = offscreen ? *offscreen->images[TargetView::COLOR].Get() : display.surface(index);
        const auto delivery = cameraWork.output(cameraInputs(), reinterpret_cast<std::uintptr_t>(&target));
        const auto idle = delivery.presents() ? PRESENTING : READ;
        auto& feedback = *feedbackImage();
        const po::Composition composition(
            {reinterpret_cast<std::uintptr_t>(&target), {viewWidth, viewHeight},
             std::uint32_t(finishing.hdr ? HDR_FORMAT : OUTPUT_FORMAT), finishing.hdr, finishing.hdr ? hdrScale() : 0.f},
            delivery.presents(), delivery.bind(reinterpret_cast<std::uintptr_t>(&feedback)),
            linear ? reinterpret_cast<std::uintptr_t>(&mapping.image(outputSlot)) : 0,
            {thinOverlay,
             raining, defocused, delivery.linear});
        transition(list, target, idle, DRAWING);
        const auto shown = offscreen ? offscreen->rtvs.cpu(TargetView::COLOR) : rtvs.cpu(index);
        if (delivery.linear)
            transition(list, mapping.image(outputSlot), READ, DRAWING);
        const D3D12_CPU_DESCRIPTOR_HANDLE resolved[]{delivery.linear ? linearTarget : shown, rtv(HISTORY0 + historyWrite)};
        passes::temporal::Sample currentSample;
        if (delivery.resolve == mx::Resolve::upscale) {
            const auto render = packet.upscale.render;
            currentSample = passes::temporal::Sample::from(glm::vec2(packet.view.jitter), render.width, render.height,
                                                          packet.view.eyeTime.w, frame.reserved[1].x);
            const auto c = passes::temporal::camera(currentSample, upscale->sample, packet.clipPlanes,
                packet.camera.halfExtent(), packet.upscalePhaseCount, reverse, packet.view.reset);
            unsent.upscaleTicket = upPart->encode(list, c, resolveBase, resolved[0], linear, flightIndex,
                linear ? mapping.stateFor(list, outputSlot) : 0);
            // The bridge keeps its result in compute-read state between frames. Existing
            // depth consumers below enter and leave pixel-read state.
            transition(list, feedback, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, READ);
        } else if (delivery.resolve == mx::Resolve::spatial) {
            upPart->spatial(list, packet.upscale.render, packet.upscale.output, resolveBase, resolved[0], linear,
                linear ? mapping.stateFor(list, outputSlot) : 0);
        } else {
            TimedPass resolving(list, "Temporal resolve");
            transition(list, feedback, READ, DRAWING);
            list.OMSetRenderTargets(2, resolved, FALSE, nullptr);
            list.SetGraphicsRootSignature(linear ? states.screenLinear.Get() : states.screen.Get());
            list.SetPipelineState(linear ? states.resolveLinear.Get() : states.resolve.Get());
            list.SetGraphicsRootConstantBufferView(0, resolveBase);
            list.SetGraphicsRootDescriptorTable(1, active.gpu(raster->srv + POST_INPUTS + 3 * historyWrite));
            if (field)
                field->bind(list, plan);
            else if (!resolveTextures.empty())
                list.SetGraphicsRootDescriptorTable(2, active.gpu(firstResolve()));
            else if (atmosphere)
                list.SetGraphicsRootDescriptorTable(2, active.gpu(firstMaterial - 1));
            if (linear)
                list.SetGraphicsRootShaderResourceView(states.linearState, mapping.stateFor(list, outputSlot));
            if (states.historyState) {
                const auto& fields = detailPair.bytes ? detailPair.data : noDetail.data;
                auto& destination = *fields[historyWrite].Get();
                // The read buffer promotes implicitly. The write buffer returns to
                // common before it can become the next frame's read buffer.
                transition(list, destination, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                list.SetGraphicsRootShaderResourceView(states.historyState,
                                                       fields[1 - historyWrite]->GetGPUVirtualAddress());
                list.SetGraphicsRootUnorderedAccessView(states.historyState + 1, destination.GetGPUVirtualAddress());
            }
            list.DrawInstanced(3, 1, 0, 0);
            resolving.end();
            if (states.historyState)
                transition(list, *(detailPair.bytes ? detailPair : noDetail).data[historyWrite].Get(),
                           D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
            if (field)
                field->snapshot(list, plan);
            transition(list, feedback, DRAWING, READ);
        }
        if (fsr || spatial)
            list.SetDescriptorHeaps(1, heaps);
        // Scene geometry again after the resolve, which has a root signature of its own.
        const auto bindMesh = [&] {
            list.SetGraphicsRootSignature(states.mesh.Get());
            clearDrawFlags();
            list.SetGraphicsRootConstantBufferView(FRAME, base);
            list.SetGraphicsRootShaderResourceView(INSTANCES, instances);
            list.SetGraphicsRootShaderResourceView(LOCALS, localData->GetGPUVirtualAddress());
            list.SetGraphicsRootDescriptorTable(ATLAS, active.gpu(around));
            list.SetGraphicsRootDescriptorTable(SUN, active.gpu(raster->srv + NORMALS));
            if (states.occlusionField)
                list.SetGraphicsRootShaderResourceView(states.occlusionField, cameraField);
            if (shadowDepth) {
                list.SetGraphicsRootShaderResourceView(PAGE_TABLE, localData->GetGPUVirtualAddress() +
                                                                       render::lights::MAX_BYTES);
                list.SetGraphicsRootDescriptorTable(DEPTH_PAGES, active.gpu(RESERVED + 1));
            }
            if (states.fogVolume)
                list.SetGraphicsRootShaderResourceView(states.fogVolume, air.address());
            if (states.reflectTable) {
                list.SetGraphicsRootDescriptorTable(states.reflectTable, active.gpu(reflectBase));
                list.SetGraphicsRootDescriptorTable(states.reflectTable + 1, active.gpu(RESERVED));
            }
            if (colour)
                list.SetGraphicsRootDescriptorTable(MAPS, active.gpu(colour->srv));
            bindPictures(active);
            geometry.bind(list);
        };
        const auto drawForeground = [&] {
            // The camera sources are dead. Reuse the full allocation for
            // the unjittered foreground and its independent depth/motion.
            const TimedPass pass(list, "Thin foreground");
            bindMesh();
            if (fsr) {
                if (states.upscaleCameras) states.upscaleCameras->begin(false);
                list.SetGraphicsRootConstantBufferView(FRAME, base + 2 * sizeof(frame));
            }
            start(HDR, 0, glm::vec4(0));
            list.IASetVertexBuffers(1, 1, &widthView);
            splitDraw(thin.features, *states.thin, thin.foreground);
            finish(HDR);
            list.OMSetRenderTargets(1, resolved, FALSE, nullptr);
            list.SetGraphicsRootSignature(linear ? states.screenLinear.Get() : states.screen.Get());
            list.SetPipelineState(linear ? states.compositeLinear.Get() : states.composite.Get());
            list.SetGraphicsRootConstantBufferView(0, fsr ? base + 2 * sizeof(frame) : resolveBase);
            if (fsr) {
                ID3D12DescriptorHeap* foregroundHeaps[]{upscale->foreground->table.get()};
                list.SetDescriptorHeaps(1, foregroundHeaps);
                list.SetGraphicsRootDescriptorTable(1, upscale->foreground->table.gpu(0));
            } else
                list.SetGraphicsRootDescriptorTable(1, active.gpu(raster->srv + POST_INPUTS + 3 * (1 - historyWrite)));
            list.DrawInstanced(3, 1, 0, 0);
            if (fsr) {
                foregroundDrawn = true;
                list.SetDescriptorHeaps(1, heaps);
            }
        };
        const auto drawDrops = [&] {
            const auto& rain = airPlan.work.drops;
            WeatherPass::Lights in{.frame = base, .pageTable = localData->GetGPUVirtualAddress() + render::lights::MAX_BYTES, .air = air.address(),
                                   .lights = localData.Get(), .normals = surface(*raster, NORMALS, offscreen).Get()};
            if (shadowDepth) {
                in.pageAtlas = shadowDepth.Get();
                in.pages = shadowDepth->GetDesc().DepthOrArraySize;
            }
            if (opened)
                in.around = &openSky.shares();
            falling.drops(context, list, rain, in, feedback, linearTarget, &slot);
        };
        const auto drawFocus = [&](passes::focus::Images previous) {
            const TimedPass pass(list, "Focus blur");
            return focus.record(list, outputSlot, historyWrite,
                                detail::focusFrame(viewWidth, viewHeight, effects.finish.focusDistance, effects.finish.defocus,
                                                   effects.finish.maxBlurPixels),
                                linearTarget, previous, flightImports.lens);
        };
        composition.record(drawForeground, drawDrops, drawFocus, [&] {
            bool bounded = false;
#ifdef RAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE
            if (revisit && passes::temporal::Feedback::recoversEdges(frame.finishBloom.w) && frame.temporal.x > 0) {
                list.SetDescriptorHeaps(1, heaps);
                bounded = mapping.revisit(list, finalPass, base, active.gpu(raster->srv + POST_INPUTS + 3 * historyWrite),
                                          active.gpu(raster->srv + POST_INPUTS + 3 * (1 - historyWrite) + 2),
                                          {surface(*raster, HDR, offscreen).Get(), surface(*raster, MOTION, offscreen).Get(),
                                           surface(*raster, HISTORY0 + 1 - historyWrite, offscreen).Get(), &feedback});
            }
#endif
            mapping.record(list, finalPass, shown, finishing.hdr, track.generation(outputSlot), bounded);
        });
        for (auto item : overlays.layers()) {
            switch (item) {
            case po::Layer::outline: {
                const TimedPass pass(list, "Outlines");
                list.SetDescriptorHeaps(1, heaps);
                bindMesh();
                list.SetGraphicsRootConstantBufferView(
                    FRAME, outlines.begin(list, outputSlot, flightIndex, packet.outline, frame.temporal.z, frame.eyeTime.w));
                leave(); // A shape shows through what hides its object.
                po::marks(packet.outline, [&](unsigned stencil, auto shapes) {
                    list.OMSetStencilRef(stencil);
                    // Lobes change nothing in a shape, so their draws keep the stock program.
                    detail::splitShaders(shapes, scene, custom,
                                         [&](auto ids, int shader) { draw(ids, outlines.program(shader)); });
                });
                outlines.finish(context, list, outputSlot, flightIndex, packet.outline, feedback, shown,
                                composition.target.scale);
                break;
            }
            case po::Layer::debug: {
                const TimedPass pass(list, "Debug shapes");
                debugShapes.draw(context, list, outputSlot, flightIndex, packet.debug, feedback, shown, composition.target.scale);
                break;
            }
            case po::Layer::hud: {
                // After display mapping, before presentation. Slot::begin retired this ring.
                const TimedPass pass(list, "HUD");
                auto& ring = overlay->rings[cursor];
                ring.reset();
                if (finishing.hdr)
                    overlay->pass.enableHdr(context);
                overlay->pass.draw(context, list, ring, rtvs.cpu(index), width, height, overlay->quads,
                                   overlay->sheet, hdrScale());
                break;
            }
            case po::Layer::last: {
                const TimedPass pass(list, "Last pass");
                const auto output = rtvs.cpu(index);
                viewport(list, width, height);
                list.OMSetRenderTargets(1, &output, FALSE, nullptr);
                effects.lastPass->draw(composition.target.host(
                    LastPass::Frame{.device = context.gpu.Get(), .queue = context.queue.Get(), .list = &list}));
                break;
            }
            }
        }
        if (fsr)
            transition(list, feedback, READ, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        transition(list, target, DRAWING, idle);
#ifdef ENGINE_STUDIO_BENCHMARK
        timer.mark(list, StudioTimestamps::FRAME_END);
#endif
        timed.close(list);
        cameraWork.seal(true);
        try {
            if (culling)
                hiding.close(packet.hidden, hiddenWork);
            unsent.sent = true; // Whether the card gets it is no longer sure, so a failure from here on ends the pipeline.
            if (transfer) {
                slot.serial = context.submit(*transfer);
            }
            flightImports.submitting();
            slot.serial = context.submit(list);
            flightImports.submitted(slot.serial);
            submittedScene();
            passes::deform::submitted(posing, offscreen != nullptr, skin, poseOwner);
            // A vendor prefix alone does not advance this camera or its motion.
            if (occluder.retires())
                occlusion.release(outputSlot);
            else if (occlusion.ready())
                occlusion.submitted(outputSlot);
            if (foregroundDrawn) upscale->foreground->lastUse = slot.serial;
            exposure.submitted(track);
            if (unsent.upscaleTicket.value) {
                upPart->submitted(unsent.upscaleTicket, slot.serial);
                unsent.upscaleTicket = {};
                upscale->sample = currentSample;
                submittedBytes = upPart->status().bytes;
            }
            if (vendor) {
                upPart->submitted({}, slot.serial);
                upscale->sample = currentSample;
                upscale->clipPlanes = packet.clipPlanes;
                submittedBytes = upPart->bytes();
            }
            timed.sent(slot.serial);
            pictures.submitted();
            if (feed)
                picks.committed(outputSlot, flightIndex, *feed);
            if (field)
                field->submitted(plan, slot.serial);
            diffuse.submitted(technique, slot.serial, deformed);
            rayShadows.scene.submitted(context, slot.serial);
            lastRays.triangles = rayShadows.scene.triangles(), lastRays.bytes = rayShadows.scene.bytes();
            if (sets)
                sets->budget.submitted(cursor);
            if (linear)
                mapping.submitted(slot.serial);
        } catch (...) {
            // A failed Signal may follow ExecuteCommandLists. Never recycle
            // this generation through an older fence after that point.
            if (sets)
                sets->budget.fail();
            submissionFailed = true;
            if (linear)
                mapping.abandon();
            throw;
        }
        if (preparedTrace)
            trace.submitted(reflect.history(outputSlot));
        if (!delivery.presents()) {
#ifdef ENGINE_STUDIO_BENCHMARK
            measureTarget(slot.serial, false);
#endif
            offscreen->cursor = (offscreen->cursor + 1) % offscreen->flights.size();
            offscreen->write = 1 - offscreen->write;
            context.diagnostics();
            views->drawn[packet.target] = 1;
            views->failed = false;
            return true;
        }
#ifdef ENGINE_STUDIO_BENCHMARK
        lastTargetSerial = 0;
        lastComposition = std::exchange(targetSum, {}); // The render targets of this window frame.
#endif
        cursor = (cursor + 1) % slots.size();
        write = 1 - write;
        display.present(context, vsync);
        context.diagnostics();
        rendered = true;
        return true;
    }
};

Pipeline::Pipeline(render::Scene& scene, const Config& config, Quality quality)
    : upscaleRequestedSamples(quality.sceneSamples),
      upscalePreparedOffRaster(detail::startRaster(detail::prepareQuality(quality, scene.thin.empty()))),
      impl_(std::make_unique<Impl>(scene, config, quality)), renderer(scene), width(config.width),
      height(config.height), bendSize(quality.computeBend ? impl_->skin.bindPose().size() : 0),
      photometric(quality.photometric) {
    adopt(quality);
    initShadows(scene, quality);
    simpleLobes = config.softwareAdapter && quality.lobes && pageCount != 0;
    if (simpleLobes)
        render::writeLog(render::LogLevel::warning, "gpu",
                         "The software adapter cannot draw material lobes together with shadow pages. Skin, glass, cloth, hair and lacquer draw as plain surfaces. "
                         "See Pipeline::plainLobes.");
    geometryReason = impl_->clusterReason;
    cullingAsked = impl_->hiding.ready();
    if (!cullingAsked)
        cullingReason = impl_->cullingReason;
    if (impl_->clusterStore) {
        clusterStore = &*impl_->clusterStore;
    }
    solidWidths = impl_->thin.solidFallback;
    radialWidths = impl_->thin.radialCoverage;
    stripWidths = std::ranges::find(impl_->thin.enabled, 1) != impl_->thin.enabled.end();
    renderer.output().motion.configure(impl_->moving, scene.draws.size());
    lobedHosts = impl_->lobedHosts;
    if (tracing())
        renderer.output().masks.resize(scene.draws.size());
    initializeUpscale(quality, !impl_->seeing.empty());
}
Pipeline::~Pipeline() = default;
void Pipeline::reportTemporal(TemporalState& state) const noexcept {
    state.splitCoverage &= !impl_->thin.features.empty();
    state.radialCoverage &= !impl_->thin.features.empty();
    state.historyBytes = impl_->submittedBytes;
    if (impl_->submittedEnhanced)
        state.technique = TemporalTechnique::supersampled;
}
void Pipeline::chargeViewStorage(RasterStorage& storage) const noexcept {
    storage.histories += impl_->temporal.bytes;
    storage.window += impl_->scatter.bytes(0) + impl_->outlines.bytes();
    if (impl_->views)
        for (UINT i = 0; i < impl_->views->targets.size(); ++i)
            storage.targets += impl_->views->targets[i].temporal.bytes + impl_->scatter.bytes(1 + i);
    if (impl_->upscalePrepared) {
        // The shared estimate includes stock RGB/depth histories. FSR owns the
        // replacement instead; count each view's actual graph and retirement.
        if (!impl_->stockImage(0, 0))
            storage.histories -= std::min(storage.histories, std::uint64_t(width) * height * 16);
        if (impl_->views) for (UINT i = 0; i < impl_->views->targets.size(); ++i) {
            const auto& view = impl_->views->targets[i];
            if (!view.images[d3d12::TargetView::HISTORY0])
                storage.targets -= std::min(storage.targets, std::uint64_t(view.shape.width) * view.shape.height * 16);
        }
        for (auto& view : impl_->upscales) if (view.part) storage.histories += view.part->bytes();
    }
}
std::string Pipeline::adapter() const {
    return impl_->context.name;
}
std::optional<LostDevice> Pipeline::lost() const {
    return impl_->context.lost();
}
void Pipeline::loseDevice() {
    impl_->context.gpu->RemoveDevice();
}
bool Pipeline::cloudsArrive(unsigned target) const {
    return impl_->openSky.arrives(target == UINT32_MAX ? 0 : 1 + target);
}
double Pipeline::graphicsBytes() const {
    return double(impl_->context.allocated());
}
render::MemoryReport Pipeline::memory() const {
    return impl_->context.memory();
}
TextureStats Pipeline::textureStats() const {
    return impl_->geometry.textureStats();
}
bool Pipeline::coatMapsLimited() const noexcept {
    return false; // The material table holds every map.
}
DeviceLimits Pipeline::limits() const noexcept {
    return {UINT32_MAX, UINT32_MAX, D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION}; // A vertex buffer view counts its bytes in 32 bits.
}
bool Pipeline::directSkinning() const noexcept {
    return impl_->skins.direct();
}
std::optional<std::uint64_t> Pipeline::localMemoryHeadroom() const noexcept {
    return impl_->localHeadroom();
}
unsigned Pipeline::compiling() const noexcept {
    try { return programState().compiling; } catch (...) { return 0; }
}
ProgramState Pipeline::programState() const {
    ProgramState result;
    const auto* first = impl_->primary.states.upscaleCameras.get();
    const auto* second = impl_->alternate ? impl_->alternate->states.upscaleCameras.get() : nullptr;
    for (const auto* camera : {first, second == first ? nullptr : second}) if (camera) {
        const auto counts = camera->stats();
        result.compiling += counts.requested - counts.ready - counts.failed;
        result.refused += counts.failed;
        if (result.reason.empty() && counts.failed) result.reason = camera->detail();
    }
    return result;
}
bool Pipeline::raysReady() const { return impl_->rayShadows.created() && !impl_->rayShadows.scene.resting(); }
bool Pipeline::tracing() const {
    return bool(impl_->rays);
}
upscaling::Choice Pipeline::prepareUpscale(unsigned target, upscaling::PlanInput input, upscaling::View& owner) {
    using Part = d3d12::UpscalePart;
    using Status = Part::Status;
    auto& p = *impl_;
    const unsigned slot = target == UINT32_MAX ? 0 : target + 1;
    if (p.upscales.size() <= slot) p.upscales.resize(slot + 1);
    // Allocations, descriptors and fences of one view. UpscalePolicy decides.
    struct Host final : passes::temporal::UpscaleHost {
        Pipeline& pipeline;
        Impl& p;
        Impl::UpscaleView& view;
        const unsigned slot;
        const upscaling::Extent size;
        d3d12::TargetView* const offscreen;
        const d3d12::Resource &color, &motion, &depth, &reflection;
        Status status;
        std::string waiting; // For the previous submission, before this view can go on.

        Host(Pipeline& owner, unsigned index, upscaling::Extent output)
            : pipeline(owner), p(*owner.impl_), view(p.upscales[index]), slot(index), size(output),
              offscreen(index ? &p.views->targets.at(index - 1) : nullptr),
              color(Impl::surface(*p.raster, d3d12::HDR, offscreen)), motion(Impl::surface(*p.raster, d3d12::MOTION, offscreen)),
              depth(offscreen ? offscreen->images[d3d12::TargetView::DEPTH] : p.raster->window.depth),
              reflection(offscreen ? offscreen->reflection : p.windowReflection.result) {}

        void releaseUpscaleInputs() {
            view.reflectionHistory = nullptr;
            if (view.foreground) {
                // The bridge and raster own these images through their submission fences.
                // Keep only the descriptor table until the last draw that used it finishes.
                view.foreground->color.Reset(); view.foreground->motion.Reset(); view.foreground->sharp.Reset();
                if (p.context.finished(view.foreground->lastUse)) view.foreground.reset();
            }
            if (p.focus.ready() && view.part && view.part->result())
                p.focus.releaseDepth(slot, view.part->result());
        }
        void edited(bool) override {
            view.clipPlanes = {};
            releaseUpscaleInputs();
            if (view.part) {
                // Keep accepted scene bindings across a mode edit, but retry a
                // refused spatial table at this explicit recovery boundary.
                if (!view.part->status().spatialReady) view.inputColor.Reset();
                view.part->release();
            }
            if (auto* camera = p.raster->states.upscaleCameras.get()) camera->retryFailed();
        }
        Offer open() override {
            if (!view.part && d3d12::makeUpscale) {
                if (!p.upscaleShared)
                    p.upscaleShared = d3d12::makeUpscale(p.context, p.shaderDirectory, pipeline.photometric);
                view.part = p.upscaleShared->makeView();
            }
            Offer offer{.tier = UpscaleFormatTier::narrow, .linked = d3d12::makeUpscale != nullptr,
                        .temporal = pipeline.reconstruction ? UpscaleReason::none : UpscaleReason::notPrepared,
                        .history = p.profile.temporalHistory, .restores = p.profile.temporalScale != TemporalScale::off,
                        .historyLimit = UINT64(1) << 27, .unit = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT};
            offer.limits.textureDimension2D = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
            offer.limits.invocations = offer.limits.workgroupSizeX = D3D12_CS_THREAD_GROUP_MAX_THREADS_PER_GROUP;
            offer.limits.workgroupStorage = D3D12_CS_TGSM_REGISTER_COUNT * 4;
            return offer;
        }
        // A technique that a graphics vendor supplies answers here, before the
        // built-in FSR. A request for `fsr` never reaches it: see upscaling::choose.
        void vendors(UpscaleSupport& support, bool edited, bool fresh) override {
            if (fresh) {
#if defined(ENGINE_ENABLE_STREAMLINE)
                upscaling::decline(support.dlss, UpscaleReason::notPrepared, "Config.vendorUpscaling.nvidiaRuntime is empty");
#else
                upscaling::decline(support.dlss, UpscaleReason::notBuilt);
#endif
#if defined(ENGINE_ENABLE_FSR_SIGNED)
                upscaling::decline(support.fsrRuntime, UpscaleReason::notPrepared, "Config.vendorUpscaling.amdRuntime is empty");
#else
                upscaling::decline(support.fsrRuntime, UpscaleReason::notBuilt);
#endif
            }
            auto* vendors = p.context.vendors();
            if (!vendors) return;
            const auto querySize = d3d12::upscale::vendor::Size{size.width, size.height};
            if (edited) {
                support.dlss = vendors->query(true, querySize);
                support.fsrRuntime = vendors->query(false, querySize);
            }
            if (const auto* refusal = vendors->refusal(true)) support.dlss = *refusal;
            if (const auto* refusal = vendors->refusal(false)) support.fsrRuntime = *refusal;
            if (view.part) if (const auto* selected = view.part->vendorSelection()) {
                auto& available = selected->provider == UpscaleActive::dlss ? support.dlss : support.fsrRuntime;
                if (available.available) { available.provider = selected->provider; available.providerVersion = selected->version; }
            }
        }
        bool refresh(bool off) override {
            const bool single = !off && p.raster->profile.sceneSamples == 1;
            const bool replaced = view.part && (single ? view.inputColor.Get() != color.Get() || view.inputReflection.Get() != reflection.Get() : bool(view.inputColor));
            if (replaced) {
                releaseUpscaleInputs();
                view.part->prepareSpatial(single ? Part::Inputs{color, motion, depth, reflection} : Part::Inputs{});
                view.inputColor = single ? color : d3d12::Resource{};
                view.inputReflection = single ? reflection : d3d12::Resource{};
            }
            if (view.foreground && !view.foreground->sharp && p.context.finished(view.foreground->lastUse))
                view.foreground.reset();
            if (view.part) status = view.part->status();
            if (status.state == Status::State::failed && status.provider == UpscaleActive::off)
                view.policy.refuse(2, status.reason, status.detail);
            if (auto* camera = p.raster->states.upscaleCameras.get()) {
                camera->begin(false); // Collect completed background camera compilation before choosing.
                if (camera->reason() == UpscaleReason::deviceLost) {
                    if (auto lost = p.context.lost()) throw DeviceLost(std::move(*lost));
                    throw std::runtime_error("The graphics device stopped while preparing an upscaling camera program");
                }
                if (camera->reason() != UpscaleReason::none) view.policy.refuseAll(camera->reason(), std::string(camera->detail()));
            }
            return replaced;
        }
        // A view gives up all it has before its replacement is made. Its fence says when.
        Memory memory() override {
            std::uint64_t total = 0, cachedVendorBytes = 0;
            for (unsigned i = 0; i != 1 + (p.views ? p.views->targets.size() : 0); ++i) total += p.stockBytes(i);
            for (auto& prepared : p.upscales) if (prepared.part) {
                total += prepared.part->bytes();
                cachedVendorBytes += prepared.part->vendorBytes();
            }
            if (auto* vendors = p.context.vendors())
                total = total - std::min(total, cachedVendorBytes) + vendors->bytes(true) + vendors->bytes(false);
            const auto own = p.stockBytes(slot) + status.bytes;
            return {.live = total, .own = own, .released = own};
        }
        std::optional<std::uint64_t> headroom() override { return p.localHeadroom(); }

        // Once per attachment generation, after every reader of the old descriptors has finished.
        void prepareEffects(const upscaling::Choice& choice) {
            if (p.profile.screenReflections && view.reflectionHistory != view.part->result()) {
                // ReflectionPass owns one descriptor table per view, shared by its flights.
                // Retain the last picture until every reader of the old table has finished.
                if (!p.context.finished(p.viewFence(slot))) {
                    status.state = Status::State::preparing;
                    waiting = "Waiting for the previous view before preparing reflection history";
                } else {
                    p.reflectionViews(slot, choice.output.width, choice.output.height, view.part->result());
                    if (offscreen) p.postViews(*p.raster, offscreen->heap, offscreen);
                    else {
                        p.postViews(*p.raster, p.heap);
                        if (p.sets && p.sets->budget.active()) p.postViews(*p.raster, p.sets->budget.active()->heap);
                    }
                    view.reflectionHistory = view.part->result();
                }
            }
            if (status.state == Status::State::ready && p.widths &&
                (!view.foreground || view.foreground->color.Get() != color.Get() ||
                 view.foreground->motion.Get() != motion.Get() || view.foreground->sharp.Get() != view.part->result())) {
                // Replacement descriptors cannot overwrite a table referenced by an earlier
                // flight. Prepare once per attachment generation, before any command list.
                if (view.foreground && !p.context.finished(view.foreground->lastUse)) {
                    status.state = Status::State::preparing;
                    waiting = "Waiting for the previous view before preparing thin foreground";
                } else try {
                    auto next = std::make_unique<Impl::UpscaleView::Foreground>();
                    next->color = color; next->motion = motion; next->sharp = view.part->result();
                    next->table.create(*p.context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 3);
                    p.context.gpu->CreateShaderResourceView(next->color.Get(), nullptr, next->table.cpu(0));
                    p.context.gpu->CreateShaderResourceView(next->motion.Get(), nullptr, next->table.cpu(1));
                    p.context.gpu->CreateShaderResourceView(next->sharp.Get(), nullptr, next->table.cpu(2));
                    view.foreground = std::move(next);
                } catch (const DeviceLost&) { throw; }
                  catch (const std::bad_alloc&) {
                    status.state = Status::State::failed;
                    status.reason = UpscaleReason::memoryRefused;
                    status.detail = "The graphics card refused thin foreground input descriptors";
                } catch (const std::exception& e) {
                    status.state = Status::State::failed;
                    status.reason = UpscaleReason::evaluationFailed;
                    status.detail = std::string("Thin foreground input preparation failed: ") + e.what();
                }
            }
            if (status.state == Status::State::ready && p.atmosphere && !p.sky.ready() && !p.atmosphereSky.ready()) {
                try {
                    p.atmosphereSky.createAtmosphere(p.context, p.shaderDirectory, *p.primary.states.mesh.Get());
                } catch (const DeviceLost&) { throw; }
                  catch (const std::exception& e) {
                    status.state = Status::State::failed;
                    status.reason = UpscaleReason::programMissing;
                    status.detail = e.what();
                }
            }
        }
        Answer finish(const upscaling::Choice& choice, const char* unfinished) {
            if (status.state == Status::State::ready) prepareEffects(choice);
            switch (status.state) {
            case Status::State::ready: return {};
            case Status::State::failed: return {Answer::State::refused, status.reason, status.detail};
            default: return {Answer::State::hold, UpscaleReason::none, waiting.empty() ? unfinished : waiting};
            }
        }
        Answer attempt(upscaling::Choice& choice, const upscaling::PlanInput& input) override {
            if (!view.part) return {Answer::State::refused, UpscaleReason::notBuilt, {}};
            if (choice.active != UpscaleActive::fsr31) return attemptVendor(choice, input);
            if (!p.releaseStock(slot))
                return {Answer::State::hold, UpscaleReason::none, "Waiting for the previous view before releasing reconstruction histories"};
            view.part->prepare(choice.render, choice.output, input.availableBytes, input.compositeSnapshot);
            status = view.part->status();
            if (status.state == Status::State::ready && (status.render != choice.render || status.output != choice.output))
                status.state = Status::State::preparing;
            return finish(choice, "Waiting for the previous view before preparing FSR");
        }
        // Resolve the requested provider before the scene chooses its viewport.
        // AMD can name its implementation only after creating this view's context.
        Answer attemptVendor(upscaling::Choice& choice, const upscaling::PlanInput& input) {
            auto& vendors = *p.context.vendors();
            const bool nvidia = choice.active == UpscaleActive::dlss;
            auto* adapter = nvidia ? vendors.dlss() : vendors.amd();
            if (nvidia && !vendors.canAcquireDlssToken(slot == 0)) {
                if (slot != 0)
                    return {Answer::State::hold, UpscaleReason::none, "Waiting for window presentation before acquiring another DLSS frame token"};
                return {Answer::State::refused, UpscaleReason::limits, {}, true};
            }
            constexpr const char* unfinished = "Waiting for the previous view before preparing its vendor feature";
            if (!p.releaseStock(slot) || !adapter) return {Answer::State::hold, UpscaleReason::none, unfinished};
            // The library counts one sum for all views, so its limit is what the other allocations leave.
            const auto nonVendor = [&] {
                const auto all = memory().live, vendorBytes = vendors.bytes(true) + vendors.bytes(false);
                return all - std::min(all, vendorBytes);
            };
            const auto ownNonVendor = [&] {
                return p.stockBytes(slot) + (status.bytes - std::min(status.bytes, view.part->vendorBytes()));
            };
            const auto before = nonVendor(), otherNonVendor = before - std::min(before, ownNonVendor());
            vendors.memoryLimit(upscaling::combinedBudget - std::min(upscaling::combinedBudget, otherNonVendor));
            view.part->prepareVendor(*adapter, {{choice.output.width, choice.output.height}, input.request->mode,
                p.reverse ? d3d12::upscale::vendor::Depth::reversed : d3d12::upscale::vendor::Depth::standard}, input.availableBytes, input.compositeSnapshot);
            status = view.part->status();
            // prepareVendor constrains admission to one view's allowance. Restore the aggregate
            // allowance so lazy DLSS allocations across views can use the combined budget.
            const auto nonVendorAfter = otherNonVendor + ownNonVendor();
            vendors.memoryLimit(upscaling::combinedBudget - std::min(upscaling::combinedBudget, nonVendorAfter));
            const auto* selected = view.part->vendorSelection();
            if (status.state == Status::State::ready && !selected) status.state = Status::State::preparing;
            auto answer = finish(choice, unfinished);
            if (answer.state == Answer::State::ready) {
                view.policy.provided(nvidia ? 0 : 1, selected->provider, selected->version);
                choice.active = selected->provider; choice.providerPending = false; choice.draw = true;
                choice.render = {selected->render.width, selected->render.height};
            }
            return answer;
        }

        Live live() override {
            return {.pictures = p.stockImage(slot, 0) && p.stockImage(slot, 1), .fields = p.stockDetail(slot).bytes != 0,
                    .filter = status.spatialReady, .busy = !p.context.finished(p.viewFence(slot))};
        }
        std::uint64_t pictureBytes() override { return 2 * p.stockPicture(size); }
        Answer restore(const Wanted& wanted) override { return p.restoreStock(slot, size, wanted); }
        void release() override {
            releaseUpscaleInputs();
            if (view.part) {
                view.part->release();
                status = view.part->status();
            }
        }
        std::uint64_t bytes() override { return p.stockBytes(slot) + status.bytes; }
    } host(*this, slot, input.output);
    return host.view.policy.prepare(std::move(input), owner, host);
}
void Pipeline::finishVendorFrame() noexcept {
    if (impl_)
        if (auto* vendors = impl_->context.vendors())
            vendors->advanceFrame();
}
bool Pipeline::switchRaster(bool wait) {
    if (direct.upscale)
        impl_->sampleSwitch.ask({{width, height}, direct.upscale->edits, targetTries, viewSet});
    if (impl_->switchRaster(wait))
        return true;
    if (direct.upscale)
        impl_->sampleSwitch.report(direct.upscale->state);
    return false;
}
void Pipeline::setMaterialMaps(std::span<const MaterialMap> maps) {
    prepareMaps(maps);
    impl_->replaceMaps(maps);
    impl_->sets->hidden = false;
    commitMaps(maps);
}
bool Pipeline::selectResidentMaps(bool enabled) {
    auto& sets = *impl_->sets;
    if (sets.budget.failed())
        throw std::logic_error("Recreate the pipeline after a failed submission");
    if (sets.budget.pending())
        return false;
    sets.hidden = !enabled;
    return true;
}
std::uint64_t Pipeline::layTerrain(unsigned material, unsigned slot, const detail::TerrainPack& pack) {
    auto& impl = *impl_;
    impl.requireUsable();
    const auto bytes = impl.terrainLayers.place(impl.context, material, slot, pack);
    impl.terrainLayers.views(*impl.context.gpu.Get(), impl.heap);
    if (impl.views)
        for (auto& target : impl.views->targets)
            impl.terrainLayers.views(*impl.context.gpu.Get(), target.heap);
    impl.context.diagnostics();
    return bytes;
}
void Pipeline::paintPicture(unsigned picture, const PictureRect& where, std::span<const std::uint8_t> pixels, unsigned stride) {
    impl_->pictures.paint(picture, where, pixels, stride);
}
std::uint64_t Pipeline::paintTerrain(unsigned slot, std::uint32_t column, std::uint32_t row, std::uint32_t columns,
                                     std::uint32_t rows, std::span<const std::uint8_t> rgba) {
    impl_->requireUsable();
    return impl_->terrainLayers.paint(impl_->context, slot, column, row, columns, rows, rgba);
}
const clusters::Counts& Pipeline::geometryCounts(unsigned slot) const { return impl_->picks.last(slot); }
std::span<const clusters::Counts> Pipeline::geometryFinished(unsigned slot) const { return {&geometryCounts(slot), 1}; }
const char* Pipeline::geometryWaits(unsigned slot, glm::uvec2 pixels, std::uint64_t detail, std::size_t objects, bool early) {
    auto& my = *impl_;
    if (const auto* const wait = my.pickWait.next(clusters::SHORT))
        return wait;
    if ((early || my.farthest.reserve(my.context, slot, pixels)) && my.picks.reserve(my.context, *my.clusterStore, pixels, detail, objects, early))
        return nullptr;
    my.pickWait.refuse();
    return clusters::SHORT;
}
bool Pipeline::geometryBegun() const { return impl_->picks.begun(); }
const clusters::Room& Pipeline::geometryRoom() const { return impl_->picks.lists(); }
unsigned Pipeline::geometryHolds(std::size_t objects, unsigned share) { return impl_->picks.holds(impl_->context, objects, share); }
std::uint64_t Pipeline::geometryBytes() const { return impl_->picks.bytes() + impl_->farthest.bytes(); }
const char* Pipeline::cullingWaits(unsigned) {
    return impl_->hideWait.next();
}
std::span<const unsigned> Pipeline::cullingCounts(unsigned slot) const { return impl_->hiding.last(slot); }
std::uint64_t Pipeline::cullingBytes() const { return impl_->hiding.bytes() + impl_->farthest.bytes(); }
SceneStorage Pipeline::store(const render::SceneEdit& change) {
    return impl_->edit(change);
}
void Pipeline::storeHud(const Hud& hud, std::span<const uint8_t> declared) {
    auto& impl = *impl_;
    if (hud.empty()) {
        if (impl.overlay)
            impl.overlay->quads.clear();
        return;
    }
    const auto& pass = impl.ensureOverlay().pass;
    detail::checkHud(hud.quads(), pass.modes(), declared, pass.formats());
    impl.overlay->quads.assign(hud.quads().begin(), hud.quads().end());
    impl.overlay->sheet = hud.glyphSheet();
}
void Pipeline::configureTargets(std::span<const RenderTarget> list) {
    auto& p = *impl_;
    const bool retire = upscaleInitial && !list.empty() && p.alternate;
    const bool switched = retire && p.raster == p.alternate.get();
    if (switched) {
        std::swap(p.primary, *p.alternate);
        p.raster = &p.primary;
    }
    try {
        p.configureTargets(list);
    } catch (...) {
        if (switched) {
            std::swap(p.primary, *p.alternate);
            p.raster = p.alternate.get();
        }
        throw;
    }
    // configureTargets has drained every command that can read the spare.
    if (retire) p.alternate.reset();
    // configureTargets has drained old generations. No provider/history may
    // survive at the same numeric slot when it is given to another camera.
    if (!p.upscales.empty()) p.upscales.resize(1);
}
void Pipeline::configureViews(const ViewProfile& profile) {
    impl_->configureViews(profile);
}
bool Pipeline::resizePages(unsigned count, unsigned side, bool optional) {
    return impl_->resizePages(count, side, optional);
}
bool Pipeline::prepareDetail(unsigned target) {
    if (target == UINT32_MAX)
        return impl_->temporal.bytes != 0;
    const auto& configured = impl_->views;
    if (!configured || target >= configured->targets.size())
        return false;
    auto& view = configured->targets[target];
    if (!view.temporal.plan.perBuffer)
        return view.temporal.bytes != 0;
    // The card can have less room than at the edit. Divide it again among the pairs still to come.
    const auto pending = configured->pendingHistory();
    std::vector<RenderTarget> waiting(configured->targets.size());
    for (std::size_t i = 0; i != waiting.size(); ++i)
        if (configured->targets[i].temporal.plan.perBuffer) waiting[i] = configured->targets[i].shape;
    const auto shares = Impl::shareHistory(waiting, std::min(pending, impl_->localHeadroom().value_or(pending)),
                                           impl_->profile.temporalHistory);
    return view.prepareDetail(passes::temporal::pairBytes(shares[target], D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT),
                              [&](UINT64 bytes) { return impl_->historyPair(bytes, true); });
}
bool Pipeline::mirrorAvailable(unsigned target) const noexcept {
    if (target == UINT32_MAX)
        return impl_->windowReflection.mirror.radiance != nullptr;
    const auto& configured = impl_->views;
    return configured && target < configured->targets.size() &&
           configured->targets[target].mirror.radiance != nullptr;
}
std::uint64_t Pipeline::targetStorage(unsigned index) const noexcept {
    const auto& configured = impl_->views;
    if (!configured || index >= configured->targets.size()) return 0;
    const auto part = index + 1 < impl_->upscales.size() ? impl_->upscales[index + 1].part.get() : nullptr;
    return configured->targets[index].residentBytes() + impl_->scatter.bytes(1 + index) + (part ? part->bytes() : 0);
}
void Pipeline::presentTargets(const Hud& hud, glm::vec4 clear) {
    impl_->presentTargets(hud, clear);
}
// Offscreen targets keep their size, contents and history. Only the window changes.
void Pipeline::applyOutput(const Output& output) {
    impl_->request = output;
    impl_->evaluate();
}
OutputState Pipeline::outputState() const {
    return impl_->state;
}
void Pipeline::requireHistory() const {
    impl_->requireUsable();
}
std::optional<ExposureReading> Pipeline::reading(unsigned slot) const {
    auto& impl = *impl_;
    if (impl.mapping.ready())
        impl.mapping.poll(impl.context, [&](UINT at, std::uint32_t generation, const ExposureReading& r) {
            impl.track.read(at, generation, r);
        });
    return impl.track.latest(slot);
}
void Pipeline::resize(unsigned w, unsigned h) {
    impl_->resize(w, h);
    if (w != width || h != height) {
        reset();
        if (impl_->request.hdr == Hdr::available)
            impl_->evaluate(); // A resize often follows a move to another display.
    }
    width = w;
    height = h;
}
passes::Submission Pipeline::encodeView(const Packet& packet, const Lighting& light, const Effects& effects,
                                        unsigned slot, FrameStats::Totals* stats) {
    using Pending = passes::Submission::Pending;
    if (!impl_->record(packet, light, effects, stats, customResolve || fieldProgram.enabled())) {
        const auto* failed = packet.upscalePrepared && slot < impl_->upscales.size() ? &impl_->upscales[slot] : nullptr;
        if (failed && failed->lastVendorError != UpscaleReason::none)
            return Pending{failed->lastVendorProvider == 0 ? Pending::Source::dlss : Pending::Source::fsrRuntime,
                           failed->lastVendorError, failed->lastVendorDetail};
        if (packet.upscalePrepared && impl_->raster->states.upscaleCameras) {
            const auto& camera = *impl_->raster->states.upscaleCameras;
            return Pending{Pending::Source::camera, camera.reason(),
                           camera.reason() == UpscaleReason::none
                               ? "The graphics driver is compiling the camera programs for this view" : camera.detail()};
        }
        return Pending{};
    }
    const auto& sky = impl_->openSky;
    return passes::Submission::Picture{
        .diffuse = packet.diffuseOffset ? impl_->diffuse.active() : DiffuseTechnique::off,
        .diffuseBytes = impl_->diffuse.bytes() + impl_->lastDiffuseTail,
        .points = impl_->lastPoints,
        .contact = impl_->lastContact,
        .lamps = impl_->lastContactLamps,
        .rays = impl_->lastRays,
        .scatter = impl_->lastScatter,
        .layer = PictureLayer(effects.finish.debug),
        .volumeScale = impl_->smoke.jobs.empty() ? std::nullopt : std::optional{impl_->smoke.layerScale},
        .volumeBytes = impl_->volumes.ready() ? impl_->volumes.bytes() : 0,
        .weatherBytes = impl_->falling.memory(),
        .sky = {sky.memory(), float(sky.age()), sky.waits(), sky.cloudy(), sky.fault()}};
}
bool Pipeline::pollField(uint64_t tag, std::span<glm::vec4> destination) {
    impl_->requireUsable();
    if (!impl_->field)
        throw std::invalid_argument("Enable a field program before polling a field copy");
    return impl_->field->poll(impl_->context, tag, destination);
}
void Pipeline::capture(const std::filesystem::path& path) const {
    impl_->requireUsable();
    d3d12::capture(impl_->context, impl_->display, impl_->rendered, path,
                   impl_->hdrActive ? impl_->request.paperWhite : 0.f);
}
#ifdef ENGINE_STUDIO_BENCHMARK
void Pipeline::benchmarkWait() const {
    impl_->requireUsable();
    const auto serial = impl_->rendered && impl_->lastTargetSerial
                            ? impl_->lastTargetSerial
                            : impl_->slots[impl_->latestSlot()].serial;
    impl_->context.wait(serial);
    impl_->context.diagnostics();
}
BenchmarkSample Pipeline::benchmarkSample() const {
    impl_->requireUsable();
    if (impl_->rendered && impl_->lastTargetSerial) {
        if (!impl_->targetTimer.queries)
            throw std::logic_error("Enable benchmarking before reading composition timestamps");
        return impl_->lastComposition;
    }
    const auto latest = impl_->latestSlot();
    auto frame = impl_->timestamps[latest].read(impl_->context, impl_->slots[latest].serial);
    const auto& beside = impl_->lastComposition; // The render targets of the same frame.
    frame.lightMs += beside.lightMs;
    frame.sceneMs += beside.sceneMs;
    frame.resolveMs += beside.resolveMs;
    frame.gpuMs += beside.gpuMs;
    return frame;
}
#endif
} // namespace engine::gpu
