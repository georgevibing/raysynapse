// SPDX-License-Identifier: MIT
// One synthetic scene for the order of a frame: a solid wall, a cutout, a thin strip, glass, a surface of a
// host that reads the picture behind it and a pass of the host at the end. Each case prints the passes and
// histories of its frames. Add --case NAME to run a single one.
#include "test-scene.hpp"
#include "../../passes/transparency.hpp"
#include "../../../render/profile.hpp"
#include "../../../render/transparency.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#ifdef __EMSCRIPTEN__
#include <chrono>
#include <thread>
#include <webgpu/webgpu_cpp.h>
#elif !defined(ENGINE_VULKAN)
#include "../../d3d12/context.hpp"
#include <fstream>
#include <iterator>
#endif

namespace {
namespace gpu = engine::gpu;
namespace render = engine::render;
namespace fs = std::filesystem;

struct Output {
    gpu::Config config;
    fs::path folder;
    void save(gpu::Pipeline& pipeline, const std::string& name) const {
        pipeline.capture(folder / ("order-" + name + ".png"));
    }
};
void require(bool ok, const std::string& what) {
    if (!ok)
        throw std::runtime_error(what);
}
unsigned long long wide(std::uint64_t value) { return value; }

enum Card : unsigned { wall, cutout, strip, host, glass, cards };

// Places in pixels of the 384x256 picture, whatever the distance of the card.
glm::mat4 place(glm::vec2 centre, glm::vec2 size, float z) {
    const float scale = (3 - z) / 256;
    glm::mat4 world(1);
    world[0][0] = .5f * size.x * scale;
    world[1][1] = .5f * size.y * scale;
    world[3] = {(centre.x - 192) * scale, (128 - centre.y) * scale, z, 1};
    return world;
}

render::Scene stage() {
    auto scene = gpu::test::receiverAndBlocker();
    scene.textures = {{"half", 2, 1, 1, render::Format::srgb8, {255, 255, 255, 255, 255, 255, 255, 0}}};
    scene.materials = {{.name = "wall", .base = {1, 0, 0, 1}, .unlit = true},
                       {.name = "cutout", .base = {0, 0, 1, 1}, .cutoff = .5f, .albedo = 0, .unlit = true},
                       {.name = "strip", .base = {1, 1, 0, 1}, .unlit = true},
                       {.name = "host", .shader = 0},
                       {.name = "glass", .roughness = .05f}};
    scene.materials[glass].lobes = {.transmission = 1};
    scene.nodes = {{"wall", -1, place({192, 128}, {336, 224}, 0)},
                   {"cutout", -1, place({80, 60}, {80, 48}, .2f)},
                   {"strip", -1, glm::mat4(1)},
                   {"host", -1, place({240, 128}, {120, 120}, .3f)},
                   {"glass", -1, place({270, 128}, {120, 60}, .6f)}};
    scene.draws.clear();
    for (unsigned i = 0; i < cards; ++i)
        scene.draws.push_back({i, i, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    // The strip is .375 pixels wide and keeps its width in a second stream.
    scene.thin.resize(scene.vertices.size());
    constexpr float scale = 2.6f / 256;
    for (const auto& corner : {glm::vec2(-1, -1), glm::vec2(1, -1), glm::vec2(1, 1), glm::vec2(-1, 1)}) {
        scene.vertices.push_back({{(150.5f - 192 + corner.x * .1875f) * scale, corner.y * 60 * scale, .4f},
                                  {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, glm::vec4(1)});
        scene.thin.push_back({.across = {corner.x, 0, 0, .375f * scale}});
    }
    scene.indices.insert(scene.indices.end(), {4, 5, 6, 4, 6, 7});
    scene.draws[strip] = {strip, strip, 6, 6, {-1, -1, .4f}, {1, 1, .4f}};
    scene.updateWorld();
    return scene;
}

void show(render::Scene& scene, std::initializer_list<Card> visible) {
    for (unsigned i = 0; i < cards; ++i)
        scene.nodes[i].visible = std::ranges::find(visible, i) != visible.end();
    scene.updateWorld();
}

const gpu::Lighting dark{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
const gpu::Effects plain{.indirect = 0, .reflections = 0, .shadows = false};
gpu::Quality quality(unsigned samples = 1, bool reversed = false) {
    return {.shadowResolution = 128,
            .sceneSamples = samples,
            .photometric = true,
            .reversedDepth = reversed,
            .virtualGeometry = 0,
            .occlusionCulling = false,
            .shaders = {"order_view"},
            .lobes = true};
}

// The passes of one frame in the order of their first use, from the profiler of the renderer.
std::vector<std::string> passes(auto draw) {
    render::Profiler profiler;
    profiler.start();
    for (unsigned i = 0; i < 8; ++i) {
        profiler.frame();
        draw();
        if (const auto frame = profiler.latest(); frame && frame->gpu)
            break;
    }
    std::vector<std::string> names;
    for (const auto& row : profiler.rows(render::ProfileTrack::graphics))
        names.emplace_back(row.name);
    return names;
}
std::string list(const std::vector<std::string>& names) {
    std::string all;
    for (const auto& name : names)
        all += (all.empty() ? "" : ", ") + name;
    return all.empty() ? "no timestamps" : all;
}

// A copy is made for the first reader of the picture behind it. Glass before a host surface that changed
// the picture needs a second one.
void copies(const Output& out) {
    auto scene = stage();
    gpu::Pipeline pipeline(scene, out.config, quality());
    std::printf("Frame order on %s\n", pipeline.adapter().c_str());
    const auto view = gpu::test::camera(out.config);
    const auto draw = [&](const char* name, unsigned expected, std::initializer_list<Card> visible) {
        show(scene, visible);
        gpu::FrameStats::Totals stats;
        const auto names = passes([&] {
            stats = {};
            pipeline.draw(view, dark, plain, render::ScenePolicy{}, nullptr, &stats);
        });
        require(stats.opaque.instances == visible.size(), std::string("Unexpected draws in ") + name);
        out.save(pipeline, name);
        const bool reader = scene.nodes[host].visible, pane = scene.nodes[glass].visible;
        const gpu::passes::mixed::Copies plan{.first = reader || pane, .distance = reader};
        const unsigned count = unsigned(plan.first) + unsigned(plan.again(reader, pane));
        require(count == expected, std::string("Unexpected copies in ") + name);
        std::printf("Order %s: %u copies, %llu solid draws, passes %s\n", name, count,
                    wide(stats.opaque.instances), list(names).c_str());
    };
    draw("zero-copies", 0, {wall, cutout, strip});
    draw("one-copy", 1, {wall, cutout, strip, host});
    draw("two-copies", 2, {wall, cutout, strip, host, glass});
    draw("opaque-before-glass", 1, {wall, cutout, strip, glass});
    draw("zero-again", 0, {wall, cutout, strip});
    draw("two-again", 2, {wall, cutout, strip, host, glass});
}

// Contact shadows read the depth before the camera shades. Without them the camera clears and writes it.
void depthRecovery(const Output& out) {
    auto scene = gpu::test::receiverAndBlocker();
    auto& block = scene.nodes[1].local;
    block = glm::mat4(1);
    block[0][0] = .26f;
    block[1][1] = .42f;
    block[3] = {.12f, .12f, .2f, 1};
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, out.config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .shadowPages = 1,
                            .pageSize = 256,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .contactShadows = true,
                            .sunCache = false});
    pipeline.setSunCascades(1, 5);
    struct NoCasters : render::ScenePolicy {
        void configure(unsigned, const render::Material&, render::DrawStyle& style) const { style.castsShadow = false; }
    };
    const gpu::Lighting light{.ambient = glm::vec3(.08f), .direction = {1, .15f, .65f}, .radiance = glm::vec3(4)};
    gpu::Effects effects{.indirect = 0, .reflections = 0};
    std::optional<std::size_t> counted;
    const auto draw = [&](const char* step, bool enabled) {
        effects.contactShadows = {.enabled = enabled, .thickness = .015f, .lamps = 0};
        const auto names = passes([&] { pipeline.draw(gpu::test::camera(out.config), light, effects, NoCasters{}); });
        require(pipeline.contactShadows() == enabled, "Unexpected contact shadows");
        // A device without timestamps gives no names. The trace of its commands still shows the attachment.
        const auto at = [&](const char* name) { return std::ranges::find(names, name) - names.begin(); };
        const bool early = at("Depth") < at("Contact shadows") && at("Contact shadows") < at("Opaque");
        require(names.empty() || early == enabled, std::string("Unexpected early depth in ") + step);
        out.save(pipeline, std::string("depth-recovery-") + step);
        std::printf("Order depth-recovery %s: %s, passes %s\n", step,
                    enabled ? "depth complete before the camera shades" : "no reader of the depth before the camera",
                    list(names).c_str());
    };
    draw("on", true);
    draw("off", false);
    draw("again", true);
}

void depth(const Output& out) {
    for (const bool reversed : {true, false}) {
        auto scene = stage();
        // A card through the wall, so a wrong comparison or clear shows on both sides of the cut.
        scene.nodes[cutout].local = place({80, 60}, {80, 48}, 0);
        scene.nodes[cutout].local[0].z = .4f;
        gpu::Pipeline pipeline(scene, out.config, quality(1, reversed));
        show(scene, {wall, cutout, strip, host, glass});
        pipeline.draw(gpu::test::camera(out.config), dark, plain);
        const std::string name = reversed ? "depth-reversed" : "depth-standard";
        out.save(pipeline, name);
        std::printf("Order %s: near %d, clear %d\n", name.c_str(), int(reversed), int(!reversed));
    }
}

// Each of two spots has its own page and its own blocker. Only the page of the one that moves is drawn again.
void pages(const Output& out) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.nodes[0].local[0][0] = 2.4f;
    scene.nodes[1].local = place({96, 128}, {30, 30}, .5f);
    scene.nodes.push_back({"other", -1, place({288, 128}, {30, 30}, .5f)});
    scene.draws.push_back({2, 1, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, out.config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .shadowPages = 2,
                            .pageSize = 256,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .sunCache = false});
    std::array<render::lights::Light, 2> lamps;
    for (unsigned i = 0; i < 2; ++i)
        lamps[i] = {.position = {i ? .95f : -.95f, 0, 2.4f}, .range = 6, .intensity = glm::vec3(8),
                    .direction = {0, 0, -1}, .outer = .36f, .inner = .3f};
    pipeline.setLights(lamps);
    pipeline.setShadowPages({.lights = {0, 1}, .divisions = 1});
    struct Casters : render::ScenePolicy {
        void configure(unsigned id, const render::Material&, render::DrawStyle& style) const { style.castsShadow = id != 0; }
    };
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(.05f), .radiance = glm::vec3(0)};
    const gpu::Effects effects{.indirect = 0, .reflections = 0};
    const auto draw = [&](const char* step, unsigned updates) {
        scene.updateWorld();
        pipeline.draw(gpu::test::camera(out.config), light, effects, Casters{});
        const auto stats = pipeline.shadowStats();
        std::printf("Order pages-refresh %s: %u pages, %u drawn again, %u kept, %u casters\n", step, stats.pages,
                    stats.updates, stats.hits, stats.draws);
        require(stats.pages == 2 && stats.updates == updates && stats.hits == 2 - updates && !stats.fallbacks,
                std::string("Unexpected shadow pages in ") + step);
        out.save(pipeline, std::string("pages-refresh-") + step);
    };
    draw("first", 2);
    draw("still", 0);
    scene.nodes[1].local = place({96, 108}, {30, 30}, .5f);
    draw("moved", 1);
    draw("held", 0);
    scene.nodes[1].local = place({96, 128}, {30, 30}, .5f);
    draw("back", 1);
}

// Four half-transparent layers in one mesh, authored in no useful order. Each camera needs its own.
void drawOrder(const Output& out) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "layers", .base = {1, 1, 1, .5f}, .blend = true, .doubleSided = true, .unlit = true}};
    scene.nodes = {{"layers"}};
    const std::array<glm::vec4, 4> colours{glm::vec4{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 1, 1, 1}};
    const std::array<float, 4> depths{.3f, -.3f, .1f, -.1f};
    const auto corners = scene.vertices;
    scene.vertices.clear();
    scene.indices.clear();
    for (unsigned i = 0; i < 4; ++i) {
        const auto start = unsigned(scene.vertices.size());
        for (auto vertex : corners) {
            vertex.position.z = depths[i];
            vertex.color = colours[i];
            scene.vertices.push_back(vertex);
        }
        scene.indices.insert(scene.indices.end(), {start, start + 1, start + 2, start, start + 2, start + 3});
    }
    scene.draws = {{0, 0, 0, 24, {-1, -1, -.3f}, {1, 1, .3f}}};
    scene.updateWorld();
    auto whole = scene; // One draw. The renderer leaves the order inside it to the author of the mesh.
    const auto split = render::splitDraw(scene, 0, {.trianglesPerDraw = 1});
    scene.updateWorld();
    gpu::Pipeline pieces(scene, out.config, {.shadowResolution = 128, .photometric = true});
    gpu::Pipeline single(whole, out.config, {.shadowResolution = 128, .photometric = true});
    const auto draw = [&](const char* name, float side, bool sorted) {
        auto& pipeline = sorted ? pieces : single;
        auto view = gpu::test::camera(out.config);
        view.camera.eye = {0, 0, 3 * side};
        view.camera.forward = {0, 0, -side};
        pipeline.setTriangleOrder(sorted ? std::optional(render::TriangleOrderLimits{}) : std::nullopt);
        gpu::FrameStats::Totals stats;
        pipeline.draw(view, dark, plain, render::ScenePolicy{}, nullptr, &stats);
        const auto order = pipeline.triangleOrderStats();
        require(stats.transparent.triangles == 8 && split.addedCount == 7, "Expected eight single triangles");
        if (sorted)
            require(order.result == render::TriangleOrderResult::exact && order.triangles == 8 && !order.others &&
                        !order.intersections && !order.cycles,
                    std::string("Unexpected triangle order in ") + name);
        out.save(pipeline, std::string("draw-order-") + name);
        // The order from the processor, without the renderer: the farthest layer first.
        std::array<unsigned, 4> layers{0, 1, 2, 3};
        if (sorted)
            std::ranges::sort(layers, std::greater{}, [&](unsigned i) { return -side * depths[i]; });
        std::printf("Order draw-order %s: %s, far to near index ranges", name, sorted ? "exact" : "as authored");
        for (const auto i : layers)
            std::printf(" %u..%u", 6 * i, 6 * i + 6);
        std::puts("");
    };
    draw("front", 1, true);
    draw("back", -1, true);
    draw("front-again", 1, true);
    draw("unsorted", 1, false);
}

void thinCutout(const Output& out) {
    for (const unsigned samples : {1u, 4u}) {
        auto scene = stage();
        gpu::Pipeline pipeline(scene, out.config, quality(samples));
        const auto draw = [&](const char* step, std::initializer_list<Card> visible) {
            show(scene, visible);
            gpu::FrameStats::Totals stats;
            pipeline.draw(gpu::test::camera(out.config), dark, plain, render::ScenePolicy{}, nullptr, &stats);
            require(stats.opaque.instances == visible.size() && stats.opaque.triangles == 2 * visible.size() &&
                        !stats.transparent.instances,
                    std::string("A thin or masked card was counted twice in ") + step);
            out.save(pipeline, "thin-cutout-" + std::to_string(samples) + "-" + step);
            std::printf("Order thin-cutout %ux %s: %llu draws, %llu triangles\n", samples, step,
                        wide(stats.opaque.instances), wide(stats.opaque.triangles));
        };
        draw("both", {cutout, strip});
        draw("cutout", {cutout});
        draw("strip", {strip});
        draw("again", {cutout, strip});
    }
}

// The host draws its own mark over the finished picture, refuses once and draws again.
void lastPass(const Output& out) {
    struct Mark final : gpu::LastPass {
        struct Refused {};
        unsigned calls = 0;
        bool refuse = false;
        // Vulkan clears a part of the picture that the renderer has bound. The other two fill the mark with a triangle.
#ifdef __EMSCRIPTEN__
        wgpu::RenderPipeline program;
        void prepare(const Frame& f) {
            const wgpu::Device device(f.device);
            wgpu::ShaderSourceWGSL code;
            code.code = "@vertex fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {"
                        " return vec4f(f32(i & 1u) * 4. - 1., f32(i >> 1u) * 4. - 1., 0., 1.); }"
                        "@fragment fn fs() -> @location(0) vec4f { return vec4f(0., 1., 1., 1.); }";
            const wgpu::ShaderModuleDescriptor text{.nextInChain = &code};
            const auto module = device.CreateShaderModule(&text);
            const wgpu::ColorTargetState target{.format = wgpu::TextureFormat(f.format)};
            const wgpu::FragmentState fragment{.module = module, .entryPoint = "fs", .targetCount = 1, .targets = &target};
            const wgpu::RenderPipelineDescriptor desc{.vertex = {.module = module, .entryPoint = "vs"}, .fragment = &fragment};
            program = device.CreateRenderPipeline(&desc);
        }
#elif !defined(ENGINE_VULKAN)
        fs::path shaders;
        gpu::d3d12::ComPtr<ID3D12RootSignature> root;
        gpu::d3d12::ComPtr<ID3D12PipelineState> program;
        void prepare(const Frame& f) {
            const auto read = [&](const char* name) {
                std::ifstream in(shaders / name, std::ios::binary);
                std::vector<char> bytes{std::istreambuf_iterator<char>(in), {}};
                require(!bytes.empty(), std::string("Missing ") + name);
                return bytes;
            };
            using gpu::d3d12::check;
            const D3D12_ROOT_SIGNATURE_DESC desc{};
            gpu::d3d12::ComPtr<ID3DBlob> blob, errors;
            check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors), "Mark layout");
            check(f.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)),
                  "Mark root signature");
            const auto vs = read("order-mark-vs.dxil"), ps = read("order-mark-ps.dxil");
            D3D12_GRAPHICS_PIPELINE_STATE_DESC state{};
            state.pRootSignature = root.Get();
            state.VS = {vs.data(), vs.size()};
            state.PS = {ps.data(), ps.size()};
            state.SampleMask = UINT_MAX;
            state.SampleDesc.Count = 1;
            state.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            state.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            state.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            state.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            state.NumRenderTargets = 1;
            state.RTVFormats[0] = DXGI_FORMAT(f.format);
            check(f.device->CreateGraphicsPipelineState(&state, IID_PPV_ARGS(&program)), "Mark pipeline");
        }
#endif
        void draw(const Frame& f) override {
            ++calls;
            require(f.device && f.queue && f.width == 384 && f.height == 256 && !f.hdr, "Unexpected frame of the host");
#ifdef ENGINE_VULKAN
            VkClearAttachment mark{.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT};
            mark.clearValue.color = {{0, 1, 1, 1}};
            const VkClearRect area{{{8, 8}, {40, 24}}, 0, 1};
            vkCmdClearAttachments(f.commands, 1, &mark, 1, &area);
#elif defined(__EMSCRIPTEN__)
            if (!program)
                prepare(f);
            const wgpu::RenderPassEncoder pass(f.pass);
            pass.SetViewport(0, 0, float(f.width), float(f.height), 0, 1);
            pass.SetScissorRect(8, 8, 40, 24);
            pass.SetPipeline(program);
            pass.Draw(3);
#else
            if (!program)
                prepare(f);
            const D3D12_VIEWPORT view{0, 0, float(f.width), float(f.height), 0, 1};
            const D3D12_RECT area{8, 8, 48, 32};
            f.list->RSSetViewports(1, &view);
            f.list->RSSetScissorRects(1, &area);
            f.list->SetGraphicsRootSignature(root.Get());
            f.list->SetPipelineState(program.Get());
            f.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            f.list->DrawInstanced(3, 1, 0, 0);
#endif
            if (refuse)
                throw Refused{};
        }
    } mark;
    auto scene = stage();
    gpu::Pipeline pipeline(scene, out.config, quality());
    show(scene, {wall, cutout, strip, host, glass});
#if !defined(ENGINE_VULKAN) && !defined(__EMSCRIPTEN__)
    mark.shaders = out.config.shaderDirectory;
#endif
    auto effects = plain;
    const auto draw = [&](const char* step, gpu::LastPass* pass, bool refuse) {
        effects.lastPass = pass;
        mark.refuse = refuse;
        const auto before = mark.calls;
        gpu::FrameStats::Totals stats{};
        bool refused = false;
        try {
            pipeline.draw(gpu::test::camera(out.config), dark, effects, render::ScenePolicy{}, nullptr, &stats);
        } catch (const Mark::Refused&) {
            refused = true;
        }
        require(refused == refuse && mark.calls == before + (pass != nullptr) && stats.views == (refuse ? 0u : 1u),
                std::string("Unexpected call of the host in ") + step);
        std::printf("Order external-last-pass %s: %u call, %llu views submitted\n", step, mark.calls - before,
                    wide(stats.views));
        if (!refuse)
            out.save(pipeline, std::string("external-last-pass-") + step);
    };
    draw("off", nullptr, false);
    draw("on", &mark, false);
    draw("refused", &mark, true);
    draw("again", &mark, false);
    draw("without", nullptr, false);
}

// The light becomes eight times as strong. The first frame after that still has the gain of the frame before.
void exposure(const Output& out) {
    auto scene = stage();
    scene.materials[wall].base = {.5f, .5f, .5f, 1};
    show(scene, {wall});
    scene.nodes[wall].local = place({192, 128}, {500, 400}, 0);
    scene.updateWorld();
    auto settings = quality();
    settings.outputPass = true;
    gpu::Pipeline pipeline(scene, out.config, settings);
    auto effects = plain;
    effects.exposure = {.mode = gpu::ExposureMode::automatic, .seconds = 1.f / 60};
    const auto draw = [&](const char* step, unsigned frames, bool cut) {
        auto view = gpu::test::camera(out.config);
        for (unsigned i = 0; i < frames; ++i) {
            view.cut = cut && !i;
            pipeline.draw(view, dark, effects);
#ifdef __EMSCRIPTEN__
            std::this_thread::sleep_for(std::chrono::milliseconds(1)); // A browser returns a reading between two frames.
#endif
        }
        out.save(pipeline, std::string("exposure-change-") + step);
        const auto reading = pipeline.exposure();
        require(reading.has_value(), "Missing exposure");
        std::printf("Order exposure-change %s: metered %.3f, used %.3f, gain %.4f, frame %llu\n", step, reading->metered,
                    reading->ev100, reading->gain, wide(reading->frame));
        return *reading;
    };
    const auto calm = draw("calm", 4, true);
    scene.materials[wall].base = {4, 4, 4, 1};
    pipeline.edit({});
    const auto step = draw("step", 1, false);
    const auto part = draw("part", 10, false);
    const auto settled = draw("settled", 240, false);
    require(std::abs(calm.metered - 2) < .02f && std::abs(settled.metered - 5) < .02f &&
                std::abs(settled.ev100 - 5) < .02f && step.ev100 < 2.3f && part.ev100 > step.ev100 + .5f &&
                part.ev100 < 4.5f && step.frame == calm.frame + 1,
            "The exposure did not follow the light");
}

void temporalCut(const Output& out) {
    auto scene = stage();
    show(scene, {wall, cutout, strip, host, glass});
    auto view = gpu::test::camera(out.config);
    view.sampling = render::Sampling::temporal;
    view.shot = 1; // One shot, so that only the cut below ends the history and not the step of the camera.
    const auto draw = [&](gpu::Pipeline& pipeline, const char* name, bool cut) {
        view.cut = cut;
        pipeline.draw(view, dark, plain);
        const auto state = pipeline.temporalState();
        if (*name) {
            out.save(pipeline, std::string("temporal-cut-") + name);
            std::printf("Order temporal-cut %s: %s, history of %u frames\n", name, cut ? "cut" : "no cut",
                        state.historyFrames);
        }
        return state.historyFrames;
    };
    gpu::Pipeline pipeline(scene, out.config, quality());
    const auto warm = [&] {
        view.camera.eye.x = 0;
        for (unsigned i = 0; i < 8; ++i)
            (void)draw(pipeline, "", !i);
        return pipeline.temporalState().historyFrames;
    };
    const auto before = warm();
    view.camera.eye.x = .3f;
    const auto after = draw(pipeline, "cut", true);
    (void)warm();
    view.camera.eye.x = .3f;
    const auto kept = draw(pipeline, "kept", false);
    require(before >= 7 && after < before && after <= 1 && kept > after, "A cut kept the history of the view");
    gpu::Pipeline fresh(scene, out.config, quality());
    (void)draw(fresh, "fresh", true);
}

void resizeReload(const Output& out) {
    auto config = out.config;
    config.trackMemory = true;
    auto view = gpu::test::camera(config);
    view.sampling = render::Sampling::temporal;
    const auto size = [&](unsigned width, unsigned height) {
        view.width = width;
        view.height = height;
        view.camera.aspect = float(width) / float(height);
    };
    // What frames load goes through memory that the next one uses again. A graphics card that is late gets more of it, up to one
    // piece for each frame on its way. All other memory is the same whenever somebody looks.
    struct Kept {
        std::uint64_t bytes = 0;
        unsigned transfers = 0;
        std::string uses;
    };
    const auto kept = [](const engine::render::MemoryReport& report) {
        Kept all{.bytes = report.bytes};
        for (const auto& use : report.uses) {
            if (use.kind == engine::render::MemoryKind::transfer)
                all.bytes -= use.bytes, all.transfers += use.count;
            all.uses += "\n  " + std::to_string(use.count) + " x " + use.name + ", " + std::to_string(use.bytes) + " bytes";
        }
        return all;
    };
    Kept first;
    for (unsigned turn = 0; turn < 3; ++turn) {
        // Loading the scene again makes a new pipeline. The last one has left nothing behind.
        auto scene = stage();
        size(config.width, config.height);
        gpu::Pipeline pipeline(scene, config, quality());
        show(scene, {wall, cutout, strip, host, glass});
        const auto draw = [&](const char* name) {
            for (unsigned i = 0; i < 4; ++i)
                pipeline.draw(view, dark, plain);
            const auto frames = pipeline.temporalState().historyFrames;
            pipeline.draw(view, dark, plain);
            const auto report = pipeline.memory();
            const auto now = kept(report);
            std::printf("Order resize-reload %u %s: %ux%u, history of %u frames, %llu bytes, %llu of them to keep and %u pieces for transfers\n", turn, name,
                        view.width, view.height, frames, wide(report.bytes), wide(now.bytes), now.transfers);
            out.save(pipeline, "resize-reload-" + std::to_string(turn) + "-" + name);
            return now;
        };
        const auto resize = [&](unsigned width, unsigned height) {
            size(width, height);
            pipeline.resize(width, height);
            pipeline.draw(view, dark, plain);
            const auto frames = pipeline.temporalState().historyFrames;
            std::printf("Order resize-reload %u reset at %ux%u: history of %u frames\n", turn, width, height, frames);
            require(frames <= 1, "A resize kept the history of the view");
        };
        (void)draw("loaded");
        // Direct3D 12 keeps the larger copy for glass and Vulkan makes a smaller one. Sizes that halve evenly
        // give both the same levels.
        resize(320, 224);
        (void)draw("smaller");
        resize(config.width, config.height);
        const auto now = draw("restored");
        if (!turn)
            first = now;
        require(now.bytes == first.bytes && now.transfers <= first.transfers + 3,
                "Loading the scene again left memory behind. First:" + first.uses + "\nThen:" + now.uses);
    }
}

// Mode 8 of UASTC, one colour for each block: 200, 100, 50.
render::Texture universal() {
    constexpr std::array<std::uint8_t, 16> block{23, 153, 76, 230, 63, 181, 138, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    render::Texture image{.name = "universal", .width = 4, .height = 4, .levels = 3, .format = render::Format::uastcsrgb};
    for (unsigned level = 0; level < 3; ++level)
        image.bytes.insert(image.bytes.end(), block.begin(), block.end());
    return image;
}

// A desktop card reads BC7 and no ASTC. A block of another family has to be refused by name, and a universal
// one is converted where the transcoder is built.
void unsupportedFormat(const Output& out) {
    const auto draw = [&](render::Texture image, const char* name) {
        auto scene = stage();
        const bool universal = image.format == render::Format::uastcsrgb;
        scene.textures.push_back(std::move(image));
        scene.materials[wall] = {.name = "wall", .albedo = 1, .unlit = true};
        show(scene, {wall, cutout});
        try {
            gpu::Pipeline pipeline(scene, out.config, quality());
            pipeline.draw(gpu::test::camera(out.config), dark, plain);
            out.save(pipeline, std::string("unsupported-format-") + name);
            std::printf("Order unsupported-format %s: %s\n", name, universal ? "converted for the device" : "read directly");
            return true;
        } catch (const std::invalid_argument& error) {
            std::printf("Order unsupported-format %s: refused. %s\n", name, error.what());
            return false;
        }
    };
    render::Texture plainImage{"plain", 1, 1, 1, render::Format::srgb8, {200, 100, 50, 255}};
    auto foreign = universal();
    foreign.format = render::Format::astc4x4srgb;
    require(draw(plainImage, "plain"), "An ordinary image was refused");
    require(!draw(foreign, "foreign"), "This device reads ASTC. The case needs another format");
#ifdef ENGINE_BASIS_TRANSCODER
    require(draw(universal(), "converted"), "The universal image was refused");
#else
    require(!draw(universal(), "converted"), "A build without the transcoder read a universal image");
#endif
    require(draw(plainImage, "again"), "An ordinary image was refused after another one");
}

constexpr std::array<std::pair<std::string_view, void (*)(const Output&)>, 11> cases{{
    {"copies", copies},
    {"depth-recovery", depthRecovery},
    {"depth", depth},
    {"pages-refresh", pages},
    {"draw-order", drawOrder},
    {"thin-cutout", thinCutout},
    {"external-last-pass", lastPass},
    {"exposure-change", exposure},
    {"temporal-cut", temporalCut},
    {"resize-reload", resizeReload},
    {"unsupported-format", unsupportedFormat},
}};
} // namespace

int main(int argc, char** argv) try {
    std::string_view only;
    if (argc == 5 && std::string_view(argv[3]) == "--case")
        only = argv[4], argc = 3;
    const Output out{gpu::test::captureConfig(argc, argv), argv[2]};
    bool found = false;
    for (const auto& [name, run] : cases)
        if (only.empty() || only == name)
            run(out), found = true;
    if (!found)
        throw std::invalid_argument("Unknown case " + std::string(only));
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Frame order test failed. %s\n", error.what());
    return 1;
}
