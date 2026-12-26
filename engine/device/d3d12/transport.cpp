#include "../transport.hpp"
#include "../../materials/sky.hpp"
#include "../../render/atmosphere.hpp"
#include <cstring>
#include "bend.hpp"
#include "field.hpp"
#include "skinning.hpp"
#include "pipeline.hpp"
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
#include "ambient-occlusion.hpp"
#include "clusters.hpp"
#include "depth-pyramid.hpp"
#include "hidden.hpp"
#include "contact-shadows.hpp"
#include "ray-shadows.hpp"
#include "light-points.hpp"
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
namespace d3d12 {
namespace {
constexpr auto READ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
constexpr auto DRAWING = D3D12_RESOURCE_STATE_RENDER_TARGET;
constexpr auto PRESENTING = D3D12_RESOURCE_STATE_PRESENT;
constexpr UINT64 minimumHistory(UINT64 w, UINT64 h) {
    constexpr UINT64 alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    return 2 * ((w * h * 8 + alignment - 1) / alignment) * alignment;
}
// What one view may spend while every pending pair still fits the target cap and the adapter
// budget. Zero leaves that view on the stock resolve.
constexpr UINT64 historyAllowance(UINT64 cap, UINT64 headroom, UINT64 pending) {
    const auto available = std::min(cap, headroom);
    return available - std::min(pending, available);
}
// With 170 MiB left two 1080p output pairs fit, but upgrading the first would starve the second.
static_assert([] {
    constexpr auto pair = minimumHistory(1920, 1080);
    constexpr auto spare = historyAllowance(UINT64(512) << 20, UINT64(170) << 20, 2 * pair);
    return engine::gpu::detail::temporalStorage(TemporalHistory::automatic, 1920, 1080, UINT64(1) << 27,
                                                spare + pair) == 1920 * 1080 * 8;
}());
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

struct TransportStates {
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
        std::vector<std::pair<Shader, Shader>> pairs;
        Twins(const std::filesystem::path& dir, const Quality& quality) {
            const auto add = [&](const std::string& own, const std::string& other) {
                pairs.emplace_back(Shader(dir / (own + ".dxil")), Shader(dir / (other + ".dxil")));
            };
            add("physical-scene-vs", "cluster-scene-vs");
            add("page-vs", "cluster-page-vs");
            for (const auto& name : quality.shaders)
                if (detail::movesClusters(dir, name)) {
                    add(detail::materialVertexProgram(name, "scene"), detail::materialVertexProgram(name, "cluster-scene"));
                    add(detail::materialVertexProgram(name, "page"), detail::materialVertexProgram(name, "cluster-page"));
                }
        }
    };
    std::shared_ptr<const Twins> twins; // While create() runs.
    std::unordered_map<ID3D12PipelineState*, Pipeline> clustered;
    Pipeline build(Context& ctx, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc) {
        auto made = d3d12::build(ctx, desc);
        if (!twins || desc.BlendState.RenderTarget[0].BlendEnable)
            return made;
        const auto same = [&](const Shader& other) {
            const auto code = other.code();
            return desc.VS.BytecodeLength == code.BytecodeLength &&
                   !std::memcmp(desc.VS.pShaderBytecode, code.pShaderBytecode, code.BytecodeLength);
        };
        const auto other = std::ranges::find_if(twins->pairs, same, [](const auto& pair) -> const Shader& { return pair.first; });
        if (other != twins->pairs.end() && !clustered.contains(made.Get())) {
            auto twin = desc;
            twin.VS = other->second.code();
            twin.InputLayout = {};
            clustered.emplace(made.Get(), d3d12::build(ctx, twin));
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
    // each object in slot 3.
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
            add(4, DXGI_FORMAT_R8G8B8A8_UNORM, 2, offsetof(render::BakedLight, lamps));
            add(5, DXGI_FORMAT_R32_FLOAT, 2, offsetof(render::BakedLight, sky));
        }
        return out;
    }
    void create(Context& ctx, const std::filesystem::path& dir, bool trace, const Quality& quality, bool hasThin = false,
                bool withClusters = false) {
        const bool physical = quality.photometric, pages = quality.shadowPages != 0,
                   sky = quality.atmosphere != nullptr;
        const UINT samples = quality.sceneSamples;
        const bool reflect = physical && !sky && !trace;
        mesh = transportSignature(*ctx.gpu.Get(), physical, pages, sky, quality.lobes, quality.ambientOcclusion || quality.lobes,
                                  &occlusionField, reflect, withClusters ? &clusterRoot : nullptr,
                                  quality.hostPictures.empty() ? nullptr : &pictures);
        if (withClusters)
            twins = std::make_shared<const Twins>(dir, quality);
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
        const auto pixel = [&](const std::string& name, const std::string& prefix = {}) {
            return dir / (prefix + (sky ? "atmosphere-" : physical ? "physical-" : "") + name + "-ps.dxil");
        };
        // Every camera program has a variant that knows the air of the open sky, and one that knows wet, snowy and dusty
        // ground too. A dry frame skips that by a branch.
        const std::string airName = quality.weather ? "weather-" : quality.openSky ? "sky-" : "", seen = airName + variant;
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
        const Shader vs(dir / vertex), ps(pixel(passName, seen));
        std::optional<Shader> coverage, filter, featureVertex;
        if (hasThin) {
            featureVertex.emplace(dir / (bakedLight ? "baked-physical-thin-vs.dxil"
                                         : quality.differentialMotion ? "physical-thin-motion-vs.dxil"
                                         : quality.directionalRefinement ? "physical-thin-pages-vs.dxil"
                                                                         : "physical-thin-vs.dxil"));
            thin.emplace();
        }
        if (quality.jointFiltering) {
            filter.emplace(pixel("joint", seen));
            integrated.emplace();
        }
        if (quality.separateCoverage)
            alternate.emplace();
        else if (quality.photometric)
            emitters.emplace();
        if (quality.sampleCutouts) {
            coverage.emplace(pixel("coverage-" + scene, seen));
            masked.emplace();
        }
        if (quality.layerInspection) {
            layers.emplace();
            if (coverage)
                maskedLayers.emplace();
        }
        const bool early = pages && !quality.directionalRefinement;
        std::optional<Shader> cut, few, recording;
        if (early) {
            cut.emplace(dir / "cut-depth-ps.dxil"), cutDepth.emplace();
            solidDepth.emplace();
            paged.emplace();
            if (const auto file = dir / (airName + "bare-" + pixel(passName, variant).filename().string()); std::filesystem::exists(file))
                few.emplace(file), bare.emplace();
            if (const auto file = dir / (airName + "surface-ps.dxil"); quality.screenReflections && std::filesystem::exists(file))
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
                    shade.PS = few->code();
                    bare->shaded[side] = build(ctx, shade);
                    shade.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
                    bare->opaque[side] = build(ctx, shade);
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
                if (samples == 1 && quality.temporalScale != TemporalScale::off) {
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
            for (size_t side = 0; side < 2; ++side) {
                auto depth = graphics(mesh.Get(), pageVs, pagePs.code(), side != 0);
                depth.NumRenderTargets = 0;
                depth.RTVFormats[0] = DXGI_FORMAT_UNKNOWN;
                depth.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
                caster[side] = build(ctx, depth);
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
            const auto prefix = airName + (plain && !quality.screenReflections ? "plain-" : variant);
            const Shader surface(program(camera.c_str(), prefix)), sunVs(vertexProgram("light", "light-vs.dxil")),
                sun(program("light"));
            std::optional<Shader> unreflected;
            if (plain && quality.screenReflections) {
                unreflected.emplace(program(camera.c_str(), airName + "plain-"));
                host.plain.emplace();
            }
            if (quality.layerInspection)
                host.layers.emplace();
            // engine_stage_material builds it for a shader that leaves discarding to the cutoff.
            std::optional<Shader> holes;
            if (const auto file = dir / (detail::materialProgram(name, "cut-depth") + ".dxil"); std::filesystem::exists(file))
                holes.emplace(file), host.cutDepth.emplace(), host.solidDepth.emplace();
            std::optional<Shader> brief; // Needs a build that staged it. Else the whole program records the surface.
            if (const auto file = dir / (airName + detail::materialProgram(name, "surface") + ".dxil");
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
                const Shader surface(dir / (seen + prefix + lobePass + "-ps.dxil"));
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
                const Shader apart(dir / (seen + "lobes-scatter-" + lobePass + "-ps.dxil"));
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
        if (quality.temporalScale != TemporalScale::off) {
            historyState = UINT(chosen.size());
            chosen.push_back(descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 5));
            chosen.push_back(descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 2));
            prefix = "temporal-";
        }
        screen = signature(*ctx.gpu.Get(), chosen, std::span(samplers).first(samplerCount));
        // With an open sky another program spares the history of an even sky.
        const auto resolved = [&](const std::string& name) {
            return !prefix.empty() && quality.openSky ? dir / ("open-sky-" + prefix + name + "-ps.dxil") : pixel(prefix + name);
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
    };
    // Keep the display, scene and flight slots common. Each prepared profile
    // has a disjoint descriptor range, even when it shares some images.
    struct Raster {
        RasterProfile profile;
        d3d12::TransportStates states;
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
    d3d12::LightPointPass lightPoints; // Quality::diffuseGrid or ambientOcclusion.
    LightPointState lastPoints;
    d3d12::ContactPass contacts; // Quality::contactShadows.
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
    std::string cullingReason;
    // Neither asks for memory again in the frames after it found none, unless the scene changes.
    static constexpr unsigned PAUSE = 300;
    unsigned pickPause = 0, hidePause = 0;
    std::vector<unsigned> own, stand;
    ScatterMode lastScatter = ScatterMode::none;
    uint64_t lastPointBytes = 0;
    uint64_t pointsBegin = 0; // Behind the lights, and behind the probes where there are any.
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
    // Whether the depth draws of a view hold every opaque surface in it, so that points can hold
    // occlusion. A surface that cuts its own holes is not in them, and neither is a split thin one.
    // Once one was seen the answer stays no, so that the picture does not change as it comes and goes.
    bool partialDepths[2]{}, probeLight = false; // Of the window and of the render targets.
    bool depthHolds(const d3d12::TransportStates& states, std::span<const unsigned> draws, const detail::LobeRoute& route, bool offscreen) {
        auto& partialDepth = partialDepths[offscreen];
        partialDepth |= !states.cutDepth || states.masked || std::ranges::find(thin.enabled, 1) != thin.enabled.end();
        if (!partialDepth && !states.hosts.empty())
            partialDepth = std::ranges::any_of(draws, [&](unsigned id) {
                const auto& material = scene.materials[scene.draws[id].material];
                // Lobed surfaces write theirs with the stock programs. Glass has none, nor what looks behind itself.
                if (material.shader < 0 || detail::seesBehind(seeing, material.shader) || detail::transmissive(material, route))
                    return false;
                return !states.hosts[size_t(material.shader)].cutDepth;
            });
        return !partialDepth;
    }
    std::vector<d3d12::Resource> resolveTextures;
    std::unique_ptr<d3d12::FieldPass> field;
    bool fieldFailure = false;
    // The solid scene behind transmissive surfaces (Quality::lobes) and those of `seeing`, and the lobe program.
    std::unique_ptr<d3d12::SceneColour> colour;
    std::vector<uint8_t> seeing; // Host shaders that call behind, by Quality::shaders index, or empty.
    std::vector<uint8_t> lobedHosts; // Those staged with LOBES, or empty.
    int lobeProgram = -1;
    detail::ThinDraws thin;
    d3d12::Resource widths, splitIndices;
    D3D12_INDEX_BUFFER_VIEW splitView{};
    D3D12_VERTEX_BUFFER_VIEW widthView{};
    std::vector<unsigned> held; // Transmissive draws waiting for the copy.
    std::vector<unsigned> heldSkin; // Scattering draws waiting for their own pass.
    std::vector<unsigned> heldSeeing; // Draws of shaders that call behind, waiting for the copy.
    detail::ReceiverDraws receivers; // Of the reflection pass.
    std::array<d3d12::Resource, d3d12::FRAME_COUNT> localUpload;
    d3d12::Resource shadowDepth;
    d3d12::Resource shadowStill; // The depth of what stands still, with Quality::movingShadows. Waits to be copied from.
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
    bool gpuDeformation = false, bent = false;
    bool posed = false;  // GPU skinning ran for a render target of this window frame.
    bool beside = false; // The last window frame was a draw, so render targets stand beside a window.
    std::filesystem::path shaderDirectory;
    // Quality::outputPass: automatic exposure and HDR for the window.
    d3d12::OutputPass mapping;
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
    d3d12::SkyPass sky; // Quality::sky.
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
    UINT reflectBase = 0;
    Output request;
    OutputState state;
    bool hdrActive = false;
    glm::vec4 clearHint{};
    static glm::vec4 encodeClear(glm::vec4 clear, float scale) {
        if (scale > 0) {
            for (int c = 0; c < 3; ++c) {
                const float x = std::max(clear[c], 0.f);
                clear[c] = (x <= .04045f ? x / 12.92f : std::pow((x + .055f) / 1.055f, 2.4f)) * scale;
            }
        }
        return clear;
    }
    D3D12_CLEAR_VALUE displayHint(bool hdr) const {
        using namespace d3d12;
        const auto color = hdr ? encodeClear(clearHint, request.paperWhite / detail::scRgbWhite) : glm::vec4(0, 0, 0, 1);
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
                   .preference = config.preferLowPower ? DXGI_GPU_PREFERENCE_MINIMUM_POWER : DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE}),
          scene(scene), skin(scene) {
        using namespace d3d12;
        moving = detail::movingShaders(config.shaderDirectory, quality);
        seeing = detail::seeingShaders(config.shaderDirectory, quality);
        lobedHosts = detail::lobedShaders(config.shaderDirectory, quality);
        readableDepth = !seeing.empty();
        detail::checkPicturesRead(config.shaderDirectory, quality);
        checkExtent(config.width, config.height);
        shaderDirectory = config.shaderDirectory;
        vsync = config.vsync;
        detail::resolveShadowFallback(quality, context.raytracing);
        const bool trace = quality.tracing != Tracing::raster && context.raytracing;
        if (!trace && quality.tracing == Tracing::required)
            throw std::runtime_error("Required DXR 1.1 unavailable");
#ifdef ENGINE_STUDIO_BENCHMARK
        if (quality.benchmark)
            for (auto& timer : timestamps)
                timer.create(context);
#endif
        reverse = quality.reversedDepth;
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
                            quality.sceneSamples == 4 || (quality.alternateRaster && quality.alternateRaster->sceneSamples == 4));
            readableDepth = true;
        }
        primary.states.create(context, config.shaderDirectory, trace, quality, hasThin, clusterStore.has_value());
        if (quality.field.enabled())
            field = std::make_unique<FieldPass>(context, config.shaderDirectory, quality.field);
        if (quality.photometric)
            ++firstMaterial;
        if (quality.shadowPages)
            ++firstMaterial;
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
            temporalMirror = mirrors && quality.temporalScale != TemporalScale::off;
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
            // Page slices own slots [2, 2 + shadowPages).
            alternate->dsv = 2 + quality.shadowPages;
            firstMaterial += RESERVED;
            if (alternate->profile.sceneSamples == primary.profile.sceneSamples) {
                alternate->states = primary.states;
            } else {
                auto other = quality;
                other.sceneSamples = alternate->profile.sceneSamples;
                other.shadowResolution = alternate->profile.shadowResolution;
                other.alternateRaster.reset();
                alternate->states.create(context, config.shaderDirectory, false, other, hasThin, clusterStore.has_value());
            }
        }
        auto bindings = render::bindMaterials(scene);
        const auto lobeMaps = quality.lobes ? render::bindLobeMaps(scene) : std::vector<render::LobeMaps>{};
        geometry.compression.forceUncompressed = config.forceUncompressedTextures;
        geometry.upload(context, heap, scene, bindings,
                        {.reserved = firstMaterial, .hitRecords = trace, .bakedLight = quality.bakedLight,
                         .lobes = lobeMaps});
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
        gpuDeformation = quality.computeBend || quality.skinning != nullptr;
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
                                        ? diffuseEnd(quality.diffuseDraws)
                                        : render::lights::MAX_BYTES + (quality.shadowPages ? render::shadows::MAX_BYTES : 0);
            localData = context.buffer(lightBytes,
                                       D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Local lights",
                                       quality.diffuseGrid || quality.ambientOcclusion || quality.volumes || quality.contactShadows || quality.rayShadows
                                           ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS
                                           : D3D12_RESOURCE_FLAG_NONE);
            pointsBegin = lightBytes;
            probeLight = quality.diffuseGrid;
            if ((quality.diffuseGrid || quality.ambientOcclusion) && !trace) {
                lightPoints.create(context, config.shaderDirectory);
                readableDepth = true;
            }
            if (quality.contactShadows && !trace) {
                contacts.create(context, config.shaderDirectory);
                readableDepth = true;
            }
            if (quality.rayShadows && !trace && context.raytracing) {
                rayShadows.create(context, config.shaderDirectory);
                readableDepth = true;
            }
            if (quality.diffuseGrid && quality.temporalScale != TemporalScale::off)
                (void)diffuse.prepare(context, shaderDirectory, geometry, scene, skin.firstDraw(), DiffuseLight::shared);
        }
        if (quality.computeBend) {
            const auto pose = skin.bindPose();
            bends.create(context, config.shaderDirectory, pose, pose.size());
        }
        if (quality.skinning) {
            if (quality.computeBend)
                throw std::invalid_argument("GPU skinning and bends cannot share the deformation tail");
            if (quality.skinning->vertices()) // A setup that takes actors later may start empty.
                (void)skin.bindPose();
            skins.create(context, config.shaderDirectory, *quality.skinning, scene,
                         quality.temporalScale != TemporalScale::off);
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
        dsv.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 2 * profiles + quality.shadowPages);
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
            occlusion.create(context, config.shaderDirectory, quality.sceneSamples, quality.diffuseGrid);
            readableDepth = true;
        }
        if (quality.volumes) {
            volumes.create(context, config.shaderDirectory, quality.shadowPages != 0, quality.sceneSamples, quality.volumes);
            readableDepth = true;
        }
        clearHint = config.offscreenClear;
        display.create(context, static_cast<HWND>(config.window), config.width, config.height);
        if (primary.states.historyState)
            noDetail = historyPair(16);
        resize(config.width, config.height);
        if (quality.outputPass)
            mapping.create(context, config.shaderDirectory, quality.bloomPyramid);
        if (quality.focusBlur)
            focus.create(context, config.shaderDirectory, d3d12::OutputPass::SLOTS);
        if (quality.outlineSamples)
            outlines.create(context, config.shaderDirectory, *primary.states.mesh.Get(), quality.shaders, quality.outlineSamples);
        if (quality.debugDraw)
            debugShapes.create(context, config.shaderDirectory);
        if (primary.states.fogVolume)
            air.create(context);
        if (quality.fogTile)
            fog.create(context, config.shaderDirectory, quality.shadowPages != 0, *primary.states.mesh.Get(),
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
        const bool wanted = request.hdr != Hdr::off;
        static_assert(noexcept(display.probe()), "A display check must never throw out of a frame");
        const auto found = wanted ? display.probe() : d3d12::Display::Capability{};
        // probe() leaves the reason empty when it ran out of memory.
        const std::string reason = found.failed && found.reason.empty() ? "Display check failed" : found.reason;
        // A failed display query keeps what is shown and asks again at the next check.
        const bool use = found.failed && request.hdr == Hdr::available
                             ? hdrActive
                             : mapping.ready() && (request.hdr == Hdr::always || (request.hdr == Hdr::available && found.hdr));
        if (found.failed && request.hdr == Hdr::available) {
            state.reason = reason; // Keep the format and peak in use.
            return;
        }
        if (use != display.hdr()) {
            display.encode(context, rtvs, use, displayHint(use));
            rendered = false;
        }
        hdrActive = use;
        if (use) {
            if (overlay)
                overlay->pass.enableHdr(context);
        }
        const float peak = request.peak > 0 ? request.peak : found.peak > 0 ? found.peak : detail::fallbackPeak;
        state = {.hdr = use,
                 .format = use ? "R16G16B16A16_FLOAT scRGB (linear Rec.709, 1 = 80 nits)" : "R8G8B8A8_UNORM sRGB",
                 .paperWhite = use ? request.paperWhite : 0,
                 .peak = use ? std::max(peak, request.paperWhite) : 0,
                 .displayPeak = found.peak,
                 .reason = wanted && !use ? reason : std::string{}};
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
    d3d12::Resource pageImage(UINT layers, UINT size, D3D12_RESOURCE_STATES first = d3d12::READ) {
        using namespace d3d12;
        auto desc = imageDesc(size, size, DXGI_FORMAT_R32_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
        desc.DepthOrArraySize = static_cast<UINT16>(layers);
        D3D12_CLEAR_VALUE clear{};
        clear.Format = DEPTH_FORMAT;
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
            upload = pageUpload(layers);
    }
    // The new pool exists before the queue is drained, so a failure keeps the old one.
    void resizePages(UINT size) {
        requireUsable();
        const UINT layers = shadowDepth->GetDesc().DepthOrArraySize;
        auto next = pageImage(layers, size);
        auto still = shadowStill ? pageImage(layers, size, D3D12_RESOURCE_STATE_COPY_SOURCE) : d3d12::Resource{};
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
    }
    // Between the page array, ready to draw, and the layers that hold what stands still.
    std::vector<D3D12_RESOURCE_BARRIER> pageBarriers;
    void copyPages(ID3D12GraphicsCommandList& list, std::span<const render::shadows::Update> updates) {
        constexpr auto DRAWN = D3D12_RESOURCE_STATE_DEPTH_WRITE, FROM = D3D12_RESOURCE_STATE_COPY_SOURCE,
                       INTO = D3D12_RESOURCE_STATE_COPY_DEST;
        const auto turn = [&](bool back) {
            pageBarriers.clear();
            const auto add = [&](ID3D12Resource* resource, UINT layer, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
                D3D12_RESOURCE_BARRIER barrier{};
                barrier.Transition = {resource, layer, back ? after : before, back ? before : after};
                pageBarriers.push_back(barrier);
            };
            for (const auto& update : updates)
                if (update.still != render::shadows::Still::none) {
                    add(shadowDepth.Get(), update.slot, DRAWN, update.saves() ? FROM : INTO);
                    if (update.saves())
                        add(shadowStill.Get(), update.slot, FROM, INTO);
                }
            if (!pageBarriers.empty())
                list.ResourceBarrier(UINT(pageBarriers.size()), pageBarriers.data());
            return !pageBarriers.empty();
        };
        if (!turn(false))
            return;
        for (const auto& update : updates)
            if (update.still != render::shadows::Still::none) {
                const auto layer = [&](const d3d12::Resource& pages) {
                    D3D12_TEXTURE_COPY_LOCATION at{};
                    at.pResource = pages.Get();
                    at.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    at.SubresourceIndex = update.slot;
                    return at;
                };
                const auto from = layer(update.saves() ? shadowDepth : shadowStill), to = layer(update.saves() ? shadowStill : shadowDepth);
                list.CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
            }
        turn(true);
    }
    d3d12::Resource pageUpload(UINT layers) {
        return context.buffer(render::shadows::MAX_BYTES + layers * sizeof(detail::PageFrame),
                              D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Shadow updates");
    }
    ~Impl() {
        try {
            context.drain();
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
        }
    }
    d3d12::Resource makeDepth(unsigned w, unsigned h, UINT samples, bool sceneDepth) {
        using namespace d3d12;
        D3D12_CLEAR_VALUE clear{};
        clear.Format = DEPTH_FORMAT;
        clear.DepthStencil = {sceneDepth && reverse ? 0.f : 1.f, 0};
        auto desc = imageDesc(w, h, DEPTH_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
        desc.SampleDesc.Count = samples;
        if (sceneDepth && readableDepth)
            desc.Format = DXGI_FORMAT_R32_TYPELESS;
        return context.create(desc, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_HEAP_TYPE_DEFAULT, L"Depth", &clear);
    }
    d3d12::Resource makeColor(unsigned w, unsigned h, UINT samples) {
        using namespace d3d12;
        D3D12_CLEAR_VALUE clear{};
        clear.Format = HDR_FORMAT;
        auto desc = imageDesc(w, h, HDR_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        desc.SampleDesc.Count = samples;
        return context.create(desc, READ, D3D12_HEAP_TYPE_DEFAULT, L"Lighting and history", &clear);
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
        if (colour)
            for (UINT i = 0; i < 2; ++i) // A render target has one depth for both rasters.
                if (offscreen || i == (&set == &primary ? 0u : 1u))
                    colour->depthView(context, table, offscreen ? offscreen->images[TargetView::DEPTH].Get() : set.window.depth.Get(), i);
        for (UINT i = 0; i < 2; ++i) {
            const UINT fields[] = {HDR, MOTION, HISTORY0 + 1 - i};
            for (UINT slot = 0; slot < 3; ++slot)
                context.gpu->CreateShaderResourceView(surface(set, fields[slot], offscreen).Get(), nullptr,
                                                      table.cpu(set.srv + POST_INPUTS + 3 * i + slot));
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
        if (!slot || scatter.fits(slot, w, h))
            return true;
        UINT64 bytes = detail::scatterBytes(w, h, primary.profile.sceneSamples);
        for (UINT i = 0; i < views->targets.size(); ++i)
            bytes += views->targets[i].imageBytes + (1 + i == slot ? 0 : scatter.bytes(1 + i));
        return bytes <= d3d12::targetMemoryLimit;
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
        pickPause = hidePause = 0;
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
    std::optional<UINT64> localHeadroom() const noexcept {
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if (FAILED(context.adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)))
            return std::nullopt;
        return info.Budget - std::min(info.CurrentUsage, info.Budget);
    }
    // A failed DXGI query cannot establish headroom for the larger tier.
    d3d12::TemporalPair prepareHistory(unsigned w, unsigned h, UINT64 budget, UINT64& charge) const {
        using namespace d3d12;
        TemporalPair pair;
        const auto headroom = localHeadroom();
        budget = std::min(budget, headroom.value_or(budget));
        // A separate committed allocation is rounded up for each member.
        const auto alignment = UINT64(D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT);
        budget -= budget % (2 * alignment);
        charge = 0;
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
        charge = size;
        pair = historyPair(bytes);
        pair.enhanced = bytes == UINT64(w) * h * 40;
        return pair;
    }
    d3d12::TemporalPair historyPair(UINT64 bytes) const {
        d3d12::TemporalPair pair;
        pair.bytes = bytes * 2;
        for (auto& buffer : pair.data)
            buffer = context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Temporal detail",
                                    D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        return pair;
    }
    WindowReflection reflectWindow(unsigned w, unsigned h) {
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
                                localHeadroom().value_or(targetMemoryLimit), temporalMirror);
        return next;
    }
    // Call with the queue drained.
    void adoptReflection(WindowReflection&& next, unsigned w, unsigned h) {
        using namespace d3d12;
        windowReflection = std::move(next);
        const auto& r = windowReflection;
        if (r.result)
            reflect.views(context, 0, *primary.window.color[HISTORY0 - HDR].Get(),
                          *primary.window.color[HISTORY1 - HDR].Get(), *r.pyramid.Get(), *r.range.Get(),
                          *primary.window.color[0].Get(), *primary.window.color[1].Get(), *r.result.Get(), r.mirror, w, h);
    }
    // Give prospective targets what the view profile keeps. imageBytes holds the images' charge.
    void furnish(std::vector<d3d12::TargetView>& next) {
        using namespace d3d12;
        if (profile.screenReflections)
            for (auto& view : next) {
                const auto w = view.shape.width, h = view.shape.height;
                view.pyramid = ReflectionPass::image(context, w, h);
                view.depthRange = ReflectionPass::image(context, w, h);
                view.reflection = ReflectionPass::result(context, w, h);
                view.mirror.prepareTrace(context, w, h);
            }
        UINT64 remaining = targetMemoryLimit;
        for (const auto& view : next)
            remaining -= std::min(view.imageBytes, remaining);
        // Attachments are already resident. Reserve every minimum once against the smaller of
        // the remaining cap and current headroom, before considering larger histories.
        remaining = std::min(remaining, localHeadroom().value_or(remaining));
        if (profile.temporalScale != TemporalScale::off) {
            UINT64 pending = 0;
            for (const auto& view : next)
                pending += minimumHistory(view.shape.width, view.shape.height);
            for (auto& view : next) {
                pending -= minimumHistory(view.shape.width, view.shape.height);
                UINT64 charge = 0;
                view.temporal = prepareHistory(view.shape.width, view.shape.height,
                                               historyAllowance(remaining, remaining, pending), charge);
                view.imageBytes += charge;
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
            auto& t = views->targets[i];
            reflect.views(context, 1 + i, *t.images[TargetView::HISTORY0].Get(),
                          *t.images[TargetView::HISTORY1].Get(), *t.pyramid.Get(), *t.depthRange.Get(),
                          *t.images[TargetView::HDR].Get(), *t.images[TargetView::MOTION].Get(),
                          *t.reflection.Get(), t.mirror, t.shape.width, t.shape.height);
        }
    }
    // Replace what `next` keeps differently. The images and pictures of every view stay. Everything
    // new exists before the queue is drained, so a failure keeps the old profile drawing.
    void configureViews(const ViewProfile& next) {
        using namespace d3d12;
        requireUsable();
        const auto old = std::exchange(profile, next);
        try {
            UINT64 charge = 0;
            auto history = prepareHistory(width, height, UINT64(256) << 20, charge);
            auto reflection = reflectWindow(width, height);
            std::vector<TargetView> parts;
            if (views) {
                std::vector<RenderTarget> shapes;
                for (const auto& target : views->targets)
                    shapes.push_back(target.shape);
                const auto bytes =
                    checkTargetMemory(context, shapes, primary.profile.sceneSamples, profile.screenReflections);
                parts.resize(shapes.size());
                for (size_t i = 0; i < parts.size(); ++i) {
                    parts[i].shape = shapes[i];
                    parts[i].imageBytes = bytes[i];
                }
                furnish(parts);
            }
            context.drain();
            temporal = std::move(history);
            adoptReflection(std::move(reflection), width, height);
            postViews(primary, heap);
            if (sets && sets->budget.active())
                postViews(primary, sets->budget.active()->heap);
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
    void windowImages(WindowImages& next, unsigned w, unsigned h, UINT samples) {
        using namespace d3d12;
        next.depth = makeDepth(w, h, samples, true);
        for (UINT i = HDR; i < COUNT; ++i)
            next.color[i - HDR] = makeColor(w, h, i == HDR || i == MOTION ? samples : 1);
    }
    // Grow the shared transmission copy to cover a view. Drains the queue only when it grows.
    void growColour(unsigned w, unsigned h) {
        if (!colour || colour->fits(w, h))
            return;
        context.drain();
        colour->allocate(context, w, h);
        colour->views(context, heap);
        colour->targets(context, rtvs);
        if (views)
            for (const auto& target : views->targets)
                colour->views(context, target.heap);
        if (sets && sets->budget.active())
            colour->views(context, sets->budget.active()->heap);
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
        if (alternate) {
            checkExtent(w, h);
            windowImages(first, w, h, primary.profile.sceneSamples);
            if (alternate->profile.sceneSamples == primary.profile.sceneSamples)
                second = first;
            else
                windowImages(second, w, h, alternate->profile.sceneSamples);
        }
        TemporalPair history;
        if (primary.states.historyState) {
            checkExtent(w, h);
            UINT64 charge = 0;
            history = prepareHistory(w, h, UINT64(256) << 20, charge);
        }
        // Only presentTargets clears the window. The hint matches its usual opaque black.
        const auto hint = displayHint(display.hdr());
        display.resize(context, rtvs, w, h, &hint);
        temporal = std::move(history);
        rendered = false;
        if (alternate) {
            primary.window = std::move(first);
            alternate->window = std::move(second);
            windowViews(*alternate);
        } else {
            windowImages(primary.window, w, h, primary.profile.sceneSamples);
        }
        if (profile.screenReflections) {
            windowReflection = {}; // Make room first, as for the images above.
            adoptReflection(reflectWindow(w, h), w, h);
        }
        windowViews(primary);
        growColour(w, h);
        scatter.release(0); // It also reads the old motion image.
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
        if (views && views->failed)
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
        const auto bytes = checkTargetMemory(context, list, samples, profile.screenReflections);
        for (const auto& shape : list)
            growColour(shape.width, shape.height);

        // Build the whole replacement first. A failure here leaves the current set intact.
        std::vector<UINT> feeds(offsets.size(), UINT32_MAX);
        for (UINT i = 0; i < list.size(); ++i)
            if (list[i].material != UINT32_MAX)
                feeds[list[i].material] = i;
        std::vector<TargetView> next;
        next.reserve(list.size());
        for (size_t i = 0; i < list.size(); ++i) {
            next.push_back(createTarget(context, list[i], samples, reverse, descriptors, readableDepth));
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
        if (request.hdr == Hdr::available && ++checks == 30) {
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
        detail::checkHud(hud.quads(), pass.modes(), v.drawn, pass.formats(), geometry.sourceFormats());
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
        if (scale > 0) {
            pass.enableHdr(context);
            clear = encodeClear(clear, scale);
        }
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
        posed = beside = false;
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
        const auto expected = detail::temporalViewport(packet.temporal.scale, target.shape.width, target.shape.height);
        if (packet.view.screen.x != float(expected.width) || packet.view.screen.y != float(expected.height))
            throw std::invalid_argument("Prepare the view at its render target size");
        const auto lightBytes = packet.lightWords.size_bytes();
        if (packet.instances.size() != geometry.draws.size() || !lightBytes ||
            lightBytes > render::lights::MAX_BYTES + (packet.diffuseOffset ? triangleBegin - diffuseBegin : 0))
            throw std::invalid_argument("Invalid render target packet");
        (void)skin.changed(); // Reject a changed vertex or draw range here.
        return &target;
    }

    // Light and integrate the view's fog. Before the scene pass, with its heap bound.
    void fogVolume(d3d12::List& list, const Packet& packet, const Effects& effects, const Lighting& exposed,
                   const detail::Constants& frame, const d3d12::Descriptors& active, D3D12_GPU_VIRTUAL_ADDRESS base, UINT slot,
                   glm::uvec2 size, d3d12::TargetView* offscreen, std::uint32_t parts) {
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
        in.ambient = exposed.ambient; // Surfaces add the environment to the ambient.
        if (hasEnvironment)
            in.ambient += fogSky * effects.environmentScale;
        in.gain = frame.reserved[1].x;
        in.cut = packet.effectCut;
        in.volume = air.buffer().GetGPUVirtualAddress();
        in.parts = parts;
        if (effects.openSky.enabled() && openSky.ready()) {
            in.around = &openSky.shares();
            in.aroundAt = OpenSkyPass::FOG;
        }
        const auto weather = packet.weather.beside(effects.openSky, effects.openSky.enabled() && openSky.ready() ? openSky.carried() : 0);
        if (falling.ready() && weather.misty) {
            in.weather = weather.medium.air;
            in.weather.more.w = effects.fog.distance;
        }
        fog.record(context, list, slot, effects.fog, packet.camera, size, in);
    }

    bool record(const Packet& packet, const Lighting& lights, const Effects& effects, FrameStats::Totals* stats,
                bool separateResolve) {
        using namespace d3d12;
        if (!geometry.retired.empty())
            (void)geometry.collect(context);
        if (fieldFailure || (sets && sets->budget.failed()))
            throw std::logic_error("Recreate the pipeline after a failed submission");
        requireUsable();
        const auto plan = field ? field->prepare(context, packet.field) : FieldPass::Plan{};
        auto* const offscreen = selectTarget(packet);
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
        // The output pass takes over the display mapping for automatic exposure and an HDR window.
        if (!offscreen)
            checkDisplay();
        const bool automatic = effects.exposure.mode == ExposureMode::automatic;
        const bool pyramid = detail::pyramidBloom(effects.finish); // Validated: needs the output pass.
        const bool defocused = focus.ready() && detail::defocuses(effects); // It requires the output pass.
        const bool raining = falling.ready() && packet.weather.drops.count > 0;
        const bool linear = mapping.ready() && (raining || automatic || (!offscreen && hdrActive) || pyramid || defocused || detail::sharpens(effects.finish));
        const UINT outputSlot = offscreen ? 1 + packet.target : 0;
        Lighting exposed = lights;
        D3D12_CPU_DESCRIPTOR_HANDLE linearTarget{};
        float historyScale = 1;
        if (mapping.ready()) {
            // Every frame of the view, so the history scale stays current across paths. The reading
            // this frame stores must be here, so scripted runs repeat their pixels.
            if (automatic)
                mapping.await(context, outputSlot, track.wanted(outputSlot));
            mapping.poll(context, [&](UINT at, std::uint32_t generation, const ExposureReading& reading) {
                track.read(at, generation, reading);
            });
            exposed.exposure = track.begin(outputSlot, lights.exposure, packet.hostCut, automatic);
            historyScale = track.historyScale(outputSlot, exposed.exposure);
        }
        if (linear)
            linearTarget = mapping.prepare(context, outputSlot, viewWidth, viewHeight);
        if (linear && pyramid)
            mapping.prepareBloom(context, outputSlot);
        if (defocused)
            focus.prepare(context, outputSlot, historyWrite, mapping.image(outputSlot),
                          *surface(*raster, HISTORY0 + historyWrite, offscreen).Get(), viewWidth, viewHeight);
        if (packet.outline.active()) {
            outlines.reserve(context, packet.outline.area, {viewWidth, viewHeight}, largestView());
            if (!offscreen && hdrActive)
                outlines.enableHdr(context);
        }
        if (packet.debug.active() && !offscreen && hdrActive)
            debugShapes.enableHdr(context);
        auto frame = detail::constants(packet, exposed, effects, resolution, skin.firstDraw());
        if (defocused)
            frame.optics.y = 0; // The resolve then draws the motion streaks alone.
        frame.temporal.x = std::min(frame.temporal.x, packet.memory);
        if (packet.temporal.scale != TemporalScale::off) {
            const bool entering = packet.temporal.splitCoverage && packet.unchangedSurfaces;
            const float historyMode = packet.accumulate ? 28.f : entering ? 20.f : 12.f;
            frame.finishBloom.w += detailPair.enhanced ? historyMode : 4.f;
            if (packet.resetDetail)
                frame.temporal.x = 0.f;
            frame.reserved[2].z = float(viewWidth);
            frame.reserved[2].w = float(viewHeight);
        }
        // Which program draws a surface, with and without its lobes.
        const detail::LobeRoute route = effects.disableLobes ? detail::LobeRoute{} : detail::LobeRoute{lobeProgram, lobedHosts};
        frame.direction.w = float(packet.shadeOffset);
        if (packet.patchOffset)
            frame.bounce.w = -float(packet.patchOffset);
        if (packet.diffuseOffset)
            frame.bounce.w = -float(diffuseBegin / 4);
        const bool opened = openSky.ready() && effects.openSky.enabled();
        if (localData)
            detail::configurePhotometry(frame, effects, hasEnvironment || opened, packet.hasLocalLights(),
                                        packet.reconstructSpots, lobeProgram >= 0 && detail::anyHair(scene, detail::LobeRoute{lobeProgram, lobedHosts}));
        if (opened) {
            const glm::uvec2 size{packet.temporal.width, packet.temporal.height};
            auto drawn = frame; // With the direction of depth that draws.
            if (reverse)
                detail::reverseDepth(drawn, packet.clipPlanes);
            openSky.plan(context, outputSlot, effects.openSky, packet.camera,
                         {.size = size, .jitter = glm::vec2(frame.jitter) * glm::vec2(size), .gain = frame.reserved[1].x,
                          .dim = effects.environmentScale, .ambient = exposed.ambient, .fog = effects.fog.ambientScale, .cut = packet.effectCut,
                          .depth = detail::cloudDepth(drawn.vp, packet.camera.eye, packet.camera.forward), .many = raster->profile.sceneSamples == 4});
            // The atlas holds light times a scale of its own.
            frame.reserved[0].w = effects.environmentScale / openSky.scale();
        }
        if (packet.plainSpots)
            frame.reserved[0].x = 2;
        frame.radiance.w = detail::layerWord(lights, packet.layeredLamps);
        if (states.alternate)
            frame.reserved[3].w = 1;
        else if (widths && raster->profile.sceneSamples == 1 && packet.temporal.scale != TemporalScale::off)
            frame.reserved[3].w = packet.temporal.splitCoverage ? -1.f : -2.f;
        if (atmosphere)
            detail::configureAtmosphere(frame, effects);
        if (reverse)
            detail::reverseDepth(frame, packet.clipPlanes);
        if (shadowDepth)
            frame.reserved[2].x = 1;
        detail::OutputFrame finalPass{};
        if (linear) {
            const auto pre = exposed.exposure;
            // Positive while adapting: the resolve then extracts bloom at the displayed gain.
            frame.temporal.w = automatic && !packet.hostCut ? historyScale : -historyScale;
            const bool hdrView = !offscreen && hdrActive;
            const auto& f = effects.finish;
            finalPass = detail::outputFrame(
                effects.exposure, {frame.finishTone, detail::finishEnabled(f), pyramid ? .25f * f.bloom : 0.f, f.sharpen}, pre,
                packet.hostCut, outputSlot,
                viewWidth, viewHeight, hdrView, hdrView ? state.peak / state.paperWhite : 1.f, hdrScale(),
                track.views[outputSlot].frames);
        }
        // Reject CPU tail revisions and unsupported packing before recording.
        const auto skinning = skins.profile(effects.packedMotion, effects.firstPackedDraw);
        if (skinning.count)
            (void)skin.bindPose();
        const auto changes = skinning.count || packet.bend.count
                                 ? detail::SkinUpload::Ranges{}
                                 : slot.stageVertices(context, skin);
        auto& lightStage = flight ? flight->lights : localUpload[cursor];
        const auto lightBytes = packet.lightWords.size_bytes();
        const auto uploadBytes = lightBytes + packet.diffuseUpload.size_bytes();
        if (localData && (!lightStage || lightStage->GetDesc().Width < uploadBytes)) {
            context.wait(slot.serial);
            lightStage = context.buffer(std::bit_ceil(uploadBytes), D3D12_RESOURCE_STATE_GENERIC_READ,
                                        D3D12_HEAP_TYPE_UPLOAD, L"Light changes");
        }
        // A view may be recorded several times before the window path advances,
        // so each flight stages its own table. slot.begin() waits for its last use.
        auto& pageStage = flight ? flight->shadows : shadowUpload[cursor];
        if (shadowDepth && !pageStage)
            pageStage = pageUpload(shadowDepth->GetDesc().DepthOrArraySize);
        if (offscreen) {
            // A fresh target has no history, whatever the caller's renderer remembers.
            if (!views->drawn[packet.target])
                frame.temporal.x = 0;
        }
        const bool accumulate = packet.view.sampling == render::Sampling::temporal;
        const auto occlude = detail::supportedOcclusion(effects.ambientOcclusion, packet.diffuseField != 0);
        const UINT samples = raster->profile.sceneSamples;
        // Smooth light at a few points of the picture instead of at every pixel. It needs the depth first.
        LightPointState atPoints;
        if (effects.lightPoints == LightPoints::automatic && lightPoints.created() && !rays && states.paged &&
            !effects.jointFiltering && effects.finish.debug != Finish::layers) {
            atPoints.probes = packet.diffuseField != 0;
            atPoints.occlusion = occlude.enabled && occlusion.ready() &&
                                 (occlude.quality != OcclusionQuality::traced ||
                                  detail::pointsCarryRays(packet.temporal.width, packet.temporal.height)) &&
                                 depthHolds(states, packet.opaque, route, offscreen != nullptr);
        }
        const bool points = atPoints.probes || atPoints.occlusion;
        // The shade of the view lies behind its light points.
        const auto contactBegin = pointsBegin + (points ? detail::pointLayout(packet.temporal.width, packet.temporal.height).bytes() : 0);
        const auto touching = contacts.created() && !rays && states.paged ? detail::contactShown(effects, frame, packet.shadowWords)
                                                                           : detail::ContactLights{};
        const auto traced = rayShadows.created() && !rays && states.paged ? detail::raysShown(effects, frame, packet.shadowWords)
                                                                          : detail::ContactLights{};
        // The trees of a new scene come in over some frames. The shadow maps draw until they are there.
        lastRays = {};
        d3d12::RayScene::Look casting;
        if (traced.any())
            casting = rayShadows.scene.look(context, scene, geometry, packet.instances, packet.casters,
                                            frame.temporal.z >= 0 ? unsigned(frame.temporal.z) : UINT32_MAX,
                                            [&](unsigned id, const render::Material& material, const render::Instance& inst) {
                                                using Caster = d3d12::RayScene::Caster;
                                                if (colour && !effects.disableLobes && material.shader < 0 &&
                                                    render::lobes::shadowStrength(material.lobes.transmission, inst.surface.y) == 0)
                                                    return Caster::none; // As lobeShadowCut in mesh.slang.
                                                // Only the shader itself knows where it moves a corner or cuts a hole.
                                                if (packet.motion.moves(material.shader) ||
                                                    (material.shader >= 0 && (inst.surface.w > 0 || !states.hosts[size_t(material.shader)].cutDepth)))
                                                    return Caster::maps;
                                                const auto mesh = packet.store && !packet.choices.empty() ? packet.choices[id].mesh : render::clusters::NONE;
                                                return mesh != render::clusters::NONE && !scene.clusters.meshes[mesh]->away.empty() ? Caster::maps : Caster::rays;
                                            },
                                            [&] { return localHeadroom(); });
        bool tracing = traced.any() && casting.ready;
        if (tracing)
            try {
                rayShadows.prepare(context, packet.temporal.width, packet.temporal.height);
                reserveLight(contactBegin + detail::contactBytes(packet.temporal.width, packet.temporal.height, true));
            } catch (const DeviceLost&) {
                throw;
            } catch (const std::runtime_error&) { // As without memory for the trees.
                rayShadows.scene.pause();
                casting.full = true, tracing = false;
            }
        const bool contact = touching.any() && !tracing;
        detail::ContactPlan contactPlan;
        detail::RayFrame rayPlan;
        if (tracing) {
            unsigned count = 0;
            rayPlan = detail::rayView(frame, effects, traced, packet.lightWords, packet.shadowWords, packet.temporal.width,
                                      packet.temporal.height, reverse, unsigned(contactBegin / 4), casting.mapped, count);
            tracing = traced.sun || count; // No lamp may reach the view.
            if (tracing)
                lastRays = {.drawn = true, .lamps = count};
        }
        if (effects.rayShadows.enabled && !tracing)
            lastRays.reason = !rayShadows.created()               ? "This graphics card cannot trace rays, or Quality::rayShadows is off"
                              : !states.paged                     ? "Rays need shadow pages. Set Quality::sunCascades or Quality::shadowPages"
                              : casting.full                      ? "The graphics card has too little free memory for rays"
                              : traced.any() && !casting.ready    ? "The trees of the scene are being built"
                                                                  : "This view has no shadow that rays could draw";
        if (points || contact) {
            if (points && !lightPoints.ready(samples))
                lightPoints.add(context, samples, probeLight, occlusion.ready());
            if (contact && !contacts.ready(samples))
                contacts.add(context, samples);
            reserveLight(contactBegin + (contact ? detail::contactBytes(packet.temporal.width, packet.temporal.height, touching.lamps) : 0));
        }
        if (contact)
            contactPlan = detail::contactView(frame, effects, touching, packet.lightWords, packet.shadowWords, packet.temporal.width,
                                              packet.temporal.height, reverse, unsigned(contactBegin / 4));
        lastContact = contact;
        lastContactLamps = contactPlan.count - unsigned(contactPlan.sun);
        // Rays start at the points after the camera pass and keep a history. The horizon needs neither.
        const bool raysAtPoints = atPoints.occlusion && occlude.quality == OcclusionQuality::traced;
        const bool shadeAtPoints = atPoints.occlusion && !raysAtPoints;
        if (shadeAtPoints) {
            // Nothing from the frames before, so their fields can go.
            if (occlusion.bytes(outputSlot)) {
                context.drain();
                occlusion.release(outputSlot);
            }
            frame.occlusion = detail::pointOcclusion(occlude.strength, unsigned(pointsBegin / 4),
                                                     packet.temporal.width, packet.temporal.height);
        } else if (occlusion.ready())
            frame.occlusion = occlusion.prepare(
                context, outputSlot, packet.temporal.width, packet.temporal.height, occlude,
                packet.effectCut || (offscreen && !views->drawn[packet.target]), packet.view.reset,
                detail::occlusionCamera(packet.view.inverseVP, glm::vec3(packet.view.eyeTime)), accumulate);
        const bool scatters = colour && !effects.disableLobes && detail::anyScattering(packet.opaque, scene);
        const bool blurs = scatters && scatter.ready() && detail::scatterShown(effects) &&
                           scatterFits(outputSlot, viewWidth, viewHeight);
        lastScatter = blurs ? ScatterMode::blur
                      : colour && !effects.disableLobes &&
                              (detail::anyScattering(packet.opaque, scene, route) || detail::anyScattering(packet.transparent, scene, route))
                          ? ScatterMode::edge : ScatterMode::none;
        if (blurs && !scatter.fits(outputSlot, viewWidth, viewHeight)) {
            context.drain();
            scatter.allocate(context, outputSlot, viewWidth, viewHeight);
            scatterViews(outputSlot, offscreen);
        }
        const bool reflecting = reflect.ready() && profile.screenReflections && effects.reflections > 0 &&
                                effects.measurement != Measurement::illuminance && !effects.finish.inspectsSurface();
        if (reflecting)
            detail::enableReflections(frame, effects.screenReflections, packet.mirror.moving);
        const auto technique = packet.diffuseOffset
                                   ? diffuse.prepare(context, shaderDirectory, geometry, scene, skin.firstDraw(),
                                                     effects.diffuseLight)
                                   : DiffuseTechnique::off;
        // The extra resolve constants and the borrowed frame inputs share
        // this slot's fence. Only the programmed paths need a second block.
        const auto post = [&] {
            if (field)
                return detail::fieldResolve(frame, packet.field, field->program, lights.ambient);
            return detail::customResolve(frame, effects.resolve, lights.ambient);
        };
        // What may find no memory comes before the list, which could not close after it.
        const UINT flightIndex = UINT(offscreen ? offscreen->cursor : cursor);
        const glm::uvec2 pixels{packet.temporal.width, packet.temporal.height};
        const bool picking = packet.store && packet.picked.active();
        auto* const feed = picking ? packet.store : packet.feed;
        bool culling = packet.hidden.active();
        pyramid::Seen seen;
        if (feed || hiding.ready())
            context.wait(slot.serial);
        if (hiding.ready())
            hiding.collect(outputSlot, flightIndex);
        if (feed) {
            pickPause = PAUSE; // Unless this returns.
            picks.prepare(context, outputSlot, flightIndex, *feed, packet.picked, pixels, PAUSE);
            pickPause = 0;
        }
        if (culling && !(farthest.reserve(context, outputSlot, pixels) && hiding.reserve(context, outputSlot, flightIndex, packet.hidden))) {
            packet.hidden.begin(scene.draws.size()); // Every object draws.
            culling = false;
            hidePause = PAUSE;
        }
        if (picking || culling)
            seen = farthest.begin(outputSlot, reverse, frame.vp, packet.view.reset);
        if (culling)
            hiding.begin(outputSlot, packet.hidden, frame.vp, pixels, reverse, seen, farthest.address(outputSlot));
        auto& list = separateResolve ? slot.begin(context, std::array{frame, post()}, packet.instances)
                                     : slot.begin(context, frame, packet.instances);
        PassTimer::Submission timed(timing, context); // After the wait for this slot, so that its times are there.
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
        if (opened)
            openSky.encode(context, list, &slot);
        if (localData) {
            auto& stage = lightStage;
            const auto bytes = lightBytes;
            const Mapping mapped(*stage.Get());
            std::memcpy(mapped.data(), packet.lightWords.data(), bytes);
            if (opened && packet.distantWord)
                std::memcpy(mapped.data() + 4 * (packet.distantWord + packet.distantScale), &frame.reserved[0].w, sizeof(float));
            // Each list has a separate ExecuteCommandLists. This buffer decays
            // to COMMON between executions. The first copy promotes it to COPY_DEST.
            const auto prefix = packet.diffuseOffset ? sizeof(uint32_t) * packet.diffuseOffset : bytes;
            list.CopyBufferRegion(localData.Get(), 0, stage.Get(), 0, prefix);
            if (bytes > prefix)
                list.CopyBufferRegion(localData.Get(), diffuseBegin, stage.Get(), prefix, bytes - prefix);
            if (opened && packet.distantWord) // Before any pass reads the probes.
                list.CopyBufferRegion(localData.Get(), diffuseBegin + 4ull * (packet.distantWord - packet.diffuseOffset),
                                      &openSky.shares(), 0, 64);
            if (!packet.diffuseUpload.empty()) {
                const auto size = packet.diffuseUpload.size_bytes();
                std::memcpy(static_cast<std::byte*>(mapped.data()) + bytes, packet.diffuseUpload.data(), size);
                list.CopyBufferRegion(localData.Get(), packet.diffuseDestination, stage.Get(), bytes, size);
            }
            if (shadowDepth) {
                auto& upload = *pageStage.Get();
                const Mapping data(upload);
                std::memcpy(data.data(), packet.shadowWords.data(), packet.shadowWords.size_bytes());
                auto* transforms = static_cast<std::byte*>(data.data()) + render::shadows::MAX_BYTES;
                for (const auto& change : packet.changes) {
                    const detail::PageFrame constant{change.matrix, {frame.temporal.z, frame.eyeTime.w, 0, 0}};
                    std::memcpy(transforms + change.slot * sizeof(constant), &constant, sizeof(constant));
                }
                list.CopyBufferRegion(localData.Get(), render::lights::MAX_BYTES, &upload, 0,
                                      packet.shadowWords.size_bytes());
            }
            transition(list, *localData.Get(), D3D12_RESOURCE_STATE_COPY_DEST, READ);
        }
        const auto weather = packet.weather.beside(effects.openSky, opened ? openSky.carried() : 0);
        const bool misty = falling.ready() && weather.misty, wetted = falling.ready() && packet.weather.ground;
        const bool fogged = fog.ready() && (effects.fog.enabled() || misty) && effects.measurement != Measurement::illuminance &&
                            effects.finish.debug != Finish::layers;
        VolumePass::Inputs gas;
        smoke.jobs.clear();
        if (packet.volumes && !packet.volumes->empty()) {
            // The gas moves on in any case. It draws unless the view shows something else than light.
            const bool shown = effects.measurement != Measurement::illuminance && !effects.finish.inspectsSurface();
            packet.volumes->frame(smoke,
                                  detail::volumeScene(frame, packet.camera, {packet.temporal.width, packet.temporal.height}, samples,
                                                      exposed.ambient + (hasEnvironment ? fogSky * effects.environmentScale : glm::vec3(0)),
                                                      fogged, shown, packet.volumes->reduced()),
                                  packet.lamps);
            if (!volumes.reserve(context, smoke)) {
                smoke.jobs.clear();
                packet.volumes->shrink("The graphics card has no memory left for more cells");
            }
        }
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
                volumes.step(context, list, smoke, *packet.volumes, gas);
                if (opened)
                    volumes.around(context, list, smoke, gas, openSky.shares(), OpenSkyPass::EVERYWHERE);
            }
        }
        bool deformed = packet.bend.count != 0;
        if (skinning.count || deformed) {
            const TimedPass pass(list, skinning.count ? "Skinning" : "Bend");
            (void)skin.bindPose();
            // A skipped still pose keeps the resident tail and the current BLAS.
            // The views of one window frame share the pose the first of them wrote. A window that starts
            // again poses once more, because it shows no motion then. A render target that starts again
            // beside a window must not take the motion from it.
            if (skinning.count)
                deformed = (!posed || (!offscreen && packet.view.reset)) &&
                           skins.encode(context, list, slot.posing, *geometry.vertices.Get(), skin.offset(), skinning,
                                        packet.view.reset && !(offscreen && beside), offscreen != nullptr, packet.pose);
            else
                bends.encode(list, *geometry.vertices.Get(), skin.offset(), packet.bend, false);
            if (deformed)
                transition(list, *geometry.vertices.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                           D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER |
                               D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
        } else {
            deformed = slot.updateVertices(list, geometry, changes);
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
                rays->update(list, packet.instances, *slot.acceleration.Get(), deformed);
            }
        }
        const auto base = slot.upload->GetGPUVirtualAddress();
        const auto resolveBase = base + (separateResolve ? sizeof(frame) : 0);
        const auto instances = resolveBase + sizeof(frame);
        if (picking || culling)
            farthest.open(list, outputSlot);
        geometry.counting = culling ? &packet.hidden : nullptr;
        geometry.counted = &hiding;
        if (feed) {
            auto& all = *clusterFrame;
            all.views[clusters::Lists::CAMERA] = {frame.vp, glm::vec2(pixels)};
            for (std::size_t i = 0; i < packet.changes.size(); ++i)
                for (const bool movers : {false, true})
                    if (const auto view = clusters::Lists::page(i, movers); view < clusters::VIEWS)
                        all.views[view] = {packet.changes[i].matrix, glm::vec2(float(packet.shadowWords.front()))};
            picks.begin(list, outputSlot, flightIndex, *feed, packet.picked, all, pixels, samples, reverse, seen, picking ? farthest.address(outputSlot) : 0);
        }
        if (packet.diffuseOffset) {
            const TimedPass pass(list, "Bounce light");
            diffuse.encode(list, *localData.Get(), base, packet.diffuseCells, packet.diffuseWide, technique,
                           packet.diffuseReuse, packet.masks, packet.instances, deformed, packet.diffuseField);
        }
        ID3D12DescriptorHeap* heaps[] = {active.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetGraphicsRootSignature(states.mesh.Get());
        list.SetGraphicsRoot32BitConstants(DRAW, 2, std::array{0u, 0u}.data(), 1); // Draw::cutDone and points.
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
        // What the next draws take from the clusters. Without a view the lists hold ordinary draws alone.
        const auto view = [&](unsigned index, clusters::Current::Rounds rounds = clusters::Current::Rounds::both) {
            if (picking)
                standing.enter(packet.picked, index, scene.draws.size(), rounds);
            using enum clusters::Current::Rounds;
            packet.hidden.enter(index != clusters::Lists::CAMERA ? hidden::NONE : rounds == first ? hidden::FIRST : rounds == second ? hidden::SECOND : hidden::BOTH);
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
            cameraField = occlusion.ready() && frame.occlusion.x > 0 && !shadeAtPoints
                              ? occlusion.field(outputSlot)
                              : localData->GetGPUVirtualAddress();
            list.SetGraphicsRootShaderResourceView(states.occlusionField, cameraField);
        }
        if (atmosphere)
            list.SetGraphicsRootDescriptorTable(ATMOSPHERE, active.gpu(firstMaterial - 1));
        if (colour)
            list.SetGraphicsRootDescriptorTable(MAPS, active.gpu(colour->srv));
        // Glass shows a copy of the solid scene, and so do the surfaces of host shaders that look behind them.
        const bool blendedSee = detail::anySeeing(packet.transparent, scene, seeing);
        const bool sees = blendedSee || detail::anySeeing(packet.opaque, scene, seeing);
        const bool needColour = sees || (!effects.disableLobes && colour && (detail::anyTransmissive(packet.opaque, scene, route) ||
                                                                             detail::anyTransmissive(packet.transparent, scene, route)));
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
                              [&](unsigned, unsigned, unsigned side) { return Binding{pipelines[side].Get()}; }, counts, ranges);
            };
            if (!standing.any())
                return ordinary(ids);
            own.clear();
            stand.clear();
            for (const auto id : ids)
                (standing.bin(id) == clusters::NONE ? own : stand).push_back(id);
            if (culling || standing.rounds != clusters::Current::Rounds::second)
                ordinary(own);
            if (stand.empty())
                return;
            const auto triangles = picks.indexView();
            list.IASetIndexBuffer(&triangles);
            for (const auto id : stand) {
                const auto material = scene.draws[id].material;
                list.SetPipelineState(states.clustered.at(pipelines[geometry.twoSided.at(material) ? 1 : 0].Get()).Get());
                list.SetGraphicsRootDescriptorTable(MATERIAL, maps.gpu(geometry.materialOffset[material]));
                picks.draw(list, standing.bin(id), unsigned(packet.picked.parts[clusters::PICTURE].bins.size()), standing.rounds);
            }
            list.IASetIndexBuffer(&geometry.ibv);
        };
        const auto draw = [&](const auto& ids, const auto& pipelines, FrameStats::Pass* counts = nullptr) {
            drawWith(active, ids, pipelines, counts);
        };
        const bool custom = !states.hosts.empty();
        // sampleCutouts gives stock cut-outs their own program, which tests depth after it runs.
        const bool cutsFirst = states.cutDepth && !states.masked;
        // Depth of the draws that need it before their colour. A mirrored view cuts what stands behind
        // its plane, so there every draw goes first.
        // With `marks` nothing draws, and what would is marked there.
        const auto depthFirst = [&](std::span<const unsigned> visible, bool solids, bool mirror = false,
                                    std::vector<std::uint8_t>* marks = nullptr) {
            const auto mark = [&](std::span<const unsigned> ids) {
                for (const auto id : ids)
                    (*marks)[id] = 1;
            };
            detail::splitShaders(visible, scene, custom, route, [&](auto run, int shader) {
                using Choice = const TransportStates::Sides*;
                const auto emit = [&](std::span<const unsigned> part, Choice whole, Choice cut) {
                    detail::drawOpaque(part, detail::Holes(packet.instances, frame), whole, std::optional<Choice>(cut), [&](auto ids, Choice chosen) {
                        if (chosen && marks)
                            mark(ids);
                        else if (chosen)
                            draw(ids, *chosen);
                    });
                };
                const auto stock = [&](std::span<const unsigned> ids) {
                    const Choice whole = effects.jointFiltering ? nullptr : mirror ? &*states.cutDepth :
                                         solids ? &*states.solidDepth : nullptr;
                    emit(ids, whole, cutsFirst ? &*states.cutDepth : nullptr);
                };
                const auto* const host = route.host(shader) >= 0 ? &states.hosts[size_t(route.host(shader))] : nullptr;
                if (host ? !host->cutDepth : !states.paged)
                    return;
                const auto write = [&](std::span<const unsigned> ids) {
                    if (!host)
                        return stock(ids);
                    layered(list, active, ids, shader, [&](auto part) {
                        emit(part, mirror ? &*host->cutDepth : solids ? &*host->solidDepth : nullptr, &*host->cutDepth);
                    });
                };
                if (!route.lobed(shader))
                    return write(run);
                detail::splitGlass(run, scene, [&](auto ids, bool glass) {
                    if (!glass)
                        write(ids);
                    else if (marks) // It writes no depth in the reflection pass either.
                        mark(ids);
                });
            });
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
                                       list.SetGraphicsRoot32BitConstant(DRAW, chosen == &shaded && pointsDrawn, 2);
                                       draw(some, *chosen, counts);
                                   });
            };
            const int own = route.host(shader);
            const bool first = own < 0 ? states.paged.has_value() : states.hosts[size_t(own)].cutDepth.has_value();
            if (route.lobed(shader))
                detail::splitGlass(ids, scene, [&](auto part, bool glass) { emit(part, first && !glass); });
            else
                layered(list, active, ids, shader, [&](auto part) { emit(part, first); });
            list.SetGraphicsRoot32BitConstants(DRAW, 2, std::array{0u, 0u}.data(), 1);
        };
        if (shadowDepth) {
            if (!packet.changes.empty()) {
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
                const auto render = [&](const render::shadows::Update& update, std::span<const unsigned> casting, bool clear) {
                    const TimedPass pass(list, "Shadow page");
                    view(clusters::Lists::page(std::size_t(&update - packet.changes.data()), !clear), clusters::Current::Rounds::first);
                    const auto layer = dsv.cpu(2 + update.slot);
                    list.OMSetRenderTargets(0, nullptr, FALSE, &layer);
                    if (clear)
                        list.ClearDepthStencilView(layer, D3D12_CLEAR_FLAG_DEPTH, 0, 0, 0, nullptr);
                    list.SetGraphicsRootConstantBufferView(FRAME, matrices + update.slot *
                                                                                 sizeof(detail::PageFrame));
                    detail::splitShaders(casting, scene, custom, effects.disableLobes ? -1 : lobeProgram, [&](auto ids, int shader) {
                        drawWith(maps, ids, shader < 0 ? states.caster : states.hosts[size_t(shader)].caster, nullptr,
                                 update.ranges);
                    });
                };
                const auto drawPages = [&](std::span<const render::shadows::Update> some) {
                    for (const auto& update : some)
                        if (update.clears())
                            render(update, update.draws, true);
                    copyPages(list, some);
                    for (const auto& update : some)
                        if (!update.movers.empty())
                            render(update, update.movers, false);
                };
                if (!picking)
                    drawPages(packet.changes);
                else
                    for (unsigned turn = clusters::SHADOWS; turn < packet.picked.turns(); ++turn) {
                        if (packet.picked.parts[turn].active()) {
                            const TimedPass pass(list, "Pick clusters for shadows");
                            picks.pick(list, outputSlot, flightIndex, turn, instances);
                        }
                        drawPages(packet.picked.changed(turn));
                    }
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
                list.ClearDepthStencilView(z, D3D12_CLEAR_FLAG_DEPTH, zslot == 0 && reverse ? 0.f : 1.f, 0, 0,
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
            fog.disable(outputSlot);
        const bool clear = opened && effects.measurement != Measurement::illuminance && effects.finish.debug != Finish::layers;
        auto* const shade = opened ? openSky.shadow() : nullptr; // Of clouds on everything.
        bool reflectReady = false; // The reflections of this view are there to read.
        bool measured = false;     // The surfaces that draw now find the distance of the solid scene in the second table.
        const auto secondTable = [&](bool reflections) {
            return active.gpu(measured ? colour->srv + SceneColour::VIEWS : reflections && packet.mirror.moving ? reflectBase + 1 : RESERVED);
        };
        // Everything the scene programs read, after a pass with its own descriptors and signature.
        const auto rebind = [&] {
            list.SetDescriptorHeaps(1, heaps);
            list.SetGraphicsRootSignature(states.mesh.Get());
            list.SetGraphicsRoot32BitConstants(DRAW, 2, std::array{0u, 0u}.data(), 1);
            list.SetGraphicsRootConstantBufferView(FRAME, base);
            list.SetGraphicsRootShaderResourceView(INSTANCES, resolveBase + sizeof(frame));
            list.SetGraphicsRootShaderResourceView(LOCALS, localData->GetGPUVirtualAddress());
            list.SetGraphicsRootDescriptorTable(ATLAS, active.gpu(around));
            list.SetGraphicsRootDescriptorTable(SUN, active.gpu(raster->srv + NORMALS));
            if (states.occlusionField)
                list.SetGraphicsRootShaderResourceView(states.occlusionField, cameraField);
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
        if (const auto* const above = falling.ready() ? packet.weather.shelter : nullptr) {
            // The map of what keeps rain away. Its draws are those of a shadow page.
            const bool drawn = falling.shelter(context, list, outputSlot, *above, frame.temporal.z, frame.eyeTime.w, &slot, [&](List&, GpuAddress constants) {
                list.SetGraphicsRootConstantBufferView(FRAME, constants);
                leave();
                detail::splitShaders(above->draws, scene, custom, effects.disableLobes ? -1 : lobeProgram, [&](auto ids, int shader) {
                    drawWith(active, ids, shader < 0 ? states.caster : states.hosts[size_t(shader)].caster, nullptr, above->ranges);
                });
            });
            if (drawn)
                rebind();
        }
        if (states.fogVolume) {
            const glm::uvec2 size{packet.temporal.width, packet.temporal.height};
            const auto airs = detail::airTable(fogged ? fog.froxelBytes(size) : 0,
                                               {clear ? detail::airFarBytes : 0, shade ? detail::cloudShadowBytes : 0,
                                                falling.ready() && packet.weather.shelter ? detail::shelterBytes : 0, wetted ? detail::groundBytes : 0,
                                                misty ? sizeof(detail::WeatherMediumFrame) : 0});
            air.begin(context, list, airs, fogged, &slot);
            if (shade)
                list.CopyBufferRegion(&air.buffer(), 8ull * airs.at[std::size_t(detail::AirPart::clouds)], shade, 0, detail::cloudShadowBytes);
            if (wetted || misty || (falling.ready() && packet.weather.shelter)) {
                auto work = weather;
                work.medium.air.more.w = fogged ? effects.fog.distance : 0.f;
                work.medium.ambient += glm::vec4(exposed.ambient + (hasEnvironment ? fogSky * effects.environmentScale : glm::vec3(0)), 0);
                falling.share(context, list, outputSlot, air, airs, work, opened ? &openSky.shares() : nullptr, OpenSkyPass::EVERYWHERE, &slot);
            }
            air.open(list);
            if (fogged) {
                const TimedPass pass(list, "Fog");
                fogVolume(list, packet, effects, exposed, frame, active, base, outputSlot, size, offscreen, airs.bits);
            }
            if (clear)
                openSky.farAir(context, list, air.buffer(), airs, &slot);
            air.close(list);
            list.SetGraphicsRootShaderResourceView(states.fogVolume, air.address());
        }
        if (smoke.any()) {
            const TimedPass pass(list, "Light on smoke");
            volumes.shine(context, list, smoke, gas);
            rebind();
        }
        if (clear) // The far air brought its own heap.
            rebind();
        const bool pictured = (opened || (sky.ready() && !packet.camera.orthographic())) &&
                              effects.measurement != Measurement::illuminance && !effects.finish.inspectsSurface();
        // `constants`: those of the view that the targets belong to.
        const auto drawSky = [&](D3D12_GPU_VIRTUAL_ADDRESS constants, bool mirrored) {
            if (opened) {
                openSky.draw(context, list, constants, samples, reverse, mirrored);
                rebind();
            } else {
                sky.draw(list, active, MATERIAL, DRAW, reverse);
            }
        };
#ifdef ENGINE_STUDIO_BENCHMARK
        timer.mark(list, StudioTimestamps::SCENE_START);
#endif
        viewport(list, packet.temporal.width, packet.temporal.height);
        const bool inspect = effects.finish.debug == Finish::layers;
        const auto opaqueDraws = thin.partition(packet.opaque, inspect, scene);
        const std::span<const render::Draw> triangleDraws = packet.ranges.empty() ? scene.draws : packet.ranges;
        bool depthDrawn = false; // Its depth is there already, from the clusters or the reflection pass.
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
        if (picking || culling) {
            // What stood in front a frame ago goes first. Behind its depth the graphics card looks again
            // for what it held back, so nothing that shows is missing.
            const auto z = offscreen ? offscreen->dsv.cpu(0) : dsv.cpu(raster->dsv);
            if (picking) {
                const TimedPass pass(list, "Pick clusters");
                picks.pick(list, outputSlot, flightIndex, clusters::PICTURE, instances);
            }
            TimedPass nearest(list, "Depth");
            list.OMSetRenderTargets(0, nullptr, FALSE, &z);
            list.ClearDepthStencilView(z, D3D12_CLEAR_FLAG_DEPTH, reverse ? 0.f : 1.f, 0, 0, nullptr);
            view(clusters::Lists::CAMERA, clusters::Current::Rounds::first);
            depthFirst(opaqueDraws, true);
            nearest.end();
            {
                const TimedPass pass(list, "Depth pyramid");
                farthest.cover(context, list, outputSlot, flightIndex,
                               offscreen ? *offscreen->images[TargetView::DEPTH].Get() : *raster->window.depth.Get(), samples);
            }
            if (picking) {
                const TimedPass pass(list, "Pick clusters again");
                picks.pickAgain(list, outputSlot, flightIndex, instances);
            }
            if (culling) {
                const TimedPass pass(list, "Look for hidden objects");
                hiding.look(list);
            }
            restore(false);
            view(clusters::Lists::CAMERA, clusters::Current::Rounds::second);
            if (picking || packet.hidden.looks()) {
                const TimedPass pass(list, "Depth");
                depthFirst(opaqueDraws, true);
            }
            view(clusters::Lists::CAMERA);
            depthDrawn = true;
        }
        if (reflecting) {
            const auto& source = reflect.source(outputSlot);
            auto cfg = detail::reflectionConstants(source, source.usable(packet.effectCut, {viewWidth, viewHeight}),
                                                   effects.reflections, effects.screenReflections,
                                                   reflect.frame(outputSlot, packet.effectCut),
                                                   {packet.temporal.width, packet.temporal.height,
                                                    viewWidth, viewHeight});
            cfg.march.w = float(ReflectionPass::levels(viewWidth, viewHeight));
            if (wetted)
                detail::reflectWet(cfg);
            cfg.currentEye = {packet.camera.eye, packet.camera.orthographic() ? 1.f : 0.f};
            cfg.currentForward = {packet.camera.forward, accumulate ? 1.f : 0.f};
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
                mirrored = detail::mirrorConstants(frame, packet.mirror, source, packet.effectCut);
            }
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
            start(HDR, 0, glm::vec4(0), depthDrawn);
            if (packet.captureFront()) {
                // Surfaces that cannot reflect write their depth alone. The others run a program. Where their
                // triangles are large, their depth goes first too, so that only the pixels in front run it.
                receivers.ahead.assign(scene.draws.size(), 0);
                depthFirst(packet.opaque, true, false, &receivers.ahead);
                receivers.split(packet.opaque, packet.receivers);
                if (!depthDrawn)
                    depthFirst(receivers.depth, true);
                capture(receivers.whole);
                const bool twice = detail::depthPays(receivers.behind, triangleDraws, packet.temporal.width,
                                                     packet.temporal.height, detail::SURFACE_PAYS);
                if (twice && !depthDrawn)
                    depthFirst(receivers.behind, true);
                capture(receivers.behind, false, twice || depthDrawn);
                capture(packet.panes);
                // The camera pass starts with the same depth, unless a blended surface or a thin one adds to
                // it. Light points stand for surfaces that have a depth program alone.
                depthDrawn = states.paged && !inspect && !effects.jointFiltering && packet.panes.empty() &&
                             opaqueDraws.size() == packet.opaque.size() && (!points || receivers.whole.empty()) &&
                             !detail::anySeeing(packet.opaque, scene, seeing);
            }
            finish(HDR);
            surfaces.end();
            TimedPass follow(list, "Trace reflections");
            auto& output = offscreen ? offscreen->reflection : windowReflection.result;
            auto& prefiltered = offscreen ? offscreen->pyramid : windowReflection.pyramid;
            auto& bounds = offscreen ? offscreen->depthRange : windowReflection.range;
            reflect.computeTrace(list, outputSlot, 1 - historyWrite, address,
                                 *surface(*raster, HDR, offscreen).Get(), *surface(*raster, MOTION, offscreen).Get(),
                                 *surface(*raster, HISTORY0 + 1 - historyWrite, offscreen).Get(), *output.Get(),
                                 *prefiltered.Get(), *bounds.Get(), targetMirror, cfg);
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
        start(HDR, 0, glm::vec4(0), depthDrawn);
        // Lamps, the built-in point light and bodies that shade a frame take registers from every pixel.
        const bool sunOnly = packet.shadeOffset == 0 && !detail::localPages(packet.shadowWords);
        const auto* const stock = !states.paged ? nullptr : sunOnly && states.bare ? &*states.bare : &*states.paged;
        const auto& solid = inspect ? states.layers.value() : stock ? stock->opaque : states.opaque;
        const bool early = stock || std::ranges::any_of(states.hosts, [](const auto& host) { return host.cutDepth.has_value(); });
        const bool whole = depthDrawn || points || contact || tracing || picking || culling ||
                           (early && !inspect && !effects.jointFiltering &&
                            detail::depthPays(opaqueDraws, triangleDraws, packet.temporal.width, packet.temporal.height));
        const bool cutFirst = stock && cutsFirst && !inspect;
        const std::optional<TransportStates::Sides> holes =
            cutFirst ? std::optional(stock->shaded) : std::nullopt;
        const auto& cutouts = inspect ? states.maskedLayers : cutFirst ? holes : states.masked;
        if (early && !inspect && !depthDrawn) {
            const TimedPass pass(list, "Depth");
            depthFirst(opaqueDraws, whole);
        }
        auto& depth = offscreen ? *offscreen->images[TargetView::DEPTH].Get() : *raster->window.depth.Get();
#ifdef ENGINE_STUDIO_BENCHMARK
        if (contact || traced.any())
            timer.mark(list, StudioTimestamps::SHADE_START);
#endif
        if (contact) {
            const TimedPass pass(list, "Contact shadows");
            contacts.record(context, list, outputSlot, flightIndex, samples, depth, *localData.Get(), contactPlan);
        }
        if (traced.any()) {
            const TimedPass pass(list, "Trees for shadow rays");
            rayShadows.scene.update(list, geometry, tracing);
        }
        if (tracing) {
            const TimedPass pass(list, "Shadow rays");
            rayShadows.record(context, list, outputSlot, flightIndex, samples, depth, *localData.Get(), geometry, active, rayPlan);
        }
#ifdef ENGINE_STUDIO_BENCHMARK
        if (contact || traced.any())
            timer.mark(list, StudioTimestamps::SHADE_END);
#endif
        if (points) {
            const TimedPass pass(list, "Light points");
            lightPoints.record(context, list, outputSlot, flightIndex, samples, depth,
                               *localData.Get(),
                               detail::pointFrame(frame.vp, glm::vec3(frame.eyeTime), packet.temporal.width,
                                                  packet.temporal.height, reverse, atPoints.probes ? diffuseBegin / 4 : 0,
                                                  unsigned(pointsBegin / 4), occlude, packet.shadeOffset),
                               {.probes = atPoints.probes, .occlusion = shadeAtPoints});
        }
        if (points || contact || tracing)
            restore(reflecting);
        pointsDrawn = atPoints.probes;
        lastPoints = atPoints;
        lastPointBytes = points ? detail::pointLayout(packet.temporal.width, packet.temporal.height).bytes() : 0;
        auto* const opaqueStats = stats ? &stats->opaque : nullptr;
        auto* const transparentStats = stats ? &stats->transparent : nullptr;
        TimedPass solids(list, "Opaque");
        detail::splitShaders(opaqueDraws, scene, custom, route, [&](auto run, int shader) {
            if (detail::seesBehind(seeing, route.host(shader))) { // What is glass too goes with the glass.
                detail::holdLobes(run, scene, route.lobed(shader) ? &held : nullptr, nullptr,
                                  [&](auto ids) { heldSeeing.insert(heldSeeing.end(), ids.begin(), ids.end()); });
                return;
            }
            if (shader >= 0) {
                const auto& host = states.hosts[size_t(shader)];
                const auto& chosen = host.colour(reflecting, inspect, false);
                const bool lobed = route.lobed(shader);
                auto* const skin = blurs && route.host(shader) < 0 ? &heldSkin : nullptr;
                if (lobed && !inspect)
                    detail::holdLobes(run, scene, needColour ? &held : nullptr, skin, [&](auto ids) {
                        hostDraws(ids, shader, chosen, host.behindDepth(reflecting), whole, opaqueStats);
                    });
                else if (lobed && (needColour || blurs))
                    detail::holdLobes(run, scene, needColour ? &held : nullptr, skin,
                                      [&](auto ids) { draw(ids, chosen, opaqueStats); });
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
                                   list.SetGraphicsRoot32BitConstant(DRAW, front, 2);
                                   draw(ids, statesForPart, opaqueStats);
                               },
                               effects.jointFiltering ? &states.integrated.value() : nullptr,
                               whole && stock ? &stock->shaded : nullptr);
        });
        // Thin and blended surfaces wrote no depth first, so no points stand for them.
        list.SetGraphicsRoot32BitConstants(DRAW, 2, std::array{0u, 0u}.data(), 1);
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
        if (!thin.features.empty() && packet.temporal.scale == TemporalScale::off) {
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
            scatter.record(list, outputSlot, UINT(offscreen ? offscreen->cursor : cursor), rtv(HDR),
                           *surface(*raster, MOTION, offscreen).Get(), rtv(MOTION), z, packet.scatter, frame.vp,
                           {packet.temporal.width, packet.temporal.height}, active, FRAME, MATERIAL,
                           [&] {
                               // With light points every one of these has written its depth first.
                               list.SetGraphicsRoot32BitConstant(DRAW, pointsDrawn, 2);
                               draw(heldSkin, *states.scattering, opaqueStats);
                               list.SetGraphicsRoot32BitConstant(DRAW, 0, 2);
                           });
            heldSkin.clear();
            const auto first = rtv(HDR);
            list.OMSetRenderTargets(2, &first, TRUE, &z);
            list.SetGraphicsRootConstantBufferView(FRAME, base);
        }
        if (opened && pictured && openSky.marched()) { // Glass, blended surfaces and smoke come after it, in front of all clouds.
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
            volumes.draw(list, smoke, begin, end, gas, behind);
            rebind();
            const auto first = rtv(HDR);
            const auto z = offscreen ? offscreen->dsv.cpu(0) : dsv.cpu(raster->dsv);
            list.OMSetRenderTargets(2, &first, TRUE, &z);
            viewport(list, packet.temporal.width, packet.temporal.height);
        };
        std::size_t gasDrawn = 0;
        if (smoke.any()) {
            behind = {surface(*raster, HDR, offscreen).Get(),
                      offscreen ? offscreen->images[TargetView::DEPTH].Get() : raster->window.depth.Get(), rtv(HDR),
                      air.lit() ? air.address() : 0, {packet.temporal.width, packet.temporal.height}};
            volumes.open(context, smoke, gas, behind);
            if (needColour && (!held.empty() || sees)) {
                // Fire behind glass must be in the picture that the glass bends.
                float nearest = std::numeric_limits<float>::max();
                const auto reach = [&](unsigned id) {
                    nearest = std::min(nearest, detail::drawDistance(scene, packet.instances, packet.camera, id));
                };
                std::ranges::for_each(held, reach);
                std::ranges::for_each(heldSeeing, reach);
                for (const auto id : packet.transparent)
                    if (detail::anySeeing(std::span(&id, 1), scene, seeing))
                        reach(id);
                while (gasDrawn < smoke.jobs.size() && smoke.jobs[gasDrawn].distance > nearest)
                    ++gasDrawn;
                if (gasDrawn)
                    drawGas(0, gasDrawn);
            }
        }
        if (needColour) {
            // Transmissive surfaces see the opaque scene. Then blended surfaces draw over them.
            const TimedPass pass(list, "Transmissive");
            const auto copyScene = [&] {
                const bool travels = reflecting && lobeProgram >= 0;
                colour->record(list, *surface(*raster, HDR, offscreen).Get(), *surface(*raster, MOTION, offscreen).Get(),
                               active.gpu(raster->srv + HDR), samples, viewWidth, viewHeight, active, rtvs, MATERIAL, DRAW,
                               travels ? surface(*raster, HISTORY0 + historyWrite, offscreen).Get() : nullptr,
                               rtv(HISTORY0 + historyWrite));
                if (sees)
                    colour->measure(list, depth, active.gpu(colour->depthSlot(raster == &primary ? 0 : 1)), samples, viewWidth,
                                    viewHeight, rtvs, MATERIAL);
                const auto first = rtv(HDR);
                const auto z = offscreen ? offscreen->dsv.cpu(0) : dsv.cpu(raster->dsv);
                list.OMSetRenderTargets(2, &first, TRUE, &z);
                viewport(list, packet.temporal.width, packet.temporal.height);
            };
            copyScene();
            const auto measure = [&](bool on) {
                measured = on;
                list.SetGraphicsRootDescriptorTable(states.reflectTable + 1, secondTable(reflecting));
            };
            if (!heldSeeing.empty()) {
                measure(true);
                detail::splitShaders(heldSeeing, scene, custom, route, [&](auto run, int shader) {
                    layered(list, active, run, shader, [&](auto part) {
                        draw(part, states.hosts[size_t(shader)].colour(reflecting, inspect, false), opaqueStats);
                    });
                });
                measure(false);
                heldSeeing.clear();
                // Glass and blended surfaces that look behind them see these too, in a second copy.
                if (!held.empty() || blendedSee || (!effects.disableLobes && detail::anyTransmissive(packet.transparent, scene, route)))
                    copyScene();
            }
            if (!held.empty()) {
                // Held glass traces the opaque copy. The resolve writes this
                // feedback image later, and reads only the opposite slot.
                if (reflecting)
                    list.SetGraphicsRootDescriptorTable(
                        states.reflectTable, active.gpu(raster->srv + POST_INPUTS + 3 * (1 - historyWrite) + 2));
                detail::splitShaders(held, scene, custom, route, [&](auto run, int shader) {
                    const auto& host = states.hosts[size_t(shader)];
                    if (const bool own = detail::seesBehind(seeing, route.host(shader)); own != measured)
                        measure(own);
                    draw(run, inspect ? host.layers.value() : host.opaque, opaqueStats);
                });
                if (reflecting)
                    list.SetGraphicsRootDescriptorTable(states.reflectTable, active.gpu(reflectBase));
                held.clear();
            }
            if (blendedSee != measured)
                measure(blendedSee);
        }
        const auto blendedDraws = [&](std::span<const unsigned> ids) {
            detail::splitShaders(ids, scene, custom, route, [&](auto run, int shader) {
                if (shader >= 0) {
                    const auto& host = states.hosts[size_t(shader)];
                    layered(list, active, run, shader, [&](auto part) {
                        draw(part, host.colour(reflecting, inspect, true), transparentStats);
                    });
                } else {
                    draw(run, inspect ? solid : states.blended, transparentStats);
                }
            });
        };
        const auto blendedSurfaces = [&](std::span<const unsigned> some) {
            if (some.empty())
                return;
            const TimedPass pass(list, "Transparent");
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
        if (smoke.any())
            detail::interleave(packet.transparent, smoke, gasDrawn,
                               [&](unsigned id) { return detail::drawDistance(scene, packet.instances, packet.camera, id); },
                               blendedSurfaces, drawGas);
        else
            blendedSurfaces(packet.transparent);
        if (states.alternate)
            draw(packet.transparent, *states.alternate, stats ? &stats->transparent : nullptr);
        if (measured) {
            measured = false;
            list.SetGraphicsRootDescriptorTable(states.reflectTable + 1, secondTable(reflecting));
        }
        finish(HDR);
        if (packet.mirror.moving) {
            auto& targetMirror = offscreen ? offscreen->mirror : windowReflection.mirror;
            transition(list, *targetMirror.motion.Get(), READ, DRAWING);
        }
        if (!shadeAtPoints && occlusion.ready() && occlusion.running()) {
            auto lens = detail::occlusionFrame(frame.vp, glm::vec3(frame.eyeTime), glm::vec2(frame.jitter.z, frame.jitter.w),
                                               packet.temporal.width, packet.temporal.height, occlude,
                                               occlusion.history(), occlusion.history(), unsigned(frame.temporal.y), reverse);
            if (occlude.quality == OcclusionQuality::traced) {
                lens.control.y = packet.lampMoved ? 5.f : 15.f; // The longest memory, as a stored count.
                lens.control.z = float(occlusion.frame());
                lens.depth.w = -frame.bounce.w; // The grid, as the camera pass finds it.
                if (raysAtPoints)
                    lens.eye.w = float(pointsBegin / 4);
            }
            const TimedPass pass(list, "Ambient occlusion");
            occlusion.record(context, list, outputSlot, UINT(offscreen ? offscreen->cursor : cursor), depth,
                             *surface(*raster, MOTION, offscreen).Get(),
                             lens, occlude, localData.Get());
            list.SetDescriptorHeaps(1, heaps);
        }
#ifdef ENGINE_STUDIO_BENCHMARK
        timer.mark(list, StudioTimestamps::RESOLVE_START);
#endif
        if (packet.temporal.scale != TemporalScale::off)
            viewport(list, viewWidth, viewHeight);
        unsigned fieldResult = 0;
        if (field) {
            const TimedPass pass(list, "Field");
            fieldResult = field->encode(list, cursor, packet.field, plan);
        }
        // Offscreen views never touch the swap chain. presentTargets acquires it once per frame.
        const UINT index = offscreen ? 0 : display.acquire();
        auto& target = offscreen ? *offscreen->images[TargetView::COLOR].Get() : display.surface(index);
        const auto idle = offscreen ? READ : PRESENTING;
        auto& feedback = *surface(*raster, HISTORY0 + historyWrite, offscreen).Get();
        transition(list, target, idle, DRAWING);
        transition(list, feedback, READ, DRAWING);
        const auto shown = offscreen ? offscreen->rtvs.cpu(TargetView::COLOR) : rtvs.cpu(index);
        if (linear)
            transition(list, mapping.image(outputSlot), READ, DRAWING);
        TimedPass resolving(list, "Temporal resolve");
        const D3D12_CPU_DESCRIPTOR_HANDLE resolved[]{linear ? linearTarget : shown, rtv(HISTORY0 + historyWrite)};
        list.OMSetRenderTargets(2, resolved, FALSE, nullptr);
        list.SetGraphicsRootSignature(linear ? states.screenLinear.Get() : states.screen.Get());
        list.SetPipelineState(linear ? states.resolveLinear.Get() : states.resolve.Get());
        list.SetGraphicsRootConstantBufferView(0, resolveBase);
        list.SetGraphicsRootDescriptorTable(1, active.gpu(raster->srv + POST_INPUTS + 3 * historyWrite));
        if (field)
            field->bind(list, fieldResult);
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
            field->snapshot(list, fieldResult, plan);
        transition(list, feedback, DRAWING, READ);
        // Scene geometry again after the resolve, which has a root signature of its own.
        const auto bindMesh = [&] {
            list.SetGraphicsRootSignature(states.mesh.Get());
            list.SetGraphicsRoot32BitConstants(DRAW, 2, std::array{0u, 0u}.data(), 1); // Draw::cutDone and points.
            list.SetGraphicsRootConstantBufferView(FRAME, base);
            list.SetGraphicsRootShaderResourceView(INSTANCES, resolveBase + sizeof(frame));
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
        if (!thin.features.empty() && packet.temporal.scale != TemporalScale::off) {
            // The camera sources are dead. Reuse the full allocation for
            // the unjittered foreground and its independent depth/motion.
            const TimedPass pass(list, "Thin foreground");
            bindMesh();
            start(HDR, 0, glm::vec4(0));
            list.IASetVertexBuffers(1, 1, &widthView);
            splitDraw(thin.features, *states.thin, thin.foreground);
            finish(HDR);
            list.OMSetRenderTargets(1, resolved, FALSE, nullptr);
            list.SetGraphicsRootSignature(linear ? states.screenLinear.Get() : states.screen.Get());
            list.SetPipelineState(linear ? states.compositeLinear.Get() : states.composite.Get());
            list.SetGraphicsRootConstantBufferView(0, resolveBase);
            list.SetGraphicsRootDescriptorTable(1, active.gpu(raster->srv + POST_INPUTS + 3 * (1 - historyWrite)));
            list.DrawInstanced(3, 1, 0, 0);
        }
        if (raining) {
            auto rain = packet.weather.drops;
            const float gain = frame.reserved[1].x;
            rain.frame.ambient = {exposed.ambient * gain, gain * (opened ? frame.reserved[0].w : effects.environmentScale)};
            for (unsigned i = 0; hasEnvironment && i < 4; ++i)
                rain.frame.around[i] = {skyAround[i], 0};
            WeatherPass::Lights in{.frame = base, .pageTable = localData->GetGPUVirtualAddress() + render::lights::MAX_BYTES, .air = air.address(),
                                   .lights = localData.Get(), .normals = surface(*raster, NORMALS, offscreen).Get()};
            if (shadowDepth) {
                in.pageAtlas = shadowDepth.Get();
                in.pages = shadowDepth->GetDesc().DepthOrArraySize;
            }
            if (opened)
                in.around = &openSky.shares();
            falling.drops(context, list, rain, in, feedback, linearTarget, &slot);
        }
        if (defocused) {
            const TimedPass pass(list, "Focus blur");
            focus.record(list, outputSlot, historyWrite,
                         detail::focusFrame(viewWidth, viewHeight, effects.finish.focusDistance, effects.finish.defocus,
                                            effects.finish.maxBlurPixels),
                         linearTarget);
        }
        if (linear)
            mapping.record(list, finalPass, shown, !offscreen && hdrActive, track.generation(outputSlot));
        if (packet.outline.active()) {
            const TimedPass pass(list, "Outlines");
            list.SetDescriptorHeaps(1, heaps);
            bindMesh();
            list.SetGraphicsRootConstantBufferView(
                FRAME, outlines.begin(list, outputSlot, flightIndex, packet.outline, frame.temporal.z, frame.eyeTime.w));
            leave(); // A shape shows through what hides its object.
            for (const auto& run : packet.outline.runs) {
                list.OMSetStencilRef(run.outline);
                // Lobes change nothing in a shape, so their draws keep the stock program.
                detail::splitShaders(std::span(packet.outline.draws).subspan(run.first, run.count), scene, custom,
                                     [&](auto ids, int shader) { draw(ids, outlines.program(shader)); });
            }
            outlines.finish(context, list, outputSlot, flightIndex, packet.outline, feedback, shown,
                            offscreen ? 0.f : hdrScale());
        }
        if (packet.debug.active()) {
            const TimedPass pass(list, "Debug shapes");
            debugShapes.draw(context, list, outputSlot, flightIndex, packet.debug, feedback, shown, offscreen ? 0.f : hdrScale());
        }
        if (!offscreen && overlay && !overlay->quads.empty()) {
            // After display mapping, before presentation. Slot::begin retired this ring.
            const TimedPass pass(list, "HUD");
            auto& ring = overlay->rings[cursor];
            ring.reset();
            if (hdrActive)
                overlay->pass.enableHdr(context);
            overlay->pass.draw(context, list, ring, rtvs.cpu(index), width, height, overlay->quads,
                               overlay->sheet, hdrScale());
        }
        if (!offscreen && effects.lastPass) {
            const TimedPass pass(list, "Last pass");
            const auto output = rtvs.cpu(index);
            viewport(list, width, height);
            list.OMSetRenderTargets(1, &output, FALSE, nullptr);
            effects.lastPass->draw({.width = width, .height = height, .format = std::uint32_t(hdrActive ? HDR_FORMAT : OUTPUT_FORMAT), .hdr = hdrActive,
                                    .white = hdrActive ? hdrScale() : 1.f, .device = context.gpu.Get(), .queue = context.queue.Get(), .list = &list});
        }
        transition(list, target, DRAWING, idle);
#ifdef ENGINE_STUDIO_BENCHMARK
        timer.mark(list, StudioTimestamps::FRAME_END);
#endif
        timed.close(list);
        try {
            if (culling)
                hiding.close(packet.hidden);
            if (transfer) {
                slot.serial = context.submit(*transfer);
            }
            slot.serial = context.submit(list);
            timed.sent(slot.serial);
            pictures.submitted();
            if (feed)
                picks.committed(outputSlot, flightIndex, *feed);
            if (field)
                field->submitted(fieldResult, plan, slot.serial);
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
            fieldFailure = bool(field);
            if (linear)
                mapping.abandon();
            throw;
        }
        if (reflect.ready() && profile.screenReflections) {
            // The next trace prefilters this history only if it can use it.
            const bool shaded = effects.measurement != Measurement::illuminance && !effects.finish.inspectsSurface();
            reflect.source(outputSlot).store(packet.camera, frame.reserved[1].x, {viewWidth, viewHeight},
                                             !shaded || !reflecting, packet.mirror);
        }
        skin.committed();
        skins.committed();
        posed = offscreen != nullptr;
        beside = beside || !offscreen;
        if (offscreen) {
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
    : impl_(std::make_unique<Impl>(scene, config, detail::prepareQuality(quality))), renderer(scene), width(config.width),
      height(config.height), bendSize(quality.computeBend ? impl_->skin.bindPose().size() : 0),
      photometric(quality.photometric) {
    outputPass = quality.outputPass;
    outlineSamples = quality.outlineSamples;
    patchesReserved = quality.indirectSurfaces;
    screenReflections = quality.screenReflections;
    bloomPyramid = quality.bloomPyramid;
    focusReserved = quality.focusBlur;
    initShadows(scene, quality);
    geometryAsked = quality.virtualGeometry != 0;
    geometryReason = impl_->clusterReason;
    cullingAsked = impl_->hiding.ready();
    if (!cullingAsked)
        cullingReason = impl_->cullingReason;
    if (impl_->clusterStore) {
        clusterStore = &*impl_->clusterStore;
    }
    if (quality.diffuseGrid && quality.environment)
        distantLight = detail::environmentLobes(*quality.environment);
    solidWidths = impl_->thin.solidFallback;
    radialWidths = impl_->thin.radialCoverage;
    stripWidths = std::ranges::find(impl_->thin.enabled, 1) != impl_->thin.enabled.end();
    renderer.output().motion.configure(impl_->moving, scene.draws.size());
    lobedHosts = impl_->lobedHosts;
    if (tracing())
        renderer.output().masks.resize(scene.draws.size());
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
std::optional<std::uint64_t> Pipeline::localMemoryHeadroom() const noexcept {
    return impl_->localHeadroom();
}
unsigned Pipeline::compiling() const noexcept {
    return 0; // Pipelines are compiled before the constructor returns.
}
bool Pipeline::raysReady() const { return impl_->rayShadows.created() && !impl_->rayShadows.scene.resting(); }
bool Pipeline::tracing() const {
    return bool(impl_->rays);
}
void Pipeline::switchRaster() {
    // The queue keeps its order and both profiles stay alive until drain.
    // No fence, descriptor edits, shader creation or allocation on selection.
    auto& p = *impl_;
    p.raster = p.raster == &p.primary ? p.alternate.get() : &p.primary;
    p.write = 0;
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
    if (my.pickPause)
        --my.pickPause;
    if (!my.pickPause && !((early || my.farthest.reserve(my.context, slot, pixels)) && my.picks.reserve(my.context, *my.clusterStore, pixels, detail, objects, early)))
        my.pickPause = Impl::PAUSE;
    return my.pickPause ? "The graphics card has too little free memory for clusters" : nullptr;
}
bool Pipeline::geometryBegun() const { return impl_->picks.begun(); }
const clusters::Room& Pipeline::geometryRoom() const { return impl_->picks.lists(); }
unsigned Pipeline::geometryHolds(std::size_t objects) { return impl_->picks.holds(impl_->context, objects, Impl::PAUSE); }
std::uint64_t Pipeline::geometryBytes() const { return impl_->picks.bytes() + impl_->farthest.bytes(); }
const char* Pipeline::cullingWaits() {
    return impl_->hidePause && --impl_->hidePause ? "The graphics card has too little free memory for occlusion culling" : nullptr;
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
    detail::checkHud(hud.quads(), pass.modes(), declared, pass.formats(), impl.geometry.sourceFormats());
    impl.overlay->quads.assign(hud.quads().begin(), hud.quads().end());
    impl.overlay->sheet = hud.glyphSheet();
}
void Pipeline::configureTargets(std::span<const RenderTarget> list) {
    impl_->configureTargets(list);
}
void Pipeline::configureViews(const ViewProfile& profile) {
    impl_->configureViews(profile);
}
void Pipeline::resizePages(unsigned side) {
    impl_->resizePages(side);
}
bool Pipeline::prepareDetail(unsigned target) {
    if (target == UINT32_MAX)
        return impl_->temporal.bytes != 0;
    const auto& configured = impl_->views;
    return configured && target < configured->targets.size() && configured->targets[target].temporal.bytes != 0;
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
    return configured && index < configured->targets.size()
               ? configured->targets[index].imageBytes + impl_->scatter.bytes(1 + index) : 0;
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
bool Pipeline::submit(const Packet& packet, const Lighting& light, const Effects& effects,
                      FrameStats::Totals* stats) {
    if (!impl_->record(packet, light, effects, stats, customResolve || fieldProgram.enabled()))
        return false;
    activeDiffuse = packet.diffuseOffset ? impl_->diffuse.active() : DiffuseTechnique::off;
    activePoints = impl_->lastPoints;
    activeContact = impl_->lastContact;
    activeRays = impl_->lastRays;
    activeContactLamps = impl_->lastContactLamps;
    activeScatter = impl_->lastScatter;
    activeLayer = PictureLayer(effects.finish.debug);
    if (!impl_->smoke.jobs.empty())
        volumeLayer = impl_->smoke.layerScale;
    volumeStorage = impl_->volumes.ready() ? impl_->volumes.bytes() : 0;
    activeSky.bytes = impl_->openSky.memory();
    activeWeather.bytes = impl_->falling.memory();
    activeSky.lightAge = float(impl_->openSky.age());
    activeSky.cloudsComing = activeSky.asked != render::SkyTier::off && impl_->openSky.waits();
    if (const auto why = impl_->openSky.fault(); activeSky.cloudsComing && !why.empty())
        activeSky.cloudsComing = false, activeSky.reason = "Clouds cannot run here. " + why;
    activeDiffuseBytes = impl_->diffuse.bytes() + impl_->lastPointBytes;
    return true;
}
bool Pipeline::pollField(uint64_t tag, std::span<glm::vec4> destination) {
    if (!impl_->field)
        throw std::invalid_argument("Enable a field program before polling a field copy");
    return impl_->field->poll(impl_->context, tag, destination);
}
void Pipeline::capture(const std::filesystem::path& path) const {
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
