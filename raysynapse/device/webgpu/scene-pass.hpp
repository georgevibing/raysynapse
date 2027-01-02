#pragma once

#include "own.hpp"
#include "../clusters.hpp"
#include "../device.hpp"
#include "../frame-stats.hpp"
#include "../hidden.hpp"
#include "../transport.hpp"
#include "../../render/bindings.hpp"
#include "../../render/frame.hpp"
#include <webgpu/webgpu_cpp.h>
#include <array>
#include <deque>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace raysynapse::gpu::rhi {
template<class To> struct Surface; // draws.hpp
}
namespace raysynapse::gpu::passes {
struct GatheredDraws; // scene-draws.hpp
}
namespace raysynapse::webgpu {
constexpr auto HDR = wgpu::TextureFormat::RGBA16Float;
constexpr auto VELOCITY = wgpu::TextureFormat::RG16Float;
constexpr auto DEPTH = wgpu::TextureFormat::Depth32Float;
constexpr auto OUTPUT = wgpu::TextureFormat::BGRA8Unorm;
constexpr auto ATTACH = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding;
constexpr auto FRAGMENT = wgpu::ShaderStage::Fragment;
constexpr auto BOTH = FRAGMENT | wgpu::ShaderStage::Vertex;

struct Image {
    wgpu::Texture texture;
    wgpu::TextureView view;
};
struct SurfaceMaterial {
    wgpu::BindGroup maps;
    bool doubleSided;
    wgpu::BindGroup lobes; // Quality::lobes: packed or independent maps, group 2.
};
struct Program;
// A render pipeline compiled asynchronously by the browser, so the page stays responsive and
// several compile in parallel. Reading one that is not ready compiles it synchronously, which
// blocks the page. ScenePass::compiling() counts the pending ones.
class Prepared {
  public:
    Prepared() = default;
    explicit operator bool() const { return bool(state); }
    // True when compilation has finished, so reading it does not block the page.
    [[nodiscard]] bool ready() const { return state && state->pipeline && (!collects || collects->pipeline || collects->sleeps()); }
    [[nodiscard]] bool sleeping() const { return state && state->sleeps(); }
    // True when the driver rejected the program and no fallback exists. Its surfaces cannot be drawn.
    [[nodiscard]] bool refused(bool collecting = false) const {
        const auto& of = collecting ? collects : state;
        return of && !of->pipeline && !of->refused.empty();
    }
    [[nodiscard]] std::string fault() const { return state ? state->refused : std::string(); }
    // Starts compilation of a program that was deferred until its first use.
    void want() const {
        for (const auto& each : {state, collects})
            if (each && each->start && !each->pipeline) {
                if (!each->sleeps())
                    std::exchange(each->start, {})();
                else if (!std::exchange(each->wanted, true))
                    each->doze.lock()->wanted.push_back(each);
            }
    }
    operator const wgpu::RenderPipeline&() const { return get(state); }
    // Quality::virtualGeometry: the variant that draws the clusters collected by the GPU.
    const wgpu::RenderPipeline& collecting() const {
        if (!collects)
            throw std::logic_error("This program cannot draw collected clusters");
        return get(collects);
    }

  private:
    friend class ScenePass;
    friend struct Refusals;
    struct State;
    // Programs of Quality::virtualGeometry are deferred until a scene has clusters.
    struct Doze {
        bool awake = false;
        std::vector<std::shared_ptr<State>> wanted; // Programs to start, and then those still compiling.
    };
    struct State {
        wgpu::RenderPipeline pipeline;
        std::function<wgpu::RenderPipeline()> now;
        std::function<void()> start; // Start function of a deferred program, set until want().
        std::vector<std::function<void()>> then; // Programs started after this one: its other side, or the next version.
        bool done = false;                       // Compilation finished or failed.
        std::string refused;                     // Error of the driver when it rejected the program.
        std::shared_ptr<const Program> recipe;   // Description it was created from, for ScenePass::layered.
        std::map<unsigned, std::shared_ptr<Prepared>> layers; // Keyed by their parts.
        std::shared_ptr<Prepared> upscale; // Optional camera-only mip bias; absent unless explicitly prepared.
        std::weak_ptr<Doze> doze; // The Doze that owns this state. It is owned by the ScenePass.
        bool wanted = false;
        bool upscalePrewarm = false;
        bool upscaleDemanded = false;
        [[nodiscard]] bool sleeps() const {
            const auto of = doze.lock();
            return of && !of->awake;
        }
    };
    static const wgpu::RenderPipeline& get(const std::shared_ptr<State>& of) {
        if (!of->pipeline && !of->refused.empty()) // Retrying synchronously would lose the device.
            throw std::runtime_error(of->refused);
        if (!of->pipeline)
            of->pipeline = of->now();
        return of->pipeline;
    }
    std::shared_ptr<State> state;
    std::shared_ptr<State> collects; // Variant for ScenePass::Collected.
    bool blank = false;              // Its group 2 is empty.
};
using Sides = std::array<Prepared, 2>;

// Programs rejected by the driver, keyed by shader text and parts. A rejected version is not requested again from any
// camera or side, because the driver's compiler may have crashed on it. A changed shader is tried again.
struct Refusals {
    using Key = std::pair<std::size_t, unsigned>;
    struct Shader {
        std::string name; // Name of its file.
        std::size_t text;
    };
    struct Said {
        std::string why;
        bool replaced; // A general program draws instead.
    };
    std::map<Key, Said> programs;
    std::map<Key, std::weak_ptr<Prepared::State>> going; // Programs being compiled. Another request with the same key waits for the result.
    std::map<WGPUShaderModule, Shader> shaders;
};

// One camera program in versions without the code a frame does not use. The general program is
// prepared immediately. The browser compiles another version in the background when a frame first
// requests it, and the general program draws the same image until it is ready. With `wait` the
// version is compiled synchronously, see Config::repeatable. Each version has a one-sided and a
// two-sided program, created when a frame first draws such a surface, so a material that changes
// at run time gets its own.
class Versions {
  public:
    using Drawn = std::array<bool, 2>; // One-sided and two-sided.
    // Without `prepare` there is no general program to fall back to, and only ready() may be called.
    Versions(std::function<Sides(unsigned, Drawn)> create, bool wait, bool prepare = true)
        : make(std::move(create)), wait(wait) {
        if (prepare)
            made[ALL] = {make(ALL, {true, true}), {true, true}};
    }
    const Sides& whole() const { return made.at(ALL).sides; }
    // `drawn`: the surface sides to draw. `soon`: parts a later frame may need immediately, compiled in advance.
    const Sides& pick(unsigned parts, Drawn drawn, unsigned soon = 0) {
        const auto* version = ready(parts, drawn, soon);
        return version ? *version : whole();
    }
    template <class Ready>
    const Sides& pick(unsigned parts, Drawn drawn, unsigned soon, Ready&& usable) {
        const auto* version = ready(parts, drawn, soon, usable);
        return version ? *version : whole();
    }
    // Returns the version, or null while it compiles. It contains only the drawn sides. While the version with
    // lightning compiles, the one without it is used, because a flash is too short for the difference to be noticed.
    const Sides* ready(unsigned parts, Drawn drawn, unsigned soon = 0) {
        return ready(parts, drawn, soon, [this](const Prepared& program) { return wait || program.ready(); });
    }
    template <class Ready>
    const Sides* ready(unsigned parts, Drawn drawn, unsigned soon, Ready&& usable) {
        auto& version = made[parts];
        const Drawn missing{drawn[0] && !version.made[0], drawn[1] && !version.made[1]};
        if (missing[0] || missing[1]) {
            auto added = make(parts, missing);
            for (unsigned side = 0; side < 2; ++side)
                if (missing[side]) {
                    version.sides[side] = std::move(added[side]);
                    version.made[side] = true;
                }
        }
        const auto done = [&](unsigned side) { return !drawn[side] || usable(version.sides[side]); };
        // A custom readiness rule may start an asynchronous variant. Ask both
        // drawn sides even while the first one is still being prepared.
        const bool first = done(0), second = done(1);
        const bool here = first && second;
        if (here && (soon & ~parts))
            (void)ready(parts | soon, drawn, 0, usable);
        if (!here && (parts & gpu::detail::PART_FLASH))
            return ready(parts & ~gpu::detail::PART_FLASH, drawn, 0, usable);
        return here ? &version.sides : nullptr;
    }

  private:
    static constexpr unsigned ALL = gpu::detail::PART_ALL;
    std::function<Sides(unsigned, Drawn)> make;
    struct Version {
        Sides sides;
        Drawn made{};
    };
    std::map<unsigned, Version> made; // Keyed by parts.
    bool wait;
};
using render::MaterialMaps;

// Blend states.
namespace mixes {
using Op = wgpu::BlendOperation;
using By = wgpu::BlendFactor;
inline constexpr wgpu::BlendState over{{Op::Add, By::SrcAlpha, By::OneMinusSrcAlpha}, {Op::Add, By::One, By::OneMinusSrcAlpha}};
inline constexpr wgpu::BlendState covered{{Op::Add, By::One, By::OneMinusSrcAlpha}, {Op::Add, By::One, By::OneMinusSrcAlpha}}; // Premultiplied source.
inline constexpr wgpu::BlendState bands{{Op::Add, By::One, By::Zero}, {Op::Add, By::One, By::OneMinusSrcAlpha}};
inline constexpr wgpu::BlendState forget{{Op::Add, By::Zero, By::Zero}, {Op::Add, By::Zero, By::One}};
inline constexpr wgpu::BlendState count{{Op::Add, By::One, By::One}, {Op::Add, By::One, By::Zero}};
inline constexpr wgpu::BlendState sum{{Op::Add, By::One, By::One}, {Op::Add, By::One, By::One}};
inline constexpr wgpu::BlendState most{{Op::Max, By::One, By::One}, {Op::Max, By::One, By::One}};
inline constexpr wgpu::BlendState through{{Op::Add, By::One, By::SrcAlpha}, {Op::Add, By::Zero, By::SrcAlpha}}; // Source alpha is the transmittance.
} // namespace mixes

// Description of a WebGPU render pipeline. It owns its parts, because compilation can be deferred or repeated for
// another version.
struct Program {
    struct Target {
        wgpu::TextureFormat format{};
        std::optional<wgpu::BlendState> mix{};
        wgpu::ColorWriteMask writes = wgpu::ColorWriteMask::All;
    };
    struct Depth {
        wgpu::CompareFunction test = wgpu::CompareFunction::LessEqual;
        bool writes = true;
        bool marks = false; // Writes the stencil reference together with the depth, for passes/outline.hpp.
    };
    wgpu::PipelineLayout layout;
    wgpu::ShaderModule vertex, fragment; // Without a fragment module only depth is written.
    std::vector<Target> targets;
    std::string vs = "vsMain", ps = "psMain";
    std::optional<Depth> depth = Depth{}; // Empty for a full-screen program without a mesh.
    bool numbers = false, baked = false, widths = false; // Additional vertex streams. See ScenePass::Stream.
    bool strip = false;
    bool bothSides = false;                              // Set by ScenePass::pipelines and related functions.
    unsigned samples = 1, mask = ~0u;
    bool over = false;     // Blended over the image. The upscaler masks are derived from it.
    bool emits = false;    // For blended programs: emission does not fade with alpha.
    bool collects = false; // Fetches its vertices from the collected clusters. See ScenePass::Collected.
    struct { // Differences of the collected variant. Empty without a vertex module.
        wgpu::PipelineLayout layout;
        wgpu::ShaderModule vertex;
        bool blank = false; // Group 2 is empty.
    } gathers;
    bool behind = false;   // Compiled after the programs of the first image. Callers must check that it is ready.
    unsigned parts = ~0u;  // Parts of a camera program: detail::CameraPart. All by default.
    // True when it shades surfaces for the camera. The reflection pass records these itself.
    [[nodiscard]] bool camera() const {
        return ps == "psScene" && !counts() && (parts == ~0u || !(parts & gpu::detail::PART_SURFACE));
    }
    [[nodiscard]] bool counts() const { return depth && depth->test == wgpu::CompareFunction::Always; } // Counts the layers per pixel.
};

wgpu::BindGroupLayoutEntry uniform(unsigned id, wgpu::ShaderStage stage);
wgpu::BindGroupLayoutEntry storage(unsigned id, wgpu::ShaderStage stage);
wgpu::BindGroupLayoutEntry sampler(unsigned id, bool comparison = false);
wgpu::BindGroupLayoutEntry sampled(unsigned id, bool depth = false, bool array = false);
wgpu::BindGroupEntry bind(unsigned id, const wgpu::TextureView& view);
wgpu::BindGroupEntry bind(unsigned id, const wgpu::Buffer& buffer);
wgpu::BindGroupEntry bind(unsigned id, const wgpu::Sampler& sample);
wgpu::RenderPassColorAttachment attachment(const wgpu::TextureView& view, bool load = false);

struct DrawSources; // draws.hpp
class SceneRecorder;
template<class Places, class Looks, class Lends> class SceneView; // scene-view.hpp
class TerrainLayerSet;
// Additional bindings of one run of draws beside the material maps. At most one is set.
struct Beside {
    bool lobes = false;
    const TerrainLayerSet* terrain = nullptr;
    const wgpu::BindGroup* pictures = nullptr;
};

// The public forward renderer and hosts with custom passes use the same
// surface, scene resources and draw encoder. The published draw table is
// small. The host retains the much larger triangle array for wire inspection.
class ScenePass {
  public:
    struct Corners { // Cluster buffers read by the vertex programs.
        wgpu::Buffer drawn, tree;
    };
    // Render pipelines the browser has not finished compiling.
    unsigned compiling() const { return *pending; }
    // Collect only the normal startup programs of an inactive raster profile.
    // Their owned recipes sleep until the profile is requested.
    void deferRasterPrograms(std::vector<Prepared>* into) { rasterPrograms = into; }
    // Programs rejected by the driver.
    gpu::ProgramState programs() const;
    gpu::TextureStats textureStats() const noexcept {
        gpu::TextureStats out;
        out.count = static_cast<std::uint32_t>(textureInfo.size());
        out.support = compression;
        out.preferredFormat = render::selectCompressionFormat(compression, false);
        out.fallbackReason = render::compressionFallbackReason(compression);
        out.anisotropy = gpu.anisotropy;
        for (const auto& info : textureInfo) {
            out.sourceBytes += info.sourceBytes;
            out.gpuBytes += info.gpuBytes;
            out.compressedCount += info.compressed ? 1u : 0u;
            out.transcodedCount += info.transcoded ? 1u : 0u;
            const auto bit = static_cast<std::uint32_t>(info.gpuFormat);
            if (bit < 32u)
                out.uploadedMask |= (1u << bit);
        }
        return out;
    }
    [[nodiscard]] auto formats() const noexcept { return textureInfo | std::views::transform(&TextureSlot::gpuFormat); } // Formats as uploaded.
    [[nodiscard]] render::CompressionSupport compressionSupport() const noexcept { return compression; }
    std::string adapterName() const {
        wgpu::AdapterInfo info;
        if (gpu.GetAdapterInfo(&info) != wgpu::Status::Success)
            return "WebGPU";
        const std::string_view vendor = info.vendor, architecture = info.architecture;
        std::string label = "WebGPU";
        if (!vendor.empty())
            label.append(" ").append(vendor);
        if (!architecture.empty())
            label.append(" ").append(architecture);
        return label;
    }

  protected:
    ScenePass(const render::Scene& scene, std::string_view canvas, size_t frameBytes,
              size_t extraInstances = 0, bool forceUncompressed = false, unsigned anisotropy = 16);
    ~ScenePass() { gpu.close(); }
    ScenePass(const ScenePass&) = delete;
    ScenePass& operator=(const ScenePass&) = delete;

    Device gpu;
    unsigned wholeAir = 0; // See detail::wholeAir. Set before the first camera program is made.
    wgpu::Queue queue;
    wgpu::Instance instance;
    wgpu::Surface surface;
    wgpu::Extent3D size{};   // Size of the scene images.
    wgpu::Extent3D canvas{}; // Size of the canvas. A Pipeline can render at the previous size for several frames after a resize.
    Image depth;
    wgpu::Buffer vertices, indices, frame, instances;
    // Vertex streams of a camera program. Without baked light its slot holds the widths of thin draws.
    enum Stream : unsigned { NUMBERS = 1, BAKED = 2 };
    // Quality::bakedLight, set before uploadScene. Draws then bind Scene::baked too.
    bool bakedLight = false;
    wgpu::Buffer baked;
    wgpu::Sampler wrap;
    wgpu::BindGroupLayout materialLayout;

  private:
    std::vector<render::Draw> publishedDraws;

  protected:
    std::span<const render::Draw> draws;
    bool instanceRuns;
    std::vector<SurfaceMaterial> materials;

    bool configure(unsigned width, unsigned height, unsigned samples = 1);
    // Resizes only the canvas. Returns true when its size changed.
    bool place(unsigned width, unsigned height);
    // Reconfigure the canvas for 8-bit sRGB or an rgba16float canvas with extended tone
    // mapping. The canvas keeps its size.
    void encodeSurface(bool hdr);
    bool hdrSurface = false;
    wgpu::Texture acquire() const;
    void submit(const wgpu::CommandEncoder& encoder) const;
    // `what` starts the message when the device allows less: "Scene vertices need 296 MB."
    // Give storageBytes when only a subrange of a larger buffer is bound as storage.
    wgpu::Buffer buffer(wgpu::BufferUsage type, size_t bytes, const void* data = nullptr,
                        const char* what = "The buffers of a WebGPU scene", size_t storageBytes = 0) const;
    Image image(wgpu::Extent3D extent, wgpu::TextureFormat fmt, wgpu::TextureUsage usage, const char* name,
                unsigned mips = 1, unsigned samples = 1) const;
    wgpu::BindGroupLayout layout(std::initializer_list<wgpu::BindGroupLayoutEntry> entries) const;
    wgpu::BindGroupLayout layout(std::span<const wgpu::BindGroupLayoutEntry> entries) const;
    // Sampled texture bindings in a layout this pass created, for limit checks.
    [[nodiscard]] unsigned sampledTextures(const wgpu::BindGroupLayout& layout) const;
    mutable std::unordered_map<WGPUBindGroupLayout, unsigned> sampledCounts;
    // Storage buffers in each layout, for the same check.
    [[nodiscard]] unsigned storageBuffers(const wgpu::BindGroupLayout& layout) const;
    mutable std::unordered_map<WGPUBindGroupLayout, unsigned> storageCounts;
    wgpu::PipelineLayout pipelineLayout(std::initializer_list<wgpu::BindGroupLayout> layouts) const;
    wgpu::BindGroup group(const wgpu::BindGroupLayout& schema,
                          std::initializer_list<wgpu::BindGroupEntry> entries) const;

    // `invariant` makes the position output invariant, so that every pipeline computes identical positions for the same
    // vertex.
    wgpu::ShaderModule shader(const std::filesystem::path& directory, const char* name, bool invariant = false) const;
    wgpu::ShaderModule shaderModule(const char* name, std::string_view source) const;
    // True when the staged source of a program contains this identifier. The open sky and weather replace plain
    // programs with versions that have more bindings.
    static bool names(const std::filesystem::path& directory, const char* name, std::string_view word);
    // `after` starts compilation only once that program is ready, so that the browser finds the shared
    // shader in its cache. Without `counted` compilation starts when no counted program is pending, one at a time.
    // Without `begin` it starts at Prepared::want().
    Prepared pipeline(const Program& program, bool counted = true, const Prepared* after = nullptr, bool begin = true) const;
    using Counted = std::array<bool, 2>; // One-sided and two-sided.
    Sides pipelines(const Program& program, Counted counted = {true, true}, const Prepared* after = nullptr) const;
    // Another version of a program that can already draw, for the given sides. Not counted by compiling().
    Sides spare(const Program& program, std::array<bool, 2> sides) const;
    // Programs whose compilation starts at Prepared::want(), when a frame first needs them.
    Sides asleep(const Program& program) const;
    // The surface sides used by these draws: one-sided, two-sided.
    std::array<bool, 2> sidesOf(std::span<const unsigned> ids) const;
    bool onlyCounted = false; // Quality::fixedMaterials. pipelines() then starts only counted programs.
    enum class UpscaleCameraStatus { pending, ready, failed };
    // Call before creating camera pipelines, only for present Quality::upscale.
    // Once the separate group has loaded, prewarm the scene's used cameras on
    // the shared async queue without delaying the first picture.
    void enableUpscaleCameras();
    [[nodiscard]] bool hasUpscaleCameras() const { return bool(upscaleCameras); }
    void setUpscalePrewarm(bool enabled) { if (upscaleCameras) upscaleCameras->prewarm = enabled; }
    [[nodiscard]] UpscaleCameraStatus prepareUpscaleCameras(const std::filesystem::path& directory, std::string& error) const;
    // Retry a failed preparation only after an explicit request/size edit.
    // Pending or ready programs are untouched; steady frames never call this.
    void retryUpscaleCameras();
    void beginUpscaleCamera(bool active);
    // Mirrors ordinary Prepared readiness; starts only the requested biased
    // version. Versions keeps its existing whole-program fallback rule.
    [[nodiscard]] bool cameraReady(const Prepared& program) const;
    // The same for a version without some parts. While it compiles, the general program draws and samples probe light
    // at every pixel. With Config::repeatable it is compiled synchronously instead, as in a view without upscaling,
    // because waiting would reset the view's history.
    [[nodiscard]] bool versionReady(const Prepared& program, bool repeatable) const;
    [[nodiscard]] bool cameraPending() const;
    // The depth cutout program has an inline variant instead of a staged file.
    void upscaleDepthSource(const wgpu::ShaderModule& source);
    bool upscaleCamera = false;

    // Quality::virtualGeometry: the clusters the GPU collected for one draw list. One draw per bin represents the
    // others, see gpu::clusters::Lists. Its program fetches the vertices from group 3.
    struct Collected {
        gpu::clusters::Current now;
        unsigned bins = 0; // Number of bins in the frame.
        std::uint64_t argumentBytes = 0;
        wgpu::Buffer indices, arguments;
        wgpu::BindGroup corners, none;
        std::array<WGPUBuffer, 3> from{}; // Buffers bound by `corners`, which keeps them alive.
    } collected;
    // Call before creating the first program with a collected variant. These variants are deferred until
    // wakeCollected() unless `awake`.
    void enableCollected(bool awake);
    // Layout of a program that fetches its own vertices from group 3. Without `third` group 2 is empty.
    [[nodiscard]] wgpu::PipelineLayout gatheringLayout(const wgpu::BindGroupLayout& first, const wgpu::BindGroupLayout& third) const;
    void wakeCollected();
    [[nodiscard]] bool collectedReady() const; // True when the requested variants have compiled.
    void bindCollected(const Corners& of, const wgpu::Buffer& pool, const wgpu::Buffer& indices, const wgpu::Buffer& arguments);

    // Quality::occlusionCulling: the draws of this view, the object lists of the plan, and the buffers in which the GPU
    // stores the remaining visible objects.
    struct Showing {
        gpu::hidden::Plan* plan = nullptr;
        wgpu::Buffer listed, counted, arguments;
    } showing;

    // An array is a list of compatible source texture IDs. The first ID
    // receives the array view. Other IDs in that list have no standalone view.
    std::vector<wgpu::TextureView> uploadScene(const render::Scene& scene, std::span<const MaterialMaps> maps,
                                               std::span<const std::span<const unsigned>> arrays = {},
                                               size_t poseBytes = 0);
    struct Growth {
        uint64_t uploaded = 0, retiring = 0; // bytes
        bool grew = false;                   // The vertex or index buffer was replaced.
        bool instances = false;              // The instance buffer was replaced. Rebuild groups that bind it.
    };
    // Follow scene arrays that grew or were rewritten in place. `before` holds the bindings
    // of the materials already uploaded and `after` those of every material now. Nothing
    // changes when this throws.
    Growth edit(const render::Scene& scene, const render::SceneEdit& change, std::span<const MaterialMaps> before,
                std::span<const MaterialMaps> after, std::vector<wgpu::TextureView>& views);
    uint64_t reserved() const { return vertexCapacity + indexCapacity + bakedCapacity; }
    void validateMap(const render::Texture& source) const;
    wgpu::TextureView uploadMap(const render::Texture& source) const;
    wgpu::TextureView uploadLayers(std::span<const render::Texture> layers) const;
    void writeFrame(std::span<const std::byte> uniforms, std::span<const render::Instance> items);
    // For host passes.
    void draw(const wgpu::RenderPassEncoder& pass, std::span<const unsigned> ids, const Sides& pipelineSet,
              gpu::FrameStats::Pass* stats = nullptr, const Beside& beside = {},
              std::span<const render::Draw> ranges = {}) const;
    template<class Places, class Looks, class Lends> friend class SceneView;
    // The collected clusters, borrowed until the next view.
    [[nodiscard]] gpu::passes::GatheredDraws gathering() const;
    // One recorder can encode several consecutive lists of a pass and skips redundant bindings.
    [[nodiscard]] DrawSources sources() const;
    // The programs of one list. Each side is requested once, at its first use, which starts its compilation or counts
    // it as missing.
    struct Chosen {
        const Sides* sides = nullptr;
        Beside beside{};
        std::array<const Prepared*, 2> of{};
    };
    // Fills in the empty surface of a material. It stays empty while no program is available for it.
    void surfaceOf(Chosen& programs, unsigned material, bool collects, gpu::rhi::Surface<SceneRecorder>& bound) const;
    // Set while a view shows a debug layer. See gpu::detail::layerParts. Every camera program is then replaced by its
    // version with these parts. That version is compiled when first drawn, and the camera program draws until it is
    // ready.
    struct Layer {
        unsigned parts = 0;
        bool wait = false;            // Compile synchronously.
        bool hold = false;            // Only prepare the versions. The camera programs draw.
        mutable unsigned missing = 0; // Draws without an available program.
    } layer;
    // FramePacket::ranges of the frame being drawn. Empty for the scene's own triangles.
    std::span<const render::Draw> chosen;
    wgpu::Limits limits;

  private:
    struct UpscaleCameras {
        struct Checks {
            unsigned pending = 0;
            std::string failure;
        };
        std::vector<std::weak_ptr<Prepared::State>> programs;
        std::array<std::unordered_map<WGPUShaderModule, wgpu::ShaderModule>, 2> modules;
        wgpu::ShaderModule depthCutouts;
        std::filesystem::path directory;
        std::shared_ptr<Checks> checks = std::make_shared<Checks>();
        bool creating = false;
        bool urgent = false;
        bool prewarm = true;
        bool prewarmed = false;
        bool pendingFrame = false;
        Prepared unavailable;
        std::string failure;
    };
    std::unique_ptr<UpscaleCameras> upscaleCameras;
    std::shared_ptr<Prepared::Doze> doze;
    wgpu::BindGroupLayout cornerLayout, noneLayout;
    mutable std::vector<unsigned> own, stand;
    wgpu::Buffer numbers; // The sequence 0, 1, 2, ... with at least one entry per draw.
    void number(size_t count);
    const Prepared& layered(const Prepared& program) const;
    static std::string_view cameraRefused(const Prepared& chosen) noexcept;
    void trackUpscale(const std::shared_ptr<Prepared::State>& state) const;
    const Prepared* startCamera(const std::shared_ptr<Prepared::State>& state, bool urgent) const;
    const Prepared& cameraProgram(const Prepared& program) const;
    void compileNow(const Prepared& program) const;
    Prepared single(const Program& program, bool counted, const Prepared* after, bool begin) const;
    std::shared_ptr<unsigned> pending = std::make_shared<unsigned>(0);
    std::vector<Prepared>* rasterPrograms = nullptr; // Constructor scope only; no borrowed caller data.
    std::shared_ptr<Refusals> refusals = std::make_shared<Refusals>();
    // Deferred programs, compiled one at a time while no counted program is pending.
    struct Idle {
        std::deque<std::function<void()>> waiting;
        bool busy = false;
        void next() {
            if (busy || waiting.empty())
                return;
            busy = true;
            const auto start = std::move(waiting.front());
            waiting.pop_front();
            start();
        }
    };
    std::shared_ptr<Idle> idle = std::make_shared<Idle>();
    const std::vector<uint32_t>& triangles;
    size_t indexCount;
    size_t uniformSize, instanceCapacity, spareInstances, vertexCount = 0;
    uint64_t vertexCapacity = 0, indexCapacity = 0, bakedCapacity = 0; // bytes

    struct TextureSlot {
        std::uint64_t sourceBytes = 0;
        std::uint64_t gpuBytes = 0;
        render::Format gpuFormat = render::Format::rgba8;
        bool compressed = false;
        bool transcoded = false;
    };
    render::CompressionSupport compression{};
    std::vector<TextureSlot> textureInfo;
    std::vector<wgpu::Texture> sceneTextures; // One per image. Empty for the later layers of an array.
    // Replaced textures, reused for the next image of the same shape, because a new allocation can take a browser about
    // 100 ms.
    static constexpr std::uint64_t SPARE_IMAGES = 64ull << 20;
    struct SpareImage {
        wgpu::Texture texture;
        std::uint64_t bytes = 0;
    };
    std::vector<SpareImage> spareImages;

    void upload(const wgpu::Texture& dest, const render::Texture& src, unsigned layer) const;
};
} // namespace raysynapse::webgpu
