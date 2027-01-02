#include "scene-programs.hpp"
#include "../transport.hpp"
#include "geometry.hpp"
#include <stdexcept>
#include <unordered_map>

namespace raysynapse::gpu::d3d12 {
namespace pr = passes::programs;
using pr::Look;
namespace {
// Vertex streams of a program: the scene, thin widths in slot 1, baked light in slot 2, the object index in slot 3,
// because SV_InstanceID does not include the first instance of a draw. Sky and lamps use their own views in slots 4 and 5.
std::vector<D3D12_INPUT_ELEMENT_DESC> streams(const D3D12_INPUT_LAYOUT_DESC& scene, bool widths, bool bakedLight) {
    std::vector<D3D12_INPUT_ELEMENT_DESC> out(scene.pInputElementDescs, scene.pInputElementDescs + scene.NumElements);
    const auto add = [&](UINT id, DXGI_FORMAT format, UINT slot, UINT offset) {
        out.push_back({"TEXCOORD", id, format, slot, offset, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
    };
    out.push_back({"TEXCOORD", 6, DXGI_FORMAT_R32_UINT, Geometry::NUMBERS, 0, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1});
    if (widths)
        for (UINT axis = 0; axis < 2; ++axis)
            add(1 + axis, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, axis * 16);
    if (bakedLight) {
        add(3, DXGI_FORMAT_R32_UINT, 2, offsetof(render::BakedLight, bounce));
        add(4, DXGI_FORMAT_R8G8B8A8_UNORM, Geometry::LAMPS, 0);
        add(5, DXGI_FORMAT_R32_FLOAT, Geometry::SKY, 0);
    }
    return out;
}
// `to` replaces what is there, as graphics() leaves it.
void blend(D3D12_RENDER_TARGET_BLEND_DESC& to, const pr::Target& target) {
    constexpr UINT8 red = D3D12_COLOR_WRITE_ENABLE_RED, green = D3D12_COLOR_WRITE_ENABLE_GREEN;
    constexpr std::array<UINT8, 4> channels{0, red, red | green, D3D12_COLOR_WRITE_ENABLE_ALL};
    to.RenderTargetWriteMask = channels[size_t(target.writes)];
    to.BlendEnable = target.blend != pr::Blend::off;
    switch (target.blend) {
    case pr::Blend::off:
        break;
    case pr::Blend::over:
        to.SrcBlend = D3D12_BLEND_SRC_ALPHA;
        to.DestBlend = to.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
        break;
    case pr::Blend::bands:
        to.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
        break;
    case pr::Blend::forget:
        to.SrcBlend = to.SrcBlendAlpha = D3D12_BLEND_ZERO;
        to.DestBlendAlpha = D3D12_BLEND_ONE;
        break;
    case pr::Blend::count:
        to.DestBlend = D3D12_BLEND_ONE;
        break;
    case pr::Blend::most:
        to.DestBlend = to.DestBlendAlpha = D3D12_BLEND_ONE;
        to.BlendOp = to.BlendOpAlpha = D3D12_BLEND_OP_MAX;
        break;
    }
}
D3D12_COMPARISON_FUNC compare(const pr::State& state) {
    switch (state.test) {
    case pr::Test::always:
        return D3D12_COMPARISON_FUNC_ALWAYS;
    case pr::Test::same:
        return D3D12_COMPARISON_FUNC_EQUAL;
    default:
        return state.reversed ? D3D12_COMPARISON_FUNC_GREATER_EQUAL : D3D12_COMPARISON_FUNC_LESS_EQUAL;
    }
}
// `inputs` holds the streams that the description points to.
D3D12_GRAPHICS_PIPELINE_STATE_DESC describe(ID3D12RootSignature& mesh, const pr::Program& program, const Shader& vertex, const Shader* pixel,
                                            bool both, std::vector<D3D12_INPUT_ELEMENT_DESC>& inputs) {
    const auto& state = program.state;
    auto desc = graphics(&mesh, vertex, pixel ? pixel->code() : D3D12_SHADER_BYTECODE{}, both);
    if (program.version.corners != pr::Corners::list) {
        desc.InputLayout = {};
    } else {
        inputs = streams(desc.InputLayout, state.widths, state.baked);
        desc.InputLayout = {inputs.data(), UINT(inputs.size())};
    }
    static constexpr std::array formats{HDR_FORMAT, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8_UNORM};
    desc.NumRenderTargets = state.targets;
    for (unsigned i = 0; i < state.targets; ++i) {
        const auto &target = state.colours[i], &first = state.colours[0];
        desc.RTVFormats[i] = formats[size_t(target.colour)];
        blend(desc.BlendState.RenderTarget[i], target);
        if (target.blend != first.blend || target.writes != first.writes)
            desc.BlendState.IndependentBlendEnable = TRUE;
    }
    desc.SampleDesc.Count = state.samples;
    desc.SampleMask = state.mask;
    desc.RasterizerState.MultisampleEnable = state.samples > 1;
    auto& depth = desc.DepthStencilState;
    depth.DepthWriteMask = state.writesDepth ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
    depth.DepthFunc = compare(state);
    if (state.marks) {
        desc.DSVFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
        depth.StencilEnable = TRUE;
        depth.StencilReadMask = depth.StencilWriteMask = 0xff;
        depth.FrontFace = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_REPLACE, D3D12_COMPARISON_FUNC_ALWAYS};
        depth.BackFace = depth.FrontFace;
    }
    return desc;
}
} // namespace

const Pipeline& ScenePrograms::layer(Context& context, const std::filesystem::path& directory, const Set& set, size_t side) const {
    auto& made = set.layers[side];
    if (made)
        return made;
    const auto& [entry, pixel, scaled] = set.later.value();
    const Pipeline* const full = !set.fuller ? nullptr
                                                 : std::addressof(set.fuller->later ? layer(context, directory, *set.fuller, side) : set.fuller->list[side]);
    const Shader vertex(directory / (entry.vertex + ".dxil"));
    std::vector<D3D12_INPUT_ELEMENT_DESC> inputs;
    made = build(context, describe(*root.Get(), entry, vertex, pixel.get(), side != 0, inputs));
    if (scaled) {
        upscaleCameras->remember(made, describe(*root.Get(), *scaled, vertex, nullptr, side != 0, inputs), directory / (scaled->pixel + ".dxil"));
        if (full)
            upscaleCameras->fallback(made, *full);
    }
    return made;
}

void ScenePrograms::create(Context& context, const std::filesystem::path& directory, const ComPtr<ID3D12RootSignature>& signature, const pr::Settings& settings) {
    root = signature;
    const auto& quality = settings.quality;
    const pr::Names names(settings);
    if (quality.photometric && quality.upscale && quality.sceneSamples == 1)
        upscaleCameras = std::make_shared<UpscaleCameras>(context);
    const auto file = [&](const std::string& name) { return directory / (name + ".dxil"); };
    const auto staged = [&](const std::string& name) { return std::filesystem::exists(file(name)); };
    std::unordered_map<std::string, std::shared_ptr<const Shader>> loaded;
    const auto load = [&](const std::string& name) {
        auto& shader = loaded[name];
        if (!shader) {
            if (names.readsRays(name) && !staged(name))
                throw std::runtime_error("Quality::rayShadows needs " + name + ".dxil. Call raysynapse_stage_ray_shadows for the target and build again");
            shader = std::make_shared<const Shader>(file(name));
        }
        return shader;
    };
    const auto table = std::make_shared<pr::Table<Set>>(quality.shaders.size());
    std::vector<D3D12_INPUT_ELEMENT_DESC> inputs;
    for (const auto& program : pr::list(settings, staged)) {
        auto& set = table->at(program);
        ahead |= program.look == Look::depth;
        const bool scaled = program.version.scaled;
        // Emitters with a host shader are rare, so their pipeline is compiled at the first draw.
        const bool rare = program.look == Look::emitter && program.surface.shader >= 0;
        if (rare || program.version.corners == pr::Corners::clusterLayer) {
            if (scaled)
                set.later->scaled = program;
            else
                set.later.emplace(program, load(program.pixel), std::nullopt);
            continue;
        }
        const auto vertex = load(program.vertex);
        // The upscaler variant belongs to the preceding entry. A worker loads its shader when a view requests it.
        const auto pixel = scaled || program.pixel.empty() ? nullptr : load(program.pixel);
        auto& sides = program.version.corners == pr::Corners::list ? set.list : set.clusters;
        for (size_t side = 0; side < 2; ++side) {
            const auto desc = describe(*root.Get(), program, *vertex, pixel.get(), side != 0, inputs);
            if (scaled)
                upscaleCameras->remember(sides[side], desc, file(program.pixel));
            else
                sides[side] = build(context, desc);
        }
    }
    if (upscaleCameras) {
        for (int i = 0; i < int(quality.shaders.size()); ++i)
            if (auto* const lamp = table->find(Look::emitter, {i}))
                lamp->fuller = table->find(Look::blended, {i});
        for (const auto look : {Look::whole, Look::behind})
            if (auto* const brief = table->find(look, {}, {.bare = true})) {
                brief->fuller = table->find(look);
                for (size_t side = 0; side < 2; ++side) {
                    upscaleCameras->fallback(brief->list[side], brief->fuller->list[side]);
                    if (brief->clusters[side])
                        upscaleCameras->fallback(brief->clusters[side], brief->fuller->clusters[side]);
                }
            }
    }
    programs = table;
    routes = quality.shaders.size() * (quality.lobes ? 2 : 1) + (quality.lobes ? 1 : 0);
}
} // namespace raysynapse::gpu::d3d12
