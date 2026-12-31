#include "scene-pass.hpp"
#include "depth-shaders.hpp"
#include "draws.hpp"
#include "terrain-layers.hpp"
#include "../passes/cluster-walk.hpp"
#include "../passes/scene-draws.hpp"
#include "../passes/stream.hpp"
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
#include <unordered_map>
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
namespace st = gpu::passes::stream;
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
    : gpu(wgpu::Device::Acquire(emscripten_webgpu_get_device())), instance(CreateInstance()),
      publishedDraws(scene.draws), draws(publishedDraws), instanceRuns(scene.instanceRuns),
      triangles(scene.indices), indexCount(triangles.size()), uniformSize(frameBytes),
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
    place(width, height);
    size = canvas;
    auto next = image(size, DEPTH, ATTACH, "Camera depth", 1, samples);
    gpu.retire(depth.texture);
    depth = std::move(next);
    return true;
}

bool ScenePass::place(unsigned width, unsigned height) {
    if (!width || !height || (canvas.width == width && canvas.height == height))
        return false;
    if (width > limits.maxTextureDimension2D || height > limits.maxTextureDimension2D)
        throw std::invalid_argument("Canvas exceeds WebGPU texture limits");
    canvas = {width, height, 1};
    encodeSurface(hdrSurface);
    return true;
}

void ScenePass::encodeSurface(bool hdr) {
    hdrSurface = hdr;
    if (!canvas.width)
        return;
    // Values above 1 reach the display only with extended tone mapping on a float canvas.
    SurfaceColorManagement range{{.colorSpace = PredefinedColorSpace::SRGB, .toneMappingMode = ToneMappingMode::Extended}};
    const SurfaceConfiguration config{.nextInChain = hdr ? &range : nullptr,
                                      .device = gpu,
                                      .format = hdr ? HDR : OUTPUT,
                                      .usage = TextureUsage::RenderAttachment | TextureUsage::CopySrc,
                                      .width = canvas.width,
                                      .height = canvas.height,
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

static std::string shaderText(const std::filesystem::path& directory, const char* name) {
    const auto path = directory / (std::string(name) + ".wgsl");
    render::detail::InputFile file(path);
    if (!file)
        throw std::runtime_error("Missing shader " + path.string());
    // In one piece. Character by character these files took a sixth of the time to make a Pipeline.
    std::string source(static_cast<size_t>(file.size()), '\0');
    if (!file.read(source.data(), source.size()))
        throw std::runtime_error("Cannot read shader " + path.string());
    return source;
}
bool ScenePass::names(const std::filesystem::path& directory, const char* name, std::string_view word) {
    return shaderText(directory, name).contains(word);
}
ShaderModule ScenePass::shaderModule(const char* name, std::string_view source) const {
    ShaderSourceWGSL wgsl;
    wgsl.code = source;
    ShaderModuleDescriptor desc{.nextInChain = &wgsl, .label = name};
    auto made = gpu.CreateShaderModule(&desc);
    refusals->shaders[made.Get()] = {name, std::hash<std::string_view>{}(source)};
    return made;
}
ShaderModule ScenePass::shader(const std::filesystem::path& directory, const char* name, bool invariant) const {
    auto source = shaderText(directory, name);
    // Slang has no word for it.
    constexpr std::string_view position = "@builtin(position)";
    if (const auto at = invariant ? source.find(position) : source.npos; at != source.npos)
        source.insert(at, "@invariant ");
    auto made = shaderModule(name, source);
    if (collecting[0]) {
        for (unsigned page = 0; page < 2; ++page)
            if (const std::string_view own = name, pass = page ? "page-vs" : "scene-vs", baked = !page && bakedLight ? "baked-" : "";
                own.starts_with(baked) && own.substr(baked.size()) == pass) {
                twins.push_back({made, collecting[page]});
            } else if (own.starts_with(std::string(baked) + "material-") && own.ends_with(pass)) { // A host shader that moves vertices.
                const auto other = std::string(own.substr(0, own.size() - pass.size())) + "cluster-" + std::string(pass);
                if (std::filesystem::exists(directory / (other + ".wgsl")))
                    twins.push_back({made, shader(directory, other.c_str(), invariant)});
            }
    }
    return made;
}

namespace {
// One description serves both ways of creating a pipeline. With `later` the browser compiles
// it in the background and hands it over, or hands over nothing. `refused` says that the driver did not take it.
RenderPipeline build(const wgpu::Device& gpu, uint32_t maxColorAttachments, const Program& program, bool transparent,
                     bool bothSides, std::function<void(RenderPipeline, bool refused, std::string_view why)> later = {}) {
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
    const BlendState layer{.color = blend.alpha, .alpha = blend.alpha};
    const BlendState bands{
        .color = {BlendOperation::Add, BlendFactor::One, BlendFactor::Zero},
        .alpha = {BlendOperation::Add, BlendFactor::One, BlendFactor::OneMinusSrcAlpha}};
    const BlendState addition{
        .color = {BlendOperation::Add, BlendFactor::One, BlendFactor::One},
        .alpha = {BlendOperation::Add, BlendFactor::One, BlendFactor::Zero}};
    const BlendState invalidate{.color = {BlendOperation::Add, BlendFactor::Zero, BlendFactor::Zero},
                                .alpha = {BlendOperation::Add, BlendFactor::Zero, BlendFactor::One}};
    const BlendState masks{.color = {BlendOperation::Max, BlendFactor::One, BlendFactor::One},
                           .alpha = {BlendOperation::Max, BlendFactor::One, BlendFactor::One}};
    const BlendState front{.color = {BlendOperation::Add, BlendFactor::One, BlendFactor::SrcAlpha},
                           .alpha = {BlendOperation::Add, BlendFactor::Zero, BlendFactor::SrcAlpha}};
    const BlendState sum{.color = {BlendOperation::Add, BlendFactor::One, BlendFactor::One},
                         .alpha = {BlendOperation::Add, BlendFactor::One, BlendFactor::One}};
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
        if (program.through) {
            colors[i].blend = i ? &sum : &front;
            continue;
        }
        if ((transparent || program.thin) && i == 0)
            colors[i].blend = program.layer || program.stack ? &layer : program.most ? &masks : &blend;
        if (program.layer || program.light)
            colors[i].writeMask = ColorWriteMask::Red | ColorWriteMask::Green | ColorWriteMask::Blue;
        if (program.splitCoverage && i == 1)
            colors[i].blend = &bands;
        if (transparent && i == 1 && program.invalidateMotion)
            colors[i].blend = &invalidate;
        else if (transparent && program.upscaleBlend && i == 2)
            colors[i].blend = &masks;
        else if (transparent && i != 0)
            colors[i].writeMask = ColorWriteMask::None;
    }
    // Matches transport.slang. Specialize the existing blend pair without
    // changing shader packaging, the pipeline count or the draw loop.
    const ConstantEntry emitter{.key = "12", .value = 1.0};
    const auto* constants = transparent && program.emitterPass ? &emitter : nullptr;
    std::array<ConstantEntry, 2> vertexConstants;
    size_t vertexConstantCount = 0;
    if (constants)
        vertexConstants[vertexConstantCount++] = emitter;
    if (program.collects && program.parts != ~0u && (program.parts & gpu::detail::PART_CLUSTERS))
        vertexConstants[vertexConstantCount++] = {.key = "15", .value = 1.0};
    // Match body-shade.slang and constants.slang, for the fragment stage alone.
    std::array<ConstantEntry, 3> pixel;
    size_t pixelCount = 0;
    if (constants)
        pixel[pixelCount++] = emitter;
    if (program.parts != ~0u) {
        const unsigned mask = program.collects ? program.parts : (program.parts & ~gpu::detail::PART_CLUSTERS);
        pixel[pixelCount++] = {.key = "13", .value = mask & 32u ? 1.0 : 0.0};
        pixel[pixelCount++] = {.key = "14", .value = double(mask & ~32u)};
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
                   .constantCount = vertexConstantCount,
                   .constants = vertexConstantCount ? vertexConstants.data() : nullptr,
                   .bufferCount = post || program.collects ? 0u : streamCount,
                   .buffers = post || program.collects ? nullptr : streams.data()},
        .primitive = {.topology = program.strip ? PrimitiveTopology::TriangleStrip : PrimitiveTopology::TriangleList,
                      .frontFace = FrontFace::CCW,
                      .cullMode = post || bothSides ? CullMode::None : CullMode::Back},
        .depthStencil = post ? nullptr : &depth,
        .multisample = {.count = program.samples, .mask = program.mask},
        .fragment = program.fragment ? &fragment : nullptr}; // Depth alone without one.
    if (!later)
        return gpu.CreateRenderPipeline(&desc);
    gpu.CreateRenderPipelineAsync(
        &desc, CallbackMode::AllowSpontaneous,
        [later = std::move(later)](CreatePipelineAsyncStatus status, RenderPipeline made, StringView why) {
            later(status == CreatePipelineAsyncStatus::Success ? std::move(made) : RenderPipeline{},
                  status == CreatePipelineAsyncStatus::InternalError, why);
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
    const auto camera = shader(directory, bakedLight ? "baked-cluster-scene-vs" : "cluster-scene-vs", true), page = shader(directory, "cluster-page-vs");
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
    if (const std::array from{of.drawn.Get(), of.tree.Get(), pool.Get()}; std::exchange(collected.from, from) == from && collected.indices.Get() == indices.Get() &&
        collected.arguments.Get() == arguments.Get())
        return; // Most frames.
    collected.corners = group(cornerLayout, {bind(0, of.drawn), bind(1, pool), bind(2, of.tree)});
    collected.indices = indices;
    collected.arguments = arguments;
    collected.argumentBytes = arguments.GetSize();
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
    bool bakedLight, marks, collects, upscaleBlend, layer, strip, most, light, stack, through, behind, transparent, bothSides;
    Recipe(const Program& of, bool transparent, bool bothSides)
        : layout(of.layout), vertex(of.vertex), fragment(of.fragment), colors(of.colors.begin(), of.colors.end()), vs(of.vs),
          ps(of.ps), fullscreen(of.fullscreen), bias(of.bias), invalidateMotion(of.invalidateMotion), samples(of.samples),
          reversed(of.reversed), mask(of.mask), countLayers(of.countLayers), emitterPass(of.emitterPass), thin(of.thin),
          splitCoverage(of.splitCoverage), depthFirst(of.depthFirst), afterDepth(of.afterDepth), parts(of.parts),
          bakedLight(of.bakedLight), marks(of.marks), collects(of.collects), upscaleBlend(of.upscaleBlend), layer(of.layer), strip(of.strip),
          most(of.most), light(of.light), stack(of.stack), through(of.through), behind(of.behind), transparent(transparent), bothSides(bothSides) {}
    [[nodiscard]] Program program(unsigned with) const {
        return {layout, vertex, fragment, colors, vs.c_str(), ps.c_str(), fullscreen, bias, invalidateMotion, samples, reversed, mask,
                countLayers, emitterPass, thin, splitCoverage, depthFirst, afterDepth, with, bakedLight, marks, collects, upscaleBlend, layer, strip, most, light, stack, through, behind};
    }
    // Whether it shades surfaces for the camera. The reflection pass records them for itself.
    [[nodiscard]] bool camera() const {
        return ps == "psScene" && !countLayers && (parts == ~0u || !(parts & gpu::detail::PART_SURFACE));
    }
};

const Prepared& ScenePass::layered(const Prepared& program) const {
    const Prepared* selected = &program;
    if (layer.parts && program.state && program.state->recipe && program.state->recipe->camera()) {
        const auto& recipe = *program.state->recipe;
        auto& other = program.state->layers[layer.parts];
        if (!other)
            other = std::make_shared<Prepared>(pipeline(recipe.program(layer.parts), recipe.transparent, recipe.bothSides, false));
        if ((!layer.wait || upscaleCamera) && !(upscaleCameras ? cameraReady(*other) : other->ready()))
            ++layer.missing;
        else if (!layer.hold)
            selected = other.get();
    }
    if (!upscaleCamera) {
        if (upscaleCameras && upscaleCameras->prewarmed && !upscaleCameras->directory.empty() &&
            selected->state && !selected->state->upscale)
            (void)startCamera(selected->state, false);
        return *selected;
    }
    const auto& biased = cameraProgram(*selected);
    if (&biased == selected)
        return *selected;
    if (cameraReady(*selected))
        return biased;
    // Never submit an incomplete camera. The caller abandons this recording,
    // retaining its last submitted picture while the requested fallback builds.
    upscaleCameras->pendingFrame = true;
    return upscaleCameras->unavailable;
}

void ScenePass::enableUpscaleCameras() {
    if (!upscaleCameras)
        upscaleCameras = std::make_unique<UpscaleCameras>();
}
void ScenePass::upscaleDepthSource(const ShaderModule& source) {
    if (upscaleCameras)
        upscaleCameras->depthCutouts = source;
}
void ScenePass::beginUpscaleCamera(bool active) {
    upscaleCamera = active;
    if (upscaleCameras) upscaleCameras->pendingFrame = false;
}
bool ScenePass::cameraPending() const {
    return upscaleCamera && upscaleCameras && upscaleCameras->pendingFrame;
}
void ScenePass::retryUpscaleCameras() {
    if (!upscaleCameras || (upscaleCameras->failure.empty() && upscaleCameras->checks->failure.empty()))
        return;
    auto& held = *upscaleCameras;
    for (const auto& weak : held.programs)
        if (const auto state = weak.lock()) { state->upscale.reset(); state->upscaleDemanded = false; }
    held.prewarmed = false;
    for (auto& modules : held.modules) modules.clear();
    held.failure.clear();
    held.checks = std::make_shared<UpscaleCameras::Checks>();
}
std::string_view ScenePass::cameraRefused(const Prepared& chosen) noexcept {
    if (!(chosen.refused() || chosen.refused(true) ||
          (chosen.state->done && !chosen.state->pipeline) ||
          (chosen.collects && chosen.collects->done && !chosen.collects->pipeline)))
        return {};
    if (!chosen.state->refused.empty()) return chosen.state->refused;
    if (chosen.collects && !chosen.collects->refused.empty()) return chosen.collects->refused;
    return "The graphics driver refused an upscaling camera program";
}
ScenePass::UpscaleCameraStatus ScenePass::prepareUpscaleCameras(const std::filesystem::path& directory,
                                                               std::string& error) const {
    if (!upscaleCameras) {
        error = "Upscaling camera programs were not prepared at construction";
        return UpscaleCameraStatus::failed;
    }
    auto& held = *upscaleCameras;
    if (held.directory.empty()) held.directory = directory;
    if (!held.prewarmed) {
        held.prewarmed = true;
        const auto count = held.programs.size();
        for (std::size_t i = 0; i < count; ++i)
            if (const auto state = held.programs[i].lock(); state && state->upscalePrewarm)
                (void)startCamera(state, false);
    }
    if (held.failure.empty() && !held.checks->failure.empty()) held.failure = held.checks->failure;
    bool waiting = held.checks->pending != 0;
    if (held.failure.empty()) {
        for (const auto& weak : held.programs) {
            const auto state = weak.lock();
            if (!state || !state->upscaleDemanded || !state->upscale) continue;
            const auto& chosen = *state->upscale;
            if (const auto why = cameraRefused(chosen); !why.empty()) {
                held.failure = std::string(why);
                break;
            }
            if (!chosen.ready()) waiting = true;
        }
    }
    error = held.failure;
    if (!error.empty()) return UpscaleCameraStatus::failed;
    return waiting ? UpscaleCameraStatus::pending : UpscaleCameraStatus::ready;
}
void ScenePass::trackUpscale(const std::shared_ptr<Prepared::State>& state) const {
    upscaleCameras->programs.push_back(state);
}
const Prepared& ScenePass::cameraProgram(const Prepared& original) const {
    const auto* chosen = upscaleCamera ? startCamera(original.state, true) : nullptr;
    return chosen ? *chosen : original;
}
const Prepared* ScenePass::startCamera(const std::shared_ptr<Prepared::State>& original, bool urgent) const {
    if (!upscaleCameras || !original || !original->recipe)
        return nullptr;
    auto& held = *upscaleCameras;
    const auto& recipe = *original->recipe;
    const bool inlineCamera = held.depthCutouts && held.depthCutouts.Get() == recipe.fragment.Get();
    if (recipe.samples != 1 || recipe.thin || (recipe.emitterPass && !recipe.transparent) ||
        (!recipe.camera() && !inlineCamera && recipe.ps != "psCutDepth"))
        return nullptr; // Shadows and a plain depth-only pass sample no biased maps.
    if (original->upscale) return original->upscale.get();
    if (!held.failure.empty() || !held.checks->failure.empty() || held.directory.empty()) return &held.unavailable;
    const auto source = recipe.fragment.Get();
    auto& modules = held.modules[recipe.transparent ? 1 : 0];
    auto found = modules.find(source);
    if (found == modules.end()) {
        std::string name, text;
        if (inlineCamera) {
            name = "upscale-camera-depth-cutouts";
            text = depthShaders::cutouts<true>.data();
        } else {
            const auto named = refusals->shaders.find(source);
            if (named == refusals->shaders.end()) {
                if (!urgent) return nullptr;
                held.failure = "Upscaling camera has no staged shader name";
                return &held.unavailable;
            }
            if (!urgent && (named->second.name.contains("coverage-") || named->second.name.contains("joint-ps") ||
                            named->second.name.starts_with("atmosphere-")))
                return nullptr;
            name = std::string(recipe.transparent ? "upscale-camera-blend-" : "upscale-camera-") + named->second.name;
            try { text = shaderText(held.directory, name.c_str()); }
            catch (const std::runtime_error& failure) { held.failure = failure.what(); return &held.unavailable; }
        }
        for (const auto filter : {ErrorFilter::Internal, ErrorFilter::OutOfMemory, ErrorFilter::Validation})
            gpu.PushErrorScope(filter);
        ShaderSourceWGSL wgsl;
        wgsl.code = std::string_view(text);
        const ShaderModuleDescriptor desc{.nextInChain = &wgsl, .label = name.c_str()};
        const auto module = gpu.CreateShaderModule(&desc);
        for (unsigned scope = 0; scope < 3; ++scope) {
            ++held.checks->pending;
            gpu.PopErrorScope(CallbackMode::AllowSpontaneous,
                [check = held.checks, name](PopErrorScopeStatus status, ErrorType type, StringView why) {
                    --check->pending;
                    if ((status != PopErrorScopeStatus::Success || type != ErrorType::NoError) && check->failure.empty())
                        check->failure = "The graphics driver refused " + name + ": " +
                                         std::string(std::string_view(why).substr(0, 2000));
                });
        }
        // Close the scopes before allocating cache entries: an allocation
        // failure must not leave the device's error-scope stack unbalanced.
        found = modules.emplace(source, module).first;
        refusals->shaders[module.Get()] = {name, std::hash<std::string>{}(text)};
    }
    auto biasedRecipe = recipe;
    biasedRecipe.fragment = found->second;
    if (recipe.transparent) {
        biasedRecipe.colors.push_back(TextureFormat::RG8Unorm);
        biasedRecipe.upscaleBlend = true;
        biasedRecipe.invalidateMotion = false; // Every layer keeps the underlying opaque motion.
    }
    const bool shortVersion = recipe.camera() && recipe.parts != ~0u &&
                              recipe.parts != (gpu::detail::PART_ALL | wholeAir);
    held.creating = true;
    held.urgent = urgent;
    try {
        // Never mark upscaling cameras as counted: they compile on the shared
        // async queue without delaying the first picture or blocking a frame.
        original->upscale = std::make_shared<Prepared>(pipeline(biasedRecipe.program(recipe.parts), recipe.transparent,
            recipe.bothSides, false));
        original->upscaleDemanded = !shortVersion;
        if (!original->upscalePrewarm) trackUpscale(original);
    } catch (...) {
        held.creating = held.urgent = false;
        throw;
    }
    held.creating = held.urgent = false;
    return original->upscale.get();
}
bool ScenePass::cameraReady(const Prepared& program) const {
    if (!upscaleCamera) {
        program.want();
        return program.ready();
    }
    const auto& chosen = cameraProgram(program);
    if (!chosen) return false;
    if (&chosen == &program) {
        program.want();
        return program.ready();
    }
    if (const auto why = cameraRefused(chosen); !why.empty()) {
        const auto& recipe = *program.state->recipe;
        const bool shortVersion = recipe.camera() && recipe.parts != ~0u &&
                                  recipe.parts != (gpu::detail::PART_ALL | wholeAir);
        if (!shortVersion) upscaleCameras->failure = std::string(why);
        return false;
    }
    return !upscaleCameras->checks->pending && upscaleCameras->checks->failure.empty() && chosen.ready();
}

bool ScenePass::versionReady(const Prepared& program, bool repeatable) const {
    if (cameraReady(program))
        return true;
    if (!repeatable || !upscaleCamera)
        return false;
    // After a refusal the whole program draws for good.
    const auto& chosen = cameraProgram(program);
    if (!chosen || !cameraRefused(chosen).empty() || !upscaleCameras->checks->failure.empty())
        return false;
    if (upscaleCameras->checks->pending) { // Its shader is new, and the browser has not said yet whether it takes it.
        upscaleCameras->pendingFrame = true;
        return false;
    }
    compileNow(chosen);
    return true;
}

// Holds the page. A game never comes here: its upscaled programs compile in the background alone.
void ScenePass::compileNow(const Prepared& program) const {
    for (const auto& state : {program.state, program.collects})
        if (state && !state->pipeline && !state->sleeps()) {
            const auto& of = *state->recipe;
            state->pipeline = build(gpu, limits.maxColorAttachments, of.program(of.parts), of.transparent, of.bothSides, {});
        }
}

Prepared ScenePass::pipeline(const Program& program, bool transparent, bool bothSides,
                             bool counted, const Prepared* after, bool begin) const {
    auto result = single(program, transparent, bothSides, counted, after, begin);
    if (!transparent && !program.fullscreen && !program.countLayers && !program.marks) {
        const auto vertex = std::ranges::find(twins, program.vertex.Get(), [](const Twin& twin) { return twin.plain.Get(); });
        const auto shape = std::ranges::find(twinLayouts, program.layout.Get(), [](const TwinLayout& twin) { return twin.plain.Get(); });
        if (vertex != twins.end() && shape != twinLayouts.end()) {
            // Both have one pixel stage, so the browser compiles it once.
            const auto& of = program;
            const Program other{shape->layout, vertex->vertex, of.fragment, of.colors, of.vs, of.ps, of.fullscreen, of.bias, of.invalidateMotion,
                                of.samples, of.reversed, of.mask, of.countLayers, of.emitterPass, of.thin, of.splitCoverage, of.depthFirst,
                                of.afterDepth, of.parts, of.bakedLight, of.marks, true};
            const bool awake = doze->awake;
            result.collects = single(other, false, bothSides, counted && awake, counted && awake ? &result : nullptr, begin && awake).state;
            result.collects->doze = doze;
            if (begin && !awake) {
                if (rasterPrograms) {
                    Prepared deferred;
                    deferred.state = result.collects;
                    rasterPrograms->push_back(std::move(deferred));
                } else {
                    result.collects->wanted = true;
                    doze->wanted.push_back(result.collects);
                }
            }
            result.blank = shape->blank;
        }
    }
    if (upscaleCameras && !upscaleCameras->creating && upscaleCameras->prewarm && counted &&
        program.samples == 1 && !program.fullscreen && !program.countLayers && !program.marks && result.state) {
        result.state->upscalePrewarm = true;
        trackUpscale(result.state);
    }
    return result;
}

Prepared ScenePass::single(const Program& program, bool transparent, bool bothSides,
                           bool counted, const Prepared* after, bool begin) const {
    Prepared result;
    result.state = std::make_shared<Prepared::State>();
    const auto recipe = [&] {
        auto made = std::make_shared<Recipe>(program, transparent, bothSides);
        if (wholeAir && made->parts == ~0u && made->camera())
            made->parts = gpu::detail::PART_ALL | wholeAir;
        return std::shared_ptr<const Recipe>(std::move(made));
    }();
    result.state->recipe = recipe;
    const bool rasterDeferred = rasterPrograms && begin;
    if (rasterDeferred) begin = false;
    // A short recipe first requested by FSR needs only its biased variant.
    // Keep the ordinary starter for an eventual off request, without compiling
    // that unused program now. Construction and the absent path are unchanged.
    if (upscaleCamera && !upscaleCameras->creating && recipe->camera() && recipe->samples == 1 &&
        !recipe->thin && (!recipe->emitterPass || recipe->transparent)) {
        begin = false;
        counted = false;
    }
    const auto make = [gpu = gpu, most = limits.maxColorAttachments, recipe](std::function<void(RenderPipeline, bool, std::string_view)> later) {
        return build(gpu, most, recipe->program(recipe->parts), recipe->transparent, recipe->bothSides, std::move(later));
    };
    const bool optional = upscaleCameras && upscaleCameras->creating;
    const bool behind = program.behind;
    if (!optional) result.state->now = [make] { return make({}); };
    const auto compiler = upscaleCameras ? gpu.programQueue() : std::shared_ptr<ProgramQueue>{};
    // The queue holds this, so it must not hold the queue.
    const auto finish = [pending = pending, idle = std::weak_ptr(idle), compiler, counted](const std::shared_ptr<Prepared::State>& state,
                                                                                           bool waits) {
        if (counted && --*pending == 0 && compiler)
            compiler->resume();
        state->done = true;
        for (auto& next : std::exchange(state->then, {}))
            next();
        if (waits && compiler)
            compiler->done();
        else if (const auto queue = idle.lock()) {
            if (waits) queue->busy = false;
            if (!*pending) queue->next();
        }
    };
    // The whole program stands in for a version without some parts. Nothing stands in for the whole one.
    const bool replaced = recipe->camera() && recipe->parts != ~0u && recipe->parts != (gpu::detail::PART_ALL | wholeAir);
    const WGPUShaderModule shaded = (program.fragment ? program.fragment : program.vertex).Get();
    const auto known = refusals->shaders.find(shaded);
    const auto shader = known == refusals->shaders.end() ? Refusals::Shader{"a shader of the scene", std::hash<const void*>{}(shaded)} : known->second;
    const unsigned effectiveParts = recipe->parts == ~0u || recipe->collects
                                        ? recipe->parts
                                        : (recipe->parts & ~gpu::detail::PART_CLUSTERS);
    const Refusals::Key key{shader.text, effectiveParts};
    const auto makeTask = [](const auto& fn, std::shared_ptr<Prepared::State> state) -> std::function<void()> {
        return [fn, state = std::move(state)] { fn(state, true); };
    };
    const auto run = [make, finish, makeTask, refusals = refusals, compiler, replaced, optional, behind, shader, key](
                         this const auto& self, const std::shared_ptr<Prepared::State>& state, bool waits) -> void {
        if (state->pipeline) // It was needed sooner and made on the spot.
            return finish(state, waits);
        if (replaced) { // The whole ones differ in more than this key.
            if (const auto said = refusals->programs.find(key); said != refusals->programs.end()) {
                state->refused = said->second.why;
                return finish(state, waits);
            }
            auto& going = refusals->going[key];
            if (const auto first = going.lock(); first && first != state && !first->done) {
                if (waits && compiler) compiler->done();
                first->then.push_back([self, makeTask, state, compiler, waits] {
                    if (compiler) compiler->add(makeTask(self, state), false);
                    else self(state, waits);
                });
                return;
            }
            going = state;
        }
        make([finish, refusals, replaced, optional, behind, shader, key, state, waits](
                 RenderPipeline made, bool refused, std::string_view why) {
            if (!state->pipeline)
                state->pipeline = std::move(made);
            if (behind && !state->pipeline)
                state->refused = "The graphics driver refused " + shader.name + ": " + std::string(why.substr(0, std::min(why.find('\n'), std::size_t(300))));
            else if ((refused || optional) && !state->pipeline) {
                state->refused = optional
                    ? "The graphics driver refused " + shader.name +
                          (why.empty() ? "; the ordinary camera draws instead"
                                       : ": " + std::string(why.substr(0, std::min(why.find('\n'), std::size_t(300)))))
                    : replaced ? "The graphics driver refused a short version of " + shader.name +
                                      ". A fuller one draws instead: the picture is right, and slower"
                               : "The graphics driver refused " + shader.name +
                                      ", and no fuller one can draw instead. Its surfaces may be missing. The graphics card still works";
                if (!optional && refusals->programs.try_emplace(key, state->refused, replaced).second)
                    render::writeLog(replaced ? render::LogLevel::warning : render::LogLevel::error, "gpu",
                                     state->refused + ". The driver says: " + std::string(why.substr(0, std::min(why.find('\n'), std::size_t(300)))));
            }
            finish(state, waits);
        });
    };
    const bool high = behind || (optional && (!replaced || upscaleCameras->urgent));
    if (!begin) {
        // The state holds this, so it must not hold the state.
        result.state->start = [run, makeTask, counted, high, pending = pending, idle = std::weak_ptr(idle), compiler, weak = std::weak_ptr(result.state)] {
            const auto state = weak.lock();
            if (!state) return;
            if (counted) {
                ++*pending;
                if (compiler) compiler->pause();
                run(state, false);
            } else if (compiler) {
                compiler->add(makeTask(run, state), high);
            } else if (const auto queue = idle.lock(); queue && *pending) {
                queue->waiting.push_back(makeTask(run, state));
            } else {
                run(state, false);
            }
        };
        if (rasterDeferred) rasterPrograms->push_back(result);
        return result;
    }
    if (counted) {
        ++*pending;
        if (compiler) compiler->pause();
    }
    if (counted && after && !after->state->done)
        after->state->then.push_back([run, state = result.state] { run(state, false); });
    else if (!counted && compiler)
        compiler->add(makeTask(run, result.state), high);
    else if (!counted && *pending)
        idle->waiting.push_back(makeTask(run, result.state));
    else
        run(result.state, false);
    return result;
}

Sides ScenePass::spare(const Program& program, std::array<bool, 2> sides) const {
    Sides made;
    for (unsigned side = 0; side < 2; ++side)
        if (sides[side])
            made[side] = pipeline(program, false, side == 1, false);
    return made;
}

Sides ScenePass::pipelines(const Program& program, bool blend, Counted counted, const Prepared* after) const {
    auto one = pipeline(program, blend, false, counted[0], after, counted[0] || !onlyCounted);
    auto both = pipeline(program, blend, true, counted[1], counted[0] ? &one : after, counted[1] || !onlyCounted);
    return {std::move(one), std::move(both)};
}

Sides ScenePass::asleep(const Program& program) const {
    return {pipeline(program, false, false, false, nullptr, false), pipeline(program, false, true, false, nullptr, false)};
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

Buffer ScenePass::buffer(BufferUsage type, size_t bytes, const void* data, const char* what, size_t storageBytes) const {
    if (!bytes || bytes % 4 != 0 || (type == BufferUsage::Uniform && bytes > limits.maxUniformBufferBindingSize))
        throw std::invalid_argument("Invalid WebGPU buffer size");
    const bool bound = (type & BufferUsage::Storage) != BufferUsage::None;
    if (storageBytes) {
        if (!bound || storageBytes > bytes || storageBytes % 4)
            throw std::invalid_argument("Invalid WebGPU storage range");
        gpu::detail::requireBuffer(storageBytes, limits.maxStorageBufferBindingSize, what);
    }
    gpu::detail::requireBuffer(bytes, bound && !storageBytes ? std::min(limits.maxBufferSize, limits.maxStorageBufferBindingSize)
                                                            : limits.maxBufferSize, what);
    BufferDescriptor desc{.label = what, .usage = type | BufferUsage::CopyDst, .size = bytes};
    auto buf = gpu.CreateBuffer(&desc);
    if (!buf)
        throw std::runtime_error("WebGPU could not allocate a scene buffer");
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
    if (!tex)
        throw std::runtime_error("WebGPU could not allocate a scene texture");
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
                                                std::span<const std::span<const unsigned>> arrays, size_t poseBytes) {
    if (maps.empty() || maps.size() != scene.materials.size() || !materials.empty())
        throw std::invalid_argument("Invalid material bindings");
    for (const auto& d : draws)
        if (d.material >= maps.size() || d.indexCount % 3 || d.firstIndex > triangles.size() ||
            d.indexCount > triangles.size() - d.firstIndex)
            throw std::invalid_argument("Invalid indexed triangle range or material");
    // A later edit copies these into larger buffers on the device.
    const auto writable = poseBytes ? BufferUsage::Storage : BufferUsage::None;
    vertices = buffer(BufferUsage::Vertex | BufferUsage::CopySrc | writable, scene.vertices.size() * sizeof(Vertex),
                      scene.vertices.data(), "Scene vertices", poseBytes);
    indices = buffer(BufferUsage::Index | BufferUsage::CopySrc, indexCount * sizeof(uint32_t), triangles.data(), "Scene indices");
    vertexCount = scene.vertices.size();
    vertexCapacity = vertices.GetSize();
    if (bakedLight) {
        gpu::detail::requireBuffer(uint64_t(vertexCount) * sizeof(render::BakedLight), limits.maxBufferSize, "Baked light");
        baked = buffer(BufferUsage::Vertex | BufferUsage::CopySrc, vertexCount * sizeof(render::BakedLight), nullptr, "Baked light");
        render::detail::writeBaked(scene, 0, vertexCount, [&](size_t first, std::span<const render::BakedLight> data) {
            queue.WriteBuffer(baked, uint64_t(first) * sizeof(render::BakedLight), data.data(), data.size_bytes());
        });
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
            textureInfo[id] = {item.byteCount(), ready.bytes.size(), item.format, ready.format,
                               render::isBlockFormat(ready.format), transcoded};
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
static std::vector<uint32_t> drawNumbers(size_t count) {
    const auto rows = std::bit_ceil(std::max<uint64_t>(count, 64));
    if (rows > std::numeric_limits<size_t>::max() / sizeof(uint32_t))
        throw std::length_error("Scene draw numbers exceed addressable memory");
    std::vector<uint32_t> all(static_cast<size_t>(rows));
    std::iota(all.begin(), all.end(), 0u);
    return all;
}

void ScenePass::number(size_t count) {
    if (numbers && numbers.GetSize() >= uint64_t(count) * sizeof(uint32_t))
        return;
    const auto all = drawNumbers(count);
    gpu.replace(numbers, buffer(BufferUsage::Vertex, all.size() * sizeof(uint32_t), all.data(), "Draw numbers"));
}

ScenePass::Growth ScenePass::edit(const render::Scene& scene, const render::SceneEdit& change,
                                  std::span<const MaterialMaps> before, std::span<const MaterialMaps> after,
                                  std::vector<TextureView>& views) {
    if (materials.empty() || before.size() != materials.size() || after.size() != scene.materials.size())
        throw std::invalid_argument("Invalid material bindings");
    const st::Edit patch(scene, change, {vertexCount, indexCount, draws.size(), materials.size(), views.size()});
    for (const auto id : change.textures) {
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
    std::vector<std::pair<size_t, BindGroup>> groups;
    for (size_t i = 0; i < after.size(); ++i) {
        if (!patch.dirty(i, before, after[i]))
            continue;
        for (const auto id : after[i])
            if (!patch.replaced(id) && !views[id])
                throw std::invalid_argument("Material binding requires a 2D texture");
        groups.emplace_back(i, BindGroup{});
    }
    const uint64_t most = limits.maxBufferSize & ~3ull;
    gpu::detail::requireBuffer(patch.vertexBytes, most, "Scene vertices");
    gpu::detail::requireBuffer(patch.indexBytes, most, "Scene indices");
    const uint64_t bakedBytes = uint64_t(scene.vertices.size()) * sizeof(render::BakedLight);
    if (baked) {
        (void)scene.bakedCount();
        gpu::detail::requireBuffer(bakedBytes, most, "Baked light");
    }
    const st::Uploads updates(patch, baked ? sizeof(render::BakedLight) : 0);
    const uint64_t instanceLimit = std::min<uint64_t>({most, limits.maxStorageBufferBindingSize,
                                                       std::numeric_limits<size_t>::max()}) / sizeof(render::Instance);
    const uint64_t wanted = uint64_t(scene.draws.size()) + spareInstances;
    if (wanted > instanceLimit)
        throw std::length_error("Scene draws need " + std::to_string(wanted) + " instances. This WebGPU device allows " +
                                std::to_string(instanceLimit) + " (maxStorageBufferBindingSize)");

    // Prepare everything that can fail before submitting copies or writing any live buffer.
    // A claimed spare still belongs to the pool until publication. Its next use rewrites all levels.
    struct Replacement {
        Image image;
        TextureSlot info;
        bool reused = false;
    };
    struct Pending {
        Buffer vertices, indices, baked, instances, numbers;
        std::unordered_map<unsigned, Replacement> images;
        ~Pending() {
            for (auto* buffer : {&vertices, &indices, &baked, &instances, &numbers})
                if (*buffer)
                    buffer->Destroy();
            for (auto& [id, item] : images)
                if (!item.reused && item.image.texture)
                    item.image.texture.Destroy();
        }
    } next;
    // Keep the accepted table valid even if the host reallocated its arrays
    // and a later replacement allocation fails.
    publishedDraws.reserve(scene.draws.size());
    draws = publishedDraws;
    materials.reserve(after.size());
    if (!change.textures.empty()) {
        views.reserve(scene.textures.size());
        textureInfo.reserve(scene.textures.size());
        sceneTextures.reserve(scene.textures.size());
        spareImages.reserve(spareImages.size() + change.textures.size());
        next.images.reserve(change.textures.size());
    }

    Growth result;
    CommandEncoder encoder;
    const auto allocation = [](const Buffer& buffer) {
        return st::Allocation{reinterpret_cast<std::uintptr_t>(buffer.Get()), buffer ? buffer.GetSize() : 0};
    };
    const auto grow = [&](const Buffer& held, uint64_t capacity, uint64_t used, uint64_t need, BufferUsage type,
                          const char* label, Buffer& candidate) {
        const auto plan = st::growth(used, need, capacity);
        if (plan.replace) {
            const BufferDescriptor desc{.label = label, .usage = type | BufferUsage::CopySrc | BufferUsage::CopyDst,
                                        .size = std::min(std::bit_ceil(need), most)};
            candidate = gpu.CreateBuffer(&desc);
            if (!candidate)
                throw std::runtime_error("WebGPU could not allocate a scene buffer");
            result.retiring += capacity;
            result.grew = true;
        }
        if (const auto prefix = plan.prefix(allocation(held), allocation(candidate))) {
            if (!encoder)
                encoder = gpu.CreateCommandEncoder();
            if (!encoder)
                throw std::runtime_error("WebGPU could not create a scene copy encoder");
            encoder.CopyBufferToBuffer(held, 0, candidate, 0, prefix);
        }
    };
    grow(vertices, vertexCapacity, uint64_t(vertexCount) * sizeof(Vertex), patch.vertexBytes,
         BufferUsage::Vertex, "Scene vertices", next.vertices);
    grow(indices, indexCapacity, uint64_t(indexCount) * sizeof(uint32_t), patch.indexBytes,
         BufferUsage::Index, "Scene indices", next.indices);
    if (baked)
        grow(baked, bakedCapacity, uint64_t(vertexCount) * sizeof(render::BakedLight), bakedBytes,
             BufferUsage::Vertex, "Baked light", next.baked);
    if (wanted > instanceCapacity) {
        const size_t count = size_t(std::min(std::bit_ceil(wanted), instanceLimit));
        next.instances = buffer(BufferUsage::Storage, sizeof(render::Instance) * count, nullptr, "Scene draws");
    }
    if (!numbers || numbers.GetSize() < uint64_t(scene.draws.size()) * sizeof(uint32_t)) {
        const auto all = drawNumbers(scene.draws.size());
        next.numbers = buffer(BufferUsage::Vertex, all.size() * sizeof(uint32_t), all.data(), "Draw numbers");
    }

    std::vector<bool> claimed(change.textures.empty() ? 0 : spareImages.size());
    for (const auto id : change.textures) {
        const auto& src = scene.textures[id];
        const auto resolved = gpu::detail::resolveTexture(src, compression, "WebGPU Pipeline::edit");
        const auto& ready = resolved.texture();
        auto& item = next.images[id];
        const auto fmt = format(ready.format);
        for (size_t i = 0; i < claimed.size(); ++i) {
            const auto& spare = spareImages[i].texture;
            if (!claimed[i] && spare.GetWidth() == ready.width && spare.GetHeight() == ready.height &&
                spare.GetMipLevelCount() == ready.levels && spare.GetFormat() == fmt) {
                claimed[i] = item.reused = true;
                item.image = {spare, spare.CreateView()};
                break;
            }
        }
        if (!item.reused)
            item.image = image({ready.width, ready.height, 1}, fmt, TextureUsage::TextureBinding | TextureUsage::CopyDst,
                               "Textures", ready.levels);
        if (!item.image.view)
            throw std::runtime_error("WebGPU could not create a scene texture view");
        upload(item.image.texture, ready, 0);
        item.info = {src.byteCount(), ready.bytes.size(), src.format, ready.format,
                     render::isBlockFormat(ready.format), resolved.transcoded};
        result.uploaded += ready.bytes.size();
    }
    const auto view = [&](unsigned id) -> const TextureView& {
        return patch.replaced(id) ? next.images.at(id).image.view : views[id];
    };
    for (auto& [i, maps] : groups) {
        const auto& ids = after[i];
        maps = group(materialLayout, {bind(0, view(ids[0])), bind(1, view(ids[1])), bind(2, view(ids[2]))});
        if (!maps)
            throw std::runtime_error("WebGPU could not create a material bind group");
    }
    if (encoder) {
        const auto commands = encoder.Finish();
        if (!commands)
            throw std::runtime_error("WebGPU could not finish scene copies");
        queue.Submit(1, &commands);
    }

    // The queue retains each old buffer through its prefix copy. Later patch writes win.
    const auto publish = [](Buffer& held, Buffer& candidate, uint64_t& capacity) {
        if (candidate) {
            auto old = std::exchange(held, std::move(candidate));
            capacity = held.GetSize();
            old.Destroy();
        }
    };
    publish(vertices, next.vertices, vertexCapacity);
    publish(indices, next.indices, indexCapacity);
    publish(baked, next.baked, bakedCapacity);
    if (next.instances) {
        instanceCapacity = size_t(next.instances.GetSize() / sizeof(render::Instance));
        gpu.replace(instances, std::move(next.instances));
        result.instances = true;
    }
    if (next.numbers)
        gpu.replace(numbers, std::move(next.numbers));
    updates.vertices.each([&](auto r, gpu::rhi::CopyRegion region) {
        queue.WriteBuffer(vertices, region.destination, scene.vertices.data() + r.first, size_t(region.bytes));
        if (baked)
            render::detail::writeBaked(scene, r.first, r.count, [&](size_t first, std::span<const render::BakedLight> data) {
                queue.WriteBuffer(baked, uint64_t(first) * sizeof(render::BakedLight), data.data(), data.size_bytes());
            });
    });
    updates.indices.each([&](auto r, gpu::rhi::CopyRegion region) {
        queue.WriteBuffer(indices, region.destination, scene.indices.data() + r.first, size_t(region.bytes));
    });
    result.uploaded += updates.bytes;

    if (!claimed.empty()) {
        size_t kept = 0;
        for (size_t i = 0; i < claimed.size(); ++i)
            if (!claimed[i]) {
                if (kept != i)
                    spareImages[kept] = std::move(spareImages[i]);
                ++kept;
            }
        spareImages.resize(kept);
    }
    views.resize(scene.textures.size());
    textureInfo.resize(scene.textures.size());
    sceneTextures.resize(scene.textures.size());
    for (const auto id : change.textures) {
        auto& item = next.images.at(id);
        if (sceneTextures[id])
            spareImages.push_back({std::move(sceneTextures[id]), textureInfo[id].gpuBytes});
        views[id] = std::move(item.image.view);
        sceneTextures[id] = std::move(item.image.texture);
        textureInfo[id] = item.info;
    }
    materials.resize(after.size());
    for (auto& [i, maps] : groups)
        materials[i].maps = std::move(maps);
    for (size_t i = 0; i < after.size(); ++i)
        materials[i].doubleSided = scene.materials[i].doubleSided;
    const bool streams = change.levelsOnly || (!spareImages.empty() &&
        std::ranges::any_of(scene.textures, [](const auto& t) { return t.finer != nullptr; }));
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
    publishedDraws.assign(scene.draws.begin(), scene.draws.end());
    draws = publishedDraws;
    instanceRuns = scene.instanceRuns;
    indexCount = scene.indices.size();
    vertexCount = scene.vertices.size();
    return result;
}

void ScenePass::writeFrame(std::span<const std::byte> uniforms, std::span<const render::Instance> items) {
    if (uniforms.size() != uniformSize || items.size() < draws.size() || items.size() > instanceCapacity)
        throw std::invalid_argument("Unexpected frame buffer size");
    queue.WriteBuffer(frame, 0, uniforms.data(), uniforms.size_bytes());
    queue.WriteBuffer(instances, 0, items.data(), items.size_bytes());
}

gpu::ProgramState ScenePass::programs() const {
    gpu::ProgramState state{.compiling = *pending, .refused = unsigned(refusals->programs.size())};
    for (const auto& [key, said] : refusals->programs) {
        state.missing += !said.replaced;
        if (state.reason.empty() || (!said.replaced && state.missing == 1))
            state.reason = said.why;
    }
    return state;
}

void ScenePass::draw(const RenderPassEncoder& pass, std::span<const unsigned> ids, const Sides& pipelineSet,
                     gpu::FrameStats::Pass* stats, const Beside& beside, std::span<const render::Draw> ranges, const Buffer* split) const {
    const auto from = sources(split);
    SceneRecorder to(pass, from);
    draw(to, ids, pipelineSet, stats, beside, ranges);
}
DrawSources ScenePass::sources(const Buffer* split) const {
    // Only camera programs read the numbers and the baked light.
    return {&vertices, split && *split ? split : &indices, &numbers, baked ? &baked : nullptr,
            &showing.listed, &showing.counted, &showing.arguments,
            &collected.indices, &collected.arguments, &collected.corners};
}
gpu::passes::GatheredDraws ScenePass::gathering() const { return {collected.now, collected.bins, collected.argumentBytes, own, stand}; }
void ScenePass::draw(SceneRecorder& to, std::span<const unsigned> ids, const Sides& pipelineSet, gpu::FrameStats::Pass* stats,
                     const Beside& beside, std::span<const render::Draw> ranges) const {
    const auto gathered = gathering();
    Chosen programs{&pipelineSet, beside};
    gpu::passes::record(to, {!ranges.empty() ? ranges : !chosen.empty() ? chosen : draws, instanceRuns, showing.plan, stats, &gathered}, ids,
                        [&](unsigned material, bool collects, auto& bound) { surfaceOf(programs, material, collects, bound); });
}
void ScenePass::surfaceOf(Chosen& programs, unsigned material, bool collects, gpu::rhi::Surface<SceneRecorder>& bound) const {
    const auto& m = materials.at(material);
    const unsigned side = m.doubleSided ? 1 : 0;
    if (!programs.of[side])
        programs.of[side] = &layered((*programs.sides)[side]);
    const auto& program = *programs.of[side];
    if (!program || program.refused(collects)) // The driver does not take the program of these.
        return;
    const auto& [lobes, terrain, pictures] = programs.beside;
    bound = {collects ? &program.collecting() : &static_cast<const RenderPipeline&>(program),
             {&m.maps, lobes                           ? &m.lobes
                       : collects && program.blank ? &collected.none
                       : terrain                   ? &terrain->group(material)
                                                   : pictures}};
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
