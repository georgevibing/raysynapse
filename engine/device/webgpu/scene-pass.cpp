#include "scene-pass.hpp"
#include "../transcode.hpp"
#include "../../render/encode.hpp"
#include "../../render/input-file.hpp"
#include <algorithm>
#include <bit>
#include <emscripten.h>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// See own.hpp.
EM_JS_DEPS(engine_gpu_own, "$WebGPU");
EM_JS(int, engine_js_own_open, (), {
  const own = Module['engineOwn'] || (Module['engineOwn'] = { next: 1, lists: new Map() });
  // Work that was submitted finishes first. A buffer on its way to the program is left alone until it has arrived.
  own.end = own.end || ((thing, queue, tries) => {
    if (thing['mapState'] !== 'pending') thing['destroy']();
    else if (tries) queue['onSubmittedWorkDone']().then(() => setTimeout(() => own.end(thing, queue, tries - 1)), () => {});
  });
  own.lists.set(own.next, { made: [], look: 256 });
  return own.next++;
});
EM_JS(void, engine_js_own_add, (int list, const void* thing), {
  const all = Module['engineOwn'].lists.get(list);
  if (!all || !thing) return;
  all.made.push(new WeakRef(WebGPU.getJsObject(thing)));
  if (all.made.length < all.look) return;
  all.made = all.made.filter((one) => one.deref());
  all.look = Math.max(256, 2 * all.made.length);
});
// After the running call has returned. Everything that it recorded with the old one is submitted by then.
EM_JS(void, engine_js_own_retire, (const void* thing, const void* queue), {
  const old = WebGPU.getJsObject(thing), from = WebGPU.getJsObject(queue);
  setTimeout(() => Module['engineOwn'].end(old, from, 8));
});
EM_JS(void, engine_js_own_close, (int list, const void* queue), {
  const own = Module['engineOwn'], all = own.lists.get(list), from = WebGPU.getJsObject(queue);
  own.lists.delete(list);
  for (const one of all?.made ?? []) {
    const thing = one.deref();
    if (thing) own.end(thing, from, 8);
  }
});
// Other files call these. A link with -flto finds a function of JavaScript only from the file that defines it.
extern "C" {
int engine_gpu_own_open() { return engine_js_own_open(); }
void engine_gpu_own_add(int list, const void* thing) { engine_js_own_add(list, thing); }
void engine_gpu_own_retire(const void* thing, const void* queue) { engine_js_own_retire(thing, queue); }
void engine_gpu_own_close(int list, const void* queue) { engine_js_own_close(list, queue); }
}

namespace engine::webgpu {
using namespace wgpu;
using render::Format;
using render::Vertex;
namespace {
TextureFormat format(Format f) {
    switch (f) {
    case Format::rgba8:
        return TextureFormat::RGBA8Unorm;
    case Format::srgb8:
        return TextureFormat::RGBA8UnormSrgb;
    case Format::rgba16f:
        return HDR;
    case Format::bc7:
        return TextureFormat::BC7RGBAUnorm;
    case Format::bc7srgb:
        return TextureFormat::BC7RGBAUnormSrgb;
    case Format::astc4x4:
        return TextureFormat::ASTC4x4Unorm;
    case Format::astc4x4srgb:
        return TextureFormat::ASTC4x4UnormSrgb;
    case Format::etc2:
        return TextureFormat::ETC2RGBA8Unorm;
    case Format::etc2srgb:
        return TextureFormat::ETC2RGBA8UnormSrgb;
    default:
        break;
    }
    throw std::invalid_argument("WebGPU does not support native texture format " + render::formatName(f));
}

render::CompressionSupport support(const wgpu::Device& gpu, bool forceUncompressed) {
    return {.bc = gpu.HasFeature(FeatureName::TextureCompressionBC),
            .astc = gpu.HasFeature(FeatureName::TextureCompressionASTC),
            .etc2 = gpu.HasFeature(FeatureName::TextureCompressionETC2),
            .forceUncompressed = forceUncompressed};
}
} // namespace

ScenePass::ScenePass(const render::Scene& scene, std::string_view selector, size_t frameBytes,
                     size_t extraInstances, bool forceUncompressed)
    : gpu(wgpu::Device::Acquire(emscripten_webgpu_get_device())), instance(CreateInstance()), draws(scene.draws),
      instanceRuns(scene.instanceRuns), triangles(scene.indices), uniformSize(frameBytes),
      instanceCapacity(draws.size() + extraInstances), spareInstances(extraInstances) {
    if (!gpu || !instance || selector.empty())
        throw std::invalid_argument("Provide a WebGPU device and canvas selector");
    if (gpu.GetLimits(&limits) != Status::Success)
        throw std::runtime_error("WebGPU device limits unavailable");
    compression = support(gpu, forceUncompressed);
    if (draws.empty() || instanceCapacity < draws.size() ||
        instanceCapacity > std::numeric_limits<size_t>::max() / sizeof(render::Instance))
        throw std::invalid_argument("Invalid instance buffer extent");

    queue = gpu.GetQueue();
    // Emdawn passes this selector to a C-string lookup even for a substring view.
    const std::string canvasName(selector);
    EmscriptenSurfaceSourceCanvasHTMLSelector canvas;
    canvas.selector = canvasName.c_str();
    SurfaceDescriptor desc{.nextInChain = &canvas};
    surface = instance.CreateSurface(&desc);
    if (!surface)
        throw std::runtime_error("Missing WebGPU canvas " + canvasName);

    materialLayout = layout({sampled(0), sampled(1), sampled(2)});
    frame = buffer(BufferUsage::Uniform, uniformSize, nullptr, "Frame constants");
    instances = buffer(BufferUsage::Storage, sizeof(render::Instance) * instanceCapacity, nullptr, "Scene draws");
    SamplerDescriptor s{.addressModeU = AddressMode::Repeat,
                        .addressModeV = AddressMode::Repeat,
                        .addressModeW = AddressMode::Repeat,
                        .magFilter = FilterMode::Linear,
                        .minFilter = FilterMode::Linear,
                        .mipmapFilter = MipmapFilterMode::Linear,
                        .maxAnisotropy = 8};
    wrap = gpu.CreateSampler(&s);
}

bool ScenePass::configure(unsigned width, unsigned height, unsigned samples) {
    if (!width || !height ||
        (size.width == width && size.height == height && depth.texture.GetSampleCount() == samples))
        return false;
    if (width > limits.maxTextureDimension2D || height > limits.maxTextureDimension2D)
        throw std::invalid_argument("Canvas exceeds WebGPU texture limits");
    size = {width, height, 1};
    encodeSurface(hdrSurface);
    auto next = image(size, DEPTH, ATTACH, "Camera depth", 1, samples);
    gpu.retire(depth.texture);
    depth = std::move(next);
    return true;
}

void ScenePass::encodeSurface(bool hdr) {
    hdrSurface = hdr;
    if (!size.width)
        return;
    // Values above 1 reach the display only with extended tone mapping on a float canvas.
    SurfaceColorManagement range{{.colorSpace = PredefinedColorSpace::SRGB, .toneMappingMode = ToneMappingMode::Extended}};
    const SurfaceConfiguration config{.nextInChain = hdr ? &range : nullptr,
                                      .device = gpu,
                                      .format = hdr ? HDR : OUTPUT,
                                      .usage = TextureUsage::RenderAttachment | TextureUsage::CopySrc,
                                      .width = size.width,
                                      .height = size.height,
                                      .alphaMode = CompositeAlphaMode::Opaque,
                                      .presentMode = PresentMode::Fifo};
    surface.Configure(&config);
}

wgpu::Texture ScenePass::acquire() const {
    SurfaceTexture output;
    surface.GetCurrentTexture(&output);
    if (output.status == SurfaceGetCurrentTextureStatus::Timeout)
        return {};
    if (!output.texture)
        throw std::runtime_error("WebGPU canvas unavailable");
    return std::move(output.texture);
}

void ScenePass::submit(const CommandEncoder& encoder) const {
    const auto commands = encoder.Finish();
    queue.Submit(1, &commands);
    // Browser presentation is implicit at the end of requestAnimationFrame.
}

ShaderModule ScenePass::shader(const std::filesystem::path& directory, const char* name, bool invariant) const {
    const auto path = directory / (std::string(name) + ".wgsl");
    render::detail::InputFile file(path);
    if (!file)
        throw std::runtime_error("Missing shader " + path.string());
    // In one piece. Character by character these files took a sixth of the time to make a Pipeline.
    std::string source(static_cast<size_t>(file.size()), '\0');
    if (!file.read(source.data(), source.size()))
        throw std::runtime_error("Cannot read shader " + path.string());
    // Slang has no word for it.
    constexpr std::string_view position = "@builtin(position)";
    if (const auto at = invariant ? source.find(position) : source.npos; at != source.npos)
        source.insert(at, "@invariant ");
    ShaderSourceWGSL wgsl;
    wgsl.code = std::string_view(source);
    ShaderModuleDescriptor desc{.nextInChain = &wgsl, .label = name};
    auto made = gpu.CreateShaderModule(&desc);
    if (collecting[0])
        for (unsigned page = 0; page < 2; ++page)
            if (const std::string_view own = name, pass = page ? "page-vs" : "scene-vs"; own == pass) {
                twins.push_back({made, collecting[page]});
            } else if (own.starts_with("material-") && own.ends_with(pass)) { // A host shader that moves vertices.
                const auto other = std::string(own.substr(0, own.size() - pass.size())) + "cluster-" + std::string(pass);
                if (std::filesystem::exists(directory / (other + ".wgsl")))
                    twins.push_back({made, shader(directory, other.c_str(), invariant)});
            }
    return made;
}

namespace {
// One description serves both ways of creating a pipeline. With `later` the browser compiles
// it in the background and hands it over, or hands over nothing when it was refused.
RenderPipeline build(const wgpu::Device& gpu, uint32_t maxColorAttachments, const Program& program, bool transparent,
                     bool bothSides, bool lines, std::function<void(RenderPipeline)> later = {}) {
    VertexAttribute attributes[] = {
        {.format = VertexFormat::Float32x3, .offset = offsetof(Vertex, position), .shaderLocation = 0},
        {.format = VertexFormat::Float32x3, .offset = offsetof(Vertex, normal), .shaderLocation = 1},
        {.format = VertexFormat::Float32x2, .offset = offsetof(Vertex, uv), .shaderLocation = 2},
        {.format = VertexFormat::Float32x4, .offset = offsetof(Vertex, tangent), .shaderLocation = 3},
        {.format = VertexFormat::Float32x4, .offset = offsetof(Vertex, color), .shaderLocation = 4}};
    VertexBufferLayout vertices{.stepMode = VertexStepMode::Vertex,
                                .arrayStride = sizeof(Vertex),
                                .attributeCount = std::size(attributes),
                                .attributes = attributes};

    // Slang reserves the explicit TEXCOORD locations first: widths in 1 and 2, baked light in
    // 3 to 5, the number of the object in 6. The remaining members of Input follow position in the free locations.
    const bool numbered = std::string_view(program.vs) == "vsScene";
    for (uint32_t i = 1, next = 1; i < std::size(attributes); ++i, ++next) {
        if (program.thin && next == 1)
            next = 3;
        if (program.bakedLight && next == 3)
            next = 6;
        if (numbered && next == 6)
            next = 7;
        attributes[i].shaderLocation = next;
    }
    const VertexAttribute widths[] = {
        {.format = VertexFormat::Float32x4, .offset = 0, .shaderLocation = 1},
        {.format = VertexFormat::Float32x4, .offset = 16, .shaderLocation = 2}};
    const VertexAttribute light[] = {
        {.format = VertexFormat::Uint32, .offset = offsetof(render::BakedLight, bounce), .shaderLocation = 3},
        {.format = VertexFormat::Unorm8x4, .offset = offsetof(render::BakedLight, lamps), .shaderLocation = 4},
        {.format = VertexFormat::Float32, .offset = offsetof(render::BakedLight, sky), .shaderLocation = 5}};
    const VertexAttribute number{.format = VertexFormat::Uint32, .offset = 0, .shaderLocation = 6};
    std::array<VertexBufferLayout, 4> streams{vertices}; // See ScenePass::Stream.
    size_t streamCount = 1;
    if (numbered)
        streams[streamCount++] = {.stepMode = VertexStepMode::Instance, .arrayStride = sizeof(uint32_t), .attributeCount = 1, .attributes = &number};
    if (program.bakedLight)
        streams[streamCount++] = {.stepMode = VertexStepMode::Vertex, .arrayStride = sizeof(render::BakedLight),
                                  .attributeCount = std::size(light), .attributes = light};
    if (program.thin)
        streams[streamCount++] = {.stepMode = VertexStepMode::Vertex, .arrayStride = sizeof(render::ThinFeature),
                                  .attributeCount = std::size(widths), .attributes = widths};
    const bool post = program.fullscreen;
    DepthStencilState depth{.format = DEPTH,
                            .depthWriteEnabled = !transparent && !program.afterDepth,
                            .depthCompare = program.reversed ? CompareFunction::GreaterEqual
                                                             : CompareFunction::LessEqual};
    if (program.countLayers) {
        depth.depthWriteEnabled = false;
        depth.depthCompare = CompareFunction::Always;
    }
    if (program.marks) {
        depth.format = TextureFormat::Depth24PlusStencil8;
        depth.stencilFront = {.compare = CompareFunction::Always, .passOp = StencilOperation::Replace};
        depth.stencilBack = depth.stencilFront;
    }
    depth.depthBias = program.bias.constant;
    depth.depthBiasSlopeScale = program.bias.slopeScale;
    depth.depthBiasClamp = program.bias.clamp;
    const BlendState blend{
        .color = {BlendOperation::Add, BlendFactor::SrcAlpha, BlendFactor::OneMinusSrcAlpha},
        .alpha = {BlendOperation::Add, BlendFactor::One, BlendFactor::OneMinusSrcAlpha}};

    const BlendState bands{
        .color = {BlendOperation::Add, BlendFactor::One, BlendFactor::Zero},
        .alpha = {BlendOperation::Add, BlendFactor::One, BlendFactor::OneMinusSrcAlpha}};
    const BlendState addition{
        .color = {BlendOperation::Add, BlendFactor::One, BlendFactor::One},
        .alpha = {BlendOperation::Add, BlendFactor::One, BlendFactor::Zero}};
    const BlendState invalidate{.color = {BlendOperation::Add, BlendFactor::Zero, BlendFactor::Zero},
                                .alpha = {BlendOperation::Add, BlendFactor::Zero, BlendFactor::One}};
    std::array<ColorTargetState, 8> colors{};
    if (program.colors.size() > colors.size() || program.colors.size() > maxColorAttachments)
        throw std::invalid_argument("Too many color attachments");
    for (size_t i = 0; i < program.colors.size(); ++i) {
        colors[i].format = program.colors[i];
        if (program.depthFirst) {
            colors[i].writeMask = ColorWriteMask::None;
            continue;
        }
        if (program.countLayers) {
            colors[i].writeMask = i == 0 ? ColorWriteMask::Red : ColorWriteMask::None;
            if (i == 0)
                colors[i].blend = &addition;
            continue;
        }
        if ((transparent || program.thin) && i == 0)
            colors[i].blend = &blend;
        if (program.splitCoverage && i == 1)
            colors[i].blend = &bands;
        if (transparent && i == 1 && program.invalidateMotion)
            colors[i].blend = &invalidate;
        else if (transparent && i != 0)
            colors[i].writeMask = ColorWriteMask::None;
    }
    // Matches transport.slang. Specialize the existing blend pair without
    // changing shader packaging, the pipeline count or the draw loop.
    const ConstantEntry emitter{.key = "12", .value = 1.0};
    const auto* constants = transparent && program.emitterPass ? &emitter : nullptr;
    // Match body-shade.slang and constants.slang, for the fragment stage alone.
    std::array<ConstantEntry, 3> pixel;
    size_t pixelCount = 0;
    if (constants)
        pixel[pixelCount++] = emitter;
    if (program.parts != ~0u) {
        pixel[pixelCount++] = {.key = "13", .value = program.parts & 32u ? 1.0 : 0.0};
        pixel[pixelCount++] = {.key = "14", .value = double(program.parts & ~32u)};
    }
    const FragmentState fragment{.module = program.fragment,
                                 .entryPoint = program.ps,
                                 .constantCount = pixelCount,
                                 .constants = pixelCount ? pixel.data() : nullptr,
                                 .targetCount = program.colors.size(),
                                 .targets = program.colors.empty() ? nullptr : colors.data()};
    RenderPipelineDescriptor desc{
        .layout = program.layout,
        .vertex = {.module = program.vertex,
                   .entryPoint = program.vs,
                   .constantCount = constants ? 1u : 0u,
                   .constants = constants,
                   .bufferCount = post || program.collects ? 0u : streamCount,
                   .buffers = post || program.collects ? nullptr : streams.data()},
        .primitive = {.topology = lines ? PrimitiveTopology::LineList : PrimitiveTopology::TriangleList,
                      .frontFace = FrontFace::CCW,
                      .cullMode = post || bothSides ? CullMode::None : CullMode::Back},
        .depthStencil = post ? nullptr : &depth,
        .multisample = {.count = program.samples, .mask = program.mask},
        .fragment = program.fragment ? &fragment : nullptr}; // Depth alone without one.
    if (!later)
        return gpu.CreateRenderPipeline(&desc);
    gpu.CreateRenderPipelineAsync(
        &desc, CallbackMode::AllowSpontaneous,
        [later = std::move(later)](CreatePipelineAsyncStatus status, RenderPipeline made, StringView) {
            later(status == CreatePipelineAsyncStatus::Success ? std::move(made) : RenderPipeline{});
        });
    return {};
}
} // namespace

void ScenePass::enableCollected(const std::filesystem::path& directory, bool awake) {
    doze = std::make_shared<Prepared::Doze>(awake);
    const auto corners = [](unsigned id) { return storage(id, ShaderStage::Vertex); };
    cornerLayout = layout({corners(0), corners(1), corners(2)});
    noneLayout = layout({});
    collected.none = group(noneLayout, {});
    // The depth goes first and the camera program follows it, so both must reach the same place.
    const auto camera = shader(directory, "cluster-scene-vs", true), page = shader(directory, "cluster-page-vs");
    collecting = {camera, page};
}
void ScenePass::wakeCollected() {
    doze->awake = true;
    for (const auto& state : doze->wanted)
        if (state->start && !state->pipeline)
            std::exchange(state->start, {})();
}
bool ScenePass::collectedReady() const {
    std::erase_if(doze->wanted, [](const auto& state) { return state->done || state->pipeline; });
    return doze->wanted.empty();
}
void ScenePass::bindCollected(const Corners& of, const Buffer& pool, const Buffer& indices, const Buffer& arguments) {
    collected.corners = group(cornerLayout, {bind(0, of.drawn), bind(1, pool), bind(2, of.tree)});
    collected.indices = indices;
    collected.arguments = arguments;
}

// A program borrows its parts. This keeps them, because it may start later or be asked for before it is ready.
struct Recipe {
    PipelineLayout layout;
    ShaderModule vertex, fragment;
    std::vector<TextureFormat> colors;
    std::string vs, ps;
    bool fullscreen;
    DepthBias bias;
    bool invalidateMotion;
    unsigned samples;
    bool reversed;
    unsigned mask;
    bool countLayers, emitterPass, thin, splitCoverage, depthFirst, afterDepth;
    unsigned parts;
    bool bakedLight, marks, collects, transparent, bothSides, lines;
    Recipe(const Program& of, bool transparent, bool bothSides, bool lines)
        : layout(of.layout), vertex(of.vertex), fragment(of.fragment), colors(of.colors.begin(), of.colors.end()), vs(of.vs),
          ps(of.ps), fullscreen(of.fullscreen), bias(of.bias), invalidateMotion(of.invalidateMotion), samples(of.samples),
          reversed(of.reversed), mask(of.mask), countLayers(of.countLayers), emitterPass(of.emitterPass), thin(of.thin),
          splitCoverage(of.splitCoverage), depthFirst(of.depthFirst), afterDepth(of.afterDepth), parts(of.parts),
          bakedLight(of.bakedLight), marks(of.marks), collects(of.collects), transparent(transparent), bothSides(bothSides),
          lines(lines) {}
    [[nodiscard]] Program program(unsigned with) const {
        return {layout, vertex, fragment, colors, vs.c_str(), ps.c_str(), fullscreen, bias, invalidateMotion, samples, reversed, mask,
                countLayers, emitterPass, thin, splitCoverage, depthFirst, afterDepth, with, bakedLight, marks, collects};
    }
    // Whether it shades surfaces for the camera. The reflection pass records them for itself.
    [[nodiscard]] bool camera() const {
        return ps == "psScene" && !countLayers && !lines && (parts == ~0u || !(parts & gpu::detail::PART_SURFACE));
    }
};

const Prepared& ScenePass::layered(const Prepared& program) const {
    if (!layer.parts || !program.state || !program.state->recipe || !program.state->recipe->camera())
        return program;
    const auto& recipe = *program.state->recipe;
    auto& other = program.state->layers[layer.parts];
    if (!other)
        other = std::make_shared<Prepared>(pipeline(recipe.program(layer.parts), recipe.transparent, recipe.bothSides, false, false));
    if (!layer.wait && !other->ready()) {
        ++layer.missing;
        return program;
    }
    return layer.hold ? program : *other;
}

Prepared ScenePass::pipeline(const Program& program, bool transparent, bool bothSides, bool lines,
                             bool counted, const Prepared* after, bool begin) const {
    auto result = single(program, transparent, bothSides, lines, counted, after, begin);
    if (transparent || lines || program.fullscreen || program.countLayers || program.marks)
        return result;
    const auto vertex = std::ranges::find(twins, program.vertex.Get(), [](const Twin& twin) { return twin.plain.Get(); });
    const auto shape = std::ranges::find(twinLayouts, program.layout.Get(), [](const TwinLayout& twin) { return twin.plain.Get(); });
    if (vertex == twins.end() || shape == twinLayouts.end())
        return result;
    // Both have one pixel stage, so the browser compiles it once.
    const auto& of = program;
    const Program other{shape->layout, vertex->vertex, of.fragment, of.colors, of.vs, of.ps, of.fullscreen, of.bias, of.invalidateMotion,
                        of.samples, of.reversed, of.mask, of.countLayers, of.emitterPass, of.thin, of.splitCoverage, of.depthFirst,
                        of.afterDepth, of.parts, of.bakedLight, of.marks, true};
    const bool awake = doze->awake;
    result.collects = single(other, false, bothSides, false, counted && awake, counted && awake ? &result : nullptr, begin && awake).state;
    result.collects->doze = doze;
    if (begin && !awake) {
        result.collects->wanted = true;
        doze->wanted.push_back(result.collects);
    }
    result.blank = shape->blank;
    return result;
}

Prepared ScenePass::single(const Program& program, bool transparent, bool bothSides, bool lines,
                           bool counted, const Prepared* after, bool begin) const {
    Prepared result;
    result.state = std::make_shared<Prepared::State>();
    const auto recipe = std::make_shared<const Recipe>(program, transparent, bothSides, lines);
    result.state->recipe = recipe;
    const auto make = [gpu = gpu, most = limits.maxColorAttachments, recipe](std::function<void(RenderPipeline)> later) {
        return build(gpu, most, recipe->program(recipe->parts), recipe->transparent, recipe->bothSides, recipe->lines, std::move(later));
    };
    result.state->now = [make] { return make({}); };
    // The queue holds this, so it must not hold the queue.
    const auto finish = [pending = pending, idle = std::weak_ptr(idle), counted](const std::shared_ptr<Prepared::State>& state,
                                                                                 bool waits) {
        if (counted)
            --*pending;
        state->done = true;
        for (auto& next : std::exchange(state->then, {}))
            next();
        if (const auto queue = idle.lock()) {
            if (waits)
                queue->busy = false;
            if (!*pending)
                queue->next();
        }
    };
    const auto run = [make, finish](const std::shared_ptr<Prepared::State>& state, bool waits) {
        if (state->pipeline) // It was needed sooner and made on the spot.
            return finish(state, waits);
        make([finish, state, waits](RenderPipeline made) {
            if (!state->pipeline)
                state->pipeline = std::move(made);
            finish(state, waits);
        });
    };
    if (!begin) {
        // The state holds this, so it must not hold the state.
        result.state->start = [run, pending = pending, idle = std::weak_ptr(idle), weak = std::weak_ptr(result.state)] {
            const auto state = weak.lock();
            const auto queue = idle.lock();
            if (state && queue && *pending)
                queue->waiting.push_back([run, state] { run(state, true); });
            else if (state)
                run(state, false);
        };
        return result;
    }
    if (counted)
        ++*pending;
    if (counted && after && !after->state->done)
        after->state->then.push_back([run, state = result.state] { run(state, false); });
    else if (!counted && *pending)
        idle->waiting.push_back([run, state = result.state] { run(state, true); });
    else
        run(result.state, false);
    return result;
}

Sides ScenePass::spare(const Program& program, std::array<bool, 2> sides) const {
    Sides made;
    for (unsigned side = 0; side < 2; ++side)
        if (sides[side])
            made[side] = pipeline(program, false, side == 1, false, false);
    return made;
}

Sides ScenePass::pipelines(const Program& program, bool blend, Counted counted, const Prepared* after) const {
    auto one = pipeline(program, blend, false, false, counted[0], after, counted[0] || !onlyCounted);
    auto both = pipeline(program, blend, true, false, counted[1], counted[0] ? &one : after, counted[1] || !onlyCounted);
    return {std::move(one), std::move(both)};
}

Sides ScenePass::asleep(const Program& program) const {
    return {pipeline(program, false, false, false, false, nullptr, false), pipeline(program, false, true, false, false, nullptr, false)};
}

std::array<bool, 2> ScenePass::sidesOf(std::span<const unsigned> ids) const {
    std::array<bool, 2> sides{};
    for (const auto id : ids)
        sides[materials.at(draws[id].material).doubleSided] = true;
    return sides;
}

BindGroupLayoutEntry uniform(unsigned id, ShaderStage stage) {
    return {.binding = id, .visibility = stage, .buffer = {.type = BufferBindingType::Uniform}};
}
BindGroupLayoutEntry storage(unsigned id, ShaderStage stage) {
    return {.binding = id, .visibility = stage, .buffer = {.type = BufferBindingType::ReadOnlyStorage}};
}
BindGroupLayoutEntry sampler(unsigned id, bool comparison) {
    const auto type = comparison ? SamplerBindingType::Comparison : SamplerBindingType::Filtering;
    return {.binding = id, .visibility = FRAGMENT, .sampler = {.type = type}};
}
BindGroupLayoutEntry sampled(unsigned id, bool depth, bool array) {
    return {.binding = id,
            .visibility = FRAGMENT,
            .texture = {.sampleType = depth ? TextureSampleType::Depth : TextureSampleType::Float,
                        .viewDimension = array ? TextureViewDimension::e2DArray : TextureViewDimension::e2D}};
}
BindGroupEntry bind(unsigned id, const TextureView& view) {
    return {.binding = id, .textureView = view};
}
BindGroupEntry bind(unsigned id, const Buffer& buf) {
    return {.binding = id, .buffer = buf};
}
BindGroupEntry bind(unsigned id, const Sampler& sample) {
    return {.binding = id, .sampler = sample};
}

RenderPassColorAttachment attachment(const TextureView& view, bool load) {
    return {.view = view, .loadOp = load ? LoadOp::Load : LoadOp::Clear, .storeOp = StoreOp::Store};
}

Buffer ScenePass::buffer(BufferUsage type, size_t bytes, const void* data, const char* what) const {
    if (!bytes || bytes % 4 != 0 || (type == BufferUsage::Uniform && bytes > limits.maxUniformBufferBindingSize))
        throw std::invalid_argument("Invalid WebGPU buffer size");
    const bool bound = (type & BufferUsage::Storage) != BufferUsage::None;
    gpu::detail::requireBuffer(bytes, bound ? std::min(limits.maxBufferSize, limits.maxStorageBufferBindingSize)
                                            : limits.maxBufferSize, what);
    BufferDescriptor desc{.label = what, .usage = type | BufferUsage::CopyDst, .size = bytes};
    auto buf = gpu.CreateBuffer(&desc);
    if (data)
        queue.WriteBuffer(buf, 0, data, bytes);
    return buf;
}

Image ScenePass::image(Extent3D extent, TextureFormat fmt, TextureUsage usage, const char* name, unsigned mips,
                       unsigned samples) const {
    if (!extent.width || !extent.height || !extent.depthOrArrayLayers ||
        extent.width > limits.maxTextureDimension2D || extent.height > limits.maxTextureDimension2D ||
        extent.depthOrArrayLayers > limits.maxTextureArrayLayers || !mips ||
        mips > static_cast<unsigned>(std::bit_width(std::max(extent.width, extent.height))))
        throw std::invalid_argument("Invalid WebGPU texture extent or mip count");
    TextureDescriptor desc{.label = name,
                           .usage = usage,
                           .dimension = TextureDimension::e2D,
                           .size = extent,
                           .format = fmt,
                           .mipLevelCount = mips,
                           .sampleCount = samples};
    auto tex = gpu.CreateTexture(&desc);
    return {tex, tex.CreateView()};
}

void ScenePass::validateMap(const render::Texture& src) const {
    if (src.width > limits.maxTextureDimension2D || src.height > limits.maxTextureDimension2D)
        throw std::invalid_argument("Replacement exceeds WebGPU texture limits");
    (void)gpu::detail::plannedTextureFormat(src, compression, "WebGPU setMaterialMaps");
}

TextureView ScenePass::uploadMap(const render::Texture& src) const {
    const auto resolved = gpu::detail::resolveTexture(src, compression, "WebGPU setMaterialMaps");
    return uploadLayers({&resolved.texture(), 1});
}

TextureView ScenePass::uploadLayers(std::span<const render::Texture> layers) const {
    if (layers.empty() || layers.size() > limits.maxTextureArrayLayers)
        throw std::invalid_argument("Invalid WebGPU texture layer count");
    const auto& src = layers.front();
    auto target = image({src.width, src.height, unsigned(layers.size())}, format(src.format),
                        TextureUsage::TextureBinding | TextureUsage::CopyDst, "Material maps", src.levels);
    for (unsigned i = 0; i < layers.size(); ++i)
        upload(target.texture, layers[i], i);
    return target.view;
}

void ScenePass::upload(const wgpu::Texture& dest, const render::Texture& src, unsigned layer) const {
    const auto block = render::blockEdge(src.format);
    const auto bytes = render::blockBytes(src.format);
    size_t used = 0;
    for (unsigned mip = 0; mip < src.levels; ++mip) {
        // Queue writes take physical block extents, even on the final 1x1 mip.
        const auto columns = (std::max(1u, src.width >> mip) + block - 1) / block;
        const auto rows = (std::max(1u, src.height >> mip) + block - 1) / block;
        const uint64_t length = uint64_t(columns) * bytes * rows;
        if (length > src.bytes.size() - used)
            throw std::runtime_error("Truncated mip in " + src.name);
        TexelCopyTextureInfo out{.texture = dest, .mipLevel = mip, .origin = {0, 0, layer}};
        TexelCopyBufferLayout layout{.bytesPerRow = columns * bytes, .rowsPerImage = rows};
        Extent3D extent{columns * block, rows * block, 1};
        queue.WriteTexture(&out, src.bytes.data() + used, length, &layout, &extent);
        used += length;
    }
    if (used != src.bytes.size())
        throw std::runtime_error("Unexpected mip data in " + src.name);
}

BindGroupLayout ScenePass::layout(std::initializer_list<BindGroupLayoutEntry> entries) const {
    return layout(std::span(entries));
}
BindGroupLayout ScenePass::layout(std::span<const BindGroupLayoutEntry> entries) const {
    BindGroupLayoutDescriptor d{.entryCount = entries.size(), .entries = entries.data()};
    auto made = gpu.CreateBindGroupLayout(&d);
    unsigned textures = 0;
    for (const auto& e : entries)
        textures += e.texture.sampleType == TextureSampleType::Float || e.texture.sampleType == TextureSampleType::Depth ||
                    e.texture.sampleType == TextureSampleType::UnfilterableFloat ||
                    e.texture.sampleType == TextureSampleType::Sint || e.texture.sampleType == TextureSampleType::Uint;
    sampledCounts[made.Get()] = textures;
    unsigned buffers = 0;
    for (const auto& e : entries)
        buffers += e.buffer.type == BufferBindingType::Storage || e.buffer.type == BufferBindingType::ReadOnlyStorage;
    storageCounts[made.Get()] = buffers;
    return made;
}
unsigned ScenePass::storageBuffers(const BindGroupLayout& layout) const {
    const auto found = storageCounts.find(layout.Get());
    if (found == storageCounts.end())
        throw std::logic_error("A bind group layout the scene pass did not create");
    return found->second;
}
unsigned ScenePass::sampledTextures(const BindGroupLayout& layout) const {
    const auto found = sampledCounts.find(layout.Get());
    if (found == sampledCounts.end())
        throw std::logic_error("A bind group layout the scene pass did not create");
    return found->second;
}
PipelineLayout ScenePass::pipelineLayout(std::initializer_list<BindGroupLayout> layouts) const {
    PipelineLayoutDescriptor d{.bindGroupLayoutCount = layouts.size(), .bindGroupLayouts = layouts.begin()};
    auto made = gpu.CreatePipelineLayout(&d);
    if (cornerLayout && (layouts.size() == 2 || layouts.size() == 3)) {
        std::array four{layouts.begin()[0], layouts.begin()[1], noneLayout, cornerLayout};
        if (layouts.size() == 3)
            four[2] = layouts.begin()[2];
        const PipelineLayoutDescriptor more{.bindGroupLayoutCount = four.size(), .bindGroupLayouts = four.data()};
        twinLayouts.push_back({made, gpu.CreatePipelineLayout(&more), layouts.size() == 2});
    }
    return made;
}
BindGroup ScenePass::group(const BindGroupLayout& schema,
                           std::initializer_list<BindGroupEntry> entries) const {
    BindGroupDescriptor d{.layout = schema, .entryCount = entries.size(), .entries = entries.begin()};
    return gpu.CreateBindGroup(&d);
}

std::vector<TextureView> ScenePass::uploadScene(const render::Scene& scene,
                                                std::span<const MaterialMaps> maps,
                                                std::span<const std::span<const unsigned>> arrays) {
    if (maps.empty() || maps.size() != scene.materials.size() || !materials.empty())
        throw std::invalid_argument("Invalid material bindings");
    for (const auto& d : draws)
        if (d.material >= maps.size() || d.indexCount % 3 || d.firstIndex > triangles.size() ||
            d.indexCount > triangles.size() - d.firstIndex)
            throw std::invalid_argument("Invalid indexed triangle range or material");
    // A later edit copies these into larger buffers on the device.
    vertices = buffer(BufferUsage::Vertex | BufferUsage::CopySrc, scene.vertices.size() * sizeof(Vertex),
                      scene.vertices.data(), "Scene vertices");
    indices = buffer(BufferUsage::Index | BufferUsage::CopySrc, triangles.size_bytes(), triangles.data(), "Scene indices");
    vertexCount = scene.vertices.size();
    vertexCapacity = vertices.GetSize();
    if (bakedLight) {
        const auto stream = render::detail::bakedRange(scene, 0, vertexCount);
        baked = buffer(BufferUsage::Vertex | BufferUsage::CopySrc, stream.size() * sizeof(render::BakedLight),
                       stream.data());
        bakedCapacity = baked.GetSize();
    }
    indexCapacity = indices.GetSize();
    number(draws.size());
    std::vector<TextureView> views(scene.textures.size());

    // Grouping is a host decision. Validate ownership before allocating GPU arrays.
    std::vector<bool> grouped(views.size());
    for (const auto& layers : arrays) {
        if (layers.size() < 2)
            throw std::invalid_argument("Texture array requires at least two source layers");
        for (auto id : layers) {
            if (id >= grouped.size() || grouped[id])
                throw std::invalid_argument("Missing or repeated texture array source");
            grouped[id] = true;
        }
    }

    textureInfo.resize(scene.textures.size());
    sourceFormatList.resize(scene.textures.size());
    sceneTextures.resize(scene.textures.size());
    auto load = [&](std::span<const unsigned> layers) {
        const auto first = layers.front();
        const auto& src = scene.textures[first];
        const auto firstResolved = gpu::detail::resolveTexture(src, compression, "WebGPU scene upload");
        const auto& firstReady = firstResolved.texture();
        auto target = image({firstReady.width, firstReady.height, static_cast<unsigned>(layers.size())},
                            format(firstReady.format), TextureUsage::TextureBinding | TextureUsage::CopyDst,
                            "Textures", firstReady.levels);
        for (unsigned layer = 0; layer < layers.size(); ++layer) {
            const auto id = layers[layer];
            const auto& item = scene.textures[id];
            if (item.width != src.width || item.height != src.height || item.levels != src.levels ||
                item.format != src.format)
                throw std::runtime_error("Mismatched texture array layer " + item.name);
            const auto resolved =
                layer == 0 ? std::optional<gpu::detail::ResolvedTexture>{}
                           : std::optional<gpu::detail::ResolvedTexture>(
                                 gpu::detail::resolveTexture(item, compression, "WebGPU scene upload"));
            const auto& ready = layer == 0 ? firstReady : resolved->texture();
            const bool transcoded = layer == 0 ? firstResolved.transcoded : resolved->transcoded;
            upload(target.texture, ready, layer);
            textureInfo[id] = {item.bytes.size(), ready.bytes.size(), item.format, ready.format,
                               render::isBlockFormat(ready.format), transcoded};
            sourceFormatList[id] = item.format;
        }
        views[first] = target.view;
        sceneTextures[first] = target.texture;
    };
    for (const auto& layers : arrays)
        load(layers);
    for (unsigned i = 0; i < views.size(); ++i)
        if (!grouped[i])
            load({&i, 1});

    materials.reserve(maps.size());
    for (size_t i = 0; i < maps.size(); ++i) {
        const auto& ids = maps[i];
        for (auto id : ids)
            if (id >= views.size() || grouped[id])
                throw std::invalid_argument("Material binding requires a 2D texture");
        auto material =
            group(materialLayout, {bind(0, views[ids[0]]), bind(1, views[ids[1]]), bind(2, views[ids[2]])});
        materials.push_back({material, scene.materials[i].doubleSided});
    }
    return views;
}

// Draws that the graphics card has not counted read the number of an object at its place.
void ScenePass::number(size_t count) {
    if (numbers && numbers.GetSize() >= count * sizeof(uint32_t))
        return;
    std::vector<uint32_t> all(std::bit_ceil(std::max<size_t>(count, 64)));
    std::iota(all.begin(), all.end(), 0u);
    gpu.replace(numbers, buffer(BufferUsage::Vertex, all.size() * sizeof(uint32_t), all.data(), "Draw numbers"));
}

ScenePass::Growth ScenePass::edit(const render::Scene& scene, const render::SceneEdit& change,
                                  std::span<const MaterialMaps> before, std::span<const MaterialMaps> after,
                                  std::vector<TextureView>& views) {
    // The spans may point at freed storage by now. Only their sizes are read.
    const size_t oldIndices = triangles.size(), oldDraws = draws.size(), oldTextures = views.size();
    if (materials.empty() || before.size() != materials.size() || after.size() != scene.materials.size())
        throw std::invalid_argument("Invalid material bindings");
    if (scene.vertices.size() < vertexCount || scene.indices.size() < oldIndices || scene.draws.size() < oldDraws ||
        scene.materials.size() < materials.size() || scene.textures.size() < oldTextures)
        throw std::invalid_argument("A scene edit can grow or rewrite the scene, not shrink it");
    const auto inside = [](std::span<const render::SceneEdit::Range> ranges, size_t size) {
        return std::ranges::all_of(ranges, [&](auto r) { return r.first <= size && r.count <= size - r.first; });
    };
    if (!inside(change.vertices, scene.vertices.size()) || !inside(change.indices, scene.indices.size()))
        throw std::invalid_argument("Edited vertices or indices are outside the scene");
    std::vector<bool> touched(scene.textures.size());
    for (const auto id : change.textures) {
        if (id >= touched.size() || touched[id])
            throw std::invalid_argument("List each edited texture once");
        touched[id] = true;
        const auto& src = scene.textures[id];
        if (!src.width || !src.height || !src.levels || src.width > limits.maxTextureDimension2D ||
            src.height > limits.maxTextureDimension2D ||
            src.levels > static_cast<unsigned>(std::bit_width(std::max(src.width, src.height))))
            throw std::invalid_argument("Texture " + src.name + " exceeds WebGPU texture limits");
        const auto [targetFmt, targetBytes] =
            gpu::detail::plannedTextureFormat(src, compression, "WebGPU Pipeline::edit");
        (void)format(targetFmt);
        (void)targetBytes;
    }
    for (size_t id = oldTextures; id < touched.size(); ++id)
        if (!touched[id])
            throw std::invalid_argument("List every appended texture in the edit");
    for (const auto& ids : after)
        for (const auto id : ids)
            if (id >= touched.size() || (id < oldTextures && !touched[id] && !views[id]))
                throw std::invalid_argument("Material binding requires a 2D texture");
    const uint64_t vertexBytes = uint64_t(scene.vertices.size()) * sizeof(Vertex);
    const uint64_t indexBytes = uint64_t(scene.indices.size()) * sizeof(uint32_t);
    const uint64_t most = limits.maxBufferSize & ~3ull;
    gpu::detail::requireBuffer(vertexBytes, most, "Scene vertices");
    gpu::detail::requireBuffer(indexBytes, most, "Scene indices");
    const uint64_t instanceLimit = std::min<uint64_t>(most, limits.maxStorageBufferBindingSize) / sizeof(render::Instance);
    const uint64_t wanted = uint64_t(scene.draws.size()) + spareInstances;
    if (wanted > instanceLimit)
        throw std::length_error("Scene draws need " + std::to_string(wanted) + " instances. This WebGPU device allows " +
                                std::to_string(instanceLimit) + " (maxStorageBufferBindingSize)");

    Growth result;
    CommandEncoder encoder;
    std::array<Buffer, 3> old;
    const auto grow = [&](Buffer& held, uint64_t& capacity, uint64_t used, uint64_t need, BufferUsage type, Buffer& retired) {
        if (need <= capacity)
            return;
        const BufferDescriptor desc{.label = &held == &vertices ? "Scene vertices" : &held == &indices ? "Scene indices" : "Baked light",
                                    .usage = type | BufferUsage::CopySrc | BufferUsage::CopyDst,
                                    .size = std::min(std::bit_ceil(need), most)};
        auto next = gpu.CreateBuffer(&desc);
        if (!next)
            throw std::runtime_error("WebGPU could not allocate a scene buffer");
        if (!encoder)
            encoder = gpu.CreateCommandEncoder();
        encoder.CopyBufferToBuffer(held, 0, next, 0, used);
        result.retiring += capacity;
        result.grew = true;
        retired = std::exchange(held, std::move(next));
        capacity = desc.size;
    };
    grow(vertices, vertexCapacity, uint64_t(vertexCount) * sizeof(Vertex), vertexBytes, BufferUsage::Vertex, old[0]);
    grow(indices, indexCapacity, uint64_t(oldIndices) * sizeof(uint32_t), indexBytes, BufferUsage::Index, old[1]);
    if (baked)
        grow(baked, bakedCapacity, uint64_t(vertexCount) * sizeof(render::BakedLight),
             uint64_t(scene.vertices.size()) * sizeof(render::BakedLight), BufferUsage::Vertex, old[2]);
    if (encoder) {
        const auto commands = encoder.Finish();
        queue.Submit(1, &commands);
        // The queue keeps a destroyed buffer until the copy above has run.
        for (auto& buffer : old)
            if (buffer)
                buffer.Destroy();
    }
    // Queue writes follow the copy, so listed ranges win over what was copied.
    for (const auto r : change.vertices)
        if (r.count) {
            queue.WriteBuffer(vertices, uint64_t(r.first) * sizeof(Vertex), scene.vertices.data() + r.first,
                              size_t(r.count) * sizeof(Vertex));
            result.uploaded += uint64_t(r.count) * sizeof(Vertex);
            if (baked) {
                const auto stream = render::detail::bakedRange(scene, r.first, r.count);
                const size_t bytes = stream.size() * sizeof(render::BakedLight);
                queue.WriteBuffer(baked, uint64_t(r.first) * sizeof(render::BakedLight), stream.data(), bytes);
                result.uploaded += bytes;
            }
        }
    for (const auto r : change.indices)
        if (r.count) {
            queue.WriteBuffer(indices, uint64_t(r.first) * sizeof(uint32_t), scene.indices.data() + r.first,
                              size_t(r.count) * sizeof(uint32_t));
            result.uploaded += uint64_t(r.count) * sizeof(uint32_t);
        }
    views.resize(scene.textures.size());
    textureInfo.resize(scene.textures.size());
    sourceFormatList.resize(scene.textures.size());
    sceneTextures.resize(scene.textures.size());
    std::vector<SpareImage> replaced;
    for (const auto id : change.textures) {
        const auto& src = scene.textures[id];
        const auto resolved = gpu::detail::resolveTexture(src, compression, "WebGPU Pipeline::edit");
        const auto& ready = resolved.texture();
        Image target;
        if (const auto same = std::ranges::find_if(spareImages, [&](const SpareImage& spare) {
                return spare.texture.GetWidth() == ready.width && spare.texture.GetHeight() == ready.height &&
                       spare.texture.GetMipLevelCount() == ready.levels && spare.texture.GetFormat() == format(ready.format);
            }); same != spareImages.end()) {
            target = {same->texture, same->texture.CreateView()};
            spareImages.erase(same);
        } else {
            target = image({ready.width, ready.height, 1}, format(ready.format),
                           TextureUsage::TextureBinding | TextureUsage::CopyDst, "Textures", ready.levels);
        }
        upload(target.texture, ready, 0);
        views[id] = target.view;
        if (auto old = std::exchange(sceneTextures[id], target.texture))
            replaced.push_back({std::move(old), textureInfo[id].gpuBytes});
        textureInfo[id] = {src.bytes.size(), ready.bytes.size(), src.format, ready.format,
                           render::isBlockFormat(ready.format), resolved.transcoded};
        sourceFormatList[id] = src.format;
        result.uploaded += ready.bytes.size();
    }
    materials.resize(after.size());
    for (size_t i = 0; i < after.size(); ++i) {
        const auto& ids = after[i];
        if (i >= before.size() || before[i] != ids || touched[ids[0]] || touched[ids[1]] || touched[ids[2]])
            materials[i].maps =
                group(materialLayout, {bind(0, views[ids[0]]), bind(1, views[ids[1]]), bind(2, views[ids[2]])});
        materials[i].doubleSided = scene.materials[i].doubleSided;
    }
    // Frames that were submitted keep what they read. Left to the browser, the memory comes back whenever it likes.
    spareImages.insert(spareImages.end(), std::make_move_iterator(replaced.begin()), std::make_move_iterator(replaced.end()));
    const bool streams = change.levelsOnly || std::ranges::any_of(scene.textures, [](const auto& t) { return t.finer != nullptr; });
    uint64_t spare = 0;
    for (const auto& item : spareImages)
        spare += item.bytes;
    while (!spareImages.empty() && (!streams || spare > SPARE_IMAGES)) {
        spare -= spareImages.front().bytes;
        spareImages.front().texture.Destroy();
        spareImages.erase(spareImages.begin());
    }
    result.retiring += spare;
    if (change.levelsOnly)
        return result; // The triangles are the same.
    if (wanted > instanceCapacity) {
        instanceCapacity = size_t(std::min<uint64_t>(std::bit_ceil(wanted), instanceLimit));
        gpu.replace(instances, buffer(BufferUsage::Storage, sizeof(render::Instance) * instanceCapacity, nullptr, "Scene draws"));
        result.instances = true;
    }
    draws = scene.draws;
    triangles = scene.indices;
    vertexCount = scene.vertices.size();
    number(draws.size());
    // Edge lists are rebuilt for the new draws by the next updateWires.
    wireframe.clear();
    wireOffsets.clear();
    return result;
}

void ScenePass::writeFrame(std::span<const std::byte> uniforms, std::span<const render::Instance> items) {
    if (uniforms.size() != uniformSize || items.size() < draws.size() || items.size() > instanceCapacity)
        throw std::invalid_argument("Unexpected frame buffer size");
    queue.WriteBuffer(frame, 0, uniforms.data(), uniforms.size_bytes());
    queue.WriteBuffer(instances, 0, items.data(), items.size_bytes());
}

// WebGPU has no polygon-mode toggle. Rebuild only selected materials' edge
// ranges on inspection changes. Shadow and interaction meshes stay solid.
void ScenePass::updateWires(const std::vector<bool>& selected) {
    if (selected == wireframe)
        return;
    if (!selected.empty() && selected.size() != materials.size())
        throw std::invalid_argument("Invalid wireframe selection");
    wireframe = selected;
    wireOffsets.resize(draws.size());
    std::vector<uint32_t> lines;
    for (size_t id = 0; id < draws.size() && !selected.empty(); ++id) {
        const auto& d = draws[id];
        if (!selected[d.material])
            continue;
        wireOffsets[id] = static_cast<uint32_t>(lines.size());
        for (unsigned j = d.firstIndex; j < d.firstIndex + d.indexCount; j += 3) {
            const auto a = triangles[j], b = triangles[j + 1], c = triangles[j + 2];
            lines.insert(lines.end(), {a, b, b, c, c, a});
        }
    }
    gpu.replace(wireIndices, lines.empty() ? Buffer{} : buffer(BufferUsage::Index, lines.size() * sizeof(uint32_t), lines.data(), "Wireframe"));
}

void ScenePass::draw(const RenderPassEncoder& pass, std::span<const unsigned> ids, const Sides& pipelineSet,
                     const Prepared* wire, gpu::FrameStats::Pass* stats, bool lobed,
                     std::span<const render::Draw> ranges, const Buffer* split) const {
    if (!collected.now.any())
        return drawOwn(pass, ids, pipelineSet, wire, stats, lobed, ranges, split);
    using enum gpu::clusters::Current::Rounds;
    const auto rounds = collected.now.rounds;
    own.clear();
    stand.clear();
    for (const auto id : ids)
        (collected.now.bin(id) == gpu::clusters::NONE ? own : stand).push_back(id);
    if ((rounds != second || (showing.plan && showing.plan->active())) && !own.empty())
        drawOwn(pass, own, pipelineSet, wire, stats, lobed, ranges, split);
    if (stand.empty())
        return;
    pass.SetIndexBuffer(collected.indices, IndexFormat::Uint32);
    pass.SetBindGroup(3, collected.corners);
    for (const auto id : stand) {
        const auto& m = materials.at(draws[id].material);
        const auto& program = layered(pipelineSet[m.doubleSided ? 1 : 0]);
        pass.SetPipeline(program.collecting());
        pass.SetBindGroup(1, m.maps);
        if (lobed)
            pass.SetBindGroup(2, m.lobes);
        else if (program.blank)
            pass.SetBindGroup(2, collected.none);
        for (unsigned round = rounds == second; round < (rounds == first ? 1u : 2u); ++round)
            pass.DrawIndexedIndirect(collected.arguments,
                                     4ull * (gpu::clusters::DRAW_ARGS + 5ull * (round * collected.bins + collected.now.bin(id))));
    }
}

void ScenePass::drawOwn(const RenderPassEncoder& pass, std::span<const unsigned> ids, const Sides& pipelineSet,
                        const Prepared* wire, gpu::FrameStats::Pass* stats, bool lobed,
                        std::span<const render::Draw> ranges, const Buffer* split) const {
    pass.SetVertexBuffer(0, vertices);
    pass.SetVertexBuffer(NUMBERS, numbers); // Only camera programs read this and the next.
    if (baked)
        pass.SetVertexBuffer(BAKED, baked);
    pass.SetIndexBuffer(split && *split ? *split : indices, IndexFormat::Uint32);
    unsigned active = UINT32_MAX;
    auto bound = gpu::hidden::Plan::Way::direct; // What the slot of the numbers holds.
    gpu::FrameStats::encode(
        !ranges.empty() ? ranges : !chosen.empty() ? chosen : std::span<const render::Draw>(draws), ids, instanceRuns, stats,
        [&](unsigned, unsigned material) {
            const auto& m = materials.at(material);
            const bool lines = wire && !wireframe.empty() && wireframe[material];
            const unsigned side = lines ? 2u : m.doubleSided ? 1u : 0u;
            if (active != side) {
                if (lines || active == 2)
                    pass.SetIndexBuffer(lines ? wireIndices : indices, IndexFormat::Uint32);
                pass.SetPipeline(lines ? *wire : layered(pipelineSet[side]));
                active = side;
            }
            pass.SetBindGroup(1, m.maps);
            if (lobed)
                pass.SetBindGroup(2, m.lobes);
        },
        [&](unsigned id, unsigned firstIndex, unsigned indexCount, unsigned copies) {
            using enum gpu::hidden::Plan::Way;
            const auto call = showing.plan && active != 2 ? showing.plan->ask(id, copies, firstIndex, indexCount) : gpu::hidden::Plan::Call{direct};
            if (call.way == nothing)
                return;
            const auto before = std::exchange(bound, call.way);
            if (call.way == counted) {
                pass.SetVertexBuffer(NUMBERS, showing.counted, 4ull * call.region, 4ull * copies);
                pass.DrawIndexedIndirect(showing.arguments, 20ull * call.command);
                return;
            }
            if (before != call.way)
                pass.SetVertexBuffer(NUMBERS, call.way == listed ? showing.listed : numbers);
            if (call.way == listed)
                pass.DrawIndexed(indexCount, call.copies, firstIndex, 0, call.region);
            else if (active == 2)
                pass.DrawIndexed(2 * indexCount, copies, wireOffsets[id], 0, id);
            else
                pass.DrawIndexed(indexCount, copies, firstIndex, 0, id);
        });
}

} // namespace engine::webgpu

namespace engine::gpu {
render::CompressionSupport compressionSupport(const Config& config) {
    const auto gpu = wgpu::Device::Acquire(emscripten_webgpu_get_device());
    if (!gpu)
        throw std::invalid_argument("Provide a WebGPU device before compressionSupport");
    return webgpu::support(gpu, config.forceUncompressedTextures);
}
} // namespace engine::gpu
