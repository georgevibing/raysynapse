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

namespace engine::gpu::rhi {
template<class To> struct Surface; // draws.hpp
}
namespace engine::gpu::passes {
struct GatheredDraws; // scene-draws.hpp
}
namespace engine::webgpu {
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
// A render pipeline the browser compiles in the background, so the page keeps running and
// several compile at once. Reading one that is not ready compiles it at that moment, which
// holds the page until it is done. ScenePass::compiling() counts those still on their way.
class Prepared {
  public:
    Prepared() = default;
    explicit operator bool() const { return bool(state); }
    // The browser has finished it. Reading it now does not hold the page.
    [[nodiscard]] bool ready() const { return state && state->pipeline && (!collects || collects->pipeline || collects->sleeps()); }
    [[nodiscard]] bool sleeping() const { return state && state->sleeps(); }
    // The driver does not take it, and nothing stands in for it. What it shades cannot draw.
    [[nodiscard]] bool refused(bool collecting = false) const {
        const auto& of = collecting ? collects : state;
        return of && !of->pipeline && !of->refused.empty();
    }
    [[nodiscard]] std::string fault() const { return state ? state->refused : std::string(); }
    // Starts the compiler for a program that was made to wait for its first use.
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
    // Quality::virtualGeometry: the one that draws what the graphics card collected.
    const wgpu::RenderPipeline& collecting() const {
        if (!collects)
            throw std::logic_error("This program cannot draw collected clusters");
        return get(collects);
    }

  private:
    friend class ScenePass;
    friend struct Refusals;
    struct State;
    // Programs of Quality::virtualGeometry sleep until a scene has clusters.
    struct Doze {
        bool awake = false;
        std::vector<std::shared_ptr<State>> wanted; // To start then, and afterwards those still on their way.
    };
    struct State {
        wgpu::RenderPipeline pipeline;
        std::function<wgpu::RenderPipeline()> now;
        std::function<void()> start; // Set until want() for a program that nothing has asked for.
        std::vector<std::function<void()>> then; // Programs that wait for this one: its twin, or the next version.
        bool done = false;                       // The browser answered.
        std::string refused;                     // Why the driver takes no such program, once it said so.
        std::shared_ptr<const Program> recipe;   // How it was made, for ScenePass::layered.
        std::map<unsigned, std::shared_ptr<Prepared>> layers; // By their parts.
        std::shared_ptr<Prepared> upscale; // Optional camera-only mip bias; absent unless explicitly prepared.
        std::weak_ptr<Doze> doze; // That holds this, and the ScenePass holds that.
        bool wanted = false;
        bool upscalePrewarm = false;
        bool upscaleDemanded = false;
        [[nodiscard]] bool sleeps() const {
            const auto of = doze.lock();
            return of && !of->awake;
        }
    };
    static const wgpu::RenderPipeline& get(const std::shared_ptr<State>& of) {
        if (!of->pipeline && !of->refused.empty()) // To ask again on the spot would take the graphics card away.
            throw std::runtime_error(of->refused);
        if (!of->pipeline)
            of->pipeline = of->now();
        return of->pipeline;
    }
    std::shared_ptr<State> state;
    std::shared_ptr<State> collects; // The same program for ScenePass::Collected.
    bool blank = false;              // That one has nothing in group 2.
};
using Sides = std::array<Prepared, 2>;

// Programs that the driver refused, by the text of their shader and their parts. Nobody asks for a short version twice,
// whatever camera or side needs it: the compiler of the driver may have stopped over it. A shader that changed is asked anew.
struct Refusals {
    using Key = std::pair<std::size_t, unsigned>;
    struct Shader {
        std::string name; // As its file is called.
        std::size_t text;
    };
    struct Said {
        std::string why;
        bool replaced; // A fuller program draws instead.
    };
    std::map<Key, Said> programs;
    std::map<Key, std::weak_ptr<Prepared::State>> going; // On their way. Another one with the same key waits for the answer.
    std::map<WGPUShaderModule, Shader> shaders;
};

// One camera program in versions that leave out what a frame does not use. The whole program is
// prepared at once. The browser compiles another version in the background when a frame first
// asks for it. Until it is ready the whole program draws, with the same picture. With `wait` the
// version is compiled on the spot instead, see Config::repeatable. A version has a one-sided and a
// two-sided program. Each is made when a frame first draws such a surface, so a material that
// changes in play gets its own.
class Versions {
  public:
    using Drawn = std::array<bool, 2>; // One-sided and two-sided.
    // Without `prepare` there is no whole program to stand in, and only ready() may be called.
    Versions(std::function<Sides(unsigned, Drawn)> create, bool wait, bool prepare = true)
        : make(std::move(create)), wait(wait) {
        if (prepare)
            made[ALL] = {make(ALL, {true, true}), {true, true}};
    }
    const Sides& whole() const { return made.at(ALL).sides; }
    // `drawn` holds the sides of the surfaces that this program is about to draw. `soon`: parts that a later frame may need
    // at once, so the browser compiles them ahead.
    const Sides& pick(unsigned parts, Drawn drawn, unsigned soon = 0) {
        const auto* version = ready(parts, drawn, soon);
        return version ? *version : whole();
    }
    template <class Ready>
    const Sides& pick(unsigned parts, Drawn drawn, unsigned soon, Ready&& usable) {
        const auto* version = ready(parts, drawn, soon, usable);
        return version ? *version : whole();
    }
    // The version, or null while the browser compiles it. It holds the drawn sides alone. The light of a bolt is over
    // before anybody misses it, so without that version the one for the frames around it draws.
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
    std::map<unsigned, Version> made; // By their parts. A game uses few of the combinations.
    bool wait;
};
using render::MaterialMaps;

// How a program mixes what it draws with what a target holds.
namespace mixes {
using Op = wgpu::BlendOperation;
using By = wgpu::BlendFactor;
inline constexpr wgpu::BlendState over{{Op::Add, By::SrcAlpha, By::OneMinusSrcAlpha}, {Op::Add, By::One, By::OneMinusSrcAlpha}};
inline constexpr wgpu::BlendState covered{{Op::Add, By::One, By::OneMinusSrcAlpha}, {Op::Add, By::One, By::OneMinusSrcAlpha}}; // Its light has its alpha already.
inline constexpr wgpu::BlendState bands{{Op::Add, By::One, By::Zero}, {Op::Add, By::One, By::OneMinusSrcAlpha}};
inline constexpr wgpu::BlendState forget{{Op::Add, By::Zero, By::Zero}, {Op::Add, By::Zero, By::One}};
inline constexpr wgpu::BlendState count{{Op::Add, By::One, By::One}, {Op::Add, By::One, By::Zero}};
inline constexpr wgpu::BlendState sum{{Op::Add, By::One, By::One}, {Op::Add, By::One, By::One}};
inline constexpr wgpu::BlendState most{{Op::Max, By::One, By::One}, {Op::Max, By::One, By::One}};
inline constexpr wgpu::BlendState through{{Op::Add, By::One, By::SrcAlpha}, {Op::Add, By::Zero, By::SrcAlpha}}; // Its alpha is what it leaves of both.
} // namespace mixes

// One render pipeline in the words of the browser. It owns its parts, because it may compile later or in another version.
struct Program {
    struct Target {
        wgpu::TextureFormat format{};
        std::optional<wgpu::BlendState> mix{};
        wgpu::ColorWriteMask writes = wgpu::ColorWriteMask::All;
    };
    struct Depth {
        wgpu::CompareFunction test = wgpu::CompareFunction::LessEqual;
        bool writes = true;
        bool marks = false; // Writes the stencil reference beside it, for passes/outline.hpp.
    };
    wgpu::PipelineLayout layout;
    wgpu::ShaderModule vertex, fragment; // Without the second one only the depth is written.
    std::vector<Target> targets;
    std::string vs = "vsMain", ps = "psMain";
    std::optional<Depth> depth = Depth{}; // None for a program that covers a target and reads no mesh.
    bool numbers = false, baked = false, widths = false; // What it reads beside the vertices. See ScenePass::Stream.
    bool strip = false;                                  // Each corner after the third makes a triangle with the two before it.
    bool bothSides = false;                              // Set by ScenePass::pipelines and its kin.
    unsigned samples = 1, mask = ~0u;
    bool over = false;     // Goes over the picture. An upscaler gets its masks from it.
    bool emits = false;    // Of such a one: its emission does not fade with its alpha.
    bool collects = false; // Finds its corners by itself. See ScenePass::Collected.
    struct { // What is different in the form of this program that does. None without a vertex program.
        wgpu::PipelineLayout layout;
        wgpu::ShaderModule vertex;
        bool blank = false; // Group 2 is empty.
    } gathers;
    bool behind = false;   // Compiles after the programs of the first picture. Whoever draws with it asks first whether it is there.
    unsigned parts = ~0u;  // What a camera program holds: detail::CameraPart. All by default.
    // Whether it shades surfaces for the camera. The reflection pass records them for itself.
    [[nodiscard]] bool camera() const {
        return ps == "psScene" && !counts() && (parts == ~0u || !(parts & gpu::detail::PART_SURFACE));
    }
    [[nodiscard]] bool counts() const { return depth && depth->test == wgpu::CompareFunction::Always; } // The layers over a pixel.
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
// What the programs of one run of draws read beside the maps of a material. At most one of these.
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
    struct Corners { // What the vertex programs read beside the clusters.
        wgpu::Buffer drawn, tree;
    };
    // Render pipelines the browser has not finished compiling.
    unsigned compiling() const { return *pending; }
    // Collect only the normal startup programs of an inactive raster profile.
    // Their owned recipes sleep until the profile is requested.
    void deferRasterPrograms(std::vector<Prepared>* into) { rasterPrograms = into; }
    // What the driver did not take.
    gpu::ProgramState programs() const;
    gpu::TextureStats textureStats() const noexcept {
        gpu::TextureStats out;
        out.count = static_cast<std::uint32_t>(textureInfo.size());
        out.support = compression;
        out.preferredFormat = render::selectCompressionFormat(compression, false);
        out.fallbackReason = render::compressionFallbackReason(compression);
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
    [[nodiscard]] auto formats() const noexcept { return textureInfo | std::views::transform(&TextureSlot::gpuFormat); } // As uploaded.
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
              size_t extraInstances = 0, bool forceUncompressed = false);
    ~ScenePass() { gpu.close(); }
    ScenePass(const ScenePass&) = delete;
    ScenePass& operator=(const ScenePass&) = delete;

    Device gpu;
    unsigned wholeAir = 0; // See detail::wholeAir. Set before the first camera program is made.
    wgpu::Queue queue;
    wgpu::Instance instance;
    wgpu::Surface surface;
    wgpu::Extent3D size{};   // Of the scene images.
    wgpu::Extent3D canvas{}; // What the page shows. A Pipeline can draw at an earlier size for some frames.
    Image depth;
    wgpu::Buffer vertices, indices, frame, instances;
    // The vertex streams of a camera program. One without baked light has the widths of thin draws in its slot.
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
    // The canvas alone. Returns whether its size changed.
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

    // With `invariant` a vertex program puts the same vertex in the same place in every pipeline.
    wgpu::ShaderModule shader(const std::filesystem::path& directory, const char* name, bool invariant = false) const;
    wgpu::ShaderModule shaderModule(const char* name, std::string_view source) const;
    // Whether the staged text of a program has this name in it. The open sky and weather put texts with more bindings in
    // the place of the plain ones.
    static bool names(const std::filesystem::path& directory, const char* name, std::string_view word);
    // `after` starts the compiler only when that program is ready. The browser then finds the shared
    // shader in its cache. Without `counted` it starts when nothing that counts is on its way, one at a time.
    // Without `begin` it starts at Prepared::want().
    Prepared pipeline(const Program& program, bool counted = true, const Prepared* after = nullptr, bool begin = true) const;
    using Counted = std::array<bool, 2>; // One-sided and two-sided.
    Sides pipelines(const Program& program, Counted counted = {true, true}, const Prepared* after = nullptr) const;
    // Another version of a program that can already draw, for the given sides. compiling() leaves it out.
    Sides spare(const Program& program, std::array<bool, 2> sides) const;
    // Programs that start when a frame first asks for them with Prepared::want().
    Sides asleep(const Program& program) const;
    // The sides that these draws use: one-sided, two-sided.
    std::array<bool, 2> sidesOf(std::span<const unsigned> ids) const;
    bool onlyCounted = false; // Quality::fixedMaterials. pipelines() starts nothing else by itself.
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
    // The same for a version that leaves parts out. While the browser compiles it, the whole program would draw and
    // look for probe light at every pixel. With Config::repeatable it is compiled on the spot instead, as in a view
    // without upscaling. A view that waited would start its history again.
    [[nodiscard]] bool versionReady(const Prepared& program, bool repeatable) const;
    [[nodiscard]] bool cameraPending() const;
    // The depth cutout program has an inline variant instead of a staged file.
    void upscaleDepthSource(const wgpu::ShaderModule& source);
    bool upscaleCamera = false;

    // Quality::virtualGeometry: what the graphics card collected for one draw list. Some draws stand for others,
    // see gpu::clusters::Lists. Their programs find the corners in group 3.
    struct Collected {
        gpu::clusters::Current now;
        unsigned bins = 0; // Of the frame.
        std::uint64_t argumentBytes = 0;
        wgpu::Buffer indices, arguments;
        wgpu::BindGroup corners, none;
        std::array<WGPUBuffer, 3> from{}; // What `corners` binds, and so keeps.
    } collected;
    // Call before the first program with a form that gathers. Those forms sleep until wakeCollected() unless `awake`.
    void enableCollected(bool awake);
    // The layout of a program that finds its corners by itself. They are in group 3. Without a `third` group 2 is empty.
    [[nodiscard]] wgpu::PipelineLayout gatheringLayout(const wgpu::BindGroupLayout& first, const wgpu::BindGroupLayout& third) const;
    void wakeCollected();
    [[nodiscard]] bool collectedReady() const; // The browser has finished those that were wanted by then.
    void bindCollected(const Corners& of, const wgpu::Buffer& pool, const wgpu::Buffer& indices, const wgpu::Buffer& arguments);

    // Quality::occlusionCulling: the draws of this view, the objects that the plan lists, and where the graphics
    // card leaves the others that show.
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
    void draw(const wgpu::RenderPassEncoder& pass, std::span<const unsigned> ids, const Sides& pipelineSet,
              gpu::FrameStats::Pass* stats = nullptr, const Beside& beside = {},
              std::span<const render::Draw> ranges = {}, const wgpu::Buffer* split = nullptr) const;
    template<class Places, class Looks, class Lends> friend class SceneView;
    // What the graphics card collected, borrowed until the next view.
    [[nodiscard]] gpu::passes::GatheredDraws gathering() const;
    // One recorder can take several lists that follow each other in a pass. It binds nothing twice.
    [[nodiscard]] DrawSources sources(const wgpu::Buffer* split = nullptr) const;
    // The programs of one list. Each side is asked for at its first use, once: that starts a compiler or counts what is missing.
    struct Chosen {
        const Sides* sides = nullptr;
        Beside beside{};
        std::array<const Prepared*, 2> of{};
    };
    // Fills the empty surface of a material. It stays empty while there is no program for it.
    void surfaceOf(Chosen& programs, unsigned material, bool collects, gpu::rhi::Surface<SceneRecorder>& bound) const;
    void draw(SceneRecorder& to, std::span<const unsigned> ids, const Sides& pipelineSet, gpu::FrameStats::Pass* stats = nullptr,
              const Beside& beside = {}, std::span<const render::Draw> ranges = {}) const;
    // Set while a view shows a layer of the picture. See gpu::detail::layerParts. Every camera program
    // is then replaced by the same one with these parts. The browser compiles it when it is first drawn,
    // and the camera program draws until then.
    struct Layer {
        unsigned parts = 0;
        bool wait = false;            // Compile on the spot.
        bool hold = false;            // Only prepare them. The camera programs draw.
        mutable unsigned missing = 0; // Draws that had to do without.
    } layer;
    // FramePacket::ranges of the frame being drawn. Empty for the scene's own triangles.
    std::span<const render::Draw> chosen;
    wgpu::Limits limits; // The device's.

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
    wgpu::Buffer numbers; // 0, 1, 2 and so on, one for each draw at least.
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
    // Programs that wait until nothing counted is on its way. One of them compiles at a time.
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
        render::Format sourceFormat = render::Format::rgba8;
        render::Format gpuFormat = render::Format::rgba8;
        bool compressed = false;
        bool transcoded = false;
    };
    render::CompressionSupport compression{};
    std::vector<TextureSlot> textureInfo;
    std::vector<wgpu::Texture> sceneTextures; // One for each image, or empty for the later layers of an array.
    // Images that others replaced. The next one of the same shape goes in there, because new memory can take a browser 100 ms.
    static constexpr std::uint64_t SPARE_IMAGES = 64ull << 20;
    struct SpareImage {
        wgpu::Texture texture;
        std::uint64_t bytes = 0;
    };
    std::vector<SpareImage> spareImages;

    void upload(const wgpu::Texture& dest, const render::Texture& src, unsigned layer) const;
};
} // namespace engine::webgpu
